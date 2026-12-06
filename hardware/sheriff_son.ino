#include <Arduino.h>
#include <Wire.h>
#include <ArduinoJson.h>
#include <ESP32Servo.h>
#include <Adafruit_VL53L0X.h>
#include "sheriff_hw.h"

// ---------------- GERCEK DONANIM PINLERI (MOD-HW) ----------------
constexpr int PIN_PWM_L      = 25;
constexpr int PIN_IN1        = 26;
constexpr int PIN_IN2        = 27;
constexpr int PIN_PWM_R      = 32;
constexpr int PIN_IN3        = 33;
constexpr int PIN_IN4        = 14;
constexpr int PIN_SERVO_PAN  = 13;
constexpr int PIN_VBAT_ADC   = 4;
constexpr int PIN_ALERT_LED  = 19;
constexpr int PIN_BUZZER     = 23;

// 3'lu VL53L0X I2C ve XSHUT Pinleri
constexpr int     PIN_I2C_SDA  = 21;
constexpr int     PIN_I2C_SCL  = 22;
constexpr int     PIN_XSHUT[3] = {16, 17, 5};        // Sol, Orta, Sag
constexpr uint8_t TOF_ADDR[3]  = {0x30, 0x31, 0x32}; // Atanacak I2C adresleri

// ---------------- BUZZER AYARI ----------------
constexpr bool BUZZER_ACTIVE_LOW = false;
constexpr bool BUZZER_PASSIVE    = true;

// ---------------- SABITLER ----------------
constexpr uint32_t UART_BAUD           = 115200;
constexpr uint32_t TELEMETRY_PERIOD_MS = 200;   // Pi 4 + Control entegrasyonunda 20 (50 Hz) yap
constexpr uint32_t WATCHDOG_TIMEOUT_MS = 3000;  // Pi 4 + Control entegrasyonunda 300 ms yap
constexpr float    MAX_WHEEL_PCT       = 100.0f; // Teker komutu yuzde: -100..100 (PWM'e olceklenir)
constexpr float    MIN_PAN_DEG         = -75.0f;
constexpr float    MAX_PAN_DEG         = 75.0f;
constexpr float    LOW_BATTERY_V       = 10.2f;
constexpr int      HW_MIN_PWM          = 65;    // Yerde kalkmazsa 80-90 araligina cek
constexpr uint16_t TOF_MAX_RANGE_MM    = 2000;
constexpr uint16_t TOF_OUT_OF_RANGE    = 0xFFFF;
constexpr size_t   MAX_RX_LINE_LEN     = 256;

// ---------------- SISTEM DURUMU ----------------
static Servo                 g_pan_servo;
static Adafruit_VL53L0X      g_tof[3];
static bool                  g_tof_ok[3] = {false, false, false};
static hw_actuator_cmd_t     g_cmd       = {};
static hw_sensor_telemetry_t g_telemetry = {};
static uint32_t g_last_cmd_ms       = 0;
static uint32_t g_last_telemetry_ms = 0;
static uint32_t g_last_strobe_ms    = 0;
static bool     g_strobe_state      = false;
static String   g_rx_line           = "";

static float clampf(float val, float lo, float hi) {
    if (val < lo) return lo;
    if (val > hi) return hi;
    return val;
}

static void set_buzzer(bool on) {
    static bool s_buzzer_active = false;
    if (BUZZER_PASSIVE) {
        if (on && !s_buzzer_active) {
            tone(PIN_BUZZER, 2200);
            s_buzzer_active = true;
        } else if (!on && s_buzzer_active) {
            noTone(PIN_BUZZER);
            s_buzzer_active = false;
        }
    } else {
        if (BUZZER_ACTIVE_LOW) {
            digitalWrite(PIN_BUZZER, on ? LOW : HIGH);
        } else {
            digitalWrite(PIN_BUZZER, on ? HIGH : LOW);
        }
    }
}

