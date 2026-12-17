#include "ui/DashboardLayout.hpp"
#include "ui/Theme.hpp"
#include "imgui_internal.h"
#include <GLFW/glfw3.h>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define GLFW_EXPOSE_NATIVE_WIN32
#include <GLFW/glfw3native.h>
#include <windows.h>
#endif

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

#ifdef _WIN32
constexpr UINT kCmdToggleTwin     = 41001;
constexpr UINT kCmdToggleCharts   = 41002;
constexpr UINT kCmdToggleConsole  = 41003;
constexpr UINT kCmdToggleTimeline = 41004;
constexpr UINT kCmdPresetBalanced = 41005;
constexpr UINT kCmdPresetPlots    = 41006;

struct NativeMenuState {
  HWND hwnd = nullptr;
  WNDPROC prev_proc = nullptr;
  HMENU menu_bar = nullptr;
  HMENU appearance_popup = nullptr;
  DashboardLayout* layout = nullptr;
};

NativeMenuState g_native_menu;

LRESULT CALLBACK NativeMenuWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
  if (msg == WM_INITMENUPOPUP && g_native_menu.layout &&
      reinterpret_cast<HMENU>(wParam) == g_native_menu.appearance_popup) {
    g_native_menu.layout->SyncNativeMenuChecks();
  } else if (msg == WM_COMMAND && HIWORD(wParam) == 0 && g_native_menu.layout) {
    if (g_native_menu.layout->HandleNativeMenuCommand(LOWORD(wParam))) {
      return 0;
    }
  }
  if (g_native_menu.prev_proc) {
    return CallWindowProcW(g_native_menu.prev_proc, hwnd, msg, wParam, lParam);
  }
  return DefWindowProcW(hwnd, msg, wParam, lParam);
}
#endif

