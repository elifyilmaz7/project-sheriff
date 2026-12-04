from ultralytics import YOLO

# Eğittiğin modeli yükle
model = YOLO("Pi4_Araba_Modeli/yolov10n_150epoch/weights/best.pt")

# source parametresini 0 yerine video dosyasının adıyla değiştiriyoruz
model.predict(
    source="test_videosu.mp4",
    imgsz=640,
    conf=0.50,  # Doğruluk eşiği (0.50 = %50 altındaki tahminleri göstermez)
    show=True,  # İşlem sırasında videoyu ekranda izlemeni sağlar
    save=True   # Tespitlerin çizildiği videoyu 'runs/detect/predict' klasörüne kaydeder
)
