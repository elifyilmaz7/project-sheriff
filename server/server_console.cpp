// sheriff_console: interactive server demo. You are the operator (commands from a UI) and you can also
// break the link on purpose (loss, wrong messages, silence). The fake vehicle runs inside this program;
// the server is the real sheriff_server.
//
// 1) start the server (its own database, so sheriff.db is not touched):
//      sheriff_server --port 8124 --key demo --db console.db
// 2) in a second terminal:
//      sheriff_console --port 8124 --key demo
// Then type "help" to see the commands.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <iostream>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <sstream>
#include <string>
#include <thread>

#include <ixwebsocket/IXHttpClient.h>
#include <ixwebsocket/IXNetSystem.h>
#include <ixwebsocket/IXWebSocket.h>

#include "mock_sheriff.h"

using sheriff::json;
using sheriff_mock::Faults;
using sheriff_mock::MockSheriff;

namespace {

// a short mission (about 8 s) with all 8 phases and one target loss
const sheriff_mock::Scenario MISSION = {{"PATROL", 1.5}, {"ACQUIRE", 0.5}, {"PURSUIT", 1.5}, {"LOST", 0.7},
                                        {"ACQUIRE", 0.3}, {"PURSUIT", 1.0}, {"APPROACH", 1.0}, {"ALIGN", 0.5},
                                        {"DOCUMENT", 1.0}, {"NOTIFY", 0.5}};

const char* HELP = R"(
Operator commands (sent from the fake UI to the server, the server sends them to the vehicle):
  start                 START_MISSION
  stop                  STOP
  wref <px>             TUNE_PARAMS target box width, e.g. wref 150 (above 640 is rejected)
  capture <m>           TUNE_PARAMS capture distance, e.g. capture 0.5
  servo <deg> | off     SERVO_OVERRIDE camera angle, e.g. servo 30 (above 75 is rejected)
  send <json>           any command you write yourself, e.g. send {"cmd_id": 99, "type": "COMMAND", "action": "JUMP"}

Problems on the link (the fake vehicle does them on purpose):
  loss <0..1>           lose this part of the telemetry, e.g. loss 0.1  (loss 0 = off)
  bad <N>               every Nth telemetry has a wrong phase  (bad 0 = off)
  silence <s>           the vehicle sends nothing for s seconds, e.g. silence 5
  noack on | off        the vehicle stops answering STOP, the server keeps repeating it
  reconnect             the vehicle drops the connection and connects again

Looking at the server:
  status                link, loss rate, ping, phase, accepted / rejected messages
  missions              saved missions
  summary <id>          summary of one saved mission
  replay <id>           play a saved mission back through /ws/replay (2x speed)
  wait <s>              do nothing for s seconds
  help | quit
)";

std::mutex out_mtx;

std::string clock_now() {
    std::time_t now = std::time(nullptr);
    std::tm tm_buf{};
#ifdef _WIN32
    localtime_s(&tm_buf, &now);
#else
    localtime_r(&now, &tm_buf);
#endif
    char buf[16];
    std::strftime(buf, sizeof buf, "%H:%M:%S", &tm_buf);
    return buf;
}

void say(const std::string& text) {
    std::lock_guard<std::mutex> lk(out_mtx);
    std::cout << "\n[" << clock_now() << "] " << text << std::endl;
}

void print(const std::string& text) {
    std::lock_guard<std::mutex> lk(out_mtx);
    std::cout << "  " << text << std::endl;
}

std::string str(const json& v) { return v.is_string() ? v.get<std::string>() : v.dump(); }

void sleep_s(double s) { std::this_thread::sleep_for(std::chrono::milliseconds(static_cast<int>(s * 1000))); }

// Fake operator screen: sends commands and prints what comes back
class UI {
public:
    void connect(const std::string& url) {
        ws_.setUrl(url);
        ws_.setOnMessageCallback([this](const ix::WebSocketMessagePtr& msg) {
            if (msg->type == ix::WebSocketMessageType::Open) {
                open_ = true;
            } else if (msg->type == ix::WebSocketMessageType::Message) {
                json m = json::parse(msg->str, nullptr, false);
                if (m.is_object()) show(m);
            } else if (msg->type == ix::WebSocketMessageType::Error) {
                say("UI     cannot reach the server: " + msg->errorInfo.reason);
            }
        });
        ws_.start();
        for (int i = 0; i < 100 && !open_; ++i) sleep_s(0.05);
        if (!open_) throw std::runtime_error("the UI could not connect (is sheriff_server running with this key?)");
    }

    void close() { ws_.stop(); }

