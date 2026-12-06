// The whole Control module behind one call: inputs from Image Processing and the ToF sensors in,
// one common output (left wheel %, right wheel %, camera angle) out.
#pragma once

#include <optional>

#include "camera_angle_controller.h"
#include "heading_controller.h"
#include "obstacle_avoider.h"
#include "speed_controller.h"

namespace control {

struct ControlInput {
    bool visible = false;           // Image Processing sees OUTLAW
    std::optional<double> cx;       // px, target centre (0..640)
    std::optional<double> w;        // px, target box width
    std::optional<double> tof_left_mm;
    std::optional<double> tof_front_mm;
    std::optional<double> tof_right_mm;
};

struct ControlOutput {
    double wheel_l = 0.0;  // -100..100 %
    double wheel_r = 0.0;  // -100..100 %
    double pan_deg = 0.0;  // -75..75, + is right
};

class Controller {
public:
    double obstacle_gain = 15.0;  // % of turn per unit of obstacle offset

    CameraAngleController camera;
    SpeedController speed;
    HeadingController heading;
    ObstacleAvoider obstacles;

    ControlOutput step(const ControlInput& in, double dt) {
        ControlOutput out;
        bool found = in.visible && in.cx && in.w;

        out.pan_deg = camera.step(found ? in.cx : std::nullopt, dt);

        if (!found) {  // no target: stand still, camera keeps its angle
            speed.reset();
            heading.reset();
            return out;
        }

        double base = speed.compute(in.w, dt, out.pan_deg, in.tof_front_mm);
        double avoid = obstacle_gain * obstacles.offset(in.tof_left_mm, in.tof_front_mm, in.tof_right_mm);
        Wheels wheels = heading.wheels(out.pan_deg, dt, base, avoid);  // the camera angle is the heading error

        out.wheel_l = wheels.left;
        out.wheel_r = wheels.right;
        return out;
    }

    void reset() {
        camera.reset();
        camera.set_pan(0.0);
        speed.reset();
        heading.reset();
    }
};

}  // namespace control
