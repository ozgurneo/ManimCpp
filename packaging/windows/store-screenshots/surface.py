from manim import *


class WaveSurface(ThreeDScene):
    def construct(self):
        axes = ThreeDAxes(x_range=[-3, 3, 1], y_range=[-3, 3, 1], z_range=[-1.5, 1.5, 1], x_length=7, y_length=7, z_length=3.5)
        surface = Surface(
            lambda u, v: axes.c2p(u, v, np.sin(u) * np.cos(v)),
            u_range=[-3, 3], v_range=[-3, 3], resolution=(32, 32),
            fill_opacity=0.85, checkerboard_colors=[BLUE_D, TEAL_E],
        )
        title = Text("z = sin x · cos y", font_size=40).to_corner(UL)
        self.set_camera_orientation(phi=65 * DEGREES, theta=-45 * DEGREES)
        self.add_fixed_in_frame_mobjects(title)
        self.play(Create(axes), Write(title))
        self.play(Create(surface), run_time=2)
        self.move_camera(phi=55 * DEGREES, theta=30 * DEGREES, run_time=3)
        self.wait()
