# Hardware & Firmware

Project SHERIFF donanım katmanı: **SHERIFF** otonom takip aracı (ESP32 + L298N + 3× VL53L0X + Pan Servo + Çakar/Buzzer) ve **OUTLAW** hedef aracı (ESP32 Wi-Fi UDP + masaüstü C++/ImGui kontrolcü).

## Klasör Yapısı

```text
hardware/
├── firmware/
│   ├── sheriff_son/
│   │   ├── sheriff_son.ino   # SHERIFF ESP32 UART köprüsü & aktüatör firmware
│   │   └── sheriff_hw.h      # Donanım komut / telemetri C struct tanımları
│   └── outlaw/
│       └── outlaw.ino        # OUTLAW ESP32 Wi-Fi UDP + NVS/HTTP/Serial Wi-Fi kurulum firmware
├── outlaw_controller/        # C++17 / GLFW / Dear ImGui masaüstü sürüş & Wi-Fi kontrolcüsü
├── .gitignore
└── README.md
```

---

## 1. SHERIFF ESP32 (`firmware/sheriff_son/`)

### Pin Tablosu

| İşlev | ESP32 GPIO | Not |
|---|---|---|
| Sol Motor PWM (`ENA`) | `25` | L298N Kanal A (`HW_MIN_PWM = 65`) |
| Sol Motor Yön (`IN1` / `IN2`) | `26` / `27` | |
| Sağ Motor PWM (`ENB`) | `32` | L298N Kanal B |
| Sağ Motor Yön (`IN3` / `IN4`) | `33` / `14` | |
| Kamera Pan Servo | `13` | 50 Hz, 500–2500 µs, `-75°..+75°` |
| Pil Voltajı ADC (`VBAT`) | `4` | 30k / 10k bölücü (`×4.0`), 3S LiPo kesme `10.2 V` (0.3 V histerezis) |
| Polis Çakarı LED | `19` | `al = 1` iken 150 ms senkron flaş |
| Pasif Buzzer | `23` | 2200 Hz `tone()` (`BUZZER_PASSIVE = true`, `ACTIVE_LOW = false`) |
| I²C `SDA` / `SCL` | `21` / `22` | 3× VL53L0X ToF veri yolu |
| ToF `XSHUT` (Sol / Orta / Sağ) | `16` / `17` / `5` | Atanan I²C adresleri: `0x30`, `0x31`, `0x32` |

### UART JSON Protokolü (`115200 baud`, `\n` sonlandırmalı)

- **Tekerlek birimi:** `-100.0 .. +100.0 %` (`WHEEL_DEADBAND_PCT = 1.0 %`)
- **Telemetri hızı:** `33 ms` (~30 Hz, `server/schemas.h` uyumlu)
- **Watchdog:** `500 ms` (komut kesilirse motorlar + uyarılar otomatik kapanır)
- **Pil koruması:** Boot anında 8 örnek ortalama; çalışma sırasında EMA (`α = 0.25`) + 5 ardışık düşük okuma debounce + `10.5 V` toparlanma histerezisi.

> **Raspberry Pi (`control-integration`) Entegrasyon Notu:**
> `sheriff_son.ino` artık doğrudan yüzde (`-100..+100 %`) kabul eder. Raspberry Pi tarafında `control/config/control_tuning.cfg` içindeki şu parametreyi güncelleyin:
> ```ini
> hw_max_wheel_cmd = 100.0
> ```

**Pi 4 → ESP32 Komut Satırı:**
```json
{"vl":45.0,"vr":45.0,"pan":-12.5,"ovr":0,"al":0,"estop":0}
```
- Kabul edilen alan takma adları: `vl`/`wheel_l`, `vr`/`wheel_r`, `pan`/`pan_deg`
- Bayrak alanları (`ovr`, `al`, `estop`) hem `0`/`1` hem `false`/`true` olarak kabul edilir.
- `SELF_CHECK` düz metin satırı gönderildiğinde sistem durum yanıtı döner:
```json
{"self_check":"PASS","mode":"HW_OPEN_LOOP_TOF","unit":"pct","max_wheel":100,"tel_ms":33,"wd_ms":500,"tof_ok":[1,1,1]}
```

**ESP32 → Pi 4 Telemetri Satırı (~30 Hz):**
```json
{"vl":45.0,"vr":45.0,"m4":[45.0,45.0,45.0,45.0],"pan":-12.5,"tof":[640,1220,null],"vbat":11.84,"wd":0,"ts":12345}
```

---

