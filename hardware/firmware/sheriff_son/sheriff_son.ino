#include <Arduino.h>
#include <Wire.h>
#include <ArduinoJson.h>
#include <ESP32Servo.h>
#include <Adafruit_VL53L0X.h>
#include <ctype.h>
#include <math.h>
#include <string.h>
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
constexpr uint32_t UART_BAUD              = 115200;
constexpr uint32_t TELEMETRY_PERIOD_MS    = 33;     // ~30 Hz (server/schemas.h ve 115200 UART uyumlu)
constexpr uint32_t WATCHDOG_TIMEOUT_MS    = 500;    // 500 ms (Pi 4 YOLO jitter toleransi + hizli kesme)
constexpr float    MAX_WHEEL_PCT          = 100.0f; // -100.0 .. +100.0 %
constexpr float    WHEEL_DEADBAND_PCT     = 1.0f;   // |cmd| < 1% -> motor kapali
constexpr float    MIN_PAN_DEG            = -75.0f;
constexpr float    MAX_PAN_DEG            = 75.0f;
constexpr float    LOW_BATTERY_V          = 10.2f;
constexpr float    LOW_BATTERY_HYST_V     = 0.3f;   // 10.5 V uzerinde kilidi otomatik acar
constexpr float    VBAT_EMA_ALPHA         = 0.25f;  // Motor kalkis cokmelerine karsi EMA filtresi
constexpr uint8_t  LOW_BAT_DEBOUNCE_TICKS = 5;      // 5 ardisik dusuk okuma sonrasi kilitlenir
constexpr float    VBAT_DIVIDER_GAIN      = 4.0f;   // 30k / 10k voltaj bolucu
constexpr int      HW_MIN_PWM             = 65;     // Yerde kalkmazsa 80-90 araligina cek
constexpr uint16_t TOF_MAX_RANGE_MM       = 2000;
constexpr uint16_t TOF_OUT_OF_RANGE       = 0xFFFF;
constexpr size_t   MAX_RX_LINE_LEN        = 256;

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

static float    g_vbat_ema_v          = 0.0f;
static uint8_t  g_low_bat_ticks       = 0;
static bool     g_low_battery_latched = false;

static char     g_rx_buf[MAX_RX_LINE_LEN + 1];
static size_t   g_rx_len      = 0;
static bool     g_rx_overflow = false;

static float clampf(float val, float lo, float hi) {
    if (val < lo) return lo;
    if (val > hi) return hi;
    return val;
}

