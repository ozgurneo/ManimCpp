// Audit against Manim 0.22.1, area "axes": scenes whose numbers were measured in Manim with tools/compare_scene.py.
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
    (void)sub; (void)obj; (void)rgb; (void)notes;
    // the same as audit_scene through the runner (py_run.cpp), which a script that computes goes through
    auto run_scene = [&](const std::string& body) {
        FlatScript flat;
        std::string why;
        pr = Project();
        info = EvalInfo();
        notes.clear();
        if (!run_script("from manim import *\n\nclass A(Scene):\n    def construct(self):\n" + body, "", "", flat, why)) return false;
        for (auto& t : flat.tables) add_baked_table(t.first, t.second);
        if (!Project::from_python(flat.code, pr, &notes)) return false;
        evaluate(pr, 0, &info);
        return true;
    };
    // The last bits of Manim's numbers (they decide dash counts and Riemann colours) are checked where the compiler is known
    // not to fuse a * b + c; elsewhere the same checks run with a tolerance.
#if defined(_MSC_VER) && !defined(__clang__)
    auto bits = [](double a, double b) { return a == b; };
    const bool exact = true;
#else
    auto bits = [](double a, double b) { return near(a, b, 1e-12); };
    const bool exact = false;
#endif
    {   // Axes are built with Manim's operations: the x axis lies at -1.0000000000000009, the y axis ends at 3.000000000000001
        CHECK(audit_scene("        ax = Axes(x_range=[-3,3], y_range=[-2,4])\n        g = ax.plot(lambda x: x**2 - 1)\n"
                          "        l = ax.get_lines_to_point(ax.c2p(2, 3))\n        r = ax.get_riemann_rectangles(g, [-2, 2], 0.5)\n"
                          "        a = ax.get_area(g, [-1, 1.5])\n        b = ax.get_area(g, [2, 2.5])\n"
                          "        d = Dot(ax.c2p(2, 3))\n        self.add(ax, g, l, r, a, b, d)\n", pr, info));
        auto x = sub(obj("ax"), {0}), y = sub(obj("ax"), {1});
        CHECK(x && y && bits(x->points[0].x, -6.0) && bits(x->points[0].y, -1.0000000000000009) && bits(y->points[0].y, -3.000000000000001));
        CHECK(sub(y, {0}) && bits(sub(y, {0})->points[0].y, 3.000000000000001) && bits(sub(y, {0})->points[0].x, 0.0));  // the point of the tip
        CHECK(obj("d") && bits(obj("d")->get_center().y, 2.000000000000001) && near(obj("d")->get_center().x, 4.0, 1e-12));
        if (exact) {
            CHECK(sub(obj("l"), {0}) && sub(obj("l"), {0})->submobjects.size() == 40 && sub(obj("l"), {1})->submobjects.size() == 31);
            CHECK(obj("a") && obj("a")->points.size() == 416 && obj("b") && obj("b")->points.size() == 96);
            // the rectangles that start on a zero of the graph (x = -1 and 1): #5EC3CC and the inverted #823D87
            CHECK(sub(obj("r"), {1}) && rgb(sub(obj("r"), {1})->fill_color, 0.369, 0.765, 0.8) && rgb(sub(obj("r"), {6})->fill_color, 0.51, 0.239, 0.529));
        }
    }
    {   // the ticks stand at numpy's arange values (first + k * (second - first)) and at interpolate(start, end, alpha)
        CHECK(audit_scene("        n = NumberLine(x_range=[0.5, 4.1, 0.3], unit_size=0.7)\n        self.add(n)\n", pr, info));
        auto t = sub(obj("n"), {0});
        CHECK(t && t->submobjects.size() == 13 && bits(obj("n")->points[0].x, -1.2599999999999998));
        CHECK(t && t->submobjects.size() == 13 && bits(t->submobjects[4]->points[0].x, -0.4199999999999996) &&
              bits(t->submobjects[6]->points[0].x, 2.220446049250313e-16) && near(t->submobjects[4]->points[0].y, -0.1, 1e-12));
    }
    {   // a reversed range with a negative step has its ticks from 0 on; stroke_opacity reaches the ticks, not the tip
        CHECK(audit_scene("        n = NumberLine(x_range=[5, -5, -1], length=8)\n"
                          "        m = NumberLine(x_range=[0, 4, 1], unit_size=0.5, stroke_color=BLUE, stroke_opacity=0.5, include_tip=True)\n"
                          "        self.add(n, m)\n", pr, info));
        auto t = sub(obj("n"), {0});
        CHECK(t && t->submobjects.size() == 5 && near(t->submobjects[0]->get_center().x, -3.2, 1e-9) && near(t->submobjects[4]->get_center().x, 0, 1e-9));
        CHECK(sub(obj("m"), {1, 0}) && near(sub(obj("m"), {1, 0})->stroke_opacity, 0.5) && near(sub(obj("m"), {0})->stroke_opacity, 1) && near(obj("m")->stroke_opacity, 0.5));
    }
    {   // decimal_number_config: include_sign, color; without num_decimal_places the numbers have DecimalNumber's 2 places
        CHECK(audit_scene("        k = NumberLine(x_range=[0, 2, 1], length=4, include_numbers=True, decimal_number_config={'include_sign': True, 'color': YELLOW})\n"
                          "        self.add(k)\n", pr, info));
        auto nums = sub(obj("k"), {1});
        CHECK(nums && nums->submobjects.size() == 3 && nums->submobjects[0]->submobjects.size() == 5 && near(nums->submobjects[2]->get_center().x, 2.0, 1e-3));
        auto glyph = nums && !nums->submobjects.empty() ? nums->submobjects[0]->family_with_points() : std::vector<VMobject*>{};
        CHECK(!glyph.empty() && rgb(glyph[0]->fill_color, 0.969, 0.851, 0.435));
    }
    {   // add_labels keeps the order of the dict and sets font_size on a mobject it is given; get_tick, get_number_mobject(s)
        CHECK(audit_scene("        a = NumberLine(x_range=[-3, 3], length=6)\n"
                          "        a.add_labels({2: MathTex('1'), -1: MathTex('2').scale(2), 0: 7})\n"
                          "        t = a.get_tick(1.5, 0.4)\n        g = a.get_number_mobjects(-1, 2, font_size=60, direction=UP)\n"
                          "        h = a.get_number_mobject(1, num_decimal_places=2)\n        self.add(a, t, g, h)\n", pr, info));
        auto labels = sub(obj("a"), {1});
        CHECK(labels && labels->submobjects.size() == 3 && near(labels->submobjects[0]->get_center().x, 2.0, 1e-3) &&
              near(labels->submobjects[1]->get_center().x, -1.0, 1e-3) && near(labels->submobjects[1]->height(), 0.2488, 2e-3));
        CHECK(obj("a") && obj("a")->submobjects.size() == 2);  // the numbers of get_number_mobject(s) are not added to the line
        CHECK(obj("t") && obj("t")->points.size() == 4 && near(obj("t")->points[0].x, 1.5, 1e-9) && near(obj("t")->points[0].y, -0.4, 1e-9));
        CHECK(obj("g") && obj("g")->submobjects.size() == 2 && obj("g")->submobjects[0]->submobjects.size() == 2 &&
              near(obj("g")->submobjects[1]->height(), 0.4147, 3e-3) && near(obj("g")->submobjects[1]->get_critical_point(DOWN).y, 0.25, 1e-6));
        CHECK(obj("h") && obj("h")->submobjects.size() == 4);
    }
    {   // parts through methods: get_axis(i), get_tick_marks()
        CHECK(audit_scene("        ax = Axes(x_range=[-3, 3], y_range=[-2, 2], x_length=6, y_length=4)\n"
                          "        ax.get_axis(0).tip.scale(2)\n        ax.get_axis(1).get_tick_marks().set_color(GREEN)\n        self.add(ax)\n", pr, info, 0, &notes));
        CHECK(notes.empty());
        CHECK(sub(obj("ax"), {0, 0}) && near(sub(obj("ax"), {0, 0})->width(), 0.7, 1e-9));
        CHECK(sub(obj("ax"), {1, 1, 0}) && rgb(sub(obj("ax"), {1, 1, 0})->stroke_color, 0.514, 0.757, 0.404));
    }
    {   // _decimal_places_from_step counts the decimals of Python's str(step)
        CHECK(mc::decimal_places_from_step(PI / 2) == 16 && mc::decimal_places_from_step(0.125) == 3 && mc::decimal_places_from_step(0.1) == 1);
        CHECK(mc::decimal_places_from_step(1.0 / 3) == 16 && mc::decimal_places_from_step(2.5e-5) == 5 && mc::decimal_places_from_step(1e-5) == 0);
        CHECK(mc::decimal_places_from_step(2) == 0 && mc::decimal_places_from_step(1234.5) == 1);
    }
    {   // get_unit_vector keeps the unit_size the line was made with; ranges as numbers_to_include; attributes of lines and axes
        CHECK(audit_scene("        n = NumberLine(x_range=[0, 5], unit_size=1.5)\n        b = n.copy().scale(0.5)\n"
                          "        v = Line(ORIGIN, b.get_unit_vector())\n"
                          "        k = NumberLine(x_range=[0, 4], length=2, numbers_to_include=range(1, 4))\n"
                          "        ax = Axes(x_range=[0, 6, 2], y_range=[0, 20, 5], x_length=5, y_length=4, tips=False, x_axis_config={\"numbers_to_include\": np.arange(0, 7, 2)})\n"
                          "        m = NumberLine(x_range=[-2, 6, 2], length=5)\n"
                          "        d = Dot([ax.x_range[1] + ax.y_range[0] * 10 + ax.x_length * 100, m.x_min + m.x_max * 10 + m.x_step * 100 + m.unit_size * 1000, m.tick_size + m.font_size + ax.x_axis.x_max])\n"
                          "        self.add(n, b, v, k, ax, m, d)\n", pr, info));
        CHECK(obj("v") && near(obj("v")->points.back().x, 1.5, 1e-9));
        CHECK(sub(obj("k"), {1}) && sub(obj("k"), {1})->submobjects.size() == 3);
        CHECK(sub(obj("ax"), {0, 1}) && sub(obj("ax"), {0, 1})->submobjects.size() == 3);  // 2, 4, 6 (0 is excluded)
        CHECK(obj("d") && near(obj("d")->get_center().x, 6 + 0 + 500, 1e-6) && near(obj("d")->get_center().y, -2 + 60 + 200 + 625, 1e-6) && near(obj("d")->get_center().z, 0.1 + 36 + 6, 1e-6));
    }
    {   // the parts of a copy of a line (m.numbers[3]) are parts too; np.where of one number in a plotted function
        CHECK(audit_scene("        n = NumberLine(x_range=[-3, 3], length=6, include_ticks=True)\n        m = n.copy().shift(UP * 2)\n"
                          "        m.ticks[3].set_color(YELLOW)\n        ax = Axes(x_range=[-3, 3], y_range=[-2, 2], x_length=6, y_length=4)\n"
                          "        q = ax.plot(lambda x: np.where(x > 0, 1, -1), x_range=[-2, 2, 0.5], use_smoothing=False)\n"
                          "        self.add(n, m, ax, q)\n", pr, info, 0, &notes));
        CHECK(notes.empty() && info.warnings.empty());
        CHECK(sub(obj("m"), {0, 3}) && rgb(sub(obj("m"), {0, 3})->stroke_color, 0.969, 0.851, 0.435) && rgb(sub(obj("n"), {0, 3})->stroke_color, 1, 1, 1));
        CHECK(obj("q") && !obj("q")->points.empty() && near(obj("q")->points.front().y, -1, 1e-9) && near(obj("q")->points.back().y, 1, 1e-9));
    }
    {   // c2p with lists: a list of points gives their points, lists of coordinates give points.T (rows of x, y and z)
        CHECK(audit_scene("        ax = Axes(x_range=[-3, 3], y_range=[-2, 2], x_length=6, y_length=4)\n"
                          "        a = Dot(ax.c2p([[0, 1], [1, 1], [-2, -1]])[2])\n        b = Dot(ax.coords_to_point([[2, -1]]))\n"
                          "        c = Dot(ax.c2p([1, 2, -1], [1, -1, 0.5])[1])\n        l = Line(LEFT, RIGHT * 2)\n        s = l.get_start()\n"
                          "        d = Dot(s + l.get_end())\n        self.add(ax, a, b, c, d)\n", pr, info, 0, &notes));
        CHECK(notes.empty() && info.warnings.empty());  // s = l.get_start() is not a misspelt method
        CHECK(obj("a") && near(obj("a")->get_center().x, -2, 1e-9) && near(obj("a")->get_center().y, -1, 1e-9));
        CHECK(obj("b") && near(obj("b")->get_center().x, 2, 1e-9) && near(obj("b")->get_center().y, -1, 1e-9));
        CHECK(obj("c") && near(obj("c")->get_center().x, 1, 1e-9) && near(obj("c")->get_center().y, -1, 1e-9) && near(obj("c")->get_center().z, 0.5, 1e-9));
        CHECK(obj("d") && near(obj("d")->get_center().x, 1, 1e-9));
    }
    {   // the ellipsis of a DecimalNumber is one entry with its three dots
        CHECK(audit_scene("        d = DecimalNumber(2, show_ellipsis=True)\n        self.add(d)\n", pr, info));
        CHECK(obj("d") && obj("d")->submobjects.size() == 5 && obj("d")->submobjects[4]->submobjects.size() == 3);
    }
    {   // the keywords add_numbers passes on to DecimalNumber; get_angle, get_vector, get_projection and the ticks of a line as values
        CHECK(run_scene("        n = NumberLine(x_range=[-3, 3], length=6)\n        n.add_numbers([1, 2], direction=UP, buff=0.5, color=RED, include_sign=True, fill_opacity=0.5)\n"
                          "        d = Dot(n.get_projection([1, 2, 0]))\n        e = Dot([n.get_angle() + 1, n.get_slope(), 0])\n        f = Dot(n.get_vector() / 2)\n"
                          "        g = Dot(n.ticks[1].get_center())\n        h = VGroup(*[Dot([x, 1, 0]) for x in n.get_tick_range()])\n"
                          "        self.add(n, d, e, f, g, h)\n"));
        CHECK(notes.empty() && info.warnings.empty());
        auto one = sub(obj("number_line_1"), {1, 0});
        CHECK(one && one->submobjects.size() == 2 && near(one->get_critical_point(DOWN).y, 0.5, 1e-6));  // "+1"
        auto glyph = one ? one->family_with_points() : std::vector<VMobject*>{};
        CHECK(!glyph.empty() && rgb(glyph[0]->fill_color, 0.988, 0.384, 0.333) && near(glyph[0]->fill_opacity, 0.5, 1e-9));
        CHECK(obj("dot_1") && near(obj("dot_1")->get_center().x, 1, 1e-9) && near(obj("dot_1")->get_center().y, 0, 1e-9) && near(obj("dot_2")->get_center().x, 1, 1e-9));
        CHECK(obj("dot_3") && near(obj("dot_3")->get_center().x, 3, 1e-9) && near(obj("dot_4")->get_center().x, -2, 1e-9) && obj("vgroup_1") && obj("vgroup_1")->submobjects.size() == 7);
    }
    {   // label_constructor and mob_class: the digits are Text, set_value keeps the class
        CHECK(run_scene("        n = NumberLine(x_range=[0, 2], length=6, include_numbers=True, label_constructor=Text)\n"
                          "        d = DecimalNumber(4.5, mob_class=Text)\n        d.set_value(12)\n        self.add(n, d)\n"));
        CHECK(notes.empty() && info.warnings.empty());
        CHECK(sub(obj("number_line_1"), {1, 0, 0}) && sub(obj("number_line_1"), {1, 0, 0})->type_name == "Text");
        CHECK(obj("decimal_number_1") && obj("decimal_number_1")->submobjects.size() == 5 && obj("decimal_number_1")->submobjects[4]->type_name == "Text");
    }
    {   // add_labels: dict of pairs, a string with a bracket is a string; ax.coordinate_labels
        CHECK(run_scene("        ax = Axes(x_range=[-3, 3], y_range=[-2, 2], x_length=6, y_length=4)\n"
                          "        ax.add_coordinates(dict([(1, MathTex('1')), (2, MathTex('2'))]), [1])\n        ax.coordinate_labels.set_color(RED)\n"
                          "        ax.coordinate_labels[0][1].set_color(GREEN)\n        ax.y_axis.add_labels({1: \"f(x)\", 2: \"b)\"}, label_constructor=Text)\n"
                          "        self.add(ax)\n"));
        CHECK(notes.empty() && info.warnings.empty());
        auto xl = sub(obj("axes_1"), {0, 2}), yl = sub(obj("axes_1"), {1, 3});
        CHECK(xl && xl->submobjects.size() == 2 && near(xl->submobjects[1]->get_center().x, 2, 1e-3));
        auto a = xl ? xl->submobjects[0]->family_with_points() : std::vector<VMobject*>{}, b = xl ? xl->submobjects[1]->family_with_points() : std::vector<VMobject*>{};
        CHECK(!a.empty() && rgb(a[0]->fill_color, 0.988, 0.384, 0.333) && !b.empty() && rgb(b[0]->fill_color, 0.514, 0.757, 0.404));
        CHECK(yl && yl->submobjects.size() == 2 && yl->submobjects[0]->type_name == "Text" && yl->submobjects[0]->submobjects.size() == 4);
    }
    {   // the rectangle of include_background_rectangle gets the style of the number (init_colors runs after it was added)
        CHECK(audit_scene("        d = DecimalNumber(1.25, include_background_rectangle=True)\n        n = NumberLine(x_range=[0, 2], length=6, include_numbers=True, "
                          "decimal_number_config={\"num_decimal_places\": 0, \"include_background_rectangle\": True})\n        self.add(d, n)\n", pr, info));
        CHECK(sub(obj("d"), {0}) && rgb(sub(obj("d"), {0})->fill_color, 1, 1, 1) && near(sub(obj("d"), {0})->fill_opacity, 1) && near(sub(obj("d"), {0})->stroke_width, 0));
        CHECK(sub(obj("n"), {1, 0}) && sub(obj("n"), {1, 0})->submobjects.size() == 2);
    }
    {   // discontinuities and dt of the parametric and polar plots; t_range as an array of three numbers; the keywords of plot_line_graph
        CHECK(run_scene("        ax = Axes(x_range=[-3, 3], y_range=[-2, 2], x_length=6, y_length=4)\n"
                          "        a = ax.plot_parametric_curve(lambda t: [t, 1 / t], t_range=[-2, 2, 0.1], discontinuities=[0], dt=0.3)\n"
                          "        d = ax.plot_polar_graph(lambda th: 1, [0, PI], discontinuities=[1], dt=0.2)\n"
                          "        q = ParametricFunction(lambda u: np.array([np.cos(u), np.sin(u), u * 0.05]), t_range=np.array([-3 * TAU, 5 * TAU, 0.01]))\n"
                          "        l = ax.plot_line_graph([0, 1, 2], [0, 1, 0], stroke_opacity=0.5, fill_color=BLUE, fill_opacity=0.8, vertex_dot_style={\"stroke_opacity\": 0.5, \"z_index\": 4})\n"
                          "        x, y = ax.p2c([1, 1.5, 0])\n        r, th = ax.point_to_polar([1, 1, 0])\n        e = Dot(ax.c2p(y, x))\n        f = Dot(ax.c2p(r, th))\n"
                          "        self.add(ax, a, d, q, l, e, f)\n"));
        CHECK(info.warnings.empty());
        CHECK(obj("plot_parametric_curve_1") && obj("plot_parametric_curve_1")->points.size() == 136 && obj("plot_polar_graph_1") && obj("plot_polar_graph_1")->points.size() == 1100 && obj("parametric_function_1") && obj("parametric_function_1")->points.size() == 20108);
        CHECK(sub(obj("plot_line_graph_1"), {0}) && near(sub(obj("plot_line_graph_1"), {0})->stroke_opacity, 0.5) && near(sub(obj("plot_line_graph_1"), {0})->fill_opacity, 0.8) && near(sub(obj("plot_line_graph_1"), {1, 0})->stroke_opacity, 0.5));
        CHECK(obj("dot_1") && near(obj("dot_1")->get_center().x, 1.5, 1e-9) && near(obj("dot_1")->get_center().y, 1, 1e-9));
        CHECK(obj("dot_2") && near(obj("dot_2")->get_center().x, std::sqrt(2.0), 1e-9) && near(obj("dot_2")->get_center().y, PI / 4, 1e-9));
    }
    {   // a step that is a float has a decimal place (str(1.0)), an int has none; the array [0, 3, 0.5] holds floats, [0, 3, 1] ints
        CHECK(audit_scene("        a = NumberLine(x_range=[0, 3, 1.0])\n        b = NumberLine(x_range=[0, 3, 1])\n        c = NumberLine(x_range=np.array([0.0, 3, 1]))\n"
                          "        d = NumberLine(x_range=np.array([0, 3, 1]))\n        e = Axes(x_range=[0, 3.0], y_range=(0, 6, 4 / 2))\n        self.add(a, b, c, d, e)\n", pr, info));
        auto places = [&](const MobPtr& m) { return m && m->attrs.count("nl_ndp") ? m->attrs["nl_ndp"] : -9.0; };
        CHECK(places(obj("a")) == 1 && places(obj("b")) == 0 && places(obj("c")) == 1 && places(obj("d")) == 0);
        CHECK(places(sub(obj("e"), {0})) == 0 && places(sub(obj("e"), {1})) == 1);
    }
    {   // the runner writes numbers with every digit: with ten of them PI / 4 * 4 lay past PI and the last tick and number appeared at the tip
        CHECK(run_scene("        k = np.array([1, 2, 3]).sum() / 6\n        n = NumberLine(x_range=[0, PI, PI / 4], length=6 * k)\n        ax = Axes(x_range=[0, PI, PI / 4], y_range=[-1, 1])\n"
                        "        g = ax.plot(lambda x: k * np.cos(x), x_range=[0, PI, PI / 5])\n        self.add(n, ax, g)\n"));
        CHECK(sub(obj("number_line_1"), {0}) && sub(obj("number_line_1"), {0})->submobjects.size() == 5 && sub(obj("axes_1"), {0, 1})->submobjects.size() == 3);
        CHECK(obj("plot_1") && obj("plot_1")->points.size() == 20 && bits(obj("number_line_1")->attrs["x_max"], PI));
    }
    {   // functions the small evaluator does not have: chained comparison, np.piecewise, a sum over k, a lambda in a lambda
        CHECK(audit_scene("        ax = Axes(x_range=[-3, 3], y_range=[-2, 2], x_length=6, y_length=4)\n"
                          "        a = ax.plot(lambda x: 1 if -1 < x < 1 else 0, x_range=[-3, 3, 0.5], use_smoothing=False)\n"
                          "        b = ax.plot(lambda x: np.piecewise(x, [x < 0, x >= 0], [-1, lambda t: t / 2]), x_range=[-2, 2])\n"
                          "        c = ax.plot(lambda x: sum(np.sin(k * x) / k for k in range(1, 4)), x_range=[0, 1])\n"
                          "        d = ax.plot(lambda x: (lambda y: y ** 2)(x) / 5 + np.interp(x, [0, 1], [0, 1]) + math.factorial(3), x_range=[0, 2])\n"
                          "        e = ax.plot(lambda x: nothing(x))\n        self.add(ax, a, b, c, d)\n", pr, info));
        CHECK(obj("a") && near(obj("a")->points.front().y, 0, 1e-12) && near(obj("a")->get_critical_point(UP).y, 1, 1e-12));
        CHECK(obj("b") && near(obj("b")->points.front().y, -1, 1e-12) && near(obj("b")->points.back().y, 1, 1e-12));
        CHECK(obj("c") && near(obj("c")->points.back().y, std::sin(1.0) + std::sin(2.0) / 2 + std::sin(3.0) / 3, 1e-9));
        CHECK(obj("d") && near(obj("d")->points.back().y, 7.8, 1e-9) && !(obj("e") && obj("e")->points.size()));
    }
    {   // a function of the script with if, for and names assigned again is written as one expression; its default values; np.poly1d
        CHECK(run_scene("        ax = Axes(x_range=[-3, 3], y_range=[-2, 2], x_length=6, y_length=4)\n        amps = [1, 0.5, 0.25]\n"
                        "        def f(x, n=3):\n            y, z = 0, 1\n            for k, a in enumerate(amps):\n                if k % 2 == 0:\n                    y += a * np.sin((k + 1) * x)\n"
                        "                else:\n                    y -= a\n                    z = z * 0.5\n            if y > n:\n                return n\n            y = y * z\n            return y\n"
                        "        def g(x):\n            if x < -1:\n                return -1\n            elif x < 1:\n                return x\n            return 1\n"
                        "        self.add(ax, ax.plot(f, x_range=[0, 1]), ax.plot(g), ax.plot(np.poly1d([1, 0, -2]), x_range=[0, 1]), ax.plot(lambda x: f(x, 0.1), x_range=[0, 1]))\n"
                        "        self.add(*[ax.plot(lambda x, i=i: i * x, x_range=[0, 1]) for i in range(3)])\n"));
        auto end = [&](const char* id) { return obj(id) && !obj(id)->points.empty() ? obj(id)->points.back().y : -99.0; };
        CHECK(near(end("plot_1"), (std::sin(1.0) - 0.5 + 0.25 * std::sin(3.0)) / 2, 1e-9) && near(end("plot_2"), 1, 1e-12) && near(obj("plot_2")->points.front().y, -1, 1e-12));
        CHECK(near(end("plot_3"), -1, 1e-12) && near(end("plot_4"), 0.1, 1e-12) && near(end("plot_7"), 2, 1e-12));
    }
    {   // ThreeDAxes: set_sheen() of an axis gives its numbers the axis' colour; in a plain Scene its gradient runs along the whole axis
        CHECK(audit_scene("        d = ThreeDAxes(axis_config={\"color\": RED, \"include_numbers\": True}, z_range=[-2, 2])\n        self.add(d)\n", pr, info));
        auto numbers = sub(obj("d"), {0, 2});
        auto glyph = numbers ? numbers->family_with_points() : std::vector<VMobject*>{};
        CHECK(!glyph.empty() && rgb(glyph[0]->fill_color, 0.988, 0.384, 0.333) && near(glyph[0]->sheen_factor, 0.2) && near(glyph[0]->fill_opacity, 1));
        CameraConfig cam;
        Frame frame(854, 480);
        render_mobjects(frame, {obj("d")}, cam);
        const unsigned char* px = frame.data() + frame.stride() * 240 + 4 * (427 + 300);  // in the tip of the x axis: red without the lighter end
        CHECK(std::abs(px[2] - 252) < 6 && std::abs(px[1] - 98) < 8);
    }
    {   // a helper with default values, called by name (read by the importer, without the runner); labels from a comprehension
        CHECK(audit_scene("        ax = Axes(x_range=[0, 4], y_range=[0, 4], x_length=4, y_length=4)\n        def gauss(x, mu=2, s=0.5):\n            return 3 * np.exp(-((x - mu) / s) ** 2 / 2)\n"
                          "        g = ax.plot(gauss, x_range=[0, 2])\n        h = ax.plot(lambda x: gauss(x, mu=1), x_range=[0, 1])\n        k = ax.plot(lambda t: gauss(t, 1, s=1) / 2, x_range=[0, 1])\n"
                          "        ax.x_axis.add_labels({i + 1: Text(s) for i, s in enumerate(\"abc\")})\n        self.add(ax, g, h, k)\n", pr, info, 0, &notes));
        CHECK(notes.empty() && info.warnings.empty() && obj("ax"));
        double y0 = sub(obj("ax"), {0}) ? sub(obj("ax"), {0})->points.front().y : 0;
        CHECK(obj("g") && near(obj("g")->points.back().y - y0, 3, 1e-9) && near(obj("g")->points.size(), 80));
        CHECK(obj("h") && near(obj("h")->points.back().y - y0, 3, 1e-9) && near(obj("k")->points.back().y - y0, 1.5, 1e-9));
        CHECK(sub(obj("ax"), {0, 2}) && sub(obj("ax"), {0, 2})->submobjects.size() == 3);
    }
    {   // functions with while, a list they fill, try, and one that calls itself: written out and run by exec() at every x
        CHECK(run_scene("        ax = Axes(x_range=[0, 4], y_range=[0, 4], x_length=4, y_length=4)\n        def w(x):\n            out = []\n            for k in range(3):\n"
                        "                out.append(np.sin(k * x))\n            return sum(out) + 1\n        def fold(x):\n            while x > 1:\n                x -= 1\n            return x\n"
                        "        def fib(n):\n            if n < 2:\n                return n\n            return fib(n - 1) + fib(n - 2)\n"
                        "        self.add(ax, ax.plot(w, x_range=[0, 1]), ax.plot(fold, x_range=[0, 3.5]), ax.plot(lambda x: fib(int(x)), x_range=[0, 4]))\n"));
        double y0 = sub(obj("axes_1"), {0}) ? sub(obj("axes_1"), {0})->points.front().y : 0;
        auto end = [&](const char* id) { return obj(id) && !obj(id)->points.empty() ? obj(id)->points.back().y - y0 : -99.0; };
        CHECK(near(end("plot_1"), 1 + std::sin(1.0) + std::sin(2.0), 1e-9) && near(end("plot_2"), 0.5, 1e-9) && near(end("plot_3"), 3, 1e-9));
    }
    {   // a list repeated or joined is that list ([0] * 3 was read as the number list [0]); graph.points
        CHECK(audit_scene("        ax = Axes(x_range=[0, 5], y_range=[0, 5], x_length=5, y_length=5)\n        a = ax.plot_line_graph([0, 1, 2, 3], [1] * 2 + [2, 3], z_values=[0] * 4)\n"
                          "        g = ax.plot(lambda x: x, x_range=[0, 4, 1])\n        d = Dot(g.points[-1])\n        e = Dot([len(g.points), 0, 0])\n"
                          "        self.add(ax, a, g, d, e)\n", pr, info, 0, &notes));
        CHECK(notes.empty() && info.warnings.empty());
        CHECK(sub(obj("a"), {1}) && sub(obj("a"), {1})->submobjects.size() == 4 && obj("g") && obj("d") && near(obj("d")->get_center().x, obj("g")->points.back().x, 1e-9));
        CHECK(obj("e") && near(obj("e")->get_center().x, 16, 1e-9));
    }
    {   // methods and objects of the script's own classes, functools.partial and np.vectorize as the plotted function
        CHECK(run_scene("        import functools\n        class P:\n            def __init__(self, a):\n                self.a = a\n            def __call__(self, x):\n                return self.a * x\n"
                        "            def sq(self, x):\n                return self.a * x ** 2\n        p = P(0.5)\n        ax = Axes(x_range=[0, 4], y_range=[0, 4], x_length=4, y_length=4)\n"
                        "        self.add(ax, ax.plot(p.sq, x_range=[0, 2]), ax.plot(lambda x: p(x) + p.a, x_range=[0, 2]), ax.plot(functools.partial(lambda a, x: a + x, 2), x_range=[0, 1]))\n"
                        "        self.add(ax.plot(np.vectorize(lambda x: 1 if x < 2 else 3), x_range=[0, 4]))\n"));
        double y0 = sub(obj("axes_1"), {0}) ? sub(obj("axes_1"), {0})->points.front().y : 0;
        auto end = [&](const char* id) { return obj(id) && !obj(id)->points.empty() ? obj(id)->points.back().y - y0 : -99.0; };
        CHECK(near(end("plot_1"), 2, 1e-9) && near(end("plot_2"), 1.5, 1e-9) && near(end("plot_3"), 3, 1e-9) && near(end("plot_4"), 3, 1e-9));
    }
    {   // fill_color of a NumberLine: its ticks match the style, the tip takes its colour; n.length
        CHECK(audit_scene("        n = NumberLine(x_range=[0, 3], length=4, fill_color=RED, fill_opacity=0.5, include_tip=True)\n        d = Dot([n.length, 0, 0])\n        self.add(n, d)\n", pr, info));
        CHECK(sub(obj("n"), {0}) && rgb(sub(obj("n"), {0})->fill_color, 0.988, 0.384, 0.333) && near(sub(obj("n"), {0})->fill_opacity, 1) && rgb(sub(obj("n"), {0})->stroke_color, 1, 1, 1));
        CHECK(sub(obj("n"), {1, 0}) && rgb(sub(obj("n"), {1, 0})->fill_color, 0.988, 0.384, 0.333) && near(sub(obj("n"), {1, 0})->fill_opacity, 0.5));
        CHECK(obj("d") && near(obj("d")->get_center().x, 4, 1e-9));
    }
    {   // the same fill given in axis_config; a tip added later does not change the ticks (include_tip of the constructor does)
        CHECK(audit_scene("        ax = Axes(x_range=[-3, 3], y_range=[-2, 2], axis_config={\"fill_color\": RED, \"fill_opacity\": 0.4})\n        k = NumberLine(x_range=[0, 10])\n        k.add_tip()\n        k.add_ticks()\n        self.add(ax, k)\n", pr, info));
        CHECK(sub(obj("ax"), {0}) && rgb(sub(obj("ax"), {0})->fill_color, 0.988, 0.384, 0.333) && near(sub(obj("ax"), {0})->fill_opacity, 0.4));
        CHECK(sub(obj("ax"), {0, 0}) && rgb(sub(obj("ax"), {0, 0})->fill_color, 0.988, 0.384, 0.333) && near(sub(obj("ax"), {0, 0})->fill_opacity, 1));
        CHECK(sub(obj("ax"), {1, 1, 0}) && near(sub(obj("ax"), {1, 1, 0})->fill_opacity, 0.4));
        CHECK(sub(obj("k"), {2}) && sub(obj("k"), {2})->submobjects.size() == 11);
        // ax.x_range has the step it was not given
        run_scene("        ax = Axes(x_range=[-3, 3], y_range=[-2, 2], x_length=6, y_length=4)\n        a, b, c = ax.x_range\n        d = {i: Dot(ax.c2p(a + i * c, b - 2)) for i in range(2)}\n        r = Square(side_length=ax.x_axis.unit_size * 2 + ax.y_length)\n        self.add(ax, r, *d.values())\n");
        CHECK(obj("dot_2") && near(obj("dot_2")->get_center().x, -2, 1e-9) && near(obj("dot_2")->get_center().y, 1, 1e-9));
        CHECK(obj("square_1") && near(obj("square_1")->width(), 6, 1e-9));
    }
    {   // a function and a constant written below the scene class are known to construct()
        CHECK(audit_scene("        p = NumberPlane(x_range=(-4, 4), y_range=(-3, 3), x_length=wide(4), y_length=5)\n        s = Square(SIDE)\n        self.add(p, s)\n\ndef wide(n):\n    return n * 2.5\n\nSIDE = 1.5\n", pr, info));
        CHECK(sub(obj("p"), {2}) && near(sub(obj("p"), {2})->width(), 10, 1e-9));
        CHECK(obj("s") && near(obj("s")->width(), 1.5, 1e-9));
    }
    {   // a.become(b.copy().scale(0.5)): b is defined after a, and the same after .animate
        CHECK(audit_scene("        a = Square()\n        b = Circle(color=BLUE).shift(RIGHT)\n        self.add(a)\n        a.become(b.copy().scale(0.5))\n", pr, info));
        CHECK(obj("a") && near(obj("a")->width(), 1, 1e-6) && near(obj("a")->get_center().x, 1, 1e-6));
        CHECK(audit_scene("        a = Square()\n        b = Circle(color=BLUE).shift(RIGHT)\n        self.add(a)\n        self.play(a.animate.become(b.copy().scale(0.5)), run_time=0.5)\n        self.wait()\n", pr, info, 1.0));
        CHECK(obj("a") && near(obj("a")->width(), 1, 1e-6) && near(obj("a")->get_center().x, 1, 1e-6));
    }
    {   // p2n is interpolate(x_min, x_max, t) = (1 - t) * x_min + t * x_max: the point at x = 1 lies past 1 by one bit and get_area leaves it out or not
        CHECK(audit_scene("        ax = Axes(x_range=[0, 10, 2], y_range=[-1, 1, 0.5], x_length=9)\n        g = ax.plot(lambda x: np.exp(-x / 4) * np.cos(2 * x))\n        a = ax.get_area(g, bounded_graph=ax.plot(lambda x: -np.exp(-x / 4)), x_range=(1, 7))\n        self.add(ax, g, a)\n", pr, info));
        // (which bit it is depends on the system's exp and cos too: Manim itself has 984 points on macOS, 992 on Windows)
        const size_t count = obj("a") ? obj("a")->points.size() : 0;
#if defined(_WIN32)
        CHECK(count == 992);
#elif defined(__APPLE__)
        CHECK(count == 984);
#else
        // Linux: not compared with Manim, and it depends on the C library. Each point on an edge is 4 points of the outline
        CHECK(count >= 984 && count <= 992 && count % 4 == 0);
        if (count < 984 || count > 992) std::printf("FAIL get_area has %zu points\n", count);
#endif
    }
    {   // a range() as a parameter is written out as its numbers
        run_scene("        ax = Axes(x_range=[-1, 7], y_range=[-1, 4], x_axis_config={\"numbers_to_exclude\": range(1, 7, 2), \"numbers_with_elongated_ticks\": range(2, 4)})\n        for k, v in enumerate({\"a\": 1, \"b\": 2}.values()):\n            self.add(Dot(ax.c2p(k, v)))\n        self.add(ax)\n");
        CHECK(sub(obj("axes_1"), {0, 1, 2}) && near(sub(obj("axes_1"), {0, 1, 2})->height(), 0.4, 1e-9) && near(sub(obj("axes_1"), {0, 1, 1})->height(), 0.2, 1e-9));
        CHECK(obj("dot_2") != nullptr);
    }
    {   // functions in a tuple reach the plot in brackets
        CHECK(near(Lambda("(lambda x: x ** 2 / 3)").number(3), 3, 1e-12) && near(Lambda("((lambda x: (x + 1)))").number(3), 4, 1e-12));
        CHECK(audit_scene("        ax = Axes(x_range=[0, 5], y_range=[0, 5])\n        self.add(ax)\n        for f in (math.sqrt, lambda x: x, lambda x: x ** 2 / 3):\n            g = ax.plot(f)\n            self.add(g)\n", pr, info));
        CHECK(info.warnings.empty());
    }
}
