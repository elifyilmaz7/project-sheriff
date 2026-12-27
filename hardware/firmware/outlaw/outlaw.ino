#include <Arduino.h>
#include <WiFi.h>
#include <WiFiUdp.h>
#include <ESPmDNS.h>
#include <Preferences.h>
#include <ArduinoJson.h>
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

// Opsiyonel ilk-kurulum fallback (zorunlu degil; NVS onceliklidir)
#if __has_include("secrets.h")
  #include "secrets.h"
  #define OUTLAW_HAS_SECRETS 1
#else
  #define OUTLAW_HAS_SECRETS 0
#endif

// ---------------- AG & AP SABITLERI ----------------
constexpr uint16_t UDP_PORT              = 8888;
constexpr uint16_t HTTP_PORT             = 80;
constexpr char     AP_SSID[]             = "OUTLAW-SETUP";
constexpr char     AP_PASS[]             = "outlaw1234";
constexpr uint32_t STA_CONNECT_TIMEOUT   = 10000; // 10 s
constexpr uint32_t STA_DROP_FALLBACK_MS  = 15000; // 15 s
constexpr uint32_t WIFI_ACTION_DELAY_MS  = 400;   // ACK teslimi icin kisa gecikme
constexpr uint32_t RSSI_CACHE_PERIOD_MS     = 500;
constexpr uint32_t HTTP_CLIENT_BUDGET_MS    = 50;
constexpr uint32_t HTTP_POST_BODY_BUDGET_MS = 100;

// ---------------- L298N PINLERI ----------------
constexpr int PIN_ENA = 25;
constexpr int PIN_IN1 = 26;
constexpr int PIN_IN2 = 27;
constexpr int PIN_ENB = 32;
constexpr int PIN_IN3 = 33;
constexpr int PIN_IN4 = 14;

// ---------------- SURUS SABITLERI ----------------
constexpr uint32_t WATCHDOG_TIMEOUT_MS     = 600;
constexpr int      DEADBAND_PWM            = 25;
constexpr uint32_t RAMP_PERIOD_MS          = 15;
constexpr bool     INVERT_STEER            = true; // Aracin sag/sol ters baglantisi icin
constexpr int      MAX_UDP_PACKETS_PER_LOOP = 32;

// ---------------- CANLI AYARLANABILIR PARAMETRELER ----------------
static int   g_max_pwm       = 210;   // 80..255
static int   g_ramp_step_pwm = 25;    // 5..100
static float g_steer_pivot   = 0.65f; // 0.20..1.50
static float g_steer_drive   = 1.00f; // 0.20..1.50
static float g_left_trim     = 1.00f; // 0.70..1.00
static float g_right_trim    = 1.00f; // 0.70..1.00

// NVS flash asinimini onlemek icin son kaydedilen tuning kopyasi
static int   g_saved_max_pwm       = 210;
static int   g_saved_ramp_step_pwm = 25;
static float g_saved_steer_pivot   = 0.65f;
static float g_saved_steer_drive   = 1.00f;
static float g_saved_left_trim     = 1.00f;
static float g_saved_right_trim    = 1.00f;

// ---------------- NVS & WI-FI DURUMU ----------------
enum WifiAction : uint8_t {
    WIFI_ACT_NONE = 0,
    WIFI_ACT_RECONNECT_STA,
    WIFI_ACT_SWITCH_AP
};

static Preferences prefs;
static WiFiUDP     udp;
static WiFiServer  http_server(HTTP_PORT);

static char       g_wifi_ssid[65] = "";
static char       g_wifi_pass[65] = "";
static bool       g_ap_mode       = false;
static bool       g_mdns_started  = false;
static long       g_cached_rssi   = 0;
static uint32_t   g_last_rssi_ms  = 0;
static uint32_t   g_sta_lost_ms   = 0;

static WifiAction g_pending_wifi_action = WIFI_ACT_NONE;
static uint32_t   g_wifi_action_at_ms   = 0;

// ---------------- MOTOR & PROTOKOL DURUMU ----------------
static char     rx_buf[256];
static char     tx_buf[320];
static char     ser_buf[160];
static size_t   ser_len      = 0;
static bool     ser_overflow = false;

static uint32_t g_last_pkt_ms     = 0;
static uint32_t g_last_ramp_ms    = 0;
static bool     g_stopped         = true;
static bool     g_wd_tripped      = false;
static bool     g_estop_active    = false;

static uint32_t  g_last_drive_seq  = 0;
static bool      g_has_drive_seq   = false;
static IPAddress g_last_drive_ip;
static uint16_t  g_last_drive_port = 0;

static int      g_target_l        = 0;
static int      g_target_r        = 0;
static int      g_current_l       = 0;
static int      g_current_r       = 0;
static int      g_applied_l       = 0;
static int      g_applied_r       = 0;
static bool     g_outputs_ready   = false;

// ---------------- YARDIMCILAR ----------------

