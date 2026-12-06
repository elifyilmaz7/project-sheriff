// Turns the heading error (camera angle) into left and right wheel values in percent.
// A positive signal turns right: the left wheel gets more, the right wheel less.
#pragma once

#include <algorithm>
#include <utility>

#include "pid.h"
#include "speed_controller.h"  // MAX_PERCENT

namespace control {

struct Wheels {
    double left = 0.0;   // -100..100 %
    double right = 0.0;  // -100..100 %
};

class HeadingController : public PID {
public:
    HeadingController(double kp = 2.0,  // % per degree
                      double ki = 0.0, double kd = 0.0, double integral_limit = 100.0)
        : PID(kp, ki, kd, integral_limit) {}

    // base: forward value from SpeedController (%). extra: added turn, e.g. from the obstacle avoider.
    Wheels wheels(double heading_deg, double dt, double base, double extra = 0.0) {
        double signal = output(heading_deg, dt) + extra;
        return split(base, signal);
    }

    // left = base + signal/2, right = base - signal/2, both limited to +-100 %
    static Wheels split(double base, double signal) {
        Wheels w;
        w.left = std::clamp(base + signal / 2.0, -MAX_PERCENT, MAX_PERCENT);
        w.right = std::clamp(base - signal / 2.0, -MAX_PERCENT, MAX_PERCENT);
        return w;
    }
};

}  // namespace control
