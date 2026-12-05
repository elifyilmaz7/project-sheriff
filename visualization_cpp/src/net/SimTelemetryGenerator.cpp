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
    const std::string cmd = j.value("cmd", "");

    std::lock_guard<std::mutex> lock(state_mutex_);
    if (cmd == "START_MISSION") {
      mission_active_ = true;
      manual_pan_override_ = false;
      pending_ack_ = "ACK: START_MISSION";
    } else if (cmd == "STOP_MISSION") {
      mission_active_ = false;
      pending_ack_ = "ACK: STOP_MISSION";
    } else if (cmd == "SET_PARAMS") {
      if (j.contains("vmax") && j["vmax"].is_number()) {
        vmax_ = std::clamp(j["vmax"].get<double>(), 0.05, 2.0);
      }
      pending_ack_ = "ACK: PARAMS UPDATED";
    } else if (cmd == "SET_GIMBAL") {
      if (j.contains("pan_deg") && j["pan_deg"].is_number()) {
        manual_pan_deg_ = std::clamp(j["pan_deg"].get<double>(), -75.0, 75.0);
        manual_pan_override_ = j.value("override", true);
      }
      pending_ack_ = "ACK: GIMBAL SET";
    }
  } catch (...) {
    // Ignore malformed local command payloads
  }
}

void SimTelemetryGenerator::RunLoop() {
  constexpr double kDt = 1.0 / 30.0;
  double t = 0.0;
  std::uint64_t seq = 0;
  double battery_v = 12.50;

  while (running_) {
    const auto frame_start = std::chrono::steady_clock::now();

    bool active = true;
    double vmax = 0.95;
    double manual_pan = 0.0;
    bool pan_override = false;
    std::string ack_copy;

    {
      std::lock_guard<std::mutex> lock(state_mutex_);
      active = mission_active_;
      vmax = vmax_;
      manual_pan = manual_pan_deg_;
      pan_override = manual_pan_override_;
      ack_copy = pending_ack_;
    }

    core::TelemetryPacket pkt;
    pkt.t = t;
    pkt.seq = ++seq;
    pkt.ack = ack_copy;

    // 28-second repeating autonomous mission cycle
    const double cycle = std::fmod(t, 28.0);
    if (!active) {
      pkt.phase = "PATROL";
      pkt.lock_state = "SEARCH";
      pkt.vl_ref = 0.0;
      pkt.vr_ref = 0.0;
      pkt.pan_deg = pan_override ? manual_pan : 0.0;
      pkt.err_x = std::nullopt;
      pkt.target_dist_m = std::nullopt;
      pkt.heading_err_deg = 0.0;
    } else if (cycle < 4.5) {
      pkt.phase = "PATROL";
      pkt.lock_state = "SEARCH";
      pkt.vl_ref = 0.38 * vmax;
      pkt.vr_ref = 0.44 * vmax;
      pkt.pan_deg = pan_override ? manual_pan : (42.0 * std::sin(t * 1.4));
      pkt.err_x = std::nullopt;
      pkt.target_dist_m = std::nullopt;
      pkt.heading_err_deg = 8.0 * std::sin(t * 0.7);
    } else if (cycle < 8.5) {
      pkt.phase = "ACQUIRE";
      pkt.lock_state = "KALMAN";
      const double err = 140.0 * std::exp(-(cycle - 4.5) * 0.65) * std::cos(t * 2.2);
      pkt.err_x = err;
      pkt.pan_deg = pan_override ? manual_pan : std::clamp(-err * 0.22 + 12.0 * std::sin(t * 0.9), -75.0, 75.0);
      pkt.heading_err_deg = pkt.pan_deg * 0.65;
      pkt.target_dist_m = 1.85 - (cycle - 4.5) * 0.14;
      pkt.vl_ref = 0.65 * vmax - pkt.heading_err_deg * 0.004;
      pkt.vr_ref = 0.65 * vmax + pkt.heading_err_deg * 0.004;
    } else if (cycle < 22.0) {
      pkt.phase = "PURSUIT";
      pkt.lock_state = "LOCKED";
      const double err = 34.0 * std::sin(t * 1.8) + 12.0 * std::cos(t * 3.7);
      pkt.err_x = err;
      pkt.pan_deg = pan_override ? manual_pan : std::clamp(22.0 * std::sin(t * 0.75) - err * 0.12, -75.0, 75.0);
      pkt.heading_err_deg = pkt.pan_deg * 0.55;
      pkt.target_dist_m = 1.15 + 0.32 * std::sin(t * 0.55);
      const double base_v = std::clamp(0.88 * vmax, 0.1, 1.4);
      const double turn = std::clamp(pkt.heading_err_deg * 0.007, -0.35, 0.35);
      pkt.vl_ref = std::max(0.0, base_v - turn);
      pkt.vr_ref = std::max(0.0, base_v + turn);
    } else {
      pkt.phase = "NOTIFY";
      pkt.lock_state = "LOCKED";
      const double err = 9.0 * std::sin(t * 2.5);
      pkt.err_x = err;
      pkt.pan_deg = pan_override ? manual_pan : (-err * 0.15);
      pkt.heading_err_deg = 1.5 * std::sin(t * 1.5);
      pkt.target_dist_m = 0.44 + 0.03 * std::sin(t * 2.0);
      pkt.vl_ref = 0.08 * std::sin(t * 3.0);
      pkt.vr_ref = -0.08 * std::sin(t * 3.0);
    }

    // Simulated wheel response with slight high-frequency encoder ripple
    const double ripple_l = 0.015 * std::sin(t * 19.0);
    const double ripple_r = 0.015 * std::cos(t * 17.0);
    pkt.vl = pkt.vl_ref * 0.97 + ripple_l;
    pkt.vr = pkt.vr_ref * 0.97 + ripple_r;

    const double norm_l = std::clamp(pkt.vl / 1.35, -1.0, 1.0);
    const double norm_r = std::clamp(pkt.vr / 1.35, -1.0, 1.0);
    pkt.motors_m4 = {norm_l, norm_l, norm_r, norm_r};

    // Simulated ToF obstacle distances (mm)
    const int center_mm = pkt.target_dist_m.has_value()
                              ? static_cast<int>(std::clamp(*pkt.target_dist_m * 1000.0, 180.0, 2000.0))
                              : 1450;
    pkt.tof_mm = {
        static_cast<int>(1250 + 260 * std::sin(t * 0.8)),
        center_mm,
        static_cast<int>(1320 + 240 * std::cos(t * 0.7))};

    battery_v = std::max(11.10, battery_v - 0.00015);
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