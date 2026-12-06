#include "ui/DashboardLayout.hpp"
#include "ui/Theme.hpp"
#include "imgui_internal.h"

#include <cstdio>
#include <string>

namespace sheriff::ui {

namespace {
constexpr const char* kWinTwin     = "Ego-Centric 3D Sensor View###PanelTwin";
constexpr const char* kWinCharts   = "Telemetry Plots (10 s)###PanelCharts";
constexpr const char* kWinConsole  = "Control & PID Tuning###PanelConsole";
constexpr const char* kWinTimeline = "FSM & Event Log###PanelTimeline";

bool DrawViewToggleButton(const char* label, bool active, ImVec4 led_color) {
  ImGui::PushID(label);
  if (active) {
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.165f, 0.188f, 0.227f, 1.00f));
    ImGui::PushStyleColor(ImGuiCol_Border, Palette::kBorderActive);
  } else {
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.102f, 0.114f, 0.137f, 1.00f));
    ImGui::PushStyleColor(ImGuiCol_Border, Palette::kBorderSubtle);
  }

  std::string btn_text = std::string("  ") + label;
  const bool clicked = ImGui::Button(btn_text.c_str());

  const ImVec2 min_p = ImGui::GetItemRectMin();
  const ImVec2 max_p = ImGui::GetItemRectMax();
  const float cy = (min_p.y + max_p.y) * 0.5f;
  ImGui::GetWindowDrawList()->AddCircleFilled(
      ImVec2(min_p.x + 7.5f, cy),
      2.8f,
      ImGui::ColorConvertFloat4ToU32(active ? led_color : ImVec4(0.35f, 0.38f, 0.44f, 1.0f)));

  ImGui::PopStyleColor(2);
  ImGui::PopID();
  return clicked;
}
}  // namespace

DashboardLayout::DashboardLayout(core::TelemetryStore& store, net::WsTelemetryClient& ws_client)
    : store_(store), ws_client_(ws_client) {}

void DashboardLayout::BuildDockLayout(ImGuiID dockspace_id, ImVec2 dock_size, LayoutPreset preset) {
  ImGui::DockBuilderRemoveNode(dockspace_id);
  ImGui::DockBuilderAddNode(dockspace_id, ImGuiDockNodeFlags_DockSpace);
  ImGui::DockBuilderSetNodeSize(dockspace_id, dock_size);

  ImGuiID dock_main = dockspace_id;
  const float left_ratio = (preset == LayoutPreset::PlotsFocus) ? 0.38f : 0.50f;
  ImGuiID dock_left = 0;
  ImGuiID dock_right = 0;
  ImGui::DockBuilderSplitNode(dock_main, ImGuiDir_Left, left_ratio, &dock_left, &dock_right);

  const float right_top_ratio = (preset == LayoutPreset::PlotsFocus) ? 0.68f : 0.58f;
  ImGuiID dock_right_top = 0;
  ImGuiID dock_right_bottom = 0;
  ImGui::DockBuilderSplitNode(dock_right, ImGuiDir_Up, right_top_ratio, &dock_right_top, &dock_right_bottom);

  ImGuiID dock_bottom_left = 0;
  ImGuiID dock_bottom_right = 0;
  ImGui::DockBuilderSplitNode(dock_right_bottom, ImGuiDir_Left, 0.56f, &dock_bottom_left, &dock_bottom_right);

  ImGui::DockBuilderDockWindow(kWinTwin, dock_left);
  ImGui::DockBuilderDockWindow(kWinCharts, dock_right_top);
  ImGui::DockBuilderDockWindow(kWinConsole, dock_bottom_left);
  ImGui::DockBuilderDockWindow(kWinTimeline, dock_bottom_right);
  ImGui::DockBuilderFinish(dockspace_id);
}

