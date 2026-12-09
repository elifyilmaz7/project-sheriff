#include "udp_client.hpp"

#include <GLFW/glfw3.h>
#include <imgui.h>
#include <imgui_impl_glfw.h>
#include <imgui_impl_opengl3.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <string>

namespace {

constexpr const char* kConfigFile = "outlaw_config.ini";
constexpr float kSpeedCaps[3]     = {0.50f, 0.75f, 1.00f};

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

struct AppConfig {
    char host[64]    = "outlaw.local";
    int  port        = 8888;
    int  keys[ACT_COUNT] = {
        GLFW_KEY_W, GLFW_KEY_S, GLFW_KEY_A, GLFW_KEY_D, GLFW_KEY_SPACE
    };
    float deadzone      = 0.12f;
    int   gamepad_mode  = 0; // 0: Auto (Stick + RT/LT), 1: Left Stick, 2: RT/LT
    int   speed_cap_idx = 1; // 0: 50%, 1: 75%, 2: 100%

    // Live tuning parametreleri (outlaw.ino varsayilanlari)
    int   max_pwm     = 210;
    int   ramp_step   = 25;
    float steer_pivot = 0.65f;
    float steer_drive = 1.00f;
    float left_trim   = 1.00f;
    float right_trim  = 1.00f;
};

struct AppState {
    AppConfig    cfg;
    UdpClient    udp;
    OutlawStatus status;

    bool     estop_active    = false;
    int      rebinding_slot  = -1;
    uint32_t next_seq        = 1;
    double   last_send_time  = 0.0;
    double   last_reply_time = -10.0;
    double   rtt_ms          = 0.0;
    bool     prev_b_btn      = false;
    bool     prev_lb_btn     = false;
    bool     prev_rb_btn     = false;
    std::string tune_msg;

    bool  rt_seen_rest = false;
    bool  lt_seen_rest = false;
    float raw_lx = 0.0f;
    float raw_ly = 0.0f;
    float raw_lt = -1.0f;
    float raw_rt = -1.0f;

