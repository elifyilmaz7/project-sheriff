// Control module demo: the real Control code (controller.h) runs in a small fake world,
// and the results are printed as a table with bars in the terminal.
//
// Build and run (in the control folder):
//   g++ -std=c++17 -I. control_demo.cpp -o control_demo.exe
//   control_demo.exe
//
// Scenarios 1-5 run by themselves; 6 lets you type the inputs yourself.
// Every scenario also writes its numbers to demo_results/<name>.csv (can be opened in Excel).

#include <cmath>
//#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <optional>
#include <sstream>
#include <string>

#include "controller.h"

using control::ControlInput;
using control::ControlOutput;
using control::Controller;

// ---------- fake world ----------
constexpr double DT = 1.0 / 30.0;              // 30 Hz, like the real loop
constexpr int PRINT_EVERY = 6;                 // print one row every 0.2 s
constexpr double PX_PER_DEG = 640.0 / 62.0;    // 640 px image, about 62 deg field of view
constexpr double W_AT_1M = 240.0;              // box width = 240 / distance (400 px at 0.6 m)
constexpr double FULL_SPEED_M_S = 1.5;         // assumed car speed at 100 %
constexpr double TRACK_M = 0.3;                // distance between left and right wheels
constexpr double PI = 3.14159265358979323846;

// SHERIFF on a flat floor. Angles in degrees, + is to the right (clockwise seen from above).
struct World {
    double x = 0.0, y = 0.0;   // SHERIFF position, m (y = forward at the start)
    double heading = 0.0;      // SHERIFF heading, deg
    double tx = 0.0, ty = 4.0; // OUTLAW position, m
    bool target_visible = true;
    bool car_moves = true;

    double distance() const { return std::hypot(tx - x, ty - y); }

    // angle of OUTLAW seen from the car's nose, + = right
    double bearing() const {
        double to_target = std::atan2(tx - x, ty - y) * 180.0 / PI;  // 0 = straight ahead (+y)
        double b = to_target - heading;
        while (b > 180) b -= 360;
        while (b < -180) b += 360;
        return b;
    }

    // what Image Processing would report: cx and w, empty if OUTLAW is not in the picture
    void camera(double pan_deg, ControlInput& in) const {
        in.visible = false;
        in.cx.reset();
        in.w.reset();
        if (!target_visible) return;
        double cx = 320.0 + (bearing() - pan_deg) * PX_PER_DEG;
        if (cx < 0 || cx > 640) return;
        in.visible = true;
        in.cx = cx;
        in.w = W_AT_1M / std::max(distance(), 0.05);
    }

    // move the car with the wheel percentages for one step
    void drive(const ControlOutput& out) {
        if (!car_moves) return;
        double vl = out.wheel_l / 100.0 * FULL_SPEED_M_S;
        double vr = out.wheel_r / 100.0 * FULL_SPEED_M_S;
        double v = (vl + vr) / 2.0;
        double turn_deg = (vl - vr) / TRACK_M * DT * 180.0 / PI;  // left faster = turn right
        heading += turn_deg;
        double h = heading * PI / 180.0;
        x += std::sin(h) * v * DT;
        y += std::cos(h) * v * DT;
    }
};

// ---------- printing ----------
// A bar from -limit to +limit, 0 in the middle: e.g. [-----|####      ]
std::string bar(double value, double limit, int half = 8) {
    int n = (int)std::lround(std::clamp(value / limit, -1.0, 1.0) * half);
    std::string s(2 * half + 1, ' ');
    s[half] = '|';
    for (int i = 1; i <= std::abs(n); ++i) s[half + (n > 0 ? i : -i)] = '#';
    return "[" + s + "]";
}

std::string num(std::optional<double> v, int width, int prec = 0) {
    std::ostringstream o;
    if (v) o << std::fixed << std::setprecision(prec) << std::setw(width) << *v;
    else o << std::setw(width) << "-";
    return o.str();
}