    // Gives the command a cmd_id if it has none, sends it and returns the cmd_id (or null)
    json send(json cmd) {
        if (!cmd.contains("cmd_id")) {
            json with_id = {{"cmd_id", next_id_++}};
            with_id.update(cmd);
            cmd = with_id;
        }
        ws_.sendText(cmd.dump());
        print("sent: " + cmd.dump());
        return cmd.contains("cmd_id") ? cmd["cmd_id"] : json(nullptr);
    }

    void send_raw(const std::string& text) { ws_.sendText(text); }

    bool acked(const json& cmd_id) {
        std::lock_guard<std::mutex> lk(m_);
        return cmd_id.is_number_integer() && acked_.count(cmd_id.get<long long>()) > 0;
    }

    json last_telemetry() {
        std::lock_guard<std::mutex> lk(m_);
        return last_tel_;
    }

private:
    void show(const json& m) {
        std::string typ = m.value("type", "");
        if (typ == "telemetry") {
            std::lock_guard<std::mutex> lk(m_);
            last_tel_ = m;
        } else if (typ == "event") {
            std::string extra = m.contains("data") && !m["data"].is_null() ? " " + m["data"].dump() : "";
            say("EVENT  " + str(m.value("event", json(""))) + "  (phase " + str(m.value("phase", json(""))) + ")" + extra);
        } else if (typ == "ack") {
            long long id = m.value("cmd_id", 0LL);
            {
                std::lock_guard<std::mutex> lk(m_);
                acked_.insert(id);
            }
            std::string reason = m.contains("reason") && m["reason"].is_string() ? m["reason"].get<std::string>() : "";
            if (m.value("ok", false)) say("ACK    cmd " + std::to_string(id) + " OK");
            else if (reason == "timeout")
                say("ACK    cmd " + std::to_string(id) + " not confirmed within 1 s (a STOP keeps being repeated)");
            else say("ACK    cmd " + std::to_string(id) + " REJECTED: " + reason);
        } else if (typ == "link") {
            std::string status = m.value("status", "");
            std::lock_guard<std::mutex> lk(m_);
            if (status != last_link_) {
                last_link_ = status;
                say("LINK   " + status);
            }
        }
    }

    ix::WebSocket ws_;
    std::atomic<bool> open_{false};
    std::mutex m_;
    long long next_id_ = 1;
    std::set<long long> acked_;
    std::string last_link_;
    json last_tel_;
};

class Console {
public:
    Console(std::string host, int port, std::string key)
        : base_("http://" + host + ":" + std::to_string(port)),
          ws_base_("ws://" + host + ":" + std::to_string(port)),
          key_(std::move(key)) {}

    void start() {
        ui_.connect(ws_base_ + "/ws/ui?key=" + key_);
        sheriff_mock::Settings s;
        s.url = ws_base_ + "/ws/vehicle?key=" + key_;
        s.scenario = MISSION;
        s.rate_hz = 30;
        s.print_status = false;
        car_ = std::make_unique<MockSheriff>(s);
        car_thread_ = std::thread([this] { car_->run(quit_car_); });
        for (int i = 0; i < 100 && !car_->connected(); ++i) sleep_s(0.05);
        if (!car_->connected()) throw std::runtime_error("the fake vehicle could not connect");
    }

    void stop() {
        quit_car_ = true;
        if (car_thread_.joinable()) car_thread_.join();
        ui_.close();
    }

