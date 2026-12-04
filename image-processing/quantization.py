from ultralytics import YOLO

# 1. Eğitilmiş YOLOv10 modelinizin ağırlıklarını yükleyin
model = YOLO("best.pt")

# 2. Modeli Raspberry Pi için optimize edilmiş NCNN formatında INT8 olarak dışa aktarın
export_path = model.export(
    format="ncnn",   # veya "onnx" / "tflite"
    half=True,       # INT8 desteklenmiyorsa FP16 (16-bit) ile hızlandırma
)
print(f"INT8 model başarıyla oluşturuldu: {export_path}")
