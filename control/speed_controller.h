// Forward speed from the size of OUTLAW in the image, as a percentage of motor power.
// Small box = far away = faster. At w_ref (400 px) the car stops.
#pragma once

#include <algorithm>
#include <cmath>
#include <optional>

#include "pid.h"

namespace control {

constexpr double MAX_PERCENT = 100.0;  // full motor power

class SpeedController : public PID {
public:
    SpeedController(double kp = 0.25,           // 100 % / 400 px: full speed when the box is tiny
                    double ki = 0.0, double kd = 0.0,
                    double w_ref = 400.0,       // box width where the car stops (about 0.6 m)
                    double max_heading = 30.0,  // deg, slows down when the target is off-centre
                    double min_factor = 0.3,    // never slower than 30 % of the speed, so it can still turn
                    double stop_mm = 300.0,     // obstacle closer than this in front: stop
                    double slow_mm = 800.0)     // obstacle closer than this in front: slow down
        : PID(kp, ki, kd),
          w_ref_(w_ref),
          max_heading_(max_heading),
          min_factor_(min_factor),
          stop_mm_(stop_mm),
          slow_mm_(slow_mm) {}

    // box_width: px, empty if no target. heading_deg: camera angle. front_mm: front ToF, empty if no reading.
    // Returns 0..100 %.
    double compute(std::optional<double> box_width, double dt, double heading_deg = 0.0,
                   std::optional<double> front_mm = std::nullopt) {
        if (!box_width) {  // no target: stop
            reset();
            return 0.0;
        }

        double speed = std::clamp(output(w_ref_ - *box_width, dt), 0.0, MAX_PERCENT);

        // target not in the middle: slow down
        double factor = 1.0 - std::abs(heading_deg) / max_heading_;
        speed *= std::max(min_factor_, factor);

        // obstacle in front
        if (front_mm) {
            if (*front_mm <= stop_mm_) speed = 0.0;
            else if (*front_mm < slow_mm_) speed *= (*front_mm - stop_mm_) / (slow_mm_ - stop_mm_);
        }
        return speed;
    }

private:
    double w_ref_, max_heading_, min_factor_, stop_mm_, slow_mm_;
};

}  // namespace control
