from math import isfinite
from typing import Optional

from control.pid import PID


class CameraAngleController(PID):

    def __init__(
        self,
        kp: float,
        ki: float,
        kd: float,
        *,
        image_width: int = 640,
        min_pan_deg: float = -75.0,
        max_pan_deg: float = 75.0,
        initial_pan_deg: float = 0.0,
        deadband_px: float = 0.0,
        integral_limit: Optional[float] = None,
        max_pan_command_rate_deg_s: Optional[float] = None,
        servo_max_speed_deg_s: Optional[float] = None,
    ) -> None:
        gains = (kp, ki, kd)
        if not all(isfinite(gain) and gain >= 0.0 for gain in gains):
            raise ValueError("PID gains must be finite and non-negative")
        if not isfinite(image_width) or image_width <= 0:
            raise ValueError("image_width must be finite and positive")
        if not all(isfinite(value) for value in (min_pan_deg, max_pan_deg)):
            raise ValueError("Pan limits must be finite")
        if min_pan_deg >= max_pan_deg:
            raise ValueError("min_pan_deg must be less than max_pan_deg")
        if not isfinite(initial_pan_deg) or not (
            min_pan_deg <= initial_pan_deg <= max_pan_deg
        ):
            raise ValueError("initial_pan_deg must be within the pan limits")
        if not isfinite(deadband_px) or deadband_px < 0.0:
            raise ValueError("deadband_px must be finite and non-negative")
        if integral_limit is not None and (
            not isfinite(integral_limit) or integral_limit < 0.0
        ):
            raise ValueError("integral_limit must be finite and non-negative")
        if max_pan_command_rate_deg_s is not None and (
            not isfinite(max_pan_command_rate_deg_s)
            or max_pan_command_rate_deg_s <= 0.0
        ):
            raise ValueError("max_pan_command_rate_deg_s must be finite and positive")
        if servo_max_speed_deg_s is not None and (
            not isfinite(servo_max_speed_deg_s) or servo_max_speed_deg_s <= 0.0
        ):
            raise ValueError("servo_max_speed_deg_s must be finite and positive")

        super().__init__(KP=kp, KI=ki, KD=kd, integral_limit=integral_limit)

        self.image_width = float(image_width)
        self.min_pan_deg = float(min_pan_deg)
        self.max_pan_deg = float(max_pan_deg)
        self.deadband_px = float(deadband_px)
        self.max_pan_command_rate_deg_s = max_pan_command_rate_deg_s
        self.servo_max_speed_deg_s = servo_max_speed_deg_s

        self.pan_target_deg = float(initial_pan_deg)
        self.pan_actual_deg: Optional[float] = None
        self.pan_estimated_deg: Optional[float] = (
            float(initial_pan_deg) if servo_max_speed_deg_s is not None else None
        )
        self.pan_feedback_deg: Optional[float] = None
        self.pan_feedback_is_estimated = False
        self.last_error_px: Optional[float] = None
        self._received_actual_pan = False

    def step(
        self,
        cx: Optional[float],
        dt: float,
        *,
        target_found: bool = True,
        pan_actual_deg: Optional[float] = None,
    ) -> float:

        if not isfinite(dt) or dt <= 0.0:
            raise ValueError("dt must be finite and positive")

        # Match the minimum timestep used by the shared PID implementation.
        dt = max(float(dt), 0.01)

        self.pan_actual_deg = None
        self.pan_feedback_deg = None
        self.pan_feedback_is_estimated = False

        if pan_actual_deg is not None:
            if not isfinite(pan_actual_deg):
                raise ValueError("pan_actual_deg must be finite")
            self.pan_actual_deg = self._clamp(
                float(pan_actual_deg), self.min_pan_deg, self.max_pan_deg
            )
            self.pan_estimated_deg = self.pan_actual_deg
            self.pan_feedback_deg = self.pan_actual_deg
            # Synchronize the command once at startup, not on every frame:
            # the target command may lead the physical servo while it moves.
            if not self._received_actual_pan:
                self.pan_target_deg = self.pan_actual_deg
                self._received_actual_pan = True
        elif self.servo_max_speed_deg_s is not None:
            if self.pan_estimated_deg is None:
                self.pan_estimated_deg = self.pan_target_deg
            self.pan_estimated_deg = self._approach(
                self.pan_estimated_deg,
                self.pan_target_deg,
                self.servo_max_speed_deg_s * dt,
            )
            self.pan_feedback_deg = self.pan_estimated_deg
            self.pan_feedback_is_estimated = True

        if not target_found or cx is None:
            self.last_error_px = None
            self.reset()
            return self.pan_target_deg
        if not isfinite(cx):
            raise ValueError("cx must be finite")

        error_px = float(cx) - self.image_width / 2.0
        self.last_error_px = error_px
        pid_error = 0.0 if abs(error_px) <= self.deadband_px else error_px

        previous_integral = self.integral
        requested_rate = self.pid_output(pid_error, dt)
        pan_rate = self._limit_rate(requested_rate)
        candidate = self.pan_target_deg + pan_rate * dt
        bounded_target = self._clamp(candidate, self.min_pan_deg, self.max_pan_deg)

        target_saturated_outward = (
            (candidate > self.max_pan_deg and pan_rate > 0.0)
            or (candidate < self.min_pan_deg and pan_rate < 0.0)
        )
        rate_saturated_outward = (
            pan_rate != requested_rate and pid_error * requested_rate > 0.0
        )
        if target_saturated_outward or rate_saturated_outward:
            # Conditional integration prevents the shared PID's integral term
            # from winding up while the pan command is held at a limit. Keep
            # the already-limited movement for this frame; only undo the
            # integral accumulation that would otherwise persist.
            self.integral = previous_integral

        self.pan_target_deg = bounded_target
        return self.pan_target_deg

    def _limit_rate(self, rate: float) -> float:
        if self.max_pan_command_rate_deg_s is None:
            return rate
        return self._clamp(
            rate,
            -self.max_pan_command_rate_deg_s,
            self.max_pan_command_rate_deg_s,
        )

    @staticmethod
    def _approach(current: float, target: float, max_step: float) -> float:
        difference = target - current
        return current + CameraAngleController._clamp(difference, -max_step, max_step)

    @staticmethod
    def _clamp(value: float, lower: float, upper: float) -> float:
        return max(lower, min(upper, value))
