#include "udp_client.hpp"

#include <GLFW/glfw3.h>
#include <imgui.h>
#include <imgui_impl_glfw.h>
#include <imgui_impl_opengl3.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

namespace {

constexpr const char* kConfigFile  = "outlaw_config.ini";
constexpr float       kSpeedCaps[3] = {0.50f, 0.75f, 1.00f};

// Palette constants (Dark Slate Hardware UI)
constexpr ImVec4 kColCanvas        = ImVec4(0.110f, 0.122f, 0.141f, 1.00f); // #1C1F24
constexpr ImVec4 kColSurface       = ImVec4(0.145f, 0.157f, 0.188f, 1.00f); // #252830
constexpr ImVec4 kColBorder        = ImVec4(0.204f, 0.224f, 0.267f, 1.00f); // #343944
constexpr ImVec4 kColAccent        = ImVec4(0.220f, 0.451f, 0.780f, 1.00f); // #3873C7
constexpr ImVec4 kColAccentHover   = ImVec4(0.267f, 0.514f, 0.855f, 1.00f);
constexpr ImVec4 kColGreen         = ImVec4(0.306f, 0.788f, 0.478f, 1.00f);
constexpr ImVec4 kColAmber         = ImVec4(0.918f, 0.706f, 0.247f, 1.00f);
constexpr ImVec4 kColCrimson       = ImVec4(0.843f, 0.227f, 0.227f, 1.00f);
constexpr ImVec4 kColMuted         = ImVec4(0.569f, 0.604f, 0.659f, 1.00f);

enum Action {
    ACT_FWD = 0,
    ACT_BACK,
    ACT_LEFT,
    ACT_RIGHT,
    ACT_ESTOP,
    ACT_COUNT
};

constexpr const char* kActionLabels[ACT_COUNT] = {
    "Forward", "Backward", "Turn Left", "Turn Right", "E-Stop Toggle"
};

struct TuneParams {
    int   max_pwm     = 210;
    int   ramp_step   = 25;
    float steer_pivot = 0.65f;
    float steer_drive = 1.00f;
    float left_trim   = 1.00f;
    float right_trim  = 1.00f;

    bool approx_eq(const TuneParams& o) const {
        return max_pwm == o.max_pwm &&
               ramp_step == o.ramp_step &&
               std::fabs(steer_pivot - o.steer_pivot) < 0.005f &&
               std::fabs(steer_drive - o.steer_drive) < 0.005f &&
               std::fabs(left_trim   - o.left_trim)   < 0.005f &&
               std::fabs(right_trim  - o.right_trim)  < 0.005f;
    }
};

struct AppConfig {
    char host[64]     = "outlaw.local";
    char last_ip[64]  = "";
    int  port         = 8888;
    int  keys[ACT_COUNT] = {
        GLFW_KEY_W, GLFW_KEY_S, GLFW_KEY_A, GLFW_KEY_D, GLFW_KEY_SPACE
    };
    float deadzone       = 0.12f;
    int   gamepad_mode   = 0; // 0: Auto, 1: Left Stick, 2: RT/LT
    int   speed_cap_idx  = 1; // 0: 50%, 1: 75%, 2: 100%
    bool  auto_sync_tune = true;
    TuneParams tune;
};

struct AppState {
    AppConfig cfg;
    UdpClient udp;

    float   dpi_scale = 1.0f;
    ImFont* font_ui   = nullptr;
    ImFont* font_mono = nullptr;

    bool   window_focused    = true;
    bool   estop_active      = false;
    bool   estop_key_queued  = false;
    double estop_hint_until  = 0.0;
    int    rebinding_slot    = -1;

    bool prev_b_btn     = false;
    bool prev_lb_btn    = false;
    bool prev_rb_btn    = false;
    bool prev_link_alive = false;

    bool  rt_seen_rest = false;
    bool  lt_seen_rest = false;
    float raw_lx = 0.0f;
    float raw_ly = 0.0f;
    float raw_lt = -1.0f;
    float raw_rt = -1.0f;

    // Tuning sync state
    bool        has_synced_tune = false;
    TuneParams  last_pushed_tune;
    std::string tune_msg;

    // Discovery scan feedback
    std::vector<DiscoveredDevice> scan_devices;
    std::string                   scan_msg;

