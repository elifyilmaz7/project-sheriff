# SHERIFF controller for the module demo: fake commands or keyboard in, virtual sensor data out
#
# Keys (click the 3D view first):
#   M            switch between the fake scenario (AUTO) and driving by hand (MANUAL)
#   arrow keys   MANUAL: up / down = faster / slower, left / right = turn
#   J / L / K    MANUAL: camera left / right / center
#   SPACE        MANUAL: stop
# OUTLAW is driven with W A S D (outlaw_controller.py)

import json
import math

from controller import Keyboard, Robot

WHEEL_RADIUS = 0.35      # m, from the world file
SCALE = 10               # the world is 10x the real car (ToF table too), so 1 m/s real = 10 m/s here; 1 = no scaling
PAN_LIMIT = 75.0         # deg
SPEED_LIMIT = 1.5        # m/s
TOF_MAX = 2000           # mm, above this the reading is sent as null
STEP_MS = 32             # 2 x basicTimeStep (16 ms), about 30 Hz

robot = Robot()
keyboard = Keyboard()
keyboard.enable(STEP_MS)

# wheels: drive motors and encoders, left = FL, BL and right = FR, BR
names = ["FL", "BL", "FR", "BR"]
motors = {}
encoders = {}
for n in names:
    motors[n] = robot.getDevice(n + "_drive_motor")
    motors[n].setPosition(float("inf"))  # speed control mode
    motors[n].setVelocity(0.0)
    encoders[n] = robot.getDevice(n + "_drive_encoder")
    encoders[n].enable(STEP_MS)

pan_motor = robot.getDevice("pan_motor")
pan_sensor = robot.getDevice("pan_sensor")
pan_sensor.enable(STEP_MS)

camera = robot.getDevice("front_camera")
camera.enable(STEP_MS)

tofs = [robot.getDevice(n) for n in ("tof_left", "tof_center", "tof_right")]
for s in tofs:
    s.enable(STEP_MS)


# Fake scenario instead of the Control module, replace this function with Control later
def get_commands(t):
    t = t % 16.0  # the scenario repeats every 16 s
    if t < 3:
        return 0.5, 0.5, 0.0            # straight
    if t < 6:
        return 0.6, 0.2, 0.0            # turn right
    if t < 9:
        return 0.2, 0.6, 0.0            # turn left
    if t < 13:
        pan = PAN_LIMIT * math.sin((t - 9) / 4 * 2 * math.pi)
        return 0.0, 0.0, pan            # stop and sweep the camera
    return 1.0, 1.0, 30.0               # faster, camera turned 30 deg


# Hand driving: keys change speed, turn and camera angle
class Manual:
    def __init__(self):
        self.speed = 0.0
        self.pan = 0.0

    def commands(self, keys):
        if Keyboard.UP in keys:
            self.speed = min(self.speed + 0.05, SPEED_LIMIT)
        if Keyboard.DOWN in keys:
            self.speed = max(self.speed - 0.05, -SPEED_LIMIT)
        if ord(" ") in keys:
            self.speed = 0.0
        if ord("J") in keys:
            self.pan = max(self.pan - 2.0, -PAN_LIMIT)
        if ord("L") in keys:
            self.pan = min(self.pan + 2.0, PAN_LIMIT)
        if ord("K") in keys:
            self.pan = 0.0
        turn = 0.0
        if Keyboard.LEFT in keys:
            turn = -0.4
        if Keyboard.RIGHT in keys:
            turn = 0.4
        vl = max(-SPEED_LIMIT, min(SPEED_LIMIT, self.speed + turn))
        vr = max(-SPEED_LIMIT, min(SPEED_LIMIT, self.speed - turn))
        return vl, vr, self.pan


def read_tof(sensor):
    value = sensor.getValue()
    if value >= TOF_MAX:
        return None
    return int(value)


log = open("sim_telemetry.jsonl", "w", encoding="utf-8")
prev_pos = {n: None for n in names}
seq = 0
manual = Manual()
mode = "AUTO"
m_was_down = False
print("SHERIFF: AUTO (fake scenario). Click the 3D view, M = drive by hand, arrows / J L K / SPACE in MANUAL")

while robot.step(STEP_MS) != -1:
    t = robot.getTime()
    dt = STEP_MS / 1000.0

    keys = set()
    k = keyboard.getKey()
    while k != -1:
        keys.add(k)
        k = keyboard.getKey()
    m_down = ord("M") in keys
    if m_down and not m_was_down:  # switch once per press, not every step while M is held
        mode = "MANUAL" if mode == "AUTO" else "AUTO"
        manual = Manual()
        print(f"SHERIFF: {mode}")
    m_was_down = m_down

    # inputs: wheel speeds (m/s) and pan angle (deg)
    vl_ref, vr_ref, pan_ref = manual.commands(keys) if mode == "MANUAL" else get_commands(t)
    pan_ref = max(-PAN_LIMIT, min(PAN_LIMIT, pan_ref))
    for n in ("FL", "BL"):
        motors[n].setVelocity(vl_ref * SCALE / WHEEL_RADIUS)
    for n in ("FR", "BR"):
        motors[n].setVelocity(vr_ref * SCALE / WHEEL_RADIUS)
    pan_motor.setPosition(-math.radians(pan_ref))  # project: + = right, Webots: + = left (z up)

    # outputs: encoder speeds from the change in wheel angle
    speeds = {}
    for n in names:
        pos = encoders[n].getValue()
        if prev_pos[n] is None or math.isnan(pos):
            speeds[n] = 0.0
        else:
            speeds[n] = (pos - prev_pos[n]) / dt * WHEEL_RADIUS / SCALE   # back to real m/s
        prev_pos[n] = pos
    vl = (speeds["FL"] + speeds["BL"]) / 2
    vr = (speeds["FR"] + speeds["BR"]) / 2

    pan_deg = -math.degrees(pan_sensor.getValue())
    tof = [read_tof(s) for s in tofs]
    image = camera.getImage()  # 640x480 frame, this goes to Image Processing later

    # telemetry with the same fields as the real vehicle, no target detection in this demo
    msg = {
        "type": "telemetry", "source": "sim", "seq": seq, "t": round(t, 3), "phase": "PATROL",
        "visible": False, "det_source": None, "err_x": None, "ex_norm": None, "w": None, "conf": None,
        "target_dist_m": None, "pan_deg": round(pan_deg, 2), "heading_err_deg": None, "target_heading_deg": None,
        "vl_ref": round(vl_ref, 3), "vr_ref": round(vr_ref, 3), "vl": round(vl, 3), "vr": round(vr, 3),
        "motors_m4": [round(speeds[n], 3) for n in names],
        "tof": tof, "battery_v": 12.6, "wd": 0, "capture_count_s": 0,  # no battery in the simulation
    }
    log.write(json.dumps(msg) + "\n")
    seq += 1

    # print about once per second
    if seq % 30 == 0:
        print(f"t={t:5.1f}s {mode:6} | cmd vl={vl_ref:.2f} vr={vr_ref:.2f} pan={pan_ref:6.1f} | "
              f"measured vl={vl:.2f} vr={vr:.2f} pan={pan_deg:6.1f} | tof={tof} | image={camera.getWidth()}x{camera.getHeight()}")

log.close()
