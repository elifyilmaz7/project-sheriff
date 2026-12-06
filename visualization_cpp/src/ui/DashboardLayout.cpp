#include "ui/DashboardLayout.hpp"
#include "ui/Theme.hpp"
#include "imgui_internal.h"
#include <GLFW/glfw3.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

namespace sheriff::ui {

namespace {
constexpr const char* kWinTwin     = "Ego-Centric 3D Sensor View###PanelTwin";
constexpr const char* kWinCharts   = "Telemetry Plots (10 s)###PanelCharts";
constexpr const char* kWinConsole  = "Control & PID Tuning###PanelConsole";
constexpr const char* kWinTimeline = "FSM & Event Log###PanelTimeline";

void DrawAppearanceMenuItem(const char* label, bool* visible, ImVec4 led_color) {
  ImGui::PushID(label);
  const float row_h = 24.0f;
  const float avail_w = ImGui::GetContentRegionAvail().x;
  if (ImGui::InvisibleButton("##item", ImVec2(avail_w, row_h))) {
    *visible = !(*visible);
  }
  const ImVec2 rmin = ImGui::GetItemRectMin();
  const ImVec2 rmax = ImGui::GetItemRectMax();
  const float cy = (rmin.y + rmax.y) * 0.5f;
  ImDrawList* dl = ImGui::GetWindowDrawList();

  if (ImGui::IsItemHovered()) {
    dl->AddRectFilled(rmin, rmax, IM_COL32(42, 50, 64, 190), 4.0f);
  }

  dl->AddCircleFilled(
      ImVec2(rmin.x + 10.0f, cy),
      3.5f,
      ImGui::ColorConvertFloat4ToU32(*visible ? led_color : ImVec4(0.32f, 0.35f, 0.42f, 1.0f)));

  dl->AddText(
      ImVec2(rmin.x + 22.0f, cy - ImGui::GetFontSize() * 0.5f),
      ImGui::ColorConvertFloat4ToU32(*visible ? Palette::kTextPrimary : Palette::kTextSecondary),
      label);

  const char* state_txt = *visible ? "ON" : "OFF";
  const ImVec2 st_sz = ImGui::CalcTextSize(state_txt);
  dl->AddText(
      ImVec2(rmax.x - st_sz.x - 8.0f, cy - st_sz.y * 0.5f),
      ImGui::ColorConvertFloat4ToU32(*visible ? Palette::kStatusOk : Palette::kTextSecondary),
      state_txt);

  ImGui::PopID();
}

bool DrawSourceToggleSwitch(bool is_live_ws, float& anim_t, float dt) {
  const float target = is_live_ws ? 1.0f : 0.0f;
  const float blend = std::clamp(dt * 14.0f, 0.0f, 1.0f);
  anim_t += (target - anim_t) * blend;

  const char* left_lbl = "SIM 30Hz";
  const char* right_lbl = "LIVE WS";
  const ImVec2 left_sz = ImGui::CalcTextSize(left_lbl);
  const ImVec2 right_sz = ImGui::CalcTextSize(right_lbl);

  constexpr float kPillW = 42.0f;
  constexpr float kPillH = 20.0f;
  constexpr float kGap = 7.0f;
  const float total_w = left_sz.x + kGap + kPillW + kGap + right_sz.x + 8.0f;
  const float total_h = 24.0f;

  const ImVec2 p0 = ImGui::GetCursorScreenPos();
  const bool clicked = ImGui::InvisibleButton("##SourceModeSwitch", ImVec2(total_w, total_h));
  const bool hovered = ImGui::IsItemHovered();

  ImDrawList* dl = ImGui::GetWindowDrawList();
  const float cy = p0.y + total_h * 0.5f;

  const ImVec4 left_col = !is_live_ws ? Palette::kStatusOk : Palette::kTextSecondary;
  const ImVec4 right_col = is_live_ws ? ImVec4(0.38f, 0.68f, 1.00f, 1.00f) : Palette::kTextSecondary;

  dl->AddText(ImVec2(p0.x + 4.0f, cy - left_sz.y * 0.5f), ImGui::ColorConvertFloat4ToU32(left_col), left_lbl);

  const float pill_x0 = p0.x + 4.0f + left_sz.x + kGap;
  const float pill_y0 = cy - kPillH * 0.5f;
  const float pill_x1 = pill_x0 + kPillW;
  const float pill_y1 = pill_y0 + kPillH;

  // Interpolate track color between emerald (SIM) and cobalt blue (LIVE WS)
  const ImVec4 track_col(
      0.11f + (0.15f - 0.11f) * anim_t + (hovered ? 0.04f : 0.0f),
      0.42f + (0.36f - 0.42f) * anim_t + (hovered ? 0.04f : 0.0f),
      0.30f + (0.76f - 0.30f) * anim_t + (hovered ? 0.04f : 0.0f),
      1.00f);

  dl->AddRectFilled(ImVec2(pill_x0, pill_y0), ImVec2(pill_x1, pill_y1), ImGui::ColorConvertFloat4ToU32(track_col), kPillH * 0.5f);
  dl->AddRect(
      ImVec2(pill_x0, pill_y0),
      ImVec2(pill_x1, pill_y1),
      ImGui::ColorConvertFloat4ToU32(hovered ? Palette::kBorderActive : Palette::kBorderSubtle),
      kPillH * 0.5f);

  const float knob_r = 7.0f;
  const float knob_x = (pill_x0 + 10.0f) + anim_t * (kPillW - 20.0f);
  dl->AddCircleFilled(ImVec2(knob_x, cy), knob_r, IM_COL32(242, 246, 252, 255));

  const float right_x0 = pill_x1 + kGap;
  dl->AddText(ImVec2(right_x0, cy - right_sz.y * 0.5f), ImGui::ColorConvertFloat4ToU32(right_col), right_lbl);

  return clicked;
}

bool DrawWindowCaptionButton(const char* id, int icon_type, bool is_maximized, bool is_close) {
  constexpr float kBtnW = 38.0f;
  constexpr float kBtnH = 36.0f;
  const ImVec2 p0 = ImGui::GetCursorScreenPos();
  const bool clicked = ImGui::InvisibleButton(id, ImVec2(kBtnW, kBtnH));
  const bool hovered = ImGui::IsItemHovered();
  const bool held = ImGui::IsItemActive();

  ImDrawList* dl = ImGui::GetWindowDrawList();
  if (hovered || held) {
    ImU32 bg = is_close
                   ? (held ? IM_COL32(165, 32, 42, 255) : IM_COL32(204, 42, 54, 245))
                   : (held ? IM_COL32(52, 60, 74, 255) : IM_COL32(40, 46, 58, 235));
    dl->AddRectFilled(p0, ImVec2(p0.x + kBtnW, p0.y + kBtnH), bg);
  }

  const ImU32 fg = (is_close && hovered) ? IM_COL32(255, 255, 255, 255) : IM_COL32(205, 214, 228, 255);
  const float cx = p0.x + kBtnW * 0.5f;
  const float cy = p0.y + kBtnH * 0.5f;

  if (icon_type == 0) {
    // Minimize dash
    dl->AddLine(ImVec2(cx - 5.5f, cy), ImVec2(cx + 5.5f, cy), fg, 1.3f);
  } else if (icon_type == 1) {
    // Maximize / Restore square(s)
    if (!is_maximized) {
      dl->AddRect(ImVec2(cx - 5.0f, cy - 5.0f), ImVec2(cx + 5.0f, cy + 5.0f), fg, 0.0f, 0, 1.2f);
    } else {
      dl->AddRect(ImVec2(cx - 3.0f, cy - 5.5f), ImVec2(cx + 5.5f, cy + 3.0f), fg, 0.0f, 0, 1.1f);
      dl->AddRectFilled(ImVec2(cx - 5.5f, cy - 3.0f), ImVec2(cx + 3.0f, cy + 5.5f), IM_COL32(22, 26, 34, 255));
      dl->AddRect(ImVec2(cx - 5.5f, cy - 3.0f), ImVec2(cx + 3.0f, cy + 5.5f), fg, 0.0f, 0, 1.1f);
    }
  } else {
    // Close X
    dl->AddLine(ImVec2(cx - 5.0f, cy - 5.0f), ImVec2(cx + 5.0f, cy + 5.0f), fg, 1.3f);
    dl->AddLine(ImVec2(cx + 5.0f, cy - 5.0f), ImVec2(cx - 5.0f, cy + 5.0f), fg, 1.3f);
  }

  return clicked;
}
}  // namespace

DashboardLayout::DashboardLayout(GLFWwindow* window, core::TelemetryStore& store, net::WsTelemetryClient& ws_client)
    : window_(window), store_(store), ws_client_(ws_client) {}

void DashboardLayout::BuildDockLayout(ImGuiID dockspace_id, ImVec2 dock_size, LayoutPreset preset) {
  ImGui::DockBuilderRemoveNode(dockspace_id);
  ImGui::DockBuilderAddNode(dockspace_id, ImGuiDockNodeFlags_DockSpace);
  ImGui::DockBuilderSetNodeSize(dockspace_id, dock_size);

  // 3-Column Layout matching reference sketch:
  // [ Left: Digital Twin (full height) | Middle: Plots (full height) | Right Top: Tuning / Right Bottom: Event Log ]
  ImGuiID dock_main = dockspace_id;
  const float left_ratio = (preset == LayoutPreset::PlotsFocus) ? 0.30f : 0.42f;
  ImGuiID dock_left = 0;
  ImGuiID dock_mid_right = 0;
  ImGui::DockBuilderSplitNode(dock_main, ImGuiDir_Left, left_ratio, &dock_left, &dock_mid_right);

  const float mid_ratio = (preset == LayoutPreset::PlotsFocus) ? 0.64f : 0.55f;
  ImGuiID dock_middle = 0;
  ImGuiID dock_right = 0;
  ImGui::DockBuilderSplitNode(dock_mid_right, ImGuiDir_Left, mid_ratio, &dock_middle, &dock_right);

  ImGuiID dock_right_top = 0;
  ImGuiID dock_right_bottom = 0;
  ImGui::DockBuilderSplitNode(dock_right, ImGuiDir_Up, 0.56f, &dock_right_top, &dock_right_bottom);

  ImGui::DockBuilderDockWindow(kWinTwin, dock_left);
  ImGui::DockBuilderDockWindow(kWinCharts, dock_middle);
  ImGui::DockBuilderDockWindow(kWinConsole, dock_right_top);
  ImGui::DockBuilderDockWindow(kWinTimeline, dock_right_bottom);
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
      ImGuiWindowFlags_NoBackground |
      ImGuiWindowFlags_NoScrollbar |
      ImGuiWindowFlags_NoScrollWithMouse;

  ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
  ImGui::Begin("SheriffHostWorkspace", nullptr, kHostFlags);
  ImGui::PopStyleVar(3);

  // Üst bar, DockSpace ve alt durum çubuğunu 0 px dikey boşlukla tam pencere boyuna oturt
  ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0.0f, 0.0f));

  RenderTopTitleControlBar(snap);

  constexpr float kStatusBarHeight = 28.0f;
  const float dock_height = std::max(40.0f, ImGui::GetContentRegionAvail().y - kStatusBarHeight);
  const ImVec2 dock_size(ImGui::GetContentRegionAvail().x, dock_height);

  const ImGuiID dockspace_id = ImGui::GetID("SheriffMainDockSpace");
  const bool dock_resized =
      (std::abs(dock_size.x - last_dock_size_.x) > 1.0f) ||
      (std::abs(dock_size.y - last_dock_size_.y) > 1.0f);

  if (needs_layout_rebuild_ || startup_layout_frames_ > 0 || dock_resized) {
    BuildDockLayout(dockspace_id, dock_size, active_preset_);
    last_dock_size_ = dock_size;
    needs_layout_rebuild_ = false;
    if (startup_layout_frames_ > 0) {
      --startup_layout_frames_;
    }
  }

  ImGui::DockSpace(dockspace_id, dock_size, ImGuiDockNodeFlags_PassthruCentralNode);

  RenderBottomStatusBar(snap);

  ImGui::PopStyleVar();
  ImGui::End();

  if (visible_twin_)     RenderTwinPanel(snap, dt);
  if (visible_charts_)   RenderChartsPanel();
  if (visible_console_)  RenderConsolePanel(snap);
  if (visible_timeline_) RenderTimelinePanel();
}

