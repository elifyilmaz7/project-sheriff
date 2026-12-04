# Control module live demo: every 0.2 s the current inputs go into the PID controllers
# and their outputs are drawn live.
#
# Run from the repository root:
#   python control/control_live_demo.py          # manual: move the sliders, outputs follow
#   python control/control_live_demo.py --auto   # starts with a scripted scenario (moving a slider stops it)
#   python control/control_live_demo.py --save   # no window: runs the scenario once (40 s), saves a PNG
#
# Inputs (bottom of the window):
#   target angle    where OUTLAW is, in degrees (+ = right)   -> camera sees it at pixel cx
#   target distance how far OUTLAW is, in metres               -> box width w = 240 / distance
#   ToF left/front/right, in metres
#   "target visible" check box (off = Image Processing lost the target)
#
# Outputs (graphs, every 0.2 s, also printed in the terminal):
#   Camera PID  : cx error (px)        -> pan angle (deg)
#   Speed PID   : box width w (px)     -> forward speed (m/s)
#   Heading PID : heading error (deg)  -> left / right wheel speed (m/s)
#   Obstacle    : ToF distances (m)    -> steering offset (+ right, - left)

import argparse
import math
import sys
from collections import deque
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

import matplotlib

if "--save" in sys.argv:
    matplotlib.use("Agg")

import matplotlib.pyplot as plt
from matplotlib.animation import FuncAnimation
from matplotlib.widgets import Button, CheckButtons, Slider

from control.camera_angle_controller import CameraAngleController
from control.heading_controller import heading_controller
from control.obstacle_avoidence import ObstacleAvoider
from control.speed_controller import SpeedController

INPUT_PERIOD = 0.2          # s, new inputs every 0.2 s
DT = 1 / 30                 # s, the controllers run at 30 Hz like the real loop
SUBSTEPS = round(INPUT_PERIOD / DT)   # 6 controller steps per input
WINDOW = 30.0               # s of history shown on the graphs
PX_PER_DEG = 640 / 62       # 640 px image, about 62 deg field of view
W_AT_1M = 240               # box width = 240 / distance (400 px at 0.6 m)
OBSTACLE_GAIN = 0.2         # how strongly the obstacle offset turns the wheels
TARGET_RATE = 60.0          # deg/s, OUTLAW moves to a new slider angle at most this fast (it cannot teleport)
DIST_RATE = 2.0             # m/s, same for the distance

GAINS = {"camera": (0.5, 0.2, 0.0), "speed": (0.00375, 0.0, 0.0), "heading": (0.03, 0.0, 0.0)}


def fake_camera(target_deg, pan_deg, distance_m, visible):
    """Pixel position cx and box width w that Image Processing would send."""
    if not visible:
        return None, None
    cx = 320 + (target_deg - pan_deg) * PX_PER_DEG
    if not 0 <= cx <= 640:
        return None, None                      # target is outside the image
    return cx, W_AT_1M / distance_m


# Scripted inputs for --auto / --save. Each row starts at the given second; the target angle and
# distance glide to the new value over 1.5 s (a real car does not teleport), the rest changes at once.
# (start s, angle deg, distance m, visible, ToF left, ToF front, ToF right, what it shows)
SCENARIO = [
    (0,    0, 4.0, True,  2.0, 2.0, 2.0),   # straight ahead, far: full speed
    (6,   30, 3.0, True,  2.0, 2.0, 2.0),   # target moves right: camera and wheels turn right
    (12, -25, 1.5, True,  2.0, 2.0, 2.0),   # target moves left and comes closer: slower
    (18,   0, 0.6, True,  2.0, 2.0, 2.0),   # 0.6 m: box 400 px, car stops
    (24,   0, 3.0, False, 2.0, 2.0, 2.0),   # target lost: speed 0, camera holds
    (28,  20, 3.0, True,  0.4, 0.5, 2.0),   # wall on the left and in front: slow down, steer right
    (34,   0, 4.0, True,  2.0, 2.0, 2.0),   # clear again
]
SCENARIO_LENGTH = 40.0
GLIDE = 1.5


def scenario(t):
    """Inputs at time t: (angle, distance, visible, tof_left, tof_front, tof_right)."""
    t = t % SCENARIO_LENGTH
    i = max(k for k, row in enumerate(SCENARIO) if row[0] <= t)
    start, angle, dist, vis, tl, tf, tr = SCENARIO[i]
    if i > 0 and t - start < GLIDE:
        prev = SCENARIO[i - 1]
        f = (t - start) / GLIDE
        angle = prev[1] + (angle - prev[1]) * f
        dist = prev[2] + (dist - prev[2]) * f
    return round(angle, 1), round(dist, 2), vis, tl, tf, tr


