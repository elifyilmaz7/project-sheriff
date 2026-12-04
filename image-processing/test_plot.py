import matplotlib
matplotlib.use('TkAgg')  # Qt çökme hatasını önlemek için Tkinter altyapısı

import cv2
import numpy as np
import matplotlib.pyplot as plt
from vision_module import VisionModule

# 1. Görüntü İşleme Modülünü Başlat
vision = VisionModule("Pi4_Araba_Modeli/yolov10n_150epoch/weights/best.onnx")
cap = cv2.VideoCapture("test_videosu.mp4")

# 2. Matplotlib 2x2 Dashboard Kurulumu
plt.ion()
fig, axs = plt.subplots(2, 2, figsize=(12, 8))
fig.canvas.manager.set_window_title("SHERIFF MOD-UI Canlı Tüm Çıktılar")
fig.tight_layout(pad=4.0)

# Alt grafik (subplot) atamaları
ax_center = axs[0, 0]  # cx, cy
ax_size = axs[0, 1]    # w, h
ax_conf = axs[1, 0]    # confidence
ax_status = axs[1, 1]  # YOLO / KALMAN / LOST

# Veri hafızası
history = {
    "frames": [],
    "cx": [], "cy": [],
    "w": [], "h": [],
    "conf": [],
    "status": []  # YOLO:2, KALMAN:1, LOST:0
}
frame_count = 0

while cap.isOpened():
    ret, frame = cap.read()
    if not ret:
        break

    frame_count += 1
    ctrl_data = vision.process_frame(frame)
    
    # --- VİDEO ÇİZİM İŞLEMLERİ ---
    if ctrl_data["found_flag"]:
        cx, cy, w, h = ctrl_data["cx"], ctrl_data["cy"], ctrl_data["w"], ctrl_data["h"]
        source = ctrl_data["source"]
        
        x1, y1 = int(cx - w / 2), int(cy - h / 2)
        x2, y2 = int(cx + w / 2), int(cy + h / 2)
        
        color = (0, 255, 0) if source == "YOLO" else (0, 165, 255)
        cv2.rectangle(frame, (x1, y1), (x2, y2), color, 2)
        cv2.putText(frame, source, (x1, y1 - 10), cv2.FONT_HERSHEY_SIMPLEX, 0.7, color, 2)
        cv2.circle(frame, (int(cx), int(cy)), 5, (0, 0, 255), -1)
        
        # Grafik için status sayısal değeri
        status_val = 2 if source == "YOLO" else 1
    else:
        cv2.putText(frame, "LOST", (50, 50), cv2.FONT_HERSHEY_SIMPLEX, 1, (0, 0, 255), 3)
        status_val = 0

    cv2.imshow("SHERIFF - Kamera Akisi", frame)

    # --- GRAFİK VERİLERİNİ KAYDET (Kayıp veriler np.nan) ---
    history["frames"].append(frame_count)
    history["cx"].append(ctrl_data["cx"] if ctrl_data["cx"] is not None else np.nan)
    history["cy"].append(ctrl_data["cy"] if ctrl_data["cy"] is not None else np.nan)
    history["w"].append(ctrl_data["w"] if ctrl_data["w"] is not None else np.nan)
    history["h"].append(ctrl_data["h"] if ctrl_data["h"] is not None else np.nan)
    history["conf"].append(ctrl_data["conf"] if ctrl_data["conf"] is not None else np.nan)
    history["status"].append(status_val)

    # Son 150 kareyi (yaklaşık 5 saniye) grafikte tut
    if len(history["frames"]) > 150:
        for key in history.keys():
            history[key].pop(0)

    # Performans için her 3 karede bir grafiği yenile
    if frame_count % 3 == 0:
        # 1. cx ve cy (Merkez Koordinatları)
        ax_center.clear()
        ax_center.plot(history["frames"], history["cx"], color='blue', label='cx (Pan)')
        ax_center.plot(history["frames"], history["cy"], color='cyan', label='cy (Tilt)')
        ax_center.set_title("Kamera Merkez Koordinatları")
        ax_center.set_ylim(0, 640)
        ax_center.legend(loc="upper right")
        
        # 2. w ve h (Kutu Boyutları)
        ax_size.clear()
        ax_size.plot(history["frames"], history["w"], color='red', label='w (Mesafe Proxy)')
        ax_size.plot(history["frames"], history["h"], color='magenta', label='h')
        ax_size.set_title("Hedef Boyutları")
        ax_size.set_ylim(0, 640)
        ax_size.legend(loc="upper right")

        # 3. Güven Skoru (Confidence)
        ax_conf.clear()
        ax_conf.plot(history["frames"], history["conf"], color='green')
        ax_conf.set_title("YOLO Güven Skoru (Confidence)")
        ax_conf.set_ylim(0, 1.1)

        # 4. Takip Durumu (YOLO / KALMAN / LOST)
        ax_status.clear()
        ax_status.step(history["frames"], history["status"], color='orange', where='post')
        ax_status.set_title("Veri Kaynağı Durumu")
        ax_status.set_yticks([0, 1, 2])
        ax_status.set_yticklabels(["LOST", "KALMAN", "YOLO"])
        ax_status.set_ylim(-0.5, 2.5)

        plt.pause(0.001)

    if cv2.waitKey(1) & 0xFF == ord('q'):
        break

cap.release()
cv2.destroyAllWindows()
plt.ioff()
plt.show()
