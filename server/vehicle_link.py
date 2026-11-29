# Vehicle-side link (Raspberry Pi): sends telemetry/events/heartbeat, relays commands

import asyncio
import inspect
import json
import logging
import os
import time
from collections import OrderedDict, deque
from typing import Any, Awaitable, Callable, Optional, Union

import websockets
from websockets.exceptions import ConnectionClosed

from server.schemas import (
    IMAGE_WIDTH,
    PAN_LIMIT,
    SPEED_LIMIT,
    TOF_MAX,
    Ack,
    Event,
    EventName,
    Heartbeat,
    Phase,
    Pong,
    Telemetry,
)
from server.validator import Validator

logging.basicConfig(
    level=logging.INFO,
    format="%(asctime)s [%(levelname)s] %(message)s",
    datefmt="%H:%M:%S",
)
log = logging.getLogger("sheriff-vehicle")

# Default connection and timing settings
DEFAULT_SERVER_URL = "ws://127.0.0.1:8000/ws/vehicle"
DEFAULT_ACCESS_KEY = os.environ.get("SHERIFF_KEY", "")
DEFAULT_TELEMETRY_HZ = 30.0     # 20-30 Hz per spec
HEARTBEAT_INTERVAL_S = 1.0      # 1 Hz heartbeat
BACKOFF_INITIAL_S = 1.0         # reconnect backoff: 1s, 2s, 4s...
BACKOFF_MAX_S = 16.0
MAX_EVENT_BUFFER = 200          # bounded in-memory queue for offline events
MAX_ACK_CACHE = 256             # remembers recent cmd_ids for duplicate-safe STOP

# Callback types for real or mock onboard modules
SnapshotProvider = Callable[[], dict[str, Any]]
CommandOutcome = tuple[bool, Optional[str]]
CommandCallback = Callable[[Any], Union[CommandOutcome, Awaitable[CommandOutcome]]]


def _clamp(value: float, low: float, high: float) -> float:
    return max(low, min(high, value))


def _sanitize_tof(raw_tof: list[Optional[int]]) -> list[Optional[int]]:
    # Hardware sends -1 or >2000 mm for out-of-range; contract requires None
    cleaned: list[Optional[int]] = []
    for r in raw_tof[:3]:
        if r is None or r < 0 or r > TOF_MAX:
            cleaned.append(None)
        else:
            cleaned.append(int(r))
    while len(cleaned) < 3:
        cleaned.append(None)
    return cleaned


