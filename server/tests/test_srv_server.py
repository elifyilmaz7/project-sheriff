# SRV-T2 ... SRV-T6: the parts that need the real server.py.
# The real FastAPI app runs in memory (tests/asgi_client.py): no port, no network, same code as with uvicorn.
# The fake vehicle (mock_sheriff.py) connects to /ws/vehicle, test UI / twin clients connect to /ws/ui.
#
# Only these tests:  pytest -q server/tests/test_srv_server.py
# Full 10-minute load test (SRV-T3):  $env:SRV_T3_SECONDS=600  then run

import asyncio
import json
import logging
import os

import pytest

from server.tests.asgi_client import AsgiServer, Rejected
from server.mock_sheriff import Faults, LinkClosed, MockSheriff
from server import server as srv_mod

KEY = srv_mod.ACCESS_KEY
UI_URL = f"/ws/ui?key={KEY}"
VEHICLE_URL = f"/ws/vehicle?key={KEY}"

FAST = [("PATROL", 0.2), ("ACQUIRE", 0.2), ("PURSUIT", 0.3), ("LOST", 0.2), ("ACQUIRE", 0.1),
        ("PURSUIT", 0.2), ("APPROACH", 0.2), ("ALIGN", 0.1), ("DOCUMENT", 0.2), ("NOTIFY", 0.2)]


def run(coro):
    return asyncio.run(coro)


@pytest.fixture(autouse=True)
def fresh_db(tmp_path, monkeypatch):
    monkeypatch.setenv("SHERIFF_DB", str(tmp_path / "server.db"))


# Keeps reading a UI / twin socket in the background and remembers (arrival time, message)
class Recorder:
    def __init__(self, ws):
        self.ws = ws
        self.msgs = []
        self.task = asyncio.create_task(self._run())

    async def _run(self):
        loop = asyncio.get_running_loop()
        try:
            while True:
                raw = await self.ws.recv()
                self.msgs.append((loop.time(), json.loads(raw)))
        except LinkClosed:
            pass

    def of(self, typ, after=0.0, **match):
        return [(t, m) for t, m in self.msgs
                if t >= after and m["type"] == typ and all(m.get(k) == v for k, v in match.items())]

    # Waits until a matching message has arrived; gives (arrival time, message)
    async def wait(self, typ, timeout=3.0, after=0.0, **match):
        loop = asyncio.get_running_loop()
        end = loop.time() + timeout
        while loop.time() < end:
            found = self.of(typ, after, **match)
            if found:
                return found[0]
            await asyncio.sleep(0.01)
        raise AssertionError(f"no {typ} {match} within {timeout} s")


def now():
    return asyncio.get_running_loop().time()


# Starts the server, `n_ui` UI clients (recorded) and optionally the fake vehicle, then runs the test body
async def session(body, n_ui=1, vehicle=True, **car_kw):
    async with AsgiServer(srv_mod.app) as srv:
        uis = [Recorder(await srv.ws(UI_URL)) for _ in range(n_ui)]
        if not vehicle:
            return await body(srv, uis, None)
        car_kw.setdefault("seed", 1)
        car = MockSheriff(url=VEHICLE_URL, connector=srv.ws, **car_kw)
        async with car:
            await car.connected.wait()
            return await body(srv, uis, car)


async def command(ui, cmd_id, action=None, **fields):
    msg = {"type": "COMMAND", "cmd_id": cmd_id, "action": action} if action else {"cmd_id": cmd_id, **fields}
    await ui.ws.send_json(msg)
    return now()


# =====================================================================
# SRV-T2 Loss: known skipped seq numbers show up in the server's loss rate
# =====================================================================

def test_t2_server_loss_rate_to_ui_and_status():
    skip = {10, 11, 12}

    async def body(srv, uis, car):
        await asyncio.sleep(2.6)
        _, status = await srv.get("/status")
        sent = car.stats["sent_telemetry"] + car.stats["sent_event"] + car.stats["sent_heartbeat"]
        return status, sent, uis[0].of("link")
    status, sent, links = run(session(body, rate_hz=30, faults=Faults(skip_seqs=skip)))
    assert status["link"]["loss_rate"] == pytest.approx(len(skip) / (sent + len(skip)), abs=0.005)
    assert status["validator"]["rejected"] == {}
    # the periodic link message to the UI carries the same loss rate
    assert links[-1][1]["status"] == "CONNECTED" and links[-1][1]["loss_rate"] > 0


# =====================================================================
# SRV-T3 Load: 30 messages per second with UI and twin connected
# =====================================================================

