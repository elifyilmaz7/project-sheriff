# Server module demo: the real server.py runs with the fake vehicle (mock_sheriff.py) and a small fake UI.
# Six scenarios follow the Server tests in the documentation (SRV-T1 ... SRV-T6), each one ends with a plot.
#
# Run from the repository root (takes about one minute):
#   python -m server.server_demo           # opens the plots one by one (close a window for the next one)
#   python -m server.server_demo --save    # saves them as PNG files in server/demo_plots instead

import argparse
import asyncio
import json
import logging
import os
import secrets
import tempfile
import time
from pathlib import Path

# the demo uses its own database and port, so it never touches sheriff.db or a running server
DEMO_DIR = tempfile.mkdtemp(prefix="sheriff_demo_")
os.environ["SHERIFF_DB"] = os.path.join(DEMO_DIR, "demo.db")
os.environ.setdefault("SHERIFF_KEY", secrets.token_hex(8))   # only used inside this demo if no key is set
PORT = 8123
KEY = os.environ["SHERIFF_KEY"]

import matplotlib.pyplot as plt
import uvicorn
import websockets

from server import server as srv
from server.mock_sheriff import Faults, MockSheriff

VEHICLE_URL = f"ws://127.0.0.1:{PORT}/ws/vehicle?key={KEY}"
UI_URL = f"ws://127.0.0.1:{PORT}/ws/ui?key={KEY}"

# a short mission (about 8 s) with all 8 phases and one target loss
SHORT_MISSION = [("PATROL", 1.5), ("ACQUIRE", 0.5), ("PURSUIT", 1.5), ("LOST", 0.7), ("ACQUIRE", 0.3),
                 ("PURSUIT", 1.0), ("APPROACH", 1.0), ("ALIGN", 0.5), ("DOCUMENT", 1.0), ("NOTIFY", 0.5)]
PHASES = ["PATROL", "ACQUIRE", "PURSUIT", "LOST", "APPROACH", "ALIGN", "DOCUMENT", "NOTIFY"]


# Fake operator screen: connects like the real UI, keeps every message with its arrival time
class FakeUI:
    def __init__(self):
        self.msgs = []
        self.ws = None
        self.t0 = time.monotonic()
        self.next_id = 1
        self._task = None

    async def connect(self):
        self.ws = await websockets.connect(UI_URL)
        self._task = asyncio.create_task(self._read())

    async def _read(self):
        try:
            async for raw in self.ws:
                self.msgs.append((self.now(), json.loads(raw)))
        except websockets.exceptions.ConnectionClosed:
            pass

    def now(self):
        return time.monotonic() - self.t0

    # starts a new time window for the next scenario
    def restart(self):
        self.msgs = []
        self.t0 = time.monotonic()

    # sends a command and returns its cmd_id
    async def send(self, cmd):
        cmd = {"cmd_id": self.next_id, **cmd}
        self.next_id += 1
        await self.ws.send(json.dumps(cmd))
        return cmd["cmd_id"], self.now()

    def of_type(self, typ):
        return [(t, m) for t, m in self.msgs if m.get("type") == typ]

    async def close(self):
        await self.ws.close()
        await self._task


# Runs the fake vehicle for a while, calling sample() every 0.1 s
async def run_vehicle(seconds, faults=None, scenario=None, sample=None, during=None):
    car = MockSheriff(VEHICLE_URL, scenario=scenario or SHORT_MISSION, faults=faults or Faults(), seed=1)
    await car.start()
    await asyncio.wait_for(car.connected.wait(), 5)
    await asyncio.sleep(0.3)
    start = time.monotonic()
    if during:
        asyncio.create_task(during(car))
    while time.monotonic() - start < seconds:
        if sample:
            sample(time.monotonic() - start)
        await asyncio.sleep(0.1)
    await car.stop()
    await asyncio.sleep(0.5)   # let the server notice the disconnect
    return car


def style(ax):
    ax.grid(alpha=0.3)