#ifndef _WIN32
void DrawAppearanceMenuItem(const char* label, bool* visible, ImVec4 led_color) {
  ImGui::PushID(label);
  const float row_h = 26.0f;
  const float avail_w = ImGui::GetContentRegionAvail().x;
  if (ImGui::InvisibleButton("##item", ImVec2(avail_w, row_h))) {
    *visible = !(*visible);
  }
  const ImVec2 rmin = ImGui::GetItemRectMin();
  const ImVec2 rmax = ImGui::GetItemRectMax();
  const float cy = (rmin.y + rmax.y) * 0.5f;
  ImDrawList* dl = ImGui::GetWindowDrawList();

  if (ImGui::IsItemHovered()) {
    dl->AddRectFilled(rmin, rmax, IM_COL32(226, 232, 240, 220), 3.0f);
  }

  dl->AddCircleFilled(
      ImVec2(rmin.x + 10.0f, cy),
      3.5f,
      ImGui::ColorConvertFloat4ToU32(*visible ? led_color : ImVec4(0.75f, 0.78f, 0.82f, 1.0f)));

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
#endif

bool DrawSourceToggleSwitch(bool is_live_ws, float& anim_t, float dt) {
  const float target = is_live_ws ? 1.0f : 0.0f;
  const float blend = std::clamp(dt * 14.0f, 0.0f, 1.0f);
  anim_t += (target - anim_t) * blend;

  const char* left_lbl = "SIM 30Hz";
  const char* right_lbl = "LIVE WS";
  const ImVec2 left_sz = ImGui::CalcTextSize(left_lbl);
  const ImVec2 right_sz = ImGui::CalcTextSize(right_lbl);

  constexpr float kPillW = 44.0f;
  constexpr float kPillH = 22.0f;
  constexpr float kGap = 8.0f;
  const float total_w = left_sz.x + kGap + kPillW + kGap + right_sz.x + 8.0f;
  const float total_h = 26.0f;

  const ImVec2 p0 = ImGui::GetCursorScreenPos();
  const bool clicked = ImGui::InvisibleButton("##SourceModeSwitch", ImVec2(total_w, total_h));
  const bool hovered = ImGui::IsItemHovered();

  ImDrawList* dl = ImGui::GetWindowDrawList();
  const float cy = p0.y + total_h * 0.5f;

  const ImVec4 left_col = !is_live_ws ? Palette::kStatusOk : Palette::kTextSecondary;
  const ImVec4 right_col = is_live_ws ? Palette::kAccentPrimary : Palette::kTextSecondary;

  dl->AddText(ImVec2(p0.x + 4.0f, cy - left_sz.y * 0.5f), ImGui::ColorConvertFloat4ToU32(left_col), left_lbl);

  const float pill_x0 = p0.x + 4.0f + left_sz.x + kGap;
  const float pill_y0 = cy - kPillH * 0.5f;
  const float pill_x1 = pill_x0 + kPillW;
  const float pill_y1 = pill_y0 + kPillH;

  const ImVec4 track_col(
      0.08f + (0.11f - 0.08f) * anim_t - (hovered ? 0.02f : 0.0f),
      0.58f + (0.37f - 0.58f) * anim_t - (hovered ? 0.02f : 0.0f),
      0.38f + (0.84f - 0.38f) * anim_t - (hovered ? 0.02f : 0.0f),
      1.00f);

  dl->AddRectFilled(ImVec2(pill_x0, pill_y0), ImVec2(pill_x1, pill_y1), ImGui::ColorConvertFloat4ToU32(track_col), kPillH * 0.5f);
  dl->AddRect(
      ImVec2(pill_x0, pill_y0),
      ImVec2(pill_x1, pill_y1),
      ImGui::ColorConvertFloat4ToU32(hovered ? Palette::kBorderActive : Palette::kBorderSubtle),
      kPillH * 0.5f);

  const float knob_r = 7.5f;
  const float knob_x = (pill_x0 + 11.0f) + anim_t * (kPillW - 22.0f);
  dl->AddCircleFilled(ImVec2(knob_x, cy), knob_r, IM_COL32(255, 255, 255, 255));
  dl->AddCircle(ImVec2(knob_x, cy), knob_r, IM_COL32(0, 0, 0, 35), 0, 1.0f);

  const float right_x0 = pill_x1 + kGap;
  dl->AddText(ImVec2(right_x0, cy - right_sz.y * 0.5f), ImGui::ColorConvertFloat4ToU32(right_col), right_lbl);

  return clicked;
}

ImU32 LerpCol(int r0, int g0, int b0, int r1, int g1, int b1, float t) {
  const float u = std::clamp(t, 0.0f, 1.0f);
  return IM_COL32(
      static_cast<int>(r0 + (r1 - r0) * u + 0.5f),
      static_cast<int>(g0 + (g1 - g0) * u + 0.5f),
      static_cast<int>(b0 + (b1 - b0) * u + 0.5f),
      255);
}

void BuildTrapezoidPts(
    float cx,
    float y_top,
    float y_bot,
    float top_half,
    float bot_half,
    float bevel_r,
    ImVec2 out[6]) {
  const float dx = bot_half - top_half;
  const float dy = std::max(1.0f, y_bot - y_top);
  const float slope_len = std::sqrt(dx * dx + dy * dy);
  const float ux = dx / slope_len;
  const float uy = dy / slope_len;
  const float r = std::min({bevel_r, slope_len * 0.28f, top_half * 0.35f});

  out[0] = ImVec2(cx - bot_half, y_bot);
  out[1] = ImVec2(cx - top_half - ux * r, y_top + uy * r);
  out[2] = ImVec2(cx - top_half + r, y_top);
  out[3] = ImVec2(cx + top_half - r, y_top);
  out[4] = ImVec2(cx + top_half + ux * r, y_top + uy * r);
  out[5] = ImVec2(cx + bot_half, y_bot);
}

float TrapezoidHalfWidthAtY(const ImVec2 p[6], float cx, float y) {
  if (y <= p[3].y) return p[3].x - cx;
  if (y <= p[4].y) {
    const float t = (y - p[3].y) / std::max(0.001f, p[4].y - p[3].y);
    return (p[3].x + (p[4].x - p[3].x) * t) - cx;
  }
  const float t = (y - p[4].y) / std::max(0.001f, p[5].y - p[4].y);
  return (p[4].x + (p[5].x - p[4].x) * t) - cx;
}

float MeasureTrackedTextWidth(ImFont* font, float size, const char* text, float tracking, int* out_len) {
  float width = 0.0f;
  int count = 0;
  for (const char* p = text; *p != '\0'; ++p) {
    width += font->CalcTextSizeA(size, 10000.0f, 0.0f, p, p + 1).x;
    ++count;
  }
  if (count > 1) width += tracking * static_cast<float>(count - 1);
  if (out_len) *out_len = count;
  return width;
}

void DrawTrackedText(
    ImDrawList* dl, ImFont* font, float size, ImVec2 pos, ImU32 col, const char* text, float tracking) {
  float x = pos.x;
  for (const char* p = text; *p != '\0'; ++p) {
    dl->AddText(font, size, ImVec2(x, pos.y), col, p, p + 1);
    x += font->CalcTextSizeA(size, 10000.0f, 0.0f, p, p + 1).x + tracking;
  }
}

void DrawVanguardShield(ImDrawList* dl, ImVec2 center, float r) {
  auto pt = [&](float nx, float ny) {
    return ImVec2(center.x + nx * r, center.y + ny * r);
  };

  // Merkez elmas/kalkan çekirdeği
  dl->AddTriangleFilled(pt(0.00f, -0.70f), pt(-0.25f, -0.50f), pt(0.00f, 0.20f), IM_COL32(226, 236, 246, 255));
  dl->AddTriangleFilled(pt(0.00f, -0.70f), pt(0.00f, 0.20f), pt(0.25f, -0.50f), IM_COL32(148, 174, 200, 255));
  dl->AddLine(pt(-0.25f, -0.50f), pt(0.00f, -0.70f), IM_COL32(242, 248, 255, 210), 1.0f);

  // Simetrik fasetli üst kanatlar ve alt zırhlı çene parçaları
  for (int side = -1; side <= 1; side += 2) {
    const float sx = static_cast<float>(side);
    const bool left = (side < 0);

    const ImU32 c_brow   = left ? IM_COL32(222, 232, 244, 255) : IM_COL32(174, 194, 216, 255);
    const ImU32 c_cheek  = left ? IM_COL32(168, 188, 210, 255) : IM_COL32(118, 142, 168, 255);
    const ImU32 c_jaw_up = left ? IM_COL32(210, 224, 238, 255) : IM_COL32(158, 180, 204, 255);
    const ImU32 c_jaw_lo = left ? IM_COL32(142, 166, 192, 255) : IM_COL32(98, 122, 148, 255);

    const ImVec2 w_out_top = pt(sx * 0.92f, -0.64f);
    const ImVec2 w_in_top  = pt(sx * 0.37f, -0.44f);
    const ImVec2 w_out_mid = pt(sx * 0.78f, -0.04f);
    const ImVec2 w_in_bot  = pt(sx * 0.14f,  0.34f);

    dl->AddTriangleFilled(w_out_top, w_in_top, w_out_mid, c_brow);
    dl->AddTriangleFilled(w_in_top, w_in_bot, w_out_mid, c_cheek);

    const ImVec2 j_out_top = pt(sx * 0.70f, 0.16f);
    const ImVec2 j_out_mid = pt(sx * 0.56f, 0.48f);
    const ImVec2 j_in_top  = pt(sx * 0.09f, 0.52f);
    const ImVec2 j_tip     = pt(sx * 0.09f, 0.92f);

    dl->AddTriangleFilled(j_out_top, j_in_top, j_out_mid, c_jaw_up);
    dl->AddTriangleFilled(j_out_mid, j_in_top, j_tip, c_jaw_lo);

    dl->AddLine(w_out_top, w_in_top, IM_COL32(244, 249, 255, left ? 190 : 120), 1.0f);
    dl->AddLine(j_out_top, j_in_top, IM_COL32(236, 244, 252, left ? 140 : 90), 1.0f);
  }
}

void DrawVanguardBadge(ImVec2 bar_min, ImVec2 bar_max, float left_end_x, float right_start_x) {
  const float cx = (bar_min.x + bar_max.x) * 0.5f;
  const float safe_left = left_end_x + 14.0f;
  const float safe_right = right_start_x - 14.0f;
  const float max_half_w = std::min(cx - safe_left, safe_right - cx);

  // Pencere çok darsa durum metinleriyle çakışmaması için çizme
  if (max_half_w < 140.0f) return;

  constexpr float kDesiredBotW = 438.0f;
  constexpr float kDesiredH    = 64.0f;
  constexpr float kDesiredSlope = 48.0f;

  const float bot_w = std::min(kDesiredBotW, max_half_w * 2.0f);
  const float scale = bot_w / kDesiredBotW;
  const float h = kDesiredH * scale;
  const float bot_half = bot_w * 0.5f;
  const float top_half = bot_half - kDesiredSlope * scale;
  const float y_bot = bar_max.y;
  const float y_top = y_bot - h;

  ImDrawList* dl = ImGui::GetForegroundDrawList(ImGui::GetMainViewport());

  // 1. Yumuşak ortam gölgesi
  for (int i = 3; i >= 1; --i) {
    const float spread = static_cast<float>(i) * 3.0f * scale;
    ImVec2 sh_pts[6];
    BuildTrapezoidPts(cx, y_top - spread * 0.7f, y_bot, top_half + spread * 0.85f, bot_half + spread, 12.0f * scale, sh_pts);
    dl->AddConvexPolyFilled(sh_pts, 6, IM_COL32(15, 22, 34, 16 + (4 - i) * 7));
  }

  // 2. Dış koyu metalik çerçeve
  ImVec2 outer_pts[6];
  BuildTrapezoidPts(cx, y_top, y_bot, top_half, bot_half, 10.0f * scale, outer_pts);
  dl->AddConvexPolyFilled(outer_pts, 6, IM_COL32(21, 27, 35, 255));
  dl->AddPolyline(outer_pts, 6, IM_COL32(12, 16, 22, 235), ImDrawFlags_None, 1.4f);
  dl->AddPolyline(outer_pts + 1, 4, IM_COL32(155, 180, 210, 155), ImDrawFlags_None, 1.2f);

  // 3. İç gömme panel + pürüzsüz dikey metalik gradyan
  const float inset = 5.5f * scale;
  const float y_in_top = y_top + inset;
  const float in_top_half = top_half - inset * 0.85f;
  const float in_bot_half = bot_half - inset * 1.15f;
  ImVec2 inner_pts[6];
  BuildTrapezoidPts(cx, y_in_top, y_bot, in_top_half, in_bot_half, 7.0f * scale, inner_pts);
  dl->AddConvexPolyFilled(inner_pts, 6, IM_COL32(28, 35, 45, 255));

  constexpr int kGradStrips = 18;
  const float in_h = std::max(1.0f, y_bot - y_in_top);
  for (int i = 0; i < kGradStrips; ++i) {
    const float t0 = static_cast<float>(i) / kGradStrips;
    const float t1 = static_cast<float>(i + 1) / kGradStrips;
    const float y0 = y_in_top + in_h * t0 + (i == 0 ? 0.6f : 0.0f);
    const float y1 = y_in_top + in_h * t1 + (i + 1 < kGradStrips ? 0.55f : 0.0f);
    const float hw0 = std::max(0.0f, TrapezoidHalfWidthAtY(inner_pts, cx, y0) - 0.8f);
    const float hw1 = std::max(0.0f, TrapezoidHalfWidthAtY(inner_pts, cx, y1) - 0.8f);

    const float tm = (t0 + t1) * 0.5f;
    const ImU32 strip_col = (tm < 0.38f)
                                ? LerpCol(62, 74, 92, 38, 47, 60, tm / 0.38f)
                                : LerpCol(38, 47, 60, 20, 26, 35, (tm - 0.38f) / 0.62f);

    dl->AddQuadFilled(
        ImVec2(cx - hw0, y0),
        ImVec2(cx + hw0, y0),
        ImVec2(cx + hw1, y1),
        ImVec2(cx - hw1, y1),
        strip_col);
  }

  // İç pahlı kenar vurgusu
  dl->AddPolyline(inner_pts, 6, IM_COL32(96, 116, 142, 130), ImDrawFlags_None, 1.0f);
  dl->AddPolyline(inner_pts + 1, 4, IM_COL32(174, 200, 232, 180), ImDrawFlags_None, 1.3f);
  dl->AddLine(
      ImVec2(inner_pts[2].x + 2.0f, y_in_top + 1.5f),
      ImVec2(inner_pts[3].x - 2.0f, y_in_top + 1.5f),
      IM_COL32(204, 224, 248, 105),
      1.0f);

  // 4. Sol tarafta Vanguard kalkan amblemi + sağda 2 satır kurumsal tipografi
  ImFont* font = ImGui::GetFont();
  const char* title = "VANGUARD SYSTEMS";
  const char* sub   = "CONTROL INTERFACE";

  const float title_size = std::max(12.0f, 25.0f * scale);
  const float sub_size   = std::max(8.5f, 18.0f * scale);

  const ImVec2 title_sz = font->CalcTextSizeA(title_size, 10000.0f, 0.0f, title);
  int sub_len = 0;
  const float raw_sub_w = MeasureTrackedTextWidth(font, sub_size, sub, 0.0f, &sub_len);
  const float tracking = (sub_len > 1)
                             ? std::clamp((title_sz.x - raw_sub_w) / static_cast<float>(sub_len - 1), 0.6f * scale, 3.8f * scale)
                             : 0.0f;
  const float sub_w = raw_sub_w + tracking * static_cast<float>(std::max(0, sub_len - 1));
  const float sub_h = font->CalcTextSizeA(sub_size, 10000.0f, 0.0f, sub).y;

  const float logo_r = 21.0f * scale;
  const float logo_w = logo_r * 1.84f;
  const float logo_text_gap = 15.0f * scale;
  const float text_col_w = std::max(title_sz.x, sub_w);
  const float total_w = logo_w + logo_text_gap + text_col_w;

  const float inner_cy = (y_in_top + y_bot) * 0.5f - 0.5f * scale;
  const float start_x = cx - total_w * 0.5f;

  const ImVec2 logo_center(start_x + logo_w * 0.5f, inner_cy - 0.11f * logo_r);
  DrawVanguardShield(dl, logo_center, logo_r);

  const float line_gap = -2.0f * scale;
  const float text_block_h = title_sz.y + line_gap + sub_h;
  const float text_x = start_x + logo_w + logo_text_gap;
  const float title_y = inner_cy - text_block_h * 0.5f;
  const float sub_y = title_y + title_sz.y + line_gap;

  // Üst satır: hafif yarı-kalın (semibold) efektli parlak beyaz
  const ImVec2 t_pos(text_x + (text_col_w - title_sz.x) * 0.5f, title_y);
  const ImU32 title_col = IM_COL32(238, 243, 249, 255);
  dl->AddText(font, title_size, t_pos, title_col, title);
  dl->AddText(font, title_size, ImVec2(t_pos.x + 0.55f, t_pos.y), title_col, title);

  // Alt satır: aralıklı gümüş-gri alt başlık
  const ImVec2 s_pos(text_x + (text_col_w - sub_w) * 0.5f, sub_y);
  DrawTrackedText(dl, font, sub_size, s_pos, IM_COL32(174, 186, 203, 255), sub, tracking);
}
}  // namespace

