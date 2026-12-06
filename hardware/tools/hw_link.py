# Serial link to the SHERIFF ESP32 (sheriff_son.ino): sends JSON commands, reads telemetry and self check lines
# Used by hw_console.py and hw_test.py. With --fake it talks to fake_esp32.py instead of a real board.

import json
import threading
import time
from collections import deque

BAUD = 115200


# Picks the only connected serial port, or returns None if there are none or many
def find_port():
    from serial.tools import list_ports
    ports = [p.device for p in list_ports.comports()]
    return ports[0] if len(ports) == 1 else None


def list_ports_text():
    from serial.tools import list_ports
    ports = list(list_ports.comports())
    if not ports:
        return "  (no serial port found, is the ESP32 plugged in?)"
    return "\n".join(f"  {p.device}  {p.description}" for p in ports)


class HwLink:
    def __init__(self, port=None, fake=False, fake_battery=12.1):
        if fake:
            from fake_esp32 import FakeEsp32
            self.dev = FakeEsp32(battery_v=fake_battery)
            self.name = "fake ESP32"
        else:
            import serial
            self.dev = serial.Serial(port, BAUD, timeout=0.1)
            self.name = port
            time.sleep(2.0)                 # opening the port resets the ESP32, wait for it to boot
            self.dev.reset_input_buffer()

        self.latest = None                  # newest telemetry dict
        self.telemetry = deque(maxlen=500)  # (pc time, telemetry dict)
        self.self_checks = deque(maxlen=20)
        self.other = deque(maxlen=50)       # lines that are not JSON (debug prints)
        self.bad_lines = 0
        self._lock = threading.Lock()
        self._running = True
        self._thread = threading.Thread(target=self._read_loop, daemon=True)
        self._thread.start()

    def _read_loop(self):
        while self._running:
            try:
                raw = self.dev.readline()
            except Exception:
                break
            if not raw:
                continue
            line = raw.decode("utf-8", errors="replace").strip()
            if not line:
                continue
            try:
                msg = json.loads(line)
            except ValueError:
                self.other.append(line)
                continue
            with self._lock:
                if isinstance(msg, dict) and "self_check" in msg:
                    self.self_checks.append((time.monotonic(), msg))
                elif isinstance(msg, dict) and "battery_v" in msg:
                    self.latest = msg
                    self.telemetry.append((time.monotonic(), msg))
                else:
                    self.bad_lines += 1

    def send_line(self, text):
        self.dev.write((text + "\n").encode())

    def send(self, **cmd):
        self.send_line(json.dumps(cmd))

    # Telemetry received after the given pc time
    def telemetry_since(self, t0):
        with self._lock:
            return [m for t, m in self.telemetry if t >= t0]

    # Sends SELF_CHECK and waits for the answer
    def self_check(self, timeout=2.0):
        t0 = time.monotonic()
        self.send_line("SELF_CHECK")
        while time.monotonic() - t0 < timeout:
            with self._lock:
                for t, m in self.self_checks:
                    if t >= t0:
                        return m
            time.sleep(0.05)
        return None

    def close(self):
        self._running = False
        try:
            self.send(wheel_l=0, wheel_r=0, al=0)
        except Exception:
            pass
        self._thread.join(timeout=1)
        self.dev.close()
