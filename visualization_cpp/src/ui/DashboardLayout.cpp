#include "ui/DashboardLayout.hpp"
#include "ui/Theme.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>

namespace sheriff::ui {

namespace {
constexpr double kLowBatteryWarnV = 10.5;
constexpr double kLowBatteryLockoutV = 10.2;
constexpr const char* kPayloadDockCharts = "SHERIFF_DOCK_CHARTS";
constexpr const char* kPayloadUndockCharts = "SHERIFF_UNDOCK_CHARTS";

ImVec4 StatusPhaseColor(const std::string& phase) {
  if (phase == "PURSUIT" || phase == "APPROACH") return Palette::kStatusOk;
  if (phase == "ACQUIRE" || phase == "ALIGN" || phase == "DOCUMENT") return Palette::kAccentPrimary;
  if (phase == "NOTIFY") return Palette::kStatusWarn;
  if (phase == "LOST") return Palette::kStatusDanger;
  return Palette::kTextPrimary;
}
}  // namespace

DashboardLayout::DashboardLayout(core::TelemetryStore& store, net::WsTelemetryClient& ws_client)
    : store_(store), ws_client_(ws_client) {}

void DashboardLayout::Render() {
  const core::TelemetrySnapshot snap = store_.GetSnapshot();
  const float dt = ImGui::GetIO().DeltaTime;

  // Global E-Stop shortcut when no text input is focused
  if (!ImGui::GetIO().WantTextInput && ImGui::IsKeyPressed(ImGuiKey_Space, false)) {
    console_panel_.SendStopCommand(store_);
  }

  const ImGuiViewport* viewport = ImGui::GetMainViewport();
  ImGui::SetNextWindowPos(viewport->WorkPos);
  ImGui::SetNextWindowSize(viewport->WorkSize);

  constexpr ImGuiWindowFlags kHostFlags =
      ImGuiWindowFlags_NoTitleBar |
      ImGuiWindowFlags_NoCollapse |
      ImGuiWindowFlags_NoResize |
      ImGuiWindowFlags_NoMove |
      ImGuiWindowFlags_NoBringToFrontOnFocus |
      ImGuiWindowFlags_NoNavFocus |
      ImGuiWindowFlags_NoScrollbar |
      ImGuiWindowFlags_NoScrollWithMouse;

  ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
  ImGui::Begin("SheriffHostWorkspace", nullptr, kHostFlags);
  ImGui::PopStyleVar(3);

  ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0.0f, 0.0f));

  RenderTopBar(snap);

  constexpr float kStatusBarH = 36.0f;
  const float body_h = std::max(80.0f, ImGui::GetContentRegionAvail().y - kStatusBarH);

  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(8.0f, 6.0f));
  ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(7.0f, 5.0f));
  ImGui::BeginChild(
      "MainTabArea",
      ImVec2(0.0f, body_h),
      false,
      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);

  if (ImGui::BeginTabBar("MainTabs", ImGuiTabBarFlags_None)) {
    const ImGuiPayload* active_payload = ImGui::GetDragDropPayload();
    const bool dragging_charts = active_payload && active_payload->IsDataType(kPayloadDockCharts);
    const bool dragging_undock = active_payload && active_payload->IsDataType(kPayloadUndockCharts);

    const ImGuiTabItemFlags overview_flags =
        select_overview_tab_ ? ImGuiTabItemFlags_SetSelected : ImGuiTabItemFlags_None;
    const ImGuiTabItemFlags charts_flags =
        select_charts_tab_ ? ImGuiTabItemFlags_SetSelected : ImGuiTabItemFlags_None;
    select_overview_tab_ = false;
    select_charts_tab_ = false;

    // Overview tab (accepts docked Charts drop)
    if (dragging_charts) {
      ImGui::PushStyleColor(ImGuiCol_Tab, ImVec4(0.84f, 0.91f, 0.99f, 1.00f));
      ImGui::PushStyleColor(ImGuiCol_TabHovered, ImVec4(0.75f, 0.86f, 0.99f, 1.00f));
    }
    const bool overview_open = ImGui::BeginTabItem("Overview###TabOverview", nullptr, overview_flags);
    if (dragging_charts) ImGui::PopStyleColor(2);

    if (!charts_docked_ && ImGui::BeginDragDropTarget()) {
      if (ImGui::AcceptDragDropPayload(kPayloadDockCharts) != nullptr) {
        charts_docked_ = true;
        select_overview_tab_ = true;
      }
      ImGui::EndDragDropTarget();
    }
    if (overview_open) {
      RenderOverviewTab(snap, dt);
      ImGui::EndTabItem();
    }

    // Charts tab (draggable onto Overview; accepts Undock drop when docked)
    if (dragging_undock) {
      ImGui::PushStyleColor(ImGuiCol_Tab, ImVec4(0.84f, 0.91f, 0.99f, 1.00f));
      ImGui::PushStyleColor(ImGuiCol_TabHovered, ImVec4(0.75f, 0.86f, 0.99f, 1.00f));
    }
    const char* charts_label = charts_docked_ ? "Charts (Docked)###TabCharts" : "Charts###TabCharts";
    const bool charts_open = ImGui::BeginTabItem(charts_label, nullptr, charts_flags);
    if (dragging_undock) ImGui::PopStyleColor(2);

    if (!charts_docked_ && ImGui::BeginDragDropSource()) {
      int dummy = 1;
      ImGui::SetDragDropPayload(kPayloadDockCharts, &dummy, sizeof(dummy));
      ImGui::TextUnformatted("Drop onto Overview tab to dock Charts");
      ImGui::EndDragDropSource();
    }
    if (charts_docked_ && ImGui::BeginDragDropTarget()) {
      if (ImGui::AcceptDragDropPayload(kPayloadUndockCharts) != nullptr) {
        charts_docked_ = false;
        select_charts_tab_ = true;
      }
      ImGui::EndDragDropTarget();
    }
    if (charts_open) {
      RenderChartsTab();
      ImGui::EndTabItem();
    }

    if (ImGui::BeginTabItem("Events###TabEvents")) {
      timeline_panel_.Render(store_);
      ImGui::EndTabItem();
    }

    // Quick trailing toggle accessible from every tab
    const char* pin_label = charts_docked_ ? "Undock Charts" : "Pin Charts";
    if (ImGui::TabItemButton(pin_label, ImGuiTabItemFlags_Trailing | ImGuiTabItemFlags_NoTooltip)) {
      charts_docked_ = !charts_docked_;
      if (charts_docked_) {
        select_overview_tab_ = true;
      }
    }

    ImGui::EndTabBar();
  }

  ImGui::EndChild();
  ImGui::PopStyleVar(2);

  RenderBottomStatusBar(snap);

  ImGui::PopStyleVar();
  ImGui::End();
}