void DashboardLayout::Render() {
  const core::TelemetrySnapshot snap = store_.GetSnapshot();
  const float dt = ImGui::GetIO().DeltaTime;

  const ImGuiViewport* viewport = ImGui::GetMainViewport();
  ImGui::SetNextWindowPos(viewport->WorkPos);
  ImGui::SetNextWindowSize(viewport->WorkSize);
  ImGui::SetNextWindowViewport(viewport->ID);

  constexpr ImGuiWindowFlags kHostFlags =
      ImGuiWindowFlags_NoDocking |
      ImGuiWindowFlags_NoTitleBar |
      ImGuiWindowFlags_NoCollapse |
      ImGuiWindowFlags_NoResize |
      ImGuiWindowFlags_NoMove |
      ImGuiWindowFlags_NoBringToFrontOnFocus |
      ImGuiWindowFlags_NoNavFocus |
      ImGuiWindowFlags_NoBackground;

  ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
  ImGui::Begin("SheriffHostWorkspace", nullptr, kHostFlags);
  ImGui::PopStyleVar(3);

  RenderTopControlBar(snap);

  constexpr float kStatusBarHeight = 28.0f;
  const float dock_height = ImGui::GetContentRegionAvail().y - kStatusBarHeight;
  const ImVec2 dock_size(ImGui::GetContentRegionAvail().x, dock_height > 40.0f ? dock_height : 40.0f);

  const ImGuiID dockspace_id = ImGui::GetID("SheriffMainDockSpace");
  if (needs_layout_rebuild_) {
    BuildDockLayout(dockspace_id, dock_size, active_preset_);
    needs_layout_rebuild_ = false;
  }

  ImGui::DockSpace(dockspace_id, dock_size, ImGuiDockNodeFlags_PassthruCentralNode);

  RenderBottomStatusBar(snap);
  ImGui::End();

  if (visible_twin_)     RenderTwinPanel(snap, dt);
  if (visible_charts_)   RenderChartsPanel();
  if (visible_console_)  RenderConsolePanel(snap);
  if (visible_timeline_) RenderTimelinePanel();
}

void DashboardLayout::RenderTopControlBar(const core::TelemetrySnapshot& snap) {
  ImGui::PushStyleColor(ImGuiCol_ChildBg, Palette::kBarBg);
  ImGui::BeginChild("TopControlBar", ImVec2(0.0f, 40.0f), true);

  ImGui::SetCursorPos(ImVec2(10.0f, 8.0f));
  ImGui::TextUnformatted("SHERIFF GCS");
  ImGui::SameLine();
  ImGui::TextColored(Palette::kTextSecondary, "|");

  ImGui::SameLine();
  if (DrawViewToggleButton("3D View", visible_twin_, GetRoleColor(PanelRole::Spatial))) {
    visible_twin_ = !visible_twin_;
  }
  ImGui::SameLine();
  if (DrawViewToggleButton("Plots", visible_charts_, GetRoleColor(PanelRole::Telemetry))) {
    visible_charts_ = !visible_charts_;
  }
  ImGui::SameLine();
  if (DrawViewToggleButton("Control", visible_console_, GetRoleColor(PanelRole::Control))) {
    visible_console_ = !visible_console_;
  }
  ImGui::SameLine();
  if (DrawViewToggleButton("Events", visible_timeline_, GetRoleColor(PanelRole::Events))) {
    visible_timeline_ = !visible_timeline_;
  }

  ImGui::SameLine();
  ImGui::TextColored(Palette::kTextSecondary, "|");
  ImGui::SameLine();
  if (ImGui::Button("Default")) {
    visible_twin_ = visible_charts_ = visible_console_ = visible_timeline_ = true;
    active_preset_ = LayoutPreset::Balanced;
    needs_layout_rebuild_ = true;
  }
  ImGui::SameLine();
  if (ImGui::Button("Plots")) {
    visible_twin_ = visible_charts_ = visible_console_ = visible_timeline_ = true;
    active_preset_ = LayoutPreset::PlotsFocus;
    needs_layout_rebuild_ = true;
  }

  ImGui::SameLine();
  ImGui::TextColored(Palette::kTextSecondary, "|");
  ImGui::SameLine();

  const bool is_sim = (snap.source == core::TelemetrySource::Sim);
  if (DrawViewToggleButton("SIM 30Hz", is_sim, Palette::kStatusOk)) {
    ws_client_.Disconnect();
    store_.SetActiveSource(core::TelemetrySource::Sim);
  }
  ImGui::SameLine();
  if (DrawViewToggleButton("LIVE WS", !is_sim, Palette::kStatusOk)) {
    store_.SetActiveSource(core::TelemetrySource::WebSocket);
    ws_client_.Connect(ws_url_, ws_key_);
  }

  if (!is_sim) {
    ImGui::SameLine();
    ImGui::SetNextItemWidth(160.0f);
    ImGui::InputTextWithHint("##ws_url", "ws://localhost:8000/ws/ui", ws_url_, sizeof(ws_url_));
    ImGui::SameLine();
    ImGui::SetNextItemWidth(80.0f);
    ImGui::InputTextWithHint("##ws_key", "Key", ws_key_, sizeof(ws_key_), ImGuiInputTextFlags_Password);
    ImGui::SameLine();
    if (ImGui::Button("Connect")) {
      ws_client_.Connect(ws_url_, ws_key_);
    }
  }

  ImGui::SameLine();
  ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.20f, 0.15f, 0.08f, 1.00f));
  ImGui::PushStyleColor(ImGuiCol_Text, Palette::kStatusWarn);
  if (ImGui::Button(snap.drop_remaining_s > 0.0f ? "DROPPING..." : "TEST LINK DROP")) {
    store_.TriggerLinkDrop(10.0f);
  }
  ImGui::PopStyleColor(2);

  ImGui::SameLine();
  if (snap.status == core::LinkStatus::Connected) {
    ImGui::TextColored(Palette::kStatusOk, "CONNECTED");
  } else if (snap.status == core::LinkStatus::LinkLost) {
    ImGui::TextColored(Palette::kStatusDanger, "LINK_LOST");
  } else {
    ImGui::TextColored(Palette::kStatusWarn, "DISCONNECTED");
  }

  ImGui::EndChild();
  ImGui::PopStyleColor();
}

