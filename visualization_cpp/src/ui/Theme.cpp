#include "ui/Theme.hpp"

namespace sheriff::ui {

void ApplyNavyGlassTheme() {
  ImGui::StyleColorsLight();
  ImGuiStyle& style = ImGui::GetStyle();

  style.WindowRounding       = 2.0f;
  style.ChildRounding        = 2.0f;
  style.FrameRounding        = 2.0f;
  style.PopupRounding        = 3.0f;
  style.ScrollbarRounding    = 2.0f;
  style.GrabRounding         = 2.0f;
  style.TabRounding          = 2.0f;

  style.WindowBorderSize     = 1.0f;
  style.ChildBorderSize      = 1.0f;
  style.PopupBorderSize      = 1.0f;
  style.FrameBorderSize      = 1.0f;
  style.TabBorderSize        = 0.0f;

  style.WindowPadding        = ImVec2(8.0f, 8.0f);
  style.FramePadding         = ImVec2(7.0f, 4.0f);
  style.ItemSpacing          = ImVec2(7.0f, 5.0f);
  style.ItemInnerSpacing     = ImVec2(5.0f, 4.0f);
  style.DockingSeparatorSize = 3.0f;

  ImVec4* c = style.Colors;
  c[ImGuiCol_Text]                  = Palette::kTextPrimary;
  c[ImGuiCol_TextDisabled]          = Palette::kTextSecondary;
  c[ImGuiCol_WindowBg]              = Palette::kPanelBg;
  c[ImGuiCol_ChildBg]               = Palette::kSubcardBg;
  c[ImGuiCol_PopupBg]               = ImVec4(1.000f, 1.000f, 1.000f, 0.99f);
  c[ImGuiCol_Border]                = Palette::kBorderSubtle;
  c[ImGuiCol_BorderShadow]          = ImVec4(0.00f, 0.00f, 0.00f, 0.00f);

  c[ImGuiCol_FrameBg]               = ImVec4(0.945f, 0.953f, 0.965f, 1.00f);
  c[ImGuiCol_FrameBgHovered]        = ImVec4(0.910f, 0.922f, 0.941f, 1.00f);
  c[ImGuiCol_FrameBgActive]         = ImVec4(0.875f, 0.894f, 0.922f, 1.00f);

  c[ImGuiCol_TitleBg]               = Palette::kBarBg;
  c[ImGuiCol_TitleBgActive]         = Palette::kPanelHeaderBg;
  c[ImGuiCol_TitleBgCollapsed]      = Palette::kBarBg;
  c[ImGuiCol_MenuBarBg]             = Palette::kBarBg;

  c[ImGuiCol_Button]                = ImVec4(0.933f, 0.941f, 0.953f, 1.00f);
  c[ImGuiCol_ButtonHovered]         = ImVec4(0.886f, 0.902f, 0.925f, 1.00f);
  c[ImGuiCol_ButtonActive]          = ImVec4(0.835f, 0.859f, 0.894f, 1.00f);

  c[ImGuiCol_CheckMark]             = Palette::kAccentPrimary;
  c[ImGuiCol_SliderGrab]            = Palette::kAccentPrimary;
  c[ImGuiCol_SliderGrabActive]      = Palette::kAccentHover;

  c[ImGuiCol_Header]                = ImVec4(0.902f, 0.922f, 0.953f, 1.00f);
  c[ImGuiCol_HeaderHovered]         = ImVec4(0.855f, 0.886f, 0.933f, 1.00f);
  c[ImGuiCol_HeaderActive]          = ImVec4(0.796f, 0.843f, 0.918f, 1.00f);

  c[ImGuiCol_Separator]             = Palette::kBorderSubtle;
  c[ImGuiCol_SeparatorHovered]      = Palette::kBorderActive;
  c[ImGuiCol_SeparatorActive]       = Palette::kAccentPrimary;

  c[ImGuiCol_Tab]                   = ImVec4(0.918f, 0.925f, 0.937f, 1.00f);
  c[ImGuiCol_TabHovered]            = ImVec4(0.965f, 0.973f, 0.984f, 1.00f);
  c[ImGuiCol_TabSelected]           = ImVec4(1.000f, 1.000f, 1.000f, 1.00f);
  c[ImGuiCol_TabSelectedOverline]   = Palette::kAccentPrimary;
  c[ImGuiCol_TabDimmed]             = ImVec4(0.902f, 0.910f, 0.925f, 1.00f);
  c[ImGuiCol_TabDimmedSelected]     = ImVec4(0.965f, 0.969f, 0.976f, 1.00f);

  c[ImGuiCol_DockingPreview]        = ImVec4(0.114f, 0.373f, 0.839f, 0.25f);
  c[ImGuiCol_DockingEmptyBg]        = Palette::kCanvasBg;

  c[ImGuiCol_ScrollbarBg]           = ImVec4(0.953f, 0.957f, 0.965f, 1.00f);
  c[ImGuiCol_ScrollbarGrab]         = ImVec4(0.776f, 0.796f, 0.831f, 1.00f);
  c[ImGuiCol_ScrollbarGrabHovered]  = ImVec4(0.667f, 0.694f, 0.741f, 1.00f);
  c[ImGuiCol_ScrollbarGrabActive]   = ImVec4(0.557f, 0.588f, 0.643f, 1.00f);

  c[ImGuiCol_TableHeaderBg]         = ImVec4(0.933f, 0.941f, 0.953f, 1.00f);
  c[ImGuiCol_TableRowBg]            = ImVec4(1.000f, 1.000f, 1.000f, 1.00f);
  c[ImGuiCol_TableRowBgAlt]         = ImVec4(0.973f, 0.976f, 0.984f, 1.00f);
}

ImVec4 GetRoleColor(PanelRole role) {
  switch (role) {
    case PanelRole::Spatial:
      return ImVec4(0.114f, 0.373f, 0.839f, 1.00f);
    case PanelRole::Telemetry:
      return ImVec4(0.055f, 0.545f, 0.341f, 1.00f);
    case PanelRole::Control:
      return ImVec4(0.769f, 0.459f, 0.024f, 1.00f);
    case PanelRole::Events:
      return ImVec4(0.345f, 0.376f, 0.431f, 1.00f);
  }
  return Palette::kAccentPrimary;
}

void DrawPanelHeaderBanner(PanelRole role, const char* title, const char* role_tag) {
  (void)role;
  (void)title;
  (void)role_tag;
}

}  // namespace sheriff::ui