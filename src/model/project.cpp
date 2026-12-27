#include "project.h"

#include "core/tex.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <cstdio>
#include <map>
#include <regex>
#include <set>
#include <sstream>

#include "core/geometry.h"
#include "core/graphing.h"
#include "manim_api.h"

namespace mc {

const char* step_kind_name(StepKind k) {
    switch (k) {
        case StepKind::Play: return "play"; case StepKind::Wait: return "wait"; case StepKind::Add: return "add";
        case StepKind::Remove: return "remove"; case StepKind::Code: return "code"; case StepKind::Camera: return "camera";
        case StepKind::Call: return "call";
    }
    return "play";
}
static StepKind step_kind_from(const std::string& s) {
    if (s == "wait") return StepKind::Wait;
    if (s == "add") return StepKind::Add;
    if (s == "remove") return StepKind::Remove;
    if (s == "code") return StepKind::Code;
    if (s == "camera") return StepKind::Camera;
    if (s == "call") return StepKind::Call;
    return StepKind::Play;
}

const std::vector<std::string>& camera_methods() {
    static const std::vector<std::string> m = {
        "set_camera_orientation", "move_camera", "begin_ambient_camera_rotation", "stop_ambient_camera_rotation",
        "begin_3dillusion_camera_rotation", "stop_3dillusion_camera_rotation", "add_fixed_in_frame_mobjects",
        "add_fixed_orientation_mobjects", "remove_fixed_in_frame_mobjects", "remove_fixed_orientation_mobjects", "activate_zooming",
        "light_source.move_to", "light_source.shift", "should_apply_shading"};
    return m;
}

// ------------------------------------------------------------------ JSON
json Project::to_json() const {
    json j;
    j["format"] = "manimcpp-project";
    j["version"] = 1;
    j["scene_name"] = scene_name;
    if (!scene_base.empty()) j["scene_base"] = scene_base;
    if (special_3d) j["special_3d"] = true;
    j["background"] = background;
    if (!config_background.empty()) j["config_background"] = config_background;
    if (background_opacity != 1.0) j["background_opacity"] = background_opacity;
    if (frame_width > 0) j["frame_width"] = frame_width;
    if (frame_height > 0) j["frame_height"] = frame_height;
    j["pixel_width"] = pixel_width;
    j["pixel_height"] = pixel_height;
    j["fps"] = fps;
    if (three_d) j["three_d"] = true;
    if (near_clip) j["near_clip"] = true;
    j["objects"] = json::array();
    for (auto& o : objects) {
        json jo = {{"id", o.id}, {"type", o.type}, {"params", o.params}, {"add_at_start", o.add_at_start}};
        if (o.start_order > 0) jo["start_order"] = o.start_order;
        if (!o.methods.empty()) {
            jo["methods"] = json::array();
            for (auto& m : o.methods) jo["methods"].push_back({{"name", m.name}, {"params", m.params}});
        }
        j["objects"].push_back(jo);
    }
    j["steps"] = json::array();
    for (auto& s : steps) {
        json js = {{"kind", step_kind_name(s.kind)}, {"label", s.label}};
        if (!s.defines.empty()) js["defines"] = s.defines;
        switch (s.kind) {
            case StepKind::Play:
                js["run_time"] = s.run_time;
                js["lag_ratio"] = s.lag_ratio;
                if (s.group) js["group"] = true;
                if (!s.group_rate_func.empty()) js["group_rate_func"] = s.group_rate_func;
                js["animations"] = json::array();
                for (auto& a : s.anims) js["animations"].push_back({{"type", a.type}, {"params", a.params}});
                if (!s.method.empty()) { js["method"] = s.method; js["params"] = s.params; }  // move_camera(added_anims=[...])
                break;
            case StepKind::Wait: js["duration"] = s.duration; if (s.frozen_frame >= 0) js["frozen_frame"] = s.frozen_frame != 0; if (s.stop_condition) js["stop_condition"] = true;
                if (!s.condition.empty()) { js["condition"] = s.condition; js["max_duration"] = s.max_duration; }
                break;
            case StepKind::Add: case StepKind::Remove:
                js["objects"] = s.objects;
                if (!s.method.empty()) js["method"] = s.method;
                break;
            case StepKind::Code: js["code"] = s.code; js["duration"] = s.duration; break;
            case StepKind::Call: js["objects"] = s.objects; js["code"] = s.code; if (!s.method.empty()) js["method"] = s.method; break;
            case StepKind::Camera:
                js["method"] = s.method; js["params"] = s.params; js["run_time"] = s.run_time;
                if (!s.objects.empty()) js["objects"] = s.objects;
                break;
        }
        if (!s.rate_func.empty()) js["rate_func"] = s.rate_func;
        if (s.skip) js["skip"] = true;
        j["steps"].push_back(js);
    }
    return j;
}

Project Project::from_json(const json& j) {
    Project p;
    p.scene_name = j.value("scene_name", "GeneratedScene");
    p.scene_base = j.value("scene_base", "");
    p.special_3d = j.value("special_3d", false);
    p.background = j.value("background", "#000000");
    p.config_background = j.value("config_background", "");
    p.background_opacity = j.value("background_opacity", 1.0);
    p.frame_width = j.value("frame_width", 0.0);
    p.frame_height = j.value("frame_height", 0.0);
    p.pixel_width = j.value("pixel_width", 1920);
    p.pixel_height = j.value("pixel_height", 1080);
    p.fps = j.value("fps", 30);
    p.three_d = j.value("three_d", false);
    p.near_clip = j.value("near_clip", false);
    if (j.contains("baked") && j["baked"].is_object())
        for (auto& [id, t] : j["baked"].items()) {
            BakedTable table;
            if (t.contains("keys") && t.contains("rows")) { table.keys = t["keys"].get<std::vector<double>>(); table.rows = t["rows"].get<std::vector<std::string>>(); }
            if (!table.keys.empty() && table.keys.size() == table.rows.size()) add_baked_table(id, std::move(table));
        }
    if (j.contains("objects"))
        for (auto& o : j["objects"]) {
            ObjectEntry e;
            e.id = o.value("id", "");
            e.type = o.value("type", "");
            e.params = o.value("params", json::object());
            if ((e.type == "SurroundingRectangle" || e.type == "BackgroundRectangle") && e.params.is_object() && e.params.contains("mobject")) {
                // projects from before the rectangles took *mobjects: the single "mobject" becomes the list
                if (e.params["mobject"].is_string() && !e.params["mobject"].get<std::string>().empty() &&
                    (!e.params.contains("mobjects") || !e.params["mobjects"].is_array() || e.params["mobjects"].empty()))
                    e.params["mobjects"] = json::array({e.params["mobject"]});
                e.params.erase("mobject");
            }
            e.add_at_start = o.value("add_at_start", false);
            e.start_order = o.value("start_order", 0);
            if (o.contains("methods"))
                for (auto& m : o["methods"]) e.methods.push_back({m.value("name", ""), m.value("params", json::object())});
            p.objects.push_back(e);
        }
    if (j.contains("steps"))
        for (auto& s : j["steps"]) {
            Step st;
            st.kind = step_kind_from(s.value("kind", "play"));
            st.label = s.value("label", "");
            st.run_time = s.value("run_time", -1.0);
            st.lag_ratio = s.value("lag_ratio", 0.0);
            st.group = s.value("group", false);
            if (s.contains("frozen_frame") && s["frozen_frame"].is_boolean()) st.frozen_frame = s["frozen_frame"].get<bool>() ? 1 : 0;
            st.stop_condition = s.value("stop_condition", false);
            st.condition = s.value("condition", "");
            st.max_duration = s.value("max_duration", -1.0);
            st.skip = s.value("skip", false);
            st.group_rate_func = s.value("group_rate_func", "");
            st.rate_func = s.value("rate_func", "");
            st.duration = s.value("duration", st.kind == StepKind::Code ? 0.0 : 1.0);
            st.code = s.value("code", "");
            st.method = s.value("method", "");
            if (s.contains("params") && s["params"].is_object()) st.params = s["params"];
            if (s.contains("objects")) st.objects = s["objects"].get<std::vector<std::string>>();
            if (s.contains("defines")) st.defines = s["defines"].get<std::vector<std::string>>();
            if (s.contains("animations"))
                for (auto& a : s["animations"]) st.anims.push_back({a.value("type", ""), a.value("params", json::object())});
            p.steps.push_back(st);
        }
    return p;
}

bool Project::save(const std::string& path, std::string* err) const {
    {   // (an imported script's project goes into its manimcpp_import folder, made here when it is not there yet)
        std::error_code ec;
        std::filesystem::path dir = std::filesystem::path(path).parent_path();
        if (!dir.empty()) std::filesystem::create_directories(dir, ec);
    }
    std::ofstream f(path);
    if (!f) { if (err) *err = "cannot write " + path; return false; }
    json j = to_json();
    {   // the tables of the updaters Python worked out (BakedTable) go into the file with the project that names them
        const std::string text = j.dump();
        for (const std::string head : {"baked('", "baked_value('", "baked_calls('"})
        for (size_t at = text.find(head); at != std::string::npos; at = text.find(head, at + 1)) {
            size_t end = text.find('\'', at + head.size());
            if (end == std::string::npos) break;
            const std::string id = text.substr(at + head.size(), end - at - head.size());
            auto table = baked_table(id);
            if (table && !(j.contains("baked") && j["baked"].contains(id))) j["baked"][id] = {{"keys", table->keys}, {"rows", table->rows}};
        }
    }
    f << j.dump(j.contains("baked") ? -1 : 2);
    return true;
}

bool Project::load(const std::string& path, std::string* err) {
    std::ifstream f(path);
    if (!f) { if (err) *err = "cannot open " + path; return false; }
    try {
        *this = from_json(json::parse(f));
        return true;
    } catch (std::exception& e) {
        if (err) *err = e.what();
        return false;
    }
}

bool Project::load_python(const std::string& path, std::vector<std::string>* notes, std::string* err,
                          std::vector<std::string>* issues, const std::string& scene) {
    std::ifstream f(path);
    if (!f) { if (err) *err = "cannot open " + path; return false; }
    std::stringstream ss;
    ss << f.rdbuf();
    return from_python(scene.empty() ? ss.str() : select_python_scene(ss.str(), scene), *this, notes, err, issues);
}

ObjectEntry* Project::object(const std::string& id) {
    for (auto& o : objects) if (o.id == id) return &o;
    return nullptr;
}
const ObjectEntry* Project::object(const std::string& id) const {
    for (auto& o : objects) if (o.id == id) return &o;
    return nullptr;
}

std::string Project::unique_id(const std::string& type) const {
    std::string base;
    for (char c : type) {
        if (std::isupper((unsigned char)c) && !base.empty() && base.back() != '_') base += '_';
        base += (char)std::tolower((unsigned char)c);
    }
    for (auto& c : base) if (!std::isalnum((unsigned char)c)) c = '_';
    if (base.empty() || std::isdigit((unsigned char)base[0])) base = "obj_" + base;
    // the first free number, in one pass over the objects (a script can make thousands of lines in a loop)
    std::vector<bool> used;
    for (auto& o : objects) {
        if (o.id.size() <= base.size() || o.id.compare(0, base.size(), base) != 0) continue;
        const std::string digits = o.id.substr(base.size());
        if (digits.size() > 7 || digits[0] == '0' || digits.find_first_not_of("0123456789") != std::string::npos) continue;
        size_t n = (size_t)std::atoi(digits.c_str());
        if (n >= used.size()) used.resize(n + 1, false);
        used[n] = true;
    }
    for (size_t i = 1;; ++i)
        if (i >= used.size() || !used[i]) return base + std::to_string(i);
}

static void rename_in_params(json& params, const std::string& a, const std::string& b) {
    for (auto& [k, v] : params.items()) {
        if (v.is_string() && v.get<std::string>() == a) v = b;
        else if (v.is_array())
            for (auto& x : v) if (x.is_string() && x.get<std::string>() == a) x = b;
    }
}

void Project::rename_object(const std::string& a, const std::string& b) {
    if (a == b || object(b)) return;
    for (auto& o : objects) {
        if (o.id == a) o.id = b;
        rename_in_params(o.params, a, b);
        for (auto& m : o.methods) rename_in_params(m.params, a, b);
    }
    for (auto& s : steps) {
        for (auto& an : s.anims) rename_in_params(an.params, a, b);
        for (auto& x : s.objects) if (x == a) x = b;
        for (auto& x : s.defines) if (x == a) x = b;
    }
}

void Project::remove_object(const std::string& id) {
    objects.erase(std::remove_if(objects.begin(), objects.end(), [&](auto& o) { return o.id == id; }), objects.end());
    for (auto& s : steps) {
        s.objects.erase(std::remove(s.objects.begin(), s.objects.end(), id), s.objects.end());
        s.defines.erase(std::remove(s.defines.begin(), s.defines.end(), id), s.defines.end());
    }
}

bool Project::zoomed() const {
    for (auto& o : objects) if (o.type == "ZoomedCameraFrame" || o.type == "ZoomedDisplay") return true;
    return false;
}
bool Project::moving_camera() const {
    for (auto& o : objects) if (o.type == "CameraFrame") return true;
    return false;
}
CameraConfig Project::camera(int w, int h) const {
    CameraConfig c;
    c.pixel_width = w > 0 ? w : pixel_width;
    c.pixel_height = h > 0 ? h : pixel_height;
    c.background = parse_color(background);
    c.background.a = std::clamp(background_opacity, 0.0, 1.0);
    if (frame_width > 0 || frame_height > 0) {  // Camera.resize_frame_shape(0): the height follows the width
        double fw = frame_width > 0 ? frame_width : FrameConfig().width;
        c.fixed_width = fw;
        c.frame_height = fw / (c.pixel_width / (double)c.pixel_height);
    }
    return c;
}

// ------------------------------------------------------------------ evaluation
static double default_run_time(const Animation& a) { return a.run_time; }

// Scene.get_moving_and_static_mobjects: during a play the members sorted by z_index are drawn from the first moving one on over
// the ones before it. That list is opened again (get_family: a group brings back the members that sort before it, behind the
// ones already there) and sorted again, twice (once more in the camera), so members with the same z_index can change places:
// a copy of an edge fades in under the edges of its Graph. Empty: the plain order.
static std::vector<const VMobject*> order_while_playing(const std::vector<MobPtr>& mobs, const std::set<const VMobject*>& animated,
                                                        const std::vector<MobPtr>& foreground) {
    using Members = std::vector<const VMobject*>;
    auto opened = [](const Members& list) {  // extract_mobject_family_members(list, use_z_index=True): the last place of each counts
        std::map<const VMobject*, int> left;
        Members out;
        for (auto* m : list) for (auto* f : m->family()) ++left[f];
        for (auto* m : list) for (auto* f : m->family()) if (--left[f] == 0) out.push_back(f);
        std::stable_sort(out.begin(), out.end(), [](const VMobject* a, const VMobject* b) { return a->z_index < b->z_index; });
        return out;
    };
    Members tops;
    bool plain = true;
    for (auto& top : mobs) {
        tops.push_back(top.get());
        for (auto* f : tops.back()->family()) plain &= f->z_index == 0;
    }
    if (plain) return {};
    for (auto* m : animated) if (m->type_name == "CameraFrame" || m->view_of) return {};  // (everything moves)
    auto moves = [&](const VMobject* m) {
        for (auto* f : m->family())
            if (animated.count(f) || !f->updaters.empty() || f->time_updater || std::any_of(foreground.begin(), foreground.end(), [&](const MobPtr& g) { return g.get() == f; })) return true;
        return false;
    };
    const Members all = opened(tops);
    const auto first = std::find_if(all.begin(), all.end(), moves);
    const Members moving = opened(opened(Members(first, all.end())));
    const std::set<const VMobject*> over(moving.begin(), moving.end());
    Members out;
    for (auto* m : all) if (!over.count(m)) out.push_back(m);
    out.insert(out.end(), moving.begin(), moving.end());
    return out == all ? Members{} : out;
}

MobPtr named_object(const Project& p, const EvalInfo& info, const std::string& ref) {
    std::string r = ref;
    for (int depth = 0; depth < 20; ++depth) {
        size_t e = r.find_first_of("[.");
        const std::string base = r.substr(0, e), rest = e == std::string::npos ? "" : r.substr(e);
        auto o = info.objects.find(base);
        if (o != info.objects.end() && o->second) {
            if (rest.empty()) return o->second;
            return object_part([&](const std::string& id) -> MobPtr { auto f = info.objects.find(id); return f == info.objects.end() ? nullptr : f->second; }, r);
        }
        auto a = p.aliases.find(base);
        if (a == p.aliases.end()) return nullptr;
        r = a->second + rest;
    }
    return nullptr;
}

// The frames Manim writes for a step, in its own floating-point arithmetic: Scene.validate_run_time raises a time shorter than a
// frame to one frame; a play (and a wait that updates) has len(np.arange(0, run_time, 1 / fps)) = ceil(run_time / (1 / fps)) frames,
// a static wait int(duration / (1 / fps)) (CairoRenderer.freeze_current_frame). So wait(4.1) has 122 frames at 30 fps and
// run_time=23/30 has 24.
// (whether a group's rate function takes its time back at one of the frames: rate_func=there_and_back. Which of its children have
// begun and ended, and which one a Succession plays, then depends on the frames before, so those are played too.)
static bool time_goes_back(const Animation& a, long long frames) {
    auto* g = dynamic_cast<const AnimationGroup*>(&a);
    if (!g) return false;
    double last = -1e300;
    if (!g->anims.empty())
        for (long long k = 0; k <= frames; ++k) {
            double v = g->rate_func((double)k / std::max(1LL, frames));
            if (v < last - 1e-12) return true;
            last = v;
        }
    for (auto& c : g->anims) if (time_goes_back(*c, frames)) return true;
    return false;
}

static long long manim_frame_count(double dur, int fps, bool static_wait) {
    const double spf = 1.0 / std::max(1, fps);
    if (dur < spf) dur = spf;
    return static_wait ? (long long)(dur / spf) : (long long)std::ceil(dur / spf);
}

void resolve_stop_conditions(Project& p, std::vector<size_t>* failed) {
    if (std::none_of(p.steps.begin(), p.steps.end(), [](const Step& s) { return !s.condition.empty(); })) return;
    EvalInfo info;
    EvalOptions opt;
    opt.resolve_stops = true;
    opt.no_traces = true;
    evaluate(p, 1e18, &info, opt);
    for (size_t i = 0; i < p.steps.size() && i < info.step_duration.size(); ++i)
        if (!p.steps[i].condition.empty() && !p.steps[i].skip) p.steps[i].duration = info.step_duration[i];
    for (size_t i : info.failed_conditions) { p.steps[i].duration = p.steps[i].max_duration; p.steps[i].condition.clear(); }
    if (failed) *failed = info.failed_conditions;
}

Scene evaluate(const Project& p, double t, EvalInfo* info, const EvalOptions& opt) {
    Scene scene;
    EvalInfo local;
    EvalInfo& inf = info ? *info : local;
    inf = EvalInfo();
    auto& reg = Registry::get();
    // config.frame_width / frame_height for everything that is built below (restored when evaluate returns)
    struct FrameGuard {
        FrameConfig saved = frame_config();
        ~FrameGuard() { frame_config() = saved; }
    } frame_guard;
    frame_config() = FrameConfig{p.frame_width > 0 ? p.frame_width : FrameConfig().width, p.frame_height > 0 ? p.frame_height : FrameConfig().height};
    try {
        Color bg = parse_color(p.config_background.empty() ? "#000000" : p.config_background);  // not the camera's colour
        frame_config().background[0] = bg.r; frame_config().background[1] = bg.g; frame_config().background[2] = bg.b;
    } catch (...) {}

    frame_config().pixel_width = p.pixel_width;  // (Text wraps at this many points)
    if (p.frame_width > 0 || p.frame_height > 0) {  // what Camera.__init__ makes of them: self.camera.frame
        const CameraConfig c = p.camera();
        frame_config().camera_width = c.frame_width(); frame_config().camera_height = c.frame_height;
    }
    std::map<std::string, MobPtr> built;
    BuildCtx ctx;
    auto whole = [&](const std::string& id) -> MobPtr {
        auto it = built.find(id);
        return it == built.end() ? nullptr : it->second;
    };
    ctx.lookup = [&](const std::string& id) -> MobPtr {  // "sq", or a part: "tex[0]", "ax.x_axis"
        if (auto m = whole(id)) return m;
        return id.find_first_of("[.") == std::string::npos ? nullptr : object_part(whole, id);
    };
    const ObjectTypes types([&](const std::string& id) { auto m = whole(id); return m ? m->type_name : std::string(); });
    ctx.scene = &scene;
    ctx.fps = p.fps;
    ctx.warnings = &inf.warnings;
    LiveScope live(&ctx);  // arguments that are read from the scene: Dot(ax.c2p(1, 2))

    std::set<std::string> later;  // built when the timeline reaches a step (Step::defines)
    for (auto& st : p.steps) later.insert(st.defines.begin(), st.defines.end());
    auto build = [&](const ObjectEntry& o) {
        auto* def = reg.mobject(o.type);
        if (!def) { inf.warnings.push_back(o.id + ": unknown type " + o.type); return; }
        if (!def->native) { inf.python_only_objects++; return; }
        try {
            ParamReader r(def->params, o.params);
            if (auto m = def->build(r, ctx)) {
                VMobject* receiver = m.get();
                if (!o.methods.empty()) built[o.id] = m;  // a method may read the object itself: sq.scale(3 / sq.side_length)
                for (auto& call : o.methods) {
                    auto* md = reg.method(call.name);
                    if (!md) { inf.warnings.push_back(o.id + ": method " + call.name + " is not available in the C++ engine"); continue; }
                    if (call.name == "generate_target") {  // the calls after it shape the target (obj.target.shift(...))
                        m->target = nullptr;  // (generate_target resets the old target first, as Manim does)
                        m->target = m->copy();
                        receiver = m->target.get();
                        continue;
                    }
                    ParamReader mr(md->params, call.params);
                    md->apply(*receiver, mr, ctx);
                }
                built[o.id] = m;
                if (opt.show_all || (o.add_at_start && (o.start_order <= 0 || later.count(o.id)))) scene.add(m);  // the others: in add order, below
            }
        } catch (std::exception& e) {
            built.erase(o.id);
            inf.warnings.push_back(o.id + ": " + e.what());
        }
    };
    for (auto& o : p.objects) if (!later.count(o.id)) build(o);
    {   // self.add(b, a): the start objects are drawn in the order they were added, not defined
        std::vector<const ObjectEntry*> ordered;
        for (auto& o : p.objects) if (o.add_at_start && o.start_order > 0 && built.count(o.id) && !later.count(o.id)) ordered.push_back(&o);
        std::stable_sort(ordered.begin(), ordered.end(), [](auto* a, auto* b) { return a->start_order < b->start_order; });
        for (auto* o : ordered) scene.add(built[o->id]);
    }

    // ThreeDScene: the camera's orientation, and what turns it while time passes
    Camera3D cam;
    cam.on = p.three_d;
    cam.exponential_projection = p.three_d && p.special_3d;
    cam.near_clip = p.three_d && p.near_clip && !cam.exponential_projection;
    if (cam.near_clip)
        inf.warnings.push_back("Near-plane clipping is on: a ManimCpp option, not in Manim. Manim does not clip at the camera, "
                               "so a Python Manim render loses lines that reach the camera instead of cutting them.");
    std::map<std::string, double> ambient;  // begin_ambient_camera_rotation: about -> rate
    // begin_3dillusion_camera_rotation: one updater (and one ValueTracker) on the theta tracker and one on the phi tracker
    struct { bool theta_on = false, phi_on = false; double rate = 1, origin_theta = 0, origin_phi = 0, tau_theta = 0, tau_phi = 0; } illusion;
    std::vector<MobPtr>& foreground = scene.foreground;
    std::vector<MobPtr> zoom_plays;  // activate_zooming(animate=True): frame and display, in the foreground once the two plays have added them
    auto add_foreground = [&](const std::vector<MobPtr>& ms) {  // Scene.add_foreground_mobjects: list_update, then add
        for (auto& m : ms) foreground.erase(std::remove(foreground.begin(), foreground.end(), m), foreground.end());
        foreground.insert(foreground.end(), ms.begin(), ms.end());
        scene.add(ms);
    };
    // A mobject that is in the foreground list only (its ReplacementTransform replaced it in the scene) belongs to Manim's static
    // image, which lies under the first moving mobject
    auto show_stray_foreground = [&](Scene& s, const std::set<const VMobject*>& moving) {
        std::vector<MobPtr> stray;
        for (auto& f : scene.foreground) if (!s.in_family(f.get())) stray.push_back(f);
        if (stray.empty()) return;
        auto at = std::find_if(s.mobjects.begin(), s.mobjects.end(), [&](const MobPtr& top) {
            for (auto* f : top->family())
                if (moving.count(f) || !f->updaters.empty() || std::any_of(scene.foreground.begin(), scene.foreground.end(), [&](const MobPtr& g) { return g.get() == f; })) return true;
            return false;
        });
        s.mobjects.insert(at, stray.begin(), stray.end());
    };
    // ZoomedScene: camera.image_mobjects_from_cameras, the displays that are registered. Every picture Manim takes gives the
    // frame of a zoomed camera the shape of its pixels (update_sub_cameras).
    std::vector<MobPtr> zoom_displays;
    auto camera_object = [&](const char* type) -> MobPtr {
        for (auto& o : p.objects) if (o.type == type) return whole(o.id);
        return nullptr;
    };
    auto take_picture = [&] {
        if (zoom_displays.empty()) return;
        const CameraConfig c = p.camera();
        const MobPtr main = camera_object("CameraFrame");
        const double fw = main ? main->width() : c.frame_width(), fh = main ? main->height() : c.frame_height;
        if (fw <= 0 || fh <= 0) return;
        for (auto& d : zoom_displays) {
            if (!d->view_of) continue;
            const int pw = (int)(c.pixel_width * d->width() / fw), ph = (int)(c.pixel_height * d->height() / fh);
            if (pw > 0 && ph > 0) fit_zoomed_frame(*d->view_of, pw, ph);
        }
    };
    // MovingCameraScene.get_moving_mobjects during a play: what the zoomed cameras are given (Camera3D::seen_from)
    auto seen_from = [&](const std::vector<MobPtr>& mobs, const std::set<const VMobject*>& animated_now) -> const VMobject* {
        if (zoom_displays.empty()) return nullptr;
        std::set<const VMobject*> moving = animated_now;
        size_t from = mobs.size();
        for (size_t i = 0; i < mobs.size(); ++i)
            for (auto* f : mobs[i]->family()) {
                if (from == mobs.size() && (animated_now.count(f) || !f->updaters.empty() ||
                                            std::find_if(foreground.begin(), foreground.end(), [&](const MobPtr& g) { return g.get() == f; }) != foreground.end())) from = i;
                if (from <= i) moving.insert(f);
            }
        if (from == 0 || from == mobs.size() || moving.count(camera_object("CameraFrame").get())) return nullptr;
        for (auto& d : zoom_displays) if (moving.count(d->view_of.get())) return nullptr;
        return mobs[from].get();
    };
    auto camera_field = [&](const std::string& k) -> double* {
        return k == "phi" ? &cam.phi : k == "theta" ? &cam.theta : k == "gamma" ? &cam.gamma : k == "zoom" ? &cam.zoom
             : k == "focal_distance" ? &cam.focal_distance : nullptr;
    };
    auto camera_rate = [](const Step& st, double x) { return st.rate_func.empty() ? smooth(x) : rate_func_by_name(st.rate_func)(x); };  // move_camera(rate_func=...)
    Vec3 step_center;  // set_camera_orientation / move_camera(frame_center=mobject): its centre as the step begins
    bool center_known = false;
    auto camera_step = [&](const Step& st, double alpha) {
        auto number = [&](const char* k, double fallback) { return st.params.contains(k) && st.params[k].is_number() ? st.params[k].get<double>() : fallback; };
        std::string about = st.params.value("about", json("theta")).is_string() ? st.params.value("about", "theta") : "theta";
        for (auto& ch : about) ch = (char)std::tolower((unsigned char)ch);  // about.lower()
        const std::string& m = st.method;
        if (m == "set_camera_orientation" || m == "move_camera") {
            for (auto k : {"phi", "theta", "gamma", "zoom", "focal_distance"})
                if (st.params.contains(k) && st.params[k].is_number()) { double* f = camera_field(k); *f = lerp(*f, st.params[k].get<double>(), alpha); }
            if (st.params.contains("frame_center") && st.params["frame_center"].is_string()) {  // frame_center=mobject: move_to(mobject)
                if (center_known) cam.frame_center = lerp(cam.frame_center, step_center, alpha);  // (where it is when move_camera is called)
            } else if (st.params.contains("frame_center") && st.params["frame_center"].is_array() && st.params["frame_center"].size() >= 2) {
                auto& c = st.params["frame_center"];
                cam.frame_center = lerp(cam.frame_center, Vec3(c[0].get<double>(), c[1].get<double>(), c.size() > 2 ? c[2].get<double>() : 0.0), alpha);
            }
        } else if (m == "light_source.move_to" || m == "light_source.shift") {  // self.camera.light_source (a Point the shading reads)
            if (st.params.contains("point") && st.params["point"].is_array() && st.params["point"].size() >= 2) {
                auto& c = st.params["point"];
                Vec3 q(c[0].get<double>(), c[1].get<double>(), c.size() > 2 ? c[2].get<double>() : 0.0);
                cam.light_source = m == "light_source.move_to" ? q : cam.light_source + q;
            }
        } else if (m == "background_color") {  // self.camera.background_color = ... between two plays
            try { cam.background = parse_color(st.params.value("color", "#000000")); cam.has_background = true; } catch (...) {}
        } else if (m == "should_apply_shading") cam.should_apply_shading = number("value", 1) != 0;  // self.camera.should_apply_shading = False
        else if (m == "begin_ambient_camera_rotation") ambient[about] += number("rate", 0.02);  // each call adds an updater: the rates add
        else if (m == "stop_ambient_camera_rotation") {  // clear_updaters() of that tracker: the illusion's updater on it too
            ambient.erase(about);
            if (about == "theta") illusion.theta_on = false;
            if (about == "phi") illusion.phi_on = false;
        }
        else if (m == "activate_zooming") {  // ZoomedScene: the display shows what its camera sees; both stay in front
            MobPtr frame, display;
            for (auto& o : p.objects) {
                if (o.type == "ZoomedCameraFrame" && !frame) frame = whole(o.id);
                if (o.type == "ZoomedDisplay" && !display) display = whole(o.id);
            }
            if (frame && display) {
                display->view_of = frame;
                zoom_displays.push_back(display);
                bool animated = st.params.is_object() && st.params.value("animate", false);  // activate_zooming(animate=True): the two plays add them
                if (animated) zoom_plays = {frame, display}; else add_foreground({frame, display});
            } else inf.warnings.push_back("activate_zooming: the scene has no zoomed camera frame and display");
        }
        else if (m == "begin_3dillusion_camera_rotation") {
            illusion.theta_on = illusion.phi_on = true; illusion.tau_theta = illusion.tau_phi = 0;
            illusion.rate = number("rate", 1);
            illusion.origin_theta = number("origin_theta", cam.theta);
            illusion.origin_phi = number("origin_phi", cam.phi);
        } else if (m == "stop_3dillusion_camera_rotation") illusion.theta_on = illusion.phi_on = false;
        else {
            bool add = m.compare(0, 4, "add_") == 0, in_frame = m.find("in_frame") != std::string::npos;
            for (auto& id : st.objects)
                if (auto mob = ctx.lookup(id)) {
                    (in_frame ? mob->fixed_in_frame : mob->fixed_orientation) = add;
                    if (!in_frame) {  // use_static_center_func=True: the centre it has now; center_func: the point the lambda gives
                        mob->has_fixed_center = false;
                        if (add && st.params.contains("center_func") && st.params["center_func"].is_array() && st.params["center_func"].size() >= 2) {
                            auto& c = st.params["center_func"];
                            mob->has_fixed_center = true;
                            mob->fixed_center = {c[0].get<double>(), c[1].get<double>(), c.size() > 2 ? c[2].get<double>() : 0.0};
                        } else if (add && st.params.value("use_static_center_func", false)) {
                            mob->has_fixed_center = true;
                            mob->fixed_center = mob->get_center();
                        }
                    }
                    if (add) scene.add(mob);
                }
        }
    };
    // The trackers' updaters get dt = 0 on the first frame of a play and again at its end: a finished step integrates (its frames - 1) / fps.
    // A tracker that a move_camera animates is suspended while it runs (Animation.begin): `moved` are its fields.
    auto camera_time = [&](double elapsed, double dur, const std::set<std::string>& moved) {
        if (elapsed <= 0) return;
        if (dur > 0) elapsed = std::min(elapsed, std::max(0.0, std::ceil(dur * p.fps - 1e-6) - 1) / std::max(1, p.fps));
        for (auto& [k, rate] : ambient) if (double* f = camera_field(k)) if (!moved.count(k)) *f += rate * elapsed;
        if (illusion.theta_on && !moved.count("theta")) {
            illusion.tau_theta += illusion.rate * elapsed;
            cam.theta = illusion.origin_theta + 0.2 * std::sin(illusion.tau_theta);
        }
        if (illusion.phi_on && !moved.count("phi")) {
            illusion.tau_phi += illusion.rate * elapsed;
            cam.phi = illusion.origin_phi + 0.1 * std::cos(illusion.tau_phi) - 0.1;
        }
    };

    speed_state() = SpeedState();  // ChangeSpeed.dt / is_changing_dt
    // Mobjects that depend on the time they have been in the scene (AnimatedBoundary, TracedPath). Manim's updaters get
    // dt = 0 on the first frame of every play / wait, so one frame is lost for each of them.
    std::map<const VMobject*, std::pair<double, int>> added_at;  // -> time, timed steps begun before
    int timed_steps = 0;
    auto note_added = [&](double when) {
        for (auto& m : scene.mobjects) added_at.emplace(m.get(), std::make_pair(when, timed_steps));
    };
    note_added(0);

    // Updaters (add_updater, always_redraw). Manim calls them at every frame of a play / wait, after the animations, with
    // dt = 0 on the first frame, and once more when a play has finished. What they do can depend on every frame before,
    // so a project that has any is evaluated frame by frame up to t.
    bool stepping = false, one_pass = true;
    for (auto& o : p.objects) {
        stepping |= o.type == "TracedPath" || o.type == "AnimatedBoundary";  // their updaters (update_path, update_boundary_copies) are updaters here too: registry.cpp
        stepping |= o.type == "always_redraw" || o.type == "Graph" || o.type == "DiGraph" || o.type == "Variable";  // Graph.update_edges runs at every frame
        stepping |= o.type == "Polyhedron" || o.type == "Tetrahedron" || o.type == "Octahedron" || o.type == "Icosahedron" ||
                    o.type == "Dodecahedron" || o.type == "ConvexHull3D";  // Polyhedron.update_faces
        for (auto& c : o.methods) stepping |= c.name == "add_updater" || c.name == "start_animation" || c.name == "start_submobject_movement";
    }
    for (auto& st : p.steps) stepping |= st.kind == StepKind::Call && (st.code.find("add_updater") != std::string::npos || st.method == "add_updater" || st.code.find("start_animation") != std::string::npos ||
                                                          st.code.find("start_submobject_movement") != std::string::npos);
    for (auto& st : p.steps) stepping |= opt.resolve_stops && !st.condition.empty();
    // UpdateFromFunc next to other animations reads what those have done so far (a dot that follows a moving line): then
    // the project is evaluated frame by frame. Only then: a function (or its baked table) that names no object another
    // animation of the same play moves (`lambda m, a: m.stretch_to_fit_width(5 * a)`, a flip-book of prepared groups
    // `mob.become(vgroup_57)`) is the same either way, and evaluating every later frame of the project from the start
    // would make it slow.
    std::set<std::string> object_ids;
    for (auto& o : p.objects) object_ids.insert(o.id);
    auto objects_named = [&](const std::string& text, std::set<std::string>& out) {
        std::string word;
        bool after_dot = false;
        for (size_t i = 0; i <= text.size(); ++i) {
            char ch = i < text.size() ? text[i] : ' ';
            if (std::isalnum((unsigned char)ch) || ch == '_') {
                if (word.empty()) after_dot = i > 0 && text[i - 1] == '.';
                word += ch;
                continue;
            }
            if (!word.empty() && !after_dot && object_ids.count(word)) out.insert(word);
            word.clear();
            if (ch == '"' || ch == '\'') {  // strings: file names, ids of tables (an id in a string is a name: "mobject": "sq")
                size_t end = text.find(ch, i + 1);
                if (end == std::string::npos) break;
                std::string inner = text.substr(i + 1, end - i - 1);
                if (object_ids.count(inner)) out.insert(inner);
                else if (size_t n = inner.find_first_of("[."); n != std::string::npos && object_ids.count(inner.substr(0, n))) out.insert(inner.substr(0, n));  // "g[1]"
                i = end;
            }
        }
    };
    auto function_reads = [&](const json& fn, std::set<std::string>& out) {  // false: cannot tell (step frame by frame)
        if (!fn.is_string()) return false;
        const std::string text = fn.get<std::string>();
        objects_named(text, out);
        for (size_t at = text.find("baked('"); at != std::string::npos; at = text.find("baked('", at + 1)) {
            size_t end = text.find('\'', at + 7);
            auto table = end == std::string::npos ? nullptr : baked_table(text.substr(at + 7, end - at - 7));
            if (!table) return false;
            for (auto& row : table->rows) objects_named(row, out);
        }
        return true;
    };
    // A function that adds to what the frame before left (m.shift(...), m.rotate(0.1)) counts its calls: an animation that
    // plays alone does that itself (UpdateAnimation), one in a group or next to others needs every frame of the play.
    auto adds_up = [](const std::string& text) {
        static const std::set<std::string> sets = {"become", "move_to", "next_to", "to_edge", "to_corner", "set_opacity", "set_fill", "set_stroke", "set_color",
            "set_x", "set_y", "set_z", "set_value", "set_width", "set_height", "set_z_index", "match_style", "match_color", "stretch_to_fit_width", "stretch_to_fit_height",
            "set_points_as_corners", "set_points_smoothly", "put_start_and_end_on", "set_text", "copy"};
        static const std::set<std::string> asks = {"get_value", "get_center", "get_top", "get_bottom", "get_left", "get_right", "get_corner", "get_edge_center",
            "get_start", "get_end", "get_x", "get_y", "get_z", "get_color", "point_from_proportion", "coords_to_point", "c2p", "n2p", "number_to_point", "i2gp",
            "input_to_graph_point", "get_vector", "get_unit_vector", "get_angle", "get_length", "array", "sin", "cos", "tan", "exp", "sqrt", "log", "linalg", "norm"};
        for (size_t i = text.find('.'); i != std::string::npos; i = text.find('.', i + 1)) {
            size_t e = i + 1;
            while (e < text.size() && (std::isalnum((unsigned char)text[e]) || text[e] == '_')) ++e;
            if (e == i + 1 || std::isdigit((unsigned char)text[i + 1]) || e >= text.size() || text[e] != '(') continue;
            const std::string name = text.substr(i + 1, e - i - 1);
            if (!sets.count(name) && !asks.count(name)) return true;
        }
        // lambda m: m.set_width(m.width * 1.1): what it sets comes from the mobject itself
        const size_t first = text.rfind("lambda ", 0) == 0 ? 7 : std::string::npos, body = text.find(':');
        if (first == std::string::npos || body == std::string::npos) return false;
        const std::string m = text.substr(first, std::min(text.find_first_of(" ,:=", first), body) - first);
        for (auto what : {".width", ".height", ".depth", ".get_", ".points", ".color", ".fill_", ".stroke_"})
            if (!m.empty() && text.find(m + what, body) != std::string::npos) return true;
        return false;
    };
    // ... and what a group is made of: g.animate moves its members too
    auto with_members = [&](std::set<std::string>& ids) {
        std::vector<std::string> todo(ids.begin(), ids.end());
        while (!todo.empty()) {
            auto* o = p.object(todo.back());
            todo.pop_back();
            if (!o || o->type.find("Group") == std::string::npos) continue;
            std::set<std::string> inside;
            objects_named(o->params.dump(), inside);
            for (auto& id : inside) if (ids.insert(id).second) todo.push_back(id);
        }
    };
    // Animations that read a mobject as the frame before left it: MoveAlongPath its path (when that is animated further on in the
    // same play), a number its own edge (each value is placed at the edge of the value before), the cursor of a typed text
    auto reads_live = [](const std::string& text) {
        for (auto name : {"UpdateFrom", "MoveAlongPath", "ChangingDecimal", "ChangeDecimalToValue", "TypeWithCursor"})
            if (text.find(name) != std::string::npos) return true;
        // Succession(..., rate_func=there_and_back): what is over is over, also when the time runs back
        return text.find("Succession(") != std::string::npos && text.find("rate_func=") != std::string::npos;
    };
    auto runs_back = [&](const AnimEntry& an) {
        if (an.type.find("DecimalToValue") != std::string::npos || an.type == "ChangingDecimal" || an.type.find("TypeWithCursor") != std::string::npos) return true;
        if ((an.type != "Succession" && an.params.dump().find("Succession(") == std::string::npos) || !an.params.contains("rate_func") || !an.params["rate_func"].is_string()) return false;
        auto rate = rate_func_by_name(an.params["rate_func"].get<std::string>());
        for (int k = 1; k <= 60; ++k) if (rate(k / 60.0) < rate((k - 1) / 60.0) - 1e-9) return true;
        return false;
    };
    // Animations that read another mobject as it is at that moment: MoveAlongPath its path, MaintainPositionRelativeTo the tracked
    // mobject. When that one is animated in the same play, they are one frame behind if they come first. A Blink that is over (it is
    // a Succession) leaves its mobject alone: another animation of it in the same play then decides.
    std::map<std::string, const ObjectEntry*> entry_of;
    auto path_moves = [&](const Step& st) {
        std::vector<std::string> texts;  // the animations of the play, those of groups one by one
        for (auto& an : st.anims) {
            if (an.params.contains("animations") && an.params["animations"].is_array())
                for (auto& x : an.params["animations"]) texts.push_back(x.is_string() ? x.get<std::string>() : x.dump());
            else if (an.type == "MoveAlongPath") texts.push_back("MoveAlongPath(" + an.params.value("mobject", json("")).dump() + ", " + an.params.value("path", json("")).dump() + ")");
            else if (an.type == "Blink") texts.push_back("Blink(" + an.params.value("mobject", json("")).dump() + ")");
            else texts.push_back(an.params.dump());
        }
        for (size_t k = 0; k < texts.size(); ++k) {
            if (texts.size() > 1 && texts[k].find("MaintainPositionRelativeTo(") != std::string::npos) return true;
            size_t at = texts[k].find("MoveAlongPath(");
            const bool blink = at == std::string::npos && texts[k].rfind("Blink(", 0) == 0;
            if (at == std::string::npos && !blink) continue;
            std::set<std::string> read, moved;
            if (blink) { at = 0; objects_named(texts[k].substr(5, texts[k].find(',') == std::string::npos ? std::string::npos : texts[k].find(',') - 5), read); }
            size_t comma = blink ? std::string::npos : texts[k].find(',', at);
            if (comma != std::string::npos) objects_named(texts[k].substr(comma), read);
            for (size_t o = 0; o < texts.size(); ++o) if (o != k || texts[k].find("MoveAlongPath(", at + 1) != std::string::npos) objects_named(texts[o], moved);
            std::vector<std::string> todo(moved.begin(), moved.end());  // a group that is moved moves its members
            if (entry_of.empty()) for (auto& o : p.objects) entry_of[o.id] = &o;
            while (!todo.empty()) {
                std::set<std::string> members;
                auto e = entry_of.find(todo.back());
                todo.pop_back();
                if (e != entry_of.end() && (e->second->type == "VGroup" || e->second->type == "Group")) objects_named(e->second->params.dump(), members);
                for (auto& id : members) if (moved.insert(id).second) todo.push_back(id);
            }
            for (auto& id : read) if (moved.count(id)) return true;
        }
        return false;
    };
    for (auto& st : p.steps) {
        if (stepping) break;  // (nothing below can change it back, and reading the tables takes long)
        for (auto& an : st.anims) stepping |= runs_back(an);
        if (path_moves(st)) { stepping = true; break; }
        if (st.anims.size() == 1) stepping |= st.anims[0].params.dump().find("MaintainPositionRelativeTo(") != std::string::npos;
        for (auto& an : st.anims) {  // UpdateFromAlphaFunc(b, lambda m, a: other.move_to(...)): the other one is part of the still picture
            static const std::regex on_other(R"(^\s*lambda\s+(\w+)[^:]*:\s*\(?\s*([A-Za-z_]\w*)[.\[])");
            const json f = an.type == "UpdateFromFunc" || an.type == "UpdateFromAlphaFunc" ? an.params.value("update_function", json()) : json();
            std::smatch m;
            const std::string text = f.is_string() && f.get_ref<const std::string&>().size() < 2000 ? f.get<std::string>() : "";
            stepping |= std::regex_search(text, m, on_other) && m[1].str() != m[2].str() && m[2].str() != "np" && m[2].str() != "math";
        }
        if (st.anims.size() < 2 && !st.group) {  // (inside a group: its frames begin and end with the group's)
            for (auto& an : st.anims)
                if (an.type != "UpdateFromFunc" && an.type != "UpdateFromAlphaFunc") stepping |= reads_live(an.params.dump());
            continue;
        }
        // Two animations of one mobject (or of a group and its member): each frame starts from what the frame before left
        std::set<std::string> named;
        for (auto& an : st.anims) {
            std::set<std::string> ids;
            objects_named(an.params.dump(), ids);
            with_members(ids);
            for (auto& id : ids) stepping |= !named.insert(id).second;
        }
        for (size_t k = 0; k < st.anims.size(); ++k) {
            auto& an = st.anims[k];
            if (an.type != "UpdateFromFunc" && an.type != "UpdateFromAlphaFunc" && an.type != "MoveAlongPath") {
                stepping |= reads_live(an.params.dump());  // (inside a group: as before)
                stepping |= an.type == "MaintainPositionRelativeTo" || an.params.dump().find("MaintainPositionRelativeTo(") != std::string::npos;
                stepping |= an.type == "FocusOn" && an.params.contains("focus_point") && an.params["focus_point"].is_string();
                continue;
            }
            // (what another animation of the play moves is found above; `baked` tables name their objects in the rows)
            if (an.type == "MoveAlongPath") continue;
            std::set<std::string> read;
            if (!function_reads(an.params.value("update_function", json()), read) || adds_up(an.params.value("update_function", std::string()))) { stepping = true; continue; }
            if (an.params.contains("mobject") && an.params["mobject"].is_string()) read.insert(an.params["mobject"].get<std::string>());  // (another animation of the same mobject)
            with_members(read);
            std::set<std::string> moved;
            for (size_t o = 0; o < st.anims.size() && !read.empty(); ++o)
                if (o != k) objects_named(st.anims[o].params.dump(), moved);
            with_members(moved);
            for (auto& id : read) if (moved.count(id)) { stepping = true; break; }
        }
    }
    // One pass over the timeline is the same as an evaluation per frame when those play every frame too. More below, where
    // the steps are known.
    one_pass = stepping;
    stepping |= (bool)opt.each_frame || (bool)opt.each_picture;
    std::set<std::string> updater_errors;
    // has_time_based_updater: an updater with a parameter named dt (the text of the lambda, or an internal flowing updater)
    auto updater_takes_dt = [](const std::string& src) {
        if (src.empty()) return false;  // always_redraw and the other updaters that take no dt
        if (src.rfind("lambda", 0) != 0) return true;  // __submobject_movement__, vf.get_nudge_updater(), ...: all take dt
        size_t colon = src.find(':');
        if (colon == std::string::npos) return false;
        std::string params = src.substr(6, colon - 6) + ",", name;
        for (char ch : params) {
            if (ch == ',') {
                size_t e = name.find('=');
                if (e != std::string::npos) name.resize(e);
                name.erase(std::remove_if(name.begin(), name.end(), [](char x) { return x == ' ' || x == '\t'; }), name.end());
                if (name == "dt") return true;
                name.clear();
            } else name += ch;
        }
        return false;
    };
    auto camera_moved = [](const Step& st) {  // the tracker fields a move_camera animates
        std::set<std::string> moved;
        if (st.method == "move_camera" && (st.kind == StepKind::Camera || st.kind == StepKind::Play) && st.params.is_object())
            for (auto k : {"phi", "theta", "gamma", "zoom", "focal_distance"})
                if (st.params.contains(k) && st.params[k].is_number()) moved.insert(k);
        return moved;
    };
    // move_camera leaves the camera's trackers in the scene. A later play that animates something that was in the scene before them
    // has them among its moving mobjects, and everything is redrawn then too.
    std::set<std::string> trackers_in_scene;
    std::set<const VMobject*> before_trackers;
    auto add_trackers = [&](const Step& st) {
        bool fresh = false;
        for (auto& f : camera_moved(st)) fresh |= trackers_in_scene.insert(f).second;
        if (st.params.is_object() && st.params.contains("frame_center") && !st.params["frame_center"].is_null()) fresh |= trackers_in_scene.insert("frame_center").second;
        if (fresh) for (auto& m : scene.mobjects) before_trackers.insert(m.get());
    };
    std::function<void(const AnimPtr&, std::set<const VMobject*>&)> animated_by = [&](const AnimPtr& a, std::set<const VMobject*>& out) {
        if (a->mobject) for (auto* f : a->mobject->family()) out.insert(f);
        if (auto* g = dynamic_cast<AnimationGroup*>(a.get())) for (auto& c : g->anims) animated_by(c, out);
    };
    // EvalOptions::each_picture (the fast render): what the end of this function does for the one time t, done for every
    // frame on the way and on a copy, so that the timeline does not have to be replayed for each frame.
    const Step* pic_step = nullptr;                  // the step that is playing
    const std::vector<AnimPtr>* pic_anims = nullptr;  // ... and its animations
    Camera3D pic_cam = cam;                           // the camera when the step began
    auto pic_illusion = illusion;
    bool pic_waits = false;                           // a wait that updates is playing
    int pic_count = 0;                                // frames handed out for the step
    std::function<MobPtr(const VMobject&, std::map<const VMobject*, MobPtr>&)> picture_copy =
        [&](const VMobject& m, std::map<const VMobject*, MobPtr>& twin) -> MobPtr {
        auto known = twin.find(&m);
        if (known != twin.end()) return known->second;
        auto c = std::make_shared<VMobject>(m);  // only what is drawn: no updaters, target, saved state
        c->saved_state = nullptr; c->target = nullptr;
        c->hidden_parts.clear(); c->updaters.clear(); c->updater_sources.clear();
        for (auto& s : c->submobjects) s = picture_copy(*s, twin);
        twin[&m] = c;
        return c;
    };
    std::map<const VMobject*, std::pair<VMobject, std::vector<MobPtr>>> still;  // what is not drawn again in the step, with its members (keep_still)
    std::function<void(std::map<const VMobject*, MobPtr>&)> draw_still;
    // Camera.get_cairo_context caches the context of the pixel array: its matrix keeps the frame centre the camera had when the
    // first mobject with points was drawn (the first frame of the first play or wait that shows one).
    bool cairo_set = false;
    Vec3 cairo_fc;
    auto draws_points = [](const std::vector<MobPtr>& ms) {
        for (auto& top : ms) for (auto* f : top->family()) if (f->has_points()) return true;
        return false;
    };
    auto picture = [&](double when, double start, double dur, int repeat) {
        if (repeat <= 0) return;
        pic_count += repeat;
        Scene pic;
        pic.mobjects = scene.mobjects;
        if (!foreground.empty()) {
            std::set<const VMobject*> animated_now;
            if (pic_anims) for (auto& a : *pic_anims) animated_by(a, animated_now);
            show_stray_foreground(pic, animated_now);
        }
        // the camera at `when`: from where it was when the step began
        bool moving_all = !ambient.empty() || illusion.theta_on || illusion.phi_on;
        Camera3D view = cam;
        if (pic_step && dur > 0) {
            const Step& st = *pic_step;
            Camera3D cam_end = cam;
            auto illusion_end = illusion;
            cam = pic_cam; illusion = pic_illusion;
            if (st.method == "move_camera" && (st.kind == StepKind::Camera || st.kind == StepKind::Play)) {
                double turn = st.run_time > 0 ? st.run_time : 1.0;
                camera_step(st, camera_rate(st, std::clamp((when - start) / turn, 0.0, 1.0)));
                moving_all = true;
            }
            camera_time(std::clamp(when - start, 0.0, dur), dur, camera_moved(st));
            view = cam;
            cam = cam_end; illusion = illusion_end;
        }
        const VMobject* moving_from = nullptr;
        std::vector<const VMobject*> drawn;
        if (!view.on && !moving_all && (pic_anims || pic_waits)) {
            std::set<const VMobject*> animated_now;
            if (pic_anims) for (auto& a : *pic_anims) animated_by(a, animated_now);
            drawn = order_while_playing(pic.mobjects, animated_now, foreground);
        }
        take_picture();
        if (!zoom_displays.empty() && pic_anims) {
            std::set<const VMobject*> animated_now;
            for (auto& a : *pic_anims) animated_by(a, animated_now);
            view.seen_from = seen_from(pic.mobjects, animated_now);
        }
        if (view.on && !moving_all) {
            std::set<const VMobject*> animated_now;
            if (pic_anims) for (auto& a : *pic_anims) animated_by(a, animated_now);
            for (auto& top : pic.mobjects) {
                bool moving = false;
                for (auto* f : top->family())
                    if (animated_now.count(f) || !f->updaters.empty() || std::find_if(foreground.begin(), foreground.end(), [&](const MobPtr& g) { return g.get() == f; }) != foreground.end()) { moving = true; break; }
                if (moving) { if (!before_trackers.count(top.get())) moving_from = top.get(); break; }
            }
        }
        for (auto& o : p.objects) {
            if (o.type != "CameraFrame") continue;
            if (auto m = whole(o.id)) {
                view.moving = true;
                view.moving_center = m->get_center();
                view.moving_width = m->width();
                view.moving_height = m->height();
            }
            break;
        }
        // the copy; what points at another mobject points at its copy
        std::vector<MobPtr> live = pic.mobjects;
        std::map<const VMobject*, MobPtr> twin;
        for (auto& m : pic.mobjects) m = picture_copy(*m, twin);
        {
            std::vector<MobPtr> made;
            for (auto& [from, to] : twin) made.push_back(to);
            for (auto& c : made) if (c->view_of) c->view_of = picture_copy(*c->view_of, twin);
        }
        if (!still.empty()) draw_still(twin);
        if (moving_from) view.moving_from = twin[moving_from].get();
        for (auto* m : drawn) view.order.push_back(twin[m].get());
        if (view.seen_from) view.seen_from = twin[view.seen_from].get();
        if (view.on && !cairo_set && draws_points(pic.mobjects)) { cairo_set = true; cairo_fc = view.frame_center; }
        view.cairo_center_set = cairo_set; view.cairo_center = cairo_fc;
        pic.camera = view;
        int begun = timed_steps + (dur > 0 ? 1 : 0);  // the step that is playing counts
        for (size_t i = 0; i < live.size(); ++i) {
            auto it = added_at.find(live[i].get());
            double since_when = it == added_at.end() ? start : it->second.first;
            int since_steps = it == added_at.end() ? timed_steps : it->second.second;
            double since = std::max(0.0, when - since_when - (begun - since_steps) / (double)p.fps);
            for (auto* m : pic.mobjects[i]->family()) if (m->time_updater) (*m->time_updater)(*m, since);
        }
        EvalInfo now;
        now.objects = built;
        for (auto& m : live)
            for (auto& [id, b] : built)
                if (b == m) now.visible.push_back(id);
        opt.each_picture(when, pic, repeat, now);
    };

    // Scene.add_updater: called after the mobjects' updaters, at every frame of a play / wait (Scene.update_self)
    std::vector<std::pair<std::string, std::function<void(double)>>> scene_updaters;
    auto update_self = [&](double dt) {
        for (auto& f : scene_updaters) {
            try { f.second(dt); }
            catch (std::exception& e) { if (updater_errors.insert(e.what()).second) inf.warnings.push_back(std::string("self.add_updater: ") + e.what()); }
        }
    };
    auto update_mobjects = [&](double dt) {
        std::function<void(const MobPtr&)> update = [&](const MobPtr& m) {
            if (m->updating_suspended) return;
            auto fs = m->updaters;  // an updater may replace the mobject's contents (become)
            for (auto& f : fs) {
                try { (*f)(*m, dt); }
                catch (std::exception& e) { if (updater_errors.insert(e.what()).second) inf.warnings.push_back(std::string("updater: ") + e.what()); }
            }
            auto subs = m->submobjects;
            for (auto& s : subs) update(s);
        };
        auto tops = scene.mobjects;
        for (auto& m : tops) update(m);
    };
    // CairoRenderer.save_static_frame_data: what is drawn before the first mobject that moves in a play / wait is one picture, made when
    // it begins. An updater of something else that changes one of those shows only when the next one begins.
    auto keep_still = [&](const std::vector<AnimPtr>* anims) {
        still.clear();
        if (opt.no_traces) return;  // (nothing is drawn)
        if (cam.on) return;
        std::vector<const VMobject*> all;  // extract_mobject_family_members(use_z_index): each one once, where it comes last
        {
            std::set<const VMobject*> seen;
            for (auto& top : scene.mobjects) for (auto* f : top->family()) all.push_back(f);
            std::vector<const VMobject*> once;
            for (size_t i = all.size(); i-- > 0;) if (seen.insert(all[i]).second) once.push_back(all[i]);
            all.assign(once.rbegin(), once.rend());
        }
        std::set<const VMobject*> moves;
        if (anims) for (auto& a : *anims) animated_by(a, moves);
        for (auto& f : foreground) moves.insert(f.get());
        for (auto& o : p.objects) {
            if (o.type != "CameraFrame" && o.type != "TracedPath") continue;
            auto b = built.find(o.id);
            if (b == built.end()) continue;
            if (o.type == "TracedPath") moves.insert(b->second.get());
            else if (moves.count(b->second.get()) || !b->second->updaters.empty()) return;  // the camera moves: everything is drawn
        }
        std::stable_sort(all.begin(), all.end(), [](const VMobject* a, const VMobject* b) { return a->z_index < b->z_index; });
        std::function<bool(const VMobject&)> moving = [&](const VMobject& m) {
            if (moves.count(&m) || !m.updaters.empty() || m.time_updater || m.view_of) return true;
            for (auto& s : m.submobjects) if (moving(*s)) return true;
            return false;
        };
        const auto first = std::find_if(all.begin(), all.end(), [&](const VMobject* m) { return moving(*m); });
        std::set<const VMobject*> later;  // (the family of a mobject after it is drawn again as well)
        for (auto i = first; i != all.end(); ++i) for (auto* f : (*i)->family()) later.insert(f);
        for (auto i = all.begin(); i != first; ++i) {
            const VMobject* m = *i;
            if (later.count(m)) continue;
            auto& c = still.emplace(m, std::make_pair(*m, m->submobjects)).first->second.first;
            c.submobjects.clear(); c.updaters.clear(); c.updater_sources.clear();
            c.saved_state = nullptr; c.target = nullptr;
        }
    };
    draw_still = [&](std::map<const VMobject*, MobPtr>& twin) {
        std::vector<const VMobject*> drawn;
        for (auto& [m, c] : twin) if (still.count(m)) drawn.push_back(m);
        for (size_t k = 0; k < drawn.size(); ++k) {
            const auto& was = still.at(drawn[k]);
            const MobPtr c = twin[drawn[k]];
            auto shape = c->view_of;
            *c = was.first;
            c->view_of = shape;
            for (auto& s : was.second) {  // the members it had then
                if (!twin.count(s.get())) { picture_copy(*s, twin); for (auto* f : s->family()) if (still.count(f)) drawn.push_back(f); }
                c->submobjects.push_back(twin[s.get()]);
            }
        }
    };
    // The frames of a step that starts at `start` and lasts `dur`, up to time t; `at` moves the animations to a time.
    std::function<bool()> stop;  // wait(stop_condition=...), asked after every frame
    auto step_frames = [&](double start, double dur, const std::function<void(double, double)>& at) {
        const double frame = 1.0 / std::max(1, p.fps);
        long long n = dur > 1e-12 ? manim_frame_count(dur, p.fps, false) : 0;
        double last = start;
        bool any = false;
        for (long long k = 0; k < n && start + k * frame <= t + 1e-9; ++k) {
            if (opt.ends_only && k > 0 && k + 1 < n) continue;
            last = start + k * frame;
            ctx.clock->now = last;
            const double dt = k == 0 ? 0.0 : (double)k * frame - (double)(k - 1) * frame;  // t - last_t of np.arange(0, run_time, frame)
            at(last, dt);
            update_mobjects(dt);
            update_self(dt);
            if (opt.each_frame) opt.each_frame(last, built);
            if (opt.each_picture) picture(start + k / (double)std::max(1, p.fps), start, dur, 1);  // (the time the export asks for)
            any = true;
            if (stop && stop()) break;
        }
        ctx.clock->now = std::min(t, start + dur);
        if (any && t < start + dur - 1e-9 && t > last + 1e-9) { at(t, t - last); update_mobjects(t - last); update_self(t - last); if (opt.each_frame) opt.each_frame(t, built); }
    };
    // Animation.finish: after interpolate(1) the mobject's updating is resumed, and Mobject.resume_updating (mobject.py:1339)
    // ends with self.update(dt=0): the submobjects first, each through its own resume_updating, then the mobject with its
    // family. AnimationGroup.finish does the same for the Group of its mobjects once its animations have finished.
    std::function<void(VMobject&)> update_now = [&](VMobject& m) {
        if (m.updating_suspended) return;
        auto fs = m.updaters;
        for (auto& f : fs) {
            try { (*f)(m, 0); }
            catch (std::exception& e) { if (updater_errors.insert(e.what()).second) inf.warnings.push_back(std::string("updater: ") + e.what()); }
        }
        auto subs = m.submobjects;
        for (auto& c : subs) update_now(*c);
    };
    std::function<void(VMobject&)> resume_updating = [&](VMobject& m) {
        m.updating_suspended = false;
        auto subs = m.submobjects;
        for (auto& c : subs) resume_updating(*c);
        update_now(m);
    };
    // (the Group of an AnimationGroup is not a mobject here: Group.resume_updating / Group.update walk its members, and a child
    // group is a member that is a Group again)
    std::function<void(const AnimationGroup&, bool)> group_walk = [&](const AnimationGroup& g, bool resume) {
        std::vector<MobPtr> members;
        std::vector<Animation*> children;
        g.group_of(members, children);
        for (size_t i = 0; i < members.size(); ++i) {
            if (members[i]) { if (resume) resume_updating(*members[i]); else update_now(*members[i]); }
            else if (auto* sub = dynamic_cast<AnimationGroup*>(children[i])) { group_walk(*sub, resume); if (resume) group_walk(*sub, false); }
        }
    };
    std::function<void(const AnimPtr&)> resume_after = [&](const AnimPtr& a) {
        if (auto* g = dynamic_cast<AnimationGroup*>(a.get())) {
            if (dynamic_cast<Succession*>(a.get())) return;  // its children resumed as each of them ended (on_child_finish)
            for (auto& c : g->anims) resume_after(c);
            if (!a->suspend_mobject_updating) return;
            group_walk(*g, true);
            group_walk(*g, false);
        } else if (a->mobject && a->suspend_mobject_updating) resume_updating(*a->mobject);
    };
    std::function<void(const AnimPtr&, bool)> suspend = [&](const AnimPtr& a, bool on) {
        if (on && dynamic_cast<Succession*>(a.get())) return;  // Succession: each child when it begins (on_child_begin)
        if (auto* g = dynamic_cast<AnimationGroup*>(a.get())) for (auto& c : g->anims) suspend(c, on);
        if (a->mobject && (!on || a->suspend_mobject_updating)) for (auto* f : a->mobject->family()) f->updating_suspended = on;
    };

    // The scene at t. The steps after it are still built, for their durations and so that the editor knows their objects, and
    // what they build may change objects that are there already: VGroup(a, b).arrange() moves a and b. Each mobject gets its
    // contents back afterwards (the mobjects stay the same ones: updaters, groups and `built` point at them).
    std::vector<std::pair<MobPtr, VMobject>> at_t;
    std::vector<MobPtr> scene_at_t, foreground_at_t;
    bool kept_at_t = false;
    auto keep_at_t = [&] {
        std::set<const VMobject*> seen;
        std::function<void(const MobPtr&)> keep = [&](const MobPtr& m) {
            if (!m || !seen.insert(m.get()).second) return;
            at_t.emplace_back(m, *m);
            for (auto& s : m->submobjects) keep(s);
        };
        for (auto& m : scene.mobjects) keep(m);
        for (auto& [id, m] : built) keep(m);
        scene_at_t = scene.mobjects;
        foreground_at_t = foreground;
        kept_at_t = true;
    };

    const double tie = 1e-9;  // 0.4 + 0.2 is a little more than 0.6: a frame at the end of a step is the first one of the next
    double cursor = 0;
    bool done = false;
    std::set<const VMobject*> animated;  // the mobjects of the animations playing at t (their families)
    bool playing = false;                // t is inside a play or a wait that updates
    bool all_moving = false;             // ThreeDScene.get_moving_mobjects: the camera moves, so everything is redrawn
    for (size_t si = 0; si < p.steps.size(); ++si) {
        const Step& st = p.steps[si];
        inf.step_start.push_back(cursor);
        if (!zoom_plays.empty() && !done && t >= cursor && std::all_of(zoom_plays.begin(), zoom_plays.end(), [&](const MobPtr& m) { return scene.in_family(m.get()); })) {
            add_foreground(zoom_plays);
            zoom_plays.clear();
        }
        double dur = 0;
        bool static_wait = false;  // a wait that writes frozen frames
        bool frozen = false;       // ... and evaluate gives the same picture for all of them
        if (opt.each_picture) { pic_step = &st; pic_anims = nullptr; pic_cam = cam; pic_illusion = illusion; pic_count = 0; }
        const Vec3 fc_before = cam.frame_center;  // (for the cached Cairo context)
        const bool points_before = cam.on && !cairo_set && draws_points(scene.mobjects);
        // (also after t: the durations of the later steps need their objects; they see the scene as it is at t)
        for (auto& id : st.defines) if (auto* o = p.object(id)) build(*o);
        if (!done) still.clear();
        center_known = false;
        if (!done && st.params.is_object() && st.params.contains("frame_center") && st.params["frame_center"].is_string())
            if (auto mob = ctx.lookup(st.params["frame_center"].get<std::string>())) { step_center = mob->get_center(); center_known = true; }
        if (st.kind == StepKind::Play) {
            std::vector<AnimPtr> anims;
            double max_rt = 0, failed_rt = 0;  // failed_rt: what an animation that could not be built still takes
            for (auto& ae : st.anims) {
                auto* def = reg.animation(ae.type);
                double rt = ae.params.value("run_time", json()).is_number() ? ae.params["run_time"].get<double>() : 1.0;
                if (!def || !def->native) {
                    inf.python_only_animations++;
                    max_rt = std::max(max_rt, rt);
                    continue;
                }
                try {
                    ParamReader r(def->params, ae.params);
                    BuildCtx bctx = ctx;
                    if (done) bctx.scene = nullptr;  // only needed for the duration
                    AnimPtr a = def->build(r, bctx);
                    if (a) {
                        anims.push_back(a);  // also when done: needed for the duration
                        max_rt = std::max(max_rt, default_run_time(*a));
                    } else {
                        if (!done) inf.warnings.push_back("step " + std::to_string(si + 1) + ": " + ae.type + " targets a Python-only or missing object (only Python Manim renders it)");
                        failed_rt = std::max(failed_rt, rt);
                    }
                } catch (std::exception& e) {
                    if (done && std::strstr(e.what(), "the index is out of range")) {
                        // markers[2] of a group that calls after t fill (they are not run): there when the timeline gets here.
                        // It takes its time in the play, also as a child of a LaggedStart, so that the total is right at every t
                        auto stand_in = std::make_shared<AnimationGroup>(std::vector<AnimPtr>{}, 0.0);
                        stand_in->run_time = rt;
                        anims.push_back(stand_in);
                        max_rt = std::max(max_rt, rt);
                        continue;
                    }
                    inf.warnings.push_back("step " + std::to_string(si + 1) + ": " + e.what());
                    failed_rt = std::max(failed_rt, rt);
                }
            }
            if (!done) prepare_animations(anims);
            // Manim's Scene.play: run_time=... overrides each animation; LaggedStart times its children itself.
            bool lagged = st.group ? !anims.empty() : st.lag_ratio > 0 && anims.size() > 1;
            if (lagged) {
                auto group = std::make_shared<AnimationGroup>(anims, st.lag_ratio);
                group->add_group = true;  // LaggedStart / AnimationGroup: Scene.play adds their Group
                if (!st.group_rate_func.empty()) group->rate_func = rate_func_by_name(st.group_rate_func);  // the group's own rate function
                anims = {group};
                if (st.run_time > 0) anims[0]->run_time = st.run_time;
            } else if (st.run_time > 0) {
                for (auto& a : anims) a->run_time = st.run_time;
            }
            if (st.method == "move_camera" && !st.rate_func.empty())  // play(..., rate_func=...) gives it to every animation
                for (auto& a : anims) a->rate_func = rate_func_by_name(st.rate_func);
            max_rt = 0;
            for (auto& a : anims) max_rt = std::max(max_rt, a->run_time);
            if (failed_rt > 0 && !lagged) max_rt = std::max(max_rt, st.run_time > 0 ? st.run_time : failed_rt);
            for (auto& ae : st.anims) {  // python-only animations still take time
                auto* def = reg.animation(ae.type);
                if (!def || !def->native) max_rt = std::max(max_rt, st.run_time > 0 ? st.run_time : 1.0);
            }
            dur = st.run_time > 0 && !lagged ? st.run_time : (max_rt > 0 || !anims.empty() ? max_rt : 1.0);  // Add alone takes no time
            if (st.method == "move_camera") {  // move_camera(added_anims=[...]): the camera turns while the animations play
                double turn = st.run_time > 0 ? st.run_time : 1.0;
                dur = std::max(dur, turn);
                if (!done && t >= cursor - tie) camera_step(st, camera_rate(st, std::clamp((t - cursor) / turn, 0.0, 1.0)));
            }
            if (!done) {
                if (t < cursor - tie) {
                    done = true;
                } else {
                    std::function<void(const AnimPtr&)> mark = [&](const AnimPtr& a) {
                        a->stepped = stepping;
                        if (auto* sc = stepping ? dynamic_cast<Succession*>(a.get()) : nullptr) {
                            sc->on_child_begin = [&](const AnimPtr& c) { suspend(c, true); };
                            sc->on_child_finish = [&](const AnimPtr& c) { resume_after(c); };
                        }
                        if (auto* g = dynamic_cast<AnimationGroup*>(a.get())) for (auto& c : g->anims) mark(c);
                    };
                    // s.animate makes s.target when it is written (_AnimationBuilder.__init__), and the animation reads s.target when
                    // its group is made: Succession(s.animate.shift(RIGHT), s.animate.shift(UP)) goes to the last target twice
                    std::function<void(const std::vector<AnimPtr>&)> make_targets = [&](const std::vector<AnimPtr>& list) {
                        std::map<const VMobject*, MobPtr> made;
                        for (auto& a : list) {
                            if (auto* g = dynamic_cast<AnimationGroup*>(a.get())) make_targets(g->anims);
                            auto* tr = dynamic_cast<Transform*>(a.get());
                            if (!tr || !tr->on_finish || !tr->make_target || !tr->mobject) continue;
                            try { made[tr->mobject.get()] = tr->make_target(*tr->mobject); } catch (std::exception&) { made.erase(tr->mobject.get()); }  // (reported at begin())
                        }
                        for (auto& a : list) {
                            auto* tr = dynamic_cast<Transform*>(a.get());
                            if (!tr || !tr->on_finish || !tr->make_target || !tr->mobject) continue;
                            if (auto it = made.find(tr->mobject.get()); it != made.end() && it->second) tr->make_target = [target = it->second](const VMobject&) { return target->copy(); };
                        }
                    };
                    if (anims.size() > 1 || (!anims.empty() && dynamic_cast<AnimationGroup*>(anims[0].get()))) make_targets(anims);
                    // Scene.play: add_mobjects_from_animations for all of them first, then _setup_scene + begin one by one
                    if (st.method == "move_camera") add_trackers(st);
                    prepare_animate_targets(anims);
                    for (auto& a : anims) a->add_to_scene(scene);
                    for (auto& a : anims) {
                        mark(a); a->setup_scene(scene);
                        try { a->begin(); }
                        catch (std::exception& e) {  // a method that fails while .animate builds its target: a warning, the play keeps its time
                            inf.warnings.push_back("step " + std::to_string(si + 1) + ": " + e.what());
                            auto stand_in = std::make_shared<AnimationGroup>(std::vector<AnimPtr>{}, 0.0);
                            stand_in->run_time = a->run_time;
                            a = stand_in;
                        }
                    }

                    auto at = [&](double when, double dt) {
                        // Scene.get_time_progression: np.arange(0, run_time, 1 / frame_rate). The time of a frame is k * (1 / fps) to the
                        // last digit: an animation of a group that starts at 0.6 s runs in the frame at 0.6 s
                        const double unit = 1.0 / std::max(1, p.fps), passed = when - cursor, whole = std::nearbyint(passed * p.fps) * unit;
                        const double elapsed = std::abs(whole - passed) < 1e-9 ? whole : passed;
                        for (auto& a : anims) {
                            if (stepping) {
                                try { a->update_mobjects(dt); }
                                catch (std::exception& e) { if (updater_errors.insert(e.what()).second) inf.warnings.push_back(std::string("updater: ") + e.what()); }
                            }
                            a->interpolate(a->run_time > 0 ? elapsed / a->run_time : 1.0);  // (not cut at 1: rate_func=lambda t: ...)
                        }
                    };
                    if (st.skip) {  // Scene.get_time_progression of a skipped play: one frame, at its end, that is not written
                        const double whole = dur;
                        dur = 0;
                        if (stepping) for (auto& a : anims) suspend(a, true);
                        at(cursor + whole, whole);
                        if (stepping) { update_mobjects(whole); update_self(whole); }
                    } else if (stepping) {
                        for (auto& a : anims) suspend(a, true);
                        pic_anims = &anims;
                        if (t < cursor + dur || opt.each_picture) keep_still(&anims);
                        step_frames(cursor, dur, at);
                        if (t >= cursor + dur) still.clear();
                        pic_anims = nullptr;
                    }
                    if (t < cursor + dur - tie) {
                        if (!stepping) {
                            const long long whole = manim_frame_count(dur, p.fps, false);
                            if (std::any_of(anims.begin(), anims.end(), [&](const AnimPtr& a) { return time_goes_back(*a, whole); }))
                                for (long long k = 0; k < whole && cursor + k / (double)std::max(1, p.fps) < t - 1e-9; ++k) at(cursor + k / (double)std::max(1, p.fps), 0);
                            at(t, 0);
                        }
                        std::function<void(const AnimPtr&)> collect = [&](const AnimPtr& a) {
                            if (a->mobject) for (auto* f : a->mobject->family()) animated.insert(f);
                            if (auto* g = dynamic_cast<AnimationGroup*>(a.get())) for (auto& c : g->anims) collect(c);
                        };
                        for (auto& a : anims) collect(a);
                        playing = true;
                        if (st.method == "move_camera") all_moving = true;
                        inf.current_step = (int)si;
                        inf.step_alpha = std::clamp((t - cursor) / dur, 0.0, 1.0);
                        done = true;
                    } else {
                        if (!stepping && !st.skip && std::any_of(anims.begin(), anims.end(), [&](const AnimPtr& a) { return time_goes_back(*a, manim_frame_count(dur, p.fps, false)); }))
                            for (long long k = 0, whole = manim_frame_count(dur, p.fps, false); k < whole; ++k) at(cursor + k / (double)std::max(1, p.fps), 0);
                        take_picture();
                        for (auto& a : anims) { end_animation(*a); if (stepping) resume_after(a); a->clean_up_from_scene(scene); }
                        if (stepping) {
                            for (auto& a : anims) suspend(a, false);
                            if (!st.skip) update_mobjects(0);
                        }
                    }
                }
            }
        } else if (st.kind == StepKind::Wait || st.kind == StepKind::Code) {
            dur = std::max(0.0, st.duration);
            // Scene.play adds the Wait's own (empty) mobject, and Scene.add the foreground mobjects behind it
            if (st.kind == StepKind::Wait && !done && t >= cursor && !foreground.empty()) scene.add(std::vector<MobPtr>{});
            // wait(frozen_frame=True) / pause(): a frozen frame, the updaters do not run
            // Scene.should_update_mobjects: a wait is a static frame (updaters not run, not even at its end) unless frozen_frame=False,
            // a stop_condition, or a time-based updater (one that takes dt) in the scene
            bool dynamic = st.kind != StepKind::Wait || st.frozen_frame == 0 || st.stop_condition || (st.frozen_frame < 0 && !scene_updaters.empty());
            if (!dynamic && st.frozen_frame < 0) {
                dynamic |= !scene_updaters.empty();
                dynamic |= !ambient.empty() || illusion.theta_on || illusion.phi_on;  // the camera trackers are in the scene with a dt updater
                for (auto& top : scene.mobjects) {
                    for (auto* f : top->family()) {
                        dynamic |= (bool)f->time_updater;  // AnimatedBoundary
                        f->updater_sources.resize(f->updaters.size());
                        for (auto& src : f->updater_sources) dynamic |= updater_takes_dt(src);
                    }
                }
            }
            static_wait = st.kind == StepKind::Wait && !dynamic;
            frozen = static_wait;
            if (stepping && !done && t >= cursor - tie && dur > 0 && dynamic) {
                // Scene.compile_animation_data: a Wait that updates calls update_mobjects(dt=0) once before its first frame
                if (st.kind == StepKind::Wait) update_mobjects(0);
                if (t < cursor + dur || opt.each_picture) keep_still(nullptr);
                pic_waits = true;
                if (st.skip) { update_mobjects(dur); update_self(dur); }
                else {
                    int frames = 0;
                    if (opt.resolve_stops && !st.condition.empty()) {
                        dur = st.max_duration > 0 ? st.max_duration : dur;
                        stop = [&] {
                            ++frames;
                            double held = 0;
                            std::string text = st.condition;
                            const double frame = 1.0 / std::max(1, p.fps);
                            double written = 0;  // self.time: the renderer adds 1 / fps per frame, a still wait all of its frames at once
                            for (size_t s = 0; s < inf.step_frames.size(); ++s) {
                                if (p.steps[s].skip) continue;
                                if (inf.step_frozen[s]) written += inf.step_frames[s] * frame;
                                else for (int k = 0; k < inf.step_frames[s]; ++k) written += frame;
                            }
                            for (int k = 0; k < frames; ++k) written += frame;
                            char now[40];
                            std::snprintf(now, sizeof now, "(%.17g)", written);
                            for (const char* name : {"self.renderer.time", "self.time"})
                                for (size_t at = text.find(name); at != std::string::npos; at = text.find(name, at + 1))
                                    text.replace(at, std::strlen(name), now);
                            if (!eval_condition(text, ctx, held)) { inf.failed_conditions.push_back(si); return true; }
                            return held != 0;
                        };
                    }
                    step_frames(cursor, dur, [](double, double) {});
                    if (stop) {
                        stop = nullptr;
                        if (inf.failed_conditions.empty() || inf.failed_conditions.back() != si) {  // that many frames, and no rounding makes it one more
                            dur = frames / (double)std::max(1, p.fps);
                            while (manim_frame_count(dur, p.fps, false) > frames) dur = std::nextafter(dur, 0.0);
                        }
                    }
                }
                pic_waits = false;
                if (t >= cursor + dur - tie) { still.clear(); if (!st.skip) update_mobjects(0); }
            }
            if (st.skip) dur = 0;
            if (!done && dur > 0) take_picture();
            if (!done && t < cursor + dur - tie) { inf.current_step = (int)si; inf.step_alpha = dur > 0 ? (t - cursor) / dur : 1; done = true; playing = dynamic; }
        } else if (st.kind == StepKind::Camera) {
            bool move = st.method == "move_camera";
            dur = move ? (st.run_time > 0 ? st.run_time : 1.0) : 0;
            if (!done && t >= cursor - tie) {
                if (move) add_trackers(st);
                else if (st.method.rfind("stop_", 0) == 0) {  // Scene.remove(tracker)
                    if (st.method == "stop_3dillusion_camera_rotation") { trackers_in_scene.erase("theta"); trackers_in_scene.erase("phi"); }
                    else trackers_in_scene.erase(st.params.is_object() && st.params.contains("about") && st.params["about"].is_string() ? st.params["about"].get<std::string>() : "theta");
                    if (trackers_in_scene.empty()) before_trackers.clear();
                }
                camera_step(st, move ? camera_rate(st, std::clamp((t - cursor) / dur, 0.0, 1.0)) : 1.0);
                if (stepping && move) {
                    step_frames(cursor, dur, [](double, double) {});
                    if (t >= cursor + dur - tie) update_mobjects(0);
                }
                if (move && t < cursor + dur - tie) { inf.current_step = (int)si; inf.step_alpha = (t - cursor) / dur; done = true; all_moving = true; }
            }
        } else if (st.kind == StepKind::Call) {  // obj.shift(UP): takes no time
            if (!done && t >= cursor - tie && !st.objects.empty()) {
                try {
                    if (st.objects[0] == "self") {  // self.add_updater(lambda dt: ...), self.remove_updater(...)
                        const size_t open = st.code.find('(');
                        const std::string f = open == std::string::npos ? "" : st.code.substr(open + 1, st.code.size() - open - 2);
                        if (st.code.rfind("add_updater(", 0) == 0) scene_updaters.push_back({f, scene_updater(f, ctx)});
                        else scene_updaters.erase(std::remove_if(scene_updaters.begin(), scene_updaters.end(), [&](const auto& g) { return g.first == f; }), scene_updaters.end());
                    } else if (auto m = ctx.lookup(st.objects[0])) apply_method_chain(*m, st.code, ctx);
                    else inf.warnings.push_back("step " + std::to_string(si + 1) + ": " + st.objects[0] + " is a Python-only or missing object");
                } catch (std::exception& e) {
                    inf.warnings.push_back("step " + std::to_string(si + 1) + ": " + e.what());
                }
            }
        } else {  // Add / Remove (and the other Scene methods that change the picture) are instantaneous
            if (!done && t >= cursor - tie) {
                const std::string& sm = st.method;
                std::vector<MobPtr> ms;
                for (auto& id : st.objects) if (auto m = ctx.lookup(id)) ms.push_back(m);
                if (sm == "clear") { scene.mobjects.clear(); foreground.clear(); trackers_in_scene.clear(); before_trackers.clear(); }  // Scene.clear
                else if (sm == "replace") {  // Scene.replace(old, new)
                    if (ms.size() == 2) scene.replace(ms[0], ms[1]);
                    else inf.warnings.push_back("step " + std::to_string(si + 1) + ": replace needs two objects the editor knows");
                } else if (sm == "bring_to_back") {  // remove, then put them first
                    scene.remove(ms);
                    scene.mobjects.insert(scene.mobjects.begin(), ms.begin(), ms.end());
                } else if (sm == "add_foreground_mobject" || sm == "add_foreground_mobjects") {  // list_update, then add
                    add_foreground(ms);
                } else if (sm == "remove_foreground_mobject" || sm == "remove_foreground_mobjects") {  // only the foreground list
                    Scene front;  // (restructure_mobjects(to_remove, "foreground_mobjects"): with the families)
                    front.mobjects = foreground;
                    std::set<const VMobject*> gone;
                    for (auto& m : ms) for (auto* f : m->family()) gone.insert(f);
                    front.restructure(gone);
                    foreground = front.mobjects;
                } else if (st.kind == StepKind::Add) scene.add(ms);
                else scene.remove(ms);
            }
        }
        inf.step_duration.push_back(dur);
        {   // the frames Manim writes for the step: a play ceil(run_time * fps) (at least one), a static wait int(duration * fps)
            int nf = 0;
            if (dur > 1e-12) nf = (int)manim_frame_count(dur, p.fps, static_wait);
            inf.step_frames.push_back(nf);
            if (cam.on && !cairo_set && nf > 0 && t >= cursor && (points_before || draws_points(scene.mobjects))) { cairo_set = true; cairo_fc = fc_before; }
            inf.step_frozen.push_back(frozen);
            if (st.kind == StepKind::Play && nf > 0 && dur * p.fps <= 1e-6) one_pass = false;  // too short for a frame: shown as it begins
            // the frames no animation or updater ran for: a wait that writes frozen frames shows one picture
            if (opt.each_picture && !done && pic_count < nf) picture(cursor, cursor, dur, nf - pic_count);
        }
        if (opt.each_frame && !done && t >= cursor) opt.each_frame(cursor + dur, built);  // as the step leaves it: a finished play, set_value()
        if (t >= cursor - tie) { note_added(cursor); if (dur > 0) ++timed_steps; }
        camera_time(static_wait ? 0.0 : std::clamp(t - cursor, 0.0, dur), dur, camera_moved(st));  // (wait(frozen_frame=True): the trackers are not updated)
        cursor += dur;
        if (done && opt.only_picture) break;
        if (done && !kept_at_t && si + 1 < p.steps.size()) keep_at_t();
    }
    if (kept_at_t) {
        for (auto& [m, was] : at_t) *m = std::move(was);
        foreground = foreground_at_t;
        if (!opt.show_all) scene.mobjects = scene_at_t;  // (show_all: the objects of the later steps are shown as well)
    }
    inf.total = cursor;
    inf.one_pass = one_pass && !done;
    scene.camera = cam;
    show_stray_foreground(scene, animated);
    scene.camera.cairo_center_set = cairo_set; scene.camera.cairo_center = cairo_fc;
    if (!ambient.empty() || illusion.theta_on || illusion.phi_on) all_moving = true;  // the camera trackers have updaters
    if (!cam.on && !all_moving && playing) scene.camera.order = order_while_playing(scene.mobjects, animated, foreground);
    take_picture();
    if (!animated.empty()) scene.camera.seen_from = seen_from(scene.mobjects, animated);
    if (cam.on && !all_moving) {  // Scene.get_moving_mobjects: from the first animated / updating / foreground mobject on
        for (auto& top : scene.mobjects) {
            bool moving = false;
            for (auto* f : top->family())
                if (animated.count(f) || !f->updaters.empty() || std::find_if(foreground.begin(), foreground.end(), [&](const MobPtr& g) { return g.get() == f; }) != foreground.end()) { moving = true; break; }
            if (moving) { if (!before_trackers.count(top.get())) scene.camera.moving_from = top.get(); break; }
        }
    }
    for (auto& o : p.objects) {  // MovingCameraScene: the camera shows its frame
        if (o.type != "CameraFrame") continue;
        if (auto m = whole(o.id)) {
            scene.camera.moving = true;
            scene.camera.moving_center = m->get_center();
            scene.camera.moving_width = m->width();
            scene.camera.moving_height = m->height();
        }
        break;
    }
    for (auto& top : scene.mobjects) {
        auto it = added_at.find(top.get());
        double since = it == added_at.end() ? 0 : std::max(0.0, t - it->second.first - (timed_steps - it->second.second) / (double)p.fps);
        for (auto* m : top->family()) if (m->time_updater) (*m->time_updater)(*m, since);
    }
    inf.objects = built;
    for (auto& m : scene.mobjects)
        for (auto& [id, b] : built)
            if (b == m) inf.visible.push_back(id);
    if (done && !still.empty()) {
        for (auto& top : scene.mobjects) {
            bool changed = false;
            for (auto* f : top->family()) {
                auto was = still.find(f);
                if (was == still.end()) continue;
                const VMobject &a = was->second.first, &b = *f;
                changed = was->second.second != b.submobjects || a.points.size() != b.points.size() || a.fill_opacity != b.fill_opacity || a.stroke_opacity != b.stroke_opacity || a.stroke_width != b.stroke_width ||
                          !(a.fill_color == b.fill_color) || !(a.stroke_color == b.stroke_color);
                for (size_t k = 0; k < a.points.size() && !changed; ++k) changed = (a.points[k] - b.points[k]).norm() > 1e-9;
                if (changed) break;
            }
            if (!changed) continue;
            std::map<const VMobject*, MobPtr> twin;
            top = picture_copy(*top, twin);
            draw_still(twin);
        }
    }
    if (!done && !p.steps.empty()) inf.current_step = (int)p.steps.size() - 1;
    return scene;
}

void prepare_formulas(const Project& p) {
    bool changes = false;  // are there numbers that count?
    for (auto& o : p.objects) changes |= o.type == "ValueTracker" || o.type == "Variable" || o.type == "always_redraw";
    for (auto& st : p.steps) for (auto& a : st.anims) changes |= a.type.rfind("Chang", 0) == 0;  // ChangeDecimalToValue, ChangingDecimal
    std::vector<TexRequest> wanted;
    {   // an evaluation at t = 0 builds everything: the later steps as well, for their durations
        TexRecorder recorder(changes);
        EvalInfo info;
        EvalOptions opt;
        opt.no_traces = true;
        try { evaluate(p, 0, &info, opt); } catch (std::exception&) {}
        wanted = std::move(recorder.wanted);
    }
    compile_all(wanted);
}

// ------------------------------------------------------------------ Python export
bool is_valid_identifier(const std::string& s) {
    if (s.empty() || std::isdigit((unsigned char)s[0])) return false;
    for (char c : s) if (!std::isalnum((unsigned char)c) && c != '_') return false;
    static const std::set<std::string> kw = {"False", "None", "True", "and", "as", "assert", "async", "await", "break",
                                             "class", "continue", "def", "del", "elif", "else", "except", "finally", "for",
                                             "from", "global", "if", "import", "in", "is", "lambda", "nonlocal", "not",
                                             "or", "pass", "raise", "return", "try", "while", "with", "yield", "self"};
    return !kw.count(s);
}

static std::string num(double v) {
    if (std::abs(v - std::round(v)) < 1e-9 && std::abs(v) < 1e12) {
        std::ostringstream o;
        o << (long long)std::llround(v) << ".0";
        return o.str();
    }
    std::ostringstream o;
    o.precision(10);
    o << v;
    return o.str();
}
static std::string time_num(double v) {  // all digits: the number of frames hangs on the last one
    std::string t = num(v);
    if (std::strtod(t.c_str(), nullptr) == v) return t;
    char b[40];
    for (int digits = 11; digits <= 17; ++digits) { std::snprintf(b, sizeof b, "%.*g", digits, v); if (std::strtod(b, nullptr) == v) break; }
    return b;
}

static std::string py_str(const std::string& s) {
    // LaTeX reads better as a raw string: r"\frac{a}{b}"
    if (s.find('\\') != std::string::npos && s.find_first_of("\"\n\t\r") == std::string::npos && s.back() != '\\') return "r\"" + s + "\"";
    std::string o = "\"";
    for (char c : s) {
        switch (c) {
            case '"': o += "\\\""; break;
            case '\\': o += "\\\\"; break;
            case '\n': o += "\\n"; break;
            case '\r': o += "\\r"; break;
            case '\t': o += "\\t"; break;
            default: o += c;
        }
    }
    return o + "\"";
}

static std::string py_vec(const json& v) {
    if (!v.is_array() || v.size() < 2) return "ORIGIN";
    double x = v[0].get<double>(), y = v[1].get<double>(), z = v.size() > 2 ? v[2].get<double>() : 0;
    static const std::vector<std::pair<std::string, Vec3>> named = {
        {"ORIGIN", ORIGIN}, {"UP", UP}, {"DOWN", DOWN}, {"LEFT", LEFT}, {"RIGHT", RIGHT},
        {"UL", UL}, {"UR", UR}, {"DL", DL}, {"DR", DR}, {"IN", IN}, {"OUT", OUT}};
    for (auto& [n, p] : named) if (approx(p, {x, y, z}, 1e-9)) return n;
    for (auto& [n, p] : named) {  // k * DIRECTION
        if (n == "ORIGIN") continue;
        double k = p.x != 0 ? x / p.x : p.y != 0 ? y / p.y : z / p.z;
        if (std::isfinite(k) && k > 0 && approx(p * k, {x, y, z}, 1e-9)) return num(k) + " * " + n;
    }
    return "np.array([" + num(x) + ", " + num(y) + ", " + num(z) + "])";
}

static std::string py_color(const std::string& c) {
    if (c.empty()) return "WHITE";
    if (c[0] != '#') return c;  // already a Manim name
    std::string best;
    std::string up = c;
    for (auto& ch : up) ch = (char)std::toupper((unsigned char)ch);
    for (auto& [n, h] : named_colors()) {
        std::string hu = h;
        for (auto& ch : hu) ch = (char)std::toupper((unsigned char)ch);
        if (hu == up && n.find("GREY") == std::string::npos && (best.empty() || n.size() < best.size())) best = n;
    }
    return best.empty() ? py_str(c) : best;
}

std::string py_value(const ParamDef& d, const json& v) {
    auto live = [](const json& x) { return x.is_object() && x.contains("py") && x["py"].is_string(); };
    if (live(v)) return v["py"].get<std::string>();  // read from the scene: ax.c2p(1, 2)
    switch (d.kind) {
        case PK::Float:
            if (d.or_complex && v.is_array() && v.size() == 2 && v[0].is_number() && v[1].is_number())
                return "complex(" + num(v[0].get<double>()) + ", " + num(v[1].get<double>()) + ")";
            if (d.or_list && v.is_array()) {
                std::string o = v.size() == 1 ? "[" : "(";
                for (size_t i = 0; i < v.size(); ++i) o += (i ? ", " : "") + (v[i].is_number() ? num(v[i].get<double>()) : std::string("0"));
                return o + (v.size() == 1 ? "]" : ")");
            }
            if (!v.is_number()) return "None";
            if (d.or_none && v.get<double>() == 0) return "None";
            if (d.angle) {
                double deg = v.get<double>() / DEGREES;
                if (std::abs(deg - std::round(deg)) < 1e-6) {
                    long long r = std::llround(deg);
                    if (r == 0) return "0";
                    if (r == 180) return "PI";
                    if (r == 360) return "TAU";
                    return std::to_string(r) + " * DEGREES";
                }
            }
            return num(v.get<double>());
        case PK::Int: return v.is_number() ? std::to_string(std::llround(v.get<double>())) : "None";
        case PK::Bool: return v.is_boolean() && v.get<bool>() ? "True" : "False";
        case PK::String: case PK::Enum:
            if (d.or_strings && v.is_array()) {
                std::string o = "[";
                for (size_t i = 0; i < v.size(); ++i) o += (i ? ", " : "") + py_str(v[i].is_string() ? v[i].get<std::string>() : v[i].dump());
                return o + "]";
            }
            if (d.or_object && v.is_string() && v.get<std::string>().size() > 1 && v.get<std::string>()[0] == '@') return v.get<std::string>().substr(1);
            return v.is_string() ? py_str(v.get<std::string>()) : "None";
        case PK::Color:
            if (d.or_none && v == json("none")) return "None";
            if (v.is_array()) {  // a colour list (gradient)
                std::string o = "[";
                for (size_t i = 0; i < v.size(); ++i) o += (i ? ", " : "") + (v[i].is_string() ? py_color(v[i].get<std::string>()) : std::string("None"));
                return o + "]";
            }
            return v.is_string() ? py_color(v.get<std::string>()) : "None";
        case PK::Vec3: return py_vec(v);
        case PK::FloatList: {
            std::string o = "[";
            if (v.is_array()) for (size_t i = 0; i < v.size(); ++i) o += (i ? ", " : "") + (live(v[i]) ? v[i]["py"].get<std::string>() : v[i].is_number_integer() ? std::to_string(v[i].get<long long>()) : num(v[i].get<double>()));
            return o + "]";
        }
        case PK::PointList: {
            std::string o;
            if (v.is_array()) for (size_t i = 0; i < v.size(); ++i) o += (i ? ", " : "") + (live(v[i]) ? v[i]["py"].get<std::string>() : py_vec(v[i]));
            return d.variadic ? o : "[" + o + "]";
        }
        case PK::RateFunc:
            if (v.is_string() && v.get<std::string>().rfind("lambda", 0) == 0) return v.get<std::string>();
            return v.is_string() ? "rate_functions." + v.get<std::string>() : "None";
        case PK::Mobject:
            if (v.is_array()) return py_vec(v);  // or_point parameters
            return v.is_string() && !v.get<std::string>().empty() ? v.get<std::string>() : "None";
        case PK::MobjectList: case PK::StringList: {
            std::string o;
            if (d.kind == PK::MobjectList && !d.variadic && v.is_string()) return v.get<std::string>();  // one object (ShowSubmobjectsOneByOne(g))
            if (v.is_array())
                for (size_t i = 0; i < v.size(); ++i) {
                    std::string item = v[i].is_string() ? v[i].get<std::string>() : v[i].dump();
                    if (d.kind == PK::StringList && !d.raw) item = py_str(item);
                    o += (i ? ", " : "") + item;
                }
            return d.variadic ? o : "[" + o + "]";
        }
        case PK::Python:
            if (v.is_null()) return "None";
            if (d.variadic && v.is_array()) {  // *args kept as the text of each item
                std::string o;
                for (size_t i = 0; i < v.size(); ++i) o += (i ? ", " : "") + (v[i].is_string() ? v[i].get<std::string>() : v[i].dump());
                return o;
            }
            return v.is_string() ? v.get<std::string>() : v.is_boolean() ? (v.get<bool>() ? "True" : "False") : v.dump();
    }
    return "None";
}

static bool differs_from_default(const ParamDef& d, const json& v) {
    if (v.is_null()) return false;
    if (d.def.is_null()) return true;
    if (v.is_number() && d.def.is_number()) return std::abs(v.get<double>() - d.def.get<double>()) > 1e-12;
    return v != d.def;
}

// Builds "pos1, pos2, kw=val, ..." for a class call.
static std::string call_args(const std::vector<ParamDef>& defs, const json& params, const std::set<std::string>& skip) {
    std::vector<std::string> pos, kw;
    std::string extra;
    for (auto& d : defs) {
        if (skip.count(d.name) || d.post) continue;
        json v = params.contains(d.name) ? params[d.name] : d.def;
        if (d.name == "extra_kwargs") { if (v.is_string()) extra = v.get<std::string>(); continue; }
        if (d.positional) {
            std::string s = py_value(d, v);
            if (!(d.variadic && s.empty())) pos.push_back(s);
        } else if (v.is_null() && !d.def.is_null() && params.contains(d.name) && (d.name == "x_length" || d.name == "y_length")) {
            kw.push_back(d.name + "=None");  // Axes(x_length=None): the unit size, not the 12 x 6 default
        } else if (d.kind == PK::Python ? ((v.is_string() && !v.get<std::string>().empty()) || (v.is_boolean() && d.def.is_null())) : differs_from_default(d, v)) {
            kw.push_back(d.name + "=" + py_value(d, v));
        }
    }
    std::string o;
    for (auto& s : pos) o += (o.empty() ? "" : ", ") + s;
    for (auto& s : kw) o += (o.empty() ? "" : ", ") + s;
    if (!extra.empty()) o += (o.empty() ? "" : ", ") + extra;
    return o;
}

static std::string anim_expr(const AnimEntry& a, std::string* animate_opts) {
    auto* def = Registry::get().animation(a.type);
    if (!def) return "Wait()  # unknown animation " + a.type;
    bool chain = a.type == "animate";  // obj.animate.scale(2).shift(UP)
    if (!def->animate_method.empty() || chain) {
        std::string target = a.params.value("mobject", "");
        std::string opts;
        for (auto n : {"run_time", "rate_func", "lag_ratio", "remover", "introducer", "reverse_rate_function", "suspend_mobject_updating"}) {
            auto* pd = def->param(n);
            if (a.type.rfind("animate.add_", 0) == 0 || a.type.rfind("animate.remove_", 0) == 0) {  // (Graph: in extra_kwargs as well, for each part)
                json also = a.params.value("extra_kwargs", json(""));
                if (also.is_string() && (", " + also.get<std::string>()).find(", " + std::string(n) + "=") != std::string::npos) continue;
            }
            if (pd && a.params.contains(n) && !a.params[n].is_null()) opts += (opts.empty() ? "" : ", ") + std::string(n) + "=" + py_value(*pd, a.params[n]);
        }
        for (auto n : {"path_arc_axis", "path_arc", "path_func", "path_arc_centers"}) {  // _AnimationBuilder: setattr on the animation, in this order
            auto* pd = def->param(n);
            if (!pd || !a.params.contains(n) || a.params[n].is_null()) continue;
            if (pd->kind == PK::Python ? !(a.params[n].is_string() && !a.params[n].get<std::string>().empty()) : !differs_from_default(*pd, a.params[n])) continue;
            opts += (opts.empty() ? "" : ", ") + std::string(n) + "=" + py_value(*pd, a.params[n]);
        }
        auto ek = a.params.value("extra_kwargs", json(""));
        if (ek.is_string() && !ek.get<std::string>().empty()) opts += (opts.empty() ? "" : ", ") + ek.get<std::string>();
        std::string args = call_args(def->params, a.params, {"mobject", "run_time", "rate_func", "lag_ratio", "extra_kwargs", "path_arc", "path_arc_axis", "path_func", "path_arc_centers", "remover", "introducer",
                                                             "reverse_rate_function", "suspend_mobject_updating"});
        if (chain) {
            std::string calls = a.params.value("methods", "");
            if (!calls.empty() && calls[0] == '.') calls.erase(0, 1);
            return target + ".animate" + (opts.empty() ? "" : "(" + opts + ")") + "." + calls;
        }
        return target + ".animate" + (opts.empty() ? "" : "(" + opts + ")") + "." + def->animate_method + "(" + args + ")";
    }
    if (a.type == "get_zoom_in_animation" || a.type == "get_zoomed_display_pop_out_animation") {
        std::string opts;
        for (auto n : {"run_time", "rate_func"}) {
            auto* d = def->param(n);
            if (d && a.params.contains(n) && !a.params[n].is_null()) opts += (opts.empty() ? "" : ", ") + std::string(n) + "=" + py_value(*d, a.params[n]);
        }
        return "self." + a.type + "(" + opts + ")";
    }
    if (a.type == "auto_zoom") return "self.camera.auto_zoom(" + call_args(def->params, a.params, {"mobject"}) + ")";
    if (!def->mobject_method.empty())
        return a.params.value("mobject", "") + "." + def->mobject_method + "(" + call_args(def->params, a.params, {"mobject"}) + ")";
    return a.type + "(" + call_args(def->params, a.params, {}) + ")";
}

// An angle the way it is written in Manim scripts: 75 * DEGREES
static std::string py_angle(double v) {
    double deg = v / DEGREES;
    if (std::abs(deg - std::round(deg)) < 1e-9) return std::abs(deg) < 1e-9 ? "0" : std::to_string((long long)std::llround(deg)) + " * DEGREES";
    return num(v);
}

// An updater the importer wrote from Manim's helper functions, as Manim's own call again (see python_import.cpp):
//   lambda mob, dt: __animation_updater__(Rotate(sq, PI), cycle=False, delay=0)  ->  turn_animation_into_updater(...)
//   add_updater(f, speed_aware=True)                                              ->  ChangeSpeed.add_updater(obj, f)
// `args` is the text between the brackets of add_updater(...). "" when it is an ordinary updater.
static std::string updater_export(const std::string& id, std::string args) {
    const std::string marker = "__animation_updater__(";
    size_t at = args.find(marker);
    if (at != std::string::npos) {
        size_t close = args.rfind(')');
        if (close == std::string::npos || close < at + marker.size()) return "";
        return "turn_animation_into_updater(" + args.substr(at + marker.size(), close - at - marker.size()) + ")";
    }
    const std::string flag = ", speed_aware=True";
    size_t f = args.find(flag);
    if (f == std::string::npos) return "";
    args.erase(f, flag.size());
    return "ChangeSpeed.add_updater(" + id + ", " + args + ")";
}


// "#RRRRGGGGBBBB" (Color::to_hex_nearest) is a colour of ManimCpp only: Manim gets ManimColor((r, g, b))
static std::string full_colors(const std::string& code) {
    std::string out;
    size_t i = 0;
    for (size_t at; (at = code.find('#', i)) != std::string::npos;) {
        out.append(code, i, at - i);
        i = at;
        const char q = at > 0 ? code[at - 1] : 0;
        bool full = (q == '"' || q == '\'') && at + 13 < code.size() && code[at + 13] == q;
        for (size_t k = at + 1; full && k <= at + 12; ++k) full = std::isxdigit((unsigned char)code[k]) != 0;
        if (!full) { out += code[i++]; continue; }
        Color c = Color::from_hex(code.substr(at, 13));
        char buf[96];
        std::snprintf(buf, sizeof buf, "ManimColor((%.7f, %.7f, %.7f))", c.r, c.g, c.b);
        out.back() = 'M';  // (in place of the opening quote)
        out += buf + 1;
        i = at + 14;
    }
    return out.append(code, i, std::string::npos);
}

std::string Project::to_python() const {
    std::ostringstream o;
    auto& reg = Registry::get();
    o << "# Generated by ManimCpp";
    if (manim_api().loaded) o << " for Manim " << manim_api().manim_version;
    o << "\nfrom manim import *\n\n";
    o << "config.pixel_width = " << pixel_width << "\nconfig.pixel_height = " << pixel_height
      << "\nconfig.frame_rate = " << fps << "\n";
    if (frame_width > 0) o << "config.frame_width = " << num(frame_width) << "\n";
    if (frame_height > 0) o << "config.frame_height = " << num(frame_height) << "\n";
    if (background_opacity != 1.0) o << "config.background_opacity = " << num(background_opacity) << "\n";
    if (!config_background.empty()) o << "config.background_color = " << py_color(config_background) << "\n";
    if (three_d && near_clip)
        o << "# ManimCpp's near-plane clipping is on for this project. Manim has no such option: it does not clip at the\n"
             "# camera, so lines and shapes that reach the camera are lost here instead of being cut.\n";
    o << "\n\n";
    o << "class " << (is_valid_identifier(scene_name) ? scene_name : "GeneratedScene") << (three_d ? (special_3d ? "(SpecialThreeDScene):\n" : "(ThreeDScene):\n") : zoomed() ? "(ZoomedScene):\n" : moving_camera() ? "(MovingCameraScene):\n" : !scene_base.empty() ? "(" + scene_base + "):\n" : "(Scene):\n");
    if (zoomed()) {  // the scene's own settings: ZoomedScene.__init__
        std::string args, camera, picture;  // ZoomedScene's own keywords, zoomed_camera_config and the display frame's config
        for (auto& obj : objects) {
            if (obj.type != "ZoomedCameraFrame" && obj.type != "ZoomedDisplay") continue;
            auto* def = reg.mobject(obj.type);
            for (auto& d : def->params) {
                if (!obj.params.contains(d.name) || obj.params[d.name].is_null() || obj.params[d.name] == d.def) continue;
                if (args.find(d.name + "=") != std::string::npos) continue;
                const std::string value = d.kind == PK::Color ? py_color(obj.params[d.name].get<std::string>()) : py_value(d, obj.params[d.name]);
                if (d.name.rfind("default_frame_", 0) == 0) camera += ", \"" + d.name + "\": " + value;
                else if (d.name.rfind("zoomed_camera_background_", 0) == 0) camera += ", \"" + d.name.substr(14) + "\": " + value;
                else if (d.name.rfind("display_frame_", 0) == 0) picture += ", \"" + d.name.substr(14) + "\": " + value;
                else args += d.name + "=" + py_value(d, obj.params[d.name]) + ", ";
            }
        }
        if (!camera.empty()) {
            if (camera.find("default_frame_stroke_width") == std::string::npos) camera += ", \"default_frame_stroke_width\": 2";
            args += "zoomed_camera_config={" + camera.substr(2) + "}, ";
        }
        if (!picture.empty()) {
            for (auto rest : {"\"stroke_width\": 3", "\"stroke_color\": WHITE", "\"buff\": 0"})
                if (picture.find(std::string(rest).substr(0, std::string(rest).find(':'))) == std::string::npos) picture += std::string(", ") + rest;
            args += "zoomed_camera_image_mobject_config={\"default_display_frame_config\": {" + picture.substr(2) + "}}, ";
        }
        if (!args.empty()) o << "    def __init__(self, **kwargs):\n        ZoomedScene.__init__(self, " << args << "**kwargs)\n\n";
    }
    o << "    def construct(self):\n";
    o << "        self.camera.background_color = " << py_color(background) << "\n";
    std::vector<std::string> at_start;
    std::set<std::string> later;
    for (auto& st : steps) later.insert(st.defines.begin(), st.defines.end());
    auto define = [&](const ObjectEntry& obj) {
        auto* def = reg.mobject(obj.type);
        if (!def) { o << "        # unknown type " << obj.type << " for " << obj.id << "\n"; return; }
        std::string line = obj.id + " = " + obj.type + "(" + call_args(def->params, obj.params, {}) + ")";
        if (obj.type == "CameraFrame") line = obj.id + " = self.camera.frame";
        if (obj.type == "ZoomedCameraFrame") line = obj.id + " = self.zoomed_camera.frame";
        if (obj.type == "ZoomedDisplay") line = obj.id + " = self.zoomed_display";
        if (!def->mobject_method.empty())  // graph = ax.plot(...)
            line = obj.id + " = " + obj.params.value("mobject", json("")).get<std::string>() + "." + def->mobject_method + "(" +
                   call_args(def->params, obj.params, {"mobject"}) + ")";
        auto placed = [&](const char* n) { return def->param(n) && obj.params.contains(n) && !obj.params[n].is_null(); };
        auto text = [&](const char* n) { return py_value(*def->param(n), obj.params[n]); };
        auto number = [&](const char* n, double fallback) { return obj.params[n].is_number() ? obj.params[n].get<double>() : fallback + 1; };
        if (placed("scale") && std::abs(number("scale", 1) - 1) > 1e-12) line += ".scale(" + text("scale") + ")";
        if (placed("rotation") && def->param("rotation")->post && std::abs(number("rotation", 0)) > 1e-12) line += ".rotate(" + text("rotation") + ")";
        if (placed("position")) line += ".move_to(" + text("position") + ")";
        if (placed("z_index") && std::abs(number("z_index", 0)) > 1e-12) line += ".set_z_index(" + text("z_index") + ")";
        for (auto& call : obj.methods) {
            auto* md = reg.method(call.name);
            if (call.name == "generate_target") {  // what follows is applied to the target: obj.target.shift(...)
                o << "        " << line << "\n        " << obj.id << ".generate_target()\n";
                line = obj.id + ".target";
                continue;
            }
            std::string args = md ? call_args(md->params, call.params, {}) : std::string();
            for (size_t at = args.find(obj.id + "."); at != std::string::npos; at = args.find(obj.id + ".", at + 1))
                if (at == 0 || !(std::isalnum((unsigned char)args[at - 1]) || args[at - 1] == '_' || args[at - 1] == '.')) {  // sq.scale(3 / sq.side_length): the object has to exist first
                    if (line != obj.id) o << "        " << line << "\n";
                    line = obj.id;
                    break;
                }
            if (call.name == "add_updater") {
                std::string special = updater_export(obj.id, args);
                if (!special.empty()) {  // not a method of the chain: its own statement (the chain goes on from the object)
                    o << "        " << line << "\n        " << special << "\n";
                    line = obj.id;
                    continue;
                }
            }
            if (call.name == "add_vertices" || call.name == "add_edges" || call.name == "remove_vertices" || call.name == "remove_edges") {
                if (line != obj.id) o << "        " << line << "\n";
                o << "        " << obj.id << "." << call.name << "(" << args << ")\n";  // they return the new / removed parts, not the graph
                line = obj.id;
                continue;
            }
            line += "." + call.name + "(" + args + ")";
        }
        if (line != obj.id + ".target" && line != obj.id) o << "        " << line << "\n";
        if (obj.add_at_start) at_start.push_back(obj.id);
    };
    for (auto& obj : objects) if (!later.count(obj.id)) define(obj);
    std::stable_sort(at_start.begin(), at_start.end(), [&](const std::string& a, const std::string& b) {
        auto* x = object(a); auto* y = object(b);
        return (x ? x->start_order : 0) < (y ? y->start_order : 0);
    });
    if (!at_start.empty()) {
        o << "        self.add(";
        for (size_t i = 0; i < at_start.size(); ++i) o << (i ? ", " : "") << at_start[i];
        o << ")\n";
    }
    o << "\n";
    bool skipping = false;
    int zoom_plays_done = 0;  // activate_zooming(animate=True) is the zoom-in and the pop-out plays
    for (auto& st : steps) {
        for (auto& id : st.defines) if (auto* obj = object(id)) define(*obj);
        if ((st.kind == StepKind::Play || st.kind == StepKind::Wait) && st.skip != skipping) {
            skipping = st.skip;
            o << "        self.next_section(" << (skipping ? "skip_animations=True" : "") << ")\n";
        }
        if (!st.label.empty()) o << "        # " << st.label << "\n";
        if (st.kind == StepKind::Camera && st.method == "activate_zooming" && st.params.is_object() && st.params.value("animate", false)) zoom_plays_done = 2;
        if (st.kind == StepKind::Play && zoom_plays_done > 0 && st.anims.size() == 1 &&
            (st.anims[0].type == "get_zoom_in_animation" || st.anims[0].type == "get_zoomed_display_pop_out_animation")) { --zoom_plays_done; continue; }
        switch (st.kind) {
            case StepKind::Play: {
                if (st.anims.empty()) break;
                std::vector<std::string> exprs;
                for (auto& a : st.anims) exprs.push_back(anim_expr(a, nullptr));
                std::string inner;
                for (size_t i = 0; i < exprs.size(); ++i) inner += (i ? ", " : "") + exprs[i];
                if (st.group || (st.lag_ratio > 0 && exprs.size() > 1)) {
                    inner = std::string(st.lag_ratio > 0 ? "LaggedStart(" : "AnimationGroup(") + inner;
                    if (st.lag_ratio > 0) inner += ", lag_ratio=" + num(st.lag_ratio);
                    if (!st.group_rate_func.empty()) inner += ", rate_func=" + std::string(st.group_rate_func.rfind("lambda", 0) == 0 ? "" : "rate_functions.") + st.group_rate_func;
                    inner += ")";
                }
                if (st.method == "move_camera") {
                    std::string args;
                    for (auto k : {"phi", "theta", "gamma", "zoom", "focal_distance", "frame_center"}) {
                        if (!st.params.contains(k) || st.params[k].is_null()) continue;
                        auto& v = st.params[k];
                        std::string key = k;
                        bool angle = key == "phi" || key == "theta" || key == "gamma";
                        if (v.is_number()) args += key + "=" + (angle ? py_angle(v.get<double>()) : num(v.get<double>())) + ", ";
                        else if (v.is_array()) args += key + "=" + py_vec(v) + ", ";
                        else if (v.is_string() && key == "frame_center") args += key + "=" + v.get<std::string>() + ", ";
                    }
                    o << "        self.move_camera(" << args << "added_anims=[" << inner << "]";
                    if (st.run_time > 0) o << ", run_time=" << time_num(st.run_time);
                    if (!st.rate_func.empty()) o << ", rate_func=rate_functions." << st.rate_func;
                    o << ")\n";
                    break;
                }
                o << "        self.play(" << inner;
                if (st.run_time > 0) o << ", run_time=" << time_num(st.run_time);
                o << ")\n";
                break;
            }
            case StepKind::Wait:
                if (!st.condition.empty()) { o << "        self.wait(" << time_num(st.max_duration) << ", stop_condition=lambda: " << st.condition << ")\n"; break; }
                o << "        self.wait(" << time_num(st.duration) << (st.frozen_frame >= 0 ? std::string(", frozen_frame=") + (st.frozen_frame ? "True" : "False") : std::string()) << ")\n";
                break;
            case StepKind::Add: case StepKind::Remove: {
                if (st.method == "clear") { o << "        self.clear()\n"; break; }
                if (st.objects.empty()) break;
                o << "        self." << (!st.method.empty() ? st.method : st.kind == StepKind::Add ? "add" : "remove") << "(";
                for (size_t i = 0; i < st.objects.size(); ++i) o << (i ? ", " : "") << st.objects[i];
                o << ")\n";
                break;
            }
            case StepKind::Camera: {
                if (st.method == "background_color") { o << "        self.camera.background_color = " << py_color(st.params.value("color", "#000000")) << "\n"; break; }
                std::string args;
                auto arg = [&](const std::string& s) { args += (args.empty() ? "" : ", ") + s; };
                for (auto& id : st.objects) arg(id);
                for (auto k : {"phi", "theta", "gamma", "zoom", "focal_distance", "frame_center", "rate", "about", "origin_phi", "origin_theta",
                               "use_static_center_func", "center_func", "point", "animate"}) {
                    if (!st.params.contains(k) || st.params[k].is_null()) continue;
                    auto& v = st.params[k];
                    std::string key = k;
                    if (v.is_boolean()) { arg(key + "=" + (v.get<bool>() ? "True" : "False")); continue; }
                    if (key == "point" && v.is_array()) { arg(py_vec(v)); continue; }  // light_source.move_to(point)
                    if (key == "center_func" && v.is_array()) { arg("center_func=lambda: " + py_vec(v)); continue; }
                    bool angle = key == "phi" || key == "theta" || key == "gamma" || key == "origin_phi" || key == "origin_theta";
                    if (v.is_number()) arg(key + "=" + (angle ? py_angle(v.get<double>()) : num(v.get<double>())));
                    else if (v.is_string() && key == "frame_center") arg(key + "=" + v.get<std::string>());  // an object of the scene
                    else if (v.is_string()) arg(key + "=\"" + v.get<std::string>() + "\"");
                    else if (v.is_array()) arg(key + "=" + py_vec(v));
                }
                if (st.method == "move_camera" && st.run_time > 0) arg("run_time=" + time_num(st.run_time));
                if (st.method == "move_camera" && !st.rate_func.empty()) arg("rate_func=rate_functions." + st.rate_func);
                if (st.method == "should_apply_shading") {
                    o << "        self.camera.should_apply_shading = " << (st.params.value("value", 1.0) != 0 ? "True" : "False") << "\n";
                    break;
                }
                o << "        self." << (st.method.rfind("light_source.", 0) == 0 ? "camera." : "") << st.method << "(" << args << ")\n";
                break;
            }
            case StepKind::Call:
                if (st.objects.empty() && !st.method.empty()) o << "        self." << st.method << "(" << st.code << ")\n";
                if (!st.objects.empty() && !st.code.empty()) {
                    std::string special;
                    const std::string head = "add_updater(";
                    if (st.code.rfind(head, 0) == 0 && st.code.back() == ')')
                        special = updater_export(st.objects[0], st.code.substr(head.size(), st.code.size() - head.size() - 1));
                    if (!special.empty()) o << "        " << special << "\n";
                    else o << "        " << st.objects[0] << "." << st.code << "\n";
                }
                break;
            case StepKind::Code: {
                std::istringstream lines(st.code);
                std::string l;
                while (std::getline(lines, l)) o << "        " << l << "\n";
                break;
            }
        }
    }
    if (steps.empty()) o << "        self.wait()  # manimcpp: empty timeline\n";
    return full_colors(o.str());
}

}  // namespace mc
