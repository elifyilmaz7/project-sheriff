// sheriff_demo: server module demo. The real sheriff_server runs with the fake vehicle (mock_sheriff.h,
// inside this program) and a small fake UI. Six scenarios follow the Server tests in the documentation
// (SRV-T1 ... SRV-T6). Each one prints its result and saves its measurements as a CSV file
// (open it in Excel / LibreOffice to draw the plot).
//
// 1) start the server with its own database (so sheriff.db is not touched):
//      sheriff_server --port 8123 --key demo --db demo.db
// 2) in a second terminal (takes about one minute):
//      sheriff_demo --port 8123 --key demo              CSV files go to demo_results/
//      sheriff_demo --port 8123 --key demo --out DIR
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <map>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include <ixwebsocket/IXHttpClient.h>
#include <ixwebsocket/IXNetSystem.h>
#include <ixwebsocket/IXWebSocket.h>

#include "mock_sheriff.h"

using sheriff::json;
using sheriff_mock::Faults;
using sheriff_mock::MockSheriff;
using Clock = std::chrono::steady_clock;

namespace {

// a short mission (about 8 s) with all 8 phases and one target loss
const sheriff_mock::Scenario SHORT_MISSION = {{"PATROL", 1.5}, {"ACQUIRE", 0.5}, {"PURSUIT", 1.5}, {"LOST", 0.7},
                                              {"ACQUIRE", 0.3}, {"PURSUIT", 1.0}, {"APPROACH", 1.0}, {"ALIGN", 0.5},
                                              {"DOCUMENT", 1.0}, {"NOTIFY", 0.5}};
const std::vector<std::string> PHASES = {"PATROL", "ACQUIRE", "PURSUIT", "LOST", "APPROACH", "ALIGN", "DOCUMENT", "NOTIFY"};

void sleep_s(double s) { std::this_thread::sleep_for(std::chrono::milliseconds(static_cast<int>(s * 1000))); }
std::string str(const json& v) { return v.is_string() ? v.get<std::string>() : v.dump(); }
void say(const std::string& text) { std::cout << "  " << text << std::endl; }

std::string fmt(const char* f, double v) {
    char buf[64];
    std::snprintf(buf, sizeof buf, f, v);
    return buf;
}

// Writes rows of values as a CSV file
class Csv {
public:
    Csv(const std::filesystem::path& path, const std::vector<std::string>& header) : out_(path), path_(path) {
        row(header);
    }
    template <typename... T>
    void add(const T&... v) {
        std::vector<std::string> cells;
        (cells.push_back(cell(v)), ...);
        row(cells);
    }
    ~Csv() { std::cout << "  saved " << path_.string() << std::endl; }

private:
    static std::string cell(const std::string& s) { return s; }
    static std::string cell(const char* s) { return s; }
    template <typename N>
    static std::string cell(N n) {
        std::ostringstream o;
        o << n;
        return o.str();
    }
    void row(const std::vector<std::string>& cells) {
        for (std::size_t i = 0; i < cells.size(); ++i) out_ << (i ? "," : "") << cells[i];
        out_ << "\n";
    }
    std::ofstream out_;
    std::filesystem::path path_;
};

// Fake operator screen: connects like the real UI, keeps every message with its arrival time
class FakeUI {
public:
    void connect(const std::string& url) {
        t0_ = Clock::now();
        ws_.setUrl(url);
        ws_.setOnMessageCallback([this](const ix::WebSocketMessagePtr& msg) {
            if (msg->type == ix::WebSocketMessageType::Open) open_ = true;
            else if (msg->type == ix::WebSocketMessageType::Message) {
                json m = json::parse(msg->str, nullptr, false);
                if (!m.is_object()) return;
                std::lock_guard<std::mutex> lk(m_);
                msgs_.push_back({now(), m});
            }
        });
        ws_.start();
        for (int i = 0; i < 100 && !open_; ++i) sleep_s(0.05);
        if (!open_) throw std::runtime_error("the fake UI could not connect (is sheriff_server running with this key?)");
    }
    void close() { ws_.stop(); }

    double now() const { return std::chrono::duration<double>(Clock::now() - t0_).count(); }

    // Sends a command with a new cmd_id; gives (cmd_id, time sent)
    std::pair<long long, double> send(json cmd) {
        long long id = next_id_++;
        cmd["cmd_id"] = id;
        double t = now();
        ws_.sendText(cmd.dump());
        return {id, t};
    }

    // Messages of one type since time `after`
    std::vector<std::pair<double, json>> of(const std::string& type, double after = 0) {
        std::lock_guard<std::mutex> lk(m_);
        std::vector<std::pair<double, json>> out;
        for (const auto& [t, m] : msgs_)
            if (t >= after && m.value("type", "") == type) out.push_back({t, m});
        return out;
    }

