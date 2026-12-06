#include <Arduino.h>
#include <WiFi.h>
#include <WiFiUdp.h>
#include <ArduinoJson.h>

// ---------------- WI-FI AYARLARI (KESINLIKLE 2.4 GHz) ----------------
// Karta yuklemeden once gercek Wi-Fi adini ve sifresini yaz, GitHub'a bu haliyle (yer tutucu) gonder
const char* WIFI_SSID = "WIFI_NAME";
const char* WIFI_PASS = "WIFI_PASS";
constexpr uint16_t UDP_PORT = 8888;

// ---------------- L298N PINLERI (SHERIFF ILE AYNI) ----------------
constexpr int PIN_ENA = 25;
constexpr int PIN_IN1 = 26;
constexpr int PIN_IN2 = 27;
constexpr int PIN_ENB = 32;
constexpr int PIN_IN3 = 33;
constexpr int PIN_IN4 = 14;

// ---------------- GUVENLIK SABITLERI ----------------
constexpr uint32_t WATCHDOG_TIMEOUT_MS = 300; // 300 ms paket gelmezse dur
constexpr int      DEADBAND_PWM        = 20;  // Cok kucuk komutlari 0 say

WiFiUDP udp;
char    rx_buf[256];
uint32_t g_last_pkt_ms = 0;
bool     g_stopped     = true;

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
    drive_channel(0, PIN_ENA, PIN_IN1, PIN_IN2);
    drive_channel(0, PIN_ENB, PIN_IN3, PIN_IN4);
    g_stopped = true;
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
                    Serial.println("[OUTLAW] E_STOP AKTIF -> 0V");
                } else {
                    int left_pwm  = constrain(throttle + steer, -255, 255);
                    int right_pwm = constrain(throttle - steer, -255, 255);

                    drive_channel(left_pwm,  PIN_ENA, PIN_IN1, PIN_IN2);
                    drive_channel(right_pwm, PIN_ENB, PIN_IN3, PIN_IN4);

                    g_last_pkt_ms = millis();
                    g_stopped     = false;

                    Serial.printf("[OUTLAW] L:%4d | R:%4d\n", left_pwm, right_pwm);
                }
            }
        }
    }

    // 300 ms Hardware Watchdog fail-safe
    if (!g_stopped && (millis() - g_last_pkt_ms) > WATCHDOG_TIMEOUT_MS) {
        stop_all_motors();
        Serial.println("[OUTLAW] WATCHDOG (300ms) -> MOTORLAR DURDURULDU");
    }
}