// The fake SHERIFF vehicle as a class, shared by mock_sheriff (the command line program) and
// sheriff_console (the interactive demo). See mock_sheriff.cpp for what it does and its options.
#pragma once
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <deque>
#include <functional>
#include <iostream>
#include <map>
#include <mutex>
#include <optional>
#include <random>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include <ixwebsocket/IXNetSystem.h>
#include <ixwebsocket/IXWebSocket.h>

#include "schemas.h"
#include "validator.h"


namespace sheriff_mock {

using sheriff::json;

// ---------- defaults ----------
using Scenario = std::vector<std::pair<std::string, double>>;  // (phase, seconds)

// All 8 phases, including one target loss (document 4.2)
inline const Scenario DEFAULT_SCENARIO = {{"PATROL", 3},  {"ACQUIRE", 1}, {"PURSUIT", 2},  {"LOST", 1},   {"ACQUIRE", 0.5},
                                   {"PURSUIT", 2}, {"APPROACH", 2}, {"ALIGN", 1},   {"DOCUMENT", 3}, {"NOTIFY", 1}};

inline constexpr double LOCKOUT_V = 10.2;      // 3S LiPo lockout voltage (document section 3)
inline constexpr double LOW_BATTERY_V = 10.5;  // LOW_BATTERY is raised "near the 10.2 V lockout", so a little before it
inline constexpr double CAPTURE_DIST_M = 0.6;  // default capture distance until TUNE_PARAMS sets capture_dist_m

inline const std::set<std::string> TARGET_PHASES = {"ACQUIRE", "PURSUIT", "APPROACH", "ALIGN", "DOCUMENT", "NOTIFY"};

// Proportional wheel values (left, right) Control gives in each phase, -1..1
inline const std::map<std::string, std::pair<double, double>> PHASE_WHEELS = {
    {"PATROL", {0.3, 0.3}},     {"ACQUIRE", {0.15, 0.2}}, {"PURSUIT", {0.7, 0.75}}, {"LOST", {0.2, -0.2}},
    {"APPROACH", {0.3, 0.3}},   {"ALIGN", {0.08, -0.08}}, {"DOCUMENT", {0.0, 0.0}}, {"NOTIFY", {0.0, 0.0}}};

inline std::string default_url() {
    const char* key = std::getenv("SHERIFF_KEY");
    return std::string("ws://localhost:8000/ws/vehicle?key=") + (key ? key : "");
}

inline double clamp(double v, double lo, double hi) { return std::max(lo, std::min(hi, v)); }
inline double round_to(double x, int digits) {
    double p = std::pow(10.0, digits);
    return std::round(x * p) / p;
}

// ---------- settings ----------
struct Faults {
    double drop = 0;                    // chance to lose a telemetry message (seq still goes up: a gap)
    std::set<long long> skip_seqs;      // these telemetry seq numbers are never sent
    int bad_seq_every = 0;              // every Nth telemetry repeats the previous seq
    int bad_phase_every = 0;            // every Nth telemetry has an unknown phase
    int out_of_range_every = 0;         // every Nth telemetry has battery_v out of range
    std::optional<double> silence_after;  // stop sending and answering after this many seconds ...
    std::optional<double> silence_for;    // ... for this long (none = forever)
    std::set<std::string> no_ack;       // never ack these, e.g. STOP; the command still works
    std::set<std::string> reject;       // ack these with ok=false and do nothing
    double ack_delay = 0;               // wait before sending an ack
    double pong_delay = 0;              // wait before sending a pong
    std::vector<double> disconnect_at;  // close the connection at these seconds
    double reconnect_delay = 0.5;       // wait before connecting again
    bool reset_seq_on_reconnect = false;  // start seq from 0 after a reconnect
};

struct Settings {
    std::string url = default_url();
    double rate_hz = 30;
    std::string source = "sim";
    bool auto_start = false;
    Scenario scenario = DEFAULT_SCENARIO;
    std::optional<double> duration;
    unsigned seed = std::random_device{}();
    double battery_start = 12.6;
    double battery_drain = 0.005;  // volts per second
    double low_battery_v = LOW_BATTERY_V;
    bool status_json = false;    // status lines as JSON (for tests and tools)
    bool print_status = true;    // one status line per second (sheriff_console turns it off)
    bool control_stdin = false;  // quit when stdin closes or says "quit"
    Faults faults;
};

// "PATROL:3,ACQUIRE:1" -> [("PATROL", 3), ("ACQUIRE", 1)]
inline Scenario parse_scenario(const std::string& text) {
    Scenario out;
    std::stringstream ss(text);
    std::string part;
    while (std::getline(ss, part, ',')) {
        auto colon = part.find(':');
        if (colon == std::string::npos) throw std::invalid_argument("scenario item needs PHASE:SECONDS: " + part);
        std::string name = part.substr(0, colon);
        name.erase(std::remove_if(name.begin(), name.end(), ::isspace), name.end());
        std::transform(name.begin(), name.end(), name.begin(), ::toupper);
        if (std::find(sheriff::PHASES.begin(), sheriff::PHASES.end(), name) == sheriff::PHASES.end())
            throw std::invalid_argument("unknown phase " + name);
        double sec = std::stod(part.substr(colon + 1));
        if (sec <= 0) throw std::invalid_argument("phase time must be > 0: " + part);
        out.push_back({name, sec});
    }
    if (out.empty()) throw std::invalid_argument("empty scenario");
    return out;
}

// ---------- the fake vehicle ----------
class MockSheriff {
public:
    explicit MockSheriff(Settings s) : s_(std::move(s)), rng_(s_.seed), battery_(s_.battery_start) {}

