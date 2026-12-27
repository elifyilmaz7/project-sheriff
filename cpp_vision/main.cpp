#include "types.h"
#include "camera.h"
#include "yolo_detector.h"
#include "kalman_tracker.h"
#include "display.h"
#include "mjpeg_server.h"

#include "control_config.h"
#include "esp32_serial.h"
#include "sheriff_controller.h"
#include "server_bridge.h"

#include <algorithm>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <memory>
#include <string>
#include <thread>

static volatile std::sig_atomic_t g_stop = 0;

static void on_signal(int) {
    g_stop = 1;
}

struct CliOptions {
    int stage_override = 0;  // 0 = use value from config file
    std::string config_path = "../control/config/control_tuning.cfg";
    bool explicit_config = false;
    std::string port = "/dev/ttyUSB0";
    std::string model_dir;
    bool dry_run = false;
    bool headless = false;
    int stream_port = 0;     // 0 = disabled; >0 = HTTP MJPEG preview port (e.g. 8080)
    std::string server_url;  // empty = work without the Server
    std::string server_key;
};

static void print_usage(const char* prog) {
    std::cout
        << "Kullanim: " << prog << " [secenekler]\n"
        << "  --stage <1..5>    Kademeli test asamasi (control_tuning.cfg ustune yazar)\n"
        << "  --config <dosya>  Ayar dosyasi (varsayilan: ../control/config/control_tuning.cfg)\n"
        << "  --port <cihaz>    ESP32 seri port (varsayilan: /dev/ttyUSB0)\n"
        << "  --model <klasor>  NCNN model klasoru (varsayilan: types.h Config::model_dir)\n"
        << "  --dry-run         ESP32 baglamadan calistir, komutlari terminale yaz\n"
        << "  --headless        OpenCV penceresi acmadan calistir (SSH icin)\n"
        << "  --stream [port]   Tarayicidan canli kamera yayini (varsayilan port: 8080)\n"
        << "  --server <adres>  Server'a baglan: ws://IP:8000/ws/vehicle (START gelene kadar arac durur)\n"
        << "  --key <anahtar>   Server erisim anahtari (varsayilan: SHERIFF_KEY)\n"
        << "  -h, --help        Yardim\n";
}

static bool parse_args(int argc, char** argv, CliOptions& opt) {
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        auto need_val = [&](const char* flag) -> const char* {
            if (i + 1 >= argc) {
                std::cerr << "Eksik parametre: " << flag << "\n";
                return nullptr;
            }
            return argv[++i];
        };

        if (a == "--stage") {
            const char* v = need_val("--stage");
            if (!v) return false;
            int s = std::atoi(v);
            if (s < 1 || s > 5) {
                std::cerr << "Gecersiz --stage degeri (1..5 olmali): " << v << "\n";
                return false;
            }
            opt.stage_override = s;
        } else if (a == "--config") {
            const char* v = need_val("--config");
            if (!v) return false;
            opt.config_path = v;
            opt.explicit_config = true;
        } else if (a == "--port") {
            const char* v = need_val("--port");
            if (!v) return false;
            opt.port = v;
        } else if (a == "--model") {
            const char* v = need_val("--model");
            if (!v) return false;
            opt.model_dir = v;
        } else if (a == "--server") {
            const char* v = need_val("--server");
            if (!v) return false;
            opt.server_url = v;
        } else if (a == "--key") {
            const char* v = need_val("--key");
            if (!v) return false;
            opt.server_key = v;
        } else if (a == "--dry-run") {
            opt.dry_run = true;
        } else if (a == "--headless") {
            opt.headless = true;
        } else if (a == "--stream") {
            int p = 8080;
            if (i + 1 < argc && argv[i + 1][0] != '-') {
                p = std::atoi(argv[++i]);
                if (p <= 0 || p > 65535) {
                    std::cerr << "Gecersiz --stream portu: " << argv[i] << "\n";
                    return false;
                }
            }
            opt.stream_port = p;
        } else if (a == "-h" || a == "--help") {
            print_usage(argv[0]);
            std::exit(0);
        } else {
            std::cerr << "Bilinmeyen secenek: " << a << "\n";
            print_usage(argv[0]);
            return false;
        }
    }
    return true;
}

