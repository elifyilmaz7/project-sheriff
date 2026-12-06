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

int ParseTofMmValue(const nlohmann::json& v, double scale) {
  if (!v.is_number()) return 0;
  const int mm = static_cast<int>(std::llround(v.get<double>() * scale));
  return (mm > 0 && mm <= 2000) ? mm : 0;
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

    if (j.contains("lock_state") && j["lock_state"].is_string()) {
      pkt.lock_state = j["lock_state"].get<std::string>();
    } else if (j.contains("det_source") && j["det_source"].is_string()) {
      const std::string src = j["det_source"].get<std::string>();
      pkt.lock_state = (src == "KALMAN") ? "KALMAN" : (src == "YOLO" ? "LOCKED" : "SEARCH");
    } else if (j.contains("visible") && j["visible"].is_boolean()) {
      pkt.lock_state = j["visible"].get<bool>() ? "LOCKED" : "SEARCH";
    } else {
      pkt.lock_state = "SEARCH";
    }

    pkt.vl = j.value("vl", 0.0);
    pkt.vr = j.value("vr", 0.0);
    pkt.vl_ref = j.value("vl_ref", pkt.vl);
    pkt.vr_ref = j.value("vr_ref", pkt.vr);

    const char* m4_key = j.contains("motors_m4") ? "motors_m4" : (j.contains("m4") ? "m4" : nullptr);
    if (m4_key && j[m4_key].is_array() && j[m4_key].size() >= 4) {
      for (std::size_t i = 0; i < 4; ++i) {
        if (j[m4_key][i].is_number()) {
          pkt.motors_m4[i] = j[m4_key][i].get<double>();
        }
      }
    } else {
      pkt.motors_m4 = {pkt.vl, pkt.vl, pkt.vr, pkt.vr};
    }

    pkt.pan_deg = j.value("pan_deg", j.value("pan", 0.0));
    pkt.heading_err_deg = j.value("heading_err_deg", 0.0);

    if (j.contains("err_x") && j["err_x"].is_number()) {
      pkt.err_x = j["err_x"].get<double>();
    }
    if (j.contains("target_dist_m") && j["target_dist_m"].is_number()) {
      pkt.target_dist_m = j["target_dist_m"].get<double>();
    }

    if (j.contains("tof_mm") && j["tof_mm"].is_array() && j["tof_mm"].size() >= 3) {
      for (std::size_t i = 0; i < 3; ++i) pkt.tof_mm[i] = ParseTofMmValue(j["tof_mm"][i], 1.0);
    } else if (j.contains("tof") && j["tof"].is_array() && j["tof"].size() >= 3) {
      for (std::size_t i = 0; i < 3; ++i) pkt.tof_mm[i] = ParseTofMmValue(j["tof"][i], 1.0);
    } else if (j.contains("tof_m") && j["tof_m"].is_array() && j["tof_m"].size() >= 3) {
      for (std::size_t i = 0; i < 3; ++i) pkt.tof_mm[i] = ParseTofMmValue(j["tof_m"][i], 1000.0);
    }

    pkt.alert = (j.value("al", 0) != 0) || j.value("alert", false) || (pkt.phase == "NOTIFY");
    pkt.battery_v = j.value("battery_v", j.value("vbat", 12.4));
    pkt.watchdog = j.value("wd", j.value("watchdog", 0));
    if (j.contains("ack") && j["ack"].is_string()) {
      pkt.ack = j["ack"].get<std::string>();
    }

    store_.PushPacket(std::move(pkt), core::TelemetrySource::WebSocket);
  } catch (...) {
    // Ignore malformed frames
  }
}

}  // namespace sheriff::net