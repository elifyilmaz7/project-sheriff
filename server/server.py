# Ground-station server: receives vehicle telemetry, relays UI commands

import asyncio
import json
import os
import time
import logging

from fastapi import FastAPI, WebSocket, WebSocketDisconnect
from contextlib import asynccontextmanager
from typing import Optional

from server.schemas import Ack, Pong, Link, Phase, EventName
from server.validator import Validator, Result
from server.storage import Storage                  # [Part 4]
from server.history import add_history_routes       # [Part 4]

import ipaddress

logging.basicConfig(level=logging.INFO, format="%(asctime)s [%(levelname)s] %(message)s", datefmt="%H:%M:%S")
log = logging.getLogger("sheriff-server")


# doc 4.8: "Commands are accepted only from the local network with a simple access key"
def is_local(client_host: str) -> bool:
    """Check if the client is on a private or loopback network."""
    try:
        addr = ipaddress.ip_address(client_host)
        return addr.is_private or addr.is_loopback
    except ValueError:
        return False


# Settings that control timing and security
LINK_TIMEOUT_S = 3.0            # no data for this long -> LINK_LOST
LINK_CHECK_INTERVAL_S = 0.25    # how often we check the heartbeat (keeps LINK_LOST within 3s)
PING_INTERVAL_S = 2.0           # how often we ping the vehicle for RTT
STOP_RETRY_S = 0.25             # STOP is resent every 250 ms until acked
ACK_TIMEOUT_S = 1.0             # UI shows "not confirmed" after this
PENDING_CLEANUP_S = 30.0        # forget unacked commands after this
UI_THROTTLE_EVERY = 1           # send every Nth telemetry to UI (1=30Hz, 3=10Hz)
ACCESS_KEY = os.environ.get("SHERIFF_KEY")  # set with the SHERIFF_KEY environment variable
if not ACCESS_KEY:
    raise RuntimeError("SHERIFF_KEY environment variable is not set")
DB_DEFAULT = "sheriff.db"       # [Part 4] database file, can be changed with the SHERIFF_DB env variable


# Tracks the single vehicle WebSocket and its last-seen time
class VehicleConn:
    def __init__(self):
        self.ws: Optional[WebSocket] = None
        self.connected = False
        self.last_seen = 0.0        # time.time() of the last valid message
        self.link_lost = False      # True after LINK_TIMEOUT_S of silence

    # Send a dict to the vehicle as JSON, silently ignore failures
    async def send(self, data: dict):
        if self.ws and self.connected:
            try:
                await self.ws.send_text(json.dumps(data))
            except Exception:
                self.connected = False

    # Called whenever a valid message arrives; resets the silence timer
    def touch(self):
        self.last_seen = time.time()
        if self.link_lost:
            self.link_lost = False
            log.info("Vehicle link restored")


# Holds every connected UI WebSocket and broadcasts to all of them
class UIPool:
    def __init__(self):
        self.clients: list[WebSocket] = []

    def add(self, ws: WebSocket):
        self.clients.append(ws)
        log.info(f"UI connected ({len(self.clients)} total)")

    def remove(self, ws: WebSocket):
        if ws in self.clients:
            self.clients.remove(ws)
        log.info(f"UI disconnected ({len(self.clients)} total)")

    # Send the same JSON string to every UI; drop dead sockets
    async def broadcast(self, data: dict):
        dead = []
        text = json.dumps(data)
        for c in self.clients:
            try:
                await c.send_text(text)
            except Exception:
                dead.append(c)
        for d in dead:
            self.remove(d)


# Counts sequence gaps to compute message loss rate
class LossCounter:
    def __init__(self):
        self.expected = {}      # (source, type) -> next expected seq
        self.received = 0       # total messages with a seq field
        self.lost = 0           # total seq gaps (skipped numbers)

    # Call on every valid telemetry, event or heartbeat
    def record(self, source: str, msg_type: str, seq: int):
        key = (source, msg_type)
        if key in self.expected:
            gap = seq - self.expected[key]
            if gap > 0:
                self.lost += gap        # skipped seq numbers
                self.received += 1      # this message itself arrived
            elif gap == 0:
                self.received += 1      # perfect, no gap
            # gap < 0 means duplicate or reorder, validator already rejects it
        else:
            self.received += 1          # first message of this key
        self.expected[key] = seq + 1

    # Fraction of messages that never arrived (0.0 = perfect, 1.0 = all lost)
    @property
    def rate(self) -> float:
        total = self.received + self.lost
        return round(self.lost / total, 4) if total > 0 else 0.0

    # Call when the vehicle reconnects so old seq numbers don't cause false gaps
    def reset(self):
        self.expected.clear()
        self.received = 0
        self.lost = 0


