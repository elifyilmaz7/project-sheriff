import os
import shutil
import random
from ultralytics import YOLO

def veri_setini_hazirla():
    kaynak_klasorler = [
        "Baris", "emine_data_set", 
        "Mehmet_Ali1", "Mehmet_Ali2", "part1"
    ]
    
    hedef_klasor = "final_dataset"
    
    # Eski kalıntı varsa temizle ve yeni klasörleri oluştur
    if os.path.exists(hedef_klasor):
        shutil.rmtree(hedef_klasor)
        
    for alt in ["images/train", "images/val", "labels/train", "labels/val"]:
        os.makedirs(os.path.join(hedef_klasor, alt), exist_ok=True)

    tum_ciftler = []

    for klasor in kaynak_klasorler:
        if not os.path.exists(klasor):
            print(f"Uyarı: '{klasor}' bulunamadı, atlanıyor.")
            continue

        resim_sozlugu = {}
        etiket_sozlugu = {}

        # Klasör içindeki tüm resim ve txt dosyalarını isimlerine göre indeksle
        for root, _, files in os.walk(klasor):
            for file in files:
                dosya_adi, uzanti = os.path.splitext(file)
                tam_yol = os.path.join(root, file)
                
                if uzanti.lower() in ['.jpg', '.jpeg', '.png', '.webp']:
                    resim_sozlugu[dosya_adi] = tam_yol
                elif uzanti.lower() == '.txt' and file.lower() != 'classes.txt':
                    etiket_sozlugu[dosya_adi] = tam_yol

        # İsimleri eşleşen resim ve etiketleri birleştir
        klasor_eslesme = 0
        for dosya_adi, resim_yolu in resim_sozlugu.items():
            if dosya_adi in etiket_sozlugu:
                tum_ciftler.append((klasor, resim_yolu, etiket_sozlugu[dosya_adi]))
                klasor_eslesme += 1

        print(f"'{klasor}' klasöründen {klasor_eslesme} adet resim-etiket çifti alındı.")

    print("-" * 45)
    print(f"TOPLAM EŞLEŞEN VERİ SAYISI: {len(tum_ciftler)}")
    print("-" * 45)

    if len(tum_ciftler) == 0:
        raise ValueError("Hiçbir resim-etiket çifti bulunamadı! Klasör içeriklerini kontrol edin.")

    # Verileri karıştır (%80 Train, %20 Val)
    random.seed(42)
    random.shuffle(tum_ciftler)
    train_siniri = int(len(tum_ciftler) * 0.8)

    for i, (klasor_adi, resim_yolu, etiket_yolu) in enumerate(tum_ciftler):
        bolum = "train" if i < train_siniri else "val"
        resim_uzantisi = os.path.splitext(resim_yolu)[1]
        
        # İsim çakışmasını önlemek için benzersiz dosya adı oluştur
        yeni_isim = f"{klasor_adi}_{i:05d}"
        
        hedef_resim = os.path.join(hedef_klasor, "images", bolum, yeni_isim + resim_uzantisi)
        hedef_etiket = os.path.join(hedef_klasor, "labels", bolum, yeni_isim + ".txt")
        
        shutil.copy2(resim_yolu, hedef_resim)
        shutil.copy2(etiket_yolu, hedef_etiket)

    # data.yaml dosyasını oluştur
    yaml_yolu = os.path.join(hedef_klasor, "data.yaml")
    yaml_icerik = f"""path: {os.path.abspath(hedef_klasor)}
train: images/train
val: images/val

nc: 1
names: ['car']
"""
    with open(yaml_yolu, "w") as f:
        f.write(yaml_icerik)

    return yaml_yolu

if __name__ == "__main__":
    # 1. Verileri birleştir ve data.yaml yolunu al
    yaml_dosyasi = veri_setini_hazirla()

    # 2. YOLOv10n modelini yükle
    model = YOLO("yolov10n.pt")

    # 3. RTX 3060 üzerinde eğitimi başlat
    model.train(
        data=yaml_dosyasi,
        epochs=150,
        imgsz=640,          # Raspberry Pi'de daha yüksek FPS isterseniz 416 da yapabilirsiniz
        batch=16,           # RTX 3060 VRAM'i için ideal ve hızlı değer
        device=0,           # 0 = RTX 3060 GPU kullanımı
        workers=4,          # Veri yükleme hızı için işlemci çekirdeği
        project="Pi4_Araba_Modeli",
        name="yolov10n_150epoch",
        patience=30,        # 30 epoch boyunca gelişme olmazsa erken durdur (overfitting önler)
        plots=True
    )

    # 4. Eğitilen en iyi modeli Raspberry Pi 4 için en hızlı format olan NCNN'e dönüştür
    en_iyi_model_yolu = "Pi4_Araba_Modeli/yolov10n_150epoch/weights/best.pt"
    egitilmis_model = YOLO(en_iyi_model_yolu)
    egitilmis_model.export(format="ncnn")

    print("\nEğitim ve dönüştürme tamamlandı!")
    print(f"Standart Model: {en_iyi_model_yolu}")
    print("Raspberry Pi 4 İçin Optimize Model: Pi4_Araba_Modeli/yolov10n_150epoch/weights/best_ncnn_model")
