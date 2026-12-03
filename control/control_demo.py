# Control module demo: fake inputs go into the real Control classes, the results are plotted
#
# Run from the repository root:
#   python control/control_demo.py           # opens the plots one by one (close a window for the next one)
#   python control/control_demo.py --save    # saves them as PNG files in control/demo_plots instead

import argparse
import math
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
sys.path.insert(0, str(ROOT / "control"))   # heading_controller.py uses "from pid import PID"

import matplotlib.pyplot as plt

from control.camera_angle_controller import CameraAngleController
from control.heading_controller import heading_controller
from control.obstacle_avoidence import ObstacleAvoider
from control.speed_controller import SpeedController

DT = 1 / 30                 # 30 Hz, same as the real loop
PX_PER_DEG = 640 / 62       # 640 px image, about 62 deg field of view
W_AT_1M = 240               # fake camera: box width = 240 / distance (400 px at 0.6 m)
SPEED_LIMIT = 1.5           # m/s
TRACK = 0.3                 # m, distance between left and right wheels


def clamp(v, lo, hi):
    return max(lo, min(hi, v))


# What the fake camera sees: target x position in the image and box width
def fake_camera(bearing_deg, pan_deg, distance_m):
    cx = 320 + (bearing_deg - pan_deg) * PX_PER_DEG
    if not 0 <= cx <= 640:
        return None, None              # target is outside the image
    return cx, W_AT_1M / distance_m


# Turns heading signal + speed into left/right wheel speeds with heading_controller
def wheel_speeds(heading, v, error_deg, extra=0.0):
    heading.control_coeff = v / 5.0    # heading_controller uses 5.0 m/s as base speed, scale it to v
    signal = heading.controller.pid_output(error_deg, DT) + extra
    vr, vl = heading.convert_to_heading(signal)
    return clamp(vl, -SPEED_LIMIT, SPEED_LIMIT), clamp(vr, -SPEED_LIMIT, SPEED_LIMIT)


# 1) Camera follows a target that moves left and right
def camera_demo():
    t, bearing, pans = [], [], {"P only": [], "PI": []}
    cams = {"P only": CameraAngleController(0.5, 0.0, 0.0),
            "PI": CameraAngleController(0.5, 0.5, 0.0, integral_limit=500.0)}
    pan = {k: 0.0 for k in cams}
    for i in range(300):
        time = i * DT
        b = 40 * math.sin(time * 0.8)  # target moves between -40 and 40 deg
        t.append(time)
        bearing.append(b)
        for k, cam in cams.items():
            cx, _ = fake_camera(b, pan[k], 3.0)
            pan[k] = cam.step(cx, DT, target_found=cx is not None)
            pans[k].append(pan[k])

    fig, ax = plt.subplots(figsize=(9, 5))
    ax.plot(t, bearing, "k--", label="target angle")
    ax.plot(t, pans["P only"], label="camera angle (P)")
    ax.plot(t, pans["PI"], label="camera angle (PI)")
    ax.set(title="1. Camera tracking: the camera follows the target", xlabel="time (s)", ylabel="angle (deg)")
    ax.legend()
    ax.grid(alpha=0.3)
    return fig


# 2) SHERIFF drives to a still target and stops at the capture distance
def speed_demo():
    speed = SpeedController()
    d = 5.0
    t, dist, v_list, w_list = [], [], [], []
    for i in range(450):
        _, w = fake_camera(0.0, 0.0, d)
        v = speed.compute(w, True, DT)
        d -= v * DT
        t.append(i * DT)
        dist.append(d)
        v_list.append(v)
        w_list.append(w)

    fig, (a1, a2) = plt.subplots(2, 1, figsize=(9, 6), sharex=True)
    a1.plot(t, dist, label="distance to target (m)")
    a1.axhline(0.6, color="r", ls="--", label="capture distance 0.6 m")
    a1.set(title="2. Speed control: fast when far, slows down and stops when close", ylabel="m")
    a1.legend()
    a2.plot(t, v_list, color="g", label="SHERIFF speed (m/s)")
    a2.plot(t, [w / 400 for w in w_list], color="gray", ls=":", label="box width / 400 px")
    a2.set(xlabel="time (s)")
    a2.legend()
    for a in (a1, a2):
        a.grid(alpha=0.3)
    return fig


# Moves SHERIFF one step with left/right wheel speeds
def drive(state, vl, vr):
    x, y, yaw = state
    v = (vl + vr) / 2
    yaw += (vr - vl) / TRACK * DT
    return x + v * math.cos(yaw) * DT, y + v * math.sin(yaw) * DT, yaw


# Target angle from SHERIFF's nose in deg, right is positive
def bearing_of(state, tx, ty):
    x, y, yaw = state
    a = math.atan2(ty - y, tx - x) - yaw
    a = math.atan2(math.sin(a), math.cos(a))
    return -math.degrees(a)


# OUTLAW at 0.6 m/s: 6 s straight, then a left turn on a 3 m circle
def outlaw_path(time):
    if time < 6:
        return 3.0 + 0.6 * time, 0.0
    a = 0.6 * (time - 6) / 3.0
    return 6.6 + 3.0 * math.sin(a), 3.0 - 3.0 * math.cos(a)


