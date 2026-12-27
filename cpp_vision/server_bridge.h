// Connects cpp_vision to the Server: sends real telemetry, receives START / STOP.
// Used only when main is started with --server. Without it the program works as before.
#pragma once

#include <algorithm>
#include <chrono>
#include <cmath>
#include <iostream>
#include <mutex>
#include <optional>
#include <string>
#include <thread>

#include "sheriff_controller.h"
#include "vehicle_link.h"

class ServerBridge {
public:
    // The mission stops when the Server has been silent for this long (it pings every 2 s),
    // because the operator could not send STOP any more.
    static constexpr double LINK_LOST_S = 5.0;
    // After STOP, estop = 1 is sent for this long, then normal commands with zero wheels.
    static constexpr double ESTOP_S = 0.5;

    ServerBridge(const std::string& url, const std::string& key, double low_battery_v,
                 double w_ref_px = 390.0, double ref_dist_m = 0.45)
        : low_battery_v_(low_battery_v),
          w_ref_px_(std::max(1.0, w_ref_px)),
          ref_dist_m_(std::max(0.10, ref_dist_m)),
          link_([this] { return ctrl_snapshot(); }, [this] { return ip_snapshot(); },
                [this] { return hw_snapshot(); },
                [this](const sheriff::json& cmd) { return on_command(cmd); }, make_config(url, key)) {
        thread_ = std::thread([this] { link_.run(); });
    }

    ~ServerBridge() {
        link_.stop();
        if (thread_.joinable()) thread_.join();
    }

    ServerBridge(const ServerBridge&) = delete;
    ServerBridge& operator=(const ServerBridge&) = delete;

    // True between START and STOP. Also ends the mission when the Server is gone.
    bool mission_active() {
        std::lock_guard<std::mutex> lk(mtx_);
        if (active_ && (!link_.connected() || link_.seconds_since_rx() > LINK_LOST_S)) {
            active_ = false;
            stopped_at_ = Clock::now();
            std::cerr << "Server baglantisi koptu: arac durduruldu, devam icin START gerekli\n";
        }
        return active_;
    }

    // True once after each START, so the controller begins from a clean state.
    bool take_start() {
        std::lock_guard<std::mutex> lk(mtx_);
        bool s = start_pending_;
        start_pending_ = false;
        return s;
    }

    // The command while no mission is running: wheels 0, camera stays where it is.
    control::ControlOutput stopped_output(const control::ControlOutput& last) {
        std::lock_guard<std::mutex> lk(mtx_);
        control::ControlOutput out;
        out.pan_deg = last.pan_deg;
        out.hw_pan_deg = last.hw_pan_deg;
        out.estop = stopped_at_ && seconds(Clock::now() - *stopped_at_) < ESTOP_S;
        return out;
    }

    // Call once per frame, after the command was sent to the ESP32.
    void update(const control::TargetObs& obs, const control::HwTelemetry& hw,
                const control::ControlOutput& out) {
        std::string old_phase, new_phase;
        bool wd_event = false, battery_event = false;
        {
            std::lock_guard<std::mutex> lk(mtx_);
            old_phase = phase_;
            new_phase = active_ ? phase_of(out.state) : "PATROL";
            phase_ = new_phase;
            obs_ = obs;
            hw_ = hw;
            out_ = out;
            bool low = hw.valid && hw.battery_v < low_battery_v_;
            bool wd = hw.valid && hw.watchdog_tripped;
            battery_event = low && !low_;
            wd_event = wd && !wd_;
            low_ = low;
            wd_ = wd;
        }
        // outside the lock: push_event asks hw_snapshot() for the time
        if (new_phase != old_phase) {
            link_.push_event("PHASE_CHANGE", new_phase, std::nullopt,
                             {{"from", old_phase}, {"to", new_phase}, {"control", control::state_name(out.state)}});
        }
        if (wd_event) link_.push_event("WATCHDOG_TRIP", new_phase);
        if (battery_event) link_.push_event("LOW_BATTERY", new_phase);
    }

private:
    using Clock = std::chrono::steady_clock;

    static double seconds(Clock::duration d) { return std::chrono::duration<double>(d).count(); }

    static sheriff::VehicleLinkConfig make_config(const std::string& url, const std::string& key) {
        sheriff::VehicleLinkConfig c;
        c.server_url = url;
        c.access_key = key;
        return c;
    }

    // Control state -> Server phase
    static std::string phase_of(control::MissionState s) {
        switch (s) {
            case control::MissionState::TRACK:
            case control::MissionState::AVOID:   return "PURSUIT";
            case control::MissionState::CAPTURE: return "NOTIFY";
            case control::MissionState::LOST:    return "LOST";
            default:                             return "PATROL";  // IDLE, SEARCH, FAULT
        }
    }

