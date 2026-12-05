#include "net/WsTelemetryClient.hpp"

#include <ixwebsocket/IXNetSystem.h>
#include <nlohmann/json.hpp>

#include <cmath>

namespace sheriff::net {

namespace {
std::string BuildEndpointUrl(const std::string& base_url, const std::string& access_key) {
  if (access_key.empty()) {
    return base_url;
  }
  const char sep = (base_url.find('?') == std::string::npos) ? '?' : '&';
  return base_url + sep + "key=" + access_key;
}
}  // namespace

WsTelemetryClient::WsTelemetryClient(core::TelemetryStore& store)
    : store_(store) {
  ix::initNetSystem();
}

WsTelemetryClient::~WsTelemetryClient() {
  Disconnect();
  ix::uninitNetSystem();
}

void WsTelemetryClient::Connect(const std::string& base_url, const std::string& access_key) {
  Disconnect();

  const std::string full_url = BuildEndpointUrl(base_url, access_key);
  ws_.setUrl(full_url);
  ws_.enableAutomaticReconnection();
  ws_.setMinWaitBetweenReconnectionRetries(1000);
  ws_.setMaxWaitBetweenReconnectionRetries(4000);

  ws_.setOnMessageCallback([this](const ix::WebSocketMessagePtr& msg) {
    if (msg->type == ix::WebSocketMessageType::Open) {
      store_.SetConnectionState(true);
    } else if (msg->type == ix::WebSocketMessageType::Close) {
      store_.SetConnectionState(false, "WebSocket closed");
    } else if (msg->type == ix::WebSocketMessageType::Error) {
      store_.SetConnectionState(false, msg->errorInfo.reason);
    } else if (msg->type == ix::WebSocketMessageType::Message) {
      ParseIncomingMessage(msg->str);
    }
  });

  store_.SetConnectionState(false, "Connecting...");
  ws_.start();
  active_ = true;
}

void WsTelemetryClient::Disconnect() {
  if (!active_) return;
  ws_.stop();
  active_ = false;
  store_.SetConnectionState(false, "Disconnected");
}

void WsTelemetryClient::SendJson(const std::string& json_payload) {
  if (active_ && ws_.getReadyState() == ix::ReadyState::Open) {
    ws_.send(json_payload);
  }
}

void WsTelemetryClient::ParseIncomingMessage(const std::string& raw_text) {
  try {
    const auto j = nlohmann::json::parse(raw_text);
    if (!j.is_object()) return;

    core::TelemetryPacket pkt;
    pkt.t = j.value("t", 0.0);
    pkt.seq = j.value("seq", static_cast<std::uint64_t>(0));
    pkt.phase = j.value("phase", std::string("PATROL"));
    pkt.lock_state = j.value("lock_state", std::string("SEARCH"));

    pkt.vl = j.value("vl", 0.0);
    pkt.vr = j.value("vr", 0.0);
    pkt.vl_ref = j.value("vl_ref", pkt.vl);
    pkt.vr_ref = j.value("vr_ref", pkt.vr);

    if (j.contains("motors_m4") && j["motors_m4"].is_array() && j["motors_m4"].size() >= 4) {
      for (std::size_t i = 0; i < 4; ++i) {
        if (j["motors_m4"][i].is_number()) {
          pkt.motors_m4[i] = j["motors_m4"][i].get<double>();
        }
      }
    }

    pkt.pan_deg = j.value("pan_deg", 0.0);
    pkt.heading_err_deg = j.value("heading_err_deg", 0.0);

    if (j.contains("err_x") && j["err_x"].is_number()) {
      pkt.err_x = j["err_x"].get<double>();
    }
    if (j.contains("target_dist_m") && j["target_dist_m"].is_number()) {
      pkt.target_dist_m = j["target_dist_m"].get<double>();
    }

    if (j.contains("tof_mm") && j["tof_mm"].is_array() && j["tof_mm"].size() >= 3) {
      for (std::size_t i = 0; i < 3; ++i) {
        if (j["tof_mm"][i].is_number()) {
          pkt.tof_mm[i] = static_cast<int>(std::llround(j["tof_mm"][i].get<double>()));
        }
      }
    } else if (j.contains("tof_m") && j["tof_m"].is_array() && j["tof_m"].size() >= 3) {
      for (std::size_t i = 0; i < 3; ++i) {
        if (j["tof_m"][i].is_number()) {
          pkt.tof_mm[i] = static_cast<int>(std::llround(j["tof_m"][i].get<double>() * 1000.0));
        }
      }
    }

    pkt.battery_v = j.value("battery_v", 12.4);
    pkt.watchdog = j.value("wd", j.value("watchdog", 0));
    if (j.contains("ack") && j["ack"].is_string()) {
      pkt.ack = j["ack"].get<std::string>();
    }

    store_.PushPacket(std::move(pkt), core::TelemetrySource::WebSocket);
  } catch (...) {
    // Ignore non-JSON or malformed frames
  }
}

}  // namespace sheriff::net