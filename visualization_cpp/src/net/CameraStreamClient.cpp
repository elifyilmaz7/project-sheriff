#include "net/CameraStreamClient.hpp"

#include "stb_image.h"
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace sheriff::net {

namespace {
std::vector<std::uint8_t> DecodeBase64(const std::string& encoded) {
  static constexpr int kDecTable[256] = {
      -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
      -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
      -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,62,-1,-1,-1,63,
      52,53,54,55,56,57,58,59,60,61,-1,-1,-1,-1,-1,-1,
      -1, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9,10,11,12,13,14,
      15,16,17,18,19,20,21,22,23,24,25,-1,-1,-1,-1,-1,
      -1,26,27,28,29,30,31,32,33,34,35,36,37,38,39,40,
      41,42,43,44,45,46,47,48,49,50,51,-1,-1,-1,-1,-1,
      -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
      -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
      -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
      -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
      -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
      -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
      -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
      -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1
  };

  std::vector<std::uint8_t> out;
  out.reserve((encoded.size() * 3) / 4);
  int val = 0;
  int valb = -8;
  for (unsigned char c : encoded) {
    const int d = kDecTable[c];
    if (d == -1) continue;
    val = (val << 6) + d;
    valb += 6;
    if (valb >= 0) {
      out.push_back(static_cast<std::uint8_t>((val >> valb) & 0xFF));
      valb -= 8;
    }
  }
  return out;
}

void PutPixel(std::vector<std::uint8_t>& buf, int w, int h, int x, int y, std::uint8_t r, std::uint8_t g, std::uint8_t b) {
  if (x < 0 || x >= w || y < 0 || y >= h) return;
  const std::size_t idx = static_cast<std::size_t>((y * w + x) * 4);
  buf[idx + 0] = r;
  buf[idx + 1] = g;
  buf[idx + 2] = b;
  buf[idx + 3] = 255;
}

void DrawRectOutline(
    std::vector<std::uint8_t>& buf,
    int w,
    int h,
    int x0,
    int y0,
    int x1,
    int y1,
    int thickness,
    std::uint8_t r,
    std::uint8_t g,
    std::uint8_t b) {
  for (int t = 0; t < thickness; ++t) {
    for (int x = x0 - t; x <= x1 + t; ++x) {
      PutPixel(buf, w, h, x, y0 - t, r, g, b);
      PutPixel(buf, w, h, x, y1 + t, r, g, b);
    }
    for (int y = y0 - t; y <= y1 + t; ++y) {
      PutPixel(buf, w, h, x0 - t, y, r, g, b);
      PutPixel(buf, w, h, x1 + t, y, r, g, b);
    }
  }
}
}  // namespace

CameraStreamClient::CameraStreamClient() = default;

CameraStreamClient::~CameraStreamClient() {
  Disconnect();
}

void CameraStreamClient::Connect(const std::string& ws_url) {
  Disconnect();
  if (ws_url.empty()) return;

  ws_.setUrl(ws_url);
  ws_.enableAutomaticReconnection();
  ws_.setMinWaitBetweenReconnectionRetries(1000);
  ws_.setMaxWaitBetweenReconnectionRetries(4000);

  ws_.setOnMessageCallback([this](const ix::WebSocketMessagePtr& msg) {
    HandleIncomingMessage(msg);
  });

  {
    std::lock_guard<std::mutex> lock(mutex_);
    connected_ = false;
    status_text_ = "CONNECTING...";
    has_prev_frame_ = false;
    fps_ = 0.0;
  }

  ws_.start();
  active_.store(true, std::memory_order_release);
}

void CameraStreamClient::Disconnect() {
  if (!active_.exchange(false, std::memory_order_acq_rel)) return;
  ws_.stop();
  std::lock_guard<std::mutex> lock(mutex_);
  connected_ = false;
  status_text_ = "DISCONNECTED";
  fps_ = 0.0;
}

void CameraStreamClient::HandleIncomingMessage(const ix::WebSocketMessagePtr& msg) {
  if (msg->type == ix::WebSocketMessageType::Open) {
    std::lock_guard<std::mutex> lock(mutex_);
    connected_ = true;
    status_text_ = "LIVE STREAM";
  } else if (msg->type == ix::WebSocketMessageType::Close) {
    std::lock_guard<std::mutex> lock(mutex_);
    connected_ = false;
    status_text_ = "CLOSED";
    fps_ = 0.0;
  } else if (msg->type == ix::WebSocketMessageType::Error) {
    std::lock_guard<std::mutex> lock(mutex_);
    connected_ = false;
    status_text_ = "ERR: " + msg->errorInfo.reason;
    fps_ = 0.0;
  } else if (msg->type == ix::WebSocketMessageType::Message) {
    if (msg->binary) {
      DecodeJpegBytes(reinterpret_cast<const std::uint8_t*>(msg->str.data()), msg->str.size());
    } else {
      try {
        const auto j = nlohmann::json::parse(msg->str);
        if (!j.is_object()) return;
        const char* b64_key = j.contains("jpeg_b64") ? "jpeg_b64" : (j.contains("image") ? "image" : nullptr);
        if (b64_key && j[b64_key].is_string()) {
          std::string b64 = j[b64_key].get<std::string>();
          const std::size_t comma = b64.find(',');
          if (comma != std::string::npos) {
            b64 = b64.substr(comma + 1);
          }
          const auto bytes = DecodeBase64(b64);
          if (!bytes.empty()) {
            DecodeJpegBytes(bytes.data(), bytes.size());
          }
        }
      } catch (...) {
        // Ignore non-frame JSON messages
      }
    }
  }
}

void CameraStreamClient::DecodeJpegBytes(const std::uint8_t* data, std::size_t len) {
  if (!data || len < 4) return;
  int w = 0;
  int h = 0;
  int channels = 0;
  stbi_uc* pixels = stbi_load_from_memory(data, static_cast<int>(len), &w, &h, &channels, 4);
  if (!pixels || w <= 0 || h <= 0) {
    if (pixels) stbi_image_free(pixels);
    return;
  }

  const auto now = std::chrono::steady_clock::now();
  const std::size_t byte_count = static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4;

  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (has_prev_frame_) {
      const double dt = std::chrono::duration<double>(now - last_frame_tp_).count();
      if (dt > 1e-4 && dt < 2.0) {
        const double inst = 1.0 / dt;
        fps_ = (fps_ <= 0.1) ? inst : (0.85 * fps_ + 0.15 * inst);
      }
    }
    last_frame_tp_ = now;
    has_prev_frame_ = true;
    connected_ = true;
    status_text_ = "LIVE";

    rgba_buffer_.resize(byte_count);
    std::memcpy(rgba_buffer_.data(), pixels, byte_count);
    width_ = w;
    height_ = h;
    dirty_ = true;
  }

  stbi_image_free(pixels);
}

