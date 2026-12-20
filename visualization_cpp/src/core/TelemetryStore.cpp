#include "core/TelemetryStore.hpp"

#include <algorithm>

namespace sheriff::core {

namespace {
// Matches server link silence watchdog specification (3.0 s)
constexpr double kWatchdogTimeoutSec = 3.0;
}  // namespace

TelemetryStore::TelemetryStore(std::size_t max_history)
    : max_history_(max_history) {
  RecordEventLocked(0.0, "INIT", "PATROL", "GCS telemetry store initialized");
}

void TelemetryStore::SetActiveSource(TelemetrySource source) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (active_source_ == source) return;
  active_source_ = source;
  history_.clear();
  has_received_any_ = false;
  server_link_lost_ = false;
  has_server_link_state_ = false;
  server_loss_rate_ = 0.0;
  server_rtt_ms_ = std::nullopt;
  measured_hz_ = 0.0;
  last_phase_.clear();
  last_watchdog_ = 0;
  connection_error_.clear();
}

TelemetrySource TelemetryStore::GetActiveSource() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return active_source_;
}

void TelemetryStore::SetCommandCallback(CommandCallback cb) {
  std::lock_guard<std::mutex> lock(mutex_);
  command_callback_ = std::move(cb);
}

void TelemetryStore::SendCommand(const std::string& json_payload) {
  CommandCallback cb;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    cb = command_callback_;
  }
  if (cb) {
    cb(json_payload);
  }
}

void TelemetryStore::PushPacket(TelemetryPacket pkt, TelemetrySource packet_source) {
  const auto now = std::chrono::steady_clock::now();
  std::lock_guard<std::mutex> lock(mutex_);

  if (packet_source != active_source_) {
    return;
  }

  // Drop packets during simulated link outage
  if (now < drop_until_) {
    return;
  }

  if (has_received_any_) {
    const double dt = std::chrono::duration<double>(now - last_rx_time_).count();
    if (dt > 1e-4 && dt < 2.0) {
      const double inst_hz = 1.0 / dt;
      measured_hz_ = (measured_hz_ <= 0.1) ? inst_hz : (0.85 * measured_hz_ + 0.15 * inst_hz);
    }
  }

  last_rx_time_ = now;
  has_received_any_ = true;
  transport_connected_ = true;
  server_link_lost_ = false;
  connection_error_.clear();

  if (!pkt.ack.empty()) {
    last_ack_ = pkt.ack;
    last_ack_ok_ = true;
  }

  if (last_phase_.empty()) {
    last_phase_ = pkt.phase;
    RecordEventLocked(pkt.t, "BOOT", pkt.phase, "Initial telemetry lock");
  } else if (last_phase_ != pkt.phase) {
    RecordEventLocked(pkt.t, last_phase_, pkt.phase, "FSM state transition");
    last_phase_ = pkt.phase;
  }

  if (pkt.watchdog != 0 && last_watchdog_ == 0) {
    RecordEventLocked(pkt.t, pkt.phase, "WATCHDOG_TRIP", "Vehicle watchdog tripped");
  }
  last_watchdog_ = pkt.watchdog;

  history_.push_back(std::move(pkt));
  while (history_.size() > max_history_) {
    history_.pop_front();
  }
}

void TelemetryStore::SetCommandAck(const std::string& ack_text, bool ok) {
  std::lock_guard<std::mutex> lock(mutex_);
  last_ack_ = ack_text;
  last_ack_ok_ = ok;
  const double current_t = history_.empty() ? 0.0 : history_.back().t;
  const std::string phase = last_phase_.empty() ? "CMD" : last_phase_;
  RecordEventLocked(current_t, phase, ok ? "ACK_OK" : "ACK_REJECT", ack_text);
}

void TelemetryStore::NotifyLinkAlive() {
  const auto now = std::chrono::steady_clock::now();
  std::lock_guard<std::mutex> lock(mutex_);
  if (now < drop_until_) return;
  last_rx_time_ = now;
  has_received_any_ = true;
  transport_connected_ = true;
}

