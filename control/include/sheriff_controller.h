#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <optional>

#include "camera_controller.h"
#include "control_config.h"
#include "drive_controller.h"
#include "obstacle_avoider.h"

namespace control {

enum class MissionState {
    IDLE,
    TRACK,
    AVOID,
    CAPTURE,
    LOST,
    SEARCH,
    FAULT
};

inline const char* state_name(MissionState s) {
    switch (s) {
        case MissionState::IDLE:    return "IDLE";
        case MissionState::TRACK:   return "TRACK";
        case MissionState::AVOID:   return "AVOID";
        case MissionState::CAPTURE: return "CAPTURE";
        case MissionState::LOST:    return "LOST";
        case MissionState::SEARCH:  return "SEARCH";
        case MissionState::FAULT:   return "FAULT";
    }
    return "UNKNOWN";
}

struct TargetObs {
    bool detected = false;
    bool is_kalman = false;
    double cx = 0.0;
    double cy = 0.0;
    double w = 0.0;
    double h = 0.0;
    double conf = 0.0;
    double img_w = 640.0;
    double img_h = 480.0;
};

struct HwTelemetry {
    std::optional<double> tof_left_mm;
    std::optional<double> tof_front_mm;
    std::optional<double> tof_right_mm;
    double battery_v = 12.0;
    bool watchdog_tripped = false;
    double pan_deg = 0.0;       // raw ESP32 hardware angle (hw_pan_deg; sign-inverted when pan_sign = -1)
    double wheel_l_pct = 0.0;
    double wheel_r_pct = 0.0;
    uint32_t timestamp_ms = 0;
    bool valid = false;
};

struct ControlOutput {
    double wheel_l_pct = 0.0;   // -100..+100 %
    double wheel_r_pct = 0.0;   // -100..+100 %
    double pan_deg = 0.0;       // logical pan -75..+75 (+ = right)
    double hw_pan_deg = 0.0;    // ESP32 pan after pan_sign & pan_trim_deg
    bool alert = false;         // ESP32 strobe LED + buzzer (al)
    bool estop = false;         // ESP32 emergency stop
    MissionState state = MissionState::IDLE;
    double heading_err_deg = 0.0;
};

class SheriffController {
public:
    explicit SheriffController(const ControlConfig& cfg = {}) { configure(cfg); }

    void configure(const ControlConfig& cfg) {
        cfg_ = cfg;
        cfg_.stage = std::clamp(cfg_.stage, 1, 5);
        camera_.configure(cfg_);
        speed_.configure(cfg_);
        heading_.configure(cfg_);
        obstacles_.configure(cfg_);
    }

    const ControlConfig& config() const { return cfg_; }
    void set_stage(int stage) { cfg_.stage = std::clamp(stage, 1, 5); }
    int stage() const { return cfg_.stage; }

    void reset() {
        camera_.reset();
        speed_.reset();
        heading_.hard_stop();
        lost_timer_ = 0.0;
        capture_timer_ = 0.0;
        search_dir_ = 1;
        last_target_dir_ = 1;
    }

    ControlOutput step(const TargetObs& obs, const HwTelemetry& hw, double raw_dt) {
        double dt = std::clamp(raw_dt, cfg_.min_dt_s, cfg_.max_dt_s);
        ControlOutput out;

        // Hardware safety lockout: low battery or tripped watchdog -> zero motors & clear integrators.
        if (hw.valid && (hw.battery_v < cfg_.low_battery_v || hw.watchdog_tripped)) {
            camera_.reset_pid();
            speed_.reset();
            heading_.hard_stop();
            capture_timer_ = 0.0;
            out.pan_deg = camera_.pan();
            out.hw_pan_deg = camera_.to_hw_pan(out.pan_deg);
            out.state = MissionState::FAULT;
            return out;
        }

        double img_w = (obs.img_w > 1.0) ? obs.img_w : 640.0;
        double err_x = obs.detected ? (obs.cx - img_w * 0.5) : 0.0;
        double pixel_err_deg = obs.detected ? ((err_x / img_w) * cfg_.camera_hfov_deg) : 0.0;

        if (obs.detected && std::abs(err_x) > cfg_.pan_deadband_px) {
            last_target_dir_ = (err_x >= 0.0) ? 1 : -1;
        }

        switch (cfg_.stage) {
            case 1:
                step_stage1_pan_only(obs, dt, out);
                break;
            case 2:
                step_stage2_heading_only(obs, hw, pixel_err_deg, dt, out);
                break;
            case 3:
                step_stage3_heading_avoid(obs, hw, pixel_err_deg, dt, out);
                break;
            case 4:
                step_stage4_pan_and_heading(obs, pixel_err_deg, dt, out);
                break;
            default:
                step_stage5_full(obs, hw, err_x, pixel_err_deg, dt, out);
                break;
        }

        out.wheel_l_pct = std::clamp(out.wheel_l_pct, -100.0, 100.0);
        out.wheel_r_pct = std::clamp(out.wheel_r_pct, -100.0, 100.0);
        out.pan_deg = std::clamp(out.pan_deg, -cfg_.pan_limit_deg, cfg_.pan_limit_deg);
        out.hw_pan_deg = camera_.to_hw_pan(out.pan_deg);
        return out;
    }

private:
    // Stage 1: Pan servo tracking only; wheels strictly 0.
    void step_stage1_pan_only(const TargetObs& obs, double dt, ControlOutput& out) {
        speed_.reset();
        heading_.hard_stop();
        out.pan_deg = camera_.step(obs.detected, obs.cx, obs.img_w, dt);
        out.wheel_l_pct = 0.0;
        out.wheel_r_pct = 0.0;
        out.state = obs.detected ? MissionState::TRACK : MissionState::IDLE;
    }

