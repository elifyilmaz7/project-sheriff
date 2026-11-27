from control.pid import PID


# According to the size of OUTLAW, the speed of Sheriff is adjusted.
class SpeedController(PID):
    def __init__(self, w_ref=400.0, v_max=1.5, KP=0.00375, KI=0.0, KD=0.0, integral_limit=None, max_heading=30.0, min_factor=0.3, stop_dist=300.0, slow_dist=800.0):
        super().__init__(KP, KI, KD, integral_limit)  # KP = 1.5/400, full speed when far, stops at 400 px
        self.w_ref = w_ref
        self.v_max = v_max
        self.max_heading = max_heading
        self.min_factor = min_factor
        self.stop_dist = stop_dist
        self.slow_dist = slow_dist

    def compute(self, box_width, visible, dt, heading_error=0.0, front_tof=None):
        if not visible or box_width is None:  # no target, stop
            self.reset()
            return 0.0

        # small box = far away = faster, 400 px = stop
        error = self.w_ref - box_width
        speed = self.pid_output(error, dt)
        speed = max(0.0, min(speed, self.v_max))

        # slow down if target is not in the middle, but not to 0 so it can still turn
        factor = 1.0 - abs(heading_error) / self.max_heading
        speed *= max(self.min_factor, factor)

        # obstacle in front
        if front_tof is not None:
            if front_tof <= self.stop_dist:
                speed = 0.0
            elif front_tof < self.slow_dist:
                speed *= (front_tof - self.stop_dist) / (self.slow_dist - self.stop_dist)

        return speed

    # new v_max from the UI
    def set_v_max(self, v_max):
        self.v_max = v_max
