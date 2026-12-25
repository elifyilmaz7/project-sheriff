#pragma once

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <string>

#include "sheriff_controller.h"

#ifndef _WIN32
#include <cerrno>
#include <fcntl.h>
#include <termios.h>
#include <unistd.h>
#endif

namespace control {

// Unit bridge between Control (-100..+100 %) and sheriff_son.ino (MAX_WHEEL_CMD = 1.5).
inline double pct_to_hw_wheel(double pct, double max_hw = 1.5) {
    double clamped = std::clamp(pct, -100.0, 100.0);
    return (clamped / 100.0) * max_hw;
}

inline double hw_wheel_to_pct(double hw_val, double max_hw = 1.5) {
    if (max_hw <= 0.0) return 0.0;
    return std::clamp((hw_val / max_hw) * 100.0, -100.0, 100.0);
}

// Always writes all 5 command fields so sheriff_son.ino never keeps stale vl/vr/al/estop values.
inline std::string format_esp32_command(const ControlOutput& out, double max_hw = 1.5) {
    double vl = pct_to_hw_wheel(out.wheel_l_pct, max_hw);
    double vr = pct_to_hw_wheel(out.wheel_r_pct, max_hw);
    double pan = std::clamp(out.hw_pan_deg, -75.0, 75.0);
    if (std::abs(vl) < 1e-4) vl = 0.0;
    if (std::abs(vr) < 1e-4) vr = 0.0;
    if (std::abs(pan) < 1e-3) pan = 0.0;
    char buf[160];
    std::snprintf(buf, sizeof(buf),
                  "{\"vl\":%.3f,\"vr\":%.3f,\"pan\":%.1f,\"al\":%d,\"estop\":%d}\n",
                  vl, vr, pan, out.alert ? 1 : 0, out.estop ? 1 : 0);
    return std::string(buf);
}

inline std::string format_esp32_estop() {
    return "{\"vl\":0.000,\"vr\":0.000,\"pan\":0.0,\"al\":0,\"estop\":1}\n";
}

namespace serial_detail {

inline bool extract_number(const std::string& line, const char* key, double& out) {
    std::string pattern = std::string("\"") + key + "\"";
    size_t pos = line.find(pattern);
    if (pos == std::string::npos) return false;
    pos = line.find(':', pos + pattern.size());
    if (pos == std::string::npos) return false;
    ++pos;
    while (pos < line.size() && std::isspace(static_cast<unsigned char>(line[pos]))) ++pos;
    if (pos >= line.size()) return false;

    const char* start = line.c_str() + pos;
    char* end = nullptr;
    double val = std::strtod(start, &end);
    if (end == start) return false;
    out = val;
    return true;
}

inline bool extract_tof_array(const std::string& line,
                              std::optional<double>& left,
                              std::optional<double>& front,
                              std::optional<double>& right) {
    size_t pos = line.find("\"tof\"");
    if (pos == std::string::npos) return false;
    size_t open = line.find('[', pos);
    size_t close = (open == std::string::npos) ? std::string::npos : line.find(']', open);
    if (open == std::string::npos || close == std::string::npos) return false;

    std::string body = line.substr(open + 1, close - open - 1);
    std::optional<double>* slots[3] = {&left, &front, &right};

    size_t start = 0;
    for (int i = 0; i < 3; ++i) {
        size_t comma = body.find(',', start);
        std::string token = (comma == std::string::npos) ? body.substr(start) : body.substr(start, comma - start);
        token = detail::trim_copy(token);

        if (token.empty() || token == "null") {
            *slots[i] = std::nullopt;
        } else {
            char* end = nullptr;
            double mm = std::strtod(token.c_str(), &end);
            if (end != token.c_str() && mm > 0.0 && mm <= 2000.0) {
                *slots[i] = mm;
            } else {
                *slots[i] = std::nullopt;
            }
        }
        if (comma == std::string::npos) {
            for (int j = i + 1; j < 3; ++j) *slots[j] = std::nullopt;
            break;
        }
        start = comma + 1;
    }
    return true;
}

}  // namespace serial_detail

// Parses one JSON telemetry line from sheriff_son.ino:
//   {"vl":0.3,"vr":0.3,"m4":[...],"pan":12.0,"tof":[null,850,1200],"vbat":11.8,"wd":0,"ts":12345}
// Maps: vl/vr -> wheel_*_pct, pan -> pan_deg, vbat -> battery_v, ts -> timestamp_ms.
inline bool parse_esp32_telemetry(const std::string& line, HwTelemetry& out, double max_hw = 1.5) {
    double vbat = 0.0;
    if (!serial_detail::extract_number(line, "vbat", vbat)) {
        return false;  // ignores SELF_CHECK or debug lines
    }

    HwTelemetry parsed;
    parsed.battery_v = vbat;

    double vl = 0.0, vr = 0.0, pan = 0.0, wd = 0.0, ts = 0.0;
    if (serial_detail::extract_number(line, "vl", vl)) parsed.wheel_l_pct = hw_wheel_to_pct(vl, max_hw);
    if (serial_detail::extract_number(line, "vr", vr)) parsed.wheel_r_pct = hw_wheel_to_pct(vr, max_hw);
    if (serial_detail::extract_number(line, "pan", pan)) parsed.pan_deg = pan;
    if (serial_detail::extract_number(line, "wd", wd)) parsed.watchdog_tripped = (wd >= 0.5);
    if (serial_detail::extract_number(line, "ts", ts) && ts >= 0.0) parsed.timestamp_ms = static_cast<uint32_t>(ts);

    serial_detail::extract_tof_array(line, parsed.tof_left_mm, parsed.tof_front_mm, parsed.tof_right_mm);
    parsed.valid = true;
    out = parsed;
    return true;
}

// Non-blocking 115200-baud USB serial link to SHERIFF ESP32 (Linux / Raspberry Pi).
class Esp32Serial {
public:
    explicit Esp32Serial(double max_hw_wheel = 1.5) : max_hw_wheel_(max_hw_wheel) {}

