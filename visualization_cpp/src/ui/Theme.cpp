#include "ui/Theme.hpp"

namespace sheriff::ui {

void ApplyNavyGlassTheme() {
  ImGuiStyle& style = ImGui::GetStyle();

  style.WindowRounding       = 8.0f;
  style.ChildRounding        = 6.0f;
  style.FrameRounding        = 5.0f;
  style.PopupRounding        = 6.0f;
  style.ScrollbarRounding    = 4.0f;
  style.GrabRounding         = 4.0f;
  style.TabRounding          = 5.0f;

  style.WindowBorderSize     = 1.5f;
  style.ChildBorderSize      = 1.0f;
  style.PopupBorderSize      = 1.2f;
  style.FrameBorderSize      = 1.0f;
  style.TabBorderSize        = 1.0f;

  style.WindowPadding        = ImVec2(10.0f, 10.0f);
  style.FramePadding         = ImVec2(8.0f, 4.0f);
  style.ItemSpacing          = ImVec2(8.0f, 6.0f);
  style.ItemInnerSpacing     = ImVec2(6.0f, 4.0f);
  style.DockingSeparatorSize = 4.0f;

  ImVec4* c = style.Colors;
  c[ImGuiCol_Text]                  = Palette::kTextPrimary;
  c[ImGuiCol_TextDisabled]          = Palette::kTextSecondary;
  c[ImGuiCol_WindowBg]              = Palette::kPanelBg;
  c[ImGuiCol_ChildBg]               = Palette::kSubcardBg;
  c[ImGuiCol_PopupBg]               = ImVec4(0.043f, 0.078f, 0.153f, 0.97f);
  c[ImGuiCol_Border]                = Palette::kBorderSubtle;
  c[ImGuiCol_BorderShadow]          = ImVec4(0.00f, 0.00f, 0.00f, 0.45f);

  c[ImGuiCol_FrameBg]               = ImVec4(0.055f, 0.102f, 0.196f, 0.85f);
  c[ImGuiCol_FrameBgHovered]        = ImVec4(0.090f, 0.165f, 0.310f, 0.92f);
  c[ImGuiCol_FrameBgActive]         = ImVec4(0.125f, 0.225f, 0.415f, 0.96f);

  c[ImGuiCol_TitleBg]               = Palette::kBarBg;
  c[ImGuiCol_TitleBgActive]         = Palette::kPanelHeaderBg;
  c[ImGuiCol_TitleBgCollapsed]      = Palette::kBarBg;
  c[ImGuiCol_MenuBarBg]             = Palette::kBarBg;

  c[ImGuiCol_Button]                = ImVec4(0.082f, 0.149f, 0.278f, 0.82f);
  c[ImGuiCol_ButtonHovered]         = ImVec4(0.145f, 0.267f, 0.490f, 0.92f);
  c[ImGuiCol_ButtonActive]          = Palette::kAccentPrimary;

  c[ImGuiCol_Header]                = ImVec4(0.110f, 0.204f, 0.376f, 0.78f);
  c[ImGuiCol_HeaderHovered]         = ImVec4(0.165f, 0.302f, 0.545f, 0.88f);
  c[ImGuiCol_HeaderActive]          = Palette::kAccentPrimary;

  c[ImGuiCol_Separator]             = Palette::kBorderSubtle;
  c[ImGuiCol_SeparatorHovered]      = Palette::kAccentHover;
  c[ImGuiCol_SeparatorActive]       = Palette::kAccentPrimary;

  c[ImGuiCol_Tab]                   = ImVec4(0.055f, 0.102f, 0.196f, 0.90f);
  c[ImGuiCol_TabHovered]            = ImVec4(0.155f, 0.285f, 0.515f, 0.95f);
  c[ImGuiCol_TabSelected]           = ImVec4(0.115f, 0.220f, 0.415f, 1.00f);
  c[ImGuiCol_TabSelectedOverline]   = Palette::kAccentHover;
  c[ImGuiCol_TabDimmed]             = ImVec4(0.039f, 0.075f, 0.145f, 0.88f);
  c[ImGuiCol_TabDimmedSelected]     = ImVec4(0.085f, 0.160f, 0.305f, 0.95f);

  c[ImGuiCol_DockingPreview]        = ImVec4(0.231f, 0.510f, 0.965f, 0.42f);
  c[ImGuiCol_DockingEmptyBg]        = Palette::kCanvasBg;

  c[ImGuiCol_ScrollbarBg]           = ImVec4(0.025f, 0.045f, 0.090f, 0.65f);
  c[ImGuiCol_ScrollbarGrab]         = ImVec4(0.230f, 0.350f, 0.560f, 0.65f);
  c[ImGuiCol_ScrollbarGrabHovered]  = ImVec4(0.340f, 0.500f, 0.780f, 0.85f);
  c[ImGuiCol_ScrollbarGrabActive]   = Palette::kAccentHover;
}

ImVec4 GetRoleColor(PanelRole role) {
  switch (role) {
    case PanelRole::Spatial:
      return ImVec4(0.376f, 0.647f, 0.980f, 1.00f); // #60a5fa
    case PanelRole::Telemetry:
      return ImVec4(0.204f, 0.827f, 0.600f, 1.00f); // #34d399
    case PanelRole::Control:
      return ImVec4(0.984f, 0.749f, 0.141f, 1.00f); // #fbbf24
    case PanelRole::Events:
      return ImVec4(0.655f, 0.545f, 0.980f, 1.00f); // #a78bfa
  }
  return Palette::kAccentPrimary;
}

void DrawPanelHeaderBanner(PanelRole role, const char* title, const char* role_tag) {
  ImDrawList* dl = ImGui::GetWindowDrawList();
  const ImVec2 p = ImGui::GetCursorScreenPos();
  const float width = ImGui::GetContentRegionAvail().x;
  const float height = 26.0f;

  // Top specular glass highlight and role accent bar
  dl->AddRectFilled(
      p,
      ImVec2(p.x + width, p.y + height),
      ImGui::ColorConvertFloat4ToU32(ImVec4(0.065f, 0.118f, 0.220f, 0.75f)),
      4.0f);
  dl->AddRectFilled(
      ImVec2(p.x + 6.0f, p.y + 5.0f),
      ImVec2(p.x + 10.0f, p.y + height - 5.0f),
      ImGui::ColorConvertFloat4ToU32(GetRoleColor(role)),
      2.0f);

  ImGui::Dummy(ImVec2(0.0f, 3.0f));
  ImGui::SetCursorPosX(ImGui::GetCursorPosX() + 16.0f);
  ImGui::TextUnformatted(title);
  ImGui::SameLine();
  ImGui::TextColored(Palette::kTextSecondary, "[%s]", role_tag);
  ImGui::Dummy(ImVec2(0.0f, 4.0f));
  ImGui::Separator();
}

}  // namespace sheriff::ui