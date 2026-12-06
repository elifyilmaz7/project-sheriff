// sheriff_vehicle: the vehicle side of the link (VehicleLink) with a simulated onboard (MockOnboard).
// It replaces the old `python -m server.vehicle_link` program.
//
//   sheriff_vehicle --url ws://127.0.0.1:8000/ws/vehicle --key KEY      connect and send telemetry
//   sheriff_vehicle --offline --control-stdin                           no network, only the stdin commands
//
// Options:
//   --url URL            server address (default ws://127.0.0.1:8000/ws/vehicle)
//   --key KEY            access key (default: SHERIFF_KEY)
//   --hz N               telemetry rate (default 30)
//   --boot-offset S      the ESP32 was switched on S seconds before this program (its clock is ahead)
//   --offline            do not connect (for testing the parts without a server)
//   --control-stdin      read one JSON command per line from stdin, answer one JSON line on stdout
//
// stdin commands (--control-stdin), one JSON object per line:
//   {"cmd":"telemetry"}                         -> {"telemetry": {...}}   one packet built now
//   {"cmd":"incoming","msg":{...}}              -> {"replies":[...], "calls":[...]}  as if the server sent msg
//   {"cmd":"push_event","event":"..","phase":".."}
//   {"cmd":"set","phase":"PURSUIT","tof":[..]}  change the simulated onboard state
//   {"cmd":"state"}                             -> phase, pan, w_ref, servo override, command count
//   {"cmd":"stats"}                             -> connected + VehicleLink counters
//   {"cmd":"quit"}
// Log lines go to stderr, so stdout only carries the answers.
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <iostream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "schemas.h"
#include "validator.h"
#include "vehicle_link.h"

using sheriff::CommandOutcome;
using sheriff::json;
using sheriff::VehicleLink;
using sheriff::VehicleLinkConfig;

namespace {

// Simulates the Control, IP and HW snapshots, so the link can run without the real vehicle
struct MockOnboard {
    std::mutex mtx;
    std::string phase = "PATROL";
    double pan_deg = 0.0;
    bool servo_override_en = false;
    double servo_override_deg = 0.0;
    double w_ref = 120.0;
    json tof = json::array({1900, 1400, 1800});
    std::vector<json> calls;  // every command the onboard side really executed
    std::chrono::steady_clock::time_point t0 = std::chrono::steady_clock::now();
    VehicleLink* link = nullptr;

    json get_ctrl() {
        std::lock_guard<std::mutex> lk(mtx);
        bool pursuit = phase == "PURSUIT";
        return {{"phase", phase},
                {"wheel_l", pursuit ? 68.0 : 0.0},  // percent
                {"wheel_r", pursuit ? 36.0 : 0.0},
                {"heading_err_deg", pursuit ? pan_deg : 0.0},
                {"target_dist_m", pursuit ? json(1.15) : json(nullptr)},
                {"target_heading_deg", nullptr},
                {"capture_count_s", 0}};
    }

    json get_ip() {
        std::lock_guard<std::mutex> lk(mtx);
        if (phase == "PURSUIT")
            return {{"visible", true}, {"det_source", "YOLO"}, {"err_x", -45.0}, {"w", 120.0}, {"conf", 0.93}};
        return {{"visible", false}, {"det_source", nullptr}};
    }

    json get_hw() {
        std::lock_guard<std::mutex> lk(mtx);
        auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
        bool pursuit = phase == "PURSUIT";
        double wl = pursuit ? 66.0 : 0.0;
        double wr = pursuit ? 35.0 : 0.0;
        pan_deg = servo_override_en ? servo_override_deg : (pursuit ? -12.5 : 0.0);
        return {{"motors_m4", {wl, wl, wr, wr}},  // order FL, BL, FR, BR
                {"pan_deg", pan_deg},
                {"tof", tof},
                {"battery_v", 11.4},
                {"wd", 0},
                {"timestamp_ms", ms}};
    }

    CommandOutcome handle_command(const json& cmd) {
        std::string event;
        std::string new_phase;
        CommandOutcome out{false, std::string("unsupported_command")};
        {
            std::lock_guard<std::mutex> lk(mtx);
            calls.push_back(cmd);
            std::string type = cmd.value("type", "");
            if (type == "COMMAND") {
                std::string action = cmd.value("action", "");
                if (action == "START_MISSION") {
                    phase = "PURSUIT";
                    event = "TARGET_FOUND";
                    out = {true, std::nullopt};
                } else if (action == "STOP") {
                    phase = "PATROL";
                    event = "PHASE_CHANGE";
                    out = {true, std::nullopt};
                }
            } else if (type == "TUNE_PARAMS") {
                if (cmd.contains("w_ref") && cmd.at("w_ref").is_number()) w_ref = cmd.at("w_ref").get<double>();
                out = {true, std::nullopt};
            } else if (type == "SERVO_OVERRIDE") {
                servo_override_en = cmd.value("servo_override_en", false);
                if (cmd.contains("servo_override_deg") && cmd.at("servo_override_deg").is_number())
                    servo_override_deg = cmd.at("servo_override_deg").get<double>();
                out = {true, std::nullopt};
            }
            new_phase = phase;
        }
        // outside the lock: push_event asks get_hw for the time
        if (!event.empty() && link) link->push_event(event, new_phase);
        return out;
    }
};

std::atomic<VehicleLink*> g_link{nullptr};

void on_signal(int) {
    if (VehicleLink* l = g_link.load()) l->stop();
}

void print_line(const json& j) {
    static std::mutex out_mtx;
    std::lock_guard<std::mutex> lk(out_mtx);
    std::cout << j.dump() << std::endl;
}

void usage() {
    std::cout << "sheriff_vehicle [--url URL] [--key KEY] [--hz N] [--boot-offset S] [--offline] [--control-stdin]\n";
}

}  // namespace

