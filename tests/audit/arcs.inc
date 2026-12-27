// Audit against Manim 0.22.1, area "arcs": scenes whose numbers were measured in Manim with tools/compare_scene.py.
// Included into main() of test_core.cpp; use audit_scene(body, pr, info, t, &notes) and CHECK.
{
    mc::Project pr;
    mc::EvalInfo info;
    auto ob = [&](const char* id) -> MobPtr { auto it = info.objects.find(id); return it == info.objects.end() ? nullptr : it->second; };
    auto at = [&](const char* id, size_t k, double x, double y, double z = 0, double tol = 1e-3) {
        auto m = ob(id);
        if (!m || m->points.empty()) return false;
        const Vec3& p = m->points[k >= m->points.size() ? m->points.size() - 1 : k];
        return near(p.x, x, tol) && near(p.y, y, tol) && near(p.z, z, tol);
    };
    auto hex = [](const Color& c) { return c.to_hex(); };
    const size_t last = (size_t)-1;

    // an attribute of an object is a value: keyword, positional, in a list, in arithmetic (arc.py:331-335, 473-502, 1005, 1094-1101)
    CHECK(audit_scene("        b = Square(3)\n        a = Square(side_length=b.width)\n        c = Circle(radius=1.5)\n"
                      "        d = Circle(radius=c.radius / 2).shift(RIGHT * c.radius)\n        x = ArcBetweenPoints(LEFT*2, RIGHT, angle=1)\n"
                      "        f = Circle(radius=x.radius)\n        s = Sector(radius=2, angle=1)\n        g = Circle(radius=s.radius + s.outer_radius)\n"
                      "        u = Annulus(inner_radius=0.5, outer_radius=1.5)\n        h = Circle(radius=u.radius + u.inner_radius)\n"
                      "        k = Arc(radius=2, start_angle=0.5, angle=2, arc_center=[1, 0, 0]).scale(0.5)\n"
                      "        m = Arc(radius=k.radius, start_angle=k.start_angle + k.angle, angle=k.angle, arc_center=k.arc_center)\n"
                      "        e = Dot([c.radius, b.height, 0])\n        q = Square(c.radius)\n        self.add(a, d, f, g, h, m, e, q)\n", pr, info));
    CHECK(info.warnings.empty());
    CHECK(ob("a") && near(ob("a")->width(), 3.0));
    CHECK(ob("d") && near(ob("d")->width(), 1.5) && near(ob("d")->get_center().x, 1.5));
    CHECK(ob("f") && near(ob("f")->width(), 6.25749));                  // ArcBetweenPoints.radius: the distance of the start to the centre
    CHECK(ob("g") && near(ob("g")->width(), 6.0));                      // Sector(radius=2).radius is 1 (Arc's default), outer_radius 2
    CHECK(ob("h") && near(ob("h")->width(), 4.0));                      // Annulus.radius is the outer radius
    CHECK(at("m", 0, -0.60229, 1.19694) && at("m", last, 0.57841, -1.95506));  // scale() leaves radius, angle, arc_center as they were
    CHECK(ob("e") && near(ob("e")->get_center().x, 1.5) && near(ob("e")->get_center().y, 3.0));
    CHECK(ob("q") && near(ob("q")->width(), 1.5));

    // fill_opacity, stroke_width, z_index, color (get_color), fill_color, stroke_color
    CHECK(audit_scene("        a = Square(color=RED, fill_opacity=0.4, fill_color=GREEN, stroke_width=11)\n"
                      "        b = Circle(color=a.color, stroke_width=a.stroke_width)\n"
                      "        c = Circle(color=a.fill_color, stroke_width=a.stroke_width * 3, fill_opacity=a.fill_opacity)\n"
                      "        d = Dot(color=a.stroke_color, z_index=3)\n        e = Line(ORIGIN, RIGHT * d.z_index + UP * a.fill_opacity)\n"
                      "        self.add(a, b, c, d, e)\n", pr, info));
    CHECK(info.warnings.empty());
    CHECK(ob("b") && hex(ob("b")->stroke_color) == "#83C167" && near(ob("b")->stroke_width, 11));
    CHECK(ob("c") && hex(ob("c")->stroke_color) == "#83C167" && near(ob("c")->stroke_width, 33) && near(ob("c")->fill_opacity, 0.4));
    CHECK(ob("d") && hex(ob("d")->fill_color) == "#FC6255");
    CHECK(at("e", last, 3.0, 0.4));

    // num_components reaches Arc.__init__ from every class (4 points per curve, num_components - 1 curves)
    CHECK(audit_scene("        a = Circle(radius=2, num_components=3)\n        b = Dot(num_components=4)\n        c = Ellipse(num_components=5)\n"
                      "        d = ArcBetweenPoints(LEFT, RIGHT*2 + DOWN, angle=2, num_components=3)\n        e = CurvedArrow(LEFT, RIGHT, num_components=3)\n"
                      "        f = AnnotationDot(num_components=3)\n        g = Circle.from_three_points(LEFT, UP, RIGHT, num_components=4)\n"
                      "        self.add(a, b, c, d, e, f, g)\n", pr, info));
    CHECK(ob("a") && ob("a")->points.size() == 8 && at("a", 3, -2, 0));
    CHECK(ob("b") && ob("b")->points.size() == 12 && ob("c") && ob("c")->points.size() == 16);
    CHECK(ob("d") && ob("d")->points.size() == 8 && at("d", 4, 0.22685, -1.31945));
    CHECK(ob("e") && ob("e")->points.size() == 8 && ob("f") && ob("f")->points.size() == 8 && ob("g") && ob("g")->points.size() == 12);

    // TangentialArc: corner multiplies the unit vectors (other values than 1 and -1 move the tangent points)
    CHECK(audit_scene("        l1 = Line(LEFT*2, RIGHT*2)\n        l2 = Line(DOWN*2, UP*2)\n        t = TangentialArc(l1, l2, radius=1, corner=(1.2, 0.9))\n"
                      "        u = TangentialArc(l1, l2, radius=0.7, corner=(-1.1, 1.3))\n        c = Circle(radius=t.radius)\n        self.add(t, u, c)\n", pr, info));
    CHECK(at("t", 0, 0, 0.9) && at("t", last, 1.2, 0) && at("t", 5, 0.05929, 0.62424));
    CHECK(at("u", 0, -0.77, 0) && at("u", last, 0, 0.91));
    CHECK(ob("c") && near(ob("c")->width(), 2.0));

    // positional constructor arguments fill Manim's signature: Circle(radius, color), Dot(point, radius, stroke_width, fill_opacity, color),
    // Annulus(inner, outer, fill_opacity, stroke_width, color), Rectangle(color, height, width), RoundedRectangle(corner_radius),
    // Cross(mobject, stroke_color, stroke_width, scale_factor), ArrowTriangleFilledTip(fill_opacity, stroke_width)
    CHECK(audit_scene("        a = Circle(2, BLUE)\n        b = Dot(UP, 0.3, 2, 0.5, RED)\n        c = Annulus(0.3, 1.6, 0.5, 3, RED)\n"
                      "        d = Rectangle(GREEN, 1, 3)\n        e = ArrowTriangleFilledTip(1, 5)\n        f = RoundedRectangle(0.2, width=3)\n"
                      "        g = Cross(d, BLUE, 3, 0.8)\n        self.add(a, b, c, d, e, f, g)\n", pr, info));
    CHECK(ob("a") && near(ob("a")->width(), 4.0) && hex(ob("a")->stroke_color) == "#58C4DD");
    CHECK(ob("b") && near(ob("b")->width(), 0.6) && near(ob("b")->stroke_width, 2) && near(ob("b")->fill_opacity, 0.5) &&
          hex(ob("b")->fill_color) == "#FC6255" && near(ob("b")->get_center().y, 1.0));
    CHECK(ob("c") && near(ob("c")->width(), 3.2) && near(ob("c")->fill_opacity, 0.5) && near(ob("c")->stroke_width, 3) && hex(ob("c")->fill_color) == "#FC6255");
    CHECK(ob("d") && near(ob("d")->width(), 3.0) && near(ob("d")->height(), 1.0) && hex(ob("d")->stroke_color) == "#83C167");
    CHECK(ob("e") && near(ob("e")->width(), 0.35) && near(ob("e")->fill_opacity, 1.0) && near(ob("e")->stroke_width, 5));
    CHECK(ob("f") && near(ob("f")->width(), 3.0) && near(ob("f")->height(), 2.0) && at("f", 3, 1.5 - 0.2, 1.0, 0, 0.21));
    CHECK(ob("g") && near(ob("g")->width(), 2.4) && !ob("g")->submobjects.empty() && near(ob("g")->submobjects[0]->stroke_width, 3) &&
          hex(ob("g")->submobjects[0]->stroke_color) == "#58C4DD");

    // Circle.surround(mobject, dim_to_match, stretch, buffer_factor); Mobject.surround(mobject, dim_to_match, stretch, buff)
    CHECK(audit_scene("        s = Rectangle(width=3, height=1).shift(RIGHT)\n        a = Circle().surround(s, 1, True, 2)\n"
                      "        b = Circle().surround(s, 0, False, 1.5)\n        c = Square().surround(s, 1, False, 0.3)\n        d = Circle().surround(s)\n"
                      "        self.add(s, a, b, c, d)\n", pr, info));
    CHECK(at("a", 0, 4.16228, 0) && at("b", 0, 3.37171, 0) && at("c", 0, 1.65, 0.65) && at("d", 0, 2.89737, 0));

    // Wiggle: every member is scaled and rotated with its submobjects about the centre of the whole, which the frame before left
    CHECK(audit_scene("        a = VGroup(Square(), Circle().shift(RIGHT*2+UP))\n        self.add(a)\n        self.play(Wiggle(a))\n", pr, info, 1.0));
    CHECK(ob("a") && ob("a")->submobjects.size() == 2 && near(ob("a")->submobjects[0]->points[0].x, 0.99099) &&
          near(ob("a")->submobjects[0]->points[0].y, 1.03953) && near(ob("a")->submobjects[1]->points[0].x, 3.21045) &&
          near(ob("a")->submobjects[1]->points[0].y, 1.05802));
    CHECK(audit_scene("        a = Arrow(LEFT*2, RIGHT*2 + UP)\n        self.add(a)\n        self.play(Wiggle(a, scale_value=1.5, rotation_angle=0.3), run_time=1)\n",
                      pr, info, 0.5));
    CHECK(at("a", 0, -2.7552, -0.37842) && ob("a") && !ob("a")->submobjects.empty() && near(ob("a")->submobjects[0]->points[0].x, 2.63619) &&
          near(ob("a")->submobjects[0]->points[0].y, 0.99204) && near(ob("a")->stroke_width, 6));
    CHECK(audit_scene("        a = VGroup(Square(), Circle().shift(RIGHT*2+UP))\n        self.add(a)\n        self.play(Wiggle(a))\n", pr, info, 2.5));
    CHECK(ob("a") && near(ob("a")->submobjects[0]->points[0].x, 1.0, 1e-9) && near(ob("a")->submobjects[1]->points[0].x, 3.0, 1e-9));  // back at the start

    // ArcPolygon: arc_config as dict(...), as a | b, with num_components; an arc with angle 0 is a straight line
    CHECK(audit_scene("        conf = {'radius': 1.5, 'color': RED}\n"
                      "        a = ArcPolygon([-3, 0, 0], [-2, 0, 0], [-2, 2, 0], arc_config=[{'angle': 0}, conf | {'radius': 3}, dict(angle=1, num_components=3)])\n"
                      "        self.add(a)\n", pr, info));
    CHECK(info.warnings.empty());
    CHECK(ob("a") && ob("a")->submobjects.size() == 3 && ob("a")->points.size() == 44);
    if (ob("a") && ob("a")->submobjects.size() == 3) {
        auto& s = ob("a")->submobjects;
        CHECK(s[0]->points.size() == 4 && s[1]->points.size() == 32 && s[2]->points.size() == 8);
        CHECK(hex(s[1]->stroke_color) == "#FC6255" && hex(s[0]->stroke_color) == "#FFFFFF");
        CHECK(near(s[1]->points[5].x, -1.90392) && near(s[1]->points[5].y, 0.32585) && near(s[2]->points[4].x, -2.75534) && near(s[2]->points[4].y, 1.12767));
    }

    // a constructor written inside a method call that is a step (after the timeline began): the step names the object
    CHECK(audit_scene("        c = Circle(radius=2)\n        self.add(c)\n        self.wait(0.1)\n        c.add(Dot(c.point_at_angle(1)))\n        self.wait(0.1)\n",
                      pr, info, 0.15));
    CHECK(info.warnings.empty());
    CHECK(ob("c") && ob("c")->submobjects.size() == 1 && near(ob("c")->submobjects[0]->get_center().x, 1.07911) &&
          near(ob("c")->submobjects[0]->get_center().y, 1.68391));

    // get_first_handle / get_last_handle (arc.py:274-285); ArcBetweenPoints between points at different z (Arc(start_angle=0), turned)
    CHECK(audit_scene("        a = Arc(radius=2, angle=1.7)\n        b = Dot(a.get_first_handle())\n        c = Dot(a.get_last_handle())\n"
                      "        d = ArcBetweenPoints([0, 0, 0], [1, 1, 1])\n        e = Line([0, -2, 0], [2, -1, 1], path_arc=2)\n        self.add(a, b, c, d, e)\n", pr, info));
    CHECK(ob("b") && near(ob("b")->get_center().x, 2.0) && near(ob("b")->get_center().y, 0.1418));
    CHECK(ob("c") && near(ob("c")->get_center().x, -0.11707) && near(ob("c")->get_center().y, 2.0016));
    CHECK(at("d", 17, 0.83798, 0.42376, 0.37722) && at("e", 9, 0.83414, -2.04538, -0.07108));

    // DrawBorderThenFill / Write: a member with points gives its stroke colour to its submobjects for the outline (creation.py:257-269)
    CHECK(audit_scene("        a = Square(color=BLUE, fill_opacity=0.5)\n        b = Circle(radius=0.5, color=RED, fill_opacity=0.5)\n        a.add(b)\n"
                      "        self.play(DrawBorderThenFill(a), run_time=1)\n", pr, info, 0.2));
    CHECK(ob("a") && ob("a")->submobjects.size() == 1 && hex(ob("a")->submobjects[0]->stroke_color) == "#58C4DD" &&
          near(ob("a")->submobjects[0]->stroke_width, 2) && near(ob("a")->submobjects[0]->fill_opacity, 0));
    CHECK(audit_scene("        a = Square(color=BLUE, fill_opacity=0.5)\n        b = Circle(radius=0.5, color=RED, fill_opacity=0.5)\n        a.add(b)\n"
                      "        self.play(DrawBorderThenFill(a), run_time=1)\n", pr, info, 1.0));
    CHECK(ob("a") && ob("a")->submobjects.size() == 1 && near(ob("a")->submobjects[0]->stroke_color.r, 0.98824) &&
          near(ob("a")->submobjects[0]->stroke_color.b, 0.33333) && near(ob("a")->submobjects[0]->stroke_width, 4) && near(ob("a")->submobjects[0]->fill_opacity, 0.5));

    // the runner: point_at_angle inside a class of the script, Circle.from_three_points, s, e = get_start_and_end(), arc attributes in a list
    {
        FlatScript flat;
        std::string why;
        std::vector<std::string> said;
        const std::string script = "from manim import *\n\nclass Wheel(Circle):\n    def __init__(self, n=5, **kwargs):\n"
                                   "        super().__init__(radius=2, **kwargs)\n        for k in range(n):\n"
                                   "            self.add(Dot(self.point_at_angle(k * TAU / n)))\n\nclass A(Scene):\n    def construct(self):\n"
                                   "        w = Wheel(4)\n        p, q, r = Dot(LEFT), Dot(UP*2), Dot(RIGHT*2+DOWN)\n"
                                   "        c = Circle.from_three_points(p.get_center(), q.get_center(), r.get_center())\n"
                                   "        a = Arc(radius=2, angle=1.5)\n        s, e = a.get_start_and_end()\n        l = Line(s, e)\n"
                                   "        d = Dot([a.radius, a.angle, 0])\n        self.add(w, c, l, d)\n";
        CHECK(run_script(script, "", "", flat, why));
        CHECK(flat.code.find("circle_2 = Circle.from_three_points(") != std::string::npos && flat.code.find("circle_1.point_at_angle(") != std::string::npos);
        pr = mc::Project();
        info = mc::EvalInfo();
        CHECK(mc::Project::from_python(flat.code, pr, &said));
        mc::evaluate(pr, 0, &info);
        CHECK(info.warnings.empty());
        CHECK(ob("circle_1") && ob("circle_1")->submobjects.size() == 4 && near(ob("circle_1")->submobjects[1]->get_center().y, 2.0));
        CHECK(at("circle_2", 0, 2.60679, 0.35714));
        CHECK(at("line_1", 0, 2, 0) && at("line_1", last, 0.14147, 1.99499));
        CHECK(ob("dot_8") && near(ob("dot_8")->get_center().x, 2.0) && near(ob("dot_8")->get_center().y, 1.5));
    }
}