# 1) SRV-T5 + storage: START_MISSION from the UI, the mission runs, CAPTURE_LOGGED saves it
async def mission_scenario(ui):
    ui.restart()
    acks = {}

    async def start(car):
        cid, t = await ui.send({"type": "COMMAND", "action": "START_MISSION"})
        acks["sent"] = t

    await run_vehicle(10, during=start)
    tel = ui.of_type("telemetry")
    events = ui.of_type("event")
    mid = (await srv.state.storage.list_missions())[0]["id"]
    summary = await srv.state.storage.mission_summary(mid)

    fig, (a1, a2) = plt.subplots(2, 1, figsize=(10, 7), sharex=True)
    a1.step([t for t, _ in tel], [PHASES.index(m["phase"]) for _, m in tel], where="post")
    a1.set_yticks(range(len(PHASES)), PHASES)
    a1.set(title="1. Mission: START_MISSION from the UI, telemetry and events reach the UI, mission is saved")
    a2.plot([t for t, _ in tel], [m["vl"] for _, m in tel], label="vl (m/s)")
    a2.plot([t for t, _ in tel], [m["vr"] for _, m in tel], label="vr (m/s)")
    a2.set(xlabel="time at the UI (s)")
    for ax in (a1, a2):
        ax.axvline(acks["sent"], color="k", ls="--")
        for t, m in events:
            if m["event"] in ("TARGET_FOUND", "TARGET_LOST", "CAPTURE_LOGGED"):
                ax.axvline(t, color="r", alpha=0.4)
        style(ax)
    a1.text(acks["sent"], 7.3, " START_MISSION", fontsize=8)
    for t, m in events:
        if m["event"] in ("TARGET_FOUND", "TARGET_LOST", "CAPTURE_LOGGED"):
            a1.text(t, 6.3, " " + m["event"], fontsize=8, color="r", rotation=90, va="top")
    a2.legend(loc="upper left")
    text = (f"saved mission {mid}: status {summary['status']}, {summary['telemetry_count']} telemetry, "
            f"{summary['captures']} capture, {summary['target_losses']} target loss, "
            f"{summary['rate_hz']} Hz, final phase {summary['final_phase']}")
    fig.text(0.01, 0.005, text, fontsize=9)
    print("  " + text)
    return fig, mid


# 2) SRV-T1: wrong messages are rejected, good ones go through
async def validation_scenario(ui):
    times, accepted, rejected = [], [], []
    v = srv.state.validator
    base_ok, base_bad = v.accepted, sum(v.rejected.values())

    def sample(t):
        times.append(t)
        accepted.append(v.accepted - base_ok)
        rejected.append(sum(v.rejected.values()) - base_bad)

    faults = Faults(bad_phase_every=10, out_of_range_every=15, bad_seq_every=25)
    await run_vehicle(5, faults=faults, sample=sample)
    reasons = {k: n for k, n in v.rejected.items() if n}

    fig, (a1, a2) = plt.subplots(1, 2, figsize=(12, 5))
    a1.plot(times, accepted, label="accepted")
    a1.plot(times, rejected, label="rejected")
    a1.set(title="2. Validation: the vehicle sends some wrong messages", xlabel="time (s)", ylabel="messages")
    a1.legend()
    a2.bar(list(reasons), list(reasons.values()), color="tab:orange")
    a2.set(title="Why they were rejected")
    a2.tick_params(axis="x", rotation=20)
    style(a1)
    style(a2)
    print(f"  accepted {accepted[-1]}, rejected {rejected[-1]}: {reasons}")
    return fig


# 3) SRV-T2: 10 % of the telemetry is lost on the way, the server measures it from seq
async def loss_scenario(ui):
    times, rates, rtts = [], [], []

    def sample(t):
        times.append(t)
        rates.append(srv.state.loss.rate * 100)
        rtts.append(srv.state.monitor.rtt_ms)

    await run_vehicle(8, faults=Faults(drop=0.1), sample=sample)

    fig, (a1, a2) = plt.subplots(2, 1, figsize=(10, 6), sharex=True)
    a1.plot(times, rates)
    a1.axhline(10, color="r", ls="--", label="real loss 10 %")
    a1.set(title="3. Message loss: 10 % of the telemetry never arrives", ylabel="loss measured (%)", ylim=(0, 20))
    a1.legend()
    a2.plot(times, [r if r is not None else float("nan") for r in rtts], color="g")
    a2.set(ylabel="ping time, rtt (ms)", xlabel="time (s)")
    style(a1)
    style(a2)
    print(f"  measured loss {rates[-1]:.1f} %")
    return fig


