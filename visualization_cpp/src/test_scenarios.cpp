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
#include <random>
#include <sstream>
#include <string>
#include <thread>
#include <unordered_set>
#include <vector>
#include <array>

#undef min
#undef max

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kMaxRoverSpeedMps = 0.55;      // 100% drive ~ 0.55 m/s
constexpr double kTurnRateDegPerSec = 105.0;   // 100% wheel diff ~ 105 deg/s
constexpr double kNormalMotorSlew = 78.0;      // % / s
constexpr double kBrakeMotorSlew = 260.0;      // % / s (obstacle / watchdog stop)
constexpr double kServoMaxDegPerSec = 95.0;    // pan servo rate limit
constexpr double kPxPerDeg = 10.0;             // ~64 deg HFOV at 640 px width

double DegToRad(double d) { return d * kPi / 180.0; }

double Slew(double current, double target, double max_rate, double dt) {
    const double delta = target - current;
    const double max_step = max_rate * dt;
    if (std::abs(delta) <= max_step) return target;
    return current + ((delta > 0.0) ? max_step : -max_step);
}

double RandNorm(double stddev) {
    static std::mt19937 rng(42);
    std::normal_distribution<double> dist(0.0, stddev);
    return dist(rng);
}

double RoundTo(double val, int decimals) {
    double scale = std::pow(10.0, decimals);
    return std::round(val * scale) / scale;
}

std::string OptDouble(const std::optional<double>& v, int dec) {
    if (!v.has_value()) return "null";
    std::ostringstream oss;
    oss << std::fixed << std::setprecision(dec) << RoundTo(*v, dec);
    return oss.str();
}

std::string OptInt(const std::optional<int>& v) {
    return v.has_value() ? std::to_string(*v) : "null";
}

std::string OptStr(const std::optional<std::string>& v) {
    return v.has_value() ? ("\"" + *v + "\"") : "null";
}

struct SimState {
    bool mission_active = true;
    double w_ref = 400.0;
    double capture_dist_m = 0.60;
    int capture_time_s = 3;
    std::array<double, 3> servo_pid = {0.45, 0.02, 0.08};
    std::array<double, 3> steer_pid = {0.60, 0.01, 0.12};
    std::array<double, 3> speed_pid = {0.80, 0.05, 0.04};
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
    double wheel_l = 0.0;
    double wheel_r = 0.0;
    std::optional<int> tof[3];
    double battery_v = 12.48;
    int wd = 0;
    int capture_count_s = 0;
};

enum class ShowcaseStage {
    Patrol,
    Acquire1,
    Pursuit1,
    KalmanCoast,
    LostSearch,
    Acquire2,
    Pursuit2,
    ObstacleEvent,
    Pursuit3,
    Approach,
    Align,
    Document,
    Notify,
    PullAway,
    WatchdogPursuit,
    WatchdogDegrade,
    WatchdogTrip,
    WatchdogSilence,
    WatchdogRecover
};

enum class NominalStage {
    Patrol,
    Acquire,
    Pursuit,
    Approach,
    Align,
    Document,
    Notify
};

enum class KalmanStage {
    YoloPursuit,
    KalmanCoast,
    LostSearch,
    ReAcquire
};

struct SimDyn {
    double dist_m = 2.25;
    double target_bearing_deg = 24.0;
    double pan_deg = 0.0;
    double wheel_l = 0.0;
    double wheel_r = 0.0;
    double ocv_v = 12.48;
    double battery_v = 12.46;
    double err_x_noise = 0.0;
    double obstacle_dist_m = 3.0;
    double coast_bearing_rate = 9.0;
    double coast_conf = 0.90;
    double doc_elapsed_s = 0.0;
    double target_lost_emitted_t = -1.0;
    double last_link_t = -10.0;
    double rtt_ms = 23.0;
    double loss_rate = 0.0;
    double stage_t = 0.0;
    double servo_kp_scale = 1.0;
    double steer_kp_scale = 1.0;
    double speed_kp_scale = 1.0;
    bool prev_mission_active = true;

    ShowcaseStage sc_stage = ShowcaseStage::Patrol;
    NominalStage nom_stage = NominalStage::Patrol;
    KalmanStage kal_stage = KalmanStage::YoloPursuit;
    int obs_phase = 0;
    int wd_phase = 0;
};

std::mutex g_mtx;
SimState g_state;
std::unordered_set<std::string> g_ui_ids;
std::unordered_set<std::string> g_cam_ids;

void UpdateChassis(
    SimDyn& d,
    double target_l,
    double target_r,
    double motor_slew,
    double target_speed_mps,
    double target_sway_dps,
    double dt) {
    d.wheel_l = Slew(d.wheel_l, std::clamp(target_l, -100.0, 100.0), motor_slew, dt);
    d.wheel_r = Slew(d.wheel_r, std::clamp(target_r, -100.0, 100.0), motor_slew, dt);

    const double v_avg = 0.5 * (d.wheel_l + d.wheel_r) / 100.0 * kMaxRoverSpeedMps;
    const double yaw_rate_dps = (d.wheel_l - d.wheel_r) / 100.0 * kTurnRateDegPerSec;

    // Positive wheel_l > wheel_r steers right, decreasing relative bearing to target
    d.target_bearing_deg += (target_sway_dps - yaw_rate_dps) * dt;
    d.target_bearing_deg = std::clamp(d.target_bearing_deg, -120.0, 120.0);

    const double closing = v_avg * std::cos(DegToRad(std::clamp(d.target_bearing_deg, -85.0, 85.0)));
    d.dist_m = std::clamp(d.dist_m + (target_speed_mps - closing) * dt, 0.25, 3.80);
}

void UpdatePanServo(SimDyn& d, double desired_deg, double dt) {
    desired_deg = std::clamp(desired_deg, -75.0, 75.0);
    const double diff = desired_deg - d.pan_deg;
    const double cmd = (std::abs(diff) < 0.35)
        ? 0.0
        : std::clamp(diff * 5.2 * d.servo_kp_scale, -kServoMaxDegPerSec, kServoMaxDegPerSec);
    d.pan_deg = std::clamp(d.pan_deg + cmd * dt, -75.0, 75.0);
    d.pan_deg = std::clamp(d.pan_deg + cmd * dt, -75.0, 75.0);
}

void UpdateBattery(SimDyn& d, double dt) {
    d.ocv_v = std::max(11.15, d.ocv_v - 0.0008 * dt);
    const double motor_load = 0.5 * (std::abs(d.wheel_l) + std::abs(d.wheel_r)) / 100.0;
    const double target_v = d.ocv_v - 0.34 * motor_load - 0.03 + RandNorm(0.012);
    d.battery_v += (target_v - d.battery_v) * std::min(1.0, dt * 3.5);
}

