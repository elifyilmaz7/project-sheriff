#pragma once

#include "core/TelemetryPacket.hpp"
#include "core/TelemetryStore.hpp"
#include "imgui.h"

#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace sheriff::ui {

struct PlotSeriesDesc {
  std::string csv_column;
  std::string label;
  std::string unit;
  ImVec4 color;
  bool dashed = false;
  std::function<std::optional<double>(const core::TelemetryPacket&)> accessor;
};

struct PlotCardConfig {
  std::string export_slug;
  std::string short_label;
  std::string title;
  std::string y_axis_label;
  double y_min = 0.0;
  double y_max = 1.0;
  int decimals = 2;
  bool visible = true;
  std::vector<PlotSeriesDesc> series;
};

class TelemetryChartsPanel {
 public:
  TelemetryChartsPanel();
  void Render(const core::TelemetryStore& store, bool compact = false);

 private:
  void RenderPlotCard(
      const PlotCardConfig& cfg,
      const std::vector<core::TelemetryPacket>& samples,
      double t_min,
      double t_max,
      float card_height,
      bool compact);

  std::string ExportPlotCsv(
      const PlotCardConfig& cfg,
      const std::vector<core::TelemetryPacket>& samples) const;

  std::vector<PlotCardConfig> configs_;
  std::string status_banner_;
  double status_expire_time_ = 0.0;
};

}  // namespace sheriff::ui
