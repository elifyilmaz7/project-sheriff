# Tests for mock_sheriff.cpp. The C++ fake vehicle connects to a small Python WebSocket server
# (ws_server.py) on this computer; its messages are checked with the C++ Validator (part 1).
# Build first:  cmake -S server -B server/build  and  cmake --build server/build
# Run from the repository root:  pytest -q server/tests

import asyncio
import json
import os
import re
import socket
import sys

from server.tests.cpp_tools import SERVER_DIR, CppValidator, MockProcess, mock_flags as flags, run_mock
from server.tests.ws_server import WsServer

# every phase once, short so the tests are fast (about 2 s)
FAST = [("PATROL", 0.2), ("ACQUIRE", 0.2), ("PURSUIT", 0.3), ("LOST", 0.2), ("ACQUIRE", 0.1),
        ("PURSUIT", 0.2), ("APPROACH", 0.2), ("ALIGN", 0.1), ("DOCUMENT", 0.2), ("NOTIFY", 0.2)]


def run(coro):
    return asyncio.run(coro)


def of_type(msgs, typ):
    return [m for m in msgs if m["type"] == typ]


def events(msgs, name=None):
    return [m for m in of_type(msgs, "event") if name is None or m["event"] == name]


# Starts the C++ fake vehicle against a test server and gives (car, server side, server) to the test body.
# Gives back (what the body returned, the vehicle's final state: stats, commands, running ...).
async def with_car(body, **kw):
    srv = await WsServer().start()
    car = MockProcess(srv.url(), *flags(**kw)).start()
    try:
        conn = await srv.accept()
        result = await body(car, conn, srv)
    finally:
        final = car.stop()
        await srv.close()
    return result, final


# ---------- normal vehicle ----------

def test_full_mission_all_messages_pass_validator():
    async def body(car, conn, srv):
        return await conn.read_for(2.6)
    msgs, _ = run(with_car(body, scenario=FAST, auto_start=True))

    with CppValidator() as v:
        bad = [(m, r["reason"], r["detail"]) for m in msgs if not (r := v.check_vehicle(m))["ok"]]
        accepted, _ = v.counts()
    assert bad == []
    assert accepted == len(msgs)

    changes = [(e["data"]["from"], e["data"]["to"]) for e in events(msgs, "PHASE_CHANGE")]
    assert [to for _, to in changes] == [p for p, _ in FAST[1:]]   # every phase after PATROL, in order
    names = [e["event"] for e in events(msgs) if e["event"] != "PHASE_CHANGE"]
    assert names == ["TARGET_FOUND", "TARGET_LOST", "TARGET_FOUND", "TARGET_STOPPED", "CAPTURE_LOGGED"]
    assert {m["phase"] for m in of_type(msgs, "telemetry")} >= {p for p, _ in FAST}


def test_telemetry_rate_and_heartbeat():
    async def body(car, conn, srv):
        return await conn.read_for(2.05)
    msgs, _ = run(with_car(body, rate_hz=30))
    tel = of_type(msgs, "telemetry")
    assert 50 <= len(tel) <= 63                       # about 30 Hz for 2 s (Windows timers are coarse)
    assert [m["seq"] for m in tel] == list(range(len(tel)))
    assert 2 <= len(of_type(msgs, "heartbeat")) <= 3  # once per second


def test_waits_for_start_mission():
    async def body(car, conn, srv):
        before = await conn.read_for(0.3)
        await conn.send_json({"type": "COMMAND", "cmd_id": 7, "action": "START_MISSION"})
        after = await conn.read_for(0.5)
        return before, after
    (before, after), _ = run(with_car(body, scenario=FAST))
    assert {m["phase"] for m in of_type(before, "telemetry")} == {"PATROL"}
    assert all(m["wheel_l"] == 0 for m in of_type(before, "telemetry"))      # not moving yet
    assert {"type": "ack", "cmd_id": 7, "ok": True, "reason": None} in after
    assert events(after, "PHASE_CHANGE")                                      # mission is running


