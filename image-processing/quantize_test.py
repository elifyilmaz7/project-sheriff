import cv2
from ultralytics import YOLO
from kalman_filter import TargetTracker

class VisionModule:
    def __init__(self, model_path="best_ncnn_model"):
        # Modeli ve Kalman Filtresini başlat
        self.model = YOLO(model_path, task="detect")
        self.tracker = TargetTracker(dt=1.0/30.0)

    def process_frame(self, frame):
        """
        Kameradan veya simülasyondan gelen tek bir kareyi (frame) işler.
        MOD-CTRL'ün beklediği tüm değişkenleri standart bir sözlük olarak döndürür.
        """
        results = self.model.predict(frame, imgsz=640, conf=0.50, device="cpu", verbose=False)
        
        # MOD-CTRL İçin Varsayılan Çıktı Şablonu
        # Hedef yokken (LOST) koordinat ve boyut verileri null (None) olmalıdır.
        output = {
            "cx": None,
            "cy": None,
            "w": None,
            "h": None,
            "conf": None,
            "found_flag": False,
            "source": "LOST", # veya null
            "target_heading_deg": None # Rapora göre şasi kilit noktaları eklenene kadar boş
        }

        if len(results[0].boxes) > 0:
            # YOLO hedefi gördü
            best_box = results[0].boxes[0]
            output["conf"] = float(best_box.conf)
            x1, y1, x2, y2 = best_box.xyxy[0].tolist()
            
            meas_w = x2 - x1
            meas_h = y2 - y1
            meas_cx = x1 + meas_w / 2
            meas_cy = y1 + meas_h / 2
            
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
            output["found_flag"] = True
            output["source"] = "YOLO"
            
        else:
            # YOLO hedefi göremedi, Kalman tahmini kullanılıyor
            if self.tracker.is_tracking:
                self.tracker.missed_frames += 1
                
                if self.tracker.missed_frames <= self.tracker.max_missed:
                    pred = self.tracker.predict()
                    output["cx"], output["cy"] = pred[0], pred[1]
                    output["w"], output["h"] = pred[2], pred[3]
                    output["found_flag"] = True
                    output["source"] = "KALMAN"
                else:
                    # 15 kare (0.5 sn) sınırı aşıldı, takip tamamen kesildi
                    self.tracker.is_tracking = False

        return output

# --- KULLANIM ÖRNEĞİ (Simülasyon veya Fiziksel Araç Döngüsü) ---
if __name__ == "__main__":
    vision = VisionModule("Pi4_Araba_Modeli/yolov10n_150epoch/weights/best.onnx")
    cap = cv2.VideoCapture("test_videosu.mp4")

    while cap.isOpened():
        ret, frame = cap.read()
        if not ret: break

        # 1. Görüntüyü işle ve MOD-CTRL formatında veriyi al
        ctrl_data = vision.process_frame(frame)

        # 2. Çıktıyı doğrudan PID kontrolcülerine veya ana döngüye ilet
        # Örnek: steer_pid.compute(ctrl_data["cx"]), speed_pid.compute(ctrl_data["w"])
        print(ctrl_data)
