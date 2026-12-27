// SRV-T2 ... SRV-T6: the parts that need the real server (sheriff_server).
// The server runs as its own program on a free port with its own database. The fake vehicle (mock_sheriff)
// connects to /ws/vehicle, test UI / twin clients connect to /ws/ui.
//
// Only these tests:                      server_tests test_srv_server::
// Full 10-minute load test (SRV-T3):     set the environment variable SRV_T3_SECONDS=600, then run
#define TEST_GROUP "test_srv_server"
#include "test_framework.h"
#include "test_tools.h"

#include <algorithm>
#include <cstdlib>

using namespace tools;

namespace {

constexpr double LINK_CHECK_INTERVAL_S = 0.25;   // server.h Config::link_check_s

// The server, `n_ui` UI clients and, after start_car(), the fake vehicle.
// They are stopped in the opposite order: vehicle, UI clients, server.
struct Session {
    TempDir dir;
    ServerProcess srv;
    std::vector<std::unique_ptr<WsClient>> uis;
    std::unique_ptr<MockProcess> car;

    explicit Session(int n_ui = 1, int throttle = 1) : srv(dir.file("server.db"), throttle) {
        for (int i = 0; i < n_ui; i++) uis.push_back(std::make_unique<WsClient>(srv.url("/ws/ui")));
    }

    void start_car(double rate_hz, Scenario scenario = {}, std::vector<std::string> more = {}) {
        MockOptions o;
        o.rate_hz = rate_hz;
        o.scenario = std::move(scenario);
        o.more = std::move(more);
        car = std::make_unique<MockProcess>(srv.url("/ws/vehicle"), o);
        for (int i = 0; i < 250; i++) {          // until the server sees the vehicle
            if (srv.get("/health").body.at("vehicle") == true) return;
            sleep_s(0.02);
        }
        throw std::runtime_error("the fake vehicle did not connect:\n" + srv.log());
    }

    // Stops the vehicle and waits until the server sees that it is gone
    void stop_car() {
        car->stop();
        for (int i = 0; i < 250; i++) {
            if (srv.get("/health").body["vehicle"] == false) return;
            sleep_s(0.02);
        }
        throw std::runtime_error("the server still sees the vehicle:\n" + srv.log());
    }

    WsClient& ui(std::size_t i = 0) { return *uis.at(i); }

    // a counter of the stopped vehicle; one that never went up is 0
    long long sent(const std::string& name) { return car->stop().at("stats").value(name, 0LL); }

    // vehicle times of the STOP commands it received
    std::vector<double> stops_received() {
        std::vector<double> t;
        for (const json& c : car->stop().at("commands"))
            if (c.value("action", "") == "STOP") t.push_back(c.at("t").get<double>());
        return t;
    }

    // Sends a command from the first UI; gives the time it was sent
    double command(int cmd_id, const std::string& action) {
        return command({{"type", "COMMAND"}, {"cmd_id", cmd_id}, {"action", action}});
    }
    double command(const json& msg) {
        ui().send_json(msg);
        return now();
    }

    // Plays the scenario until the capture; gives the mission from /missions
    json record_mission() {
        command(1, "START_MISSION");
        ui().wait("event", {{"event", "CAPTURE_LOGGED"}}, 4);
        sleep_s(0.3);
        return srv.get("/missions").body.at(0);
    }
};

json ack(int cmd_id, bool ok, const json& reason) {
    return {{"type", "ack"}, {"cmd_id", cmd_id}, {"ok", ok}, {"reason", reason}};
}

// true if the server refuses the connection (HTTP error instead of 101)
bool is_rejected(const std::string& url) {
    try {
        WsClient ws(url);
    } catch (const Rejected&) {
        return true;
    }
    return false;
}

}  // namespace

// =====================================================================
// SRV-T2 Loss: known skipped seq numbers show up in the server's loss rate
// =====================================================================