def test_second_start_is_rejected_and_stop_works():
    async def body(car, conn, srv):
        await conn.send_json({"type": "COMMAND", "cmd_id": 1, "action": "START_MISSION"})
        await conn.send_json({"type": "COMMAND", "cmd_id": 2, "action": "START_MISSION"})
        await conn.read_for(0.5)
        await conn.send_json({"type": "COMMAND", "cmd_id": 3, "action": "STOP"})
        return await conn.read_for(0.3)
    msgs, final = run(with_car(body, scenario=[("PATROL", 0.3), ("PURSUIT", 5)]))
    acks = {m["cmd_id"]: m for m in of_type(msgs, "ack")}
    assert acks[3]["ok"] is True
    assert final["running"] is False
    assert of_type(msgs, "telemetry")[-1]["wheel_l"] == 0


def test_second_start_ack_reason():
    async def body(car, conn, srv):
        await conn.send_json({"type": "COMMAND", "cmd_id": 1, "action": "START_MISSION"})
        await conn.send_json({"type": "COMMAND", "cmd_id": 2, "action": "START_MISSION"})
        return of_type(await conn.read_for(0.3), "ack")
    acks, _ = run(with_car(body))
    assert acks[0] == {"type": "ack", "cmd_id": 1, "ok": True, "reason": None}
    assert acks[1] == {"type": "ack", "cmd_id": 2, "ok": False, "reason": "already_running"}


def test_invalid_command_gets_negative_ack():
    async def body(car, conn, srv):
        await conn.send_json({"type": "TUNE_PARAMS", "cmd_id": 5, "w_ref": 9999})   # above 640 px
        await conn.send_json({"type": "SERVO_OVERRIDE", "cmd_id": 6, "servo_override_en": True,
                              "servo_override_deg": 30.0})
        msgs = await conn.read_for(0.3)
        return of_type(msgs, "ack"), of_type(msgs, "telemetry")[-1]
    (acks, last), _ = run(with_car(body))
    assert acks[0] == {"type": "ack", "cmd_id": 5, "ok": False, "reason": "out_of_range"}
    assert acks[1]["ok"] is True
    assert last["pan_deg"] == 30.0


def test_ping_pong():
    async def body(car, conn, srv):
        await conn.send_json({"type": "ping", "id": 42})
        return of_type(await conn.read_for(0.2), "pong")
    assert run(with_car(body))[0] == [{"type": "pong", "id": 42}]


def test_pong_delay():
    async def body(car, conn, srv):
        await conn.send_json({"type": "ping", "id": 1})
        early = of_type(await conn.read_for(0.15), "pong")
        late = of_type(await conn.read_for(0.3), "pong")
        return early, late
    (early, late), _ = run(with_car(body, pong_delay=0.3))
    assert early == [] and late == [{"type": "pong", "id": 1}]


def test_low_battery_event_once():
    async def body(car, conn, srv):
        return await conn.read_for(1.0)
    msgs, _ = run(with_car(body, battery_drain=4.0))   # 12.6 V -> below 10.5 V in about half a second
    assert len(events(msgs, "LOW_BATTERY")) == 1


# ---------- faults ----------

def test_drop_makes_seq_gaps():
    async def body(car, conn, srv):
        return await conn.read_for(2.0)
    msgs, final = run(with_car(body, rate_hz=100, drop=0.3))
    dropped = final["stats"]["dropped"]
    seqs = [m["seq"] for m in of_type(msgs, "telemetry")]
    assert seqs == sorted(seqs)
    missing = seqs[-1] + 1 - len(seqs)
    # the vehicle runs a little longer than we read, so it may have lost a few more after our last message
    assert 0 <= dropped - missing <= 40
    assert 0.15 < missing / (seqs[-1] + 1) < 0.45


def test_bad_messages_are_rejected_by_validator():
    async def body(car, conn, srv):
        return await conn.read_for(1.0)
    msgs, _ = run(with_car(body, bad_seq_every=7, bad_phase_every=11, out_of_range_every=13))
    with CppValidator() as v:
        for m in msgs:
            v.check_vehicle(m)
        _, rejected = v.counts()
    assert rejected.get("bad_seq", 0) > 0
    assert rejected.get("unknown_value", 0) > 0    # phase "FLYING"
    assert rejected.get("out_of_range", 0) > 0     # battery_v 99


