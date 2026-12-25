#include "ui/TelemetryChartsPanel.hpp"
#include "ui/ControlConsolePanel.hpp"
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

std::optional<double> SafeTofMm(const core::TelemetryPacket& p, std::size_t idx) {
  const int mm = p.tof_mm[idx];
  if (mm <= 0 || mm > 2000) return std::nullopt;
  return static_cast<double>(mm);
}
}  // namespace

TelemetryChartsPanel::TelemetryChartsPanel() {
  configs_ = {
      PlotCardConfig{
          "wheel_drive_output",
          "Drive (%)",
          "Wheel Drive (%)",
          "Power (%)",
          -105.0,
          105.0,
          0,
          true,
          {
              PlotSeriesDesc{
                  "wheel_l_pct",
                  "Left",
                  "%",
                  ImVec4(0.114f, 0.373f, 0.839f, 1.00f),
                  false,
                  [](const core::TelemetryPacket& p) -> std::optional<double> { return p.wheel_l; }},
              PlotSeriesDesc{
                  "wheel_r_pct",
                  "Right",
                  "%",
                  ImVec4(0.055f, 0.545f, 0.341f, 1.00f),
                  false,
                  [](const core::TelemetryPacket& p) -> std::optional<double> { return p.wheel_r; }},
          }},
      PlotCardConfig{
          "tof_distances",
          "ToF (mm)",
          "ToF Obstacle Ranges (mm)",
          "Range (mm)",
          0.0,
          2050.0,
          0,
          true,
          {
              PlotSeriesDesc{
                  "tof_l_mm",
                  "L(-35)",
                  "mm",
                  ImVec4(0.114f, 0.373f, 0.839f, 1.00f),
                  false,
                  [](const core::TelemetryPacket& p) { return SafeTofMm(p, 0); }},
              PlotSeriesDesc{
                  "tof_c_mm",
                  "C(0)",
                  "mm",
                  ImVec4(0.055f, 0.545f, 0.341f, 1.00f),
                  false,
                  [](const core::TelemetryPacket& p) { return SafeTofMm(p, 1); }},
              PlotSeriesDesc{
                  "tof_r_mm",
                  "R(+35)",
                  "mm",
                  ImVec4(0.769f, 0.459f, 0.024f, 1.00f),
                  false,
                  [](const core::TelemetryPacket& p) { return SafeTofMm(p, 2); }},
          }},
      PlotCardConfig{
          "target_range",
          "Target Range",
          "Target Range (m)",
          "Range (m)",
          0.0,
          3.0,
          2,
          true,
          {
              PlotSeriesDesc{
                  "target_dist_m",
                  "Range",
                  "m",
                  ImVec4(0.055f, 0.545f, 0.341f, 1.00f),
                  false,
                  [](const core::TelemetryPacket& p) -> std::optional<double> { return p.target_dist_m; }},
          }},
      PlotCardConfig{
          "lateral_tracking_error",
          "Tracking Error",
          "Lateral Tracking Error (px)",
          "Error (px)",
          -320.0,
          320.0,
          1,
          false,
          {
              PlotSeriesDesc{
                  "err_x_px",
                  "err_x",
                  "px",
                  ImVec4(0.769f, 0.459f, 0.024f, 1.00f),
                  false,
                  [](const core::TelemetryPacket& p) -> std::optional<double> { return p.err_x; }},
          }},
      PlotCardConfig{
          "gimbal_heading_angles",
          "Pan & Heading",
          "Camera Pan & Heading (deg)",
          "Angle (deg)",
          -80.0,
          80.0,
          1,
          false,
          {
              PlotSeriesDesc{
                  "pan_deg",
                  "Pan",
                  "deg",
                  ImVec4(0.114f, 0.373f, 0.839f, 1.00f),
                  false,
                  [](const core::TelemetryPacket& p) -> std::optional<double> { return p.pan_deg; }},
              PlotSeriesDesc{
                  "heading_err_deg",
                  "Heading Err",
                  "deg",
                  ImVec4(0.490f, 0.250f, 0.780f, 0.92f),
                  true,
                  [](const core::TelemetryPacket& p) -> std::optional<double> { return p.heading_err_deg; }},
          }},
  };
}

