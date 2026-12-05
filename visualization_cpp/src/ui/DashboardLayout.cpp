#include "ui/DashboardLayout.hpp"
#include "ui/Theme.hpp"
#include "imgui_internal.h"

#include <cstdio>
#include <string>

namespace sheriff::ui {

namespace {
constexpr const char* kWinTwin     = "3D Kinematic & Sensor View###PanelTwin";
constexpr const char* kWinCharts   = "Real-Time Telemetry Plots###PanelCharts";
constexpr const char* kWinConsole  = "Mission Commands & PID Tuning###PanelConsole";
constexpr const char* kWinTimeline = "FSM State & Event Log###PanelTimeline";

bool DrawViewToggleButton(const char* label, bool active, ImVec4 led_color) {
  ImGui::PushID(label);
  if (active) {
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.130f, 0.255f, 0.485f, 0.95f));
    ImGui::PushStyleColor(ImGuiCol_Border, Palette::kBorderActive);
  } else {
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.055f, 0.098f, 0.188f, 0.75f));
    ImGui::PushStyleColor(ImGuiCol_Border, Palette::kBorderSubtle);
  }

  std::string btn_text = std::string("  ") + label;
  const bool clicked = ImGui::Button(btn_text.c_str());

  const ImVec2 min_p = ImGui::GetItemRectMin();
  const ImVec2 max_p = ImGui::GetItemRectMax();
  const float cy = (min_p.y + max_p.y) * 0.5f;
  ImGui::GetWindowDrawList()->AddCircleFilled(
      ImVec2(min_p.x + 8.0f, cy),
      3.2f,
      ImGui::ColorConvertFloat4ToU32(active ? led_color : Palette::kTextSecondary));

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
  const float left_ratio = (preset == LayoutPreset::PlotsFocus) ? 0.40f : 0.52f;
  ImGuiID dock_left = 0;
  ImGuiID dock_right = 0;
  ImGui::DockBuilderSplitNode(dock_main, ImGuiDir_Left, left_ratio, &dock_left, &dock_right);

  const float right_top_ratio = (preset == LayoutPreset::PlotsFocus) ? 0.64f : 0.56f;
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

  constexpr float kStatusBarHeight = 30.0f;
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

  if (visible_twin_)     RenderTwinPanel(snap);
  if (visible_charts_)   RenderChartsPanel(snap);
  if (visible_console_)  RenderConsolePanel(snap);
  if (visible_timeline_) RenderTimelinePanel();
}

void DashboardLayout::RenderTopControlBar(const core::TelemetrySnapshot& snap) {
  ImGui::PushStyleColor(ImGuiCol_ChildBg, Palette::kBarBg);
  ImGui::BeginChild("TopControlBar", ImVec2(0.0f, 44.0f), true);

  ImGui::SetCursorPos(ImVec2(12.0f, 9.0f));

  ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.145f, 0.300f, 0.580f, 0.90f));
  ImGui::Button("S", ImVec2(26.0f, 25.0f));
  ImGui::PopStyleColor();

  ImGui::SameLine();
  ImGui::TextUnformatted("SHERIFF GCS");
  ImGui::SameLine();
  ImGui::TextColored(Palette::kTextSecondary, "| VIEWS:");

  ImGui::SameLine();
  if (DrawViewToggleButton("3D Twin", visible_twin_, GetRoleColor(PanelRole::Spatial))) {
    visible_twin_ = !visible_twin_;
  }
  ImGui::SameLine();
  if (DrawViewToggleButton("Axis Plots", visible_charts_, GetRoleColor(PanelRole::Telemetry))) {
    visible_charts_ = !visible_charts_;
  }
  ImGui::SameLine();
  if (DrawViewToggleButton("Control & PID", visible_console_, GetRoleColor(PanelRole::Control))) {
    visible_console_ = !visible_console_;
  }
  ImGui::SameLine();
  if (DrawViewToggleButton("Event Log", visible_timeline_, GetRoleColor(PanelRole::Events))) {
    visible_timeline_ = !visible_timeline_;
  }

  ImGui::SameLine();
  ImGui::TextColored(Palette::kTextSecondary, "| PRESET:");
  ImGui::SameLine();
  if (ImGui::Button("Balanced")) {
    visible_twin_ = visible_charts_ = visible_console_ = visible_timeline_ = true;
    active_preset_ = LayoutPreset::Balanced;
    needs_layout_rebuild_ = true;
  }
  ImGui::SameLine();
  if (ImGui::Button("Plots Focus")) {
    visible_twin_ = visible_charts_ = visible_console_ = visible_timeline_ = true;
    active_preset_ = LayoutPreset::PlotsFocus;
    needs_layout_rebuild_ = true;
  }

  ImGui::SameLine();
  ImGui::TextColored(Palette::kTextSecondary, "|");
  ImGui::SameLine();

  const bool is_sim = (snap.source == core::TelemetrySource::Sim);
  if (DrawViewToggleButton("SIM 30Hz", is_sim, Palette::kAccentHover)) {
    ws_client_.Disconnect();
    store_.SetActiveSource(core::TelemetrySource::Sim);
  }
  ImGui::SameLine();
  if (DrawViewToggleButton("LIVE WS", !is_sim, Palette::kAccentHover)) {
    store_.SetActiveSource(core::TelemetrySource::WebSocket);
    ws_client_.Connect(ws_url_, ws_key_);
  }

  if (!is_sim) {
    ImGui::SameLine();
    ImGui::SetNextItemWidth(165.0f);
    ImGui::InputTextWithHint("##ws_url", "ws://localhost:8000/ws/ui", ws_url_, sizeof(ws_url_));
    ImGui::SameLine();
    ImGui::SetNextItemWidth(85.0f);
    ImGui::InputTextWithHint("##ws_key", "Key", ws_key_, sizeof(ws_key_), ImGuiInputTextFlags_Password);
    ImGui::SameLine();
    if (ImGui::Button("Connect")) {
      ws_client_.Connect(ws_url_, ws_key_);
    }
  }

  ImGui::SameLine();
  ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.24f, 0.16f, 0.06f, 0.85f));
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
  ImGui::BeginChild("BottomStatusBar", ImVec2(0.0f, 30.0f), true);

  const std::string phase = snap.latest ? snap.latest->phase : "OFFLINE";
  const double t_sec = snap.latest ? snap.latest->t : 0.0;
  const std::uint64_t seq = snap.latest ? snap.latest->seq : 0;
  const double battery_v = snap.latest ? snap.latest->battery_v : 0.0;
  const int wd = snap.latest ? snap.latest->watchdog : 0;

  ImGui::SetCursorPos(ImVec2(12.0f, 6.0f));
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
    ImGui::SameLine(avail_w - text_w - 16.0f);
  } else {
    ImGui::SameLine();
  }
  ImGui::TextUnformatted(right_buf);

  ImGui::EndChild();
  ImGui::PopStyleColor();
}