    // Runs one typed line; false = quit
    bool run(const std::string& line) {
        std::istringstream in(line);
        std::string cmd;
        in >> cmd;
        if (cmd.empty()) return true;
        std::transform(cmd.begin(), cmd.end(), cmd.begin(), ::tolower);
        std::string arg;
        std::getline(in, arg);
        arg.erase(0, arg.find_first_not_of(' '));

        if (cmd == "quit" || cmd == "exit") return false;
        if (cmd == "help") std::cout << HELP;
        else if (cmd == "start") ui_.send({{"type", "COMMAND"}, {"action", "START_MISSION"}});
        else if (cmd == "stop") ui_.send({{"type", "COMMAND"}, {"action", "STOP"}});
        else if (cmd == "wref") ui_.send({{"type", "TUNE_PARAMS"}, {"w_ref", std::stod(arg)}});
        else if (cmd == "capture") ui_.send({{"type", "TUNE_PARAMS"}, {"capture_dist_m", std::stod(arg)}});
        else if (cmd == "servo") {
            if (arg == "off") ui_.send({{"type", "SERVO_OVERRIDE"}, {"servo_override_en", false}});
            else ui_.send({{"type", "SERVO_OVERRIDE"}, {"servo_override_en", true}, {"servo_override_deg", std::stod(arg)}});
        } else if (cmd == "send") {
            json data = json::parse(arg, nullptr, false);
            if (data.is_discarded()) {
                ui_.send_raw(arg);
                print("sent text that is not JSON; the server drops it (no cmd_id, so no ack)");
                return true;
            }
            json cid = data.is_object() && data.contains("cmd_id") ? data["cmd_id"] : json(nullptr);
            ui_.send_raw(data.dump());
            print("sent: " + data.dump());
            sleep_s(0.5);
            if (!ui_.acked(cid)) print("no ack: without a valid cmd_id the server cannot answer, it drops the message");
        } else if (cmd == "loss") {
            double p = std::stod(arg);
            car_->change_faults([p](Faults& f) { f.drop = p; });
            print("vehicle now loses " + std::to_string(static_cast<int>(p * 100)) + " % of its telemetry");
        } else if (cmd == "bad") {
            int n = std::stoi(arg);
            car_->change_faults([n](Faults& f) { f.bad_phase_every = n; });
            print(n ? "every " + std::to_string(n) + "th telemetry is wrong" : "wrong messages off");
        } else if (cmd == "silence") {
            double s = std::stod(arg);
            double t = car_->vehicle_time();
            car_->change_faults([s, t](Faults& f) { f.silence_after = t; f.silence_for = s; });
            print("vehicle is silent for " + arg + " s (LINK_LOST should come after 3 s)");
        } else if (cmd == "noack") {
            bool on = arg == "on";
            car_->change_faults([on](Faults& f) { if (on) f.no_ack.insert("STOP"); else f.no_ack.erase("STOP"); });
            print(on ? "vehicle will not answer STOP; type stop, then status to see how often it arrived"
                     : "vehicle answers STOP again");
        } else if (cmd == "reconnect") {
            car_->disconnect_now();
            print("vehicle dropped the connection, it connects again in 0.5 s");
        } else if (cmd == "status") status();
        else if (cmd == "missions") missions();
        else if (cmd == "summary") summary(std::stoll(arg));
        else if (cmd == "replay") replay(std::stoll(arg));
        else if (cmd == "wait") sleep_s(std::stod(arg));
        else print("unknown command, type help");
        return true;
    }

private:
    // GET from the server: (HTTP status, JSON body)
    std::pair<int, json> get(const std::string& path) {
        ix::HttpClient http;
        auto args = http.createRequest();
        args->connectTimeout = 3;
        args->transferTimeout = 5;
        auto res = http.get(base_ + path, args);
        json body = json::parse(res->body, nullptr, false);
        return {res->statusCode, body};
    }

    void status() {
        auto [code, s] = get("/status");
        if (code != 200 || !s.is_object()) {
            print("the server did not answer /status");
            return;
        }
        json tel = ui_.last_telemetry();
        if (!tel.is_object()) tel = json::object();
        json snap = car_->snapshot();
        bool up = s["vehicle"].value("connected", false) && !s["vehicle"].value("link_lost", true);
        char line[400];
        std::string rtt = s["link"]["rtt_ms"].is_number() ? str(s["link"]["rtt_ms"]) + " ms" : "-";
        std::snprintf(line, sizeof line, "link:      %s   loss %.1f %% (since the vehicle connected)   ping %s",
                      up ? "CONNECTED" : "LINK_LOST", s["link"].value("loss_rate", 0.0) * 100, rtt.c_str());
        print(line);
        print("vehicle:   phase " + str(tel.value("phase", json("-"))) + "   wheels " + str(tel.value("wheel_l", json("-"))) +
              " / " + str(tel.value("wheel_r", json("-"))) + " %   pan " + str(tel.value("pan_deg", json("-"))) +
              " deg   battery " + str(tel.value("battery_v", json("-"))) + " V");
        long long rejected = 0;
        for (auto& [k, v] : s["validator"]["rejected"].items()) rejected += v.get<long long>();
        print("messages:  accepted " + str(s["validator"]["accepted"]) + "   rejected " + std::to_string(rejected) + " " +
              (rejected ? s["validator"]["rejected"].dump() : ""));
        json mid = s["storage"].value("mission_id", json(nullptr));
        print(std::string("mission:   ") + (mid.is_number() ? "recording mission " + str(mid) : "none running"));
        int stops = 0;
        for (const auto& c : snap["commands"]) stops += c.value("action", "") == "STOP";
        std::string settings = snap["params"].empty() ? "-" : snap["params"].dump();
        if (!snap["servo_override"].is_null()) settings += ", servo " + str(snap["servo_override"]);
        print("vehicle got STOP " + std::to_string(stops) + " times, settings now: " + settings);
    }

