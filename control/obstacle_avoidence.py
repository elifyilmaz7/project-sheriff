from math import isfinite
from typing import Optional, Tuple


class ObstacleAvoider:
    """
    Sol, ön ve sağ mesafe sensörlerinden (ToF) gelen verilere göre
    kaçınma ağırlıkları ve net dönüş sapması (steering bias) üretir.
    
    Not: Varsayılan mesafe birimi metre (m) olarak ayarlanmıştır.
    Eğer sensörler milimetre (mm) döndürüyorsa safe_distance=800.0,
    min_distance=50.0 gibi değerlerle başlatabilirsiniz.
    """

    def __init__(
        self,
        aggressiveness: float = 1.0,
        safe_distance: float = 1.0,
        min_distance: float = 0.05,
        max_repulsion: float = 10.0,
    ) -> None:
        if min_distance <= 0.0:
            raise ValueError("min_distance sıfırdan büyük olmalıdır")
        if safe_distance <= min_distance:
            raise ValueError("safe_distance, min_distance değerinden büyük olmalıdır")

        self.aggressiveness = float(aggressiveness)
        self.safe_distance = float(safe_distance)
        self.min_distance = float(min_distance)
        self.max_repulsion = float(max_repulsion)

        self.left_distance = self.safe_distance
        self.front_distance = self.safe_distance
        self.right_distance = self.safe_distance

    def _sanitize_distance(self, distance: Optional[float]) -> float:
        """None veya geçersiz okumaları güvenli mesafeye, çok yakın okumaları alt limite çeker."""
        if distance is None or not isfinite(distance):
            return self.safe_distance
        return max(self.min_distance, float(distance))

    def input_control(self) -> None:
        self.left_distance = self._sanitize_distance(self.left_distance)
        self.front_distance = self._sanitize_distance(self.front_distance)
        self.right_distance = self._sanitize_distance(self.right_distance)

    def update_distances(
        self,
        left: Optional[float] = 4.0,
        front: Optional[float] = 4.0,
        right: Optional[float] = 4.0,
    ) -> None:
        self.left_distance = left
        self.front_distance = front
        self.right_distance = right
        self.input_control()

    def _calculate_repulsion(self, distance: float) -> float:
        """
        Engel safe_distance dışındaysa 0.0 döndürür (gereksiz salınımı önler).
        Engel yaklaştıkça 0'dan başlayarak hiperbolik olarak artan bir itme kuvveti üretir.
        """
        if distance >= self.safe_distance:
            return 0.0

        # Sınırda (distance == safe_distance) kesintisiz 0.0 geçişi sağlar
        repulsion = ((1.0 / distance) - (1.0 / self.safe_distance)) * self.aggressiveness
        return min(repulsion, self.max_repulsion)

    def get_output(self) -> Tuple[float, float]:
        """Sol ve sağ engel itme ağırlıklarını (left_repulsion, right_repulsion) döndürür."""
        self.input_control()
        left_repulsion = self._calculate_repulsion(self.left_distance)
        right_repulsion = self._calculate_repulsion(self.right_distance)
        return left_repulsion, right_repulsion

    def get_steering_offset(self) -> float:
        """
        Doğrudan yönelim (heading) kontrolcüsüne eklenebilecek net kaçınma sinyali.
        Pozitif değer sağa, negatif değer sola kaçışı temsil eder.
        """
        left_rep, right_rep = self.get_output()
        offset = left_rep - right_rep
        # obstacle in front: turn to the side with more space (right if both are the same)
        front_rep = self._calculate_repulsion(self.front_distance)
        if front_rep > 0.0:
            offset += front_rep if self.right_distance >= self.left_distance else -front_rep
        return offset