DashboardLayout::DashboardLayout(GLFWwindow* window, core::TelemetryStore& store, net::WsTelemetryClient& ws_client)
    : window_(window), store_(store), ws_client_(ws_client) {
  InstallNativeTopBarMenu();
}

DashboardLayout::~DashboardLayout() {
#ifdef _WIN32
  if (g_native_menu.layout == this) {
    if (g_native_menu.hwnd && g_native_menu.prev_proc) {
      SetWindowLongPtrW(g_native_menu.hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(g_native_menu.prev_proc));
    }
    if (g_native_menu.hwnd) {
      SetMenu(g_native_menu.hwnd, nullptr);
    }
    if (g_native_menu.menu_bar) {
      DestroyMenu(g_native_menu.menu_bar);
    }
    g_native_menu = NativeMenuState{};
  }
#endif
}

void DashboardLayout::InstallNativeTopBarMenu() {
#ifdef _WIN32
  if (!window_) return;
  HWND hwnd = glfwGetWin32Window(window_);
  if (!hwnd) return;

  HMENU menu_bar = CreateMenu();
  HMENU popup = CreatePopupMenu();
  if (!menu_bar || !popup) return;

  AppendMenuW(popup, MF_STRING | MF_CHECKED, kCmdToggleTwin, L"3D View");
  AppendMenuW(popup, MF_STRING | MF_CHECKED, kCmdToggleCharts, L"Plots");
  AppendMenuW(popup, MF_STRING | MF_CHECKED, kCmdToggleConsole, L"Control");
  AppendMenuW(popup, MF_STRING | MF_CHECKED, kCmdToggleTimeline, L"Events");
  AppendMenuW(popup, MF_SEPARATOR, 0, nullptr);
  AppendMenuW(popup, MF_STRING | MF_CHECKED, kCmdPresetBalanced, L"Balanced (3-Column)");
  AppendMenuW(popup, MF_STRING | MF_UNCHECKED, kCmdPresetPlots, L"Plots Focus");

  AppendMenuW(menu_bar, MF_POPUP, reinterpret_cast<UINT_PTR>(popup), L"Appearance");
  SetMenu(hwnd, menu_bar);
  DrawMenuBar(hwnd);

  g_native_menu.hwnd = hwnd;
  g_native_menu.menu_bar = menu_bar;
  g_native_menu.appearance_popup = popup;
  g_native_menu.layout = this;
  g_native_menu.prev_proc = reinterpret_cast<WNDPROC>(
      SetWindowLongPtrW(hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(NativeMenuWndProc)));
#endif
}

