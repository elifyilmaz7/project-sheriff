#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>

namespace sheriff::core {

enum class LinkStatus {
  Connected,
  LinkLost,
  Disconnected
};

enum class TelemetrySource {
  Sim,
  WebSocket
};

struct TelemetryPacket {
  double t = 0.0;
  std::uint64_t seq = 0;
  std::string phase = "PATROL";
  std::string lock_state = "SEARCH";

  // Open-loop proportional drive commands [-1.0, +1.0]
  double vl = 0.0;
  double vr = 0.0;
  double vl_ref = 0.0;
  double vr_ref = 0.0;
  std::array<double, 4> motors_m4{0.0, 0.0, 0.0, 0.0};

  // Vision tracking & camera pan servo
  double pan_deg = 0.0;
  std::optional<double> err_x = std::nullopt;
  double heading_err_deg = 0.0;
  std::optional<double> target_dist_m = std::nullopt;

  // VL53L0X ToF distances [Left -35°, Center 0°, Right +35°] in mm (0 = clear / >2000mm)
  std::array<int, 3> tof_mm{0, 0, 0};

  // Actuators & system health
  bool alert = false;
  double battery_v = 12.45;
  int watchdog = 0;
  std::string ack = "Ready";
};

struct FsmEvent {
  double t = 0.0;
  std::string from_phase;
  std::string to_phase;
  std::string note;
};

struct PidGains {
  float kp = 0.42f;
  float ki = 0.05f;
  float kd = 0.12f;
};

}  // namespace sheriff::core