static float read_vbat_avg_v(int samples) {
    if (samples < 1) samples = 1;
    uint32_t sum_mv = 0;
    for (int i = 0; i < samples; i++) {
        sum_mv += analogReadMilliVolts(PIN_VBAT_ADC);
    }
    float avg_mv = (float)sum_mv / (float)samples;
    return (avg_mv / 1000.0f) * VBAT_DIVIDER_GAIN;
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

static void drive_motor_channel(float cmd_pct, int pin_pwm, int pin_in_a, int pin_in_b) {
    float mag = fabsf(cmd_pct);
    if (mag < WHEEL_DEADBAND_PCT) {
        digitalWrite(pin_in_a, LOW);
        digitalWrite(pin_in_b, LOW);
        analogWrite(pin_pwm, 0);
        return;
    }

    if (cmd_pct > 0.0f) {
        digitalWrite(pin_in_a, HIGH);
        digitalWrite(pin_in_b, LOW);
    } else {
        digitalWrite(pin_in_a, LOW);
        digitalWrite(pin_in_b, HIGH);
    }

    int pwm = HW_MIN_PWM + (int)lroundf((mag / MAX_WHEEL_PCT) * (float)(255 - HW_MIN_PWM));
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

static bool read_json_float_alias(const JsonDocument &doc, const char *primary, const char *alias, float &out) {
    if (doc[primary].is<float>()) {
        out = doc[primary].as<float>();
        return true;
    }
    if (alias != nullptr && doc[alias].is<float>()) {
        out = doc[alias].as<float>();
        return true;
    }
    return false;
}

static bool read_json_flag(const JsonDocument &doc, const char *key, uint8_t &out) {
    if (doc[key].is<bool>()) {
        out = doc[key].as<bool>() ? 1 : 0;
        return true;
    }
    if (doc[key].is<int>()) {
        out = (doc[key].as<int>() != 0) ? 1 : 0;
        return true;
    }
    return false;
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
    g_last_telemetry_ms = g_last_cmd_ms;

    // Ilk komut gelmeden once pil voltajini ornekle (boot 0V false lockout duzeltmesi)
    g_vbat_ema_v = read_vbat_avg_v(8);
    g_telemetry.battery_voltage_v = g_vbat_ema_v;
    if (g_vbat_ema_v < LOW_BATTERY_V) {
        g_low_bat_ticks = LOW_BAT_DEBOUNCE_TICKS;
        g_low_battery_latched = true;
    } else {
        g_low_bat_ticks = 0;
        g_low_battery_latched = false;
    }

    hw_emergency_stop();
    g_cmd.emergency_stop = 0;

    bool tof_ready = init_tof_sensors();
    return tof_ready ? HW_OK : HW_ERR_INIT;
}

void hw_emergency_stop(void) {
    g_cmd.target_wheel_l_pct = 0.0f;
    g_cmd.target_wheel_r_pct = 0.0f;
    g_cmd.alert_notify       = 0;
    g_cmd.emergency_stop     = 1;

    drive_motor_channel(0.0f, PIN_PWM_L, PIN_IN1, PIN_IN2);
    drive_motor_channel(0.0f, PIN_PWM_R, PIN_IN3, PIN_IN4);

    g_strobe_state = false;
    digitalWrite(PIN_ALERT_LED, LOW);
    set_buzzer(false);
}

hw_status_t hw_apply_command(const hw_actuator_cmd_t *cmd) {
    if (!cmd) return HW_ERR_INIT;

    uint32_t now = millis();

    if (cmd->emergency_stop) {
        g_last_cmd_ms = now;
        g_telemetry.watchdog_tripped = 0;
        hw_emergency_stop();
        return HW_OK;
    }

    if (g_low_battery_latched) {
        g_last_cmd_ms = now;
        g_telemetry.watchdog_tripped = 0;
        hw_emergency_stop();
        return HW_ERR_LOW_BATTERY;
    }

    g_telemetry.watchdog_tripped = 0;

    g_cmd.target_wheel_l_pct = clampf(cmd->target_wheel_l_pct, -MAX_WHEEL_PCT, MAX_WHEEL_PCT);
    g_cmd.target_wheel_r_pct = clampf(cmd->target_wheel_r_pct, -MAX_WHEEL_PCT, MAX_WHEEL_PCT);
    g_cmd.camera_pan_deg     = clampf(cmd->camera_pan_deg, MIN_PAN_DEG, MAX_PAN_DEG);
    g_cmd.servo_override     = cmd->servo_override;
    g_cmd.alert_notify       = cmd->alert_notify;
    g_cmd.emergency_stop     = 0;
    g_cmd.timestamp_ms       = now;
    g_last_cmd_ms            = now;

    drive_motor_channel(g_cmd.target_wheel_l_pct, PIN_PWM_L, PIN_IN1, PIN_IN2);
    drive_motor_channel(g_cmd.target_wheel_r_pct, PIN_PWM_R, PIN_IN3, PIN_IN4);

    int servo_angle = (int)lroundf(90.0f + g_cmd.camera_pan_deg);
    g_pan_servo.write(constrain(servo_angle, 15, 165));

    return HW_OK;
}

hw_status_t hw_read_telemetry(hw_sensor_telemetry_t *out) {
    if (!out) return HW_ERR_INIT;

    // 1. Pil voltaji (EMA + 5 tick debounce + 0.3V histerezis)
    float raw_v = read_vbat_avg_v(4);
    g_vbat_ema_v = (VBAT_EMA_ALPHA * raw_v) + ((1.0f - VBAT_EMA_ALPHA) * g_vbat_ema_v);
    g_telemetry.battery_voltage_v = g_vbat_ema_v;

    if (!g_low_battery_latched) {
        if (g_vbat_ema_v < LOW_BATTERY_V) {
            if (g_low_bat_ticks < LOW_BAT_DEBOUNCE_TICKS) {
                g_low_bat_ticks++;
            }
            if (g_low_bat_ticks >= LOW_BAT_DEBOUNCE_TICKS) {
                g_low_battery_latched = true;
                hw_emergency_stop();
            }
        } else {
            g_low_bat_ticks = 0;
        }
    } else {
        if (g_vbat_ema_v >= (LOW_BATTERY_V + LOW_BATTERY_HYST_V)) {
            g_low_battery_latched = false;
            g_low_bat_ticks = 0;
        } else {
            hw_emergency_stop();
        }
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

    // 3. Acik cevrim uygulanan motor tahrik degerleri (% cinsinden, enkoder yok)
    g_telemetry.applied_wheel_l_pct  = (fabsf(g_cmd.target_wheel_l_pct) < WHEEL_DEADBAND_PCT) ? 0.0f : g_cmd.target_wheel_l_pct;
    g_telemetry.applied_wheel_r_pct  = (fabsf(g_cmd.target_wheel_r_pct) < WHEEL_DEADBAND_PCT) ? 0.0f : g_cmd.target_wheel_r_pct;
    g_telemetry.current_pan_deg      = g_cmd.camera_pan_deg;
    g_telemetry.motor_outputs_pct[0] = g_telemetry.applied_wheel_l_pct;
    g_telemetry.motor_outputs_pct[1] = g_telemetry.applied_wheel_l_pct;
    g_telemetry.motor_outputs_pct[2] = g_telemetry.applied_wheel_r_pct;
    g_telemetry.motor_outputs_pct[3] = g_telemetry.applied_wheel_r_pct;
    g_telemetry.timestamp_ms         = millis();

    *out = g_telemetry;
    return HW_OK;
}

hw_status_t hw_run_self_check(void) {
    JsonDocument doc;
    bool all_ok = g_tof_ok[0] && g_tof_ok[1] && g_tof_ok[2];
    doc["self_check"] = all_ok ? "PASS" : "TOF_PARTIAL";
    doc["mode"]       = "HW_OPEN_LOOP_TOF";
    doc["unit"]       = "pct";
    doc["max_wheel"]  = 100;
    doc["tel_ms"]     = TELEMETRY_PERIOD_MS;
    doc["wd_ms"]      = WATCHDOG_TIMEOUT_MS;

    JsonArray ok = doc["tof_ok"].to<JsonArray>();
    ok.add(g_tof_ok[0] ? 1 : 0);
    ok.add(g_tof_ok[1] ? 1 : 0);
    ok.add(g_tof_ok[2] ? 1 : 0);

    serializeJson(doc, Serial);
    Serial.println();
    return all_ok ? HW_OK : HW_ERR_INIT;
}

// ---------------- UART JSON PARSER & SENDER ----------------

static void handle_incoming_json(const char *line) {
    if (strcmp(line, "SELF_CHECK") == 0) {
        hw_run_self_check();
        return;
    }

    JsonDocument doc;
    if (deserializeJson(doc, line) != DeserializationError::Ok) {
        return;
    }

    hw_actuator_cmd_t incoming = g_cmd;
    incoming.emergency_stop = 0;

    read_json_float_alias(doc, "vl", "wheel_l", incoming.target_wheel_l_pct);
    read_json_float_alias(doc, "vr", "wheel_r", incoming.target_wheel_r_pct);
    read_json_float_alias(doc, "pan", "pan_deg", incoming.camera_pan_deg);
    read_json_flag(doc, "ovr", incoming.servo_override);
    read_json_flag(doc, "al", incoming.alert_notify);
    read_json_flag(doc, "estop", incoming.emergency_stop);

    hw_apply_command(&incoming);
}

static void send_telemetry_json(const hw_sensor_telemetry_t &t) {
    JsonDocument doc;
    doc["vl"] = roundf(t.applied_wheel_l_pct * 10.0f) / 10.0f;
    doc["vr"] = roundf(t.applied_wheel_r_pct * 10.0f) / 10.0f;

    JsonArray m4 = doc["m4"].to<JsonArray>();
    for (int i = 0; i < 4; i++) {
        m4.add(roundf(t.motor_outputs_pct[i] * 10.0f) / 10.0f);
    }

    doc["pan"] = roundf(t.current_pan_deg * 10.0f) / 10.0f;

    JsonArray tof = doc["tof"].to<JsonArray>();
    for (int i = 0; i < 3; i++) {
        if (t.tof_distance_mm[i] > TOF_MAX_RANGE_MM || t.tof_distance_mm[i] == TOF_OUT_OF_RANGE) {
            tof.add(nullptr);
        } else {
            tof.add(t.tof_distance_mm[i]);
        }
    }

    doc["vbat"] = roundf(t.battery_voltage_v * 100.0f) / 100.0f;
    doc["wd"]   = t.watchdog_tripped;
    doc["ts"]   = t.timestamp_ms;

    serializeJson(doc, Serial);
    Serial.println();
}

static void process_rx_line(void) {
    g_rx_buf[g_rx_len] = '\0';

    char *start = g_rx_buf;
    while (*start != '\0' && isspace((unsigned char)*start)) {
        start++;
    }

    size_t len = strlen(start);
    while (len > 0 && isspace((unsigned char)start[len - 1])) {
        start[--len] = '\0';
    }

    if (len > 0) {
        handle_incoming_json(start);
    }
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
            if (!g_rx_overflow && g_rx_len > 0) {
                process_rx_line();
            }
            g_rx_len = 0;
            g_rx_overflow = false;
        } else if (c != '\r') {
            if (!g_rx_overflow) {
                if (g_rx_len < MAX_RX_LINE_LEN) {
                    g_rx_buf[g_rx_len++] = c;
                } else {
                    g_rx_overflow = true;
                }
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
        if (g_strobe_state) {
            g_strobe_state = false;
        }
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
