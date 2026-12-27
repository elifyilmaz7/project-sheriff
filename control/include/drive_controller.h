#pragma once

#include <algorithm>
#include <cmath>
#include <optional>

#include "control_config.h"
#include "pid.h"

namespace control {

struct Wheels {
    double left = 0.0;   // -100..+100 %
    double right = 0.0;  // -100..+100 %
};

// Forward speed (%) from target bbox width + heading slowdown + front ToF safety.
class SpeedController {
public:
    explicit SpeedController(const ControlConfig& cfg = {}) { configure(cfg); }

    void configure(const ControlConfig& cfg) {
        pid_.set_gains({cfg.speed_kp, cfg.speed_ki, cfg.speed_kd, cfg.speed_i_limit, cfg.speed_d_alpha});
        w_ref_px_ = std::max(1.0, cfg.w_ref_px);
        max_wheel_pct_ = std::clamp(cfg.max_wheel_pct, 0.0, 100.0);
        turn_slow_deg_ = std::max(1.0, cfg.turn_slow_deg);
        turn_min_factor_ = std::clamp(cfg.turn_min_factor, 0.0, 1.0);
        tof_stop_mm_ = cfg.tof_stop_mm;
        tof_slow_mm_ = std::max(cfg.tof_slow_mm, cfg.tof_stop_mm + 1.0);
        capture_dist_mm_ = cfg.capture_dist_mm;
    }

    double compute(bool has_target, double box_w_px, double heading_deg,
                   std::optional<double> front_mm, bool front_is_target, double dt) {
        if (!has_target) {
            pid_.reset();
            return 0.0;
        }

        double error_px = w_ref_px_ - box_w_px;
        if (error_px <= 12.0) {
            pid_.reset();
            return 0.0;
        }
        double integral_before = pid_.integral();
        double raw = pid_.step(error_px, dt);
        double speed = std::clamp(raw, 0.0, max_wheel_pct_);
        if (speed != raw) {
            pid_.set_integral(integral_before);
        }

        double turn_factor = std::max(turn_min_factor_, 1.0 - std::abs(heading_deg) / turn_slow_deg_);
        speed *= turn_factor;

        if (front_mm.has_value()) {
            double d = *front_mm;
            if (front_is_target) {
                // Target is directly ahead: brake smoothly to stop at ~0.60 m.
                if (d <= capture_dist_mm_) {
                    speed = 0.0;
                } else if (d < capture_dist_mm_ + 400.0) {
                    speed *= (d - capture_dist_mm_) / 400.0;
                }
            } else {
                if (d <= tof_stop_mm_) {
                    speed = 0.0;
                } else if (d < tof_slow_mm_) {
                    speed *= (d - tof_stop_mm_) / (tof_slow_mm_ - tof_stop_mm_);
                }
            }
        }

        return std::clamp(speed, 0.0, max_wheel_pct_);
    }

    void reset() { pid_.reset(); }

private:
    PID pid_;
    double w_ref_px_ = 320.0;
    double max_wheel_pct_ = 45.0;
    double turn_slow_deg_ = 35.0;
    double turn_min_factor_ = 0.30;
    double tof_stop_mm_ = 300.0;
    double tof_slow_mm_ = 800.0;
    double capture_dist_mm_ = 650.0;
};

// Differential wheel steering (%) from heading error (+deg = turn right) + obstacle offset.
class HeadingController {
public:
    explicit HeadingController(const ControlConfig& cfg = {}) { configure(cfg); }

    void configure(const ControlConfig& cfg) {
        pid_.set_gains({cfg.heading_kp, cfg.heading_ki, cfg.heading_kd, cfg.heading_i_limit, cfg.heading_d_alpha});
        deadband_deg_ = std::max(0.0, cfg.heading_deadband_deg);
        max_wheel_pct_ = std::clamp(cfg.max_wheel_pct, 0.0, 100.0);
        slew_pct_s_ = std::max(0.0, cfg.wheel_slew_pct_s);
    }

    Wheels compute(double heading_err_deg, double base_pct, double avoid_pct, double dt) {
        double err = (std::abs(heading_err_deg) <= deadband_deg_) ? 0.0 : heading_err_deg;

        double integral_before = pid_.integral();
        double steer = pid_.step(err, dt);
        double total = steer + avoid_pct;

        double raw_l = base_pct + total * 0.5;
        double raw_r = base_pct - total * 0.5;
        double l = std::clamp(raw_l, -max_wheel_pct_, max_wheel_pct_);
        double r = std::clamp(raw_r, -max_wheel_pct_, max_wheel_pct_);

        if (l != raw_l || r != raw_r) {
            pid_.set_integral(integral_before);
        }

        return apply_slew({l, r}, dt);
    }

    // Smoothly ramps wheels toward target (e.g. 0, 0 on target lost).
    Wheels ramp_to(Wheels target, double dt) {
        target.left = std::clamp(target.left, -max_wheel_pct_, max_wheel_pct_);
        target.right = std::clamp(target.right, -max_wheel_pct_, max_wheel_pct_);
        return apply_slew(target, dt);
    }

    void reset_pid() { pid_.reset(); }

    void hard_stop() {
        pid_.reset();
        last_ = {0.0, 0.0};
    }

private:
    Wheels apply_slew(Wheels wanted, double dt) {
        if (slew_pct_s_ <= 0.0) {
            last_ = wanted;
            return last_;
        }
        double max_step = slew_pct_s_ * std::clamp(dt, 0.01, 0.15);
        last_.left += std::clamp(wanted.left - last_.left, -max_step, max_step);
        last_.right += std::clamp(wanted.right - last_.right, -max_step, max_step);
        return last_;
    }

    PID pid_;
    double deadband_deg_ = 2.0;
    double max_wheel_pct_ = 45.0;
    double slew_pct_s_ = 220.0;
    Wheels last_{0.0, 0.0};
};

}  // namespace control
