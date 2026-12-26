# Project SHERIFF — Agent State & Memory Log

Bu dosya tüm bitirme fazları boyunca kalıcı hafıza defteri olarak tutulur ve her faz sonunda güncellenir.  
Tüm takım arkadaşlarının yapay zekaları (Claude, Gemini, Codex, Cursor, Antigravity) için kısa özet ve kurallar ayrıca kök dizindeki `AGENTS.md` dosyasındadır.

---

## 1. Aktif Branch ve Commit Özeti

- **Aktif Branch:** `integration/final` (`origin/integration/final` ile senkron; `main` `02f4638` değiştirilmedi)
- **Birleştirme ve Commit Geçmişi (2026-12-26):**
  - `d64ae62` — `Merge origin/hardware/cleanup-and-fixes into integration/final` (`bd79bcd`)
  - `0bab6bb` — `Merge origin/control-integration into integration/final` (`2d5d5d3`)
  - `bd06e91` — `Merge origin/fix/ui-ack into integration/final` (`5dbe576`)
  - `8f91564` — **Faz 1:** Kök temizliği, `server/vehicle_link` aktarımı, `%100` birim senkronu, güvenli varsayılanlar, seri kopma/JSON sertleştirme, Kalman düzeltmesi, `run_sheriff.sh` ve macOS OpenGL 3.2 Core.
  - `da25ce3` — **Faz 1.1a:** Opsiyonel `swap_wheels` seri sınır desteği eklendi.
  - `31f97de` — **Faz 1.1b:** Doğrudan donanım testi (`vl=30 → sol ileri`, `vr=30 → sağ ileri`) sonrası `swap_wheels = false` varsayılanına çekildi.
  - `f509835` — **Faz 1.2:** 3D OUTLAW görünümü için `target_dist_m`, `target_heading_deg` ve `CAPTURE → NOTIFY` (3D polis çakarı) eklendi.
  - `67ad5d5` — **Faz 2:** Ön ToF mesafe füzyonu, tüm aşamalarda gerçek `target_heading_deg`, 3D OUTLAW açı hizalaması ve UI varsayılan parametre senkronu.
  - *(Güncel commit)* — `AGENTS.md` (takım AI devir notu), `.gitignore` (`*.db` çalışma veritabanı hariç tutma) ve `docs/AGENT_STATE.md` final yol haritası güncellemesi.

---

## 2. Tamamlanan Fazlar, Değiştirilen Dosyalar ve Canlı Doğrulamalar

### Faz 0 — Salt İnceleme, Sözleşme Denetimi ve Hafıza Defteri
- `docs/AGENT_STATE.md` — Branch haritası, saha gerçekleri ve uyumsuzluk analizi oluşturuldu.

