# Unit tests for control/obstacle_avoidence.py (distances in metres)

import math
import unittest

from control.obstacle_avoidence import ObstacleAvoider


class TestObstacleAvoider(unittest.TestCase):
    def setUp(self):
        self.a = ObstacleAvoider()          # safe 1.0 m, min 0.05 m, max repulsion 10

    def test_bad_settings_are_rejected(self):
        with self.assertRaises(ValueError):
            ObstacleAvoider(min_distance=0.0)
        with self.assertRaises(ValueError):
            ObstacleAvoider(safe_distance=0.05, min_distance=0.05)

    def test_clear_road_gives_no_response(self):
        self.a.update_distances(left=2.0, front=2.0, right=2.0)
        self.assertEqual(self.a.get_output(), (0.0, 0.0))
        self.assertEqual(self.a.get_steering_offset(), 0.0)

    def test_safe_distance_is_still_clear(self):
        self.a.update_distances(left=1.0, front=1.0, right=1.0)
        self.assertEqual(self.a.get_output(), (0.0, 0.0))

    def test_missing_readings_count_as_clear(self):
        self.a.update_distances(left=None, front=math.nan, right=math.inf)
        self.assertEqual(self.a.get_output(), (0.0, 0.0))

    def test_left_obstacle_pushes_right(self):
        self.a.update_distances(left=0.5, front=2.0, right=2.0)
        left, right = self.a.get_output()
        self.assertAlmostEqual(left, 1.0)                          # 1/0.5 - 1/1.0
        self.assertEqual(right, 0.0)
        self.assertGreater(self.a.get_steering_offset(), 0.0)

    def test_right_obstacle_pushes_left(self):
        self.a.update_distances(left=2.0, front=2.0, right=0.5)
        self.assertLess(self.a.get_steering_offset(), 0.0)

    def test_same_distance_on_both_sides_cancels(self):
        self.a.update_distances(left=0.4, front=2.0, right=0.4)
        self.assertAlmostEqual(self.a.get_steering_offset(), 0.0)

    def test_closer_obstacle_pushes_harder(self):
        values = []
        for d in (0.9, 0.7, 0.5, 0.3, 0.1):
            self.a.update_distances(left=d, front=2.0, right=2.0)
            values.append(self.a.get_output()[0])
        self.assertEqual(values, sorted(values))
        self.assertEqual(len(set(values)), len(values))

    def test_repulsion_is_capped(self):
        self.a.update_distances(left=0.0, front=2.0, right=2.0)   # raised to min_distance
        self.assertEqual(self.a.get_output()[0], 10.0)

    def test_aggressiveness_scales_response(self):
        strong = ObstacleAvoider(aggressiveness=2.0)
        strong.update_distances(left=0.5, front=2.0, right=2.0)
        self.assertAlmostEqual(strong.get_output()[0], 2.0)

    def test_front_obstacle_steers_to_more_open_side(self):
        # document 2.5: center sensor triggered -> steer toward the side with more space
        self.a.update_distances(left=1.5, front=0.3, right=3.0)
        self.assertGreater(self.a.get_steering_offset(), 0.0)    # right has more space, so turn right

    def test_front_obstacle_turns_left_when_left_is_more_open(self):
        self.a.update_distances(left=3.0, front=0.3, right=1.5)
        self.assertLess(self.a.get_steering_offset(), 0.0)

    def test_front_obstacle_with_same_sides_still_turns(self):
        self.a.update_distances(left=2.0, front=0.3, right=2.0)
        self.assertNotEqual(self.a.get_steering_offset(), 0.0)

    def test_far_front_obstacle_changes_nothing(self):
        self.a.update_distances(left=2.0, front=1.5, right=2.0)
        self.assertEqual(self.a.get_steering_offset(), 0.0)


if __name__ == "__main__":
    unittest.main()
