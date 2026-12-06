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
  static constexpr ImVec4 kCanvasBg       = ImVec4(0.067f, 0.075f, 0.090f, 1.00f); // #111317
  static constexpr ImVec4 kBarBg          = ImVec4(0.094f, 0.106f, 0.125f, 1.00f); // #181b20
  static constexpr ImVec4 kPanelBg        = ImVec4(0.098f, 0.110f, 0.129f, 1.00f); // #191c21
  static constexpr ImVec4 kPanelHeaderBg  = ImVec4(0.118f, 0.133f, 0.161f, 1.00f); // #1e2229
  static constexpr ImVec4 kSubcardBg      = ImVec4(0.075f, 0.086f, 0.106f, 1.00f); // #13161b
  static constexpr ImVec4 kBorderSubtle   = ImVec4(0.173f, 0.192f, 0.227f, 1.00f); // #2c313a
  static constexpr ImVec4 kBorderActive   = ImVec4(0.282f, 0.318f, 0.380f, 1.00f); // #485161
  static constexpr ImVec4 kAccentPrimary  = ImVec4(0.184f, 0.435f, 0.800f, 1.00f); // #2f6fcc
  static constexpr ImVec4 kAccentHover    = ImVec4(0.320f, 0.560f, 0.890f, 1.00f); // #528fe3
  static constexpr ImVec4 kTextPrimary    = ImVec4(0.902f, 0.910f, 0.925f, 1.00f); // #e6e8ec
  static constexpr ImVec4 kTextSecondary  = ImVec4(0.580f, 0.616f, 0.675f, 1.00f); // #949dac
  static constexpr ImVec4 kStatusOk       = ImVec4(0.180f, 0.765f, 0.533f, 1.00f); // #2ec388
  static constexpr ImVec4 kStatusWarn     = ImVec4(0.918f, 0.686f, 0.188f, 1.00f); // #eaaf30
  static constexpr ImVec4 kStatusDanger   = ImVec4(0.890f, 0.345f, 0.345f, 1.00f); // #e35858
};

void ApplyNavyGlassTheme();
ImVec4 GetRoleColor(PanelRole role);
void DrawPanelHeaderBanner(PanelRole role, const char* title, const char* role_tag);

}  // namespace sheriff::ui