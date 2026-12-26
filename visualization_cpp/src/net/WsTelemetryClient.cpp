#include "net/WsTelemetryClient.hpp"

#include <ixwebsocket/IXNetSystem.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace sheriff::net {

namespace {
std::string BuildEndpointUrl(const std::string& base_url, const std::string& access_key) {
  if (access_key.empty()) {
    return base_url;
  }
  const char sep = (base_url.find('?') == std::string::npos) ? '?' : '&';
  return base_url + sep + "key=" + access_key;
}

double GetDoubleOr(const nlohmann::json& j, const char* key, double fallback) {
  auto it = j.find(key);
  if (it != j.end() && it->is_number()) {
    return it->get<double>();
  }
  return fallback;
}

int GetIntOr(const nlohmann::json& j, const char* key, int fallback) {
  auto it = j.find(key);
  if (it != j.end() && it->is_number_integer()) {
    return it->get<int>();
  }
  if (it != j.end() && it->is_number()) {
    return static_cast<int>(std::llround(it->get<double>()));
  }
  return fallback;
}

std::string GetStringOr(const nlohmann::json& j, const char* key, const std::string& fallback) {
  auto it = j.find(key);
  if (it != j.end() && it->is_string()) {
    return it->get<std::string>();
  }
  return fallback;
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
    } else if (msg->type == ix::WebSocketMessageType::Message && !msg->binary) {
      ParseIncomingMessage(msg->str);
    }
  });

  store_.SetConnectionState(false, "Connecting...");
  ws_.start();
  active_.store(true, std::memory_order_release);
}

void WsTelemetryClient::Disconnect() {
  if (!active_.exchange(false, std::memory_order_acq_rel)) return;
  ws_.stop();
  store_.SetConnectionState(false, "Disconnected");
}

void WsTelemetryClient::SendJson(const std::string& json_payload) {
  if (active_.load(std::memory_order_acquire) && ws_.getReadyState() == ix::ReadyState::Open) {
    ws_.send(json_payload);
  }
}

