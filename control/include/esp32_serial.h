#pragma once

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <string>

#include "sheriff_controller.h"

#ifndef _WIN32
#include <cerrno>
#include <fcntl.h>
#include <poll.h>
#include <termios.h>
#include <unistd.h>
#endif

namespace control {

// Unit bridge between Control (-100..+100 %) and sheriff_son.ino (MAX_WHEEL_PCT = 100.0).
inline double pct_to_hw_wheel(double pct, double max_hw = 100.0) {
    double clamped = std::clamp(pct, -100.0, 100.0);
    return (clamped / 100.0) * max_hw;
}

inline double hw_wheel_to_pct(double hw_val, double max_hw = 100.0) {
    if (max_hw <= 0.0) return 0.0;
    return std::clamp((hw_val / max_hw) * 100.0, -100.0, 100.0);
}

// Always writes all 5 command fields so sheriff_son.ino never keeps stale vl/vr/al/estop values.
inline std::string format_esp32_command(const ControlOutput& out, double max_hw = 100.0,
                                        bool swap_wheels = false) {
    double cmd_l = swap_wheels ? out.wheel_r_pct : out.wheel_l_pct;
    double cmd_r = swap_wheels ? out.wheel_l_pct : out.wheel_r_pct;
    double vl = pct_to_hw_wheel(cmd_l, max_hw);
    double vr = pct_to_hw_wheel(cmd_r, max_hw);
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
    if (end == start || !std::isfinite(val)) return false;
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
            if (end != token.c_str() && std::isfinite(mm) && mm > 0.0 && mm <= 2000.0) {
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
//   {"vl":35.0,"vr":35.0,"m4":[...],"pan":12.0,"tof":[null,850,1200],"vbat":11.8,"wd":0,"ts":12345}
// Maps: vl/vr -> wheel_*_pct, pan -> pan_deg, vbat -> battery_v, ts -> timestamp_ms.
inline bool parse_esp32_telemetry(const std::string& line, HwTelemetry& out, double max_hw = 100.0,
                                  bool swap_wheels = false) {
    std::string trimmed = detail::trim_copy(line);
    if (trimmed.size() < 2 || trimmed.front() != '{' || trimmed.back() != '}') {
        return false;
    }

    double vbat = 0.0, vl = 0.0, vr = 0.0;
    if (!serial_detail::extract_number(trimmed, "vbat", vbat) ||
        !serial_detail::extract_number(trimmed, "vl", vl) ||
        !serial_detail::extract_number(trimmed, "vr", vr)) {
        return false;  // ignores SELF_CHECK, debug lines, or truncated packets
    }

    HwTelemetry parsed;
    if (!serial_detail::extract_tof_array(trimmed, parsed.tof_left_mm, parsed.tof_front_mm, parsed.tof_right_mm)) {
        return false;
    }

    parsed.battery_v = vbat;
    double wl = hw_wheel_to_pct(vl, max_hw);
    double wr = hw_wheel_to_pct(vr, max_hw);
    parsed.wheel_l_pct = swap_wheels ? wr : wl;
    parsed.wheel_r_pct = swap_wheels ? wl : wr;

    double pan = 0.0, wd = 0.0, ts = 0.0;
    if (serial_detail::extract_number(trimmed, "pan", pan)) parsed.pan_deg = pan;
    if (serial_detail::extract_number(trimmed, "wd", wd)) parsed.watchdog_tripped = (wd >= 0.5);
    if (serial_detail::extract_number(trimmed, "ts", ts) && ts >= 0.0 && ts <= 4294967295.0) {
        parsed.timestamp_ms = static_cast<uint32_t>(ts);
    }

    parsed.valid = true;
    out = parsed;
    return true;
}

// Non-blocking 115200-baud USB serial link to SHERIFF ESP32 (Linux / Raspberry Pi).
class Esp32Serial {
public:
    using Clock = std::chrono::steady_clock;

    explicit Esp32Serial(double max_hw_wheel = 100.0, bool swap_wheels = false)
        : max_hw_wheel_(max_hw_wheel), swap_wheels_(swap_wheels) {}

    ~Esp32Serial() { close(); }

    Esp32Serial(const Esp32Serial&) = delete;
    Esp32Serial& operator=(const Esp32Serial&) = delete;

    bool is_open() const { return fd_ >= 0; }

    bool telemetry_stale(double timeout_s, Clock::time_point now = Clock::now()) const {
        if (timeout_s <= 0.0) return false;
        if (!has_rx_ && !has_open_time_) return true;
        const auto ref = has_rx_ ? last_rx_time_ : open_time_;
        const double age_s = std::chrono::duration<double>(now - ref).count();
        return age_s > timeout_s;
    }

    bool ingest_telemetry_line(const std::string& line, HwTelemetry& latest,
                               Clock::time_point now = Clock::now()) {
        if (parse_esp32_telemetry(line, latest, max_hw_wheel_, swap_wheels_)) {
            has_rx_ = true;
            last_rx_time_ = now;
            return true;
        }
        return false;
    }

    bool expire_if_stale(HwTelemetry& latest, double stale_timeout_s,
                         Clock::time_point now = Clock::now()) const {
        if (stale_timeout_s > 0.0 && telemetry_stale(stale_timeout_s, now)) {
            latest = HwTelemetry{};
            return true;
        }
        return false;
    }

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
        tty.c_iflag &= ~(IXON | IXOFF | IXANY);
        tty.c_cflag = (tty.c_cflag & ~CSIZE) | CS8;
        tty.c_cflag |= (CLOCAL | CREAD);
        tty.c_cflag &= ~(PARENB | CSTOPB | CRTSCTS | HUPCL);
        tty.c_cc[VMIN] = 1;
        tty.c_cc[VTIME] = 0;

        if (tcsetattr(fd_, TCSANOW, &tty) != 0) {
            if (err) *err = "tcsetattr failed";
            ::close(fd_);
            fd_ = -1;
            return false;
        }

        // Allow USB-UART bridge (CP2102/CH340) to settle after 9600->115200 switch, then drop stale bytes.
        usleep(20000);
        tcflush(fd_, TCIOFLUSH);
        rx_buf_.clear();
        has_rx_ = false;
        has_open_time_ = true;
        open_time_ = Clock::now();
        last_rx_time_ = open_time_;
        return true;
#endif
    }

    bool send_command(const ControlOutput& out) {
        return write_raw(format_esp32_command(out, max_hw_wheel_, swap_wheels_));
    }

    void send_estop() {
        std::string msg = format_esp32_estop();
        bool all_sent = true;
        for (int i = 0; i < 3; ++i) {
            if (!write_raw(msg)) {
                all_sent = false;
                break;
            }
        }
#ifndef _WIN32
        if (fd_ >= 0) {
            if (all_sent) {
                tcdrain(fd_);
            } else {
                tcflush(fd_, TCOFLUSH);
            }
        }
#else
        (void)all_sent;
#endif
    }

    // Drains all pending serial bytes and updates `latest` with the freshest telemetry packet.
    // Detects USB disconnect (POLLHUP/EOF/read error) and invalidates stale telemetry after stale_timeout_s.
    bool poll_telemetry(HwTelemetry& latest, double stale_timeout_s = 1.0) {
#ifdef _WIN32
        expire_if_stale(latest, stale_timeout_s);
        return false;
#else
        if (fd_ < 0) {
            latest = HwTelemetry{};
            return false;
        }
        bool updated = false;
        bool disconnected = false;
        char buf[256];
        for (;;) {
            struct pollfd pfd {};
            pfd.fd = fd_;
            pfd.events = POLLIN;
            int pr = ::poll(&pfd, 1, 0);
            if (pr < 0) {
                if (errno == EINTR) continue;
                disconnected = true;
                break;
            }
            if (pr == 0) {
                break;
            }
            if (pfd.revents & (POLLHUP | POLLERR | POLLNVAL)) {
                disconnected = true;
                break;
            }
            if (!(pfd.revents & POLLIN)) {
                break;
            }

            ssize_t n = ::read(fd_, buf, sizeof(buf));
            if (n > 0) {
                rx_buf_.append(buf, static_cast<size_t>(n));
                if (rx_buf_.size() > 4096) {
                    rx_buf_.erase(0, rx_buf_.size() - 1024);
                    size_t sync = rx_buf_.find('\n');
                    if (sync != std::string::npos) {
                        rx_buf_.erase(0, sync + 1);
                    } else {
                        rx_buf_.clear();
                    }
                }
                continue;
            }
            if (n == 0) {
                disconnected = true;
                break;
            }
            if (errno == EINTR) continue;
            if (errno == EAGAIN || errno == EWOULDBLOCK) break;
            disconnected = true;
            break;
        }

        if (disconnected) {
            drop_connection();
            latest = HwTelemetry{};
            return false;
        }

        size_t nl = 0;
        while ((nl = rx_buf_.find('\n')) != std::string::npos) {
            std::string line = rx_buf_.substr(0, nl);
            rx_buf_.erase(0, nl + 1);
            if (ingest_telemetry_line(line, latest)) {
                updated = true;
            }
        }
        if (!updated) {
            expire_if_stale(latest, stale_timeout_s);
        }
        return updated;
#endif
    }

    void close() {
#ifndef _WIN32
        if (fd_ >= 0) {
            send_estop();
            if (fd_ >= 0) {
                ::close(fd_);
                fd_ = -1;
            }
        }
#endif
        rx_buf_.clear();
        has_rx_ = false;
        has_open_time_ = false;
        open_time_ = {};
        last_rx_time_ = {};
    }

private:
    void drop_connection() {
#ifndef _WIN32
        if (fd_ >= 0) {
            ::close(fd_);
            fd_ = -1;
        }
#endif
        rx_buf_.clear();
        has_rx_ = false;
        has_open_time_ = false;
        open_time_ = {};
        last_rx_time_ = {};
    }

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
                if (errno == EINTR) continue;
                if ((errno == EAGAIN || errno == EWOULDBLOCK) && ++retries <= 50) {
                    usleep(100);
                    continue;
                }
                if (errno == ENXIO || errno == EIO || errno == EBADF || errno == ENODEV || errno == EPIPE) {
                    drop_connection();
                }
                return false;
            }
            if (n == 0) {
                drop_connection();
                return false;
            }
            sent += static_cast<size_t>(n);
        }
        return true;
#endif
    }

    double max_hw_wheel_ = 100.0;
    bool swap_wheels_ = false;
    int fd_ = -1;
    std::string rx_buf_;
    bool has_rx_ = false;
    bool has_open_time_ = false;
    Clock::time_point open_time_{};
    Clock::time_point last_rx_time_{};
};

}  // namespace control
