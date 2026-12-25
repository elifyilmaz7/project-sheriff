#pragma once

#include "core/TelemetryStore.hpp"
#include "net/WsTelemetryClient.hpp"
#include "render3d/DigitalTwinRenderer.hpp"
#include "ui/ControlConsolePanel.hpp"
#include "ui/EventTimelinePanel.hpp"
#include "ui/TelemetryChartsPanel.hpp"
#include "imgui.h"

namespace sheriff::ui {

class DashboardLayout {
 public:
  DashboardLayout(core::TelemetryStore& store, net::WsTelemetryClient& ws_client);
  ~DashboardLayout() = default;

  void Render();

 private:
  void RenderTopBar(const core::TelemetrySnapshot& snap);
  void RenderOverviewTab(const core::TelemetrySnapshot& snap, float dt);
  void RenderChartsTab();
  void RenderBottomStatusBar(const core::TelemetrySnapshot& snap);

  core::TelemetryStore& store_;
  net::WsTelemetryClient& ws_client_;
  render3d::DigitalTwinRenderer twin_renderer_;
  TelemetryChartsPanel charts_panel_;
  ControlConsolePanel console_panel_;
  EventTimelinePanel timeline_panel_;

  float overview_split_ratio_ = 0.64f;
  float overview_twin_ratio_ = 0.45f;
  bool charts_docked_ = false;
  bool select_overview_tab_ = false;
  bool select_charts_tab_ = false;
  bool empty_key_warning_ = false;

  char ws_url_[128] = "ws://localhost:8000/ws/ui";
  char ws_key_[64]  = "";
};

}  // namespace sheriff::ui
