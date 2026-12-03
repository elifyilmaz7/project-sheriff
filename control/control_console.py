# Interactive Control demo: you type the inputs (what Image Processing and the sensors would give),
# the real Control classes answer with their outputs.
#
# Run from the repository root:
#   python control/control_console.py
# Then type "help" to see the commands.

import math
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
sys.path.insert(0, str(ROOT / "control"))   # heading_controller.py uses "from pid import PID"

from control.camera_angle_controller import CameraAngleController
from control.heading_controller import heading_controller
from control.obstacle_avoidence import ObstacleAvoider
from control.speed_controller import SpeedController

DT = 1 / 30                 # 30 Hz, same as the real loop
PX_PER_DEG = 640 / 62       # 640 px image, about 62 deg field of view
W_AT_1M = 240               # fake camera for "chase": box width = 240 / distance (400 px at 0.6 m)
SPEED_LIMIT = 1.5           # m/s
TRACK = 0.3                 # m, distance between left and right wheels

HELP = """
One step of each class (inputs as Image Processing and the sensors would send them):
  speed <w> [heading] [front]    SpeedController: box width in px, heading error in deg, front ToF in mm
                                 e.g. speed 200   speed 50 20   speed 50 0 500   speed none (target not seen)
  camera <cx> [steps]            CameraAngleController: target x in the image (0..640), center is 320
                                 e.g. camera 500   camera 500 30   camera none (target not seen)
  heading <error>                heading_controller: angle error in deg, e.g. heading 10
  obstacle <left> <front> <right>  ObstacleAvoider + SpeedController: ToF in mm, e.g. obstacle 400 2000 2000
                                 use - for no reading, e.g. obstacle - 250 -

Everything together in a small fake world:
  chase <distance> <angle>       target that many metres away and degrees to the side (+ right), 5 s
                                 e.g. chase 4 20   chase 3 -25   chase 1 100

Settings:
  vmax <m/s>                     max speed (what TUNE_PARAMS from the UI changes), e.g. vmax 1.0
  gains <speed|camera|heading> <kp> <ki> <kd>   e.g. gains camera 0.5 0.2 0
                                 (heading starts at 0.15 0 0; the class default is 1 1 1)
  show                           current settings
  reset                          start all controllers again
  help | quit
"""


def number(text):
    if text in ("none", "-"):
        return None
    value = float(text)
    if not math.isfinite(value):
        raise ValueError("number must be finite")
    return value