void ComputeTof(const SimDyn& d, double t, std::optional<int> out[3], bool obstacle_active) {
    constexpr double kAngles[3] = {-35.0, 0.0, 35.0};
    constexpr double kConeHalfDeg = 19.0;

    for (int i = 0; i < 3; ++i) {
        double best_m = 99.0;

        // Subtle corridor wall reflections on side sensors during movement
        if (i == 0 && std::sin(t * 0.43 + 0.5) > 0.35) {
            best_m = std::min(best_m, 1.48 + 0.22 * std::sin(t * 0.61));
        } else if (i == 2 && std::cos(t * 0.39) > 0.40) {
            best_m = std::min(best_m, 1.56 + 0.24 * std::cos(t * 0.52));
        }

        // Target reflection inside sensor cone
        const double diff_deg = std::abs(d.target_bearing_deg - kAngles[i]);
        if (d.dist_m <= 2.00 && diff_deg < kConeHalfDeg) {
            const double proj = d.dist_m / std::max(0.75, std::cos(DegToRad(diff_deg)));
            best_m = std::min(best_m, proj);
        }

        // Dynamic front-left obstacle reflection
        if (obstacle_active && d.obstacle_dist_m <= 2.00) {
            if (i == 0) best_m = std::min(best_m, std::max(0.18, d.obstacle_dist_m - 0.035));
            if (i == 1) best_m = std::min(best_m, std::max(0.20, d.obstacle_dist_m + 0.015));
        }

        if (best_m <= 2.00) {
            const int mm = static_cast<int>(std::llround(best_m * 1000.0 + RandNorm(7.5)));
            out[i] = (mm >= 40 && mm <= 2000) ? std::optional<int>(mm) : std::nullopt;
        } else {
            out[i] = std::nullopt;
        }
    }
}

double ComputeWpx(double dist_m, const SimState& st) {
    const double raw = st.w_ref * (st.capture_dist_m / std::max(dist_m, 0.20));
    return std::clamp(raw + RandNorm(2.2), 26.0, 640.0);
}

TelemetryPkt MakePacket(
    int seq,
    double t,
    const std::string& phase,
    bool visible,
    std::optional<std::string> det_source,
    const SimDyn& d,
    const SimState& st,
    std::optional<double> conf_opt,
    std::optional<double> err_x_opt,
    bool obstacle_active,
    int wd,
    int capture_count_s) {
    TelemetryPkt p;
    p.seq = seq;
    p.t = t;
    p.phase = phase;
    p.wheel_l = std::clamp(d.wheel_l, -100.0, 100.0);
    p.wheel_r = std::clamp(d.wheel_r, -100.0, 100.0);
    p.pan_deg = std::clamp(d.pan_deg, -75.0, 75.0);
    p.battery_v = d.battery_v;
    p.wd = wd;
    p.capture_count_s = capture_count_s;

    ComputeTof(d, t, p.tof, obstacle_active);

    if (phase == "PATROL" || phase == "LOST") {
        p.visible = false;
    } else {
        p.visible = visible;
        p.det_source = det_source;
        p.err_x = err_x_opt;
        if (p.err_x.has_value()) {
            p.ex_norm = std::clamp(*p.err_x / 320.0, -1.0, 1.0);
        }
        p.w_px = ComputeWpx(d.dist_m, st);
        p.conf = conf_opt;
        p.target_dist_m = d.dist_m;
        p.heading_err_deg = std::clamp(p.pan_deg * 0.65, -75.0, 75.0);
        p.target_heading_deg = std::clamp(p.pan_deg, -180.0, 180.0);
    }
    return p;
}

std::string SerializeTelemetry(const TelemetryPkt& p) {
    std::ostringstream oss;
    oss << std::fixed;
    oss << "{"
        << "\"type\":\"telemetry\","
        << "\"source\":\"sim\","
        << "\"seq\":" << p.seq << ","
        << "\"t\":" << std::setprecision(3) << RoundTo(p.t, 3) << ","
        << "\"phase\":\"" << p.phase << "\","
        << "\"visible\":" << (p.visible ? "true" : "false") << ","
        << "\"det_source\":" << OptStr(p.det_source) << ","
        << "\"err_x\":" << OptDouble(p.err_x, 2) << ","
        << "\"ex_norm\":" << OptDouble(p.ex_norm, 3) << ","
        << "\"w\":" << OptDouble(p.w_px, 1) << ","
        << "\"conf\":" << OptDouble(p.conf, 2) << ","
        << "\"target_dist_m\":" << OptDouble(p.target_dist_m, 3) << ","
        << "\"pan_deg\":" << std::setprecision(2) << RoundTo(p.pan_deg, 2) << ","
        << "\"heading_err_deg\":" << OptDouble(p.heading_err_deg, 2) << ","
        << "\"target_heading_deg\":" << OptDouble(p.target_heading_deg, 2) << ","
        << "\"wheel_l\":" << std::setprecision(1) << RoundTo(p.wheel_l, 1) << ","
        << "\"wheel_r\":" << std::setprecision(1) << RoundTo(p.wheel_r, 1) << ","
        << "\"motors_m4\":["
            << std::setprecision(1) << RoundTo(p.wheel_l, 1) << ","
            << std::setprecision(1) << RoundTo(p.wheel_l, 1) << ","
            << std::setprecision(1) << RoundTo(p.wheel_r, 1) << ","
            << std::setprecision(1) << RoundTo(p.wheel_r, 1) << "],"
        << "\"tof\":[" << OptInt(p.tof[0]) << "," << OptInt(p.tof[1]) << "," << OptInt(p.tof[2]) << "],"
        << "\"battery_v\":" << std::setprecision(2) << RoundTo(p.battery_v, 2) << ","
        << "\"wd\":" << p.wd << ","
        << "\"capture_count_s\":" << p.capture_count_s
        << "}";
    return oss.str();
}

std::string MakeEventJson(int seq, double t, const std::string& ev, const std::string& phase, const std::string& data_json) {
    std::ostringstream oss;
    oss << "{"
        << "\"type\":\"event\","
        << "\"source\":\"sim\","
        << "\"seq\":" << seq << ","
        << "\"t\":" << std::fixed << std::setprecision(3) << RoundTo(t, 3) << ","
        << "\"event\":\"" << ev << "\","
        << "\"phase\":\"" << phase << "\","
        << "\"data\":" << data_json
        << "}";
    return oss.str();
}

std::string MakeLinkJson(const std::string& status, double loss_rate, double rtt_ms) {
    std::ostringstream oss;
    oss << std::fixed
        << "{"
        << "\"type\":\"link\","
        << "\"status\":\"" << status << "\","
        << "\"loss_rate\":" << std::setprecision(3) << std::clamp(loss_rate, 0.0, 1.0) << ","
        << "\"rtt_ms\":" << std::setprecision(1) << std::max(1.0, rtt_ms)
        << "}";
    return oss.str();
}

