#include "project.h"

#include <cctype>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <limits>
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
        "light_source.move_to", "light_source.shift"};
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
            case StepKind::Wait: js["duration"] = s.duration; if (s.frozen_frame >= 0) js["frozen_frame"] = s.frozen_frame != 0; if (s.stop_condition) js["stop_condition"] = true; break;
            case StepKind::Add: case StepKind::Remove:
                js["objects"] = s.objects;
                if (!s.method.empty()) js["method"] = s.method;
                break;
            case StepKind::Code: js["code"] = s.code; js["duration"] = s.duration; break;
            case StepKind::Call: js["objects"] = s.objects; js["code"] = s.code; break;
            case StepKind::Camera:
                js["method"] = s.method; js["params"] = s.params; js["run_time"] = s.run_time;
                if (!s.objects.empty()) js["objects"] = s.objects;
                break;
        }
        if (!s.rate_func.empty()) js["rate_func"] = s.rate_func;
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
        for (size_t at = text.find("baked('"); at != std::string::npos; at = text.find("baked('", at + 1)) {
            size_t end = text.find('\'', at + 7);
            if (end == std::string::npos) break;
            const std::string id = text.substr(at + 7, end - at - 7);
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
        c.frame_height = fw * c.pixel_height / (double)c.pixel_width;
    }
    return c;
}

