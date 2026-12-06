// Turns the target position in the image (cx) into a camera pan angle.
// + is right, - is left.
#pragma once

#include <algorithm>
#include <cmath>
#include <optional>

#include "pid.h"

namespace control {

class CameraAngleController : public PID {
public:
    CameraAngleController(double kp = 0.5, double ki = 0.2, double kd = 0.0, double integral_limit = 500.0,
                          double image_width = 640.0, double pan_limit_deg = 75.0, double deadband_px = 0.0,
                          double max_rate_deg_s = 0.0)  // max_rate <= 0: no rate limit
        : PID(kp, ki, kd, integral_limit),
          image_width_(image_width),
          pan_limit_(pan_limit_deg),
          deadband_px_(deadband_px),
          max_rate_(max_rate_deg_s) {}

    // cx: target centre in pixels, empty if no target. Returns the new pan angle in degrees.
    double step(std::optional<double> cx, double dt) {
        dt = std::max(dt, 0.01);
        if (!cx) {  // no target: keep the camera where it is
            reset();
            return pan_;
        }

        // error = how far the target is from the image centre
        double error = *cx - image_width_ / 2.0;
        if (std::abs(error) <= deadband_px_) error = 0.0;

        // the PID gives a turn rate (deg/s); the angle is the sum of the steps
        double integral_before = integral();
        double rate = output(error, dt);
        double limited_rate = max_rate_ > 0.0 ? std::clamp(rate, -max_rate_, max_rate_) : rate;
        double wanted = pan_ + limited_rate * dt;
        double new_pan = std::clamp(wanted, -pan_limit_, pan_limit_);

        // anti-windup: at a limit, do not keep adding to the integral
        bool at_limit = wanted != new_pan;
        bool rate_limited = limited_rate != rate;
        if (at_limit || rate_limited) set_integral(integral_before);

        pan_ = new_pan;
        return pan_;
    }

    double pan() const { return pan_; }
    void set_pan(double pan_deg) { pan_ = std::clamp(pan_deg, -pan_limit_, pan_limit_); }

private:
    double image_width_, pan_limit_, deadband_px_, max_rate_;
    double pan_ = 0.0;
};

}  // namespace control