    // Wi-Fi tab state
    char        wifi_ssid[64]  = "";
    char        wifi_pass[64]  = "";
    bool        show_wifi_pass = false;
    uint32_t    last_wifi_ack  = 0;
    bool        wifi_msg_ok    = true;
    std::string wifi_msg;
};

AppState g_app;

inline float dp(float px) {
    return std::round(px * g_app.dpi_scale);
}

bool file_exists(const char* path) {
    std::ifstream f(path, std::ios::binary);
    return f.good();
}

std::string key_name(int key) {
    switch (key) {
        case GLFW_KEY_SPACE:        return "SPACE";
        case GLFW_KEY_UP:           return "UP";
        case GLFW_KEY_DOWN:         return "DOWN";
        case GLFW_KEY_LEFT:         return "LEFT";
        case GLFW_KEY_RIGHT:        return "RIGHT";
        case GLFW_KEY_LEFT_SHIFT:   return "L-SHIFT";
        case GLFW_KEY_RIGHT_SHIFT:  return "R-SHIFT";
        case GLFW_KEY_LEFT_CONTROL: return "L-CTRL";
        case GLFW_KEY_ENTER:        return "ENTER";
        case GLFW_KEY_TAB:          return "TAB";
        case GLFW_KEY_BACKSPACE:    return "BACKSPACE";
        default: break;
    }
    const char* n = glfwGetKeyName(key, 0);
    if (n && n[0] != '\0') {
        std::string s(n);
        for (char& c : s) {
            if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
        }
        return s;
    }
    char buf[24];
    std::snprintf(buf, sizeof(buf), "KEY_%d", key);
    return buf;
}

std::string short_keycap(int key) {
    switch (key) {
        case GLFW_KEY_UP:    return "^";
        case GLFW_KEY_DOWN:  return "v";
        case GLFW_KEY_LEFT:  return "<";
        case GLFW_KEY_RIGHT: return ">";
        default: break;
    }
    std::string n = key_name(key);
    if (n.size() > 2) return n.substr(0, 2);
    return n;
}

void save_config(const AppConfig& c) {
    std::ofstream f(kConfigFile);
    if (!f) return;
    f << "host=" << c.host << "\n"
      << "last_ip=" << c.last_ip << "\n"
      << "port=" << c.port << "\n"
      << "key_fwd=" << c.keys[ACT_FWD] << "\n"
      << "key_back=" << c.keys[ACT_BACK] << "\n"
      << "key_left=" << c.keys[ACT_LEFT] << "\n"
      << "key_right=" << c.keys[ACT_RIGHT] << "\n"
      << "key_estop=" << c.keys[ACT_ESTOP] << "\n"
      << "deadzone=" << c.deadzone << "\n"
      << "gamepad_mode=" << c.gamepad_mode << "\n"
      << "speed_cap_idx=" << c.speed_cap_idx << "\n"
      << "auto_sync_tune=" << (c.auto_sync_tune ? 1 : 0) << "\n"
      << "max_pwm=" << c.tune.max_pwm << "\n"
      << "ramp_step=" << c.tune.ramp_step << "\n"
      << "steer_pivot=" << c.tune.steer_pivot << "\n"
      << "steer_drive=" << c.tune.steer_drive << "\n"
      << "left_trim=" << c.tune.left_trim << "\n"
      << "right_trim=" << c.tune.right_trim << "\n";
}

void load_config(AppConfig& c) {
    std::ifstream f(kConfigFile);
    if (!f) return;
    std::string line;
    while (std::getline(f, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string k = line.substr(0, eq);
        std::string v = line.substr(eq + 1);
        try {
            if (k == "host")                std::snprintf(c.host, sizeof(c.host), "%s", v.c_str());
            else if (k == "last_ip")        std::snprintf(c.last_ip, sizeof(c.last_ip), "%s", v.c_str());
            else if (k == "port")           c.port = std::clamp(std::stoi(v), 1, 65535);
            else if (k == "key_fwd")        c.keys[ACT_FWD] = std::stoi(v);
            else if (k == "key_back")       c.keys[ACT_BACK] = std::stoi(v);
            else if (k == "key_left")       c.keys[ACT_LEFT] = std::stoi(v);
            else if (k == "key_right")      c.keys[ACT_RIGHT] = std::stoi(v);
            else if (k == "key_estop")      c.keys[ACT_ESTOP] = std::stoi(v);
            else if (k == "deadzone")       c.deadzone = std::clamp(std::stof(v), 0.02f, 0.35f);
            else if (k == "gamepad_mode")   c.gamepad_mode = std::clamp(std::stoi(v), 0, 2);
            else if (k == "speed_cap_idx")  c.speed_cap_idx = std::clamp(std::stoi(v), 0, 2);
            else if (k == "auto_sync_tune") c.auto_sync_tune = (std::stoi(v) != 0);
            else if (k == "max_pwm")        c.tune.max_pwm = std::clamp(std::stoi(v), 80, 255);
            else if (k == "ramp_step")      c.tune.ramp_step = std::clamp(std::stoi(v), 5, 100);
            else if (k == "steer_pivot")    c.tune.steer_pivot = std::clamp(std::stof(v), 0.20f, 1.50f);
            else if (k == "steer_drive")    c.tune.steer_drive = std::clamp(std::stof(v), 0.20f, 1.50f);
            else if (k == "left_trim")      c.tune.left_trim = std::clamp(std::stof(v), 0.70f, 1.00f);
            else if (k == "right_trim")     c.tune.right_trim = std::clamp(std::stof(v), 0.70f, 1.00f);
        } catch (...) {}
    }
}

float apply_deadzone(float v, float dz) {
    if (std::fabs(v) < dz) return 0.0f;
    float scaled = (std::fabs(v) - dz) / (1.0f - dz);
    return std::copysign(std::clamp(scaled, 0.0f, 1.0f), v);
}

int find_active_gamepad() {
    for (int jid = GLFW_JOYSTICK_1; jid <= GLFW_JOYSTICK_LAST; ++jid) {
        if (glfwJoystickPresent(jid) && glfwJoystickIsGamepad(jid)) {
            return jid;
        }
    }
    return -1;
}

void on_window_focus(GLFWwindow*, int focused) {
    g_app.window_focused = (focused == GLFW_TRUE);
    if (!g_app.window_focused) {
        g_app.rebinding_slot = -1;
        // Immediately zero keyboard drive on focus loss (prevents stuck W on Alt-Tab)
        g_app.udp.set_drive_command(0, 0, g_app.estop_active);
    }
}

void on_key(GLFWwindow*, int key, int, int action, int) {
    if (action != GLFW_PRESS || key == GLFW_KEY_UNKNOWN) return;

    if (g_app.rebinding_slot >= 0) {
        if (key != GLFW_KEY_ESCAPE) {
            g_app.cfg.keys[g_app.rebinding_slot] = key;
            save_config(g_app.cfg);
        }
        g_app.rebinding_slot = -1;
        return;
    }

    if (ImGui::GetCurrentContext() && ImGui::GetIO().WantTextInput) {
        if (key == GLFW_KEY_ESCAPE) {
            ImGui::SetWindowFocus(nullptr);
        }
        return;
    }

    if (key == g_app.cfg.keys[ACT_ESTOP]) {
        g_app.estop_key_queued = true;
    }
}

void push_tuning_to_outlaw(const char* status_text) {
    const TuneParams& t = g_app.cfg.tune;
    g_app.udp.send_tune(t.max_pwm, t.ramp_step, t.steer_pivot,
                        t.steer_drive, t.left_trim, t.right_trim);
    g_app.last_pushed_tune = t;
    g_app.has_synced_tune  = true;
    g_app.tune_msg         = status_text;
}

void start_connect_to_host() {
    g_app.cfg.port = std::clamp(g_app.cfg.port, 1, 65535);
    save_config(g_app.cfg);
    g_app.has_synced_tune = false;
    g_app.prev_link_alive = false;
    ImGui::SetWindowFocus(nullptr);
    g_app.udp.connect_async(g_app.cfg.host, g_app.cfg.port);
}

void draw_badge(const char* text, ImU32 bg_col, ImU32 fg_col) {
    ImVec2 pad(dp(5.0f), dp(1.5f));
    ImVec2 ts  = ImGui::CalcTextSize(text);
    ImVec2 pos = ImGui::GetCursorScreenPos();
    ImVec2 sz(ts.x + pad.x * 2.0f, ts.y + pad.y * 2.0f);

    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(pos, ImVec2(pos.x + sz.x, pos.y + sz.y), bg_col, dp(3.0f));
    dl->AddText(ImVec2(pos.x + pad.x, pos.y + pad.y), fg_col, text);
    ImGui::Dummy(sz);
}

void draw_telemetry_strip(const TelemetrySnapshot& snap) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float strip_h = dp(28.0f);
    const float avail_w = ImGui::GetContentRegionAvail().x;
    const ImVec2 p0     = ImGui::GetCursorScreenPos();
    const ImVec2 p1(p0.x + avail_w, p0.y + strip_h);

    dl->AddRectFilled(p0, p1, ImGui::GetColorU32(kColSurface), dp(4.0f));
    dl->AddRect(p0, p1, ImGui::GetColorU32(kColBorder), dp(4.0f), 0, 1.0f);

    // Status dot & link label
    ImU32 dot_col = ImGui::GetColorU32(kColMuted);
    char  link_buf[64];
    if (snap.state == ConnectionState::Connected && snap.link_alive) {
        dot_col = ImGui::GetColorU32(kColGreen);
        if (!snap.status.mode.empty()) {
            std::snprintf(link_buf, sizeof(link_buf), "LINK %s (%s)",
                          snap.resolved_ip.c_str(), snap.status.mode.c_str());
        } else {
            std::snprintf(link_buf, sizeof(link_buf), "LINK %s", snap.resolved_ip.c_str());
        }
    } else if (snap.state == ConnectionState::Connected) {
        dot_col = ImGui::GetColorU32(kColAmber);
        std::snprintf(link_buf, sizeof(link_buf), "WAITING %s", snap.resolved_ip.c_str());
    } else if (snap.state == ConnectionState::Connecting) {
        dot_col = ImGui::GetColorU32(kColAccent);
        std::snprintf(link_buf, sizeof(link_buf), "CONNECTING...");
    } else if (snap.state == ConnectionState::Error) {
        dot_col = ImGui::GetColorU32(kColCrimson);
        std::snprintf(link_buf, sizeof(link_buf), "OFFLINE");
    } else {
        std::snprintf(link_buf, sizeof(link_buf), "OFFLINE");
    }

    const float cy = p0.y + strip_h * 0.5f;
    const float dot_r = dp(4.0f);
    const float dot_x = p0.x + dp(10.0f);
    dl->AddCircleFilled(ImVec2(dot_x, cy), dot_r, dot_col);

    ImVec2 link_ts = ImGui::CalcTextSize(link_buf);
    dl->AddText(ImVec2(dot_x + dot_r + dp(7.0f), cy - link_ts.y * 0.5f),
                IM_COL32(228, 232, 238, 255), link_buf);

    // Right side: optional E-STOP / WD badges + fixed-width monospace RTT/RSSI/LOSS
    float right_x = p1.x - dp(7.0f);

    auto draw_right_pill = [&](const char* txt, ImU32 bg, ImU32 fg) {
        ImVec2 ts = ImGui::CalcTextSize(txt);
        float  pw = ts.x + dp(10.0f);
        float  ph = ts.y + dp(3.0f);
        right_x -= pw;
        ImVec2 b0(right_x, cy - ph * 0.5f);
        ImVec2 b1(right_x + pw, cy + ph * 0.5f);
        dl->AddRectFilled(b0, b1, bg, dp(3.0f));
        dl->AddText(ImVec2(b0.x + dp(5.0f), cy - ts.y * 0.5f), fg, txt);
        right_x -= dp(5.0f);
    };

    if (g_app.estop_active) {
        draw_right_pill("E-STOP", IM_COL32(198, 42, 42, 255), IM_COL32(255, 255, 255, 255));
    }
    if (snap.wd_latched) {
        draw_right_pill("WD", IM_COL32(214, 148, 32, 255), IM_COL32(20, 22, 26, 255));
    }

    char rssi_buf[16];
    if (snap.link_alive && snap.status.mode != "AP") {
        std::snprintf(rssi_buf, sizeof(rssi_buf), "%+4ddBm", snap.status.rssi_dbm);
    } else {
        std::snprintf(rssi_buf, sizeof(rssi_buf), " -- dBm");
    }

    char diag_full[80];
    char diag_compact[64];
    if (snap.link_alive) {
        std::snprintf(diag_full, sizeof(diag_full), "%3.0fms (pk%3.0f)  %s  L:%2.0f%%",
                      snap.rtt_ms, snap.rtt_peak_ms, rssi_buf, snap.loss_pct);
        std::snprintf(diag_compact, sizeof(diag_compact), "%3.0fms  %s  L:%2.0f%%",
                      snap.rtt_ms, rssi_buf, snap.loss_pct);
    } else {
        std::snprintf(diag_full, sizeof(diag_full), " --ms (pk --)  %s  L:--%%", rssi_buf);
        std::snprintf(diag_compact, sizeof(diag_compact), " --ms  %s  L:--%%", rssi_buf);
    }

    ImGui::PushFont(g_app.font_mono);
    const float min_x = dot_x + dot_r + dp(7.0f) + link_ts.x + dp(8.0f);
    const char* diag_str = diag_full;
    ImVec2 diag_ts = ImGui::CalcTextSize(diag_full);
    if (right_x - diag_ts.x - dp(2.0f) < min_x) {
        diag_str = diag_compact;
        diag_ts  = ImGui::CalcTextSize(diag_compact);
    }
    const float diag_x = std::max(min_x, right_x - diag_ts.x - dp(2.0f));
    if (right_x > min_x + dp(12.0f)) {
        ImU32 diag_col = snap.link_alive ? IM_COL32(192, 200, 212, 255)
                                         : IM_COL32(118, 124, 136, 255);
        dl->PushClipRect(ImVec2(min_x, p0.y), ImVec2(right_x, p1.y), true);
        dl->AddText(ImVec2(diag_x, cy - diag_ts.y * 0.5f), diag_col, diag_str);
        dl->PopClipRect();
    }
    ImGui::PopFont();

    ImGui::Dummy(ImVec2(avail_w, strip_h));
}

void draw_wasd_keycaps(bool fwd, bool left, bool back, bool right) {
    const float sz      = dp(18.0f);
    const float gap     = dp(3.0f);
    const float tot     = sz * 4.0f + gap * 3.0f;
    const float frame_h = std::max(sz, ImGui::GetFrameHeight());
    const float y_off   = std::round((frame_h - sz) * 0.5f);

    ImVec2 p0 = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();

    const int  acts[4]   = {ACT_FWD, ACT_LEFT, ACT_BACK, ACT_RIGHT};
    const bool states[4] = {fwd, left, back, right};

    ImGui::PushFont(g_app.font_mono);
    for (int i = 0; i < 4; ++i) {
        ImVec2 b0(p0.x + i * (sz + gap), p0.y + y_off);
        ImVec2 b1(b0.x + sz, b0.y + sz);
        ImU32  bg = states[i] ? ImGui::GetColorU32(kColAccent) : ImGui::GetColorU32(kColSurface);
        ImU32  bd = states[i] ? ImGui::GetColorU32(kColAccentHover) : ImGui::GetColorU32(kColBorder);
        ImU32  fg = states[i] ? IM_COL32(255, 255, 255, 255) : IM_COL32(146, 154, 166, 255);

        dl->AddRectFilled(b0, b1, bg, dp(3.0f));
        dl->AddRect(b0, b1, bd, dp(3.0f), 0, 1.0f);

        std::string cap = short_keycap(g_app.cfg.keys[acts[i]]);
        ImVec2 ts = ImGui::CalcTextSize(cap.c_str());
        dl->AddText(ImVec2(b0.x + (sz - ts.x) * 0.5f, b0.y + (sz - ts.y) * 0.5f), fg, cap.c_str());
    }
    ImGui::PopFont();
    ImGui::Dummy(ImVec2(tot, frame_h));
}

void draw_command_vector_box(float steer_norm, float throttle_norm, float deadzone, bool estop) {
    const float side = dp(96.0f);
    ImVec2 p0 = ImGui::GetCursorScreenPos();
    ImVec2 p1(p0.x + side, p0.y + side);
    ImVec2 c(p0.x + side * 0.5f, p0.y + side * 0.5f);
    const float radius = side * 0.5f - dp(6.0f);

    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(p0, p1, ImGui::GetColorU32(kColSurface), dp(4.0f));
    dl->AddRect(p0, p1, ImGui::GetColorU32(kColBorder), dp(4.0f), 0, 1.0f);

    // Hairline crosshair
    dl->AddLine(ImVec2(p0.x + dp(4.0f), c.y), ImVec2(p1.x - dp(4.0f), c.y),
                IM_COL32(64, 70, 82, 180), 1.0f);
    dl->AddLine(ImVec2(c.x, p0.y + dp(4.0f)), ImVec2(c.x, p1.y - dp(4.0f)),
                IM_COL32(64, 70, 82, 180), 1.0f);

    // Faint deadzone ring
    float dz_r = std::clamp(deadzone, 0.04f, 0.40f) * radius;
    dl->AddCircle(c, dz_r, IM_COL32(90, 98, 114, 130), 24, 1.0f);

    // Live vector line & dot
    float sx = std::clamp(steer_norm, -1.0f, 1.0f);
    float ty = std::clamp(throttle_norm, -1.0f, 1.0f);
    ImVec2 pt(c.x + sx * radius, c.y - ty * radius);

    ImU32 dot_col = estop ? ImGui::GetColorU32(kColCrimson) : ImGui::GetColorU32(kColAccentHover);
    if (!estop && (std::fabs(sx) > 0.01f || std::fabs(ty) > 0.01f)) {
        dl->AddLine(c, pt, IM_COL32(84, 146, 232, 180), dp(1.5f));
    }
    dl->AddCircleFilled(estop ? c : pt, dp(4.0f), dot_col);

    ImGui::Dummy(ImVec2(side, side));
}

void draw_motor_bar(const char* label, int applied_pwm, int cmd_pwm, float width) {
    ImGui::PushFont(g_app.font_mono);
    char hdr[64];
    std::snprintf(hdr, sizeof(hdr), "%-11s %+4d / %+4d PWM", label, applied_pwm, cmd_pwm);
    ImGui::TextUnformatted(hdr);
    ImGui::PopFont();

    ImVec2 pos = ImGui::GetCursorScreenPos();
    float  w   = width;
    float  h   = dp(15.0f);
    ImDrawList* dl = ImGui::GetWindowDrawList();

    dl->AddRectFilled(pos, ImVec2(pos.x + w, pos.y + h), ImGui::GetColorU32(kColSurface), dp(3.0f));
    dl->AddRect(pos, ImVec2(pos.x + w, pos.y + h), ImGui::GetColorU32(kColBorder), dp(3.0f), 0, 1.0f);

    const float mid = pos.x + w * 0.5f;

    // Filled Applied PWM bar from ESP32 telemetry
    float app_norm = std::clamp(static_cast<float>(applied_pwm) / 255.0f, -1.0f, 1.0f);
    float x1 = mid;
    float x2 = mid + app_norm * (w * 0.5f - dp(2.0f));
    if (x2 < x1) std::swap(x1, x2);

    ImU32 bar_col = (applied_pwm >= 0) ? IM_COL32(56, 115, 199, 255) : IM_COL32(214, 134, 48, 255);
    if (std::abs(applied_pwm) > 0) {
        dl->AddRectFilled(ImVec2(x1, pos.y + dp(2.0f)), ImVec2(x2, pos.y + h - dp(2.0f)), bar_col, dp(2.0f));
    }

    // Center zero hairline
    dl->AddLine(ImVec2(mid, pos.y + 1.0f), ImVec2(mid, pos.y + h - 1.0f),
                IM_COL32(115, 122, 136, 200), 1.0f);

    // Crisp hairline tick showing Commanded PWM target
    float cmd_norm = std::clamp(static_cast<float>(cmd_pwm) / 255.0f, -1.0f, 1.0f);
    float tick_x   = mid + cmd_norm * (w * 0.5f - dp(2.0f));
    dl->AddLine(ImVec2(tick_x, pos.y - dp(1.0f)), ImVec2(tick_x, pos.y + h + dp(1.0f)),
                IM_COL32(236, 240, 248, 235), dp(2.0f));

    ImGui::Dummy(ImVec2(w, h + dp(4.0f)));
}

void apply_engineering_style(float dpi_scale) {
    ImGui::StyleColorsDark();
    ImGuiStyle& s = ImGui::GetStyle();
    s.WindowRounding    = 0.0f;
    s.ChildRounding     = 4.0f;
    s.FrameRounding     = 4.0f;
    s.PopupRounding     = 4.0f;
    s.GrabRounding      = 4.0f;
    s.TabRounding       = 4.0f;
    s.WindowBorderSize  = 0.0f;
    s.ChildBorderSize   = 1.0f;
    s.FrameBorderSize   = 1.0f;
    s.PopupBorderSize   = 1.0f;
    s.FramePadding      = ImVec2(8.0f, 4.5f);
    s.ItemSpacing       = ImVec2(7.0f, 6.0f);
    s.WindowPadding     = ImVec2(12.0f, 10.0f);
    s.TabBarBorderSize  = 1.0f;

    ImVec4* c = s.Colors;
    c[ImGuiCol_WindowBg]        = kColCanvas;
    c[ImGuiCol_ChildBg]         = kColSurface;
    c[ImGuiCol_PopupBg]         = kColSurface;
    c[ImGuiCol_Border]          = kColBorder;
    c[ImGuiCol_Separator]       = kColBorder;
    c[ImGuiCol_FrameBg]         = kColSurface;
    c[ImGuiCol_FrameBgHovered]  = ImVec4(0.188f, 0.204f, 0.243f, 1.00f);
    c[ImGuiCol_FrameBgActive]   = ImVec4(0.212f, 0.231f, 0.278f, 1.00f);
    c[ImGuiCol_Button]          = ImVec4(0.184f, 0.200f, 0.239f, 1.00f);
    c[ImGuiCol_ButtonHovered]   = ImVec4(0.239f, 0.263f, 0.314f, 1.00f);
    c[ImGuiCol_ButtonActive]    = kColAccent;
    c[ImGuiCol_CheckMark]       = kColAccentHover;
    c[ImGuiCol_SliderGrab]      = kColAccent;
    c[ImGuiCol_SliderGrabActive]= kColAccentHover;
    c[ImGuiCol_Header]          = ImVec4(0.204f, 0.227f, 0.275f, 1.00f);
    c[ImGuiCol_HeaderHovered]   = ImVec4(0.243f, 0.275f, 0.333f, 1.00f);
    c[ImGuiCol_HeaderActive]    = kColAccent;
    c[ImGuiCol_Tab]             = ImVec4(0.137f, 0.149f, 0.176f, 1.00f);
    c[ImGuiCol_TabHovered]      = ImVec4(0.235f, 0.459f, 0.765f, 0.85f);
    c[ImGuiCol_TabSelected]     = kColAccent;

    if (dpi_scale > 1.01f) {
        s.ScaleAllSizes(dpi_scale);
    }
}

void load_fonts(float dpi_scale) {
    ImGuiIO& io = ImGui::GetIO();
    io.Fonts->Clear();

    ImFontConfig cfg;
    cfg.OversampleH = 2;
    cfg.OversampleV = 2;
    cfg.PixelSnapH  = true;

    const float ui_px   = std::round(15.5f * dpi_scale);
    const float mono_px = std::round(13.5f * dpi_scale);

    constexpr const char* kSegoePath   = "C:\\Windows\\Fonts\\segoeui.ttf";
    constexpr const char* kConsolaPath = "C:\\Windows\\Fonts\\consola.ttf";

    if (file_exists(kSegoePath)) {
        g_app.font_ui = io.Fonts->AddFontFromFileTTF(kSegoePath, ui_px, &cfg);
    }
    if (!g_app.font_ui) {
        ImFontConfig def_cfg;
        def_cfg.SizePixels = std::round(13.0f * dpi_scale);
        g_app.font_ui = io.Fonts->AddFontDefault(&def_cfg);
    }

    if (file_exists(kConsolaPath)) {
        g_app.font_mono = io.Fonts->AddFontFromFileTTF(kConsolaPath, mono_px, &cfg);
    }
    if (!g_app.font_mono) {
        g_app.font_mono = g_app.font_ui;
    }

    io.FontDefault = g_app.font_ui;
}

} // namespace

