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
  void SendStopCommand(core::TelemetryStore& store);

  float GetCaptureDistM() const { return capture_dist_m_; }
  static float ActiveCaptureDistM() {
    return s_active_capture_dist_m_.load(std::memory_order_relaxed);
  }

 private:
  void RenderStatusSummary(const core::TelemetrySnapshot& snap);
  void SendParametersCommand(core::TelemetryStore& store);
  void SendServoOverrideCommand(core::TelemetryStore& store);
  void ResetDefaults();
  std::uint64_t NextCmdId() {
    return next_cmd_id_.fetch_add(1, std::memory_order_relaxed);
  }

  // Matches TUNE_PARAMS in server/schemas.h and control/speed_controller.h
  int w_ref_px_         = 400;
  float capture_dist_m_ = 0.60f;
  int capture_time_s_   = 3;

  // Optional SERVO_OVERRIDE controls
  bool servo_override_en_  = false;
  float servo_override_deg_ = 0.0f;

  // Local SIM-only test toggle
  bool local_strobe_test_ = false;

  std::atomic<std::uint64_t> next_cmd_id_{1};
  static inline std::atomic<float> s_active_capture_dist_m_{0.60f};
};

}  // namespace sheriff::ui