TEST(test_t2_server_loss_rate_to_ui_and_status) {
    Session s;
    s.start_car(30, {}, {"--skip-seq", "10", "--skip-seq", "11", "--skip-seq", "12"});
    sleep_s(2.6);
    s.car->stop();                                       // the counters are final now
    json status = s.srv.get("/status").body;
    const double sent = static_cast<double>(s.sent("sent_telemetry") + s.sent("sent_event") + s.sent("sent_heartbeat"));
    CHECK_NEAR(status.at("link").at("loss_rate").get<double>(), 3 / (sent + 3), 0.005);
    CHECK_EQ(status.at("validator").at("rejected"), json::object());
    // the periodic link message to the UI carries the same loss rate
    std::vector<json> links = s.ui().messages_of("link", {{"status", "CONNECTED"}});
    CHECK(!links.empty());
    CHECK(links.back().at("loss_rate") > 0);
}

// =====================================================================
// SRV-T3 Load: 30 messages per second with UI and twin connected
// =====================================================================

TEST(test_t3_ui_and_twin_get_every_message_at_30hz) {
    const char* env = std::getenv("SRV_T3_SECONDS");
    const double seconds = env && *env ? std::stod(env) : 10.0;
    Session s(2);
    s.start_car(30, {{"PATROL", 9999}});
    s.command(1, "START_MISSION");
    sleep_s(seconds);
    const long long sent = s.sent("sent_telemetry");
    sleep_s(0.3);                                        // the last messages reach the clients
    json status = s.srv.get("/status").body;
    json mission = s.srv.get("/missions").body.at(0);
    CHECK_MSG(static_cast<double>(sent) >= 25 * seconds, std::to_string(sent));   // about 30 Hz (Windows timers are coarse)
    for (std::size_t i = 0; i < 2; i++) {                // every message reaches both clients
        const double got = static_cast<double>(s.ui(i).of("telemetry").size());
        CHECK_BETWEEN(static_cast<double>(sent) - 3, got, static_cast<double>(sent));
    }
    CHECK_EQ(status.at("validator").at("rejected"), json::object());
    CHECK_EQ(status.at("storage").at("dropped_tel"), 0);
    CHECK_EQ(mission.at("status"), "RUNNING");
    CHECK(mission.at("telemetry_count") >= sent - 40);
}

TEST(test_t3_10hz_mode_events_never_throttled) {
    Session s(1, 3);                                     // --throttle 3: 30 Hz -> 10 Hz to the UI for weak Wi-Fi
    s.start_car(30, FAST);
    s.command(1, "START_MISSION");
    sleep_s(2.6);
    const long long sent_tel = s.sent("sent_telemetry"), sent_evt = s.sent("sent_event");
    sleep_s(0.3);
    CHECK_BETWEEN(static_cast<double>(sent_tel / 3 - 2), static_cast<double>(s.ui().of("telemetry").size()),
                  static_cast<double>(sent_tel / 3 + 2));
    CHECK(sent_evt > 5);
    CHECK_EQ(s.ui().of("event").size(), sent_evt);       // every event still arrives
}

// =====================================================================
// SRV-T4 Link cut: silence the vehicle for 10 s with two events queued, then restore it
// =====================================================================

TEST(test_t4_ui_sees_link_lost_and_recovery) {
    Session s;
    // silent from vehicle t=1.0 to t=11.0; the mission reaches ACQUIRE at ~1.6 s, inside the silence
    s.start_car(30, {{"PATROL", 1.5}, {"ACQUIRE", 60}}, {"--silence-after", "1", "--silence-for", "10"});
    const double start = s.car->started_at();            // the time of vehicle t = 0
    s.command(1, "START_MISSION");
    sleep_s(start + 12.5 - now());
    json missions = s.srv.get("/missions").body;
    json summary = s.srv.get("/missions/" + missions.at(0).at("id").dump()).body;

    const double silence_start = start + 1.0, silence_end = start + 11.0;
    // (the UI also gets LINK_LOST when it connects before the vehicle: not counted)
    std::vector<double> lost;
    for (const auto& found : s.ui().of("link", {{"status", "LINK_LOST"}}))
        if (found.first >= silence_start && found.first <= silence_end) lost.push_back(found.first);
    CHECK_EQ(lost.size(), 1);
    // document 4.3: "no heartbeat or telemetry for 3 s: every screen shows LINK_LOST".
    // the server checks every link_check_s (0.25 s), so it can take up to ~3.25 s.
    CHECK_BETWEEN(3.0, lost[0] - silence_start, 3.0 + LINK_CHECK_INTERVAL_S + 0.3);

    // the two events made during the silence arrive after it, once each, in order
    CHECK_EQ(column(s.ui().messages_of("event"), "event"), json::array({"PHASE_CHANGE", "TARGET_FOUND"}));
    for (const auto& found : s.ui().of("event")) CHECK(found.first >= silence_end - 0.1);
    // CONNECTED again within about a second of the vehicle coming back
    auto back = s.ui().of("link", {{"status", "CONNECTED"}}, silence_end);
    CHECK(!back.empty());
    CHECK(back[0].first - silence_end <= LINK_CHECK_INTERVAL_S + 0.3);

    // database: one outage of about 10 s, nothing invented inside it
    CHECK_EQ(summary.at("link_outages"), 1);
    CHECK_BETWEEN(9.5, summary.at("link_outage_s").get<double>(), 10.6);
    CHECK_EQ(summary.at("events"), {{"PHASE_CHANGE", 1}, {"TARGET_FOUND", 1}});
}