class Console:
    def __init__(self):
        self.vmax = SPEED_LIMIT
        self.gains = {"speed": (0.00375, 0.0, 0.0), "camera": (0.5, 0.2, 0.0), "heading": (0.15, 0.0, 0.0)}   # class default 1, 1, 1 swings left/right
        self.reset()

    def reset(self):
        self.speed = SpeedController(KP=self.gains["speed"][0], KI=self.gains["speed"][1], KD=self.gains["speed"][2],
                                     v_max=self.vmax)
        self.camera = CameraAngleController(*self.gains["camera"], integral_limit=500.0)
        self.heading = heading_controller()
        self.heading.controller.KP, self.heading.controller.KI, self.heading.controller.KD = self.gains["heading"]
        self.avoider = ObstacleAvoider()

    def do_speed(self, args):
        w = number(args[0])
        heading = number(args[1]) if len(args) > 1 else 0.0
        front = number(args[2]) if len(args) > 2 else None
        if w is not None and not 0 <= w <= 640:
            print("  box width must be 0..640 px")
            return
        v = self.speed.compute(w, w is not None, DT, heading_error=heading or 0.0, front_tof=front)
        if w is None:
            print(f"  target not seen -> speed {v:.2f} m/s (stops and clears the PID)")
            return
        print(f"  box {w:.0f} px (stops at {self.speed.w_ref:.0f} px), heading error {heading or 0:.0f} deg, "
              f"front {'no reading' if front is None else f'{front:.0f} mm'}")
        print(f"  -> speed {v:.2f} m/s  (max {self.speed.v_max} m/s)")

    def do_camera(self, args):
        cx = number(args[0])
        steps = int(args[1]) if len(args) > 1 else 1
        if not 1 <= steps <= 300:
            print("  steps must be 1..300")
            return
        if cx is not None and not 0 <= cx <= 640:
            print("  cx must be 0..640 (outside the image means: camera none)")
            return
        for i in range(steps):
            pan = self.camera.step(cx, DT, target_found=cx is not None)
            if steps <= 5 or (i + 1) % max(1, steps // 5) == 0:
                print(f"  step {i + 1:3}: camera angle {pan:6.2f} deg")
        if cx is None:
            print("  target not seen -> camera keeps its angle")
        else:
            print(f"  error {cx - 320:+.0f} px -> camera turns {'right' if cx > 320 else 'left' if cx < 320 else 'nowhere'}"
                  f" (limit +-75 deg)")

    def do_heading(self, args):
        error = number(args[0])
        self.heading.control_coeff = 1.0                  # chase changes it, the class default is 1.0
        signal = self.heading.controller.pid_output(error, DT)
        right, left = self.heading.convert_to_heading(signal)
        print(f"  error {error:+.1f} deg -> PID signal {signal:+.2f}")
        print(f"  -> left wheel {left:+.2f} m/s, right wheel {right:+.2f} m/s"
              f"  ({'turns right' if left > right else 'turns left' if left < right else 'straight'})")
        if max(abs(left), abs(right)) > SPEED_LIMIT:
            print(f"  note: above the {SPEED_LIMIT} m/s limit, heading_controller does not clamp its output yet")

    def do_obstacle(self, args):
        left, front, right = (number(a) for a in args[:3])
        self.avoider.update_distances(*(None if d is None else d / 1000 for d in (left, front, right)))   # mm -> m
        rep_l, rep_r = self.avoider.get_output()
        offset = self.avoider.get_steering_offset()
        v = SpeedController(v_max=self.vmax).compute(0, True, DT, front_tof=front)
        side = "right" if offset > 0 else "left" if offset < 0 else "straight"
        print(f"  push from left {rep_l:.2f}, from right {rep_r:.2f} -> steering offset {offset:+.2f} ({side})")
        print(f"  front {'no reading' if front is None else f'{front:.0f} mm'} -> speed limited to {v:.2f} m/s"
              f" (stop at 300 mm, slow below 800 mm)")

    def do_chase(self, args):
        d, angle = number(args[0]), number(args[1])
        if not 0.1 <= d <= 20:
            print("  distance must be 0.1..20 m")
            return
        self.reset()
        x, y, yaw, pan = 0.0, 0.0, 0.0, 0.0
        tx, ty = d * math.cos(math.radians(-angle)), d * math.sin(math.radians(-angle))
        print("   time   seen  camera   speed   left  right   distance")
        for i in range(150):
            a = math.atan2(ty - y, tx - x) - yaw
            bearing = -math.degrees(math.atan2(math.sin(a), math.cos(a)))
            dist = math.hypot(tx - x, ty - y)
            cx = 320 + (bearing - pan) * PX_PER_DEG
            seen = 0 <= cx <= 640
            pan = self.camera.step(cx if seen else None, DT, target_found=seen)
            v = self.speed.compute(W_AT_1M / dist if seen else None, seen, DT, heading_error=pan)
            self.heading.control_coeff = v / 5.0          # heading_controller uses 5 m/s as base, scale it to v
            right, left = self.heading.convert_to_heading(self.heading.controller.pid_output(pan, DT))
            left, right = (max(-SPEED_LIMIT, min(SPEED_LIMIT, s)) for s in (left, right))
            yaw += (right - left) / TRACK * DT
            x += (left + right) / 2 * math.cos(yaw) * DT
            y += (left + right) / 2 * math.sin(yaw) * DT
            if i % 15 == 0 or i == 149:
                print(f"  {i * DT:4.1f} s  {'yes' if seen else 'no ':4} {pan:6.1f}  {v:6.2f}  {left:5.2f}  {right:5.2f}"
                      f"   {dist:6.2f} m")
        if not seen:
            print("  the target is outside the camera view, so SHERIFF stays still (PATROL would search for it)")
        else:
            print(f"  SHERIFF ended {dist:.2f} m from the target (stops at about 0.6 m)")

    def run(self, line):
        parts = line.split()
        if not parts:
            return True
        cmd, args = parts[0].lower(), parts[1:]
        if cmd in ("quit", "exit"):
            return False
        if cmd == "help":
            print(HELP)
        elif cmd == "speed":
            self.do_speed(args)
        elif cmd == "camera":
            self.do_camera(args)
        elif cmd == "heading":
            self.do_heading(args)
        elif cmd == "obstacle":
            if len(args) < 3:
                print("  give three readings: obstacle <left> <front> <right>")
                return True
            self.do_obstacle(args)
        elif cmd == "chase":
            self.do_chase(args)
        elif cmd == "vmax":
            v = float(args[0])
            if not 0 < v <= SPEED_LIMIT:
                print(f"  vmax must be above 0 and at most {SPEED_LIMIT}")
                return True
            self.vmax = v
            self.speed.set_v_max(v)
            print(f"  max speed is now {v} m/s")
        elif cmd == "gains":
            name, kp, ki, kd = args[0].lower(), *(float(a) for a in args[1:4])
            if name not in self.gains or min(kp, ki, kd) < 0:
                print("  use: gains <speed|camera|heading> <kp> <ki> <kd>, no negative gains")
                return True
            self.gains[name] = (kp, ki, kd)
            self.reset()
            print(f"  {name} gains are now {self.gains[name]}")
        elif cmd == "show":
            print(f"  vmax {self.vmax} m/s, gains {self.gains}")
        elif cmd == "reset":
            self.reset()
            print("  all controllers started again")
        else:
            print("  unknown command, type help")
        return True


def main():
    con = Console()
    print("Control module demo. Type help for the commands, e.g. speed 200 or chase 4 20.")
    while True:
        try:
            line = input("> ").strip()
        except (EOFError, KeyboardInterrupt):
            break
        try:
            if not con.run(line):
                break
        except (ValueError, IndexError) as e:
            print(f"  wrong input ({e}), type help")
        except Exception as e:                       # the demo must never close because of a strange input
            print(f"  could not do that: {e}")
    print("bye")


if __name__ == "__main__":
    main()
