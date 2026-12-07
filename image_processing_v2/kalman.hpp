#ifndef KALMAN_HPP
#define KALMAN_HPP

#include <opencv2/opencv.hpp>
#include <opencv2/video/tracking.hpp>

class KalmanTracker {
private:
    cv::KalmanFilter kf;
    cv::Mat meas;
    bool initialized;

public:
    KalmanTracker() {
        kf = cv::KalmanFilter(4, 2, 0);
        meas = cv::Mat(2, 1, CV_32F);
        initialized = false;

        kf.transitionMatrix = (cv::Mat_<float>(4, 4) << 
            1, 0, 1, 0,
            0, 1, 0, 1,
            0, 0, 1, 0,
            0, 0, 0, 1);

        kf.measurementMatrix = cv::Mat::zeros(2, 4, CV_32F);
        kf.measurementMatrix.at<float>(0, 0) = 1.0f;
        kf.measurementMatrix.at<float>(1, 1) = 1.0f;

        cv::setIdentity(kf.processNoiseCov, cv::Scalar::all(1e-2));       
        cv::setIdentity(kf.measurementNoiseCov, cv::Scalar::all(1e-1));    
        cv::setIdentity(kf.errorCovPost, cv::Scalar::all(1));
    }

    void init(float x, float y) {
        kf.statePre.at<float>(0) = x;
        kf.statePre.at<float>(1) = y;
        kf.statePre.at<float>(2) = 0;
        kf.statePre.at<float>(3) = 0;
        
        kf.statePost.at<float>(0) = x;
        kf.statePost.at<float>(1) = y;
        kf.statePost.at<float>(2) = 0;
        kf.statePost.at<float>(3) = 0;
        
        initialized = true;
    }

    cv::Point2f predict() {
        cv::Mat prediction = kf.predict();
        return cv::Point2f(prediction.at<float>(0), prediction.at<float>(1));
    }

    cv::Point2f update(float x, float y) {
        meas.at<float>(0) = x;
        meas.at<float>(1) = y;
        cv::Mat estimated = kf.correct(meas);
        return cv::Point2f(estimated.at<float>(0), estimated.at<float>(1));
    }
    
    bool isInitialized() const {
        return initialized;
    }
};

#endif
