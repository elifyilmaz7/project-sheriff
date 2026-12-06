# Tests for the C++ validator.
# The test builds validator_cli with g++, sends it messages and checks its answers.
#
# Run from the server folder:   python -m pytest tests -q

import json
import shutil
import subprocess
import sys
from pathlib import Path

import pytest

SERVER = Path(__file__).resolve().parents[1]
EXE = SERVER / "build" / ("validator_cli.exe" if sys.platform == "win32" else "validator_cli")


@pytest.fixture(scope="session")
def program():
    # use the program built with CMake (cmake --build server/build) if it is there
    import os
    base = Path(os.environ.get("SHERIFF_BUILD_DIR") or SERVER / "build")
    for folder in (base, base / "Release", base / "Debug"):
        for name in ("validator_cli.exe", "validator_cli"):
            if (folder / name).is_file():
                return folder / name
    have_json = any((SERVER / d / "nlohmann" / "json.hpp").is_file() for d in (".", "third_party"))
    if shutil.which("g++") is None or not have_json:
        pytest.fail("validator_cli is not built. From the repository root run:\n"
                    "  cmake -S server -B server/build\n  cmake --build server/build --config Release",
                    pytrace=False)
    EXE.parent.mkdir(exist_ok=True)
    # .h and .cpp files are in the server folder; json.hpp may be in third_party/
    includes = ["-I", str(SERVER)]
    if (SERVER / "third_party").exists():
        includes += ["-I", str(SERVER / "third_party")]
    subprocess.run(
        ["g++", "-std=c++17", *includes,
         str(SERVER / "validator.cpp"), str(SERVER / "validator_cli.cpp"), "-o", str(EXE)],
        check=True,
    )
    return EXE


class Validator:
    """Talks to one running validator_cli; each Validator has its own counters and seq history."""

    def __init__(self, exe):
        self.p = subprocess.Popen([str(exe)], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)

    def send(self, line):
        self.p.stdin.write(line + "\n")
        self.p.stdin.flush()
        return json.loads(self.p.stdout.readline())

    def vehicle(self, msg):
        return self.send("vehicle " + (msg if isinstance(msg, str) else json.dumps(msg)))

    def command(self, msg):
        return self.send("command " + json.dumps(msg))

    def close(self):
        self.p.stdin.write("quit\n")
        self.p.stdin.flush()
        self.p.wait(timeout=5)


@pytest.fixture
def v(program):
    val = Validator(program)
    yield val
    val.close()


def telemetry(seq=1, **changes):
    """A correct telemetry message; tests change one field at a time."""
    msg = {"type": "telemetry", "source": "sheriff", "seq": seq, "t": 1.5, "phase": "PURSUIT",
           "visible": True, "det_source": "YOLO", "err_x": 40.0, "ex_norm": 0.125, "w": 120.0,
           "conf": 0.9, "pan_deg": 10.0, "wheel_l": 60.0, "wheel_r": 40.0,
           "motors_m4": [60.0, 60.0, 40.0, 40.0], "tof": [800, None, 1200], "battery_v": 11.8,
           "wd": 0, "capture_count_s": 0}
    msg.update(changes)
    return msg


# ---------- vehicle messages ----------

def test_good_telemetry_is_accepted(v):
    assert v.vehicle(telemetry())["ok"]


def test_not_json(v):
    assert v.vehicle("hello")["reason"] == "bad_json"


def test_json_list_is_not_a_message(v):
    assert v.vehicle("[1, 2]")["reason"] == "bad_json"


def test_unknown_type(v):
    assert v.vehicle({"type": "selfie"})["reason"] == "unknown_type"


def test_missing_field(v):
    msg = telemetry()
    del msg["pan_deg"]
    assert v.vehicle(msg)["reason"] == "missing_field"


def test_unknown_field(v):
    assert v.vehicle(telemetry(color="red"))["reason"] == "unknown_field"


@pytest.mark.parametrize("field, value", [
    ("pan_deg", 90),                      # camera limit is 75 deg
    ("wheel_l", 120.0),                   # wheel values are -100..100 %
    ("motors_m4", [10.0, 10.0, 10.0]),    # needs 4 values
    ("tof", [800, 2500, 100]),            # ToF max is 2000 mm
    ("battery_v", 30),
])
def test_out_of_range(v, field, value):
    assert v.vehicle(telemetry(**{field: value}))["reason"] == "out_of_range"


def test_wrong_type(v):
    assert v.vehicle(telemetry(seq="one"))["reason"] == "wrong_type"


