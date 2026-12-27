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
    float q_pos = 10.f, q_size = 5.f, q_vel = 50.f, q_svel = 5.f;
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

    for (int i = 0; i < 4; i++)
        kf_.transitionMatrix.at<float>(i, i + 4) = dt;
}

bool KalmanTracker::predict(BBox& out) {
    if (!active_) return false;
    update_dt();

    cv::Mat pred = kf_.predict();
    float cx = pred.at<float>(0);
    float cy = pred.at<float>(1);
    float w  = std::max(pred.at<float>(2), 10.f);
    float h  = std::max(pred.at<float>(3), 10.f);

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
        for (int i = 4; i < 8; i++) kf_.statePost.at<float>(i) = 0;
        active_ = true;
        last_time_ = now();
    } else {
        kf_.correct(meas);
    }
    lost_count_ = 0;
    confidence_ = det.confidence;
}

void KalmanTracker::mark_missed() {
    lost_count_++;
    confidence_ *= 0.80f;
}

bool KalmanTracker::is_tracking() const {
    return active_ && lost_count_ <= max_lost_;
}

bool KalmanTracker::get_bbox(BBox& out) const {
    if (!active_) return false;
    float cx = kf_.statePost.at<float>(0);
    float cy = kf_.statePost.at<float>(1);
    float w  = std::max(kf_.statePost.at<float>(2), 10.f);
    float h  = std::max(kf_.statePost.at<float>(3), 10.f);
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
    bool run_model = (frame_count % cfg.detect_every_n == 0) || !active_;
    bool detected  = false;
    Detection det{};
    BBox bbox{};

    if (run_model) {
        if (detector.detect(frame, cfg.conf_threshold, det)) {
            predict(bbox);
            update(det);
            detected = true;
        } else {
            predict(bbox);
            mark_missed();
        }
    } else {
        predict(bbox);
    }

    if (is_tracking()) {
        get_bbox(bbox);
        TrackState state;
        if (run_model && detected)       state = TrackState::DETECTED;
        else if (run_model && !detected) state = TrackState::LOST;
        else                             state = TrackState::PREDICTED;
        return {state, bbox, confidence_, run_model};
    }

    if (active_) reset();
    return {TrackState::NONE, {}, 0.f, run_model};
}