def test_t3_ui_and_twin_get_every_message_at_30hz():
    seconds = float(os.environ.get("SRV_T3_SECONDS", "10"))

    async def body(srv, uis, car):
        await command(uis[0], 1, "START_MISSION")
        await asyncio.sleep(seconds)
        _, status = await srv.get("/status")
        _, missions = await srv.get("/missions")
        return car.stats["sent_telemetry"], [len(u.of("telemetry")) for u in uis], status, missions[0]
    sent, got, status, mission = run(session(body, n_ui=2, rate_hz=30, scenario=[("PATROL", 9999)]))
    ui, twin = got
    assert sent >= 25 * seconds                          # about 30 Hz (Windows timers are coarse)
    assert sent - 3 <= ui <= sent and sent - 3 <= twin <= sent   # every message reaches both clients
    assert status["validator"]["rejected"] == {}
    assert status["storage"]["dropped_tel"] == 0
    assert mission["status"] == "RUNNING" and mission["telemetry_count"] >= sent - 40


def test_t3_10hz_mode_events_never_throttled(monkeypatch):
    monkeypatch.setattr(srv_mod, "UI_THROTTLE_EVERY", 3)  # 30 Hz -> 10 Hz for weak Wi-Fi

    async def body(srv, uis, car):
        await command(uis[0], 1, "START_MISSION")
        await asyncio.sleep(2.6)
        return car.stats["sent_telemetry"], car.stats["sent_event"], uis[0]
    sent_tel, sent_evt, ui = run(session(body, rate_hz=30, scenario=FAST))
    assert sent_tel // 3 - 2 <= len(ui.of("telemetry")) <= sent_tel // 3 + 2
    assert len(ui.of("event")) == sent_evt > 5           # every event still arrives


# =====================================================================
# SRV-T4 Link cut: silence the vehicle for 10 s with two events queued, then restore it
# =====================================================================

def test_t4_ui_sees_link_lost_and_recovery():
    async def body(srv, uis, car):
        ui = uis[0]
        start = now() - car.t()                          # wall time of vehicle t = 0
        await command(ui, 1, "START_MISSION")
        await asyncio.sleep(12.5)
        _, missions = await srv.get("/missions")
        _, summary = await srv.get(f"/missions/{missions[0]['id']}")
        return ui, start, summary
    # silent from vehicle t=1.0 to t=11.0; the mission reaches ACQUIRE at ~1.6 s, inside the silence
    faults = Faults(silence_after=1.0, silence_for=10.0)
    ui, start, summary = run(session(body, rate_hz=30, faults=faults, scenario=[("PATROL", 1.5), ("ACQUIRE", 60)]))

    silence_start, silence_end = start + 1.0, start + 11.0
    # (the UI also gets LINK_LOST when it connects before the vehicle and when the test ends: not counted)
    lost = [(t, m) for t, m in ui.of("link", status="LINK_LOST") if silence_start <= t <= silence_end]
    assert len(lost) == 1
    delay = lost[0][0] - silence_start
    # document 4.3: "no heartbeat or telemetry for 3 s: every screen shows LINK_LOST".
    # server.py checks once per second (LINK_CHECK_INTERVAL_S), so it can take up to ~4 s.
    assert 3.0 <= delay <= 3.0 + srv_mod.LINK_CHECK_INTERVAL_S + 0.3, delay

    # the two events made during the silence arrive after it, once each, in order
    evs = ui.of("event")
    assert [m["event"] for _, m in evs] == ["PHASE_CHANGE", "TARGET_FOUND"]
    assert all(t >= silence_end - 0.1 for t, _ in evs)
    # CONNECTED again within about a second of the vehicle coming back
    back = ui.of("link", after=silence_end, status="CONNECTED")
    assert back and back[0][0] - silence_end <= srv_mod.LINK_CHECK_INTERVAL_S + 0.3

    # database: one outage of about 10 s, nothing invented inside it
    assert summary["link_outages"] == 1
    assert 9.5 <= summary["link_outage_s"] <= 10.6
    assert summary["events"] == {"PHASE_CHANGE": 1, "TARGET_FOUND": 1}


def test_t4_vehicle_disconnect_shows_link_lost_at_once():
    async def body(srv, uis, car):
        start = now() - car.t()
        t, _ = await uis[0].wait("link", timeout=3, after=start + 0.9, status="LINK_LOST")
        return t - (start + 1.0)
    delay = run(session(body, rate_hz=30, faults=Faults(disconnect_at=[1.0], reconnect_delay=0.5)))
    assert delay < 0.3


# =====================================================================
# SRV-T5 Commands: all four command types from a UI client
# =====================================================================

