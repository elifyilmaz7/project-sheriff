#include "ui/Theme.hpp"

namespace sheriff::ui {

void ApplyNavyGlassTheme() {
  ImGuiStyle& style = ImGui::GetStyle();

  style.WindowRounding       = 2.0f;
  style.ChildRounding        = 3.0f;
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
  c[ImGuiCol_PopupBg]               = ImVec4(0.106f, 0.118f, 0.141f, 0.98f);
  c[ImGuiCol_Border]                = Palette::kBorderSubtle;
  c[ImGuiCol_BorderShadow]          = ImVec4(0.00f, 0.00f, 0.00f, 0.00f);

  c[ImGuiCol_FrameBg]               = ImVec4(0.071f, 0.082f, 0.102f, 1.00f);
  c[ImGuiCol_FrameBgHovered]        = ImVec4(0.118f, 0.133f, 0.161f, 1.00f);
  c[ImGuiCol_FrameBgActive]         = ImVec4(0.149f, 0.173f, 0.212f, 1.00f);

  c[ImGuiCol_TitleBg]               = Palette::kBarBg;
  c[ImGuiCol_TitleBgActive]         = Palette::kPanelHeaderBg;
  c[ImGuiCol_TitleBgCollapsed]      = Palette::kBarBg;
  c[ImGuiCol_MenuBarBg]             = Palette::kBarBg;

  c[ImGuiCol_Button]                = ImVec4(0.133f, 0.153f, 0.184f, 1.00f);
  c[ImGuiCol_ButtonHovered]         = ImVec4(0.184f, 0.208f, 0.251f, 1.00f);
  c[ImGuiCol_ButtonActive]          = ImVec4(0.220f, 0.251f, 0.302f, 1.00f);

  c[ImGuiCol_Header]                = ImVec4(0.149f, 0.173f, 0.212f, 1.00f);
  c[ImGuiCol_HeaderHovered]         = ImVec4(0.196f, 0.224f, 0.271f, 1.00f);
  c[ImGuiCol_HeaderActive]          = Palette::kAccentPrimary;

  c[ImGuiCol_Separator]             = Palette::kBorderSubtle;
  c[ImGuiCol_SeparatorHovered]      = Palette::kBorderActive;
  c[ImGuiCol_SeparatorActive]       = Palette::kAccentPrimary;

  c[ImGuiCol_Tab]                   = ImVec4(0.094f, 0.106f, 0.125f, 1.00f);
  c[ImGuiCol_TabHovered]            = ImVec4(0.165f, 0.188f, 0.227f, 1.00f);
  c[ImGuiCol_TabSelected]           = ImVec4(0.137f, 0.157f, 0.192f, 1.00f);
  c[ImGuiCol_TabSelectedOverline]   = Palette::kAccentPrimary;
  c[ImGuiCol_TabDimmed]             = ImVec4(0.082f, 0.094f, 0.114f, 1.00f);
  c[ImGuiCol_TabDimmedSelected]     = ImVec4(0.118f, 0.133f, 0.161f, 1.00f);

  c[ImGuiCol_DockingPreview]        = ImVec4(0.231f, 0.510f, 0.965f, 0.32f);
  c[ImGuiCol_DockingEmptyBg]        = Palette::kCanvasBg;

  c[ImGuiCol_ScrollbarBg]           = ImVec4(0.075f, 0.086f, 0.106f, 1.00f);
  c[ImGuiCol_ScrollbarGrab]         = ImVec4(0.208f, 0.231f, 0.275f, 1.00f);
  c[ImGuiCol_ScrollbarGrabHovered]  = ImVec4(0.282f, 0.318f, 0.380f, 1.00f);
  c[ImGuiCol_ScrollbarGrabActive]   = ImVec4(0.350f, 0.390f, 0.460f, 1.00f);

  c[ImGuiCol_TableHeaderBg]         = ImVec4(0.118f, 0.133f, 0.161f, 1.00f);
  c[ImGuiCol_TableRowBg]            = ImVec4(0.075f, 0.086f, 0.106f, 1.00f);
  c[ImGuiCol_TableRowBgAlt]         = ImVec4(0.086f, 0.098f, 0.118f, 1.00f);
}

ImVec4 GetRoleColor(PanelRole role) {
  switch (role) {
    case PanelRole::Spatial:
      return ImVec4(0.376f, 0.647f, 0.980f, 1.00f);
    case PanelRole::Telemetry:
      return ImVec4(0.180f, 0.765f, 0.533f, 1.00f);
    case PanelRole::Control:
      return ImVec4(0.918f, 0.686f, 0.188f, 1.00f);
    case PanelRole::Events:
      return ImVec4(0.610f, 0.640f, 0.690f, 1.00f);
  }
  return Palette::kAccentPrimary;
}

void DrawPanelHeaderBanner(PanelRole role, const char* title, const char* role_tag) {
  (void)role_tag;
  ImDrawList* dl = ImGui::GetWindowDrawList();
  const ImVec2 p = ImGui::GetCursorScreenPos();
  const float width = ImGui::GetContentRegionAvail().x;
  const float height = 22.0f;

  dl->AddRectFilled(
      p,
      ImVec2(p.x + width, p.y + height),
      ImGui::ColorConvertFloat4ToU32(Palette::kPanelHeaderBg),
      2.0f);
  dl->AddRectFilled(
      ImVec2(p.x + 4.0f, p.y + 4.0f),
      ImVec2(p.x + 7.0f, p.y + height - 4.0f),
      ImGui::ColorConvertFloat4ToU32(GetRoleColor(role)),
      1.0f);

  ImGui::Dummy(ImVec2(0.0f, 2.0f));
  ImGui::SetCursorPosX(ImGui::GetCursorPosX() + 13.0f);
  ImGui::TextUnformatted(title);
  ImGui::Dummy(ImVec2(0.0f, 2.0f));
  ImGui::Separator();
}

}  // namespace sheriff::ui