std::optional<std::string> JsonGetString(const std::string& s, const std::string& key) {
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

std::optional<std::array<double, 3>> JsonGetArray3(const std::string& s, const std::string& key) {
    std::string pat = "\"" + key + "\"";
    auto pos = s.find(pat);
    if (pos == std::string::npos) return std::nullopt;
    pos = s.find(':', pos + pat.size());
    if (pos == std::string::npos) return std::nullopt;
    size_t lb = s.find_first_not_of(" \t\r\n", pos + 1);
    if (lb == std::string::npos || s[lb] != '[') return std::nullopt;
    auto rb = s.find(']', lb + 1);
    if (rb == std::string::npos) return std::nullopt;

    std::array<double, 3> vals{};
    std::istringstream iss(s.substr(lb + 1, rb - lb - 1));
    for (int i = 0; i < 3; ++i) {
        std::string tok;
        if (!std::getline(iss, tok, ',')) return std::nullopt;
        try { vals[i] = std::stod(tok); } catch (...) { return std::nullopt; }
    }
    return vals;
}

std::optional<double> JsonGetNumber(const std::string& s, const std::string& key) {
    std::string pat = "\"" + key + "\"";
    auto pos = s.find(pat);
    if (pos == std::string::npos) return std::nullopt;
    pos = s.find(':', pos + pat.size());
    if (pos == std::string::npos) return std::nullopt;
    size_t start = s.find_first_of("-0123456789.", pos + 1);
    if (start == std::string::npos) return std::nullopt;
    try { return std::stod(s.substr(start)); } catch (...) { return std::nullopt; }
}

void JpgWriteCb(void* ctx, void* data, int size) {
    auto* out = static_cast<std::string*>(ctx);
    out->append(static_cast<const char*>(data), static_cast<size_t>(size));
}

std::string RenderCameraJpeg(const TelemetryPkt& pkt) {
    const int w = 640, h = 360;
    std::vector<uint8_t> rgb(static_cast<size_t>(w) * h * 3);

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
        for (int k = 0; k < thick; ++k) {
            for (int x = x0; x <= x1; ++x) { set_px(x, y0 + k, r, g, b); set_px(x, y1 - k, r, g, b); }
            for (int y = y0; y <= y1; ++y) { set_px(x0 + k, y, r, g, b); set_px(x1 - k, y, r, g, b); }
        }
    };

    auto draw_corner_box = [&](int x0, int y0, int x1, int y1, int len, uint8_t r, uint8_t g, uint8_t b) {
        for (int k = 0; k < 2; ++k) {
            for (int x = x0; x <= x0 + len; ++x) { set_px(x, y0 + k, r, g, b); set_px(x, y1 - k, r, g, b); }
            for (int x = x1 - len; x <= x1; ++x) { set_px(x, y0 + k, r, g, b); set_px(x, y1 - k, r, g, b); }
            for (int y = y0; y <= y0 + len; ++y) { set_px(x0 + k, y, r, g, b); set_px(x1 - k, y, r, g, b); }
            for (int y = y1 - len; y <= y1; ++y) { set_px(x0 + k, y, r, g, b); set_px(x1 - k, y, r, g, b); }
        }
    };

    const int horizon = 132;
    fill_rect(0, 0, w - 1, horizon - 1, 22, 27, 34);
    fill_rect(0, horizon, w - 1, h - 1, 30, 35, 42);

    // Subtle pan-responsive grid backdrop
    const int pan_shift = static_cast<int>(std::round(-pkt.pan_deg * 4.5));
    for (int gx = -640; gx < 1280; gx += 80) {
        int sx = ((gx + pan_shift) % w + w) % w;
        fill_rect(sx, 0, sx, horizon - 1, 34, 42, 52);
        fill_rect(sx, horizon, sx, h - 1, 42, 48, 57);
    }
    for (int gy = horizon + 24; gy < h; gy += 36) {
        fill_rect(0, gy, w - 1, gy, 40, 46, 55);
    }
    fill_rect(0, horizon, w - 1, horizon + 1, 64, 74, 88);

    // Target rendering aligned with err_x and w_px
    if (pkt.target_dist_m.has_value() && pkt.det_source.has_value() &&
        (*pkt.det_source == "YOLO" || *pkt.det_source == "KALMAN")) {
        const double dist = std::max(*pkt.target_dist_m, 0.30);
        const double err_x = pkt.err_x.value_or(0.0);
        const double bw_f = pkt.w_px.has_value() ? (*pkt.w_px * 0.72) : (210.0 / dist);
        const int bw = std::clamp(static_cast<int>(bw_f), 46, 300);
        const int bh = std::clamp(static_cast<int>(bw * 0.66), 34, 210);
        const int cx = std::clamp(static_cast<int>(w * 0.5 + err_x), bw / 2 + 6, w - bw / 2 - 6);
        const int cy = std::clamp(static_cast<int>(horizon + 92.0 / dist), horizon + 18, h - bh / 2 - 10);

        const int x0 = cx - bw / 2, y0 = cy - bh / 2;
        const int x1 = cx + bw / 2, y1 = cy + bh / 2;

        // Outlaw silhouette (dimmed slightly under Kalman coast)
        const bool is_yolo = (*pkt.det_source == "YOLO");
        const uint8_t cr = is_yolo ? 232 : 160;
        const uint8_t cg = is_yolo ? 116 : 96;
        const uint8_t cb = is_yolo ? 36 : 52;
        fill_rect(x0 + 8, y0 + 14, x1 - 8, y1 - 8, cr, cg, cb);
        fill_rect(x0 + 18, y0 + 4, x1 - 18, y0 + 18, 52, 48, 50);

        if (is_yolo) {
            stroke_rect(x0, y0, x1, y1, 2, 46, 214, 136);
        } else {
            draw_corner_box(x0, y0, x1, y1, std::max(12, bw / 5), 240, 180, 48);
        }
    } else {
        // Scanning indicator bar when target is not visible
        const int scan_x = std::clamp(static_cast<int>((0.5 + pkt.pan_deg / 120.0) * w), 10, w - 10);
        fill_rect(scan_x - 1, 26, scan_x + 1, h - 26, 62, 146, 224);
    }

    // Foreground obstacle silhouette if left or center ToF detects < 450 mm
    const int min_front_tof = std::min(pkt.tof[0].value_or(9999), pkt.tof[1].value_or(9999));
    if (min_front_tof < 450) {
        fill_rect(14, h - 150, 215, h - 1, 68, 72, 78);
        stroke_rect(14, h - 150, 215, h - 1, 3, 218, 138, 36);
        for (int sy = h - 142; sy < h - 8; sy += 24) {
            fill_rect(18, sy, 211, sy + 6, 178, 92, 34);
        }
    }

    // Center reticle
    fill_rect(w / 2 - 16, h / 2, w / 2 + 16, h / 2, 180, 186, 196);
    fill_rect(w / 2, h / 2 - 16, w / 2, h / 2 + 16, 180, 186, 196);

    // Watchdog warning stripe
    if (pkt.wd != 0) {
        stroke_rect(3, 3, w - 4, h - 4, 4, 216, 52, 52);
    }

    std::string jpeg_bytes;
    jpeg_bytes.reserve(32768);
    stbi_write_jpg_to_func(JpgWriteCb, &jpeg_bytes, w, h, 3, rgb.data(), 75);
    return jpeg_bytes;
}

double ComputeErrX(SimDyn& d, double dt, double noise_px) {
    d.err_x_noise += (RandNorm(noise_px) - d.err_x_noise) * std::min(1.0, dt * 6.0);
    return std::clamp((d.target_bearing_deg - d.pan_deg) * kPxPerDeg + d.err_x_noise, -320.0, 320.0);
}

void StepPursuitControl(SimDyn& d, double base_pct, double target_speed_mps, double sway_dps, double dt) {
    UpdatePanServo(d, d.target_bearing_deg, dt);
    const double scaled_base = std::clamp(base_pct * d.speed_kp_scale, 0.0, 100.0);
    const double turn_pct = std::clamp(d.target_bearing_deg * 0.95 * d.steer_kp_scale, -40.0, 40.0);
    UpdateChassis(d, scaled_base + turn_pct, scaled_base - turn_pct, kNormalMotorSlew, target_speed_mps, sway_dps, dt);
}