def test_no_ack_for_stop_but_stop_still_works():
    async def body(car, conn, srv):
        await conn.send_json({"type": "COMMAND", "cmd_id": 1, "action": "START_MISSION"})
        await conn.read_for(0.2)
        for _ in range(4):            # the server repeats STOP every 250 ms when no ack comes
            await conn.send_json({"type": "COMMAND", "cmd_id": 2, "action": "STOP"})
            await asyncio.sleep(0.05)
        return await conn.read_for(0.3)
    msgs, final = run(with_car(body, no_ack={"STOP"}))
    assert [a["cmd_id"] for a in of_type(msgs, "ack")] == []
    assert final["running"] is False
    assert sum(c.get("action") == "STOP" for c in final["commands"]) == 4


def test_ack_delay():
    async def body(car, conn, srv):
        await conn.send_json({"type": "COMMAND", "cmd_id": 9, "action": "STOP"})
        early = of_type(await conn.read_for(0.4), "ack")
        late = of_type(await conn.read_for(0.4), "ack")
        return early, late
    (early, late), _ = run(with_car(body, ack_delay=0.6))
    assert early == [] and late[0]["cmd_id"] == 9


def test_reject_command():
    async def body(car, conn, srv):
        await conn.send_json({"type": "COMMAND", "cmd_id": 4, "action": "START_MISSION"})
        return of_type(await conn.read_for(0.3), "ack")
    acks, final = run(with_car(body, reject={"START_MISSION"}))
    assert acks == [{"type": "ack", "cmd_id": 4, "ok": False, "reason": "rejected_by_mock"}]
    assert final["running"] is False


def test_silence_then_events_arrive_late():
    # checked with the vehicle time "t" inside the messages, so slow timers (Windows) do not matter
    async def body(car, conn, srv):
        return await conn.read_for(2.0)
    scenario = [("PATROL", 0.7), ("ACQUIRE", 2)]     # TARGET_FOUND happens during the silence
    msgs, _ = run(with_car(body, scenario=scenario, auto_start=True,
                           silence_after=0.5, silence_for=0.8))   # silent from t=0.5 to t=1.3

    periodic = [m for m in msgs if m["type"] in ("telemetry", "heartbeat")]
    assert any(m["t"] < 0.5 for m in periodic) and any(m["t"] >= 1.3 for m in periodic)
    assert not [m for m in periodic if 0.5 <= m["t"] < 1.3]    # nothing sent while silent

    found = events(msgs, "TARGET_FOUND")
    assert found and 0.5 <= found[0]["t"] < 1.3     # created during the silence ...
    first_after = next(i for i, m in enumerate(msgs) if m["type"] == "telemetry" and m["t"] >= 1.3)
    assert msgs.index(found[0]) < first_after       # ... and sent as soon as it ended

    with CppValidator() as v:                        # seq still goes up, no rejects
        assert all(v.check_vehicle(m)["ok"] for m in msgs)


def test_silence_forever_triggers_no_answers():
    async def body(car, conn, srv):
        await conn.read_for(0.3)
        await conn.send_json({"type": "ping", "id": 1})
        return await conn.read_for(0.5)
    msgs, _ = run(with_car(body, silence_after=0.2))
    assert msgs == []


def test_disconnect_and_reconnect_sends_waiting_events():
    async def body(car, conn, srv):
        first = await conn.read_for(1.0)                    # disconnect at 0.5 s
        conn2 = await srv.accept(timeout=3.0)               # vehicle comes back
        second = await conn2.read_for(0.6)
        return first, second
    scenario = [("PATROL", 0.6), ("ACQUIRE", 3)]            # TARGET_FOUND while disconnected
    (first, second), final = run(with_car(body, scenario=scenario, auto_start=True,
                                          disconnect_at=[0.5], reconnect_delay=0.3))
    assert final["stats"]["reconnects"] == 1
    assert not events(first, "TARGET_FOUND")
    assert events(second, "TARGET_FOUND")[0]["t"] < 0.8     # made while the link was down
    assert second[0]["type"] == "event"                     # waiting events are sent first
    tel1, tel2 = of_type(first, "telemetry"), of_type(second, "telemetry")
    assert tel2[0]["seq"] == tel1[-1]["seq"] + 1            # seq continues


