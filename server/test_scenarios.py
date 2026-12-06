import argparse
import asyncio
import json
import math
import time
from typing import Optional, Set

import cv2
import numpy as np
import websockets

# Optional: validates packets with Pydantic if server/schemas.py is available
try:
    from schemas import Ack, Event, Telemetry
    HAS_SCHEMAS = True
except ImportError:
    try:
        from server.schemas import Ack, Event, Telemetry
        HAS_SCHEMAS = True
    except ImportError:
        HAS_SCHEMAS = False


UI_CLIENTS: Set = set()
CAM_CLIENTS: Set = set()

STATE = {
    "mission_active": True,
    "vmax": 0.85,
    "capture_dist_m": 0.60,
    "capture_time_s": 3,
    "pan_override_en": False,
    "pan_override_deg": 0.0,
}


def validate_and_dump(model_cls, payload: dict) -> str:
    if HAS_SCHEMAS:
        obj = model_cls.model_validate(payload)
        return obj.model_dump_json()
    return json.dumps(payload)


def make_telemetry(
    seq: int,
    t: float,
    phase: str,
    visible: bool,
    det_source: Optional[str],
    err_x: Optional[float],
    w_px: Optional[float],
    conf: Optional[float],
    target_dist_m: Optional[float],
    pan_deg: float,
    vl: float,
    vr: float,
    tof: list,
    battery_v: float = 12.42,
    wd: int = 0,
    capture_count_s: int = 0,
) -> dict:
    # schemas.py rule: target fields must be null in PATROL and LOST phases
    if phase in ("PATROL", "LOST"):
        visible = False
        det_source = None
        err_x = None
        ex_norm = None
        w_px = None
        conf = None
        heading_err = None
        target_heading = None
    else:
        ex_norm = max(-1.0, min(1.0, err_x / 320.0)) if err_x is not None else None
        heading_err = max(-75.0, min(75.0, pan_deg * 0.65))
        target_heading = max(-180.0, min(180.0, pan_deg))

    vl = max(-1.5, min(1.5, vl))
    vr = max(-1.5, min(1.5, vr))
    pan_deg = max(-75.0, min(75.0, pan_deg))

    return {
        "type": "telemetry",
        "source": "sim",
        "seq": seq,
        "t": round(t, 3),
        "phase": phase,
        "visible": visible,
        "det_source": det_source,
        "err_x": round(err_x, 2) if err_x is not None else None,
        "ex_norm": round(ex_norm, 3) if ex_norm is not None else None,
        "w": round(w_px, 1) if w_px is not None else None,
        "conf": round(conf, 2) if conf is not None else None,
        "target_dist_m": round(target_dist_m, 3) if target_dist_m is not None else None,
        "pan_deg": round(pan_deg, 2),
        "heading_err_deg": round(heading_err, 2) if heading_err is not None else None,
        "target_heading_deg": round(target_heading, 2) if target_heading is not None else None,
        "vl_ref": round(vl, 3),
        "vr_ref": round(vr, 3),
        "vl": round(vl, 3),
        "vr": round(vr, 3),
        "motors_m4": [round(vl, 3), round(vl, 3), round(vr, 3), round(vr, 3)],
        "tof": tof,
        "battery_v": round(battery_v, 2),
        "wd": wd,
        "capture_count_s": capture_count_s,
    }


def make_event(seq: int, t: float, event_name: str, phase: str, data: Optional[dict] = None) -> dict:
    return {
        "type": "event",
        "source": "sim",
        "seq": seq,
        "t": round(t, 3),
        "event": event_name,
        "phase": phase,
        "data": data,
    }