# Monitors the vehicle link and measures round-trip latency
class LinkMonitor:
    def __init__(self, vehicle: VehicleConn, ui: UIPool, loss: LossCounter, storage: Optional[Storage] = None):
        self.vehicle = vehicle
        self.ui = ui
        self.loss = loss
        self.storage = storage      # [Part 4] outages are marked in the database
        self._running = False
        self._tasks: list[asyncio.Task] = []    # tracked so they can be cancelled
        self._ping_id = 0
        self._ping_time = 0.0
        self.rtt_ms: Optional[float] = None

    async def start(self):
        self._running = True
        self._tasks.append(asyncio.create_task(self._heartbeat_loop()))
        self._tasks.append(asyncio.create_task(self._ping_loop()))

    def stop(self):
        self._running = False
        for t in self._tasks:
            t.cancel()
        self._tasks.clear()

    # Build the link status message sent to the UI
    def _link_msg(self, status: str) -> dict:
        return Link(status=status, loss_rate=self.loss.rate, rtt_ms=self.rtt_ms).model_dump()

    # Every second: check if data is still arriving
    async def _heartbeat_loop(self):
        while self._running:
            await asyncio.sleep(LINK_CHECK_INTERVAL_S)
            if not self.vehicle.connected:
                continue
            silence = time.time() - self.vehicle.last_seen

            if silence > LINK_TIMEOUT_S and not self.vehicle.link_lost:
                # too long without data -> tell every UI screen
                self.vehicle.link_lost = True
                log.warning(f"LINK_LOST ({silence:.1f}s silence)")
                await self.ui.broadcast(self._link_msg("LINK_LOST"))
                self.mark_outage()                                   # [Part 4]

            elif not self.vehicle.link_lost:
                # everything fine -> send periodic status
                await self.ui.broadcast(self._link_msg("CONNECTED"))

    # Every 2 seconds: send a ping and wait for the pong
    async def _ping_loop(self):
        while self._running:
            await asyncio.sleep(PING_INTERVAL_S)
            if not self.vehicle.connected or self.vehicle.link_lost:
                continue
            self._ping_id += 1
            self._ping_time = time.time()
            await self.vehicle.send({"type": "ping", "id": self._ping_id})

    # [Part 4] Marks the start / end of an outage in the database (document 4.3)
    def mark_outage(self):
        if self.storage:
            self.storage.mark_link("LINK_LOST", loss_rate=self.loss.rate, rtt_ms=self.rtt_ms)

    def mark_restored(self, t: float):
        if self.storage and self.storage.outage_open:
            self.storage.mark_link("CONNECTED", t=t, loss_rate=self.loss.rate, rtt_ms=self.rtt_ms)

    # Called when a pong arrives; computes round-trip time
    def handle_pong(self, pong: Pong):
        if pong.id == self._ping_id and self._ping_time > 0:
            self.rtt_ms = round((time.time() - self._ping_time) * 1000, 1)


