#include "ui/ControlConsolePanel.hpp"
#include "ui/Theme.hpp"
#include "imgui.h"

#include <nlohmann/json.hpp>
#include <algorithm>

namespace sheriff::ui {

void ControlConsolePanel::ResetDefaults() {
  vmax_ = 0.85f;
  w_ref_px_ = 180;
  capture_dist_m_ = 0.60f;
  capture_time_s_ = 3;
  servo_pid_ = core::PidGains{0.45f, 0.02f, 0.08f};
  steer_pid_ = core::PidGains{0.60f, 0.01f, 0.12f};
  speed_pid_ = core::PidGains{0.80f, 0.05f, 0.04f};
  s_active_capture_dist_m_.store(capture_dist_m_, std::memory_order_relaxed);
}

void ControlConsolePanel::SendParametersCommand(core::TelemetryStore& store) {
  s_active_capture_dist_m_.store(capture_dist_m_, std::memory_order_relaxed);
  // Exact match with server/schemas.py -> TuneParams (extra="forbid")
  nlohmann::json payload = {
      {"cmd_id", NextCmdId()},
      {"type", "TUNE_PARAMS"},
      {"servo_pid", {servo_pid_.kp, servo_pid_.ki, servo_pid_.kd}},
      {"steer_pid", {steer_pid_.kp, steer_pid_.ki, steer_pid_.kd}},
      {"speed_pid", {speed_pid_.kp, speed_pid_.ki, speed_pid_.kd}},
      {"vmax", vmax_},
      {"w_ref", static_cast<float>(w_ref_px_)},
      {"capture_dist_m", capture_dist_m_},
      {"capture_time_s", capture_time_s_},
  };
  store.SendCommand(payload.dump());
}

void ControlConsolePanel::Render(core::TelemetryStore& store, const core::TelemetrySnapshot& snap) {
  // 1. Mission Action Buttons (schemas.py -> Command: action = "START_MISSION" | "STOP")
  ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.06f, 0.54f, 0.34f, 1.00f));
  ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.05f, 0.46f, 0.29f, 1.00f));
  ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.00f, 1.00f, 1.00f, 1.00f));
  if (ImGui::Button("START", ImVec2(86.0f, 28.0f))) {
    nlohmann::json cmd = {
        {"cmd_id", NextCmdId()},
        {"type", "COMMAND"},
        {"action", "START_MISSION"},
    };
    store.SendCommand(cmd.dump());
  }
  ImGui::PopStyleColor(3);

  ImGui::SameLine();
  ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.80f, 0.18f, 0.18f, 1.00f));
  ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.70f, 0.14f, 0.14f, 1.00f));
  ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.00f, 1.00f, 1.00f, 1.00f));
  if (ImGui::Button("STOP", ImVec2(76.0f, 28.0f))) {
    nlohmann::json cmd = {
        {"cmd_id", NextCmdId()},
        {"type", "COMMAND"},
        {"action", "STOP"},
    };
    store.SendCommand(cmd.dump());
  }
  ImGui::PopStyleColor(3);

  // Strobe test is SIM-only so LIVE WS never sends unschematized JSON (extra="forbid")
  ImGui::SameLine();
  const bool is_sim = (snap.source == core::TelemetrySource::Sim);
  ImGui::BeginDisabled(!is_sim);
  if (local_strobe_test_) {
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.85f, 0.52f, 0.05f, 1.00f));
    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.00f, 1.00f, 1.00f, 1.00f));
  } else {
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.92f, 0.93f, 0.95f, 1.00f));
    ImGui::PushStyleColor(ImGuiCol_Text, Palette::kTextPrimary);
  }
  if (ImGui::Button(local_strobe_test_ ? "SIM STROBE: ON" : "SIM STROBE: OFF", ImVec2(138.0f, 28.0f))) {
    local_strobe_test_ = !local_strobe_test_;
    nlohmann::json sim_cmd = {
        {"type", "SIM_STROBE"},
        {"al", local_strobe_test_ ? 1 : 0},
    };
    store.SendCommand(sim_cmd.dump());
  }
  ImGui::PopStyleColor(2);
  ImGui::EndDisabled();

  ImGui::TextColored(Palette::kTextSecondary, "ACK:");
  ImGui::SameLine();
  ImGui::TextColored(snap.last_ack_ok ? Palette::kStatusOk : Palette::kStatusDanger, "%s", snap.last_ack.c_str());
  if (!snap.connection_error.empty()) {
    ImGui::SameLine();
    ImGui::TextColored(Palette::kStatusWarn, "| %s", snap.connection_error.c_str());
  }

  ImGui::Separator();

  // 2. TuneParams Fields (Max Speed removed from UI)
  if (ImGui::BeginTable("ParamGrid", 3, ImGuiTableFlags_SizingStretchSame)) {
    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(0);
    ImGui::TextColored(Palette::kTextSecondary, "Target Width (px)");
    ImGui::SetNextItemWidth(-1.0f);
    if (ImGui::InputInt("##wref", &w_ref_px_, 0, 0)) {
      w_ref_px_ = std::clamp(w_ref_px_, 20, 640);
    }

    ImGui::TableSetColumnIndex(1);
    ImGui::TextColored(Palette::kTextSecondary, "Capture Dist (m)");
    ImGui::SetNextItemWidth(-1.0f);
    if (ImGui::InputFloat("##cap_dist", &capture_dist_m_, 0.0f, 0.0f, "%.2f")) {
      capture_dist_m_ = std::clamp(capture_dist_m_, 0.20f, 3.00f);
    }

    ImGui::TableSetColumnIndex(2);
    ImGui::TextColored(Palette::kTextSecondary, "Hold Time (s)");
    ImGui::SetNextItemWidth(-1.0f);
    if (ImGui::InputInt("##cap_time", &capture_time_s_, 0, 0)) {
      capture_time_s_ = std::clamp(capture_time_s_, 1, 15);
    }

    ImGui::EndTable();
  }

  ImGui::Spacing();

  // 3. PID Gains Selector (servo_pid, steer_pid, speed_pid)
  auto pid_tab_btn = [&](const char* label, int idx) {
    const bool selected = (active_pid_tab_ == idx);
    if (selected) {
      ImGui::PushStyleColor(ImGuiCol_Button, Palette::kAccentPrimary);
      ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.00f, 1.00f, 1.00f, 1.00f));
    }
    if (ImGui::Button(label, ImVec2(90.0f, 24.0f))) active_pid_tab_ = idx;
    if (selected) ImGui::PopStyleColor(2);
  };
  pid_tab_btn("Servo PID", 0);
  ImGui::SameLine();
  pid_tab_btn("Steer PID", 1);
  ImGui::SameLine();
  pid_tab_btn("Speed PID", 2);

  core::PidGains* active_gains =
      (active_pid_tab_ == 0) ? &servo_pid_ : ((active_pid_tab_ == 1) ? &steer_pid_ : &speed_pid_);

  if (ImGui::BeginTable("PidGrid", 3, ImGuiTableFlags_SizingStretchSame)) {
    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(0);
    ImGui::TextColored(Palette::kTextSecondary, "Kp");
    ImGui::SetNextItemWidth(-1.0f);
    if (ImGui::InputFloat("##kp", &active_gains->kp, 0.0f, 0.0f, "%.3f")) {
      active_gains->kp = std::clamp(active_gains->kp, 0.0f, 10.0f);
    }

    ImGui::TableSetColumnIndex(1);
    ImGui::TextColored(Palette::kTextSecondary, "Ki");
    ImGui::SetNextItemWidth(-1.0f);
    if (ImGui::InputFloat("##ki", &active_gains->ki, 0.0f, 0.0f, "%.3f")) {
      active_gains->ki = std::clamp(active_gains->ki, 0.0f, 5.0f);
    }

    ImGui::TableSetColumnIndex(2);
    ImGui::TextColored(Palette::kTextSecondary, "Kd");
    ImGui::SetNextItemWidth(-1.0f);
    if (ImGui::InputFloat("##kd", &active_gains->kd, 0.0f, 0.0f, "%.3f")) {
      active_gains->kd = std::clamp(active_gains->kd, 0.0f, 5.0f);
    }

    ImGui::EndTable();
  }

  ImGui::Spacing();
  if (ImGui::Button("Apply Gains", ImVec2(108.0f, 26.0f))) {
    SendParametersCommand(store);
  }
  ImGui::SameLine();
  if (ImGui::Button("Reset", ImVec2(76.0f, 26.0f))) {
    ResetDefaults();
    SendParametersCommand(store);
  }
}

}  // namespace sheriff::ui
