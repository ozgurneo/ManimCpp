// Audit against Manim 0.22.1, area "cameras": scenes whose numbers were measured in Manim with tools/compare_scene.py.
// Included into main() of test_core.cpp; use audit_scene(body, pr, info, t, &notes) and CHECK.
{
    Project pr;
    EvalInfo info;
    std::vector<std::string> said;
    // a whole script (the scene class matters here); false when something was kept as Python or noted as a typo
    auto cam_scene = [&](const std::string& code, double t) {
        pr = Project();
        info = EvalInfo();
        said.clear();
        if (!Project::from_python("from manim import *\n\n" + code, pr, &said)) return false;
        for (auto& n : said) if (n.find("kept as Python") != std::string::npos || n.find("no method") != std::string::npos || n.find("has no parameter") != std::string::npos) return false;
        evaluate(pr, t, &info);
        for (auto& w : info.warnings) std::printf("    %s\n", w.c_str());
        return info.warnings.empty();
    };
    auto frame_is = [&](const char* id, double x, double y, double w, double h) {
        auto it = info.objects.find(id);
        return it != info.objects.end() && near(it->second->get_center().x, x, 1e-6) && near(it->second->get_center().y, y, 1e-6) &&
               near(it->second->width(), w, 1e-6) && near(it->second->height(), h, 1e-6);
    };
    const std::string mcs = "class A(MovingCameraScene):\n    def construct(self):\n";

    // frame.animate.move_to(s).set(width=s.width * 2): the width is read from the scene (it was kept as an attribute)
    CHECK(cam_scene(mcs + "        s = Square().shift(2 * LEFT)\n        self.add(s)\n        self.play(self.camera.frame.animate.move_to(s).set(width=s.width * 2))\n", 1.0));
    CHECK(frame_is("frame", -2, 0, 4, 2.25));
    // auto_zoom(VGroup(r, c), margin=2), auto_zoom(r), auto_zoom(mobjects=[...], animate=True): Manim 10.667 x 6 at (-0.75, 0), 7.111 x 4 at (2, 0)
    const std::string rc = "        r = Rectangle(width=1, height=4).shift(RIGHT * 2)\n        c = Circle().shift(LEFT * 3)\n        self.add(r, c)\n";
    CHECK(cam_scene(mcs + rc + "        self.play(self.camera.auto_zoom(VGroup(r, c), margin=2), run_time=0.5)\n", 0.5));
    CHECK(frame_is("frame", -0.75, 0, 32.0 / 3, 6));
    CHECK(cam_scene(mcs + rc + "        self.play(self.camera.auto_zoom(r), run_time=0.5)\n", 0.5));
    CHECK(frame_is("frame", 2, 0, 64.0 / 9, 4));
    CHECK(cam_scene(mcs + rc + "        self.play(self.camera.auto_zoom(mobjects=[c], margin=-0.5, animate=True), run_time=0.5)\n", 0.5));
    CHECK(frame_is("frame", -3, 0, 24.0 / 9, 1.5));
    // fc = self.camera.frame_center is a value, not a misspelt method
    CHECK(cam_scene(mcs + "        self.camera.frame.shift(UP)\n        fc = self.camera.frame_center\n        d = Dot(fc + RIGHT)\n        self.add(d)\n        self.wait(0.1)\n", 0.1));
    CHECK(info.objects.count("d") && near(info.objects["d"]->get_center().x, 1, 1e-9) && near(info.objects["d"]->get_center().y, 1, 1e-9));
    // the __init__ of another scene of the file does not set this scene's zoom (frame 0.45 x 0.45, display 3 x 3)
    CHECK(cam_scene("class B(ZoomedScene):\n    def __init__(self, **kwargs):\n        super().__init__(zoom_factor=0.5, zoomed_display_height=2, zoomed_display_width=5, **kwargs)\n"
                    "    def another_scene_construct(self):\n        self.wait()\n\n"
                    "class A(ZoomedScene):\n    def construct(self):\n        self.activate_zooming()\n        self.wait(0.1)\n", 0.1));
    CHECK(frame_is("zoomed_frame", 0, 0, 0.45, 0.45));
    // ... and its own __init__ does, also when it stands after construct()
    CHECK(cam_scene("class A(ZoomedScene):\n    def construct(self):\n        self.activate_zooming()\n        self.wait(0.1)\n"
                    "    def __init__(self, **kwargs):\n        super().__init__(zoom_factor=0.5, zoomed_display_height=2, zoomed_display_width=5, **kwargs)\n", 0.1));
    CHECK(frame_is("zoomed_frame", 0, 0, 2.5, 1));

    // VectorScene / LinearTransformationScene: the runner makes a plain Scene of them (data/vector_space_scene.py)
    auto ran = [&](const std::string& code, double t) {
        FlatScript flat;
        std::string why;
        if (!run_script("from manim import *\n\n" + code, "scene.py", "", flat, why)) { std::printf("%s\n", why.c_str()); return false; }
        pr = Project();
        info = EvalInfo();
        said.clear();
        if (!Project::from_python(flat.code, pr, &said)) return false;
        for (auto& n : said) if (n.find("kept as Python") != std::string::npos) return false;
        evaluate(pr, t, &info);
        for (auto& w : info.warnings) std::printf("    %s\n", w.c_str());
        return info.warnings.empty();
    };
    auto end_is = [&](const char* id, double x, double y) {  // the tip of a Vector
        auto it = info.objects.find(id);
        if (it == info.objects.end() || it->second->submobjects.empty() || it->second->submobjects[0]->points.empty()) return false;
        const Vec3 p = it->second->submobjects[0]->points[0];
        return near(p.x, x, 1e-6) && near(p.y, y, 1e-6);
    };
    const std::string lts = "class A(LinearTransformationScene):\n    def construct(self):\n";
    CHECK(ran(lts + "        self.apply_matrix([[1, 1], [0, 1]], run_time=1)\n        self.wait(0.1)\n        self.apply_matrix([[0, -1], [1, 0]], run_time=1)\n", 2.1));
    CHECK(pr.scene_base.empty() || pr.scene_base == "Scene");
    CHECK(end_is("vector_1", 0, 1));   // i_hat: (1, 0) -> (1, 0) -> (0, 1)
    CHECK(end_is("vector_2", -1, 1));  // j_hat: (0, 1) -> (1, 1) -> (-1, 1)
    CHECK(info.objects.count("number_plane_2") == 1);
    // a mobject that was played just before moves with the transformation: Scene.moving_mobjects is the class's own list
    CHECK(ran(lts + "        c = Circle().shift(RIGHT)\n        self.play(Create(c), run_time=0.4)\n        self.apply_matrix([[0, 1], [1, 0.5]], run_time=0.6)\n", 1.0));
    CHECK(info.objects.count("circle_1") && near(info.objects["circle_1"]->get_center().x, 0, 1e-6) && near(info.objects["circle_1"]->get_center().y, 1, 1e-6));
    CHECK(ran("class A(VectorScene):\n    def construct(self):\n        self.vector_to_coords([-3, -2])\n", 6.0));
    CHECK(near(info.total, 6.0, 1e-6));
    CHECK(ran("class A(LinearTransformationScene):\n    def __init__(self, **kwargs):\n        super().__init__(include_foreground_plane=False, i_hat_color=BLUE, basis_vector_stroke_width=10, leave_ghost_vectors=True, **kwargs)\n"
              "    def construct(self):\n        self.apply_inverse([[2, 0], [0, 4]], run_time=1)\n", 1.0));
    CHECK(end_is("vector_1", 0.5, 0) && end_is("vector_2", 0, 0.25) && info.objects.count("number_plane_1") == 1 && info.objects.count("number_plane_2") == 0);
    // np.dot of a point and a matrix, in the function of an animation (it was read as the dot product of two vectors)
    CHECK(cam_scene("class A(Scene):\n    def construct(self):\n        s = Dot([1, 2, 0])\n        self.add(s)\n"
                    "        self.play(ApplyPointwiseFunction(lambda p: np.dot(p, np.array([[1, 1, 0], [0, 2, 0], [0, 0, 1]])), s))\n        t = Dot([1, 2, 0])\n"
                    "        self.play(ApplyPointwiseFunction(lambda p: np.array([[1, 1, 0], [0, 2, 0], [0, 0, 1]]) @ p, t))\n", 6.0));
    CHECK(near(info.objects["s"]->get_center().x, 1, 1e-6) && near(info.objects["s"]->get_center().y, 5, 1e-6));
    CHECK(near(info.objects["t"]->get_center().x, 3, 1e-6) && near(info.objects["t"]->get_center().y, 4, 1e-6));

    // ZoomedScene: every picture gives the zoomed camera's frame the shape of its pixels (update_sub_cameras); the display frame's
    // buff belongs to the 3 x 3 of the display; the zoomed camera has a background of its own
    const std::string zoomed_scene = "class A(ZoomedScene):\n    def __init__(self, **kwargs):\n        super().__init__(";
    CHECK(cam_scene(zoomed_scene + "zoomed_camera_config={\"background_color\": \"#336699\"}, zoomed_camera_image_mobject_config={\"default_display_frame_config\": "
                    "{\"stroke_width\": 8, \"stroke_color\": GREEN, \"buff\": 0.2}}, **kwargs)\n    def construct(self):\n        self.activate_zooming()\n"
                    "        self.zoomed_camera.frame.stretch(2, 0)\n        self.wait(0.1)\n        z = self.get_zoom_factor()\n        s = Square(self.zoomed_camera.frame.height)\n        self.add(s)\n", 0.1));
    CHECK(frame_is("zoomed_frame", 0, 0, 0.9, 0.9));
    CHECK(frame_is("s", 0, 0, 0.9, 0.9));
    {
        auto& d = *info.objects["zoomed_display"];
        CHECK(near(d.width(), 3, 1e-9) && near(d.height(), 3, 1e-9) && d.points.size() == 4);
        CHECK(near((d.points[1] - d.points[0]).norm(), 16.0 * 3 / 17.2, 1e-9) && near((d.points[2] - d.points[0]).norm(), 9 / 3.4, 1e-9));
        CHECK(near(d.attrs["camera_blue"], 0.6, 1e-9) && near(d.attrs["camera_opacity"], 1, 1e-9));
        const std::string back = pr.to_python();
        CHECK(back.find("zoomed_camera_config={\"") != std::string::npos && back.find("\"default_display_frame_config\": {") != std::string::npos);
    }
    // activate_zooming(animate=True): in its second play neither camera frame moves, so the display is given nothing but itself
    CHECK(cam_scene("class A(ZoomedScene):\n    def construct(self):\n        c = Circle()\n        self.add(c)\n        self.activate_zooming(animate=True)\n        self.wait(1)\n", 2.5));
    {
        Scene s = evaluate(pr, 2.5);
        CHECK(s.camera.seen_from != nullptr && s.camera.seen_from->type_name == "ZoomedDisplay");
        CHECK(evaluate(pr, 1.0).camera.seen_from == nullptr && evaluate(pr, 3.5).camera.seen_from == nullptr);
    }
    // a scene that computes keeps its zoom settings
    CHECK(ran("class A(ZoomedScene):\n    def __init__(self, **kwargs):\n        super().__init__(zoom_factor=0.5, zoomed_display_height=2, **kwargs)\n    def construct(self):\n"
              "        dots = [Dot(np.array([k, 0, 0]) * 0.5) for k in range(3)]\n        self.add(*dots)\n        self.zoomed_camera.frame.move_to(dots[2])\n        self.activate_zooming()\n        self.wait(0.1)\n", 0.0));
    CHECK(frame_is("zoomed_frame", 1, 0, 1.5, 1));

    // self.camera.background_color after something was played: from there on
    CHECK(cam_scene("class A(Scene):\n    def construct(self):\n        self.camera.background_color = \"#112233\"\n        self.wait(1)\n        self.camera.background_color = RED\n        self.wait(1)\n", 0));
    CHECK(pr.background == "#112233" && !evaluate(pr, 0.5).camera.has_background);
    CHECK(evaluate(pr, 1.5).camera.has_background && near(evaluate(pr, 1.5).camera.background.r, 252 / 255.0, 1e-9));
    CHECK(pr.to_python().find("self.camera.background_color = \"#FC6255\"") != std::string::npos || pr.to_python().find("self.camera.background_color = RED") != std::string::npos);
    // config.background_color in the middle of construct(): the rectangles made before it keep the old colour
    CHECK(cam_scene("class A(Scene):\n    def construct(self):\n        s = Square()\n        a = BackgroundRectangle(s)\n        config.background_color = \"#336699\"\n        b = BackgroundRectangle(s, buff=0.1)\n        self.add(a, b)\n", 0));
    CHECK(near(info.objects["a"]->fill_color.b, 0, 1e-9) && near(info.objects["b"]->fill_color.b, 0.6, 1e-9));
    // config settings and values
    CHECK(cam_scene("config.update({\"frame_width\": 16, \"background_color\": \"#112233\"})\nconfig[\"frame_height\"] = 10\nW = config.frame_width / 4\n\nclass A(MovingCameraScene):\n    def construct(self):\n"
                    "        r = Rectangle(width=W, height=config[\"frame_height\"] - 1)\n        d = Dot(config.top + DOWN)\n        n = NumberLine()\n        self.add(r, d, n)\n        f = self.camera.frame\n", 0));
    CHECK(frame_is("r", 0, 0, 4, 9) && near(info.objects["d"]->get_center().y, 4, 1e-9) && near(info.objects["n"]->width(), 16, 1e-6));
    CHECK(frame_is("f", 0, 0, 16, 9));  // Camera.__init__: frame_width, and that over the aspect ratio
    CHECK(cam_scene("config.frame_y_radius = 5\nconfig.frame_size = (1000, 500)\n\nclass A(Scene):\n    def construct(self):\n        s = Square(config.aspect_ratio)\n        self.add(s)\n", 0));
    CHECK(frame_is("s", 0, 0, 2, 2) && near(pr.frame_height, 10) && pr.pixel_width == 1000);

    // __init__() and setup() of the scene class (or of its base in the script) come before construct(), tear_down() after it
    CHECK(cam_scene("class Base(MovingCameraScene):\n    def __init__(self, zoom=0.5, **kwargs):\n        \"\"\"Doc.\"\"\"\n        super().__init__(**kwargs)\n        w = 14 * zoom\n\n"
                    "    def setup(self):\n        super().setup()\n        self.camera.frame.set(width=w)\n\nclass A(Base):\n    def construct(self):\n        s = Square()\n        self.add(s)\n\n"
                    "    def tear_down(self):\n        self.wait(0.5)\n", 0));
    CHECK(near(info.total, 0.5, 1e-9) && near(evaluate(pr, 0).camera.moving_width, 7, 1e-9));
    CHECK(ran("class A(Scene):\n    def setup(self):\n        self.k = [1, 2]\n    def construct(self):\n        self.add(*[Dot([x, 0, 0]) for x in self.k])\n    def tear_down(self):\n        self.wait(0.5)\n", 0));
    CHECK(near(info.total, 0.5, 1e-9) && info.objects.count("dot_2") == 1);
    // config in the body of a class runs when the file is read, in a function it does not; the plain Camera keeps its first cairo context
    CHECK(cam_scene("def other():\n    config.frame_width = 3\n\nclass B(Scene):\n    config.background_color = \"#336699\"\n\nclass A(Scene):\n    def construct(self):\n        s = Square()\n        self.add(s)\n"
                    "        self.renderer.camera.frame_width = 7\n        self.wait(0.1)\n        self.camera.frame_center = RIGHT\n        self.wait(0.1)\n", 0));
    CHECK(pr.background == "#336699" && pr.frame_width == 0);
    CHECK(near(evaluate(pr, 0.15).camera.moving_width, 7, 1e-9) && near(evaluate(pr, 0.15).camera.moving_center.x, 0, 1e-9));

    // LinearTransformationScene.moving_mobjects is Scene's own list: what add() got after a play or a wait, and the foreground, moves too
    CHECK(ran("class A(LinearTransformationScene):\n    def construct(self):\n        self.wait(0.1)\n        s = Square(side_length=0.5).move_to([2, 1, 0])\n        self.add(s)\n"
              "        self.apply_matrix([[1, 1], [0, 1]], run_time=0.6)\n", 0));
    CHECK((evaluate(pr, 0.7, &info), near(info.objects["square_1"]->get_center().x, 3, 1e-6)));
    CHECK(ran("class A(LinearTransformationScene):\n    def construct(self):\n        d = Dot([3, 1, 0])\n        self.add_foreground_mobjects(d)\n        self.wait(0.1)\n        self.add(Square())\n"
              "        self.apply_matrix([[1, 1], [0, 1]], run_time=0.6)\n", 0));
    CHECK((evaluate(pr, 0.7, &info), near(info.objects["dot_1"]->get_center().x, 4, 1e-6)));
    // a small picture written out in a script that is run
    CHECK(ran("class A(Scene):\n    def construct(self):\n        i = ImageMobject(np.uint8([[0, 100], [255, 5]]))\n        i.height = 3\n        self.add(i, *[Dot([x, 0, 0]) for x in np.arange(2)])\n", 0));
    CHECK(info.objects.count("image_mobject_1") == 1 && near(info.objects["image_mobject_1"]->height(), 3, 1e-6));
}
