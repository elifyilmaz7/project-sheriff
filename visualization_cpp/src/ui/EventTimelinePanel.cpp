#include "ui/EventTimelinePanel.hpp"
#include "ui/Theme.hpp"
#include "imgui.h"

#include <string>

namespace sheriff::ui {

namespace {
void DrawPhaseBadge(const std::string& label) {
  ImVec4 bg(0.91f, 0.93f, 0.95f, 1.00f);
  ImVec4 fg(0.24f, 0.28f, 0.34f, 1.00f);

  if (label == "PURSUIT" || label == "APPROACH" || label == "TARGET_FOUND" ||
      label == "LINK_OK" || label == "ACK_OK") {
    bg = ImVec4(0.85f, 0.96f, 0.90f, 1.00f);
    fg = Palette::kStatusOk;
  } else if (label == "ACQUIRE" || label == "ALIGN" || label == "DOCUMENT" ||
             label == "TARGET_STOPPED") {
    bg = ImVec4(0.86f, 0.92f, 0.99f, 1.00f);
    fg = Palette::kAccentPrimary;
  } else if (label == "NOTIFY" || label == "CAPTURE_LOGGED" || label == "OBSTACLE_STOP" ||
             label == "LOW_BATTERY") {
    bg = ImVec4(0.99f, 0.94f, 0.83f, 1.00f);
    fg = Palette::kStatusWarn;
  } else if (label == "LOST" || label == "TARGET_LOST" || label == "LINK_LOST" ||
             label == "LINK_DROP" || label == "WATCHDOG_TRIP" || label == "ACK_REJECT") {
    bg = ImVec4(0.99f, 0.88f, 0.88f, 1.00f);
    fg = Palette::kStatusDanger;
  }

  const ImVec2 text_size = ImGui::CalcTextSize(label.c_str());
  const float pad_x = 6.0f;
  const float pad_y = 1.5f;
  const ImVec2 pos = ImGui::GetCursorScreenPos();
  const ImVec2 box_max(pos.x + text_size.x + pad_x * 2.0f, pos.y + text_size.y + pad_y * 2.0f);

  ImDrawList* dl = ImGui::GetWindowDrawList();
  dl->AddRectFilled(pos, box_max, ImGui::ColorConvertFloat4ToU32(bg), 2.0f);
  dl->AddRect(pos, box_max, ImGui::ColorConvertFloat4ToU32(ImVec4(fg.x, fg.y, fg.z, 0.45f)), 2.0f);
  dl->AddText(ImVec2(pos.x + pad_x, pos.y + pad_y), ImGui::ColorConvertFloat4ToU32(fg), label.c_str());

  ImGui::Dummy(ImVec2(text_size.x + pad_x * 2.0f, text_size.y + pad_y * 2.0f));
}
}  // namespace

void EventTimelinePanel::Render(core::TelemetryStore& store) {
  const auto events = store.GetEventsCopy();

  ImGui::TextColored(Palette::kTextSecondary, "Events (%zu)", events.size());

  const float btn_w = 70.0f;
  const float right_x = ImGui::GetWindowWidth() - btn_w - 10.0f;
  if (right_x > ImGui::GetCursorPosX() + 10.0f) {
    ImGui::SameLine(right_x);
  } else {
    ImGui::SameLine();
  }

  if (ImGui::Button("Clear", ImVec2(btn_w, 0.0f))) {
    store.ClearEvents();
  }

  ImGui::Spacing();

  constexpr ImGuiTableFlags kTableFlags =
      ImGuiTableFlags_RowBg |
      ImGuiTableFlags_BordersInnerH |
      ImGuiTableFlags_ScrollY |
      ImGuiTableFlags_SizingStretchProp;

  if (ImGui::BeginTable("FsmEventTable", 3, kTableFlags, ImVec2(0.0f, 0.0f))) {
    ImGui::TableSetupColumn("Time", ImGuiTableColumnFlags_WidthFixed, 72.0f);
    ImGui::TableSetupColumn("Transition / Event", ImGuiTableColumnFlags_WidthStretch, 1.0f);
    ImGui::TableSetupColumn("Status", ImGuiTableColumnFlags_WidthFixed, 146.0f);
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