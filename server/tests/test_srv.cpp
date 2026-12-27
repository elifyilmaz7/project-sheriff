// SRV-T1 ... SRV-T7 from the Server Module Documentation (section 6): the parts about validation and storage,
// with the fake vehicle -> validator -> storage chain. The server parts are in test_srv_server.cpp.
//
// Only these tests:                      server_tests test_srv::
// Full 10-minute load test (SRV-T3):     set the environment variable SRV_T3_SECONDS=600, then run
#define TEST_GROUP "test_srv"
#include "test_framework.h"
#include "test_tools.h"

#include <algorithm>
#include <cstdlib>
#include <exception>
#include <set>

using namespace tools;
using sheriff::Result;
using sheriff::Validator;

namespace {

double t3_seconds() {
    const char* s = std::getenv("SRV_T3_SECONDS");
    return s && *s ? std::stod(s) : 10.0;
}

// Stands for the receiving part of the server: reads the vehicle's messages, validates and stores them,
// and marks link outages (nothing received for link_lost_s). Runs in its own thread until stop().
class Pipeline {
public:
    Pipeline(Store& store, WsServer& srv, double link_lost_s) : store_(store), srv_(srv), link_lost_s_(link_lost_s) {
        thread_ = std::thread([this] {
            try {
                loop();
            } catch (...) {
                error_ = std::current_exception();
            }
        });
    }
    ~Pipeline() { join(); }
    void stop() {
        join();
        if (error_) std::rethrow_exception(error_);
    }

    // read these after stop()
    std::vector<json> accepted;                                  // accepted vehicle messages
    std::vector<std::string> rejected;                           // reasons of the rejected ones
    std::vector<std::pair<double, std::string>> link_changes;    // (seconds since the first connection, status)

private:
    void join() {
        stop_ = true;
        if (thread_.joinable()) thread_.join();
    }

    void loop() {
        bool first = true;
        while (!stop_) {
            std::shared_ptr<WsConn> conn = srv_.try_accept(0.05);
            if (!conn) continue;
            if (first) t0_ = now();
            else store_.validator.reset_seq();                   // the vehicle reconnected: its seq may start again
            first = false;
            while (!stop_ && !conn->closed()) {
                std::optional<std::string> raw = conn->recv(0.05);
                if (raw) on_message(*raw);
                else if (!lost_ && last_rx_ && now() - *last_rx_ > link_lost_s_) set_link("LINK_LOST", std::nullopt);
            }
        }
    }

    void on_message(const std::string& raw) {
        last_rx_ = now();
        Result r = store_.ingest(raw);
        if (!r.ok) {
            rejected.push_back(r.reason);
            return;
        }
        json m = json::parse(raw);
        // link is back: marked with the time of the first FRESH message (not a resent old event)
        if (lost_ && (r.msg_type == "telemetry" || r.msg_type == "heartbeat")) set_link("CONNECTED", m.at("t").get<double>());
        accepted.push_back(std::move(m));
    }

    void set_link(const std::string& status, std::optional<double> t) {
        lost_ = status == "LINK_LOST";
        link_changes.emplace_back(now() - t0_, status);
        store_.storage.mark_link(status, t, 0.0, std::nullopt);
    }

