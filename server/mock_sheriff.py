# Fake SHERIFF vehicle for testing the server without the real car.
# It connects to the server like vehicle_link.py does and sends telemetry (30 Hz), events and heartbeats (1 Hz).
# It answers commands with ack and ping with pong. Faults can be switched on to test the server:
# lost packets, bad seq, wrong values, silence, missing or late acks, disconnects.
#
# Run from the repository root:
#   python -m server.mock_sheriff                         # normal vehicle, waits for START_MISSION from the server
#   python -m server.mock_sheriff --auto-start            # starts the mission by itself
#   python -m server.mock_sheriff --drop 0.1 --no-ack STOP --silence-after 10 --silence-for 4
#   python -m server.mock_sheriff --help                  # all options

import argparse
import asyncio
import json
import math
import random
import time
from collections import Counter, deque
from dataclasses import dataclass, field

from server.schemas import IMAGE_WIDTH, PAN_LIMIT, SPEED_LIMIT, TOF_MAX, Phase
from server.validator import Validator

import os

# same access key rule as server.py: SHERIFF_KEY environment variable, default sheriff2026
DEFAULT_URL = f"ws://localhost:8000/ws/vehicle?key={os.environ.get('SHERIFF_KEY', 'sheriff2026')}"

# (phase, seconds) — the mission the fake vehicle plays after START_MISSION
# All 8 phases, including one target loss (document 4.2)
DEFAULT_SCENARIO = [("PATROL", 3), ("ACQUIRE", 1), ("PURSUIT", 2), ("LOST", 1), ("ACQUIRE", 0.5),
                    ("PURSUIT", 2), ("APPROACH", 2), ("ALIGN", 1), ("DOCUMENT", 3), ("NOTIFY", 1)]

LOCKOUT_V = 10.2          # 3S LiPo lockout voltage (document section 3)
LOW_BATTERY_V = 10.5      # LOW_BATTERY is raised "near the 10.2 V lockout", so a little before it
CAPTURE_DIST_M = 0.6      # default capture distance until TUNE_PARAMS sets capture_dist_m

# phases where the target is seen
TARGET_PHASES = {"ACQUIRE", "PURSUIT", "APPROACH", "ALIGN", "DOCUMENT", "NOTIFY"}

# wheel speed references (left, right) in each phase, m/s
PHASE_SPEEDS = {"PATROL": (0.4, 0.4), "ACQUIRE": (0.2, 0.3), "PURSUIT": (1.0, 1.1), "LOST": (0.3, -0.3),
                "APPROACH": (0.4, 0.4), "ALIGN": (0.1, -0.1), "DOCUMENT": (0.0, 0.0), "NOTIFY": (0.0, 0.0)}


# Raised when the connection is closed
class LinkClosed(Exception):
    pass


# ---------- real websocket connection ----------

# Wraps a websockets connection so the mock only needs send / recv / close
class _WsConn:
    def __init__(self, ws):
        self.ws = ws

    async def send(self, text):
        import websockets
        try:
            await self.ws.send(text)
        except websockets.exceptions.ConnectionClosed as e:
            raise LinkClosed() from e

    async def recv(self):
        import websockets
        try:
            return await self.ws.recv()
        except websockets.exceptions.ConnectionClosed as e:
            raise LinkClosed() from e

    async def close(self):
        await self.ws.close()


async def ws_connect(url):
    import websockets  # imported here so tests can run without the package
    return _WsConn(await websockets.connect(url))


# ---------- faults ----------

