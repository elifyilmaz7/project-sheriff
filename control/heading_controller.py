from pid import PID
class heading_controller:
    def __init__(self):
        self.controller = PID(1.0, 1.0, 1.0, 100.0)
        self.control_coeff = 1.0
    def convert_to_heading(self, signal):     #output signall i alıp control çıktısı ürettiriyor.
        rs = 5.0
        ls = 5.0

        ls += (signal)/2.0
        rs -= (signal)/2.0

        ls *= self.control_coeff
        rs *= self.control_coeff

        return rs, ls

    def heading_state(self, error, dt):
        signal = self.controller.pid_output(error=error, dt=dt)
        rs, rl = self.convert_to_heading(signal)
        if(rs >= 0):
            rs = max (0.1,rs)
        else:
            rs = min(-0.1, rs)
        return rl/rs

    def reset(self):
        self.controller.reset()
