class ObstacleAvoider:
    
    def __init__(self, aggressiveness = 1.0):
        self.left_distance = 0.0
        self.front_distance = 0.0
        self.right_distance = 0.0
        self.aggressiveness = aggressiveness

    def update_distances(self, left= 4.0, front = 4.0, right =4.0):
        self.left_distance = left
        self.front_distance = front
        self.right_distance = right
        self.input_control()

    def input_control(self):
        self.left_distance = max(0.01, self.left_distance)
        self.front_distance = max(0.01, self.front_distance)
        self.right_distance = max(0.01, self.right_distance)

    def get_output(self):
        self.input_control()    
        left = (1/(self.left_distance))*self.aggressiveness
        right = (1/(self.right_distance))*self.aggressiveness
        return left, right
    
