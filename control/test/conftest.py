# Shared test setup: builds control_cli with g++ once, and gives each test its own running copy.
#
# Run from the control folder:   python -m pytest tests -q

import shutil
import subprocess
import sys
from pathlib import Path

import pytest

CONTROL = Path(__file__).resolve().parents[1]
EXE = CONTROL / "build" / ("control_cli.exe" if sys.platform == "win32" else "control_cli")


@pytest.fixture(scope="session")
def program():
    if shutil.which("g++") is None:
        pytest.fail("g++ not found: install it and add it to PATH")
    EXE.parent.mkdir(exist_ok=True)
    subprocess.run(["g++", "-std=c++17", "-I", str(CONTROL), str(CONTROL / "control_cli.cpp"), "-o", str(EXE)],
                   check=True)
    return EXE


class Control:
    """One running control_cli. Numbers in, numbers out; None is sent as '-'."""

    def __init__(self, exe):
        self.p = subprocess.Popen([str(exe)], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)

    def send(self, *words):
        line = " ".join("-" if w is None else str(w) for w in words)
        self.p.stdin.write(line + "\n")
        self.p.stdin.flush()
        answer = self.p.stdout.readline().strip()
        if answer.startswith("error") or answer == "ok":
            return answer
        values = [float(x) for x in answer.split()]
        return values[0] if len(values) == 1 else values

    def close(self):
        self.p.stdin.write("quit\n")
        self.p.stdin.flush()
        self.p.wait(timeout=5)

    # shortcuts
    def step(self, visible, cx, w, left=None, front=None, right=None, dt=1 / 30):
        return self.send("step", int(visible), cx, w, left, front, right, dt)  # [wheel_l, wheel_r, pan]

    def cam(self, cx, dt=1 / 30):
        return self.send("cam", cx, dt)

    def speed(self, w, heading=0.0, front=None, dt=1 / 30):
        return self.send("speed", w, dt, heading, front)

    def heading(self, error, base, extra=0.0, dt=1 / 30):
        return self.send("heading", error, dt, base, extra)  # [left, right]

    def obstacle(self, left, front, right):
        return self.send("obstacle", left, front, right)

    def pid(self, kp, ki, kd, dt, *errors):
        out = self.send("pid", kp, ki, kd, dt, *errors)
        return out if isinstance(out, list) else [out]


@pytest.fixture
def ctl(program):
    c = Control(program)
    yield c
    c.close()
