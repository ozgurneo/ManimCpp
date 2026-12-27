// Audit against Manim 0.22.1, area "scene_timing": scenes whose numbers were measured in Manim with tools/compare_scene.py.
// Included into main() of test_core.cpp; use audit_scene(body, pr, info, t, &notes) and CHECK.
{
    mc::Project pr;
    mc::EvalInfo info;
    std::vector<std::string> notes;
    auto at = [&](const char* id, double x, double y) {
        auto it = info.objects.find(id);
        if (it == info.objects.end() || !it->second) return false;
        const Vec3 c = it->second->get_center();
        if (near(c.x, x, 1e-4) && near(c.y, y, 1e-4)) return true;
        std::printf("scene_timing: %s is at %.5f, %.5f\n", id, c.x, c.y);
        return false;
    };
    auto length = [&] { return info.step_start.empty() ? 0.0 : info.step_start.back() + info.step_duration.back(); };
    auto frames = [&](std::vector<int> want) { return std::vector<int>(info.step_frames.begin(), info.step_frames.end()) == want; };

    // Frames of a play: ceil(run_time / (1 / fps)); of a still wait: int(duration / (1 / fps)); always at least one. The run
    // times keep all their digits (23 / 30 is 24 frames of 30: ceil(23.000000000000004))
    const std::string rt = "        d = Dot()\n        self.add(d)\n        self.play(d.animate.shift(RIGHT), run_time=0.37)\n"
                           "        self.play(d.animate.shift(RIGHT), run_time=0.01)\n        self.play(d.animate.shift(UP), run_time=23 / 30)\n"
                           "        self.wait(0.05)\n        self.wait(0.01)\n        self.wait(0.31)\n";
    CHECK(audit_scene(rt, pr, info, 1e18));
    pr.fps = 30;
    info = mc::EvalInfo();
    mc::evaluate(pr, 1e18, &info);
    CHECK(frames({12, 1, 24, 1, 1, 9}) && at("d", 2, 1));

    // An AnimationGroup resumes the updaters once more than the bare animation; a Succession as each child ends
    CHECK(audit_scene("        d = Dot()\n        d.add_updater(lambda m: m.shift(RIGHT * 0.1))\n        self.add(d)\n"
                      "        self.play(AnimationGroup(d.animate.shift(UP)), run_time=0.3)\n        self.wait(0.2)\n"
                      "        self.play(d.animate.shift(UP), run_time=0.3)\n        self.wait(0.2)\n", pr, info));
    pr.fps = 30;
    info = mc::EvalInfo();
    mc::evaluate(pr, 1e18, &info);
    CHECK(frames({9, 6, 9, 6}) && at("d", 2.3, 2));
    CHECK(audit_scene("        d = Dot()\n        d.add_updater(lambda m: m.shift(RIGHT * 0.1))\n        e = Dot(UP)\n"
                      "        e.add_updater(lambda m: m.shift(LEFT * 0.1))\n        self.add(d, e)\n"
                      "        self.play(Succession(d.animate.shift(UP), e.animate.shift(UP)), run_time=0.6)\n        self.wait(0.2)\n", pr, info));
    pr.fps = 30;
    info = mc::EvalInfo();
    mc::evaluate(pr, 1e18, &info);
    CHECK(frames({18, 6}) && at("d", 2.1, 1) && at("e", -1, 2));

    // play(LaggedStart(..., run_time=2), run_time=0.7): play's own is set last. The setters of an animation, set_default, a list in
    // a group, Indicate(color=None)
    CHECK(audit_scene("        a = Dot()\n        b = Dot()\n        self.play(LaggedStart(Create(a), Create(b), run_time=2), run_time=0.7)\n", pr, info, 1e18));
    CHECK(near(length(), 0.7, 1e-6));
    CHECK(audit_scene("        a = Square()\n        self.play(Create(a).set_run_time(0.4).set_rate_func(linear))\n"
                      "        self.play(AnimationGroup(a.animate.shift(UP)).set_run_time(0.5))\n        FadeOut.set_default(run_time=0.3)\n"
                      "        self.play(Succession(FadeOut(a), FadeIn(a, run_time=0.2)))\n        FadeOut.set_default()\n"
                      "        Animation.set_default(run_time=0.4)\n        self.play(a.animate.shift(UP), Indicate(a, color=None))\n"
                      "        Animation.set_default()\n        self.play(AnimationGroup([a.animate.shift(DOWN), Wait(0.2)], lag_ratio=1))\n", pr, info, 1e18, &notes));
    CHECK(notes.empty() && near(length(), 3, 1e-6) && at("a", 0, 0));
    CHECK(pr.steps.size() == 5 && pr.steps[4].anims.size() == 2);

    // wait(stop_condition=): the frames until it holds; wait_until gives up after max_time
    CHECK(audit_scene("        s = Dot(LEFT * 3)\n        s.add_updater(lambda m, dt: m.shift(RIGHT * 2 * dt))\n        self.add(s)\n"
                      "        self.wait(5, stop_condition=lambda: s.get_center()[0] > -1)\n"
                      "        self.wait_until(lambda: s.get_center()[0] > 50, max_time=0.5)\n", pr, info));
    pr.fps = 30;
    mc::resolve_stop_conditions(pr);
    info = mc::EvalInfo();
    mc::evaluate(pr, 1e18, &info);
    CHECK(frames({31, 15}) && at("s", -0.06667, 0));

    // The order of the scene: Scene.add keeps the foreground on top; next_section(skip_animations=True) leaves the result without frames
    CHECK(audit_scene("        a = Dot()\n        b = Dot(RIGHT)\n        c = Dot(UP)\n        self.add(a, b, c)\n        self.add_foreground_mobject(a)\n"
                      "        self.play(FadeOut(b), run_time=0.1)\n        self.add(b)\n        self.bring_to_back(c)\n        self.wait(0.1)\n", pr, info, 1e18));
    {
        auto scene = mc::evaluate(pr, 1e18);
        CHECK(scene.mobjects.size() == 3 && near(scene.mobjects[0]->get_center().y, 1) && near(scene.mobjects[1]->get_center().x, 1) &&
              near(scene.mobjects[2]->get_center().x, 0));
    }
    CHECK(audit_scene("        e = Dot()\n        self.add(e)\n        self.next_section('x', skip_animations=True)\n        self.play(e.animate.shift(LEFT))\n"
                      "        self.next_section()\n        self.wait(0.1)\n", pr, info, 1e18));
    CHECK(near(length(), 0.1, 1e-6) && at("e", -1, 0));

    // a = d.animate.shift(UP); d.shift(RIGHT); play(a): the target was made before the shift. The importer says so, the runner writes it
    const std::string early = "        d = Dot()\n        self.add(d)\n        a = d.animate(run_time=0.5).shift(UP)\n        d.shift(RIGHT)\n        self.play(a)\n";
    notes.clear();
    CHECK(audit_scene(early, pr, info, 0, &notes) && notes.size() == 1);
    {
        FlatScript flat;
        std::string why;
        CHECK(run_script("from manim import *\nclass A(Scene):\n    def construct(self):\n" + early +
                         "        x = FadeOut(d)\n        x.run_time = 1 / 3\n        self.play(x)\n", "", "", flat, why));
        CHECK(flat.code.find("generate_target()") < flat.code.find("dot_1.shift(") && flat.code.find("MoveToTarget(dot_1, run_time=0.5)") != std::string::npos);
        CHECK(flat.code.find("FadeOut(dot_1).set_run_time(0.3333333333333333)") != std::string::npos);
        notes.clear();
        CHECK(mc::Project::from_python(flat.code, pr, &notes) && notes.empty());
        info = mc::EvalInfo();
        mc::evaluate(pr, 0.5, &info);
        CHECK(at("dot_1", 0, 1) && near(length(), 0.5 + 1.0 / 3, 1e-6));
    }

    // LaggedStartMap with a function: the runner writes the animations out
    {
        FlatScript flat;
        std::string why;
        CHECK(run_script("from manim import *\nclass A(Scene):\n    def construct(self):\n        g = VGroup(Dot(), Dot())\n"
                         "        self.play(LaggedStartMap(Transform, g, lambda m: (m, Square().move_to(m)), lag_ratio=0.5))\n", "", "", flat, why));
        CHECK(flat.code.find("LaggedStart(Transform(dot_1, square_1), Transform(dot_2, square_2), run_time=2, lag_ratio=0.5)") != std::string::npos);
    }
    // UpdateFromAlphaFunc that moves another mobject: that one is in the still picture until the play ends
    CHECK(audit_scene("        a = Square()\n        b = Square()\n        self.add(a, b)\n        self.play(UpdateFromAlphaFunc(b, lambda m, al: a.move_to(UP * al)), run_time=0.5)\n",
                      pr, info, 1e18, &notes));
    CHECK(info.warnings.empty() && at("a", 0, 1));

    // Updaters in groups: an introducer copies its mobject before it is suspended (the copies go on moving); a mobject of two groups
    // of a Succession has two places in the Group the scene keeps, and is updated twice per frame from then on
    auto at30 = [&](const std::string& body) {
        if (!audit_scene(body, pr, info)) return false;
        pr.fps = 30;
        info = mc::EvalInfo();
        mc::evaluate(pr, 1e18, &info);
        return true;
    };
    const std::string moving = "        d = Dot()\n        d.add_updater(lambda m, dt: m.shift(RIGHT * dt))\n        e = Dot(UP)\n";
    CHECK(at30(moving + "        self.play(AnimationGroup(FadeIn(d)), run_time=0.3)\n        self.wait(0.1)\n"));
    CHECK(at("d", 0.33333, 0));
    CHECK(at30(moving + "        e.add_updater(lambda m: m.next_to(d, UP))\n        self.add(e, d)\n        self.wait(0.1)\n"
                        "        self.play(Succession(AnimationGroup(d.animate.shift(DOWN)), LaggedStart(e.animate.set_color(RED), d.animate.shift(UP))), run_time=0.6)\n"
                        "        self.wait(0.1)\n"));
    CHECK(at("d", 0.43333, 1) && at("e", 0.43333, 1.41));
    // all .animate of one mobject share the last target, those of a group inside the group as well: it goes down at once
    const std::string three = "        d = Dot()\n        self.add(d)\n        self.play(Succession(d.animate.shift(UP), Succession(d.animate.shift(RIGHT), d.animate.shift(DOWN))), run_time=1)\n";
    CHECK(audit_scene(three, pr, info, 0.3) && at("d", 0, -0.98855));
    // AnimationGroup(group=g): the scene keeps g
    CHECK(audit_scene("        a = Square()\n        b = Circle()\n        g = VGroup(a, b)\n        self.play(AnimationGroup(FadeIn(a), FadeIn(b), group=g, run_time=0.4))\n",
                      pr, info, 1e18));
    { auto scene = mc::evaluate(pr, 1e18); CHECK(scene.mobjects.size() == 1 && scene.mobjects[0]->submobjects.size() == 2); }
    // the second parameter of a rate function by its name
    CHECK(near(rate_func_by_name("lambda t: smooth(t, inflection=5)")(0.25), 0.173105, 1e-5));

    // self.mobjects: the empty mobject of a Wait and the Group of an AnimationGroup are in it (they take their place in a LaggedStart),
    // a loop over it goes on over the old list
    {
        FlatScript flat;
        std::string why;
        CHECK(run_script("from manim import *\nclass A(Scene):\n    def construct(self):\n        a = Square()\n        b = Circle()\n        self.add(a, b)\n"
                         "        self.wait(0.1)\n        self.play(AnimationGroup(a.animate.shift(UP), Create(Dot())))\n"
                         "        for m in self.mobjects:\n            self.play(FadeOut(m))\n        self.wait(0.1 + len(self.mobjects))\n", "", "", flat, why));
        CHECK(flat.code.find("mobject_1 = Mobject()") != std::string::npos && flat.code.find("group_1 = Group(square_1)") != std::string::npos);
        CHECK(flat.code.find("self.add(group_1, dot_1)") != std::string::npos && flat.code.find("self.wait(0.1)\n", flat.code.find("FadeOut(dot_1)")) != std::string::npos);
        size_t plays = 0;
        for (size_t k = flat.code.find("self.play(FadeOut("); k != std::string::npos; k = flat.code.find("self.play(FadeOut(", k + 1)) ++plays;
        CHECK(plays == 4);
    }

    // squish_rate_func(...) kept in a variable, around a lambda
    CHECK(audit_scene("        d = Dot()\n        self.add(d)\n        f = squish_rate_func(lambda t: t * t, 0.2, 0.6)\n"
                      "        self.play(d.animate.shift(RIGHT), rate_func=f, run_time=1)\n", pr, info, 0.4) && at("d", 0.25, 0));
    // def update(m, dt=0): Manim gives it dt because of the name
    CHECK(audit_scene("        d = Dot()\n        def down(m, dt=0):\n            m.shift(DOWN * dt)\n        d.add_updater(down)\n        self.add(d)\n        self.wait(1)\n",
                      pr, info, 0.5) && at("d", 0, -0.5));
    {   // setup() before construct() and tear_down() after it, those of a base class too
        Project q;
        CHECK(Project::from_python("from manim import *\nclass Base(Scene):\n    def setup(self):\n        self.add(Dot(LEFT))\n    def tear_down(self):\n        self.wait(0.5)\n"
                                   "class A(Base):\n    def construct(self):\n        self.wait(0.25)\n", q));
        CHECK(q.steps.size() == 2 && near(q.steps.back().duration, 0.5) && q.objects.size() == 1 && q.objects[0].type == "Dot");
    }
    {   // a rate function with if / else is one expression, the default of a parameter has its value; a changed self.mobjects is what is shown
        FlatScript flat;
        std::string why;
        CHECK(run_script("from manim import *\nclass A(Scene):\n    def construct(self):\n        a, b = Dot(LEFT), Dot(RIGHT)\n        self.add(a, b)\n"
                         "        def up(t, n=4):\n            k = int(t * n)\n            if k >= n:\n                k = n\n            return k / n\n"
                         "        self.play(a.animate.shift(UP), rate_func=up)\n        self.mobjects.remove(b)\n        self.wait(0.1)\n"
                         "    def tear_down(self):\n        self.wait(0.7)\n", "", "", flat, why));
        CHECK(flat.code.find("lambda t, n=4: (n if int(t * n) >= n else int(t * n)) / n") != std::string::npos);
        const size_t clear = flat.code.find("self.clear()\n        self.add(dot_1)\n");
        CHECK(clear != std::string::npos && flat.code.find("self.wait(0.7)", clear) != std::string::npos);
    }
}