TEST(test_t4_vehicle_disconnect_shows_link_lost_at_once) {
    Session s;
    s.start_car(30, {}, {"--disconnect-at", "1", "--reconnect-delay", "0.5"});
    const double start = s.car->started_at();
    const double t = s.ui().wait("link", {{"status", "LINK_LOST"}}, 3, start + 0.9).first;
    CHECK_MSG(t - (start + 1.0) < 0.3, std::to_string(t - start));
}

// The UI takes telemetry as a sign that the link works. When it connects while the vehicle is away, it gets
// the last known telemetry, so LINK_LOST has to come after it.
TEST(test_t4_ui_opened_while_vehicle_is_away_ends_with_link_lost) {
    Session s(0);
    s.start_car(30);
    sleep_s(0.3);
    s.stop_car();
    WsClient late(s.srv.url("/ws/ui"));
    std::vector<json> msgs = late.read_for(0.8);
    CHECK_EQ(column(msgs, "type"), json::array({"telemetry", "link"}));
    CHECK_EQ(last(msgs).at("status"), "LINK_LOST");
}

// =====================================================================
// SRV-T5 Commands: all four command types from a UI client
// =====================================================================

TEST(test_t5_access_key_required) {
    Session s(0);
    for (const char* path : {"/ws/ui", "/ws/vehicle"}) {
        CHECK_MSG(is_rejected(s.srv.url(path, "wrong")), path);
        CHECK_MSG(is_rejected(s.srv.url(path, std::nullopt)), path);
    }
}

TEST(test_t5_all_four_commands) {
    Session s;
    s.start_car(30, {{"PATROL", 9999}});
    auto acked = [&](const json& msg) {
        const double sent_at = s.command(msg);
        auto [t, a] = s.ui().wait("ack", {{"cmd_id", msg.at("cmd_id")}}, 2);
        CHECK_MSG(a.at("ok") == true, a.dump());
        CHECK_MSG(t - sent_at < 1.0, a.dump() + " after " + std::to_string(t - sent_at) + " s");   // ack within 1.0 s
    };
    acked({{"type", "COMMAND"}, {"cmd_id", 1}, {"action", "START_MISSION"}});
    acked({{"type", "TUNE_PARAMS"}, {"cmd_id", 2}, {"w_ref", 150.0}, {"capture_dist_m", 0.5}});
    acked({{"type", "SERVO_OVERRIDE"}, {"cmd_id", 3}, {"servo_override_en", true}, {"servo_override_deg", 35.0}});
    sleep_s(0.2);
    json pan = last(s.ui().messages_of("telemetry")).at("pan_deg");
    json running = s.srv.get("/missions").body.at(0);
    acked({{"type", "COMMAND"}, {"cmd_id", 4}, {"action", "STOP"}});
    sleep_s(0.1);
    json stopped = s.srv.get("/missions").body.at(0);
    const json final = s.car->stop();

    CHECK_EQ(final.at("params").at("w_ref"), 150.0);
    CHECK_EQ(final.at("params").at("capture_dist_m"), 0.5);
    CHECK_EQ(pan, 35.0);                                 // camera locked to the manual angle
    CHECK_EQ(running.at("status"), "RUNNING");              // mission record starts on START ack
    CHECK_EQ(stopped.at("status"), "STOPPED");
    CHECK_EQ(final.at("running"), false);
    CHECK_MSG(s.srv.commands_logged().size() == 4, json(s.srv.commands_logged()).dump());   // every command is logged
}

