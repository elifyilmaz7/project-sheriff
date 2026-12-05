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
  static constexpr ImVec4 kCanvasBg       = ImVec4(0.016f, 0.031f, 0.071f, 1.00f); // #040812
  static constexpr ImVec4 kBarBg          = ImVec4(0.035f, 0.067f, 0.133f, 0.94f); // #091122
  static constexpr ImVec4 kPanelBg        = ImVec4(0.047f, 0.086f, 0.169f, 0.90f); // #0c162b
  static constexpr ImVec4 kPanelHeaderBg  = ImVec4(0.078f, 0.137f, 0.255f, 0.96f); // #142341
  static constexpr ImVec4 kSubcardBg      = ImVec4(0.027f, 0.051f, 0.102f, 0.88f); // #070d1a
  static constexpr ImVec4 kBorderSubtle   = ImVec4(0.510f, 0.698f, 1.000f, 0.34f); // #82b2ff
  static constexpr ImVec4 kBorderActive   = ImVec4(0.549f, 0.765f, 1.000f, 0.80f); // #8cc3ff
  static constexpr ImVec4 kAccentPrimary  = ImVec4(0.231f, 0.510f, 0.965f, 1.00f); // #3b82f6
  static constexpr ImVec4 kAccentHover    = ImVec4(0.376f, 0.647f, 0.980f, 1.00f); // #60a5fa
  static constexpr ImVec4 kTextPrimary    = ImVec4(0.945f, 0.961f, 1.000f, 1.00f); // #f1f5ff
  static constexpr ImVec4 kTextSecondary  = ImVec4(0.624f, 0.690f, 0.812f, 1.00f); // #9fb0cf
  static constexpr ImVec4 kStatusOk       = ImVec4(0.204f, 0.827f, 0.600f, 1.00f); // #34d399
  static constexpr ImVec4 kStatusWarn     = ImVec4(0.984f, 0.749f, 0.141f, 1.00f); // #fbbf24
  static constexpr ImVec4 kStatusDanger   = ImVec4(0.973f, 0.443f, 0.443f, 1.00f); // #f87171
};

void ApplyNavyGlassTheme();
ImVec4 GetRoleColor(PanelRole role);
void DrawPanelHeaderBanner(PanelRole role, const char* title, const char* role_tag);

}  // namespace sheriff::ui