@dataclass
class Faults:
    drop: float = 0.0                 # chance to lose a telemetry message (seq still goes up, so a gap appears)
    skip_seqs: set = field(default_factory=set)  # these telemetry seq numbers are never sent (SRV-T2)
    bad_seq_every: int = 0            # every Nth telemetry repeats the previous seq
    bad_phase_every: int = 0          # every Nth telemetry has an unknown phase
    out_of_range_every: int = 0       # every Nth telemetry has battery_v out of range
    silence_after: float = None       # stop sending and answering after this many seconds ...
    silence_for: float = None         # ... for this long (None = forever)
    no_ack: set = field(default_factory=set)   # never ack these, e.g. {"STOP"}; the command still works
    reject: set = field(default_factory=set)   # ack these with ok=False and do nothing
    ack_delay: float = 0.0            # wait before sending an ack
    pong_delay: float = 0.0           # wait before sending a pong
    disconnect_at: list = field(default_factory=list)  # close the connection at these seconds
    reconnect_delay: float = 0.5      # wait before connecting again
    reset_seq_on_reconnect: bool = False  # start seq from 0 after a reconnect


def clamp(v, lo, hi):
    return max(lo, min(hi, v))


class MockSheriff:
    def __init__(self, url=DEFAULT_URL, rate_hz=30, source="sim", scenario=None, faults=None,
                 auto_start=False, battery_start=12.6, battery_drain=0.005, low_battery_v=LOW_BATTERY_V,
                 seed=None, connector=ws_connect):
        self.url = url
        self.rate_hz = rate_hz
        self.source = source
        self.scenario = list(scenario or DEFAULT_SCENARIO)
        self.faults = faults or Faults()
        self.auto_start = auto_start
        self.battery = battery_start
        self.battery_drain = battery_drain
        self.low_battery_v = low_battery_v
        self.rng = random.Random(seed)
        self.connector = connector

        # link
        self.conn = None
        self.connected = asyncio.Event()
        self.seq = {"telemetry": 0, "event": 0, "heartbeat": 0}
        self.pending = deque()            # events waiting to be sent, never dropped
        self._send_lock = asyncio.Lock()
        self._flush_lock = asyncio.Lock()

        # vehicle state
        self.running = False
        self.phase = "PATROL"
        self.mission_t0 = None
        self.step_idx = -1
        self.progress = 0.0               # 0..1 inside the current phase
        self.capture_count = 0            # captures logged (CAPTURE_LOGGED events)
        self._in_range_since = None       # vehicle time the target came within capture distance
        self.servo_override = None
        self.params = {}
        self.low_battery_sent = False

        # records, useful in tests
        self.commands = []                # every command received, with "t" added
        self.pings = 0
        self.stats = Counter()

        self._validator = Validator()
        self._tasks = []
        self._bg = set()
        self._t0 = None
        self._last_t = 0.0
        self._tel_n = 0
        self._disconnects_done = 0
        self._closing = False

    # ---------- start / stop ----------

    async def start(self):
        self._t0 = time.monotonic()
        if self.auto_start:
            self._start_mission()
        self._tasks = [asyncio.create_task(self._sim_loop()), asyncio.create_task(self._conn_loop())]

    async def stop(self):
        self._closing = True
        for t in self._tasks + list(self._bg):
            t.cancel()
        await asyncio.gather(*self._tasks, *self._bg, return_exceptions=True)
        if self.conn is not None:
            try:
                await self.conn.close()
            except Exception:
                pass

    async def __aenter__(self):
        await self.start()
        return self

    async def __aexit__(self, *exc):
        await self.stop()

    # vehicle time in seconds since start
    def t(self):
        return round(time.monotonic() - self._t0, 3)

    # True while the "silence" fault is active (at time t, default now)
    def silent(self, t=None):
        f = self.faults
        if f.silence_after is None:
            return False
        if t is None:
            t = self.t()
        return t >= f.silence_after and (f.silence_for is None or t < f.silence_after + f.silence_for)

    # ---------- connection ----------

    # Connects, sends waiting events, reads messages; connects again when the link drops
    async def _conn_loop(self):
        first = True
        while not self._closing:
            try:
                conn = await self.connector(self.url)
            except Exception:
                self.stats["connect_fail"] += 1
                await asyncio.sleep(self.faults.reconnect_delay)
                continue
            if not first:
                self.stats["reconnects"] += 1
                if self.faults.reset_seq_on_reconnect:
                    self.seq = {k: 0 for k in self.seq}
            first = False
            self.conn = conn
            self.connected.set()
            try:
                await self._flush_events()
                while True:
                    self._handle(await conn.recv())
            except (LinkClosed, OSError):
                pass
            finally:
                self.conn = None
                self.connected.clear()
                try:
                    await conn.close()
                except Exception:
                    pass
            if not self._closing:
                await asyncio.sleep(self.faults.reconnect_delay)

    # Sends one message; False if there is no link
    async def _send(self, msg):
        conn = self.conn
        if conn is None or self.silent():
            return False
        try:
            async with self._send_lock:
                await conn.send(json.dumps(msg))
        except (LinkClosed, OSError):
            return False
        self.stats["sent_" + msg["type"]] += 1
        return True

    # Sends after a delay without blocking the caller
    def _later(self, delay, msg):
        async def go():
            if delay:
                await asyncio.sleep(delay)
            await self._send(msg)
        task = asyncio.create_task(go())
        self._bg.add(task)
        task.add_done_callback(self._bg.discard)

    # ---------- simulation ----------

    async def _sim_loop(self):
        period = 1.0 / self.rate_hz
        next_tick = time.monotonic()
        next_hb = 0.0
        while True:
            t = self.t()
            await self._check_disconnect(t)
            self._step(t)
            await self._flush_events()
            await self._emit_telemetry(self._telemetry(t))
            if t >= next_hb:
                await self._heartbeat(t)
                while next_hb <= t:
                    next_hb += 1.0
            next_tick += period
            delay = next_tick - time.monotonic()
            if delay < 0:              # running late: do not try to catch up with a burst
                next_tick = time.monotonic()
                delay = 0
            await asyncio.sleep(delay)

    async def _check_disconnect(self, t):
        at = self.faults.disconnect_at
        while self._disconnects_done < len(at) and t >= at[self._disconnects_done]:
            self._disconnects_done += 1
            self.stats["forced_disconnects"] += 1
            if self.conn is not None:
                await self.conn.close()

    # Moves the mission forward: battery, phase changes, events
    def _step(self, t):
        dt = t - self._last_t
        self._last_t = t
        self.battery = max(0.0, self.battery - self.battery_drain * dt)
        if not self.low_battery_sent and self.battery < self.low_battery_v:
            self.low_battery_sent = True
            self._event("LOW_BATTERY", {"battery_v": round(self.battery, 2)})

        if not self.running:
            return
        elapsed = t - self.mission_t0
        start = 0.0
        for i, (phase, dur) in enumerate(self.scenario):
            if elapsed < start + dur:
                if i != self.step_idx:
                    self.step_idx = i
                    self._enter(phase)
                self.progress = (elapsed - start) / dur
                return
            start += dur
        # scenario finished: stop moving, stay in the last phase
        self.running = False
        self.stats["missions_done"] += 1

    def _enter(self, new):
        old = self.phase
        self.phase = new
        if old != new:
            self._event("PHASE_CHANGE", {"from": old, "to": new})
        if new == "ACQUIRE":
            self._event("TARGET_FOUND", {"err_x": 120.0, "w": 50.0, "conf": 0.72})
        elif new == "LOST":
            self._event("TARGET_LOST")
        elif new == "APPROACH":
            self._event("TARGET_STOPPED")
        elif new == "NOTIFY":
            self.capture_count += 1
            self._event("CAPTURE_LOGGED", {"capture_count": self.capture_count})

    def _start_mission(self):
        self.running = True
        self.mission_t0 = self.t() if self._t0 is not None else 0.0
        self.step_idx = -1
        self.progress = 0.0

    # Builds one telemetry message (seq is filled in when sending)
    def _telemetry(self, t):
        ph = self.phase
        p = self.progress
        visible = self.running and ph in TARGET_PHASES
        m = {"type": "telemetry", "source": self.source, "seq": None, "t": t, "phase": ph,
             "visible": visible, "det_source": None, "err_x": None, "ex_norm": None, "w": None,
             "conf": None, "target_dist_m": None, "heading_err_deg": None, "target_heading_deg": None}

        if visible:
            err_x = {"ACQUIRE": 120 * (1 - 0.3 * p), "PURSUIT": 80 * (1 - p), "APPROACH": 20 * (1 - p),
                     "ALIGN": 10 * (1 - p)}.get(ph, 0.0) + self.rng.gauss(0, 3)
            w = {"ACQUIRE": 50, "PURSUIT": 50 + 150 * p, "APPROACH": 200 + 100 * p}.get(ph, 300)
            dist = {"ACQUIRE": 5.0, "PURSUIT": 5.0 - 3.5 * p, "APPROACH": 1.5 - 1.0 * p}.get(ph, 0.5)
            err_x = clamp(err_x, -IMAGE_WIDTH / 2, IMAGE_WIDTH / 2)
            heading = clamp(err_x / (IMAGE_WIDTH / 2) * 30, -PAN_LIMIT, PAN_LIMIT)
            m.update(det_source="KALMAN" if self.rng.random() < 0.1 else "YOLO",
                     err_x=round(err_x, 1), ex_norm=round(err_x / (IMAGE_WIDTH / 2), 3),
                     w=round(clamp(w + self.rng.gauss(0, 2), 0, IMAGE_WIDTH), 1),
                     conf=round(clamp(0.7 + 0.25 * p + self.rng.gauss(0, 0.02), 0, 1), 3),
                     target_dist_m=round(max(dist, 0.0), 2),
                     heading_err_deg=round(heading, 1), target_heading_deg=round(heading * 1.2, 1))

        if self.servo_override is not None:
            pan = self.servo_override
        elif visible:
            pan = clamp(m["err_x"] / (IMAGE_WIDTH / 2) * 40, -PAN_LIMIT, PAN_LIMIT)
        elif self.running and ph == "PATROL":
            pan = 45 * math.sin(t)     # camera sweeps left and right
        else:
            pan = 0.0

        vl_ref, vr_ref = PHASE_SPEEDS[ph] if self.running else (0.0, 0.0)
        vmax = self.params.get("vmax", SPEED_LIMIT)
        vl_ref, vr_ref = clamp(vl_ref, -vmax, vmax), clamp(vr_ref, -vmax, vmax)
        vl = clamp(vl_ref * 0.95 + self.rng.gauss(0, 0.01), -SPEED_LIMIT, SPEED_LIMIT)
        vr = clamp(vr_ref * 0.95 + self.rng.gauss(0, 0.01), -SPEED_LIMIT, SPEED_LIMIT)

        def side_tof():
            return None if self.rng.random() < 0.1 else self.rng.randint(400, TOF_MAX)
        front = int(min(m["target_dist_m"] * 1000, TOF_MAX)) if m["target_dist_m"] is not None else side_tof()

        m.update(pan_deg=round(pan, 1), vl_ref=vl_ref, vr_ref=vr_ref, vl=round(vl, 3), vr=round(vr, 3),
                 motors_m4=[round(vl, 3), round(vl, 3), round(vr, 3), round(vr, 3)],   # [FL, BL, FR, BR]
                 tof=[side_tof(), front, side_tof()], battery_v=round(self.battery, 2),
                 wd=0, capture_count_s=self._capture_seconds(t, m["target_dist_m"]))
        return m

    # capture_count_s: whole seconds the target has stayed within capture distance; 0 when it is not
    def _capture_seconds(self, t, dist):
        capture_dist = self.params.get("capture_dist_m", CAPTURE_DIST_M)
        if dist is None or dist > capture_dist:
            self._in_range_since = None
            return 0
        if self._in_range_since is None:
            self._in_range_since = t
        return int(t - self._in_range_since)

    # Puts the seq in, applies the telemetry faults and sends
    async def _emit_telemetry(self, msg):
        if self.conn is None or self.silent(msg["t"]):
            self.stats["tel_not_sent_offline"] += 1
            return
        f = self.faults
        self._tel_n += 1
        n = self._tel_n
        repeat = f.bad_seq_every and n % f.bad_seq_every == 0 and self.seq["telemetry"] > 0
        msg["seq"] = self.seq["telemetry"] - 1 if repeat else self.seq["telemetry"]
        if f.bad_phase_every and n % f.bad_phase_every == 0:
            msg["phase"] = "FLYING"
            self.stats["bad_phase_sent"] += 1
        if f.out_of_range_every and n % f.out_of_range_every == 0:
            msg["battery_v"] = 99.0
            self.stats["out_of_range_sent"] += 1
        if (not repeat and msg["seq"] in f.skip_seqs) or (f.drop and self.rng.random() < f.drop):
            self.stats["dropped"] += 1      # lost "on the way": seq is used, so the server sees a gap
            sent = True
        else:
            sent = await self._send(msg)    # False if the link just went down: seq is not used
        if repeat:
            self.stats["bad_seq_sent"] += 1
        elif sent:
            self.seq["telemetry"] += 1

    async def _heartbeat(self, t):
        if self.conn is None or self.silent(t):
            return
        if await self._send({"type": "heartbeat", "source": self.source, "seq": self.seq["heartbeat"], "t": t}):
            self.seq["heartbeat"] += 1

    # Queues an event; it is sent as soon as there is a link
    def _event(self, name, data=None):
        self.pending.append({"type": "event", "source": self.source, "seq": None, "t": self.t(),
                             "event": name, "phase": self.phase, "data": data})
        self.stats["events_made"] += 1

    # Sends waiting events in order. seq is given at sending time, so it always goes up on the link.
    async def _flush_events(self):
        async with self._flush_lock:
            while self.pending and self.conn is not None and not self.silent():
                ev = self.pending[0]
                ev["seq"] = self.seq["event"]
                if not await self._send(ev):
                    break
                self.seq["event"] += 1
                self.pending.popleft()

    # ---------- incoming messages ----------

    def _handle(self, raw):
        if self.silent():
            self.stats["ignored_while_silent"] += 1
            return
        try:
            msg = json.loads(raw)
        except (ValueError, TypeError):
            self.stats["bad_json_in"] += 1
            return
        if not isinstance(msg, dict):
            self.stats["bad_json_in"] += 1
            return
        typ = msg.get("type")
        if typ == "ping":
            self.pings += 1
            self._later(self.faults.pong_delay, {"type": "pong", "id": msg.get("id")})
        elif typ in ("COMMAND", "TUNE_PARAMS", "SERVO_OVERRIDE"):
            self._command(msg)
        else:
            self.stats["unknown_in"] += 1

    def _command(self, msg):
        self.commands.append({"t": self.t(), **msg})
        f = self.faults
        r = self._validator.check_command(msg)
        if not r.ok:
            if r.cmd_id is not None:
                self._later(f.ack_delay, {"type": "ack", "cmd_id": r.cmd_id, "ok": False, "reason": r.reason})
            return
        cmd = r.message
        name = cmd.action if cmd.type == "COMMAND" else cmd.type
        if name in f.reject:
            self._later(f.ack_delay, {"type": "ack", "cmd_id": cmd.cmd_id, "ok": False, "reason": "rejected_by_mock"})
            return

        ok, reason = True, None
        if name == "START_MISSION":
            if self.running:
                ok, reason = False, "already_running"
            else:
                self._start_mission()
        elif name == "STOP":
            self.running = False          # STOP always works, even twice
        elif name == "TUNE_PARAMS":
            self.params.update(cmd.model_dump(exclude={"cmd_id", "type"}, exclude_none=True))
        elif name == "SERVO_OVERRIDE":
            self.servo_override = cmd.servo_override_deg if cmd.servo_override_en else None

        if name in f.no_ack:
            self.stats["ack_withheld"] += 1
            return
        self._later(f.ack_delay, {"type": "ack", "cmd_id": cmd.cmd_id, "ok": ok, "reason": reason})

    # One line for the terminal
    def status_line(self):
        s = self.stats
        return (f"t={self.t():6.1f}s  link={'UP' if self.conn else 'DOWN':4}  phase={self.phase:8}  "
                f"running={'yes' if self.running else 'no':3}  tel={s['sent_telemetry']}  evt={s['sent_event']}  "
                f"hb={s['sent_heartbeat']}  ack={s['sent_ack']}  pong={s['sent_pong']}  dropped={s['dropped']}  "
                f"pending={len(self.pending)}  reconnects={s['reconnects']}")