### Faz 1 — Entegrasyon Birleştirme, Protokol Senkronu ve Derleme/Güvenlik Onarımları
- **Silinen kök dizin artıkları (5 dosya):** `CMakeLists.txt`, `main.cpp`, `server_bridge.h`, `vehicle_link.cpp`, `vehicle_link.h`
- `server/vehicle_link.h`, `server/vehicle_link.cpp` — `seconds_since_rx()`, `DUPLICATE_WINDOW_S = 2.0`, `stop_requested_` başlangıç yarışı düzeltmesi, bağlanmada taze `last_rx_ms_` ve yeni `COMMAND` geldiğinde `ack_cache_` temizliği.
- `control/config/control_tuning.cfg`, `control/include/control_config.h` — `hw_max_wheel_cmd = 100.0`, güvenli saha varsayılanları (`pan_sign=-1`, `cam_kp=0.18`, `pan_deadband_px=18`, `pan_max_rate_deg_s=75`, `w_ref_px=190`, `max_wheel_pct=35`, `swap_wheels=false`) ve atomik `load_control_config()`.
- `control/include/esp32_serial.h`, `control/include/sheriff_controller.h` — `100.0` varsayılanı, `HUPCL` kapalı korundu, `VMIN=1` + `poll()` USB kopma tespiti, `1.0 s` bayat telemetri zaman aşımı, sıkı `{...}` / `NaN` JSON reddi, tampon satır hizalaması, `EPIPE`, güvenli `tcdrain()`/`tcflush()` ve opsiyonel `swap_wheels`.
- `control/tests/test_control_units.cpp` — `1421/1421` birim testi (MSVC, GCC ve Pi 4 ARM64 GCC 14.2'de 0 uyarı/0 hata geçti).
- `cpp_vision/kalman_tracker.h`, `cpp_vision/kalman_tracker.cpp` — `PREDICTED` karelerde `statePre` ezilme hatası giderildi, `!active_` iken `mark_missed()` engellendi, dinamik sınırlar eklendi (`vw/vh=0`, `max_lost_frames=3`, `conf_threshold=0.60f` korundu).
- `cpp_vision/main.cpp` — Otomatik config yolu araması + bozuk mevcut config'de erken çıkış, kamera hata döngüsünde 20 ms uyku + telemetri/ServerBridge besleme + `dt` koruması, oran-sınırlı seri hata uyarısı.
- `cpp_vision/run_sheriff.sh` (LF, `100755`) & `.gitattributes` (`*.sh text eol=lf`) — Pi 4 ön-kontrol ve tek komut başlatıcı.
- `hardware/outlaw_controller/main.cpp`, `udp_client.hpp`, `CMakeLists.txt` — macOS OpenGL 3.2 Core Profile (`#version 150`, `GL_SILENCE_DEPRECATION`), POSIX `<netinet/in.h>` + `<sys/time.h>` ve Controls sekmesi ImGui ColorStack çökme düzeltmesi.

### Faz 2 — Canlı GCS 3D Dijital İkiz, Ön ToF Mesafe Füzyonu ve UI Hizalaması
- `cpp_vision/server_bridge.h`, `cpp_vision/main.cpp` — `w_ref_px` (0.60 m) + merkez/yakın ön ToF (`100..1800 mm`) füzyonlu `target_dist_m`, tüm aşamalarda (`Stage 1..5`) gerçek `target_heading_deg`, `CAPTURE → NOTIFY` 3D polis çakarı.
- `visualization_cpp/src/net/WsTelemetryClient.cpp` — `target_dist_m` eksikse `w_px` yedek mesafe hesabı.
- `visualization_cpp/src/render3d/DigitalTwinRenderer.cpp` — 3D OUTLAW açısı doğrudan `target_heading_deg` ile hizalandı.
- `visualization_cpp/src/ui/ControlConsolePanel.hpp`, `ControlConsolePanel.cpp` — Sağ panel varsayılanları saha `control_tuning.cfg` değerleriyle hizalandı (`w_ref=190`, `servo=0.18/0/0`, `steer=1.60/0/0.08`, `speed=0.22/0/0`, `capture=0.60 m`, `hold=1 s`).
- `AGENTS.md`, `.gitignore` — Takım AI devir dokümanı eklendi ve `*.db` runtime dosyaları git dışı bırakıldı.

### 2026-12-26 Canlı Donanım & Entegrasyon Test Kanıtları
- **Pi 4 ARM64 (`/home/serif/project-sheriff`):** `control_unit_tests` **1421/1421 PASS**, `kalman_tracker` **0 hata / 0 uyarı** derlendi; IMX708 kamera (GStreamer `640x480`) + NCNN `best_320_int8_ncnn_model` canlı çalıştı.
- **ESP32 (`sheriff_son.ino`):** `SELF_CHECK` doğrulandı (`unit:"pct"`, `max_wheel:100`, `tel_ms:33`, `wd_ms:500`).
- **Motor kablolaması:** `vl=30, vr=0` → sol tekerler ileri; `vl=0, vr=30` → sağ tekerler ileri (`swap_wheels = false` kesinleşti).
- **Güç yükseltmesi:** Eski ince/uzun Dupont güç kablosuyla motor yükünde `throttled=0x50000` ve `wd=1` görülüyordu; kısa/kalın 3A Type-C kablo (Pembe=+5V, Siyah=GND) takılınca **`throttled=0x0` ve 0 adet `wd=1`** elde edildi. (Piller boşaldığı için `vbat=10.85V → 9.92V` yük çökmesi görüldü ve şarja alındı.)
- **Uçtan Uca Canlı GCS (`Pi 4 → PC sheriff_server → PC sheriff_gcs`):** `CONNECTED`, `RTT: 77 ms`, `ACK OK (#1)`, `START/STOP` çalıştı; 3D turuncu OUTLAW + yeşil kilit halkası + yön çizgisi + `PURSUIT` / `LOCKED` canlı aktı; SQLite `test_live.db` içine **2 görev, 3.151 telemetri satırı, 55 olay** kaydedildi.
- **Derlenen PC uygulamaları:** `server/build/Release/sheriff_server.exe`, `visualization_cpp/build/Release/sheriff_gcs.exe`, `hardware/outlaw_controller/build/outlaw_controller.exe`.

---

## 3. Sahada Doğrulanmış Gerçek Değerler (ASLA BOZULMAYACAKLAR)

1. **Güç / Pi 4 Donanım:** XL4015 `5.18 V`, kısa 3A Type-C güç kablosu (Pembe=+5V, Siyah=GND), `throttled=0x0`, tam şarjlı 3S 18650 (`~12.4–12.6 V`).
2. **ESP32 Firmware (`hardware/firmware/sheriff_son/sheriff_son.ino` + `sheriff_hw.h`):** `-100..+100 %`, `WHEEL_DEADBAND_PCT = 1.0f`, `HW_MIN_PWM = 65`, `TELEMETRY_PERIOD_MS = 33`, `WATCHDOG_TIMEOUT_MS = 500`, `LOW_BATTERY_V = 10.2f`, `LOW_BATTERY_HYST_V = 0.3f`.
3. **Kontrol (`control/config/control_tuning.cfg` & `control_config.h`):** `pan_sign = -1`, `cam_kp = 0.18`, `cam_ki = 0.0`, `cam_kd = 0.0`, `pan_deadband_px = 18.0`, `pan_max_rate_deg_s = 75.0`, `w_ref_px = 190.0`, `max_wheel_pct = 35.0`, `hw_max_wheel_cmd = 100.0`, `swap_wheels = false`, `low_battery_v = 10.2`.
4. **Vision & Kalman (`cpp_vision/kalman_tracker.cpp`, `types.h`):** `vw/vh = 0` (`q_svel = 0.f`), `lost_count_ > 0` hız sıfırlama + her kare YOLO, `max_lost_frames = 3`, `conf_threshold = 0.60f`, `detect_every_n = 2`.
5. **Seri Link (`control/include/esp32_serial.h`):** `HUPCL` kapalı, `100.0` varsayılanı, USB kopma + bayat telemetri + sıkı JSON koruması.

---

## 4. Açık Riskler & Fiziksel Dikkat Noktaları

- **Sağ ToF Kablosu:** Son açılışta `tof_ok:[1,1,0]` geldi (daha önce `[1,1,1]` idi). Sağ VL53L0X (GPIO 5 XSHUT + I2C/VCC/GND) jumper'ı sabitlenip ESP32 `EN` reset atılmalı.
- **Yerde Kalkış Torku (`HW_MIN_PWM = 65` & `max_wheel_pct = 35`):** Tekerler havada doğrulandı; gerçek zeminde araç ağır gelip kalkmazsa `control_tuning.cfg` içinde `max_wheel_pct` (`35 → 45–55`), gerekirse `sheriff_son.ino` içinde `HW_MIN_PWM` (`65 → 80–90`) yükseltilecek.
- **3D Mesafe Kalibrasyonu:** Ön ToF merkezde gerçek mm verecek; uzaktaki görsel mesafe tahmini (`0.60 * w_ref_px / w`) gerçek 1.00 m ölçümüyle sahada teyit edilecek.
- **POSIX `server/tests/test_vehicle_link.py` & macOS `outlaw_controller`:** Kodu doğrulandı, gerçek Linux/macOS hedefinde son çalıştırma teyidi bekliyor.
- **Temizlik:** `control/cpp_model_training/` içindeki bayat C++ dosyaları (NCNN modeli hariç!) ve kök `sheriff.db` yerel test dosyası isteğe bağlı olarak sunum öncesi temizlenebilir.

---

## 5. Hocaya Sunum Yol Haritası (Final Demo Roadmap)

### Evre A — Mekanik & Pil Hazırlığı (Piller Dolunca, ~15 dk)
1. 3S 18650 pilleri tam şarja ulaştır (`vbat >= 12.2 V`).
2. **Sağ ToF** (GPIO 5) + 3 ToF sensörünü şasiye sabitle, 30 cm CSI kamera kablosunu ve üst kapağı (Pi 4 + pan servo + kamera) temizce monte et.
3. Pi 4'te son kodu çekip derle: `cd ~/project-sheriff && git pull && cmake --build cpp_vision/build -j4`.
4. **Çıkış kriteri:** `vcgencmd get_throttled == 0x0`, `SELF_CHECK` → `tof_ok:[1,1,1]` ve elini 3 ToF önüne tutunca `[sol, orta, sag]` canlı mm okuması.

### Evre B — Kademeli Yer Testi ve Hız/PID İnce Ayarı (~30–45 dk)
1. **Stage 1 (yerde sabit):** `./run_sheriff.sh 1` — 30 cm CSI kablosuyla pan servo ±75° takılmadan, titremeden OUTLAW'ı takip etsin.
2. **Stage 2 (yerde düz takip, pan=0):** `./run_sheriff.sh 2` — Araç yerde rahat kalkıyor mu? Kalkmıyorsa `max_wheel_pct` (35 → 45/55) veya gerekirse `HW_MIN_PWM` ayarla; 0.60 m'de (`w ≈ 190 px`) duruş mesafesini metreyle ölç.
3. **Stage 3 (yerde engel kaçınma):** `./run_sheriff.sh 3` — Önüne kutu/engel koyunca `< 30 cm`'de `AVOID` duruşunu, yan engellerde (sol/sağ) aksi yöne kaçışı doğrula.
4. **Stage 4 (pan + sürüş birlikte):** `./run_sheriff.sh 4` — Sabit duran ve yavaş hareket eden OUTLAW'a doğru hem kamerayı hem gövdeyi salınımsız çevirerek yaklaşmasını doğrula.
5. **Stage 5 (tam otonom görev):** `./run_sheriff.sh 5` — Görüş dışındayken `SEARCH` pan taraması → hedefi bulup `TRACK` → engelden `AVOID` → `0.60 m`'de durup `CAPTURE` (**polis çakarı + buzzer `al=1`**) → hedef kaçınca tekrar takip!
6. **Güç teyidi:** 2 dakikalık kesintisiz yer sürüşü sonrası `vcgencmd get_throttled == 0x0` ve `wd=0` olmalı.

### Evre C — OUTLAW + SHERIFF İki Araçlı Kovalamaca Provası (~20 dk)
1. PC'de `outlaw_controller.exe` ile turuncu OUTLAW aracını Wi-Fi'dan (klavye/8BitDo) sürüşe hazırla (hız kademesi `%50 Indoor` veya `%75 Normal`, E-Stop çalışır durumda).
2. OUTLAW yavaş kaçarken SHERIFF'in Stage 5'te onu virajlarda takip edip durduğunda `0.60 m`'de yakalayıp çakar + buzzer çaldığını kanıtla.

### Evre D — Tam Sistem GCS + Server + Replay Sunum Provası (~20 dk)
1. PC'de `sheriff_server.exe` + `sheriff_gcs.exe` + `outlaw_controller.exe` açık; Pi 4 `./run_sheriff.sh 5 --server ws://<PC_IP>:8000/ws/vehicle --key sheriff123` ile bağlı.
2. Senaryo provası:
   - Bağlantı (`PATROL`, tekerler `0%`) → UI `Start Mission` (`ACK OK`) → `SEARCH` → OUTLAW girince `PURSUIT` + 3D OUTLAW + canlı ToF/grafikler → engel kaçınma (`AVOID`) → `0.60 m` yakalama (`NOTIFY` + gerçek & 3D polis çakarı + buzzer) → UI `Stop (Space)` ile anında duruş.
   - Bonus güvenlik demosu: Wi-Fi/Server kesilince 5 saniyede otomatik güvenlik duruşu + `http://localhost:8000/status` (`rejected: {}`) + `ws://localhost:8000/ws/replay?id=<N>&speed=1` ile kaydedilen görevin 3D tekrar oynatımı.

### Evre E — Final Temizlik, `main` Birleştirme ve Sunum Günü Kontrol Listesi (~15 dk)
1. Saha ince ayarları (`control_tuning.cfg`, gerekirse `HW_MIN_PWM`) commit + push (`integration/final`), ardından takım onayıyla `integration/final → main` PR/merge.
2. Pi 4'te `server/tests/test_vehicle_link.py` + macOS varsa `outlaw_controller` son derleme teyidi.
3. Sunum günü çanta kontrolü: 2 takım tam şarjlı 3S pil (SHERIFF + OUTLAW), yedek USB/jumper, sabit Wi-Fi hotspot (PC + Pi + OUTLAW aynı ağda), `sheriff_server` + `sheriff_gcs` + `outlaw_controller` hazır kısayollar.

---

## 6. Sıradaki Faz İçin Giriş Koşulu

- **Faz 3 (Evre A & B Saha Testi) Giriş Koşulu:** SHERIFF 3S pilleri tam şarj edilip sağ ToF `[1,1,1]` doğrulandığında yer testine geçilir ve saha gözlemlerine göre yalnızca gerekli ince ayarlar yapılır.