static control::TargetObs build_target_obs(const TrackResult& result,
                                           const cv::Mat& frame,
                                           bool& last_model_missed) {
    control::TargetObs obs;
    obs.img_w = static_cast<double>(frame.cols);
    obs.img_h = static_cast<double>(frame.rows);

    if (result.has_target()) {
        if (result.ran_model) {
            last_model_missed = (result.state == TrackState::LOST);
        }
        obs.detected  = true;
        obs.is_kalman = last_model_missed;
        obs.cx        = static_cast<double>(result.bbox.cx());
        obs.cy        = static_cast<double>(result.bbox.cy());
        obs.w         = static_cast<double>(result.bbox.width());
        obs.h         = static_cast<double>(result.bbox.height());
        obs.conf      = static_cast<double>(result.confidence);
    } else {
        last_model_missed = false;
        obs.detected = false;
    }
    return obs;
}

static void print_status(int stage, const control::TargetObs& obs,
                         const control::HwTelemetry& hw,
                         const control::ControlOutput& out) {
    auto fmt_tof = [](const std::optional<double>& mm, char* dst, size_t n) {
        if (mm.has_value()) std::snprintf(dst, n, "%.0f", *mm);
        else std::snprintf(dst, n, "-");
    };
    char tl[12], tf[12], tr[12];
    fmt_tof(hw.tof_left_mm, tl, sizeof(tl));
    fmt_tof(hw.tof_front_mm, tf, sizeof(tf));
    fmt_tof(hw.tof_right_mm, tr, sizeof(tr));

    std::printf(
        "[S%d %-7s] det=%d%s w=%3.0f | pan=%+5.1f(hw=%+5.1f) wl=%+5.1f%% wr=%+5.1f%% al=%d | tof=[%s,%s,%s] vbat=%.2fV wd=%d\n",
        stage, control::state_name(out.state),
        obs.detected ? 1 : 0, obs.is_kalman ? "(K)" : "   ",
        obs.detected ? obs.w : 0.0,
        out.pan_deg, out.hw_pan_deg,
        out.wheel_l_pct, out.wheel_r_pct,
        out.alert ? 1 : 0,
        tl, tf, tr,
        hw.valid ? hw.battery_v : 0.0,
        hw.watchdog_tripped ? 1 : 0);
    std::fflush(stdout);
}

static void handle_key(int key, Config& cfg) {
    if (key == '+' || key == '=')
        cfg.detect_every_n = std::min(cfg.detect_every_n + 1, 10);
    if (key == '-')
        cfg.detect_every_n = std::max(cfg.detect_every_n - 1, 1);
}

static void draw_stream_overlay(cv::Mat& img, const TrackResult& result, int stage,
                                const control::ControlOutput& out, const control::HwTelemetry& hw) {
    // Center crosshair
    int cx = img.cols / 2;
    int cy = img.rows / 2;
    cv::line(img, cv::Point(cx - 14, cy), cv::Point(cx + 14, cy), cv::Scalar(180, 180, 180), 1);
    cv::line(img, cv::Point(cx, cy - 14), cv::Point(cx, cy + 14), cv::Scalar(180, 180, 180), 1);

    if (result.has_target()) {
        cv::Scalar col(0, 255, 0);
        const char* tag = "YOLO";
        if (result.state == TrackState::PREDICTED) { col = cv::Scalar(0, 255, 255); tag = "KALMAN"; }
        else if (result.state == TrackState::LOST) { col = cv::Scalar(0, 0, 255); tag = "LOST"; }
        const BBox& b = result.bbox;
        cv::rectangle(img, cv::Point((int)b.x1, (int)b.y1), cv::Point((int)b.x2, (int)b.y2), col, 2);
        char lbl[96];
        std::snprintf(lbl, sizeof(lbl), "%s %.0f%% w=%.0fpx", tag, result.confidence * 100.f, b.width());
        cv::putText(img, lbl, cv::Point((int)b.x1, std::max(18, (int)b.y1 - 6)),
                    cv::FONT_HERSHEY_SIMPLEX, 0.55, col, 2);
    }

    char hud[160];
    std::snprintf(hud, sizeof(hud), "S%d %-7s | pan=%+.1f wl=%+.0f%% wr=%+.0f%% al=%d | %.2fV",
                  stage, control::state_name(out.state), out.pan_deg,
                  out.wheel_l_pct, out.wheel_r_pct, out.alert ? 1 : 0,
                  hw.valid ? hw.battery_v : 0.0);
    cv::rectangle(img, cv::Point(0, 0), cv::Point(img.cols, 28), cv::Scalar(0, 0, 0), cv::FILLED);
    cv::putText(img, hud, cv::Point(8, 20), cv::FONT_HERSHEY_SIMPLEX, 0.52, cv::Scalar(255, 255, 255), 1);
}

