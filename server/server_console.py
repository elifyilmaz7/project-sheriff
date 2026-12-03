# Interactive Server demo: the real server.py runs with the fake vehicle, and you type the inputs.
# You act as the operator (commands from the UI) and can also break the link on purpose (loss, wrong messages, silence).
#
# Run from the repository root:
#   python -m server.server_console
# Then type "help" to see the commands.

import asyncio
import json
import logging
import os
import secrets
import tempfile
import time

# own database and port, so it never touches sheriff.db or a running server
os.environ["SHERIFF_DB"] = os.path.join(tempfile.mkdtemp(prefix="sheriff_console_"), "console.db")
os.environ.setdefault("SHERIFF_KEY", secrets.token_hex(8))   # only used inside this program if no key is set
PORT = 8124
KEY = os.environ["SHERIFF_KEY"]

import uvicorn
import websockets

from server import server as srv
from server.mock_sheriff import Faults, MockSheriff

VEHICLE_URL = f"ws://127.0.0.1:{PORT}/ws/vehicle?key={KEY}"
UI_URL = f"ws://127.0.0.1:{PORT}/ws/ui?key={KEY}"

# a short mission (about 8 s) with all 8 phases and one target loss
MISSION = [("PATROL", 1.5), ("ACQUIRE", 0.5), ("PURSUIT", 1.5), ("LOST", 0.7), ("ACQUIRE", 0.3),
           ("PURSUIT", 1.0), ("APPROACH", 1.0), ("ALIGN", 0.5), ("DOCUMENT", 1.0), ("NOTIFY", 0.5)]

HELP = """
Operator commands (sent from the fake UI to the server, the server sends them to the vehicle):
  start                 START_MISSION
  stop                  STOP
  vmax <m/s>            TUNE_PARAMS max speed, e.g. vmax 1.0 (above 1.5 is rejected)
  servo <deg> | off     SERVO_OVERRIDE camera angle, e.g. servo 30 (above 75 is rejected)
  send <json>           any command you write yourself, e.g. send {"cmd_id": 99, "type": "COMMAND", "action": "JUMP"}

Problems on the link (the fake vehicle does them on purpose):
  loss <0..1>           lose this part of the telemetry, e.g. loss 0.1  (loss 0 = off)
  bad <N>               every Nth telemetry has a wrong phase  (bad 0 = off)
  silence <s>           the vehicle sends nothing for s seconds, e.g. silence 5
  noack on | off        the vehicle stops answering STOP, the server keeps repeating it
  reconnect             the vehicle drops the connection and connects again

Looking at the server:
  status                link, loss rate, ping, phase, accepted / rejected messages
  missions              saved missions
  summary <id>          summary of one saved mission
  replay <id>           play a saved mission back through /ws/replay (2x speed)
  help | quit
"""


def now():
    return time.strftime("%H:%M:%S")


def say(text):
    print(f"\n[{now()}] {text}", flush=True)


# Fake operator screen: sends commands and prints what comes back
class UI:
    def __init__(self):
        self.ws = None
        self.cmd_id = 1
        self.last_link = None
        self.acked = set()

    async def connect(self):
        self.ws = await websockets.connect(UI_URL)
        asyncio.create_task(self.read())

    async def read(self):
        try:
            async for raw in self.ws:
                self.show(json.loads(raw))
        except websockets.exceptions.ConnectionClosed:
            pass

    def show(self, m):
        typ = m.get("type")
        if typ == "event":
            extra = f" {m['data']}" if m.get("data") else ""
            say(f"EVENT  {m['event']}  (phase {m['phase']}){extra}")
        elif typ == "ack":
            self.acked.add(m["cmd_id"])
            if m["ok"]:
                say(f"ACK    cmd {m['cmd_id']} OK")
            elif m.get("reason") == "timeout":
                say(f"ACK    cmd {m['cmd_id']} not confirmed within 1 s (a STOP keeps being repeated)")
            else:
                say(f"ACK    cmd {m['cmd_id']} REJECTED: {m.get('reason')}")
        elif typ == "link" and m["status"] != self.last_link:
            self.last_link = m["status"]
            say(f"LINK   {m['status']}")

    async def send(self, cmd):
        if "cmd_id" not in cmd:
            cmd = {"cmd_id": self.cmd_id, **cmd}
            self.cmd_id += 1
        await self.ws.send(json.dumps(cmd))
        print(f"  sent: {json.dumps(cmd)}")
        return cmd.get("cmd_id")


