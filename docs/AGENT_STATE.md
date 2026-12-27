# Project SHERIFF — Agent State & Memory Log

Bu dosya tüm bitirme fazları boyunca kalıcı hafıza defteri olarak tutulur ve her faz sonunda güncellenir.  
Tüm takım arkadaşlarının yapay zekaları (Claude, Gemini, Codex, Cursor, Antigravity) için kısa özet ve kurallar ayrıca kök dizindeki `AGENTS.md` dosyasındadır.

---

## 1. Aktif Branch ve Commit Özeti

- **Aktif Branch:** `integration/final` (`origin/integration/final` ile senkron; `main` `02f4638` değiştirilmedi)
- **Birleştirme ve Commit Geçmişi (2026-12-26 — Faz 1 & 2):**
  - `d64ae62` — `Merge origin/hardware/cleanup-and-fixes into integration/final` (`bd79bcd`)
  - `0bab6bb` — `Merge origin/control-integration into integration/final` (`2d5d5d3`)
  - `bd06e91` — `Merge origin/fix/ui-ack into integration/final` (`5dbe576`)
  - `8f91564` — **Faz 1:** Kök temizliği, `server/vehicle_link` aktarımı, `%100` birim senkronu, güvenli varsayılanlar, seri kopma/JSON sertleştirme, Kalman düzeltmesi, `run_sheriff.sh` ve macOS OpenGL 3.2 Core.
  - `da25ce3` / `31f97de` — **Faz 1.1:** Opsiyonel `swap_wheels` seri sınır desteği ve canlı motor testi sonrası `swap_wheels = false`.
  - `f509835` / `67ad5d5` — **Faz 2:** 3D OUTLAW görünümü, ön ToF mesafe füzyonu, tüm aşamalarda gerçek `target_heading_deg`, 3D açı hizalaması ve UI varsayılan parametre senkronu.
  - `e6aeede` — `AGENTS.md` devir notu, `.gitignore` (`*.db`) ve `AGENT_STATE.md` yol haritası.
- **Commit Geçmişi (2026-12-27 — Faz 3 Saha Testleri, V2 Kasa CAD & Canlı Yayın):**
  - `4efe9b9` — Ters montajlı Pi kamera için yapılandırılabilir `camera_rotate_180 = true` (`Camera::read`, `control_tuning.cfg`).
  - `04e3611` — Soğuk açılışta (`9600 → 115200`) telemetri gelmeme hatası giderildi (`run_sheriff.sh` tam `stty 115200 raw` + `esp32_serial.h` `IXOFF/IXANY` temizliği & `20 ms` yerleşme); kamera pan takibi hızlandırıldı (`cam_kp = 0.28`, `pan_max_rate_deg_s = 110`).
  - `e9e3643` — Hedef yakınında düşük PWM motor vızıltısı (`SpeedController` `12 px` deadband) giderildi ve ToF'suz Stage 5 için `%90` görsel yakalama payı eklendi.
  - `4559f9e` — Kovalamaca hızı artırıldı (`max_wheel_pct = 48.0`) ve Stage 5 `CAPTURE` sonrası tek karelik Kalman titreşiminde siren kesilmesi engellendi.
  - `c7a3454` — Cetvel ölçümüyle (`100 cm @ w≈175 px`) yakalama mesafesi `~45 cm`'ye kalibre edildi (`w_ref_px = 390.0`, `capture_dist_mm = 450.0`, `speed_kp = 0.25`) ve `ServerBridge` mesafe tahmini buna senkronlandı.
  - `7c42b02` — Kablosuz tarayıcıdan canlı kamera önizleme için sıfır bağımlılıklı HTTP MJPEG yayını (`cpp_vision/mjpeg_server.h`, `--stream [port]`) eklendi.
  - *(Güncel commit)* — Blender'da modellenen su geçirmez **V2 üst kasa** (`hardware/cad/sheriff_shell_v2.blend`, `SHERIFF_ON_v2.stl`, `SHERIFF_ARKA_v2.stl`), `.gitignore` (`outlaw_config.ini`) ve `AGENTS.md` / `docs/AGENT_STATE.md` Faz 3 güncellemesi.