    void run(const std::atomic<bool>& quit) {
        t0_ = std::chrono::steady_clock::now();
        {
            std::lock_guard<std::mutex> lk(m_);
            if (s_.auto_start) start_mission();
        }
        setup_link();
        std::thread link([this] { link_loop(); });

        const auto period = std::chrono::duration<double>(1.0 / s_.rate_hz);
        auto next_tick = std::chrono::steady_clock::now();
        double next_hb = 0, next_status = 1.0;
        while (!quit) {
            double t = now();
            if (s_.duration && t >= *s_.duration) break;
            check_disconnect(t);
            {
                std::lock_guard<std::mutex> lk(m_);
                step(t);
                flush_events();
                emit_telemetry(telemetry(t));
                if (t >= next_hb) {
                    heartbeat(t);
                    while (next_hb <= t) next_hb += 1.0;
                }
                send_due_later(t);
            }
            if (t >= next_status) {
                if (s_.print_status) print_status();
                next_status += 1.0;
            }
            next_tick += std::chrono::duration_cast<std::chrono::steady_clock::duration>(period);
            auto now_tp = std::chrono::steady_clock::now();
            if (next_tick < now_tp) next_tick = now_tp;  // running late: do not catch up with a burst
            std::this_thread::sleep_until(next_tick);
        }
        stop_link_ = true;
        ws_.close();
        link.join();
        print_final();
    }

    // ---------- live control (used by sheriff_console; thread safe) ----------
    // Changes the faults while the vehicle runs, e.g. car.change_faults([](Faults& f) { f.drop = 0.1; });
    void change_faults(const std::function<void(Faults&)>& fn) {
        std::lock_guard<std::mutex> lk(m_);
        fn(s_.faults);
    }

    // Vehicle time now (seconds since run() started)
    double vehicle_time() const { return now(); }

    // Drops the connection at the next tick; it connects again after reconnect_delay
    void disconnect_now() {
        std::lock_guard<std::mutex> lk(m_);
        auto& at = s_.faults.disconnect_at;
        at.insert(at.begin() + static_cast<std::ptrdiff_t>(disconnects_done_), now());
    }

    bool connected() {
        std::lock_guard<std::mutex> lk(m_);
        return connected_;
    }

    // What the vehicle received and its settings now
    json snapshot() {
        std::lock_guard<std::mutex> lk(m_);
        return {{"commands", commands_}, {"running", running_}, {"phase", phase_}, {"params", params_},
                {"servo_override", servo_override_ ? json(*servo_override_) : json(nullptr)},
                {"stats", stats_json()}};
    }

private:
    // vehicle time in seconds since start
    double now() const {
        return round_to(std::chrono::duration<double>(std::chrono::steady_clock::now() - t0_).count(), 3);
    }

    // True while the "silence" fault is active at time t
    bool silent(double t) const {
        const Faults& f = s_.faults;
        if (!f.silence_after) return false;
        return t >= *f.silence_after && (!f.silence_for || t < *f.silence_after + *f.silence_for);
    }

