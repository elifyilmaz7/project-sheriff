# Automatic hardware test for the SHERIFF ESP32 over USB serial (no Raspberry Pi needed)
#
# Put the car on a box so the wheels are in the air, turn the battery switch on, plug the ESP32 into the PC, then:
#   python hardware/tools/hw_test.py                 # finds the port by itself if only one is plugged in
#   python hardware/tools/hw_test.py --port COM5     # Windows
#   python hardware/tools/hw_test.py --port /dev/ttyUSB0   # Linux
#   python hardware/tools/hw_test.py --fake          # try the test without the car
# After the Pi 4 change (20 ms telemetry, 300 ms watchdog): --period-ms 20 --watchdog-ms 300

import argparse
import sys
import time

from hw_link import HwLink, find_port, list_ports_text

LOW_BATTERY_V = 10.2
results = []


def report(name, ok, detail=""):
    tag = {True: "PASS", False: "FAIL", None: "SKIP"}[ok]
    results.append(ok)
    print(f"[{tag}] {len(results):2}. {name}" + (f"  ({detail})" if detail else ""))


# Sends the same drive command every 100 ms for the given time, like the Pi does
def drive_for(hw, seconds, **cmd):
    end = time.monotonic() + seconds
    while time.monotonic() < end:
        hw.send(**cmd)
        time.sleep(0.1)


def wait_telemetry(hw, seconds):
    t0 = time.monotonic()
    time.sleep(seconds)
    return hw.telemetry_since(t0)


def main():
    ap = argparse.ArgumentParser(description="SHERIFF ESP32 hardware test")
    ap.add_argument("--port")
    ap.add_argument("--fake", action="store_true", help="use fake_esp32.py instead of the board")
    ap.add_argument("--period-ms", type=float, default=200, help="TELEMETRY_PERIOD_MS in the firmware")
    ap.add_argument("--watchdog-ms", type=float, default=3000, help="WATCHDOG_TIMEOUT_MS in the firmware")
    ap.add_argument("--yes", action="store_true", help="do not ask before the motor tests")
    a = ap.parse_args()

    port = a.port or (None if a.fake else find_port())
    if not a.fake and port is None:
        print("Give the port with --port. Serial ports on this PC:")
        print(list_ports_text())
        return 2

    hw = HwLink(port, fake=a.fake)
    print(f"Connected to {hw.name}\n")
    try:
        run(hw, a)
    finally:
        hw.close()

    passed = results.count(True)
    failed = results.count(False)
    skipped = results.count(None)
    print(f"\n{passed} passed, {failed} failed, {skipped} skipped (out of {len(results)})")
    return 0 if failed == 0 else 1


def run(hw, a):
    # 1. telemetry arrives at all
    tel = wait_telemetry(hw, max(1.0, a.period_ms * 5 / 1000))
    report("telemetry arrives", len(tel) > 0, f"{len(tel)} messages")
    if not tel:
        print("No telemetry: check the cable, the port and the baud rate (115200). Stopping.")
        return

    # 2. self check
    sc = hw.self_check()
    if sc is None:
        report("SELF_CHECK answer", False, "no answer in 2 s")
    else:
        report("SELF_CHECK answer", sc.get("self_check") == "PASS", f"{sc.get('self_check')}, tof_ok={sc.get('tof_ok')}")

    # 3. telemetry fields and types
    m = hw.latest
    problems = []
    for key in ("wheel_l", "wheel_r", "motors_m4", "pan_deg", "tof", "battery_v", "wd", "timestamp_ms"):
        if key not in m:
            problems.append(f"missing {key}")
    if not problems:
        if not (isinstance(m["motors_m4"], list) and len(m["motors_m4"]) == 4):
            problems.append("motors_m4 must have 4 values")
        if not (isinstance(m["tof"], list) and len(m["tof"]) == 3):
            problems.append("tof must have 3 values")
        if m["wd"] not in (0, 1):
            problems.append("wd must be 0 or 1")
        if not all(isinstance(m[k], (int, float)) for k in ("wheel_l", "wheel_r", "pan_deg", "battery_v", "timestamp_ms")):
            problems.append("wheel_l, wheel_r, pan_deg, battery_v, timestamp_ms must be numbers")
    report("telemetry format", not problems, ", ".join(problems))

    # 4. telemetry rate
    tel = wait_telemetry(hw, 3.0)
    ts = [x["timestamp_ms"] for x in tel]
    gaps = [b - c for b, c in zip(ts[1:], ts)]
    mean = sum(gaps) / len(gaps) if gaps else 0
    report("telemetry period", gaps and abs(mean - a.period_ms) <= a.period_ms * 0.3,
           f"mean {mean:.0f} ms, expected {a.period_ms:.0f} ms")

    # 5. ToF readings
    bad = [d for x in tel for d in x["tof"] if d is not None and not (0 < d <= 2000)]
    seen = sum(1 for x in tel for d in x["tof"] if d is not None)
    report("ToF values are null or 1..2000 mm", not bad, f"{seen} readings, {len(bad)} wrong")

    # 6. battery
    vbat = hw.latest["battery_v"]
    battery_ok = LOW_BATTERY_V <= vbat <= 13.0
    report("battery voltage", battery_ok, f"{vbat} V (lockout {LOW_BATTERY_V} V)")
    if not battery_ok:
        print("      Below the lockout the firmware blocks every command. Battery switch on?")

    # 7-11 need the battery and moving parts
    names = ["camera pan command and +-75 deg limit", "wheel command is applied, limited to 100 %",
             "E-STOP stops the wheels", "watchdog stops the car when commands stop",
             "bad input does not break the board"]
    if not battery_ok:
        for n in names[:4]:
            report(n, None, "battery below lockout")
    else:
        if not a.yes and not a.fake:
            input("\nWheels must be OFF the ground. Press Enter to start the motor tests...")
        motor_tests(hw, a)

    # 11. bad input (works without battery)
    for line in ("{bad json", "hello", '{"wheel_l": "fast"}', "[1, 2, 3]", "x" * 300):
        hw.send_line(line)
    time.sleep(0.3)
    sc = hw.self_check()
    tel = wait_telemetry(hw, max(0.6, a.period_ms * 3 / 1000))
    report(names[4], sc is not None and len(tel) > 0, "still answers SELF_CHECK and sends telemetry")


