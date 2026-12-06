# Each controller on its own.

import pytest


# ---------- PID ----------

def test_p_only(ctl):
    assert ctl.pid(2, 0, 0, 0.1, 3) == [6]


def test_integral_adds_up(ctl):
    # error 1 for 3 steps of 0.1 s: integral 0.1, 0.2, 0.3
    assert ctl.pid(0, 1, 0, 0.1, 1, 1, 1) == pytest.approx([0.1, 0.2, 0.3])


def test_no_derivative_jump_on_first_step(ctl):
    # first step: derivative 0; second: (4 - 2) / 0.1 = 20
    assert ctl.pid(0, 0, 1, 0.1, 2, 4) == pytest.approx([0, 20])


def test_tiny_dt_is_raised_to_10_ms(ctl):
    assert ctl.pid(0, 1, 0, 0.0001, 1) == pytest.approx([0.01])


# ---------- camera ----------

def test_camera_turns_right_when_target_is_right(ctl):
    assert ctl.cam(500) > 0


def test_camera_turns_left_when_target_is_left(ctl):
    assert ctl.cam(100) < 0


def test_camera_holds_when_target_in_centre(ctl):
    assert ctl.cam(320) == 0


def test_camera_holds_angle_when_target_lost(ctl):
    for _ in range(10):
        pan = ctl.cam(500)
    assert ctl.cam(None) == pan


def test_camera_never_passes_75_deg(ctl):
    for _ in range(300):
        pan = ctl.cam(640)
    assert pan == 75


# ---------- speed (percent) ----------

def test_far_target_full_speed(ctl):
    assert ctl.speed(0) == 100


def test_stops_at_400_px(ctl):
    assert ctl.speed(400) == 0


def test_never_reverses_when_too_close(ctl):
    assert ctl.speed(600) == 0


def test_half_way_is_half_speed(ctl):
    assert ctl.speed(200) == pytest.approx(50)


def test_no_target_no_speed(ctl):
    assert ctl.speed(None) == 0


def test_slows_down_when_target_off_centre(ctl):
    straight = ctl.speed(100)
    turning = ctl.speed(100, heading=15)
    assert turning == pytest.approx(straight * 0.5)


def test_keeps_30_percent_when_turning_hard(ctl):
    assert ctl.speed(0, heading=60) == pytest.approx(30)


@pytest.mark.parametrize("front, expected", [(2000, 100), (550, 50), (300, 0), (100, 0)])
def test_front_obstacle(ctl, front, expected):
    assert ctl.speed(0, front=front) == pytest.approx(expected)


# ---------- heading ----------

def test_straight_both_wheels_same(ctl):
    assert ctl.heading(0, 60) == [60, 60]


def test_target_right_left_wheel_faster(ctl):
    left, right = ctl.heading(10, 50)      # signal 2 * 10 = 20
    assert (left, right) == (60, 40)


def test_wheels_limited_to_100_percent(ctl):
    left, right = ctl.heading(75, 100)
    assert left == 100 and right >= -100


def test_turns_in_place_when_speed_is_zero(ctl):
    left, right = ctl.heading(20, 0)
    assert left > 0 > right


# ---------- obstacle avoider (mm) ----------

def test_nothing_near(ctl):
    assert ctl.obstacle(2000, 2000, 2000) == 0


def test_missing_readings_mean_nothing_near(ctl):
    assert ctl.obstacle(None, None, None) == 0


def test_wall_on_left_turns_right(ctl):
    assert ctl.obstacle(400, 2000, 2000) > 0


def test_wall_on_right_turns_left(ctl):
    assert ctl.obstacle(2000, 2000, 400) < 0


def test_front_obstacle_turns_to_open_side(ctl):
    assert ctl.obstacle(300, 400, 2000) > 0     # left is closer, go right
    assert ctl.obstacle(2000, 400, 300) < 0     # right is closer, go left


def test_push_is_limited(ctl):
    assert ctl.obstacle(1, 2000, 2000) == 10
