// Audit against Manim 0.22.1, area "indication": scenes whose numbers were measured in Manim with tools/compare_scene.py.
// Included into main() of test_core.cpp; use audit_scene(body, pr, info, t, &notes) and CHECK.
{
    mc::Project pr;
    mc::EvalInfo info;
    auto ob = [&](const char* id) -> MobPtr { auto it = info.objects.find(id); return it == info.objects.end() ? nullptr : it->second; };
    auto centre = [&](const char* id, double x, double y, double tol = 1e-3) {
        auto m = ob(id);
        return m && near(m->get_center().x, x, tol) && near(m->get_center().y, y, tol);
    };

    // MaintainPositionRelativeTo, MoveAlongPath and FocusOn read the other mobject as it is when their turn comes: one frame behind
    // an animation that comes later in the play, also inside an AnimationGroup
    CHECK(audit_scene("        a = Dot(LEFT)\n        b = Square(0.5).shift(UP)\n        self.add(a, b)\n"
                      "        self.play(MaintainPositionRelativeTo(b, a), a.animate(rate_func=linear).shift(RIGHT*3), run_time=1)\n", pr, info, 0.5));
    CHECK(centre("a", 0.5, 0) && centre("b", 1.4, 1));
    CHECK(audit_scene("        d = Dot()\n        q = Line(LEFT, RIGHT)\n        g = VGroup(q)\n        self.add(g, d)\n"
                      "        self.play(AnimationGroup(MoveAlongPath(d, q, rate_func=linear), g.animate(rate_func=linear).shift(UP*3)), run_time=1)\n", pr, info, 0.5));
    CHECK(centre("d", 0, 1.4) && centre("q", 0, 1.5));
    CHECK(audit_scene("        d = Dot()\n        self.add(d)\n"
                      "        self.play(FocusOn(d, run_time=1, rate_func=linear), d.animate(rate_func=linear).shift(RIGHT*3))\n", pr, info, 0.5));
    CHECK(centre("d", 1.5, 0));
    CHECK(audit_scene("        t = VGroup(Square(), Square().shift(RIGHT * 3))\n        self.add(t)\n"
                      "        self.play(Wiggle(t, lag_ratio=0.5, scale_value=2, rotation_angle=0, rate_func=linear), run_time=1)\n", pr, info, 0.3));
    CHECK(ob("t") && near(ob("t")->submobjects[0]->width(), 3.97711, 1e-3) && near(ob("t")->submobjects[1]->width(), 2.0));

    // Rotate(path_arc=0): the points go straight to the turned copy; about_edge is not used; a Rotate without it keeps to the circle
    CHECK(audit_scene("        s = Square().shift(RIGHT * 3)\n        c = Square().shift(LEFT)\n        self.add(s, c)\n"
                      "        self.play(Rotate(s, PI, path_arc=0, rate_func=linear), Rotate(c, PI / 2, about_edge=UL, rate_func=linear), run_time=1)\n", pr, info, 0.5));
    CHECK(centre("s", 3, 0) && ob("s")->width() < 1e-6);
    CHECK(centre("c", -1, 0) && near(ob("c")->width(), 2 * std::sqrt(2.0)));

    // turn_animation_into_updater / cycle_animation / always_* return the mobject; ApplyMethod and Homotopy; it begins at the call
    CHECK(audit_scene("        s = Square()\n        w = turn_animation_into_updater(ApplyMethod(s.shift, UP, run_time=0.5, rate_func=linear))\n"
                      "        s.shift(RIGHT)\n        self.add(w, always_shift(Dot(DOWN), RIGHT, 1))\n        self.wait(1)\n", pr, info, 10 / 30.0));
    CHECK(info.warnings.empty() && centre("s", 0, 0.6));
    // x, y = p[:2] in a function of a PhaseFlow; what an updater does to the mobject meanwhile stays
    CHECK(audit_scene("        s = Square()\n        def f(p):\n            x, y = p[:2]\n            return np.array([1, 0 * x * y, 0])\n        self.add(s)\n"
                      "        self.play(PhaseFlow(f, s, virtual_time=2, run_time=1))\n", pr, info, 0.5));
    CHECK(info.warnings.empty() && centre("s", 1, 0));

    // The halves of Circumscribe have run_time / 2 each, so lag_ratio makes the whole shorter; play(Flash(...), run_time=) stretches it
    CHECK(audit_scene("        s = Square()\n        self.add(s)\n        self.play(Circumscribe(s, fade_out=True, run_time=1, lag_ratio=0.5))\n"
                      "        self.play(Flash(s), run_time=0.6)\n        self.play(Circumscribe(s, Rectangle, False, False, 0.6, 0.4, RED, 1, 8))\n", pr, info, 0.2));
    CHECK(info.step_duration.size() == 3 && near(info.step_duration[0], 0.75) && near(info.step_duration[1], 0.6) && near(info.step_duration[2], 1.0));
    // Indicate(color=None) keeps the colours, color=[RED, BLUE] is a gradient
    CHECK(audit_scene("        s = Square(color=GREEN)\n        t = Square().shift(RIGHT * 3)\n        self.add(s, t)\n"
                      "        self.play(Indicate(s, color=None), Indicate(t, color=[RED, BLUE]), run_time=1)\n", pr, info, 0.5));
    CHECK(ob("s") && ob("s")->stroke_color == parse_color("GREEN") && near(ob("s")->width(), 2.4) && ob("t") && ob("t")->stroke_gradient.size() == 2);

    // A Blink that is over leaves its mobject alone: Rotate puts the style it began with back at every frame. Its Group goes on top.
    CHECK(audit_scene("        s = Square()\n        c = Circle()\n        self.add(s, c)\n"
                      "        self.play(Rotate(s, run_time=0.3), Wiggle(c, run_time=1), Blink(s, time_on=0.1, time_off=0.1))\n", pr, info, 0.5));
    CHECK(ob("s") && near(ob("s")->fill_opacity, 0) && near(ob("s")->stroke_opacity, 1));
    {
        auto scene = evaluate(pr, 0.5);
        CHECK(!scene.mobjects.empty() && !scene.mobjects.back()->family().empty() && scene.mobjects.back()->family().back()->type_name == "Square");
    }

    // The runner: remove_updater names the lambda the function was added as, index and call_updater stay
    {
        mc::FlatScript flat;
        std::string why;
        CHECK(mc::run_script("from manim import *\n\nclass A(Scene):\n    def construct(self):\n        s = {1: Square()}[1]\n        def f(m, dt): m.shift(RIGHT * dt)\n"
                             "        def g(m): m.rotate(0.1)\n        s.add_updater(f)\n        s.add_updater(g, index=0)\n        self.add(s)\n        self.wait(1)\n"
                             "        s.remove_updater(f)\n        cycle_animation(Homotopy(lambda x, y, z, t: (x, y + t, z), s))\n",
                             "a.py", "A", flat, why));
        size_t added = flat.code.find("square_1.add_updater(lambda mob, dt: "), removed = flat.code.find("square_1.remove_updater(lambda mob, dt: ");
        CHECK(added != std::string::npos && removed != std::string::npos && added < removed);
        CHECK(flat.code.find("add_updater(lambda mob: mob.rotate(0.1), index=0)") != std::string::npos);
        CHECK(flat.code.find("cycle_animation(Homotopy(") != std::string::npos);
    }
}
