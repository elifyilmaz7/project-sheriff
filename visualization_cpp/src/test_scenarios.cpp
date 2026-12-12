#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#endif

#include <ixwebsocket/IXNetSystem.h>
#include <ixwebsocket/IXWebSocketServer.h>

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <iomanip>
#include <iostream>
#include <mutex>
#include <optional>
#include <sstream>
#include <string>
#include <thread>
#include <unordered_set>
#include <vector>

#undef min
#undef max

struct SimState {
    bool mission_active = true;
    double vmax = 0.85;
    double capture_dist_m = 0.60;
    int capture_time_s = 3;
    bool pan_override_en = false;
    double pan_override_deg = 0.0;
};

struct TelemetryPkt {
    int seq = 0;
    double t = 0.0;
    std::string phase = "PATROL";
    bool visible = false;
    std::optional<std::string> det_source;
    std::optional<double> err_x;
    std::optional<double> ex_norm;
    std::optional<double> w_px;
    std::optional<double> conf;
    std::optional<double> target_dist_m;
    double pan_deg = 0.0;
    std::optional<double> heading_err_deg;
    std::optional<double> target_heading_deg;
    double vl = 0.0;
    double vr = 0.0;
    std::optional<int> tof[3];
    double battery_v = 12.42;
    int wd = 0;
    int capture_count_s = 0;
};

static std::mutex g_mtx;
static SimState g_state;
static std::unordered_set<std::string> g_ui_ids;
static std::unordered_set<std::string> g_cam_ids;

static double round_to(double val, int decimals) {
    double scale = std::pow(10.0, decimals);
    return std::round(val * scale) / scale;
}

static std::string opt_double(const std::optional<double>& v, int dec) {
    if (!v.has_value()) return "null";
    std::ostringstream oss;
    oss << std::fixed << std::setprecision(dec) << round_to(*v, dec);
    return oss.str();
}

static std::string opt_int(const std::optional<int>& v) {
    return v.has_value() ? std::to_string(*v) : "null";
}

static std::string opt_str(const std::optional<std::string>& v) {
    return v.has_value() ? ("\"" + *v + "\"") : "null";
}

static TelemetryPkt make_telemetry(
    int seq, double t, const std::string& phase, bool visible,
    std::optional<std::string> det_source, std::optional<double> err_x,
    std::optional<double> w_px, std::optional<double> conf,
    std::optional<double> target_dist_m, double pan_deg,
    double vl, double vr, std::optional<int> tof0, std::optional<int> tof1, std::optional<int> tof2,
    double battery_v = 12.42, int wd = 0, int capture_count_s = 0)
{
    TelemetryPkt p;
    p.seq = seq;
    p.t = t;
    p.phase = phase;
    p.vl = std::clamp(vl, -1.5, 1.5);
    p.vr = std::clamp(vr, -1.5, 1.5);
    p.pan_deg = std::clamp(pan_deg, -75.0, 75.0);
    p.tof[0] = tof0;
    p.tof[1] = tof1;
    p.tof[2] = tof2;
    p.battery_v = battery_v;
    p.wd = wd;
    p.capture_count_s = capture_count_s;

    if (phase == "PATROL" || phase == "LOST") {
        p.visible = false;
    } else {
        p.visible = visible;
        p.det_source = det_source;
        p.err_x = err_x;
        if (err_x.has_value()) p.ex_norm = std::clamp(*err_x / 320.0, -1.0, 1.0);
        p.w_px = w_px;
        p.conf = conf;
        p.target_dist_m = target_dist_m;
        p.heading_err_deg = std::clamp(p.pan_deg * 0.65, -75.0, 75.0);
        p.target_heading_deg = std::clamp(p.pan_deg, -180.0, 180.0);
    }
    return p;
}

