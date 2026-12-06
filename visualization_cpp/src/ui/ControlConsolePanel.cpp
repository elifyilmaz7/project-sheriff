#include "ui/ControlConsolePanel.hpp"
#include "ui/Theme.hpp"
#include "imgui.h"

#include <nlohmann/json.hpp>
#include <algorithm>

namespace sheriff::ui {

void ControlConsolePanel::ResetDefaults() {
  vmax_mps_ = 0.95f;
  w_ref_px_ = 180;
  capture_dist_m_ = 0.50f;
  capture_time_s_ = 3;
  pid_ = core::PidGains{};
}

void ControlConsolePanel::SendParametersCommand(core::TelemetryStore& store) const {
  nlohmann::json payload = {
      {"cmd", "SET_PARAMS"},
      {"vmax", vmax_mps_},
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

void ControlConsolePanel::Render(core::TelemetryStore& store, const core::TelemetrySnapshot& snap) {
  ImGui::TextColored(
      Palette::kTextSecondary,
      "Mission execution commands, controller gains (Kp, Ki, Kd), and manual gimbal override.");
  ImGui::Spacing();

  // 1. Mission Execution & ACK Box
  ImGui::PushStyleColor(ImGuiCol_ChildBg, Palette::kSubcardBg);
  ImGui::BeginChild("MissionExecBox", ImVec2(0.0f, 68.0f), true);

  ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.07f, 0.34f, 0.24f, 0.92f));
  ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.10f, 0.45f, 0.32f, 1.00f));
  ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.85f, 1.00f, 0.93f, 1.00f));
  if (ImGui::Button("START MISSION", ImVec2(128.0f, 26.0f))) {
    manual_pan_override_ = false;
    store.SendCommand(R"({"cmd":"START_MISSION"})");
  }
  ImGui::PopStyleColor(3);

  ImGui::SameLine();

  ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.38f, 0.11f, 0.13f, 0.92f));
  ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.50f, 0.15f, 0.17f, 1.00f));
  ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.00f, 0.88f, 0.88f, 1.00f));
  if (ImGui::Button("STOP MISSION", ImVec2(120.0f, 26.0f))) {
    store.SendCommand(R"({"cmd":"STOP_MISSION"})");
  }
  ImGui::PopStyleColor(3);

  ImGui::TextColored(Palette::kTextSecondary, "COMMAND ACK:");
  ImGui::SameLine();
  ImGui::TextColored(Palette::kStatusOk, "%s", snap.last_ack.c_str());

  if (!snap.connection_error.empty()) {
    ImGui::SameLine();
    ImGui::TextColored(Palette::kStatusWarn, " | %s", snap.connection_error.c_str());
  }

  ImGui::EndChild();
  ImGui::PopStyleColor();

  // 2. Controller Parameters & PID Gains
  ImGui::PushStyleColor(ImGuiCol_ChildBg, Palette::kSubcardBg);
  ImGui::BeginChild("ControllerGainsBox", ImVec2(0.0f, 168.0f), true);

  ImGui::TextColored(Palette::kAccentHover, "CONTROLLER PARAMETERS & PID GAINS");
  ImGui::Spacing();

  if (ImGui::BeginTable("ParamGrid", 2, ImGuiTableFlags_SizingStretchSame)) {
    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(0);
    ImGui::TextColored(Palette::kTextSecondary, "Vmax (m/s) [0.05 - 2.0]");
    ImGui::SetNextItemWidth(-1.0f);
    if (ImGui::InputFloat("##vmax", &vmax_mps_, 0.05f, 0.10f, "%.2f")) {
      vmax_mps_ = std::clamp(vmax_mps_, 0.05f, 2.0f);
    }

    ImGui::TableSetColumnIndex(1);
    ImGui::TextColored(Palette::kTextSecondary, "Target Width w_ref (px)");
    ImGui::SetNextItemWidth(-1.0f);
    if (ImGui::InputInt("##wref", &w_ref_px_, 10, 25)) {
      w_ref_px_ = std::clamp(w_ref_px_, 20, 640);
    }

    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(0);
    ImGui::TextColored(Palette::kTextSecondary, "Capture Dist (m) [0.2 - 3.0]");
    ImGui::SetNextItemWidth(-1.0f);
    if (ImGui::InputFloat("##cap_dist", &capture_dist_m_, 0.05f, 0.10f, "%.2f")) {
      capture_dist_m_ = std::clamp(capture_dist_m_, 0.20f, 3.00f);
    }

    ImGui::TableSetColumnIndex(1);
    ImGui::TextColored(Palette::kTextSecondary, "Capture Time (s) [1 - 15]");
    ImGui::SetNextItemWidth(-1.0f);
    if (ImGui::InputInt("##cap_time", &capture_time_s_, 1, 2)) {
      capture_time_s_ = std::clamp(capture_time_s_, 1, 15);
    }

    ImGui::EndTable();
  }

  ImGui::Spacing();
  if (ImGui::BeginTable("PidGrid", 3, ImGuiTableFlags_SizingStretchSame)) {
    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(0);
    ImGui::TextColored(Palette::kTextSecondary, "Kp");
    ImGui::SetNextItemWidth(-1.0f);
    if (ImGui::InputFloat("##kp", &pid_.kp, 0.01f, 0.05f, "%.3f")) {
      pid_.kp = std::clamp(pid_.kp, 0.0f, 10.0f);
    }

    ImGui::TableSetColumnIndex(1);
    ImGui::TextColored(Palette::kTextSecondary, "Ki");
    ImGui::SetNextItemWidth(-1.0f);
    if (ImGui::InputFloat("##ki", &pid_.ki, 0.005f, 0.02f, "%.3f")) {
      pid_.ki = std::clamp(pid_.ki, 0.0f, 5.0f);
    }

    ImGui::TableSetColumnIndex(2);
    ImGui::TextColored(Palette::kTextSecondary, "Kd");
    ImGui::SetNextItemWidth(-1.0f);
    if (ImGui::InputFloat("##kd", &pid_.kd, 0.01f, 0.05f, "%.3f")) {
      pid_.kd = std::clamp(pid_.kd, 0.0f, 5.0f);
    }

    ImGui::EndTable();
  }

  ImGui::Spacing();
  if (ImGui::Button("APPLY PARAMETERS & GAINS")) {
    SendParametersCommand(store);
  }
  ImGui::SameLine();
  if (ImGui::Button("Reset Defaults")) {
    ResetDefaults();
    SendParametersCommand(store);
  }

  ImGui::EndChild();
  ImGui::PopStyleColor();

  // 3. Manual Gimbal Override
  ImGui::PushStyleColor(ImGuiCol_ChildBg, Palette::kSubcardBg);
  ImGui::BeginChild("GimbalOverrideBox", ImVec2(0.0f, 0.0f), true);

  if (ImGui::Checkbox("Manual Gimbal Pan Override", &manual_pan_override_)) {
    SendGimbalCommand(store);
  }

  ImGui::BeginDisabled(!manual_pan_override_);
  ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - 102.0f);
  if (ImGui::SliderFloat("##pan_slider", &manual_pan_deg_, -75.0f, 75.0f, "Pan: %.1f deg")) {
    SendGimbalCommand(store);
  }
  ImGui::SameLine();
  if (ImGui::Button("Center (0 deg)", ImVec2(94.0f, 0.0f))) {
    manual_pan_deg_ = 0.0f;
    SendGimbalCommand(store);
  }
  ImGui::EndDisabled();

  ImGui::EndChild();
  ImGui::PopStyleColor();
}

}  // namespace sheriff::ui