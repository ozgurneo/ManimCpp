// Audit against Manim 0.22.1, area "images_points": scenes whose numbers were measured in Manim with tools/compare_scene.py.
// Included into main() of test_core.cpp; use audit_scene(body, pr, info, t, &notes) and CHECK.
{
    mc::Project pr;
    mc::EvalInfo info;
    std::vector<std::string> notes;
    auto mob = [&](const char* id) -> mc::VMobject& { static mc::VMobject none; auto it = info.objects.find(id); return it != info.objects.end() && it->second ? *it->second : none; };
    // The picture of what is in the scene, 960 x 540 as tools/compare_scene.py renders it; px: one pixel as r, g, b
    auto draw = [&](mc::Frame& f) {
        mc::CameraConfig cc;
        cc.pixel_width = 960; cc.pixel_height = 540;
        std::vector<mc::MobPtr> mobs;
        for (auto& id : info.visible) if (info.objects.count(id) && info.objects[id]) mobs.push_back(info.objects[id]);
        mc::render_mobjects(f, mobs, cc);
    };
    auto px = [](const mc::Frame& f, int x, int y, int k) { return (int)f.data()[(size_t)y * f.stride() + 4 * (size_t)x + (2 - k)]; };

    // Camera.display_image_mobject: an enlarged image is smoothed by PIL (bicubic unless set_resampling_algorithm says nearest or
    // linear), also when it is turned; set_opacity scales the alpha of the pixels, ImageMobject.set_color(color, alpha) takes
    // alpha as its second argument. The pixels are Manim's.
    CHECK(audit_scene("        img = ImageMobject(np.uint8([[63, 0, 0, 0], [0, 127, 0, 0], [0, 0, 191, 0], [0, 0, 0, 255]]))\n        img.height = 3\n"
                      "        a = img.copy().set_resampling_algorithm(RESAMPLING_ALGORITHMS[\"nearest\"]).shift(LEFT * 4)\n"
                      "        b = img.copy().set_resampling_algorithm(RESAMPLING_ALGORITHMS[\"linear\"])\n"
                      "        c = img.copy().shift(RIGHT * 4).rotate(0.3)\n"
                      "        d = ImageMobject(np.uint8([[[255, 0, 0, 128], [0, 255, 0, 255]]])).scale(60).shift(UP * 3).set_opacity(0.5)\n"
                      "        e = ImageMobject(np.uint8([[10, 200]])).scale(60).shift(DOWN * 3).set_color(BLUE, 0.5)\n"
                      "        self.add(Rectangle(width=14, height=0.5, fill_opacity=1, color=GREEN).shift(UP * 3), a, b, c, d, e)\n", pr, info, 0, &notes));
    {
        mc::Frame f(960, 540);
        draw(f);
        const int want[][5] = {{105, 180, 0, 0, 0}, {150, 230, 0, 0, 0}, {240, 300, 191, 191, 191}, {190, 270, 0, 0, 0}, {130, 195, 63, 63, 63}, {165, 215, 0, 0, 0},  // nearest
                               {430, 220, 49, 49, 49}, {480, 270, 80, 80, 80}, {520, 310, 116, 116, 116}, {455, 245, 123, 123, 123},                                 // linear
                               {700, 200, 0, 0, 0}, {750, 270, 130, 130, 130}, {790, 320, 66, 66, 66}, {720, 290, 20, 20, 20}, {760, 240, 19, 19, 19},              // cubic, turned
                               {450, 67, 158, 151, 81}, {510, 67, 131, 193, 103}, {479, 67, 116, 183, 65},                                                             // half opaque on green
                               {460, 472, 44, 98, 110}, {500, 472, 44, 98, 110}, {479, 472, 44, 98, 110}};                                                             // set_color(BLUE, 0.5)
        int off = 0;
        for (auto& w : want) for (int k = 0; k < 3; ++k) off += std::abs(px(f, w[0], w[1], k) - w[2 + k]) > 2;
        CHECK(off == 0);
    }

    // Mobject.rotate uses scipy's matrix (a quarter turn is 0 and 1.0000000000000002) and np.dot; PMobject.ingest_submobjects takes
    // the points and colours of the members. A point cloud is drawn pixel by pixel, so the count of pixels is Manim's.
    CHECK(audit_scene("        a = PointCloudDot(radius=1, density=20, color=RED).shift(RIGHT * 2).scale(1.5)\n        a.rotate(PI / 2, about_point=ORIGIN)\n"
                      "        g = PGroup(PointCloudDot(radius=0.7, color=GREEN), PointCloudDot(radius=0.7, color=BLUE).shift(RIGHT * 2))\n"
                      "        g.ingest_submobjects()\n        g.shift(DOWN * 2 + LEFT * 3)\n        self.add(a, g)\n", pr, info, 0, &notes));
    CHECK(mob("g").points.size() == 332 && mob("g").submobjects.empty() && mob("g").point_colors.size() == 332);
    if (mob("g").point_colors.size() == 332) CHECK(near(mob("g").point_colors[0].r, 0.51373, 2e-3) && near(mob("g").point_colors[331].b, 0.86667, 2e-3));
    CHECK(mob("a").points.size() > 5 && near(mob("a").points[5].x, -0.02112994176310723, 1e-12) && near(mob("a").points[5].y, 1.9280380269789132, 1e-12));
    {
        mc::Frame f(960, 540);
        draw(f);
        int red = 0, green = 0, blue = 0;
        for (int y = 0; y < 540; ++y)
            for (int x = 0; x < 960; ++x) {
                const int r = px(f, x, y, 0), g = px(f, x, y, 1), b = px(f, x, y, 2);
                red += r > 200 && g < 150; green += g > 150 && r < 150 && b < 150; blue += b > 150 && r < 150;
            }
        CHECK(std::abs(red - 5136) <= 12 && std::abs(green - 2543) <= 6 && std::abs(blue - 2543) <= 6);  // (Manim: 5136, 2543, 2543)
    }

    // The frames of an animation: alpha = k / fps / run_time as Manim counts it, the points (1 - alpha) * start + alpha * end, Rotate
    // along path_along_circles with the same matrix. After a quarter turn the points lie on the edges of pixels: the lit pixels
    // stay 5136 in every frame, and the cloud's first row and column are Manim's.
    CHECK(audit_scene("        a = PointCloudDot(radius=1, color=RED, density=20)\n        self.play(a.animate.shift(RIGHT * 2).scale(1.5), run_time=0.4)\n"
                      "        self.play(Rotate(a, PI / 2, about_point=ORIGIN), run_time=0.4)\n        self.play(a.animate.set_color(GREEN), run_time=0.4)\n"
                      "        self.wait(0.1)\n", pr, info, 18 / 30.0, &notes));
    for (int frame : {18, 24, 30, 36}) {
        mc::evaluate(pr, frame / 30.0, &info);
        mc::Frame f(960, 540);
        draw(f);
        int lit = 0, top = 540, left = 960;
        for (int y = 0; y < 540; ++y)
            for (int x = 0; x < 960; ++x)
                if (px(f, x, y, 0) || px(f, x, y, 1) || px(f, x, y, 2)) { ++lit; top = std::min(top, y); left = std::min(left, x); }
        CHECK(std::abs(lit - 5136) <= 12);
        CHECK(frame == 18 ? std::abs(top - 78) <= 1 && std::abs(left - 479) <= 1 : std::abs(top - 38) <= 1 && std::abs(left - 383) <= 1);
        if (frame == 30) CHECK(std::abs(px(f, 480, 60, 0) - 191) <= 2 && std::abs(px(f, 480, 60, 1) - 145) <= 2);  // half the way to GREEN
    }

    // SVGMobject: the numbers of svgelements and SVGMobject for the same text (y still points down here)
    {
        using mc::parse_svg;
        auto box = [](const mc::MobPtr& m, double x0, double x1, double y0, double y1) {
            mc::Vec3 lo{1e9, 1e9, 0}, hi{-1e9, -1e9, 0};
            for (auto& p : m->points) { lo = {std::min(lo.x, p.x), std::min(lo.y, p.y), 0}; hi = {std::max(hi.x, p.x), std::max(hi.y, p.y), 0}; }
            return near(lo.x, x0, 1e-5) && near(hi.x, x1, 1e-5) && near(lo.y, y0, 1e-5) && near(hi.y, y1, 1e-5);
        };
        // a turned or mirrored rect keeps its stroke width, one that is only scaled takes sqrt(|det|)
        auto r = parse_svg("<svg><rect width='30' height='20' stroke='red' stroke-width='2' transform='rotate(30)'/><rect width='30' height='20' rx='3' stroke='red' "
                           "stroke-width='2' transform='scale(2 3) translate(20 9)'/><rect width='30' height='20' stroke='red' stroke-width='2' transform='scale(-2 3)'/></svg>");
        CHECK(r.size() == 3 && near(r[0].mob->stroke_width, 2) && near(r[1].mob->stroke_width, 4.898979485566356, 1e-9) && near(r[2].mob->stroke_width, 2));
        if (r.size() == 3) CHECK(box(r[0].mob, -10, 25.980762, 0, 32.320508) && box(r[1].mob, 40, 100, 27, 87) && box(r[2].mob, -60, 0, 0, 60));
        // an arc is turned into curves after the transform; an arc of zero radius is left out and the pen stays; S takes up a Q as well
        auto a = parse_svg("<svg><path transform='skewX(30) scale(2 0.5)' d='M0 0 A10 5 30 0 1 20 10 L0 30z'/><path d='M0 0 A0 5 0 0 1 20 10 L30 40 L0 40z'/>"
                           "<path d='M0 0 Q10 10 20 0 S30 20 40 0 T60 0 t10 5 s 5 5 9 0'/></svg>");
        CHECK(a.size() == 3 && a[0].mob->points.size() == 28 && a[1].mob->points.size() == 12 && a[2].mob->points.size() == 20);
        if (a.size() == 3) CHECK(near(a[0].mob->width(), 42.999662, 1e-4) && near(a[0].mob->height(), 18.24289, 1e-4) && box(a[2].mob, 0, 79, -13.333333, 20));
        // a <symbol> or <mask> outside <defs> is drawn, a rule counts from its <style> on, a rect without a width is 1 wide
        CHECK(parse_svg("<svg><symbol id='s'><circle r='5'/></symbol><use href='#s' x='30'/><mask><rect width='3' height='3'/></mask><pattern><circle r='9'/></pattern></svg>").size() == 3);
        auto c = parse_svg("<svg><defs><style>.b{stroke:blue}</style></defs><rect class='a' width='9' height='9'/><style>.a{fill:red}</style><rect class='a b' height='20'/></svg>");
        CHECK(c.size() == 2 && c[0].mob->fill_color.r == 0 && c[1].mob->fill_color.r == 1 && c[1].mob->stroke_color.b == 1 && box(c[1].mob, 0, 1, 0, 20));
        // a nested <svg> with its viewBox; what has no paint keeps the colour of its class; fill-opacity replaces the alpha of rgba()
        auto n = parse_svg("<svg><svg x='10' y='20' width='50' height='30' viewBox='0 0 100 100'><circle cx='50' cy='50' r='10' stroke='blue' stroke-width='3'/></svg>"
                           "<polygon points='0,20 10,20 5,30' fill='none'/><rect width='9' height='9' fill='rgba(255,0,0,0.5)' fill-opacity='0.8'/><path d='M0 0h9v9z' fill='url(#g)'/></svg>");
        CHECK(n.size() == 4 && box(n[0].mob, 32, 38, 32, 38) && near(n[0].mob->stroke_width, 0.9));
        if (n.size() == 4) {
            CHECK(near(n[1].mob->stroke_color.b, 0xDD / 255.0, 1e-3) && n[1].mob->fill_opacity == 0);
            CHECK(near(n[2].mob->fill_opacity, 0.8) && n[3].mob->fill_color.r == 0 && n[3].mob->fill_opacity == 1);
        }
    }
    {   // SVGMobject(svg_default=): the paint of what the file leaves open
        auto file = std::filesystem::temp_directory_path() / "manimcpp_test_audit_images.svg";
        std::ofstream(file) << "<svg><circle cx='50' r='4'/><g fill='green'><rect width='9' height='9' stroke='blue'/></g></svg>";
        CHECK(audit_scene("        m = SVGMobject(\"" + file.generic_u8string() + "\", svg_default={\"color\": RED, \"opacity\": 0.5, \"fill_color\": None, \"fill_opacity\": None, "
                          "\"stroke_width\": 2, \"stroke_color\": None, \"stroke_opacity\": None})\n        self.add(m)\n", pr, info, 0, &notes));
        auto& m = mob("m");
        CHECK(m.submobjects.size() == 2);
        if (m.submobjects.size() == 2) {
            auto &a = *m.submobjects[0], &b = *m.submobjects[1];
            CHECK(near(a.fill_color.r, 0xFC / 255.0, 1e-3) && near(a.fill_opacity, 128 / 255.0) && near(a.stroke_width, 2) && near(a.stroke_opacity, 128 / 255.0));
            CHECK(near(b.fill_color.g, 128 / 255.0, 1e-3) && near(b.fill_opacity, 128 / 255.0) && near(b.stroke_color.b, 1) && near(b.stroke_width, 2));
        }
        std::error_code ec;
        std::filesystem::remove(file, ec);
    }
    {   // JPEG and GIF files (Pillow's pixels: a weighted sum of all of them, 13 x 11)
        struct File { const char* hex; long long sum; int mid[4]; };
        const File files[] = {
            {"ffd8ffe000104a46494600010100000100010000ffdb0043000d090a0b0a080d0b0a0b0e0e0d0f13201513121213271c1e17202e2931302e292d2c333a4a3e3336"
             "46372c2d405741464c4e525352323e5a615a50604a51524fffdb0043010e0e0e131113261515264f352d354f4f4f4f4f4f4f4f4f4f4f4f4f4f4f4f4f4f4f4f4f4f"
             "4f4f4f4f4f4f4f4f4f4f4f4f4f4f4f4f4f4f4f4f4f4f4f4f4f4f4f4fffc0001108000b000d03012200021101031101ffc400150001010000000000000000000000"
             "0000000506ffc4001f1000010402020300000000000000000000010002031105210412223381ffc4001501010100000000000000000000000000000204ffc4001c"
             "11010001040300000000000000000000000102000305410471a1ffda000c03010002110311003f009fc7e0c10096e939c7c233a7a87d349ae0451d463a0a298858"
             "d0d1e2362ce9473e646dc22a783a1df7471593b895ffd9",
             4087859, {122, 118, 141, 255}},
            {"ffd8ffe000104a46494600010100000100010000ffdb0043000d090a0b0a080d0b0a0b0e0e0d0f13201513121213271c1e17202e2931302e292d2c333a4a3e3336"
             "46372c2d405741464c4e525352323e5a615a50604a51524fffdb0043010e0e0e131113261515264f352d354f4f4f4f4f4f4f4f4f4f4f4f4f4f4f4f4f4f4f4f4f4f"
             "4f4f4f4f4f4f4f4f4f4f4f4f4f4f4f4f4f4f4f4f4f4f4f4f4f4f4f4fffc2001108000b000d03012100021101031101ffc400150001010000000000000000000000"
             "0000000405ffc40017010003010000000000000000000000000000030405ffda000c030100021003100000019ee1ed6479dfffc400171000030100000000000000"
             "00000000000000010302ffda00080101000105029c0cc4c2423fffc40017110003010000000000000000000000000000010403ffda0008010301013f019772467f"
             "ffc400191100020301000000000000000000000000000102111221ffda0008010201013f0159ae939b4951ffc40017100100030000000000000000000000000000"
             "011031ffda0008010100063f02622bffc400191000030003000000000000000000000000000111314161ffda0008010100013f21e0260d40aa60ffda000c030100"
             "0200030000001011ffc40017110101010100000000000000000000000001001131ffda0008010301013f106cec897fffc4001b1101000202030000000000000000"
             "0000000100112151a1d1f0ffda0008010201013f10c24daedae6372f51db3fffc400191001000301010000000000000000000000010011214181ffda0008010100"
             "013f100417138ff5a9585698218d2dc9ffd9",
             4088682, {122, 116, 154, 255}},
            {"4749463839610d000b00820000abc485ab7f9130c46a307f60ab2e68302e2300000000000021f90401000002002c000000000d000b00000844000b081c28908041"
             "8304071e3c98b0c042860407180c4091e2c001182b0660883123c589143b7a1ca031404701024c0200407125ca972857ca040033e64c97356fae0c08003b",
             3795455, {171, 127, 145, 255}},
        };
        for (auto& f : files) {
            std::string bytes, hex = f.hex;
            for (size_t k = 0; k + 1 < hex.size(); k += 2) bytes += (char)std::stoi(hex.substr(k, 2), nullptr, 16);
            auto im = mc::decode_image(bytes);
            CHECK(im.width == 13 && im.height == 11 && im.rgba.size() == 13 * 11 * 4);
            long long sum = 0;
            for (size_t k = 0; k < im.rgba.size(); ++k) sum += (long long)im.rgba[k] * (long long)(k % 97 + 1);
            CHECK(sum == f.sum);
            for (size_t k = 0; k < 4 && im.rgba.size() == 572; ++k) CHECK(im.rgba[(5 * 13 + 6) * 4 + k] == f.mid[k]);
        }
    }

    // ImageMobject.set_opacity and fade change the picture's own pixels (fade(d) is set_opacity(1 - d), whatever it was); only fade goes
    // on to the submobjects. image_mode "L" is Pillow's grey, 0.299 R + 0.587 G + 0.114 B in 16 bit whole numbers.
    const std::string bmp = (std::filesystem::temp_directory_path() / "manimcpp_audit_mode.bmp").generic_string();
    std::error_code none;
    {
        const unsigned char bytes[58] = {'B', 'M', 58, 0, 0, 0, 0, 0, 0, 0, 54, 0, 0, 0, 40, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 24, 0, 0, 0, 0, 0, 4, 0, 0, 0,
                                         0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 50, 100, 200, 0};
        std::ofstream f(std::filesystem::u8path(bmp), std::ios::binary);
        f.write(reinterpret_cast<const char*>(bytes), 58);
    }
    CHECK(audit_scene("        a = ImageMobject(np.uint8([[0, 255]])).scale(100)\n        a.add(Square(0.4, fill_opacity=1))\n        b = a.copy()\n"
                      "        a.set_opacity(0.3)\n        b.set_opacity(0.5).fade(0.3)\n        c = ImageMobject([[[1, 2, 3], [4, 5, 6]]])\n        self.add(a, b, c)\n        d = a.get_center()\n"
                      "        e = ImageMobject(\"" + bmp + "\", image_mode=\"L\")\n        self.add(e)\n", pr, info, 0, &notes));
    std::filesystem::remove(std::filesystem::u8path(bmp), none);
    CHECK(mob("e").image && mob("e").image->pixels[0] == 124 && mob("e").image->pixels[2] == 124 && mob("e").image->pixels[3] == 255);  // of (200, 100, 50)
    CHECK(near(mob("a").fill_opacity, 0.3) && mob("a").submobjects.size() == 1 && mob("a").submobjects[0]->fill_opacity == 1 && mob("a").submobjects[0]->stroke_opacity == 1);
    CHECK(near(mob("b").fill_opacity, 0.7) && mob("b").submobjects.size() == 1 && near(mob("b").submobjects[0]->fill_opacity, 0.7));
    CHECK(mob("c").image && mob("c").image->width == 2 && mob("c").image->height == 1 && mob("c").image->pixels[6] == 4);
    for (auto& note : notes) CHECK(note.find("get_center") == std::string::npos);  // (a value, no misspelt method)

    // SVGMobject: id_to_vgroup_dict (an element is in the groups around it, not in the one of its own id; the last element with an id
    // has the name; "numbered_group_N" for those without), and the constructor's sheen_factor stays with the empty parent
    {
        const std::string ids = "<svg><defs><g id='glyph'><path id='gp' d='M0 0h5v5z'/><rect width='2' height='1'/></g></defs><g id='body' fill='red'><rect id='r1' width='10' height='10'/>"
                                "<g id='eyes' fill='blue'><circle cx='20' r='4'/><circle cx='30' r='4'/></g><g><path d='M0 20h9v9z'/></g><circle id='tail' cx='50' r='4'/></g>"
                                "<g id='hat'><polygon points='0,40 10,40 5,50'/></g><use href='#glyph' x='60'/><use id='u2' href='#glyph' x='70'/><g id='hat'><path d='M80 0h5v5z'/></g></svg>";
        std::map<std::string, std::string> in;
        auto shapes = mc::parse_svg(ids);
        for (size_t k = 0; k < shapes.size(); ++k) for (auto& name : shapes[k].named) in[name] += (in[name].empty() ? "" : " ") + std::to_string(k);
        CHECK(shapes.size() == 11 && in.size() == 7 && in["body"] == "0 1 2 3 4" && in["eyes"] == "1 2" && in["numbered_group_5"] == "3" && in["hat"] == "10" &&
              in["numbered_group_8"] == "6 7" && in["glyph"] == "8 9" && in["u2"] == "8 9");
        const std::string file = (std::filesystem::temp_directory_path() / "manimcpp_audit_ids.svg").generic_string();
        { std::ofstream f(std::filesystem::u8path(file), std::ios::binary); f << ids; }
        CHECK(audit_scene("        a = SVGMobject(\"" + file + "\", sheen_factor=0.5)\n        a.id_to_vgroup_dict[\"eyes\"].set_color(YELLOW)\n        self.add(a)\n"
                          "        self.play(a.id_to_vgroup_dict[\"body\"].animate.shift(UP), run_time=1)\n", pr, info, 5, &notes));
        CHECK(mob("a").submobjects.size() == 11 && near(mob("a").submobjects[1]->fill_color.b, 0x6F / 255.0, 1e-3) && near(mob("a").submobjects[0]->sheen_factor, 0));
        if (mob("a").submobjects.size() == 11) CHECK(near(mob("a").submobjects[0]->get_critical_point(UP).y, 1.851851851851852, 1e-9) && near(mob("a").submobjects[6]->get_critical_point(UP).y, 0.851851851851852, 1e-9));
        // x.submobjects of something the engine made: its members, for the script to count and go through
        mc::FlatScript flat;
        std::string why;
        CHECK(mc::run_script("from manim import *\nclass A(Scene):\n    def construct(self):\n        s = SVGMobject(\"" + file + "\")\n        n = len(s.submobjects)\n"
                             "        s.submobjects[-1].set_color(RED)\n        for i, m in enumerate(s.submobjects[:2]):\n            m.shift(UP * (n + i))\n        self.add(s)\n", "a.py", "", flat, why));
        CHECK(flat.code.find("svgmobject_1[10].set_color(") != std::string::npos && flat.code.find("svgmobject_1[1].shift([0.0, 12.0, 0.0])") != std::string::npos);
        std::error_code ec;
        std::filesystem::remove(std::filesystem::u8path(file), ec);
    }

    // Transform between point clouds of different length (PMobject.align_points_with_larger: point int(i / n * had), not Bezier curves)
    // and of different colours (interpolate_color: the rgbas point by point); measured in Manim at alpha 0.5
    CHECK(audit_scene("        a = PMobject(stroke_width=2)\n        a.add_points([[0, 0, 0], [1, 0, 0]], color=RED)\n        b = PMobject(stroke_width=6)\n"
                      "        b.add_points([[0, 2, 0], [1, 2, 0], [2, 2, 0], [3, 2, 0], [4, 2, 0]], color=GREEN)\n        b.set_color_by_gradient(BLUE, YELLOW)\n"
                      "        self.play(Transform(a, b), run_time=1, rate_func=linear)\n", pr, info, 0.5, &notes));
    CHECK(mob("a").points.size() == 5 && mob("a").point_colors.size() == 5 && near(mob("a").stroke_width, 4));
    if (mob("a").points.size() == 5 && mob("a").point_colors.size() == 5) {
        const double x[5] = {0, 0.5, 1, 2, 2.5}, red[5] = {0.66667, 0.74461, 0.82255, 0.90049, 0.97843}, blue[5] = {0.6, 0.54608, 0.49216, 0.43824, 0.38431};
        for (int k = 0; k < 5; ++k)
            CHECK(near(mob("a").points[k].x, x[k], 1e-9) && near(mob("a").points[k].y, 1, 1e-9) && near(mob("a").point_colors[k].r, red[k], 1e-4) && near(mob("a").point_colors[k].b, blue[k], 1e-4));
    }
    {   // RESAMPLING_ALGORITHMS is a dict the runner knows: a script picks from it with a name it works out
        mc::FlatScript flat;
        std::string why;
        CHECK(mc::run_script("from manim import *\nclass A(Scene):\n    def construct(self):\n        for n in [\"nearest\", \"cubic\"]:\n"
                             "            self.add(ImageMobject([[1, 2]]).set_resampling_algorithm(RESAMPLING_ALGORITHMS[n]))\n", "a.py", "", flat, why));
        CHECK(flat.code.find("set_resampling_algorithm(0)") != std::string::npos && flat.code.find("set_resampling_algorithm(3)") != std::string::npos);
    }
    {   // a grey PNG of 16 bits (100 and 40000): Pillow cuts at 255, it does not scale
        const unsigned char bytes[] = {
            137, 80, 78, 71, 13, 10, 26, 10, 0, 0, 0, 13, 73, 72, 68, 82, 0, 0, 0, 2, 0, 0, 0, 1, 16, 0, 0, 0, 0, 129, 217,
            252, 21, 0, 0, 0, 13, 73, 68, 65, 84, 120, 156, 99, 96, 72, 153, 227, 0, 0, 2, 169, 1, 65, 208, 169, 134, 171, 0,
            0, 0, 0, 73, 69, 78, 68, 174, 66, 96, 130};
        const std::string file = (std::filesystem::temp_directory_path() / "manimcpp_audit_grey16.png").generic_string();
        { std::ofstream out(std::filesystem::u8path(file), std::ios::binary); out.write(reinterpret_cast<const char*>(bytes), sizeof bytes); }
        auto m = mc::ImageMobject(file);
        CHECK(m->image && m->image->width == 2 && m->image->pixels[0] == 100 && m->image->pixels[4] == 255 && m->image->pixels[7] == 255);
        std::error_code ec;
        std::filesystem::remove(std::filesystem::u8path(file), ec);
    }

    // PMobject.set_color writes every row of rgbas (alpha 1) and is the colour of the points added after it; fade_to goes point by point
    CHECK(audit_scene("        a = PMobject()\n        a.add_points([[0, 0, 0], [1, 0, 0]], alpha=0.4)\n        a.set_color(ORANGE)\n"
                      "        b = PMobject()\n        b.add_points([[0, 1, 0]], color=RED).set_color(GREEN).add_points([[2, 2, 0]])\n"
                      "        c = PMobject()\n        c.add_points([[0, 0, 0], [1, 0, 0]], rgbas=[[1, 0, 0, 1], [0, 0, 1, 0.5]]).fade_to(GREEN, 0.5)\n"
                      "        self.add(a, b, c)\n", pr, info, 0, &notes));
    {
        auto colour = [&](const char* id, size_t k) { auto& m = mob(id); mc::Color c = k < m.point_colors.size() ? m.point_colors[k] : m.stroke_color; c.a = (k < m.point_colors.size() ? c.a : 1) * m.stroke_opacity; return c; };
        const mc::Color orange = mc::parse_color("ORANGE"), green = mc::parse_color("GREEN"), a0 = colour("a", 0), b0 = colour("b", 0), b1 = colour("b", 1), c1 = colour("c", 1);
        CHECK(near(a0.r, orange.r, 1e-6) && near(a0.b, orange.b, 1e-6) && near(a0.a, 1) && near(b0.g, green.g, 1e-6) && near(b1.g, green.g, 1e-6) && near(b0.r, green.r, 1e-6));
        CHECK(near(c1.r, green.r / 2, 1e-6) && near(c1.b, (1 + green.b) / 2, 1e-6) && near(c1.a, 0.75, 1e-6));
        CHECK(pr.to_python().find("null") == std::string::npos);  // (rgbas that are not given are None)
    }

    // rgbas with computed numbers; what the runner writes as an argument has all its digits (an image as wide as the frame ends on the
    // last column of pixels, 959, which 14.22222222 does not reach)
    CHECK(audit_scene("        a = PMobject()\n        a.add_points([[x, 0, 0] for x in range(4)], rgbas=[[x / 4, 0, 1 - x / 4, 1] for x in range(4)])\n        self.add(a)\n", pr, info, 0, &notes));
    CHECK(mob("a").point_colors.size() == 4 && near(mob("a").point_colors[3].r, 0.75) && near(mob("a").point_colors[1].b, 0.75));
    {
        mc::FlatScript flat;
        std::string why;
        CHECK(mc::run_script("from manim import *\nclass A(Scene):\n    def construct(self):\n        s = Square()\n        s.stretch_to_fit_width(config.frame_width)\n"
                             "        s.shift(np.array([1 / 3, 0, 0]))\n        self.add(s)\n", "a.py", "", flat, why));
        CHECK(flat.code.find("stretch_to_fit_width(14.22222222222222") != std::string::npos && flat.code.find("[0.3333333333333333, 0.0, 0.0]") != std::string::npos);
    }
}
