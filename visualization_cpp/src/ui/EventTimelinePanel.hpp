#pragma once

#include "core/TelemetryStore.hpp"

namespace sheriff::ui {

class EventTimelinePanel {
 public:
  EventTimelinePanel() = default;
  void Render(core::TelemetryStore& store);
};

}  // namespace sheriff::ui