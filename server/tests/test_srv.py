# SRV-T1 ... SRV-T7 from the Server Module Documentation (section 6): the parts about validation and storage,
# with the C++ fake vehicle -> C++ validator -> C++ storage chain. The server parts are in test_srv_server.py.
# Build first:  cmake -S server -B server/build  and  cmake --build server/build
#
# Run all:          pytest -q server/tests
# Only SRV tests:   pytest -q server/tests/test_srv.py
# Full 10-minute load test (SRV-T3):  set SRV_T3_SECONDS=600 (PowerShell: $env:SRV_T3_SECONDS=600) then run

import asyncio
import os
import sqlite3
import time

import pytest

from server.tests.cpp_tools import CppValidator, MockProcess, Store, mock_flags
from server.tests.pipeline import Pipeline
from server.tests.test_storage import evt, tel
from server.tests.ws_server import WsServer


def run(coro):
    return asyncio.run(coro)


# Runs the C++ fake vehicle -> pipeline -> C++ storage for `seconds`, then ends the mission.
# Gives back (pipeline, mission summary, mission id).
async def record(db_path, seconds, mission="srv test", link_lost_s=3.0, **car_kw):
    store = Store(db_path)
    mid = store.start_mission(mission)
    pipe = Pipeline(store, link_lost_s=link_lost_s)
    srv = await WsServer().start()
    car = MockProcess(srv.url(), *mock_flags(**car_kw)).start()

    async def serve():
        while True:
            await pipe.run(await srv.accept(timeout=60))

    server_task = asyncio.create_task(serve())
    try:
        await asyncio.sleep(seconds)
    finally:
        server_task.cancel()
        car.stop()
        await srv.close()
    store.end_mission("DONE")
    summary = store.mission_summary(mid)
    store.cli.quit()
    return pipe, summary, mid


@pytest.fixture
def db_path(tmp_path):
    return str(tmp_path / "srv.db")


def rows(path, sql, *args):
    with sqlite3.connect(path) as c:
        return c.execute(sql, args).fetchall()


# =====================================================================
# SRV-T1 Validation: valid messages, then a missing field, unknown phase,
# conf = 1.7, tof out of range and a repeated seq. (The C++ Validator of part 1.)
# =====================================================================

def test_t1_valid_messages_accepted():
    with CppValidator() as v:
        for m in (tel(0, 0.0), evt(0, 0.1), {"type": "heartbeat", "source": "sim", "seq": 0, "t": 1.0},
                  {"type": "pong", "id": 1}, {"type": "ack", "cmd_id": 1, "ok": True}):
            r = v.check_vehicle(m)
            assert r["ok"], (m["type"], r["reason"], r["detail"])
        assert v.counts() == (5, {})


@pytest.mark.parametrize("change, reason", [
    ({"drop": "battery_v"}, "missing_field"),
    ({"phase": "FLYING"}, "unknown_value"),
    ({"phase": "PURSUIT", "visible": True, "err_x": 10.0, "w": 80.0, "conf": 1.7}, "out_of_range"),
    ({"tof": [2500, 800, None]}, "out_of_range"),
    ({"tof": [-1, 800, None]}, "out_of_range"),
    ({"pan_deg": 90.0}, "out_of_range"),
    ({"extra_field": 1}, "unknown_field"),
    ({"err_x": 5.0}, "inconsistent"),            # target value in PATROL must be null
    ({"seq": "abc"}, "wrong_type"),
])
def test_t1_bad_telemetry_rejected(change, reason):
    m = tel(0, 0.0)
    if "drop" in change:
        del m[change.pop("drop")]
    m.update(change)
    with CppValidator() as v:
        r = v.check_vehicle(m)
        assert not r["ok"] and r["reason"] == reason, r["detail"]
        assert v.counts()[1] == {reason: 1}


def test_t1_repeated_and_falling_seq_rejected():
    with CppValidator() as v:
        assert v.check_vehicle(tel(5, 0.0))["ok"]
        assert v.check_vehicle(tel(5, 0.03))["reason"] == "bad_seq"     # repeated
        assert v.check_vehicle(tel(4, 0.06))["reason"] == "bad_seq"     # falling
        assert v.check_vehicle(tel(6, 0.09))["ok"]                       # goes on normally
        assert v.check_vehicle(evt(0, 0.1))["ok"]                        # each type has its own counter


