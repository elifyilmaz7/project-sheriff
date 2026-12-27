// Tests for storage.cpp and history.cpp (part 4): missions, writing, summary, replay.
// The database file is also read with a second SQLite connection, to see what was really written.
#define TEST_GROUP "test_storage"
#include "test_framework.h"
#include "test_tools.h"

#include <numeric>

using namespace tools;

namespace {

struct Files {
    TempDir dir;
    std::string db = dir.file("test.db");
};

sheriff::StorageOptions options(std::size_t tel_max = 5000, int flush_ms = 100, int busy_ms = 5000) {
    sheriff::StorageOptions o;
    o.tel_max = tel_max;
    o.flush_ms = flush_ms;
    o.busy_ms = busy_ms;
    return o;
}

}  // namespace

// ---------- missions ----------

TEST(test_mission_start_and_end) {
    Files f;
    Store s(f.db);
    long long mid = s.storage.start_mission("deneme");
    json missions = s.storage.list_missions();
    CHECK_EQ(missions.at(0).at("id"), mid);
    CHECK_EQ(missions.at(0).at("status"), "RUNNING");
    s.storage.end_mission("DONE");
    json m = s.storage.list_missions().at(0);
    CHECK_EQ(m.at("status"), "DONE");
    CHECK(m.at("ended_at").is_number() && m.at("ended_at") >= m.at("started_at"));
    CHECK_EQ(s.storage.stats().at("mission_id"), nullptr);
}

TEST(test_second_start_while_running_fails) {
    Files f;
    Store s(f.db);
    s.storage.start_mission();
    std::string error;
    try {
        s.storage.start_mission();
    } catch (const std::runtime_error& e) {
        error = e.what();
    }
    CHECK_MSG(error.find("still running") != std::string::npos, error);
}

TEST(test_list_missions_newest_first) {
    Files f;
    Store s(f.db);
    for (const char* name : {"m0", "m1", "m2"}) {
        s.storage.start_mission(name);
        s.storage.end_mission();
    }
    json names = json::array();
    for (const json& m : s.storage.list_missions()) names.push_back(m.at("name"));
    CHECK_EQ(names, json::array({"m2", "m1", "m0"}));
}

TEST(test_running_mission_marked_interrupted_after_crash) {
    Files f;
    {
        JsonProgram other({find_program("sheriff_cli")});   // a separate program, so that it can really die
        other.call("open", {{"path", f.db}});
        other.call("start_mission", {{"name", "crash"}});
        other.kill();                                       // nothing is closed or written
    }
    Store s(f.db);
    CHECK_EQ(s.storage.list_missions().at(0).at("status"), "INTERRUPTED");
}

// ---------- writing ----------

TEST(test_messages_are_written_and_payload_kept) {
    Files f;
    long long mid;
    {
        Store s(f.db);
        mid = s.storage.start_mission();
        s.storage.put_telemetry(tel(0, 0.0));
        s.storage.put_event(evt(0, 0.01, "TARGET_FOUND", "ACQUIRE", {{"err_x", 12.0}}));
        s.storage.end_mission();
    }
    CHECK_EQ(count(f.db, "telemetry", "mission_id=" + std::to_string(mid)), 1);
    auto row = Db(f.db).rows("SELECT event, payload FROM events").at(0);
    CHECK_EQ(row[0], "TARGET_FOUND");
    CHECK_EQ(json::parse(row[1].get<std::string>()).at("data"), {{"err_x", 12.0}});
}

TEST(test_accepts_validated_messages) {
    // the server gives the messages that passed the Validator straight to storage
    Files f;
    {
        Store s(f.db);
        s.storage.start_mission();
        CHECK(s.ingest(tel(0, 0.0).dump()).ok);
        CHECK(s.ingest(evt(0, 0.0).dump()).ok);
        s.storage.end_mission();
    }
    auto row = Db(f.db).rows("SELECT phase, payload FROM telemetry").at(0);
    CHECK_EQ(row[0], "PATROL");
    CHECK_EQ(json::parse(row[1].get<std::string>()).at("tof"), json::array({nullptr, 800, nullptr}));
    CHECK_EQ(count(f.db, "events"), 1);
}

TEST(test_writer_writes_in_background) {
    Files f;
    Store s(f.db, options(5000, 50));
    s.storage.start_mission();
    s.storage.put_telemetry(tel(0, 0.0));
    sleep_s(0.3);                          // no flush, the writer thread must do it
    CHECK_EQ(s.storage.stats().at("tel_queue"), 0);
    CHECK_EQ(count(f.db, "telemetry"), 1);
}

