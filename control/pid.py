class PID:
    def __init__(self, KP = 0.0, KI= 0.0, KD= 0.0, integral_limit = None):
        self.KP = KP
        self.KI = KI
        self.KD = KD

        self.integral = 0.0
        self.derivative = 0.0
        self.previous_error = None
        self.integral_limit = integral_limit #integral şişmesini abartmamak için

    def update(self, error, dt):
        dt = max(dt, 0.01)      #bölünme koruyucu
                                #not: 100 hz den daha hızlı çalışmamalı

        self.integral += error*dt   #riemann upper boundu yaklaşık intgral sayabiliriz
        if(self.integral_limit is not None):    #integral için maks limiti uygulama
            self.integral = min(self.integral, self.integral_limit)
            self.integral = max(self.integral, -self.integral_limit)
        
        if(self.previous_error is None): #ilk seferde çok büyük türev olmasın diye sınırlama
            self.derivative = 0.0
        else: 
            self.derivative = (error- self.previous_error)/dt #dt 0 a giderken türevin tanımı şeysi
        
        self.previous_error = error

    def calculate_output(self, error):  #düz pid formulü
        output = self.KP*error
        output += self.KI* self.integral
        output += self.KD* self.derivative
        return output

    def pid_output(self, error, dt): #tek fonksiyon olsun diye, loopta çağırırız bunu
        self.update(error, dt)
        return self.calculate_output(error)

    def reset(self): #integral şişerse falan resetlemeye kullanabiliriz. ama bu classta kullanmadım.
        self.integral = 0.0
        self.derivative = 0.0
        self.previous_error = None



    
    