static std::string serialize_telemetry(const TelemetryPkt& p) {
    std::ostringstream oss;
    oss << std::fixed;
    oss << "{"
        << "\"type\":\"telemetry\","
        << "\"source\":\"sim\","
        << "\"seq\":" << p.seq << ","
        << "\"t\":" << std::setprecision(3) << round_to(p.t, 3) << ","
        << "\"phase\":\"" << p.phase << "\","
        << "\"visible\":" << (p.visible ? "true" : "false") << ","
        << "\"det_source\":" << opt_str(p.det_source) << ","
        << "\"err_x\":" << opt_double(p.err_x, 2) << ","
        << "\"ex_norm\":" << opt_double(p.ex_norm, 3) << ","
        << "\"w\":" << opt_double(p.w_px, 1) << ","
        << "\"conf\":" << opt_double(p.conf, 2) << ","
        << "\"target_dist_m\":" << opt_double(p.target_dist_m, 3) << ","
        << "\"pan_deg\":" << std::setprecision(2) << round_to(p.pan_deg, 2) << ","
        << "\"heading_err_deg\":" << opt_double(p.heading_err_deg, 2) << ","
        << "\"target_heading_deg\":" << opt_double(p.target_heading_deg, 2) << ","
        << "\"vl_ref\":" << std::setprecision(3) << round_to(p.vl, 3) << ","
        << "\"vr_ref\":" << std::setprecision(3) << round_to(p.vr, 3) << ","
        << "\"vl\":" << std::setprecision(3) << round_to(p.vl, 3) << ","
        << "\"vr\":" << std::setprecision(3) << round_to(p.vr, 3) << ","
        << "\"motors_m4\":["
            << std::setprecision(3) << round_to(p.vl, 3) << ","
            << std::setprecision(3) << round_to(p.vl, 3) << ","
            << std::setprecision(3) << round_to(p.vr, 3) << ","
            << std::setprecision(3) << round_to(p.vr, 3) << "],"
        << "\"tof\":[" << opt_int(p.tof[0]) << "," << opt_int(p.tof[1]) << "," << opt_int(p.tof[2]) << "],"
        << "\"battery_v\":" << std::setprecision(2) << round_to(p.battery_v, 2) << ","
        << "\"wd\":" << p.wd << ","
        << "\"capture_count_s\":" << p.capture_count_s
        << "}";
    return oss.str();
}

static std::string make_event_json(int seq, double t, const std::string& ev, const std::string& phase, const std::string& data_json) {
    std::ostringstream oss;
    oss << "{"
        << "\"type\":\"event\","
        << "\"source\":\"sim\","
        << "\"seq\":" << seq << ","
        << "\"t\":" << std::fixed << std::setprecision(3) << round_to(t, 3) << ","
        << "\"event\":\"" << ev << "\","
        << "\"phase\":\"" << phase << "\","
        << "\"data\":" << data_json
        << "}";
    return oss.str();
}

// Lightweight JSON value extractors for incoming UI commands
static std::optional<std::string> json_get_string(const std::string& s, const std::string& key) {
    std::string pat = "\"" + key + "\"";
    auto pos = s.find(pat);
    if (pos == std::string::npos) return std::nullopt;
    pos = s.find(':', pos + pat.size());
    if (pos == std::string::npos) return std::nullopt;
    auto q1 = s.find('"', pos + 1);
    if (q1 == std::string::npos) return std::nullopt;
    auto q2 = s.find('"', q1 + 1);
    if (q2 == std::string::npos) return std::nullopt;
    return s.substr(q1 + 1, q2 - q1 - 1);
}

static std::optional<double> json_get_number(const std::string& s, const std::string& key) {
    std::string pat = "\"" + key + "\"";
    auto pos = s.find(pat);
    if (pos == std::string::npos) return std::nullopt;
    pos = s.find(':', pos + pat.size());
    if (pos == std::string::npos) return std::nullopt;
    size_t start = s.find_first_of("-0123456789.", pos + 1);
    if (start == std::string::npos) return std::nullopt;
    try { return std::stod(s.substr(start)); } catch (...) { return std::nullopt; }
}