    void missions() {
        auto [code, rows] = get("/missions");
        if (code != 200 || !rows.is_array()) {
            print("the server did not answer /missions");
            return;
        }
        if (rows.empty()) print("no missions yet, type start");
        for (const auto& r : rows) {
            char line[200];
            std::snprintf(line, sizeof line, "mission %s: %-11s %s telemetry, %s events", str(r["id"]).c_str(),
                          str(r["status"]).c_str(), str(r["telemetry_count"]).c_str(), str(r["event_count"]).c_str());
            print(line);
        }
    }

    void summary(long long id) {
        auto [code, s] = get("/missions/" + std::to_string(id));
        if (code == 404) {
            print("no such mission");
            return;
        }
        if (code != 200 || !s.is_object()) {
            print("the server did not answer");
            return;
        }
        print("status " + str(s["status"]) + ", " + str(s["duration_s"]) + " s, " + str(s["telemetry_count"]) +
              " telemetry at " + str(s["rate_hz"]) + " Hz");
        print("captures " + str(s["captures"]) + ", target losses " + str(s["target_losses"]) + ", capture time " +
              str(s["capture_time_s"]) + " s");
        char line[200];
        std::snprintf(line, sizeof line, "link loss %.1f %%, outages %s (%s s)", s.value("link_loss_rate", 0.0) * 100,
                      str(s["link_outages"]).c_str(), str(s["link_outage_s"]).c_str());
        print(line);
        print("time per phase: " + s["phase_time_s"].dump());
    }

    void replay(long long id) {
        ix::WebSocket ws;
        ws.setUrl(ws_base_ + "/ws/replay?id=" + std::to_string(id) + "&key=" + key_ + "&speed=2");
        ws.disableAutomaticReconnection();
        std::mutex m;
        std::map<std::string, int> count;
        std::atomic<bool> done{false};
        std::atomic<bool> opened{false};
        ws.setOnMessageCallback([&](const ix::WebSocketMessagePtr& msg) {
            if (msg->type == ix::WebSocketMessageType::Open) opened = true;
            else if (msg->type == ix::WebSocketMessageType::Message) {
                json j = json::parse(msg->str, nullptr, false);
                if (!j.is_object()) return;
                std::string typ = j.value("type", "");
                {
                    std::lock_guard<std::mutex> lk(m);
                    count[typ]++;
                }
                if (typ == "event") print("replay: " + str(j["event"]) + " at t=" + str(j["t"]));
            } else if (msg->type == ix::WebSocketMessageType::Close || msg->type == ix::WebSocketMessageType::Error) {
                done = true;
            }
        });
        auto t0 = std::chrono::steady_clock::now();
        ws.start();
        while (!done) sleep_s(0.05);
        ws.stop();
        if (!opened) {
            print("no such mission (or wrong key): the server refused the replay");
            return;
        }
        json c = json::object();
        for (auto& [k, v] : count) c[k] = v;
        char line[100];
        std::snprintf(line, sizeof line, "replay finished in %.1f s: ",
                      std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
        print(line + c.dump());
    }

    std::string base_, ws_base_, key_;
    UI ui_;
    std::unique_ptr<MockSheriff> car_;
    std::thread car_thread_;
    std::atomic<bool> quit_car_{false};
};

}  // namespace

int main(int argc, char** argv) {
    std::string host = "127.0.0.1";
    int port = 8124;
    const char* env_key = std::getenv("SHERIFF_KEY");
    std::string key = env_key ? env_key : "";
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--host" && i + 1 < argc) host = argv[++i];
        else if (a == "--port" && i + 1 < argc) port = std::stoi(argv[++i]);
        else if (a == "--key" && i + 1 < argc) key = argv[++i];
        else {
            std::cout << "sheriff_console [--host H] [--port N] [--key K]   (key default: SHERIFF_KEY)\n"
                         "Start the server first, e.g.  sheriff_server --port 8124 --key demo --db console.db\n";
            return a == "-h" || a == "--help" ? 0 : 2;
        }
    }
    if (key.empty()) {
        std::cerr << "no access key: use --key or set SHERIFF_KEY\n";
        return 2;
    }

    ix::initNetSystem();
    Console con(host, port, key);
    try {
        con.start();
    } catch (const std::exception& e) {
        std::cerr << e.what() << "\n";
        con.stop();
        ix::uninitNetSystem();
        return 1;
    }
    std::cout << "Server on port " << port << ", fake vehicle connected (30 telemetry per second).\n"
              << "Type \"help\" for the commands, \"start\" to begin a mission.\n";
    std::string line;
    while (true) {
        {
            std::lock_guard<std::mutex> lk(out_mtx);
            std::cout << "> " << std::flush;
        }
        if (!std::getline(std::cin, line)) break;
        try {
            if (!con.run(line)) break;
        } catch (const std::exception&) {
            print("wrong input, type help");
        }
    }
    con.stop();
    ix::uninitNetSystem();
    std::cout << "bye" << std::endl;
    return 0;
}