std::optional<TelemetryPkt> StepNominal(
    SimDyn& d, int seq, double t, double dt, const SimState& st) {
    const double stop_dist = std::max(0.25, st.capture_dist_m - 0.04);
    d.stage_t += dt;

    switch (d.nom_stage) {
        case NominalStage::Patrol: {
            UpdatePanServo(d, 38.0 * std::sin(t * 1.15), dt);
            UpdateChassis(d, 34.0, 29.0, kNormalMotorSlew, 0.0, 0.0, dt);
            if (d.stage_t >= 3.5) {
                d.dist_m = 2.20;
                d.target_bearing_deg = 22.0;
                d.nom_stage = NominalStage::Acquire;
                d.stage_t = 0.0;
            }
            return MakePacket(seq, t, "PATROL", false, std::nullopt, d, st, std::nullopt, std::nullopt, false, 0, 0);
        }
        case NominalStage::Acquire: {
            StepPursuitControl(d, 44.0, 0.12, 5.0 * std::sin(t * 0.6), dt);
            const double err_x = ComputeErrX(d, dt, 4.5);
            const double conf = std::clamp(0.75 + 0.13 * std::min(1.0, d.stage_t / 2.2), 0.70, 0.90);
            if ((d.stage_t >= 1.8 && std::abs(err_x) < 28.0 && std::abs(d.target_bearing_deg) < 18.0) || d.stage_t >= 4.0) {
                d.nom_stage = NominalStage::Pursuit;
                d.stage_t = 0.0;
            }
            return MakePacket(seq, t, "ACQUIRE", true, "YOLO", d, st, conf, err_x, false, 0, 0);
        }
        case NominalStage::Pursuit: {
            const double base = std::clamp((d.dist_m - stop_dist) * 82.0, 26.0, 76.0);
            StepPursuitControl(d, base, 0.11, 14.0 * std::sin(t * 0.55), dt);
            const double err_x = ComputeErrX(d, dt, 3.0);
            const double conf = std::clamp(0.89 + 0.06 * std::min(1.0, d.stage_t / 3.0) + RandNorm(0.01), 0.84, 0.96);
            if (d.dist_m <= st.capture_dist_m + 0.28 || d.stage_t >= 11.0) {
                d.nom_stage = NominalStage::Approach;
                d.stage_t = 0.0;
            }
            return MakePacket(seq, t, "PURSUIT", true, "YOLO", d, st, conf, err_x, false, 0, 0);
        }
        case NominalStage::Approach: {
            const double rem = std::max(0.0, d.dist_m - stop_dist);
            const double base = std::clamp(rem * 90.0, 0.0, 30.0);
            StepPursuitControl(d, base, 0.0, 0.0, dt);
            const double err_x = ComputeErrX(d, dt, 1.8);
            const double conf = std::clamp(0.95 + RandNorm(0.01), 0.92, 0.98);
            if ((d.dist_m <= stop_dist + 0.025 && std::abs(d.wheel_l) < 6.0 && std::abs(d.wheel_r) < 6.0) || d.stage_t >= 4.5) {
                if (std::abs(d.target_bearing_deg) < 3.5) {
                    d.target_bearing_deg = 7.5;  // small real alignment nudge
                }
                d.nom_stage = NominalStage::Align;
                d.stage_t = 0.0;
            }
            return MakePacket(seq, t, "APPROACH", true, "YOLO", d, st, conf, err_x, false, 0, 0);
        }
        case NominalStage::Align: {
            UpdatePanServo(d, d.target_bearing_deg, dt);
            const double turn = std::clamp(d.target_bearing_deg * 1.6, -15.0, 15.0);
            UpdateChassis(d, turn, -turn, kNormalMotorSlew, 0.0, 0.0, dt);
            const double err_x = ComputeErrX(d, dt, 1.2);
            if ((d.stage_t >= 0.9 && std::abs(d.target_bearing_deg) < 1.8 && std::abs(d.pan_deg) < 2.2) || d.stage_t >= 3.2) {
                d.doc_elapsed_s = 0.0;
                d.nom_stage = NominalStage::Document;
                d.stage_t = 0.0;
            }
            return MakePacket(seq, t, "ALIGN", true, "YOLO", d, st, 0.97, err_x, false, 0, 0);
        }
        case NominalStage::Document: {
            UpdatePanServo(d, d.target_bearing_deg, dt);
            UpdateChassis(d, 0.0, 0.0, kNormalMotorSlew, 0.0, 0.0, dt);
            d.doc_elapsed_s += dt;
            const double err_x = ComputeErrX(d, dt, 1.0);
            const int cnt = std::clamp(static_cast<int>(d.doc_elapsed_s) + 1, 1, std::max(1, st.capture_time_s));
            if (d.doc_elapsed_s >= static_cast<double>(std::max(1, st.capture_time_s))) {
                d.nom_stage = NominalStage::Notify;
                d.stage_t = 0.0;
            }
            return MakePacket(seq, t, "DOCUMENT", true, "YOLO", d, st, 0.98, err_x, false, 0, cnt);
        }
        case NominalStage::Notify: {
            UpdatePanServo(d, d.target_bearing_deg, dt);
            UpdateChassis(d, 0.0, 0.0, kNormalMotorSlew, 0.0, 0.0, dt);
            const double err_x = ComputeErrX(d, dt, 1.0);
            if (d.stage_t >= 2.8) {
                d.nom_stage = NominalStage::Patrol;
                d.stage_t = 0.0;
            }
            return MakePacket(seq, t, "NOTIFY", true, "YOLO", d, st, 0.98, err_x, false, 0, st.capture_time_s);
        }
    }
    return std::nullopt;
}

std::optional<TelemetryPkt> StepKalman(
    SimDyn& d, int seq, double t, double dt, const SimState& st) {
    d.stage_t += dt;
    switch (d.kal_stage) {
        case KalmanStage::YoloPursuit: {
            StepPursuitControl(d, 58.0, 0.24, 12.0 * std::sin(t * 0.7), dt);
            const double err_x = ComputeErrX(d, dt, 3.0);
            const double conf = std::clamp(0.91 + RandNorm(0.015), 0.86, 0.96);
            if (d.stage_t >= 3.5) {
                d.kal_stage = KalmanStage::KalmanCoast;
                d.coast_conf = conf;
                d.coast_bearing_rate = (d.target_bearing_deg >= 0.0) ? 14.0 : -14.0;
                d.stage_t = 0.0;
            }
            return MakePacket(seq, t, "PURSUIT", true, "YOLO", d, st, conf, err_x, false, 0, 0);
        }
        case KalmanStage::KalmanCoast: {
            // Predicted coast slows down gradually while confidence decays
            d.coast_conf = std::max(0.38, d.coast_conf - 0.21 * dt);
            const double predicted_pan = d.pan_deg + d.coast_bearing_rate * dt;
            UpdatePanServo(d, predicted_pan, dt);
            const double base = std::max(26.0, 56.0 - 11.0 * d.stage_t);
            const double turn = std::clamp(d.pan_deg * 0.65, -20.0, 20.0);
            UpdateChassis(d, base + turn, base - turn, kNormalMotorSlew, 0.20, d.coast_bearing_rate * 0.6, dt);
            const double err_x = std::clamp((d.target_bearing_deg - d.pan_deg) * kPxPerDeg, -320.0, 320.0);
            if (d.stage_t >= 2.6) {
                d.kal_stage = KalmanStage::LostSearch;
                d.stage_t = 0.0;
            }
            return MakePacket(seq, t, "PURSUIT", false, "KALMAN", d, st, d.coast_conf, err_x, false, 0, 0);
        }
        case KalmanStage::LostSearch: {
            UpdatePanServo(d, 44.0 * std::sin(d.stage_t * 2.2), dt);
            const double pivot = 20.0 * ((d.coast_bearing_rate >= 0.0) ? 1.0 : -1.0);
            UpdateChassis(d, pivot, -pivot, kNormalMotorSlew, 0.05, 0.0, dt);
            if (d.stage_t >= 3.0) {
                d.dist_m = 1.60;
                d.target_bearing_deg = std::clamp(d.pan_deg + 8.0, -35.0, 35.0);
                d.kal_stage = KalmanStage::ReAcquire;
                d.stage_t = 0.0;
            }
            return MakePacket(seq, t, "LOST", false, std::nullopt, d, st, std::nullopt, std::nullopt, false, 0, 0);
        }
        case KalmanStage::ReAcquire: {
            StepPursuitControl(d, 48.0, 0.22, 0.0, dt);
            const double err_x = ComputeErrX(d, dt, 3.2);
            const double conf = std::clamp(0.79 + 0.14 * std::min(1.0, d.stage_t / 2.5), 0.76, 0.94);
            if (d.stage_t >= 3.0) {
                d.kal_stage = KalmanStage::YoloPursuit;
                d.stage_t = 0.0;
            }
            return MakePacket(seq, t, "ACQUIRE", true, "YOLO", d, st, conf, err_x, false, 0, 0);
        }
    }
    return std::nullopt;
}

