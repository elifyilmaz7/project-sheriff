from control.pid import PID

SPEED_LIMIT = 1.5   # m/s, max wheel speed of the project


# Turns the heading error (camera angle, deg) into left and right wheel speeds
class heading_controller:
    def __init__(self, KP=0.03, KI=0.0, KD=0.0, integral_limit=100.0, base_speed=1.0):
        self.controller = PID(KP, KI, KD, integral_limit)
        self.control_coeff = 1.0
        self.base_speed = base_speed    # used when no speed is given

    # signal > 0 turns right (left wheel faster); speed comes from SpeedController
    def convert_to_heading(self, signal, speed=None):
        base = self.base_speed if speed is None else speed
        ls = (base + signal / 2.0) * self.control_coeff
        rs = (base - signal / 2.0) * self.control_coeff

        ls = max(-SPEED_LIMIT, min(SPEED_LIMIT, ls))
        rs = max(-SPEED_LIMIT, min(SPEED_LIMIT, rs))
        return rs, ls

    # left / right wheel ratio for the given error
    def heading_state(self, error, dt):
        signal = self.controller.pid_output(error=error, dt=dt)
        rs, ls = self.convert_to_heading(signal)
        if rs >= 0:
            rs = max(0.1, rs)
        else:
            rs = min(-0.1, rs)
        return ls / rs

    # wheel speeds (left, right) for the given error and forward speed
    def wheel_speeds(self, error, dt, speed, extra=0.0):
        signal = self.controller.pid_output(error=error, dt=dt) + extra
        rs, ls = self.convert_to_heading(signal, speed)
        return ls, rs

    def reset(self):
        self.controller.reset()