def render_camera_jpeg(pkt: dict, scenario_label: str) -> bytes:
    """Generates a live camera frame with YOLO/Kalman bounding boxes for the VISION PiP window."""
    w, h = 640, 360
    frame = np.zeros((h, w, 3), dtype=np.uint8)
    frame[:] = (26, 21, 18)

    # Ground perspective grid lines
    horizon = 135
    cv2.rectangle(frame, (0, horizon), (w, h), (36, 30, 26), -1)
    for gx in range(-320, 321, 80):
        cv2.line(frame, (w // 2 + gx // 3, horizon), (w // 2 + gx, h), (52, 46, 42), 1)

    # Center optical reticle
    cv2.line(frame, (w // 2 - 18, h // 2), (w // 2 + 18, h // 2), (95, 110, 125), 1)
    cv2.line(frame, (w // 2, h // 2 - 18), (w // 2, h // 2 + 18), (95, 110, 125), 1)

    dist = pkt.get("target_dist_m")
    det = pkt.get("det_source")
    if dist is not None and det in ("YOLO", "KALMAN"):
        err_x = pkt.get("err_x") or 0.0
        cx = int(np.clip(w * 0.5 + err_x, 70, w - 70))
        box_w = int(np.clip(210.0 / max(dist, 0.35), 54, 280))
        box_h = int(np.clip(145.0 / max(dist, 0.35), 40, 200))
        cy = int(np.clip(horizon + 95.0 / max(dist, 0.35), horizon + 20, h - box_h // 2 - 12))

        x0, y0 = cx - box_w // 2, cy - box_h // 2
        x1, y1 = cx + box_w // 2, cy + box_h // 2

        # Target vehicle chassis (orange OUTLAW)
        cv2.rectangle(frame, (x0 + 10, y0 + 12), (x1 - 10, y1 - 10), (35, 115, 230), -1)
        cv2.rectangle(frame, (x0 + 18, y0 + 4), (x1 - 18, y0 + 16), (45, 45, 50), -1)

        # YOLO (green) or KALMAN (amber) detection bounding box
        color = (135, 210, 45) if det == "YOLO" else (48, 180, 240)
        cv2.rectangle(frame, (x0, y0), (x1, y1), color, 2)
        conf = pkt.get("conf") or 0.0
        lbl = f"{det} | {dist:.2f}m | {conf:.2f}"
        cv2.putText(frame, lbl, (x0, max(22, y0 - 8)), cv2.FONT_HERSHEY_SIMPLEX, 0.52, color, 2)
    else:
        scan_x = int((0.5 + 0.44 * math.sin(pkt["t"] * 2.5)) * w)
        cv2.line(frame, (scan_x, 30), (scan_x, h - 30), (210, 140, 60), 2)

    # Top HUD banner
    cv2.putText(
        frame,
        f"SCENARIO: {scenario_label.upper()}  |  PHASE: {pkt['phase']}  |  PAN: {pkt['pan_deg']:+.1f} deg",
        (14, 24),
        cv2.FONT_HERSHEY_SIMPLEX,
        0.52,
        (215, 222, 232),
        1,
    )

    ok, buf = cv2.imencode(".jpg", frame, [cv2.IMWRITE_JPEG_QUALITY, 75])
    return buf.tobytes() if ok else b""


async def broadcast_ui(text_msg: str):
    if not UI_CLIENTS:
        return
    await asyncio.gather(*(ws.send(text_msg) for ws in list(UI_CLIENTS)), return_exceptions=True)


async def broadcast_cam(jpeg_bytes: bytes):
    if not CAM_CLIENTS or not jpeg_bytes:
        return
    await asyncio.gather(*(ws.send(jpeg_bytes) for ws in list(CAM_CLIENTS)), return_exceptions=True)


async def handle_ui_command(websocket, raw_text: str):
    try:
        data = json.loads(raw_text)
    except json.JSONDecodeError:
        return

    msg_type = data.get("type")
    cmd_id = int(data.get("cmd_id", 0))
    reason = None

    if msg_type == "COMMAND":
        action = data.get("action")
        if action == "START_MISSION":
            STATE["mission_active"] = True
            STATE["pan_override_en"] = False
            reason = "START_MISSION"
        elif action == "STOP":
            STATE["mission_active"] = False
            reason = "STOP"
    elif msg_type == "TUNE_PARAMS":
        if data.get("vmax") is not None:
            STATE["vmax"] = float(data["vmax"])
        if data.get("capture_dist_m") is not None:
            STATE["capture_dist_m"] = float(data["capture_dist_m"])
        if data.get("capture_time_s") is not None:
            STATE["capture_time_s"] = int(data["capture_time_s"])
        reason = "TUNE_PARAMS"
    elif msg_type == "SERVO_OVERRIDE":
        STATE["pan_override_en"] = bool(data.get("servo_override_en", False))
        if data.get("servo_override_deg") is not None:
            STATE["pan_override_deg"] = float(data["servo_override_deg"])
        reason = "SERVO_OVERRIDE"
    else:
        return

    ack_payload = {"type": "ack", "cmd_id": cmd_id, "ok": True, "reason": reason}
    await websocket.send(validate_and_dump(Ack, ack_payload))
    print(f"[CMD] {msg_type} (#{cmd_id}) -> ACK OK ({reason})")


async def ws_router(websocket, path=None):
    req_path = path if path is not None else getattr(getattr(websocket, "request", None), "path", "/ws/ui")
    if req_path.startswith("/ws/camera"):
        CAM_CLIENTS.add(websocket)
        print("[WS] Camera PiP connected (/ws/camera)")
        try:
            await websocket.wait_closed()
        finally:
            CAM_CLIENTS.discard(websocket)
            print("[WS] Camera PiP disconnected")
    else:
        UI_CLIENTS.add(websocket)
        print("[WS] C++ UI connected (/ws/ui)")
        try:
            async for message in websocket:
                if isinstance(message, str):
                    await handle_ui_command(websocket, message)
        finally:
            UI_CLIENTS.discard(websocket)
            print("[WS] C++ UI disconnected")


def step_nominal(seq: int, t: float, local_t: float):
    """Scenario 1: Full capture mission (PATROL -> ACQUIRE -> PURSUIT -> APPROACH -> ALIGN -> DOCUMENT -> NOTIFY)."""
    cap_dist = STATE["capture_dist_m"]
    stop_dist = max(0.25, cap_dist - 0.04)
    scale = STATE["vmax"] / 0.85
    c = local_t % 18.0

    if c < 3.0:
        pan = 40.0 * math.sin(t * 1.5)
        return make_telemetry(seq, t, "PATROL", False, None, None, None, None, None, pan, 0.35 * scale, 0.42 * scale, [None, None, None])
    elif c < 5.5:
        p = (c - 3.0) / 2.5
        dist = 1.95 - 0.45 * p
        err_x = 120.0 * (1.0 - p) * math.cos(t * 2.0)
        pan = -err_x * 0.18
        return make_telemetry(seq, t, "ACQUIRE", True, "YOLO", err_x, 95 + 30 * p, 0.84, dist, pan, 0.58 * scale, 0.52 * scale, [None, int(dist * 1000), None])
    elif c < 11.0:
        p = (c - 5.5) / 5.5
        dist = 1.50 - (1.50 - (cap_dist + 0.15)) * p
        err_x = 24.0 * math.sin(t * 1.8) * (1.0 - 0.7 * p)
        pan = -err_x * 0.25
        u = (0.78 - 0.42 * p) * scale
        return make_telemetry(seq, t, "PURSUIT", True, "YOLO", err_x, 125 + 65 * p, 0.93, dist, pan, u + 0.03, u - 0.03, [None, int(dist * 1000), None])
    elif c < 13.5:
        p = (c - 11.0) / 2.5
        dist = (cap_dist + 0.15) - ((cap_dist + 0.15) - stop_dist) * p
        u = 0.25 * (1.0 - p) * scale
        return make_telemetry(seq, t, "APPROACH", True, "YOLO", 3.0 * (1.0 - p), 195.0, 0.96, dist, 0.0, u, u, [None, int(dist * 1000), None])
    elif c < 14.5:
        return make_telemetry(seq, t, "ALIGN", True, "YOLO", 0.0, 205.0, 0.98, stop_dist, 0.0, 0.0, 0.0, [None, int(stop_dist * 1000), None], capture_count_s=1)
    elif c < 15.5:
        return make_telemetry(seq, t, "DOCUMENT", True, "YOLO", 0.0, 205.0, 0.99, stop_dist, 0.0, 0.0, 0.0, [None, int(stop_dist * 1000), None], capture_count_s=2)
    else:
        return make_telemetry(seq, t, "NOTIFY", True, "YOLO", 0.0, 205.0, 0.99, stop_dist, 0.0, 0.0, 0.0, [None, int(stop_dist * 1000), None], capture_count_s=3)


def step_kalman(seq: int, t: float, local_t: float):
    """Scenario 2: Target leaves FOV -> KALMAN prediction -> LOST -> re-acquired by YOLO."""
    c = local_t % 12.0
    if c < 3.5:
        dist = 1.45 - 0.12 * c
        err_x = 18.0 * math.sin(t * 2.0)
        return make_telemetry(seq, t, "PURSUIT", True, "YOLO", err_x, 140.0, 0.92, dist, -6.0, 0.62, 0.58, [None, int(dist * 1000), None])
    elif c < 6.0:
        # Occluded behind obstacle: visible=False while det_source="KALMAN"
        p = (c - 3.5) / 2.5
        dist = 1.03 - 0.10 * p
        err_x = -35.0 * p
        return make_telemetry(seq, t, "PURSUIT", False, "KALMAN", err_x, 145.0, 0.54, dist, 12.0 * p, 0.42, 0.46, [None, None, None])
    elif c < 8.5:
        # Kalman timeout expired -> dropped to LOST phase (target fields null per schemas.py)
        pan = 35.0 * math.sin((c - 6.0) * 3.0)
        return make_telemetry(seq, t, "LOST", False, None, None, None, None, None, pan, 0.25, -0.25, [None, None, None])
    else:
        # Target re-acquired -> ACQUIRE / YOLO
        p = (c - 8.5) / 3.5
        dist = 1.15 - 0.25 * p
        return make_telemetry(seq, t, "ACQUIRE", True, "YOLO", 12.0 * (1.0 - p), 165.0, 0.91, dist, 4.0, 0.50, 0.48, [None, int(dist * 1000), None])


def step_obstacle(seq: int, t: float, local_t: float):
    """Scenario 3: Sudden ToF < 300 mm obstacle detection and emergency stop."""
    c = local_t % 10.0
    if c < 3.5:
        dist = 1.30 - 0.10 * c
        return make_telemetry(seq, t, "PURSUIT", True, "YOLO", 5.0, 150.0, 0.94, dist, 0.0, 0.65, 0.65, [920, int(dist * 1000), 1150])
    elif c < 7.5:
        # Left (-35 deg) and Center (0 deg) ToF dropped below 300 mm -> red warning + full stop
        return make_telemetry(seq, t, "PURSUIT", True, "YOLO", 5.0, 150.0, 0.94, 0.95, 0.0, 0.0, 0.0, [210, 245, 1100])
    else:
        # Obstacle cleared, resuming pursuit
        return make_telemetry(seq, t, "PURSUIT", True, "YOLO", 0.0, 160.0, 0.95, 0.85, 0.0, 0.45, 0.45, [1200, 850, 1350])


def step_watchdog(seq: int, t: float, local_t: float):
    """Scenario 4: Initial wd=1 hardware alert, followed by 3.5 s link silence (LINK_LOST test)."""
    c = local_t % 12.0
    if c < 3.0:
        return make_telemetry(seq, t, "PURSUIT", True, "YOLO", 0.0, 150.0, 0.93, 1.10, 0.0, 0.55, 0.55, [None, 1100, None], wd=0)
    elif c < 5.5:
        # Hardware watchdog bit tripped (1) -> motors commanded to safe stop
        return make_telemetry(seq, t, "PURSUIT", True, "YOLO", 0.0, 150.0, 0.93, 1.10, 0.0, 0.0, 0.0, [None, 1100, None], wd=1)
    elif c < 9.0:
        # Silence telemetry for 3.5 s -> C++ UI triggers LINK_LOST after 3.0 s
        return None
    else:
        # Link restored
        return make_telemetry(seq, t, "ACQUIRE", True, "YOLO", 4.0, 155.0, 0.90, 1.05, 0.0, 0.35, 0.35, [None, 1050, None], wd=0)


async def simulation_loop(selected_scenario: str):
    dt = 1.0 / 30.0
    seq = 0
    t0 = time.monotonic()
    last_phase = ""
    last_wd = 0
    last_obstacle = False

    showcase_plan = [
        ("nominal", 18.0),
        ("kalman", 12.0),
        ("obstacle", 10.0),
        ("watchdog", 12.0),
    ]

    while True:
        loop_start = time.monotonic()
        t = loop_start - t0
        seq += 1

        if selected_scenario == "showcase":
            total_span = sum(dur for _, dur in showcase_plan)
            mod_t = t % total_span
            acc = 0.0
            active_name = "nominal"
            local_t = 0.0
            for name, dur in showcase_plan:
                if mod_t < acc + dur:
                    active_name = name
                    local_t = mod_t - acc
                    break
                acc += dur
        else:
            active_name = selected_scenario
            local_t = t

        if not STATE["mission_active"]:
            pan = STATE["pan_override_deg"] if STATE["pan_override_en"] else 0.0
            pkt = make_telemetry(seq, t, "PATROL", False, None, None, None, None, None, pan, 0.0, 0.0, [None, None, None])
        elif active_name == "nominal":
            pkt = step_nominal(seq, t, local_t)
        elif active_name == "kalman":
            pkt = step_kalman(seq, t, local_t)
        elif active_name == "obstacle":
            pkt = step_obstacle(seq, t, local_t)
        elif active_name == "watchdog":
            pkt = step_watchdog(seq, t, local_t)
        else:
            pkt = step_nominal(seq, t, local_t)

        if pkt is not None:
            if STATE["pan_override_en"]:
                pkt["pan_deg"] = max(-75.0, min(75.0, STATE["pan_override_deg"]))

            # Automatically emit discrete Event packets
            if pkt["phase"] != last_phase:
                ev = make_event(seq, t, "PHASE_CHANGE", pkt["phase"], {"from": last_phase or "INIT", "to": pkt["phase"]})
                await broadcast_ui(validate_and_dump(Event, ev))
                if pkt["phase"] == "NOTIFY":
                    cap_ev = make_event(seq, t, "CAPTURE_LOGGED", "NOTIFY", {"dist_m": pkt["target_dist_m"]})
                    await broadcast_ui(validate_and_dump(Event, cap_ev))
                last_phase = pkt["phase"]

            if pkt["wd"] == 1 and last_wd == 0:
                wd_ev = make_event(seq, t, "WATCHDOG_TRIP", pkt["phase"], {"wd": 1})
                await broadcast_ui(validate_and_dump(Event, wd_ev))
            last_wd = pkt["wd"]

            obs_now = any(v is not None and 0 < v < 300 for v in pkt["tof"])
            if obs_now and not last_obstacle:
                obs_ev = make_event(seq, t, "OBSTACLE_STOP", pkt["phase"], {"tof": pkt["tof"]})
                await broadcast_ui(validate_and_dump(Event, obs_ev))
            last_obstacle = obs_now

            await broadcast_ui(validate_and_dump(Telemetry, pkt))

            # Stream camera frames at ~15 Hz (smooth PiP feed without high CPU load)
            if seq % 2 == 0 and CAM_CLIENTS:
                jpeg = render_camera_jpeg(pkt, active_name)
                await broadcast_cam(jpeg)

        elapsed = time.monotonic() - loop_start
        if elapsed < dt:
            await asyncio.sleep(dt - elapsed)


async def main():
    parser = argparse.ArgumentParser(description="SHERIFF GCS Fake Telemetry & Camera Scenario Server")
    parser.add_argument(
        "--scenario",
        choices=["showcase", "nominal", "kalman", "obstacle", "watchdog"],
        default="showcase",
        help="Test scenario to run (default: showcase)",
    )
    parser.add_argument("--port", type=int, default=8000)
    args = parser.parse_args()

    print("============================================================")
    print(f" SHERIFF Fake Test Server Started | Scenario: {args.scenario.upper()}")
    print(f" Telemetry : ws://localhost:{args.port}/ws/ui")
    print(f" Camera    : ws://localhost:{args.port}/ws/camera")
    print(f" Schema    : {'schemas.py ACTIVE' if HAS_SCHEMAS else 'Standalone JSON'}")
    print("============================================================")

    async with websockets.serve(ws_router, "127.0.0.1", args.port):
        await simulation_loop(args.scenario)


if __name__ == "__main__":
    asyncio.run(main())