# 3) Full chase: camera, heading and speed together, OUTLAW drives on a curve
def chase_demo():
    cam = CameraAngleController(0.5, 0.2, 0.0, integral_limit=500.0)
    speed = SpeedController()
    heading = heading_controller()
    heading.controller.KP, heading.controller.KI, heading.controller.KD = 0.15, 0.0, 0.0   # default 1, 1, 1 swings left/right
    s = (0.0, 0.0, 0.0)
    pan = 0.0
    sx, sy, ox, oy, t, vls, vrs = [], [], [], [], [], [], []
    for i in range(600):
        time = i * DT
        tx, ty = outlaw_path(time)
        d = math.hypot(tx - s[0], ty - s[1])
        cx, w = fake_camera(bearing_of(s, tx, ty), pan, d)
        pan = cam.step(cx, DT, target_found=cx is not None)
        v = speed.compute(w, cx is not None, DT, heading_error=pan)
        vl, vr = wheel_speeds(heading, v, pan)
        s = drive(s, vl, vr)
        sx.append(s[0]); sy.append(s[1]); ox.append(tx); oy.append(ty)
        t.append(time); vls.append(vl); vrs.append(vr)

    fig, (a1, a2) = plt.subplots(1, 2, figsize=(12, 5))
    a1.plot(ox, oy, "r", label="OUTLAW")
    a1.plot(sx, sy, "b", label="SHERIFF")
    a1.plot(sx[0], sy[0], "bo")
    a1.plot(ox[0], oy[0], "ro")
    a1.set(title="3. Chase seen from above", xlabel="x (m)", ylabel="y (m)", aspect="equal")
    a1.legend()
    a2.plot(t, vls, label="left wheel (m/s)")
    a2.plot(t, vrs, label="right wheel (m/s)")
    a2.set(title="Wheel speed commands", xlabel="time (s)")
    a2.legend()
    for a in (a1, a2):
        a.grid(alpha=0.3)
    return fig


# 4) Obstacles: fake ToF readings, left then right then front
def obstacle_demo():
    avoider = ObstacleAvoider()
    speed = SpeedController()
    t, tofs, offsets, speeds = [], [], [], []
    for i in range(360):
        time = i * DT
        left = min(2.0, 0.3 + abs(time - 3))       # wall on the left around t = 3 s
        right = min(2.0, 0.3 + abs(time - 7))      # wall on the right around t = 7 s
        front = min(2.0, 0.25 + abs(time - 10.5))  # something in front around t = 10.5 s
        avoider.update_distances(left, front, right)            # metres
        offsets.append(avoider.get_steering_offset())
        speeds.append(speed.compute(80, True, DT, front_tof=front * 1000))   # mm
        t.append(time)
        tofs.append((left, front, right))

    fig, (a1, a2, a3) = plt.subplots(3, 1, figsize=(9, 8), sharex=True)
    for k, name in enumerate(("left", "front", "right")):
        a1.plot(t, [x[k] for x in tofs], label=name)
    a1.axhline(1.0, color="gray", ls="--", label="safe distance")
    a1.set(title="4. Obstacle avoidance with fake ToF readings", ylabel="distance (m)")
    a1.legend()
    a2.plot(t, offsets, color="purple")
    a2.axhline(0, color="gray", lw=0.5)
    a2.set(ylabel="steering offset\n(+ right, - left)")
    a3.plot(t, speeds, color="g")
    a3.set(ylabel="speed (m/s)", xlabel="time (s)")
    for a in (a1, a2, a3):
        a.grid(alpha=0.3)
    return fig


# 5) Target lost for 2 s and found again
def lost_demo():
    cam = CameraAngleController(0.5, 0.2, 0.0, integral_limit=500.0)
    speed = SpeedController()
    pan = 0.0
    t, vis, pans, speeds = [], [], [], []
    for i in range(240):
        time = i * DT
        visible = not (3 < time < 5)
        cx, w = fake_camera(25.0, pan, 3.0) if visible else (None, None)
        pan = cam.step(cx, DT, target_found=cx is not None)
        speeds.append(speed.compute(w, cx is not None, DT, heading_error=pan))
        t.append(time)
        vis.append(1 if cx is not None else 0)
        pans.append(pan)

    fig, (a1, a2, a3) = plt.subplots(3, 1, figsize=(9, 7), sharex=True)
    a1.step(t, vis, where="post", color="k")
    a1.set(title="5. Target lost between 3 s and 5 s", ylabel="target seen")
    a2.plot(t, pans)
    a2.set(ylabel="camera angle (deg)")
    a3.plot(t, speeds, color="g")
    a3.set(ylabel="speed (m/s)", xlabel="time (s)")
    for a in (a1, a2, a3):
        a.axvspan(3, 5, color="red", alpha=0.1)
        a.grid(alpha=0.3)
    return fig


def main():
    ap = argparse.ArgumentParser(description="Control module demo with fake data")
    ap.add_argument("--save", action="store_true", help="save PNG files instead of showing windows")
    args = ap.parse_args()

    demos = [("1_camera", camera_demo), ("2_speed", speed_demo), ("3_chase", chase_demo),
             ("4_obstacle", obstacle_demo), ("5_target_lost", lost_demo)]
    out = Path(__file__).resolve().parent / "demo_plots"
    for name, demo in demos:
        fig = demo()
        fig.tight_layout()
        if args.save:
            out.mkdir(exist_ok=True)
            fig.savefig(out / f"{name}.png", dpi=120)
            plt.close(fig)
            print(f"saved {out / name}.png")
        else:
            plt.show()


if __name__ == "__main__":
    main()