# Forwards UI commands to the vehicle, tracks acks, retries STOP
class CommandHandler:
    def __init__(self, vehicle: VehicleConn, ui: UIPool):
        self.vehicle = vehicle
        self.ui = ui
        self.pending: dict[int, dict] = {}      # cmd_id -> info
        self._retry_tasks: dict[int, asyncio.Task] = {}
        self._timeout_tasks: list[asyncio.Task] = []    # tracked for cleanup

    # Send a validated command to the vehicle
    async def send(self, result: Result):
        cmd = result.message
        data = cmd.model_dump()
        cmd_id = cmd.cmd_id

        # remember it so we can match the ack later
        self.pending[cmd_id] = {"data": data, "time": time.time(), "acked": False}
        await self.vehicle.send(data)
        log.info(f"Command sent: {data}")

        # STOP must be repeated until the vehicle confirms
        if hasattr(cmd, "action") and cmd.action == "STOP":
            task = asyncio.create_task(self._retry_stop(cmd_id, data))
            self._retry_tasks[cmd_id] = task

        # after 1 second, warn the UI if still unacked
        t = asyncio.create_task(self._timeout(cmd_id))
        self._timeout_tasks.append(t)

    # Vehicle confirmed a command; stop retrying and tell the UI
    async def handle_ack(self, ack: Ack):
        cmd_id = ack.cmd_id
        if cmd_id in self.pending:
            self.pending[cmd_id]["acked"] = True
        # cancel the STOP retry loop if it was running
        if cmd_id in self._retry_tasks:
            self._retry_tasks.pop(cmd_id).cancel()
        log.info(f"ACK: cmd_id={cmd_id} ok={ack.ok}")
        await self.ui.broadcast(ack.model_dump())

    # Resend STOP every 250 ms until acked (safety-critical)
    async def _retry_stop(self, cmd_id: int, data: dict):
        try:
            while cmd_id in self.pending and not self.pending[cmd_id]["acked"]:
                await asyncio.sleep(STOP_RETRY_S)
                if cmd_id in self.pending and not self.pending[cmd_id]["acked"]:
                    await self.vehicle.send(data)
                    log.debug(f"STOP resent: cmd_id={cmd_id}")
        except asyncio.CancelledError:
            pass

    # Warn the UI if the vehicle did not ack within 1 second
    async def _timeout(self, cmd_id: int):
        await asyncio.sleep(ACK_TIMEOUT_S)
        if cmd_id in self.pending and not self.pending[cmd_id]["acked"]:
            log.warning(f"ACK timeout: cmd_id={cmd_id}")
            await self.ui.broadcast({"type": "ack", "cmd_id": cmd_id, "ok": False, "reason": "timeout"})

    # Remove commands older than 30 seconds so the dict does not grow forever
    def cleanup(self):
        now = time.time()
        for cid in [c for c, v in self.pending.items() if now - v["time"] > PENDING_CLEANUP_S]:
            self.pending.pop(cid, None)
        # also clean up finished timeout tasks
        self._timeout_tasks = [t for t in self._timeout_tasks if not t.done()]

    # Cancel retry loops and return any unacked STOP commands (they must survive reconnect)
    def cancel_all(self) -> list[dict]:
        for task in self._retry_tasks.values():
            task.cancel()
        self._retry_tasks.clear()
        for t in self._timeout_tasks:
            t.cancel()
        self._timeout_tasks.clear()
        # collect unacked STOPs before clearing — doc says STOP is repeated until acked
        unacked_stops = [
            info["data"] for info in self.pending.values()
            if not info["acked"] and info["data"].get("action") == "STOP"
        ]
        self.pending.clear()
        return unacked_stops


# Mirrors the vehicle's FSM phase and records time spent in each one
class PhaseTracker:
    def __init__(self):
        self.current: Optional[Phase] = None
        self.entered_at = 0.0                   # mission time when the current phase started
        self.durations: dict[str, float] = {}   # phase name -> cumulative seconds
        self.mission_start: Optional[float] = None

    # Called on every telemetry; logs a phase transition when it happens
    def update(self, phase: Phase, t: float):
        if self.current is None:
            self.current = phase
            self.entered_at = t
            return
        if phase != self.current:
            spent = t - self.entered_at
            name = self.current.value
            self.durations[name] = self.durations.get(name, 0) + spent
            log.info(f"Phase: {name} -> {phase.value} ({spent:.1f}s)")
            self.current = phase
            self.entered_at = t
            if phase == Phase.ACQUIRE and self.mission_start is None:
                self.mission_start = t

    def summary(self) -> dict:
        return {"phase": self.current.value if self.current else None,
                "mission_start": self.mission_start, "durations": self.durations.copy()}


# Everything the server needs to remember while it runs
class State:
    def __init__(self):
        self.validator = Validator()
        self.vehicle = VehicleConn()
        self.ui = UIPool()
        self.loss = LossCounter()
        self.storage = Storage(os.environ.get("SHERIFF_DB", DB_DEFAULT))       # [Part 4]
        self.monitor = LinkMonitor(self.vehicle, self.ui, self.loss, self.storage)
        self.commands = CommandHandler(self.vehicle, self.ui)
        self.phases = PhaseTracker()
        self.last_telemetry: Optional[dict] = None  # sent to newly connected UIs
        self._cleanup_task: Optional[asyncio.Task] = None
        self.telemetry_count = 0    # used for 10 Hz UI throttling

    # Periodic cleanup of old pending commands
    async def start_cleanup(self):
        self._cleanup_task = asyncio.create_task(self._cleanup_loop())

    async def _cleanup_loop(self):
        while True:
            await asyncio.sleep(PENDING_CLEANUP_S)
            self.commands.cleanup()

    # [Part 4] Mission records follow the acks (document 4.2):
    # START_MISSION acknowledged -> a new mission starts recording; STOP acknowledged -> it is saved.
    async def update_mission(self, action: Optional[str], ok: bool):
        if not ok:
            return
        if action == "START_MISSION" and self.storage.mission_id is None:
            mid = await self.storage.start_mission(time.strftime("mission %Y-%m-%d %H:%M:%S"))
            log.info(f"Mission {mid} started, recording")
        elif action == "STOP" and self.storage.mission_id is not None:
            mid = await self.storage.end_mission("STOPPED")
            log.info(f"Mission {mid} stopped and saved")