class VehicleLink:
    """Persistent WebSocket client running on the SHERIFF Raspberry Pi."""

    def __init__(
        self,
        get_ctrl: SnapshotProvider,
        get_ip: SnapshotProvider,
        get_hw: SnapshotProvider,
        on_command: CommandCallback,
        server_url: str = DEFAULT_SERVER_URL,
        access_key: str = DEFAULT_ACCESS_KEY,
        telemetry_hz: float = DEFAULT_TELEMETRY_HZ,
        source: str = "sheriff",
        max_event_buffer: int = MAX_EVENT_BUFFER,
    ):
        self.get_ctrl = get_ctrl
        self.get_ip = get_ip
        self.get_hw = get_hw
        self.on_command = on_command

        sep = "&" if "?" in server_url else "?"
        self.ws_url = f"{server_url}{sep}key={access_key}"
        self.telemetry_period = 1.0 / max(1.0, telemetry_hz)
        self.source = source

        self.validator = Validator()
        self._running = False
        self._connected = False
        self._start_time = time.monotonic()

        # Separate monotonic sequence counters per message type
        self._seq = {"telemetry": 0, "event": 0, "heartbeat": 0}

        # Bounded offline buffer for mission events (oldest dropped only if full)
        self._event_buffer: deque[dict] = deque(maxlen=max_event_buffer)

        # Initialized inside run() for Python 3.9 event-loop compatibility
        self._event_ready: Optional[asyncio.Event] = None
        self._send_lock: Optional[asyncio.Lock] = None

        # Recent cmd_id -> (command, Ack dict) for duplicate-safe command handling (e.g. STOP)
        self._ack_cache: OrderedDict[int, tuple[dict, dict]] = OrderedDict()

        # Diagnostics counters
        self.stats = {
            "telemetry_sent": 0,
            "events_sent": 0,
            "events_dropped": 0,
            "heartbeats_sent": 0,
            "commands_handled": 0,
            "reconnects": 0,
        }

    @property
    def connected(self) -> bool:
        return self._connected

    def _next_seq(self, msg_type: str) -> int:
        seq = self._seq[msg_type]
        self._seq[msg_type] += 1
        return seq

    def _mission_time(self, hw: Optional[dict] = None) -> float:
        # Control/HW provides timestamp_ms; fall back to local monotonic clock
        if hw and hw.get("timestamp_ms") is not None:
            return round(max(0.0, float(hw["timestamp_ms"]) / 1000.0), 3)
        return round(time.monotonic() - self._start_time, 3)

    # ── Public API for Control / HW to emit events without blocking ──

    def push_event(
        self,
        event: Union[EventName, str],
        phase: Union[Phase, str],
        t: Optional[float] = None,
        data: Optional[dict] = None,
    ) -> None:
        """Queue a mission event for immediate sending (buffered if offline)."""
        try:
            event_enum = event if isinstance(event, EventName) else EventName(event)
            phase_enum = phase if isinstance(phase, Phase) else Phase(phase)
            msg = Event(
                type="event",
                source=self.source,
                seq=self._next_seq("event"),
                t=self._mission_time(self.get_hw() or {}) if t is None else round(max(0.0, float(t)), 3),  # same clock as telemetry
                event=event_enum,
                phase=phase_enum,
                data=data,
            )
        except Exception as e:
            log.warning(f"Invalid event dropped: {e}")
            return

        if len(self._event_buffer) == self._event_buffer.maxlen:
            self.stats["events_dropped"] += 1
            log.warning("Event buffer full; dropping oldest event")

        self._event_buffer.append(msg.model_dump(mode="json"))
        if self._event_ready is not None:
            self._event_ready.set()

    # ── Telemetry assembly from Control + IP + HW snapshots ──

    def build_telemetry(self) -> Optional[dict]:
        try:
            ctrl = self.get_ctrl() or {}
            ip = self.get_ip() or {}
            hw = self.get_hw() or {}

            raw_phase = ctrl.get("phase", Phase.PATROL)
            phase = raw_phase if isinstance(raw_phase, Phase) else Phase(raw_phase)

            # In PATROL and LOST, target measurements must strictly be null
            no_target_phase = phase in (Phase.PATROL, Phase.LOST)
            visible = False if no_target_phase else bool(ip.get("visible", False))

            if no_target_phase or not visible:
                det_source = None
                err_x = None
                ex_norm = None
                w = None
                conf = None
                target_dist_m = None
                target_heading_deg = None
            else:
                det_source = ip.get("det_source")
                err_x = ip.get("err_x")
                if err_x is None and ip.get("cx") is not None:
                    err_x = float(ip["cx"]) - (IMAGE_WIDTH / 2.0)
                if err_x is not None:
                    err_x = round(_clamp(float(err_x), -IMAGE_WIDTH / 2, IMAGE_WIDTH / 2), 2)

                ex_norm = ip.get("ex_norm")
                if ex_norm is None and err_x is not None:
                    ex_norm = round(_clamp(err_x / (IMAGE_WIDTH / 2.0), -1.0, 1.0), 4)

                w = ip.get("w")
                w = round(_clamp(float(w), 0.0, IMAGE_WIDTH), 2) if w is not None else None

                conf = ip.get("conf")
                conf = round(_clamp(float(conf), 0.0, 1.0), 4) if conf is not None else None

                dist = ctrl.get("target_dist_m")
                target_dist_m = round(max(0.0, float(dist)), 3) if dist is not None else None

                thd = ctrl.get("target_heading_deg", ip.get("target_heading_deg"))
                target_heading_deg = round(_clamp(float(thd), -180.0, 180.0), 2) if thd is not None else None

            vl = round(_clamp(float(hw.get("vl", 0.0)), -SPEED_LIMIT, SPEED_LIMIT), 3)
            vr = round(_clamp(float(hw.get("vr", 0.0)), -SPEED_LIMIT, SPEED_LIMIT), 3)
            raw_m4 = hw.get("motors_m4") or [vl, vl, vr, vr]
            motors_m4 = [round(_clamp(float(v), -SPEED_LIMIT, SPEED_LIMIT), 3) for v in raw_m4[:4]]
            while len(motors_m4) < 4:
                motors_m4.append(0.0)

            pan_deg = round(_clamp(float(hw.get("pan_deg", ctrl.get("pan_deg", 0.0))), -PAN_LIMIT, PAN_LIMIT), 2)
            raw_herr = ctrl.get("heading_err_deg")
            heading_err_deg = round(_clamp(float(raw_herr), -PAN_LIMIT, PAN_LIMIT), 2) if raw_herr is not None else None

            t_val = ctrl.get("t")
            t_sec = round(max(0.0, float(t_val)), 3) if t_val is not None else self._mission_time(hw)

            telemetry = Telemetry(
                type="telemetry",
                source=self.source,
                seq=self._next_seq("telemetry"),
                t=t_sec,
                phase=phase,
                visible=visible,
                det_source=det_source,
                err_x=err_x,
                ex_norm=ex_norm,
                w=w,
                conf=conf,
                target_dist_m=target_dist_m,
                pan_deg=pan_deg,
                heading_err_deg=heading_err_deg,
                target_heading_deg=target_heading_deg,
                vl_ref=round(_clamp(float(ctrl.get("vl_ref", 0.0)), -SPEED_LIMIT, SPEED_LIMIT), 3),
                vr_ref=round(_clamp(float(ctrl.get("vr_ref", 0.0)), -SPEED_LIMIT, SPEED_LIMIT), 3),
                vl=vl,
                vr=vr,
                motors_m4=motors_m4,
                tof=_sanitize_tof(hw.get("tof", [None, None, None])),
                battery_v=round(_clamp(float(hw.get("battery_v", 0.0)), 0.0, 20.0), 2),
                wd=1 if hw.get("wd", 0) else 0,
                capture_count_s=max(0, int(ctrl.get("capture_count_s", 0))),
            )
            return telemetry.model_dump(mode="json")
        except Exception as e:
            log.warning(f"Failed to build telemetry snapshot: {e}")
            return None

    # ── WebSocket send/receive and background loops ──

    async def _send_json(self, ws, payload: dict) -> None:
        text = json.dumps(payload)
        async with self._send_lock:
            await ws.send(text)

    async def _telemetry_loop(self, ws) -> None:
        while self._running:
            t0 = time.monotonic()
            pkt = self.build_telemetry()
            if pkt is not None:
                await self._send_json(ws, pkt)
                self.stats["telemetry_sent"] += 1
            elapsed = time.monotonic() - t0
            await asyncio.sleep(max(0.0, self.telemetry_period - elapsed))

    async def _heartbeat_loop(self, ws) -> None:
        while self._running:
            hb = Heartbeat(
                type="heartbeat",
                source=self.source,
                seq=self._next_seq("heartbeat"),
                t=self._mission_time(self.get_hw() or {}),
            )
            await self._send_json(ws, hb.model_dump(mode="json"))
            self.stats["heartbeats_sent"] += 1
            await asyncio.sleep(HEARTBEAT_INTERVAL_S)

    async def _event_loop(self, ws) -> None:
        # Flushes buffered offline events immediately, then sends new ones as they arrive
        while self._running:
            while self._event_buffer:
                evt = self._event_buffer.popleft()
                try:
                    await self._send_json(ws, evt)
                    self.stats["events_sent"] += 1
                except Exception:
                    # Put back at the front so it is not lost on disconnect
                    self._event_buffer.appendleft(evt)
                    raise
            self._event_ready.clear()
            if not self._event_buffer:
                await self._event_ready.wait()

    def _cache_ack(self, cmd_id: int, cmd_dict: dict, ack_dict: dict) -> None:
        self._ack_cache[cmd_id] = (cmd_dict, ack_dict)
        self._ack_cache.move_to_end(cmd_id)
        while len(self._ack_cache) > MAX_ACK_CACHE:
            self._ack_cache.popitem(last=False)

    async def _handle_incoming(self, ws, raw: str) -> None:
        try:
            data = json.loads(raw)
        except (ValueError, TypeError):
            log.warning("Dropped invalid JSON from server")
            return

        if not isinstance(data, dict):
            log.warning("Dropped non-object JSON from server")
            return

        # 1. Ping -> immediate Pong with same id
        if data.get("type") == "ping":
            ping_id = data.get("id")
            if isinstance(ping_id, int):
                pong = Pong(type="pong", id=ping_id)
                await self._send_json(ws, pong.model_dump(mode="json"))
            return

        # 2. Validate operator command against schemas.py
        result = self.validator.check_command(data)
        if not result.ok:
            log.warning(f"Rejected server command: {result.reason} — {result.detail}")
            ack = self.validator.make_ack(result)
            if ack is not None:
                await self._send_json(ws, ack.model_dump(mode="json"))
            return

        cmd = result.message
        cmd_id = cmd.cmd_id
        cmd_dict = cmd.model_dump(mode="json")

        # 3. Duplicate-safe handling (critical for repeated STOP every 250 ms)
        # only the same command with the same cmd_id is a duplicate; a new command with an old cmd_id runs
        cached = self._ack_cache.get(cmd_id)
        if cached is not None and cached[0] == cmd_dict:
            log.debug(f"Duplicate cmd_id={cmd_id}; resending cached ACK")
            await self._send_json(ws, cached[1])
            return

        # 4. Dispatch to onboard handler (supports both sync and async callbacks)
        try:
            outcome = self.on_command(cmd)
            if inspect.isawaitable(outcome):
                outcome = await outcome
            ok, reason = outcome
        except Exception as e:
            log.error(f"Onboard command handler error for cmd_id={cmd_id}: {e}")
            ok, reason = False, "internal_error"

        ack_dict = Ack(cmd_id=cmd_id, ok=bool(ok), reason=reason).model_dump(mode="json")
        self._cache_ack(cmd_id, cmd_dict, ack_dict)
        self.stats["commands_handled"] += 1
        await self._send_json(ws, ack_dict)

    async def _recv_loop(self, ws) -> None:
        async for raw in ws:
            if isinstance(raw, bytes):
                raw = raw.decode("utf-8", errors="replace")
            await self._handle_incoming(ws, raw)

    # ── Main lifecycle with exponential back-off reconnect ──

    async def run(self) -> None:
        self._running = True
        self._event_ready = asyncio.Event()
        self._send_lock = asyncio.Lock()
        backoff = BACKOFF_INITIAL_S
        first_attempt = True

        while self._running:
            try:
                log.info(f"Connecting to {self.ws_url.split('?')[0]} ...")
                async with websockets.connect(self.ws_url) as ws:
                    self._connected = True
                    backoff = BACKOFF_INITIAL_S
                    if not first_attempt:
                        self.stats["reconnects"] += 1
                    first_attempt = False
                    log.info(f"Connected to server (buffered events: {len(self._event_buffer)})")

                    # Flush any events accumulated while offline
                    if self._event_buffer:
                        self._event_ready.set()

                    tasks = [
                        asyncio.create_task(self._event_loop(ws), name="events"),
                        asyncio.create_task(self._telemetry_loop(ws), name="telemetry"),
                        asyncio.create_task(self._heartbeat_loop(ws), name="heartbeat"),
                        asyncio.create_task(self._recv_loop(ws), name="recv"),
                    ]

                    done, pending = await asyncio.wait(tasks, return_when=asyncio.FIRST_COMPLETED)
                    for task in pending:
                        task.cancel()
                    await asyncio.gather(*pending, return_exceptions=True)

                    # Re-raise unexpected task errors to log and trigger reconnect
                    for task in done:
                        exc = task.exception()
                        if exc and not isinstance(exc, (ConnectionClosed, asyncio.CancelledError)):
                            log.warning(f"Task '{task.get_name()}' ended with error: {exc}")

            except asyncio.CancelledError:
                break
            except ConnectionClosed as e:
                log.warning(f"Connection closed (code={e.code}, reason={e.reason})")
            except OSError as e:
                log.warning(f"Network error: {e}")
            except Exception as e:
                log.error(f"Unexpected link error: {e}")
            finally:
                self._connected = False

            if not self._running:
                break

            log.info(f"Reconnecting in {backoff:.1f}s ...")
            await asyncio.sleep(backoff)
            backoff = min(backoff * 2.0, BACKOFF_MAX_S)

    def stop(self) -> None:
        self._running = False
        if self._event_ready is not None:
            self._event_ready.set()


