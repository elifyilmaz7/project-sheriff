#pragma once

#include "core/TelemetryStore.hpp"

#include <ixwebsocket/IXWebSocket.h>
#include <atomic>
#include <string>

namespace sheriff::net {

class WsTelemetryClient {
 public:
  explicit WsTelemetryClient(core::TelemetryStore& store);
  ~WsTelemetryClient();

  void Connect(const std::string& base_url, const std::string& access_key);
  void Disconnect();
  void SendJson(const std::string& json_payload);

 private:
  void ParseIncomingMessage(const std::string& raw_text);

  core::TelemetryStore& store_;
  ix::WebSocket ws_;
  std::atomic<bool> active_{false};
};

}  // namespace sheriff::net