CameraFrameView CameraStreamClient::ConsumeLatestRgba(std::vector<std::uint8_t>& out_rgba) {
  std::lock_guard<std::mutex> lock(mutex_);
  CameraFrameView view;
  view.width = width_;
  view.height = height_;
  view.fps = fps_;
  view.connected = connected_;
  view.status_text = status_text_;
  view.has_new_frame = dirty_ && !rgba_buffer_.empty();
  if (view.has_new_frame) {
    out_rgba = rgba_buffer_;
    dirty_ = false;
  }
  return view;
}

void CameraStreamClient::RenderSimPreview(const core::TelemetrySnapshot& snap, double sim_time_s) {
  constexpr int kW = 320;
  constexpr int kH = 180;

  std::lock_guard<std::mutex> lock(mutex_);
  rgba_buffer_.resize(static_cast<std::size_t>(kW * kH * 4));
  width_ = kW;
  height_ = kH;
  connected_ = true;
  status_text_ = "SIM CAM";
  fps_ = 30.0;
  dirty_ = true;

  // Light studio sky & perspective floor background
  const int horizon_y = 66;
  for (int y = 0; y < kH; ++y) {
    for (int x = 0; x < kW; ++x) {
      std::uint8_t r = 242, g = 245, b = 250;
      if (y == horizon_y) {
        r = 176;
        g = 186;
        b = 202;
      } else if (y > horizon_y) {
        const float depth = static_cast<float>(y - horizon_y) / static_cast<float>(kH - horizon_y);
        r = static_cast<std::uint8_t>(232 - depth * 18);
        g = static_cast<std::uint8_t>(236 - depth * 17);
        b = static_cast<std::uint8_t>(243 - depth * 15);

        const int grid_step = std::max(12, static_cast<int>(14 + depth * 36));
        if (((x - kW / 2) % grid_step == 0) || ((y - horizon_y) % std::max(8, grid_step / 2) == 0)) {
          r = static_cast<std::uint8_t>(r - 24);
          g = static_cast<std::uint8_t>(g - 22);
          b = static_cast<std::uint8_t>(b - 18);
        }
      }
      PutPixel(rgba_buffer_, kW, kH, x, y, r, g, b);
    }
  }

  // Center optical reticle
  for (int x = kW / 2 - 14; x <= kW / 2 + 14; ++x) PutPixel(rgba_buffer_, kW, kH, x, kH / 2, 105, 118, 138);
  for (int y = kH / 2 - 14; y <= kH / 2 + 14; ++y) PutPixel(rgba_buffer_, kW, kH, kW / 2, y, 105, 118, 138);

  // Draw simulated OUTLAW silhouette + YOLO/KALMAN bounding box if target is visible
  if (snap.latest && snap.latest->target_dist_m.has_value()) {
    const double dist = std::clamp(*snap.latest->target_dist_m, 0.35, 2.5);
    const double err_x = snap.latest->err_x.value_or(0.0);
    const int cx = std::clamp(static_cast<int>(kW * 0.5 + (err_x / 320.0) * (kW * 0.45)), 36, kW - 36);
    const int box_w = std::clamp(static_cast<int>(92.0 / dist), 26, 150);
    const int box_h = std::clamp(static_cast<int>(64.0 / dist), 20, 108);
    const int cy = std::clamp(horizon_y + static_cast<int>(48.0 / dist), horizon_y + 10, kH - box_h / 2 - 8);

    const int x0 = cx - box_w / 2;
    const int y0 = cy - box_h / 2;
    const int x1 = cx + box_w / 2;
    const int y1 = cy + box_h / 2;

    // Orange OUTLAW chassis inside bbox
    for (int y = y0 + 5; y <= y1 - 5; ++y) {
      for (int x = x0 + 6; x <= x1 - 6; ++x) {
        PutPixel(rgba_buffer_, kW, kH, x, y, 224, 102, 24);
      }
    }

    const bool is_kalman = (snap.latest->lock_state == "KALMAN");
    const std::uint8_t br = is_kalman ? 204 : 14;
    const std::uint8_t bg = is_kalman ? 122 : 145;
    const std::uint8_t bb = is_kalman ? 6   : 90;
    DrawRectOutline(rgba_buffer_, kW, kH, x0, y0, x1, y1, 2, br, bg, bb);
  } else {
    // Scanning sweep bar during PATROL / LOST
    const int scan_x = static_cast<int>((0.5 + 0.45 * std::sin(sim_time_s * 2.2)) * kW);
    for (int y = 14; y < kH - 14; ++y) {
      PutPixel(rgba_buffer_, kW, kH, scan_x, y, 29, 95, 214);
    }
  }
}

}  // namespace sheriff::net