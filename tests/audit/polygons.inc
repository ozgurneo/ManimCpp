// Audit against Manim 0.22.1, area "polygons": scenes whose numbers were measured in Manim with tools/compare_scene.py.
// Included into main() of test_core.cpp; use audit_scene(body, pr, info, t, &notes) and CHECK.
{
    mc::Project pr; mc::EvalInfo info;
    auto& o = info.objects;
    // RoundedRectangle: corner_radius is the first argument and may be a list; the grid steps go on to Rectangle
    CHECK(audit_scene("        a = RoundedRectangle(corner_radius=[0.1, 0.5, 0.9, 0.2])\n        b = RoundedRectangle(0.2, width=3)\n"
                      "        c = RoundedRectangle([0, 0, 0, 0], height=1, width=2)\n"
                      "        d = RoundedRectangle(corner_radius=0.3, grid_xstep=1, grid_ystep=0.5)\n        self.add(a, b, c, d)\n", pr, info));
    CHECK(o["a"] && o["a"]->points.size() == 32 && near(o["a"]->points[0].y, 0.8, 1e-6) && near(o["a"]->points[3].x, 1.8, 1e-6));  // 0.2 at UR, 0.1 at UL
    CHECK(o["a"] && near(o["a"]->points[7].x, -1.9, 1e-6));
    CHECK(o["b"] && near(o["b"]->points[0].y, 0.8, 1e-6) && near(o["b"]->width(), 3, 1e-6));
    CHECK(o["c"] && o["c"]->points.size() == 32);  // a list of zeros still rounds (arcs of length 0)
    CHECK(o["d"] && o["d"]->submobjects.size() == 1 && o["d"]->submobjects[0]->submobjects.size() == 2 && o["d"]->submobjects[0]->submobjects[0]->submobjects.size() == 3);
    // SurroundingRectangle / BackgroundRectangle: a list of radii, grid lines in the colour of the rectangle, no mobject at all
    CHECK(audit_scene("        a = SurroundingRectangle(Square(), corner_radius=[0.1, 0.4])\n"
                      "        b = SurroundingRectangle(Circle(), buff=0.5, grid_xstep=0.5, grid_ystep=1, color=GREEN)\n"
                      "        e = BackgroundRectangle(Circle(), grid_xstep=0.5, color=BLUE)\n"
                      "        f = SurroundingRectangle(buff=0.5)\n        self.add(a, b, e, f)\n", pr, info));
    CHECK(o["a"] && o["a"]->points.size() == 32);
    CHECK(o["b"] && o["b"]->submobjects.size() == 1 && o["b"]->submobjects[0]->submobjects.size() == 2 && o["b"]->submobjects[0]->submobjects[0]->submobjects.size() == 5);
    if (o["b"] && !o["b"]->submobjects.empty()) { auto* l = o["b"]->submobjects[0]->family().back(); CHECK(near(l->stroke_color.g, 0.757, 0.01) && near(l->stroke_width, 4)); }
    if (o["e"] && !o["e"]->submobjects.empty()) { auto* l = o["e"]->submobjects[0]->family().back(); CHECK(near(l->stroke_color.b, 0.867, 0.01) && near(l->stroke_width, 4) && near(l->stroke_opacity, 1)); }
    CHECK(o["e"] && near(o["e"]->stroke_width, 0) && near(o["e"]->fill_opacity, 0.75));
    CHECK(o["f"] && o["f"]->points.size() == 16 && near(o["f"]->width(), 1, 1e-6) && near(o["f"]->get_center().x, 0, 1e-6));
    // Rectangle: the style keywords stay on the outline, the grid lines only take `color`; Rectangle(color, height, width, ..)
    CHECK(audit_scene("        a = Rectangle(width=2, height=1, grid_ystep=0.3, stroke_color=YELLOW, stroke_width=10, stroke_opacity=0.5, fill_color=GREEN, fill_opacity=0.5)\n"
                      "        b = Square(grid_xstep=0.5, color=RED, stroke_width=8, fill_opacity=0.3)\n"
                      "        c = Rectangle(RED, 3, 4, 0.7, 0.9)\n        self.add(a, b, c)\n", pr, info));
    if (o["a"] && !o["a"]->submobjects.empty()) {
        auto* l = o["a"]->submobjects[0]->family().back();
        CHECK(near(l->stroke_width, 4) && near(l->stroke_opacity, 1) && near(l->fill_opacity, 0) && near(l->stroke_color.b, 1, 0.01));
        CHECK(near(o["a"]->stroke_width, 10) && near(o["a"]->fill_opacity, 0.5));
    } else CHECK(false);
    if (o["b"] && !o["b"]->submobjects.empty()) { auto* l = o["b"]->submobjects[0]->family().back(); CHECK(near(l->stroke_width, 4) && near(l->fill_opacity, 0) && near(l->stroke_color.g, 0.384, 0.01)); } else CHECK(false);
    CHECK(o["c"] && near(o["c"]->height(), 3, 1e-6) && near(o["c"]->width(), 4, 1e-6) && near(o["c"]->stroke_color.g, 0.384, 0.01) && o["c"]->submobjects.size() == 1);
    // Cross: the keywords style the group, only set_stroke(stroke_color, stroke_width) reaches the lines; Cross(mobject, stroke_color, stroke_width, scale_factor)
    CHECK(audit_scene("        a = Cross(stroke_opacity=0.5)\n        b = Cross(Square(), fill_opacity=0.4, color=BLUE)\n"
                      "        c = Cross(Square(), GREEN, 10, 1.5)\n        self.add(a, b, c)\n", pr, info));
    CHECK(o["a"] && o["a"]->submobjects.size() == 2 && near(o["a"]->submobjects[0]->stroke_opacity, 1));
    CHECK(o["b"] && o["b"]->submobjects.size() == 2 && near(o["b"]->submobjects[0]->fill_opacity, 0) && near(o["b"]->submobjects[0]->stroke_color.r, 0.988, 0.01));  // RED
    CHECK(o["c"] && o["c"]->submobjects.size() == 2 && near(o["c"]->submobjects[1]->stroke_width, 10) && near(o["c"]->submobjects[1]->stroke_color.g, 0.757, 0.01) && near(o["c"]->width(), 3, 1e-6));
    // vertex numbers and densities are not limited: a 2-gon, single points, a negative density
    CHECK(audit_scene("        a = RegularPolygon(2)\n        b = RegularPolygram(5, density=-2)\n        c = Star(2, inner_radius=0.2)\n        d = RegularPolygon(1)\n"
                      "        e = RegularPolygram(4, density=4)\n        f = RegularPolygram(6, density=0)\n        g = Star(1, inner_radius=0.5)\n"
                      "        self.add(a, b, c, d, e, f, g)\n", pr, info));
    CHECK(o["a"] && o["a"]->points.size() == 8 && near(o["a"]->points[0].x, 1, 1e-6) && near(o["a"]->points[4].x, -1, 1e-6));
    CHECK(o["b"] && o["b"]->points.size() == 20 && near(o["b"]->points[4].x, 0.587785, 1e-5) && near(o["b"]->points[4].y, -0.809017, 1e-5));  // the first step goes to the right
    CHECK(o["c"] && o["c"]->points.size() == 16 && o["d"] && o["d"]->points.size() == 4 && o["e"] && o["e"]->points.size() == 16);
    CHECK(o["f"] && o["f"]->points.size() == 24 && o["g"] && o["g"]->points.size() == 8);
    // Star: a negative inner radius is used as it is; start_angle=None is 0 for even n and TAU / 4 for odd n
    CHECK(audit_scene("        a = Star(5, inner_radius=-0.5)\n        b = Star(6, start_angle=None)\n        c = Star(7, start_angle=None)\n        d = Star(6)\n"
                      "        self.add(a, b, c, d)\n", pr, info));
    CHECK(o["a"] && near(o["a"]->points[4].x, 0.293893, 1e-5) && near(o["a"]->points[4].y, -0.404508, 1e-5));
    CHECK(o["b"] && near(o["b"]->points[0].x, 1, 1e-6) && near(o["b"]->points[0].y, 0, 1e-6));
    CHECK(o["c"] && near(o["c"]->points[0].x, 0, 1e-6) && near(o["c"]->points[0].y, 1, 1e-6));
    CHECK(o["d"] && near(o["d"]->points[0].x, 0, 1e-6) && near(o["d"]->points[0].y, 1, 1e-6));
    // Polygram() has no points, a vertex group of one point is a line from the point to itself
    CHECK(audit_scene("        a = Polygram()\n        b = Polygon(UP)\n        c = Polygram([UP], [LEFT, RIGHT])\n        self.add(a, b, c)\n", pr, info));
    CHECK(o["a"] && o["a"]->points.empty() && o["b"] && o["b"]->points.size() == 4 && near(o["b"]->points[3].y, 1, 1e-6) && o["c"] && o["c"]->points.size() == 12);
    // Boolean operations as pathops does them (points measured in Manim): the closing line of length 0, sides that go on
    // straight are one line, the contour starts at the first point of an operand that is one of its vertices
    auto anchors = [](const mc::MobPtr& m) { std::vector<mc::Vec3> a; if (m) for (size_t i = 0; i < m->points.size(); i += 4) a.push_back(m->points[i]); return a; };
    auto at = [](const std::vector<mc::Vec3>& a, size_t i, double x, double y) { return i < a.size() && near(a[i].x, x, 1e-3) && near(a[i].y, y, 1e-3); };
    CHECK(audit_scene("        a = Union(Square(), Circle().shift(RIGHT))\n        b = Difference(Square(), Square().shift(RIGHT+UP*0.5))\n"
                      "        c = Union(Square(), Square().shift(RIGHT+UP*0.5))\n        d = Union(Square(), Square().shift(2*RIGHT))\n"
                      "        e = Union(Square().shift(OUT), Circle())\n        f = Difference(Square(side_length=3), Circle())\n"
                      "        g = Exclusion(Circle(), Circle().shift(RIGHT))\n        self.add(a, b, c, d, e, f, g)\n", pr, info));
    { auto a = anchors(o["a"]); CHECK(a.size() == 8 && at(a, 0, 1, 1) && at(a, 1, -1, 1) && at(a, 4, 1.7071, -0.7071) && at(a, 7, 1, 1)); }  // 3 sides, 4 arcs, the closing line
    { auto a = anchors(o["b"]); CHECK(a.size() == 7 && at(a, 0, 1, -0.5) && at(a, 1, 0, -0.5) && at(a, 2, 0, 1) && at(a, 6, 1, -0.5)); }
    { auto a = anchors(o["c"]); CHECK(a.size() == 8 && at(a, 0, 2, 1.5) && at(a, 1, 0, 1.5) && at(a, 7, 2, -0.5)); }  // starts at the second square's first point
    { auto a = anchors(o["d"]); CHECK(a.size() == 4 && at(a, 0, 3, 1) && at(a, 1, -1, 1) && at(a, 3, 3, -1)); }       // the shared side is gone, the long sides are one line
    { auto a = anchors(o["e"]); CHECK(a.size() == 4 && at(a, 0, 1, 1) && at(a, 1, -1, 1) && o["e"] && near(o["e"]->points[0].z, 0)); }  // the circle touches the sides: no cut there
    { auto a = anchors(o["f"]); CHECK(a.size() == 13 && at(a, 0, 1.5, 1.5) && at(a, 4, 1, 0) && at(a, 5, 0.7071, -0.7071) && at(a, 12, 1, 0)); }  // the hole runs clockwise
    { auto a = anchors(o["g"]); CHECK(a.size() == 22 && at(a, 0, 1, 0) && at(a, 1, 0.7071, -0.7071) && at(a, 2, 0.5, -0.866) && at(a, 11, 0.5, 0.866) && at(a, 12, 0, 1)); }
    // shapes that cross themselves are filled by the non-zero rule: only the outline of a polygram is left
    CHECK(audit_scene("        a = Union(RegularPolygram(6, radius=2), Star(outer_radius=1.5))\n        b = Intersection(RegularPolygram(5, radius=2), Circle())\n"
                      "        c = Intersection(RegularPolygram(6, radius=2), Square(side_length=2.2))\n        d = Union(RegularPolygram(5, radius=2), Circle(radius=0.3).shift(3*RIGHT))\n"
                      "        self.add(a, b, c, d)\n", pr, info));
    { auto a = anchors(o["a"]); CHECK(a.size() == 24 && at(a, 0, 0, 2) && at(a, 1, -0.5774, 1)); }
    { auto a = anchors(o["b"]); CHECK(a.size() == 21 && at(a, 0, 1, 0) && at(a, 1, 0.7861, 0.618)); }
    { auto a = anchors(o["c"]); CHECK(a.size() == 13 && at(a, 0, 0.5196, 1.1) && at(a, 1, -0.5196, 1.1)); }
    { auto a = anchors(o["d"]); CHECK(a.size() == 19 && at(a, 0, 0, 2) && at(a, 1, -0.449, 0.618) && at(a, 2, -1.9021, 0.618) && at(a, 10, 3.3, 0)); }
    // a contour without an area (a Line) is dropped; Exclusion drops a shared side; opposite directions make Union leave the overlap empty
    CHECK(audit_scene("        a = Union(Line(2*LEFT, 2*RIGHT), Square())\n        b = Difference(Square(), Line(2*LEFT, 2*RIGHT))\n"
                      "        c = Intersection(Line(2*LEFT, 2*RIGHT), Square())\n        d = Exclusion(Square(), Square().shift(2*RIGHT))\n"
                      "        e = Exclusion(Polygon([-1,0,0],[1,0,0],[0,1,0]), Polygon([-1,0,0],[1,0,0],[0,-1,0]))\n"
                      "        f = Union(Square().reverse_direction(), Circle().shift(RIGHT*0.7+UP*0.3))\n"
                      "        g = Difference(Square(), Arc(angle=PI).shift(0.5*DOWN))\n        self.add(a, b, c, d, e, f, g)\n", pr, info));
    CHECK(o["a"] && o["a"]->points.size() == 16 && o["b"] && o["b"]->points.size() == 16 && o["c"] && o["c"]->points.empty());
    { auto a = anchors(o["d"]); CHECK(a.size() == 4 && at(a, 0, 3, 1) && at(a, 1, -1, 1)); }
    { auto a = anchors(o["e"]); CHECK(a.size() == 4 && at(a, 0, -1, 0) && at(a, 1, 0, -1) && at(a, 2, 1, 0) && at(a, 3, 0, 1)); }
    CHECK(o["f"] && o["f"]->points.size() == 68);  // two contours (17 curves), as for Exclusion
    { auto a = anchors(o["g"]); CHECK(a.size() == 14 && at(a, 0, 1, 1) && at(a, 4, 1, -0.5) && at(a, 5, -1, -0.5) && at(a, 6, -0.9239, -0.1173)); }  // an open path counts as closed; the hole touches the outline and stays a contour
    // parts that are attributes in Manim: grid_lines[i], LabeledLine.label and the parts of a Label, tip / start_tip, background_rectangle
    CHECK(audit_scene("        a = Rectangle(width=3, height=3, grid_xstep=1, grid_ystep=1)\n        a.grid_lines[0].set_color(RED)\n        a.grid_lines[1][0].set_color(BLUE)\n"
                      "        l = LabeledLine(Text(\"a\"), start=2*LEFT, end=2*RIGHT)\n        l.label.set_color(RED)\n        l.label.frame.set_stroke(YELLOW, 4)\n"
                      "        k = Label(Text(\"c\"))\n        f = k.frame.copy().shift(2*RIGHT)\n"
                      "        w = Arrow(LEFT, RIGHT)\n        sr = SurroundingRectangle(w.tip)\n        dw = Dot().next_to(w.tip, UP)\n"
                      "        b = DoubleArrow(2*LEFT+2*UP, 2*RIGHT+2*UP)\n        b.start_tip.set_color(RED)\n        b.tip.set_color(GREEN)\n"
                      "        self.add(a, l, k, f, w, sr, dw, b)\n", pr, info));
    if (o["a"] && o["a"]->submobjects.size() == 1 && o["a"]->submobjects[0]->submobjects.size() == 2) {
        auto& g = o["a"]->submobjects[0]->submobjects;
        CHECK(near(g[0]->submobjects[0]->stroke_color.g, 0.384, 0.01) && near(g[0]->submobjects[1]->stroke_color.g, 0.384, 0.01));  // RED
        CHECK(near(g[1]->submobjects[0]->stroke_color.b, 0.867, 0.01) && near(g[1]->submobjects[1]->stroke_color.b, 1, 0.01));     // BLUE, WHITE
    } else CHECK(false);
    if (o["l"] && !o["l"]->submobjects.empty() && o["l"]->submobjects.back()->submobjects.size() == 3) {
        auto& lab = o["l"]->submobjects.back()->submobjects;  // background_rect, rendered_label, frame
        CHECK(near(lab[0]->fill_color.g, 0.384, 0.01) && lab[2]->stroke_color.b < 0.6 && lab[2]->stroke_color.g > 0.8 && near(lab[2]->stroke_width, 4));
        CHECK(near(o["l"]->stroke_color.g, 1, 0.01));  // the line itself stays white
    } else CHECK(false);
    CHECK(o["f"] && o["f"]->points.size() == 16 && o["k"] && near(o["f"]->get_center().x - o["k"]->get_center().x, 2, 1e-6) && near(o["f"]->stroke_width, 0.5));
    CHECK(o["sr"] && near(o["sr"]->width(), 0.55, 1e-3) && near(o["sr"]->height(), 0.55, 1e-3) && near(o["sr"]->get_center().x, 0.575, 1e-3));  // (Manim: the tip is 0.35 x 0.35)
    CHECK(o["dw"] && near(o["dw"]->get_center().x, 0.575, 1e-3) && near(o["dw"]->get_center().y, 0.505, 1e-3));
    if (o["b"] && o["b"]->submobjects.size() == 2) {
        bool red = false, green = false;
        for (auto& tip : o["b"]->submobjects) {
            if (near(tip->fill_color.g, 0.384, 0.01)) red = tip->get_center().x < 0;      // the start tip is on the left
            if (near(tip->fill_color.g, 0.757, 0.01)) green = tip->get_center().x > 0;
        }
        CHECK(red && green);
    } else CHECK(false);
    // add_background_rectangle hands buff, stroke_width, stroke_opacity and corner_radius on to BackgroundRectangle
    CHECK(audit_scene("        t = Square().add_background_rectangle(color=RED, opacity=0.4, buff=0.2)\n"
                      "        u = Circle().add_background_rectangle(buff=(0.3, 0.1), stroke_width=4, stroke_opacity=1, corner_radius=0.2, color=BLUE)\n"
                      "        w = u.background_rectangle.copy().shift(6*LEFT)\n        self.add(t, u, w)\n", pr, info));
    if (o["t"] && !o["t"]->submobjects.empty()) {
        auto& r = o["t"]->submobjects[0];
        CHECK(near(r->width(), 2.4, 1e-6) && near(r->fill_opacity, 0.4) && near(r->fill_color.g, 0.384, 0.01) && near(r->stroke_width, 0));
    } else CHECK(false);
    CHECK(o["w"] && o["w"]->points.size() == 32 && near(o["w"]->width(), 2.6, 1e-6) && near(o["w"]->height(), 2.2, 1e-6) && near(o["w"]->stroke_width, 4) &&
          near(o["w"]->stroke_opacity, 1) && near(o["w"]->get_center().x, -6, 1e-6));
    // attributes: start_angle (after the default was chosen), buff, corner_radius; side_length += / /= goes through the setter
    CHECK(audit_scene("        a = RegularPolygram(5, radius=2)\n        r = SurroundingRectangle(a, buff=0.3)\n        s = Star(6, start_angle=None)\n"
                      "        q = RoundedRectangle(corner_radius=0.7)\n        d1 = Dot(RIGHT*a.start_angle)\n        d2 = Dot(UP*r.buff)\n"
                      "        d3 = Dot(LEFT*s.start_angle+DOWN)\n        d4 = Dot(DOWN*q.corner_radius)\n"
                      "        b = Square()\n        b.side_length /= 2\n        c = Square()\n        c.side_length += 1\n"
                      "        self.add(a, r, s, q, d1, d2, d3, d4, b, c)\n", pr, info));
    CHECK(o["d1"] && near(o["d1"]->get_center().x, TAU / 4, 1e-6) && o["d2"] && near(o["d2"]->get_center().y, 0.3, 1e-6));
    CHECK(o["d3"] && near(o["d3"]->get_center().x, 0, 1e-6) && near(o["d3"]->get_center().y, -1, 1e-6) && o["d4"] && near(o["d4"]->get_center().y, -0.7, 1e-6));
    CHECK(o["b"] && near(o["b"]->width(), 1, 1e-6) && o["c"] && near(o["c"]->width(), 3, 1e-6));
    // BackgroundRectangle.set_style(fill_opacity, **kwargs): black, stroke width 0, that opacity; the other keywords are dropped
    CHECK(audit_scene("        q = BackgroundRectangle(Circle(), color=RED, stroke_width=6)\n        q.set_style(fill_opacity=0.4, stroke_width=5, fill_color=YELLOW)\n"
                      "        r = BackgroundRectangle(Circle(), color=RED)\n        r.set_style(0.9)\n        self.add(q, r)\n", pr, info));
    CHECK(o["q"] && near(o["q"]->fill_opacity, 0.4) && near(o["q"]->fill_color.r, 0) && near(o["q"]->fill_color.g, 0) && near(o["q"]->stroke_width, 0) &&
          near(o["q"]->stroke_color.r, 0));
    CHECK(o["r"] && near(o["r"]->fill_opacity, 0.9) && near(o["r"]->fill_color.r, 0));
    // A BackgroundRectangle without a colour takes config.background_color, not the camera's: black unless the script sets it.
    // In construct() the line changes only those rectangles (the camera has its colour already); at module level both.
    CHECK(audit_scene("        self.camera.background_color = BLUE_E\n        q = BackgroundRectangle(Circle())\n        self.add(q)\n", pr, info));
    CHECK(o["q"] && near(o["q"]->fill_color.r, 0) && near(o["q"]->fill_color.b, 0) && pr.background != "#000000" && pr.config_background.empty());
    CHECK(audit_scene("        config.background_color = WHITE\n        q = BackgroundRectangle(Circle())\n        self.add(q)\n", pr, info));
    CHECK(o["q"] && near(o["q"]->fill_color.r, 1) && near(o["q"]->fill_color.b, 1) && pr.background == "#000000");
    {
        Project two;
        CHECK(Project::from_python(select_python_scene("from manim import *\nconfig.background_color = WHITE\n\nclass B(Scene):\n    def construct(self):\n"
                                   "        config.background_color = RED\n        self.add(Square())\n\n"
                                   "class A(Scene):\n    def construct(self):\n        self.add(BackgroundRectangle(Circle()))\n", "A"), two));
        CHECK(two.config_background == two.background && parse_color(two.background).g > 0.99);  // the line in B's construct() is not run for A
        Project back;
        CHECK(Project::from_python(two.to_python(), back) && back.config_background == two.config_background && back.background == two.background);
    }
    // Label: box_config is BackgroundRectangle's keywords, frame_config SurroundingRectangle's; the values are Python (constants, products, pairs)
    {
        std::vector<std::string> notes;
        CHECK(audit_scene("        t = Text(\"q\")\n"
                          "        a = Label(t, box_config={\"buff\": MED_SMALL_BUFF, \"corner_radius\": 0.1, \"fill_color\": ManimColor(\"#00ff00\"), \"fill_opacity\": 2*0.25},\n"
                          "                  frame_config={\"stroke_color\": RED, \"stroke_width\": DEFAULT_STROKE_WIDTH+1, \"buff\": (0.4, 0.1), \"sheen\": 1})\n"
                          "        self.add(a)\n", pr, info, 0, &notes));
        if (o["a"] && o["a"]->submobjects.size() == 3) {
            auto& box = o["a"]->submobjects[0]; auto& lab = o["a"]->submobjects[1]; auto& frame = o["a"]->submobjects[2];
            CHECK(near(box->width(), lab->width() + 0.5, 1e-6) && near(box->height(), lab->height() + 0.5, 1e-6) && box->points.size() == 32);
            CHECK(near(box->fill_color.g, 1) && near(box->fill_color.r, 0) && near(box->fill_opacity, 0.5));
            CHECK(near(frame->width(), lab->width() + 0.8, 1e-6) && near(frame->height(), lab->height() + 0.2, 1e-6) && near(frame->stroke_width, 5));
            CHECK(near(frame->stroke_color.g, 0.384, 0.01) && near(frame->stroke_color.r, 0.988, 0.01));
        } else CHECK(false);
        bool told = false;
        for (auto& w : info.warnings) told |= w.find("'sheen'") != std::string::npos;  // a key that is not read is named
        CHECK(told);
    }
    // A loop over get_vertices() runs over every vertex (the runner asks the engine how many there are), len() of it too;
    // Polygram.get_vertex_groups(); a starred expression in brackets is computed, not read as a tuple
    {
        FlatScript flat;
        std::string why;
        Project made;
        EvalInfo got;
        CHECK(run_script("from manim import *\nclass A(Scene):\n    def construct(self):\n        p = Star()\n"
                         "        dots = VGroup(*[Dot(v) for v in p.get_vertices()])\n        n = Dot(RIGHT * len(Square().get_vertices()))\n"
                         "        q = Polygram([ORIGIN, RIGHT, UP], [LEFT, LEFT + UP, 2 * LEFT])\n"
                         "        for g in q.get_vertex_groups():\n            self.add(Polygon(*g).shift(DOWN))\n"
                         "        t = Polygon(*(np.array([[0, 0, 0], [2, 0, 0], [0, 2, 0]]) - 1))\n"
                         "        self.add(p, dots, n, q, t)\n", "", "", flat, why));
        CHECK(Project::from_python(flat.code, made));
        evaluate(made, 0, &got);
        auto& g = got.objects;
        CHECK(g["vgroup_1"] && g["vgroup_1"]->submobjects.size() == 10 && g["star_1"] &&
              approx(g["vgroup_1"]->submobjects[7]->get_center(), g["star_1"]->points[28], 1e-9));
        CHECK(g["dot_11"] && near(g["dot_11"]->get_center().x, 4, 1e-9));
        CHECK(g["polygon_1"] && g["polygon_1"]->points.size() == 12 && g["polygon_2"] && g["polygon_2"]->points.size() == 12 &&
              near(g["polygon_2"]->points[8].x, -2, 1e-9) && near(g["polygon_2"]->points[8].y, -1, 1e-9));
        CHECK(g["polygon_3"] && g["polygon_3"]->points.size() == 12 && near(g["polygon_3"]->points[4].x, 1, 1e-9) && near(g["polygon_3"]->points[0].z, -1, 1e-9));
    }
    CHECK(audit_scene("        p = Polygram([ORIGIN, RIGHT, UP], [LEFT, LEFT + UP, 2 * LEFT])\n        a = Polygon(*p.get_vertex_groups()[1])\n"
                      "        d = Dot(p.get_vertex_groups()[1][2])\n        t = ValueTracker(len(p.get_vertices()) + 0.5)\n        self.add(p, a, d, t)\n", pr, info));
    CHECK(o["a"] && o["a"]->points.size() == 12 && near(o["a"]->points[4].y, 1, 1e-9) && o["d"] && near(o["d"]->get_center().x, -2, 1e-9));
    CHECK(o["t"] && !o["t"]->points.empty() && near(o["t"]->points[0].x, 6.5, 1e-9));
    // ConvexHull is Manim's QuickHull: a point nearer to a side than the tolerance is no vertex; of points on one line the
    // ones the first triangle took stay (vertex numbers measured in Manim; its start and direction change with the hash seed)
    CHECK(ConvexHull({{0, 0, 0}, {2, 0, 0}, {2, 2, 0}, {0, 2, 0}, {1, 2.3, 0}}, 0.5)->num_curves() == 4);
    CHECK(ConvexHull({{0, 0, 0}, {2, 0, 0}, {2, 2, 0}, {0, 2, 0}, {1, 2.3, 0}})->num_curves() == 5);
    CHECK(ConvexHull({{-1, -1, 0}, {0, -1, 0}, {1, -1, 0}, {1, 0, 0}, {1, 1, 0}, {0, 1, 0}, {-1, 1, 0}, {-1, 0, 0}})->num_curves() == 6);
    CHECK(ConvexHull({{0, 0, 0}, {1, 0, 0}, {2, 0, 0}, {2, 2, 0}, {0, 2, 0}, {1, 1, 0}})->num_curves() == 5);
    CHECK(ConvexHull({{0, 0, 0}, {0, 0, 0}, {2, 0, 0}, {2, 0, 0}, {1, 2, 0}, {1, 0.5, 0}})->num_curves() == 3);
    CHECK(audit_scene("        h = ConvexHull([0, 0, 0], [2, 0, 0], [2, 2, 0], [0, 2, 0], [1, 2.3, 0], tolerance=0.5)\n        self.add(h)\n", pr, info));
    CHECK(o["h"] && o["h"]->points.size() == 16 && near(o["h"]->height(), 2, 1e-9));
}