void TelemetryStore::SetServerLinkStatus(bool link_lost, double loss_rate, std::optional<double> rtt_ms) {
  std::lock_guard<std::mutex> lock(mutex_);
  const bool changed = !has_server_link_state_ || (server_link_lost_ != link_lost);
  has_server_link_state_ = true;
  server_link_lost_ = link_lost;
  server_loss_rate_ = loss_rate;
  server_rtt_ms_ = rtt_ms;

  if (changed) {
    const double current_t = history_.empty() ? 0.0 : history_.back().t;
    RecordEventLocked(
        current_t,
        last_phase_.empty() ? "LINK" : last_phase_,
        link_lost ? "LINK_LOST" : "LINK_OK",
        link_lost ? "Vehicle link lost" : "Vehicle link connected");
  }
}

void TelemetryStore::PushExternalEvent(
    double t,
    const std::string& phase,
    const std::string& event_name,
    const std::string& note) {
  std::lock_guard<std::mutex> lock(mutex_);
  RecordEventLocked(t, phase, event_name, note);
}

void TelemetryStore::SetConnectionState(bool connected, const std::string& error_msg) {
  std::lock_guard<std::mutex> lock(mutex_);
  transport_connected_ = connected;
  connection_error_ = error_msg;
  if (!connected) {
    measured_hz_ = 0.0;
  }
}

void TelemetryStore::TriggerLinkDrop(float duration_s) {
  const auto now = std::chrono::steady_clock::now();
  std::lock_guard<std::mutex> lock(mutex_);
  drop_until_ = now + std::chrono::milliseconds(static_cast<int>(duration_s * 1000.0f));
  const double current_t = history_.empty() ? 0.0 : history_.back().t;
  RecordEventLocked(
      current_t,
      last_phase_.empty() ? "LINK" : last_phase_,
      "LINK_DROP",
      "Simulated telemetry drop injected");
}

void TelemetryStore::ClearHistory() {
  std::lock_guard<std::mutex> lock(mutex_);
  history_.clear();
}

void TelemetryStore::ClearEvents() {
  std::lock_guard<std::mutex> lock(mutex_);
  events_.clear();
}

TelemetrySnapshot TelemetryStore::GetSnapshot() const {
  const auto now = std::chrono::steady_clock::now();
  std::lock_guard<std::mutex> lock(mutex_);

  TelemetrySnapshot snap;
  snap.source = active_source_;
  snap.last_ack = last_ack_;
  snap.last_ack_ok = last_ack_ok_;
  snap.connection_error = connection_error_;
  snap.measured_hz = measured_hz_;
  snap.server_rtt_ms = server_rtt_ms_;
  snap.server_loss_rate = server_loss_rate_;

  if (!history_.empty()) {
    snap.latest = history_.back();
  }

  if (now < drop_until_) {
    snap.drop_remaining_s = std::chrono::duration<float>(drop_until_ - now).count();
  }

  if (!transport_connected_ && active_source_ == TelemetrySource::WebSocket) {
    snap.status = LinkStatus::Disconnected;
  } else if (server_link_lost_) {
    snap.status = LinkStatus::LinkLost;
    snap.measured_hz = 0.0;
  } else if (!has_received_any_) {
    snap.status = (active_source_ == TelemetrySource::Sim) ? LinkStatus::Connected : LinkStatus::Disconnected;
  } else {
    const double silence_s = std::chrono::duration<double>(now - last_rx_time_).count();
    snap.status = (silence_s > kWatchdogTimeoutSec) ? LinkStatus::LinkLost : LinkStatus::Connected;
    if (snap.status == LinkStatus::LinkLost) {
      snap.measured_hz = 0.0;
    }
  }

  return snap;
}

std::vector<TelemetryPacket> TelemetryStore::GetHistoryCopy() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return std::vector<TelemetryPacket>(history_.begin(), history_.end());
}

std::vector<FsmEvent> TelemetryStore::GetEventsCopy() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return std::vector<FsmEvent>(events_.begin(), events_.end());
}

void TelemetryStore::RecordEventLocked(
    double t,
    const std::string& from,
    const std::string& to,
    const std::string& note) {
  events_.push_front(FsmEvent{t, from, to, note});
  while (events_.size() > 150) {
    events_.pop_back();
  }
}

}  // namespace sheriff::core