void DashboardLayout::RenderTopBar(const core::TelemetrySnapshot& snap) {
  constexpr float kTopBarH = 46.0f;
  ImGui::PushStyleColor(ImGuiCol_ChildBg, Palette::kBarBg);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10.0f, 6.0f));
  ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(6.0f, 4.0f));
  ImGui::BeginChild(
      "TopBar",
      ImVec2(0.0f, kTopBarH),
      true,
      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);

  const bool is_live_ws = (snap.source == core::TelemetrySource::WebSocket);

  auto mode_button = [](const char* label, bool active, float w) -> bool {
    if (active) {
      ImGui::PushStyleColor(ImGuiCol_Button, Palette::kAccentPrimary);
      ImGui::PushStyleColor(ImGuiCol_ButtonHovered, Palette::kAccentHover);
      ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.00f, 1.00f, 1.00f, 1.00f));
    }
    const bool clicked = ImGui::Button(label, ImVec2(w, 32.0f));
    if (active) ImGui::PopStyleColor(3);
    return clicked;
  };

  if (mode_button("SIM", !is_live_ws, 68.0f) && is_live_ws) {
    ws_client_.Disconnect();
    store_.SetActiveSource(core::TelemetrySource::Sim);
    empty_key_warning_ = false;
  }
  ImGui::SameLine(0.0f, 2.0f);
  if (mode_button("LIVE WS", is_live_ws, 98.0f) && !is_live_ws) {
    store_.SetActiveSource(core::TelemetrySource::WebSocket);
    if (std::strlen(ws_key_) == 0) {
      empty_key_warning_ = true;
      store_.SetConnectionState(false, "Access key required");
    } else {
      empty_key_warning_ = false;
      ws_client_.Connect(ws_url_, ws_key_);
    }
  }

  if (is_live_ws) {
    ImGui::SameLine(0.0f, 10.0f);
    ImGui::SetNextItemWidth(250.0f);
    ImGui::InputTextWithHint("##ws_url", "ws://localhost:8000/ws/ui", ws_url_, sizeof(ws_url_));

    ImGui::SameLine(0.0f, 6.0f);
    ImGui::SetNextItemWidth(135.0f);
    if (ImGui::InputTextWithHint("##ws_key", "Access Key", ws_key_, sizeof(ws_key_), ImGuiInputTextFlags_Password)) {
      if (std::strlen(ws_key_) > 0) empty_key_warning_ = false;
    }

    ImGui::SameLine(0.0f, 6.0f);
    if (ImGui::Button("Connect", ImVec2(98.0f, 32.0f))) {
      if (std::strlen(ws_key_) == 0) {
        empty_key_warning_ = true;
        store_.SetConnectionState(false, "Access key required");
      } else {
        empty_key_warning_ = false;
        ws_client_.Connect(ws_url_, ws_key_);
      }
    }

    if (empty_key_warning_) {
      ImGui::SameLine(0.0f, 10.0f);
      ImGui::TextColored(Palette::kStatusWarn, "Enter server access key (--key)");
    }
  }

  // Right-aligned link status and compact RTT (LIVE WS only)
  const char* status_text = "DISCONNECTED";
  ImVec4 status_col = Palette::kStatusWarn;
  if (snap.status == core::LinkStatus::Connected) {
    status_text = "CONNECTED";
    status_col = Palette::kStatusOk;
  } else if (snap.status == core::LinkStatus::LinkLost) {
    status_text = "LINK LOST";
    status_col = Palette::kStatusDanger;
  }

  char metrics_buf[96] = "";
  if (is_live_ws && snap.server_rtt_ms.has_value()) {
    if (snap.server_loss_rate > 0.001) {
      std::snprintf(
          metrics_buf,
          sizeof(metrics_buf),
          "RTT: %.0f ms  |  Loss: %.1f%%   ",
          *snap.server_rtt_ms,
          snap.server_loss_rate * 100.0);
    } else {
      std::snprintf(metrics_buf, sizeof(metrics_buf), "RTT: %.0f ms   ", *snap.server_rtt_ms);
    }
  }

  const float right_w = ImGui::CalcTextSize(metrics_buf).x + ImGui::CalcTextSize(status_text).x + 16.0f;
  const float target_x = ImGui::GetWindowWidth() - right_w;
  if (target_x > ImGui::GetCursorPosX() + 16.0f) {
    ImGui::SameLine(target_x);
  } else {
    ImGui::SameLine(0.0f, 16.0f);
  }

  if (metrics_buf[0] != '\0') {
    ImGui::TextColored(Palette::kTextSecondary, "%s", metrics_buf);
    ImGui::SameLine(0.0f, 0.0f);
  }
  ImGui::TextColored(status_col, "%s", status_text);

  ImGui::EndChild();
  ImGui::PopStyleVar(2);
  ImGui::PopStyleColor();
}

