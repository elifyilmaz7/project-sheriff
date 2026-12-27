// Tests for mock_sheriff: the fake vehicle program connects to a small WebSocket server in this program;
// its messages are checked with the Validator (part 1).
#define TEST_GROUP "test_mock_sheriff"
#include "test_framework.h"
#include "test_tools.h"

#include <algorithm>
#include <cmath>
#include <set>

#include "../schemas.h"

using namespace tools;
using sheriff::Validator;

namespace {

// The fake vehicle connected to a test server. The vehicle is stopped first, then the server.
struct Car {
    WsServer srv;
    MockProcess vehicle;
    std::shared_ptr<WsConn> conn;

    explicit Car(const MockOptions& options = {}) : vehicle(srv.url(), options), conn(srv.accept()) {}
};

MockOptions with(std::vector<std::string> more, Scenario scenario = {}, bool auto_start = false) {
    MockOptions o;
    o.scenario = std::move(scenario);
    o.auto_start = auto_start;
    o.more = std::move(more);
    return o;
}

json action(int cmd_id, const std::string& name) {
    return {{"type", "COMMAND"}, {"cmd_id", cmd_id}, {"action", name}};
}

json ack(int cmd_id, bool ok, const json& reason = nullptr) {
    json a = {{"type", "ack"}, {"cmd_id", cmd_id}, {"ok", ok}};
    a["reason"] = reason;
    return a;
}

void check_all_valid(Validator& v, const std::vector<json>& msgs) {
    for (const json& m : msgs) {
        sheriff::Result r = v.check_vehicle(m.dump());
        CHECK_MSG(r.ok, r.reason + " " + r.detail + " " + m.dump());
    }
}

}  // namespace

// ---------- normal vehicle ----------

TEST(test_full_mission_all_messages_pass_validator) {
    Car car(with({}, FAST, true));
    std::vector<json> msgs = car.conn->read_for(2.6);

    Validator v;
    check_all_valid(v, msgs);
    CHECK_EQ(v.accepted(), msgs.size());

    json to = json::array(), after_patrol = json::array(), names = json::array();
    for (const json& e : events(msgs, "PHASE_CHANGE")) to.push_back(e.at("data").at("to"));
    for (std::size_t i = 1; i < FAST.size(); i++) after_patrol.push_back(FAST[i].first);
    CHECK_EQ(to, after_patrol);              // every phase after PATROL, in order
    for (const json& e : events(msgs))
        if (e.at("event") != "PHASE_CHANGE") names.push_back(e.at("event"));
    CHECK_EQ(names, json::array({"TARGET_FOUND", "TARGET_LOST", "TARGET_FOUND", "TARGET_STOPPED", "CAPTURE_LOGGED"}));
    std::set<std::string> phases;
    for (const json& m : of_type(msgs, "telemetry")) phases.insert(m.at("phase").get<std::string>());
    for (const auto& step : FAST) CHECK_MSG(phases.count(step.first) == 1, step.first);
}

TEST(test_telemetry_rate_and_heartbeat) {
    MockOptions o;
    o.rate_hz = 30;
    Car car(o);
    std::vector<json> msgs = car.conn->read_for(2.05);
    std::vector<json> t = of_type(msgs, "telemetry");
    CHECK_BETWEEN(50, static_cast<double>(t.size()), 63);    // about 30 Hz for 2 s (Windows timers are coarse)
    for (std::size_t i = 0; i < t.size(); i++) CHECK_EQ(t[i].at("seq"), i);
    CHECK_BETWEEN(2, static_cast<double>(of_type(msgs, "heartbeat").size()), 3);   // once per second
}

TEST(test_waits_for_start_mission) {
    Car car(with({}, FAST));
    std::vector<json> before = car.conn->read_for(0.3);
    car.conn->send_json(action(7, "START_MISSION"));
    std::vector<json> after = car.conn->read_for(0.5);
    CHECK(!of_type(before, "telemetry").empty());
    for (const json& m : of_type(before, "telemetry")) {
        CHECK_EQ(m.at("phase"), "PATROL");
        CHECK_EQ(m.at("wheel_l"), 0);           // not moving yet
    }
    CHECK(std::find(after.begin(), after.end(), ack(7, true)) != after.end());
    CHECK(!events(after, "PHASE_CHANGE").empty());   // mission is running
}

