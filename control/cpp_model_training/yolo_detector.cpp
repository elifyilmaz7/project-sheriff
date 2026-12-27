#include "yolo_detector.h"
#include <fstream>
#include <iostream>
#include <algorithm>

int YoloDetector::read_imgsz(const std::string& model_dir) {
    std::string path = model_dir + "/metadata.yaml";
    std::ifstream f(path);
    if (!f.is_open()) {
        std::cerr << "metadata.yaml acilamadi, 320 varsayiliyor\n";
        return 320;
    }
    std::string line;
    while (std::getline(f, line)) {
        if (line.find("imgsz") != std::string::npos) {
            std::string digits;
            for (char c : line) {
                if (std::isdigit(c)) digits += c;
                else if (!digits.empty()) break;
            }
            if (!digits.empty()) return std::stoi(digits);
        }
    }
    return 320;
}

bool YoloDetector::load(const std::string& model_dir) {
    imgsz_ = read_imgsz(model_dir);
    std::string param = model_dir + "/model.ncnn.param";
    std::string bin   = model_dir + "/model.ncnn.bin";

    net_.opt.use_vulkan_compute = false;
    net_.opt.num_threads = 4;

    if (net_.load_param(param.c_str()) != 0) {
        std::cerr << "param yuklenemedi: " << param << "\n";
        return false;
    }
    if (net_.load_model(bin.c_str()) != 0) {
        std::cerr << "bin yuklenemedi: " << bin << "\n";
        return false;
    }
    std::cout << "Model yuklendi (" << imgsz_ << "x" << imgsz_ << ")\n";
    return true;
}

ncnn::Mat YoloDetector::preprocess(const cv::Mat& frame,
                                    float& scale, int& pad_w, int& pad_h) {
    int fw = frame.cols, fh = frame.rows;
    scale = std::min((float)imgsz_ / fw, (float)imgsz_ / fh);
    int new_w = (int)(fw * scale);
    int new_h = (int)(fh * scale);
    pad_w = (imgsz_ - new_w) / 2;
    pad_h = (imgsz_ - new_h) / 2;

    cv::Mat resized;
    cv::resize(frame, resized, cv::Size(new_w, new_h));

    cv::Mat padded(imgsz_, imgsz_, CV_8UC3, cv::Scalar(114, 114, 114));
    resized.copyTo(padded(cv::Rect(pad_w, pad_h, new_w, new_h)));

    ncnn::Mat in = ncnn::Mat::from_pixels(
        padded.data, ncnn::Mat::PIXEL_BGR2RGB, imgsz_, imgsz_
    );

    const float norm[3] = {1 / 255.f, 1 / 255.f, 1 / 255.f};
    const float mean[3] = {0.f, 0.f, 0.f};
    in.substract_mean_normalize(mean, norm);

    return in;
}

bool YoloDetector::detect(const cv::Mat& frame, float conf_thr,
                           Detection& out) {
    float scale;
    int pad_w, pad_h;
    ncnn::Mat in = preprocess(frame, scale, pad_w, pad_h);

    ncnn::Extractor ex = net_.create_extractor();
    ex.input("in0", in);

    ncnn::Mat raw;
    ex.extract("out0", raw);

    // YOLOv8: [4+num_cls, num_boxes]
    int num_boxes  = raw.w;
    int num_fields = raw.h;
    int num_cls    = num_fields - 4;

    float best_conf = 0.f;
    Detection best{};

    for (int i = 0; i < num_boxes; i++) {
        float max_score = 0.f;
        for (int c = 0; c < num_cls; c++) {
            float s = raw.row(4 + c)[i];
            if (s > max_score) max_score = s;
        }
        if (max_score < conf_thr || max_score <= best_conf)
            continue;

        float cx = raw.row(0)[i];
        float cy = raw.row(1)[i];
        float bw = raw.row(2)[i];
        float bh = raw.row(3)[i];

        float x1 = (cx - bw / 2.f - pad_w) / scale;
        float y1 = (cy - bh / 2.f - pad_h) / scale;
        float x2 = (cx + bw / 2.f - pad_w) / scale;
        float y2 = (cy + bh / 2.f - pad_h) / scale;

        x1 = std::max(0.f, std::min(x1, (float)frame.cols));
        y1 = std::max(0.f, std::min(y1, (float)frame.rows));
        x2 = std::max(0.f, std::min(x2, (float)frame.cols));
        y2 = std::max(0.f, std::min(y2, (float)frame.rows));

        best_conf = max_score;
        best = {{x1, y1, x2, y2}, max_score};
    }

    if (best_conf >= conf_thr) {
        out = best;
        return true;
    }
    return false;
}
