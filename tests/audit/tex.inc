// Audit against Manim 0.22.1, area "tex": scenes whose numbers were measured in Manim with tools/compare_scene.py.
// Included into main() of test_core.cpp; use audit_scene(body, pr, info, t, &notes) and CHECK.
{
    mc::Project pr;
    mc::EvalInfo info;
    auto is = [](const mc::Color& c, double r, double g, double b) { return near(c.r, r, 2e-3) && near(c.g, g, 2e-3) && near(c.b, b, 2e-3); };
    auto at = [&](const char* id, std::initializer_list<int> path) -> mc::VMobject& {  // obj[i][j]..., a negative index from the end
        static mc::VMobject none;  // (a stand-in when the object or the part is missing: the checks fail)
        auto it = info.objects.find(id);
        if (it == info.objects.end() || !it->second) return none;
        mc::VMobject* m = it->second.get();
        for (int i : path) {
            int n = (int)m->submobjects.size(), k = i < 0 ? i + n : i;
            if (k < 0 || k >= n) return none;
            m = m->submobjects[(size_t)k].get();
        }
        return *m;
    };
    const double R[3] = {0.9882, 0.3843, 0.3333}, G[3] = {0.5137, 0.7569, 0.4039}, B[3] = {0.3451, 0.7686, 0.8667}, Y[3] = {0.9686, 0.8510, 0.4353};
    auto fill = [&](mc::VMobject& m, const double* c) { return is(m.fill_color, c[0], c[1], c[2]); };
    auto stroke = [&](mc::VMobject& m, const double* c) { return is(m.stroke_color, c[0], c[1], c[2]); };
    const double W[3] = {1, 1, 1};

    // set_color_by_tex(tex, color, **kwargs): the old keywords are accepted (and do nothing: the match is exact)
    CHECK(audit_scene("        m = MathTex(\"x\", \"y\")\n        m.set_color_by_tex(\"x\", RED, substring=False)\n"
                      "        m.set_opacity_by_tex(\"y\", 0.4, case_sensitive=False)\n        self.add(m)\n", pr, info));
    CHECK(fill(at("m", {0, 0}), R) && fill(at("m", {1, 0}), W) && near(at("m", {1, 0}).fill_opacity, 0.4, 1e-9));

    // SingleStringMathTex.init_colors: the glyphs take self.color, which is the stroke colour while the mobject itself has no fill
    CHECK(audit_scene("        a = MathTex(\"x\", \"y\", stroke_width=2, stroke_color=YELLOW)\n"
                      "        b = MathTex(\"x\", \"y\", fill_opacity=0.5, stroke_width=2, stroke_color=YELLOW, color=BLUE)\n"
                      "        c = MathTex(\"x\", \"y\", stroke_width=2, stroke_color=RED, fill_color=GREEN)\n"
                      "        d = MathTex(\"x\", \"y\", stroke_width=2, stroke_color=RED, tex_to_color_map={\"y\": GREEN})\n"
                      "        self.add(a, b, c, d)\n", pr, info));
    CHECK(fill(at("a", {0, 0}), Y) && stroke(at("a", {0, 0}), Y) && near(at("a", {0, 0}).stroke_width, 2, 1e-9));
    CHECK(fill(at("b", {0, 0}), B) && stroke(at("b", {0, 0}), B) && near(at("b", {1, 0}).fill_opacity, 0.5, 1e-9));
    CHECK(fill(at("c", {0, 0}), G) && stroke(at("c", {0, 0}), R));
    CHECK(fill(at("d", {0, 0}), R) && stroke(at("d", {0, 0}), R) && fill(at("d", {1, 0}), G) && stroke(at("d", {1, 0}), G));

    // Variable(**kwargs) styles only the Variable itself: label and value are made before, white
    CHECK(audit_scene("        v = Variable(3.5, \"x\", color=GREEN, stroke_width=3)\n        self.add(v)\n", pr, info));
    CHECK(fill(at("v", {0, 0, 0}), W) && fill(at("v", {1, 0, 0, 0}), W) && near(at("v", {0, 0, 0}).stroke_width, 0, 1e-9));

    // show_ellipsis: the dots are a SingleStringMathTex (its three glyphs), not a MathTex around them
    CHECK(audit_scene("        d = DecimalNumber(5, show_ellipsis=True, num_decimal_places=0)\n        self.add(d)\n", pr, info));
    CHECK(at("d", {}).submobjects.size() == 2 && at("d", {1}).submobjects.size() == 3 && at("d", {1, 0}).has_points());

    // BraceLabel: text that is not a string is str(text); a list hands the keywords to the label as well
    CHECK(audit_scene("        s = Square()\n        a = BraceLabel(s, 12, LEFT)\n        b = BraceLabel(s, [\"x\", \"y\"], RIGHT, color=RED)\n"
                      "        c = BraceLabel(s, \"x\", UP, color=RED)\n        self.add(s, a, b, c)\n", pr, info));
    CHECK(at("a", {1, 0}).submobjects.size() == 2);  // "12"
    CHECK(fill(at("b", {1, 0, 0}), R) && fill(at("b", {1, 1, 0}), R) && fill(at("c", {1, 0, 0}), W));

    // Matrix: the attributes behind the accessors; element_to_mobject=lambda x: MathTex(str(x), color=RED)
    CHECK(audit_scene("        m = Matrix([[1, 2], [3, 4]])\n        m.mob_matrix[0][1].set_color(BLUE)\n        m.get_mob_matrix()[1][0].set_color(RED)\n"
                      "        m.elements[3].set_color(GREEN)\n        m.brackets[1].set_color(YELLOW)\n"
                      "        n = Matrix([[1, 2]], element_to_mobject=lambda x: MathTex(str(x), color=RED))\n        self.add(m, n)\n", pr, info));
    CHECK(fill(at("m", {0, 0, 0, 0}), W) && fill(at("m", {0, 1, 0, 0}), B) && fill(at("m", {0, 2, 0, 0}), R) && fill(at("m", {0, 3, 0, 0}), G));
    CHECK(fill(at("m", {1, 0}), W) && fill(at("m", {2, 0}), Y));
    CHECK(fill(at("n", {0, 0, 0, 0}), R) && stroke(at("n", {0, 1, 0, 0}), R));

    // Table: get_entries((1, 1)) with both kinds of labels and no top left entry is elements[-1] (Manim's index formula);
    // the colour of element_to_mobject_config reaches only the fill of a Paragraph's glyphs; keywords of add_highlighted_cell
    CHECK(audit_scene("        t = Table([[\"a\", \"b\"], [\"c\", \"d\"]], row_labels=[Text(\"R\"), Text(\"S\")], col_labels=[Text(\"C\"), Text(\"D\")],\n"
                      "                  element_to_mobject_config={\"color\": RED})\n"
                      "        t.get_entries((1, 1)).set_color(GREEN)\n        t.get_entries((2, 3)).set_color(BLUE)\n"
                      "        t.elements_without_labels[0].set_opacity(0.5)\n"
                      "        t.add_highlighted_cell((3, 1), fill_opacity=0.2, stroke_width=5, stroke_color=YELLOW)\n        self.add(t)\n", pr, info));
    CHECK(at("t", {1}).submobjects.size() == 8);  // the elements, behind them the highlighted cell
    CHECK(fill(at("t", {1, -1, 0, 0}), G) && fill(at("t", {1, 4, 0, 0}), B) && fill(at("t", {1, 6, 0, 0}), R) && stroke(at("t", {1, 6, 0, 0}), W));
    CHECK(near(at("t", {1, 3, 0, 0}).fill_opacity, 0.5, 1e-9) && near(at("t", {1, 4, 0, 0}).fill_opacity, 1, 1e-9));
    CHECK(near(at("t", {0}).stroke_width, 5, 1e-9) && near(at("t", {0}).fill_opacity, 0.2, 1e-9) && stroke(at("t", {0}), Y) && near(at("t", {0}).stroke_opacity, 0, 1e-9));

    // Title's underline and BulletedList's dots are made after the keywords were applied
    CHECK(audit_scene("        f = Title(\"T\", stroke_width=2, stroke_color=RED)\n        g = BulletedList(\"a\", \"b\", stroke_width=2, stroke_color=RED)\n"
                      "        self.add(f, g)\n", pr, info));
    CHECK(stroke(at("f", {-1}), W) && near(at("f", {-1}).stroke_width, 4, 1e-9) && fill(at("f", {0, 0}), R));
    CHECK(fill(at("g", {0, 0, 0, 0}), W) && near(at("g", {0, 0, 0, 0}).stroke_width, 0, 1e-9) && fill(at("g", {0, 1}), R));

    // TexFontTemplates: Manim's table (preamble, compiler, output format)
    CHECK(mc::parse_tex_template("TexFontTemplates.droid_serif").preamble.find("\\usepackage[default]{droidserif}") != std::string::npos);
    CHECK(mc::parse_tex_template("TexFontTemplates.american_typewriter").tex_compiler == "xelatex" &&
          mc::parse_tex_template("TexFontTemplates.american_typewriter").output_format == ".xdv");

    // element_to_mobject_config: a raw string as the unit; Matrix entries: str(True) is "True"
    CHECK(audit_scene("        a = DecimalMatrix([[0.5]], element_to_mobject_config={\"unit\": r\"\\%\"})\n"
                      "        c = Matrix([[1, True]])\n        self.add(a, c)\n", pr, info));
    CHECK(at("a", {0, 0}).submobjects.size() == 5 && at("a", {0, 0, 4}).submobjects.size() == 1);  // 0 . 5 0 (the dict replaces the default places) and the one glyph of the unit
    CHECK(at("c", {0, 1, 0}).submobjects.size() == 4);

    // the font_size properties: set from the value read (Tex), read on a DecimalNumber (height / initial_height * font_size)
    CHECK(audit_scene("        d = Tex(\"x\", font_size=30)\n        d.font_size = d.font_size * 2\n        e = Tex(\"x\", font_size=60)\n"
                      "        c = DecimalNumber(2).scale(3)\n        s = Square(side_length=c.font_size / 100)\n        self.add(d, e, c, s)\n", pr, info));
    CHECK(at("d", {}).height() > 0 && near(at("d", {}).height(), at("e", {}).height(), 1e-6) && near(at("s", {}).width(), 1.44, 1e-6));

    // Table.create(line_animation=.., label_animation=.., element_animation=.., entry_animation=..)
    {
        std::vector<std::string> notes;
        CHECK(audit_scene("        t = Table([[\"a\", \"b\"]], row_labels=[Text(\"r\")])\n"
                          "        self.play(t.create(lag_ratio=0.5, line_animation=GrowFromCenter, label_animation=FadeIn, element_animation=Write,\n"
                          "                           entry_animation=FadeIn), run_time=1)\n", pr, info, 0.1, &notes));
        bool complained = false;
        for (auto& n : notes) complained = complained || n.find("no parameter") != std::string::npos || n.find("kept as Python") != std::string::npos;
        CHECK(!complained && pr.steps.size() == 1);
        CHECK(info.objects.count("t") && at("t", {1}).points.size() >= 4 &&
              near((at("t", {1}).points[3] - at("t", {1}).points[0]).norm(), 0, 1e-9) == false);  // (the line grows: GrowFromCenter, not Create)
    }

    // matrix_to_tex_string / matrix_to_mobject (matrix.py), in a script the runner works out
    {
        mc::FlatScript flat;
        std::string why;
        CHECK(mc::run_script("from manim import *\nclass A(Scene):\n    def construct(self):\n        m = [[k, k + 1] for k in (1, 3)]\n"
                             "        self.add(matrix_to_mobject(m), Tex(matrix_to_tex_string([5, 6])))\n", "", "", flat, why));
        CHECK(flat.code.find("\\\\left[ \\\\begin{array}{cc}1 & 2 \\\\\\\\ 3 & 4\\\\end{array} \\\\right]") != std::string::npos ||
              flat.code.find("\\left[ \\begin{array}{cc}1 & 2 \\\\ 3 & 4\\end{array} \\right]") != std::string::npos);
        CHECK(flat.code.find("{c}5") != std::string::npos);
    }

    // DecimalNumber(include_background_rectangle=True): init_colors() of the number runs over the rectangle too (white, opaque, stroke 0)
    CHECK(audit_scene("        d = DecimalNumber(1.5, include_background_rectangle=True)\n        self.add(d)\n", pr, info));
    CHECK(at("d", {0}).type_name == "BackgroundRectangle" && fill(at("d", {0}), W) && near(at("d", {0}).fill_opacity, 1, 1e-9) &&
          near(at("d", {0}).stroke_width, 0, 1e-9));

    // len() of a part of an object in an expression; tex_string / get_tex_string() / tex_strings of a MathTex
    CHECK(audit_scene("        a = MathTex(\"b\", \"a\")\n        n = Integer(len(a) * 100 + len(a[0]) * 10)\n        s = a.get_tex_string()\n"
                      "        b = MathTex(s)\n        c = MathTex(a.tex_strings[1])\n        d = MathTex(a.tex_string + \" c\")\n        self.add(a, n, b, c, d)\n", pr, info));
    CHECK(near(mc::decimal_value(at("n", {})), 210, 1e-9));
    CHECK(at("b", {}).submobjects.size() == 1 && at("b", {0}).submobjects.size() == 2 && at("c", {0}).submobjects.size() == 1 && at("d", {0}).submobjects.size() == 3);

    // Title / BulletedList hand arg_separator, tex_environment and tex_to_color_map to Tex
    CHECK(audit_scene("        t = Title(\"x\", \"y\", arg_separator=\" \", tex_to_color_map={\"y\": RED})\n"
                      "        l = BulletedList(\"x\", \"y\", tex_environment=\"center\")\n        self.add(t, l)\n", pr, info));
    CHECK(fill(at("t", {0, 0}), W) && fill(at("t", {1, 0}), R) && at("l", {}).submobjects.size() == 2);

    // BraceLabel.brace / .label as objects; change_label(*text, **kwargs): the keywords reach the new label
    {
        std::vector<std::string> notes;
        CHECK(audit_scene("        r = Square()\n        a = BraceLabel(r, \"x\", UP)\n        a.change_label(\"x\", \"y\", font_size=30, color=RED)\n"
                          "        a.brace.set_color(GREEN)\n        a.label[1].set_color(BLUE)\n        self.add(r, a)\n", pr, info, 0, &notes));
        bool kept = false;
        for (auto& n : notes) kept = kept || n.find("kept as Python") != std::string::npos;
        CHECK(!kept && fill(at("a", {0}), G) && fill(at("a", {1, 0, 0}), R) && fill(at("a", {1, 1, 0}), B));
    }

    // get_labels() of a table whose labels are formulas; get_entries_without_labels
    CHECK(audit_scene("        t = IntegerTable([[1, 2], [3, 4]], col_labels=[MathTex(\"x\"), MathTex(\"y\")], row_labels=[MathTex(\"x\"), MathTex(\"y\")])\n"
                      "        t.get_labels().set_color(YELLOW)\n        t.get_entries_without_labels((2, 2)).set_color(RED)\n        self.add(t)\n", pr, info));
    CHECK(fill(at("t", {0, 0, 0, 0}), Y) && fill(at("t", {0, 2, 0, 0}), Y) && fill(at("t", {0, 3, 0}), W) && fill(at("t", {0, -1, 0}), R));

    // match_style reaches BackgroundRectangle.set_style: black, no stroke, only the fill opacity is taken
    CHECK(audit_scene("        r = Square(fill_opacity=1, color=BLUE, stroke_width=6)\n        a = MathTex(\"x\").add_background_rectangle()\n"
                      "        a.match_style(r)\n        self.add(r, a)\n", pr, info));
    CHECK(at("a", {0}).type_name == "BackgroundRectangle" && is(at("a", {0}).fill_color, 0, 0, 0) && near(at("a", {0}).fill_opacity, 1, 1e-9) &&
          near(at("a", {0}).stroke_width, 0, 1e-9) && fill(at("a", {1, 0}), B) && near(at("a", {1, 0}).stroke_width, 6, 1e-9));

    // AnimationGroup updates only the ongoing animations: in Table.create the rectangle of the second entry is drawn by Write
    // and stays (0.75) until its own FadeIn starts; the first one is fading in from 0 (to the 0 its copy had after Write began)
    CHECK(audit_scene("        b = Table([[\"x\", \"y\"]], add_background_rectangles_to_entries=True)\n"
                      "        self.play(b.create(element_animation=Write), run_time=0.6)\n", pr, info, 0.4));
    CHECK(at("b", {0, 1, 0}).type_name == "BackgroundRectangle" && near(at("b", {0, 1, 0}).fill_opacity, 0.75, 1e-6) &&
          near(at("b", {0, 0, 0}).fill_opacity, 0, 1e-6) && near(at("b", {0, 1, 0}).stroke_width, 0, 1e-9));

    // The argument of an updater has parts as well: v.tracker (Manim's VariableExample), m[1]; the value of a Variable is updated
    // after the updaters of the Variable, and the value of a copy goes on following the tracker of the original
    {
        std::vector<std::string> notes;
        CHECK(audit_scene("        a = Variable(2, \"x\")\n        b = Variable(4, \"x\")\n        b.add_updater(lambda v: v.tracker.set_value(a.tracker.get_value() ** 2))\n"
                          "        c = a.copy()\n        g = VGroup(Dot(), Square())\n        g.add_updater(lambda m: m[1].next_to(m[0], UP, buff=a.tracker.get_value()))\n"
                          "        a.label[-1].set_color(RED)\n        a.value[0].set_color(BLUE)\n        self.add(a, b, c, g)\n"
                          "        self.play(a.tracker.animate.set_value(3), run_time=0.2)\n        self.wait(0.1)\n", pr, info, 0.25, &notes));
        for (auto& n : notes) CHECK(n.find("kept as Python") == std::string::npos);
        CHECK(near(mc::decimal_value(at("b", {1})), 9, 1e-9) && near(mc::decimal_value(at("c", {1})), 3, 1e-9));
        CHECK(near(at("g", {1}).get_center().y, 0.08 + 3 + 1, 1e-6) && fill(at("a", {0, 1, 0}), R) && fill(at("a", {0, 0, 0}), W));
    }

    // Transform.begin: the faded start of FadeIn is a copy, so a number (no points of its own) keeps its opacity for the digits set_value makes
    CHECK(audit_scene("        n = Integer(3)\n        self.play(FadeIn(n), run_time=0.2)\n        n.set_value(12)\n        self.wait(0.1)\n", pr, info, 0.25));
    CHECK(near(at("n", {}).fill_opacity, 1, 1e-9) && near(at("n", {1, 0, 0}).fill_opacity, 1, 1e-9));

    // mob_class: the digits are Text (one glyph each), also after set_value
    CHECK(audit_scene("        n = DecimalNumber(1.5, mob_class=Text)\n        n.set_value(12.25)\n        self.add(n)\n", pr, info));
    CHECK(at("n", {}).submobjects.size() == 5 && at("n", {0}).type_name == "Text" && at("n", {0, 0}).has_points());

    // Loops over the parts of a matrix (the runner asks the engine for their number), .submobjects[k], tex_string of a part
    {
        mc::FlatScript flat;
        std::string why;
        CHECK(mc::run_script("from manim import *\nclass A(Scene):\n    def construct(self):\n        m = Matrix([[\"a\", \"b\"], [\"c\", \"x\"]])\n"
                             "        for r, c in zip(m.get_rows(), [RED, BLUE]):\n            r.set_color(c)\n"
                             "        for b in m.get_brackets():\n            b.set_color(YELLOW)\n"
                             "        eq = MathTex(\"a\", \"b\")\n        for p in eq:\n            if p.tex_string == \"b\":\n                p.set_color(GREEN)\n"
                             "        k = eq.index_of_part(eq[-1])\n        self.add(m, eq, Integer(k))\n", "", "", flat, why));
        std::string err;
        CHECK(mc::Project::from_python(flat.code, pr, nullptr, &err));
        mc::evaluate(pr, 0, &info);
        CHECK(fill(at("matrix_1", {0, 0, 0, 0}), R) && fill(at("matrix_1", {0, 1, 0, 0}), R) && fill(at("matrix_1", {0, 2, 0, 0}), B) &&
              fill(at("matrix_1", {0, 3, 0, 0}), B) && fill(at("matrix_1", {2, 0, 0}), Y));
        CHECK(fill(at("math_tex_1", {0, 0}), W) && fill(at("math_tex_1", {1, 0}), G) && near(mc::decimal_value(at("integer_1", {})), 1, 1e-9));
    }
    CHECK(audit_scene("        a = MathTex(\"a\", \"b\")\n        a.submobjects[1].set_color(RED)\n        s = Square().add(Dot())\n        s.submobjects[0].shift(UP)\n"
                      "        self.add(a, s)\n", pr, info));
    CHECK(fill(at("a", {0, 0}), W) && fill(at("a", {1, 0}), R) && near(at("s", {0}).get_center().y, 1, 1e-9) && near(at("s", {}).points[0].y, 1, 1e-9));

    // a copy that is changed and read inside a parameter
    CHECK(audit_scene("        l = Line(LEFT, RIGHT * 2)\n        d = Dot(l.copy().shift(UP).get_end())\n        e = Dot(l.copy().rotate(PI / 2).get_unit_vector() * 2)\n"
                      "        self.add(l, d, e)\n", pr, info));
    CHECK(near(at("d", {}).get_center().x, 2, 1e-9) && near(at("d", {}).get_center().y, 1, 1e-9) && near(at("e", {}).get_center().y, 2, 1e-9) &&
          near(at("l", {}).get_center().y, 0, 1e-9));

    // sheen and background stroke keywords stay on the MathTex: the paths of an SVG are made without them. Brace turns its own sheen direction
    CHECK(audit_scene("        a = MathTex(\"x\", sheen_factor=0.5, sheen_direction=UR, background_stroke_width=5)\n"
                      "        b = Brace(Square(), UP, sheen_factor=0.5, sheen_direction=UR)\n        self.add(a, b)\n", pr, info));
    CHECK(near(at("a", {}).background_stroke_width, 5, 1e-9) && near(at("a", {0, 0}).background_stroke_width, 0, 1e-9) && near(at("a", {0, 0}).sheen_factor, 0, 1e-9));
    CHECK(near(at("b", {}).sheen_direction.x, -1, 1e-9) && near(at("b", {}).sheen_direction.y, 1, 1e-9));

    // element_to_mobject in every matrix and table, any lambda; bracket_config; a cell position that is computed
    CHECK(audit_scene("        a = IntegerTable([[1, 2]], element_to_mobject=lambda k: DecimalNumber(k, num_decimal_places=3))\n"
                      "        b = Matrix([[\"a\", \"b\"]], element_to_mobject=lambda x: VGroup(Circle(0.4), MathTex(x)))\n"
                      "        c = Matrix([[\"a\", \"b\"]], element_to_mobject=lambda x: MathTex(x).set_color(RED))\n"
                      "        d = Matrix([[\"a\", \"b\"]], bracket_config={\"stroke_width\": 2, \"fill_opacity\": 0.5})\n"
                      "        t = Table([[str(1), \"b\"]], element_to_mobject=MathTex)\n        t.get_entries((0 + 1, 1 + 1)).set_color(RED)\n"
                      "        self.add(a, b, c, d, t)\n", pr, info));
    CHECK(at("a", {0, 0}).submobjects.size() == 5);  // 1.000
    CHECK(at("b", {0, 1}).submobjects.size() == 2 && at("b", {0, 1, 0}).type_name == "Circle" && fill(at("c", {0, 1, 0, 0}), R));
    CHECK(near(at("d", {1, 0, 0}).stroke_width, 2, 1e-9) && near(at("d", {2, 0, 0}).fill_opacity, 0.5, 1e-9));
    CHECK(at("t", {0, 0, 0}).submobjects.size() == 1 && fill(at("t", {0, 0, 0, 0}), W) && fill(at("t", {0, 1, 0, 0}), R));

    // Matrix(a @ a): the rows are computed (the runner); number.get_value() % 2; table.create() as an animation; Brace.get_tip() is a point
    {
        mc::FlatScript flat;
        std::string why;
        CHECK(mc::run_script("from manim import *\nimport numpy as np\nclass A(Scene):\n    def construct(self):\n        a = np.array([[1, 2], [3, 4]])\n"
                             "        m = Matrix(a @ a)\n        n = Integer(3)\n        n.set_color(RED if n.get_value() % 2 else BLUE)\n"
                             "        t = IntegerTable(a)\n        self.play(t.create(lag_ratio=0.5), run_time=0.5)\n        self.add(m, n)\n", "", "", flat, why));
        CHECK(flat.code.find("[[7, 10], [15, 22]]") != std::string::npos && flat.code.find("self.play(integer_table_1.create(lag_ratio=0.5)") != std::string::npos &&
              flat.code.find("integer_1.set_color(RED)") != std::string::npos);
    }
    CHECK(audit_scene("        b = Brace(Square(), RIGHT)\n        d = Dot().next_to(b.get_tip(), RIGHT, buff=0)\n        self.add(b, d)\n", pr, info));
    CHECK(near(at("d", {}).get_critical_point(mc::LEFT).x, at("b", {}).get_critical_point(mc::RIGHT).x, 1e-6));

    // SVGMobject.__init__: a formula has its own colour and nothing visible of its own (get_color() and get_stroke_width() read it);
    // its parts are plain white VMobjects no keyword reaches; set_color on the formula colours all of them
    CHECK(audit_scene("        a = MathTex(\"a\", \"b\", color=BLUE)\n        s = Square(color=a.get_color())\n        t = Square(color=a[0].get_color(), stroke_width=a[0].get_stroke_width())\n"
                      "        u = Circle().match_color(a)\n        b = a.copy().set_color(RED)\n        w = Square(color=b[1].get_color())\n"
                      "        k = Dot().move_to(b[b.index_of_part(b[1])])\n        self.add(a, s, t, u, b, w, k)\n", pr, info));
    CHECK(stroke(at("s", {}), B) && stroke(at("t", {}), W) && near(at("t", {}).stroke_width, 4, 1e-9) && stroke(at("u", {}), B) && stroke(at("w", {}), R));
    CHECK(near(at("a", {}).fill_opacity, 0, 1e-9) && near(at("a", {}).stroke_width, 0, 1e-9) && near(at("a", {0, 0}).fill_opacity, 1, 1e-9));
    CHECK(near((at("k", {}).get_center() - at("b", {1}).get_center()).norm(), 0, 1e-9));
    CHECK(audit_scene("        a = MathTex(\"a\", \"b\")\n        b = MathTex(\"a\", \"b\")\n        self.add(a, b)\n"
                      "        self.play(b.animate.become(a.copy().shift(UP)), run_time=0.2)\n        self.wait(0.1)\n", pr, info, 0.25));
    CHECK(near(at("b", {}).get_center().y, 1, 1e-6));

    // m.get_entries()[k].get_corner(UL) inside a parameter; len(part.points) there and in a script that computes
    CHECK(audit_scene("        m = Matrix([[\"a\", \"b\"]])\n        l = Line(m.get_entries()[0].get_corner(UL), m.get_columns()[1].get_right())\n"
                      "        q = Square(side_length=len(m[1][0][0].points) / 8)\n        self.add(m, l, q)\n", pr, info));
    CHECK(near((at("l", {}).points.front() - at("m", {0, 0}).get_critical_point(mc::UL)).norm(), 0, 1e-9));
    CHECK(near((at("l", {}).points.back() - at("m", {0, 1}).get_critical_point(mc::RIGHT)).norm(), 0, 1e-9));
    CHECK(near(at("q", {}).width(), at("m", {1, 0, 0}).points.size() / 8.0, 1e-9));
    {
        mc::FlatScript flat;
        std::string why;
        CHECK(mc::run_script("from manim import *\nclass A(Scene):\n    def construct(self):\n        a = MathTex(\"a\", \"b\")\n        for p in a.get_family():\n"
                             "            if len(p.points) and p.get_x() > 0:\n                p.set_opacity(0.5)\n        self.add(a)\n", "", "", flat, why));
        CHECK(flat.code.find("[1][0].set_opacity(0.5)") != std::string::npos && flat.code.find("[0][0].set_opacity") == std::string::npos);
    }
}