static std::optional<bool> json_get_bool(const std::string& s, const std::string& key) {
    std::string pat = "\"" + key + "\"";
    auto pos = s.find(pat);
    if (pos == std::string::npos) return std::nullopt;
    pos = s.find(':', pos + pat.size());
    if (pos == std::string::npos) return std::nullopt;
    auto tpos = s.find("true", pos + 1);
    auto fpos = s.find("false", pos + 1);
    if (tpos != std::string::npos && (fpos == std::string::npos || tpos < fpos)) return true;
    if (fpos != std::string::npos) return false;
    return std::nullopt;
}

static void jpg_write_cb(void* ctx, void* data, int size) {
    auto* out = static_cast<std::string*>(ctx);
    out->append(static_cast<const char*>(data), static_cast<size_t>(size));
}

static std::string render_camera_jpeg(const TelemetryPkt& pkt) {
    const int w = 640, h = 360;
    std::vector<uint8_t> rgb(w * h * 3);

    auto set_px = [&](int x, int y, uint8_t r, uint8_t g, uint8_t b) {
        if (x < 0 || x >= w || y < 0 || y >= h) return;
        size_t idx = (static_cast<size_t>(y) * w + x) * 3;
        rgb[idx + 0] = r;
        rgb[idx + 1] = g;
        rgb[idx + 2] = b;
    };

    auto fill_rect = [&](int x0, int y0, int x1, int y1, uint8_t r, uint8_t g, uint8_t b) {
        for (int y = std::max(0, y0); y <= std::min(h - 1, y1); ++y)
            for (int x = std::max(0, x0); x <= std::min(w - 1, x1); ++x)
                set_px(x, y, r, g, b);
    };

    auto stroke_rect = [&](int x0, int y0, int x1, int y1, int thick, uint8_t r, uint8_t g, uint8_t b) {
        for (int t = 0; t < thick; ++t) {
            for (int x = x0; x <= x1; ++x) { set_px(x, y0 + t, r, g, b); set_px(x, y1 - t, r, g, b); }
            for (int y = y0; y <= y1; ++y) { set_px(x0 + t, y, r, g, b); set_px(x1 - t, y, r, g, b); }
        }
    };

    const int horizon = 135;
    fill_rect(0, 0, w - 1, horizon - 1, 18, 21, 26);
    fill_rect(0, horizon, w - 1, h - 1, 26, 30, 36);

    // Center reticle
    fill_rect(w / 2 - 18, h / 2, w / 2 + 18, h / 2, 125, 110, 95);
    fill_rect(w / 2, h / 2 - 18, w / 2, h / 2 + 18, 125, 110, 95);

    if (pkt.target_dist_m.has_value() && pkt.det_source.has_value() &&
        (*pkt.det_source == "YOLO" || *pkt.det_source == "KALMAN"))
    {
        double dist = std::max(*pkt.target_dist_m, 0.35);
        double err_x = pkt.err_x.value_or(0.0);
        int cx = std::clamp(static_cast<int>(w * 0.5 + err_x), 70, w - 70);
        int bw = std::clamp(static_cast<int>(210.0 / dist), 54, 280);
        int bh = std::clamp(static_cast<int>(145.0 / dist), 40, 200);
        int cy = std::clamp(static_cast<int>(horizon + 95.0 / dist), horizon + 20, h - bh / 2 - 12);

        int x0 = cx - bw / 2, y0 = cy - bh / 2;
        int x1 = cx + bw / 2, y1 = cy + bh / 2;

        // Orange Outlaw chassis + roof
        fill_rect(x0 + 10, y0 + 12, x1 - 10, y1 - 10, 230, 115, 35);
        fill_rect(x0 + 18, y0 + 4, x1 - 18, y0 + 16, 50, 45, 45);

        // Bounding box: green for YOLO, amber for KALMAN
        if (*pkt.det_source == "YOLO")
            stroke_rect(x0, y0, x1, y1, 2, 45, 210, 135);
        else
            stroke_rect(x0, y0, x1, y1, 2, 240, 180, 48);
    } else {
        int scan_x = static_cast<int>((0.5 + 0.44 * std::sin(pkt.t * 2.5)) * w);
        fill_rect(scan_x - 1, 30, scan_x + 1, h - 30, 60, 140, 210);
    }

    std::string jpeg_bytes;
    jpeg_bytes.reserve(32768);
    stbi_write_jpg_to_func(jpg_write_cb, &jpeg_bytes, w, h, 3, rgb.data(), 75);
    return jpeg_bytes;
}

