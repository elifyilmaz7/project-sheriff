#include <Arduino.h>
#include <WiFi.h>
#include <WiFiUdp.h>
#include <ESPmDNS.h>
#include <ArduinoJson.h>

// ---------------- WI-FI AYARLARI (2.4 GHz) ----------------
const char* WIFI_SSID = "WIFI_NAME";  // gercek ag adini sadece karta yuklerken yaz, GitHub'a gonderme
const char* WIFI_PASS = "WIFI_PASS";  // gercek sifreyi sadece karta yuklerken yaz, GitHub'a gonderme
constexpr uint16_t UDP_PORT = 8888;

// ---------------- L298N PINLERI ----------------
constexpr int PIN_ENA = 25;
constexpr int PIN_IN1 = 26;
constexpr int PIN_IN2 = 27;
constexpr int PIN_ENB = 32;
constexpr int PIN_IN3 = 33;
constexpr int PIN_IN4 = 14;

// ---------------- SURUS & GUVENLIK AYARLARI ----------------
constexpr uint32_t WATCHDOG_TIMEOUT_MS = 500;   // Wi-Fi gecikmesinde takilmayi onler
constexpr int      DEADBAND_PWM        = 25;    // Cok kucuk komutlari 0 say
constexpr int      MAX_PWM             = 210;   // Kaygan zeminde patinaji azaltir (max 255)
constexpr float    STEER_SCALE_PIVOT   = 0.65f; // W'siz (yerinde) donus hassasiyeti
constexpr float    STEER_SCALE_DRIVE   = 1.00f; // W basiliyken donus (az gelirse 1.15 yap)
constexpr float    LEFT_TRIM           = 1.00f; // Sola cekiyorsa 0.92-0.95 yap
constexpr float    RIGHT_TRIM          = 1.00f; // Saga cekiyorsa 0.92-0.95 yap

// Yumusak hizlanma (Ramping)
constexpr uint32_t RAMP_PERIOD_MS      = 15;    // Her 15 ms'de bir guncelle
constexpr int      RAMP_STEP_PWM       = 25;    // Her adimda en fazla 25 PWM degisim

WiFiUDP  udp;
char     rx_buf[256];
uint32_t g_last_pkt_ms  = 0;
uint32_t g_last_ramp_ms = 0;
bool     g_stopped      = true;

int g_target_l  = 0;
int g_target_r  = 0;
int g_current_l = 0;
int g_current_r = 0;

static void drive_channel(int pwm_val, int pin_pwm, int pin_a, int pin_b) {
    pwm_val = constrain(pwm_val, -255, 255);
    int mag = abs(pwm_val);

    if (mag < DEADBAND_PWM) {
        digitalWrite(pin_a, LOW);
        digitalWrite(pin_b, LOW);
        analogWrite(pin_pwm, 0);
        return;
    }

    if (pwm_val > 0) {
        digitalWrite(pin_a, HIGH);
        digitalWrite(pin_b, LOW);
    } else {
        digitalWrite(pin_a, LOW);
        digitalWrite(pin_b, HIGH);
    }
    analogWrite(pin_pwm, mag);
}

static void stop_all_motors() {
    g_target_l  = 0;
    g_target_r  = 0;
    g_current_l = 0;
    g_current_r = 0;
    drive_channel(0, PIN_ENA, PIN_IN1, PIN_IN2);
    drive_channel(0, PIN_ENB, PIN_IN3, PIN_IN4);
    g_stopped = true;
}

static int step_towards(int current, int target, int max_step) {
    if (target > current) return min(current + max_step, target);
    if (target < current) return max(current - max_step, target);
    return current;
}

void setup() {
    Serial.begin(115200);

    pinMode(PIN_ENA, OUTPUT); pinMode(PIN_IN1, OUTPUT); pinMode(PIN_IN2, OUTPUT);
    pinMode(PIN_ENB, OUTPUT); pinMode(PIN_IN3, OUTPUT); pinMode(PIN_IN4, OUTPUT);
    stop_all_motors();

    Serial.print("\n[OUTLAW] Wi-Fi baglaniyor: ");
    Serial.println(WIFI_SSID);

    WiFi.mode(WIFI_STA);
    WiFi.begin(WIFI_SSID, WIFI_PASS);
    while (WiFi.status() != WL_CONNECTED) {
        delay(300);
        Serial.print(".");
    }

    Serial.println("\n[OUTLAW] BAGLANDI!");
    Serial.print("[OUTLAW] IP Adresi: ");
    Serial.println(WiFi.localIP());
    Serial.print("[OUTLAW] UDP Port : ");
    Serial.println(UDP_PORT);

    udp.begin(UDP_PORT);

    if (MDNS.begin("outlaw")) {
        Serial.println("[OUTLAW] mDNS aktif: outlaw.local");
    }

    g_last_pkt_ms = millis();
}

void loop() {
    int pkt_size = udp.parsePacket();
    if (pkt_size > 0) {
        int len = udp.read(rx_buf, sizeof(rx_buf) - 1);
        if (len > 0) {
            rx_buf[len] = '\0';

            JsonDocument doc;
            if (!deserializeJson(doc, rx_buf)) {
                int throttle = doc["throttle"] | 0; // -255..255
                int steer    = doc["steer"]    | 0; // -255..255 (+ sag, - sol)
                int estop    = doc["estop"]    | 0;

                if (estop == 1) {
                    stop_all_motors();
                } else {
                    int base_t = constrain(throttle, -180, 180);
                    float s_scale = (abs(base_t) < 20) ? STEER_SCALE_PIVOT : STEER_SCALE_DRIVE;
                    int scaled_steer = (int)(steer * s_scale);

                    int raw_l = constrain(base_t + scaled_steer, -MAX_PWM, MAX_PWM);
                    int raw_r = constrain(base_t - scaled_steer, -MAX_PWM, MAX_PWM);

                    g_target_l = constrain((int)(raw_l * LEFT_TRIM),  -MAX_PWM, MAX_PWM);
                    g_target_r = constrain((int)(raw_r * RIGHT_TRIM), -MAX_PWM, MAX_PWM);

                    g_last_pkt_ms = millis();
                    g_stopped     = false;
                }
            }
        }
    }

    uint32_t now = millis();

    // 500 ms Watchdog: paket kesilirse motorlari durdur
    if (!g_stopped && (now - g_last_pkt_ms) > WATCHDOG_TIMEOUT_MS) {
        stop_all_motors();
    }

    // Yumusak PWM gecisi (Ramping)
    if ((now - g_last_ramp_ms) >= RAMP_PERIOD_MS) {
        g_last_ramp_ms = now;
        g_current_l = step_towards(g_current_l, g_target_l, RAMP_STEP_PWM);
        g_current_r = step_towards(g_current_r, g_target_r, RAMP_STEP_PWM);

        drive_channel(g_current_l, PIN_ENA, PIN_IN1, PIN_IN2);
        drive_channel(g_current_r, PIN_ENB, PIN_IN3, PIN_IN4);
    }
}