    // Stage 2: Pan locked at 0 deg; drive heading + speed directly from pixel error & bbox width.
    void step_stage2_heading_only(const TargetObs& obs, const HwTelemetry& hw,
                                  double pixel_err_deg, double dt, ControlOutput& out) {
        camera_.reset();
        out.pan_deg = 0.0;

        if (!obs.detected) {
            speed_.reset();
            heading_.reset_pid();
            Wheels w = heading_.ramp_to({0.0, 0.0}, dt);
            out.wheel_l_pct = w.left;
            out.wheel_r_pct = w.right;
            out.state = MissionState::LOST;
            return;
        }

        if (cfg_.stage2_emergency_tof_stop && obstacles_.front_blocked(hw.tof_front_mm)) {
            speed_.reset();
            heading_.hard_stop();
            out.state = MissionState::AVOID;
            return;
        }

        double base = speed_.compute(true, obs.w, pixel_err_deg, std::nullopt, false, dt);
        if (obs.is_kalman) base *= cfg_.kalman_speed_factor;

        Wheels w = heading_.compute(pixel_err_deg, base, 0.0, dt);
        out.wheel_l_pct = w.left;
        out.wheel_r_pct = w.right;
        out.heading_err_deg = pixel_err_deg;
        out.state = MissionState::TRACK;
    }

    // Stage 3: Pan locked at 0 deg; heading + speed + 3x ToF obstacle avoidance.
    void step_stage3_heading_avoid(const TargetObs& obs, const HwTelemetry& hw,
                                   double pixel_err_deg, double dt, ControlOutput& out) {
        camera_.reset();
        out.pan_deg = 0.0;

        if (obstacles_.all_blocked(hw.tof_left_mm, hw.tof_front_mm, hw.tof_right_mm)) {
            speed_.reset();
            heading_.hard_stop();
            out.state = MissionState::AVOID;
            return;
        }

        if (!obs.detected) {
            speed_.reset();
            heading_.reset_pid();
            Wheels w = heading_.ramp_to({0.0, 0.0}, dt);
            out.wheel_l_pct = w.left;
            out.wheel_r_pct = w.right;
            out.state = MissionState::LOST;
            return;
        }

        double base = speed_.compute(true, obs.w, pixel_err_deg, hw.tof_front_mm, false, dt);
        if (obs.is_kalman) base *= cfg_.kalman_speed_factor;

        double avoid = cfg_.obstacle_gain *
                       obstacles_.offset(hw.tof_left_mm, hw.tof_front_mm, hw.tof_right_mm, false);
        Wheels w = heading_.compute(pixel_err_deg, base, avoid, dt);

        out.wheel_l_pct = w.left;
        out.wheel_r_pct = w.right;
        out.heading_err_deg = pixel_err_deg;
        out.state = (std::abs(avoid) > 5.0 || obstacles_.front_blocked(hw.tof_front_mm))
                        ? MissionState::AVOID
                        : MissionState::TRACK;
    }

    // Stage 4: Pan servo + vehicle heading/speed together (no obstacle avoidance, no search/alert).
    void step_stage4_pan_and_heading(const TargetObs& obs, double pixel_err_deg,
                                     double dt, ControlOutput& out) {
        out.pan_deg = camera_.step(obs.detected, obs.cx, obs.img_w, dt);

        if (!obs.detected) {
            speed_.reset();
            heading_.reset_pid();
            Wheels w = heading_.ramp_to({0.0, 0.0}, dt);
            out.wheel_l_pct = w.left;
            out.wheel_r_pct = w.right;
            out.state = MissionState::LOST;
            return;
        }

        // Combined angle reduces lag/oscillation before the pan servo finishes centering.
        double heading_err = std::clamp(out.pan_deg + pixel_err_deg, -90.0, 90.0);
        double base = speed_.compute(true, obs.w, heading_err, std::nullopt, false, dt);
        if (obs.is_kalman) base *= cfg_.kalman_speed_factor;

        Wheels w = heading_.compute(heading_err, base, 0.0, dt);
        out.wheel_l_pct = w.left;
        out.wheel_r_pct = w.right;
        out.heading_err_deg = heading_err;
        out.state = MissionState::TRACK;
    }

