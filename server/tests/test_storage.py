# Tests for server/storage.py
# Run from the repository root:  pytest -q server/tests

import asyncio
import json
import sqlite3
import time

import pytest

from server.schemas import Event, Telemetry
from server.storage import Storage


# Runs an async test body (no pytest-asyncio needed for these tests)
def run(coro):
    return asyncio.run(coro)


# A valid telemetry message; change fields with keyword arguments
def tel(seq, t, phase="PATROL", **kw):
    m = {"type": "telemetry", "source": "sim", "seq": seq, "t": t, "phase": phase,
         "visible": False, "pan_deg": 0.0, "vl_ref": 0.5, "vr_ref": 0.5, "vl": 0.5, "vr": 0.5,
         "motors_m4": [0.5, 0.5, 0.5, 0.5], "tof": [None, 800, None], "battery_v": 12.0,
         "wd": 0, "capture_count_s": 0}
    m.update(kw)
    return m


# A valid event message
def evt(seq, t, name="TARGET_FOUND", phase="ACQUIRE", data=None):
    return {"type": "event", "source": "sim", "seq": seq, "t": t, "event": name, "phase": phase, "data": data}


@pytest.fixture
def db_path(tmp_path):
    return str(tmp_path / "test.db")


# Opens a Storage, runs the test body with it, always closes it
async def with_storage(path, body, **kw):
    s = Storage(path, **kw)
    await s.start()
    try:
        return await body(s)
    finally:
        if s.db is not None:
            await s.stop()


def count(path, table, where="1=1"):
    with sqlite3.connect(path) as c:
        return c.execute(f"SELECT COUNT(*) FROM {table} WHERE {where}").fetchone()[0]


# ---------- missions ----------

def test_mission_start_and_end(db_path):
    async def body(s):
        mid = await s.start_mission("deneme")
        missions = await s.list_missions()
        assert missions[0]["id"] == mid and missions[0]["status"] == "RUNNING"
        await s.end_mission("DONE")
        m = (await s.list_missions())[0]
        assert m["status"] == "DONE" and m["ended_at"] >= m["started_at"]
        assert s.mission_id is None
    run(with_storage(db_path, body))


def test_second_start_while_running_fails(db_path):
    async def body(s):
        await s.start_mission()
        with pytest.raises(RuntimeError):
            await s.start_mission()
    run(with_storage(db_path, body))


def test_list_missions_newest_first(db_path):
    async def body(s):
        for i in range(3):
            await s.start_mission(f"m{i}")
            await s.end_mission()
        names = [m["name"] for m in await s.list_missions()]
        assert names == ["m2", "m1", "m0"]
    run(with_storage(db_path, body))


def test_running_mission_marked_interrupted_after_crash(db_path):
    # simulate a crash: mission started, database closed without end_mission
    async def crash():
        s = Storage(db_path)
        await s.start()
        await s.start_mission("crash")
        s._closing = True
        await s._task
        await s.db.close()
    run(crash())

    async def body(s):
        assert (await s.list_missions())[0]["status"] == "INTERRUPTED"
    run(with_storage(db_path, body))


# ---------- writing ----------

def test_messages_are_written_and_payload_kept(db_path):
    async def body(s):
        mid = await s.start_mission()
        s.put_telemetry(tel(0, 0.0))
        s.put_event(evt(0, 0.01, data={"err_x": 12.0}))
        await s.end_mission()
        return mid
    mid = run(with_storage(db_path, body))
    assert count(db_path, "telemetry", f"mission_id={mid}") == 1
    with sqlite3.connect(db_path) as c:
        name, payload = c.execute("SELECT event, payload FROM events").fetchone()
    assert name == "TARGET_FOUND"
    assert json.loads(payload)["data"] == {"err_x": 12.0}


def test_accepts_pydantic_models(db_path):
    # the server will pass the objects from validator.py directly
    async def body(s):
        await s.start_mission()
        s.put_telemetry(Telemetry.model_validate(tel(0, 0.0)))
        s.put_event(Event.model_validate(evt(0, 0.0)))
        await s.end_mission()
    run(with_storage(db_path, body))
    with sqlite3.connect(db_path) as c:
        phase, payload = c.execute("SELECT phase, payload FROM telemetry").fetchone()
    assert phase == "PATROL" and json.loads(payload)["tof"] == [None, 800, None]


def test_writer_writes_in_background(db_path):
    async def body(s):
        await s.start_mission()
        s.put_telemetry(tel(0, 0.0))
        await asyncio.sleep(0.3)  # no flush, the writer task must do it
        assert not s.tel_q
    run(with_storage(db_path, body, flush_s=0.05))
    assert count(db_path, "telemetry") == 1


