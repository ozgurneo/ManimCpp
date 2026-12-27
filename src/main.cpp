// ManimCpp entry point: GUI by default, plus a command line for batch work.
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <functional>
#include <sstream>
#include <algorithm>
#include <string>
#include <thread>
#include <vector>

#ifndef MANIMCPP_NO_GUI
#include "app/gui.h"
#endif
#include "app/tasks.h"
#include "model/manim_api.h"
#include "model/project.h"
#include "model/py_run.h"
#include "model/registry.h"

using namespace mc;
namespace fs = std::filesystem;

static void usage() {
    std::printf(
        "ManimCpp - C++ Manim with a graphical editor\n\n"
        "  manimcpp [project.json]                    open the editor\n"
        "  manimcpp render  project.json out.mp4 [--encoder auto|cpu|h264_nvenc|h264_qsv|h264_amf] [--threads N]\n"
        "                   [--fast]   (the timeline is played once: much quicker with updaters, not always pixel-exact)\n"
        "                                             render a video with the C++ engine (all CPU cores;\n"
        "                                             GPU video encoder when one is available)\n"
        "  manimcpp frame   project.json t out.png [--all]   render one frame at time t\n"
        "  manimcpp python  project.json [out.py]     export Manim Python code\n"
        "  manimcpp import  scene.py [out.json]       rebuild a project from Manim Python code\n"
        "  manimcpp manimize scene.py [--force]       scene_manimized.py: the script with the results of its computations\n"
        "                                             written in (needs only Manim), and scene_value_updater.py\n"
        "  manimcpp info    project.json              timeline, warnings, coverage\n"
        "  manimcpp classes                           list every Manim class and its status\n"
        "  manimcpp coverage                          what the C++ engine covers of the synced Manim API\n"
        "  manimcpp --screenshot out.png [project]    (testing) save a screenshot of the editor\n");
}

// A project file, or a Manim script (.py), which is imported as the editor does when it opens one.
static bool load(const char* path, Project& p) {
    std::string err;
    bool python = fs::path(path).extension() == ".py";
    if (!(python ? import_script(path, p, nullptr, &err) : p.load(path, &err))) { std::fprintf(stderr, "error: %s\n", err.c_str()); return false; }
    prepare_formulas(p);
    return true;
}

