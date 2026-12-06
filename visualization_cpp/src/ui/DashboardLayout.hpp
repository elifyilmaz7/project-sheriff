#pragma once

#include "core/TelemetryStore.hpp"
#include "net/WsTelemetryClient.hpp"
#include "render3d/DigitalTwinRenderer.hpp"
#include "ui/ControlConsolePanel.hpp"
#include "ui/EventTimelinePanel.hpp"
#include "ui/TelemetryChartsPanel.hpp"
#include "imgui.h"

namespace sheriff::ui {

enum class LayoutPreset {
  Balanced,
  PlotsFocus
};

class DashboardLayout {
 public:
  DashboardLayout(core::TelemetryStore& store, net::WsTelemetryClient& ws_client);
  void Render();

 private:
  void BuildDockLayout(ImGuiID dockspace_id, ImVec2 dock_size, LayoutPreset preset);
  void RenderTopControlBar(const core::TelemetrySnapshot& snap);
  void RenderBottomStatusBar(const core::TelemetrySnapshot& snap);

  void RenderTwinPanel(const core::TelemetrySnapshot& snap, float dt);
  void RenderChartsPanel();
  void RenderConsolePanel(const core::TelemetrySnapshot& snap);
  void RenderTimelinePanel();

  core::TelemetryStore& store_;
  net::WsTelemetryClient& ws_client_;
  render3d::DigitalTwinRenderer twin_renderer_;
  TelemetryChartsPanel charts_panel_;
  ControlConsolePanel console_panel_;
  EventTimelinePanel timeline_panel_;

  bool visible_twin_     = true;
  bool visible_charts_   = true;
  bool visible_console_  = true;
  bool visible_timeline_ = true;

  bool needs_layout_rebuild_ = true;
  LayoutPreset active_preset_ = LayoutPreset::Balanced;

  char ws_url_[128] = "ws://localhost:8000/ws/ui";
  char ws_key_[64]  = "";
};

}  // namespace sheriff::ui