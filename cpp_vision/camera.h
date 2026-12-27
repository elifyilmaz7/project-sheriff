#pragma once

#include <opencv2/opencv.hpp>
#include <string>

class Camera {
public:
    bool open(int width, int height, int fps = 30, bool rotate_180 = false);
    bool read(cv::Mat& frame);
    void close();

    int  width()      const { return width_; }
    int  height()     const { return height_; }
    bool rotate_180() const { return rotate_180_; }

private:
    cv::VideoCapture cap_;
    int  width_      = 0;
    int  height_     = 0;
    bool rotate_180_ = false;
};
