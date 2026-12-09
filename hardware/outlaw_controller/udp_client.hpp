#pragma once

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#ifdef _WIN32
  #ifndef WIN32_LEAN_AND_MEAN
    #define WIN32_LEAN_AND_MEAN
  #endif
  #ifndef NOMINMAX
    #define NOMINMAX
  #endif
  #include <winsock2.h>
  #include <ws2tcpip.h>
  using socket_t = SOCKET;
  constexpr socket_t kInvalidSocket = INVALID_SOCKET;
#else
  #include <arpa/inet.h>
  #include <fcntl.h>
  #include <netdb.h>
  #include <sys/socket.h>
  #include <unistd.h>
  using socket_t = int;
  constexpr socket_t kInvalidSocket = -1;
#endif

struct OutlawStatus {
    int applied_l = 0;
    int applied_r = 0;
    int rssi_dbm  = 0;
    bool watchdog = false;
    uint32_t seq  = 0;
};

class UdpClient {
public:
    UdpClient() {
#ifdef _WIN32
        WSADATA wsa{};
        wsa_ok_ = (WSAStartup(MAKEWORD(2, 2), &wsa) == 0);
#endif
    }

    ~UdpClient() {
        disconnect();
#ifdef _WIN32
        if (wsa_ok_) WSACleanup();
#endif
    }

    bool connect(const char* host, int port) {
        disconnect();
        last_error_.clear();

        addrinfo hints{};
        hints.ai_family   = AF_INET;
        hints.ai_socktype = SOCK_DGRAM;

        char port_str[16];
        std::snprintf(port_str, sizeof(port_str), "%d", port);

        addrinfo* res = nullptr;
        if (getaddrinfo(host, port_str, &hints, &res) != 0 || !res) {
            last_error_ = "Adres cozulmedi (Wi-Fi / outlaw.local kontrol et)";
            return false;
        }

        sock_ = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (sock_ == kInvalidSocket) {
            freeaddrinfo(res);
            last_error_ = "UDP soketi acilamadi";
            return false;
        }

        // Non-blocking mod: arayuz hic donmaz
#ifdef _WIN32
        u_long mode = 1;
        ioctlsocket(sock_, FIONBIO, &mode);
#else
        int flags = fcntl(sock_, F_GETFL, 0);
        fcntl(sock_, F_SETFL, flags | O_NONBLOCK);
#endif

        std::memcpy(&target_, res->ai_addr, sizeof(sockaddr_in));
        char ip_buf[INET_ADDRSTRLEN]{};
        inet_ntop(AF_INET, &target_.sin_addr, ip_buf, sizeof(ip_buf));
        resolved_ip_ = ip_buf;

        freeaddrinfo(res);
        connected_ = true;
        return true;
    }

    void disconnect() {
        if (sock_ != kInvalidSocket) {
#ifdef _WIN32
            closesocket(sock_);
#else
            close(sock_);
#endif
            sock_ = kInvalidSocket;
        }
        connected_ = false;
        resolved_ip_.clear();
    }

    bool is_connected() const { return connected_; }
    const std::string& resolved_ip() const { return resolved_ip_; }
    const std::string& last_error() const { return last_error_; }

    bool send_drive(int throttle, int steer, bool estop, uint32_t seq) {
        if (!connected_) return false;
        char buf[128];
        int n = std::snprintf(
            buf, sizeof(buf),
            "{\"throttle\":%d,\"steer\":%d,\"estop\":%d,\"seq\":%u}",
            throttle, steer, estop ? 1 : 0, seq
        );
        return send_raw(buf, n);
    }

    bool send_tune(int max_pwm, int ramp, float pivot, float drive,
                   float l_trim, float r_trim, uint32_t seq) {
        if (!connected_) return false;
        char buf[192];
        int n = std::snprintf(
            buf, sizeof(buf),
            "{\"type\":\"tune\",\"max_pwm\":%d,\"ramp\":%d,\"pivot\":%.2f,"
            "\"drive\":%.2f,\"l_trim\":%.2f,\"r_trim\":%.2f,\"seq\":%u}",
            max_pwm, ramp, pivot, drive, l_trim, r_trim, seq
        );
        return send_raw(buf, n);
    }

    bool poll_status(OutlawStatus& out) {
        if (!connected_) return false;
        bool got_any = false;
        char buf[256];

        for (;;) {
            sockaddr_in from{};
#ifdef _WIN32
            int from_len = sizeof(from);
            int n = recvfrom(sock_, buf, sizeof(buf) - 1, 0,
                             reinterpret_cast<sockaddr*>(&from), &from_len);
#else
            socklen_t from_len = sizeof(from);
            int n = static_cast<int>(recvfrom(sock_, buf, sizeof(buf) - 1, 0,
                             reinterpret_cast<sockaddr*>(&from), &from_len));
#endif
            if (n <= 0) break;
            buf[n] = '\0';

            int l = 0, r = 0, rssi = 0, wd = 0, seq = 0;
            if (parse_int(buf, "l", l))    out.applied_l = l;
            if (parse_int(buf, "r", r))    out.applied_r = r;
            if (parse_int(buf, "rssi", rssi)) out.rssi_dbm = rssi;
            if (parse_int(buf, "wd", wd))  out.watchdog = (wd != 0);
            if (parse_int(buf, "seq", seq)) out.seq = static_cast<uint32_t>(seq);
            got_any = true;
        }
        return got_any;
    }

private:
    bool send_raw(const char* data, int len) {
        if (len <= 0) return false;
        int sent = static_cast<int>(sendto(
            sock_, data, static_cast<size_t>(len), 0,
            reinterpret_cast<const sockaddr*>(&target_), sizeof(target_)
        ));
        return sent == len;
    }

    static bool parse_int(const char* json, const char* key, int& val) {
        char pattern[48];
        std::snprintf(pattern, sizeof(pattern), "\"%s\":", key);
        const char* p = std::strstr(json, pattern);
        if (!p) return false;
        p += std::strlen(pattern);
        while (*p == ' ' || *p == '\t') ++p;
        char* end = nullptr;
        long parsed = std::strtol(p, &end, 10);
        if (end == p) return false;
        val = static_cast<int>(parsed);
        return true;
    }

    socket_t    sock_      = kInvalidSocket;
    sockaddr_in target_{};
    bool        connected_ = false;
    std::string resolved_ip_;
    std::string last_error_;
#ifdef _WIN32
    bool        wsa_ok_    = false;
#endif
};