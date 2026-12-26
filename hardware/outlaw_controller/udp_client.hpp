#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
  #ifndef WIN32_LEAN_AND_MEAN
    #define WIN32_LEAN_AND_MEAN
  #endif
  #ifndef NOMINMAX
    #define NOMINMAX
  #endif
  #include <winsock2.h>
  #include <ws2tcpip.h>
  #include <mswsock.h>
  #ifndef SIO_UDP_CONNRESET
    #define SIO_UDP_CONNRESET _WSAIOW(IOC_VENDOR, 12)
  #endif
  using socket_t = SOCKET;
  constexpr socket_t kInvalidSocket = INVALID_SOCKET;
#else
  #include <arpa/inet.h>
  #include <fcntl.h>
  #include <netdb.h>
  #include <netinet/in.h>
  #include <sys/select.h>
  #include <sys/socket.h>
  #include <sys/time.h>
  #include <unistd.h>
  using socket_t = int;
  constexpr socket_t kInvalidSocket = -1;
#endif

enum class ConnectionState {
    Disconnected,
    Connecting,
    Connected,
    Error
};

struct OutlawStatus {
    int         applied_l   = 0;
    int         applied_r   = 0;
    int         target_l    = 0;
    int         target_r    = 0;
    bool        has_targets = false;
    int         rssi_dbm    = 0;
    bool        watchdog    = false;
    uint32_t    seq         = 0;
    std::string mode; // "STA", "AP", or ""
    std::string ssid;
};

struct DiscoveredDevice {
    std::string ip;
    std::string mode; // "STA", "AP", or ""
    std::string ssid;
    int         rssi_dbm = 0;
};

struct TelemetrySnapshot {
    ConnectionState state = ConnectionState::Disconnected;
    bool            link_alive = false;
    std::string     resolved_ip;
    std::string     last_error;

    OutlawStatus status;
    double       rtt_ms      = 0.0;
    double       rtt_peak_ms = 0.0;
    float        loss_pct    = 0.0f;
    bool         wd_latched  = false;

    uint32_t    wifi_ack_counter = 0;
    bool        wifi_ack_ok      = false;
    std::string wifi_ack_msg;
};

class UdpClient {
public:
    using Clock     = std::chrono::steady_clock;
    using TimePoint = Clock::time_point;

    static constexpr int kTxPeriodMs      = 40;   // Steady 25 Hz
    static constexpr int kLinkTimeoutMs   = 1000;
    static constexpr int kRttPeakWindowMs = 3000;
    static constexpr int kWdLatchMs       = 2500;
    static constexpr int kLossGraceMs     = 150;
    static constexpr int kScanDurationMs  = 600;

    UdpClient() {
#ifdef _WIN32
        WSADATA wsa{};
        wsa_ok_ = (WSAStartup(MAKEWORD(2, 2), &wsa) == 0);
#endif
    }

    ~UdpClient() {
        disconnect();
        stop_scan();
#ifdef _WIN32
        if (wsa_ok_) WSACleanup();
#endif
    }

    UdpClient(const UdpClient&)            = delete;
    UdpClient& operator=(const UdpClient&) = delete;

    // Non-blocking async connect: resolves host/mDNS on background thread, then starts 25 Hz TX/RX loop.
    void connect_async(const std::string& host, int port) {
        disconnect();

        {
            std::lock_guard<std::mutex> lk(state_mtx_);
            state_       = ConnectionState::Connecting;
            resolved_ip_.clear();
            last_error_.clear();
            status_      = OutlawStatus{};
            has_reply_   = false;
            rtt_ms_      = 0.0;
            rtt_history_.clear();
            wd_latch_until_ = TimePoint{};
            for (auto& slot : tx_ring_) slot = SentSlot{};
            tx_ring_head_ = 0;
            for (auto& slot : rtt_ring_) slot = RttSlot{};
        }

        {
            std::lock_guard<std::mutex> lk(cmd_mtx_);
            pending_cmds_.clear();
            urgent_tx_     = false;
            urgent_estop_  = false;
            stop_io_       = false;
        }

        io_thread_ = std::thread(&UdpClient::io_worker, this, host, port);
    }