    Store& store_;
    WsServer& srv_;
    double link_lost_s_;
    double t0_ = 0;
    std::optional<double> last_rx_;
    bool lost_ = false;
    std::atomic<bool> stop_{false};
    std::exception_ptr error_;
    std::thread thread_;
};

struct Recording {
    std::vector<json> accepted;
    std::vector<std::string> rejected;
    std::vector<std::pair<double, std::string>> link_changes;
    json summary;
    long long mission_id = 0;
    std::vector<json> of(const std::string& type) const { return of_type(accepted, type); }
};

// Runs fake vehicle -> pipeline -> storage for `seconds`, then ends the mission
Recording record(const std::string& db_path, double seconds, const MockOptions& options, double link_lost_s = 3.0) {
    Recording rec;
    Store store(db_path);
    rec.mission_id = store.storage.start_mission("srv test");
    {
        WsServer srv;
        Pipeline pipe(store, srv, link_lost_s);
        MockProcess car(srv.url(), options);
        sleep_s(seconds);
        pipe.stop();
        car.stop();
        rec.accepted = pipe.accepted;
        rec.rejected = pipe.rejected;
        rec.link_changes = pipe.link_changes;
    }
    store.storage.end_mission("DONE");
    rec.summary = store.storage.mission_summary(rec.mission_id).value();
    return rec;
}

MockOptions car(double rate_hz, std::vector<std::string> more = {}, Scenario scenario = {}, bool auto_start = false) {
    MockOptions o;
    o.rate_hz = rate_hz;
    o.scenario = std::move(scenario);
    o.auto_start = auto_start;
    o.more = std::move(more);
    return o;
}

struct Files {
    TempDir dir;
    std::string db = dir.file("srv.db");
};

std::string of_mission(const Recording& rec) { return " WHERE mission_id=" + std::to_string(rec.mission_id); }

}  // namespace

// =====================================================================
// SRV-T1 Validation: valid messages, then a missing field, unknown phase,
// conf = 1.7, tof out of range and a repeated seq.
// =====================================================================

TEST(test_t1_valid_messages_accepted) {
    Validator v;
    const std::vector<json> good = {tel(0, 0.0), evt(0, 0.1),
                                    {{"type", "heartbeat"}, {"source", "sim"}, {"seq", 0}, {"t", 1.0}},
                                    {{"type", "pong"}, {"id", 1}},
                                    {{"type", "ack"}, {"cmd_id", 1}, {"ok", true}}};
    for (const json& m : good) {
        Result r = v.check_vehicle(m.dump());
        CHECK_MSG(r.ok, r.reason + " " + r.detail + " " + m.dump());
    }
    CHECK_EQ(v.accepted(), 5);
    CHECK(v.rejected().empty());
}

static void bad_telemetry(const json& m, const std::string& reason) {
    Validator v;
    Result r = v.check_vehicle(m.dump());
    CHECK(!r.ok);
    CHECK_EQ(r.reason, reason);
    CHECK_EQ(v.rejected(), {{reason, 1}});
}
static json tel_without(const std::string& field) {
    json m = tel(0, 0.0);
    m.erase(field);
    return m;
}
static const testing::Register bad_telemetry_tests[] = {
    {TEST_GROUP, "test_t1_bad_telemetry_rejected[change0-missing_field]",
     [] { bad_telemetry(tel_without("battery_v"), "missing_field"); }},
    {TEST_GROUP, "test_t1_bad_telemetry_rejected[change1-unknown_value]",
     [] { bad_telemetry(tel(0, 0.0, {{"phase", "FLYING"}}), "unknown_value"); }},
    {TEST_GROUP, "test_t1_bad_telemetry_rejected[change2-out_of_range]",
     [] {
         bad_telemetry(tel(0, 0.0, {{"phase", "PURSUIT"}, {"visible", true}, {"err_x", 10.0}, {"w", 80.0}, {"conf", 1.7}}),
                       "out_of_range");
     }},
    {TEST_GROUP, "test_t1_bad_telemetry_rejected[change3-out_of_range]",
     [] { bad_telemetry(tel(0, 0.0, {{"tof", json::array({2500, 800, nullptr})}}), "out_of_range"); }},
    {TEST_GROUP, "test_t1_bad_telemetry_rejected[change4-out_of_range]",
     [] { bad_telemetry(tel(0, 0.0, {{"tof", json::array({-1, 800, nullptr})}}), "out_of_range"); }},
    {TEST_GROUP, "test_t1_bad_telemetry_rejected[change5-out_of_range]",
     [] { bad_telemetry(tel(0, 0.0, {{"pan_deg", 90.0}}), "out_of_range"); }},
    {TEST_GROUP, "test_t1_bad_telemetry_rejected[change6-unknown_field]",
     [] { bad_telemetry(tel(0, 0.0, {{"extra_field", 1}}), "unknown_field"); }},
    {TEST_GROUP, "test_t1_bad_telemetry_rejected[change7-inconsistent]",   // target value in PATROL must be null
     [] { bad_telemetry(tel(0, 0.0, {{"err_x", 5.0}}), "inconsistent"); }},
    {TEST_GROUP, "test_t1_bad_telemetry_rejected[change8-wrong_type]",
     [] { bad_telemetry(tel(0, 0.0, {{"seq", "abc"}}), "wrong_type"); }},
};