int main() {
    if (!glfwInit()) return 1;

#ifdef __APPLE__
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 2);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
    glfwWindowHint(GLFW_OPENGL_FORWARD_COMPAT, GL_TRUE);
#else
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 0);
#endif
#ifdef _WIN32
    glfwWindowHint(GLFW_SCALE_TO_MONITOR, GLFW_TRUE);
#endif

    GLFWwindow* window = glfwCreateWindow(580, 540, "OUTLAW Controller", nullptr, nullptr);
    if (!window) {
        glfwTerminate();
        return 1;
    }

    float xscale = 1.0f, yscale = 1.0f;
    glfwGetWindowContentScale(window, &xscale, &yscale);
#ifdef _WIN32
    g_app.dpi_scale = std::clamp(std::max(xscale, yscale), 1.0f, 2.5f);
#else
    g_app.dpi_scale = 1.0f;
#endif

    glfwSetWindowSizeLimits(
        window,
        static_cast<int>(std::round(520.0f * g_app.dpi_scale)),
        static_cast<int>(std::round(470.0f * g_app.dpi_scale)),
        GLFW_DONT_CARE,
        GLFW_DONT_CARE
    );
    glfwMakeContextCurrent(window);
    glfwSwapInterval(1);

    load_config(g_app.cfg);

    // Register callbacks BEFORE ImGui_ImplGlfw_InitForOpenGL so ImGui chains to them
    glfwSetKeyCallback(window, on_key);
    glfwSetWindowFocusCallback(window, on_window_focus);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    apply_engineering_style(g_app.dpi_scale);
    load_fonts(g_app.dpi_scale);
    ImGui_ImplGlfw_InitForOpenGL(window, true);