    // Cleanly stops TX/RX threads, sends 2x E-STOP packets before closing socket.
    void disconnect() {
        {
            std::lock_guard<std::mutex> lk(cmd_mtx_);
            stop_io_ = true;
        }
        rx_stop_.store(true, std::memory_order_release);
        cmd_cv_.notify_all();

        if (io_thread_.joinable()) {
            io_thread_.join();
        }

        std::lock_guard<std::mutex> lk(state_mtx_);
        state_ = ConnectionState::Disconnected;
        resolved_ip_.clear();
        has_reply_ = false;
    }

    bool is_connected() const {
        std::lock_guard<std::mutex> lk(state_mtx_);
        return state_ == ConnectionState::Connected;
    }

    ConnectionState connection_state() const {
        std::lock_guard<std::mutex> lk(state_mtx_);
        return state_;
    }

    // Called from UI thread every frame; wakes TX thread immediately if E-STOP is engaged.
    void set_drive_command(int throttle, int steer, bool estop) {
        bool wake_now = false;
        {
            std::lock_guard<std::mutex> lk(cmd_mtx_);
            bool estop_rising = (estop && !desired_estop_);
            desired_throttle_ = throttle;
            desired_steer_    = steer;
            desired_estop_    = estop;
            if (estop_rising) {
                urgent_tx_    = true;
                urgent_estop_ = true;
                wake_now      = true;
            }
        }
        if (wake_now) {
            cmd_cv_.notify_one();
        }
    }

    void send_tune(int max_pwm, int ramp, float pivot, float drive,
                   float l_trim, float r_trim) {
        uint32_t seq = next_seq_.fetch_add(1, std::memory_order_relaxed);
        char buf[224];
        int n = std::snprintf(
            buf, sizeof(buf),
            "{\"type\":\"tune\",\"max_pwm\":%d,\"ramp\":%d,\"pivot\":%.2f,"
            "\"drive\":%.2f,\"l_trim\":%.2f,\"r_trim\":%.2f,\"seq\":%u}",
            max_pwm, ramp, pivot, drive, l_trim, r_trim, seq
        );
        if (n > 0) {
            enqueue_urgent_packet(std::string(buf, static_cast<size_t>(n)));
        }
    }

    void send_wifi_config(const std::string& ssid, const std::string& pass) {
        uint32_t seq = next_seq_.fetch_add(1, std::memory_order_relaxed);
        std::string esc_ssid = json_escape(ssid);
        std::string esc_pass = json_escape(pass);
        std::string pkt;
        pkt.reserve(64 + esc_ssid.size() + esc_pass.size());
        pkt += "{\"type\":\"wifi\",\"ssid\":\"";
        pkt += esc_ssid;
        pkt += "\",\"pass\":\"";
        pkt += esc_pass;
        pkt += "\",\"seq\":";
        pkt += std::to_string(seq);
        pkt += "}";
        enqueue_urgent_packet(std::move(pkt));
    }

    void send_force_ap() {
        uint32_t seq = next_seq_.fetch_add(1, std::memory_order_relaxed);
        char buf[64];
        int n = std::snprintf(buf, sizeof(buf), "{\"type\":\"wifi_ap\",\"seq\":%u}", seq);
        if (n > 0) {
            enqueue_urgent_packet(std::string(buf, static_cast<size_t>(n)));
        }
    }

    // Non-blocking UDP broadcast discovery (~600 ms) on background thread.
    void start_scan(int port = 8888) {
        if (scan_running_.load(std::memory_order_acquire)) return;
        if (scan_thread_.joinable()) {
            scan_thread_.join();
        }
        {
            std::lock_guard<std::mutex> lk(scan_mtx_);
            scan_results_.clear();
            scan_done_ = false;
        }
        scan_abort_.store(false, std::memory_order_release);
        scan_running_.store(true, std::memory_order_release);
        scan_thread_ = std::thread(&UdpClient::scan_worker, this, port);
    }

    bool is_scanning() const {
        return scan_running_.load(std::memory_order_acquire);
    }

