#pragma once

#include "types.h"
#include <opencv2/opencv.hpp>
#include <chrono>
#include <string>

class Display {
public:
    explicit Display(const std::string& window_name = "Tracker");
    ~Display();

    // frame ciz + goster + FPS guncelle, tus dondur (-1 = yok)
    int update(cv::Mat& frame, const TrackResult& result, const Config& cfg);

    float fps() const { return fps_; }

private:
    std::string window_name_;
    float fps_ = 0.f;
    int   fps_frames_ = 0;
    std::chrono::steady_clock::time_point fps_t0_;

    void draw_tracking(cv::Mat& frame, const TrackResult& result);
    void draw_hud(cv::Mat& frame, const TrackResult& result, const Config& cfg);
    void tick_fps();
};
