# Tests for server/storage.cpp (C++), driven through the sheriff_cli program.
# Build first:  cmake -S server -B server/build  and  cmake --build server/build
# Run from the repository root:  pytest -q server/tests

import json
import sqlite3
import time

import pytest

from server.tests.cpp_tools import Store


# A valid telemetry message (schemas.h); change fields with keyword arguments
def tel(seq, t, phase="PATROL", **kw):
    m = {"type": "telemetry", "source": "sim", "seq": seq, "t": t, "phase": phase,
         "visible": False, "pan_deg": 0.0, "wheel_l": 50.0, "wheel_r": 50.0,
         "motors_m4": [50.0, 50.0, 50.0, 50.0], "tof": [None, 800, None], "battery_v": 12.0,
         "wd": 0, "capture_count_s": 0}
    m.update(kw)
    return m


# A valid event message
def evt(seq, t, name="TARGET_FOUND", phase="ACQUIRE", data=None):
    return {"type": "event", "source": "sim", "seq": seq, "t": t, "event": name, "phase": phase, "data": data}


@pytest.fixture
def db_path(tmp_path):
    return str(tmp_path / "test.db")


def count(path, table, where="1=1"):
    with sqlite3.connect(path) as c:
        return c.execute(f"SELECT COUNT(*) FROM {table} WHERE {where}").fetchone()[0]


# ---------- missions ----------

def test_mission_start_and_end(db_path):
    with Store(db_path) as s:
        mid = s.start_mission("deneme")
        missions = s.list_missions()
        assert missions[0]["id"] == mid and missions[0]["status"] == "RUNNING"
        s.end_mission("DONE")
        m = s.list_missions()[0]
        assert m["status"] == "DONE" and m["ended_at"] >= m["started_at"]
        assert s.stats()["mission_id"] is None


def test_second_start_while_running_fails(db_path):
    with Store(db_path) as s:
        s.start_mission()
        with pytest.raises(RuntimeError, match="still running"):
            s.start_mission()


def test_list_missions_newest_first(db_path):
    with Store(db_path) as s:
        for i in range(3):
            s.start_mission(f"m{i}")
            s.end_mission()
        assert [m["name"] for m in s.list_missions()] == ["m2", "m1", "m0"]


def test_running_mission_marked_interrupted_after_crash(db_path):
    s = Store(db_path)
    s.start_mission("crash")
    s.crash()                      # the program dies: nothing is closed or written
    with Store(db_path) as s:
        assert s.list_missions()[0]["status"] == "INTERRUPTED"


# ---------- writing ----------

def test_messages_are_written_and_payload_kept(db_path):
    with Store(db_path) as s:
        mid = s.start_mission()
        s.put_telemetry(tel(0, 0.0))
        s.put_event(evt(0, 0.01, data={"err_x": 12.0}))
        s.end_mission()
    assert count(db_path, "telemetry", f"mission_id={mid}") == 1
    with sqlite3.connect(db_path) as c:
        name, payload = c.execute("SELECT event, payload FROM events").fetchone()
    assert name == "TARGET_FOUND"
    assert json.loads(payload)["data"] == {"err_x": 12.0}


def test_accepts_validated_messages(db_path):
    # the server gives the messages that passed the C++ Validator straight to storage
    with Store(db_path) as s:
        s.start_mission()
        assert s.ingest(tel(0, 0.0))["ok"]
        assert s.ingest(evt(0, 0.0))["ok"]
        s.end_mission()
    with sqlite3.connect(db_path) as c:
        phase, payload = c.execute("SELECT phase, payload FROM telemetry").fetchone()
    assert phase == "PATROL" and json.loads(payload)["tof"] == [None, 800, None]
    assert count(db_path, "events") == 1


def test_writer_writes_in_background(db_path):
    with Store(db_path, flush_ms=50) as s:
        s.start_mission()
        s.put_telemetry(tel(0, 0.0))
        time.sleep(0.3)                # no flush, the writer thread must do it
        assert s.stats()["tel_queue"] == 0
        assert count(db_path, "telemetry") == 1