    sheriff::CommandOutcome on_command(const sheriff::json& cmd) {
        std::string type = cmd.value("type", "");
        std::string action = cmd.value("action", "");
        std::lock_guard<std::mutex> lk(mtx_);
        if (type == "COMMAND" && action == "STOP") {
            active_ = false;
            start_pending_ = false;
            stopped_at_ = Clock::now();
            std::cout << "STOP alindi\n";
            return {true, std::nullopt};
        }
        if (type == "COMMAND" && action == "START_MISSION") {
            if (active_) return {false, std::string("already_running")};
            if (low_) return {false, std::string("low_battery")};
            active_ = true;
            start_pending_ = true;
            stopped_at_.reset();
            std::cout << "START alindi\n";
            return {true, std::nullopt};
        }
        // The PID values in the UI are not the tuned values of control_tuning.cfg, so they
        // are not applied until the team agrees on them.
        if (type == "TUNE_PARAMS") return {false, std::string("tuning_disabled")};
        return {false, std::string("unsupported_command")};
    }

    sheriff::json ctrl_snapshot() {
        std::lock_guard<std::mutex> lk(mtx_);
        sheriff::json j = {{"phase", phase_},
                           {"wheel_l", out_.wheel_l_pct},
                           {"wheel_r", out_.wheel_r_pct},
                           {"heading_err_deg", out_.heading_err_deg}};
        if (obs_.detected) {
            double img_w = obs_.img_w > 1.0 ? obs_.img_w : 640.0;
            double to_640 = 640.0 / img_w;
            double err_x_640 = (obs_.cx - img_w * 0.5) * to_640;
            double w_640 = obs_.w * to_640;

            bool centered = (std::abs(out_.pan_deg) <= 18.0) && (std::abs(err_x_640) <= 80.0);
            bool close_visual = (w_640 >= w_ref_px_ * 0.70);
            bool valid_front_tof = hw_.valid && hw_.tof_front_mm.has_value() &&
                                   *hw_.tof_front_mm >= 100.0 && *hw_.tof_front_mm <= 1800.0;
            if (centered && close_visual && valid_front_tof) {
                j["target_dist_m"] = *hw_.tof_front_mm / 1000.0;
            } else if (w_640 > 1.0) {
                j["target_dist_m"] = std::clamp(ref_dist_m_ * (w_ref_px_ / w_640), 0.20, 4.0);
            }

            double pixel_err_deg = (err_x_640 / 640.0) * 62.0;
            j["target_heading_deg"] = std::clamp(out_.pan_deg + pixel_err_deg, -180.0, 180.0);
        }
        return j;
    }

    sheriff::json ip_snapshot() {
        std::lock_guard<std::mutex> lk(mtx_);
        if (!obs_.detected) return {{"visible", false}};
        double img_w = obs_.img_w > 1.0 ? obs_.img_w : 640.0;
        double to_640 = 640.0 / img_w;  // the Server expects pixels of a 640 px wide image
        return {{"visible", true},
                {"det_source", obs_.is_kalman ? "KALMAN" : "YOLO"},
                {"err_x", (obs_.cx - img_w * 0.5) * to_640},
                {"w", obs_.w * to_640},
                {"conf", obs_.conf}};
    }

    sheriff::json hw_snapshot() {
        std::lock_guard<std::mutex> lk(mtx_);
        auto mm = [](const std::optional<double>& v) { return v ? sheriff::json(*v) : sheriff::json(nullptr); };
        sheriff::json j = {{"pan_deg", out_.pan_deg},
                           {"tof", {mm(hw_.tof_left_mm), mm(hw_.tof_front_mm), mm(hw_.tof_right_mm)}},
                           {"battery_v", hw_.valid ? hw_.battery_v : 0.0},  // 0 = no data from the ESP32
                           {"wd", hw_.watchdog_tripped ? 1 : 0}};
        double l = hw_.valid ? hw_.wheel_l_pct : 0.0;
        double r = hw_.valid ? hw_.wheel_r_pct : 0.0;
        j["motors_m4"] = {l, l, r, r};
        return j;
    }

    std::mutex mtx_;
    bool active_ = false;
    bool start_pending_ = false;
    bool low_ = false;
    bool wd_ = false;
    double low_battery_v_;
    double w_ref_px_;
    double ref_dist_m_;
    std::string phase_ = "PATROL";
    std::optional<Clock::time_point> stopped_at_;
    control::TargetObs obs_;
    control::HwTelemetry hw_;
    control::ControlOutput out_;

    sheriff::VehicleLink link_;  // after the state above: its callbacks use it
    std::thread thread_;
};