    // Waits for the ack of cmd_id; gives its arrival time (or -1)
    double wait_ack(long long cmd_id, double timeout = 2.0, bool ok_only = true) {
        double end = now() + timeout;
        while (now() < end) {
            for (const auto& [t, m] : of("ack"))
                if (m.value("cmd_id", -1LL) == cmd_id && (!ok_only || m.value("ok", false))) return t;
            sleep_s(0.005);
        }
        return -1;
    }

private:
    ix::WebSocket ws_;
    std::atomic<bool> open_{false};
    Clock::time_point t0_;
    std::mutex m_;
    std::vector<std::pair<double, json>> msgs_;
    long long next_id_ = 1;
};

class Demo {
public:
    Demo(const std::string& host, int port, std::string key, std::filesystem::path out)
        : http_base_("http://" + host + ":" + std::to_string(port)),
          ws_base_("ws://" + host + ":" + std::to_string(port)),
          key_(std::move(key)),
          out_(std::move(out)) {}

    void run_all() {
        std::filesystem::create_directories(out_);
        ui_.connect(ws_base_ + "/ws/ui?key=" + key_);
        std::cout << "1/6 mission (START_MISSION, telemetry, events, saving)" << std::endl;
        long long mid = mission_scenario();
        std::cout << "2/6 validation of wrong messages" << std::endl;
        validation_scenario();
        std::cout << "3/6 message loss" << std::endl;
        loss_scenario();
        std::cout << "4/6 link cut" << std::endl;
        link_cut_scenario();
        std::cout << "5/6 commands and STOP repeat" << std::endl;
        command_scenario();
        std::cout << "6/6 replay" << std::endl;
        replay_scenario(mid, 2.0);
        ui_.close();
    }

private:
    std::pair<int, json> get(const std::string& path) {
        ix::HttpClient http;
        auto args = http.createRequest();
        args->connectTimeout = 3;
        args->transferTimeout = 5;
        auto res = http.get(http_base_ + path, args);
        return {res->statusCode, json::parse(res->body, nullptr, false)};
    }

    // Runs a fresh fake vehicle for `seconds`. `sample` is called every 0.25 s, `during` once after connecting.
    json run_vehicle(double seconds, const Faults& faults = {}, const sheriff_mock::Scenario& scenario = SHORT_MISSION,
                     const std::function<void(double)>& sample = nullptr,
                     const std::function<void(MockSheriff&)>& during = nullptr) {
        sheriff_mock::Settings s;
        s.url = ws_base_ + "/ws/vehicle?key=" + key_;
        s.rate_hz = 30;
        s.seed = 1;
        s.scenario = scenario;
        s.faults = faults;
        s.print_status = false;
        MockSheriff car(s);
        std::atomic<bool> quit{false};
        std::thread th([&] { car.run(quit); });
        for (int i = 0; i < 100 && !car.connected(); ++i) sleep_s(0.02);
        double start = ui_.now();
        if (during) during(car);
        while (ui_.now() - start < seconds) {
            if (sample) sample(ui_.now() - start);
            sleep_s(0.25);
        }
        json snap = car.snapshot();
        quit = true;
        th.join();
        sleep_s(0.3);
        return snap;
    }

    long long mission_scenario() {
        double t0 = ui_.now();
        json snap = run_vehicle(9.5, {}, SHORT_MISSION, nullptr, [&](MockSheriff&) {
            ui_.send({{"type", "COMMAND"}, {"action", "START_MISSION"}});
        });
        auto tel = ui_.of("telemetry", t0);
        auto evs = ui_.of("event", t0);
        {
            Csv csv(out_ / "1_mission_phases.csv", {"time_s", "phase", "phase_index"});
            for (const auto& [t, m] : tel) {
                std::string ph = m.value("phase", "");
                auto idx = std::find(PHASES.begin(), PHASES.end(), ph) - PHASES.begin();
                csv.add(fmt("%.3f", t - t0), ph, idx);
            }
        }
        {
            Csv csv(out_ / "1_mission_events.csv", {"time_s", "event", "phase"});
            for (const auto& [t, m] : evs) csv.add(fmt("%.3f", t - t0), str(m["event"]), str(m["phase"]));
        }
        auto [code, missions] = get("/missions");
        long long mid = missions.is_array() && !missions.empty() ? missions[0].value("id", 0LL) : 0;
        say(std::to_string(tel.size()) + " telemetry and " + std::to_string(evs.size()) + " events reached the UI");
        if (mid) {
            auto [c2, s] = get("/missions/" + std::to_string(mid));
            say("mission " + std::to_string(mid) + " saved: " + str(s["status"]) + ", " + str(s["telemetry_count"]) +
                " telemetry, captures " + str(s["captures"]) + ", target losses " + str(s["target_losses"]));
        }
        return mid;
    }

