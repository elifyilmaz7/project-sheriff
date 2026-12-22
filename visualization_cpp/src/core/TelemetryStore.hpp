#pragma once

#include "core/TelemetryPacket.hpp"

#include <chrono>
#include <cstddef>
#include <deque>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace sheriff::core {

struct TelemetrySnapshot {
  std::optional<TelemetryPacket> latest;
  LinkStatus status = LinkStatus::Disconnected;
  TelemetrySource source = TelemetrySource::Sim;
  double measured_hz = 0.0;
  std::string last_ack = "Ready";
  bool last_ack_ok = true;
  std::string connection_error;
  float drop_remaining_s = 0.0f;
  std::optional<double> server_rtt_ms;
  double server_loss_rate = 0.0;
};

class TelemetryStore {
 public:
  using CommandCallback = std::function<void(const std::string& json_payload)>;

  explicit TelemetryStore(std::size_t max_history = 900);

  void SetActiveSource(TelemetrySource source);
  TelemetrySource GetActiveSource() const;

  void SetCommandCallback(CommandCallback cb);
  void SendCommand(const std::string& json_payload);

  void PushPacket(TelemetryPacket pkt, TelemetrySource packet_source);
  void SetCommandAck(const std::string& ack_text, bool ok);
  void NotifyLinkAlive();
  void SetServerLinkStatus(bool link_lost, double loss_rate, std::optional<double> rtt_ms);
  void PushExternalEvent(double t, const std::string& phase, const std::string& event_name, const std::string& note);

  void SetConnectionState(bool connected, const std::string& error_msg = "");
  void TriggerLinkDrop(float duration_s = 10.0f);
  void ClearHistory();
  void ClearEvents();

  TelemetrySnapshot GetSnapshot() const;
  std::vector<TelemetryPacket> GetHistoryCopy() const;
  std::vector<FsmEvent> GetEventsCopy() const;

 private:
  void RecordEventLocked(double t, const std::string& from, const std::string& to, const std::string& note);

  mutable std::mutex mutex_;
  std::size_t max_history_;
  std::deque<TelemetryPacket> history_;
  std::deque<FsmEvent> events_;

  TelemetrySource active_source_ = TelemetrySource::Sim;
  bool transport_connected_ = true;
  bool server_link_lost_ = false;
  bool has_server_link_state_ = false;
  double server_loss_rate_ = 0.0;
  std::optional<double> server_rtt_ms_;
  std::string connection_error_;
  std::string last_ack_ = "Ready";
  bool last_ack_ok_ = true;
  std::string last_phase_;
  int last_watchdog_ = 0;

  double measured_hz_ = 0.0;
  std::chrono::steady_clock::time_point last_rx_time_{};
  bool has_received_any_ = false;
  std::chrono::steady_clock::time_point drop_until_{};

  CommandCallback command_callback_;
};

}  // namespace sheriff::core