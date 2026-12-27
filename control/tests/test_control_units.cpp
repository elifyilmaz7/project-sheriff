#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>

#include "camera_controller.h"
#include "control_config.h"
#include "drive_controller.h"
#include "esp32_serial.h"
#include "obstacle_avoider.h"
#include "pid.h"
#include "sheriff_controller.h"

namespace {

int g_failed = 0;
int g_passed = 0;

void check(bool cond, const char* expr, const char* test_name, int line) {
    if (cond) {
        ++g_passed;
    } else {
        ++g_failed;
        std::cerr << "[FAIL] " << test_name << " (line " << line << "): " << expr << "\n";
    }
}

bool near(double a, double b, double tol) {
    return std::abs(a - b) <= tol;
}

#define EXPECT(cond) check((cond), #cond, __func__, __LINE__)

// Simple synthetic camera projection (640x480, 62 deg HFOV, w = 192 / dist_m -> 320 px at 0.60 m).
control::TargetObs make_obs(double target_deg, double pan_deg, double dist_m, bool is_kalman = false) {
    constexpr double kWidth = 640.0;
    constexpr double kHfov = 62.0;
    constexpr double kWAt1m = 192.0;  // 192 / 0.60 = 320 px

    control::TargetObs obs;
    obs.img_w = kWidth;
    obs.img_h = 480.0;
    obs.is_kalman = is_kalman;
    double cx = kWidth * 0.5 + (target_deg - pan_deg) * (kWidth / kHfov);
    if (cx < 0.0 || cx > kWidth) {
        obs.detected = false;
        return obs;
    }
    obs.detected = true;
    obs.cx = cx;
    obs.cy = 240.0;
    obs.w = std::min(kWidth, kWAt1m / std::max(0.2, dist_m));
    obs.h = obs.w * 0.7;
    obs.conf = 0.90;
    return obs;
}

control::HwTelemetry healthy_hw(std::optional<double> l = std::nullopt,
                                std::optional<double> f = std::nullopt,
                                std::optional<double> r = std::nullopt) {
    control::HwTelemetry hw;
    hw.valid = true;
    hw.battery_v = 11.8;
    hw.watchdog_tripped = false;
    hw.tof_left_mm = l;
    hw.tof_front_mm = f;
    hw.tof_right_mm = r;
    return hw;
}

void test_pid_basics_and_safety() {
    control::PID p_only(2.0, 0.0, 0.0);
    EXPECT(near(p_only.step(3.0, 0.05), 6.0, 1e-9));

    // dt upper clamp: raw dt = 5.0 s must clamp to 0.15 s so integral never jumps.
    control::PID i_only(0.0, 1.0, 0.0, 10.0);
    EXPECT(near(i_only.step(2.0, 5.0), 2.0 * 0.15, 1e-9));

    // dt lower clamp: raw dt = 0.0001 s clamps to 0.01 s.
    control::PID i_small(0.0, 1.0, 0.0, 10.0);
    EXPECT(near(i_small.step(1.0, 0.0001), 0.01, 1e-9));

    // First step has zero derivative; second step uses low-pass filtered derivative.
    control::PID d_only(0.0, 0.0, 1.0, 0.0, 0.5);
    EXPECT(near(d_only.step(2.0, 0.1), 0.0, 1e-9));
    // raw d = (4 - 2) / 0.1 = 20, filtered = 0.5 * 20 + 0.5 * 0 = 10
    EXPECT(near(d_only.step(4.0, 0.1), 10.0, 1e-9));

    // Anti-windup integral clamp.
    control::PID windup(0.0, 1.0, 0.0, 0.5);
    for (int k = 0; k < 50; ++k) windup.step(10.0, 0.1);
    EXPECT(near(windup.integral(), 0.5, 1e-9));
}

void test_config_safe_defaults() {
    control::ControlConfig cfg;
    EXPECT(cfg.stage == 1);
    EXPECT(cfg.pan_sign == -1);
    EXPECT(near(cfg.cam_kp, 0.28, 1e-9));
    EXPECT(near(cfg.cam_ki, 0.0, 1e-9));
    EXPECT(near(cfg.cam_kd, 0.0, 1e-9));
    EXPECT(near(cfg.pan_deadband_px, 18.0, 1e-9));
    EXPECT(near(cfg.pan_max_rate_deg_s, 110.0, 1e-9));
    EXPECT(near(cfg.w_ref_px, 190.0, 1e-9));
    EXPECT(near(cfg.max_wheel_pct, 48.0, 1e-9));
    EXPECT(near(cfg.hw_max_wheel_cmd, 100.0, 1e-9));
    EXPECT(near(cfg.low_battery_v, 10.2, 1e-9));
    EXPECT(cfg.camera_rotate_180);
    EXPECT(!cfg.swap_wheels);
}

void test_config_loader() {
    control::ControlConfig cfg;
    cfg.camera_rotate_180 = false;  // verify file explicitly sets camera_rotate_180 = true
    cfg.swap_wheels = true;         // verify file explicitly sets swap_wheels = false
    std::string err;
    const char* candidates[] = {
        "control/config/control_tuning.cfg",
        "config/control_tuning.cfg",
        "../config/control_tuning.cfg",
    };
    bool ok = false;
    for (const char* path : candidates) {
        if (control::load_control_config(path, cfg, &err)) {
            ok = true;
            break;
        }
    }
    EXPECT(ok);
    EXPECT(cfg.stage == 1);
    EXPECT(cfg.pan_sign == -1);
    EXPECT(near(cfg.cam_kp, 0.28, 1e-9));
    EXPECT(near(cfg.cam_ki, 0.0, 1e-9));
    EXPECT(near(cfg.cam_kd, 0.0, 1e-9));
    EXPECT(near(cfg.pan_deadband_px, 18.0, 1e-9));
    EXPECT(near(cfg.pan_max_rate_deg_s, 110.0, 1e-9));
    EXPECT(near(cfg.w_ref_px, 190.0, 1e-9));
    EXPECT(near(cfg.max_wheel_pct, 48.0, 1e-9));
    EXPECT(near(cfg.hw_max_wheel_cmd, 100.0, 1e-9));
    EXPECT(near(cfg.low_battery_v, 10.2, 1e-9));
    EXPECT(cfg.camera_rotate_180);
    EXPECT(!cfg.swap_wheels);

    // Atomic config loading: a syntax error mid-file must leave cfg unmodified.
    control::ControlConfig before;
    before.stage = 3;
    before.cam_kp = 0.25;
    before.pan_sign = -1;
    control::ControlConfig untouched = before;
    auto tmp_path = std::filesystem::temp_directory_path() / "sheriff_test_bad_control_tuning.cfg";
    {
        std::ofstream out(tmp_path);
        out << "stage = 5\n"
            << "cam_kp = 0.99\n"
            << "pan_sign = 1\n"
            << "broken_line_without_equals\n";
    }
    std::string bad_err;
    EXPECT(!control::load_control_config(tmp_path.string(), untouched, &bad_err));
    std::error_code ec;
    std::filesystem::remove(tmp_path, ec);
    EXPECT(untouched.stage == before.stage);
    EXPECT(near(untouched.cam_kp, before.cam_kp, 1e-9));
    EXPECT(untouched.pan_sign == before.pan_sign);
}

void test_stage1_pan_only() {
    control::ControlConfig cfg;
    cfg.stage = 1;
    cfg.pan_deadband_px = 0.0;
    cfg.pan_sign = -1;
    cfg.pan_trim_deg = 2.0;
    control::SheriffController ctl(cfg);

    double pan = 0.0;
    control::ControlOutput out;
    for (int i = 0; i < 120; ++i) {
        auto obs = make_obs(20.0, pan, 2.5);
        out = ctl.step(obs, healthy_hw(), 1.0 / 30.0);
        pan = out.pan_deg;
        EXPECT(out.wheel_l_pct == 0.0);
        EXPECT(out.wheel_r_pct == 0.0);
        EXPECT(!out.alert);
    }
    EXPECT(near(pan, 20.0, 1.5));
    // hw_pan_deg applies pan_sign (-1) + trim (+2) -> approx -18 deg.
    EXPECT(near(out.hw_pan_deg, -pan + 2.0, 1e-6));

    // Target lost -> holds pan angle and keeps wheels 0.
    control::TargetObs lost;
    auto out_lost = ctl.step(lost, healthy_hw(), 1.0 / 30.0);
    EXPECT(near(out_lost.pan_deg, pan, 1e-9));
    EXPECT(out_lost.wheel_l_pct == 0.0 && out_lost.wheel_r_pct == 0.0);

    // Hard saturation limit +-75 deg.
    control::TargetObs far_right;
    far_right.detected = true;
    far_right.cx = 640.0;
    far_right.w = 100.0;
    for (int i = 0; i < 300; ++i) out = ctl.step(far_right, healthy_hw(), 1.0 / 30.0);
    EXPECT(out.pan_deg <= 75.0 && out.pan_deg >= 74.9);
}

void test_stage2_heading_only_fixed_pan() {
    control::ControlConfig cfg;
    cfg.stage = 2;
    cfg.w_ref_px = 320.0;  // matches synthetic make_obs projection (192 / 0.60 = 320 px)
    cfg.max_wheel_pct = 50.0;
    cfg.wheel_slew_pct_s = 0.0;
    control::SheriffController ctl(cfg);

    // Target 15 deg to the right: pan must stay 0, left wheel > right wheel!
    auto obs = make_obs(15.0, 0.0, 2.5);
    auto out = ctl.step(obs, healthy_hw(), 1.0 / 30.0);
    EXPECT(out.pan_deg == 0.0);
    EXPECT(out.wheel_l_pct > out.wheel_r_pct);
    EXPECT(out.wheel_l_pct <= 50.0 && out.wheel_r_pct >= -50.0);

    // Closed-loop approach from 4.0 m straight ahead -> stops around 0.60 m without ramming.
    ctl.reset();
    double dist = 4.0;
    constexpr double dt = 1.0 / 30.0;
    for (int i = 0; i < 900; ++i) {
        auto o = make_obs(0.0, 0.0, dist);
        auto cmd = ctl.step(o, healthy_hw(), dt);
        EXPECT(cmd.pan_deg == 0.0);
        double avg_pct = (cmd.wheel_l_pct + cmd.wheel_r_pct) * 0.5;
        dist -= (avg_pct / 100.0) * 1.5 * dt;
    }
    EXPECT(near(dist, 0.60, 0.06));
    EXPECT(dist >= 0.58);

    // Emergency front ToF stop even in Stage 2.
    auto stopped = ctl.step(make_obs(0.0, 0.0, 2.0), healthy_hw(std::nullopt, 250.0, std::nullopt), dt);
    EXPECT(stopped.wheel_l_pct == 0.0 && stopped.wheel_r_pct == 0.0);
    EXPECT(stopped.state == control::MissionState::AVOID);
}

void test_stage3_obstacle_avoidance() {
    control::ControlConfig cfg;
    cfg.stage = 3;
    cfg.max_wheel_pct = 80.0;
    cfg.wheel_slew_pct_s = 0.0;
    control::SheriffController ctl(cfg);

    // Wall on left (350 mm), target straight ahead -> steer right (left > right), pan stays 0.
    auto out_left = ctl.step(make_obs(0.0, 0.0, 2.5), healthy_hw(350.0, 2000.0, 2000.0), 1.0 / 30.0);
    EXPECT(out_left.pan_deg == 0.0);
    EXPECT(out_left.wheel_l_pct > out_left.wheel_r_pct);

    // Front wall at 200 mm, left 300 mm, right open (nullopt) -> zero forward motion, turn right in place.
    ctl.reset();
    auto out_front = ctl.step(make_obs(0.0, 0.0, 2.5), healthy_hw(300.0, 200.0, std::nullopt), 1.0 / 30.0);
    EXPECT(near(out_front.wheel_l_pct + out_front.wheel_r_pct, 0.0, 1e-6));
    EXPECT(out_front.wheel_l_pct > 0.0 && out_front.wheel_r_pct < 0.0);
    EXPECT(out_front.state == control::MissionState::AVOID);

    // All three sensors blocked -> full stop.
    auto out_box = ctl.step(make_obs(0.0, 0.0, 2.5), healthy_hw(200.0, 200.0, 200.0), 1.0 / 30.0);
    EXPECT(out_box.wheel_l_pct == 0.0 && out_box.wheel_r_pct == 0.0);
}

void test_stage4_pan_and_heading_together() {
    control::ControlConfig cfg;
    cfg.stage = 4;
    cfg.max_wheel_pct = 60.0;
    cfg.wheel_slew_pct_s = 0.0;
    control::SheriffController ctl(cfg);

    // Target 25 deg right: both pan and vehicle turn right immediately (combined angle).
    auto out = ctl.step(make_obs(25.0, 0.0, 2.5), healthy_hw(250.0, 200.0, 2000.0), 1.0 / 30.0);
    EXPECT(out.pan_deg > 0.0);
    EXPECT(out.wheel_l_pct > out.wheel_r_pct);
    EXPECT(out.heading_err_deg > 20.0);
    EXPECT(!out.alert);
}

void test_stage5_capture_search_and_faults() {
    control::ControlConfig cfg;
    cfg.stage = 5;
    cfg.w_ref_px = 320.0;  // matches synthetic make_obs projection (192 / 0.60 = 320 px)
    cfg.max_wheel_pct = 60.0;
    cfg.wheel_slew_pct_s = 0.0;
    cfg.capture_hold_s = 0.30;
    cfg.lost_coast_s = 0.20;
    cfg.search_pan_limit_deg = 50.0;
    cfg.search_pan_rate_deg_s = 40.0;
    control::SheriffController ctl(cfg);

    constexpr double dt = 1.0 / 30.0;

    // 1. Target-vs-obstacle separation: centered OUTLAW at 0.80 m (w = 240 >= 0.70 * 320).
    //    Front ToF reads 800 mm, must NOT swerve away (left ~= right, positive forward speed).
    auto approach = ctl.step(make_obs(0.0, 0.0, 0.80), healthy_hw(std::nullopt, 800.0, std::nullopt), dt);
    EXPECT(near(approach.wheel_l_pct, approach.wheel_r_pct, 1e-3));
    EXPECT(approach.wheel_l_pct > 0.0);
    EXPECT(!approach.alert);

    // 2. Kalman prediction halves forward speed vs YOLO.
    ctl.reset();
    auto yolo_out = ctl.step(make_obs(0.0, 0.0, 2.0, false), healthy_hw(), dt);
    ctl.reset();
    auto kalman_out = ctl.step(make_obs(0.0, 0.0, 2.0, true), healthy_hw(), dt);
    EXPECT(near(kalman_out.wheel_l_pct, yolo_out.wheel_l_pct * cfg.kalman_speed_factor, 1e-6));

    // Kalman coast at 0.60 m stops wheels safely without falsely firing alert.
    ctl.reset();
    control::ControlOutput kalman_cap;
    for (int i = 0; i < 15; ++i) {
        kalman_cap = ctl.step(make_obs(0.0, 0.0, 0.60, true), healthy_hw(std::nullopt, 600.0, std::nullopt), dt);
        EXPECT(kalman_cap.wheel_l_pct == 0.0 && kalman_cap.wheel_r_pct == 0.0);
    }
    EXPECT(!kalman_cap.alert);

    // 3. 0.60 m capture: centered OUTLAW (YOLO) with front ToF 600 mm -> immediate stop, alert after capture_hold_s.
    ctl.reset();
    control::ControlOutput cap;
    for (int i = 0; i < 15; ++i) {  // 0.5 s > 0.30 s hold
        cap = ctl.step(make_obs(0.0, 0.0, 0.60), healthy_hw(std::nullopt, 600.0, std::nullopt), dt);
        EXPECT(cap.wheel_l_pct == 0.0 && cap.wheel_r_pct == 0.0);
    }
    EXPECT(cap.alert);
    EXPECT(cap.state == control::MissionState::CAPTURE);

    // 3b. Visual-only capture without front ToF (within 90% of w_ref_px) stops cleanly & fires alert.
    ctl.reset();
    control::ControlOutput vis_cap;
    auto near_target = make_obs(0.0, 0.0, 0.63);  // w ~= 305 >= 0.90 * 320 = 288
    for (int i = 0; i < 15; ++i) {
        vis_cap = ctl.step(near_target, healthy_hw(std::nullopt, std::nullopt, std::nullopt), dt);
        EXPECT(vis_cap.wheel_l_pct == 0.0 && vis_cap.wheel_r_pct == 0.0);
    }
    EXPECT(vis_cap.alert);
    EXPECT(vis_cap.state == control::MissionState::CAPTURE);

    // 4. Target lost -> LOST coast -> SEARCH pan sweep -> re-acquisition returns to TRACK.
    control::TargetObs none;
    auto lost1 = ctl.step(none, healthy_hw(), dt);
    EXPECT(lost1.state == control::MissionState::LOST);
    EXPECT(!lost1.alert);

    double min_pan = 0.0, max_pan = 0.0;
    control::ControlOutput srch;
    for (int i = 0; i < 120; ++i) {
        srch = ctl.step(none, healthy_hw(), dt);
        min_pan = std::min(min_pan, srch.pan_deg);
        max_pan = std::max(max_pan, srch.pan_deg);
    }
    EXPECT(srch.state == control::MissionState::SEARCH);
    EXPECT(max_pan >= 49.0);
    EXPECT(min_pan <= -10.0);

    auto reacquired = ctl.step(make_obs(srch.pan_deg, srch.pan_deg, 2.0), healthy_hw(), dt);
    EXPECT(reacquired.state == control::MissionState::TRACK);

    // 5. Low battery (< 10.2 V) & watchdog trip -> immediate FAULT and zero wheels.
    auto low_bat_hw = healthy_hw();
    low_bat_hw.battery_v = 9.9;
    auto fault_bat = ctl.step(make_obs(0.0, 0.0, 2.0), low_bat_hw, dt);
    EXPECT(fault_bat.state == control::MissionState::FAULT);
    EXPECT(fault_bat.wheel_l_pct == 0.0 && fault_bat.wheel_r_pct == 0.0);
    EXPECT(!fault_bat.alert);

    auto wd_hw = healthy_hw();
    wd_hw.watchdog_tripped = true;
    auto fault_wd = ctl.step(make_obs(0.0, 0.0, 2.0), wd_hw, dt);
    EXPECT(fault_wd.state == control::MissionState::FAULT);
    EXPECT(fault_wd.wheel_l_pct == 0.0 && fault_wd.wheel_r_pct == 0.0);
}

void test_esp32_serial_protocol_bridge() {
    // Unit conversion % <-> [-100, +100] % (default max_hw = 100.0)
    EXPECT(near(control::pct_to_hw_wheel(100.0), 100.0, 1e-9));
    EXPECT(near(control::pct_to_hw_wheel(-50.0), -50.0, 1e-9));
    EXPECT(near(control::pct_to_hw_wheel(200.0), 100.0, 1e-9));
    EXPECT(near(control::hw_wheel_to_pct(35.0), 35.0, 1e-9));
    EXPECT(near(control::hw_wheel_to_pct(-150.0), -100.0, 1e-9));

    // Command JSON formatting includes all 5 fields, defaults to max_hw=100.0, and uses hw_pan_deg.
    control::ControlOutput cmd;
    cmd.wheel_l_pct = 50.0;
    cmd.wheel_r_pct = -20.0;
    cmd.pan_deg = 15.0;
    cmd.hw_pan_deg = -15.0;
    cmd.alert = true;
    cmd.estop = false;
    std::string json = control::format_esp32_command(cmd);
    EXPECT(json.find("\"vl\":50.000") != std::string::npos);
    EXPECT(json.find("\"vr\":-20.000") != std::string::npos);
    EXPECT(json.find("\"pan\":-15.0") != std::string::npos);
    EXPECT(json.find("\"al\":1") != std::string::npos);
    EXPECT(json.find("\"estop\":0") != std::string::npos);

    // Telemetry JSON parsing from sheriff_son.ino (percent-native default max_hw = 100.0)
    control::HwTelemetry hw;
    std::string line =
        "{\"vl\":50.0,\"vr\":-20.0,\"m4\":[50.0,50.0,-20.0,-20.0],"
        "\"pan\":-12.5,\"tof\":[null,620,1400],\"vbat\":11.85,\"wd\":0,\"ts\":4200}";
    EXPECT(control::parse_esp32_telemetry(line, hw));
    EXPECT(hw.valid);
    EXPECT(near(hw.wheel_l_pct, 50.0, 0.1));
    EXPECT(near(hw.wheel_r_pct, -20.0, 0.1));
    EXPECT(near(hw.pan_deg, -12.5, 1e-6));
    EXPECT(!hw.tof_left_mm.has_value());
    EXPECT(hw.tof_front_mm.has_value() && near(*hw.tof_front_mm, 620.0, 1e-6));
    EXPECT(hw.tof_right_mm.has_value() && near(*hw.tof_right_mm, 1400.0, 1e-6));
    EXPECT(near(hw.battery_v, 11.85, 1e-6));
    EXPECT(!hw.watchdog_tripped);
    EXPECT(hw.timestamp_ms == 4200);

    // SELF_CHECK lines are ignored without clobbering telemetry.
    EXPECT(!control::parse_esp32_telemetry("{\"self_check\":\"PASS\",\"tof_ok\":[1,1,1]}", hw));

    // Truncated JSON fragments and missing mandatory fields are rejected without wiping hw.
    EXPECT(!control::parse_esp32_telemetry("],\"vbat\":11.8,\"wd\":0,\"ts\":12345}", hw));
    EXPECT(!control::parse_esp32_telemetry("{\"vl\":10.0,\"vr\":10.0,\"vbat\":11.8,\"wd\":0,\"ts\":5000}", hw));
    EXPECT(!control::parse_esp32_telemetry("{\"vl\":10.0,\"vr\":10.0,\"tof\":[null,500,null],\"vbat\":11.8", hw));
    EXPECT(hw.valid);
    EXPECT(hw.tof_front_mm.has_value() && near(*hw.tof_front_mm, 620.0, 1e-6));
    EXPECT(near(hw.wheel_l_pct, 50.0, 0.1));

    // Non-finite values (NaN / Inf) are rejected without clobbering hw.
    EXPECT(!control::parse_esp32_telemetry(
        "{\"vl\":10.0,\"vr\":10.0,\"tof\":[null,500,null],\"vbat\":nan,\"wd\":0,\"ts\":5000}", hw));
    EXPECT(!control::parse_esp32_telemetry(
        "{\"vl\":inf,\"vr\":10.0,\"tof\":[null,500,null],\"vbat\":11.8,\"wd\":0,\"ts\":5000}", hw));
    EXPECT(hw.valid && near(hw.battery_v, 11.85, 1e-6));

    // Stale telemetry timeout protection clears frozen ToF/wheel/watchdog fields.
    control::Esp32Serial serial;
    control::HwTelemetry live_hw;
    const auto t0 = control::Esp32Serial::Clock::now();
    EXPECT(serial.telemetry_stale(1.0, t0));
    EXPECT(serial.ingest_telemetry_line(line, live_hw, t0));
    EXPECT(live_hw.valid);
    EXPECT(!serial.telemetry_stale(1.0, t0 + std::chrono::milliseconds(500)));
    EXPECT(!serial.expire_if_stale(live_hw, 1.0, t0 + std::chrono::milliseconds(500)));
    EXPECT(live_hw.valid && live_hw.tof_front_mm.has_value());

    EXPECT(serial.telemetry_stale(1.0, t0 + std::chrono::milliseconds(1100)));
    EXPECT(serial.expire_if_stale(live_hw, 1.0, t0 + std::chrono::milliseconds(1100)));
    EXPECT(!live_hw.valid);
    EXPECT(!live_hw.tof_left_mm.has_value());
    EXPECT(!live_hw.tof_front_mm.has_value());
    EXPECT(!live_hw.tof_right_mm.has_value());
    EXPECT(live_hw.wheel_l_pct == 0.0 && live_hw.wheel_r_pct == 0.0);
    EXPECT(!live_hw.watchdog_tripped);

    // swap_wheels = true swaps logical L/R into ESP32 vl/vr and maps telemetry back to logical sides.
    std::string swapped_json = control::format_esp32_command(cmd, 100.0, true);
    EXPECT(swapped_json.find("\"vl\":-20.000") != std::string::npos);
    EXPECT(swapped_json.find("\"vr\":50.000") != std::string::npos);
    EXPECT(swapped_json.find("\"pan\":-15.0") != std::string::npos);

    control::HwTelemetry hw_swapped;
    EXPECT(control::parse_esp32_telemetry(line, hw_swapped, 100.0, true));
    EXPECT(hw_swapped.valid);
    EXPECT(near(hw_swapped.wheel_l_pct, -20.0, 0.1));
    EXPECT(near(hw_swapped.wheel_r_pct, 50.0, 0.1));

    control::Esp32Serial swapped_serial(100.0, true);
    control::HwTelemetry roundtrip_hw;
    std::string esp_echo =
        "{\"vl\":-20.0,\"vr\":50.0,\"m4\":[-20.0,-20.0,50.0,50.0],"
        "\"pan\":-15.0,\"tof\":[null,620,1400],\"vbat\":11.85,\"wd\":0,\"ts\":4201}";
    EXPECT(swapped_serial.ingest_telemetry_line(esp_echo, roundtrip_hw, t0));
    EXPECT(roundtrip_hw.valid);
    EXPECT(near(roundtrip_hw.wheel_l_pct, 50.0, 0.1));
    EXPECT(near(roundtrip_hw.wheel_r_pct, -20.0, 0.1));
}

}  // namespace

int main() {
    test_pid_basics_and_safety();
    test_config_safe_defaults();
    test_config_loader();
    test_stage1_pan_only();
    test_stage2_heading_only_fixed_pan();
    test_stage3_obstacle_avoidance();
    test_stage4_pan_and_heading_together();
    test_stage5_capture_search_and_faults();
    test_esp32_serial_protocol_bridge();

    std::cout << "control_unit_tests: " << g_passed << " passed, " << g_failed << " failed\n";
    return (g_failed == 0) ? 0 : 1;
}
