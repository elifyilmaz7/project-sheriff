# Unit tests for control/speed_controller.py

import unittest

from control.speed_controller import SpeedController


class TestSpeedController(unittest.TestCase):
    def setUp(self):
        self.c = SpeedController()          # w_ref 400 px, v_max 1.5 m/s, KP 0.00375

    def test_small_box_gives_full_speed(self):
        self.assertAlmostEqual(self.c.compute(0, True, 0.1), 1.5)

    def test_speed_is_proportional_to_size_error(self):
        self.assertAlmostEqual(self.c.compute(200, True, 0.1), 0.75)

    def test_reference_size_stops(self):
        self.assertEqual(self.c.compute(400, True, 0.1), 0.0)

    def test_box_bigger_than_reference_never_reverses(self):
        self.assertEqual(self.c.compute(600, True, 0.1), 0.0)

    def test_closer_target_is_never_faster(self):
        speeds = [SpeedController().compute(w, True, 0.1) for w in range(0, 641, 40)]
        self.assertEqual(speeds, sorted(speeds, reverse=True))

    def test_speed_never_above_v_max(self):
        c = SpeedController(KP=1.0)
        self.assertEqual(c.compute(0, True, 0.1), 1.5)

    def test_not_visible_stops_and_resets(self):
        c = SpeedController(KI=0.01)
        c.compute(100, True, 0.1)
        self.assertEqual(c.compute(100, False, 0.1), 0.0)
        self.assertEqual(c.integral, 0.0)
        self.assertIsNone(c.previous_error)

    def test_missing_box_width_stops(self):
        self.assertEqual(self.c.compute(None, True, 0.1), 0.0)

    def test_heading_error_slows_down(self):
        self.assertAlmostEqual(self.c.compute(0, True, 0.1, heading_error=15.0), 0.75)

    def test_heading_error_sign_does_not_matter(self):
        a = SpeedController().compute(0, True, 0.1, heading_error=10.0)
        b = SpeedController().compute(0, True, 0.1, heading_error=-10.0)
        self.assertAlmostEqual(a, b)

    def test_large_heading_error_keeps_minimum_speed(self):
        self.assertAlmostEqual(self.c.compute(0, True, 0.1, heading_error=90.0), 1.5 * 0.3)

    def test_front_obstacle_stops(self):
        self.assertEqual(self.c.compute(0, True, 0.1, front_tof=300), 0.0)
        self.assertEqual(self.c.compute(0, True, 0.1, front_tof=100), 0.0)

    def test_front_obstacle_in_slow_zone(self):
        self.assertAlmostEqual(self.c.compute(0, True, 0.1, front_tof=550), 0.75)

    def test_front_obstacle_far_away_changes_nothing(self):
        self.assertAlmostEqual(self.c.compute(0, True, 0.1, front_tof=800), 1.5)
        self.assertAlmostEqual(self.c.compute(0, True, 0.1, front_tof=None), 1.5)

    def test_set_v_max_from_ui(self):
        self.c.set_v_max(1.0)
        self.assertAlmostEqual(self.c.compute(0, True, 0.1), 1.0)

    def test_default_kp_matches_v_max_over_w_ref(self):
        self.assertAlmostEqual(self.c.KP, self.c.v_max / self.c.w_ref)


if __name__ == "__main__":
    unittest.main()
