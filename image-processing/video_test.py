from ultralytics import YOLO

# Eğittiğin modeli yükle (Klasör adında 2 varsa burayı güncellemeyi unutma)
model = YOLO("Pi4_Araba_Modeli/yolov10n_150epoch/weights/best.pt")

# Test etmek istediğin video dosyasının tam adını buraya yaz
video_yolu = "test_videosu.mp4"

# Modeli video üzerinde çalıştır
model.predict(
    source=video_yolu,
    imgsz=640,
    conf=0.50,  # %50 ve üzeri güvenilirliğe sahip tahminleri gösterir
    show=True,  # İşlem sırasında videoyu ekranda izlemeni sağlar
    save=True   # Tespitlerin çizildiği yeni videoyu kaydeder
)

print("İşlem tamamlandı! Çizilmiş video 'runs/detect/predict' klasörüne kaydedildi.")