void TelemetryChartsPanel::Render(const core::TelemetryStore& store, bool compact) {
  const auto samples = store.GetHistoryCopy();

  // Wrapping chart visibility selector bar
  const float right_edge = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
  const float cb_pad = ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x + 6.0f;

  ImGui::TextColored(Palette::kTextSecondary, compact ? "Plots:" : "Visible plots:");
  for (auto& cfg : configs_) {
    const float item_w = ImGui::CalcTextSize(cfg.short_label.c_str()).x + cb_pad;
    if (ImGui::GetItemRectMax().x + 12.0f + item_w < right_edge) {
      ImGui::SameLine(0.0f, 12.0f);
    }
    ImGui::Checkbox(cfg.short_label.c_str(), &cfg.visible);
  }

  if (!status_banner_.empty() && ImGui::GetTime() < status_expire_time_) {
    const float banner_w = ImGui::CalcTextSize(status_banner_.c_str()).x;
    if (!compact && ImGui::GetItemRectMax().x + 16.0f + banner_w < right_edge) {
      ImGui::SameLine(0.0f, 16.0f);
    }
    ImGui::TextColored(Palette::kStatusOk, "%s", status_banner_.c_str());
  }

  ImGui::Separator();
  ImGui::Spacing();

  std::vector<const PlotCardConfig*> active_cfgs;
  active_cfgs.reserve(configs_.size());
  for (const auto& cfg : configs_) {
    if (cfg.visible) active_cfgs.push_back(&cfg);
  }

  if (active_cfgs.empty()) {
    ImGui::TextColored(Palette::kTextSecondary, "Select at least one plot above to display telemetry.");
    return;
  }

  const double last_t = samples.empty() ? 0.0 : samples.back().t;
  const double t_max = std::max(kWindowSec, last_t);
  const double t_min = t_max - kWindowSec;

  const ImVec2 avail = ImGui::GetContentRegionAvail();
  int cols = 1;
  if (compact) {
    cols = (active_cfgs.size() >= 2 && avail.x >= 720.0f) ? 2 : 1;
  } else {
    cols = (active_cfgs.size() >= 3) ? 2 : 1;
  }
  const int rows = static_cast<int>(
      (active_cfgs.size() + static_cast<std::size_t>(cols) - 1) / static_cast<std::size_t>(cols));
  const float min_card_h = compact ? 185.0f : 240.0f;
  const float per_card_h = std::max(
      min_card_h,
      (avail.y - static_cast<float>(rows - 1) * 8.0f) / static_cast<float>(rows));

  if (cols == 1) {
    for (const auto* cfg : active_cfgs) {
      RenderPlotCard(*cfg, samples, t_min, t_max, per_card_h, compact);
    }
  } else if (ImGui::BeginTable("ChartsGrid", 2, ImGuiTableFlags_SizingStretchSame)) {
    for (std::size_t i = 0; i < active_cfgs.size(); ++i) {
      if (i % 2 == 0) ImGui::TableNextRow();
      ImGui::TableSetColumnIndex(static_cast<int>(i % 2));
      RenderPlotCard(*active_cfgs[i], samples, t_min, t_max, per_card_h, compact);
    }
    ImGui::EndTable();
  }
}