@pytest.mark.parametrize("raw", ["not json", "[1, 2]", "null", '{"type": "selfie"}', '{"no_type": 1}', "", "{"])
def test_t1_garbage_does_not_crash(raw):
    with CppValidator() as v:
        r = v.check_vehicle(raw)
    assert not r["ok"] and r["reason"] in ("bad_json", "unknown_type")


def test_t1_bad_messages_are_not_stored_and_server_keeps_going(db_path):
    pipe, summary, mid = run(record(db_path, 2.0, rate_hz=30, bad_seq_every=9, bad_phase_every=13,
                                    out_of_range_every=17))
    reasons = {r for _, r in pipe.rejected}
    assert reasons == {"bad_seq", "unknown_value", "out_of_range"}
    stored = rows(db_path, "SELECT COUNT(*) FROM telemetry WHERE mission_id=?", mid)[0][0]
    assert stored == len(pipe.of_type("telemetry"))               # only accepted ones are stored
    assert rows(db_path, "SELECT COUNT(*) FROM telemetry WHERE phase='FLYING'")[0][0] == 0
    assert len(pipe.of_type("telemetry")) > 40                     # kept receiving after bad messages


# Example messages from section 3 of the Server Module Documentation
DOC_EVENT = {"type": "event", "source": "sheriff", "seq": 9, "t": 20.60, "event": "CAPTURE_LOGGED", "phase": "NOTIFY"}
DOC_TELEMETRY = {"type": "telemetry", "source": "sheriff", "seq": 372, "t": 12.40, "phase": "PURSUIT",
                 "visible": True, "det_source": "YOLO", "err_x": -125, "ex_norm": -0.39, "w": 120, "conf": 0.93,
                 "target_dist_m": 1.15, "pan_deg": -12.5, "heading_err_deg": -12.5,
                 "vl_ref": 0.68, "vr_ref": 0.36, "vl": 0.66, "vr": 0.35, "motors_m4": [0.66, 0.65, 0.35, 0.36],
                 "tof": [1900, 1400, 1800], "battery_v": 11.4, "wd": 0, "capture_count_s": 0}
DOC_TUNE = {"cmd_id": 102, "type": "TUNE_PARAMS", "servo_pid": [1.2, 0, 0.1], "steer_pid": [3.2, 0, 0.2],
            "speed_pid": [1.5, 0.1, 0.05], "vmax": 1.5, "w_ref": 396}


def test_t1_document_examples():
    with CppValidator() as v:
        for m in (DOC_EVENT, {"type": "heartbeat", "source": "sheriff", "seq": 390, "t": 13.00},
                  {"type": "pong", "id": 7}, {"type": "ack", "cmd_id": 101, "ok": True},
                  {"type": "ack", "cmd_id": 102, "ok": False, "reason": "out_of_range"}):
            assert v.check_vehicle(m)["ok"], m
        for c in ({"cmd_id": 101, "type": "COMMAND", "action": "START_MISSION"},
                  {"cmd_id": 101, "type": "COMMAND", "action": "STOP"},
                  {"cmd_id": 103, "type": "SERVO_OVERRIDE", "servo_override_en": True, "servo_override_deg": 35.0}):
            assert v.check_command(c)["ok"], c
        # schemas.h rule: w_ref above the 640 px image width is rejected with out_of_range
        r = v.check_command({"cmd_id": 104, "type": "TUNE_PARAMS", "w_ref": 700})
        assert not r["ok"] and r["reason"] == "out_of_range"


@pytest.mark.xfail(strict=True, reason="DOCUMENT/SCHEMA MISMATCH: the examples in section 3 of the Server Module "
                   "Documentation still use vl_ref/vr_ref/vl/vr and vmax, but schemas.h now uses wheel_l/wheel_r "
                   "(-100..100) and has no vmax. Update the document; then this test passes and the xfail mark "
                   "must be removed.")
def test_t1_document_telemetry_example():
    with CppValidator() as v:
        r = v.check_vehicle(DOC_TELEMETRY)
        c = v.check_command(DOC_TUNE)
    assert r["ok"], r["detail"]
    assert c["ok"], c["detail"]