    void validation_scenario() {
        Faults f;
        f.bad_phase_every = 10;
        f.out_of_range_every = 15;
        f.bad_seq_every = 7;
        Csv csv(out_ / "2_validation.csv", {"time_s", "accepted", "rejected"});
        long long acc0 = -1, rej0 = 0;
        json reasons0 = json::object();
        json last;
        run_vehicle(4.0, f, {{"PATROL", 9999}}, [&](double t) {
            auto [code, s] = get("/status");
            if (code != 200) return;
            long long rej = 0;
            for (auto& [k, v] : s["validator"]["rejected"].items()) rej += v.get<long long>();
            if (acc0 < 0) {
                acc0 = s["validator"].value("accepted", 0LL);
                rej0 = rej;
                reasons0 = s["validator"]["rejected"];
            }
            csv.add(fmt("%.2f", t), s["validator"].value("accepted", 0LL) - acc0, rej - rej0);
        });
        last = get("/status").second;                     // after the vehicle stopped: the final counts
        json reasons = json::object();
        for (auto& [k, v] : last["validator"]["rejected"].items()) {
            long long n = v.get<long long>() - reasons0.value(k, 0LL);
            if (n) reasons[k] = n;
        }
        say("wrong messages were rejected and not passed on: " + reasons.dump());
    }

    void loss_scenario() {
        Faults f;
        f.drop = 0.1;
        Csv csv(out_ / "3_loss.csv", {"time_s", "loss_percent"});
        double last = 0;
        run_vehicle(5.0, f, {{"PATROL", 9999}}, [&](double t) {
            auto [code, s] = get("/status");
            if (code != 200) return;
            last = s["link"].value("loss_rate", 0.0) * 100;
            csv.add(fmt("%.2f", t), fmt("%.2f", last));
        });
        say("measured loss " + fmt("%.1f", last) + " % (the vehicle loses 10 %)");
    }

    void link_cut_scenario() {
        double t0 = ui_.now();
        Faults f;
        f.silence_after = 1.0;
        f.silence_for = 5.0;
        run_vehicle(8.0, f, {{"PATROL", 9999}});
        auto tel = ui_.of("telemetry", t0);
        {
            Csv csv(out_ / "4_link_cut.csv", {"time_s", "telemetry_per_0.25s"});
            std::map<int, int> bins;
            for (const auto& [t, m] : tel) bins[static_cast<int>((t - t0) / 0.25)]++;
            for (int b = 0; b < 32; ++b) csv.add(fmt("%.2f", b * 0.25), bins[b]);
        }
        double last_msg = -1, lost_at = -1, back_at = -1;
        for (const auto& [t, m] : tel)
            if (t - t0 < 4.0) last_msg = t;
        for (const auto& [t, m] : ui_.of("link", t0)) {
            std::string st = m.value("status", "");
            if (st == "LINK_LOST" && lost_at < 0 && t > last_msg) lost_at = t;
            if (st == "CONNECTED" && lost_at > 0 && back_at < 0) back_at = t;
        }
        if (lost_at > 0) say("LINK_LOST " + fmt("%.2f", lost_at - last_msg) + " s after the last message (limit 3 s)");
        if (back_at > 0) say("CONNECTED again " + fmt("%.2f", back_at - lost_at) + " s after LINK_LOST");
    }

