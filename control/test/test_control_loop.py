# The whole Control module in a small fake world (no camera, no car).
# The fake world turns the outputs into a new camera picture and a new distance.

import pytest

DT = 1 / 30              # 30 Hz loop
PX_PER_DEG = 640 / 62    # 640 px image, about 62 deg field of view
W_AT_1M = 240            # box width = 240 / distance, so 400 px at 0.6 m
FULL_SPEED_M_S = 1.5     # assumed speed of the car at 100 %


def picture(target_deg, pan_deg, distance_m):
    """What Image Processing would report: cx and w, or None if the target is outside the image."""
    cx = 320 + (target_deg - pan_deg) * PX_PER_DEG
    if not 0 <= cx <= 640:
        return None, None
    return cx, W_AT_1M / distance_m


def test_camera_locks_on(ctl):
    pan = 0.0
    for _ in range(90):                                   # 3 s, target 20 deg right
        cx, w = picture(20, pan, 3.0)
        pan = ctl.step(True, cx, w, dt=DT)[2]
    assert pan == pytest.approx(20, abs=1)


def test_drives_up_and_stops_at_0_6_m(ctl):
    distance = 5.0
    for _ in range(900):                                  # 30 s, target straight ahead
        cx, w = picture(0, 0, distance)
        left, right, _ = ctl.step(True, cx, w, dt=DT)
        distance -= (left + right) / 2 / 100 * FULL_SPEED_M_S * DT
    assert distance == pytest.approx(0.6, abs=0.05)
    assert distance >= 0.6                                # never drives into the target


def test_turns_toward_target(ctl):
    pan = 0.0
    for _ in range(30):
        cx, w = picture(25, pan, 3.0)
        left, right, pan = ctl.step(True, cx, w, dt=DT)
    assert left > right                                   # target is right, so turn right


def test_target_lost_stands_still(ctl):
    for _ in range(10):
        ctl.step(True, 400, 100)
    left, right, pan = ctl.step(False, None, None)
    assert (left, right) == (0, 0)
    assert pan > 0                                        # camera keeps its angle


def test_found_again_drives_again(ctl):
    ctl.step(False, None, None)
    left, right, _ = ctl.step(True, 320, 100)
    assert left > 0 and right > 0


def test_wall_ahead_stops_forward_motion(ctl):
    left, right, _ = ctl.step(True, 320, 100, left=300, front=200, right=2000)
    assert left + right == pytest.approx(0, abs=1e-9)     # no forward motion
    assert left > right                                   # turns right, the open side


def test_outputs_stay_in_limits(ctl):
    for cx, w in [(0, 1), (640, 1), (320, 639), (10, 50)]:
        for _ in range(60):
            left, right, pan = ctl.step(True, cx, w, left=60, front=60, right=60)
            assert -100 <= left <= 100 and -100 <= right <= 100 and -75 <= pan <= 75


def test_new_gains_are_used(ctl):
    assert ctl.send("gains", "heading", 4, 0, 0) == "ok"
    left, right = ctl.heading(10, 50)                     # signal 4 * 10 = 40
    assert (left, right) == (70, 30)


def test_bad_input_gives_an_error_not_a_crash(ctl):
    assert ctl.send("step", 1, "abc", 100, "-", "-", "-", 0.03).startswith("error")
    assert ctl.send("fly").startswith("error")
    assert ctl.step(True, 320, 100)[0] > 0                # still running