static TelemetryPkt step_nominal(int seq, double t, double local_t, const SimState& st) {
    double cap_dist = st.capture_dist_m;
    double stop_dist = std::max(0.25, cap_dist - 0.04);
    double scale = st.vmax / 0.85;
    double c = std::fmod(local_t, 18.0);

    if (c < 3.0) {
        double pan = 40.0 * std::sin(t * 1.5);
        return make_telemetry(seq, t, "PATROL", false, std::nullopt, std::nullopt, std::nullopt, std::nullopt, std::nullopt,
                              pan, 0.35 * scale, 0.42 * scale, std::nullopt, std::nullopt, std::nullopt);
    } else if (c < 5.5) {
        double p = (c - 3.0) / 2.5;
        double dist = 1.95 - 0.45 * p;
        double err_x = 120.0 * (1.0 - p) * std::cos(t * 2.0);
        return make_telemetry(seq, t, "ACQUIRE", true, "YOLO", err_x, 95.0 + 30.0 * p, 0.84, dist,
                              -err_x * 0.18, 0.58 * scale, 0.52 * scale, std::nullopt, static_cast<int>(dist * 1000), std::nullopt);
    } else if (c < 11.0) {
        double p = (c - 5.5) / 5.5;
        double dist = 1.50 - (1.50 - (cap_dist + 0.15)) * p;
        double err_x = 24.0 * std::sin(t * 1.8) * (1.0 - 0.7 * p);
        double u = (0.78 - 0.42 * p) * scale;
        return make_telemetry(seq, t, "PURSUIT", true, "YOLO", err_x, 125.0 + 65.0 * p, 0.93, dist,
                              -err_x * 0.25, u + 0.03, u - 0.03, std::nullopt, static_cast<int>(dist * 1000), std::nullopt);
    } else if (c < 13.5) {
        double p = (c - 11.0) / 2.5;
        double dist = (cap_dist + 0.15) - ((cap_dist + 0.15) - stop_dist) * p;
        double u = 0.25 * (1.0 - p) * scale;
        return make_telemetry(seq, t, "APPROACH", true, "YOLO", 3.0 * (1.0 - p), 195.0, 0.96, dist,
                              0.0, u, u, std::nullopt, static_cast<int>(dist * 1000), std::nullopt);
    } else if (c < 14.5) {
        return make_telemetry(seq, t, "ALIGN", true, "YOLO", 0.0, 205.0, 0.98, stop_dist,
                              0.0, 0.0, 0.0, std::nullopt, static_cast<int>(stop_dist * 1000), std::nullopt, 12.42, 0, 1);
    } else if (c < 15.5) {
        return make_telemetry(seq, t, "DOCUMENT", true, "YOLO", 0.0, 205.0, 0.99, stop_dist,
                              0.0, 0.0, 0.0, std::nullopt, static_cast<int>(stop_dist * 1000), std::nullopt, 12.42, 0, 2);
    } else {
        return make_telemetry(seq, t, "NOTIFY", true, "YOLO", 0.0, 205.0, 0.99, stop_dist,
                              0.0, 0.0, 0.0, std::nullopt, static_cast<int>(stop_dist * 1000), std::nullopt, 12.42, 0, 3);
    }
}