std::optional<TelemetryPkt> StepObstacle(
    SimDyn& d, int seq, double t, double dt, const SimState& st) {
    d.stage_t += dt;
    if (d.obs_phase == 0 && d.stage_t == dt) {
        d.dist_m = 1.50;
        d.target_bearing_deg = 4.0;
        d.obstacle_dist_m = 2.60;
    }

    if (d.stage_t < 2.0) {
        d.obstacle_dist_m = 2.60;
        StepPursuitControl(d, 62.0, 0.30, 3.0 * std::sin(t * 0.6), dt);
    } else if (d.stage_t < 4.4) {
        // Obstacle moves into front-left corridor
        const double u = (d.stage_t - 2.0) / 2.4;
        d.obstacle_dist_m = 1.85 - (1.85 - 0.23) * u;
        const bool hard_stop = (d.obstacle_dist_m < 0.32);
        const double base = hard_stop ? 0.0 : std::clamp((d.obstacle_dist_m - 0.28) * 65.0, 12.0, 58.0);
        UpdatePanServo(d, d.target_bearing_deg, dt);
        UpdateChassis(d, base, base, hard_stop ? kBrakeMotorSlew : kNormalMotorSlew, hard_stop ? 0.0 : 0.08, 0.0, dt);
    } else if (d.stage_t < 7.4) {
        // Stopped while obstacle blocks path
        d.obstacle_dist_m = 0.23 + 0.012 * std::sin(t * 1.4);
        UpdatePanServo(d, d.target_bearing_deg, dt);
        UpdateChassis(d, 0.0, 0.0, kBrakeMotorSlew, 0.0, 0.0, dt);
    } else if (d.stage_t < 10.0) {
        // Obstacle clears out smoothly, rover waits until > 0.65m then resumes
        const double u = (d.stage_t - 7.4) / 2.6;
        d.obstacle_dist_m = 0.24 + 1.95 * u;
        const double base = (d.obstacle_dist_m > 0.65) ? std::clamp((d.obstacle_dist_m - 0.65) * 42.0, 0.0, 56.0) : 0.0;
        StepPursuitControl(d, base, 0.24, 0.0, dt);
    } else {
        d.stage_t = 0.0;
        d.dist_m = 1.50;
        d.obstacle_dist_m = 2.60;
    }

    const double err_x = ComputeErrX(d, dt, 2.2);
    return MakePacket(seq, t, "PURSUIT", true, "YOLO", d, st, 0.94, err_x, d.obstacle_dist_m < 2.0, 0, 0);
}

std::optional<TelemetryPkt> StepWatchdog(
    SimDyn& d, int seq, double t, double dt, const SimState& st) {
    d.stage_t += dt;
    if (d.stage_t < 3.2) {
        d.rtt_ms = 22.0 + RandNorm(2.8);
        d.loss_rate = 0.0;
        StepPursuitControl(d, 56.0, 0.26, 8.0 * std::sin(t * 0.6), dt);
        return MakePacket(seq, t, "PURSUIT", true, "YOLO", d, st, 0.93, ComputeErrX(d, dt, 2.5), false, 0, 0);
    } else if (d.stage_t < 4.7) {
        const double u = (d.stage_t - 3.2) / 1.5;
        d.rtt_ms = 26.0 + 210.0 * u + RandNorm(8.0);
        d.loss_rate = 0.22 * u;
        StepPursuitControl(d, 54.0, 0.25, 0.0, dt);
        return MakePacket(seq, t, "PURSUIT", true, "YOLO", d, st, 0.91, ComputeErrX(d, dt, 3.0), false, 0, 0);
    } else if (d.stage_t < 7.0) {
        // Watchdog trip -> emergency brake slew
        d.rtt_ms = 265.0 + RandNorm(15.0);
        d.loss_rate = 0.35;
        UpdatePanServo(d, d.pan_deg, dt);
        UpdateChassis(d, 0.0, 0.0, kBrakeMotorSlew, 0.0, 0.0, dt);
        return MakePacket(seq, t, "PURSUIT", true, "YOLO", d, st, 0.89, ComputeErrX(d, dt, 2.5), false, 1, 0);
    } else if (d.stage_t < 10.7) {
        // 3.7s link silence -> triggers LINK LOST in UI (>3.0s watchdog)
        return std::nullopt;
    } else if (d.stage_t < 13.5) {
        const double u = (d.stage_t - 10.7) / 2.8;
        d.rtt_ms = 115.0 * (1.0 - u) + 24.0 * u + RandNorm(4.0);
        d.loss_rate = std::max(0.0, 0.14 * (1.0 - u));
        StepPursuitControl(d, 38.0, 0.20, 0.0, dt);
        return MakePacket(seq, t, "ACQUIRE", true, "YOLO", d, st, 0.90, ComputeErrX(d, dt, 2.8), false, 0, 0);
    } else {
        d.stage_t = 0.0;
        d.dist_m = 1.45;
        return MakePacket(seq, t, "PURSUIT", true, "YOLO", d, st, 0.92, ComputeErrX(d, dt, 2.5), false, 0, 0);
    }
}

