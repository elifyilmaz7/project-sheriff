#pragma once

#include "imgui.h"

namespace sheriff::ui {

enum class PanelRole {
  Spatial,
  Telemetry,
  Control,
  Events
};

struct Palette {
  static constexpr ImVec4 kCanvasBg       = ImVec4(0.933f, 0.941f, 0.953f, 1.00f); // #eef0f3
  static constexpr ImVec4 kBarBg          = ImVec4(0.965f, 0.969f, 0.976f, 1.00f); // #f6f7f9
  static constexpr ImVec4 kPanelBg        = ImVec4(0.980f, 0.982f, 0.988f, 1.00f); // #fafbfc
  static constexpr ImVec4 kPanelHeaderBg  = ImVec4(0.925f, 0.933f, 0.945f, 1.00f); // #eceef1
  static constexpr ImVec4 kSubcardBg      = ImVec4(1.000f, 1.000f, 1.000f, 1.00f); // #ffffff
  static constexpr ImVec4 kBorderSubtle   = ImVec4(0.816f, 0.835f, 0.867f, 1.00f); // #d0d5dd
  static constexpr ImVec4 kBorderActive   = ImVec4(0.596f, 0.635f, 0.702f, 1.00f); // #98a2b3
  static constexpr ImVec4 kAccentPrimary  = ImVec4(0.114f, 0.373f, 0.839f, 1.00f); // #1d5fd6
  static constexpr ImVec4 kAccentHover    = ImVec4(0.086f, 0.306f, 0.718f, 1.00f); // #164eb7
  static constexpr ImVec4 kTextPrimary    = ImVec4(0.094f, 0.110f, 0.137f, 1.00f); // #181c23
  static constexpr ImVec4 kTextSecondary  = ImVec4(0.345f, 0.376f, 0.431f, 1.00f); // #58606e
  static constexpr ImVec4 kStatusOk       = ImVec4(0.055f, 0.545f, 0.341f, 1.00f); // #0e8b57
  static constexpr ImVec4 kStatusWarn     = ImVec4(0.769f, 0.459f, 0.024f, 1.00f); // #c47506
  static constexpr ImVec4 kStatusDanger   = ImVec4(0.804f, 0.169f, 0.169f, 1.00f); // #cd2b2b
};

void ApplyNavyGlassTheme();
ImVec4 GetRoleColor(PanelRole role);
void DrawPanelHeaderBanner(PanelRole role, const char* title, const char* role_tag);

}  // namespace sheriff::ui