TEST(test_t5_bad_command_rejected_and_not_forwarded) {
    Session s;
    s.start_car(30);
    s.command({{"type", "TUNE_PARAMS"}, {"cmd_id", 7}, {"w_ref", 700.0}});   // above 640
    s.command({{"type", "SERVO_OVERRIDE"}, {"cmd_id", 8}, {"servo_override_en", true}, {"servo_override_deg", 80.0}});
    s.ui().send("not json");                             // no cmd_id: no ack, no crash
    s.command(9, "STOP");                                // still works afterwards
    s.ui().wait("ack", {{"cmd_id", 9}});
    const json final = s.car->stop();
    CHECK_EQ(last(s.ui().messages_of("ack", {{"cmd_id", 7}})), ack(7, false, "out_of_range"));
    json eight = last(s.ui().messages_of("ack", {{"cmd_id", 8}}));
    CHECK_EQ(eight.at("ok"), false);
    CHECK_EQ(eight.at("reason"), "out_of_range");
    CHECK_EQ(last(s.ui().messages_of("ack", {{"cmd_id", 9}})).at("ok"), true);
    json forwarded = json::array();
    for (const json& c : final.at("commands")) forwarded.push_back(c.value("cmd_id", json(nullptr)));
    CHECK_EQ(forwarded, json::array({9}));
}

TEST(test_t5_stop_repeated_every_250ms_until_acked) {
    Session s;
    s.start_car(30, {}, {"--no-ack", "STOP"});
    const double sent_at = s.command(5, "STOP");
    sleep_s(1.2);
    std::vector<double> times = s.stops_received();
    CHECK_MSG(times.size() >= 4, json(times).dump());    // 0, 0.25, 0.5, 0.75, 1.0 s ...
    for (std::size_t i = 1; i < times.size(); i++) CHECK_BETWEEN(0.2, times[i] - times[i - 1], 0.35);
    // no ack in 1 s -> UI is told "not confirmed"
    auto acks = s.ui().of("ack", {{"cmd_id", 5}});
    CHECK_EQ(acks.size(), 1);
    CHECK_EQ(acks[0].second.at("ok"), false);
    CHECK_EQ(acks[0].second.at("reason"), "timeout");
    CHECK_BETWEEN(0.95, acks[0].first - sent_at, 1.3);
}

TEST(test_t5_stop_not_repeated_after_ack) {
    Session s;
    s.start_car(30);
    s.command(6, "STOP");
    sleep_s(1.0);
    CHECK_EQ(s.stops_received().size(), 1);
    CHECK_EQ(column(s.ui().messages_of("ack", {{"cmd_id", 6}}), "ok"), json::array({true}));   // no "timeout" after a real ack
}

TEST(test_t5_late_ack_after_not_confirmed) {
    Session s;
    s.start_car(30, {}, {"--ack-delay", "1.5"});
    s.command(1, "START_MISSION");
    sleep_s(2.0);
    json missions = s.srv.get("/missions").body;
    std::vector<json> acks = s.ui().messages_of("ack", {{"cmd_id", 1}});
    CHECK_EQ(acks.size(), 2);
    CHECK_EQ(acks[0].at("ok"), false);
    CHECK_EQ(acks[0].at("reason"), "timeout");
    CHECK_EQ(acks[1].at("ok"), true);
    CHECK_EQ(acks[1].value("reason", json(nullptr)), nullptr);
    CHECK_EQ(missions.at(0).at("status"), "RUNNING");       // the late ack still starts the record
}

TEST(test_t5_command_while_vehicle_offline) {
    Session s;
    s.command(3, "START_MISSION");
    CHECK_EQ(s.ui().wait("ack", {{"cmd_id", 3}}).second, ack(3, false, "vehicle_not_connected"));
}

TEST(test_t5_unacked_stop_survives_reconnect) {
    Session s;
    s.start_car(30, {}, {"--no-ack", "STOP", "--disconnect-at", "1", "--reconnect-delay", "0.3"});
    s.command(5, "STOP");
    sleep_s(2.5);                                        // vehicle drops at t=1.0, back at ~1.3
    std::vector<double> times = s.stops_received();
    CHECK_MSG(!times.empty() && *std::max_element(times.begin(), times.end()) > 1.5,
              json(times).dump());                       // STOP must keep coming after the reconnect
}