    // Returns true once when a scan completes, populating `out`.
    bool poll_scan_results(std::vector<DiscoveredDevice>& out) {
        std::lock_guard<std::mutex> lk(scan_mtx_);
        if (!scan_done_) return false;
        out        = scan_results_;
        scan_done_ = false;
        return true;
    }

    TelemetrySnapshot snapshot() const {
        TelemetrySnapshot snap;
        TimePoint now = Clock::now();

        std::lock_guard<std::mutex> lk(state_mtx_);
        snap.state       = state_;
        snap.resolved_ip = resolved_ip_;
        snap.last_error  = last_error_;
        snap.status      = status_;
        snap.rtt_ms      = rtt_ms_;

        if (state_ == ConnectionState::Connected && has_reply_) {
            auto age_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                now - last_reply_time_).count();
            snap.link_alive = (age_ms < kLinkTimeoutMs);
        }

        // Rolling 3-second peak RTT
        double peak = 0.0;
        for (const auto& sample : rtt_history_) {
            auto age_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                now - sample.first).count();
            if (age_ms <= kRttPeakWindowMs && sample.second > peak) {
                peak = sample.second;
            }
        }
        snap.rtt_peak_ms = (peak > 0.0) ? peak : rtt_ms_;

        // Sticky 2.5s watchdog latch
        snap.wd_latched = (wd_latch_until_ != TimePoint{} && now < wd_latch_until_);

        // Rolling packet loss over last 32 sent drive packets
        int total = 0;
        int lost  = 0;
        for (const auto& slot : tx_ring_) {
            if (!slot.valid) continue;
            auto age_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                now - slot.sent_at).count();
            if (slot.acked || age_ms >= kLossGraceMs) {
                ++total;
                if (!slot.acked) ++lost;
            }
        }
        snap.loss_pct = (total > 0) ? (100.0f * static_cast<float>(lost) / static_cast<float>(total)) : 0.0f;

        snap.wifi_ack_counter = wifi_ack_counter_;
        snap.wifi_ack_ok      = wifi_ack_ok_;
        snap.wifi_ack_msg     = wifi_ack_msg_;
        return snap;
    }

