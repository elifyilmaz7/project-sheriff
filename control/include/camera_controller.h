#pragma once

#include <algorithm>
#include <cmath>

#include "control_config.h"
#include "pid.h"

namespace control {

// Tracks horizontal target center (cx) by integrating PID turn rate (deg/s) into pan angle.
// Logical convention: +deg = right, -deg = left.
class CameraController {
public:
    explicit CameraController(const ControlConfig& cfg = {}) { configure(cfg); }

    void configure(const ControlConfig& cfg) {
        pid_.set_gains({cfg.cam_kp, cfg.cam_ki, cfg.cam_kd, cfg.cam_i_limit, cfg.cam_d_alpha});
        pan_limit_deg_ = std::clamp(cfg.pan_limit_deg, 1.0, 75.0);
        deadband_px_ = std::max(0.0, cfg.pan_deadband_px);
        max_rate_deg_s_ = std::max(0.0, cfg.pan_max_rate_deg_s);
        pan_sign_ = (cfg.pan_sign < 0) ? -1 : 1;
        pan_trim_deg_ = cfg.pan_trim_deg;
        pan_deg_ = std::clamp(pan_deg_, -pan_limit_deg_, pan_limit_deg_);
    }

    double step(bool has_target, double cx, double img_w, double dt) {
        if (!has_target) {
            pid_.reset();
            return pan_deg_;
        }

        double width = (img_w > 1.0) ? img_w : 640.0;
        double error_px = cx - width * 0.5;
        if (std::abs(error_px) <= deadband_px_) {
            error_px = 0.0;
        }

        double integral_before = pid_.integral();
        double rate = pid_.step(error_px, dt);
        double limited_rate = (max_rate_deg_s_ > 0.0)
                                  ? std::clamp(rate, -max_rate_deg_s_, max_rate_deg_s_)
                                  : rate;

        double wanted = pan_deg_ + limited_rate * dt;
        double clamped = std::clamp(wanted, -pan_limit_deg_, pan_limit_deg_);

        // Anti-windup: revert integral if position or rate saturated.
        if (clamped != wanted || limited_rate != rate) {
            pid_.set_integral(integral_before);
        }

        pan_deg_ = clamped;
        return pan_deg_;
    }

    // Converts logical pan (+ = right) into ESP32 pan command with sign & trim.
    double to_hw_pan(double logical_deg) const {
        double hw = static_cast<double>(pan_sign_) * logical_deg + pan_trim_deg_;
        return std::clamp(hw, -75.0, 75.0);
    }

    double pan() const { return pan_deg_; }
    void set_pan(double deg) { pan_deg_ = std::clamp(deg, -pan_limit_deg_, pan_limit_deg_); }
    void reset_pid() { pid_.reset(); }
    void reset() {
        pid_.reset();
        pan_deg_ = 0.0;
    }

private:
    PID pid_;
    double pan_limit_deg_ = 75.0;
    double deadband_px_ = 12.0;
    double max_rate_deg_s_ = 120.0;
    int pan_sign_ = 1;
    double pan_trim_deg_ = 0.0;
    double pan_deg_ = 0.0;
};

}  // namespace control
