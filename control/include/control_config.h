#pragma once

#include <algorithm>
#include <cctype>
#include <fstream>
#include <sstream>
#include <string>

namespace control {

struct ControlConfig {
    // Active field-test stage:
    //   1 = pan servo only (wheels forced 0)
    //   2 = vehicle heading + speed only (pan locked at 0 deg)
    //   3 = Stage 2 + ToF obstacle avoidance (pan locked at 0 deg)
    //   4 = pan servo + vehicle heading/speed together
    //   5 = full mission (search + track + avoid + 0.60 m capture/alert + lost)
    int stage = 1;

    // Camera geometry & timing
    double camera_hfov_deg = 62.0;
    bool camera_rotate_180 = true;  // true when camera is mounted upside-down (CSI cable exiting top)
    double min_dt_s = 0.01;
    double max_dt_s = 0.15;

    // Stage 1 / 4 / 5: Camera pan PID (pixel error -> deg/s)
    double cam_kp = 0.28;
    double cam_ki = 0.0;
    double cam_kd = 0.0;
    double cam_i_limit = 200.0;
    double cam_d_alpha = 0.30;
    double pan_limit_deg = 75.0;
    double pan_deadband_px = 18.0;
    double pan_max_rate_deg_s = 110.0;
    int pan_sign = -1;           // +1 normal (+ = right), -1 if servo is mounted inverted
    double pan_trim_deg = 0.0;   // mechanical zero offset

    // Stage 2..5: Heading PID (deg -> differential wheel %)
    double heading_kp = 1.6;
    double heading_ki = 0.0;
    double heading_kd = 0.08;
    double heading_i_limit = 50.0;
    double heading_d_alpha = 0.30;
    double heading_deadband_deg = 2.0;

    // Stage 2..5: Speed PID (box width px -> forward wheel %)
    double speed_kp = 0.22;
    double speed_ki = 0.0;
    double speed_kd = 0.0;
    double speed_i_limit = 50.0;
    double speed_d_alpha = 0.30;
    double w_ref_px = 190.0;          // target bbox width around 0.60 m (field-verified on Pi 4 camera)
    double max_wheel_pct = 35.0;      // safety cap for field tuning (raise toward 100 when stable)
    double wheel_slew_pct_s = 220.0;  // max wheel % change per second (0 = unlimited)
    double turn_slow_deg = 35.0;      // reduce forward speed when heading error grows
    double turn_min_factor = 0.30;
    double kalman_speed_factor = 0.50;

    // Stage 3 & 5: ToF obstacle avoidance (mm)
    double tof_safe_mm = 1000.0;
    double tof_slow_mm = 800.0;
    double tof_stop_mm = 300.0;
    double tof_min_mm = 50.0;
    double obstacle_strength = 1.0;
    double obstacle_max_push = 10.0;
    double obstacle_gain = 15.0;
    bool stage2_emergency_tof_stop = true;

    // Stage 5: 0.60 m capture, alert & lost/search behavior
    double capture_dist_mm = 650.0;         // 0.60 m target + 5 cm margin
    double capture_target_w_ratio = 0.70;   // distinguishes centered OUTLAW from a wall
    double capture_max_pan_deg = 18.0;
    double capture_max_err_px = 80.0;
    double capture_hold_s = 0.50;
    double lost_coast_s = 0.40;
    double search_pan_limit_deg = 60.0;
    double search_pan_rate_deg_s = 30.0;
    double search_turn_pct = 0.0;           // 0 = pan-only scan (safe default)