# Global state, created at startup
state: Optional[State] = None


@asynccontextmanager
async def lifespan(app: FastAPI):
    global state
    state = State()
    await state.storage.start()         # [Part 4]
    await state.monitor.start()
    await state.start_cleanup()
    log.info("Server started on ws://0.0.0.0:8000")
    yield
    state.monitor.stop()
    if state._cleanup_task:
        state._cleanup_task.cancel()
    await state.storage.stop()          # [Part 4] writes what is left; a running mission is saved as INTERRUPTED
    log.info("Server stopped")


app = FastAPI(title="Project SHERIFF Server", lifespan=lifespan)
add_history_routes(app, lambda: state.storage, lambda: ACCESS_KEY)     # [Part 4] /missions, /ws/replay


# ── Vehicle WebSocket: ws://<ip>:8000/ws/vehicle?key=<SHERIFF_KEY> ──

@app.websocket("/ws/vehicle")
async def vehicle_ws(ws: WebSocket):
    # reject connections from outside the local network or with the wrong key
    client_host = ws.client.host if ws.client else ""
    if not is_local(client_host):
        await ws.close(code=4003, reason="not local")
        log.warning(f"Vehicle rejected: non-local address {client_host}")
        return
    if ws.query_params.get("key", "") != ACCESS_KEY:
        await ws.close(code=4003, reason="bad key")
        log.warning("Vehicle rejected: bad key")
        return

    await ws.accept()
    state.vehicle.ws = ws
    state.vehicle.connected = True
    state.vehicle.touch()
    state.validator.reset_seq()     # new connection -> seq starts over
    state.loss.reset()              # don't count old seq gaps
    unacked_stops = state.commands.cancel_all()  # cancel old retries, keep unacked STOPs
    log.info("Vehicle connected")

    # doc: STOP is repeated until acked — resend on the new connection
    for stop_data in unacked_stops:
        cmd_id = stop_data["cmd_id"]
        state.commands.pending[cmd_id] = {"data": stop_data, "time": time.time(), "acked": False}
        await ws.send_text(json.dumps(stop_data))
        task = asyncio.create_task(state.commands._retry_stop(cmd_id, stop_data))
        state.commands._retry_tasks[cmd_id] = task
        log.info(f"Resent unacked STOP cmd_id={cmd_id} on new connection")
    await state.ui.broadcast(state.monitor._link_msg("CONNECTED"))

    try:
        while True:
            raw = await ws.receive_text()

            # validate first, only touch() if the message is good
            result = state.validator.check_vehicle(raw)
            if not result.ok:
                log.warning(f"Rejected: {result.reason} — {result.detail}")
                continue

            # message is valid -> reset the silence timer
            state.vehicle.touch()

            msg = result.message
            mt = result.msg_type

            # count the seq for loss rate (telemetry, event, heartbeat have seq)
            if mt in ("telemetry", "event", "heartbeat"):
                state.loss.record(msg.source, msg.type, msg.seq)

            # [Part 4] first FRESH message after an outage closes it in the database
            # (resent old events do not count: their t is from inside the outage)
            if mt in ("telemetry", "heartbeat"):
                state.monitor.mark_restored(msg.t)

            if mt == "telemetry":
                state.phases.update(msg.phase, msg.t)
                state.last_telemetry = msg.model_dump()
                state.storage.put_telemetry(msg)                     # [Part 4]

                # 10 Hz throttle: send every Nth telemetry to UI, skip the rest
                state.telemetry_count += 1
                if state.telemetry_count % UI_THROTTLE_EVERY == 0:
                    await state.ui.broadcast(state.last_telemetry)

            elif mt == "event":
                log.info(f"EVENT: {msg.event.value} @ t={msg.t:.1f}s phase={msg.phase.value}")
                state.storage.put_event(msg)                         # [Part 4]
                # events are always sent immediately, never throttled
                await state.ui.broadcast(msg.model_dump())
                # [Part 4] NOTIFY / CAPTURE_LOGGED: "mission closed and saved" (document 4.2)
                if msg.event == EventName.CAPTURE_LOGGED and state.storage.mission_id is not None:
                    mid = await state.storage.end_mission("DONE")
                    log.info(f"Mission {mid} finished with a capture and saved")

            elif mt == "heartbeat":
                log.debug(f"Heartbeat seq={msg.seq} t={msg.t:.1f}")

            elif mt == "ack":
                pending = state.commands.pending.get(msg.cmd_id)                  # [Part 4]
                action = pending["data"].get("action") if pending else None       # [Part 4]
                await state.commands.handle_ack(msg)
                await state.update_mission(action, msg.ok)                        # [Part 4]

            elif mt == "pong":
                state.monitor.handle_pong(msg)

    except WebSocketDisconnect:
        log.warning("Vehicle disconnected")
    except Exception as e:
        log.error(f"Vehicle error: {e}")
    finally:
        # only clear if this is still the active connection (not a stale one)
        if state.vehicle.ws is ws:
            state.vehicle.connected = False
            state.vehicle.ws = None
            await state.ui.broadcast(state.monitor._link_msg("LINK_LOST"))
            state.monitor.mark_outage()                              # [Part 4]