---

## 2. Tamamlanan Fazlar, Değiştirilen Dosyalar ve Canlı Doğrulamalar

### Faz 1 & Faz 2 (2026-12-26)
- Branch birleştirme, `%100` ESP32 birim uyumu, güvenli seri/JSON/Kalman/VehicleLink düzeltmeleri, `run_sheriff.sh`, macOS OpenGL 3.2 Core, 3D OUTLAW dijital ikiz + ön ToF füzyonu + `CAPTURE → NOTIFY` çakarı.
- Canlı doğrulama: `Pi 4 → sheriff_server → sheriff_gcs` uçtan uca akış (`RTT 77 ms`, SQLite `3.151` telemetri satırı, `0` reddedilen paket).

### Faz 3 — Saha Yer Testleri (ToF'suz Tam Akış), V2 Kasa CAD ve Kablosuz Yayın (2026-12-27)
- **Ters kamera düzeltmesi:** `cpp_vision/camera.{h,cpp}`, `control/include/control_config.h`, `control/config/control_tuning.cfg`, `cpp_vision/main.cpp` — CSI kablosunun alttan takılmaması için ters takılan kamera `camera_rotate_180 = true` ile yazılım tarafında `cv::ROTATE_180` döndürülüp HDMI monitörde canlı doğrulandı.
- **Soğuk açılış seri port onarımı:** `cpp_vision/run_sheriff.sh` ve `control/include/esp32_serial.h` — Pi açılışında `/dev/ttyUSB0`'ın `9600 baud` kalıp ilk çalıştırmada `vbat=0.00V` vermesi sorunu kalıcı çözüldü; kısalttırılıp eklenen Micro-USB ↔ USB-A kablosu `dmesg` temiz (`0` kopma) ve `wd=0` olarak doğrulandı.
- **Canlı yer testleri (Stage 1 → 2 → 4 → 5):**
  - **Stage 1:** Hızlandırılan pan (`cam_kp=0.28`, `pan_max_rate_deg_s=110`) canlı doğrulandı.
  - **Stage 2 & Stage 4:** Yerde düz sürüş ve pan + gövde birlikte takip doğrulandı; durma noktasındaki `wl=+2.2%` motor vızıltısı `SpeedController` `12 px` deadband ile sıfırlandı.
  - **Stage 5 (`SEARCH` + `TRACK` + `CAPTURE`):** Görüş dışındayken `-60°..+60°` pan taraması, kaçan OUTLAW (aynı Wi-Fi ağında `outlaw_controller.exe` ile) takibi, vızıltısız `0.0%` duruş ve **17 satır kesintisiz `CAPTURE (al=1)` polis çakarı + buzzer** canlı doğrulandı (`throttled=0x0`, `wd=0`).
  - **Cetvel kalibrasyonu:** `100 cm` mesafede `w ≈ 175 px` ölçüldü → `w_ref_px = 390.0`, `capture_dist_mm = 450.0`, `speed_kp = 0.25` olarak ayarlandı ve `cpp_vision/server_bridge.h` mesafe formülü güncellendi.
  - **Kamera açısı & kablosuz canlı yayın:** Kamera ~22 cm yükseklikte yatay bakarken OUTLAW ~50–60 cm'de kadrajın altından çıktığı için RoboPan tilt ekleminden hafifçe (~10–15°) aşağı eğildi; SSH üzerinden HDMI çekmeden tarayıcıda (`http://<PI_IP>:8080/`) YOLO kutusu + `w` + HUD izlemek için `cpp_vision/mjpeg_server.h` (`--stream [port]`) eklendi ve doğrulandı.
