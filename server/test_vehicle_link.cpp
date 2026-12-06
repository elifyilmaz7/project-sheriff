// Tests for VehicleLink (unit tests + optional live WS server test if a URL is passed as argv[1]).
#include <chrono>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

#include "schemas.h"
#include "validator.h"
#include "vehicle_link.h"

using sheriff::CommandOutcome;
using sheriff::json;
using sheriff::Validator;
using sheriff::VehicleLink;
using sheriff::VehicleLinkConfig;

static int passed = 0, failed = 0;

static void expect(const std::string& name, bool condition) {
    if (condition) {
        passed++;
        std::cout << "PASS  " << name << "\n";
    } else {
        failed++;
        std::cout << "FAIL  " << name << "\n";
    }
}

// Standalone mock onboard provider (updated to new wheel_l / wheel_r / TUNE_PARAMS schema)
struct MockOnboard {
    std::string phase = "PATROL";
    double pan_deg = 0.0;
    bool servo_override_en = false;
    double servo_override_deg = 0.0;
    double w_ref = 120.0;
    int command_calls = 0;
    std::chrono::steady_clock::time_point t0 = std::chrono::steady_clock::now();
    VehicleLink* link = nullptr;

    json get_ctrl() const {
        if (phase == "PURSUIT") {
            return {{"phase", phase},
                    {"wheel_l", 0.68},
                    {"wheel_r", 0.36},
                    {"heading_err_deg", pan_deg},
                    {"target_dist_m", 1.15},
                    {"target_heading_deg", nullptr},
                    {"capture_count_s", 0}};
        }
        return {{"phase", phase},
                {"wheel_l", 0.0},
                {"wheel_r", 0.0},
                {"heading_err_deg", 0.0},
                {"target_dist_m", nullptr},
                {"target_heading_deg", nullptr},
                {"capture_count_s", 0}};
    }

    json get_ip() const {
        if (phase == "PURSUIT") {
            return {{"visible", true},
                    {"det_source", "YOLO"},
                    {"err_x", -45.0},
                    {"w", 120.0},
                    {"conf", 0.93}};
        }
        return {{"visible", false}, {"det_source", nullptr}};
    }

    json get_hw() {
        auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                      std::chrono::steady_clock::now() - t0)
                      .count();
        double wl = (phase == "PURSUIT") ? 0.66 : 0.0;
        double wr = (phase == "PURSUIT") ? 0.35 : 0.0;
        double pan = servo_override_en ? servo_override_deg : (phase == "PURSUIT" ? -12.5 : 0.0);
        pan_deg = pan;
        return {{"motors_m4", {wl, wl, wr, wr}},
                {"pan_deg", pan},
                {"tof", {1900, 1400, 1800}},
                {"battery_v", 11.4},
                {"wd", 0},
                {"timestamp_ms", ms}};
    }

    CommandOutcome handle_command(const json& cmd) {
        command_calls++;
        std::string type = cmd.at("type").get<std::string>();
        if (type == "COMMAND") {
            std::string action = cmd.at("action").get<std::string>();
            if (action == "START_MISSION") {
                phase = "PURSUIT";
                if (link) link->push_event("TARGET_FOUND", phase);
                return {true, std::nullopt};
            }
            if (action == "STOP") {
                phase = "PATROL";
                if (link) link->push_event("PHASE_CHANGE", phase);
                return {true, std::nullopt};
            }
        } else if (type == "TUNE_PARAMS") {
            if (cmd.contains("w_ref") && !cmd.at("w_ref").is_null()) w_ref = cmd.at("w_ref").get<double>();
            return {true, std::nullopt};
        } else if (type == "SERVO_OVERRIDE") {
            servo_override_en = cmd.at("servo_override_en").get<bool>();
            if (cmd.contains("servo_override_deg") && !cmd.at("servo_override_deg").is_null())
                servo_override_deg = cmd.at("servo_override_deg").get<double>();
            return {true, std::nullopt};
        }
        return {false, std::string("unsupported_command")};
    }
};