#ifdef __APPLE__
    ImGui_ImplOpenGL3_Init("#version 150");
#else
    ImGui_ImplOpenGL3_Init("#version 130");
#endif

    while (!glfwWindowShouldClose(window)) {
        glfwPollEvents();
        const double now = glfwGetTime();
        const bool   want_text = ImGui::GetIO().WantTextInput;

        // 1. Poll keyboard & gamepad input
        bool key_fwd = false, key_back = false, key_left = false, key_right = false;
        float kb_t = 0.0f, kb_s = 0.0f;
        if (g_app.window_focused && !want_text && g_app.rebinding_slot < 0) {
            key_fwd   = (glfwGetKey(window, g_app.cfg.keys[ACT_FWD])   == GLFW_PRESS);
            key_back  = (glfwGetKey(window, g_app.cfg.keys[ACT_BACK])  == GLFW_PRESS);
            key_left  = (glfwGetKey(window, g_app.cfg.keys[ACT_LEFT])  == GLFW_PRESS);
            key_right = (glfwGetKey(window, g_app.cfg.keys[ACT_RIGHT]) == GLFW_PRESS);
            if (key_fwd)   kb_t += 1.0f;
            if (key_back)  kb_t -= 1.0f;
            if (key_right) kb_s += 1.0f;
            if (key_left)  kb_s -= 1.0f;
        }

        const int jid = find_active_gamepad();
        float gp_t = 0.0f, gp_s = 0.0f;
        bool  gp_b_rising = false;
        std::string active_input = "Keyboard";

        if (jid >= 0) {
            GLFWgamepadstate gp{};
            if (glfwGetGamepadState(jid, &gp)) {
                g_app.raw_lx = gp.axes[GLFW_GAMEPAD_AXIS_LEFT_X];
                g_app.raw_ly = gp.axes[GLFW_GAMEPAD_AXIS_LEFT_Y];
                g_app.raw_lt = gp.axes[GLFW_GAMEPAD_AXIS_LEFT_TRIGGER];
                g_app.raw_rt = gp.axes[GLFW_GAMEPAD_AXIS_RIGHT_TRIGGER];

                if (g_app.raw_rt < -0.85f) g_app.rt_seen_rest = true;
                if (g_app.raw_lt < -0.85f) g_app.lt_seen_rest = true;

                gp_s = apply_deadzone(g_app.raw_lx, g_app.cfg.deadzone);

                float stick_t = apply_deadzone(-g_app.raw_ly, g_app.cfg.deadzone);
                float rt = g_app.rt_seen_rest ? std::clamp((g_app.raw_rt + 1.0f) * 0.5f, 0.0f, 1.0f) : 0.0f;
                float lt = g_app.lt_seen_rest ? std::clamp((g_app.raw_lt + 1.0f) * 0.5f, 0.0f, 1.0f) : 0.0f;
                float trig_t = apply_deadzone(rt - lt, g_app.cfg.deadzone * 0.5f);

                if (g_app.cfg.gamepad_mode == 0) {
                    gp_t = (std::fabs(trig_t) > std::fabs(stick_t)) ? trig_t : stick_t;
                } else if (g_app.cfg.gamepad_mode == 1) {
                    gp_t = stick_t;
                } else {
                    gp_t = trig_t;
                }

                bool b_now  = gp.buttons[GLFW_GAMEPAD_BUTTON_B] == GLFW_PRESS;
                bool lb_now = gp.buttons[GLFW_GAMEPAD_BUTTON_LEFT_BUMPER] == GLFW_PRESS;
                bool rb_now = gp.buttons[GLFW_GAMEPAD_BUTTON_RIGHT_BUMPER] == GLFW_PRESS;

                gp_b_rising = (b_now && !g_app.prev_b_btn);
                if (lb_now && !g_app.prev_lb_btn) {
                    g_app.cfg.speed_cap_idx = std::max(0, g_app.cfg.speed_cap_idx - 1);
                    save_config(g_app.cfg);
                }
                if (rb_now && !g_app.prev_rb_btn) {
                    g_app.cfg.speed_cap_idx = std::min(2, g_app.cfg.speed_cap_idx + 1);
                    save_config(g_app.cfg);
                }
                g_app.prev_b_btn  = b_now;
                g_app.prev_lb_btn = lb_now;
                g_app.prev_rb_btn = rb_now;

                if (std::fabs(gp_t) > 0.01f || std::fabs(gp_s) > 0.01f) {
                    const char* gname = glfwGetGamepadName(jid);
                    active_input = gname ? gname : "Gamepad";
                }
            }
        }

        // Safe E-STOP toggle (SPACE / Gamepad B):
        // Engaging is ALWAYS instant; releasing via key/B requires neutral throttle & steer.
        const bool inputs_neutral = (std::fabs(kb_t) < 0.01f && std::fabs(kb_s) < 0.01f &&
                                     std::fabs(gp_t) < 0.01f && std::fabs(gp_s) < 0.01f);
        if (g_app.estop_key_queued || gp_b_rising) {
            g_app.estop_key_queued = false;
            if (!g_app.estop_active) {
                g_app.estop_active = true;
            } else if (inputs_neutral) {
                g_app.estop_active = false;
            } else {
                g_app.estop_hint_until = now + 2.2;
            }
        }

        const bool  use_gp   = (std::fabs(gp_t) > 0.01f || std::fabs(gp_s) > 0.01f);
        const float raw_t    = use_gp ? gp_t : kb_t;
        const float raw_s    = use_gp ? gp_s : kb_s;
        const float cap      = kSpeedCaps[g_app.cfg.speed_cap_idx];
        const float scaled_t = g_app.estop_active ? 0.0f : (raw_t * cap);
        const float scaled_s = g_app.estop_active ? 0.0f : (raw_s * cap);

        int throttle_cmd = static_cast<int>(std::round(scaled_t * 255.0f));
        int steer_cmd    = static_cast<int>(std::round(scaled_s * 255.0f));
        if (g_app.estop_active) {
            throttle_cmd = 0;
            steer_cmd    = 0;
        }

        // Push desired command to background 25 Hz UDP thread (instant wakeup on E-STOP engage)
        g_app.udp.set_drive_command(throttle_cmd, steer_cmd, g_app.estop_active);

        // 2. Pull thread-safe telemetry snapshot & handle state transitions
        TelemetrySnapshot snap = g_app.udp.snapshot();

        // Save resolved IP for quick-target chip
        if (snap.state == ConnectionState::Connected && !snap.resolved_ip.empty() &&
            snap.resolved_ip != g_app.cfg.last_ip) {
            std::snprintf(g_app.cfg.last_ip, sizeof(g_app.cfg.last_ip), "%s", snap.resolved_ip.c_str());
            save_config(g_app.cfg);
        }

        // Auto-sync saved tuning once whenever link becomes alive (handles ESP32 reboots)
        if (snap.link_alive && !g_app.prev_link_alive && g_app.cfg.auto_sync_tune) {
            push_tuning_to_outlaw("Auto-synced tuning to OUTLAW.");
        }
        if (snap.state != ConnectionState::Connected) {
            g_app.has_synced_tune = false;
        }
        g_app.prev_link_alive = snap.link_alive;

        // Poll UDP discovery scan results
        std::vector<DiscoveredDevice> found;
        if (g_app.udp.poll_scan_results(found)) {
            g_app.scan_devices = std::move(found);
            if (!g_app.scan_devices.empty()) {
                const auto& d = g_app.scan_devices[0];
                std::snprintf(g_app.cfg.host, sizeof(g_app.cfg.host), "%s", d.ip.c_str());
                save_config(g_app.cfg);
                g_app.scan_msg = "Found " + d.ip;
                if (!d.mode.empty()) g_app.scan_msg += " (" + d.mode + ")";
                if (!d.ssid.empty()) g_app.scan_msg += "  SSID: " + d.ssid;
            } else {
                g_app.scan_msg = "No OUTLAW found on broadcast (port " + std::to_string(g_app.cfg.port) + ")";
            }
        }

        // Surface Wi-Fi ACK messages
        if (snap.wifi_ack_counter != g_app.last_wifi_ack) {
            g_app.last_wifi_ack = snap.wifi_ack_counter;
            g_app.wifi_msg_ok   = snap.wifi_ack_ok;
            g_app.wifi_msg      = snap.wifi_ack_msg;
        }

        // Firmware-truth target ticks when available; fallback uses proportional max_pwm/255 scaling
        int cmd_l = 0, cmd_r = 0;
        if (snap.link_alive && snap.status.has_targets) {
            cmd_l = snap.status.target_l;
            cmd_r = snap.status.target_r;
        } else if (!g_app.estop_active) {
            const TuneParams& t = g_app.cfg.tune;
            const float scale   = static_cast<float>(t.max_pwm) / 255.0f;
            int base_t = static_cast<int>(std::round(static_cast<float>(throttle_cmd) * scale));
            float s_scale = (std::abs(base_t) < 20) ? t.steer_pivot : t.steer_drive;
            int s_pwm = static_cast<int>(std::round(static_cast<float>(steer_cmd) * scale * s_scale));
            int raw_l = std::clamp(base_t + s_pwm, -t.max_pwm, t.max_pwm);
            int raw_r = std::clamp(base_t - s_pwm, -t.max_pwm, t.max_pwm);
            cmd_l = std::clamp(static_cast<int>(std::round(raw_l * t.left_trim)),  -t.max_pwm, t.max_pwm);
            cmd_r = std::clamp(static_cast<int>(std::round(raw_r * t.right_trim)), -t.max_pwm, t.max_pwm);
        }

        // 3. Render UI
        ImGui_ImplOpenGL3_NewFrame();
        ImGui_ImplGlfw_NewFrame();
        ImGui::NewFrame();

        const ImVec2 disp_sz = ImGui::GetIO().DisplaySize;
        ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
        ImGui::SetNextWindowSize(disp_sz);

        const ImGuiWindowFlags root_flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                                            ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse |
                                            ImGuiWindowFlags_NoBringToFrontOnFocus;
        ImGui::Begin("Root", nullptr, root_flags);

        // 3px crimson top-edge alert bar whenever E-STOP is engaged
        if (g_app.estop_active) {
            ImGui::GetForegroundDrawList()->AddRectFilled(
                ImVec2(0.0f, 0.0f),
                ImVec2(disp_sz.x, dp(3.0f)),
                IM_COL32(215, 48, 48, 255)
            );
        }

        // Persistent slim top telemetry strip (visible across all 4 tabs)
        draw_telemetry_strip(snap);
        ImGui::Spacing();

        const bool is_connected  = (snap.state == ConnectionState::Connected);
        const bool is_connecting = (snap.state == ConnectionState::Connecting);
        const bool tuning_dirty  = !g_app.has_synced_tune ||
                                   !g_app.cfg.tune.approx_eq(g_app.last_pushed_tune);

        if (ImGui::BeginTabBar("MainTabs")) {
            // ================= TAB 1: DRIVE =================
            if (ImGui::BeginTabItem("Drive")) {
                ImGui::Spacing();

                // Row 1: Host, Port, Connect/Disconnect, Scan
                const float avail_w = ImGui::GetContentRegionAvail().x;
                const float port_w  = dp(64.0f);
                const float conn_w  = dp(96.0f);
                const float scan_w  = dp(74.0f);
                const float spacing = ImGui::GetStyle().ItemSpacing.x;
                const float host_w  = std::max(dp(120.0f), avail_w - port_w - conn_w - scan_w - spacing * 3.0f);

                ImGui::SetNextItemWidth(host_w);
                bool enter_host = ImGui::InputText("##host", g_app.cfg.host, sizeof(g_app.cfg.host),
                                                   ImGuiInputTextFlags_EnterReturnsTrue);
                ImGui::SameLine();
                ImGui::SetNextItemWidth(port_w);
                bool enter_port = ImGui::InputInt("##port", &g_app.cfg.port, 0, 0,
                                                  ImGuiInputTextFlags_EnterReturnsTrue);
                if (enter_host || enter_port) {
                    start_connect_to_host();
                }

                ImGui::SameLine();
                if (is_connected) {
                    if (ImGui::Button("Disconnect", ImVec2(conn_w, 0))) {
                        ImGui::SetWindowFocus(nullptr);
                        g_app.udp.disconnect();
                    }
                } else if (is_connecting) {
                    if (ImGui::Button("Cancel", ImVec2(conn_w, 0))) {
                        ImGui::SetWindowFocus(nullptr);
                        g_app.udp.disconnect();
                    }
                } else {
                    ImGui::PushStyleColor(ImGuiCol_Button, kColAccent);
                    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, kColAccentHover);
                    if (ImGui::Button("Connect", ImVec2(conn_w, 0))) {
                        start_connect_to_host();
                    }
                    ImGui::PopStyleColor(2);
                }

                ImGui::SameLine();
                const bool scanning = g_app.udp.is_scanning();
                ImGui::BeginDisabled(scanning);
                if (ImGui::Button(scanning ? "Scan..." : "Scan", ImVec2(scan_w, 0))) {
                    g_app.scan_msg.clear();
                    g_app.udp.start_scan(g_app.cfg.port);
                }
                ImGui::EndDisabled();

                // Row 2: Quick-target chips
                ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(dp(7.0f), dp(2.0f)));
                auto draw_target_chip = [&](const char* label, const char* target_host) {
                    bool active = (std::strcmp(g_app.cfg.host, target_host) == 0);
                    if (active) {
                        ImGui::PushStyleColor(ImGuiCol_Border, kColAccent);
                    }
                    if (ImGui::Button(label)) {
                        std::snprintf(g_app.cfg.host, sizeof(g_app.cfg.host), "%s", target_host);
                        start_connect_to_host();
                    }
                    if (active) {
                        ImGui::PopStyleColor();
                    }
                };

                draw_target_chip("outlaw.local", "outlaw.local");
                ImGui::SameLine();
                draw_target_chip("192.168.4.1 (AP)", "192.168.4.1");
                if (g_app.cfg.last_ip[0] != '\0' &&
                    std::strcmp(g_app.cfg.last_ip, "192.168.4.1") != 0 &&
                    std::strcmp(g_app.cfg.last_ip, "outlaw.local") != 0) {
                    ImGui::SameLine();
                    draw_target_chip(g_app.cfg.last_ip, g_app.cfg.last_ip);
                }
                ImGui::PopStyleVar();

                // Single contextual inline feedback line (never clutters idle state)
                if (want_text) {
                    ImGui::TextColored(kColAmber, "Text input active - press Esc to drive");
                } else if (now < g_app.estop_hint_until) {
                    ImGui::TextColored(kColAmber, "Release keys/stick first to clear E-STOP");
                } else if (snap.state == ConnectionState::Error && !snap.last_error.empty()) {
                    ImGui::TextColored(kColCrimson, "%s", snap.last_error.c_str());
                } else if (!g_app.scan_msg.empty()) {
                    ImGui::TextColored(ImVec4(0.55f, 0.76f, 0.96f, 1.0f), "%s", g_app.scan_msg.c_str());
                } else {
                    ImGui::Dummy(ImVec2(0.0f, ImGui::GetTextLineHeight()));
                }

                ImGui::Separator();
                ImGui::Spacing();

                // Input indicator + live WASD keycaps row
                const float speed_row_y = ImGui::GetCursorPosY();
                ImGui::AlignTextToFramePadding();
                ImGui::Text("Speed Limit (LB / RB)");
                ImGui::SameLine();
                std::string short_input = active_input;
                if (short_input.size() > 14) {
                    short_input = short_input.substr(0, 11) + "...";
                }
                char in_buf[64];
                std::snprintf(in_buf, sizeof(in_buf), "Input: %s%s",
                              short_input.c_str(), (jid >= 0 && !use_gp) ? " (+GP)" : "");
                const float keycaps_w = dp(18.0f) * 4.0f + dp(3.0f) * 3.0f;
                const float in_txt_w  = ImGui::CalcTextSize(in_buf).x;
                const float right_pos = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x -
                                        keycaps_w - in_txt_w - dp(10.0f);
                if (right_pos > ImGui::GetCursorPosX() + dp(8.0f)) {
                    ImGui::SetCursorPosX(right_pos);
                }
                ImGui::AlignTextToFramePadding();
                ImGui::TextColored(kColMuted, "%s", in_buf);
                ImGui::SameLine();
                ImGui::SetCursorPosY(speed_row_y);
                draw_wasd_keycaps(key_fwd, key_left, key_back, key_right);

                // Speed limit 3-button segmented bar
                const char* cap_labels[3] = {"50% Indoor", "75% Normal", "100% Max"};
                const float seg_w = (ImGui::GetContentRegionAvail().x - spacing * 2.0f) / 3.0f;
                for (int i = 0; i < 3; ++i) {
                    if (i > 0) ImGui::SameLine();
                    bool sel = (g_app.cfg.speed_cap_idx == i);
                    if (sel) {
                        ImGui::PushStyleColor(ImGuiCol_Button, kColAccent);
                        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, kColAccentHover);
                    }
                    if (ImGui::Button(cap_labels[i], ImVec2(seg_w, dp(29.0f)))) {
                        g_app.cfg.speed_cap_idx = i;
                        save_config(g_app.cfg);
                    }
                    if (sel) ImGui::PopStyleColor(2);
                }

                ImGui::Spacing();
                ImGui::Separator();
                ImGui::Spacing();

                // Instrumentation Row: 96x96 Command Vector Box + Applied/Commanded Motor Bars
                const float vec_side = dp(96.0f);
                const float inst_gap = dp(14.0f);
                const float bars_w   = std::max(dp(160.0f), ImGui::GetContentRegionAvail().x - vec_side - inst_gap);

                ImGui::BeginGroup();
                draw_command_vector_box(scaled_s, scaled_t, g_app.cfg.deadzone, g_app.estop_active);
                ImGui::EndGroup();

                ImGui::SameLine(0.0f, inst_gap);

                ImGui::BeginGroup();
                draw_motor_bar("Left Motor",  snap.link_alive ? snap.status.applied_l : 0, cmd_l, bars_w);
                ImGui::Spacing();
                draw_motor_bar("Right Motor", snap.link_alive ? snap.status.applied_r : 0, cmd_r, bars_w);
                ImGui::EndGroup();

                ImGui::Spacing();

                // Monospace live command readout
                ImGui::PushFont(g_app.font_mono);
                ImGui::TextColored(kColMuted, "Cmd  T:%+04d   S:%+04d", throttle_cmd, steer_cmd);
                ImGui::SameLine();
                const char* rate_lbl = "25 Hz UDP";
                float rate_x = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x -
                               ImGui::CalcTextSize(rate_lbl).x;
                if (rate_x > ImGui::GetCursorPosX() + dp(8.0f)) {
                    ImGui::SetCursorPosX(rate_x);
                }
                ImGui::TextColored(kColMuted, "%s", rate_lbl);
                ImGui::PopFont();

                // Push E-STOP bar cleanly to bottom
                const float estop_h = dp(42.0f);
                const float avail_y = ImGui::GetContentRegionAvail().y;
                if (avail_y > estop_h + dp(6.0f)) {
                    ImGui::Dummy(ImVec2(0.0f, avail_y - estop_h - dp(4.0f)));
                }

                if (g_app.estop_active) {
                    ImGui::PushStyleColor(ImGuiCol_Button,        ImVec4(0.76f, 0.16f, 0.16f, 1.00f));
                    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.86f, 0.22f, 0.22f, 1.00f));
                    ImGui::PushStyleColor(ImGuiCol_ButtonActive,  ImVec4(0.66f, 0.12f, 0.12f, 1.00f));
                    if (ImGui::Button("E-STOP ACTIVE  (Click or Space/B when neutral to Release)",
                                      ImVec2(-1.0f, estop_h))) {
                        if (inputs_neutral) {
                            g_app.estop_active = false;
                            g_app.udp.set_drive_command(0, 0, false);
                        } else {
                            g_app.estop_hint_until = now + 2.2;
                        }
                    }
                    ImGui::PopStyleColor(3);
                } else {
                    ImGui::PushStyleColor(ImGuiCol_Button,        ImVec4(0.42f, 0.14f, 0.14f, 1.00f));
                    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.64f, 0.18f, 0.18f, 1.00f));
                    ImGui::PushStyleColor(ImGuiCol_ButtonActive,  ImVec4(0.76f, 0.16f, 0.16f, 1.00f));
                    if (ImGui::Button("E-STOP  (Space / B)", ImVec2(-1.0f, estop_h))) {
                        g_app.estop_active = true;
                        g_app.udp.set_drive_command(0, 0, true);
                    }
                    ImGui::PopStyleColor(3);
                }

                ImGui::EndTabItem();
            }

            // ================= TAB 2: CONTROLS =================
            if (ImGui::BeginTabItem("Controls")) {
                ImGui::Spacing();
                ImGui::Text("Keyboard Bindings");
                ImGui::Separator();
                ImGui::Spacing();

                for (int i = 0; i < ACT_COUNT; ++i) {
                    ImGui::AlignTextToFramePadding();
                    ImGui::Text("%-16s", kActionLabels[i]);
                    ImGui::SameLine(dp(160.0f));
                    const bool is_rebinding = (g_app.rebinding_slot == i);
                    std::string label = is_rebinding
                                            ? "Press a key... (Esc cancel)"
                                            : key_name(g_app.cfg.keys[i]);
                    label += "##bind" + std::to_string(i);
                    if (is_rebinding) {
                        ImGui::PushStyleColor(ImGuiCol_Button, kColAccent);
                    }
                    if (ImGui::Button(label.c_str(), ImVec2(dp(220.0f), 0))) {
                        g_app.rebinding_slot = i;
                    }
                    if (is_rebinding) {
                        ImGui::PopStyleColor();
                    }
                }

                ImGui::Spacing();
                if (ImGui::Button("Reset WASD", ImVec2(dp(110.0f), 0))) {
                    g_app.cfg.keys[ACT_FWD]   = GLFW_KEY_W;
                    g_app.cfg.keys[ACT_BACK]  = GLFW_KEY_S;
                    g_app.cfg.keys[ACT_LEFT]  = GLFW_KEY_A;
                    g_app.cfg.keys[ACT_RIGHT] = GLFW_KEY_D;
                    g_app.cfg.keys[ACT_ESTOP] = GLFW_KEY_SPACE;
                    g_app.rebinding_slot = -1;
                    save_config(g_app.cfg);
                }
                ImGui::SameLine();
                if (ImGui::Button("Use Arrow Keys", ImVec2(dp(130.0f), 0))) {
                    g_app.cfg.keys[ACT_FWD]   = GLFW_KEY_UP;
                    g_app.cfg.keys[ACT_BACK]  = GLFW_KEY_DOWN;
                    g_app.cfg.keys[ACT_LEFT]  = GLFW_KEY_LEFT;
                    g_app.cfg.keys[ACT_RIGHT] = GLFW_KEY_RIGHT;
                    g_app.cfg.keys[ACT_ESTOP] = GLFW_KEY_SPACE;
                    g_app.rebinding_slot = -1;
                    save_config(g_app.cfg);
                }

                ImGui::Spacing();
                ImGui::Spacing();
                ImGui::Text("Gamepad (8BitDo / XInput)");
                ImGui::Separator();
                ImGui::Spacing();

                if (jid >= 0) {
                    const char* gname = glfwGetGamepadName(jid);
                    ImGui::TextColored(kColGreen, "Detected: %s", gname ? gname : "Gamepad");
                } else {
                    ImGui::TextColored(kColMuted, "No gamepad detected (connect in XInput mode)");
                }

                if (ImGui::RadioButton("Auto (Stick + RT/LT)", g_app.cfg.gamepad_mode == 0)) {
                    g_app.cfg.gamepad_mode = 0;
                    save_config(g_app.cfg);
                }
                ImGui::SameLine();
                if (ImGui::RadioButton("Left Stick", g_app.cfg.gamepad_mode == 1)) {
                    g_app.cfg.gamepad_mode = 1;
                    save_config(g_app.cfg);
                }
                ImGui::SameLine();
                if (ImGui::RadioButton("RT / LT", g_app.cfg.gamepad_mode == 2)) {
                    g_app.cfg.gamepad_mode = 2;
                    save_config(g_app.cfg);
                }

                ImGui::SetNextItemWidth(dp(260.0f));
                if (ImGui::SliderFloat("Stick Deadzone", &g_app.cfg.deadzone, 0.04f, 0.30f, "%.2f")) {
                    save_config(g_app.cfg);
                }

                ImGui::Spacing();
                ImGui::PushFont(g_app.font_mono);
                ImGui::TextColored(kColMuted, "Live -> Throttle: %+.2f   Steer: %+.2f", gp_t, gp_s);
                ImGui::TextColored(kColMuted, "Raw  -> LX:%+.2f  LY:%+.2f  LT:%+.2f  RT:%+.2f",
                                   g_app.raw_lx, g_app.raw_ly, g_app.raw_lt, g_app.raw_rt);
                ImGui::PopFont();

                ImGui::EndTabItem();
            }

            // ================= TAB 3: TUNING =================
            if (ImGui::BeginTabItem("Tuning")) {
                ImGui::Spacing();
                ImGui::AlignTextToFramePadding();
                ImGui::Text("Floor Calibration (UDP)");
                ImGui::SameLine();
                if (tuning_dirty) {
                    draw_badge("Unsynced", IM_COL32(214, 148, 32, 255), IM_COL32(20, 22, 26, 255));
                } else {
                    draw_badge("Synced", IM_COL32(46, 138, 82, 255), IM_COL32(240, 246, 242, 255));
                }
                ImGui::Separator();
                ImGui::Spacing();

                bool slider_done = false;
                ImGui::SliderInt("Max PWM", &g_app.cfg.tune.max_pwm, 80, 255);
                slider_done |= ImGui::IsItemDeactivatedAfterEdit();
                ImGui::SliderInt("Ramp Step (per 15 ms)", &g_app.cfg.tune.ramp_step, 5, 100);
                slider_done |= ImGui::IsItemDeactivatedAfterEdit();
                ImGui::SliderFloat("Pivot Steer Scale", &g_app.cfg.tune.steer_pivot, 0.20f, 1.50f, "%.2f");
                slider_done |= ImGui::IsItemDeactivatedAfterEdit();
                ImGui::SliderFloat("Drive Steer Scale", &g_app.cfg.tune.steer_drive, 0.20f, 1.50f, "%.2f");
                slider_done |= ImGui::IsItemDeactivatedAfterEdit();
                ImGui::SliderFloat("Left Motor Trim", &g_app.cfg.tune.left_trim, 0.70f, 1.00f, "%.2f");
                slider_done |= ImGui::IsItemDeactivatedAfterEdit();
                ImGui::SliderFloat("Right Motor Trim", &g_app.cfg.tune.right_trim, 0.70f, 1.00f, "%.2f");
                slider_done |= ImGui::IsItemDeactivatedAfterEdit();
                if (slider_done) {
                    save_config(g_app.cfg);
                }

                ImGui::Spacing();
                if (ImGui::Checkbox("Auto-sync on connect", &g_app.cfg.auto_sync_tune)) {
                    save_config(g_app.cfg);
                }

                ImGui::Spacing();
                ImGui::PushStyleColor(ImGuiCol_Button, kColAccent);
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered, kColAccentHover);
                if (ImGui::Button("Apply to OUTLAW", ImVec2(dp(160.0f), dp(32.0f)))) {
                    save_config(g_app.cfg);
                    if (is_connected) {
                        push_tuning_to_outlaw("Tuning sent to OUTLAW.");
                    } else {
                        g_app.tune_msg = "Saved locally (connect first to push).";
                    }
                }
                ImGui::PopStyleColor(2);

                ImGui::SameLine();
                if (ImGui::Button("Reset Defaults", ImVec2(dp(130.0f), dp(32.0f)))) {
                    g_app.cfg.tune = TuneParams{};
                    save_config(g_app.cfg);
                    g_app.tune_msg = "Defaults restored locally.";
                }

                if (!g_app.tune_msg.empty()) {
                    ImGui::Spacing();
                    ImGui::TextColored(ImVec4(0.55f, 0.76f, 0.96f, 1.0f), "%s", g_app.tune_msg.c_str());
                }

                ImGui::EndTabItem();
            }

            // ================= TAB 4: WI-FI =================
            if (ImGui::BeginTabItem("Wi-Fi")) {
                ImGui::Spacing();

                const std::string target_ip = !snap.resolved_ip.empty() ? snap.resolved_ip : "192.168.4.1";
                const std::string mode_str  = !snap.status.mode.empty() ? snap.status.mode
                                              : (is_connected ? "Connected" : "Offline");

                ImGui::PushFont(g_app.font_mono);
                if (is_connected) {
                    ImGui::Text("Target: %s   Mode: %s%s%s",
                                snap.resolved_ip.c_str(),
                                mode_str.c_str(),
                                snap.status.ssid.empty() ? "" : "   SSID: ",
                                snap.status.ssid.c_str());
                } else {
                    ImGui::TextColored(kColMuted, "Target: Offline   (Connect on Drive tab first)");
                }
                ImGui::PopFont();

                ImGui::TextColored(kColMuted, "Fallback AP: OUTLAW-SETUP (pass: outlaw1234) @ 192.168.4.1");
                ImGui::TextColored(kColMuted, "Web UI: http://%s/", target_ip.c_str());

                if (want_text) {
                    ImGui::TextColored(kColAmber, "Text input active - press Esc to drive");
                }

                ImGui::Separator();
                ImGui::Spacing();

                const float field_w = dp(260.0f);
                ImGui::AlignTextToFramePadding();
                ImGui::Text("SSID");
                ImGui::SameLine(dp(84.0f));
                ImGui::SetNextItemWidth(field_w);
                ImGui::InputText("##wifi_ssid", g_app.wifi_ssid, sizeof(g_app.wifi_ssid));

                ImGui::AlignTextToFramePadding();
                ImGui::Text("Password");
                ImGui::SameLine(dp(84.0f));
                ImGui::SetNextItemWidth(field_w);
                ImGuiInputTextFlags pass_flags = g_app.show_wifi_pass ? 0 : ImGuiInputTextFlags_Password;
                ImGui::InputText("##wifi_pass", g_app.wifi_pass, sizeof(g_app.wifi_pass), pass_flags);
                ImGui::SameLine();
                ImGui::Checkbox("Show", &g_app.show_wifi_pass);

                ImGui::Spacing();
                ImGui::Spacing();

                ImGui::BeginDisabled(!is_connected);
                ImGui::PushStyleColor(ImGuiCol_Button, kColAccent);
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered, kColAccentHover);
                if (ImGui::Button("Save & Switch Wi-Fi", ImVec2(dp(170.0f), dp(32.0f)))) {
                    std::string ssid(g_app.wifi_ssid);
                    std::string pass(g_app.wifi_pass);
                    if (ssid.empty()) {
                        g_app.wifi_msg_ok = false;
                        g_app.wifi_msg    = "SSID cannot be empty.";
                    } else if (ssid.size() > 32) {
                        g_app.wifi_msg_ok = false;
                        g_app.wifi_msg    = "SSID exceeds 32 characters.";
                    } else if (!pass.empty() && pass.size() < 8) {
                        g_app.wifi_msg_ok = false;
                        g_app.wifi_msg    = "WPA2 password must be 8-63 characters (or empty for open Wi-Fi).";
                    } else if (pass.size() > 63) {
                        g_app.wifi_msg_ok = false;
                        g_app.wifi_msg    = "Password exceeds 63 characters.";
                    } else {
                        ImGui::SetWindowFocus(nullptr);
                        g_app.udp.send_wifi_config(ssid, pass);
                        g_app.wifi_msg_ok = true;
                        g_app.wifi_msg    = "Sent Wi-Fi credentials to OUTLAW (waiting for ACK)...";
                    }
                }
                ImGui::PopStyleColor(2);

                ImGui::SameLine();
                if (ImGui::Button("Force AP Mode", ImVec2(dp(135.0f), dp(32.0f)))) {
                    ImGui::SetWindowFocus(nullptr);
                    g_app.udp.send_force_ap();
                    g_app.wifi_msg_ok = true;
                    g_app.wifi_msg    = "Sent AP mode request (OUTLAW-SETUP @ 192.168.4.1)...";
                }
                ImGui::EndDisabled();

                if (!g_app.wifi_msg.empty()) {
                    ImGui::Spacing();
                    ImGui::TextColored(g_app.wifi_msg_ok ? kColGreen : kColCrimson,
                                       "%s", g_app.wifi_msg.c_str());
                }

                ImGui::EndTabItem();
            }

            ImGui::EndTabBar();
        }

        ImGui::End();

        ImGui::Render();
        int fb_w = 0, fb_h = 0;
        glfwGetFramebufferSize(window, &fb_w, &fb_h);
        glViewport(0, 0, fb_w, fb_h);
        glClearColor(kColCanvas.x, kColCanvas.y, kColCanvas.z, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
        glfwSwapBuffers(window);
    }

    // Clean shutdown: sends 2x E-STOP packets and joins all worker/scan threads
    g_app.udp.disconnect();

    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplGlfw_Shutdown();
    ImGui::DestroyContext();
    glfwDestroyWindow(window);
    glfwTerminate();
    return 0;
}