TEST(test_second_start_is_rejected_and_stop_works) {
    Car car(with({}, {{"PATROL", 0.3}, {"PURSUIT", 5}}));
    car.conn->send_json(action(1, "START_MISSION"));
    car.conn->send_json(action(2, "START_MISSION"));
    car.conn->read_for(0.5);
    car.conn->send_json(action(3, "STOP"));
    std::vector<json> msgs = car.conn->read_for(0.3);
    const json final = car.vehicle.stop();
    bool stop_ok = false;
    for (const json& a : of_type(msgs, "ack")) stop_ok = stop_ok || (a.at("cmd_id") == 3 && a.at("ok") == true);
    CHECK(stop_ok);
    CHECK_EQ(final.at("running"), false);
    CHECK_EQ(last(of_type(msgs, "telemetry")).at("wheel_l"), 0);
}

TEST(test_second_start_ack_reason) {
    Car car;
    car.conn->send_json(action(1, "START_MISSION"));
    car.conn->send_json(action(2, "START_MISSION"));
    std::vector<json> acks = of_type(car.conn->read_for(0.3), "ack");
    CHECK_EQ(acks.at(0), ack(1, true));
    CHECK_EQ(acks.at(1), ack(2, false, "already_running"));
}

TEST(test_invalid_command_gets_negative_ack) {
    Car car;
    car.conn->send_json({{"type", "TUNE_PARAMS"}, {"cmd_id", 5}, {"w_ref", 9999}});   // above 640 px
    car.conn->send_json({{"type", "SERVO_OVERRIDE"}, {"cmd_id", 6}, {"servo_override_en", true},
                         {"servo_override_deg", 30.0}});
    std::vector<json> msgs = car.conn->read_for(0.3);
    std::vector<json> acks = of_type(msgs, "ack");
    CHECK_EQ(acks.at(0), ack(5, false, "out_of_range"));
    CHECK_EQ(acks.at(1).at("ok"), true);
    CHECK_EQ(last(of_type(msgs, "telemetry")).at("pan_deg"), 30.0);
}

TEST(test_ping_pong) {
    Car car;
    car.conn->send_json({{"type", "ping"}, {"id", 42}});
    std::vector<json> pongs = of_type(car.conn->read_for(0.2), "pong");
    CHECK_EQ(pongs.size(), 1);
    CHECK_EQ(pongs[0], {{"type", "pong"}, {"id", 42}});
}

TEST(test_pong_delay) {
    Car car(with({"--pong-delay", "0.3"}));
    car.conn->send_json({{"type", "ping"}, {"id", 1}});
    std::vector<json> early = of_type(car.conn->read_for(0.15), "pong");
    std::vector<json> late = of_type(car.conn->read_for(0.3), "pong");
    CHECK(early.empty());
    CHECK_EQ(late.size(), 1);
    CHECK_EQ(late[0], {{"type", "pong"}, {"id", 1}});
}

TEST(test_low_battery_event_once) {
    Car car(with({"--battery-drain", "4"}));   // 12.6 V -> below 10.5 V in about half a second
    CHECK_EQ(events(car.conn->read_for(1.0), "LOW_BATTERY").size(), 1);
}

// ---------- faults ----------

TEST(test_drop_makes_seq_gaps) {
    MockOptions o = with({"--drop", "0.3"});
    o.rate_hz = 100;
    Car car(o);
    std::vector<json> seqs = column(of_type(car.conn->read_for(2.0), "telemetry"), "seq");
    const long long dropped = car.vehicle.stop().at("stats").at("dropped").get<long long>();
    CHECK(!seqs.empty() && is_sorted(seqs));
    const long long all = seqs.back().get<long long>() + 1;
    const long long missing = all - static_cast<long long>(seqs.size());
    // the vehicle runs a little longer than we read, so it may have lost a few more after our last message
    CHECK_BETWEEN(0, static_cast<double>(dropped - missing), 40);
    const double rate = static_cast<double>(missing) / static_cast<double>(all);
    CHECK_MSG(0.15 < rate && rate < 0.45, std::to_string(rate));
}

TEST(test_bad_messages_are_rejected_by_validator) {
    Car car(with({"--bad-seq-every", "7", "--bad-phase-every", "11", "--out-of-range-every", "13"}));
    Validator v;
    for (const json& m : car.conn->read_for(1.0)) v.check_vehicle(m.dump());
    const json rejected = v.rejected();
    CHECK(rejected.value("bad_seq", 0) > 0);
    CHECK(rejected.value("unknown_value", 0) > 0);   // phase "FLYING"
    CHECK(rejected.value("out_of_range", 0) > 0);    // battery_v 99
}

