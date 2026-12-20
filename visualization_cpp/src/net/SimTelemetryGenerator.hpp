#pragma once

#include "core/TelemetryStore.hpp"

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
  double w_ref_px_ = 400.0;
  double capture_dist_m_ = 0.60;
  double capture_time_s_ = 3.0;
  double manual_pan_deg_ = 0.0;
  bool manual_pan_override_ = false;
  bool manual_alert_ = false;
  std::string pending_ack_ = "Ready";
};

}  // namespace sheriff::net