void DashboardLayout::SyncNativeMenuChecks() {
#ifdef _WIN32
  if (!g_native_menu.appearance_popup) return;
  CheckMenuItem(g_native_menu.appearance_popup, kCmdToggleTwin, MF_BYCOMMAND | (visible_twin_ ? MF_CHECKED : MF_UNCHECKED));
  CheckMenuItem(g_native_menu.appearance_popup, kCmdToggleCharts, MF_BYCOMMAND | (visible_charts_ ? MF_CHECKED : MF_UNCHECKED));
  CheckMenuItem(g_native_menu.appearance_popup, kCmdToggleConsole, MF_BYCOMMAND | (visible_console_ ? MF_CHECKED : MF_UNCHECKED));
  CheckMenuItem(g_native_menu.appearance_popup, kCmdToggleTimeline, MF_BYCOMMAND | (visible_timeline_ ? MF_CHECKED : MF_UNCHECKED));
  CheckMenuItem(
      g_native_menu.appearance_popup,
      kCmdPresetBalanced,
      MF_BYCOMMAND | (active_preset_ == LayoutPreset::Balanced ? MF_CHECKED : MF_UNCHECKED));
  CheckMenuItem(
      g_native_menu.appearance_popup,
      kCmdPresetPlots,
      MF_BYCOMMAND | (active_preset_ == LayoutPreset::PlotsFocus ? MF_CHECKED : MF_UNCHECKED));
#endif
}

