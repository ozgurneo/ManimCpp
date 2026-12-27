from manim import *


class Hull(ThreeDScene):
    def construct(self):
        self.set_camera_orientation(phi=70 * DEGREES, theta=-45 * DEGREES)
        hull = ConvexHull3D(
            [-1.5, -1, -1], [1.5, -1, -1], [0, 1.5, -1], [0, 0, 1.5], [1, 1, 1], [0.1, 0.1, 0],
        )
        self.add(hull)
