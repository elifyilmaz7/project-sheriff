#pragma once

#include <opencv2/opencv.hpp>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#ifndef _WIN32
#include <arpa/inet.h>
#include <cerrno>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#endif

// Lightweight zero-dependency HTTP MJPEG live-preview server for headless Raspberry Pi.
// Open http://<PI_IP>:<port>/ in any browser to view the annotated camera feed over Wi-Fi.
class MjpegServer {
public:
    explicit MjpegServer(int port = 8080, int jpeg_quality = 70)
        : port_(port), jpeg_quality_(jpeg_quality) {}

    ~MjpegServer() { stop(); }

    MjpegServer(const MjpegServer&) = delete;
    MjpegServer& operator=(const MjpegServer&) = delete;

    bool start() {
#ifdef _WIN32
        std::cerr << "Uyari: MJPEG stream yalnizca Linux / Raspberry Pi'da desteklenir.\n";
        return false;
#else
        listen_fd_ = ::socket(AF_INET, SOCK_STREAM, 0);
        if (listen_fd_ < 0) {
            std::cerr << "MJPEG socket olusturulamadi\n";
            return false;
        }
        int opt = 1;
        ::setsockopt(listen_fd_, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = INADDR_ANY;
        addr.sin_port = htons(static_cast<uint16_t>(port_));

        if (::bind(listen_fd_, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0) {
            std::cerr << "MJPEG port " << port_ << " baglanamadi (mesgul olabilir)\n";
            ::close(listen_fd_);
            listen_fd_ = -1;
            return false;
        }
        if (::listen(listen_fd_, 4) < 0) {
            std::cerr << "MJPEG listen hatasi\n";
            ::close(listen_fd_);
            listen_fd_ = -1;
            return false;
        }

        running_.store(true);
        accept_thread_ = std::thread(&MjpegServer::accept_loop, this);
        std::cout << "Canli kamera yayini aktif: http://<PI_IP>:" << port_ << "/\n";
        return true;
#endif
    }

    void stop() {
#ifndef _WIN32
        if (!running_.exchange(false)) return;
        cv_.notify_all();
        if (listen_fd_ >= 0) {
            ::shutdown(listen_fd_, SHUT_RDWR);
            ::close(listen_fd_);
            listen_fd_ = -1;
        }
        if (accept_thread_.joinable()) {
            accept_thread_.join();
        }
        std::vector<std::thread> to_join;
        {
            std::lock_guard<std::mutex> lk(clients_mtx_);
            to_join.swap(client_threads_);
        }
        for (auto& t : to_join) {
            if (t.joinable()) t.join();
        }
#endif
    }

    bool has_clients() const {
        return stream_clients_.load(std::memory_order_relaxed) > 0;
    }

    void publish(const cv::Mat& bgr_frame) {
        if (!running_.load(std::memory_order_relaxed) || !has_clients() || bgr_frame.empty()) {
            return;
        }
        std::vector<uint8_t> encoded;
        std::vector<int> params = {cv::IMWRITE_JPEG_QUALITY, jpeg_quality_};
        if (!cv::imencode(".jpg", bgr_frame, encoded, params)) {
            return;
        }
        {
            std::lock_guard<std::mutex> lk(frame_mtx_);
            latest_jpeg_.swap(encoded);
            ++frame_seq_;
        }
        cv_.notify_all();
    }

private:
#ifndef _WIN32
    static bool send_all(int fd, const void* data, size_t len) {
        const char* p = static_cast<const char*>(data);
        size_t sent = 0;
        while (sent < len) {
            ssize_t n = ::send(fd, p + sent, len - sent, MSG_NOSIGNAL);
            if (n < 0) {
                if (errno == EINTR) continue;
                return false;
            }
            if (n == 0) return false;
            sent += static_cast<size_t>(n);
        }
        return true;
    }

    void accept_loop() {
        while (running_.load(std::memory_order_relaxed)) {
            pollfd pfd{};
            pfd.fd = listen_fd_;
            pfd.events = POLLIN;
            int pr = ::poll(&pfd, 1, 200);
            if (pr <= 0) continue;

            sockaddr_in cli{};
            socklen_t clilen = sizeof(cli);
            int cfd = ::accept(listen_fd_, reinterpret_cast<sockaddr*>(&cli), &clilen);
            if (cfd < 0) continue;

            timeval tv{};
            tv.tv_sec = 2;
            tv.tv_usec = 0;
            ::setsockopt(cfd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
            ::setsockopt(cfd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

            std::lock_guard<std::mutex> lk(clients_mtx_);
            client_threads_.emplace_back(&MjpegServer::handle_client, this, cfd);
        }
    }

    void handle_client(int cfd) {
        char req[1024];
        ssize_t n = ::recv(cfd, req, sizeof(req) - 1, 0);
        if (n <= 0) {
            ::close(cfd);
            return;
        }
        req[n] = '\0';

        if (std::strstr(req, "GET /stream") != nullptr) {
            const char* hdr =
                "HTTP/1.1 200 OK\r\n"
                "Content-Type: multipart/x-mixed-replace; boundary=frame\r\n"
                "Cache-Control: no-cache, no-store, must-revalidate\r\n"
                "Pragma: no-cache\r\n"
                "Connection: close\r\n\r\n";
            if (!send_all(cfd, hdr, std::strlen(hdr))) {
                ::close(cfd);
                return;
            }

            stream_clients_.fetch_add(1, std::memory_order_relaxed);
            uint64_t last_seq = 0;
            std::vector<uint8_t> jpeg;
            while (running_.load(std::memory_order_relaxed)) {
                {
                    std::unique_lock<std::mutex> lk(frame_mtx_);
                    cv_.wait_for(lk, std::chrono::milliseconds(250), [&] {
                        return !running_.load(std::memory_order_relaxed) || frame_seq_ != last_seq;
                    });
                    if (!running_.load(std::memory_order_relaxed)) break;
                    if (frame_seq_ == last_seq || latest_jpeg_.empty()) continue;
                    last_seq = frame_seq_;
                    jpeg = latest_jpeg_;
                }

                char part_hdr[128];
                int hlen = std::snprintf(
                    part_hdr, sizeof(part_hdr),
                    "--frame\r\nContent-Type: image/jpeg\r\nContent-Length: %zu\r\n\r\n",
                    jpeg.size());
                if (hlen <= 0 ||
                    !send_all(cfd, part_hdr, static_cast<size_t>(hlen)) ||
                    !send_all(cfd, jpeg.data(), jpeg.size()) ||
                    !send_all(cfd, "\r\n", 2)) {
                    break;
                }
            }
            stream_clients_.fetch_sub(1, std::memory_order_relaxed);
        } else {
            const char* body =
                "<!doctype html><html><head><meta charset='utf-8'>"
                "<title>SHERIFF Live Camera</title>"
                "<style>body{margin:0;background:#111;color:#eee;font-family:sans-serif;"
                "display:flex;flex-direction:column;align-items:center;justify-content:center;min-height:100vh}"
                "img{max-width:96vw;max-height:88vh;border:2px solid #2d7;border-radius:6px}</style>"
                "</head><body><h3 style='margin:8px 0'>SHERIFF Live Vision</h3>"
                "<img src='/stream'></body></html>";
            char resp[768];
            int rlen = std::snprintf(
                resp, sizeof(resp),
                "HTTP/1.1 200 OK\r\nContent-Type: text/html; charset=utf-8\r\n"
                "Content-Length: %zu\r\nConnection: close\r\n\r\n%s",
                std::strlen(body), body);
            if (rlen > 0) {
                send_all(cfd, resp, static_cast<size_t>(rlen));
            }
        }
        ::close(cfd);
    }
#endif

    int port_ = 8080;
    int jpeg_quality_ = 70;
    int listen_fd_ = -1;
    std::atomic<bool> running_{false};
    std::atomic<int> stream_clients_{0};

    std::mutex frame_mtx_;
    std::condition_variable cv_;
    std::vector<uint8_t> latest_jpeg_;
    uint64_t frame_seq_ = 0;

    std::thread accept_thread_;
    std::mutex clients_mtx_;
    std::vector<std::thread> client_threads_;
};