int main(int argc, char** argv) {
    std::signal(SIGINT, on_signal);
    std::signal(SIGTERM, on_signal);
#ifndef _WIN32
    std::signal(SIGPIPE, SIG_IGN);
#endif

    CliOptions opt;
    if (!parse_args(argc, argv, opt)) return 1;

    Config cfg;
    if (!opt.model_dir.empty()) cfg.model_dir = opt.model_dir;

    bool found_config = opt.explicit_config;
    if (!opt.explicit_config) {
        const char* candidates[] = {
            "../control/config/control_tuning.cfg",
            "../../control/config/control_tuning.cfg",
            "control/config/control_tuning.cfg",
            "./config/control_tuning.cfg",
        };
        for (const char* candidate : candidates) {
            std::ifstream probe(candidate);
            if (probe.is_open()) {
                opt.config_path = candidate;
                found_config = true;
                break;
            }
        }
    }

    control::ControlConfig ctrl_cfg;
    std::string err;
    if (!control::load_control_config(opt.config_path, ctrl_cfg, &err)) {
        if (found_config) {
            std::cerr << "Ayar dosyasi yuklenemedi: " << err << "\n";
            return 1;
        }
        std::cerr << "Uyari: " << err << " (varsayilan guvenli ayarlar kullaniliyor)\n";
    }
    if (opt.stage_override > 0) {
        ctrl_cfg.stage = opt.stage_override;
    }

    YoloDetector  detector; if (!detector.load(cfg.model_dir)) return 1;
    Camera        camera;   if (!camera.open(cfg.camera_w, cfg.camera_h, 30, ctrl_cfg.camera_rotate_180)) return 1;
    KalmanTracker tracker(cfg.max_lost_frames);
    std::unique_ptr<Display> display;
    if (!opt.headless) {
        display = std::make_unique<Display>();
    }

    control::SheriffController controller(ctrl_cfg);
    control::Esp32Serial esp32(ctrl_cfg.hw_max_wheel_cmd, ctrl_cfg.swap_wheels);
    if (!opt.dry_run) {
        if (!esp32.open(opt.port, &err)) {
            std::cerr << "ESP32 seri port acilamadi: " << err
                      << "\n(ESP32 olmadan denemek icin --dry-run kullanin)\n";
            camera.close();
            return 1;
        }
        std::cout << "ESP32 baglandi: " << opt.port << "\n";
    } else {
        std::cout << "DRY-RUN modu aktif (ESP32 seri portu kapali)\n";
    }

    std::cout << "SHERIFF Control basladi | Stage " << controller.stage()
              << " | max_wheel_pct=" << ctrl_cfg.max_wheel_pct
              << "% | pan_sign=" << ctrl_cfg.pan_sign
              << " | swap_wheels=" << (ctrl_cfg.swap_wheels ? 1 : 0)
              << " | rotate_180=" << (ctrl_cfg.camera_rotate_180 ? 1 : 0) << "\n";

    std::unique_ptr<ServerBridge> server;
    if (!opt.server_url.empty()) {
        server = std::make_unique<ServerBridge>(opt.server_url, opt.server_key, ctrl_cfg.low_battery_v,
                                                ctrl_cfg.w_ref_px, ctrl_cfg.capture_dist_mm / 1000.0);
        std::cout << "Server modu: arac START gelene kadar durur\n";
    }
    std::unique_ptr<MjpegServer> mjpeg;
    if (opt.stream_port > 0) {
        mjpeg = std::make_unique<MjpegServer>(opt.stream_port);
        if (!mjpeg->start()) {
            mjpeg.reset();
        }
    }
    control::ControlOutput last_out;

    cv::Mat frame;
    int frame_count = 0;
    bool last_model_missed = false;
    control::HwTelemetry hw;

    using Clock = std::chrono::steady_clock;
    auto prev_time = Clock::now();
    auto last_log = prev_time;
    auto last_stream = prev_time;
    auto last_tx_warn = prev_time - std::chrono::seconds(2);
    auto warn_serial_tx = [&]() {
        auto t_now = Clock::now();
        if (std::chrono::duration<double>(t_now - last_tx_warn).count() >= 1.0) {
            std::cerr << "Uyari: ESP32 seri yazma hatasi (port=" << opt.port
                      << ", open=" << (esp32.is_open() ? 1 : 0) << ")\n";
            last_tx_warn = t_now;
        }
    };

    bool camera_stalled = false;
    while (!g_stop) {
        if (!camera.read(frame)) {
            camera_stalled = true;
            if (esp32.is_open()) {
                esp32.poll_telemetry(hw);
                if (!esp32.is_open()) {
                    std::cerr << "Uyari: ESP32 seri baglantisi koptu (" << opt.port << ")\n";
                }
            } else if (hw.valid) {
                hw = control::HwTelemetry{};
            }

            // no picture: a STOP must still reach the motors and GCS must keep seeing live hw
            if (server) {
                control::TargetObs empty_obs;
                if (!server->mission_active()) {
                    control::ControlOutput stopped_out = server->stopped_output(last_out);
                    last_out = stopped_out;
                    if (esp32.is_open() && !esp32.send_command(stopped_out)) {
                        warn_serial_tx();
                    }
                    server->update(empty_obs, hw, stopped_out);
                } else {
                    server->update(empty_obs, hw, last_out);
                }
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
            continue;
        }

        auto now = Clock::now();
        double dt = std::chrono::duration<double>(now - prev_time).count();
        prev_time = now;
        if (frame_count == 0 || camera_stalled) {
            dt = 1.0 / 30.0;
            camera_stalled = false;
        }

        if (esp32.is_open()) {
            esp32.poll_telemetry(hw);
            if (!esp32.is_open()) {
                std::cerr << "Uyari: ESP32 seri baglantisi koptu (" << opt.port << ")\n";
            }
        } else if (hw.valid) {
            hw = control::HwTelemetry{};
        }

        TrackResult result = tracker.process(frame, detector, cfg, ++frame_count);

        control::TargetObs obs = build_target_obs(result, frame, last_model_missed);
        control::ControlOutput out;
        if (!server || server->mission_active()) {
            if (server && server->take_start()) controller.reset();
            out = controller.step(obs, hw, dt);
        } else {
            out = server->stopped_output(last_out);
        }
        last_out = out;

        if (esp32.is_open()) {
            if (!esp32.send_command(out)) {
                warn_serial_tx();
            }
        }
        if (server) server->update(obs, hw, out);

        if (std::chrono::duration<double>(now - last_log).count() >= 0.2) {
            print_status(controller.stage(), obs, hw, out);
            last_log = now;
        }

        if (mjpeg && mjpeg->has_clients() &&
            std::chrono::duration<double>(now - last_stream).count() >= 0.066) {
            cv::Mat vis = frame.clone();
            draw_stream_overlay(vis, result, controller.stage(), out, hw);
            mjpeg->publish(vis);
            last_stream = now;
        }

        if (display) {
            int key = display->update(frame, result, cfg);
            if (key == 'q') break;
            handle_key(key, cfg);
        }
    }

    if (mjpeg) mjpeg->stop();

    if (esp32.is_open()) {
        std::cout << "Durduruluyor: ESP32 E-STOP gonderiliyor...\n";
        esp32.close();
    }
    camera.close();
    return 0;
}
