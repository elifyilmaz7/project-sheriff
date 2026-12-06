#pragma once

#include "core/TelemetryPacket.hpp"
#include "core/TelemetryStore.hpp"

namespace sheriff::ui {

class ControlConsolePanel {
 public:
  ControlConsolePanel() = default;
  void Render(core::TelemetryStore& store, const core::TelemetrySnapshot& snap);

 private:
  void SendParametersCommand(core::TelemetryStore& store) const;
  void SendGimbalCommand(core::TelemetryStore& store) const;
  void SendAlertCommand(core::TelemetryStore& store) const;
  void ResetDefaults();

  float u_max_          = 0.85f;
  int w_ref_px_         = 180;
  float capture_dist_m_ = 0.60f;
  int capture_time_s_   = 3;

  core::PidGains pid_{};

  bool manual_pan_override_ = false;
  float manual_pan_deg_     = 0.0f;
  bool manual_alert_        = false;
};

}  // namespace sheriff::ui