# =====================================================================
# SRV-T2 Loss: mock vehicle at 20-30 Hz skips known sequence numbers.
# =====================================================================

@pytest.mark.parametrize("rate", [20, 30])
def test_t2_known_skipped_seqs_are_counted(db_path, rate):
    skip = {10, 11, 12, 25}
    pipe, summary, mid = run(record(db_path, 2.5, rate_hz=rate, skip_seqs=skip))
    seqs = [m["seq"] for m in pipe.of_type("telemetry")]
    assert not skip & set(seqs)                          # the skipped ones never arrived
    assert summary["missing_seq"] == len(skip)
    expected = summary["telemetry_count"] + len(skip)
    assert summary["link_loss_rate"] == pytest.approx(len(skip) / expected, abs=1e-4)
    assert pipe.rejected == []                           # a gap is loss, not a bad message


def test_t2_random_loss_rate(db_path):
    pipe, summary, mid = run(record(db_path, 3.0, rate_hz=30, drop=0.1, seed=7))
    assert 0.03 < summary["link_loss_rate"] < 0.2


# =====================================================================
# SRV-T3 Load: 30 messages per second for 10 minutes (18,000).
# Storage part here; the UI/twin part is in test_srv_server.py.
# =====================================================================

def test_t3_storage_keeps_18000_messages(db_path):
    with Store(db_path) as s:
        mid = s.start_mission("load")
        start = time.monotonic()
        biggest_queue = 0
        # 10 minutes of data: each second's 30 messages arrive together, then a short pause.
        # The pause is ~1 ms instead of 1 s, so this is about 60x (or more) faster than the real stream.
        for sec in range(600):
            s.put_many("telemetry", [tel(sec * 30 + i, round((sec * 30 + i) / 30, 3)) for i in range(30)])
            if sec % 10 == 0:
                s.put_event(evt(sec // 10, sec, "PHASE_CHANGE", "PATROL", {"from": "PATROL", "to": "PATROL"}))
            biggest_queue = max(biggest_queue, s.stats()["tel_queue"])
            time.sleep(0.001)
        s.end_mission()
        took = time.monotonic() - start
        summary = s.mission_summary(mid)
    assert summary["telemetry_count"] == 18000
    assert summary["dropped_by_storage"] == 0
    assert summary["missing_seq"] == 0
    assert summary["events"] == {"PHASE_CHANGE": 60}
    assert took < 60, f"18,000 messages took {took:.1f} s, the real stream gives 600 s"
    assert biggest_queue < 5000                    # never close to dropping


def test_t3_realtime_stream(db_path):
    seconds = float(os.environ.get("SRV_T3_SECONDS", "10"))
    pipe, summary, mid = run(record(db_path, seconds, rate_hz=30, auto_start=True,
                                    scenario=[("PATROL", seconds * 2)]))
    n = len(pipe.of_type("telemetry"))
    assert pipe.rejected == []
    assert summary["telemetry_count"] == n          # every accepted message stored
    assert summary["dropped_by_storage"] == 0
    assert summary["missing_seq"] == 0
    assert n >= 25 * (seconds - 1)                  # about 30 Hz (Windows timers are coarse)


# =====================================================================
# SRV-T4 Link cut: silence the mock vehicle for 10 s with two events queued, then restore it.
# =====================================================================

def test_t4_link_cut_10s_two_events_queued(db_path):
    # silent from t=1.0 to t=11.0; the phase change at t=1.5 makes PHASE_CHANGE + TARGET_FOUND during it
    pipe, summary, mid = run(record(db_path, 12.5, rate_hz=30, auto_start=True,
                                    silence_after=1.0, silence_for=10.0,
                                    scenario=[("PATROL", 1.5), ("ACQUIRE", 30)]))

    # link monitor: LINK_LOST about 3 s after the last message, CONNECTED again after the silence
    statuses = [s for _, s in pipe.link_changes]
    assert statuses == ["LINK_LOST", "CONNECTED"]
    lost_at = pipe.link_changes[0][0]
    assert 3.8 <= lost_at <= 4.6                    # silence starts ~1.0 s after the first message + 3 s

    # the two queued events arrive once, in order, after the silence, and pass validation
    evs = [(e["event"], e["t"]) for e in pipe.of_type("event")]
    assert [name for name, _ in evs] == ["PHASE_CHANGE", "TARGET_FOUND"]
    assert all(1.0 <= t < 11.0 for _, t in evs)
    assert pipe.rejected == []

    # database: outage marked, nothing invented inside the gap, gap not counted as phase time
    assert summary["link_outages"] == 1
    assert 9.5 <= summary["link_outage_s"] <= 10.6
    inside = rows(db_path, "SELECT COUNT(*) FROM telemetry WHERE mission_id=? AND t > 1.05 AND t < 10.95", mid)
    assert inside[0][0] == 0
    assert sum(summary["phase_time_s"].values()) < 4.0
    stored = rows(db_path, "SELECT event FROM events WHERE mission_id=? ORDER BY t, id", mid)
    assert [r[0] for r in stored] == ["LINK_LOST", "PHASE_CHANGE", "TARGET_FOUND", "LINK_RESTORED"]


# =====================================================================
# SRV-T6 Replay: recorded simulation run back (storage part; "to the twin" is in test_srv_server.py).
# =====================================================================

FAST = [("PATROL", 0.2), ("ACQUIRE", 0.2), ("PURSUIT", 0.3), ("LOST", 0.2), ("ACQUIRE", 0.1),
        ("PURSUIT", 0.2), ("APPROACH", 0.2), ("ALIGN", 0.1), ("DOCUMENT", 0.2), ("NOTIFY", 0.2)]


def test_t6_summary_of_a_full_mission(db_path):
    pipe, summary, mid = run(record(db_path, 2.6, rate_hz=50, auto_start=True, scenario=FAST))
    assert summary["captures"] == 1
    assert summary["target_losses"] == 1                       # one LOST phase in the scenario
    assert summary["capture_time_s"] == pytest.approx(1.7, abs=0.15)        # start -> NOTIFY
    assert summary["pursuit_to_capture_s"] == pytest.approx(1.5, abs=0.15)  # TARGET_FOUND -> NOTIFY
    assert set(summary["phase_time_s"]) == {p for p, _ in FAST}
    assert summary["link_outages"] == 0


def is_link_message(m):
    # the same "link" message the server sends the UI (schemas.h: status, loss_rate 0..1, rtt_ms?)
    return (set(m) == {"type", "status", "loss_rate", "rtt_ms"} and m["status"] in ("CONNECTED", "LINK_LOST")
            and 0 <= m["loss_rate"] <= 1)


def test_t6_replay_gives_back_the_recorded_run(db_path):
    # short outage, so link marks are in the record
    pipe, summary, mid = run(record(db_path, 2.6, rate_hz=50, auto_start=True, scenario=FAST,
                                    silence_after=1.0, silence_for=1.2, link_lost_s=0.6))

    with Store(db_path) as s:
        out, _ = s.replay(mid, speed=None)
        _, took = s.replay(mid, speed=4.0)

    vehicle = [m for m in out if m["type"] != "link"]
    recorded = sorted(pipe.of_type("telemetry") + pipe.of_type("event"), key=lambda m: m["t"])
    key = lambda m: (m["t"], m["type"])                                              # noqa: E731
    assert sorted(vehicle, key=key) == sorted(recorded, key=key)
    ts = [m["t"] for m in out if "t" in m]
    assert ts == sorted(ts)                                    # in vehicle time order

    links = [m for m in out if m["type"] == "link"]
    assert [m["status"] for m in links] == ["LINK_LOST", "CONNECTED"]
    assert all(is_link_message(m) for m in links)              # the UI can read them as normal link messages

    with CppValidator() as v:                                  # replayed vehicle messages are still valid
        assert all(v.check_vehicle(m)["ok"] for m in vehicle)

    span = vehicle[-1]["t"] - vehicle[0]["t"]
    assert span / 4 * 0.7 <= took <= span / 4 + 0.6


# =====================================================================
# The server-side parts of SRV-T2 ... SRV-T6 are in test_srv_server.py (they run the real server).
# SRV-T7 is done by hand with the real vehicle.
# =====================================================================

@pytest.mark.skip(reason="SRV-T7 is done by hand with the real SHERIFF, Control and UI")
def test_t7_integration_manual():
    pass
