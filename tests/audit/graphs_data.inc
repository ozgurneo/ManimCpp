// Audit against Manim 0.22.1, area "graphs_data": scenes whose numbers were measured in Manim with tools/compare_scene.py.
// Included into main() of test_core.cpp; use audit_scene(body, pr, info, t, &notes) and CHECK.
{
    mc::Project pr;
    mc::EvalInfo info;
    std::vector<std::string> notes;
    auto mob = [&](const char* id) -> mc::VMobject& { static mc::VMobject none; auto it = info.objects.find(id); return it != info.objects.end() && it->second ? *it->second : none; };
    auto rgb = [](const mc::Color& c, double r, double g, double b) { return near(c.r, r, 3e-3) && near(c.g, g, 3e-3) && near(c.b, b, 3e-3); };
    auto at = [](const mc::Vec3& p, double x, double y) { return near(p.x, x, 2e-3) && near(p.y, y, 2e-3); };
    auto glyphs = [](const mc::VMobject& group, size_t i) { return i < group.submobjects.size() && !group.submobjects[i]->submobjects.empty() ? group.submobjects[i]->submobjects[0]->submobjects.size() : (size_t)0; };
    (void)rgb; (void)at; (void)glyphs;

    // BarChart: the step is Python's round(max / y_length, 2) (0.7 / 4 is 0.17499..., so 0.17 and four ticks); get_bar_labels
    // writes str(value) ("1" for an int, "2.0" for a float), also after change_bar_values(list(reversed(...)))
    CHECK(audit_scene("        c = BarChart([0.3, 0.15, 0.25, 0.7])\n        self.add(c)\n", pr, info));
    CHECK(mob("c").submobjects.size() >= 3 && mob("c").submobjects[2]->submobjects.size() >= 2 && mob("c").submobjects[2]->submobjects[0]->submobjects.size() == 4);
    CHECK(audit_scene("        c = BarChart([1, 2.0, 3], y_range=[0, 3, 1])\n        a = c.get_bar_labels()\n        c.change_bar_values(list(reversed([1, 2, 3])))\n"
                      "        b = c.get_bar_labels()\n        c.change_bar_values([0.5, 2.0])\n        d = c.get_bar_labels()\n        self.add(c, a, b, d)\n", pr, info));
    CHECK(glyphs(mob("a"), 0) == 1 && glyphs(mob("a"), 1) == 3 && glyphs(mob("a"), 2) == 1);
    CHECK(glyphs(mob("b"), 0) == 1 && glyphs(mob("b"), 1) == 1 && glyphs(mob("b"), 2) == 1);
    CHECK(glyphs(mob("d"), 0) == 3 && glyphs(mob("d"), 1) == 3 && glyphs(mob("d"), 2) == 1);
    // change_bar_values: a bar that was 0 is made again; update_colors=True colours all bars with the gradient, False leaves it white
    CHECK(audit_scene("        c = BarChart([0, 2, 0, 4], y_range=[-4, 6, 2])\n        c.change_bar_values([3, 0, -2, 1])\n"
                      "        e = BarChart([0, 2, 0, 4], y_range=[-4, 6, 2])\n        e.change_bar_values([3, 0, -2, 1], update_colors=False)\n        self.add(c, e)\n", pr, info));
    bool bars4 = !mob("c").submobjects.empty() && mob("c").submobjects[0]->submobjects.size() == 4 && !mob("e").submobjects.empty() && mob("e").submobjects[0]->submobjects.size() == 4;
    CHECK(bars4);
    if (bars4) {
        auto& b = mob("c").submobjects[0]->submobjects;
        auto& w = mob("e").submobjects[0]->submobjects;
        CHECK(rgb(b[0]->fill_color, 0, 0.247, 0.361) && rgb(b[1]->fill_color, 0.4745, 0.3137, 0.5569) && rgb(b[2]->fill_color, 0.9098, 0.3608, 0.4392) && rgb(b[3]->fill_color, 1, 0.651, 0));
        CHECK(rgb(w[0]->fill_color, 1, 1, 1) && rgb(w[1]->fill_color, 0.4745, 0.3137, 0.5569) && rgb(w[2]->fill_color, 1, 1, 1));
        CHECK(near(b[0]->get_critical_point(mc::UP).y, 0.8, 1e-3) && near(b[2]->get_critical_point(mc::DOWN).y, -1.2, 1e-3) && near(b[3]->get_critical_point(mc::UP).y, 0, 1e-3));
    }
    // chart.bars[0].get_top() as a value (a part named with a dot and an index); a chart of negative values has a negative step and no ticks
    CHECK(audit_scene("        c = BarChart([2, 5, 3])\n        d = Dot(c.bars[0].get_top())\n        e = BarChart([-3, -1, -2])\n        self.add(c, d, e)\n", pr, info));
    CHECK(at(mob("d").get_center(), -1, -0.4));
    CHECK(mob("e").submobjects.size() >= 3 && !mob("e").submobjects[0]->submobjects.empty() && at(mob("e").submobjects[0]->submobjects[0]->get_critical_point(mc::DOWN), -1, -2));

    // Graph layouts (networkx 3.7): layout_scale=(3, 1.5) scales each direction, layout_config "center" and "align", the tree
    // layout with a pair, spring's displacement clipped at 0.01, vertices that are computed (1 + 1) or tuples
    auto vc = [&](const char* id, size_t i) { auto& g = mob(id); return i < g.submobjects.size() ? g.submobjects[i]->get_center() : mc::Vec3{99, 99, 0}; };
    CHECK(audit_scene("        C5 = [(1, 2), (2, 3), (3, 4), (4, 5), (5, 1)]\n        a = Graph([1, 2, 3, 4, 5], C5, layout='circular', layout_scale=(3, 1.5))\n"
                      "        b = Graph([1, 2, 3, 4], [(1, 2), (3, 4)], layout='circular', layout_config={'center': [1, 1]})\n"
                      "        c = Graph([0, 1, 2, 3, 4, 5], [(0, 2), (0, 3), (1, 2), (4, 5), (3, 5)], layout='partite', partitions=[[0, 1, 4], [2, 3, 5]], layout_config={'align': 'horizontal'}, layout_scale=3)\n"
                      "        d = Graph([1, 2, 3, 4, 5, 6, 7, 8], [(1, 2), (1, 3), (2, 4), (2, 5), (3, 6), (3, 7), (7, 8)], layout='tree', layout_config={'root_vertex': 3, 'orientation': 'up'}, layout_scale=(3, 2))\n"
                      "        self.add(a, b, c, d)\n", pr, info));
    CHECK(at(vc("a", 0), 3, 0) && at(vc("a", 1), 0.9271, 1.4266) && at(vc("a", 2), -2.4271, 0.8817));
    CHECK(at(vc("b", 0), 3, 1) && at(vc("b", 1), 1, 3));
    CHECK(at(vc("c", 0), -3, -1.5) && at(vc("c", 1), 0, -1.5) && at(vc("c", 2), -3, 1.5) && at(vc("c", 5), 3, 1.5));
    CHECK(at(vc("d", 2), -0.6, -2) && at(vc("d", 0), 1.8, -0.6667) && at(vc("d", 7), -3, 0.6667) && at(vc("d", 3), 3, 2));
    CHECK(audit_scene("        a = Graph([1, 2, 3, 4, 5, 6, 7], [(1, 2), (2, 3), (3, 4), (1, 5), (5, 6), (6, 7), (7, 1)], layout='spring', layout_config={'seed': 3})\n"
                      "        b = Graph(list(range(1, 6)), [(i, i + 1) for i in range(1, 5)], layout='spiral', layout_scale=3)\n"
                      "        c = Graph([(0, 0), (0, 1), (1, 0)], [((0, 0), (0, 1)), ((0, 1), (1, 0))], layout='circular')\n"
                      "        d = Graph([1, 2, 3, 4], [(1, 2), (3, 4)], layout='random', layout_config={'seed': 7, 'center': [0.25, 0]})\n"
                      "        e = Dot(c[(0, 1)].get_center())\n        self.add(a, b, c, d, e)\n", pr, info));
    CHECK(at(vc("a", 0), -0.3538, 0.0555) && at(vc("a", 3), 2, -0.2322) && at(vc("a", 5), -1.511, 0.1335));
    CHECK(mob("b").submobjects.size() == 9 && at(vc("b", 0), -1.2073, -2.1265) && at(vc("b", 1), 0.0144, -1.6805) && at(vc("b", 4), -0.3231, 3));
    CHECK(mob("c").submobjects.size() == 5 && at(vc("c", 0), 2, 0) && at(vc("c", 1), -1, 1.7321) && at(vc("c", 4), -1, 0) && at(mob("e").get_center(), -1, 1.7321));
    CHECK(at(vc("d", 0), -0.6948, 1.1197) && at(vc("d", 1), 0.7536, 0.8939));
    // labels=True: MathTex(v, color=BLACK) leaves the stroke of the glyphs white (only the fill is black)
    CHECK(audit_scene("        g = Graph([1, 2], [(1, 2)], labels=True, layout='circular')\n        self.add(g)\n", pr, info));
    {
        auto fam = mob("g").submobjects.empty() ? std::vector<mc::VMobject*>() : mob("g").submobjects[0]->family();
        bool glyph = false;
        for (auto* m : fam) if (m->attrs.count("tex_glyph")) { glyph = true; CHECK(rgb(m->fill_color, 0, 0, 0) && rgb(m->stroke_color, 1, 1, 1)); }
        CHECK(glyph);
    }

    // g.animate.add_edges: the graph's updating is suspended while the new edge is created (AnimationGroup(group=self)), so the
    // edge is half drawn at half time; r = g.remove_vertices(1) is the group of the two edges and the vertex, and g loses them
    CHECK(audit_scene("        g = Graph([1, 2, 3, 4], [(1, 2), (2, 3), (3, 4), (4, 1)], layout='circular')\n        self.add(g)\n"
                      "        self.play(g.animate.add_edges((1, 3)))\n", pr, info, 0.5));
    CHECK(mob("g").submobjects.size() == 9 && mob("g").submobjects[8]->points.size() == 4 && at(mob("g").submobjects[8]->points[0], 2, 0) && at(mob("g").submobjects[8]->points[3], 0, 0));
    CHECK(audit_scene("        g = Graph([1, 2, 3, 4], [(1, 2), (2, 3), (3, 4), (4, 1)], layout='circular')\n        r = g.remove_vertices(1)\n"
                      "        r.shift(RIGHT * 3)\n        self.add(g, r)\n", pr, info));
    CHECK(mob("g").submobjects.size() == 5 && mob("r").submobjects.size() == 3 && at(mob("r").submobjects[2]->get_center(), 5, 0) && at(vc("g", 0), 0, 2));

    // Vector fields: VectorField.scale_func / shift_func, get_vector (not dimmed by opacity), start_submobject_movement at every
    // frame of a wait, StreamLines with a z_range (one stroke colour per anchor instead of the background image)
    CHECK(audit_scene("        fn = lambda pos: np.sin(pos[1]) * RIGHT + np.cos(pos[0]) * UP\n"
                      "        a = ArrowVectorField(VectorField.scale_func(fn, 0.5), x_range=[1, 2, 1], y_range=[1, 1, 1])\n"
                      "        b = ArrowVectorField(VectorField.shift_func(fn, [1, 0.5, 0]), x_range=[1, 2, 1], y_range=[1, 1, 1])\n"
                      "        f = ArrowVectorField(lambda p: np.array([p[1], -p[0], 0]), x_range=[-2, 2, 1], y_range=[-2, 2, 1], opacity=0.5)\n"
                      "        v = f.get_vector([3.0, 1.0, 0.0])\n        self.add(a, b, f, v)\n", pr, info));
    CHECK(mob("a").submobjects.size() == 2 && mob("a").submobjects[0]->points.size() >= 4 && at(mob("a").submobjects[0]->points.back(), 1.1183, 1.2165) && at(mob("a").submobjects[1]->points.back(), 2.1508, 1.1699));
    CHECK(mob("b").submobjects.size() == 2 && mob("b").submobjects[0]->points.size() >= 4 && at(mob("b").submobjects[0]->points.back(), 1.1097, 1.2288));
    CHECK(mob("v").points.size() >= 4 && at(mob("v").points[0], 3, 1) && at(mob("v").points.back(), 3.1024, 0.6928) && near(mob("v").stroke_opacity, 1, 1e-6) && rgb(mob("v").stroke_color, 0.9882, 0.3843, 0.3333));
    CHECK(!mob("f").submobjects.empty() && near(mob("f").submobjects[0]->stroke_opacity, 0.5, 1e-6));
    CHECK(audit_scene("        f = ArrowVectorField(lambda pos: np.sin(pos[1] / 2) * RIGHT + np.cos(pos[0] / 2) * UP, x_range=[-3, 3, 1], y_range=[-2, 2, 1])\n"
                      "        self.add(f)\n        f.start_submobject_movement(speed=2)\n        self.wait(0.5)\n"
                      "        s = StreamLines(lambda pos: np.sin(pos[0] / 2) * UR + np.cos(pos[1] / 2) * LEFT, x_range=[-3, 3, 1], y_range=[-2, 2, 1], z_range=[0, 0, 1], stroke_width=3)\n"
                      "        self.add(s)\n", pr, info, 0.5));
    CHECK(mob("f").submobjects.size() == 35 && mob("f").submobjects[0]->points.size() >= 4 && at(mob("f").submobjects[0]->points[0], -3.796, -2.1885) && at(mob("f").submobjects[34]->points[0], 3.7737, 1.8129));
    if (mob("s").submobjects.size() == 35) {
        auto rows = mob("s").submobjects[0]->stroke_rgbas();
        CHECK(mob("s").submobjects[0]->points.size() == 244 && !rows.empty() && rgb(rows.front(), 0.982, 0.533, 0.3658) && rgb(rows.back(), 0.4889, 0.7346, 0.414));
    } else CHECK(false);

    // vertex_type / edge_type / vertex_mobjects: the classes are built (Square: 16 points 0.4 wide; DashedLine: dashes with the
    // z_index of the line; Arrow: a tip on layer 0), a mobject given for a vertex stands at the place of the layout
    CHECK(audit_scene("        V = [1, 2, 3, 4]\n        E = [(1, 2), (2, 3), (3, 4), (4, 1)]\n"
                      "        a = Graph(V, E, layout='circular', vertex_type=Square, vertex_config={'side_length': 0.4}, edge_type=DashedLine)\n"
                      "        b = Graph(V, E, layout='circular', edge_type=Arrow, edge_config={'buff': 0.1}, vertex_mobjects={3: Circle(radius=0.3)})\n"
                      "        self.add(a, b)\n", pr, info));
    if (mob("a").submobjects.size() == 8 && mob("b").submobjects.size() == 8) {
        auto& sq = *mob("a").submobjects[0];
        auto& dashed = *mob("a").submobjects[4];
        CHECK(sq.points.size() == 16 && near(sq.width(), 0.4, 1e-6) && at(sq.get_center(), 2, 0));
        CHECK(dashed.points.empty() && dashed.submobjects.size() > 10 && near(dashed.z_index, -1, 1e-9) && near(dashed.submobjects[0]->z_index, -1, 1e-9));
        auto& arrow = *mob("b").submobjects[4];
        CHECK(arrow.submobjects.size() == 1 && near(arrow.z_index, -1, 1e-9) && near(arrow.submobjects[0]->z_index, 0, 1e-9) && near(arrow.stroke_width, 6, 1e-6));
        CHECK(mob("b").submobjects[2]->points.size() == 32 && near(mob("b").submobjects[2]->width(), 0.6, 1e-6) && at(mob("b").submobjects[2]->get_center(), -2, 0));
    } else CHECK(false);

    // DiGraph with a loop (1, 1): both ends are get_boundary_point(zero vector), the first point of the vertex, and the edge has its tip
    CHECK(audit_scene("        g = DiGraph([1, 2, 3, 4], [(1, 2), (2, 3), (3, 4), (4, 1), (1, 1)], layout='circular')\n        self.add(g)\n", pr, info));
    CHECK(mob("g").submobjects.size() == 9 && mob("g").submobjects[8]->points.size() == 4 && at(mob("g").submobjects[8]->points[0], 2.08, 0) && mob("g").submobjects[8]->submobjects.size() == 1);
    // StreamLines in the colours of the field: Manim multiplies the lines with get_colored_background_image() (the field at
    // every fifth pixel, enlarged by Pillow), a line set to RED keeps the red part, lines over each other are one picture
    CHECK(audit_scene("        s = StreamLines(lambda pos: RIGHT * (1 + pos[0] / 4), x_range=[-2, 2, 1], y_range=[-1, 1, 1], noise_factor=0, stroke_width=20, virtual_time=2)\n"
                      "        s[1].set_color(RED)\n        self.add(s)\n", pr, info));
    {
        Frame fr(1920, 1080);
        CameraConfig cc;
        render_mobjects(fr, {info.objects["s"]}, cc);
        auto px = [&](int x, int y, int r, int g, int b) {
            const uint8_t* p = fr.data() + ((size_t)y * 1920 + x) * 4;  // BGRA
            return std::abs(p[2] - r) <= 2 && std::abs(p[1] - g) <= 2 && std::abs(p[0] - b) <= 2;
        };
        CHECK(mob("s").submobjects.size() == 15 && mob("s").submobjects[0]->points.size() == 164);
        CHECK(px(1099, 540, 234, 214, 110) && px(800, 540, 135, 74, 34) && px(800, 675, 137, 194, 103) && px(1000, 405, 202, 207, 107) && px(700, 531, 107, 66, 37));
    }

    // kamada_kawai is scipy's L-BFGS-B step by step (the circular start with numpy's 32-bit sines), spectral LAPACK's dgeev (the
    // signs of the eigenvectors); layout_config "dist", "pos", "fixed" and "dim" of networkx
    CHECK(audit_scene("        P = [(1, 2), (2, 3), (3, 4), (4, 5)]\n        a = Graph([1, 2, 3, 4, 5], P, layout='kamada_kawai', layout_scale=3)\n"
                      "        b = Graph([1, 2, 3, 4], [(1, 2), (2, 3), (3, 4)], layout='kamada_kawai', layout_config={'dist': {1: {2: 1, 3: 2, 4: 1}, 2: {1: 1, 3: 1}, 3: {4: 5}}})\n"
                      "        c = Graph([1, 2, 3, 4, 5], P, layout='spectral', layout_scale=3)\n"
                      "        d = DiGraph([1, 2, 3, 4, 5], [(1, 2), (2, 1), (2, 3), (3, 4), (3, 5), (1, 5)], layout='spectral')\n"
                      "        e = Graph([1, 2, 3, 4], [(1, 2), (2, 3), (3, 4)], layout='spring', layout_config={'pos': {1: [0, 0], 2: [1, 0]}, 'fixed': [1], 'seed': 4})\n"
                      "        f = Graph([1, 2, 3, 4], [(1, 2), (2, 3), (3, 4)], layout='spring', layout_config={'dim': 3, 'seed': 4})\n"
                      "        self.add(a, b, c, d, e, f)\n", pr, info));
    CHECK(at(vc("a", 0), 2.1651, 3) && at(vc("a", 2), 0.0082, -0.0059) && at(vc("a", 4), -2.1854, -2.9852));
    CHECK(at(vc("b", 0), 0.6426, -0.6191) && at(vc("b", 2), -1.9873, 1.9146) && at(vc("b", 3), 2, -1.9269));
    CHECK(at(vc("c", 0), -2.8532, 2.4271) && at(vc("c", 1), -1.7634, -0.9271) && at(vc("c", 4), 2.8532, 2.4271));
    CHECK(at(vc("d", 0), -0.9728, -0.7125) && at(vc("d", 3), 2, -0.3328) && at(vc("d", 4), -0.5756, 1.9036));
    CHECK(at(vc("e", 0), 0, 0) && at(vc("e", 1), 0.564, 0.1735) && at(vc("e", 3), 1.7405, 0.6184));
    CHECK(at(vc("f", 0), 1.6857, 0.7138) && near(vc("f", 0).z, 2, 2e-3) && near(vc("f", 1).z, 0.7094, 2e-3));

    // r = g.remove_vertices(1): the graph's own parts, so what is done to them is done to what the scene shows; also as an
    // argument, FadeOut(g.remove_edges(...)), after which the graph has lost them
    CHECK(audit_scene("        g = Graph([1, 2, 3, 4], [(1, 2), (2, 3), (3, 4), (4, 1)], layout='circular')\n        self.add(g)\n        e = VGroup(g[(1, 2)])\n"
                      "        self.play(Create(e), run_time=1)\n        r = g.remove_vertices(1)\n        self.play(FadeOut(r), run_time=1)\n"
                      "        self.play(FadeOut(g.remove_edges((2, 3))), run_time=1)\n", pr, info, 1.5));
    CHECK(mob("g").submobjects.size() == 5 && mob("r").submobjects.size() == 3 && !mob("e").submobjects.empty() && mob("e").submobjects[0] == mob("r").submobjects[0]);
    CHECK(audit_scene("        g = Graph([1, 2, 3, 4], [(1, 2), (2, 3), (3, 4), (4, 1)], layout='circular')\n        self.add(g)\n"
                      "        self.play(FadeOut(g.remove_vertices(1)), run_time=1)\n", pr, info, 1));
    CHECK(mob("g").submobjects.size() == 5);

    // labels={v: a} and vertex_mobjects={v: s} take the object itself (its later changes show in the graph); any other label is built
    CHECK(audit_scene("        s = Star(color=YELLOW).scale(0.3)\n        q = Square(side_length=0.2)\n"
                      "        g = Graph([1, 2, 3, 4], [(1, 2), (2, 3), (3, 4), (4, 1)], layout='circular', vertex_mobjects={2: s})\n"
                      "        h = Graph([1, 2], [(1, 2)], layout='circular', labels={1: q, 2: Star(color=RED).scale(0.2)})\n        self.add(g, h)\n", pr, info));
    CHECK(at(mob("s").get_center(), mob("g").submobjects[1]->get_center().x, mob("g").submobjects[1]->get_center().y) && mob("g").submobjects[1].get() == info.objects["s"].get());
    CHECK(mob("h").submobjects.size() == 3 && mob("h").submobjects[0]->submobjects.size() == 1 && mob("h").submobjects[0]->submobjects[0] == info.objects["q"] && at(mob("q").get_center(), 2, 0));
    CHECK(mob("h").submobjects.size() == 3 && mob("h").submobjects[1]->submobjects.size() == 1 && mob("h").submobjects[1]->submobjects[0]->points.size() == 40);

    // g.animate(animation=FadeIn).add_edges(...): anim_args, the animation of each part
    CHECK(audit_scene("        g = Graph([1, 2, 3], [(1, 2)], layout='circular')\n        self.add(g)\n"
                      "        self.play(g.animate(run_time=1, animation=FadeIn, rate_func=lambda t: t / 2).add_edges((1, 3)))\n", pr, info, 0.5));
    CHECK(mob("g").submobjects.size() == 5 && near(mob("g").submobjects[4]->stroke_opacity, 0.125, 1e-6) && at(mob("g").submobjects[4]->points[0], 2, 0));  // rate_func: of the part and of the group

    // During a play Manim draws the members sorted by z_index from the first moving one on, and opens the groups of that list
    // again: the member (z_index -1) of a still group comes over a circle with the same z_index that fades in, until the play ends
    for (double t : {0.5, 1.0}) {
        CHECK(audit_scene("        a = VGroup(Square(color=WHITE, fill_opacity=1).set_z_index(-1))\n        b = Circle(color=RED, fill_opacity=1).set_z_index(-1)\n"
                          "        self.add(a)\n        self.play(FadeIn(b), run_time=1)\n        self.wait(1)\n", pr, info));
        Frame fr(320, 180);
        CameraConfig cc;
        cc.pixel_width = 320; cc.pixel_height = 180;
        EvalInfo now;
        Scene shown = evaluate(pr, t, &now);
        cc.view = shown.camera;
        render_mobjects(fr, shown.mobjects, cc);
        const uint8_t* p = fr.data() + (90 * 320 + 160) * 4;  // BGRA
        CHECK(shown.camera.order.empty() == (t == 1.0) && p[2] > 200 && (t == 1.0 ? p[0] < 100 : p[0] > 250));
    }

    // StreamLines in the colours of the field: the fill is multiplied with the background image like the stroke
    CHECK(audit_scene("        s = StreamLines(lambda pos: RIGHT * (1 + pos[0] / 4) + UP * pos[0], x_range=[-2, 2, 1], y_range=[-1, 1, 1], noise_factor=0, virtual_time=2)\n"
                      "        s.set_opacity(0.3)\n        self.add(s)\n", pr, info));
    {
        Frame fr(1920, 1080);
        CameraConfig cc;
        render_mobjects(fr, {info.objects["s"]}, cc);
        size_t drawn = 0, grey = 0;  // (0.3 of white alone would be a grey, 77)
        for (size_t i = 0; i < (size_t)1920 * 1080; ++i) {
            const uint8_t* px = fr.data() + i * 4;
            drawn += px[1] > 8;
            grey += px[0] > 40 && px[0] == px[1] && px[1] == px[2];
        }
        CHECK(drawn > 5000 && grey == 0);
    }

    // F = lambda p: ... above the scene is a function of the script, a lambda may use another lambda (written out by the runner)
    {
        Project q;
        CHECK(Project::from_python("from manim import *\nk = 2\nF = lambda p: np.array([k, p[0] / 3, 0])\n\nclass A(Scene):\n    def construct(self):\n"
                                   "        v = ArrowVectorField(F, x_range=[-1, 1, 1], y_range=[-1, 1, 1])\n        self.add(v)\n", q, &notes));
        evaluate(q, 0, &info);
        CHECK(info.warnings.empty() && mob("v").submobjects.size() == 9);
    }
    CHECK(near(Lambda("lambda x: (lambda p, q: p / 3 + q)(x + 1, 2) * x").number(5), 20, 1e-9) && near(Lambda("(lambda x: x * 2)").number(4), 8, 1e-9));

    // The runner: g.vertices / g.edges are dicts, a layout may be a function, add_edges gives back the group of the new parts
    {
        FlatScript flat;
        std::string why;
        CHECK(run_script("from manim import *\ndef ring(graph, scale=2):\n    return {v: [scale * k, 0, 0] for k, v in enumerate(graph)}\n\nclass A(Scene):\n    def construct(self):\n"
                         "        g = Graph(range(3), [(0, 1), (1, 2)], layout=ring, layout_scale=1.5)\n        for (a, b), e in g.edges.items():\n            e.set_color(RED if a else BLUE)\n"
                         "        new = g.add_edges((0, 2))\n        new.set_stroke(width=8)\n        g.remove_edges((0, 1))\n        VGroup(*g.vertices.values()).set_color(GREEN)\n        self.add(g)\n", "", "", flat, why));
        CHECK(flat.code.find("layout={0: [0.0, 0.0, 0.0], 1: [1.5, 0.0, 0.0], 2: [3.0, 0.0, 0.0]}") != std::string::npos);
        CHECK(flat.code.find("graph_1[(1, 2)].set_color(RED)") != std::string::npos && flat.code.find("VGroup(graph_1[(0, 2)])") != std::string::npos);
        CHECK(flat.code.find("\n        graph_1.remove_edges((0, 1))\n") != std::string::npos && flat.code.find("VGroup(graph_1[0], graph_1[1], graph_1[2])") != std::string::npos);
    }

    // parts that only some classes have, as arguments of a call or an animation read while the timeline runs: chart.bars[1],
    // g.edges[(1, 2)]; get_bar_labels(label_constructor=Text or a lambda); bar_names may be numbers
    CHECK(audit_scene("        c = BarChart([1, 2, 3], bar_names=[1, 2, 3], y_range=[0, 3, 1])\n        a = c.get_bar_labels(label_constructor=Text)\n"
                      "        b = c.get_bar_labels(label_constructor=lambda s: Text(s + s, font='Arial'))\n        g = Graph([1, 2], [(1, 2)], layout='circular')\n"
                      "        d = VGroup(Dot(), Dot())\n        self.add(c, a, b, g)\n        self.wait(1)\n        d[0].move_to(c.bars[1])\n        d[1].move_to(g.edges[(1, 2)])\n"
                      "        self.play(Succession(FadeIn(d), FadeOut(c.bars[1])), run_time=2)\n", pr, info, 2.99));
    CHECK(info.warnings.empty() && mob("a").submobjects.size() == 3 && mob("a").submobjects[0]->type_name == "Text");
    CHECK(mob("b").submobjects.size() == 3 && mob("b").submobjects[0]->submobjects.size() == 2);
    CHECK(mob("c").submobjects.size() == 3 && mob("c").submobjects[1]->submobjects.size() == 2 && mob("c").submobjects[1]->submobjects.back()->submobjects.size() == 3);
    CHECK(mob("d").submobjects.size() == 2 && at(mob("d").submobjects[1]->get_center(), 0, 0) && near(mob("d").submobjects[0]->get_center().x, 0, 1e-6));

    // for m in graph: its vertices and edges as they lie in it; vector_field.func(point) is a value
    CHECK(audit_scene("        g = Graph([1, 2, 3], [(1, 2)], layout='circular')\n        for i, m in enumerate(g):\n            m.set_z_index(i)\n"
                      "        v = ArrowVectorField(lambda p: p / 2, x_range=[-1, 1, 1], y_range=[-1, 1, 1])\n        d = Dot().move_to(v.func(np.array([1.0, 3.0, 0])))\n        self.add(g, v, d)\n", pr, info));
    CHECK(info.warnings.empty() && mob("g").submobjects.size() == 4 && near(mob("g").submobjects[0]->z_index, 0) && near(mob("g").submobjects[3]->z_index, 3) && at(mob("d").get_center(), 0.5, 1.5));

    // def field(p) with if, for, total += ... becomes one expression; (lambda ...) of a field may read objects; p[:2], np.zeros(3)
    {
        FlatScript flat;
        std::string why;
        CHECK(run_script("from manim import *\ndef field(p):\n    out = np.zeros(3)\n    for k, c in [(1, LEFT), (-1, RIGHT)]:\n        d = p - c\n        n = np.linalg.norm(d)\n        if n > 0.1:\n"
                         "            out += k * d / n ** 3\n    return out\ndef early(p):\n    x, y = p[:2]\n    if x < 0:\n        return p * 2\n    elif x < 1:\n        y = -y\n    return np.array([y, 0, 0])\n\n"
                         "class A(Scene):\n    def construct(self):\n        self.add(ArrowVectorField(field), ArrowVectorField(early))\n", "", "", flat, why));
        size_t a = flat.code.find("lambda p:"), b = flat.code.find("lambda p:", a + 5);
        CHECK(a != std::string::npos && b != std::string::npos);
        if (b != std::string::npos) {
            const Lambda field(flat.code.substr(a, flat.code.find(")\n", a) - a)), early(flat.code.substr(b, flat.code.find(")\n", b) - b));
            CHECK(at(field.map({0, 1, 0}), 0.70711, 0) && at(field.map({1, 0, 0}), 0.25, 0));  // (Manim: the value at the charge is left out)
            CHECK(at(early.map({-1, 3, 0}), -2, 6) && at(early.map({0.5, 3, 0}), -3, 0) && at(early.map({2, 3, 0}), 3, 0));
        }
    }
    CHECK(audit_scene("        c = Dot([1, 2, 0])\n        v = ArrowVectorField(lambda p: p - c.get_center(), x_range=[-1, 1, 1], y_range=[-1, 1, 1])\n        self.add(c, v)\n", pr, info));
    CHECK(info.warnings.empty() && mob("v").submobjects.size() == 9 && at(mob("v").submobjects[0]->points[0], -1, -1));
    // b = chart.copy(): b.bars is there as well
    CHECK(audit_scene("        s = SampleSpace()\n        s.divide_vertically(0.25)\n        t = s.copy()\n        t.vertical_parts[0].set_fill(RED)\n        self.add(s, t)\n", pr, info, 0, &notes));
    CHECK(info.warnings.empty() && mob("t").submobjects.size() == 1 && rgb(mob("t").submobjects[0]->submobjects[0]->fill_color, 0.988, 0.384, 0.333));

    // chart.values (as change_bar_values left them) as values, stream_lines.stream_lines[0] as a part
    CHECK(audit_scene("        c = BarChart([1, 2, 3], y_range=[0, 3, 1])\n        c.change_bar_values([2, 1, 3])\n        c.change_bar_values([c.values[i] * 0.5 for i in range(3)])\n"
                      "        s = StreamLines(lambda p: RIGHT, x_range=[-2, 2, 1], y_range=[-1, 1, 1], color=RED)\n        s.stream_lines[1].set_color(BLUE)\n        self.add(c, s)\n", pr, info));
    CHECK(info.warnings.empty() && near(mob("c").attrs["value_0"], 1, 1e-9) && near(mob("c").attrs["value_1"], 0.5, 1e-9) && near(mob("c").attrs["value_2"], 1.5, 1e-9));
    CHECK(mob("s").submobjects.size() > 2 && rgb(mob("s").submobjects[1]->stroke_color, 0.345, 0.769, 0.867) && rgb(mob("s").submobjects[0]->stroke_color, 0.988, 0.384, 0.333));
}