static void drive_motor_channel(float cmd_val, int pin_pwm, int pin_in_a, int pin_in_b) {
    float mag = fabsf(cmd_val);
    if (mag < 1.0f) {   // %1'in alti = dur
        digitalWrite(pin_in_a, LOW);
        digitalWrite(pin_in_b, LOW);
        analogWrite(pin_pwm, 0);
        return;
    }

    if (cmd_val > 0.0f) {
        digitalWrite(pin_in_a, HIGH);
        digitalWrite(pin_in_b, LOW);
    } else {
        digitalWrite(pin_in_a, LOW);
        digitalWrite(pin_in_b, HIGH);
    }

    int pwm = HW_MIN_PWM + (int)((mag / MAX_WHEEL_PCT) * (255 - HW_MIN_PWM));
    pwm = constrain(pwm, HW_MIN_PWM, 255);
    analogWrite(pin_pwm, pwm);
}

static bool init_tof_sensors(void) {
    Wire.begin(PIN_I2C_SDA, PIN_I2C_SCL);

    for (int i = 0; i < 3; i++) {
        pinMode(PIN_XSHUT[i], OUTPUT);
        digitalWrite(PIN_XSHUT[i], LOW);
        g_tof_ok[i] = false;
        g_telemetry.tof_distance_mm[i] = TOF_OUT_OF_RANGE;
    }
    delay(30);

    bool all_ok = true;
    for (int i = 0; i < 3; i++) {
        digitalWrite(PIN_XSHUT[i], HIGH);
        delay(30);
        if (g_tof[i].begin(TOF_ADDR[i])) {
            g_tof_ok[i] = true;
        } else {
            g_tof_ok[i] = false;
            all_ok = false;
        }
    }

    for (int i = 0; i < 3; i++) {
        if (g_tof_ok[i]) {
            g_tof[i].startRangeContinuous(30);
        }
    }
    return all_ok;
}

// ---------------- PUBLIC API ----------------

hw_status_t hw_init(void) {
    pinMode(PIN_IN1, OUTPUT);
    pinMode(PIN_IN2, OUTPUT);
    pinMode(PIN_IN3, OUTPUT);
    pinMode(PIN_IN4, OUTPUT);
    pinMode(PIN_PWM_L, OUTPUT);
    pinMode(PIN_PWM_R, OUTPUT);
    pinMode(PIN_ALERT_LED, OUTPUT);
    pinMode(PIN_BUZZER, OUTPUT);

    digitalWrite(PIN_ALERT_LED, LOW);
    set_buzzer(false);

    ESP32PWM::allocateTimer(2);
    g_pan_servo.setPeriodHertz(50);
    g_pan_servo.attach(PIN_SERVO_PAN, 500, 2500);
    g_pan_servo.write(90);

    g_cmd = {};
    g_telemetry = {};
    g_last_cmd_ms = millis();

    hw_emergency_stop();
    bool tof_ready = init_tof_sensors();
    return tof_ready ? HW_OK : HW_ERR_INIT;
}

void hw_emergency_stop(void) {
    g_cmd.wheel_left_pct  = 0.0f;
    g_cmd.wheel_right_pct = 0.0f;
    drive_motor_channel(0.0f, PIN_PWM_L, PIN_IN1, PIN_IN2);
    drive_motor_channel(0.0f, PIN_PWM_R, PIN_IN3, PIN_IN4);
}