    // ---------- connection ----------
    // Connects, reads until the link closes, waits reconnect_delay, connects again.
    // (IXWebSocket's own reconnection retries at once after a drop; we want a real pause, like an outage.)
    void link_loop() {
        while (!stop_link_) {
            ix::WebSocketInitResult status = ws_.connect(3);  // on success our Open handler runs
            if (status.success) {
                ws_.run();  // returns when the connection closes
                std::lock_guard<std::mutex> lk(m_);
                connected_ = false;
            } else {
                std::lock_guard<std::mutex> lk(m_);
                stats_["connect_fail"]++;
            }
            auto until = std::chrono::steady_clock::now() +
                         std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                             std::chrono::duration<double>(s_.faults.reconnect_delay));
            while (!stop_link_ && std::chrono::steady_clock::now() < until)
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
    }

    void setup_link() {
        ws_.setUrl(s_.url);
        ws_.disableAutomaticReconnection();
        ws_.setOnMessageCallback([this](const ix::WebSocketMessagePtr& msg) {
            std::lock_guard<std::mutex> lk(m_);
            if (msg->type == ix::WebSocketMessageType::Open) {
                if (ever_connected_) {
                    stats_["reconnects"]++;
                    if (s_.faults.reset_seq_on_reconnect) seq_ = {{"telemetry", 0}, {"event", 0}, {"heartbeat", 0}};
                }
                ever_connected_ = true;
                connected_ = true;
                flush_events();
            } else if (msg->type == ix::WebSocketMessageType::Close) {
                connected_ = false;
            } else if (msg->type == ix::WebSocketMessageType::Error) {
                connected_ = false;
                stats_["link_errors"]++;
            } else if (msg->type == ix::WebSocketMessageType::Message) {
                handle(msg->str);
            }
        });
    }

    // Sends one message; false if there is no link (call with m_ held)
    bool send(const json& msg) {
        if (!connected_ || silent(now())) return false;
        if (!ws_.sendText(msg.dump()).success) {
            connected_ = false;  // the link went down; the next Open sets it again
            return false;
        }
        stats_["sent_" + msg.value("type", std::string("?"))]++;
        return true;
    }

    // Sends a message after a delay (checked every tick)
    void later(double delay, json msg) {
        if (delay <= 0) {
            send(msg);
            return;
        }
        later_.push_back({now() + delay, std::move(msg)});
    }
    void send_due_later(double t) {
        for (auto it = later_.begin(); it != later_.end();) {
            if (it->first <= t) {
                send(it->second);
                it = later_.erase(it);
            } else {
                ++it;
            }
        }
    }

    void check_disconnect(double t) {
        bool close = false;
        {
            std::lock_guard<std::mutex> lk(m_);
            const auto& at = s_.faults.disconnect_at;
            while (disconnects_done_ < at.size() && t >= at[disconnects_done_]) {
                disconnects_done_++;
                stats_["forced_disconnects"]++;
                close = close || connected_;
                connected_ = false;  // from now on nothing is sent until the next Open
            }
        }
        if (close) ws_.close();  // without the lock: close() may call our callback; link_loop reconnects
    }

    // ---------- simulation (all with m_ held) ----------
    // Moves the mission forward: battery, phase changes, events
    void step(double t) {
        double dt = t - last_t_;
        last_t_ = t;
        battery_ = std::max(0.0, battery_ - s_.battery_drain * dt);
        if (!low_battery_sent_ && battery_ < s_.low_battery_v) {
            low_battery_sent_ = true;
            event("LOW_BATTERY", {{"battery_v", round_to(battery_, 2)}});
        }
        if (!running_) return;
        double elapsed = t - mission_t0_;
        double start = 0;
        for (std::size_t i = 0; i < s_.scenario.size(); i++) {
            const auto& [phase, dur] = s_.scenario[i];
            if (elapsed < start + dur) {
                if (static_cast<long>(i) != step_idx_) {
                    step_idx_ = static_cast<long>(i);
                    enter(phase);
                }
                progress_ = (elapsed - start) / dur;
                return;
            }
            start += dur;
        }
        // scenario finished: stop moving, stay in the last phase
        running_ = false;
        stats_["missions_done"]++;
    }

