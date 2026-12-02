# Unit tests for control/camera_angle_controller.py

import math
import unittest

from control.camera_angle_controller import CameraAngleController


class TestCameraSetup(unittest.TestCase):
    def test_bad_settings_are_rejected(self):
        bad = [
            dict(kp=-1.0, ki=0.0, kd=0.0),
            dict(kp=math.nan, ki=0.0, kd=0.0),
            dict(kp=0.1, ki=0.0, kd=0.0, image_width=0),
            dict(kp=0.1, ki=0.0, kd=0.0, min_pan_deg=10.0, max_pan_deg=10.0),
            dict(kp=0.1, ki=0.0, kd=0.0, initial_pan_deg=80.0),
            dict(kp=0.1, ki=0.0, kd=0.0, deadband_px=-1.0),
            dict(kp=0.1, ki=0.0, kd=0.0, integral_limit=-1.0),
            dict(kp=0.1, ki=0.0, kd=0.0, max_pan_command_rate_deg_s=0.0),
            dict(kp=0.1, ki=0.0, kd=0.0, servo_max_speed_deg_s=-5.0),
        ]
        for kwargs in bad:
            with self.subTest(kwargs=kwargs):
                with self.assertRaises(ValueError):
                    CameraAngleController(**kwargs)

    def test_starts_at_initial_pan(self):
        c = CameraAngleController(0.1, 0.0, 0.0, initial_pan_deg=20.0)
        self.assertEqual(c.step(cx=None, dt=0.1, target_found=False), 20.0)


class TestCameraStep(unittest.TestCase):
    def test_centered_target_does_not_move(self):
        c = CameraAngleController(0.1, 0.0, 0.0)
        self.assertEqual(c.step(cx=320, dt=0.1), 0.0)

    def test_target_on_right_turns_right_and_left_turns_left(self):
        self.assertGreater(CameraAngleController(0.1, 0.0, 0.0).step(cx=500, dt=0.1), 0.0)
        self.assertLess(CameraAngleController(0.1, 0.0, 0.0).step(cx=100, dt=0.1), 0.0)

    def test_error_in_pixels_is_saved(self):
        c = CameraAngleController(0.1, 0.0, 0.0)
        c.step(cx=400, dt=0.1)
        self.assertEqual(c.last_error_px, 80.0)

    def test_deadband_ignores_small_errors(self):
        c = CameraAngleController(0.1, 0.0, 0.0, deadband_px=10.0)
        self.assertEqual(c.step(cx=328, dt=0.1), 0.0)
        self.assertGreater(c.step(cx=340, dt=0.1), 0.0)

    def test_pan_stays_inside_limits(self):
        c = CameraAngleController(1.0, 0.0, 0.0)
        for _ in range(50):
            pan = c.step(cx=640, dt=0.1)
        self.assertEqual(pan, 75.0)
        for _ in range(50):
            pan = c.step(cx=0, dt=0.1)
        self.assertEqual(pan, -75.0)

    def test_command_rate_limit(self):
        c = CameraAngleController(10.0, 0.0, 0.0, max_pan_command_rate_deg_s=60.0)
        self.assertAlmostEqual(c.step(cx=640, dt=0.1), 6.0)       # 60 deg/s * 0.1 s

    def test_no_integral_windup_at_pan_limit(self):
        c = CameraAngleController(1.0, 1.0, 0.0)
        for _ in range(100):
            c.step(cx=640, dt=0.1)
        stuck = c.integral
        for _ in range(100):
            c.step(cx=640, dt=0.1)
        self.assertEqual(c.integral, stuck)

    def test_lost_target_holds_pan_and_resets_pid(self):
        c = CameraAngleController(0.1, 0.1, 0.1)
        pan = c.step(cx=500, dt=0.1)
        self.assertEqual(c.step(cx=None, dt=0.1, target_found=False), pan)
        self.assertEqual(c.integral, 0.0)
        self.assertIsNone(c.previous_error)
        self.assertIsNone(c.last_error_px)

    def test_cx_none_counts_as_lost(self):
        c = CameraAngleController(0.1, 0.0, 0.0)
        self.assertEqual(c.step(cx=None, dt=0.1), 0.0)

    def test_bad_inputs_raise(self):
        c = CameraAngleController(0.1, 0.0, 0.0)
        for kwargs in (dict(cx=320, dt=0.0), dict(cx=320, dt=math.nan), dict(cx=math.inf, dt=0.1),
                       dict(cx=320, dt=0.1, pan_actual_deg=math.nan)):
            with self.subTest(kwargs=kwargs):
                with self.assertRaises(ValueError):
                    c.step(**kwargs)


class TestCameraFeedback(unittest.TestCase):
    def test_first_measured_pan_sets_the_command(self):
        c = CameraAngleController(0.1, 0.0, 0.0)
        self.assertEqual(c.step(cx=320, dt=0.1, pan_actual_deg=30.0), 30.0)

    def test_later_measured_pan_does_not_overwrite_the_command(self):
        c = CameraAngleController(0.1, 0.0, 0.0)
        c.step(cx=320, dt=0.1, pan_actual_deg=30.0)
        self.assertEqual(c.step(cx=320, dt=0.1, pan_actual_deg=10.0), 30.0)
        self.assertEqual(c.pan_feedback_deg, 10.0)
        self.assertFalse(c.pan_feedback_is_estimated)

    def test_measured_pan_is_clamped(self):
        c = CameraAngleController(0.1, 0.0, 0.0)
        c.step(cx=320, dt=0.1, pan_actual_deg=90.0)
        self.assertEqual(c.pan_actual_deg, 75.0)

    def test_estimate_follows_command_at_servo_speed(self):
        c = CameraAngleController(0.0, 0.0, 0.0, initial_pan_deg=0.0, servo_max_speed_deg_s=100.0)
        c.pan_target_deg = 40.0
        for _ in range(3):
            c.step(cx=None, dt=0.1, target_found=False)
        self.assertAlmostEqual(c.pan_feedback_deg, 30.0)
        self.assertTrue(c.pan_feedback_is_estimated)
        c.step(cx=None, dt=0.1, target_found=False)
        c.step(cx=None, dt=0.1, target_found=False)
        self.assertAlmostEqual(c.pan_feedback_deg, 40.0)          # does not pass the command

    def test_no_feedback_without_measurement_or_servo_speed(self):
        c = CameraAngleController(0.1, 0.0, 0.0)
        c.step(cx=400, dt=0.1)
        self.assertIsNone(c.pan_feedback_deg)


if __name__ == "__main__":
    unittest.main()
