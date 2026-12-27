// Audit against Manim 0.22.1, area "fast_mode": scenes whose numbers were measured in Manim with tools/compare_scene.py.
// Included into main() of test_core.cpp; use audit_scene(body, pr, info, t, &notes) and CHECK.
{
    mc::Project pr;
    mc::EvalInfo info;
    auto mob = [&](const char* id) -> mc::VMobject& { static mc::VMobject none; auto it = info.objects.find(id); return it != info.objects.end() && it->second ? *it->second : none; };
    auto at = [](const mc::Vec3& p, double x, double y) { return near(p.x, x, 1e-3) && near(p.y, y, 1e-3); };
    // The fast render against the exact one: every picture of the one pass (EvalOptions::each_picture) has the points, colours
    // and camera of evaluate(project, its time). Returns how many pictures do not; `frames` gets how many frames they stand for.
    auto fast_differs = [](const mc::Project& p, int* frames = nullptr) {
        mc::EvalOptions one, single;
        single.only_picture = true;
        int wrong = 0, count = 0;
        one.each_picture = [&](double when, mc::Scene& s, int repeat, const mc::EvalInfo&) {
            count += repeat;
            mc::Scene e = mc::evaluate(p, when, nullptr, single);
            bool same = s.mobjects.size() == e.mobjects.size() && s.camera.theta == e.camera.theta && s.camera.phi == e.camera.phi;
            for (size_t i = 0; same && i < e.mobjects.size(); ++i) {
                auto a = s.mobjects[i]->family(), b = e.mobjects[i]->family();
                same = a.size() == b.size();
                for (size_t k = 0; same && k < a.size(); ++k) {
                    same = a[k]->points.size() == b[k]->points.size() && a[k]->fill_opacity == b[k]->fill_opacity &&
                           a[k]->stroke_opacity == b[k]->stroke_opacity && a[k]->stroke_width == b[k]->stroke_width &&
                           a[k]->fill_color.r == b[k]->fill_color.r && a[k]->stroke_color.g == b[k]->stroke_color.g;
                    for (size_t n = 0; same && n < a[k]->points.size(); ++n)
                        same = a[k]->points[n].x == b[k]->points[n].x && a[k]->points[n].y == b[k]->points[n].y && a[k]->points[n].z == b[k]->points[n].z;
                }
            }
            wrong += !same;
        };
        mc::evaluate(p, 1e18, nullptr, one);
        if (frames) *frames = count;
        return wrong;
    };

    // TracedPath.update_path (changing.py:160) is an updater that takes dt. A wait with one in the scene is therefore not a
    // static one: the other updaters run in it too (the square follows the dot that was moved before the wait), and it has
    // ceil(0.99 * 15) = 15 frames. The path gets a line per call: Manim has 40 points at the ninth frame and 144 at the end
    // (31 frames, and the calls with dt = 0 before and after each wait and after the play).
    const char* follow = "        d = Dot()\n        s = Square()\n        s.add_updater(lambda m: m.next_to(d, UP))\n        p = TracedPath(d.get_center)\n"
                         "        self.add(d, p, s)\n        d.shift(RIGHT)\n        self.wait(0.99)\n        self.play(d.animate.shift(DOWN), run_time=0.5)\n"
                         "        d.shift(LEFT * 2)\n        self.wait(0.5)\n";
    CHECK(audit_scene(follow, pr, info, 0));
    pr.fps = 15;
    mc::evaluate(pr, 8 / 15.0, &info);
    CHECK(at(mob("s").get_center(), 1, 1.33) && mob("p").points.size() == 40);
    mc::evaluate(pr, 1e18, &info);
    CHECK(info.step_frames.size() >= 3 && info.step_frames[info.step_frames.size() - 3] == 8 && info.step_frames.back() == 8 && info.one_pass);
    CHECK(mob("p").points.size() == 144 && at(mob("p").points.front(), 1, 0) && at(mob("p").points.back(), -1, -1));
    CHECK(!mob("s").points.empty() && at(mob("s").points[0], 0, 1.33));
    {
        int frames = 0;
        CHECK(fast_differs(pr, &frames) == 0 && frames == 31);
    }
    // dissipating_time: `time` starts at 1 and adds up dt; once it is more than dissipating_time ahead, every call takes the
    // oldest curve away (also the calls with dt = 0). Manim: 4, 8, 12, 16, 20 points at the first frames, then 20 for good.
    const char* fading = "        d = Dot(LEFT * 2)\n        p = TracedPath(d.get_center, dissipating_time=0.3, stroke_opacity=[0, 1])\n        self.add(d, p)\n"
                         "        self.play(Rotate(d, PI, about_point=ORIGIN), run_time=1, rate_func=linear)\n        self.wait(0.4)\n";
    CHECK(audit_scene(fading, pr, info, 0));
    pr.fps = 15;
    for (int k = 0; k < 21; ++k) {
        mc::evaluate(pr, k / 15.0, &info);
        CHECK(mob("p").points.size() == (size_t)std::min(4 * (k + 1), 20));
    }
    mc::evaluate(pr, 1e18, &info);
    CHECK(mob("p").points.size() == 20 && at(mob("p").points.front(), 2, 0) && at(mob("p").points.back(), 2, 0) && mob("p").stroke_opacities.size() == 2);
    CHECK(info.one_pass && fast_differs(pr) == 0);
    // a path that is added later, taken out of the scene and added again goes on from its last point (Manim: 56 points, from
    // (-2, 0) to (-1, -1)); suspend_updating and clear_updaters stop it (60 points, the last one (0, 1))
    CHECK(audit_scene("        d = Dot(LEFT * 3)\n        p = TracedPath(d.get_center)\n        self.add(d)\n        self.play(d.animate.shift(RIGHT), run_time=0.4)\n"
                      "        self.add(p)\n        self.play(d.animate.shift(UP), run_time=0.4)\n        self.remove(p)\n"
                      "        self.play(d.animate.shift(RIGHT), run_time=0.4)\n        self.add(p)\n        self.play(d.animate.shift(DOWN * 2), run_time=0.4)\n", pr, info));
    pr.fps = 15;
    mc::evaluate(pr, 1e18, &info);
    CHECK(mob("p").points.size() == 56 && at(mob("p").points.front(), -2, 0) && at(mob("p").points.back(), -1, -1) && fast_differs(pr) == 0);
    CHECK(audit_scene("        d = Dot(LEFT * 2)\n        p = TracedPath(d.get_center)\n        self.add(d, p)\n        self.play(d.animate.shift(RIGHT), run_time=0.4)\n"
                      "        p.suspend_updating()\n        self.play(d.animate.shift(UP), run_time=0.4)\n        p.resume_updating()\n"
                      "        self.play(d.animate.shift(RIGHT), run_time=0.4)\n        p.clear_updaters()\n        self.play(d.animate.shift(DOWN), run_time=0.4)\n"
                      "        self.wait(0.2)\n", pr, info));
    pr.fps = 15;
    mc::evaluate(pr, 1e18, &info);
    CHECK(mob("p").points.size() == 60 && at(mob("p").points.back(), 0, 1) && fast_differs(pr) == 0);

    // UpdateFromFunc with a function that adds to what the frame before left: one call per frame (begin, 8 frames, finish: ten
    // shifts of 0.1), also with another animation next to it and inside a group
    for (const char* play : {"UpdateFromFunc(s, lambda m: m.shift(RIGHT * 0.1))",
                             "UpdateFromFunc(s, lambda m: m.move_to(m.get_center() + RIGHT * 0.1)), c.animate.shift(UP)",
                             "AnimationGroup(UpdateFromFunc(s, lambda m: m.shift(RIGHT * 0.1)), c.animate.shift(UP))"}) {
        CHECK(audit_scene(std::string("        s = Square()\n        c = Circle()\n        self.add(s, c)\n        self.play(") + play + ", run_time=0.5)\n", pr, info, 0));
        pr.fps = 15;
        mc::evaluate(pr, 1e18, &info);
        CHECK(at(mob("s").get_center(), 1, 0) && fast_differs(pr) == 0);
    }
    // MoveAlongPath reads its path at every frame, as the frame before left it when the path is animated after it (also a
    // path that is a member of a group): the exact render plays every frame of such a scene too
    CHECK(audit_scene("        g = VGroup(Square(), Circle()).arrange(RIGHT)\n        d = Dot()\n        self.add(g, d)\n"
                      "        self.play(MoveAlongPath(d, g[1]), g[1].animate.shift(UP), run_time=0.5)\n"
                      "        self.play(MoveAlongPath(d, g[0]), Rotate(g, 1), run_time=0.5)\n", pr, info));
    pr.fps = 15;
    CHECK(fast_differs(pr) == 0);
    mc::evaluate(pr, 1e18, &info);
    CHECK(info.one_pass);
    // Two animations of a group and its member: Wiggle gives the members their points back and nothing else, so the colour
    // Indicate gives g[1] stays (Wiggle first or last), and turns them about the centre the other animation left
    CHECK(audit_scene("        g = VGroup(Square(), Circle()).arrange(RIGHT)\n        self.add(g)\n        self.play(Indicate(g[1]), Wiggle(g), run_time=0.6)\n", pr, info));
    pr.fps = 15;
    CHECK(fast_differs(pr) == 0);
    mc::evaluate(pr, 4 / 15.0, &info);
    CHECK(info.objects["g"] && info.objects["g"]->submobjects.size() == 2 && info.objects["g"]->submobjects[1]->stroke_color.b < 0.2);
    CHECK(audit_scene("        s = Square()\n        self.add(s)\n        self.play(FocusOn(s), s.animate.shift(LEFT * 2), run_time=0.5)\n"
                      "        self.play(Circumscribe(s), s.animate.shift(RIGHT * 2), run_time=0.7)\n", pr, info));
    pr.fps = 15;
    CHECK(fast_differs(pr) == 0);

    // The camera trackers are mobjects with updaters: they stand still during wait(frozen_frame=True), and a step of n frames
    // turns them (n - 1) / fps on (0.5 s at 15 fps: 8 frames, so 7/15 of a second, not 0.5 - 1/15)
    const char* ambient = "        c = Cube(side_length=2)\n        self.set_camera_orientation(phi=60 * DEGREES, theta=0)\n        self.add(c)\n"
                          "        self.begin_ambient_camera_rotation(rate=2)\n        self.wait(0.5)\n        self.wait(0.5, frozen_frame=True)\n"
                          "        self.play(c.animate.shift(RIGHT), run_time=0.5)\n";
    CHECK(audit_scene(ambient, pr, info));
    pr.fps = 15;
    CHECK(near(mc::evaluate(pr, 0.5, nullptr).camera.theta, 14 / 15.0, 1e-6) && near(mc::evaluate(pr, 0.8, nullptr).camera.theta, 14 / 15.0, 1e-6));
    CHECK(near(mc::evaluate(pr, 1e18, nullptr).camera.theta, 28 / 15.0, 1e-6) && fast_differs(pr) == 0);
    // move_camera(frame_center=mobject) takes the centre the mobject has when it is called, not where the play brings it
    CHECK(audit_scene("        c = Cube(side_length=1)\n        self.add(c)\n        self.set_camera_orientation(phi=60 * DEGREES, theta=0)\n"
                      "        self.move_camera(frame_center=c, phi=30 * DEGREES, added_anims=[c.animate.shift(RIGHT * 2)], run_time=0.5)\n"
                      "        c.shift(UP)\n        self.wait(0.5)\n        self.move_camera(frame_center=c, run_time=0.5)\n", pr, info));
    pr.fps = 15;
    CHECK(near(mc::evaluate(pr, 0.9, nullptr).camera.frame_center.norm(), 0, 1e-9) && at(mc::evaluate(pr, 1e18, nullptr).camera.frame_center, 2, 1));
    CHECK(fast_differs(pr) == 0);
    // What is over in a Succession is over, also when its rate function takes the time back: Manim leaves the first two dots
    // up and brings the third one back (there_and_back ends at 0, but the Succession then plays its last animation out)
    CHECK(audit_scene("        d = VGroup(*[Dot() for _ in range(3)]).arrange(RIGHT)\n        self.add(d)\n"
                      "        self.play(Succession(d[0].animate.shift(UP), d[1].animate.shift(UP), d[2].animate.shift(UP), rate_func=there_and_back, run_time=1))\n"
                      "        self.play(Succession(d[0].animate.shift(DOWN), d[1].animate.shift(DOWN), rate_func=there_and_back, run_time=1))\n", pr, info));
    pr.fps = 15;
    mc::evaluate(pr, 14 / 15.0, &info);
    CHECK(info.objects["d"] && info.objects["d"]->submobjects.size() == 3 && near(info.objects["d"]->submobjects[0]->get_center().y, 1, 1e-6));
    CHECK(near(info.objects["d"]->submobjects[1]->get_center().y, 1, 1e-6) && near(info.objects["d"]->submobjects[2]->get_center().y, 0, 0.01));
    CHECK(fast_differs(pr) == 0);
    // A number is placed at the edge of the value before it, so its place depends on every value it had
    CHECK(audit_scene("        d = DecimalNumber(0)\n        self.add(d)\n        self.play(ChangeDecimalToValue(d, 10), run_time=0.5)\n"
                      "        self.play(ChangeDecimalToValue(d, -3.5), run_time=0.5)\n", pr, info));
    pr.fps = 15;
    CHECK(fast_differs(pr) == 0);
    mc::evaluate(pr, 1e18, &info);
    CHECK(info.one_pass);
    // The time of frame 7 at 12 fps is 7 * (1 / 12) in both renders, not 7 / 12: that last digit decides whether the face that is
    // half drawn there has an empty curve at its end, and with it the corners its shading is taken from
    CHECK(audit_scene("        self.set_camera_orientation(phi=70 * DEGREES, theta=-30 * DEGREES)\n        c = Cube(side_length=1.5)\n"
                      "        self.play(Create(c), run_time=1)\n", pr, info));
    pr.fps = 12;
    CHECK(fast_differs(pr) == 0);
    // ChangeSpeed.finish: the updaters of ChangeSpeed.add_updater get their own dt again, also when a group was played (Manim:
    // the dot is at -2.0026 when the play ends and as the wait begins, at -1.7359 after its 5 frames)
    CHECK(audit_scene("        a = Dot(LEFT * 3)\n        b = Dot(LEFT * 3 + DOWN)\n        ChangeSpeed.add_updater(b, lambda x, dt: x.shift(RIGHT * dt))\n        self.add(a, b)\n"
                      "        self.play(ChangeSpeed(AnimationGroup(a.animate(run_time=1, rate_func=linear).shift(RIGHT * 4)), speedinfo={0.3: 1, 0.4: 0.3, 0.8: 1}))\n"
                      "        self.wait(0.3)\n", pr, info));
    pr.fps = 15;
    mc::evaluate(pr, info.total - 0.3 + 1e-6, &info);
    CHECK(near(mob("b").get_center().x, -2.0026, 2e-4));
    mc::evaluate(pr, 1e18, &info);
    CHECK(near(mob("b").get_center().x, -1.7359, 1e-4) && fast_differs(pr) == 0);
}
