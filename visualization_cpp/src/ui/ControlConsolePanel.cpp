#include "ui/ControlConsolePanel.hpp"
#include "ui/Theme.hpp"
#include "imgui.h"

#include <nlohmann/json.hpp>
#include <algorithm>

namespace sheriff::ui {

void ControlConsolePanel::ResetDefaults() {
  u_max_ = 0.85f;
  w_ref_px_ = 180;
  capture_dist_m_ = 0.60f;
  capture_time_s_ = 3;
  pid_ = core::PidGains{};
}

void ControlConsolePanel::SendParametersCommand(core::TelemetryStore& store) const {
  nlohmann::json payload = {
      {"cmd", "SET_PARAMS"},
      {"u_max", u_max_},
      {"w_ref_px", w_ref_px_},
      {"capture_dist_m", capture_dist_m_},
      {"capture_time_s", capture_time_s_},
      {"pid",
       {
           {"kp", pid_.kp},
           {"ki", pid_.ki},
           {"kd", pid_.kd},
       }},
  };
  store.SendCommand(payload.dump());
}

void ControlConsolePanel::SendGimbalCommand(core::TelemetryStore& store) const {
  nlohmann::json payload = {
      {"cmd", "SET_GIMBAL"},
      {"pan_deg", manual_pan_deg_},
      {"override", manual_pan_override_},
  };
  store.SendCommand(payload.dump());
}

void ControlConsolePanel::SendAlertCommand(core::TelemetryStore& store) const {
  nlohmann::json payload = {
      {"cmd", "SET_ALERT"},
      {"al", manual_alert_ ? 1 : 0},
  };
  store.SendCommand(payload.dump());
}

void ControlConsolePanel::Render(core::TelemetryStore& store, const core::TelemetrySnapshot& snap) {
  // 1. Mission Action Buttons + Manual Strobe Test
  ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.09f, 0.34f, 0.23f, 1.00f));
  ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.12f, 0.44f, 0.30f, 1.00f));
  if (ImGui::Button("START", ImVec2(78.0f, 24.0f))) {
    manual_pan_override_ = false;
    store.SendCommand(R"({"cmd":"START_MISSION"})");
  }
  ImGui::PopStyleColor(2);

  ImGui::SameLine();
  ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.45f, 0.12f, 0.13f, 1.00f));
  ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.58f, 0.16f, 0.17f, 1.00f));
  if (ImGui::Button("STOP", ImVec2(68.0f, 24.0f))) {
    store.SendCommand(R"({"cmd":"STOP_MISSION"})");
  }
  ImGui::PopStyleColor(2);

  ImGui::SameLine();
  if (manual_alert_) {
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.50f, 0.33f, 0.08f, 1.00f));
  } else {
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.14f, 0.16f, 0.20f, 1.00f));
  }
  if (ImGui::Button(manual_alert_ ? "STROBE: ON" : "STROBE: OFF", ImVec2(98.0f, 24.0f))) {
    manual_alert_ = !manual_alert_;
    SendAlertCommand(store);
  }
  ImGui::PopStyleColor();

  ImGui::TextColored(Palette::kTextSecondary, "ACK:");
  ImGui::SameLine();
  ImGui::TextColored(Palette::kStatusOk, "%s", snap.last_ack.c_str());
  if (!snap.connection_error.empty()) {
    ImGui::SameLine();
    ImGui::TextColored(Palette::kStatusWarn, "| %s", snap.connection_error.c_str());
  }

  ImGui::Separator();

  // 2. Parameters (compact, no +/- bloat so labels and inputs never clip)
  if (ImGui::BeginTable("ParamGrid", 2, ImGuiTableFlags_SizingStretchSame)) {
    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(0);
    ImGui::TextColored(Palette::kTextSecondary, "Max Effort u_max [0.1-1.0]");
    ImGui::SetNextItemWidth(-1.0f);
    if (ImGui::InputFloat("##umax", &u_max_, 0.0f, 0.0f, "%.2f")) {
      u_max_ = std::clamp(u_max_, 0.10f, 1.00f);
    }

    ImGui::TableSetColumnIndex(1);
    ImGui::TextColored(Palette::kTextSecondary, "Target Width w_ref (px)");
    ImGui::SetNextItemWidth(-1.0f);
    if (ImGui::InputInt("##wref", &w_ref_px_, 0, 0)) {
      w_ref_px_ = std::clamp(w_ref_px_, 20, 640);
    }

    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(0);
    ImGui::TextColored(Palette::kTextSecondary, "Capture Dist (m)");
    ImGui::SetNextItemWidth(-1.0f);
    if (ImGui::InputFloat("##cap_dist", &capture_dist_m_, 0.0f, 0.0f, "%.2f")) {
      capture_dist_m_ = std::clamp(capture_dist_m_, 0.20f, 3.00f);
    }

    ImGui::TableSetColumnIndex(1);
    ImGui::TextColored(Palette::kTextSecondary, "Hold Time (s)");
    ImGui::SetNextItemWidth(-1.0f);
    if (ImGui::InputInt("##cap_time", &capture_time_s_, 0, 0)) {
      capture_time_s_ = std::clamp(capture_time_s_, 1, 15);
    }

    ImGui::EndTable();
  }

  // 3. PID Gains
  if (ImGui::BeginTable("PidGrid", 3, ImGuiTableFlags_SizingStretchSame)) {
    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(0);
    ImGui::TextColored(Palette::kTextSecondary, "Kp");
    ImGui::SetNextItemWidth(-1.0f);
    if (ImGui::InputFloat("##kp", &pid_.kp, 0.0f, 0.0f, "%.3f")) {
      pid_.kp = std::clamp(pid_.kp, 0.0f, 10.0f);
    }

    ImGui::TableSetColumnIndex(1);
    ImGui::TextColored(Palette::kTextSecondary, "Ki");
    ImGui::SetNextItemWidth(-1.0f);
    if (ImGui::InputFloat("##ki", &pid_.ki, 0.0f, 0.0f, "%.3f")) {
      pid_.ki = std::clamp(pid_.ki, 0.0f, 5.0f);
    }

    ImGui::TableSetColumnIndex(2);
    ImGui::TextColored(Palette::kTextSecondary, "Kd");
    ImGui::SetNextItemWidth(-1.0f);
    if (ImGui::InputFloat("##kd", &pid_.kd, 0.0f, 0.0f, "%.3f")) {
      pid_.kd = std::clamp(pid_.kd, 0.0f, 5.0f);
    }

    ImGui::EndTable();
  }

  ImGui::Spacing();
  if (ImGui::Button("Apply Gains")) {
    SendParametersCommand(store);
  }
  ImGui::SameLine();
  if (ImGui::Button("Reset")) {
    ResetDefaults();
    SendParametersCommand(store);
  }

  ImGui::Separator();

  // 4. Manual Pan Override
  if (ImGui::Checkbox("Manual Pan Override", &manual_pan_override_)) {
    SendGimbalCommand(store);
  }

  ImGui::BeginDisabled(!manual_pan_override_);
  const float reset_w = 52.0f;
  ImGui::SetNextItemWidth(std::max(80.0f, ImGui::GetContentRegionAvail().x - reset_w - 8.0f));
  if (ImGui::SliderFloat("##pan_slider", &manual_pan_deg_, -75.0f, 75.0f, "%.1f deg")) {
    SendGimbalCommand(store);
  }
  ImGui::SameLine();
  if (ImGui::Button("0 deg", ImVec2(reset_w, 0.0f))) {
    manual_pan_deg_ = 0.0f;
    SendGimbalCommand(store);
  }
  ImGui::EndDisabled();
}

}  // namespace sheriff::ui