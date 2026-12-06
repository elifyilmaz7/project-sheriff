// Tests for Storage. Prints PASS or FAIL; returns 1 if any test fails.
#include <cmath>
#include <cstdio>
#include <iostream>
#include <string>
#include <vector>

#include "storage.h"

using sheriff::json;
using sheriff::Storage;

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

static json make_tel(long long seq, double t, const std::string& phase, double battery_v) {
    return json{
        {"type", "telemetry"},
        {"source", "sheriff"},
        {"seq", seq},
        {"t", t},
        {"phase", phase},
        {"visible", phase == "PURSUIT"},
        {"pan_deg", 0.0},
        {"wheel_l", 0.5},
        {"wheel_r", 0.5},
        {"motors_m4", {0.5, 0.5, 0.5, 0.5}},
        {"tof", {1000, 1000, 1000}},
        {"battery_v", battery_v},
        {"wd", 0},
        {"capture_count_s", 0},
    };
}

int main() {
    const std::string db_path = "test_sheriff_storage.db";
    std::remove(db_path.c_str());
    std::remove((db_path + "-wal").c_str());
    std::remove((db_path + "-shm").c_str());

    // 1. Basic mission lifecycle, telemetry, events, link outages, summary & replay
    {
        Storage st(db_path, 100, 50, 0.05);
        st.start();

        // Telemetry before mission starts is ignored
        st.put_telemetry(make_tel(0, 0.0, "PATROL", 12.0));
        expect("telemetry without mission is ignored", st.stats()["ignored_tel"] == 1);

        long long mid = st.start_mission("demo_run");
        expect("mission started with id >= 1", mid >= 1 && st.mission_id() == mid);
        expect("mission_exists returns true", st.mission_exists(mid));
        expect("mission_exists returns false for unknown id", !st.mission_exists(99999));

        st.put_telemetry(make_tel(1, 1.0, "PATROL", 12.0));
        st.put_telemetry(make_tel(2, 1.5, "PURSUIT", 11.8));
        st.put_event(json{{"type", "event"}, {"source", "sheriff"}, {"seq", 1}, {"t", 1.5},
                          {"event", "TARGET_FOUND"}, {"phase", "PURSUIT"}});
        // Simulate a 2.0s link outage (gap > 1.0s)
        st.mark_link("LINK_LOST", 0.05, 12.3);
        expect("outage_open is true after LINK_LOST", st.outage_open());
        st.mark_link("LINK_LOST", 0.1, 15.0);  // duplicate must be ignored

        // Missing seq 3 -> seq 4 arrives at t=3.5
        st.put_telemetry(make_tel(4, 3.5, "PURSUIT", 11.5));
        st.mark_link("CONNECTED", 0.02, 8.5);
        expect("outage_open is false after CONNECTED", !st.outage_open());

        st.put_telemetry(make_tel(5, 4.0, "DOCUMENT", 11.4));
        st.put_event(json{{"type", "event"}, {"source", "sheriff"}, {"seq", 2}, {"t", 4.0},
                          {"event", "CAPTURE_LOGGED"}, {"phase", "DOCUMENT"}});

        auto ended = st.end_mission("DONE");
        expect("end_mission returns mission id", ended == mid && !st.mission_id().has_value());

        auto summary = st.mission_summary(mid);
        expect("summary returned", summary.has_value());
        expect("summary telemetry_count == 4", summary && (*summary)["telemetry_count"] == 4);
        expect("summary missing_seq == 1", summary && (*summary)["missing_seq"] == 1);
        expect("summary captures == 1", summary && (*summary)["captures"] == 1);
        expect("summary capture_time_s == 3.0", summary && (*summary)["capture_time_s"] == 3.0);
        expect("summary pursuit_to_capture_s == 2.5", summary && (*summary)["pursuit_to_capture_s"] == 2.5);
        expect("summary link_outages == 1", summary && (*summary)["link_outages"] == 1);
        expect("summary link_outage_s == 2.0", summary && (*summary)["link_outage_s"] == 2.0);
        expect("summary final_phase == DOCUMENT", summary && (*summary)["final_phase"] == "DOCUMENT");
        expect("summary battery min == 11.4", summary && (*summary)["battery_v"]["min"] == 11.4);

        auto missions = st.list_missions();
        expect("list_missions has 1 mission", missions.size() == 1 && missions[0]["telemetry_count"] == 4);

        // Replay without waiting (speed = nullopt)
        std::vector<json> replayed;
        st.replay(mid, [&](const json& m) {
            replayed.push_back(m);
            return true;
        }, std::nullopt);
        // 4 telemetry + 2 vehicle events + 2 link marks = 8 messages
        expect("replay returns all 8 messages in time order", replayed.size() == 8);

        st.stop();
    }

    // 2. Bounded telemetry queue drops oldest when full
    {
        Storage st(db_path, 3, 100, 10.0);  // large flush_s so queue fills before background write
        st.start();
        long long mid = st.start_mission("drop_test");
        for (int i = 1; i <= 5; ++i) {
            st.put_telemetry(make_tel(i, i * 0.1, "PATROL", 12.0));
        }
        st.end_mission("STOPPED");
        auto s = st.mission_summary(mid);
        expect("queue size 3 dropped 2 of 5 telemetry", s && (*s)["dropped_by_storage"] == 2 && (*s)["telemetry_count"] == 3);
        st.stop();
    }

    std::remove(db_path.c_str());
    std::remove((db_path + "-wal").c_str());
    std::remove((db_path + "-shm").c_str());

    std::cout << "\n" << passed << " passed, " << failed << " failed\n";
    return failed == 0 ? 0 : 1;
}