bool DashboardLayout::HandleNativeMenuCommand(unsigned int cmd_id) {
#ifdef _WIN32
  switch (cmd_id) {
    case kCmdToggleTwin:
      visible_twin_ = !visible_twin_;
      return true;
    case kCmdToggleCharts:
      visible_charts_ = !visible_charts_;
      return true;
    case kCmdToggleConsole:
      visible_console_ = !visible_console_;
      return true;
    case kCmdToggleTimeline:
      visible_timeline_ = !visible_timeline_;
      return true;
    case kCmdPresetBalanced:
      visible_twin_ = visible_charts_ = visible_console_ = visible_timeline_ = true;
      active_preset_ = LayoutPreset::Balanced;
      needs_layout_rebuild_ = true;
      return true;
    case kCmdPresetPlots:
      visible_twin_ = visible_charts_ = visible_console_ = visible_timeline_ = true;
      active_preset_ = LayoutPreset::PlotsFocus;
      needs_layout_rebuild_ = true;
      return true;
    default:
      break;
  }
#else
  (void)cmd_id;
#endif
  return false;
}

void DashboardLayout::BuildDockLayout(ImGuiID dockspace_id, ImVec2 dock_size, LayoutPreset preset) {
  constexpr ImGuiDockNodeFlags kLockedNodeFlags =
      ImGuiDockNodeFlags_NoCloseButton | ImGuiDockNodeFlags_NoWindowMenuButton;

  ImGui::DockBuilderRemoveNode(dockspace_id);
  ImGui::DockBuilderAddNode(dockspace_id, ImGuiDockNodeFlags_DockSpace | kLockedNodeFlags);
  ImGui::DockBuilderSetNodeSize(dockspace_id, dock_size);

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
  ImGui::DockBuilderSplitNode(dock_right, ImGuiDir_Up, 0.52f, &dock_right_top, &dock_right_bottom);

  for (ImGuiID id : {dock_left, dock_middle, dock_right_top, dock_right_bottom}) {
    if (ImGuiDockNode* node = ImGui::DockBuilderGetNode(id)) {
      node->LocalFlags |= kLockedNodeFlags;
    }
  }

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

  ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0.0f, 0.0f));

  RenderTopTitleControlBar(snap);

  constexpr float kStatusBarHeight = 32.0f;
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

  ImGui::DockSpace(
      dockspace_id,
      dock_size,
      ImGuiDockNodeFlags_PassthruCentralNode |
          ImGuiDockNodeFlags_NoCloseButton |
          ImGuiDockNodeFlags_NoWindowMenuButton);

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

