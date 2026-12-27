// Audit against Manim 0.22.1, area "transform": scenes whose numbers were measured in Manim with tools/compare_scene.py.
// Included into main() of test_core.cpp; use audit_scene(body, pr, info, t, &notes) and CHECK.
{
    mc::Project pr;
    mc::EvalInfo info;
    auto ob = [&](const char* id) -> MobPtr { auto it = info.objects.find(id); return it == info.objects.end() ? nullptr : it->second; };
    auto ctr = [&](const char* id, double x, double y, double tol = 1e-3) {
        auto m = ob(id);
        return m && near(m->get_center().x, x, tol) && near(m->get_center().y, y, tol);
    };
    auto at = [&](const char* id, size_t k, double x, double y, double tol = 1e-3) {
        auto m = ob(id);
        return m && k < m->points.size() && near(m->points[k].x, x, tol) && near(m->points[k].y, y, tol);
    };
    auto hex = [](const Color& c) { return c.to_hex(); };

    // FadeTransform(stretch=False, dim_to_match=2): rescale_to_fit over z does nothing in a flat scene (the sizes stay)
    CHECK(audit_scene("        a = Rectangle(width=3, height=1).shift(LEFT*3)\n        b = Circle().shift(RIGHT*3)\n"
                      "        self.play(FadeTransform(a, b, stretch=False, dim_to_match=2, rate_func=linear), run_time=1)\n", pr, info, 0.5));
    CHECK(info.warnings.empty() && ob("a") && near(ob("a")->width(), 3.0) && ctr("a", 0, 0));

    // path_arc_centers / path_arc_axis / path_func are Transform's keywords in every subclass
    CHECK(audit_scene("        x = Square().shift(LEFT*2)\n        y = Circle()\n        z = Triangle().shift(RIGHT*2)\n"
                      "        self.play(CyclicReplace(x, y, z, path_arc_centers=[0, -1, 0], rate_func=linear), run_time=1)\n", pr, info, 0.5));
    CHECK(info.warnings.empty() && ctr("x", -0.70711, -1) && ctr("y", 0.7955, -0.91161) && ctr("z", -0.08839, 1.20971) && at("x", 0, 0, -0.29289));
    CHECK(audit_scene("        s = Square().shift(LEFT*3)\n        s.generate_target()\n        s.target.shift(RIGHT*5).rotate(1)\n"
                      "        self.play(MoveToTarget(s, path_arc=PI/2, path_arc_axis=IN, rate_func=linear), run_time=1)\n", pr, info, 0.5));
    CHECK(info.warnings.empty() && ctr("s", -0.5, 1.03553) && at("s", 0, -0.22965, 1.95694));
    CHECK(audit_scene("        s = Square().shift(LEFT*3)\n        s.save_state()\n        s.shift(RIGHT*4+UP)\n"
                      "        self.play(Restore(s, path_arc_centers=ORIGIN, path_arc=PI/2, rate_func=linear), run_time=1)\n", pr, info, 0.5));
    CHECK(info.warnings.empty() && ctr("s", -1.06066, 1.76777) && at("s", 0, -0.35355, 2.47487));
    CHECK(audit_scene("        s = Square().shift(LEFT)\n        self.play(ApplyMatrix([[1, 1], [0, 1]], s, path_arc=PI/2, rate_func=linear))\n", pr, info, 1.5));
    CHECK(info.warnings.empty() && near(info.total, 3.0) && ctr("s", -1, 0) && at("s", 0, 0.5, 0.79289));
    CHECK(audit_scene("        s = Square().shift(LEFT+UP)\n        self.play(ApplyComplexFunction(lambda z: z**2, s, path_arc=-PI/2, rate_func=linear))\n", pr, info, 0.5));
    CHECK(info.warnings.empty() && ctr("s", -0.25736, -0.67157) && at("s", 0, -1.58579, 0.17157));

    // FadeTransform.__init__ saves the state of its mobject: Restore afterwards has something to restore
    CHECK(audit_scene("        a = Square(color=RED)\n        b = Circle().shift(RIGHT*3)\n        self.play(FadeTransform(a, b), run_time=1)\n"
                      "        self.add(a)\n        a.shift(UP*2)\n        self.play(Restore(a), run_time=1)\n", pr, info, 2.0));
    CHECK(info.warnings.empty() && ctr("a", 0, 0));

    // TransformMatchingShapes.get_mobject_key: save_state() and restore() of every part, so an older saved state is replaced
    CHECK(audit_scene("        s = Square(color=RED)\n        c = Circle().shift(RIGHT*2)\n        s.save_state()\n        s.shift(LEFT*3).set_color(GREEN)\n"
                      "        src = VGroup(s, c)\n        tar = VGroup(Square().shift(DOWN*2), Triangle().shift(UP*2))\n        self.add(src)\n"
                      "        self.play(TransformMatchingShapes(src, tar), run_time=1)\n        self.add(s)\n        self.play(Restore(s), run_time=1)\n", pr, info, 2.0));
    CHECK(info.warnings.empty() && at("s", 0, -2, 1) && ob("s") && hex(ob("s")->stroke_color) == "#83C167");

    // a.generate_target().shift(UP): generate_target returns the target, so the calls after it move that one, also t = a.generate_target().scale(2)
    CHECK(audit_scene("        a = Square().shift(LEFT*2)\n        self.add(a)\n        a.generate_target().shift(UP)\n        self.play(MoveToTarget(a, rate_func=linear), run_time=1)\n"
                      "        t = a.generate_target().scale(2)\n        t.shift(RIGHT*4)\n        self.play(MoveToTarget(a, rate_func=linear), run_time=1)\n", pr, info, 1.5));
    CHECK(info.warnings.empty() && ctr("a", 0, 1) && near(ob("a")->width(), 3.0));
    CHECK(audit_scene("        a = Square().shift(LEFT*2)\n        t = a.generate_target().scale(2)\n        t.shift(RIGHT)\n        self.play(MoveToTarget(a, rate_func=linear), run_time=1)\n",
                      pr, info, 0.0));
    CHECK(info.warnings.empty() && ctr("a", -2, 0) && near(ob("a")->width(), 2.0));

    // generate_target / save_state of a member after its group has been arranged: the copy is made at that place
    CHECK(audit_scene("        a = Square()\n        b = Circle()\n        g = VGroup(a, b).arrange(RIGHT)\n        a.save_state()\n        g.shift(UP)\n        a.generate_target()\n"
                      "        a.target.shift(UP)\n        self.play(MoveToTarget(a), run_time=1)\n        self.play(Restore(a), run_time=1)\n", pr, info, 1.0));
    CHECK(info.warnings.empty() && ctr("a", -1.125, 2));
    audit_scene("        a = Square()\n        b = Circle()\n        g = VGroup(a, b).arrange(RIGHT)\n        a.save_state()\n        g.shift(UP)\n        a.generate_target()\n"
                "        a.target.shift(UP)\n        self.play(MoveToTarget(a), run_time=1)\n        self.play(Restore(a), run_time=1)\n", pr, info, 2.0);
    CHECK(ctr("a", -1.125, 0));

    // a mobject written inside the call of an .animate inside a Succession / with arguments of .animate
    CHECK(audit_scene("        a = Square()\n        self.play(Succession(a.animate(run_time=1).next_to(Dot(RIGHT*2), UP, buff=0), FadeIn(Dot(DOWN*3))))\n", pr, info, 1.0));
    CHECK(info.warnings.empty() && ctr("a", 2, 1.08));

    // the runner: how many members m.get_entries() has, asked of the engine by the name the runner gave it
    {
        FlatScript flat;
        std::string why;
        CHECK(part_behind_name({"m = Matrix([[1]])", "entries_1 = m.get_entries()", "        e = entries_1[1:3]"}, "e[0]") == "m.get_entries()[1:3][0]");
        CHECK(part_behind_name({"m = Matrix([[1]])"}, "m[0]") == "m[0]");
        CHECK(run_script("from manim import *\n\nclass A(Scene):\n    def construct(self):\n        ax = NumberLine([0, 3])\n        self.add(ax)\n"
                         "        self.play(*[x.animate.shift(UP * i) for i, x in enumerate(ax.ticks)], run_time=1)\n", "test.py", "", flat, why));
        CHECK(flat.code.find(".animate.shift(") != std::string::npos);
    }

    // FadeTransformPieces of a mobject without members: the pieces start from a VectorizedPoint, whose width is 0.01
    {
        auto f = std::make_shared<FadeTransform>(Square(), VGroup({Dot(), Square()}));
        f->pieces = true;
        f->rate_func = linear;
        f->begin();
        f->interpolate(0.5);
        const auto& to = f->mobject->submobjects[1];
        CHECK(near(to->submobjects[0]->width(), 0.085, 1e-6) && near(to->submobjects[1]->width(), 1.005, 1e-6));
    }
}