# ---------- command line ----------

# "PATROL:3,ACQUIRE:1" -> [("PATROL", 3.0), ("ACQUIRE", 1.0)]
def parse_scenario(text):
    out = []
    for part in text.split(","):
        name, sec = part.split(":")
        name = name.strip().upper()
        Phase(name)  # raises if the phase does not exist
        out.append((name, float(sec)))
    return out


def main():
    ap = argparse.ArgumentParser(description="Fake SHERIFF vehicle")
    ap.add_argument("--url", default=DEFAULT_URL)
    ap.add_argument("--rate", type=float, default=30, help="telemetry per second")
    ap.add_argument("--source", default="sim", choices=["sim", "sheriff"])
    ap.add_argument("--auto-start", action="store_true", help="start the mission without waiting for START_MISSION")
    ap.add_argument("--scenario", type=parse_scenario, help="e.g. PATROL:3,ACQUIRE:1,PURSUIT:4,LOST:1,ACQUIRE:1")
    ap.add_argument("--duration", type=float, help="quit after this many seconds")
    ap.add_argument("--seed", type=int)
    ap.add_argument("--battery-drain", type=float, default=0.005, help="volts per second")
    ap.add_argument("--low-battery-v", type=float, default=LOW_BATTERY_V, help="LOW_BATTERY below this voltage")
    ap.add_argument("--drop", type=float, default=0.0, help="0..1 chance to lose telemetry")
    ap.add_argument("--skip-seq", type=int, action="append", default=[], help="never send this telemetry seq")
    ap.add_argument("--bad-seq-every", type=int, default=0)
    ap.add_argument("--bad-phase-every", type=int, default=0)
    ap.add_argument("--out-of-range-every", type=int, default=0)
    ap.add_argument("--silence-after", type=float)
    ap.add_argument("--silence-for", type=float)
    ap.add_argument("--no-ack", action="append", default=[], help="START_MISSION, STOP, TUNE_PARAMS, SERVO_OVERRIDE")
    ap.add_argument("--reject", action="append", default=[])
    ap.add_argument("--ack-delay", type=float, default=0.0)
    ap.add_argument("--pong-delay", type=float, default=0.0)
    ap.add_argument("--disconnect-at", type=float, action="append", default=[])
    ap.add_argument("--reconnect-delay", type=float, default=0.5)
    ap.add_argument("--reset-seq-on-reconnect", action="store_true")
    a = ap.parse_args()

    faults = Faults(drop=a.drop, skip_seqs=set(a.skip_seq), bad_seq_every=a.bad_seq_every, bad_phase_every=a.bad_phase_every,
                    out_of_range_every=a.out_of_range_every, silence_after=a.silence_after,
                    silence_for=a.silence_for, no_ack=set(a.no_ack), reject=set(a.reject),
                    ack_delay=a.ack_delay, pong_delay=a.pong_delay, disconnect_at=sorted(a.disconnect_at),
                    reconnect_delay=a.reconnect_delay, reset_seq_on_reconnect=a.reset_seq_on_reconnect)

    async def run():
        car = MockSheriff(a.url, rate_hz=a.rate, source=a.source, scenario=a.scenario, faults=faults,
                          auto_start=a.auto_start, battery_drain=a.battery_drain,
                          low_battery_v=a.low_battery_v, seed=a.seed)
        print(f"fake vehicle -> {a.url}   (Ctrl+C to quit)")
        async with car:
            start = time.monotonic()
            while a.duration is None or time.monotonic() - start < a.duration:
                await asyncio.sleep(1)
                print(car.status_line())

    try:
        asyncio.run(run())
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
