// Command-line front end for the Control module. The Python tests use it, and it can be used by hand
// in the demo. One command per line, one answer line per command. "-" means "no value".
//
//   step <visible 0/1> <cx> <w> <tof_left> <tof_front> <tof_right> <dt>  -> wheel_l wheel_r pan_deg
//   cam <cx> <dt>                                -> pan_deg
//   speed <w> <dt> <heading_deg> <front_mm>      -> forward %
//   heading <heading_deg> <dt> <base> <extra>    -> wheel_l wheel_r
//   obstacle <left_mm> <front_mm> <right_mm>     -> offset
//   pid <kp> <ki> <kd> <dt> <error1> <error2> ... -> one output per error (a fresh PID)
//   gains <camera|speed|heading> <kp> <ki> <kd>  -> ok
//   reset                                        -> ok
//   quit
#include <iostream>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

#include "controller.h"

using control::Controller;

// reads a number, or "-" for no value
static std::optional<double> maybe(std::istringstream& in) {
    std::string word;
    in >> word;
    if (word.empty() || word == "-") return std::nullopt;
    return std::stod(word);
}

static double number(std::istringstream& in) {
    double x = 0.0;
    in >> x;
    return x;
}

int main() {
    Controller ctl;
    std::string line;
    std::cout.precision(10);

    while (std::getline(std::cin, line)) {
        std::istringstream in(line);
        std::string cmd;
        in >> cmd;

        try {
            if (cmd == "quit") break;

            if (cmd == "step") {
                control::ControlInput input;
                input.visible = number(in) != 0.0;
                input.cx = maybe(in);
                input.w = maybe(in);
                input.tof_left_mm = maybe(in);
                input.tof_front_mm = maybe(in);
                input.tof_right_mm = maybe(in);
                double dt = number(in);
                control::ControlOutput out = ctl.step(input, dt);
                std::cout << out.wheel_l << " " << out.wheel_r << " " << out.pan_deg << std::endl;
            } else if (cmd == "cam") {
                auto cx = maybe(in);
                double dt = number(in);
                std::cout << ctl.camera.step(cx, dt) << std::endl;
            } else if (cmd == "speed") {
                auto w = maybe(in);
                double dt = number(in);
                double heading = number(in);
                auto front = maybe(in);
                std::cout << ctl.speed.compute(w, dt, heading, front) << std::endl;
            } else if (cmd == "heading") {
                double error = number(in), dt = number(in), base = number(in), extra = number(in);
                control::Wheels w = ctl.heading.wheels(error, dt, base, extra);
                std::cout << w.left << " " << w.right << std::endl;
            } else if (cmd == "obstacle") {
                auto l = maybe(in), f = maybe(in), r = maybe(in);
                std::cout << ctl.obstacles.offset(l, f, r) << std::endl;
            } else if (cmd == "pid") {
                double kp = number(in), ki = number(in), kd = number(in), dt = number(in);
                control::PID pid(kp, ki, kd);
                double e;
                std::string sep;
                while (in >> e) {
                    std::cout << sep << pid.output(e, dt);
                    sep = " ";
                }
                std::cout << std::endl;
            } else if (cmd == "gains") {
                std::string which;
                in >> which;
                double kp = number(in), ki = number(in), kd = number(in);
                if (which == "camera") ctl.camera.set_gains(kp, ki, kd);
                else if (which == "speed") ctl.speed.set_gains(kp, ki, kd);
                else if (which == "heading") ctl.heading.set_gains(kp, ki, kd);
                else throw std::invalid_argument("unknown controller");
                std::cout << "ok" << std::endl;
            } else if (cmd == "reset") {
                ctl.reset();
                std::cout << "ok" << std::endl;
            } else {
                std::cout << "error: unknown command" << std::endl;
            }
        } catch (const std::exception&) {
            std::cout << "error: bad input" << std::endl;
        }
    }
    return 0;
}