## 2. OUTLAW ESP32 (`firmware/outlaw/`)

### Pin Tablosu (L298N)

| İşlev | ESP32 GPIO | Not |
|---|---|---|
| Sol Motor (`ENA` / `IN1` / `IN2`) | `25` / `26` / `27` | Varsayılan `max_pwm = 210`, `ramp = 25` |
| Sağ Motor (`ENB` / `IN3` / `IN4`) | `32` / `33` / `14` | `INVERT_STEER = true`, `DEADBAND_PWM = 25` |

- **UDP Portu:** `8888` | **HTTP Portal Portu:** `80` | **mDNS:** `outlaw.local`
- **Watchdog:** `600 ms` (`estop: 1` paketleri watchdog'u tetiklemez)
- **NVS Kalıcılığı:** Wi-Fi bilgileri ve sürüş tuning parametreleri (`max_pwm`, `ramp`, `pivot`, `drive`, `l_trim`, `r_trim`) ESP32 NVS (`Preferences`, namespace `outlaw`) belleğinde saklanır.

### Derleme Gerektirmeyen Wi-Fi Kurulumu (Compile-Independent)

OUTLAW firmware'i `secrets.h` olmadan derlenir ve açılışta şu sırayı izler:
1. NVS'de kayıtlı 2.4 GHz Wi-Fi varsa **10 saniye** içinde STA olarak bağlanmayı dener.
2. Kayıt yoksa, bağlantı başarısız olursa veya STA bağlantısı **15 saniyeden** uzun koparsa otomatik **AP Fallback** moduna geçer:
   - **SSID:** `OUTLAW-SETUP`
   - **Şifre:** `outlaw1234`
   - **IP:** `192.168.4.1` (router gerektirmeden doğrudan UDP `8888` sürüşü de çalışır!)

Wi-Fi bilgilerini yeniden derlemeden 3 farklı yolla değiştirebilirsiniz:

1. **Tarayıcı Web Portalı (STA veya AP modunda):**
   - `http://192.168.4.1` (AP modu) veya `http://outlaw.local` / `http://<ESP32_IP>` adresini açın.
   - **Scan Wi-Fi** ile 2.4 GHz ağları tarayıp seçin, şifreyi girip **Save & Reconnect** tıklayın.
2. **`outlaw_controller.exe` Üzerinden (UDP):**
   - Uygulamadaki **Wi-Fi** sekmesinden yeni SSID/şifre gönderin (`{"type":"wifi","ssid":"...","pass":"..."}`) veya **AP Modu**na geçin (`{"type":"wifi_ap"}`).
3. **USB Serial Monitör (`115200 baud`):**
   - `WIFI <ssid>|<pass>` — Yeni Wi-Fi kaydeder ve bağlanır
   - `WIFI_AP` — Doğrudan `OUTLAW-SETUP` AP moduna geçer
   - `WIFI_RESET` — NVS Wi-Fi kaydını siler ve AP moduna geçer
   - `WIFI_INFO` — Aktif mod, SSID, IP, RSSI ve tuning değerlerini yazdırır

---

## 3. Derleme Talimatları

### ESP32 Firmware (Arduino IDE veya `arduino-cli`)

Gerekli paket ve kütüphaneler:
- Board paketi: `esp32:esp32` (ESP32 Arduino Core 3.x / 4.x)
- Kütüphaneler: `ArduinoJson` (v7), `ESP32Servo` (`sheriff_son`), `Adafruit_VL53L0X` (`sheriff_son`)

```powershell
# SHERIFF ESP32 derleme (sıfır uyarı kontrolü)
arduino-cli compile --fqbn esp32:esp32:esp32 --warnings all hardware/firmware/sheriff_son
arduino-cli upload  --fqbn esp32:esp32:esp32 -p COMx hardware/firmware/sheriff_son

# OUTLAW ESP32 derleme (secrets.h gerekmez)
arduino-cli compile --fqbn esp32:esp32:esp32 --warnings all hardware/firmware/outlaw
arduino-cli upload  --fqbn esp32:esp32:esp32 -p COMx hardware/firmware/outlaw
```

### OUTLAW Masaüstü Kontrolcüsü (`outlaw_controller`)

Gereksinimler: CMake ≥ 3.16, C++17 derleyici (MSVC / MinGW / Clang). Bağımlılıklar (`glfw`, `imgui`) CMake `FetchContent` ile otomatik çekilir.

```powershell
cmake -S hardware/outlaw_controller -B hardware/outlaw_controller/build
cmake --build hardware/outlaw_controller/build --config Release
```