int main(int argc, char** argv) {
    struct Flush { ~Flush() { std::fflush(stdout); } } flush;  // before the libraries shut down: what is printed was lost there now and then
    startup_mark("main");
    const fs::path program = fs::path(program_file(argv[0]));
    prepare_environment(program.parent_path().string());
    set_executable_dir(program.parent_path().string());
    set_program_path(program.string());
    std::string api_path = find_data_file("manim_api.json");
    if (!manim_api().load(api_path)) std::fprintf(stderr, "note: Manim API not loaded (%s); run tools/sync_manim.py\n", manim_api().error.c_str());
    startup_mark("Manim API read (data/manim_api.json)");
    Registry::get().rebuild();
    startup_mark("registry built");

    std::string cmd = argc > 1 ? argv[1] : "";
    if (cmd == "-h" || cmd == "--help") { usage(); return 0; }
    if (cmd == "render" && argc >= 4) {
        Project p;
        if (!load(argv[2], p)) return 1;
        Settings s;
        bool fast = false;
        for (int i = 4; i < argc; ++i) {
            if (std::strcmp(argv[i], "--fast") == 0) fast = true;
            else if (i + 1 >= argc) break;
            else if (std::strcmp(argv[i], "--encoder") == 0) s.encoder = argv[++i];
            else if (std::strcmp(argv[i], "--threads") == 0) s.threads = std::atoi(argv[++i]);
        }
        std::printf("encoder: %s, frame threads: %d\n", pick_video_encoder(s, p.pixel_width, p.pixel_height).c_str(),
                    s.threads > 0 ? s.threads : (int)std::max(1u, std::thread::hardware_concurrency()));
        std::string err;
        int last = -1;
        bool ok = export_video(p, argv[3], s, [&](double f) {
            int pct = (int)(f * 100);
            if (pct / 10 != last / 10) { std::printf("  %3d%%\n", pct); std::fflush(stdout); }
            last = pct;
            return true;
        }, &err, fast);
        if (!ok) { std::fprintf(stderr, "render failed: %s\n", err.c_str()); return 1; }
        std::printf("wrote %s\n", argv[3]);
        return 0;
    }
    if (cmd == "frame" && argc >= 5) {
        Project p;
        if (!load(argv[2], p)) return 1;
        EvalOptions o;
        o.show_all = argc > 5 && std::strcmp(argv[5], "--all") == 0;
        return export_frame_png(p, std::atof(argv[3]), argv[4], -1, -1, o) ? 0 : 1;
    }
    // For tools/compare_scene.py: `frames p.json folder t t ...` writes folder/0.png, 1.png ...; `points p.json t` prints
    // every object at that time (points, colours, widths, submobjects) as JSON.
    if (cmd == "frames" && argc >= 5) {
        Project p;
        if (!load(argv[2], p)) return 1;
        for (int i = 4; i < argc; ++i)
            if (!export_frame_png(p, std::atof(argv[i]), (fs::path(argv[3]) / (std::to_string(i - 4) + ".png")).string(), -1, -1, EvalOptions())) return 1;
        return 0;
    }
    if (cmd == "points" && argc >= 4) {
        Project p;
        if (!load(argv[2], p)) return 1;
        EvalInfo info;
        evaluate(p, std::atof(argv[3]), &info);
        std::function<json(const VMobject&)> dump = [&](const VMobject& m) {
            auto colour = [](const Color& c, double opacity) { return json::array({c.r, c.g, c.b, opacity}); };
            json o{{"type", m.type_name}, {"fill", colour(m.fill_color, m.fill_opacity)}, {"stroke", colour(m.stroke_color, m.stroke_opacity)},
                   {"width", m.stroke_width}, {"z", m.z_index}, {"gradient", !m.fill_gradient.empty() || !m.stroke_gradient.empty() || m.sheen_factor != 0 || !m.stroke_opacities.empty()}};
            json pts = json::array(), sub = json::array();
            for (auto& q : m.points) pts.push_back({q.x, q.y, q.z});
            for (auto& c : m.submobjects) sub.push_back(dump(*c));
            o["points"] = pts;
            o["sub"] = sub;
            return o;
        };
        json out{{"total", info.total}, {"visible", info.visible}, {"warnings", info.warnings}, {"python_only", info.python_only_objects + info.python_only_animations},
                 {"step_start", info.step_start}, {"step_frames", info.step_frames}};
        for (auto& [id, m] : info.objects) if (m) out["objects"][id] = dump(*m);
        std::printf("%s\n", out.dump(-1, ' ', false, json::error_handler_t::replace).c_str());
        return 0;
    }
    // `fastcheck p.json [folder]`: the fast render against the exact one, frame by frame and without a video in between. Every
    // picture of the one pass (each_picture, drawn in layers as export_video does) is compared with evaluate(p, its time), and
    // the frames with the list the exact export makes. Prints JSON; with a folder, the pictures of the frames that differ.
    if (cmd == "fastcheck" && argc >= 3) {
        Project p;
        if (!load(argv[2], p)) return 1;
        EvalInfo info;
        evaluate(p, 1e18, &info);
        std::vector<double> shots;  // (export_video_with: the times of the exact render)
        const double total = std::max(info.total, 1.0 / p.fps);
        for (size_t k = 0; k < info.step_frames.size(); ++k)
            for (int j = 0; j < info.step_frames[k]; ++j)
                shots.push_back(std::min(total, info.step_start[k] + (info.step_frozen[k] ? 0 : j) / (double)p.fps));
        auto cam = p.camera();
        Frame fast(cam.pixel_width, cam.pixel_height), exact(cam.pixel_width, cam.pixel_height);
        LayerPlanner planner;
        LayerStore store;
        EvalOptions one, single;
        single.only_picture = true;
        json differ = json::array(), times = json::array();
        size_t frame = 0, wrong_time = 0;
        std::vector<std::vector<uint8_t>> drawn;  // the exact pictures, to compare with those of another order below
        std::vector<double> drawn_at;
        one.each_picture = [&](double when, Scene& s, int repeat, const EvalInfo&) {
            wrong_time += frame + repeat > shots.size() || std::abs(shots[frame] - when) > 1e-9;
            CameraConfig view = cam;
            view.view = s.camera;
            store.draw(fast, s.mobjects, view, planner.plan(s.mobjects, view));
            for (int k = 0; k < repeat; ++k, ++frame) {  // (a picture that stands for several frames: each of them)
                if (k > 0 && (frame >= shots.size() || shots[frame] == shots[frame - 1])) continue;
                const double time = frame < shots.size() ? shots[frame] : when;
                Scene e = evaluate(p, time, nullptr, single);
                view.view = e.camera;
                render_mobjects(exact, e.mobjects, view);
                if (drawn.size() * exact.stride() * exact.height() < 1500000000ull) {
                    drawn.emplace_back(exact.data(), exact.data() + (size_t)exact.stride() * exact.height());
                    drawn_at.push_back(time);
                }
                int worst = 0;
                long long pixels = 0;
                const uint8_t *a = fast.data(), *b = exact.data();
                for (int y = 0; y < fast.height(); ++y)
                    for (int x = 0; x < fast.width(); ++x) {
                        int d = 0;
                        for (int c = 0; c < 4; ++c) d = std::max(d, std::abs(a[y * fast.stride() + 4 * x + c] - b[y * exact.stride() + 4 * x + c]));
                        worst = std::max(worst, d);
                        pixels += d > 0;
                    }
                if (worst == 0) continue;
                differ.push_back({{"frame", frame}, {"time", time}, {"repeat", repeat}, {"max", worst}, {"pixels", pixels}});
                if (argc >= 4 && differ.size() <= 12) {
                    fs::create_directories(argv[3]);
                    fast.write_png((fs::path(argv[3]) / (std::to_string(frame) + "_fast.png")).string());
                    exact.write_png((fs::path(argv[3]) / (std::to_string(frame) + "_exact.png")).string());
                }
            }
        };
        EvalInfo scratch;
        evaluate(p, 1e18, &scratch, one);
        // a frame does not depend on the frames asked before: the same ones from the last to the first
        json order = json::array();
        for (size_t k = drawn.size(); k-- > 0;) {
            Scene e = evaluate(p, drawn_at[k], nullptr, single);
            CameraConfig view = cam;
            view.view = e.camera;
            render_mobjects(exact, e.mobjects, view);
            if (!std::equal(drawn[k].begin(), drawn[k].end(), exact.data())) order.push_back(drawn_at[k]);
        }
        json out{{"frames", frame}, {"frames_exact", shots.size()}, {"wrong_time", wrong_time}, {"one_pass", info.one_pass}, {"order", order},
                 {"total", info.total}, {"warnings", info.warnings}, {"differ", differ}};
        std::printf("%s\n", out.dump(-1, ' ', false, json::error_handler_t::replace).c_str());
        return differ.empty() && order.empty() && frame == shots.size() && !wrong_time ? 0 : 2;
    }
    if (cmd == "python" && argc >= 3) {
        Project p;
        if (!load(argv[2], p)) return 1;
        std::string code = p.to_python();
        if (argc >= 4) std::ofstream(argv[3]) << code;
        else std::fputs(code.c_str(), stdout);
        return 0;
    }
    if (cmd == "import" && argc >= 3) {
        Project p;
        std::vector<std::string> notes, issues;
        std::string err;
        if (!import_script(argv[2], p, &notes, &err, &issues, argc >= 5 ? argv[4] : "")) { std::fprintf(stderr, "error: %s\n", err.c_str()); return 1; }
        std::string out = argc >= 4 ? argv[3] : fs::path(argv[2]).replace_extension(".json").string();
        if (!p.save(out, &err)) { std::fprintf(stderr, "error: %s\n", err.c_str()); return 1; }
        std::printf("%zu objects, %zu steps -> %s\n", p.objects.size(), p.steps.size(), out.c_str());
        for (auto& n : issues) std::printf("  %s\n", n.c_str());
        for (auto& n : notes) std::printf("  %s\n", n.c_str());
        return 0;
    }
    if (cmd == "manimize" && argc >= 3) {
        bool force = argc >= 4 && std::strcmp(argv[3], "--force") == 0;
        auto r = manimize_script(argv[2], force, Settings(), [](const std::string& line) { std::printf("%s\n", line.c_str()); std::fflush(stdout); });
        return r == Manimized::Done || r == Manimized::Nothing ? 0 : 1;
    }
    if (cmd == "info" && argc >= 3) {
        Project p;
        if (!load(argv[2], p)) return 1;
        EvalInfo info;
        evaluate(p, 1e18, &info);
        std::printf("Total %.2f s, %zu objects, %zu steps\n", info.total, p.objects.size(), p.steps.size());
        for (size_t i = 0; i < p.steps.size(); ++i)
            std::printf("  step %zu %-6s start %6.2f  dur %5.2f\n", i + 1, step_kind_name(p.steps[i].kind), info.step_start[i],
                        info.step_duration[i]);
        for (auto& w : info.warnings) std::printf("  warning: %s\n", w.c_str());
        std::printf("Python-only: %d objects, %d animations\n", info.python_only_objects, info.python_only_animations);
        return 0;
    }
    // For tools/flatten_manim.py. `value script.py name ...`: after the whole timeline, the number of each ValueTracker named
    // (`len:name`: how many submobjects that object or part has), as a JSON list.
    if (cmd == "value" && argc >= 4) {
        Project p;
        if (!load(argv[2], p)) return 1;
        EvalInfo info;
        evaluate(p, 1e18, &info);
        json out = json::array();
        std::vector<std::string> lines;
        { std::ifstream in(argv[2], std::ios::binary); for (std::string l; std::getline(in, l);) lines.push_back(l); }
        for (int i = 3; i < argc; ++i) {
            std::string a = argv[i];
            bool len = a.rfind("len:", 0) == 0, family = a.rfind("family:", 0) == 0;
            if (len) a.erase(0, 4);
            if (family) { a.erase(0, 7); len = true; }
            const bool points = a.rfind("points:", 0) == 0;  // points:name: how many points it has itself
            if (points) { a.erase(0, 7); len = true; }
            const bool tex = a.rfind("tex:", 0) == 0;  // tex:name: the tex_string of a formula or a part of one
            if (tex) { a.erase(0, 4); len = true; }
            MobPtr m = named_object(p, info, a);
            if (const std::string part = m || !len ? a : part_behind_name(lines, a); part != a) m = named_object(p, info, part);
            if (!m || (!len && m->points.empty())) {
                std::fprintf(stderr, "error: no value for '%s'\n", a.c_str());
                for (auto& w : info.warnings) std::fprintf(stderr, "  %s\n", w.c_str());
                return 1;
            }
            if (tex) out.push_back(m->tex_string);
            else if (points) out.push_back(m->points.size());
            else if (family) {  // get_family(): [indices that lead to the member, whether it has points], for each
                json list = json::array();
                std::function<void(const VMobject&, const std::string&)> walk = [&](const VMobject& x, const std::string& path) {
                    list.push_back(json::array({path, x.has_points()}));
                    for (size_t k = 0; k < x.submobjects.size(); ++k) walk(*x.submobjects[k], path + "[" + std::to_string(k + (x.has_points() ? 1 : 0)) + "]");
                };
                walk(*m, "");
                out.push_back(list);
            }
            // Mobject.__len__: the submobjects, and the mobject itself when it has points (split())
            else if (len) out.push_back(m->submobjects.size() + (m->has_points() && !m->graph_info && m->type_name != "VDict" ? 1 : 0));
            else out.push_back(m->points[0].x);
        }
        std::printf("%s\n", out.dump().c_str());
        return 0;
    }
    // `flatten script.py [--scene Name]`: what the runner (py_run.cpp) makes of a script, as JSON (tools/compare_flatten.py)
    if (cmd == "flatten" && argc >= 3) {
        std::ifstream in(argv[2], std::ios::binary);
        std::stringstream text;
        text << in.rdbuf();
        FlatScript flat;
        std::string why;
        if (!run_script(text.str(), argv[2], argc > 4 ? argv[4] : "", flat, why)) { std::fprintf(stderr, "error: %s\n", why.c_str()); return 1; }
        json tables = json::object();
        for (auto& [id, t] : flat.tables) tables[id] = {{"keys", t.keys}, {"rows", t.rows}};
        std::printf("%s\n", json{{"code", flat.code}, {"tables", tables}, {"notes", flat.notes}}.dump().c_str());
        return 0;
    }
    // `trackers script.py`: every value each ValueTracker has at a frame of the timeline (ascending, each once).
    if (cmd == "trackers" && argc >= 3) {
        Project p;
        if (!load(argv[2], p)) return 1;
        std::map<std::string, std::set<double>> values;
        EvalOptions o;
        o.no_traces = true;  // (evaluate draws the traces last, from the finished timeline: no tracker depends on them, and
                             // each one costs an evaluation per frame it has traced)
        o.each_frame = [&](double, const std::map<std::string, MobPtr>& objects) {
            for (auto& [id, m] : objects)
                if (m && m->type_name == "ValueTracker" && !m->points.empty()) values[id].insert(m->points[0].x);
        };
        EvalInfo info;
        evaluate(p, 1e18, &info, o);
        json out = {{"fps", p.fps}, {"total", info.total}, {"values", json::object()}};
        for (auto& [id, v] : values) out["values"][id] = std::vector<double>(v.begin(), v.end());
        std::printf("%s\n", out.dump().c_str());
        return 0;
    }
    if (cmd == "classes") {
        auto& reg = Registry::get();
        int n = 0, t = 0;
        for (auto& m : reg.mobjects()) { std::printf("mobject   %-32s %-22s %s\n", m.name.c_str(), m.category.c_str(), m.native ? "C++" : "python"); n += m.native; t++; }
        for (auto& a : reg.animations()) { std::printf("animation %-32s %-22s %s\n", a.name.c_str(), a.category.c_str(), a.native ? "C++" : "python"); if (a.animate_method.empty()) { n += a.native; t++; } }
        std::printf("%d of %d Manim classes native (Manim %s)\n", n, t, manim_api().manim_version.c_str());
        return 0;
    }
    if (cmd == "coverage") {
        auto& reg = Registry::get();
        auto& api = manim_api();
        int nm = 0, tm = 0, na = 0, ta = 0, nr = 0, have = 0, total = 0;
        for (auto& m : reg.mobjects()) { tm++; nm += m.native; }
        for (auto& a : reg.animations()) { if (!a.animate_method.empty()) continue; ta++; na += a.native; }
        for (auto& r : api.rate_functions) nr += has_rate_func(r);
        std::printf("Manim %s\n", api.manim_version.c_str());
        std::printf("Mobjects:       %d native C++ / %d\n", nm, tm);
        std::printf("Animations:     %d native C++ / %d\n", na, ta);
        std::printf("Rate functions: %d / %zu\n\n", nr, api.rate_functions.size());
        std::printf("Native classes - Manim parameters the C++ version does not have:\n");
        auto list = [&](const char* kind, const std::string& name, const std::vector<ParamDef>& params, const ApiClass* c) {
            if (!c) { std::printf("  %-9s %-22s (not in the synced Manim API)\n", kind, name.c_str()); return; }
            std::string missing;
            int n = 0, t = 0;
            for (auto& p : c->params) {
                if (p.kind == "kwargs") continue;
                t++;
                bool found = false;
                for (auto& d : params) found |= d.name == p.name;
                if (found) n++; else missing += (missing.empty() ? "" : ", ") + p.name;
            }
            have += n; total += t;
            std::printf("  %-9s %-22s %2d/%-2d %s\n", kind, name.c_str(), n, t, missing.c_str());
        };
        for (auto& m : reg.mobjects())
            if (m.native) list("mobject", m.name, m.params, api.mobjects.count(m.name) ? &api.mobjects.at(m.name) : nullptr);
        for (auto& a : reg.animations())
            if (a.native && a.animate_method.empty())
                list("animation", a.name, a.params, api.animations.count(a.name) ? &api.animations.at(a.name) : nullptr);
        std::printf("Parameters of native classes: %d / %d\n\nNot ported (rendered by Python Manim):\n  mobjects:  ", have, total);
        for (auto& m : reg.mobjects()) if (!m.native) std::printf(" %s", m.name.c_str());
        std::printf("\n  animations:");
        for (auto& a : reg.animations()) if (!a.native) std::printf(" %s", a.name.c_str());
        std::printf("\n");
        return 0;
    }
#ifdef MANIMCPP_NO_GUI
    usage();
    return 0;
#else
    GuiOptions opt;
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--screenshot") == 0 && i + 1 < argc) opt.screenshot_path = argv[++i];
        else if (std::strcmp(argv[i], "--time") == 0 && i + 1 < argc) opt.time = std::atof(argv[++i]);
        else if (std::strcmp(argv[i], "--select") == 0 && i + 1 < argc) opt.select = argv[++i];
        else if (std::strcmp(argv[i], "--window") == 0 && i + 1 < argc) opt.window = argv[++i];
        else if (std::strcmp(argv[i], "--size") == 0 && i + 1 < argc) {  // WxH: the window (screenshots for the Store)
            int w = 0, h = 0;
            if (std::sscanf(argv[++i], "%dx%d", &w, &h) == 2 && w >= 640 && h >= 480) { opt.width = w; opt.height = h; }
        }
        else if (std::strcmp(argv[i], "--guide") == 0 && i + 1 < argc) opt.guide = argv[++i];
        else if (std::strcmp(argv[i], "--render-cache") == 0 && i + 1 < argc) opt.render_cache = argv[++i];
        else if (std::strcmp(argv[i], "--links") == 0) opt.links = true;
        else if (std::strcmp(argv[i], "--follow") == 0) opt.follow = true;
        else if (std::strcmp(argv[i], "--player") == 0) opt.player = true;
        else if (std::strcmp(argv[i], "--folder") == 0 && i + 1 < argc) opt.folder = argv[++i];
        else if (std::strcmp(argv[i], "--drop") == 0 && i + 1 < argc) opt.drop = argv[++i];
        else if (argv[i][0] != '-') opt.project_path = argv[i];
    }
    return run_gui(opt);
#endif
}
