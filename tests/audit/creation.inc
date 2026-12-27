// Audit against Manim 0.22.1, area "creation": scenes whose numbers were measured in Manim with tools/compare_scene.py.
// Included into main() of test_core.cpp; use audit_scene(body, pr, info, t, &notes) and CHECK.
{
    mc::Project pr;
    mc::EvalInfo info;
    auto ob = [&](const char* id) -> MobPtr { auto it = info.objects.find(id); return it == info.objects.end() ? nullptr : it->second; };
    auto centre = [&](const MobPtr& m, double x, double y) { return m && near(m->get_center().x, x) && near(m->get_center().y, y); };
    auto shown = [&](const MobPtr& g, std::vector<double> want) {  // the fill opacity of each member
        if (!g || g->submobjects.size() != want.size()) return false;
        for (size_t i = 0; i < want.size(); ++i) if (!near(g->submobjects[i]->fill_opacity, want[i])) return false;
        return true;
    };
    const std::string three = "        g = VGroup(*[Square(0.7) for i in range(3)]).arrange(RIGHT)\n";

    // get_sub_alpha is not limited to [0, 1]: a rate function that does not limit itself runs past the end (animation.py:420-427)
    CHECK(audit_scene(three + "        self.play(GrowFromCenter(g, lag_ratio=0.5, rate_func=lambda t: t**3))\n        self.wait(1)\n", pr, info, 1.5));
    CHECK(ob("g") && ob("g")->submobjects.size() == 3 && near(ob("g")->submobjects[0]->width(), 5.6) &&
          near(ob("g")->submobjects[1]->width(), 2.3625) && near(ob("g")->submobjects[2]->width(), 0.7));

    // ShowIncreasingSubsets: a negative count is a Python slice, int_func may be a lambda (creation.py:556-580)
    CHECK(audit_scene(three + "        self.play(ShowIncreasingSubsets(g, rate_func=rate_functions.ease_in_back))\n", pr, info, 0.4) && shown(ob("g"), {1, 1, 0}));
    CHECK(audit_scene(three + "        self.play(ShowIncreasingSubsets(g, int_func=lambda x: np.floor(x) + 1, rate_func=linear))\n", pr, info, 0.4) &&
          shown(ob("g"), {1, 1, 0}));
    // ShowSubmobjectsOneByOne only hides the members before the newest: running backwards leaves the later ones on (creation.py:656-665)
    CHECK(audit_scene(three + "        self.play(ShowSubmobjectsOneByOne(g, reverse_rate_function=True, rate_func=linear))\n", pr, info, 0.5) &&
          shown(ob("g"), {0, 1, 1}));

    // FadeOut.clean_up_from_scene is interpolate(0): with reverse_rate_function that is the faded end (fading.py:176-178)
    CHECK(audit_scene("        a = Square(fill_opacity=1)\n        b = Square(fill_opacity=1)\n        self.play(FadeOut(a, shift=UP), FadeOut(b, shift=UP, "
                      "reverse_rate_function=True))\n        self.add(a, b)\n        self.wait(1)\n", pr, info, 1.5));
    CHECK(centre(ob("a"), 0, 0) && near(ob("a")->fill_opacity, 1) && centre(ob("b"), 0, 1));
    // path_arc of FadeIn, and the options only the constructor reads: play(FadeIn(b), shift=UP) does not shift
    CHECK(audit_scene("        a = Square()\n        b = Square()\n        self.play(FadeIn(a, shift=UP, path_arc=PI))\n        self.play(FadeIn(b), shift=UP)\n", pr, info, 0.5));
    CHECK(centre(ob("a"), 0.5, -0.5));
    mc::evaluate(pr, 1.0, &info);
    CHECK(centre(ob("b"), 0, 0));

    // SpiralIn saves the state of each member at its starting place (creation.py:481-492)
    CHECK(audit_scene("        s = VGroup(Square(0.5), Circle(0.2).shift(RIGHT))\n        self.play(SpiralIn(s, scale_factor=1, rate_func=linear))\n", pr, info, 0.5));
    CHECK(ob("s") && ob("s")->submobjects.size() == 2 && centre(ob("s")->submobjects[0], 1.1875, 0) && centre(ob("s")->submobjects[1], -0.3125, 0));
    CHECK(ob("s") && centre(ob("s")->submobjects[0]->saved_state, -0.475, 0));

    // its places come from the constructor: an updater of a member, suspended while it plays, does not move them
    CHECK(audit_scene("        v = ValueTracker(0)\n        s = Square()\n        s.add_updater(lambda m: m.set_x(v.get_value()))\n        self.add(s)\n"
                      "        g = VGroup(s, Circle())\n        self.play(SpiralIn(g), v.animate.set_value(2))\n", pr, info, 0.5));
    CHECK(centre(ob("s"), 0, 0));

    // interpolate only visits members with points: FadeIn does not fade the DecimalNumber itself, and set_value() paints with its opacity
    CHECK(audit_scene("        n = DecimalNumber(0)\n        self.play(FadeIn(n), ChangeDecimalToValue(n, 5))\n", pr, info, 0.2));
    CHECK(ob("n") && near(ob("n")->fill_opacity, 1) && !ob("n")->family_with_points().empty() && near(ob("n")->family_with_points()[0]->fill_opacity, 1));
    // color=BLACK leaves a glyph the white stroke (width 0) that Write draws first; fill_opacity= does not reach the parts
    CHECK(audit_scene("        m = MathTex(\"x\", color=BLACK, fill_opacity=0.5)\n        self.add(m)\n", pr, info));
    if (ob("m") && !ob("m")->family_with_points().empty()) {
        auto* g = ob("m")->family_with_points()[0];
        CHECK(near(g->fill_color.r, 0) && near(g->stroke_color.r, 1) && near(g->fill_opacity, 0.5) && near(ob("m")->submobjects[0]->fill_opacity, 0));
    } else CHECK(false);
    // ShowSubmobjectsOneByOne of a part of a group
    CHECK(audit_scene("        g = VGroup(Square(), Circle(), Dot(), Triangle())\n        self.play(ShowSubmobjectsOneByOne(g[1:]))\n", pr, info, 1.0));
    CHECK(shown(ob("g"), {0, 0, 0, 1}));

    // the outline of DrawBorderThenFill: get_stroke_color() of a gradient is its first colour
    CHECK(audit_scene("        d = Square(stroke_color=[RED, BLUE], fill_opacity=1)\n        self.play(DrawBorderThenFill(d, run_time=1, rate_func=linear))\n", pr, info, 0.2));
    CHECK(ob("d") && near(ob("d")->stroke_width, 2));
    if (ob("d")) for (auto& row : ob("d")->stroke_rgbas()) CHECK(near(row.r, 0.98824) && near(row.g, 0.38431) && near(row.b, 0.33333));

    // Unwrite takes rate_func and does not pass it on; set_run_time / set_rate_func of a finished animation
    CHECK(audit_scene("        a = Square()\n        b = Circle()\n        self.play(Unwrite(a, rate_func=rush_into))\n"
                      "        self.play(FadeIn(b, shift=UP).set_run_time(0.5).set_rate_func(linear))\n", pr, info, 1.25));
    CHECK(centre(ob("b"), 0, -0.5) && info.step_duration.size() == 2 && near(info.step_duration[1], 0.5));

    // Animation subclasses and @override_animation of a script: the runner writes what they do
    FlatScript flat;
    std::string why;
    CHECK(run_script("from manim import *\nclass Pulse(Animation):\n    def __init__(self, m, factor=2, **kwargs):\n        self.factor = factor\n"
                     "        super().__init__(m, **kwargs)\n    def interpolate_mobject(self, alpha):\n        self.mobject.become(self.starting_mobject)\n"
                     "        self.mobject.scale(1 + (self.factor - 1) * self.rate_func(alpha))\n"
                     "class W(VGroup):\n    def __init__(self):\n        super().__init__()\n        self.box = Square()\n        self.add(self.box)\n"
                     "    @override_animation(FadeIn)\n    def _in(self, **kwargs):\n        return Create(self.box, **kwargs)\n"
                     "class A(Scene):\n    def construct(self):\n        a = Square()\n        self.play(Pulse(a, factor=3, run_time=0.1))\n"
                     "        self.play(FadeIn(W(), run_time=0.5))\n", "", "", flat, why));
    CHECK(flat.tables.size() == 1 && flat.code.find("UpdateFromAlphaFunc(") != std::string::npos);
    CHECK(flat.code.find("Create(") != std::string::npos && flat.code.find("FadeIn(") == std::string::npos);
}
