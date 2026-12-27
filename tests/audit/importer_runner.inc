// Audit against Manim 0.22.1, area "importer_runner": scenes whose numbers were measured in Manim with tools/compare_scene.py.
// Included into main() of test_core.cpp; use audit_scene(body, pr, info, t, &notes) and CHECK.
{
    Project pr;
    EvalInfo info;
    std::vector<std::string> said;
    auto kept = [&] { for (auto& n : said) if (n.find("kept as Python") != std::string::npos) return true; return false; };
    // the same through the runner (py_run.cpp), which a script that computes goes through
    auto run_scene = [&](const std::string& body, double t) {
        FlatScript flat;
        std::string why;
        pr = Project();
        info = EvalInfo();
        said.clear();
        if (!run_script("from manim import *\nimport numpy as np\n\nclass A(Scene):\n    def construct(self):\n" + body, "", "", flat, why)) return false;
        if (!Project::from_python(flat.code, pr, &said)) return false;
        evaluate(pr, t, &info);
        return true;
    };
    (void)run_scene; (void)kept;

    // An updater given by name: several statements under one `if` whose condition reads the mobject. Python asks the condition
    // once; asked again after set_y(0) it would be false and v would never become 100.
    CHECK(audit_scene("        d = Dot(UP)\n        d.v = 0\n        def f(m, dt):\n            m.v += 1\n            if m.get_y() > 0.5:\n                m.set_y(0)\n                m.v = 100\n"
                      "        d.add_updater(f)\n        self.add(d)\n        self.wait(1)\n", pr, info, 0.5, &said));
    CHECK(!kept() && info.objects.count("d") && info.objects["d"]->attrs.count("@v") && info.objects["d"]->attrs["@v"] >= 100 && near(info.objects["d"]->get_center().y, 0, 1e-9));
    // ... and with an else of two calls
    CHECK(audit_scene("        d = Dot(UP)\n        def f(m, dt):\n            if m.get_y() > 0.5:\n                m.set_y(-1)\n                m.set_x(2)\n            else:\n                m.set_y(-2)\n                m.set_color(RED)\n"
                      "        d.add_updater(f)\n        self.add(d)\n        self.wait(1)\n", pr, info, 0.5, &said));
    CHECK(!kept() && info.objects.count("d") && near(info.objects["d"]->get_center().x, 2, 1e-9) && near(info.objects["d"]->get_center().y, -2, 1e-9));
    // A point in brackets, as a function that returns `pivot + L * np.array([...])` is written into a lambda
    CHECK(audit_scene("        t = ValueTracker(0.5)\n        d = always_redraw(lambda: Dot(((UP * 2) + 3 * np.array([np.sin((t.get_value())), -np.cos((t.get_value())), 0]))))\n        self.add(d)\n", pr, info, 0, &said));
    CHECK(info.warnings.empty() && info.objects.count("d") && near(info.objects["d"]->get_center().x, 3 * std::sin(0.5), 1e-9) && near(info.objects["d"]->get_center().y, 2 - 3 * std::cos(0.5), 1e-9));
    // sum() / max() over a generator inside a lambda
    CHECK(audit_scene("        ks = [1, 2, 3]\n        c = ParametricFunction(lambda t: [t, sum(k * t for k in ks), max(k * t for k in ks if k < 3)], t_range=[0, 1])\n        self.add(c)\n", pr, info, 0, &said));
    CHECK(info.warnings.empty() && info.objects.count("c") && !info.objects["c"]->points.empty() && near(info.objects["c"]->points.back().y, 6, 1e-9) && near(info.objects["c"]->points.back().z, 2, 1e-9));
    // lambda m, dt, s=s: the default value of a parameter is its value (Manim calls the updater with the mobject and dt)
    CHECK(audit_scene("        for i in range(2):\n            d = Dot()\n            d.add_updater(lambda m, dt, s=i + 1: m.shift(RIGHT * s * dt))\n            self.add(d)\n        self.wait(1)\n", pr, info, 1, &said));
    CHECK(info.warnings.empty() && info.objects.count("d_1") && near(info.objects["d_0"]->get_center().x, 1, 0.05) && near(info.objects["d_1"]->get_center().x, 2, 0.1));
    CHECK(audit_scene("        t = ValueTracker(1)\n        d = Dot()\n        k = 3\n        d.add_updater(lambda m, k=k: m.set_x(k * t.get_value()))\n        self.add(d)\n        self.play(t.animate.set_value(2), rate_func=linear)\n", pr, info, 1, &said));
    CHECK(info.warnings.empty() && info.objects.count("d") && near(info.objects["d"]->get_center().x, 6, 1e-6));  // (a wait alone would not run it: no dt)

    // Scenes that go through the runner (loops, classes, arrays). Every number is Manim's: frame (30 a second), place among the mobjects
    // of the scene that have points, centre, width, height, stroke opacity and stroke width of the first member with points.
    struct Seen { int frame, place; double x, y, w, h, opacity, stroke; };
    struct Case { const char *what, *script; std::vector<Seen> seen; };
    const std::vector<Case> cases = {
        {"an animation class of the script, interpolate_mobject",
         "from manim import *\n"
         "import numpy as np\n"
         "class Grow(Animation):\n"
         "    def __init__(self, mobject, by, **kwargs):\n"
         "        self.by = by\n"
         "        super().__init__(mobject, **kwargs)\n"
         "    def interpolate_mobject(self, alpha):\n"
         "        a = self.rate_func(alpha)\n"
         "        self.mobject.become(self.starting_mobject).scale(1 + a * (self.by - 1)).rotate(a)\n"
         "class A(Scene):\n"
         "    def construct(self):\n"
         "        n = Square()\n"
         "        self.play(Grow(n, 3), run_time=1)\n"
         "        self.play(Grow(Circle(), 2, rate_func=linear), n.animate.shift(UP), run_time=1)\n"
         "        self.wait(0.2)\n",
         {{10, 0, 0, 0, 2.98794, 2.98794, 1, 4}, {45, 0, 0, 0.5, 8.29064, 8.29064, 1, 4},
          {45, 1, -0, 0, 3.10266, 3.10266, 1, 4}, {63, 0, 0, 1, 8.29064, 8.29064, 1, 4},
          {63, 1, 0, 0, 4.13417, 4.13417, 1, 4}}},
        {"... interpolate_submobject, with points set: the members of a group",
         "from manim import *\n"
         "import numpy as np\n"
         "class Lift(Animation):\n"
         "    def interpolate_submobject(self, sub, start, alpha):\n"
         "        sub.points = start.points + alpha * UP\n"
         "class A(Scene):\n"
         "    def construct(self):\n"
         "        g = VGroup(Square(0.6), Square(0.6)).arrange(RIGHT)\n"
         "        self.play(Lift(g, lag_ratio=0.5), run_time=1)\n"
         "        self.wait(0.2)\n",
         {{12, 0, 0, 0.37282, 1.45, 1.32275, 1, 4}, {32, 0, 0, 1, 1.45, 0.6, 1, 4}}},
        {"a class with generate_points, copied with its attributes",
         "from manim import *\n"
         "import numpy as np\n"
         "class Zig(VMobject):\n"
         "    def __init__(self, n, **kw):\n"
         "        self.n = n\n"
         "        super().__init__(**kw)\n"
         "    def generate_points(self):\n"
         "        self.set_points_as_corners([[k, k % 2, 0] for k in range(self.n)])\n"
         "def c0(z):\n"
         "    return z.n / 2\n"
         "class A(Scene):\n"
         "    def construct(self):\n"
         "        z = Zig(4)\n"
         "        c = z.copy().shift(DOWN * c0(z))\n"
         "        self.add(z, c)\n"
         "        self.wait(0.1)\n",
         {{0, 0, 1.5, 0.5, 3, 1, 1, 4}, {0, 1, 1.5, -1.5, 3, 1, 1, 4}}},
        {"animate with a method of the script's class",
         "from manim import *\n"
         "import numpy as np\n"
         "class Box(VGroup):\n"
         "    def __init__(self):\n"
         "        super().__init__(Square(), Dot())\n"
         "        self.r = self[0]\n"
         "    def widen(self, k):\n"
         "        self.r.stretch(k, 0)\n"
         "        return self\n"
         "class A(Scene):\n"
         "    def construct(self):\n"
         "        b = Box()\n"
         "        self.play(b.animate.widen(2).shift(UP), run_time=0.5)\n"
         "        self.wait(0.1)\n",
         {{5, 0, 0, 0.154241, 2.30848, 2, 1, 4}, {16, 0, 0, 1, 4, 2, 1, 4}}},
        {"points as an array, submobjects set",
         "from manim import *\n"
         "import numpy as np\n"
         "class A(Scene):\n"
         "    def construct(self):\n"
         "        s = Square()\n"
         "        s.points = s.points * 2 + np.array([1, 0, 0])\n"
         "        g = VGroup(Dot(), Circle(), Square())\n"
         "        g.submobjects = g.submobjects[1:]\n"
         "        t = Triangle()\n"
         "        t.points[:, 1] += t.points[:, 0]\n"
         "        self.add(s, g, t)\n"
         "        self.wait(0.1)\n",
         {{0, 0, 1, 0, 4, 4, 1, 4}, {0, 1, 0, 0, 2, 2, 1, 4}, {0, 2, -0, -0.183013, 1.73205, 2.36603, 1, 4}}},
        {"set_default at file level, in a lambda and of a base class",
         "from manim import *\n"
         "import numpy as np\n"
         "Circle.set_default(radius=0.3)\n"
         "VMobject.set_default(stroke_width=9, color=RED)\n"
         "class A(Scene):\n"
         "    def construct(self):\n"
         "        t = ValueTracker(1)\n"
         "        c = always_redraw(lambda: Circle().shift(RIGHT * t.get_value()))\n"
         "        k = [Square().shift(LEFT * i) for i in np.linspace(1, 2, 2)]\n"
         "        self.add(c, *k)\n"
         "        self.play(t.animate.set_value(2), run_time=0.5, rate_func=linear)\n",
         {{7, 0, 1.46667, 0, 0.6, 0.6, 1, 9}, {7, 1, -1, 0, 2, 2, 1, 9}, {7, 2, -2, 0, 2, 2, 1, 9}}},
        {"a group of animations runs only what has started",
         "from manim import *\n"
         "import numpy as np\n"
         "class A(Scene):\n"
         "    def construct(self):\n"
         "        q = Square()\n"
         "        self.play(LaggedStart(FadeIn(q), Rotate(q, PI / 4), lag_ratio=0.5))\n"
         "        self.wait(0.2)\n",
         {{10, 0, 0, 0, 2, 2, 0.1542, 4}, {40, 0, 0, 0, 2.82774, 2.82774, 0, 4},
          {48, 0, 0, 0, 2.82843, 2.82843, 0, 4}}},
        {"Rotate in a Succession turns about the centre of before the play",
         "from manim import *\n"
         "import numpy as np\n"
         "class A(Scene):\n"
         "    def construct(self):\n"
         "        q = Square().shift(LEFT * 2)\n"
         "        self.play(Succession(q.animate.shift(RIGHT * 2), Rotate(q, PI / 2)), run_time=1)\n"
         "        self.wait(0.2)\n",
         {{10, 0, -0.308482, 0, 2, 2, 1, 4}, {32, 0, -2, 2, 2, 2, 1, 4}}},
        {"animate twice in a Succession",
         "from manim import *\n"
         "import numpy as np\n"
         "class A(Scene):\n"
         "    def construct(self):\n"
         "        q = Square()\n"
         "        self.play(Succession(q.animate.shift(RIGHT), q.animate.shift(UP)), run_time=1)\n"
         "        self.wait(0.2)\n",
         {{10, 0, 0, 0.845759, 2, 2, 1, 4}, {32, 0, 0, 1, 2, 2, 1, 4}}},
        {"MoveAlongPath along a path that moves",
         "from manim import *\n"
         "import numpy as np\n"
         "class A(Scene):\n"
         "    def construct(self):\n"
         "        p = Circle()\n"
         "        d = Dot()\n"
         "        self.play(MoveAlongPath(d, p), p.animate.shift(RIGHT * 2), run_time=1)\n"
         "        self.wait(0.2)\n",
         {{7, 0, 1.01444, 0.362792, 0.16, 0.16, 1, 0}, {7, 1, 0.118134, 0, 2, 2, 1, 4},
          {20, 0, 2.15593, -0.824929, 0.16, 0.16, 1, 0}, {20, 1, 1.69152, 0, 2, 2, 1, 4},
          {32, 0, 2.99468, -0, 0.16, 0.16, 1, 0}, {32, 1, 2, 0, 2, 2, 1, 4}}},
        {"functions that compute, asked at the places the engine asks",
         "from manim import *\n"
         "import numpy as np\n"
         "class A(Scene):\n"
         "    def construct(self):\n"
         "        def f(x):\n"
         "            total = 0\n"
         "            for k in range(1, 4):\n"
         "                if k % 2:\n"
         "                    total += np.sin(k * x) / k\n"
         "            return total\n"
         "        class Poly:\n"
         "            def __init__(self, c): self.c = c\n"
         "            def __call__(self, x): return sum(a * x ** k for k, a in enumerate(self.c))\n"
         "        a = FunctionGraph(f, x_range=[-2, 2])\n"
         "        b = FunctionGraph(Poly([1, 0, 0.5]), x_range=[-1, 1])\n"
         "        def ease(x):\n"
         "            n = 0\n"
         "            while x > 0.25:\n"
         "                x -= 0.25\n"
         "                n += 1\n"
         "            return n / 4 + x\n"
         "        d = Dot()\n"
         "        self.add(a, b)\n"
         "        self.play(d.animate(rate_func=ease).shift(UP), run_time=1)\n",
         {{11, 0, 0, 0, 4, 1.88565, 1, 4}, {11, 1, 0, 1.25, 2, 0.5, 1, 4}, {11, 2, 0, 0.366667, 0.16, 0.16, 1, 0}}},
        {"always_redraw whose function computes",
         "from manim import *\n"
         "import numpy as np\n"
         "class A(Scene):\n"
         "    def construct(self):\n"
         "        t = ValueTracker(0)\n"
         "        def bar():\n"
         "            n = 0\n"
         "            for k in range(5):\n"
         "                if k < t.get_value():\n"
         "                    n += 1\n"
         "            return Rectangle(width=1 + n, height=0.5)\n"
         "        r = always_redraw(bar)\n"
         "        self.add(r)\n"
         "        self.play(t.animate.set_value(4), run_time=1, rate_func=linear)\n"
         "        self.wait(0.1)\n",
         {{8, 0, 0, 0, 3, 0.5, 1, 4}, {20, 0, 0, 0, 4, 0.5, 1, 4}, {31, 0, 0, 0, 5, 0.5, 1, 4}}},
        {"a slice of a group keeps its members",
         "from manim import *\n"
         "import numpy as np\n"
         "class A(Scene):\n"
         "    def construct(self):\n"
         "        g = VGroup(*[Dot(RIGHT * k) for k in range(5)])\n"
         "        h = g[:2].copy().shift(UP * len(g[:2]))\n"
         "        g[3:].shift(DOWN)\n"
         "        self.add(g, h)\n"
         "        self.wait(0.1)\n",
         {{0, 0, 2, -0.5, 4.16, 1.16, 1, 0}, {0, 1, 0.5, 2, 1.16, 0.16, 1, 0}}},
        {"an updater with dt that keeps a state",
         "from manim import *\n"
         "import numpy as np\n"
         "class A(Scene):\n"
         "    def construct(self):\n"
         "        d = Dot(UP * 2)\n"
         "        d.v = 0\n"
         "        def fall(m, dt):\n"
         "            m.v -= 9.8 * dt\n"
         "            m.shift(UP * m.v * dt)\n"
         "            if m.get_y() < -1:\n"
         "                m.set_y(-1)\n"
         "                m.v = -0.8 * m.v\n"
         "                for _ in range(2):\n"
         "                    m.scale(0.9)\n"
         "        d.add_updater(fall)\n"
         "        self.add(d)\n"
         "        self.wait(2)\n",
         {{10, 0, 0, 1.40111, 0.16, 0.16, 1, 0}, {30, 0, 0, 0.0976, 0.1296, 0.1296, 1, 0},
          {59, 0, 0, -1, 0.104976, 0.104976, 1, 0}}},
        {"an updater that reads two trackers and computes",
         "from manim import *\n"
         "import numpy as np\n"
         "class A(Scene):\n"
         "    def construct(self):\n"
         "        a, b = ValueTracker(0), ValueTracker(1)\n"
         "        d = Dot()\n"
         "        def place(m):\n"
         "            x = 0\n"
         "            for k in range(3):\n"
         "                x += a.get_value() ** k * b.get_value()\n"
         "            m.move_to([x, a.get_value(), 0])\n"
         "        d.add_updater(place)\n"
         "        self.add(a, b, d)\n"
         "        self.play(a.animate.set_value(1), b.animate.set_value(2), run_time=1)\n"
         "        self.wait(0.1)\n",
         {{9, 0, 1.25557, 0.114037, 0.16, 0.16, 1, 0}, {20, 0, 4.72711, 0.845759, 0.16, 0.16, 1, 0},
          {31, 0, 6, 1, 0.16, 0.16, 1, 0}}},
        {"a name an updater reads is rebound later",
         "from manim import *\n"
         "import numpy as np\n"
         "class A(Scene):\n"
         "    def construct(self):\n"
         "        r = 1\n"
         "        d = Dot()\n"
         "        d.add_updater(lambda m: m.set_x(r))\n"
         "        o = Square()\n"
         "        self.add(d, o)\n"
         "        self.play(o.animate.shift(UP), run_time=0.5)\n"
         "        r = 3\n"
         "        self.play(o.animate.shift(UP), run_time=0.5)\n"
         "        self.wait(0.1)\n",
         {{5, 0, 1, 0, 0.16, 0.16, 1, 0}, {5, 1, 0, 0.154241, 2, 2, 1, 4}, {20, 0, 3, 0, 0.16, 0.16, 1, 0},
          {20, 1, 0, 1.15424, 2, 2, 1, 4}}},
        {"the target of a Transform is updated as well",
         "from manim import *\n"
         "import numpy as np\n"
         "class A(Scene):\n"
         "    def construct(self):\n"
         "        t = ValueTracker(0)\n"
         "        q = Square()\n"
         "        c = Circle().add_updater(lambda m: m.set_x(t.get_value()))\n"
         "        self.play(Transform(q, c), t.animate.set_value(3), run_time=1)\n"
         "        self.wait(0.1)\n",
         {{10, 0, 0.052767, 0, 2, 2, 1, 4}, {20, 0, 2.01801, 0, 2, 2, 1, 4}, {31, 0, 2.98096, 0, 2, 2, 1, 4}}},
        {"random, numpy.random",
         "from manim import *\n"
         "import numpy as np\n"
         "import random\n"
         "class A(Scene):\n"
         "    def construct(self):\n"
         "        random.seed(42)\n"
         "        rng = np.random.default_rng(7)\n"
         "        np.random.seed(3)\n"
         "        self.add(*[Dot([random.random(), rng.normal(), np.random.uniform(-1, 1)]) for _ in range(3)])\n"
         "        self.add(Dot([random.randint(0, 9), random.choice([1, 2, 3, 4]), 0]), Dot([rng.integers(0, 10), np.random.randn(), 0]))\n"
         "        self.wait(0.1)\n",
         {{0, 0, 0.639427, 0.00123, 0.16, 0.16, 1, 0}, {0, 1, 0.025011, 0.298746, 0.16, 0.16, 1, 0},
          {0, 2, 0.275029, -0.274138, 0.16, 0.16, 1, 0}, {0, 3, 3, 2, 0.16, 0.16, 1, 0},
          {0, 4, 8, 0.980554, 0.16, 0.16, 1, 0}}},
        {"dataclass, Enum, namedtuple, NamedTuple, Counter, defaultdict, deque",
         "from manim import *\n"
         "import numpy as np\n"
         "from dataclasses import dataclass\n"
         "from enum import Enum, auto\n"
         "from collections import Counter, defaultdict, deque, namedtuple\n"
         "from typing import NamedTuple\n"
         "@dataclass\n"
         "class P:\n"
         "    x: float\n"
         "    y: float = 0.5\n"
         "class C(Enum):\n"
         "    A = auto()\n"
         "    B = auto()\n"
         "class N(NamedTuple):\n"
         "    x: float\n"
         "    y: float = -2\n"
         "T3 = namedtuple(\"T3\", \"a b c\")\n"
         "class A(Scene):\n"
         "    def construct(self):\n"
         "        ps = [P(1), P(2, 3.5), P(0, -1)]\n"
         "        q = deque(maxlen=2)\n"
         "        for p in sorted(ps, key=lambda p: p.x): q.append(Dot([p.x, p.y, 0]))\n"
         "        n = Counter(\"abracadabra\")\n"
         "        d = defaultdict(list)\n"
         "        for w in (\"ab\", \"cde\", \"fg\"): d[len(w)].append(w)\n"
         "        t = T3(1, 2, c=3)\n"
         "        self.add(*q, Square(n[\"a\"]), Square(len(d[2]) + C.B.value), Dot([t.a, t.b, t.c]), Dot([N(4).x, N(4).y, 0]))\n"
         "        self.wait(0.1)\n",
         {{0, 0, 1, 0.5, 0.16, 0.16, 1, 0}, {0, 1, 2, 3.5, 0.16, 0.16, 1, 0}, {0, 2, 0, 0, 5, 5, 1, 4},
          {0, 3, 0, 0, 4, 4, 1, 4}, {0, 4, 1, 2, 0.16, 0.16, 1, 0}, {0, 5, 4, -2, 0.16, 0.16, 1, 0}}},
        {"polyfit, histogram, eigh, cov, vectorize",
         "from manim import *\n"
         "import numpy as np\n"
         "class A(Scene):\n"
         "    def construct(self):\n"
         "        x = np.array([0.0, 1, 2, 3])\n"
         "        a, b = np.polyfit(x, [1, 3, 2, 5], 1)\n"
         "        n, e = np.histogram([1, 2, 2, 3, 9], bins=4)\n"
         "        w, v = np.linalg.eigh(np.cov(x, [2, 1, 4, 3.5]))\n"
         "        f = np.vectorize(lambda t: t if t > 1 else -t)\n"
         "        self.add(Dot([a, b, 0]), Dot([n[0], e[1], 0]), Dot([w[1], 0, 0]), Dot([v[0, 1], v[1, 1], 0]), *[Dot([k, h, 0]) for k, h in enumerate(f(x))])\n"
         "        self.wait(0.1)\n",
         {{0, 0, 1.1, 1.1, 0.16, 0.16, 1, 0}, {0, 1, 3, 3, 0.16, 0.16, 1, 0}, {0, 2, 3.03649, 0, 0.16, 0.16, 1, 0},
          {0, 3, 0.674061, 0.738676, 0.16, 0.16, 1, 0}, {0, 4, 0, 0, 0.16, 0.16, 1, 0},
          {0, 5, 1, -1, 0.16, 0.16, 1, 0}, {0, 6, 2, 2, 0.16, 0.16, 1, 0}, {0, 7, 3, 3, 0.16, 0.16, 1, 0}}},
        {"functions of Manim that compute",
         "from manim import *\n"
         "import numpy as np\n"
         "class A(Scene):\n"
         "    def construct(self):\n"
         "        a, b = Line(LEFT, RIGHT + UP), Line(UP, DOWN)\n"
         "        p = line_intersection([a.get_start(), a.get_end()], [b.get_start(), b.get_end()])\n"
         "        r = Square().apply_matrix(rotation_matrix(PI / 6, OUT))\n"
         "        v, _ = regular_vertices(5, radius=2)\n"
         "        sq = Square(0.5)\n"
         "        always_shift(sq, UP, rate=2)\n"
         "        self.add(Dot(p), Dot(midpoint(b.get_start(), a.get_end())), r, *[Line(x, y) for x, y in adjacent_pairs(v)], sq)\n"
         "        self.wait(0.5)\n",
         {{0, 0, 0, 0.5, 0.16, 0.16, 1, 0}, {0, 1, 0.5, 1, 0.16, 0.16, 1, 0}, {0, 2, 0, 0, 2.73205, 2.73205, 1, 4},
          {0, 3, -0.951057, 1.30902, 1.90211, 1.38197, 1, 4}, {0, 4, -1.53884, -0.5, 0.726543, 2.23607, 1, 4},
          {0, 5, -0, -1.61803, 2.35114, 0, 1, 4}, {0, 6, 1.53884, -0.5, 0.726543, 2.23607, 1, 4},
          {0, 7, 0.951057, 1.30902, 1.90211, 1.38197, 1, 4}, {0, 8, 0, 0, 0.5, 0.5, 1, 4},
          {9, 0, 0, 0.5, 0.16, 0.16, 1, 0}, {9, 1, 0.5, 1, 0.16, 0.16, 1, 0}, {9, 2, 0, 0, 2.73205, 2.73205, 1, 4},
          {9, 3, -0.951057, 1.30902, 1.90211, 1.38197, 1, 4}, {9, 4, -1.53884, -0.5, 0.726543, 2.23607, 1, 4},
          {9, 5, -0, -1.61803, 2.35114, 0, 1, 4}, {9, 6, 1.53884, -0.5, 0.726543, 2.23607, 1, 4},
          {9, 7, 0.951057, 1.30902, 1.90211, 1.38197, 1, 4}, {9, 8, 0, 0.6, 0.5, 0.5, 1, 4}}},
        {"has_tip as a condition, get_style as keywords, len() of a mobject with members",
         "from manim import *\n"
         "import numpy as np\n"
         "class A(Scene):\n"
         "    def construct(self):\n"
         "        g = [Arrow(LEFT, RIGHT), Line(LEFT, RIGHT)]\n"
         "        for m in g:\n"
         "            m.shift(UP if m.has_tip() else DOWN)\n"
         "        q = Square(color=RED, stroke_width=9)\n"
         "        c = Circle().set_style(**q.get_style())\n"
         "        q.add(Dot(), Dot(RIGHT))\n"
         "        self.add(*g, c, *[Dot(UP * k) for k in range(len(q))], *[Dot(p) for p in q.get_vertices()[:2]])\n"
         "        self.wait(0.1)\n",
         {{0, 0, 0, 1, 1.5, 0.35, 1, 6}, {0, 1, 0, -1, 2, 0, 1, 4}, {0, 2, 0, 0, 2, 2, 1, 9},
          {0, 3, 0, 0, 0.16, 0.16, 1, 0}, {0, 4, 0, 1, 0.16, 0.16, 1, 0}, {0, 5, 0, 2, 0.16, 0.16, 1, 0},
          {0, 6, 1, 1, 0.16, 0.16, 1, 0}, {0, 7, -1, 1, 0.16, 0.16, 1, 0}}},
        {"turn_animation_into_updater(FadeIn(m)), cycle_animation",
         "from manim import *\n"
         "import numpy as np\n"
         "class A(Scene):\n"
         "    def construct(self):\n"
         "        c, s = Circle(), Square()\n"
         "        turn_animation_into_updater(FadeIn(c, run_time=1, shift=UP))\n"
         "        cycle_animation(Rotate(s, PI / 2, run_time=0.5))\n"
         "        self.add(c, s)\n"
         "        self.wait(1.2)\n",
         {{8, 0, 0, -0.940933, 2, 2, 0.0591, 4}, {8, 1, 0, 0, 2.80402, 2.80402, 1, 4},
          {20, 0, 0, -0.204655, 2, 2, 0.7953, 4}, {20, 1, 0, 0, 2.24254, 2.24254, 1, 4}}},
        {"statements the scene does not use, config.update",
         "from manim import *\n"
         "import numpy as np\n"
         "import argparse\n"
         "PARSER = argparse.ArgumentParser()\n"
         "config.update({'background_color': BLUE})\n"
         "UNIT = 0.5\n"
         "W = config['frame_height'] / 4\n"
         "class A(Scene):\n"
         "    def construct(self):\n"
         "        self.add(Square(UNIT * W))\n"
         "        self.wait(0.1)\n",
         {{0, 0, 0, 0, 1, 1, 1, 4}}},
        {"a copy of a copy of the script's class: its target has its own parts",
         "from manim import *\n"
         "import numpy as np\n"
         "class Box(VGroup):\n"
         "    def __init__(self):\n"
         "        super().__init__(Square(), Dot())\n"
         "        self.r = self[0]\n"
         "    def widen(self, k):\n"
         "        self.r.stretch(k, 0)\n"
         "        return self\n"
         "class A(Scene):\n"
         "    def construct(self):\n"
         "        b = Box().copy().shift(LEFT)\n"
         "        c = b.copy().shift(RIGHT * 3)\n"
         "        self.play(c.animate.widen(2), run_time=0.5)\n"
         "        self.wait(0.1)\n",
         {{5, 0, 2, 0, 2.30848, 2, 1, 4}, {16, 0, 2, 0, 4, 2, 1, 4}}},
        {"generators: yield, yield from, in the middle of loops",
         "from manim import *\n"
         "import numpy as np\n"
         "def fib():\n"
         "    a, b = 1, 1\n"
         "    while True:\n"
         "        yield a\n"
         "        a, b = b, a + b\n"
         "def squares(n):\n"
         "    for i in range(n):\n"
         "        if i == 2: continue\n"
         "        if i == 5: break\n"
         "        got = yield i * i\n"
         "        assert got is None\n"
         "    else:\n"
         "        yield 100\n"
         "def swaps(a):\n"
         "    for i in range(len(a)):\n"
         "        for j in range(len(a) - 1 - i):\n"
         "            if a[j] > a[j + 1]:\n"
         "                a[j], a[j + 1] = a[j + 1], a[j]\n"
         "                yield j, j + 1\n"
         "def walk(n, pos=ORIGIN):\n"
         "    if n == 0:\n"
         "        yield pos\n"
         "        return\n"
         "    for d in (LEFT, RIGHT):\n"
         "        yield from walk(n - 1, pos + d * n + UP)\n"
         "class A(Scene):\n"
         "    def construct(self):\n"
         "        g = VGroup(*[Square(0.2 * n) for n, _ in zip(fib(), range(5))]).arrange(RIGHT)\n"
         "        self.add(g)\n"
         "        for v in squares(8): g.shift(UP * v * 0.1)\n"
         "        a = [3, 1, 2]\n"
         "        for i, j in swaps(a): g[i].shift(DOWN * (a[i] + j))\n"
         "        self.add(*[Dot(p) for p in walk(2)])\n"
         "        self.wait(0.1)\n",
         {{0, 0, 0, 0.8, 3.4, 4.6, 1, 4}, {0, 1, -3, 2, 0.16, 0.16, 1, 0}, {0, 2, -1, 2, 0.16, 0.16, 1, 0},
          {0, 3, 1, 2, 0.16, 0.16, 1, 0}, {0, 4, 3, 2, 0.16, 0.16, 1, 0}}},
        {"with: a contextmanager, __enter__ and __exit__",
         "from manim import *\n"
         "import numpy as np\n"
         "from contextlib import contextmanager\n"
         "@contextmanager\n"
         "def shown(scene, *mobs):\n"
         "    scene.play(*[FadeIn(m) for m in mobs], run_time=0.4)\n"
         "    yield mobs[0]\n"
         "    scene.play(FadeOut(mobs[1]), run_time=0.4)\n"
         "class Moved:\n"
         "    def __init__(self, m, by): self.m, self.by = m, by\n"
         "    def __enter__(self):\n"
         "        self.m.shift(self.by)\n"
         "        return self.m\n"
         "    def __exit__(self, *exc): self.m.shift(-2 * self.by)\n"
         "class A(Scene):\n"
         "    def construct(self):\n"
         "        q = Square()\n"
         "        with shown(self, q, Circle()) as first:\n"
         "            self.play(first.animate.scale(1.5), run_time=0.4)\n"
         "            with Moved(q, UP) as m:\n"
         "                self.play(m.animate.shift(RIGHT), run_time=0.2)\n"
         "        self.wait(0.1)\n",
         {{5, 0, 0, 0, 2, 2, 0.3003, 4}, {5, 1, 0, 0, 2, 2, 0.3003, 4}, {18, 0, 0, 0, 2.5, 2.5, 1, 4},
          {18, 1, 0, 0, 2, 2, 1, 4}, {27, 0, 0.5, 1, 3, 3, 1, 4}, {27, 1, 0, 0, 2, 2, 1, 4},
          {36, 0, 1, -1, 3, 3, 1, 4}, {36, 1, 0, 0, 2, 2, 0.5, 4}}},
        {"the run_time of an AnimationGroup is the group's",
         "from manim import *\n"
         "import numpy as np\n"
         "class A(Scene):\n"
         "    def construct(self):\n"
         "        a, b, c = Square().shift(LEFT * 3), Triangle(), Circle().shift(RIGHT * 3)\n"
         "        self.play(AnimationGroup(a.animate.shift(UP), b.animate(run_time=0.5).shift(UP), LaggedStart(FadeIn(c), GrowFromCenter(Dot(UP)), lag_ratio=0.3), run_time=0.6))\n"
         "        self.wait(0.1)\n",
         {{6, 0, -1.56699, 0.659292, 4.86602, 2.64446, 1, 4}, {6, 1, 3, 0, 2, 2, 0.3371, 4},
          {6, 2, 0, 1, 0.002957, 0.002957, 1, 0}, {12, 0, -1.56699, 0.990761, 4.86602, 2.01848, 1, 4},
          {12, 1, 3, 0, 2, 2, 0.9815, 4}, {12, 2, 0, 1, 0.10607, 0.10607, 1, 0},
          {19, 0, -1.56699, 1, 4.86602, 2, 1, 4}, {19, 1, 3, 0, 2, 2, 1, 4}, {19, 2, 0, 1, 0.16, 0.16, 1, 0}}},
        {"LaggedStartMap gives its keywords to the animations",
         "from manim import *\n"
         "import numpy as np\n"
         "class A(Scene):\n"
         "    def construct(self):\n"
         "        g = VGroup(*[Square(0.5) for _ in range(3)]).arrange(RIGHT)\n"
         "        self.play(LaggedStartMap(FadeIn, g, shift=UP, lag_ratio=0.3, run_time=1))\n"
         "        self.play(LaggedStartMap(ApplyMethod, g, lambda m: (m.shift, DOWN), rate_func=there_and_back, lag_ratio=0.5, run_time=1))\n"
         "        self.wait(0.1)\n",
         {{8, 0, -0.75, -0.677918, 0.5, 0.5, 0.3221, 4}, {8, 1, 0, -0.983112, 0.5, 0.5, 0.0169, 4},
          {8, 2, 0.75, -1, 0.5, 0.5, 0, 4}, {20, 0, -0.75, 0, 0.5, 0.5, 1, 4},
          {20, 1, 0, -0.059067, 0.5, 0.5, 0.9409, 4}, {20, 2, 0.75, -0.58369, 0.5, 0.5, 0.4163, 4},
          {40, 0, 0, -0.42288, 2, 1.34576, 1, 4}, {50, 0, 0, -0.42288, 2, 1.34576, 1, 4}}},
        {"the entries of a table made by a function, get_columns in a loop, Table.create",
         "from manim import *\n"
         "import numpy as np\n"
         "def cell(v, r=0.1):\n"
         "    return Circle(r * int(v)) if int(v) > 1 else Square(0.3)\n"
         "class A(Scene):\n"
         "    def construct(self):\n"
         "        t = Table([[\"1\", \"2\"], [\"3\", \"2\"]], element_to_mobject=cell, include_outer_lines=True, h_buff=1)\n"
         "        self.play(t.create(lag_ratio=0.2), run_time=0.6)\n"
         "        for k, e in enumerate(t.get_columns()[1]):\n"
         "            e.shift(RIGHT * 0.1 * (k + len(t.get_rows()[0])))\n"
         "        u = Table([[\"1\", \"2\"]], element_to_mobject=lambda s: VGroup(Circle(0.2), Square(0.2))).shift(DOWN * 3)\n"
         "        self.add(u, t.get_columns()[1].copy())\n"
         "        self.wait(0.1)\n",
         {{8, 0, 0, 0, 3, 2.6, 1, 4}, {8, 1, 0.075, 0.132493, 1.85, 1.46499, 1, 4}, {19, 0, 0, 0, 3, 2.6, 1, 4},
          {19, 1, 0.15, 0, 2.3, 1.8, 1, 4}, {19, 2, 0, -3, 2.1, 1.2, 1, 4}, {19, 3, 1.05, 0.05, 0.5, 1.7, 1, 4}}},
        {"a function of the script unpacked inside a function",
         "from manim import *\n"
         "import numpy as np\n"
         "class A(Scene):\n"
         "    def construct(self):\n"
         "        f = lambda u: np.array([u, np.exp(-u ** 2), 0])\n"
         "        ax = Axes(x_range=[-3, 3], y_range=[0, 2], x_length=6, y_length=2)\n"
         "        self.add(ParametricFunction(lambda t: ax.c2p(*f(t)), t_range=[-1, 2]))\n"
         "        self.wait(0.1)\n",
         {{0, 0, 0.5, -0.490842, 3, 0.981684, 1, 4}}},
        {"a velocity kept on a mobject",
         "from manim import *\n"
         "import numpy as np\n"
         "class A(Scene):\n"
         "    def construct(self):\n"
         "        ds = VGroup(*[Dot(RIGHT * k) for k in range(3)])\n"
         "        for k, d in enumerate(ds):\n"
         "            d.vel = np.array([k, 1, 0]) * 0.5\n"
         "            d.add_updater(lambda m, dt: m.shift(m.vel * dt))\n"
         "        self.add(*ds)\n"
         "        self.wait(0.5)\n"
         "        ds[1].vel = LEFT\n"
         "        self.wait(0.5)\n",
         {{10, 0, 0, 0.166667, 0.16, 0.16, 1, 0}, {10, 1, 1.16667, 0.166667, 0.16, 0.16, 1, 0},
          {10, 2, 2.33333, 0.166667, 0.16, 0.16, 1, 0}, {29, 0, 0, 0.466667, 0.16, 0.16, 1, 0},
          {29, 1, 0.766667, 0.233333, 0.16, 0.16, 1, 0}, {29, 2, 2.93333, 0.466667, 0.16, 0.16, 1, 0}}},
        {"colours and places that are compared",
         "from manim import *\n"
         "import numpy as np\n"
         "class A(Scene):\n"
         "    def construct(self):\n"
         "        a = Circle(color=RED).shift(LEFT * 2)\n"
         "        a.set_color(BLUE)\n"
         "        b, c = Square(), Triangle()\n"
         "        if a.color == BLUE: b.scale(0.5)\n"
         "        if a.get_x() == -2: c.shift(UP * 0.5)\n"
         "        if a.get_color() in (RED, GREEN): c.shift(RIGHT)\n"
         "        d = {frozenset(p): k for k, p in enumerate([(1, 2), (3, 4)])}\n"
         "        e = Square(a.get_length() if False else 1 + d[frozenset((4, 3))]).shift(a.get_center() @ LEFT * UP)\n"
         "        self.add(b, c, e)\n"
         "        self.wait(0.1)\n",
         {{0, 0, 0, 0, 1, 1, 1, 4}, {0, 1, -0, 0.75, 1.73205, 1.5, 1, 4}, {0, 2, 0, 2, 2, 2, 1, 4}}},
        {"a bouncing ball: the updater changes its velocity",
         "from manim import *\n"
         "import numpy as np\n"
         "class A(Scene):\n"
         "    def construct(self):\n"
         "        ball = Dot(LEFT * 3 + UP, radius=0.15)\n"
         "        ball.velocity = np.array([2.0, 3.0, 0.0])\n"
         "        def fall(m, dt):\n"
         "            m.velocity += np.array([0, -9.8, 0]) * dt\n"
         "            m.shift(m.velocity * dt)\n"
         "            if m.get_y() < 0:\n"
         "                m.velocity[1] = abs(m.velocity[1]) * 0.8\n"
         "                m.set_y(0)\n"
         "        ball.add_updater(fall)\n"
         "        self.add(ball)\n"
         "        self.wait(1.2)\n"
         "        ball.remove_updater(fall)\n"
         "        self.play(ball.animate.move_to(ORIGIN), run_time=0.3)\n",
         {{12, 0, -2.2, 1.35067, 0.3, 0.3, 1, 0}, {30, 0, -1, 0.525556, 0.3, 0.3, 1, 0},
          {40, 0, -0.424841, 0.496355, 0.3, 0.3, 1, 0}}},
        {"colours made from numbers",
         "from manim import *\n"
         "import numpy as np\n"
         "class A(Scene):\n"
         "    def construct(self):\n"
         "        k = sum(i for i in range(4)) / 10\n"
         "        a = ManimColor((0, 0.5, 1))\n"
         "        b = ManimColor([k, 0.5, 0.7])\n"
         "        c = color_gradient([ManimColor([0.1, 0.9, 0.2]), RED], 3)\n"
         "        w = [int(x.to_hex()[1:3], 16) / 50 + 0.5 for x in (a, b, c[0], RED.darker(0.5), interpolate_color(RED, BLUE, 0.25))]\n"
         "        self.add(*[Square(v).shift(UP * v) for v in w])\n"
         "        self.wait(0.1)\n",
         {{0, 0, 0, 0.5, 0.5, 0.5, 1, 4}, {0, 1, 0, 3.56, 3.56, 3.56, 1, 4}, {0, 2, 0, 1, 1, 1, 1, 4},
          {0, 3, 0, 3.02, 3.02, 3.02, 1, 4}, {0, 4, 0, 4.72, 4.72, 4.72, 1, 4}}},
        {"a heap, a set that is sorted, an abstract class",
         "from manim import *\n"
         "import numpy as np\n"
         "from abc import ABC, abstractmethod\n"
         "import heapq, bisect, logging\n"
         "log = logging.getLogger(__name__)\n"
         "class Part(VGroup, ABC):\n"
         "    def __init__(self, n, **kw):\n"
         "        super().__init__(**kw)\n"
         "        self.n = n\n"
         "        self.build()\n"
         "    @abstractmethod\n"
         "    def build(self): ...\n"
         "class Bar(Part):\n"
         "    def build(self):\n"
         "        log.info(\"bar\")\n"
         "        self.add(Rectangle(width=self.n, height=0.5))\n"
         "class A(Scene):\n"
         "    def construct(self):\n"
         "        h = [9, 4, 7, 1, 8]\n"
         "        heapq.heapify(h)\n"
         "        heapq.heappush(h, 3)\n"
         "        first = heapq.heappop(h)\n"
         "        names = sorted(set(\"banana\"))\n"
         "        b = Bar(first + bisect.bisect(sorted(h), 5) + len(names))\n"
         "        self.add(b, *[Dot([k, v / 3, 0]) for k, v in enumerate(h)])\n"
         "        self.wait(0.1)\n",
         {{0, 0, 0, 0, 6, 0.5, 1, 4}, {0, 1, 0, 1, 0.16, 0.16, 1, 0}, {0, 2, 1, 1.33333, 0.16, 0.16, 1, 0},
          {0, 3, 2, 2.33333, 0.16, 0.16, 1, 0}, {0, 4, 3, 3, 0.16, 0.16, 1, 0}, {0, 5, 4, 2.66667, 0.16, 0.16, 1, 0}}},
        {"one-line bodies, recursion, match",
         "from manim import *\n"
         "import numpy as np\n"
         "class A(Scene):\n"
         "    def construct(self):\n"
         "        def parts(n):\n"
         "            if n == 0: return [1]\n"
         "            return [*parts(n - 1), n, *parts(n - 1)]\n"
         "        def size(kind):\n"
         "            match kind:\n"
         "                case \"small\" | \"tiny\": return 0.5\n"
         "                case (a, b): return a + b\n"
         "                case x if x is None: return 0.8\n"
         "                case _: return 2\n"
         "        for k, r in enumerate(parts(2)): self.add(Dot([k, 0, 0], radius=r / 10))\n"
         "        g = VGroup(*[Square(size(k)) for k in (\"tiny\", (1, 0.5), None, \"other\")]).arrange(DOWN)\n"
         "        self.add(g)\n"
         "        self.wait(0.1)\n",
         {{0, 0, 0, 0, 0.2, 0.2, 1, 0}, {0, 1, 1, 0, 0.2, 0.2, 1, 0}, {0, 2, 2, 0, 0.2, 0.2, 1, 0},
          {0, 3, 3, 0, 0.4, 0.4, 1, 0}, {0, 4, 4, 0, 0.2, 0.2, 1, 0}, {0, 5, 5, 0, 0.2, 0.2, 1, 0},
          {0, 6, 6, 0, 0.2, 0.2, 1, 0}, {0, 7, 0, 0, 2, 5.55, 1, 4}}},
        {"a LaggedStart of one animation",
         "from manim import *\n"
         "import numpy as np\n"
         "class A(Scene):\n"
         "    def construct(self):\n"
         "        a, b = Square(), Circle().shift(RIGHT * 3)\n"
         "        self.add(a, b)\n"
         "        self.play(LaggedStart(*[m.animate.shift(UP) for m in (a,)], lag_ratio=0.1), run_time=0.4)\n"
         "        self.play(LaggedStart(b.animate.shift(DOWN)), run_time=0.2)\n",
         {{3, 0, 3, 0, 2, 2, 1, 4}, {3, 1, 0, 0.070104, 2, 2, 1, 4}, {7, 0, 3, 0, 2, 2, 1, 4},
          {7, 1, 0, 0.699733, 2, 2, 1, 4}, {14, 0, 0, 1, 2, 2, 1, 4}, {14, 1, 3, -0.154241, 2, 2, 1, 4}}},
        {"wraps, cached_property, ChainMap",
         "from manim import *\n"
         "import numpy as np\n"
         "from functools import wraps, cached_property\n"
         "from collections import ChainMap\n"
         "import time\n"
         "def timed(fn):\n"
         "    @wraps(fn)\n"
         "    def inner(*args, **kwargs):\n"
         "        t0 = time.perf_counter()\n"
         "        return fn(*args, **kwargs)\n"
         "    return inner\n"
         "class Ramp:\n"
         "    def __init__(self, s): self.s = s\n"
         "    @cached_property\n"
         "    def shape(self): return Square(self.s)\n"
         "    @timed\n"
         "    def twice(self, v): return v * 2\n"
         "class A(Scene):\n"
         "    def construct(self):\n"
         "        r = Ramp(1.5)\n"
         "        m = r.shape\n"
         "        self.add(m)\n"
         "        r.shape.shift(UP)\n"
         "        o = ChainMap({\"width\": 3}, {\"width\": 1, \"height\": 0.5})\n"
         "        self.add(Rectangle(**o), Dot(radius=r.twice(2) / 10))\n"
         "        self.wait(0.1)\n",
         {{0, 0, 0, 1, 1.5, 1.5, 1, 4}, {0, 1, 0, 0, 3, 0.5, 1, 4}, {0, 2, 0, 0, 0.8, 0.8, 1, 0}}},
    };
    for (auto& c : cases) {
        FlatScript flat;
        std::string why;
        Project p;
        bool read = run_script(c.script, "", "", flat, why);
        for (auto& [id, table] : flat.tables) add_baked_table(id, std::move(table));
        read = read && Project::from_python(flat.code, p, nullptr);
        if (!read) std::printf("%s: %s\n", c.what, why.c_str());
        CHECK(read);
        for (size_t k = 0; read && k < c.seen.size();) {
            const int frame = c.seen[k].frame;
            Scene sc = evaluate(p, frame / 30.0);
            std::vector<const VMobject*> drawn;
            for (auto& m : sc.mobjects) {
                auto all = m->family();
                if (m->type_name != "ValueTracker" && std::any_of(all.begin(), all.end(), [](const VMobject* f) { return !f->points.empty(); })) drawn.push_back(m.get());
            }
            for (; k < c.seen.size() && c.seen[k].frame == frame; ++k) {
                auto& w = c.seen[k];
                const bool there = (size_t)w.place < drawn.size();
                const VMobject* m = there ? drawn[(size_t)w.place] : nullptr;
                const VMobject* first = nullptr;
                if (m) for (const VMobject* f : m->family()) if (!first && !f->points.empty()) first = f;
                const bool same = first && near(m->get_center().x, w.x, 2e-4) && near(m->get_center().y, w.y, 2e-4) && near(m->width(), w.w, 2e-4) && near(m->height(), w.h, 2e-4) &&
                                  near(first->stroke_opacity, w.opacity, 2e-3) && near(first->stroke_width, w.stroke, 2e-3);
                if (!same) std::printf("%s, frame %d, mobject %d: %g %g %g %g %g %g\n", c.what, frame, w.place, m ? m->get_center().x : 0, m ? m->get_center().y : 0, m ? m->width() : 0,
                                       m ? m->height() : 0, first ? first->stroke_opacity : -1, first ? first->stroke_width : -1);
                CHECK(same);
            }
        }
    }

    // The importer alone reads r = 3 as the value the updater always had: such a script goes through the runner
    CHECK(updaters_read_rewritten_names("from manim import *\nclass A(Scene):\n    def construct(self):\n        r = 1\n        d = Dot()\n        d.add_updater(lambda m: m.set_x(r))\n        r = 3\n"));
    CHECK(!updaters_read_rewritten_names("from manim import *\nclass A(Scene):\n    def construct(self):\n        r = 1\n        d = Dot()\n        d.add_updater(lambda m: m.set_x(r))\n"));

    // What the runner computes, as text: random.seed(42), default_rng(7), str() of arrays as numpy writes them, a namedtuple
    CHECK(run_scene("        import random, statistics\n        from collections import namedtuple\n        random.seed(42)\n        rng = np.random.default_rng(7)\n"
                    "        P = namedtuple('P', 'x y')\n        a = np.array([0.1, 1000.5]) if len(str(np.zeros(2))) else 0\n"
                    "        q = [random.random(), random.randint(1, 100), rng.integers(0, 100), np.linspace(0, 1, 3), a, np.array([[1, 20], [3, 4]]), P(1, 2.5), statistics.median([4, 1, 3, 2])]\n"
                    "        for k, v in enumerate(q):\n            self.add(Text(f'{k}: {v}', font='Arial').shift(UP * k))\n", 0));
    {
        std::vector<std::string> texts;
        for (auto& o : pr.objects) if (o.type == "Text") texts.push_back(o.params.value("text", ""));
        const std::vector<std::string> want = {"0: 0.6394267984578837", "1: 4", "2: 94", "3: [0.  0.5 1. ]", "4: [1.0000e-01 1.0005e+03]", "5: [[ 1 20]\n [ 3  4]]", "6: P(x=1, y=2.5)", "7: 2.5"};
        for (auto& t : texts) if (std::find(want.begin(), want.end(), t) == want.end()) std::printf("  text: %s\n", t.c_str());
        CHECK(texts == want);
    }
    // NumberLine.unit_size is what it was made with, and get_unit_vector uses it (number_line.py)
    CHECK(run_scene("        n = NumberLine(x_range=[0, 4], length=8)\n        n.scale(0.5)\n        d = Dot().shift(RIGHT * n.unit_size)\n        self.add(n, d)\n", 0));
    CHECK(info.objects.count("dot_1") && near(info.objects["dot_1"]->get_center().x, 2, 1e-9));
    // Scene.get_moving_mobjects: what comes before the first moving mobject is a picture made when the play began. What an updater of
    // another mobject adds to it shows with the next play.
    CHECK(audit_scene("        trail = VGroup()\n        d = Dot(LEFT)\n        self.add(trail, d)\n        d.add_updater(lambda m: trail.add(Dot(m.get_center() + UP)))\n"
                      "        self.play(d.animate.shift(RIGHT), run_time=0.5)\n        self.wait(0.2)\n", pr, info, 0, &said));
    if (!kept()) { Scene sc = evaluate(pr, 0.3); CHECK(!sc.mobjects.empty() && sc.mobjects[0]->submobjects.size() <= 3); }
    // tracker += 1.5 is increment_value, tracker *= 2 set_value, tracker + 1 a new tracker (value_tracker.py): the name keeps its object
    CHECK(!updaters_read_rewritten_names("from manim import *\nclass A(Scene):\n    def construct(self):\n        t = ValueTracker(0)\n        d = Dot()\n        d.add_updater(lambda m: m.set_x(t.get_value()))\n        t += 3\n"));
    CHECK(run_scene("        xs = [k ** 2 for k in range(3)]\n        t = ValueTracker(1)\n        d = Dot()\n        d.add_updater(lambda m: m.set_x(t.get_value()))\n        self.add(d)\n"
                    "        t += 1.5\n        self.wait(0.2)\n        t *= 2\n        self.wait(0.2)\n        u = t + 1\n        e = Dot([u.get_value(), sum(xs), 0])\n        self.add(e)\n", 0.3));
    CHECK(info.objects.count("value_tracker_1") && near(info.objects["value_tracker_1"]->points.at(0).x, 5, 1e-9));
    // axes.p2c(p) is as many numbers as there are axes, not a point; np.around of it too
    CHECK(run_scene("        ax = Axes(x_range=[0, 10, 2])\n        c = np.around(ax.p2c(ax.c2p(2, 1)), 2)\n        q = ax.p2c(ax.c2p(2, 1)) * 2\n"
                    "        self.add(Text(f'{c[0]} {len(c)} {len(q)} {q[1]:.1f}'))\n", 0));
    CHECK(std::any_of(pr.objects.begin(), pr.objects.end(), [](const ObjectEntry& o) { return o.type == "Text" && o.params.value("text", "") == "2.0 2 2 2.0"; }));
    // @override_animate(empty): that method makes the animation of box.animate.empty()
    CHECK(run_scene("        class Box(VGroup):\n            def __init__(self):\n                super().__init__()\n                self.dot = Dot()\n                self.add(self.dot)\n"
                    "            def empty(self):\n                self.remove(self.dot)\n            @override_animate(empty)\n            def _empty(self, anim_args=None):\n"
                    "                a = FadeOut(self.dot, **(anim_args or {}))\n                self.empty()\n                return a\n        b = Box()\n        self.add(b)\n        self.play(b.animate(run_time=0.5).empty())\n", 1));
    CHECK(near(info.total, 0.5, 1e-6));
    // A table after star.scale(0.3), which it holds: its lines and entries are counted with the star in it
    CHECK(run_scene("        s = Star()\n        self.add(Dot())\n        s.scale(0.3)\n        t = Table([['a', 'b'], ['c', 'd']], row_labels=[Text('1'), Text('2')], col_labels=[Text('3'), Text('4')], top_left_entry=s, include_outer_lines=True)\n"
                    "        self.add(Text(f'{len(t.get_vertical_lines())} {len(t[0])}'))\n", 0));
    CHECK(std::any_of(pr.objects.begin(), pr.objects.end(), [](const ObjectEntry& o) { return o.type == "Text" && o.params.value("text", "") == "4 9"; }));
    {   // The importer: sum(layers) is a number, not the colour ManimColor(10); the partite layout puts a side in the order of Python's set
        Project q;
        std::vector<std::string> notes;
        const std::string head = "from manim import *\nclass A(Scene):\n    def construct(self):\n";
        CHECK(Project::from_python(head + "        layers = [2, 3]\n        g = Graph(np.arange(1, sum(layers) + 1), [(1, 3)], layout='partite', partitions=[list(range(1, 3)), list(range(3, 6))])\n        self.add(g)\n", q, &notes));
        CHECK(q.to_python().find("#0000") == std::string::npos);
        EvalInfo i2;
        evaluate(q, 0, &i2);
        CHECK(i2.warnings.empty() && i2.objects["g"] && i2.objects["g"]->submobjects.size() == 6);
        // turn_animation_into_updater(Write(w)) takes w as it is now: after the arrange, so it is a step
        CHECK(Project::from_python(head + "        w = Text('a')\n        VGroup(w, Square()).arrange(DOWN)\n        turn_animation_into_updater(Write(w))\n        self.add(w)\n        self.wait()\n", q, &notes));
        const std::string code = q.to_python();
        CHECK(code.find("arrange(") < code.find("turn_animation_into_updater("));
        // len() of a comprehension over parts, and a colour that getattr finds, are no values of the text alone
        notes.clear();
        CHECK(Project::from_python(head + "        t = Table([['a', 'b'], ['c', 'd']])\n        self.add(Text(str(len([r for r in t.get_rows()]))))\n", q, &notes));
        CHECK(!notes.empty() || std::any_of(q.objects.begin(), q.objects.end(), [](const ObjectEntry& o) { return o.type == "Text" && o.params.value("text", "") == "2"; }));
        notes.clear();
        CHECK(Project::from_python("import manim.utils.color.manim_colors as C\n" + head + "        self.add(Line(color=getattr(C, 'red'.upper())))\n", q, &notes) && !notes.empty());
    }
}