#ifndef _WIN32
  const ImVec2 bar_p0 = ImGui::GetWindowPos();
  ImGui::SetCursorPos(ImVec2(10.0f, 6.0f));
  ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.922f, 0.933f, 0.949f, 1.00f));
  ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.875f, 0.890f, 0.918f, 1.00f));
  if (ImGui::Button("Appearance  v", ImVec2(118.0f, 26.0f))) {
    ImGui::OpenPopup("AppearanceMenuPopup");
  }
  ImGui::PopStyleColor(2);

  ImGui::SetNextWindowPos(ImVec2(bar_p0.x + 10.0f, bar_p0.y + kTopBarH));
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(8.0f, 8.0f));
  ImGui::PushStyleColor(ImGuiCol_PopupBg, ImVec4(1.000f, 1.000f, 1.000f, 0.99f));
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
    if (ImGui::Selectable("  Balanced (3-Column)", active_preset_ == LayoutPreset::Balanced, 0, ImVec2(205.0f, 24.0f))) {
      visible_twin_ = visible_charts_ = visible_console_ = visible_timeline_ = true;
      active_preset_ = LayoutPreset::Balanced;
      needs_layout_rebuild_ = true;
    }
    if (ImGui::Selectable("  Plots Focus", active_preset_ == LayoutPreset::PlotsFocus, 0, ImVec2(205.0f, 24.0f))) {
      visible_twin_ = visible_charts_ = visible_console_ = visible_timeline_ = true;
      active_preset_ = LayoutPreset::PlotsFocus;
      needs_layout_rebuild_ = true;
    }
    ImGui::EndPopup();
  }
  ImGui::PopStyleColor();
  ImGui::PopStyleVar();
  ImGui::SameLine(0.0f, 12.0f);