def motor_tests(hw, a):
    period = a.period_ms / 1000

    # 7. pan: the board reports the commanded angle, clamped to +-75
    got = {}
    for want in (30, -30, 100, -100):
        hw.send(wheel_l=0, wheel_r=0, pan_deg=want)
        time.sleep(period * 3 + 0.3)
        got[want] = hw.latest["pan_deg"]
    hw.send(wheel_l=0, wheel_r=0, pan_deg=0)
    ok = got[30] == 30 and got[-30] == -30 and got[100] == 75 and got[-100] == -75
    report("camera pan command and +-75 deg limit", ok,
           f"30->{got[30]}, -30->{got[-30]}, 100->{got[100]}, -100->{got[-100]}")

    # 8. wheels turn forward: no encoders, so the board reports the value it applies (open loop)
    t0 = time.monotonic()
    drive_for(hw, 1.0, wheel_l=50, wheel_r=50, pan_deg=0)
    tel = hw.telemetry_since(t0 + 0.5)
    wl = max((x["wheel_l"] for x in tel), default=0)
    wr = max((x["wheel_r"] for x in tel), default=0)
    t0 = time.monotonic()
    drive_for(hw, 1.0, wheel_l=150, wheel_r=150, pan_deg=0)
    tel = hw.telemetry_since(t0 + 0.5)
    top = max((x["wheel_l"] for x in tel), default=0)
    report("wheel command is applied, limited to 100 %", wl == 50 and wr == 50 and top == 100,
           f"50 % -> {wl}/{wr} %, 150 % -> {top} %")

    # 9. e-stop while moving
    hw.send(estop=1)
    t0 = time.monotonic()
    time.sleep(1.0 + period * 2)
    last = hw.telemetry_since(t0 + 0.8)
    stopped = bool(last) and all(abs(x["wheel_l"]) < 1 and abs(x["wheel_r"]) < 1 for x in last)
    report("E-STOP stops the wheels", stopped, "wheels 0 % within 1 s")
    hw.send(estop=0, wheel_l=0, wheel_r=0)

    # 10. watchdog: one drive command, then nothing
    drive_for(hw, 0.5, wheel_l=40, wheel_r=40)
    t0 = time.monotonic()
    time.sleep(a.watchdog_ms / 1000 + 1.0 + period * 2)
    last = hw.telemetry_since(t0 + a.watchdog_ms / 1000 + 0.8)
    tripped = bool(last) and all(x["wd"] == 1 for x in last)
    still = bool(last) and all(abs(x["wheel_l"]) < 1 and abs(x["wheel_r"]) < 1 for x in last)
    report("watchdog stops the car when commands stop", tripped and still,
           f"wd={last[-1]['wd'] if last else '?'} after {a.watchdog_ms:.0f} ms without commands")
    hw.send(wheel_l=0, wheel_r=0)      # clears the watchdog flag


if __name__ == "__main__":
    sys.exit(main())
