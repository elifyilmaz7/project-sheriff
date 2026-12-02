# Control classes working together in a small fake world (no hardware, no Image Processing)

import unittest

from control.camera_angle_controller import CameraAngleController
from control.obstacle_avoidence import ObstacleAvoider
from control.speed_controller import SpeedController

DT = 1 / 30                 # 30 Hz control loop
PX_PER_DEG = 640 / 62       # 640 px image, about 62 deg field of view
W_AT_1M = 240               # fake camera: box width = 240 / distance, so 400 px at 0.6 m


# Where the target appears in the image for a given bearing and camera angle
def fake_cx(bearing_deg, pan_deg):
    return 320 + (bearing_deg - pan_deg) * PX_PER_DEG


def fake_w(distance_m):
    return W_AT_1M / distance_m


class TestCameraLoop(unittest.TestCase):
    def test_camera_locks_on_still_target(self):
        cam = CameraAngleController(kp=0.5, ki=0.0, kd=0.0)
        pan = 0.0
        for _ in range(90):                                     # 3 s
            pan = cam.step(fake_cx(20.0, pan), DT)
        self.assertAlmostEqual(pan, 20.0, delta=1.0)

    def test_integral_reduces_lag_on_moving_target(self):
        def final_error(ki):
            cam = CameraAngleController(kp=0.5, ki=ki, kd=0.0, integral_limit=500.0)
            pan = 0.0
            for i in range(150):                                # 5 s, target moves 10 deg/s
                bearing = -20.0 + 10.0 * i * DT
                pan = cam.step(fake_cx(bearing, pan), DT)
            return abs(bearing - pan)
        self.assertLess(final_error(0.5), final_error(0.0) / 2)

    def test_camera_stays_inside_limits_when_target_goes_too_far(self):
        cam = CameraAngleController(kp=0.5, ki=0.0, kd=0.0)
        pan = 0.0
        for _ in range(150):
            pan = cam.step(fake_cx(120.0, pan), DT)
        self.assertEqual(pan, 75.0)


class TestPursuitLoop(unittest.TestCase):
    def test_sheriff_closes_in_and_stops_at_capture_distance(self):
        speed = SpeedController()
        d = 5.0
        speeds = []
        for _ in range(600):                                    # 20 s, target is still
            v = speed.compute(fake_w(d), True, DT)
            speeds.append(v)
            d -= v * DT
        self.assertAlmostEqual(d, 0.6, delta=0.05)
        self.assertGreaterEqual(d, 0.6)                         # never drives into the target
        self.assertLess(speeds[-1], 0.05)
        self.assertTrue(all(0.0 <= v <= 1.5 for v in speeds))

    def test_sheriff_keeps_up_with_moving_target(self):
        speed = SpeedController()
        d = 3.0
        for _ in range(600):                                    # target drives away at 0.5 m/s
            v = speed.compute(fake_w(d), True, DT)
            d += (0.5 - v) * DT
        self.assertLess(d, 1.5)                                 # distance settles, does not grow

    def test_target_off_to_the_side_slows_sheriff(self):
        cam = CameraAngleController(kp=0.5, ki=0.0, kd=0.0)
        pan = 0.0
        for _ in range(90):
            pan = cam.step(fake_cx(25.0, pan), DT)
        straight = SpeedController().compute(fake_w(3.0), True, DT, heading_error=0.0)
        side = SpeedController().compute(fake_w(3.0), True, DT, heading_error=pan)
        self.assertLess(side, straight)
        self.assertGreater(side, 0.0)                           # still moves so it can turn

    def test_target_lost_then_found_again(self):
        cam = CameraAngleController(kp=0.5, ki=0.2, kd=0.0)
        speed = SpeedController(KI=0.001)
        pan = 0.0
        for _ in range(60):
            pan = cam.step(fake_cx(15.0, pan), DT)
            speed.compute(fake_w(3.0), True, DT, heading_error=pan)
        held = pan
        for _ in range(30):                                     # 1 s without target
            pan = cam.step(None, DT, target_found=False)
            v = speed.compute(None, False, DT)
            self.assertEqual(pan, held)
            self.assertEqual(v, 0.0)
        pan = cam.step(fake_cx(15.0, pan), DT)
        v = speed.compute(fake_w(3.0), True, DT, heading_error=pan)
        self.assertGreater(v, 0.0)
        self.assertAlmostEqual(speed.integral, (400 - fake_w(3.0)) * DT)   # integral started again from 0


class TestObstacleWithPursuit(unittest.TestCase):
    def test_front_obstacle_stops_the_chase(self):
        self.assertEqual(SpeedController().compute(fake_w(4.0), True, DT, front_tof=250), 0.0)

    def test_same_tof_reading_works_for_both_classes(self):
        # ToF comes from Hardware in mm; SpeedController takes mm, ObstacleAvoider takes metres
        tof_mm = [400, 1500, 2000]
        avoider = ObstacleAvoider()
        avoider.update_distances(*(d / 1000 for d in tof_mm))
        left, right = avoider.get_output()
        self.assertGreater(left, 0.0)
        self.assertEqual(right, 0.0)
        self.assertGreater(avoider.get_steering_offset(), 0.0)
        self.assertAlmostEqual(SpeedController().compute(0, True, DT, front_tof=tof_mm[1]), 1.5)


if __name__ == "__main__":
    unittest.main()
