from manim import *


class Formula(Scene):
    def construct(self):
        first = MathTex("a", "+", "b", "=", "c", font_size=96).move_to([-2, 1, 0])
        second = MathTex("a", "=", "c", "-", "d", font_size=96).move_to([2, -1, 0])
        self.add(first)
        self.play(TransformMatchingTex(first, second, transform_mismatches=True, run_time=2, rate_func=linear))
