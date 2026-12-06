#include "net/SimTelemetryGenerator.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>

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
    const std::string cmd = j.value("cmd", j.value("action", ""));

    std::lock_guard<std::mutex> lock(state_mutex_);
    if (cmd == "START_MISSION") {
      mission_active_ = true;
      manual_pan_override_ = false;
      pending_ack_ = "ACK: START_MISSION";
    } else if (cmd == "STOP_MISSION" || cmd == "STOP") {
      mission_active_ = false;
      pending_ack_ = "ACK: STOP_MISSION";
    } else if (cmd == "SET_PARAMS") {
      if (j.contains("u_max") && j["u_max"].is_number()) {
        u_max_ = std::clamp(j["u_max"].get<double>(), 0.10, 1.00);
      } else if (j.contains("vmax") && j["vmax"].is_number()) {
        u_max_ = std::clamp(j["vmax"].get<double>(), 0.10, 1.00);
      }
      pending_ack_ = "ACK: PARAMS UPDATED";
    } else if (cmd == "SET_GIMBAL") {
      if (j.contains("pan_deg") && j["pan_deg"].is_number()) {
        manual_pan_deg_ = std::clamp(j["pan_deg"].get<double>(), -75.0, 75.0);
        manual_pan_override_ = j.value("override", true);
      }
      pending_ack_ = "ACK: GIMBAL SET";
    } else if (cmd == "SET_ALERT") {
      manual_alert_ = (j.value("al", 0) != 0) || j.value("alert", false);
      pending_ack_ = manual_alert_ ? "ACK: STROBE ON" : "ACK: STROBE OFF";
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
    double u_max = 0.85;
    double manual_pan = 0.0;
    bool pan_override = false;
    bool manual_alert = false;
    std::string ack_copy;

    {
      std::lock_guard<std::mutex> lock(state_mutex_);
      active = mission_active_;
      u_max = u_max_;
      manual_pan = manual_pan_deg_;
      pan_override = manual_pan_override_;
      manual_alert = manual_alert_;
      ack_copy = pending_ack_;
    }

    core::TelemetryPacket pkt;
    pkt.t = t;
    pkt.seq = ++seq;
    pkt.ack = ack_copy;

    // 26-second repeating mission cycle ending in verified physical stop (u=0, dd/dt=0)
    const double cycle = std::fmod(t, 26.0);
    bool stopped_capture = false;

    if (!active) {
      pkt.phase = "STANDBY";
      pkt.lock_state = "SEARCH";
      pkt.vl_ref = 0.0;
      pkt.vr_ref = 0.0;
      pkt.pan_deg = pan_override ? manual_pan : 0.0;
      pkt.err_x = std::nullopt;
      pkt.target_dist_m = std::nullopt;
      pkt.heading_err_deg = 0.0;
      stopped_capture = true;
    } else if (cycle < 4.0) {
      pkt.phase = "PATROL";
      pkt.lock_state = "SEARCH";
      pkt.vl_ref = 0.36 * u_max;
      pkt.vr_ref = 0.42 * u_max;
      pkt.pan_deg = pan_override ? manual_pan : (42.0 * std::sin(t * 1.35));
      pkt.err_x = std::nullopt;
      pkt.target_dist_m = std::nullopt;
      pkt.heading_err_deg = 6.0 * std::sin(t * 0.7);
    } else if (cycle < 7.5) {
      pkt.phase = "ACQUIRE";
      pkt.lock_state = "KALMAN";
      const double err = 140.0 * std::exp(-(cycle - 4.0) * 0.70) * std::cos(t * 2.2);
      pkt.err_x = err;
      pkt.pan_deg = pan_override ? manual_pan : std::clamp(-err * 0.20 + 12.0 * std::sin(t * 0.8), -75.0, 75.0);
      pkt.heading_err_deg = pkt.pan_deg * 0.65;
      pkt.target_dist_m = 1.85 - (cycle - 4.0) * 0.14;
      pkt.vl_ref = std::clamp(0.62 * u_max + pkt.heading_err_deg * 0.004, -1.0, 1.0);
      pkt.vr_ref = std::clamp(0.62 * u_max - pkt.heading_err_deg * 0.004, -1.0, 1.0);
    } else if (cycle < 17.5) {
      pkt.phase = "PURSUIT";
      pkt.lock_state = "LOCKED";
      const double u_prog = (cycle - 7.5) / 10.0;
      const double err = (30.0 * std::sin(t * 1.7) + 10.0 * std::cos(t * 3.1)) * (1.0 - 0.55 * u_prog);
      pkt.err_x = err;
      pkt.pan_deg = pan_override ? manual_pan : std::clamp(22.0 * std::sin(t * 0.65) * (1.0 - 0.75 * u_prog), -75.0, 75.0);
      pkt.heading_err_deg = pkt.pan_deg * 0.60;
      pkt.target_dist_m = 1.36 - 0.82 * u_prog;
      const double base_u = std::clamp((0.88 - 0.52 * u_prog) * u_max, 0.15, 1.0);
      const double turn = std::clamp(pkt.heading_err_deg * 0.006, -0.30, 0.30);
      pkt.vl_ref = std::clamp(base_u + turn, -1.0, 1.0);
      pkt.vr_ref = std::clamp(base_u - turn, -1.0, 1.0);
    } else if (cycle < 20.0) {
      pkt.phase = "APPROACH";
      pkt.lock_state = "LOCKED";
      const double u_prog = (cycle - 17.5) / 2.5;
      pkt.err_x = 4.0 * (1.0 - u_prog);
      pkt.pan_deg = pan_override ? manual_pan : (2.5 * (1.0 - u_prog));
      pkt.heading_err_deg = pkt.pan_deg * 0.5;
      pkt.target_dist_m = 0.54 - 0.04 * u_prog;
      const double decel = 0.22 * (1.0 - u_prog) * u_max;
      pkt.vl_ref = decel;
      pkt.vr_ref = decel;
    } else {
      // Verified physical capture: SHERIFF stops (u=0) and target stays stationary (dd/dt=0)
      pkt.phase = "NOTIFY";
      pkt.lock_state = "LOCKED";
      pkt.err_x = 0.0;
      pkt.pan_deg = pan_override ? manual_pan : 0.0;
      pkt.heading_err_deg = 0.0;
      pkt.target_dist_m = 0.50;
      pkt.vl_ref = 0.0;
      pkt.vr_ref = 0.0;
      stopped_capture = true;
    }

    if (stopped_capture) {
      pkt.vl = 0.0;
      pkt.vr = 0.0;
    } else {
      pkt.vl = std::clamp(pkt.vl_ref, -1.0, 1.0);
      pkt.vr = std::clamp(pkt.vr_ref, -1.0, 1.0);
    }

    pkt.motors_m4 = {pkt.vl, pkt.vl, pkt.vr, pkt.vr};
    pkt.alert = manual_alert || (pkt.phase == "NOTIFY");

    // Realistic 3x VL53L0X ToF readings [Left -35°, Center 0°, Right +35°] (0 = clear >2000mm)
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