private:
    struct SentSlot {
        uint32_t  seq     = 0;
        TimePoint sent_at{};
        bool      acked   = false;
        bool      valid   = false;
    };

    struct RttSlot {
        uint32_t  seq = 0;
        TimePoint sent_at{};
    };

    void stop_scan() {
        scan_abort_.store(true, std::memory_order_release);
        if (scan_thread_.joinable()) {
            scan_thread_.join();
        }
        scan_running_.store(false, std::memory_order_release);
    }

    void enqueue_urgent_packet(std::string&& pkt) {
        {
            std::lock_guard<std::mutex> lk(cmd_mtx_);
            if (pending_cmds_.size() >= 16) {
                pending_cmds_.pop_front();
            }
            pending_cmds_.push_back(std::move(pkt));
            urgent_tx_ = true;
        }
        cmd_cv_.notify_one();
    }

    static void configure_udp_socket(socket_t sock) {
#ifdef _WIN32
        u_long mode = 1;
        ioctlsocket(sock, FIONBIO, &mode);
        // Disable ICMP Port Unreachable poisoning recvfrom() with WSAECONNRESET
        BOOL  bNewBehavior    = FALSE;
        DWORD dwBytesReturned = 0;
        WSAIoctl(sock, SIO_UDP_CONNRESET, &bNewBehavior, sizeof(bNewBehavior),
                 nullptr, 0, &dwBytesReturned, nullptr, nullptr);
#else
        int flags = fcntl(sock, F_GETFL, 0);
        if (flags >= 0) {
            fcntl(sock, F_SETFL, flags | O_NONBLOCK);
        }
#endif
    }

    static void close_socket(socket_t& sock) {
        if (sock != kInvalidSocket) {
#ifdef _WIN32
            closesocket(sock);
#else
            close(sock);
#endif
            sock = kInvalidSocket;
        }
    }

    static bool send_raw_to(socket_t sock, const sockaddr_in& dst, const char* data, int len) {
        if (sock == kInvalidSocket || len <= 0) return false;
#ifdef _WIN32
        int sent = sendto(sock, data, len, 0,
                          reinterpret_cast<const sockaddr*>(&dst), sizeof(dst));
#else
        int sent = static_cast<int>(sendto(sock, data, static_cast<size_t>(len), 0,
                          reinterpret_cast<const sockaddr*>(&dst), sizeof(dst)));
#endif
        return sent == len;
    }

    void send_drive_packet(socket_t sock, const sockaddr_in& dst,
                           int throttle, int steer, bool estop, bool track_stats) {
        uint32_t seq = next_seq_.fetch_add(1, std::memory_order_relaxed);
        char buf[128];
        int n = std::snprintf(
            buf, sizeof(buf),
            "{\"throttle\":%d,\"steer\":%d,\"estop\":%d,\"seq\":%u}",
            throttle, steer, estop ? 1 : 0, seq
        );
        if (n <= 0) return;

        TimePoint now = Clock::now();
        if (track_stats) {
            std::lock_guard<std::mutex> lk(state_mtx_);
            rtt_ring_[seq % rtt_ring_.size()] = RttSlot{seq, now};
            tx_ring_[tx_ring_head_]           = SentSlot{seq, now, false, true};
            tx_ring_head_                     = (tx_ring_head_ + 1) % tx_ring_.size();
        }
        send_raw_to(sock, dst, buf, n);
    }

    void io_worker(std::string host, int port) {
        // Phase 1: Async DNS / mDNS resolution
        addrinfo hints{};
        hints.ai_family   = AF_INET;
        hints.ai_socktype = SOCK_DGRAM;

        char port_str[16];
        std::snprintf(port_str, sizeof(port_str), "%d", port);

        addrinfo* res = nullptr;
        int gai_rc = getaddrinfo(host.c_str(), port_str, &hints, &res);

        // Check if caller cancelled while resolving
        {
            std::lock_guard<std::mutex> lk(cmd_mtx_);
            if (stop_io_) {
                if (res) freeaddrinfo(res);
                std::lock_guard<std::mutex> slk(state_mtx_);
                state_ = ConnectionState::Disconnected;
                return;
            }
        }

        if (gai_rc != 0 || !res) {
            if (res) freeaddrinfo(res);
            std::lock_guard<std::mutex> slk(state_mtx_);
            state_      = ConnectionState::Error;
            last_error_ = "Host resolution failed (" + host + ")";
            return;
        }

        sockaddr_in target{};
        std::memcpy(&target, res->ai_addr, sizeof(sockaddr_in));
        char ip_buf[INET_ADDRSTRLEN]{};
        inet_ntop(AF_INET, &target.sin_addr, ip_buf, sizeof(ip_buf));
        freeaddrinfo(res);

        // Phase 2: Open non-blocking UDP socket with Winsock CONNRESET fix
        socket_t sock = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (sock == kInvalidSocket) {
            std::lock_guard<std::mutex> slk(state_mtx_);
            state_      = ConnectionState::Error;
            last_error_ = "Failed to open UDP socket";
            return;
        }
        configure_udp_socket(sock);

        {
            std::lock_guard<std::mutex> slk(state_mtx_);
            resolved_ip_ = ip_buf;
            state_       = ConnectionState::Connected;
        }

        // Phase 3: Launch dedicated RX thread for sub-ms accurate RTT & telemetry
        rx_stop_.store(false, std::memory_order_release);
        std::thread rx_thread(&UdpClient::rx_loop, this, sock);

        // Steady 25 Hz (40 ms) TX loop with immediate urgent wakeup
        const auto period = std::chrono::milliseconds(kTxPeriodMs);
        TimePoint  next_tx = Clock::now();

        for (;;) {
            std::deque<std::string> cmds_to_send;
            int  throttle    = 0;
            int  steer       = 0;
            bool estop       = false;
            bool send_urgent_estop = false;
            bool should_stop = false;

            {
                std::unique_lock<std::mutex> lk(cmd_mtx_);
                cmd_cv_.wait_until(lk, next_tx, [this]() {
                    return stop_io_ || urgent_tx_;
                });

                should_stop = stop_io_;
                if (!should_stop) {
                    if (!pending_cmds_.empty()) {
                        cmds_to_send.swap(pending_cmds_);
                    }
                    send_urgent_estop = urgent_estop_;
                    urgent_tx_        = false;
                    urgent_estop_     = false;
                    throttle          = desired_throttle_;
                    steer             = desired_steer_;
                    estop             = desired_estop_;
                }
            }

            if (should_stop) break;

            // Flush any urgent control packets (Tune, Wi-Fi, Force AP) immediately
            for (const auto& pkt : cmds_to_send) {
                send_raw_to(sock, target, pkt.c_str(), static_cast<int>(pkt.size()));
            }

            TimePoint now = Clock::now();
            if (send_urgent_estop) {
                send_drive_packet(sock, target, 0, 0, true, true);
                next_tx = now + period;
            } else if (now >= next_tx) {
                send_drive_packet(sock, target, throttle, steer, estop, true);
                next_tx += period;
                if (now - next_tx > std::chrono::milliseconds(120)) {
                    next_tx = now + period;
                }
            }
        }

        // Phase 4: Clean shutdown - send 2x E-STOP packets before closing socket
        send_drive_packet(sock, target, 0, 0, true, false);
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        send_drive_packet(sock, target, 0, 0, true, false);

        rx_stop_.store(true, std::memory_order_release);
        if (rx_thread.joinable()) {
            rx_thread.join();
        }
        close_socket(sock);

        std::lock_guard<std::mutex> slk(state_mtx_);
        state_      = ConnectionState::Disconnected;
        has_reply_  = false;
    }

    void rx_loop(socket_t sock) {
        char buf[512];
        while (!rx_stop_.load(std::memory_order_acquire)) {
            fd_set readfds;
            FD_ZERO(&readfds);
            FD_SET(sock, &readfds);

            timeval tv{};
            tv.tv_sec  = 0;
            tv.tv_usec = 15000; // 15 ms wakeup cadence for clean shutdown

#ifdef _WIN32
            int ready = select(0, &readfds, nullptr, nullptr, &tv);
#else
            int ready = select(sock + 1, &readfds, nullptr, nullptr, &tv);
#endif
            if (ready <= 0) continue;

            for (;;) {
                sockaddr_in from{};
#ifdef _WIN32
                int from_len = sizeof(from);
                int n = recvfrom(sock, buf, static_cast<int>(sizeof(buf) - 1), 0,
                                 reinterpret_cast<sockaddr*>(&from), &from_len);
#else
                socklen_t from_len = sizeof(from);
                int n = static_cast<int>(recvfrom(sock, buf, sizeof(buf) - 1, 0,
                                 reinterpret_cast<sockaddr*>(&from), &from_len));
#endif
                if (n <= 0) break;
                buf[n] = '\0';
                handle_rx_packet(buf, Clock::now());
            }
        }
    }

    void handle_rx_packet(const char* buf, TimePoint now) {
        std::string type;
        parse_string(buf, "type", type);

        if (type == "wifi_ack") {
            bool ok = false;
            parse_bool_or_int(buf, "ok", ok);
            std::string msg;
            parse_string(buf, "msg", msg);
            std::string mode;
            parse_string(buf, "mode", mode);
            std::string ssid;
            parse_string(buf, "ssid", ssid);

            if (msg.empty()) {
                if (ok) {
                    if (mode == "AP") msg = "Switching to AP mode (OUTLAW-SETUP @ 192.168.4.1)";
                    else if (!ssid.empty()) msg = "Wi-Fi saved, connecting to " + ssid;
                    else msg = "Wi-Fi configuration accepted by OUTLAW";
                } else {
                    msg = "Wi-Fi configuration rejected by OUTLAW";
                }
            }

            std::lock_guard<std::mutex> lk(state_mtx_);
            wifi_ack_ok_      = ok;
            wifi_ack_msg_     = msg;
            wifi_ack_counter_ += 1;
            last_reply_time_  = now;
            has_reply_        = true;
            if (!mode.empty()) status_.mode = mode;
            if (!ssid.empty()) status_.ssid = ssid;
            return;
        }

        if (type == "pong") {
            std::string mode, ssid;
            parse_string(buf, "mode", mode);
            parse_string(buf, "ssid", ssid);
            int rssi = 0;
            bool has_rssi = parse_int(buf, "rssi", rssi);

            std::lock_guard<std::mutex> lk(state_mtx_);
            if (!mode.empty()) status_.mode = mode;
            if (!ssid.empty()) status_.ssid = ssid;
            if (has_rssi)      status_.rssi_dbm = rssi;
            last_reply_time_ = now;
            has_reply_       = true;
            return;
        }

        // Standard status / telemetry reply
        int l = 0, r = 0, tl = 0, tr = 0, rssi = 0, wd = 0, seq_i = 0;
        bool has_l    = parse_int(buf, "l", l);
        bool has_r    = parse_int(buf, "r", r);
        bool has_tl   = parse_int(buf, "tl", tl);
        bool has_tr   = parse_int(buf, "tr", tr);
        bool has_rssi = parse_int(buf, "rssi", rssi);
        bool has_wd   = parse_int(buf, "wd", wd);
        bool has_seq  = parse_int(buf, "seq", seq_i);
        std::string mode, ssid;
        parse_string(buf, "mode", mode);
        parse_string(buf, "ssid", ssid);

        if (!has_l && !has_r && !has_seq && !has_rssi) return;

        std::lock_guard<std::mutex> lk(state_mtx_);
        if (has_l)         status_.applied_l = l;
        if (has_r)         status_.applied_r = r;
        if (has_tl)        status_.target_l  = tl;
        if (has_tr)        status_.target_r  = tr;
        if (has_tl || has_tr) status_.has_targets = true;
        if (has_rssi)      status_.rssi_dbm  = rssi;
        if (has_wd) {
            status_.watchdog = (wd != 0);
            if (wd != 0) {
                wd_latch_until_ = now + std::chrono::milliseconds(kWdLatchMs);
            }
        }
        if (!mode.empty()) status_.mode = mode;
        if (!ssid.empty()) status_.ssid = ssid;

        last_reply_time_ = now;
        has_reply_       = true;

        if (has_seq && seq_i > 0) {
            uint32_t seq = static_cast<uint32_t>(seq_i);
            status_.seq  = seq;

            // Mark packet ACKed in rolling loss window
            for (auto& slot : tx_ring_) {
                if (slot.valid && slot.seq == seq) {
                    slot.acked = true;
                    break;
                }
            }

            // Compute sub-ms RTT and update 3s rolling peak buffer
            const auto& rslot = rtt_ring_[seq % rtt_ring_.size()];
            if (rslot.seq == seq) {
                double rtt = std::chrono::duration<double, std::milli>(now - rslot.sent_at).count();
                if (rtt >= 0.0 && rtt < 2000.0) {
                    rtt_ms_ = rtt;
                    rtt_history_.push_back({now, rtt});
                    while (!rtt_history_.empty()) {
                        auto age_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                            now - rtt_history_.front().first).count();
                        if (age_ms > kRttPeakWindowMs) {
                            rtt_history_.pop_front();
                        } else {
                            break;
                        }
                    }
                }
            }
        }
    }

    void scan_worker(int port) {
        std::vector<DiscoveredDevice> found;

        socket_t s = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (s != kInvalidSocket) {
            int bcast = 1;
#ifdef _WIN32
            setsockopt(s, SOL_SOCKET, SO_BROADCAST,
                       reinterpret_cast<const char*>(&bcast), sizeof(bcast));
#else
            setsockopt(s, SOL_SOCKET, SO_BROADCAST, &bcast, sizeof(bcast));
#endif
            configure_udp_socket(s);

            sockaddr_in bind_addr{};
            bind_addr.sin_family      = AF_INET;
            bind_addr.sin_addr.s_addr = htonl(INADDR_ANY);
            bind_addr.sin_port        = 0;
            ::bind(s, reinterpret_cast<const sockaddr*>(&bind_addr), sizeof(bind_addr));

            sockaddr_in bcast_dst{};
            bcast_dst.sin_family      = AF_INET;
            bcast_dst.sin_port        = htons(static_cast<uint16_t>(port));
            bcast_dst.sin_addr.s_addr = htonl(INADDR_BROADCAST);

            constexpr const char* kPing = "{\"type\":\"ping\",\"seq\":0}";
            const int ping_len = static_cast<int>(std::strlen(kPing));

            TimePoint start    = Clock::now();
            TimePoint deadline = start + std::chrono::milliseconds(kScanDurationMs);
            bool sent_second   = false;

            send_raw_to(s, bcast_dst, kPing, ping_len);

            char buf[512];
            while (!scan_abort_.load(std::memory_order_acquire)) {
                TimePoint now = Clock::now();
                if (now >= deadline) break;

                if (!sent_second && (now - start) >= std::chrono::milliseconds(200)) {
                    send_raw_to(s, bcast_dst, kPing, ping_len);
                    sent_second = true;
                }

                fd_set readfds;
                FD_ZERO(&readfds);
                FD_SET(s, &readfds);

                auto rem_ms = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count();
                long wait_ms = std::min<long>(static_cast<long>(rem_ms), 25L);
                if (wait_ms < 1) wait_ms = 1;

                timeval tv{};
                tv.tv_sec  = 0;
                tv.tv_usec = static_cast<long>(wait_ms * 1000L);

#ifdef _WIN32
                int ready = select(0, &readfds, nullptr, nullptr, &tv);
#else
                int ready = select(s + 1, &readfds, nullptr, nullptr, &tv);
#endif
                if (ready <= 0) continue;

                for (;;) {
                    sockaddr_in from{};
#ifdef _WIN32
                    int from_len = sizeof(from);
                    int n = recvfrom(s, buf, static_cast<int>(sizeof(buf) - 1), 0,
                                     reinterpret_cast<sockaddr*>(&from), &from_len);
#else
                    socklen_t from_len = sizeof(from);
                    int n = static_cast<int>(recvfrom(s, buf, sizeof(buf) - 1, 0,
                                     reinterpret_cast<sockaddr*>(&from), &from_len));
#endif
                    if (n <= 0) break;
                    buf[n] = '\0';

                    std::string type;
                    parse_string(buf, "type", type);
                    int dummy = 0;
                    bool is_outlaw = (type == "pong") || parse_int(buf, "rssi", dummy) || parse_int(buf, "l", dummy);
                    if (!is_outlaw) continue;

                    DiscoveredDevice dev;
                    if (!parse_string(buf, "ip", dev.ip) || dev.ip.empty()) {
                        char ip_buf[INET_ADDRSTRLEN]{};
                        inet_ntop(AF_INET, &from.sin_addr, ip_buf, sizeof(ip_buf));
                        dev.ip = ip_buf;
                    }
                    parse_string(buf, "mode", dev.mode);
                    parse_string(buf, "ssid", dev.ssid);
                    parse_int(buf, "rssi", dev.rssi_dbm);

                    auto it = std::find_if(found.begin(), found.end(),
                        [&](const DiscoveredDevice& d) { return d.ip == dev.ip; });
                    if (it == found.end()) {
                        found.push_back(std::move(dev));
                    } else {
                        if (!dev.mode.empty()) it->mode = dev.mode;
                        if (!dev.ssid.empty()) it->ssid = dev.ssid;
                        if (dev.rssi_dbm != 0) it->rssi_dbm = dev.rssi_dbm;
                    }
                }
            }
            close_socket(s);
        }

        {
            std::lock_guard<std::mutex> lk(scan_mtx_);
            scan_results_ = std::move(found);
            scan_done_    = true;
        }
        scan_running_.store(false, std::memory_order_release);
    }

    static std::string json_escape(const std::string& in) {
        std::string out;
        out.reserve(in.size() + 8);
        for (unsigned char c : in) {
            switch (c) {
                case '\"': out += "\\\""; break;
                case '\\': out += "\\\\"; break;
                case '\b': out += "\\b";  break;
                case '\f': out += "\\f";  break;
                case '\n': out += "\\n";  break;
                case '\r': out += "\\r";  break;
                case '\t': out += "\\t";  break;
                default:
                    if (c >= 0x20) {
                        out.push_back(static_cast<char>(c));
                    }
                    break;
            }
        }
        return out;
    }

    static const char* find_json_value(const char* json, const char* key) {
        char pattern[48];
        std::snprintf(pattern, sizeof(pattern), "\"%s\"", key);
        const size_t pat_len = std::strlen(pattern);
        const char* p = json;
        while ((p = std::strstr(p, pattern)) != nullptr) {
            p += pat_len;
            while (*p == ' ' || *p == '\t') ++p;
            if (*p == ':') {
                ++p;
                while (*p == ' ' || *p == '\t') ++p;
                return p;
            }
        }
        return nullptr;
    }

    static bool parse_int(const char* json, const char* key, int& val) {
        const char* p = find_json_value(json, key);
        if (!p) return false;
        char* end = nullptr;
        long parsed = std::strtol(p, &end, 10);
        if (end == p) return false;
        val = static_cast<int>(parsed);
        return true;
    }

    static bool parse_bool_or_int(const char* json, const char* key, bool& val) {
        const char* p = find_json_value(json, key);
        if (!p) return false;
        if (std::strncmp(p, "true", 4) == 0)  { val = true;  return true; }
        if (std::strncmp(p, "false", 5) == 0) { val = false; return true; }
        char* end = nullptr;
        long parsed = std::strtol(p, &end, 10);
        if (end == p) return false;
        val = (parsed != 0);
        return true;
    }

    static bool parse_string(const char* json, const char* key, std::string& out) {
        const char* p = find_json_value(json, key);
        if (!p || *p != '\"') return false;
        ++p;
        out.clear();
        while (*p && *p != '\"') {
            if (*p == '\\' && *(p + 1)) {
                ++p;
                switch (*p) {
                    case '\"': out.push_back('\"'); break;
                    case '\\': out.push_back('\\'); break;
                    case 'n':  out.push_back('\n'); break;
                    case 'r':  out.push_back('\r'); break;
                    case 't':  out.push_back('\t'); break;
                    default:   out.push_back(*p);   break;
                }
            } else {
                out.push_back(*p);
            }
            ++p;
        }
        return (*p == '\"');
    }

    // Command state (protected by cmd_mtx_)
    mutable std::mutex      cmd_mtx_;
    std::condition_variable cmd_cv_;
    int                     desired_throttle_ = 0;
    int                     desired_steer_    = 0;
    bool                    desired_estop_    = false;
    bool                    urgent_tx_        = false;
    bool                    urgent_estop_     = false;
    bool                    stop_io_          = false;
    std::deque<std::string> pending_cmds_;

    // Telemetry & connection state (protected by state_mtx_)
    mutable std::mutex state_mtx_;
    ConnectionState    state_ = ConnectionState::Disconnected;
    std::string        resolved_ip_;
    std::string        last_error_;
    OutlawStatus       status_;
    bool               has_reply_ = false;
    TimePoint          last_reply_time_{};
    double             rtt_ms_ = 0.0;
    std::deque<std::pair<TimePoint, double>> rtt_history_;
    TimePoint          wd_latch_until_{};
    std::array<SentSlot, 32> tx_ring_{};
    size_t                   tx_ring_head_ = 0;
    std::array<RttSlot, 64>  rtt_ring_{};
    uint32_t           wifi_ack_counter_ = 0;
    bool               wifi_ack_ok_      = false;
    std::string        wifi_ack_msg_;

    // Threads & atomics
    std::atomic<uint32_t> next_seq_{1};
    std::atomic<bool>     rx_stop_{false};
    std::thread           io_thread_;

    // Discovery scan state
    mutable std::mutex            scan_mtx_;
    std::vector<DiscoveredDevice> scan_results_;
    bool                          scan_done_ = false;
    std::atomic<bool>             scan_running_{false};
    std::atomic<bool>             scan_abort_{false};
    std::thread                   scan_thread_;

#ifdef _WIN32
    bool wsa_ok_ = false;
#endif
};