    std::array<double, 64> seq_send_time{};
};

AppState g_app;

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

void save_config(const AppConfig& c) {
    std::ofstream f(kConfigFile);
    if (!f) return;
    f << "host=" << c.host << "\n"
      << "port=" << c.port << "\n"
      << "key_fwd=" << c.keys[ACT_FWD] << "\n"
      << "key_back=" << c.keys[ACT_BACK] << "\n"
      << "key_left=" << c.keys[ACT_LEFT] << "\n"
      << "key_right=" << c.keys[ACT_RIGHT] << "\n"
      << "key_estop=" << c.keys[ACT_ESTOP] << "\n"
      << "deadzone=" << c.deadzone << "\n"
      << "gamepad_mode=" << c.gamepad_mode << "\n"
      << "speed_cap_idx=" << c.speed_cap_idx << "\n"
      << "max_pwm=" << c.max_pwm << "\n"
      << "ramp_step=" << c.ramp_step << "\n"
      << "steer_pivot=" << c.steer_pivot << "\n"
      << "steer_drive=" << c.steer_drive << "\n"
      << "left_trim=" << c.left_trim << "\n"
      << "right_trim=" << c.right_trim << "\n";
}

void load_config(AppConfig& c) {
    std::ifstream f(kConfigFile);
    if (!f) return;
    std::string line;
    while (std::getline(f, line)) {
        size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string k = line.substr(0, eq);
        std::string v = line.substr(eq + 1);
        try {
            if (k == "host")               std::snprintf(c.host, sizeof(c.host), "%s", v.c_str());
            else if (k == "port")          c.port = std::stoi(v);
            else if (k == "key_fwd")       c.keys[ACT_FWD] = std::stoi(v);
            else if (k == "key_back")      c.keys[ACT_BACK] = std::stoi(v);
            else if (k == "key_left")      c.keys[ACT_LEFT] = std::stoi(v);
            else if (k == "key_right")     c.keys[ACT_RIGHT] = std::stoi(v);
            else if (k == "key_estop")     c.keys[ACT_ESTOP] = std::stoi(v);
            else if (k == "deadzone")      c.deadzone = std::clamp(std::stof(v), 0.02f, 0.35f);
            else if (k == "gamepad_mode")  c.gamepad_mode = std::clamp(std::stoi(v), 0, 2);
            else if (k == "speed_cap_idx") c.speed_cap_idx = std::clamp(std::stoi(v), 0, 2);
            else if (k == "max_pwm")       c.max_pwm = std::clamp(std::stoi(v), 80, 255);
            else if (k == "ramp_step")     c.ramp_step = std::clamp(std::stoi(v), 5, 100);
            else if (k == "steer_pivot")   c.steer_pivot = std::clamp(std::stof(v), 0.20f, 1.50f);
            else if (k == "steer_drive")   c.steer_drive = std::clamp(std::stof(v), 0.20f, 1.50f);
            else if (k == "left_trim")     c.left_trim = std::clamp(std::stof(v), 0.70f, 1.00f);
            else if (k == "right_trim")    c.right_trim = std::clamp(std::stof(v), 0.70f, 1.00f);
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

    if (ImGui::GetCurrentContext() && ImGui::GetIO().WantTextInput) return;

    if (key == g_app.cfg.keys[ACT_ESTOP]) {
        g_app.estop_active = !g_app.estop_active;
    }
}

void draw_motor_bar(const char* label, int pwm_val) {
    ImGui::Text("%-12s %+4d PWM", label, pwm_val);
    ImVec2 pos  = ImGui::GetCursorScreenPos();
    float  w    = ImGui::GetContentRegionAvail().x;
    float  h    = 14.0f;
    ImDrawList* dl = ImGui::GetWindowDrawList();

    dl->AddRectFilled(pos, ImVec2(pos.x + w, pos.y + h), IM_COL32(34, 37, 43, 255), 3.0f);

    float norm = std::clamp(static_cast<float>(pwm_val) / 255.0f, -1.0f, 1.0f);
    float mid  = pos.x + w * 0.5f;
    float x1   = mid;
    float x2   = mid + norm * (w * 0.5f);
    if (x2 < x1) std::swap(x1, x2);

    ImU32 col = (pwm_val >= 0) ? IM_COL32(66, 133, 244, 255) : IM_COL32(219, 138, 52, 255);
    if (std::abs(pwm_val) > 0) {
        dl->AddRectFilled(ImVec2(x1, pos.y + 1), ImVec2(x2, pos.y + h - 1), col, 2.0f);
    }
    dl->AddLine(ImVec2(mid, pos.y), ImVec2(mid, pos.y + h), IM_COL32(120, 126, 136, 200), 1.0f);

    ImGui::Dummy(ImVec2(w, h + 4.0f));
}

void apply_clean_style() {
    ImGui::StyleColorsDark();
    ImGuiStyle& s = ImGui::GetStyle();
    s.WindowRounding = 0.0f;
    s.FrameRounding  = 4.0f;
    s.GrabRounding   = 4.0f;
    s.TabRounding    = 4.0f;
    s.FramePadding   = ImVec2(8, 5);
    s.ItemSpacing    = ImVec2(8, 7);
    s.WindowPadding  = ImVec2(14, 12);

    ImVec4* c = s.Colors;
    c[ImGuiCol_WindowBg]       = ImVec4(0.11f, 0.12f, 0.14f, 1.00f);
    c[ImGuiCol_FrameBg]        = ImVec4(0.16f, 0.17f, 0.20f, 1.00f);
    c[ImGuiCol_FrameBgHovered] = ImVec4(0.21f, 0.23f, 0.27f, 1.00f);
    c[ImGuiCol_Button]         = ImVec4(0.20f, 0.22f, 0.26f, 1.00f);
    c[ImGuiCol_ButtonHovered]  = ImVec4(0.26f, 0.29f, 0.34f, 1.00f);
    c[ImGuiCol_ButtonActive]   = ImVec4(0.22f, 0.45f, 0.78f, 1.00f);
    c[ImGuiCol_Tab]            = ImVec4(0.15f, 0.16f, 0.19f, 1.00f);
    c[ImGuiCol_TabHovered]     = ImVec4(0.24f, 0.46f, 0.76f, 0.85f);
    c[ImGuiCol_TabActive]      = ImVec4(0.22f, 0.45f, 0.78f, 1.00f);
}

} // namespace

int main() {
    if (!glfwInit()) return 1;

    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 0);

    GLFWwindow* window = glfwCreateWindow(520, 460, "OUTLAW Controller", nullptr, nullptr);
    if (!window) {
        glfwTerminate();
        return 1;
    }
    glfwSetWindowSizeLimits(window, 460, 410, GLFW_DONT_CARE, GLFW_DONT_CARE);
    glfwMakeContextCurrent(window);
    glfwSwapInterval(1);

    load_config(g_app.cfg);

    glfwSetKeyCallback(window, on_key);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    apply_clean_style();
    ImGui_ImplGlfw_InitForOpenGL(window, true);
    ImGui_ImplOpenGL3_Init("#version 130");

    while (!glfwWindowShouldClose(window)) {
        glfwPollEvents();
        double now = glfwGetTime();

        // 1. Giris okuma (Klavye + 8BitDo / Gamepad)
        float kb_t = 0.0f, kb_s = 0.0f;
        if (!ImGui::GetIO().WantTextInput && g_app.rebinding_slot < 0) {
            if (glfwGetKey(window, g_app.cfg.keys[ACT_FWD])   == GLFW_PRESS) kb_t += 1.0f;
            if (glfwGetKey(window, g_app.cfg.keys[ACT_BACK])  == GLFW_PRESS) kb_t -= 1.0f;
            if (glfwGetKey(window, g_app.cfg.keys[ACT_RIGHT]) == GLFW_PRESS) kb_s += 1.0f;
            if (glfwGetKey(window, g_app.cfg.keys[ACT_LEFT])  == GLFW_PRESS) kb_s -= 1.0f;
        }

        int jid = find_active_gamepad();
        float gp_t = 0.0f, gp_s = 0.0f;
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

                // B: E-Stop toggle, LB/RB: hiz kademesi
                bool b_now  = gp.buttons[GLFW_GAMEPAD_BUTTON_B] == GLFW_PRESS;
                bool lb_now = gp.buttons[GLFW_GAMEPAD_BUTTON_LEFT_BUMPER] == GLFW_PRESS;
                bool rb_now = gp.buttons[GLFW_GAMEPAD_BUTTON_RIGHT_BUMPER] == GLFW_PRESS;

                if (b_now && !g_app.prev_b_btn) g_app.estop_active = !g_app.estop_active;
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

        bool use_gp = (std::fabs(gp_t) > 0.01f || std::fabs(gp_s) > 0.01f);
        float cap   = kSpeedCaps[g_app.cfg.speed_cap_idx];
        int throttle_cmd = static_cast<int>(std::round((use_gp ? gp_t : kb_t) * 255.0f * cap));
        int steer_cmd    = static_cast<int>(std::round((use_gp ? gp_s : kb_s) * 255.0f * cap));
        if (g_app.estop_active) {
            throttle_cmd = 0;
            steer_cmd    = 0;
        }

        // 2. 20 Hz UDP gonderim & telemetri alimi
        if (g_app.udp.is_connected()) {
            if ((now - g_app.last_send_time) >= 0.05) {
                uint32_t seq = g_app.next_seq++;
                g_app.seq_send_time[seq % g_app.seq_send_time.size()] = now;
                g_app.udp.send_drive(throttle_cmd, steer_cmd, g_app.estop_active, seq);
                g_app.last_send_time = now;
            }
            if (g_app.udp.poll_status(g_app.status)) {
                g_app.last_reply_time = now;
                double sent = g_app.seq_send_time[g_app.status.seq % g_app.seq_send_time.size()];
                if (sent > 0.0 && (now - sent) < 2.0) {
                    g_app.rtt_ms = (now - sent) * 1000.0;
                }
            }
        }

        // 3. Arayuz cizimi
        ImGui_ImplOpenGL3_NewFrame();
        ImGui_ImplGlfw_NewFrame();
        ImGui::NewFrame();

        int fb_w = 0, fb_h = 0;
        glfwGetFramebufferSize(window, &fb_w, &fb_h);
        ImGui::SetNextWindowPos(ImVec2(0, 0));
        ImGui::SetNextWindowSize(ImVec2(static_cast<float>(fb_w), static_cast<float>(fb_h)));

        ImGuiWindowFlags root_flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                                      ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse;
        ImGui::Begin("Root", nullptr, root_flags);

        if (ImGui::BeginTabBar("MainTabs")) {
            // ================= TAB 1: DRIVE =================
            if (ImGui::BeginTabItem("Drive")) {
                ImGui::Spacing();
                ImGui::SetNextItemWidth(210);
                ImGui::InputText("##host", g_app.cfg.host, sizeof(g_app.cfg.host));
                ImGui::SameLine();
                ImGui::SetNextItemWidth(72);
                ImGui::InputInt("##port", &g_app.cfg.port, 0, 0);
                ImGui::SameLine();

                if (!g_app.udp.is_connected()) {
                    if (ImGui::Button("Connect", ImVec2(-1, 0))) {
                        save_config(g_app.cfg);
                        g_app.udp.connect(g_app.cfg.host, g_app.cfg.port);
                    }
                } else {
                    if (ImGui::Button("Disconnect", ImVec2(-1, 0))) {
                        g_app.udp.send_drive(0, 0, true, g_app.next_seq++);
                        g_app.udp.disconnect();
                    }
                }

                bool link_alive = g_app.udp.is_connected() && ((now - g_app.last_reply_time) < 1.0);
                if (!g_app.udp.is_connected()) {
                    ImGui::TextColored(ImVec4(0.60f, 0.63f, 0.68f, 1.0f), "Status: Disconnected");
                    if (!g_app.udp.last_error().empty()) {
                        ImGui::TextColored(ImVec4(0.90f, 0.40f, 0.40f, 1.0f), "%s", g_app.udp.last_error().c_str());
                    }
                } else if (link_alive) {
                    ImGui::TextColored(ImVec4(0.32f, 0.80f, 0.48f, 1.0f),
                                       "Connected (%s)  |  %.0f ms  |  %d dBm",
                                       g_app.udp.resolved_ip().c_str(), g_app.rtt_ms, g_app.status.rssi_dbm);
                } else {
                    ImGui::TextColored(ImVec4(0.92f, 0.72f, 0.25f, 1.0f),
                                       "Waiting for OUTLAW reply (%s)...", g_app.udp.resolved_ip().c_str());
                }

                ImGui::Text("Input : %s%s", active_input.c_str(),
                            (jid >= 0 && !use_gp) ? "  (Gamepad ready)" : "");

                ImGui::Separator();
                ImGui::Spacing();

                ImGui::Text("Speed Limit (LB / RB):");
                const char* cap_labels[3] = {"50%  Indoor", "75%  Normal", "100%  Max"};
                float btn_w = (ImGui::GetContentRegionAvail().x - 16.0f) / 3.0f;
                for (int i = 0; i < 3; ++i) {
                    if (i > 0) ImGui::SameLine();
                    bool sel = (g_app.cfg.speed_cap_idx == i);
                    if (sel) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.22f, 0.45f, 0.78f, 1.0f));
                    if (ImGui::Button(cap_labels[i], ImVec2(btn_w, 30))) {
                        g_app.cfg.speed_cap_idx = i;
                        save_config(g_app.cfg);
                    }
                    if (sel) ImGui::PopStyleColor();
                }

                ImGui::Spacing();
                ImGui::Separator();
                ImGui::Spacing();

                draw_motor_bar("Left Motor",  link_alive ? g_app.status.applied_l : 0);
                draw_motor_bar("Right Motor", link_alive ? g_app.status.applied_r : 0);

                ImGui::TextDisabled("Cmd -> Throttle: %+4d   Steer: %+4d%s",
                                    throttle_cmd, steer_cmd,
                                    g_app.status.watchdog ? "   [WATCHDOG]" : "");

                float avail_y = ImGui::GetContentRegionAvail().y;
                if (avail_y > 52.0f) ImGui::Dummy(ImVec2(0, avail_y - 46.0f));

                if (g_app.estop_active) {
                    ImGui::PushStyleColor(ImGuiCol_Button,        ImVec4(0.75f, 0.16f, 0.16f, 1.0f));
                    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.85f, 0.22f, 0.22f, 1.0f));
                    if (ImGui::Button("E-STOP ACTIVE  (Click or Space/B to Release)", ImVec2(-1, 42))) {
                        g_app.estop_active = false;
                    }
                    ImGui::PopStyleColor(2);
                } else {
                    ImGui::PushStyleColor(ImGuiCol_Button,        ImVec4(0.42f, 0.14f, 0.14f, 1.0f));
                    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.65f, 0.18f, 0.18f, 1.0f));
                    if (ImGui::Button("E-STOP  (Space / B)", ImVec2(-1, 42))) {
                        g_app.estop_active = true;
                        g_app.udp.send_drive(0, 0, true, g_app.next_seq++);
                    }
                    ImGui::PopStyleColor(2);
                }

                ImGui::EndTabItem();
            }

            // ================= TAB 2: CONTROLS =================
            if (ImGui::BeginTabItem("Controls")) {
                ImGui::Spacing();
                ImGui::Text("Keyboard Bindings");
                ImGui::Separator();

                for (int i = 0; i < ACT_COUNT; ++i) {
                    ImGui::AlignTextToFramePadding();
                    ImGui::Text("%-16s", kActionLabels[i]);
                    ImGui::SameLine(160);
                    std::string label = (g_app.rebinding_slot == i)
                                            ? "Press a key... (Esc cancel)"
                                            : key_name(g_app.cfg.keys[i]);
                    label += "##bind" + std::to_string(i);
                    if (ImGui::Button(label.c_str(), ImVec2(210, 0))) {
                        g_app.rebinding_slot = i;
                    }
                }

                ImGui::Spacing();
                if (ImGui::Button("Reset WASD")) {
                    g_app.cfg.keys[ACT_FWD]   = GLFW_KEY_W;
                    g_app.cfg.keys[ACT_BACK]  = GLFW_KEY_S;
                    g_app.cfg.keys[ACT_LEFT]  = GLFW_KEY_A;
                    g_app.cfg.keys[ACT_RIGHT] = GLFW_KEY_D;
                    g_app.cfg.keys[ACT_ESTOP] = GLFW_KEY_SPACE;
                    g_app.rebinding_slot = -1;
                    save_config(g_app.cfg);
                }
                ImGui::SameLine();
                if (ImGui::Button("Use Arrow Keys")) {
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

                if (jid >= 0) {
                    ImGui::TextColored(ImVec4(0.32f, 0.80f, 0.48f, 1.0f),
                                       "Detected: %s", glfwGetGamepadName(jid));
                } else {
                    ImGui::TextDisabled("No gamepad detected (connect in XInput mode)");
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

                if (ImGui::SliderFloat("Stick Deadzone", &g_app.cfg.deadzone, 0.04f, 0.30f, "%.2f")) {
                    save_config(g_app.cfg);
                }

                ImGui::TextDisabled("Live -> Throttle: %+.2f   Steer: %+.2f", gp_t, gp_s);
                ImGui::TextDisabled("Raw  -> LX:%+.2f  LY:%+.2f  LT:%+.2f  RT:%+.2f",
                                    g_app.raw_lx, g_app.raw_ly, g_app.raw_lt, g_app.raw_rt);
                ImGui::EndTabItem();
            }

            // ================= TAB 3: TUNING =================
            if (ImGui::BeginTabItem("Tuning")) {
                ImGui::Spacing();
                ImGui::TextDisabled("Live floor calibration sent over UDP (no ESP32 re-flash needed)");
                ImGui::Separator();
                ImGui::Spacing();

                ImGui::SliderInt("Max PWM", &g_app.cfg.max_pwm, 80, 255);
                ImGui::SliderInt("Ramp Step (per 15 ms)", &g_app.cfg.ramp_step, 5, 100);
                ImGui::SliderFloat("Pivot Steer Scale", &g_app.cfg.steer_pivot, 0.20f, 1.50f, "%.2f");
                ImGui::SliderFloat("Drive Steer Scale", &g_app.cfg.steer_drive, 0.20f, 1.50f, "%.2f");
                ImGui::SliderFloat("Left Motor Trim", &g_app.cfg.left_trim, 0.70f, 1.00f, "%.2f");
                ImGui::SliderFloat("Right Motor Trim", &g_app.cfg.right_trim, 0.70f, 1.00f, "%.2f");

                ImGui::Spacing();
                if (ImGui::Button("Apply to OUTLAW", ImVec2(160, 32))) {
                    save_config(g_app.cfg);
                    if (g_app.udp.is_connected()) {
                        g_app.udp.send_tune(
                            g_app.cfg.max_pwm, g_app.cfg.ramp_step,
                            g_app.cfg.steer_pivot, g_app.cfg.steer_drive,
                            g_app.cfg.left_trim, g_app.cfg.right_trim,
                            g_app.next_seq++
                        );
                        g_app.tune_msg = "Sent to OUTLAW.";
                    } else {
                        g_app.tune_msg = "Saved locally (connect first to send).";
                    }
                }
                ImGui::SameLine();
                if (ImGui::Button("Reset Defaults", ImVec2(130, 32))) {
                    g_app.cfg.max_pwm     = 210;
                    g_app.cfg.ramp_step   = 25;
                    g_app.cfg.steer_pivot = 0.65f;
                    g_app.cfg.steer_drive = 1.00f;
                    g_app.cfg.left_trim   = 1.00f;
                    g_app.cfg.right_trim  = 1.00f;
                    save_config(g_app.cfg);
                    g_app.tune_msg = "Defaults restored.";
                }

                if (!g_app.tune_msg.empty()) {
                    ImGui::Spacing();
                    ImGui::TextColored(ImVec4(0.45f, 0.75f, 0.95f, 1.0f), "%s", g_app.tune_msg.c_str());
                }

                ImGui::EndTabItem();
            }

            ImGui::EndTabBar();
        }

        ImGui::End();

        ImGui::Render();
        glViewport(0, 0, fb_w, fb_h);
        glClearColor(0.11f, 0.12f, 0.14f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
        glfwSwapBuffers(window);
    }

    if (g_app.udp.is_connected()) {
        g_app.udp.send_drive(0, 0, true, g_app.next_seq++);
        g_app.udp.disconnect();
    }

    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplGlfw_Shutdown();
    ImGui::DestroyContext();
    glfwDestroyWindow(window);
    glfwTerminate();
    return 0;
}