// ------------------------------------------------------------------ evaluation
static double default_run_time(const Animation& a) { return a.run_time; }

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
        Color bg = parse_color(p.background);
        frame_config().background[0] = bg.r; frame_config().background[1] = bg.g; frame_config().background[2] = bg.b;
    } catch (...) {}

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
    std::vector<MobPtr> foreground;  // Scene.add_foreground_mobjects: always drawn last
    auto camera_field = [&](const std::string& k) -> double* {
        return k == "phi" ? &cam.phi : k == "theta" ? &cam.theta : k == "gamma" ? &cam.gamma : k == "zoom" ? &cam.zoom
             : k == "focal_distance" ? &cam.focal_distance : nullptr;
    };
    auto camera_rate = [](const Step& st, double x) { return st.rate_func.empty() ? smooth(x) : rate_func_by_name(st.rate_func)(x); };  // move_camera(rate_func=...)
    auto camera_step = [&](const Step& st, double alpha) {
        auto number = [&](const char* k, double fallback) { return st.params.contains(k) && st.params[k].is_number() ? st.params[k].get<double>() : fallback; };
        std::string about = st.params.value("about", json("theta")).is_string() ? st.params.value("about", "theta") : "theta";
        for (auto& ch : about) ch = (char)std::tolower((unsigned char)ch);  // about.lower()
        const std::string& m = st.method;
        if (m == "set_camera_orientation" || m == "move_camera") {
            for (auto k : {"phi", "theta", "gamma", "zoom", "focal_distance"})
                if (st.params.contains(k) && st.params[k].is_number()) { double* f = camera_field(k); *f = lerp(*f, st.params[k].get<double>(), alpha); }
            if (st.params.contains("frame_center") && st.params["frame_center"].is_string()) {  // frame_center=mobject: move_to(mobject)
                if (auto mob = ctx.lookup(st.params["frame_center"].get<std::string>())) cam.frame_center = lerp(cam.frame_center, mob->get_center(), alpha);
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
        } else if (m == "begin_ambient_camera_rotation") ambient[about] += number("rate", 0.02);  // each call adds an updater: the rates add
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
                bool animated = st.params.is_object() && st.params.value("animate", false);  // activate_zooming(animate=True): the two plays add them
                for (auto& x : {frame, display}) {
                    if (!animated) scene.add(x);
                    if (std::find(foreground.begin(), foreground.end(), x) == foreground.end()) foreground.push_back(x);
                }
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
    // The trackers' updaters get dt = 0 on the first frame of a play and again at its end, so a finished step integrates run_time - 1/fps.
    // A tracker that a move_camera animates is suspended while it runs (Animation.begin): `moved` are its fields.
    auto camera_time = [&](double elapsed, double dur, const std::set<std::string>& moved) {
        if (elapsed <= 0) return;
        if (dur > 0 && elapsed >= dur) elapsed = std::max(0.0, dur - 1.0 / std::max(1, p.fps));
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
    bool stepping = (bool)opt.each_frame || (bool)opt.each_picture;
    for (auto& o : p.objects) {
        stepping |= o.type == "always_redraw" || o.type == "Graph" || o.type == "DiGraph" || o.type == "Variable";  // Graph.update_edges runs at every frame
        stepping |= o.type == "Polyhedron" || o.type == "Tetrahedron" || o.type == "Octahedron" || o.type == "Icosahedron" ||
                    o.type == "Dodecahedron" || o.type == "ConvexHull3D";  // Polyhedron.update_faces
        for (auto& c : o.methods) stepping |= c.name == "add_updater" || c.name == "start_animation";
    }
    for (auto& st : p.steps) stepping |= st.kind == StepKind::Call && (st.code.find("add_updater") != std::string::npos || st.code.find("start_animation") != std::string::npos);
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
    for (auto& st : p.steps) {
        if (st.anims.size() < 2) continue;
        for (size_t k = 0; k < st.anims.size(); ++k) {
            auto& an = st.anims[k];
            if (an.type != "UpdateFromFunc" && an.type != "UpdateFromAlphaFunc") {
                stepping |= an.params.dump().find("UpdateFrom") != std::string::npos;  // (inside a group: as before)
                continue;
            }
            std::set<std::string> read, moved;
            if (!function_reads(an.params.value("update_function", json()), read)) { stepping = true; continue; }
            if (an.params.contains("mobject") && an.params["mobject"].is_string()) read.erase(an.params["mobject"].get<std::string>());
            if (read.empty()) continue;
            for (size_t o = 0; o < st.anims.size(); ++o)
                if (o != k) objects_named(st.anims[o].params.dump(), moved);
            for (auto& id : read) if (moved.count(id)) { stepping = true; break; }
        }
    }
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
    std::function<void(const AnimPtr&, std::set<const VMobject*>&)> animated_by = [&](const AnimPtr& a, std::set<const VMobject*>& out) {
        if (a->mobject) for (auto* f : a->mobject->family()) out.insert(f);
        if (auto* g = dynamic_cast<AnimationGroup*>(a.get())) for (auto& c : g->anims) animated_by(c, out);
    };
    // TracedPath: the point it follows. traced_point_func: dot.get_center, lambda: dot.get_end(), ...
    struct Trace { std::string target, method, expression; bool general = false; };
    static const std::map<std::string, Vec3> trace_edges = {{"get_center", ORIGIN}, {"get_top", UP}, {"get_bottom", DOWN}, {"get_left", LEFT}, {"get_right", RIGHT}};
    auto trace_of = [&](const ObjectEntry& o) {
        Trace tr;
        std::string f = o.params.value("traced_point_func", json("")).is_string() ? o.params.value("traced_point_func", "") : "";
        if (f.compare(0, 6, "lambda") == 0 && f.find(':') != std::string::npos) f.erase(0, f.find(':') + 1);
        f.erase(std::remove_if(f.begin(), f.end(), [](char ch) { return ch == ' ' || ch == '(' || ch == ')'; }), f.end());
        size_t dot = f.rfind('.');
        tr.target = dot == std::string::npos ? f : f.substr(0, dot);
        tr.method = dot == std::string::npos ? "" : f.substr(dot + 1);
        // any other zero-argument callable (changing.py:147 calls it): lambda: d.get_center() + UP, lambda: np.array([tr.get_value(), 1, 0])
        tr.expression = o.params.value("traced_point_func", json("")).is_string() ? o.params.value("traced_point_func", "") : "";
        if (tr.expression.compare(0, 6, "lambda") == 0 && tr.expression.find(':') != std::string::npos) tr.expression.erase(0, tr.expression.find(':') + 1);
        tr.general = !built.count(tr.target) || (!trace_edges.count(tr.method) && tr.method != "get_start" && tr.method != "get_end");
        return tr;
    };
    // 1: the point, 0: the expression cannot be evaluated, -1: the object is not there. Throws what the expression throws.
    auto trace_point = [&](const Trace& tr, const std::map<std::string, MobPtr>& objects, Vec3& q) -> int {
        if (tr.general) {
            BuildCtx sc;
            sc.lookup = [&](const std::string& id) -> MobPtr {
                auto it = objects.find(id);
                if (it != objects.end()) return it->second;
                return object_part([&](const std::string& n) -> MobPtr { auto k = objects.find(n); return k == objects.end() ? nullptr : k->second; }, id);
            };
            sc.fps = p.fps;
            return eval_point_expression(tr.expression, sc, q) ? 1 : 0;
        }
        auto si = objects.find(tr.target);
        if (si == objects.end()) return -1;
        const VMobject& m = *si->second;
        Vec3 ls, le;
        line_ends(m, ls, le);  // get_start / get_end: the tip point of an arrow, the first / last dash of a DashedLine
        q = tr.method == "get_start" ? ls : tr.method == "get_end" ? le : m.get_critical_point(trace_edges.at(tr.method));
        return 1;
    };
    auto trace_apply = [&](const ObjectEntry& o, VMobject& path, const std::vector<Vec3>& samples) {
        ParamReader r(reg.mobject(o.type)->params, o.params);
        path.points = TracedPath(samples, 2, Color{1, 1, 1, 1}, r.f("dissipating_time", 0), p.fps)->points;
        // stroke_opacity=[0, 1] goes to the VMobject (changing.py:134): one opacity per colour row, a gradient along the mobject
        std::vector<double> ops;
        if (o.params.contains("stroke_opacity") && o.params["stroke_opacity"].is_array())
            for (auto& x : o.params["stroke_opacity"]) if (x.is_number()) ops.push_back(x.get<double>());
        if (ops.empty() && o.params.contains("extra_kwargs") && o.params["extra_kwargs"].is_string()) {
            std::smatch mm;
            std::string ek = o.params["extra_kwargs"].get<std::string>();
            if (std::regex_search(ek, mm, std::regex(R"(stroke_opacity\s*=\s*[\[\(]([^\]\)]*)[\]\)])"))) {
                std::stringstream ss(mm[1].str());
                std::string tok;
                while (std::getline(ss, tok, ',')) { try { ops.push_back(std::stod(tok)); } catch (std::exception&) {} }
            }
        }
        path.stroke_opacities = ops.size() >= 2 ? ops : std::vector<double>{};
        if (ops.size() == 1) path.stroke_opacity = ops[0];
    };

    // EvalOptions::each_picture (the fast render): what the end of this function does for the one time t, done for every
    // frame on the way and on a copy, so that the timeline does not have to be replayed for each frame.
    const Step* pic_step = nullptr;                  // the step that is playing
    const std::vector<AnimPtr>* pic_anims = nullptr;  // ... and its animations
    Camera3D pic_cam = cam;                           // the camera when the step began
    auto pic_illusion = illusion;
    int pic_count = 0;                                // frames handed out for the step
    std::map<std::string, std::vector<Vec3>> pic_traces;  // TracedPath: the points so far, one per frame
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
    auto picture = [&](double when, double start, double dur, int repeat) {
        if (repeat <= 0) return;
        pic_count += repeat;
        Scene pic;
        pic.mobjects = scene.mobjects;
        for (auto& f : foreground)
            if (pic.contains(f)) { pic.remove(f); pic.add(f); }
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
        if (view.on && !moving_all) {
            std::set<const VMobject*> animated_now;
            if (pic_anims) for (auto& a : *pic_anims) animated_by(a, animated_now);
            for (auto& top : pic.mobjects) {
                bool moving = false;
                for (auto* f : top->family())
                    if (animated_now.count(f) || !f->updaters.empty() || std::find_if(foreground.begin(), foreground.end(), [&](const MobPtr& g) { return g.get() == f; }) != foreground.end()) { moving = true; break; }
                if (moving) { moving_from = top.get(); break; }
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
        if (moving_from) view.moving_from = twin[moving_from].get();
        pic.camera = view;
        int begun = timed_steps + (dur > 0 ? 1 : 0);  // the step that is playing counts
        for (size_t i = 0; i < live.size(); ++i) {
            auto it = added_at.find(live[i].get());
            double since_when = it == added_at.end() ? start : it->second.first;
            int since_steps = it == added_at.end() ? timed_steps : it->second.second;
            double since = std::max(0.0, when - since_when - (begun - since_steps) / (double)p.fps);
            for (auto* m : pic.mobjects[i]->family()) if (m->time_updater) (*m->time_updater)(*m, since);
        }
        if (!opt.no_traces)
            for (auto& o : p.objects) {
                if (o.type != "TracedPath") continue;
                auto bi = built.find(o.id);
                if (bi == built.end() || !scene.contains(bi->second)) continue;
                auto ti = twin.find(bi->second.get());
                if (ti == twin.end()) continue;
                Trace tr = trace_of(o);
                if (tr.general && tr.expression.find('(') == std::string::npos) continue;
                auto& samples = pic_traces[o.id];
                Vec3 q;
                try {
                    if (trace_point(tr, built, q) == 1) samples.insert(samples.end(), (size_t)repeat, q);
                } catch (std::exception&) {}
                if (samples.size() > 3001) samples.erase(samples.begin(), samples.end() - 3001);
                trace_apply(o, *ti->second, samples);
            }
        EvalInfo now;
        now.objects = built;
        for (auto& m : live)
            for (auto& [id, b] : built)
                if (b == m) now.visible.push_back(id);
        opt.each_picture(when, pic, repeat, now);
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
    // The frames of a step that starts at `start` and lasts `dur`, up to time t; `at` moves the animations to a time.
    auto step_frames = [&](double start, double dur, const std::function<void(double, double)>& at) {
        const double frame = 1.0 / std::max(1, p.fps);
        long long n = (long long)std::ceil(dur * p.fps - 1e-6);
        double last = start;
        bool any = false;
        for (long long k = 0; k < n && start + k * frame <= t + 1e-9; ++k) {
            last = start + k * frame;
            at(last, k == 0 ? 0.0 : frame);
            update_mobjects(k == 0 ? 0.0 : frame);
            if (opt.each_frame) opt.each_frame(last, built);
            if (opt.each_picture) picture(last, start, dur, 1);
            any = true;
        }
        if (any && t < start + dur && t > last + 1e-9) { at(t, t - last); update_mobjects(t - last); if (opt.each_frame) opt.each_frame(t, built); }
    };
    std::function<void(const AnimPtr&, bool)> suspend = [&](const AnimPtr& a, bool on) {
        if (auto* g = dynamic_cast<AnimationGroup*>(a.get())) for (auto& c : g->anims) suspend(c, on);
        if (a->mobject && (!on || a->suspend_mobject_updating)) for (auto* f : a->mobject->family()) f->updating_suspended = on;
    };

    double cursor = 0;
    bool done = false;
    std::set<const VMobject*> animated;  // the mobjects of the animations playing at t (their families)
    bool all_moving = false;             // ThreeDScene.get_moving_mobjects: the camera moves, so everything is redrawn
    for (size_t si = 0; si < p.steps.size(); ++si) {
        const Step& st = p.steps[si];
        inf.step_start.push_back(cursor);
        double dur = 0;
        bool static_wait = false;  // a wait that writes frozen frames
        if (opt.each_picture) { pic_step = &st; pic_anims = nullptr; pic_cam = cam; pic_illusion = illusion; pic_count = 0; }
        // (also after t: the durations of the later steps need their objects; they see the scene as it is at t)
        for (auto& id : st.defines) if (auto* o = p.object(id)) build(*o);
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
                    inf.warnings.push_back("step " + std::to_string(si + 1) + ": " + e.what());
                    failed_rt = std::max(failed_rt, rt);
                }
            }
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
                if (!done && t >= cursor) camera_step(st, camera_rate(st, std::clamp((t - cursor) / turn, 0.0, 1.0)));
            }
            if (!done) {
                if (t < cursor) {
                    done = true;
                } else {
                    std::function<void(const AnimPtr&)> mark = [&](const AnimPtr& a) {
                        a->stepped = stepping;
                        if (auto* g = dynamic_cast<AnimationGroup*>(a.get())) for (auto& c : g->anims) mark(c);
                    };
                    // Scene.play: add_mobjects_from_animations for all of them first, then _setup_scene + begin one by one
                    for (auto& a : anims) a->add_to_scene(scene);
                    for (auto& a : anims) { mark(a); a->setup_scene(scene); a->begin(); }
                    auto at = [&](double when, double dt) {
                        for (auto& a : anims) {
                            if (stepping) {
                                try { a->update_mobjects(dt); }
                                catch (std::exception& e) { if (updater_errors.insert(e.what()).second) inf.warnings.push_back(std::string("updater: ") + e.what()); }
                            }
                            a->interpolate(a->run_time > 0 ? std::clamp((when - cursor) / a->run_time, 0.0, 1.0) : 1.0);
                        }
                    };
                    if (stepping) {
                        for (auto& a : anims) suspend(a, true);
                        pic_anims = &anims;
                        step_frames(cursor, dur, at);
                        pic_anims = nullptr;
                    }
                    if (t < cursor + dur) {
                        if (!stepping) at(t, 0);
                        std::function<void(const AnimPtr&)> collect = [&](const AnimPtr& a) {
                            if (a->mobject) for (auto* f : a->mobject->family()) animated.insert(f);
                            if (auto* g = dynamic_cast<AnimationGroup*>(a.get())) for (auto& c : g->anims) collect(c);
                        };
                        for (auto& a : anims) collect(a);
                        if (st.method == "move_camera") all_moving = true;
                        inf.current_step = (int)si;
                        inf.step_alpha = std::clamp((t - cursor) / dur, 0.0, 1.0);
                        done = true;
                    } else {
                        for (auto& a : anims) { a->finish(); a->clean_up_from_scene(scene); }
                        if (stepping) {
                            for (auto& a : anims) suspend(a, false);
                            update_mobjects(0);
                        }
                    }
                }
            }
        } else if (st.kind == StepKind::Wait || st.kind == StepKind::Code) {
            dur = std::max(0.0, st.duration);
            // wait(frozen_frame=True) / pause(): a frozen frame, the updaters do not run
            // Scene.should_update_mobjects: a wait is a static frame (updaters not run, not even at its end) unless frozen_frame=False,
            // a stop_condition, or a time-based updater (one that takes dt) in the scene
            bool dynamic = st.kind != StepKind::Wait || st.frozen_frame == 0 || st.stop_condition;
            if (!dynamic && st.frozen_frame < 0) {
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
            if (stepping && !done && t >= cursor && dur > 0 && dynamic) {
                step_frames(cursor, dur, [](double, double) {});
                if (t >= cursor + dur) update_mobjects(0);
            }
            if (!done && t < cursor + dur) { inf.current_step = (int)si; inf.step_alpha = dur > 0 ? (t - cursor) / dur : 1; done = true; }
        } else if (st.kind == StepKind::Camera) {
            bool move = st.method == "move_camera";
            dur = move ? (st.run_time > 0 ? st.run_time : 1.0) : 0;
            if (!done && t >= cursor) {
                camera_step(st, move ? camera_rate(st, std::clamp((t - cursor) / dur, 0.0, 1.0)) : 1.0);
                if (stepping && move) {
                    step_frames(cursor, dur, [](double, double) {});
                    if (t >= cursor + dur) update_mobjects(0);
                }
                if (move && t < cursor + dur) { inf.current_step = (int)si; inf.step_alpha = (t - cursor) / dur; done = true; all_moving = true; }
            }
        } else if (st.kind == StepKind::Call) {  // obj.shift(UP): takes no time
            if (!done && t >= cursor && !st.objects.empty()) {
                try {
                    if (auto m = ctx.lookup(st.objects[0])) apply_method_chain(*m, st.code, ctx);
                    else inf.warnings.push_back("step " + std::to_string(si + 1) + ": " + st.objects[0] + " is a Python-only or missing object");
                } catch (std::exception& e) {
                    inf.warnings.push_back("step " + std::to_string(si + 1) + ": " + e.what());
                }
            }
        } else {  // Add / Remove (and the other Scene methods that change the picture) are instantaneous
            if (!done && t >= cursor) {
                const std::string& sm = st.method;
                std::vector<MobPtr> ms;
                for (auto& id : st.objects) if (auto m = ctx.lookup(id)) ms.push_back(m);
                if (sm == "clear") { scene.mobjects.clear(); foreground.clear(); }  // Scene.clear
                else if (sm == "replace") {  // Scene.replace(old, new)
                    if (ms.size() == 2) scene.replace(ms[0], ms[1]);
                    else inf.warnings.push_back("step " + std::to_string(si + 1) + ": replace needs two objects the editor knows");
                } else if (sm == "bring_to_back") {  // remove, then put them first
                    for (auto& m : ms) scene.remove(m);
                    scene.mobjects.insert(scene.mobjects.begin(), ms.begin(), ms.end());
                } else if (sm == "add_foreground_mobject" || sm == "add_foreground_mobjects") {  // list_update, then add
                    for (auto& m : ms) if (std::find(foreground.begin(), foreground.end(), m) == foreground.end()) foreground.push_back(m);
                    for (auto& m : ms) scene.add(m);
                } else if (sm == "remove_foreground_mobject" || sm == "remove_foreground_mobjects") {  // only the foreground list
                    for (auto& m : ms) foreground.erase(std::remove(foreground.begin(), foreground.end(), m), foreground.end());
                } else
                    for (auto& m : ms) st.kind == StepKind::Add ? scene.add(m) : scene.remove(m);
            }
        }
        inf.step_duration.push_back(dur);
        {   // the frames Manim writes for the step: a play ceil(run_time * fps) (at least one), a static wait int(duration * fps)
            int nf = 0;
            if (dur > 1e-12) {
                double x = dur * p.fps;
                nf = static_wait ? (int)std::floor(x + 1e-6) : (int)std::ceil(x - 1e-6);
                if (st.kind == StepKind::Play) nf = std::max(nf, 1);
            }
            inf.step_frames.push_back(nf);
            // the frames no animation or updater ran for: a wait that writes frozen frames shows one picture
            if (opt.each_picture && !done && pic_count < nf) picture(cursor, cursor, dur, nf - pic_count);
        }
        if (t >= cursor) { note_added(cursor); if (dur > 0) ++timed_steps; }
        camera_time(std::clamp(t - cursor, 0.0, dur), dur, camera_moved(st));
        cursor += dur;
    }
    inf.total = cursor;
    scene.camera = cam;
    for (auto& f : foreground)
        if (scene.contains(f)) { scene.remove(f); scene.add(f); }
    if (!ambient.empty() || illusion.theta_on || illusion.phi_on) all_moving = true;  // the camera trackers have updaters
    if (cam.on && !all_moving) {  // Scene.get_moving_mobjects: from the first animated / updating / foreground mobject on
        for (auto& top : scene.mobjects) {
            bool moving = false;
            for (auto* f : top->family())
                if (animated.count(f) || !f->updaters.empty() || std::find_if(foreground.begin(), foreground.end(), [&](const MobPtr& g) { return g.get() == f; }) != foreground.end()) { moving = true; break; }
            if (moving) { scene.camera.moving_from = top.get(); break; }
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
    if (!opt.no_traces && !opt.each_picture)  // (each_picture has traced them on the way)
        for (auto& o : p.objects) {
            if (o.type != "TracedPath") continue;
            auto bi = built.find(o.id);
            auto ai = bi == built.end() ? added_at.end() : added_at.find(bi->second.get());
            if (ai == added_at.end() || !scene.contains(bi->second)) continue;
            const Trace tr = trace_of(o);
            const std::string& expression = tr.expression;
            const bool general = tr.general;
            if (general && expression.find_first_not_of(" \t") == std::string::npos) {
                inf.warnings.push_back(o.id + ": traced_point_func is empty");
                continue;
            }
            if (general && expression.find('(') == std::string::npos) {  // a bound method of something that is not a plain object
                inf.warnings.push_back(o.id + ": traced_point_func must be like dot.get_center (get_start, get_end, get_top, ...) of an object, or a lambda");
                continue;
            }
            long long first = (long long)std::ceil(ai->second.first * p.fps - 1e-6), last = (long long)std::floor(t * p.fps + 1e-6);
            if (last - first > 3000) { inf.warnings.push_back(o.id + ": only the last 3000 frames are traced"); first = last - 3000; }
            std::vector<Vec3> samples;
            EvalOptions sub_opt = opt;
            sub_opt.no_traces = true;
            sub_opt.each_frame = nullptr;
            for (long long j = first; j <= last; ++j) {
                EvalInfo sub;
                evaluate(p, j / (double)p.fps, &sub, sub_opt);
                Vec3 q;
                try {
                    int got = trace_point(tr, sub.objects, q);
                    if (got == 1) samples.push_back(q);
                    else if (got == 0 && j == first) inf.warnings.push_back(o.id + ": cannot evaluate traced_point_func " + expression);
                } catch (std::exception& e) {
                    if (general && j == first) inf.warnings.push_back(o.id + ": traced_point_func: " + e.what());
                    else if (!general) throw;
                }
            }
            trace_apply(o, *bi->second, samples);
        }
    if (opt.each_picture)  // the scene that is returned shows the traces too
        for (auto& o : p.objects) {
            auto bi = built.find(o.id);
            auto ti = pic_traces.find(o.id);
            if (o.type == "TracedPath" && bi != built.end() && ti != pic_traces.end()) trace_apply(o, *bi->second, ti->second);
        }
    inf.objects = built;
    for (auto& m : scene.mobjects)
        for (auto& [id, b] : built)
            if (b == m) inf.visible.push_back(id);
    if (!done && !p.steps.empty()) inf.current_step = (int)p.steps.size() - 1;
    return scene;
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

static std::string py_str(const std::string& s) {
    // LaTeX reads better as a raw string: r"\frac{a}{b}"
    if (s.find('\\') != std::string::npos && s.find_first_of("\"\n\t") == std::string::npos && s.back() != '\\') return "r\"" + s + "\"";
    std::string o = "\"";
    for (char c : s) {
        switch (c) {
            case '"': o += "\\\""; break;
            case '\\': o += "\\\\"; break;
            case '\n': o += "\\n"; break;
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
        for (auto n : {"run_time", "rate_func", "lag_ratio"}) {
            auto* pd = def->param(n);
            if (pd && a.params.contains(n) && !a.params[n].is_null()) opts += (opts.empty() ? "" : ", ") + std::string(n) + "=" + py_value(*pd, a.params[n]);
        }
        for (auto n : {"path_arc", "path_arc_axis", "path_func", "path_arc_centers"}) {  // _AnimationBuilder: setattr on the animation
            auto* pd = def->param(n);
            if (!pd || !a.params.contains(n) || a.params[n].is_null()) continue;
            if (pd->kind == PK::Python ? !(a.params[n].is_string() && !a.params[n].get<std::string>().empty()) : !differs_from_default(*pd, a.params[n])) continue;
            opts += (opts.empty() ? "" : ", ") + std::string(n) + "=" + py_value(*pd, a.params[n]);
        }
        auto ek = a.params.value("extra_kwargs", json(""));
        if (ek.is_string() && !ek.get<std::string>().empty()) opts += (opts.empty() ? "" : ", ") + ek.get<std::string>();
        std::string args = call_args(def->params, a.params, {"mobject", "run_time", "rate_func", "lag_ratio", "extra_kwargs", "path_arc", "path_arc_axis", "path_func", "path_arc_centers"});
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
    if (three_d && near_clip)
        o << "# ManimCpp's near-plane clipping is on for this project. Manim has no such option: it does not clip at the\n"
             "# camera, so lines and shapes that reach the camera are lost here instead of being cut.\n";
    o << "\n\n";
    o << "class " << (is_valid_identifier(scene_name) ? scene_name : "GeneratedScene") << (three_d ? (special_3d ? "(SpecialThreeDScene):\n" : "(ThreeDScene):\n") : zoomed() ? "(ZoomedScene):\n" : moving_camera() ? "(MovingCameraScene):\n" : !scene_base.empty() ? "(" + scene_base + "):\n" : "(Scene):\n");
    if (zoomed()) {  // the scene's own settings: ZoomedScene.__init__
        std::string args;
        for (auto& obj : objects) {
            if (obj.type != "ZoomedCameraFrame" && obj.type != "ZoomedDisplay") continue;
            auto* def = reg.mobject(obj.type);
            for (auto& d : def->params) {
                if (!obj.params.contains(d.name) || obj.params[d.name].is_null() || obj.params[d.name] == d.def) continue;
                if (args.find(d.name + "=") != std::string::npos) continue;
                if (d.name == "default_frame_stroke_width")
                    args += "zoomed_camera_config={\"default_frame_stroke_width\": " + py_value(d, obj.params[d.name]) + ", \"background_opacity\": 1}, ";
                else args += d.name + "=" + py_value(d, obj.params[d.name]) + ", ";
            }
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
    int zoom_plays_done = 0;  // activate_zooming(animate=True) is the zoom-in and the pop-out plays
    for (auto& st : steps) {
        for (auto& id : st.defines) if (auto* obj = object(id)) define(*obj);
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
                    if (!st.group_rate_func.empty()) inner += ", rate_func=rate_functions." + st.group_rate_func;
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
                    if (st.run_time > 0) o << ", run_time=" << num(st.run_time);
                    if (!st.rate_func.empty()) o << ", rate_func=rate_functions." << st.rate_func;
                    o << ")\n";
                    break;
                }
                o << "        self.play(" << inner;
                if (st.run_time > 0) o << ", run_time=" << num(st.run_time);
                o << ")\n";
                break;
            }
            case StepKind::Wait:
                o << "        self.wait(" << num(st.duration) << (st.frozen_frame >= 0 ? std::string(", frozen_frame=") + (st.frozen_frame ? "True" : "False") : std::string()) << ")\n";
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
                if (st.method == "move_camera" && st.run_time > 0) arg("run_time=" + num(st.run_time));
                if (st.method == "move_camera" && !st.rate_func.empty()) arg("rate_func=rate_functions." + st.rate_func);
                o << "        self." << (st.method.rfind("light_source.", 0) == 0 ? "camera." : "") << st.method << "(" << args << ")\n";
                break;
            }
            case StepKind::Call:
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
    return o.str();
}

}  // namespace mc
