// Audit against Manim 0.22.1, area "lines": scenes whose numbers were measured in Manim with tools/compare_scene.py.
// Included into main() of test_core.cpp; use audit_scene(body, pr, info, t, &notes) and CHECK.
{
    Project pr;
    EvalInfo info;
    std::vector<std::string> notes;
    auto ob = [&](const char* id) { return info.objects.count(id) ? info.objects[id] : VMobject::make("missing"); };
    auto at = [](const MobPtr& m, long k) { return m->points.empty() ? Vec3{99, 99, 99} : m->points[k < 0 ? m->points.size() + k : (size_t)k]; };
    auto is = [](const Vec3& p, double x, double y, double z = 0) { return (p - Vec3{x, y, z}).norm() < 2e-4; };
    auto sub = [](const MobPtr& m, size_t k) { return k < m->submobjects.size() ? m->submobjects[k] : VMobject::make("missing"); };
    auto red = [](const Color& c) { Color r = parse_color("RED"); return near(c.r, r.r, 0.01) && near(c.g, r.g, 0.01) && near(c.b, r.b, 0.01); };
    auto scene = [&](const std::string& body, double t = 0) { notes.clear(); return audit_scene(body, pr, info, t, &notes); };
    // a script that computes: through the runner first, as the program reads it (import_script)
    auto computed = [&](const std::string& body) {
        FlatScript flat;
        std::string why;
        notes.clear();
        pr = Project();
        info = EvalInfo();
        if (!run_script("from manim import *\n\nclass A(Scene):\n    def construct(self):\n" + body, "", "", flat, why)) return false;
        if (!Project::from_python(flat.code, pr, &notes)) return false;
        evaluate(pr, 0, &info);
        return true;
    };
    auto quiet = [&]() { for (auto& n : notes) if (n.find("kept as Python") != std::string::npos || n.find("could not run") != std::string::npos) return false; return info.warnings.empty(); };

    // Arrow.scale as the first call (the "scale" field of the object): the tip keeps its size, the stroke width follows the length
    CHECK(scene("        a = Arrow(LEFT*2,RIGHT*2).scale(0.3)\n        b = Arrow(LEFT*2,RIGHT*2).scale(0)\n        self.add(a, b)\n"));
    CHECK(is(at(ob("a"), -1), 0.175, 0) && near(ob("a")->stroke_width, 3.5) && near(sub(ob("a"), 0)->height(), 0.35));
    // scale(0): position_tip of a line without length turns the tip to the LEFT
    CHECK(near(ob("b")->stroke_width, 0) && is(at(sub(ob("b"), 0), 0), 0, 0) && is(at(sub(ob("b"), 0), 3), 0.35, -0.175));
    CHECK(scene("        a = Arrow(LEFT*2,RIGHT*2)\n        a.scale(0.5, True)\n        b = Arrow(LEFT*2,RIGHT*2)\n        b.scale(factor=0.5)\n        self.add(a, b)\n"));
    CHECK(is(at(ob("a"), -1), 0.7, 0) && is(at(ob("b"), -1), 0.525, 0) && is(at(sub(ob("b"), 0), 0), 0.875, 0) && quiet());  // (factor, scale_tips)
    CHECK(scene("        a = Arrow(DOWN*2,UP*2+RIGHT).surround(Square(1))\n        self.add(a)\n"));
    CHECK(is(at(ob("a"), -1), 0.44261, 1.94022));
    // tips: tilted out of the plane once, on a DashedLine, a second one at the same end, tip_length / tip_style / tip= of a line
    CHECK(scene("        a = Arrow(ORIGIN, OUT*2+RIGHT, buff=0)\n        self.add(a)\n"));
    CHECK(is(at(ob("a"), -1), 0.84348, 0, 1.68695) && is(at(sub(ob("a"), 0), 3), 0.84348, 0.175, 1.68695));
    CHECK(scene("        a = DashedLine(LEFT*2,RIGHT*2,dash_length=0.3).add_tip()\n        self.add(a)\n"));
    CHECK(ob("a")->submobjects.size() == 8 && is(at(sub(ob("a"), 7), 0), 2, 0) && is(at(sub(ob("a"), 6), -1), 1.65, 0));
    CHECK(scene("        a = Arrow(LEFT*2,RIGHT*2).add_tip(tip_shape=StealthTip)\n        b = Arrow(LEFT*2,RIGHT*2).add_tip().add_tip()\n"
                      "        c = Line(LEFT*2,RIGHT*2).add_tip().add_tip()\n        self.add(a, b, c)\n"));
    CHECK(ob("a")->submobjects.size() == 2 && is(at(ob("a"), -1), 1.18125, 0) && is(at(sub(ob("a"), 1), 0), 1.75, 0));
    CHECK(ob("b")->submobjects.size() == 3 && is(at(ob("b"), -1), 1.05, 0) && ob("c")->submobjects.size() == 2 && is(at(ob("c"), -1), 1.33062, 0));
    CHECK(scene("        a = Line(LEFT*2,RIGHT*2,tip_length=0.8).add_tip()\n        b = Line(LEFT*2,RIGHT*2,tip_style={'fill_opacity':0,'stroke_width':2}).add_tip()\n"
                      "        c = Line(LEFT*2,RIGHT*2).add_tip(tip=StealthTip(color=RED))\n        self.add(a, b, c)\n"));
    CHECK(is(at(ob("a"), -1), 1.2, 0) && near(sub(ob("b"), 0)->fill_opacity, 0) && near(sub(ob("b"), 0)->stroke_width, 2));
    CHECK(is(at(ob("c"), -1), 1.89062, 0) && red(sub(ob("c"), 0)->fill_color) && quiet());
    // arrow.tip, get_tip(), pop_tips(): the tips themselves
    CHECK(scene("        a = Arrow(LEFT*2,RIGHT*2)\n        a.tip.set_color(RED)\n        b = DoubleArrow(LEFT*2,RIGHT*2)\n        b.get_tips().set_color(RED)\n"
                      "        c = Arrow(LEFT*2,RIGHT*2)\n        t = c.pop_tips()\n        t.set_color(RED).shift(UP)\n        self.add(a, b, c, t)\n"));
    CHECK(red(sub(ob("a"), 0)->fill_color) && !red(ob("a")->stroke_color) && red(sub(ob("b"), 0)->fill_color) && red(sub(ob("b"), 1)->fill_color) && quiet());
    CHECK(ob("c")->submobjects.empty() && is(at(ob("c"), -1), 1.75, 0) && !red(ob("c")->stroke_color) && is(at(sub(ob("t"), 0), 0), 1.75, 1));
    CHECK(scene("        a = Arrow(LEFT*2,RIGHT*2)\n        d = Dot(a.tip.base)\n        e = Dot(a.get_last_handle())\n        f = Dot([a.tip.length, a.get_default_tip_length(), 0])\n"
                      "        self.add(a, d, e, f)\n"));
    CHECK(is(ob("d")->get_center(), 1.4, 0) && is(ob("e")->get_center(), 0.35, 0) && is(ob("f")->get_center(), 0.35, 0.35) && quiet());
    // GrowArrow grows from get_start(), the point of the start tip; GrowFromCenter starts with the tip turned to the LEFT
    CHECK(scene("        a = DoubleArrow(LEFT*2,RIGHT*2)\n        self.play(GrowArrow(a))\n"));
    CHECK(is(at(ob("a"), 0), -1.75, 0) && is(at(ob("a"), -1), -1.75, 0));
    CHECK(scene("        a = Arrow(LEFT*3,RIGHT*3)\n        self.play(GrowFromCenter(a))\n"));
    CHECK(is(at(sub(ob("a"), 0), 0), -0.175, 0) && is(at(sub(ob("a"), 0), 3), 0.175, -0.175));  // (scale(0), then move_to(centre))
    // Wiggle: Arrow.scale for the arrow, and the tip as the frame before left it (frame 6 of 15)
    CHECK(scene("        a = Arrow(LEFT*3,RIGHT*3)\n        self.add(a)\n        self.play(Wiggle(a), run_time=0.5)\n", 0.2));
    CHECK(is(at(ob("a"), 0), -2.90874, 0.10161) && is(at(ob("a"), -1), 2.58859, -0.08481) && is(at(sub(ob("a"), 0), 0), 2.91218, -0.1013));
    CHECK(scene("        a = Line(LEFT*3,RIGHT*3).add_tip()\n        self.add(a)\n        self.play(Wiggle(a, scale_value=1.5, rotation_angle=0.3), run_time=1)\n", 0.4));
    CHECK(is(at(ob("a"), 0), -3.84063, 0.73507) && is(at(ob("a"), -1), 3.34592, -0.47026) && is(at(sub(ob("a"), 0), 0), 3.85899, -0.67958));
    // TangentLine(**kwargs of Line), set_path_arc / set_points_by_ends on every kind of line, line.start with generate_points()
    CHECK(scene("        a = TangentLine(Circle(radius=2),0.7,length=3,path_arc=1)\n        self.add(a)\n"));
    CHECK(ob("a")->points.size() == 32 && is(at(ob("a"), 0), -2.04528, -1.41365) && is(at(ob("a"), -1), 0.80743, -2.34211) && quiet());
    CHECK(scene("        a = Arrow(LEFT*3,RIGHT*3).set_path_arc(1)\n        b = Arrow(LEFT*3,RIGHT*3).set_points_by_ends(LEFT*3,UP*2,buff=0.2)\n        c = Line(LEFT,RIGHT)\n"
                      "        c.set_points_by_ends(RIGHT*3,DOWN*2,path_arc=2)\n        d = DashedLine(LEFT*3,RIGHT*3).set_path_arc(1)\n        e = Line(LEFT,RIGHT)\n"
                      "        e.start = UP\n        e.generate_points()\n        self.add(a, b, c, d, e)\n"));
    CHECK(ob("a")->points.size() == 32 && is(at(ob("a"), 0), -2.77825, -0.11545) && ob("a")->submobjects.size() == 1);
    CHECK(is(at(ob("b"), 0), -2.89565, 0.06957) && is(at(ob("b"), -1), -0.10435, 1.93043));  // (the buff is measured against get_length(), old tip included)
    CHECK(ob("c")->points.size() == 4 && is(at(ob("c"), -1), 0, -2) && ob("d")->points.size() == 32 && ob("d")->submobjects.size() == 60);
    CHECK(is(at(ob("e"), 0), 0, 1) && is(at(ob("e"), -1), 1, 0) && quiet());
    // DashedLine: the number of dashes follows Manim's arithmetic for the shortened line and DashedVMobject's last dash
    CHECK(scene("        a = DashedLine(LEFT*3+UP,RIGHT*3+UP,buff=1)\n        b = DashedLine(LEFT*3,RIGHT*3,dashed_ratio=1)\n        c = DashedLine(LEFT*2,RIGHT*2+UP)\n"
                      "        d = Dot(c.get_projection(UP))\n        e = Dot(c.get_unit_vector())\n        self.add(a, b, c, d, e)\n"));
    CHECK(ob("a")->submobjects.size() == 41 && ob("b")->submobjects.size() == 121);
    CHECK(is(ob("d")->get_center(), 0.11765, 0.52941) && is(ob("e")->get_center(), 0.97014, 0.24254) && quiet());
    // Angle / RightAngle: negative radius, a line turned by PI, parallel lines, get_lines()
    CHECK(scene("        l1 = Line(ORIGIN,RIGHT*2)\n        l2 = Line(ORIGIN,UP*2+RIGHT)\n        l3 = Line(ORIGIN,RIGHT*2).rotate(PI,about_point=ORIGIN)\n"
                      "        a = RightAngle(l1,l2,length=-0.5)\n        b = Angle(l1,l2,radius=-1)\n        c = Angle(l1,l3,radius=1)\n"
                      "        d = Angle(Line(LEFT,RIGHT),Line(LEFT+UP,RIGHT+UP))\n        e = Dot([d.get_value(), 1, 0])\n        a.get_lines().set_color(RED)\n"
                      "        self.add(l1, l2, a, b, c, d, e)\n"));
    CHECK(is(at(ob("a"), 3), -0.72361, -0.44721) && is(at(ob("b"), 0), 1, 0) && ob("c")->points.size() == 32 && ob("d")->points.empty());
    CHECK(is(ob("e")->get_center(), 0, 1) && red(ob("l1")->stroke_color) && red(ob("l2")->stroke_color) && quiet());
    CHECK(scene("        l1 = Line(LEFT*2,RIGHT*2)\n        l2 = Line(ORIGIN,UP*2+RIGHT)\n        for r,o in [(1,False),(1.5,True)]:\n"
                      "            self.add(Angle(l1,l2,radius=r,other_angle=o))\n"));
    {
        int negative = 0;  // (a bool of an unrolled loop is 0 / 1)
        for (auto& [id, m] : info.objects) if (m->type_name == "Angle" && m->attrs.count("angle_value") && m->attrs["angle_value"] < 0) ++negative;
        CHECK(negative == 1);
    }
    // coordinate_label: str() of the floats, no "-0"
    CHECK(scene("        a = Vector([2.7,1])\n        la = a.coordinate_label(integer_labels=False)\n        b = Vector([1,-0.4])\n        lb = b.coordinate_label()\n        self.add(a, la, b, lb)\n"));
    {
        std::string texts;
        for (const char* id : {"la", "lb"}) for (auto* f : ob(id)->family()) if (f->type_name == "MathTex" && !f->tex_string.empty() && f->tex_string.find("array") == std::string::npos) texts += f->tex_string + "|";
        CHECK(texts == "2.7|1.0|1|0|");
    }
    // the script's order: a place read from an object that is made in the same statement; indices worked out; len(); f-strings
    CHECK(computed("        t = Square().scale(0.2).move_to(Line(LEFT,UP*2).get_end())\n        self.add(t)\n"));
    CHECK(info.visible.size() == 1 && is(ob(info.visible[0].c_str())->get_center(), 0, 2) && quiet());
    CHECK(scene("        s = Triangle()\n        v = s.get_vertices()\n        a = Line(v[0],v[(0+1)%3]*2)\n        b = Dot(v[2-1])\n        self.add(s, a, b)\n"));
    CHECK(is(at(ob("a"), -1), -1.73205, -1) && is(ob("b")->get_center(), -0.86603, -0.5) && quiet());
    CHECK(computed("        a = Line(LEFT,RIGHT+UP)\n        b = Arrow(LEFT,RIGHT)\n        self.add(a, Dot([len(a),len(b),0]), Text(f\"{a.get_length():.3f}\"))\n"));
    {
        bool dot = false, text = false;
        for (auto& [id, m] : info.objects) {
            dot |= m->type_name == "Dot" && is(m->get_center(), 1, 2);
            text |= m->type_name == "Text" && m->submobjects.size() == 5;  // "2.236"
        }
        CHECK(dot && text && quiet());
    }
}
