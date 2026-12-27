// Audit against Manim 0.22.1, area "utils": scenes whose numbers were measured in Manim with tools/compare_scene.py.
// Included into main() of test_core.cpp; use audit_scene(body, pr, info, t, &notes) and CHECK.
{
    mc::Project pr;
    mc::EvalInfo info;
    std::vector<std::string> notes;
    auto mob = [&](const std::string& id) -> mc::VMobject& { static mc::VMobject none; auto it = info.objects.find(id); return it != info.objects.end() && it->second ? *it->second : none; };
    auto rgb = [](const mc::Color& c, double r, double g, double b) { return near(c.r, r, 2.5e-3) && near(c.g, g, 2.5e-3) && near(c.b, b, 2.5e-3); };

    // utils/color/core.py: ManimColor's constructors (a tuple that is not all floats is 0..255, also the one colorsys returns for a whole v),
    // class methods, methods, operators (a number on the left is `self op other`), HSV (darker / lighter / invert work on h s v),
    // color_gradient, average_color, get_shaded_rgb, the palettes. Once as statements (the importer) and once in a loop (the runner).
    {
        struct Case { const char* name; const char* expr; double r, g, b; };
        const Case cases[] = {
            {"a", "ManimColor(\"#abc\")", 0.66667, 0.73333, 0.8},
            {"b", "ManimColor((255, 128, 0))", 1, 0.50196, 0},
            {"c", "ManimColor((1.0, 1, 0))", 0.00392, 0.00392, 0},
            {"d", "ManimColor.from_hsv((0.3, 0.8, 0.9))", 0.324, 0.9, 0.18},
            {"e", "ManimColor.from_hsv((0.2, 1, 1))", 0.00314, 0.00392, 0},
            {"f", "ManimColor.from_hsl((0.6, 0.7, 0.4))", 0.12, 0.344, 0.68},
            {"g", "BLUE.darker()", 0.27608, 0.6149, 0.69333},
            {"h", "RED.lighter(0.7)", 0.99647, 0.81529, 0.8},
            {"i", "YELLOW.interpolate(PURPLE, 0.25)", 0.87745, 0.75, 0.4951},
            {"j", "GRAY.contrasting(0.2)", 0, 0, 0},
            {"k", "(BLUE + RED) / 2", 0.66667, 0.57647, 0.6},
            {"m", "BLUE & RED", 0.3451, 0.25098, 0.33333},
            {"n", "~PURPLE", 0.39608, 0.55294, 0.32549},
            {"o", "YELLOW % 0.4", 0.16863, 0.05098, 0.03529},
            {"p", "HSV((0.6, 0.8, 0.9))", 0.18, 0.468, 0.9},
            {"q", "HSV((0.6, 0.8, 0.9)).darker()", 0.2592, 0.72, 0.6647},
            {"r", "HSV((0.6, 0.8, 0.9)).lighter(0.5)", 0.646, 0.95, 0.57},
            {"s", "HSV((0.6, 0.8, 0.9)).invert()", 0.08, 0.1, 0.088},
            {"u", "color_gradient([RED, GREEN, BLUE], 7)[4]", 0.45752, 0.76078, 0.55817},
            {"v", "average_color(RED, GREEN, BLUE)", 0.61569, 0.6366, 0.53464},
            {"x", "XKCD.MANGO", 1, 0.65098, 0.16863},
            {"y", "ManimColor(int(GOLD_E))", 0.78039, 0.55294, 0.27451},
            {"z", "ManimColor.from_hsl(BLUE.to_hsl())", 0.3451, 0.76863, 0.86667},
            {"ab", "RED.contrasting(0.5, light=BLUE, dark=GREEN)", 0.51373, 0.75686, 0.40392},
            {"ac", "2 ** GOLD", 0.88581, 0.45496, 0.13879},
            {"ad", "ManimColor.parse(\"teal\")", 0.36078, 0.81569, 0.70196},
            {"ae", "interpolate_color(RED, HSV((0.6, 0.8, 0.9)), 0.5)", 0.79412, 0.59216, 0.61667},
            {"w", "ManimColor(get_shaded_rgb(color_to_rgb(BLUE), ORIGIN, UP, UP * 5 + RIGHT))", 0.81653, 1, 1},
        };
        std::string direct, loop = "        cols = [";
        for (auto& c : cases) {
            direct += std::string("        ") + c.name + " = Square(color=" + c.expr + ")\n";
            loop += std::string(c.expr) + ", ";
        }
        direct += "        self.add(";
        for (auto& c : cases) direct += std::string(c.name) + ", ";
        direct += ")\n";
        loop += "]\n        g = VGroup()\n        for k, c in enumerate(cols):\n            g.add(Square(color=c).shift(RIGHT * k * 0.1))\n        self.add(g)\n";
        CHECK(audit_scene(direct, pr, info, 0, &notes));
        CHECK(notes.empty());
        for (auto& c : cases) { bool ok = rgb(mob(c.name).stroke_color, c.r, c.g, c.b); if (!ok) std::printf("colour %s = %s\n", c.name, c.expr); CHECK(ok); }
        CHECK(audit_scene(loop, pr, info, 0, &notes));
        CHECK(notes.empty() && mob("g").submobjects.size() == sizeof cases / sizeof cases[0]);
        if (mob("g").submobjects.size() == sizeof cases / sizeof cases[0])
            for (size_t k = 0; k < mob("g").submobjects.size(); ++k) { bool ok = rgb(mob("g").submobjects[k]->stroke_color, cases[k].r, cases[k].g, cases[k].b); if (!ok) std::printf("colour in the loop: %s\n", cases[k].expr); CHECK(ok); }
    }
    // variables keep every digit and an HSV stays one (its setters too); numbers and arrays that come from a colour
    CHECK(audit_scene("        a = BLUE.darker(0.3)\n        b = a.lighter(0.5)\n        h = HSV((0.6, 0.8, 0.9))\n        h.hue = 0.2\n        h2 = RED.into(HSV)\n        h2.saturation = 0.3\n"
                      "        e = color_gradient([RED, BLUE], 5)\n        s1 = Square(color=b)\n        s2 = Square(color=h.darker(0.4))\n        s3 = Square(color=h2)\n        s4 = Square(color=e[3])\n"
                      "        s5 = Circle(radius=BLUE.to_hsv()[0] + RED.to_hsl()[2], color=RED.to_hex())\n        s6 = Dot([int(GOLD) / 1e7, sum(BLUE.to_int_rgb()) / 300, TEAL[1]])\n        self.add(s1, s2, s3, s4, s5, s6)\n", pr, info, 0, &notes));
    CHECK(notes.empty());
    CHECK(rgb(mob("s1").stroke_color, 0.62078, 0.76902, 0.80333) && rgb(mob("s2").stroke_color, 0.54, 0.46742, 0.2808) && rgb(mob("s3").stroke_color, 0.98824, 0.71484, 0.69176));
    CHECK(rgb(mob("s4").stroke_color, 0.50588, 0.67255, 0.73333) && rgb(mob("s5").stroke_color, 0.98824, 0.38431, 0.33333) && near(mob("s5").width(), 2.3842253, 1e-5));
    CHECK(near(mob("s6").get_center().x, 1.5772767, 1e-5) && near(mob("s6").get_center().y, 1.6833333, 1e-5) && near(mob("s6").get_center().z, 0.8156863, 1e-5));

    // the same through the runner (py_run.cpp), which a script that computes goes through
    auto run_scene = [&](const std::string& body, double t) {
        FlatScript flat;
        std::string why;
        pr = Project();
        info = EvalInfo();
        notes.clear();
        const bool ok = run_script("from manim import *\nimport random\nfrom manim.utils.space_ops import *\nfrom manim.utils.bezier import *\n\nclass A(Scene):\n    def construct(self):\n" + body, "", "", flat, why);
        if (!ok) { std::printf("runner: %s\n", why.c_str()); return false; }
        if (!Project::from_python(flat.code, pr, &notes)) return false;
        evaluate(pr, t, &info);
        return true;
    };
    auto centers = [&](const std::string& id, const std::vector<Vec3>& at, double tol) {
        auto& m = mob(id);
        std::vector<Vec3> got;
        if (m.submobjects.empty()) got.push_back(m.get_center());
        for (auto& s : m.submobjects) got.push_back(s->get_center());
        bool ok = got.size() == at.size();
        for (size_t k = 0; ok && k < at.size(); ++k) if (!near(got[k].x, at[k].x, tol) || !near(got[k].y, at[k].y, tol) || !near(got[k].z, at[k].z, tol)) { ok = false; std::printf("%s[%d]: %g %g %g\n", id.c_str(), (int)k, got[k].x, got[k].y, got[k].z); }
        return ok;
    };
    // Python's random (MT19937, _randbelow, gauss, triangular, sample, a text as the seed), numpy's RandomState and Generator
    CHECK(run_scene(
            "        random.seed(7)\n"
            "        ps = [[random.random(), random.uniform(-2, 3), 0], [random.randint(1, 6) / 3, random.gauss(0, 1), 0], [random.choice([1, 2, 3]), random.triangular(0, 2, 0.5), 0]]\n"
            "        l = list(range(6)); random.shuffle(l); ps.append(l[:3])\n"
            "        ps.append([random.sample(range(100), 3)[k] / 50 for k in range(3)])\n"
            "        random.seed(\"abc\"); ps.append([random.random(), 0, 0])\n"
            "        np.random.seed(3); ps += [np.random.rand(3), np.random.normal(0, 2, size=3), np.random.permutation(3), np.random.choice(10, 3, replace=False)]\n"
            "        rng = np.random.default_rng(5); ps += [rng.random(3), rng.integers(0, 9, 3), rng.normal(size=3), rng.permutation(3)]\n"
            "        g = VGroup(*[Dot(np.array(p) * 0.3) for p in ps])\n"
            "        self.add(g)\n", 0));
    CHECK(centers("vgroup_1", {{0.09715, -0.37373, 0}, {0.6, 0.5313, 0}, {0.3, 0.18616, 0}, {0.9, 0.6, 1.5}, {0.33, 0.066, 0.432}, {0.23161, 0, 0}, {0.16524, 0.21244, 0.08727},
                               {0.58833, 0.01621, -0.27603}, {0.3, 0, 0.6}, {0, 1.5, 2.4}, {0.2415, 0.24238, 0.1546}, {1.5, 0.6, 2.4}, {0.03291, -0.16579, -0.23543}, {0.3, 0, 0.6}}, 2e-5));
    // shuffle(), animate.shuffle() (the list is shuffled a second time when the animation ends), items of .submobjects set and removed; a letter
    // held before Text.shuffle() is still that letter
    CHECK(run_scene(
            "        random.seed(5)\n"
            "        g = VGroup(*[Square(0.4).shift(RIGHT * k) for k in range(5)])\n"
            "        h = Text(\"abcde\").set_opacity(0.5)\n"
            "        a = h[0]\n"
            "        self.add(g, h)\n"
            "        g.shuffle()\n"
            "        self.play(g.animate.shuffle())\n"
            "        g[0].shift(UP)\n"
            "        h.shuffle()\n"
            "        a.set_opacity(1)\n"
            "        g.submobjects[0], g.submobjects[2] = g.submobjects[2], g.submobjects[0]\n"
            "        g.submobjects.pop()\n", 5));
    CHECK(centers("vgroup_1", {{1, 0, 0}, {2, 0, 0}, {3, 1, 0}, {0, 0, 0}}, 1e-6));
    {
        int full = 0;
        auto& h = mob("text_1");
        for (auto& c : h.submobjects) if (near(c->fill_opacity, 1, 1e-6)) { ++full; for (auto& o : h.submobjects) CHECK(o == c || o->get_center().x > c->get_center().x); }
        CHECK(h.submobjects.size() == 5 && full == 1);
    }
    // space_ops / bezier on points the engine knows, mob.points as an array that is changed
    CHECK(run_scene(
            "        a = Square().rotate(0.4)\n"
            "        v = a.get_vertices()\n"
            "        l1, l2 = Line(LEFT * 2, RIGHT + UP), Line(DOWN, UP * 2 + RIGHT)\n"
            "        ps = [rotate_vector(v[0], PI / 3), perpendicular_bisector([v[0], v[1]])[0], line_intersection(l1.get_start_and_end(), l2.get_start_and_end()),\n"
            "              center_of_mass([v[0], v[1], l1.get_center()]), normalize(v[1] - v[2]), np.cross(v[0], v[1]), v[::2][1], [angle_between_vectors(v[0], v[1]), np.linalg.norm(v[0] - l1.get_end()), 0],\n"
            "              np.clip(v[0], 0, 0.7), a.points[2] * 2, a.points.max(axis=0), partial_bezier_points(a.points[:4], 0.2, 0.7)[1], split_bezier(a.points[:4], 0.4)[3]]\n"
            "        a.points[0] = UP * 3\n"
            "        g = VGroup(*[Dot(p) for p in ps], a)\n"
            "        self.add(g)\n", 0));
    CHECK(centers("vgroup_1", {{-0.86909, 1.11566, 0}, {0.38942, -0.92106, 0}, {0.625, 0.875, 0}, {-0.42628, 0.78071, 0}, {-0.38942, 0.92106, 0}, {0, 0, 2}, {-0.53164, -1.31048, 0},
                               {1.5708, 0.56192, 0}, {0.53164, 0.7, 0}, {-1.39288, 1.58251, 0}, {1.31048, 1.31048, 0}, {-0.1438, 1.02491, 0}, {-0.20521, 0.99894, 0}, {0, 0.84476, 0}}, 2e-5));
    // functions made by functions, inside a lambda
    CHECK(audit_scene(
            "        t = ValueTracker(0.3)\n"
            "        ps = VGroup()\n"
            "        a = always_redraw(lambda: Dot(bezier([LEFT * 3, UP * 2, RIGHT * 3, DOWN])(t.get_value())))\n"
            "        b = always_redraw(lambda: Dot([squish_rate_func(smooth, 0.2, 0.7)(t.get_value()), not_quite_there(linear, 0.5)(t.get_value()), smooth(t.get_value(), inflection=6)]))\n"
            "        c = always_redraw(lambda: Dot(center_of_mass([UP, RIGHT * 4, t.get_value() * LEFT])))\n"
            "        d = always_redraw(lambda: Dot(line_intersection([LEFT, UR], [UP, RIGHT * t.get_value()])))\n"
            "        self.add(a, b, c, d)\n", pr, info, 0, &notes));
    CHECK(notes.empty() && centers("a", {{-0.462, 0.855, 0}}, 1e-5) && centers("b", {{0.04129, 0.15, 0.20334}}, 1e-5) && centers("c", {{1.23333, 0.33333, 0}}, 1e-5) &&
          centers("d", {{0.13043, 0.56522, 0}}, 1e-5));
    CHECK(audit_scene(
            "        m = np.array([[1, 1], [0, 1]])\n"
            "        s = Square()\n"
            "        s.apply_matrix(m @ m)\n"
            "        q = Square().apply_matrix(np.linalg.matrix_power(m, 3).T)\n"
            "        self.add(s, q)\n", pr, info, 0, &notes));
    CHECK(near(mob("s").width(), 6, 1e-6) && near(mob("s").height(), 2, 1e-6) && near(mob("q").width(), 2, 1e-6) && near(mob("q").height(), 8, 1e-6));
    // LineJointType / CapStyleType are lists, a joint_type that is set stays; colours that are calls in a list; a lambda in brackets
    CHECK(run_scene("        g = VGroup(*[Square() for _ in LineJointType])\n        for s, j in zip(g, LineJointType):\n            s.joint_type = j\n        self.add(g)\n", 0));
    CHECK(mob("vgroup_1").submobjects.size() == 4);
    for (size_t k = 0; k < mob("vgroup_1").submobjects.size(); ++k) CHECK(mob("vgroup_1").submobjects[k]->joint_type == (int)k);
    CHECK(audit_scene("        g = VGroup(Dot(), Dot()).set_color_by_gradient(ManimColor((0.5, 0.2, 0.3)), BLUE.lighter(0.2))\n        self.add(g)\n"
                      "        d = Dot()\n        fs = [smooth, lambda t: smooth(t, 4)]\n        for f in fs[1:]:\n            self.play(d.animate(rate_func=f).shift(RIGHT))\n", pr, info, 0.25, &notes));
    CHECK(notes.empty() && rgb(mob("g").submobjects[0]->fill_color, 0.5, 0.2, 0.3) && near(mob("d").get_center().x, 0.19661, 1e-4));
    // the colour an object has, used in the script's own arithmetic
    CHECK(run_scene("        random.seed(2)\n        a = Square(color=random_color(), fill_opacity=0.5).set_color(TEAL)\n"
                    "        self.add(VGroup(Dot(color=~a.get_color() * 0.5), Dot(color=a.get_color().lighter(0.4)), Dot(color=interpolate_color(a.get_stroke_color(), RED, random.random())),\n"
                    "                        Dot([a.get_color().to_hsv()[0], 0, 0])))\n", 0));
    CHECK(mob("vgroup_1").submobjects.size() == 4);
    if (auto& s = mob("vgroup_1").submobjects; s.size() == 4)
        CHECK(rgb(s[0]->fill_color, 0.31961, 0.09216, 0.14902) && rgb(s[1]->fill_color, 0.61647, 0.88941, 0.82118) && rgb(s[2]->fill_color, 0.41825, 0.77618, 0.6682) && near(s[3]->get_center().x, 0.458333, 1e-5));
    // TexFontTemplates, calls on a template
    CHECK(parse_tex_template("TexFontTemplates.comfortaa").preamble.find("\\usepackage[default]{comfortaa}") != std::string::npos && parse_tex_template("TexFontTemplates.comic_sans").tex_compiler == "xelatex");
    CHECK(parse_tex_template("TexTemplate().add_to_preamble(r\"\\usepackage{bm}\").copy().add_to_document(r\"\\boldmath\")").body() ==
          "\\documentclass[preview]{standalone}\n\\usepackage[english]{babel}\n\\usepackage{amsmath}\n\\usepackage{amssymb}\n\\usepackage{bm}\n\\begin{document}\n\\boldmath\nYourTextHere\n\\end{document}");
}