std::optional<TelemetryPkt> StepShowcase(
    SimDyn& d, int seq, double t, double dt, const SimState& st,
    std::vector<std::string>& extra_events) {
    const double stop_dist = std::max(0.25, st.capture_dist_m - 0.04);
    d.stage_t += dt;

    switch (d.sc_stage) {
        case ShowcaseStage::Patrol: {
            d.rtt_ms = 22.0 + RandNorm(2.2);
            d.loss_rate = 0.0;
            UpdatePanServo(d, 40.0 * std::sin(t * 1.15), dt);
            UpdateChassis(d, 33.0, 29.0, kNormalMotorSlew, 0.0, 0.0, dt);
            if (d.stage_t >= 3.5) {
                d.dist_m = 2.15;
                d.target_bearing_deg = 24.0;
                d.sc_stage = ShowcaseStage::Acquire1;
                d.stage_t = 0.0;
                extra_events.push_back(MakeEventJson(seq, t, "TARGET_FOUND", "ACQUIRE", "{\"source\":\"YOLO\"}"));
            }
            return MakePacket(seq, t, "PATROL", false, std::nullopt, d, st, std::nullopt, std::nullopt, false, 0, 0);
        }
        case ShowcaseStage::Acquire1: {
            StepPursuitControl(d, 46.0, 0.22, 4.0 * std::sin(t * 0.6), dt);
            const double err_x = ComputeErrX(d, dt, 4.0);
            const double conf = std::clamp(0.75 + 0.14 * std::min(1.0, d.stage_t / 2.2), 0.72, 0.90);
            if ((d.stage_t >= 1.7 && std::abs(err_x) < 28.0) || d.stage_t >= 3.6) {
                d.sc_stage = ShowcaseStage::Pursuit1;
                d.stage_t = 0.0;
            }
            return MakePacket(seq, t, "ACQUIRE", true, "YOLO", d, st, conf, err_x, false, 0, 0);
        }
        case ShowcaseStage::Pursuit1: {
            StepPursuitControl(d, 62.0, 0.26, 14.0 * std::sin(t * 0.65), dt);
            const double err_x = ComputeErrX(d, dt, 2.8);
            const double conf = std::clamp(0.91 + RandNorm(0.015), 0.87, 0.96);
            if (d.stage_t >= 4.0) {
                d.coast_conf = conf;
                d.coast_bearing_rate = (d.target_bearing_deg >= 0.0) ? 14.0 : -14.0;
                d.sc_stage = ShowcaseStage::KalmanCoast;
                d.stage_t = 0.0;
            }
            return MakePacket(seq, t, "PURSUIT", true, "YOLO", d, st, conf, err_x, false, 0, 0);
        }
        case ShowcaseStage::KalmanCoast: {
            d.coast_conf = std::max(0.40, d.coast_conf - 0.21 * dt);
            UpdatePanServo(d, d.pan_deg + d.coast_bearing_rate * dt, dt);
            const double base = std::max(28.0, 58.0 - 11.0 * d.stage_t);
            const double turn = std::clamp(d.pan_deg * 0.65, -20.0, 20.0);
            UpdateChassis(d, base + turn, base - turn, kNormalMotorSlew, 0.22, d.coast_bearing_rate * 0.55, dt);
            const double err_x = std::clamp((d.target_bearing_deg - d.pan_deg) * kPxPerDeg, -320.0, 320.0);
            if (d.stage_t >= 2.4) {
                d.sc_stage = ShowcaseStage::LostSearch;
                d.stage_t = 0.0;
                extra_events.push_back(MakeEventJson(seq, t, "TARGET_LOST", "LOST", "{\"reason\":\"occlusion\"}"));
            }
            return MakePacket(seq, t, "PURSUIT", false, "KALMAN", d, st, d.coast_conf, err_x, false, 0, 0);
        }
        case ShowcaseStage::LostSearch: {
            UpdatePanServo(d, 44.0 * std::sin(d.stage_t * 2.2), dt);
            const double pivot = 20.0 * ((d.coast_bearing_rate >= 0.0) ? 1.0 : -1.0);
            UpdateChassis(d, pivot, -pivot, kNormalMotorSlew, 0.0, 0.0, dt);
            if (d.stage_t >= 2.8) {
                d.target_bearing_deg = std::clamp(d.pan_deg + 8.0, -34.0, 34.0);
                d.dist_m = std::max(d.dist_m, 1.55);
                d.sc_stage = ShowcaseStage::Acquire2;
                d.stage_t = 0.0;
                extra_events.push_back(MakeEventJson(seq, t, "TARGET_FOUND", "ACQUIRE", "{\"source\":\"YOLO\"}"));
            }
            return MakePacket(seq, t, "LOST", false, std::nullopt, d, st, std::nullopt, std::nullopt, false, 0, 0);
        }
        case ShowcaseStage::Acquire2: {
            StepPursuitControl(d, 50.0, 0.24, 0.0, dt);
            const double err_x = ComputeErrX(d, dt, 3.0);
            const double conf = std::clamp(0.80 + 0.13 * std::min(1.0, d.stage_t / 2.2), 0.77, 0.94);
            if ((d.stage_t >= 1.5 && std::abs(err_x) < 28.0) || d.stage_t >= 3.2) {
                d.sc_stage = ShowcaseStage::Pursuit2;
                d.stage_t = 0.0;
            }
            return MakePacket(seq, t, "ACQUIRE", true, "YOLO", d, st, conf, err_x, false, 0, 0);
        }
        case ShowcaseStage::Pursuit2: {
            StepPursuitControl(d, 60.0, 0.28, 6.0 * std::sin(t * 0.6), dt);
            if (d.stage_t >= 2.4) {
                d.obstacle_dist_m = 1.75;
                d.sc_stage = ShowcaseStage::ObstacleEvent;
                d.stage_t = 0.0;
            }
            return MakePacket(seq, t, "PURSUIT", true, "YOLO", d, st, 0.93, ComputeErrX(d, dt, 2.5), false, 0, 0);
        }
        case ShowcaseStage::ObstacleEvent: {
            if (d.stage_t < 2.1) {
                const double u = d.stage_t / 2.1;
                d.obstacle_dist_m = 1.75 - (1.75 - 0.23) * u;
                const bool hard_stop = (d.obstacle_dist_m < 0.32);
                const double base = hard_stop ? 0.0 : std::clamp((d.obstacle_dist_m - 0.28) * 62.0, 12.0, 56.0);
                UpdatePanServo(d, d.target_bearing_deg, dt);
                UpdateChassis(d, base, base, hard_stop ? kBrakeMotorSlew : kNormalMotorSlew, hard_stop ? 0.0 : 0.08, 0.0, dt);
            } else if (d.stage_t < 4.9) {
                d.obstacle_dist_m = 0.23 + 0.012 * std::sin(t * 1.4);
                UpdatePanServo(d, d.target_bearing_deg, dt);
                UpdateChassis(d, 0.0, 0.0, kBrakeMotorSlew, 0.0, 0.0, dt);
            } else if (d.stage_t < 7.4) {
                const double u = (d.stage_t - 4.9) / 2.5;
                d.obstacle_dist_m = 0.24 + 1.95 * u;
                const double base = (d.obstacle_dist_m > 0.65) ? std::clamp((d.obstacle_dist_m - 0.65) * 42.0, 0.0, 54.0) : 0.0;
                StepPursuitControl(d, base, 0.14, 0.0, dt);
            } else {
                d.obstacle_dist_m = 3.0;
                d.sc_stage = ShowcaseStage::Pursuit3;
                d.stage_t = 0.0;
            }
            return MakePacket(seq, t, "PURSUIT", true, "YOLO", d, st, 0.94, ComputeErrX(d, dt, 2.2), d.obstacle_dist_m < 2.0, 0, 0);
        }
        case ShowcaseStage::Pursuit3: {
            const double base = std::clamp((d.dist_m - stop_dist) * 84.0, 26.0, 74.0);
            StepPursuitControl(d, base, 0.05, 8.0 * std::sin(t * 0.6), dt);
            if (d.dist_m <= st.capture_dist_m + 0.28 || d.stage_t >= 6.0) {
                d.sc_stage = ShowcaseStage::Approach;
                d.stage_t = 0.0;
            }
            return MakePacket(seq, t, "PURSUIT", true, "YOLO", d, st, 0.94, ComputeErrX(d, dt, 2.2), false, 0, 0);
        }
        case ShowcaseStage::Approach: {
            const double rem = std::max(0.0, d.dist_m - stop_dist);
            const double base = std::clamp(rem * 90.0, 0.0, 30.0);
            StepPursuitControl(d, base, 0.0, 0.0, dt);
            if ((d.dist_m <= stop_dist + 0.025 && std::abs(d.wheel_l) < 6.0 && std::abs(d.wheel_r) < 6.0) || d.stage_t >= 4.5) {
                if (std::abs(d.target_bearing_deg) < 3.5) d.target_bearing_deg = 7.5;
                d.sc_stage = ShowcaseStage::Align;
                d.stage_t = 0.0;
            }
            return MakePacket(seq, t, "APPROACH", true, "YOLO", d, st, 0.96, ComputeErrX(d, dt, 1.5), false, 0, 0);
        }
        case ShowcaseStage::Align: {
            UpdatePanServo(d, d.target_bearing_deg, dt);
            const double turn = std::clamp(d.target_bearing_deg * 1.6, -15.0, 15.0);
            UpdateChassis(d, turn, -turn, kNormalMotorSlew, 0.0, 0.0, dt);
            if ((d.stage_t >= 0.9 && std::abs(d.target_bearing_deg) < 1.8 && std::abs(d.pan_deg) < 2.2) || d.stage_t >= 3.0) {
                d.doc_elapsed_s = 0.0;
                d.sc_stage = ShowcaseStage::Document;
                d.stage_t = 0.0;
            }
            return MakePacket(seq, t, "ALIGN", true, "YOLO", d, st, 0.97, ComputeErrX(d, dt, 1.2), false, 0, 0);
        }
        case ShowcaseStage::Document: {
            UpdatePanServo(d, d.target_bearing_deg, dt);
            UpdateChassis(d, 0.0, 0.0, kNormalMotorSlew, 0.0, 0.0, dt);
            d.doc_elapsed_s += dt;
            const int cnt = std::clamp(static_cast<int>(d.doc_elapsed_s) + 1, 1, std::max(1, st.capture_time_s));
            if (d.doc_elapsed_s >= static_cast<double>(std::max(1, st.capture_time_s))) {
                d.sc_stage = ShowcaseStage::Notify;
                d.stage_t = 0.0;
            }
            return MakePacket(seq, t, "DOCUMENT", true, "YOLO", d, st, 0.98, ComputeErrX(d, dt, 1.0), false, 0, cnt);
        }
        case ShowcaseStage::Notify: {
            UpdatePanServo(d, d.target_bearing_deg, dt);
            UpdateChassis(d, 0.0, 0.0, kNormalMotorSlew, 0.0, 0.0, dt);
            if (d.stage_t >= 2.8) {
                d.sc_stage = ShowcaseStage::PullAway;
                d.stage_t = 0.0;
            }
            return MakePacket(seq, t, "NOTIFY", true, "YOLO", d, st, 0.98, ComputeErrX(d, dt, 1.0), false, 0, st.capture_time_s);
        }
        case ShowcaseStage::PullAway: {
            StepPursuitControl(d, 58.0, 0.72, 6.0 * std::sin(t * 0.7), dt);
            if (d.dist_m >= 1.38 || d.stage_t >= 2.6) {
                d.sc_stage = ShowcaseStage::WatchdogPursuit;
                d.stage_t = 0.0;
            }
            return MakePacket(seq, t, "PURSUIT", true, "YOLO", d, st, 0.93, ComputeErrX(d, dt, 2.5), false, 0, 0);
        }
        case ShowcaseStage::WatchdogPursuit: {
            d.rtt_ms = 24.0 + RandNorm(2.8);
            d.loss_rate = 0.0;
            StepPursuitControl(d, 58.0, 0.28, 0.0, dt);
            if (d.stage_t >= 2.2) {
                d.sc_stage = ShowcaseStage::WatchdogDegrade;
                d.stage_t = 0.0;
            }
            return MakePacket(seq, t, "PURSUIT", true, "YOLO", d, st, 0.92, ComputeErrX(d, dt, 2.5), false, 0, 0);
        }
        case ShowcaseStage::WatchdogDegrade: {
            const double u = std::min(1.0, d.stage_t / 1.5);
            d.rtt_ms = 28.0 + 210.0 * u + RandNorm(8.0);
            d.loss_rate = 0.24 * u;
            StepPursuitControl(d, 54.0, 0.26, 0.0, dt);
            if (d.stage_t >= 1.5) {
                d.sc_stage = ShowcaseStage::WatchdogTrip;
                d.stage_t = 0.0;
            }
            return MakePacket(seq, t, "PURSUIT", true, "YOLO", d, st, 0.90, ComputeErrX(d, dt, 3.0), false, 0, 0);
        }
        case ShowcaseStage::WatchdogTrip: {
            d.rtt_ms = 265.0 + RandNorm(14.0);
            d.loss_rate = 0.35;
            UpdatePanServo(d, d.pan_deg, dt);
            UpdateChassis(d, 0.0, 0.0, kBrakeMotorSlew, 0.0, 0.0, dt);
            if (d.stage_t >= 2.2) {
                d.sc_stage = ShowcaseStage::WatchdogSilence;
                d.stage_t = 0.0;
            }
            return MakePacket(seq, t, "PURSUIT", true, "YOLO", d, st, 0.89, ComputeErrX(d, dt, 2.5), false, 1, 0);
        }
        case ShowcaseStage::WatchdogSilence: {
            if (d.stage_t >= 3.7) {
                d.sc_stage = ShowcaseStage::WatchdogRecover;
                d.stage_t = 0.0;
            }
            return std::nullopt;
        }
        case ShowcaseStage::WatchdogRecover: {
            const double u = std::min(1.0, d.stage_t / 2.4);
            d.rtt_ms = 110.0 * (1.0 - u) + 23.0 * u + RandNorm(4.0);
            d.loss_rate = std::max(0.0, 0.14 * (1.0 - u));
            StepPursuitControl(d, 38.0, 0.18, 0.0, dt);
            if (d.stage_t >= 2.5) {
                d.sc_stage = ShowcaseStage::Patrol;
                d.stage_t = 0.0;
            }
            return MakePacket(seq, t, "ACQUIRE", true, "YOLO", d, st, 0.90, ComputeErrX(d, dt, 2.8), false, 0, 0);
        }
    }
    return std::nullopt;
}

}  // namespace

