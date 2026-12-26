#include "kalman_tracker.h"
#include <chrono>
#include <algorithm>

double KalmanTracker::now() {
    using namespace std::chrono;
    return duration<double>(steady_clock::now().time_since_epoch()).count();
}

KalmanTracker::KalmanTracker(int max_lost)
    : kf_(8, 4, 0), active_(false), lost_count_(0),
      max_lost_(max_lost), confidence_(0.f), last_time_(0) {
    init_matrices();
}

void KalmanTracker::init_matrices() {
    cv::setIdentity(kf_.transitionMatrix);

    kf_.measurementMatrix = cv::Mat::zeros(4, 8, CV_32F);
    for (int i = 0; i < 4; i++)
        kf_.measurementMatrix.at<float>(i, i) = 1;

    kf_.processNoiseCov = cv::Mat::eye(8, 8, CV_32F);
    float q_pos = 10.f, q_size = 5.f, q_vel = 50.f, q_svel = 0.f;
    kf_.processNoiseCov.at<float>(0, 0) = q_pos;
    kf_.processNoiseCov.at<float>(1, 1) = q_pos;
    kf_.processNoiseCov.at<float>(2, 2) = q_size;
    kf_.processNoiseCov.at<float>(3, 3) = q_size;
    kf_.processNoiseCov.at<float>(4, 4) = q_vel;
    kf_.processNoiseCov.at<float>(5, 5) = q_vel;
    kf_.processNoiseCov.at<float>(6, 6) = q_svel;
    kf_.processNoiseCov.at<float>(7, 7) = q_svel;

    cv::setIdentity(kf_.measurementNoiseCov, cv::Scalar(1.0));
    cv::setIdentity(kf_.errorCovPost, cv::Scalar(1.0));
    kf_.statePost = cv::Mat::zeros(8, 1, CV_32F);
}

void KalmanTracker::update_dt() {
    double t = now();
    float dt = (last_time_ > 0) ? (float)(t - last_time_) : 1.f / 30.f;
    dt = std::max(0.001f, std::min(dt, 0.5f));
    last_time_ = t;

    // Sadece merkez (cx, cy) hiz tahmini; boyut (w, h) savrulmasin
    for (int i = 0; i < 2; i++)
        kf_.transitionMatrix.at<float>(i, i + 4) = dt;
    kf_.transitionMatrix.at<float>(2, 6) = 0.f;
    kf_.transitionMatrix.at<float>(3, 7) = 0.f;
}

bool KalmanTracker::predict(BBox& out, float max_w, float max_h, bool commit_state) {
    if (!active_) return false;
    update_dt();

    // Kayip karelerde kutu ekranda ucup gitmesin
    if (lost_count_ > 0) {
        kf_.statePost.at<float>(4) = 0.f;
        kf_.statePost.at<float>(5) = 0.f;
    }
    kf_.statePost.at<float>(6) = 0.f;
    kf_.statePost.at<float>(7) = 0.f;

    cv::Mat pred = kf_.predict();
    if (commit_state) {
        kf_.statePre.copyTo(kf_.statePost);
        kf_.errorCovPre.copyTo(kf_.errorCovPost);
        if (lost_count_ > 0) {
            kf_.statePost.at<float>(4) = 0.f;
            kf_.statePost.at<float>(5) = 0.f;
        }
        kf_.statePost.at<float>(6) = 0.f;
        kf_.statePost.at<float>(7) = 0.f;
    }

    const float bound_w = std::max(10.f, max_w);
    const float bound_h = std::max(10.f, max_h);
    float cx = std::clamp(pred.at<float>(0), 0.f, bound_w);
    float cy = std::clamp(pred.at<float>(1), 0.f, bound_h);
    float w  = std::clamp(pred.at<float>(2), 10.f, bound_w);
    float h  = std::clamp(pred.at<float>(3), 10.f, bound_h);

    out = {cx - w/2, cy - h/2, cx + w/2, cy + h/2};
    return true;
}

void KalmanTracker::update(const Detection& det) {
    float cx = det.bbox.cx(), cy = det.bbox.cy();
    float w  = det.bbox.width(), h = det.bbox.height();
    cv::Mat meas = (cv::Mat_<float>(4, 1) << cx, cy, w, h);

    if (!active_) {
        kf_.statePost.at<float>(0) = cx;
        kf_.statePost.at<float>(1) = cy;
        kf_.statePost.at<float>(2) = w;
        kf_.statePost.at<float>(3) = h;
        for (int i = 4; i < 8; i++) kf_.statePost.at<float>(i) = 0.f;
        active_ = true;
        last_time_ = now();
    } else {
        kf_.correct(meas);
        kf_.statePost.at<float>(6) = 0.f;
        kf_.statePost.at<float>(7) = 0.f;
    }
    lost_count_ = 0;
    confidence_ = det.confidence;
}

void KalmanTracker::mark_missed() {
    if (!active_) return;
    lost_count_++;
    confidence_ *= 0.80f;
    for (int i = 4; i < 8; i++)
        kf_.statePost.at<float>(i) = 0.f;
}

bool KalmanTracker::is_tracking() const {
    return active_ && lost_count_ <= max_lost_;
}

bool KalmanTracker::get_bbox(BBox& out, float max_w, float max_h) const {
    if (!active_) return false;
    const float bound_w = std::max(10.f, max_w);
    const float bound_h = std::max(10.f, max_h);
    float cx = std::clamp(kf_.statePost.at<float>(0), 0.f, bound_w);
    float cy = std::clamp(kf_.statePost.at<float>(1), 0.f, bound_h);
    float w  = std::clamp(kf_.statePost.at<float>(2), 10.f, bound_w);
    float h  = std::clamp(kf_.statePost.at<float>(3), 10.f, bound_h);
    out = {cx - w/2, cy - h/2, cx + w/2, cy + h/2};
    return true;
}

void KalmanTracker::reset() {
    active_ = false;  lost_count_ = 0;
    confidence_ = 0.f;  last_time_ = 0;
    init_matrices();
}

TrackResult KalmanTracker::process(const cv::Mat& frame,
                                    YoloDetector& detector,
                                    const Config& cfg,
                                    int frame_count) {
    const float max_w = (frame.cols > 0) ? static_cast<float>(frame.cols)
                                         : static_cast<float>(std::max(cfg.camera_w, 10));
    const float max_h = (frame.rows > 0) ? static_cast<float>(frame.rows)
                                         : static_cast<float>(std::max(cfg.camera_h, 10));
    const int step_n = std::max(1, cfg.detect_every_n);

    // Hedef kayipken (lost_count_ > 0) her karede YOLO calistir ki hemen yakalasin veya 3 karede kessin
    bool run_model = (frame_count % step_n == 0) || !active_ || (lost_count_ > 0);
    bool detected  = false;
    Detection det{};
    BBox bbox{};

    if (run_model) {
        if (detector.detect(frame, cfg.conf_threshold, det)) {
            if (active_) {
                predict(bbox, max_w, max_h, false);
            }
            update(det);
            get_bbox(bbox, max_w, max_h);
            detected = true;
        } else if (active_) {
            mark_missed();
            if (is_tracking()) {
                predict(bbox, max_w, max_h, true);
            }
        }
    } else {
        predict(bbox, max_w, max_h, true);
    }

    if (is_tracking()) {
        TrackState state;
        if (run_model && detected)       state = TrackState::DETECTED;
        else if (run_model && !detected) state = TrackState::LOST;
        else                             state = TrackState::PREDICTED;
        return {state, bbox, confidence_, run_model};
    }

    if (active_) reset();
    return {TrackState::NONE, {}, 0.f, run_model};
}