void DashboardLayout::RenderBottomStatusBar(const core::TelemetrySnapshot& snap) {
  ImGui::PushStyleColor(ImGuiCol_ChildBg, Palette::kBarBg);
  ImGui::BeginChild("BottomStatusBar", ImVec2(0.0f, 28.0f), true);

  const std::string phase = snap.latest ? snap.latest->phase : "OFFLINE";
  const double t_sec = snap.latest ? snap.latest->t : 0.0;
  const std::uint64_t seq = snap.latest ? snap.latest->seq : 0;
  const double battery_v = snap.latest ? snap.latest->battery_v : 0.0;
  const int wd = snap.latest ? snap.latest->watchdog : 0;

  ImGui::SetCursorPos(ImVec2(10.0f, 5.0f));
  ImGui::TextColored(Palette::kTextSecondary, "PHASE:");
  ImGui::SameLine();
  ImGui::TextColored(Palette::kStatusOk, "%s", phase.c_str());

  ImGui::SameLine();
  ImGui::TextColored(Palette::kTextSecondary, "  TIME:");
  ImGui::SameLine();
  ImGui::Text("%.2fs", t_sec);

  ImGui::SameLine();
  ImGui::TextColored(Palette::kTextSecondary, "  SEQ:");
  ImGui::SameLine();
  ImGui::Text("#%llu", static_cast<unsigned long long>(seq));

  ImGui::SameLine();
  ImGui::TextColored(Palette::kTextSecondary, "  SOURCE:");
  ImGui::SameLine();
  ImGui::Text("%s", snap.source == core::TelemetrySource::Sim ? "SIM" : "WS");

  char right_buf[128];
  std::snprintf(
      right_buf,
      sizeof(right_buf),
      "BATTERY: %.2fV   WATCHDOG: %s   RATE: %.1f Hz",
      battery_v,
      wd != 0 ? "TRIPPED (1)" : "OK (0)",
      snap.measured_hz);

  const float text_w = ImGui::CalcTextSize(right_buf).x;
  const float avail_w = ImGui::GetWindowWidth();
  if (avail_w > text_w + 360.0f) {
    ImGui::SameLine(avail_w - text_w - 14.0f);
  } else {
    ImGui::SameLine();
  }
  ImGui::TextUnformatted(right_buf);

  ImGui::EndChild();
  ImGui::PopStyleColor();
}

void DashboardLayout::RenderTwinPanel(const core::TelemetrySnapshot& snap, float dt) {
  ImGui::Begin(kWinTwin, &visible_twin_);
  DrawPanelHeaderBanner(PanelRole::Spatial, "Ego-Centric 3D Sensor View", "");
  twin_renderer_.RenderPanel(snap, dt);
  ImGui::End();
}

void DashboardLayout::RenderChartsPanel() {
  ImGui::Begin(kWinCharts, &visible_charts_);
  DrawPanelHeaderBanner(PanelRole::Telemetry, "Telemetry Signals (10 s Window)", "");
  charts_panel_.Render(store_);
  ImGui::End();
}

void DashboardLayout::RenderConsolePanel(const core::TelemetrySnapshot& snap) {
  ImGui::Begin(kWinConsole, &visible_console_);
  DrawPanelHeaderBanner(PanelRole::Control, "Control & PID Tuning", "");
  console_panel_.Render(store_, snap);
  ImGui::End();
}

void DashboardLayout::RenderTimelinePanel() {
  ImGui::Begin(kWinTimeline, &visible_timeline_);
  DrawPanelHeaderBanner(PanelRole::Events, "Mission FSM & Event Log", "");
  timeline_panel_.Render(store_);
  ImGui::End();
}

}  // namespace sheriff::ui