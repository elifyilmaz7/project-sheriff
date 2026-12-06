// Steering offset from the three ToF sensors (left, front, right), in mm.
// Positive offset = turn right, negative = turn left.
#pragma once

#include <algorithm>
#include <optional>

namespace control {

class ObstacleAvoider {
public:
    ObstacleAvoider(double safe_mm = 1000.0,  // obstacles farther than this are ignored
                    double min_mm = 50.0,     // closer readings are treated as this
                    double strength = 1.0, double max_push = 10.0)
        : safe_m_(safe_mm / 1000.0), min_m_(min_mm / 1000.0), strength_(strength), max_push_(max_push) {}

    // A missing reading counts as "no obstacle"
    double offset(std::optional<double> left_mm, std::optional<double> front_mm,
                  std::optional<double> right_mm) const {
        double left = to_m(left_mm), front = to_m(front_mm), right = to_m(right_mm);

        // wall on the left pushes right (+), wall on the right pushes left (-)
        double result = push(left) - push(right);

        // obstacle in front: turn to the side with more space (right if both are the same)
        double front_push = push(front);
        if (front_push > 0.0) result += right >= left ? front_push : -front_push;
        return result;
    }

    // 0 when far away, grows quickly as the obstacle comes closer: 1/d - 1/safe
    double push(double distance_m) const {
        if (distance_m >= safe_m_) return 0.0;
        return std::min((1.0 / distance_m - 1.0 / safe_m_) * strength_, max_push_);
    }

private:
    double to_m(std::optional<double> mm) const {
        if (!mm) return safe_m_;
        return std::max(min_m_, *mm / 1000.0);
    }

    double safe_m_, min_m_, strength_, max_push_;
};

}  // namespace control
