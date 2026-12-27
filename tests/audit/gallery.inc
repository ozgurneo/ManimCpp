// Audit against Manim 0.22.1, area "gallery": scenes whose numbers were measured in Manim with tools/compare_scene.py.
// Included into main() of test_core.cpp; use audit_scene(body, pr, info, t, &notes) and CHECK.
{
    mc::Project pr;
    mc::EvalInfo info;
    auto ob = [&](const char* id) -> MobPtr { auto it = info.objects.find(id); return it == info.objects.end() ? nullptr : it->second; };
    auto centre = [&](const char* id, double x, double y) {
        auto m = ob(id);
        return m && near(m->get_center().x, x, 1e-3) && near(m->get_center().y, y, 1e-3);
    };

    // .animate makes its target when it is written: in a Succession the fourth dot goes to where the first one was
    // (docs: SuccessionExample), not to where it is when its turn comes
    CHECK(audit_scene("        dot1 = Dot(point=LEFT * 2 + UP * 2)\n        dot2 = Dot(point=LEFT * 2 + DOWN * 2)\n        dot3 = Dot(point=RIGHT * 2 + DOWN * 2)\n"
                      "        dot4 = Dot(point=RIGHT * 2 + UP * 2)\n        self.add(dot1, dot2, dot3, dot4)\n"
                      "        self.play(Succession(dot1.animate.move_to(dot2), dot2.animate.move_to(dot3), dot3.animate.move_to(dot4), dot4.animate.move_to(dot1)))\n",
                      pr, info, 1e9));
    CHECK(near(info.total, 4.0) && centre("dot1", -2, -2) && centre("dot2", 2, -2) && centre("dot3", 2, 2) && centre("dot4", -2, 2));
    // two .animate of one mobject in one play: both take the target written last (mobject.target is replaced by the second)
    CHECK(audit_scene("        d = Dot()\n        s = Square().shift(LEFT * 3)\n        self.add(d, s)\n"
                      "        self.play(d.animate.shift(UP), d.animate.shift(RIGHT * 2), s.animate.scale(0.5))\n", pr, info, 1e9));
    CHECK(centre("d", 2, 0) && ob("s") && near(ob("s")->width(), 1.0));
    CHECK(audit_scene("        d1 = Dot(LEFT * 2 + UP * 2)\n        d2 = Dot(LEFT * 2 + DOWN * 2)\n        d3 = Dot(RIGHT * 2)\n        self.add(d1, d2, d3)\n"
                      "        self.play(Succession(d1.animate.move_to(d2), d2.animate.move_to(d3), AnimationGroup(d3.animate.next_to(d1, UP), d1.animate.shift(RIGHT)),"
                      " d2.animate.shift(UP)), run_time=2)\n", pr, info, 0.25));
    CHECK(centre("d1", -1.5, 2));  // half of the first animation: on its way to shift(RIGHT), the target written last for d1

    // Add(mobject, run_time=...) waits that long after adding (docs: AddWithRunTimeScene)
    CHECK(audit_scene("        a = Circle()\n        c = Triangle()\n        l = Line(LEFT, RIGHT)\n        dt = Dot(DOWN)\n        self.play(Add(a, run_time=0.5))\n"
                      "        self.play(Succession(Add(c, run_time=0.4), Add(dt, run_time=0.6), Create(l)))\n", pr, info, 0.7));
    CHECK(info.step_duration.size() == 2 && near(info.step_duration[0], 0.5) && near(info.step_duration[1], 2.0));
    CHECK(std::count(info.visible.begin(), info.visible.end(), "c") == 1 && std::count(info.visible.begin(), info.visible.end(), "dt") == 0);

    // Animation.set_default (docs: ChangeDefaultAnimation); Indicate(color=None) only grows
    CHECK(audit_scene("        Rotate.set_default(run_time=2, rate_func=rate_functions.linear)\n        Indicate.set_default(color=None)\n"
                      "        S = Square(color=BLUE, fill_color=BLUE, fill_opacity=0.25)\n        self.add(S)\n        self.play(Rotate(S, PI))\n"
                      "        self.play(Indicate(S))\n        Rotate.set_default()\n        Indicate.set_default()\n        self.play(Rotate(S, PI))\n", pr, info, 2.5));
    CHECK(info.warnings.empty() && info.step_duration.size() == 3 && near(info.step_duration[0], 2.0) && near(info.step_duration[2], 1.0));
    CHECK(ob("S") && ob("S")->stroke_color.to_hex() == "#58C4DD" && near(ob("S")->width(), 2.4, 1e-3));

    // config.top / bottom / left_side / right_side, frame_x_radius, config["frame_width"] as values (docs: ArrowExample, DashedLineExample)
    CHECK(audit_scene("        a = Arrow(start=ORIGIN, end=config.top).shift(LEFT * 4)\n        d = Dot(config.bottom / 2 + config.right_side / 3)\n"
                      "        e = Line(config.left_side, RIGHT * config.frame_x_radius + UP * config.frame_y_radius)\n"
                      "        f = Square(config.frame_height / 4).shift(RIGHT * config[\"frame_width\"] / 4)\n        self.add(a, d, e, f)\n", pr, info));
    CHECK(info.warnings.empty() && centre("d", 64.0 / 27, -2) && centre("f", 32.0 / 9, 0) && ob("f") && near(ob("f")->width(), 2.0));
    CHECK(ob("e") && near(ob("e")->points.front().x, -64.0 / 9, 1e-3) && near(ob("e")->points.back().y, 4.0, 1e-3));
    CHECK(ob("a") && near(ob("a")->stroke_width, 6.0) && near(ob("a")->points.front().x, -4.0, 1e-3));

    // a float written by str() / an f-string keeps its ".0": the items of np.linspace and of np.arange with a float (docs: BraceExample)
    CHECK(audit_scene("        g = VGroup()\n        for i in np.linspace(0.0, 1.0, 3):\n            g.add(Text(f\"{i}\"))\n"
                      "        for j in np.arange(0, 2, 0.5):\n            g.add(Text(str(j)))\n        for k in np.arange(3):\n            g.add(Text(f\"{k}\"))\n"
                      "        x = 2.0\n        g.add(Text(f\"{x}{x * 3}\"))\n        self.add(g)\n", pr, info));
    {
        auto g = ob("g");
        std::vector<size_t> want = {3, 3, 3, 3, 3, 3, 3, 1, 1, 1, 6}, got;  // 0.0 0.5 1.0 | 0.0 0.5 1.0 1.5 | 0 1 2 | 2.06.0
        if (g) for (auto& t : g->submobjects) got.push_back(t->submobjects.size());
        CHECK(got == want);
    }

    // color=None is black for a shape (Mobject.__init__: ManimColor.parse(None)); docs: ArcPolygonExample2
    CHECK(audit_scene("        b = Square(color=None, fill_opacity=0.5)\n        c = Line(UP, DOWN, color=None)\n        e = Polygon(UP, LEFT, RIGHT, color=None, stroke_color=RED)\n"
                      "        self.add(b, c, e)\n", pr, info));
    CHECK(ob("b") && ob("b")->stroke_color.to_hex() == "#000000" && ob("b")->fill_color.to_hex() == "#000000" && ob("c") && ob("c")->stroke_color.to_hex() == "#000000");
    CHECK(ob("e") && ob("e")->stroke_color.to_hex() == "#FC6255");

    // objects made in a loop and used inside another constructor of the same statement keep their order (docs: AngleExample)
    CHECK(audit_scene("        plots = VGroup()\n        for k in range(3):\n            plot = VGroup(Circle(radius=0.3 + 0.1 * k), Square(0.4))\n"
                      "            plots.add(VGroup(plot, SurroundingRectangle(plot, buff=0.3)))\n        plots.arrange_in_grid(rows=1, buff=1)\n        self.add(plots)\n", pr, info));
    {
        auto g = ob("plots");
        CHECK(info.warnings.empty() && g && g->submobjects.size() == 3);
        if (g && g->submobjects.size() == 3) {
            auto& last = g->submobjects[2];
            CHECK(last->submobjects.size() == 2 && last->submobjects[0]->submobjects.size() == 2);
            CHECK(last->submobjects.size() == 2 && last->submobjects[1]->stroke_color.to_hex() == "#FFFF00" && near(last->submobjects[1]->width(), 1.6, 1e-3));
            CHECK(near(g->width(), 1.2 + 1.4 + 1.6 + 2.0, 1e-3));
        }
    }

    // manim.__version__ in an f-string (docs: TitleExample)
    {
        std::vector<std::string> notes;
        CHECK(audit_scene("        t = Text(f\"v{manim.__version__}\")\n        self.add(t)\n", pr, info, 0, &notes));
        CHECK(ob("t") && ob("t")->submobjects.size() == 7);
    }

    // self.add(r, texts) restructures once for both: r keeps its members although texts shares one, so the ReplacementTransform
    // of r[0] into r[1] rewrites r's own list and r[1], r[2] are other mobjects afterwards (docs: ReplacementTransformOrTransform)
    CHECK(audit_scene("        r = VGroup(*[Integer(i) for i in range(1,4)])\n        text_1 = Square(0.5, color=RED)\n        r.add(text_1)\n"
                      "        texts = VGroup(text_1).scale(0.75)\n        r.arrange(direction=UP, buff=1)\n        self.add(r, texts)\n"
                      "        self.play(ReplacementTransform(r[0], r[1]), run_time=0.5)\n        self.play(ReplacementTransform(r[1], r[2]), run_time=0.5)\n", pr, info, 1e9));
    CHECK(ob("r") && ob("r")->submobjects.size() == 2);

    // for name, f in rate_functions.__dict__.items() in the order of the module, f.__name__, f(x) in a curve, sigmoid (docs: RateFuncExample)
    {
        FlatScript flat;
        std::string why;
        CHECK(run_script("from manim import *\nclass A(Scene):\n    def construct(self):\n        g = VGroup()\n        for k, v in rate_functions.__dict__.items():\n"
                         "            if \"function\" in str(v) and not k.startswith(\"__\") and not k.startswith(\"sqrt\"):\n                f = v\n"
                         "                g.add(VGroup(ParametricFunction(lambda x: [x, f(x), 0], t_range=[0, 1, .01]), Text(f.__name__)))\n        self.add(g)\n",
                         "", "", flat, why));
        size_t first = flat.code.find("Text(\"sigmoid\")"), second = flat.code.find("Text(\"linear\")"), last = flat.code.find("Text(\"ease_in_out_bounce\")");
        CHECK(first != std::string::npos && second != std::string::npos && last != std::string::npos && first < second && second < last);
        CHECK(audit_scene("        c = ParametricFunction(lambda x: [x, rate_functions.sigmoid(x), 0], t_range=[0, 1, .01])\n        self.add(c)\n", pr, info));
        CHECK(info.warnings.empty() && ob("c") && near(ob("c")->points.front().y, 0.5, 1e-6) && near(ob("c")->points.back().y, 0.731059, 1e-5));
    }

    // the runner: a mobject made in an updater is made at every frame (gallery: MovingAngle), polygon.stroke_width = 1 in an
    // always_redraw (gallery: PolygonOnAxes), self.camera.auto_zoom(...) in a play is an animation (docs: SlidingMultipleFrames)
    {
        auto flat = [](const std::string& base, const std::string& body) {
            FlatScript f;
            std::string why;
            CHECK(run_script("from manim import *\nclass A(" + base + "):\n    def construct(self):\n" + body, "", "", f, why));
            return f.code;
        };
        auto has = [](const std::string& code, const char* line) { return code.find(std::string("        ") + line + "\n") != std::string::npos; };
        std::string code = flat("Scene", "        t = ValueTracker(110)\n        l1 = Line(LEFT, RIGHT)\n        l2 = Line(LEFT, RIGHT)\n        ref = l2.copy()\n"
                                         "        a = Angle(l1, l2.rotate(1), radius=0.5)\n"
                                         "        l2.add_updater(lambda x: x.become(ref.copy()).rotate(t.get_value() * DEGREES, about_point=LEFT))\n"
                                         "        a.add_updater(lambda x: x.become(Angle(l1, l2, radius=0.5)))\n        self.add(l1, l2, a)\n");
        CHECK(has(code, "angle_1.add_updater(lambda mob: mob.become(Angle(line_1, line_2, radius=0.5)))"));
        CHECK(code.find("angle_2") == std::string::npos && code.find("copy_2") == std::string::npos);
        code = flat("Scene", "        t = ValueTracker(1)\n        def make():\n            p = Square(t.get_value())\n            p.stroke_width = 1\n            p.set_fill(BLUE, 0.5)\n"
                             "            p.z_index = 2\n            return p\n        g = always_redraw(make)\n        self.add(g)\n");
        CHECK(has(code, "redrawn_1 = always_redraw(lambda: Square(value_tracker_1.get_value()).set(stroke_width=1).set_fill(BLUE, 0.5).set(z_index=2))"));
        code = flat("MovingCameraScene", "        g = VGroup(*[Square(i + 1) for i in range(2)]).arrange(RIGHT, buff=4)\n        self.add(g)\n"
                                         "        self.camera.auto_zoom(g[0], animate=False)\n        for m in g:\n            self.play(self.camera.auto_zoom(m, margin=1))\n");
        CHECK(has(code, "self.camera.auto_zoom(square_1, animate=False)") && has(code, "self.play(self.camera.auto_zoom(square_2, margin=1))"));
        CHECK(code.find("self.play(self.camera)") == std::string::npos);
        // b[i], b[j] = b[j], b[i] and b[0:2] = [...] on a VGroup (sorting pictures); from manim.opengl import * is accepted
        FlatScript f;
        std::string why;
        CHECK(run_script("from manim import *\nfrom manim.opengl import *\nclass A(Scene):\n    def construct(self):\n        b = VGroup(*[Square(k + 1) for k in range(3)])\n        self.add(b)\n"
                         "        for i in range(2):\n            b[i], b[i + 1] = b[i + 1], b[i]\n        self.play(b[2].animate.shift(UP))\n        b[0:2] = [Circle()]\n        self.play(b[0].animate.shift(DOWN))\n",
                         "", "", f, why));
        CHECK(has(f.code, "vgroup_1.add(square_2, square_3, square_1)") && has(f.code, "vgroup_1.add(circle_1, square_1)"));
        CHECK(has(f.code, "self.play(square_1.animate.shift([0.0, 1.0, 0.0]))") && has(f.code, "self.play(circle_1.animate.shift([0.0, -1.0, 0.0]))"));
    }
    // auto_zoom(square) after a play: one mobject is given as it is, not in a list
    CHECK(audit_scene("        a = Square().shift(RIGHT * 3)\n        self.add(a)\n        self.wait(0.1)\n        self.camera.auto_zoom(a, animate=False, margin=0.5)\n        self.wait(0.1)\n",
                      pr, info, 1e9));
    CHECK(info.warnings.empty());

    // f(*p) in a lambda: the items of a list written out, the coordinates of any other point (docs: ParaSurface)
    CHECK(audit_scene("        ax = Axes(x_range=[-2, 2], y_range=[-2, 2])\n        c = ParametricFunction(lambda t: ax.c2p(*np.array([np.cos(t), np.sin(t)])), t_range=[0, 5])\n"
                      "        d = ParametricFunction(lambda t: np.array([*[t, t ** 2], 0]), t_range=[-1, 1])\n        e = ParametricFunction(lambda t: np.array([*(t * RIGHT + UP)]), t_range=[-1, 1])\n"
                      "        self.add(ax, c, d, e)\n", pr, info));
    CHECK(info.warnings.empty() && ob("c") && near(ob("c")->points.front().x, 3.0, 1e-3) && near(ob("c")->points.front().y, 0, 1e-3));
    CHECK(ob("d") && near(ob("d")->points.back().y, 1.0, 1e-6) && ob("e") && near(ob("e")->points.back().x, 1.0, 1e-6) && near(ob("e")->points.back().y, 1.0, 1e-6));

    // top = stack[-1], then stack.remove(top): top stays the object it was, it is not the new last one
    CHECK(audit_scene("        stack = VGroup()\n        for i in range(3):\n            r = Square(1).shift(UP * i)\n            stack.add(r)\n        self.add(stack)\n        top = stack[-1]\n        stack.remove(top)\n"
                      "        self.play(top.animate.shift(RIGHT * 3))\n        for m in list(stack):\n            stack.remove(m)\n            self.play(m.animate.shift(LEFT * 3))\n", pr, info, 1e9));
    CHECK(info.warnings.empty() && centre("r_2", 3, 2) && centre("r_0", -3, 0) && centre("r_1", -3, 1));

    // after move_camera the camera's trackers are in the scene: a play that moves something from before them redraws everything
    {
        const std::string head = "from manim import *\nclass A(ThreeDScene):\n    def construct(self):\n        a = Square()\n        b = Cube()\n        self.add(a, b)\n";
        const std::string turn = "        self.move_camera(phi=1, run_time=1)\n", late = "        c = Cube()\n        self.add(c)\n";
        auto from = [&](const std::string& body, double t) {
            Project q;
            CHECK(Project::from_python(head + body, q));
            EvalInfo e;
            Scene s = evaluate(q, t, &e);
            return s.camera.moving_from == nullptr ? std::string("-") : s.camera.moving_from == e.objects["b"].get() ? "b" : "c";
        };
        CHECK(from("        self.play(b.animate.shift(RIGHT))\n", 0.5) == "b");
        CHECK(from(turn + "        self.play(b.animate.shift(RIGHT))\n", 1.5) == "-");
        CHECK(from(turn + late + "        self.play(c.animate.shift(RIGHT))\n", 1.5) == "c");
        CHECK(from(turn + "        self.stop_ambient_camera_rotation(about=\"phi\")\n        self.play(b.animate.shift(RIGHT))\n", 1.5) == "b");
    }

    // Dot([p]): NumPy adds the row to the points (gallery: ArgMinExample)
    CHECK(audit_scene("        ax = Axes(x_range=[0, 10], y_range=[0, 100, 10])\n        a = Dot(point=[ax.c2p(5, 50)])\n        b = Dot([[1, 1, 0]])\n        c = Dot([2, 1])\n        self.add(a, b, c)\n", pr, info));
    CHECK(info.warnings.empty() && centre("a", 0, 0) && centre("b", 1, 1) && centre("c", 2, 1));
}
