#pragma once

#include <opencv2/opencv.hpp>
#include <string>

class Camera {
public:
    bool open(int width, int height, int fps = 30);
    bool read(cv::Mat& frame);
    void close();

    int width()  const { return width_; }
    int height() const { return height_; }

private:
    cv::VideoCapture cap_;
    int width_  = 0;
    int height_ = 0;
};
