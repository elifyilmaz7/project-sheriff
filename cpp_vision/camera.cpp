#include "camera.h"
#include <iostream>

bool Camera::open(int width, int height, int fps) {
    width_  = width;
    height_ = height;

    // 1. GStreamer + libcamerasrc (RPi kamera)
    std::string pipeline =
        "libcamerasrc ! "
        "video/x-raw,width=" + std::to_string(width) +
        ",height=" + std::to_string(height) +
        ",framerate=" + std::to_string(fps) + "/1 ! "
        "videoconvert ! video/x-raw,format=BGR ! appsink drop=true";

    cap_.open(pipeline, cv::CAP_GSTREAMER);
    if (cap_.isOpened()) {
        std::cout << "Kamera acildi (GStreamer)\n";
        return true;
    }

    // 2. V4L2 fallback (USB kamera)
    cap_.open(0, cv::CAP_V4L2);
    if (cap_.isOpened()) {
        cap_.set(cv::CAP_PROP_FRAME_WIDTH,  width);
        cap_.set(cv::CAP_PROP_FRAME_HEIGHT, height);
        std::cout << "Kamera acildi (V4L2)\n";
        return true;
    }

    // 3. default
    cap_.open(0);
    if (cap_.isOpened()) {
        std::cout << "Kamera acildi (default)\n";
        return true;
    }

    std::cerr << "Kamera acilamadi!\n";
    return false;
}

bool Camera::read(cv::Mat& frame) {
    cap_ >> frame;
    return !frame.empty();
}

void Camera::close() {
    cap_.release();
}