class LiveDemo:
    def __init__(self):
        self.reset()

    def reset(self):
        self.camera = CameraAngleController(*GAINS["camera"], integral_limit=500.0)
        kp, ki, kd = GAINS["speed"]
        self.speed = SpeedController(KP=kp, KI=ki, KD=kd)
        self.heading = heading_controller(*GAINS["heading"])
        self.avoider = ObstacleAvoider()
        self.t = 0.0
        self.pan = 0.0
        self.angle = None          # where OUTLAW really is now (follows the slider smoothly)
        self.dist = None
        self.last = {}
        n = int(WINDOW / DT)
        self.h = {k: deque(maxlen=n) for k in
                  ("t", "err", "pan", "target", "w", "v", "vl", "vr", "tl", "tf", "tr", "off")}

    def step(self, angle, distance, visible, tof_l, tof_f, tof_r):
        """Takes one set of inputs and runs the controllers for 0.2 s (6 steps at 30 Hz)."""
        if self.angle is None:
            self.angle, self.dist = angle, distance
        for _ in range(SUBSTEPS):
            self.angle += max(-TARGET_RATE * DT, min(TARGET_RATE * DT, angle - self.angle))
            self.dist += max(-DIST_RATE * DT, min(DIST_RATE * DT, distance - self.dist))
            cx, w = fake_camera(self.angle, self.pan, self.dist, visible)
            found = cx is not None
            self.pan = self.camera.step(cx, DT, target_found=found)

            self.avoider.update_distances(tof_l, tof_f, tof_r)
            offset = self.avoider.get_steering_offset()

            v = self.speed.compute(w, found, DT, heading_error=self.pan, front_tof=tof_f * 1000.0)
            vl, vr = self.heading.wheel_speeds(self.pan, DT, v, extra=OBSTACLE_GAIN * offset)
            if not found:
                vl = vr = 0.0      # no target: stand still
                self.heading.reset()

            self.t += DT
            h = self.h
            h["t"].append(self.t)
            h["err"].append(cx - 320 if found else math.nan)
            h["pan"].append(self.pan)
            h["target"].append(self.angle if visible else math.nan)
            h["w"].append(w if found else math.nan)
            h["v"].append(v)
            h["vl"].append(vl)
            h["vr"].append(vr)
            h["tl"].append(tof_l)
            h["tf"].append(tof_f)
            h["tr"].append(tof_r)
            h["off"].append(offset)
        self.last = dict(t=self.t, cx=cx, w=w, pan=self.pan, v=v, vl=vl, vr=vr, off=offset)
        return self.last


def fmt(x, spec):
    return "  --  " if x is None else format(x, spec)


def print_header():
    print(" time |   cx px |   w px | -> pan deg | speed m/s | left m/s | right m/s | obstacle offset")
    print("-" * 92)


def print_row(r):
    print(f"{r['t']:5.1f} | {fmt(r['cx'], '7.1f')} | {fmt(r['w'], '6.1f')} | {r['pan']:+10.1f} |"
          f" {r['v']:9.2f} | {r['vl']:8.2f} | {r['vr']:9.2f} | {r['off']:+.2f}")