    void command_scenario() {
        std::vector<std::pair<std::string, json>> cmds = {
            {"START_MISSION", {{"type", "COMMAND"}, {"action", "START_MISSION"}}},
            {"TUNE_PARAMS", {{"type", "TUNE_PARAMS"}, {"w_ref", 150.0}}},
            {"SERVO_OVERRIDE", {{"type", "SERVO_OVERRIDE"}, {"servo_override_en", true}, {"servo_override_deg", 30.0}}},
            {"STOP", {{"type", "COMMAND"}, {"action", "STOP"}}}};
        std::map<std::string, double> delays;
        std::vector<double> arrivals;
        run_vehicle(3.5, {}, {{"PATROL", 9999}}, nullptr, [&](MockSheriff& car) {
            for (const auto& [name, c] : cmds) {
                auto [id, sent] = ui_.send(c);
                double t = ui_.wait_ack(id);
                if (t > 0) delays[name] = (t - sent) * 1000;
            }
            // the vehicle stops answering STOP: the server repeats it every 250 ms
            car.change_faults([](Faults& f) { f.no_ack.insert("STOP"); });
            double before = car.vehicle_time();
            ui_.send({{"type", "COMMAND"}, {"action", "STOP"}});
            sleep_s(1.6);
            json snap = car.snapshot();
            for (const auto& c : snap["commands"])
                if (c.value("action", "") == "STOP" && c.value("t", 0.0) >= before) arrivals.push_back(c.value("t", 0.0) - before);
        });
        {
            Csv csv(out_ / "5_commands_ack_ms.csv", {"command", "ack_ms"});
            for (const auto& [n, d] : delays) csv.add(n, fmt("%.1f", d));
        }
        {
            Csv csv(out_ / "5_stop_repeats.csv", {"seconds_after_sent"});
            for (double a : arrivals) csv.add(fmt("%.3f", a));
        }
        json d = json::object();
        for (const auto& [n, v] : delays) d[n] = static_cast<long long>(v + 0.5);
        say("ack times (ms): " + d.dump());
        if (!arrivals.empty())
            say("unacked STOP arrived " + std::to_string(arrivals.size()) + " times in " + fmt("%.2f", arrivals.back()) + " s");
    }

    void replay_scenario(long long mid, double speed) {
        if (!mid) {
            say("no mission to replay");
            return;
        }
        ix::WebSocket ws;
        ws.setUrl(ws_base_ + "/ws/replay?id=" + std::to_string(mid) + "&key=" + key_ + "&speed=" + fmt("%g", speed));
        ws.disableAutomaticReconnection();
        std::mutex m;
        std::vector<std::pair<double, json>> got;
        std::atomic<bool> done{false};
        auto t0 = Clock::now();
        ws.setOnMessageCallback([&](const ix::WebSocketMessagePtr& msg) {
            if (msg->type == ix::WebSocketMessageType::Message) {
                json j = json::parse(msg->str, nullptr, false);
                std::lock_guard<std::mutex> lk(m);
                if (j.is_object()) got.push_back({std::chrono::duration<double>(Clock::now() - t0).count(), j});
            } else if (msg->type == ix::WebSocketMessageType::Close || msg->type == ix::WebSocketMessageType::Error) {
                done = true;
            }
        });
        ws.start();
        while (!done && std::chrono::duration<double>(Clock::now() - t0).count() < 30) sleep_s(0.05);
        ws.stop();
        std::size_t tel = 0;
        {
            Csv csv(out_ / "6_replay.csv", {"mission_time_s", "replay_time_s", "type"});
            double first_t = -1;
            for (const auto& [rt, j] : got) {
                if (!j.contains("t") || !j["t"].is_number()) continue;
                if (first_t < 0) first_t = j["t"].get<double>();
                tel += j.value("type", "") == "telemetry";
                csv.add(fmt("%.3f", j["t"].get<double>() - first_t), fmt("%.3f", rt), j.value("type", ""));
            }
        }
        auto [code, s] = get("/missions/" + std::to_string(mid));
        say("replayed " + std::to_string(got.size()) + " messages (" + std::to_string(tel) + " of " +
            str(s["telemetry_count"]) + " telemetry) in " + fmt("%.1f", got.empty() ? 0.0 : got.back().first) +
            " s at speed " + fmt("%g", speed));
    }

    std::string http_base_, ws_base_, key_;
    std::filesystem::path out_;
    FakeUI ui_;
};

}  // namespace

int main(int argc, char** argv) {
    std::string host = "127.0.0.1";
    int port = 8123;
    const char* env_key = std::getenv("SHERIFF_KEY");
    std::string key = env_key ? env_key : "";
    std::filesystem::path out = "demo_results";
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--host" && i + 1 < argc) host = argv[++i];
        else if (a == "--port" && i + 1 < argc) port = std::stoi(argv[++i]);
        else if (a == "--key" && i + 1 < argc) key = argv[++i];
        else if (a == "--out" && i + 1 < argc) out = argv[++i];
        else {
            std::cout << "sheriff_demo [--host H] [--port N] [--key K] [--out DIR]   (key default: SHERIFF_KEY)\n"
                         "Start the server first, e.g.  sheriff_server --port 8123 --key demo --db demo.db\n";
            return a == "-h" || a == "--help" ? 0 : 2;
        }
    }
    if (key.empty()) {
        std::cerr << "no access key: use --key or set SHERIFF_KEY\n";
        return 2;
    }
    ix::initNetSystem();
    int rc = 0;
    try {
        Demo(host, port, key, out).run_all();
    } catch (const std::exception& e) {
        std::cerr << e.what() << "\n";
        rc = 1;
    }
    ix::uninitNetSystem();
    return rc;
}