# ── UI WebSocket: ws://<ip>:8000/ws/ui?key=<SHERIFF_KEY> ──

@app.websocket("/ws/ui")
async def ui_ws(ws: WebSocket):
    # reject UI connections from outside the local network or without the key
    client_host = ws.client.host if ws.client else ""
    if not is_local(client_host):
        await ws.close(code=4003, reason="not local")
        log.warning(f"UI rejected: non-local address {client_host}")
        return
    if ws.query_params.get("key", "") != ACCESS_KEY:
        await ws.close(code=4003, reason="bad key")
        log.warning("UI rejected: bad key")
        return

    await ws.accept()
    state.ui.add(ws)

    # send the current state so the new UI is not empty
    link_status = "CONNECTED" if state.vehicle.connected and not state.vehicle.link_lost else "LINK_LOST"
    await ws.send_text(json.dumps(state.monitor._link_msg(link_status)))
    if state.last_telemetry:
        await ws.send_text(json.dumps(state.last_telemetry))

    try:
        while True:
            raw = await ws.receive_text()
            result = state.validator.check_command(raw)

            if not result.ok:
                # bad command -> send a rejection ack if we have a cmd_id
                log.warning(f"Bad command: {result.reason} — {result.detail}")
                ack = state.validator.make_ack(result)
                if ack:
                    await ws.send_text(json.dumps(ack.model_dump()))
                continue

            if not state.vehicle.connected:
                # vehicle is offline -> tell the UI immediately
                await ws.send_text(json.dumps(
                    {"type": "ack", "cmd_id": result.message.cmd_id,
                     "ok": False, "reason": "vehicle_not_connected"}))
                continue

            # valid command and vehicle is online -> forward it
            await state.commands.send(result)

    except WebSocketDisconnect:
        pass
    except Exception as e:
        log.error(f"UI error: {e}")
    finally:
        state.ui.remove(ws)


# ── HTTP endpoints for quick checks ──

# GET /health -> is the server alive
@app.get("/health")
async def health():
    return {
        "server": "running",
        "vehicle": state.vehicle.connected if state else False,
        "link_lost": state.vehicle.link_lost if state else True,
        "ui_clients": len(state.ui.clients) if state else 0,
    }


# GET /status -> detailed state for debugging
@app.get("/status")
async def status():
    return {
        "vehicle": {"connected": state.vehicle.connected, "link_lost": state.vehicle.link_lost},
        "link": {"loss_rate": state.loss.rate, "rtt_ms": state.monitor.rtt_ms},
        "phase": state.phases.summary(),
        "validator": {"accepted": state.validator.accepted, "rejected": state.validator.rejected},
        "ui_clients": len(state.ui.clients),
        "storage": state.storage.stats(),                            # [Part 4]
    }


# python -m server.server
if __name__ == "__main__":
    import uvicorn
    uvicorn.run("server.server:app", host="0.0.0.0", port=8000)