hw_status_t hw_apply_command(const hw_actuator_cmd_t *cmd) {
    if (!cmd) return HW_ERR_INIT;

    if (cmd->emergency_stop || g_telemetry.battery_voltage_v < LOW_BATTERY_V) {
        hw_emergency_stop();
        return (g_telemetry.battery_voltage_v < LOW_BATTERY_V) ? HW_ERR_LOW_BATTERY : HW_OK;
    }

    g_telemetry.watchdog_tripped = 0;

    g_cmd.wheel_left_pct  = clampf(cmd->wheel_left_pct,  -MAX_WHEEL_PCT, MAX_WHEEL_PCT);
    g_cmd.wheel_right_pct = clampf(cmd->wheel_right_pct, -MAX_WHEEL_PCT, MAX_WHEEL_PCT);
    g_cmd.camera_pan_deg = clampf(cmd->camera_pan_deg, MIN_PAN_DEG, MAX_PAN_DEG);
    g_cmd.servo_override = cmd->servo_override;
    g_cmd.alert_notify   = cmd->alert_notify;
    g_cmd.emergency_stop = 0;
    g_cmd.timestamp_ms   = millis();
    g_last_cmd_ms        = g_cmd.timestamp_ms;

    drive_motor_channel(g_cmd.wheel_left_pct,  PIN_PWM_L, PIN_IN1, PIN_IN2);
    drive_motor_channel(g_cmd.wheel_right_pct, PIN_PWM_R, PIN_IN3, PIN_IN4);

    int servo_angle = (int)roundf(90.0f + g_cmd.camera_pan_deg);
    g_pan_servo.write(constrain(servo_angle, 15, 165));

    return HW_OK;
}

hw_status_t hw_read_telemetry(hw_sensor_telemetry_t *out) {
    if (!out) return HW_ERR_INIT;

    // 1. Pil voltaji (30k/10k bolucu = x4.0)
    float v_mv = (float)analogReadMilliVolts(PIN_VBAT_ADC);
    g_telemetry.battery_voltage_v = (v_mv / 1000.0f) * 4.0f;

    if (g_telemetry.battery_voltage_v < LOW_BATTERY_V) {
        hw_emergency_stop();
    }

    // 2. 3'lu VL53L0X gercek lazer olcumu (bloklamayan)
    for (int i = 0; i < 3; i++) {
        if (!g_tof_ok[i]) {
            g_telemetry.tof_distance_mm[i] = TOF_OUT_OF_RANGE;
            continue;
        }
        if (g_tof[i].isRangeComplete()) {
            uint16_t mm = g_tof[i].readRangeResult();
            if (mm == 0 || mm > TOF_MAX_RANGE_MM) {
                g_telemetry.tof_distance_mm[i] = TOF_OUT_OF_RANGE;
            } else {
                g_telemetry.tof_distance_mm[i] = mm;
            }
        }
    }

    // 3. Acik cevrim uygulanan motor tahrik degerleri (enkoder yok)
    g_telemetry.applied_left_pct  = g_cmd.wheel_left_pct;
    g_telemetry.applied_right_pct = g_cmd.wheel_right_pct;
    g_telemetry.current_pan_deg  = g_cmd.camera_pan_deg;
    g_telemetry.motor_outputs[0] = g_telemetry.applied_left_pct;
    g_telemetry.motor_outputs[1] = g_telemetry.applied_left_pct;
    g_telemetry.motor_outputs[2] = g_telemetry.applied_right_pct;
    g_telemetry.motor_outputs[3] = g_telemetry.applied_right_pct;
    g_telemetry.timestamp_ms     = millis();

    *out = g_telemetry;
    return HW_OK;
}

hw_status_t hw_run_self_check(void) {
    JsonDocument doc;
    bool all_ok = g_tof_ok[0] && g_tof_ok[1] && g_tof_ok[2];
    doc["self_check"] = all_ok ? "PASS" : "TOF_PARTIAL";
    doc["mode"] = "HW_OPEN_LOOP_TOF";

    JsonArray ok = doc["tof_ok"].to<JsonArray>();
    ok.add(g_tof_ok[0] ? 1 : 0);
    ok.add(g_tof_ok[1] ? 1 : 0);
    ok.add(g_tof_ok[2] ? 1 : 0);

    serializeJson(doc, Serial);
    Serial.println();
    return all_ok ? HW_OK : HW_ERR_INIT;
}

// ---------------- UART JSON PARSER & SENDER ----------------