TEST(test_no_ack_for_stop_but_stop_still_works) {
    Car car(with({"--no-ack", "STOP"}));
    car.conn->send_json(action(1, "START_MISSION"));
    car.conn->read_for(0.2);
    for (int i = 0; i < 4; i++) {                    // the server repeats STOP every 250 ms when no ack comes
        car.conn->send_json(action(2, "STOP"));
        sleep_s(0.05);
    }
    std::vector<json> msgs = car.conn->read_for(0.3);
    const json final = car.vehicle.stop();
    CHECK(of_type(msgs, "ack").empty());
    CHECK_EQ(final.at("running"), false);
    int stops = 0;
    for (const json& c : final.at("commands")) stops += c.value("action", "") == "STOP";
    CHECK_EQ(stops, 4);
}

TEST(test_ack_delay) {
    Car car(with({"--ack-delay", "0.6"}));
    car.conn->send_json(action(9, "STOP"));
    std::vector<json> early = of_type(car.conn->read_for(0.4), "ack");
    std::vector<json> late = of_type(car.conn->read_for(0.4), "ack");
    CHECK(early.empty());
    CHECK_EQ(late.at(0).at("cmd_id"), 9);
}

TEST(test_reject_command) {
    Car car(with({"--reject", "START_MISSION"}));
    car.conn->send_json(action(4, "START_MISSION"));
    std::vector<json> acks = of_type(car.conn->read_for(0.3), "ack");
    CHECK_EQ(acks.size(), 1);
    CHECK_EQ(acks[0], ack(4, false, "rejected_by_mock"));
    CHECK_EQ(car.vehicle.stop().at("running"), false);
}

TEST(test_silence_then_events_arrive_late) {
    // checked with the vehicle time "t" inside the messages, so slow timers (Windows) do not matter.
    // TARGET_FOUND happens during the silence, which lasts from t=0.5 to t=1.3
    Car car(with({"--silence-after", "0.5", "--silence-for", "0.8"}, {{"PATROL", 0.7}, {"ACQUIRE", 2}}, true));
    std::vector<json> msgs = car.conn->read_for(2.0);

    bool some_before = false, some_after = false;
    for (const json& m : msgs) {
        if (m.at("type") != "telemetry" && m.at("type") != "heartbeat") continue;
        const double t = m.at("t").get<double>();
        some_before = some_before || t < 0.5;
        some_after = some_after || t >= 1.3;
        CHECK_MSG(t < 0.5 || t >= 1.3, m.dump());    // nothing sent while silent
    }
    CHECK(some_before && some_after);

    std::vector<json> found = events(msgs, "TARGET_FOUND");
    CHECK(!found.empty());
    const double t = found[0].at("t").get<double>();
    CHECK_MSG(0.5 <= t && t < 1.3, std::to_string(t));   // created during the silence ...
    auto first_after = std::find_if(msgs.begin(), msgs.end(), [](const json& m) {
        return m.at("type") == "telemetry" && m.at("t") >= 1.3;
    });
    CHECK(std::find(msgs.begin(), msgs.end(), found[0]) < first_after);   // ... and sent as soon as it ended

    Validator v;                                     // seq still goes up, no rejects
    check_all_valid(v, msgs);
}

TEST(test_silence_forever_triggers_no_answers) {
    Car car(with({"--silence-after", "0.2"}));
    car.conn->read_for(0.3);
    car.conn->send_json({{"type", "ping"}, {"id", 1}});
    CHECK_EQ(car.conn->read_for(0.5), json::array());
}

TEST(test_disconnect_and_reconnect_sends_waiting_events) {
    // the connection drops at 0.5 s; TARGET_FOUND happens at 0.6 s, while disconnected
    Car car(with({"--disconnect-at", "0.5", "--reconnect-delay", "0.3"}, {{"PATROL", 0.6}, {"ACQUIRE", 3}}, true));
    std::vector<json> first = car.conn->read_for(1.0);
    std::vector<json> second = car.srv.accept(3.0)->read_for(0.6);   // the vehicle comes back
    CHECK_EQ(car.vehicle.stop().at("stats").at("reconnects"), 1);
    CHECK(events(first, "TARGET_FOUND").empty());
    CHECK(events(second, "TARGET_FOUND").at(0).at("t") < 0.8);          // made while the link was down
    CHECK_EQ(second.at(0).at("type"), "event");                         // waiting events are sent first
    CHECK_EQ(of_type(second, "telemetry").at(0).at("seq").get<long long>(),
             last(of_type(first, "telemetry")).at("seq").get<long long>() + 1);   // seq continues
}

