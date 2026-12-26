#include "ui/ControlConsolePanel.hpp"
#include "ui/Theme.hpp"
#include "imgui.h"

#include <nlohmann/json.hpp>
#include <algorithm>
#include <cstdio>

namespace sheriff::ui {

namespace {
ImVec4 PhaseColor(const std::string& phase) {
  if (phase == "PURSUIT" || phase == "APPROACH") return Palette::kStatusOk;
  if (phase == "ACQUIRE" || phase == "ALIGN" || phase == "DOCUMENT") return Palette::kAccentPrimary;
  if (phase == "NOTIFY") return Palette::kStatusWarn;
  if (phase == "LOST") return Palette::kStatusDanger;
  return Palette::kTextPrimary;
}

ImVec4 TofColor(int mm) {
  if (mm <= 0 || mm > 2000) return Palette::kTextSecondary;
  if (mm < 300) return Palette::kStatusDanger;
  if (mm < 600) return Palette::kStatusWarn;
  return Palette::kStatusOk;
}
}  // namespace

void ControlConsolePanel::ResetDefaults() {
  servo_pid_ = {0.18f, 0.00f, 0.00f};
  steer_pid_ = {1.60f, 0.00f, 0.08f};
  speed_pid_ = {0.22f, 0.00f, 0.00f};
  w_ref_px_ = 190;
  capture_dist_m_ = 0.60f;
  capture_time_s_ = 1;
  s_active_capture_dist_m_.store(capture_dist_m_, std::memory_order_relaxed);
}

void ControlConsolePanel::SendStopCommand(core::TelemetryStore& store) {
  nlohmann::json cmd = {
      {"cmd_id", NextCmdId()},
      {"type", "COMMAND"},
      {"action", "STOP"},
  };
  store.SendCommand(cmd.dump());
}

void ControlConsolePanel::SendParametersCommand(core::TelemetryStore& store) {
  s_active_capture_dist_m_.store(capture_dist_m_, std::memory_order_relaxed);
  nlohmann::json payload = {
      {"cmd_id", NextCmdId()},
      {"type", "TUNE_PARAMS"},
      {"servo_pid", {servo_pid_[0], servo_pid_[1], servo_pid_[2]}},
      {"steer_pid", {steer_pid_[0], steer_pid_[1], steer_pid_[2]}},
      {"speed_pid", {speed_pid_[0], speed_pid_[1], speed_pid_[2]}},
      {"w_ref", static_cast<float>(w_ref_px_)},
      {"capture_dist_m", capture_dist_m_},
      {"capture_time_s", capture_time_s_},
  };
  store.SendCommand(payload.dump());
}

void ControlConsolePanel::RenderStatusSummary(const core::TelemetrySnapshot& snap) {
  ImGui::TextColored(Palette::kTextSecondary, "Vehicle Status");
  ImGui::Spacing();

  constexpr ImGuiTableFlags kFlags =
      ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_SizingStretchProp;

  if (ImGui::BeginTable("StatusSummaryTable", 2, kFlags)) {
    ImGui::TableSetupColumn("Key", ImGuiTableColumnFlags_WidthFixed, 168.0f);
    ImGui::TableSetupColumn("Val", ImGuiTableColumnFlags_WidthStretch);

    auto row_label = [](const char* key) {
      ImGui::TableNextRow();
      ImGui::TableSetColumnIndex(0);
      ImGui::TextColored(Palette::kTextSecondary, "%s", key);
      ImGui::TableSetColumnIndex(1);
    };

    if (!snap.latest) {
      row_label("State");
      ImGui::TextColored(Palette::kTextSecondary, "Waiting for telemetry...");
      ImGui::EndTable();
      return;
    }

    const auto& p = *snap.latest;

    row_label("Phase");
    ImGui::TextColored(PhaseColor(p.phase), "%s", p.phase.c_str());
    if (p.capture_count_s > 0) {
      ImGui::SameLine();
      ImGui::TextColored(Palette::kTextSecondary, "(hold %ds)", p.capture_count_s);
    }

    row_label("Target");
    const ImVec4 lock_col = (p.lock_state == "LOCKED")
                                ? Palette::kStatusOk
                                : (p.lock_state == "KALMAN" ? Palette::kStatusWarn : Palette::kTextSecondary);
    ImGui::TextColored(lock_col, "%s", p.lock_state.c_str());
    if (p.target_dist_m.has_value()) {
      ImGui::SameLine();
      ImGui::Text(" | %.2f m", *p.target_dist_m);
    }

    row_label("Detection");
    if (p.w_px.has_value() || p.conf.has_value()) {
      char det_buf[64];
      if (p.w_px.has_value() && p.conf.has_value()) {
        std::snprintf(det_buf, sizeof(det_buf), "w=%.0f px | conf=%.0f%%", *p.w_px, *p.conf * 100.0);
      } else if (p.w_px.has_value()) {
        std::snprintf(det_buf, sizeof(det_buf), "w=%.0f px", *p.w_px);
      } else {
        std::snprintf(det_buf, sizeof(det_buf), "conf=%.0f%%", *p.conf * 100.0);
      }
      ImGui::TextUnformatted(det_buf);
    } else {
      ImGui::TextColored(Palette::kTextSecondary, "--");
    }

    row_label("Camera Pan");
    if (p.err_x.has_value()) {
      ImGui::Text("%.1f deg  (err %.0f px)", p.pan_deg, *p.err_x);
    } else {
      ImGui::Text("%.1f deg", p.pan_deg);
    }

    if (p.target_heading_deg.has_value()) {
      row_label("Target Heading");
      ImGui::Text("%.1f deg", *p.target_heading_deg);
    }

    row_label("Drive (L / R)");
    ImGui::Text("%.0f%% / %.0f%%", p.wheel_l, p.wheel_r);

    row_label("ToF (L / C / R)");
    auto draw_tof = [](int mm) {
      if (mm <= 0 || mm > 2000) {
        ImGui::TextColored(Palette::kTextSecondary, "CLR");
      } else {
        ImGui::TextColored(TofColor(mm), "%d", mm);
      }
    };
    draw_tof(p.tof_mm[0]);
    ImGui::SameLine();
    ImGui::TextColored(Palette::kTextSecondary, "/");
    ImGui::SameLine();
    draw_tof(p.tof_mm[1]);
    ImGui::SameLine();
    ImGui::TextColored(Palette::kTextSecondary, "/");
    ImGui::SameLine();
    draw_tof(p.tof_mm[2]);
    ImGui::SameLine();
    ImGui::TextColored(Palette::kTextSecondary, "mm");

    ImGui::EndTable();
  }
}

void ControlConsolePanel::Render(core::TelemetryStore& store, const core::TelemetrySnapshot& snap) {
  RenderStatusSummary(snap);

  ImGui::Spacing();
  ImGui::Separator();
  ImGui::Spacing();

  // Mission controls
  ImGui::TextColored(Palette::kTextSecondary, "Mission Control");
  ImGui::Spacing();

  const float half_w = std::max(100.0f, (ImGui::GetContentRegionAvail().x - 8.0f) * 0.5f);

  ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.06f, 0.54f, 0.34f, 1.00f));
  ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.05f, 0.46f, 0.29f, 1.00f));
  ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.00f, 1.00f, 1.00f, 1.00f));
  if (ImGui::Button("Start Mission", ImVec2(half_w, 38.0f))) {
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
  if (ImGui::Button("Stop (Space)", ImVec2(half_w, 38.0f))) {
    SendStopCommand(store);
  }
  ImGui::PopStyleColor(3);

  ImGui::TextColored(Palette::kTextSecondary, "Last ACK:");
  ImGui::SameLine();
  ImGui::TextColored(snap.last_ack_ok ? Palette::kStatusOk : Palette::kStatusDanger, "%s", snap.last_ack.c_str());
  if (!snap.connection_error.empty()) {
    ImGui::TextColored(Palette::kStatusWarn, "Link: %s", snap.connection_error.c_str());
  }

  ImGui::Spacing();
  ImGui::Separator();
  ImGui::Spacing();

  // Mission parameters & PID gains (TUNE_PARAMS)
  ImGui::TextColored(Palette::kTextSecondary, "Mission Parameters");
  ImGui::Spacing();

  if (ImGui::BeginTable("ParamGrid", 3, ImGuiTableFlags_SizingStretchSame)) {
    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(0);
    ImGui::TextColored(Palette::kTextSecondary, "Target W (px)");
    ImGui::SetNextItemWidth(-1.0f);
    if (ImGui::InputInt("##wref", &w_ref_px_, 0, 0)) {
      w_ref_px_ = std::clamp(w_ref_px_, 20, 640);
    }

    ImGui::TableSetColumnIndex(1);
    ImGui::TextColored(Palette::kTextSecondary, "Capture (m)");
    ImGui::SetNextItemWidth(-1.0f);
    if (ImGui::InputFloat("##cap_dist", &capture_dist_m_, 0.0f, 0.0f, "%.2f")) {
      capture_dist_m_ = std::clamp(capture_dist_m_, 0.20f, 3.00f);
    }

    ImGui::TableSetColumnIndex(2);
    ImGui::TextColored(Palette::kTextSecondary, "Hold (s)");
    ImGui::SetNextItemWidth(-1.0f);
    if (ImGui::InputInt("##cap_time", &capture_time_s_, 0, 0)) {
      capture_time_s_ = std::clamp(capture_time_s_, 1, 15);
    }

    ImGui::EndTable();
  }

  ImGui::Spacing();
  ImGui::TextColored(Palette::kTextSecondary, "PID Gains");
  ImGui::Spacing();

    if (ImGui::BeginTable("PidGrid", 4,
        ImGuiTableFlags_SizingStretchSame | ImGuiTableFlags_NoSavedSettings)) {
    ImGui::TableSetupColumn("Loop", ImGuiTableColumnFlags_WidthFixed, 92.0f);
    ImGui::TableSetupColumn("Kp", ImGuiTableColumnFlags_WidthStretch, 1.0f);
    ImGui::TableSetupColumn("Ki", ImGuiTableColumnFlags_WidthStretch, 1.0f);
    ImGui::TableSetupColumn("Kd", ImGuiTableColumnFlags_WidthStretch, 1.0f);


    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(1);
    ImGui::TextColored(Palette::kTextSecondary, "Kp");
    ImGui::TableSetColumnIndex(2);
    ImGui::TextColored(Palette::kTextSecondary, "Ki");
    ImGui::TableSetColumnIndex(3);
    ImGui::TextColored(Palette::kTextSecondary, "Kd");

    auto pid_row = [](const char* label, const char* id_prefix, std::array<float, 3>& gains) {
      ImGui::TableNextRow();
      ImGui::TableSetColumnIndex(0);
      ImGui::AlignTextToFramePadding();
      ImGui::TextColored(Palette::kTextSecondary, "%s", label);

      const char* suffixes[3] = {"_kp", "_ki", "_kd"};
      const float max_vals[3] = {10.0f, 5.0f, 5.0f};
      for (int i = 0; i < 3; ++i) {
        ImGui::TableSetColumnIndex(i + 1);
        ImGui::SetNextItemWidth(-1.0f);
        char id[32];
        std::snprintf(id, sizeof(id), "##%s%s", id_prefix, suffixes[i]);
        if (ImGui::InputFloat(id, &gains[i], 0.0f, 0.0f, "%.3f")) {
          gains[i] = std::clamp(gains[i], 0.0f, max_vals[i]);
        }
      }
    };

    pid_row("Servo", "servo", servo_pid_);
    pid_row("Steer", "steer", steer_pid_);
    pid_row("Speed", "speed", speed_pid_);

    ImGui::EndTable();
  }

  ImGui::Spacing();
  if (ImGui::Button("Apply", ImVec2(104.0f, 34.0f))) {
    SendParametersCommand(store);
  }
  ImGui::SameLine();
  if (ImGui::Button("Reset", ImVec2(96.0f, 34.0f))) {
    ResetDefaults();
    SendParametersCommand(store);
  }

  ImGui::Spacing();

  // Collapsible simulation / fault-injection tools (hidden by default)
  if (ImGui::CollapsingHeader("Simulation / Test Tools")) {
    const bool is_sim = (snap.source == core::TelemetrySource::Sim);
    ImGui::BeginDisabled(!is_sim);
    if (ImGui::Button(local_strobe_test_ ? "Sim Strobe: ON" : "Sim Strobe: OFF", ImVec2(180.0f, 34.0f))) {
      local_strobe_test_ = !local_strobe_test_;
      nlohmann::json sim_cmd = {
          {"type", "SIM_STROBE"},
          {"al", local_strobe_test_ ? 1 : 0},
      };
      store.SendCommand(sim_cmd.dump());
    }
    ImGui::EndDisabled();

    ImGui::SameLine();
    if (ImGui::Button(snap.drop_remaining_s > 0.0f ? "Link Drop Active..." : "Test Link Drop (10s)", ImVec2(220.0f, 34.0f))) {
      store.TriggerLinkDrop(10.0f);
    }
    if (!is_sim) {
      ImGui::TextColored(Palette::kTextSecondary, "Sim Strobe is only available in SIM mode.");
    }
  }
}

}  // namespace sheriff::ui