TEST(test_t1_repeated_and_falling_seq_rejected) {
    Validator v;
    CHECK(v.check_vehicle(tel(5, 0.0).dump()).ok);
    CHECK_EQ(v.check_vehicle(tel(5, 0.03).dump()).reason, "bad_seq");   // repeated
    CHECK_EQ(v.check_vehicle(tel(4, 0.06).dump()).reason, "bad_seq");   // falling
    CHECK(v.check_vehicle(tel(6, 0.09).dump()).ok);                     // goes on normally
    CHECK(v.check_vehicle(evt(0, 0.1).dump()).ok);                      // each type has its own counter
}

static void garbage(const std::string& raw) {
    Validator v;
    Result r = v.check_vehicle(raw);
    CHECK(!r.ok);
    CHECK_MSG(r.reason == "bad_json" || r.reason == "unknown_type", r.reason);
}
static const testing::Register garbage_tests[] = {
    {TEST_GROUP, "test_t1_garbage_does_not_crash[not json]", [] { garbage("not json"); }},
    {TEST_GROUP, "test_t1_garbage_does_not_crash[[1, 2]]", [] { garbage("[1, 2]"); }},
    {TEST_GROUP, "test_t1_garbage_does_not_crash[null]", [] { garbage("null"); }},
    {TEST_GROUP, "test_t1_garbage_does_not_crash[{\"type\": \"selfie\"}]", [] { garbage("{\"type\": \"selfie\"}"); }},
    {TEST_GROUP, "test_t1_garbage_does_not_crash[{\"no_type\": 1}]", [] { garbage("{\"no_type\": 1}"); }},
    {TEST_GROUP, "test_t1_garbage_does_not_crash[]", [] { garbage(""); }},
    {TEST_GROUP, "test_t1_garbage_does_not_crash[{]", [] { garbage("{"); }},
};

TEST(test_t1_bad_messages_are_not_stored_and_server_keeps_going) {
    Files f;
    Recording rec = record(f.db, 2.0, car(30, {"--bad-seq-every", "9", "--bad-phase-every", "13",
                                               "--out-of-range-every", "17"}));
    CHECK_EQ(std::set<std::string>(rec.rejected.begin(), rec.rejected.end()),
             std::set<std::string>{"bad_seq", "unknown_value", "out_of_range"});
    Db db(f.db);
    // only accepted ones are stored
    CHECK_EQ(db.value("SELECT COUNT(*) FROM telemetry" + of_mission(rec)), rec.of("telemetry").size());
    CHECK_EQ(db.value("SELECT COUNT(*) FROM telemetry WHERE phase='FLYING'"), 0);
    CHECK(rec.of("telemetry").size() > 40);                     // kept receiving after bad messages
}

// Example messages from section 3 of the Server Module Documentation

TEST(test_t1_document_examples) {
    Validator v;
    const std::vector<json> vehicle = {
        {{"type", "event"}, {"source", "sheriff"}, {"seq", 9}, {"t", 20.60}, {"event", "CAPTURE_LOGGED"}, {"phase", "NOTIFY"}},
        {{"type", "heartbeat"}, {"source", "sheriff"}, {"seq", 390}, {"t", 13.00}},
        {{"type", "pong"}, {"id", 7}},
        {{"type", "ack"}, {"cmd_id", 101}, {"ok", true}},
        {{"type", "ack"}, {"cmd_id", 102}, {"ok", false}, {"reason", "out_of_range"}}};
    for (const json& m : vehicle) CHECK_MSG(v.check_vehicle(m.dump()).ok, m.dump());
    const std::vector<json> commands = {
        {{"cmd_id", 101}, {"type", "COMMAND"}, {"action", "START_MISSION"}},
        {{"cmd_id", 101}, {"type", "COMMAND"}, {"action", "STOP"}},
        {{"cmd_id", 103}, {"type", "SERVO_OVERRIDE"}, {"servo_override_en", true}, {"servo_override_deg", 35.0}}};
    for (const json& c : commands) CHECK_MSG(v.check_command(c.dump()).ok, c.dump());
    // schemas.h rule: w_ref above the 640 px image width is rejected with out_of_range
    Result r = v.check_command(json{{"cmd_id", 104}, {"type", "TUNE_PARAMS"}, {"w_ref", 700}}.dump());
    CHECK(!r.ok);
    CHECK_EQ(r.reason, "out_of_range");
}

