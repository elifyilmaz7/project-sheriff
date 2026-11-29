# Tests for server/vehicle_link.py (part 2): the vehicle side of the link, with its MockOnboard.
# Most tests call VehicleLink directly (no network). The last one connects it to the real server.py in memory.
#
# Only these tests:  pytest -q server/tests/test_vehicle_link.py

import asyncio
import json

import pytest

import server.vehicle_link as vl_mod
from server import server as srv_mod
from server.mock_sheriff import LinkClosed
from server.schemas import Phase
from server.tests.asgi_client import AsgiServer
from server.validator import Validator
from server.vehicle_link import MockOnboard, VehicleLink, _sanitize_tof


def run(coro):
    return asyncio.run(coro)


# A link with the standalone MockOnboard. boot_offset_s: the ESP32 was switched on this long
# before the Pi program started (its timestamp_ms is then that much ahead of the Pi's own clock).
def make_link(boot_offset_s=0.0):
    mock = MockOnboard()
    mock.t0 -= boot_offset_s
    link = VehicleLink(mock.get_ctrl, mock.get_ip, mock.get_hw, mock.handle_command)
    mock.link = link
    calls = []
    real = mock.handle_command

    def counting(cmd):
        calls.append(cmd.model_dump(mode="json"))
        return real(cmd)
    link.on_command = counting
    return mock, link, calls


# Records what the link sends back
class FakeWs:
    def __init__(self):
        self.sent = []

    async def send(self, text):
        self.sent.append(json.loads(text))


async def deliver(link, ws, msg):
    if link._send_lock is None:
        link._send_lock = asyncio.Lock()
    await link._handle_incoming(ws, json.dumps(msg))


# ---------- telemetry ----------

def test_telemetry_passes_the_server_validator():
    mock, link, _ = make_link()
    v = Validator()
    for phase in (Phase.PATROL, Phase.PURSUIT, Phase.LOST, Phase.PATROL):
        mock.phase = phase
        r = v.check_vehicle(link.build_telemetry())
        assert r.ok, (phase, r.reason, r.detail)
    assert v.rejected == {}


def test_tof_out_of_range_is_sent_as_null():
    assert _sanitize_tof([-1, 2500, 800]) == [None, None, 800]
    assert _sanitize_tof([100]) == [100, None, None]


# ---------- commands ----------

def test_ping_answered_with_pong():
    async def body():
        mock, link, _ = make_link()
        ws = FakeWs()
        await deliver(link, ws, {"type": "ping", "id": 7})
        return ws.sent
    assert run(body()) == [{"type": "pong", "id": 7}]


def test_bad_command_rejected_with_reason():
    async def body():
        mock, link, calls = make_link()
        ws = FakeWs()
        await deliver(link, ws, {"type": "TUNE_PARAMS", "cmd_id": 3, "vmax": 1.6})
        return ws.sent, calls
    sent, calls = run(body())
    assert sent == [{"type": "ack", "cmd_id": 3, "ok": False, "reason": "out_of_range"}]
    assert calls == []


def test_repeated_stop_runs_once_and_is_acked_every_time():
    # the server resends the same STOP every 250 ms until it gets an ack
    async def body():
        mock, link, calls = make_link()
        ws = FakeWs()
        stop = {"type": "COMMAND", "cmd_id": 5, "action": "STOP"}
        for _ in range(3):
            await deliver(link, ws, stop)
        return ws.sent, calls
    sent, calls = run(body())
    assert len(calls) == 1
    assert sent == [{"type": "ack", "cmd_id": 5, "ok": True, "reason": None}] * 3


@pytest.mark.xfail(strict=True, reason="VEHICLE_LINK.PY SAFETY ISSUE: _ack_cache only looks at cmd_id, so a new "
                   "command that reuses an old cmd_id (a restarted UI counts from 1 again) is not executed and "
                   "the old ack is sent back. Report to part 2; when fixed this test passes and the xfail "
                   "mark must be removed.")
def test_new_command_with_reused_cmd_id_is_executed():
    async def body():
        mock, link, calls = make_link()
        ws = FakeWs()
        await deliver(link, ws, {"type": "COMMAND", "cmd_id": 1, "action": "START_MISSION"})
        phase_after_start = mock.phase
        await deliver(link, ws, {"type": "COMMAND", "cmd_id": 1, "action": "STOP"})
        return phase_after_start, mock.phase, calls
    after_start, after_stop, calls = run(body())
    assert after_start == Phase.PURSUIT
    assert [c["action"] for c in calls] == ["START_MISSION", "STOP"]
    assert after_stop == Phase.PATROL                    # the vehicle really stopped