- **Uçtan uca tam sistem (`Pi 4 + sheriff_server.exe + sheriff_gcs.exe + outlaw_controller.exe + --stream`):** Tüm bileşenler aynı ağda (`10.197.201.148`) birlikte çalıştırılıp doğrulandı.
- **Birim testler:** `control_unit_tests` **1440/1440 PASS** (0 uyarı, 0 hata).
- **SHERIFF V2 3D Kasa Modeli (Blender 5.3 MCP):**
  - `hardware/cad/sheriff_shell_v1_orig.blend` (orijinal yedek)
  - `hardware/cad/sheriff_shell_v2.blend` (düzenlenmiş V2)
  - `hardware/cad/SHERIFF_ON_v2.stl` (`134.13 × 152.00 × 86.40 mm`, 1406 üçgen, **0 non-manifold, 0 açık kenar**)
  - `hardware/cad/SHERIFF_ARKA_v2.stl` (`125.00 × 152.00 × 98.40 mm`, 1118 üçgen, **0 non-manifold, 0 açık kenar**)
  - *V2 yenilikleri:* Ön burun 3 düz dikey faset (`35° / 0° / 35°`, `29 mm` yan / `90.5 mm` orta düz yüzey) + `16.4 × 3.0 mm` Dupont yarıkları + `5.0 mm` iç destek yakaları; tavan büyük yuvarlak delik kapatılıp `20 × 4 mm` CSI yarığı + `9.5 × 5.0 mm` MG90S kablo deliği açıldı; arka anahtar boşluğu yatay `IC104` için `29.0 × 22.0 mm` daraltıldı; tüm yapıştırma çıkıntıları, teker boşlukları, yan havalandırmalar, üst çakar bloğu ve `OUTLAW` modelleri korundu.

---

## 3. Sahada Doğrulanmış Gerçek Değerler (ASLA BOZULMAYACAKLAR)

1. **Güç / Pi 4 Donanım:** XL4015 `5.18 V`, kısa 3A Type-C güç kablosu (Pembe=+5V, Siyah=GND), `throttled=0x0`, tam şarjlı 3S 18650 (`~12.4–12.6 V`).
2. **ESP32 Firmware (`hardware/firmware/sheriff_son/sheriff_son.ino` + `sheriff_hw.h`):** `-100..+100 %`, `WHEEL_DEADBAND_PCT = 1.0f`, `HW_MIN_PWM = 65`, `TELEMETRY_PERIOD_MS = 33`, `WATCHDOG_TIMEOUT_MS = 500`, `LOW_BATTERY_V = 10.2f`, `LOW_BATTERY_HYST_V = 0.3f`.
3. **Kontrol (`control/config/control_tuning.cfg` & `control_config.h`):** `camera_rotate_180 = true`, `pan_sign = -1`, `cam_kp = 0.28`, `cam_ki = 0.0`, `cam_kd = 0.0`, `pan_deadband_px = 18.0`, `pan_max_rate_deg_s = 110.0`, `speed_kp = 0.25`, `w_ref_px = 390.0`, `capture_dist_mm = 450.0`, `max_wheel_pct = 48.0`, `hw_max_wheel_cmd = 100.0`, `swap_wheels = false`, `low_battery_v = 10.2`.
4. **Vision & Kalman (`cpp_vision/kalman_tracker.cpp`, `types.h`, `mjpeg_server.h`):** `vw/vh = 0` (`q_svel = 0.f`), `lost_count_ > 0` hız sıfırlama + her kare YOLO, `max_lost_frames = 3`, `conf_threshold = 0.60f`, `detect_every_n = 2`, opsiyonel `--stream [8080]` canlı önizleme.
5. **Seri Link (`control/include/esp32_serial.h` & `run_sheriff.sh`):** Başlangıçta `stty 115200 raw -echo -ixon -ixoff -hupcl`, `HUPCL` kapalı, `20 ms` baud yerleşme + `tcflush`, USB kopma + bayat telemetri + sıkı JSON koruması.

---

## 4. Açık Kalanlar & Dikkat Noktaları