void DashboardLayout::RenderOverviewTab(const core::TelemetrySnapshot& snap, float dt) {
  const ImVec2 avail = ImGui::GetContentRegionAvail();
  constexpr float kSplitterW = 6.0f;
  constexpr float kMinLeftW = 320.0f;
  constexpr float kMinRightW = 300.0f;

  const float usable_w = std::max(100.0f, avail.x - kSplitterW);
  float left_w = usable_w * overview_split_ratio_;
  if (usable_w > kMinLeftW + kMinRightW) {
    left_w = std::clamp(left_w, kMinLeftW, usable_w - kMinRightW);
  } else {
    left_w = usable_w * 0.55f;
  }
  const float right_w = std::max(80.0f, usable_w - left_w);

  if (!charts_docked_) {
    // Left pane: full-height 3D view
    ImGui::PushStyleColor(ImGuiCol_ChildBg, Palette::kPanelBg);
    ImGui::BeginChild(
        "TwinPane",
        ImVec2(left_w, avail.y),
        true,
        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    twin_renderer_.SetCaptureRangeM(ControlConsolePanel::ActiveCaptureDistM());
    twin_renderer_.RenderPanel(snap, dt);
    ImGui::EndChild();
    ImGui::PopStyleColor();
  } else {
    // Left column: 3D view on top, resizable splitter, docked live charts below
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0.0f, 0.0f));
    ImGui::BeginChild(
        "OverviewLeftCol",
        ImVec2(left_w, avail.y),
        false,
        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar(2);

    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0.0f, 0.0f));

    constexpr float kSplitterH = 6.0f;
    constexpr float kMinTwinH = 180.0f;
    constexpr float kMinChartsH = 200.0f;
    const float usable_h = std::max(80.0f, avail.y - kSplitterH);
    float twin_h = usable_h * overview_twin_ratio_;
    if (usable_h > kMinTwinH + kMinChartsH) {
      twin_h = std::clamp(twin_h, kMinTwinH, usable_h - kMinChartsH);
    } else {
      twin_h = usable_h * 0.45f;
    }
    const float charts_h = std::max(80.0f, usable_h - twin_h);

    // Top-left: 3D view
    ImGui::PushStyleColor(ImGuiCol_ChildBg, Palette::kPanelBg);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(8.0f, 8.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(7.0f, 5.0f));
    ImGui::BeginChild(
        "TwinPane",
        ImVec2(left_w, twin_h),
        true,
        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    twin_renderer_.SetCaptureRangeM(ControlConsolePanel::ActiveCaptureDistM());
    twin_renderer_.RenderPanel(snap, dt);
    ImGui::EndChild();
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor();

    // Horizontal splitter between 3D view and docked charts
    const ImVec2 split_pos = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("##OverviewChartsSplitter", ImVec2(left_w, kSplitterH));
    const bool split_hovered = ImGui::IsItemHovered();
    const bool split_active = ImGui::IsItemActive();
    if (split_hovered || split_active) {
      ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
    }
    if (split_active && usable_h > kMinTwinH + kMinChartsH) {
      const float new_twin = std::clamp(twin_h + ImGui::GetIO().MouseDelta.y, kMinTwinH, usable_h - kMinChartsH);
      overview_twin_ratio_ = new_twin / usable_h;
    }
    const ImU32 split_col = ImGui::ColorConvertFloat4ToU32(
        (split_hovered || split_active) ? Palette::kAccentPrimary : Palette::kBorderSubtle);
    const float mid_y = split_pos.y + kSplitterH * 0.5f;
    ImGui::GetWindowDrawList()->AddLine(
        ImVec2(split_pos.x + left_w * 0.42f, mid_y),
        ImVec2(split_pos.x + left_w * 0.58f, mid_y),
        split_col,
        2.0f);

    // Bottom-left: docked live charts panel
    ImGui::PushStyleColor(ImGuiCol_ChildBg, Palette::kPanelBg);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(6.0f, 5.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(6.0f, 4.0f));
    ImGui::BeginChild(
        "DockedChartsPane",
        ImVec2(left_w, charts_h),
        true,
        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);

    // Drag header bar
    ImGui::PushStyleColor(ImGuiCol_ChildBg, Palette::kBarBg);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(6.0f, 4.0f));
    ImGui::BeginChild(
        "DockedChartsHeader",
        ImVec2(0.0f, 34.0f),
        false,
        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);

    ImGui::Button(":: Live Charts", ImVec2(0.0f, 26.0f));
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip("Drag onto the Charts tab to undock");
    }
    if (ImGui::BeginDragDropSource()) {
      int dummy = 1;
      ImGui::SetDragDropPayload(kPayloadUndockCharts, &dummy, sizeof(dummy));
      ImGui::TextUnformatted("Drop onto Charts tab to undock");
      ImGui::EndDragDropSource();
    }

    ImGui::SameLine();
    const float undock_w = 88.0f;
    const float undock_x = ImGui::GetWindowWidth() - undock_w - 6.0f;
    if (undock_x > ImGui::GetCursorPosX() + 8.0f) {
      ImGui::SetCursorPosX(undock_x);
    }
    if (ImGui::Button("Undock", ImVec2(undock_w, 26.0f))) {
      charts_docked_ = false;
    }

    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();

    ImGui::BeginChild("DockedChartsScroll", ImVec2(0.0f, 0.0f), false);
    charts_panel_.Render(store_, true);
    ImGui::EndChild();

    ImGui::EndChild();
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor();

    ImGui::PopStyleVar();  // ItemSpacing = (0, 0)
    ImGui::EndChild();     // OverviewLeftCol
  }

  // Draggable vertical splitter
  ImGui::SameLine(0.0f, 0.0f);
  ImGui::InvisibleButton("##OverviewSplitter", ImVec2(kSplitterW, avail.y));
  if (ImGui::IsItemHovered() || ImGui::IsItemActive()) {
    ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
  }
  if (ImGui::IsItemActive() && usable_w > kMinLeftW + kMinRightW) {
    const float new_left = std::clamp(left_w + ImGui::GetIO().MouseDelta.x, kMinLeftW, usable_w - kMinRightW);
    overview_split_ratio_ = new_left / usable_w;
  }

  // Right pane: full-height vehicle summary + mission controls + PID tuning
  ImGui::SameLine(0.0f, 0.0f);
  ImGui::PushStyleColor(ImGuiCol_ChildBg, Palette::kSubcardBg);
  ImGui::BeginChild("ControlPane", ImVec2(right_w, avail.y), true);
  console_panel_.Render(store_, snap);
  ImGui::EndChild();
  ImGui::PopStyleColor();
}