TEST(test_overload_drops_oldest_telemetry_never_events) {
    Files f;
    long long mid;
    {
        Store s(f.db, options(100));
        mid = s.storage.start_mission();
        s.storage.set_writer_paused(true);   // the disk "cannot keep up": the queue overflows
        for (int i = 0; i < 1000; i++) s.storage.put_telemetry(tel(i, i * 0.03));
        for (int i = 0; i < 50; i++) s.storage.put_event(evt(i, i * 0.6));
        CHECK_EQ(s.storage.stats().at("dropped_tel"), 900);
        s.storage.set_writer_paused(false);
        s.storage.end_mission();
    }
    std::vector<int> newest(100);
    std::iota(newest.begin(), newest.end(), 900);
    json seqs = json::array();
    Db db(f.db);
    for (const auto& r : db.rows("SELECT seq FROM telemetry ORDER BY seq")) seqs.push_back(r[0]);
    CHECK_EQ(seqs, newest);                  // the newest 100 are kept
    CHECK_EQ(count(f.db, "events"), 50);     // every event is kept
    CHECK_EQ(db.value("SELECT dropped_tel FROM missions WHERE id=" + std::to_string(mid)), 900);
}

TEST(test_stop_writes_everything_left) {
    Files f;
    Store s(f.db, options(5000, 10000));     // the writer would wait 10 s, so stop() has to write the rest
    s.storage.start_mission();
    for (int i = 0; i < 50; i++) s.storage.put_telemetry(tel(i, i * 0.03));
    s.storage.put_event(evt(0, 0.5));
    s.storage.stop();
    CHECK_EQ(count(f.db, "telemetry"), 50);
    CHECK_EQ(count(f.db, "events"), 1);
    CHECK_EQ(Db(f.db).value("SELECT status FROM missions"), "INTERRUPTED");
}

TEST(test_without_mission_telemetry_ignored_events_kept) {
    Files f;
    {
        Store s(f.db);
        s.storage.put_telemetry(tel(0, 0.0));
        s.storage.put_event(evt(0, 0.0, "LOW_BATTERY", "PATROL"));
        CHECK(s.storage.flush());
        CHECK_EQ(s.storage.stats().at("ignored_tel"), 1);
    }
    CHECK_EQ(count(f.db, "telemetry"), 0);
    CHECK_EQ(count(f.db, "events", "mission_id IS NULL"), 1);
}

TEST(test_events_not_lost_when_write_fails) {
    Files f;
    {
        Store s(f.db, options(5000, 50, 100));
        s.storage.start_mission();
        CHECK(s.storage.flush());
        json st;
        {
            // another program holds the database lock: the writer cannot write
            Db blocker(f.db);
            blocker.exec("BEGIN IMMEDIATE");
            s.storage.put_event(evt(0, 0.0));
            sleep_s(0.6);
            st = s.storage.stats();
            blocker.exec("ROLLBACK");
        }
        CHECK(st.at("write_errors") >= 1);
        CHECK_EQ(st.at("evt_queue"), 1);        // still waiting to be written, not lost
        CHECK(s.storage.flush());
    }
    CHECK_EQ(count(f.db, "events"), 1);
}

// ---------- summary ----------

TEST(test_summary) {
    Files f;
    Store s(f.db);
    long long mid = s.storage.start_mission("ozet");
    double t = 0.0;
    int seq = 0;
    // 1 s PATROL, 0.5 s ACQUIRE, 1 s PURSUIT at 10 Hz; seq 12..14 lost on the link
    for (const auto& [phase, n] : std::vector<std::pair<std::string, int>>{{"PATROL", 10}, {"ACQUIRE", 5}, {"PURSUIT", 10}})
        for (int i = 0; i < n; i++) {
            if (seq < 12 || seq > 14)
                s.storage.put_telemetry(tel(seq, round_to(t, 2), {{"phase", phase}, {"battery_v", 12.0 - t / 10}}));
            seq++;
            t += 0.1;
        }
    s.storage.put_event(evt(0, 1.0, "TARGET_FOUND"));
    s.storage.put_event(evt(1, 2.0, "CAPTURE_LOGGED", "DOCUMENT"));
    s.storage.put_event(evt(2, 2.1, "CAPTURE_LOGGED", "DOCUMENT"));
    s.storage.end_mission();
    json sm = s.storage.mission_summary(mid).value();

    CHECK_EQ(sm.at("status"), "DONE");
    CHECK_EQ(sm.at("telemetry_count"), 22);
    CHECK_EQ(sm.at("missing_seq"), 3);
    CHECK_NEAR(sm.at("link_loss_rate").get<double>(), 3.0 / 25, 1e-4);
    CHECK_EQ(sm.at("reconnects"), 0);
    CHECK_NEAR(sm.at("phase_time_s").at("PATROL").get<double>(), 1.0, 0.01);
    CHECK_NEAR(sm.at("phase_time_s").at("ACQUIRE").get<double>(), 0.5, 0.01);
    CHECK_EQ(sm.at("final_phase"), "PURSUIT");
    CHECK_EQ(sm.at("events"), {{"TARGET_FOUND", 1}, {"CAPTURE_LOGGED", 2}});
    CHECK_EQ(sm.at("captures"), 2);
    CHECK_EQ(sm.at("battery_v").at("start"), 12.0);
    CHECK(sm.at("battery_v").at("min") < 12.0);
    // the summary goes to the UI as JSON: plain numbers
    CHECK(sm.at("rate_hz").is_number_float() && sm.at("battery_v").at("end").is_number_float());
    CHECK(sm.at("missing_seq").is_number_integer());
}