    void enter(const std::string& next) {
        std::string old = phase_;
        phase_ = next;
        if (old != next) event("PHASE_CHANGE", {{"from", old}, {"to", next}});
        if (next == "ACQUIRE") event("TARGET_FOUND", {{"err_x", 120.0}, {"w", 50.0}, {"conf", 0.72}});
        else if (next == "LOST") event("TARGET_LOST");
        else if (next == "APPROACH") event("TARGET_STOPPED");
        else if (next == "NOTIFY") {
            captures_++;
            event("CAPTURE_LOGGED", {{"capture_count", captures_}});
        }
    }

    void start_mission() {
        running_ = true;
        mission_t0_ = now();
        step_idx_ = -1;
        progress_ = 0;
    }

    double gauss(double sd) { return std::normal_distribution<double>(0.0, sd)(rng_); }
    double uniform() { return std::uniform_real_distribution<double>(0.0, 1.0)(rng_); }
    json side_tof() {
        if (uniform() < 0.1) return nullptr;
        return std::uniform_int_distribution<int>(400, sheriff::TOF_MAX)(rng_);
    }

    // Builds one telemetry message (seq is filled in when sending)
    json telemetry(double t) {
        const std::string& ph = phase_;
        double p = progress_;
        bool visible = running_ && TARGET_PHASES.count(ph) > 0;
        const double half = sheriff::IMAGE_WIDTH / 2;
        json m = {{"type", "telemetry"}, {"source", s_.source}, {"seq", nullptr}, {"t", t}, {"phase", ph},
                  {"visible", visible}, {"det_source", nullptr}, {"err_x", nullptr}, {"ex_norm", nullptr},
                  {"w", nullptr}, {"conf", nullptr}, {"target_dist_m", nullptr}, {"heading_err_deg", nullptr},
                  {"target_heading_deg", nullptr}};

        std::optional<double> dist;
        if (visible) {
            double err_x = (ph == "ACQUIRE"    ? 120 * (1 - 0.3 * p)
                            : ph == "PURSUIT"  ? 80 * (1 - p)
                            : ph == "APPROACH" ? 20 * (1 - p)
                            : ph == "ALIGN"    ? 10 * (1 - p)
                                               : 0.0) + gauss(3);
            double w = ph == "ACQUIRE" ? 50 : ph == "PURSUIT" ? 50 + 150 * p : ph == "APPROACH" ? 200 + 100 * p : 300;
            dist = ph == "ACQUIRE" ? 5.0 : ph == "PURSUIT" ? 5.0 - 3.5 * p : ph == "APPROACH" ? 1.5 - 1.0 * p : 0.5;
            err_x = clamp(err_x, -half, half);
            double heading = clamp(err_x / half * 30, -sheriff::PAN_LIMIT, sheriff::PAN_LIMIT);
            m["det_source"] = uniform() < 0.1 ? "KALMAN" : "YOLO";
            m["err_x"] = round_to(err_x, 1);
            m["ex_norm"] = round_to(err_x / half, 3);
            m["w"] = round_to(clamp(w + gauss(2), 0, sheriff::IMAGE_WIDTH), 1);
            m["conf"] = round_to(clamp(0.7 + 0.25 * p + gauss(0.02), 0, 1), 3);
            dist = round_to(std::max(*dist, 0.0), 2);
            m["target_dist_m"] = *dist;
            m["heading_err_deg"] = round_to(heading, 1);
            m["target_heading_deg"] = round_to(heading * 1.2, 1);
        }

        double pan;
        if (servo_override_) pan = *servo_override_;
        else if (visible) pan = clamp(m["err_x"].get<double>() / half * 40, -sheriff::PAN_LIMIT, sheriff::PAN_LIMIT);
        else if (running_ && ph == "PATROL") pan = 45 * std::sin(t);  // camera sweeps left and right
        else pan = 0.0;

        auto [wl, wr] = running_ ? PHASE_WHEELS.at(ph) : std::pair<double, double>{0.0, 0.0};
        const double lim = sheriff::WHEEL_LIMIT;
        // what the ESP32 applies is close to what Control asked for
        double ml = round_to(clamp(wl * 0.95 + gauss(0.01), -lim, lim), 3);
        double mr = round_to(clamp(wr * 0.95 + gauss(0.01), -lim, lim), 3);
        json front = dist ? json(static_cast<int>(std::min(*dist * 1000, double(sheriff::TOF_MAX)))) : side_tof();

        m["pan_deg"] = round_to(pan, 1);
        m["wheel_l"] = wl;
        m["wheel_r"] = wr;
        m["motors_m4"] = {ml, ml, mr, mr};  // [FL, BL, FR, BR]
        m["tof"] = {side_tof(), front, side_tof()};
        m["battery_v"] = round_to(battery_, 2);
        m["wd"] = 0;
        m["capture_count_s"] = capture_seconds(t, dist);
        return m;
    }