int main(int argc, char** argv) {
    std::string scenario = "showcase";
    int port = 8000;

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--help" || arg == "-h") {
            std::cout << "Usage: " << argv[0] << " [--scenario showcase|nominal|kalman|obstacle|watchdog] [--port 8000]\n";
            return 0;
        } else if (arg == "--scenario" && i + 1 < argc) {
            scenario = argv[++i];
        } else if (arg == "--port" && i + 1 < argc) {
            port = std::stoi(argv[++i]);
        }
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
                auto type = JsonGetString(msg->str, "type");
                if (!type.has_value()) return;
                int cmd_id = static_cast<int>(JsonGetNumber(msg->str, "cmd_id").value_or(0));
                std::string reason;
                bool ok = true;

                {
                    std::lock_guard<std::mutex> lk(g_mtx);
                    if (*type == "COMMAND") {
                        auto act = JsonGetString(msg->str, "action").value_or("");
                        if (act == "START_MISSION") {
                            g_state.mission_active = true;
                            reason = "START_MISSION";
                        } else if (act == "STOP") {
                            g_state.mission_active = false;
                            reason = "STOP";
                        }
                    } else if (*type == "TUNE_PARAMS") {
                        if (auto wr = JsonGetNumber(msg->str, "w_ref")) {
                            g_state.w_ref = std::clamp(*wr, 20.0, 640.0);
                        }
                        if (auto d = JsonGetNumber(msg->str, "capture_dist_m")) {
                            g_state.capture_dist_m = std::clamp(*d, 0.20, 3.00);
                        }
                        if (auto ts = JsonGetNumber(msg->str, "capture_time_s")) {
                            g_state.capture_time_s = std::clamp(static_cast<int>(std::llround(*ts)), 1, 15);
                        }
                        auto clamp_pid = [](std::array<double, 3> a) {
                            a[0] = std::clamp(a[0], 0.0, 10.0);
                            a[1] = std::clamp(a[1], 0.0, 5.0);
                            a[2] = std::clamp(a[2], 0.0, 5.0);
                            return a;
                        };
                        if (auto sp = JsonGetArray3(msg->str, "servo_pid")) g_state.servo_pid = clamp_pid(*sp);
                        if (auto tp = JsonGetArray3(msg->str, "steer_pid")) g_state.steer_pid = clamp_pid(*tp);
                        if (auto vp = JsonGetArray3(msg->str, "speed_pid")) g_state.speed_pid = clamp_pid(*vp);
                        reason = "TUNE_PARAMS";
                    } else {
                        ok = false;
                        reason = "Unsupported command: " + *type;
                    }
                }

                if (!reason.empty()) {
                    std::string ack = "{\"type\":\"ack\",\"cmd_id\":" + std::to_string(cmd_id) +
                                      ",\"ok\":" + (ok ? "true" : "false") +
                                      ",\"reason\":\"" + reason + "\"}";
                    ws.sendText(ack);
                    std::cout << "[CMD] " << *type << " (#" << cmd_id << ") -> "
                              << (ok ? "ACK OK" : "REJECTED") << " (" << reason << ")\n";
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
              << " SHERIFF C++ Realistic Test Server | Scenario: " << scenario << "\n"
              << " Telemetry : ws://localhost:" << port << "/ws/ui\n"
              << " Camera    : ws://localhost:" << port << "/ws/camera\n"
              << "============================================================\n";

    constexpr auto kPeriod = std::chrono::microseconds(33333); // ~30 Hz
    int seq = 0;
    auto t0 = std::chrono::steady_clock::now();
    double prev_t = 0.0;
    std::string last_phase;
    int last_wd = 0;
    bool last_obstacle = false;
    SimDyn dyn;

    while (true) {
        const auto loop_start = std::chrono::steady_clock::now();
        const double t = std::chrono::duration<double>(loop_start - t0).count();
        const double dt = std::clamp(t - prev_t, 0.005, 0.10);
        prev_t = t;
        seq++;

        SimState st;
        {
            std::lock_guard<std::mutex> lk(g_mtx);
            st = g_state;
        }
        dyn.servo_kp_scale = std::clamp(st.servo_pid[0] / 0.45, 0.0, 2.5);
        dyn.steer_kp_scale = std::clamp(st.steer_pid[0] / 0.60, 0.0, 2.5);
        dyn.speed_kp_scale = std::clamp(st.speed_pid[0] / 0.80, 0.0, 2.5);

        UpdateBattery(dyn, dt);

        std::vector<std::string> out_msgs;
        std::optional<TelemetryPkt> pkt;

        if (!st.mission_active) {
            UpdatePanServo(dyn, 0.0, dt);
            UpdateChassis(dyn, 0.0, 0.0, kBrakeMotorSlew, 0.0, 0.0, dt);
            dyn.rtt_ms = 20.0 + RandNorm(2.0);
            dyn.loss_rate = 0.0;
            pkt = MakePacket(seq, t, "PATROL", false, std::nullopt, dyn, st, std::nullopt, std::nullopt, false, 0, 0);
        } else if (scenario == "nominal") {
            pkt = StepNominal(dyn, seq, t, dt, st);
        } else if (scenario == "kalman") {
            pkt = StepKalman(dyn, seq, t, dt, st);
        } else if (scenario == "obstacle") {
            pkt = StepObstacle(dyn, seq, t, dt, st);
        } else if (scenario == "watchdog") {
            pkt = StepWatchdog(dyn, seq, t, dt, st);
        } else {
            pkt = StepShowcase(dyn, seq, t, dt, st, out_msgs);
        }
        dyn.prev_mission_active = st.mission_active;

        if (pkt.has_value()) {
            // Emit periodic link status (RTT / loss rate) for the top bar
            if (t - dyn.last_link_t >= 1.0) {
                dyn.last_link_t = t;
                out_msgs.push_back(MakeLinkJson("CONNECTED", dyn.loss_rate, dyn.rtt_ms));
            }

            if (pkt->phase != last_phase) {
                const std::string from = last_phase.empty() ? "INIT" : last_phase;
                out_msgs.push_back(MakeEventJson(
                    seq, t, "PHASE_CHANGE", pkt->phase,
                    "{\"from\":\"" + from + "\",\"to\":\"" + pkt->phase + "\"}"));
                if (pkt->phase == "NOTIFY") {
                    out_msgs.push_back(MakeEventJson(
                        seq, t, "CAPTURE_LOGGED", "NOTIFY",
                        "{\"dist_m\":" + OptDouble(pkt->target_dist_m, 3) + "}"));
                }
                last_phase = pkt->phase;
            }

            if (pkt->wd == 1 && last_wd == 0) {
                out_msgs.push_back(MakeEventJson(seq, t, "WATCHDOG_TRIP", pkt->phase, "{\"wd\":1}"));
            }
            last_wd = pkt->wd;

            // Obstacle stop hysteresis: trigger < 300 mm, clear > 400 mm
            int min_tof = 9999;
            for (int i = 0; i < 3; ++i) {
                if (pkt->tof[i].has_value() && *pkt->tof[i] > 0) {
                    min_tof = std::min(min_tof, *pkt->tof[i]);
                }
            }
            if (!last_obstacle && min_tof < 300) {
                last_obstacle = true;
                out_msgs.push_back(MakeEventJson(
                    seq, t, "OBSTACLE_STOP", pkt->phase,
                    "{\"tof\":[" + OptInt(pkt->tof[0]) + "," + OptInt(pkt->tof[1]) + "," + OptInt(pkt->tof[2]) + "]}"));
            } else if (last_obstacle && min_tof > 400) {
                last_obstacle = false;
            }

            out_msgs.push_back(SerializeTelemetry(*pkt));

            bool has_cam = false;
            {
                std::lock_guard<std::mutex> lk(g_mtx);
                has_cam = !g_cam_ids.empty();
            }
            std::string jpeg_frame;
            if (seq % 2 == 0 && has_cam) {
                jpeg_frame = RenderCameraJpeg(*pkt);
            }

            for (const auto& client : server.getClients()) {
                if (!jpeg_frame.empty() && client->getUrl().find("/ws/camera") != std::string::npos) {
                    client->sendBinary(jpeg_frame);
                } else if (client->getUrl().find("/ws/camera") == std::string::npos) {
                    for (const auto& m : out_msgs) client->sendText(m);
                }
            }
        }

        std::this_thread::sleep_until(loop_start + kPeriod);
    }
    return 0;
}