static float clampf(float v, float lo, float hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

static void copy_cstr(char *dst, size_t dst_size, const char *src) {
    if (dst_size == 0) return;
    if (!src) {
        dst[0] = '\0';
        return;
    }
    strncpy(dst, src, dst_size - 1);
    dst[dst_size - 1] = '\0';
}

static int hex_val(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static void url_decode(const char *src, char *dst, size_t dst_size) {
    if (dst_size == 0) return;
    size_t di = 0;
    for (size_t si = 0; src[si] != '\0' && di + 1 < dst_size; si++) {
        if (src[si] == '+') {
            dst[di++] = ' ';
        } else if (src[si] == '%' && src[si + 1] != '\0' && src[si + 2] != '\0') {
            int hi = hex_val(src[si + 1]);
            int lo = hex_val(src[si + 2]);
            if (hi >= 0 && lo >= 0) {
                dst[di++] = (char)((hi << 4) | lo);
                si += 2;
            } else {
                dst[di++] = src[si];
            }
        } else {
            dst[di++] = src[si];
        }
    }
    dst[di] = '\0';
}

static void html_escape(const char *src, char *dst, size_t dst_size) {
    if (dst_size == 0) return;
    size_t di = 0;
    for (size_t si = 0; src[si] != '\0' && di + 1 < dst_size; si++) {
        const char *rep = nullptr;
        switch (src[si]) {
            case '&': rep = "&amp;"; break;
            case '<': rep = "&lt;"; break;
            case '>': rep = "&gt;"; break;
            case '"': rep = "&quot;"; break;
            case '\'': rep = "&#39;"; break;
            default: break;
        }
        if (rep) {
            size_t rlen = strlen(rep);
            if (di + rlen >= dst_size) break;
            memcpy(dst + di, rep, rlen);
            di += rlen;
        } else {
            dst[di++] = src[si];
        }
    }
    dst[di] = '\0';
}

static void url_encode(const char *src, char *dst, size_t dst_size) {
    static const char kHexDigits[] = "0123456789ABCDEF";
    if (dst_size == 0) return;
    size_t di = 0;
    for (size_t si = 0; src[si] != '\0' && di + 1 < dst_size; si++) {
        unsigned char c = (unsigned char)src[si];
        if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
            dst[di++] = (char)c;
        } else {
            if (di + 3 >= dst_size) break;
            dst[di++] = '%';
            dst[di++] = kHexDigits[(c >> 4) & 0x0F];
            dst[di++] = kHexDigits[c & 0x0F];
        }
    }
    dst[di] = '\0';
}

static bool extract_form_param(const char *query, const char *key, char *out, size_t out_size) {
    if (!query || !key || !out || out_size == 0) return false;
    out[0] = '\0';
    size_t klen = strlen(key);
    const char *p = query;

    while (*p != '\0') {
        const char *amp = strchr(p, '&');
        size_t seg_len = amp ? (size_t)(amp - p) : strlen(p);
        if (seg_len > klen && strncmp(p, key, klen) == 0 && p[klen] == '=') {
            char raw[256];
            size_t vlen = seg_len - (klen + 1);
            if (vlen >= sizeof(raw)) vlen = sizeof(raw) - 1;
            memcpy(raw, p + klen + 1, vlen);
            raw[vlen] = '\0';
            url_decode(raw, out, out_size);
            return true;
        }
        if (!amp) break;
        p = amp + 1;
    }
    return false;
}

static void get_current_ip_str(char *buf, size_t buf_size) {
    IPAddress ip = g_ap_mode ? WiFi.softAPIP() : WiFi.localIP();
    snprintf(buf, buf_size, "%u.%u.%u.%u",
             (unsigned)ip[0], (unsigned)ip[1], (unsigned)ip[2], (unsigned)ip[3]);
}

static const char *get_current_ssid(void) {
    return g_ap_mode ? AP_SSID : g_wifi_ssid;
}

static const char *get_mode_str(void) {
    return g_ap_mode ? "AP" : "STA";
}

// ---------------- MOTOR KONTROLU ----------------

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

static void stop_all_motors(void) {
    g_target_l      = 0;
    g_target_r      = 0;
    g_current_l     = 0;
    g_current_r     = 0;
    g_applied_l     = 0;
    g_applied_r     = 0;
    g_outputs_ready = true;
    drive_channel(0, PIN_ENA, PIN_IN1, PIN_IN2);
    drive_channel(0, PIN_ENB, PIN_IN3, PIN_IN4);
    g_stopped = true;
}

static int step_towards(int current, int target, int max_step) {
    if (target > current) return min(current + max_step, target);
    if (target < current) return max(current - max_step, target);
    return current;
}

// ---------------- NVS (PREFERENCES) ----------------

static void load_config_from_nvs(void) {
    if (prefs.begin("outlaw", false)) {
        prefs.getString("ssid", g_wifi_ssid, sizeof(g_wifi_ssid));
        prefs.getString("pass", g_wifi_pass, sizeof(g_wifi_pass));

        g_max_pwm       = constrain(prefs.getInt("max_pwm", 210), 80, 255);
        g_ramp_step_pwm = constrain(prefs.getInt("ramp", 25), 5, 100);
        g_steer_pivot   = clampf(prefs.getFloat("pivot", 0.65f), 0.20f, 1.50f);
        g_steer_drive   = clampf(prefs.getFloat("drive", 1.00f), 0.20f, 1.50f);
        g_left_trim     = clampf(prefs.getFloat("l_trim", 1.00f), 0.70f, 1.00f);
        g_right_trim    = clampf(prefs.getFloat("r_trim", 1.00f), 0.70f, 1.00f);
        prefs.end();
    }

    g_saved_max_pwm       = g_max_pwm;
    g_saved_ramp_step_pwm = g_ramp_step_pwm;
    g_saved_steer_pivot   = g_steer_pivot;
    g_saved_steer_drive   = g_steer_drive;
    g_saved_left_trim     = g_left_trim;
    g_saved_right_trim    = g_right_trim;

#if OUTLAW_HAS_SECRETS
    if (g_wifi_ssid[0] == '\0' && WIFI_SSID != nullptr && WIFI_SSID[0] != '\0' &&
        strcmp(WIFI_SSID, "WIFI_ADINIZ") != 0) {
        copy_cstr(g_wifi_ssid, sizeof(g_wifi_ssid), WIFI_SSID);
        copy_cstr(g_wifi_pass, sizeof(g_wifi_pass), WIFI_PASS);
    }
#endif
}

static void save_wifi_creds_to_nvs(const char *ssid, const char *pass) {
    copy_cstr(g_wifi_ssid, sizeof(g_wifi_ssid), ssid);
    copy_cstr(g_wifi_pass, sizeof(g_wifi_pass), pass);

    if (prefs.begin("outlaw", false)) {
        prefs.putString("ssid", g_wifi_ssid);
        prefs.putString("pass", g_wifi_pass);
        prefs.end();
    }
}

static void clear_wifi_creds_in_nvs(void) {
    g_wifi_ssid[0] = '\0';
    g_wifi_pass[0] = '\0';

    if (prefs.begin("outlaw", false)) {
        prefs.remove("ssid");
        prefs.remove("pass");
        prefs.end();
    }
}

static void save_tuning_if_changed(void) {
    bool changed =
        (g_max_pwm != g_saved_max_pwm) ||
        (g_ramp_step_pwm != g_saved_ramp_step_pwm) ||
        (fabsf(g_steer_pivot - g_saved_steer_pivot) > 0.0005f) ||
        (fabsf(g_steer_drive - g_saved_steer_drive) > 0.0005f) ||
        (fabsf(g_left_trim - g_saved_left_trim) > 0.0005f) ||
        (fabsf(g_right_trim - g_saved_right_trim) > 0.0005f);

    if (!changed) return;

    if (prefs.begin("outlaw", false)) {
        if (g_max_pwm != g_saved_max_pwm) {
            prefs.putInt("max_pwm", g_max_pwm);
            g_saved_max_pwm = g_max_pwm;
        }
        if (g_ramp_step_pwm != g_saved_ramp_step_pwm) {
            prefs.putInt("ramp", g_ramp_step_pwm);
            g_saved_ramp_step_pwm = g_ramp_step_pwm;
        }
        if (fabsf(g_steer_pivot - g_saved_steer_pivot) > 0.0005f) {
            prefs.putFloat("pivot", g_steer_pivot);
            g_saved_steer_pivot = g_steer_pivot;
        }
        if (fabsf(g_steer_drive - g_saved_steer_drive) > 0.0005f) {
            prefs.putFloat("drive", g_steer_drive);
            g_saved_steer_drive = g_steer_drive;
        }
        if (fabsf(g_left_trim - g_saved_left_trim) > 0.0005f) {
            prefs.putFloat("l_trim", g_left_trim);
            g_saved_left_trim = g_left_trim;
        }
        if (fabsf(g_right_trim - g_saved_right_trim) > 0.0005f) {
            prefs.putFloat("r_trim", g_right_trim);
            g_saved_right_trim = g_right_trim;
        }
        prefs.end();
    }
}

// ---------------- WI-FI MOD YONETIMI ----------------

static void start_network_services(void) {
    udp.stop();
    udp.begin(UDP_PORT);
    http_server.begin();
    if (g_mdns_started) {
        MDNS.end();
        g_mdns_started = false;
    }
    if (MDNS.begin("outlaw")) {
        g_mdns_started = true;
        Serial.println("[OUTLAW] mDNS aktif: outlaw.local");
    }
}

static void start_ap_mode(void) {
    stop_all_motors();
    g_has_drive_seq   = false;
    g_last_drive_seq  = 0;
    g_last_drive_port = 0;

    WiFi.setAutoReconnect(false);
    WiFi.disconnect(false, false);
    WiFi.mode(WIFI_AP_STA);
    WiFi.setSleep(false);
    WiFi.softAP(AP_SSID, AP_PASS);
    WiFi.setSleep(false);

    g_ap_mode     = true;
    g_cached_rssi = 0;
    g_sta_lost_ms = 0;

    start_network_services();

    char ip_str[20];
    get_current_ip_str(ip_str, sizeof(ip_str));
    Serial.printf("[OUTLAW] AP mode active: %s / %s @ %s (UDP:%u HTTP:%u)\n",
                  AP_SSID, AP_PASS, ip_str, (unsigned)UDP_PORT, (unsigned)HTTP_PORT);
}

static bool start_sta_mode(void) {
    stop_all_motors();
    g_has_drive_seq   = false;
    g_last_drive_seq  = 0;
    g_last_drive_port = 0;

    if (g_wifi_ssid[0] == '\0') {
        return false;
    }

    Serial.printf("[OUTLAW] STA baglaniyor: %s ", g_wifi_ssid);
    if (g_ap_mode) {
        WiFi.softAPdisconnect(true);
    }
    WiFi.mode(WIFI_STA);
    WiFi.setSleep(false);
    WiFi.setAutoReconnect(true);
    WiFi.begin(g_wifi_ssid, g_wifi_pass[0] != '\0' ? g_wifi_pass : nullptr);

    uint32_t start_ms = millis();
    uint32_t last_dot_ms = start_ms;
    while (WiFi.status() != WL_CONNECTED && (millis() - start_ms) < STA_CONNECT_TIMEOUT) {
        delay(100);
        if ((millis() - last_dot_ms) >= 500) {
            last_dot_ms = millis();
            Serial.print(".");
        }
    }
    Serial.println();

    if (WiFi.status() == WL_CONNECTED) {
        WiFi.setSleep(false);
        g_ap_mode     = false;
        g_sta_lost_ms = 0;
        g_cached_rssi = (long)WiFi.RSSI();
        g_last_rssi_ms = millis();

        start_network_services();

        char ip_str[20];
        get_current_ip_str(ip_str, sizeof(ip_str));
        Serial.printf("[OUTLAW] STA aktif | SSID: %s | IP: %s | RSSI: %ld dBm | UDP:%u HTTP:%u\n",
                      g_wifi_ssid, ip_str, g_cached_rssi, (unsigned)UDP_PORT, (unsigned)HTTP_PORT);
        return true;
    }

    Serial.println("[OUTLAW] STA baglanti zaman asimi -> AP moduna geciliyor.");
    return false;
}

static void schedule_wifi_action(WifiAction act) {
    stop_all_motors();
    g_pending_wifi_action = act;
    g_wifi_action_at_ms   = millis() + WIFI_ACTION_DELAY_MS;
}

// ---------------- UDP CEVAPLARI ----------------

static void send_udp_bytes(const IPAddress &ip, uint16_t port, const char *data, size_t len) {
    if (len == 0) return;
    udp.beginPacket(ip, port);
    udp.write((const uint8_t *)data, len);
    udp.endPacket();
}

static void send_status_reply(const IPAddress &ip, uint16_t port, uint32_t seq) {
    int n = snprintf(
        tx_buf, sizeof(tx_buf),
        "{\"l\":%d,\"r\":%d,\"tl\":%d,\"tr\":%d,\"rssi\":%ld,\"wd\":%d,\"mode\":\"%s\",\"seq\":%lu}",
        g_current_l, g_current_r, g_target_l, g_target_r, g_cached_rssi,
        g_wd_tripped ? 1 : 0, get_mode_str(), (unsigned long)seq
    );
    if (n > 0) {
        size_t len = (size_t)n < sizeof(tx_buf) ? (size_t)n : (sizeof(tx_buf) - 1);
        send_udp_bytes(ip, port, tx_buf, len);
    }
}

static void send_pong_reply(const IPAddress &ip, uint16_t port, uint32_t seq) {
    char ip_str[20];
    get_current_ip_str(ip_str, sizeof(ip_str));

    JsonDocument doc;
    doc["type"]    = "pong";
    doc["name"]    = "OUTLAW";
    doc["mode"]    = get_mode_str();
    doc["ip"]      = ip_str;
    doc["ssid"]    = get_current_ssid();
    doc["port"]    = UDP_PORT;
    doc["max_pwm"] = g_max_pwm;
    doc["ramp"]    = g_ramp_step_pwm;
    doc["pivot"]   = roundf(g_steer_pivot * 100.0f) / 100.0f;
    doc["drive"]   = roundf(g_steer_drive * 100.0f) / 100.0f;
    doc["l_trim"]  = roundf(g_left_trim * 100.0f) / 100.0f;
    doc["r_trim"]  = roundf(g_right_trim * 100.0f) / 100.0f;
    doc["seq"]     = seq;

    size_t n = serializeJson(doc, tx_buf, sizeof(tx_buf));
    send_udp_bytes(ip, port, tx_buf, n);
}

static void send_wifi_ack(const IPAddress &ip, uint16_t port, bool ok, const char *ssid, const char *mode, uint32_t seq) {
    JsonDocument doc;
    doc["type"] = "wifi_ack";
    doc["ok"]   = ok ? 1 : 0;
    if (ssid != nullptr) doc["ssid"] = ssid;
    if (mode != nullptr) doc["mode"] = mode;
    doc["seq"]  = seq;

    size_t n = serializeJson(doc, tx_buf, sizeof(tx_buf));
    send_udp_bytes(ip, port, tx_buf, n);
}

static void process_udp_packets(void) {
    bool      has_drive       = false;
    int       latest_throttle = 0;
    int       latest_steer    = 0;
    int       latest_estop    = 0;
    uint32_t  latest_seq      = 0;
    IPAddress latest_ip;
    uint16_t  latest_port     = 0;

    int pkt_count = 0;
    int pkt_size  = 0;

    while (pkt_count < MAX_UDP_PACKETS_PER_LOOP && (pkt_size = udp.parsePacket()) > 0) {
        pkt_count++;
        IPAddress remote_ip   = udp.remoteIP();
        uint16_t  remote_port = udp.remotePort();

        int len = udp.read(rx_buf, sizeof(rx_buf) - 1);
        if (len <= 0) continue;
        rx_buf[len] = '\0';

        JsonDocument doc;
        if (deserializeJson(doc, rx_buf) != DeserializationError::Ok) {
            continue;
        }

        uint32_t    seq  = doc["seq"] | 0U;
        const char *type = doc["type"] | "drive";

        if (strcmp(type, "ping") == 0) {
            send_pong_reply(remote_ip, remote_port, seq);
        } else if (strcmp(type, "tune") == 0) {
            if (doc["max_pwm"].is<int>())  g_max_pwm       = constrain(doc["max_pwm"].as<int>(), 80, 255);
            if (doc["ramp"].is<int>())     g_ramp_step_pwm = constrain(doc["ramp"].as<int>(), 5, 100);
            if (doc["pivot"].is<float>())  g_steer_pivot   = clampf(doc["pivot"].as<float>(), 0.20f, 1.50f);
            if (doc["drive"].is<float>())  g_steer_drive   = clampf(doc["drive"].as<float>(), 0.20f, 1.50f);
            if (doc["l_trim"].is<float>()) g_left_trim     = clampf(doc["l_trim"].as<float>(), 0.70f, 1.00f);
            if (doc["r_trim"].is<float>()) g_right_trim    = clampf(doc["r_trim"].as<float>(), 0.70f, 1.00f);
            save_tuning_if_changed();
            send_status_reply(remote_ip, remote_port, seq);
        } else if (strcmp(type, "wifi") == 0) {
            const char *new_ssid = doc["ssid"] | "";
            const char *new_pass = doc["pass"] | "";
            if (new_ssid[0] != '\0') {
                save_wifi_creds_to_nvs(new_ssid, new_pass);
                send_wifi_ack(remote_ip, remote_port, true, g_wifi_ssid, nullptr, seq);
                schedule_wifi_action(WIFI_ACT_RECONNECT_STA);
            } else {
                send_wifi_ack(remote_ip, remote_port, false, "", nullptr, seq);
            }
        } else if (strcmp(type, "wifi_ap") == 0) {
            send_wifi_ack(remote_ip, remote_port, true, nullptr, "AP", seq);
            schedule_wifi_action(WIFI_ACT_SWITCH_AP);
        } else {
            // "drive" paketi: once estop oku (estop == 1 ASLA dusurulmez)
            int estop = doc["estop"].is<bool>() ? (doc["estop"].as<bool>() ? 1 : 0) : (doc["estop"] | 0);

            // Istemci degisti / yeniden basladi veya watchdog zaman asimi olduysa seq takibini sifirla
            if (remote_ip != g_last_drive_ip || remote_port != g_last_drive_port ||
                g_wd_tripped || (millis() - g_last_pkt_ms) > WATCHDOG_TIMEOUT_MS) {
                g_has_drive_seq = false;
            }

            if (estop != 1 && seq > 0 && g_has_drive_seq && seq != 1) {
                int32_t diff = (int32_t)(seq - g_last_drive_seq);
                if (diff < 0 && diff > -1000) {
                    continue;
                }
            }

            g_last_drive_ip   = remote_ip;
            g_last_drive_port = remote_port;
            if (seq > 0 && (!g_has_drive_seq || seq == 1 || (int32_t)(seq - g_last_drive_seq) >= 0)) {
                g_last_drive_seq = seq;
                g_has_drive_seq  = true;
            }

            has_drive       = true;
            latest_throttle = doc["throttle"] | 0;
            latest_steer    = doc["steer"]    | 0;
            latest_estop    = estop;
            latest_seq      = seq;
            latest_ip       = remote_ip;
            latest_port     = remote_port;
        }
    }

    if (has_drive) {
        g_last_pkt_ms = millis();
        g_wd_tripped  = false;

        if (latest_estop == 1) {
            g_estop_active = true;
            stop_all_motors();
        } else {
            g_estop_active = false;
            int steer = INVERT_STEER ? -latest_steer : latest_steer;
            float max_scale = (float)g_max_pwm / 255.0f;
            int base_t = (int)lroundf((float)constrain(latest_throttle, -255, 255) * max_scale);
            int base_s = (int)lroundf((float)constrain(steer, -255, 255) * max_scale);
            float s_scale = (abs(base_t) < 20) ? g_steer_pivot : g_steer_drive;
            int scaled_steer = (int)lroundf((float)base_s * s_scale);

            int raw_l = constrain(base_t + scaled_steer, -g_max_pwm, g_max_pwm);
            int raw_r = constrain(base_t - scaled_steer, -g_max_pwm, g_max_pwm);

            g_target_l = constrain((int)lroundf((float)raw_l * g_left_trim),  -g_max_pwm, g_max_pwm);
            g_target_r = constrain((int)lroundf((float)raw_r * g_right_trim), -g_max_pwm, g_max_pwm);
            g_stopped  = false;
        }

        send_status_reply(latest_ip, latest_port, latest_seq);
    }
}

// ---------------- HAFIF RAW HTTP WI-FI PORTALI ----------------

static const char HTTP_HTML_HEAD[] =
    "HTTP/1.1 200 OK\r\n"
    "Content-Type: text/html; charset=utf-8\r\n"
    "Connection: close\r\n\r\n"
    "<!doctype html><html><head><meta charset='utf-8'>"
    "<meta name='viewport' content='width=device-width,initial-scale=1'>"
    "<title>OUTLAW Wi-Fi</title>"
    "<style>"
    "body{margin:0;padding:20px;background:#111418;color:#e6edf3;font:14px/1.45 system-ui,sans-serif}"
    ".c{max-width:420px;margin:0 auto;background:#1b2028;border:1px solid #2d3440;border-radius:10px;padding:18px}"
    "h1{margin:0 0 12px;font-size:18px;letter-spacing:.5px;color:#58a6ff}"
    ".kv{display:grid;grid-template-columns:92px 1fr;gap:4px 8px;margin-bottom:14px;font-size:13px;color:#9da7b3}"
    ".kv b{color:#e6edf3;font-weight:600}"
    "label{display:block;margin:10px 0 4px;font-size:12px;color:#9da7b3}"
    "input{width:100%;box-sizing:border-box;padding:9px 10px;border:1px solid #343d4b;border-radius:6px;background:#0d1117;color:#e6edf3}"
    ".row{display:flex;gap:8px;margin-top:14px;flex-wrap:wrap}"
    "button,a.btn{flex:1;text-align:center;text-decoration:none;padding:9px 12px;border-radius:6px;border:1px solid #343d4b;background:#238636;color:#fff;font-weight:600;cursor:pointer;font-size:13px}"
    "a.btn{background:#262d38;color:#e6edf3}a.btn.warn{background:#5a2525;border-color:#7d3333}"
    ".net{display:flex;justify-content:space-between;padding:8px 10px;margin:6px 0;background:#12161d;border:1px solid #2d3440;border-radius:6px;color:#e6edf3;text-decoration:none}"
    ".net:hover{border-color:#58a6ff}"
    "</style></head><body><div class='c'><h1>OUTLAW Wi-Fi Setup</h1>";

static const char HTTP_HTML_FOOT[] = "</div></body></html>";

static void send_http_index(WiFiClient &client, const char *prefill_ssid) {
    char ip_str[20];
    char esc_cur_ssid[160];
    char esc_form_ssid[160];
    get_current_ip_str(ip_str, sizeof(ip_str));
    html_escape(get_current_ssid(), esc_cur_ssid, sizeof(esc_cur_ssid));
    const char *form_src = (prefill_ssid && prefill_ssid[0] != '\0') ? prefill_ssid : g_wifi_ssid;
    html_escape(form_src, esc_form_ssid, sizeof(esc_form_ssid));

    client.print(HTTP_HTML_HEAD);
    client.printf(
        "<div class='kv'>"
        "<span>Mode</span><b>%s</b>"
        "<span>SSID</span><b>%s</b>"
        "<span>IP</span><b>%s</b>"
        "<span>RSSI</span><b>%ld dBm</b>"
        "<span>UDP Port</span><b>%u</b>"
        "</div>"
        "<form method='POST' action='/save'>"
        "<label>2.4 GHz Wi-Fi SSID</label>"
        "<input name='ssid' maxlength='64' required value='%s'>"
        "<label>Password</label>"
        "<input name='pass' type='password' maxlength='64' placeholder='(leave empty if open)'>"
        "<div class='row'><button type='submit'>Save &amp; Reconnect</button></div>"
        "</form>"
        "<div class='row'>"
        "<a class='btn' href='/scan'>Scan Wi-Fi</a>"
        "<a class='btn warn' href='/ap'>Switch to AP</a>"
        "</div>",
        get_mode_str(), esc_cur_ssid, ip_str, g_cached_rssi, (unsigned)UDP_PORT, esc_form_ssid
    );
    client.print(HTTP_HTML_FOOT);
}

static void send_http_scan(WiFiClient &client) {
    stop_all_motors();
    int n = WiFi.scanNetworks();

    client.print(HTTP_HTML_HEAD);
    client.print("<p style='color:#9da7b3;margin-top:0'>Tap a 2.4 GHz network to fill SSID:</p>");

    if (n <= 0) {
        client.print("<p>No networks found.</p>");
    } else {
        int limit = (n > 15) ? 15 : n;
        for (int i = 0; i < limit; i++) {
            String s = WiFi.SSID(i);
            if (s.length() == 0) continue;
            char esc_name[160];
            char enc_name[196];
            html_escape(s.c_str(), esc_name, sizeof(esc_name));
            url_encode(s.c_str(), enc_name, sizeof(enc_name));
            bool open_net = (WiFi.encryptionType(i) == WIFI_AUTH_OPEN);
            client.printf(
                "<a class='net' href='/?ssid=%s'><span>%s</span><span>%d dBm %s</span></a>",
                enc_name, esc_name, (int)WiFi.RSSI(i), open_net ? "OPEN" : "LOCK"
            );
        }
    }
    WiFi.scanDelete();

    client.print("<div class='row'><a class='btn' href='/'>Back</a></div>");
    client.print(HTTP_HTML_FOOT);
}

static void send_http_message(WiFiClient &client, const char *status_line, const char *msg_html) {
    client.printf(
        "HTTP/1.1 %s\r\n"
        "Content-Type: text/html; charset=utf-8\r\n"
        "Connection: close\r\n\r\n",
        status_line
    );
    client.print("<!doctype html><html><head><meta charset='utf-8'>"
                 "<meta name='viewport' content='width=device-width,initial-scale=1'>"
                 "<title>OUTLAW</title>"
                 "<style>body{margin:0;padding:20px;background:#111418;color:#e6edf3;font:14px system-ui,sans-serif}"
                 ".c{max-width:420px;margin:0 auto;background:#1b2028;border:1px solid #2d3440;border-radius:10px;padding:18px}"
                 "a{color:#58a6ff}</style></head><body><div class='c'>");
    client.print(msg_html);
    client.print("<p><a href='/'>Back to Setup</a></p></div></body></html>");
}

static void handle_http_portal(void) {
    WiFiClient client = http_server.accept();
    if (!client) return;

    uint32_t deadline = millis() + HTTP_CLIENT_BUDGET_MS;
    char req_line[256];
    size_t req_len = 0;

    // 1. Ilk istek satirini oku (kisa zaman asimi ile)
    while (client.connected() && (int32_t)(millis() - deadline) < 0) {
        if (client.available()) {
            char c = (char)client.read();
            if (c == '\n') break;
            if (c != '\r' && req_len + 1 < sizeof(req_line)) {
                req_line[req_len++] = c;
            }
        }
    }
    req_line[req_len] = '\0';
    if (req_len == 0) {
        client.stop();
        return;
    }

    // 2. Header'lari oku ve varsa Content-Length yakala
    int content_length = 0;
    char hdr_line[128];
    size_t hdr_len = 0;
    while (client.connected() && (int32_t)(millis() - deadline) < 0) {
        if (client.available()) {
            char c = (char)client.read();
            if (c == '\n') {
                hdr_line[hdr_len] = '\0';
                if (hdr_len == 0) break; // Header sonu
                if (strncasecmp(hdr_line, "Content-Length:", 15) == 0) {
                    content_length = atoi(hdr_line + 15);
                }
                hdr_len = 0;
            } else if (c != '\r' && hdr_len + 1 < sizeof(hdr_line)) {
                hdr_line[hdr_len++] = c;
            }
        }
    }

    // 3. Method ve path ayir
    char method[8]   = "";
    char target[220] = "";
    if (sscanf(req_line, "%7s %219s", method, target) < 2) {
        client.stop();
        return;
    }

    char *query = strchr(target, '?');
    if (query) {
        *query = '\0';
        query++;
    }

    // 4. POST ise body oku (SoftAP mobil tarayicilar icin +100 ms butce)
    char body[384];
    size_t body_len = 0;
    if (strcmp(method, "POST") == 0 && content_length > 0) {
        size_t want = (size_t)content_length;
        if (want >= sizeof(body)) want = sizeof(body) - 1;
        uint32_t body_deadline = millis() + HTTP_POST_BODY_BUDGET_MS;
        while (body_len < want && client.connected() && (int32_t)(millis() - body_deadline) < 0) {
            if (client.available()) {
                body[body_len++] = (char)client.read();
            }
        }
    }
    body[body_len] = '\0';

    // 5. Yonlendirme
    if (strcmp(target, "/") == 0) {
        char prefill[65] = "";
        if (query) {
            extract_form_param(query, "ssid", prefill, sizeof(prefill));
        }
        send_http_index(client, prefill);
    } else if (strcmp(target, "/scan") == 0) {
        send_http_scan(client);
    } else if (strcmp(target, "/save") == 0) {
        const char *params = (strcmp(method, "POST") == 0 && body_len > 0) ? body : query;
        char new_ssid[65] = "";
        char new_pass[65] = "";
        bool has_ssid = extract_form_param(params, "ssid", new_ssid, sizeof(new_ssid));
        extract_form_param(params, "pass", new_pass, sizeof(new_pass));

        if (!has_ssid || new_ssid[0] == '\0') {
            send_http_message(client, "400 Bad Request", "<h3>Error</h3><p>SSID cannot be empty.</p>");
        } else {
            save_wifi_creds_to_nvs(new_ssid, new_pass);
            char esc_ssid[160];
            char msg[384];
            html_escape(g_wifi_ssid, esc_ssid, sizeof(esc_ssid));
            snprintf(msg, sizeof(msg),
                     "<h3>Saved!</h3><p>Connecting to <b>%s</b>...<br>"
                     "If connection fails within 10 s, AP <b>%s</b> will reopen at 192.168.4.1.</p>",
                     esc_ssid, AP_SSID);
            send_http_message(client, "200 OK", msg);
            schedule_wifi_action(WIFI_ACT_RECONNECT_STA);
        }
    } else if (strcmp(target, "/ap") == 0) {
        char msg[220];
        snprintf(msg, sizeof(msg),
                 "<h3>Switching to AP Mode</h3><p>Connect to <b>%s</b> (pass: <b>%s</b>) and open <b>http://192.168.4.1</b>.</p>",
                 AP_SSID, AP_PASS);
        send_http_message(client, "200 OK", msg);
        schedule_wifi_action(WIFI_ACT_SWITCH_AP);
    } else {
        send_http_message(client, "404 Not Found", "<h3>404 Not Found</h3>");
    }

    client.flush();
    client.stop();
}

// ---------------- USB SERIAL KOMUTLARI ----------------

static void print_wifi_info(void) {
    char ip_str[20];
    get_current_ip_str(ip_str, sizeof(ip_str));
    Serial.printf(
        "[OUTLAW] MODE=%s | SSID=%s | IP=%s | RSSI=%ld dBm | UDP=%u | HTTP=%u\n"
        "[OUTLAW] TUNE max_pwm=%d ramp=%d pivot=%.2f drive=%.2f l_trim=%.2f r_trim=%.2f\n",
        get_mode_str(), get_current_ssid(), ip_str, g_cached_rssi,
        (unsigned)UDP_PORT, (unsigned)HTTP_PORT,
        g_max_pwm, g_ramp_step_pwm, g_steer_pivot, g_steer_drive, g_left_trim, g_right_trim
    );
}

static void handle_serial_command(char *line) {
    while (*line != '\0' && isspace((unsigned char)*line)) line++;
    size_t len = strlen(line);
    while (len > 0 && isspace((unsigned char)line[len - 1])) line[--len] = '\0';
    if (len == 0) return;

    if (strncmp(line, "WIFI ", 5) == 0) {
        char *arg = line + 5;
        char *sep = strchr(arg, '|');
        if (!sep) {
            Serial.println("[OUTLAW] Kullanim: WIFI <ssid>|<pass>");
            return;
        }
        *sep = '\0';
        const char *new_ssid = arg;
        const char *new_pass = sep + 1;
        if (new_ssid[0] == '\0') {
            Serial.println("[OUTLAW] Hata: SSID bos olamaz.");
            return;
        }
        save_wifi_creds_to_nvs(new_ssid, new_pass);
        Serial.printf("[OUTLAW] Kaydedildi. Baglaniliyor: %s\n", g_wifi_ssid);
        if (!start_sta_mode()) {
            start_ap_mode();
        }
    } else if (strcmp(line, "WIFI_AP") == 0) {
        start_ap_mode();
    } else if (strcmp(line, "WIFI_RESET") == 0) {
        clear_wifi_creds_in_nvs();
        Serial.println("[OUTLAW] NVS Wi-Fi bilgileri silindi.");
        start_ap_mode();
    } else if (strcmp(line, "WIFI_INFO") == 0) {
        print_wifi_info();
    } else {
        Serial.println("[OUTLAW] Komutlar: WIFI <ssid>|<pass> | WIFI_AP | WIFI_RESET | WIFI_INFO");
    }
}

static void poll_serial_commands(void) {
    while (Serial.available() > 0) {
        char c = (char)Serial.read();
        if (c == '\n') {
            if (!ser_overflow && ser_len > 0) {
                ser_buf[ser_len] = '\0';
                handle_serial_command(ser_buf);
            }
            ser_len = 0;
            ser_overflow = false;
        } else if (c != '\r') {
            if (!ser_overflow) {
                if (ser_len + 1 < sizeof(ser_buf)) {
                    ser_buf[ser_len++] = c;
                } else {
                    ser_overflow = true;
                }
            }
        }
    }
}

// ---------------- SETUP & LOOP ----------------

void setup() {
    Serial.begin(115200);

    pinMode(PIN_ENA, OUTPUT); pinMode(PIN_IN1, OUTPUT); pinMode(PIN_IN2, OUTPUT);
    pinMode(PIN_ENB, OUTPUT); pinMode(PIN_IN3, OUTPUT); pinMode(PIN_IN4, OUTPUT);
    stop_all_motors();

    load_config_from_nvs();

    if (!start_sta_mode()) {
        start_ap_mode();
    }

    g_last_pkt_ms = millis();
    g_last_ramp_ms = g_last_pkt_ms;
    g_last_rssi_ms = g_last_pkt_ms;
}

void loop() {
    uint32_t now = millis();

    // 1. Zamanlanmis Wi-Fi gecisi (UDP/HTTP cevabi gittikten sonra)
    if (g_pending_wifi_action != WIFI_ACT_NONE && (int32_t)(now - g_wifi_action_at_ms) >= 0) {
        WifiAction act = g_pending_wifi_action;
        g_pending_wifi_action = WIFI_ACT_NONE;
        if (act == WIFI_ACT_RECONNECT_STA) {
            if (!start_sta_mode()) {
                start_ap_mode();
            }
        } else if (act == WIFI_ACT_SWITCH_AP) {
            start_ap_mode();
        }
        now = millis();
    }

    // 2. STA kopma izleme -> 15 s kesintide AP fallback
    if (!g_ap_mode) {
        if (WiFi.status() == WL_CONNECTED) {
            g_sta_lost_ms = 0;
            if ((now - g_last_rssi_ms) >= RSSI_CACHE_PERIOD_MS) {
                g_last_rssi_ms = now;
                g_cached_rssi  = (long)WiFi.RSSI();
            }
        } else {
            g_cached_rssi = 0;
            if (g_sta_lost_ms == 0) {
                g_sta_lost_ms = now;
                stop_all_motors();
                Serial.println("[OUTLAW] STA baglantisi koptu, yeniden baglaniliyor...");
            } else if ((now - g_sta_lost_ms) >= STA_DROP_FALLBACK_MS) {
                Serial.println("[OUTLAW] STA 15s boyunca gelmedi -> AP fallback.");
                start_ap_mode();
                now = millis();
            }
        }
    } else {
        g_cached_rssi = 0;
    }

    // 3. Tum bekleyen UDP paketlerini bosalt (en guncel surus komutunu uygula)
    process_udp_packets();

    // 4. Hafif HTTP Wi-Fi portali (kisa timeout, surusu bloklamaz)
    handle_http_portal();

    // 5. USB Serial Wi-Fi komutlari
    poll_serial_commands();

    now = millis();

    // 6. Watchdog
    if (!g_stopped && !g_estop_active && (now - g_last_pkt_ms) > WATCHDOG_TIMEOUT_MS) {
        stop_all_motors();
        g_wd_tripped = true;
    }

    // 7. Motor rampa & gereksiz analogWrite onleme
    if ((now - g_last_ramp_ms) >= RAMP_PERIOD_MS) {
        g_last_ramp_ms = now;
        g_current_l = step_towards(g_current_l, g_target_l, g_ramp_step_pwm);
        g_current_r = step_towards(g_current_r, g_target_r, g_ramp_step_pwm);

        if (!g_outputs_ready || g_current_l != g_applied_l) {
            drive_channel(g_current_l, PIN_ENA, PIN_IN1, PIN_IN2);
            g_applied_l = g_current_l;
        }
        if (!g_outputs_ready || g_current_r != g_applied_r) {
            drive_channel(g_current_r, PIN_ENB, PIN_IN3, PIN_IN4);
            g_applied_r = g_current_r;
        }
        g_outputs_ready = true;
    }
}