# ---------- time ----------

@pytest.mark.xfail(strict=True, reason="VEHICLE_LINK.PY CLOCK ISSUE: telemetry and heartbeat use the ESP32 "
                   "timestamp_ms, but push_event without t uses the Pi program's own clock. Replay order and "
                   "capture time are then wrong. Report to part 2; when fixed remove the xfail mark.")
def test_event_time_matches_telemetry_time():
    mock, link, _ = make_link(boot_offset_s=100.0)       # ESP32 on for 100 s before the Pi program
    tel_t = link.build_telemetry()["t"]
    link.push_event("TARGET_FOUND", "ACQUIRE")
    ev_t = link._event_buffer[-1]["t"]
    assert tel_t > 99
    assert abs(ev_t - tel_t) < 0.5, (tel_t, ev_t)


def test_events_are_buffered_while_offline():
    mock, link, _ = make_link()
    link.push_event("OBSTACLE_STOP", "PATROL")
    link.push_event("LOW_BATTERY", "PATROL")
    assert [e["event"] for e in link._event_buffer] == ["OBSTACLE_STOP", "LOW_BATTERY"]
    assert [e["seq"] for e in link._event_buffer] == [0, 1]


# ---------- end to end with the real server.py ----------

def _connection_closed():
    try:
        return vl_mod.ConnectionClosed(None, None)
    except TypeError:
        return vl_mod.ConnectionClosed(1006, "closed")


# Stands in for websockets.connect(url): the same connection, but to the in-memory server
class _AsgiClient:
    def __init__(self, srv, url):
        self.srv = srv
        self.path = "/" + url.split("://", 1)[1].split("/", 1)[1]
        self.ws = None

    async def __aenter__(self):
        self.ws = await self.srv.ws(self.path)
        return self

    async def __aexit__(self, *exc):
        await self.ws.close()

    async def send(self, text):
        try:
            await self.ws.send(text)
        except LinkClosed:
            raise _connection_closed()

    def __aiter__(self):
        return self

    async def __anext__(self):
        try:
            return await self.ws.recv()
        except LinkClosed:
            raise StopAsyncIteration


def test_vehicle_link_with_real_server(tmp_path, monkeypatch):
    monkeypatch.setenv("SHERIFF_DB", str(tmp_path / "vl.db"))

    async def body():
        async with AsgiServer(srv_mod.app) as srv:
            monkeypatch.setattr(vl_mod.websockets, "connect", lambda url, **kw: _AsgiClient(srv, url))
            mock, link, _ = make_link()
            task = asyncio.create_task(link.run())
            try:
                for _ in range(100):
                    if link.connected:
                        break
                    await asyncio.sleep(0.02)
                ui = await srv.ws(f"/ws/ui?key={srv_mod.ACCESS_KEY}")
                await ui.send_json({"type": "COMMAND", "cmd_id": 1, "action": "START_MISSION"})
                first = await ui.read_for(1.0)

                # the link drops; two events happen while it is down
                vehicle = [s for s in srv.sockets if s.url.startswith("/ws/vehicle")][0]
                await vehicle.close()
                await asyncio.sleep(0.1)
                link.push_event("OBSTACLE_STOP", "PURSUIT")
                link.push_event("LOW_BATTERY", "PURSUIT")
                second = await ui.read_for(2.5)              # back-off before reconnecting is 1 s
                _, status = await srv.get("/status")
                return first, second, status, link.stats
            finally:
                link.stop()
                task.cancel()
                await asyncio.gather(task, return_exceptions=True)

    first, second, status, stats = run(body())
    acks = [m for m in first if m["type"] == "ack"]
    assert acks == [{"type": "ack", "cmd_id": 1, "ok": True, "reason": None}]
    assert len([m for m in first if m["type"] == "telemetry"]) >= 20      # about 30 Hz
    assert [m["event"] for m in second if m["type"] == "event"] == ["OBSTACLE_STOP", "LOW_BATTERY"]
    assert stats["reconnects"] == 1
    assert status["validator"]["rejected"] == {}