void DashboardLayout::RenderChartsTab() {
  if (charts_docked_) {
    ImGui::Spacing();
    ImGui::TextColored(Palette::kTextSecondary, "Charts is currently docked inside the Overview tab.");
    ImGui::Spacing();
    if (ImGui::Button("Return Charts Here (Undock)", ImVec2(260.0f, 34.0f))) {
      charts_docked_ = false;
    }
    return;
  }

  const ImGuiPayload* active_payload = ImGui::GetDragDropPayload();
  const bool dragging_charts = active_payload && active_payload->IsDataType(kPayloadDockCharts);

  // Compact drag / dock toolbar
  ImGui::Button(":: Drag to Overview", ImVec2(0.0f, 30.0f));
  if (ImGui::BeginDragDropSource()) {
    int dummy = 1;
    ImGui::SetDragDropPayload(kPayloadDockCharts, &dummy, sizeof(dummy));
    ImGui::TextUnformatted("Drop onto Overview tab to dock Charts");
    ImGui::EndDragDropSource();
  }
  ImGui::SameLine(0.0f, 8.0f);
  if (ImGui::Button("Dock to Overview", ImVec2(170.0f, 30.0f))) {
    charts_docked_ = true;
    select_overview_tab_ = true;
  }

  if (dragging_charts) {
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.86f, 0.92f, 0.99f, 1.00f));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.76f, 0.86f, 0.99f, 1.00f));
    ImGui::PushStyleColor(ImGuiCol_Text, Palette::kAccentPrimary);
    ImGui::Button("Release here (or on Overview tab) to dock Charts into Overview", ImVec2(-1.0f, 40.0f));
    ImGui::PopStyleColor(3);
    if (ImGui::BeginDragDropTarget()) {
      if (ImGui::AcceptDragDropPayload(kPayloadDockCharts) != nullptr) {
        charts_docked_ = true;
        select_overview_tab_ = true;
      }
      ImGui::EndDragDropTarget();
    }
  }

  ImGui::Spacing();
  ImGui::BeginChild("ChartsScroll", ImVec2(0.0f, 0.0f), false);
  charts_panel_.Render(store_, false);
  ImGui::EndChild();
}