def test_t5_access_key_required():
    async def body(srv, uis, car):
        codes = []
        for url in ("/ws/ui?key=wrong", "/ws/ui", "/ws/vehicle?key=wrong", "/ws/vehicle"):
            try:
                await srv.ws(url)
                codes.append(None)
            except Rejected as e:
                codes.append(e.code)
        return codes
    assert run(session(body, n_ui=0, vehicle=False)) == [4003, 4003, 4003, 4003]


def test_t5_all_four_commands(caplog):
    caplog.set_level(logging.INFO, logger="sheriff-server")

    async def body(srv, uis, car):
        ui = uis[0]
        times = {}

        async def acked(cmd_id, sent_at):
            t, ack = await ui.wait("ack", timeout=2, cmd_id=cmd_id)
            times[cmd_id] = t - sent_at
            return ack

        a1 = await acked(1, await command(ui, 1, "START_MISSION"))
        a2 = await acked(2, await command(ui, 2, type="TUNE_PARAMS", vmax=1.0, steer_pid=[3.0, 0.0, 0.2]))
        a3 = await acked(3, await command(ui, 3, type="SERVO_OVERRIDE", servo_override_en=True,
                                          servo_override_deg=35.0))
        await asyncio.sleep(0.2)
        pan = ui.of("telemetry")[-1][1]["pan_deg"]
        _, running = await srv.get("/missions")
        a4 = await acked(4, await command(ui, 4, "STOP"))
        await asyncio.sleep(0.1)
        _, stopped = await srv.get("/missions")
        return [a1, a2, a3, a4], times, pan, car, running[0], stopped[0]
    acks, times, pan, car, running, stopped = run(session(body, rate_hz=30, scenario=[("PATROL", 9999)]))

    assert all(a["ok"] for a in acks)
    assert all(t < 1.0 for t in times.values()), times     # ack within 1.0 s
    assert car.params["vmax"] == 1.0 and car.params["steer_pid"] == [3.0, 0.0, 0.2]
    assert pan == 35.0                                       # camera locked to the manual angle
    assert running["status"] == "RUNNING"                    # mission record starts on START ack
    assert stopped["status"] == "STOPPED" and car.running is False
    logged = [r.getMessage() for r in caplog.records if r.getMessage().startswith("Command sent")]
    assert len(logged) == 4                                  # every command is logged


def test_t5_bad_command_rejected_and_not_forwarded():
    async def body(srv, uis, car):
        ui = uis[0]
        await command(ui, 7, type="TUNE_PARAMS", vmax=1.6)                  # above 1.5 m/s
        await command(ui, 8, type="SERVO_OVERRIDE", servo_override_en=True, servo_override_deg=80.0)
        await ui.ws.send("not json")                                         # no cmd_id: no ack, no crash
        await command(ui, 9, "STOP")                                         # still works afterwards
        await ui.wait("ack", cmd_id=9)
        return {m["cmd_id"]: m for _, m in ui.of("ack")}, [c.get("cmd_id") for c in car.commands]
    acks, forwarded = run(session(body, rate_hz=30))
    assert acks[7] == {"type": "ack", "cmd_id": 7, "ok": False, "reason": "out_of_range"}
    assert acks[8]["ok"] is False and acks[8]["reason"] == "out_of_range"
    assert acks[9]["ok"] is True
    assert forwarded == [9]


def test_t5_stop_repeated_every_250ms_until_acked():
    async def body(srv, uis, car):
        ui = uis[0]
        sent_at = await command(ui, 5, "STOP")
        await asyncio.sleep(1.2)
        times = [c["t"] for c in car.commands if c.get("action") == "STOP"]
        timeout_ack = ui.of("ack", cmd_id=5)
        return times, timeout_ack, sent_at
    times, timeout_ack, sent_at = run(session(body, rate_hz=30, faults=Faults(no_ack={"STOP"})))
    assert len(times) >= 4                                   # 0, 0.25, 0.5, 0.75, 1.0 s ...
    gaps = [b - a for a, b in zip(times, times[1:])]
    assert all(0.2 <= g <= 0.35 for g in gaps), gaps
    # no ack in 1 s -> UI is told "not confirmed"
    assert len(timeout_ack) == 1
    t, ack = timeout_ack[0]
    assert ack["ok"] is False and ack["reason"] == "timeout"
    assert 0.95 <= t - sent_at <= 1.3


def test_t5_stop_not_repeated_after_ack():
    async def body(srv, uis, car):
        await command(uis[0], 6, "STOP")
        await asyncio.sleep(1.0)
        return sum(c.get("action") == "STOP" for c in car.commands), uis[0].of("ack", cmd_id=6)
    count, acks = run(session(body, rate_hz=30))
    assert count == 1
    assert [m["ok"] for _, m in acks] == [True]              # no "timeout" after a real ack