def test_overload_drops_oldest_telemetry_never_events(db_path):
    with Store(db_path, tel_max=100) as s:
        mid = s.start_mission()
        s.pause_writer(True)           # the disk "cannot keep up": the queue overflows
        s.put_many("telemetry", [tel(i, i * 0.03) for i in range(1000)])
        s.put_many("event", [evt(i, i * 0.6) for i in range(50)])
        assert s.stats()["dropped_tel"] == 900
        s.pause_writer(False)
        s.end_mission()
    with sqlite3.connect(db_path) as c:
        seqs = [r[0] for r in c.execute("SELECT seq FROM telemetry ORDER BY seq")]
        dropped = c.execute("SELECT dropped_tel FROM missions WHERE id=?", (mid,)).fetchone()[0]
    assert seqs == list(range(900, 1000))   # the newest 100 are kept
    assert count(db_path, "events") == 50   # every event is kept
    assert dropped == 900


def test_stop_writes_everything_left(db_path):
    s = Store(db_path, flush_ms=10000)  # writer would wait 10 s, so stop() has to write the rest
    s.start_mission()
    s.put_many("telemetry", [tel(i, i * 0.03) for i in range(50)])
    s.put_event(evt(0, 0.5))
    s.stop()
    s.cli.quit()
    assert count(db_path, "telemetry") == 50
    assert count(db_path, "events") == 1
    with sqlite3.connect(db_path) as c:
        assert c.execute("SELECT status FROM missions").fetchone()[0] == "INTERRUPTED"


def test_without_mission_telemetry_ignored_events_kept(db_path):
    with Store(db_path) as s:
        s.put_telemetry(tel(0, 0.0))
        s.put_event(evt(0, 0.0, name="LOW_BATTERY", phase="PATROL"))
        assert s.flush()
        assert s.stats()["ignored_tel"] == 1
    assert count(db_path, "telemetry") == 0
    assert count(db_path, "events", "mission_id IS NULL") == 1


def test_events_not_lost_when_write_fails(db_path):
    with Store(db_path, busy_ms=100, flush_ms=50) as s:
        s.start_mission()
        assert s.flush()
        # another program holds the database lock: the writer cannot write
        blocker = sqlite3.connect(db_path, isolation_level=None)
        try:
            blocker.execute("BEGIN IMMEDIATE")
            s.put_event(evt(0, 0.0))
            time.sleep(0.6)
            st = s.stats()
        finally:
            blocker.execute("ROLLBACK")
            blocker.close()
        assert st["write_errors"] >= 1
        assert st["evt_queue"] == 1           # still waiting to be written, not lost
        assert s.flush()
    assert count(db_path, "events") == 1


# ---------- summary ----------

def test_summary(db_path):
    with Store(db_path) as s:
        mid = s.start_mission("ozet")
        t = 0.0
        seq = 0
        # 1 s PATROL, 0.5 s ACQUIRE, 1 s PURSUIT at 10 Hz; seq 12..14 lost on the link
        for phase, n in (("PATROL", 10), ("ACQUIRE", 5), ("PURSUIT", 10)):
            for _ in range(n):
                if not 12 <= seq <= 14:
                    s.put_telemetry(tel(seq, round(t, 2), phase, battery_v=12.0 - t / 10))
                seq += 1
                t += 0.1
        s.put_event(evt(0, 1.0, "TARGET_FOUND"))
        s.put_event(evt(1, 2.0, "CAPTURE_LOGGED", "DOCUMENT"))
        s.put_event(evt(2, 2.1, "CAPTURE_LOGGED", "DOCUMENT"))
        s.end_mission()
        sm = s.mission_summary(mid)

    assert sm["status"] == "DONE"
    assert sm["telemetry_count"] == 22
    assert sm["missing_seq"] == 3
    assert sm["link_loss_rate"] == pytest.approx(3 / 25, abs=1e-4)
    assert sm["reconnects"] == 0
    assert sm["phase_time_s"]["PATROL"] == pytest.approx(1.0, abs=0.01)
    assert sm["phase_time_s"]["ACQUIRE"] == pytest.approx(0.5, abs=0.01)
    assert sm["final_phase"] == "PURSUIT"
    assert sm["events"] == {"TARGET_FOUND": 1, "CAPTURE_LOGGED": 2}
    assert sm["captures"] == 2
    assert sm["battery_v"]["start"] == 12.0 and sm["battery_v"]["min"] < 12.0
    # the summary goes to the UI as JSON: plain numbers
    assert type(sm["rate_hz"]) is float and type(sm["battery_v"]["end"]) is float
    assert type(sm["missing_seq"]) is int


