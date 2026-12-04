import cv2
from ultralytics import YOLO
from kalman_filter import TargetTracker

class VisionModule:
    def __init__(self, model_path="Pi4_Araba_Modeli/yolov10n_150epoch/weights/best.onnx"):
        self.model = YOLO(model_path, task="detect")
        self.tracker = TargetTracker(dt=1.0/30.0)

    def process_frame(self, frame):
        results = self.model.predict(frame, imgsz=640, conf=0.50, device="cpu", verbose=False)
        
        output = {
            "cx": None, "cy": None, "w": None, "h": None,
            "conf": None, "found_flag": False, "source": "LOST", "target_heading_deg": None
        }

        if len(results[0].boxes) > 0:
            best_box = results[0].boxes[0]
            output["conf"] = float(best_box.conf)
            x1, y1, x2, y2 = best_box.xyxy[0].tolist()
            
            meas_w, meas_h = x2 - x1, y2 - y1
            meas_cx, meas_cy = x1 + meas_w / 2, y1 + meas_h / 2
            
            if not self.tracker.is_tracking:
                self.tracker.initiate([meas_cx, meas_cy, meas_w, meas_h])
                output["cx"], output["cy"] = meas_cx, meas_cy
                output["w"], output["h"] = meas_w, meas_h
            else:
                self.tracker.predict() 
                pred = self.tracker.update([meas_cx, meas_cy, meas_w, meas_h]) 
                output["cx"], output["cy"] = pred[0], pred[1]
                output["w"], output["h"] = pred[2], pred[3]

            self.tracker.missed_frames = 0
            output["found_flag"], output["source"] = True, "YOLO"
            
        else:
            if self.tracker.is_tracking:
                self.tracker.missed_frames += 1
                if self.tracker.missed_frames <= self.tracker.max_missed:
                    pred = self.tracker.predict()
                    output["cx"], output["cy"] = pred[0], pred[1]
                    output["w"], output["h"] = pred[2], pred[3]
                    output["found_flag"], output["source"] = True, "KALMAN"
                else:
                    self.tracker.is_tracking = False

        return output