from manim import *


class AreaUnderCurve(Scene):
    def construct(self):
        axes = Axes(x_range=[0, 5, 1], y_range=[0, 6, 1], x_length=9, y_length=5.5,
                    axis_config={"include_numbers": True}).shift(0.4 * DOWN)
        curve = axes.plot(lambda x: 0.25 * x ** 2 + 0.5 * x + 0.5, color=BLUE, x_range=[0, 4.6])
        area = axes.get_area(curve, x_range=[1, 4], color=[BLUE, GREEN], opacity=0.5)
        rects = axes.get_riemann_rectangles(curve, x_range=[1, 4], dx=0.25, color=[TEAL, YELLOW], fill_opacity=0.6)
        label = MathTex(r"f(x) = \tfrac{1}{4}x^2 + \tfrac{1}{2}x + \tfrac{1}{2}", color=BLUE, font_size=40).move_to(axes.c2p(0.25, 6.2), aligned_edge=UL)
        integral = MathTex(r"\int_1^4 f(x)\,dx = 9.375", color=GREEN, font_size=40).next_to(label, DOWN, aligned_edge=LEFT)
        self.play(Create(axes), run_time=1.5)
        self.play(Create(curve), Write(label))
        self.play(Create(rects), run_time=1.5)
        self.play(ReplacementTransform(rects, area))
        self.play(Write(integral))
        self.play(Indicate(integral))
        self.wait()