void DashboardLayout::RenderBottomStatusBar(const core::TelemetrySnapshot& snap) {
  ImGui::PushStyleColor(ImGuiCol_ChildBg, Palette::kBarBg);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10.0f, 6.0f));
  ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(8.0f, 0.0f));
  ImGui::BeginChild(
      "BottomStatusBar",
      ImVec2(0.0f, 36.0f),
      true,
      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);

  const std::string phase = snap.latest ? snap.latest->phase : "OFFLINE";
  const double t_sec = snap.latest ? snap.latest->t : 0.0;
  const double battery_v = snap.latest ? snap.latest->battery_v : 0.0;
  const int wd = snap.latest ? snap.latest->watchdog : 0;

  ImGui::TextColored(Palette::kTextSecondary, "Phase:");
  ImGui::SameLine(0.0f, 4.0f);
  ImGui::TextColored(StatusPhaseColor(phase), "%s", phase.c_str());

  ImGui::SameLine(0.0f, 16.0f);
  ImGui::TextColored(Palette::kTextSecondary, "Time:");
  ImGui::SameLine(0.0f, 4.0f);
  ImGui::Text("%.1fs", t_sec);

  ImGui::SameLine(0.0f, 16.0f);
  ImGui::TextColored(Palette::kTextSecondary, "Rate:");
  ImGui::SameLine(0.0f, 4.0f);
  ImGui::Text("%.0f Hz", snap.measured_hz);

  ImGui::SameLine(0.0f, 16.0f);
  ImGui::TextColored(Palette::kTextSecondary, "Battery:");
  ImGui::SameLine(0.0f, 4.0f);
  ImVec4 bat_col = Palette::kTextPrimary;
  if (snap.latest) {
    if (battery_v < kLowBatteryLockoutV) {
      bat_col = Palette::kStatusDanger;
    } else if (battery_v < kLowBatteryWarnV) {
      bat_col = Palette::kStatusWarn;
    }
  }
  ImGui::TextColored(bat_col, "%.2f V", battery_v);
  if (snap.latest && battery_v < kLowBatteryWarnV) {
    ImGui::SameLine(0.0f, 4.0f);
    ImGui::TextColored(bat_col, "(LOW)");
  }

  if (wd != 0) {
    ImGui::SameLine(0.0f, 16.0f);
    ImGui::TextColored(Palette::kStatusDanger, "WATCHDOG TRIPPED");
  }

  // Plain subtle team credit on the right
  constexpr const char* kTeamCredit = "Vanguard Systems";
  const float credit_w = ImGui::CalcTextSize(kTeamCredit).x;
  const float credit_x = ImGui::GetWindowWidth() - credit_w - 12.0f;
  if (credit_x > ImGui::GetCursorPosX() + 16.0f) {
    ImGui::SameLine(credit_x);
    ImGui::TextColored(Palette::kTextSecondary, "%s", kTeamCredit);
  }

  ImGui::EndChild();
  ImGui::PopStyleVar(2);
  ImGui::PopStyleColor();
}

}  // namespace sheriff::ui
