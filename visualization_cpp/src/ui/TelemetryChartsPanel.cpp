#include "ui/TelemetryChartsPanel.hpp"
#include "ui/Theme.hpp"
#include "implot.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <limits>
#include <system_error>

namespace sheriff::ui {

namespace {
constexpr double kWindowSec = 10.0;

void BuildDashedArrays(
    const std::vector<double>& xs,
    const std::vector<double>& ys,
    double x_span,
    double y_span,
    std::vector<double>& out_xs,
    std::vector<double>& out_ys) {
  out_xs.clear();
  out_ys.clear();
  if (xs.size() < 2) return;

  constexpr double kDashNorm = 0.016;
  constexpr double kGapNorm  = 0.010;
  const double nan_val = std::numeric_limits<double>::quiet_NaN();

  bool drawing = true;
  double budget = kDashNorm;

  for (std::size_t i = 0; i + 1 < xs.size(); ++i) {
    const double x0 = xs[i];
    const double y0 = ys[i];
    const double x1 = xs[i + 1];
    const double y1 = ys[i + 1];

    if (!std::isfinite(x0) || !std::isfinite(y0) || !std::isfinite(x1) || !std::isfinite(y1)) {
      if (!out_xs.empty() && std::isfinite(out_xs.back())) {
        out_xs.push_back(nan_val);
        out_ys.push_back(nan_val);
      }
      drawing = true;
      budget = kDashNorm;
      continue;
    }

    const double dx_n = (x1 - x0) / x_span;
    const double dy_n = (y1 - y0) / y_span;
    const double seg_len = std::hypot(dx_n, dy_n);
    if (seg_len < 1e-7) continue;

    double cursor = 0.0;
    while (cursor < seg_len) {
      const double step = std::min(budget, seg_len - cursor);
      const double u0 = cursor / seg_len;
      const double u1 = (cursor + step) / seg_len;

      if (drawing) {
        out_xs.push_back(x0 + (x1 - x0) * u0);
        out_ys.push_back(y0 + (y1 - y0) * u0);
        out_xs.push_back(x0 + (x1 - x0) * u1);
        out_ys.push_back(y0 + (y1 - y0) * u1);
      }

      cursor += step;
      budget -= step;
      if (budget <= 1e-7) {
        if (drawing) {
          out_xs.push_back(nan_val);
          out_ys.push_back(nan_val);
          drawing = false;
          budget = kGapNorm;
        } else {
          drawing = true;
          budget = kDashNorm;
        }
      }
    }
  }
}

std::size_t FindClosestSampleIndex(const std::vector<core::TelemetryPacket>& samples, double target_t) {
  if (samples.empty()) return 0;
  std::size_t best_idx = 0;
  double best_diff = std::abs(samples[0].t - target_t);
  for (std::size_t i = 1; i < samples.size(); ++i) {
    const double diff = std::abs(samples[i].t - target_t);
    if (diff < best_diff) {
      best_diff = diff;
      best_idx = i;
    }
  }
  return best_idx;
}
}  // namespace

TelemetryChartsPanel::TelemetryChartsPanel() {
  configs_ = {
      PlotCardConfig{
          "wheel_velocities",
          "1. Skid-Steer Wheel Velocities",
          "Measured vs Reference (vl, vr)",
          "Velocity (m/s)",
          -0.2,
          1.4,
          2,
          {
              PlotSeriesDesc{
                  "vl_mps",
                  "Left Meas",
                  "m/s",
                  ImVec4(0.376f, 0.647f, 0.980f, 1.00f),
                  false,
                  [](const core::TelemetryPacket& p) -> std::optional<double> { return p.vl; }},
              PlotSeriesDesc{
                  "vl_ref_mps",
                  "Left Ref",
                  "m/s",
                  ImVec4(0.749f, 0.859f, 0.996f, 0.90f),
                  true,
                  [](const core::TelemetryPacket& p) -> std::optional<double> { return p.vl_ref; }},
              PlotSeriesDesc{
                  "vr_mps",
                  "Right Meas",
                  "m/s",
                  ImVec4(0.204f, 0.827f, 0.600f, 1.00f),
                  false,
                  [](const core::TelemetryPacket& p) -> std::optional<double> { return p.vr; }},
              PlotSeriesDesc{
                  "vr_ref_mps",
                  "Right Ref",
                  "m/s",
                  ImVec4(0.655f, 0.953f, 0.816f, 0.90f),
                  true,
                  [](const core::TelemetryPacket& p) -> std::optional<double> { return p.vr_ref; }},
          }},
      PlotCardConfig{
          "lateral_tracking_error",
          "2. Optical Lateral Tracking Error",
          "Horizontal pixel offset from image center (err_x)",
          "Error (px)",
          -320.0,
          320.0,
          1,
          {
              PlotSeriesDesc{
                  "err_x_px",
                  "Lateral err_x",
                  "px",
                  ImVec4(0.984f, 0.749f, 0.141f, 1.00f),
                  false,
                  [](const core::TelemetryPacket& p) -> std::optional<double> { return p.err_x; }},
          }},
      PlotCardConfig{
          "gimbal_heading_angles",
          "3. Camera Gimbal Pan & Heading Error",
          "Turret azimuth vs vehicle heading offset",
          "Angle (deg)",
          -80.0,
          80.0,
          1,
          {
              PlotSeriesDesc{
                  "pan_deg",
                  "Pan Angle",
                  "deg",
                  ImVec4(0.220f, 0.741f, 0.973f, 1.00f),
                  false,
                  [](const core::TelemetryPacket& p) -> std::optional<double> { return p.pan_deg; }},
              PlotSeriesDesc{
                  "heading_err_deg",
                  "Heading Err",
                  "deg",
                  ImVec4(0.753f, 0.518f, 0.988f, 0.92f),
                  true,
                  [](const core::TelemetryPacket& p) -> std::optional<double> { return p.heading_err_deg; }},
          }},
      PlotCardConfig{
          "target_range",
          "4. Target Range",
          "Estimated distance to OUTLAW (m)",
          "Distance (m)",
          0.0,
          3.0,
          2,
          {
              PlotSeriesDesc{
                  "target_dist_m",
                  "Target Dist",
                  "m",
                  ImVec4(0.204f, 0.827f, 0.600f, 1.00f),
                  false,
                  [](const core::TelemetryPacket& p) -> std::optional<double> { return p.target_dist_m; }},
          }},
  };
}

void TelemetryChartsPanel::Render(const core::TelemetryStore& store) {
  const auto samples = store.GetHistoryCopy();

  ImGui::TextColored(
      Palette::kTextSecondary,
      "Sliding 10 s telemetry window - hover any plot for exact coordinates or export CSV.");

  if (!status_banner_.empty() && ImGui::GetTime() < status_expire_time_) {
    ImGui::SameLine();
    ImGui::TextColored(Palette::kStatusOk, " | %s", status_banner_.c_str());
  }

  const double last_t = samples.empty() ? 0.0 : samples.back().t;
  const double t_max = std::max(kWindowSec, last_t);
  const double t_min = t_max - kWindowSec;

  // Give each plot card generous vertical height so the Y-axis is tall and easy to read
  const float avail_h = ImGui::GetContentRegionAvail().y;
  const float per_card_h = std::max(215.0f, (avail_h - 18.0f) / 4.0f);

  for (const auto& cfg : configs_) {
    RenderPlotCard(cfg, samples, t_min, t_max, per_card_h);
  }
}

void TelemetryChartsPanel::RenderPlotCard(
    const PlotCardConfig& cfg,
    const std::vector<core::TelemetryPacket>& samples,
    double t_min,
    double t_max,
    float card_height) {
  ImGui::PushID(cfg.export_slug.c_str());
  ImGui::PushStyleColor(ImGuiCol_ChildBg, Palette::kSubcardBg);
  ImGui::BeginChild("PlotCard", ImVec2(0.0f, card_height), true);

  // Header row: title, subtitle, and CSV export button
  ImGui::TextUnformatted(cfg.title.c_str());
  ImGui::SameLine();
  ImGui::TextColored(Palette::kTextSecondary, "%s", cfg.subtitle.c_str());

  const float btn_w = 78.0f;
  const float right_x = ImGui::GetWindowWidth() - btn_w - 12.0f;
  if (right_x > ImGui::GetCursorPosX() + 10.0f) {
    ImGui::SameLine(right_x);
  } else {
    ImGui::SameLine();
  }

  ImGui::BeginDisabled(samples.empty());
  if (ImGui::Button("CSV Export", ImVec2(btn_w, 0.0f))) {
    const std::string saved_path = ExportPlotCsv(cfg, samples);
    if (!saved_path.empty()) {
      status_banner_ = "Saved " + saved_path;
      status_expire_time_ = ImGui::GetTime() + 3.0;
    }
  }
  ImGui::EndDisabled();

  // Filter samples inside visible window (plus 1 point margin for continuity)
  std::vector<double> ts;
  ts.reserve(samples.size());
  std::vector<std::size_t> visible_indices;
  visible_indices.reserve(samples.size());

  for (std::size_t i = 0; i < samples.size(); ++i) {
    if (samples[i].t >= t_min - 0.15) {
      ts.push_back(samples[i].t);
      visible_indices.push_back(i);
    }
  }

  std::optional<double> hovered_t = std::nullopt;
  const float plot_h = std::max(135.0f, ImGui::GetContentRegionAvail().y - 22.0f);

  ImPlot::PushStyleVar(ImPlotStyleVar_PlotPadding, ImVec2(8.0f, 4.0f));
  ImPlot::PushStyleColor(ImPlotCol_PlotBg, ImVec4(0.024f, 0.043f, 0.086f, 0.85f));
  ImPlot::PushStyleColor(ImPlotCol_PlotBorder, Palette::kBorderSubtle);
  ImPlot::PushStyleColor(ImPlotCol_AxisGrid, ImVec4(0.580f, 0.733f, 1.000f, 0.14f));
  ImPlot::PushStyleColor(ImPlotCol_AxisText, Palette::kTextSecondary);

  const std::string plot_id = "##plot_" + cfg.export_slug;
  if (ImPlot::BeginPlot(plot_id.c_str(), ImVec2(-1.0f, plot_h), ImPlotFlags_NoTitle | ImPlotFlags_NoLegend)) {
    ImPlot::SetupAxes("Mission Time t (s)", cfg.y_axis_label.c_str(), ImPlotAxisFlags_None, ImPlotAxisFlags_Lock);
    ImPlot::SetupAxisLimits(ImAxis_X1, t_min, t_max, ImPlotCond_Always);
    ImPlot::SetupAxisLimits(ImAxis_Y1, cfg.y_min, cfg.y_max, ImPlotCond_Always);
    ImPlot::SetupAxisFormat(ImAxis_X1, "%.1fs");

    const double nan_val = std::numeric_limits<double>::quiet_NaN();
    const double y_span = std::max(1e-6, cfg.y_max - cfg.y_min);

    std::vector<double> ys;
    std::vector<double> dash_xs;
    std::vector<double> dash_ys;
    ys.reserve(ts.size());

    for (const auto& s : cfg.series) {
      ys.clear();
      for (std::size_t idx : visible_indices) {
        const auto val = s.accessor(samples[idx]);
        ys.push_back((val.has_value() && std::isfinite(*val)) ? *val : nan_val);
      }

      if (!ts.empty()) {
        ImPlotSpec spec;
        spec.LineColor = s.color;
        spec.LineWeight = s.dashed ? 1.5f : 2.0f;

        if (s.dashed) {
          BuildDashedArrays(ts, ys, kWindowSec, y_span, dash_xs, dash_ys);
          if (!dash_xs.empty()) {
            ImPlot::PlotLine(s.label.c_str(), dash_xs.data(), dash_ys.data(), static_cast<int>(dash_xs.size()), spec);
          }
        } else {
          ImPlot::PlotLine(s.label.c_str(), ts.data(), ys.data(), static_cast<int>(ts.size()), spec);
        }
      }
    }

    if (ImPlot::IsPlotHovered() && !samples.empty()) {
      const ImPlotPoint mouse = ImPlot::GetPlotMousePos();
      hovered_t = std::clamp(mouse.x, t_min, t_max);

      const ImVec2 p_top = ImPlot::PlotToPixels(*hovered_t, cfg.y_max);
      const ImVec2 p_bot = ImPlot::PlotToPixels(*hovered_t, cfg.y_min);
      ImPlot::PushPlotClipRect();
      ImPlot::GetPlotDrawList()->AddLine(
          p_top,
          p_bot,
          ImGui::ColorConvertFloat4ToU32(ImVec4(0.576f, 0.773f, 0.992f, 0.75f)),
          1.2f);
      ImPlot::PopPlotClipRect();
    }

    ImPlot::EndPlot();
  }
  ImPlot::PopStyleColor(4);
  ImPlot::PopStyleVar();

  // Live or hovered numeric readout footer
  const core::TelemetryPacket* active_pkt = nullptr;
  if (!samples.empty()) {
    if (hovered_t.has_value()) {
      active_pkt = &samples[FindClosestSampleIndex(samples, *hovered_t)];
    } else {
      active_pkt = &samples.back();
    }
  }

  if (active_pkt) {
    ImGui::TextColored(ImVec4(0.576f, 0.773f, 0.992f, 1.0f), "t=%.2fs", active_pkt->t);
    for (const auto& s : cfg.series) {
      ImGui::SameLine();
      ImGui::TextColored(Palette::kTextSecondary, " | %s:", s.label.c_str());
      ImGui::SameLine();
      const auto val = s.accessor(*active_pkt);
      if (val.has_value() && std::isfinite(*val)) {
        char fmt_buf[64];
        std::snprintf(fmt_buf, sizeof(fmt_buf), "%.*f %s", cfg.decimals, *val, s.unit.c_str());
        ImGui::TextColored(s.color, "%s", fmt_buf);
      } else {
        ImGui::TextColored(Palette::kTextSecondary, "null");
      }
    }
  } else {
    ImGui::TextColored(Palette::kTextSecondary, "Waiting for telemetry samples...");
  }

  ImGui::EndChild();
  ImGui::PopStyleColor();
  ImGui::PopID();
}

std::string TelemetryChartsPanel::ExportPlotCsv(
    const PlotCardConfig& cfg,
    const std::vector<core::TelemetryPacket>& samples) const {
  if (samples.empty()) return "";

  std::error_code ec;
  std::filesystem::create_directories("exports", ec);

  char filename[160];
  std::snprintf(
      filename,
      sizeof(filename),
      "exports/sheriff_%s_t%.1fs.csv",
      cfg.export_slug.c_str(),
      samples.back().t);

  std::ofstream out(filename, std::ios::out | std::ios::trunc);
  if (!out.is_open()) return "";

  out << "t_s,seq";
  for (const auto& s : cfg.series) {
    out << "," << s.csv_column;
  }
  out << "\n";

  for (const auto& pkt : samples) {
    char t_buf[32];
    std::snprintf(t_buf, sizeof(t_buf), "%.3f", pkt.t);
    out << t_buf << "," << pkt.seq;
    for (const auto& s : cfg.series) {
      out << ",";
      const auto val = s.accessor(pkt);
      if (val.has_value() && std::isfinite(*val)) {
        out << *val;
      }
    }
    out << "\n";
  }

  return std::string(filename);
}

}  // namespace sheriff::ui