- **Pil Şarjı (Öncelik #1):** 2 saatlik test sonunda boşta voltaj `11.4 V`'a indiği için `%40–48` hızda sert dönüşlerde `vbat = 10.01–10.19 V` düşüşüyle geçici `[S5 FAULT]` duraksamaları görüldü. Bir sonraki test gününe **tam şarjlı (`~12.4–12.6 V`) 3S 18650** (mümkünse yedek takım ile) başlanmalı.
- **V2 Kasa Baskısı & 3 ToF Montajı (Öncelik #2):** Eski V1 kasada ToF'lar aşağı sarkıp yere baktığı ve kabloları çıktığı için ToF'lar geçici devre dışı bırakıldı. `hardware/cad/SHERIFF_ON_v2.stl` ve `SHERIFF_ARKA_v2.stl` basılıp 3 `VL53L0X V2` takılınca ToF engel kaçınma (`Stage 3` & `Stage 5 AVOID`) devreye alınacak.
- **Hız & `w_ref_px` Son İnce Ayar:** Pil tam dolu ve V2 kasa + eğimli kamera sabitlendiğinde, `max_wheel_pct` (`48 → 60–75%` istenirse), `w_ref_px` (`45 cm` kesin teyit) ve opsiyonel `search_turn_pct` (`0 → 20%` 360° arama) son kez sahada ayarlanacak.
- **UI Varsayılan Parametre Senkronu (isteğe bağlı):** Saha değerleri kesinleşince `visualization_cpp/src/ui/ControlConsolePanel.{hpp,cpp}` varsayılanları da son `control_tuning.cfg` ile güncellenebilir.
- **POSIX `server/tests/test_vehicle_link.py` & macOS `outlaw_controller`:** Final merge öncesi son hedef teyidi.

---

## 5. Kalan Yol Haritası (Final Demo'ya Son 3 Adım)

### Evre F1 — Pil Şarjı + V2 Kasa Baskı ve Montaj
1. SHERIFF ve OUTLAW 3S pillerini tam şarj et (`~12.4–12.6 V`).
2. `hardware/cad/SHERIFF_ON_v2.stl` ve `hardware/cad/SHERIFF_ARKA_v2.stl` parçalarını 3D yazıcıda bas ve yapıştır.
3. 3 adet `VL53L0X V2` sensörünü ön `35° / 0° / 35°` ince yarıklarına tak, yatay `IC104` anahtarı arka boşluğa oturt, CSI + MG90S kablolarını tavan yarıklarından geçir, kamerayı hafif aşağı (~10–15°) sabitle.
4. **Çıkış kriteri:** Boş alanda `./run_sheriff.sh 1` → `tof_ok:[1,1,1]`, boş zeminde 3 ToF `-` veya `> 800 mm`, elini 20 cm tutunca `~200 mm`, `throttled=0x0`.

### Evre F2 — ToF Engel Kaçınma (`Stage 3`) + Tam Güçlü Kovalamaca (`Stage 5`)
1. **Stage 3 (`./run_sheriff.sh 3`):** Önüne kutu koyunca `< 30 cm`'de `AVOID` duruşunu, yan engellerde (sol/sağ) aksi yöne kaçışı doğrula.
2. **Stage 5 (`./run_sheriff.sh 5 --stream`):** Tam dolu pille sıfır `FAULT` duraksamasıyla: `SEARCH` → `TRACK` (OUTLAW kovalamaca) → `AVOID` (engel etrafından dolanma) → `~45 cm CAPTURE` (kesintisiz polis çakarı + buzzer) → hedef kaçınca tekrar takip. Gerekirse `max_wheel_pct` / `w_ref_px` / `search_turn_pct` son ince ayarını yap.

### Evre F3 — Final Sunum Provası & `main` Birleştirme
1. PC'de `sheriff_server.exe` + `sheriff_gcs.exe` + `outlaw_controller.exe` + tarayıcıda `http://<PI_IP>:8080/` (`--stream`) ile tam sunum + `http://localhost:8000/status` + 3D `ws://localhost:8000/ws/replay?id=1&speed=1` provası.
2. Son ayarları `integration/final`'a commit + push, takım onayıyla `integration/final → main` merge/PR.
3. Sunum günü çanta kontrolü: 2 takım tam şarjlı 3S pil (SHERIFF + OUTLAW), yedek USB/jumper, sabit 2.4 GHz Wi-Fi hotspot, hazır kısayollar.
