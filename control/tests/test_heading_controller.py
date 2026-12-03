# Unit tests for control/heading_controller.py

import math
import unittest

from control.heading_controller import heading_controller


class TestHeadingController(unittest.TestCase):
    def setUp(self):
        self.h = heading_controller()

    def test_zero_signal_drives_straight(self):
        right, left = self.h.convert_to_heading(0.0)
        self.assertEqual(right, left)

    def test_positive_signal_turns_right(self):
        right, left = self.h.convert_to_heading(1.0)
        self.assertGreater(left, right)

    def test_negative_signal_turns_left(self):
        right, left = self.h.convert_to_heading(-1.0)
        self.assertLess(left, right)

    def test_left_and_right_turns_are_mirrored(self):
        r1, l1 = self.h.convert_to_heading(2.0)
        r2, l2 = self.h.convert_to_heading(-2.0)
        self.assertAlmostEqual(r1, l2)
        self.assertAlmostEqual(l1, r2)

    def test_control_coeff_scales_both_wheels(self):
        r1, l1 = self.h.convert_to_heading(1.0)
        self.h.control_coeff = 0.5
        r2, l2 = self.h.convert_to_heading(1.0)
        self.assertAlmostEqual(r2, r1 * 0.5)
        self.assertAlmostEqual(l2, l1 * 0.5)

    def test_zero_error_gives_ratio_one(self):
        self.assertAlmostEqual(self.h.heading_state(0.0, 0.1), 1.0)

    def test_small_positive_error_gives_ratio_above_one(self):
        self.assertGreater(self.h.heading_state(1.0, 0.1), 1.0)

    def test_output_is_always_a_number(self):
        for error in (-75.0, -30.0, -1.0, 0.0, 1.0, 30.0, 75.0):
            with self.subTest(error=error):
                h = heading_controller()
                self.assertTrue(math.isfinite(h.heading_state(error, 0.1)))

    def test_speed_from_speed_controller_is_the_base(self):
        right, left = self.h.convert_to_heading(0.0, speed=0.8)
        self.assertAlmostEqual(right, 0.8)
        self.assertAlmostEqual(left, 0.8)

    def test_can_turn_in_place_at_zero_speed(self):
        right, left = self.h.convert_to_heading(1.0, speed=0.0)
        self.assertAlmostEqual(left, 0.5)
        self.assertAlmostEqual(right, -0.5)

    def test_wheel_speeds_gives_left_then_right(self):
        left, right = self.h.wheel_speeds(10.0, 0.1, 1.0)
        self.assertGreater(left, right)

    def test_gains_can_be_given(self):
        h = heading_controller(KP=2.0, KI=0.0, KD=0.0)
        self.assertEqual(h.controller.KP, 2.0)

    def test_reset_clears_pid(self):
        self.h.heading_state(5.0, 0.1)
        self.h.reset()
        self.assertEqual(self.h.controller.integral, 0.0)
        self.assertIsNone(self.h.controller.previous_error)

    def test_wheel_speeds_stay_within_1_5_m_s(self):
        for signal in (-100.0, -1.0, 0.0, 1.0, 100.0):
            right, left = self.h.convert_to_heading(signal)
            self.assertLessEqual(abs(right), 1.5)
            self.assertLessEqual(abs(left), 1.5)


if __name__ == "__main__":
    unittest.main()
