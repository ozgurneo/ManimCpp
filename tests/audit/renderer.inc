// Audit against Manim 0.22.1, area "renderer": scenes whose numbers were measured in Manim with tools/compare_scene.py.
// Included into main() of test_core.cpp; use audit_scene(body, pr, info, t, &notes) and CHECK.
{
    mc::Project pr;
    mc::EvalInfo info;
    // the pixel (BGRA bytes as 0xAARRGGBB) of the scene's picture at a place
    auto pixel = [&](double x, double y, int w = 192, int h = 108) -> uint32_t {
        auto cam = pr.camera(w, h);
        mc::Frame f(w, h);
        mc::Scene s = mc::evaluate(pr, 1e18);
        cam.view = s.camera;
        mc::render_mobjects(f, s.mobjects, cam);
        int px = (int)(w / 2.0 + x * h / 8), py = (int)(h / 2.0 - y * h / 8);
        return ((const uint32_t*)(f.data() + (size_t)py * f.stride()))[px];
    };

    // the background is written as bytes, int(value * 255) and not multiplied with the opacity (Camera.init_background)
    CHECK(audit_scene("        self.camera.background_color = ManimColor((0.5, 0.3, 0.7))\n        self.add(Dot())\n", pr, info));
    CHECK(pixel(3, 3) == 0xFF7F4CB2u);
    CHECK(audit_scene("        self.camera.background_color = interpolate_color(RED, BLUE, 0.3)\n        self.add(Dot())\n", pr, info));
    CHECK(pixel(3, 3) == 0xFFCA7F7Du);
    CHECK(audit_scene("        self.camera.background_color = RED\n        self.camera.background_opacity = 0.5\n"
                      "        self.add(Square(fill_opacity=0.5, color=WHITE), Square(fill_opacity=1, color=BLUE).shift(RIGHT*3))\n", pr, info));
    CHECK(pixel(-3, 3) == 0x7FFC6255u);
    CHECK(pixel(0, 0) == 0xBFFEB1AAu);
    CHECK(pixel(3, 0) == 0xFF58C4DDu);

    // a computed colour keeps 16 bits a channel: with 8 the filled area was one level off
    CHECK(audit_scene("        a = Square(fill_opacity=1, fill_color=interpolate_color(RED, GREEN, 0.3), stroke_width=0)\n        self.add(a)\n", pr, info));
    CHECK(pixel(0, 0) == 0xFFD87E5Au);
    CHECK(pr.to_python().find("ManimColor((0.") != std::string::npos);

    // LineJointType and CapStyleType in a script that computes (they were unknown names there), as values, iterated, .name, as attributes
    auto ob = [&](const char* id) -> MobPtr { auto it = info.objects.find(id); return it == info.objects.end() ? nullptr : it->second; };
    auto computed = [&](const std::string& body) {  // through the runner (py_run.cpp), as the editor opens it
        FlatScript flat;
        std::string why;
        std::vector<std::string> said;
        pr = mc::Project();
        info = mc::EvalInfo();
        if (!run_script("from manim import *\n\nclass A(Scene):\n    def construct(self):\n" + body, "", "", flat, why)) { std::printf("%s\n", why.c_str()); return false; }
        if (!mc::Project::from_python(flat.code, pr, &said)) return false;
        mc::evaluate(pr, 0, &info);
        return true;
    };
    CHECK(computed("        def f(jt=LineJointType.ROUND, **kw):\n            return Square(1.5, stroke_width=30, joint_type=jt, **kw)\n"
                      "        d = {j: k for k, j in enumerate(LineJointType)}\n        self.add(f(), f(LineJointType.MITER, cap_style=CapStyleType[\"SQUARE\"]))\n"
                      "        for jt in LineJointType:\n            m = Circle(radius=1 + d[jt] + len(CapStyleType))\n            m.joint_type = jt\n"
                      "            m.cap_style = CapStyleType.ROUND\n            m.set_z_index(jt.value + len(jt.name))\n            self.add(m)\n"));
    CHECK(ob("square_1") && ob("square_1")->joint_type == 1 && ob("square_2") && ob("square_2")->joint_type == 3 && ob("square_2")->cap_style == 3);
    CHECK(ob("circle_3") && ob("circle_3")->joint_type == 2 && ob("circle_3")->cap_style == 1 && near(ob("circle_3")->width(), 14.0) && ob("circle_3")->z_index == 7);

    // set_default of a base class reaches the subclasses, unless the call or a class in between gives the keyword
    CHECK(audit_scene("        VMobject.set_default(stroke_width=30, joint_type=LineJointType.ROUND, fill_opacity=0.5)\n        Polygon.set_default(color=RED)\n"
                      "        a = Square()\n        b = Triangle(stroke_width=20)\n        c = Dot()\n        e = Polygon(LEFT, UP, RIGHT)\n"
                      "        VMobject.set_default()\n        d = Square()\n        self.add(a, b, c, d, e)\n", pr, info));
    CHECK(ob("a") && ob("a")->stroke_width == 30 && ob("a")->joint_type == 1 && ob("a")->fill_opacity == 0.5 && ob("a")->stroke_color.to_hex() == "#FFFFFF");
    CHECK(ob("b") && ob("b")->stroke_width == 20 && ob("b")->joint_type == 1);
    CHECK(ob("c") && ob("c")->stroke_width == 0 && ob("c")->fill_opacity == 1);
    CHECK(ob("d") && ob("d")->stroke_width == 4 && ob("d")->joint_type == 0);
    CHECK(ob("e") && ob("e")->stroke_color.to_hex() == "#FC6255");

    // A colour of three floats is 0..1, any other numbers are 0..255 (i / 10 with i = 0 is a float; np.linspace gives 0.0 and 1.0)
    auto fill = [&](const char* id) { auto o = ob(id); return o ? o->fill_color : Color{-1, -1, -1, 1}; };
    auto is_rgb = [&](const char* id, double r, double g, double b, double tol = 2e-5) { Color c = fill(id); return near(c.r, r, tol) && near(c.g, g, tol) && near(c.b, b, tol); };
    const std::string colours =
        "        i = 0\n        x = 2 / 2\n        a = Square(fill_opacity=1, fill_color=ManimColor((i / 10, 0.5, 1 - i / 10)))\n"
        "        b = Square(fill_opacity=1, fill_color=rgb_to_color((x, x, 0.2)))\n        c = Square(fill_opacity=1, fill_color=ManimColor((1, 1.0, 0.5)))\n"
        "        d = Square(fill_opacity=1, fill_color=ManimColor((int(255 * 0.5), 200, 7 // 2)))\n        e = Square(fill_opacity=1, fill_color=ManimColor(np.array([1, 0, 0.5])))\n"
        "        self.add(a, b, c, d, e)\n";
    for (int how = 0; how < 2; ++how) {
        CHECK(how ? computed(colours) : audit_scene(colours, pr, info));
        CHECK(is_rgb(how ? "square_1" : "a", 0, 0.5, 1) && is_rgb(how ? "square_2" : "b", 1, 1, 0.2) && is_rgb(how ? "square_3" : "c", 1 / 255.0, 1 / 255.0, 0.5 / 255));
        CHECK(is_rgb(how ? "square_4" : "d", 127 / 255.0, 200 / 255.0, 3 / 255.0) && is_rgb(how ? "square_5" : "e", 1, 0, 0.5));
    }
    CHECK(audit_scene("        for k in np.linspace(0, 1, 6):\n            s = Square(fill_opacity=1, fill_color=rgb_to_color([k, 0.0, 1.0]))\n"
                      "            t = Text(f\"{k}\" + str(k))\n            self.add(s, t)\n        u = Text(str(0.5 * 2) + f\"{3}\")\n        self.add(u)\n", pr, info));
    CHECK(pr.to_python().find("\"0.60000000000000010.6000000000000001\"") != std::string::npos && pr.to_python().find("\"1.01.0\"") != std::string::npos);
    CHECK(pr.to_python().find("\"1.03\"") != std::string::npos);

    // computed colours in the lists and dicts of a parameter
    CHECK(audit_scene("        c = rgb_to_color((0.2, 0.6, 0.8))\n        g = VGroup(Dot(), Dot(), Dot()).set_color_by_gradient(c, rgb_to_color((min(1.0, 2 * 0.7), 0.2, 0.0)))\n"
                      "        d = Dot().set_color(color_gradient([c, ManimColor((1.0, 0.2, 0.0))], 3)[1])\n"
                      "        p = NumberPlane(background_line_style={\"stroke_color\": c})\n        self.add(g, d, p)\n", pr, info));
    CHECK(ob("g") && ob("g")->submobjects.size() == 3 && near(ob("g")->submobjects[1]->fill_color.r, 0.6) && near(ob("g")->submobjects[1]->fill_color.g, 0.4) &&
          near(ob("g")->submobjects[2]->fill_color.r, 1) && is_rgb("d", 0.6, 0.4, 0.4));
    CHECK(info.warnings.empty());

    // LineJointType(k) and CapStyleType(k); a colour list with a sheen factor in the constructor: rows of the first colour, the last one lighter
    const std::string calls = "        g = VGroup(*[Square(cap_style=CapStyleType(i), joint_type=LineJointType(3 - i)) for i in range(4)])\n"
                              "        b = Circle(fill_opacity=1, color=[RED, BLUE, GREEN], sheen_factor=0.3)\n        self.add(g, b)\n";
    for (int how = 0; how < 2; ++how) {
        CHECK(how ? computed(calls) : audit_scene(calls, pr, info));
        auto g = ob(how ? "vgroup_1" : "g"), b = ob(how ? "circle_1" : "b");
        CHECK(g && g->submobjects.size() == 4);
        for (int i = 0; g && i < (int)g->submobjects.size(); ++i) CHECK(g->submobjects[i]->cap_style == i && g->submobjects[i]->joint_type == 3 - i);
        auto rows = b ? b->fill_rgbas() : std::vector<Color>();
        CHECK(rows.size() == 3 && near(rows[1].r, 0.988) && near(rows[1].g, 0.384) && near(rows[2].r, 1) && near(rows[2].g, 0.684) && near(rows[2].b, 0.633));
    }

    // the ways a script sets the size of the picture; the camera of a square picture is 14.22 wide
    auto sized = [&](const std::string& head) {
        std::vector<std::string> said;
        pr = mc::Project();
        return mc::Project::from_python("from manim import *\n" + head + "\nclass A(Scene):\n    def construct(self):\n        self.add(Dot())\n", pr, &said);
    };
    CHECK(sized("S = 500\nconfig.pixel_width = S\nconfig[\"pixel_height\"] = S // 2") && pr.pixel_width == 500 && pr.pixel_height == 250);
    CHECK(sized("config.pixel_width, config.pixel_height = 300, 200") && pr.pixel_width == 300 && pr.pixel_height == 200);
    CHECK(sized("config.update({'pixel_width': 300, 'background_color': '#123456'})") && pr.pixel_width == 300 && pr.background == "#123456");
    CHECK(sized("config.frame_size = (700, 500)\nconfig.frame_x_radius = 5") && pr.pixel_width == 700 && pr.pixel_height == 500 && near(pr.frame_width, 10));
    CHECK(sized("config.quality = 'low_quality'") && pr.pixel_width == 854 && pr.pixel_height == 480 && pr.fps == 15);
    CHECK(sized("config.pixel_width = 600\nconfig.pixel_height = 600") && pr.camera().frame_width() == 8.0 * 16 / 9 && near(pr.camera().frame_height, 14.2222));

    {
        FlatScript flat;
        std::string why;
        CHECK(run_script("from manim import *\nconfig.update({'pixel_width': 300})\nclass A(Scene):\n    def construct(self):\n        self.add(Dot())\n", "", "", flat, why) &&
              flat.code.find("config.pixel_width = 300") != std::string::npos);
    }

    // np.linspace(..., endpoint=False), num= in a loop
    CHECK(audit_scene("        g = VGroup(*[Dot([x, 0, 0]) for x in np.linspace(0, 4, 4, endpoint=False)])\n        h = VGroup(*[Dot([x, 0, 0]) for x in np.linspace(0, 4, num=3)])\n"
                      "        self.add(g, h)\n", pr, info));
    CHECK(ob("g") && ob("g")->submobjects.size() == 4 && near(ob("g")->submobjects[3]->get_center().x, 3) && ob("h") && ob("h")->submobjects.size() == 3);
}