    ~Esp32Serial() { close(); }

    Esp32Serial(const Esp32Serial&) = delete;
    Esp32Serial& operator=(const Esp32Serial&) = delete;

    bool is_open() const { return fd_ >= 0; }

    bool open(const std::string& port, std::string* err = nullptr) {
#ifdef _WIN32
        (void)port;
        if (err) *err = "Esp32Serial POSIX port is only supported on Linux / Raspberry Pi";
        return false;
#else
        close();
        fd_ = ::open(port.c_str(), O_RDWR | O_NOCTTY | O_NONBLOCK);
        if (fd_ < 0) {
            if (err) *err = "cannot open " + port + ": " + std::strerror(errno);
            return false;
        }

        struct termios tty {};
        if (tcgetattr(fd_, &tty) != 0) {
            if (err) *err = "tcgetattr failed";
            ::close(fd_);
            fd_ = -1;
            return false;
        }

        cfmakeraw(&tty);
        cfsetispeed(&tty, B115200);
        cfsetospeed(&tty, B115200);
        tty.c_cflag = (tty.c_cflag & ~CSIZE) | CS8;
        tty.c_cflag |= (CLOCAL | CREAD);
        tty.c_cflag &= ~(PARENB | CSTOPB | CRTSCTS | HUPCL);
        tty.c_cc[VMIN] = 0;
        tty.c_cc[VTIME] = 0;

        if (tcsetattr(fd_, TCSANOW, &tty) != 0) {
            if (err) *err = "tcsetattr failed";
            ::close(fd_);
            fd_ = -1;
            return false;
        }

        tcflush(fd_, TCIOFLUSH);
        rx_buf_.clear();
        return true;
#endif
    }

    bool send_command(const ControlOutput& out) {
        return write_raw(format_esp32_command(out, max_hw_wheel_));
    }

    void send_estop() {
        std::string msg = format_esp32_estop();
        for (int i = 0; i < 3; ++i) {
            write_raw(msg);
        }
#ifndef _WIN32
        if (fd_ >= 0) tcdrain(fd_);
#endif
    }

    // Drains all pending serial bytes and updates `latest` with the freshest telemetry packet.
    bool poll_telemetry(HwTelemetry& latest) {
#ifdef _WIN32
        (void)latest;
        return false;
#else
        if (fd_ < 0) return false;
        bool updated = false;
        char buf[256];
        for (;;) {
            ssize_t n = ::read(fd_, buf, sizeof(buf));
            if (n <= 0) break;
            rx_buf_.append(buf, static_cast<size_t>(n));
            if (rx_buf_.size() > 4096) rx_buf_.erase(0, rx_buf_.size() - 1024);
        }

        size_t nl = 0;
        while ((nl = rx_buf_.find('\n')) != std::string::npos) {
            std::string line = rx_buf_.substr(0, nl);
            rx_buf_.erase(0, nl + 1);
            if (parse_esp32_telemetry(line, latest, max_hw_wheel_)) {
                updated = true;
            }
        }
        return updated;
#endif
    }

    void close() {
#ifndef _WIN32
        if (fd_ >= 0) {
            send_estop();
            ::close(fd_);
            fd_ = -1;
        }
#endif
    }

private:
    bool write_raw(const std::string& data) {
#ifdef _WIN32
        (void)data;
        return false;
#else
        if (fd_ < 0) return false;
        size_t sent = 0;
        int retries = 0;
        while (sent < data.size()) {
            ssize_t n = ::write(fd_, data.data() + sent, data.size() - sent);
            if (n < 0) {
                if ((errno == EAGAIN || errno == EWOULDBLOCK) && ++retries <= 50) {
                    usleep(100);
                    continue;
                }
                return false;
            }
            sent += static_cast<size_t>(n);
        }
        return true;
#endif
    }

    double max_hw_wheel_ = 1.5;
    int fd_ = -1;
    std::string rx_buf_;
};

}  // namespace control