def test_reconnect_with_seq_reset():
    async def body(car, conn, srv):
        first = await conn.read_for(0.8)
        conn2 = await srv.accept(timeout=3.0)
        second = await conn2.read_for(0.5)
        return first, second
    (first, second), _ = run(with_car(body, disconnect_at=[0.4], reconnect_delay=0.2,
                                      reset_seq_on_reconnect=True))
    assert of_type(second, "telemetry")[0]["seq"] == 0
    with CppValidator() as v:
        assert all(v.check_vehicle(m)["ok"] for m in first)
        v.reset_seq()                                       # what the server does on reconnect
        assert all(v.check_vehicle(m)["ok"] for m in second)


def test_keeps_trying_when_server_is_down():
    async def body():
        with socket.socket() as s:                          # a free port with nothing listening yet
            s.bind(("127.0.0.1", 0))
            port = s.getsockname()[1]
        car = MockProcess(f"ws://127.0.0.1:{port}/ws/vehicle?key=k", "--reconnect-delay", 0.1).start()
        srv = None
        try:
            # the server is not there yet. Windows answers a closed local port only after ~2 s
            # (it retries the connection), so there the vehicle needs longer for two failed tries.
            await asyncio.sleep(5.0 if sys.platform == "win32" else 0.6)
            srv = await WsServer().start(port)
            conn = await srv.accept(timeout=6.0)
            msgs = await conn.read_for(0.2)
        finally:
            final = car.stop()
            if srv:
                await srv.close()
        return final["stats"].get("connect_fail", 0), msgs
    fails, msgs = run(body())
    assert fails >= 2 and of_type(msgs, "telemetry")


def test_parse_scenario():
    code, out, err = run_mock("--url", "ws://127.0.0.1:1/x", "--scenario", "patrol:0.1, ACQUIRE:0.15",
                              "--duration", "0.3")
    assert code == 0, err
    code, out, err = run_mock("--scenario", "FLYING:2")
    assert code == 2 and "unknown phase FLYING" in err


# ---------- data contract details (document section 3 and 4.2) ----------

def phases_in_schemas_h():
    with open(os.path.join(SERVER_DIR, "schemas.h"), encoding="utf-8") as f:
        text = f.read()
    block = re.search(r"PHASES\s*=\s*\{(.*?)\}", text, re.S).group(1)
    return set(re.findall(r'"([A-Z]+)"', block))


def test_default_scenario_plays_all_8_phases():
    code, out, _ = run_mock("--dump-defaults")
    defaults = json.loads(out)
    assert {p for p, _ in defaults["scenario"]} == phases_in_schemas_h()
    assert len(phases_in_schemas_h()) == 8


def test_motors_m4_order_is_fl_bl_fr_br():
    async def body(car, conn, srv):
        return of_type(await conn.read_for(0.5), "telemetry")
    tel, _ = run(with_car(body, auto_start=True, scenario=[("PURSUIT", 5)]))
    last = tel[-1]
    assert last["wheel_l"] != last["wheel_r"]               # turning, so the sides differ
    fl, bl, fr, br = last["motors_m4"]
    assert fl == bl and fr == br and fl != fr                # [FL, BL, FR, BR]: left pair, then right pair
    assert abs(fl - last["wheel_l"]) < 10 and abs(fr - last["wheel_r"]) < 10   # percent, ESP32 a little below


def test_capture_count_s_is_seconds_within_capture_distance():
    async def body(car, conn, srv):
        return of_type(await conn.read_for(3.6), "telemetry")
    # far away, then 2.3 s within capture distance, then far again
    scenario = [("PURSUIT", 0.5), ("DOCUMENT", 2.3), ("PURSUIT", 2)]
    tel, _ = run(with_car(body, auto_start=True, scenario=scenario))
    by_phase = {}
    for m in tel:
        by_phase.setdefault(m["phase"], []).append(m["capture_count_s"])
    doc = by_phase["DOCUMENT"]
    assert doc[0] == 0 and max(doc) == 2 and doc == sorted(doc)   # counts whole seconds
    assert tel[-1]["phase"] == "PURSUIT" and tel[-1]["capture_count_s"] == 0   # resets when out of range
    assert all(c == 0 for c in by_phase["PURSUIT"][:5])