TEST(test_t1_document_telemetry_example) {
    const json doc_telemetry = {
        {"type", "telemetry"}, {"source", "sheriff"}, {"seq", 372}, {"t", 12.40}, {"phase", "PURSUIT"},
        {"visible", true}, {"det_source", "YOLO"}, {"err_x", -125}, {"ex_norm", -0.39}, {"w", 120}, {"conf", 0.93},
        {"target_dist_m", 1.15}, {"pan_deg", -12.5}, {"heading_err_deg", -12.5}, {"wheel_l", 68}, {"wheel_r", 36},
        {"motors_m4", json::array({66, 65, 35, 36})},
        {"tof", json::array({1900, 1400, 1800})}, {"battery_v", 11.4}, {"wd", 0}, {"capture_count_s", 0}};
    const json doc_tune = {{"cmd_id", 102}, {"type", "TUNE_PARAMS"}, {"servo_pid", json::array({1.2, 0, 0.1})},
                           {"steer_pid", json::array({3.2, 0, 0.2})}, {"speed_pid", json::array({1.5, 0.1, 0.05})},
                           {"w_ref", 396}};
    Validator v;
    Result r = v.check_vehicle(doc_telemetry.dump());
    Result c = v.check_command(doc_tune.dump());
    CHECK_MSG(r.ok, r.detail);
    CHECK_MSG(c.ok, c.detail);
}

// =====================================================================
// SRV-T2 Loss: mock vehicle at 20-30 Hz skips known sequence numbers.
// =====================================================================

static void known_skipped_seqs_are_counted(double rate_hz) {
    Files f;
    const std::set<int> skip = {10, 11, 12, 25};
    std::vector<std::string> flags;
    for (int s : skip) flags.insert(flags.end(), {"--skip-seq", std::to_string(s)});
    Recording rec = record(f.db, 2.5, car(rate_hz, flags));
    for (const json& m : rec.of("telemetry")) CHECK_MSG(skip.count(m.at("seq").get<int>()) == 0, m.dump());   // never arrived
    CHECK_EQ(rec.summary.at("missing_seq"), skip.size());
    const double expected = rec.summary.at("telemetry_count").get<double>() + static_cast<double>(skip.size());
    CHECK_NEAR(rec.summary.at("link_loss_rate").get<double>(), static_cast<double>(skip.size()) / expected, 1e-4);
    CHECK_EQ(rec.rejected, json::array());                      // a gap is loss, not a bad message
}
static const testing::Register skipped_seq_tests[] = {
    {TEST_GROUP, "test_t2_known_skipped_seqs_are_counted[20]", [] { known_skipped_seqs_are_counted(20); }},
    {TEST_GROUP, "test_t2_known_skipped_seqs_are_counted[30]", [] { known_skipped_seqs_are_counted(30); }},
};

TEST(test_t2_random_loss_rate) {
    Files f;
    MockOptions o = car(30, {"--drop", "0.1"});
    o.seed = 7;
    const double rate = record(f.db, 3.0, o).summary.at("link_loss_rate").get<double>();
    CHECK_MSG(0.03 < rate && rate < 0.2, std::to_string(rate));
}

// =====================================================================
// SRV-T3 Load: 30 messages per second for 10 minutes (18,000).
// Storage part here; the UI/twin part is in test_srv_server.cpp.
// =====================================================================

