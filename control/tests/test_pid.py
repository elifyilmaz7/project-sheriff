# Unit tests for control/pid.py

import unittest

from control.pid import PID


class TestPID(unittest.TestCase):
    def test_default_gains_give_zero_output(self):
        pid = PID()
        self.assertEqual(pid.pid_output(5.0, 0.1), 0.0)

    def test_p_term_only(self):
        pid = PID(KP=2.0)
        self.assertAlmostEqual(pid.pid_output(3.0, 0.1), 6.0)
        self.assertAlmostEqual(pid.pid_output(-1.5, 0.1), -3.0)

    def test_integral_adds_error_times_dt(self):
        pid = PID(KI=1.0)
        pid.pid_output(2.0, 0.1)
        pid.pid_output(2.0, 0.1)
        self.assertAlmostEqual(pid.integral, 0.4)
        self.assertAlmostEqual(pid.calculate_output(2.0), 0.4)

    def test_integral_limit_both_sides(self):
        pid = PID(KI=1.0, integral_limit=1.0)
        for _ in range(100):
            pid.pid_output(10.0, 0.1)
        self.assertEqual(pid.integral, 1.0)
        for _ in range(100):
            pid.pid_output(-10.0, 0.1)
        self.assertEqual(pid.integral, -1.0)

    def test_no_integral_limit_keeps_growing(self):
        pid = PID(KI=1.0)
        for _ in range(100):
            pid.pid_output(10.0, 0.1)
        self.assertAlmostEqual(pid.integral, 100.0)

    def test_first_derivative_is_zero(self):
        pid = PID(KD=1.0)
        self.assertEqual(pid.pid_output(50.0, 0.1), 0.0)

    def test_derivative_is_error_change_over_dt(self):
        pid = PID(KD=1.0)
        pid.pid_output(1.0, 0.1)
        self.assertAlmostEqual(pid.pid_output(3.0, 0.1), 20.0)

    def test_small_dt_is_raised_to_10_ms(self):
        pid = PID(KI=1.0, KD=1.0)
        pid.pid_output(1.0, 0.0)
        self.assertAlmostEqual(pid.integral, 0.01)
        pid.pid_output(2.0, 0.001)
        self.assertAlmostEqual(pid.derivative, 100.0)

    def test_reset_clears_state(self):
        pid = PID(KP=1.0, KI=1.0, KD=1.0)
        pid.pid_output(5.0, 0.1)
        pid.pid_output(7.0, 0.1)
        pid.reset()
        self.assertEqual(pid.integral, 0.0)
        self.assertEqual(pid.derivative, 0.0)
        self.assertIsNone(pid.previous_error)
        self.assertAlmostEqual(pid.pid_output(2.0, 0.1), 2.0 + 0.2)   # no derivative kick after reset

    def test_integral_removes_steady_state_error(self):
        # plant: x' = u - 1 (a constant pull); P alone leaves an offset, PI does not
        def run(ki):
            pid = PID(KP=2.0, KI=ki)
            x = 0.0
            for _ in range(2000):
                u = pid.pid_output(1.0 - x, 0.01)
                x += (u - 1.0) * 0.01
            return x
        self.assertLess(run(0.0), 0.6)
        self.assertAlmostEqual(run(2.0), 1.0, places=2)


if __name__ == "__main__":
    unittest.main()