int main(int argc, char** argv) {
    VehicleLinkConfig cfg;
    double boot_offset_s = 0.0;
    bool offline = false;
    bool control_stdin = false;

    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        auto next = [&]() -> std::string {
            if (i + 1 >= argc) {
                std::cerr << "missing value for " << a << "\n";
                std::exit(2);
            }
            return argv[++i];
        };
        if (a == "--url") cfg.server_url = next();
        else if (a == "--key") cfg.access_key = next();
        else if (a == "--hz") cfg.telemetry_hz = std::stod(next());
        else if (a == "--boot-offset") boot_offset_s = std::stod(next());
        else if (a == "--offline") offline = true;
        else if (a == "--control-stdin") control_stdin = true;
        else if (a == "-h" || a == "--help") { usage(); return 0; }
        else { std::cerr << "unknown option " << a << "\n"; usage(); return 2; }
    }

    MockOnboard mock;
    mock.t0 -= std::chrono::milliseconds(static_cast<long long>(boot_offset_s * 1000));

    VehicleLink link([&] { return mock.get_ctrl(); },
                     [&] { return mock.get_ip(); },
                     [&] { return mock.get_hw(); },
                     [&](const json& c) { return mock.handle_command(c); },
                     cfg);
    mock.link = &link;
    g_link = &link;
    std::signal(SIGINT, on_signal);
    std::signal(SIGTERM, on_signal);

    std::thread net;
    if (!offline) net = std::thread([&] { link.run(); });

    if (control_stdin) {
        std::string line;
        while (std::getline(std::cin, line)) {
            if (line.empty()) continue;
            json req = json::parse(line, nullptr, false);
            if (!req.is_object()) { print_line({{"error", "bad_json"}}); continue; }
            std::string cmd = req.value("cmd", "");
            if (cmd == "quit") break;
            try {
                if (cmd == "telemetry") {
                    auto t = link.build_telemetry();
                    print_line({{"telemetry", t ? *t : json(nullptr)}});
                } else if (cmd == "incoming") {
                    std::size_t before;
                    { std::lock_guard<std::mutex> lk(mock.mtx); before = mock.calls.size(); }
                    json replies = json::array();
                    link.handle_incoming(req.at("msg").dump(), [&](const json& r) { replies.push_back(r); });
                    json calls = json::array();
                    { std::lock_guard<std::mutex> lk(mock.mtx);
                      for (std::size_t k = before; k < mock.calls.size(); ++k) calls.push_back(mock.calls[k]); }
                    print_line({{"replies", replies}, {"calls", calls}});
                } else if (cmd == "push_event") {
                    json data = req.contains("data") ? req.at("data") : json(nullptr);
                    std::optional<double> t;
                    if (req.contains("t") && req.at("t").is_number()) t = req.at("t").get<double>();
                    link.push_event(req.at("event").get<std::string>(), req.at("phase").get<std::string>(), t, data);
                    print_line({{"ok", true}});
                } else if (cmd == "set") {
                    std::lock_guard<std::mutex> lk(mock.mtx);
                    if (req.contains("phase")) mock.phase = req.at("phase").get<std::string>();
                    if (req.contains("tof")) mock.tof = req.at("tof");
                    print_line({{"ok", true}});
                } else if (cmd == "state") {
                    std::lock_guard<std::mutex> lk(mock.mtx);
                    print_line({{"phase", mock.phase},
                                {"pan_deg", mock.pan_deg},
                                {"w_ref", mock.w_ref},
                                {"servo_override_en", mock.servo_override_en},
                                {"servo_override_deg", mock.servo_override_deg},
                                {"command_calls", mock.calls.size()}});
                } else if (cmd == "stats") {
                    auto s = link.stats();
                    print_line({{"connected", link.connected()},
                                {"telemetry_sent", s.telemetry_sent},
                                {"events_sent", s.events_sent},
                                {"events_dropped", s.events_dropped},
                                {"heartbeats_sent", s.heartbeats_sent},
                                {"commands_handled", s.commands_handled},
                                {"reconnects", s.reconnects}});
                } else {
                    print_line({{"error", "unknown_cmd"}, {"cmd", cmd}});
                }
            } catch (const std::exception& e) {
                print_line({{"error", e.what()}});
            }
        }
        link.stop();
    }

    if (net.joinable()) net.join();
    g_link = nullptr;
    return 0;
}
