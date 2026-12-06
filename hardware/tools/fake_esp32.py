# Fake ESP32 that answers like sheriff_son.ino: only for trying hw_console.py and hw_test.py without the car
# Same commands, same telemetry fields, same limits (1.5 m/s, +-75 deg), same watchdog and e-stop behaviour.

import json
import queue
import random
import threading
import time

MAX_SPEED = 1.5
PAN_LIMIT = 75.0
LOW_BATTERY_V = 10.2


class FakeEsp32:
    def __init__(self, battery_v=12.1, period_ms=200, watchdog_ms=3000):
        self.battery_v = battery_v
        self.period = period_ms / 1000
        self.watchdog = watchdog_ms / 1000
        self.target = [0.0, 0.0]
        self.speed = [0.0, 0.0]
        self.pan = 0.0
        self.wd = 0
        self.last_cmd = time.monotonic()
        self.out = queue.Queue()
        self.rx = ""
        self._running = True
        self._emit({"self_check": "PASS", "mode": "HW_FULL_ENC_TOF", "tof_ok": [1, 1, 1]})
        threading.Thread(target=self._loop, daemon=True).start()

    def _emit(self, msg):
        self.out.put((json.dumps(msg) + "\n").encode())

    # serial-like interface
    def write(self, data):
        self.rx += data.decode(errors="replace")
        while "\n" in self.rx:
            line, self.rx = self.rx.split("\n", 1)
            self._handle(line.strip())
        if len(self.rx) > 256:
            self.rx = ""

    def readline(self):
        try:
            return self.out.get(timeout=0.1)
        except queue.Empty:
            return b""

    def close(self):
        self._running = False

    def _handle(self, line):
        if line == "SELF_CHECK":
            self._emit({"self_check": "PASS", "mode": "HW_FULL_ENC_TOF", "tof_ok": [1, 1, 1]})
            return
        try:
            doc = json.loads(line)
        except ValueError:
            return
        if not isinstance(doc, dict):
            return
        if doc.get("estop") == 1 or self.battery_v < LOW_BATTERY_V:
            self.target = [0.0, 0.0]
            return
        # like ArduinoJson is<float>(): a field with the wrong type is ignored
        def num(key, default):
            v = doc.get(key, default)
            return float(v) if isinstance(v, (int, float)) and not isinstance(v, bool) else default
        self.wd = 0
        vl, vr = num("vl", self.target[0]), num("vr", self.target[1])
        self.target = [max(-MAX_SPEED, min(MAX_SPEED, v)) for v in (vl, vr)]
        self.pan = max(-PAN_LIMIT, min(PAN_LIMIT, num("pan", self.pan)))
        self.last_cmd = time.monotonic()

    def _loop(self):
        t0 = time.monotonic()
        while self._running:
            time.sleep(self.period)
            now = time.monotonic()
            if now - self.last_cmd > self.watchdog and not self.wd:
                self.wd = 1
                self.target = [0.0, 0.0]
            for i in range(2):
                self.speed[i] += (self.target[i] - self.speed[i]) * 0.6     # wheels need a moment to speed up
            vl, vr = (round(s + random.gauss(0, 0.01), 2) if abs(s) > 0.02 else 0.0 for s in self.speed)
            tof = [random.choice([None, random.randint(300, 1900)]) for _ in range(3)]
            self._emit({"vl": vl, "vr": vr, "m4": [vl, vl, vr, vr], "pan": round(self.pan, 1), "tof": tof,
                        "vbat": self.battery_v, "wd": self.wd, "ts": int((now - t0) * 1000)})
