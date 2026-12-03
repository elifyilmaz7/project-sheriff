# OUTLAW mover: a supervisor that drives the OUTLAW car along a scripted route, or by hand with WASD
# The Range Rover "Simple" model has no motors, so it is moved kinematically (position and heading set every step)

import math

from controller import Keyboard, Supervisor

robot = Supervisor()
step = int(robot.getBasicTimeStep())
dt = step / 1000.0
keyboard = Keyboard()
keyboard.enable(step)

outlaw = robot.getFromDef("OUTLAW")
if outlaw is None:
    raise SystemExit("Add 'DEF OUTLAW' in front of the OUTLAW car in the world file")
trans_field = outlaw.getField("translation")
rot_field = outlaw.getField("rotation")

WHEELBASE = 2.9       # m, Range Rover
MAX_SPEED = 20.0      # km/h
ACCEL = 0.5           # km/h added per step while W is held
STEER = 0.5           # rad, flip the sign if A and D are reversed

# (duration in s, speed in km/h, steering angle in rad)
ROUTE = [
    (5.0, 8.0, 0.0),     # straight
    (2.0, 8.0, 0.5),     # sharp turn
    (3.0, 8.0, 0.0),     # straight
    (2.0, 0.0, 0.0),     # sudden stop
    (3.0, 12.0, 0.0),    # fast straight
    (2.0, 8.0, -0.5),    # sharp turn to the other side
    (3.0, 8.0, 0.0),     # straight
]
total = sum(part[0] for part in ROUTE)

x, y, z = trans_field.getSFVec3f()
r = rot_field.getSFRotation()
yaw = r[3] if r[2] >= 0 else -r[3]   # heading around the vertical axis

manual = False
speed = 0.0
print("OUTLAW: scripted route. Click the 3D view, WASD = drive by hand, P = back to the script")

while robot.step(step) != -1:
    keys = set()
    k = keyboard.getKey()
    while k != -1:
        keys.add(k)
        k = keyboard.getKey()

    if keys & {ord("W"), ord("A"), ord("S"), ord("D")} and not manual:
        manual = True
        print("OUTLAW: manual control")
    if ord("P") in keys and manual:
        manual = False
        print("OUTLAW: scripted route")

    if manual:
        if ord("W") in keys:
            speed = min(speed + ACCEL, MAX_SPEED)
        elif ord("S") in keys:
            speed = max(speed - 2 * ACCEL, 0.0)  # S brakes
        else:
            speed = max(speed - ACCEL / 2, 0.0)  # slows down by itself
        steer = 0.0
        if ord("A") in keys:
            steer = STEER
        if ord("D") in keys:
            steer = -STEER
    else:
        t = robot.getTime() % total  # the route repeats
        for duration, speed, steer in ROUTE:
            if t < duration:
                break
            t -= duration

    # simple car model: move forward, turn with the steering angle
    v = speed / 3.6
    yaw += v / WHEELBASE * math.tan(steer) * dt
    x += v * math.cos(yaw) * dt
    y += v * math.sin(yaw) * dt

    trans_field.setSFVec3f([x, y, z])
    rot_field.setSFRotation([0, 0, 1, yaw])
    outlaw.resetPhysics()