    // Stage 5: Full autonomous mission (SEARCH + TRACK + AVOID + 0.60 m CAPTURE/ALERT + LOST).
    void step_stage5_full(const TargetObs& obs, const HwTelemetry& hw,
                          double err_x, double pixel_err_deg, double dt, ControlOutput& out) {
        if (!obs.detected) {
            capture_timer_ = 0.0;
            speed_.reset();
            heading_.reset_pid();
            camera_.reset_pid();
            lost_timer_ += dt;

            if (lost_timer_ < cfg_.lost_coast_s) {
                Wheels w = heading_.ramp_to({0.0, 0.0}, dt);
                out.pan_deg = camera_.pan();
                out.wheel_l_pct = w.left;
                out.wheel_r_pct = w.right;
                out.state = MissionState::LOST;
                search_dir_ = last_target_dir_;
                return;
            }

            // SEARCH: smoothly sweep pan servo; optional slow body rotation only if path is clear.
            double limit = std::min(cfg_.search_pan_limit_deg, cfg_.pan_limit_deg);
            double next_pan = camera_.pan() + static_cast<double>(search_dir_) * cfg_.search_pan_rate_deg_s * dt;
            if (next_pan >= limit) {
                next_pan = limit;
                search_dir_ = -1;
            } else if (next_pan <= -limit) {
                next_pan = -limit;
                search_dir_ = 1;
            }
            camera_.set_pan(next_pan);
            out.pan_deg = camera_.pan();

            bool safe_to_spin = !obstacles_.front_blocked(hw.tof_front_mm) &&
                                !obstacles_.front_blocked(hw.tof_left_mm) &&
                                !obstacles_.front_blocked(hw.tof_right_mm);
            Wheels target_w{0.0, 0.0};
            if (cfg_.search_turn_pct > 0.0 && safe_to_spin) {
                double turn = static_cast<double>(last_target_dir_) * cfg_.search_turn_pct;
                target_w = {turn, -turn};
            }
            Wheels w = heading_.ramp_to(target_w, dt);
            out.wheel_l_pct = w.left;
            out.wheel_r_pct = w.right;
            out.state = MissionState::SEARCH;
            return;
        }

        // Target is visible (YOLO or short Kalman coast).
        lost_timer_ = 0.0;
        out.pan_deg = camera_.step(true, obs.cx, obs.img_w, dt);
        double heading_err = std::clamp(out.pan_deg + pixel_err_deg, -90.0, 90.0);
        out.heading_err_deg = heading_err;

        // Distinguish centered OUTLAW from a real obstacle on the front ToF sensor.
        bool centered = (std::abs(out.pan_deg) <= cfg_.capture_max_pan_deg) &&
                        (std::abs(err_x) <= cfg_.capture_max_err_px);
        bool close_visual = (obs.w >= cfg_.w_ref_px * cfg_.capture_target_w_ratio);
        bool front_is_target = centered && close_visual;

        bool tof_at_capture = hw.tof_front_mm.has_value() && (*hw.tof_front_mm <= cfg_.capture_dist_mm);
        bool visual_at_capture = (obs.w >= cfg_.w_ref_px * 0.90);
        bool in_capture_zone = centered && ((front_is_target && tof_at_capture) || visual_at_capture);

        if (in_capture_zone) {
            if (!obs.is_kalman) {
                capture_timer_ += dt;
            }
            speed_.reset();
            heading_.hard_stop();
            out.wheel_l_pct = 0.0;
            out.wheel_r_pct = 0.0;
            out.alert = (!obs.is_kalman) && (capture_timer_ >= cfg_.capture_hold_s);
            out.state = out.alert ? MissionState::CAPTURE : MissionState::TRACK;
            return;
        }
        capture_timer_ = 0.0;

        if (!front_is_target && obstacles_.all_blocked(hw.tof_left_mm, hw.tof_front_mm, hw.tof_right_mm)) {
            speed_.reset();
            heading_.hard_stop();
            out.state = MissionState::AVOID;
            return;
        }

        double base = speed_.compute(true, obs.w, heading_err, hw.tof_front_mm, front_is_target, dt);
        if (obs.is_kalman) base *= cfg_.kalman_speed_factor;

        double avoid = cfg_.obstacle_gain *
                       obstacles_.offset(hw.tof_left_mm, hw.tof_front_mm, hw.tof_right_mm, front_is_target);
        Wheels w = heading_.compute(heading_err, base, avoid, dt);

        out.wheel_l_pct = w.left;
        out.wheel_r_pct = w.right;
        bool dodging = (std::abs(avoid) > 5.0) || (!front_is_target && obstacles_.front_blocked(hw.tof_front_mm));
        out.state = dodging ? MissionState::AVOID : MissionState::TRACK;
    }

    ControlConfig cfg_;
    CameraController camera_;
    SpeedController speed_;
    HeadingController heading_;
    ObstacleAvoider obstacles_;

    double lost_timer_ = 0.0;
    double capture_timer_ = 0.0;
    int search_dir_ = 1;
    int last_target_dir_ = 1;
};

}  // namespace control
