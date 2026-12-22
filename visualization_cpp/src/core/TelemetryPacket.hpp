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
  bool visible = false;

  // Wheel drive commands and applied motor outputs in percent [-100, +100]
  double wheel_l = 0.0;
  double wheel_r = 0.0;
  std::array<double, 4> motors_m4{0.0, 0.0, 0.0, 0.0};

  // Vision tracking & camera pan servo
  double pan_deg = 0.0;
  std::optional<double> err_x = std::nullopt;
  std::optional<double> w_px = std::nullopt;
  std::optional<double> conf = std::nullopt;
  double heading_err_deg = 0.0;
  std::optional<double> target_heading_deg = std::nullopt;
  std::optional<double> target_dist_m = std::nullopt;

  // VL53L0X ToF distances [Left -35 deg, Center 0 deg, Right +35 deg] in mm (0 = clear / >2000mm)
  std::array<int, 3> tof_mm{0, 0, 0};

  // Actuators & system health
  bool alert = false;
  double battery_v = 12.45;
  int watchdog = 0;
  int capture_count_s = 0;
  std::string ack = "Ready";
};

struct FsmEvent {
  double t = 0.0;
  std::string from_phase;
  std::string to_phase;
  std::string note;
};

}  // namespace sheriff::core