static void run_unit_tests() {
    // 1. Telemetry in PATROL and PURSUIT passes Validator::check_vehicle
    {
        MockOnboard mock;
        Validator v;
        VehicleLink link([&] { return mock.get_ctrl(); },
                         [&] { return mock.get_ip(); },
                         [&] { return mock.get_hw(); },
                         [&](const json& c) { return mock.handle_command(c); });

        auto t1 = link.build_telemetry();
        expect("PATROL telemetry built", t1.has_value());
        expect("PATROL telemetry passes validator", t1 && v.check_vehicle(*t1).ok);
        expect("PATROL visible is false", t1 && (*t1)["visible"] == false);
        expect("PATROL err_x is null", t1 && (*t1)["err_x"].is_null());

        mock.phase = "PURSUIT";
        auto t2 = link.build_telemetry();
        expect("PURSUIT telemetry built", t2.has_value());
        expect("PURSUIT telemetry passes validator", t2 && v.check_vehicle(*t2).ok);
        expect("PURSUIT seq increments", t2 && (*t2)["seq"] == 1);
        expect("PURSUIT ex_norm computed", t2 && !(*t2)["ex_norm"].is_null());
    }

    // 2. Clamping, cx->err_x fallback, and ToF sanitization
    {
        Validator v;
        VehicleLink link(
            [] { return json{{"phase", "PURSUIT"}, {"wheel_l", 2.5}, {"wheel_r", -2.5}, {"capture_count_s", -5}}; },
            [] { return json{{"visible", true}, {"det_source", "YOLO"}, {"cx", 480.0}, {"w", 900.0}, {"conf", 1.5}}; },
            [] {
                return json{{"pan_deg", 120.0},
                            {"motors_m4", {5.0, -5.0}},
                            {"tof", {-1, 1500, 2500}},
                            {"battery_v", 25.0},
                            {"wd", 1}};
            },
            [](const json&) { return CommandOutcome{true, std::nullopt}; });

        auto t = link.build_telemetry();
        expect("clamped telemetry passes validator", t && v.check_vehicle(*t).ok);
        expect("cx=480 -> err_x=160", t && (*t)["err_x"] == 160.0);
        expect("ex_norm=0.5", t && (*t)["ex_norm"] == 0.5);
        expect("pan_deg clamped to 75", t && (*t)["pan_deg"] == 75.0);
        expect("wheel_l clamped to 1.0", t && (*t)["wheel_l"] == 1.0);
        expect("motors_m4 padded to 4", t && (*t)["motors_m4"].size() == 4);
        expect("tof sanitized [-1,1500,2500] -> [null,1500,null]",
               t && (*t)["tof"][0].is_null() && (*t)["tof"][1] == 1500 && (*t)["tof"][2].is_null());
    }

    // 3. Inconsistent visible without conf -> build_telemetry returns nullopt
    {
        VehicleLink link(
            [] { return json{{"phase", "PURSUIT"}}; },
            [] { return json{{"visible", true}, {"err_x", 10.0}, {"w", 50.0}}; },
            [] { return json::object(); },
            [](const json&) { return CommandOutcome{true, std::nullopt}; });
        expect("visible without conf rejected", !link.build_telemetry().has_value());
    }

    // 4. Ping -> Pong, command dispatch, duplicate-safe STOP, invalid command ACK
    {
        MockOnboard mock;
        Validator v;
        VehicleLink link([&] { return mock.get_ctrl(); },
                         [&] { return mock.get_ip(); },
                         [&] { return mock.get_hw(); },
                         [&](const json& c) { return mock.handle_command(c); });
        mock.link = &link;

        std::vector<json> sent;
        auto capture = [&](const json& m) { sent.push_back(m); };

        // Ping
        link.handle_incoming(R"({"type":"ping","id":42})", capture);
        expect("ping -> pong sent", sent.size() == 1 && sent[0]["type"] == "pong" && sent[0]["id"] == 42);
        expect("pong passes validator", v.check_vehicle(sent[0]).ok);

        // Valid START_MISSION
        link.handle_incoming(R"({"type":"COMMAND","cmd_id":10,"action":"START_MISSION"})", capture);
        expect("START_MISSION ack ok", sent.size() == 2 && sent[1]["ok"] == true && sent[1]["cmd_id"] == 10);
        expect("START_MISSION ack passes validator", v.check_vehicle(sent[1]).ok);
        expect("phase switched to PURSUIT", mock.phase == "PURSUIT");

        // Duplicate STOP (same cmd_id & same payload) -> handler runs only once
        int before_stop = mock.command_calls;
        link.handle_incoming(R"({"type":"COMMAND","cmd_id":11,"action":"STOP"})", capture);
        link.handle_incoming(R"({"type":"COMMAND","cmd_id":11,"action":"STOP"})", capture);
        expect("duplicate STOP calls handler once", mock.command_calls == before_stop + 1);
        expect("duplicate STOP still sends cached ack", sent.size() == 4 && sent[3]["cmd_id"] == 11 && sent[3]["ok"] == true);

        // Same cmd_id with a DIFFERENT command -> must run handler
        link.handle_incoming(R"({"type":"COMMAND","cmd_id":11,"action":"START_MISSION"})", capture);
        expect("different cmd with reused cmd_id runs handler", mock.command_calls == before_stop + 2);

        // Old vmax field in TUNE_PARAMS -> rejected with unknown_field ack
        link.handle_incoming(R"({"type":"TUNE_PARAMS","cmd_id":12,"vmax":1.5})", capture);
        expect("vmax rejected with unknown_field ack",
               sent.back()["ok"] == false && sent.back()["cmd_id"] == 12 && sent.back()["reason"] == "unknown_field");
    }

    // 5. Bounded event buffer drops oldest when full
    {
        VehicleLinkConfig cfg;
        cfg.max_event_buffer = 2;
        VehicleLink link(
            [] { return json::object(); },
            [] { return json::object(); },
            [] { return json::object(); },
            [](const json&) { return CommandOutcome{true, std::nullopt}; },
            cfg);

        link.push_event("TARGET_FOUND", "PURSUIT");
        link.push_event("TARGET_LOST", "LOST");
        link.push_event("PHASE_CHANGE", "PATROL");
        expect("3rd event in size-2 buffer increments events_dropped", link.stats().events_dropped == 1);

        // Invalid event is ignored without dropping buffered ones
        link.push_event("NON_EXISTENT", "PATROL");
        expect("invalid event does not increment events_dropped", link.stats().events_dropped == 1);
    }
}