void DashboardLayout::RenderTopTitleControlBar(const core::TelemetrySnapshot& snap) {
  constexpr float kTopBarH = 38.0f;
  ImGui::PushStyleColor(ImGuiCol_ChildBg, Palette::kBarBg);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
  ImGui::BeginChild("TopTitleControlBar", ImVec2(0.0f, kTopBarH), true, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
  ImGui::PopStyleVar();

  const float bar_w = ImGui::GetWindowWidth();
  ImDrawList* dl = ImGui::GetWindowDrawList();
  const ImVec2 bar_p0 = ImGui::GetWindowPos();

  // Brand emblem + title
  dl->AddRectFilled(
      ImVec2(bar_p0.x + 10.0f, bar_p0.y + 11.0f),
      ImVec2(bar_p0.x + 24.0f, bar_p0.y + 25.0f),
      ImGui::ColorConvertFloat4ToU32(Palette::kAccentPrimary),
      3.0f);
  dl->AddRectFilled(
      ImVec2(bar_p0.x + 17.0f, bar_p0.y + 11.0f),
      ImVec2(bar_p0.x + 24.0f, bar_p0.y + 25.0f),
      ImGui::ColorConvertFloat4ToU32(Palette::kStatusOk),
      2.0f);

  ImGui::SetCursorPos(ImVec2(32.0f, 10.0f));
  ImGui::TextUnformatted("SHERIFF // GCS");

  ImGui::SameLine(0.0f, 12.0f);
  ImGui::SetCursorPosY(7.0f);

  // Appearance Menu Button (Houses 3D View, Plots, Control, Events, Balanced, Plots Focus)
  ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.145f, 0.168f, 0.210f, 1.00f));
  ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.195f, 0.225f, 0.280f, 1.00f));
  if (ImGui::Button("Appearance  v", ImVec2(106.0f, 24.0f))) {
    ImGui::OpenPopup("AppearanceMenuPopup");
  }
  ImGui::PopStyleColor(2);

  ImGui::SetNextWindowPos(ImVec2(bar_p0.x + 136.0f, bar_p0.y + kTopBarH));
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(8.0f, 8.0f));
  ImGui::PushStyleColor(ImGuiCol_PopupBg, ImVec4(0.085f, 0.098f, 0.122f, 0.98f));
  if (ImGui::BeginPopup("AppearanceMenuPopup")) {
    ImGui::TextColored(Palette::kTextSecondary, "PANELS");
    ImGui::Spacing();
    DrawAppearanceMenuItem("3D View", &visible_twin_, GetRoleColor(PanelRole::Spatial));
    DrawAppearanceMenuItem("Plots", &visible_charts_, GetRoleColor(PanelRole::Telemetry));
    DrawAppearanceMenuItem("Control", &visible_console_, GetRoleColor(PanelRole::Control));
    DrawAppearanceMenuItem("Events", &visible_timeline_, GetRoleColor(PanelRole::Events));

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();

    ImGui::TextColored(Palette::kTextSecondary, "LAYOUT PRESET");
    ImGui::Spacing();
    if (ImGui::Selectable("  Balanced (3-Column)", active_preset_ == LayoutPreset::Balanced, 0, ImVec2(185.0f, 22.0f))) {
      visible_twin_ = visible_charts_ = visible_console_ = visible_timeline_ = true;
      active_preset_ = LayoutPreset::Balanced;
      needs_layout_rebuild_ = true;
    }
    if (ImGui::Selectable("  Plots Focus", active_preset_ == LayoutPreset::PlotsFocus, 0, ImVec2(185.0f, 22.0f))) {
      visible_twin_ = visible_charts_ = visible_console_ = visible_timeline_ = true;
      active_preset_ = LayoutPreset::PlotsFocus;
      needs_layout_rebuild_ = true;
    }
    ImGui::EndPopup();
  }
  ImGui::PopStyleColor();
  ImGui::PopStyleVar();

  ImGui::SameLine(0.0f, 10.0f);
  ImGui::SetCursorPosY(10.0f);
  ImGui::TextColored(Palette::kTextSecondary, "|");

  // SIM 30Hz <-> LIVE WS Toggle Switch
  ImGui::SameLine(0.0f, 10.0f);
  ImGui::SetCursorPosY(7.0f);
  const bool is_live_ws = (snap.source == core::TelemetrySource::WebSocket);
  if (DrawSourceToggleSwitch(is_live_ws, source_switch_anim_, ImGui::GetIO().DeltaTime)) {
    if (!is_live_ws) {
      store_.SetActiveSource(core::TelemetrySource::WebSocket);
      ws_client_.Connect(ws_url_, ws_key_);
    } else {
      ws_client_.Disconnect();
      store_.SetActiveSource(core::TelemetrySource::Sim);
    }
  }

  if (is_live_ws) {
    ImGui::SameLine(0.0f, 8.0f);
    ImGui::SetCursorPosY(7.0f);
    ImGui::SetNextItemWidth(156.0f);
    ImGui::InputTextWithHint("##ws_url", "ws://localhost:8000/ws/ui", ws_url_, sizeof(ws_url_));
    ImGui::SameLine(0.0f, 4.0f);
    ImGui::SetCursorPosY(7.0f);
    ImGui::SetNextItemWidth(72.0f);
    ImGui::InputTextWithHint("##ws_key", "Key", ws_key_, sizeof(ws_key_), ImGuiInputTextFlags_Password);
    ImGui::SameLine(0.0f, 4.0f);
    ImGui::SetCursorPosY(7.0f);
    if (ImGui::Button("Connect", ImVec2(64.0f, 24.0f))) {
      ws_client_.Connect(ws_url_, ws_key_);
    }
  }

  ImGui::SameLine(0.0f, 10.0f);
  ImGui::SetCursorPosY(7.0f);
  ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.20f, 0.15f, 0.08f, 1.00f));
  ImGui::PushStyleColor(ImGuiCol_Text, Palette::kStatusWarn);
  if (ImGui::Button(snap.drop_remaining_s > 0.0f ? "DROPPING..." : "TEST LINK DROP", ImVec2(112.0f, 24.0f))) {
    store_.TriggerLinkDrop(10.0f);
  }
  ImGui::PopStyleColor(2);

  ImGui::SameLine(0.0f, 10.0f);
  ImGui::SetCursorPosY(10.0f);
  if (snap.status == core::LinkStatus::Connected) {
    ImGui::TextColored(Palette::kStatusOk, "CONNECTED");
  } else if (snap.status == core::LinkStatus::LinkLost) {
    ImGui::TextColored(Palette::kStatusDanger, "LINK_LOST");
  } else {
    ImGui::TextColored(Palette::kStatusWarn, "DISCONNECTED");
  }

  // Right-aligned native caption controls: Minimize, Maximize/Restore, Close
  const bool is_maximized = window_ && (glfwGetWindowAttrib(window_, GLFW_MAXIMIZED) == GLFW_TRUE);
  constexpr float kCaptionTotalW = 38.0f * 3.0f;
  if (bar_w > kCaptionTotalW + 120.0f) {
    ImGui::SameLine(bar_w - kCaptionTotalW);
    ImGui::SetCursorPosY(1.0f);
    if (DrawWindowCaptionButton("##WinMin", 0, is_maximized, false) && window_) {
      glfwIconifyWindow(window_);
    }
    ImGui::SameLine(0.0f, 0.0f);
    ImGui::SetCursorPosY(1.0f);
    if (DrawWindowCaptionButton("##WinMax", 1, is_maximized, false) && window_) {
      if (is_maximized) {
        glfwRestoreWindow(window_);
      } else {
        glfwMaximizeWindow(window_);
      }
    }
    ImGui::SameLine(0.0f, 0.0f);
    ImGui::SetCursorPosY(1.0f);
    if (DrawWindowCaptionButton("##WinClose", 2, is_maximized, true) && window_) {
      glfwSetWindowShouldClose(window_, GLFW_TRUE);
    }
  }

  // Title bar drag & double-click maximize/restore on empty bar region
  if (window_) {
    const bool bar_hovered = ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
    const bool empty_area_hovered = bar_hovered && !ImGui::IsAnyItemHovered();

    int win_x = 0, win_y = 0;
    double cur_x = 0.0, cur_y = 0.0;
    glfwGetWindowPos(window_, &win_x, &win_y);
    glfwGetCursorPos(window_, &cur_x, &cur_y);
    const double screen_x = static_cast<double>(win_x) + cur_x;
    const double screen_y = static_cast<double>(win_y) + cur_y;

    if (empty_area_hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
      if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
        dragging_window_ = false;
        if (glfwGetWindowAttrib(window_, GLFW_MAXIMIZED) == GLFW_TRUE) {
          glfwRestoreWindow(window_);
        } else {
          glfwMaximizeWindow(window_);
        }
      } else {
        dragging_window_ = true;
        drag_start_screen_x_ = screen_x;
        drag_start_screen_y_ = screen_y;
        drag_start_win_x_ = win_x;
        drag_start_win_y_ = win_y;
      }
    }

    if (dragging_window_) {
      if (ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        const double dx = screen_x - drag_start_screen_x_;
        const double dy = screen_y - drag_start_screen_y_;
        if (glfwGetWindowAttrib(window_, GLFW_MAXIMIZED) == GLFW_TRUE &&
            (std::abs(dx) > 4.0 || std::abs(dy) > 4.0)) {
          glfwRestoreWindow(window_);
          int restored_w = 1480, restored_h = 880;
          glfwGetWindowSize(window_, &restored_w, &restored_h);
          const int new_x = static_cast<int>(screen_x) - restored_w / 2;
          const int new_y = std::max(0, static_cast<int>(screen_y) - 16);
          glfwSetWindowPos(window_, new_x, new_y);
          drag_start_win_x_ = new_x;
          drag_start_win_y_ = new_y;
          drag_start_screen_x_ = screen_x;
          drag_start_screen_y_ = screen_y;
        } else if (glfwGetWindowAttrib(window_, GLFW_MAXIMIZED) != GLFW_TRUE) {
          glfwSetWindowPos(
              window_,
              drag_start_win_x_ + static_cast<int>(dx),
              drag_start_win_y_ + static_cast<int>(dy));
        }
      } else {
        dragging_window_ = false;
      }
    }
  }

  ImGui::EndChild();
  ImGui::PopStyleColor();
}

void DashboardLayout::RenderBottomStatusBar(const core::TelemetrySnapshot& snap) {
  ImGui::PushStyleColor(ImGuiCol_ChildBg, Palette::kBarBg);
  ImGui::BeginChild(
      "BottomStatusBar",
      ImVec2(0.0f, 28.0f),
      true,
      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);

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
  twin_renderer_.SetCaptureRangeM(ControlConsolePanel::ActiveCaptureDistM());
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