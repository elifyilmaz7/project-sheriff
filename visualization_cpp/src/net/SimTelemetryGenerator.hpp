#pragma once

#include "core/TelemetryStore.hpp"

#include <array>
#include <atomic>
#include <mutex>
#include <string>
#include <thread>

namespace sheriff::net {

class SimTelemetryGenerator {
 public:
  explicit SimTelemetryGenerator(core::TelemetryStore& store);
  ~SimTelemetryGenerator();

  void Start();
  void Stop();
  void HandleCommandJson(const std::string& json_payload);

 private:
  void RunLoop();

  core::TelemetryStore& store_;
  std::atomic<bool> running_{false};
  std::thread worker_;

  std::mutex state_mutex_;
  bool mission_active_ = true;
  std::array<double, 3> servo_pid_ = {0.45, 0.02, 0.08};
  std::array<double, 3> steer_pid_ = {0.60, 0.01, 0.12};
  std::array<double, 3> speed_pid_ = {0.80, 0.05, 0.04};
  double w_ref_px_ = 400.0;
  double capture_dist_m_ = 0.60;
  double capture_time_s_ = 3.0;
  bool manual_alert_ = false;
  std::string pending_ack_ = "Ready";
};

}  // namespace sheriff::net
