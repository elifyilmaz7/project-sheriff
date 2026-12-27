#pragma once

#include "types.h"
#include <net.h>
#include <opencv2/opencv.hpp>
#include <string>

struct Detection {
    BBox  bbox;
    float confidence;
};

class YoloDetector {
public:
    bool load(const std::string& model_dir);

    // frame uzerinde tespit yap
    // basarili ise true, en iyi tespiti out'a yazar
    bool detect(const cv::Mat& frame, float conf_thr, Detection& out);

    int input_size() const { return imgsz_; }

private:
    ncnn::Net net_;
    int imgsz_ = 320;

    ncnn::Mat preprocess(const cv::Mat& frame,
                         float& scale, int& pad_w, int& pad_h);
    static int read_imgsz(const std::string& model_dir);
};
