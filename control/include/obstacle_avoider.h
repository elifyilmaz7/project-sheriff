#pragma once

#include <algorithm>
#include <optional>

#include "control_config.h"

namespace control {

// Steering offset from 3x VL53L0X ToF sensors [left, front, right] in mm.
// Positive offset = steer right, negative = steer left.
class ObstacleAvoider {
public:
    explicit ObstacleAvoider(const ControlConfig& cfg = {}) { configure(cfg); }

    void configure(const ControlConfig& cfg) {
        safe_m_ = std::max(0.1, cfg.tof_safe_mm / 1000.0);
        min_m_ = std::clamp(cfg.tof_min_mm / 1000.0, 0.02, safe_m_);
        stop_mm_ = cfg.tof_stop_mm;
        strength_ = std::max(0.0, cfg.obstacle_strength);
        max_push_ = std::max(0.0, cfg.obstacle_max_push);
    }

    // ignore_front = true when OUTLAW itself is centered ahead so SHERIFF does not dodge its target.
    double offset(std::optional<double> left_mm,
                  std::optional<double> front_mm,
                  std::optional<double> right_mm,
                  bool ignore_front = false) const {
        double left = to_m(left_mm);
        double front = to_m(front_mm);
        double right = to_m(right_mm);

        // Obstacle on left pushes right (+), obstacle on right pushes left (-).
        double result = push(left) - push(right);

        if (!ignore_front) {
            double front_push = push(front);
            if (front_push > 0.0) {
                result += (right >= left) ? front_push : -front_push;
            }
        }
        return result;
    }

    bool front_blocked(std::optional<double> front_mm) const {
        return front_mm.has_value() && *front_mm <= stop_mm_;
    }

    bool all_blocked(std::optional<double> left_mm,
                     std::optional<double> front_mm,
                     std::optional<double> right_mm) const {
        return left_mm.has_value() && front_mm.has_value() && right_mm.has_value() &&
               *left_mm <= stop_mm_ && *front_mm <= stop_mm_ && *right_mm <= stop_mm_;
    }

    double push(double distance_m) const {
        if (distance_m >= safe_m_) return 0.0;
        return std::min((1.0 / distance_m - 1.0 / safe_m_) * strength_, max_push_);
    }

private:
    double to_m(std::optional<double> mm) const {
        if (!mm.has_value()) return safe_m_;
        return std::max(min_m_, *mm / 1000.0);
    }

    double safe_m_ = 1.0;
    double min_m_ = 0.05;
    double stop_mm_ = 300.0;
    double strength_ = 1.0;
    double max_push_ = 10.0;
};

}  // namespace control