struct Recorder {
    std::ofstream csv;
    explicit Recorder(const std::string& name) {
        std::filesystem::create_directories("demo_results");
        csv.open("demo_results/" + name + ".csv");
        csv << "t_s,visible,cx_px,w_px,tof_left_mm,tof_front_mm,tof_right_mm,pan_deg,wheel_l_pct,wheel_r_pct,"
               "distance_m,bearing_deg\n";
        std::cout << "\n   t  |  cx px |  w px || pan deg          camera        | wheel L %          | wheel R %"
                     "          | dist m\n";
        std::cout << std::string(118, '-') << "\n";
    }

    static std::string opt(std::optional<double> v) {
        return v ? std::to_string(*v) : "";
    }

    void row(double t, const ControlInput& in, const ControlOutput& out, const World& w, bool print) {
        csv << t << "," << in.visible << "," << opt(in.cx) << "," << opt(in.w) << "," << opt(in.tof_left_mm) << ","
            << opt(in.tof_front_mm) << "," << opt(in.tof_right_mm) << "," << out.pan_deg << "," << out.wheel_l << ","
            << out.wheel_r << "," << w.distance() << "," << w.bearing() << "\n";
        if (!print) return;
        std::cout << std::fixed << std::setprecision(1) << std::setw(5) << t << " |" << num(in.cx, 7) << " |"
                  << num(in.w, 6) << " || " << std::setw(6) << out.pan_deg << " " << bar(out.pan_deg, 75) << " | "
                  << std::setw(6) << out.wheel_l << " " << bar(out.wheel_l, 100, 5) << " | " << std::setw(6)
                  << out.wheel_r << " " << bar(out.wheel_r, 100, 5) << " | " << std::setprecision(2) << w.distance()
                  << (in.visible ? "" : "   (target not seen)") << "\n";
    }
};

void title(const std::string& t, const std::string& what) {
    std::cout << "\n=== " << t << " ===\n" << what << "\n";
}

// Runs the real Controller in the fake world for the given time.
// change(t, world, input) can move OUTLAW, hide it or set ToF readings during the run.
template <typename Change>
void run(const std::string& name, World w, double seconds, Change change) {
    Controller ctl;
    Recorder rec(name);
    ControlOutput out;
    int steps = (int)std::lround(seconds / DT);
    for (int i = 0; i <= steps; ++i) {
        double t = i * DT;
        ControlInput in;
        change(t, w, in);
        w.camera(out.pan_deg, in);
        out = ctl.step(in, DT);
        rec.row(t, in, out, w, i % PRINT_EVERY == 0);
        w.drive(out);
    }
    std::cout << "(saved demo_results/" << name << ".csv)\n";
}

// ---------- scenarios ----------
void scenario_camera() {
    title("1. Camera follows OUTLAW (car held still; the wheel columns show what Control would send)",
          "OUTLAW is 20 deg to the right; from 2 s to 4 s it moves to 20 deg left. Watch pan follow it: +20, then -20.");
    World w;
    w.car_moves = false;
    run("1_camera", w, 6.0, [](double t, World& w, ControlInput&) {
        double angle = t < 2.0 ? 20.0 : (t < 4.0 ? 20.0 - 20.0 * (t - 2.0) : -20.0);
        w.tx = 3.0 * std::sin(angle * PI / 180.0);
        w.ty = 3.0 * std::cos(angle * PI / 180.0);
    });
}

void scenario_approach() {
    title("2. Drive up to OUTLAW and stop",
          "OUTLAW stands 4 m ahead. Speed comes from the box width: full when far, 0 at 400 px (0.6 m).");
    World w;
    w.ty = 4.0;
    run("2_approach", w, 6.0, [](double, World&, ControlInput&) {});
}

void scenario_turn() {
    title("3. Turn toward OUTLAW",
          "OUTLAW is 3 m away, 25 deg to the right. The camera turns first, then the wheels turn the car\n"
          "(left wheel faster) until the camera points straight ahead again.");
    World w;
    w.tx = 3.0 * std::sin(25 * PI / 180);
    w.ty = 3.0 * std::cos(25 * PI / 180);
    run("3_turn", w, 3.0, [](double, World&, ControlInput&) {});
}

