#pragma once

#include <algorithm>
#include <optional>

namespace control {

struct PidGains {
    double kp = 0.0;
    double ki = 0.0;
    double kd = 0.0;
    double integral_limit = 0.0;  // <= 0 disables clamp
    double d_alpha = 0.3;         // derivative low-pass (0 < alpha <= 1, 1 = unfiltered)
};

class PID {
public:
    explicit PID(const PidGains& gains = {}) : gains_(gains) {}

    PID(double kp, double ki, double kd, double integral_limit = 0.0, double d_alpha = 0.3)
        : gains_{kp, ki, kd, integral_limit, d_alpha} {}

    double step(double error, double dt, bool freeze_integral = false) {
        dt = std::clamp(dt, 0.01, 0.15);

        if (!freeze_integral && gains_.ki > 0.0) {
            integral_ += error * dt;
            if (gains_.integral_limit > 0.0) {
                integral_ = std::clamp(integral_, -gains_.integral_limit, gains_.integral_limit);
            }
        }

        double d_raw = 0.0;
        if (prev_error_.has_value()) {
            d_raw = (error - *prev_error_) / dt;
        }
        prev_error_ = error;

        double alpha = std::clamp(gains_.d_alpha, 0.05, 1.0);
        d_filt_ = has_d_ ? (alpha * d_raw + (1.0 - alpha) * d_filt_) : d_raw;
        has_d_ = true;

        return gains_.kp * error + gains_.ki * integral_ + gains_.kd * d_filt_;
    }

    void reset() {
        integral_ = 0.0;
        d_filt_ = 0.0;
        has_d_ = false;
        prev_error_.reset();
    }

    void set_gains(const PidGains& g) { gains_ = g; }
    const PidGains& gains() const { return gains_; }

    double integral() const { return integral_; }
    void set_integral(double value) { integral_ = value; }

private:
    PidGains gains_;
    double integral_ = 0.0;
    double d_filt_ = 0.0;
    bool has_d_ = false;
    std::optional<double> prev_error_;
};

}  // namespace control