# 4) SRV-T4: the vehicle goes silent for 5 s, the server reports LINK_LOST, then the link comes back
async def link_cut_scenario(ui):
    ui.restart()
    silence_from, silence_for = 3.0, 5.0
    car_start = {}

    async def mark(car):
        car_start["t"] = ui.now() - car.t()

    await run_vehicle(11, faults=Faults(silence_after=silence_from, silence_for=silence_for), during=mark)
    end = ui.now() - 0.5                       # the vehicle program closes here, later marks are not the test
    s0 = car_start["t"] + silence_from
    tel = [t for t, _ in ui.of_type("telemetry")]
    links = [(t, 1 if m["status"] == "CONNECTED" else 0) for t, m in ui.of_type("link") if t < end]
    lost_at = next((t for t, up in links if not up and t > s0), None)
    last_msg = max((t for t in tel if lost_at and t < lost_at), default=s0)   # last telemetry before the cut

    fig, (a1, a2) = plt.subplots(2, 1, figsize=(10, 6), sharex=True)
    bins = [i * 0.25 for i in range(int(max(tel) / 0.25) + 2)]
    a1.hist(tel, bins=bins, color="tab:blue")
    a1.set(title="4. Link cut: the vehicle is silent for 5 s", ylabel="telemetry per 0.25 s")
    a2.step([t for t, _ in links], [up for _, up in links], where="post", color="k")
    a2.set_yticks([0, 1], ["LINK_LOST", "CONNECTED"])
    a2.set(xlabel="time at the UI (s)")
    for ax in (a1, a2):
        ax.axvspan(s0, s0 + silence_for, color="red", alpha=0.1)
        style(ax)
    if lost_at:
        a2.annotate(f"LINK_LOST {lost_at - last_msg:.2f} s after the last message", (lost_at, 0),
                    (lost_at + 0.3, 0.4), arrowprops={"arrowstyle": "->"})
        print(f"  LINK_LOST {lost_at - last_msg:.2f} s after the last message")
    return fig


# 5) SRV-T5: all four command types get an ack; STOP is repeated every 250 ms until it is acked
async def command_scenario(ui):
    ui.restart()
    sent = {}

    async def commands(car):
        await asyncio.sleep(0.3)
        for name, cmd in [("START_MISSION", {"type": "COMMAND", "action": "START_MISSION"}),
                          ("TUNE_PARAMS", {"type": "TUNE_PARAMS", "vmax": 1.0, "capture_dist_m": 0.5}),
                          ("SERVO_OVERRIDE", {"type": "SERVO_OVERRIDE", "servo_override_en": True,
                                              "servo_override_deg": 30.0}),
                          ("STOP", {"type": "COMMAND", "action": "STOP"})]:
            cid, t = await ui.send(cmd)
            sent[cid] = (name, t)
            await asyncio.sleep(0.4)

    await run_vehicle(2.5, during=commands)
    acks = {m["cmd_id"]: t for t, m in ui.of_type("ack") if m.get("ok")}
    names = [sent[c][0] for c in sent]
    delays = [(acks[c] - sent[c][1]) * 1000 if c in acks else float("nan") for c in sent]

    # second vehicle never acks STOP, so the server keeps sending it
    ui.restart()
    stops = {}

    async def stop_only(car):
        stops["car"] = car
        await asyncio.sleep(0.3)
        cid, t = await ui.send({"type": "COMMAND", "action": "STOP"})
        stops["sent"], stops["id"] = t, cid
        stops["car_t0"] = ui.now() - car.t()

    car = await run_vehicle(2.5, faults=Faults(no_ack={"STOP"}), during=stop_only)
    arrivals = [c["t"] + stops["car_t0"] - stops["sent"] for c in car.commands if c.get("action") == "STOP"]

    fig, (a1, a2) = plt.subplots(1, 2, figsize=(12, 5))
    a1.bar(names, delays, color="tab:green")
    a1.set(title="5. Commands from the UI: time until the ack comes back", ylabel="ms")
    a1.tick_params(axis="x", rotation=15)
    a2.eventplot([arrivals], colors="tab:red")
    a2.set(title=f"STOP not acked: the vehicle got it {len(arrivals)} times", xlabel="seconds after the UI sent STOP",
           yticks=[])
    style(a1)
    style(a2)
    print(f"  ack times (ms): {dict(zip(names, [round(d) for d in delays]))}")
    print(f"  unacked STOP arrived {len(arrivals)} times in {arrivals[-1]:.2f} s")

    # a normal vehicle connects and acks the STOP the server still holds, so nothing is left pending
    await run_vehicle(0.5)
    return fig


