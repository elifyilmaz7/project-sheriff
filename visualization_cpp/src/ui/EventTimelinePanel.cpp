#include "ui/EventTimelinePanel.hpp"
#include "ui/Theme.hpp"
#include "imgui.h"

#include <string>

namespace sheriff::ui {

namespace {
void DrawPhaseBadge(const std::string& phase) {
  ImVec4 bg(0.12f, 0.20f, 0.36f, 0.90f);
  ImVec4 fg(0.85f, 0.91f, 1.00f, 1.00f);

  if (phase == "PURSUIT") {
    bg = ImVec4(0.06f, 0.30f, 0.22f, 0.95f);
    fg = ImVec4(0.204f, 0.827f, 0.600f, 1.00f);  // #34d399
  } else if (phase == "ACQUIRE") {
    bg = ImVec4(0.08f, 0.25f, 0.38f, 0.95f);
    fg = ImVec4(0.220f, 0.741f, 0.973f, 1.00f);  // #38bdf8
  } else if (phase == "NOTIFY") {
    bg = ImVec4(0.35f, 0.22f, 0.05f, 0.95f);
    fg = ImVec4(0.984f, 0.749f, 0.141f, 1.00f);  // #fbbf24
  } else if (phase == "LINK_DROP") {
    bg = ImVec4(0.36f, 0.10f, 0.12f, 0.95f);
    fg = ImVec4(0.973f, 0.443f, 0.443f, 1.00f);  // #f87171
  } else if (phase == "PATROL") {
    bg = ImVec4(0.11f, 0.19f, 0.35f, 0.95f);
    fg = ImVec4(0.576f, 0.773f, 0.992f, 1.00f);  // #93c5fd
  }

  const ImVec2 text_size = ImGui::CalcTextSize(phase.c_str());
  const float pad_x = 8.0f;
  const float pad_y = 2.0f;
  const ImVec2 pos = ImGui::GetCursorScreenPos();
  const ImVec2 box_max(pos.x + text_size.x + pad_x * 2.0f, pos.y + text_size.y + pad_y * 2.0f);

  ImDrawList* dl = ImGui::GetWindowDrawList();
  dl->AddRectFilled(pos, box_max, ImGui::ColorConvertFloat4ToU32(bg), 4.0f);
  dl->AddRect(pos, box_max, ImGui::ColorConvertFloat4ToU32(ImVec4(fg.x, fg.y, fg.z, 0.45f)), 4.0f);
  dl->AddText(ImVec2(pos.x + pad_x, pos.y + pad_y), ImGui::ColorConvertFloat4ToU32(fg), phase.c_str());

  ImGui::Dummy(ImVec2(text_size.x + pad_x * 2.0f, text_size.y + pad_y * 2.0f));
}
}  // namespace

void EventTimelinePanel::Render(core::TelemetryStore& store) {
  const auto events = store.GetEventsCopy();

  ImGui::TextColored(
      Palette::kTextSecondary,
      "State transitions & mission events (%zu)",
      events.size());

  const float btn_w = 78.0f;
  const float right_x = ImGui::GetWindowWidth() - btn_w - 14.0f;
  if (right_x > ImGui::GetCursorPosX() + 10.0f) {
    ImGui::SameLine(right_x);
  } else {
    ImGui::SameLine();
  }

  if (ImGui::Button("Clear Log", ImVec2(btn_w, 0.0f))) {
    store.ClearEvents();
  }

  ImGui::Spacing();

  constexpr ImGuiTableFlags kTableFlags =
      ImGuiTableFlags_RowBg |
      ImGuiTableFlags_BordersInnerH |
      ImGuiTableFlags_ScrollY |
      ImGuiTableFlags_SizingStretchProp;

  if (ImGui::BeginTable("FsmEventTable", 3, kTableFlags, ImVec2(0.0f, 0.0f))) {
    ImGui::TableSetupColumn("Time", ImGuiTableColumnFlags_WidthFixed, 62.0f);
    ImGui::TableSetupColumn("Detail", ImGuiTableColumnFlags_WidthStretch, 1.0f);
    ImGui::TableSetupColumn("State", ImGuiTableColumnFlags_WidthFixed, 92.0f);
    ImGui::TableHeadersRow();

    for (const auto& ev : events) {
      ImGui::TableNextRow();

      ImGui::TableSetColumnIndex(0);
      ImGui::TextColored(Palette::kTextSecondary, "%.2fs", ev.t);

      ImGui::TableSetColumnIndex(1);
      ImGui::Text("%s -> %s", ev.from_phase.c_str(), ev.to_phase.c_str());
      if (!ev.note.empty()) {
        ImGui::TextColored(Palette::kTextSecondary, "%s", ev.note.c_str());
      }

      ImGui::TableSetColumnIndex(2);
      DrawPhaseBadge(ev.to_phase);
    }

    ImGui::EndTable();
  }
}

}  // namespace sheriff::ui