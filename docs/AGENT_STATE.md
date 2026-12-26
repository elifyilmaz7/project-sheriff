# Project SHERIFF — Agent State & Memory Log

Bu dosya tüm bitirme fazları boyunca kalıcı hafıza defteri olarak tutulur ve her faz sonunda güncellenir.

---

## 1. Aktif Branch ve Commit Özeti

- **Aktif Branch:** `integration/final` (`origin/integration/final` ile senkron; `main` değiştirilmedi)
- **Birleştirme Geçmişi (`main` `02f4638` tabanı üzerine `--no-ff`, 0 çakışma):**
  - `d64ae62` — `Merge origin/hardware/cleanup-and-fixes into integration/final` (`bd79bcd`)
  - `0bab6bb` — `Merge origin/control-integration into integration/final` (`2d5d5d3`)
  - `bd06e91` — `Merge origin/fix/ui-ack into integration/final` (`5dbe576`)
  - `8f91564` — Faz 1 entegrasyon, protokol senkronu, güvenlik/Kalman/macOS onarımları ve Pi başlatıcı betiği.
  - `da25ce3` — Opsiyonel `swap_wheels` seri sınır desteği eklendi.
  - `31f97de` — Doğrudan donanım testi (`vl=30 → sol ileri`, `vr=30 → sağ ileri`) sonrası `swap_wheels = false` varsayılanına çekildi.
  - `f509835` — `ServerBridge` + `WsTelemetryClient` üzerinden `target_dist_m`, `target_heading_deg` ve `CAPTURE → NOTIFY` (3D OUTLAW + polis çakarı) eklendi.
  - *(Güncel commit)* — Faz 2: Ön ToF mesafe füzyonu, tüm aşamalarda gerçek `target_heading_deg`, 3D OUTLAW açı hizalaması ve UI varsayılan parametre senkronu.
- **Not:** `main` (`02f4638`) ve uzak dallar değiştirilmedi.

---

## 2. Tamamlanan Fazlar ve Değiştirilen Dosyalar

### Faz 0 — Salt İnceleme, Sözleşme Denetimi ve Hafıza Defteri
- `docs/AGENT_STATE.md` — Kalıcı çalışma protokolü, branch haritası, saha gerçekleri ve uyumsuzluk raporu oluşturuldu.

### Faz 1 — Entegrasyon Birleştirme, Protokol Senkronu ve Derleme/Güvenlik Onarımları (3 Ajan Döngüsü + 1 İç Tur)
- **Silinen kök dizin artıkları (5 dosya):**
  - `CMakeLists.txt`, `main.cpp`, `server_bridge.h`, `vehicle_link.cpp`, `vehicle_link.h` — `f7c23de` ile yanlışlıkla kök dizine eklenen artık kopyalar temizlendi.
- **Server / Köprü senkronu:**
  - `server/vehicle_link.h`, `server/vehicle_link.cpp` — `seconds_since_rx()` ve `DUPLICATE_WINDOW_S = 2.0` taşındı; `run()`/`stop()` başlangıç kilitlenmesi (`stop_requested_`), bağlanma/yeniden bağlanmada taze `last_rx_ms_` ve yeni `COMMAND` geldiğinde eski `STOP` önbelleğinin temizlenmesi eklendi.
- **Kontrol & ESP32 `%` sözleşme hizalaması:**
  - `control/config/control_tuning.cfg` — `hw_max_wheel_cmd = 100.0` (yeni `sheriff_son.ino` `MAX_WHEEL_PCT = 100.0` ile senkron; tüm saha değerleri korundu).
  - `control/include/control_config.h` — Güvenli saha varsayılanları (`pan_sign=-1`, `cam_kp=0.18`, `cam_ki=0`, `cam_kd=0`, `pan_deadband_px=18`, `pan_max_rate_deg_s=75`, `w_ref_px=190`, `max_wheel_pct=35`, `hw_max_wheel_cmd=100`) ve atomik `load_control_config()` eklendi.
  - `control/include/esp32_serial.h` — Varsayılan `max_hw = 100.0`, `HUPCL` kapalı korundu; `VMIN=1` + `poll()` USB kopma tespiti, bayat telemetri zaman aşımı, kesilmiş JSON / `NaN` reddi, tampon satır yeniden hizalama, `EPIPE` ve güvenli `tcdrain()`/`tcflush()` eklendi.
  - `control/include/sheriff_controller.h` — `HwTelemetry::pan_deg` alanının ham donanım açısı (`hw_pan_deg`) olduğunu netleştiren açıklama eklendi.
  - `control/tests/test_control_units.cpp` — `%100` protokol testleri, güvenli varsayılanlar, bayat telemetri, atomik config ve kesilmiş/`NaN` JSON regresyon testleri eklendi (1408/1408 geçti).