# 6) SRV-T6: the saved mission is played back through /ws/replay at 2x speed
async def replay_scenario(mid, speed=2):
    t0 = time.monotonic()
    got = []
    async with websockets.connect(f"ws://127.0.0.1:{PORT}/ws/replay/{mid}?key={KEY}&speed={speed}") as ws:
        try:
            async for raw in ws:
                got.append((time.monotonic() - t0, json.loads(raw)))
        except websockets.exceptions.ConnectionClosed:
            pass
    tel = [(t, m) for t, m in got if m.get("type") == "telemetry"]
    summary = await srv.state.storage.mission_summary(mid)

    fig, (a1, a2) = plt.subplots(1, 2, figsize=(12, 5))
    a1.plot([m["t"] for _, m in tel], [m["vl"] for _, m in tel], label="vl")
    a1.plot([m["t"] for _, m in tel], [m["vr"] for _, m in tel], label="vr")
    a1.set(title=f"6. Replay of mission {mid}: {len(tel)} of {summary['telemetry_count']} telemetry back",
           xlabel="vehicle time in the message (s)", ylabel="m/s")
    a1.legend()
    a2.plot([m["t"] - tel[0][1]["t"] for _, m in tel], [t - tel[0][0] for t, _ in tel], label=f"replay ({speed}x)")
    end = tel[-1][1]["t"] - tel[0][1]["t"]
    a2.plot([0, end], [0, end], "k--", label="real time")
    a2.set(title="Replay speed", xlabel="mission time (s)", ylabel="replay time (s)")
    a2.legend()
    style(a1)
    style(a2)
    print(f"  replayed {len(got)} messages ({len(tel)} telemetry) in {got[-1][0]:.1f} s")
    return fig


async def run_all():
    logging.getLogger("sheriff-server").setLevel(logging.ERROR)   # keep the terminal readable
    server = uvicorn.Server(uvicorn.Config(srv.app, host="127.0.0.1", port=PORT, log_level="error"))
    task = asyncio.create_task(server.serve())
    while not server.started:
        await asyncio.sleep(0.05)
    print(f"server running on port {PORT}, database {os.environ['SHERIFF_DB']}")

    ui = FakeUI()
    await ui.connect()
    figs = []
    try:
        print("1/6 mission (START_MISSION, telemetry, events, saving)")
        fig, mid = await mission_scenario(ui)
        figs.append(("1_mission", fig))
        print("2/6 validation of wrong messages")
        figs.append(("2_validation", await validation_scenario(ui)))
        print("3/6 message loss")
        figs.append(("3_loss", await loss_scenario(ui)))
        print("4/6 link cut")
        figs.append(("4_link_cut", await link_cut_scenario(ui)))
        print("5/6 commands and STOP repeat")
        figs.append(("5_commands", await command_scenario(ui)))
        print("6/6 replay")
        figs.append(("6_replay", await replay_scenario(mid)))
    finally:
        await ui.close()
        server.should_exit = True
        await task
    return figs


def main():
    ap = argparse.ArgumentParser(description="Server module demo with the fake vehicle")
    ap.add_argument("--save", action="store_true", help="save PNG files instead of showing windows")
    args = ap.parse_args()

    figs = asyncio.run(run_all())
    out = Path(__file__).resolve().parent / "demo_plots"
    for name, fig in figs:
        fig.tight_layout(rect=(0, 0.03, 1, 1))
        if args.save:
            out.mkdir(exist_ok=True)
            fig.savefig(out / f"{name}.png", dpi=120)
            print(f"saved {out / name}.png")
    if not args.save:
        plt.show()   # all windows open together


if __name__ == "__main__":
    main()