def test_t5_late_ack_after_not_confirmed():
    async def body(srv, uis, car):
        await command(uis[0], 1, "START_MISSION")
        await asyncio.sleep(2.0)
        _, missions = await srv.get("/missions")
        return [m for _, m in uis[0].of("ack", cmd_id=1)], missions
    acks, missions = run(session(body, rate_hz=30, faults=Faults(ack_delay=1.5)))
    assert [(a["ok"], a["reason"]) for a in acks] == [(False, "timeout"), (True, None)]
    assert missions and missions[0]["status"] == "RUNNING"   # the late ack still starts the record


def test_t5_command_while_vehicle_offline():
    async def body(srv, uis, car):
        await command(uis[0], 3, "START_MISSION")
        _, ack = await uis[0].wait("ack", cmd_id=3)
        return ack
    ack = run(session(body, vehicle=False))
    assert ack == {"type": "ack", "cmd_id": 3, "ok": False, "reason": "vehicle_not_connected"}


@pytest.mark.xfail(strict=True, reason="SERVER.PY SAFETY ISSUE: when the vehicle reconnects, "
                   "commands.cancel_all() also cancels an unacknowledged STOP, so it is never sent again. "
                   "Document 5: STOP is repeated every 250 ms until acknowledged. Report to part 3; "
                   "when fixed this test passes and the xfail mark must be removed.")
def test_t5_unacked_stop_survives_reconnect():
    async def body(srv, uis, car):
        await command(uis[0], 5, "STOP")
        await asyncio.sleep(2.5)                     # vehicle drops at t=1.0, back at ~1.3
        return [c["t"] for c in car.commands if c.get("action") == "STOP"]
    faults = Faults(no_ack={"STOP"}, disconnect_at=[1.0], reconnect_delay=0.3)
    times = run(session(body, rate_hz=30, faults=faults))
    assert any(t > 1.5 for t in times), times        # STOP must keep coming after the reconnect


# =====================================================================
# SRV-T6 Replay: a recorded run goes back through the server to the twin
# =====================================================================

async def record_mission(srv, ui, car):
    await command(ui, 1, "START_MISSION")
    await ui.wait("event", timeout=4, event="CAPTURE_LOGGED")
    await asyncio.sleep(0.3)
    _, missions = await srv.get("/missions")
    return missions[0]


def test_t6_mission_saved_after_capture():
    async def body(srv, uis, car):
        mission = await record_mission(srv, uis[0], car)
        _, summary = await srv.get(f"/missions/{mission['id']}")
        code, _ = await srv.get("/missions/999")
        return mission, summary, code
    mission, summary, code = run(session(body, rate_hz=50, scenario=FAST))
    assert mission["status"] == "DONE"                       # NOTIFY: mission closed and saved
    assert summary["captures"] == 1 and summary["target_losses"] == 1
    assert summary["pursuit_to_capture_s"] == pytest.approx(1.5, abs=0.15)
    assert code == 404


def test_t6_replay_through_server_to_twin():
    async def body(srv, uis, car):
        mission = await record_mission(srv, uis[0], car)
        mid = mission["id"]
        twin = await srv.ws(f"/ws/replay/{mid}?key={KEY}&speed=0")
        fast = await twin.read_for(3.0)
        code = twin.close_code
        twin4 = await srv.ws(f"/ws/replay/{mid}?key={KEY}&speed=4")
        start = now()
        slow = await twin4.read_for(5.0)
        took = now() - start
        rejected = []
        for url in (f"/ws/replay/{mid}?key=wrong", f"/ws/replay/999?key={KEY}"):
            try:
                await srv.ws(url)
            except Rejected as e:
                rejected.append(e.code)
        live = [m for _, m in uis[0].of("telemetry")] + [m for _, m in uis[0].of("event")]
        return mission, fast, code, slow, took, rejected, live
    mission, fast, code, slow, took, rejected, live = run(session(body, rate_hz=50, scenario=FAST))

    assert code == 1000                                       # closed normally at the end
    tel = [m for m in fast if m["type"] == "telemetry"]
    evs = [m for m in fast if m["type"] == "event"]
    assert len(tel) == mission["telemetry_count"] and len(evs) == mission["event_count"]
    assert [m["t"] for m in fast] == sorted(m["t"] for m in fast)
    assert all(m in live for m in tel + evs)                 # exactly what the UI saw live
    assert slow == fast
    span = fast[-1]["t"] - fast[0]["t"]
    assert span / 4 * 0.7 <= took <= span / 4 + 0.7
    assert rejected == [4003, 4004]
