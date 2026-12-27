// Audit against Manim 0.22.1, area "three_d": scenes whose numbers were measured in Manim with tools/compare_scene.py.
// Included into main() of test_core.cpp; use audit_scene(body, pr, info, t, &notes) and CHECK.
{
    mc::Project pr;
    mc::EvalInfo info;
    std::vector<std::string> notes;
    auto mob = [&](const char* id) -> mc::VMobject& { static mc::VMobject none; auto it = info.objects.find(id); return it != info.objects.end() && it->second ? *it->second : none; };
    auto rgb = [](const mc::Color& c, double r, double g, double b, double a) { return near(c.r, r, 2e-3) && near(c.g, g, 2e-3) && near(c.b, b, 2e-3) && near(c.a, a, 2e-3); };
    auto at = [](const mc::Vec3& p, double x, double y, double z) { return near(p.x, x, 1e-4) && near(p.y, y, 1e-4) && near(p.z, z, 1e-4); };

    // Camera.get_cairo_context caches the context: its matrix keeps the frame centre of the first frame that drew something,
    // project_points subtracts the current one
    CHECK(audit_scene("        c = Cube(side_length=1.5)\n        self.add(c)\n        self.wait(0.2)\n"
                      "        self.set_camera_orientation(phi=1, frame_center=[1, 1, 0])\n        self.wait(0.2)\n", pr, info));
    {
        auto sc = mc::evaluate(pr, 0.3);
        CHECK(sc.camera.cairo_center_set && at(sc.camera.cairo_center, 0, 0, 0) && at(sc.camera.frame_center, 1, 1, 0));
    }
    CHECK(audit_scene("        c = Cube(side_length=1.5)\n        self.set_camera_orientation(frame_center=[2, 0, 0])\n        self.add(c)\n        self.wait(0.2)\n"
                      "        self.move_camera(frame_center=[0, 1, 0], phi=1, run_time=0.5)\n        self.wait(0.2)\n", pr, info));
    {
        auto sc = mc::evaluate(pr, 0.8);
        CHECK(sc.camera.cairo_center_set && at(sc.camera.cairo_center, 2, 0, 0) && at(sc.camera.frame_center, 0, 1, 0));
    }
    // nothing with points drawn before the camera moves: the centre of the first play that shows something
    CHECK(audit_scene("        c = Cube(side_length=1.5)\n        self.wait(0.2)\n        self.set_camera_orientation(frame_center=[2, 0, 0])\n"
                      "        self.play(FadeIn(c), run_time=0.3)\n        self.set_camera_orientation(frame_center=c)\n        self.wait(0.2)\n", pr, info));
    {
        auto sc = mc::evaluate(pr, 0.6);
        CHECK(sc.camera.cairo_center_set && at(sc.camera.cairo_center, 2, 0, 0) && at(sc.camera.frame_center, 0, 0, 0));
    }

    // get_direction of a Cylinder / Line3D / Arrow3D is the attribute `direction` (what set_direction got, not normalized);
    // Cone.get_start / get_end are its two VectorizedPoints; a getter read as a value is not reported as a typo
    notes.clear();
    CHECK(audit_scene("        b = Cylinder(direction=[1, 1, 1], height=1).shift(LEFT * 3)\n        b.set_direction([0, -2, 0])\n"
                      "        d = Dot(b.get_direction())\n        a = Arrow3D(LEFT, UP + OUT)\n        e = Dot(a.get_direction())\n"
                      "        k = Cone(direction=X_AXIS)\n        k.set_direction(np.array([0., 1., 1.]))\n        s = k.get_start()\n"
                      "        f = Dot(s)\n        g = Dot(k.get_end())\n        ln = Line(LEFT, UP)\n        q = ln.get_start()\n        h = Dot(q)\n"
                      "        self.add(b, d, a, e, k, f, g, h)\n", pr, info, 0, &notes));
    CHECK(notes.empty());
    CHECK(at(mob("d").get_center(), 0, -2, 0) && at(mob("e").get_center(), 0.57735, 0.57735, 0.57735));
    CHECK(at(mob("f").get_center(), 0, -0.70711, -0.70711) && at(mob("g").get_center(), 0, 0, -1.41421) && at(mob("h").get_center(), -1, 0, 0));

    // Polyhedron: the graph has Graph's updater too (update_edges), so the edges follow a vertex that was moved
    // (in the next play: neither updater takes dt, so a wait before it is a still picture)
    CHECK(audit_scene("        a = Tetrahedron(edge_length=3)\n        a.graph[1].shift(OUT * 2)\n        self.add(a)\n        self.wait(0.2)\n"
                      "        self.play(a.animate.shift(LEFT), run_time=0.5)\n", pr, info, 0.7));
    CHECK(mob("a").submobjects.size() == 2 && mob("a").submobjects[1]->submobjects.size() >= 5);
    if (mob("a").submobjects.size() == 2 && mob("a").submobjects[1]->submobjects.size() >= 5) {
        auto& edge = *mob("a").submobjects[1]->submobjects[4];  // (0, 1)
        CHECK(edge.points.size() == 4 && at(edge.points[0], 0.06066, 1.06066, 1.06066) && at(edge.points[3], 0.06066, -1.06066, 0.93934));
        auto& face = *mob("a").submobjects[0]->submobjects[0];  // [0, 1, 2]
        CHECK(face.points.size() >= 8 && at(face.points[4], 0.06066, -1.06066, 0.93934));
    }

    // resolution=None is Sphere's (24, 12), also for a Dot3D (whose default is (8, 8)), and Torus' (24, 24)
    CHECK(audit_scene("        d = Dot3D([2, -1, 0], radius=0.4, resolution=None)\n        e = Dot3D()\n        s = Sphere(resolution=None)\n"
                      "        t = Torus(resolution=None)\n        self.add(d, e, s, t)\n", pr, info));
    CHECK(mob("d").submobjects.size() == 288 && mob("e").submobjects.size() == 64 && mob("s").submobjects.size() == 288 && mob("t").submobjects.size() == 576);

    // set_fill_by_value without a colorscale warns and changes nothing (the checkerboard stays)
    CHECK(audit_scene("        ax = ThreeDAxes(x_range=[-3, 3], y_range=[-3, 3], z_range=[-2, 2])\n"
                      "        t = Surface(lambda u, v: ax.c2p(u, v, -1), u_range=[-3, 3], v_range=[-3, 3], resolution=6)\n"
                      "        t.set_fill_by_value(axes=ax)\n        self.add(ax, t)\n", pr, info));
    CHECK(mob("t").submobjects.size() == 36);
    if (mob("t").submobjects.size() == 36)
        CHECK(rgb(mob("t").submobjects[0]->fill_color, 0.16078, 0.67059, 0.79216, 1) && rgb(mob("t").submobjects[1]->fill_color, 0.13725, 0.41961, 0.55686, 1));

    // ThreeDCamera.modified_rgbas: a shaded mobject with several colours keeps its first two, each lit at its corner
    CHECK(audit_scene("        self.set_camera_orientation(phi=0.5, theta=-1)\n"
                      "        a = Square(side_length=3, shade_in_3d=True, stroke_width=0).set_fill([RED, BLUE], 1)\n        self.add(a)\n", pr, info));
    {
        auto sc = mc::evaluate(pr, 0);
        mc::CameraConfig cc;
        cc.pixel_width = 960; cc.pixel_height = 540; cc.view = sc.camera;
        mc::Frame f(960, 540);
        mc::render_mobjects(f, sc.mobjects, cc);
        auto px = [&](int x, int y, int r, int g, int b) {
            const uint8_t* q = f.data() + y * f.stride() + x * 4;
            return std::abs(q[2] - r) <= 3 && std::abs(q[1] - g) <= 3 && std::abs(q[0] - b) <= 3;
        };
        CHECK(px(480, 270, 185, 191, 194) && px(430, 230, 159, 215, 223) && px(530, 310, 210, 167, 165) && px(400, 270, 144, 229, 242));
    }

    // graph_config vertex_type: Dot gives flat dots (8 curves, no faces) instead of Dot3D spheres
    notes.clear();
    CHECK(audit_scene("        j = Tetrahedron(edge_length=2, graph_config={'vertex_type': Dot, 'vertex_config': {'radius': 0.2, 'color': RED}})\n"
                      "        self.add(j)\n", pr, info, 0, &notes));
    CHECK(notes.empty() && info.warnings.empty() && mob("j").submobjects.size() == 2 && mob("j").submobjects[1]->submobjects.size() == 12);
    if (mob("j").submobjects.size() == 2 && mob("j").submobjects[1]->submobjects.size() == 12) {
        auto& d = *mob("j").submobjects[1]->submobjects[0];
        CHECK(d.submobjects.empty() && d.points.size() == 32 && near(d.width(), 0.4, 1e-4) && rgb(d.fill_color, 0.98824, 0.38431, 0.33333, 1) &&
              at(d.get_center(), 0.70711, 0.70711, 0.70711));
    }

    // self.camera.should_apply_shading = False: the colours are left as they are (kept in the Python export)
    notes.clear();
    CHECK(audit_scene("        self.set_camera_orientation(phi=1)\n        self.camera.should_apply_shading = False\n        s = Sphere()\n        self.add(s)\n"
                      "        self.wait(0.1)\n        self.camera.should_apply_shading = True\n        self.wait(0.1)\n", pr, info, 0, &notes));
    CHECK(!mc::evaluate(pr, 0.05).camera.should_apply_shading && mc::evaluate(pr, 0.15).camera.should_apply_shading);
    CHECK(pr.to_python().find("self.camera.should_apply_shading = False") != std::string::npos);

    // depth / get_depth() (length_over_dim(2)) are read like width and height
    notes.clear();
    CHECK(audit_scene("        p = Prism(dimensions=[1, 2, 3])\n        d = Dot3D([p.width, p.height, p.depth])\n        e = Dot3D([0, 0, p.get_depth() + 1])\n"
                      "        self.add(p, d, e)\n", pr, info, 0, &notes));
    CHECK(notes.empty() && info.warnings.empty() && at(mob("d").get_center(), 1, 2, 3) && at(mob("e").get_center(), 0, 0, 4));

    // self.renderer.camera is the camera; get_value_trackers() gives phi, theta, focal_distance, gamma, zoom
    CHECK(audit_scene("        self.renderer.camera.light_source.move_to(3 * IN)\n        self.set_camera_orientation(phi=75 * DEGREES, theta=30 * DEGREES)\n"
                      "        s = Sphere()\n        self.add(s)\n", pr, info));
    CHECK(at(mc::evaluate(pr, 0).camera.light_source, 0, 0, -3));
    CHECK(audit_scene("        c = Cube()\n        self.add(c)\n        phi, theta, focal_distance, gamma, zoom = self.camera.get_value_trackers()\n"
                      "        self.play(phi.animate.set_value(1), theta.animate.set_value(0.5), run_time=0.4)\n"
                      "        self.play(zoom.animate.set_value(2), focal_distance.animate.set_value(6), run_time=0.4)\n"
                      "        gamma.set_value(0.4)\n        self.wait(0.1)\n", pr, info));
    {
        auto cam = mc::evaluate(pr, 0.85).camera;
        CHECK(near(info.total, 0.9, 1e-6) && near(cam.phi, 1, 1e-9) && near(cam.theta, 0.5, 1e-9) && near(cam.zoom, 2, 1e-9) && near(cam.focal_distance, 6, 1e-9) && near(cam.gamma, 0.4, 1e-9));
        cam = mc::evaluate(pr, 0.2).camera;  // smooth(0.5) = 0.5
        CHECK(near(cam.phi, 0.5, 1e-6) && near(cam.theta, (0.5 - mc::PI / 2) / 2, 1e-6));
    }
}
