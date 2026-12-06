// PID controller shared by all controllers of the Control module.
#pragma once

#include <algorithm>
#include <optional>

namespace control {

class PID {
public:
    // integral_limit <= 0 means no limit
    PID(double kp = 0.0, double ki = 0.0, double kd = 0.0, double integral_limit = 0.0)
        : kp_(kp), ki_(ki), kd_(kd), integral_limit_(integral_limit) {}

    // One control step: new error in, controller output out
    double output(double error, double dt) {
        dt = std::max(dt, 0.01);  // protects the division; the loop must not run faster than 100 Hz

        integral_ += error * dt;
        if (integral_limit_ > 0.0) integral_ = std::clamp(integral_, -integral_limit_, integral_limit_);

        // no derivative on the first step, otherwise it would jump
        derivative_ = previous_error_ ? (error - *previous_error_) / dt : 0.0;
        previous_error_ = error;

        return kp_ * error + ki_ * integral_ + kd_ * derivative_;
    }

    void reset() {
        integral_ = 0.0;
        derivative_ = 0.0;
        previous_error_.reset();
    }

    void set_gains(double kp, double ki, double kd) {
        kp_ = kp;
        ki_ = ki;
        kd_ = kd;
    }

    double kp() const { return kp_; }
    double ki() const { return ki_; }
    double kd() const { return kd_; }
    double integral() const { return integral_; }

protected:
    void set_integral(double value) { integral_ = value; }  // used by the camera for anti-windup

private:
    double kp_, ki_, kd_;
    double integral_limit_;
    double integral_ = 0.0;
    double derivative_ = 0.0;
    std::optional<double> previous_error_;
};

}  // namespace control