    // capture_count_s: whole seconds the target has stayed within capture distance; 0 when it is not
    long long capture_seconds(double t, std::optional<double> dist) {
        double capture_dist = params_.value("capture_dist_m", CAPTURE_DIST_M);
        if (!dist || *dist > capture_dist) {
            in_range_since_.reset();
            return 0;
        }
        if (!in_range_since_) in_range_since_ = t;
        return static_cast<long long>(t - *in_range_since_);
    }

    // Puts the seq in, applies the telemetry faults and sends
    void emit_telemetry(json msg) {
        if (!connected_ || silent(msg["t"].get<double>())) {
            stats_["tel_not_sent_offline"]++;
            return;
        }
        const Faults& f = s_.faults;
        long long n = ++tel_n_;
        long long& seq = seq_["telemetry"];
        bool repeat = f.bad_seq_every && n % f.bad_seq_every == 0 && seq > 0;
        msg["seq"] = repeat ? seq - 1 : seq;
        if (f.bad_phase_every && n % f.bad_phase_every == 0) {
            msg["phase"] = "FLYING";
            stats_["bad_phase_sent"]++;
        }
        if (f.out_of_range_every && n % f.out_of_range_every == 0) {
            msg["battery_v"] = 99.0;
            stats_["out_of_range_sent"]++;
        }
        bool sent;
        if ((!repeat && f.skip_seqs.count(msg["seq"].get<long long>())) || (f.drop > 0 && uniform() < f.drop)) {
            stats_["dropped"]++;  // lost "on the way": seq is used, so the server sees a gap
            sent = true;
        } else {
            sent = send(msg);  // false if the link just went down: seq is not used
        }
        if (repeat) stats_["bad_seq_sent"]++;
        else if (sent) seq++;
    }

    void heartbeat(double t) {
        if (!connected_ || silent(t)) return;
        if (send({{"type", "heartbeat"}, {"source", s_.source}, {"seq", seq_["heartbeat"]}, {"t", t}}))
            seq_["heartbeat"]++;
    }

    // Queues an event; it is sent as soon as there is a link
    void event(const std::string& name, json data = nullptr) {
        pending_.push_back({{"type", "event"}, {"source", s_.source}, {"seq", nullptr}, {"t", now()},
                            {"event", name}, {"phase", phase_}, {"data", data}});
        stats_["events_made"]++;
    }

    // Sends waiting events in order. seq is given at sending time, so it always goes up on the link.
    void flush_events() {
        while (!pending_.empty() && connected_ && !silent(now())) {
            json& ev = pending_.front();
            ev["seq"] = seq_["event"];
            if (!send(ev)) break;
            seq_["event"]++;
            pending_.pop_front();
        }
    }

    // ---------- incoming messages (m_ held) ----------
    void handle(const std::string& raw) {
        if (silent(now())) {
            stats_["ignored_while_silent"]++;
            return;
        }
        json msg = json::parse(raw, nullptr, false);
        if (msg.is_discarded() || !msg.is_object()) {
            stats_["bad_json_in"]++;
            return;
        }
        std::string type = msg.value("type", std::string());
        if (type == "ping") {
            pings_++;
            later(s_.faults.pong_delay, {{"type", "pong"}, {"id", msg.value("id", json(nullptr))}});
        } else if (type == "COMMAND" || type == "TUNE_PARAMS" || type == "SERVO_OVERRIDE") {
            command(msg);
        } else {
            stats_["unknown_in"]++;
        }
    }

