# SHERIFF Saha Tuning Rehberi (Stage 1 -> 5)

Bu rehber, Raspberry Pi 4 üzerinde kodu **yeniden derlemeden** `control/config/control_tuning.cfg` ve `--stage 1..5` ile aracı adım adım güvenli şekilde ayarlamak içindir.

## Pi 4 Derleme (Tek Sefer)
```bash
cd control/cpp_model_training
cmake -S . -B build
cmake --build build -j4
```

## Test Öncesi Güvenlik Kontrolü
1. İlk motor testlerinde aracı **tekerlekleri havada olacak şekilde takozun üzerine** koy.
2. Pil voltajını kontrol et: `vbat < 10.2 V` ise ESP32 tüm komutları (servo dahil) reddeder.
3. Acil durdurma: Terminalde `Ctrl+C` veya pencerede `q` bastığında Pi 4 otomatik olarak ESP32'ye `estop=1` + `vl=0, vr=0` gönderir.
4. İlk yer testlerinde `control/config/control_tuning.cfg` içinde `max_wheel_pct = 45` bırak; kararlı olunca `60–80` aralığına çıkar.

---

## Kademeli Çalıştırma Sırası

Tüm komutları `control/cpp_model_training/` dizininden çalıştır (ESP32 bağlı değilse `--dry-run`, SSH/ekransız ortamda `--headless` ekle):

| Aşama | Amaç | Komut |
|---|---|---|
| **Stage 1** | Sadece kamera pan servosu hedef takibi (tekerlekler `0`) | `./build/kalman_tracker --stage 1 --port /dev/ttyUSB0` |
| **Stage 2** | Servo `0°` sabit, sadece araç yönelim (heading) + hız kontrolü | `./build/kalman_tracker --stage 2 --port /dev/ttyUSB0` |
| **Stage 3** | Servo `0°` sabit, heading + 3× ToF engel kaçınma | `./build/kalman_tracker --stage 3 --port /dev/ttyUSB0` |
| **Stage 4** | Pan servosu + araç heading/hız birlikte (engel kaçınma kapalı) | `./build/kalman_tracker --stage 4 --port /dev/ttyUSB0` |
| **Stage 5** | Tam görev: arama (`SEARCH`) + takip + engel kaçınma + `0.60 m` yakalama/çakar (`CAPTURE`) | `./build/kalman_tracker --stage 5 --port /dev/ttyUSB0` |

---

## Aşama Bazlı Doğrulama & Ayar Tablosu (`control/config/control_tuning.cfg`)

### Stage 1 — Pan Servo
- OUTLAW'ı kameranın sağına/soluna al:
  - Servo **ters yöne** kaçıyorsa -> `pan_sign = -1` yap.
  - `0°` iken kamera hafif sağa/sola bakıyorsa -> `pan_trim_deg` ile sıfırla (`±5°`).
  - Servo hedefte sürekli sağa-sola titriyorsa -> `cam_kp` düşür (`0.45 -> 0.30`), `pan_deadband_px` artır (`12 -> 18`), `cam_kd` hafif artır (`0.02 -> 0.04`).
  - Servo çok yavaş kalıyorsa -> `cam_kp` artır (`0.45 -> 0.65`) ve `pan_max_rate_deg_s` artır (`120 -> 160`).

### Stage 2 — Heading + Hız (Servo Sabit `0°`)
- OUTLAW'ı tam `0.60 m` öne koy, terminaldeki `w=` değerini oku ve **`w_ref_px`** değerini ona eşitle.
- Araç yerde hiç kalkmıyorsa -> `max_wheel_pct` artır (`45 -> 55`) veya `sheriff_son.ino`'da `HW_MIN_PWM`'i kontrol et.
- Düz giderken sağa-sola yılan gibi salınıyorsa -> `heading_kp` düşür (`1.6 -> 1.0`), `heading_kd` artır (`0.08 -> 0.15`), `heading_deadband_deg` artır (`2 -> 4`).
- Hedef dönünce araç geç dönüyorsa -> `heading_kp` artır (`1.6 -> 2.2`).
- Hızlanırken şasi zıplıyorsa -> `wheel_slew_pct_s` düşür (`220 -> 140`).

### Stage 3 — ToF Engel Kaçınma
- OUTLAW görüşteyken ön sensörün önüne el/kutu yaklaştır: `<= 300 mm` (`tof_stop_mm`) olunca ileri hız `0` olmalı ve açık tarafa dönmeli.
- Engele çok geç tepki veriyorsa -> `tof_safe_mm` (`1000 -> 1200`) veya `obstacle_gain` (`15 -> 22`) artır.
- Dar koridorda aşırı sağa-sola savruluyorsa -> `obstacle_gain` düşür (`15 -> 10`).

### Stage 4 — Pan + Heading Birlikte
- Servo ve araç gövdesi birbirini kovalayıp salınım yapıyorsa -> önce `heading_kp`'yi %20 düşür, sonra `cam_kp`'yi yumuşat.

### Stage 5 — Tam Sistem (`0.60 m` Yakalama + Arama)
- OUTLAW'a `0.60 m` yaklaşınca çakar/buzzer (`al=1`) tetiklenmiyorsa -> `capture_dist_mm` (`650 -> 700`) veya `capture_max_err_px` (`80 -> 100`) kontrol et; `w_ref_px`'in gerçek `0.60 m` genişliğiyle uyumlu olduğundan emin ol.
- OUTLAW önündeyken onu duvar sanıp yana kaçıyorsa -> `capture_target_w_ratio` düşür (`0.70 -> 0.55`).
- Hedef kaybolunca tarama çok hızlıysa -> `search_pan_rate_deg_s` düşür (`30 -> 20`). Gövdeyle de dönerek aramak istersen `search_turn_pct = 20` yap (varsayılan `0` = sadece pan taraması).