def build_figure(demo):
    fig = plt.figure(figsize=(14, 9.5))
    if getattr(fig.canvas, "manager", None) is not None:
        fig.canvas.manager.set_window_title("SHERIFF Control - live PID demo")
    gs = fig.add_gridspec(2, 2, left=0.06, right=0.93, top=0.90, bottom=0.40, hspace=0.45, wspace=0.32)
    ax = [fig.add_subplot(gs[i, j]) for i in range(2) for j in range(2)]
    tw = [a.twinx() for a in ax]
    gray = "0.55"
    lines = {}

    c, s, hd = GAINS["camera"], GAINS["speed"], GAINS["heading"]
    ax[0].set_title(f"Camera PID (KP {c[0]}, KI {c[1]}):  cx error -> pan angle")
    lines["err"], = ax[0].plot([], [], "--", color=gray, label="input: cx - 320 (px)")
    lines["pan"], = tw[0].plot([], [], color="tab:blue", lw=2, label="output: pan (deg)")
    lines["target"], = tw[0].plot([], [], ":", color="tab:red", label="target angle (deg)")
    ax[0].set_ylim(-340, 340); ax[0].set_ylabel("px")
    tw[0].set_ylim(-80, 80); tw[0].set_ylabel("deg")

    ax[1].set_title(f"Speed PID (KP {s[0]}):  box width -> speed")
    lines["w"], = ax[1].plot([], [], "--", color=gray, label="input: box width w (px)")
    lines["v"], = tw[1].plot([], [], color="tab:green", lw=2, label="output: speed (m/s)")
    ax[1].axhline(400, color=gray, lw=0.6)
    ax[1].text(0.01, 400 / 640 + 0.01, "400 px = stop", transform=ax[1].transAxes, color=gray, fontsize=8)
    ax[1].set_ylim(0, 640); ax[1].set_ylabel("px")
    tw[1].set_ylim(0, 1.6); tw[1].set_ylabel("m/s")

    ax[2].set_title(f"Heading PID (KP {hd[0]}):  heading error -> wheel speeds")
    lines["herr"], = ax[2].plot([], [], "--", color=gray, label="input: heading error = pan (deg)")
    lines["vl"], = tw[2].plot([], [], color="tab:orange", lw=2, label="output: left wheel (m/s)")
    lines["vr"], = tw[2].plot([], [], color="tab:purple", lw=2, label="output: right wheel (m/s)")
    ax[2].set_ylim(-80, 80); ax[2].set_ylabel("deg")
    tw[2].set_ylim(-1.6, 1.6); tw[2].set_ylabel("m/s")

    ax[3].set_title("Obstacle avoider:  ToF distances -> steering offset")
    lines["tl"], = ax[3].plot([], [], "--", color="0.35", label="input: ToF left (m)")
    lines["tf"], = ax[3].plot([], [], "-.", color="0.55", label="input: ToF front (m)")
    lines["tr"], = ax[3].plot([], [], ":", color="0.2", label="input: ToF right (m)")
    lines["off"], = tw[3].plot([], [], color="tab:red", lw=2, label="output: offset (+ right)")
    ax[3].set_ylim(0, 2.2); ax[3].set_ylabel("m")
    tw[3].set_ylim(-5, 5); tw[3].set_ylabel("offset")

    for a, t in zip(ax, tw):
        a.set_xlabel("time (s)")
        a.grid(alpha=0.3)
        hs = a.get_lines() + t.get_lines()
        hs = [x for x in hs if not x.get_label().startswith("_")]
        a.legend(hs, [x.get_label() for x in hs], loc="best", fontsize=7.5, framealpha=0.9)

    status = fig.text(0.5, 0.955, "", ha="center", fontsize=11, family="monospace")
    fig.text(0.5, 0.925, "New inputs every 0.2 s; the controllers run at 30 Hz in between.",
             ha="center", fontsize=9, color="0.4")
    return fig, ax, tw, lines, status


def update_lines(demo, ax, tw, lines, status):
    h = demo.h
    t = list(h["t"])
    for key in ("err", "pan", "target", "w", "v", "vl", "vr", "tl", "tf", "tr", "off"):
        lines[key].set_data(t, list(h[key]))
    lines["herr"].set_data(t, list(h["pan"]))
    if t:
        right = max(t[-1], WINDOW)
        for a in ax:
            a.set_xlim(right - WINDOW, right)
        big = max([abs(x) for x in h["off"]] + [4.5])
        tw[3].set_ylim(-big * 1.1, big * 1.1)
    r = demo.last
    if r:
        status.set_text(f"t {r['t']:5.1f} s | cx {fmt(r['cx'], '5.0f')} px  w {fmt(r['w'], '5.0f')} px  ->  "
                        f"pan {r['pan']:+5.1f} deg  speed {r['v']:4.2f}  L {r['vl']:+4.2f}  R {r['vr']:+4.2f} m/s  "
                        f"offset {r['off']:+4.2f}")


def run_save(out_dir):
    global WINDOW
    WINDOW = SCENARIO_LENGTH      # keep and show the whole run
    demo = LiveDemo()
    print_header()
    n = int(SCENARIO_LENGTH / INPUT_PERIOD)
    for i in range(n):
        r = demo.step(*scenario(i * INPUT_PERIOD))
        if i % 5 == 0:               # one line per second in the saved run
            print_row(r)
    fig, ax, tw, lines, status = build_figure(demo)
    update_lines(demo, ax, tw, lines, status)
    out_dir.mkdir(exist_ok=True)
    path = out_dir / "live_demo_scenario.png"
    fig.savefig(path, dpi=120, bbox_inches="tight")
    print(f"\nsaved {path}")


