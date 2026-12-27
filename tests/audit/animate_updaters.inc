// Audit against Manim 0.22.1, area "animate_updaters": scenes whose numbers were measured in Manim with tools/compare_scene.py.
// Included into main() of test_core.cpp; use audit_scene(body, pr, info, t, &notes) and CHECK.
{
    mc::Project pr;
    mc::EvalInfo info;
    // the object's family: how many points, and the middle and the size of the box around them
    auto is = [&](const char* id, size_t count, double x, double y, double w, double h) {
        auto it = info.objects.find(id);
        if (it == info.objects.end()) return false;
        Vec3 lo{1e9, 1e9, 1e9}, hi{-1e9, -1e9, -1e9};
        size_t n = 0;
        for (auto* m : it->second->family())
            for (auto& p : m->points) { ++n; lo = {std::min(lo.x, p.x), std::min(lo.y, p.y), 0}; hi = {std::max(hi.x, p.x), std::max(hi.y, p.y), 0}; }
        const bool ok = n == count && near((lo.x + hi.x) / 2, x, 1e-3) && near((lo.y + hi.y) / 2, y, 1e-3) && near(hi.x - lo.x, w, 1e-3) && near(hi.y - lo.y, h, 1e-3);
        if (!ok) std::printf("  %s: %zu points, middle %.4f, %.4f, size %.4f x %.4f\n", id, n, (lo.x + hi.x) / 2, (lo.y + hi.y) / 2, hi.x - lo.x, hi.y - lo.y);
        return ok;
    };

    // a copy takes the updaters the original has then, not the ones added later (mobject.py: copy.deepcopy)
    CHECK(audit_scene("        a = Square()\n"
                      "        b = a.copy().shift(RIGHT * 3)\n"
                      "        a.add_updater(lambda m, dt: m.rotate(dt))\n"
                      "        c = a.copy().shift(LEFT * 3)\n"
                      "        self.add(a, b, c)\n"
                      "        self.wait(1)\n", pr, info, 0.5));
    CHECK(info.warnings.empty());
    CHECK(is("a", 16, 0.0000, 0.0000, 2.7140, 2.7140));
    CHECK(is("b", 16, 3.0000, 0.0000, 2.0000, 2.0000));
    CHECK(is("c", 16, -3.0000, 0.0000, 2.7140, 2.7140));

    // the number of items of a comprehension is worked out at the frame, with its condition
    CHECK(audit_scene("        t = ValueTracker(4)\n"
                      "        g = always_redraw(lambda: VGroup(*[Line(ORIGIN, UP).rotate(k * t.get_value() / 4, about_point=ORIGIN) for k in range(int(t.get_value()))]))\n"
                      "        self.add(g)\n"
                      "        self.play(t.animate.set_value(8), run_time=0.5, rate_func=linear)\n", pr, info, 0.3));
    CHECK(info.warnings.empty());
    CHECK(is("g", 24, -0.0017, 0.0009, 1.9957, 1.9983));

    // 
    CHECK(audit_scene("        t = ValueTracker(1)\n"
                      "        b = always_redraw(lambda: VGroup(*[Dot([x, 0, 0]) for x in range(-3, 4) if x < t.get_value()]))\n"
                      "        self.add(b)\n"
                      "        self.play(t.animate.set_value(3.5), run_time=0.5, rate_func=linear)\n", pr, info, 0.4));
    CHECK(info.warnings.empty());
    CHECK(is("b", 192, -0.5000, 0.0000, 5.1600, 0.1600));

    // a generator, lists joined with +, a call on every item
    CHECK(audit_scene("        t = ValueTracker(1)\n"
                      "        b = always_redraw(lambda: VGroup(*(Square(side_length=t.get_value() * k / 3) for k in range(1, 5))).arrange(RIGHT))\n"
                      "        self.add(b)\n"
                      "        self.play(t.animate.set_value(2), run_time=0.5)\n", pr, info, 0.3));
    CHECK(info.warnings.empty());
    CHECK(is("b", 64, 0.0, 0.0000, 6.5306, 2.3123));

    // 
    CHECK(audit_scene("        t = ValueTracker(0)\n"
                      "        pts = [LEFT, UP, RIGHT * 2, DOWN]\n"
                      "        b = always_redraw(lambda: VGroup(*[Line(p, q * (1 + t.get_value())) for p, q in zip(pts, pts[1:] + pts[:1])]))\n"
                      "        self.add(b)\n"
                      "        self.play(t.animate.set_value(1), run_time=0.5)\n", pr, info, 0.3));
    CHECK(info.warnings.empty());
    CHECK(is("b", 16, 0.8671, 0.0000, 5.2026, 3.4684));

    // a comprehension that reads an axes and a tracker
    CHECK(audit_scene("        ax = Axes(x_range=[0, 5], y_range=[0, 5], x_length=5, y_length=5)\n"
                      "        n = ValueTracker(2)\n"
                      "        rs = always_redraw(lambda: VGroup(*[Rectangle(width=1, height=max(0.1, i * n.get_value() / 5)).move_to(ax.c2p(i + 0.5, 0), aligned_edge=DOWN) for i in range(int(n.get_value()))]))\n"
                      "        self.add(ax, rs)\n"
                      "        self.play(n.animate.set_value(5), run_time=0.5, rate_func=linear)\n", pr, info, 0.4));
    CHECK(info.warnings.empty());
    CHECK(is("rs", 64, -0.5000, -1.1800, 4.0000, 2.6400));

    // t + 1, t ** 2 ... are new trackers (value_tracker.py:97-192)
    CHECK(audit_scene("        t = ValueTracker(2)\n"
                      "        a = t + 1\n"
                      "        b = t - 1\n"
                      "        c = t * 3\n"
                      "        d = t / 4\n"
                      "        e = t ** 2\n"
                      "        f = t % 3\n"
                      "        g = t // 2\n"
                      "        ds = VGroup(*[Dot([v.get_value(), k * 0.5 - 1.5, 0]) for k, v in enumerate([a, b, c, d, e, f, g])])\n"
                      "        self.add(ds)\n"
                      "        self.wait(0.1)\n", pr, info, 0.05));
    CHECK(info.warnings.empty());
    CHECK(is("ds", 224, 3.2500, 0.0000, 5.6600, 3.1600));

    // ComplexValueTracker: += and *= with complex numbers, tracker.points, get_value() * 1j
    CHECK(audit_scene("        t = ComplexValueTracker(1)\n"
                      "        t += 1j\n"
                      "        t *= 2\n"
                      "        d = Dot([t.get_value().real, t.get_value().imag, 0])\n"
                      "        self.add(d)\n"
                      "        self.wait(0.1)\n", pr, info, 0.05));
    CHECK(info.warnings.empty());
    CHECK(is("d", 32, 2.0000, 2.0000, 0.1600, 0.1600));

    // 
    CHECK(audit_scene("        tracker = ComplexValueTracker(-2 + 1j)\n"
                      "        dot = Dot().add_updater(lambda x: x.move_to(tracker.points))\n"
                      "        self.add(dot)\n"
                      "        self.play(tracker.animate.set_value(3 + 2j), run_time=0.5)\n"
                      "        self.play(tracker.animate.set_value(tracker.get_value() * 1j), run_time=0.5)\n"
                      "        self.play(tracker.animate.set_value(tracker.get_value() - 2j), run_time=0.5)\n"
                      "        self.play(tracker.animate.set_value(tracker.get_value() / (-2 + 3j)), run_time=0.5)\n", pr, info, 1.7));
    CHECK(info.warnings.empty());
    CHECK(is("dot", 32, -1.3253, 0.8160, 0.1600, 0.1600));

    // always(), .always and always_rotate get their arguments once, when they are called
    CHECK(audit_scene("        s = Square()\n"
                      "        d = Dot(color=RED)\n"
                      "        always(d.move_to, s.get_corner(UR))\n"
                      "        e = Dot(color=GREEN)\n"
                      "        e.always.move_to(s.get_corner(UL))\n"
                      "        f = Dot(color=BLUE)\n"
                      "        f.always.next_to(s, DOWN)\n"
                      "        r = Square(0.4).shift(LEFT * 3)\n"
                      "        always_rotate(r, about_point=s.get_left())\n"
                      "        self.add(s, d, e, f, r)\n"
                      "        self.play(s.animate.shift(RIGHT * 2), run_time=0.5)\n", pr, info, 0.4));
    CHECK(info.warnings.empty());
    CHECK(is("d", 32, 1.0000, 1.0000, 0.1600, 0.1600));
    CHECK(is("e", 32, -1.0000, 1.0000, 0.1600, 0.1600));
    CHECK(is("f", 32, 1.9174, -1.3300, 0.1600, 0.1600));
    CHECK(is("r", 16, -2.9805, -0.2783, 0.4518, 0.4518));

    // f_always calls its functions at every frame; its keywords are values
    CHECK(audit_scene("        s = Square()\n"
                      "        f_always(s.move_to, lambda: d.get_center())\n"
                      "        d = Dot().add_updater(lambda m, dt: m.shift(RIGHT * dt))\n"
                      "        self.add(s, d)\n"
                      "        self.wait(0.5)\n", pr, info, 0.4));
    CHECK(info.warnings.empty());
    CHECK(is("s", 16, 0.3667, 0.0000, 2.0000, 2.0000));
    CHECK(is("d", 32, 0.4000, 0.0000, 0.1600, 0.1600));

    // default values of a lambda: a loop variable, and a point worked out when the updater is added
    CHECK(audit_scene("        s = Square()\n"
                      "        d = Dot(RIGHT * 3)\n"
                      "        d.add_updater(lambda m, c=s.get_center(): m.move_to(c + UP * s.get_x()))\n"
                      "        self.add(s, d)\n"
                      "        self.play(s.animate.shift(RIGHT * 2), run_time=0.5)\n", pr, info, 0.4));
    CHECK(info.warnings.empty());
    CHECK(is("d", 32, 0.0000, 1.9174, 0.1600, 0.1600));

    // 
    CHECK(audit_scene("        t = ValueTracker(0)\n"
                      "        for i in range(3):\n"
                      "            d = always_redraw(lambda i=i: Dot([t.get_value(), i, 0]))\n"
                      "            self.add(d)\n"
                      "        ls = VGroup()\n"
                      "        for k, c in enumerate([RED, GREEN]):\n"
                      "            l = Line(LEFT, RIGHT, color=c)\n"
                      "            l.add_updater(lambda m, k=k, c=c: m.set_y(-k - 1 - t.get_value()).set_color(c))\n"
                      "            ls.add(l)\n"
                      "        self.add(ls)\n"
                      "        self.play(t.animate.set_value(1), run_time=0.5)\n", pr, info, 0.3));
    CHECK(info.warnings.empty());
    CHECK(is("ls", 8, 0.0000, -2.2342, 2.0000, 1.0000));

    // a mobject made inside a call of an updater; match_center, match_width
    CHECK(audit_scene("        t = ValueTracker(0)\n"
                      "        s = Square().add_updater(lambda m: m.become(Star().rotate(t.get_value()), match_center=True, match_width=True))\n"
                      "        s.shift(LEFT * 2)\n"
                      "        c = Circle().add_updater(lambda m: m.match_points(Square(side_length=1 + t.get_value())))\n"
                      "        k = Circle().shift(RIGHT * 3).add_updater(lambda m: m.match_style(s).match_width(c))\n"
                      "        self.add(s, c, k)\n"
                      "        self.play(t.animate.set_value(1), run_time=0.5)\n", pr, info, 0.3));
    CHECK(info.warnings.empty());
    CHECK(is("s", 40, -2.0000, 0.0000, 2.0000, 1.9678));
    CHECK(is("c", 16, 0.0000, 0.0000, 1.7342, 1.7342));
    CHECK(is("k", 32, 3.0000, 0.0000, 1.7342, 1.7342));

    // remove_updater(s.updaters[0])
    CHECK(audit_scene("        t = ValueTracker(0)\n"
                      "        s = Square()\n"
                      "        s.add_updater(lambda m: m.set_x(np.sin(t.get_value())) if t.get_value() < 2 else m.set_y(0.5))\n"
                      "        self.add(s)\n"
                      "        self.play(t.animate.set_value(4), run_time=0.7, rate_func=linear)\n"
                      "        s.remove_updater(s.updaters[0])\n"
                      "        self.play(t.animate.set_value(0), run_time=0.3)\n", pr, info, 0.9));
    CHECK(info.warnings.empty());
    CHECK(is("s", 16, 0.9447, 0.5000, 2.0000, 2.0000));

    // turn_animation_into_updater(s.animate.shift(RIGHT).build())
    CHECK(audit_scene("        s = Square()\n"
                      "        turn_animation_into_updater(s.animate(run_time=0.5).shift(RIGHT).build(), cycle=False)\n"
                      "        self.add(s)\n"
                      "        self.wait(1)\n", pr, info, 0.4));
    CHECK(info.warnings.empty());
    CHECK(is("s", 16, 0.9172, 0.0000, 2.0000, 2.0000));

    // always_rotate and the others give the mobject back
    CHECK(audit_scene("        a = always_rotate(Square(), rate=2)\n"
                      "        b = always_shift(Dot(LEFT * 3), RIGHT, 1)\n"
                      "        c = Circle()\n"
                      "        self.add(a, b, always(c.next_to, a, RIGHT), always_rotate(Triangle().shift(RIGHT * 3), rate=PI))\n"
                      "        self.wait(0.5)\n"
                      "        a.clear_updaters()\n"
                      "        self.wait(0.2)\n", pr, info, 0.6));
    CHECK(info.warnings.empty());
    CHECK(is("square1", 16, 0.0000, 0.0000, 2.7975, 2.7975));
    CHECK(is("c", 32, 2.6488, 0.0000, 2.0000, 2.0000));

    // two .animate of one mobject in a Succession / AnimationGroup share the target of the last one (mobject.py:3560, composition.py:80)
    CHECK(audit_scene("        d = Dot()\n"
                      "        self.add(d)\n"
                      "        self.play(Succession(d.animate.move_to(RIGHT * 2), d.animate.move_to(UP * 2), d.animate.move_to(LEFT)))\n"
                      "        self.wait(0.1)\n", pr, info, 0.6));
    CHECK(info.warnings.empty());
    CHECK(is("d", 32, -0.7342, 0.0000, 0.1600, 0.1600));

    // 
    CHECK(audit_scene("        d = Dot()\n"
                      "        self.add(d)\n"
                      "        self.play(Succession(d.animate.move_to(RIGHT * 2), d.animate.move_to(UP * 2), d.animate.move_to(LEFT)))\n"
                      "        self.wait(0.1)\n", pr, info, 1.5));
    CHECK(info.warnings.empty());
    CHECK(is("d", 32, -1.0000, 0.0000, 0.1600, 0.1600));

    // ... and the target is made where the expression stands, before anything moves
    CHECK(audit_scene("        a = Square()\n"
                      "        b = Circle().shift(RIGHT * 3)\n"
                      "        self.add(a, b)\n"
                      "        self.play(Succession(a.animate.shift(UP), b.animate.next_to(a, RIGHT)))\n"
                      "        self.play(LaggedStart(a.animate.shift(DOWN * 2), b.animate.next_to(a, UP), lag_ratio=0.5))\n", pr, info, 2));
    CHECK(info.warnings.empty());
    CHECK(is("a", 16, 0.0000, 1.0000, 2.0000, 2.0000));
    CHECK(is("b", 32, 2.2500, 0.0000, 2.0000, 2.0000));

    // 
    CHECK(audit_scene("        a = Square()\n"
                      "        self.add(a)\n"
                      "        self.play(Succession(a.animate.shift(UP), Rotate(a, PI / 4), a.animate.scale(0.5)))\n"
                      "        self.play(Succession(AnimationGroup(a.animate.shift(RIGHT)), a.animate.shift(DOWN)))\n", pr, info, 1.4));
    CHECK(info.warnings.empty());
    CHECK(is("a", 16, 0.0000, 0.0000, 1.1855, 1.1855));

    // MaintainPositionRelativeTo follows frame by frame (its object is a frame old)
    CHECK(audit_scene("        s = Square()\n"
                      "        d = Dot(UP * 2)\n"
                      "        self.add(s, d)\n"
                      "        self.play(MaintainPositionRelativeTo(d, s), s.animate.shift(RIGHT * 2))\n"
                      "        self.wait(0.1)\n", pr, info, 0.5));
    CHECK(info.warnings.empty());
    CHECK(is("d", 32, 0.8326, 2.0000, 0.1600, 0.1600));

    // a group updates only the animations that play now; a finished one leaves its mobject alone
    CHECK(audit_scene("        t = ValueTracker(0)\n"
                      "        d = Dot().add_updater(lambda m: m.set_x(t.get_value()))\n"
                      "        self.add(d)\n"
                      "        self.play(LaggedStart(t.animate.set_value(1), d.animate.set_y(1), lag_ratio=0.5))\n"
                      "        self.play(LaggedStart(d.animate.set_y(0), t.animate.set_value(3), lag_ratio=0.5))\n", pr, info, 2.8));
    CHECK(info.warnings.empty());
    CHECK(is("d", 32, 2.0000, 0.0000, 0.1600, 0.1600));

    // Succession suspends the updaters of the active animation only, and the target is updated as well
    CHECK(audit_scene("        s = Square()\n"
                      "        self.add(s)\n"
                      "        s.add_updater(lambda m, dt: m.rotate(dt))\n"
                      "        self.play(Succession(s.animate.shift(RIGHT), s.animate.shift(UP)))\n"
                      "        self.play(LaggedStart(s.animate.shift(LEFT), Create(Circle()), lag_ratio=0.3))\n"
                      "        self.wait(0.2)\n", pr, info, 1.4));
    CHECK(info.warnings.empty());
    CHECK(is("s", 16, 0.0000, 1.0000, 2.3108, 2.3108));

    // 
    CHECK(audit_scene("        t = ValueTracker(0)\n"
                      "        a = Square()\n"
                      "        b = always_redraw(lambda: Circle(radius=1 + t.get_value()).shift(RIGHT * 2))\n"
                      "        self.add(a)\n"
                      "        self.play(ReplacementTransform(a, b), t.animate.set_value(1))\n"
                      "        self.play(t.animate.set_value(0), run_time=0.5)\n", pr, info, 0.6));
    CHECK(info.warnings.empty());
    CHECK(is("a", 32, 1.4684, 0.0000, 2.0000, 2.0000));
    CHECK(is("b", 32, 2.0000, 0.0000, 3.3259, 3.3259));

    // a loop over the parts of the argument, with dt
    CHECK(audit_scene("        g = VGroup(*[Square(0.5).shift(RIGHT * k) for k in range(3)])\n"
                      "        def upd(m, dt):\n"
                      "            for k, d in enumerate(m):\n"
                      "                d.rotate(dt * (k + 1))\n"
                      "        g.add_updater(upd)\n"
                      "        self.add(g)\n"
                      "        self.wait(0.5)\n"
                      "        for m in g:\n"
                      "            m.add_updater(lambda x, dt: x.shift(UP * dt))\n"
                      "        self.wait(0.5)\n", pr, info, 0.8));
    CHECK(info.warnings.empty());
    CHECK(is("g", 48, 0.9998, 0.3000, 2.7065, 0.7070));

    // 
    CHECK(audit_scene("        g = VGroup(*[Square(0.5).shift(RIGHT * k) for k in range(4)])\n"
                      "        def upd(m, dt):\n"
                      "            for d in m[1:]:\n"
                      "                d.rotate(dt)\n"
                      "            m[0].shift(UP * dt)\n"
                      "        g.add_updater(upd)\n"
                      "        self.add(g)\n"
                      "        self.wait(0.5)\n"
                      "        self.play(g.animate.shift(DOWN), run_time=0.5)\n", pr, info, 0.3));
    CHECK(info.warnings.empty());
    CHECK(is("g", 64, 1.5314, 0.1186, 3.5627, 0.8627));

    // 
    CHECK(audit_scene("        t = ValueTracker(0)\n"
                      "        g = VGroup(*[Dot([k, 0, 0]) for k in range(4)])\n"
                      "        def upd(m, dt):\n"
                      "            for k, d in enumerate(m):\n"
                      "                d.set_y(np.sin(k + t.get_value()))\n"
                      "        g.add_updater(upd)\n"
                      "        h = VGroup(Square(), Circle())\n"
                      "        h.add_updater(lambda m, dt: m[0].rotate(dt))\n"
                      "        h.add_updater(lambda m, dt: m[1].move_to(m[0].get_corner(UR)))\n"
                      "        self.add(g, h)\n"
                      "        self.play(t.animate.set_value(3), run_time=0.5)\n", pr, info, 0.3));
    CHECK(info.warnings.empty());
    CHECK(is("g", 128, 1.5000, -0.0376, 3.1600, 1.8492));
    CHECK(is("h", 48, 0.5000, 0.5000, 3.5017, 3.5017));

    // a function that fills a group in a loop whose length depends on a tracker
    CHECK(audit_scene("        t = ValueTracker(2)\n"
                      "        def pts():\n"
                      "            g = VGroup()\n"
                      "            n = int(t.get_value())\n"
                      "            for k in range(n):\n"
                      "                g.add(Dot([k, k / n, 0]))\n"
                      "            return g\n"
                      "        b = always_redraw(pts)\n"
                      "        self.add(b)\n"
                      "        self.play(t.animate.set_value(6), run_time=0.5, rate_func=linear)\n", pr, info, 0.4));
    CHECK(info.warnings.empty());
    CHECK(is("b", 160, 2.0000, 0.4000, 4.1600, 0.9600));

    // sum() of a comprehension; max() and min() of lists
    CHECK(audit_scene("        t = ValueTracker(2)\n"
                      "        s = Square().add_updater(lambda m: m.set_width(max([t.get_value() * k for k in range(1, 3)]) - min([t.get_value(), 1])))\n"
                      "        d = Dot().add_updater(lambda m: m.move_to(sum([t.get_value() * RIGHT / k for k in range(1, 4)])))\n"
                      "        self.add(s, d)\n"
                      "        self.play(t.animate.set_value(1), run_time=0.5)\n", pr, info, 0.3));
    CHECK(info.warnings.empty());
    CHECK(is("s", 16, 0.0000, 0.0000, 1.5316, 1.5316));
    CHECK(is("d", 32, 2.3206, 0.0000, 0.1600, 0.1600));

    // a value read before a call stays what it was
    CHECK(audit_scene("        s = Square()\n"
                      "        def upd(m, dt):\n"
                      "            p = m.get_center()\n"
                      "            m.shift(RIGHT * dt)\n"
                      "            m.set_y(p[0] * 2)\n"
                      "        s.add_updater(upd)\n"
                      "        self.add(s)\n"
                      "        self.wait(1)\n", pr, info, 0.5));
    CHECK(info.warnings.empty());
    CHECK(is("s", 16, 0.5000, 0.9333, 2.0000, 2.0000));

    // state between the frames: self.x, a dict, an array, nonlocal
    CHECK(audit_scene("        self.theta = 1.0\n"
                      "        self.omega = 0\n"
                      "        L = 2\n"
                      "        pivot = UP * 2\n"
                      "        rod = Line(pivot, pivot + L * (np.sin(1.0) * RIGHT - np.cos(1.0) * UP))\n"
                      "        bob = Dot(rod.get_end(), radius=0.2, color=RED)\n"
                      "        def step(m, dt):\n"
                      "            acc = -9.8 / L * np.sin(self.theta)\n"
                      "            self.omega += acc * dt\n"
                      "            self.theta += self.omega * dt\n"
                      "            m.put_start_and_end_on(pivot, pivot + L * (np.sin(self.theta) * RIGHT - np.cos(self.theta) * UP))\n"
                      "        rod.add_updater(step)\n"
                      "        bob.add_updater(lambda b: b.move_to(rod.get_end()))\n"
                      "        self.add(rod, bob)\n"
                      "        self.wait(2)\n", pr, info, 0.8));
    CHECK(info.warnings.empty());
    CHECK(is("rod", 4, -0.1269, 1.0081, 0.2538, 1.9838));
    CHECK(is("bob", 32, -0.2538, 0.0162, 0.4000, 0.4000));

    // 
    CHECK(audit_scene("        st = {\"x\": 0.0, \"v\": 2.0}\n"
                      "        d = Dot()\n"
                      "        def step(m, dt):\n"
                      "            x, v = st[\"x\"], st[\"v\"]\n"
                      "            a = -4 * x\n"
                      "            st[\"v\"] = v + a * dt\n"
                      "            st[\"x\"] = x + st[\"v\"] * dt\n"
                      "            m.move_to([st[\"x\"], 1, 0])\n"
                      "        d.add_updater(step)\n"
                      "        self.add(d)\n"
                      "        self.wait(1.5)\n", pr, info, 0.7));
    CHECK(info.warnings.empty());
    CHECK(is("d", 32, 0.9860, 1.0000, 0.1600, 0.1600));

    // 
    CHECK(audit_scene("        vel = np.array([3.1, 2.07, 0.0])\n"
                      "        ball = Circle(radius=0.3, color=BLUE, fill_opacity=1)\n"
                      "        def bounce(m, dt):\n"
                      "            m.shift(vel * dt)\n"
                      "            if m.get_right()[0] > 2 or m.get_left()[0] < -2:\n"
                      "                vel[0] *= -1\n"
                      "            if m.get_top()[1] > 1 or m.get_bottom()[1] < -1:\n"
                      "                vel[1] = -vel[1]\n"
                      "        ball.add_updater(bounce)\n"
                      "        self.add(ball)\n"
                      "        self.wait(3)\n", pr, info, 2.5));
    CHECK(info.warnings.empty());
    CHECK(is("ball", 32, 0.7233, -0.6210, 0.6000, 0.6000));

    // ... an updater that returns early, a branch with several calls
    CHECK(audit_scene("        x = 0\n"
                      "        n = 0\n"
                      "        s = Square()\n"
                      "        def upd(m, dt):\n"
                      "            nonlocal x, n\n"
                      "            if dt == 0:\n"
                      "                return\n"
                      "            n += 1\n"
                      "            x += dt\n"
                      "            if n % 5 == 0:\n"
                      "                m.rotate(0.3)\n"
                      "                m.scale(1.05)\n"
                      "            else:\n"
                      "                m.shift(RIGHT * 0.02)\n"
                      "        s.add_updater(upd)\n"
                      "        self.add(s)\n"
                      "        self.wait(1)\n", pr, info, 0.8));
    CHECK(info.warnings.empty());
    CHECK(is("s", 16, 0.4000, 0.0000, 3.1467, 3.1467));

    // 
    CHECK(audit_scene("        self.t = 0\n"
                      "        num = DecimalNumber(0)\n"
                      "        s = Square().shift(DOWN * 2)\n"
                      "        def tick(m, dt):\n"
                      "            self.t += dt\n"
                      "            m.set_value(self.t)\n"
                      "        num.add_updater(tick)\n"
                      "        s.add_updater(lambda m: m.set_x(np.sin(self.t * 4)))\n"
                      "        self.add(num, s)\n"
                      "        self.wait(0.6)\n"
                      "        num.remove_updater(tick)\n"
                      "        self.wait(0.3)\n"
                      "        self.t = 0.2\n"
                      "        self.wait(0.3)\n", pr, info, 0.55));
    CHECK(info.warnings.empty());
    CHECK(is("s", 16, 0.8085, -2.0000, 2.0000, 2.0000));

    // 
    CHECK(audit_scene("        pos = [0, 0, 0]\n"
                      "        d = Dot()\n"
                      "        def f(m, dt):\n"
                      "            pos[0] += dt\n"
                      "            pos[1] = pos[0] ** 2\n"
                      "            m.move_to(pos)\n"
                      "        d.add_updater(f)\n"
                      "        tr = TracedPath(d.get_center)\n"
                      "        self.add(d, tr)\n"
                      "        self.wait(1)\n", pr, info, 0.7));
    CHECK(info.warnings.empty());
    CHECK(is("d", 32, 0.7000, 0.4900, 0.1600, 0.1600));

    // state on the mobject: a condition is asked once for all it does
    CHECK(audit_scene("        d = Dot(LEFT * 2)\n"
                      "        d.direction = 1\n"
                      "        def f(m, dt):\n"
                      "            old = m.get_x()\n"
                      "            m.shift(RIGHT * 3 * dt * m.direction)\n"
                      "            if m.get_x() > 1:\n"
                      "                m.direction = -1\n"
                      "                m.set_color(RED)\n"
                      "            elif m.get_x() < -1 and old >= -1:\n"
                      "                m.direction = 1\n"
                      "                m.set_color(BLUE)\n"
                      "        d.add_updater(f)\n"
                      "        self.add(d)\n"
                      "        self.wait(3)\n", pr, info, 2.5));
    CHECK(info.warnings.empty());
    CHECK(is("d", 32, 0.7000, 0.0000, 0.1600, 0.1600));

    // 
    CHECK(audit_scene("        d = Dot(UP * 2)\n"
                      "        d.vy = 0.0\n"
                      "        def fall(m, dt):\n"
                      "            m.vy -= 9.8 * dt\n"
                      "            m.shift(UP * m.vy * dt)\n"
                      "            if m.get_y() < -2:\n"
                      "                m.set_y(-2)\n"
                      "                m.vy = -m.vy * 0.8\n"
                      "        d.add_updater(fall)\n"
                      "        self.add(d)\n"
                      "        self.wait(2)\n", pr, info, 1.6));
    CHECK(info.warnings.empty());
    CHECK(is("d", 32, 0.0000, 0.4239, 0.1600, 0.1600));

    // two attributes of two mobjects change places
    CHECK(audit_scene("        a = Dot(LEFT * 2, color=RED); b = Dot(RIGHT, color=BLUE)\n"
                      "        a.v = 2.0\n"
                      "        b.v = -1.0\n"
                      "        def f(m, dt):\n"
                      "            a.shift(RIGHT * a.v * dt)\n"
                      "            b.shift(RIGHT * b.v * dt)\n"
                      "            if abs(a.get_x() - b.get_x()) < 0.16:\n"
                      "                a.v, b.v = b.v, a.v\n"
                      "        g = VGroup(a, b).add_updater(f)\n"
                      "        self.add(g)\n"
                      "        self.wait(2)\n", pr, info, 1.8));
    CHECK(info.warnings.empty());
    CHECK(is("a", 32, -0.9000, 0.0000, 0.1600, 0.1600));
    CHECK(is("b", 32, 1.7000, 0.0000, 0.1600, 0.1600));

    // x, y, z = m.state
    CHECK(audit_scene("        d = Dot()\n"
                      "        d.state = np.array([1.0, 1.0, 0.5])\n"
                      "        def lor(m, dt):\n"
                      "            x, y, z = m.state\n"
                      "            dx = 10 * (y - x)\n"
                      "            dy = x * (28 - z) - y\n"
                      "            dz = x * y - 8 / 3 * z\n"
                      "            m.state = m.state + np.array([dx, dy, dz]) * dt * 0.2\n"
                      "            m.move_to(m.state * 0.1)\n"
                      "        d.add_updater(lor)\n"
                      "        self.add(d, TracedPath(d.get_center, stroke_color=BLUE))\n"
                      "        self.wait(1)\n", pr, info, 0.8));
    CHECK(info.warnings.empty());
    CHECK(is("d", 32, 0.3983, 0.8548, 0.1600, 0.1600));

    // a loop in an updater
    CHECK(audit_scene("        d = Dot(RIGHT * 2)\n"
                      "        d.vel = np.array([0, 1.0, 0])\n"
                      "        def orbit(m, dt):\n"
                      "            for _ in range(4):\n"
                      "                r = m.get_center()\n"
                      "                acc = -4 * r / np.linalg.norm(r) ** 3\n"
                      "                m.vel = m.vel + acc * dt / 4\n"
                      "                m.shift(m.vel * dt / 4)\n"
                      "        d.add_updater(orbit)\n"
                      "        self.add(d)\n"
                      "        self.wait(1.5)\n", pr, info, 1.2));
    CHECK(info.warnings.empty());
    CHECK(is("d", 32, 1.2523, 1.0340, 0.1600, 0.1600));

    // Scene.add_updater: also for a tracker that is not in the scene
    CHECK(audit_scene("        t = ValueTracker(0)\n"
                      "        d = Dot().add_updater(lambda m: m.set_x(t.get_value()))\n"
                      "        self.add(d)\n"
                      "        self.add_updater(lambda dt: t.increment_value(dt))\n"
                      "        self.wait(0.5)\n", pr, info, 0.4));
    CHECK(info.warnings.empty());
    CHECK(is("d", 32, 0.3667, 0.0000, 0.1600, 0.1600));

    // 
    CHECK(audit_scene("        s = Square()\n"
                      "        c = Circle().add_updater(lambda m: m.move_to(s))\n"
                      "        self.add(c)\n"
                      "        def f(dt):\n"
                      "            s.shift(RIGHT * dt)\n"
                      "        self.add_updater(f)\n"
                      "        self.wait(0.5)\n"
                      "        self.remove_updater(f)\n"
                      "        self.wait(0.3)\n", pr, info, 0.7));
    CHECK(info.warnings.empty());
    CHECK(is("s", 16, 0.4667, 0.0000, 2.0000, 2.0000));
    CHECK(is("c", 32, 0.4667, 0.0000, 2.0000, 2.0000));

    // Python looks variables up when the function runs: one that is set later, the last value of a loop
    CHECK(audit_scene("        self.speed = 1\n"
                      "        w = Circle(radius=1); w.add(Line(ORIGIN, RIGHT))\n"
                      "        w.add_updater(lambda m, dt: m.rotate(self.speed * dt, about_point=ORIGIN))\n"
                      "        self.add(w)\n"
                      "        self.wait(0.5)\n"
                      "        self.speed = 5\n"
                      "        self.wait(0.5)\n", pr, info, 0.8));
    CHECK(info.warnings.empty());
    CHECK(is("w", 36, 0.0000, 0.0000, 2.0516, 2.0516));

    // 
    CHECK(audit_scene("        amp = 1\n"
                      "        t = ValueTracker(0)\n"
                      "        def f(m):\n"
                      "            m.move_to([t.get_value(), amp * np.sin(t.get_value()), 0])\n"
                      "        d = Dot().add_updater(f)\n"
                      "        self.add(d)\n"
                      "        self.play(t.animate.set_value(1), run_time=0.5)\n"
                      "        amp = 2\n"
                      "        self.play(t.animate.set_value(2), run_time=0.5)\n"
                      "        amp += 1\n"
                      "        self.play(t.animate.set_value(0), run_time=0.5)\n", pr, info, 0.9));
    CHECK(info.warnings.empty());
    CHECK(is("d", 32, 1.9587, 1.8514, 0.1600, 0.1600));

    // 
    CHECK(audit_scene("        t = ValueTracker(0)\n"
                      "        dots = VGroup(*[Dot() for _ in range(3)])\n"
                      "        for i in range(3):\n"
                      "            dots[i].add_updater(lambda m: m.move_to([t.get_value(), i, 0]))\n"
                      "        self.add(dots)\n"
                      "        self.play(t.animate.set_value(1), run_time=0.5)\n", pr, info, 0.3));
    CHECK(info.warnings.empty());
    CHECK(is("dots", 96, 0.7342, 2.0000, 0.1600, 0.1600));

    // 
    CHECK(audit_scene("        t = ValueTracker(0)\n"
                      "        dots = VGroup(*[Dot() for _ in range(3)])\n"
                      "        for i in range(3):\n"
                      "            dots[i].add_updater(lambda m, i=i: m.move_to([t.get_value(), i, 0]))\n"
                      "        self.add(dots)\n"
                      "        self.play(t.animate.set_value(1), run_time=0.5)\n", pr, info, 0.3));
    CHECK(info.warnings.empty());
    CHECK(is("dots", 96, 0.7342, 1.0000, 0.1600, 2.1600));

    // always_redraw(lambda: A() if c else B()), dots[int(t.get_value())]
    CHECK(audit_scene("        t = ValueTracker(0)\n"
                      "        s = always_redraw(lambda: Square(side_length=1 + t.get_value()) if t.get_value() < 0.5 else Circle(color=YELLOW))\n"
                      "        self.add(s)\n"
                      "        self.play(t.animate.set_value(1.5), run_time=1, rate_func=linear)\n", pr, info, 0.2));
    CHECK(info.warnings.empty());
    CHECK(is("s", 16, 0.0000, 0.0000, 1.3000, 1.3000));

    // 
    CHECK(audit_scene("        t = ValueTracker(0)\n"
                      "        s = always_redraw(lambda: Square(side_length=1 + t.get_value()) if t.get_value() < 0.5 else Circle(color=YELLOW))\n"
                      "        self.add(s)\n"
                      "        self.play(t.animate.set_value(1.5), run_time=1, rate_func=linear)\n", pr, info, 0.8));
    CHECK(info.warnings.empty());
    CHECK(is("s", 32, 0.0000, 0.0000, 2.0000, 2.0000));

    // 
    CHECK(audit_scene("        t = ValueTracker(0)\n"
                      "        g = always_redraw(lambda: VGroup(Dot(LEFT) if t.get_value() < 0.5 else Square(), Circle(color=RED if t.get_value() > 0.3 else BLUE)))\n"
                      "        self.add(g)\n"
                      "        self.play(t.animate.set_value(1), run_time=0.7, rate_func=linear)\n", pr, info, 0.5));
    CHECK(info.warnings.empty());
    CHECK(is("g", 64, 0.0000, 0.0000, 2.0000, 2.0000));

    // 
    CHECK(audit_scene("        t = ValueTracker(0)\n"
                      "        sq = VGroup(*[Square(0.5) for _ in range(4)]).arrange(RIGHT)\n"
                      "        d = Dot().add_updater(lambda m: m.move_to(sq[int(t.get_value())]))\n"
                      "        self.add(sq, d)\n"
                      "        self.play(t.animate.set_value(3), run_time=0.7, rate_func=linear)\n", pr, info, 0.5));
    CHECK(info.warnings.empty());
    CHECK(is("d", 32, 0.3750, 0.0000, 0.1600, 0.1600));

    // wait_until(condition) ends after the first frame at which it is true
    CHECK(audit_scene("        d = Dot(LEFT * 3)\n"
                      "        d.add_updater(lambda m, dt: m.shift(RIGHT * dt))\n"
                      "        self.add(d)\n"
                      "        self.wait_until(lambda: d.get_x() > -2)\n"
                      "        d.clear_updaters()\n"
                      "        self.wait(0.2)\n", pr, info, 1.2));
    CHECK(info.warnings.empty());
    CHECK(is("d", 32, -1.9667, 0.0000, 0.1600, 0.1600));

    // 
    CHECK(audit_scene("        self.n = 0\n"
                      "        d = Dot()\n"
                      "        def f(m, dt):\n"
                      "            self.n += 1\n"
                      "            m.shift(UP * 0.1)\n"
                      "        d.add_updater(f)\n"
                      "        self.add(d)\n"
                      "        self.wait(3, stop_condition=lambda: self.n >= 12)\n"
                      "        self.play(d.animate.scale(3), run_time=0.4)\n", pr, info, 0.7));
    CHECK(info.warnings.empty());
    CHECK(is("d", 32, 0.0000, 2.4000, 0.4710, 0.4710));

    // an updater that is a method of a class written in construct()
    CHECK(audit_scene("        class Ball(Circle):\n"
                      "            def __init__(self, vel, **kw):\n"
                      "                super().__init__(radius=0.2, **kw)\n"
                      "                self.velocity = vel\n"
                      "                self.add_updater(lambda m, dt: m.step(dt))\n"
                      "            def step(self, dt):\n"
                      "                self.velocity = self.velocity + DOWN * 3 * dt\n"
                      "                self.shift(self.velocity * dt)\n"
                      "        b = Ball(np.array([1.0, 2.0, 0]), color=GREEN)\n"
                      "        c = Ball(np.array([-1.0, 1.0, 0]), color=RED)\n"
                      "        self.add(b, c)\n"
                      "        self.wait(1)\n", pr, info, 0.6));
    CHECK(info.warnings.empty());
    CHECK(is("ball_0", 32, 0.6000, 0.6300, 0.4000, 0.4000));
    CHECK(is("ball_1", 32, -0.6000, 0.0300, 0.4000, 0.4000));

    // an updater that removes itself
    CHECK(audit_scene("        d = Dot(LEFT * 2)\n"
                      "        def go(m, dt):\n"
                      "            m.shift(RIGHT * 4 * dt)\n"
                      "            if m.get_x() > 0:\n"
                      "                m.remove_updater(go)\n"
                      "        d.add_updater(go)\n"
                      "        self.add(d)\n"
                      "        self.wait(1)\n", pr, info, 0.9));
    CHECK(info.warnings.empty());
    CHECK(is("d", 32, 0.1333, 0.0000, 0.1600, 0.1600));

    // class methods in .animate, @override_animate
    CHECK(audit_scene("        class Box(VGroup):\n"
                      "            def __init__(self, **kw):\n"
                      "                super().__init__(Square(), Dot(), **kw)\n"
                      "            def grow(self, f):\n"
                      "                self.scale(f)\n"
                      "                return self\n"
                      "            @override_animate(grow)\n"
                      "            def _grow_anim(self, f, anim_args=None):\n"
                      "                if anim_args is None:\n"
                      "                    anim_args = {}\n"
                      "                return FadeToColor(self, RED, **anim_args)\n"
                      "        b = Box()\n"
                      "        self.add(b)\n"
                      "        self.play(b.animate.grow(2))\n"
                      "        self.play(b.animate(run_time=0.4).grow(2))\n"
                      "        self.wait(0.1)\n", pr, info, 0.5));
    CHECK(info.warnings.empty());
    CHECK(is("b", 48, 0.0000, 0.0000, 2.0000, 2.0000));

    // 
    CHECK(audit_scene("        class Box(VGroup):\n"
                      "            def __init__(self, **kw):\n"
                      "                super().__init__(Square(), Dot(), **kw)\n"
                      "            def grow(self, f):\n"
                      "                self.scale(f)\n"
                      "                self.set_color(RED)\n"
                      "                return self\n"
                      "        b = Box()\n"
                      "        self.add(b)\n"
                      "        self.play(b.animate.grow(2), run_time=0.5)\n"
                      "        self.play(b.animate.grow(0.5).shift(UP), run_time=0.5)\n", pr, info, 0.8));
    CHECK(info.warnings.empty());
    CHECK(is("b", 48, 0.0000, 0.7342, 2.5316, 2.5316));

    // 0.4 + 0.2 is the first frame of the next step
    CHECK(audit_scene("        s = Square()\n"
                      "        self.add(s)\n"
                      "        for k in range(3):\n"
                      "            s.spin = 1 + k\n"
                      "            u = lambda m, dt: m.rotate(m.spin * dt)\n"
                      "            s.add_updater(u)\n"
                      "            self.wait(0.2)\n"
                      "            s.remove_updater(u)\n"
                      "            self.play(s.animate.shift(RIGHT * 0.5), run_time=0.2)\n", pr, info, 0.6));
    CHECK(info.warnings.empty());
    CHECK(is("s", 16, 0.5000, 0.0000, 2.7140, 2.7140));

    // sq.updaters.pop()
    CHECK(audit_scene("        s = Square()\n"
                      "        s.add_updater(lambda m, dt: m.rotate(dt)).add_updater(lambda m, dt: m.shift(RIGHT * dt))\n"
                      "        self.add(s)\n"
                      "        self.wait(0.5)\n"
                      "        s.updaters.pop()\n"
                      "        self.wait(0.5)\n", pr, info, 0.8));
    CHECK(info.warnings.empty());
    CHECK(is("s", 16, 0.4667, 0.0, 2.8279, 2.8279));

    // EXTRA: what is drawn before the first moving mobject is one picture per play (cairo_renderer.py:126): the square is moved, but shows later
    CHECK(audit_scene("        s = Square()\n"
                      "        d = Dot().add_updater(lambda m, dt: (m.shift(UP * dt), s.shift(RIGHT * dt)))\n"
                      "        self.add(s, d)\n"
                      "        self.wait(0.5)\n", pr, info, 0.4));
    CHECK(is("s", 16, 0.4, 0, 2, 2));
    {
        mc::Scene drawn = mc::evaluate(pr, 0.4);
        CHECK(drawn.mobjects.size() == 2 && near(drawn.mobjects[0]->get_center().x, 0) && near(drawn.mobjects[1]->get_center().y, 0.4));
        CHECK(pr.to_python().find("s.shift(RIGHT * dt)") != std::string::npos);
    }
    // EXTRA: a script that computes (the runner) keeps an updater with dt that has a state as the function it is (python: the
    // three balls share `vy`, which is 1 when the scene goes on)
    {
        const std::string script = "from manim import *\n\ndef table(**kw):\n    return {k: v * 1.0 for k, v in kw.items()}\n\nclass A(Scene):\n"
                                   "    def construct(self):\n        p = table(a=1)\n        self.t = 0\n        balls = []\n"
                                   "        for k in range(3):\n            ball = Dot([k - p['a'], 2, 0])\n            vy = 0.5 * k\n"
                                   "            def fall(m, dt):\n                nonlocal vy\n                vy -= 4 * dt\n"
                                   "                m.shift(UP * vy * dt)\n            ball.add_updater(fall)\n            balls.append(ball)\n"
                                   "        e = Dot()\n        e.velocity = np.array([1.0, 2.0, 0])\n        def step(m, dt):\n"
                                   "            self.t += dt\n            m.velocity = m.velocity + DOWN * 3 * dt\n            (x, y, z) = m.get_center()\n"
                                   "            if self.t > 0.25:\n                m.shift(m.velocity * dt)\n            else:\n                m.move_to([x, y + dt, 0])\n"
                                   "        e.add_updater(step)\n        self.add(*balls, e)\n        self.wait(0.5)\n";
        FlatScript flat;
        std::string why;
        CHECK(run_script(script, "", "", flat, why));
        CHECK(flat.notes.empty() && flat.code.find("def fall_3(m, dt):") != std::string::npos && flat.code.find("        vy = 1.0\n") != std::string::npos);
        Project made;
        CHECK(Project::from_python(flat.code, made));
        // by hand, at 60 fps: frame n has run n updates of each ball, one after the other
        double t = 0, vy = 1, velocity = 2, x = 0, y = 0, high[3] = {2, 2, 2};
        const double dt = 1.0 / made.fps;
        const int frames = (int)std::lround(0.4 / dt);
        for (int n = 0; n < frames; ++n) {
            for (double& h : high) { vy -= 4 * dt; h += vy * dt; }
            t += dt;
            velocity -= 3 * dt;
            if (t > 0.25) { x += dt; y += velocity * dt; } else y += dt;
        }
        mc::Scene drawn = mc::evaluate(made, frames * dt);
        CHECK(drawn.mobjects.size() == 4);
        if (drawn.mobjects.size() == 4) {
            for (int k = 0; k < 3; ++k) CHECK(near(drawn.mobjects[(size_t)k]->get_center().y, high[k], 1e-6));
            CHECK(near(drawn.mobjects[3]->get_center().x, x, 1e-6) && near(drawn.mobjects[3]->get_center().y, y, 1e-6));
        }
    }
}