static TelemetryPkt step_kalman(int seq, double t, double local_t) {
    double c = std::fmod(local_t, 12.0);
    if (c < 3.5) {
        double dist = 1.45 - 0.12 * c;
        return make_telemetry(seq, t, "PURSUIT", true, "YOLO", 18.0 * std::sin(t * 2.0), 140.0, 0.92, dist,
                              -6.0, 0.62, 0.58, std::nullopt, static_cast<int>(dist * 1000), std::nullopt);
    } else if (c < 6.0) {
        double p = (c - 3.5) / 2.5;
        return make_telemetry(seq, t, "PURSUIT", false, "KALMAN", -35.0 * p, 145.0, 0.54, 1.03 - 0.10 * p,
                              12.0 * p, 0.42, 0.46, std::nullopt, std::nullopt, std::nullopt);
    } else if (c < 8.5) {
        double pan = 35.0 * std::sin((c - 6.0) * 3.0);
        return make_telemetry(seq, t, "LOST", false, std::nullopt, std::nullopt, std::nullopt, std::nullopt, std::nullopt,
                              pan, 0.25, -0.25, std::nullopt, std::nullopt, std::nullopt);
    } else {
        double p = (c - 8.5) / 3.5;
        double dist = 1.15 - 0.25 * p;
        return make_telemetry(seq, t, "ACQUIRE", true, "YOLO", 12.0 * (1.0 - p), 165.0, 0.91, dist,
                              4.0, 0.50, 0.48, std::nullopt, static_cast<int>(dist * 1000), std::nullopt);
    }
}

static TelemetryPkt step_obstacle(int seq, double t, double local_t) {
    double c = std::fmod(local_t, 10.0);
    if (c < 3.5) {
        double dist = 1.30 - 0.10 * c;
        return make_telemetry(seq, t, "PURSUIT", true, "YOLO", 5.0, 150.0, 0.94, dist,
                              0.0, 0.65, 0.65, 920, static_cast<int>(dist * 1000), 1150);
    } else if (c < 7.5) {
        return make_telemetry(seq, t, "PURSUIT", true, "YOLO", 5.0, 150.0, 0.94, 0.95,
                              0.0, 0.0, 0.0, 210, 245, 1100);
    } else {
        return make_telemetry(seq, t, "PURSUIT", true, "YOLO", 0.0, 160.0, 0.95, 0.85,
                              0.0, 0.45, 0.45, 1200, 850, 1350);
    }
}

static std::optional<TelemetryPkt> step_watchdog(int seq, double t, double local_t) {
    double c = std::fmod(local_t, 12.0);
    if (c < 3.0) {
        return make_telemetry(seq, t, "PURSUIT", true, "YOLO", 0.0, 150.0, 0.93, 1.10,
                              0.0, 0.55, 0.55, std::nullopt, 1100, std::nullopt, 12.42, 0);
    } else if (c < 5.5) {
        return make_telemetry(seq, t, "PURSUIT", true, "YOLO", 0.0, 150.0, 0.93, 1.10,
                              0.0, 0.0, 0.0, std::nullopt, 1100, std::nullopt, 12.42, 1);
    } else if (c < 9.0) {
        return std::nullopt; // 3.5s link silence -> triggers LINK_LOST in UI
    } else {
        return make_telemetry(seq, t, "ACQUIRE", true, "YOLO", 4.0, 155.0, 0.90, 1.05,
                              0.0, 0.35, 0.35, std::nullopt, 1050, std::nullopt, 12.42, 0);
    }
}

