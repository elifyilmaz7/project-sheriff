#include "vehicle_link.h"

#include <arpa/inet.h>
#include <netdb.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <ctime>
#include <iomanip>
#include <iostream>
#include <random>
#include <sstream>
#include <thread>
#include <vector>

#include "schemas.h"

namespace sheriff {

namespace {

// ---------- logging ----------

void log_msg(const char* level, const std::string& msg) {
    static std::mutex log_mu;
    std::lock_guard<std::mutex> lock(log_mu);
    std::time_t now = std::time(nullptr);
    std::tm tm_buf{};
    localtime_r(&now, &tm_buf);
    std::cerr << std::put_time(&tm_buf, "%H:%M:%S") << " [" << level << "] " << msg << "\n";
}

// ---------- small value helpers ----------

bool contains(const std::vector<std::string>& list, const std::string& value) {
    return std::find(list.begin(), list.end(), value) != list.end();
}

double round_dec(double v, int decimals) {
    double factor = std::pow(10.0, decimals);
    double r = std::round(v * factor) / factor;
    return (r == 0.0) ? 0.0 : r;  // avoid -0.0
}

std::optional<double> opt_double(const json& obj, const std::string& key) {
    if (!obj.is_object() || !obj.contains(key) || !obj.at(key).is_number()) return std::nullopt;
    return obj.at(key).get<double>();
}

std::optional<long long> opt_int(const json& obj, const std::string& key) {
    if (!obj.is_object() || !obj.contains(key)) return std::nullopt;
    const json& v = obj.at(key);
    if (v.is_number_integer()) return v.get<long long>();
    if (v.is_number()) return static_cast<long long>(v.get<double>());
    return std::nullopt;
}

std::optional<std::string> opt_string(const json& obj, const std::string& key) {
    if (!obj.is_object() || !obj.contains(key) || !obj.at(key).is_string()) return std::nullopt;
    return obj.at(key).get<std::string>();
}

bool opt_bool(const json& obj, const std::string& key, bool fallback = false) {
    if (!obj.is_object() || !obj.contains(key)) return fallback;
    const json& v = obj.at(key);
    if (v.is_boolean()) return v.get<bool>();
    if (v.is_number_integer()) return v.get<long long>() != 0;
    return fallback;
}

// Hardware sends -1 or >2000 mm for out-of-range; schema requires null
json sanitize_tof(const json& hw) {
    json cleaned = json::array();
    if (hw.is_object() && hw.contains("tof") && hw.at("tof").is_array()) {
        const json& raw = hw.at("tof");
        for (size_t i = 0; i < raw.size() && i < 3; ++i) {
            const json& r = raw.at(i);
            if (!r.is_number()) {
                cleaned.push_back(nullptr);
            } else {
                long long mm = r.is_number_integer() ? r.get<long long>()
                                                     : static_cast<long long>(std::llround(r.get<double>()));
                if (mm < 0 || mm > TOF_MAX) cleaned.push_back(nullptr);
                else cleaned.push_back(mm);
            }
        }
    }
    while (cleaned.size() < 3) cleaned.push_back(nullptr);
    return cleaned;
}

std::string env_access_key() {
    const char* key = std::getenv("SHERIFF_KEY");
    return key ? std::string(key) : std::string();
}

// ---------- minimal RFC 6455 WebSocket client (ws://, POSIX sockets) ----------

struct ParsedUrl {
    std::string host;
    std::string port = "80";
    std::string path = "/";
};

std::optional<ParsedUrl> parse_ws_url(const std::string& url) {
    const std::string prefix = "ws://";
    if (url.rfind(prefix, 0) != 0) return std::nullopt;

    std::string rest = url.substr(prefix.size());
    ParsedUrl out;
    size_t slash = rest.find('/');
    std::string hostport = (slash == std::string::npos) ? rest : rest.substr(0, slash);
    out.path = (slash == std::string::npos) ? "/" : rest.substr(slash);

    size_t colon = hostport.rfind(':');
    if (colon != std::string::npos) {
        out.host = hostport.substr(0, colon);
        out.port = hostport.substr(colon + 1);
    } else {
        out.host = hostport;
    }
    if (out.host.empty() || out.port.empty()) return std::nullopt;
    return out;
}

std::string base64_encode(const uint8_t* data, size_t len) {
    static const char* kTable = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((len + 2) / 3) * 4);
    for (size_t i = 0; i < len; i += 3) {
        uint32_t v = static_cast<uint32_t>(data[i]) << 16;
        if (i + 1 < len) v |= static_cast<uint32_t>(data[i + 1]) << 8;
        if (i + 2 < len) v |= static_cast<uint32_t>(data[i + 2]);
        out.push_back(kTable[(v >> 18) & 0x3F]);
        out.push_back(kTable[(v >> 12) & 0x3F]);
        out.push_back((i + 1 < len) ? kTable[(v >> 6) & 0x3F] : '=');
        out.push_back((i + 2 < len) ? kTable[v & 0x3F] : '=');
    }
    return out;
}

class WsClient {
public:
    explicit WsClient(std::atomic<int>& active_fd_ref) : active_fd_ref_(active_fd_ref) {}
    ~WsClient() { close(); }

