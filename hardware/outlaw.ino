#include <Arduino.h>
#include <WiFi.h>
#include <WiFiUdp.h>
#include <ESPmDNS.h>
#include <ArduinoJson.h>

// ---------------- WI-FI AYARLARI (2.4 GHz) ----------------
#if __has_include("secrets.h")
  #include "secrets.h"
#else
  const char* WIFI_SSID = "WIFI_ADINIZ";
  const char* WIFI_PASS = "WIFI_SIFRENIZ";
#endif
constexpr uint16_t UDP_PORT = 8888;

// ---------------- L298N PINLERI ----------------
constexpr int PIN_ENA = 25;
constexpr int PIN_IN1 = 26;
constexpr int PIN_IN2 = 27;
constexpr int PIN_ENB = 32;
constexpr int PIN_IN3 = 33;
constexpr int PIN_IN4 = 14;

// ---------------- SABITLER ----------------
constexpr uint32_t WATCHDOG_TIMEOUT_MS = 500;
constexpr int      DEADBAND_PWM        = 25;
constexpr uint32_t RAMP_PERIOD_MS      = 15;
constexpr bool     INVERT_STEER        = true;  // Aracin sag/sol ters baglantisi icin

// ---------------- CANLI AYARLANABILIR PARAMETRELER ----------------
int   g_max_pwm       = 210;   // 80..255
int   g_ramp_step_pwm = 25;    // 5..100
float g_steer_pivot   = 0.65f; // 0.20..1.50
float g_steer_drive   = 1.00f; // 0.20..1.50
float g_left_trim     = 1.00f; // 0.70..1.00
float g_right_trim    = 1.00f; // 0.70..1.00

WiFiUDP  udp;
char     rx_buf[256];
char     tx_buf[160];
uint32_t g_last_pkt_ms  = 0;
uint32_t g_last_ramp_ms = 0;
bool     g_stopped      = true;
bool     g_wd_tripped   = false;

int g_target_l  = 0;
int g_target_r  = 0;
int g_current_l = 0;
int g_current_r = 0;

static float clampf(float v, float lo, float hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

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

static void send_status_reply(uint32_t seq) {
    int n = snprintf(
        tx_buf, sizeof(tx_buf),
        "{\"l\":%d,\"r\":%d,\"rssi\":%ld,\"wd\":%d,\"seq\":%lu}",
        g_current_l, g_current_r, (long)WiFi.RSSI(), g_wd_tripped ? 1 : 0, (unsigned long)seq
    );
    if (n > 0) {
        udp.beginPacket(udp.remoteIP(), udp.remotePort());
        udp.write((const uint8_t*)tx_buf, (size_t)n);
        udp.endPacket();
    }
}

void setup() {
    Serial.begin(115200);

    pinMode(PIN_ENA, OUTPUT); pinMode(PIN_IN1, OUTPUT); pinMode(PIN_IN2, OUTPUT);
    pinMode(PIN_ENB, OUTPUT); pinMode(PIN_IN3, OUTPUT); pinMode(PIN_IN4, OUTPUT);
    stop_all_motors();

    WiFi.mode(WIFI_STA);
    WiFi.begin(WIFI_SSID, WIFI_PASS);
    while (WiFi.status() != WL_CONNECTED) {
        delay(300);
        Serial.print(".");
    }

    Serial.print("\n[OUTLAW] IP: ");
    Serial.println(WiFi.localIP());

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
                uint32_t seq = doc["seq"] | 0;
                const char* type = doc["type"] | "drive";

                if (strcmp(type, "tune") == 0) {
                    if (doc["max_pwm"].is<int>())  g_max_pwm       = constrain(doc["max_pwm"].as<int>(), 80, 255);
                    if (doc["ramp"].is<int>())     g_ramp_step_pwm = constrain(doc["ramp"].as<int>(), 5, 100);
                    if (doc["pivot"].is<float>())  g_steer_pivot   = clampf(doc["pivot"].as<float>(), 0.20f, 1.50f);
                    if (doc["drive"].is<float>())  g_steer_drive   = clampf(doc["drive"].as<float>(), 0.20f, 1.50f);
                    if (doc["l_trim"].is<float>()) g_left_trim     = clampf(doc["l_trim"].as<float>(), 0.70f, 1.00f);
                    if (doc["r_trim"].is<float>()) g_right_trim    = clampf(doc["r_trim"].as<float>(), 0.70f, 1.00f);
                    send_status_reply(seq);
                } else {
                    int throttle = doc["throttle"] | 0;
                    int steer    = doc["steer"]    | 0;
                    int estop    = doc["estop"]    | 0;

                    if (INVERT_STEER) steer = -steer;

                    g_wd_tripped = false;
                    if (estop == 1) {
                        stop_all_motors();
                    } else {
                        int base_t = constrain(throttle, -180, 180);
                        float s_scale = (abs(base_t) < 20) ? g_steer_pivot : g_steer_drive;
                        int scaled_steer = (int)(steer * s_scale);

                        int raw_l = constrain(base_t + scaled_steer, -g_max_pwm, g_max_pwm);
                        int raw_r = constrain(base_t - scaled_steer, -g_max_pwm, g_max_pwm);

                        g_target_l = constrain((int)(raw_l * g_left_trim),  -g_max_pwm, g_max_pwm);
                        g_target_r = constrain((int)(raw_r * g_right_trim), -g_max_pwm, g_max_pwm);

                        g_last_pkt_ms = millis();
                        g_stopped     = false;
                    }
                    send_status_reply(seq);
                }
            }
        }
    }

    uint32_t now = millis();

    if (!g_stopped && (now - g_last_pkt_ms) > WATCHDOG_TIMEOUT_MS) {
        stop_all_motors();
        g_wd_tripped = true;
    }

    if ((now - g_last_ramp_ms) >= RAMP_PERIOD_MS) {
        g_last_ramp_ms = now;
        g_current_l = step_towards(g_current_l, g_target_l, g_ramp_step_pwm);
        g_current_r = step_towards(g_current_r, g_target_r, g_ramp_step_pwm);

        drive_channel(g_current_l, PIN_ENA, PIN_IN1, PIN_IN2);
        drive_channel(g_current_r, PIN_ENB, PIN_IN3, PIN_IN4);
    }
}