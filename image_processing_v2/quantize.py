from ultralytics import YOLO

# 1. Zaten eğittiğimiz en iyi YOLOv8 modelini yükle
en_iyi_model_yolu = "Pi4_Araba_Modeli/yolov8n_egitim/weights/best.pt"
model = YOLO(en_iyi_model_yolu)

# 2. Modeli FP16 (Half-Precision) kuantizasyonu ile NCNN'e dönüştür
print("FP16 Kuantizasyonu ile NCNN formatına dönüştürülüyor...")
model.export(format="ncnn", half=True)

print("Kuantizasyon ve dönüştürme tamamlandı! best_ncnn_model klasörünü kullanabilirsiniz.")
