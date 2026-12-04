from ultralytics import YOLO

# Eğittiğin modeli yükle
model = YOLO("Pi4_Araba_Modeli/yolov10n_150epoch/weights/best.pt")

# source=0 parametresi bilgisayarın birincil kamerasını (webcam) açar
# show=True kamera görüntüsünü ve çizilen kutuları ekrana yansıtır
model.predict(
    source=0,
    imgsz=640,
    conf=0.50,  # Doğruluk eşiği (0.50 = %50 altındaki tahminleri göstermez)
    show=True
)