    void command(const json& msg) {
        json record = msg;
        record["t"] = now();
        commands_.push_back(record);
        const Faults& f = s_.faults;
        sheriff::Result r = validator_.check_command(msg);
        if (!r.ok) {
            if (auto ack = validator_.make_ack(r)) later(f.ack_delay, *ack);
            return;
        }
        long long cmd_id = msg.at("cmd_id").get<long long>();
        std::string type = msg.at("type");
        std::string name = type == "COMMAND" ? msg.at("action").get<std::string>() : type;
        if (f.reject.count(name)) {
            later(f.ack_delay, {{"type", "ack"}, {"cmd_id", cmd_id}, {"ok", false}, {"reason", "rejected_by_mock"}});
            return;
        }
        bool ok = true;
        json reason = nullptr;
        if (name == "START_MISSION") {
            if (running_) {
                ok = false;
                reason = "already_running";
            } else {
                start_mission();
            }
        } else if (name == "STOP") {
            running_ = false;  // STOP always works, even twice
        } else if (name == "TUNE_PARAMS") {
            for (const auto& [k, v] : msg.items())
                if (k != "cmd_id" && k != "type" && !v.is_null()) params_[k] = v;
        } else if (name == "SERVO_OVERRIDE") {
            if (msg.at("servo_override_en").get<bool>()) servo_override_ = msg.at("servo_override_deg").get<double>();
            else servo_override_.reset();
        }
        if (f.no_ack.count(name)) {
            stats_["ack_withheld"]++;
            return;
        }
        later(f.ack_delay, {{"type", "ack"}, {"cmd_id", cmd_id}, {"ok", ok}, {"reason", reason}});
    }

    // ---------- output ----------
    json stats_json() const {
        json s = json::object();
        for (const auto& [k, v] : stats_) s[k] = v;
        return s;
    }

    void print_status() {
        std::lock_guard<std::mutex> lk(m_);
        if (s_.status_json) {
            std::cout << json{{"status", {{"t", now()}, {"link", connected_ ? "UP" : "DOWN"}, {"phase", phase_},
                                          {"running", running_}, {"pending", pending_.size()},
                                          {"stats", stats_json()}}}}.dump()
                      << std::endl;
            return;
        }
        auto st = [&](const char* k) { auto it = stats_.find(k); return it == stats_.end() ? 0LL : it->second; };
        char line[300];
        std::snprintf(line, sizeof line,
                      "t=%6.1fs  link=%-4s  phase=%-8s  running=%-3s  tel=%lld  evt=%lld  hb=%lld  ack=%lld  "
                      "pong=%lld  dropped=%lld  pending=%zu  reconnects=%lld",
                      now(), connected_ ? "UP" : "DOWN", phase_.c_str(), running_ ? "yes" : "no", st("sent_telemetry"),
                      st("sent_event"), st("sent_heartbeat"), st("sent_ack"), st("sent_pong"), st("dropped"),
                      pending_.size(), st("reconnects"));
        std::cout << line << std::endl;
    }

    void print_final() {
        std::lock_guard<std::mutex> lk(m_);
        json final_state = {{"stats", stats_json()},       {"commands", commands_}, {"running", running_},
                            {"phase", phase_},             {"params", params_},     {"pings", pings_},
                            {"captures", captures_},       {"pending", pending_.size()},
                            {"servo_override", servo_override_ ? json(*servo_override_) : json(nullptr)}};
        if (s_.status_json) std::cout << json{{"final", final_state}}.dump() << std::endl;
        else if (s_.print_status) std::cout << "stopped. " << final_state["stats"].dump() << std::endl;
    }

    Settings s_;
    ix::WebSocket ws_;
    std::atomic<bool> stop_link_{false};
    std::mutex m_;
    std::mt19937 rng_;
    std::chrono::steady_clock::time_point t0_;
    sheriff::Validator validator_;

    // link
    bool connected_ = false;
    bool ever_connected_ = false;
    std::map<std::string, long long> seq_ = {{"telemetry", 0}, {"event", 0}, {"heartbeat", 0}};
    std::deque<json> pending_;  // events waiting to be sent, never dropped
    std::vector<std::pair<double, json>> later_;
    std::size_t disconnects_done_ = 0;
    long long tel_n_ = 0;

    // vehicle state
    bool running_ = false;
    std::string phase_ = "PATROL";
    double mission_t0_ = 0;
    long step_idx_ = -1;
    double progress_ = 0;  // 0..1 inside the current phase
    double battery_;
    bool low_battery_sent_ = false;
    long long captures_ = 0;
    std::optional<double> in_range_since_;
    std::optional<double> servo_override_;
    json params_ = json::object();
    double last_t_ = 0;

    // records
    json commands_ = json::array();
    long long pings_ = 0;
    std::map<std::string, long long> stats_;
};

}  // namespace sheriff_mock
