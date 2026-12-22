#include "manim_api.h"

#include <filesystem>
#include <fstream>

#include "core/math.h"

namespace fs = std::filesystem;

namespace mc {

static std::string g_exe_dir;
void set_executable_dir(const std::string& d) { g_exe_dir = d; }

std::string find_data_file(const std::string& name) {
    std::vector<fs::path> roots = {fs::current_path() / "data", fs::current_path() / ".." / "data"};
    if (!g_exe_dir.empty()) {
        fs::path e(g_exe_dir);
        // (.. / Resources: the macOS application, ManimCpp.app/Contents/MacOS/manimcpp with data/, tools/, examples/ in Resources)
        roots.insert(roots.begin(), {e / "data", e / ".." / "Resources" / "data", e / ".." / "data", e / ".." / ".." / "data",
                                     e / ".." / "share" / "manimcpp"});
    }
    for (auto& r : roots)
        if (fs::exists(r / name)) return fs::weakly_canonical(r / name).string();
    // default location for writing
    return ((g_exe_dir.empty() ? fs::current_path() : fs::path(g_exe_dir)) / "data" / name).string();
}

ManimApi& manim_api() {
    static ManimApi api;
    return api;
}

const ApiParam* ApiClass::param(const std::string& n) const {
    for (auto& p : params) if (p.name == n) return &p;
    return nullptr;
}

std::string ApiClass::category() const {
    // manim.mobject.geometry.arc -> Geometry ; manim.animation.creation -> Creation
    std::vector<std::string> parts;
    size_t s = 0;
    while (true) {
        size_t e = module.find('.', s);
        parts.push_back(module.substr(s, e == std::string::npos ? std::string::npos : e - s));
        if (e == std::string::npos) break;
        s = e + 1;
    }
    std::string c;
    if (parts.size() >= 3 && (parts[1] == "mobject" || parts[1] == "animation")) c = parts[2];
    else if (parts.size() >= 2) c = parts[parts.size() - 1];
    if (c == "types" && parts.size() >= 4) c = parts[3];
    for (auto& ch : c) if (ch == '_') ch = ' ';
    if (!c.empty()) c[0] = (char)toupper((unsigned char)c[0]);
    return c.empty() ? "Other" : c;
}

static void parse_classes(const json& j, std::map<std::string, ApiClass>& out) {
    for (auto& [name, d] : j.items()) {
        ApiClass c;
        c.name = name;
        c.module = d.value("module", "");
        c.doc = d.value("doc", "");
        c.abstract = d.value("abstract", false);
        if (d.contains("bases")) c.bases = d["bases"].get<std::vector<std::string>>();
        for (auto& p : d["params"]) {
            ApiParam ap;
            ap.name = p.value("name", "");
            ap.kind = p.value("kind", "python");
            ap.annotation = p.value("annotation", "");
            ap.required = p.value("required", false);
            ap.variadic = p.value("variadic", false);
            ap.positional_only = p.value("positional_only", false);
            ap.has_default = p.contains("default_repr");
            ap.default_repr = p.value("default_repr", "");
            if (p.contains("default")) ap.default_value = p["default"];
            c.params.push_back(ap);
        }
        out[name] = c;
    }
}

bool ManimApi::load(const std::string& file) {
    std::ifstream f(file);
    if (!f) { error = "cannot open " + file; loaded = false; return false; }
    try {
        json j = json::parse(f);
        mobjects.clear(); animations.clear(); colors.clear(); rate_functions.clear();
        manim_version = j.value("manim_version", "?");
        parse_classes(j["mobjects"], mobjects);
        parse_classes(j["animations"], animations);
        rate_functions = j.value("rate_functions", std::vector<std::string>{});
        for (auto& [k, v] : j["colors"].items()) {
            colors[k] = v.get<std::string>();
            register_named_color(k, v.get<std::string>());
        }
        path = file;
        auto ch = fs::path(file).parent_path() / "manim_api_changes.json";
        changes = json();
        if (fs::exists(ch)) {
            std::ifstream cf(ch);
            try { changes = json::parse(cf); } catch (...) {}
        }
        loaded = true;
        error.clear();
        return true;
    } catch (std::exception& e) {
        error = e.what();
        loaded = false;
        return false;
    }
}

const ApiClass* ManimApi::find(const std::string& n) const {
    auto it = mobjects.find(n);
    if (it != mobjects.end()) return &it->second;
    it = animations.find(n);
    return it != animations.end() ? &it->second : nullptr;
}

}  // namespace mc
