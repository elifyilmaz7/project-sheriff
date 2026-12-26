#include "display.h"
#include <cstdio>

// Renkler (BGR)
static const cv::Scalar GREEN (0, 255, 0);
static const cv::Scalar YELLOW(0, 255, 255);
static const cv::Scalar RED   (0, 0, 255);
static const cv::Scalar WHITE (255, 255, 255);
static const cv::Scalar GRAY  (200, 200, 200);

Display::Display(const std::string& window_name)
    : window_name_(window_name),
      fps_t0_(std::chrono::steady_clock::now()) {}

Display::~Display() {
    cv::destroyAllWindows();
}

void Display::draw_tracking(cv::Mat& frame, const TrackResult& result) {
    if (!result.has_target()) return;

    cv::Scalar color;
    const char* prefix;

    switch (result.state) {
        case TrackState::DETECTED:  color = GREEN;  prefix = "Tespit";  break;
        case TrackState::LOST:      color = RED;    prefix = "Kayip";   break;
        case TrackState::PREDICTED: color = YELLOW; prefix = "Tahmin";  break;
        default: return;
    }

    char buf[64];
    snprintf(buf, sizeof(buf), "%s %.0f%%", prefix, result.confidence * 100);

    const BBox& b = result.bbox;
    cv::rectangle(frame,
                  cv::Point((int)b.x1, (int)b.y1),
                  cv::Point((int)b.x2, (int)b.y2),
                  color, 2);
    cv::putText(frame, buf,
                cv::Point((int)b.x1, (int)b.y1 - 8),
                cv::FONT_HERSHEY_SIMPLEX, 0.55, color, 2);
}

void Display::draw_hud(cv::Mat& frame, const TrackResult& result,
                        const Config& cfg) {
    char buf[128];
    const char* mode = result.ran_model ? "MODEL" : "KALMAN";

    snprintf(buf, sizeof(buf), "FPS: %.1f  [%s]", fps_, mode);
    cv::putText(frame, buf, cv::Point(10, 30),
                cv::FONT_HERSHEY_SIMPLEX, 0.7, WHITE, 2);

    snprintf(buf, sizeof(buf), "Her %d. karede tespit", cfg.detect_every_n);
    cv::putText(frame, buf, cv::Point(10, 58),
                cv::FONT_HERSHEY_SIMPLEX, 0.50, GRAY, 1);
}

void Display::tick_fps() {
    fps_frames_++;
    auto now = std::chrono::steady_clock::now();
    double elapsed = std::chrono::duration<double>(now - fps_t0_).count();
    if (elapsed >= 1.0) {
        fps_ = fps_frames_ / (float)elapsed;
        fps_frames_ = 0;
        fps_t0_ = now;
    }
}

int Display::update(cv::Mat& frame, const TrackResult& result,
                     const Config& cfg) {
    tick_fps();
    draw_tracking(frame, result);
    draw_hud(frame, result, cfg);
    cv::imshow(window_name_, frame);
    return cv::waitKey(1) & 0xFF;
}