class Console:
    def __init__(self):
        self.ui = UI()
        self.faults = Faults()
        self.car = None

    async def start_vehicle(self):
        self.car = MockSheriff(VEHICLE_URL, scenario=MISSION, faults=self.faults)
        await self.car.start()
        await asyncio.wait_for(self.car.connected.wait(), 5)

    def status(self):
        s = srv.state
        tel = s.last_telemetry or {}
        phase = getattr(tel.get("phase"), "value", tel.get("phase"))
        rejected = {k: n for k, n in s.validator.rejected.items() if n}
        rtt = f"{s.monitor.rtt_ms} ms" if s.monitor.rtt_ms is not None else "-"
        stops = sum(1 for c in self.car.commands if c.get("action") == "STOP")
        print(f"  link:      {'LINK_LOST' if s.vehicle.link_lost or not s.vehicle.connected else 'CONNECTED'}"
              f"   loss {s.loss.rate * 100:.1f} % (since the vehicle connected)   ping {rtt}")
        print(f"  vehicle:   phase {phase}   vl {tel.get('vl')}  vr {tel.get('vr')} m/s"
              f"   pan {tel.get('pan_deg')} deg   battery {tel.get('battery_v')} V")
        print(f"  messages:  accepted {s.validator.accepted}   rejected {sum(rejected.values())} {rejected or ''}")
        print(f"  mission:   {'recording mission ' + str(s.storage.mission_id) if s.storage.mission_id else 'none running'}")
        print(f"  vehicle got STOP {stops} times, settings now: {self.car.params or '-'}"
              f"{', servo ' + str(self.car.servo_override) if self.car.servo_override is not None else ''}")

    async def missions(self):
        rows = await srv.state.storage.list_missions()
        if not rows:
            print("  no missions yet, type start")
        for r in rows:
            print(f"  mission {r['id']}: {r['status']:11} {r['telemetry_count']} telemetry, {r['event_count']} events")

    async def summary(self, mid):
        s = await srv.state.storage.mission_summary(mid)
        if s is None:
            print("  no such mission")
            return
        print(f"  status {s['status']}, {s['duration_s']} s, {s['telemetry_count']} telemetry at {s['rate_hz']} Hz")
        print(f"  captures {s['captures']}, target losses {s['target_losses']}, capture time {s['capture_time_s']} s")
        print(f"  link loss {s['link_loss_rate'] * 100:.1f} %, outages {s['link_outages']} ({s['link_outage_s']} s)")
        print(f"  time per phase: {s['phase_time_s']}")

    async def replay(self, mid):
        url = f"ws://127.0.0.1:{PORT}/ws/replay/{mid}?key={KEY}&speed=2"
        count, t0 = {}, time.monotonic()
        try:
            async with websockets.connect(url) as ws:
                async for raw in ws:
                    m = json.loads(raw)
                    count[m["type"]] = count.get(m["type"], 0) + 1
                    if m["type"] == "event":
                        print(f"  replay: {m['event']} at t={m['t']}")
        except websockets.exceptions.ConnectionClosed as e:
            if e.rcvd and e.rcvd.code == 4004:
                print("  no such mission")
                return
        print(f"  replay finished in {time.monotonic() - t0:.1f} s: {count}")

    async def run(self, line):
        parts = line.split(maxsplit=1)
        if not parts:
            return True
        cmd, arg = parts[0].lower(), (parts[1] if len(parts) > 1 else "")
        f = self.faults
        if cmd in ("quit", "exit"):
            return False
        if cmd == "help":
            print(HELP)
        elif cmd == "start":
            await self.ui.send({"type": "COMMAND", "action": "START_MISSION"})
        elif cmd == "stop":
            await self.ui.send({"type": "COMMAND", "action": "STOP"})
        elif cmd == "vmax":
            await self.ui.send({"type": "TUNE_PARAMS", "vmax": float(arg)})
        elif cmd == "servo":
            if arg == "off":
                await self.ui.send({"type": "SERVO_OVERRIDE", "servo_override_en": False})
            else:
                await self.ui.send({"type": "SERVO_OVERRIDE", "servo_override_en": True, "servo_override_deg": float(arg)})
        elif cmd == "send":
            try:
                data = json.loads(arg)
            except ValueError:
                await self.ui.ws.send(arg)
                print("  sent text that is not JSON; the server drops it (no cmd_id, so no ack)")
                return True
            cid = await self.ui.send(data)
            await asyncio.sleep(0.5)
            if cid is None or cid not in self.ui.acked:
                print("  no ack: without a valid cmd_id the server cannot answer, it drops the message")
        elif cmd == "loss":
            f.drop = float(arg)
            print(f"  vehicle now loses {f.drop * 100:.0f} % of its telemetry")
        elif cmd == "bad":
            f.bad_phase_every = int(arg)
            print(f"  every {f.bad_phase_every}th telemetry is wrong" if f.bad_phase_every else "  wrong messages off")
        elif cmd == "silence":
            f.silence_after, f.silence_for = self.car.t(), float(arg)
            print(f"  vehicle is silent for {arg} s (LINK_LOST should come after 3 s)")
        elif cmd == "noack":
            if arg == "on":
                f.no_ack.add("STOP")
                print("  vehicle will not answer STOP; type stop, then status to see how often it arrived")
            else:
                f.no_ack.discard("STOP")
                print("  vehicle answers STOP again")
        elif cmd == "reconnect":
            await self.car.conn.close()
            print("  vehicle dropped the connection, it connects again in 0.5 s")
        elif cmd == "status":
            self.status()
        elif cmd == "missions":
            await self.missions()
        elif cmd == "summary":
            await self.summary(int(arg))
        elif cmd == "replay":
            await self.replay(int(arg))
        elif cmd == "wait":
            await asyncio.sleep(float(arg))
        else:
            print("  unknown command, type help")
        return True


async def main():
    logging.getLogger("sheriff-server").setLevel(logging.ERROR)   # only this program prints
    server = uvicorn.Server(uvicorn.Config(srv.app, host="127.0.0.1", port=PORT, log_level="error"))
    task = asyncio.create_task(server.serve())
    while not server.started:
        await asyncio.sleep(0.05)

    con = Console()
    await con.ui.connect()
    await con.start_vehicle()
    print(f"Server running on port {PORT}, fake vehicle connected (30 telemetry per second).")
    print('Type "help" for the commands, "start" to begin a mission.')

    try:
        while True:
            line = await asyncio.to_thread(input, "> ")
            try:
                if not await con.run(line.strip()):
                    break
            except (ValueError, IndexError, AttributeError):
                print("  wrong input, type help")
    except (EOFError, KeyboardInterrupt):
        pass
    finally:
        await con.car.stop()
        server.should_exit = True
        await task
        print("bye")


if __name__ == "__main__":
    asyncio.run(main())