void WsTelemetryClient::ParseIncomingMessage(const std::string& raw_text) {
  try {
    const auto j = nlohmann::json::parse(raw_text);
    if (!j.is_object()) return;

    const std::string msg_type = GetStringOr(j, "type", "telemetry");

    // 1. Command ACK (server/schemas.h: ack)
    if (msg_type == "ack") {
      const int cmd_id = GetIntOr(j, "cmd_id", -1);
      const bool ok = j.contains("ok") && j["ok"].is_boolean() ? j["ok"].get<bool>() : false;
      const std::string reason = GetStringOr(j, "reason", "");

      char buf[160];
      if (ok) {
        if (reason.empty()) {
          std::snprintf(buf, sizeof(buf), "ACK OK (#%d)", cmd_id);
        } else {
          std::snprintf(buf, sizeof(buf), "ACK OK (#%d): %s", cmd_id, reason.c_str());
        }
      } else {
        std::snprintf(
            buf,
            sizeof(buf),
            "REJECTED (#%d): %s",
            cmd_id,
            reason.empty() ? "unknown reason" : reason.c_str());
      }
      store_.SetCommandAck(buf, ok);
      return;
    }

    // 2. Discrete Vehicle/Server Event (server/schemas.h: event)
    if (msg_type == "event") {
      const double ev_t = GetDoubleOr(j, "t", 0.0);
      const std::string ev_name = GetStringOr(j, "event", "EVENT");
      const std::string ev_phase = GetStringOr(j, "phase", "PATROL");
      std::string detail = ev_name;
      if (j.contains("data") && j["data"].is_object() && !j["data"].empty()) {
        detail += " " + j["data"].dump();
      }
      store_.PushExternalEvent(ev_t, ev_phase, ev_name, detail);
      return;
    }

    // 3. Heartbeat (server/schemas.h: heartbeat)
    if (msg_type == "heartbeat") {
      store_.NotifyLinkAlive();
      return;
    }

    // 4. Server Link Status (server/server.cpp: link)
    if (msg_type == "link") {
      const std::string st = GetStringOr(j, "status", "CONNECTED");
      const double loss_rate = GetDoubleOr(j, "loss_rate", 0.0);
      std::optional<double> rtt_ms = std::nullopt;
      if (j.contains("rtt_ms") && j["rtt_ms"].is_number()) {
        rtt_ms = j["rtt_ms"].get<double>();
      }
      store_.SetServerLinkStatus(st == "LINK_LOST", loss_rate, rtt_ms);
      return;
    }

    // Ignore non-telemetry messages
    if (msg_type != "telemetry") {
      return;
    }

    // 5. Telemetry Packet (server/schemas.h: telemetry)
    core::TelemetryPacket pkt;
    pkt.t = GetDoubleOr(j, "t", 0.0);
    pkt.seq = j.contains("seq") && j["seq"].is_number_unsigned()
                  ? j["seq"].get<std::uint64_t>()
                  : static_cast<std::uint64_t>(GetIntOr(j, "seq", 0));
    pkt.phase = GetStringOr(j, "phase", "PATROL");
    pkt.visible = j.contains("visible") && j["visible"].is_boolean() && j["visible"].get<bool>();

    if (j.contains("lock_state") && j["lock_state"].is_string()) {
      pkt.lock_state = j["lock_state"].get<std::string>();
    } else if (pkt.phase == "LOST") {
      pkt.lock_state = "SEARCH";
    } else if (j.contains("det_source") && j["det_source"].is_string()) {
      const std::string src = j["det_source"].get<std::string>();
      pkt.lock_state = (src == "KALMAN") ? "KALMAN" : (src == "YOLO" ? "LOCKED" : "SEARCH");
    } else {
      pkt.lock_state = pkt.visible ? "LOCKED" : "SEARCH";
    }

    // Wheel commands in percent [-100, +100]
    pkt.wheel_l = GetDoubleOr(j, "wheel_l", 0.0);
    pkt.wheel_r = GetDoubleOr(j, "wheel_r", 0.0);

    if (j.contains("motors_m4") && j["motors_m4"].is_array() && j["motors_m4"].size() >= 4) {
      for (std::size_t i = 0; i < 4; ++i) {
        if (j["motors_m4"][i].is_number()) {
          pkt.motors_m4[i] = j["motors_m4"][i].get<double>();
        }
      }
    } else {
      pkt.motors_m4 = {pkt.wheel_l, pkt.wheel_l, pkt.wheel_r, pkt.wheel_r};
    }

    pkt.pan_deg = GetDoubleOr(j, "pan_deg", GetDoubleOr(j, "pan", 0.0));
    pkt.heading_err_deg = GetDoubleOr(j, "heading_err_deg", 0.0);

    if (j.contains("err_x") && j["err_x"].is_number()) {
      pkt.err_x = j["err_x"].get<double>();
    }
    if (j.contains("w") && j["w"].is_number()) {
      pkt.w_px = j["w"].get<double>();
    }
    if (j.contains("conf") && j["conf"].is_number()) {
      pkt.conf = j["conf"].get<double>();
    }
    if (j.contains("target_heading_deg") && j["target_heading_deg"].is_number()) {
      pkt.target_heading_deg = j["target_heading_deg"].get<double>();
    }
    if (j.contains("target_dist_m") && j["target_dist_m"].is_number()) {
      pkt.target_dist_m = j["target_dist_m"].get<double>();
    }
    if (!pkt.target_dist_m.has_value() && pkt.visible && pkt.w_px.has_value() && *pkt.w_px > 1.0) {
      pkt.target_dist_m = std::clamp(0.60 * (190.0 / *pkt.w_px), 0.20, 4.0);
    }

    if (j.contains("tof") && j["tof"].is_array() && j["tof"].size() >= 3) {
      for (std::size_t i = 0; i < 3; ++i) pkt.tof_mm[i] = ParseTofMmValue(j["tof"][i], 1.0);
    } else if (j.contains("tof_mm") && j["tof_mm"].is_array() && j["tof_mm"].size() >= 3) {
      for (std::size_t i = 0; i < 3; ++i) pkt.tof_mm[i] = ParseTofMmValue(j["tof_mm"][i], 1.0);
    } else if (j.contains("tof_m") && j["tof_m"].is_array() && j["tof_m"].size() >= 3) {
      for (std::size_t i = 0; i < 3; ++i) pkt.tof_mm[i] = ParseTofMmValue(j["tof_m"][i], 1000.0);
    }

    pkt.alert = (GetIntOr(j, "al", 0) != 0) ||
                (j.contains("alert") && j["alert"].is_boolean() && j["alert"].get<bool>()) ||
                (pkt.phase == "NOTIFY");
    pkt.battery_v = GetDoubleOr(j, "battery_v", GetDoubleOr(j, "vbat", 12.4));
    pkt.watchdog = GetIntOr(j, "wd", GetIntOr(j, "watchdog", 0));
    pkt.capture_count_s = GetIntOr(j, "capture_count_s", 0);

    store_.PushPacket(std::move(pkt), core::TelemetrySource::WebSocket);
  } catch (...) {
    // Ignore malformed frames
  }
}

}  // namespace sheriff::net