#else
  ImGui::SetCursorPos(ImVec2(10.0f, 6.0f));
#endif

  ImGui::SetCursorPosY(6.0f);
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
    ImGui::SetCursorPosY(6.0f);
    ImGui::SetNextItemWidth(175.0f);
    ImGui::InputTextWithHint("##ws_url", "ws://localhost:8000/ws/ui", ws_url_, sizeof(ws_url_));
    ImGui::SameLine(0.0f, 4.0f);
    ImGui::SetCursorPosY(6.0f);
    ImGui::SetNextItemWidth(80.0f);
    ImGui::InputTextWithHint("##ws_key", "Key", ws_key_, sizeof(ws_key_), ImGuiInputTextFlags_Password);
    ImGui::SameLine(0.0f, 4.0f);
    ImGui::SetCursorPosY(6.0f);
    if (ImGui::Button("Connect", ImVec2(76.0f, 26.0f))) {
      ws_client_.Connect(ws_url_, ws_key_);
    }
  }

  ImGui::SameLine(0.0f, 12.0f);
  ImGui::SetCursorPosY(6.0f);
  ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.992f, 0.941f, 0.835f, 1.00f));
  ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.984f, 0.906f, 0.745f, 1.00f));
  ImGui::PushStyleColor(ImGuiCol_Text, Palette::kStatusWarn);
  if (ImGui::Button(snap.drop_remaining_s > 0.0f ? "DROPPING..." : "TEST LINK DROP", ImVec2(132.0f, 26.0f))) {
    store_.TriggerLinkDrop(10.0f);
  }
  ImGui::PopStyleColor(3);

  ImGui::SameLine(0.0f, 12.0f);
  ImGui::SetCursorPosY(9.0f);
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
  ImGui::BeginChild(
      "BottomStatusBar",
      ImVec2(0.0f, 32.0f),
      true,
      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);

  const std::string phase = snap.latest ? snap.latest->phase : "OFFLINE";
  const double t_sec = snap.latest ? snap.latest->t : 0.0;
  const std::uint64_t seq = snap.latest ? snap.latest->seq : 0;
  const double battery_v = snap.latest ? snap.latest->battery_v : 0.0;
  const int wd = snap.latest ? snap.latest->watchdog : 0;

  ImGui::SetCursorPos(ImVec2(10.0f, 6.0f));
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
  const float left_end_x = ImGui::GetItemRectMax().x;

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
  if (avail_w > text_w + 420.0f) {
    ImGui::SameLine(avail_w - text_w - 14.0f);
  } else {
    ImGui::SameLine();
  }
  const float right_start_x = ImGui::GetCursorScreenPos().x;
  ImGui::TextUnformatted(right_buf);

  const ImVec2 bar_min = ImGui::GetWindowPos();
  const ImVec2 bar_max(bar_min.x + ImGui::GetWindowSize().x, bar_min.y + ImGui::GetWindowSize().y);
  DrawVanguardBadge(bar_min, bar_max, left_end_x, right_start_x);

  ImGui::EndChild();
  ImGui::PopStyleColor();
}