- **Vision, Kalman ve Pi 4 Başlatıcı:**
  - `cpp_vision/kalman_tracker.h`, `cpp_vision/kalman_tracker.cpp` — `PREDICTED` karelerde `predict()` sonucunun ezilmesi önlendi, `!active_` iken `mark_missed()` çağrısı engellendi, dinamik çerçeve sınırları eklendi (tüm saha Kalman korumaları korundu).
  - `cpp_vision/main.cpp` — Varsayılan config yolu araması (`../control/config/control_tuning.cfg` ve yedekler) + bozuk mevcut config'de erken durma, kamera hata döngüsünde 20 ms uyku + ESP32/ServerBridge besleme + `dt` sıçrama koruması, oran-sınırlı seri yazma uyarısı ve çift E-STOP temizliği.
  - `cpp_vision/run_sheriff.sh` (yeni, LF, `100755`) — `vcgencmd get_throttled`, `/dev/ttyUSB0` izin + `stty -hupcl`, NCNN model doğrulama ve `./run_sheriff.sh <stage> [monitor]` başlatıcı eklendi.
  - `.gitattributes` — `*.sh text eol=lf` kuralı eklendi.
- **OUTLAW Controller macOS / Cross-Platform & UI Kararlılık:**
  - `hardware/outlaw_controller/main.cpp` — `#ifdef __APPLE__` OpenGL 3.2 Core Profile (`#version 150`, `GLFW_OPENGL_FORWARD_COMPAT`) eklendi; Controls sekmesindeki ImGui ColorStack underflow çökmesi (`is_rebinding`) giderildi.
  - `hardware/outlaw_controller/udp_client.hpp` — POSIX bloğuna `<netinet/in.h>` ve `<sys/time.h>` eklendi.
  - `hardware/outlaw_controller/CMakeLists.txt` — macOS için `GL_SILENCE_DEPRECATION` eklendi.
- **Hafıza Defteri:**
  - `docs/AGENT_STATE.md` — Faz 1 sonuçları, iç turda yakalanan hatalar ve derleme/test kanıtları işlendi.
- *(Dokunulmayan korunan alan: `control/cpp_model_training/best_320_int8_ncnn_model`)*

### Faz 1.1 — Saha Yaması: Opsiyonel L/R Motor Takası (`swap_wheels = false`)
- `control/include/control_config.h`, `control/config/control_tuning.cfg` — Opsiyonel `swap_wheels` eklendi; doğrudan donanım testinde (`vl=30 → sol ileri`, `vr=30 → sağ ileri`) SHERIFF L298N bağlantısının standart olduğu doğrulandığı için varsayılan `swap_wheels = false` yapıldı.
- `control/include/esp32_serial.h`, `cpp_vision/main.cpp` — ESP32 seri sınırında simetrik TX (`vl ↔ vr`) ve RX geri-takas desteği korundu.
- `control/tests/test_control_units.cpp` — `swap_wheels = false` varsayılanı, config parse ve `swap_wheels = true` TX/RX round-trip testleri doğrulandı (1421/1421 geçti).

### Faz 1.2 — Canlı GCS 3D Hedef & Çakar Entegrasyonu
- `cpp_vision/server_bridge.h`, `cpp_vision/main.cpp` — `ctrl_snapshot()` içine `w_ref_px` (0.60 m kalibrasyonu) tabanlı `target_dist_m` (`[0.20, 4.0]` m) ve `target_heading_deg` eklendi; `MissionState::CAPTURE` → `"NOTIFY"` eşlenerek yakalamada 3D polis çakarı aktif edildi.
- `visualization_cpp/src/net/WsTelemetryClient.cpp` — `target_dist_m` gelmediğinde `w_px` üzerinden yedek mesafe hesabı eklendi (`DigitalTwinRenderer` 3D OUTLAW çizimi garanti altına alındı).

### Faz 2 — 3D Dijital İkiz Hassasiyeti, Ön ToF Mesafe Füzyonu ve UI Hizalaması
- `cpp_vision/server_bridge.h` — Hedef ortada & yakınken (`|pan|<=18°`, `|err_x|<=80px`, `w>=0.7*w_ref`) geçerli ön ToF (`100..1800 mm`) mesafesi `target_dist_m`'ye füzyonlandı; tüm aşamalarda (Stage 1..5) gerçek `pan + pixel_err_deg` açısı `target_heading_deg` olarak gönderildi.
- `visualization_cpp/src/render3d/DigitalTwinRenderer.cpp` — 3D OUTLAW yön açısı doğrudan `target_heading_deg` ile çizilerek kamera görüş konisiyle birebir hizalandı.
- `visualization_cpp/src/ui/ControlConsolePanel.hpp`, `ControlConsolePanel.cpp` — Varsayılan gösterilen `Mission Parameters / PID Gains` değerleri saha `control_tuning.cfg` değerleriyle (`w_ref=190`, `servo=0.18/0/0`, `steer=1.60/0/0.08`, `speed=0.22/0/0`, `capture_dist=0.60`, `hold=1`) hizalandı.

---