void scenario_lost() {
    title("4. OUTLAW lost and found again",
          "Between 2 s and 4 s Image Processing does not see OUTLAW: wheels go to 0, the camera keeps its angle.");
    World w;
    w.tx = 1.0;
    w.ty = 4.0;
    run("4_lost", w, 6.0, [](double t, World& w, ControlInput&) { w.target_visible = !(t >= 2.0 && t < 4.0); });
}

void scenario_obstacles() {
    title("5. Obstacles (ToF sensors, mm)",
          "0-2 s: nothing near.  2-4 s: wall 300 mm on the LEFT, so steer right.\n"
          "4-6 s: obstacle 250 mm in FRONT and 400 mm left: forward stops, the car turns in place to the right.");
    World w;
    w.ty = 4.0;
    w.car_moves = false;  // keep the distance the same so only the obstacles change the output
    run("5_obstacles", w, 6.0, [](double t, World&, ControlInput& in) {
        if (t >= 2.0 && t < 4.0) in.tof_left_mm = 300;
        if (t >= 4.0) {
            in.tof_left_mm = 400;
            in.tof_front_mm = 250;
        }
    });
}

std::optional<double> read_value(std::istringstream& s) {
    std::string word;
    s >> word;
    if (word.empty() || word == "-") return std::nullopt;
    return std::stod(word);
}

void manual() {
    title("6. Manual: you are Image Processing and the ToF sensors",
          "Type:  cx w left front right   (\"-\" = no value, e.g. no target or no obstacle)\n"
          "Examples:  320 100 - - -      target in the middle, far\n"
          "           500 100 - - -      target to the right\n"
          "           320 400 - - -      target close: stops\n"
          "           - - - - -          no target\n"
          "           320 100 300 - -    wall on the left\n"
          "Each line runs the controller for 0.2 s. Type q to go back.");
    Controller ctl;
    std::string line;
    while (true) {
        std::cout << "\ninput> ";
        if (!std::getline(std::cin, line) || line == "q" || line == "Q") return;
        std::istringstream s(line);
        ControlInput in;
        try {
            in.cx = read_value(s);
            in.w = read_value(s);
            in.tof_left_mm = read_value(s);
            in.tof_front_mm = read_value(s);
            in.tof_right_mm = read_value(s);
        } catch (const std::exception&) {
            std::cout << "  numbers or - please, e.g. 320 100 - - -\n";
            continue;
        }
        if (in.cx && (*in.cx < 0 || *in.cx > 640)) {
            std::cout << "  cx must be 0..640 (the image is 640 px wide)\n";
            continue;
        }
        in.visible = in.cx.has_value() && in.w.has_value();
        ControlOutput out;
        for (int i = 0; i < PRINT_EVERY; ++i) out = ctl.step(in, DT);
        std::cout << std::fixed << std::setprecision(1) << "  pan     " << std::setw(6) << out.pan_deg << " deg  "
                  << bar(out.pan_deg, 75) << "\n"
                  << "  wheel L " << std::setw(6) << out.wheel_l << " %    " << bar(out.wheel_l, 100) << "\n"
                  << "  wheel R " << std::setw(6) << out.wheel_r << " %    " << bar(out.wheel_r, 100) << "\n";
        if (!in.visible) std::cout << "  no target: stand still, camera keeps its angle\n";
    }
}

int main() {
    while (true) {
        std::cout << "\nSHERIFF Control demo (real controller.h, fake world)\n"
                     "  1  camera follows OUTLAW\n"
                     "  2  drive up and stop at 0.6 m\n"
                     "  3  turn toward OUTLAW\n"
                     "  4  OUTLAW lost and found again\n"
                     "  5  obstacles (ToF)\n"
                     "  6  manual: type the inputs yourself\n"
                     "  a  run 1-5\n"
                     "  q  quit\n"
                     "choice> ";
        std::string c;
        if (!std::getline(std::cin, c) || c == "q" || c == "Q") break;
        if (c == "1" || c == "a") scenario_camera();
        if (c == "2" || c == "a") scenario_approach();
        if (c == "3" || c == "a") scenario_turn();
        if (c == "4" || c == "a") scenario_lost();
        if (c == "5" || c == "a") scenario_obstacles();
        if (c == "6") manual();
    }
    return 0;
}
