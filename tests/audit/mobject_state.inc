// Audit against Manim 0.22.1, area "mobject_state": scenes whose numbers were measured in Manim with tools/compare_scene.py.
// Included into main() of test_core.cpp; use audit_scene(body, pr, info, t, &notes) and CHECK.
{
    Project pr;
    EvalInfo info;
    std::vector<std::string> said;
    auto shown = [&](const char* id) { return std::find(info.visible.begin(), info.visible.end(), id) != info.visible.end(); };
    auto alike = [](const Color& a, const Color& b) { return near(a.r, b.r, 1e-9) && near(a.g, b.g, 1e-9) && near(a.b, b.b, 1e-9); };  // (after an interpolation)
    auto kept = [&] { for (auto& n : said) if (n.find("kept as Python") != std::string::npos) return true; return false; };
    // the same through the runner (py_run.cpp), which a script that computes goes through
    auto run_scene = [&](const std::string& body, double t) {
        FlatScript flat;
        std::string why;
        pr = Project();
        info = EvalInfo();
        if (!run_script("from manim import *\n\nclass A(Scene):\n    def construct(self):\n" + body, "", "", flat, why)) return false;
        if (!Project::from_python(flat.code, pr, &said)) return false;
        evaluate(pr, t, &info);
        return true;
    };

    // FadeOut of a group: the members stay the same objects and get their opacity back (FadeOut.clean_up_from_scene: interpolate(0))
    CHECK(audit_scene("        s = Square()\n        g = VGroup(s, Circle().shift(RIGHT * 2))\n        self.play(FadeOut(g, shift=UP))\n        self.add(s)\n        self.wait()\n", pr, info, 1.5));
    CHECK(info.objects.count("s") && info.objects.count("g") && shown("s") && near(info.objects["s"]->stroke_opacity, 1) &&
          near(info.objects["s"]->get_center().y, 0, 1e-9) && info.objects["g"]->submobjects[0] == info.objects["s"]);
    // ... and of a shape with a member
    CHECK(audit_scene("        s = Square()\n        d = Dot(UP)\n        s.add(d)\n        self.play(FadeOut(s))\n        self.add(d)\n        self.wait()\n", pr, info, 1.5));
    CHECK(info.objects.count("d") && shown("d") && near(info.objects["d"]->fill_opacity, 1));
    // ShowPassingFlash of a group: its members have their whole outline afterwards
    CHECK(audit_scene("        c = Circle()\n        g = VGroup(c, Square())\n        self.play(ShowPassingFlash(g, time_width=0.5))\n        self.add(c)\n        self.wait()\n", pr, info, 1.5));
    CHECK(info.objects.count("c") && info.objects["c"]->points.size() == 32);
    // remover=True on another animation: the mobject keeps the state of the end (only FadeOut restores)
    CHECK(audit_scene("        a = Square(color=RED)\n        b = Circle(color=BLUE).shift(RIGHT)\n        self.play(Transform(a, b, remover=True))\n        self.add(a)\n        self.wait()\n", pr, info, 1.5));
    CHECK(info.objects.count("a") && shown("a") && near(info.objects["a"]->get_center().x, 1, 1e-6) && alike(info.objects["a"]->stroke_color, parse_color("BLUE")));
    CHECK(audit_scene("        a = Square(color=RED)\n        self.play(a.animate.shift(RIGHT * 2), remover=True)\n        self.add(a)\n        self.wait()\n", pr, info, 1.5));
    CHECK(info.objects.count("a") && near(info.objects["a"]->get_center().x, 2, 1e-6));

    // become(): written into the existing family; the names of the members stay those objects
    CHECK(audit_scene("        s = Square()\n        g = VGroup(s, Circle().shift(RIGHT * 2))\n        n = VGroup(Star(), Dot(UP))\n        self.add(g)\n        self.wait()\n"
                      "        g.become(n)\n        s.set_color(RED)\n        self.wait()\n", pr, info, 1.5));
    CHECK(info.objects.count("s") && info.objects["s"]->points.size() == 40 && info.objects["g"]->submobjects[0] == info.objects["s"] &&
          info.objects["s"]->stroke_color == parse_color("RED") && info.objects["s"]->type_name == "Square");
    // ... the shorter list of submobjects gets faded copies, on both sides (align_data)
    CHECK(audit_scene("        a = VGroup(*[Square(fill_opacity=0.3) for _ in range(5)]).arrange(RIGHT).scale(0.7)\n        b = VGroup(Circle(color=BLUE, fill_opacity=1), Triangle()).arrange(UP)\n"
                      "        a.become(b)\n        self.add(a)\n", pr, info, 0));
    CHECK(info.objects.count("a") && info.objects["a"]->submobjects.size() == 5 && info.objects["b"]->submobjects.size() == 5);
    if (info.objects.count("a") && info.objects["a"]->submobjects.size() == 5) {
        auto& sm = info.objects["a"]->submobjects;  // [circle, faded, faded, triangle, faded]
        CHECK(sm[0]->points.size() == 32 && near(sm[0]->fill_opacity, 1) && near(sm[1]->fill_opacity, 0) && near(sm[1]->stroke_opacity, 0) && near(sm[3]->stroke_opacity, 1));
    }
    // ... a group that becomes a shape keeps its submobjects and has no points itself
    CHECK(audit_scene("        g = VGroup(Square(), Circle())\n        g.become(Star())\n        self.add(g)\n", pr, info, 0));
    CHECK(info.objects.count("g") && info.objects["g"]->points.empty() && info.objects["g"]->submobjects.size() == 2 && info.objects["g"]->submobjects[0]->points.size() == 40);
    // ... only points and colours: cap_style, joint_type and the class stay
    CHECK(audit_scene("        a = Line(LEFT, RIGHT, stroke_width=20)\n        b = Line(DOWN, UP, stroke_width=30, color=RED).set_cap_style(CapStyleType.ROUND)\n        a.become(b)\n        self.add(a)\n", pr, info, 0));
    CHECK(info.objects.count("a") && info.objects["a"]->cap_style == 0 && near(info.objects["a"]->stroke_width, 30) && near(info.objects["a"]->end_point().y, 1, 1e-9));
    // ... match_depth and the depth of stretch=True
    CHECK(audit_scene("        a = Cube(side_length=1)\n        b = Cube(side_length=2)\n        a.become(b, match_depth=True)\n        self.add(a)\n", pr, info, 0));
    CHECK(info.objects.count("a") && near(info.objects["a"]->width(), 1, 1e-6) && near(info.objects["a"]->height(), 1, 1e-6));
    // restore() of a group: a member moved afterwards moves
    CHECK(audit_scene("        s = Square()\n        g = VGroup(s, Circle().shift(RIGHT * 2))\n        g.save_state()\n        g.shift(UP)\n        self.add(g)\n        self.wait()\n        g.restore()\n        s.shift(LEFT)\n        self.wait()\n", pr, info, 1.5));
    CHECK(info.objects.count("g") && near(info.objects["g"]->submobjects[0]->get_center().x, -1, 1e-9) && near(info.objects["g"]->submobjects[0]->get_center().y, 0, 1e-9));

    // .animate with a method whose parameter is called mobject, and the keywords of animate(...)
    said.clear();
    CHECK(audit_scene("        a = Square()\n        b = Circle().shift(RIGHT * 3)\n        self.add(a, b)\n        self.play(a.animate.become(b))\n        self.play(a.animate.match_x(a).match_height(b))\n", pr, info, 1, &said));
    CHECK(!kept() && near(info.total, 2) && info.objects.count("a") && info.objects["a"]->points.size() == 32 && near(info.objects["a"]->get_center().x, 3, 1e-6));
    CHECK(audit_scene("        a = Square(color=RED)\n        self.play(a.animate(remover=True).shift(RIGHT))\n        self.wait()\n", pr, info, 1.5));
    CHECK(!shown("a"));
    CHECK(audit_scene("        a = Square()\n        self.play(a.animate(reverse_rate_function=True, rate_func=rush_into).shift(RIGHT * 2))\n", pr, info, 0.5));
    CHECK(info.objects.count("a") && near(info.objects["a"]->get_center().x, 0.2804148661804326, 1e-6));  // (rate_func(1 - alpha))

    // z_index= of a constructor is the object's own; set_z_index() is the family's
    CHECK(audit_scene("        a = Square(z_index=3)\n        g = VGroup(a, Circle(), z_index=5)\n        h = VGroup(Dot(), Dot(UP)).set_z_index(2)\n        ar = Arrow(LEFT, RIGHT, z_index=4)\n        self.add(g, h, ar)\n", pr, info, 0));
    CHECK(info.objects.count("g") && near(info.objects["g"]->z_index, 5) && near(info.objects["a"]->z_index, 3) && near(info.objects["g"]->submobjects[1]->z_index, 0) &&
          near(info.objects["h"]->submobjects[1]->z_index, 2) && near(info.objects["ar"]->z_index, 4) && near(info.objects["ar"]->submobjects[0]->z_index, 0));
    CHECK(pr.to_python().find("VGroup(a, circle1, z_index=5)") != std::string::npos || pr.to_python().find("z_index=5)") != std::string::npos);

    // a wait with updaters: one update before its first frame (17 calls for 15 frames, with the one at the end)
    CHECK(audit_scene("        a = Square()\n        a.add_updater(lambda m, dt: m.shift(RIGHT * 0.1))\n        self.add(a)\n        self.wait(0.5)\n", pr, info, 10));
    CHECK(info.objects.count("a") && near(info.objects["a"]->points[0].x, 2.7, 1e-6));
    // an animation that ends resumes the updating of its mobject, which updates it once (Mobject.resume_updating): 15 + 1 + 1
    CHECK(audit_scene("        a = Square()\n        a.add_updater(lambda m: m.shift(RIGHT * 0.05))\n        self.add(a)\n        self.play(FadeToColor(a, RED), run_time=0.5)\n", pr, info, 10));
    CHECK(info.objects.count("a") && near(info.objects["a"]->get_center().x, 0.85, 1e-6));
    // ... in a LaggedStart the copies are made suspended (AnimationGroup.begin), and the end updates three times and once more
    CHECK(audit_scene("        a = Square()\n        b = Circle()\n        a.add_updater(lambda m: m.shift(RIGHT * 0.05))\n        b.add_updater(lambda m: m.shift(RIGHT * 0.05))\n        self.add(a, b)\n"
                      "        self.play(LaggedStart(FadeToColor(a, RED), FadeToColor(b, BLUE), lag_ratio=0.5), run_time=0.5)\n", pr, info, 10));
    CHECK(info.objects.count("a") && near(info.objects["a"]->get_center().x, 0.2, 1e-6) && near(info.objects["b"]->get_center().x, 0.2, 1e-6));
    // Rotate is a Transform to a rotated copy: what the updater adds is not turned
    CHECK(audit_scene("        a = Square()\n        a.add_updater(lambda m, dt: m.shift(RIGHT * dt * 3))\n        self.add(a)\n        self.play(Rotate(a, PI / 2), run_time=0.5)\n        self.wait(0.5)\n", pr, info, 10));
    CHECK(info.objects.count("a") && near(info.objects["a"]->points[6].x, 3.1333, 1e-3) && near(info.objects["a"]->points[6].y, -1, 1e-6));
    CHECK(audit_scene("        a = Square()\n        a.add_updater(lambda m, dt: m.shift(RIGHT * dt * 3))\n        self.add(a)\n        self.play(Rotating(a, PI / 2, run_time=0.5))\n", pr, info, 10));
    CHECK(info.objects.count("a") && near(info.objects["a"]->get_center().y, 0, 1e-6));

    // generate_target(): the methods of the object itself are not the target's
    CHECK(audit_scene("        a = Square()\n        a.generate_target()\n        a.target.shift(RIGHT * 3)\n        a.shift(LEFT)\n        a.target.set_color(GREEN)\n        a.set_color(RED)\n        self.add(a)\n        self.wait()\n", pr, info, 0.5));
    CHECK(info.objects.count("a") && near(info.objects["a"]->get_center().x, -1, 1e-9) && info.objects["a"]->stroke_color == parse_color("RED") && info.objects["a"]->target &&
          near(info.objects["a"]->target->get_center().x, 3, 1e-9) && info.objects["a"]->target->stroke_color == parse_color("GREEN"));
    // ... after the first step, and a.target[0]
    said.clear();
    CHECK(audit_scene("        a = VGroup(Square(), Circle())\n        self.add(a)\n        self.wait()\n        a.generate_target()\n        a.target.shift(UP)\n        a.target[0].set_color(RED)\n        self.play(MoveToTarget(a))\n", pr, info, 10, &said));
    CHECK(!kept() && near(info.total, 2) && info.objects.count("a") && near(info.objects["a"]->get_center().y, 1, 1e-6) && alike(info.objects["a"]->submobjects[0]->stroke_color, parse_color("RED")));
    // a.target = another mobject
    CHECK(audit_scene("        a = Square()\n        a.target = Circle(color=GREEN).shift(UP)\n        self.add(a)\n        self.play(MoveToTarget(a))\n", pr, info, 10));
    CHECK(info.objects.count("a") && near(info.objects["a"]->get_center().y, 1, 1e-6) && info.objects["a"]->points.size() == 32 && info.warnings.empty());
    // .animate replaces the target (_AnimationBuilder calls generate_target)
    CHECK(audit_scene("        a = Square()\n        a.generate_target()\n        a.target.shift(RIGHT * 3)\n        self.add(a)\n        self.play(a.animate.shift(UP))\n        self.play(MoveToTarget(a))\n", pr, info, 10));
    CHECK(info.objects.count("a") && near(info.objects["a"]->points[0].x, 1, 1e-6) && near(info.objects["a"]->points[0].y, 2, 1e-6));

    // Group has no set_fill / set_stroke: the members keep their style
    CHECK(audit_scene("        a = Group(Square(fill_opacity=0.5))\n        a.set_stroke(BLUE)\n        a.set_fill(RED)\n        self.add(a)\n", pr, info, 0));
    CHECK(info.objects.count("a") && info.objects["a"]->submobjects[0]->stroke_color == parse_color("WHITE") && near(info.objects["a"]->submobjects[0]->fill_opacity, 0.5));
    // family=False, recursive=False, buff=
    said.clear();
    CHECK(audit_scene("        s = Square(fill_opacity=1)\n        c = Circle(fill_opacity=0.5)\n        s.add(c)\n        s.set_opacity(0.3, family=False)\n        c.add_updater(lambda m, dt: m.shift(UP * dt))\n"
                      "        s.clear_updaters(recursive=False)\n        t = Square(fill_opacity=1).add(Dot())\n        t.fade(0.5, family=False)\n        u = Square().add_background_rectangle(buff=0.5)\n        self.add(s, t, u)\n", pr, info, 0, &said));
    CHECK(!kept() && info.objects.count("s") && near(info.objects["s"]->fill_opacity, 0.3) && near(info.objects["c"]->fill_opacity, 0.5) && info.objects["c"]->updaters.size() == 1 &&
          near(info.objects["t"]->fill_opacity, 0.5) && near(info.objects["t"]->submobjects[0]->fill_opacity, 1) && near(info.objects["u"]->submobjects[0]->width(), 3, 1e-6));
    // the methods of align_data, interpolate, force_direction, reset_points
    said.clear();
    CHECK(audit_scene("        a = Dot(color=GREY).to_edge(LEFT)\n        b = Dot(color=YELLOW).scale(10).to_edge(RIGHT)\n        m = VMobject().interpolate(a, b, alpha=0.3)\n        g = VGroup(Square(), Circle())\n        g.add_n_more_submobjects(3)\n"
                      "        s = Square()\n        k = VGroup(Circle(), Triangle())\n        s.align_data(k)\n        e = Square()\n        e.force_direction(\"CW\")\n        r = Triangle()\n        r.reset_points()\n        self.add(a, b, m, g, s, k, e, r)\n", pr, info, 0, &said));
    CHECK(!kept() && info.objects.count("m") && near(info.objects["m"]->width(), 0.16 + 0.3 * (1.6 - 0.16), 1e-6) && info.objects["g"]->submobjects.size() == 5 &&
          info.objects["s"]->points.empty() && info.objects["s"]->submobjects.size() == 2 && info.objects["r"]->points.empty());
    if (info.objects.count("e")) CHECK(near(info.objects["e"]->points[0].x, 1, 1e-9) && near(info.objects["e"]->points[0].y, 1, 1e-9) && near(info.objects["e"]->points[3].y, -1, 1e-9));  // (reversed: UR, then down to DR)
    // get_subcurve backwards on one curve: the part, reversed (partial_bezier_points with a > b)
    CHECK(audit_scene("        l = Line(LEFT, RIGHT)\n        d = l.get_subcurve(0.8, 0.2)\n        self.add(d)\n", pr, info, 0));
    CHECK(info.objects.count("d") && info.objects["d"]->points.size() == 4 && near(info.objects["d"]->points[0].x, 0.6, 1e-9) && near(info.objects["d"]->points[1].x, 0.2, 1e-9) && near(info.objects["d"]->points[3].x, -0.6, 1e-9));
    // a constructor written inside a call after the first step
    CHECK(audit_scene("        c = Square()\n        self.add(c)\n        self.wait()\n        c.add(Dot())\n        self.wait()\n", pr, info, 1.5));
    CHECK(info.objects.count("c") && info.objects["c"]->submobjects.size() == 1 && info.warnings.empty());

    // The runner: Manim's order of the members (_insert_submobjects, invert), the shape itself among its parts
    CHECK(run_scene("        g = VGroup(Square(), Circle()).arrange(RIGHT)\n        g.invert()\n        for i, m in enumerate(g):\n            m.shift(UP * i)\n        self.add(g)\n", 0));
    CHECK(info.objects.count("vgroup_1") && near(info.objects["circle_1"]->get_center().y, 0, 1e-9) && near(info.objects["square_1"]->get_center().y, 1, 1e-9));
    CHECK(run_scene("        a, b, c = Square(), Circle(), Triangle()\n        g = VGroup(a, b)\n        g.add_to_back(c)\n        g.add(c)\n        g.insert(1, c)\n        g.add(a, a)\n        for i, m in enumerate(g):\n            m.shift(UP * i)\n        self.add(g, Dot(RIGHT * len(g)))\n", 0));
    CHECK(info.objects.count("vgroup_1") && info.objects["vgroup_1"]->submobjects.size() == 3 && near(info.objects["circle_1"]->get_center().y, 1, 1e-9) &&  // [c, b, a]
          near(info.objects["triangle_1"]->get_center().y, 0.25, 1e-6) && near(info.objects["square_1"]->get_center().y, 2, 1e-9) && near(info.objects["dot_1"]->get_center().x, 3, 1e-9));
    CHECK(run_scene("        a = Square().add(Circle(), Dot())\n        for i, m in enumerate(a):\n            m.shift(RIGHT * i)\n        self.add(a, Dot(DOWN * len(a)))\n", 0));
    // (a[0] is the square itself, and moving it moves its members: 0 + 1 and 0 + 2 for them)
    CHECK(info.objects.count("square_1") && near(info.objects["circle_1"]->get_center().x, 1, 1e-9) && near(info.objects["dot_1"]->get_center().x, 2, 1e-9) && near(info.objects["dot_2"]->get_center().y, -3, 1e-9));
    // ... VGroup + and -, item assignment, get_family
    CHECK(run_scene("        g = VGroup(Square(), Circle())\n        h = g + Star()\n        k = h - g[0]\n        h[1] = Dot()\n        n = 0\n        for m in h.family_members_with_points():\n            m.set_color(RED)\n            n += 1\n        self.add(h, k, Dot(RIGHT * n + UP * len(h.get_family())))\n", 0));
    CHECK(info.objects.count("vgroup_2") && info.objects["vgroup_2"]->submobjects.size() == 3 && info.objects["vgroup_2"]->submobjects[1]->type_name == "Dot" &&
          info.objects["vgroup_3"]->submobjects.size() == 2 && info.objects["star_1"]->stroke_color == parse_color("RED") && info.objects["square_1"]->stroke_color == parse_color("RED"));
    if (info.objects.count("dot_2")) CHECK(near(info.objects["dot_2"]->get_center().x, 3, 1e-9) && near(info.objects["dot_2"]->get_center().y, 4, 1e-9));
}
