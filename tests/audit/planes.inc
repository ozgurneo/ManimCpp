// Audit against Manim 0.22.1, area "planes": scenes whose numbers were measured in Manim with tools/compare_scene.py.
// Included into main() of test_core.cpp; use audit_scene(body, pr, info, t, &notes) and CHECK.
{
    mc::Project pr;
    mc::EvalInfo info;
    std::vector<std::string> notes;
    auto sub = [](const MobPtr& m, std::initializer_list<int> path) {  // m[i][j]..., null when it is not there
        MobPtr at = m;
        for (int i : path) { if (!at || i < 0 || i >= (int)at->submobjects.size()) return MobPtr(); at = at->submobjects[i]; }
        return at;
    };
    auto obj = [&](const char* id) { auto it = info.objects.find(id); return it == info.objects.end() ? MobPtr() : it->second; };
    auto rgb = [](const Color& c, double r, double g, double b) { return near(c.r, r, 0.004) && near(c.g, g, 0.004) && near(c.b, b, 0.004); };
    {   // no plane is smoothed after apply_function (VMobject.__init__ puts the flag back to False)
        CHECK(audit_scene("        p = NumberPlane(x_range=[-3,3], y_range=[-2,2])\n"
                          "        p.apply_function(lambda q: q + np.array([np.sin(q[1]), 0, 0]))\n        self.add(p)\n", pr, info));
        auto l = sub(obj("p"), {1, 3});
        CHECK(l && l->points.size() == 4 && near(l->points[1].x, -1.45606, 1e-4) && near(l->points[1].y, -0.66667, 1e-4));
    }
    {   // PolarPlane: None as azimuth_units, x_axis_config / y_axis_config, the places of the radius numbers
        CHECK(audit_scene("        a = PolarPlane(size=5, azimuth_units=None)\n"
                          "        b = PolarPlane(size=5, x_axis_config={\"stroke_color\": RED}, y_axis_config={\"include_ticks\": True, \"stroke_color\": GREEN})\n"
                          "        c = PolarPlane(radius_max=3)\n        d = PolarPlane(radius_max=3.0, radius_step=0.5)\n"
                          "        e = PolarPlane(size=5, faded_line_ratio=2, faded_line_style={\"stroke_opacity\": 0.4})\n"
                          "        self.add(a, b, c, d, e)\n", pr, info));
        CHECK(sub(obj("a"), {1}) && sub(obj("a"), {1})->submobjects.size() == 6 && sub(obj("a"), {0})->submobjects.empty());
        auto bx = sub(obj("b"), {2}), by = sub(obj("b"), {3});
        CHECK(bx && by && rgb(bx->stroke_color, 0.988, 0.384, 0.333) && rgb(by->stroke_color, 0.514, 0.757, 0.404));
        CHECK(bx && by && bx->submobjects.empty() && by->submobjects.size() == 1);
        CHECK(sub(obj("a"), {2}) && sub(obj("a"), {2})->attrs["nl_ndp"] == 1);  // np.array((-4.0, 4.0, 1)): the step is 1.0
        CHECK(sub(obj("c"), {2}) && sub(obj("c"), {2})->attrs["nl_ndp"] == 0 && sub(obj("d"), {2})->attrs["nl_ndp"] == 1);
        auto ray = sub(obj("e"), {0, 0}), circle = sub(obj("e"), {0});
        if (circle && !circle->submobjects.empty()) circle = circle->submobjects.back();
        CHECK(ray && near(ray->stroke_width, 4) && near(ray->stroke_opacity, 0.4) && rgb(ray->stroke_color, 1, 1, 1));  // a Line() with one key changed
        CHECK(circle && near(circle->stroke_width, 4) && rgb(circle->stroke_color, 0.988, 0.384, 0.333));           // a Circle()
    }
    {   // NumberPlane: faded_line_style changes its keys only; colour lists and fill keys; None as a range; reversed ranges; LogBase
        CHECK(audit_scene("        a = NumberPlane(x_range=[-3, 3], y_range=[-2, 2], faded_line_ratio=2, faded_line_style={\"stroke_color\": GREEN})\n"
                          "        b = NumberPlane(background_line_style={\"stroke_color\": [RED, BLUE], \"stroke_width\": 6, \"fill_opacity\": 0.3}, x_range=[-2,2], y_range=[-2,2])\n"
                          "        c = NumberPlane(x_range=None, y_range=[-1, 1])\n        d = NumberPlane(x_range=[3, -3, -1], y_range=[-2, 2])\n"
                          "        e = NumberPlane(x_range=[-3, 3], y_range=[-2, 2], axis_config={\"stroke_opacity\": 0.4, \"include_ticks\": True, \"include_tip\": True})\n"
                          "        f = NumberPlane(x_range=(-3,3,1), y_range=(-1,3,1), y_axis_config={\"scaling\": LogBase(10)}, faded_line_ratio=2)\n"
                          "        g = NumberPlane(x_range=[4, -2, -1], y_range=(-2, 2, 1), y_length=4, x_length=8)\n"
                          "        self.add(a, b, c, d, e, f, g)\n", pr, info, 0, &notes));
        for (auto& w : info.warnings) std::printf("planes: %s\n", w.c_str());
        CHECK(info.warnings.empty());
        auto a = sub(obj("a"), {0, 0});
        CHECK(a && near(a->stroke_width, 4) && near(a->stroke_opacity, 1) && rgb(a->stroke_color, 0.514, 0.757, 0.404));
        auto b = sub(obj("b"), {1, 0});
        CHECK(b && b->stroke_gradient.size() == 2 && near(b->fill_opacity, 0.3) && near(b->stroke_width, 6));
        CHECK(sub(obj("c"), {2}) && near(sub(obj("c"), {2})->start_point().x, -7, 1e-6) && sub(obj("c"), {1})->submobjects.size() == 14);
        auto d = obj("d");
        CHECK(sub(d, {1, 0}) && near(sub(d, {1, 0})->start_point().x, 3, 1e-6) && near(sub(d, {2})->start_point().x, 3, 1e-6));
        CHECK(sub(d, {1}) && near(sub(d, {1})->submobjects.back()->start_point().x, -2, 1e-6) && near(sub(d, {1})->submobjects.back()->start_point().y, -2, 1e-6));
        auto ex = sub(obj("e"), {2});  // [tip, ticks]: the line and the ticks (match_style) have the opacity, the tip does not
        CHECK(ex && near(ex->stroke_opacity, 0.4) && sub(ex, {1, 0}) && near(sub(ex, {1, 0})->stroke_opacity, 0.4) && near(sub(ex, {0})->stroke_opacity, 1));
        auto f = obj("f");
        CHECK(sub(f, {1}) && sub(f, {1})->submobjects.size() == 7 && sub(f, {0})->submobjects.size() == 12);
        CHECK(sub(f, {1, 3}) && near(sub(f, {1, 0})->start_point().y, -1, 1e-6) && near(sub(f, {1, 3})->start_point().y, -2, 1e-6));
        CHECK(sub(f, {3}) && near(sub(f, {3})->start_point().y, -2, 1e-6));
        auto g = obj("g");
        CHECK(sub(g, {1, 5}) && near(sub(g, {1, 3})->start_point().x, 4, 1e-6) && near(sub(g, {1, 4})->start_point().x, 2.666667, 1e-5));
    }
    const std::string axes = "        ax = Axes(x_range=[-3,3], y_range=[-2,4])\n        g = ax.plot(lambda x: x**2 - 1)\n";
    {   // lines from an axis: any line class and every key of line_config; get_T_label leaves a mobject label alone
        CHECK(audit_scene(axes + "        t = ax.get_T_label(x_val=1.03, graph=g, label=Square(), label_color=RED)\n"
                                 "        v = ax.get_vertical_line(ax.c2p(1.03, 2.03), line_func=Arrow, line_config={\"tip_length\": 0.2})\n"
                                 "        h = ax.get_horizontal_line(ax.c2p(1.03, 2.03), line_func=DoubleArrow)\n"
                                 "        u = ax.get_T_label(-1.03, g, line_func=Arrow)\n"
                                 "        a = ax.get_vertical_lines_to_graph(g, [-2, 2], 5, line_func=Line)\n"
                                 "        b = ax.get_vertical_lines_to_graph(g, [-2.5, 0], 5, line_config={\"dashed_ratio\": 0.85}, stroke_width=3)\n"
                                 "        l = ax.get_horizontal_line(ax.c2p(1.03, 2.03), line_config={\"stroke_opacity\": 0.5})\n"
                                 "        self.add(ax, g, t, v, h, u, a, b, l)\n", pr, info, 0, &notes));
        for (auto& w : info.warnings) std::printf("planes: %s\n", w.c_str());
        CHECK(info.warnings.empty());
        auto t = obj("t");
        CHECK(t && t->submobjects.size() == 3 && rgb(t->submobjects[0]->stroke_color, 1, 1, 1));
        auto v = obj("v");
        CHECK(v && v->submobjects.size() == 1 && near(v->stroke_width, 2) && !v->points.empty());
        CHECK(v && !v->points.empty() && approx(v->points.front(), Vec3(2.06, -0.75, 0), 1e-4) && approx(v->points.back(), Vec3(2.06, 0.58, 0), 1e-4));
        auto h = obj("h");
        CHECK(h && h->submobjects.size() == 2 && approx(h->points.front(), Vec3(0.6, 1.03, 0), 1e-4) && approx(h->points.back(), Vec3(1.46, 1.03, 0), 1e-4));
        auto u = sub(obj("u"), {1});
        CHECK(u && u->submobjects.size() == 1 && approx(u->points.back(), Vec3(-2.06, -0.95433, 0), 1e-4) && rgb(u->stroke_color, 1, 1, 0));
        auto a = obj("a");
        CHECK(a && a->submobjects.size() == 5 && sub(a, {0})->submobjects.empty() && sub(a, {0})->points.size() == 4 && approx(sub(a, {1})->points.back(), Vec3(-2, -1, 0), 1e-4));
        auto b = sub(obj("b"), {1});
        CHECK(b && b->submobjects.size() == 43 && near(sub(b, {0})->stroke_width, 3) && near(sub(b, {0})->points.back().y - sub(b, {0})->points.front().y, 0.04973, 1e-4));
        auto l = obj("l");
        CHECK(l && l->submobjects.size() == 21 && near(sub(l, {0})->stroke_opacity, 0.5) && near(sub(l, {0})->stroke_width, 2));
    }
    {   // get_riemann_rectangles: the base line of a LogBase axis; a graph that is not made by plot
        CHECK(audit_scene("        ax = Axes(x_range=[0,4], y_range=[1,3], y_axis_config={\"scaling\": LogBase(10)})\n"
                          "        g = ax.plot(lambda x: 10**(x/2)*10, x_range=[0.1, 4])\n        r = ax.get_riemann_rectangles(g, [1, 3], dx=0.5)\n"
                          "        bx = Axes(x_range=[-3,3], y_range=[-2,4])\n"
                          "        l = VMobject().set_points_as_corners([bx.c2p(-2,0), bx.c2p(0,2), bx.c2p(2,1)])\n"
                          "        q = bx.get_riemann_rectangles(l, [-1.9, 1.9], 0.5)\n        self.add(ax, g, r, l, q)\n", pr, info));
        auto r = obj("r"), q = obj("q");
        CHECK(r && r->submobjects.size() == 4 && near(sub(r, {0})->get_critical_point(DOWN).y, -6, 1e-4) && near(sub(r, {0})->get_critical_point(UP).y, -1.5, 1e-4));
        CHECK(q && q->submobjects.size() == 8 && near(sub(q, {3})->get_critical_point(UP).y, 0.59983, 1e-3) && near(sub(q, {3})->get_critical_point(LEFT).x, -0.80034, 1e-4));
    }
    {   // plot_implicit_curve: stretched by the unit sizes and shifted (it does not turn with the axes); the scaling of the axes
        // goes into the arguments; curves of one point are kept
        CHECK(audit_scene("        a = Axes(x_range=[-3,3], y_range=[-2,4]).rotate(PI/6)\n        i = a.plot_implicit_curve(lambda x, y: x**2 + y**2 - 1.7)\n"
                          "        b = Axes(x_range=[-3,3], y_range=[-2,4], y_axis_config={\"scaling\": LinearBase(2)})\n"
                          "        j = b.plot_implicit_curve(lambda x, y: x**2 + y**2 - 4)\n"
                          "        c = Axes(x_range=[-3,3], y_range=[-2,4])\n        k = c.plot_implicit_curve(lambda x, y: x**2 + y**2 - 4)\n"
                          "        m = c.plot_implicit_curve(lambda x, y: x**2 + y**2 - 4, use_smoothing=False)\n        self.add(i, j, k, m)\n", pr, info));
        auto i = obj("i"), j = obj("j"), k = obj("k"), m = obj("m");
        CHECK(i && i->points.size() == 2976 && approx(i->get_center(), Vec3(0.5, -0.86603, 0), 1e-4) && near(i->width(), 5.21538, 1e-4) && near(i->height(), 2.60768, 1e-4));
        CHECK(j && j->points.size() == 3152 && approx(j->get_center(), Vec3(0, -1, 0), 1e-4) && near(j->width(), 8.00007, 1e-4) && near(j->height(), 2, 1e-4));
        CHECK(k && m && k->points.size() == 3196 && m->points.size() == 3197);
    }
    {   // get_area: opacity and color win over the keywords, the VMobject keywords are taken, a colour read from the graph
        CHECK(audit_scene(axes + "        a = ax.get_area(g, [0.05, 1.03], fill_opacity=0.9, stroke_color=RED, stroke_width=3)\n"
                                 "        b = ax.get_area(g, [0.05, 1.03], z_index=-1, sheen_factor=0.5, sheen_direction=UP)\n"
                                 "        h = ax.plot(lambda x: x**2 - 1, color=RED)\n        c = ax.get_area(h, [0.05, 1.03], color=h.get_color())\n"
                                 "        self.add(a, b, c)\n", pr, info, 0, &notes));
        for (auto& n : notes) CHECK(n.find("has no parameter") == std::string::npos);
        for (auto& w : info.warnings) std::printf("planes: %s\n", w.c_str());
        CHECK(info.warnings.empty());
        auto a = obj("a"), b = obj("b"), c = obj("c");
        CHECK(a && near(a->fill_opacity, 0.3) && near(a->stroke_opacity, 0.3) && near(a->stroke_width, 3) && rgb(a->stroke_color, 0.345, 0.769, 0.867) && a->points.size() == 172);
        CHECK(b && near(b->z_index, -1) && near(b->sheen_factor, 0.5) && approx(b->sheen_direction, UP) && b->fill_gradient.size() == 2);
        CHECK(c && rgb(c->fill_color, 0.988, 0.384, 0.333) && rgb(c->stroke_color, 0.988, 0.384, 0.333) && c->fill_gradient.empty());
    }
    {   // get_vector takes the keywords of Arrow; dot_config the style keys of Dot; use_vectorized is a parameter
        notes.clear();
        CHECK(audit_scene(axes + "        p = NumberPlane(x_range=[-3,3], y_range=[-2,2], x_length=10)\n"
                                 "        v = p.get_vector((-1, -1), tip_shape=StealthTip, max_tip_length_to_length_ratio=0.1, buff=1)\n"
                                 "        la = ax.get_graph_label(g, Square(), x_val=1, dot=True, dot_config={\"radius\": 0.2, \"color\": RED, \"sheen_factor\": 0.3})\n"
                                 "        w = ax.plot(lambda x: x**2 - 1, use_vectorized=True)\n        z = ax.plot_antiderivative_graph(w, use_vectorized=False)\n"
                                 "        self.add(p, v, la, w, z)\n", pr, info, 0, &notes));
        for (auto& n : notes) { CHECK(n.find("has no parameter") == std::string::npos); if (n.find("has no parameter") != std::string::npos) std::printf("planes: %s\n", n.c_str()); }
        CHECK(info.warnings.empty());
        auto v = obj("v"), la = obj("la");
        CHECK(v && !v->points.empty() && approx(v->points.back(), Vec3(-1.5625, -0.9375, 0), 1e-4) && approx(v->points.front(), ORIGIN, 1e-6));
        CHECK(v && v->submobjects.size() == 1 && v->submobjects[0]->points.size() == 16);
        CHECK(la && !la->submobjects.empty() && near(la->submobjects.back()->sheen_factor, 0.3) && near(la->submobjects.back()->width(), 0.4, 1e-6));
    }
    {   // values read from the scene: keywords in any order, an unpacked i2gc, graph.function, a slope inside a plot, a lambda with
        // a default value, a function by its name, a complex tracker
        notes.clear();
        CHECK(audit_scene(axes + "        d1 = Dot(ax.input_to_graph_point(x=1.2, graph=g))\n        d2 = Dot(ax.c2p(*ax.i2gc(-1.2, g)))\n"
                                 "        d3 = Dot(g.function(-1))\n        d4 = Dot(ax.c2p(1.5, g.underlying_function(1.5)))\n"
                                 "        d5 = Dot(ax.i2gp(graph=g, x=1.2))\n"
                                 "        m = ax.slope_of_tangent(1, g)\n        tl = ax.plot(lambda x: m*x - 2)\n"
                                 "        gs = [ax.plot(lambda x, k=k: k*x**2 - 1) for k in [0.3, 0.6]]\n        sn = ax.plot(np.sin)\n"
                                 "        p = ComplexPlane(x_range=[-3,3], y_range=[-2,2])\n        t = ComplexValueTracker(1 + 1j)\n"
                                 "        d6 = Dot(p.n2p(t.get_value() * 1j))\n"
                                 "        self.add(ax, g, d1, d2, d3, d4, d5, tl, *gs, sn, d6)\n", pr, info, 0, &notes));
        for (auto& w : info.warnings) std::printf("planes: %s\n", w.c_str());
        CHECK(info.warnings.empty());
        auto at = [&](const char* id, double x, double y) { auto m = obj(id); return m && approx(m->get_center(), Vec3(x, y, 0), 1e-4); };
        CHECK(at("d1", 2.4, -0.56) && at("d2", -2.4, -0.56) && at("d3", -2, -1) && at("d4", 3, 0.25) && at("d5", 2.4, -0.56) && at("d6", -1, 1));
        auto tl = obj("tl"), sn = obj("sn");
        CHECK(tl && !tl->points.empty() && approx(tl->points.front(), Vec3(-6, -9, 0), 1e-4) && approx(tl->points.back(), Vec3(6, 3, 0), 1e-4));
        CHECK(sn && sn->points.size() == 240 && approx(sn->points.front(), Vec3(-6, -1.14112, 0), 1e-4));
        int plots = 0;  // the two graphs of the comprehension start at k * 9 - 1
        for (auto& [id, m] : info.objects)
            if (m && m->underlying_function && !m->points.empty() && (near(m->points.front().y, 0.7, 1e-4) || near(m->points.front().y, 3.4, 1e-4))) ++plots;
        CHECK(plots == 2);
    }
    {   // an f-string with a number of the scene is filled in when the text is built (the importer keeps the statement)
        notes.clear();
        CHECK(audit_scene(axes + "        s = ax.slope_of_tangent(1.5, g)\n        t = Text(f\"{s:.4f}\")\n        self.add(ax, g, t)\n", pr, info, 0, &notes));
        for (auto& n : notes) CHECK(n.find("kept as Python") == std::string::npos);
        CHECK(obj("t") && obj("t")->submobjects.size() == 6 && obj("ax") && info.visible.size() == 3);  // "3.0000"
    }
    {   // the parts Manim keeps as attributes: the lines and labels of a secant group, the dot of a graph label, the
        // coordinate labels of a plane. ComplexPlane: direction and buff reach the numbers, the unit i stays after the first
        // imaginary number, and it is the glyph group itself (a SingleStringMathTex), not a MathTex around it
        notes.clear();
        CHECK(audit_scene(axes + "        s = ax.get_secant_slope_group(1.03, g, dx=0.6, dx_label=Square(), dy_label=Circle())\n"
                                 "        s.dx_line.set_color(PINK)\n        s.df_label.set_color(RED)\n        s.secant_line.set_stroke(width=8)\n"
                                 "        l = ax.get_graph_label(g, Square(), x_val=1, dot=True)\n        l.dot.set_color(PINK)\n"
                                 "        p = ComplexPlane(x_range=[-3,3], y_range=[-2,2]).add_coordinates(1, 1j, 2, -2, direction=UR, buff=0.3)\n"
                                 "        p.coordinate_labels[0].set_color(RED)\n"
                                 "        self.add(ax, g, s, l, p)\n        self.play(s.dx_label.animate.set_color(WHITE), run_time=0.5)\n", pr, info, 1, &notes));
        for (auto& n : notes) { CHECK(n.find("kept as Python") == std::string::npos); if (n.find("kept as Python") != std::string::npos) std::printf("planes: %s\n", n.c_str()); }
        for (auto& w : info.warnings) std::printf("planes: %s\n", w.c_str());
        CHECK(info.warnings.empty() && near(info.total, 0.5));
        auto sg = obj("s"), l = obj("l"), p = obj("p");
        CHECK(sg && sg->submobjects.size() == 5 && rgb(sub(sg, {0})->stroke_color, 0.820, 0.278, 0.741) && rgb(sub(sg, {3})->stroke_color, 0.988, 0.384, 0.333));
        CHECK(sg && sg->submobjects.size() == 5 && near(sub(sg, {4})->stroke_width, 8) && rgb(sub(sg, {2})->stroke_color, 1, 1, 1));
        CHECK(l && !l->submobjects.empty() && rgb(l->submobjects.back()->fill_color, 0.820, 0.278, 0.741));
        CHECK(p && p->submobjects.size() == 5 && sub(p, {4})->submobjects.size() == 4);
        if (p && p->submobjects.size() == 5 && sub(p, {4})->submobjects.size() == 4) {
            CHECK(sub(p, {4, 0})->submobjects.size() == 1 && sub(p, {4, 1})->submobjects.size() == 2 && sub(p, {4, 2})->submobjects.size() == 2 &&
                  sub(p, {4, 3})->submobjects.size() == 3);
            CHECK(approx(sub(p, {4, 0})->get_critical_point(DL), Vec3(1.3, 0.3, 0), 1e-4) && approx(sub(p, {4, 3})->get_critical_point(DL), Vec3(-1.7, 0.3, 0), 1e-4));
            CHECK(sub(p, {4, 1, 1})->submobjects.size() == 1 && sub(p, {4, 1, 1, 0})->has_points() && rgb(sub(p, {4, 0, 0})->get_color(), 0.988, 0.384, 0.333));
        }
    }
    {   // the times of a curve are numpy's arange: first + k * (second - first), not first + k * step
        auto f = ParametricFunction("lambda t: [t, 0, 0]", {-3, 3, 0.1});
        CHECK(f->points.size() == 240 && std::abs(f->points[59 * 4].x - 2.9000000000000057) < 1e-15);
    }
}