def test_unknown_phase(v):
    assert v.vehicle(telemetry(phase="DANCING"))["reason"] == "unknown_value"


def test_target_values_in_lost(v):
    assert v.vehicle(telemetry(phase="LOST"))["reason"] == "inconsistent"


def test_visible_without_conf(v):
    msg = telemetry()
    del msg["conf"]
    assert v.vehicle(msg)["reason"] == "inconsistent"


def test_lost_without_target_is_fine(v):
    msg = telemetry(phase="LOST", visible=False, det_source=None, err_x=None, ex_norm=None, w=None, conf=None)
    assert v.vehicle(msg)["ok"]


def test_seq_must_go_up(v):
    assert v.vehicle(telemetry(seq=5))["ok"]
    assert v.vehicle(telemetry(seq=5))["reason"] == "bad_seq"
    assert v.vehicle(telemetry(seq=3))["reason"] == "bad_seq"
    assert v.vehicle(telemetry(seq=6))["ok"]


def test_seq_starts_again_after_reconnect(v):
    v.vehicle(telemetry(seq=5))
    v.send("reset")
    assert v.vehicle(telemetry(seq=1))["ok"]


def test_counters(v):
    v.vehicle(telemetry())
    v.vehicle("hello")
    v.vehicle("{bad")
    counts = v.send("counts")
    assert counts["accepted"] == 1
    assert counts["rejected"]["bad_json"] == 2


def test_event_and_heartbeat(v):
    assert v.vehicle({"type": "event", "source": "sheriff", "seq": 1, "t": 2.0,
                      "event": "TARGET_FOUND", "phase": "ACQUIRE"})["ok"]
    assert v.vehicle({"type": "heartbeat", "source": "sheriff", "seq": 1, "t": 2.0})["ok"]
    assert v.vehicle({"type": "event", "source": "sheriff", "seq": 2, "t": 2.0,
                      "event": "PARTY", "phase": "ACQUIRE"})["reason"] == "unknown_value"


# ---------- commands from the UI ----------

def test_start_mission(v):
    assert v.command({"type": "COMMAND", "cmd_id": 1, "action": "START_MISSION"})["ok"]


def test_rejected_command_gets_an_ack(v):
    r = v.command({"type": "COMMAND", "cmd_id": 2, "action": "FLY"})
    assert r["reason"] == "unknown_value"
    assert r["ack"] == {"type": "ack", "cmd_id": 2, "ok": False, "reason": "unknown_value"}


def test_no_ack_without_cmd_id(v):
    assert v.command({"type": "COMMAND", "action": "STOP"})["ack"] is None


def test_tune_gains(v):
    assert v.command({"type": "TUNE_PARAMS", "cmd_id": 3, "steer_pid": [0.03, 0, 0]})["ok"]


def test_negative_gain(v):
    assert v.command({"type": "TUNE_PARAMS", "cmd_id": 4, "steer_pid": [-1, 0, 0]})["reason"] == "out_of_range"


def test_nothing_to_change(v):
    assert v.command({"type": "TUNE_PARAMS", "cmd_id": 5})["reason"] == "missing_field"


def test_vmax_no_longer_exists(v):
    assert v.command({"type": "TUNE_PARAMS", "cmd_id": 6, "vmax": 1.0})["reason"] == "unknown_field"


def test_capture_time_must_be_whole(v):
    assert v.command({"type": "TUNE_PARAMS", "cmd_id": 7, "capture_time_s": 2.5})["reason"] == "wrong_type"


def test_servo_override(v):
    ok = {"type": "SERVO_OVERRIDE", "cmd_id": 8, "servo_override_en": True, "servo_override_deg": 30}
    assert v.command(ok)["ok"]
    assert v.command({**ok, "cmd_id": 9, "servo_override_deg": 100})["reason"] == "out_of_range"


def test_override_needs_an_angle(v):
    msg = {"type": "SERVO_OVERRIDE", "cmd_id": 10, "servo_override_en": True}
    assert v.command(msg)["reason"] == "missing_field"


@pytest.mark.parametrize("left, right", [(100.0, -100.0), (60, 45), (0, 0)])
def test_wheel_values_are_percent(v, left, right):
    # Control and Hardware send wheel commands in percent; full forward / reverse is still in range
    msg = telemetry(wheel_l=left, wheel_r=right, motors_m4=[left, left, right, right])
    assert v.vehicle(msg)["ok"]
