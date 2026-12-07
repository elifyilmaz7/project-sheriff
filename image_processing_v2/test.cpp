#include <opencv2/opencv.hpp>
#include <opencv2/dnn.hpp>
#include <ncnn/net.h>
#include <iostream>
#include <algorithm>
#include "kalman.hpp"

using namespace cv;
using namespace std;

int main() {
    ncnn::Net yolo;
    yolo.opt.use_vulkan_compute = false; 
    yolo.opt.num_threads = 4;

    if (yolo.load_param("best_ncnn_model/model.ncnn.param") != 0 || 
        yolo.load_model("best_ncnn_model/model.ncnn.bin") != 0) {
        cerr << "Error: Model files could not be loaded!" << endl;
        return -1;
    }

    VideoCapture cap("test_videosu.mp4");
    if (!cap.isOpened()) {
        cerr << "Error: Could not open video!" << endl;
        return -1;
    }

    KalmanTracker tracker;
    Mat frame;

    while (cap.read(frame)) {
        int img_w = frame.cols;
        int img_h = frame.rows;
        int target_size = 640; 
        
        float scale = min((float)target_size / img_w, (float)target_size / img_h);
        int new_w = img_w * scale;
        int new_h = img_h * scale;

        ncnn::Mat in = ncnn::Mat::from_pixels_resize(frame.data, ncnn::Mat::PIXEL_BGR2RGB, img_w, img_h, new_w, new_h);

        int top = (target_size - new_h) / 2;
        int bottom = target_size - new_h - top;
        int left = (target_size - new_w) / 2;
        int right = target_size - new_w - left;

        ncnn::Mat in_pad;
        ncnn::copy_make_border(in, in_pad, top, bottom, left, right, ncnn::BORDER_CONSTANT, 114.f);

        const float norm_vals[3] = {1 / 255.f, 1 / 255.f, 1 / 255.f};
        in_pad.substract_mean_normalize(0, norm_vals);

        ncnn::Extractor ex = yolo.create_extractor();
        ex.input("in0", in_pad); 
        ncnn::Mat out;
        ex.extract("out0", out); 

        vector<Rect> boxes;
        vector<float> scores;
        int num_boxes = (out.w == 8400) ? out.w : out.h; 

        for (int i = 0; i < num_boxes; i++) {
            float cx, cy, bw, bh, score;
            
            if (out.dims == 3) {
                cx = out.channel(0)[i]; cy = out.channel(1)[i];
                bw = out.channel(2)[i]; bh = out.channel(3)[i];
                score = out.channel(4)[i];
            } else {
                cx = out.row(0)[i]; cy = out.row(1)[i];
                bw = out.row(2)[i]; bh = out.row(3)[i];
                score = out.row(4)[i];
            }

            if (score > 0.40) {
                float orig_cx = (cx - left) / scale;
                float orig_cy = (cy - top)  / scale;
                float orig_w  = bw / scale;
                float orig_h  = bh / scale;

                float x1 = orig_cx - orig_w / 2.0f;
                float y1 = orig_cy - orig_h / 2.0f;

                boxes.push_back(Rect(x1, y1, orig_w, orig_h));
                scores.push_back(score);
            }
        }

        vector<int> indices;
        dnn::NMSBoxes(boxes, scores, 0.40f, 0.45f, indices);

        int best_idx = -1;
        float best_score = -1.0f;
        for (int idx : indices) {
            if (scores[idx] > best_score) {
                best_score = scores[idx];
                best_idx = idx;
            }
        }

        if (best_idx != -1) {
            Rect box = boxes[best_idx];
            int cx = box.x + box.width / 2;
            int cy = box.y + box.height / 2;

            if (!tracker.isInitialized()) {
                tracker.init(cx, cy);
            }

            tracker.predict(); 
            Point2f estimated = tracker.update(cx, cy);

            rectangle(frame, box, Scalar(0, 255, 0), 2);
            circle(frame, Point(cx, cy), 5, Scalar(0, 0, 255), -1); 
            circle(frame, estimated, 5, Scalar(255, 0, 0), -1);     
            
            string label = "source: YOLO | conf: " + to_string(best_score).substr(0, 4);
            putText(frame, label, Point(box.x, box.y - 10), FONT_HERSHEY_SIMPLEX, 0.6, Scalar(0, 255, 0), 2);
        } else {
            if (tracker.isInitialized()) {
                Point2f predicted = tracker.predict();
                circle(frame, predicted, 8, Scalar(0, 255, 255), -1); 
                putText(frame, "source: KALMAN", Point(predicted.x - 60, predicted.y - 20), 
                        FONT_HERSHEY_SIMPLEX, 0.7, Scalar(0, 255, 255), 2);
            } else {
                putText(frame, "SEARCHING...", Point(50, 50), FONT_HERSHEY_SIMPLEX, 1, Scalar(0, 0, 255), 3);
            }
        }

        imshow("Kalman Filter & YOLOv8 NCNN", frame);
        if (waitKey(1) == 'q') break;
    }

    cap.release();
    destroyAllWindows();
    return 0;
}