void TelemetryChartsPanel::RenderPlotCard(
    const PlotCardConfig& cfg,
    const std::vector<core::TelemetryPacket>& samples,
    double t_min,
    double t_max,
    float card_height,
    bool compact) {
  ImGui::PushID(cfg.export_slug.c_str());
  ImGui::PushStyleColor(ImGuiCol_ChildBg, Palette::kSubcardBg);
  ImGui::BeginChild(
      "PlotCard",
      ImVec2(0.0f, card_height),
      true,
      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);

  ImGui::TextUnformatted(cfg.title.c_str());

  const float btn_w = 68.0f;
  ImGui::SameLine();
  const float right_x = ImGui::GetWindowWidth() - btn_w - 10.0f;
  if (right_x > ImGui::GetCursorPosX() + 8.0f) {
    ImGui::SetCursorPosX(right_x);
  }

  ImGui::BeginDisabled(samples.empty());
  if (ImGui::Button("CSV", ImVec2(btn_w, 0.0f))) {
    const std::string saved_path = ExportPlotCsv(cfg, samples);
    if (!saved_path.empty()) {
      status_banner_ = "Saved " + saved_path;
      status_expire_time_ = ImGui::GetTime() + 3.0;
    }
  }
  ImGui::EndDisabled();

  static std::vector<double> ts;
  static std::vector<std::size_t> visible_indices;
  static std::vector<double> ys;
  static std::vector<double> dash_xs;
  static std::vector<double> dash_ys;

  ts.clear();
  visible_indices.clear();
  if (ts.capacity() < samples.size()) ts.reserve(samples.size());
  if (visible_indices.capacity() < samples.size()) visible_indices.reserve(samples.size());

  for (std::size_t i = 0; i < samples.size(); ++i) {
    if (samples[i].t >= t_min - 0.15) {
      ts.push_back(samples[i].t);
      visible_indices.push_back(i);
    }
  }

  std::optional<double> hovered_t = std::nullopt;
  const float min_plot_h = compact ? 88.0f : 115.0f;
  const float plot_h = std::max(min_plot_h, ImGui::GetContentRegionAvail().y - 30.0f);

  ImPlot::PushStyleVar(ImPlotStyleVar_PlotPadding, ImVec2(8.0f, 4.0f));
  ImPlot::PushStyleColor(ImPlotCol_PlotBg,     ImVec4(0.992f, 0.994f, 0.998f, 1.00f));
  ImPlot::PushStyleColor(ImPlotCol_PlotBorder, ImVec4(0.760f, 0.785f, 0.825f, 1.00f));
  ImPlot::PushStyleColor(ImPlotCol_AxisGrid,   ImVec4(0.700f, 0.730f, 0.785f, 1.00f));
  ImPlot::PushStyleColor(ImPlotCol_AxisTick,   ImVec4(0.450f, 0.480f, 0.540f, 0.85f));
  ImPlot::PushStyleColor(ImPlotCol_AxisText,   Palette::kTextSecondary);

  const std::string plot_id = "##plot_" + cfg.export_slug;

  if (ImPlot::BeginPlot(
          plot_id.c_str(),
          ImVec2(-1.0f, plot_h),
          ImPlotFlags_NoTitle | ImPlotFlags_NoLegend | ImPlotFlags_NoMouseText)) {
    ImPlot::SetupAxes(nullptr, cfg.y_axis_label.c_str(), ImPlotAxisFlags_None, ImPlotAxisFlags_Lock);
    ImPlot::SetupAxisLimits(ImAxis_X1, t_min, t_max, ImPlotCond_Always);
    ImPlot::SetupAxisLimits(ImAxis_Y1, cfg.y_min, cfg.y_max, ImPlotCond_Always);
    ImPlot::SetupAxisFormat(ImAxis_X1, "%.1fs");

    if (cfg.export_slug == "tof_distances" || cfg.export_slug == "target_range") {
      const double cap_m = static_cast<double>(ControlConsolePanel::ActiveCaptureDistM());
      const double ref_y = (cfg.export_slug == "tof_distances") ? 300.0 : cap_m;
      const ImVec4 ref_col = (cfg.export_slug == "tof_distances")
                                 ? ImVec4(0.89f, 0.34f, 0.34f, 0.75f)
                                 : ImVec4(0.18f, 0.76f, 0.53f, 0.75f);
      const double rx[2] = {t_min, t_max};
      const double ry[2] = {ref_y, ref_y};
      ImPlotSpec ref_spec;
      ref_spec.LineColor = ref_col;
      ref_spec.LineWeight = 1.2f;
      ImPlot::PlotLine("##thresh", rx, ry, 2, ref_spec);
    }

    const double nan_val = std::numeric_limits<double>::quiet_NaN();
    const double y_span = std::max(1e-6, cfg.y_max - cfg.y_min);
    if (ys.capacity() < ts.size()) ys.reserve(ts.size());

    for (const auto& s : cfg.series) {
      ys.clear();
      for (std::size_t idx : visible_indices) {
        const auto val = s.accessor(samples[idx]);
        ys.push_back((val.has_value() && std::isfinite(*val)) ? *val : nan_val);
      }

      if (!ts.empty()) {
        ImPlotSpec spec;
        spec.LineColor = s.color;
        spec.LineWeight = s.dashed ? 1.4f : 1.9f;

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
      ImPlot::GetPlotDrawList()->AddLine(p_top, p_bot, IM_COL32(180, 185, 195, 190), 1.0f);
      ImPlot::PopPlotClipRect();
    }

    ImPlot::EndPlot();
  }
  ImPlot::PopStyleColor(5);
  ImPlot::PopStyleVar();

  const core::TelemetryPacket* active_pkt = nullptr;
  if (!samples.empty()) {
    active_pkt = hovered_t.has_value()
                     ? &samples[FindClosestSampleIndex(samples, *hovered_t)]
                     : &samples.back();
  }

  if (active_pkt) {
    ImGui::TextColored(Palette::kTextSecondary, compact ? "%.1fs" : "t=%.2fs", active_pkt->t);
    for (const auto& s : cfg.series) {
      ImGui::SameLine(0.0f, compact ? 6.0f : 4.0f);
      ImGui::TextColored(Palette::kTextSecondary, compact ? "%s:" : "| %s:", s.label.c_str());
      ImGui::SameLine(0.0f, compact ? 2.0f : 4.0f);
      const auto val = s.accessor(*active_pkt);
      if (val.has_value() && std::isfinite(*val)) {
        char fmt_buf[64];
        std::snprintf(fmt_buf, sizeof(fmt_buf), "%.*f%s", cfg.decimals, *val, s.unit.c_str());
        ImGui::TextColored(s.color, "%s", fmt_buf);
      } else {
        ImGui::TextColored(Palette::kTextSecondary, "CLR");
      }
    }
  } else {
    ImGui::TextColored(Palette::kTextSecondary, "Waiting for telemetry...");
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
  for (const auto& s : cfg.series) out << "," << s.csv_column;
  out << "\n";

  for (const auto& pkt : samples) {
    char t_buf[32];
    std::snprintf(t_buf, sizeof(t_buf), "%.3f", pkt.t);
    out << t_buf << "," << pkt.seq;
    for (const auto& s : cfg.series) {
      out << ",";
      const auto val = s.accessor(pkt);
      if (val.has_value() && std::isfinite(*val)) out << *val;
    }
    out << "\n";
  }
  return std::string(filename);
}

}  // namespace sheriff::ui