int main(int argc, char** argv) {
    if (argc == 2) {
        // Live WebSocket integration test mode against argv[1]
        MockOnboard mock;
        VehicleLinkConfig cfg;
        cfg.server_url = argv[1];
        cfg.access_key = "testkey123";
        cfg.telemetry_hz = 20.0;

        VehicleLink link([&] { return mock.get_ctrl(); },
                         [&] { return mock.get_ip(); },
                         [&] { return mock.get_hw(); },
                         [&](const json& c) { return mock.handle_command(c); },
                         cfg);
        mock.link = &link;

        // Queue one offline event before connecting to verify flush-on-connect
        link.push_event("PHASE_CHANGE", "PATROL");

        std::thread runner([&] { link.run(); });
        std::this_thread::sleep_for(std::chrono::milliseconds(1800));
        link.stop();
        runner.join();

        auto s = link.stats();
        std::cout << "LIVE_STATS telemetry=" << s.telemetry_sent
                  << " events=" << s.events_sent
                  << " hb=" << s.heartbeats_sent
                  << " cmds=" << s.commands_handled
                  << " reconnects=" << s.reconnects << "\n";
        return (s.telemetry_sent > 0 && s.events_sent >= 2 && s.heartbeats_sent >= 1 && s.commands_handled >= 2) ? 0 : 1;
    }

    run_unit_tests();
    std::cout << "\n" << passed << " passed, " << failed << " failed\n";
    return failed == 0 ? 0 : 1;
}