void DashboardLayout::RenderTwinPanel(const core::TelemetrySnapshot& snap) {
  ImGui::Begin(kWinTwin, &visible_twin_);
  DrawPanelHeaderBanner(PanelRole::Spatial, "3D Kinematic & Sensor View", "POSE · FOV · TOF");
  if (snap.latest) {
    const auto& p = *snap.latest;
    ImGui::Text("Lock State: %s   |   Pan: %.1f deg   |   Dist: %s",
                p.lock_state.c_str(),
                p.pan_deg,
                p.target_dist_m ? std::to_string(*p.target_dist_m).substr(0, 4).c_str() : "--");
    ImGui::Text("ToF [L/C/R]: %d / %d / %d mm   |   Motors: [%.2f, %.2f, %.2f, %.2f]",
                p.tof_mm[0], p.tof_mm[1], p.tof_mm[2],
                p.motors_m4[0], p.motors_m4[1], p.motors_m4[2], p.motors_m4[3]);
  }
  ImGui::Spacing();
  ImGui::TextColored(
      Palette::kTextSecondary,
      "Phase 2 Telemetry Active — OpenGL 3D .glb renderer will attach here in Phase 5.");
  ImGui::End();
}

void DashboardLayout::RenderChartsPanel(const core::TelemetrySnapshot& snap) {
  ImGui::Begin(kWinCharts, &visible_charts_);
  DrawPanelHeaderBanner(PanelRole::Telemetry, "Real-Time Telemetry Plots", "X/Y AXIS SIGNALS");
  const auto history = store_.GetHistoryCopy();
  ImGui::Text("RingBuffer Samples: %zu / 900", history.size());
  if (snap.latest) {
    ImGui::Text("vl: %.2f m/s (ref %.2f)  |  vr: %.2f m/s (ref %.2f)",
                snap.latest->vl, snap.latest->vl_ref,
                snap.latest->vr, snap.latest->vr_ref);
  }
  ImGui::Spacing();
  ImGui::TextColored(
      Palette::kTextSecondary,
      "Phase 3 will render the 4 synchronized ImPlot charts and CSV export buttons here.");
  ImGui::End();
}

void DashboardLayout::RenderConsolePanel(const core::TelemetrySnapshot& snap) {
  ImGui::Begin(kWinConsole, &visible_console_);
  DrawPanelHeaderBanner(PanelRole::Control, "Mission Commands & PID Tuning", "ACTUATOR & GAINS");

  if (ImGui::Button("START MISSION")) {
    store_.SendCommand(R"({"cmd":"START_MISSION"})");
  }
  ImGui::SameLine();
  if (ImGui::Button("STOP MISSION")) {
    store_.SendCommand(R"({"cmd":"STOP_MISSION"})");
  }
  ImGui::SameLine();
  ImGui::TextColored(Palette::kStatusOk, "%s", snap.last_ack.c_str());

  if (!snap.connection_error.empty()) {
    ImGui::TextColored(Palette::kStatusWarn, "Link Info: %s", snap.connection_error.c_str());
  }
  ImGui::End();
}

void DashboardLayout::RenderTimelinePanel() {
  ImGui::Begin(kWinTimeline, &visible_timeline_);
  DrawPanelHeaderBanner(PanelRole::Events, "FSM State & Event Log", "PHASE HISTORY");

  const auto events = store_.GetEventsCopy();
  for (const auto& ev : events) {
    ImGui::Text("[%.2fs] %s -> %s (%s)", ev.t, ev.from_phase.c_str(), ev.to_phase.c_str(), ev.note.c_str());
  }
  ImGui::End();
}

}  // namespace sheriff::ui