    bool connect(const std::string& url, std::string& err) {
        auto parsed = parse_ws_url(url);
        if (!parsed) {
            err = "invalid ws:// URL";
            return false;
        }

        struct addrinfo hints{};
        hints.ai_family = AF_UNSPEC;
        hints.ai_socktype = SOCK_STREAM;
        struct addrinfo* res = nullptr;
        int gai = ::getaddrinfo(parsed->host.c_str(), parsed->port.c_str(), &hints, &res);
        if (gai != 0 || !res) {
            err = std::string("getaddrinfo failed: ") + ::gai_strerror(gai);
            return false;
        }

        int sock = -1;
        for (struct addrinfo* p = res; p != nullptr; p = p->ai_next) {
            sock = ::socket(p->ai_family, p->ai_socktype, p->ai_protocol);
            if (sock < 0) continue;

            // 5s send/connect timeout so a half-open network doesn't stall forever
            timeval tv{};
            tv.tv_sec = 5;
            ::setsockopt(sock, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
            ::setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
#ifdef SO_NOSIGPIPE
            int one = 1;
            ::setsockopt(sock, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
#endif
            if (::connect(sock, p->ai_addr, p->ai_addrlen) == 0) break;
            ::close(sock);
            sock = -1;
        }
        ::freeaddrinfo(res);

        if (sock < 0) {
            err = "TCP connect failed";
            return false;
        }

        fd_ = sock;
        active_fd_ref_.store(fd_);

        // Generate 16-byte random Sec-WebSocket-Key
        std::array<uint8_t, 16> nonce{};
        std::random_device rd;
        for (auto& b : nonce) b = static_cast<uint8_t>(rd());
        std::string ws_key = base64_encode(nonce.data(), nonce.size());

        std::ostringstream req;
        req << "GET " << parsed->path << " HTTP/1.1\r\n"
            << "Host: " << parsed->host << ":" << parsed->port << "\r\n"
            << "Upgrade: websocket\r\n"
            << "Connection: Upgrade\r\n"
            << "Sec-WebSocket-Key: " << ws_key << "\r\n"
            << "Sec-WebSocket-Version: 13\r\n\r\n";

        std::string req_str = req.str();
        if (!send_all(reinterpret_cast<const uint8_t*>(req_str.data()), req_str.size())) {
            err = "failed to send WebSocket handshake";
            close();
            return false;
        }

        // Read HTTP response headers up to \r\n\r\n
        std::string header;
        char c = 0;
        while (header.size() < 8192) {
            ssize_t n = ::recv(fd_, &c, 1, 0);
            if (n <= 0) {
                err = "connection closed during handshake";
                close();
                return false;
            }
            header.push_back(c);
            if (header.size() >= 4 && header.compare(header.size() - 4, 4, "\r\n\r\n") == 0) break;
        }

        size_t eol = header.find("\r\n");
        std::string status_line = (eol == std::string::npos) ? header : header.substr(0, eol);
        if (status_line.find(" 101 ") == std::string::npos) {
            err = "handshake rejected: " + status_line;
            close();
            return false;
        }
        return true;
    }

    bool send_text(const std::string& payload) {
        return send_frame(0x1, reinterpret_cast<const uint8_t*>(payload.data()), payload.size());
    }

    // Returns false when connection closes or stop_flag becomes false
    bool recv_text(std::string& out_msg, const std::atomic<bool>& keep_running) {
        std::string fragmented;
        bool in_fragment = false;

        while (keep_running.load()) {
            uint8_t hdr[2];
            if (!recv_exact_poll(hdr, 2, keep_running)) return false;

            bool fin = (hdr[0] & 0x80) != 0;
            uint8_t opcode = hdr[0] & 0x0F;
            bool masked = (hdr[1] & 0x80) != 0;
            uint64_t len = hdr[1] & 0x7F;

            if (len == 126) {
                uint8_t ext[2];
                if (!recv_exact_poll(ext, 2, keep_running)) return false;
                len = (static_cast<uint64_t>(ext[0]) << 8) | ext[1];
            } else if (len == 127) {
                uint8_t ext[8];
                if (!recv_exact_poll(ext, 8, keep_running)) return false;
                len = 0;
                for (int i = 0; i < 8; ++i) len = (len << 8) | ext[i];
            }

            if (len > 4 * 1024 * 1024) return false;  // sanity cap: 4 MB

            uint8_t mask[4] = {0, 0, 0, 0};
            if (masked && !recv_exact_poll(mask, 4, keep_running)) return false;

            std::string payload(static_cast<size_t>(len), '\0');
            if (len > 0 && !recv_exact_poll(reinterpret_cast<uint8_t*>(payload.data()),
                                            static_cast<size_t>(len), keep_running)) {
                return false;
            }
            if (masked) {
                for (size_t i = 0; i < payload.size(); ++i) payload[i] ^= static_cast<char>(mask[i & 3]);
            }

            if (opcode == 0x8) {  // Close
                send_frame(0x8, nullptr, 0);
                return false;
            }
            if (opcode == 0x9) {  // WS Ping -> WS Pong
                send_frame(0xA, reinterpret_cast<const uint8_t*>(payload.data()), payload.size());
                continue;
            }
            if (opcode == 0xA) {  // WS Pong
                continue;
            }
            if (opcode == 0x1 || opcode == 0x2) {  // Text or Binary
                if (fin) {
                    out_msg = std::move(payload);
                    return true;
                }
                fragmented = std::move(payload);
                in_fragment = true;
            } else if (opcode == 0x0 && in_fragment) {  // Continuation
                fragmented += payload;
                if (fin) {
                    out_msg = std::move(fragmented);
                    return true;
                }
            }
        }
        return false;
    }

    void close() {
        std::lock_guard<std::mutex> lock(send_mu_);
        if (fd_ >= 0) {
            active_fd_ref_.store(-1);
            ::shutdown(fd_, SHUT_RDWR);
            ::close(fd_);
            fd_ = -1;
        }
    }

private:
    bool send_frame(uint8_t opcode, const uint8_t* data, size_t len) {
        std::lock_guard<std::mutex> lock(send_mu_);
        if (fd_ < 0) return false;

        std::vector<uint8_t> frame;
        frame.reserve(len + 14);
        frame.push_back(static_cast<uint8_t>(0x80 | (opcode & 0x0F)));

        // Client frames MUST be masked per RFC 6455
        if (len < 126) {
            frame.push_back(static_cast<uint8_t>(0x80 | len));
        } else if (len <= 0xFFFF) {
            frame.push_back(0x80 | 126);
            frame.push_back(static_cast<uint8_t>((len >> 8) & 0xFF));
            frame.push_back(static_cast<uint8_t>(len & 0xFF));
        } else {
            frame.push_back(0x80 | 127);
            for (int i = 7; i >= 0; --i) frame.push_back(static_cast<uint8_t>((len >> (i * 8)) & 0xFF));
        }

        uint8_t mask[4];
        uint32_t r = rng_();
        mask[0] = static_cast<uint8_t>((r >> 24) & 0xFF);
        mask[1] = static_cast<uint8_t>((r >> 16) & 0xFF);
        mask[2] = static_cast<uint8_t>((r >> 8) & 0xFF);
        mask[3] = static_cast<uint8_t>(r & 0xFF);
        frame.insert(frame.end(), mask, mask + 4);

        for (size_t i = 0; i < len; ++i) frame.push_back(data[i] ^ mask[i & 3]);

        return send_all(frame.data(), frame.size());
    }

    bool send_all(const uint8_t* data, size_t len) {
        size_t sent = 0;
        int flags = 0;
#ifdef MSG_NOSIGNAL
        flags = MSG_NOSIGNAL;
#endif
        while (sent < len) {
            ssize_t n = ::send(fd_, data + sent, len - sent, flags);
            if (n <= 0) return false;
            sent += static_cast<size_t>(n);
        }
        return true;
    }

    bool recv_exact_poll(uint8_t* buf, size_t len, const std::atomic<bool>& keep_running) {
        size_t got = 0;
        while (got < len && keep_running.load()) {
            struct pollfd pfd{};
            pfd.fd = fd_;
            pfd.events = POLLIN;
            int pr = ::poll(&pfd, 1, 100);  // wake every 100 ms to check keep_running
            if (pr == 0) continue;
            if (pr < 0) return false;
            if (pfd.revents & (POLLERR | POLLHUP | POLLNVAL)) return false;

            ssize_t n = ::recv(fd_, buf + got, len - got, 0);
            if (n <= 0) return false;
            got += static_cast<size_t>(n);
        }
        return got == len;
    }

    int fd_ = -1;
    std::atomic<int>& active_fd_ref_;
    std::mutex send_mu_;
    std::mt19937 rng_{std::random_device{}()};
};

}  // namespace

// ---------- VehicleLink ----------

VehicleLink::VehicleLink(SnapshotProvider get_ctrl,
                         SnapshotProvider get_ip,
                         SnapshotProvider get_hw,
                         CommandCallback on_command,
                         VehicleLinkConfig config)
    : get_ctrl_(std::move(get_ctrl)),
      get_ip_(std::move(get_ip)),
      get_hw_(std::move(get_hw)),
      on_command_(std::move(on_command)),
      telemetry_period_s_(1.0 / std::max(1.0, config.telemetry_hz)),
      source_(config.source.empty() ? "sheriff" : config.source),
      max_event_buffer_(std::max<size_t>(1, config.max_event_buffer)),
      start_time_(std::chrono::steady_clock::now()) {
    std::string key = config.access_key.empty() ? env_access_key() : config.access_key;
    char sep = (config.server_url.find('?') != std::string::npos) ? '&' : '?';
    ws_url_ = config.server_url + sep + "key=" + key;
}

VehicleLink::~VehicleLink() { stop(); }

VehicleLinkStats VehicleLink::stats() const {
    std::lock_guard<std::mutex> lock(stats_mutex_);
    return stats_;
}

long long VehicleLink::next_seq(const std::string& msg_type) {
    std::lock_guard<std::mutex> lock(seq_mutex_);
    if (msg_type == "telemetry") return seq_telemetry_++;
    if (msg_type == "event") return seq_event_++;
    return seq_heartbeat_++;
}

double VehicleLink::mission_time(const json& hw) const {
    // Control/HW provides timestamp_ms; fall back to local monotonic clock
    if (auto ts_ms = opt_double(hw, "timestamp_ms")) {
        return round_dec(std::max(0.0, *ts_ms / 1000.0), 3);
    }
    auto elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - start_time_).count();
    return round_dec(std::max(0.0, elapsed), 3);
}

void VehicleLink::push_event(const std::string& event,
                             const std::string& phase,
                             std::optional<double> t,
                             const json& data) {
    if (!contains(EVENT_NAMES, event)) {
        log_msg("WARN", "Invalid event dropped: unknown event " + event);
        return;
    }
    if (!contains(PHASES, phase)) {
        log_msg("WARN", "Invalid event dropped: unknown phase " + phase);
        return;
    }
    if (!data.is_null() && !data.is_object()) {
        log_msg("WARN", "Invalid event dropped: data must be an object or null");
        return;
    }

    double t_sec = 0.0;
    if (t) {
        t_sec = round_dec(std::max(0.0, *t), 3);
    } else {
        json hw = get_hw_ ? get_hw_() : json::object();
        t_sec = mission_time(hw);
    }

    json msg = {
        {"type", "event"},
        {"source", source_},
        {"seq", next_seq("event")},
        {"t", t_sec},
        {"event", event},
        {"phase", phase},
        {"data", data},
    };

    {
        std::lock_guard<std::mutex> lock(event_mutex_);
        if (event_buffer_.size() >= max_event_buffer_) {
            event_buffer_.pop_front();
            {
                std::lock_guard<std::mutex> sl(stats_mutex_);
                stats_.events_dropped++;
            }
            log_msg("WARN", "Event buffer full; dropping oldest event");
        }
        event_buffer_.push_back(std::move(msg));
    }
    event_cv_.notify_one();
}

std::optional<json> VehicleLink::build_telemetry() {
    try {
        json ctrl = get_ctrl_ ? get_ctrl_() : json::object();
        json ip = get_ip_ ? get_ip_() : json::object();
        json hw = get_hw_ ? get_hw_() : json::object();
        if (!ctrl.is_object()) ctrl = json::object();
        if (!ip.is_object()) ip = json::object();
        if (!hw.is_object()) hw = json::object();

        std::string phase = opt_string(ctrl, "phase").value_or("PATROL");
        if (!contains(PHASES, phase)) {
            log_msg("WARN", "Failed to build telemetry: unknown phase " + phase);
            return std::nullopt;
        }

        // In PATROL and LOST, target measurements must strictly be null
        bool no_target_phase = (phase == "PATROL" || phase == "LOST");
        bool visible = no_target_phase ? false : opt_bool(ip, "visible", false);

        json det_source = nullptr;
        json err_x = nullptr;
        json ex_norm = nullptr;
        json w = nullptr;
        json conf = nullptr;
        json target_dist_m = nullptr;
        json target_heading_deg = nullptr;

        if (!no_target_phase && visible) {
            if (auto ds = opt_string(ip, "det_source")) {
                if (contains(DET_SOURCES, *ds)) det_source = *ds;
            }

            std::optional<double> raw_err_x = opt_double(ip, "err_x");
            if (!raw_err_x) {
                if (auto cx = opt_double(ip, "cx")) raw_err_x = *cx - (IMAGE_WIDTH / 2.0);
            }
            if (raw_err_x) {
                double ex = round_dec(std::clamp(*raw_err_x, -IMAGE_WIDTH / 2.0, IMAGE_WIDTH / 2.0), 2);
                err_x = ex;
                if (auto en = opt_double(ip, "ex_norm")) {
                    ex_norm = round_dec(std::clamp(*en, -1.0, 1.0), 4);
                } else {
                    ex_norm = round_dec(std::clamp(ex / (IMAGE_WIDTH / 2.0), -1.0, 1.0), 4);
                }
            } else if (auto en = opt_double(ip, "ex_norm")) {
                ex_norm = round_dec(std::clamp(*en, -1.0, 1.0), 4);
            }

            if (auto raw_w = opt_double(ip, "w")) {
                w = round_dec(std::clamp(*raw_w, 0.0, IMAGE_WIDTH), 2);
            }
            if (auto raw_conf = opt_double(ip, "conf")) {
                conf = round_dec(std::clamp(*raw_conf, 0.0, 1.0), 4);
            }
            if (auto dist = opt_double(ctrl, "target_dist_m")) {
                target_dist_m = round_dec(std::max(0.0, *dist), 3);
            }
            auto thd = opt_double(ctrl, "target_heading_deg");
            if (!thd) thd = opt_double(ip, "target_heading_deg");
            if (thd) {
                target_heading_deg = round_dec(std::clamp(*thd, -180.0, 180.0), 2);
            }

            // Schema rule: visible = true requires err_x, w and conf
            if (err_x.is_null() || w.is_null() || conf.is_null()) {
                log_msg("WARN", "Failed to build telemetry: visible target missing err_x, w or conf");
                return std::nullopt;
            }
        }

        // Wheel commands in percent (-100..100) from Control, or from HW if Control has none.
        // The old m/s keys (vl_ref, vr_ref, vl, vr) are not read any more: they are not percent.
        double raw_wl = opt_double(ctrl, "wheel_l").value_or(opt_double(hw, "wheel_l").value_or(0.0));
        double raw_wr = opt_double(ctrl, "wheel_r").value_or(opt_double(hw, "wheel_r").value_or(0.0));
        double wheel_l = round_dec(std::clamp(raw_wl, -WHEEL_LIMIT, WHEEL_LIMIT), 1);
        double wheel_r = round_dec(std::clamp(raw_wr, -WHEEL_LIMIT, WHEEL_LIMIT), 1);

        json motors_m4 = json::array();
        if (hw.contains("motors_m4") && hw.at("motors_m4").is_array()) {
            const json& raw_m4 = hw.at("motors_m4");
            for (size_t i = 0; i < raw_m4.size() && i < 4; ++i) {
                double v = raw_m4.at(i).is_number() ? raw_m4.at(i).get<double>() : 0.0;
                motors_m4.push_back(round_dec(std::clamp(v, -WHEEL_LIMIT, WHEEL_LIMIT), 1));
            }
            while (motors_m4.size() < 4) motors_m4.push_back(0.0);
        } else {
            motors_m4 = {wheel_l, wheel_l, wheel_r, wheel_r};
        }

        double pan_raw = opt_double(hw, "pan_deg").value_or(opt_double(ctrl, "pan_deg").value_or(0.0));
        double pan_deg = round_dec(std::clamp(pan_raw, -PAN_LIMIT, PAN_LIMIT), 2);

        json heading_err_deg = nullptr;
        if (auto herr = opt_double(ctrl, "heading_err_deg")) {
            heading_err_deg = round_dec(std::clamp(*herr, -PAN_LIMIT, PAN_LIMIT), 2);
        }

        double t_sec = 0.0;
        if (auto t_val = opt_double(ctrl, "t")) {
            t_sec = round_dec(std::max(0.0, *t_val), 3);
        } else {
            t_sec = mission_time(hw);
        }

        double battery_v = round_dec(std::clamp(opt_double(hw, "battery_v").value_or(0.0), 0.0, BATTERY_MAX), 2);
        int wd = opt_bool(hw, "wd", false) ? 1 : 0;
        long long capture_count_s = std::max<long long>(0, opt_int(ctrl, "capture_count_s").value_or(0));

        return json{
            {"type", "telemetry"},
            {"source", source_},
            {"seq", next_seq("telemetry")},
            {"t", t_sec},
            {"phase", phase},
            {"visible", visible},
            {"det_source", det_source},
            {"err_x", err_x},
            {"ex_norm", ex_norm},
            {"w", w},
            {"conf", conf},
            {"target_dist_m", target_dist_m},
            {"pan_deg", pan_deg},
            {"heading_err_deg", heading_err_deg},
            {"target_heading_deg", target_heading_deg},
            {"wheel_l", wheel_l},
            {"wheel_r", wheel_r},
            {"motors_m4", motors_m4},
            {"tof", sanitize_tof(hw)},
            {"battery_v", battery_v},
            {"wd", wd},
            {"capture_count_s", capture_count_s},
        };
    } catch (const std::exception& e) {
        log_msg("WARN", std::string("Failed to build telemetry snapshot: ") + e.what());
        return std::nullopt;
    }
}

void VehicleLink::cache_ack(long long cmd_id, const json& cmd, const json& ack, bool clear_existing) {
    std::lock_guard<std::mutex> lock(ack_cache_mutex_);
    if (clear_existing) {
        ack_cache_list_.clear();
        ack_cache_map_.clear();
    }
    auto it = ack_cache_map_.find(cmd_id);
    if (it != ack_cache_map_.end()) {
        it->second->cmd = cmd;
        it->second->ack = ack;
        it->second->executed_at = std::chrono::steady_clock::now();
        ack_cache_list_.splice(ack_cache_list_.end(), ack_cache_list_, it->second);
    } else {
        ack_cache_list_.push_back(AckCacheEntry{cmd_id, cmd, ack, std::chrono::steady_clock::now()});
        ack_cache_map_[cmd_id] = std::prev(ack_cache_list_.end());
        while (ack_cache_list_.size() > MAX_ACK_CACHE) {
            ack_cache_map_.erase(ack_cache_list_.front().cmd_id);
            ack_cache_list_.pop_front();
        }
    }
}

void VehicleLink::handle_incoming(const std::string& raw, const std::function<void(const json&)>& send_fn) {
    last_rx_ms_.store(std::chrono::duration_cast<std::chrono::milliseconds>(
                          std::chrono::steady_clock::now().time_since_epoch()).count());
    json data = json::parse(raw, nullptr, false);
    if (data.is_discarded()) {
        log_msg("WARN", "Dropped invalid JSON from server");
        return;
    }
    if (!data.is_object()) {
        log_msg("WARN", "Dropped non-object JSON from server");
        return;
    }

    // 1. Ping -> immediate Pong with same id
    if (data.contains("type") && data.at("type").is_string() && data.at("type").get<std::string>() == "ping") {
        if (data.contains("id") && data.at("id").is_number_integer()) {
            send_fn(json{{"type", "pong"}, {"id", data.at("id").get<long long>()}});
        }
        return;
    }

    // 2. Validate operator command against schemas.h
    Result result = validator_.check_command(data);
    if (!result.ok) {
        log_msg("WARN", "Rejected server command: " + result.reason + " - " + result.detail);
        if (auto ack = validator_.make_ack(result)) send_fn(*ack);
        return;
    }

    const json& cmd = result.message;
    long long cmd_id = cmd.at("cmd_id").get<long long>();

    // 3. Duplicate-safe handling (critical for repeated STOP every 250 ms)
    // Only the same command with the same cmd_id within DUPLICATE_WINDOW_S is a duplicate.
    // A restarted UI counts from 1 again, so an old cmd_id must not hide a new STOP.
    {
        std::lock_guard<std::mutex> lock(ack_cache_mutex_);
        auto it = ack_cache_map_.find(cmd_id);
        const auto now = std::chrono::steady_clock::now();
        if (it != ack_cache_map_.end() && it->second->cmd == cmd &&
            std::chrono::duration<double>(now - it->second->executed_at).count() < DUPLICATE_WINDOW_S) {
            json cached_ack = it->second->ack;
            send_fn(cached_ack);
            return;
        }
    }

    // 4. Dispatch to onboard handler
    CommandOutcome outcome{false, std::string("no_handler")};
    if (on_command_) {
        try {
            outcome = on_command_(cmd);
        } catch (const std::exception& e) {
            log_msg("ERROR", "Onboard command handler error for cmd_id=" + std::to_string(cmd_id) + ": " + e.what());
            outcome = {false, std::string("internal_error")};
        }
    }

    json ack = {
        {"type", "ack"},
        {"cmd_id", cmd_id},
        {"ok", outcome.ok},
    };
    if (outcome.reason) ack["reason"] = *outcome.reason;
    else ack["reason"] = nullptr;

    const bool is_command = (cmd.value("type", "") == "COMMAND");
    cache_ack(cmd_id, cmd, ack, is_command);
    {
        std::lock_guard<std::mutex> sl(stats_mutex_);
        stats_.commands_handled++;
    }
    send_fn(ack);
}

bool VehicleLink::sleep_while(double seconds, const std::function<bool()>& keep_waiting) {
    auto dur = std::chrono::duration<double>(std::max(0.0, seconds));
    std::unique_lock<std::mutex> lock(state_mutex_);
    return !state_cv_.wait_for(lock, dur, [&] { return !keep_waiting(); });
}

void VehicleLink::run() {
    if (stop_requested_.load()) return;
    running_.store(true);
    if (stop_requested_.load()) {
        running_.store(false);
        return;
    }

    auto keep_running = [&] { return running_.load() && !stop_requested_.load(); };
    double backoff = BACKOFF_INITIAL_S;
    bool first_attempt = true;

    std::string display_url = ws_url_.substr(0, ws_url_.find('?'));

    while (keep_running()) {
        WsClient ws(active_fd_);
        std::string err;
        log_msg("INFO", "Connecting to " + display_url + " ...");

        if (ws.connect(ws_url_, err)) {
            if (!keep_running()) {
                ws.close();
                break;
            }
            last_rx_ms_.store(std::chrono::duration_cast<std::chrono::milliseconds>(
                                  std::chrono::steady_clock::now().time_since_epoch()).count());
            connected_.store(true);
            backoff = BACKOFF_INITIAL_S;
            if (!first_attempt) {
                std::lock_guard<std::mutex> sl(stats_mutex_);
                stats_.reconnects++;
            }
            first_attempt = false;

            size_t buffered = 0;
            {
                std::lock_guard<std::mutex> el(event_mutex_);
                buffered = event_buffer_.size();
            }
            log_msg("INFO", "Connected to server (buffered events: " + std::to_string(buffered) + ")");

            std::atomic<bool> session_alive{true};
            auto abort_session = [&] {
                if (session_alive.exchange(false)) {
                    ws.close();
                    event_cv_.notify_all();
                    state_cv_.notify_all();
                }
            };

            auto send_json = [&](const json& payload) -> bool {
                if (!ws.send_text(payload.dump())) {
                    abort_session();
                    return false;
                }
                return true;
            };

            // Worker 1: flush buffered offline events + send new ones immediately
            std::thread event_thread([&] {
                while (keep_running() && session_alive.load()) {
                    json evt;
                    {
                        std::unique_lock<std::mutex> lock(event_mutex_);
                        event_cv_.wait(lock, [&] {
                            return !event_buffer_.empty() || !keep_running() || !session_alive.load();
                        });
                        if (!keep_running() || !session_alive.load()) break;
                        evt = std::move(event_buffer_.front());
                        event_buffer_.pop_front();
                    }
                    if (!send_json(evt)) {
                        // Put back at the front so it is not lost on disconnect
                        std::lock_guard<std::mutex> lock(event_mutex_);
                        event_buffer_.push_front(std::move(evt));
                        break;
                    }
                    std::lock_guard<std::mutex> sl(stats_mutex_);
                    stats_.events_sent++;
                }
            });

            // Worker 2: telemetry at 20-30 Hz
            std::thread telemetry_thread([&] {
                while (keep_running() && session_alive.load()) {
                    auto t0 = std::chrono::steady_clock::now();
                    if (auto pkt = build_telemetry()) {
                        if (!send_json(*pkt)) break;
                        std::lock_guard<std::mutex> sl(stats_mutex_);
                        stats_.telemetry_sent++;
                    }
                    double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
                    sleep_while(telemetry_period_s_ - elapsed,
                                [&] { return keep_running() && session_alive.load(); });
                }
            });

            // Worker 3: heartbeat at 1 Hz
            std::thread heartbeat_thread([&] {
                while (keep_running() && session_alive.load()) {
                    json hw = get_hw_ ? get_hw_() : json::object();
                    json hb = {
                        {"type", "heartbeat"},
                        {"source", source_},
                        {"seq", next_seq("heartbeat")},
                        {"t", mission_time(hw)},
                    };
                    if (!send_json(hb)) break;
                    {
                        std::lock_guard<std::mutex> sl(stats_mutex_);
                        stats_.heartbeats_sent++;
                    }
                    sleep_while(HEARTBEAT_INTERVAL_S,
                                [&] { return keep_running() && session_alive.load(); });
                }
            });

            // Receive loop runs on the current thread
            std::string raw_msg;
            while (keep_running() && session_alive.load()) {
                if (!ws.recv_text(raw_msg, session_alive)) break;
                handle_incoming(raw_msg, [&](const json& reply) { send_json(reply); });
            }

            abort_session();
            event_thread.join();
            telemetry_thread.join();
            heartbeat_thread.join();

            connected_.store(false);
            if (keep_running()) log_msg("WARN", "Connection closed");
        } else {
            log_msg("WARN", "Connect failed: " + err);
        }

        if (!keep_running()) break;

        std::ostringstream oss;
        oss << std::fixed << std::setprecision(1) << "Reconnecting in " << backoff << "s ...";
        log_msg("INFO", oss.str());

        sleep_while(backoff, keep_running);
        backoff = std::min(backoff * 2.0, BACKOFF_MAX_S);
    }
    running_.store(false);
}

double VehicleLink::seconds_since_rx() const {
    long long last = last_rx_ms_.load();
    if (last < 0) return 1e9;
    long long now = std::chrono::duration_cast<std::chrono::milliseconds>(
                        std::chrono::steady_clock::now().time_since_epoch()).count();
    return static_cast<double>(now - last) / 1000.0;
}

void VehicleLink::stop() {
    stop_requested_.store(true);
    running_.store(false);
    int fd = active_fd_.load();
    if (fd >= 0) ::shutdown(fd, SHUT_RDWR);
    event_cv_.notify_all();
    state_cv_.notify_all();
}

}  // namespace sheriff
