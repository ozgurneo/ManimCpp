// ManimCpp entry point: GUI by default, plus a command line for batch work.
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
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
    return true;
}

int main(int argc, char** argv) {
    startup_mark("main");
    prepare_environment(fs::absolute(fs::path(argv[0])).parent_path().string());
    set_executable_dir(fs::absolute(fs::path(argv[0])).parent_path().string());
    set_program_path(fs::absolute(fs::path(argv[0])).string());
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
        std::printf("encoder: %s, frame threads: %d\n", pick_video_encoder(s).c_str(),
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
        if (!import_script(argv[2], p, &notes, &err, &issues)) { std::fprintf(stderr, "error: %s\n", err.c_str()); return 1; }
        std::string out = argc >= 4 ? argv[3] : fs::path(argv[2]).replace_extension(".json").string();
        if (!p.save(out, &err)) { std::fprintf(stderr, "error: %s\n", err.c_str()); return 1; }
        std::printf("%zu objects, %zu steps -> %s\n", p.objects.size(), p.steps.size(), out.c_str());
        for (auto& n : issues) std::printf("  %s\n", n.c_str());
        for (auto& n : notes) std::printf("  %s\n", n.c_str());
        return 0;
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
        auto whole = [&](const std::string& id) -> MobPtr { auto it = info.objects.find(id); return it == info.objects.end() ? nullptr : it->second; };
        json out = json::array();
        for (int i = 3; i < argc; ++i) {
            std::string a = argv[i];
            bool len = a.rfind("len:", 0) == 0;
            if (len) a.erase(0, 4);
            MobPtr m = whole(a);
            if (!m && a.find_first_of("[.") != std::string::npos) m = object_part(whole, a);
            if (!m || (!len && m->points.empty())) {
                std::fprintf(stderr, "error: no value for '%s'\n", a.c_str());
                for (auto& w : info.warnings) std::fprintf(stderr, "  %s\n", w.c_str());
                return 1;
            }
            if (len) out.push_back(m->submobjects.size());
            else out.push_back(m->points[0].x);
        }
        std::printf("%s\n", out.dump().c_str());
        return 0;
    }
    // `trackers script.py`: every value each ValueTracker has at a frame of the timeline (ascending, each once).
    if (cmd == "trackers" && argc >= 3) {
        Project p;
        if (!load(argv[2], p)) return 1;
        std::map<std::string, std::set<double>> values;
        EvalOptions o;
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
