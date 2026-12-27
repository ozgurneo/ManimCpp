// Audit against Manim 0.22.1, area "mobject_place": scenes whose numbers were measured in Manim with tools/compare_scene.py.
// Included into main() of test_core.cpp; use audit_scene(body, pr, info, t, &notes) and CHECK.
{
    // An object (or a part of one, "a[0]") at the end of the scene: the number of points of its family, of its submobjects,
    // get_center() and the mean of all points, as Manim gives them
    auto mp_is = [](const EvalInfo& info, const std::string& ref, size_t points, size_t subs, Vec3 center, Vec3 mean) {
        auto whole = [&](const std::string& id) -> MobPtr { auto it = info.objects.find(id); return it == info.objects.end() ? nullptr : it->second; };
        MobPtr m = ref.find_first_of("[.") == std::string::npos ? whole(ref) : object_part(whole, ref);
        if (!m) { std::printf("  %s: missing\n", ref.c_str()); return false; }
        Vec3 sum = ORIGIN;
        size_t n = 0;
        for (auto* f : m->family()) for (auto& q : f->points) { sum += q; ++n; }
        Vec3 c = m->get_center(), mn = n ? sum * (1.0 / n) : ORIGIN;
        const double tol = 2e-3;
        bool ok = n == points && m->submobjects.size() == subs && near(c.x, center.x, tol) && near(c.y, center.y, tol) && near(c.z, center.z, tol) &&
                  near(mn.x, mean.x, tol) && near(mn.y, mean.y, tol) && near(mn.z, mean.z, tol);
        if (!ok) std::printf("  %s: %d points, %d submobjects, centre %.4f %.4f %.4f, mean %.4f %.4f %.4f\n", ref.c_str(), (int)n, (int)m->submobjects.size(), c.x, c.y, c.z, mn.x, mn.y, mn.z);
        return ok;
    };
    auto mp_plain = [](const std::vector<std::string>& notes) {  // nothing was left as Python
        for (auto& n : notes) if (n.find("kept as Python") != std::string::npos) { std::printf("  %s\n", n.c_str()); return false; }
        return true;
    };
    {   // A Group's box counts every point, handles included; a VGroup's the anchors (mobject.py:2370, vectorized_mobject.py:1791)
        Project pr; EvalInfo info; std::vector<std::string> notes;
        bool ok = audit_scene(
            "        g = Group(Arc(radius=2, angle=2.0))\n"
            "        s = Square(0.5).next_to(g, UP, buff=0)\n"
            "        v = VGroup(Arc(radius=2, angle=2.0))\n"
            "        s2 = Square(0.5).next_to(v, UP, buff=0)\n"
            "        h = Group(Arc(radius=1, angle=1.0), VGroup(Arc(radius=0.5, angle=-2.0))).scale(1.3).rotate(0.4).to_edge(UP)\n"
            "        k = Mobject().add(Arc(angle=2.5)).to_corner(DL)\n"
            "        e = Dot(h.get_boundary_point(UR))\n"
            "        f = Dot(h[0:1].get_corner(UR))\n"
            "        self.add(g, s, v, s2, h, k, e, f)\n",
            pr, info, 1e9, &notes);
        CHECK(ok && info.warnings.empty() && mp_plain(notes));
        CHECK(mp_is(info, "s", 16, 0, {0.5839, 2.2568, 0}, {0.5839, 2.2568, 0}));
        CHECK(mp_is(info, "s2", 16, 0, {0.5839, 2.245, 0}, {0.5839, 2.245, 0}));
        CHECK(mp_is(info, "h", 64, 2, {0.597, 2.5338, 0}, {0.621, 2.5527, 0}));
        CHECK(mp_is(info, "k", 32, 1, {-5.7105, -2.9996, 0}, {-5.5706, -2.7795, 0}));
        CHECK(mp_is(info, "e", 32, 0, {0.8987, 3.1673, 0}, {0.8987, 3.1673, 0}));
        CHECK(mp_is(info, "f", 32, 0, {1.2052, 3.5, 0}, {1.2052, 3.5, 0}));
    }
    {   // Images and point clouds: all their points
        Project pr; EvalInfo info; std::vector<std::string> notes;
        bool ok = audit_scene(
            "        i = ImageMobject(np.uint8([[0, 100, 30, 200], [255, 0, 5, 33]])).scale_to_fit_width(4).rotate(0.5)\n"
            "        a = Dot(i.get_corner(DL))\n"
            "        p = PMobject()\n"
            "        p.add_points([[1, 0, 0], [2, 3, 0], [-1, -2, 0], [0, 1, 0], [0, -1, 0]])\n"
            "        b = Dot(p.get_corner(UR))\n"
            "        self.add(p, a, b)\n",
            pr, info, 1e9, &notes);
        CHECK(ok && info.warnings.empty() && mp_plain(notes));
        CHECK(mp_is(info, "a", 32, 0, {-2.2346, -1.8364, 0}, {-2.2346, -1.8364, 0}));
        CHECK(mp_is(info, "b", 32, 0, {2, 3, 0}, {2, 3, 0}));
    }
    {   // SurroundingRectangle / BackgroundRectangle: centred on Group(*mobjects); Underline: match_width, next_to; Cross: replace(stretch=True)
        Project pr; EvalInfo info; std::vector<std::string> notes;
        bool ok = audit_scene(
            "        a = Arc(radius=2, angle=2.0)\n"
            "        r = SurroundingRectangle(a, buff=0.2)\n"
            "        b = BackgroundRectangle(a, buff=0.1)\n"
            "        u = Underline(a)\n"
            "        c = Cross(a)\n"
            "        r2 = SurroundingRectangle(a, Dot(LEFT * 3), corner_radius=0.1)\n"
            "        self.add(b, a, r, u, c, r2)\n",
            pr, info, 1e9, &notes);
        CHECK(ok && info.warnings.empty() && mp_plain(notes));
        CHECK(mp_is(info, "r", 16, 0, {0.5839, 1.0034, 0}, {0.5839, 1.0034, 0}));
        CHECK(mp_is(info, "b", 16, 0, {0.5839, 1.0034, 0}, {0.5839, 1.0034, 0}));
        CHECK(mp_is(info, "u", 4, 0, {0.5839, -0.1, 0}, {0.5839, -0.1, 0}));
        CHECK(mp_is(info, "c", 8, 2, {0.5839, 0.9975, 0}, {0.5839, 0.9975, 0}));
        CHECK(mp_is(info, "r2", 32, 0, {-0.54, 0.9634, 0}, {-0.54, 0.9634, 0}));
    }
    {   // arrange_in_grid: buff as a number, the list forms of col_widths / row_heights, a negative width
        Project pr; EvalInfo info; std::vector<std::string> notes;
        bool ok = audit_scene(
            "        a = VGroup(*[Square(0.4) for i in range(6)]).arrange_in_grid(2, 3, buff=MED_LARGE_BUFF)\n"
            "        b = VGroup(*[Square(0.3) for i in range(6)]).arrange_in_grid(2, 3, buff=(0.1, 0.4), col_widths=[0.6] * 3, row_heights=[1] + [None]).shift(UP * 2)\n"
            "        c = VGroup(*[Square(0.3) for i in range(6)]).arrange_in_grid(1, 6, col_widths=[1, *[None] * 4, 1]).shift(DOWN * 2)\n"
            "        d = VGroup(*[Square(0.3) for i in range(4)]).arrange_in_grid(2, 2, -0.1, row_heights=np.array([1, 2])).shift(LEFT * 4)\n"
            "        e = VGroup(*[Square(0.4) for i in range(4)]).arrange_in_grid(col_widths=[1, -0.5], cell_alignment=RIGHT).shift(RIGHT * 4)\n"
            "        self.add(a, b, c, d, e)\n"
            "        self.play(a.animate.arrange_in_grid(3, 2, buff=0.3), run_time=0.4)\n",
            pr, info, 1e9, &notes);
        CHECK(ok && info.warnings.empty() && mp_plain(notes));
        CHECK(mp_is(info, "a[0]", 16, 0, {-0.35, 0.7, 0}, {-0.35, 0.7, 0}));
        CHECK(mp_is(info, "a[5]", 16, 0, {0.35, -0.7, 0}, {0.35, -0.7, 0}));
        CHECK(mp_is(info, "b[0]", 16, 0, {-0.7, 2.525, 0}, {-0.7, 2.525, 0}));
        CHECK(mp_is(info, "b[5]", 16, 0, {0.7, 1.475, 0}, {0.7, 1.475, 0}));
        CHECK(mp_is(info, "c[1]", 16, 0, {-0.825, -2, 0}, {-0.825, -2, 0}));
        CHECK(mp_is(info, "c[5]", 16, 0, {1.725, -2, 0}, {1.725, -2, 0}));
        CHECK(mp_is(info, "d[3]", 16, 0, {-3.9, -0.7, 0}, {-3.9, -0.7, 0}));
        CHECK(mp_is(info, "e[0]", 16, 0, {3.875, 0.325, 0}, {3.875, 0.325, 0}));
        CHECK(mp_is(info, "e[3]", 16, 0, {4.125, -0.325, 0}, {4.125, -0.325, 0}));
    }
    {   // apply_matrix: expressions and any shape up to 3 x 3
        Project pr; EvalInfo info; std::vector<std::string> notes;
        bool ok = audit_scene(
            "        a = Square().apply_matrix([[1, PI / 4], [0, 1]])\n"
            "        b = Square(0.5).shift(UP * 2).apply_matrix([[np.cos(1), -np.sin(1)], [np.sin(1), np.cos(1)]])\n"
            "        c = Square(0.5).shift(LEFT * 3).apply_matrix(rotation_matrix(PI / 5, OUT))\n"
            "        d = Square(0.5).shift(RIGHT).apply_matrix(2 * np.identity(3))\n"
            "        e = Square(0.5).shift(DL).apply_matrix([[2, 1, 0]])\n"
            "        f = Square(0.5).shift(DR).apply_matrix([[2]])\n"
            "        g = Square(0.5).shift(UR).apply_matrix([[2, 1], [0, 1], [1, 1]])\n"
            "        h = Square(0.5).shift(UL).apply_matrix(np.diag([1, 2, 1]), about_point=UL)\n"
            "        self.add(a, b, c, d, e, f, g, h)\n",
            pr, info, 1e9, &notes);
        CHECK(ok && info.warnings.empty() && mp_plain(notes));
        CHECK(mp_is(info, "a", 16, 0, {0, 0, 0}, {0, 0, 0}));
        CHECK(mp_is(info, "b", 16, 0, {-1.6829, 1.0806, 0}, {-1.6829, 1.0806, 0}));
        CHECK(mp_is(info, "c", 16, 0, {-2.4271, -1.7634, 0}, {-2.4271, -1.7634, 0}));
        CHECK(mp_is(info, "d", 16, 0, {2, 0, 0}, {2, 0, 0}));
        CHECK(mp_is(info, "e", 16, 0, {-3, -1, 0}, {-3, -1, 0}));
        CHECK(mp_is(info, "f", 16, 0, {2, -1, 0}, {2, -1, 0}));
        CHECK(mp_is(info, "g", 16, 0, {3, 1, 2}, {3, 1, 2}));
        CHECK(mp_is(info, "h", 16, 0, {-1, 1, 0}, {-1, 1, 0}));
    }
    {   // apply_function: a VMobject drops about_point, a Group uses it and maps every point directly; a function by name
        Project pr; EvalInfo info; std::vector<std::string> notes;
        bool ok = audit_scene(
            "        a = Square().shift(RIGHT).apply_function(lambda p: 2 * p, about_point=RIGHT)\n"
            "        b = Group(Square(), Circle()).shift(LEFT).apply_function(lambda p: 1.5 * p + 0.1 * np.sin(p[1] * 4) * RIGHT, about_point=LEFT)\n"
            "        c = Group(Triangle()).shift(UP).apply_complex_function(lambda z: z * z, about_edge=UP)\n"
            "        d = Circle().apply_complex_function(np.exp)\n"
            "        e = Circle().shift(RIGHT).apply_complex_function(lambda z: np.exp(1j * z), about_point=RIGHT)\n"
            "        self.add(a, b, c, d, e)\n",
            pr, info, 1e9, &notes);
        CHECK(ok && info.warnings.empty() && mp_plain(notes));
        CHECK(mp_is(info, "a", 16, 0, {2, 0, 0}, {2, 0, 0}));
        CHECK(mp_is(info, "b[0]", 16, 0, {-1, 0, 0}, {-1, 0, 0}));
        CHECK(mp_is(info, "b[1]", 32, 0, {-1, 0, 0}, {-1, 0, 0}));
        CHECK(mp_is(info, "c", 12, 1, {-1.0833, 2, 0}, {-1, 2, 0}));
        CHECK(mp_is(info, "d", 32, 0, {1.5431, 0, 0}, {1, 0, 0}));
        CHECK(mp_is(info, "e", 32, 0, {0.7628, 1.1437, 0}, {0.5403, 0.8415, 0}));
    }
    {   // set(): one setattr per keyword in the order written; the depth setter
        Project pr; EvalInfo info; std::vector<std::string> notes;
        bool ok = audit_scene(
            "        d = Triangle().set(height=2, width=3)\n"
            "        e = Triangle().set(width=3, height=2).shift(UP)\n"
            "        f = Square()\n"
            "        f.set(height=1, width=0.5)\n"
            "        c = Cube().rotate(0.3, UP)\n"
            "        c.depth = 1\n"
            "        self.add(d, e, f, c)\n"
            "        self.wait(0.1)\n"
            "        f.set(width=3, height=0.7)\n"
            "        self.wait(0.1)\n",
            pr, info, 1e9, &notes);
        CHECK(ok && info.warnings.empty() && mp_plain(notes));
        CHECK(mp_is(info, "d", 12, 0, {0, 0.25, 0}, {0, -0.183, 0}));
        CHECK(mp_is(info, "e", 12, 0, {0, 1.25, 0}, {0, 0.9167, 0}));
        CHECK(mp_is(info, "f", 16, 0, {0, 0, 0}, {0, 0, 0}));
        CHECK(mp_is(info, "c", 96, 6, {0, 0, 0}, {0, 0, 0}));
    }
    {   // mob[index] counts the mobject itself when it has points; arrange(submobject_to_align=), arrange_submobjects
        Project pr; EvalInfo info; std::vector<std::string> notes;
        bool ok = audit_scene(
            "        s = Square().add(Circle(0.3).shift(RIGHT * 2))\n"
            "        t = Square(0.5).add(Dot().shift(UP))\n"
            "        t.next_to(s, UP, index_of_submobject_to_align=0)\n"
            "        u = Square(0.5).add(Dot().shift(UP))\n"
            "        u.next_to(s, DOWN, index_of_submobject_to_align=1)\n"
            "        w = Square(0.3)\n"
            "        a = VGroup(w, Circle(0.4), Triangle())\n"
            "        a.arrange(RIGHT, submobject_to_align=w).shift(LEFT * 4)\n"
            "        b = VGroup(Dot(), Square()).arrange_submobjects(DOWN, buff=0.1).shift(RIGHT * 4)\n"
            "        self.add(s, t, u, a, b)\n",
            pr, info, 1e9, &notes);
        CHECK(ok && info.warnings.empty() && mp_plain(notes));
        CHECK(mp_is(info, "t", 48, 1, {0.65, 1.915, 0}, {0.65, 2.1667, 0}));
        CHECK(mp_is(info, "u", 48, 1, {2, -1.215, 0}, {2, -0.9633, 0}));
        CHECK(mp_is(info, "a[1]", 32, 0, {-4.483, -0.25, 0}, {-4.483, -0.25, 0}));
        CHECK(mp_is(info, "a[2]", 12, 0, {-3.683, 0, 0}, {-3.683, -0.25, 0}));
        CHECK(mp_is(info, "b[0]", 32, 0, {4, 1.05, 0}, {4, 1.05, 0}));
        CHECK(mp_is(info, "b[1]", 16, 0, {4, -0.13, 0}, {4, -0.13, 0}));
    }
    {   // set_coord, rescale_to_fit, get_coord, length_over_dim, a slice in an expression, sort(submob_func=)
        Project pr; EvalInfo info; std::vector<std::string> notes;
        bool ok = audit_scene(
            "        a = Square().rescale_to_fit(3, 0)\n"
            "        b = Square().set_coord(2, 0)\n"
            "        c = Rectangle(width=a.length_over_dim(0), height=1)\n"
            "        d = Dot([a.get_coord(0, LEFT), a.get_coord(1), 0])\n"
            "        s = VGroup(Square(), Dot(UP), Dot(RIGHT))\n"
            "        e = Dot(s[1:].get_center(), color=RED)\n"
            "        k = VGroup(Square(1), Square(0.5), Square(2)).sort(submob_func=lambda m: m.width)\n"
            "        k.arrange().shift(DOWN * 2)\n"
            "        self.add(a, b, c, d, s, e, k)\n",
            pr, info, 1e9, &notes);
        CHECK(ok && info.warnings.empty() && mp_plain(notes));
        CHECK(mp_is(info, "a", 16, 0, {0, 0, 0}, {0, 0, 0}));
        CHECK(mp_is(info, "b", 16, 0, {2, 0, 0}, {2, 0, 0}));
        CHECK(mp_is(info, "c", 16, 0, {0, 0, 0}, {0, 0, 0}));
        CHECK(mp_is(info, "d", 32, 0, {-1.5, 0, 0}, {-1.5, 0, 0}));
        CHECK(mp_is(info, "e", 32, 0, {0.5, 0.5, 0}, {0.5, 0.5, 0}));
        CHECK(mp_is(info, "k[0]", 16, 0, {-1.75, -2, 0}, {-1.75, -2, 0}));
        CHECK(mp_is(info, "k[2]", 16, 0, {1, -2, 0}, {1, -2, 0}));
    }
    {   // to_edge with a z component; Circle.surround's fourth argument; replace(point, stretch=True)
        Project pr; EvalInfo info; std::vector<std::string> notes;
        bool ok = audit_scene(
            "        a = Square(0.6).shift(OUT).to_edge(RIGHT + OUT)\n"
            "        b = Square(0.6).shift(OUT).to_corner(UL + IN, buff=0.3)\n"
            "        r = Rectangle(width=3, height=1)\n"
            "        e = Circle().surround(r, 1, False, 1.4)\n"
            "        f = Square().surround(r, 1, True, 0.4)\n"
            "        p = VectorizedPoint([1, 1, 0])\n"
            "        w = Square().replace(p, stretch=True)\n"
            "        self.add(a, b, r, e, f, w)\n",
            pr, info, 1e9, &notes);
        CHECK(ok && info.warnings.empty() && mp_plain(notes));
        CHECK(mp_is(info, "a", 16, 0, {6.3111, 0, -0.5}, {6.3111, 0, -0.5}));
        CHECK(mp_is(info, "b", 16, 0, {-6.5111, 3.4, 0.3}, {-6.5111, 3.4, 0.3}));
        CHECK(mp_is(info, "e", 32, 0, {0, 0, 0}, {0, 0, 0}));
        CHECK(mp_is(info, "f", 16, 0, {0, 0, 0}, {0, 0, 0}));
        CHECK(mp_is(info, "w", 16, 0, {1, 1, 0}, {1, 1, 0}));
    }
    {   // After the timeline has started: an object made inside a call, generate_target, VGroup + Constructor
        Project pr; EvalInfo info; std::vector<std::string> notes;
        bool ok = audit_scene(
            "        self.wait(0.1)\n"
            "        g = VGroup(Square())\n"
            "        g.add(Circle())\n"
            "        g.add_to_back(Star())\n"
            "        g += Triangle()\n"
            "        a = Dot()\n"
            "        a.next_to(Circle(0.3).shift(LEFT * 3), UP)\n"
            "        q = Square()\n"
            "        self.add(g, a, q)\n"
            "        self.play(q.animate.scale(0.5), run_time=0.4)\n"
            "        q.generate_target()\n"
            "        q.target.shift(RIGHT)\n"
            "        self.play(MoveToTarget(q), run_time=0.4)\n"
            "        v = VGroup(Square()) + Circle()\n"
            "        v.arrange()\n"
            "        self.add(v)\n",
            pr, info, 1e9, &notes);
        CHECK(ok && info.warnings.empty() && mp_plain(notes));
        CHECK(mp_is(info, "g", 100, 4, {0, 0, 0}, {0, 0, 0}));
        CHECK(mp_is(info, "a", 32, 0, {-3, 0.63, 0}, {-3, 0.63, 0}));
        CHECK(mp_is(info, "q", 16, 0, {1, 0, 0}, {1, 0, 0}));
        CHECK(mp_is(info, "v", 48, 2, {0, 0, 0}, {0.375, 0, 0}));
    }
    {   // Loops over get_family() / family_members_with_points(), if a.is_off_screen(), Constructor().get_pieces()
        Project pr; EvalInfo info; std::vector<std::string> notes;
        bool ok = audit_scene(
            "        g = VGroup(VGroup(Square(), Circle()), Star(), Square(0.5).add(Dot(UP)))\n"
            "        for m in g.get_family():\n"
            "            m.shift(0.1 * UP)\n"
            "        for m in g.family_members_with_points():\n"
            "            m.scale(0.5)\n"
            "        a = Triangle().shift(9 * RIGHT)\n"
            "        if a.is_off_screen():\n"
            "            a.shift(5 * LEFT)\n"
            "        c = Circle().get_pieces(4)\n"
            "        c.space_out_submobjects(1.5)\n"
            "        self.add(g, a, c)\n",
            pr, info, 1e9, &notes);
        CHECK(ok && info.warnings.empty() && mp_plain(notes));
        CHECK(mp_is(info, "g[0][0]", 16, 0, {0, 0.3, 0}, {0, 0.3, 0}));
        CHECK(mp_is(info, "g[1]", 40, 0, {0, 0.2955, 0}, {0, 0.2477, 0}));
        CHECK(mp_is(info, "g[2]", 48, 1, {0, 0.655, 0}, {0, 0.7992, 0}));
        CHECK(mp_is(info, "a", 12, 0, {4, 0.25, 0}, {4, 0, 0}));
        CHECK(mp_is(info, "c", 44, 4, {0, 0, 0}, {-0.1136, 0.0227, 0}));
    }
    {   // apply_to_family: the calls of the lambda on every member with points; objects read after the timeline started are read as they are then
        Project pr; EvalInfo info; std::vector<std::string> notes;
        bool ok = audit_scene(
            "        g = VGroup(VGroup(Square(), Circle()), Star(), Square(0.5).add(Dot(UP)))\n"
            "        g.apply_to_family(lambda m: m.set_color(RED).scale(0.5))\n"
            "        d = Dot()\n"
            "        k = VGroup(Square(0.5))\n"
            "        self.add(g, d, k)\n"
            "        self.play(d.animate.shift(UP * 2), run_time=0.2)\n"
            "        k.add(Circle(0.2).move_to(d))\n"
            "        k.add(Line(ORIGIN, d.get_center()), Dot(d.get_center() + RIGHT))\n"
            "        m = Square(0.3)\n"
            "        m.next_to(Triangle().scale(0.3).next_to(d, RIGHT), RIGHT, buff=0.1)\n"
            "        self.add(m)\n",
            pr, info, 1e9, &notes);
        CHECK(ok && info.warnings.empty() && mp_plain(notes));
        CHECK(mp_is(info, "g[0][0]", 16, 0, {0, 0, 0}, {0, 0, 0}));
        CHECK(mp_is(info, "g[1]", 40, 0, {0, 0.0955, 0}, {0, 0.0477, 0}));
        CHECK(mp_is(info, "g[2]", 48, 1, {0, 0.405, 0}, {0, 0.5408, 0}));
        CHECK(mp_is(info, "k", 84, 4, {0.415, 0.975, 0}, {0.381, 1.5714, 0}));
        CHECK(mp_is(info, "m", 16, 0, {1.0996, 2, 0}, {1.0996, 2, 0}));
    }
    {   // A method that fails while .animate builds its target is a warning, the play keeps its time (it ended the program)
        Project pr; EvalInfo info;
        bool ok = audit_scene(
            "        a = VGroup(*[Square(0.4) for i in range(4)])\n"
            "        self.add(a)\n"
            "        self.play(a.animate.arrange_in_grid(1, 1), run_time=0.4)\n"
            "        self.wait(0.2)\n",
            pr, info, 0.5);
        CHECK(ok && !info.warnings.empty() && near(info.total, 0.6));
    }
    {   // shuffle() stays some order of the same members (Python's generator is not reproduced)
        Project pr; EvalInfo info;
        CHECK(audit_scene("        a = VGroup(*[Square(0.2 + 0.1 * i) for i in range(6)])\n        a.shuffle()\n        self.add(a)\n", pr, info));
        CHECK(info.objects.count("a") && info.objects["a"]->submobjects.size() == 6);
    }
}
