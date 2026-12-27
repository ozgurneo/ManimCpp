// Basic checks of the engine against values measured in Manim CE.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "core/expr.h"
#include "core/geometry.h"
#include "core/graphing.h"
#include "core/image_file.h"
#include "core/svg.h"
#include "core/three_d.h"
#include "core/tex.h"
#include "core/animation.h"
#include "core/rate_functions.h"
#include "model/manim_api.h"
#include "model/manimized.h"
#include "model/project.h"
#include "model/py_run.h"
#include "model/registry.h"

using namespace mc;

static int failures = 0;
#define CHECK(cond)                                                          \
    do {                                                                     \
        if (!(cond)) { std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); ++failures; } \
    } while (0)
static bool near(double a, double b, double tol = 1e-3) { return std::abs(a - b) < tol; }

// The scenes of the audit against Manim (tests/audit/<area>.inc, one file per area). `body` is the body of construct(),
// each line indented by 8 spaces. Imports it and evaluates it at time t; false when the importer refuses the script.
static bool audit_scene(const std::string& body, mc::Project& pr, mc::EvalInfo& info, double t = 0, std::vector<std::string>* notes = nullptr) {
    pr = mc::Project();
    info = mc::EvalInfo();
    std::vector<std::string> said;
    if (!mc::Project::from_python("from manim import *\n\nclass A(Scene):\n    def construct(self):\n" + body, pr, notes ? notes : &said)) return false;
    mc::evaluate(pr, t, &info);
    return true;
}