TEST(test_t3_storage_keeps_18000_messages) {
    Files f;
    Store s(f.db);
    long long mid = s.storage.start_mission("load");
    const double start = now();
    long long biggest_queue = 0;
    // 10 minutes of data: each second's 30 messages arrive together, then a short pause.
    // The pause is ~1 ms instead of 1 s, so this is much faster than the real stream.
    for (int sec = 0; sec < 600; sec++) {
        for (int i = sec * 30; i < sec * 30 + 30; i++) s.storage.put_telemetry(tel(i, round_to(i / 30.0, 3)));
        if (sec % 10 == 0)
            s.storage.put_event(evt(sec / 10, sec, "PHASE_CHANGE", "PATROL", {{"from", "PATROL"}, {"to", "PATROL"}}));
        biggest_queue = std::max(biggest_queue, s.storage.stats().at("tel_queue").get<long long>());
        sleep_s(0.001);
    }
    s.storage.end_mission();
    const double took = now() - start;
    json summary = s.storage.mission_summary(mid).value();
    CHECK_EQ(summary.at("telemetry_count"), 18000);
    CHECK_EQ(summary.at("dropped_by_storage"), 0);
    CHECK_EQ(summary.at("missing_seq"), 0);
    CHECK_EQ(summary.at("events"), {{"PHASE_CHANGE", 60}});
    CHECK_MSG(took < 60, std::to_string(took) + " s, the real stream gives 600 s");
    CHECK_MSG(biggest_queue < 5000, std::to_string(biggest_queue));   // never close to dropping
}

TEST(test_t3_realtime_stream) {
    Files f;
    const double seconds = t3_seconds();
    Recording rec = record(f.db, seconds, car(30, {}, {{"PATROL", seconds * 2}}, true));
    const std::size_t n = rec.of("telemetry").size();
    CHECK_EQ(rec.rejected, json::array());
    CHECK_EQ(rec.summary.at("telemetry_count"), n);                // every accepted message stored
    CHECK_EQ(rec.summary.at("dropped_by_storage"), 0);
    CHECK_EQ(rec.summary.at("missing_seq"), 0);
    CHECK_MSG(static_cast<double>(n) >= 25 * (seconds - 1), std::to_string(n));   // about 30 Hz (Windows timers are coarse)
}

// =====================================================================
// SRV-T4 Link cut: silence the mock vehicle for 10 s with two events queued, then restore it.
// =====================================================================

TEST(test_t4_link_cut_10s_two_events_queued) {
    Files f;
    // silent from t=1.0 to t=11.0; the phase change at t=1.5 makes PHASE_CHANGE + TARGET_FOUND during it
    Recording rec = record(f.db, 12.5, car(30, {"--silence-after", "1", "--silence-for", "10"},
                                           {{"PATROL", 1.5}, {"ACQUIRE", 30}}, true));

    // link monitor: LINK_LOST about 3 s after the last message, CONNECTED again after the silence
    CHECK_EQ(rec.link_changes.size(), 2);
    CHECK_EQ(rec.link_changes[0].second, "LINK_LOST");
    CHECK_EQ(rec.link_changes[1].second, "CONNECTED");
    CHECK_BETWEEN(3.8, rec.link_changes[0].first, 4.6);         // silence starts ~1.0 s after the first message + 3 s

    // the two queued events arrive once, in order, after the silence, and pass validation
    std::vector<json> evs = rec.of("event");
    CHECK_EQ(column(evs, "event"), json::array({"PHASE_CHANGE", "TARGET_FOUND"}));
    for (const json& e : evs) CHECK_MSG(e.at("t") >= 1.0 && e.at("t") < 11.0, e.dump());
    CHECK_EQ(rec.rejected, json::array());

    // database: outage marked, nothing invented inside the gap, gap not counted as phase time
    CHECK_EQ(rec.summary.at("link_outages"), 1);
    CHECK_BETWEEN(9.5, rec.summary.at("link_outage_s").get<double>(), 10.6);
    Db db(f.db);
    CHECK_EQ(db.value("SELECT COUNT(*) FROM telemetry" + of_mission(rec) + " AND t > 1.05 AND t < 10.95"), 0);
    double phase_time = 0;
    for (const json& s : rec.summary.at("phase_time_s")) phase_time += s.get<double>();
    CHECK_MSG(phase_time < 4.0, std::to_string(phase_time));
    json stored = json::array();
    for (const auto& row : db.rows("SELECT event FROM events" + of_mission(rec) + " ORDER BY t, id")) stored.push_back(row[0]);
    CHECK_EQ(stored, json::array({"LINK_LOST", "PHASE_CHANGE", "TARGET_FOUND", "LINK_RESTORED"}));
}