TEST(test_reconnect_with_seq_reset) {
    Car car(with({"--disconnect-at", "0.4", "--reconnect-delay", "0.2", "--reset-seq-on-reconnect"}));
    std::vector<json> first = car.conn->read_for(0.8);
    std::vector<json> second = car.srv.accept(3.0)->read_for(0.5);
    CHECK_EQ(of_type(second, "telemetry").at(0).at("seq"), 0);
    Validator v;
    check_all_valid(v, first);
    v.reset_seq();                                   // what the server does on reconnect
    check_all_valid(v, second);
}

TEST(test_keeps_trying_when_server_is_down) {
    const int port = free_port();                    // nothing listens on this port yet
    MockProcess vehicle("ws://127.0.0.1:" + std::to_string(port) + "/ws/vehicle?key=k", with({"--reconnect-delay", "0.1"}));
    // Windows answers a closed local port only after ~2 s (it retries the connection), so there the
    // vehicle needs longer for two failed tries
#ifdef _WIN32
    sleep_s(5.0);
#else
    sleep_s(0.6);
#endif
    WsServer srv(port);
    std::vector<json> msgs = srv.accept(6.0)->read_for(0.2);
    CHECK(vehicle.stop().at("stats").value("connect_fail", 0) >= 2);
    CHECK(!of_type(msgs, "telemetry").empty());
}

TEST(test_parse_scenario) {
    RunResult good = run_program("mock_sheriff", {"--url", "ws://127.0.0.1:1/x", "--scenario",
                                                  "patrol:0.1, ACQUIRE:0.15", "--duration", "0.3"});
    CHECK_MSG(good.code == 0, good.err);
    RunResult bad = run_program("mock_sheriff", {"--scenario", "FLYING:2"});
    CHECK_EQ(bad.code, 2);
    CHECK_MSG(bad.err.find("unknown phase FLYING") != std::string::npos, bad.err);
}

// ---------- data contract details (document section 3 and 4.2) ----------

TEST(test_default_scenario_plays_all_8_phases) {
    json defaults = json::parse(run_program("mock_sheriff", {"--dump-defaults"}).out);
    std::set<std::string> played;
    for (const json& step : defaults.at("scenario")) played.insert(step.at(0).get<std::string>());
    CHECK_EQ(played, std::set<std::string>(sheriff::PHASES.begin(), sheriff::PHASES.end()));
    CHECK_EQ(played.size(), 8);
}

TEST(test_motors_m4_order_is_fl_bl_fr_br) {
    Car car(with({}, {{"PURSUIT", 5}}, true));
    const json m = last(of_type(car.conn->read_for(0.5), "telemetry"));
    CHECK(m.at("wheel_l") != m.at("wheel_r"));       // turning, so the sides differ
    CHECK_EQ(m.at("motors_m4").size(), 4);
    const double fl = m.at("motors_m4").at(0), bl = m.at("motors_m4").at(1), fr = m.at("motors_m4").at(2), br = m.at("motors_m4").at(3);
    CHECK(fl == bl && fr == br && fl != fr);         // [FL, BL, FR, BR]: left pair, then right pair
    CHECK(std::abs(fl - m.at("wheel_l").get<double>()) < 10);   // percent, the ESP32 is a little below
    CHECK(std::abs(fr - m.at("wheel_r").get<double>()) < 10);
}

TEST(test_capture_count_s_is_seconds_within_capture_distance) {
    // far away, then 2.3 s within capture distance, then far again
    Car car(with({}, {{"PURSUIT", 0.5}, {"DOCUMENT", 2.3}, {"PURSUIT", 2}}, true));
    std::vector<json> t = of_type(car.conn->read_for(3.6), "telemetry");
    std::vector<json> doc, pursuit;
    for (const json& m : t) {
        if (m.at("phase") == "DOCUMENT") doc.push_back(m.at("capture_count_s"));
        if (m.at("phase") == "PURSUIT") pursuit.push_back(m.at("capture_count_s"));
    }
    CHECK(!doc.empty() && is_sorted(doc));           // counts whole seconds
    CHECK_EQ(doc.front(), 0);
    CHECK_EQ(doc.back(), 2);
    CHECK_EQ(last(t).at("phase"), "PURSUIT");
    CHECK_EQ(last(t).at("capture_count_s"), 0);        // resets when out of range
    for (std::size_t i = 0; i < 5; i++) CHECK_EQ(pursuit.at(i), 0);
}
