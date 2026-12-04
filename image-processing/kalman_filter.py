import numpy as np

class TargetTracker:
    def __init__(self, dt=1.0/30.0):
        self.dt = dt
        # Durum vektörü: [cx, cy, w, h, vx, vy, vw] 
        self.x = np.zeros((7, 1))
        
        # Durum Geçiş Matrisi (F)
        self.F = np.eye(7)
        self.F[0, 4] = self.dt  # cx = cx + vx*dt
        self.F[1, 5] = self.dt  # cy = cy + vy*dt
        self.F[2, 6] = self.dt  # w = w + vw*dt
        
        # OVERSHOOTING ÇÖZÜMÜ: Hıza sürtünme (damping) ekliyoruz. 
        # 1.0 yerine 0.8 veya 0.7 yaparak hedefin kaybolduğu anlarda kutunun fren yapmasını sağlarız.
        damping_factor = 0.75 
        self.F[4, 4] = damping_factor  # vx sönümleme
        self.F[5, 5] = damping_factor  # vy sönümleme
        self.F[6, 6] = damping_factor  # vw sönümleme
        
        # Ölçüm Matrisi (H)
        self.H = np.zeros((4, 7))
        self.H[0, 0] = 1
        self.H[1, 1] = 1
        self.H[2, 2] = 1
        self.H[3, 3] = 1
        
        # MATRİS YUMUŞATMASI:
        # Q: Süreç gürültüsü. Konum için düşük, hız için yüksek tutarak hıza körü körüne güvenmesini engelliyoruz.
        self.Q = np.eye(7) * 0.5 
        self.Q[4:, 4:] = np.eye(3) * 2.0  
        
        # R: YOLO ölçüm gürültüsü. YOLO'nun ufak titremelerini yoksayması için biraz artırdık.
        self.R = np.eye(4) * 25.0 
        
        # P: Hata kovaryansı. Başlangıçta sisteme güvensizlik (yüksek değer).
        self.P = np.eye(7) * 500.0  
        
        self.missed_frames = 0
        self.max_missed = 15
        self.is_tracking = False

    def predict(self):
        self.x = np.dot(self.F, self.x)
        self.P = np.dot(np.dot(self.F, self.P), self.F.T) + self.Q
        return self.x[:4].flatten()

    def update(self, measurement):
        z = np.array(measurement).reshape(4, 1)
        
        S = np.dot(self.H, np.dot(self.P, self.H.T)) + self.R
        K = np.dot(np.dot(self.P, self.H.T), np.linalg.inv(S))
        
        y = z - np.dot(self.H, self.x)
        self.x = self.x + np.dot(K, y)
        self.P = np.dot((np.eye(7) - np.dot(K, self.H)), self.P)
        
        return self.x[:4].flatten()
    
    def initiate(self, measurement):
        self.x[:4, 0] = measurement
        self.x[4:, 0] = 0 
        self.P = np.eye(7) * 1000.0
        self.is_tracking = True
        self.missed_frames = 0