// =====================================================================
// SRV-T6 Replay: recorded simulation run back (storage part; "to the twin" is in test_srv_server.cpp).
// =====================================================================

TEST(test_t6_summary_of_a_full_mission) {
    Files f;
    json s = record(f.db, 2.6, car(50, {}, FAST, true)).summary;
    CHECK_EQ(s.at("captures"), 1);
    CHECK_EQ(s.at("target_losses"), 1);                                        // one LOST phase in the scenario
    CHECK_NEAR(s.at("capture_time_s").get<double>(), 1.7, 0.15);               // start -> NOTIFY
    CHECK_NEAR(s.at("pursuit_to_capture_s").get<double>(), 1.5, 0.15);         // TARGET_FOUND -> NOTIFY
    std::set<std::string> phases, wanted;
    for (const auto& item : s.at("phase_time_s").items()) phases.insert(item.key());
    for (const auto& step : FAST) wanted.insert(step.first);
    CHECK_EQ(phases, wanted);
    CHECK_EQ(s.at("link_outages"), 0);
}

// The same "link" message the server sends the UI (schemas.h: status, loss_rate 0..1, rtt_ms?)
static bool is_link_message(const json& m) {
    return m.size() == 4 && m.contains("type") && m.contains("rtt_ms") && m.contains("status") && m.contains("loss_rate") &&
           (m.at("status") == "CONNECTED" || m.at("status") == "LINK_LOST") && m.at("loss_rate") >= 0 && m.at("loss_rate") <= 1;
}

TEST(test_t6_replay_gives_back_the_recorded_run) {
    Files f;
    // short outage, so link marks are in the record
    Recording rec = record(f.db, 2.6, car(50, {"--silence-after", "1", "--silence-for", "1.2"}, FAST, true), 0.6);

    Store s(f.db);
    std::vector<json> out = s.replay(rec.mission_id).first;
    const double took = s.replay(rec.mission_id, 4.0).second;

    std::vector<json> vehicle, times, recorded = rec.of("telemetry");
    for (const json& m : out) {
        if (m.at("type") != "link") vehicle.push_back(m);
        if (m.contains("t")) times.push_back(m.at("t"));
    }
    for (const json& e : rec.of("event")) recorded.push_back(e);
    auto by_time = [](const json& a, const json& b) {
        return std::make_pair(a.at("t").get<double>(), a.at("type").get<std::string>()) <
               std::make_pair(b.at("t").get<double>(), b.at("type").get<std::string>());
    };
    std::vector<json> replayed = vehicle;
    std::stable_sort(replayed.begin(), replayed.end(), by_time);
    std::stable_sort(recorded.begin(), recorded.end(), by_time);
    CHECK_MSG(replayed == recorded, std::to_string(replayed.size()) + " replayed, " + std::to_string(recorded.size()) + " recorded");
    CHECK(is_sorted(times));                                    // in vehicle time order

    std::vector<json> links = of_type(out, "link");
    CHECK_EQ(column(links, "status"), json::array({"LINK_LOST", "CONNECTED"}));
    for (const json& m : links) CHECK_MSG(is_link_message(m), m.dump());   // the UI can read them as normal link messages

    Validator v;                                                // replayed vehicle messages are still valid
    for (const json& m : vehicle) CHECK_MSG(v.check_vehicle(m.dump()).ok, m.dump());

    const double span = last(vehicle).at("t").get<double>() - vehicle.front().at("t").get<double>();
    CHECK_BETWEEN(span / 4 * 0.7, took, span / 4 + 0.6);
}

// =====================================================================
// The server-side parts of SRV-T2 ... SRV-T6 are in test_srv_server.cpp (they run the real server).
// =====================================================================

TEST_SKIPPED(test_t7_integration_manual, "SRV-T7 is done by hand with the real SHERIFF, Control and UI");
