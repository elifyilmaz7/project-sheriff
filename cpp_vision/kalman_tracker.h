#pragma once

#include "types.h"
#include "yolo_detector.h"
#include <opencv2/video/tracking.hpp>

class KalmanTracker {
public:
    explicit KalmanTracker(int max_lost = 3);

    // her karede bir kez cagir — tespit + takip + sonuc
    TrackResult process(const cv::Mat& frame,
                        YoloDetector& detector,
                        const Config& cfg,
                        int frame_count);

    void reset();
    bool active() const { return active_; }

private:
    cv::KalmanFilter kf_;
    bool   active_;
    int    lost_count_;
    int    max_lost_;
    float  confidence_;
    double last_time_;

    void  init_matrices();
    bool  predict(BBox& out, float max_w = 640.f, float max_h = 480.f, bool commit_state = false);
    void  update(const Detection& det);
    void  mark_missed();
    bool  is_tracking() const;
    bool  get_bbox(BBox& out, float max_w = 640.f, float max_h = 480.f) const;
    void  update_dt();

    static double now();
};
