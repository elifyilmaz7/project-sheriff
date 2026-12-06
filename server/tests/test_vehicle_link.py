# Tests for the vehicle side of the link (part 2, vehicle_link.cpp), run through the C++ program
# sheriff_vehicle: VehicleLink with its simulated onboard side (MockOnboard).
# Most tests use it offline (no network, commands typed on its stdin). The last ones connect it to a
# test WebSocket server or to the real sheriff_server.
# vehicle_link.cpp uses POSIX sockets, so sheriff_vehicle is built on Linux / Raspberry Pi / macOS only.
#
# Only these tests:  pytest -q server/tests/test_vehicle_link.py

import asyncio
import sys

import pytest

from server.tests.cpp_tools import CppValidator, ServerProcess, TcpCutter, VehicleProcess
from server.tests.ws_server import WsServer, connect

pytestmark = pytest.mark.skipif(sys.platform == "win32",
                                reason="vehicle_link.cpp uses POSIX sockets (Linux / Raspberry Pi only)")

PHASES = ("PATROL", "PURSUIT", "LOST", "PATROL")


def run(coro):
    return asyncio.run(coro)


@pytest.fixture
def vehicle():
    started = []

    def make(*args, **kw):
        v = VehicleProcess(*args, **kw)
        started.append(v)
        return v
    yield make
    for v in started:
        v.stop()


# ---------- telemetry ----------

def test_telemetry_passes_the_server_validator(vehicle):
    car = vehicle()
    with CppValidator() as v:
        for phase in PHASES:
            car.call("set", phase=phase)
            r = v.check_vehicle(car.telemetry())
            assert r["ok"], (phase, r["reason"], r["detail"])
        assert v.counts()[1] == {}


def test_tof_out_of_range_is_sent_as_null(vehicle):
    car = vehicle()
    car.call("set", tof=[-1, 2500, 800])
    assert car.telemetry()["tof"] == [None, None, 800]
    car.call("set", tof=[100])
    assert car.telemetry()["tof"] == [100, None, None]


# ---------- commands ----------

def test_ping_answered_with_pong(vehicle):
    replies, calls = vehicle().deliver({"type": "ping", "id": 7})
    assert replies == [{"type": "pong", "id": 7}]
    assert calls == []


def test_bad_command_rejected_with_reason(vehicle):
    replies, calls = vehicle().deliver({"type": "TUNE_PARAMS", "cmd_id": 3, "w_ref": 700.0})   # above 640
    assert replies == [{"type": "ack", "cmd_id": 3, "ok": False, "reason": "out_of_range"}]
    assert calls == []


def test_repeated_stop_runs_once_and_is_acked_every_time(vehicle):
    # the server resends the same STOP every 250 ms until it gets an ack
    car = vehicle()
    stop = {"type": "COMMAND", "cmd_id": 5, "action": "STOP"}
    sent, calls = [], []
    for _ in range(3):
        r, c = car.deliver(stop)
        sent += r
        calls += c
    assert len(calls) == 1
    assert sent == [{"type": "ack", "cmd_id": 5, "ok": True, "reason": None}] * 3


def test_new_command_with_reused_cmd_id_is_executed(vehicle):
    car = vehicle()
    _, c1 = car.deliver({"type": "COMMAND", "cmd_id": 1, "action": "START_MISSION"})
    after_start = car.call("state")["phase"]
    _, c2 = car.deliver({"type": "COMMAND", "cmd_id": 1, "action": "STOP"})
    assert after_start == "PURSUIT"
    assert [c["action"] for c in c1 + c2] == ["START_MISSION", "STOP"]
    assert car.call("state")["phase"] == "PATROL"             # the vehicle really stopped


# ---------- time and offline events (seen by a test server) ----------

def test_event_time_matches_telemetry_time(vehicle):
    async def body():
        srv = await WsServer().start()
        # the ESP32 was on for 100 s before the Pi program started
        car = vehicle("--boot-offset", 100, url=srv.url("/ws/vehicle"), key="k")
        try:
            conn = await srv.accept()
            await asyncio.to_thread(car.push_event, "TARGET_FOUND", "ACQUIRE")
            return await conn.read_for(0.5)
        finally:
            await asyncio.to_thread(car.stop)
            await srv.close()
    msgs = run(body())
    tel = [m for m in msgs if m["type"] == "telemetry"]
    ev = [m for m in msgs if m["type"] == "event"][0]
    assert tel[0]["t"] > 99
    nearest = min(abs(m["t"] - ev["t"]) for m in tel)
    assert nearest < 0.5, (ev["t"], [m["t"] for m in tel][:5])


def test_events_are_buffered_while_offline(vehicle):
    async def body():
        srv = WsServer()
        port = (await srv.start()).port
        await srv.close()                                 # nothing listens on the port now
        car = vehicle(url=f"ws://127.0.0.1:{port}/ws/vehicle", key="k")
        await asyncio.sleep(0.3)
        await asyncio.to_thread(car.push_event, "OBSTACLE_STOP", "PATROL")
        await asyncio.to_thread(car.push_event, "LOW_BATTERY", "PATROL")
        srv = await WsServer().start(port)                # the server comes back on the same port
        try:
            conn = await srv.accept(timeout=6)            # back-off is 1 s, 2 s, ...
            return await conn.read_for(0.5)
        finally:
            await asyncio.to_thread(car.stop)
            await srv.close()
    events = [m for m in run(body()) if m["type"] == "event"]
    assert [e["event"] for e in events] == ["OBSTACLE_STOP", "LOW_BATTERY"]
    assert [e["seq"] for e in events] == [0, 1]


# ---------- end to end with the real sheriff_server ----------

def test_vehicle_link_with_real_server(vehicle, tmp_path):
    srv = ServerProcess(tmp_path / "vl.db").start()

    async def body():
        cutter = await TcpCutter(srv.port).start()        # stands for the Wi-Fi between car and ground
        car = vehicle(url=f"ws://127.0.0.1:{cutter.port}/ws/vehicle", key=ServerProcess.KEY)
        try:
            for _ in range(100):
                if (await srv.get("/health"))[1]["vehicle"]:
                    break
                await asyncio.sleep(0.02)
            ui = await connect(srv.url("/ws/ui"))
            await ui.send_json({"type": "COMMAND", "cmd_id": 1, "action": "START_MISSION"})
            first = await ui.read_for(1.0)

            # the link drops; two events happen while it is down
            cutter.cut()
            await asyncio.sleep(0.1)
            await asyncio.to_thread(car.push_event, "OBSTACLE_STOP", "PURSUIT")
            await asyncio.to_thread(car.push_event, "LOW_BATTERY", "PURSUIT")
            second = await ui.read_for(2.5)               # back-off before reconnecting is 1 s
            _, status = await srv.get("/status")
            stats = await asyncio.to_thread(car.call, "stats")
            await ui.close()
            return first, second, status, stats
        finally:
            await asyncio.to_thread(car.stop)
            await cutter.close()

    try:
        first, second, status, stats = run(body())
    finally:
        srv.stop()
    acks = [m for m in first if m["type"] == "ack"]
    assert acks == [{"type": "ack", "cmd_id": 1, "ok": True, "reason": None}]
    assert len([m for m in first if m["type"] == "telemetry"]) >= 20      # about 30 Hz
    # TARGET_FOUND comes from START_MISSION; the two events of the outage arrive after the reconnect
    assert [m["event"] for m in second if m["type"] == "event"] == ["OBSTACLE_STOP", "LOW_BATTERY"]
    assert stats["reconnects"] == 1
    assert status["validator"]["rejected"] == {}