static void handle_incoming_json(const String &line) {
    if (line == "SELF_CHECK") {
        hw_run_self_check();
        return;
    }

    JsonDocument doc;
    if (deserializeJson(doc, line)) return;

    hw_actuator_cmd_t incoming = g_cmd;
    // Komut: {"wheel_l": -100..100, "wheel_r": -100..100, "pan_deg": -75..75, "ovr": 0/1, "al": 0/1, "estop": 0/1}
    if (doc["wheel_l"].is<float>()) incoming.wheel_left_pct  = doc["wheel_l"].as<float>();
    if (doc["wheel_r"].is<float>()) incoming.wheel_right_pct = doc["wheel_r"].as<float>();
    if (doc["pan_deg"].is<float>()) incoming.camera_pan_deg  = doc["pan_deg"].as<float>();
    if (doc["ovr"].is<int>())   incoming.servo_override = doc["ovr"].as<uint8_t>();
    if (doc["al"].is<int>())    incoming.alert_notify   = doc["al"].as<uint8_t>();
    if (doc["estop"].is<int>()) incoming.emergency_stop = doc["estop"].as<uint8_t>();

    hw_apply_command(&incoming);
}

static void send_telemetry_json(const hw_sensor_telemetry_t &t) {
    // Telemetri alan adlari Server (vehicle_link.cpp) ile ayni
    JsonDocument doc;
    doc["wheel_l"] = roundf(t.applied_left_pct * 10.0f) / 10.0f;
    doc["wheel_r"] = roundf(t.applied_right_pct * 10.0f) / 10.0f;

    JsonArray m4 = doc["motors_m4"].to<JsonArray>();
    for (int i = 0; i < 4; i++) m4.add(roundf(t.motor_outputs[i] * 10.0f) / 10.0f);

    doc["pan_deg"] = roundf(t.current_pan_deg * 10.0f) / 10.0f;

    JsonArray tof = doc["tof"].to<JsonArray>();
    for (int i = 0; i < 3; i++) {
        if (t.tof_distance_mm[i] > TOF_MAX_RANGE_MM || t.tof_distance_mm[i] == TOF_OUT_OF_RANGE) {
            tof.add(nullptr);
        } else {
            tof.add(t.tof_distance_mm[i]);
        }
    }

    doc["battery_v"]    = roundf(t.battery_voltage_v * 100.0f) / 100.0f;
    doc["wd"]           = t.watchdog_tripped;
    doc["timestamp_ms"] = t.timestamp_ms;

    serializeJson(doc, Serial);
    Serial.println();
}

// ---------------- SETUP & LOOP ----------------

void setup() {
    Serial.begin(UART_BAUD);
    hw_init();
    hw_run_self_check();
}

void loop() {
    while (Serial.available() > 0) {
        char c = (char)Serial.read();
        if (c == '\n') {
            g_rx_line.trim();
            if (g_rx_line.length() > 0 && g_rx_line.length() <= MAX_RX_LINE_LEN) {
                handle_incoming_json(g_rx_line);
            }
            g_rx_line = "";
        } else if (c != '\r') {
            if (g_rx_line.length() <= MAX_RX_LINE_LEN) {
                g_rx_line += c;
            }
        }
    }

    uint32_t now = millis();

    // Polis cakari + buzzer (al == 1 iken her 150 ms senkron calisir)
    if (g_cmd.alert_notify) {
        if ((now - g_last_strobe_ms) >= 150) {
            g_last_strobe_ms = now;
            g_strobe_state = !g_strobe_state;
            digitalWrite(PIN_ALERT_LED, g_strobe_state ? HIGH : LOW);
            set_buzzer(g_strobe_state);
        }
    } else {
        digitalWrite(PIN_ALERT_LED, LOW);
        set_buzzer(false);
    }

    if ((now - g_last_cmd_ms) > WATCHDOG_TIMEOUT_MS) {
        if (!g_telemetry.watchdog_tripped) {
            g_telemetry.watchdog_tripped = 1;
            hw_emergency_stop();
        }
    }

    if ((now - g_last_telemetry_ms) >= TELEMETRY_PERIOD_MS) {
        g_last_telemetry_ms = now;
        hw_sensor_telemetry_t snap;
        hw_read_telemetry(&snap);
        send_telemetry_json(snap);
    }
}