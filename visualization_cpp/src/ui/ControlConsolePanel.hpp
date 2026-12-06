#pragma once

#include "core/TelemetryPacket.hpp"
#include "core/TelemetryStore.hpp"

#include <atomic>
#include <cstdint>

namespace sheriff::ui {

class ControlConsolePanel {
 public:
  ControlConsolePanel() = default;
  void Render(core::TelemetryStore& store, const core::TelemetrySnapshot& snap);

  float GetCaptureDistM() const { return capture_dist_m_; }
  static float ActiveCaptureDistM() {
    return s_active_capture_dist_m_.load(std::memory_order_relaxed);
  }

 private:
  void SendParametersCommand(core::TelemetryStore& store);
  void SendGimbalCommand(core::TelemetryStore& store);
  void ResetDefaults();
  std::uint64_t NextCmdId() {
    return next_cmd_id_.fetch_add(1, std::memory_order_relaxed);
  }

  // Matches TuneParams in server/schemas.py (SPEED_LIMIT = 1.5, IMAGE_WIDTH = 640)
  float vmax_           = 0.85f;
  int w_ref_px_         = 180;
  float capture_dist_m_ = 0.60f;
  int capture_time_s_   = 3;

  int active_pid_tab_ = 0;  // 0: servo_pid, 1: steer_pid, 2: speed_pid
  core::PidGains servo_pid_{0.45f, 0.02f, 0.08f};
  core::PidGains steer_pid_{0.60f, 0.01f, 0.12f};
  core::PidGains speed_pid_{0.80f, 0.05f, 0.04f};

  bool manual_pan_override_ = false;
  float manual_pan_deg_     = 0.0f;
  bool local_strobe_test_   = false;

  std::atomic<std::uint64_t> next_cmd_id_{1};
  static inline std::atomic<float> s_active_capture_dist_m_{0.60f};
};

}  // namespace sheriff::ui