#pragma once

#include "core/TelemetryStore.hpp"

#include <ixwebsocket/IXWebSocket.h>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

namespace sheriff::net {

struct CameraFrameView {
  bool has_new_frame = false;
  int width = 0;
  int height = 0;
  double fps = 0.0;
  bool connected = false;
  std::string status_text = "IDLE";
};

class CameraStreamClient {
 public:
  CameraStreamClient();
  ~CameraStreamClient();

  CameraStreamClient(const CameraStreamClient&) = delete;
  CameraStreamClient& operator=(const CameraStreamClient&) = delete;

  void Connect(const std::string& ws_url);
  void Disconnect();
  bool IsActive() const { return active_.load(std::memory_order_acquire); }

  // Copies latest RGBA frame if dirty_ is true and clears dirty_
  CameraFrameView ConsumeLatestRgba(std::vector<std::uint8_t>& out_rgba);

  // Generates a synthetic YOLO/Kalman HUD preview when running in SIM 30Hz mode
  void RenderSimPreview(const core::TelemetrySnapshot& snap, double sim_time_s);

 private:
  void DecodeJpegBytes(const std::uint8_t* data, std::size_t len);
  void HandleIncomingMessage(const ix::WebSocketMessagePtr& msg);

  ix::WebSocket ws_;
  std::atomic<bool> active_{false};

  mutable std::mutex mutex_;
  std::vector<std::uint8_t> rgba_buffer_;
  int width_ = 0;
  int height_ = 0;
  bool dirty_ = false;
  bool connected_ = false;
  std::string status_text_ = "IDLE";
  double fps_ = 0.0;
  std::chrono::steady_clock::time_point last_frame_tp_{};
  bool has_prev_frame_ = false;
};

}  // namespace sheriff::net