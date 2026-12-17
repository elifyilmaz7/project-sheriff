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
  void ResetDefaults();
  std::uint64_t NextCmdId() {
    return next_cmd_id_.fetch_add(1, std::memory_order_relaxed);
  }

  // Matches TuneParams in server/schemas.py (SPEED_LIMIT = 1.5, IMAGE_WIDTH = 640)
  float vmax_           = 0.85f;
  int w_ref_px_         = 180;
  float capture_dist_m_ = 0.60f;
  int capture_time_s_   = 3;

  bool local_strobe_test_ = false;

  std::atomic<std::uint64_t> next_cmd_id_{1};
  static inline std::atomic<float> s_active_capture_dist_m_{0.60f};
};

}  // namespace sheriff::ui
