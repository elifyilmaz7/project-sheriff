# Interactive hardware demo: type commands, the SHERIFF ESP32 moves the motors, servo and buzzer over USB serial
# The console repeats the last drive command every 100 ms (like the Pi will), so the watchdog does not stop the car.
#
#   python hardware/tools/hw_console.py --port COM5      # Windows
#   python hardware/tools/hw_console.py --port /dev/ttyUSB0
#   python hardware/tools/hw_console.py --fake           # without the car
# Then type "help".

import argparse
import json
import math
import sys
import threading
import time

from hw_link import HwLink, find_port, list_ports_text

HELP = """
Driving (m/s, the board limits to 1.5):
  drive <left> <right>   e.g. drive 0.5 0.5 (forward)   drive 0.4 -0.4 (turn in place)   drive 5 5 (limited)
  stop                   speed 0
  pan <deg>              camera angle, + = right, e.g. pan 30   pan -30   pan 100 (limited to 75)
  alert on | off         police LED + buzzer (al)
  estop                  E-STOP: motors off at once (any drive command releases it)
  silence                stop sending commands: the watchdog stops the car by itself
Looking at the board:
  status                 last telemetry: speeds, ToF, battery, watchdog
  watch [s]              print telemetry for a few seconds (default 3)
  selfcheck              SELF_CHECK answer (ToF sensors)
  send <text>            send any line yourself, e.g. send {"vl": 0.3, "vr": 0.3}
  help | quit
"""


class Console:
    def __init__(self, hw):
        self.hw = hw
        self.cmd = {"vl": 0.0, "vr": 0.0, "pan": 0.0, "al": 0}
        self.keep_alive = True
        self._stop = False
        threading.Thread(target=self._sender, daemon=True).start()

    # Repeats the current command every 100 ms while keep_alive is on
    def _sender(self):
        while not self._stop:
            if self.keep_alive:
                self.hw.send(**self.cmd)
            time.sleep(0.1)

    def status(self):
        m = self.hw.latest
        if m is None:
            print("  no telemetry yet")
            return
        tof = ", ".join("none" if d is None else f"{d} mm" for d in m["tof"])
        print(f"  speed    left {m['vl']:+.2f}  right {m['vr']:+.2f} m/s   wheels {m['m4']}")
        print(f"  camera   {m['pan']:+.1f} deg")
        print(f"  ToF      left, middle, right = [{tof}]")
        low = "  LOW: commands are blocked" if m["vbat"] < 10.2 else ""
        print(f"  battery  {m['vbat']:.2f} V{low}")
        print(f"  watchdog {'TRIPPED (motors stopped)' if m['wd'] else 'ok'}   board time {m['ts']} ms")
        print(f"  sending  {json.dumps(self.cmd) if self.keep_alive else 'nothing (silence)'}")

    def watch(self, seconds):
        end = time.monotonic() + seconds
        last = None
        while time.monotonic() < end:
            m = self.hw.latest
            if m is not None and m is not last:
                last = m
                tof = ["-" if d is None else d for d in m["tof"]]
                print(f"  vl {m['vl']:+.2f}  vr {m['vr']:+.2f}  pan {m['pan']:+6.1f}  tof {tof}  "
                      f"bat {m['vbat']:.2f} V  wd {m['wd']}")
            time.sleep(0.05)

    def run(self, line):
        parts = line.split(maxsplit=2)
        if not parts:
            return True
        cmd, args = parts[0].lower(), parts[1:]
        if cmd in ("quit", "exit"):
            return False
        if cmd == "help":
            print(HELP)
        elif cmd == "drive":
            vl, vr = float(args[0]), float(args[1])
            if not (math.isfinite(vl) and math.isfinite(vr)):
                print("  speeds must be numbers")
                return True
            self.cmd.update(vl=vl, vr=vr)
            self.keep_alive = True
            print(f"  sending vl={vl} vr={vr}" + ("  (the board limits it to 1.5)" if max(abs(vl), abs(vr)) > 1.5 else ""))
        elif cmd == "stop":
            self.cmd.update(vl=0.0, vr=0.0)
            self.keep_alive = True
            print("  speed 0")
        elif cmd == "pan":
            deg = float(args[0])
            if not math.isfinite(deg):
                print("  angle must be a number")
                return True
            self.cmd["pan"] = deg
            self.keep_alive = True
            print(f"  camera to {deg} deg" + ("  (the board limits it to +-75)" if abs(deg) > 75 else ""))
        elif cmd == "alert":
            self.cmd["al"] = 1 if args and args[0].lower() == "on" else 0
            self.keep_alive = True
            print(f"  alert {'on' if self.cmd['al'] else 'off'}")
        elif cmd == "estop":
            self.keep_alive = False
            self.cmd.update(vl=0.0, vr=0.0)
            self.hw.send(estop=1)
            print("  E-STOP sent, motors off. Type stop or drive to go on.")
        elif cmd == "silence":
            self.keep_alive = False
            print("  no more commands: the board should stop the motors after its watchdog time (now 3 s)")
            print("  type status in a few seconds to see 'watchdog TRIPPED', type stop to go on")
        elif cmd == "status":
            self.status()
        elif cmd == "watch":
            seconds = float(args[0]) if args else 3.0
            self.watch(max(0.5, min(seconds, 30.0)))
        elif cmd == "selfcheck":
            sc = self.hw.self_check()
            print(f"  {json.dumps(sc)}" if sc else "  no answer in 2 s")
        elif cmd == "send":
            text = line.split(maxsplit=1)[1] if len(parts) > 1 else ""
            self.hw.send_line(text)
            print(f"  sent: {text}")
        else:
            print("  unknown command, type help")
        return True

    def close(self):
        self._stop = True


def main():
    ap = argparse.ArgumentParser(description="SHERIFF hardware demo console")
    ap.add_argument("--port")
    ap.add_argument("--fake", action="store_true", help="use fake_esp32.py instead of the board")
    a = ap.parse_args()

    port = a.port or (None if a.fake else find_port())
    if not a.fake and port is None:
        print("Give the port with --port. Serial ports on this PC:")
        print(list_ports_text())
        return 2

    hw = HwLink(port, fake=a.fake)
    con = Console(hw)
    print(f"Connected to {hw.name}. Type help for the commands, e.g. drive 0.5 0.5")
    try:
        while True:
            try:
                line = input("> ").strip()
            except (EOFError, KeyboardInterrupt):
                break
            try:
                if not con.run(line):
                    break
            except (ValueError, IndexError):
                print("  wrong input, type help")
            except Exception as e:                   # the demo must never close because of a strange input
                print(f"  could not do that: {e}")
    finally:
        con.close()
        hw.close()
        print("motors stopped, bye")
    return 0


if __name__ == "__main__":
    sys.exit(main())