    // ESP32 hardware contract
    double low_battery_v = 10.2;
    double hw_max_wheel_cmd = 100.0;        // hardware/firmware/sheriff_son/sheriff_son.ino MAX_WHEEL_PCT = 100.0
    bool swap_wheels = false;               // set true only if L/R motor channels are physically swapped on L298N
};

namespace detail {

inline std::string trim_copy(const std::string& s) {
    size_t a = 0;
    while (a < s.size() && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    size_t b = s.size();
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

inline bool parse_bool(const std::string& v, bool& out) {
    if (v == "1" || v == "true" || v == "TRUE" || v == "yes" || v == "on") {
        out = true;
        return true;
    }
    if (v == "0" || v == "false" || v == "FALSE" || v == "no" || v == "off") {
        out = false;
        return true;
    }
    return false;
}

}  // namespace detail

inline bool load_control_config(const std::string& path, ControlConfig& cfg, std::string* err = nullptr) {
    std::ifstream in(path);
    if (!in.is_open()) {
        if (err) *err = "cannot open config file: " + path;
        return false;
    }

    ControlConfig parsed = cfg;
    std::string line;
    int line_no = 0;
    while (std::getline(in, line)) {
        ++line_no;
        size_t hash = line.find('#');
        if (hash != std::string::npos) line.resize(hash);
        line = detail::trim_copy(line);
        if (line.empty()) continue;

        size_t eq = line.find('=');
        if (eq == std::string::npos) {
            if (err) *err = "line " + std::to_string(line_no) + ": missing '='";
            return false;
        }

        std::string key = detail::trim_copy(line.substr(0, eq));
        std::string val = detail::trim_copy(line.substr(eq + 1));

        try {
            if (key == "stage") parsed.stage = std::clamp(std::stoi(val), 1, 5);
            else if (key == "camera_hfov_deg") parsed.camera_hfov_deg = std::stod(val);
            else if (key == "camera_rotate_180") {
                if (!detail::parse_bool(val, parsed.camera_rotate_180)) {
                    if (err) *err = "line " + std::to_string(line_no) + ": invalid bool for " + key;
                    return false;
                }
            }
            else if (key == "min_dt_s") parsed.min_dt_s = std::stod(val);
            else if (key == "max_dt_s") parsed.max_dt_s = std::stod(val);
            else if (key == "cam_kp") parsed.cam_kp = std::stod(val);
            else if (key == "cam_ki") parsed.cam_ki = std::stod(val);
            else if (key == "cam_kd") parsed.cam_kd = std::stod(val);
            else if (key == "cam_i_limit") parsed.cam_i_limit = std::stod(val);
            else if (key == "cam_d_alpha") parsed.cam_d_alpha = std::stod(val);
            else if (key == "pan_limit_deg") parsed.pan_limit_deg = std::stod(val);
            else if (key == "pan_deadband_px") parsed.pan_deadband_px = std::stod(val);
            else if (key == "pan_max_rate_deg_s") parsed.pan_max_rate_deg_s = std::stod(val);
            else if (key == "pan_sign") parsed.pan_sign = (std::stoi(val) < 0) ? -1 : 1;
            else if (key == "pan_trim_deg") parsed.pan_trim_deg = std::stod(val);
            else if (key == "heading_kp") parsed.heading_kp = std::stod(val);
            else if (key == "heading_ki") parsed.heading_ki = std::stod(val);
            else if (key == "heading_kd") parsed.heading_kd = std::stod(val);
            else if (key == "heading_i_limit") parsed.heading_i_limit = std::stod(val);
            else if (key == "heading_d_alpha") parsed.heading_d_alpha = std::stod(val);
            else if (key == "heading_deadband_deg") parsed.heading_deadband_deg = std::stod(val);
            else if (key == "speed_kp") parsed.speed_kp = std::stod(val);
            else if (key == "speed_ki") parsed.speed_ki = std::stod(val);
            else if (key == "speed_kd") parsed.speed_kd = std::stod(val);
            else if (key == "speed_i_limit") parsed.speed_i_limit = std::stod(val);
            else if (key == "speed_d_alpha") parsed.speed_d_alpha = std::stod(val);
            else if (key == "w_ref_px") parsed.w_ref_px = std::stod(val);
            else if (key == "max_wheel_pct") parsed.max_wheel_pct = std::clamp(std::stod(val), 0.0, 100.0);
            else if (key == "wheel_slew_pct_s") parsed.wheel_slew_pct_s = std::max(0.0, std::stod(val));
            else if (key == "turn_slow_deg") parsed.turn_slow_deg = std::max(1.0, std::stod(val));
            else if (key == "turn_min_factor") parsed.turn_min_factor = std::clamp(std::stod(val), 0.0, 1.0);
            else if (key == "kalman_speed_factor") parsed.kalman_speed_factor = std::clamp(std::stod(val), 0.0, 1.0);
            else if (key == "tof_safe_mm") parsed.tof_safe_mm = std::stod(val);
            else if (key == "tof_slow_mm") parsed.tof_slow_mm = std::stod(val);
            else if (key == "tof_stop_mm") parsed.tof_stop_mm = std::stod(val);
            else if (key == "tof_min_mm") parsed.tof_min_mm = std::stod(val);
            else if (key == "obstacle_strength") parsed.obstacle_strength = std::stod(val);
            else if (key == "obstacle_max_push") parsed.obstacle_max_push = std::stod(val);
            else if (key == "obstacle_gain") parsed.obstacle_gain = std::stod(val);
            else if (key == "stage2_emergency_tof_stop") {
                if (!detail::parse_bool(val, parsed.stage2_emergency_tof_stop)) {
                    if (err) *err = "line " + std::to_string(line_no) + ": invalid bool for " + key;
                    return false;
                }
            }
            else if (key == "capture_dist_mm") parsed.capture_dist_mm = std::stod(val);
            else if (key == "capture_target_w_ratio") parsed.capture_target_w_ratio = std::clamp(std::stod(val), 0.1, 1.5);
            else if (key == "capture_max_pan_deg") parsed.capture_max_pan_deg = std::stod(val);
            else if (key == "capture_max_err_px") parsed.capture_max_err_px = std::stod(val);
            else if (key == "capture_hold_s") parsed.capture_hold_s = std::max(0.0, std::stod(val));
            else if (key == "lost_coast_s") parsed.lost_coast_s = std::max(0.0, std::stod(val));
            else if (key == "search_pan_limit_deg") parsed.search_pan_limit_deg = std::stod(val);
            else if (key == "search_pan_rate_deg_s") parsed.search_pan_rate_deg_s = std::max(1.0, std::stod(val));
            else if (key == "search_turn_pct") parsed.search_turn_pct = std::clamp(std::stod(val), 0.0, 50.0);
            else if (key == "low_battery_v") parsed.low_battery_v = std::stod(val);
            else if (key == "hw_max_wheel_cmd") parsed.hw_max_wheel_cmd = std::max(0.1, std::stod(val));
            else if (key == "swap_wheels") {
                if (!detail::parse_bool(val, parsed.swap_wheels)) {
                    if (err) *err = "line " + std::to_string(line_no) + ": invalid bool for " + key;
                    return false;
                }
            }
            else {
                if (err) *err = "line " + std::to_string(line_no) + ": unknown key '" + key + "'";
                return false;
            }
        } catch (...) {
            if (err) *err = "line " + std::to_string(line_no) + ": bad value for '" + key + "'";
            return false;
        }
    }
    cfg = parsed;
    return true;
}

}  // namespace control