void DashboardLayout::RenderTwinPanel(const core::TelemetrySnapshot& snap, float dt) {
  ImGuiWindowClass cls;
  cls.DockNodeFlagsOverrideSet = ImGuiDockNodeFlags_NoCloseButton | ImGuiDockNodeFlags_NoWindowMenuButton;
  ImGui::SetNextWindowClass(&cls);
  ImGui::Begin(kWinTwin, nullptr);
  twin_renderer_.SetCaptureRangeM(ControlConsolePanel::ActiveCaptureDistM());
  twin_renderer_.RenderPanel(snap, dt);
  ImGui::End();
}

void DashboardLayout::RenderChartsPanel() {
  ImGuiWindowClass cls;
  cls.DockNodeFlagsOverrideSet = ImGuiDockNodeFlags_NoCloseButton | ImGuiDockNodeFlags_NoWindowMenuButton;
  ImGui::SetNextWindowClass(&cls);
  constexpr ImGuiWindowFlags kChartWinFlags =
      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse;
  ImGui::Begin(kWinCharts, nullptr);
  charts_panel_.Render(store_);
  ImGui::End();
}


void DashboardLayout::RenderConsolePanel(const core::TelemetrySnapshot& snap) {
  ImGuiWindowClass cls;
  cls.DockNodeFlagsOverrideSet = ImGuiDockNodeFlags_NoCloseButton | ImGuiDockNodeFlags_NoWindowMenuButton;
  ImGui::SetNextWindowClass(&cls);
  ImGui::Begin(kWinConsole, nullptr);
  console_panel_.Render(store_, snap);
  ImGui::End();
}

void DashboardLayout::RenderTimelinePanel() {
  ImGuiWindowClass cls;
  cls.DockNodeFlagsOverrideSet = ImGuiDockNodeFlags_NoCloseButton | ImGuiDockNodeFlags_NoWindowMenuButton;
  ImGui::SetNextWindowClass(&cls);
  ImGui::Begin(kWinTimeline, nullptr);
  timeline_panel_.Render(store_);
  ImGui::End();
}

}  // namespace sheriff::ui