def test_overload_drops_oldest_telemetry_never_events(db_path):
    async def body(s):
        mid = await s.start_mission()
        # no await inside the loop, so the writer cannot run: the queue overflows
        for i in range(1000):
            s.put_telemetry(tel(i, i * 0.03))
            if i % 20 == 0:
                s.put_event(evt(i // 20, i * 0.03))
        assert s.dropped_tel == 900
        await s.end_mission()
        return mid
    mid = run(with_storage(db_path, body, tel_max=100))
    with sqlite3.connect(db_path) as c:
        seqs = [r[0] for r in c.execute("SELECT seq FROM telemetry ORDER BY seq")]
        dropped = c.execute("SELECT dropped_tel FROM missions WHERE id=?", (mid,)).fetchone()[0]
    assert seqs == list(range(900, 1000))   # the newest 100 are kept
    assert count(db_path, "events") == 50   # every event is kept
    assert dropped == 900


def test_stop_writes_everything_left(db_path):
    async def body():
        s = Storage(db_path, flush_s=10)  # writer would wait 10 s, so stop() has to flush
        await s.start()
        await s.start_mission()
        for i in range(50):
            s.put_telemetry(tel(i, i * 0.03))
        s.put_event(evt(0, 0.5))
        await s.stop()
    run(body())
    assert count(db_path, "telemetry") == 50
    assert count(db_path, "events") == 1
    with sqlite3.connect(db_path) as c:
        assert c.execute("SELECT status FROM missions").fetchone()[0] == "INTERRUPTED"


def test_without_mission_telemetry_ignored_events_kept(db_path):
    async def body(s):
        s.put_telemetry(tel(0, 0.0))
        s.put_event(evt(0, 0.0, name="LOW_BATTERY", phase="PATROL"))
        await s.flush()
        assert s.ignored_tel == 1
    run(with_storage(db_path, body))
    assert count(db_path, "telemetry") == 0
    assert count(db_path, "events", "mission_id IS NULL") == 1


def test_events_not_lost_when_write_fails(db_path):
    async def body(s):
        await s.start_mission()
        s.put_event(evt(0, 0.0))
        real = s.db.executemany

        async def broken(*a, **k):
            raise sqlite3.OperationalError("disk I/O error")
        s.db.executemany = broken
        with pytest.raises(sqlite3.OperationalError):
            await s._write_batch(limit=None)
        assert len(s.evt_q) == 1            # put back in the queue
        s.db.executemany = real
        await s.flush()
    run(with_storage(db_path, body))
    assert count(db_path, "events") == 1


# ---------- summary ----------

def test_summary(db_path):
    async def body(s):
        mid = await s.start_mission("ozet")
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
        await s.end_mission()
        return await s.mission_summary(mid)
    sm = run(with_storage(db_path, body))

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
    # the summary goes to the UI as JSON: only plain Python types, no numpy
    assert json.loads(json.dumps(sm)) == sm
    assert type(sm["rate_hz"]) is float and type(sm["battery_v"]["end"]) is float


def test_summary_counts_reconnect_not_as_loss(db_path):
    async def body(s):
        mid = await s.start_mission()
        for i in range(5):
            s.put_telemetry(tel(i, i * 0.1))
        for i in range(5):  # vehicle reconnected, seq starts from 0 again
            s.put_telemetry(tel(i, 1.0 + i * 0.1))
        await s.end_mission()
        return await s.mission_summary(mid)
    sm = run(with_storage(db_path, body))
    assert sm["reconnects"] == 1
    assert sm["missing_seq"] == 0


def test_summary_empty_and_unknown_mission(db_path):
    async def body(s):
        mid = await s.start_mission()
        await s.end_mission()
        return await s.mission_summary(mid), await s.mission_summary(999)
    empty, unknown = run(with_storage(db_path, body))
    assert empty["telemetry_count"] == 0 and empty["events"] == {}
    assert unknown is None


# ---------- replay ----------

async def fill_for_replay(s):
    mid = await s.start_mission()
    for i in range(5):
        s.put_telemetry(tel(i, round(i * 0.1, 2)))
    s.put_event(evt(0, 0.25))
    # an event sent late after a reconnect: arrives last but has an early t
    s.put_event(evt(1, 0.05, "TARGET_LOST", "LOST"))
    await s.end_mission()
    return mid


def test_replay_order_by_vehicle_time(db_path):
    async def body(s):
        mid = await fill_for_replay(s)
        return [m async for m in s.replay(mid, speed=None)]
    msgs = run(with_storage(db_path, body))
    assert [m["t"] for m in msgs] == [0.0, 0.05, 0.1, 0.2, 0.25, 0.3, 0.4]
    assert msgs[1]["event"] == "TARGET_LOST"
    assert msgs[0] == tel(0, 0.0)   # same message that was put in


def test_replay_timing(db_path):
    async def body(s):
        mid = await fill_for_replay(s)
        start = time.monotonic()
        n = len([m async for m in s.replay(mid, speed=2.0)])
        return n, time.monotonic() - start
    n, took = run(with_storage(db_path, body))
    assert n == 7
    assert 0.18 <= took <= 0.5    # 0.4 s of data at 2x speed = 0.2 s


def test_replay_max_gap(db_path):
    async def body(s):
        mid = await s.start_mission()
        s.put_telemetry(tel(0, 0.0))
        s.put_telemetry(tel(1, 60.0))  # 1 minute of silence
        await s.end_mission()
        start = time.monotonic()
        [m async for m in s.replay(mid, speed=1.0, max_gap=0.1)]
        return time.monotonic() - start
    assert run(with_storage(db_path, body)) < 0.5


def test_mission_exists(db_path):
    async def body(s):
        mid = await s.start_mission()
        return await s.mission_exists(mid), await s.mission_exists(mid + 1)
    assert run(with_storage(db_path, body)) == (True, False)
