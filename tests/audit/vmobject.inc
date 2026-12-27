// Audit against Manim 0.22.1, area "vmobject": scenes whose numbers were measured in Manim with tools/compare_scene.py.
// Included into main() of test_core.cpp; use audit_scene(body, pr, info, t, &notes) and CHECK.
{
    mc::Project pr;
    mc::EvalInfo info;
    std::vector<std::string> notes;
    auto mob = [&](const char* id) -> mc::VMobject& { static mc::VMobject none; auto it = info.objects.find(id); return it != info.objects.end() && it->second ? *it->second : none; };
    auto rgb = [](const mc::Color& c, double r, double g, double b, double a) { return near(c.r, r, 2e-3) && near(c.g, g, 2e-3) && near(c.b, b, 2e-3) && near(c.a, a, 2e-3); };
    auto dir = [](const mc::VMobject& m, double x, double y) { return near(m.sheen_direction.x, x, 1e-3) && near(m.sheen_direction.y, y, 1e-3); };
    const double R[3] = {0.98824, 0.38431, 0.33333}, B[3] = {0.34510, 0.76863, 0.86667}, Y[3] = {0.96863, 0.85098, 0.43529};

    // VMobject.rotate / flip turn the sheen direction (rotate_sheen_direction first); an arrow tip is turned when it is placed,
    // an ArcBetweenPoints by put_start_and_end_on; a DecimalNumber's init_colors gives the family the direction of the number
    CHECK(audit_scene("        a = Square().set_fill([RED, BLUE], 1).rotate(PI/2)\n        b = Square().set_sheen(0.5, UP).flip(RIGHT)\n"
                      "        c = Arrow(LEFT, RIGHT)\n        d = Arrow(LEFT, UP)\n        e = ArcBetweenPoints(LEFT, RIGHT)\n"
                      "        f = VGroup(Square(), Circle()).rotate(PI)\n        self.add(a, b, c, d, e, f)\n", pr, info));
    CHECK(dir(mob("a"), -1, -1) && dir(mob("b"), 0, -1));
    CHECK(mob("c").submobjects.size() == 1 && dir(mob("c"), -1, 1) && dir(*mob("c").submobjects[0], 1, -1));
    CHECK(mob("d").submobjects.size() == 1 && dir(*mob("d").submobjects[0], 1.41421, 0));
    CHECK(dir(mob("e"), 1.41421, 0));
    CHECK(mob("f").submobjects.size() == 2 && dir(mob("f"), 1, -1) && dir(*mob("f").submobjects[1], 1, -1));
    // Text: flip(RIGHT) of the SVG leaves the direction DL on the text and its glyphs; the glyph strokes stay white with gradient=
    CHECK(audit_scene("        t = Text('ab', gradient=(BLUE, GREEN))\n        p = Paragraph('ab')\n        self.add(t, p)\n", pr, info));
    CHECK(mob("t").submobjects.size() == 2 && dir(mob("t"), -1, -1) && dir(*mob("t").submobjects[0], -1, -1));
    if (mob("t").submobjects.size() == 2) {
        CHECK(rgb(mob("t").submobjects[0]->fill_color, B[0], B[1], B[2], 1) && rgb(mob("t").submobjects[0]->stroke_color, 1, 1, 1, 1));
        CHECK(rgb(mob("t").submobjects[1]->stroke_color, 1, 1, 1, 1));
    }
    CHECK(mob("p").submobjects.size() == 1 && dir(mob("p"), -1, 1) && dir(*mob("p").submobjects[0], -1, 1) && !mob("p").submobjects[0]->submobjects.empty() &&
          dir(*mob("p").submobjects[0]->submobjects[0], -1, -1));

    // Transform interpolates the rgba rows, the sheen factor and the direction (interpolate_color); smooth(0.25) = 0.0701
    CHECK(audit_scene("        a = Square(fill_opacity=1, color=BLUE).set_sheen(0.5, UP)\n        b = Circle(fill_opacity=1, color=RED).set_sheen(-0.5, RIGHT)\n"
                      "        self.play(Transform(a, b))\n", pr, info, 0.25));
    {
        auto rows = mob("a").fill_rgbas();
        CHECK(rows.size() == 2 && rgb(rows[0], 0.39018, 0.74169, 0.82928, 1) && rgb(rows[1], 0.82008, 0.92990, 0.92990, 1));
        CHECK(near(mob("a").sheen_factor, 0.42990, 1e-3) && dir(mob("a"), 0.0701, 0.9299));
    }
    // Rotate is a Transform to the turned copy (the direction goes straight there); Rotating turns it
    CHECK(audit_scene("        a = Square(fill_opacity=1, color=BLUE).set_sheen(0.5, UP)\n        b = Square(fill_opacity=1, color=BLUE).set_sheen(0.5, UP)\n"
                      "        self.play(Rotate(a, PI), Rotating(b, angle=PI, run_time=1))\n", pr, info, 0.25));
    CHECK(dir(mob("a"), 0, 0.85979) && dir(mob("b"), -0.70711, 0.70711));
    // align_rgbas: the shorter list is stretched (RED, RED, BLUE), from the first frame on
    CHECK(audit_scene("        a = Square().set_fill([RED, BLUE], 1)\n        b = Circle().set_fill([RED, YELLOW, GREEN], 0.7)\n        self.play(Transform(a, b))\n", pr, info, 0));
    {
        auto rows = mob("a").fill_rgbas();
        CHECK(rows.size() == 3 && rgb(rows[0], R[0], R[1], R[2], 1) && rgb(rows[1], R[0], R[1], R[2], 1) && rgb(rows[2], B[0], B[1], B[2], 1));
        audit_scene("        a = Square().set_fill([RED, BLUE], 1)\n        b = Circle().set_fill([RED, YELLOW, GREEN], 0.7)\n        self.play(Transform(a, b))\n", pr, info, 0.5);
        rows = mob("a").fill_rgbas();
        CHECK(rows.size() == 3 && rgb(rows[1], 0.97843, 0.61765, 0.38431, 0.85) && rgb(rows[2], 0.42941, 0.76275, 0.63529, 0.85));
    }

    // update_rgbas_array: a shorter list is stretched to the rows that are there; one colour with a sheen is two rows, stretched
    // likewise; set_sheen(0) leaves the rows; a list of opacities is paired with the colours (make_even)
    CHECK(audit_scene("        a = Square().set_fill([RED, GREEN, BLUE], 1).set_fill([WHITE, BLACK])\n"
                      "        c = Square(fill_opacity=1).set_sheen(0.5, UP).set_fill([RED, GREEN, BLUE]).set_fill(YELLOW)\n"
                      "        d = Square(fill_opacity=1, color=BLUE).set_sheen(0.5, UP).set_sheen(0)\n"
                      "        e = Square().set_fill([RED, GREEN], [0.2, 1, 0.5]).set_stroke(opacity=[1, 0])\n"
                      "        n = Triangle(fill_opacity=1).set_sheen(0.4, LEFT).match_style(Square(color=YELLOW, fill_opacity=0.7))\n"
                      "        self.add(a, c, d, e, n)\n", pr, info, 0, &notes));
    CHECK(notes.empty());
    {
        auto a = mob("a").fill_rgbas(), c = mob("c").fill_rgbas(), d = mob("d").fill_rgbas(), e = mob("e").fill_rgbas(), es = mob("e").stroke_rgbas(), n = mob("n").fill_rgbas();
        CHECK(a.size() == 3 && rgb(a[0], 1, 1, 1, 1) && rgb(a[1], 1, 1, 1, 1) && rgb(a[2], 0, 0, 0, 1));
        CHECK(c.size() == 3 && rgb(c[0], Y[0], Y[1], Y[2], 1) && rgb(c[1], Y[0], Y[1], Y[2], 1) && rgb(c[2], 1, 1, 0.93529, 1));
        CHECK(d.size() == 2 && mob("d").sheen_factor == 0 && rgb(d[0], B[0], B[1], B[2], 1) && rgb(d[1], 0.84510, 1, 1, 1));
        CHECK(e.size() == 3 && rgb(e[0], R[0], R[1], R[2], 0.2) && rgb(e[1], R[0], R[1], R[2], 1) && rgb(e[2], 0.51373, 0.75686, 0.40392, 0.5));
        CHECK(es.size() == 2 && rgb(es[0], 1, 1, 1, 1) && rgb(es[1], 1, 1, 1, 0));
        // match_style is set_style(**get_style()): without a sheen on the other mobject the own factor and direction stay
        CHECK(n.size() == 2 && rgb(n[0], Y[0], Y[1], Y[2], 0.7) && rgb(n[1], 1, 1, 0.83529, 0.7) && near(mob("n").sheen_factor, 0.4) && dir(mob("n"), -1, 0));
    }
    // set_sheen on a group: "reset color" gives the members the first colour of the group (white)
    CHECK(audit_scene("        g = VGroup(Square(color=RED, fill_opacity=1), Circle(color=BLUE)).set_sheen(0.5, UP)\n        self.add(g)\n", pr, info));
    CHECK(mob("g").submobjects.size() == 2 && rgb(mob("g").submobjects[0]->fill_rgbas()[0], 1, 1, 1, 1) && rgb(mob("g").submobjects[1]->stroke_rgbas()[0], 1, 1, 1, 1) &&
          dir(*mob("g").submobjects[1], 0, 1));
    // set_color_by_gradient: set_color(colour, family=False) on every member (an old list goes); one argument is set_color(argument)
    CHECK(audit_scene("        a = Square().set_fill([RED, BLUE], 1)\n        g = VGroup(a, Circle(fill_opacity=1)).arrange()\n        g.set_color_by_gradient(GREEN, YELLOW)\n"
                      "        h = Square(stroke_width=30).set_color_by_gradient([RED, BLUE])\n        self.add(g, h)\n", pr, info));
    CHECK(mob("a").fill_gradient.empty() && rgb(mob("a").fill_color, 0.51373, 0.75686, 0.40392, 1));
    CHECK(mob("h").stroke_rgbas().size() == 2 && rgb(mob("h").stroke_rgbas()[1], B[0], B[1], B[2], 1));
    // a background stroke has rows of its own; shade_in_3d= is kept (the 2D camera then runs the gradient from the first point)
    CHECK(audit_scene("        a = Square(fill_opacity=1).set_background_stroke(color=[RED, BLUE], width=40)\n"
                      "        b = Square(fill_opacity=1, color=BLUE, shade_in_3d=True).set_sheen(0.4, UP)\n"
                      "        c = Square(sheen_factor=0.5, color=RED)\n        self.add(a, b, c)\n", pr, info));
    CHECK(mob("a").stroke_rgbas(true).size() == 2 && rgb(mob("a").stroke_rgbas(true)[1], B[0], B[1], B[2], 1) && near(mob("a").background_stroke_width, 40));
    CHECK(mob("b").shade_in_3d && mob("b").fill_rgbas().size() == 2);
    CHECK(mob("c").stroke_rgbas(true).size() == 2 && rgb(mob("c").stroke_rgbas(true)[1], 0.5, 0.5, 0.5, 1));
    // fill_opacity and stroke_opacity are plain attributes: assigning them, or set(), changes nothing that is drawn
    CHECK(audit_scene("        a = Square()\n        a.fill_opacity = 0.5\n        a.stroke_opacity = 0.1\n        b = Square().set(fill_opacity=1)\n        self.add(a, b)\n", pr, info));
    CHECK(mob("a").fill_opacity == 0 && mob("a").stroke_opacity == 1 && mob("b").fill_opacity == 0);
    // Mobject.add: a mobject is a member once, at the place it was given last; adding it again moves it to the end
    CHECK(audit_scene("        s = Square()\n        c = Circle()\n        t = Triangle()\n        g = VGroup(s, c, s, t, c)\n        g.add(s)\n        self.add(g)\n", pr, info));
    CHECK(mob("g").submobjects.size() == 3 && mob("g").submobjects[0].get() == &mob("t") && mob("g").submobjects[1].get() == &mob("c") && mob("g").submobjects[2].get() == &mob("s"));
    // LaggedStart over the members of VGroup(s, c, s): two animations, 1.5 s
    CHECK(audit_scene("        s = Square()\n        c = Circle(fill_opacity=0.5)\n        g = VGroup(s, c, s)\n        self.play(LaggedStart(*[FadeIn(m) for m in g], lag_ratio=0.5))\n", pr, info, 9));
    CHECK(near(info.total, 1.5) && mob("s").stroke_opacity == 1);
    // g.submobjects is the list itself: reverse / append / pop change the group (the runner writes them as calls of the group)
    {
        FlatScript flat;
        std::string why;
        CHECK(run_script("from manim import *\nclass A(Scene):\n    def construct(self):\n        a = Square()\n        b = Circle()\n        c = Triangle()\n"
                         "        g = VGroup(a, b, a)\n        g.submobjects.reverse()\n        g.submobjects.append(c)\n        g.submobjects.pop(0)\n"
                         "        self.add(Integer(len(g)), *[m.copy() for m in g])\n", "", "", flat, why));
        auto has = [&](const char* line) { return flat.code.find(std::string("        ") + line + "\n") != std::string::npos; };
        CHECK(has("vgroup_1.invert()") && has("vgroup_1.add(triangle_1)") && has("vgroup_1.remove(square_1)") && has("integer_1 = Integer(2)"));
    }
    notes.clear();
    // VDict: d[key] = m removes the member the key had; zip(...) and a list of pairs are mappings too
    CHECK(audit_scene("        s = Square()\n        c = Circle()\n        t = Triangle()\n        d = VDict({'s': s, 'c': c})\n        d['s'] = t\n"
                      "        e = VDict(zip(['a', 'b'], [Dot(LEFT), Star()]))\n        f = VDict([('x', Dot())])\n        f.add([('y', Square()), ('z', Circle())])\n"
                      "        self.add(d, e, f)\n        self.wait()\n        d['c'] = Star()\n        self.wait()\n", pr, info, 2, &notes));
    CHECK(notes.empty() && info.warnings.empty());
    CHECK(mob("d").submobjects.size() == 2 && mob("d").submobjects[0]->type_name == "Triangle" && mob("d").submobjects[1]->type_name == "Star");
    CHECK(mob("e").submobjects.size() == 2 && mob("e").submobjects[0]->type_name == "Dot" && mob("e").submobjects[1]->type_name == "Star");
    CHECK(mob("f").submobjects.size() == 3 && mob("f").submobjects[2]->type_name == "Circle");
    // VDict(show_keys=True): a member added later gets its key label as well
    CHECK(audit_scene("        sq = Square()\n        r = Rectangle()\n        d = VDict([('s', sq)], show_keys=True)\n        d['r'] = r\n        self.add(d)\n", pr, info));
    CHECK(mob("sq").submobjects.size() == 1 && mob("r").submobjects.size() == 1);
    // VMobject(make_smooth_after_applying_functions=..., pre_function_handle_to_anchor_scale_factor=...) are read by apply_function
    CHECK(audit_scene("        a = VMobject(make_smooth_after_applying_functions=True).set_points_as_corners([3*LEFT, UP, 3*RIGHT])\n"
                      "        a.apply_function(lambda p: p + 0.5 * np.array([0, np.sin(p[0]), 0]))\n"
                      "        b = Circle(pre_function_handle_to_anchor_scale_factor=0.5).apply_function(lambda p: p + 0.5 * np.array([0, np.sin(p[0]), 0]))\n"
                      "        self.add(a, b)\n", pr, info));
    CHECK(mob("a").points.size() == 8 && near(mob("a").points[2].x, -1.0, 1e-3) && near(mob("a").points[2].y, 0.9765, 1e-3));
    CHECK(mob("b").points.size() == 32 && near(mob("b").points[1].y, 0.68595, 1e-3) && near(mob("b").points[2].x, 0.89464, 1e-3) && near(mob("b").points[2].y, 0.91272, 1e-3));
    // family=False on set_opacity, fade and match_style; force_direction, append_vectorized_mobject, set_location / get_location
    notes.clear();
    CHECK(audit_scene("        c = Circle(radius=0.5, fill_opacity=1)\n        s = Square(color=RED, fill_opacity=0.8)\n        s.add(c)\n        s.fade(0.75, family=False)\n"
                      "        d = Dot()\n        t = Triangle()\n        t.add(d)\n        t.set_opacity(0.3, family=False)\n"
                      "        e = Dot()\n        u = Triangle()\n        u.add(e)\n        u.match_style(Square(color=GREEN, fill_opacity=0.5, stroke_width=10), family=False)\n"
                      "        q = Square().force_direction('CW')\n        k = Circle().force_direction('CCW')\n"
                      "        w = Square(fill_opacity=1).append_vectorized_mobject(Circle(radius=0.5))\n"
                      "        p = VectorizedPoint(LEFT)\n        f = always_redraw(lambda: Square(side_length=0.5).move_to(p.get_location()))\n"
                      "        self.add(s, t, u, q, k, w, f, p)\n        self.play(p.animate.set_location(2*RIGHT))\n", pr, info, 1, &notes));
    CHECK(notes.empty() && info.warnings.empty() && near(info.total, 1));
    CHECK(near(mob("s").fill_opacity, 0.2) && near(mob("s").stroke_opacity, 0.25) && mob("c").fill_opacity == 1);
    CHECK(near(mob("t").stroke_opacity, 0.3) && mob("d").fill_opacity == 1);
    CHECK(near(mob("u").stroke_width, 10) && near(mob("u").fill_opacity, 0.5) && near(mob("e").stroke_width, 0) && rgb(mob("e").fill_color, 1, 1, 1, 1));
    CHECK(mob("q").points.size() == 16 && near(mob("q").points[0].x, 1) && near(mob("q").points[3].x, 1) && near(mob("q").points[3].y, -1));  // (a Square runs counterclockwise: reversed)
    CHECK(mob("k").points.size() == 32 && near(mob("k").points[3].y, 0.70711, 1e-3));                                                         // (a Circle too: stays)
    CHECK(mob("w").points.size() == 48);
    CHECK(near(mob("p").points.at(0).x, 2) && near(mob("f").get_center().x, 2));
    // a method before the first animation whose argument reads an object defined after the target (the gallery's PointWithTrace)
    notes.clear();
    CHECK(audit_scene("        path = VMobject()\n        dot = Dot(RIGHT)\n        path.set_points_as_corners([dot.get_center(), LEFT])\n"
                      "        c = Circle()\n        s = Square().shift(2*UP)\n        c.move_to(s.get_right())\n        self.add(path, dot, c, s)\n", pr, info, 0, &notes));
    CHECK(notes.empty() && info.warnings.empty() && mob("path").points.size() == 4 && near(mob("path").points[0].x, 1) && near(mob("path").points[3].x, -1));
    CHECK(near(mob("c").get_center().x, 1) && near(mob("c").get_center().y, 2));
    // an updater that changes a copy of its mobject and gives it back with become(): the calls are those of the mobject
    {
        FlatScript flat;
        std::string why;
        CHECK(run_script("from manim import *\nclass A(Scene):\n    def construct(self):\n        path = VMobject()\n        dot = Dot()\n"
                         "        path.set_points_as_corners([LEFT, ORIGIN])\n        def update_path(path):\n            previous_path = path.copy()\n"
                         "            previous_path.add_points_as_corners([dot.get_center()])\n            path.become(previous_path)\n"
                         "        path.add_updater(update_path)\n        self.add(path, dot)\n        self.play(dot.animate.shift(UP))\n", "", "", flat, why));
        CHECK(flat.code.find("add_updater(lambda mob: mob.add_points_as_corners([dot_1.get_center()]))") != std::string::npos && flat.code.find("copy") == std::string::npos);
    }
    // color_gradient([..], n) as a colour list (n colours, the first and the last are the ends), and one item of it
    notes.clear();
    CHECK(audit_scene("        s = Square().set_fill(color_gradient([RED, BLUE], 4), 1)\n        c = Circle(color=color_gradient([RED, BLUE], 3)[2])\n"
                      "        self.add(s, c)\n", pr, info, 0, &notes));
    CHECK(notes.empty() && info.warnings.empty() && mob("s").fill_rgbas().size() == 4);
    CHECK(near(mob("s").fill_rgbas().front().r, 0.98824, 1e-3) && near(mob("s").fill_rgbas().back().b, 0.86667, 1e-3) && near(mob("c").stroke_color.b, 0.86667, 1e-3));
    // joint_type / cap_style / points written as attributes; g[0] = m replaces that member; g = g + c is a new group under the name
    notes.clear();
    CHECK(audit_scene("        b = Square(stroke_width=30)\n        b.joint_type = LineJointType.BEVEL\n        a = Line(2*DOWN, 2*DOWN+RIGHT)\n"
                      "        a.cap_style = CapStyleType.ROUND\n        q = Square()\n        q.points = np.array([LEFT, 2*UP, 2*DOWN, RIGHT])\n"
                      "        g = VGroup(Square(), Square(), Square()).arrange()\n        g[0] = Circle()\n        g[-1] = Triangle()\n"
                      "        s = Square()\n        c = Circle()\n        h = VGroup(s)\n        h = h + c\n        self.add(a, b, q, g, h)\n", pr, info, 0, &notes));
    CHECK(notes.empty() && info.warnings.empty() && mob("b").joint_type == 2 && mob("a").cap_style == 1 && mob("q").points.size() == 4);
    CHECK(mob("g").submobjects.size() == 3 && mob("g").submobjects[0]->points.size() == 32 && mob("g").submobjects[1]->points.size() == 16 &&
          mob("g").submobjects[2]->points.size() == 12 && near(mob("g").submobjects[0]->get_center().x, 0));
    CHECK(mob("h").submobjects.size() == 1 && mob("h_2").submobjects.size() == 2);
}