int main(int argc, char** argv) {
    std::string scenario = "showcase";
    int port = 8000;

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--scenario" && i + 1 < argc) scenario = argv[++i];
        else if (arg == "--port" && i + 1 < argc) port = std::stoi(argv[++i]);
    }

    ix::initNetSystem();
    ix::WebSocketServer server(port, "0.0.0.0");

    server.setOnClientMessageCallback(
        [](std::shared_ptr<ix::ConnectionState> state, ix::WebSocket& ws, const ix::WebSocketMessagePtr& msg) {
            const std::string& id = state->getId();
            if (msg->type == ix::WebSocketMessageType::Open) {
                std::lock_guard<std::mutex> lk(g_mtx);
                if (msg->openInfo.uri.rfind("/ws/camera", 0) == 0) {
                    g_cam_ids.insert(id);
                    std::cout << "[WS] Camera PiP connected (/ws/camera)\n";
                } else {
                    g_ui_ids.insert(id);
                    std::cout << "[WS] C++ UI connected (/ws/ui)\n";
                }
            } else if (msg->type == ix::WebSocketMessageType::Close) {
                std::lock_guard<std::mutex> lk(g_mtx);
                if (g_cam_ids.erase(id)) std::cout << "[WS] Camera PiP disconnected\n";
                if (g_ui_ids.erase(id)) std::cout << "[WS] C++ UI disconnected\n";
            } else if (msg->type == ix::WebSocketMessageType::Message && !msg->binary) {
                auto type = json_get_string(msg->str, "type");
                if (!type.has_value()) return;
                int cmd_id = static_cast<int>(json_get_number(msg->str, "cmd_id").value_or(0));
                std::string reason;

                {
                    std::lock_guard<std::mutex> lk(g_mtx);
                    if (*type == "COMMAND") {
                        auto act = json_get_string(msg->str, "action").value_or("");
                        if (act == "START_MISSION") {
                            g_state.mission_active = true;
                            g_state.pan_override_en = false;
                            reason = "START_MISSION";
                        } else if (act == "STOP") {
                            g_state.mission_active = false;
                            reason = "STOP";
                        }
                    } else if (*type == "TUNE_PARAMS") {
                        if (auto v = json_get_number(msg->str, "vmax")) g_state.vmax = *v;
                        if (auto d = json_get_number(msg->str, "capture_dist_m")) g_state.capture_dist_m = *d;
                        if (auto ts = json_get_number(msg->str, "capture_time_s")) g_state.capture_time_s = static_cast<int>(*ts);
                        reason = "TUNE_PARAMS";
                    } else if (*type == "SERVO_OVERRIDE") {
                        if (auto en = json_get_bool(msg->str, "servo_override_en")) g_state.pan_override_en = *en;
                        if (auto deg = json_get_number(msg->str, "servo_override_deg")) g_state.pan_override_deg = *deg;
                        reason = "SERVO_OVERRIDE";
                    }
                }

                if (!reason.empty()) {
                    std::string ack = "{\"type\":\"ack\",\"cmd_id\":" + std::to_string(cmd_id) +
                                      ",\"ok\":true,\"reason\":\"" + reason + "\"}";
                    ws.sendText(ack);
                    std::cout << "[CMD] " << *type << " (#" << cmd_id << ") -> ACK OK (" << reason << ")\n";
                }
            }
        });

    auto res = server.listen();
    if (!res.first) {
        std::cerr << "Failed to bind port " << port << ": " << res.second << "\n";
        return 1;
    }
    server.start();

    std::cout << "============================================================\n"
              << " SHERIFF C++ Fake Test Server Started | Scenario: " << scenario << "\n"
              << " Telemetry : ws://localhost:" << port << "/ws/ui\n"
              << " Camera    : ws://localhost:" << port << "/ws/camera\n"
              << "============================================================\n";

    const auto dt = std::chrono::microseconds(33333); // 30 Hz
    int seq = 0;
    auto t0 = std::chrono::steady_clock::now();
    std::string last_phase;
    int last_wd = 0;
    bool last_obstacle = false;

    while (true) {
        auto loop_start = std::chrono::steady_clock::now();
        double t = std::chrono::duration<double>(loop_start - t0).count();
        seq++;

        SimState st;
        {
            std::lock_guard<std::mutex> lk(g_mtx);
            st = g_state;
        }

        std::string active = scenario;
        double local_t = t;
        if (scenario == "showcase") {
            double mod_t = std::fmod(t, 52.0);
            if (mod_t < 18.0)      { active = "nominal";  local_t = mod_t; }
            else if (mod_t < 30.0) { active = "kalman";   local_t = mod_t - 18.0; }
            else if (mod_t < 40.0) { active = "obstacle"; local_t = mod_t - 30.0; }
            else                   { active = "watchdog"; local_t = mod_t - 40.0; }
        }

        std::optional<TelemetryPkt> pkt;
        if (!st.mission_active) {
            double pan = st.pan_override_en ? st.pan_override_deg : 0.0;
            pkt = make_telemetry(seq, t, "PATROL", false, std::nullopt, std::nullopt, std::nullopt, std::nullopt, std::nullopt,
                                 pan, 0.0, 0.0, std::nullopt, std::nullopt, std::nullopt);
        } else if (active == "nominal") {
            pkt = step_nominal(seq, t, local_t, st);
        } else if (active == "kalman") {
            pkt = step_kalman(seq, t, local_t);
        } else if (active == "obstacle") {
            pkt = step_obstacle(seq, t, local_t);
        } else if (active == "watchdog") {
            pkt = step_watchdog(seq, t, local_t);
        } else {
            pkt = step_nominal(seq, t, local_t, st);
        }

        if (pkt.has_value()) {
            if (st.pan_override_en) {
                pkt->pan_deg = std::clamp(st.pan_override_deg, -75.0, 75.0);
            }

            std::vector<std::string> out_msgs;
            if (pkt->phase != last_phase) {
                std::string from = last_phase.empty() ? "INIT" : last_phase;
                out_msgs.push_back(make_event_json(seq, t, "PHASE_CHANGE", pkt->phase,
                    "{\"from\":\"" + from + "\",\"to\":\"" + pkt->phase + "\"}"));
                if (pkt->phase == "NOTIFY") {
                    out_msgs.push_back(make_event_json(seq, t, "CAPTURE_LOGGED", "NOTIFY",
                        "{\"dist_m\":" + opt_double(pkt->target_dist_m, 3) + "}"));
                }
                last_phase = pkt->phase;
            }

            if (pkt->wd == 1 && last_wd == 0) {
                out_msgs.push_back(make_event_json(seq, t, "WATCHDOG_TRIP", pkt->phase, "{\"wd\":1}"));
            }
            last_wd = pkt->wd;

            bool obs_now = false;
            for (int i = 0; i < 3; ++i) {
                if (pkt->tof[i].has_value() && *pkt->tof[i] > 0 && *pkt->tof[i] < 300) obs_now = true;
            }
            if (obs_now && !last_obstacle) {
                out_msgs.push_back(make_event_json(seq, t, "OBSTACLE_STOP", pkt->phase,
                    "{\"tof\":[" + opt_int(pkt->tof[0]) + "," + opt_int(pkt->tof[1]) + "," + opt_int(pkt->tof[2]) + "]}"));
            }
            last_obstacle = obs_now;

            out_msgs.push_back(serialize_telemetry(*pkt));

            bool has_cam = false;
            {
                std::lock_guard<std::mutex> lk(g_mtx);
                has_cam = !g_cam_ids.empty();
            }
            std::string jpeg_frame;
            if (seq % 2 == 0 && has_cam) {
                jpeg_frame = render_camera_jpeg(*pkt);
            }

            for (const auto& client : server.getClients()) {
                // Route text to UI clients and binary JPEG to Camera PiP clients
                if (!jpeg_frame.empty() && client->getUrl().find("/ws/camera") != std::string::npos) {
                    client->sendBinary(jpeg_frame);
                } else if (client->getUrl().find("/ws/camera") == std::string::npos) {
                    for (const auto& m : out_msgs) client->sendText(m);
                }
            }
        }

        std::this_thread::sleep_until(loop_start + dt);
    }
    return 0;
}