// The vehicle ends its mission by itself when the link is gone. The next START is a new mission with its own record.
TEST(test_t5_start_after_lost_vehicle_makes_a_new_mission) {
    Session s;
    s.start_car(30, {{"PATROL", 9999}});
    s.command(1, "START_MISSION");
    s.ui().wait("ack", {{"cmd_id", 1}});
    sleep_s(0.5);
    s.stop_car();
    CHECK_EQ(s.srv.get("/missions").body.at(0).at("status"), "RUNNING");   // a short outage does not end the mission

    s.start_car(30, {{"PATROL", 9999}});
    s.command(2, "START_MISSION");
    s.ui().wait("ack", {{"cmd_id", 2}});
    sleep_s(0.5);
    json missions = s.srv.get("/missions").body;         // newest first
    CHECK_EQ(missions.size(), 2);
    CHECK_EQ(missions.at(0).at("status"), "RUNNING");
    CHECK_EQ(missions.at(1).at("status"), "INTERRUPTED");
    CHECK(missions.at(0).at("telemetry_count") > 0);
    CHECK(missions.at(1).at("telemetry_count") > 0);

    // a START that the vehicle refuses (already running) changes nothing
    s.command(3, "START_MISSION");
    CHECK_EQ(s.ui().wait("ack", {{"cmd_id", 3}}).second.at("ok"), false);
    sleep_s(0.2);
    CHECK_EQ(s.srv.get("/missions").body.size(), 2);
}

// =====================================================================
// SRV-T6 Replay: a recorded run goes back through the server to the twin
// =====================================================================

TEST(test_t6_mission_saved_after_capture) {
    Session s;
    s.start_car(50, FAST);
    json mission = s.record_mission();
    json summary = s.srv.get("/missions/" + mission.at("id").dump()).body;
    CHECK_EQ(mission.at("status"), "DONE");                 // NOTIFY: mission closed and saved
    CHECK_EQ(summary.at("captures"), 1);
    CHECK_EQ(summary.at("target_losses"), 1);
    CHECK_NEAR(summary.at("pursuit_to_capture_s").get<double>(), 1.5, 0.15);
    CHECK_EQ(s.srv.get("/missions/999").status, 404);
}

TEST(test_t6_replay_through_server_to_twin) {
    Session s;
    s.start_car(50, FAST);
    json mission = s.record_mission();
    const std::string path = "/ws/replay?id=" + mission.at("id").dump();

    WsClient twin(s.srv.url(path + "&speed=0"));
    std::vector<json> fast = twin.read_for(3.0);
    CHECK_EQ(twin.close_code(), 1000);                   // closed normally at the end
    CHECK(!fast.empty());
    CHECK_EQ(fast.back(), {{"type", "replay_done"}, {"mission_id", mission.at("id")}});
    fast.pop_back();

    WsClient twin4(s.srv.url(path + "&speed=4"));
    const double start = now();
    std::vector<json> slow = twin4.read_for(5.0);
    const double took = now() - start;
    CHECK(!slow.empty());
    slow.pop_back();
    CHECK(!fast.empty());                                // something besides replay_done

    std::vector<json> live = s.ui().messages_of("telemetry");
    for (const json& e : s.ui().messages_of("event")) live.push_back(e);
    CHECK_EQ(of_type(fast, "telemetry").size(), mission.at("telemetry_count"));
    CHECK_EQ(of_type(fast, "event").size(), mission.at("event_count"));
    CHECK(is_sorted(column(fast, "t")));
    for (const json& m : fast)                           // exactly what the UI saw live
        if (m.at("type") == "telemetry" || m.at("type") == "event")
            CHECK_MSG(std::find(live.begin(), live.end(), m) != live.end(), m.dump());
    CHECK_MSG(slow == fast, std::to_string(slow.size()) + " / " + std::to_string(fast.size()));
    const double span = fast.back().at("t").get<double>() - fast.front().at("t").get<double>();
    CHECK_BETWEEN(span / 4 * 0.7, took, span / 4 + 0.7);

    CHECK(is_rejected(s.srv.url(path, "wrong")));        // wrong key
    CHECK(is_rejected(s.srv.url("/ws/replay?id=999")));  // unknown mission
}