# ── Standalone mock onboard provider for testing without Pi / Control / HW ──

class MockOnboard:
    """Simulates Control, IP, and HW snapshots so vehicle_link can be tested standalone."""

    def __init__(self):
        self.phase = Phase.PATROL
        self.pan_deg = 0.0
        self.servo_override_en = False
        self.servo_override_deg = 0.0
        self.vmax = 1.5
        self.t0 = time.monotonic()
        self.link: Optional[VehicleLink] = None

    def get_ctrl(self) -> dict:
        if self.phase == Phase.PURSUIT:
            return {
                "phase": self.phase,
                "vl_ref": 0.68,
                "vr_ref": 0.36,
                "heading_err_deg": self.pan_deg,
                "target_dist_m": 1.15,
                "target_heading_deg": None,
                "capture_count_s": 0,
            }
        return {
            "phase": self.phase,
            "vl_ref": 0.0,
            "vr_ref": 0.0,
            "heading_err_deg": 0.0,
            "target_dist_m": None,
            "target_heading_deg": None,
            "capture_count_s": 0,
        }

    def get_ip(self) -> dict:
        if self.phase == Phase.PURSUIT:
            return {
                "visible": True,
                "det_source": "YOLO",
                "err_x": -45.0,
                "w": 120.0,
                "conf": 0.93,
            }
        return {"visible": False, "det_source": None}

    def get_hw(self) -> dict:
        elapsed_ms = int((time.monotonic() - self.t0) * 1000)
        vl = 0.66 if self.phase == Phase.PURSUIT else 0.0
        vr = 0.35 if self.phase == Phase.PURSUIT else 0.0
        pan = self.servo_override_deg if self.servo_override_en else (-12.5 if self.phase == Phase.PURSUIT else 0.0)
        self.pan_deg = pan
        return {
            "vl": vl,
            "vr": vr,
            "motors_m4": [vl, vl, vr, vr],
            "pan_deg": pan,
            "tof": [1900, 1400, 1800],
            "battery_v": 11.4,
            "wd": 0,
            "timestamp_ms": elapsed_ms,
        }

    def handle_command(self, cmd) -> CommandOutcome:
        log.info(f"[MOCK] Executing command: {cmd.model_dump(mode='json')}")
        if cmd.type == "COMMAND":
            if cmd.action == "START_MISSION":
                self.phase = Phase.PURSUIT
                if self.link:
                    self.link.push_event(EventName.TARGET_FOUND, self.phase)
                return True, None
            if cmd.action == "STOP":
                self.phase = Phase.PATROL
                if self.link:
                    self.link.push_event(EventName.PHASE_CHANGE, self.phase)
                return True, None
        elif cmd.type == "TUNE_PARAMS":
            if cmd.vmax is not None:
                self.vmax = cmd.vmax
            return True, None
        elif cmd.type == "SERVO_OVERRIDE":
            self.servo_override_en = cmd.servo_override_en
            if cmd.servo_override_deg is not None:
                self.servo_override_deg = cmd.servo_override_deg
            return True, None
        return False, "unsupported_command"


# python -m server.vehicle_link
if __name__ == "__main__":
    mock = MockOnboard()
    link = VehicleLink(
        get_ctrl=mock.get_ctrl,
        get_ip=mock.get_ip,
        get_hw=mock.get_hw,
        on_command=mock.handle_command,
    )
    mock.link = link

    try:
        asyncio.run(link.run())
    except KeyboardInterrupt:
        link.stop()
        log.info(f"Vehicle link stopped. Stats: {link.stats}")