TEST(test_summary_counts_reconnect_not_as_loss) {
    Files f;
    Store s(f.db);
    long long mid = s.storage.start_mission();
    for (int i = 0; i < 5; i++) s.storage.put_telemetry(tel(i, i * 0.1));
    for (int i = 0; i < 5; i++) s.storage.put_telemetry(tel(i, 1.0 + i * 0.1));   // reconnected, seq from 0 again
    s.storage.end_mission();
    json sm = s.storage.mission_summary(mid).value();
    CHECK_EQ(sm.at("reconnects"), 1);
    CHECK_EQ(sm.at("missing_seq"), 0);
}

TEST(test_summary_empty_and_unknown_mission) {
    Files f;
    Store s(f.db);
    long long mid = s.storage.start_mission();
    s.storage.end_mission();
    json empty = s.storage.mission_summary(mid).value();
    CHECK_EQ(empty.at("telemetry_count"), 0);
    CHECK_EQ(empty.at("events"), json::object());
    CHECK(!s.storage.mission_summary(999).has_value());
}

// ---------- replay ----------

static long long fill_for_replay(Store& s) {
    long long mid = s.storage.start_mission();
    for (int i = 0; i < 5; i++) s.storage.put_telemetry(tel(i, round_to(i * 0.1, 2)));
    s.storage.put_event(evt(0, 0.25));
    // an event sent late after a reconnect: arrives last but has an early t
    s.storage.put_event(evt(1, 0.05, "TARGET_LOST", "LOST"));
    s.storage.end_mission();
    return mid;
}

TEST(test_replay_order_by_vehicle_time) {
    Files f;
    Store s(f.db);
    auto [msgs, took] = s.replay(fill_for_replay(s));
    CHECK_EQ(column(msgs, "t"), json::array({0.0, 0.05, 0.1, 0.2, 0.25, 0.3, 0.4}));
    CHECK_EQ(msgs.at(1).at("event"), "TARGET_LOST");
    CHECK_EQ(msgs.at(0), tel(0, 0.0));   // same message that was put in
}

TEST(test_replay_timing) {
    Files f;
    Store s(f.db);
    auto [msgs, took] = s.replay(fill_for_replay(s), 2.0);
    CHECK_EQ(msgs.size(), 7);
    CHECK_BETWEEN(0.18, took, 0.5);   // 0.4 s of data at 2x speed = 0.2 s
}

TEST(test_replay_max_gap) {
    Files f;
    Store s(f.db);
    long long mid = s.storage.start_mission();
    s.storage.put_telemetry(tel(0, 0.0));
    s.storage.put_telemetry(tel(1, 60.0));   // 1 minute of silence
    s.storage.end_mission();
    auto [msgs, took] = s.replay(mid, 1.0, 0.1);
    CHECK_EQ(msgs.size(), 2);
    CHECK(took < 0.5);
}

TEST(test_mission_exists) {
    Files f;
    Store s(f.db);
    long long mid = s.storage.start_mission();
    CHECK(s.storage.mission_exists(mid));
    CHECK(!s.storage.mission_exists(mid + 1));
}

// ---------- history.cpp (the answers the server gives for /missions and /ws/replay) ----------

TEST(test_history_endpoints) {
    Files f;
    Store s(f.db);
    long long mid = fill_for_replay(s);
    sheriff::HttpAnswer list = s.history.get("/missions");
    CHECK_EQ(list.status, 200);
    CHECK_EQ(list.body.at(0).at("id"), mid);
    sheriff::HttpAnswer one = s.history.get("/missions/" + std::to_string(mid));
    CHECK_EQ(one.status, 200);
    CHECK_EQ(one.body.at("telemetry_count"), 5);
    CHECK_EQ(s.history.get("/missions/999").status, 404);
    CHECK_EQ(s.history.get("/missions/abc").status, 404);
    CHECK_EQ(s.history.get("/other").status, 404);
}

TEST(test_history_replay_open_checks_key_and_mission) {
    Files f;
    Store s(f.db);
    long long mid = fill_for_replay(s);
    const std::string path = "/ws/replay/" + std::to_string(mid);
    sheriff::ReplayRequest ok = s.history.open_replay(path + "?key=k&speed=2", "k");
    CHECK_EQ(ok.close_code, 0);
    CHECK_EQ(ok.mission_id, mid);
    CHECK_EQ(ok.speed, 2.0);
    CHECK_EQ(s.history.open_replay(path + "?key=wrong", "k").close_code, 4003);
    CHECK_EQ(s.history.open_replay("/ws/replay/999?key=k", "k").close_code, 4004);
    CHECK_EQ(s.history.open_replay(path + "?key=k&speed=fast", "k").close_code, 4000);
    CHECK_EQ(s.history.open_replay(path + "?key=a%20b", "a b").close_code, 0);   // %-encoded key
}