int main() {
    struct Flush { ~Flush() { std::fflush(stdout); } } flush;  // before the libraries shut down: what is printed was lost there now and then
    manim_api().load(find_data_file("manim_api.json"));
    Registry::get().rebuild();
    // The formulas of these tests are kept, compiled, in tests/cache (and the code colours next to them), so the tests
    // give the same result on a machine without LaTeX or Pygments (GitHub's) as on one with them. A test with a new
    // formula writes its file there when it is run on a machine that has LaTeX: commit that file with the test.
    tex_directory() = "tests/cache/Tex";

    // geometry, values from Manim CE
    auto c = Circle();
    CHECK(c->num_curves() == 8);
    CHECK(near(c->width(), 2.0, 0.01));
    auto sq = Square();
    CHECK(near(sq->width(), 2.0) && near(sq->height(), 2.0));
    auto ar = Arrow();
    CHECK(near(ar->start_point().x, -0.75) && near(ar->submobjects[0]->get_critical_point(RIGHT).x, 0.75));
    CHECK(DashedLine()->submobjects.size() == 20);
    auto np = NumberPlane();
    CHECK(np->submobjects.size() == 4 && np->submobjects[0]->submobjects.empty());  // [faded_lines, background_lines, x_axis, y_axis]
    CHECK(np->submobjects[1]->submobjects.size() == 22);  // 7 parallel to x (incl. 0) + 15 parallel to y
    auto t = Text("A");
    // The default font is the system's (as in Manim): 0.486 with Windows' default, 0.449 with macOS' (Verdana).
    CHECK(near(t->height(), 0.486, 0.05));
    CHECK(Text("Hello World")->submobjects.size() == 10);
    {   // Text(width=, height=, should_center=) and the data of the font_size setter
        TextOptions ow; ow.width = 6;
        auto tw = Text("Wide", 48, "", "NORMAL", "NORMAL", -1, ow);
        CHECK(near(tw->width(), 6, 1e-6) && tw->attrs.count("text_initial_height") && near(tw->attrs["text_font_size"], 48));
        TextOptions oh; oh.height = 1;
        CHECK(near(Text("Wide", 48, "", "NORMAL", "NORMAL", -1, oh)->height(), 1, 1e-6));
        TextOptions oc; oc.should_center = false;
        auto tn = Text("Wide", 48, "", "NORMAL", "NORMAL", -1, oc), td = Text("Wide");
        CHECK(near(tn->width(), td->width(), 1e-9) && tn->get_center().norm() > 1);
        CHECK(near(Text("Wide")->get_center().norm(), 0, 1e-9));
    }
    {   // Text: t2c / t2g / gradient colour the characters by index, disable_ligatures keeps a submobject for every character
        TextOptions o;
        o.t2c = {{"world", Color{1, 0, 0, 1}}};
        auto tc = Text("Hello world", 48, "", "NORMAL", "NORMAL", -1, o);
        CHECK(tc->submobjects.size() == 10 && near(tc->submobjects[5]->fill_color.r, 1) && near(tc->submobjects[5]->fill_color.g, 0));
        CHECK(near(tc->submobjects[4]->fill_color.g, 1));
        TextOptions g;
        g.gradient = {Color{1, 0, 0, 1}, Color{0, 0, 1, 1}};
        auto tg = Text("abc", 48, "", "NORMAL", "NORMAL", -1, g);
        CHECK(near(tg->submobjects[0]->fill_color.r, 1) && near(tg->submobjects[2]->fill_color.b, 1));
        TextOptions l;
        l.disable_ligatures = true;
        auto tl = Text("a b\tc", 48, "", "NORMAL", "NORMAL", -1, l);
        CHECK(tl->submobjects.size() == 5);
        CHECK(near(tl->submobjects[1]->fill_opacity, 0) && near(tl->submobjects[0]->fill_opacity, 1));
        // line_spacing: lines are font_size * (1 + line_spacing) apart; -1 is the default (1.3)
        CHECK(Text("a\na", 48, "", "NORMAL", "NORMAL", 2)->height() > Text("a\na")->height() * 1.5);
        CHECK(near(Text("a\na", 48, "", "NORMAL", "NORMAL", 0.3)->height(), Text("a\na")->height(), 1e-6));
    }

    // rate functions
    CHECK(near(smooth(0), 0) && near(smooth(1), 1) && near(smooth(0.5), 0.5));
    CHECK(near(there_and_back(0.5), 1));
    CHECK(rate_func_names().size() >= 45);

    // alignment: circle (8 curves) -> square (4 curves)
    auto a = Circle(), b = Square();
    a->align_data(*b);
    CHECK(a->points.size() == b->points.size());

    // transform ends on the target
    auto src = Circle();
    auto dst = Square();
    dst->shift(RIGHT * 2);
    Transform tr(src, dst);
    tr.begin();
    tr.finish();
    CHECK(near(src->get_center().x, 2.0, 1e-6));

    // Create at 0.5 draws half of the outline
    auto cc = Circle();
    Create cr(cc);
    cr.begin();
    cr.interpolate(0.5);
    CHECK(cc->has_points());

    // project evaluation and Python export
    Project p;
    p.objects.push_back({"circle1", "Circle", {{"radius", 1.5}, {"color", "#58C4DD"}}, false});
    Step s;
    s.kind = StepKind::Play;
    s.anims.push_back({"Create", {{"mobject", "circle1"}}});
    p.steps.push_back(s);
    Step w;
    w.kind = StepKind::Wait;
    w.duration = 2;
    p.steps.push_back(w);
    EvalInfo info;
    Scene sc = evaluate(p, 10, &info);
    CHECK(near(info.total, 3.0));
    CHECK(sc.mobjects.size() == 1);
    std::string py = p.to_python();
    CHECK(py.find("circle1 = Circle(radius=1.5, color=BLUE)") != std::string::npos);
    CHECK(py.find("self.play(Create(circle1))") != std::string::npos);
    CHECK(py.find("self.wait(2.0)") != std::string::npos);

    // Python -> project is the inverse of the export
    {
        Project back;
        std::vector<std::string> notes;
        CHECK(Project::from_python(py, back, &notes));
        CHECK(notes.empty());
        CHECK(back.objects.size() == 1 && back.steps.size() == 2);
        CHECK(back.to_python() == py);

        Project ex;
        if (ex.load_python("examples/intro.py")) {
            std::string code = ex.to_python();
            Project ex2;
            notes.clear();
            CHECK(Project::from_python(code, ex2, &notes));
            CHECK(notes.empty());
            CHECK(ex2.objects.size() == ex.objects.size() && ex2.steps.size() == ex.steps.size());
            CHECK(ex2.to_python() == code);
            EvalInfo a, b;
            evaluate(ex, 1e18, &a);
            evaluate(ex2, 1e18, &b);
            CHECK(near(a.total, b.total));
        } else {
            std::printf("note: examples/intro.py not found, skipping its round trip\n");
        }

        // code written by hand, not in the exporter's exact style
        const char* hand =
            "from manim import *\n"
            "class Demo(Scene):\n"
            "    def construct(self):\n"
            "        self.camera.background_color = \"#101010\"\n"
            "        c = Circle(2, color=BLUE, fill_opacity=0.5).shift(LEFT).to_corner(UR, buff=1)  # method calls\n"
            "        s = Square(side_length=3).move_to(2 * RIGHT + UP)\n"
            "        t = Text('Hi', font_size=72)\n"
            "        self.add(s)\n"
            "        d = Dot().apply_over_attr_arrays(2)\n"
            "        # intro\n"
            "        self.play(Write(t), s.animate(run_time=2).rotate(PI / 2),\n"
            "                  run_time=1.5)\n"
            "        self.wait()\n"
            "        self.play(LaggedStart(FadeOut(t), FadeOut(s), lag_ratio=0.3))\n"
            "        for i in range(3):\n"
            "            self.wait(0.1)\n";
        Project h;
        notes.clear();
        CHECK(Project::from_python(hand, h, &notes));
        CHECK(h.scene_name == "Demo" && h.background == "#101010");
        CHECK(h.object("s") && h.object("t") && h.object("c"));
        CHECK(!h.object("d"));  // .apply_over_attr_arrays() is not a method the editor has: the line is kept as Python
        if (h.object("c")) {
            auto& c = *h.object("c");
            CHECK(near(c.params["radius"].get<double>(), 2.0));
            CHECK(c.methods.size() == 2 && c.methods[0].name == "shift" && c.methods[1].name == "to_corner");
            if (c.methods.size() == 2) CHECK(near(c.methods[1].params["buff"].get<double>(), 1.0));
            // evaluated: top-right corner with a margin of 1
            EvalInfo hi;
            evaluate(h, 0, &hi, EvalOptions{true});
            auto it = hi.objects.find("c");
            CHECK(it != hi.objects.end());
            if (it != hi.objects.end()) {
                Vec3 ur = it->second->get_critical_point(UR);
                CHECK(near(ur.x, 8.0 * 16 / 9 / 2 - 1, 1e-6) && near(ur.y, 3.0, 1e-6));
            }
            CHECK(h.to_python().find("c = Circle(radius=2.0, color=BLUE, fill_opacity=0.5).shift(LEFT).to_corner(UR, 1.0)") != std::string::npos);
        }
        if (h.object("s")) {
            CHECK(h.object("s")->add_at_start);
            CHECK(near(h.object("s")->params["side_length"].get<double>(), 3.0));
            CHECK(near(h.object("s")->params["position"][0].get<double>(), 2.0));
        }
        if (h.object("t")) CHECK(h.object("t")->params["text"] == "Hi");
        // steps: code (d = ...), play, wait, play (lagged), the for loop unrolled into three waits
        CHECK(h.steps.size() == 7);
        if (h.steps.size() == 7) {
            CHECK(h.steps[0].kind == StepKind::Code);
            CHECK(h.steps[1].kind == StepKind::Play && h.steps[1].anims.size() == 2 && h.steps[1].label == "intro");
            CHECK(near(h.steps[1].run_time, 1.5));
            CHECK(h.steps[1].anims[1].type == "animate.rotate");
            CHECK(near(h.steps[1].anims[1].params["angle"].get<double>(), PI / 2));
            CHECK(near(h.steps[1].anims[1].params["run_time"].get<double>(), 2.0));
            CHECK(h.steps[2].kind == StepKind::Wait && near(h.steps[2].duration, 1.0));
            CHECK(h.steps[3].kind == StepKind::Play && near(h.steps[3].lag_ratio, 0.3));
            for (int k = 4; k < 7; ++k) CHECK(h.steps[k].kind == StepKind::Wait && near(h.steps[k].duration, 0.1));
        }
        {   // variables, loops, conditions, comprehensions, f-strings and one-line functions are unrolled by the importer
            const char* loops =
                "from manim import *\n"
                "R = 0.5\n"
                "COLORS = [RED, GREEN, BLUE]\n"
                "def h(x):\n"
                "    return 1 + x / 2\n"
                "class L(Scene):\n"
                "    def construct(self):\n"
                "        n = len(COLORS)\n"
                "        dots = VGroup()\n"
                "        for i, c in enumerate(COLORS):\n"
                "            d = Circle(radius=R, color=c)\n"
                "            d.move_to(RIGHT * 2 * (i - 1))\n"
                "            if i % 2 == 0:\n"
                "                d.set_fill(opacity=0.5)\n"
                "            dots.add(d)\n"
                "        labels = VGroup(*[Text(f\"c{i + 1}\") for i in range(n)])\n"
                "        for lab, d in zip(labels, dots):\n"
                "            lab.next_to(d, DOWN)\n"
                "        bar = Rectangle(width=1, height=h(2))\n"
                "        step = 0.5\n"
                "        for k in range(2):\n"
                "            self.play(dots.animate.shift(UP * step))\n"
                "            step += 0.25\n"
                "        if len(dots) > 5:\n"
                "            self.play(FadeOut(dots))\n"
                "        else:\n"
                "            self.play(Indicate(dots[len(dots) - 1]))\n"
                "        while step < 1.5:\n"
                "            step += 0.5\n"
                "        self.wait(step)\n"
                "        while dots.width > 1:\n"
                "            self.wait()\n";
            Project lp;
            CHECK(Project::from_python(loops, lp));
            CHECK(lp.object("d_0") && lp.object("d_1") && lp.object("d_2") && !lp.object("d"));
            if (lp.object("d_1")) CHECK(lp.object("d_1")->params["color"] == "#83C167" && near(lp.object("d_1")->params["radius"].get<double>(), 0.5));
            if (lp.object("bar")) CHECK(near(lp.object("bar")->params["height"].get<double>(), 2.0));
            if (lp.object("text2")) CHECK(lp.object("text2")->params["text"] == "c2");
            CHECK(lp.object("bar") && lp.object("text2"));
            int plays = 0, codes = 0;
            for (auto& s : lp.steps) { plays += s.kind == StepKind::Play; codes += s.kind == StepKind::Code; }
            CHECK(plays == 3 && codes == 1);  // the second while loop is the only thing kept as Python
            if (lp.steps.size() >= 2) CHECK(lp.steps[lp.steps.size() - 2].kind == StepKind::Wait && near(lp.steps[lp.steps.size() - 2].duration, 1.5));
            std::string py = lp.to_python();
            CHECK(py.find("shift(0.75 * UP)") != std::string::npos || py.find("shift(UP * 0.75)") != std::string::npos);
            CHECK(py.find("Indicate(dots[2])") != std::string::npos);
            EvalInfo li;
            evaluate(lp, 0, &li, EvalOptions{true});
            auto d2 = li.objects.find("d_2");
            CHECK(d2 != li.objects.end());
            if (d2 != li.objects.end()) {
                CHECK(near(d2->second->get_center().x, 2.0, 1e-6) && near(d2->second->fill_opacity, 0.5));
                CHECK(near(d2->second->fill_color.b, parse_color("BLUE").b, 1e-6));  // set_fill(opacity=...) keeps the colour
            }
        }
        {   // MovingCameraScene: self.camera.frame is an object, and the camera shows what is inside it
            const char* moving =
                "from manim import *\n"
                "class M(MovingCameraScene):\n"
                "    def construct(self):\n"
                "        d = Dot(RIGHT * 2)\n"
                "        sq = Square().shift(LEFT)\n"
                "        self.add(d, sq)\n"
                "        self.camera.frame.save_state()\n"
                "        self.play(self.camera.frame.animate.scale(0.5).move_to(d))\n"
                "        self.play(self.camera.auto_zoom([sq], margin=1))\n"
                "        sq.width = 1\n"
                "        sq.color = RED\n";
            Project mp;
            CHECK(Project::from_python(moving, mp));
            CHECK(mp.moving_camera() && mp.object("frame") && mp.steps.size() == 4);
            Scene s1 = evaluate(mp, 1.0);
            CHECK(s1.camera.moving && near(s1.camera.moving_center.x, 2.0, 1e-6) && near(s1.camera.moving_height, 4.0, 1e-6));
            EvalInfo mi;
            Scene s2 = evaluate(mp, 2.0, &mi);
            CHECK(near(s2.camera.moving_center.x, -1.0, 1e-6) && near(s2.camera.moving_height, 3.0, 1e-6));  // the square plus the margin
            auto sq = mi.objects.find("sq");
            CHECK(sq != mi.objects.end() && near(sq->second->width(), 1.0, 1e-6) && near(sq->second->stroke_color.g, parse_color("RED").g, 1e-6));
            std::string py = mp.to_python();
            CHECK(py.find("class M(MovingCameraScene):") != std::string::npos && py.find("frame = self.camera.frame") != std::string::npos);
            CHECK(py.find("self.play(self.camera.auto_zoom([sq], margin=1.0))") != std::string::npos);
            Project again;
            CHECK(Project::from_python(py, again) && again.moving_camera() && again.steps.size() == mp.steps.size());
            // a picture taken through the frame: the dot is in the middle of it at t = 1
            auto cam = mp.camera(160, 90);
            cam.view = s1.camera;
            Frame f(160, 90);
            render_mobjects(f, s1.mobjects, cam);
            const uint8_t* px = f.data() + 45 * f.stride() + 80 * 4;
            CHECK(px[0] > 200 && px[1] > 200 && px[2] > 200);
        }
        {   // ZoomedScene
            const char* zoom =
                "from manim import *\n"
                "class Z(ZoomedScene):\n"
                "    def __init__(self, **kwargs):\n"
                "        ZoomedScene.__init__(self, zoom_factor=0.3, zoomed_display_height=1, zoomed_display_width=6, **kwargs)\n"
                "    def construct(self):\n"
                "        dot = Dot().set_color(GREEN)\n"
                "        self.add(dot)\n"
                "        self.wait(1)\n"
                "        self.activate_zooming(animate=False)\n"
                "        self.play(self.zoomed_camera.frame.animate.scale(2))\n";
            Project zp;
            CHECK(Project::from_python(zoom, zp));
            CHECK(zp.zoomed() && zp.object("zoomed_frame") && zp.object("zoomed_display") && zp.steps.size() == 3);
            EvalInfo zi;
            Scene before = evaluate(zp, 0.5, &zi);
            CHECK(zi.objects.count("zoomed_display") && !zi.objects["zoomed_display"]->view_of);
            Scene after = evaluate(zp, 1.0, &zi);
            auto display = zi.objects["zoomed_display"];
            auto zf = zi.objects["zoomed_frame"];
            CHECK(display && display->view_of == zf && near(zf->width(), 1.8, 1e-6) && near(zf->height(), 0.3, 1e-6));
            CHECK(after.mobjects.size() == 5 && after.mobjects.back() == display);  // in front (add_foreground_mobjects lists both twice: Scene.add(*new, *foreground))
            auto cam = zp.camera(320, 180);
            Frame f(320, 180);
            render_mobjects(f, after.mobjects, cam);
            CHECK(display->image && display->image->width == (int)(320 * 6 / (8.0 * 16 / 9)));
            Vec3 c = display->get_center();  // the green dot, enlarged, in the middle of the display
            int x = (int)((c.x / (8.0 * 16 / 9) + 0.5) * 320), y = (int)((0.5 - c.y / 8.0) * 180);
            const uint8_t* px = f.data() + y * f.stride() + x * 4;
            CHECK(px[1] > 150 && px[2] < 160);
            std::string py = zp.to_python();
            CHECK(py.find("ZoomedScene.__init__(self, zoom_factor=0.3") != std::string::npos && py.find("self.activate_zooming()") != std::string::npos);
            Project again;
            CHECK(Project::from_python(py, again) && again.zoomed() && again.steps.size() == 3);
            if (again.object("zoomed_frame")) CHECK(near(again.object("zoomed_frame")->params["zoom_factor"].get<double>(), 0.3));
        }
        {   // remove_updater, move_camera(added_anims=...), set_fill_by_value, Code
            const char* small =
                "from manim import *\n"
                "class S(ThreeDScene):\n"
                "    def construct(self):\n"
                "        dot = Dot(LEFT)\n"
                "        label = Square()\n"
                "        follow = lambda m: m.move_to(dot)\n"
                "        label.add_updater(follow)\n"
                "        self.add(dot, label)\n"
                "        self.play(dot.animate.shift(RIGHT * 2))\n"
                "        label.remove_updater(follow)\n"
                "        self.move_camera(phi=60 * DEGREES, added_anims=[dot.animate.shift(RIGHT * 2)], run_time=2)\n";
            Project sp;
            CHECK(Project::from_python(small, sp));
            CHECK(sp.steps.size() == 3 && sp.steps.back().kind == StepKind::Play && sp.steps.back().method == "move_camera");
            EvalInfo si;
            Scene mid = evaluate(sp, 2.0, &si);
            CHECK(near(mid.camera.phi, 30 * DEGREES, 1e-6));
            CHECK(near(si.objects["dot"]->get_center().x, 2.0, 1e-6) && near(si.objects["label"]->get_center().x, 1.0, 1e-6));
            CHECK(near(si.total, 3.0));
            std::string py = sp.to_python();
            CHECK(py.find("self.move_camera(phi=60 * DEGREES, added_anims=[dot.animate.shift(2.0 * RIGHT)], run_time=2.0)") != std::string::npos);
            Project sp2;
            CHECK(Project::from_python(py, sp2) && sp2.steps.size() == 3 && sp2.steps.back().method == "move_camera");

            CodeConfig cc;
            cc.code = "def f(x):\n\n    return x  # same\n";
            cc.language = "python";
            auto code = Code(cc);
            CHECK(code->submobjects.size() == 3);  // background, line numbers, lines
            if (code->submobjects.size() == 3) {
                CHECK(code->submobjects[2]->submobjects.size() == 3 && code->submobjects[1]->submobjects.size() == 3);
                CHECK(code->submobjects[2]->submobjects[0]->submobjects.size() == 8);  // def f(x): without the alignment glyphs
                CHECK(code->submobjects[0]->width() > code->submobjects[2]->width() + 0.5);
                auto& def_d = code->submobjects[2]->submobjects[0]->submobjects[0];
                CHECK(near(def_d->fill_color.b, 0.0, 1e-6) && def_d->fill_color.r > 0.7);  // a keyword: #cdcd00
            }
        }
        // arrange a group; align and match methods
        const char* group =
            "class G(Scene):\n"
            "    def construct(self):\n"
            "        a = Square(side_length=1.0)\n"
            "        b = Square(side_length=2.0)\n"
            "        g = VGroup(a, b).arrange(DOWN, buff=0.5)\n"
            "        c = Circle().match_width(a).align_to(b, UP).set_x(3)\n";
        Project gp;
        CHECK(Project::from_python(group, gp, &notes));
        {
            EvalInfo gi;
            evaluate(gp, 0, &gi, EvalOptions{true});
            auto ga = gi.objects.find("a"), gb = gi.objects.find("b"), gc = gi.objects.find("c");
            CHECK(ga != gi.objects.end() && gb != gi.objects.end() && gc != gi.objects.end());
            if (ga != gi.objects.end() && gb != gi.objects.end() && gc != gi.objects.end()) {
                // a (height 1) above b (height 2) with a gap of 0.5, the pair centred: total height 3.5
                CHECK(near(ga->second->get_critical_point(UP).y, 1.75) && near(gb->second->get_critical_point(DOWN).y, -1.75));
                CHECK(near(ga->second->get_critical_point(DOWN).y - gb->second->get_critical_point(UP).y, 0.5));
                CHECK(near(gc->second->width(), 1.0, 0.01));
                CHECK(near(gc->second->get_critical_point(UP).y, gb->second->get_critical_point(UP).y));
                CHECK(near(gc->second->get_center().x, 3.0));
            }
        }

        // typo check
        const char* typos =
            "class T(Scene):\n"
            "    def construct(self):\n"
            "        c = Circle(raduis=2, color=REDD)\n"
            "        q = Sqare()\n"
            "        self.play(Crate(c))\n"
            "        self.play(FadeOut(cc), c.animate.shfit(UP))\n"
            "        self.paly(Create(c))\n"
            "        self.play(Create(c, rate_func=smoth))\n"
            "        ok = Circle(radius=1, sheen_factor=0.5)\n";  // a real Manim parameter the editor has no field for
        std::vector<std::string> issues;
        Project tp;
        CHECK(Project::from_python(typos, tp, nullptr, nullptr, &issues));
        auto has = [&](const char* text) {
            for (auto& i : issues) if (i.find(text) != std::string::npos) return true;
            std::printf("  missing issue: %s\n", text);
            return false;
        };
        CHECK(has("line 3: Circle has no parameter 'raduis'. Did you mean 'radius'?"));
        CHECK(has("'REDD' is not a Manim colour. Did you mean 'RED'?"));
        CHECK(has("line 4: no Manim class named 'Sqare'. Did you mean 'Square'?"));
        CHECK(has("line 5: no Manim animation named 'Crate'. Did you mean 'Create'?"));
        CHECK(has("line 6: no object named 'cc'. Did you mean 'c'?"));
        CHECK(has("no method 'shfit' after .animate. Did you mean 'shift'?"));
        CHECK(has("line 7: Scene has no attribute 'paly'. Did you mean 'play'?"));
        CHECK(has("'smoth' is not a rate function. Did you mean 'smooth'?"));
        if (manim_api().loaded) {
            CHECK(issues.size() == 8);  // nothing reported for the valid sheen_factor line
            for (auto& i : issues) if (i.find("line 9") != std::string::npos) { CHECK(false); std::printf("  %s\n", i.c_str()); }
        }

        // completion
        auto complete = [](std::string code, bool force = false) {
            size_t cur = code.find('|');
            code.erase(cur, 1);
            size_t from = 0;
            std::vector<std::string> labels;
            for (auto& c : python_completions(code, cur, &from, force)) labels.push_back(c.label);
            return labels;
        };
        auto in = [](const std::vector<std::string>& v, const char* s) { return std::find(v.begin(), v.end(), s) != v.end(); };
        const std::string head = "class T(Scene):\n    def construct(self):\n        sq = Square()\n        ";
        auto v = complete(head + "c = Cir|");
        CHECK(!v.empty() && v[0] == "Circle");
        v = complete(head + "c = Circle(|");
        CHECK(in(v, "radius=") && in(v, "color=") && in(v, "fill_opacity="));
        if (manim_api().loaded) CHECK(in(v, "sheen_factor="));  // inherited from VMobject
        v = complete(head + "c = Circle(radius=2, r|");
        CHECK(!in(v, "radius="));  // already used
        v = complete(head + "c = Circle(color=|");
        CHECK(in(v, "RED") && in(v, "BLUE") && !in(v, "radius="));
        v = complete(head + "c = Circle(color=RE|");
        CHECK(!v.empty() && v[0] == "RED");
        v = complete(head + "self.|");
        CHECK(in(v, "play") && in(v, "wait") && in(v, "add"));
        v = complete(head + "self.play(|");
        CHECK(in(v, "Create") && in(v, "sq") && in(v, "run_time="));
        v = complete(head + "self.play(Create(|");
        CHECK(in(v, "sq") && in(v, "rate_func="));
        v = complete(head + "self.play(Create(sq, rate_func=|");
        CHECK(in(v, "smooth") && in(v, "linear"));
        v = complete(head + "self.play(sq.|");
        CHECK(in(v, "animate"));
        v = complete(head + "self.play(sq.animate.|");
        CHECK(in(v, "shift") && in(v, "set_color") && !in(v, "play"));
        v = complete(head + "self.play(sq.animate(run_time=2).sh|");
        CHECK(!v.empty() && v[0] == "shift");
        v = complete(head + "self.play(sq.animate.shift(|");
        CHECK(in(v, "UP") && in(v, "LEFT"));
        v = complete(head + "self.play(sq.animate.set_color(|");
        CHECK(in(v, "YELLOW"));
        v = complete(head + "self.add(|");
        CHECK(in(v, "sq") && !in(v, "Create"));
        CHECK(complete(head + "t = Text(\"Cir|").empty());   // inside a string
        CHECK(complete(head + "# Cir|").empty());             // inside a comment
        CHECK(complete(head + "x = 12|").empty());

        Project none;
        std::string err;
        CHECK(!Project::from_python("print('x')", none, nullptr, &err) && !err.empty());
    }

    // second batch of ported classes, values from Manim CE 0.22.1
    {
        auto br = Brace(*Square());
        CHECK(br->num_curves() == 25);
        CHECK(near(br->width(), 2.0) && near(br->height(), 0.27299, 1e-4) && near(br->get_center().y, -1.33649, 1e-4));
        CHECK(RegularPolygram(6)->num_curves() == 6 && RegularPolygram(5)->num_curves() == 5);
        CHECK(RegularPolygram(6)->subpaths().size() == 2);  // two triangles
        CHECK(DashedVMobject(*Circle())->submobjects.size() == 15);
        auto dl = DashedVMobject(*Line(), 4);
        CHECK(dl->submobjects.size() == 4);
        CHECK(near(dl->submobjects[0]->end_point().x, -0.75) && near(dl->submobjects[1]->start_point().x, -0.41667, 1e-4));
        auto l1 = Line(ORIGIN, RIGHT * 2), l2 = Line(ORIGIN, UP * 2);
        CHECK(near(Angle(*l1, *l2)->width(), 0.4));
        CHECK(Angle(*l1, *Line(UP, UP + RIGHT))->points.empty());  // parallel lines
        CHECK(near(AnnularSector()->width(), 2.0) && AnnularSector()->num_curves() == 18);
        CHECK(near(FullScreenRectangle()->width(), 14.2222, 1e-3) && near(UnitInterval()->width(), 10.0));
        CHECK(UnitInterval()->submobjects[0]->submobjects.size() == 11);
        auto tl = TangentLine(*Circle(), 0.25, 2);
        CHECK(near(tl->start_point().x, 1.0, 0.01) && near(tl->start_point().y, 1.0, 0.01) && near(tl->end_point().x, -1.0, 0.01));
        CHECK(ConvexHull({{-1, -1, 0}, {1, -1, 0}, {0, 0, 0}, {0, 1, 0}})->num_curves() == 3);
        CHECK(svg_path_points("M0 0h1v1.5e0h-1z").size() == 16);

        // a Succession only begins the active animation; Blink ends visible
        auto sq2 = Square();
        Scene sc;
        Blink bl(sq2, 0.5, 0.5, 2);
        CHECK(near(bl.run_time, 2.5));
        bl.add_to_scene(sc);
        bl.setup_scene(sc);
        CHECK(sc.in_family(sq2.get()));  // Scene.play adds the mobject of an animation that is not an introducer
        bl.begin();
        bl.interpolate(0.3);      // 0.75 s: off
        CHECK(sq2->stroke_opacity == 0);
        bl.finish();
        CHECK(sq2->stroke_opacity == 1);

        // CyclicReplace: each object ends where the next one was
        auto a1 = Square(), a2 = Circle();
        a2->shift(RIGHT * 3);
        auto cy = CyclicReplace({a1, a2});
        cy->begin();
        cy->finish();
        CHECK(near(a1->get_center().x, 3.0, 1e-6) && near(a2->get_center().x, 0.0, 1e-6));

        // new classes survive Python export and import, a point in place of an object included
        Project pr;
        pr.objects.push_back({"sq", "Square", json::object(), true, {}});
        pr.objects.push_back({"br", "Brace", {{"mobject", "sq"}, {"direction", {1, 0, 0}}}, true, {}});
        Step st;
        st.anims.push_back({"Flash", {{"point", {1.0, 2.0, 0.0}}, {"num_lines", 8}}});
        st.anims.push_back({"Circumscribe", {{"mobject", "sq"}, {"shape", "Circle"}, {"fade_out", true}}});
        pr.steps.push_back(st);
        std::string py = pr.to_python();
        CHECK(py.find("Brace(sq, direction=RIGHT)") != std::string::npos);
        CHECK(py.find("Flash(np.array([1.0, 2.0, 0.0]), num_lines=8)") != std::string::npos);
        CHECK(py.find("shape=Circle") != std::string::npos);
        Project back;
        CHECK(Project::from_python(py, back));
        CHECK(back.objects.size() == 2 && back.steps.size() == 1 && back.steps[0].anims.size() == 2);
        if (back.steps.size() == 1 && back.steps[0].anims.size() == 2) {
            CHECK(back.steps[0].anims[0].type == "Flash" && back.steps[0].anims[0].params["point"].is_array());
            CHECK(back.steps[0].anims[1].params.value("shape", "") == "Circle");
        }
        EvalInfo info;
        evaluate(pr, 0.5, &info);
        CHECK(info.warnings.empty() && info.python_only_animations == 0);
    }

    // Python lambdas, graphs, tips, animations of animations
    {
        CHECK(near(Lambda("lambda x: np.sin(x) * x**2").number(2.0), std::sin(2.0) * 4));
        CHECK(near(Lambda("lambda x: -x**2 + 2 * (x - 1) / 4").number(3.0), -8.0));
        CHECK(near(Lambda("lambda x: 1 if x > 0 else -1").number(-0.5), -1));
        CHECK(near(Lambda("lambda x, y: x**2 + y**2 - 1").number(1, 1), 1));
        Vec3 q = Lambda("lambda t: np.array([np.cos(t), np.sin(t), 0])").point(PI / 2);
        CHECK(near(q.x, 0) && near(q.y, 1));
        q = Lambda("lambda p: p + 0.5 * p[1] * RIGHT").map({1, 2, 0});
        CHECK(near(q.x, 2) && near(q.y, 2));
        bool threw = false;
        try { Lambda("lambda x: foo(x)").number(1); } catch (std::exception&) { threw = true; }
        CHECK(threw);
        auto g = FunctionGraph("lambda x: x", {-1, 1, 0.5});
        CHECK(g->num_curves() == 4 && near(g->width(), 2) && near(g->height(), 2));
        auto circ = ParametricFunction("lambda t: (np.cos(t), np.sin(t), 0)", {0, TAU, TAU / 8});
        CHECK(circ->num_curves() == 8 && near(circ->width(), 2.0, 0.01));
        // a closed smooth path: the handles at the seam are opposite
        Vec3 out = circ->points[1] - circ->points[0], in = circ->points.back() - circ->points[circ->points.size() - 2];
        CHECK(near(out.x, in.x, 1e-6) && near(out.y, in.y, 1e-6));

        auto arrow = Arrow(LEFT * 2, RIGHT * 2, 0, 6, 0.25, 5, 0.35, false, "ArrowCircleFilledTip");
        CHECK(arrow->submobjects.size() == 1 && arrow->submobjects[0]->type_name == "ArrowCircleFilledTip");
        CHECK(near(arrow->submobjects[0]->get_critical_point(RIGHT).x, 2) && near(arrow->end_point().x, 2 - 0.35));
        Vec3 c;
        double r, sa, an;
        bool arc_ok = arc_parameters(*Arc(2.0, 0.5, 2.0), c, r, sa, an);
        CHECK(arc_ok && near(r, 2, 0.01) && near(sa, 0.5, 0.01) && near(an, 2, 0.01) && near(c.norm(), 0, 0.01));

        Project pr;
        pr.objects.push_back({"sq", "Square", json::object(), false, {}});
        pr.objects.push_back({"c", "Circle", json::object(), false, {}});
        Step st;
        st.anims.push_back({"Succession", {{"animations", {"Create(sq)", "c.animate.shift(UP)"}}}});
        pr.steps.push_back(st);
        EvalInfo info;
        evaluate(pr, 0.5, &info);
        CHECK(info.warnings.empty() && near(info.total, 2.0));
        evaluate(pr, 2.0, &info);
        CHECK(info.objects.count("c") && near(info.objects["c"]->get_center().y, 1));
        std::string py = pr.to_python();
        CHECK(py.find("self.play(Succession(Create(sq), c.animate.shift(UP)))") != std::string::npos);
        Project back;
        CHECK(Project::from_python(py, back));
        CHECK(back.steps.size() == 1 && back.steps[0].anims.size() == 1 && back.steps[0].anims[0].type == "Succession");
    }

    // SVG and number formatting (no LaTeX needed)
    {
        auto shapes = parse_svg("<svg><defs><path id='p' d='M0 0h1v1z'/></defs><g id='a' transform='translate(2 3)' fill='#ff0000'>"
                                "<use xlink:href='#p' x='1'/><rect width='2' height='1' stroke='blue'/></g><circle r='1'/></svg>");
        CHECK(shapes.size() == 3);
        if (shapes.size() == 3) {
            CHECK(!shapes[0].groups.empty() && shapes[0].groups[0] == "a");  // outermost first; the <use>d id follows
            CHECK(near(shapes[0].mob->points[0].x, 3) && near(shapes[0].mob->points[0].y, 3));
            CHECK(near(shapes[0].mob->fill_color.r, 1) && near(shapes[0].mob->fill_color.g, 0));
            CHECK(near(shapes[1].mob->width(), 2) && near(shapes[1].mob->stroke_color.b, 1));
            CHECK(shapes[2].groups.empty() && near(shapes[2].mob->width(), 2, 0.01));
        }
        DecimalConfig dc;
        CHECK(decimal_string(3.14159, dc) == "3.14");
        CHECK(decimal_string(-1234567.891, dc) == "-1,234,567.89");
        CHECK(decimal_string(-0.001, dc) == "0.00");
        dc.include_sign = true; dc.group_with_commas = false; dc.num_decimal_places = 0;
        CHECK(decimal_string(1234, dc) == "+1234");
        // raw strings survive the Python round trip
        Project pr;
        pr.objects.push_back({"eq", "MathTex", {{"tex_strings", {"\\frac{a}{b}", "="}}, {"tex_to_color_map", "{\"=\": RED}"}}, true, {}});
        std::string py = pr.to_python();
        CHECK(py.find("MathTex(r\"\\frac{a}{b}\", \"=\", tex_to_color_map={\"=\": RED})") != std::string::npos);
        Project back;
        CHECK(Project::from_python(py, back));
        CHECK(back.objects.size() == 1 && back.objects[0].params["tex_strings"] == json::array({"\\frac{a}{b}", "="}));
    }

    // graphing.h: gradients, polar plane, fields, implicit curves, boolean operations, polylabel
    {
        auto grad = color_gradient({Color{1, 0, 0, 1}, Color{0, 0, 1, 1}}, 3);
        CHECK(grad.size() == 3 && near(grad[1].r, 0.5) && near(grad[1].b, 0.5) && near(grad[2].b, 1));
        auto polar = PolarPlane();
        CHECK(polar->submobjects.size() == 4 && polar->submobjects[1]->submobjects.size() == 25);  // 20 rays, 5 circles
        CHECK(near(polar->width(), 8.0, 0.01));
        FieldConfig fc;
        fc.func = "lambda pos: np.array([-pos[1], pos[0], 0])";
        fc.x_range = {-1, 1}; fc.y_range = {-1, 1};
        CHECK(ArrowVectorField(fc)->submobjects.size() == 25);
        fc.x_range.clear(); fc.y_range.clear();
        fc.single_color = true;
        auto lines = StreamLines(fc);
        CHECK(lines->submobjects.size() == 33 * 17);
        // numpy.random.default_rng(0).random() starts with 0.6369616873214543
        CHECK(near(lines->submobjects[0]->points[0].x, -8 - 0.125 + 0.25 * 0.6369616873214543, 1e-9));
        auto circle = ImplicitFunction("lambda x, y: x**2 + y**2 - 4");
        CHECK(circle->has_points() && near(circle->width(), 4.0, 0.02) && near(circle->height(), 4.0, 0.02));
        bool on_circle = true;
        for (size_t i = 0; i < circle->points.size(); i += 4) on_circle &= near(circle->points[i].norm(), 2.0, 0.01);
        CHECK(on_circle);
        auto a = Square(2), b = Square(2);
        b->shift({1, 1, 0});
        auto both = BooleanOperation("Intersection", {a.get(), b.get()});
        CHECK(near(both->width(), 1.0) && near(both->get_center().x, 0.5) && both->subpaths().size() == 1);
        CHECK(near(BooleanOperation("Union", {a.get(), b.get()})->width(), 3.0));
        auto diff = BooleanOperation("Difference", {a.get(), b.get()});
        CHECK(near(diff->width(), 2.0) && diff->num_curves() == 7);  // Manim: the 6 sides and the line of length 0 that CLOSE adds (the contour starts at a crossing)
        CHECK(BooleanOperation("Exclusion", {a.get(), b.get()})->subpaths().size() == 2);
        double radius = 0;
        Vec3 pole = polylabel({{{-2, -1, 0}, {2, -1, 0}, {2, 1, 0}, {-2, 1, 0}}}, 0.01, &radius);
        CHECK(near(radius, 1.0, 0.02) && near(pole.y, 0, 0.02) && std::abs(pole.x) < 1.02);
        // many places are equally far from the edges: Manim's is the one Python's heapq hands out first
        pole = polylabel({{{-4, -3, 0}, {4, -3, 0}, {4, 3, 0}, {-4, 3, 0}}, {{-1, -1, 0}, {-1, 2, 0}, {3, 2, 0}, {3, -1, 0}}}, 0.05, &radius);
        CHECK(near(pole.x, -2.4765625, 1e-9) && near(pole.y, -1.3828125, 1e-9) && near(radius, 1.5234375, 1e-9));
        auto space = SampleSpace();
        sample_space_divide(*space, {0.3}, 1, {Color{0, 1, 0, 1}, Color{0, 0, 1, 1}}, DOWN);
        CHECK(space->submobjects.size() == 1 && space->submobjects[0]->submobjects.size() == 2);
        CHECK(near(space->submobjects[0]->submobjects[0]->height(), 0.9));
    }

    // MarkupText, Graph, renderer order by z_index
    {
        auto mt = MarkupText("<b>ab</b> <span foreground=\"#FF0000\">c</span>");
        CHECK(mt->submobjects.size() == 3 && near(mt->submobjects[2]->fill_color.r, 1) && near(mt->submobjects[2]->fill_color.g, 0));
        CHECK(near(mt->submobjects[0]->fill_color.g, 1) && near(mt->get_center().x, 0));
        auto grad = MarkupText("x<gradient from=\"RED\" to=\"BLUE\">abc</gradient>");
        CHECK(grad->submobjects.size() == 4 && grad->submobjects[1]->fill_color.r > 0.9 && grad->submobjects[3]->fill_color.b > 0.7);
        bool threw = false;
        try { MarkupText("<b>not closed"); } catch (std::exception&) { threw = true; }
        CHECK(threw);
        GraphConfig gc;
        gc.vertices = {"1", "2", "3", "4"};
        gc.edges = {{"1", "2"}, {"2", "3"}};
        gc.layout = "circular";
        auto graph = Graph(gc);
        CHECK(graph->submobjects.size() == 6 && near(graph->submobjects[0]->get_center().x, 2.0) && near(graph->submobjects[1]->get_center().y, 2.0));
        CHECK(graph->submobjects[4]->z_index == -1);
        gc.layout = "spring";
        auto spring = Graph(gc);
        double farthest = 0;  // rescaled: the largest coordinate of a vertex is layout_scale
        for (size_t i = 0; i < 4; ++i) {
            Vec3 at = spring->submobjects[i]->get_center();
            farthest = std::max({farthest, std::abs(at.x), std::abs(at.y)});
        }
        CHECK(near(farthest, 2.0));
        gc.directed = true;
        CHECK(Graph(gc)->submobjects[4]->submobjects.size() == 1);  // the tip
    }

    // Graph: vertices addressed by name, edges follow the vertices, vertex / edge config, the layouts
    {
        const char* code = "from manim import *\n\nclass G(Scene):\n    def construct(self):\n"
                           "        g = Graph([1, 2, 3, 4], [(1, 2), (2, 3), (3, 4), (1, 3)], layout=\"circular\",\n"
                           "                  vertex_config={2: {\"fill_color\": RED}}, edge_config={(1, 2): {\"stroke_color\": BLUE}})\n"
                           "        d = DiGraph([1, 2, 3], [(1, 2), (2, 3)], layout={1: LEFT, 2: ORIGIN, 3: UP + RIGHT},\n"
                           "                    edge_config={\"stroke_color\": GREEN, \"tip_config\": {\"tip_length\": 0.2}}, labels=True)\n"
                           "        self.add(g, d)\n"
                           "        self.play(g[1].animate.move_to([3, 2, 0]), d.vertices[3].animate.shift(DOWN))\n"
                           "        self.play(Indicate(g[(1, 2)]))\n"
                           "        self.wait()\n";
        Project pr;
        CHECK(Project::from_python(code, pr) && pr.objects.size() == 2 && pr.steps.size() == 3);
        EvalInfo info;
        evaluate(pr, 0.0, &info);
        CHECK(info.warnings.empty() && info.python_only_objects == 0);
        auto g = info.objects["g"];
        CHECK(g && g->graph_info && g->submobjects.size() == 8);
        CHECK(g->submobjects[1]->fill_color == parse_color("RED") && !(g->submobjects[0]->fill_color == parse_color("RED")));
        CHECK(g->submobjects[4]->stroke_color == parse_color("BLUE") && !(g->submobjects[5]->stroke_color == parse_color("BLUE")));
        CHECK(info.objects["d"]->submobjects[3]->stroke_color == parse_color("GREEN") && info.objects["d"]->submobjects[3]->submobjects.size() == 1);
        // g[k] is the vertex named k, not submobject k
        CHECK(graph_item(*g, "1") == g->submobjects[0] && graph_item(*g, "3") == g->submobjects[2] && graph_item(*g, "(2, 3)") == g->submobjects[5]);
        bool threw = false;
        try { graph_item(*g, "0"); } catch (std::exception&) { threw = true; }
        CHECK(threw);  // Manim raises for a vertex that is not there
        // after the first play, vertex 1 is at (3, 2) and the edges (1, 2) and (1, 3) end there
        evaluate(pr, 1.0, &info);
        g = info.objects["g"];
        CHECK(near(g->submobjects[0]->get_center().x, 3, 1e-6) && near(g->submobjects[0]->get_center().y, 2, 1e-6));
        Vec3 s, e;
        line_ends(*g->submobjects[4], s, e);
        CHECK(near(s.x, 3, 1e-6) && near(s.y, 2, 1e-6));
        line_ends(*g->submobjects[7], s, e);
        CHECK(near(s.x, 3, 1e-6) && near(s.y, 2, 1e-6));
        auto d = info.objects["d"];  // the arrow of (2, 3) follows vertex 3, and keeps its tip
        CHECK(d->submobjects[4]->submobjects.size() == 1 && near(d->submobjects[2]->get_center().y, 1 - 1, 1e-6));
        Vec3 tip = d->submobjects[4]->submobjects[0]->points[0];
        CHECK((tip - d->submobjects[2]->get_center()).norm() < 0.6 && (tip - d->submobjects[2]->get_center()).norm() > 0.05);
        // the layouts
        GraphConfig gc;
        gc.vertices = {"1", "2", "3", "4", "5", "6", "7"};
        gc.edges = {{"1", "2"}, {"1", "3"}, {"2", "4"}, {"2", "5"}, {"3", "6"}, {"3", "7"}};
        gc.layout = "tree";
        bool no_root = false;
        try { Graph(gc); } catch (std::exception&) { no_root = true; }
        CHECK(no_root);  // the tree layout needs root_vertex
        gc.root_vertex = "1"; gc.has_root_vertex = true;
        auto tree = Graph(gc);
        CHECK(near(tree->submobjects[0]->get_center().x, 0, 1e-9) && tree->submobjects[0]->get_center().y > tree->submobjects[1]->get_center().y);
        CHECK(near(tree->submobjects[3]->get_center().y, tree->submobjects[6]->get_center().y));  // the leaves are on one level
        CHECK(near(tree->get_center().x, 0, 1e-6) && near(std::max(tree->width(), tree->height()), 4, 0.35));
        gc = GraphConfig();
        gc.vertices = {"1", "2", "3", "4", "5"};
        gc.edges = {{"1", "4"}, {"2", "4"}, {"3", "5"}};
        gc.layout = "partite";
        gc.partitions = {{"1", "2", "3"}, {"4", "5"}};
        auto partite = Graph(gc);
        CHECK(near(partite->submobjects[0]->get_center().x, partite->submobjects[2]->get_center().x) && partite->submobjects[3]->get_center().x > partite->submobjects[0]->get_center().x);
        for (const char* layout : {"random", "spiral", "spectral", "kamada_kawai", "shell", "circular", "spring"}) {
            gc.layout = layout;
            gc.partitions.clear();
            auto lg = Graph(gc);
            bool finite = true;
            for (size_t i = 0; i < 5; ++i) finite &= std::isfinite(lg->submobjects[i]->get_center().x) && std::isfinite(lg->submobjects[i]->get_center().y);
            CHECK(finite);
        }
        gc.layout = "random";
        gc.layout_config["seed"] = "3";
        CHECK(near(Graph(gc)->submobjects[0]->get_center().x, Graph(gc)->submobjects[0]->get_center().x));  // a seed gives the same layout
        gc.layout = "shell";
        gc.layout_config = {{"nlist", "[[1], [2, 3, 4, 5]]"}};
        auto shell = Graph(gc);
        CHECK(near(shell->submobjects[0]->get_center().norm(), 0, 1e-9) && near(shell->submobjects[1]->get_center().norm(), 1, 1e-6));  // radius 0, then scale / number of shells
        gc = GraphConfig();
        gc.vertices = {"1", "1", "2"};
        gc.edges = {{"1", "2"}};
        gc.layout = "circular";
        CHECK(Graph(gc)->submobjects.size() == 3);  // a repeated name is the same vertex
        // layout="planar": networkx.planar_layout(G, scale=2) (reference positions measured with networkx 3.7)
        auto planar_case = [&](std::vector<std::string> names, std::vector<std::pair<std::string, std::string>> edges, std::vector<double> want) {
            GraphConfig pc;
            pc.vertices = names; pc.edges = edges; pc.layout = "planar";
            auto pg = Graph(pc);
            bool same = pg->submobjects.size() >= names.size();
            for (size_t i = 0; i < names.size() && same; ++i)
                same &= near(pg->submobjects[i]->get_center().x, want[2 * i], 1e-6) && near(pg->submobjects[i]->get_center().y, want[2 * i + 1], 1e-6);
            CHECK(same);
        };
        planar_case({"1", "2", "3", "4", "5", "6", "7", "8", "9"}, {{"1", "2"}, {"2", "3"}, {"4", "5"}, {"5", "6"}, {"7", "8"}, {"8", "9"}, {"1", "4"}, {"4", "7"}, {"2", "5"}, {"5", "8"}, {"3", "6"}, {"6", "9"}}, {-2, -0.738461538, -0.615384615, 0.646153846, -0.338461538, 0.923076923, 1.87692308, -0.738461538, -1.44615385, -0.461538462, 0.215384615, 0.369230769, 1.04615385, 0.0923076923, 0.769230769, -0.184615385, 0.492307692, 0.0923076923});  // a grid by rows: a removed entry of the set is taken again
        planar_case({"1", "2", "3", "4", "5", "6"}, {{"1", "2"}, {"2", "3"}, {"3", "4"}, {"4", "5"}, {"5", "6"}, {"6", "1"}, {"1", "4"}, {"2", "5"}}, {-2, -0.740740741, 1.55555556, -0.740740741, 0.222222222, -0.296296296, 0.222222222, 0.148148148, 0.222222222, 0.592592593, -0.222222222, 1.03703704});  // six
        planar_case({"1", "2", "3", "4"}, {{"1", "2"}, {"1", "3"}, {"1", "4"}, {"2", "3"}, {"2", "4"}, {"3", "4"}}, {-2, -0.75, 2, -0.75, 0, 0.25, 0, 1.25});  // k4
        planar_case({"1", "2", "3", "4", "5", "6", "7", "8", "9"}, {{"1", "4"}, {"1", "2"}, {"2", "5"}, {"2", "3"}, {"3", "6"}, {"4", "7"}, {"4", "5"}, {"5", "8"}, {"5", "6"}, {"6", "9"}, {"7", "8"}, {"8", "9"}}, {-1.6, -0.714285714, 2, -0.714285714, 0.457142857, 0.828571429, -1.08571429, -0.2, 0.971428571, -0.457142857, 0.2, 0.571428571, -0.571428571, 0.314285714, -0.314285714, 0.0571428571, -0.0571428571, 0.314285714});  // grid
        planar_case({"0", "1", "2", "3", "4", "5", "6", "7"}, {{"0", "1"}, {"0", "2"}, {"0", "3"}, {"0", "4"}, {"0", "5"}, {"0", "6"}, {"0", "7"}, {"1", "2"}, {"2", "3"}, {"3", "4"}, {"4", "5"}, {"5", "6"}, {"6", "7"}, {"7", "1"}}, {1.40740741, -0.481481481, -1.55555556, -0.777777778, 2, -0.777777778, 0.222222222, 1, -0.0740740741, 0.703703704, -0.37037037, 0.407407407, -0.666666667, 0.111111111, -0.962962963, -0.185185185});  // wheel
        planar_case({"1", "2", "3", "4", "5", "6", "7"}, {{"1", "2"}, {"2", "3"}, {"3", "1"}, {"4", "5"}, {"5", "6"}, {"6", "4"}}, {-2, -0.628571429, -0.8, 0.571428571, -0.4, 0.171428571, 2, -0.628571429, 0, -0.228571429, 0.4, 0.171428571, 0.8, 0.571428571});  // disc
        planar_case({"1", "2", "3", "4", "5", "6", "7"}, {{"1", "2"}, {"1", "3"}, {"2", "4"}, {"2", "5"}, {"3", "6"}, {"3", "7"}}, {-2, -0.631578947, 1.68421053, -0.631578947, 0.210526316, 0.105263158, 0.578947368, -0.263157895, 0.947368421, 0.105263158, -0.894736842, 0.473684211, -0.526315789, 0.842105263});  // tree
        planar_case({"1", "2", "3", "4", "5", "6"}, {{"1", "2"}, {"1", "3"}, {"1", "4"}, {"1", "5"}, {"2", "3"}, {"3", "4"}, {"4", "5"}, {"5", "2"}, {"6", "2"}, {"6", "3"}, {"6", "4"}, {"6", "5"}}, {-2, -0.833333333, 2, -0.833333333, 0.5, -0.333333333, -0.5, 0.166666667, 0, 1.16666667, 0, 0.666666667});  // octa
        planar_case({"1", "2", "3", "4", "5", "6", "7", "8", "9", "10", "11", "12", "13", "14", "15", "16"}, {{"5", "3"}, {"14", "7"}, {"6", "3"}, {"15", "5"}, {"2", "3"}, {"5", "4"}, {"6", "1"}, {"14", "5"}, {"11", "6"}, {"13", "4"}, {"6", "5"}, {"10", "8"}, {"9", "4"}, {"13", "5"}, {"4", "1"}, {"8", "6"}, {"15", "6"}, {"9", "1"}, {"10", "6"}, {"7", "6"}, {"10", "1"}, {"9", "2"}, {"4", "2"}, {"1", "3"}, {"12", "7"}, {"16", "11"}, {"7", "1"}, {"16", "6"}, {"12", "6"}, {"12", "8"}, {"4", "3"}, {"8", "7"}, {"11", "10"}, {"7", "5"}, {"1", "2"}, {"16", "10"}, {"15", "3"}, {"5", "1"}, {"14", "6"}, {"11", "1"}, {"8", "1"}, {"13", "3"}}, {-1.56972112, -0.804780876, -0.294820717, -0.549800797, 0.215139442, -0.677290837, -0.422310757, -0.294820717, -0.167330677, 0.0876494024, 2, -0.804780876, -0.0398406375, 0.342629482, 0.0876494024, 0.597609562, -0.422310757, -0.422310757, 0.0876494024, 0.725099602, 0.215139442, 0.980079681, 0.0876494024, 0.470119522, -0.294820717, -0.167330677, -0.0398406375, 0.215139442, 0.342629482, -0.549800797, 0.215139442, 0.852589641});  // stack16
        planar_case({"1", "2", "3"}, {{"1", "2"}, {"2", "3"}}, {-2, -0.666666667, 2, -0.666666667, 0, 1.33333333});  // path3
        planar_case({"1", "2"}, {{"1", "2"}}, {-2, 0, 2, 0});  // two
        planar_case({"1", "2", "3", "4", "5", "6", "7", "8", "9", "10", "11", "12"}, {{"1", "2"}, {"2", "3"}, {"3", "4"}, {"4", "5"}, {"5", "6"}, {"6", "7"}, {"7", "8"}, {"8", "9"}, {"9", "10"}, {"10", "11"}, {"11", "12"}, {"12", "1"}}, {-2, -0.666666667, 0.909090909, -0.666666667, 0.763636364, -0.521212121, 0.618181818, -0.375757576, 0.472727273, -0.23030303, 0.327272727, -0.0848484848, 0.181818182, 0.0606060606, 0.0363636364, 0.206060606, -0.109090909, 0.351515152, -0.254545455, 0.496969697, -0.4, 0.642424242, -0.545454545, 0.787878788});  // cycle12
        planar_case({"10", "3", "7", "22", "5", "18", "1"}, {{"10", "3"}, {"3", "7"}, {"7", "22"}, {"22", "5"}, {"5", "18"}, {"18", "1"}, {"1", "10"}, {"3", "22"}, {"7", "18"}}, {-2, -0.648648649, 1.78378378, -0.648648649, 0.27027027, -0.27027027, 1.02702703, 0.108108108, 0.27027027, 0.864864865, -0.486486486, 0.108108108, -0.864864865, 0.486486486});  // mix

        gc = GraphConfig();  // K5 is not planar
        gc.vertices = {"1", "2", "3", "4", "5"};
        for (int a = 1; a <= 5; ++a) for (int b = a + 1; b <= 5; ++b) gc.edges.push_back({std::to_string(a), std::to_string(b)});
        gc.layout = "planar";
        bool not_planar = false;
        try { Graph(gc); } catch (std::exception&) { not_planar = true; }
        CHECK(not_planar);
    }

    // BarChart.change_bar_values / get_bar_labels, ValueTracker.increment_value, Variable.tracker
    {
        const char* code = "from manim import *\n\nclass B(Scene):\n    def construct(self):\n"
                           "        chart = BarChart(values=[-5, 40, -10, 20, -3], y_range=[-20, 50, 10])\n"
                           "        labels = chart.get_bar_labels(font_size=36)\n"
                           "        dot = Dot(chart.c2p(1.5, 5))\n"
                           "        tr = ValueTracker(1)\n"
                           "        v = Variable(10, \"a\", var_type=Integer)\n"
                           "        self.add(chart, labels, dot, tr, v)\n"
                           "        self.play(chart.animate.change_bar_values([1, 2, 3, 4, 5]), tr.animate.increment_value(2), v.tracker.animate.set_value(20))\n"
                           "        tr.increment_value(1)\n"
                           "        self.wait()\n";
        Project pr;
        CHECK(Project::from_python(code, pr));
        EvalInfo info;
        evaluate(pr, 0.0, &info);
        CHECK(info.warnings.empty() && info.python_only_objects == 0);
        CHECK(info.objects["labels"]->submobjects.size() == 5);
        CHECK(!info.objects["dot"]->points.empty() && near(info.objects["dot"]->get_center().y, coords_to_point(*info.objects["chart"], 1.5, 5).y, 1e-6));
        auto bars0 = info.objects["chart"]->submobjects[0]->submobjects;
        double h0 = bars0[1]->height();
        evaluate(pr, 2.0, &info);
        auto bars = info.objects["chart"]->submobjects[0]->submobjects;
        CHECK(bars[1]->height() < h0 / 10 && bars[0]->get_center().y > coords_to_point(*info.objects["chart"], 0, 0).y);  // 40 -> 2, and -5 -> 1 flipped above the axis
        CHECK(near(info.objects["tr"]->points[0].x, 4, 1e-6));
        CHECK(near(info.objects["v"]->submobjects[1]->attrs["number"], 20, 1e-6));
        CHECK(near(info.objects["v"]->hidden_parts["tracker"]->points[0].x, 20, 1e-6));
    }

    // ValueTracker in-place operators, Graph.add_vertices / add_edges / remove_* / change_layout, for over g.vertices / g.edges
    {
        const char* code = "from manim import *\n\nclass T(Scene):\n    def construct(self):\n"
                           "        tr = ValueTracker(2)\n        self.add(tr)\n"
                           "        tr *= 3\n        tr /= 4\n        tr += 1\n        tr **= 2\n        tr //= 2\n        tr %= 2\n"
                           "        self.wait()\n";
        Project pr;
        CHECK(Project::from_python(code, pr));
        EvalInfo info;
        evaluate(pr, 0.5, &info);
        CHECK(info.warnings.empty() && info.python_only_objects == 0);
        CHECK(near(info.objects["tr"]->points[0].x, 1, 1e-9));  // 2 * 3 / 4 + 1 = 2.5; 2.5 ** 2 = 6.25; // 2 = 3; % 2 = 1
        std::string py = pr.to_python();
        CHECK(py.find(".__imul__(3") != std::string::npos && py.find(".__itruediv__(4") != std::string::npos);
    }
    {
        const char* code = "from manim import *\n\nclass G(Scene):\n    def construct(self):\n"
                           "        g = Graph([1, 2, 3], [(1, 2), (2, 3)], layout=\"circular\")\n"
                           "        self.add(g)\n"
                           "        g.add_vertices(4, positions={4: [2, 1, 0]})\n"
                           "        g.add_edges((3, 4), (4, 5))\n"
                           "        self.wait()\n"
                           "        self.play(g.animate.remove_vertices(1))\n"
                           "        self.play(g.animate.change_layout(\"planar\"))\n"
                           "        for v in g.vertices:\n"
                           "            self.play(g[v].animate.set_color(RED))\n"
                           "        for (a, b), e in g.edges.items():\n"
                           "            self.play(e.animate.set_color(BLUE))\n";
        Project pr;
        CHECK(Project::from_python(code, pr));
        int reds = 0, blues = 0;
        for (auto& st : pr.steps) for (auto& an : st.anims) {
            if (an.type == "animate.set_color" && an.params.value("color", "") == "#FC6255") ++reds;
            if (an.type == "animate.set_color" && an.params.value("color", "") == "#58C4DD") ++blues;
        }
        CHECK(reds == 4 && blues == 3);  // the vertices 2, 3, 4, 5 and the edges (2, 3), (3, 4), (4, 5) that are left
        EvalInfo info;
        evaluate(pr, 0.5, &info);
        auto g = info.objects["g"];
        CHECK(info.warnings.empty() && g && g->graph_info && g->graph_info->vertices.size() == 5 && g->graph_info->edges.size() == 4);
        CHECK(g->submobjects.size() == 9 && near(graph_item(*g, "4")->get_center().x, 2, 1e-9) && near(graph_item(*g, "4")->get_center().y, 1, 1e-9));
        CHECK(graph_item(*g, "5") == g->submobjects[6]);        // a vertex made by add_edges (at the centre of the graph) comes before the edges
        CHECK(graph_item(*g, "(4, 5)") == g->submobjects[8]);    // appended after the vertices, like Manim's add
        evaluate(pr, 100.0, &info);
        g = info.objects["g"];
        CHECK(g->graph_info->vertices.size() == 4 && g->graph_info->edges.size() == 3 && g->submobjects.size() == 7);
        bool gone = false;
        try { graph_item(*g, "1"); } catch (std::exception&) { gone = true; }
        CHECK(gone);
        // add_vertices as an animation: the vertex joins the graph when the animation is over
        const char* anim = "from manim import *\n\nclass H(Scene):\n    def construct(self):\n"
                           "        g = Graph([1, 2], [(1, 2)], layout=\"circular\")\n        self.add(g)\n"
                           "        self.play(g.animate.add_vertices(3))\n        self.play(g.animate.add_edges((2, 3)))\n";
        Project pa;
        CHECK(Project::from_python(anim, pa));
        evaluate(pa, 0.5, &info);
        CHECK(info.objects["g"]->graph_info->vertices.size() == 2);
        evaluate(pa, 1.5, &info);
        CHECK(info.objects["g"]->graph_info->vertices.size() == 3 && info.objects["g"]->graph_info->edges.size() == 2);  // the edge is added when its animation begins
        evaluate(pa, 5.0, &info);
        CHECK(info.objects["g"]->graph_info->vertices.size() == 3 && info.objects["g"]->graph_info->edges.size() == 2 && info.warnings.empty());
    }

    // method calls as animations: chains after .animate, ApplyMethod, ApplyFunction, updater animations, ChangeSpeed
    {
        std::vector<MethodCall> calls;
        CHECK(method_chain_from_python("scale(2).shift(UP).set_color(RED)", calls) && calls.size() == 3 && calls[1].name == "shift");
        const char* code =
            "from manim import *\n"
            "class S(Scene):\n"
            "    def construct(self):\n"
            "        sq = Square()\n"
            "        curve = ImplicitFunction(lambda x, y: x**2 - y, x_range=[-2, 2])\n"
            "        self.add(sq)\n"
            "        self.play(sq.animate.scale(2).shift(UP))\n"
            "        self.play(ApplyMethod(sq.shift, LEFT * 2))\n"
            "        self.play(ApplyFunction(lambda m: m.scale(0.5).shift(DOWN), sq))\n"
            "        self.play(UpdateFromAlphaFunc(sq, lambda m, a: m.move_to(RIGHT * 2 * a)))\n"
            "        self.play(ChangeSpeed(sq.animate.shift(UP), speedinfo={0.5: 2, 1: 2}))\n";
        Project pr;
        CHECK(Project::from_python(code, pr));
        CHECK(pr.objects.size() == 2 && pr.steps.size() == 5);  // self.add(sq) is the object's add_at_start
        bool all_play = true;
        for (size_t i = 0; i < pr.steps.size(); ++i) all_play &= pr.steps[i].kind == StepKind::Play;
        CHECK(all_play);
        CHECK(!pr.steps.empty() && pr.steps[0].anims.size() == 1 && pr.steps[0].anims[0].type == "animate");
        std::string py = pr.to_python();
        CHECK(py.find("self.play(sq.animate.scale(2).shift(UP))") != std::string::npos);
        CHECK(py.find("ImplicitFunction(lambda x, y: x**2 - y, x_range=[-2, 2])") != std::string::npos);
        EvalInfo info;
        auto sq_x = [&](double t) {
            for (auto& m : evaluate(pr, t, &info).mobjects) if (m->type_name == "Square") return m->get_center();
            return Vec3{99, 99, 99};
        };
        CHECK(near(sq_x(1.0).y, 1.0) && near(sq_x(2.0).x, -2.0));           // chain, then ApplyMethod
        CHECK(near(sq_x(2.999).y, 0.0, 0.01) && near(sq_x(2.999).x, -2.0));  // ApplyFunction
        CHECK(near(sq_x(3.999).x, 2.0, 0.01));                               // UpdateFromAlphaFunc at its end
        CHECK(info.step_duration.size() == 5 && near(info.step_duration[4], 0.5 * 2 / 3 + 0.5 * 2 / 4));   // ChangeSpeed's run time follows from the speeds
        // np.piecewise answers in the type of its argument: the rate function gives the whole number 1 at the end, so 0.9999999999999999 becomes 0
        // and the square ends where it began (measured in Manim: y = 0)
        CHECK(near(sq_x(4.6).y, 0.0) && info.warnings.empty());
    }

    // LaTeX classes, when latex and dvisvgm are installed (values from Manim 0.22.1)
    {
        MobPtr m;
        try { m = MathTex({"\\frac{a}{b}", "=", "c"}); } catch (std::exception& e) { std::printf("LaTeX tests skipped: %s\n", e.what()); }
        if (m) {
            CHECK(m->submobjects.size() == 3 && m->submobjects[0]->submobjects.size() == 3 && m->submobjects[2]->submobjects.size() == 1);
            CHECK(near(m->width(), 1.2015) && near(m->height(), 0.9043));
            DecimalConfig dc;
            dc.num_decimal_places = 1;
            auto d = DecimalNumber(-1234.5, dc);
            CHECK(d->submobjects.size() == 8 && near(d->width(), 1.7407) && near(d->height(), 0.4172));
            auto v = Variable(0.5, "x");
            CHECK(near(v->width(), 1.8943) && near(v->get_center().x, 0.8231));
            auto b = BraceLabel(*Square(), "x^2");
            CHECK(near(b->height(), 0.9657) && near(b->get_critical_point(DOWN).y, -2.1657));
            {   // BraceLabel: brace_config sharpness, a list of strings, the .brace / .label parts, change_label, creation_anim
                auto wide = BraceLabel(*Rectangle(4, 1), std::vector<std::string>{"a", "b"}, UP, "MathTex", 48, 0.2, 0.5);
                auto base = BraceLabel(*Rectangle(4, 1), std::vector<std::string>{"a", "b"}, UP, "MathTex", 48, 0.2, 2);
                CHECK(wide->submobjects.size() == 2 && wide->submobjects[1]->submobjects.size() == 2);  // MathTex("a", "b")
                CHECK(wide->submobjects[0]->width() < base->submobjects[0]->width() + 1e-9);
                Project bp;
                CHECK(Project::from_python("from manim import *\nclass T(Scene):\n    def construct(self):\n"
                                           "        sq = Square()\n        bl = BraceLabel(sq, [\"a\", \"b\"], UP, brace_config={\"sharpness\": 0.5})\n"
                                           "        bl.change_label(\"zz\")\n        self.add(sq, bl)\n"
                                           "        self.play(bl.creation_anim())\n        self.play(FadeIn(bl.brace), Write(bl.label))\n", bp));
                EvalInfo bi;
                evaluate(bp, 1e18, &bi);
                auto bl = bi.objects["bl"];
                CHECK(bl && bl->submobjects.size() == 2 && bl->submobjects[1]->submobjects.size() == 1 && bl->submobjects[1]->family_with_points().size() == 2 && bi.warnings.empty());  // MathTex("zz"): two glyphs
                CHECK(bp.steps.size() == 2 && bp.steps[0].anims.size() == 1 && bp.steps[0].anims[0].type == "creation_anim");
                CHECK(object_part([&](const std::string& n) { return n == "bl" ? bl : nullptr; }, "bl.brace") == bl->submobjects[0]);
                CHECK(bp.to_python().find("brace_config={\"sharpness\": 0.5}") != std::string::npos);
            }
            CHECK(near(LabeledDot("A")->width(), 0.6939));
            auto t = Title({"A title"});
            CHECK(near(t->get_critical_point(UP).y, 3.5) && near(t->width(), 12.2222));
            auto chart = BarChart({3, 5, 2, 4});
            CHECK(chart->submobjects.size() == 3 && chart->submobjects[0]->submobjects.size() == 4);
            CHECK(near(chart->submobjects[0]->submobjects[1]->height(), 4.0, 0.05) && near(chart->submobjects[0]->submobjects[0]->width(), 0.6, 0.05));
            auto polar = PolarPlane();
            CHECK(polar_add_coordinates(*polar) && polar->submobjects.size() == 5);
            // coordinate_labels = VGroup(r_mobs, a_mobs), and r_mobs is the x axis itself (add_numbers returns the line): Manim 0.22.1
            CHECK(polar->submobjects[4]->submobjects.size() == 2 && polar->submobjects[4]->submobjects[0] == polar->submobjects[2]);
            CHECK(polar->submobjects[4]->submobjects[1]->submobjects.size() == 20);
            auto polar_copy = polar->copy();  // (a copy keeps the axis as one mobject)
            CHECK(polar_copy->submobjects[4]->submobjects[0] == polar_copy->submobjects[2] && polar_copy->submobjects[2] != polar->submobjects[2]);
            CHECK(near(LabeledPolygram({{{-2, -1, 0}, {2, -1, 0}, {2, 1, 0}, {-2, 1, 0}}}, "A")->submobjects[0]->get_center().y, 0, 0.02));
            bool threw = false;
            try { MathTex({"\\notacommand"}); } catch (std::exception&) { threw = true; }
            CHECK(threw);
            // set_color_by_tex: exact match of a string or isolated substring, not a substring of a part
            auto sx = MathTex({"x^2 + y^2 = z^2"});
            CHECK(tex_parts_by_tex(*sx, "x").empty() && tex_parts_by_tex(*sx, "x^2 + y^2 = z^2").size() == sx->family_with_points().size());
            auto ix = MathTex({"x^2 + y^2 = z^2"}, 48, "align*", " ", {}, {"x"});
            CHECK(tex_parts_by_tex(*ix, "x").size() == 1 && tex_parts_by_tex(*ix, "y").empty());
            {   // height / width / should_center / organize_left_to_right; font_size setter data; get_part_by_tex; Code and Title parts
                TexLayout lh; lh.height = 2;
                auto mh = MathTex({"x"}, 48, "align*", " ", {}, {}, Color{1, 1, 1, 1}, nullptr, &lh);
                CHECK(near(mh->height(), 2, 1e-6) && mh->attrs.count("tex_initial_height"));
                TexLayout lw; lw.height = 2; lw.width = 3;
                CHECK(near(MathTex({"x"}, 48, "align*", " ", {}, {}, Color{1, 1, 1, 1}, nullptr, &lw)->width(), 3, 1e-6));
                TexLayout lc; lc.should_center = false;
                auto mc = MathTex({"x"}, 48, "align*", " ", {}, {}, Color{1, 1, 1, 1}, nullptr, &lc);
                auto m0 = MathTex({"x"});
                CHECK(near(mc->width(), m0->width(), 1e-9) && mc->get_center().norm() > 1e-3);  // the SVG position stays
                TexLayout lo; lo.organize_left_to_right = true;
                auto mo = MathTex({"b", "a"}, 48, "align*", " ", {}, {}, Color{1, 1, 1, 1}, nullptr, &lo);
                CHECK(mo->submobjects[0]->tex_string == "b" && mo->submobjects[1]->tex_string == "a");  // typeset left to right already: the sort keeps the order
                auto pt = MathTex({"a", "+", "b"}, 48, "align*", " ", {}, {"b"});
                CHECK(tex_part_by_tex(*pt, "+") == pt->submobjects[1] && tex_part_by_tex(*pt, "b") == pt->submobjects[2] && !tex_part_by_tex(*pt, "q"));
                CodeConfig cc;
                cc.code = "x = 1\ny = 2"; cc.language = "python";
                MobPtr ct = Code(cc);
                auto look = [&](const std::string& n) -> MobPtr { return n == "k" ? ct : nullptr; };
                CHECK(ct->submobjects.size() == 3 && object_part(look, "k.background") == ct->submobjects[0] &&
                      object_part(look, "k.line_numbers") == ct->submobjects[1] && object_part(look, "k.code_lines") == ct->submobjects[2]);
                CHECK(object_part(look, "k.code_lines[1]") == ct->submobjects[2]->submobjects[1]);
                MobPtr ti2 = Title({"Hi"});
                auto look2 = [&](const std::string& n) -> MobPtr { return n == "t" ? ti2 : nullptr; };
                CHECK(object_part(look2, "t.underline") == ti2->submobjects.back());
                MobPtr eq = pt;
                auto look3 = [&](const std::string& n) -> MobPtr { return n == "e" ? eq : nullptr; };
                CHECK(object_part(look3, "e.get_part_by_tex(\"+\")") == pt->submobjects[1]);
                // Typst.scale refreshes the line weights tracked on its parts
                auto ty = VMobject::make("Typst");
                auto line = VMobject::make("VMobject");
                line->points = {{0, 0, 0}, {1, 0, 0}, {2, 0, 0}, {3, 0, 0}};
                line->attrs["typst_source_stroke_width"] = 1; line->attrs["typst_reference_size"] = 3;
                ty->add(line);
                ty->scale(2);
                CHECK(near(line->stroke_width, 1 * 6.0 / 3.0 * (1920.0 / (8.0 * 16.0 / 9.0)) * 0.5, 1e-6));
            }
            // color= is the colour of the black glyphs; tex_to_color_map wins;
            // color= is the colour of the black glyphs; tex_to_color_map wins; the underline of a Title and the dots of a BulletedList stay white
            auto cm = MathTex({"a", "=", "b"}, 48, "align*", " ", {{"=", Color{0, 0, 1, 1}}}, {}, Color{1, 0, 0, 1});
            CHECK(near(cm->submobjects[0]->submobjects[0]->fill_color.r, 1) && near(cm->submobjects[0]->submobjects[0]->fill_color.g, 0));
            CHECK(near(cm->submobjects[1]->submobjects[0]->fill_color.b, 1) && near(cm->submobjects[1]->submobjects[0]->fill_color.r, 0));
            auto ti = Title({"Hi"}, true, false, 0.25, 48, Color{0, 1, 0, 1});
            CHECK(near(ti->submobjects[0]->submobjects[0]->fill_color.g, 1) && near(ti->submobjects[0]->submobjects[0]->fill_color.r, 0));
            CHECK(near(ti->submobjects.back()->stroke_color.r, 1) && near(ti->submobjects.back()->stroke_color.g, 1));
            // tex_template: the document and the compiler of Manim's TexTemplate
            TexTemplate tpl = parse_tex_template("TexTemplate(preamble=r\"\\usepackage{amsmath}\\usepackage{mathrsfs}\")");
            CHECK(tpl.preamble == "\\usepackage{amsmath}\\usepackage{mathrsfs}" && tpl.tex_compiler == "latex");
            CHECK(parse_tex_template("TexTemplateLibrary.ctex").tex_compiler == "xelatex" && parse_tex_template("TexTemplateLibrary.ctex").output_format == ".xdv");
            CHECK(parse_tex_template(tex_template_expression(tpl)).preamble == tpl.preamble);
            auto scr = MathTex({"\\mathscr{L}"}, 48, "align*", " ", {}, {}, Color{1, 1, 1, 1}, &tpl);  // fails without the package
            CHECK(scr->width() > 0.1);
        }
    }

    // three dimensions: mobjects, the camera, camera steps
    {
        auto sphere = Sphere();
        CHECK(sphere->submobjects.size() == 288 && sphere->submobjects[5]->shade_in_3d);
        CHECK(approx(sphere->submobjects[5]->points[0], {0.96593, 0, -0.25882}, 1e-4) && approx(sphere->submobjects[5]->points[1], {0.96593, 0.08429, -0.25882}, 1e-4));
        CHECK(sphere->submobjects[5]->fill_color == parse_color("BLUE_E") && near(sphere->submobjects[0]->stroke_width, 0.5));
        auto cube = Cube();
        CHECK(cube->submobjects.size() == 6 && approx(cube->submobjects[0]->points[0], {-1, -1, -1}) && approx(cube->submobjects[3]->points[0], {1, 1, 1}));
        CHECK(near(cube->submobjects[0]->fill_opacity, 0.75) && near(cube->submobjects[0]->stroke_width, 0));
        auto prism = Prism();
        Vec3 lo, hi;
        prism->bounding_box(lo, hi);
        CHECK(approx(hi - lo, {3, 2, 1}));
        auto cone = Cone(1, 1, {1, 1, 0}, true);
        CHECK(cone->submobjects.size() == 1027 && approx(cone->get_center(), {-0.8536, -0.5607, -0.2071}, 1e-3));
        CHECK(approx(cone->submobjects[1025]->points[0], {-1.7071, 0.2929, -1.4142}, 1e-3));
        auto cyl = Cylinder();
        CHECK(cyl->submobjects.size() == 578 && approx(cyl->submobjects[577]->get_center(), {0, 0, 1}) && approx(cyl->submobjects[0]->points[0], {1, 0, -1}));
        auto line = Line3D();
        CHECK(line->submobjects.size() == 50 && approx(line->submobjects[0]->points[0], {-1, 0, -0.02}));
        auto arrow = Arrow3D({0, 0, 0}, {2, 1, 1});
        CHECK(arrow->submobjects.size() == 52 && approx(arrow->get_center(), {0.9943, 0.5318, 0.4909}, 1e-3) && arrow->submobjects[0]->fill_color == parse_color("WHITE"));
        CHECK(Torus()->submobjects.size() == 576);
        auto tet = Tetrahedron();
        CHECK(tet->submobjects.size() == 2 && tet->submobjects[0]->submobjects.size() == 4 && near(tet->submobjects[0]->submobjects[0]->fill_opacity, 0.5));
        CHECK(Dodecahedron()->submobjects[0]->submobjects.size() == 12 && Icosahedron()->submobjects[0]->submobjects.size() == 20);
        // a cube's corners plus a point inside: 12 triangles, 8 vertices
        std::vector<Vec3> corners{{0.1, 0.2, 0}};
        for (int i = 0; i < 8; ++i) corners.push_back({i & 1 ? 1.0 : -1.0, i & 2 ? 1.0 : -1.0, i & 4 ? 1.0 : -1.0});
        auto hull = ConvexHull3D(corners);
        CHECK(hull->submobjects[0]->submobjects.size() == 12);
        int dots = 0;
        for (auto& m : hull->submobjects[1]->submobjects) dots += m->type_name == "Dot3D";
        CHECK(dots == 8);
        auto axes = ThreeDAxes();
        CHECK(axes->submobjects.size() == 3 && near(axes->submobjects[0]->stroke_width, 0) && axes->submobjects[2]->gradient_points.size() == 2);
        CHECK(approx(axes->submobjects[2]->points[0], {0, 0, -3.25}) && approx(axes->submobjects[2]->gradient_points[0], {0.175, 0, -3.25}, 1e-3));

        Camera3D view;
        view.on = true;
        CHECK(approx(view.project({1, 2, 0}), {1, 2, 0}, 1e-9));  // the default orientation looks down the z axis
        view.phi = 70 * DEGREES; view.theta = -45 * DEGREES;
        CHECK(near(view.project({1, 1, 1}).x, std::sqrt(2.0) * 20 / (20 - view.rotate({1, 1, 1}).z), 1e-9));
        CHECK(near(view.rotate({0, 0, 1}).y, std::sin(70 * DEGREES), 1e-9) && near(view.rotate({1, 1, 0}).y, 0, 1e-9));

        const char* code = "from manim import *\n\nclass Cam(ThreeDScene):\n    def construct(self):\n        cube = Cube()\n        t = Text(\"T\")\n"
                           "        self.set_camera_orientation(phi=75 * DEGREES, theta=30 * DEGREES)\n        self.add(cube)\n"
                           "        self.add_fixed_in_frame_mobjects(t)\n        self.move_camera(phi=60 * DEGREES, zoom=0.5, run_time=2)\n"
                           "        self.begin_ambient_camera_rotation(rate=0.5)\n        self.wait(1)\n        self.stop_ambient_camera_rotation()\n"
                           "        self.wait(1)\n";
        Project pr;
        std::vector<std::string> notes;
        CHECK(Project::from_python(code, pr, &notes) && pr.three_d && pr.steps.size() == 8);
        bool all_mapped = true;
        for (auto& st : pr.steps) all_mapped &= st.kind != StepKind::Code;
        CHECK(all_mapped && pr.steps[0].kind == StepKind::Camera && near(pr.steps[0].params["phi"].get<double>(), 75 * DEGREES));
        EvalInfo info;
        Scene s0 = evaluate(pr, 0, &info);
        CHECK(near(info.total, 4.0) && s0.camera.on && near(s0.camera.phi, 75 * DEGREES) && near(s0.camera.theta, 30 * DEGREES));
        CHECK(s0.mobjects.size() == 2 && s0.mobjects[1]->fixed_in_frame);
        Scene s1 = evaluate(pr, 1.0);  // half way through move_camera (smooth)
        CHECK(near(s1.camera.phi, 67.5 * DEGREES) && near(s1.camera.zoom, 0.75));
        Scene s2 = evaluate(pr, 2.5), s3 = evaluate(pr, 4.0);
        CHECK(near(s2.camera.theta, 30 * DEGREES + 0.25) && near(s3.camera.theta, 30 * DEGREES + 0.5 * (1 - 1.0 / 30)) && near(s3.camera.phi, 60 * DEGREES));
        std::string py = pr.to_python();
        CHECK(py.find("class Cam(ThreeDScene):") != std::string::npos && py.find("self.set_camera_orientation(phi=75 * DEGREES, theta=30 * DEGREES)") != std::string::npos);
        CHECK(py.find("self.move_camera(phi=60 * DEGREES, zoom=0.5, run_time=2.0)") != std::string::npos && py.find("self.add_fixed_in_frame_mobjects(t)") != std::string::npos);
        Project again = Project::from_json(pr.to_json());
        CHECK(again.three_d && again.steps[3].method == "move_camera" && near(again.steps[3].run_time, 2.0));
        // shaded and sorted by depth: rendering does not crash and draws something
        Frame f(160, 90);
        CameraConfig cc = pr.camera(160, 90);
        cc.view = s3.camera;
        render_mobjects(f, s3.mobjects, cc);
        int lit = 0;
        for (int i = 0; i < 160 * 90; ++i) lit += f.data()[i * 4 + 1] > 40;
        CHECK(lit > 100);
    }

    // logo, point cloud, mobjects that change with time
    {
        auto banner = ManimBanner();
        CHECK(banner->submobjects.size() == 2 && banner->submobjects[0]->submobjects.size() == 3 && approx(banner->get_center(), ORIGIN, 1e-9));
        CHECK(near(banner->submobjects[1]->fill_opacity, 1) && near(banner->submobjects[1]->stroke_width, 0) && banner->submobjects[1]->num_curves() > 20);
        auto cloud = PointCloudDot();
        CHECK(cloud->point_cloud && cloud->points.size() > 1000 && near(cloud->width(), 3.8, 0.01));
        const char* code = "from manim import *\n\nclass Changing(Scene):\n    def construct(self):\n        sq = Square()\n"
                           "        dot = Dot(point=np.array([1.0, -2.0, 0.0]))\n        boundary = AnimatedBoundary(sq, cycle_rate=1.0)\n"
                           "        trace = TracedPath(dot.get_center, stroke_width=4.0)\n        self.add(sq, dot, boundary, trace)\n"
                           "        self.play(dot.animate.shift(3 * UP), run_time=1)\n        self.wait(1)\n";
        Project pr;
        CHECK(Project::from_python(code, pr) && pr.objects.size() == 4);
        EvalInfo info;
        evaluate(pr, 0, &info);
        CHECK(info.python_only_objects == 0 && info.warnings.empty());
        CHECK(info.objects["trace"]->num_curves() == 1 && near(info.objects["trace"]->height(), 0));
        evaluate(pr, 1.5, &info);
        // TracedPath.update_path is an updater: a line per call. Manim 0.22.1 has 192 points at the frame of 1.5 s (30 frames of
        // the play, the update after it, the one before the wait, 16 frames of the wait); the dot has moved up by 3
        CHECK(info.objects["trace"]->num_curves() == 48 && near(info.objects["trace"]->height(), 3) && near(info.objects["trace"]->stroke_width, 4));
        auto& copies = info.objects["boundary"]->submobjects;
        // 1.5 s minus the two frames the updaters lose: the second colour is being drawn, the first fades
        CHECK(copies.size() == 2 && near(copies[0]->stroke_width, 3) && copies[0]->stroke_color == parse_color("BLUE_B"));
        CHECK(copies[1]->stroke_color == parse_color("BLUE_D") && copies[1]->stroke_width > 0.5 && copies[1]->stroke_width < 2.5);
        CHECK(pr.to_python().find("trace = TracedPath(dot.get_center, stroke_width=4.0)") != std::string::npos);
    }

    // ManimBanner: Create(banner), banner.expand(), Unwrite(banner)
    {
        const char* code = "from manim import *\n\nclass B(Scene):\n    def construct(self):\n        banner = ManimBanner().scale(0.5)\n"
                           "        self.play(Create(banner))\n        self.play(banner.expand(direction=\"right\"))\n        self.wait(1)\n        self.play(Unwrite(banner))\n";
        Project pr;
        CHECK(Project::from_python(code, pr) && pr.steps.size() == 4 && pr.steps[1].anims[0].type == "expand");
        EvalInfo info;
        evaluate(pr, 1.99, &info);
        CHECK(info.python_only_animations == 0 && info.warnings.empty() && near(info.total, 2 + 1.5 + 1 + 1));
        auto b = info.objects["banner"];
        CHECK(b->submobjects.size() == 2);
        double left = b->submobjects[1]->get_critical_point(LEFT).x, shapes_x = b->submobjects[0]->get_center().x;
        evaluate(pr, 4.0, &info);  // expanded: shapes, "anim", M; the M has not moved (direction right)
        b = info.objects["banner"];
        CHECK(b->submobjects.size() == 3 && b->submobjects[1]->submobjects.size() == 4);
        CHECK(near(b->submobjects[2]->get_critical_point(LEFT).x, left) && near(b->submobjects[0]->get_center().x, shapes_x + 6.25 * 0.5, 0.02));
        CHECK(near(b->submobjects[1]->submobjects[0]->fill_opacity, 1));
        evaluate(pr, 2.5, &info);  // on the way: only the letters the square has passed are visible
        b = info.objects["banner"];
        CHECK(b->submobjects.size() >= 3 && b->submobjects.back()->fill_opacity == 0);
        CHECK(pr.to_python().find("self.play(banner.expand(direction=\"right\"))") != std::string::npos);
    }

    // updaters, always_redraw, ValueTracker, method calls between steps
    {
        const char* code = "from manim import *\n\nclass U(Scene):\n    def construct(self):\n        tracker = ValueTracker(-3.0)\n"
                           "        dot = Dot()\n        number = DecimalNumber(0.0)\n"
                           "        number.add_updater(lambda m: m.set_value(tracker.get_value()).next_to(dot, UP))\n"
                           "        dot.add_updater(lambda m: m.set_x(tracker.get_value()))\n"
                           "        line = always_redraw(lambda: Line(ORIGIN, dot.get_center()))\n        sq = Square()\n"
                           "        self.add(dot, number, line, sq)\n        self.play(tracker.animate.set_value(3.0), run_time=2, rate_func=linear)\n"
                           "        sq.add_updater(lambda m, dt: m.shift(RIGHT * dt))\n        self.wait(1)\n"
                           "        sq.clear_updaters()\n        sq.set_color(GREEN)\n        self.wait(1)\n";
        Project pr;
        CHECK(Project::from_python(code, pr) && pr.objects.size() == 5 && pr.steps.size() == 6);
        CHECK(pr.steps[1].kind == StepKind::Call && pr.steps[1].objects[0] == "sq" && pr.objects[2].methods.size() == 1);
        EvalInfo info;
        evaluate(pr, 1.0, &info);
        CHECK(info.warnings.empty() && info.python_only_objects == 0);
        CHECK(near(info.objects["dot"]->get_center().x, 0, 1e-6) && near(info.objects["line"]->end_point().x, 0, 1e-6));
        CHECK(info.objects["number"]->get_center().y > 0.2 && near(info.objects["sq"]->get_center().x, 0));
        evaluate(pr, 1.5, &info);
        CHECK(near(info.objects["dot"]->get_center().x, 1.5, 1e-6) && near(info.objects["line"]->end_point().x, 1.5, 1e-6));
        CHECK(near(info.objects["number"]->attrs["number"], 1.5, 1e-6));
        evaluate(pr, 4.0, &info);  // a wait of 30 frames moves the square by 29 frames (the first one has dt = 0)
        CHECK(near(info.objects["sq"]->get_center().x, 29 / 30.0, 1e-6) && info.objects["sq"]->stroke_color == parse_color("GREEN"));
        std::string py = pr.to_python();
        CHECK(py.find("sq.add_updater(lambda m, dt: m.shift(RIGHT * dt))") != std::string::npos && py.find("sq.clear_updaters()") != std::string::npos);
        CHECK(py.find("always_redraw(lambda: Line(ORIGIN, dot.get_center()))") != std::string::npos);
        Project again = Project::from_json(pr.to_json());
        CHECK(again.steps.size() == 6 && again.steps[1].kind == StepKind::Call && again.steps[1].code == pr.steps[1].code);
    }

    // coordinate-system methods, values read from the scene, parts of objects, copy(), constructors inside calls
    {
        const char* code = "from manim import *\nclass G(Scene):\n    def construct(self):\n"
                           "        ax = Axes(x_range=[0, 5, 1], y_range=[0, 6, 1], x_length=5, y_length=6)\n"
                           "        graph = ax.plot(lambda x: 0.25 * x**2, x_range=[0, 4], color=BLUE)\n"
                           "        area = ax.get_area(graph, x_range=[1, 3])\n"
                           "        rects = ax.get_riemann_rectangles(graph, x_range=[1, 3], dx=0.5)\n"
                           "        dot = Dot(ax.c2p(2, 1))\n"
                           "        vline = ax.get_vertical_line(ax.i2gp(2, graph), color=YELLOW)\n"
                           "        g = VGroup(Circle(), Square()).arrange(RIGHT)\n"
                           "        g[1].set_color(RED)\n"
                           "        self.add(ax, graph)\n"
                           "        self.play(dot.animate.shift(UP))\n"
                           "        d2 = dot.copy().set_color(GREEN)\n"
                           "        d3 = Dot(dot.get_center() + RIGHT)\n"
                           "        self.play(Indicate(g[0]), d2.animate.move_to(ax.c2p(4, 4)))\n";
        Project pr;
        std::vector<std::string> kept;
        CHECK(Project::from_python(code, pr, &kept) && kept.empty());
        CHECK(pr.objects.size() == 11 && pr.steps.size() == 4);
        CHECK(pr.object("graph") && pr.object("graph")->type == "plot" && pr.object("graph")->params["mobject"] == "ax");
        CHECK(pr.object("dot") && is_live_value(pr.object("dot")->params["point"]));
        CHECK(pr.steps.size() == 4 && pr.steps[3].defines == std::vector<std::string>({"d2", "d3"}));
        EvalInfo info;
        evaluate(pr, 0, &info);
        CHECK(info.warnings.empty() && info.python_only_objects == 0 && info.python_only_animations == 0);
        // the axes are 1 unit per number and centred: the origin is at (-2.5, -3)
        Vec3 origin = coords_to_point(*info.objects["ax"], 0, 0);
        CHECK(near(origin.x, -2.5, 1e-9) && near(origin.y, -3, 1e-9));
        CHECK(near(point_to_coords(*info.objects["ax"], {0.5, -1, 0}).x, 3, 1e-9));
        CHECK(near(info.objects["dot"]->get_center().x, -0.5, 1e-9) && near(info.objects["dot"]->get_center().y, -2, 1e-9));
        CHECK(near(info.objects["graph"]->end_point().x, 1.5, 1e-9) && near(info.objects["graph"]->end_point().y, 1, 1e-9));
        CHECK(info.objects["rects"]->submobjects.size() == 4 && near(info.objects["rects"]->submobjects[3]->height(), 0.25 * 2.5 * 2.5, 1e-9));
        CHECK(info.objects["area"]->fill_gradient.size() == 2 && near(info.objects["area"]->fill_opacity, 0.3));
        CHECK(near(info.objects["vline"]->height(), 1, 1e-9) && info.objects["g"]->submobjects[1]->stroke_color == parse_color("RED"));
        evaluate(pr, 2.0, &info);  // the copy and d3 are made after the dot has moved up
        CHECK(near(info.objects["d3"]->get_center().x, 0.5, 1e-9) && near(info.objects["d3"]->get_center().y, -1, 1e-9));
        CHECK(near(info.objects["d2"]->get_center().x, 1.5, 1e-6) && near(info.objects["d2"]->get_center().y, 1, 1e-6));
        CHECK(info.objects["d2"]->fill_color == parse_color("GREEN") && !(info.objects["dot"]->fill_color == parse_color("GREEN")));
        std::string py = pr.to_python();
        CHECK(py.find("graph = ax.plot(lambda x: 0.25 * x**2, x_range=[0, 4], color=BLUE)") != std::string::npos);
        CHECK(py.find("dot = Dot(point=ax.c2p(2, 1))") != std::string::npos && py.find("g[1].set_color(RED)") != std::string::npos);
        CHECK(py.find("d2 = dot.copy().set_color(GREEN)") != std::string::npos && py.find("d3 = Dot(point=dot.get_center() + RIGHT)") != std::string::npos);
        CHECK(py.find("d2 = dot.copy()") > py.find("self.play(dot.animate.shift(UP))"));
        Project again;
        CHECK(Project::from_python(py, again) && again.objects.size() == pr.objects.size() && again.steps.size() == pr.steps.size());
        Project js = Project::from_json(pr.to_json());
        CHECK(js.steps.size() == 4 && js.steps[3].defines == pr.steps[3].defines && is_live_value(js.object("dot")->params["point"]));
    }

    // NumPy arrays, helper functions given by name or called inside a lambda, strings worked out at every frame
    {
        std::vector<double> arr;
        CHECK(array_value("np.linspace(0, 1, 5) * 2", arr) && arr.size() == 5 && near(arr[4], 2));
        CHECK(array_value("np.unique(np.sort(np.concatenate([np.arange(3), [1, 5]])))", arr) && arr.size() == 4 && near(arr[3], 5));
        CHECK(array_value("(6 / (np.arange(1, 4) + 0.5))[(6 / (np.arange(1, 4) + 0.5) >= 2) & (6 / (np.arange(1, 4) + 0.5) <= 3)]", arr) &&
              arr.size() == 1 && near(arr[0], 2.4));
        CHECK(array_value("np.full_like(np.arange(4), 2.0) if 0.05 < 0.1 else np.arange(4)", arr) && arr.size() == 4 && near(arr[2], 2));
        CHECK(!array_value("3 + 4", arr) && !array_value("Circle()", arr));
        const char* code = "from manim import *\nimport numpy as np\nclass H(Scene):\n    def construct(self):\n"
                           "        self.wait(0.5)\n"
                           "        tr = ValueTracker(1.35)\n"
                           "        style = {\"stroke_width\": 6, \"color\": RED}\n"
                           "        ax = Axes(x_range=[1.25, 1.35, 0.025], y_range=[0, 2.3, 0.5], x_length=8, y_length=3,\n"
                           "                  axis_config={\"include_tip\": False})\n"
                           "        xs = np.linspace(1.25, 1.35, 200)\n"
                           "        ys = 2 * np.abs(np.cos(PI * 16 / xs))\n"
                           "        curve = ax.plot_line_graph(x_values=xs, y_values=ys, add_vertex_dots=False)\n"
                           "        cover = Rectangle(width=8, height=ax.y_length + 0.5, fill_color=BLACK, fill_opacity=1, stroke_width=0)\n"
                           "        cover.move_to(ax.coords_to_point(1.25, 1.25), aligned_edge=LEFT)\n"
                           "        def update_cover(mob):\n"
                           "            p1 = ax.coords_to_point(1.25, 0)\n"
                           "            p2 = ax.coords_to_point(tr.get_value(), 0)\n"
                           "            new_width = abs(p2[0] - p1[0])\n"
                           "            if new_width < 0.001: new_width = 0.001\n"
                           "            mob.stretch_to_fit_width(new_width, about_edge=LEFT)\n"
                           "            mob.move_to([mob.get_center()[0], ax.coords_to_point(1.25, 1.25)[1], 0])\n"
                           "        cover.add_updater(update_cover)\n"
                           "        def get_dot():\n"
                           "            w = tr.get_value()\n"
                           "            val = 2 * np.abs(np.cos(PI * 16 / w))\n"
                           "            return Dot(ax.coords_to_point(w, val), color=color_gradient([RED, BLUE], 11)[int((1.35 - w) * 100)])\n"
                           "        dot = always_redraw(get_dot)\n"
                           "        def info():\n"
                           "            d = 1.35 - tr.get_value()\n"
                           "            if d < 0.01:\n"
                           "                res = \"none\"\n"
                           "            else:\n"
                           "                res = f\"{d * 1000:.0f} nm\"\n"
                           "            return f\"Shift: {res}\"\n"
                           "        label = always_redraw(lambda: Text(info(), font_size=24).next_to(ax, DOWN))\n"
                           "        def pair():\n"
                           "            a = Line(LEFT, RIGHT, **style).shift(UP * tr.get_value())\n"
                           "            b = Text(\"a\" + \"b\", font_size=20).next_to(a, UP)\n"
                           "            return VGroup(a, b)\n"
                           "        both = always_redraw(pair)\n"
                           "        big = Text(f\"{int(3000.7):,} cycles\")\n"
                           "        note = None\n"
                           "        if note is None:\n"
                           "            note = \"x\"\n"
                           "        t2 = Text(note)\n"
                           "        self.add(ax, curve, cover, dot, label, both)\n"
                           "        self.play(tr.animate.set_value(1.25), run_time=2, rate_func=linear)\n";
        Project pr;
        std::vector<std::string> kept;
        CHECK(Project::from_python(code, pr, &kept) && kept.empty());
        CHECK(pr.object("curve") && is_live_value(pr.object("curve")->params["x_values"]));
        CHECK(pr.object("big") && pr.object("big")->params["text"] == "3,000 cycles" && pr.object("t2") && pr.object("t2")->params["text"] == "x");
        CHECK(pr.object("dot") && pr.object("dot")->params["func"].get<std::string>().rfind("lambda: Dot(", 0) == 0);
        EvalInfo info;
        evaluate(pr, 1.5, &info);  // the tracker is at 1.30: half of the axis is covered
        CHECK(info.warnings.empty());
        auto cover = info.objects["cover"], ax = info.objects["ax"], dot = info.objects["dot"], both = info.objects["both"];
        CHECK(cover && ax && near(cover->width(), 4, 1e-6) && near(cover->get_critical_point(LEFT).x, coords_to_point(*ax, 1.25, 0, 0).x, 1e-6));
        CHECK(dot && near(dot->get_center().x, coords_to_point(*ax, 1.30, 0, 0).x, 1e-6) && dot->fill_color.b > 0.3 && dot->fill_color.r > 0.3);
        CHECK(both && both->submobjects.size() == 2 && near(both->submobjects[0]->get_center().y, 1.30, 1e-6) &&
              both->submobjects[1]->get_center().y > 1.30 && near(both->submobjects[0]->stroke_width, 6));
        CHECK(info.objects["curve"] && info.objects["curve"]->family().size() >= 2);
        Project again;
        CHECK(Project::from_python(pr.to_python(), again) && again.objects.size() == pr.objects.size() && again.steps.size() == pr.steps.size());
    }
    // a function the scene calls for an animation inside a play
    {
        const char* code = "from manim import *\nclass U(Scene):\n    def construct(self):\n"
                           "        axes = Axes(x_range=[0, 10, 1], y_range=[-1, 3, 1], x_length=10, y_length=5)\n"
                           "        def signal(t):\n"
                           "            envelope = np.exp(-((t - 5)**2) / 6)\n"
                           "            return envelope * (1 + 0.5 * np.cos(3 * t))\n"
                           "        curve = axes.plot(signal, color=YELLOW)\n"
                           "        line = Line(axes.c2p(0, -1), axes.c2p(0, 3))\n"
                           "        dot = Dot()\n"
                           "        def update_dot(m):\n"
                           "            t = axes.p2c(line.get_center())[0]\n"
                           "            m.move_to(axes.c2p(t, signal(t)))\n"
                           "        self.add(axes, curve, line, dot)\n"
                           "        self.play(UpdateFromFunc(dot, update_dot), line.animate.move_to(axes.c2p(10, 1)), run_time=2, rate_func=linear)\n";
        Project pr;
        std::vector<std::string> kept;
        CHECK(Project::from_python(code, pr, &kept) && kept.empty());
        EvalInfo info;
        evaluate(pr, 1.0, &info);
        CHECK(info.warnings.empty());
        auto dot = info.objects["dot"], axes = info.objects["axes"];
        // the dot is where the line was one frame before (UpdateFromFunc comes first in the play), on the curve
        Vec3 c = dot && axes ? point_to_coords(*axes, dot->get_center()) : Vec3{0, 0, 0};
        CHECK(dot && axes && c.x > 4.7 && c.x < 5.0 && near(c.y, std::exp(-(c.x - 5) * (c.x - 5) / 6) * (1 + 0.5 * std::cos(3 * c.x)), 1e-6));
    }

    // always_shift / always_rotate / f_always / cycle_animation / ChangeSpeed.add_updater (mobject_update_utils.py, speedmodifier.py)
    {
        const char* code = "from manim import *\nclass H(Scene):\n    def construct(self):\n"
                           "        a = Square(side_length=0.5).shift(LEFT*4)\n"
                           "        b = Triangle().shift(UP*2)\n"
                           "        s = Dot(RIGHT*2)\n"
                           "        c = Circle(radius=0.3).shift(DOWN*2)\n"
                           "        r = Square(side_length=0.6).shift(DOWN*2+LEFT*4)\n"
                           "        self.add(a, b, s, c, r)\n"
                           "        always_shift(a, RIGHT, rate=2)\n"
                           "        always_rotate(b, rate=PI/2)\n"
                           "        f_always(c.move_to, s.get_center)\n"
                           "        cycle_animation(Rotate(r, PI, run_time=2, rate_func=linear))\n"
                           "        self.play(s.animate.shift(UP*2), run_time=2, rate_func=linear)\n";
        Project pr;
        std::vector<std::string> kept;
        CHECK(Project::from_python(code, pr, &kept) && kept.empty());
        EvalInfo i0, i1;
        evaluate(pr, 0.0, &i0);
        evaluate(pr, 2.0, &i1);
        CHECK(i1.warnings.empty());
        auto a = i1.objects["a"], b0 = i0.objects["b"], b = i1.objects["b"], c = i1.objects["c"], r0 = i0.objects["r"], r1 = i1.objects["r"];
        CHECK(a && std::abs(a->get_center().x) < 0.07);  // -4 + 2 * 2 (the first frame has dt = 0)
        CHECK(b && b0 && b->points.size() == b0->points.size() && (b->points[0] - b0->points[0]).norm() > 1.0);  // turned (about its own centre, which moves)
        CHECK(c && (c->get_center() - Vec3{2, 2, 0}).norm() < 0.1);
        CHECK(r0 && r1 && r1->points.size() == r0->points.size());
        evaluate(pr, 1.0, &i1);  // half of the cycle: the square is turned by PI / 2 * (1 / 2 of 2 s)
        auto rh = i1.objects["r"];
        CHECK(rh && (rh->points[0] - r0->points[0]).norm() > 0.5);
        std::string py = pr.to_python();
        CHECK(py.find("turn_animation_into_updater(Rotate(r, PI, run_time=2, rate_func=linear), cycle=True, delay=0)") != std::string::npos);
        Project again;
        CHECK(Project::from_python(py, again) && again.objects.size() == pr.objects.size());
    }
    {
        const char* code = "from manim import *\nclass H(Scene):\n    def construct(self):\n"
                           "        a = Dot(LEFT*4)\n"
                           "        b = Dot(LEFT*4+DOWN)\n"
                           "        self.add(a, b)\n"
                           "        ChangeSpeed.add_updater(a, lambda x, dt: x.shift(RIGHT*2*dt))\n"
                           "        b.add_updater(lambda x, dt: x.shift(RIGHT*2*dt))\n"
                           "        self.play(ChangeSpeed(Wait(2), speedinfo={0.4: 1, 0.5: 0.2, 0.8: 0.2, 1: 1}))\n";
        Project pr;
        std::vector<std::string> kept;
        CHECK(Project::from_python(code, pr, &kept) && kept.empty());
        EvalInfo info;
        evaluate(pr, pr.steps.empty() ? 0 : 4.79, &info);
        CHECK(info.warnings.empty());
        auto a = info.objects["a"], b = info.objects["b"];
        CHECK(a && b && std::abs(a->get_center().x - 0.0) < 0.15 && std::abs(b->get_center().x - (-4 + 2 * 4.79)) < 0.15);  // a: 2 s of animation time
        CHECK(pr.to_python().find("ChangeSpeed.add_updater(a, lambda x, dt: x.shift(RIGHT*2*dt))") != std::string::npos);
    }
    // StreamLines.start_animation / end_animation / create, and auto_zoom of a single mobject
    {
        const char* code = "from manim import *\nclass S(Scene):\n    def construct(self):\n"
                           "        func = lambda pos: np.sin(pos[0] / 2) * UR + np.cos(pos[1] / 2) * LEFT\n"
                           "        sl = StreamLines(func, stroke_width=3, max_anchors_per_line=10, virtual_time=1, color=BLUE)\n"
                           "        self.add(sl)\n"
                           "        sl.start_animation(warm_up=False, flow_speed=2)\n"
                           "        self.wait(sl.virtual_time / sl.flow_speed)\n"
                           "        self.play(sl.end_animation())\n";
        Project pr;
        std::vector<std::string> kept;
        CHECK(Project::from_python(code, pr, &kept) && kept.empty());
        EvalInfo info;
        Scene frame = evaluate(pr, 0.25, &info);
        CHECK(info.warnings.empty() && info.step_duration.size() >= 2 && near(info.step_duration[0], 0.5, 1e-9));
        // creation run time = 0.5 / 1.3 * ease_out_sine(0.001) * 1000, after the 0.5 s of the longest flash
        CHECK(near(info.step_duration[1], 0.5 + 0.5 / 1.3 * std::sin(0.001 * PI / 2) * 1000, 0.05));
        auto sl = frame.mobjects.empty() ? MobPtr() : frame.mobjects[0];
        CHECK(sl && !sl->submobjects.empty() && sl->submobjects[0]->attrs.count("time") && sl->attrs["flowing"] == 1);
        double full = 0, shown = 0;
        for (auto& line : sl->submobjects) { full += line->hidden_parts.count("stream_full") ? line->hidden_parts["stream_full"]->arc_length() : 0; shown += line->arc_length(); }
        CHECK(full > 0 && shown < full);  // only a part of every line is shown while it flows
        EvalInfo end;
        evaluate(pr, 0.25, &end);
        std::string py = pr.to_python();
        CHECK(py.find("end_animation()") != std::string::npos && py.find("start_animation(") != std::string::npos);
    }
    {
        const char* code = "from manim import *\nclass S(Scene):\n    def construct(self):\n"
                           "        sl = StreamLines(lambda pos: pos, x_range=[-3, 3, 1], y_range=[-2, 2, 1], virtual_time=1, color=YELLOW)\n"
                           "        self.play(sl.create())\n";
        Project pr;
        std::vector<std::string> kept;
        CHECK(Project::from_python(code, pr, &kept) && kept.empty());
        EvalInfo info;
        evaluate(pr, 0.5, &info);
        auto sl = info.objects["sl"];
        double n = sl ? (double)sl->submobjects.size() : 1;
        CHECK(info.warnings.empty() && n > 1 && near(info.total, 1.0 + 0.5 * (n - 1) / n, 1e-6));  // run_time + lag_ratio * (n - 1), lag_ratio = run_time / 2 / n
    }
    {
        const char* code = "from manim import *\nclass Z(MovingCameraScene):\n    def construct(self):\n"
                           "        s = Square().shift(LEFT*3)\n"
                           "        c = Circle().shift(RIGHT*3)\n"
                           "        g = VGroup(s, c)\n"
                           "        self.add(g)\n"
                           "        self.play(self.camera.auto_zoom(s))\n"
                           "        self.play(self.camera.auto_zoom(g, margin=1))\n";
        Project pr;
        std::vector<std::string> kept;
        CHECK(Project::from_python(code, pr, &kept) && kept.empty());
        EvalInfo info;
        evaluate(pr, 1.0, &info);
        CHECK(info.warnings.empty() && near(info.total, 2.0, 1e-9));
    }

    // functions that keep state on a mobject, call methods on other objects, or do something in one branch only
    {
        const char* code = "from manim import *\nclass F(Scene):\n    def construct(self):\n"
                           "        a = Line(LEFT, RIGHT)\n"
                           "        b = Line(LEFT + UP, RIGHT + UP)\n"
                           "        tr = ValueTracker(0)\n"
                           "        dot = Dot()\n"
                           "        dot.t = 0\n"
                           "        def move(m, dt):\n"
                           "            m.t += dt\n"
                           "            m.move_to(RIGHT * m.t)\n"
                           "            if m.t > 0.5:\n"
                           "                m.set_color(RED)\n"
                           "        dot.add_updater(move)\n"
                           "        self.add(a, b, dot)\n"
                           "        def flick(mob):\n"
                           "            if not hasattr(mob, \"on\"):\n"
                           "                mob.on = True\n"
                           "            mob.on = not mob.on\n"
                           "            if mob.on:\n"
                           "                a.set_stroke(opacity=1)\n"
                           "                b.set_stroke(opacity=0)\n"
                           "            else:\n"
                           "                a.set_stroke(opacity=0)\n"
                           "                b.set_stroke(opacity=1)\n"
                           "        self.play(tr.animate.set_value(1), UpdateFromFunc(a, flick), run_time=1, rate_func=linear)\n";
        Project pr;
        std::vector<std::string> kept;
        CHECK(Project::from_python(code, pr, &kept) && kept.empty());
        EvalInfo i1, i2;
        evaluate(pr, 10.0 / pr.fps, &i1);
        evaluate(pr, 11.0 / pr.fps, &i2);
        CHECK(i1.warnings.empty() && i2.warnings.empty());
        auto a1 = i1.objects["a"], b1 = i1.objects["b"], a2 = i2.objects["a"], b2 = i2.objects["b"];
        CHECK(a1 && b1 && a2 && b2 && a1->stroke_opacity + b1->stroke_opacity == 1 && a1->stroke_opacity != a2->stroke_opacity &&
              b1->stroke_opacity == a2->stroke_opacity);
        EvalInfo end;
        evaluate(pr, 1.0, &end);
        auto dot = end.objects["dot"];
        CHECK(dot && dot->get_center().x > 0.9 && dot->get_center().x < 1.05 && dot->fill_color.r > 0.9 && dot->fill_color.b < 0.4);
        Project again;
        CHECK(Project::from_python(pr.to_python(), again) && again.steps.size() == pr.steps.size());
    }

    // classes of the script: a mobject class with attributes and methods, helper methods of the scene class, a base scene
    {
        const char* code = "from manim import *\n"
                           "class LabeledBox(VGroup):\n"
                           "    def __init__(self, label, width=2.0, color=BLUE, **kwargs):\n"
                           "        super().__init__(**kwargs)\n"
                           "        self.rect = Rectangle(width=width, height=1, color=color)\n"
                           "        self.label = Text(label, font_size=24)\n"
                           "        self.label.move_to(self.rect)\n"
                           "        self.add(self.rect, self.label)\n"
                           "    def highlight(self, color=YELLOW):\n"
                           "        self.rect.set_stroke(color, width=8)\n"
                           "        return self\n"
                           "class Ball(Circle):\n"
                           "    def __init__(self, radius=0.5, **kwargs):\n"
                           "        super().__init__(radius=radius, **kwargs)\n"
                           "        self.set_fill(self.get_color(), opacity=0.5)\n"
                           "class Base(Scene):\n"
                           "    def make_title(self, text):\n"
                           "        title = Text(text, font_size=40)\n"
                           "        title.to_edge(UP)\n"
                           "        return title\n"
                           "class Demo(Base):\n"
                           "    def construct(self):\n"
                           "        title = self.make_title(\"Boxes\")\n"
                           "        a = LabeledBox(\"one\").shift(LEFT * 3)\n"
                           "        b = LabeledBox(\"two\", width=3, color=RED, z_index=2)\n"
                           "        b.highlight()\n"
                           "        balls = [Ball(color=GREEN).shift(DOWN * (k + 1)) for k in range(2)]\n"
                           "        points = [[2 * math.cos(2 * PI * i / 4), 2 * math.sin(2 * PI * i / 4), 0] for i in range(4)]\n"
                           "        poly = Polygon(*points)\n"
                           "        levels = [[a]]\n"
                           "        levels.append([])\n"
                           "        levels[1].append(b)\n"
                           "        self.add(title, a, b, poly, *balls)\n"
                           "        self.play(a.rect.animate.set_color(GREEN), levels[1][0].animate.shift(UP))\n"
                           "        self.show_box(b)\n"
                           "    def show_box(self, box):\n"
                           "        self.play(Indicate(box))\n";
        Project pr;
        std::vector<std::string> kept;
        CHECK(Project::from_python(code, pr, &kept) && kept.empty());
        CHECK(pr.scene_name == "Demo" && pr.object("a") && pr.object("b") && pr.object("poly") && pr.steps.size() >= 2);
        EvalInfo info;
        evaluate(pr, 0.0, &info);
        CHECK(info.warnings.empty());
        auto a = info.objects["a"], b = info.objects["b"], poly = info.objects["poly"];
        CHECK(a && a->submobjects.size() == 2 && near(a->get_center().x, -3, 1e-6));
        CHECK(b && b->submobjects.size() == 2 && near(b->submobjects[0]->width(), 3, 1e-6) && near(b->submobjects[0]->stroke_width, 8, 1e-9));
        CHECK(poly && near(poly->width(), 4, 1e-6) && near(poly->height(), 4, 1e-6));
        int balls = 0;
        for (auto& o : pr.objects)
            if (o.type == "Circle") {
                auto m = info.objects[o.id];
                CHECK(m && near(m->fill_opacity, 0.5, 1e-9) && m->fill_color.g > 0.5 && m->fill_color.r < 0.6);  // set_fill(self.get_color())
                ++balls;
            }
        CHECK(balls == 2);
        Project again;
        CHECK(Project::from_python(pr.to_python(), again) && again.objects.size() == pr.objects.size());
    }

    {   // a script with several scenes: the list of them, and one read on its own
        std::string code = "from manim import *\n\nclass Base(Scene):\n    def title(self, t):\n        self.add(Text(t))\n\n"
                           "class First(Base):\n    def construct(self):\n        c = Circle()\n        self.play(Create(c))\n\n"
                           "class Second(Base):\n    def construct(self):\n        s = Square()\n        self.title(\"two\")\n"
                           "        self.play(FadeIn(s))\n        self.wait()\n";
        auto scenes = python_scenes(code);
        CHECK(scenes.size() == 2 && scenes[0] == "First" && scenes[1] == "Second");
        Project a, b;
        CHECK(Project::from_python(code, a) && a.scene_name == "First" && a.object("c") && !a.object("s"));
        CHECK(Project::from_python(select_python_scene(code, "Second"), b) && b.scene_name == "Second" && b.object("s") && !b.object("c"));
        CHECK(b.steps.size() == 2 && b.objects.size() == 2);  // the Text of self.title() is made right in self.add and shown from the start; the play and the wait
        CHECK(select_python_scene(code, "Missing") == code);
    }

    {   // the last classes of the Manim API: an SVG path, the word-by-word animation, and the ones that only raise in Manim
        Project pr;
        std::string code = "from manim import *\nimport svgelements as se\n\nclass S(Scene):\n    def construct(self):\n"
                           "        p = VMobjectFromSVGPath(se.Path(\"M 0 0 L 2 0 L 1 1.5 Z\"))\n        t = Text(\"ab cd\")\n"
                           "        tip = ArrowTip()\n        self.add(p)\n        self.play(AddTextWordByWord(t))\n        self.play(ShowPartial(p))\n";
        CHECK(Project::from_python(code, pr) && pr.object("p") && pr.object("tip"));
        bool kept = false;
        for (auto& st : pr.steps) kept = kept || st.kind == StepKind::Code;
        CHECK(!kept);
        EvalInfo info;
        evaluate(pr, 0.1, &info);
        CHECK(info.objects.count("p") && near(info.objects["p"]->width(), 2, 1e-6) && near(info.objects["p"]->height(), 1.5, 1e-6));
        CHECK(info.step_duration.size() == 2 && near(info.step_duration[0], 4 * 0.065, 1e-6));  // four letters
        int tip = 0, partial = 0;
        for (auto& w : info.warnings) { tip += w.find("ArrowTip") != std::string::npos; partial += w.find("ShowPartial") != std::string::npos; }
        CHECK(tip == 1 && partial == 1);
        for (auto name : {"Typst", "MathTypst", "ImageMobjectFromCamera", "VMobjectFromSVGPath", "ArrowTip"}) CHECK(Registry::get().mobject(name) && Registry::get().mobject(name)->native);
        for (auto name : {"AddTextWordByWord", "ShowPartial", "TransformAnimations"}) CHECK(Registry::get().animation(name) && Registry::get().animation(name)->native);
    }

    {   // Scene.add / remove / replace are family-aware (scene.py restructure_mobjects)
        auto a = Square(), b = Circle(), c = Triangle();
        auto g = VGroup({a, b, c});
        Scene sc;
        sc.add(g);
        sc.remove(a);  // the group is dissolved at its place, a dropped, b and c stay
        CHECK(sc.mobjects.size() == 2 && sc.mobjects[0] == b && sc.mobjects[1] == c);
        auto d = Dot();
        Scene s2;
        auto g2 = VGroup({a, b});
        s2.add(g2);
        s2.replace(a, d);  // replaced inside the group
        CHECK(s2.mobjects.size() == 1 && g2->submobjects[0] == d && g2->submobjects[1] == b);
        Scene s3;
        s3.add(a);
        s3.add(b);
        s3.add(a);  // re-adding moves to the end
        CHECK(s3.mobjects.size() == 2 && s3.mobjects[1] == a);
        auto g3 = VGroup({b, c});
        s3.add(g3);  // a group absorbs its members
        CHECK(s3.mobjects.size() == 2 && s3.mobjects[1] == g3);
    }

    {   // scene-removal audit: play(lag_ratio=), self.mobjects, move_to(part), FadeIn target_position, outline colour
        Project pl;
        std::string code = "from manim import *\n\nclass L(Scene):\n    def construct(self):\n"
                           "        a = Square()\n        b = Circle()\n        self.play(FadeIn(a), FadeIn(b), lag_ratio=0.5)\n"
                           "        self.play(*[FadeOut(m) for m in self.mobjects])\n        self.wait(0.5)\n";
        CHECK(Project::from_python(code, pl));
        EvalInfo li;
        evaluate(pl, 0.0, &li);
        CHECK(pl.steps.size() == 3 && near(li.total, 2.5, 1e-6));  // both play steps last 1 s, nothing is staggered
        Project pm;
        std::string code2 = "from manim import *\n\nclass M(Scene):\n    def construct(self):\n"
                            "        g = VGroup(Square(), Circle()).arrange(RIGHT)\n        d = Dot().move_to(g[1])\n"
                            "        e = Dot().move_to(g[1].get_center() + UP)\n        self.add(g, d, e)\n";
        CHECK(Project::from_python(code2, pm));
        EvalInfo mi;
        evaluate(pm, 0.0, &mi);
        CHECK(mi.warnings.empty() && mi.objects.count("d") && mi.objects.count("g"));
        if (mi.objects.count("d") && mi.objects.count("g")) CHECK(near((mi.objects["d"]->get_center() - mi.objects["g"]->submobjects[1]->get_center()).norm(), 0, 1e-6));
        if (mi.objects.count("e")) CHECK(near(mi.objects["e"]->get_center().y, 1, 1e-6));
    }

    {   // mobject-core audit: VectorizedPoint transform, become, gradients, z_index, path building, config
        auto pt = VectorizedPoint({-2, 0, 0}), ci = Circle();
        pt->align_data(*ci);  // used to crash: the single point was thrown away
        CHECK(pt->points.size() == ci->points.size());
        auto empty = VMobject::make();
        empty->align_data(*ci);
        CHECK(empty->points.size() == ci->points.size());

        auto m = Square();  // become() keeps what Manim does not copy: flags, saved state, target, updaters
        m->fixed_in_frame = true;
        m->saved_state = m->copy();
        m->updater_sources = {"f"};
        m->become(*Circle());
        CHECK(m->fixed_in_frame && m->saved_state && m->updater_sources.size() == 1 && m->num_curves() == 8);

        auto g = Square();  // a colour list is replaced by set_color / set_fill / set_stroke
        g->fill_gradient = {parse_color("RED"), parse_color("BLUE")};
        g->set_color(parse_color("GREEN"));
        CHECK(g->fill_gradient.empty());
        g->fill_gradient = {parse_color("RED"), parse_color("BLUE")};
        auto ga = Square(), gb = Square();
        gb->set_color(parse_color("GREEN"));
        ga->fill_gradient = {parse_color("RED"), parse_color("BLUE")};
        g->interpolate(*ga, *gb, 1.0);  // Transform to a single colour ends on it
        CHECK(g->fill_gradient.size() == 2 && near(g->fill_gradient[0].g, parse_color("GREEN").g, 1e-6));

        auto pth = VMobject::make();  // Manim's path-building methods
        pth->start_new_path({-3, 0, 0});
        pth->add_line_to_checked({-3, 1, 0});
        pth->add_line_to_checked({-2, 1, 0});
        CHECK(pth->num_curves() == 2 && !pth->is_closed());
        pth->close_path();
        CHECK(pth->num_curves() == 3 && pth->is_closed());
        pth->start_new_path({5, 5, 0});
        pth->start_new_path({6, 6, 0});  // pads the dangling point to a null curve
        CHECK(pth->points.size() == 3 * 4 + 4 + 1);
        bool threw = false;
        try { VMobject::make()->add_line_to_checked({1, 0, 0}); } catch (std::exception&) { threw = true; }
        CHECK(threw);

        Project pz;  // constructor z_index=, set_z_index on the whole family, arrange(aligned_edge=), generate_target alias
        std::string code = "from manim import *\n\nclass Z(Scene):\n    def construct(self):\n"
                           "        a = Square(z_index=2)\n        g = VGroup(Square(), Circle()).set_z_index(3)\n"
                           "        h = VGroup(Square(), Circle(radius=0.5)).arrange(DOWN, aligned_edge=LEFT)\n"
                           "        d = Dot()\n        tg = d.generate_target()\n        tg.shift(2 * UP)\n"
                           "        self.add(a, g, h, d)\n        self.play(MoveToTarget(d))\n";
        CHECK(Project::from_python(code, pz));
        EvalInfo zi;
        evaluate(pz, 0.0, &zi);
        CHECK(zi.objects.count("a") && zi.objects["a"]->z_index == 2);
        CHECK(zi.objects.count("g") && zi.objects["g"]->submobjects[0]->z_index == 3 && zi.objects["g"]->submobjects[1]->z_index == 3);
        CHECK(zi.objects.count("h") && near(zi.objects["h"]->submobjects[0]->get_critical_point(LEFT).x, zi.objects["h"]->submobjects[1]->get_critical_point(LEFT).x));
        CHECK(zi.objects.count("d") && near(zi.objects["d"]->get_center().y, 0));  // the shift shapes the target only
        EvalInfo ze;
        evaluate(pz, 1.5, &ze);
        CHECK(ze.objects.count("d") && near(ze.objects["d"]->get_center().y, 2));

        Project pc;  // config.background_color / frame_width / frame_height / background_opacity
        std::string cfg = "from manim import *\n\nconfig.background_color = WHITE\nconfig.pixel_width = 1080\nconfig.pixel_height = 1920\n"
                          "config.frame_height = 16\nconfig.frame_width = 9\nconfig.background_opacity = 0.5\n\nclass V(Scene):\n"
                          "    def construct(self):\n        self.add(Square())\n        self.wait(1)\n";
        CHECK(Project::from_python(cfg, pc));
        CHECK(near(pc.frame_width, 9) && near(pc.frame_height, 16) && near(pc.background_opacity, 0.5));
        auto cam = pc.camera(0, 0);
        CHECK(near(cam.frame_width(), 9, 1e-6) && near(cam.frame_height, 16, 1e-6) && near(cam.background.r, 1) && near(cam.background.a, 0.5));
        Project pp;  // a portrait size without frame settings keeps Manim's 14.22 wide config frame
        CHECK(Project::from_python("from manim import *\nconfig.pixel_width = 1080\nconfig.pixel_height = 1920\nclass V(Scene):\n    def construct(self):\n        self.add(Square())\n        self.wait(1)\n", pp));
        CHECK(near(pp.camera(0, 0).frame_width(), 8.0 * 16 / 9, 1e-6) && near(pp.camera(0, 0).frame_height, 8.0 * 16 / 9 * 1920 / 1080, 1e-6));
        Project pj = Project::from_json(pc.to_json());
        CHECK(near(pj.frame_width, 9) && near(pj.background_opacity, 0.5));
    }

    {   // arrows and tips (arc.py TipableVMobject, line.py Arrow)
        auto tip_len = [](const VMobject& a) { for (auto& sm : a.submobjects) if (is_arrow_tip(*sm)) return sm->width(); return -1.0; };
        auto a1 = Arrow(LEFT, RIGHT, 0);
        CHECK(near(tip_len(*a1), 0.35, 1e-6));
        put_start_and_end_on(*a1, LEFT * 4, RIGHT * 4);  // Arrow.scale keeps the tip size
        CHECK(near(tip_len(*a1), 0.35, 1e-6));
        Vec3 s1, e1;
        line_ends(*a1, s1, e1);
        CHECK(near(s1.x, -4, 1e-6) && near(e1.x, 4, 1e-6));
        CHECK(near(a1->stroke_width, 6, 1e-6));
        auto a2 = Arrow(LEFT, RIGHT, 0);
        arrow_scale(*a2, 3);
        CHECK(near(tip_len(*a2), 0.35, 1e-6));
        auto a3 = Arrow(LEFT, RIGHT, 0);
        arrow_scale(*a3, 3, nullptr, ORIGIN, true);  // scale_tips=True
        CHECK(near(tip_len(*a3), 1.05, 1e-6));
        auto a4 = Arrow(ORIGIN, RIGHT * 0.3);  // shorter than 2 * buff: no buff
        Vec3 s4, e4;
        line_ends(*a4, s4, e4);
        CHECK(near(s4.x, 0, 1e-6) && near(e4.x, 0.3, 1e-6));
        auto da = DoubleArrow(LEFT * 2, RIGHT * 2, 0);
        CHECK(near(da->stroke_width, 6, 1e-6) && da->submobjects.size() == 2);
        auto da2 = DoubleArrow(LEFT * 0.5, RIGHT * 0.5, 0);  // min(6, 5 * (length - 2 * tip))
        CHECK(near(da2->stroke_width, 5 * (1 - 2 * 0.25), 1e-6));
        auto pa = Arrow(LEFT, RIGHT, 0, 6, 0.25, 5, 0.35, false, "", "", PI / 2);  // path_arc is not drawn straight
        CHECK(pa->num_curves() > 1);
        Vec3 sp, ep;
        line_ends(*pa, sp, ep);
        CHECK(near(sp.x, -1, 1e-6) && near(ep.x, 1, 1e-6) && near(ep.y, 0, 1e-6));
        auto dl = DashedLine(LEFT * 2, RIGHT * 2, 0.05, 0.5, 1);  // buff
        Vec3 sd, ed;
        line_ends(*dl, sd, ed);
        CHECK(near(sd.x, -1, 1e-6) && near(ed.x, 1, 0.06));
        auto ca = CurvedArrow(LEFT * 2, RIGHT * 2, TAU / 4, false, 0.8);
        CHECK(near(tip_len(*ca), 0.8, 0.05));

        std::string code = "from manim import *\n\nclass A(Scene):\n    def construct(self):\n"
                           "        a = Arrow(LEFT * 2, RIGHT * 2, buff=0)\n        d1 = Dot(a.get_end())\n"
                           "        dl = DashedLine(LEFT * 2, RIGHT * 2).shift(DOWN)\n        d2 = Dot(dl.get_start())\n"
                           "        sq = Square(side_length=1).shift(LEFT * 3)\n        ci = Circle(radius=0.5).shift(RIGHT * 3)\n"
                           "        ar = Arrow(sq, ci)\n        big = Square(side_length=2)\n"
                           "        c1 = Circle().surround(big, buffer_factor=2.0)\n"
                           "        cube = Cube(color=RED)\n        l3 = Line3D(start=[0, -2, 0], end=[0, 2, 1])\n"
                           "        e3 = Dot3D(point=l3.get_end())\n        co = Cone(base_radius=1, height=2, direction=[1, 0, 0])\n"
                           "        dc = Dot3D(point=co.get_end())\n"
                           "        ts = Arrow(LEFT, RIGHT, tip_style={'fill_opacity': 0, 'stroke_width': 3})\n"
                           "        self.add(a, d1, dl, d2, sq, ci, ar, big, c1, cube, l3, e3, co, dc, ts)\n";
        Project pr;
        std::vector<std::string> notes;
        CHECK(Project::from_python(code, pr, &notes));
        CHECK(notes.empty());
        EvalInfo ri;
        evaluate(pr, 0.0, &ri);
        CHECK(ri.warnings.empty());
        if (ri.objects.count("d1")) CHECK(near(ri.objects["d1"]->get_center().x, 2, 1e-6));
        if (ri.objects.count("d2")) CHECK(near(ri.objects["d2"]->get_center().x, -2, 1e-6) && near(ri.objects["d2"]->get_center().y, -1, 1e-6));
        if (ri.objects.count("ar")) {
            Vec3 as, ae;
            line_ends(*ri.objects["ar"], as, ae);
            CHECK(as.x > -2.6 && as.x < -2.0 && ae.x < 2.6 && ae.x > 2.0);  // from the square to the circle, minus buff
        } else CHECK(false);
        if (ri.objects.count("c1")) CHECK(near(ri.objects["c1"]->width(), std::sqrt(8.0) * 2, 0.02));
        if (ri.objects.count("cube")) {
            auto face = ri.objects["cube"]->submobjects[0];
            CHECK(near(face->fill_color.b, parse_color("BLUE").b, 1e-6) && near(face->stroke_color.r, parse_color("RED").r, 1e-6));
        }
        if (ri.objects.count("dc")) CHECK(ri.objects["dc"]->get_center().norm() > 0.5);  // Cone.get_end: not the origin
        if (ri.objects.count("ts")) {
            CHECK(near(ri.objects["ts"]->submobjects[0]->fill_opacity, 0, 1e-9) && near(ri.objects["ts"]->submobjects[0]->stroke_width, 3, 1e-9));
        } else CHECK(false);
        if (ri.objects.count("e3")) CHECK(near(ri.objects["e3"]->get_center().y, 2, 1e-6) && near(ri.objects["e3"]->get_center().z, 1, 1e-6));
    }

    // shapes and colours: colour expressions, RegularPolygon / Triangle radius and start_angle, sheen, Label with a mobject,
    // banner.create(), boolean operations on shared edges
    {
        std::string code = "from manim import *\n\nclass A(Scene):\n    def construct(self):\n"
                           "        a = Square(color=\"red\")\n        b = Circle(color=BLUE_E.darker(0.3))\n"
                           "        c = Dot(color=ManimColor(\"#336699\"))\n        d = Dot(color=(1.0, 0.5, 0.0))\n"
                           "        e = Dot(color=0xFF8800)\n        f = Dot(color=average_color(RED, BLUE))\n"
                           "        g = Dot(color=BLUE.interpolate(RED, 0.5))\n        h = Dot(color=\"#F00A\")\n"
                           "        p = RegularPolygon(n=6, radius=2, start_angle=30 * DEGREES)\n        t = Triangle(radius=0.5, start_angle=0)\n"
                           "        q = Square().set_sheen(0.3, UL).set_shade_in_3d(True)\n"
                           "        lb = Label(label=Text(\"Hi\"), box_config={\"color\": BLUE, \"fill_opacity\": 0.75}, frame_config={\"buff\": 0.2})\n"
                           "        s1 = Square(side_length=2)\n        s2 = Square(side_length=2).shift(RIGHT)\n"
                           "        u = Union(s1, s2)\n        i = Intersection(s1, s1.copy())\n        ex = Exclusion(s1, s1.copy())\n"
                           "        df = Difference(s1, s2)\n        banner = ManimBanner()\n"
                           "        self.add(a, b, c, d, e, f, g, h, p, t, q, lb, u, i, ex, df, banner)\n"
                           "        self.play(banner.create())\n        self.play(a.animate.set_color(\"blue\"))\n";
        Project pr;
        std::vector<std::string> notes;
        CHECK(Project::from_python(code, pr, &notes));
        CHECK(notes.empty());
        auto param = [&](const char* id, const char* key) {
            for (auto& o : pr.objects) if (o.id == id && o.params.contains(key)) return o.params[key];
            return json();
        };
        CHECK(param("a", "color") == "#FC6255");  // "red" is RED
        CHECK(param("b", "color").is_string() && param("b", "color") != "#236B8E");  // BLUE_E.darker(0.3)
        CHECK(param("c", "color") == "#336699");
        CHECK(param("d", "color") == "#FFFF80000000");   // floats are 0..1 (16 bits a channel, what Cairo takes)
        CHECK(param("e", "color") == "#FF8800");
        CHECK(param("f", "color") == "#AA9399");
        CHECK(param("g", "color").is_string());
        CHECK(param("h", "color") == "#F00A");
        CHECK(pr.steps.size() == 2 && pr.steps[0].kind == StepKind::Play && pr.steps[1].kind == StepKind::Play);
        CHECK(near(Color::from_hex("#F00A").a, 170 / 255.0) && near(Color::from_hex("#F00A").r, 1.0));
        EvalInfo ri;
        evaluate(pr, 0.0, &ri);
        CHECK(ri.warnings.empty());
        if (ri.objects.count("p")) CHECK(near(ri.objects["p"]->width(), 4 * std::cos(30 * DEGREES), 0.01));  // radius 2, start_angle 30 degrees
        else CHECK(false);
        if (ri.objects.count("t")) CHECK(near(ri.objects["t"]->get_critical_point(RIGHT).x, 0.5, 1e-6));  // start_angle 0: a vertex on the right
        else CHECK(false);
        if (ri.objects.count("q")) CHECK(ri.objects["q"]->shade_in_3d && near(ri.objects["q"]->sheen_factor, 0.3));
        else CHECK(false);
        if (ri.objects.count("lb")) {
            CHECK(ri.objects["lb"]->submobjects.size() == 3);
            if (ri.objects["lb"]->submobjects.size() == 3) {
                CHECK(near(ri.objects["lb"]->submobjects[0]->fill_opacity, 0.75, 1e-9));  // box_config
                CHECK(near(ri.objects["lb"]->submobjects[0]->fill_color.b, parse_color("BLUE").b, 1e-6));
                CHECK(near(ri.objects["lb"]->submobjects[2]->width(), ri.objects["lb"]->submobjects[1]->width() + 0.4, 1e-3));  // frame buff
            }
        } else CHECK(false);
        if (ri.objects.count("u")) CHECK(near(ri.objects["u"]->width(), 3.0, 1e-3) && near(ri.objects["u"]->height(), 2.0, 1e-3) && ri.objects["u"]->num_curves() >= 4);
        else CHECK(false);
        if (ri.objects.count("i")) CHECK(near(ri.objects["i"]->width(), 2.0, 1e-3) && ri.objects["i"]->num_curves() == 4);  // the square itself
        else CHECK(false);
        if (ri.objects.count("ex")) CHECK(!ri.objects["ex"]->has_points());  // Exclusion of a shape with itself is empty
        else CHECK(false);
        if (ri.objects.count("df")) CHECK(near(ri.objects["df"]->width(), 1.0, 1e-3));  // the left half
        else CHECK(false);
        Scene during = evaluate(pr, 0.5, &ri);  // banner.create() runs for 2 s
        CHECK(near(ri.total, 3.0, 1e-6));
        std::string py = pr.to_python();
        CHECK(py.find("Label(Text1") != std::string::npos || py.find("Label(text") != std::string::npos);
    }

    // coordinates: graphs follow their axes, NumberLine keywords, NumberPlane centring and styles, ComplexPlane, labels
    {
        auto run = [](const char* body, Project& pr, EvalInfo& info, double t) {
            std::string code = std::string("from manim import *\nclass G(Scene):\n    def construct(self):\n") + body;
            std::vector<std::string> kept;
            bool ok = Project::from_python(code, pr, &kept);
            if (ok) evaluate(pr, t, &info);
            return ok && kept.empty();
        };
        {   // a graph asks the axes as they are now (Manim's graph.function closes over the axes)
            Project pr; EvalInfo info;
            CHECK(run("        ax = Axes(x_range=[-3, 3], y_range=[-2, 4], x_length=6, y_length=4)\n"
                      "        graph = ax.plot(lambda x: x**2, x_range=[-2, 2])\n"
                      "        self.add(ax, graph)\n"
                      "        self.play(ax.animate.shift(RIGHT * 2))\n"
                      "        dot = Dot(ax.i2gp(1, graph), color=RED)\n"
                      "        pc = ax.plot_parametric_curve(lambda t: np.array([np.cos(t) + 1, np.sin(t) + 1, 0]), t_range=[0, 2 * PI])\n"
                      "        d2 = Dot(ax.i2gp(PI / 2, pc))\n"
                      "        self.add(dot, pc, d2)\n", pr, info, 2.0));
            CHECK(info.warnings.empty());
            if (info.objects.count("dot")) {
                Vec3 want = coords_to_point(*info.objects["ax"], 1, 1);
                CHECK(near(info.objects["dot"]->get_center().x, want.x, 1e-6) && near(info.objects["dot"]->get_center().y, want.y, 1e-6) && want.x > 2.5);
            } else CHECK(false);
            if (info.objects.count("d2")) {  // closed curves: i2gp(t) is the point at the parameter t
                Vec3 want = coords_to_point(*info.objects["ax"], 1, 2);
                CHECK(near(info.objects["d2"]->get_center().x, want.x, 1e-6) && near(info.objects["d2"]->get_center().y, want.y, 1e-6));
            } else CHECK(false);
        }
        {   // c2p with one coordinate stays on the x axis; the Riemann rectangles use numpy's arange length
            Project pr; EvalInfo info;
            CHECK(run("        ax = Axes(x_range=[0, 5], y_range=[1, 5], x_length=6, y_length=4)\n"
                      "        g = ax.plot(lambda x: 2 + 0.3 * x)\n"
                      "        area = ax.get_area(g, x_range=[1, 4])\n"
                      "        rects = ax.get_riemann_rectangles(g, x_range=[1, 1.3], dx=0.1)\n"
                      "        self.add(ax, g, area, rects)\n", pr, info, 0));
            if (info.objects.count("area")) {
                Vec3 base = coords_to_point(*info.objects["ax"], 1);
                CHECK(near(info.objects["area"]->points[0].y, number_to_point(*axis_of(*info.objects["ax"], 0), 1).y, 1e-9) && near(base.y, info.objects["area"]->points[0].y, 1e-9));
            } else CHECK(false);
            if (info.objects.count("rects")) CHECK(info.objects["rects"]->submobjects.size() == 4);
            else CHECK(false);
        }
        {   // NumberLine: default range, keywords, colour on ticks and tip, parts, methods
            Project pr; EvalInfo info;
            CHECK(run("        a = NumberLine()\n"
                      "        b = NumberLine(x_range=[-10, 10, 2], unit_size=0.5, numbers_with_elongated_ticks=[-2, 4], include_numbers=True, color=RED, stroke_width=6, tick_size=0.2)\n"
                      "        c = NumberLine(x_range=[-4, 4, 1], length=8, include_tip=True, color=GREEN)\n"
                      "        d = NumberLine(x_range=[0, 5, 1], length=5)\n"
                      "        d.add_numbers(font_size=24)\n"
                      "        e = UnitInterval(include_numbers=True, length=6)\n"
                      "        sq = Square(side_length=d.get_unit_size())\n"
                      "        self.add(a, b, c, d, e, sq)\n", pr, info, 0));
            CHECK(info.warnings.empty());
            auto& o = info.objects;
            if (o.count("a")) CHECK(near(o["a"]->attrs["x_min"], -7) && near(o["a"]->attrs["x_max"], 7) && near(o["a"]->width(), 14, 1e-6));
            else CHECK(false);
            if (o.count("b")) {
                CHECK(near(o["b"]->width(), 10 + 0, 0.6));  // 20 numbers * 0.5 unit_size
                auto& ticks = o["b"]->submobjects[0];
                CHECK(ticks->submobjects[0]->stroke_color == parse_color("RED") && near(ticks->submobjects[0]->stroke_width, 6));
                CHECK(near(ticks->submobjects[0]->height(), 0.4, 1e-9) && near(ticks->submobjects[4]->height(), 0.8, 1e-9));  // tick_size 0.2, -2 is elongated
            } else CHECK(false);
            if (o.count("c")) {
                CHECK(is_arrow_tip(*o["c"]->submobjects[0]) && o["c"]->submobjects[1]->attrs.count("is_ticks"));  // [tip, ticks]
                CHECK(o["c"]->submobjects[0]->fill_color == parse_color("GREEN") && near(o["c"]->submobjects[0]->stroke_width, 2));
                CHECK(o["c"]->submobjects[1]->submobjects[0]->stroke_color == parse_color("GREEN"));
            } else CHECK(false);
            if (o.count("d")) {
                bool numbers = false;
                for (auto& sm : o["d"]->submobjects) numbers |= sm->attrs.count("is_numbers") > 0 && sm->submobjects.size() == 6;
                CHECK(numbers);
            } else CHECK(false);
            if (o.count("e")) CHECK(near(o["e"]->attrs["x_max"], 1) && near(o["e"]->attrs["nl_unit"], 6) && o["e"]->type_name == "UnitInterval");
            else CHECK(false);
            if (o.count("sq")) CHECK(near(o["sq"]->width(), 1, 1e-6));
            else CHECK(false);
        }
        {   // scale.py: LogBase / LinearBase on NumberLine and Axes, custom labels, plot, rotation= keeps the numbers upright, `@`
            Project pr; EvalInfo info;
            CHECK(run("        nl = NumberLine(x_range=[0, 3, 1], length=6, scaling=LogBase(), include_numbers=True)\n"
                      "        lin = NumberLine(x_range=[0, 5, 1], length=5, scaling=LinearBase(2))\n"
                      "        up = NumberLine(x_range=[-3, 4, 1], length=6, include_numbers=True, rotation=PI / 2)\n"
                      "        flat = NumberLine(x_range=[-3, 4, 1], length=6, include_numbers=True)\n"
                      "        ax = Axes(x_range=[0, 3, 1], y_range=[0, 3, 1], x_length=6, y_length=3, x_axis_config={'scaling': LogBase(2)})\n"
                      "        ax.add_coordinates()\n"
                      "        g = ax.plot(lambda x: x, color=RED)\n"
                      "        pf = ParametricFunction(lambda x: np.array([x, 0, 0]), t_range=[0, 3, 1], scaling=LogBase(base=2))\n"
                      "        d = Dot(ax @ (4, 1))\n"
                      "        e = Dot(nl @ 100)\n"
                      "        self.add(nl, lin, up, flat, ax, g, d, e, pf)\n", pr, info, 0));
            CHECK(info.warnings.empty());
            auto& o = info.objects;
            if (o.count("nl")) {
                auto& n = *o["nl"];
                CHECK(near(n.attrs["nl_scale_base"], 10));
                CHECK(near(number_to_point(n, 100).x - number_to_point(n, 1).x, 4, 1e-9));  // 10 ** 0 .. 10 ** 3 over 6 units
                CHECK(near(point_to_number(n, number_to_point(n, 30)), 30, 1e-9));
                bool labels = false, numbers = false;
                for (auto& sm : n.submobjects) { labels |= sm->attrs.count("is_labels") > 0 && sm->submobjects.size() == 4; numbers |= sm->attrs.count("is_numbers") > 0; }
                CHECK(labels && !numbers);  // custom_labels: 10^0 ... 10^3
                bool threw = false;
                try { number_to_point(n, 0); } catch (std::exception&) { threw = true; }
                CHECK(threw);  // log(0) is undefined
                if (o.count("e")) CHECK(near(o["e"]->get_center().x, number_to_point(n, 100).x, 1e-9));
                else CHECK(false);
            } else CHECK(false);
            if (o.count("pf")) CHECK(near(o["pf"]->points.back().x, 8, 1e-9) && near(o["pf"]->points.front().x, 1, 1e-9));  // 2 ** t
            else CHECK(false);
            if (o.count("lin")) CHECK(near(number_to_point(*o["lin"], 10).x - o["lin"]->get_critical_point(RIGHT).x, 0, 1e-6));  // function(x) = 2 x
            else CHECK(false);
            if (o.count("up") && o.count("flat")) {
                CHECK(near(o["up"]->get_critical_point(UP).y - o["up"]->get_critical_point(DOWN).y, 6, 0.8));  // the line is vertical
                MobPtr nu, nf;
                for (auto& sm : o["up"]->submobjects) if (sm->attrs.count("is_numbers")) nu = sm;
                for (auto& sm : o["flat"]->submobjects) if (sm->attrs.count("is_numbers")) nf = sm;
                // rotate() comes before add_numbers: the digits are not turned
                CHECK(nu && nf && near(nu->submobjects[2]->width(), nf->submobjects[2]->width(), 1e-6) && near(nu->submobjects[2]->height(), nf->submobjects[2]->height(), 1e-6));
            } else CHECK(false);
            if (o.count("ax")) {
                auto& a = *o["ax"];
                CHECK(near(coords_to_point(a, 2, 1).x - coords_to_point(a, 1, 1).x, coords_to_point(a, 4, 1).x - coords_to_point(a, 2, 1).x, 1e-9));
                if (o.count("d")) CHECK(near((o["d"]->get_center() - coords_to_point(a, 4, 1)).norm(), 0, 1e-9));
                else CHECK(false);
                if (o.count("g")) {  // the graph of y = x on a log x axis: the sample times go through scaling.function
                    auto& g = *o["g"];
                    CHECK(near((g.points.back() - coords_to_point(a, 8, 8)).norm(), 0, 1e-6));
                } else CHECK(false);
            } else CHECK(false);
        }
        {   // Axes: any NumberLine keyword in axis_config (no warning, the axes stay), dict(...) form
            Project pr; EvalInfo info;
            CHECK(run("        ax = Axes(axis_config={'include_ticks': False, 'tip_shape': StealthTip}, y_axis_config=dict(include_numbers=True, font_size=20))\n"
                      "        ax2 = Axes(axis_config={'font_size': 16})\n"
                      "        ax2.add_coordinates()\n"
                      "        self.add(ax, ax2)\n", pr, info, 0));
            CHECK(info.warnings.empty());
            if (info.objects.count("ax") && axis_of(*info.objects["ax"], 1)) {
                auto* y = axis_of(*info.objects["ax"], 1);
                bool ticks = false, numbers = false;
                for (auto& sm : y->submobjects) { ticks |= sm->attrs.count("is_ticks") > 0; numbers |= sm->attrs.count("is_numbers") > 0; }
                CHECK(!ticks && numbers && y->submobjects[0]->type_name == "StealthTip");
            } else CHECK(false);
            if (info.objects.count("ax2")) {  // add_coordinates uses the font size of the axis_config
                auto* x = axis_of(*info.objects["ax2"], 0);
                MobPtr nums;
                for (auto& sm : x->submobjects) if (sm->attrs.count("is_numbers")) nums = sm;
                CHECK(nums && !nums->submobjects.empty() && near(nums->submobjects[0]->attrs["font_size"], 16));
            } else CHECK(false);
        }
        {   // NumberPlane: centred on the middle of the ranges, [faded, background, x, y], styles, ComplexPlane
            Project pr; EvalInfo info;
            CHECK(run("        plane = NumberPlane(x_range=[0, 10, 1], y_range=[0, 6, 1], background_line_style={'stroke_color': TEAL, 'stroke_width': 4, 'stroke_opacity': 0.6}, faded_line_ratio=2)\n"
                      "        cp = ComplexPlane()\n"
                      "        cp.add_coordinates()\n"
                      "        z = Dot(cp.n2p(2 + 1j))\n"
                      "        z2 = Dot(cp.n2p(complex(1, 3)))\n"
                      "        ax = Axes()\n"
                      "        labels = ax.get_axis_labels(Tex('time'), MathTex('f(t)').scale(0.7))\n"
                      "        self.add(plane, cp, z, z2, ax, labels)\n", pr, info, 0));
            CHECK(info.warnings.empty());
            auto& o = info.objects;
            if (o.count("plane")) {
                auto& pl = o["plane"];
                CHECK(near(coords_to_point(*pl, 5, 3).x, 0, 1e-9) && near(coords_to_point(*pl, 5, 3).y, 0, 1e-9));
                CHECK(pl->submobjects.size() == 4 && pl->submobjects[1]->attrs.count("is_background_lines"));
                auto& bg = pl->submobjects[1];
                CHECK(bg->submobjects.size() + pl->submobjects[0]->submobjects.size() == 32);  // faded_line_ratio=2: lines every 0.5
                CHECK(!pl->submobjects[0]->submobjects.empty() && near(pl->submobjects[0]->submobjects[0]->stroke_width, 2) && near(pl->submobjects[0]->submobjects[0]->stroke_opacity, 0.3));
                CHECK(!bg->submobjects.empty() && near(bg->submobjects[0]->stroke_width, 4) && bg->submobjects[0]->stroke_color == parse_color("TEAL"));
            } else CHECK(false);
            if (o.count("z") && o.count("cp")) {
                Vec3 want = coords_to_point(*o["cp"], 2, 1);
                CHECK(near(o["z"]->get_center().x, want.x, 1e-6) && near(o["z"]->get_center().y, want.y, 1e-6));
                Vec3 w2 = coords_to_point(*o["cp"], 1, 3);
                CHECK(near(o["z2"]->get_center().x, w2.x, 1e-6) && near(o["z2"]->get_center().y, w2.y, 1e-6));
                // ComplexPlane.add_coordinates() adds ONE group to the plane (x numbers, then the imaginary ones with the unit i);
                // the axes get nothing (Manim 0.22.1: 5 submobjects, 14 + 8 numbers)
                auto& cps = o["cp"]->submobjects;
                CHECK(cps.size() == 5 && cps[4]->submobjects.size() == 22 && cps[2]->submobjects.empty() && cps[3]->submobjects.empty());
                CHECK(cps.size() == 5 && cps[4]->submobjects.size() == 22 && cps[4]->submobjects[13]->attr_text.empty() && cps[4]->submobjects[14]->attr_text == "i");
            } else CHECK(false);
            CHECK(o.count("labels") && o["labels"]->submobjects.size() == 2);
        }
    }

    // Table and Matrix accessors, Table.get_cell / scale / create, entries (matrix-table audit); SVG arcs, <style>, colours (brace-svg audit)
    {
        EntryConfig ec;
        auto cell = [&](const char* t) { return make_entry("Text", t, ec); };
        auto tb = Table({{cell("a"), cell("b")}, {cell("c"), cell("d")}}, {cell("r1"), cell("r2")}, {cell("c1"), cell("c2")});
        CHECK(is_matrix_or_table(*tb));
        auto rows = matrix_table_part(tb, "get_rows"), cols = matrix_table_part(tb, "get_columns");
        CHECK(rows && cols && rows->submobjects.size() == 3 && cols->submobjects.size() == 3 && rows->submobjects[1]->submobjects.size() == 3);
        auto hl = matrix_table_part(tb, "get_horizontal_lines"), vl = matrix_table_part(tb, "get_vertical_lines");
        CHECK(hl && vl && hl->submobjects.size() == 2 && vl->submobjects.size() == 2);  // inner lines: rows - 1, columns - 1
        auto entries = matrix_table_part(tb, "get_entries");
        CHECK(entries && entries->submobjects.size() == 8);  // 9 cells less the empty corner
        CHECK(matrix_table_part(tb, "get_entries", {2, 2}) == entries->submobjects[3]);  // Manim's index for labels without a top-left entry
        auto plain = matrix_table_part(tb, "get_entries_without_labels", {2, 1});
        CHECK(plain && plain == entries->submobjects[6]);
        CHECK(matrix_table_part(tb, "get_labels")->submobjects.size() == 4 && matrix_table_part(tb, "get_row_labels")->submobjects.size() == 2);
        MobPtr c22 = table_cell(tb, {2, 2});
        double hb = tb->attrs["h_buff"];
        CHECK(near(c22->width(), cols->submobjects[1]->width() + hb, 1e-6));
        tb->scale(0.5);
        CHECK(near(tb->attrs["h_buff"], hb * 0.5, 1e-9));  // Table.scale scales the buffs
        CHECK(near(table_cell(tb, {2, 2})->width(), c22->width() * 0.5, 1e-6));
        bool threw = false;
        try { table_cell(tb, {9, 9}); } catch (std::exception&) { threw = true; }
        CHECK(threw);
        // escape sequences and np.array in the entries, element_to_mobject_config, expressions as numbers
        const char* mt =
            "from manim import *\n"
            "class T(Scene):\n"
            "    def construct(self):\n"
            "        t = Table([[\"x\", \"two\\nlines\"]], element_to_mobject_config={\"font_size\": 24})\n"
            "        d = DecimalTable([[PI, np.sqrt(4)]], element_to_mobject_config={\"num_decimal_places\": 3})\n"
            "        t.get_horizontal_lines()\n"
            "        t.get_columns()[1].set_color(RED)\n"
            "        t.add_highlighted_cell((1, 2), color=GREEN)\n"
            "        cell = t.get_cell((1, 1), color=BLUE)\n"
            "        self.add(t, d, cell)\n"
            "        self.play(t.create())\n";
        Project tp;
        CHECK(Project::from_python(mt, tp));
        EvalInfo ti;
        evaluate(tp, 1e18, &ti);
        auto t = ti.objects.find("t");
        if (t != ti.objects.end()) {
            auto ent = matrix_table_part(t->second, "get_entries");
            CHECK(ent && ent->submobjects.size() == 2 && ent->submobjects[1]->submobjects.size() == 2);  // Paragraph: the "\n" made two lines
            auto col1 = matrix_table_part(t->second, "get_columns")->submobjects[1];
            CHECK(!col1->submobjects.empty() && near(col1->family_with_points()[0]->stroke_color.g, parse_color("RED").g, 1e-6));
            CHECK(t->second->submobjects.size() >= 3 && t->second->submobjects[0]->type_name == "BackgroundRectangle");  // add_highlighted_cell: add_to_back
        } else CHECK(false);
        auto cl = ti.objects.find("cell");
        CHECK(cl != ti.objects.end() && cl->second->type_name == "Polygon" && near(cl->second->stroke_color.b, parse_color("BLUE").b, 1e-6));
        auto d = ti.objects.find("d");
        if (d != ti.objects.end()) {
            auto de = matrix_table_part(d->second, "get_entries");
            CHECK(de && de->submobjects.size() == 2 && de->submobjects[0]->attrs.count("number") && near(de->submobjects[0]->attrs["number"], PI, 1e-9));
            CHECK(de && near(de->submobjects[1]->attrs["number"], 2.0, 1e-9));
        } else CHECK(false);
        bool has_create = false;
        for (auto& st : tp.steps) for (auto& an : st.anims) has_create |= an.type == "create";
        CHECK(has_create);

        {   // callable element_to_mobject, Table line_config / arrange_in_grid_config / background rectangles, BraceLabel, SVGMobject(height=None)
            const char* src =
                "from manim import *\n"
                "class T(Scene):\n"
                "    def construct(self):\n"
                "        t = Table([[\"a\", \"bbbbbb\"], [\"cccc\", \"d\"]], element_to_mobject=lambda s: Text(s, font_size=24, color=RED),\n"
                "                  line_config={\"stroke_width\": 1}, arrange_in_grid_config={\"cell_alignment\": RIGHT},\n"
                "                  include_background_rectangle=True, add_background_rectangles_to_entries=True)\n"
                "        u = Table([[\"a\", \"bbbbbb\"], [\"cccc\", \"d\"]], element_to_mobject=Text)\n"
                "        m = Table([[\"a\", \"b\"]], element_to_mobject=lambda s: Foo(s))\n"
                "        self.add(t, u, m)\n";
            Project cp;
            CHECK(Project::from_python(src, cp));
            EvalInfo ci;
            evaluate(cp, 0, &ci);
            auto tt = ci.objects["t"], uu = ci.objects["u"];
            if (tt && uu) {
                CHECK(tt->submobjects[0]->type_name == "BackgroundRectangle");  // include_background_rectangle: add_to_back
                auto te = matrix_table_part(tt, "get_entries"), ue = matrix_table_part(uu, "get_entries");
                CHECK(te && te->submobjects.size() == 4 && te->submobjects[0]->submobjects[0]->type_name == "BackgroundRectangle");
                auto tl = matrix_table_part(tt, "get_horizontal_lines");
                CHECK(tl && !tl->submobjects.empty() && near(tl->submobjects[0]->stroke_width, 1.0, 1e-9));  // line_config
                auto ul = matrix_table_part(uu, "get_horizontal_lines");
                CHECK(ul && near(ul->submobjects[0]->stroke_width, 4.0, 1e-9));
                // cell_alignment=RIGHT: the entries touch the right side of their (column wide) cell; centred in the default table
                double cell_right = matrix_table_part(tt, "get_columns")->submobjects[0]->get_critical_point(RIGHT).x;
                double a_right = te->submobjects[0]->get_critical_point(RIGHT).x, a_c = ue->submobjects[0]->get_critical_point(RIGHT).x;
                CHECK(near(a_right, cell_right, 1e-6));
                CHECK(a_c < matrix_table_part(uu, "get_columns")->submobjects[0]->get_critical_point(RIGHT).x - 1e-3);
                // the lambda gave Text entries (no LaTeX) with font_size 24 and RED
                auto first = te->submobjects[0]->family_with_points();
                CHECK(!first.empty() && near(first.back()->fill_color.r, parse_color("RED").r, 1e-6) && te->submobjects[0]->type_name == "Text");
            } else CHECK(false);
            bool warned = false;
            for (auto& w : ci.warnings) warned |= w.find("element_to_mobject") != std::string::npos;
            CHECK(warned);  // Foo is not a known constructor
            Project rp;
            CHECK(Project::from_python("from manim import *\nclass T(Scene):\n    def construct(self):\n"
                                       "        s = SVGMobject(\"a.svg\", height=None)\n        self.add(s)\n", rp));
            CHECK(!rp.objects.empty() && rp.objects[0].params["height"].is_number() && rp.objects[0].params["height"].get<double>() == 0);
            CHECK(rp.to_python().find("height=None") != std::string::npos);
        }

        // NumPy values as entries: x_vals variables, np.exp(x_vals), M * 2 (matrix-svg audit)
        const char* npy =
            "from manim import *\n"
            "import numpy as np\n"
            "class T(Scene):\n"
            "    def construct(self):\n"
            "        x_vals = np.array([1, 2, 3])\n"
            "        M = np.array([[1.5, 2], [3, 4]])\n"
            "        a = DecimalTable([x_vals, np.exp(x_vals)])\n"
            "        b = DecimalMatrix(M * 2)\n"
            "        c = Matrix([[np.sqrt(2), 1/3]])\n"
            "        self.add(a, b, c)\n";
        Project np_p;
        CHECK(Project::from_python(npy, np_p));
        EvalInfo np_i;
        evaluate(np_p, 0, &np_i);
        auto na = np_i.objects.find("a"), nb = np_i.objects.find("b"), nc = np_i.objects.find("c");
        if (na != np_i.objects.end() && nb != np_i.objects.end() && nc != np_i.objects.end()) {
            auto ae = matrix_table_part(na->second, "get_entries");
            CHECK(ae && ae->submobjects.size() == 6 && near(ae->submobjects[3]->attrs["number"], std::exp(1.0), 1e-9) &&
                  near(ae->submobjects[5]->attrs["number"], std::exp(3.0), 1e-9));
            auto be = matrix_table_part(nb->second, "get_entries");
            CHECK(be && be->submobjects.size() == 4 && near(be->submobjects[0]->attrs["number"], 3.0, 1e-9) && near(be->submobjects[3]->attrs["number"], 8.0, 1e-9));
            auto ce = matrix_table_part(nc->second, "get_entries");
            CHECK(ce && ce->submobjects.size() == 2);
        } else CHECK(false);

        // SVG: path arcs, <style> rules, CSS colours, display:none, stroke width scaled by the transform
        auto arc = svg_path_points("M0 0 A1 1 0 0 1 1 1 L2 1");
        CHECK(arc.size() == 16 && near(arc[11].x, 1) && near(arc[11].y, 1, 1e-9) && near(arc[15].x, 2));  // 3 quadratics for a quarter circle, then the line
        CHECK(parse_svg("<svg><rect width='0' height='5'/><rect width='5' height='0'/><circle r='0'/><ellipse rx='0' ry='2'/></svg>").empty());
        {   // ArcBrace uses the constructor's start_angle / angle / radius, not the rotated points
            auto a = Arc(2, 0, PI / 2), b = Arc(2, 0, PI / 2);
            b->rotate(PI / 2, OUT, ORIGIN);
            auto ba = ArcBrace(*a), bb = ArcBrace(*b);
            CHECK(ba->points.size() == bb->points.size() && !ba->points.empty() && near(ba->points[5].x, bb->points[5].x, 1e-6) &&
                  near(ba->points[5].y, bb->points[5].y, 1e-6));
        }
        auto sh = parse_svg("<svg><style>.a{fill:#ff0000} rect.b{fill:darkorange;stroke:rgba(0,0,255,0.5);stroke-width:2} #c{fill:hsl(120,100%,25%)}</style>"
                            "<rect class='a' width='1' height='1'/><rect class='b' width='1' height='1'/><circle id='c' r='1'/>"
                            "<g display='none'><rect fill='yellow' width='1' height='1'/></g>"
                            "<g transform='scale(3)'><path d='M0 0 L1 0' stroke='white' stroke-width='1'/></g>"
                            "<rect fill='#0f08' width='1' height='1'/></svg>");
        CHECK(sh.size() == 5);  // the display:none group is dropped
        if (sh.size() == 5) {
            CHECK(near(sh[0].mob->fill_color.r, 1) && near(sh[0].mob->fill_color.g, 0));
            CHECK(near(sh[1].mob->fill_color.r, 1) && near(sh[1].mob->fill_color.g, 0x8c / 255.0, 0.01));
            CHECK(near(sh[1].mob->stroke_color.b, 1) && near(sh[1].mob->stroke_opacity, 128 / 255.0) && near(sh[1].mob->stroke_width, 2));
            CHECK(near(sh[2].mob->fill_color.g, 0.5, 0.01));
            CHECK(near(sh[3].mob->stroke_width, 3));  // 1 * sqrt(|det|) of scale(3)
            CHECK(near(sh[4].mob->fill_opacity, 0x88 / 255.0, 0.01));
        }
        // Brace.get_tip / get_direction / put_at_tip
        auto br = Brace(*Square(), DOWN);
        CHECK(br->attrs.count("tip_index"));
        Vec3 tip = br->points[(size_t)br->attrs["tip_index"]];
        CHECK(near(tip.x, 0, 1e-6) && tip.y < -1);
    }

    // scene-removal audit: path_arc on .animate, the methods of .animate on the mobject itself, TransformMatching kwargs / key_map,
    // ApplyMatrix expressions, Write / Unwrite flags, FadeIn / FadeOut of several mobjects, Arrow tips in Grow*, group keywords,
    // pause / wait_until, Scene.clear / bring_to_back / replace
    {
        auto run = [](const char* src, Project& pr, std::vector<std::string>* notes = nullptr) {
            std::vector<std::string> n;
            bool ok = Project::from_python(src, pr, notes ? notes : &n);
            return ok;
        };
        Project a;
        CHECK(run("from manim import *\nclass T(Scene):\n    def construct(self):\n        a = Dot(LEFT*3)\n        self.add(a)\n"
                  "        self.play(a.animate(path_arc=PI/2, rate_func=linear).shift(RIGHT*6), run_time=2)\n"
                  "        sq = Square(fill_opacity=1, color=RED)\n        c = Circle(fill_opacity=1, color=GREEN).shift(RIGHT*0.5)\n"
                  "        self.add(sq, c)\n        self.play(sq.animate.set_z_index(3))\n        self.wait()\n", a));
        EvalInfo ai;
        evaluate(a, 1.0, &ai);
        CHECK(near(ai.objects["a"]->get_center().x, 0, 1e-3) && near(ai.objects["a"]->get_center().y, -1.2426, 5e-3));  // path_along_arc(PI/2)
        evaluate(a, 3.5, &ai);
        CHECK(near(ai.objects["sq"]->z_index, 3));  // _MethodAnimation.finish runs set_z_index on the mobject itself
        CHECK(a.to_python().find("a.animate(rate_func=rate_functions.linear, path_arc=90 * DEGREES).shift(6.0 * RIGHT)") != std::string::npos);

        Project tm;
        CHECK(run("from manim import *\nclass T(Scene):\n    def construct(self):\n        a = Dot(LEFT*3)\n        b = Dot(RIGHT*3)\n        self.add(a)\n"
                  "        self.play(TransformMatchingShapes(a, b, rate_func=linear))\n"
                  "        e1 = MathTex(\"a\", \"+\", \"b\")\n        e2 = MathTex(\"b\", \"+\", \"c\")\n        self.add(e1)\n"
                  "        self.play(TransformMatchingTex(e1, e2, key_map={\"a\": \"c\"}))\n"
                  "        matrix = [[1, 1], [0, 2/3]]\n        s = Square()\n        self.play(ApplyMatrix(matrix, s))\n", tm));
        EvalInfo ti;
        evaluate(tm, 0.25, &ti);
        CHECK(near(ti.objects["a"]->get_center().x, -1.5, 1e-3));  // the group is linear and the child gets rate_func=linear
        evaluate(tm, 100, &ti);
        CHECK(near(ti.total, 1 + 1 + 3));  // ApplyMatrix lasts 3 s
        CHECK(near(ti.objects["s"]->width(), 4, 1e-3) && near(ti.objects["s"]->height(), 4.0 / 3, 1e-3));
        auto* tx = Registry::get().animation("TransformMatchingTex");
        CHECK(tx && tx->param("key_map") && tx->param("path_func") && tx->param("path_arc_centers"));
        for (auto& w : ti.warnings) std::printf("warning: %s\n", w.c_str());
        CHECK(ti.warnings.empty());
        CHECK(path_along_arc(0.005) == nullptr);  // STRAIGHT_PATH_THRESHOLD
        auto pc = path_along_circles(PI, {0, 0, 0}, OUT);
        CHECK(near(pc({1, 0, 0}, {-1, 0, 0}, 0.5).y, 1, 1e-9));  // half way round the circle, not through the centre

        Project wr;
        CHECK(run("from manim import *\nclass T(Scene):\n    def construct(self):\n        t = Text(\"Hi\")\n"
                  "        self.play(Write(t, reverse=True, remover=False))\n        u = Text(\"Yo\")\n        self.add(u)\n"
                  "        self.play(Unwrite(u, reverse=False))\n        w = Text(\"Abc\")\n        self.play(Uncreate(w, remover=False))\n", wr));
        EvalInfo wi;
        Scene ws = evaluate(wr, 100, &wi);
        CHECK(std::find(wi.visible.begin(), wi.visible.end(), "t") != wi.visible.end());
        CHECK(std::find(wi.visible.begin(), wi.visible.end(), "u") != wi.visible.end());
        CHECK(std::find(wi.visible.begin(), wi.visible.end(), "w") != wi.visible.end());
        Write wtest(Text("Hi"), true);
        CHECK(wtest.remover && !wtest.introducer && !wtest.reverse_rate);
        Write uwtest(Text("Hi"), true, true);
        CHECK(uwtest.reverse_rate);

        Project fd;
        CHECK(run("from manim import *\nclass T(Scene):\n    def construct(self):\n        a = Square().shift(LEFT * 2)\n        b = Square().shift(RIGHT * 2)\n"
                  "        self.play(FadeIn(a, b, rate_func=linear))\n        arrow = Arrow(LEFT, 3 * RIGHT)\n        self.play(GrowFromCenter(arrow))\n"
                  "        dot = Dot(3 * UR, color=GREEN)\n        sq = Square()\n        self.add(dot)\n        self.play(GrowFromPoint(sq, dot, dot.get_color()))\n", fd));
        EvalInfo fi;
        evaluate(fd, 0.25, &fi);

        CHECK(near(fi.objects["a"]->stroke_opacity, 0.25, 1e-3));  // linear, not smooth on smooth
        evaluate(fd, 1.5, &fi);
        double tip_h = Arrow(LEFT, 3 * RIGHT)->submobjects[0]->height();
        // Arrow.scale(0) puts the tip back full size but pointing LEFT (position_tip of a line without length), so half way
        // the tip has turned flat: as wide as ever in x, no height (measured in Manim)
        CHECK(near(fi.objects["arrow"]->submobjects[0]->height(), 0, 1e-6) && near(fi.objects["arrow"]->submobjects[0]->width(), 0, 1e-6) && tip_h > 0.3);
        evaluate(fd, 2.5, &fi);
        CHECK(fi.warnings.empty() && fi.objects["sq"]->width() < 2 && fi.objects["sq"]->get_center().y > 0.3);  // GrowFromPoint towards a mobject

        Project in_;
        CHECK(run("from manim import *\nclass T(Scene):\n    def construct(self):\n        a = Square()\n        b = Square()\n        self.add(a, b)\n"
                  "        self.play(FadeIn(a))\n", in_));
        EvalInfo ii;
        Scene isc = evaluate(in_, 100, &ii);
        CHECK(isc.mobjects.size() == 2 && isc.mobjects[1] == ii.objects["b"]);  // an introducer does not re-add what is in the scene
        Project gs;
        CHECK(run("from manim import *\nclass T(Scene):\n    def construct(self):\n        a = Square(color=RED)\n        b = Square(color=BLUE)\n        self.add(a, b)\n"
                  "        self.play(LaggedStart(FadeOut(a), FadeOut(b), rate_func=smooth, lag_ratio=0.5))\n        self.pause(2)\n"
                  "        self.wait(1, frozen_frame=False)\n        self.wait_until(lambda: True, max_time=3)\n"
                  "        self.add(a, b)\n        self.bring_to_back(b)\n        self.add_foreground_mobject(a)\n        self.clear()\n"
                  "        c = Circle()\n        self.add(c)\n        self.replace(c, a)\n", gs));
        CHECK(gs.steps.size() >= 10 && gs.steps[0].group && gs.steps[0].group_rate_func == "smooth" && near(gs.steps[0].lag_ratio, 0.5));
        CHECK(!gs.steps[0].anims[0].params.contains("extra_kwargs") || gs.steps[0].anims[0].params["extra_kwargs"] == "");
        CHECK(gs.steps[1].kind == StepKind::Wait && near(gs.steps[1].duration, 2) && gs.steps[1].frozen_frame == 1);
        CHECK(gs.steps[2].frozen_frame == 0 && gs.steps[3].kind == StepKind::Wait && near(gs.steps[3].duration, 1.0 / 30) && near(gs.steps[3].max_duration, 3));  // (True after the first frame)
        EvalInfo gi;
        Scene gsc = evaluate(gs, 100, &gi);
        CHECK(near(gi.total, 1.5 + 2 + 1 + 1.0 / 30));
        CHECK(gsc.mobjects.size() == 1 && gsc.mobjects[0] == gi.objects["a"]);  // clear, then replace(c, a)
        std::string gpy = gs.to_python();
        CHECK(gpy.find("LaggedStart(FadeOut(a), FadeOut(b), lag_ratio=0.5, rate_func=rate_functions.smooth)") != std::string::npos);
        CHECK(gpy.find("self.wait(2.0, frozen_frame=True)") != std::string::npos && gpy.find("self.clear()") != std::string::npos &&
              gpy.find("self.bring_to_back(b)") != std::string::npos && gpy.find("self.replace(c, a)") != std::string::npos);
    }

    // mobject core (audit mobject-1/3, vmobject-1/2/3, camera-render): indexing, family, match_*, arrange_in_grid, getters,
    // colour lists, joint / cap, VDict, VGroup operators, set_default, rate_func lambda
    {
        auto run = [](const char* body, Project& pr, EvalInfo& info, double t, std::vector<std::string>* kept_out = nullptr) {
            std::string code = std::string("from manim import *\nclass G(Scene):\n    def construct(self):\n") + body;
            std::vector<std::string> kept;
            bool ok = Project::from_python(code, pr, &kept);
            if (ok) evaluate(pr, t, &info);
            if (kept_out) *kept_out = kept;
            return ok;
        };
        // Mobject.__getitem__: with points, index 0 is the mobject itself; slices with a step
        auto arrow = Arrow(LEFT, RIGHT);
        auto look = [](const MobPtr& m, const std::string& ref) { return object_part([&](const std::string&) { return m; }, "x" + ref); };
        CHECK(look(arrow, "[0]") == arrow && look(arrow, "[1]") == arrow->submobjects[0]);
        auto grp = VGroup({Dot(), Dot(), Dot(), Dot(), Dot()});
        CHECK(look(grp, "[::2]")->submobjects.size() == 3 && look(grp, "[::-1]")->submobjects[0] == grp->submobjects[4]);
        CHECK(look(grp, "[1:4:2]")->submobjects.size() == 2 && look(grp, "[-2:]")->submobjects.size() == 2 && look(grp, "[3:1]")->submobjects.empty());
        // get_family keeps a mobject that is in it twice once, at its last place (and shifts it once)
        {
            auto a = Dot(), b = Dot();
            auto g = VGroup({a, VGroup({a, b})});
            CHECK(g->family().size() == 4);
            g->shift({0, 2, 0});
            CHECK(near(a->get_center().y, 2) && near(b->get_center().y, 2));
        }
        // push_self_into_submobjects appends: Transform(square with a dot, group of two) pairs the square itself with the last
        {
            auto sq2 = Square();
            sq2->add(Dot());
            auto two = VGroup({Circle(), Square()});
            sq2->align_data(*two);
            CHECK(sq2->submobjects.size() == 2 && sq2->submobjects[0]->type_name == "Dot");
        }
        // match_x with a direction, match_width with stretch / about_edge, set_width, invert, sort, match_z
        {
            Project pr;
            EvalInfo info;
            std::vector<std::string> kept;
            CHECK(run("        a = Square(side_length=2).shift(RIGHT * 3)\n        d = Dot().match_x(a, LEFT)\n        e = Circle().match_width(a, stretch=True, about_edge=LEFT)\n"
                      "        f = Square().set_width(6)\n        g = VGroup(Dot().shift(RIGHT * 2), Dot().shift(LEFT), Dot())\n        g.sort()\n"
                      "        h = VGroup(Dot(), Square(), Circle())\n        h.invert()\n        self.add(a, d, e, f, g, h)\n", pr, info, 0, &kept) && kept.empty());
            CHECK(near(info.objects["d"]->get_center().x, 2.0 + 0.08, 1e-2));
            CHECK(near(info.objects["e"]->width(), 2.0, 1e-2) && near(info.objects["e"]->get_critical_point(LEFT).x, -1.0, 1e-2));  // about_edge: stays on its left edge
            CHECK(near(info.objects["f"]->width(), 6.0, 1e-2) && near(info.objects["f"]->height(), 6.0, 1e-2));
            CHECK(info.objects["g"]->submobjects[0]->get_center().x < info.objects["g"]->submobjects[2]->get_center().x &&
                  info.objects["g"]->submobjects[1]->get_center().x < info.objects["g"]->submobjects[2]->get_center().x);
            CHECK(info.objects["h"]->submobjects[0]->type_name == "Circle" && info.objects["h"]->submobjects[2]->type_name == "Dot");
        }
        // arrange_in_grid: cell_alignment, col_alignments, flow_order, a tuple buff, errors
        {
            Project pr;
            EvalInfo info;
            std::vector<std::string> kept;
            CHECK(run("        g = VGroup(Square(side_length=1), Square(side_length=2), Square(side_length=1), Square(side_length=2))\n"
                      "        g.arrange_in_grid(rows=2, buff=(0.5, 1), col_alignments=\"lr\", flow_order=\"dr\")\n        self.add(g)\n", pr, info, 0, &kept) && kept.empty());
            auto g = info.objects["g"];
            // flow "dr": the first column is filled top to bottom, so member 1 is below member 0, member 2 is right of member 0
            CHECK(g->submobjects[1]->get_center().y < g->submobjects[0]->get_center().y && g->submobjects[2]->get_center().x > g->submobjects[0]->get_center().x);
            CHECK(near(g->submobjects[2]->get_center().x - g->submobjects[0]->get_center().x, 3.5, 1e-6));  // col 0 left-aligned (centre 0.5), col 1 right-aligned (centre 4.0)
            CHECK(near(g->get_center().x, 0, 1e-6) && near(g->get_center().y, 0, 1e-6));
            Project bad;
            EvalInfo bi;
            run("        g = VGroup(Dot(), Dot(), Dot())\n        g.arrange_in_grid(rows=1, cols=2)\n        self.add(g)\n", bad, bi, 0);
            CHECK(!bi.warnings.empty());  // "Too few rows and columns"
        }
        // getters: get_anchors()[2], get_last_point(), get_num_curves()
        {
            Project pr;
            EvalInfo info;
            std::vector<std::string> kept;
            CHECK(run("        c = Circle(radius=2)\n        d = Dot(c.get_anchors()[2])\n        e = Dot(c.get_last_point())\n        f = Dot(c.get_nth_curve_points(1)[3])\n"
                      "        self.add(c, d, e, f)\n", pr, info, 0, &kept) && kept.empty());
            auto c2 = Circle(2.0);
            CHECK(info.warnings.empty());
            CHECK(near(info.objects["d"]->get_center().x, c2->points[4].x, 1e-3) && near(info.objects["e"]->get_center().x, 2.0, 1e-3));
            CHECK(near(info.objects["f"]->get_center().y, c2->points[7].y, 1e-3));
            CHECK(near(c2->proportion_from_point(c2->points[4]), 0.5 * 0.5 * 0.5, 1e-6) || near(c2->proportion_from_point(c2->points[4]), 0.125, 1e-3));
        }
        // make_jagged / change_anchor_mode / insert_n_curves / get_subcurve / pointwise_become_partial are methods now
        {
            Project pr;
            EvalInfo info;
            std::vector<std::string> kept;
            CHECK(run("        a = Circle().make_jagged()\n        b = Square()\n        b.insert_n_curves(20)\n        c = Circle().change_anchor_mode(\"jagged\")\n"
                      "        d = Circle()\n        e = d.get_subcurve(0.25, 0.5)\n        self.add(a, b, c, d, e)\n", pr, info, 0, &kept) && kept.empty());
            auto a = info.objects["a"];  // straight segments: the handles at 1/3 and 2/3
            CHECK(near((a->points[1] - (a->points[0] * (2.0 / 3) + a->points[3] / 3)).norm(), 0, 1e-6));
            CHECK(info.objects["b"]->num_curves() == 24 && info.objects["c"]->num_curves() == 8);
            CHECK(info.objects["e"]->num_curves() == 3 && near(info.objects["e"]->start_point().y, 1.0, 1e-3));
        }
        // colour lists, family=False, background stroke, cap style, joint type, scale_stroke, match_style from a group
        {
            Project pr;
            EvalInfo info;
            std::vector<std::string> kept;
            CHECK(run("        a = Circle(fill_opacity=1).set_fill(color=[RED, BLUE])\n        b = Triangle().set_stroke([RED, BLUE], width=10)\n"
                      "        c = Square(color=[RED, BLUE])\n        d = VGroup(Circle(), Square()).set_fill(RED, 0.5, family=False)\n"
                      "        e = Line(LEFT, RIGHT, stroke_width=30, cap_style=CapStyleType.ROUND)\n        f = Square(joint_type=LineJointType.ROUND, stroke_width=20).scale(0.5, scale_stroke=True)\n"
                      "        g = Circle(sheen_factor=0.6, sheen_direction=UR, background_stroke_width=12, background_stroke_color=YELLOW)\n"
                      "        src = VGroup(Circle(color=RED, fill_opacity=1), Square(color=BLUE, fill_opacity=1))\n"
                      "        dst = VGroup(Triangle(), Triangle(), Triangle(), Triangle())\n        dst.match_style(src)\n"
                      "        h = Square().set_background_stroke(color=GREEN, width=10)\n        k = Circle().set_sheen(0.3, UL).set_cap_style(CapStyleType.SQUARE)\n"
                      "        self.add(a, b, c, d, e, f, g, src, dst, h, k)\n", pr, info, 0, &kept) && kept.empty());
            CHECK(info.objects["a"]->fill_gradient.size() == 2 && info.objects["a"]->stroke_gradient.empty());
            CHECK(info.objects["b"]->stroke_gradient.size() == 2 && info.objects["b"]->fill_gradient.empty() && near(info.objects["b"]->stroke_width, 10));
            CHECK(info.objects["c"]->fill_gradient.empty() && near(info.objects["c"]->fill_color.r, parse_color("RED").r));  // color=[..] is its first colour
            CHECK(info.objects["d"]->fill_opacity == 0.5 && info.objects["d"]->submobjects[0]->fill_opacity == 0);              // family=False
            CHECK(info.objects["e"]->cap_style == 1 && info.objects["f"]->joint_type == 1 && near(info.objects["f"]->stroke_width, 10));
            CHECK(near(info.objects["g"]->sheen_factor, 0.6) && near(info.objects["g"]->background_stroke_width, 12) && near(info.objects["g"]->sheen_direction.x, 1));
            auto dst = info.objects["dst"];
            CHECK(near(dst->submobjects[0]->fill_color.r, parse_color("RED").r) && dst->submobjects[0]->fill_opacity == 1 && dst->submobjects[3]->fill_opacity == 1 &&
                  near(dst->submobjects[3]->fill_color.b, parse_color("BLUE").b) && near(dst->submobjects[1]->fill_color.r, parse_color("RED").r));
            CHECK(near(info.objects["h"]->background_stroke_width, 10) && info.objects["k"]->cap_style == 3 && near(info.objects["k"]->sheen_factor, 0.3));
            // a colour list survives interpolation stop by stop
            Frame fr(160, 90);
            CameraConfig cc;
            render_mobjects(fr, {info.objects["a"], info.objects["b"], info.objects["e"], info.objects["f"], info.objects["g"]}, cc);
            CHECK(fr.width() == 160);
        }
        // VGroup([a, b], c), g -= b, g + m, g - m, VDict by key (with constructors), add / remove / item assignment
        {
            Project pr;
            EvalInfo info;
            std::vector<std::string> kept;
            CHECK(run("        a = Square()\n        b = Circle()\n        c = Triangle()\n        g = VGroup([a, b], c)\n        g -= b\n        h = g + Dot()\n"
                      "        d = VDict({\"s\": Square(), \"c\": Circle()})\n        d[\"c\"].set_color(GREEN)\n        d[\"t\"] = Triangle()\n        d.remove(\"s\")\n"
                      "        self.add(g, h, d)\n        self.play((g - a).animate.shift(UP))\n", pr, info, 5, &kept) && kept.empty());
            CHECK(info.warnings.empty());
            CHECK(info.objects["g"]->submobjects.size() == 2 && info.objects["h"]->submobjects.size() == 3);
            CHECK(info.objects["d"]->submobjects.size() == 2 && info.objects["d"]->dict_keys.size() == 2 && info.objects["d"]->dict_keys[0] == "c" && info.objects["d"]->dict_keys[1] == "t");
            CHECK(near(info.objects["d"]->submobjects[0]->stroke_color.g, parse_color("GREEN").g));
            CHECK(near(info.objects["c"]->get_center().y, 1.0 + Triangle()->get_center().y, 1e-3) && near(info.objects["a"]->get_center().y, 0, 1e-6));  // g - a moved only c
        }
        // Class.set_default, set_width / set_height, rate_func=lambda, ManimGL set_backstroke
        {
            Project pr;
            EvalInfo info;
            std::vector<std::string> kept;
            CHECK(run("        Square.set_default(fill_opacity=0.5)\n        a = Square()\n        b = Square(fill_opacity=0.9)\n        Square.set_default()\n        c = Square().set_height(4)\n"
                      "        h = Circle()\n        self.add(a, b, c)\n        self.play(Create(h, rate_func=lambda t: 0.5 * t))\n", pr, info, 0.999, &kept) && kept.empty());
            CHECK(near(info.objects["a"]->fill_opacity, 0.5) && near(info.objects["b"]->fill_opacity, 0.9) && near(info.objects["c"]->fill_opacity, 0));
            CHECK(near(info.objects["c"]->height(), 4, 1e-6));
            // half of the circle at the end: the lambda is the rate function
            CHECK(info.objects["h"]->arc_length() < Circle()->arc_length() * 0.75);
            Project gl;
            EvalInfo gi;
            std::vector<std::string> gkept;
            CHECK(run("        t = Square()\n        t.set_backstroke(width=8)\n        self.add(t)\n", gl, gi, 0, &gkept));
        }
        // arrows-tips area: live getters, constructors, methods and 3D styles from the audit reports
        {
            Project pr;
            EvalInfo info;
            std::vector<std::string> kept;
            CHECK(run("        sq = Square()\n        d3 = Dot(sq.get_boundary_point(UR))\n        d4 = Dot([sq.get_x(LEFT), sq.get_y(UP), sq.get_z(OUT)])\n"
                      "        z = Dot(sq.get_zenith())\n        l1 = Line(LEFT, RIGHT)\n        l2 = Line(DOWN, UP)\n        ang = Angle(l1, l2)\n"
                      "        num = DecimalNumber(ang.get_value(degrees=True))\n        d5 = Dot(l1.get_unit_vector() + l2.get_vector() + [0, l1.get_slope(), 0])\n"
                      "        d6 = Dot(l2.get_projection([3, 0, 0]))\n        c = Circle(radius=2)\n        s = Square(side_length=0.25).move_to(c.point_at_angle(PI/2))\n"
                      "        a = Arc(radius=2, angle=PI/2, arc_center=[1, 1, 0])\n        d7 = Dot(a.get_arc_center())\n        a.move_arc_center_to([3, 0, 0])\n"
                      "        d8 = Dot(a.get_arc_center())\n        c1 = Circle(arc_center=[4, 2, 0], radius=0.5)\n        s1 = Sector(radius=1, arc_center=[-5, 2, 0], angle=60*DEGREES)\n"
                      "        c2 = Circle.from_three_points(LEFT, LEFT + UP, UP * 2)\n        g = Square().shift(UP, RIGHT)\n"
                      "        b = Square()\n        b.rotate(PI / 4, about_edge=LEFT)\n        e = Square()\n        e.stretch(2, 0, about_edge=LEFT)\n"
                      "        f = Square().flip(about_point=[2, 0, 0])\n        r = Rectangle().replace(sq, stretch=True)\n"
                      "        ln = Line(ORIGIN, ORIGIN)\n        ln.put_start_and_end_on(LEFT * 2 + UP * 2, RIGHT * 2 + UP * 3)\n"
                      "        cl = Circle(radius=0.3)\n        cl.put_start_and_end_on(LEFT * 5, RIGHT)\n"
                      "        l4 = Line(LEFT, RIGHT).set_angle(PI/4)\n        l5 = Line(LEFT, RIGHT)\n        l5.set_path_arc(PI / 2)\n"
                      "        ang2 = Angle.from_three_points(UP, ORIGIN, LEFT, radius=2)\n        gl = ang.get_lines()\n"
                      "        self.add(sq, d3, d4, z, l1, l2, ang, num, d5, d6, c, s, a, d7, d8, c1, s1, c2, g, b, e, f, r, ln, cl, l4, l5, ang2, gl)\n",
                      pr, info, 0, &kept) && kept.empty());
            auto& o = info.objects;
            CHECK(near(o["d3"]->get_center().x, 1) && near(o["d3"]->get_center().y, 1));              // get_boundary_point(UR)
            CHECK(near(o["d4"]->get_center().x, -1) && near(o["d4"]->get_center().y, 1) && near(o["d4"]->get_center().z, 0));  // get_x(LEFT), get_y(UP)
            CHECK(near(o["num"]->attrs.at("number"), 90, 1e-6));                                       // Angle.get_value(degrees=True)
            CHECK(near(o["ang"]->attrs.at("angle_value"), PI / 2, 1e-9));
            CHECK(near(o["d5"]->get_center().x, 1) && near(o["d5"]->get_center().y, 2));               // (1, 0) + (0, 2) + (0, 0)
            CHECK(near(o["d6"]->get_center().x, 0) && near(o["d6"]->get_center().y, 0));               // projection onto the y axis
            CHECK(near(o["s"]->get_center().y, 2, 1e-6) && near(o["s"]->get_center().x, 0, 1e-6));     // point_at_angle(PI / 2)
            // d7 was made before a.move_arc_center_to([3, 0, 0]) and d8 after it: statements count in the script's order, as in Manim
            CHECK(near(o["d7"]->get_center().x, 1, 1e-6) && near(o["d7"]->get_center().y, 1, 1e-6));
            CHECK(near(o["d8"]->get_center().x, 3, 1e-6) && near(o["d8"]->get_center().y, 0, 1e-6));
            Vec3 arc_c;
            CHECK(arc_center_of(*Arc(2, 0, PI / 2, 9, Vec3(1, 1, 0)), arc_c) && near(arc_c.x, 1, 1e-9) && near(arc_c.y, 1, 1e-9));
            CHECK(near(o["c1"]->get_center().x, 4, 1e-6) && near(o["c1"]->get_center().y, 2, 1e-6));   // arc_center on a Circle
            CHECK(o["s1"]->num_curves() == 18 && near(o["s1"]->points[0].x, -5, 1e-6));                 // Sector = AnnularSector(0, r): 18 curves from the centre
            CHECK(near(o["c2"]->width(), 2 * std::sqrt(2.5), 1e-3));                                   // Circle.from_three_points
            CHECK(near(o["g"]->get_center().x, 1) && near(o["g"]->get_center().y, 1));                 // shift(UP, RIGHT)
            CHECK(near(o["e"]->get_critical_point(LEFT).x, -1, 1e-6) && near(o["e"]->width(), 4, 1e-6));  // stretch about the left edge
            CHECK(near(o["f"]->get_center().x, 4, 1e-6));                                              // flip about (2, 0)
            CHECK(near(o["r"]->width(), 2, 1e-6) && near(o["r"]->height(), 2, 1e-6));                  // replace(stretch=True)
            CHECK(near(o["ln"]->start_point().x, -2, 1e-6) && near(o["ln"]->end_point().y, 3, 1e-6));  // a zero-length Line is rebuilt
            CHECK(near(o["cl"]->start_point().x, -5, 1e-6));                                           // a closed shape is shifted to the start
            CHECK(near(o["l4"]->end_point().y - o["l4"]->start_point().y, 2 * std::sin(PI / 4), 1e-6));  // set_angle
            CHECK(o["l5"]->arc_length() > 2.0 + 0.1);                                                  // set_path_arc: an arc, longer than the chord
            CHECK(o["ang2"]->num_curves() == 8 && o["ang2"]->attrs.count("angle_value") == 1);  // Angle.from_three_points
            CHECK(o["gl"]->submobjects.size() == 2);                                                   // Angle.get_lines
        }
        // arrow tips take the colour of the shaft (get_color()), not the constructor's fill_color / fill_opacity
        {
            Project pr;
            EvalInfo info;
            std::vector<std::string> kept;
            CHECK(run("        a = Arrow(LEFT, RIGHT, stroke_color=RED)\n        b = Arrow(LEFT, RIGHT, fill_color=RED)\n"
                      "        c = Arrow(LEFT, RIGHT, color=BLUE, stroke_color=RED)\n        d = Arrow(LEFT, RIGHT, color=GREEN, fill_opacity=0.3)\n"
                      "        self.add(a, b, c, d)\n", pr, info, 0, &kept) && kept.empty());
            auto tip = [&](const char* n) { return info.objects[n]->submobjects[0]; };
            CHECK(near(tip("a")->fill_color.r, parse_color("RED").r) && near(tip("a")->fill_color.g, parse_color("RED").g) && near(tip("a")->stroke_color.g, parse_color("RED").g));
            CHECK(near(tip("b")->fill_color.g, 1) && near(tip("b")->fill_color.b, 1));                // white tip
            CHECK(near(tip("c")->fill_color.g, parse_color("RED").g));                                // stroke_color wins over color
            CHECK(near(tip("d")->fill_opacity, 1) && near(tip("d")->fill_color.g, parse_color("GREEN").g));  // fill_opacity does not reach the tip
            CHECK(near(info.objects["d"]->fill_opacity, 0.3));
        }
        // ArcPolygon(arc_config=...), LabeledDot with an object, 3D style keywords, Polyhedron parts, set_direction, Line3D.parallel_to
        {
            Project pr;
            EvalInfo info;
            std::vector<std::string> kept;
            CHECK(run("        ap = ArcPolygon([0,0,0],[2,0,0],[0,2,0], arc_config={'radius': 1.7, 'color': RED})\n"
                      "        ap2 = ArcPolygon([0,0,0],[2,0,0],[0,2,0], arc_config=[{'radius': 1.7, 'color': RED}, {'angle': 20*DEGREES, 'color': BLUE}, {'radius': 1}])\n"
                      "        ap3 = ArcPolygon([0,0,0],[2,0,0],[0,2,0], angle=PI/4)\n        ld = LabeledDot(Tex(\"42\", color=RED))\n"
                      "        d = Dot3D(point=[0, 0, 2], color=RED, fill_opacity=0.2)\n        d1 = Dot3D(point=[0, 0, 1])\n        d2 = Dot3D(point=[2, 0, 0])\n"
                      "        l2 = Line3D(d1, d2, color=YELLOW)\n        line1 = Line3D(RIGHT * 2, UP + OUT, color=RED)\n"
                      "        line3 = Line3D.parallel_to(line1, color=YELLOW)\n        line4 = Line3D.perpendicular_to(line1, color=BLUE)\n"
                      "        cyl = Cylinder()\n        cyl.set_direction(RIGHT)\n        o = Octahedron(edge_length=3)\n        o.faces[2].set_color(YELLOW)\n"
                      "        o.graph[0].set_color(RED)\n        t = Tetrahedron(faces_config={'fill_opacity': 1, 'fill_color': RED, 'stroke_opacity': 0})\n"
                      "        s = Sphere()\n        s.set_fill_by_checkerboard(RED, BLUE, opacity=0.5)\n"
                      "        self.add(ap, ap2, ap3, ld, d, d1, d2, l2, line1, line3, line4, cyl, o, t, s)\n", pr, info, 0, &kept) && kept.empty());
            auto& o = info.objects;
            CHECK(near(o["ap"]->submobjects[0]->stroke_color.g, parse_color("RED").g) && near(o["ap"]->submobjects[2]->stroke_color.g, parse_color("RED").g));
            CHECK(near(o["ap2"]->submobjects[1]->stroke_color.b, parse_color("BLUE").b) && near(o["ap2"]->submobjects[2]->stroke_color.g, 1));
            CHECK(o["ap"]->submobjects[0]->arc_length() != o["ap3"]->submobjects[0]->arc_length());   // radius 1.7 / default TAU / 4 against PI / 4
            CHECK(near(o["ld"]->submobjects[0]->family_with_points()[0]->fill_color.g, parse_color("RED").g));                  // the Tex label keeps its colour
            CHECK(near(o["d"]->submobjects[0]->fill_opacity, 0.2) && near(o["d"]->submobjects[0]->fill_color.g, parse_color("RED").g));
            Vec3 s0, e0;
            line_ends(*o["l2"], s0, e0);
            CHECK(near(s0.z, 1, 0.1) && near(e0.x, 2, 0.1) && o["l2"]->attrs.at("start_x") > -1 && o["l2"]->attrs.at("start_x") < 1);  // between the two dots
            double dx = o["line3"]->attrs.at("start_x") - o["line3"]->attrs.at("end_x"), dz = o["line3"]->attrs.at("start_z") - o["line3"]->attrs.at("end_z");
            CHECK(near(std::hypot(dx, o["line3"]->attrs.at("start_y") - o["line3"]->attrs.at("end_y"), dz), 5, 1e-6));  // length 5, through the origin
            CHECK(near(o["cyl"]->attrs.at("cur_theta"), PI / 2, 1e-9));                                // set_direction(RIGHT)
            CHECK(o["o"]->submobjects.size() == 2 && near(o["o"]->submobjects[0]->submobjects[2]->stroke_color.r, parse_color("YELLOW").r));  // .faces[2]
            CHECK(near(o["o"]->submobjects[1]->submobjects[0]->fill_color.g, parse_color("RED").g));    // .graph[0]
            CHECK(near(o["t"]->submobjects[0]->submobjects[0]->fill_opacity, 1) && near(o["t"]->submobjects[0]->submobjects[0]->stroke_opacity, 0));  // faces_config
            CHECK(near(o["s"]->submobjects[0]->fill_color.r, parse_color("RED").r) && near(o["s"]->submobjects[1]->fill_color.b, parse_color("BLUE").b));  // checkerboard
        }
    }

    // shapes and colours: Cross direction, grid_lines, round_corners, BackgroundRectangle, SurroundingRectangle(*mobjects, buff=(x, y)),
    // Polygram with expression vertices, side_length, Polygon(*sq.get_vertices()), colour palettes, 3D camera items
    {
        auto from_py = [](const std::string& body, Project& pr, EvalInfo& info, double t, bool three_d = false) {
            std::string code = std::string("from manim import *\nclass G(") + (three_d ? "ThreeDScene" : "Scene") + "):\n    def construct(self):\n" + body;
            std::vector<std::string> kept;
            bool ok = Project::from_python(code, pr, &kept);
            Scene sc;
            if (ok) sc = evaluate(pr, t, &info);
            return std::make_pair(ok && kept.empty(), sc);
        };
        {   // Cross: both strokes start at the top (Line(UP + LEFT, DOWN + RIGHT), Line(UP + RIGHT, DOWN + LEFT))
            auto cr = Cross(nullptr, 6, 1);
            CHECK(near(cr->submobjects[0]->points[0].y, 1, 1e-6) && near(cr->submobjects[1]->points[0].y, 1, 1e-6));
            CHECK(near(cr->submobjects[1]->points[0].x, 1, 1e-6));
        }
        {   // Rectangle(grid_xstep, grid_ystep).grid_lines: int(width / step) - 1 lines each
            auto r = Rectangle(4, 2, 1, 0.5);
            CHECK(r->submobjects.size() == 1 && r->submobjects[0]->submobjects.size() == 2);
            CHECK(r->submobjects[0]->submobjects[0]->submobjects.size() == 3 && r->submobjects[0]->submobjects[1]->submobjects.size() == 3);
            CHECK(near(r->submobjects[0]->submobjects[0]->submobjects[0]->points[0].x, -1, 1e-6));  // v[1] + 1 * xstep * RIGHT (v[1] = UL)
            CHECK(Rectangle(4, 2)->submobjects.empty());
        }
        {   // round_corners: 4 arcs + 4 lines, the cut-off is radius * tan(angle / 2)
            auto q = Square(2);
            round_corners(*q, {0.3}, false);
            CHECK(q->num_curves() == 8);
            CHECK(near(q->points[0].x, 1, 1e-6) && near(q->points[0].y, 0.7, 1e-6));  // the arc starts 0.3 below the corner (1, 1)
            auto q2 = Square(2);
            round_corners(*q2, {0.0}, false);
            CHECK(q2->num_curves() == 4);
            auto q3 = Square(2);
            bool threw = false;
            try { round_corners(*q3, {0.1, 0.2, 0.3}, true); } catch (std::exception&) { threw = true; }  // zip(strict=True): 3 does not divide 4
            CHECK(threw);
        }
        {   // BackgroundRectangle: Create fades the fill in and keeps the outline
            auto t = Dot();
            auto bg = BackgroundRectangle(*t, 0.2, 0.5);
            auto start = bg->copy();
            bg->pointwise_become_partial(*start, 0, 0.5);
            CHECK(near(bg->fill_opacity, 0.25) && bg->points.size() == start->points.size());
        }
        {
            Project pr; EvalInfo info;
            auto [ok, sc] = from_py("        sq = Square().shift(LEFT*4)\n        sq.side_length = 3\n        c = Circle().shift(RIGHT*3)\n"
                                    "        r2 = SurroundingRectangle(sq, c, buff=(0.5, 0.2))\n"
                                    "        bg = BackgroundRectangle(c, corner_radius=0.2, buff=0.1)\n"
                                    "        hexagram = Polygram([[0, 2, 0], [-np.sqrt(3), -1, 0], [np.sqrt(3), -1, 0]], [LEFT + UP, ORIGIN, [1, 1, 0]])\n"
                                    "        s2 = Square(side_length=sq.side_length / 2)\n"
                                    "        tri = Polygon(*sq.get_vertices(), color=BLUE)\n"
                                    "        q = Square().round_corners(0.3)\n        g = Rectangle(grid_xstep=1.0)\n        g.grid_lines.set_stroke(width=1)\n"
                                    "        self.add(sq, c, r2, bg, hexagram, s2, tri, q, g)\n", pr, info, 0);
            CHECK(ok);
            auto& o = info.objects;
            CHECK(near(o["r2"]->width(), 9.5 + 2 * 0.5, 0.05));   // x extent of both (-5.5 .. 4) + 2 * 0.5
            CHECK(near(o["r2"]->height(), 3 + 2 * 0.2, 0.05));    // the taller one + 2 * 0.2
            CHECK(o["bg"]->num_curves() == 8 || o["bg"]->num_curves() > 4);  // a rounded box
            CHECK(o["hexagram"]->num_curves() == 6 && near(o["hexagram"]->points[4].x, -std::sqrt(3), 1e-6));
            CHECK(near(o["s2"]->width(), 1.5, 1e-6));
            CHECK(near(o["sq"]->width(), 3, 1e-6));  // sq.side_length = 3
            CHECK(o["tri"]->num_curves() == 4 && near(o["tri"]->points[0].x, -2.5, 1e-6));  // UR of sq, shifted LEFT * 4 and 3 wide
            CHECK(o["q"]->num_curves() == 8);
            CHECK(o["g"]->submobjects.size() == 1);
        }
        {   // colour palettes: XKCD, X11, SVGNAMES, DVIPSNAMES, BS381, AS2700, names imported from a palette module
            Project pr; EvalInfo info;
            auto [ok, sc] = from_py("        a = Square(color=XKCD.AQUA)\n        b = Circle(color=X11.ALICEBLUE)\n        c = Dot(color=SVGNAMES.HOTPINK)\n"
                                    "        d = Dot(color=DVIPSNAMES.BITTERSWEET)\n        e = Dot(color=BS381.SKY_BLUE)\n        f = Dot(color=AS2700.B11_RICH_BLUE)\n"
                                    "        self.add(a, b, c, d, e, f)\n", pr, info, 0);
            CHECK(ok);
            CHECK(info.objects["a"]->stroke_color.to_hex() == "#13EAC9" && info.objects["b"]->stroke_color.to_hex() == "#F0F8FF");
            CHECK(info.objects["c"]->stroke_color.to_hex() == "#FF68B3" && info.objects["d"]->stroke_color.to_hex() == "#C04F17");
            CHECK(info.objects["e"]->stroke_color.to_hex() == "#94BFAC" && info.objects["f"]->stroke_color.to_hex() == "#2B3770");
            std::string hex;
            CHECK(lookup_palette_color("XKCD", "AVOCADO", hex) && hex == "#90B134" && !lookup_palette_color("XKCD", "NOPE", hex));
        }
        {   // LabeledArrow(color=RED): the tip is red too, the label keeps its colour
            Project pr; EvalInfo info;
            auto [ok, sc] = from_py("        a = LabeledArrow(\"x\", start=LEFT, end=RIGHT, color=RED)\n        self.add(a)\n", pr, info, 0);
            CHECK(ok);
            MobPtr tip;
            for (auto& s : info.objects["a"]->submobjects) if (is_arrow_tip(*s)) tip = s;
            CHECK(tip && near(tip->fill_color.g, parse_color("RED").g) && near(tip->stroke_color.g, parse_color("RED").g));
        }
        {   // 3D: move_camera(rate_func=), set_to_default_angled_camera_orientation, camera trackers and light source, static centre
            Project pr; EvalInfo info;
            auto [ok, sc] = from_py("        self.set_to_default_angled_camera_orientation()\n"
                                    "        self.move_camera(phi=30*DEGREES, rate_func=linear, run_time=2)\n"
                                    "        self.play(self.camera.zoom_tracker.animate.set_value(3), run_time=2, rate_func=linear)\n"
                                    "        self.camera.set_gamma(0.5)\n        self.camera.light_source.move_to(3*IN)\n"
                                    "        s = Square().shift(RIGHT)\n        self.add_fixed_orientation_mobjects(s, use_static_center_func=True)\n",
                                    pr, info, 1.0, true);
            CHECK(ok);
            CHECK(near(sc.camera.phi, 70 * DEGREES + (30 * DEGREES - 70 * DEGREES) * 0.5, 1e-9) && near(sc.camera.theta, -135 * DEGREES, 1e-9));  // linear, not smooth
            Project p2; EvalInfo i2;
            auto [ok2, sc2] = from_py("        self.set_to_default_angled_camera_orientation()\n"
                                      "        self.play(self.camera.zoom_tracker.animate.set_value(3), run_time=2, rate_func=linear)\n"
                                      "        self.camera.set_gamma(0.5)\n        self.camera.light_source.move_to(3*IN)\n"
                                      "        s = Square().shift(RIGHT)\n        self.add_fixed_orientation_mobjects(s, use_static_center_func=True)\n",
                                      p2, i2, 3.0, true);
            CHECK(ok2 && near(sc2.camera.zoom, 3, 1e-9) && near(sc2.camera.gamma, 0.5, 1e-9) && near(sc2.camera.light_source.z, -3, 1e-9));
            CHECK(i2.objects["s"]->fixed_orientation && i2.objects["s"]->has_fixed_center && near(i2.objects["s"]->fixed_center.x, 1, 1e-9));
            CHECK(p2.to_python().find("self.camera.light_source.move_to(3.0 * IN)") != std::string::npos);
        }
        {   // Scene.play: the static mobjects are sorted among themselves, the moving ones (from the first animated) over them
            Project pr; EvalInfo info;
            auto [ok, sc] = from_py("        a = Cube()\n        b = Sphere().shift(2*IN)\n        self.add(a, b)\n        self.play(b.animate.shift(RIGHT), run_time=2)\n", pr, info, 1.0, true);
            CHECK(ok && sc.camera.moving_from == info.objects["b"].get());
            Project p2; EvalInfo i2;
            auto [ok2, sc2] = from_py("        a = Cube()\n        b = Sphere()\n        self.add(a, b)\n        self.play(a.animate.shift(RIGHT), run_time=2)\n        self.move_camera(phi=1, run_time=2)\n", p2, i2, 1.0, true);
            CHECK(ok2 && sc2.camera.moving_from == i2.objects["a"].get());
            auto [ok3, sc3] = from_py("        a = Cube()\n        b = Sphere()\n        self.add(a, b)\n        self.play(a.animate.shift(RIGHT), run_time=2)\n        self.move_camera(phi=1, run_time=2)\n", p2, i2, 3.0, true);
            CHECK(ok3 && sc3.camera.moving_from == nullptr);  // the camera moves: everything is redrawn
        }
    }

    // coordinate systems: x_length=None, integer x_range, colorscale, derivative graph keywords, tangents, plot_line_graph keys,
    // get_vector / prepare_for_nonlinear_transform, PolarPlane / ComplexPlane add_coordinates, ThreeDAxes configs and labels, self.func
    {
        auto from_py = [](const std::string& body, Project& pr, EvalInfo& info, double t, bool three_d = false) {
            std::string code = std::string("from manim import *\nclass G(") + (three_d ? "ThreeDScene" : "Scene") + "):\n    def construct(self):\n" + body;
            std::vector<std::string> kept;
            bool ok = Project::from_python(code, pr, &kept);
            Scene sc;
            if (ok) sc = evaluate(pr, t, &info);
            return std::make_pair(ok && kept.empty(), sc);
        };
        {   // Axes(x_length=None): the unit size 1, not 12 x 6; the export says so
            Project pr; EvalInfo info;
            auto [ok, sc] = from_py("        ax = Axes(x_range=[0, 5], y_range=[0, 3], x_length=None, y_length=None)\n        nl = NumberLine(x_range=[-10, 10, 2], length=10)\n        self.add(ax, nl)\n", pr, info, 0);
            CHECK(ok && info.warnings.empty());
            auto ax = info.objects["ax"];
            CHECK(ax && near(number_to_point(*axis_of(*ax, 0), 5).x - number_to_point(*axis_of(*ax, 0), 0).x, 5, 1e-9));
            std::string py = pr.to_python();
            CHECK(py.find("x_length=None") != std::string::npos && py.find("x_range=[-10, 10, 2]") != std::string::npos);  // ints stay ints (str(2) has no decimals)
        }
        {   // plot(colorscale=...), plot_derivative_graph(x_range=...), angle_of_tangent, plot_line_graph keys
            Project pr; EvalInfo info;
            auto [ok, sc] = from_py("        ax = Axes(x_range=[-3, 3], y_range=[-4, 4], x_length=6, y_length=4)\n"
                                    "        g = ax.plot(lambda x: x**2, x_range=[-2, 2], colorscale=[BLUE, RED])\n"
                                    "        d = ax.plot_derivative_graph(g, x_range=[-1, 1])\n"
                                    "        l = Line(LEFT, RIGHT).rotate(ax.angle_of_tangent(1, g))\n"
                                    "        lg = ax.plot_line_graph([0, 1, 2], [1, 2, 0.5])\n"
                                    "        self.add(ax, g, d, l, lg)\n", pr, info, 0);
            CHECK(ok && info.warnings.empty());
            auto g = info.objects["g"], d = info.objects["d"], l = info.objects["l"], lg = info.objects["lg"], ax = info.objects["ax"];
            CHECK(g && g->stroke_gradient.size() > 100 && near(g->sheen_direction.x, 1) && g->stroke_gradient.front().r > g->stroke_gradient.front().b);
            CHECK(d && near(d->attrs.at("t_min"), -1) && near(d->attrs.at("t_max"), 1) && near(point_to_coords(*ax, input_to_graph_point(*ax, 0.5, *d)).y, 1, 1e-5));
            CHECK(l && near(std::atan2(l->points.back().y - l->points.front().y, l->points.back().x - l->points.front().x), std::atan(2.0), 1e-6));
            CHECK(lg && lg->dict_keys.size() == 2 && lg->dict_keys[0] == "line_graph" && lg->dict_keys[1] == "vertex_dots");
        }
        {   // NumberPlane.get_vector / prepare_for_nonlinear_transform; Line.get_vector stays a vector
            Project pr; EvalInfo info;
            auto [ok, sc] = from_py("        plane = NumberPlane(x_range=[-3, 3, 1], y_range=[-3, 3, 1])\n"
                                    "        v = plane.get_vector([1, 2])\n"
                                    "        plane.prepare_for_nonlinear_transform()\n"
                                    "        l = Line(LEFT, RIGHT * 2)\n        w = l.get_vector()\n        a = Arrow(ORIGIN, w)\n"
                                    "        self.add(plane, v, l, a)\n        self.wait(1)\n", pr, info, 0.5);
            CHECK(ok && info.warnings.empty());
            auto plane = info.objects["plane"], v = info.objects["v"];
            CHECK(v && near(v->start_point().x, coords_to_point(*plane, 0, 0, 0).x, 1e-9) && !info.objects.count("w") && info.objects["a"]);
            bool all = plane != nullptr;
            if (plane) for (auto* m : plane->family_with_points()) all &= m->num_curves() >= 50;
            CHECK(all);
        }
        {   // low items of the coordinate audit: line_config, get_line_from_axis_to_point, dot_config, get_point_from_function, arange length
            Project pr; EvalInfo info;
            auto [ok, sc] = from_py("        ax = Axes(x_range=[-3, 3], y_range=[-2, 4], x_length=6, y_length=4)\n"
                                    "        g = ax.plot(lambda x: x**2, x_range=[-2, 2])\n"
                                    "        l0 = ax.get_vertical_line(ax.c2p(1, 1))\n"
                                    "        l1 = ax.get_vertical_line(ax.c2p(1, 1), line_config={\"dashed_ratio\": 0.9})\n"
                                    "        l2 = ax.get_line_from_axis_to_point(1, ax.c2p(1, 1), color=RED)\n"
                                    "        lab = ax.get_graph_label(g, \"x^2\", x_val=1, dot=True, dot_config={\"color\": RED, \"radius\": 0.2})\n"
                                    "        c = ax.plot_implicit_curve(lambda x, y: x**2 + y**2 - 1, use_smoothing=False)\n"
                                    "        f = FunctionGraph(lambda t: np.cos(t))\n"
                                    "        d = Dot(f.get_point_from_function(1))\n"
                                    "        pe = ParametricFunction(lambda t: np.array([t, t, 0]), t_range=[1, 0])\n"
                                    "        q = ParametricFunction(lambda t: np.array([t, 0, 0]), t_range=[1, 1.3, 0.1], use_smoothing=False)\n"
                                    "        ln = Line(ax.c2p(2, 1), ax.c2p(-2, 3))\n"
                                    "        dd = Dot(ax.i2gp(0.5, ln))\n"
                                    "        a = NumberLine(x_range=[0, 1, 0.1], include_numbers=True)\n"
                                    "        b = NumberLine(x_range=[0, 1, 0.1], include_numbers=True, numbers_to_exclude=[0.3])\n"
                                    "        e = NumberLine(x_range=[0, 1, 0.1], include_numbers=True, numbers_to_exclude=[0.5])\n"
                                    "        self.add(ax, g, l0, l1, l2, lab, c, f, d, pe, q, ln, dd, a, b, e)\n", pr, info, 0);
            CHECK(ok && info.warnings.empty());
            auto dash_len = [](const MobPtr& m) {
                auto fam = m->family_with_points();
                return fam.empty() ? 0.0 : (fam[0]->points.back() - fam[0]->points.front()).norm();
            };
            // Manim: 7 dashes of 0.0476 and 13 of 0.0462 (the line is 0.6666666666666672 long, so ceil(len / 0.05 * 0.9) is 13, not 12)
            CHECK(info.objects["l0"] && info.objects["l1"] && info.objects["l0"]->submobjects.size() == 7 &&
                  (info.objects["l1"]->submobjects.size() == 13 || info.objects["l1"]->submobjects.size() == 12) && near(dash_len(info.objects["l0"]), 0.047619, 1e-5));
            auto l2 = info.objects["l2"];
            CHECK(l2 && near(l2->family_with_points()[0]->stroke_color.r, 1.0, 0.05) && l2->family_with_points()[0]->stroke_color.g < 0.5);
            auto lab = info.objects["lab"];
            CHECK(lab && lab->submobjects.size() >= 2 && near(lab->submobjects.back()->width(), 0.4, 0.02));
            CHECK(info.objects["c"] && info.objects["c"]->has_points());
            CHECK(info.objects["d"] && near(info.objects["d"]->get_center().x, 1, 1e-6) && near(info.objects["d"]->get_center().y, std::cos(1.0), 1e-6));
            CHECK(info.objects["pe"] && !info.objects["pe"]->has_points());  // t_range=[1, 0]: np.arange is empty
            CHECK(info.objects["q"] && info.objects["q"]->points.size() == 4 * 4);  // np.arange(1, 1.3, 0.1) has 4 items (0.30000000000000004 / 0.1 > 3): no 1e-12 fudge
            auto ax = info.objects["ax"];
            CHECK(info.objects["dd"] && near(point_to_coords(*ax, info.objects["dd"]->get_center()).x, 0.5, 2e-3));  // the swap branch of binary_search
            auto numbers = [](const MobPtr& m) { for (auto& s : m->submobjects) if (s->attrs.count("is_numbers")) return s->submobjects.size(); return (size_t)0; };
            CHECK(numbers(info.objects["a"]) == numbers(info.objects["b"]) && numbers(info.objects["e"]) + 1 == numbers(info.objects["a"]));  // exact `x in excluding`
            auto neg = ParametricFunction("lambda t: (t, 0, 0)", {0, 1, -0.1}, false);
            CHECK(!neg->has_points());  // a wrong-signed step is an empty arange, not an error
        }
        {   // PolarPlane.get_coordinate_labels / get_radian_label / get_axes, ComplexPlane.get_coordinate_labels
            Project pr; EvalInfo info;
            auto [ok, sc] = from_py("        p = PolarPlane(radius_max=3, azimuth_units=\"PI radians\")\n"
                                    "        pl = p.get_coordinate_labels()\n"
                                    "        rl = p.get_radian_label(0.5)\n"
                                    "        cp = ComplexPlane()\n"
                                    "        cl = cp.get_coordinate_labels()\n"
                                    "        self.add(p, pl, rl, cp, cl)\n", pr, info, 0);
            CHECK(ok && info.warnings.empty());
            auto p = info.objects["p"], pl = info.objects["pl"], rl = info.objects["rl"], cl = info.objects["cl"];
            CHECK(p && pl && pl->submobjects.size() == 2 && pl->submobjects[1]->submobjects.size() == 20 && rl && rl->has_points() == false);
            CHECK(cl && cl->submobjects.size() > 10);
            // the plane itself got no labels
            CHECK(p && p->submobjects.size() == 4);
        }
        {   // ThreeDAxes: the sheen gradient asks the axis again at draw time (attrs hold the light direction)
            auto ax = ThreeDAxes();
            bool all = true;
            for (auto& s : ax->submobjects) all &= s->attrs.count("sheen_light_x") > 0;
            CHECK(all);
        }
        {   // PolarPlane(radius_config, background_line_style) and add_coordinates(r_values, a_values); ComplexPlane.add_coordinates(*numbers)
            Project pr; EvalInfo info;
            auto [ok, sc] = from_py("        pp = PolarPlane(radius_max=3, background_line_style={\"stroke_color\": RED, \"stroke_width\": 4}, radius_config={\"font_size\": 40}).add_coordinates(r_values=[1, 3], a_values=[0, 0.25])\n"
                                    "        cp = ComplexPlane().add_coordinates(1, 2j, -1j)\n        self.add(pp, cp)\n", pr, info, 0);
            CHECK(ok && info.warnings.empty());
            auto pp = info.objects["pp"], cp = info.objects["cp"];
            CHECK(pp && near(pp->submobjects[1]->family().back()->stroke_width, 4) && near(pp->submobjects[0]->family().back()->stroke_width, 2) &&
                  near(pp->submobjects[1]->family().back()->stroke_color.r, parse_color("RED").r));
            CHECK(pp && pp->submobjects.back()->submobjects.size() == 2 && pp->submobjects.back()->submobjects[1]->submobjects.size() == 2);  // VGroup(x_axis, a_mobs)
            CHECK(cp && cp->submobjects.back()->submobjects.size() == 3);
        }
        {   // ThreeDAxes(axis_config, z_axis_config), get_z_axis_label(rotation=0), plot_surface(colorscale=...)
            Project pr; EvalInfo info;
            auto [ok, sc] = from_py("        ax = ThreeDAxes(axis_config={\"include_tip\": False}, z_axis_config={\"include_numbers\": True})\n"
                                    "        lab = ax.get_z_axis_label(Tex(\"z\"), rotation=0)\n        lab2 = ax.get_z_axis_label(Tex(\"z\"))\n"
                                    "        s = ax.plot_surface(lambda u, v: u + v, u_range=(-2, 2), v_range=(-2, 2), resolution=(4, 4), colorscale=[BLUE, RED])\n"
                                    "        self.add(ax, lab, lab2, s)\n", pr, info, 0, true);
            CHECK(ok && info.warnings.empty());
            auto ax = info.objects["ax"], lab = info.objects["lab"], lab2 = info.objects["lab2"], s = info.objects["s"];
            bool tips = false;
            if (ax) for (auto* m : ax->family()) tips |= is_arrow_tip(*m);
            CHECK(ax && !tips && ax->submobjects.size() == 3 && ax->submobjects[2]->submobjects.size() >= 2);
            CHECK(lab && lab2 && near(lab->get_critical_point(OUT).z - lab->get_critical_point(IN).z, 0, 1e-6) &&
                  lab2->get_critical_point(OUT).z - lab2->get_critical_point(IN).z > 0.05);
            auto faces = s ? s->family_with_points() : std::vector<VMobject*>{};
            CHECK(faces.size() >= 2 && (std::abs(faces.front()->fill_color.r - faces.back()->fill_color.r) > 0.1));
        }
        {   // a scene method given by name, and a method chain on VGroup(existing objects)
            const char* code = "from manim import *\nclass G(Scene):\n    def func(self, t):\n        return np.array((np.sin(2 * t), np.sin(3 * t), 0))\n"
                               "    def construct(self):\n        pf = ParametricFunction(self.func, t_range=(0, TAU))\n"
                               "        ax = Axes(x_range=[0, 4], y_range=[0, 4], x_length=4, y_length=4)\n        g = ax.plot(lambda x: x)\n"
                               "        self.add(pf, ax, g)\n        VGroup(ax, g).scale(0.5)\n        self.wait(1)\n";
            Project pr; std::vector<std::string> kept;
            CHECK(Project::from_python(code, pr, &kept) && kept.empty());
            EvalInfo info;
            evaluate(pr, 0.5, &info);
            CHECK(info.warnings.empty() && info.objects["pf"] && info.objects["pf"]->has_points());
            CHECK(info.objects["ax"] && near(info.objects["ax"]->width(), (4 + 0.35) * 0.5, 0.2) && info.objects["ax"]->width() < 3);
        }
    }

    // graph-values audit: DecimalNumber attributes / edge_to_fix / font_size / complex values, BarChart configs and bars,
    // SampleSpace indexing / scalar p_list / add_title / braces, ComplexValueTracker
    {
        auto from_py = [](const std::string& body, Project& pr, EvalInfo& info, double t) {
            std::string code = "from manim import *\nclass G(Scene):\n    def construct(self):\n" + body;
            std::vector<std::string> kept;
            bool ok = Project::from_python(code, pr, &kept);
            Scene sc;
            if (ok) sc = evaluate(pr, t, &info);
            return std::make_pair(ok && kept.empty(), sc);
        };
        {   // set_value keeps the attributes a script stored on the number; edge_to_fix; font_size setter; background rectangle
            Project pr; EvalInfo info;
            auto [ok, sc] = from_py("        num = DecimalNumber(0)\n        num.t = 7\n        num.set_value(3.5)\n"
                                    "        d = DecimalNumber(5, edge_to_fix=RIGHT).to_edge(RIGHT)\n        d.set_value(12345.5)\n"
                                    "        e = DecimalNumber(3.14159, include_background_rectangle=True)\n        e.font_size = 96\n        e.increment_value(2)\n"
                                    "        z = DecimalNumber(1+2j, num_decimal_places=1)\n        self.add(num, d, e, z)\n", pr, info, 0);
            CHECK(ok && info.warnings.empty());
            auto num = info.objects["num"], d = info.objects["d"], e = info.objects["e"], z = info.objects["z"];
            CHECK(num && near(num->attrs["number"], 3.5, 1e-9) && near(num->attrs["@t"], 7, 1e-9));
            CHECK(d && near(d->get_critical_point(RIGHT).x, frame_config().width / 2 - 0.5, 1e-6) && d->submobjects.size() == 9);
            CHECK(e && near(e->attrs["number"], 5.14159, 1e-9) && e->submobjects[0]->type_name == "BackgroundRectangle" && e->submobjects.size() == 5);
            auto plain = DecimalNumber(5.14159);
            CHECK(e && near(e->height(), plain->height() * 2, 0.02));  // font_size = 96 is twice 48
            CHECK(z && z->submobjects.size() == 8 && near(z->attrs["number_im"], 2, 1e-9));  // "1.0+2.0i"
        }
        {   // low items: minus sign decided by np.round, set_value init_colors, Integer.get_value rounds, SampleSpace EPSILON 1e-4
            DecimalConfig dc0;
            CHECK(decimal_string(-0.005, dc0) == "0.01" && decimal_string(-0.015, dc0) == "-0.01" && decimal_string(-0.004, dc0) == "0.00");
            auto dn = DecimalNumber(42);
            dn->submobjects[0]->fill_color = parse_color("RED");
            set_decimal_value(*dn, 1234);
            CHECK(near(dn->submobjects[0]->fill_color.r, dn->fill_color.r, 1e-9) && near(dn->submobjects[0]->fill_color.g, dn->fill_color.g, 1e-9));
            auto sp = SampleSpace();
            sample_space_divide(*sp, {0.33333, 0.33333, 0.33333}, 1, {parse_color("BLUE")}, DOWN);
            CHECK(!sp->submobjects.empty() && sp->submobjects.back()->submobjects.size() == 3);
            Project pr; EvalInfo info;
            auto [ok, sc] = from_py("        i = Integer(2.7)\n        j = Integer(0)\n        j.set_value(i.get_value() * 2)\n        self.add(i, j)\n", pr, info, 0);
            CHECK(ok && info.objects["j"] && near(info.objects["j"]->attrs["number"], 6, 1e-9));
        }
        {   // BarChart: x_axis_config font_size, bars, c2p
            Project pr; EvalInfo info;
            auto [ok, sc] = from_py("        c = BarChart(values=[3, 5, 2], bar_names=[\"a\", \"b\", \"c\"], x_axis_config={\"font_size\": 48, \"line_to_number_buff\": 0.5})\n"
                                    "        c0 = BarChart(values=[3, 5, 2], bar_names=[\"a\", \"b\", \"c\"])\n"
                                    "        c.bars[0].set_color(GREEN)\n        self.add(c, c0)\n", pr, info, 0);
            CHECK(ok && info.warnings.empty());
            auto c = info.objects["c"], c0 = info.objects["c0"];
            auto la = c->submobjects[1]->submobjects.back()->submobjects[0], lb = c0->submobjects[1]->submobjects.back()->submobjects[0];
            CHECK(la->height() > lb->height() * 1.5 && c->submobjects[0]->attrs.count("is_bars"));
            CHECK(near(c->submobjects[0]->submobjects[0]->fill_color.g, parse_color("GREEN").g, 1e-6));
        }
        {   // SampleSpace: space[i] is a part of the division, scalar and np.array p_list, add_title, braces and labels
            Project pr; EvalInfo info;
            auto [ok, sc] = from_py("        b = SampleSpace(width=2, height=2)\n        b.divide_horizontally(0.3)\n        b[0].set_color(RED)\n"
                                    "        t = SampleSpace()\n        t.divide_vertically(p_list=np.array([0.37, 0.13, 0.5]), colors=[BLACK, WHITE, GRAY], vect=RIGHT)\n"
                                    "        t.add_title(\"x\")\n        bl = t.get_top_braces_and_labels([\"a\", \"b\", \"c\"])\n"
                                    "        self.add(b, t, bl)\n", pr, info, 0);
            CHECK(ok && info.warnings.empty());
            auto b = info.objects["b"], t = info.objects["t"], bl = info.objects["bl"];
            CHECK(b && b->submobjects.size() == 1 && b->submobjects[0]->submobjects.size() == 2);
            CHECK(near(b->submobjects[0]->submobjects[0]->fill_color.r, parse_color("RED").r, 1e-6) &&
                  near(b->fill_color.r, parse_color("GRAY_D").r, 1e-6));  // only the part is red
            CHECK(t && t->submobjects.size() == 2 && t->submobjects[0]->submobjects.size() == 3);
            CHECK(bl && bl->submobjects.size() == 2 && bl->submobjects[0]->submobjects.size() == 3);
        }
        {   // ComplexValueTracker holds (re, im); set_value(3+2j); the animation moves both
            Project pr; EvalInfo info;
            auto [ok, sc] = from_py("        tr = ComplexValueTracker(-2+1j)\n        self.add(tr)\n        self.play(tr.animate.set_value(3+2j), run_time=1)\n", pr, info, 0);
            CHECK(ok && info.warnings.empty());
            CHECK(near(info.objects["tr"]->points[0].x, -2, 1e-9) && near(info.objects["tr"]->points[0].y, 1, 1e-9));
            EvalInfo info2;
            evaluate(pr, 1.0, &info2);
            CHECK(near(info2.objects["tr"]->points[0].x, 3, 1e-6) && near(info2.objects["tr"]->points[0].y, 2, 1e-6));
        }
    }

    // animations audit: ';' statements, Rotate about_edge, rate functions as calls, space_ops in lambdas, TracedPath callables, PGroup,
    // image arrays and blends, vector field helpers, camera items
    {
        auto from_py = [](const std::string& body, Project& pr, EvalInfo& info, double t, const std::string& base = "Scene") {
            std::string code = "from manim import *\nclass G(" + base + "):\n    def construct(self):\n" + body;
            std::vector<std::string> kept;
            bool ok = Project::from_python(code, pr, &kept);
            Scene sc;
            if (ok) sc = evaluate(pr, t, &info);
            return std::make_pair(ok && kept.empty(), sc);
        };
        {   // a = Dot(); b = Dot() is two statements
            Project pr; EvalInfo info;
            auto [ok, sc] = from_py("        a = Dot(LEFT*3); b = Dot(RIGHT*3)\n        self.add(a, b)\n", pr, info, 0);
            CHECK(ok && info.warnings.empty() && info.objects.count("a") && info.objects.count("b"));
            CHECK(info.objects["b"] && near(info.objects["b"]->get_center().x, 3, 1e-6));
        }
        {   // Rotate ignores about_edge (it rotates about the centre), Rotating honours it
            Project pr; EvalInfo info;
            auto [ok, sc] = from_py("        s = Square().shift(LEFT*2)\n        self.add(s)\n        self.play(Rotate(s, angle=PI/2, about_edge=LEFT), run_time=1)\n", pr, info, 1.0);
            CHECK(ok && info.objects["s"] && near(info.objects["s"]->get_center().x, -2, 1e-6));
            Project pr2; EvalInfo info2;
            auto [ok2, sc2] = from_py("        s = Square().shift(LEFT*2)\n        self.add(s)\n        self.play(Rotating(s, angle=PI/2, about_edge=LEFT, run_time=1))\n", pr2, info2, 1.0);
            CHECK(ok2 && info2.objects["s"] && near(info2.objects["s"]->get_center().x, -3, 1e-6) && near(info2.objects["s"]->get_center().y, 1, 1e-6));
        }
        {   // rate functions with their own parameters, squish_rate_func(...) as rate_func
            CHECK(near(rate_func_by_name("lambda t: there_and_back_with_pause(t, 0.5)")(0.5), 1, 1e-9));
            CHECK(near(rate_func_by_name("lambda t: there_and_back_with_pause(t, 0.5)")(0.1), smooth(0.4), 1e-9));  // a = 2 / (1 - 0.5) = 4
            CHECK(near(rate_func_by_name("lambda t: smooth(t, 5)")(0.25), smooth(0.25, 5), 1e-9));
            Project pr; EvalInfo info;
            auto [ok, sc] = from_py("        s = Square()\n        self.add(s)\n        self.play(s.animate.shift(RIGHT*2), rate_func=squish_rate_func(smooth, 0.2, 0.8), run_time=1)\n", pr, info, 0.1);
            CHECK(ok && near(info.objects["s"]->get_center().x, 0, 1e-9));
            EvalInfo info2;
            evaluate(pr, 0.5, &info2);
            CHECK(near(info2.objects["s"]->get_center().x, 1, 1e-6));
            Project pr3; EvalInfo info3;
            auto [ok3, sc3] = from_py("        s = Square()\n        self.add(s)\n        self.play(s.animate.shift(RIGHT*2), rate_func=not_quite_there(linear, 0.5), run_time=1)\n", pr3, info3, 1.0);
            CHECK(ok3 && near(info3.objects["s"]->get_center().x, 1, 1e-6));
        }
        {   // space_ops in lambdas
            CHECK(approx(Lambda("lambda t: rotate_vector(RIGHT*2, t)").point(PI / 2), Vec3(0, 2, 0), 1e-9));
            CHECK(approx(Lambda("lambda t: midpoint(UP, DOWN * 3)").point(0), Vec3(0, -1, 0), 1e-9));
            CHECK(near(Lambda("lambda t: angle_of_vector(UP)").number(0), PI / 2, 1e-9));
            CHECK(approx(Lambda("lambda t: complex_to_R3(1 + 2j)").point(0), Vec3(1, 2, 0), 1e-9));
            CHECK(approx(Lambda("lambda t: interpolate(LEFT, RIGHT, t)").point(0.75), Vec3(0.5, 0, 0), 1e-9));
            CHECK(approx(rotate_vec(RIGHT, PI / 2, ORIGIN), RIGHT, 1e-12));  // a zero axis: the identity
        }
        {   // TracedPath(lambda: d.get_center() + UP), lambda: np.array([tr.get_value(), 1, 0])
            Project pr; EvalInfo info;
            auto [ok, sc] = from_py("        d = Dot(LEFT*3)\n        t1 = TracedPath(lambda: d.get_center() + UP)\n        tr = ValueTracker(0)\n"
                                    "        t3 = TracedPath(lambda: np.array([tr.get_value(), 1, 0]))\n        self.add(d, t1, tr, t3)\n"
                                    "        self.play(d.animate.shift(RIGHT*3), tr.animate.set_value(2), rate_func=linear)\n", pr, info, 1.0);
            CHECK(ok && info.warnings.empty());
            auto t1 = info.objects["t1"], t3 = info.objects["t3"];
            CHECK(t1 && !t1->points.empty() && near(t1->points.front().y, 1, 1e-6) && near(t1->points.front().x, -3, 1e-6) && near(t1->points.back().x, 0, 1e-2));
            CHECK(t3 && !t3->points.empty() && near(t3->points.front().y, 1, 1e-6) && near(t3->points.back().x, 2, 1e-2));
        }
        {   // PGroup(p1, p2)
            Project pr; EvalInfo info;
            auto [ok, sc] = from_py("        p1 = Dot(LEFT)\n        p2 = Dot(RIGHT)\n        pl = PGroup(p1, p2)\n        self.add(pl)\n", pr, info, 0);
            CHECK(ok && info.objects["pl"] && info.objects["pl"]->type_name == "PGroup" && info.objects["pl"]->submobjects.size() == 2);
        }
        {   // ImageMobject(np.uint8([[...]])), Transform between two images blends the pixels
            Project pr; EvalInfo info;
            auto [ok, sc] = from_py("        a = ImageMobject(np.uint8([[0, 0], [0, 0]]))\n        b = ImageMobject(np.uint8([[200, 200], [200, 200]]))\n"
                                    "        self.add(a)\n        self.play(Transform(a, b), rate_func=linear, run_time=1)\n", pr, info, 0.5);
            auto a = info.objects["a"];
            CHECK(ok && a && a->image && a->image->width == 2 && a->image->height == 2);
            CHECK(a && a->image && std::abs((int)a->image->pixels[0] - 100) <= 1 && a->image->pixels[3] == 255);
            EvalInfo info2;
            evaluate(pr, 1.0, &info2);
            CHECK(info2.objects["a"]->image && std::abs((int)info2.objects["a"]->image->pixels[0] - 200) <= 1);
            auto grey = ImageMobjectFromData(info2.objects["a"]->image);
            CHECK(grey->image && grey->type_name == "ImageMobject");
        }
        {   // vector fields: nudge, get_nudge_updater, z_range, vector_config, def with tuple unpacking, scale_func
            Project pr; EvalInfo info;
            auto [ok, sc] = from_py("        vf = ArrowVectorField(lambda pos: np.array([1, 0, 0]))\n        dot = Dot()\n        vf.nudge(dot, 2, 4)\n"
                                    "        dot2 = Dot()\n        dot2.add_updater(vf.get_nudge_updater())\n        self.add(vf, dot, dot2)\n        self.wait(1)\n", pr, info, 1.0);
            CHECK(ok && info.objects["dot"] && near(info.objects["dot"]->get_center().x, 2, 1e-6));
            CHECK(info.objects["dot2"] && near(info.objects["dot2"]->get_center().x, 1, 0.05));
            Project pr2; EvalInfo info2;
            auto [ok2, sc2] = from_py("        vf = ArrowVectorField(lambda p: RIGHT, x_range=[-1, 1, 1], y_range=[-1, 1, 1], z_range=[-1, 1, 1], vector_config={\"stroke_width\": 2})\n        self.add(vf)\n", pr2, info2, 0);
            CHECK(ok2 && info2.objects["vf"] && info2.objects["vf"]->submobjects.size() == 27);
            CHECK(ok2 && info2.objects["vf"] && info2.objects["vf"]->submobjects[0]->submobjects.size() > 0);
            Project pr3; EvalInfo info3;
            auto [ok3, sc3] = from_py("        def field(pos):\n            x, y, z = pos\n            return np.array([-y, x, 0])\n"
                                      "        vf = ArrowVectorField(field, x_range=[-1, 1, 1], y_range=[-1, 1, 1])\n        dot = Dot(RIGHT)\n        vf.nudge(dot, 0.5, 1)\n        self.add(vf, dot)\n", pr3, info3, 0);
            CHECK(ok3 && info3.warnings.empty() && info3.objects["dot"] && info3.objects["dot"]->get_center().y > 0.3);
            Project pr4; EvalInfo info4;
            auto [ok4, sc4] = from_py("        f = lambda pos: np.array([pos[0], 0, 0])\n        g = VectorField.scale_func(f, 0.5)\n        vf = ArrowVectorField(g)\n"
                                      "        dot = Dot(RIGHT*2)\n        vf.nudge(dot, 1, 1)\n        self.add(vf, dot)\n", pr4, info4, 0);
            CHECK(ok4 && info4.objects["dot"] && near(info4.objects["dot"]->get_center().x, 2 + 1.0 + 0.5 * 1.0 / 2 * 1, 0.5));  // f(2 * 0.5) = 1: about 3
            // np.arange of the ranges has no 1e-9 allowance: (6 + 0.3 + 6) / 0.3 is 41.00000000000001, so 42 values
            auto sl = StreamLines([] { FieldConfig c; c.func = "lambda pos: np.array([0, 0, 0])"; c.x_range = {-6, 6, 0.3}; c.y_range = {0, 0, 1}; return c; }());
            CHECK(sl->submobjects.size() == 42);
        }
        {   // NumberPlane / ComplexPlane / PolarPlane are NOT made smooth after apply_function (Manim 0.22.1: VMobject.__init__ resets
            // make_smooth_after_applying_functions to False); the numbers are Manim's
            auto plane = NumberPlane();
            plane->apply_function([](const Vec3& p) { return Vec3(p.x, p.y + 0.3 * std::sin(p.x), p.z); });
            auto& line = plane->submobjects[1]->submobjects[0];
            CHECK(line->points.size() >= 4 && approx(line->points[0], Vec3(-7.11111111, -0.22095899, 0), 1e-6) && approx(line->points[1], Vec3(-2.37037037, 0.76550402, 0), 1e-6));
        }
        {   // camera.auto_zoom(animate=False) at once, activate_zooming(animate=True): the display comes with the second play
            Project pr; EvalInfo info;
            auto [ok, sc] = from_py("        s = Square().shift(RIGHT*3)\n        self.add(s)\n        self.camera.auto_zoom(s, margin=1, animate=False)\n        self.wait()\n",
                                    pr, info, 0.5, "MovingCameraScene");
            auto fr = info.objects["frame"];
            CHECK(ok && fr && near(fr->get_center().x, 3, 1e-6) && near(fr->height(), 3, 1e-6));
            Project pz; EvalInfo iz;
            auto [okz, scz] = from_py("        d = Dot(LEFT*2)\n        self.add(d)\n        self.activate_zooming(animate=True)\n        self.wait()\n", pz, iz, 1.0, "ZoomedScene");
            CHECK(okz && std::find(iz.visible.begin(), iz.visible.end(), "zoomed_frame") != iz.visible.end() &&
                  std::find(iz.visible.begin(), iz.visible.end(), "zoomed_display") == iz.visible.end());
            EvalInfo iz2;
            evaluate(pz, 2.5, &iz2);
            CHECK(std::find(iz2.visible.begin(), iz2.visible.end(), "zoomed_display") != iz2.visible.end());
            std::string py = pz.to_python();
            CHECK(py.find("activate_zooming(animate=True)") != std::string::npos && py.find("get_zoom_in_animation") == std::string::npos);
        }
        {   // LinearTransformationScene keeps its base class in the export
            Project pr;
            std::vector<std::string> notes;
            CHECK(Project::from_python("from manim import *\nclass S(LinearTransformationScene):\n    def construct(self):\n        self.apply_matrix([[1, 2], [2, 1]])\n", pr, &notes));
            CHECK(pr.scene_base == "LinearTransformationScene" && pr.to_python().find("class S(LinearTransformationScene)") != std::string::npos);
        }
    }

    // scene-removal audit: low items of transform / scene / creation-fading-growing
    {
        auto from_py = [](const std::string& body, Project& pr, EvalInfo& info, double t, std::vector<std::string>* notes = nullptr) {
            std::string code = "from manim import *\nclass G(Scene):\n    def construct(self):\n" + body;
            std::vector<std::string> kept;
            bool ok = Project::from_python(code, pr, notes ? notes : &kept);
            Scene sc;
            if (ok) sc = evaluate(pr, t, &info);
            return std::make_pair(ok && (notes ? true : kept.empty()), sc);
        };
        // draw order: the index of the top-level mobject of the scene that has the object in its family
        auto index_of = [](const Scene& sc, const EvalInfo& info, const std::string& id) {
            auto o = info.objects.find(id);
            if (o == info.objects.end()) return -1;
            for (size_t i = 0; i < sc.mobjects.size(); ++i)
                for (auto* f : sc.mobjects[i]->family()) if (f == o->second.get()) return (int)i;
            return -1;
        };
        {   // TypeWithCursor(leave_cursor_on=False): finish() ends with cursor.set_opacity(1)
            Project pr; EvalInfo info;
            auto [ok, sc] = from_py("        t = Text(\"ab\")\n        cursor = Rectangle(height=0.3, width=0.05, fill_opacity=1)\n"
                                    "        self.play(TypeWithCursor(t, cursor, leave_cursor_on=False))\n", pr, info, 5.0);
            CHECK(ok && info.objects["cursor"] && info.objects["cursor"]->fill_opacity > 0.9);
        }
        {   // ApplyMethod(s.set_fill, RED, {"opacity": 0.5}): the trailing dict is the keyword arguments
            Project pr; EvalInfo info;
            auto [ok, sc] = from_py("        s = Square()\n        self.add(s)\n        self.play(ApplyMethod(s.set_fill, RED, {\"opacity\": 0.5}))\n", pr, info, 1.0);
            CHECK(ok && info.warnings.empty() && info.objects["s"] && near(info.objects["s"]->fill_opacity, 0.5, 1e-6));
        }
        {   // ApplyPointwiseFunctionToCenter raises in Manim (TypeError)
            Project pr; EvalInfo info;
            from_py("        s = Square()\n        self.add(s)\n        self.play(ApplyPointwiseFunctionToCenter(lambda p: p + UP, s))\n", pr, info, 1.0);
            bool found = false;
            for (auto& w : info.warnings) found |= w.find("TypeError") != std::string::npos;
            CHECK(found);
        }
        {   // CyclicReplace(MathTex): Group(m), a cycle of one, nothing moves; Swap of two mobjects: the temporary Group is added on top
            Project pr; EvalInfo info;
            auto [ok, sc] = from_py("        t = MathTex(\"a\", \"b\", \"c\")\n        self.add(t)\n        self.play(CyclicReplace(t))\n", pr, info, 0.5);
            CHECK(ok && info.objects["t"]);
            EvalInfo i0;
            evaluate(pr, 0.0, &i0);
            CHECK(info.objects["t"] && i0.objects["t"] && near(info.objects["t"]->submobjects[0]->get_center().x, i0.objects["t"]->submobjects[0]->get_center().x, 1e-6));
            Project p2; EvalInfo i2;
            auto [ok2, sc2] = from_py("        a = Square().shift(LEFT)\n        b = Square().shift(RIGHT)\n        c = Circle().scale(2)\n        self.add(a, b, c)\n"
                                      "        self.play(Swap(a, b))\n", p2, i2, 0.5);
            CHECK(ok2 && index_of(sc2, i2, "c") >= 0 && index_of(sc2, i2, "c") < index_of(sc2, i2, "a") && index_of(sc2, i2, "c") < index_of(sc2, i2, "b"));
        }
        {   // TransformFromCopy(a, b, path_arc=PI/2) is Transform(b, a) played backwards: at alpha 0.5 b is at (0, +1.24)
            Project pr; EvalInfo info;
            auto [ok, sc] = from_py("        a = Dot(LEFT*3)\n        b = Dot(RIGHT*3)\n        self.add(a)\n"
                                    "        self.play(TransformFromCopy(a, b, path_arc=PI/2), rate_func=linear)\n", pr, info, 0.5);
            CHECK(ok && info.objects["b"] && near(info.objects["b"]->get_center().x, 0, 1e-6) && near(info.objects["b"]->get_center().y, 1.2426, 1e-3));
            CHECK(info.objects["a"] && near(info.objects["a"]->get_center().x, -3, 1e-6));
            EvalInfo i1;
            evaluate(pr, 1.0, &i1);
            CHECK(i1.objects["b"] && near(i1.objects["b"]->get_center().x, 3, 1e-6) && i1.objects["a"] && near(i1.objects["a"]->get_center().x, -3, 1e-6));
        }
        {   // ShowSubmobjectsOneByOne([a, b]): any iterable
            Project pr; EvalInfo info;
            auto [ok, sc] = from_py("        x = Circle()\n        y = Square()\n        self.play(ShowSubmobjectsOneByOne([x, y]))\n", pr, info, 0.75);
            CHECK(ok && info.warnings.empty() && info.objects["x"] && info.objects["y"] && info.objects["x"]->stroke_opacity < 0.01 && info.objects["y"]->stroke_opacity > 0.99);
        }
        {   // a wait is a static frame unless a time-based updater (one that takes dt), frozen_frame=False or a stop_condition says otherwise
            Project pr; EvalInfo info;
            auto [ok, sc] = from_py("        d = Dot()\n        d.add_updater(lambda m: m.shift(RIGHT*0.1))\n        self.add(d)\n        self.wait(1)\n", pr, info, 1.0);
            CHECK(ok && info.objects["d"] && near(info.objects["d"]->get_center().x, 0, 1e-6));
            Project p2; EvalInfo i2;
            auto [ok2, sc2] = from_py("        d = Dot()\n        d.add_updater(lambda m: m.shift(RIGHT*0.1))\n        self.add(d)\n        self.wait(1, frozen_frame=False)\n", p2, i2, 1.0);
            CHECK(ok2 && i2.objects["d"] && i2.objects["d"]->get_center().x > 0.5);
            Project p3; EvalInfo i3;
            auto [ok3, sc3] = from_py("        d = Dot()\n        d.add_updater(lambda m: m.shift(RIGHT*0.1))\n        e = Dot()\n        e.add_updater(lambda m, dt: m.shift(dt*RIGHT))\n"
                                      "        self.add(d, e)\n        self.wait(1)\n", p3, i3, 1.0);
            CHECK(ok3 && i3.objects["d"] && i3.objects["d"]->get_center().x > 0.5 && near(i3.objects["e"]->get_center().x, 1, 0.05));
        }
        {   // Succession: ShowIncreasingSubsets hides its members when it is constructed, so they are hidden while the first child plays
            Project pr; EvalInfo info;
            auto [ok, sc] = from_py("        g = VGroup(Dot(), Dot())\n        t1 = Text(\"hi\")\n        self.add(g)\n"
                                    "        self.play(Succession(AddTextLetterByLetter(t1), ShowIncreasingSubsets(g)))\n", pr, info, 0.1);
            CHECK(ok && info.objects["g"] && info.objects["g"]->submobjects.size() == 2 && info.objects["g"]->submobjects[0]->fill_opacity < 0.01);
        }
        {   // LaggedStart adds its Group: the animated mobjects go to the end of the scene, in animation order
            Project pr; EvalInfo info;
            auto [ok, sc] = from_py("        a = Dot()\n        b = Dot()\n        c = Dot()\n        self.add(a, b, c)\n"
                                    "        self.play(LaggedStart(a.animate.shift(UP), c.animate.shift(UP)))\n", pr, info, 0.1);
            CHECK(ok && index_of(sc, info, "b") >= 0 && index_of(sc, info, "b") < index_of(sc, info, "a") && index_of(sc, info, "a") == index_of(sc, info, "c"));  // a and c share the Group
        }
        {   // Scene methods are not reported as typos; the frames of a step (play ceil, static wait floor)
            Project pr; EvalInfo info;
            std::vector<std::string> notes;
            auto [ok, sc] = from_py("        a = Dot()\n        self.add(a)\n        self.remove_foreground_mobjects(a)\n        self.play(a.animate.shift(UP), run_time=0.51)\n"
                                    "        self.wait(0.51)\n        self.play(a.animate.shift(UP), run_time=0.001)\n        self.wait(0.01)\n", pr, info, 0, &notes);
            bool typo = false;
            for (auto& n : notes) typo |= n.find("Did you mean") != std::string::npos;
            CHECK(ok && !typo);
            EvalInfo inf2;
            evaluate(pr, 1e9, &inf2);
            int play1 = -1, wait1 = -1, play2 = -1, wait2 = -1;
            size_t k = 0;
            for (size_t i = 0; i < pr.steps.size() && i < inf2.step_frames.size(); ++i) {
                int nf = inf2.step_frames[i];
                if (pr.steps[i].kind == StepKind::Play) { (play1 < 0 ? play1 : play2) = nf; ++k; }
                if (pr.steps[i].kind == StepKind::Wait) (wait1 < 0 ? wait1 : wait2) = nf;
            }
            CHECK(play1 == (int)std::ceil(0.51 * pr.fps - 1e-6) && wait1 == (int)std::floor(0.51 * pr.fps + 1e-6) && play2 == 1 && wait2 == 1);  // (wait(0.01): validate_run_time makes it one frame)
        }
    }

    // mobject-core audit (low items): VectorizedPoint size, insert / update / .always, copy() keeps target, camera tolerance,
    // 8-digit hex alpha, own-only get_color, point_from_proportion limits, CurvesAsSubmobjects, DashedVMobject, add_updater index
    {
        auto vp = VectorizedPoint(UP);
        CHECK(near(vp->width(), 0.01, 1e-9) && near(vp->height(), 0.01, 1e-9));
        CHECK(near(VectorizedPoint(UP, 0.5, 0.25)->height(), 0.25, 1e-9));
        // get_color: the mobject's own colours only
        auto g = VGroup({Square()});
        g->submobjects[0]->set_fill(Color::from_hex("#FF0000"), 1);
        CHECK(g->get_color().r > 0.9 && g->get_color().g > 0.9);  // the group's own (white) stroke: no fill of its own
        // copy() deep-copies target and saved_state
        auto a = Square();
        a->target = a->copy();
        auto b = a->copy();
        b->target->shift(UP * 2);
        CHECK(near(a->target->get_center().y, 0, 1e-9) && near(b->target->get_center().y, 2, 1e-9));
        // CurvesAsSubmobjects: proportion along the chained arc lengths
        auto line = Line(LEFT * 2, RIGHT * 2);
        auto cs = CurvesAsSubmobjects(*line);
        CHECK(near(cs->point_from_proportion(0.5).x, 0, 1e-6) && near(cs->point_from_proportion(1).x, 2, 1e-6));
        // DashedVMobject of a mobject without points is an error, z_index of the source is kept
        bool threw = false;
        try { DashedVMobject(*VGroup(), 15, 0.5, 0, false); } catch (std::exception&) { threw = true; }
        CHECK(threw);
        auto cz = Circle();
        cz->z_index = 2;
        auto dz = DashedVMobject(*cz, 15, 0.5, 0, false);
        CHECK(!dz->submobjects.empty() && near(dz->submobjects[0]->z_index, 2));
        // the camera joins curves whose ends differ by 2e-5 at x = 3 (1e-6 + 1e-5 * 3), the 3D norm test does not
        VMobject two;
        two.points = {{2, 0, 0}, {2, 1, 0}, {3, 1, 0}, {3, 0, 0}, {3.00002, 0, 0}, {3, -1, 0}, {2, -1, 0}, {2, 0, 0}};
        CHECK(two.subpaths(false).size() == 2 && two.subpaths(true).size() == 1);
        CHECK(approx2d_rel({3, 0, 0}, {3.00002, 0, 5}) && !approx2d_rel({3, 0, 0}, {3.001, 0, 0}));

        auto run = [](const char* src, Project& pr) { std::vector<std::string> n; return Project::from_python(src, pr, &n); };
        // Mobject.insert, mob.always.<method>, Mobject.update, a lone self.wait() keeps its second, add_updater(index=-1)
        Project p;
        CHECK(run("from manim import *\nclass T(Scene):\n    def construct(self):\n"
                  "        a = Square(); b = Circle(); c = Dot()\n        g = VGroup(a, b)\n        g.insert(0, c)\n"
                  "        d = Dot()\n        d.always.next_to(a, UP)\n        self.add(g, d)\n        self.wait()\n", p));
        CHECK(p.steps.size() == 1 && near(p.steps[0].duration, 1.0));
        EvalInfo ei;
        evaluate(p, 0.5, &ei);
        CHECK(ei.objects["g"]->submobjects.size() == 3 && ei.objects["g"]->submobjects[0] == ei.objects["c"]);
        CHECK(near(ei.objects["d"]->get_center().y, 1.0 + 0.25 + ei.objects["d"]->height() / 2, 0.01));
        CHECK(ei.warnings.empty());
        Project e;
        CHECK(run("from manim import *\nclass T(Scene):\n    def construct(self):\n        s = Square()\n        self.add(s)\n", e));
        CHECK(e.to_python().find("manimcpp: empty timeline") != std::string::npos);
        Project e2;
        CHECK(run(e.to_python().c_str(), e2) && e2.steps.empty());
        Project u;
        CHECK(run("from manim import *\nclass T(Scene):\n    def construct(self):\n"
                  "        a = Dot()\n        a.add_updater(lambda m: m.shift(UP))\n        a.add_updater(lambda m: m.shift(RIGHT), index=-1)\n"
                  "        a.update()\n        self.add(a)\n        self.wait()\n", u));
        EvalInfo ui;
        evaluate(u, 0.5, &ui);
        CHECK(ui.warnings.empty());
    }

    // arrows-tips audit leftovers: Mobject methods, Arc handles, 3D options
    {
        auto circ = Circle(1);
        double handle = (circ->points[1] - circ->points[0]).norm();  // 4 / 3 * tan(TAU / 8 / 4)
        CHECK(near(handle, 4.0 / 3.0 * std::tan(TAU / 8 / 4), 1e-9));
        bool threw = false;
        try { arc_angle_for_radius(LEFT, RIGHT, 0.5, 1.0); } catch (std::exception&) { threw = true; }
        CHECK(threw);  // ArcBetweenPoints: radius smaller than half the distance
        // Arrow3D shorter than its tip: the cone points backwards
        auto a3 = Arrow3D(ORIGIN, {0, 0.2, 0});
        CHECK(a3->submobjects.size() >= 2);
        // Line3D resolution (u, v) and Surface(should_make_jagged)
        auto l3 = Line3D(ORIGIN, {2, 2, 2}, 0.02, nullptr, 24, nullptr, 4);
        CHECK(l3->submobjects.size() >= 4 * 24);
        SurfaceConfig sc;
        sc.u_resolution = sc.v_resolution = 2;
        sc.should_make_jagged = true;
        auto sj = Surface([](double u, double v) { return Vec3(u, v, u * v * 3); }, sc);
        auto& jp = sj->submobjects[0]->points;
        CHECK(near((jp[1] - (jp[0] * (2.0 / 3) + jp[3] / 3)).norm(), 0, 1e-6));
        // Polyhedron: both directions of an edge are lines (8 for a tetrahedron), the faces follow the vertices (update_faces)
        auto tet = Tetrahedron();
        CHECK(tet->submobjects[1]->submobjects.size() == 4 + 8);
        std::string code =
            "from manim import *\n\nclass A(Scene):\n    def construct(self):\n"
            "        a = Square()\n        b = Circle().shift(RIGHT * 3)\n"
            "        c = Dot().next_to(b, UP, coor_mask=np.array([1, 0, 0]))\n"
            "        grp = VGroup(a, b)\n        c2 = VGroup(Dot(), Dot(RIGHT)).next_to(grp, UP, index_of_submobject_to_align=1)\n"
            "        c3 = Dot().move_to(point_or_mobject=b)\n"
            "        c4 = Dot().move_to(UP * 2 + RIGHT, coor_mask=np.array([0, 1, 0]))\n"
            "        d = Square().align_to(b)\n"
            "        e = Square().fade_to(BLACK, 0.5)\n"
            "        f = Square(color=GREEN).set_color(BLUE).to_original_color()\n"
            "        g = VGroup(Dot(), Dot(RIGHT * 2), Dot(RIGHT * 4)).set_colors_by_radial_gradient(ORIGIN, 4, WHITE, BLACK)\n"
            "        h = VGroup(Square(), Circle()).add_background_rectangle_to_submobjects()\n"
            "        i = Circle().apply_complex_function(lambda z: z + 1)\n"
            "        j = VGroup(Dot(LEFT), Dot(RIGHT)).space_out_submobjects(2)\n"
            "        k = Circle().repeat(2)\n"
            "        self.add(a, b, c, grp, c2, c3, c4, d, e, f, g, h, i, j, k)\n";
        Project pr;
        std::vector<std::string> notes;
        CHECK(Project::from_python(code, pr, &notes));
        CHECK(notes.empty());
        for (auto& n : notes) std::printf("note: %s\n", n.c_str());
        EvalInfo ri;
        evaluate(pr, 0.0, &ri);
        for (auto& w : ri.warnings) std::printf("warning: %s\n", w.c_str());
        CHECK(ri.warnings.empty());
        auto has = [&](const char* n) { return ri.objects.count(n) > 0; };
        if (has("c")) CHECK(near(ri.objects["c"]->get_center().x, 3, 1e-6) && near(ri.objects["c"]->get_center().y, 0, 1e-6));  // coor_mask: only x
        else CHECK(false);
        if (has("c2")) CHECK(near(ri.objects["c2"]->submobjects[1]->get_center().x, 3, 1e-6) && near(ri.objects["c2"]->submobjects[1]->get_center().y, 1.33, 1e-6));
        else CHECK(false);
        if (has("c3")) CHECK(near(ri.objects["c3"]->get_center().x, 3, 1e-6));
        else CHECK(false);
        if (has("c4")) CHECK(near(ri.objects["c4"]->get_center().x, 0, 1e-6) && near(ri.objects["c4"]->get_center().y, 2, 1e-6));
        else CHECK(false);
        if (has("d")) CHECK(near(ri.objects["d"]->get_center().x, 0, 1e-6) && near(ri.objects["d"]->get_center().y, 0, 1e-6));  // align_to(b): nothing moves
        else CHECK(false);
        if (has("e")) CHECK(near(ri.objects["e"]->stroke_color.r, 0.5, 1e-6));  // WHITE half-way to BLACK
        else CHECK(false);
        if (has("f")) CHECK(near(ri.objects["f"]->stroke_color.g, parse_color("GREEN").g, 1e-6) && near(ri.objects["f"]->stroke_color.b, parse_color("GREEN").b, 1e-6));
        else CHECK(false);
        if (has("g")) CHECK(near(ri.objects["g"]->submobjects[0]->fill_color.r, 1, 1e-6) && near(ri.objects["g"]->submobjects[2]->fill_color.r, 0, 1e-6));
        else CHECK(false);
        if (has("h")) CHECK(ri.objects["h"]->submobjects[0]->submobjects[0]->type_name == "BackgroundRectangle");
        else CHECK(false);
        if (has("i")) CHECK(near(ri.objects["i"]->get_center().x, 1, 1e-6));
        else CHECK(false);
        if (has("j")) CHECK(near(ri.objects["j"]->submobjects[1]->get_center().x, 2, 1e-6) && near(ri.objects["j"]->submobjects[0]->width(), 0.16, 1e-6));
        else CHECK(false);
        if (has("k")) CHECK(ri.objects["k"]->points.size() == 2 * 8 * 4);
        else CHECK(false);
    }

    {   // shapes-colours audit: low items
        // RoundedRectangle = Rectangle + round_corners: 8 curves, concave for a negative radius, plain for 0
        auto rr = RoundedRectangle(4, 2, 0.5), rn = RoundedRectangle(2, 1, -0.3), r0 = RoundedRectangle(4, 2, 0);
        CHECK(rr->points.size() == 8 * 4 && rn->points.size() == 8 * 4 && r0->points.size() == 4 * 4);
        CHECK(near(rr->width(), 4, 1e-6) && near(rr->height(), 2, 1e-6));
        CHECK(rn->width() > 2 - 1e-6 && near(rn->get_critical_point(UP).y, 0.5, 1e-6));  // concave corners do not grow the box
        // Star: an invalid density raises when there is no inner_radius
        bool threw = false;
        try { Star(6, 1, -1, 3, TAU / 4); } catch (std::exception&) { threw = true; }
        CHECK(threw);
        threw = false;
        try { Star(5, 1, -1, 2, TAU / 4); } catch (std::exception&) { threw = true; }
        CHECK(!threw);
        // ManimColor.to_hex truncates; a colour name that does not exist is an error; "0x" hex
        { Color half{0.5, 0.5, 0.5, 1}; CHECK(half.to_hex() == "#7F7F7F" && half.to_hex_nearest() == "#800080008000"); }
        threw = false;
        try { parse_color("NOT_A_COLOUR"); } catch (std::exception&) { threw = true; }
        CHECK(threw && near(parse_color("0xFF0000").r, 1, 1e-9) && near(parse_color("red").r, parse_color("RED").r, 1e-9));
        // BackgroundRectangle takes config.background_color
        {
            FrameConfig saved = frame_config();
            frame_config().background[0] = 1; frame_config().background[1] = 1; frame_config().background[2] = 1;
            auto sq = Square();
            auto bg = BackgroundRectangle(*sq, 0.1, 0.5);
            CHECK(near(bg->fill_color.r, 1, 1e-9) && near(bg->fill_color.g, 1, 1e-9));
            frame_config() = saved;
        }
        // Cutout reverses the hole itself
        {
            auto big = Square(4), hole = Square(1);
            auto before = hole->points;
            Cutout(*big, {hole});
            auto reversed = before;
            std::reverse(reversed.begin(), reversed.end());
            CHECK(hole->points == reversed);  // the hole runs the other way round from the shape
        }
        // boolean operations read only the mobject's own points: a VGroup is an empty path
        {
            auto g = VGroup({Circle(), Square()});
            auto tri = Triangle();
            auto u = BooleanOperation("Union", {g.get(), tri.get()});
            CHECK(u && near(u->width(), tri->width(), 1e-3) && near(u->height(), tri->height(), 1e-3));
        }
        // FullScreenRectangle(aspect_ratio=1) is frame_height high and square
        {
            auto f = FullScreenRectangle(1.0, 4);
            CHECK(near(f->height(), frame_config().height, 1e-6) && near(f->width(), f->height(), 1e-6));
        }
        // importer: constructors written inside self.add, aspect_ratio setter, ';' statements
        {
            std::string code = "from manim import *\nclass S(Scene):\n    def construct(self):\n        a = Square(); b = Circle()\n"
                               "        self.add(a, b)\n        self.add(Circle(radius=2))\n"
                               "        r = ScreenRectangle(aspect_ratio=2, height=2)\n        r.aspect_ratio = 1\n"
                               "        self.add(r, FullScreenRectangle(aspect_ratio=1))\n        self.wait()\n";
            Project pr;
            std::vector<std::string> notes;
            CHECK(Project::from_python(code, pr, &notes));
            bool code_step = false;
            for (auto& st : pr.steps) code_step |= st.kind == StepKind::Code;
            CHECK(!code_step && pr.objects.size() == 5);
            Scene sc = evaluate(pr, 0.5);
            bool found_square_screen = false, found_big = false;
            for (auto& m : sc.mobjects) {
                if (m->type_name == "ScreenRectangle" && near(m->width(), m->height(), 1e-6)) found_square_screen = true;
                if (m->type_name == "FullScreenRectangle" && near(m->width(), m->height(), 1e-6) && near(m->height(), 8, 1e-6)) found_big = true;
            }
            CHECK(found_square_screen && found_big);
        }
        // ManimBanner: the letters keep font_color when the M is recoloured
        {
            auto banner = ManimBanner(true);
            banner->submobjects[1]->set_color(parse_color("RED"));
            auto anim = ManimBannerAnim(*banner);
            CHECK(near(anim->family().back()->fill_color.r, parse_color("#ece6e2").r, 1e-6) && near(anim->family().back()->fill_color.g, parse_color("#ece6e2").g, 1e-6));
        }
        // ThreeDScene camera details: about.lower(), rates add, move_camera suspends the tracker, a finished step loses one frame
        {
            std::string code = "from manim import *\nclass C(ThreeDScene):\n    def construct(self):\n        self.set_camera_orientation(phi=70 * DEGREES, theta=0)\n"
                               "        self.begin_ambient_camera_rotation(rate=0.1, about=\"THETA\")\n        self.begin_ambient_camera_rotation(rate=0.2)\n"
                               "        self.wait(1)\n        self.move_camera(theta=1.0, run_time=2)\n        self.wait(1)\n";
            Project pr;
            CHECK(Project::from_python(code, pr));
            Scene a = evaluate(pr, 0.5), b = evaluate(pr, 1.0), c = evaluate(pr, 3.0);
            CHECK(near(a.camera.theta, 0.15, 1e-6) && near(b.camera.theta, 0.3 * (1 - 1.0 / 30), 1e-6));
            CHECK(near(c.camera.theta, 1.0, 1e-6));  // ambient suspended during the move
        }
        // SpecialThreeDScene: exponential projection, get_sphere, set_camera_to_default_position
        {
            std::string code = "from manim import *\nclass C(SpecialThreeDScene):\n    def construct(self):\n        self.set_camera_to_default_position()\n"
                               "        s = self.get_sphere(radius=1)\n        self.add(s)\n        self.wait()\n";
            Project pr;
            CHECK(Project::from_python(code, pr) && pr.special_3d);
            Scene sc = evaluate(pr, 0.5);
            CHECK(sc.camera.exponential_projection && near(sc.camera.phi, 70 * DEGREES, 1e-6) && near(sc.camera.theta, -110 * DEGREES, 1e-6));
            Camera3D flat = sc.camera;
            flat.exponential_projection = false;
            Vec3 pt{0, 0, 5};
            CHECK(sc.camera.project({1, 0, 0}).x > 0 && flat.project(pt).norm() >= 0);
            Camera3D ex; ex.on = true; ex.exponential_projection = true; ex.phi = 0; ex.theta = -PI / 2;
            CHECK(near(ex.project({1, 0, 2}).x, std::exp(2.0 / ex.focal_distance), 1e-9) && near(ex.project({1, 0, -2}).x, ex.focal_distance / (ex.focal_distance + 2), 1e-9));
        }
        // frame_center = an object: its centre
        {
            std::string code = "from manim import *\nclass C(ThreeDScene):\n    def construct(self):\n        s = Sphere().shift(2 * RIGHT)\n"
                               "        self.add(s)\n        self.set_camera_orientation(frame_center=s)\n        self.wait()\n";
            Project pr;
            CHECK(Project::from_python(code, pr));
            Scene sc = evaluate(pr, 0.5);
            CHECK(near(sc.camera.frame_center.x, 2, 1e-6));
        }
    }

    // text-tex audit: MarkupText offsets / <color> / disable_ligatures, Paragraph lines, glyph closing curve, special strings
    {
        auto g = MarkupText("<gradient from=\"RED\" to=\"BLUE\" offset=\"0,1\">abcd</gradient>");
        CHECK(g->submobjects.size() == 4 && g->submobjects[0]->fill_color.to_hex() != g->submobjects[3]->fill_color.to_hex());  // chars [0,3)
        auto c = MarkupText("<color col=\"RED\">ab</color>cd");
        CHECK(c->submobjects.size() == 4 && c->submobjects[0]->fill_color.to_hex() == C("RED").to_hex() && c->submobjects[3]->fill_color.to_hex() != C("RED").to_hex());
        auto p = Paragraph({"ab", "", "cd", ""});
        CHECK(p->submobjects.size() == 4 && p->submobjects[3]->submobjects.empty() && p->submobjects[2]->submobjects.size() == 2);
        auto pl = Paragraph({"a b", "c"}, "", 48, "", "NORMAL", "NORMAL", -1, true);
        CHECK(pl->submobjects.size() == 2 && pl->submobjects[0]->submobjects.size() == 3 && pl->submobjects[1]->submobjects.size() == 1);
        auto l = Text("l");  // each contour ends with Manim's closing curve, a zero-length one when it was closed already
        CHECK(!l->submobjects.empty() && l->submobjects[0]->points.size() % 4 == 0);
        auto& lp = l->submobjects[0]->points;
        CHECK(lp.size() >= 8 && lp[lp.size() - 1].x == lp[lp.size() - 4].x && lp[lp.size() - 1].y == lp[lp.size() - 4].y);
    }
    {
        Project pr;
        CHECK(Project::from_python("from manim import *\nclass C(Scene):\n    def construct(self):\n        a = MathTex(1, \"+\", 2.5)\n"
                                   "        b = MathTex(\"x + y\", substrings_to_isolate=\"xy\")\n        c = Tex(\"a\", tex_environment=None)\n        self.add(a, b, c)\n", pr));
        CHECK(pr.objects.size() == 3);
        if (pr.objects.size() == 3) {
            auto& pa = pr.objects[0].params;
            CHECK(pa["tex_strings"].is_array() && pa["tex_strings"].size() == 3 && pa["tex_strings"][0] == "1" && pa["tex_strings"][2] == "2.5");
            CHECK(pr.objects[1].params["substrings_to_isolate"].is_array() && pr.objects[1].params["substrings_to_isolate"].size() == 2);
            CHECK(pr.objects[2].params["tex_environment"].is_string() && pr.objects[2].params["tex_environment"].get<std::string>().empty());
        }
    }

    // animations audit (other-animations, image-points-fields, moving-zoomed-camera, indication, bezier): the low items
    {
        // PMobject / Point / ImageMobject.set_color / Group.set_opacity / Indicate(.., rate_func) / TracedPath(stroke_opacity=[0, 1])
        const char* code = "from manim import *\nclass C(Scene):\n    def construct(self):\n        t = Square()\n"
                           "        pc = PointCloudDot(density=10, radius=1).thin_out(2)\n        full = PointCloudDot(density=10, radius=1)\n"
                           "        pt = Point(location=[1, 1, 0], color=RED)\n        im = ImageMobject(np.uint8([[0, 100], [255, 0]]))\n"
                           "        im.set_color(RED)\n        g = Group(ImageMobject(np.uint8([[0, 100], [255, 0]])), Square())\n        g.set_opacity(0.3)\n"
                           "        d = Dot(LEFT)\n        d.add_updater(lambda m: m.set_color(RED if m.get_center()[0] > 0.3 else BLUE))\n        h = Dot(LEFT)\n        h.add_updater(lambda m: m.set_color(RED if m.get_center()[1] > 0.3 else BLUE))\n"
                           "        tp = TracedPath(d.get_center, stroke_opacity=[0, 1])\n"
                           "        self.add(t, pc, full, pt, im, g, d, h, tp)\n        self.play(Indicate(t, 1.5, RED, linear))\n"
                           "        self.play(FadeOut(pc))\n        self.play(MoveAlongPath(d, Line(LEFT, RIGHT)), Homotopy(lambda x, y, z, t: (x, y + t, z), h), run_time=1)\n";
        Project pr;
        CHECK(Project::from_python(code, pr));
        EvalInfo info;
        evaluate(pr, 0.5, &info);
        auto pt = info.objects["pt"];
        CHECK(pt && pt->point_cloud && pt->points.size() == 1 && near(pt->stroke_width, 4) && near(pt->stroke_color.r, parse_color("RED").r, 1e-6));
        CHECK(info.objects["pc"]->point_cloud && info.objects["pc"]->points.size() == (info.objects["full"]->points.size() + 1) / 2);  // thin_out(2)
        auto im = info.objects["im"];
        CHECK(im && im->image && im->image->pixels.size() == 16 && im->image->pixels[2] == 252 && im->image->pixels[0] == 85 && im->image->pixels[3] == 255);  // tinted red
        auto g = info.objects["g"];
        CHECK(g && g->submobjects.size() == 2 && near(g->submobjects[1]->stroke_opacity, 1) && near(g->submobjects[0]->fill_opacity, 1));  // Group.set_opacity does nothing
        CHECK(pr.steps[0].anims[0].params.value("rate_func", "") == "linear");  // Indicate's fourth positional
        evaluate(pr, 1.5, &info);
        CHECK(info.objects["pc"]->point_cloud && near(info.objects["pc"]->stroke_opacity, 1));  // FadeOut does not fade a point cloud: the fade is a no-op
        evaluate(pr, 2.8, &info);
        CHECK(near(info.objects["d"]->stroke_color.r, parse_color("RED").r, 1e-6) && near(info.objects["d"]->stroke_color.g, parse_color("RED").g, 1e-6));  // MoveAlongPath keeps the updaters
        CHECK(!near(info.objects["h"]->stroke_color.g, parse_color("RED").g, 1e-6));  // Homotopy suspends them
        CHECK(info.objects["tp"]->stroke_opacities.size() == 2);
        // per-point colours and the point cloud methods
        auto cloud = PointCloudDot(ORIGIN, 1, 4, 10);
        size_t n = cloud->points.size();
        cloud->point_colors.assign(n, parse_color("RED"));
        auto cc = cloud->copy();
        CHECK(cc->point_colors.size() == n);
    }
    {
        // Circumscribe is a Succession (the user's rate_func goes there, the flash keeps smooth); FocusOn follows a Mobject; Homotopy maps every point
        auto sq = Square();
        auto c = Circumscribe(sq, 0.1, parse_color("YELLOW"), 0.3, 4, false, false, false, 1);
        CHECK(dynamic_cast<Succession*>(c.get()) != nullptr);
        auto dot = Dot(ORIGIN);
        auto f = FocusOn(ORIGIN, 0.2, parse_color("GREY"), dot);
        f->begin();
        dot->shift(RIGHT * 3);
        f->interpolate(1.0);
        CHECK(near(f->mobject->get_center().x, 3, 1e-6));
        auto vp = VectorizedPoint(ORIGIN);
        Homotopy h(vp, [](const Vec3& p, double t) { return Vec3(p.x, p.y + t, p.z); });
        h.rate_func = linear;
        h.begin();
        h.interpolate(0.5);
        CHECK(near(vp->points[0].y, 0.5, 1e-9));
        // zero axis falls back to OUT in the path functions; a two-curve loop is smoothed as a closed curve
        auto p1 = path_along_arc(PI / 2, ORIGIN), p2 = path_along_arc(PI / 2, OUT);
        CHECK(p1 && p2 && approx(p1(UP, RIGHT, 0.5), p2(UP, RIGHT, 0.5), 1e-9));
        auto loop = VMobject::make("VMobject");
        loop->set_points_as_corners({UP + LEFT, DOWN + RIGHT, UP + LEFT});
        loop->make_smooth();
        CHECK(loop->points.size() == 8 && approx(loop->points.front(), loop->points.back(), 1e-9) && std::isfinite(loop->points[1].x));
        // the Indications scene of indication.py: classes in a list, X.__name__, `A is B`
        const char* ind = "from manim import *\nclass I(Scene):\n    def construct(self):\n"
                          "        indications = [ApplyWave, Flash, Indicate]\n        names = [Tex(i.__name__).scale(3) for i in indications]\n"
                          "        self.add(names[0])\n        for i in range(len(names)):\n            if indications[i] is Flash:\n"
                          "                self.play(Flash(UP))\n            else:\n                self.play(indications[i](names[i]))\n";
        Project ip;
        CHECK(Project::from_python(ind, ip));
        bool any_code = false;
        for (auto& s : ip.steps) any_code |= s.kind == StepKind::Code;
        CHECK(!any_code && ip.steps.size() == 3);
        // MovingCamera setters and the ZoomedScene configuration
        Project cp;
        CHECK(Project::from_python("from manim import *\nclass C(ZoomedScene):\n    def __init__(self, **kwargs):\n"
                                   "        ZoomedScene.__init__(self, zoomed_camera_config={\"default_frame_stroke_color\": RED}, **kwargs)\n"
                                   "    def construct(self):\n        self.activate_zooming()\n        self.camera.frame_width = 5\n        self.wait()\n", cp));
        std::string cpy = cp.to_python();
        CHECK(cpy.find("stretch_to_fit_width(5") != std::string::npos);
        bool red_frame = false;
        for (auto& o : cp.objects) red_frame |= o.type == "ZoomedCameraFrame" && o.params.value("default_frame_stroke_color", "") == "RED";
        CHECK(red_frame);
    }

    // Near-plane clipping: a ManimCpp option (not in Manim), off by default
    {
        Project pr;
        CHECK(!pr.near_clip);
        pr.three_d = true;
        pr.near_clip = true;
        Project again = Project::from_json(pr.to_json());
        CHECK(again.near_clip && pr.to_python().find("Manim has no such option") != std::string::npos);
        EvalInfo info;
        Scene s = evaluate(pr, 0, &info);
        bool warned = false;
        for (auto& w : info.warnings) warned |= w.find("Near-plane clipping") != std::string::npos;
        CHECK(s.camera.near_clip && warned);
        pr.special_3d = true;  // exponential projection: nothing to clip
        CHECK(!evaluate(pr, 0).camera.near_clip);

        // looking down at the plane (phi 0), focal distance 2: a line that rises to z = 3 passes behind the camera
        CameraConfig cc;
        cc.pixel_width = 160; cc.pixel_height = 90;
        cc.view.on = true; cc.view.phi = 0; cc.view.focal_distance = 2;
        auto lit = [&](const std::vector<MobPtr>& mobs, bool clip) {
            Frame f(160, 90);
            cc.view.near_clip = clip;
            render_mobjects(f, mobs, cc);
            int n = 0;
            for (int i = 0; i < 160 * 90; ++i) n += f.data()[i * 4 + 1] > 40;
            return n;
        };
        auto low = Square();  // entirely in front: the same picture with and without the option
        CHECK(lit({low}, false) == lit({low}, true) && lit({low}, true) > 50);
        auto rising = Line(Vec3{-3, 0, 0}, Vec3{3, 0, 3});
        rising->stroke_color = parse_color("WHITE");
        rising->stroke_width = 8;
        CHECK(lit({rising}, true) > 20);
        auto tri = Polygon({Vec3{-3, -2, 0}, Vec3{3, -2, 3}, Vec3{0, 2, 0}});  // a filled shape cut by the plane stays filled
        tri->fill_color = parse_color("WHITE");
        tri->fill_opacity = 1;
        CHECK(lit({tri}, true) > 500);
    }

    {   // An updater Python worked out beforehand (tools/flatten_manim.py): baked('id', key) applies the row of the nearest key.
        BakedTable table;
        table.keys = {0, 0.5, 1};
        table.rows = {"(mob.set_points_as_corners([ax.c2p(0, 0), ax.c2p(1, 0)]))",
                      "(mob.set_points_as_corners([ax.c2p(0, 0), ax.c2p(1, 1), ax.c2p(2, 0)]), d.move_to(ax.c2p(1, 1)))",
                      "(mob.set_points_as_corners([ax.c2p(0, 0), ax.c2p(2, 2)]))"};
        add_baked_table("test_table", table);
        Project bp;
        CHECK(Project::from_python("from manim import *\nclass B(Scene):\n    def construct(self):\n"
                                   "        ax = Axes(x_range=[0, 4, 1], y_range=[0, 4, 1], x_length=4, y_length=4)\n"
                                   "        tr = ValueTracker(0)\n        d = Dot()\n        line = VMobject()\n"
                                   "        line.add_updater(lambda mob: (baked('test_table', tr.get_value())))\n"
                                   "        self.add(ax, line, d)\n"
                                   "        self.play(tr.animate.set_value(0.6), run_time=1, rate_func=linear)\n"
                                   "        probe = Dot(ax.x_axis.n2p(2))\n        self.add(probe)\n", bp));
        EvalInfo binfo;
        evaluate(bp, 1e18, &binfo);
        for (auto& w : binfo.warnings) std::printf("  baked: %s\n", w.c_str());
        CHECK(binfo.warnings.empty());
        auto bax = binfo.objects["ax"], bline = binfo.objects["line"], bd = binfo.objects["d"], bprobe = binfo.objects["probe"];
        CHECK(bax && bline && bd && bprobe);
        if (bax && bline && bd && bprobe) {
            CHECK(bline->points.size() == 8);  // the row of 0.5 (the nearest key to 0.6): three corners, two lines
            CHECK(approx(bline->points.back(), coords_to_point(*bax, 2, 0), 1e-9));
            CHECK(approx(bd->get_center(), coords_to_point(*bax, 1, 1), 1e-9));  // a statement on another object, read the general way
            CHECK(approx(bprobe->get_center(), coords_to_point(*bax, 2, 0), 1e-9));  // a value of a part that is named with a dot
        }
        std::string where = (std::filesystem::temp_directory_path() / ("manimcpp_test_baked_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".json")).string();
        CHECK(bp.save(where));  // the table goes into the project file
        std::ifstream saved(where);
        std::stringstream text;
        text << saved.rdbuf();
        CHECK(text.str().find("\"test_table\"") != std::string::npos);
        saved.close();
        { std::error_code ec; std::filesystem::remove(where, ec); }  // (a virus scanner may still read it)
    }

    // the video export: one evaluation that hands out every picture gives what one evaluation per frame gives
    {
        const std::string head = "from manim import *\nclass P(ThreeDScene):\n    def construct(self):\n";
        const std::string body = head +
            "        t = ValueTracker(0)\n        sq = Square()\n        d = always_redraw(lambda: Dot([t.get_value(), 1, 0]))\n"
            "        self.add(sq, d)\n        self.play(t.animate.set_value(2), run_time=0.71)\n"
            "        self.begin_ambient_camera_rotation(rate=0.3)\n        self.wait(0.4)\n        self.stop_ambient_camera_rotation()\n"
            "        g = VGroup(sq).move_to(LEFT)\n        self.wait(0.5)\n";
        Project pr;
        CHECK(Project::from_python(body, pr));
        EvalInfo all;
        evaluate(pr, 1e18, &all);
        CHECK(all.one_pass && all.step_frozen.size() == all.step_frames.size() && all.step_frozen.back());
        auto exact = [](const Vec3& a, const Vec3& b) { return a.x == b.x && a.y == b.y && a.z == b.z; };
        EvalOptions one, single;
        single.only_picture = true;
        int pictures = 0, wrong = 0;
        one.each_picture = [&](double when, Scene& s, int, const EvalInfo&) {
            ++pictures;
            Scene e = evaluate(pr, when, nullptr, single);
            bool same = s.mobjects.size() == e.mobjects.size() && s.camera.theta == e.camera.theta;
            for (size_t i = 0; same && i < e.mobjects.size(); ++i) {
                auto a = s.mobjects[i]->family(), b = e.mobjects[i]->family();
                same = a.size() == b.size();
                for (size_t k = 0; same && k < a.size(); ++k) {
                    same = a[k]->points.size() == b[k]->points.size();
                    for (size_t n = 0; same && n < a[k]->points.size(); ++n) same = exact(a[k]->points[n], b[k]->points[n]);
                }
            }
            wrong += !same;
        };
        evaluate(pr, 1e18, nullptr, one);
        CHECK(pictures == 22 + 12 + 1 && wrong == 0);

        // a group of a later step that arranges earlier objects: not before its time, and the editor knows it all the same
        for (std::string updater : {"", "        a.add_updater(lambda m: m.set_opacity(0.5))\n"}) {
            Project ar;
            CHECK(Project::from_python(head + "        a = Square()\n        b = Circle().shift(RIGHT * 3)\n" + updater +
                                       "        self.add(a, b)\n        self.play(a.animate.shift(UP))\n        self.wait(1)\n"
                                       "        g = VGroup(a, b).arrange(DOWN)\n        self.play(FadeOut(g))\n        self.wait(1)\n", ar));
            for (double t : {0.0, 0.5, 1.5, 2.5}) {
                EvalInfo full, part;
                Scene s = evaluate(ar, t, &full), q = evaluate(ar, t, &part, single);
                CHECK(s.mobjects.size() == q.mobjects.size() && near(full.total, 4, 1e-9) && full.objects.count("g"));
                for (auto id : {"a", "b"}) CHECK(exact(full.objects[id]->get_center(), part.objects[id]->get_center()));
                if (t < 2) CHECK(near(full.objects["b"]->get_center().x, 3, 1e-9));
            }
        }

        // without updaters a frame is reached in one go: an evaluation per frame. A TracedPath is an updater that takes dt
        // (TracedPath.update_path): every frame is played, the wait is not a frozen one, and one pass gives the same
        Project plain, traced;
        CHECK(Project::from_python(head + "        self.play(Create(Square()))\n", plain));
        evaluate(plain, 1e18, &all);
        CHECK(!all.one_pass);
        CHECK(Project::from_python(head + "        d = Dot()\n        p = TracedPath(d.get_center)\n        self.add(d, p)\n"
                                          "        self.play(d.animate.shift(RIGHT))\n        self.wait(1)\n", traced));
        evaluate(traced, 1e18, &all);
        CHECK(all.one_pass && !all.step_frozen.back());
        EvalOptions shared;  // (EvalOptions::traces is not used any more: the points are the same with it)
        shared.only_picture = true;
        shared.traces = std::make_shared<TraceMemo>();
        for (double t : {0.5, 1.5, 0.8}) {
            EvalInfo a, b;
            evaluate(traced, t, &a);
            evaluate(traced, t, &b, shared);
            auto &x = a.objects["p"]->points, &y = b.objects["p"]->points;
            bool same = x.size() == y.size() && !x.empty();
            for (size_t n = 0; same && n < x.size(); ++n) same = exact(x[n], y[n]);
            CHECK(same);
        }
        evaluate(traced, 1e18, &all);
        CHECK(all.objects["p"]->points.size() == 252);  // Manim 0.22.1: 60 frames, and the updates after the play, before and after the wait
    }

    // a group filled in a loop after t: the later LaggedStart over its parts counts in the total at every t, without a warning.
    // The parts are counted while always_redraw objects are there, whose names (ax) are not reported as unknown
    {
        Project late;
        std::vector<std::string> kept, typos;
        std::string err;
        CHECK(Project::from_python(
            "from manim import *\nclass A(Scene):\n    def construct(self):\n        ax = Axes()\n        t = ValueTracker(0)\n"
            "        c = always_redraw(lambda: ax.plot_line_graph([0, 1], [0, t.get_value()], add_vertex_dots=False))\n        self.add(c)\n"
            "        self.play(t.animate.set_value(1))\n        g = VGroup()\n        for i in range(3):\n            k = Dot()\n"
            "            k.shift(i * RIGHT)\n            g.add(k)\n        self.play(LaggedStart(*[FadeIn(q) for q in g], lag_ratio=0.5))\n        self.wait()\n",
            late, &kept, &err, &typos));
        CHECK(kept.empty() && typos.empty());
        for (double when : {0.0, 0.5, 1.5, 9.0}) {
            EvalInfo info;
            evaluate(late, when, &info);
            CHECK(std::abs(info.total - 4) < 1e-9 && info.warnings.empty());
        }
    }

    // FadeIn of an always_redraw object fades, alone and in a group; it is drawn again once the animation is over
    for (std::string shown : {"c", "VGroup(c)"}) {
        Project fade;
        CHECK(Project::from_python("from manim import *\nclass A(Scene):\n    def construct(self):\n        t = ValueTracker(1)\n"
                                   "        c = always_redraw(lambda: Circle(radius=t.get_value()))\n        g = " + shown + "\n"
                                   "        self.play(FadeIn(g))\n        self.play(t.animate.set_value(2))\n        self.wait()\n", fade));
        EvalInfo half, after;
        evaluate(fade, 0.5, &half);
        evaluate(fade, 2.5, &after);
        CHECK(std::abs(half.objects["c"]->stroke_opacity - 0.5) < 0.05);
        CHECK(std::abs(after.objects["c"]->stroke_opacity - 1) < 1e-9 && std::abs(after.objects["c"]->width() - 4) < 1e-6);
    }

    // a script run without Python (py_run.cpp): the text it is flattened to is flatten_manim.py's (tools/compare_flatten.py
    // compares whole scenes, where there is a Python)
    {
        const std::string script = R"PY(from manim import *
import math

INK = "#123456"

def label(text, size=20, color=INK, **kwargs):
    return Text(text, font_size=96, color=color, **kwargs).scale(size / 96)

class Pair(VGroup):
    def __init__(self, a, b, gap=1.0):
        super().__init__(a, b)
        self.gap = gap
        b.next_to(a, RIGHT, buff=gap)

class A(Scene):
    def construct(self):
        x = np.linspace(0, 2, 5)
        y = x ** 2 - 0.5
        ax = Axes(x_range=[0, 2, 1])
        dots = VGroup(*[Dot(ax.c2p(a, b)) for a, b in zip(x[1:4:2], y[y > 0])])
        pair = Pair(label(f"{y.max():.2f}", 24), *[Square()], gap=math.floor(2.7))
        t = ValueTracker(0)
        line = VMobject()
        def redraw(mob, k=2):
            v = t.get_value()
            mob.set_points_as_corners(ax.c2p(np.column_stack([x, np.clip(y * v, None, k)])))
        line.add_updater(redraw)
        ring = Circle().add_updater(lambda m: m.move_to([t.get_value(), 0, 0]))
        self.play(LaggedStart(*[FadeIn(d, shift=UP) for d in dots], lag_ratio=0.1), t.animate.set_value(1), run_time=0.1)
        if len(pair) == 2 and pair.gap == 2:
            self.play(*map(FadeOut, self.mobjects))
)PY";
        FlatScript flat;
        std::string why;
        CHECK(run_script(script, "test.py", "", flat, why));
        auto has = [&](const char* line) { return flat.code.find(std::string("        ") + line + "\n") != std::string::npos; };
        CHECK(has("axes_1 = Axes(x_range=[0, 2, 1])"));
        CHECK(has("dot_1 = Dot(axes_1.c2p(0.5, 0.5))") && has("dot_2 = Dot(axes_1.c2p(1.5, 1.75))") && has("v_group_1 = VGroup(dot_1, dot_2)") == false && has("vgroup_1 = VGroup(dot_1, dot_2)"));
        CHECK(has("text_1 = Text(\"3.50\", font_size=96, color=\"#123456\")") && has("text_1.scale(0.25)"));
        CHECK(has("square_1.next_to(text_1, [1.0, 0.0, 0.0], buff=2)"));
        CHECK(has("circle_1.add_updater(lambda mob: mob.move_to([value_tracker_1.get_value(), 0, 0]))"));
        CHECK(has("self.play(LaggedStart(FadeIn(dot_1, shift=[0.0, 1.0, 0.0]), FadeIn(dot_2, shift=[0.0, 1.0, 0.0]), lag_ratio=0.1), value_tracker_1.animate.set_value(1), run_time=0.1)"));
        CHECK(has("group_1 = Group()") && has("self.play(FadeOut(group_1), FadeOut(value_tracker_1), FadeOut(dot_1), FadeOut(dot_2))"));
        CHECK(flat.notes.empty() && flat.tables.size() == 1);
        if (!flat.tables.empty()) {
            auto& table = flat.tables[0].second;
            CHECK(table.keys.size() >= 3 && table.keys.back() == 1 && table.keys.size() == table.rows.size());
            CHECK(table.rows.back() == "(mob.set_points_as_corners([axes_1.c2p(0.0, -0.5), axes_1.c2p(0.5, -0.25), axes_1.c2p(1.0, 0.5), axes_1.c2p(1.5, 1.75), axes_1.c2p(2.0, 2.0)]))");
        }
        // what it does not know, and an error of the script: said, and left to Python
        CHECK(!run_script("from manim import *\nfrom scipy import stats\nclass A(Scene):\n    def construct(self):\n        self.add(Text(str(stats.zscore([1, 2]))))\n", "", "", flat, why) &&
              why.find("line 5") != std::string::npos && why.find("scipy") != std::string::npos);
        CHECK(!run_script("from manim import *\nclass A(Scene):\n    def construct(self):\n        x = [1, 2][5]\n", "", "", flat, why) && why.find("IndexError") != std::string::npos);
        // the camera's colour is written down (a text a script keeps on an object is not)
        CHECK(run_script("from manim import *\nclass A(Scene):\n    def construct(self):\n        self.camera.background_color = RED\n        d = Dot()\n        d.tag = \"x\"\n        self.add(d)\n", "", "", flat, why) &&
              flat.code.find("self.camera.background_color = RED") != std::string::npos && flat.code.find("tag") == std::string::npos);
        // tables made side by side; an updater that remembers its calls, for another one too, is worked out in the usual order
        for (bool remembers : {false, true}) {
            const std::string two = std::string("from manim import *\nimport numpy as np\nclass A(Scene):\n    def construct(self):\n"
                "        t = ValueTracker(0)\n        seen = []\n        a, b = Dot(), Dot()\n"
                "        def f(m):\n            v = float(np.sin(t.get_value()))\n") + (remembers ? "            seen.append(v)\n" : "") +
                "            m.move_to([v, len(seen), 0])\n"
                "        def g(m):\n            m.move_to([float(np.cos(t.get_value())), len(seen), 0])\n"
                "        a.add_updater(f)\n        b.add_updater(g)\n        self.add(a, b)\n        self.play(t.animate.set_value(1), run_time=0.5)\n";
            FlatScript made;
            CHECK(run_script(two, "", "", made, why) && made.tables.size() == 2);
            if (made.tables.size() != 2) continue;
            auto &first = made.tables[0].second, &second = made.tables[1].second;
            if (remembers) {  // called at every frame, as Manim does: the first call has one value, g sees what f added
                bool all = first.rows.size() == second.rows.size() && first.rows.size() >= 15;
                for (size_t k = 0; all && k < first.rows.size(); ++k)
                    for (auto* t : {&first, &second}) all &= t->rows[k].find(", " + std::to_string(k + 1) + ",") != std::string::npos;
                CHECK(all);
                continue;
            }
            const std::string calls = std::to_string(first.keys.size() + 1);  // (once to see what it reads, then every value)
            CHECK((first.rows.back().find(", " + calls + ",") != std::string::npos) == remembers);
            CHECK((second.rows.front().find(", " + calls + ",") != std::string::npos) == remembers);
        }
        CHECK(!run_script("from manim import *\nclass A(Scene):\n    def construct(self)\n        pass\n", "", "", flat, why));
        CHECK(!run_script("from manim import *\ndef f(n): return f(n + 1)\nclass A(Scene):\n    def construct(self):\n        f(0)\n", "", "", flat, why));
        // functions that call themselves, on a thread as in the editor (its stack is 512 KB on macOS). The importer comes before
        // the runner: it must get past them, and say so, because its note is what makes the runner start
        std::thread([&] {
            const std::string scene = "class A(Scene):\n    def construct(self):\n        self.add(Dot([f(3), 0, 0]))\n        self.wait(1)\n";
            const std::string factorial = "from manim import *\ndef f(n):\n    return 1 if n <= 1 else n * f(n - 1)\n" + scene;
            for (const std::string& text : {factorial, "from manim import *\ndef f(n):\n    return f(n + 1) + 1\n" + scene,
                                            "from manim import *\ndef g(n):\n    return f(n + 1)\ndef f(n):\n    return g(n + 1)\n" + scene,
                                            "from manim import *\ndef f(n):\n    m = n + 1\n    if m < 0:\n        return 0\n    return f(m) + 1\n" + scene}) {
                Project q;
                std::vector<std::string> said;
                Project::from_python(text, q, &said);
                CHECK(!said.empty());
                CHECK(run_script(text, "", "", flat, why) == (text == factorial));
                if (text == factorial) CHECK(flat.code.find("Dot([6, 0, 0])") != std::string::npos);
                else CHECK(why.find("very deeply") != std::string::npos);
            }
            // brackets in brackets: read up to a limit, given up (not crashed) beyond it
            for (int deep : {50, 95, 150, 1000, 20000}) {
                const std::string in = std::string((size_t)deep, '('), out((size_t)deep, ')');
                Project q;
                std::vector<std::string> said;
                Project::from_python("from manim import *\nclass A(Scene):\n    def construct(self):\n        d = Dot([" + in + "2" + out + ", 0, 0])\n        e = Dot([np.sum(" + in +
                                     "np.ones(3)" + out + "), 0, 0])\n        self.add(d, e)\n        self.wait(1)\n", q, &said);
                bool read = true;
                try { Lambda f("lambda x: " + in + "x" + out); } catch (const std::exception&) { read = false; }
                // The limits are a number of levels and an amount of stack (stack_used in core/math.h). In an optimised build the
                // number decides; a Debug build needs more stack for a level and may give up sooner, but never reads beyond it
                const bool in_brackets = run_script("from manim import *\nclass A(Scene):\n    def construct(self):\n        self.add(Dot([" + in + "2" + out + ", 0, 0]))\n", "", "", flat, why);
                const std::string signs((size_t)deep, '-');  // (here the running goes as deep as the reading)
                const bool in_signs = run_script("from manim import *\nclass A(Scene):\n    def construct(self):\n        self.add(Dot([" + signs + "2, 0, 0]))\n", "", "", flat, why);
#ifdef NDEBUG
                CHECK(read == (deep < 100));
                CHECK(in_brackets == (deep <= 50));
                CHECK(in_signs == (deep <= 50));
#else
                CHECK(!read || deep < 100);
                CHECK(!in_brackets || deep <= 50);
                CHECK(!in_signs || deep <= 50);
#endif
            }
        }).join();
    }

    // the block of a manimized script (tools/manimize.py): unpacked, and only while the text above it is unchanged
    {
        const std::string above = "from manim import *\n"
                                  "\n"
                                  "\n"
                                  "class A(Scene):\n"
                                  "    def construct(self):\n"
                                  "        t = ValueTracker(0)\n";
        const std::string block = "\n\n# >>> manimcpp: ...\n# 1 56ab800c\n"
            "# eNpdUE1vwjAM/StWLqRTqQoSFyQO/ICdNu0CVZUmZspoU5S4rAzx3+eEbTAc5eO9Zz9bOYug0WEQSziLdToJR+KH2Pm+g04524Ht\n"
            "# Dr0neNq6uHSrQoC1fImV2XLrgMPgDnTvAvlBkwzY7n6VGGqEFaxHDDK7kcTcm2oHfPVK79HL8k7UUXzumw9ku3u+UMbUw8Eo4opW\n"
            "# dY1R0PXNEmSj9mjkJI1sv9BMCQNNcqDiHak+xk4y47iZxTGjn9SP5KFVJ0lFtOJGRfgzmGU5+MHVZDtczfjNcr0bnF611qHyj0af\n"
            "# yqb5RQ6CVNP+fPX/IRO1x1PUNmUOs4qz1Zhy+Y61xr5bSjo3nUddD/6YMjabVMN7XrJwBXyUVUQRJnBVFryn80VVVZcLm7ierh6i\n"
            "# dwgRCRYu33zVn0w=\n"
            "# <<< manimcpp\n";
        std::string code, windows;
        std::vector<std::string> kept;
        CHECK(read_manimized(above + block, "", code, kept) && kept.size() == 1 && code.find("class A(Scene)") != std::string::npos);
        for (char c : above + block) windows += c == '\n' ? "\r\n" : std::string(1, c);
        CHECK(read_manimized(windows, "A", code, kept));
        CHECK(read_manimized("\xEF\xBB\xBF" + windows, "A", code, kept));
        CHECK(!read_manimized(above + "        self.wait()\n" + block, "", code, kept));
        CHECK(!read_manimized(above + block, "B", code, kept));
        CHECK(!read_manimized(above, "", code, kept));
        std::string damaged = block;
        damaged[block.size() / 2] = damaged[block.size() / 2] == 'A' ? 'B' : 'A';
        CHECK(!read_manimized(above + damaged, "", code, kept));
        Project made;
        CHECK(read_manimized(above + block, "", code, kept) && Project::from_python(code, made));
        EvalInfo info;
        evaluate(made, 1.5, &info);  // the second row: (0, 0), (1, 1.5), (2, -0.25) on the axes
        CHECK(info.warnings.empty() && info.objects["c"]->points.size() == 8);
        CHECK((info.objects["c"]->points[3] - coords_to_point(*info.objects["ax"], 1, 1.5)).norm() < 1e-9);
        CHECK((info.objects["c"]->points[7] - coords_to_point(*info.objects["ax"], 2, -0.25)).norm() < 1e-9);
        for (std::string bad : {"", "x", "\x78\x9c", "\x78\x9c\xff\xff\xff\xff\xff\xff"}) {
            bool threw = false;
            try { zlib_inflate(bad); } catch (std::exception&) { threw = true; }
            CHECK(threw);
        }
    }

    // which formulas a scene needs is found out without LaTeX: they are written down, not compiled
    {
        TexRecorder recorder(true);
        MathTex({"never_{compiled}"});
        CHECK(recorder.wanted.size() == 1 && recorder.wanted[0].what == "never_{compiled}" && recorder.wanted[0].compiler == "latex");
        {
            TexRecorder inner(false);
            MathTex({"never_{compiled}^2"});
            CHECK(inner.wanted.size() == 1 && recorder.wanted.size() == 1 && TexRecorder::current() == &inner);
        }
        CHECK(TexRecorder::current() == &recorder);
        DecimalNumber(1);
        CHECK(!recorder.digits);  // all ten digits were asked for (those that are compiled already are not written down)
    }
    CHECK(TexRecorder::current() == nullptr);

    // API-driven classes exist when the API file is present
    if (manim_api().loaded) {
        CHECK(Registry::get().mobject("MathTex") != nullptr);
        CHECK(Registry::get().animation("Circumscribe") != nullptr);
    }

    // the audit against Manim, one file per area. Each in a function of its own: in a Debug build main() would need 600 KB of stack for all
    [&] {
#include "audit/arcs.inc"
    }();
    [&] {
#include "audit/lines.inc"
    }();
    [&] {
#include "audit/polygons.inc"
    }();
    [&] {
#include "audit/mobject_place.inc"
    }();
    [&] {
#include "audit/mobject_state.inc"
    }();
    [&] {
#include "audit/vmobject.inc"
    }();
    [&] {
#include "audit/text.inc"
    }();
    [&] {
#include "audit/tex.inc"
    }();
    [&] {
#include "audit/axes.inc"
    }();
    [&] {
#include "audit/planes.inc"
    }();
    [&] {
#include "audit/graphs_data.inc"
    }();
    [&] {
#include "audit/three_d.inc"
    }();
    [&] {
#include "audit/images_points.inc"
    }();
    [&] {
#include "audit/creation.inc"
    }();
    [&] {
#include "audit/transform.inc"
    }();
    [&] {
#include "audit/indication.inc"
    }();
    [&] {
#include "audit/scene_timing.inc"
    }();
    [&] {
#include "audit/animate_updaters.inc"
    }();
    [&] {
#include "audit/cameras.inc"
    }();
    [&] {
#include "audit/renderer.inc"
    }();
    [&] {
#include "audit/utils.inc"
    }();
    [&] {
#include "audit/fast_mode.inc"
    }();
    [&] {
#include "audit/importer_runner.inc"
    }();
    [&] {
#include "audit/gallery.inc"
    }();

    std::printf(failures ? "%d test(s) failed\n" : "all tests passed\n", failures);
    return failures ? 1 : 0;
}
