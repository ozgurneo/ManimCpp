// Audit against Manim 0.22.1, area "text": scenes whose numbers were measured in Manim with tools/compare_scene.py.
// Included into main() of test_core.cpp; use audit_scene(body, pr, info, t, &notes) and CHECK.
// (No test here may depend on the default font: structure, colours and counts, not positions.)
{
    mc::Project pr;
    mc::EvalInfo info;
    auto is = [](const mc::Color& c, double r, double g, double b) { return near(c.r, r, 2e-3) && near(c.g, g, 2e-3) && near(c.b, b, 2e-3); };
    auto part = [&](const char* id, size_t i) -> mc::VMobject& {  // (a stand-in when the object or the part is missing: the checks fail)
        static mc::VMobject none;
        auto it = info.objects.find(id);
        return it != info.objects.end() && it->second && i < it->second->submobjects.size() ? *it->second->submobjects[i] : none;
    };
    auto count = [&](const char* id) { auto it = info.objects.find(id); return it != info.objects.end() && it->second ? it->second->submobjects.size() : (size_t)999; };

    // The outline colour of the glyphs stays white (the SVG has only a fill); the top object has the colour in both
    CHECK(audit_scene("        t = Text(\"ab\", color=RED)\n        m = MarkupText(\"ab\", color=RED)\n"
                      "        p = Paragraph(\"ab\", \"cd\", t2c={\"cd\": GREEN}, color=BLUE)\n        self.add(t, m, p)\n", pr, info));
    CHECK(count("t") == 2 && is(part("t", 0).fill_color, 0.9882, 0.3843, 0.3333) && is(part("t", 0).stroke_color, 1, 1, 1));
    CHECK(info.objects.count("t") && is(info.objects["t"]->stroke_color, 0.9882, 0.3843, 0.3333));
    CHECK(count("m") == 2 && is(part("m", 0).fill_color, 0.9882, 0.3843, 0.3333) && is(part("m", 0).stroke_color, 1, 1, 1));
    // Paragraph hands its keywords to Text: color and t2c
    CHECK(count("p") == 2 && part("p", 0).submobjects.size() == 2 && part("p", 1).submobjects.size() == 2);
    if (count("p") == 2 && part("p", 0).submobjects.size() == 2 && part("p", 1).submobjects.size() == 2) {
        CHECK(is(part("p", 0).submobjects[0]->fill_color, 0.3451, 0.7686, 0.8667) && is(part("p", 0).submobjects[0]->stroke_color, 1, 1, 1));
        CHECK(is(part("p", 1).submobjects[0]->fill_color, 0.5137, 0.7569, 0.4039) && is(part("p", 1).submobjects[0]->stroke_color, 1, 1, 1));
    }

    // gradient: one setting per character, the colours cut to 8 bits (to_hex); a computed colour in t2c; gradient=None
    CHECK(audit_scene("        t = Text(\"abc\", gradient=(RED, BLUE))\n        u = Text(\"abc\", t2c={\"abc\": rgb_to_color([1, 0.5, 0])})\n"
                      "        v = Text(\"abc\", t2c={\"abc\": interpolate_color(RED, BLUE, 0.5)}, gradient=None)\n        self.add(t, u, v)\n", pr, info));
    CHECK(count("t") == 3 && is(part("t", 0).fill_color, 0.9882, 0.3843, 0.3333) && near(part("t", 1).fill_color.r, 0.6667, 1e-4) &&
          near(part("t", 1).fill_color.g, 0.5765, 1e-4) && near(part("t", 1).fill_color.b, 0.6, 1e-4) && is(part("t", 2).fill_color, 0.3451, 0.7686, 0.8667));
    CHECK(is(part("t", 1).stroke_color, 1, 1, 1));
    CHECK(count("u") == 3 && near(part("u", 0).fill_color.r, 0.0039, 1e-4) && near(part("u", 0).fill_color.g, 0, 1e-4));  // (ints and a float: read as 0..255)
    CHECK(count("v") == 3 && near(part("v", 0).fill_color.r, 0.6667, 1e-4) && near(part("v", 0).fill_color.b, 0.6, 1e-4));

    // The keys of t2c are string literals: commas, colons, brackets, blanks and escaped quotes belong to them
    CHECK(audit_scene("        a = Text(\"a, b c\", t2c={\"a, b\": RED})\n        b = Text(\"key: val\", t2c={\"key:\": RED})\n"
                      "        c = Text(\"xb b\", t2c={\" b\": RED})\n        d = Text(\"f(x) y\", t2c={\"f(\": RED, \")\": BLUE})\n"
                      "        e = Text(\"say \\\"q\\\" x\", t2c={\"\\\"q\\\"\": GREEN})\n        self.add(a, b, c, d, e)\n", pr, info));
    CHECK(count("a") == 4 && is(part("a", 0).fill_color, 0.9882, 0.3843, 0.3333) && is(part("a", 2).fill_color, 0.9882, 0.3843, 0.3333) && is(part("a", 3).fill_color, 1, 1, 1));
    CHECK(count("b") == 7 && is(part("b", 3).fill_color, 0.9882, 0.3843, 0.3333) && is(part("b", 4).fill_color, 1, 1, 1));
    CHECK(count("c") == 3 && is(part("c", 1).fill_color, 1, 1, 1) && is(part("c", 2).fill_color, 0.9882, 0.3843, 0.3333));
    CHECK(count("d") == 5 && is(part("d", 1).fill_color, 0.9882, 0.3843, 0.3333) && is(part("d", 2).fill_color, 1, 1, 1) && is(part("d", 3).fill_color, 0.3451, 0.7686, 0.8667));
    CHECK(count("e") == 7 && is(part("e", 2).fill_color, 1, 1, 1) && is(part("e", 3).fill_color, 0.5137, 0.7569, 0.4039) && is(part("e", 5).fill_color, 0.5137, 0.7569, 0.4039));

    // A key that is computed is written out as its string
    CHECK(audit_scene("        i = 1\n        t = Text(\"a2\", t2c={str(i + 1): PURE_RED})\n        self.add(t)\n", pr, info));
    CHECK(count("t") == 2 && is(part("t", 0).fill_color, 1, 1, 1) && is(part("t", 1).fill_color, 1, 0, 0));

    // Two styles for one character: ValueError in Manim ("Ambiguous style for text 'b'")
    CHECK(audit_scene("        t = Text(\"abc\", t2c={\"ab\": RED, \"bc\": BLUE})\n        self.add(t)\n", pr, info));
    CHECK(!info.warnings.empty());

    // disable_ligatures: an invisible dot of 36 points for every blank, also when fill_opacity is given
    CHECK(audit_scene("        t = Text(\"a b\", disable_ligatures=True, fill_opacity=0.7)\n        self.add(t)\n", pr, info));
    CHECK(count("t") == 3 && part("t", 1).points.size() == 36 && part("t", 1).fill_opacity == 0 && part("t", 1).stroke_opacity == 0 && near(part("t", 0).fill_opacity, 0.7));

    // should_center=False: the text stays where it is in the SVG, which starts at (30, 20) (Manim: centre [37.11, 27.36] here)
    CHECK(audit_scene("        t = Text(\"ab\", should_center=False)\n        m = MarkupText(\"ab\", should_center=False)\n        self.add(t, m)\n", pr, info));
    for (const char* id : {"t", "m"}) {
        CHECK(info.objects.count(id) && info.objects[id]);
        if (!info.objects.count(id) || !info.objects[id]) continue;
        mc::Vec3 at = info.objects[id]->get_center();
        CHECK(at.x > 30.2 && at.x < 30.2 + info.objects[id]->width() / 0.05 && at.y > 20 && at.y < 45);
    }

    // A text wider than pixel_width points is wrapped by Pango
    CHECK(audit_scene("        t = Text(\"aaaa aaaa aaaa aaaa aaaa aaaa aaaa aaaa\")\n        self.add(t)\n", pr, info));
    if (info.objects.count("t") && info.objects["t"]) {
        double one_line = info.objects["t"]->height();
        pr.pixel_width = 60;
        mc::evaluate(pr, 0, &info);
        CHECK(info.objects.count("t") && info.objects["t"] && info.objects["t"]->height() > 1.8 * one_line);
    }

    // "\r" is a carriage return for the importer too
    CHECK(audit_scene("        t = Text(\"a\\rb\")\n        self.add(t)\n", pr, info));
    CHECK(!pr.objects.empty() && pr.objects[0].params.value("text", std::string()) == "a\rb");

    // Positional arguments in the order of Manim's signature: fill_opacity, stroke_width, color, font_size
    CHECK(audit_scene("        t = Text(\"ab\", 0.5, 2, YELLOW, 60)\n        self.add(t)\n", pr, info));
    CHECK(count("t") == 2 && near(part("t", 0).fill_opacity, 0.5) && near(part("t", 0).stroke_width, 2) && is(part("t", 0).fill_color, 0.9686, 0.851, 0.4353) &&
          is(part("t", 0).stroke_color, 1, 1, 1));
    CHECK(info.objects.count("t") && info.objects["t"] && near(info.objects["t"]->attrs["text_font_size"], 60));

    // MarkupText is what Pango draws: one line under both letters, a box behind them (first), a double line in its own colour
    CHECK(audit_scene("        u = MarkupText(\"<u>ab</u>\")\n        b = MarkupText('<span background=\"red\">ab</span>')\n"
                      "        d = MarkupText('<span underline=\"double\" underline_color=\"green\">ab</span>')\n        self.add(u, b, d)\n", pr, info));
    CHECK(count("u") == 3 && part("u", 2).points.size() == 20 && is(part("u", 2).fill_color, 1, 1, 1));
    CHECK(count("b") == 3 && part("b", 0).points.size() == 20 && is(part("b", 0).fill_color, 1, 0, 0) && is(part("b", 0).stroke_color, 1, 1, 1));
    CHECK(count("d") == 4 && part("d", 3).points.size() == 20 && is(part("d", 2).fill_color, 0, 0.502, 0) && is(part("d", 3).fill_color, 0, 0.502, 0));

    // Paragraph: _set_line_alignment, _set_all_lines_to_initial_positions, lines_text
    CHECK(audit_scene("        p = Paragraph(\"a\", \"bbbb\")\n        p._set_line_alignment(\"right\", 0)\n"
                      "        q = Paragraph(\"a\", \"bbbb\", alignment=\"right\")\n        q._set_all_lines_to_initial_positions()\n"
                      "        r = Paragraph(\"a\", \"bbbb\")\n        r.lines_text.set_opacity(0.5)\n        self.add(p, q, r)\n", pr, info));
    CHECK(count("p") == 2 && near(part("p", 0).get_critical_point(mc::RIGHT).x, info.objects["p"]->get_critical_point(mc::RIGHT).x, 1e-9));
    CHECK(count("q") == 2 && std::abs(part("q", 0).get_critical_point(mc::LEFT).x - part("q", 1).get_critical_point(mc::LEFT).x) < 0.15 &&
          part("q", 1).get_critical_point(mc::RIGHT).x - part("q", 0).get_critical_point(mc::RIGHT).x > 0.5);
    CHECK(count("r") == 2 && part("r", 1).submobjects.size() == 4 && near(part("r", 1).submobjects[3]->fill_opacity, 0.5));

    // Code: paragraph_config goes whole to Paragraph (fill_opacity), background_config to the rectangle (stroke_opacity);
    // the line numbers keep the white outline colour
    CHECK(audit_scene("        c = Code(code_string=\"x = 1\", language=\"python\", background_config={\"stroke_opacity\": 0.3}, paragraph_config={\"fill_opacity\": 0.5})\n"
                      "        self.add(c)\n", pr, info));
    CHECK(count("c") == 3 && near(part("c", 0).stroke_opacity, 0.3));
    if (count("c") == 3 && !part("c", 1).submobjects.empty() && !part("c", 1).submobjects[0]->submobjects.empty()) {
        auto& number = *part("c", 1).submobjects[0]->submobjects[0];
        CHECK(near(number.fill_opacity, 0.5) && is(number.fill_color, 0.8, 0.8, 0.8) && is(number.stroke_color, 1, 1, 1));
        CHECK(part("c", 2).submobjects.size() == 1 && part("c", 2).submobjects[0]->submobjects.size() == 3 &&
              near(part("c", 2).submobjects[0]->submobjects[0]->fill_opacity, 0.5));
    } else CHECK(false);

    // become(): the parts of both objects are aligned (Manim: 32, 40 and 32 points in g and in h afterwards)
    CHECK(audit_scene("        g = VGroup(Circle(), Triangle())\n        h = VGroup(Square(), Star(), Dot())\n        g.become(h)\n        self.add(g, h)\n", pr, info));
    for (const char* id : {"g", "h"})
        CHECK(count(id) == 3 && part(id, 0).points.size() == 32 && part(id, 1).points.size() == 40 && part(id, 2).points.size() == 32);

    // Text.text is the text without blanks (an index into the glyphs), original_text the argument; the open slice stays a
    // slice in what the runner writes
    {
        mc::FlatScript flat;
        std::string why;
        CHECK(mc::run_script("from manim import *\n\nclass A(Scene):\n    def construct(self):\n        t = Text(\"ab cd\")\n"
                             "        t[t.text.find(\"cd\"):].set_color(RED)\n        u = Text(t.text + t.original_text)\n        self.add(t, u)\n",
                             "a.py", "A", flat, why));
        CHECK(flat.code.find("text_1[2:].set_color(RED)") != std::string::npos);
        CHECK(flat.code.find("Text(\"abcdab cd\")") != std::string::npos);
    }
}