def test_summary_counts_reconnect_not_as_loss(db_path):
    with Store(db_path) as s:
        mid = s.start_mission()
        for i in range(5):
            s.put_telemetry(tel(i, i * 0.1))
        for i in range(5):  # vehicle reconnected, seq starts from 0 again
            s.put_telemetry(tel(i, 1.0 + i * 0.1))
        s.end_mission()
        sm = s.mission_summary(mid)
    assert sm["reconnects"] == 1
    assert sm["missing_seq"] == 0


def test_summary_empty_and_unknown_mission(db_path):
    with Store(db_path) as s:
        mid = s.start_mission()
        s.end_mission()
        empty, unknown = s.mission_summary(mid), s.mission_summary(999)
    assert empty["telemetry_count"] == 0 and empty["events"] == {}
    assert unknown is None


# ---------- replay ----------

def fill_for_replay(s):
    mid = s.start_mission()
    for i in range(5):
        s.put_telemetry(tel(i, round(i * 0.1, 2)))
    s.put_event(evt(0, 0.25))
    # an event sent late after a reconnect: arrives last but has an early t
    s.put_event(evt(1, 0.05, "TARGET_LOST", "LOST"))
    s.end_mission()
    return mid


def test_replay_order_by_vehicle_time(db_path):
    with Store(db_path) as s:
        msgs, _ = s.replay(fill_for_replay(s))
    assert [m["t"] for m in msgs] == [0.0, 0.05, 0.1, 0.2, 0.25, 0.3, 0.4]
    assert msgs[1]["event"] == "TARGET_LOST"
    assert msgs[0] == tel(0, 0.0)   # same message that was put in


def test_replay_timing(db_path):
    with Store(db_path) as s:
        msgs, took = s.replay(fill_for_replay(s), speed=2.0)
    assert len(msgs) == 7
    assert 0.18 <= took <= 0.5    # 0.4 s of data at 2x speed = 0.2 s


def test_replay_max_gap(db_path):
    with Store(db_path) as s:
        mid = s.start_mission()
        s.put_telemetry(tel(0, 0.0))
        s.put_telemetry(tel(1, 60.0))  # 1 minute of silence
        s.end_mission()
        _, took = s.replay(mid, speed=1.0, max_gap=0.1)
    assert took < 0.5


def test_mission_exists(db_path):
    with Store(db_path) as s:
        mid = s.start_mission()
        assert (s.mission_exists(mid), s.mission_exists(mid + 1)) == (True, False)


# ---------- history.cpp (the answers the server gives for /missions and /ws/replay) ----------

def test_history_endpoints(db_path):
    with Store(db_path) as s:
        mid = fill_for_replay(s)
        assert s.get("/missions")[0] == 200
        assert s.get("/missions")[1][0]["id"] == mid
        status, body = s.get(f"/missions/{mid}")
        assert status == 200 and body["telemetry_count"] == 5
        assert s.get("/missions/999")[0] == 404
        assert s.get("/missions/abc")[0] == 404
        assert s.get("/other")[0] == 404


def test_history_replay_open_checks_key_and_mission(db_path):
    with Store(db_path) as s:
        mid = fill_for_replay(s)
        ok = s.replay_open(f"/ws/replay/{mid}?key=k&speed=2", "k")
        assert (ok["close_code"], ok["mission_id"], ok["speed"]) == (0, mid, 2.0)
        assert s.replay_open(f"/ws/replay/{mid}?key=wrong", "k")["close_code"] == 4003
        assert s.replay_open("/ws/replay/999?key=k", "k")["close_code"] == 4004
        assert s.replay_open(f"/ws/replay/{mid}?key=k&speed=fast", "k")["close_code"] == 4000
        assert s.replay_open(f"/ws/replay/{mid}?key=a%20b", "a b")["close_code"] == 0   # %-encoded key
