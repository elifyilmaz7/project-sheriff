#include "net/SimTelemetryGenerator.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>

namespace sheriff::net {

SimTelemetryGenerator::SimTelemetryGenerator(core::TelemetryStore& store)
    : store_(store) {}

SimTelemetryGenerator::~SimTelemetryGenerator() {
  Stop();
}

void SimTelemetryGenerator::Start() {
  if (running_.exchange(true)) return;
  worker_ = std::thread(&SimTelemetryGenerator::RunLoop, this);
}

void SimTelemetryGenerator::Stop() {
  if (!running_.exchange(false)) return;
  if (worker_.joinable()) {
    worker_.join();
  }
}

void SimTelemetryGenerator::HandleCommandJson(const std::string& json_payload) {
  try {
    const auto j = nlohmann::json::parse(json_payload);
    const std::string msg_type = j.value("type", "");
    const int cmd_id = j.value("cmd_id", 0);

    auto read_pid = [&j](const char* key, std::array<double, 3>& dst) {
      if (!j.contains(key) || !j[key].is_array() || j[key].size() != 3) return;
      if (!j[key][0].is_number() || !j[key][1].is_number() || !j[key][2].is_number()) return;
      dst[0] = std::clamp(j[key][0].get<double>(), 0.0, 10.0);
      dst[1] = std::clamp(j[key][1].get<double>(), 0.0, 5.0);
      dst[2] = std::clamp(j[key][2].get<double>(), 0.0, 5.0);
    };

    std::lock_guard<std::mutex> lock(state_mutex_);
    char ack_buf[96];

    if (msg_type == "COMMAND") {
      const std::string action = j.value("action", "");
      if (action == "START_MISSION") {
        mission_active_ = true;
        std::snprintf(ack_buf, sizeof(ack_buf), "ACK OK (#%d): START_MISSION", cmd_id);
        pending_ack_ = ack_buf;
      } else if (action == "STOP") {
        mission_active_ = false;
        std::snprintf(ack_buf, sizeof(ack_buf), "ACK OK (#%d): STOP", cmd_id);
        pending_ack_ = ack_buf;
      }
    } else if (msg_type == "TUNE_PARAMS") {
      read_pid("servo_pid", servo_pid_);
      read_pid("steer_pid", steer_pid_);
      read_pid("speed_pid", speed_pid_);
      if (j.contains("w_ref") && j["w_ref"].is_number()) {
        w_ref_px_ = std::clamp(j["w_ref"].get<double>(), 20.0, 640.0);
      }
      if (j.contains("capture_dist_m") && j["capture_dist_m"].is_number()) {
        capture_dist_m_ = std::clamp(j["capture_dist_m"].get<double>(), 0.20, 3.00);
      }
      if (j.contains("capture_time_s") && j["capture_time_s"].is_number()) {
        capture_time_s_ = std::clamp(j["capture_time_s"].get<double>(), 1.0, 15.0);
      }
      std::snprintf(ack_buf, sizeof(ack_buf), "ACK OK (#%d): TUNE_PARAMS", cmd_id);
      pending_ack_ = ack_buf;
    } else if (msg_type == "SIM_STROBE") {
      manual_alert_ = (j.value("al", 0) != 0);
      pending_ack_ = manual_alert_ ? "SIM: Strobe ON" : "SIM: Strobe OFF";
    }
  } catch (...) {
    // Ignore malformed local command payloads
  }
}

void SimTelemetryGenerator::RunLoop() {
  constexpr double kDt = 1.0 / 30.0;
  double t = 0.0;
  std::uint64_t seq = 0;
  double battery_v = 12.48;

  while (running_) {
    const auto frame_start = std::chrono::steady_clock::now();

    bool active = true;
    std::array<double, 3> servo_pid = {0.45, 0.02, 0.08};
    std::array<double, 3> steer_pid = {0.60, 0.01, 0.12};
    std::array<double, 3> speed_pid = {0.80, 0.05, 0.04};
    double w_ref = 400.0;
    double cap_dist = 0.60;
    double cap_hold = 3.0;
    bool manual_alert = false;
    std::string ack_copy;

    {
      std::lock_guard<std::mutex> lock(state_mutex_);
      active = mission_active_;
      servo_pid = servo_pid_;
      steer_pid = steer_pid_;
      speed_pid = speed_pid_;
      w_ref = w_ref_px_;
      cap_dist = capture_dist_m_;
      cap_hold = capture_time_s_;
      manual_alert = manual_alert_;
      ack_copy = pending_ack_;
    }

    const double servo_gain = std::clamp(servo_pid[0] / 0.45, 0.0, 2.5);
    const double servo_damp = std::clamp(1.0 + 0.35 * (0.08 - servo_pid[2]) / 0.08, 0.5, 1.8);
    const double steer_gain = std::clamp(steer_pid[0] / 0.60, 0.0, 2.5);
    const double speed_gain = std::clamp(speed_pid[0] / 0.80, 0.0, 2.5);

    core::TelemetryPacket pkt;
    pkt.t = t;
    pkt.seq = ++seq;
    pkt.ack = ack_copy;

    const double doc_start = 19.5;
    const double notify_start = doc_start + std::max(1.0, cap_hold);
    const double total_cycle = notify_start + 3.0;
    const double cycle = std::fmod(t, total_cycle);

    const double stop_dist = std::max(0.22, cap_dist - 0.04);
    const double approach_start_dist = std::max(stop_dist + 0.06, cap_dist + 0.06);
    const double pursuit_start_dist = std::max(approach_start_dist + 0.45, 1.45);
    const double acquire_start_dist = pursuit_start_dist + 0.50;

    if (!active) {
      pkt.phase = "PATROL";
      pkt.lock_state = "SEARCH";
      pkt.visible = false;
      pkt.wheel_l = 0.0;
      pkt.wheel_r = 0.0;
      pkt.pan_deg = 0.0;
      pkt.heading_err_deg = 0.0;
    } else if (cycle < 3.5) {
      pkt.phase = "PATROL";
      pkt.lock_state = "SEARCH";
      pkt.visible = false;
      pkt.wheel_l = 28.0;
      pkt.wheel_r = 34.0;
      pkt.pan_deg = 42.0 * std::sin(t * 1.35);
      pkt.heading_err_deg = 6.0 * std::sin(t * 0.7);
    } else if (cycle < 6.5) {
      pkt.phase = "ACQUIRE";
      pkt.lock_state = "KALMAN";
      pkt.visible = true;
      const double u_prog = (cycle - 3.5) / 3.0;
      const double err = 140.0 * std::exp(-(cycle - 3.5) * 0.70) * std::cos(t * 2.2) * servo_damp;
      pkt.err_x = err;
      pkt.w_px = std::clamp(0.25 * w_ref + 0.15 * w_ref * u_prog, 30.0, 640.0);
      pkt.conf = 0.78 + 0.10 * u_prog;
      pkt.pan_deg = std::clamp((-err * 0.20 + 12.0 * std::sin(t * 0.8)) * servo_gain, -75.0, 75.0);
      pkt.heading_err_deg = pkt.pan_deg * 0.65;
      pkt.target_heading_deg = pkt.pan_deg;
      pkt.target_dist_m = acquire_start_dist - (acquire_start_dist - pursuit_start_dist) * u_prog;
      const double base_pct = 52.0 * speed_gain;
      const double turn_pct = pkt.heading_err_deg * 0.35 * steer_gain;
      pkt.wheel_l = std::clamp(base_pct + turn_pct, -100.0, 100.0);
      pkt.wheel_r = std::clamp(base_pct - turn_pct, -100.0, 100.0);
    } else if (cycle < 15.0) {
      pkt.phase = "PURSUIT";
      pkt.lock_state = "LOCKED";
      pkt.visible = true;
      const double u_prog = (cycle - 6.5) / 8.5;
      const double err = (30.0 * std::sin(t * 1.7) + 10.0 * std::cos(t * 3.1)) * (1.0 - 0.55 * u_prog) * servo_damp;
      pkt.err_x = err;
      pkt.w_px = std::clamp(0.40 * w_ref + 0.45 * w_ref * u_prog, 40.0, 640.0);
      pkt.conf = 0.88 + 0.08 * u_prog;
      pkt.pan_deg = std::clamp(22.0 * std::sin(t * 0.65) * (1.0 - 0.75 * u_prog) * servo_gain * servo_damp, -75.0, 75.0);
      pkt.heading_err_deg = pkt.pan_deg * 0.60;
      pkt.target_heading_deg = pkt.pan_deg;
      pkt.target_dist_m = pursuit_start_dist - (pursuit_start_dist - approach_start_dist) * u_prog;
      const double base_pct = std::clamp((76.0 - 42.0 * u_prog) * speed_gain, 0.0, 100.0);
      const double max_turn = std::clamp(28.0 * std::max(0.5, steer_gain), 14.0, 50.0);
      const double turn_pct = std::clamp(pkt.heading_err_deg * 0.50 * steer_gain, -max_turn, max_turn);
      pkt.wheel_l = std::clamp(base_pct + turn_pct, -100.0, 100.0);
      pkt.wheel_r = std::clamp(base_pct - turn_pct, -100.0, 100.0);
    } else if (cycle < 18.0) {
      pkt.phase = "APPROACH";
      pkt.lock_state = "LOCKED";
      pkt.visible = true;
      const double u_prog = (cycle - 15.0) / 3.0;
      pkt.err_x = 6.0 * (1.0 - u_prog);
      pkt.w_px = std::clamp(0.85 * w_ref + 0.15 * w_ref * u_prog, 40.0, 640.0);
      pkt.conf = 0.95;
      pkt.pan_deg = std::clamp(3.0 * (1.0 - u_prog) * servo_gain, -75.0, 75.0);
      pkt.heading_err_deg = pkt.pan_deg * 0.5;
      pkt.target_heading_deg = pkt.pan_deg;
      pkt.target_dist_m = approach_start_dist - (approach_start_dist - stop_dist) * u_prog;
      const double decel = std::clamp(22.0 * (1.0 - u_prog) * speed_gain, 0.0, 100.0);
      pkt.wheel_l = decel;
      pkt.wheel_r = decel;
    } else if (cycle < doc_start) {
      pkt.phase = "ALIGN";
      pkt.lock_state = "LOCKED";
      pkt.visible = true;
      const double u_prog = (cycle - 18.0) / (doc_start - 18.0);
      pkt.err_x = 3.0 * (1.0 - u_prog);
      pkt.w_px = std::clamp(w_ref, 40.0, 640.0);
      pkt.conf = 0.97;
      pkt.pan_deg = std::clamp(1.5 * (1.0 - u_prog) * servo_gain, -75.0, 75.0);
      pkt.heading_err_deg = pkt.pan_deg * 0.5;
      pkt.target_heading_deg = pkt.pan_deg;
      pkt.target_dist_m = stop_dist;
      const double turn = std::clamp(8.0 * (1.0 - u_prog) * steer_gain, -40.0, 40.0);
      pkt.wheel_l = turn;
      pkt.wheel_r = -turn;
    } else if (cycle < notify_start) {
      pkt.phase = "DOCUMENT";
      pkt.lock_state = "LOCKED";
      pkt.visible = true;
      pkt.err_x = 0.0;
      pkt.w_px = std::clamp(w_ref, 40.0, 640.0);
      pkt.conf = 0.98;
      pkt.pan_deg = 0.0;
      pkt.heading_err_deg = 0.0;
      pkt.target_heading_deg = 0.0;
      pkt.target_dist_m = stop_dist;
      pkt.wheel_l = 0.0;
      pkt.wheel_r = 0.0;
      pkt.capture_count_s = static_cast<int>(cycle - doc_start) + 1;
    } else {
      pkt.phase = "NOTIFY";
      pkt.lock_state = "LOCKED";
      pkt.visible = true;
      pkt.err_x = 0.0;
      pkt.w_px = std::clamp(w_ref, 40.0, 640.0);
      pkt.conf = 0.99;
      pkt.pan_deg = 0.0;
      pkt.heading_err_deg = 0.0;
      pkt.target_heading_deg = 0.0;
      pkt.target_dist_m = stop_dist;
      pkt.wheel_l = 0.0;
      pkt.wheel_r = 0.0;
      pkt.capture_count_s = static_cast<int>(cap_hold);
    }

    pkt.motors_m4 = {pkt.wheel_l, pkt.wheel_l, pkt.wheel_r, pkt.wheel_r};
    pkt.alert = manual_alert || (pkt.phase == "NOTIFY");

    const int center_mm = (pkt.target_dist_m.has_value() && std::abs(pkt.pan_deg) < 20.0 && *pkt.target_dist_m <= 2.0)
                              ? static_cast<int>(std::clamp(*pkt.target_dist_m * 1000.0, 180.0, 2000.0))
                              : 0;
    const int left_mm = (pkt.phase == "PURSUIT" && std::sin(t * 0.7) > 0.25)
                            ? static_cast<int>(880.0 + 180.0 * std::sin(t * 1.1))
                            : 0;
    const int right_mm = (pkt.phase == "PATROL" && std::cos(t * 0.65) > 0.20)
                             ? static_cast<int>(1050.0 + 200.0 * std::cos(t * 0.9))
                             : 0;
    pkt.tof_mm = {left_mm, center_mm, right_mm};

    battery_v = std::max(11.10, battery_v - 0.00012);
    pkt.battery_v = battery_v;
    pkt.watchdog = 0;

    store_.PushPacket(std::move(pkt), core::TelemetrySource::Sim);

    t += kDt;
    const auto elapsed = std::chrono::steady_clock::now() - frame_start;
    const auto target_period = std::chrono::microseconds(33333);
    if (elapsed < target_period) {
      std::this_thread::sleep_for(target_period - elapsed);
    }
  }
}

}  // namespace sheriff::net
