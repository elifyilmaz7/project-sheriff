"""End-to-end unit coverage for the current Control module components."""

import sys
import unittest
from pathlib import Path

# heading_controller.py currently imports ``pid`` as a top-level module.
# Add the control directory so the test can exercise it without editing its file.
CONTROL_DIR = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(CONTROL_DIR))

from control.camera_angle_controller import CameraAngleController
from control.heading_controller import heading_controller
from control.obstacle_avoidence import ObstacleAvoider
from control.pid import PID
from control.speed_controller import SpeedController


class TestControlModule(unittest.TestCase):
    def test_pid_terms_and_reset(self):
        pid = PID(KP=2.0, KI=1.0, KD=0.5, integral_limit=2.0)

        self.assertAlmostEqual(pid.pid_output(error=2.0, dt=0.1), 4.2)
        self.assertAlmostEqual(pid.pid_output(error=1.0, dt=0.1), -2.7)
        pid.reset()
        self.assertEqual(pid.integral, 0.0)
        self.assertEqual(pid.derivative, 0.0)
        self.assertIsNone(pid.previous_error)

    def test_camera_tracks_target_and_stays_inside_pan_limits(self):
        controller = CameraAngleController(kp=0.1, ki=0.0, kd=0.0)

        self.assertAlmostEqual(controller.step(cx=420, dt=0.1), 1.0)
        self.assertEqual(controller.step(cx=10000, dt=1.0), 75.0)
        self.assertEqual(controller.step(cx=-10000, dt=1.0), -75.0)

    def test_camera_holds_position_and_clears_pid_when_target_is_lost(self):
        controller = CameraAngleController(kp=0.1, ki=0.1, kd=0.0)
        commanded = controller.step(cx=420, dt=0.1)

        self.assertEqual(controller.step(cx=None, dt=0.1, target_found=False), commanded)
        self.assertEqual(controller.integral, 0.0)
        self.assertIsNone(controller.previous_error)

    def test_camera_limits_servo_motion_estimate(self):
        controller = CameraAngleController(
            kp=0.1,
            ki=0.0,
            kd=0.0,
            servo_max_speed_deg_s=5.0,
        )
        controller.step(cx=420, dt=0.1)

        controller.step(cx=None, dt=0.1, target_found=False)
        self.assertAlmostEqual(controller.pan_feedback_deg, 0.5)
        self.assertTrue(controller.pan_feedback_is_estimated)

    def test_heading_wheel_commands_stay_within_project_speed_limit(self):
        controller = heading_controller()

        for signal in (-100.0, -1.0, 0.0, 1.0, 100.0):
            with self.subTest(signal=signal):
                right, left = controller.convert_to_heading(signal)
                self.assertLessEqual(abs(right), 1.5)
                self.assertLessEqual(abs(left), 1.5)

    def test_speed_controller_caps_speed_and_stops_without_target(self):
        controller = SpeedController(KP=0.01, KI=0.0, KD=0.0)

        self.assertEqual(controller.compute(box_width=10, visible=True, dt=0.1), 1.5)
        self.assertEqual(controller.compute(box_width=None, visible=False, dt=0.1), 0.0)
        self.assertEqual(controller.integral, 0.0)

    def test_speed_controller_slows_and_stops_for_front_obstacle(self):
        controller = SpeedController(KP=0.01, KI=0.0, KD=0.0)

        full_speed = controller.compute(100, True, 0.1)
        slow_speed = controller.compute(100, True, 0.1, front_tof=550)
        stopped_speed = controller.compute(100, True, 0.1, front_tof=300)
        self.assertGreater(slow_speed, 0.0)
        self.assertLess(slow_speed, full_speed)
        self.assertEqual(stopped_speed, 0.0)

    def test_obstacle_response_increases_toward_closer_opening(self):
        avoider = ObstacleAvoider(aggressiveness=1.0)
        avoider.update_distances(left=1.0, front=2.0, right=2.0)

        left_response, right_response = avoider.get_output()
        self.assertGreater(left_response, right_response)


if __name__ == "__main__":
    unittest.main()