## 3. Sahada Doğrulanmış Gerçek Değerler (ASLA BOZULMAYACAKLAR)

1. **Güç / Pi 4 Donanım:**
   - Pi 4 XL4015 beslemesi: `5.18 V`, `throttled=0x0`.
2. **ESP32 Firmware (`hardware/firmware/sheriff_son/sheriff_son.ino` + `sheriff_hw.h`):**
   - Tekerlek birimi: `-100.0 .. +100.0 %` (`MAX_WHEEL_PCT = 100.0f`, `WHEEL_DEADBAND_PCT = 1.0f`, `HW_MIN_PWM = 65`).
   - Telemetri periyodu: `TELEMETRY_PERIOD_MS = 33` (~30 Hz).
   - Watchdog süresi: `WATCHDOG_TIMEOUT_MS = 500` ms.
   - Pil koruma: `LOW_BATTERY_V = 10.2f`, `LOW_BATTERY_HYST_V = 0.3f`, EMA `0.25f`, 5 tick debounce.
   - `SELF_CHECK`: `unit: "pct"`, `max_wheel: 100`, `tel_ms: 33`, `wd_ms: 500`.
3. **Kontrol Parametreleri (`control/config/control_tuning.cfg` & `control/include/control_config.h`):**
   - `pan_sign = -1`
   - `cam_kp = 0.18` (`cam_ki = 0.0`, `cam_kd = 0.0`, `pan_deadband_px = 18.0`)
   - `pan_max_rate_deg_s = 75.0`
   - `w_ref_px = 190.0`
   - `max_wheel_pct = 35.0`
   - `hw_max_wheel_cmd = 100.0`
   - `swap_wheels = false` (SHERIFF L298N donanım testi doğrulandı: `vl=30 → sol ileri`, `vr=30 → sağ ileri`)
4. **Görüntü İşleme & Kalman (`cpp_vision/kalman_tracker.cpp`, `cpp_vision/types.h`):**
   - Kalman boyut hızları (`vw`, `vh`) sıfır (`q_svel = 0.f`, `transitionMatrix(2,6)=0`, `(3,7)=0`, `statePost[6..7]=0`, kayıp karede `statePost[4..5]=0`).
   - `max_lost_frames = 3`
   - `conf_threshold = 0.60f` (`detect_every_n = 2`)
5. **Seri Haberleşme (`control/include/esp32_serial.h`):**
   - POSIX `termios` üzerinde `HUPCL` kapalı (`tty.c_cflag &= ~(PARENB | CSTOPB | CRTSCTS | HUPCL)`).

---

## 4. Açık Riskler & Bekleyen Saha Testleri

### Açık / İleri Fazda Değerlendirilecek Konular
- `control/cpp_model_training/` altında NCNN modeli (`best_320_int8_ncnn_model`) haricinde bayat C++ kaynak kopyaları duruyor (Pi yollarını kırmamak için Faz 1'de dokunulmadı; temizlik ileri fazda ele alınabilir).
- `cpp_vision/server_bridge.h` içinde `SERVO_OVERRIDE` ve `TUNE_PARAMS` şu an bilinçli olarak kapalı (`tuning_disabled` / `unsupported_command`).
- `visualization_cpp` + `sheriff_server` + `cpp_vision --server` uçtan uca canlı ağ testi henüz sahada yapılmadı.
- `server/tests/test_vehicle_link.py` yalnızca POSIX'te çalışır; Pi 4 veya macOS üzerinde çalıştırılıp doğrulanmalı.
- `hardware/outlaw_controller` Windows'ta derlenip doğrulandı; gerçek macOS derleme + pencere açılış testi bekliyor.

### Bekleyen Saha Testleri (Sadece Piller Takılınca Yapılacaklar)
1. **Sağ ToF (`tof_ok:[1,1,0]`)** kablosunu oturtup ESP32 `EN` reset sonrası `SELF_CHECK` ile `tof_ok:[1,1,1]` doğrulama.
2. Dolu 3S pil (`~12.4–12.6V`) ile Pi 4 → ESP32 `./run_sheriff.sh 3` → `4` → `5` yer testi + motor yükünde `vcgencmd get_throttled == 0x0` teyidi.
3. Dolu pille uçtan uca canlı görev: `sheriff_server` + `sheriff_gcs` + `outlaw_controller` + Pi 4 `./run_sheriff.sh 5 --server ws://<PC_IP>:8000/ws/vehicle --key sheriff123`.

---

## 5. Sıradaki Faz İçin Giriş Koşulu

- **Faz 3 (Final Saha & Demo) Giriş Koşulu:** SHERIFF 3S pilleri tam şarj edilip sağ ToF `[1,1,1]` doğrulandıktan sonra yer testindeki (Stage 3–5 + canlı GCS) gözlemlere göre son ince ayar (gerekirse `HW_MIN_PWM`, `max_wheel_pct` veya `main`'e merge/PR) yapılır.