def run_live(auto):
    demo = LiveDemo()
    fig, ax, tw, lines, status = build_figure(demo)

    # sliders: the inputs the instructor can change at any time
    def slider(y, label, lo, hi, val, step):
        a = fig.add_axes([0.20, y, 0.50, 0.03])
        return Slider(a, label, lo, hi, valinit=val, valstep=step)

    s_angle = slider(0.29, "target angle (deg)", -90, 90, 0, 1)
    s_dist = slider(0.245, "target distance (m)", 0.3, 5.0, 3.0, 0.05)
    s_tl = slider(0.20, "ToF left (m)", 0.05, 2.0, 2.0, 0.05)
    s_tf = slider(0.155, "ToF front (m)", 0.05, 2.0, 2.0, 0.05)
    s_tr = slider(0.11, "ToF right (m)", 0.05, 2.0, 2.0, 0.05)
    sliders = [s_angle, s_dist, s_tl, s_tf, s_tr]

    check = CheckButtons(fig.add_axes([0.76, 0.22, 0.17, 0.10]), ["target visible"], [True])
    b_auto = Button(fig.add_axes([0.76, 0.16, 0.17, 0.045]), "")
    b_pause = Button(fig.add_axes([0.76, 0.105, 0.08, 0.045]), "Pause")
    b_reset = Button(fig.add_axes([0.85, 0.105, 0.08, 0.045]), "Reset")
    hint = fig.text(0.06, 0.04, "", fontsize=9, color="0.3")
    fig._widgets = (sliders, check)      # keep references so the widgets stay alive

    state = {"auto": auto, "paused": False, "programmatic": False, "busy": False}

    def refresh_labels():
        b_auto.label.set_text("Stop scenario" if state["auto"] else "Play scenario")
        hint.set_text("Scenario running: the sliders show the scripted inputs. Move any slider to take over."
                      if state["auto"] else
                      "Manual: move the sliders or untick 'target visible'. Every 0.2 s the current values go into the PIDs.")

    def on_slider(_):
        if not state["programmatic"] and state["auto"]:
            state["auto"] = False
            refresh_labels()

    for s in sliders:
        s.on_changed(on_slider)
    check.on_clicked(on_slider)

    def on_auto(_):
        state["auto"] = not state["auto"]
        state["scenario_t0"] = demo.t
        refresh_labels()

    def on_pause(_):
        state["paused"] = not state["paused"]
        b_pause.label.set_text("Resume" if state["paused"] else "Pause")

    def on_reset(_):
        demo.reset()
        state["scenario_t0"] = 0.0
        print("\n--- reset ---")
        print_header()

    b_auto.on_clicked(on_auto)
    b_pause.on_clicked(on_pause)
    b_reset.on_clicked(on_reset)
    state["scenario_t0"] = 0.0
    refresh_labels()

    def tick(_):
        if state["paused"] or state["busy"]:     # never run two steps at the same time
            return
        state["busy"] = True
        try:
            one_step()
        finally:
            state["busy"] = False

    def one_step():
        if state["auto"]:
            a, d, vis, tl, tf, tr = scenario(demo.t - state["scenario_t0"])
            state["programmatic"] = True
            for s, v in zip(sliders, (a, d, tl, tf, tr)):
                if abs(s.val - v) > 1e-6:
                    s.set_val(v)
            if check.get_status()[0] != vis:
                check.set_active(0)
            state["programmatic"] = False
        inputs = (s_angle.val, s_dist.val, check.get_status()[0], s_tl.val, s_tf.val, s_tr.val)
        print_row(demo.step(*inputs))
        update_lines(demo, ax, tw, lines, status)

    print_header()
    fig._anim = FuncAnimation(fig, tick, init_func=lambda: [], interval=int(INPUT_PERIOD * 1000),
                             cache_frame_data=False)
    plt.show()


def main():
    p = argparse.ArgumentParser(description="SHERIFF Control live PID demo")
    p.add_argument("--auto", action="store_true", help="start with the scripted scenario")
    p.add_argument("--save", action="store_true", help="no window: run the scenario and save a PNG")
    args = p.parse_args()
    if args.save:
        run_save(Path(__file__).resolve().parent / "demo_plots")
    else:
        run_live(args.auto)


if __name__ == "__main__":
    main()
