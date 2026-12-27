#include "registry.h"
#include <cstdlib>
#include <cstring>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <fstream>
#include <cmath>
#include <iterator>
#include <complex>
#include <map>
#include <mutex>
#include <optional>
#include <unordered_map>
#include <regex>
#include <random>
#include <set>
#include <sstream>

#include "core/color_expr.h"
#include "core/expr.h"
#include "core/geometry.h"
#include "core/graphing.h"
#include "core/three_d.h"
#include "core/svg.h"
#include "core/tex.h"
#include "manim_api.h"
#include "project.h"
#include "py_syntax.h"
#include "py_run.h"

namespace mc {

json ParamReader::null_ = nullptr;

const char* pk_name(PK k) {
    switch (k) {
        case PK::Float: return "float"; case PK::Int: return "int"; case PK::Bool: return "bool";
        case PK::String: return "string"; case PK::Color: return "color"; case PK::Vec3: return "vec3";
        case PK::FloatList: return "float_list"; case PK::PointList: return "point_list";
        case PK::RateFunc: return "rate_func"; case PK::Mobject: return "mobject";
        case PK::MobjectList: return "mobject_list"; case PK::StringList: return "string_list";
        case PK::Enum: return "enum"; case PK::Python: return "python";
    }
    return "?";
}

PK pk_from_api_kind(const std::string& k) {
    static const std::map<std::string, PK> m = {
        {"float", PK::Float}, {"int", PK::Int}, {"bool", PK::Bool}, {"string", PK::String}, {"color", PK::Color},
        {"vec3", PK::Vec3}, {"float_list", PK::FloatList}, {"point_list", PK::PointList}, {"rate_func", PK::RateFunc},
        {"mobject", PK::Mobject}, {"mobject_list", PK::MobjectList}, {"string_list", PK::StringList}};
    auto it = m.find(k);
    return it == m.end() ? PK::Python : it->second;
}

// ------------------------------------------------------------------ ParamReader
static thread_local BuildCtx* t_live_ctx = nullptr;
// axes.c2p(u, v, w), line.n2p(x) inside a lambda (Surface(lambda u, v: axes.c2p(u, v, f(u, v))))
static bool live_external(const std::string& name, const std::vector<ExprValue>& args, ExprValue& out) {
    size_t dot = name.rfind('.');
    if (!t_live_ctx || dot == std::string::npos || args.empty()) return false;
    std::string method = name.substr(dot + 1);
    auto owner = t_live_ctx->lookup(name.substr(0, dot));
    if (!owner) return false;
    auto num = [&](size_t i) { return i < args.size() ? args[i].v.x : 0.0; };
    out = ExprValue();
    out.is_vec = true;
    if (method == "c2p" || method == "coords_to_point") {
        if (args.size() == 1 && args[0].is_vec) out.v = coords_to_point(*owner, args[0].v.x, args[0].v.y, args[0].v.z);
        else out.v = coords_to_point(*owner, num(0), args.size() > 1 ? num(1) : std::nan(""), args.size() > 2 ? num(2) : std::nan(""));
    } else if (method == "n2p" || method == "number_to_point") {
        if (owner->type_name == "ComplexPlane") out.v = coords_to_point(*owner, args[0].v.x, args[0].is_complex ? args[0].v.y : 0);  // z.real, z.imag
        else out.v = number_to_point(*owner, num(0));
    }
    else if (method == "p2c" || method == "point_to_coords") { if (!args[0].is_vec) return false; out.v = point_to_coords(*owner, args[0].v); }
    else return false;
    return true;
}
LiveScope::LiveScope(BuildCtx* ctx) : prev_(t_live_ctx) { t_live_ctx = ctx; set_expr_external(live_external); }
LiveScope::~LiveScope() { t_live_ctx = prev_; }

static bool is_live_item(const json& v) { return v.is_object() && v.contains("py") && v["py"].is_string(); }
bool is_live_value(const json& v) {
    if (is_live_item(v)) return true;
    if (v.is_array()) for (auto& x : v) if (is_live_item(x)) return true;
    return false;
}

static std::string live_values(const std::string& text, BuildCtx& ctx, const VMobject* self, const std::string& self_name);

static json live_item(const json& v, bool vector) {
    if (!is_live_item(v)) return v;
    std::string expr = v["py"].get<std::string>();
    if (!t_live_ctx) throw std::runtime_error(expr + " can only be evaluated in a scene");
    json out;
    if (!python_value(live_values(expr, *t_live_ctx, nullptr, ""), vector, out)) throw std::runtime_error("cannot evaluate " + expr);
    return out;
}

const json& ParamReader::raw(const std::string& n) const {
    if (v_.is_object()) {
        auto it = v_.find(n);
        if (it != v_.end() && !it->is_null()) {
            if (!is_live_value(*it)) return *it;
            auto cached = live_.find(n);
            if (cached != live_.end()) return cached->second;
            PK kind = PK::Float;
            bool or_complex = false;
            for (auto& d : defs_) if (d.name == n) { kind = d.kind; or_complex = d.or_complex; }
            json value;
            if (or_complex && kind == PK::Float && it->is_object() && t_live_ctx) {  // tracker.get_value() * 1j: a complex number is [re, im]
                try {
                    ExprValue z = Lambda("lambda: " + live_values((*it)["py"].get<std::string>(), *t_live_ctx, nullptr, "")).call({});
                    if (z.is_complex && !z.is_vec) return live_.emplace(n, json::array({z.v.x, z.v.y})).first->second;
                } catch (std::exception&) {}
            }
            if (kind == PK::FloatList && !it->is_array()) {  // np.linspace(...), 2 * np.abs(np.cos(PI * d / x)), ...
                std::string expr = (*it)["py"].get<std::string>(), why;
                std::vector<double> numbers;
                if (!array_value(t_live_ctx ? live_values(expr, *t_live_ctx, nullptr, "") : expr, numbers, &why))
                    throw std::runtime_error("cannot evaluate " + (expr.size() > 80 ? expr.substr(0, 80) + "..." : expr) + " (" + why + ")");
                value = numbers;
            } else if (it->is_array()) {
                value = json::array();
                for (auto& x : *it) {
                    if (kind == PK::PointList && is_live_item(x) && x["py"].get<std::string>().rfind("*", 0) == 0) {  // Polygon(*sq.get_vertices()): the points themselves
                        std::string expr = x["py"].get<std::string>().substr(1);
                        if (!t_live_ctx) throw std::runtime_error(expr + " can only be evaluated in a scene");
                        std::string text = live_values(expr, *t_live_ctx, nullptr, "");  // "[np.array([1, 1, 0]), np.array([-1, 1, 0])]"
                        size_t lo = text.find_first_not_of(" ["), hi = text.find_last_not_of(" ]");
                        if (text.empty() || text[text.find_first_not_of(' ')] != '[' || lo == std::string::npos) throw std::runtime_error("cannot evaluate *" + expr);
                        std::string cur;
                        int depth = 0;
                        auto flush = [&]() {
                            json q;
                            if (cur.find_first_not_of(' ') != std::string::npos) {
                                if (!python_value(cur, true, q)) throw std::runtime_error("cannot evaluate *" + expr);
                                value.push_back(q);
                            }
                            cur.clear();
                        };
                        for (size_t k = lo; k <= hi; ++k) {
                            char c = text[k];
                            if (c == '(' || c == '[') ++depth;
                            else if (c == ')' || c == ']') --depth;
                            if (c == ',' && depth == 0) flush(); else cur += c;
                        }
                        flush();
                    } else value.push_back(live_item(x, kind == PK::PointList));
                }
            } else if (kind == PK::String) {  // f"{ax.slope_of_tangent(1.5, g):.4f}": the text with the numbers of the scene filled in
                std::string expr = (*it)["py"].get<std::string>(), text;
                if (!t_live_ctx) throw std::runtime_error(expr + " can only be evaluated in a scene");
                if (!python_string(live_values(expr, *t_live_ctx, nullptr, ""), text)) throw std::runtime_error("cannot evaluate " + expr);
                value = text;
            } else if (kind == PK::Color) {  // other.get_color(): the colour it has when this is built
                std::string expr = (*it)["py"].get<std::string>(), text = t_live_ctx ? live_values(expr, *t_live_ctx, nullptr, "") : expr;
                size_t a = text.find_first_not_of(" \"'"), b = text.find_last_not_of(" \"'");
                if (a != std::string::npos && text.find_first_of("(+*/~") != std::string::npos) {  // average_color(a.get_color(), b.get_color()), a.get_color().darker()
                    ColorHooks hooks;
                    hooks.name = [](const std::string& name, Color& out) { return lookup_named_color(name, out); };
                    ColorValue cv = as_manim_color(color_expr(text, hooks));
                    if (cv.kind != ColorValue::Col) throw std::runtime_error("cannot evaluate the colour " + expr);
                    value = cv.color().to_hex_nearest();
                    return live_.emplace(n, std::move(value)).first->second;
                }
                if (a == std::string::npos) throw std::runtime_error("cannot evaluate the colour " + expr);
                value = text.substr(a, b - a + 1);
            } else value = live_item(*it, kind == PK::Vec3 || kind == PK::Mobject || kind == PK::PointList);
            return live_.emplace(n, std::move(value)).first->second;
        }
    }
    for (auto& d : defs_) if (d.name == n) return d.def;
    return null_;
}
bool ParamReader::is_set(const std::string& n) const { return !raw(n).is_null(); }
double ParamReader::f(const std::string& n, double fb) const { auto& r = raw(n); return r.is_number() ? r.get<double>() : fb; }
std::pair<double, double> ParamReader::pair(const std::string& n, double fb) const {
    auto& r = raw(n);
    if (r.is_array() && r.size() >= 2 && r[0].is_number() && r[1].is_number()) return {r[0].get<double>(), r[1].get<double>()};
    double x = f(n, fb);
    return {x, x};
}
int ParamReader::i(const std::string& n, int fb) const { auto& r = raw(n); return r.is_number() ? (int)std::lround(r.get<double>()) : fb; }
bool ParamReader::b(const std::string& n, bool fb) const { auto& r = raw(n); return r.is_boolean() ? r.get<bool>() : fb; }
std::string ParamReader::s(const std::string& n, const std::string& fb) const { auto& r = raw(n); return r.is_string() ? r.get<std::string>() : fb; }
Color ParamReader::color(const std::string& n, const Color& fb) const {
    auto& r = raw(n);
    if (r.is_array() && !r.empty() && r[0].is_string()) return parse_color(r[0].get<std::string>());  // a colour list: its first colour
    return r.is_string() ? parse_color(r.get<std::string>()) : fb;
}
std::vector<Color> ParamReader::colors(const std::string& n) const {
    std::vector<Color> out;
    auto& r = raw(n);
    if (r.is_string()) out.push_back(parse_color(r.get<std::string>()));
    else if (r.is_array()) for (auto& x : r) if (x.is_string()) out.push_back(parse_color(x.get<std::string>()));
    return out;
}
Vec3 ParamReader::vec(const std::string& n, const Vec3& fb) const {
    auto& r = raw(n);
    if (!r.is_array() || r.size() < 2) return fb;
    return {r[0].get<double>(), r[1].get<double>(), r.size() > 2 ? r[2].get<double>() : 0.0};
}
std::vector<double> ParamReader::floats(const std::string& n) const {
    std::vector<double> out;
    auto& r = raw(n);
    if (r.is_array()) for (auto& x : r) if (x.is_number()) out.push_back(x.get<double>());
    return out;
}
std::vector<Vec3> ParamReader::points(const std::string& n) const {
    std::vector<Vec3> out;
    auto& r = raw(n);
    if (r.is_array())
        for (auto& p : r)
            if (p.is_array() && p.size() >= 2) out.push_back({p[0].get<double>(), p[1].get<double>(), p.size() > 2 ? p[2].get<double>() : 0.0});
    return out;
}
std::vector<std::string> ParamReader::strings(const std::string& n) const {
    std::vector<std::string> out;
    auto& r = raw(n);
    if (r.is_array()) for (auto& x : r) if (x.is_string()) out.push_back(x.get<std::string>());
    if (r.is_string()) out.push_back(r.get<std::string>());
    return out;
}

const ParamDef* MobjectDef::param(const std::string& n) const {
    for (auto& p : params) if (p.name == n) return &p;
    return nullptr;
}
const ParamDef* AnimationDef::param(const std::string& n) const {
    for (auto& p : params) if (p.name == n) return &p;
    return nullptr;
}

// ------------------------------------------------------------------ param helpers
// ImageMobject.set_resampling_algorithm (image_mobject.py:106): PIL's Resampling NEAREST 0, LANCZOS 1, BILINEAR 2, BICUBIC 3, BOX 4, HAMMING 5.
// The value of a script: a number, RESAMPLING_ALGORITHMS["nearest"], or PIL's own name (Resampling.NEAREST)
static int resampling_value(const json& r) {
    static const std::map<std::string, int> names = {{"nearest", 0}, {"none", 0}, {"lanczos", 1}, {"antialias", 1}, {"linear", 2}, {"bilinear", 2},
                                                     {"cubic", 3}, {"bicubic", 3}, {"box", 4}, {"hamming", 5}};
    int value = -1;
    if (r.is_number()) value = (int)r.get<double>();
    else if (r.is_string()) {
        std::string text = r.get<std::string>();
        size_t a = text.find_first_of("'\""), b = a == std::string::npos ? a : text.find_first_of("'\"", a + 1);
        if (a != std::string::npos && b != std::string::npos && text.find("RESAMPLING_ALGORITHMS") != std::string::npos) {
            auto it = names.find(text.substr(a + 1, b - a - 1));
            if (it != names.end()) value = it->second;
        } else if (!text.empty() && std::all_of(text.begin(), text.end(), [](char ch) { return std::isdigit((unsigned char)ch); })) value = std::stoi(text);
        else {
            std::string last = text.substr(text.rfind('.') == std::string::npos ? 0 : text.rfind('.') + 1);
            std::transform(last.begin(), last.end(), last.begin(), [](unsigned char ch) { return (char)std::tolower(ch); });
            auto it = names.find(last);
            if (it != names.end()) value = it->second;
        }
    }
    if (value < 0 || value > 5) throw std::runtime_error("resampling_algorithm has to be an int, one of: the values of RESAMPLING_ALGORITHMS");
    return value;
}

static ParamDef P(const std::string& n, PK k, json def, const std::string& help = "") {
    ParamDef p;
    p.name = n; p.kind = k; p.def = std::move(def); p.help = help;
    return p;
}
static ParamDef Pf(const std::string& n, json def, double lo = 0, double hi = 0, const std::string& help = "") {
    auto p = P(n, PK::Float, std::move(def), help); p.vmin = lo; p.vmax = hi; return p;
}
static ParamDef Pi(const std::string& n, json def, double lo = 0, double hi = 0) {
    auto p = P(n, PK::Int, def); p.vmin = lo; p.vmax = hi; return p;
}
static ParamDef Pa(const std::string& n, json def, const std::string& help = "") {
    auto p = P(n, PK::Float, std::move(def), help); p.angle = true; p.vmin = -TAU; p.vmax = TAU; return p;
}
static ParamDef Pv(const std::string& n, json def, const std::string& help = "") { return P(n, PK::Vec3, std::move(def), help); }
static ParamDef Pm(const std::string& n, bool positional = true) {
    auto p = P(n, PK::Mobject, nullptr); p.positional = positional; p.required = true; return p;
}
static ParamDef Pe(const std::string& n, const std::string& def, std::vector<std::string> opts) {
    auto p = P(n, PK::Enum, def); p.options = std::move(opts); return p;
}
// positional argument (exported without its name, in this order)
static ParamDef pos(ParamDef p) { p.positional = true; return p; }
// a mobject or a point, like Manim's `mobject_or_point`
static ParamDef Pmp(const std::string& n) { auto p = Pm(n); p.or_point = true; return p; }
static json V(const Vec3& v) { return json::array({v.x, v.y, v.z}); }

// Value of an or_point parameter: the point itself, or the centre of the object it names.
static bool point_of(const ParamReader& p, BuildCtx& c, const std::string& n, Vec3& out) {
    auto& r = p.raw(n);
    if (r.is_array()) { out = p.vec(n); return true; }
    if (!r.is_string()) return false;
    auto m = c.lookup(r.get<std::string>());
    if (m) out = m->get_center();
    return m != nullptr;
}

const std::vector<std::string>& common_mobject_param_names() {
    static std::vector<std::string> n = {"color", "fill_color", "fill_opacity", "stroke_color", "stroke_width",
                                         "stroke_opacity", "scale", "rotation", "position", "z_index", "extra_kwargs"};
    return n;
}
const std::vector<std::string>& common_animation_param_names() {
    static std::vector<std::string> n = {"run_time", "rate_func", "lag_ratio", "suspend_mobject_updating", "extra_kwargs"};
    return n;
}

static std::vector<ParamDef> common_style_params() {
    return {P("color", PK::Color, nullptr, "Sets fill and stroke colour"),
            P("fill_color", PK::Color, nullptr),
            Pf("fill_opacity", nullptr, 0, 1),
            P("stroke_color", PK::Color, nullptr),
            Pf("stroke_width", nullptr, 0, 20),
            Pf("stroke_opacity", nullptr, 0, 1)};
}
static std::vector<ParamDef> common_post_params() {
    auto sc = Pf("scale", 1.0, 0.05, 5, "mobject.scale(factor)"); sc.post = true;
    auto ro = Pa("rotation", 0.0, "mobject.rotate(angle)"); ro.post = true;
    auto po = Pv("position", nullptr, "mobject.move_to(point)"); po.post = true;
    auto z = Pf("z_index", 0.0, -10, 10, "mobject.set_z_index(z)"); z.post = true;
    auto ek = P("extra_kwargs", PK::Python, "", "Extra Python keyword arguments, e.g. sheen_factor=0.5");
    return {sc, ro, po, z, ek};
}
static std::vector<ParamDef> common_anim_params() {
    return {Pf("run_time", nullptr, 0.05, 10), P("rate_func", PK::RateFunc, nullptr), Pf("lag_ratio", nullptr, 0, 1),
            P("suspend_mobject_updating", PK::Bool, nullptr, "Suspend the updaters of the mobject while the animation plays (Manim: true; false for UpdateFromFunc, ChangingDecimal, PhaseFlow, MoveAlongPath...)"),
            P("remover", PK::Bool, nullptr, "Remove the mobject from the scene when the animation is over (Manim's remover)"),
            P("introducer", PK::Bool, nullptr, "Add the mobject to the scene when the animation begins (Manim's introducer)"),
            P("reverse_rate_function", PK::Bool, nullptr, "Play the rate function backwards (Manim's reverse_rate_function)"),
            P("extra_kwargs", PK::Python, "", "Extra Python keyword arguments")};
}

static std::vector<std::string> top_level_split(const std::string& s);
static bool number_value(const std::string& text, double& out);
static std::vector<Color> colors_in(const std::string& s);

// VMobject.set_fill / set_stroke on one node (the caller walks the family): a colour list makes a gradient (generate_rgbas_array)
static void set_fill_node(VMobject& m, const std::vector<Color>& cols, bool has_opacity, double opacity, const std::vector<double>* opacities = nullptr) {
    std::vector<double> ops = opacities && !opacities->empty() ? *opacities : has_opacity ? std::vector<double>{opacity} : std::vector<double>{};
    m.update_fill_rgbas(cols, ops);
}
static void set_stroke_node(VMobject& m, const std::vector<Color>& cols, bool has_width, double width, bool has_opacity, double opacity, bool background,
                            const std::vector<double>* opacities = nullptr) {
    std::vector<double> ops = opacities && !opacities->empty() ? *opacities : has_opacity ? std::vector<double>{opacity} : std::vector<double>{};
    m.update_stroke_rgbas(cols, ops, background);
    if (has_width) (background ? m.background_stroke_width : m.stroke_width) = width;
}
static double eval_number_text(const std::string& s);
static int joint_type_of(const std::string& text) {  // LineJointType.ROUND, "ROUND"
    std::string t = text.substr(text.rfind('.') == std::string::npos ? 0 : text.rfind('.') + 1);
    t.erase(std::remove_if(t.begin(), t.end(), [](char c) { return c == '"' || c == '\'' || c == ' '; }), t.end());
    for (auto& c : t) c = (char)std::toupper((unsigned char)c);
    if (size_t open = t.find('('); open != std::string::npos) return std::clamp((int)eval_number_text(t.substr(open)), 0, 3);  // LineJointType(1)
    return t == "ROUND" ? 1 : t == "BEVEL" ? 2 : t == "MITER" ? 3 : 0;
}
static int cap_style_of(const std::string& text) {  // CapStyleType.ROUND
    std::string t = text.substr(text.rfind('.') == std::string::npos ? 0 : text.rfind('.') + 1);
    t.erase(std::remove_if(t.begin(), t.end(), [](char c) { return c == '"' || c == '\'' || c == ' '; }), t.end());
    for (auto& c : t) c = (char)std::toupper((unsigned char)c);
    if (size_t open = t.find('('); open != std::string::npos) return std::clamp((int)eval_number_text(t.substr(open)), 0, 3);  // CapStyleType(1)
    return t == "ROUND" ? 1 : t == "BUTT" ? 2 : t == "SQUARE" ? 3 : 0;
}
// VMobject.__init__ keywords that the engine models but that are no parameters of their own (they arrive in extra_kwargs):
// sheen_factor, sheen_direction, background_stroke_color / width / opacity, joint_type, cap_style
static void apply_vmobject_kwargs(VMobject& m, const ParamReader& p, bool family) {
    std::string text = p.s("extra_kwargs");
    if (text.empty()) return;
    std::vector<VMobject*> nodes = family ? m.family() : std::vector<VMobject*>{&m};
    for (auto& item : top_level_split(text)) {
        size_t eq = item.find('=');
        if (eq == std::string::npos) continue;
        std::string name = item.substr(0, eq), val = item.substr(eq + 1);
        for (std::string* t : {&name, &val}) { t->erase(0, t->find_first_not_of(" \t\n")); t->erase(t->find_last_not_of(" \t\n") + 1); }
        double v = 0;
        try {
            if (name == "sheen_factor" && number_value(val, v)) { for (auto* x : nodes) x->sheen_factor = v; }
            else if (name == "sheen_direction") { Vec3 d = Lambda("lambda t: " + val).point(0); for (auto* x : nodes) x->sheen_direction = d; }
            else if (name == "background_stroke_color") { auto c = colors_in(val); if (!c.empty()) for (auto* x : nodes) { x->background_stroke_color = c[0]; x->background_stroke_gradient = c.size() > 1 ? c : std::vector<Color>{}; } }
            else if (name == "background_stroke_width" && number_value(val, v)) { for (auto* x : nodes) x->background_stroke_width = v; }
            else if (name == "background_stroke_opacity" && number_value(val, v)) { for (auto* x : nodes) x->background_stroke_opacity = v; }
            else if (name == "joint_type") { int j = joint_type_of(val); for (auto* x : nodes) x->joint_type = j; }
            else if (name == "cap_style") { int c = cap_style_of(val); for (auto* x : nodes) x->cap_style = c; }
            else if (name == "shade_in_3d") m.shade_in_3d = val == "True";  // (the mobject itself, as the attribute in Manim)
            // VMobject.apply_function reads these two (vectorized_mobject.py:1218)
            else if (name == "make_smooth_after_applying_functions") { if (val == "True") m.attrs[name] = 1; else m.attrs.erase(name); }
            else if (name == "pre_function_handle_to_anchor_scale_factor" && number_value(val, v) && v != 0) m.attrs[name] = v;
        } catch (std::exception&) {}
    }
    // (init_colors runs with the sheen factor set: the background stroke gets its lighter second row there too)
    for (auto* x : nodes)
        if (x->sheen_factor != 0 && x->background_stroke_gradient.empty()) set_stroke_node(*x, {x->background_stroke_color}, false, 0, false, 0, true);
    // and it ends with set_sheen: color=[RED, BLUE, GREEN] is three rows of RED, the last of them lighter. (fill_color= and stroke_color=
    // are set once more after that, so their lists stay.)
    const size_t listed = p.raw("color").is_array() ? p.raw("color").size() : 0;
    if (listed >= 2) for (auto* x : nodes) {
        if (x->sheen_factor == 0) continue;
        if (!p.is_set("stroke_color")) { x->stroke_gradient.assign(listed, x->stroke_color); x->update_stroke_rgbas({x->stroke_color}, {}); }
        if (!p.is_set("fill_color")) { x->fill_gradient.assign(listed, x->fill_color); x->update_fill_rgbas({x->fill_color}, {}); }
    }
}

static void apply_common(VMobject& m, const ParamReader& p, bool family = true, bool own_stroke_width = false, bool no_color = false,
                         bool own_rotation = false, bool no_fill_stroke = false, bool own_kwargs = false) {
    if (!no_color && p.is_set("color")) { if (family) m.set_color(p.color("color")); else m.fill_color = m.stroke_color = p.color("color"); }
    std::vector<VMobject*> nodes = family ? m.family() : std::vector<VMobject*>{&m};
    // The style keywords of an arrow are those of its shaft: the tips are made afterwards with fill and stroke colour
    // get_color() of the shaft (the stroke colour while no fill is visible), and nothing else reaches them
    bool tipped = family && std::any_of(m.submobjects.begin(), m.submobjects.end(), [](const MobPtr& c) { return is_arrow_tip(*c); });
    std::set<const VMobject*> grid_lines;  // Rectangle.grid_lines are Line(.., color=color): of the style keywords only `color` reaches them
    for (auto& c : m.submobjects) if (c->attrs.count("is_grid_lines")) for (auto* x : c->family()) grid_lines.insert(x);
    for (auto* x : nodes) {
        if (tipped && x != &m && is_arrow_tip(*x)) continue;
        if (grid_lines.count(x)) continue;
        if (no_fill_stroke) {  // get_area: Polygon(**kwargs).set_opacity(opacity).set_color(color) overwrites colours and opacities
            if (!own_stroke_width && p.is_set("stroke_width")) x->stroke_width = p.f("stroke_width");
            continue;
        }
        if (x->attrs.count("text_space")) continue;  // Text._gen_chars makes the invisible dots of the blanks after the keywords were applied
        if (p.is_set("fill_color")) { x->fill_gradient.clear(); set_fill_node(*x, p.colors("fill_color"), false, 0); }  // a list is a gradient
        if (p.is_set("stroke_color")) { x->stroke_gradient.clear(); set_stroke_node(*x, p.colors("stroke_color"), false, 0, false, 0, false); }
        if (p.is_set("fill_opacity") && x->type_name != "MathTexPart") x->fill_opacity = p.f("fill_opacity");  // (a part is a plain VGroup made without keywords)
        // Manim passes stroke_width to the constructor before the tip is added: filled tips keep stroke 0
        if (!own_stroke_width && p.is_set("stroke_width") && (x == &m || !is_arrow_tip(*x))) x->stroke_width = p.f("stroke_width");
        if (p.is_set("stroke_opacity")) x->stroke_opacity = p.f("stroke_opacity");
    }
    if (tipped && !p.is_set("tip_style") && (p.is_set("color") || p.is_set("fill_color") || p.is_set("stroke_color") || p.is_set("fill_opacity"))) {
        const Color& tip_color = m.fill_opacity != 0 ? m.fill_color : m.stroke_color;  // Mobject.get_color()
        for (auto& c : m.submobjects)
            if (is_arrow_tip(*c)) { c->fill_gradient.clear(); c->stroke_gradient.clear(); c->fill_color = c->stroke_color = tip_color; }
    }
    if (m.attrs.count("nl_unit") && (p.is_set("fill_color") || p.is_set("fill_opacity")))
        number_line_match_fill(m);
    apply_vmobject_kwargs(m, p, family && !own_kwargs && m.type_name != "SVGMobject");  // (VMobject.__init__ of the SVGMobject runs before its shapes exist)
    double s = p.f("scale", 1.0);
    if (s != 1.0) { if (m.attrs.count("arrow")) arrow_scale(m, s); else m.scale(s); }  // (obj.scale(k): Arrow.scale keeps the tips)
    double r = own_rotation ? 0.0 : p.f("rotation", 0.0);  // (NumberLine's rotation= is applied by its constructor)
    if (r != 0.0) m.rotate(r);
    if (p.is_set("position")) m.move_to(p.vec("position"));
    // the z_index parameter stands for set_z_index(): the whole family (Manim's family=True)
    double z = p.f("z_index", 0);
    if (z != 0) { for (auto* x : m.family()) x->z_index = z; }
    else m.z_index = 0;
    // z_index= as a keyword of the constructor (kept in extra_kwargs): Mobject.__init__ sets self.z_index only
    if (z == 0 && p.s("extra_kwargs").find("z_index") != std::string::npos)
        for (auto& item : top_level_split(p.s("extra_kwargs"))) {
            size_t eq = item.find('=');
            double own = 0;
            if (eq == std::string::npos) continue;
            std::string name = item.substr(0, eq), val = item.substr(eq + 1);
            for (std::string* t : {&name, &val}) { t->erase(0, t->find_first_not_of(" \t\n")); t->erase(t->find_last_not_of(" \t\n") + 1); }
            if (name == "z_index" && number_value(val, own)) {
                m.z_index = own;
                // DashedLine(z_index=-1): the dashes are cut from the line after Line.__init__, so they carry its z_index
                if (m.type_name == "DashedLine") for (auto& d : m.submobjects) if (!is_arrow_tip(*d)) d->z_index = own;
            }
        }
}

// Brace.put_at_tip(mob, use_next_to, buff): next to the tip (round(direction), buff 0.25), or centred on it and moved out by half its width
static void brace_put_at_tip(const VMobject& brace, VMobject& mob, bool use_next_to, double buff) {
    if (!brace.attrs.count("tip_index") || (size_t)brace.attrs.at("tip_index") >= brace.points.size())
        throw std::runtime_error("put_at_tip is a method of Brace");
    Vec3 tip = brace.points[(size_t)brace.attrs.at("tip_index")], dir = (tip - brace.get_center()).normalized();
    if (use_next_to) {
        Vec3 r{std::nearbyint(dir.x), std::nearbyint(dir.y), std::nearbyint(dir.z)};
        mob.shift(tip - mob.get_critical_point(-r) + r * buff);
    } else {
        mob.move_to(tip);
        mob.shift(dir * (mob.width() / 2.0 + buff));
    }
}

static MobPtr redrawn(const std::string& lambda, BuildCtx& ctx);  // always_redraw
static void color_rows(VMobject& t, const std::vector<Color>& cols) {  // set_color([RED, BLUE]): a gradient on every part
    for (auto* m : t.family()) { set_fill_node(*m, cols, false, 0); set_stroke_node(*m, cols, false, 0, false, 0, false); }
}
static std::string trimmed(const std::string& t);
static std::vector<std::string> top_level_split(const std::string& s);
static void fill_by_value(VMobject& t, const VMobject& axes, int axis, const std::string& text);  // surface.set_fill_by_value
static void plot_colorscale(VMobject& g, const VMobject& cs, const Lambda& f, const std::vector<double>& x_range, const std::string& text, int axis);
static std::string num_text(double v);
static std::string python_float_text(double v);
static std::string substitute_name(const std::string& text, const std::string& name, const std::string& value);
static MobPtr built_from_expression(const std::string& expr, BuildCtx& ctx);  // Line(ORIGIN, d.get_center()), VGroup(...)

// ---- Transform's path_arc / path_arc_axis / path_func / path_arc_centers (transform.py:135-198, utils/paths.py)
static std::vector<ParamDef> path_params(bool with_arc = true) {
    std::vector<ParamDef> v;
    if (with_arc) { v.push_back(Pa("path_arc", 0.0)); v.push_back(Pv("path_arc_axis", V(OUT))); }
    v.push_back(P("path_func", PK::Python, "", "a path function: utils.paths.clockwise_path(), spiral_path(PI), path_along_arc(PI / 2)..."));
    v.push_back(P("path_arc_centers", PK::Python, "", "the centre of the circles the points move on (a point): path_along_circles(path_arc, centre)"));
    return v;
}
static std::vector<ParamDef> with_path(std::vector<ParamDef> ps, bool with_arc = true) {
    for (auto& d : path_params(with_arc)) {
        bool have = false;
        for (auto& e : ps) have |= e.name == d.name;
        if (!have) ps.push_back(d);
    }
    return ps;
}
static double path_number(const std::string& text) {
    static const std::string what = "path_func: ";
    try { return Lambda("lambda t: " + text).number(0); } catch (std::exception& e) { throw std::runtime_error(what + "cannot read " + text + " (" + e.what() + ")"); }
}
static Vec3 path_point(const std::string& text) {
    try { return Lambda("lambda t: " + text).point(0); } catch (std::exception& e) { throw std::runtime_error("path_arc_centers: cannot read " + text + " (" + e.what() + ")"); }
}
// "utils.paths.clockwise_path()" -> the function (nullptr = straight path); false when the text is not one of Manim's path functions
static bool path_func_of(std::string text, std::function<Vec3(const Vec3&, const Vec3&, double)>& out) {
    if (trimmed(text).rfind("lambda", 0) == 0) {  // a path function of the script: (start_points, end_points, alpha) -> points
        auto f = std::make_shared<Lambda>(trimmed(text));
        if (f->arity() != 3) return false;
        out = [f](const Vec3& s, const Vec3& e, double t) {
            ExprValue a, b, at;
            a.v = s; b.v = e; a.is_vec = b.is_vec = true; at.v.x = t;
            ExprValue r = f->call({a, b, at});
            return r.is_vec ? r.v : Vec3{r.v.x, r.v.x, r.v.x};
        };
        return true;
    }
    text.erase(std::remove_if(text.begin(), text.end(), [](char c) { return c == ' ' || c == '\t' || c == '\n'; }), text.end());
    for (const char* prefix : {"manim.utils.paths.", "utils.paths.", "paths."})
        if (text.rfind(prefix, 0) == 0) { text.erase(0, std::strlen(prefix)); break; }
    size_t open = text.find('(');
    if (open == std::string::npos || text.back() != ')') return false;
    std::string name = text.substr(0, open);
    auto args = top_level_split(text.substr(open + 1, text.size() - open - 2));
    auto arg = [&](size_t i, const char* key) -> std::string {
        std::string kw = std::string(key) + "=";
        for (auto& a : args) if (a.rfind(kw, 0) == 0) return a.substr(kw.size());
        size_t n = 0;
        for (auto& a : args) { if (a.find('=') == std::string::npos || a.find("==") != std::string::npos) { if (n++ == i) return a; } }
        return "";
    };
    if (name == "straight_path") { out = nullptr; return true; }
    if (name == "clockwise_path") { out = path_along_arc(-PI); return true; }
    if (name == "counterclockwise_path") { out = path_along_arc(PI); return true; }
    if (name == "path_along_arc" || name == "spiral_path") {
        std::string a = arg(0, name == "spiral_path" ? "angle" : "arc_angle"), ax = arg(1, "axis");
        Vec3 axis = ax.empty() ? OUT : path_point(ax);
        double angle = path_number(a);
        out = name == "spiral_path" ? spiral_path(angle, axis) : path_along_arc(angle, axis);
        return true;
    }
    if (name == "path_along_circles") {
        std::string a = arg(0, "arc_angle"), c = arg(1, "circles_centers"), ax = arg(2, "axis");
        Vec3 axis = ax.empty() ? OUT : path_point(ax);
        out = path_along_circles(path_number(a), path_point(c), axis);
        return true;
    }
    return false;
}
static void apply_path_params(Animation& a, const ParamReader& p, BuildCtx* = nullptr) {
    bool any = p.is_set("path_arc") || p.is_set("path_arc_axis") || p.is_set("path_func") || p.is_set("path_arc_centers");
    if (!any) return;
    auto* t = dynamic_cast<Transform*>(&a);
    auto* f = dynamic_cast<FadeTransform*>(&a);
    if (!t && !f) return;
    double arc = p.is_set("path_arc") ? p.f("path_arc") : (t ? t->path_arc : f->path_arc);
    Vec3 axis = p.is_set("path_arc_axis") ? p.vec("path_arc_axis", OUT) : (t ? t->path_arc_axis : f->path_arc_axis);
    bool has_fn = false, has_center = false;
    Vec3 center;
    std::function<Vec3(const Vec3&, const Vec3&, double)> fn;
    std::string text = p.s("path_func"), centers = p.s("path_arc_centers");
    if (!text.empty() && text != "None") {
        if (!path_func_of(text, fn)) throw std::runtime_error("path_func " + text + " is not one of Manim's path functions (straight_path, path_along_arc, clockwise_path, counterclockwise_path, spiral_path, path_along_circles)");
        has_fn = true;
    }
    if (!centers.empty()) {
        std::string c = centers;
        c.erase(0, c.find_first_not_of(" \t"));
        while (!c.empty() && (c.back() == ' ' || c.back() == '\t')) c.pop_back();
        for (const std::string open : {"np.array([[", "[["}) {  // one centre in a list of its own
            if (c.rfind(open, 0) != 0) continue;
            size_t close = c.find(']');
            std::string rest = close == std::string::npos ? "" : c.substr(close + 1);
            rest.erase(std::remove(rest.begin(), rest.end(), ' '), rest.end());
            if (rest == (open[0] == 'n' ? "])" : "]")) c = centers = c.substr(open.size() - 1, close - open.size() + 2);
            break;
        }
        if (c.rfind("[[", 0) == 0 || c.rfind("np.array([[", 0) == 0) {
            std::vector<std::function<Vec3(const Vec3&, const Vec3&, double)>> paths;  // one centre for each point of a member
            size_t open = c.find("[["), close = c.rfind(']');
            for (auto& row : top_level_split(c.substr(open + 1, close - open - 1))) if (!trimmed(row).empty()) paths.push_back(path_along_circles(arc, path_point(row), axis));
            if (!has_fn && !paths.empty() && !(t && t->on_finish)) {
                has_fn = true;
                fn = [paths](const Vec3& s, const Vec3& e, double at) { return paths[std::min(path_point_index(), paths.size() - 1)](s, e, at); };
            }
        } else { center = path_point(centers); has_center = true; }
    }
    if (t) {
        t->path_arc = arc; t->path_arc_axis = axis;
        if (has_fn) { t->has_path_func = true; t->path_func = fn; }
        // (.animate sets the attribute after Transform.__init__ made the path: path_arc_centers does nothing there)
        t->has_arc_center = has_center && !t->on_finish; t->path_arc_center = center;
    } else {
        f->path_arc = arc; f->path_arc_axis = axis;
        if (has_fn) { f->has_path_func = true; f->path_func = fn; }
        f->has_arc_center = has_center; f->path_arc_center = center;
    }
}

static void apply_anim_common(Animation& a, const ParamReader& p) {
    // Animation.__init__ keywords that are not about timing (the same for every animation, even a group)
    if (p.is_set("remover")) a.remover = p.b("remover");
    if (p.is_set("introducer")) a.introducer = p.b("introducer");
    if (p.is_set("reverse_rate_function")) a.reverse_rate = p.b("reverse_rate_function");
    if (a.own_timing) return;
    if (p.is_set("run_time")) a.run_time = p.f("run_time");
    if (p.is_set("rate_func")) a.rate_func = rate_func_by_name(p.s("rate_func"));
    if (p.is_set("lag_ratio")) a.lag_ratio = p.f("lag_ratio");
    if (p.is_set("suspend_mobject_updating")) a.suspend_mobject_updating = p.b("suspend_mobject_updating");
}

// ---- StreamLines.start_animation / end_animation / create (vector_field.py:913-1143)
// Manim keeps a ShowPassingFlash per line (line.anim), began at start_animation; here the line keeps its full outline as a hidden
// part and its flow clock in attrs ("time", "run_time", "duration"), so the state travels with the mobject (stateless evaluation).
static void stream_flash(VMobject& line, double alpha, double time_width, const RateFunc& rate) {
    auto it = line.hidden_parts.find("stream_full");
    if (it == line.hidden_parts.end() || !it->second) return;
    double a = rate(std::clamp(alpha, 0.0, 1.0));  // ShowPassingFlash._get_bounds
    double upper = a * (1 + time_width), lower = upper - time_width;
    line.pointwise_become_partial(*it->second, std::max(lower, 0.0), std::min(upper, 1.0));
}
static std::vector<MobPtr> stream_line_list(const VMobject& g) {
    std::vector<MobPtr> out;
    for (auto& m : g.submobjects) if (m && m->type_name == "StreamLine") out.push_back(m);
    return out;
}
// UpdateFromAlphaFunc as end_animation uses it: the function gets the eased alpha and, here, also the raw one (stateless frames)
class StreamAlphaAnimation : public Animation {
public:
    std::function<void(VMobject&, double eased, double raw)> fn;
    StreamAlphaAnimation(MobPtr m, double rt, std::function<void(VMobject&, double, double)> f) : Animation(std::move(m)), fn(std::move(f)) { run_time = rt; }
    void begin() override { starting = mobject->copy(); interpolate(0); }
    void interpolate(double alpha) override { alpha = std::clamp(alpha, 0.0, 1.0); fn(*mobject, rate_func(alpha), alpha); }
};

// {"x": RED, r"\pi": "#00ff00"} -> pairs. Anything that is not a string key with a colour value is skipped.
static TexColorMap color_map_of(const std::string& s) {
    TexColorMap out;
    size_t i = 0;
    while ((i = s.find_first_of("\"'", i)) != std::string::npos) {
        char q = s[i];
        std::string key;
        for (++i; i < s.size() && s[i] != q; ++i) {
            if (s[i] == '\\' && i + 1 < s.size() && s[i + 1] == '\\') ++i;
            key += s[i];
        }
        size_t colon = s.find(':', i);
        if (colon == std::string::npos) break;
        size_t end = s.find_first_of(",}", colon);
        if (end == std::string::npos) end = s.size();
        std::string val = s.substr(colon + 1, end - colon - 1);
        val.erase(0, val.find_first_not_of(" \t\"'"));
        val.erase(val.find_last_not_of(" \t\"'") + 1);
        try { out.push_back({key, parse_color(val)}); } catch (std::exception&) {}
        i = end;
    }
    return out;
}


// ---- NumPy values as matrix / table entries ------------------------------------------------------------------------
// Python's repr of a float (shortest text that reads back the same); `as_float` keeps "2.0" where Python has a float.
static std::string py_number_repr(double v, bool as_float) {
    if (std::isnan(v)) return "nan";
    if (std::isinf(v)) return v < 0 ? "-inf" : "inf";
    char buf[40];
    for (int prec = 1; prec <= 17; ++prec) {
        std::snprintf(buf, sizeof buf, "%.*g", prec, v);
        if (std::strtod(buf, nullptr) == v) break;
    }
    std::string r = buf;
    if (r.find_first_of(".eEn") == std::string::npos && as_float) r += ".0";
    return r;
}
// A guess whether a NumPy / number expression gives floats: a decimal literal, a division, or a function that returns floats.
static bool looks_float(const std::string& e) {
    static const std::regex re(R"(\d\.\d|\d\.(?!\w)|\.\d|/|\bPI\b|\bTAU\b|\bE\b|np\.(exp|sqrt|sin|cos|tan|log|log2|log10|linspace|pi|e|arcsin|arccos|arctan|sinh|cosh|tanh|cbrt|mean|std|random)\b|math\.|\*\*\s*-)");
    return std::regex_search(e, re);
}
// the top-level items of "[a, [b, c], f(d, e)]" (text without the outer brackets of `inner`)
static std::vector<std::string> top_level_items(const std::string& inner) {
    std::vector<std::string> out;
    std::string cur;
    int d = 0;
    for (size_t i = 0; i < inner.size(); ++i) {
        char c = inner[i];
        if (c == '"' || c == '\'') { size_t e = inner.find(c, i + 1); if (e == std::string::npos) e = inner.size() - 1; cur += inner.substr(i, e - i + 1); i = e; continue; }
        if (c == '(' || c == '[' || c == '{') ++d;
        else if (c == ')' || c == ']' || c == '}') --d;
        if (c == ',' && d == 0) { out.push_back(cur); cur.clear(); continue; }
        cur += c;
    }
    if (cur.find_first_not_of(" \t\r\n") != std::string::npos) out.push_back(cur);
    for (auto& x : out) { size_t a = x.find_first_not_of(" \t\r\n"), b = x.find_last_not_of(" \t\r\n"); x = a == std::string::npos ? "" : x.substr(a, b - a + 1); }
    return out;
}
// index of the bracket matching the one at `open`, or npos
static size_t matching_bracket(const std::string& s, size_t open) {
    int d = 0;
    for (size_t i = open; i < s.size(); ++i) {
        char c = s[i];
        if (c == '"' || c == '\'') { size_t e = s.find(c, i + 1); if (e == std::string::npos) return std::string::npos; i = e; continue; }
        if (c == '(' || c == '[' || c == '{') ++d;
        else if ((c == ')' || c == ']' || c == '}') && --d == 0) return i;
    }
    return std::string::npos;
}
static std::string list_text(const std::vector<double>& v, bool as_float) {
    std::string r = "[";
    for (size_t i = 0; i < v.size(); ++i) r += (i ? ", " : "") + py_number_repr(v[i], as_float);
    return r + "]";
}
// Matrix(np.array([[1, 2], [3, 4]]) * 2), DecimalTable([x_vals, np.exp(x_vals)]) with x_vals already substituted: the NumPy
// expressions are evaluated to literal lists, so that rows_of sees plain numbers. Anything it cannot evaluate stays as it is.
static std::string numpy_literal_rows(const std::string& text) {
    size_t a = text.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return text;
    std::string t = text.substr(a, text.find_last_not_of(" \t\r\n") - a + 1);
    auto is_np = [](const std::string& x) { return x.rfind("np.", 0) == 0 || x.rfind("numpy.", 0) == 0; };
    if (t[0] == '[') {
        size_t close = matching_bracket(t, 0);
        if (close != t.size() - 1) return text;
        auto items = top_level_items(t.substr(1, close - 1));
        bool changed = false;
        for (auto& it : items) {
            if (it.empty() || it[0] == '[' || it[0] == '(' || it[0] == '"' || it[0] == '\'') continue;
            std::vector<double> v;
            if (is_np(it) && array_value(it, v)) { it = list_text(v, looks_float(it)); changed = true; }
        }
        if (!changed) return text;
        std::string r = "[";
        for (size_t i = 0; i < items.size(); ++i) r += (i ? ", " : "") + items[i];
        return r + "]";
    }
    if (!is_np(t)) return text;
    size_t open = t.find('(');
    if (open == std::string::npos) return text;
    if (t.rfind("np.array(", 0) == 0 || t.rfind("numpy.array(", 0) == 0 || t.rfind("np.asarray(", 0) == 0 || t.rfind("numpy.asarray(", 0) == 0)
        if (matching_bracket(t, open) == t.size() - 1) return text;  // a plain literal: rows_of reads it
    bool as_float = looks_float(t);
    // a 2D literal inside an expression: evaluated row by row (element-wise operations only)
    size_t lit = std::string::npos;
    for (const char* w : {"np.array([[", "numpy.array([[", "np.asarray([[", "numpy.asarray([["}) {
        lit = t.find(w);
        if (lit != std::string::npos) { break; }
    }
    if (lit != std::string::npos) {
        size_t call_open = t.find('(', lit);
        size_t call_close = matching_bracket(t, call_open);
        if (call_close == std::string::npos) return text;
        std::string arg = t.substr(call_open + 1, call_close - call_open - 1);
        size_t ob = arg.find('[');
        if (ob == std::string::npos || matching_bracket(arg, ob) == std::string::npos) return text;
        auto rows = top_level_items(arg.substr(ob + 1, matching_bracket(arg, ob) - ob - 1));
        std::string out = "[";
        for (size_t r = 0; r < rows.size(); ++r) {
            // every 2D literal of the expression is replaced by its row r
            std::string e = t;
            size_t pos = 0;
            while (true) {
                size_t k = std::string::npos;
                for (const char* w : {"np.array([[", "numpy.array([[", "np.asarray([[", "numpy.asarray([["}) { size_t f = e.find(w, pos); if (f < k) k = f; }
                if (k == std::string::npos) break;
                size_t co = e.find('(', k), cc = matching_bracket(e, co);
                if (cc == std::string::npos) return text;
                std::string a2 = e.substr(co + 1, cc - co - 1);
                size_t ob2 = a2.find('[');
                size_t cb2 = ob2 == std::string::npos ? std::string::npos : matching_bracket(a2, ob2);
                if (cb2 == std::string::npos) return text;
                auto rs = top_level_items(a2.substr(ob2 + 1, cb2 - ob2 - 1));
                if (rs.size() != rows.size() || rs[r].empty() || rs[r][0] != '[') return text;
                std::string rep = "np.array(" + rs[r] + ")";
                e.replace(k, cc - k + 1, rep);
                pos = k + rep.size();
            }
            std::vector<double> v;
            if (!array_value(e, v)) return text;
            out += (r ? ", " : "") + list_text(v, as_float);
        }
        return out + "]";
    }
    std::vector<double> v;
    if (array_value(t, v)) return list_text(v, as_float);
    return text;
}

// "[[1, 2], [r"\pi", x]]" -> rows of item texts (strings without their quotes, escapes decoded like Python does). Also accepts
// one flat list (a column) and np.array([[...]]). An item that is an expression keeps its text: Circle().scale(0.3), np.sqrt(2).
static std::vector<std::vector<std::string>> rows_of(const std::string& text, std::vector<std::vector<char>>* quoted = nullptr) {
    std::string s = text;
    {
        size_t a = s.find_first_not_of(" \t\n");
        for (const char* w : {"np.array(", "numpy.array(", "np.asarray(", "numpy.asarray("})
            if (a != std::string::npos && s.compare(a, std::strlen(w), w) == 0) {
                size_t open = a + std::strlen(w) - 1;
                int d = 0;
                size_t close = std::string::npos;
                for (size_t i = open; i < s.size() && close == std::string::npos; ++i) {
                    if (s[i] == '"' || s[i] == '\'') { size_t e = s.find(s[i], i + 1); if (e == std::string::npos) break; i = e; continue; }
                    if (s[i] == '(' || s[i] == '[') ++d;
                    else if ((s[i] == ')' || s[i] == ']') && --d == 0) close = i;
                }
                if (close != std::string::npos) s = s.substr(open + 1, close - open - 1);  // the argument of the call
                break;
            }
    }
    std::vector<std::vector<std::string>> rows;
    std::string item;
    int depth = 0;
    bool any = false, flat = false;
    auto flush = [&] {
        size_t a = item.find_first_not_of(" \t\n"), b = item.find_last_not_of(" \t\n");
        if (any || a != std::string::npos) {
            if (rows.empty() || flat) rows.emplace_back();
            rows.back().push_back(a == std::string::npos ? "" : item.substr(a, b - a + 1));
            if (quoted) {
                quoted->resize(rows.size());
                quoted->back().resize(rows.back().size() - 1);
                quoted->back().push_back(any ? 1 : 0);
            }
        }
        item.clear();
        any = false;
    };
    for (size_t i = 0; i < s.size(); ++i) {
        char c = s[i];
        if ((c == '"' || c == '\'') && depth > 0) {
            bool raw = !item.empty() && (item.back() == 'r' || item.back() == 'R') && (item.size() == 1 || !std::isalnum((unsigned char)item[item.size() - 2]));
            if (raw) item.pop_back();
            for (++i; i < s.size() && s[i] != c; ++i) {
                if (s[i] == '\\' && !raw && i + 1 < s.size()) {
                    char n = s[i + 1];
                    auto hex = [&](size_t len, bool& ok) {
                        unsigned v = 0;
                        ok = i + 2 + len <= s.size();
                        for (size_t k = 0; ok && k < len; ++k) { char h = s[i + 2 + k]; ok = std::isxdigit((unsigned char)h); if (ok) v = v * 16 + (unsigned)(std::isdigit((unsigned char)h) ? h - '0' : (std::tolower(h) - 'a' + 10)); }
                        return v;
                    };
                    auto utf8 = [&](unsigned v) {
                        if (v < 0x80) item += (char)v;
                        else if (v < 0x800) { item += (char)(0xC0 | (v >> 6)); item += (char)(0x80 | (v & 0x3F)); }
                        else { item += (char)(0xE0 | (v >> 12)); item += (char)(0x80 | ((v >> 6) & 0x3F)); item += (char)(0x80 | (v & 0x3F)); }
                    };
                    bool ok = true;
                    if (n == '\\' || n == c || n == '\'' || n == '"') { item += n; ++i; }
                    else if (n == 'n') { item += '\n'; ++i; }
                    else if (n == 't') { item += '\t'; ++i; }
                    else if (n == 'r') { item += '\r'; ++i; }
                    else if (n == 'a') { item += '\a'; ++i; }
                    else if (n == 'b') { item += '\b'; ++i; }
                    else if (n == 'f') { item += '\f'; ++i; }
                    else if (n == 'v') { item += '\v'; ++i; }
                    else if (n == '0') { item += '\0'; ++i; }
                    else if (n == 'x') { unsigned v = hex(2, ok); if (ok) { utf8(v); i += 3; } else item += s[i]; }
                    else if (n == 'u') { unsigned v = hex(4, ok); if (ok) { utf8(v); i += 5; } else item += s[i]; }
                    else item += s[i];  // an unknown escape stays as it is, like in Python
                    continue;
                }
                item += s[i];
            }
            any = true;
        } else if ((c == '[' || c == '(') && depth >= 1 && item.find_first_not_of(" \t\n") != std::string::npos) {
            // a call or subscript inside an item: kept as text, up to the matching bracket
            int d = 0;
            size_t k = i;
            for (; k < s.size(); ++k) {
                if (s[k] == '"' || s[k] == '\'') { size_t e = s.find(s[k], k + 1); if (e == std::string::npos) { k = s.size(); break; } k = e; continue; }
                if (s[k] == '(' || s[k] == '[' || s[k] == '{') ++d;
                else if ((s[k] == ')' || s[k] == ']' || s[k] == '}') && --d == 0) break;
            }
            item += s.substr(i, std::min(k + 1, s.size()) - i);
            i = k;
        } else if (c == '[' || c == '(') {
            if (++depth == 2) rows.emplace_back();
        } else if (c == ']' || c == ')') {
            if (depth == 1) flat = rows.empty() || flat;
            if (depth == 2 || (depth == 1 && flat)) flush();
            --depth;
        } else if (c == ',') {
            if (depth == 1 && !item.empty()) flat = true;
            if (depth == 2 || (depth == 1 && flat)) flush();
        } else if (depth > 0) item += c;
    }
    return rows;
}

static std::vector<double> numbers_or_range(const std::string& text);
// {"include_numbers": True, "font_size": 24} -> key -> value text (top level only)
static std::map<std::string, std::string> dict_of(const std::string& s, std::vector<std::string>* order = nullptr) {
    std::map<std::string, std::string> out;
    size_t open = s.find('{');
    char sep = ':';
    if (open == std::string::npos) {  // dict(a=1, b=2)
        size_t d = s.find("dict(");
        if (d == std::string::npos) return out;
        open = d + 4;
        sep = '=';
    }
    std::string key, value;
    bool in_value = false;
    int depth = 0;
    auto flush = [&] {
        auto strip = [](std::string t) {
            size_t a = t.find_first_not_of(" \t\n\"'"), b = t.find_last_not_of(" \t\n\"'");
            return a == std::string::npos ? std::string() : t.substr(a, b - a + 1);
        };
        // a key that is one string literal is what stands between its quotes: blanks kept, escapes decoded ({" b": RED}, {"a, b": RED})
        std::string k = strip(key);
        size_t a = key.find_first_not_of(" \t\n"), b = key.find_last_not_of(" \t\n");
        if (a != std::string::npos && b > a && (key[a] == '"' || key[a] == '\'') && key[b] == key[a]) {
            std::string lit;
            bool whole = true;
            for (size_t i = a + 1; i < b; ++i) {
                if (key[i] == key[a]) { whole = false; break; }  // ("a" "b", "a" + x: not one literal)
                if (key[i] != '\\' || i + 1 >= b) { lit += key[i]; continue; }
                char e = key[++i];
                if (e == 'n') lit += '\n'; else if (e == 't') lit += '\t'; else if (e == 'r') lit += '\r';
                else if (e == '\\' || e == '"' || e == '\'') lit += e;
                else { lit += '\\'; lit += e; }
            }
            if (whole) k = lit;
        }
        if (!k.empty()) { if (order && !out.count(k)) order->push_back(k); out[k] = strip(value); }
        key.clear(); value.clear(); in_value = false;
    };
    for (size_t i = open + 1; i < s.size(); ++i) {
        char c = s[i];
        if (c == '"' || c == '\'') {  // a string literal: its brackets, colons and commas are text
            std::string& to = in_value ? value : key;
            to += c;
            for (++i; i < s.size(); ++i) {
                to += s[i];
                if (s[i] == '\\' && i + 1 < s.size()) to += s[++i];
                else if (s[i] == c) break;
            }
            continue;
        }
        if (c == '[' || c == '(' || c == '{') ++depth;
        if (c == ']' || c == ')' || c == '}') { if (depth == 0) break; --depth; }
        if (c == sep && depth == 0 && !in_value) { in_value = true; continue; }
        if (c == ',' && depth == 0) { flush(); continue; }
        (in_value ? value : key) += c;
    }
    flush();
    return out;
}
// The (key, object) pairs a VDict is given: {"a": x}, [("a", x), ("b", y)] or zip(["a", "b"], [x, y]), in their order
static std::vector<std::pair<std::string, std::string>> vdict_pairs(const std::string& text) {
    std::vector<std::pair<std::string, std::string>> items;
    size_t a = text.find_first_not_of(" \t\n"), b = text.find_last_not_of(" \t\n");
    if (a == std::string::npos) return items;
    if (text.compare(a, 4, "zip(") == 0 && text[b] == ')') {
        auto rows = rows_of("[" + text.substr(a + 4, b - a - 4) + "]");
        if (rows.size() == 2) for (size_t i = 0; i < rows[0].size() && i < rows[1].size(); ++i) items.push_back({rows[0][i], rows[1][i]});
    } else if (text[a] == '{' || text.compare(a, 5, "dict(") == 0) {  // in the order of the literal (a Python dict keeps it)
        std::vector<std::string> order;
        auto d = dict_of(text, &order);
        for (auto& k : order) items.push_back({k, d[k]});
    } else for (auto& row : rows_of(text)) if (row.size() >= 2) items.push_back({row[0], row[1]});
    return items;
}
// "[RED, '#00ff00', BLUE_E]" -> colours (an unknown name throws)
static std::vector<Color> colors_in(const std::string& s) {
    std::vector<Color> out;
    bool call = false;  // [ManimColor((0.5, 0.2, 0.3)), BLUE.lighter(0.2)]: colours that are calls
    for (size_t k = 1; k < s.size() && !call; ++k) call = s[k] == '(' && (std::isalnum((unsigned char)s[k - 1]) || s[k - 1] == '_');
    if (call) {
        ColorHooks hooks;
        hooks.name = [](const std::string& name, Color& c) { return lookup_named_color(name, c); };
        std::function<bool(const ColorValue&)> take = [&](const ColorValue& v) {
            if (v.kind == ColorValue::List) { for (auto& x : v.items) if (!take(x)) return false; return true; }
            ColorValue c = as_manim_color(v);
            if (c.kind != ColorValue::Col) return false;
            out.push_back(c.color());
            return true;
        };
        if (take(color_expr(s, hooks))) return out;
        out.clear();
    }
    std::string item;
    auto flush = [&] {
        size_t a = item.find_first_not_of(" \t\n\"'[]()"), b = item.find_last_not_of(" \t\n\"'[]()");
        if (a != std::string::npos) out.push_back(parse_color(item.substr(a, b - a + 1)));
        item.clear();
    };
    for (char c : s) { if (c == ',') flush(); else item += c; }
    flush();
    return out;
}
// A PK::Python parameter that is written out as None counts as not given (gradient=None, t2c=None)
static bool python_set(const ParamReader& p, const char* name) {
    if (!p.is_set(name)) return false;
    std::string t = p.s(name);
    size_t a = t.find_first_not_of(" \t\n"), b = t.find_last_not_of(" \t\n");
    return a != std::string::npos && t.substr(a, b - a + 1) != "None";
}
// The keywords of Text that Text, Paragraph and Code's paragraph_config share
static TextOptions text_options_of(const ParamReader& p) {
    TextOptions o;
    if (p.is_set("height")) o.height = p.f("height");
    if (p.is_set("width")) o.width = p.f("width");
    o.should_center = p.b("should_center", true);
    if (p.is_set("color")) o.color = p.color("color");
    o.disable_ligatures = p.b("disable_ligatures");
    o.tab_width = (int)p.f("tab_width", 4);
    std::vector<std::string> order;
    auto dict = [&](const char* name) {
        order.clear();
        std::vector<std::pair<std::string, std::string>> items;
        if (!python_set(p, name)) return items;
        auto d = dict_of(p.s(name), &order);
        for (auto& k : order) items.push_back({k, d[k]});  // (in the order they are written, as Python keeps them)
        return items;
    };
    for (auto& kv : dict("t2c")) o.t2c.push_back({kv.first, parse_color(kv.second)});
    for (auto& kv : dict("t2f")) o.t2f.push_back(kv);
    for (auto& kv : dict("t2s")) o.t2s.push_back(kv);
    for (auto& kv : dict("t2w")) o.t2w.push_back(kv);
    for (auto& kv : dict("t2g")) o.t2g.push_back({kv.first, colors_in(kv.second)});
    if (python_set(p, "gradient")) o.gradient = colors_in(p.s("gradient"));
    return o;
}
static std::vector<double> numbers_in(const std::string& s) {
    std::vector<double> out;
    const char* p = s.c_str();
    while (*p) {
        char* end = nullptr;
        double v = std::strtod(p, &end);
        if (end != p) { out.push_back(v); p = end; } else ++p;
    }
    return out;
}

static double eval_number_text(const std::string& val);
static std::vector<std::string> top_level_split(const std::string& s);
// (2, 3), pos=(2, 3), (i + 2, 0 + 1): the place of an entry of a table
static std::vector<int> cell_position(std::string s) {
    size_t open = s.find_first_of("(["), close = s.find_last_of(")]");
    if (open != std::string::npos && close != std::string::npos && close > open) s = s.substr(open + 1, close - open - 1);
    std::vector<int> at;
    for (auto& part : top_level_split(s)) {
        if (part.find_first_not_of(" \t\n") == std::string::npos) continue;
        try { at.push_back((int)eval_number_text(part)); } catch (std::exception&) { for (double x : numbers_in(part)) at.push_back((int)x); }
    }
    return at;
}

// "x^2", 'x', r"\frac{a}{b}": the text of a Python string literal. False when the text is something else.
static bool py_string(const std::string& text, std::string& out) {
    size_t a = text.find_first_not_of(" \t\n"), b = text.find_last_not_of(" \t\n");
    if (a == std::string::npos) return false;
    std::string t = text.substr(a, b - a + 1);
    bool raw = t.size() > 2 && (t[0] == 'r' || t[0] == 'R');
    if (raw) t.erase(0, 1);
    if (t.size() < 2 || (t[0] != '"' && t[0] != '\'') || t.back() != t[0]) return false;
    out.clear();
    for (size_t i = 1; i + 1 < t.size(); ++i) {
        if (t[i] == '\\' && !raw && i + 2 < t.size()) {
            char e = t[++i];
            if (e == 'n') out += '\n';
            else if (e == 't') out += '\t';
            else if (e == '\\' || e == '"' || e == '\'') out += e;
            else { out += '\\'; out += e; }
        } else out += t[i];
    }
    return true;
}

// ------------------------------------------------------------------ native mobjects
using MB = std::function<MobPtr(const ParamReader&, BuildCtx&)>;

// SingleStringMathTex.init_colors, after the style keywords were applied: a glyph (black in the SVG) gets self.color as fill and
// stroke, and self.color is the stroke colour while the fill of the mobject itself is invisible (fill_opacity= not given, or 0),
// else its fill colour. A fill_color= that is not black makes the glyphs skip this.
static void tex_init_colors(VMobject& m, const ParamReader& p, const std::set<const VMobject*>& skip) {
    auto is_black = [](const Color& c) { return c.r == 0 && c.g == 0 && c.b == 0; };
    bool black_fill = p.is_set("fill_color") && is_black(p.color("fill_color"));
    if (!black_fill && (p.is_set("fill_color") || !p.is_set("stroke_color"))) return;
    bool filled = p.is_set("fill_opacity") && p.f("fill_opacity") != 0;
    Color own = p.is_set("color") ? p.color("color") : Color{1, 1, 1, 1}, stroke = p.is_set("stroke_color") ? p.color("stroke_color") : own;
    for (auto* g : m.family_with_points()) {
        if (!g->attrs.count("tex_glyph") || skip.count(g)) continue;
        bool mapped = !black_fill && !(g->fill_color.r == own.r && g->fill_color.g == own.g && g->fill_color.b == own.b);  // tex_to_color_map: set afterwards
        g->fill_gradient.clear(); g->stroke_gradient.clear();
        if (!filled && !mapped) g->fill_color = stroke;
        g->stroke_color = g->fill_color;
    }
}

static MobjectDef M(const std::string& name, const std::string& cat, std::vector<ParamDef> params, MB build,
                    const std::string& doc = "") {
    MobjectDef d;
    d.name = name; d.category = cat; d.native = true; d.doc = doc;
    d.params = std::move(params);
    bool own_rot = d.param("rotation") != nullptr;
    bool own_sw = d.param("stroke_width") != nullptr;  // the constructor handles it (Arrow limits it by length)
    for (auto& c : common_style_params()) if (!d.param(c.name)) d.params.push_back(c);
    // (NumberLine / Axes have a constructor argument rotation=: it is not the post rotate())
    for (auto& c : common_post_params()) if (c.name != "rotation" || !d.param("rotation")) d.params.push_back(c);
    // Manim styles only the node itself here: the parts are built with their own style
    static const std::set<std::string> containers = {"Code", "NumberPlane", "Axes", "NumberLine", "VGroup", "Group", "ComplexPlane",
                                                     "UnitInterval", "ArcPolygon", "Angle", "Angle.from_three_points", "RightAngle", "DashedVMobject", "Cross",
                                                     "Label", "LabeledLine", "LabeledArrow", "LabeledDot", "Variable",
                                                     "ArcPolygonFromArcs", "CurvesAsSubmobjects", "BraceLabel", "BraceText", "Table", "MathTable", "IntegerTable",
                                                     "DecimalTable", "MobjectTable", "MobjectMatrix", "Matrix", "DecimalMatrix", "IntegerMatrix",
                                                     "PolarPlane", "BarChart", "VDict", "VectorField", "ArrowVectorField", "StreamLines", "PGroup", "LabeledPolygram", "Graph", "DiGraph",
                                                     "Surface", "Sphere", "Dot3D", "Cube", "Prism", "Cone", "Cylinder", "Line3D", "Arrow3D", "Torus",
                                                     "Polyhedron", "Tetrahedron", "Octahedron", "Icosahedron", "Dodecahedron", "ConvexHull3D",
                                                     "ThreeDAxes", "ManimBanner", "AnimatedBoundary", "plot_line_graph", "get_riemann_rectangles",
                                                     "get_axis_labels", "get_T_label", "get_secant_slope_group", "get_lines_to_point"};
    bool container = containers.count(name) > 0;
    d.style_family = !container;
    bool no_color = name == "Code" || name == "SVGMobject" || name == "MarkupText" || name == "Text" || name == "Paragraph" || name == "MathTex" || name == "Tex" || name == "Typst" || name == "MathTypst" || name == "Title" || name == "BulletedList" || name == "ImageMobject" || name == "get_area" ||
                    name == "get_riemann_rectangles" || name == "get_graph_label";  // (MarkupText: the colour is the default of the markup)  // Manim ignores `color` there: the file's colours stay
    bool labeled_arrow = name == "LabeledArrow", area = name == "get_area";
    bool tex_colors = name == "MathTex" || name == "Tex" || name == "SingleStringMathTex" || name == "Title" || name == "BulletedList";
    bool svg = tex_colors || name == "SVGMobject";
    d.build = [build, container, own_sw, no_color, own_rot, labeled_arrow, area, tex_colors, svg](const ParamReader& p, BuildCtx& ctx) {
        auto m = build(p, ctx);
        if (m) {  // Mobject.color (to_original_color): the colour argument, else the one the class starts with
            Color orig = !no_color && p.is_set("color") ? p.color("color") : m->get_color();
            m->attrs["orig_color_r"] = orig.r; m->attrs["orig_color_g"] = orig.g; m->attrs["orig_color_b"] = orig.b;
        }
        if (m) {  // what a script reads as mob.buff, mob.corner_radius, arc.arc_center: the value the constructor was given
            for (const char* n : {"buff", "corner_radius"})
                if (p.raw(n).is_number()) m->attrs[std::string("@") + n] = p.raw(n).get<double>();
            const char* centre = p.raw("arc_center").is_array() ? "arc_center" : m->attrs.count("@radius") && p.raw("point").is_array() ? "point" : nullptr;
            if (centre) { Vec3 c = p.vec(centre); m->attrs["@arc_center_x"] = c.x; m->attrs["@arc_center_y"] = c.y; m->attrs["@arc_center_z"] = c.z; }
        }
        std::vector<std::pair<VMobject*, MobPtr>> own_style;  // Title's underline and BulletedList's dots are made after the keywords were applied
        if (m && tex_colors && m->type_name == "Title" && !m->submobjects.empty() && m->submobjects.back()->type_name == "Line")
            own_style.push_back({m->submobjects.back().get(), m->submobjects.back()->copy()});
        if (m && tex_colors && m->type_name == "BulletedList")
            for (auto& part : m->submobjects)
                if (!part->submobjects.empty()) own_style.push_back({part->submobjects[0].get(), part->submobjects[0]->copy()});
        std::vector<std::pair<VMobject*, MobPtr>> tex_parts;  // the parts of a formula are plain VMobjects: no keyword reaches them
        if (m && tex_colors) for (auto* x : m->family()) if (x->type_name == "MathTexPart") {
            auto saved = VMobject::make("VMobject");
            saved->match_style(*x);
            tex_parts.push_back({x, saved});
        }
        const Vec3 built_sheen = m ? m->sheen_direction : Vec3{};
        if (m) apply_common(*m, p, !container, own_sw, no_color, own_rot, area, svg);
        if (m && (svg || m->type_name == "Brace") && p.s("extra_kwargs").find("sheen_direction") != std::string::npos) {
            // the keyword is there before SVGMobject turns itself over with flip(RIGHT) and Brace turns to its side (from DL)
            Vec3 d = m->sheen_direction;
            d = {d.x, -d.y, -d.z};
            m->sheen_direction = svg ? d : rotate_vec(d, std::atan2(built_sheen.y, built_sheen.x) - std::atan2(-1.0, -1.0), OUT);
        }
        for (auto& [node, saved] : tex_parts) node->match_style(*saved);
        if (m && tex_colors && p.is_set("color") && !p.is_set("fill_color")) m->fill_color = p.color("color");
        std::set<const VMobject*> own_nodes;
        for (auto& [node, saved] : own_style) {
            auto to = node->family(), from = saved->family();
            for (size_t k = 0; k < to.size() && k < from.size(); ++k) { to[k]->match_style(*from[k]); own_nodes.insert(to[k]); }
        }
        if (m && tex_colors) tex_init_colors(*m, p, own_nodes);
        if (m && labeled_arrow && !p.is_set("tip_style") && (p.is_set("color") || p.is_set("fill_color") || p.is_set("stroke_color") || p.is_set("fill_opacity"))) {
            const Color& tip_color = m->fill_opacity != 0 ? m->fill_color : m->stroke_color;  // the Arrow's own tip takes get_color() of the shaft (the Label is not touched)
            for (auto& c : m->submobjects)
                if (is_arrow_tip(*c)) { c->fill_gradient.clear(); c->stroke_gradient.clear(); c->fill_color = c->stroke_color = tip_color; }
        }
        return m;
    };
    return d;
}

static ParamDef tex_template_param() {
    return P("tex_template", PK::Python, nullptr, "e.g. TexTemplateLibrary.ctex or TexTemplate(preamble=r\"\\usepackage{mathrsfs}\")");
}

// Line._set_start_and_end_attrs: a mobject end is its boundary point in the direction of the other end.
static void line_endpoints(const ParamReader& p, BuildCtx& c, Vec3& s, Vec3& e) {
    auto obj = [&](const char* n) -> MobPtr {
        const json& r = p.raw(n);
        return r.is_string() ? c.lookup(r.get<std::string>()) : nullptr;
    };
    MobPtr so = obj("start"), eo = obj("end");
    Vec3 rs = so ? so->get_center() : p.vec("start", LEFT), re = eo ? eo->get_center() : p.vec("end", RIGHT);
    Vec3 dir = (re - rs).normalized();
    s = so ? boundary_point(*so, dir) : rs;
    e = eo ? boundary_point(*eo, dir * -1.0) : re;
}
// {'radius': 1.7, 'color': RED}: the key / value texts of a Python dict literal (the values are not evaluated)
static std::vector<std::pair<std::string, std::string>> py_dict_items(const std::string& text) {
    auto trim = [](std::string t) {
        size_t a = t.find_first_not_of(" \t\r\n'\""), b = t.find_last_not_of(" \t\r\n'\"");
        return a == std::string::npos ? std::string() : t.substr(a, b - a + 1);
    };
    std::vector<std::pair<std::string, std::string>> items;
    {   // conf | {'radius': 3} (the right one wins) and dict(angle=1) are dicts too
        std::vector<std::string> parts(1);
        int depth = 0;
        char quote = 0;
        for (char ch : text) {
            if (quote) { if (ch == quote) quote = 0; }
            else if (ch == '"' || ch == '\'') quote = ch;
            else if (ch == '(' || ch == '[' || ch == '{') ++depth;
            else if (ch == ')' || ch == ']' || ch == '}') --depth;
            if (ch == '|' && depth == 0 && !quote) parts.emplace_back(); else parts.back() += ch;
        }
        if (parts.size() > 1) {
            for (auto& part : parts)
                for (auto& kv : py_dict_items(part)) {
                    auto old = std::find_if(items.begin(), items.end(), [&](auto& x) { return x.first == kv.first; });
                    if (old != items.end()) old->second = kv.second; else items.push_back(kv);
                }
            return items;
        }
        size_t a = text.find_first_not_of(" \t\r\n"), b = text.find_last_not_of(" \t\r\n");
        if (a != std::string::npos && text.compare(a, 5, "dict(") == 0 && text[b] == ')') {
            for (auto& arg : top_level_split(text.substr(a + 5, b - a - 5))) {
                size_t eq = arg.find('=');
                if (eq != std::string::npos) items.push_back({trim(arg.substr(0, eq)), trim(arg.substr(eq + 1))});
            }
            return items;
        }
    }
    size_t open = text.find('{'), close = text.rfind('}');
    if (open == std::string::npos || close == std::string::npos || close < open) throw std::runtime_error("expected a dict like {'radius': 1}");
    std::string cur;
    int depth = 0;
    auto flush = [&]() {
        size_t colon = cur.find(':');
        if (colon != std::string::npos) items.push_back({trim(cur.substr(0, colon)), trim(cur.substr(colon + 1))});
        cur.clear();
    };
    for (size_t i = open + 1; i < close; ++i) {
        char ch = text[i];
        if (ch == '(' || ch == '[' || ch == '{') ++depth; else if (ch == ')' || ch == ']' || ch == '}') --depth;
        if (ch == ',' && depth == 0) flush(); else cur += ch;
    }
    flush();
    return items;
}
// A dict of style keywords ({'fill_opacity': 1, 'color': RED}) as a function that styles a mobject and its parts. Keys the engine does
// not model are reported as warnings and left out.
static std::function<void(VMobject&)> style_function(const std::vector<std::pair<std::string, std::string>>& items, BuildCtx& c, const std::string& what,
                                                     const std::set<std::string>& quiet = {}) {
    std::vector<std::pair<std::string, std::string>> use;
    for (auto& kv : items) {
        static const std::set<std::string> known = {"color", "fill_color", "stroke_color", "fill_opacity", "stroke_opacity", "stroke_width"};
        if (known.count(kv.first)) use.push_back(kv);
        else if (!quiet.count(kv.first) && c.warnings) c.warnings->push_back(what + ": '" + kv.first + "' is not supported and was ignored");
    }
    return [use](VMobject& m) {
        for (auto& [k, val] : use) {
            double num = 0;
            bool is_num = number_value(val, num);
            for (auto* x : m.family()) {
                if (k == "color") x->set_color(parse_color(val));
                else if (k == "fill_color") { x->fill_gradient.clear(); x->fill_color = parse_color(val); }
                else if (k == "stroke_color") { x->stroke_gradient.clear(); x->stroke_color = parse_color(val); }
                else if (k == "fill_opacity" && is_num) x->fill_opacity = num;
                else if (k == "stroke_opacity" && is_num) x->stroke_opacity = num;
                else if (k == "stroke_width" && is_num) x->stroke_width = num;
            }
        }
    };
}
// tip_style={'fill_opacity': 0, 'stroke_width': 3}: applied to every tip the constructor makes
static TipStyle tip_style_from(const std::string& text);
static TipStyle tip_style_of(const ParamReader& p) {
    if (!p.is_set("tip_style")) return nullptr;
    return tip_style_from(p.s("tip_style"));
}
// TipableVMobject keeps tip_length and tip_style for every add_tip() that follows (arc.py:100): the length as
// attrs["tip_length"], the dict as the text of a hidden part.
static void keep_tip_config(VMobject& m, const ParamReader& p) {
    if (p.is_set("tip_length") && !m.attrs.count("tip_length")) m.attrs["tip_length"] = p.f("tip_length");
    if (!p.is_set("tip_style")) return;
    auto holder = VMobject::make("VMobject");
    holder->attr_text = p.s("tip_style");
    m.hidden_parts["tip_style"] = holder;
}
static TipStyle kept_tip_style(const VMobject& m) {
    auto h = m.hidden_parts.find("tip_style");
    return h == m.hidden_parts.end() ? nullptr : tip_style_from(h->second->attr_text);
}
static TipStyle tip_style_from(const std::string& text) {
    auto trim = [](std::string t) {
        size_t a = t.find_first_not_of(" \t\r\n'\""), b = t.find_last_not_of(" \t\r\n'\"");
        return a == std::string::npos ? std::string() : t.substr(a, b - a + 1);
    };
    size_t open = text.find('{'), close = text.rfind('}');
    if (open == std::string::npos || close == std::string::npos || close < open) throw std::runtime_error("tip_style must be a dict like {'fill_opacity': 0}");
    std::vector<std::pair<std::string, std::string>> items;
    std::string cur;
    int depth = 0;
    auto flush = [&]() {
        size_t colon = cur.find(':');
        if (colon != std::string::npos) items.push_back({trim(cur.substr(0, colon)), trim(cur.substr(colon + 1))});
        cur.clear();
    };
    for (size_t i = open + 1; i < close; ++i) {
        char ch = text[i];
        if (ch == '(' || ch == '[') ++depth; else if (ch == ')' || ch == ']') --depth;
        if (ch == ',' && depth == 0) flush(); else cur += ch;
    }
    flush();
    return [items](VMobject& tip) {
        for (auto& [k, val] : items) {
            char* end = nullptr;
            double num = std::strtod(val.c_str(), &end);
            bool is_num = !val.empty() && end && *end == 0;
            auto color = [&val = val]() { return parse_color(val); };
            if (k == "fill_opacity" && is_num) tip.fill_opacity = num;
            else if (k == "stroke_opacity" && is_num) tip.stroke_opacity = num;
            else if (k == "stroke_width" && is_num) tip.stroke_width = num;
            else if (k == "fill_color") tip.fill_color = color();
            else if (k == "stroke_color") tip.stroke_color = color();
            else if (k == "color") tip.fill_color = tip.stroke_color = color();
            else throw std::runtime_error("tip_style: '" + k + "' is not supported (fill_opacity, stroke_opacity, stroke_width, fill_color, stroke_color, color)");
        }
    };
}

// Label / LabeledLine / LabeledArrow / LabeledPolygram: `label` is a string (typeset with MathTex) or "@name", an object
// that is the label; label_config / box_config / frame_config are dicts as in Manim.
static std::vector<ParamDef> label_params(bool position) {
    auto l = P("label", PK::String, "x");
    l.positional = true;
    l.or_object = true;
    std::vector<ParamDef> ps = {l};
    if (position) ps.push_back(Pf("label_position", 0.5, 0, 1));
    ps.push_back(P("label_config", PK::Python, nullptr, "{\"font_size\": 20, \"color\": BLUE}"));
    ps.push_back(P("box_config", PK::Python, nullptr, "{\"color\": BLUE, \"buff\": 0.05, \"fill_opacity\": 0.75, \"stroke_width\": 0.5}"));
    ps.push_back(P("frame_config", PK::Python, nullptr, "{\"color\": WHITE, \"buff\": 0.05, \"stroke_width\": 0.5}"));
    return ps;
}
static double eval_number_text(const std::string& v);
static LabelConfig label_config(const ParamReader& p, BuildCtx& c) {
    LabelConfig cfg;
    std::string label = p.s("label", "x");
    if (!label.empty() && label[0] == '@' && c.lookup) cfg.rendered = c.lookup(label.substr(1));
    else cfg.text = label;
    // the values are Python text: 2 * 3, DEFAULT_FONT_SIZE * 2, MED_SMALL_BUFF, ManimColor("#00ff00")
    auto ignored = [&](const char* dict, const std::string& k, const std::string& v) {
        if (c.warnings) c.warnings->push_back(std::string("Label: ") + dict + " key '" + k + "' (" + v + ") is not read here; Manim's default is used");
    };
    auto number = [&](const char* dict, const std::string& k, const std::string& v, std::optional<double>& out) {
        try { out = eval_number_text(v); } catch (...) { ignored(dict, k, v); }
    };
    auto colour = [&](const char* dict, const std::string& k, const std::string& v, std::optional<Color>& out) {
        if (v == "None") { out.reset(); return; }
        std::string u = v;
        if (u.rfind("ManimColor(", 0) == 0 && u.back() == ')') u = u.substr(11, u.size() - 12);
        if (u.size() >= 2 && (u[0] == '"' || u[0] == '\'') && u.back() == u[0]) u = u.substr(1, u.size() - 2);
        Color col;
        if (!u.empty() && u[0] == '#') { try { out = Color::from_hex(u); } catch (...) { ignored(dict, k, v); } }
        else if (lookup_named_color(u, col)) out = col;
        else ignored(dict, k, v);
    };
    if (p.is_set("label_config"))
        for (auto& [k, v] : dict_of(p.s("label_config"))) {
            std::optional<double> size;
            if (k == "font_size") { number("label_config", k, v, size); if (size) cfg.font_size = *size; }
            else if (k == "color") colour("label_config", k, v, cfg.color);
            else if (k == "fill_color") colour("label_config", k, v, cfg.fill_color);
            else if (k == "stroke_color") colour("label_config", k, v, cfg.stroke_color);
            else if (k == "fill_opacity") number("label_config", k, v, cfg.fill_opacity);
            else if (k == "stroke_width") number("label_config", k, v, cfg.stroke_width);
            else if (k == "stroke_opacity") number("label_config", k, v, cfg.stroke_opacity);
            else ignored("label_config", k, v);
        }
    auto rect = [&](const char* name, RectStyle& r) {
        if (!p.is_set(name)) return;
        for (auto& [k, v] : dict_of(p.s(name))) {
            if (k == "color") colour(name, k, v, r.color);
            else if (k == "fill_color") colour(name, k, v, r.fill_color);
            else if (k == "stroke_color") colour(name, k, v, r.stroke_color);
            else if (k == "buff" && v.size() >= 2 && (v[0] == '(' || v[0] == '[') && v.find(',') != std::string::npos) {  // buff=(x, y)
                auto pair = top_level_items(v.substr(1, v.size() - 2));
                if (pair.size() == 2) { number(name, k, pair[0], r.buff); number(name, k, pair[1], r.buff_y); }
                else ignored(name, k, v);
            } else if (k == "buff") number(name, k, v, r.buff);
            else if (k == "fill_opacity") number(name, k, v, r.fill_opacity);
            else if (k == "stroke_width") number(name, k, v, r.stroke_width);
            else if (k == "stroke_opacity") number(name, k, v, r.stroke_opacity);
            else if (k == "corner_radius") number(name, k, v, r.corner_radius);
            else ignored(name, k, v);
        }
    };
    rect("box_config", cfg.box);
    rect("frame_config", cfg.frame);
    return cfg;
}
// ---- NumberLine options: from a dict ({"include_ticks": False, "rotation": 90 * DEGREES}) or from the parameters
static double eval_number_text(const std::string& v) {
    char* end = nullptr;
    double d = std::strtod(v.c_str(), &end);
    if (end != v.c_str() && *end == 0) return d;
    return Lambda("lambda t: " + v).number(0);
}
static Vec3 eval_vec_text(const std::string& v) { return Lambda("lambda t: " + v).point(0); }
static bool text_true(const std::string& v) { return v == "True" || v == "true" || v == "1"; }
static std::string unquote(std::string t) {
    size_t a = t.find_first_not_of(" \t\n\"'"), b = t.find_last_not_of(" \t\n\"'");
    return a == std::string::npos ? std::string() : t.substr(a, b - a + 1);
}
// scaling=LinearBase(scale_factor=1.0) / LogBase(base=10, custom_labels=True) (scale.py). false when the text is something else.
static bool apply_scaling_text(NumberLineOptions& o, const std::string& text) {
    std::string t = trimmed(text);
    size_t open = t.find('(');
    if (t == "None") { o.scale_base = 0; o.scale_factor = 1; o.scale_custom_labels = false; return true; }
    if (open == std::string::npos || t.back() != ')') return false;
    std::string name = trimmed(t.substr(0, open));
    if (name.rfind("manim.", 0) == 0) name.erase(0, 6);
    std::vector<std::string> names = name == "LogBase" ? std::vector<std::string>{"base", "custom_labels"} : std::vector<std::string>{"scale_factor"};
    if (name != "LogBase" && name != "LinearBase") return false;
    double base = 10, factor = 1;
    bool custom = name == "LogBase";
    size_t position = 0;
    for (auto& arg : top_level_split(t.substr(open + 1, t.size() - open - 2))) {
        std::string a = trimmed(arg), key, value = a;
        if (a.empty()) continue;
        size_t eq = a.find('=');
        if (eq != std::string::npos && eq > 0 && eq + 1 < a.size() && a[eq + 1] != '=' && a.find_first_of("([{\"'") > eq) {
            key = trimmed(a.substr(0, eq));
            value = trimmed(a.substr(eq + 1));
        } else if (position < names.size()) key = names[position++];
        else return false;
        if (key == "base") base = eval_number_text(value);
        else if (key == "scale_factor") factor = eval_number_text(value);
        else if (key == "custom_labels") custom = text_true(value);
        else return false;
    }
    if (name == "LogBase") { o.scale_base = base; o.scale_factor = 1; o.scale_custom_labels = custom; }
    else { o.scale_base = 0; o.scale_factor = factor; o.scale_custom_labels = false; }
    return true;
}
// label_constructor= / mob_class=: 0 MathTex, 1 Tex, 2 Text; -1 for a class the digits cannot be made with here
static int label_class(const std::string& text) {
    std::string t = trimmed(text);
    if (t.rfind("manim.", 0) == 0) t.erase(0, 6);
    return t == "Tex" ? 1 : t == "Text" ? 2 : t.empty() || t == "None" || t == "MathTex" ? 0 : t == "SingleStringMathTex" ? 3 : -1;
}
static MobPtr label_by_class(const std::string& text, int cls, double font_size = 48) {
    if (cls != 2) return cls == 1 ? Tex({text}, font_size) : MathTex({text}, font_size);
    auto t = Text(text);
    if (font_size != 48) t->scale(font_size / 48);
    return t;
}
// false when the key is not a NumberLine option the engine knows
static bool apply_nl_key(NumberLineOptions& o, const std::string& k, const std::string& v) {
    if (k == "include_numbers") o.include_numbers = text_true(v);
    else if (k == "include_ticks") o.include_ticks = text_true(v);
    else if (k == "include_tip") o.include_tip = text_true(v);
    else if (k == "exclude_origin_tick") o.exclude_origin_tick = text_true(v);
    else if (k == "tick_size") o.tick_size = eval_number_text(v);
    else if (k == "longer_tick_multiple") o.longer_tick_multiple = eval_number_text(v);
    else if (k == "numbers_with_elongated_ticks") o.numbers_with_elongated_ticks = v == "None" ? std::vector<double>{} : numbers_or_range(v);
    else if (k == "rotation") o.rotation = eval_number_text(v);
    else if (k == "scaling") return apply_scaling_text(o, v);
    else if (k == "stroke_width") o.stroke_width = eval_number_text(v);
    else if (k == "stroke_opacity") o.stroke_opacity = eval_number_text(v);
    else if (k == "color" || k == "stroke_color") o.color = parse_color(v);
    else if (k == "fill_color") { if (v != "None") { o.fill_color = parse_color(v); o.has_fill_color = true; } }
    else if (k == "fill_opacity") o.fill_opacity = eval_number_text(v);
    else if (k == "tip_width") o.tip_width = eval_number_text(v);
    else if (k == "tip_height") o.tip_height = eval_number_text(v);
    else if (k == "tip_shape") o.tip_shape = v == "None" ? "" : v;
    else if (k == "font_size") o.font_size = eval_number_text(v);
    else if (k == "label_direction") o.label_direction = eval_vec_text(v);
    else if (k == "line_to_number_buff") o.line_to_number_buff = eval_number_text(v);
    else if (k == "numbers_to_exclude") o.numbers_to_exclude = v == "None" ? std::vector<double>{} : numbers_or_range(v);
    else if (k == "numbers_to_include") { o.has_numbers_to_include = v != "None"; o.numbers_to_include = o.has_numbers_to_include ? numbers_or_range(v) : std::vector<double>{}; }
    else if (k == "unit_size") o.unit_size = eval_number_text(v);
    else if (k == "length") o.length = v == "None" ? -1 : eval_number_text(v);
    else if (k == "decimal_number_config") {
        if (v != "None") o.num_decimal_places = 2;  // the dict replaces {"num_decimal_places": from the step}: DecimalNumber's own default
        for (auto& [ck, cv] : dict_of(v)) {
            if (ck == "num_decimal_places") o.num_decimal_places = (int)eval_number_text(cv);
            else if (ck == "include_sign") o.number_include_sign = text_true(cv);
            else if (ck == "group_with_commas") o.number_group_with_commas = text_true(cv);
            else if (ck == "show_ellipsis") o.number_show_ellipsis = text_true(cv);
            else if (ck == "color") { try { o.number_color = parse_color(cv); o.has_number_color = true; } catch (std::exception&) {} }
            else if (ck == "fill_color") { o.number_style.fill_color = parse_color(cv); o.number_style.has_fill_color = true; }
            else if (ck == "stroke_color") { o.number_style.stroke_color = parse_color(cv); o.number_style.has_stroke_color = true; }
            else if (ck == "include_background_rectangle") o.number_style.background_rectangle = text_true(cv);
            else if (ck == "digit_buff_per_font_unit") o.number_style.digit_buff = eval_number_text(cv);
            else if (ck == "unit_buff_per_font_unit") o.number_style.unit_buff = eval_number_text(cv);
            else if (ck == "fill_opacity") o.number_style.fill_opacity = eval_number_text(cv);
            else if (ck == "stroke_width") o.number_style.stroke_width = eval_number_text(cv);
            else if (ck == "stroke_opacity") o.number_style.stroke_opacity = eval_number_text(cv);
            else if (ck == "unit") {  // "^\\circ" or r"\text{ m}" (dict_of took the closing quote off)
                o.number_unit = cv == "None" ? "" : cv;
                if (o.number_unit.size() >= 2 && (o.number_unit[0] == 'r' || o.number_unit[0] == 'R') && (o.number_unit[1] == '"' || o.number_unit[1] == '\'')) o.number_unit.erase(0, 2);
                else for (size_t i = 0; (i = o.number_unit.find("\\\\", i)) != std::string::npos; ++i) o.number_unit.replace(i, 2, "\\");
            }
        }
    } else if (k == "label_constructor") {
        int cls = label_class(v);
        if (cls < 0) return false;
        o.number_style.mob_class = cls;
    } else return false;
    return true;
}
// The keywords add_numbers, add_coordinates and get_number_mobject pass on to DecimalNumber (**kwargs), over the line's own
static std::vector<ParamDef> number_kwargs_params(bool style) {
    std::vector<ParamDef> ps = {P("label_constructor", PK::Python, nullptr, "MathTex, Tex or Text"), P("include_sign", PK::Bool, nullptr), P("group_with_commas", PK::Bool, nullptr),
                                P("show_ellipsis", PK::Bool, nullptr), P("include_background_rectangle", PK::Bool, nullptr),
                                Pf("digit_buff_per_font_unit", nullptr, 0, 0.01), Pf("unit_buff_per_font_unit", nullptr, 0, 0.01)};
    if (style)
        for (auto& d : {P("unit", PK::String, nullptr), P("color", PK::Color, nullptr), P("fill_color", PK::Color, nullptr), P("stroke_color", PK::Color, nullptr),
                        Pf("fill_opacity", nullptr, 0, 1), Pf("stroke_width", nullptr, 0, 20), Pf("stroke_opacity", nullptr, 0, 1)}) ps.push_back(d);
    return ps;
}
static std::function<void(NumberLineOptions&)> number_kwargs(const ParamReader& p, bool style) {
    return [&p, style](NumberLineOptions& o) {
        auto& s = o.number_style;
        if (p.is_set("label_constructor")) {
            s.mob_class = label_class(p.s("label_constructor"));
            if (s.mob_class < 0) throw std::runtime_error("label_constructor=" + p.s("label_constructor") + " is not available in the C++ engine");
        }
        if (p.is_set("include_sign")) o.number_include_sign = p.b("include_sign");
        if (p.is_set("group_with_commas")) o.number_group_with_commas = p.b("group_with_commas");
        if (p.is_set("show_ellipsis")) o.number_show_ellipsis = p.b("show_ellipsis");
        if (p.is_set("include_background_rectangle")) s.background_rectangle = p.b("include_background_rectangle");
        if (p.is_set("digit_buff_per_font_unit")) s.digit_buff = p.f("digit_buff_per_font_unit");
        if (p.is_set("unit_buff_per_font_unit")) s.unit_buff = p.f("unit_buff_per_font_unit");
        if (!style) return;
        if (p.is_set("color")) { o.number_color = p.color("color"); o.has_number_color = true; }
        if (p.is_set("fill_color")) { s.fill_color = p.color("fill_color"); s.has_fill_color = true; }
        if (p.is_set("stroke_color")) { s.stroke_color = p.color("stroke_color"); s.has_stroke_color = true; }
        if (p.is_set("fill_opacity")) s.fill_opacity = p.f("fill_opacity");
        if (p.is_set("stroke_width")) s.stroke_width = p.f("stroke_width");
        if (p.is_set("stroke_opacity")) s.stroke_opacity = p.f("stroke_opacity");
    };
}
static void apply_nl_dict(NumberLineOptions& o, const std::map<std::string, std::string>& cfg, const char* who, BuildCtx* ctx) {
    for (auto& [k, v] : cfg)
        if (!apply_nl_key(o, k, v)) {
            std::string msg = std::string(who) + ": the axis option '" + k + "' is not available in the C++ engine" +
                              (k == "scaling" ? " (only LogBase(...) / LinearBase(...) are known)" : "");
            if (ctx && ctx->warnings) ctx->warnings->push_back(msg);
        }
}
// The NumberLine keyword parameters (the same list serves UnitInterval with its own defaults).
static std::vector<ParamDef> number_line_params(bool unit_interval) {
    std::vector<ParamDef> ps;
    if (unit_interval) ps.push_back(Pf("unit_size", 10.0, 0.5, 14));
    else {
        ps.push_back(P("x_range", PK::FloatList, json::array({-7, 7, 1})));
        ps.push_back(Pf("length", nullptr, 0.5, 14));
        ps.push_back(Pf("unit_size", 1.0, 0.05, 5));
    }
    if (unit_interval) { ps.push_back(Pf("length", nullptr, 0.5, 14)); }
    for (auto& d : {P("include_tip", PK::Bool, false), P("include_ticks", PK::Bool, true), P("include_numbers", PK::Bool, false),
                    Pf("font_size", 36.0, 4, 100), Pv("label_direction", V(DOWN)), Pf("line_to_number_buff", 0.25, 0, 2),
                    P("numbers_to_exclude", PK::FloatList, nullptr), P("numbers_to_include", PK::FloatList, nullptr),
                    Pf("tick_size", 0.1, 0, 1), Pf("longer_tick_multiple", 2.0, 1, 5),
                    P("numbers_with_elongated_ticks", PK::FloatList, nullptr), P("exclude_origin_tick", PK::Bool, false),
                    Pf("tip_width", 0.35, 0.05, 1),
                    Pa("rotation", 0.0), Pf("tip_height", 0.35, 0.05, 1), P("tip_shape", PK::Python, nullptr, "a tip class, e.g. StealthTip"),
                    P("decimal_number_config", PK::Python, nullptr, "e.g. {\"num_decimal_places\": 1}"),
                    P("scaling", PK::Python, nullptr, "LogBase(base=10, custom_labels=True) / LinearBase(scale_factor)"),
                    P("label_constructor", PK::Python, nullptr, "MathTex (the default) / Tex / Text")})
        ps.push_back(d);
    return ps;
}
// _decimal_places_from_step(x_range[2]): of str(step), so [0, 3, 1.0] has one decimal place and [0, 3, 1] none
static int range_decimal_places(const ParamReader& p, const char* name, double step) {
    if (p.is_set(name))
        if (const json& r = p.raw(name); r.is_array() && r.size() > 2 && r[2].is_number_float() && step == std::floor(step) && std::abs(step) < 1e16) return 1;
    return decimal_places_from_step(step);
}
static NumberLineOptions number_line_from_params(const ParamReader& p, BuildCtx& ctx, bool unit_interval) {
    NumberLineOptions o;
    if (unit_interval) {
        o.x_min = 0; o.x_max = 1; o.x_step = 0.1; o.unit_size = 10; o.numbers_with_elongated_ticks = {0, 1}; o.num_decimal_places = 1;
    } else if (p.is_set("x_range")) {
        auto r = p.floats("x_range");
        while (r.size() < 3) r.push_back(1);
        o.x_min = r[0]; o.x_max = r[1]; o.x_step = r[2];
        if (!p.is_set("decimal_number_config")) {  // _decimal_places_from_step
            o.num_decimal_places = range_decimal_places(p, "x_range", r[2]);
        }
    }
    if (p.is_set("length")) o.length = p.f("length");
    if (p.is_set("unit_size")) o.unit_size = p.f("unit_size");
    if (p.is_set("include_tip")) o.include_tip = p.b("include_tip");
    if (p.is_set("include_ticks")) o.include_ticks = p.b("include_ticks");
    if (p.is_set("include_numbers")) o.include_numbers = p.b("include_numbers");
    if (p.is_set("font_size")) o.font_size = p.f("font_size");
    if (p.is_set("label_direction")) o.label_direction = p.vec("label_direction", DOWN);
    if (p.is_set("line_to_number_buff")) o.line_to_number_buff = p.f("line_to_number_buff");
    if (p.is_set("numbers_to_exclude")) o.numbers_to_exclude = p.floats("numbers_to_exclude");
    if (p.is_set("numbers_to_include")) { o.has_numbers_to_include = true; o.numbers_to_include = p.floats("numbers_to_include"); }
    if (p.is_set("tick_size")) o.tick_size = p.f("tick_size");
    if (p.is_set("longer_tick_multiple")) o.longer_tick_multiple = p.f("longer_tick_multiple");
    if (p.is_set("numbers_with_elongated_ticks")) o.numbers_with_elongated_ticks = p.floats("numbers_with_elongated_ticks");
    if (p.is_set("exclude_origin_tick")) o.exclude_origin_tick = p.b("exclude_origin_tick");
    if (p.is_set("tip_width")) o.tip_width = p.f("tip_width");
    if (p.is_set("tip_height")) o.tip_height = p.f("tip_height");
    if (p.is_set("tip_shape")) o.tip_shape = unquote(p.s("tip_shape")) == "None" ? "" : unquote(p.s("tip_shape"));
    if (p.is_set("decimal_number_config")) apply_nl_key(o, "decimal_number_config", p.s("decimal_number_config"));
    if (p.is_set("stroke_width")) o.stroke_width = p.f("stroke_width");
    if (p.is_set("stroke_opacity")) o.stroke_opacity = p.f("stroke_opacity");  // the ticks match the style of the line
    if (p.is_set("color")) o.color = p.color("color");
    else if (p.is_set("stroke_color")) o.color = p.color("stroke_color");
    if (p.is_set("scaling") && !apply_scaling_text(o, p.s("scaling")) && ctx.warnings)
        ctx.warnings->push_back("NumberLine: scaling=" + p.s("scaling") + " is not LogBase(...) / LinearBase(...)");
    if (p.is_set("label_constructor") && !apply_nl_key(o, "label_constructor", p.s("label_constructor")) && ctx.warnings)
        ctx.warnings->push_back("NumberLine: label_constructor=" + p.s("label_constructor") + " is not available in the C++ engine");
    if (p.is_set("rotation")) o.rotation = p.f("rotation");
    return o;
}
// background_line_style / faded_line_style of the planes: {"stroke_color": TEAL, "stroke_width": 4, "stroke_opacity": 0.6}
static void apply_plane_style(PlaneLineStyle& s, const std::map<std::string, std::string>& cfg) {
    for (auto& [k, v] : cfg) {
        if (v == "None") continue;
        if (k == "stroke_color" || k == "color") { s.colors = colors_in(v); if (!s.colors.empty()) { s.color = s.colors[0]; s.has_color = true; } }
        else if (k == "stroke_width") { s.width = eval_number_text(v); s.has_width = true; }
        else if (k == "stroke_opacity") { s.opacity = eval_number_text(v); s.has_opacity = true; }
        else if (k == "fill_color") s.fill_colors = colors_in(v);
        else if (k == "fill_opacity") s.fill_opacity = eval_number_text(v);
        else if (k == "sheen_factor") s.sheen_factor = eval_number_text(v);
        else if (k == "sheen_direction") { s.sheen_direction = eval_vec_text(v); s.has_sheen_direction = true; }
    }
}

static void rescale_to_fit(VMobject& m, double length, int dim, bool stretch);
// ComplexPlane.get_coordinate_labels(*numbers, **kwargs): one group of number mobjects, reals on the x axis and imaginary numbers
// on the y axis; without numbers the ticks of the x axis, then those of the y axis except 0. kwargs["unit"] = "i" is set at the
// first imaginary number and stays for the numbers after it, real ones too (Manim's loop never takes it out again).
static MobPtr complex_plane_labels(VMobject& plane, const std::vector<std::string>& items, const ParamReader& p) {
    auto labels = VGroup();
    Vec3 direction = p.vec("direction");
    bool unit = false;
    auto put = [&](int dim, const std::vector<double>* values) {
        auto* axis = const_cast<VMobject*>(axis_of(plane, dim));
        if (!axis) throw std::runtime_error("get_coordinate_labels needs a PolarPlane or ComplexPlane");
        unit = unit || dim == 1;
        std::vector<double> none, zero = {0};
        auto g = number_line_add_numbers(*axis, values, values || dim == 0 ? &none : &zero, p.f("font_size", -1),
                                         p.is_set("num_decimal_places") ? p.i("num_decimal_places") : -1, unit ? "i" : "",
                                         p.is_set("direction") ? &direction : nullptr, p.f("buff", -1));
        axis->submobjects.pop_back();  // the numbers belong to the group of the plane, not to the axis
        for (auto& m : g->submobjects) labels->add(m);
    };
    if (items.empty()) { put(0, nullptr); put(1, nullptr); }
    for (auto& item : items) {
        ExprValue z;
        try { z = Lambda("lambda t: " + item).call({ExprValue()}); } catch (std::exception&) { throw std::runtime_error("cannot read the number " + item); }
        double re = z.v.x, im = z.is_complex ? z.v.y : 0;
        bool imaginary = std::abs(im) > std::abs(re);
        std::vector<double> value = {imaginary ? im : re};
        put(imaginary ? 1 : 0, &value);
    }
    labels->attrs["part_coordinate_labels"] = 1;
    return labels;
}
// Which numbers of a list are Python floats (2.0, not 2): str() of them keeps the ".0" (BarChart's labels)
static std::vector<bool> python_floats(const json& list) {
    std::vector<bool> out;
    if (list.is_array()) for (auto& x : list) out.push_back(x.is_number_float());
    return out;
}
// Graph / DiGraph constructor arguments -> GraphConfig. add_vertices / add_edges / change_layout read the arguments they share
// with the constructor in the same way (a parameter that is not there is not set).
static GraphConfig graph_config_from(const ParamReader& p, BuildCtx& ctx, bool directed) {
    GraphConfig c;
    c.directed = directed;
    // the items of a list / tuple literal; "" when the text is not one
    auto items_of = [](const std::string& text, std::vector<std::string>& out) {
        std::string t = trimmed(text);
        if (t.size() < 2 || (t[0] != '[' && t[0] != '(') || matching_bracket(t, 0) != t.size() - 1) {
            std::vector<double> numbers;  // list(range(1, 12)), np.arange(5)
            out.clear();
            for (const char* w : {"list(", "tuple("})  // list(range(1, 12)): the sequence itself
                if (t.rfind(w, 0) == 0 && matching_bracket(t, std::strlen(w) - 1) == t.size() - 1) t = trimmed(t.substr(std::strlen(w), t.size() - std::strlen(w) - 1));
            if (t.rfind("range(", 0) == 0 && t.back() == ')') t = "np.arange(" + t.substr(6);
            if (t.find('(') == std::string::npos || !array_value(t, numbers)) return false;
            for (double x : numbers) out.push_back(py_number_repr(x, x != std::floor(x)));
            return true;
        }
        out = top_level_items(t.substr(1, t.size() - 2));
        while (!out.empty() && trimmed(out.back()).empty()) out.pop_back();
        return true;
    };
    std::vector<std::string> vitems, eitems, pair;
    bool tuples = false;  // vertices that are tuples, or computed (1 + 1): read item by item as Manim's keys
    auto computed = [](const std::string& item) {
        const std::string t = trimmed(item);
        return !t.empty() && (t[0] == '(' || (t[0] != '"' && t[0] != '\'' && t.find_first_of("+-*/%", 1) != std::string::npos));
    };
    if (items_of(p.s("vertices"), vitems)) {
        const bool list = trimmed(p.s("vertices"))[0] == '[';
        for (auto& item : vitems) if (!list || computed(item)) tuples = true;
    }
    if (items_of(p.s("edges"), eitems)) {
        for (auto& item : eitems) {
            if (!items_of(item, pair) || pair.size() != 2) { eitems.clear(); break; }
            for (auto& x : pair) if (computed(x)) tuples = true;
        }
    }
    if (tuples && !vitems.empty()) for (auto& item : vitems) c.vertices.push_back(graph_key_name(item));
    else for (auto& row : rows_of(p.s("vertices"))) for (auto& item : row) c.vertices.push_back(item);
    if (tuples && !eitems.empty()) for (auto& item : eitems) { items_of(item, pair); c.edges.push_back({graph_key_name(pair[0]), graph_key_name(pair[1])}); }
    else for (auto& row : rows_of(p.s("edges"))) {
        if (row.size() != 2) throw std::runtime_error("Graph: edges must be pairs, e.g. [(1, 2), (2, 3)]");
        c.edges.push_back({row[0], row[1]});
    }
    auto warn = [&](const std::string& msg) { if (ctx.warnings) ctx.warnings->push_back(msg); };
    auto same = [](const std::string& a, const std::string& b) {
        char *ea = nullptr, *eb = nullptr;
        double x = std::strtod(a.c_str(), &ea), y = std::strtod(b.c_str(), &eb);
        return a == b || (!a.empty() && !b.empty() && *ea == 0 && *eb == 0 && x == y);
    };
    auto is_vertex = [&](const std::string& k) {
        for (auto& v2 : c.vertices) if (same(v2, k)) return true;
        for (auto& e : c.edges) if (same(e.first, k) || same(e.second, k)) return true;  // (add_edges makes the ends that are missing)
        return false;
    };
    auto kwargs_of = [](const std::string& text) {
        GraphKwargs out;
        for (auto& [k, val] : dict_of(text)) out[k] = val;
        return out;
    };
    // labels: True / False, or a dict of label mobjects
    {
        const json& r = p.raw("labels");
        std::string t = r.is_string() ? r.get<std::string>() : "";
        if (r.is_boolean()) c.labels = r.get<bool>();
        else if (t == "True" || t == "true") c.labels = true;
        else if (t.find('{') != std::string::npos) {
            for (auto& [k, val] : dict_of(t)) {
                size_t open = val.find('(');
                std::string ctor = trimmed(val.substr(0, open == std::string::npos ? 0 : open)), text, color;
                size_t q = val.find_first_of("\"'", open == std::string::npos ? 0 : open);
                {   // more than MathTex("a") or Text("a", color=RED): built like any object of the script
                    size_t e = q == std::string::npos ? q : val.find(val[q], q + 1);
                    std::string rest = e == std::string::npos ? "(" : trimmed(val.substr(e + 1));
                    bool plain = q != std::string::npos && trimmed(val.substr(open + 1, q - open - 1)).empty() &&
                                 (rest == ")" || (rest.rfind(", color=", 0) == 0 && rest.find_first_of(",)", 2) == rest.size() - 1));
                    MobPtr m = plain && (ctor == "MathTex" || ctor == "Tex" || ctor == "Text") ? nullptr : ctx.lookup ? ctx.lookup(val) : nullptr;
                    if (!m && !(plain && (ctor == "MathTex" || ctor == "Tex" || ctor == "Text"))) try { m = built_from_expression(val, ctx); } catch (std::exception&) {}
                    if (m) { c.label_built.push_back({k, m}); continue; }
                }
                if (open == std::string::npos || q == std::string::npos || (ctor != "MathTex" && ctor != "Tex" && ctor != "Text")) {
                    warn("Graph: the label of " + k + " must be MathTex(...), Tex(...) or Text(...) with a string; MathTex(\"" + k + "\") is used");
                    c.label_mobjects[k] = {"MathTex", k, ""};
                    continue;
                }
                size_t e = val.find(val[q], q + 1);
                text = val.substr(q + 1, e == std::string::npos ? std::string::npos : e - q - 1);
                size_t col = val.find("color=", e == std::string::npos ? q : e);
                if (col != std::string::npos) {
                    size_t end = val.find_first_of(",)", col);
                    color = unquote(val.substr(col + 6, end == std::string::npos ? std::string::npos : end - col - 6));
                }
                c.label_mobjects[k] = {ctor, text, color};
            }
        }
    }
    c.label_fill_color = p.color("label_fill_color", Color{0, 0, 0, 1});
    c.layout_scale = p.f("layout_scale", 2);
    if (p.is_set("extra_kwargs"))  // layout_scale=(3, 1.5) is no number: the importer keeps it with the other keywords
        for (auto& kw : top_level_split(p.s("extra_kwargs"))) {
            std::string t = trimmed(kw), inner;
            if (t.rfind("layout_scale", 0) != 0 || t.find('=') == std::string::npos) continue;
            t = trimmed(t.substr(t.find('=') + 1));
            if (t.size() < 2 || (t[0] != '(' && t[0] != '[')) continue;
            for (auto& item : top_level_items(t.substr(1, t.size() - 2))) {
                double x = 0;
                if (trimmed(item).empty()) continue;
                c.layout_scale_pair.push_back(trimmed(item) == "None" ? std::nan("") : number_value(live_values(item, ctx, nullptr, ""), x) ? x : std::atof(item.c_str()));
            }
        }
    if (p.is_set("layout_config") && p.s("layout_config") != "None") c.layout_config = kwargs_of(p.s("layout_config"));
    if (p.is_set("partitions") && p.s("partitions") != "None") {
        std::vector<std::string> sides, names;
        const std::string text = p.s("partitions");
        if (text.find('(') != std::string::npos && items_of(text, sides)) {  // [list(range(1, 3)), (3, 4)]
            for (auto& side : sides) if (items_of(side, names)) { c.partitions.emplace_back(); for (auto& n : names) c.partitions.back().push_back(tuples ? graph_key_name(n) : unquote(trimmed(n))); }
        } else c.partitions = rows_of(text);
    }
    if (p.is_set("root_vertex") && p.s("root_vertex") != "None") { c.root_vertex = unquote(p.s("root_vertex")); c.has_root_vertex = true; }
    if (c.layout_config.count("partitions") && c.partitions.empty()) c.partitions = rows_of(c.layout_config["partitions"]);
    if (c.layout_config.count("root_vertex") && !c.has_root_vertex) { c.root_vertex = unquote(c.layout_config["root_vertex"]); c.has_root_vertex = true; }
    {   // vertex_type=Square, edge_type=DashedLine, vertex_mobjects={1: Square()}: parameters of add_vertices / add_edges, further
        // keywords (extra_kwargs) of the constructor. The classes are built from their Python call, like any object of a script.
        std::map<std::string, std::string> more;
        if (p.is_set("extra_kwargs"))
            for (auto& kw : top_level_split(p.s("extra_kwargs"))) {
                size_t eq = kw.find('=');
                if (eq != std::string::npos) more[trimmed(kw.substr(0, eq))] = trimmed(kw.substr(eq + 1));
            }
        auto given = [&](const char* name) {
            for (auto& d : p.defs()) if (d.name == name) return p.is_set(name) && p.s(name) != "None" ? trimmed(p.s(name)) : std::string();
            auto it = more.find(name);
            return it == more.end() || it->second == "None" ? std::string() : it->second;
        };
        c.vertex_type = given("vertex_type");
        c.edge_type = given("edge_type");
        c.make = [](const std::string& type, const GraphKwargs& kwargs, const Vec3* start, const Vec3* end) -> MobPtr {
            auto vec = [](const Vec3& q) { return "[" + py_number_repr(q.x, true) + ", " + py_number_repr(q.y, true) + ", " + py_number_repr(q.z, true) + "]"; };
            std::string call = type + "(";
            if (start && end) call += "start=" + vec(*start) + ", end=" + vec(*end);
            for (auto& [k, val] : kwargs) call += (call.back() == '(' ? "" : ", ") + k + "=" + val;
            BuildCtx local;
            return built_from_expression(call + ")", local);
        };
        std::string mobs = given("vertex_mobjects");
        if (!mobs.empty())
            for (auto& [k, val] : dict_of(mobs)) {
                MobPtr m = ctx.lookup ? ctx.lookup(val) : nullptr;
                if (!m) m = built_from_expression(val, ctx);
                c.vertex_mobjects.push_back({graph_key_name(k), m});
            }
    }
    // vertex_config: the keys that are no vertex are options for all of them
    if (p.is_set("vertex_config") && p.s("vertex_config") != "None") {
        for (auto& [k, val] : dict_of(p.s("vertex_config"))) {
            if (is_vertex(k) && val.find('{') != std::string::npos) c.vertex_config[k] = kwargs_of(val);
            else c.default_vertex_config[k] = val;
        }
    }
    // edge_config: tuples are edges, tip_config the arrow tips, the rest options for all edges
    if (p.is_set("edge_config") && p.s("edge_config") != "None") {
        auto pair_of = [&](const std::string& key, std::pair<std::string, std::string>& out) {
            std::string t = key;
            size_t a = t.find('('), b = t.rfind(')');
            if (a == std::string::npos || b == std::string::npos) return false;
            auto items = std::vector<std::string>();
            std::string cur;
            for (size_t i = a + 1; i < b; ++i) { if (t[i] == ',') { items.push_back(unquote(cur)); cur.clear(); } else cur += t[i]; }
            items.push_back(unquote(cur));
            if (items.size() != 2) return false;
            out = {items[0], items[1]};
            return true;
        };
        for (auto& [k, val] : dict_of(p.s("edge_config"))) {
            std::pair<std::string, std::string> e;
            if (k == "tip_config") c.default_tip_config = kwargs_of(val);
            else if (pair_of(k, e)) {
                GraphKwargs kw = kwargs_of(val);
                auto tip = kw.find("tip_config");
                if (tip != kw.end()) { c.tip_config[e] = kwargs_of(tip->second); kw.erase(tip); }
                c.edge_config[e] = kw;
            } else c.default_edge_config[k] = val;
        }
        for (auto& [e, kw] : c.edge_config) if (!c.tip_config.count(e)) c.tip_config[e] = c.default_tip_config;
    }
    std::string layout = p.s("layout", "\"spring\"");
    if (layout.find('{') != std::string::npos) {
        for (auto& [k, val] : dict_of(layout)) {
            Vec3 at;
            try { at = eval_vec_text(val); }
            catch (std::exception&) {
                auto xs = numbers_in(val);
                if (xs.size() < 2) throw std::runtime_error("Graph: the position of " + k + " must be [x, y, z] or a point such as LEFT or UP + RIGHT");
                at = Vec3{xs[0], xs[1], xs.size() > 2 ? xs[2] : 0};
            }
            c.positions.push_back({k, at});
        }
    } else {
        size_t a = layout.find_first_not_of(" \"'"), b = layout.find_last_not_of(" \"'");
        c.layout = a == std::string::npos ? "spring" : layout.substr(a, b - a + 1);
    }
    return c;
}

// add_vertices / add_edges / remove_* / change_layout: the call as a GraphConfig. The *args are joined into the list text the
// constructor takes, `positions` is the layout dict.
static GraphConfig graph_call_config(const ParamReader& p, BuildCtx& c, bool directed, const std::string& vertices, const std::string& edges) {
    json vals = p.values();
    auto join = [&](const char* name) {
        std::string s = "[";
        const json& r = p.raw(name);
        if (r.is_array()) for (auto& x : r) s += (s.size() > 1 ? ", " : "") + (x.is_string() ? x.get<std::string>() : x.dump());
        return s + "]";
    };
    vals["vertices"] = vertices.empty() ? "[]" : join(vertices.c_str());
    vals["edges"] = edges.empty() ? "[]" : join(edges.c_str());
    std::vector<ParamDef> defs = p.defs();
    if (std::any_of(defs.begin(), defs.end(), [](const ParamDef& d) { return d.name == "positions"; })) {  // (change_layout has `layout` itself)
        if (p.is_set("positions")) vals["layout"] = p.s("positions");
        else vals.erase("layout");
    }
    ParamReader q(defs, vals);
    return graph_config_from(q, c, directed);
}

static std::vector<MobjectDef> native_mobjects() {
    std::vector<MobjectDef> v;
    auto vertices = P("vertices", PK::PointList, json::array({V({-1, -1, 0}), V({1, -1, 0}), V({0, 1, 0})}));
    vertices.positional = vertices.variadic = true;

    v.push_back(M("Circle", "Geometry", {Pf("radius", 1.0, 0.01, 8), Pv("arc_center", V(ORIGIN)), Pi("num_components", 9, 2, 40)},
                  [](auto& p, auto&) { auto m = Circle(p.f("radius", 1), p.i("num_components", 9)); m->shift(p.vec("arc_center")); return m; }, "A circle."));
    v.push_back(M("Circle.from_three_points", "Geometry", {pos(Pv("p1", V(LEFT))), pos(Pv("p2", V(UP))), pos(Pv("p3", V(RIGHT))), Pi("num_components", 9, 2, 40)},
                  [](auto& p, auto&) {  // the centre is where the perpendicular bisectors of p1 p2 and p2 p3 meet
                      Vec3 a = p.vec("p1"), b = p.vec("p2"), c = p.vec("p3");
                      double d = 2 * (a.x * (b.y - c.y) + b.x * (c.y - a.y) + c.x * (a.y - b.y));
                      if (std::abs(d) < 1e-12) throw std::runtime_error("Circle.from_three_points: the points are on one line");
                      double a2 = a.x * a.x + a.y * a.y, b2 = b.x * b.x + b.y * b.y, c2 = c.x * c.x + c.y * c.y;
                      Vec3 centre{(a2 * (b.y - c.y) + b2 * (c.y - a.y) + c2 * (a.y - b.y)) / d,
                                  (a2 * (c.x - b.x) + b2 * (a.x - c.x) + c2 * (b.x - a.x)) / d, 0};
                      auto m = Circle((a - centre).norm(), p.i("num_components", 9));
                      m->shift(centre);
                      return m;
                  }, "Circle.from_three_points(p1, p2, p3): the circle through the three points."));
    v.push_back(M("Dot", "Geometry", {Pv("point", V(ORIGIN)), Pf("radius", 0.08, 0.005, 1), Pi("num_components", 9, 2, 40)},
                  [](auto& p, auto&) { return Dot(p.vec("point"), p.f("radius"), p.i("num_components", 9)); }, "A small filled circle."));
    v.push_back(M("Ellipse", "Geometry", {Pf("width", 2.0, 0.01, 14), Pf("height", 1.0, 0.01, 8), Pv("arc_center", V(ORIGIN)), Pi("num_components", 9, 2, 40)},
                  [](auto& p, auto&) { auto m = Ellipse(p.f("width"), p.f("height"), p.i("num_components", 9)); m->shift(p.vec("arc_center")); return m; }));
    v.push_back(M("Arc", "Geometry",
                  {Pf("radius", 1.0, 0.01, 8), Pa("start_angle", 0.0), Pa("angle", TAU / 4), Pi("num_components", 9, 2, 40),
                   Pv("arc_center", V(ORIGIN))},
                  [](auto& p, auto&) { return Arc(p.f("radius"), p.f("start_angle"), p.f("angle"), p.i("num_components"), p.vec("arc_center")); }));
    v.push_back(M("Annulus", "Geometry", {Pf("inner_radius", 1.0, 0, 8), Pf("outer_radius", 2.0, 0, 8), Pv("arc_center", V(ORIGIN))},
                  [](auto& p, auto&) { auto m = Annulus(p.f("inner_radius"), p.f("outer_radius")); m->shift(p.vec("arc_center")); return m; }));
    v.push_back(M("Sector", "Geometry", {Pf("radius", 1.0, 0.01, 8), Pa("start_angle", 0.0), Pa("angle", TAU / 4), Pv("arc_center", V(ORIGIN))},
                  [](auto& p, auto&) { auto m = Sector(p.f("radius"), p.f("start_angle"), p.f("angle")); m->shift(p.vec("arc_center")); return m; }));
    v.push_back(M("Square", "Geometry", {Pf("side_length", 2.0, 0.01, 8), Pf("grid_xstep", nullptr, 0, 8), Pf("grid_ystep", nullptr, 0, 8)},
                  [](auto& p, auto&) { return Square(p.f("side_length"), p.f("grid_xstep"), p.f("grid_ystep")); }));
    // (the order is Manim's, for arguments without a name: Rectangle(color, height, width, grid_xstep, grid_ystep))
    v.push_back(M("Rectangle", "Geometry", {P("color", PK::Color, nullptr, "Sets fill and stroke colour"), Pf("height", 2.0, 0.01, 8), Pf("width", 4.0, 0.01, 14), Pf("grid_xstep", nullptr, 0, 8), Pf("grid_ystep", nullptr, 0, 8)},
                  [](auto& p, auto&) { return Rectangle(p.f("width"), p.f("height"), p.f("grid_xstep"), p.f("grid_ystep")); }));
    v.push_back(M("RoundedRectangle", "Geometry",
                  {[] { auto r = Pf("corner_radius", 0.5, -4, 4); r.or_list = true; return r; }(), Pf("width", 4.0, 0.01, 14), Pf("height", 2.0, 0.01, 8),
                   Pf("grid_xstep", nullptr, 0, 8), Pf("grid_ystep", nullptr, 0, 8)},
                  [](auto& p, auto&) {  // RoundedRectangle(corner_radius: float | list[float] = 0.5, **kwargs): the rest is Rectangle's
                      bool list = p.raw("corner_radius").is_array();
                      auto r = RoundedRectangle(p.f("width"), p.f("height"), list ? p.floats("corner_radius") : std::vector<double>{p.f("corner_radius", 0.5)}, list,
                                                p.f("grid_xstep"), p.f("grid_ystep"));
                      if (!list) r->attrs["rect_corner_radius"] = p.f("corner_radius", 0.5);
                      return r;
                  }));
    v.push_back(M("Triangle", "Geometry", {Pf("radius", 1.0, 0.01, 8), Pa("start_angle", nullptr)},
                  [](auto& p, auto&) { return Triangle(p.f("radius"), p.is_set("start_angle") ? p.f("start_angle") : -1e9); }));
    v.push_back(M("RegularPolygon", "Geometry", {Pi("n", 6, 3, 20), Pf("radius", 1.0, 0.01, 8), Pa("start_angle", nullptr)},
                  [](auto& p, auto&) { return RegularPolygon(p.i("n"), p.f("radius"), p.is_set("start_angle") ? p.f("start_angle") : -1e9); }));
    v.push_back(M("Star", "Geometry",
                  {Pi("n", 5, 3, 20), Pf("outer_radius", 1.0, 0.01, 8), Pf("inner_radius", nullptr, 0, 8),
                   Pf("density", 2, 1, 10), Pa("start_angle", TAU / 4)},
                  [](auto& p, auto&) {
                      return Star(p.i("n"), p.f("outer_radius"), p.f("inner_radius", -1), p.f("density"), p.f("start_angle"), p.is_set("inner_radius"));
                  }));
    v.push_back(M("Polygon", "Geometry", {vertices}, [](auto& p, auto&) { return Polygon(p.points("vertices")); }));
    // start / end of a Line: a point, or a mobject (its boundary point towards the other end, Line._set_start_and_end_attrs)
    auto Pend = [](const char* n, const Vec3& def) { auto q = Pmp(n); q.positional = false; q.required = false; q.def = V(def); return q; };
    auto arrow_params = [Pend](bool with_ends) {
        std::vector<ParamDef> ps;
        if (with_ends) { ps.push_back(Pend("start", LEFT)); ps.push_back(Pend("end", RIGHT)); }
        ps.push_back(Pf("buff", 0.25, 0, 2));
        ps.push_back(Pf("stroke_width", 6.0, 0, 20));
        ps.push_back(Pf("max_tip_length_to_length_ratio", 0.25, 0, 1));
        ps.push_back(Pf("max_stroke_width_to_length_ratio", 5.0, 0, 20));
        ps.push_back(Pf("tip_length", 0.35, 0.01, 2));
        ps.push_back(P("tip_shape", PK::Python, nullptr, "a tip class, e.g. ArrowCircleFilledTip or StealthTip"));
        ps.push_back(P("tip_style", PK::Python, nullptr, "style of the tip, e.g. {'fill_opacity': 0, 'stroke_width': 3}"));
        ps.push_back(Pa("path_arc", 0.0));
        return ps;
    };
    auto Ptip_style = P("tip_style", PK::Python, nullptr, "style of the tips that add_tip() makes, e.g. {'fill_opacity': 0, 'stroke_width': 3}");
    v.push_back(M("Line", "Geometry", {Pend("start", LEFT), Pend("end", RIGHT), Pf("buff", 0.0, 0, 2), Pa("path_arc", 0.0),
                                       Pf("tip_length", 0.35, 0.01, 2), Ptip_style},
                  [](auto& p, BuildCtx& c) {
                      Vec3 s, e;
                      line_endpoints(p, c, s, e);
                      auto m = Line(s, e, p.f("buff"), p.f("path_arc"));
                      keep_tip_config(*m, p);
                      return m;
                  }));
    v.push_back(M("DashedLine", "Geometry",
                  {Pend("start", LEFT), Pend("end", RIGHT), Pf("dash_length", 0.05, 0.01, 1), Pf("dashed_ratio", 0.5, 0.05, 1),
                   Pf("buff", 0.0, 0, 2), Pa("path_arc", 0.0), Pf("tip_length", 0.35, 0.01, 2), Ptip_style},
                  [](auto& p, BuildCtx& c) {
                      Vec3 s, e;
                      line_endpoints(p, c, s, e);
                      auto m = DashedLine(s, e, p.f("dash_length"), p.f("dashed_ratio"), p.f("buff"), p.f("path_arc"));
                      keep_tip_config(*m, p);
                      return m;
                  }));
    v.push_back(M("Arrow", "Geometry", arrow_params(true),
                  [](auto& p, BuildCtx& c) {
                      Vec3 s, e;
                      line_endpoints(p, c, s, e);
                      auto m = Arrow(s, e, p.f("buff"), p.f("stroke_width"), p.f("max_tip_length_to_length_ratio"),
                                     p.f("max_stroke_width_to_length_ratio"), p.f("tip_length"), false, p.s("tip_shape"), "",
                                     p.f("path_arc"), tip_style_of(p));
                      keep_tip_config(*m, p);
                      return m;
                  }));
    {
        auto ps = arrow_params(true);
        ps.push_back(P("tip_shape_end", PK::Python, nullptr, "tip class at the end (same as tip_shape)"));
        ps.push_back(P("tip_shape_start", PK::Python, nullptr, "tip class at the start"));
        v.push_back(M("DoubleArrow", "Geometry", ps, [](auto& p, BuildCtx& c) {
            Vec3 s, e;
            line_endpoints(p, c, s, e);
            std::string end_shape = p.is_set("tip_shape_end") ? p.s("tip_shape_end") : p.s("tip_shape");
            auto m = Arrow(s, e, p.f("buff"), p.f("stroke_width"), p.f("max_tip_length_to_length_ratio"),
                           p.f("max_stroke_width_to_length_ratio"), p.f("tip_length"), true, end_shape, p.s("tip_shape_start"),
                           p.f("path_arc"), tip_style_of(p));
            keep_tip_config(*m, p);
            return m;
        }));
    }
    {
        auto ps = arrow_params(false);
        for (auto& q : ps) if (q.name == "buff") q.def = 0.0;
        ps.insert(ps.begin(), Pv("direction", V(RIGHT)));
        v.push_back(M("Vector", "Geometry", ps, [](auto& p, auto&) {
            auto m = Arrow(ORIGIN, p.vec("direction"), p.f("buff"), p.f("stroke_width"), p.f("max_tip_length_to_length_ratio"),
                           p.f("max_stroke_width_to_length_ratio"), p.f("tip_length"), false, p.s("tip_shape"), "",
                           p.f("path_arc"), tip_style_of(p));
            m->type_name = "Vector";
            keep_tip_config(*m, p);
            return m;
        }));
    }
    {
        auto t = P("text", PK::String, "Hello"); t.positional = true; t.required = true;
        v.push_back(M("Text", "Text",
                      {t, Pf("font_size", 48.0, 4, 200), P("font", PK::String, ""),
                       Pe("weight", "NORMAL", {"NORMAL", "BOLD", "LIGHT", "THIN", "SEMIBOLD", "HEAVY", "ULTRALIGHT", "SEMILIGHT", "BOOK", "MEDIUM",
                                               "ULTRABOLD", "ULTRAHEAVY"}),
                       Pe("slant", "NORMAL", {"NORMAL", "ITALIC", "OBLIQUE"}), Pf("line_spacing", -1.0, -1, 3),
                       P("disable_ligatures", PK::Bool, false), Pi("tab_width", 4, 0, 16),
                       P("t2c", PK::Python, nullptr, "colour of words / [a:b] slices, e.g. {\"world\": RED}"),
                       P("t2f", PK::Python, nullptr, "font of words, e.g. {\"world\": \"Arial\"}"),
                       P("t2g", PK::Python, nullptr, "gradient of words, e.g. {\"world\": [RED, BLUE]}"),
                       P("t2s", PK::Python, nullptr, "slant of words, e.g. {\"world\": ITALIC}"),
                       P("t2w", PK::Python, nullptr, "weight of words, e.g. {\"world\": BOLD}"),
                       P("gradient", PK::Python, nullptr, "a list of colours over the whole text"),
                       Pf("height", nullptr, 0.01, 30), Pf("width", nullptr, 0.01, 30), P("should_center", PK::Bool, true)},
                      [](auto& p, auto&) {
                          TextOptions o = text_options_of(p);
                          return Text(p.s("text"), p.f("font_size"), p.s("font"), p.s("weight"), p.s("slant"), p.f("line_spacing", -1), o);
                      },
                      "Text rendered with Pango, like Manim's Text."));
    }
    {
        auto t = P("text", PK::String, "<b>Bold</b> and <span foreground=\"#58C4DD\">blue</span>"); t.positional = true; t.required = true;
        v.push_back(M("MarkupText", "Text",
                      {t, Pf("font_size", 48.0, 4, 200), P("font", PK::String, ""),
                       Pe("weight", "NORMAL", {"NORMAL", "BOLD", "LIGHT", "THIN", "SEMIBOLD", "HEAVY", "ULTRALIGHT", "SEMILIGHT", "BOOK", "MEDIUM",
                                               "ULTRABOLD", "ULTRAHEAVY"}),
                       Pe("slant", "NORMAL", {"NORMAL", "ITALIC", "OBLIQUE"}), P("justify", PK::Bool, false),
                       Pf("line_spacing", -1.0, -1, 3), P("gradient", PK::Python, nullptr, "a list of colours over the whole text"),
                       Pf("height", nullptr, 0.01, 30), Pf("width", nullptr, 0.01, 30), P("should_center", PK::Bool, true),
                       P("disable_ligatures", PK::Bool, false)},
                      [](auto& p, auto&) {
                          return MarkupText(p.s("text"), p.f("font_size", 48), p.s("font"), p.s("weight"), p.s("slant"),
                                            p.is_set("color") ? p.color("color") : Color{1, 1, 1, 1}, p.b("justify"), p.f("line_spacing", -1),
                                            python_set(p, "gradient") ? colors_in(p.s("gradient")) : std::vector<Color>{},
                                            p.is_set("height") ? p.f("height") : -1, p.is_set("width") ? p.f("width") : -1, p.b("should_center", true), p.b("disable_ligatures"));
                      }, "Text with Pango markup: <b>, <i>, <u>, <span foreground=...>, <sub>, <gradient from=... to=...>."));
    }
    v.push_back(M("NumberLine", "Coordinate systems", number_line_params(false),
                  [](auto& p, BuildCtx& c) { return NumberLine(number_line_from_params(p, c, false)); }));
    v.push_back(M("UnitInterval", "Coordinate systems", number_line_params(true),
                  [](auto& p, BuildCtx& c) { return UnitInterval(number_line_from_params(p, c, true)); }));
    v.push_back(M("Axes", "Coordinate systems",
                  {P("x_range", PK::FloatList, json::array({-7, 7, 1})), P("y_range", PK::FloatList, json::array({-4, 4, 1})),
                   Pf("x_length", 12.0, 0.5, 14), Pf("y_length", 6.0, 0.5, 8), P("tips", PK::Bool, true),
                   P("axis_config", PK::Python, nullptr, "e.g. {\"include_numbers\": True, \"font_size\": 24, \"color\": BLUE}"),
                   P("x_axis_config", PK::Python, nullptr), P("y_axis_config", PK::Python, nullptr)},
                  [](auto& p, BuildCtx& c) {
                      auto xr = p.floats("x_range"), yr = p.floats("y_range");
                      while (xr.size() < 3) xr.push_back(1);
                      while (yr.size() < 3) yr.push_back(1);
                      NumberLineOptions o[2];
                      for (int axis = 0; axis < 2; ++axis) {
                          auto& r = axis == 0 ? xr : yr;
                          o[axis].x_min = r[0]; o[axis].x_max = r[1]; o[axis].x_step = r[2];
                          const char* ln = axis == 0 ? "x_length" : "y_length";
                          // x_length=None: NumberLine(length=None) keeps its unit_size (1)
                          bool none_length = p.values().is_object() && p.values().contains(ln) && p.values()[ln].is_null();
                          o[axis].length = none_length ? -1 : p.f(ln);
                          o[axis].include_tip = p.b("tips");
                          o[axis].numbers_to_exclude = {0};
                          if (axis == 1) { o[axis].rotation = PI / 2; o[axis].label_direction = LEFT; }
                          o[axis].num_decimal_places = range_decimal_places(p, axis == 0 ? "x_range" : "y_range", r[2]);
                          if (p.is_set("axis_config")) apply_nl_dict(o[axis], dict_of(p.s("axis_config")), "Axes", &c);
                          const char* own = axis == 0 ? "x_axis_config" : "y_axis_config";
                          if (p.is_set(own)) apply_nl_dict(o[axis], dict_of(p.s(own)), "Axes", &c);
                          // the origin tick is removed for a LinearBase scale only (the "0" of a LogBase is 10^0)
                          o[axis].exclude_origin_tick = o[axis].scale_base <= 0;
                      }
                      return Axes(o[0], o[1]);
                  }));
    v.push_back(M("NumberPlane", "Coordinate systems",
                  {P("x_range", PK::FloatList, json::array({-7.111111111111111, 7.111111111111111, 1})),
                   P("y_range", PK::FloatList, json::array({-4, 4, 1})), Pf("x_length", nullptr, 0.5, 14),
                   Pf("y_length", nullptr, 0.5, 8),
                   P("background_line_style", PK::Python, nullptr, "e.g. {\"stroke_color\": TEAL, \"stroke_width\": 4, \"stroke_opacity\": 0.6}"),
                   P("faded_line_style", PK::Python, nullptr, "the style of the faded lines (default: the background style, halved)"),
                   Pi("faded_line_ratio", 1, 0, 10), P("axis_config", PK::Python, nullptr), P("x_axis_config", PK::Python, nullptr),
                   P("y_axis_config", PK::Python, nullptr)},
                  [](auto& p, BuildCtx& c) {
                      NumberPlaneOptions o;
                      auto xr = p.floats("x_range"), yr = p.floats("y_range");
                      // x_range=None is passed on to Axes: [round(-frame_x_radius), round(frame_x_radius), 1.0]
                      auto none = [&](const char* n) { return p.values().is_object() && p.values().contains(n) && p.values()[n].is_null(); };
                      if (none("x_range")) xr = {-7, 7, 1};
                      if (none("y_range")) yr = {-4, 4, 1};
                      while (xr.size() < 3) xr.push_back(1);
                      while (yr.size() < 3) yr.push_back(1);
                      o.x.x_min = xr[0]; o.x.x_max = xr[1]; o.x.x_step = xr[2];
                      o.y.x_min = yr[0]; o.y.x_max = yr[1]; o.y.x_step = yr[2];
                      o.x.length = p.f("x_length", -1);
                      o.y.length = p.f("y_length", -1);
                      for (auto* a : {&o.x, &o.y}) {
                          a->num_decimal_places = range_decimal_places(p, a == &o.x ? "x_range" : "y_range", a->x_step);
                          if (p.is_set("axis_config")) apply_nl_dict(*a, dict_of(p.s("axis_config")), "NumberPlane", &c);
                          const char* own = a == &o.x ? "x_axis_config" : "y_axis_config";
                          if (p.is_set(own)) apply_nl_dict(*a, dict_of(p.s(own)), "NumberPlane", &c);
                          a->exclude_origin_tick = a->scale_base <= 0;  // (as in Axes: the "0" of a LogBase is 10^0)
                      }
                      if (p.is_set("background_line_style")) apply_plane_style(o.background, dict_of(p.s("background_line_style")));
                      if (p.is_set("faded_line_style")) {
                          o.faded = PlaneLineStyle();  // only the given keys: the lines are Line(), white and 4 wide
                          o.faded.has_color = o.faded.has_width = o.faded.has_opacity = false;
                          apply_plane_style(o.faded, dict_of(p.s("faded_line_style")));
                      } else o.faded = o.background.halved();
                      o.faded_line_ratio = p.i("faded_line_ratio", 1);
                      return NumberPlane(o);
                  }));
    // A class that is built exactly like another one (ComplexPlane is a NumberPlane, Group a VGroup).
    auto alias = [&v](const std::string& name, const std::string& of) {
        for (auto& d : v)
            if (d.name == of) {
                MobjectDef a = d;
                a.name = name;
                a.doc.clear();
                auto build = d.build;
                a.build = [build, name](const ParamReader& p, BuildCtx& ctx) {
                    auto m = build(p, ctx);
                    if (m) m->type_name = name;
                    return m;
                };
                v.push_back(a);
                return;
            }
    };
    alias("ComplexPlane", "NumberPlane");
    {
        auto mobs = P("mobjects", PK::MobjectList, json::array());
        mobs.positional = mobs.variadic = true;
        v.push_back(M("VGroup", "Groups", {mobs}, [](auto& p, BuildCtx& ctx) {
            auto g = VGroup();
            for (auto& id : p.strings("mobjects"))
                if (auto m = ctx.lookup(id)) {  // Mobject.add: a mobject is a member once, where it was given last (remove_list_redundancies)
                    auto& subs = g->submobjects;
                    subs.erase(std::remove(subs.begin(), subs.end(), m), subs.end());
                    g->add(m);
                }
            return g;
        }, "Groups other objects; animating the group animates its members."));
        alias("Group", "VGroup");
    }
    {
        auto mobs = [] { auto m = P("mobjects", PK::MobjectList, json::array()); m.positional = m.variadic = true; return m; };
        auto buff = [](double d) { auto b = Pf("buff", d, 0, 2); b.or_list = true; return b; };
        // the objects the rectangle surrounds: Group(*mobjects) (a saved project may still have the single "mobject")
        auto group = [](const ParamReader& p, BuildCtx& ctx) -> MobPtr {
            std::vector<MobPtr> list;
            for (auto& id : p.strings("mobjects")) if (auto m = ctx.lookup(id)) list.push_back(m);
            if (list.empty() && !p.s("mobject").empty()) if (auto m = ctx.lookup(p.s("mobject"))) list.push_back(m);
            if (list.empty() && p.strings("mobjects").empty() && p.s("mobject").empty()) return VGroup();  // no mobjects: Group(), a point at the origin
            if (list.empty()) return nullptr;
            return list.size() == 1 ? list[0] : VGroup(list);
        };
        // corner_radius (a number or a list) and the grid steps go on to RoundedRectangle / Rectangle through **kwargs
        auto radius = [] { auto r = Pf("corner_radius", 0.0, 0, 2); r.or_list = true; return r; };
        auto extras = [](const ParamReader& p) {
            RectangleExtras x;
            x.radius_is_list = p.raw("corner_radius").is_array();
            x.corner_radius = x.radius_is_list ? p.floats("corner_radius") : std::vector<double>{p.f("corner_radius")};
            x.grid_xstep = p.f("grid_xstep"); x.grid_ystep = p.f("grid_ystep");
            return x;
        };
        v.push_back(M("SurroundingRectangle", "Shape matchers", {mobs(), buff(0.1), radius(), Pf("grid_xstep", nullptr, 0, 8), Pf("grid_ystep", nullptr, 0, 8)},
                      [group, extras](auto& p, BuildCtx& ctx) -> MobPtr {
                          auto m = group(p, ctx);
                          auto b = p.pair("buff", 0.1);
                          auto x = extras(p);
                          auto r = m ? SurroundingRectangle(*m, b.first, b.second, 0, &x) : nullptr;
                          if (r && !x.radius_is_list) r->attrs["rect_corner_radius"] = x.corner_radius[0];
                          if (r && !p.raw("buff").is_array()) r->attrs["rect_buff"] = b.first;
                          return r;
                      }));
        v.push_back(M("BackgroundRectangle", "Shape matchers", {mobs(), buff(0.0), Pf("fill_opacity", 0.75, 0, 1), radius(), Pf("grid_xstep", nullptr, 0, 8), Pf("grid_ystep", nullptr, 0, 8)},
                      [group, extras](auto& p, BuildCtx& ctx) -> MobPtr {
                          auto m = group(p, ctx);
                          auto b = p.pair("buff", 0.0);
                          auto x = extras(p);
                          auto r = m ? BackgroundRectangle(*m, b.first, b.second, p.f("fill_opacity"), 0, &x) : nullptr;
                          if (r && !x.radius_is_list) r->attrs["rect_corner_radius"] = x.corner_radius[0];
                          if (r && !p.raw("buff").is_array()) r->attrs["rect_buff"] = b.first;
                          return r;
                      }));
    }
    v.push_back(M("Underline", "Shape matchers", {Pm("mobject"), Pf("buff", 0.1, 0, 2)},
                  [](auto& p, BuildCtx& ctx) -> MobPtr {
                      auto m = ctx.lookup(p.s("mobject"));
                      return m ? Underline(*m, p.f("buff")) : nullptr;
                  }));
    // matrix.py get_det_text: det ( matrix ) [= determinant] around an existing matrix
    v.push_back(M("get_det_text", "Matrices", {Pm("matrix"), P("determinant", PK::String, nullptr), P("background_rect", PK::Bool, false),
                                               Pf("initial_scale_factor", 2.0, 0.1, 10)},
                  [](auto& p, BuildCtx& ctx) -> MobPtr {
                      auto mat = ctx.lookup(p.s("matrix"));
                      if (!mat) return nullptr;
                      double f = p.f("initial_scale_factor", 2.0);
                      auto parens = MathTex({"(", ")"});
                      parens->scale(f);
                      parens->stretch_to_fit(mat->height(), 1);
                      if (parens->submobjects.size() < 2) throw std::runtime_error("get_det_text: the parentheses did not split");
                      auto l = parens->submobjects[0], r = parens->submobjects[1];
                      l->next_to(*mat, LEFT, 0.1);
                      r->next_to(*mat, RIGHT, 0.1);
                      auto det = Tex({"det"});
                      det->scale(f);
                      det->next_to(*l, LEFT, 0.1);
                      if (p.b("background_rect")) det->submobjects.insert(det->submobjects.begin(), BackgroundRectangle(*det, 0, 0.75));
                      auto g = VMobject::make("VGroup");
                      g->add(det); g->add(l); g->add(r);
                      std::string d = p.s("determinant");
                      if (!d.empty()) {
                          auto eq = MathTex({"="});
                          eq->next_to(*r, RIGHT, 0.1);
                          auto res = MathTex({d});
                          res->next_to(*eq, RIGHT, 0.2);
                          g->add(eq); g->add(res);
                      }
                      return g;
                  }, "get_det_text(matrix, determinant=3): det ( ) around a matrix."));
    // utils/debug.py index_labels: an Integer with the index of every submobject, on top of it
    v.push_back(M("index_labels", "Shape matchers", {Pm("mobject"), Pf("label_height", 0.15, 0.01, 2), Pf("background_stroke_width", 5.0, 0, 20)},
                  [](auto& p, BuildCtx& ctx) -> MobPtr {
                      auto m = ctx.lookup(p.s("mobject"));
                      if (!m) return nullptr;
                      auto g = VMobject::make("VGroup");
                      for (size_t n = 0; n < m->submobjects.size(); ++n) {
                          auto label = Integer((double)n);
                          for (auto* x : label->family()) { x->background_stroke_color = Color{0, 0, 0, 1}; x->background_stroke_width = p.f("background_stroke_width", 5); }
                          if (label->height() > 0) label->scale(p.f("label_height", 0.15) / label->height());
                          label->move_to(m->submobjects[n]->get_center());
                          g->add(label);
                      }
                      return g;
                  }, "index_labels(mobject): the index of every submobject."));
    // Cross(mobject, stroke_color=RED, stroke_width=6, scale_factor=1, **kwargs): the keywords style the VGroup itself (the
    // lines are added afterwards), then set_stroke(color=stroke_color, width=stroke_width) reaches the lines
    v.push_back(M("Cross", "Shape matchers", {[] { auto m = Pm("mobject"); m.required = false; m.def = nullptr; return m; }(),
                                              P("stroke_color", PK::Color, nullptr), Pf("stroke_width", 6.0, 0, 20), Pf("scale_factor", 1.0, 0.1, 3)},
                  [](auto& p, BuildCtx& ctx) -> MobPtr {
                      auto m = ctx.lookup(p.s("mobject"));
                      auto x = Cross(m.get(), p.f("stroke_width"), p.f("scale_factor"));
                      if (p.is_set("stroke_color"))
                          for (auto* n : x->family()) { n->stroke_gradient.clear(); set_stroke_node(*n, p.colors("stroke_color"), false, 0, false, 0, false); }
                      return x;
                  }));
    {
        auto s = Pv("start", V(LEFT)); s.positional = true;
        auto e = Pv("end", V(RIGHT)); e.positional = true;
        v.push_back(M("ArcBetweenPoints", "Geometry", {s, e, Pa("angle", TAU / 4), Pf("radius", nullptr, -8, 8, "Overrides the angle"), Pi("num_components", 9, 2, 40)},
                      [](auto& p, auto&) {
                          Vec3 a = p.vec("start"), b = p.vec("end");
                          double angle = p.f("angle");
                          if (p.is_set("radius")) {
                              if (std::abs(p.f("radius")) < (a - b).norm() / 2) throw std::runtime_error("ArcBetweenPoints called with a radius that is smaller than half the distance between the points.");
                              angle = arc_angle_for_radius(a, b, p.f("radius"), angle);
                          }
                          return ArcBetweenPoints(a, b, angle, p.i("num_components", 9));
                      }));
        auto s2 = Pv("start_point", V(LEFT)); s2.positional = true;
        auto e2 = Pv("end_point", V(RIGHT)); e2.positional = true;
        auto curved = [s2, e2](bool both) {
            std::vector<ParamDef> ps = {s2, e2, Pa("angle", TAU / 4), Pf("radius", nullptr, -8, 8, "Overrides the angle"),
                                        Pf("tip_length", 0.35, 0.01, 2), P("tip_style", PK::Python, nullptr, "style of the tip, e.g. {'fill_opacity': 0}")};
            if (both) {
                ps.push_back(P("tip_shape_end", PK::Python, nullptr, "tip class at the end (same as tip_shape)"));
                ps.push_back(P("tip_shape_start", PK::Python, nullptr, "tip class at the start"));
            }
            ps.push_back(P("tip_shape", PK::Python, nullptr, "a tip class, e.g. ArrowCircleFilledTip or StealthTip"));
            ps.push_back(Pi("num_components", 9, 2, 40));
            return ps;
        };
        auto build_curved = [](bool both) {
            return [both](const ParamReader& p, BuildCtx&) {
                Vec3 a = p.vec("start_point"), b = p.vec("end_point");
                double angle = p.f("angle");
                if (p.is_set("radius")) {
                    if (std::abs(p.f("radius")) < (a - b).norm() / 2) throw std::runtime_error("ArcBetweenPoints called with a radius that is smaller than half the distance between the points.");
                    angle = arc_angle_for_radius(a, b, p.f("radius"), angle);
                }
                std::string end_shape = p.is_set("tip_shape_end") ? p.s("tip_shape_end") : p.s("tip_shape");
                return CurvedArrow(a, b, angle, both, p.f("tip_length"), end_shape, both ? p.s("tip_shape_start") : "", tip_style_of(p), p.i("num_components", 9));
            };
        };
        v.push_back(M("CurvedArrow", "Geometry", curved(false), build_curved(false)));
        v.push_back(M("CurvedDoubleArrow", "Geometry", curved(true), build_curved(true)));
    }

    // ---- more geometry
    v.push_back(M("AnnularSector", "Geometry",
                  {Pf("inner_radius", 1.0, 0, 8), Pf("outer_radius", 2.0, 0, 8), Pa("angle", TAU / 4), Pa("start_angle", 0.0), Pv("arc_center", V(ORIGIN))},
                  [](auto& p, auto&) {
                      auto m = AnnularSector(p.f("inner_radius"), p.f("outer_radius"), p.f("angle"), p.f("start_angle"));
                      m->shift(p.vec("arc_center"));
                      return m;
                  }));
    v.push_back(M("AnnotationDot", "Geometry", {Pv("point", V(ORIGIN)), Pf("radius", 0.08 * 1.3, 0.005, 1), Pf("stroke_width", 5.0, 0, 20), Pi("num_components", 9, 2, 40)},
                  [](auto& p, auto&) { return AnnotationDot(p.vec("point"), p.f("radius"), p.f("stroke_width"), p.i("num_components", 9)); },
                  "A dot with a border, for annotating points."));
    v.push_back(M("CubicBezier", "Geometry",
                  {pos(Pv("start_anchor", V({-2, 0, 0}))), pos(Pv("start_handle", V({-1, 2, 0}))),
                   pos(Pv("end_handle", V({1, -2, 0}))), pos(Pv("end_anchor", V({2, 0, 0})))},
                  [](auto& p, auto&) {
                      return CubicBezier(p.vec("start_anchor"), p.vec("start_handle"), p.vec("end_handle"), p.vec("end_anchor"));
                  }));
    v.push_back(M("ArcPolygon", "Geometry", {vertices, Pa("angle", PI / 4), Pf("radius", nullptr, -8, 8, "Overrides the angle"),
                                             P("arc_config", PK::Python, nullptr, "a dict, or a list with one dict per arc: {'radius': 1.7, 'color': RED}")},
                  [](auto& p, auto&) {
                      auto verts = p.points("vertices");
                      double angle = p.f("angle"), radius = p.is_set("radius") ? p.f("radius") : 0;
                      std::string cfg = trimmed(p.s("arc_config"));
                      if (cfg.empty() || cfg == "None" || cfg == "{}" || cfg == "[]") return ArcPolygon(verts, angle, radius);
                      // arc_config: a dict for every arc, or one dict per arc; each goes to ArcBetweenPoints (angle defaults to TAU / 4)
                      std::vector<std::string> dicts;
                      if (cfg[0] == '[' || cfg[0] == '(') dicts = top_level_split(cfg.substr(1, cfg.size() - 2));
                      else dicts.assign(verts.size(), cfg);
                      if (dicts.size() != verts.size()) throw std::runtime_error("ArcPolygon: arc_config needs one dict per vertex");
                      std::vector<std::pair<double, double>> per_arc;
                      std::vector<int> components;
                      std::vector<std::vector<std::pair<std::string, std::string>>> styles;
                      for (auto& d : dicts) {
                          auto items = py_dict_items(d);
                          double a = TAU / 4, r = 0;
                          int n = 9;
                          std::vector<std::pair<std::string, std::string>> style;
                          for (auto& [k, val] : items) {
                              double num = 0;
                              if (k == "angle" || k == "radius") {
                                  if (!number_value(val, num)) throw std::runtime_error("ArcPolygon: arc_config " + k + " must be a number");
                                  (k == "angle" ? a : r) = num;
                              } else if (k == "num_components") {
                                  if (!number_value(val, num)) throw std::runtime_error("ArcPolygon: arc_config num_components must be a number");
                                  n = (int)std::llround(num);
                              } else style.push_back({k, val});
                          }
                          components.push_back(n);
                          per_arc.push_back({a, r});
                          styles.push_back(style);
                      }
                      auto m = ArcPolygon(verts, angle, radius, &per_arc, &components);
                      for (size_t k = 0; k < styles.size() && k < m->submobjects.size(); ++k)
                          for (auto& [key, val] : styles[k]) {
                              double num = 0;
                              bool is_num = number_value(val, num);
                              for (auto* x : m->submobjects[k]->family()) {
                                  if (key == "color") x->set_color(parse_color(val));
                                  else if (key == "stroke_color") x->stroke_color = parse_color(val);
                                  else if (key == "fill_color") x->fill_color = parse_color(val);
                                  else if (key == "stroke_width" && is_num) x->stroke_width = num;
                                  else if (key == "fill_opacity" && is_num) x->fill_opacity = num;
                                  else if (key == "stroke_opacity" && is_num) x->stroke_opacity = num;
                                  else throw std::runtime_error("ArcPolygon: arc_config key '" + key + "' is not supported (radius, angle, color, stroke_color, fill_color, stroke_width, fill_opacity, stroke_opacity)");
                              }
                          }
                      return m;
                  },
                  "A polygon whose sides are arcs."));
    v.push_back(M("RegularPolygram", "Geometry",
                  {pos(Pi("num_vertices", 5, 3, 20)), Pi("density", 2, 1, 10), Pf("radius", 1.0, 0.01, 8), Pa("start_angle", nullptr)},
                  [](auto& p, auto&) {
                      return RegularPolygram(p.i("num_vertices"), p.i("density"), p.f("radius"), p.is_set("start_angle") ? p.f("start_angle") : -1e9);
                  }));
    {
        auto pts = P("points", PK::PointList, json::array({V({-2, -1, 0}), V({2, -1, 0}), V({1, 1, 0}), V({0, 0, 0}), V({-1, 2, 0})}));
        pts.positional = pts.variadic = true;
        v.push_back(M("ConvexHull", "Geometry", {pts, Pf("tolerance", 1e-5, 0, 1)},
                      [](auto& p, auto&) { return ConvexHull(p.points("points"), p.f("tolerance", 1e-5)); }));
        auto holes = P("mobjects", PK::MobjectList, json::array());
        holes.positional = holes.variadic = true;
        v.push_back(M("Cutout", "Geometry", {Pm("main_shape"), holes}, [](auto& p, BuildCtx& ctx) -> MobPtr {
            auto main_shape = ctx.lookup(p.s("main_shape"));
            if (!main_shape) return nullptr;
            std::vector<MobPtr> hs;
            for (auto& id : p.strings("mobjects")) hs.push_back(ctx.lookup(id));
            return Cutout(*main_shape, hs);
        }, "A shape with the other shapes cut out of it."));
    }
    v.push_back(M("ScreenRectangle", "Frame", {Pf("aspect_ratio", 16.0 / 9.0, 0.2, 4), Pf("height", 4.0, 0.01, 8)},
                  [](auto& p, auto&) { return ScreenRectangle(p.f("aspect_ratio"), p.f("height")); }));
    v.push_back(M("FullScreenRectangle", "Frame", {Pf("aspect_ratio", 16.0 / 9.0, 0.2, 4), Pf("height", 4.0, 0.01, 8)},
                  [](auto& p, auto&) { return FullScreenRectangle(p.f("aspect_ratio"), p.f("height")); }));
    {
        MobjectDef d;  // self.camera.frame of a MovingCameraScene: what the camera shows. Move or scale it to move the camera.
        d.name = "CameraFrame"; d.category = "Frame"; d.native = true; d.style_family = false;
        d.build = [](const ParamReader&, BuildCtx&) {
            auto m = ScreenRectangle(16.0 / 9.0, frame_config().height);
            if (frame_config().camera_width > 0) {  // Camera.__init__ stretches it: config.frame_width, and that over the aspect ratio
                rescale_to_fit(*m, frame_config().camera_height, 1, true);
                rescale_to_fit(*m, frame_config().camera_width, 0, true);
            }
            m->set_stroke(Color{1, 1, 1, 1}, 0);
            m->type_name = "CameraFrame";
            return m;
        };
        d.doc = "self.camera.frame (MovingCameraScene): the part of the scene the camera shows. Animate it to pan and zoom.";
        v.push_back(d);
    }
    {
        // ZoomedScene: self.zoomed_camera.frame and self.zoomed_display. The parameters are the scene's (ZoomedScene.__init__).
        MobjectDef f;
        f.name = "ZoomedCameraFrame"; f.category = "Frame"; f.native = true; f.style_family = false;
        f.params = {Pf("zoom_factor", 0.15, 0.01, 1), Pf("zoomed_display_height", 3.0, 0.1, 8), Pf("zoomed_display_width", 3.0, 0.1, 14),
                    Pv("zoomed_camera_frame_starting_position", V(ORIGIN)), Pf("default_frame_stroke_width", 2.0, 0, 20),
                    P("default_frame_stroke_color", PK::Color, "#FFFFFF")};  // zoomed_camera_config goes to MovingCamera(**cfg)
        f.build = [](const ParamReader& p, BuildCtx&) {
            auto m = ScreenRectangle(16.0 / 9.0, 8.0);
            m->set_stroke(p.color("default_frame_stroke_color", Color{1, 1, 1, 1}), p.f("default_frame_stroke_width", 2));
            rescale_to_fit(*m, p.f("zoomed_display_height", 3), 1, true);
            rescale_to_fit(*m, p.f("zoomed_display_width", 3), 0, true);
            m->scale(p.f("zoom_factor", 0.15));
            m->shift(p.vec("zoomed_camera_frame_starting_position", ORIGIN) - m->get_center());
            m->type_name = "ZoomedCameraFrame";
            return m;
        };
        f.doc = "self.zoomed_camera.frame (ZoomedScene): the small frame whose content the zoomed display shows.";
        v.push_back(f);
        MobjectDef d;
        d.name = "ZoomedDisplay"; d.category = "Frame"; d.native = true; d.style_family = false;
        d.params = {Pf("zoomed_display_height", 3.0, 0.1, 8), Pf("zoomed_display_width", 3.0, 0.1, 14), Pv("zoomed_display_center", nullptr),
                    Pv("zoomed_display_corner", V(UR)), Pf("zoomed_display_corner_buff", 0.5, 0, 2),
                    // zoomed_camera_image_mobject_config={"default_display_frame_config": {"stroke_width", "stroke_color", "buff"}}
                    Pf("display_frame_stroke_width", 3.0, 0, 20), P("display_frame_stroke_color", PK::Color, "#FFFFFF"), Pf("display_frame_buff", 0.0, 0, 2),
                    // zoomed_camera_config={"background_color", "background_opacity"}; None: config.background_color
                    P("zoomed_camera_background_color", PK::Color, nullptr), Pf("zoomed_camera_background_opacity", 1.0, 0, 1)};
        d.build = [](const ParamReader& p, BuildCtx&) {
            double w = p.f("zoomed_display_width", 3), h = p.f("zoomed_display_height", 3);
            auto m = std::make_shared<VMobject>();
            m->type_name = "ZoomedDisplay";
            const double w0 = 3 * 16.0 / 9.0, h0 = 3;  // ImageMobjectFromCamera: 3 high, the shape of the camera's picture
            m->points = {Vec3(-w0 / 2, h0 / 2, 0), Vec3(w0 / 2, h0 / 2, 0), Vec3(-w0 / 2, -h0 / 2, 0), Vec3(w0 / 2, -h0 / 2, 0)};
            const double* cb = frame_config().background;
            const Color bg = p.color("zoomed_camera_background_color", Color{cb[0], cb[1], cb[2], 1});
            const double alpha = std::clamp(p.f("zoomed_camera_background_opacity", 1), 0.0, 1.0);
            m->attrs["camera_red"] = bg.r; m->attrs["camera_green"] = bg.g; m->attrs["camera_blue"] = bg.b;  // (capture_views)
            m->attrs["camera_opacity"] = alpha;
            auto empty = std::make_shared<ImageData>();  // what the zoomed camera shows before activate_zooming()
            empty->width = empty->height = 2;
            for (int i = 0; i < 4; ++i)
                for (double c : {bg.b * alpha, bg.g * alpha, bg.r * alpha, alpha}) empty->pixels.push_back((unsigned char)std::lround(255 * std::clamp(c, 0.0, 1.0)));
            m->image = empty;
            m->fill_opacity = 1;
            m->stroke_width = 0;
            double fb = p.f("display_frame_buff", 0);
            auto border = Rectangle(w0 + 2 * fb, h0 + 2 * fb);  // add_display_frame(): SurroundingRectangle(buff=0, stroke 3, white)
            border->set_stroke(p.color("display_frame_stroke_color", Color{1, 1, 1, 1}), p.f("display_frame_stroke_width", 3));
            border->fill_opacity = 0;
            m->add(border);
            rescale_to_fit(*m, h, 1, true);  // with the frame around it
            rescale_to_fit(*m, w, 0, true);
            if (p.is_set("zoomed_display_center")) m->shift(p.vec("zoomed_display_center") - m->get_center());
            else {  // to_corner
                Vec3 dir = p.vec("zoomed_display_corner", UR), at = m->get_critical_point(dir), by = ORIGIN;
                double buff = p.f("zoomed_display_corner_buff", 0.5), rx = frame_x_radius(), ry = frame_y_radius();
                if (dir.x != 0) by.x = (dir.x > 0 ? rx : -rx) - at.x - buff * dir.x;
                if (dir.y != 0) by.y = (dir.y > 0 ? ry : -ry) - at.y - buff * dir.y;
                m->shift(by);
            }
            return m;
        };
        d.doc = "self.zoomed_display (ZoomedScene): the picture of what is inside the zoomed camera's frame.";
        v.push_back(d);
    }
    v.push_back(M("TangentLine", "Geometry",
                  {Pm("vmob"), pos(Pf("alpha", 0.5, 0, 1)), Pf("length", 1.0, 0.01, 14), Pf("d_alpha", 1e-6, 0, 0.1),
                   Pf("buff", 0.0, 0, 2), Pa("path_arc", 0.0), Pf("tip_length", 0.35, 0.01, 2),  // (**kwargs of Line)
                   P("tip_style", PK::Python, nullptr, "style of the tips that add_tip() makes, e.g. {'fill_opacity': 0}")},
                  [](auto& p, BuildCtx& ctx) -> MobPtr {
                      auto m = ctx.lookup(p.s("vmob"));
                      if (!m) return nullptr;
                      auto line = TangentLine(*m, p.f("alpha"), p.f("length"), p.f("d_alpha"), p.f("buff"), p.f("path_arc"));
                      keep_tip_config(*line, p);
                      return line;
                  }));
    v.push_back(M("Elbow", "Geometry", {Pf("width", 0.2, 0.01, 4), Pa("angle", 0.0)},
                  [](auto& p, auto&) { return Elbow(p.f("width"), p.f("angle")); }));
    {
        auto quadrant = P("quadrant", PK::FloatList, json::array({1, 1}), "Which of the four angles: (1, 1), (1, -1), (-1, 1) or (-1, -1)");
        auto q = [](const ParamReader& p, int k) { auto f = p.floats("quadrant"); return (int)f.size() > k ? f[k] : 1.0; };
        std::vector<ParamDef> angle_rest = {Pf("radius", nullptr, 0.05, 4), quadrant, P("other_angle", PK::Bool, false),
                                            P("dot", PK::Bool, false), Pf("dot_radius", nullptr, 0.005, 1), Pf("dot_distance", 0.55, 0, 1),
                                            P("dot_color", PK::Color, "#FFFFFF"), P("elbow", PK::Bool, false)};
        auto angle_of = [q](const ParamReader& p, const VMobject& a, const VMobject& b) {
            auto m = Angle(a, b, p.is_set("radius") ? p.f("radius") : std::nan(""), q(p, 0), q(p, 1), p.b("other_angle"), p.b("dot"),
                           p.is_set("dot_radius") ? p.f("dot_radius") : std::nan(""), p.f("dot_distance"), p.color("dot_color"), p.b("elbow"));
            m->hidden_parts["line1"] = a.copy();  // Angle.lines, for get_lines()
            m->hidden_parts["line2"] = b.copy();
            return m;
        };
        {
            std::vector<ParamDef> ps = {Pm("line1"), Pm("line2")};
            ps.insert(ps.end(), angle_rest.begin(), angle_rest.end());
            v.push_back(M("Angle", "Geometry", ps, [angle_of](auto& p, BuildCtx& ctx) -> MobPtr {
                              auto a = ctx.lookup(p.s("line1")), b = ctx.lookup(p.s("line2"));
                              if (!a || !b) return nullptr;
                              return angle_of(p, *a, *b);
                          }, "The angle between two lines, as an arc or an elbow."));
            // Angle.from_three_points(A, B, C, **kwargs) = Angle(Line(B, A), Line(B, C), **kwargs)
            std::vector<ParamDef> three = {pos(Pv("A", V(UP))), pos(Pv("B", V(ORIGIN))), pos(Pv("C", V(RIGHT)))};
            three.insert(three.end(), angle_rest.begin(), angle_rest.end());
            v.push_back(M("Angle.from_three_points", "Geometry", three, [angle_of](auto& p, auto&) -> MobPtr {
                              auto l1 = Line(p.vec("B"), p.vec("A")), l2 = Line(p.vec("B"), p.vec("C"));
                              return angle_of(p, *l1, *l2);
                          }, "Angle.from_three_points(A, B, C): the angle ABC."));
        }
        v.push_back(M("RightAngle", "Geometry", {Pm("line1"), Pm("line2"), Pf("length", nullptr, 0.05, 4), quadrant},
                      [q](auto& p, BuildCtx& ctx) -> MobPtr {
                          auto a = ctx.lookup(p.s("line1")), b = ctx.lookup(p.s("line2"));
                          if (!a || !b) return nullptr;
                          auto m = RightAngle(*a, *b, p.is_set("length") ? p.f("length") : std::nan(""), q(p, 0), q(p, 1));
                          m->hidden_parts["line1"] = a->copy();  // Angle.lines, for get_lines()
                          m->hidden_parts["line2"] = b->copy();
                          return m;
                      }));
    }
    v.push_back(M("Brace", "Geometry", {Pm("mobject"), Pv("direction", V(DOWN)), Pf("buff", 0.2, 0, 2), Pf("sharpness", 2.0, 0.1, 10)},
                  [](auto& p, BuildCtx& ctx) -> MobPtr {
                      auto m = ctx.lookup(p.s("mobject"));
                      return m ? Brace(*m, p.vec("direction", DOWN), p.f("buff"), p.f("sharpness")) : nullptr;
                  }, "A curly brace along one side of an object."));
    v.push_back(M("BraceBetweenPoints", "Geometry",
                  {pos(Pv("point_1", V(LEFT))), pos(Pv("point_2", V(RIGHT))), Pv("direction", V(ORIGIN)), Pf("buff", 0.2, 0, 2),
                   Pf("sharpness", 2.0, 0.1, 10)},
                  [](auto& p, auto&) {
                      return BraceBetweenPoints(p.vec("point_1"), p.vec("point_2"), p.vec("direction", ORIGIN), p.f("buff"), p.f("sharpness"));
                  }));
    v.push_back(M("DashedVMobject", "Geometry",
                  {Pm("vmobject"), Pi("num_dashes", 15, 1, 100), Pf("dashed_ratio", 0.5, 0.05, 1), Pf("dash_offset", 0.0, 0, 1),
                   P("equal_lengths", PK::Bool, true)},
                  [](auto& p, BuildCtx& ctx) -> MobPtr {
                      auto m = ctx.lookup(p.s("vmobject"));
                      return m ? DashedVMobject(*m, p.i("num_dashes"), p.f("dashed_ratio"), p.f("dash_offset"), p.b("equal_lengths")) : nullptr;
                  }, "A dashed copy of another object's outline."));

    // ---- LaTeX (needs latex and dvisvgm on PATH) and SVG
    {
        auto strings = [](const char* n, const char* def) {
            auto s = P(n, PK::StringList, json::array({def})); s.positional = s.variadic = true; s.required = true; return s;
        };
        // SingleStringMathTex / SVGMobject: height (replaces the font_size scale), width, should_center, organize_left_to_right
        auto layout_params = [](std::vector<ParamDef> ps) {
            ps.push_back(Pf("height", nullptr, 0.01, 30)); ps.push_back(Pf("width", nullptr, 0.01, 30));
            ps.push_back(P("should_center", PK::Bool, true)); ps.push_back(P("organize_left_to_right", PK::Bool, false));
            return ps;
        };
        auto layout_of = [](const ParamReader& p) {
            TexLayout l;
            if (p.is_set("height")) l.height = p.f("height");
            if (p.is_set("width")) l.width = p.f("width");
            l.should_center = p.b("should_center", true);
            l.organize_left_to_right = p.b("organize_left_to_right", false);
            return l;
        };
        auto tex_params = [&](const char* env, const char* sep, const char* def) {
            return layout_params({strings("tex_strings", def), Pf("font_size", 48.0, 4, 200), P("arg_separator", PK::String, sep),
                                  P("substrings_to_isolate", PK::StringList, nullptr),
                                  P("tex_to_color_map", PK::Python, nullptr, "e.g. {\"x\": RED}"),
                                  P("tex_environment", PK::String, env), tex_template_param()});
        };
        auto text_color = [](const ParamReader& p) { return p.is_set("color") ? p.color("color") : Color{1, 1, 1, 1}; };
        auto template_of = [](const ParamReader& p) {  // tex_template=TexTemplate(...) / TexTemplateLibrary.ctex
            return p.is_set("tex_template") ? std::make_shared<TexTemplate>(parse_tex_template(p.s("tex_template"))) : std::shared_ptr<TexTemplate>();
        };
        auto colors = [](const ParamReader& p) { return p.is_set("tex_to_color_map") ? color_map_of(p.s("tex_to_color_map")) : TexColorMap{}; };
        v.push_back(M("MathTex", "Text", tex_params("align*", " ", "x^2 + y^2 = z^2"),
                      [colors, text_color, template_of, layout_of](auto& p, auto&) {
                          TexLayout lay = layout_of(p);
                          return MathTex(p.strings("tex_strings"), p.f("font_size", 48), p.s("tex_environment", "align*"),
                                         p.s("arg_separator", " "), colors(p), p.strings("substrings_to_isolate"), text_color(p), template_of(p).get(), &lay);
                      }, "A formula typeset with LaTeX (math mode). One part per string."));
        v.push_back(M("Tex", "Text", tex_params("center", "", "Hello \\LaTeX"),
                      [colors, text_color, template_of, layout_of](auto& p, auto&) {
                          TexLayout lay = layout_of(p);
                          return Tex(p.strings("tex_strings"), p.f("font_size", 48), p.s("tex_environment", "center"),
                                     p.s("arg_separator", ""), colors(p), p.strings("substrings_to_isolate"), text_color(p), template_of(p).get(), &lay);
                      }, "Text typeset with LaTeX."));
        for (bool math : {false, true})
            v.push_back(M(math ? "MathTypst" : "Typst", "Text",
                          {pos(P(math ? "math_expression" : "typst_code", PK::String, math ? "sum_(k=1)^n k = frac(n(n + 1), 2)" : "*Hello* from _Typst!_")),
                           Pf("font_size", 48.0, 4, 200), P("typst_preamble", PK::String, ""), Pf("height", nullptr, 0.1, 8),
                           P("should_center", PK::Bool, true)},
                          [math](auto& p, auto&) {
                              return Typst(p.s(math ? "math_expression" : "typst_code"), p.f("font_size", 48), p.s("typst_preamble"), math,
                                           p.is_set("height") ? p.f("height") : -1, p.b("should_center", true),
                                           p.is_set("color") ? p.color("color") : Color{1, 1, 1, 1});
                          }, math ? "A formula typeset with Typst." : "Text typeset with Typst (needs the typst Python package)."));
        v.push_back(M("SingleStringMathTex", "Text",
                      {pos(P("tex_string", PK::String, "x^2")), Pf("font_size", 48.0, 4, 200), P("tex_environment", PK::String, "align*")},
                      [](auto& p, auto&) {
                          auto m = MathTex({p.s("tex_string")}, p.f("font_size", 48), p.s("tex_environment", "align*"));
                          auto glyphs = m->submobjects.empty() ? std::vector<MobPtr>{} : m->submobjects[0]->submobjects;
                          m->submobjects = glyphs;
                          m->type_name = "SingleStringMathTex";
                          return m;
                      }));
        v.push_back(M("Title", "Text",
                      layout_params({strings("text_parts", "Title"), P("include_underline", PK::Bool, true),
                                     P("match_underline_width_to_text", PK::Bool, false), Pf("underline_buff", 0.25, 0, 2),
                                     Pf("font_size", 48.0, 4, 200), tex_template_param(), P("arg_separator", PK::String, ""), P("substrings_to_isolate", PK::StringList, nullptr),
                                     P("tex_to_color_map", PK::Python, nullptr, "e.g. {\"x\": RED}"), P("tex_environment", PK::String, "center")}),
                      [colors, text_color, template_of, layout_of](auto& p, auto&) {
                          TexLayout lay = layout_of(p);
                          return Title(p.strings("text_parts"), p.b("include_underline", true), p.b("match_underline_width_to_text"),
                                       p.f("underline_buff", 0.25), p.f("font_size", 48), text_color(p), template_of(p).get(), &lay,
                                       p.s("tex_environment", "center"), p.s("arg_separator", ""), colors(p), p.strings("substrings_to_isolate"));
                      }, "A LaTeX title at the top of the frame, with an underline."));
        v.push_back(M("BulletedList", "Text",
                      layout_params({strings("items", "First"), Pf("buff", 0.5, 0, 2), Pf("dot_scale_factor", 2.0, 0.5, 5), Pf("dot_buff", 0.1, 0, 1),
                                     Pf("font_size", 48.0, 4, 200), tex_template_param(), P("arg_separator", PK::String, ""), P("substrings_to_isolate", PK::StringList, nullptr),
                                     P("tex_to_color_map", PK::Python, nullptr, "e.g. {\"x\": RED}"), P("tex_environment", PK::String, nullptr, "none by default")}),
                      [colors, text_color, template_of, layout_of](auto& p, auto&) {
                          TexLayout lay = layout_of(p);
                          return BulletedList(p.strings("items"), p.f("buff", 0.5), p.f("dot_scale_factor", 2), p.f("dot_buff", 0.1),
                                              p.f("font_size", 48), text_color(p), template_of(p).get(), &lay, p.s("tex_environment", ""),
                                              p.s("arg_separator", ""), colors(p), p.strings("substrings_to_isolate"));
                      }));
        auto decimal_re = [](const ParamReader& p) {  // the real part of `number`
            auto& r = p.raw("number");
            return r.is_array() && !r.empty() ? r[0].get<double>() : p.f("number");
        };
        auto decimal = [](const ParamReader& p) {
            DecimalConfig c;
            c.is_complex = p.raw("number").is_array();  // DecimalNumber(1+2j): [re, im]
            if (c.is_complex) c.imag = p.raw("number")[1].get<double>();
            c.num_decimal_places = p.i("num_decimal_places", 2);
            c.include_sign = p.b("include_sign");
            c.group_with_commas = p.b("group_with_commas", true);
            c.show_ellipsis = p.b("show_ellipsis");
            c.digit_buff_per_font_unit = p.f("digit_buff_per_font_unit", 0.001);
            c.unit_buff_per_font_unit = p.f("unit_buff_per_font_unit", 0);
            c.font_size = p.f("font_size", 48);
            c.unit = p.s("unit");
            c.include_background_rectangle = p.b("include_background_rectangle");
            c.edge_to_fix = p.vec("edge_to_fix", LEFT);
            c.mob_class = label_class(p.s("mob_class", "MathTex"));
            if (c.mob_class < 0) throw std::runtime_error("DecimalNumber(mob_class=" + p.s("mob_class") + ") is not available natively (only MathTex, Tex and Text)");
            return c;
        };
        auto decimal_params = [](int places) {
            auto number = pos(Pf("number", 0.0));
            number.or_complex = true;
            return std::vector<ParamDef>{number, Pi("num_decimal_places", places, 0, 10), P("include_sign", PK::Bool, false),
                                         P("group_with_commas", PK::Bool, true), P("show_ellipsis", PK::Bool, false),
                                         P("unit", PK::String, nullptr, "TeX, e.g. ^\\circ"), Pf("digit_buff_per_font_unit", 0.001, 0, 0.01),
                                         Pf("unit_buff_per_font_unit", 0.0, 0, 0.01), Pf("font_size", 48.0, 4, 200),
                                         P("include_background_rectangle", PK::Bool, false), Pv("edge_to_fix", V(LEFT)),
                                         P("mob_class", PK::Python, "MathTex", "MathTex, Tex or Text: what a digit is made with")};
        };
        v.push_back(M("DecimalNumber", "Text", decimal_params(2),
                      [decimal, decimal_re](auto& p, auto&) { auto c = decimal(p); return DecimalNumber(decimal_re(p), c); }, "A number, one LaTeX glyph per digit."));
        v.push_back(M("Integer", "Text", decimal_params(0), [decimal, decimal_re](auto& p, auto&) {
            auto c = decimal(p);
            auto m = DecimalNumber(decimal_re(p), c);
            m->type_name = "Integer";
            return m;
        }));
        {
            auto label = pos(P("label", PK::String, "x"));
            label.or_object = true;  // a mobject (Tex, Text...) works as the label too: "@name"
            v.push_back(M("Variable", "Text",
                          {pos(Pf("var", 0.0)), label, P("var_type", PK::Python, "DecimalNumber", "DecimalNumber or Integer"),
                           Pi("num_decimal_places", 2, 0, 10)},
                          [](auto& p, BuildCtx& c) {
                              std::string text = p.s("label");
                              MobPtr obj = !text.empty() && text[0] == '@' && c.lookup ? c.lookup(text.substr(1)) : nullptr;
                              return Variable(p.f("var"), text, p.s("var_type") == "Integer", p.i("num_decimal_places", 2), obj);
                          },
                          "label = value; variable.tracker, variable.value and variable.label are its parts."));
        }
        auto brace_label = [](const char* name, const char* ctor) {
            auto text = pos(P("text", PK::String, "x", "a string, or a list of strings for MathTex / Tex"));
            text.or_strings = true;
            return M(name, "Geometry",
                     {Pm("obj"), text, Pv("brace_direction", V(DOWN)),
                      P("label_constructor", PK::Python, ctor, "MathTex, Tex or Text"), Pf("font_size", 48.0, 4, 200), Pf("buff", 0.2, 0, 2),
                      P("brace_config", PK::Python, nullptr, "{\"sharpness\": 0.5}: the arguments of the Brace")},
                     [name = std::string(name), ctor = std::string(ctor)](auto& p, BuildCtx& ctx) -> MobPtr {
                         auto o = ctx.lookup(p.s("obj"));
                         if (!o) return nullptr;
                         double sharpness = 2;
                         std::function<void(VMobject&)> style;
                         if (p.is_set("brace_config")) {
                             auto cfg = dict_of(p.s("brace_config"));
                             for (auto& [k, val] : cfg) {
                                 if (k == "sharpness") sharpness = eval_number_text(val);
                                 else if (k != "color" && k != "stroke_width" && k != "fill_opacity" && k != "stroke_opacity" && k != "fill_color" &&
                                          k != "stroke_color" && ctx.warnings)
                                     ctx.warnings->push_back("brace_config: `" + k + "` is not used by the editor");
                             }
                             style = [cfg](VMobject& b) {
                                 for (auto& [k, val] : cfg) {
                                     if (k == "color") b.set_color(parse_color(val));
                                     else if (k == "fill_color") b.fill_color = parse_color(val);
                                     else if (k == "stroke_color") b.stroke_color = parse_color(val);
                                     else if (k == "stroke_width") b.stroke_width = eval_number_text(val);
                                     else if (k == "fill_opacity") b.fill_opacity = eval_number_text(val);
                                     else if (k == "stroke_opacity") b.stroke_opacity = eval_number_text(val);
                                 }
                             };
                         }
                         auto m = BraceLabel(*o, p.strings("text"), p.vec("brace_direction", DOWN), p.s("label_constructor", ctor), p.f("font_size", 48),
                                             p.f("buff", 0.2), sharpness, style);
                         m->type_name = name;
                         if (p.raw("text").is_array() && m->submobjects.size() >= 2) {  // a list or tuple: label_constructor(*text, font_size=.., **kwargs)
                             auto& label = *m->submobjects[1];
                             bool text = p.s("label_constructor", ctor) == "Text";  // (the glyphs of a Text have only a fill: the stroke stays white)
                             if (p.is_set("color") && !text) label.set_color(p.color("color"));
                             for (auto* x : label.family()) {
                                 if (p.is_set("color") && text) { x->fill_gradient.clear(); x->fill_color = p.color("color"); }
                                 if (p.is_set("fill_color")) { x->fill_gradient.clear(); x->fill_color = p.color("fill_color"); }
                                 if (p.is_set("stroke_color")) { x->stroke_gradient.clear(); x->stroke_color = p.color("stroke_color"); }
                                 if (p.is_set("fill_opacity")) x->fill_opacity = p.f("fill_opacity");
                                 if (p.is_set("stroke_width")) x->stroke_width = p.f("stroke_width");
                                 if (p.is_set("stroke_opacity")) x->stroke_opacity = p.f("stroke_opacity");
                             }
                             if (!text) tex_init_colors(label, p, {});
                         }
                         return m;
                     }, "A brace with a label at its tip.");
        };
        v.push_back(brace_label("BraceLabel", "MathTex"));
        v.push_back(brace_label("BraceText", "Text"));
        v.push_back(M("LabeledDot", "Geometry",
                      {pos(P("label", PK::String, "A")), Pf("radius", nullptr, 0.05, 2), Pf("buff", 0.1, 0, 1), Pv("point", V(ORIGIN)), Pi("num_components", 9, 2, 40)},
                      [](auto& p, BuildCtx& c) {
                          std::string label = p.s("label");
                          MobPtr rendered = label.size() > 1 && label[0] == '@' && c.lookup ? c.lookup(label.substr(1)) : nullptr;
                          return LabeledDot(label, p.is_set("radius") ? p.f("radius") : -1, p.f("buff", 0.1), p.vec("point"), rendered, p.i("num_components", 9));
                      }));
        for (auto& d : v.back().params) if (d.name == "label") d.or_object = true;  // LabeledDot(Tex("42", color=RED))
        v.push_back(M("Label", "Text", label_params(false), [](auto& p, BuildCtx& c) { return Label(label_config(p, c)); },
                      "A label (LaTeX text, or any mobject) in a framed box."));
        for (bool arrow : {false, true}) {
            auto ps = label_params(true);
            if (arrow) for (auto& q : arrow_params(true)) ps.push_back(q);
            else { ps.push_back(Pend("start", LEFT)); ps.push_back(Pend("end", RIGHT)); ps.push_back(Pf("buff", 0.0, 0, 2)); ps.push_back(Pa("path_arc", 0.0)); }
            v.push_back(M(arrow ? "LabeledArrow" : "LabeledLine", "Geometry", ps,
                          [arrow](auto& p, BuildCtx& c) {
                              Vec3 s, e;
                              line_endpoints(p, c, s, e);
                              MobPtr base = arrow ? Arrow(s, e, p.f("buff"), p.f("stroke_width"), p.f("max_tip_length_to_length_ratio"),
                                                          p.f("max_stroke_width_to_length_ratio"), p.f("tip_length"), false, p.s("tip_shape"), "",
                                                          p.f("path_arc"), tip_style_of(p))
                                                  : Line(s, e, p.f("buff"), p.f("path_arc"));
                              return LabeledLine(base, label_config(p, c), p.f("label_position", 0.5), arrow);
                          }));
        }
        // ---- arrow tips on their own, small helpers
        for (const char* name : {"ArrowTriangleTip", "ArrowTriangleFilledTip", "ArrowCircleTip", "ArrowCircleFilledTip", "ArrowSquareTip",
                                 "ArrowSquareFilledTip", "StealthTip"}) {
            std::string n = name;
            bool tri = n.find("Triangle") != std::string::npos;
            std::vector<ParamDef> ps = {Pf("length", n == "StealthTip" ? 0.175 : 0.35, 0.01, 2)};
            if (tri) { ps.push_back(Pf("width", 0.35, 0.01, 2)); ps.push_back(Pa("start_angle", PI)); }
            v.push_back(M(n, "Geometry", ps, [n, tri](auto& p, auto&) {
                auto m = ArrowTipShape(n, p.f("length"), tri ? p.f("width", 0.35) : -1, tri ? p.f("start_angle", PI) : PI);
                // on its own a tip has the colour of the shape it derives from (Triangle: BLUE, Circle: RED)
                if (tri) m->fill_color = m->stroke_color = parse_color("BLUE");
                else if (n.find("Circle") != std::string::npos) m->fill_color = m->stroke_color = parse_color("RED");
                return m;
            }, "An arrow tip (Arrow's tip_shape)."));
        }
        v.push_back(M("ArcBrace", "Geometry", {[] { auto m = Pm("arc"); m.required = false; m.def = nullptr; return m; }(), Pv("direction", V(RIGHT)), Pf("buff", 0.2, 0, 2), Pf("sharpness", 2.0, 0.1, 10)},
                      [](auto& p, BuildCtx& ctx) -> MobPtr {
                          auto a = ctx.lookup(p.s("arc"));
                          if (!a && p.s("arc").empty()) a = Arc(1, -1, 2);  // ArcBrace() defaults to Arc(start_angle=-1, angle=2, radius=1)
                          return a ? ArcBrace(*a, p.vec("direction", RIGHT), p.f("buff", 0.2), p.f("sharpness", 2)) : nullptr;
                      }, "A brace that follows an arc."));
        v.push_back(M("TangentialArc", "Geometry",
                      {Pm("line1"), Pm("line2"), pos(Pf("radius", 0.5, 0.05, 4)), P("corner", PK::FloatList, json::array({1, 1})), Pi("num_components", 9, 2, 40)},
                      [](auto& p, BuildCtx& ctx) -> MobPtr {
                          auto a = ctx.lookup(p.s("line1")), b = ctx.lookup(p.s("line2"));
                          auto c = p.floats("corner");
                          if (c.size() < 2) c = {1, 1};
                          return a && b ? TangentialArc(*a, *b, p.f("radius", 0.5), c[0], c[1], p.i("num_components", 9)) : nullptr;
                      }, "An arc tangent to two lines."));
        {
            auto arcs = P("arcs", PK::MobjectList, json::array());
            arcs.positional = arcs.variadic = true;
            v.push_back(M("ArcPolygonFromArcs", "Geometry", {arcs}, [](auto& p, BuildCtx& ctx) {
                std::vector<MobPtr> a;
                for (auto& id : p.strings("arcs")) if (auto m = ctx.lookup(id)) a.push_back(m);
                return ArcPolygonFromArcs(a);
            }));
            auto groups = P("vertex_groups", PK::StringList, json::array({"[[-1, -1, 0], [1, -1, 0], [0, 1, 0]]"}),
                            "one list of points per polygon");
            groups.positional = groups.variadic = groups.raw = true;
            auto read_groups = [](const ParamReader& p) {
                std::vector<std::vector<Vec3>> gs;
                // top level items of "[a, b, c]" or "(a, b, c)"
                auto split_top = [](const std::string& text, std::vector<std::string>& items) {
                    size_t a = text.find_first_not_of(" \t\n"), b = text.find_last_not_of(" \t\n");
                    if (a == std::string::npos || b <= a || !((text[a] == '[' && text[b] == ']') || (text[a] == '(' && text[b] == ')'))) return false;
                    int depth = 0;
                    std::string cur;
                    for (size_t i = a + 1; i < b; ++i) {
                        char c = text[i];
                        if (c == '[' || c == '(' || c == '{') ++depth;
                        else if (c == ']' || c == ')' || c == '}') --depth;
                        if (c == ',' && depth == 0) { items.push_back(cur); cur.clear(); } else cur += c;
                    }
                    if (cur.find_first_not_of(" \t\n") != std::string::npos) items.push_back(cur);
                    return true;
                };
                for (auto& text : p.strings("vertex_groups")) {
                    json j = json::parse(text, nullptr, false);
                    std::vector<Vec3> g;
                    bool plain = j.is_array();
                    if (plain)
                        for (auto& q : j) {
                            if (q.is_array() && q.size() >= 2 && q[0].is_number() && q[1].is_number())
                                g.push_back({q[0].template get<double>(), q[1].template get<double>(), q.size() > 2 && q[2].is_number() ? q[2].template get<double>() : 0.0});
                            else { plain = false; break; }
                        }
                    if (!plain) {  // points that are expressions: [0, np.sqrt(3), 0], LEFT + UP, ORIGIN
                        g.clear();
                        std::vector<std::string> items;
                        if (!split_top(text, items)) throw std::runtime_error("Polygram: cannot read " + text);
                        for (auto& item : items) {
                            std::string t = item.substr(item.find_first_not_of(" \t\n"));
                            if (!t.empty() && (t[0] == '[' || t[0] == '(')) t = "np.array(" + (t[0] == '(' ? "[" + t.substr(1, t.find_last_of(')') - 1) + "]" : t) + ")";
                            try { g.push_back(Lambda("lambda t: " + t).point(0)); }
                            catch (std::exception& e) { throw std::runtime_error("Polygram: cannot read " + item + " (" + e.what() + ")"); }
                        }
                    }
                    gs.push_back(g);
                }
                return gs;
            };
            v.push_back(M("Polygram", "Geometry", {groups}, [read_groups](auto& p, auto&) { return Polygram(read_groups(p)); },
                          "Several polygons as one shape."));
            auto lp = label_params(false);
            lp.insert(lp.begin(), groups);
            lp.push_back(Pf("precision", 0.01, 0.001, 0.5));
            v.push_back(M("LabeledPolygram", "Geometry", lp,
                          [read_groups](auto& p, BuildCtx& c) { return LabeledPolygram(read_groups(p), label_config(p, c), p.f("precision", 0.01)); },
                          "Polygons with a label where there is most room for it."));
        }
        // ---- paragraphs, matrices, tables
        {
            auto lines = P("text", PK::StringList, json::array({"First line", "Second line"}));
            lines.positional = lines.variadic = lines.required = true;
            v.push_back(M("Code", "Text",
                          {P("code_file", PK::String, nullptr, "a source file"), P("code_string", PK::String, nullptr, "or the code itself"),
                           P("language", PK::String, nullptr, "python, cpp, java, ... (guessed when empty)"), P("formatter_style", PK::String, "vim"),
                           Pi("tab_width", 4, 1, 8), P("add_line_numbers", PK::Bool, true), Pi("line_numbers_from", 1, 0, 1000),
                           Pe("background", "rectangle", {"rectangle", "window"}),
                           P("background_config", PK::Python, nullptr, "{\"buff\": 0.3, \"corner_radius\": 0.2, \"stroke_width\": 1, ...}"),
                           P("paragraph_config", PK::Python, nullptr, "{\"font\": \"Monospace\", \"font_size\": 24, \"line_spacing\": 0.5}")},
                          [](auto& p, BuildCtx& ctx) {
                              CodeConfig c;
                              if (p.is_set("code_file") && !p.s("code_file").empty()) {
                                  std::ifstream f(p.s("code_file"), std::ios::binary);
                                  if (!f) throw std::runtime_error("Code: cannot read " + p.s("code_file"));
                                  std::stringstream ss;
                                  ss << f.rdbuf();
                                  c.code = ss.str();
                                  if (!p.is_set("language") || p.s("language").empty()) {  // from the file name
                                      static const std::map<std::string, std::string> by_ext = {
                                          {"py", "python"}, {"cpp", "cpp"}, {"cc", "cpp"}, {"hpp", "cpp"}, {"h", "c"}, {"c", "c"}, {"java", "java"},
                                          {"js", "javascript"}, {"ts", "typescript"}, {"rs", "rust"}, {"go", "go"}, {"cs", "csharp"}, {"rb", "ruby"},
                                          {"sh", "bash"}, {"json", "json"}, {"html", "html"}, {"css", "css"}, {"tex", "latex"}, {"sql", "sql"},
                                          {"kt", "kotlin"}, {"swift", "swift"}, {"php", "php"}, {"lua", "lua"}, {"jl", "julia"}, {"m", "matlab"}};
                                      std::string name = p.s("code_file");
                                      size_t dot = name.rfind('.');
                                      auto it = dot == std::string::npos ? by_ext.end() : by_ext.find(name.substr(dot + 1));
                                      if (it != by_ext.end()) c.language = it->second;
                                  }
                              } else if (p.is_set("code_string")) c.code = p.s("code_string");
                              else throw std::runtime_error("Code: either a code file or a code string must be specified");
                              if (p.is_set("language") && !p.s("language").empty()) c.language = p.s("language");
                              c.formatter_style = p.s("formatter_style", "vim");
                              c.tab_width = p.i("tab_width", 4);
                              c.add_line_numbers = p.b("add_line_numbers", true);
                              c.line_numbers_from = p.i("line_numbers_from", 1);
                              c.background = p.s("background", "rectangle");
                              auto unquote = [](std::string s) {
                                  if (s.size() >= 2 && (s[0] == '"' || s[0] == '\'') && s.back() == s[0]) s = s.substr(1, s.size() - 2);
                                  return s;
                              };
                              if (p.is_set("background_config"))
                                  for (auto& [k, val] : dict_of(p.s("background_config"))) {
                                      if (k == "buff") c.buff = std::atof(val.c_str());
                                      else if (k == "corner_radius") c.corner_radius = std::atof(val.c_str());
                                      else if (k == "stroke_width") c.stroke_width = std::atof(val.c_str());
                                      else if (k == "fill_opacity") c.fill_opacity = std::atof(val.c_str());
                                      else if (k == "fill_color" && val != "None") { c.has_fill_color = true; c.fill_color = parse_color(unquote(val)); }
                                      else if (k == "stroke_color") c.stroke_color = parse_color(unquote(val));
                                      else if (k == "stroke_opacity") c.stroke_opacity = std::atof(val.c_str());
                                      else if (ctx.warnings) ctx.warnings->push_back("Code: background_config[\"" + k + "\"] is not read");
                                  }
                              std::vector<std::function<void(VMobject&)>> styles;
                              if (p.is_set("paragraph_config"))
                                  for (auto& [k, val] : dict_of(p.s("paragraph_config"))) {
                                      if (k == "font") c.font = unquote(val);
                                      else if (k == "font_size") c.font_size = std::atof(val.c_str());
                                      else if (k == "line_spacing") c.line_spacing = std::atof(val.c_str());
                                      else if (k == "weight") { c.weight = unquote(val); if (c.weight.rfind("Weight.", 0) == 0) c.weight = c.weight.substr(7); }
                                      else if (k == "slant") { c.slant = unquote(val); if (c.slant.rfind("Slant.", 0) == 0) c.slant = c.slant.substr(6); }
                                      // the rest of Paragraph's and Text's keywords (the dict goes whole to Paragraph)
                                      else if (k == "disable_ligatures") c.text.disable_ligatures = val == "True" || val == "1";
                                      else if (k == "alignment") c.alignment = val == "None" ? "" : val;
                                      else if (k == "tab_width") c.text.tab_width = std::atoi(val.c_str());
                                      else if (k == "width") c.text.width = val == "None" ? -1 : std::atof(val.c_str());
                                      else if (k == "height") c.text.height = val == "None" ? -1 : std::atof(val.c_str());
                                      else if (k == "should_center") c.text.should_center = !(val == "False" || val == "0");
                                      else if (k == "t2c" || k == "t2f" || k == "t2s" || k == "t2w" || k == "t2g") {
                                          std::vector<std::string> order;
                                          auto d = dict_of(val, &order);
                                          for (auto& word : order) {
                                              if (k == "t2c") c.text.t2c.push_back({word, parse_color(d[word])});
                                              else if (k == "t2g") c.text.t2g.push_back({word, colors_in(d[word])});
                                              else (k == "t2f" ? c.text.t2f : k == "t2s" ? c.text.t2s : c.text.t2w).push_back({word, d[word]});
                                          }
                                      }
                                      else if (k == "gradient") { if (val != "None") c.text.gradient = colors_in(val); }
                                      else if (k == "fill_opacity") { double x = std::atof(val.c_str()); styles.push_back([x](VMobject& m) { m.fill_opacity = x; }); }
                                      else if (k == "stroke_width") { double x = std::atof(val.c_str()); styles.push_back([x](VMobject& m) { m.stroke_width = x; }); }
                                      else if (k == "stroke_opacity") { double x = std::atof(val.c_str()); styles.push_back([x](VMobject& m) { m.stroke_opacity = x; }); }
                                      else if (k == "stroke_color") { Color x = parse_color(val); styles.push_back([x](VMobject& m) { m.stroke_color = x; }); }
                                      else if (k == "fill_color") { Color x = parse_color(val); styles.push_back([x](VMobject& m) { m.fill_color = x; }); }
                                      else if (k == "color") {}  // (ignored by Manim: the colours are the style's)
                                      else if (ctx.warnings) ctx.warnings->push_back("Code: paragraph_config[\"" + k + "\"] is not read");
                                  }
                              if (!styles.empty())  // SVGMobject.set_style(...) of the Text inside each Paragraph: its glyphs
                                  c.paragraph_style = [styles](VMobject& para) {
                                      for (auto* x : para.family())
                                          if (!x->points.empty() && !x->attrs.count("text_space")) for (auto& f : styles) f(*x);
                                  };
                              bool approximate = false;
                              auto m = Code(c, &approximate);
                              const char* note = "Code: Python with Pygments was not found (pip install pygments); the highlighting is approximate";
                              if (approximate && ctx.warnings && std::find(ctx.warnings->begin(), ctx.warnings->end(), note) == ctx.warnings->end())
                                  ctx.warnings->push_back(note);
                              return m;
                          }, "Source code with syntax highlighting, line numbers and a background."));
            v.push_back(M("Paragraph", "Text",
                          {lines, P("alignment", PK::String, nullptr, "left, center or right"), Pf("font_size", 48.0, 4, 200),
                           P("font", PK::String, ""), Pe("weight", "NORMAL", {"NORMAL", "BOLD", "LIGHT", "THIN", "SEMIBOLD", "HEAVY", "ULTRALIGHT", "SEMILIGHT", "BOOK",
                                                                              "MEDIUM", "ULTRABOLD", "ULTRAHEAVY"}),
                           Pe("slant", "NORMAL", {"NORMAL", "ITALIC", "OBLIQUE"}), Pf("line_spacing", -1.0, -1, 3),
                           P("disable_ligatures", PK::Bool, false), Pi("tab_width", 4, 0, 16),
                           P("t2c", PK::Python, nullptr, "colour of words / [a:b] slices, e.g. {\"world\": RED}"),
                           P("t2f", PK::Python, nullptr, "font of words, e.g. {\"world\": \"Arial\"}"),
                           P("t2g", PK::Python, nullptr, "gradient of words, e.g. {\"world\": [RED, BLUE]}"),
                           P("t2s", PK::Python, nullptr, "slant of words, e.g. {\"world\": ITALIC}"),
                           P("t2w", PK::Python, nullptr, "weight of words, e.g. {\"world\": BOLD}"),
                           P("gradient", PK::Python, nullptr, "a list of colours over the whole text"),
                           Pf("height", nullptr, 0.01, 30), Pf("width", nullptr, 0.01, 30), P("should_center", PK::Bool, true)},
                          [](auto& p, auto&) {  // Paragraph(*text, line_spacing, alignment, **kwargs): every other keyword is Text's
                              return Paragraph(p.strings("text"), p.s("alignment"), p.f("font_size", 48), p.s("font"), p.s("weight", "NORMAL"),
                                               p.s("slant", "NORMAL"), p.f("line_spacing", -1), text_options_of(p));
                          }, "Several lines of text; one submobject per line."));
            // the body of element_to_mobject=lambda x: ... with x replaced by the entry (also in f"{x}")
            auto with_argument = [](const std::string& body, const std::string& var, const std::string& item, bool text) {
                auto ident_char = [](char c) { return std::isalnum((unsigned char)c) || c == '_'; };
                std::string quoted = "\"", out;
                for (char ch : item) { if (ch == '"' || ch == '\\') quoted += '\\'; quoted += ch; }
                quoted += '"';
                char quote = 0;
                bool f = false;
                for (size_t i = 0; i < body.size();) {
                    char ch = body[i];
                    if (quote) {
                        if (f && ch == '{' && body.compare(i + 1, var.size(), var) == 0 && body.compare(i + 1 + var.size(), 1, "}") == 0) { out += item; i += var.size() + 2; continue; }
                        if (ch == '\\' && i + 1 < body.size()) out += body[i++];
                        else if (ch == quote) quote = 0;
                        out += body[i++];
                        continue;
                    }
                    if (ch == '"' || ch == '\'') { quote = ch; f = i > 0 && (body[i - 1] == 'f' || (i > 1 && body[i - 2] == 'f' && !ident_char(i > 2 ? body[i - 3] : ' '))); }
                    if (!ident_char(ch)) { out += ch; ++i; continue; }
                    size_t e = i;
                    while (e < body.size() && ident_char(body[e])) ++e;
                    std::string word = body.substr(i, e - i);
                    bool own = word == var && (i == 0 || body[i - 1] != '.');
                    if (word == "str" && body.compare(e, var.size() + 2, "(" + var + ")") == 0) { out += quoted; i = e + var.size() + 2; continue; }
                    out += own ? (text ? quoted : item) : word;
                    i = e;
                }
                return out;
            };
            // cells: texts turned into mobjects by `element`, or (element empty) ids of existing objects
            auto grid = [with_argument](const ParamReader& p, BuildCtx& ctx, const char* param, const std::string& element, const EntryConfig& cfg) {
                MobGrid g;
                std::set<VMobject*> used;
                std::vector<std::vector<char>> quoted;
                auto rows = rows_of(element.empty() ? p.s(param) : numpy_literal_rows(p.s(param)), &quoted);
                for (size_t ri = 0; ri < rows.size(); ++ri) {
                    auto& row = rows[ri];
                    g.emplace_back();
                    for (size_t ci = 0; ci < row.size(); ++ci) {
                        std::string item = row[ci];
                        bool was_quoted = ri < quoted.size() && ci < quoted[ri].size() && quoted[ri][ci];
                        MobPtr m;
                        if (!element.empty() && !was_quoted && item.rfind("str(", 0) == 0 && item.back() == ')') {  // str(1), str("a"), str(2 * 3)
                            std::string inner = trimmed(item.substr(4, item.size() - 5)), s;
                            if (inner.find_first_not_of("0123456789.-+") == std::string::npos) item = inner;
                            else if (py_string(inner, s)) item = s;
                            else try { item = py_number_repr(Lambda("lambda _q: " + inner).number(0), looks_float(inner)); } catch (std::exception&) {}
                            was_quoted = item.rfind("str(", 0) != 0;
                        }
                        // a text entry that is a number expression is str(value): MathTex(np.sqrt(2)) shows 1.4142135623730951
                        if (!element.empty() && element != "Integer" && element != "DecimalNumber" && !was_quoted && !item.empty() &&
                            item != "True" && item != "False" && item != "None" &&  // str(True) is "True"
                            item.find_first_not_of("0123456789.-+ ") != std::string::npos) {
                            try { item = py_number_repr(Lambda("lambda _q: " + item).number(0), looks_float(item)); } catch (std::exception&) {}
                        }
                        if (element.empty()) {  // MobjectMatrix / MobjectTable: an object, or an expression that makes one (a.copy(), Circle().scale(0.3))
                            m = ctx.lookup(item);
                            if (!m && item.find('(') != std::string::npos) m = built_from_expression(item, ctx);
                            if (m && !used.insert(m.get()).second) m = m->copy();  // the same object twice: the second one is a copy
                        } else if (!cfg.expression.empty()) {  // lambda s: Text(s, font="Arial"): as it is written, with the entry in it
                            const bool as_text = cfg.expression.find("str(" + cfg.variable + ")") != std::string::npos;
                            try {
                                m = built_from_expression(as_text ? with_argument(cfg.expression, cfg.variable, item, was_quoted)
                                                                  : substitute_name(cfg.expression, cfg.variable, was_quoted ? py::str_repr(item) : item), ctx);
                            } catch (std::exception& e) { if (ctx.warnings && ri + ci == 0) ctx.warnings->push_back(std::string("element_to_mobject: ") + e.what() + "; MathTex is used for the entries"); }
                            if (!m) m = make_entry("MathTex", item, cfg);
                        } else if (element.rfind("lambda", 0) == 0) {  // any other lambda: its body, with the entry put in
                            size_t colon = element.find(':');
                            try { m = built_from_expression(with_argument(element.substr(colon + 1), trimmed(element.substr(6, colon - 6)), item, was_quoted), ctx); }
                            catch (std::exception& err) {
                                if (ctx.warnings) ctx.warnings->push_back(std::string("element_to_mobject: ") + err.what() + "; MathTex is used for the entries");
                                m = make_entry("MathTex", item, cfg);
                            }
                        } else m = make_entry(element, item, cfg);
                        if (!m) throw std::runtime_error("no object named " + item);
                        g.back().push_back(m);
                    }
                }
                if (g.empty()) throw std::runtime_error(std::string(param) + ": expected a list of rows, e.g. [[1, 2], [3, 4]]");
                return g;
            };
            // element_to_mobject_config={"num_decimal_places": 2, "font_size": 24, "color": RED, "unit": "^\\circ"}: what the entries are made with
            auto entry_config = [](const ParamReader& p, BuildCtx& ctx, const std::string& el, int places, bool custom_class, bool decimal_config, const EntryConfig& base) {
                EntryConfig c = base;  // what element_to_mobject=lambda s: Text(s, font_size=24) already says
                c.num_decimal_places = el == "Integer" ? 0 : places;
                if (custom_class && el == "DecimalNumber" && !decimal_config) c.num_decimal_places = 2;  // DecimalNumber's own default
                if (custom_class && base.num_decimal_places >= 0) c.num_decimal_places = base.num_decimal_places;  // written in the lambda
                if (p.is_set("element_to_mobject_config")) {
                    bool more = false;
                    if (el == "DecimalNumber") c.num_decimal_places = 2;  // the dict replaces the class's default config
                    for (auto& [k, val] : dict_of(p.s("element_to_mobject_config"))) {
                        auto yes = [&val = val] { return val == "True"; };
                        if (k == "num_decimal_places") c.num_decimal_places = std::atoi(val.c_str());
                        else if (k == "font_size") c.font_size = std::atof(val.c_str());
                        else if (k == "unit") {
                            c.unit = val;
                            if (val.size() >= 2 && (val[0] == 'r' || val[0] == 'R') && (val[1] == '"' || val[1] == '\'')) c.unit = val.substr(2);  // r"\%"
                            else for (size_t i; (i = c.unit.find("\\\\")) != std::string::npos;) c.unit.replace(i, 2, "\\");
                        }
                        else if (k == "color") { try { c.color = parse_color(val); c.has_color = true; } catch (std::exception&) {} }
                        else if (k == "include_sign") c.include_sign = yes();
                        else if (k == "group_with_commas") c.group_with_commas = yes();
                        else if (k == "show_ellipsis") c.show_ellipsis = yes();
                        else {
                            if (c.expression.empty()) { c.variable = "entry__"; c.expression = el + "(entry__)"; }
                            more = true;
                        }
                    }
                    if (more || !c.expression.empty())  // {"font": "Arial"}: every keyword as it is written
                        for (auto& [k, val] : dict_of(p.s("element_to_mobject_config")))
                            c.expression.insert(c.expression.size() - 1, ", " + k + "=" + (k == "font" || k == "unit" ? py::str_repr(val) : val));
                }
                return c;
            };
            // element_to_mobject: a class name, or lambda x: Ctor(x, font_size=.., color=..) (the constructor and its keyword arguments)
            auto element_of = [](const std::string& given, EntryConfig& base, BuildCtx& ctx) -> std::string {
                static const std::set<std::string> known = {"Text", "Paragraph", "Tex", "MathTex", "Integer", "DecimalNumber"};
                std::string t = trimmed(given), name = t;
                auto warn = [&](const std::string& why) {
                    if (ctx.warnings) ctx.warnings->push_back("element_to_mobject: " + why + "; MathTex is used for the entries");
                    return std::string("MathTex");
                };
                std::vector<std::string> args;
                if (t.rfind("lambda", 0) == 0) {
                    size_t colon = t.find(':');
                    if (colon == std::string::npos) return warn("`" + t + "` is not understood");
                    std::string var = trimmed(t.substr(6, colon - 6)), body = trimmed(t.substr(colon + 1));
                    size_t open = body.find('(');
                    if (open == std::string::npos || body.back() != ')') return t;
                    int depth = 0;
                    for (size_t k = open; k + 1 < body.size(); ++k)  // Text(s).scale(2): more than the one call
                        if (body[k] == '(') ++depth; else if (body[k] == ')' && --depth == 0) return t;
                    name = trimmed(body.substr(0, open));
                    if (name.rfind("manim.", 0) == 0) name = name.substr(6);
                    args = top_level_split(body.substr(open + 1, body.size() - open - 2));
                    bool plain = known.count(name) && !args.empty() && (trimmed(args[0]) == var || trimmed(args[0]) == "str(" + var + ")");
                    for (size_t i = 1; i < args.size(); ++i) plain = plain && args[i].find('=') != std::string::npos;
                    if (!plain) { base.variable = var; base.expression = body; return "Text"; }  // VGroup(Circle(0.3), Text(s))
                    for (size_t i = 1; i < args.size(); ++i) {
                        std::string a = trimmed(args[i]);
                        size_t eq = a.find('=');
                        std::string k = trimmed(a.substr(0, eq)), val = trimmed(a.substr(eq + 1));
                        try {
                            if (k == "font_size") base.font_size = eval_number_text(val);
                            else if (k == "color") { base.color = parse_color(val); base.has_color = true; }
                            else if (k == "num_decimal_places") base.num_decimal_places = (int)eval_number_text(val);
                            else { base.variable = var; base.expression = body; }
                        } catch (std::exception&) { return warn("cannot read `" + a + "`"); }
                    }
                    if (!known.count(name)) return t;
                } else if (t.rfind("manim.", 0) == 0) name = t.substr(6);
                if (name.size() >= 2 && (name[0] == '"' || name[0] == '\'') && name.back() == name[0]) name = name.substr(1, name.size() - 2);
                if (!known.count(name)) return warn("`" + name + "` is not one of Text, Paragraph, Tex, MathTex, Integer, DecimalNumber");
                return name;
            };
            struct Kind { const char* name; const char* element; const char* def; int places; };
            for (Kind k : {Kind{"Matrix", "MathTex", "[[1, 2], [3, 4]]", 1}, Kind{"DecimalMatrix", "DecimalNumber", "[[1.5, 2.0], [3.1, 4.2]]", 1},
                           Kind{"IntegerMatrix", "Integer", "[[1, 2], [3, 4]]", 0}, Kind{"MobjectMatrix", "", "[[a, b], [c, d]]", 0}}) {
                std::string name = k.name, element = k.element;
                int places = k.places;
                std::vector<ParamDef> ps = {pos(P("matrix", PK::Python, k.def, "rows of entries")), Pf("v_buff", 0.8, 0, 3), Pf("h_buff", 1.3, 0, 3),
                                            Pf("bracket_h_buff", 0.25, 0, 2), Pf("bracket_v_buff", 0.25, 0, 2),
                                            P("left_bracket", PK::String, "["), P("right_bracket", PK::String, "]"),
                                            P("stretch_brackets", PK::Bool, true),
                                            P("add_background_rectangles_to_entries", PK::Bool, false), P("include_background_rectangle", PK::Bool, false),
                                            Pv("element_alignment_corner", V(DR)),
                                            P("bracket_config", PK::Python, nullptr, "{\"color\": RED}")};
                if (name != "MobjectMatrix") ps.push_back(P("element_to_mobject_config", PK::Python, nullptr, "{\"num_decimal_places\": 2, \"font_size\": 24}"));
                if (name != "MobjectMatrix") ps.push_back(P("element_to_mobject", PK::Python, nullptr, "MathTex (default), Tex, Text, Integer or DecimalNumber"));
                v.push_back(M(name, "Matrix", ps, [grid, entry_config, element_of, name, element, places](auto& p, BuildCtx& ctx) {
                    MatrixConfig c;
                    c.v_buff = p.f("v_buff", 0.8); c.h_buff = p.f("h_buff", 1.3);
                    c.bracket_h_buff = p.f("bracket_h_buff", 0.25); c.bracket_v_buff = p.f("bracket_v_buff", 0.25);
                    c.left_bracket = p.s("left_bracket", "["); c.right_bracket = p.s("right_bracket", "]");
                    c.stretch_brackets = p.b("stretch_brackets", true);
                    c.add_background_rectangles_to_entries = p.b("add_background_rectangles_to_entries");
                    c.include_background_rectangle = p.b("include_background_rectangle");
                    c.element_alignment_corner = p.vec("element_alignment_corner", DR);
                    if (p.is_set("bracket_config")) {
                        auto d = dict_of(p.s("bracket_config"));
                        if (d.count("color")) { c.bracket_color = parse_color(d["color"]); c.has_bracket_color = true; }
                        if (d.size() > d.count("color"))
                            c.make_bracket = [d, &ctx](const std::string& tex) {
                                std::string call = "MathTex(\"";
                                for (char ch : tex) { if (ch == '\\' || ch == '"') call += '\\'; call += ch; }
                                call += "\"";
                                for (auto& [k, val] : d) call += ", " + k + "=" + val;
                                return built_from_expression(call + ")", ctx);
                            };
                    }
                    bool custom = !element.empty() && p.is_set("element_to_mobject");
                    EntryConfig base;
                    base.num_decimal_places = -1;
                    std::string el = custom ? element_of(p.s("element_to_mobject"), base, ctx) : element;
                    auto m = Matrix(grid(p, ctx, "matrix", el, entry_config(p, ctx, el, places, custom, element == "DecimalNumber", base)), c);
                    m->type_name = name;
                    return m;
                }, "A matrix with brackets."));
            }
            for (Kind k : {Kind{"Table", "Paragraph", "[[\"a\", \"b\"], [\"c\", \"d\"]]", 1}, Kind{"MathTable", "MathTex", "[[\"x\", \"x^2\"], [1, 2]]", 1},
                           Kind{"IntegerTable", "Integer", "[[1, 2], [3, 4]]", 0}, Kind{"DecimalTable", "DecimalNumber", "[[1.5, 2.0], [3.1, 4.2]]", 1},
                           Kind{"MobjectTable", "", "[[a, b], [c, d]]", 0}}) {
                std::string name = k.name, element = k.element;
                int places = k.places;
                std::vector<ParamDef> ps = {pos(P("table", PK::Python, k.def, "rows of entries")), P("row_labels", PK::MobjectList, nullptr),
                                            P("col_labels", PK::MobjectList, nullptr), P("top_left_entry", PK::Mobject, nullptr),
                                            Pf("v_buff", 0.8, 0, 3), Pf("h_buff", 1.3, 0, 3), P("include_outer_lines", PK::Bool, false),
                                            P("include_inner_lines", PK::Bool, true),
                                            P("add_background_rectangles_to_entries", PK::Bool, false),
                                            P("entries_background_color", PK::Color, "#000000"), P("include_background_rectangle", PK::Bool, false),
                                            P("background_rectangle_color", PK::Color, "#000000"),
                                            P("arrange_in_grid_config", PK::Python, nullptr, "{\"cell_alignment\": RIGHT, \"col_alignments\": \"lcr\"}"),
                                            P("line_config", PK::Python, nullptr, "{\"stroke_width\": 1, \"color\": YELLOW}")};
                if (name != "MobjectTable") ps.push_back(P("element_to_mobject_config", PK::Python, nullptr, "{\"num_decimal_places\": 2, \"font_size\": 24}"));
                if (name != "MobjectTable") ps.push_back(P("element_to_mobject", PK::Python, nullptr, "Paragraph (default), Text, MathTex, Tex, Integer or DecimalNumber"));
                v.push_back(M(name, "Table", ps, [grid, entry_config, element_of, name, element, places](auto& p, BuildCtx& ctx) {
                    auto labels = [&](const char* n) {
                        std::vector<MobPtr> out;
                        for (auto& id : p.strings(n)) if (auto m = ctx.lookup(id)) out.push_back(m);
                        return out;
                    };
                    bool custom = !element.empty() && p.is_set("element_to_mobject");
                    EntryConfig base;
                    base.num_decimal_places = -1;
                    std::string el = custom ? element_of(p.s("element_to_mobject"), base, ctx) : element;
                    TableOptions o;
                    o.add_background_rectangles_to_entries = p.b("add_background_rectangles_to_entries");
                    o.entries_background_color = p.color("entries_background_color", parse_color("BLACK"));
                    o.include_background_rectangle = p.b("include_background_rectangle");
                    o.background_rectangle_color = p.color("background_rectangle_color", parse_color("BLACK"));
                    if (p.is_set("arrange_in_grid_config"))
                        for (auto& [k, val] : dict_of(p.s("arrange_in_grid_config"))) {
                            if (k == "cell_alignment") o.cell_alignment = eval_vec_text(val);
                            else if (k == "row_alignments") o.row_alignments = val;
                            else if (k == "col_alignments") o.col_alignments = val;
                            else if (ctx.warnings) ctx.warnings->push_back("arrange_in_grid_config: `" + k + "` is not used by the editor");
                        }
                    if (p.is_set("line_config")) {
                        auto cfg = dict_of(p.s("line_config"));
                        for (auto& [k, val] : cfg)
                            if (k != "color" && k != "stroke_color" && k != "stroke_width" && k != "stroke_opacity" && ctx.warnings)
                                ctx.warnings->push_back("line_config: `" + k + "` is not used by the editor");
                        o.line_style = [cfg](VMobject& line) mutable {  // Line(..., **line_config)
                            for (auto& [k, val] : cfg) {
                                if (k == "color" || k == "stroke_color") line.set_color(parse_color(val));
                                else if (k == "stroke_width") line.stroke_width = eval_number_text(val);
                                else if (k == "stroke_opacity") line.stroke_opacity = eval_number_text(val);
                            }
                        };
                    }
                    auto m = Table(grid(p, ctx, "table", el, entry_config(p, ctx, el, places, custom, element == "DecimalNumber", base)), labels("row_labels"), labels("col_labels"),
                                   p.is_set("top_left_entry") ? ctx.lookup(p.s("top_left_entry")) : nullptr, p.f("v_buff", 0.8), p.f("h_buff", 1.3),
                                   p.b("include_outer_lines"), p.b("include_inner_lines", true), o);
                    m->type_name = name;
                    return m;
                }, "A table with lines between the cells."));
            }
        }
        // ---- graphs of Python lambdas (core/expr.h evaluates them)
        {
            auto fn = [](const char* n, const char* def) { auto f = P(n, PK::Python, def, "a Python lambda"); f.positional = f.required = true; return f; };
            auto rest = [] {
                return std::vector<ParamDef>{P("use_smoothing", PK::Bool, true), P("discontinuities", PK::FloatList, nullptr), Pf("dt", 1e-8)};
            };
            std::vector<ParamDef> pf = {fn("function", "lambda t: np.array([np.cos(t), np.sin(t), 0])"), P("t_range", PK::FloatList, json::array({0, 1})),
                                        P("scaling", PK::Python, nullptr, "LogBase(base=10) / LinearBase(scale_factor): applied to the sample times")};
            std::vector<ParamDef> fg = {fn("function", "lambda x: np.sin(x)"), P("x_range", PK::FloatList, nullptr)};
            for (auto& r : rest()) { pf.push_back(r); fg.push_back(r); }
            v.push_back(M("ParametricFunction", "Graphing", pf, [](auto& p, auto&) {
                NumberLineOptions sc;
                if (p.is_set("scaling")) apply_scaling_text(sc, p.s("scaling"));
                return ParametricFunction(p.s("function"), p.floats("t_range"), p.b("use_smoothing", true), p.floats("discontinuities"), p.f("dt", 1e-8),
                                          sc.scale_base, sc.scale_factor);
            }, "A curve t -> point, given as a Python lambda."));
            v.push_back(M("FunctionGraph", "Graphing", fg, [](auto& p, auto&) {
                return FunctionGraph(p.s("function"), p.floats("x_range"), p.b("use_smoothing", true), p.floats("discontinuities"), p.f("dt", 1e-8));
            }, "The graph of a function x -> y, given as a Python lambda."));
        }
        // ---- coordinate systems and charts built from other mobjects (core/graphing.h)
        v.push_back(M("PolarPlane", "Coordinate systems",
                      {[] { auto d = Pf("radius_max", 4.0, 0.5, 8); d.keep_int = true; return d; }(), Pf("size", nullptr, 0.5, 14),
                       [] { auto d = Pf("radius_step", 1.0, 0.1, 4); d.keep_int = true; return d; }(), Pf("azimuth_step", nullptr, 1, 72),
                       P("azimuth_units", PK::String, "PI radians", "PI radians, TAU radians, degrees or gradians"),
                       P("azimuth_compact_fraction", PK::Bool, true), Pa("azimuth_offset", 0.0), P("azimuth_direction", PK::String, "CCW", "CCW or CW"),
                       Pf("azimuth_label_buff", 0.1, 0, 1), Pf("azimuth_label_font_size", 24.0, 4, 100), Pi("faded_line_ratio", 1, 1, 8),
                       P("radius_config", PK::Python, nullptr, "options of the radius axes, e.g. {\"font_size\": 33.6, \"include_numbers\": True}"),
                       P("x_axis_config", PK::Python, nullptr), P("y_axis_config", PK::Python, nullptr),
                       P("background_line_style", PK::Python, nullptr, "e.g. {\"stroke_color\": TEAL, \"stroke_width\": 4, \"stroke_opacity\": 0.6}"),
                       P("faded_line_style", PK::Python, nullptr, "the style of the faded lines (default: the background style, halved)")},
                      [](auto& p, BuildCtx& ctx) {
                          PolarConfig c;
                          if (p.is_set("radius_config")) apply_nl_dict(c.radius, dict_of(p.s("radius_config")), "PolarPlane", &ctx);
                          if (p.is_set("background_line_style")) apply_plane_style(c.background, dict_of(p.s("background_line_style")));
                          if (p.is_set("faded_line_style")) {
                              c.faded = PlaneLineStyle();  // only the given keys: Line() and Circle() keep their own style
                              c.faded.has_color = c.faded.has_width = c.faded.has_opacity = false;
                              apply_plane_style(c.faded, dict_of(p.s("faded_line_style")));
                              c.has_faded = true;
                          }
                          std::string xc = p.is_set("x_axis_config") ? p.s("x_axis_config") : "", yc = p.is_set("y_axis_config") ? p.s("y_axis_config") : "";
                          BuildCtx* cp = &ctx;
                          if (!xc.empty() || !yc.empty())
                              c.configure = [xc, yc, cp](NumberLineOptions& o, int axis) {
                                  const std::string& text = axis == 0 ? xc : yc;
                                  if (!text.empty()) apply_nl_dict(o, dict_of(text), "PolarPlane", cp);
                              };
                          // np.array((-radius_max, radius_max, radius_step)) is an integer array only when both are ints
                          auto is_int = [&](const char* n, bool unset) {
                              if (!p.values().is_object() || !p.values().contains(n) || p.values()[n].is_null()) return unset;
                              return p.values()[n].is_number_integer();
                          };
                          c.int_range = is_int("radius_max", false) && is_int("radius_step", true);
                          c.radius_max = p.f("radius_max", 4); c.size = p.f("size", -1); c.radius_step = p.f("radius_step", 1);
                          c.azimuth_step = p.f("azimuth_step", -1); c.azimuth_units = p.s("azimuth_units", "PI radians");
                          // azimuth_units=None is a value of its own: plain fractions, one ray by default
                          if (c.azimuth_units == "None" || (p.values().is_object() && p.values().contains("azimuth_units") && p.values()["azimuth_units"].is_null()))
                              c.azimuth_units.clear();
                          c.azimuth_compact_fraction = p.b("azimuth_compact_fraction", true); c.azimuth_offset = p.f("azimuth_offset");
                          c.azimuth_direction = p.s("azimuth_direction", "CCW"); c.azimuth_label_buff = p.f("azimuth_label_buff", 0.1);
                          c.azimuth_label_font_size = p.f("azimuth_label_font_size", 24); c.faded_line_ratio = p.i("faded_line_ratio", 1);
                          return PolarPlane(c);
                      }, "Polar coordinates: circles and rays. The method add_coordinates() labels them."));
        {
            auto values = P("values", PK::FloatList, json::array({3, 5, 2, 4})); values.positional = values.required = true;
            v.push_back(M("BarChart", "Graphing",
                          {values, P("bar_names", PK::StringList, nullptr), P("y_range", PK::FloatList, nullptr), Pf("x_length", nullptr, 0.5, 14),
                           Pf("y_length", nullptr, 0.5, 8), P("bar_colors", PK::Python, nullptr, "a list of colours, e.g. [BLUE, GREEN, RED]"),
                           Pf("bar_width", 0.6, 0.05, 1), Pf("bar_fill_opacity", 0.7, 0, 1), Pf("bar_stroke_width", 3.0, 0, 20),
                           P("tips", PK::Bool, false),
                           P("axis_config", PK::Python, nullptr, "e.g. {\"font_size\": 24, \"color\": BLUE}"),
                           P("x_axis_config", PK::Python, nullptr, "e.g. {\"font_size\": 36}: the size of the bar names too"),
                           P("y_axis_config", PK::Python, nullptr)},
                          [](auto& p, BuildCtx& c) {
                              auto configure = [&p, &c](NumberLineOptions& o, int axis) {
                                  o.include_tip = p.b("tips", false);
                                  if (p.is_set("axis_config")) apply_nl_dict(o, dict_of(p.s("axis_config")), "BarChart", &c);
                                  const char* own = axis == 0 ? "x_axis_config" : "y_axis_config";
                                  if (p.is_set(own)) apply_nl_dict(o, dict_of(p.s(own)), "BarChart", &c);
                              };
                              const json& yr = p.raw("y_range");
                              return BarChart(p.floats("values"), p.strings("bar_names"), p.floats("y_range"), p.f("x_length", -1), p.f("y_length", -1),
                                              p.is_set("bar_colors") ? colors_in(p.s("bar_colors")) : std::vector<Color>{}, p.f("bar_width", 0.6),
                                              p.f("bar_fill_opacity", 0.7), p.f("bar_stroke_width", 3), configure, python_floats(p.raw("values")),
                                              yr.is_array() && yr.size() >= 3 && yr[2].is_number_float());
                          }, "A bar chart with numbered y axis."));
        }
        v.push_back(M("SampleSpace", "Graphing", {Pf("height", 3.0, 0.1, 8), Pf("width", 3.0, 0.1, 14)},
                      [](auto& p, auto&) { return SampleSpace(p.f("height", 3), p.f("width", 3)); },
                      "A rectangle for probabilities; divide_horizontally / divide_vertically split it."));
        {
            auto fn = [](const char* n, const char* def) { auto f = P(n, PK::Python, def, "a Python lambda"); f.positional = f.required = true; return f; };
            auto field_params = [&](bool arrows) {
                std::vector<ParamDef> ps = {fn("func", "lambda pos: np.array([-pos[1], pos[0], 0])"),
                                            P("color_scheme", PK::Python, nullptr, "lambda vec: number; the colour follows it (default: the length)"),
                                            Pf("min_color_scheme_value", 0.0), Pf("max_color_scheme_value", 2.0),
                                            P("colors", PK::Python, nullptr, "a list of colours (default [BLUE_E, GREEN, YELLOW, RED])"),
                                            P("x_range", PK::FloatList, nullptr), P("y_range", PK::FloatList, nullptr),
                                            P("z_range", PK::FloatList, nullptr, "a third layer of vectors / start points (three_dimensions is then True)"),
                                            P("three_dimensions", PK::Bool, false, "z_range defaults to the y range")};
                if (arrows) {
                    ps.push_back(P("length_func", PK::Python, nullptr, "lambda norm: length of the arrow"));
                    ps.push_back(P("vector_config", PK::Python, nullptr, "e.g. {\"stroke_width\": 2}: the keyword arguments of every Vector"));
                }
                else for (auto& x : {Pf("noise_factor", nullptr, 0, 2), Pf("n_repeats", 1, 1, 5), Pf("dt", 0.05, 0.005, 0.5), Pf("virtual_time", 3.0, 0.1, 20),
                                     Pf("max_anchors_per_line", 100, 2, 500), Pf("padding", 3.0, 0, 10), Pf("stroke_width", 1.0, 0, 20)}) ps.push_back(x);
                ps.push_back(Pf("opacity", 1.0, 0, 1));
                return ps;
            };
            // ArrowVectorField(vector_config={...}): Vector(output, **vector_config)
            auto vector_factory = [](const std::string& text) -> std::function<MobPtr(const Vec3&)> {
                auto cfg = dict_of(text);
                if (cfg.empty()) return nullptr;
                return [cfg](const Vec3& dir) -> MobPtr {
                    auto* def = Registry::get().mobject("Vector");
                    json vals = Registry::get().default_params(def->params);
                    vals["direction"] = json::array({dir.x, dir.y, dir.z});
                    for (auto& [k, val] : cfg) {
                        const ParamDef* pd = def->param(k);
                        if (!pd) continue;
                        if (pd->kind == PK::Float) vals[k] = eval_number_text(val);
                        else if (pd->kind == PK::Int) vals[k] = (long long)std::llround(eval_number_text(val));
                        else if (pd->kind == PK::Bool) vals[k] = val == "True";
                        else vals[k] = val;
                    }
                    ParamReader r(def->params, vals);
                    BuildCtx ctx;
                    MobPtr m = def->build(r, ctx);
                    if (!m) return nullptr;
                    for (auto& [k, val] : cfg)
                        for (auto* f : m->family()) {
                            if (k == "stroke_opacity") f->stroke_opacity = eval_number_text(val);
                            else if (k == "fill_opacity") f->fill_opacity = eval_number_text(val);
                        }
                    return m;
                };
            };
            auto config = [vector_factory](const ParamReader& p) {
                FieldConfig c;
                c.func = p.s("func");
                // VectorField.scale_func(func, s) is lambda p: func(p * s), shift_func(func, v) is lambda p: func(p - v): written into func
                for (;;) {
                    std::string t = trimmed(c.func);
                    size_t open = t.find('(');
                    if (open == std::string::npos || t.back() != ')' || t.compare(0, 6, "lambda") == 0) break;
                    std::string head = t.substr(0, open);
                    bool scale = head.size() >= 11 && head.compare(head.size() - 11, 11, ".scale_func") == 0, shift = head.size() >= 11 && head.compare(head.size() - 11, 11, ".shift_func") == 0;
                    if (!scale && !shift) break;
                    auto args = top_level_split(t.substr(open + 1, t.size() - open - 2));
                    std::string inner = args.empty() ? "" : trimmed(args[0]);
                    size_t colon = inner.find(':');
                    if (args.size() != 2 || inner.compare(0, 6, "lambda") != 0 || colon == std::string::npos) break;
                    std::string name = trimmed(inner.substr(6, colon - 6)), body = inner.substr(colon + 1), out;
                    std::string arg = trimmed(args[1]);
                    size_t eq = arg.find('=');
                    if (eq != std::string::npos && arg.find_first_of("([") > eq) arg = trimmed(arg.substr(eq + 1));  // scalar=0.5
                    std::string with = scale ? "(" + name + " * (" + arg + "))" : "(" + name + " - np.array(" + arg + "))";
                    for (size_t i = 0; i < body.size();) {
                        bool word = body.compare(i, name.size(), name) == 0 && (i == 0 || !(std::isalnum((unsigned char)body[i - 1]) || body[i - 1] == '_' || body[i - 1] == '.')) &&
                                    (i + name.size() >= body.size() || !(std::isalnum((unsigned char)body[i + name.size()]) || body[i + name.size()] == '_'));
                        if (word && !name.empty()) { out += with; i += name.size(); } else out += body[i++];
                    }
                    c.func = "lambda " + name + ":" + out;
                }
                if (t_live_ctx && c.func.find(".get_") != std::string::npos) c.func = live_values(c.func, *t_live_ctx, nullptr, "");  // lambda p: p - charge.get_center()
                c.z_range = p.floats("z_range");
                c.three_dimensions = p.b("three_dimensions", false);
                if (p.is_set("vector_config")) { c.vector_config = p.s("vector_config"); c.make_vector = vector_factory(c.vector_config); }
                c.single_color = p.is_set("color");
                if (c.single_color) c.color = p.color("color");
                c.color_scheme = p.s("color_scheme");
                c.min_color_scheme_value = p.f("min_color_scheme_value", 0); c.max_color_scheme_value = p.f("max_color_scheme_value", 2);
                if (p.is_set("colors")) c.colors = colors_in(p.s("colors"));
                c.x_range = p.floats("x_range"); c.y_range = p.floats("y_range");
                c.length_func = p.s("length_func");
                c.opacity = p.f("opacity", 1);
                c.noise_factor = p.f("noise_factor", -1); c.n_repeats = p.i("n_repeats", 1); c.dt = p.f("dt", 0.05);
                c.virtual_time = p.f("virtual_time", 3); c.max_anchors_per_line = p.i("max_anchors_per_line", 100);
                c.padding = p.f("padding", 3); c.stroke_width = p.f("stroke_width", 1);
                return c;
            };
            v.push_back(M("ArrowVectorField", "Vector fields", field_params(true),
                          [config](auto& p, auto&) { return ArrowVectorField(config(p)); }, "A vector field drawn as arrows; func is a Python lambda."));
            v.push_back(M("StreamLines", "Vector fields", field_params(false),
                          [config](auto& p, auto&) { return StreamLines(config(p)); }, "The flow lines of a vector field."));
            v.push_back(M("VectorField", "Vector fields", {fn("func", "lambda pos: pos")},
                          [](auto& p, auto&) { auto m = VMobject::make("VectorField"); m->tex_string = p.s("func"); return m; }, "The base class of the vector fields: draws nothing."));
            v.push_back(M("ImplicitFunction", "Graphing",
                          {fn("func", "lambda x, y: x**2 + y**2 - 4"), P("x_range", PK::FloatList, nullptr), P("y_range", PK::FloatList, nullptr),
                           Pi("min_depth", 5, 1, 9), Pi("max_quads", 1500, 100, 20000), P("use_smoothing", PK::Bool, true)},
                          [](auto& p, auto&) {
                              return ImplicitFunction(p.s("func"), p.floats("x_range"), p.floats("y_range"), p.i("min_depth", 5), p.i("max_quads", 1500),
                                                      p.b("use_smoothing", true));
                          }, "The curve func(x, y) = 0; func is a Python lambda."));
        }
        // ---- three dimensions. The style parameters go to the faces the way Manim's constructors hand them on.
        {
            auto surface = [](const ParamReader& p, int default_resolution) {
                SurfaceConfig c;
                if (p.is_set("fill_color")) { c.fill_color = p.color("fill_color"); }
                if (p.is_set("fill_opacity")) c.fill_opacity = p.f("fill_opacity");
                if (p.is_set("stroke_color")) c.stroke_color = p.color("stroke_color");
                if (p.is_set("stroke_width")) c.stroke_width = p.f("stroke_width");
                if (p.is_set("stroke_opacity")) c.stroke_opacity = p.f("stroke_opacity");
                if (p.is_set("checkerboard_colors")) {
                    std::string cb = p.s("checkerboard_colors");
                    if (cb.find("False") != std::string::npos || cb.find("None") != std::string::npos) c.checkerboard_colors.clear();
                    else c.checkerboard_colors = colors_in(cb);
                }
                c.u_resolution = c.v_resolution = default_resolution;
                if (p.is_set("resolution") && p.raw("resolution").is_string() && p.s("resolution").find("None") != std::string::npos)
                    c.u_resolution = c.v_resolution = -1;  // resolution=None: Sphere's (24, 12) (also for a Dot3D), Torus' (24, 24)
                else if (p.is_set("resolution") && p.raw("resolution").is_string()) {
                    auto r = numbers_in(p.s("resolution"));
                    if (r.empty() || r[0] < 1 || r.back() < 1) throw std::runtime_error("resolution must be a number or a pair of numbers");
                    c.u_resolution = (int)r[0];
                    c.v_resolution = (int)r.back();
                }
                return c;
            };
            auto resolution = [](const char* def) { return P("resolution", PK::Python, nullptr, std::string("a number or (u, v); Manim's default is ") + def); };
            // Line3D / Arrow3D: an int is (2, resolution), a tuple is taken as it is (three_dimensions.py:1010)
            auto line_resolution = [](const ParamReader& p, int& u, int& v) {
                u = 2; v = 24;
                auto& r = p.raw("resolution");
                if (r.is_number()) { v = (int)r.get<double>(); return; }
                if (!r.is_string()) return;
                auto n = numbers_in(r.get<std::string>());
                if (n.empty() || n[0] < 1 || n.back() < 1) throw std::runtime_error("resolution must be a number or a pair of numbers");
                if (n.size() == 1) v = (int)n[0];
                else { u = (int)n[0]; v = (int)n.back(); }
            };
            auto checker = P("checkerboard_colors", PK::Python, nullptr, "e.g. [BLUE_D, BLUE_E], or False for one colour");
            auto range = [](const char* n, double lo, double hi) { return P(n, PK::FloatList, json::array({lo, hi})); };
            auto pair_of = [](const ParamReader& p, const char* n, double lo, double hi) {
                auto r = p.floats(n);
                return r.size() >= 2 ? r : std::vector<double>{lo, hi};
            };
            v.push_back(M("ThreeDVMobject", "Three dimensions", {}, [](auto&, auto&) { return ThreeDVMobject(); }));
            v.push_back(M("Surface", "Three dimensions",
                          {pos(P("func", PK::Python, "lambda u, v: np.array([u, v, np.sin(u) * np.cos(v)])", "a Python lambda (u, v) -> point")),
                           range("u_range", 0, 1), range("v_range", 0, 1), resolution("32"), checker,
                           P("should_make_jagged", PK::Bool, false, "straight edges between the corners (make_jagged)")},
                          [surface, pair_of](auto& p, auto&) {
                              Lambda f(p.s("func"));
                              if (f.arity() != 2) throw std::runtime_error("Surface: func takes two arguments (u, v)");
                              auto c = surface(p, 32);
                              c.should_make_jagged = p.b("should_make_jagged", false);
                              c.u_range = pair_of(p, "u_range", 0, 1);
                              c.v_range = pair_of(p, "v_range", 0, 1);
                              return Surface([&](double u, double w) {
                                  ExprValue a, b;
                                  a.v.x = u; b.v.x = w;
                                  ExprValue r = f.call({a, b});
                                  if (!r.is_vec) throw std::runtime_error("Surface: func must return a point, e.g. np.array([u, v, 0])");
                                  return r.v;
                              }, c);
                          }, "A surface func(u, v) made of shaded faces."));
            {
                auto d = M("plot_surface", "Made by a method",
                           {Pm("mobject", false), pos(P("function", PK::Python, "lambda u, v: np.sin(u) * np.cos(v)", "a Python lambda (u, v) -> height")),
                            range("u_range", 0, 1), range("v_range", 0, 1), resolution("32"), checker,
                            P("colorscale", PK::Python, nullptr, "[BLUE, GREEN, RED] or [(BLUE, -2), (RED, 2)]: colours the faces by their height"),
                            Pi("colorscale_axis", 2, 0, 2)},
                           [surface, pair_of](auto& p, BuildCtx& ctx) {
                               auto axes = ctx.lookup(p.s("mobject"));
                               if (!axes) throw std::runtime_error("there is no object named '" + p.s("mobject") + "'");
                               Lambda f(p.s("function"));
                               if (f.arity() != 2) throw std::runtime_error("plot_surface: function takes two arguments (u, v)");
                               auto c = surface(p, 32);
                               c.u_range = pair_of(p, "u_range", 0, 1);
                               c.v_range = pair_of(p, "v_range", 0, 1);
                               auto surf = Surface([&](double u, double w) { return coords_to_point(*axes, u, w, f.number(u, w)); }, c);
                               if (p.is_set("colorscale")) fill_by_value(*surf, *axes, p.i("colorscale_axis", 2), p.s("colorscale"));
                               return surf;
                           }, "axes.plot_surface(lambda u, v: ...): the surface z = function(u, v) in the coordinates of ThreeDAxes.");
                d.mobject_method = "plot_surface";
                v.push_back(d);
            }
            v.push_back(M("Sphere", "Three dimensions",
                          {Pv("center", V(ORIGIN)), Pf("radius", 1.0, 0.05, 5), resolution("(24, 12)"), range("u_range", 0, TAU), range("v_range", 0, PI), checker},
                          [surface, pair_of](auto& p, auto&) {
                              auto c = surface(p, -1);
                              c.u_range = pair_of(p, "u_range", 0, TAU);
                              c.v_range = pair_of(p, "v_range", 0, PI);
                              return Sphere(p.vec("center"), p.f("radius", 1), c);
                          }));
            v.push_back(M("Dot3D", "Three dimensions", {Pv("point", V(ORIGIN)), Pf("radius", 0.08, 0.01, 1), resolution("(8, 8)")},
                          [surface](auto& p, auto&) {
                              auto c = surface(p, 8);  // fill_opacity, stroke_width, checkerboard_colors... go to the Sphere
                              return Dot3D(p.vec("point"), p.f("radius", 0.08), p.color("color", Color{1, 1, 1, 1}), c.u_resolution, c.v_resolution, &c);
                          }));
            auto solid_style = [](const ParamReader& p, VMobject& m) {  // what apply_common would do, but for the faces
                // Cube(color=...): Manim's constructor colours the faces, then fill_color (BLUE) is set again: only the stroke is left
                if (p.is_set("color")) for (auto* x : m.family()) x->stroke_color = p.color("color");
                if (p.is_set("stroke_color")) for (auto* x : m.family()) x->stroke_color = p.color("stroke_color");
            };
            v.push_back(M("Cube", "Three dimensions", {Pf("side_length", 2.0, 0.1, 8)},
                          [solid_style](auto& p, auto&) {
                              auto m = Cube(p.f("side_length", 2), p.f("fill_opacity", 0.75), p.color("fill_color", parse_color("BLUE")), p.f("stroke_width", 0));
                              solid_style(p, *m);
                              return m;
                          }));
            v.push_back(M("Prism", "Three dimensions", {P("dimensions", PK::FloatList, json::array({3, 2, 1}))},
                          [solid_style](auto& p, auto&) {
                              auto d = p.floats("dimensions");
                              if (d.size() != 3) throw std::runtime_error("Prism: dimensions needs three numbers");
                              auto m = Prism({d[0], d[1], d[2]}, p.f("fill_opacity", 0.75), p.color("fill_color", parse_color("BLUE")), p.f("stroke_width", 0));
                              solid_style(p, *m);
                              return m;
                          }));
            v.push_back(M("Cone", "Three dimensions",
                          {Pf("base_radius", 1.0, 0.05, 5), Pf("height", 1.0, 0.05, 8), Pv("direction", V(OUT)), P("show_base", PK::Bool, false),
                           range("v_range", 0, TAU), Pf("u_min", 0.0, 0, 5), checker, resolution("32")},
                          [surface, pair_of](auto& p, auto&) {
                              auto c = surface(p, 32);
                              if (!p.is_set("checkerboard_colors")) c.checkerboard_colors.clear();
                              return Cone(p.f("base_radius", 1), p.f("height", 1), p.vec("direction", OUT), p.b("show_base"), pair_of(p, "v_range", 0, TAU),
                                          p.f("u_min", 0), c);
                          }));
            v.push_back(M("Cylinder", "Three dimensions",
                          {Pf("radius", 1.0, 0.05, 5), Pf("height", 2.0, 0.05, 8), Pv("direction", V(OUT)), range("v_range", 0, TAU),
                           P("show_ends", PK::Bool, true), resolution("(24, 24)"), checker},
                          [surface, pair_of](auto& p, auto&) {
                              return Cylinder(p.f("radius", 1), p.f("height", 2), p.vec("direction", OUT), pair_of(p, "v_range", 0, TAU), p.b("show_ends", true),
                                              surface(p, 24));
                          }));
            // start / end: a point, or a mobject (its centre, then its boundary point towards the other end: Line3D.pointify)
            v.push_back(M("Line3D", "Three dimensions", {Pend("start", LEFT), Pend("end", RIGHT), Pf("thickness", 0.02, 0.005, 0.5), resolution("(2, 24)"), checker},
                          [surface, line_resolution](auto& p, BuildCtx& ctx) {
                              Vec3 s0, e0;
                              line_endpoints(p, ctx, s0, e0);
                              Color c = p.color("color");
                              auto cfg = surface(p, 24);  // the keyword arguments of the Cylinder
                              int u, rv;
                              line_resolution(p, u, rv);
                              return Line3D(s0, e0, p.f("thickness", 0.02), p.is_set("color") ? &c : nullptr, rv, &cfg, u);
                          }));
            v.push_back(M("Arrow3D", "Three dimensions",
                          {Pend("start", LEFT), Pend("end", RIGHT), Pf("thickness", 0.02, 0.005, 0.5), Pf("height", 0.3, 0.05, 2),
                           Pf("base_radius", 0.08, 0.01, 1), resolution("(2, 24)"), checker},
                          [surface, line_resolution](auto& p, BuildCtx& ctx) {
                              Vec3 s0, e0;
                              line_endpoints(p, ctx, s0, e0);
                              auto cfg = surface(p, 24);
                              int u, rv;
                              line_resolution(p, u, rv);
                              return Arrow3D(s0, e0, p.f("thickness", 0.02), p.f("height", 0.3), p.f("base_radius", 0.08),
                                             p.color("color", Color{1, 1, 1, 1}), rv, &cfg, u);
                          }));
            // Line3D.parallel_to(line, point=ORIGIN, length=5) / perpendicular_to(...): classmethods that build a Line3D
            for (bool perpendicular : {false, true}) {
                std::string name = perpendicular ? "Line3D.perpendicular_to" : "Line3D.parallel_to";
                v.push_back(M(name, "Three dimensions",
                              {Pm("line"), Pv("point", V(ORIGIN)), Pf("length", 5.0, 0.1, 20), Pf("thickness", 0.02, 0.005, 0.5), resolution("(2, 24)"), checker},
                              [surface, line_resolution, perpendicular](auto& p, BuildCtx& ctx) -> MobPtr {
                                  auto line = ctx.lookup(p.s("line"));
                                  if (!line || !line->attrs.count("start_x")) throw std::runtime_error("Line3D.parallel_to / perpendicular_to need a Line3D");
                                  auto a = [&](const char* k) { return line->attrs.at(k); };
                                  Vec3 start{a("start_x"), a("start_y"), a("start_z")}, end{a("end_x"), a("end_y"), a("end_z")}, vect = end - start;
                                  Vec3 point = p.vec("point"), dir;
                                  double length = p.f("length", 5);
                                  if (!perpendicular) dir = vect.normalized();
                                  else {
                                      Vec3 norm = vect.cross(point - start);
                                      if (norm.norm() == 0) throw std::runtime_error("Line3D.perpendicular_to: could not find the perpendicular");
                                      Vec3 direction = (start - end).cross(norm);  // perpendicular_bisector([start, end], norm)
                                      dir = (direction * -2.0).normalized();      // normalize(end - start) of the bisector
                                  }
                                  Color c = p.color("color");
                                  auto cfg = surface(p, 24);
                                  int u, rv;
                                  line_resolution(p, u, rv);
                                  return Line3D(point + dir * (length / 2), point - dir * (length / 2), p.f("thickness", 0.02), p.is_set("color") ? &c : nullptr,
                                                rv, &cfg, u);
                              }, perpendicular ? "Line3D.perpendicular_to(line, point, length)" : "Line3D.parallel_to(line, point, length)"));
            }
            v.push_back(M("Torus", "Three dimensions",
                          {Pf("major_radius", 3.0, 0.2, 6), Pf("minor_radius", 1.0, 0.05, 3), range("u_range", 0, TAU), range("v_range", 0, TAU),
                           resolution("(24, 24)"), checker},
                          [surface, pair_of](auto& p, auto&) {
                              auto c = surface(p, 24);
                              c.u_range = pair_of(p, "u_range", 0, TAU);
                              c.v_range = pair_of(p, "v_range", 0, TAU);
                              return Torus(p.f("major_radius", 3), p.f("minor_radius", 1), c);
                          }));
            auto faces_config = P("faces_config", PK::Python, nullptr, "style of the faces, e.g. {\"fill_opacity\": 1, \"fill_color\": RED}");
            auto graph_config = P("graph_config", PK::Python, nullptr, "the graph of vertices and edges: {\"vertex_config\": {\"radius\": 0.1, \"color\": RED}, \"edge_config\": {\"stroke_opacity\": 1}}");
            // faces_config / graph_config: styles for the faces, the vertex dots and the edge lines
            auto poly_style = [](const ParamReader& p, BuildCtx& c) {
                PolyhedronStyle st;
                if (p.is_set("faces_config")) st.faces = style_function(py_dict_items(p.s("faces_config")), c, "faces_config", {"shade_in_3d"});
                if (p.is_set("graph_config")) {
                    for (auto& [k, val] : py_dict_items(p.s("graph_config"))) {
                        if (k == "vertex_config") {
                            auto items = py_dict_items(val);
                            for (auto& [vk, vv] : items) { double r = 0; if (vk == "radius" && number_value(vv, r)) st.vertex_radius = r; }
                            st.vertices = style_function(items, c, "graph_config vertex_config", {"radius", "shade_in_3d"});
                        } else if (k == "edge_config") st.edges = style_function(py_dict_items(val), c, "graph_config edge_config");
                        else if (k == "vertex_type" && (val == "Dot3D" || val == "Dot")) st.flat_vertices = val == "Dot";
                        else if (c.warnings) c.warnings->push_back("graph_config: '" + k + "' is not supported and was ignored (vertex_config, edge_config)");
                    }
                }
                return st;
            };
            v.push_back(M("Polyhedron", "Three dimensions",
                          {pos(P("vertex_coords", PK::PointList, json::array({V({1, 1, 1}), V({1, -1, -1}), V({-1, 1, -1}), V({-1, -1, 1})}))),
                           pos(P("faces_list", PK::Python, "[[0, 1, 2], [3, 0, 2], [0, 1, 3], [3, 1, 2]]", "one list of vertex numbers per face")),
                           faces_config, graph_config},
                          [poly_style](auto& p, BuildCtx& c) {
                              std::vector<std::vector<int>> faces;
                              for (auto& row : rows_of(p.s("faces_list"))) {
                                  std::vector<int> f;
                                  for (auto& item : row) f.push_back(std::atoi(item.c_str()));
                                  faces.push_back(f);
                              }
                              auto st = poly_style(p, c);
                              return Polyhedron(p.points("vertex_coords"), faces, &st);
                          }));
            struct Solid { const char* name; MobPtr (*make)(double, const PolyhedronStyle*); };
            for (Solid s : {Solid{"Tetrahedron", Tetrahedron}, Solid{"Octahedron", Octahedron}, Solid{"Icosahedron", Icosahedron}, Solid{"Dodecahedron", Dodecahedron}})
                v.push_back(M(s.name, "Three dimensions", {Pf("edge_length", 1.0, 0.1, 6), faces_config, graph_config},
                              [s, poly_style](auto& p, BuildCtx& c) { auto st = poly_style(p, c); return s.make(p.f("edge_length", 1), &st); }));
            auto hull_points = P("points", PK::PointList, json::array({V({-1, -1, -1}), V({1, -1, -1}), V({0, 1, -1}), V({0, 0, 1})}));
            hull_points.positional = hull_points.variadic = true;
            v.push_back(M("ConvexHull3D", "Three dimensions", {hull_points, Pf("tolerance", 1e-5, 0, 0.01), faces_config, graph_config},
                          [poly_style](auto& p, BuildCtx& c) { auto st = poly_style(p, c); return ConvexHull3D(p.points("points"), p.f("tolerance", 1e-5), &st); }));
            v.push_back(M("ThreeDAxes", "Coordinate systems",
                          {P("x_range", PK::FloatList, json::array({-6, 6, 1})), P("y_range", PK::FloatList, json::array({-5, 5, 1})),
                           P("z_range", PK::FloatList, json::array({-4, 4, 1})), Pf("x_length", 10.5, 0.5, 14), Pf("y_length", 10.5, 0.5, 14),
                           Pf("z_length", 6.5, 0.5, 14), P("tips", PK::Bool, true), Pi("num_axis_pieces", 20, 1, 100),
                           P("axis_config", PK::Python, nullptr, "e.g. {\"include_numbers\": True, \"font_size\": 24, \"color\": BLUE}"),
                           P("x_axis_config", PK::Python, nullptr), P("y_axis_config", PK::Python, nullptr), P("z_axis_config", PK::Python, nullptr),
                           Pv("z_normal", V(DOWN)), Pv("light_source", V(Vec3{-7, -9, 10}), "default 9 * DOWN + 7 * LEFT + 10 * OUT")},
                          [](auto& p, BuildCtx& c) {
                              std::vector<double> ranges[3] = {p.floats("x_range"), p.floats("y_range"), p.floats("z_range")};
                              const char* lengths[3] = {"x_length", "y_length", "z_length"};
                              const double length_default[3] = {10.5, 10.5, 6.5};
                              const char* own[3] = {"x_axis_config", "y_axis_config", "z_axis_config"};
                              NumberLineOptions o[3];
                              for (int axis = 0; axis < 3; ++axis) {
                                  auto& r = ranges[axis];
                                  while (r.size() < 3) r.push_back(1);
                                  o[axis].x_min = r[0]; o[axis].x_max = r[1]; o[axis].x_step = r[2];
                                  o[axis].length = p.f(lengths[axis], length_default[axis]);
                                  o[axis].include_tip = p.b("tips", true);
                                  o[axis].numbers_to_exclude = {0};
                                  if (axis == 1) { o[axis].rotation = PI / 2; o[axis].label_direction = LEFT; }
                                  static const char* range_names[3] = {"x_range", "y_range", "z_range"};
                                  o[axis].num_decimal_places = range_decimal_places(p, range_names[axis], r[2]);
                                  if (p.is_set("axis_config")) apply_nl_dict(o[axis], dict_of(p.s("axis_config")), "ThreeDAxes", &c);
                                  if (p.is_set(own[axis])) apply_nl_dict(o[axis], dict_of(p.s(own[axis])), "ThreeDAxes", &c);
                                  o[axis].exclude_origin_tick = o[axis].scale_base <= 0;
                              }
                              return ThreeDAxes(o[0], o[1], o[2], p.i("num_axis_pieces", 20), p.vec("z_normal", DOWN), p.vec("light_source", Vec3{-7, -9, 10}));
                          }));
        }
        // ---- logo, point cloud, mobjects that change with time
        v.push_back(M("ManimBanner", "Logo", {P("dark_theme", PK::Bool, true)}, [](auto& p, auto&) { return ManimBanner(p.b("dark_theme", true)); },
                      "Manim's logo (the shapes and the M; create() and expand() need Python Manim)."));
        v.push_back(M("PointCloudDot", "Point cloud mobject", {Pv("center", V(ORIGIN)), Pf("radius", 2.0, 0.1, 6), Pf("density", 10.0, 1, 50)},
                      [](auto& p, auto&) {
                          return PointCloudDot(p.vec("center"), p.f("radius", 2), p.f("stroke_width", 2), p.f("density", 10), p.color("color", Color{1, 1, 0, 1}));
                      }, "A disc of points, drawn as pixels."));
        v.push_back(M("AnimatedBoundary", "Changing",
                      {Pm("vmobject"), P("colors", PK::Python, nullptr, "e.g. [BLUE_D, BLUE_B, BLUE_E, GREY_BROWN]"), Pf("max_stroke_width", 3.0, 0.5, 12),
                       Pf("cycle_rate", 0.5, 0.05, 4), P("back_and_forth", PK::Bool, true), P("draw_rate_func", PK::RateFunc, nullptr),
                       P("fade_rate_func", PK::RateFunc, nullptr)},
                      [](auto& p, auto& c) -> MobPtr {
                          auto target = c.lookup(p.s("vmobject"));
                          if (!target) return nullptr;
                          BoundaryConfig b;
                          if (p.is_set("colors")) b.colors = colors_in(p.s("colors"));
                          b.max_stroke_width = p.f("max_stroke_width", 3);
                          b.cycle_rate = p.f("cycle_rate", 0.5);
                          b.back_and_forth = p.b("back_and_forth", true);
                          b.draw_rate_func = p.s("draw_rate_func", "smooth");
                          b.fade_rate_func = p.s("fade_rate_func", "smooth");
                          // update_boundary_copies (changing.py:86) is an updater that takes dt: it draws the state of total_time
                          // and then adds dt, so the time stands still while the updaters do (a frozen wait, suspend_updating,
                          // out of the scene)
                          auto g = AnimatedBoundary(target, b);
                          if (auto draw = g->time_updater) {
                              g->time_updater = nullptr;
                              g->updaters.push_back(std::make_shared<const std::function<void(VMobject&, double)>>([draw](VMobject& self, double dt) {
                                  double& total = self.attrs["total_time"];
                                  (*draw)(self, total);
                                  total += dt;
                              }));
                              g->updater_sources.resize(g->updaters.size());
                              g->updater_sources.back() = "__animated_boundary__";
                          }
                          return g;
                      }, "Coloured strokes that keep running around a mobject while it is in the scene."));
        v.push_back(M("TracedPath", "Changing",
                      {pos(P("traced_point_func", PK::Python, "dot.get_center", "a point of an object: dot.get_center, line.get_end, ...")),
                       Pf("dissipating_time", nullptr, 0.1, 10)},
                      [](auto& p, BuildCtx& ctx) {
                          auto m = TracedPath({}, p.f("stroke_width", 2), p.color("stroke_color", Color{1, 1, 1, 1}));
                          // stroke_opacity=[0, 1] goes to the VMobject (changing.py:134): one opacity per colour row, a gradient along the mobject
                          std::vector<double> ops;
                          if (p.raw("stroke_opacity").is_array())
                              for (auto& x : p.raw("stroke_opacity")) if (x.is_number()) ops.push_back(x.template get<double>());
                          if (ops.empty() && p.raw("extra_kwargs").is_string()) {
                              std::smatch mm;
                              std::string ek = p.raw("extra_kwargs").template get<std::string>();
                              if (std::regex_search(ek, mm, std::regex(R"(stroke_opacity\s*=\s*[\[\(]([^\]\)]*)[\]\)])"))) {
                                  std::stringstream ss(mm[1].str());
                                  std::string tok;
                                  while (std::getline(ss, tok, ',')) { try { ops.push_back(std::stod(tok)); } catch (std::exception&) {} }
                              }
                          }
                          if (ops.size() >= 2) m->stroke_opacities = ops;
                          if (ops.size() == 1) m->stroke_opacity = ops[0];
                          // TracedPath.update_path (changing.py:160) is an updater that takes dt: one line to the point at every call
                          // (also those with dt = 0 at the start of a wait and after a play), and with dissipating_time the oldest
                          // curve goes at every call once `time` (which starts at 1 and adds up dt) is more than that ahead.
                          std::string text = p.raw("traced_point_func").is_string() ? p.raw("traced_point_func").template get<std::string>() : "";
                          if (text.compare(0, 6, "lambda") == 0 && text.find(':') != std::string::npos) text.erase(0, text.find(':') + 1);
                          std::string flat = text;  // dot.get_center, lambda: dot.get_end(): target.method
                          flat.erase(std::remove_if(flat.begin(), flat.end(), [](char ch) { return ch == ' ' || ch == '(' || ch == ')'; }), flat.end());
                          const size_t dot = flat.rfind('.');
                          const std::string target = dot == std::string::npos ? flat : flat.substr(0, dot), method = dot == std::string::npos ? "" : flat.substr(dot + 1);
                          const double dissipating = p.f("dissipating_time", 0);
                          if (dissipating != 0) m->attrs["trace_time"] = 1;
                          const BuildCtx c = ctx;
                          m->updaters.push_back(std::make_shared<const std::function<void(VMobject&, double)>>([=](VMobject& path, double dt) {
                              static const std::map<std::string, Vec3> edges = {{"get_center", ORIGIN}, {"get_top", UP}, {"get_bottom", DOWN}, {"get_left", LEFT}, {"get_right", RIGHT}};
                              const bool end = method == "get_start" || method == "get_end";
                              MobPtr of = (end || edges.count(method)) && c.lookup ? c.lookup(target) : nullptr;
                              Vec3 q;
                              if (of) {
                                  Vec3 ls, le;
                                  line_ends(*of, ls, le);  // get_start / get_end: the tip point of an arrow, the first / last dash of a DashedLine
                                  q = method == "get_start" ? ls : method == "get_end" ? le : of->get_critical_point(edges.at(method));
                              } else {  // any other zero-argument callable: lambda: d.get_center() + UP, lambda: np.array([tr.get_value(), 1, 0])
                                  if (text.find_first_not_of(" \t") == std::string::npos) throw std::runtime_error("TracedPath: traced_point_func is empty");
                                  if (text.find('(') == std::string::npos)
                                      throw std::runtime_error("TracedPath: traced_point_func must be like dot.get_center (get_start, get_end, get_top, ...) of an object, or a lambda");
                                  BuildCtx sc = c;
                                  if (!eval_point_expression(text, sc, q)) throw std::runtime_error("TracedPath: cannot evaluate traced_point_func " + text);
                              }
                              if (!path.has_points()) path.start_new_path(q);
                              path.add_line_to(q);
                              if (dissipating != 0) {
                                  double& time = path.attrs["trace_time"];
                                  time += dt;
                                  if (time - 1 > dissipating) path.points.erase(path.points.begin(), path.points.begin() + (long long)std::min<size_t>(4, path.points.size()));
                              }
                          }));
                          m->updater_sources.resize(m->updaters.size());
                          m->updater_sources.back() = "__traced_path__";
                          return m;
                      }, "The path a point of another object has taken since this was added to the scene."));
        // ---- boolean operations
        {
            auto shapes = P("vmobjects", PK::MobjectList, json::array());
            shapes.positional = shapes.variadic = true;
            for (const char* name : {"Union", "Intersection"})
                v.push_back(M(name, "Boolean operations", {shapes}, [name](auto& p, BuildCtx& ctx) -> MobPtr {
                    std::vector<MobPtr> keep;
                    std::vector<const VMobject*> in;
                    for (auto& id : p.strings("vmobjects"))
                        if (auto m = ctx.lookup(id)) { keep.push_back(m); in.push_back(m.get()); }
                    return in.size() < 2 ? nullptr : BooleanOperation(name, in);
                }));
            for (const char* name : {"Difference", "Exclusion"})
                v.push_back(M(name, "Boolean operations", {Pm("subject"), Pm("clip")}, [name](auto& p, BuildCtx& ctx) -> MobPtr {
                    auto a = ctx.lookup(p.s("subject")), b = ctx.lookup(p.s("clip"));
                    return a && b ? BooleanOperation(name, {a.get(), b.get()}) : nullptr;
                }));
        }
        for (bool directed : {false, true})
            v.push_back(M(directed ? "DiGraph" : "Graph", "Graphs",
                          {pos(P("vertices", PK::Python, "[1, 2, 3, 4]", "a list of numbers or strings")),
                           pos(P("edges", PK::Python, "[(1, 2), (2, 3), (3, 4), (4, 1)]", "a list of pairs of vertices")),
                           P("labels", PK::Python, nullptr, "True, or {vertex: MathTex(\"a\"), ...}"),
                           P("label_fill_color", PK::Color, "#000000"),
                           P("layout", PK::Python, "\"spring\"", "\"spring\", \"circular\", \"shell\", \"spiral\", \"random\", \"spectral\", \"kamada_kawai\", \"partite\", \"planar\", \"tree\" or {vertex: [x, y, 0], ...}"),
                           Pf("layout_scale", 2.0, 0.2, 6),
                           P("layout_config", PK::Python, nullptr, "e.g. {\"seed\": 3} or {\"nlist\": [[1, 2], [3, 4]]}"),
                           P("vertex_config", PK::Python, nullptr, "{\"fill_color\": RED} for all, or {vertex: {\"fill_color\": RED}}"),
                           P("partitions", PK::Python, nullptr, "[[1, 2], [3, 4]] for the partite layout"),
                           P("root_vertex", PK::Python, nullptr, "the root of the tree layout"),
                           P("edge_config", PK::Python, nullptr, "{\"stroke_color\": RED, \"tip_config\": {...}} for all, or {(u, v): {...}}")},
                          [directed](auto& p, BuildCtx& ctx) { return Graph(graph_config_from(p, ctx, directed)); }, directed ? "Vertices joined by arrows." : "Vertices joined by lines."));
        v.push_back(M("VDict", "Groups", {pos(P("mapping_or_iterable", PK::Python, "{}", "e.g. {\"a\": circle, \"b\": square}")), P("show_keys", PK::Bool, false)},
                      [](auto& p, BuildCtx& ctx) {
                          auto g = VMobject::make("VDict");
                          std::string text = p.s("mapping_or_iterable");
                          auto items = vdict_pairs(text);
                          if (p.b("show_keys")) g->attrs["show_keys"] = 1;  // (members added later get their key label too)
                          for (auto& [k, val] : items) {
                              auto m = ctx.lookup(val);
                              if (!m) throw std::runtime_error("VDict: there is no object named '" + val + "'");
                              if (p.b("show_keys")) {  // Manim adds the key to the member itself
                                  auto key = Tex({k});
                                  key->next_to(*m, LEFT);
                                  m->add(key);
                              }
                              g->add(m);
                              g->dict_keys.push_back(k);
                          }
                          return g;
                      }, "A group whose members have names."));
        {   // PGroup(*pmobs) (point_cloud_mobject.py:310): the members are added like a Group's
            auto mobs = P("mobjects", PK::MobjectList, json::array());
            mobs.positional = mobs.variadic = true;
            v.push_back(M("PGroup", "Groups", {mobs}, [](auto& p, BuildCtx& ctx) {
                auto g = VGroup();
                g->type_name = "PGroup";
                for (auto& id : p.strings("mobjects"))
                    if (auto m = ctx.lookup(id)) g->add(m);
                return g;
            }, "Groups point clouds; animating the group animates its members."));
        }
        v.push_back(M("TipableVMobject", "Other", {}, [](auto&, auto&) { return VMobject::make("TipableVMobject"); }, "An empty object."));
        // PMobject / Mobject1D / Mobject2D: an empty point cloud; add_points / add_line / ... fill it (point_cloud_mobject.py:53-380)
        for (const char* name : {"PMobject", "Mobject1D", "Mobject2D"}) {
            std::vector<ParamDef> ps;
            if (std::string(name) != "PMobject") ps.push_back(Pf("density", std::string(name) == "Mobject1D" ? 10.0 : 25.0, 1, 100));
            v.push_back(M(name, "Point cloud mobject", ps, [name](auto& p, auto&) {
                auto m = VMobject::make(name);
                m->point_cloud = true;
                m->stroke_color = m->fill_color = p.color("color", Color{1, 1, 1, 1});
                m->stroke_width = p.f("stroke_width", 4);
                if (std::string(name) != "PMobject") m->attrs["density"] = p.f("density", std::string(name) == "Mobject1D" ? 10.0 : 25.0);
                return m;
            }, "An empty point cloud."));
        }
        v.push_back(M("CurvesAsSubmobjects", "Geometry", {Pm("vmobject")}, [](auto& p, BuildCtx& ctx) -> MobPtr {
            auto m = ctx.lookup(p.s("vmobject"));
            return m ? CurvesAsSubmobjects(*m) : nullptr;
        }, "Every curve of an object as its own submobject."));
        v.push_back(M("VectorizedPoint", "Geometry", {pos(Pv("location", V(ORIGIN))), Pf("artificial_width", 0.01, 0, 1), Pf("artificial_height", 0.01, 0, 1)},
                      [](auto& p, auto&) { return VectorizedPoint(p.vec("location"), p.f("artificial_width"), p.f("artificial_height")); },
                      "An invisible point (useful as a transform source or target)."));
        v.push_back(M("Point", "Geometry", {pos(Pv("location", V(ORIGIN)))}, [](auto& p, auto&) {
            // Point(PMobject): one point drawn as a small square of stroke_width (4) pixels, colour BLACK by default (point_cloud_mobject.py:399)
            auto m = VMobject::make("Point");
            m->point_cloud = true;
            m->points = {p.vec("location")};
            m->stroke_color = m->fill_color = p.color("color", Color{0, 0, 0, 1});
            m->stroke_width = p.f("stroke_width", 4);
            return m;
        }));
        {
            auto fn = P("func", PK::Python, "lambda: Dot(tracker.get_value() * RIGHT)", "a lambda returning a mobject; it is called again at every frame");
            fn.positional = fn.required = true;
            v.push_back(M("always_redraw", "Other", {fn}, [](auto& p, auto& c) -> MobPtr {
                std::string f = p.s("func");
                auto m = redrawn(f, c);
                BuildCtx c2 = c;
                // Manim's updater is `lambda _: mob.become(func())`: it draws the original again, also when a copy is asked to
                // update. The copies an animation goes between stay as they are, so a FadeIn fades (and shows no change of
                // the scene until it ends).
                std::weak_ptr<VMobject> original = m;
                m->updaters.push_back(std::make_shared<const std::function<void(VMobject&, double)>>(
                    [f, c2, original](VMobject& self, double) mutable {
                        if (original.lock().get() != &self) return;
                        auto made = redrawn(f, c2);
                        self.become_aligned(*made);
                        // (what this engine keeps beside the points and reads again later: where a number line is, the function of a graph)
                        auto fa = self.family();
                        auto fb = static_cast<const VMobject&>(*made).family();
                        if (fa.size() == fb.size())
                            for (size_t k = 0; k < fa.size(); ++k) {
                                fa[k]->attrs = fb[k]->attrs; fa[k]->attr_text = fb[k]->attr_text;
                                fa[k]->curve = fb[k]->curve; fa[k]->underlying_function = fb[k]->underlying_function;
                            }
                    }));
                return m;
            }, "always_redraw(lambda: ...): a mobject that is built again at every frame."));
        }
        for (const char* name : {"ValueTracker", "ComplexValueTracker"})
            v.push_back(M(name, "Other", {[name] { auto d = pos(Pf("value", 0.0)); d.or_complex = std::string(name) == "ComplexValueTracker"; return d; }()},
                          [name](auto& p, auto&) {
                auto& r = p.raw("value");
                double re = r.is_array() && r.size() >= 2 ? r[0].template get<double>() : p.f("value"), im = r.is_array() && r.size() >= 2 ? r[1].template get<double>() : 0;
                auto m = VectorizedPoint({re, im, 0});  // Manim keeps the value in the first point as well (ComplexValueTracker: (re, im))
                m->type_name = name;
                return m;
            }, "A number that animations can change (not drawn). ComplexValueTracker holds a complex number as (re, im)."));
        for (const char* name : {"VMobject", "Mobject"})
            v.push_back(M(name, "Other", {}, [name](auto&, auto&) { return VMobject::make(name); }, "An empty object."));
        v.push_back(M("ImageMobject", "Images",
                      {pos(P("filename_or_array", PK::String, "", "a picture file (PNG, JPEG, GIF, BMP), or an array of pixels (np.uint8([[0, 255], [100, 30]]))")), Pf("scale_to_resolution", 1080.0, 100, 4320),
                       P("invert", PK::Bool, false),
                       P("image_mode", PK::String, "RGBA", "Pillow's mode the file is read in: \"RGBA\", \"RGB\" (no transparency) or \"L\" (grey)"), P("resampling_algorithm", PK::Python, nullptr, "RESAMPLING_ALGORITHMS['nearest'], 'linear' or 'cubic' (the default)")},
                      [](auto& p, auto&) -> MobPtr {
                          auto with_algorithm = [&p](MobPtr m) {  // AbstractImageMobject(resampling_algorithm=Resampling.BICUBIC)
                              if (m && p.is_set("resampling_algorithm")) m->attrs["resampling_algorithm"] = resampling_value(p.raw("resampling_algorithm"));
                              return m;
                          };
                          const json& raw = p.raw("filename_or_array");
                          if (raw.is_array() && !raw.empty()) {
                              // an array of pixels (image_mobject.py:198, utils/images.py:58 change_to_rgba_array): grey (rows of numbers),
                              // one, three or four channels per pixel; grey and RGB get an opaque alpha
                              int h = (int)raw.size(), w = 0, ch = 1;
                              for (auto& row : raw) {
                                  if (!row.is_array() || row.empty()) throw std::runtime_error("ImageMobject: the array must be a list of rows");
                                  w = std::max(w, (int)row.size());
                                  if (row[0].is_array()) ch = std::max(ch, (int)row[0].size());
                              }
                              if (ch != 1 && ch != 3 && ch != 4) throw std::runtime_error("ImageMobject: the pixels of the array need 1, 3 or 4 channels");
                              auto im = std::make_shared<ImageData>();
                              im->width = w; im->height = h;
                              im->pixels.assign((size_t)w * h * 4, 0);
                              auto byte = [](const json& v) { return (int)((long long)std::llround(v.is_number() ? v.get<double>() : 0.0) & 255); };
                              for (int y = 0; y < h; ++y)
                                  for (int x = 0; x < w; ++x) {
                                      if (x >= (int)raw[y].size()) throw std::runtime_error("ImageMobject: the rows of the array differ in length");
                                      const json& px = raw[y][x];
                                      int c[4] = {0, 0, 0, 255};
                                      if (px.is_array()) {
                                          if ((int)px.size() != ch) throw std::runtime_error("ImageMobject: the pixels of the array differ in size");
                                          if (ch == 1) c[0] = c[1] = c[2] = byte(px[0]);
                                          else for (int k = 0; k < ch; ++k) c[k] = byte(px[k]);
                                      } else c[0] = c[1] = c[2] = byte(px);
                                      if (p.b("invert")) for (int k = 0; k < 3; ++k) c[k] = 255 - c[k];
                                      unsigned char* d = &im->pixels[((size_t)y * w + x) * 4];  // premultiplied BGRA
                                      d[0] = (unsigned char)std::lround(c[2] * c[3] / 255.0);
                                      d[1] = (unsigned char)std::lround(c[1] * c[3] / 255.0);
                                      d[2] = (unsigned char)std::lround(c[0] * c[3] / 255.0);
                                      d[3] = (unsigned char)c[3];
                                  }
                              return with_algorithm(ImageMobjectFromData(im, p.f("scale_to_resolution", 1080)));
                          }
                          if (p.s("filename_or_array").empty()) return nullptr;
                          return with_algorithm(ImageMobject(p.s("filename_or_array"), p.f("scale_to_resolution", 1080), p.b("invert"), p.s("image_mode", "RGBA")));
                      }, "A picture (a file or an array of pixels)."));
        v.push_back(M("VMobjectFromSVGPath", "Geometry", {pos(P("path_obj", PK::Python, "se.Path(\"M 0 0 L 2 0 L 1 1.5 Z\")"))},
                      [](auto& p, auto&) -> MobPtr {
                          // the path data: the string inside se.Path("..."), or the text itself
                          std::string t = p.s("path_obj"), d = t;
                          size_t a = t.find_first_of("\"'");
                          if (a != std::string::npos) {
                              size_t b = t.find(t[a], a + 1);
                              if (b != std::string::npos) d = t.substr(a + 1, b - a - 1);
                          }
                          auto m = VMobject::make("VMobjectFromSVGPath");
                          m->points = svg_path_points(d);
                          return m;
                      }, "The curve of an SVG path (svgelements' Path), in the path's own coordinates."));
        v.push_back(M("ArrowTip", "Geometry", {}, [](auto&, auto&) -> MobPtr {
            throw std::runtime_error("ArrowTip is the base class of the tips: Manim raises 'Has to be implemented in inheriting subclasses.' Use ArrowTriangleFilledTip, StealthTip...");
        }, "Base class of the arrow tips; not a mobject of its own (Manim raises an error)."));
        v.push_back(M("ImageMobjectFromCamera", "Image mobject", {pos(P("camera", PK::Python, "self.zoomed_camera"))},
                      [](auto& p, auto& c) -> MobPtr {
                          // the camera is known by its frame: self.zoomed_camera is the object the importer makes for
                          // self.zoomed_camera.frame ("zoomed_frame"); an object id works too
                          std::string cam = p.s("camera");
                          MobPtr frame = c.lookup(cam);
                          if (!frame && cam.find("zoomed_camera") != std::string::npos) frame = c.lookup("zoomed_frame");
                          if (!frame) throw std::runtime_error("ImageMobjectFromCamera: '" + cam + "' is not a camera of this scene (use self.zoomed_camera in a ZoomedScene)");
                          auto m = std::make_shared<VMobject>();
                          m->type_name = "ImageMobjectFromCamera";
                          // AbstractImageMobject.reset_points: 3 high, as wide as the camera's picture is at that moment, and
                          // that is still the whole frame's shape (16:9) until the zoomed camera has rendered once
                          double h = 3, w = h * 16.0 / 9.0;
                          m->points = {Vec3(-w / 2, h / 2, 0), Vec3(w / 2, h / 2, 0), Vec3(-w / 2, -h / 2, 0), Vec3(w / 2, -h / 2, 0)};
                          auto black = std::make_shared<ImageData>();
                          black->width = black->height = 2;
                          black->pixels.assign(16, 0);
                          for (int i = 3; i < 16; i += 4) black->pixels[(size_t)i] = 255;
                          m->image = black;
                          m->fill_opacity = 1;
                          m->stroke_width = 0;
                          m->view_of = frame;  // the renderer fills the picture in (capture_views)
                          return m;
                      }, "A picture of what a camera sees (the zoomed camera of a ZoomedScene)."));
        auto svg_height = Pf("height", 2.0, 0.1, 8);
        svg_height.or_none = true;  // height=None: the file's own size (stored as 0)
        v.push_back(M("SVGMobject", "Geometry",
                      {pos(P("file_name", PK::String, "")), svg_height, Pf("width", nullptr, 0.1, 14),
                       P("should_center", PK::Bool, true),
                       P("svg_default", PK::Python, nullptr, "{\"color\": None, \"opacity\": None, \"fill_color\": None, ...}: the style of what the file gives none"),
                       P("path_string_config", PK::Python, nullptr, "{\"stroke_color\": RED}: the arguments of the paths")},
                      [](auto& p, auto&) -> MobPtr {
                          if (p.s("file_name").empty()) return nullptr;
                          bool w = p.is_set("width");
                          std::map<std::string, std::string> base = {{"stroke-width", "0"}};
                          if (p.is_set("svg_default")) {  // generate_config_style_dict: str(value) of what is not None, the special key last
                              const std::string text = p.s("svg_default");
                              auto cfg = dict_of(text);
                              base.clear();
                              for (auto& [svg_key, key] : std::vector<std::pair<const char*, const char*>>{
                                       {"fill", "color"}, {"fill", "fill_color"}, {"fill-opacity", "opacity"}, {"fill-opacity", "fill_opacity"}, {"stroke", "color"},
                                       {"stroke", "stroke_color"}, {"stroke-opacity", "opacity"}, {"stroke-opacity", "stroke_opacity"}, {"stroke-width", "stroke_width"}}) {
                                  auto it = cfg.find(key);
                                  if (it == cfg.end()) throw std::runtime_error(std::string("svg_default needs the key '") + key + "' (Manim raises a KeyError)");
                                  const std::string& val = it->second;
                                  if (val == "None" || val.empty()) continue;
                                  // a ManimColor is written as its hex text, a string stays what it is: "red" is a colour name of SVG
                                  const bool word = text.find("\"" + val + "\"") != std::string::npos || text.find("'" + val + "'") != std::string::npos;
                                  if (std::strstr(key, "color")) base[svg_key] = word ? val : parse_color(val).to_hex_nearest();
                                  else { std::ostringstream num; num.precision(17); num << eval_number_text(val); base[svg_key] = num.str(); }
                              }
                          }
                          MobPtr path;
                          if (p.is_set("path_string_config")) {  // VMobjectFromSVGPath(path, **config): seen where the file says fill or stroke "none"
                              path = VMobject::make("VMobject");
                              auto cfg = dict_of(p.s("path_string_config"));
                              auto has = [&](const char* k) { auto it = cfg.find(k); return it != cfg.end() && it->second != "None" ? &it->second : nullptr; };
                              if (auto* v = has("color")) path->fill_color = path->stroke_color = parse_color(*v);
                              if (auto* v = has("fill_color")) path->fill_color = parse_color(*v);
                              if (auto* v = has("stroke_color")) path->stroke_color = parse_color(*v);
                              if (auto* v = has("fill_opacity")) path->fill_opacity = eval_number_text(*v);
                              if (auto* v = has("stroke_opacity")) path->stroke_opacity = eval_number_text(*v);
                          }
                          return SVGMobject(p.s("file_name"), w ? -1 : p.f("height", 2), w ? p.f("width") : -1, p.b("should_center", true), base, path.get());
                      }, "The shapes of an SVG file."));
    }

    // ---- mobjects that a method of another object returns: graph = ax.plot(...), d2 = dot.copy()
    {
        auto owner = [](const ParamReader& p, BuildCtx& c) -> MobPtr {
            auto m = c.lookup(p.s("mobject"));
            if (!m) throw std::runtime_error("there is no object named '" + p.s("mobject") + "'");
            return m;
        };
        auto other = [](const ParamReader& p, BuildCtx& c, const char* n) -> MobPtr {
            auto m = c.lookup(p.s(n));
            if (!m) throw std::runtime_error(std::string(n) + ": there is no object named '" + p.s(n) + "'");
            return m;
        };
        auto F = [&v](const std::string& name, std::vector<ParamDef> params, MB build, const std::string& doc) {
            params.insert(params.begin(), Pm("mobject", false));
            auto d = M(name, "Made by a method", std::move(params), std::move(build), doc);
            d.mobject_method = name;
            v.push_back(d);
        };
        auto fn = [](const char* n, const char* def) { auto f = P(n, PK::Python, def, "a Python lambda"); f.positional = f.required = true; return f; };
        auto graph = [] { auto g = Pm("graph"); g.required = true; return g; };
        auto smooth = [] { return P("use_smoothing", PK::Bool, true); };
        // The function of a plot, with the numbers it reads from the scene filled in: lambda x: ax.slope_of_tangent(1, g) * x - 2
        auto fn_text = [](const ParamReader& p, BuildCtx& c, const char* n) {
            std::string text = p.s(n);
            return text.find('(', text.find(':') == std::string::npos ? 0 : text.find(':')) == std::string::npos ? text : live_values(text, c, nullptr, "");
        };
        auto x_range = [] { return P("x_range", PK::FloatList, nullptr, "[min, max] or [min, max, step]"); };
        // A label: "x^2" becomes MathTex, a name is that object.
        auto label_of = [](const ParamReader& p, BuildCtx& c, const char* n, const char* fallback, const VMobject* axes = nullptr) -> MobPtr {
            std::string text = p.is_set(n) ? p.s(n) : std::string(fallback), s;
            const VMobject* x_axis = axes ? axis_of(*axes, 0) : nullptr;  // x_axis._create_label_tex: its label_constructor
            const int cls = x_axis ? number_line_options(*x_axis).number_style.mob_class : 0;
            if (py_string(text, s)) return label_by_class(s, cls);
            std::string t = trimmed(text);
            char* end = nullptr;
            std::strtod(t.c_str(), &end);
            if (!t.empty() && end && *end == 0) return label_by_class(t, cls);  // a number: MathTex(str(label))
            if (auto m = c.lookup(text)) return m;
            try { return built_from_expression(text, c); }  // Tex("x-axis").scale(0.7)
            catch (std::exception& e) { throw std::runtime_error(std::string(n) + ": expected a string, a number or an object, got " + text + " (" + e.what() + ")"); }
        };
        // the label of an axis: x_axis._create_label_tex(label), and the x axis of a BarChart has label_constructor=Tex
        auto axis_label_of = [label_of](const VMobject& ax, const ParamReader& p, BuildCtx& c, const char* n, const char* fallback) -> MobPtr {
            std::string text = p.is_set(n) ? p.s(n) : std::string(fallback), s;
            if (ax.type_name == "BarChart" && py_string(text, s)) return Tex({s});
            return label_of(p, c, n, fallback, &ax);
        };
        // like label_of, but the label may be left out (null)
        auto label_opt = [label_of](const ParamReader& p, BuildCtx& c, const char* n, const VMobject* axes = nullptr) -> MobPtr {
            if (!p.is_set(n)) return nullptr;
            std::string s;
            if (py_string(p.s(n), s) && s.empty()) return nullptr;
            return label_of(p, c, n, "\"\"", axes);
        };

        F("plot", {fn("function", "lambda x: x**2"), x_range(), smooth(), P("discontinuities", PK::FloatList, nullptr), Pf("dt", 1e-8),
                   P("colorscale", PK::Python, nullptr, "[BLUE, RED] or [(BLUE, -1), (RED, 1)]: colours the graph by its y (or x) values"),
                   Pi("colorscale_axis", 1, 0, 1), P("use_vectorized", PK::Bool, false)},  // (use_vectorized: the same points)
          [owner, fn_text](auto& p, BuildCtx& c) {
              Lambda f(fn_text(p, c, "function"));
              auto cs = owner(p, c);
              auto g = axes_plot(cs, [f](double x) { return f.number(x); }, p.floats("x_range"), p.b("use_smoothing", true),
                                 p.floats("discontinuities"), p.f("dt", 1e-8));
              if (p.is_set("colorscale")) plot_colorscale(*g, *cs, f, p.floats("x_range"), p.s("colorscale"), p.i("colorscale_axis", 1));
              return g;
          }, "axes.plot(lambda x: ...): the graph of a function in the coordinates of the axes.");
        F("plot_parametric_curve", {fn("function", "lambda t: np.array([np.cos(t), np.sin(t), 0])"), P("t_range", PK::FloatList, json::array({0, 1})), smooth(),
                                    P("discontinuities", PK::FloatList, nullptr), Pf("dt", 1e-8), P("use_vectorized", PK::Bool, false)},
          [owner, fn_text](auto& p, BuildCtx& c) { return axes_plot_parametric(owner(p, c), fn_text(p, c, "function"), p.floats("t_range"), p.b("use_smoothing", true), p.floats("discontinuities"), p.f("dt", 1e-8)); },
          "axes.plot_parametric_curve(lambda t: ...): a curve t -> (x, y) in the coordinates of the axes.");
        F("plot_polar_graph", {fn("r_func", "lambda theta: 2 * np.sin(3 * theta)"), P("theta_range", PK::FloatList, nullptr), smooth(),
                               P("discontinuities", PK::FloatList, nullptr), Pf("dt", 1e-8), P("use_vectorized", PK::Bool, false)},
          [owner, fn_text](auto& p, BuildCtx& c) { return axes_plot_polar(owner(p, c), fn_text(p, c, "r_func"), p.floats("theta_range"), p.b("use_smoothing", true), p.floats("discontinuities"), p.f("dt", 1e-8)); },
          "axes.plot_polar_graph(lambda theta: ...): r as a function of the angle.");
        F("plot_implicit_curve", {fn("func", "lambda x, y: x**2 + y**2 - 4"), Pi("min_depth", 5, 1, 9), Pi("max_quads", 1500, 100, 5000), smooth()},
          [owner, fn_text](auto& p, BuildCtx& c) {
              return axes_plot_implicit(*owner(p, c), fn_text(p, c, "func"), p.i("min_depth", 5), p.i("max_quads", 1500), p.b("use_smoothing", true));
          },
          "axes.plot_implicit_curve(lambda x, y: ...): the curve where the function is 0.");
        {
            auto xs = pos(P("x_values", PK::FloatList, json::array({0, 1, 2, 3}))), ys = pos(P("y_values", PK::FloatList, json::array({1, 3, 2, 4})));
            xs.required = ys.required = true;
            F("plot_line_graph", {xs, ys, P("z_values", PK::FloatList, nullptr), P("line_color", PK::Color, "#FFFF00"), P("add_vertex_dots", PK::Bool, true),
                                  Pf("vertex_dot_radius", 0.08, 0.01, 0.5), P("vertex_dot_style", PK::Python, nullptr, "e.g. {\"fill_color\": PURPLE, \"stroke_width\": 3}")},
              [owner](auto& p, BuildCtx& c) {
                  auto g = axes_plot_line_graph(*owner(p, c), p.floats("x_values"), p.floats("y_values"), p.floats("z_values"), p.color("line_color"),
                                                p.b("add_vertex_dots", true), p.f("vertex_dot_radius", 0.08));
                  // VGroup(color=line_color, **kwargs): the style keywords are those of the line
                  auto& line = *g->submobjects[0];
                  if (p.is_set("stroke_width")) line.stroke_width = p.f("stroke_width");
                  if (p.is_set("stroke_opacity")) line.stroke_opacity = p.f("stroke_opacity");
                  if (p.is_set("fill_opacity")) line.fill_opacity = p.f("fill_opacity");
                  if (p.is_set("fill_color")) set_fill_node(line, p.colors("fill_color"), false, 0);
                  if (p.is_set("stroke_color")) set_stroke_node(line, p.colors("stroke_color"), false, 0, false, 0, false);
                  apply_vmobject_kwargs(line, p, false);  // z_index, sheen_factor...
                  if (p.is_set("vertex_dot_style") && g->submobjects.size() > 1)
                      for (auto& [k, val] : dict_of(p.s("vertex_dot_style")))
                          for (auto& dot : g->submobjects[1]->submobjects) {
                              if (k == "color") dot->set_color(parse_color(val));
                              else if (k == "fill_color") dot->fill_color = parse_color(val);
                              else if (k == "stroke_color") dot->stroke_color = parse_color(val);
                              else if (k == "stroke_width") dot->stroke_width = eval_number_text(val);
                              else if (k == "fill_opacity") dot->fill_opacity = eval_number_text(val);
                              else if (k == "stroke_opacity") dot->stroke_opacity = eval_number_text(val);
                              else if (k == "sheen_factor") dot->sheen_factor = eval_number_text(val);
                              else if (k == "sheen_direction") dot->sheen_direction = eval_vec_text(val);
                              else if (k == "z_index") dot->z_index = eval_number_text(val);
                              else throw std::runtime_error("plot_line_graph: the dot option '" + k + "' is not available in the C++ engine");
                          }
                  return g;
              }, "axes.plot_line_graph(x_values, y_values): a line through the points, with a dot at each.");
        }
        F("get_bar_labels", {Pf("font_size", 24.0, 4, 200), Pf("buff", 0.25, 0, 2), P("label_constructor", PK::Python, "Tex", "Tex, MathTex, Text or MarkupText")},
          [owner](auto& p, BuildCtx& c) {
              auto chart = owner(p, c);
              const std::string ctor = p.s("label_constructor", "Tex");
              std::function<MobPtr(const std::string&)> make;
              const size_t colon = ctor.find(':');
              if (ctor.rfind("lambda ", 0) == 0 && colon != std::string::npos)
                  make = [&c, name = trimmed(ctor.substr(7, colon - 7)), body = trimmed(ctor.substr(colon + 1))](const std::string& value) {
                      std::string text;
                      auto word = [](char ch) { return std::isalnum((unsigned char)ch) || ch == '_'; };
                      for (size_t i = 0; i < body.size();) {
                          bool here = body.compare(i, name.size(), name) == 0 && (i == 0 || (!word(body[i - 1]) && body[i - 1] != '.')) &&
                                      (i + name.size() == body.size() || !word(body[i + name.size()]));
                          if (size_t next = body.find_first_not_of(" =", i + name.size()); here && next != i + name.size() && next != std::string::npos && body[next - 1] == '=') here = false;  // (s=...: a keyword)
                          if (here) { text += "\"" + value + "\""; i += name.size(); } else text += body[i++];
                      }
                      return built_from_expression(text, c);
                  };
              return bar_chart_labels(*chart, nullptr, p.f("font_size", 24), p.f("buff", 0.25), ctor, make);
          }, "chart.get_bar_labels(): the value of every bar as a label.");
        {
            auto labels = [] { auto l = pos(P("labels", PK::StringList, json::array({"a", "b"}))); l.required = true; return l; };
            auto space_of = [owner](const ParamReader& p, BuildCtx& c) {
                auto sp = owner(p, c);
                if (sp->type_name != "SampleSpace") throw std::runtime_error("this method needs a SampleSpace");
                return sp;
            };
            F("get_side_braces_and_labels", {labels(), Pv("direction", V(LEFT)), Pf("buff", 0.1, 0, 2), Pi("min_num_quads", 1, 1, 9)},
              [space_of](auto& p, BuildCtx& c) {
                  return sample_space_braces_and_labels(*space_of(p, c), true, p.strings("labels"), p.vec("direction", LEFT), p.f("buff", 0.1));
              }, "space.get_side_braces_and_labels([...]): a brace and a label for every part of the horizontal division.");
            F("get_top_braces_and_labels", {labels(), Pf("buff", 0.1, 0, 2), Pi("min_num_quads", 1, 1, 9)},
              [space_of](auto& p, BuildCtx& c) {
                  return sample_space_braces_and_labels(*space_of(p, c), false, p.strings("labels"), UP, p.f("buff", 0.1));
              }, "space.get_top_braces_and_labels([...]): above the parts of the vertical division.");
            F("get_bottom_braces_and_labels", {labels(), Pf("buff", 0.1, 0, 2), Pi("min_num_quads", 1, 1, 9)},
              [space_of](auto& p, BuildCtx& c) {
                  return sample_space_braces_and_labels(*space_of(p, c), false, p.strings("labels"), DOWN, p.f("buff", 0.1));
              }, "space.get_bottom_braces_and_labels([...]): below the parts of the vertical division.");
            for (int dim : {1, 0}) {
                auto plist = pos(P("p_list", PK::FloatList, json::array({0.5})));
                F(dim ? "get_horizontal_division" : "get_vertical_division",
                  {plist, P("colors", PK::Python, nullptr, "a list of colours"), Pv("vect", V(dim ? DOWN : RIGHT))},
                  [space_of, dim](auto& p, BuildCtx& c) -> MobPtr {
                      auto copy = space_of(p, c)->copy();
                      auto colors = p.is_set("colors") ? colors_in(p.s("colors"))
                                  : dim ? std::vector<Color>{parse_color("GREEN_E"), parse_color("BLUE_E")}
                                        : std::vector<Color>{parse_color("MAROON_B"), parse_color("YELLOW")};
                      sample_space_divide(*copy, p.floats("p_list"), dim, colors, p.vec("vect", dim ? DOWN : RIGHT));
                      return copy->submobjects.back();
                  }, "space.get_horizontal_division([0.3]): the parts, without adding them to the space.");
            }
        }
        F("plot_derivative_graph", {graph(), x_range(), smooth(), P("discontinuities", PK::FloatList, nullptr), Pf("dt", 1e-8)},
          [owner, other](auto& p, BuildCtx& c) {
              return axes_plot_derivative(owner(p, c), *other(p, c, "graph"), p.floats("x_range"), p.b("use_smoothing", true), p.floats("discontinuities"),
                                          p.f("dt", 1e-8));
          },
          "axes.plot_derivative_graph(graph): the derivative of a graph made by plot.");
        F("plot_antiderivative_graph", {graph(), Pf("y_intercept", 0.0, -5, 5), Pi("samples", 50, 2, 500), x_range(), smooth(),
                                        P("discontinuities", PK::FloatList, nullptr), Pf("dt", 1e-8), P("use_vectorized", PK::Bool, false)},
          [owner, other](auto& p, BuildCtx& c) {
              return axes_plot_antiderivative(owner(p, c), *other(p, c, "graph"), p.f("y_intercept"), p.i("samples", 50), p.floats("x_range"),
                                              p.b("use_smoothing", true), p.floats("discontinuities"), p.f("dt", 1e-8));
          }, "axes.plot_antiderivative_graph(graph): the integral from 0 of a graph made by plot.");
        auto bounded = [](const ParamReader& p, BuildCtx& c) -> MobPtr {
            if (!p.is_set("bounded_graph")) return nullptr;
            auto m = c.lookup(p.s("bounded_graph"));
            if (!m) throw std::runtime_error("bounded_graph: there is no object named '" + p.s("bounded_graph") + "'");
            return m;
        };
        F("get_area", {graph(), x_range(), P("color", PK::Python, nullptr, "a colour, or a list for a gradient: (BLUE, GREEN)"), Pf("opacity", 0.3, 0, 1),
                       P("bounded_graph", PK::Mobject, nullptr)},
          [owner, other, bounded](auto& p, BuildCtx& c) {
              auto b = bounded(p, c);
              return axes_get_area(*owner(p, c), *other(p, c, "graph"), p.floats("x_range"),
                                   p.is_set("color") ? colors_in(live_values(p.s("color"), c, nullptr, "")) : std::vector<Color>{},  // (g.get_color())
                                   p.f("opacity", 0.3), b.get());
          }, "axes.get_area(graph, x_range): the area under a graph, or between two graphs.");
        F("get_riemann_rectangles",
          {graph(), x_range(), Pf("dx", 0.1, 0.01, 2), Pe("input_sample_type", "left", {"left", "right", "center"}), Pf("stroke_width", 1.0, 0, 10),
           P("stroke_color", PK::Color, "#000000"), Pf("fill_opacity", 1.0, 0, 1), P("color", PK::Python, nullptr, "a colour or a list: (BLUE, GREEN)"),
           P("show_signed_area", PK::Bool, true), P("bounded_graph", PK::Mobject, nullptr), P("blend", PK::Bool, false),
           Pf("width_scale_factor", 1.001, 0.5, 1.5)},
          [owner, other, bounded](auto& p, BuildCtx& c) {
              RiemannConfig r;
              r.x_range = p.floats("x_range");
              r.dx = p.f("dx", 0.1);
              r.input_sample_type = p.s("input_sample_type", "left");
              r.stroke_width = p.f("stroke_width", 1);
              r.stroke_color = p.color("stroke_color", Color{0, 0, 0, 1});
              r.fill_opacity = p.f("fill_opacity", 1);
              if (p.is_set("color")) r.colors = colors_in(live_values(p.s("color"), c, nullptr, ""));
              r.show_signed_area = p.b("show_signed_area", true);
              r.blend = p.b("blend", false);
              r.width_scale_factor = p.f("width_scale_factor", 1.001);
              auto b = bounded(p, c);
              return axes_riemann_rectangles(*owner(p, c), *other(p, c, "graph"), r, b.get());
          }, "axes.get_riemann_rectangles(graph, x_range, dx): rectangles under a graph.");
        F("get_graph_label",
          {graph(), pos(P("label", PK::Python, "\"f(x)\"", "a string (MathTex) or an object")), Pf("x_val", nullptr), Pv("direction", V(RIGHT)),
           Pf("buff", 0.25, 0, 2), P("color", PK::Color, nullptr), P("dot", PK::Bool, false),
           P("dot_config", PK::Python, nullptr, "e.g. {\"color\": RED, \"radius\": 0.2}: the options of the Dot")},
          [owner, other, label_of](auto& p, BuildCtx& c) {
              Color col = p.color("color");
              std::function<MobPtr(const Vec3&)> make_dot;
              if (p.is_set("dot_config")) {  // Dot(point=point, **dot_config)
                  auto cfg = dict_of(p.s("dot_config"));
                  auto* warnings = c.warnings;
                  make_dot = [cfg, warnings](const Vec3& pt) {
                      auto it = cfg.find("radius");
                      auto d = Dot(pt, it == cfg.end() ? 0.08 : eval_number_text(it->second));
                      for (auto& [k, val] : cfg) {
                          if (k == "radius") continue;
                          if (k == "color") d->set_color(parse_color(val));
                          else if (k == "fill_color") d->fill_color = parse_color(val);
                          else if (k == "stroke_color") d->stroke_color = parse_color(val);
                          else if (k == "stroke_width") d->stroke_width = eval_number_text(val);
                          else if (k == "fill_opacity") d->fill_opacity = eval_number_text(val);
                          else if (k == "stroke_opacity") d->stroke_opacity = eval_number_text(val);
                          else if (k == "sheen_factor") d->sheen_factor = eval_number_text(val);
                          else if (k == "sheen_direction") d->sheen_direction = eval_vec_text(val);
                          else if (k == "z_index") d->z_index = eval_number_text(val);
                          else if (warnings) warnings->push_back("get_graph_label: the dot option '" + k + "' is not available in the C++ engine");
                      }
                      return d;
                  };
              }
              return axes_graph_label(*owner(p, c), *other(p, c, "graph"), label_of(p, c, "label", "\"f(x)\"", owner(p, c).get()),
                                      p.is_set("x_val") ? p.f("x_val") : std::nan(""), p.vec("direction", RIGHT), p.f("buff", 0.25),
                                      p.is_set("color") ? &col : nullptr, p.b("dot", false), make_dot);
          }, "axes.get_graph_label(graph, label): a label next to a graph.");
        F("get_tick", {pos(Pf("x", 0.0)), pos(Pf("size", nullptr))}, [owner](auto& p, BuildCtx& c) {
              auto line = owner(p, c);
              if (!line->attrs.count("x_min")) throw std::runtime_error("get_tick needs a NumberLine (or an axis of Axes)");
              return number_line_tick(*line, p.f("x"), p.is_set("size") ? p.f("size") : number_line_options(*line).tick_size);
          }, "number_line.get_tick(x, size): one tick mark at x.");
        {
            // get_number_mobject(x, direction, buff, font_size, **number_config) / get_number_mobjects(*numbers, **kwargs):
            // the numbers add_numbers would make, not added to the line
            auto numbers = [owner](const ParamReader& p, BuildCtx& c, const std::vector<double>& xs, const char* what) {
                auto line = owner(p, c);
                if (!line->attrs.count("x_min")) throw std::runtime_error(std::string(what) + " needs a NumberLine (or an axis of Axes)");
                Vec3 direction = p.vec("direction");
                std::vector<double> none;
                auto g = number_line_add_numbers(*line, &xs, &none, p.f("font_size", -1), p.is_set("num_decimal_places") ? p.i("num_decimal_places") : -1,
                                                 p.s("unit"), p.is_set("direction") ? &direction : nullptr, p.f("buff", -1), number_kwargs(p, false));
                line->submobjects.pop_back();
                g->attrs.erase("is_numbers");
                return g;
            };
            std::vector<ParamDef> kw = {Pv("direction", nullptr), Pf("buff", nullptr, 0, 2), Pf("font_size", nullptr, 4, 100),
                                        Pi("num_decimal_places", nullptr, 0, 8), P("unit", PK::String, nullptr)};
            for (auto& d : number_kwargs_params(false)) kw.push_back(d);
            auto one = kw;
            one.insert(one.begin(), pos(Pf("x", 0.0)));
            F("get_number_mobject", one, [numbers](auto& p, BuildCtx& c) -> MobPtr {
                auto g = numbers(p, c, {p.f("x")}, "get_number_mobject");
                return g->submobjects.empty() ? g : g->submobjects[0];
            }, "number_line.get_number_mobject(x, direction, buff, font_size): the number of the line at x.");
            auto many = kw;
            auto xs = P("numbers", PK::StringList, json::array(), "the numbers");
            xs.positional = xs.variadic = xs.raw = true;
            many.insert(many.begin(), xs);
            F("get_number_mobjects", many, [numbers](auto& p, BuildCtx& c) {
                std::vector<double> values;
                for (auto& item : p.strings("numbers")) values.push_back(eval_number_text(item));
                if (values.empty()) throw std::runtime_error("get_number_mobjects() without numbers fails in Manim (default_numbers_to_display)");
                return numbers(p, c, values, "get_number_mobjects");
            }, "number_line.get_number_mobjects(1, 2, 3): the numbers of the line at these values, as a group.");
        }
        F("get_axis_labels", {pos(P("x_label", PK::Python, "\"x\"")), pos(P("y_label", PK::Python, "\"y\"")), P("z_label", PK::Python, nullptr)},
          [owner, label_of, axis_label_of](auto& p, BuildCtx& c) {
              auto ax = owner(p, c);
              return axes_axis_labels(*ax, axis_label_of(*ax, p, c, "x_label", "\"x\""), axis_label_of(*ax, p, c, "y_label", "\"y\""),
                                      axis_of(*ax, 2) ? label_of(p, c, "z_label", "\"z\"", ax.get()) : nullptr);
          }, "axes.get_axis_labels(x_label, y_label): the labels of the axes, as a group.");
        for (int dim = 0; dim < 3; ++dim) {
            std::string name = std::string("get_") + "xyz"[dim] + "_axis_label";
            std::vector<ParamDef> ps = {pos(P("label", PK::Python, std::string("\"") + "xyz"[dim] + "\"")), Pv("edge", nullptr), Pv("direction", nullptr),
                                        Pf("buff", 0.1, 0, 2)};
            if (dim > 0) {  // ThreeDAxes only
                ps.push_back(Pa("rotation", nullptr));
                ps.push_back(Pv("rotation_axis", nullptr));
            }
            F(name, ps,
              [owner, axis_label_of, dim](auto& p, BuildCtx& c) {
                  Vec3 e = p.vec("edge"), d = p.vec("direction"), ra = p.vec("rotation_axis");
                  double rot = p.f("rotation");
                  auto ax = owner(p, c);
                  return axes_axis_label(*ax, dim, axis_label_of(*ax, p, c, "label", "\"x\""), p.is_set("edge") ? &e : nullptr,
                                         p.is_set("direction") ? &d : nullptr, p.f("buff", 0.1), p.is_set("rotation") ? &rot : nullptr,
                                         p.is_set("rotation_axis") ? &ra : nullptr);
              }, "axes." + name + "(label): the label of one axis.");
        }
        // line_config={"dashed_ratio": 0.85, ...}: the keywords of the line class (color / stroke_width are overwritten, like Manim)
        // line_func(axis.get_projection(point), point, **line_config) with color (white unless given) and stroke_width (2 unless
        // given) written into line_config. Line and DashedLine with the usual keys are made directly; another class (Arrow,
        // DoubleArrow...) or another key (stroke_opacity, z_index...) goes through the class itself, like a line of the script.
        // fallback: the line_func when none is given; forced: the colour get_T_label passes on.
        auto line_to = [](const ParamReader& p, BuildCtx& c, const VMobject& ax, int index, const Vec3& point, const char* fallback = "DashedLine",
                          const Color* forced = nullptr) -> MobPtr {
            double dash_length = 0.05, dashed_ratio = 0.5, buff = 0, path_arc = 0;
            std::string func = p.is_set("line_func") ? trimmed(p.s("line_func")) : std::string(fallback), rest;
            bool plain = func == "Line" || func == "DashedLine";
            if (p.is_set("line_config"))
                for (auto& [k, v] : dict_of(p.s("line_config"))) {
                    if (k == "dash_length") dash_length = eval_number_text(v);
                    else if (k == "dashed_ratio") dashed_ratio = eval_number_text(v);
                    else if (k == "buff") buff = eval_number_text(v);
                    else if (k == "path_arc") path_arc = eval_number_text(v);
                    else if (k != "color" && k != "stroke_width") plain = false;
                    if (k != "color" && k != "stroke_width") rest += ", " + k + "=" + v;
                }
            if (plain) {
                auto line = axes_line_to_point(ax, index, point, func == "DashedLine", dash_length, dashed_ratio, buff, path_arc);
                for (auto* m : line->family()) {
                    if (forced) m->stroke_color = m->fill_color = *forced;
                    else if (p.is_set("stroke_width")) m->stroke_width = p.f("stroke_width");
                }
                return line;
            }
            auto vec = [](const Vec3& q) { char b[120]; std::snprintf(b, sizeof b, "[%.17g, %.17g, %.17g]", q.x, q.y, q.z); return std::string(b); };
            Color col = forced ? *forced : p.is_set("color") ? p.color("color") : Color{1, 1, 1, 1};
            char width[40];
            std::snprintf(width, sizeof width, "%.17g", forced || !p.is_set("stroke_width") ? 2.0 : p.f("stroke_width"));
            return built_from_expression(func + "(" + vec(axes_axis_projection(ax, index, point)) + ", " + vec(point) + rest + ", color=\"" + col.to_hex() +
                                         "\", stroke_width=" + width + ")", c);
        };
        auto line_config = [] { return P("line_config", PK::Python, nullptr, "e.g. {\"dashed_ratio\": 0.85}"); };
        // (a parameter of the method, so that the line class gets it when it is made: an Arrow limits its width by its length)
        auto line_width = [] { return Pf("stroke_width", 2.0, 0, 20); };
        for (int index = 0; index < 2; ++index)
            F(index == 0 ? "get_vertical_line" : "get_horizontal_line",
              {pos(Pv("point", V(UR))), P("line_func", PK::Python, nullptr, "Line or DashedLine"), line_config(), line_width()},
              [owner, line_to, index](auto& p, BuildCtx& c) { return line_to(p, c, *owner(p, c), index, p.vec("point")); },
              index == 0 ? "axes.get_vertical_line(point): a dashed line from the x axis to the point."
                         : "axes.get_horizontal_line(point): a dashed line from the y axis to the point.");
        F("get_line_from_axis_to_point",
          {pos(Pi("index", 0, 0, 2)), pos(Pv("point", V(UR))), P("line_func", PK::Python, nullptr, "Line or DashedLine"), line_config(), line_width()},
          [owner, line_to](auto& p, BuildCtx& c) { return line_to(p, c, *owner(p, c), p.i("index", 0), p.vec("point")); },
          "axes.get_line_from_axis_to_point(index, point): a dashed line from an axis (0 = x, 1 = y) to the point.");
        F("get_lines_to_point", {pos(Pv("point", V(UR))), P("line_func", PK::Python, nullptr, "Line or DashedLine"), line_config(), line_width()},
          [owner, line_to](auto& p, BuildCtx& c) {
              auto ax = owner(p, c);
              auto g = VGroup({line_to(p, c, *ax, 1, p.vec("point")), line_to(p, c, *ax, 0, p.vec("point"))});
              for (auto* m : g->family()) {  // color= / stroke_width= go to both lines
                  if (p.is_set("color")) m->stroke_color = m->fill_color = p.color("color");
              }
              return g;
          }, "axes.get_lines_to_point(point): the horizontal and the vertical dashed line to a point.");
        {
            auto coords = pos(P("coords", PK::FloatList, json::array({1, 1})));
            coords.required = true;
            // **kwargs go to Arrow; buff is overwritten with 0
            F("get_vector", {coords, Pf("stroke_width", 6.0, 0, 20), Pf("tip_length", 0.35, 0.01, 2), Pf("max_tip_length_to_length_ratio", 0.25, 0, 1),
                             Pf("max_stroke_width_to_length_ratio", 5.0, 0, 20), P("tip_shape", PK::Python, nullptr, "a tip class, e.g. StealthTip"),
                             P("tip_style", PK::Python, nullptr), Pa("path_arc", 0.0), Pf("buff", nullptr)},
              [owner](auto& p, BuildCtx& c) {  // Arrow(c2p(0, 0), c2p(*coords), buff=0)
                  auto cs = owner(p, c);
                  auto xy = p.floats("coords");
                  if (cs->type_name == "ArrowVectorField")  // ArrowVectorField.get_vector(point): the arrow of the field at the point
                      return field_get_vector(*cs, Vec3{xy.size() > 0 ? xy[0] : 0, xy.size() > 1 ? xy[1] : 0, xy.size() > 2 ? xy[2] : 0});
                  auto m = Arrow(coords_to_point(*cs, 0, 0), coords_to_point(*cs, xy.size() > 0 ? xy[0] : 0, xy.size() > 1 ? xy[1] : std::nan(""),
                                                                              xy.size() > 2 ? xy[2] : std::nan("")),
                                 0.0, p.f("stroke_width", 6), p.f("max_tip_length_to_length_ratio", 0.25), p.f("max_stroke_width_to_length_ratio", 5),
                                 p.f("tip_length", 0.35), false, p.s("tip_shape"), "", p.f("path_arc"), tip_style_of(p));
                  return m;
              }, "plane.get_vector([x, y]): an arrow from the origin of the plane to the point.");
        }
        {
            // PolarPlane.get_coordinate_labels(r_values, a_values) -> VGroup(r_mobs, a_mobs); ComplexPlane.get_coordinate_labels(*numbers) -> the
            // number mobjects. Made on a copy of the plane (same positions); the plane itself is not changed.
            auto nums = P("axes_numbers", PK::StringList, json::array(), "ComplexPlane: floats (x axis) and complex numbers (y axis); PolarPlane: r_values, a_values");
            nums.positional = nums.variadic = nums.raw = true;
            F("get_coordinate_labels", {nums, P("r_values", PK::FloatList, nullptr), P("a_values", PK::FloatList, nullptr), Pf("font_size", nullptr, 4, 100),
                                        Pi("num_decimal_places", nullptr, 0, 8), Pf("buff", nullptr, 0, 2), Pv("direction", nullptr)},
              [owner](auto& p, BuildCtx& c) -> MobPtr {
                  auto plane = owner(p, c);
                  auto cp = plane->copy();
                  auto items = p.strings("axes_numbers");
                  if (cp->type_name == "PolarPlane") {
                      std::vector<double> rv = p.floats("r_values"), av = p.floats("a_values");
                      bool has_r = p.is_set("r_values"), has_a = p.is_set("a_values");
                      for (size_t i = 0; i < items.size() && i < 2; ++i) {
                          std::string text = trimmed(items[i]);
                          if (text == "None" || text.empty()) continue;
                          (i == 0 ? rv : av) = numbers_or_range(text);
                          (i == 0 ? has_r : has_a) = true;
                      }
                      if (!polar_add_coordinates(*cp, has_r ? &rv : nullptr, has_a ? &av : nullptr)) throw std::runtime_error("get_coordinate_labels needs a PolarPlane or ComplexPlane");
                  if (!cp->submobjects.back()->attrs.count("part_coordinate_labels")) throw std::runtime_error("get_coordinate_labels: no labels");
                      return cp->submobjects.back();  // VGroup(x_axis with its numbers, a_mobs): add_numbers returns the axis
                  }
                  if (cp->type_name != "ComplexPlane") throw std::runtime_error("get_coordinate_labels needs a PolarPlane or ComplexPlane");
                  return complex_plane_labels(*cp, items, p);
              }, "plane.get_coordinate_labels(): the labels of a PolarPlane (VGroup(radius numbers, angle labels)) or ComplexPlane, without adding them.");
            F("get_radian_label", {pos(Pf("number", 0.5)), Pf("font_size", 24.0, 4, 100)},
              [owner](auto& p, BuildCtx& c) { return polar_get_radian_label(*owner(p, c), p.f("number", 0.5), p.f("font_size", 24)); },
              "plane.get_radian_label(number, font_size): the MathTex of an angle in turns (PolarPlane with PI / TAU radians).");
        }
        F("get_vertical_lines_to_graph", {graph(), x_range(), Pi("num_lines", 20, 1, 200), P("line_func", PK::Python, nullptr, "Line or DashedLine"), line_config(), line_width()},
          [owner, other, line_to](auto& p, BuildCtx& c) {
              auto ax = owner(p, c);
              AxisLineMaker maker;  // **kwargs go to get_vertical_line for every line
              if (p.is_set("line_func") || p.is_set("line_config") || p.is_set("stroke_width")) maker = [&p, &c, ax, line_to](const Vec3& point) { return line_to(p, c, *ax, 0, point); };
              return axes_vertical_lines_to_graph(*ax, *other(p, c, "graph"), p.floats("x_range"), p.i("num_lines", 20), maker);
          }, "axes.get_vertical_lines_to_graph(graph, x_range, num_lines): evenly spaced lines from the x axis to a graph.");
        F("get_T_label",
          {pos(Pf("x_val", 1.0, -10, 10)), graph(), P("label", PK::Python, nullptr, "a string"), P("label_color", PK::Color, nullptr),
           Pf("triangle_size", 0.25, 0.05, 1), P("triangle_color", PK::Color, "#FFFFFF"), P("line_func", PK::Python, nullptr, "Line or DashedLine"),
           P("line_color", PK::Color, "#FFFF00")},
          [owner, other, label_opt, line_to](auto& p, BuildCtx& c) {
              Color lc = p.color("label_color"), line_color = p.color("line_color", parse_color("#FFFF00"));
              // _create_label_tex(label, color=label_color) returns a mobject as it is: the colour is for a string or a number only
              std::string text = p.is_set("label") ? trimmed(p.s("label")) : std::string(), inner;
              char* end = nullptr;
              if (!text.empty()) std::strtod(text.c_str(), &end);
              bool made = py_string(text, inner) || (!text.empty() && end && *end == 0);
              auto ax = owner(p, c);
              AxisLineMaker maker;  // get_vertical_line(point, color=line_color, line_func=line_func)
              std::string func = p.is_set("line_func") ? trimmed(p.s("line_func")) : std::string("Line");
              if (func != "Line" && func != "DashedLine")
                  maker = [&p, &c, ax, line_to, line_color](const Vec3& point) { return line_to(p, c, *ax, 0, point, "Line", &line_color); };
              return axes_T_label(*ax, p.f("x_val"), *other(p, c, "graph"), label_opt(p, c, "label", ax.get()), p.is_set("label_color") && made ? &lc : nullptr,
                                  p.f("triangle_size", 0.25),
                                  // triangle_color=None: set_fill(color=None) keeps the polygon's own colour (BLUE)
                                  p.values().is_object() && p.values().contains("triangle_color") && p.values()["triangle_color"].is_null()
                                      ? parse_color("BLUE") : p.color("triangle_color"),
                                  line_color, func == "DashedLine", maker);
          }, "axes.get_T_label(x_val, graph, label): a triangle on the x axis with a line up to the graph.");
        F("get_secant_slope_group",
          {pos(Pf("x", 1.0, -10, 10)), graph(), Pf("dx", nullptr, 0.01, 5), P("dx_line_color", PK::Color, "#FFFF00"), P("dy_line_color", PK::Color, nullptr),
           P("dx_label", PK::Python, nullptr, "a string"), P("dy_label", PK::Python, nullptr, "a string"), P("include_secant_line", PK::Bool, true),
           P("secant_line_color", PK::Color, "#83C167"), Pf("secant_line_length", 10.0, 0.5, 20)},
          [owner, other, label_opt](auto& p, BuildCtx& c) {
              SecantConfig s;
              s.dx = p.is_set("dx") ? p.f("dx") : 0;
              s.dx_line_color = p.color("dx_line_color", parse_color("#FFFF00"));
              Color dy = p.color("dy_line_color");
              if (p.is_set("dy_line_color")) s.dy_line_color = &dy;
              s.dx_label = label_opt(p, c, "dx_label", owner(p, c).get());
              s.dy_label = label_opt(p, c, "dy_label", owner(p, c).get());
              s.include_secant_line = p.b("include_secant_line", true);
              s.secant_line_color = p.color("secant_line_color", parse_color("GREEN"));
              s.secant_line_length = p.f("secant_line_length", 10);
              return axes_secant_slope_group(*owner(p, c), p.f("x"), *other(p, c, "graph"), s);
          }, "axes.get_secant_slope_group(x, graph, dx): the dx and dy lines of a secant, with the secant.");
        {
            // Brace.get_text("a", "b") / get_tex(...): a Tex / MathTex put at the tip (put_at_tip: next_to the tip, buff 0.25)
            auto text = P("text", PK::StringList, json::array({"text"}), "the strings of the label");
            text.positional = text.variadic = true;
            for (const char* which : {"get_text", "get_tex"}) {
                bool tex = std::string(which) == "get_tex";
                F(which, {text, P("use_next_to", PK::Bool, true), Pf("buff", 0.25, 0, 2)},
                  [owner, tex](auto& p, BuildCtx& c) {
                      auto brace = owner(p, c);
                      auto strings = p.strings("text");
                      MobPtr m = tex ? MathTex(strings) : Tex(strings);
                      brace_put_at_tip(*brace, *m, p.b("use_next_to", true), p.f("buff", 0.25));
                      return m;
                  }, tex ? "brace.get_tex(\"a\"): a MathTex at the tip of the brace." : "brace.get_text(\"a\"): a Tex at the tip of the brace.");
            }
        }
        {
            auto at = P("pos", PK::Python, "(1, 1)", "(row, column), counted from 1");
            at.positional = true;
            auto cell_pos = [](const ParamReader& p) {
                return cell_position(p.is_set("pos") ? p.s("pos") : "(1, 1)");
            };
            F("get_cell", {at}, [owner, cell_pos](auto& p, BuildCtx& c) { return table_cell(owner(p, c), cell_pos(p)); },
              "table.get_cell((2, 2), color=RED): a Polygon around one cell.");
            F("get_highlighted_cell", {at, P("color", PK::Color, "#FFFF00"), Pf("fill_opacity", 0.75, 0, 1), Pf("buff", 0.0, 0, 2),
                         Pf("stroke_width", nullptr, 0, 20), Pf("stroke_opacity", nullptr, 0, 1), P("stroke_color", PK::Color, nullptr)},
              [owner, cell_pos](auto& p, BuildCtx& c) {
                  auto cell = table_cell(owner(p, c), cell_pos(p));
                  auto bg = BackgroundRectangle(*cell, p.f("buff", 0.0), p.f("fill_opacity", 0.75));
                  bg->fill_color = bg->stroke_color = p.color("color", parse_color("#FFFF00"));
            if (p.is_set("stroke_width")) bg->stroke_width = p.f("stroke_width");  // **kwargs of BackgroundRectangle
            if (p.is_set("stroke_opacity")) bg->stroke_opacity = p.f("stroke_opacity");
            if (p.is_set("stroke_color")) bg->stroke_color = p.color("stroke_color");
                  return bg;
              }, "table.get_highlighted_cell((2, 2), color=GREEN): a BackgroundRectangle of one cell.");
        }
        F("get_subcurve", {pos(Pf("a", 0.0, 0, 1)), pos(Pf("b", 1.0, 0, 1))}, [owner](auto& p, BuildCtx& c) {
              auto src = owner(p, c);
              double a = p.f("a"), b = p.f("b");
              auto vm = src->copy();
              if (src->has_points() && src->is_closed() && a > b) {  // across the start of a closed curve
                  vm->pointwise_become_partial(*src, a, 1, true);
                  auto v2 = src->copy();
                  v2->pointwise_become_partial(*src, 0, b, true);
                  if (vm->has_new_path_started()) vm->points.pop_back();
                  vm->points.insert(vm->points.end(), v2->points.begin(), v2->points.end());
              } else vm->pointwise_become_partial(*src, a, b, true);
              return vm;
          }, "vmobject.get_subcurve(a, b): the part of the outline between the proportions a and b, as a new object.");
        F("get_pieces", {pos(Pi("n_pieces", 4, 1, 100))}, [owner](auto& p, BuildCtx& c) {
              auto src = owner(p, c);
              auto tmpl = src->copy();
              tmpl->submobjects.clear();
              int n = p.i("n_pieces", 4);
              auto g = VMobject::make("Group");
              for (int k = 0; k < n; ++k) {  // np.linspace(0, 1, n + 1), pairwise
                  double a1 = (double)k / n, a2 = (double)(k + 1) / n;
                  auto piece = tmpl->copy();
                  piece->pointwise_become_partial(*src, a1, a2, true);
                  g->add(piece);
              }
              return g;
          }, "mobject.get_pieces(n): a group of n parts of the outline.");
        F("get_tips", {}, [owner](auto& p, BuildCtx& c) -> MobPtr {  // TipableVMobject.get_tips(): a VGroup of the tips
              auto m = owner(p, c);
              std::vector<MobPtr> tips;
              for (bool at_start : {false, true}) if (auto t = current_tip(*m, at_start)) tips.push_back(t->copy());
              return VGroup(tips);
          }, "arrow.get_tips(): a group with the tips.");
        F("pop_tips", {}, [owner](auto& p, BuildCtx& c) -> MobPtr {  // t = arrow.pop_tips(): the group of the tips that come off
              auto m = owner(p, c);
              std::vector<MobPtr> tips;
              for (bool at_start : {false, true}) if (auto t = current_tip(*m, at_start)) tips.push_back(t->copy());
              return VGroup(tips);
          }, "arrow.pop_tips(): takes the tips off and returns them as a group.");
        // r = g.remove_vertices(1) / g.remove_edges((1, 2)): the group of what comes off (the importer runs the method on g after it)
        for (const char* name : {"remove_vertices", "remove_edges"}) {
            auto items = P(name + 7, PK::Python, json::array());
            items.positional = items.variadic = items.raw = true;
            const bool vertices = name[7] == 'v';
            F(name, {items}, [owner, vertices](auto& p, BuildCtx& c) -> MobPtr {
                  auto g = std::make_shared<VMobject>(*owner(p, c));  // shallow: it loses them, and they are the graph's own parts
                  if (!g->graph_info || g->graph_info->part != 0) throw std::runtime_error("remove_vertices / remove_edges needs a Graph or DiGraph");
                  auto cfg = graph_call_config(p, c, g->type_name == "DiGraph", vertices ? "vertices" : "", vertices ? "" : "edges");
                  return VGroup(vertices ? graph_remove_vertices(*g, cfg.vertices) : graph_remove_edges(*g, cfg.edges));
              }, std::string("graph.") + name + "(...): the group of the removed parts.");
        }
        F("get_tip", {}, [owner](auto& p, BuildCtx& c) -> MobPtr {  // the (first) tip; Manim raises when there is none
              auto m = owner(p, c);
              for (bool at_start : {false, true}) if (auto t = current_tip(*m, at_start)) return t->copy();
              throw std::runtime_error("get_tip(): tip not found");
          }, "arrow.get_tip(): the tip.");
        F("get_lines", {}, [owner](auto& p, BuildCtx& c) -> MobPtr {  // Angle.get_lines(): VGroup(*self.lines)
              auto m = owner(p, c);
              auto a = m->hidden_parts.find("line1"), b = m->hidden_parts.find("line2");
              if (a == m->hidden_parts.end() || b == m->hidden_parts.end()) throw std::runtime_error("get_lines() is a method of Angle");
              return VGroup({a->second->copy(), b->second->copy()});
          }, "angle.get_lines(): the two lines the angle was made from.");
        F("coordinate_label", {P("integer_labels", PK::Bool, true), Pi("n_dim", 2, 1, 3), P("color", PK::Color, nullptr)},
          [owner](auto& p, BuildCtx& c) -> MobPtr {  // Vector.coordinate_label(): a Matrix of the coordinates next to the tip
              auto m = owner(p, c);
              Vec3 s0, end;
              line_ends(*m, s0, end);
              double comp[3] = {end.x, end.y, end.z};
              int n = std::max(1, std::min(3, p.i("n_dim", 2)));
              std::string rows = "[";
              for (int k = 0; k < n; ++k) {
                  // np.round(vect).astype(int) (no "-0"), else str() of the float: "2.7", "1.0"
                  std::string entry = p.b("integer_labels", true) ? std::to_string((long long)std::nearbyint(comp[k])) : python_float_text(comp[k]);
                  rows += std::string(k ? ", " : "") + "[" + entry + "]";
              }
              std::string kwargs = p.s("extra_kwargs");  // (**kwargs go to Matrix: left_bracket, v_buff, element_to_mobject_config...)
              auto label = built_from_expression("Matrix(" + rows + "]" + (kwargs.empty() ? "" : ", " + kwargs) + ")", c);
              if (!label) throw std::runtime_error("coordinate_label: cannot build the Matrix");
              label->scale(1.0 - 0.2);  // LARGE_BUFF - 0.2
              Vec3 shift = end;
              if (end.x >= 0) shift = shift - (label->get_critical_point(LEFT) + LEFT * 0.25);  // pointing right
              else shift = shift - (label->get_critical_point(RIGHT) + RIGHT * 0.25);           // pointing left
              label->shift(shift);
              if (p.is_set("color")) label->set_color(p.color("color"));
              return label;
          }, "vector.coordinate_label(): the coordinates as a Matrix next to the tip.");
        {
            MobjectDef d;  // no parameters of its own: what follows .copy() are method calls
            d.name = "copy"; d.category = "Made by a method"; d.native = true; d.style_family = false;
            d.params = {Pm("mobject", false)};
            d.mobject_method = "copy";
            d.build = [owner](const ParamReader& p, BuildCtx& c) { return owner(p, c)->copy(); };
            d.doc = "mobject.copy(): a second, independent object that looks the same.";
            v.push_back(d);
        }
    }
    return v;
}

// Table.create(lag_ratio=1, ...): Create(lines), Create(entries, z_index 2), Write(labels), FadeIn(entry background rectangles)
namespace {
class TableCreateGroup : public AnimationGroup {
public:
    MobPtr table;
    TableCreateGroup(std::vector<AnimPtr> a, double lag, MobPtr t) : AnimationGroup(std::move(a), lag), table(std::move(t)) {}
    void setup_scene(Scene& s) override {
        if (!s.in_family(table.get())) s.add(table);  // Manim adds the parts; they all belong to the table
        AnimationGroup::setup_scene(s);
    }
};
}  // namespace
static AnimPtr table_create(const MobPtr& table, const ParamReader& p) {
    auto lines = VGroup();
    lines->add(matrix_table_part(table, "get_vertical_lines"));
    lines->add(matrix_table_part(table, "get_horizontal_lines"));
    auto entries = matrix_table_part(table, "get_entries_without_labels");
    for (auto* x : entries->family()) x->z_index = 2;  // set_z_index(2)
    auto labels = matrix_table_part(table, "get_labels");
    // line_animation=Create, label_animation=Write, element_animation=Create, entry_animation=FadeIn: the classes the parts appear with
    auto make = [&p](const char* param, const char* dflt, const MobPtr& target) -> AnimPtr {
        std::string kind = p.s(param, dflt);
        size_t a = kind.find_first_not_of(" \t\"'"), b = kind.find_last_not_of(" \t\"'");
        kind = a == std::string::npos ? "" : kind.substr(a, b - a + 1);
        if (kind.rfind("manim.", 0) == 0) kind = kind.substr(6);
        if (kind == "FadeIn") return FadeIn(target);
        if (kind == "GrowFromCenter") return GrowFromCenter(target);
        if (kind == "Write") return std::make_shared<Write>(target);
        if (kind == "Create") return std::make_shared<Create>(target);
        throw std::runtime_error(std::string("create: ") + param + "=" + kind + " is not supported (FadeIn, GrowFromCenter, Write, Create)");
    };
    std::vector<AnimPtr> anims = {make("line_animation", "Create", lines), make("element_animation", "Create", entries)};
    if (!labels->submobjects.empty()) anims.push_back(make("label_animation", "Write", labels));
    auto all_entries = matrix_table_part(table, "get_entries");
    for (auto& e : entries->submobjects) {
        MobPtr bg;
        auto h = e->hidden_parts.find("background_rectangle");
        if (h != e->hidden_parts.end()) bg = h->second;
        else if (!e->submobjects.empty() && e->submobjects[0]->type_name == "BackgroundRectangle") bg = e->submobjects[0];
        if (bg) anims.push_back(make("entry_animation", "FadeIn", bg));
    }
    (void)all_entries;
    if (p.is_set("run_time"))  // the keyword arguments go to every creation animation
        for (auto& a : anims) a->run_time = p.f("run_time");
    if (p.is_set("rate_func"))
        for (auto& a : anims) a->rate_func = rate_func_by_name(p.s("rate_func"));
    auto g = std::make_shared<TableCreateGroup>(anims, p.is_set("lag_ratio") ? p.f("lag_ratio") : 1.0, table);
    g->own_timing = true;
    return g;
}

// ------------------------------------------------------------------ native animations
using AB = std::function<AnimPtr(const ParamReader&, BuildCtx&)>;

static AnimationDef A(const std::string& name, const std::string& cat, std::vector<ParamDef> params, AB build,
                      const std::string& doc = "") {
    AnimationDef d;
    d.name = name; d.category = cat; d.native = true; d.doc = doc;
    d.params = std::move(params);
    for (auto& c : common_anim_params()) if (!d.param(c.name)) d.params.push_back(c);
    // Manim's default of suspend_mobject_updating is False for these (the others: True)
    static const std::set<std::string> keeps_updaters = {"UpdateFromFunc", "UpdateFromAlphaFunc", "ChangingDecimal", "ChangeDecimalToValue",
        "ShowIncreasingSubsets", "ShowSubmobjectsOneByOne", "AddTextLetterByLetter", "RemoveTextLetterByLetter", "TypeWithCursor",
        "UntypeWithCursor", "PhaseFlow", "MoveAlongPath"};  // Homotopy and its subclasses keep Animation's True (movement.py:31-143)
    bool keep = keeps_updaters.count(name) > 0;
    d.build = [build, keep](const ParamReader& p, BuildCtx& ctx) -> AnimPtr {
        auto a = build(p, ctx);
        if (a && keep) a->suspend_mobject_updating = false;
        if (a) { apply_path_params(*a, p, &ctx); apply_anim_common(*a, p); }
        return a;
    };
    return d;
}

// ------------------------------------------------------------------ mobject methods
const ParamDef* MethodDef::param(const std::string& n) const {
    for (auto& p : params) if (p.name == n) return &p;
    return nullptr;
}

using MA = std::function<void(VMobject&, const ParamReader&, BuildCtx&)>;

static MethodDef Mth(const std::string& name, std::vector<ParamDef> params, MA apply, const std::string& doc = "") {
    MethodDef d;
    d.name = name; d.params = std::move(params); d.apply = std::move(apply);
    d.doc = doc.empty() ? "mobject." + name + "(...)" : doc;
    return d;
}

static double coord(const Vec3& v, int dim) { return dim == 0 ? v.x : dim == 1 ? v.y : v.z; }
static Vec3 unit(int dim) { return dim == 0 ? RIGHT : dim == 1 ? UP : OUT; }
static double length_over_dim(const VMobject& m, int dim) {
    Vec3 lo, hi;
    m.bounding_box(lo, hi);
    return coord(hi, dim) - coord(lo, dim);
}
// Mobject.set_coord: move so that the critical point in `direction` has this coordinate.
static void set_coord(VMobject& m, double value, int dim, const Vec3& direction) {
    m.shift(unit(dim) * (value - coord(m.get_critical_point(direction), dim)));
}
// Mobject.rescale_to_fit
static void rescale_to_fit(VMobject& m, double length, int dim, bool stretch) {
    double old = length_over_dim(m, dim);
    if (old < 1e-12) return;
    if (stretch) m.stretch(length / old, dim);
    else if (m.attrs.count("arrow")) arrow_scale(m, length / old);  // Arrow.scale: the tips keep their size
    else m.scale(length / old);
}
static Vec3 about(const VMobject& m, const ParamReader& p);
// rescale_to_fit(length, dim, stretch, **kwargs): the keyword arguments (about_point, about_edge) go to scale / stretch
static void rescale_to_fit(VMobject& m, double length, int dim, bool stretch, const ParamReader& kw) {
    if (!kw.is_set("about_point") && !kw.is_set("about_edge")) { rescale_to_fit(m, length, dim, stretch); return; }
    double old = length_over_dim(m, dim);
    if (old < 1e-12) return;
    double f = length / old;
    Vec3 q = about(m, kw);
    if (stretch) {
        m.apply_points([&](const Vec3& pt) {
            Vec3 r = pt;
            double& c = dim == 0 ? r.x : dim == 1 ? r.y : r.z;
            c = coord(q, dim) + f * (c - coord(q, dim));
            return r;
        });
    } else if (m.attrs.count("arrow")) arrow_scale(m, f, kw.is_set("about_point") ? &q : nullptr, kw.vec("about_edge", ORIGIN));
    else m.scale(f, q);
}
// The point a scale or rotation is done about: about_point, else the about_edge of the bounding box.
// A list of sizes written as Python text (arrange_in_grid's row_heights / col_widths / buff): [1, None, 2], (0.25, 0.5),
// [0.6] * 4, [1, *[None] * 4, 1], [1] + [None] * 2, np.array([1, 2]), or one number. None is nullopt.
static void size_list(std::string text, std::vector<std::optional<double>>& out, const char* what) {
    auto strip = [](std::string s) {
        size_t a = s.find_first_not_of(" \t\r\n"), b = s.find_last_not_of(" \t\r\n");
        return a == std::string::npos ? std::string() : s.substr(a, b - a + 1);
    };
    auto close_of = [](const std::string& s, size_t open) {
        int depth = 0;
        for (size_t i = open; i < s.size(); ++i) {
            if (s[i] == '[' || s[i] == '(') ++depth;
            if ((s[i] == ']' || s[i] == ')') && --depth == 0) return i;
        }
        return std::string::npos;
    };
    auto split = [](const std::string& s, char sep) {  // at the top level; a `*` that starts an item (an unpacking) does not split
        std::vector<std::string> parts(1);
        int depth = 0;
        for (size_t i = 0; i < s.size(); ++i) {
            char ch = s[i];
            if (ch == '[' || ch == '(') ++depth;
            if (ch == ']' || ch == ')') --depth;
            bool lead = parts.back().find_first_not_of(" \t") == std::string::npos;
            bool power = sep == '*' && ((i + 1 < s.size() && s[i + 1] == '*') || (i > 0 && s[i - 1] == '*'));
            if (ch == sep && depth == 0 && !lead && !power) parts.emplace_back(); else parts.back() += ch;
        }
        return parts;
    };
    auto fail = [&]() -> std::runtime_error { return std::runtime_error(std::string("arrange_in_grid: cannot read ") + what + " " + text); };
    text = strip(text);
    if (text.empty()) throw fail();
    for (const char* wrap : {"np.array(", "np.asarray(", "numpy.array(", "list(", "tuple("}) {
        size_t n = std::strlen(wrap);
        if (text.compare(0, n, wrap) == 0 && close_of(text, n - 1) == text.size() - 1) { size_list(text.substr(n, text.size() - n - 1), out, what); return; }
    }
    bool has_list = text.find('[') != std::string::npos || (text[0] == '(' && split(text.substr(1), ',').size() > 1);
    if (!has_list) { out.push_back(text == "None" ? std::nullopt : std::optional<double>(Lambda("lambda t: " + text).number(0))); return; }
    auto sum = split(text, '+');
    if (sum.size() > 1) { for (auto& part : sum) size_list(part, out, what); return; }  // [1] + [None] * 2
    auto product = split(text, '*');
    if (product.size() > 1) {  // [0.6] * 4, 2 * [None]
        std::vector<std::optional<double>> one;
        double times = 1;
        bool found = false;
        for (auto& f : product) {
            std::string part = strip(f);
            if (!found && !part.empty() && (part[0] == '[' || part[0] == '(') && close_of(part, 0) == part.size() - 1) { size_list(part, one, what); found = true; }
            else times *= Lambda("lambda t: " + part).number(0);
        }
        if (!found) throw fail();
        for (long k = 0; k < std::lround(times); ++k) out.insert(out.end(), one.begin(), one.end());
        return;
    }
    if ((text[0] != '[' && text[0] != '(') || close_of(text, 0) != text.size() - 1) throw fail();
    for (auto& item : split(text.substr(1, text.size() - 2), ',')) {
        std::string part = strip(item);
        if (part.empty()) continue;
        if (part[0] == '*') { size_list(part.substr(1), out, what); continue; }  // *[None] * 4
        if (part == "None") out.push_back(std::nullopt);
        else out.push_back(Lambda("lambda t: " + part).number(0));
    }
}

// The matrix of apply_matrix, written as Python text: rows of numbers or expressions of any shape ([[1, PI / 4], [0, 1]],
// [[2, 1, 0]], [[2]]), np.array(...) of that, rotation_matrix(angle, axis), np.identity(n) / np.eye(n), np.diag([...]),
// and a number times one of these.
static std::vector<std::vector<double>> matrix_rows(const std::string& given, const char* who) {
    std::string text = trimmed(given);
    auto number = [&](const std::string& e) {
        try { return Lambda("lambda t: " + trimmed(e)).number(0); }
        catch (std::exception& err) { throw std::runtime_error(std::string(who) + ": cannot read the matrix entry " + trimmed(e) + " (" + err.what() + ")"); }
    };
    auto call = [&](const char* name, std::string& args) {  // name(args) as the whole text
        size_t n = std::strlen(name);
        if (text.compare(0, n, name) != 0 || text.size() < n + 2 || text[n] != '(' || text.back() != ')') return false;
        int depth = 0;
        for (size_t i = n; i + 1 < text.size(); ++i) {
            if (text[i] == '(' || text[i] == '[') ++depth;
            if ((text[i] == ')' || text[i] == ']') && --depth == 0) return false;
        }
        args = text.substr(n + 1, text.size() - n - 2);
        return true;
    };
    std::string args;
    for (const char* wrap : {"np.array", "numpy.array", "np.asarray", "np.matrix"})
        if (call(wrap, args)) return matrix_rows(args, who);
    if (call("rotation_matrix", args)) {  // (angle, axis): the columns are the turned unit vectors
        auto a = top_level_split(args);
        if (a.size() != 2) throw std::runtime_error(std::string(who) + ": rotation_matrix(angle, axis)");
        std::string axis = trimmed(a[1]);
        if (axis.rfind("axis", 0) == 0 && axis.find('=') != std::string::npos) axis = axis.substr(axis.find('=') + 1);
        Vec3 ax = Lambda("lambda t: " + axis).point(0);
        double angle = number(a[0]);
        Vec3 c[3] = {rotate_vec(RIGHT, angle, ax), rotate_vec(UP, angle, ax), rotate_vec(OUT, angle, ax)};
        return {{c[0].x, c[1].x, c[2].x}, {c[0].y, c[1].y, c[2].y}, {c[0].z, c[1].z, c[2].z}};
    }
    for (const char* name : {"np.identity", "np.eye", "np.diag"})
        if (call(name, args)) {
            std::vector<double> d;
            if (std::string(name) == "np.diag") { std::string in = trimmed(args); if (in.size() >= 2) for (auto& e : top_level_split(in.substr(1, in.size() - 2))) d.push_back(number(e)); }
            else d.assign((size_t)std::max(0.0, number(args)), 1.0);
            std::vector<std::vector<double>> rows(d.size(), std::vector<double>(d.size(), 0.0));
            for (size_t k = 0; k < d.size(); ++k) rows[k][k] = d[k];
            return rows;
        }
    if (text.size() >= 2 && ((text.front() == '[' && text.back() == ']') || (text.front() == '(' && text.back() == ')'))) {
        int depth = 0;
        bool whole = true;
        for (size_t i = 0; i + 1 < text.size(); ++i) {
            if (text[i] == '(' || text[i] == '[') ++depth;
            if ((text[i] == ')' || text[i] == ']') && --depth == 0) whole = false;
        }
        if (whole) {
            std::vector<std::vector<double>> rows;
            for (auto& r : top_level_split(text.substr(1, text.size() - 2))) {
                std::string u = trimmed(r);
                if (u.size() < 2 || !((u.front() == '[' && u.back() == ']') || (u.front() == '(' && u.back() == ')')))
                    throw std::runtime_error(std::string(who) + ": the matrix must be a list of rows, e.g. [[1, 1], [0, 2/3]] (got " + given + ")");
                std::vector<double> row;
                for (auto& e : top_level_split(u.substr(1, u.size() - 2))) row.push_back(number(e));
                rows.push_back(row);
            }
            return rows;
        }
    }
    {   // k * matrix, matrix * k, matrix / k
        int depth = 0;
        for (size_t i = 0; i < text.size(); ++i) {
            char ch = text[i];
            if (ch == '(' || ch == '[') ++depth;
            if (ch == ')' || ch == ']') --depth;
            if (depth != 0 || (ch != '*' && ch != '/') || i == 0 || i + 1 >= text.size() || text[i + 1] == '*' || text[i - 1] == '*') continue;
            std::string l = trimmed(text.substr(0, i)), r = trimmed(text.substr(i + 1));
            auto is_matrix = [](const std::string& s) { return !s.empty() && (s[0] == '[' || s.rfind("np.", 0) == 0 || s.rfind("rotation_matrix", 0) == 0) && s.rfind("np.pi", 0) != 0; };
            if (is_matrix(l) == is_matrix(r) || (ch == '/' && !is_matrix(l))) break;
            auto rows = matrix_rows(is_matrix(l) ? l : r, who);
            double k = number(is_matrix(l) ? r : l);
            for (auto& row : rows) for (auto& x : row) x = ch == '/' ? x / k : x * k;
            return rows;
        }
    }
    // m @ m, m.T, np.linalg.inv(m), m + np.eye(2): what the runner makes of the text
    if (std::vector<std::vector<double>> rows; py_matrix(text, rows)) return rows;
    throw std::runtime_error(std::string(who) + ": cannot read the matrix " + given);
}

// mob[index] (Mobject.__getitem__, mobject.py:2626): with points of its own the mobject itself is item 0, before its submobjects
static VMobject* mob_item(VMobject& m, long index, const char* who) {
    const bool own = m.has_points();
    const long n = (long)m.submobjects.size() + (own ? 1 : 0);
    if (index < -n || index >= n) throw std::runtime_error(std::string(who) + ": index_of_submobject_to_align is out of range");
    if (index < 0) index += n;
    if (own && index == 0) return &m;
    return m.submobjects[(size_t)(own ? index - 1 : index)].get();
}

static Vec3 about(const VMobject& m, const ParamReader& p) {
    if (p.is_set("about_point")) return p.vec("about_point");
    return m.get_critical_point(p.vec("about_edge", ORIGIN));
}

// ------------------------------------------------------------------ parts of objects
MobPtr object_part(const std::function<MobPtr(const std::string&)>& lookup, const std::string& ref) {
    size_t i = 0;
    while (i < ref.size() && (std::isalnum((unsigned char)ref[i]) || ref[i] == '_')) ++i;
    MobPtr m = lookup ? lookup(ref.substr(0, i)) : nullptr;
    while (m && i < ref.size()) {
        if (ref[i] == '[') {
            size_t close = ref.find(']', i);
            if (close == std::string::npos) return nullptr;
            std::string inner = ref.substr(i + 1, close - i - 1);
            if (m->graph_info) {  // Graph.__getitem__: a vertex name or an edge (u, v), not the index of a submobject
                m = graph_item(*m, inner);
                i = close + 1;
                continue;
            }
            if (m->type_name == "SampleSpace") {  // SampleSpace.__getitem__: horizontal_parts[i], else vertical_parts[i], else the submobjects
                MobPtr horizontal, vertical;
                for (auto& x : m->submobjects) { if (x->attrs.count("horizontal_parts")) horizontal = x; if (x->attrs.count("vertical_parts")) vertical = x; }
                if (horizontal || vertical) m = horizontal ? horizontal : vertical;
            }
            // Mobject.__getitem__ (mobject.py:2626): with points of its own, index 0 is the mobject itself and k is
            // submobjects[k - 1]; len() and slices count it; any Python slice (start:stop:step, negative steps) works
            std::vector<MobPtr> items;
            if (m->has_points()) items.push_back(m);
            items.insert(items.end(), m->submobjects.begin(), m->submobjects.end());
            if (m->type_name == "VDict") {  // VDict.__getitem__: the key, not the position
                std::string key = inner;
                size_t a = key.find_first_not_of(" \t\"'"), b = key.find_last_not_of(" \t\"'");
                key = a == std::string::npos ? "" : key.substr(a, b - a + 1);
                MobPtr found;
                for (size_t k = 0; k < m->submobjects.size() && k < m->dict_keys.size(); ++k) if (m->dict_keys[k] == key) found = m->submobjects[k];
                if (!found) throw std::runtime_error(ref + ": the VDict has no key " + inner);
                m = found;
                i = close + 1;
                continue;
            }
            long long n = (long long)items.size();
            auto number = [&](const std::string& t, bool& blank, bool& ok) -> long long {
                blank = t.find_first_not_of(" ") == std::string::npos;
                if (blank) return 0;
                char* end = nullptr;
                long long v = std::strtoll(t.c_str(), &end, 10);
                ok &= end != t.c_str() && std::string(end).find_first_not_of(" ") == std::string::npos;
                return v;
            };
            bool ok = true;
            std::vector<std::string> fields;
            for (size_t from = 0;;) {
                size_t c = inner.find(':', from);
                fields.push_back(inner.substr(from, c == std::string::npos ? std::string::npos : c - from));
                if (c == std::string::npos) break;
                from = c + 1;
            }
            if (fields.size() == 1) {
                bool blank;
                long long k = number(inner, blank, ok);
                if (!ok || blank) return nullptr;
                if (k < 0) k += n;
                if (k < 0 || k >= n) throw std::runtime_error(ref + ": the index is out of range (" + std::to_string(n) + " parts)");
                m = items[(size_t)k];
            } else if (fields.size() <= 3) {  // slice.indices(n)
                bool b0, b1, b2;
                long long start = number(fields[0], b0, ok), stop = number(fields[1], b1, ok), step = fields.size() == 3 ? number(fields[2], b2, ok) : 1;
                if (fields.size() == 3 && b2) step = 1;
                if (!ok) return nullptr;
                if (step == 0) throw std::runtime_error(ref + ": slice step cannot be zero");
                long long lo = step < 0 ? -1 : 0, hi = step < 0 ? n - 1 : n;
                auto clampi = [&](long long v, bool blank, long long dflt) {
                    if (blank) return dflt;
                    if (v < 0) { v += n; if (v < lo) v = lo; }
                    else if (v > hi) v = hi;
                    return v;
                };
                start = clampi(start, b0, step < 0 ? hi : lo);
                stop = clampi(stop, b1, step < 0 ? lo : hi);
                auto g = VGroup();
                if (!m->is_vmobject()) g->type_name = "Group";  // get_group_class(): a slice of a Group is a Group
                for (long long k = start; step > 0 ? k < stop : k > stop; k += step) g->add(items[(size_t)k]);

                m = g;
            } else return nullptr;
            i = close + 1;
        } else if (ref[i] == '.') {
            size_t e = i + 1;
            while (e < ref.size() && (std::isalnum((unsigned char)ref[e]) || ref[e] == '_')) ++e;
            std::string member = ref.substr(i + 1, e - i - 1);
            if ((e >= ref.size() || ref[e] != '(') && is_matrix_or_table(*m)) {  // the attributes: m.mob_matrix, m.elements, m.brackets, t.mob_table...
                static const std::map<std::string, std::string> attrs = {{"mob_matrix", "get_rows"}, {"mob_table", "get_rows"}, {"elements", "get_entries"},
                    {"brackets", "get_brackets"}, {"elements_without_labels", "get_entries_without_labels"},
                    {"horizontal_lines", "get_horizontal_lines"}, {"vertical_lines", "get_vertical_lines"}};
                auto a = attrs.find(member);
                auto part = a == attrs.end() ? nullptr : matrix_table_part(m, a->second, {});
                if (part) { m = part; i = e; continue; }
            }
            if (e < ref.size() && ref[e] == '(' && is_matrix_or_table(*m)) {  // t.get_rows(), t.get_entries((2, 2)), m.get_brackets()
                if (member == "get_mob_matrix") member = "get_rows";  // the rows as lists: [i][j] is the same entry
                int d = 0;
                size_t close = e;
                for (; close < ref.size(); ++close) { if (ref[close] == '(') ++d; else if (ref[close] == ')' && --d == 0) break; }
                if (close >= ref.size()) return nullptr;
                std::vector<int> at = cell_position(ref.substr(e + 1, close - e - 1));
                auto part = matrix_table_part(m, member, at);
                if (!part) return nullptr;
                m = part;
                i = close + 1;
                continue;
            }
            if (member == "submobjects" && (e >= ref.size() || ref[e] != '(')) {  // the list, without the mobject itself
                auto g = VGroup();
                for (auto& x : m->submobjects) g->add(x);
                m = g;
                i = e;
                continue;
            }
            if (member == "get_part_by_tex" && e < ref.size() && ref[e] == '(') {  // t.get_part_by_tex("=")
                size_t close = e + 1;
                char quote = 0;
                for (int d = 1; close < ref.size(); ++close) {
                    char ch = ref[close];
                    if (quote) { if (ch == '\\') ++close; else if (ch == quote) quote = 0; }
                    else if (ch == '"' || ch == '\'') quote = ch;
                    else if (ch == '(') ++d;
                    else if (ch == ')' && --d == 0) break;
                }
                if (close >= ref.size()) return nullptr;
                std::string tex, arg = ref.substr(e + 1, close - e - 1);
                size_t eq = arg.find_first_not_of(" ");
                if (arg.compare(eq == std::string::npos ? 0 : eq, 4, "tex=") == 0) arg = arg.substr(arg.find('=') + 1);
                if (!py_string(arg, tex)) return nullptr;
                m = tex_part_by_tex(*m, tex);
                if (!m) return nullptr;
                i = close + 1;
                continue;
            }
            if (member == "id_to_vgroup_dict" && e < ref.size() && ref[e] == '[') {  // SVGMobject.id_to_vgroup_dict["name"]
                const size_t close = ref.find(']', e);
                std::string key;
                if (close == std::string::npos || !py_string(ref.substr(e + 1, close - e - 1), key)) return nullptr;
                auto g = VGroup();
                for (auto& s : m->submobjects) if (key == "root" || s->attrs.count("svg_group:" + key)) g->add(s);
                m = g;
                i = close + 1;
                continue;
            }
            if ((member == "get_tip" || member == "get_tips") && e + 1 < ref.size() && ref[e] == '(' && ref[e + 1] == ')') {
                // TipableVMobject.get_tip() / get_tips() (arc.py:245-268): the real tips, self.tip before self.start_tip
                MobPtr tip = current_tip(*m, false), start = current_tip(*m, true);
                if (member == "get_tips") {
                    auto g = VGroup();
                    if (tip) g->add(tip);
                    if (start) g->add(start);
                    m = g;
                } else if (!(m = tip ? tip : start)) return nullptr;
                i = e + 2;
                continue;
            }
            if (member == "get_axis" && e < ref.size() && ref[e] == '(') {  // ax.get_axis(0): self.axes[index]
                size_t close = ref.find(')', e);
                if (close == std::string::npos) return nullptr;
                std::string index = trimmed(ref.substr(e + 1, close - e - 1));
                if (index != "0" && index != "1" && index != "2") return nullptr;
                member = index == "0" ? "x_axis" : index == "1" ? "y_axis" : "z_axis";
                e = close + 1;
            }
            if (e + 1 < ref.size() && ref[e] == '(' && ref[e + 1] == ')') {  // ax.get_x_axis(), ax.get_axes(), line.get_tick_marks()
                e += 2;
                if (member.rfind("get_", 0) == 0) member = member.substr(4);
                if (member == "tick_marks") member = "ticks";
                else if (member == "x_axis" || member == "y_axis" || member == "z_axis" || member == "axes") {} else return nullptr;
            }
            int dim = member == "x_axis" ? 0 : member == "y_axis" ? 1 : member == "z_axis" ? 2 : -1;
            auto flagged = [&](const char* flag, bool last) -> MobPtr {  // a part that the builder marked (ticks, numbers, lines...)
                MobPtr found;
                for (auto& s : m->submobjects) if (s->attrs.count(flag) && (last || !found)) found = s;
                return found;
            };
            bool is_line = m->attrs.count("x_min") > 0, is_plane = m->type_name == "NumberPlane" || m->type_name == "ComplexPlane";
            if (dim >= 0) {
                const VMobject* axis = axis_of(*m, dim);
                MobPtr found;
                for (auto& s : m->submobjects) if (s.get() == axis) found = s;
                m = found;
            } else if (member == "axes" && axis_of(*m, 0) && !is_line) {  // the group of the axes
                auto g = VGroup();
                for (int d = 0; d < 3; ++d)
                    if (auto* axis = axis_of(*m, d)) for (auto& s : m->submobjects) if (s.get() == axis) g->add(s);
                m = g;
            } else if (member == "coordinate_labels" && !is_line && axis_of(*m, 0) && (m->type_name == "Axes" || m->type_name == "ThreeDAxes" || m->type_name == "NumberPlane")) {
                auto g = VGroup();  // the labels the last add_coordinates() put on each axis (they are parts of the axes)
                for (int d = 0; d < 3; ++d)
                    if (auto* axis = axis_of(*m, d)) {
                        MobPtr found;
                        for (auto& s : axis->submobjects) if (s->attrs.count("coordinate_labels")) found = s;
                        if (found) g->add(found);
                    }
                m = g;
            } else if (is_line && member == "ticks") m = flagged("is_ticks", true);
            else if (is_line && member == "numbers") m = flagged("is_numbers", true);
            else if (is_line && member == "labels") m = flagged("is_labels", true);
            else if (member == "tip" || member == "start_tip") {  // TipableVMobject.tip / .start_tip (assign_tip_attr)
                m = current_tip(*m, member == "start_tip");
            } else if (m->attrs.count("is_polyhedron") && (member == "faces" || member == "graph") && m->submobjects.size() >= 2) {
                m = m->submobjects[member == "faces" ? 0 : 1];  // Polyhedron.faces (a VGroup) and .graph
            } else if (member == "grid_lines" && (m->type_name == "Rectangle" || m->type_name == "Square" || m->type_name == "RoundedRectangle" ||
                                                  m->type_name == "SurroundingRectangle" || m->type_name == "BackgroundRectangle")) {  // Rectangle.grid_lines (an empty VGroup without steps)
                MobPtr found = flagged("is_grid_lines", false);
                m = found ? found : VGroup();
            } else if (!is_line && (member == "tip" || member == "start_tip")) {  // TipableVMobject.tip / .start_tip (an Arrow, a line or arc after add_tip)
                MobPtr tip;
                for (auto& s : m->submobjects)
                    if (!tip && is_arrow_tip(*s) && (s->attrs.count("at_start") && s->attrs.at("at_start") != 0) == (member == "start_tip")) tip = s;
                m = tip;
            } else if (member == "label" && (m->type_name == "LabeledLine" || m->type_name == "LabeledArrow" || m->type_name == "LabeledPolygram")) {
                MobPtr found;  // LabeledLine.label: the Label (a VGroup of background_rect, rendered_label, frame)
                for (auto& s : m->submobjects) if (s->type_name == "Label") found = s;
                m = found;
            } else if (m->type_name == "Label" && m->submobjects.size() >= 3 && (member == "background_rect" || member == "rendered_label" || member == "frame")) {
                m = m->submobjects[member == "background_rect" ? 0 : member == "rendered_label" ? 1 : 2];
            } else if (member == "background_rectangle") {  // what add_background_rectangle() made (the newest is in front of the older ones)
                m = flagged("is_background_rectangle", false);
            } else if (is_plane && member == "background_lines") m = flagged("is_background_lines", false);
            else if (is_plane && member == "faded_lines") m = flagged("is_faded_lines", false);
            else if (is_plane && (member == "x_lines" || member == "y_lines")) {
                auto bg = flagged("is_background_lines", false);
                if (!bg) return nullptr;
                size_t nx = (size_t)bg->attrs["x_lines_n"];
                auto g = VGroup();
                for (size_t k = 0; k < bg->submobjects.size(); ++k) if ((k < nx) == (member == "x_lines")) g->add(bg->submobjects[k]);
                m = g;
            } else if (m->type_name == "StreamLines" && member == "stream_lines") {  // (the same list as the submobjects)
            } else if (m->type_name == "BarChart" && member == "bars" && !m->submobjects.empty() && m->submobjects[0]->attrs.count("is_bars")) {
                m = m->submobjects[0];  // BarChart.bars (the first submobject: add_to_back)
            } else if (m->type_name == "SampleSpace" && (member == "horizontal_parts" || member == "vertical_parts" || member == "title")) {
                MobPtr found;  // the last division made (Manim assigns the attribute again); title: add_title
                for (auto& x : m->submobjects) if (x->attrs.count(member)) found = x;
                m = found;
            } else if (member == "chars" && (m->type_name == "Text" || m->type_name == "MarkupText" || m->type_name == "Paragraph")) {
                // Text.chars is VGroup(*submobjects), Paragraph.chars the group of its lines: x.chars[i] is x[i]
            } else if (member == "lines_chars" && m->type_name == "Paragraph") {
                // list(self.chars)
            } else if (member == "lines_text" && m->type_name == "Paragraph") {
                auto g = VGroup();  // the Text the lines were cut from: its glyphs are the lines' glyphs
                for (auto& l : m->submobjects) for (auto& ch : l->submobjects) g->add(ch);
                m = g;
            } else if (m->type_name == "Code" && (member == "code_lines" || member == "line_numbers" || member == "background")) {
                const char* flag = member == "code_lines" ? "code_lines" : member == "line_numbers" ? "code_line_numbers" : "code_background";
                MobPtr found = flagged(flag, false);  // line_numbers is absent without add_line_numbers
                if (!found) return nullptr;
                m = found;
            } else if (m->type_name == "Title" && member == "underline") {
                MobPtr found = flagged("title_underline", false);
                if (!found) return nullptr;
                m = found;
            } else if (flagged(("part_" + member).c_str(), true)) {
                m = flagged(("part_" + member).c_str(), true);  // secant group: dx_line, df_line...; label.dot; plane.coordinate_labels
            } else if (member == "target") m = m->target;
            else if (member == "saved_state") m = m->saved_state;
            else if (member == "display_frame") m = m->submobjects.empty() ? nullptr : m->submobjects[0];
            else if ((member == "vertices" || member == "edges") && m->graph_info) m = graph_member(m, member);
            else if ((m->type_name == "BraceLabel" || m->type_name == "BraceText") && (member == "brace" || member == "label") && m->submobjects.size() >= 2) {
                auto h = m->hidden_parts.find(member);  // shift_brace assigns a new brace that is not added
                m = h != m->hidden_parts.end() ? h->second : m->submobjects[member == "brace" ? 0 : 1];
            } else if (m->type_name == "Variable" && member == "tracker") { auto h = m->hidden_parts.find("tracker"); m = h == m->hidden_parts.end() ? nullptr : h->second; }
            else if (m->type_name == "Variable" && (member == "label" || member == "value") && m->submobjects.size() >= 2) m = m->submobjects[member == "label" ? 0 : 1];
            else return nullptr;
            i = e;
        } else return nullptr;
    }
    return m;
}

// str(float) of Python: the shortest text that reads back as the same number, "1.0" for a whole one
static std::string python_float_text(double v) {
    char buf[40];
    for (int digits = 1; digits <= 17; ++digits) {
        std::snprintf(buf, sizeof buf, "%.*g", digits, v);
        if (std::strtod(buf, nullptr) == v) break;
    }
    std::string s = buf;
    if (s.find('e') != std::string::npos && std::abs(v) >= 1e-4 && std::abs(v) < 1e16) {  // Python writes these without an exponent
        std::snprintf(buf, sizeof buf, "%.0f", v);
        s = buf;
    }
    if (s.find_first_of(".en") == std::string::npos) s += ".0";
    return s;
}

// ------------------------------------------------------------------ updaters
static std::string num_text(double v) {
    char buf[40];
    std::snprintf(buf, sizeof buf, "(%.17g)", v);
    return buf;
}
static std::string vec_text(const Vec3& v) {
    char buf[120];
    std::snprintf(buf, sizeof buf, "np.array([%.17g, %.17g, %.17g])", v.x, v.y, v.z);
    return buf;
}
static bool ident_char(char ch) { return std::isalnum((unsigned char)ch) || ch == '_'; }

// The text with every `name` (an identifier on its own, not a keyword argument) replaced by `value`.
static std::string substitute_name(const std::string& text, const std::string& name, const std::string& value) {
    std::string out;
    for (size_t i = 0; i < text.size();) {
        char quote = text[i];
        if (quote == '"' || quote == '\'') {
            size_t end = text.find(quote, i + 1);
            end = end == std::string::npos ? text.size() : end + 1;
            const bool f = i > 0 && (text[i - 1] == 'f' || text[i - 1] == 'F') && (i < 2 || !ident_char(text[i - 2]));
            for (size_t k = i; k < end; ++k) {  // f"{x:.2f}": what is inside the braces
                const size_t close = f && text[k] == '{' && text[k + 1] != '{' ? text.find('}', k) : std::string::npos;
                out += text[k];
                if (f && text[k] == '{' && text[k + 1] == '{') out += text[++k];
                if (close == std::string::npos || close >= end) continue;
                out += substitute_name(text.substr(k + 1, close - k - 1), name, value) + "}";
                k = close;
            }
            i = end;
            continue;
        }
        bool here = text.compare(i, name.size(), name) == 0 && (i == 0 || (!ident_char(text[i - 1]) && text[i - 1] != '.')) &&
                    (i + name.size() >= text.size() || !ident_char(text[i + name.size()]));
        if (here) {
            size_t after = text.find_first_not_of(' ', i + name.size());
            if (after != std::string::npos && text[after] == '=' && (after + 1 >= text.size() || text[after + 1] != '=')) here = false;
        }
        if (here) { out += value; i += name.size(); } else out += text[i++];
    }
    return out;
}

// lambda m, dt, s=2: m.rotate(s * dt): a parameter with a default value (the loop variable, kept with `s=s`) is never
// given by Manim, which calls with the mobject (and dt, or alpha), so it is that value: written into the body.
static void bind_lambda_defaults(std::vector<std::string>& names, std::string& body) {
    for (size_t i = 1; i < names.size();) {
        size_t eq = names[i].find('=');
        std::string name = names[i].substr(0, eq);
        name.erase(name.find_last_not_of(" \t") + 1);
        if (eq == std::string::npos || name == "dt") { ++i; continue; }
        body = substitute_name(body, name, "(" + names[i].substr(eq + 1) + ")");
        names.erase(names.begin() + (std::ptrdiff_t)i);
    }
}

// A number or a truth value written as Python: "not True", "3 > 2 and 1", "0.5 * 2"
static bool number_value(const std::string& text, double& out) {
    try {
        ExprValue v = Lambda("lambda: " + text).call({});
        if (v.is_vec) return false;
        out = v.num();
        return true;
    } catch (std::exception&) { return false; }
}
static bool point_value(const std::string& text, Vec3& out) {
    try {
        ExprValue v = Lambda("lambda: " + text).call({});
        out = v.v;
        return v.is_vec;
    } catch (std::exception&) { return false; }
}

// dot.get_center(), tracker.get_value(), sq.get_corner(UL), sq.width ... -> the value as text. False: not such a call.
static std::vector<std::string> top_level_split(const std::string& s) {
    std::vector<std::string> out;
    std::string cur;
    int depth = 0;
    for (char ch : s) {
        if (ch == '(' || ch == '[' || ch == '{') ++depth;
        else if (ch == ')' || ch == ']' || ch == '}') --depth;
        if (ch == ',' && depth == 0) { out.push_back(cur); cur.clear(); } else cur += ch;
    }
    if (cur.find_first_not_of(" \t\n") != std::string::npos) out.push_back(cur);
    return out;
}

// colorscale=[BLUE, RED] or [(BLUE, -1), (RED, 1)]: the colours, and the pivots of the pairs (empty for a plain list)
static void parse_colorscale(const std::string& text, std::vector<Color>& colors, std::vector<double>& pivots, const char* who) {
    size_t a = text.find('['), b = text.rfind(']');
    if (a == std::string::npos || b == std::string::npos) throw std::runtime_error(std::string(who) + ": colorscale is a list of colours");
    for (auto item : top_level_split(text.substr(a + 1, b - a - 1))) {
        size_t open = item.find('('), comma = item.rfind(','), close = item.rfind(')');
        bool pair = open != std::string::npos && comma != std::string::npos && close != std::string::npos && comma > open &&
                    item.find_first_not_of(" \t\n") == open;
        auto cs = colors_in(pair ? item.substr(open + 1, comma - open - 1) : item);
        if (cs.empty()) throw std::runtime_error(std::string(who) + ": cannot read the colour " + item);
        colors.push_back(cs[0]);
        if (pair) pivots.push_back(std::atof(item.substr(comma + 1, close - comma - 1).c_str()));
    }
}

static void fill_by_value(VMobject& t, const VMobject& axes, int axis, const std::string& text) {
    const VMobject* line = axis_of(axes, axis);
    if (!line) throw std::runtime_error("set_fill_by_value needs the axes the surface is drawn in");
    std::vector<Color> colors;
    std::vector<double> pivots;
    parse_colorscale(text, colors, pivots, "set_fill_by_value");
    if (colors.size() < 2) throw std::runtime_error("set_fill_by_value needs at least two colours");
    if (pivots.size() != colors.size()) {
        double lo = line->attrs.count("x_min") ? line->attrs.at("x_min") : -1, hi = line->attrs.count("x_max") ? line->attrs.at("x_max") : 1;
        pivots.clear();
        for (size_t i = 0; i < colors.size(); ++i) pivots.push_back(lo + (hi - lo) * i / (colors.size() - 1.0));
    }
    for (auto* m : t.family_with_points()) {
        Vec3 co = point_to_coords(axes, m->point_from_proportion(0.5));
        double val = axis == 0 ? co.x : axis == 1 ? co.y : co.z;
        Color col = colors.back();
        if (val <= pivots.front()) col = colors.front();
        else if (val < pivots.back())
            for (size_t i = 1; i < pivots.size(); ++i)
                if (pivots[i] > val) {
                    double k = std::min(1.0, (val - pivots[i - 1]) / (pivots[i] - pivots[i - 1]));
                    const Color& c0 = colors[i - 1]; const Color& c1 = colors[i];
                    col = Color{c0.r + (c1.r - c0.r) * k, c0.g + (c1.g - c0.g) * k, c0.b + (c1.b - c0.b) * k, 1};
                    break;
                }
        double fa = m->fill_color.a, sa = m->stroke_color.a;
        m->fill_color = col; m->stroke_color = col;
        m->fill_color.a = fa; m->stroke_color.a = sa;
    }
}

// CoordinateSystem.plot(colorscale=..., colorscale_axis=...): one colour per sample point, as a stroke gradient towards RIGHT
static void plot_colorscale(VMobject& g, const VMobject& cs, const Lambda& f, const std::vector<double>& x_range, const std::string& text, int axis) {
    if (axis < 0 || axis > 1) throw std::runtime_error("plot: colorscale_axis must be 0 or 1");
    if (x_range.empty()) throw std::runtime_error("plot: colorscale needs an x_range (Manim: object of type 'NoneType' has no len())");
    std::vector<Color> colors;
    std::vector<double> pivots;
    parse_colorscale(text, colors, pivots, "plot");
    if (colors.empty()) return;
    if (pivots.size() != colors.size()) {
        pivots.clear();
        const VMobject* line = axis_of(cs, axis);
        double lo = line ? line->attrs.at("x_min") : -1, hi = line ? line->attrs.at("x_max") : 1;
        double freq = (hi - lo) / (colors.size() - 1.0);  // np.arange(lo, hi + freq, freq)
        long n = freq > 0 ? (long)std::ceil((hi + freq - lo) / freq) : 0;
        for (long i = 0; i < n; ++i) pivots.push_back(lo + i * freq);
    }
    if (pivots.empty()) return;
    double res = x_range.size() == 2 ? 0.01 : x_range[2];
    if (res <= 0) return;
    long n = std::max(0L, (long)std::ceil((x_range[1] + res - x_range[0]) / res));  // np.arange(x0, x1 + res, res)
    std::vector<Color> list;
    for (long k = 0; k < n; ++k) {
        double x = x_range[0] + k * res, y = f.number(x), val = axis == 0 ? x : y;
        if (val <= pivots.front()) list.push_back(colors.front());
        else if (val >= pivots.back()) list.push_back(colors.back());
        else
            for (size_t i = 1; i < pivots.size() && i < colors.size(); ++i)
                if (pivots[i] > val) {
                    double a = std::min((val - pivots[i - 1]) / (pivots[i] - pivots[i - 1]), 1.0);
                    const Color &c0 = colors[i - 1], &c1 = colors[i];
                    list.push_back(Color{c0.r * (1 - a) + c1.r * a, c0.g * (1 - a) + c1.g * a, c0.b * (1 - a) + c1.b * a, c0.a * (1 - a) + c1.a * a});
                    break;
                }
    }
    if (list.empty()) return;
    g.stroke_color = list[0];
    g.stroke_gradient = list.size() > 1 ? list : std::vector<Color>{};
    g.sheen_direction = RIGHT;  // set_sheen_direction(RIGHT)
}

// Line3D / Arrow3D / Cone: Manim keeps their ends in attributes (Line3D.start / end) or in VectorizedPoint children.
static bool solid_ends(const VMobject& m, Vec3& s, Vec3& e) {
    std::vector<const VMobject*> vps;
    for (auto& c : m.submobjects) if (c->type_name == "VectorizedPoint" && c->has_points()) vps.push_back(c.get());
    if (m.type_name == "Cone" && vps.size() >= 2) { s = vps[0]->points[0]; e = vps[1]->points[0]; return true; }
    if ((m.type_name == "Line3D" || m.type_name == "Arrow3D") && m.attrs.count("start_x")) {
        auto a = [&](const char* k) { return m.attrs.at(k); };
        s = {a("start_x"), a("start_y"), a("start_z")};
        e = {a("end_x"), a("end_y"), a("end_z")};
        if (m.type_name == "Arrow3D" && !vps.empty()) e = vps[0]->points[0];  // Arrow3D.get_end: end_point.get_center()
        return true;
    }
    return false;
}

// The numbers of a vector or an array: np.array([1, 0, 0]) * 2 + UP
static bool number_list(const std::string& text, std::vector<double>& out) {
    if (array_value(text, out)) return !out.empty();
    try {
        const ExprValue v = Lambda("lambda t_: " + text).call({ExprValue()});
        if (!v.is_vec) return false;
        out = {v.v.x, v.v.y, v.v.z};
        return true;
    } catch (std::exception&) { return false; }
}

static bool live_value(const VMobject& m, const std::string& member, const std::string* args, std::string& out, BuildCtx* ctx = nullptr) {
    static const std::map<std::string, Vec3> edges = {{"get_center", ORIGIN}, {"get_top", UP}, {"get_bottom", DOWN},
                                                      {"get_left", LEFT}, {"get_right", RIGHT}};
    if (!args) {
        if ((member == "t_min" || member == "t_max") && m.attrs.count(member)) { out = num_text(m.attrs.at(member)); return true; }
        if (member == "points" && !m.points.empty()) {  // tracker.points, line.points: a row per point
            if (m.points.size() == 1) { out = vec_text(m.points[0]); return true; }  // (a (1, 3) array: where a point is wanted it is that point)
            out = "np.array([";
            for (size_t k = 0; k < m.points.size(); ++k) out += (k ? ", [" : "[") + num_text(m.points[k].x) + ", " + num_text(m.points[k].y) + ", " + num_text(m.points[k].z) + "]";
            out += "])";
            return true;
        }
        if (member == "values" && m.attrs.count("chart_values")) {  // BarChart.values: what change_bar_values was given last
            out = "[";
            for (size_t i = 0; i < (size_t)m.attrs.at("chart_values"); ++i) out += (i ? ", " : "") + num_text(m.attrs.at("value_" + std::to_string(i)));
            out += "]";
            return true;
        }
        if (member == "width") { out = num_text(m.width()); return true; }
        if (member == "height") { out = num_text(m.height()); return true; }
        if (member == "points") {  // len(graph.points), graph.points[-1]
            out = "[";
            for (size_t i = 0; i < m.points.size(); ++i) out += (i ? ", " : "") + vec_text(m.points[i]);
            out += "]";
            return true;
        }
        if (member == "depth") { out = num_text(m.get_critical_point(OUT).z - m.get_critical_point(IN).z); return true; }  // length_over_dim(2)
        if (member == "font_size" && (m.attrs.count("text_initial_height") || m.attrs.count("tex_initial_height"))) {  // the font_size properties
            bool text = m.attrs.count("text_initial_height") != 0;
            double ih = m.attrs.at(text ? "text_initial_height" : "tex_initial_height");
            if (ih > 0) { out = num_text(m.height() / ih * (text ? m.attrs.at("text_font_size") : 960.0)); return true; }
        }
        if (member == "font_size" && m.attrs.count("number") && m.attrs.count("initial_height") && m.attrs.at("initial_height") > 0) {
            out = num_text(m.height() / m.attrs.at("initial_height") * m.attrs.at("font_size"));  // DecimalNumber.font_size
            return true;
        }
        if (member == "stop_angle") { std::string none; return live_value(m, member, &none, out, ctx); }  // Arc.stop_angle is a property
        if (m.attrs.count("x_min") && m.attrs.count("nl_unit")) {  // the attributes of a NumberLine, as its constructor set them
            auto at = [&](const char* k, double fallback) { auto it = m.attrs.find(k); return it == m.attrs.end() ? fallback : it->second; };
            const double lo = at("x_min", 0), hi = at("x_max", 1), step = at("x_step", 1);
            if (member == "x_range") { out = vec_text({lo, hi, step}); return true; }
            if (member == "x_min" || member == "x_max" || member == "x_step") {  // scaling.function(self.x_range)
                out = num_text(axis_function(m, member == "x_min" ? lo : member == "x_max" ? hi : step));
                return true;
            }
            if (member == "length" && m.attrs.count("nl_length")) { out = num_text(at("nl_length", 1)); return true; }
            if (member == "unit_size") { out = num_text(at("nl_unit", 1) * (m.attrs.count("nl_unit_negative") ? -1 : 1)); return true; }
            static const std::map<std::string, std::pair<const char*, double>> plain = {
                {"tick_size", {"nl_tick_size", 0.1}}, {"font_size", {"nl_font_size", 36}}, {"line_to_number_buff", {"nl_buff", 0.25}},
                {"longer_tick_multiple", {"nl_longer", 2}}};
            if (auto it = plain.find(member); it != plain.end()) { out = num_text(at(it->second.first, it->second.second)); return true; }
        }
        if (member.size() > 2 && member[1] == '_' && (member[0] == 'x' || member[0] == 'y' || member[0] == 'z') && !m.attrs.count("x_min") &&
            (member.compare(1, std::string::npos, "_range") == 0 || member.compare(1, std::string::npos, "_length") == 0)) {
            if (auto* axis = axis_of(m, member[0] - 'x'); axis && axis->attrs.count("nl_unit")) {  // CoordinateSystem.x_range / x_length
                const double lo = axis->attrs.at("x_min"), hi = axis->attrs.at("x_max"), step = axis->attrs.count("x_step") ? axis->attrs.at("x_step") : 1;
                if (member[2] == 'r') out = vec_text({lo, hi, step});
                else out = num_text(std::abs(axis->attrs.at("nl_unit") * (hi - lo)));
                return true;
            }
        }
        if (is_arrow_tip(m) && m.has_points() && (member == "base" || member == "tip_point" || member == "vector" || member == "tip_angle" || member == "length")) {
            Vec3 base = m.point_from_proportion(0.5), d = m.points[0] - base;  // tips.py:119-200: the properties of an ArrowTip
            if (member == "base") out = vec_text(base);
            else if (member == "tip_point") out = vec_text(m.points[0]);
            else if (member == "vector") out = vec_text(d);
            else if (member == "tip_angle") out = num_text(std::atan2(d.y, d.x));
            else out = num_text(d.norm() * (m.type_name == "StealthTip" ? 1.6 : 1.0));
            return true;
        }
        if (member == "angle_value" && m.attrs.count("angle_value")) { out = num_text(m.attrs.at("angle_value")); return true; }  // Angle.angle_value
        if (member == "pole" && m.attrs.count("pole_x")) { out = vec_text({m.attrs.at("pole_x"), m.attrs.at("pole_y"), 0}); return true; }  // LabeledPolygram.pole
        if (member == "radius" && m.type_name == "LabeledPolygram" && m.attrs.count("radius")) { out = num_text(m.attrs.at("radius")); return true; }
        // RegularPolygram / Star.start_angle, RoundedRectangle.corner_radius, SurroundingRectangle.buff (numbers only)
        if ((member == "x_min" || member == "x_max") && m.attrs.count("nl_unit") && m.attrs.count(member)) { out = num_text(m.attrs.at(member)); return true; }
        if (member == "unit_size" && m.attrs.count("nl_unit")) { out = num_text(m.attrs.at("nl_unit")); return true; }  // NumberLine: as it was made
        if (member == "start_angle" && m.attrs.count("polygram_start_angle")) { out = num_text(m.attrs.at("polygram_start_angle")); return true; }
        if ((member == "corner_radius" || member == "buff") && m.attrs.count("rect_" + member)) { out = num_text(m.attrs.at("rect_" + member)); return true; }
        if (member == "side_length" && m.points.size() >= 8 && (m.type_name == "Square" || m.type_name == "Rectangle")) {  // Square.side_length
            out = num_text((m.points[0] - m.points[4]).norm());
            return true;
        }
        if (member == "aspect_ratio" && (m.type_name == "ScreenRectangle" || m.type_name == "FullScreenRectangle") && m.height() > 0) {  // ScreenRectangle.aspect_ratio
            out = num_text(m.width() / m.height());
            return true;
        }
        if (auto own = m.attrs.find("@" + member); own != m.attrs.end()) { out = num_text(own->second); return true; }  // mob.set(flag=True)
        if (auto n = m.attrs.find("@" + member + ":n"); n != m.attrs.end()) {  // mob.set(velocity=np.array([1, 2, 0]))
            out = "np.array([";
            for (int k = 0; k < (int)n->second; ++k) out += (k ? ", " : "") + num_text(m.attrs.at("@" + member + ":" + std::to_string(k)));
            out += "])";
            return true;
        }
        if (member == "arc_center" && m.attrs.count("@radius")) {  // Arc.arc_center: the constructor's (ORIGIN when it has none)
            auto a = [&](const char* k) { auto it = m.attrs.find(k); return it == m.attrs.end() ? 0.0 : it->second; };
            out = vec_text({a("@arc_center_x"), a("@arc_center_y"), a("@arc_center_z")});
            return true;
        }
        // VMobject attributes: fill_opacity / stroke_opacity / stroke_width are what set_fill / set_stroke stored last,
        // color / fill_color / stroke_color are the properties get_color / get_fill_color / get_stroke_color
        if (member == "fill_opacity") { out = num_text(m.fill_opacity); return true; }
        if (member == "stroke_opacity") { out = num_text(m.stroke_opacity); return true; }
        if (member == "stroke_width") { out = num_text(m.stroke_width); return true; }
        if (member == "z_index") { out = num_text(m.z_index); return true; }
        if (member == "color" || member == "fill_color" || member == "stroke_color") { std::string none; return live_value(m, "get_" + member, &none, out, ctx); }
        if (member == "x_length" || member == "y_length" || member == "z_length") {
            auto axis = axis_of(m, member[0] - 'x');
            if (!axis) return false;
            Vec3 s, e;
            line_ends(*axis, s, e);
            out = num_text((e - s).norm());
            return true;
        }
        return false;
    }
    bool none = args->find_first_not_of(" \t\n") == std::string::npos;
    json j;
    if (none) {
        auto e = edges.find(member);
        if (e != edges.end()) { out = vec_text(m.get_critical_point(e->second)); return true; }
        if (member == "get_start" || member == "get_end" || member == "get_start_and_end") {
            Vec3 s, e;
            if (!solid_ends(m, s, e)) line_ends(m, s, e);  // the tip point of an arrow, the first / last dash of a DashedLine
            out = member == "get_start" ? vec_text(s) : member == "get_end" ? vec_text(e) : "[" + vec_text(s) + ", " + vec_text(e) + "]";
            return true;
        }
        if (member == "get_direction" && m.attrs.count("dir_x")) {  // Cone / Cylinder / Line3D / Arrow3D: the attribute `direction`
            out = vec_text(Vec3(m.attrs.at("dir_x"), m.attrs.at("dir_y"), m.attrs.at("dir_z")));
            return true;
        }
        if ((member == "get_tip" || member == "get_direction") && m.attrs.count("tip_index") && (size_t)m.attrs.at("tip_index") < m.points.size()) {
            Vec3 tip = m.points[(size_t)m.attrs.at("tip_index")];  // Brace.get_tip(); get_direction() = unit vector from the centre to the tip
            out = vec_text(member == "get_tip" ? tip : (tip - m.get_center()).normalized());
            return true;
        }
        if (member == "get_x") { out = num_text(m.get_center().x); return true; }
        if (member == "get_y") { out = num_text(m.get_center().y); return true; }
        if (member == "get_z") { out = num_text(m.get_center().z); return true; }
        if (member == "get_height") { out = num_text(m.height()); return true; }
        if (member == "get_width") { out = num_text(m.width()); return true; }
        if (member == "get_depth") { out = num_text(m.get_critical_point(OUT).z - m.get_critical_point(IN).z); return true; }
        if (member == "get_vertices") {  // the corners of a polygon: the first anchor of every curve
            out = "[";
            for (size_t i = 0; i + 3 < m.points.size(); i += 4) out += (i ? ", " : "") + vec_text(m.points[i]);
            out += "]";
            return true;
        }
        if (member == "get_fill_opacity" || member == "get_stroke_width" || member == "get_stroke_opacity" || member == "stroke_width") {
            // vectorized_mobject.py:583-628: the mobject's own first value (stroke width: max(0, width))
            out = num_text(member == "get_fill_opacity" ? m.fill_opacity : member == "get_stroke_opacity" ? m.stroke_opacity : std::max(0.0, m.stroke_width));
            return true;
        }
        if (member == "get_color" || member == "get_fill_color" || member == "get_stroke_color") {  // the mobject's own colours (not the family's)
            const VMobject* part = &m;
            bool fill = member == "get_fill_color" || (member == "get_color" && part->fill_opacity != 0);  // as Manim's get_color
            out = "\"" + (fill ? part->fill_color : part->stroke_color).to_hex() + "\"";
            return true;
        }
        {  // VMobject point and curve getters (vectorized_mobject.py:1057, 1577, 1741-1797)
            auto list = [](const std::vector<Vec3>& pts) {
                std::string o = "[";
                for (size_t i = 0; i < pts.size(); ++i) o += (i ? ", " : "") + vec_text(pts[i]);
                return o + "]";
            };
            std::vector<Vec3> starts, ends;
            for (size_t i = 0; i + 3 < m.points.size(); i += 4) { starts.push_back(m.points[i]); ends.push_back(m.points[i + 3]); }
            if (member == "get_start_anchors") { out = list(starts); return true; }
            if (member == "get_vertex_groups") {  // Polygram.get_vertex_groups: a group ends where a curve comes back to its first vertex
                std::vector<Vec3> group;
                out = "[";
                for (size_t i = 0; i < starts.size(); ++i) {
                    group.push_back(starts[i]);
                    if (!approx(ends[i], group[0], 1e-6)) continue;
                    out += (out.size() > 1 ? ", " : "") + list(group);
                    group.clear();
                }
                out += "]";
                return true;
            }
            if (member == "get_end_anchors") { out = list(ends); return true; }
            if (member == "get_anchors") {  // start and end anchors, interleaved (a single point is returned as it is)
                if (m.points.size() == 1) { out = list(m.points); return true; }
                std::vector<Vec3> all;
                for (size_t i = 0; i < starts.size(); ++i) { all.push_back(starts[i]); all.push_back(ends[i]); }
                out = list(all);
                return true;
            }
            if (member == "get_all_points") {
                std::vector<Vec3> all;
                for (auto* f : m.family()) all.insert(all.end(), f->points.begin(), f->points.end());
                out = list(all);
                return true;
            }
            if ((member == "get_last_point" || member == "get_first_point") && m.has_points()) { out = vec_text(member == "get_last_point" ? m.points.back() : m.points.front()); return true; }
            if (member == "get_num_curves") { out = num_text((double)m.num_curves()); return true; }
            if (member == "get_num_points") { out = num_text((double)m.points.size()); return true; }
            if (member == "get_location" && m.has_points()) { out = vec_text(m.points[0]); return true; }  // VectorizedPoint.get_location: points[0]
            if (member == "get_arc_length") { out = num_text(m.arc_length()); return true; }
        }
        if (member == "get_first_handle" || member == "get_last_handle") {  // arc.py:274-285: points[1], points[-2] (DashedLine: of the first / last dash)
            const VMobject* part = &m;
            if (!m.has_points() && !m.submobjects.empty()) part = member == "get_first_handle" ? m.submobjects.front().get() : m.submobjects.back().get();
            if (part->points.size() >= 2) { out = vec_text(member == "get_first_handle" ? part->points[1] : part->points[part->points.size() - 2]); return true; }
        }
        if (member == "get_center_of_mass") { out = vec_text(m.center_of_mass()); return true; }
        if (member == "get_midpoint") { out = vec_text(m.point_from_proportion(0.5)); return true; }
        if (member == "get_length") { Vec3 s, e; line_ends(m, s, e); out = num_text((e - s).norm()); return true; }
        if (member == "get_zenith" || member == "get_nadir") { out = vec_text(m.get_critical_point(member == "get_zenith" ? OUT : IN)); return true; }
        if (member == "get_arc_center") { Vec3 c; arc_center_of(m, c); out = vec_text(c); return true; }  // Arc.get_arc_center
        if (member == "stop_angle" && m.points.size() >= 4) {  // Arc.stop_angle: angle_of_vector(points[-1] - get_arc_center()) % TAU
            Vec3 c, d;
            arc_center_of(m, c);
            d = m.points.back() - c;
            double a = std::fmod(std::atan2(d.y, d.x), TAU);
            out = num_text(a < 0 ? a + TAU : a);
            return true;
        }
        if ((member == "get_first_handle" || member == "get_last_handle")) {  // arc.py:273-286; DashedLine: of its first / last dash
            const VMobject* of = m.has_points() ? &m : m.type_name == "DashedLine" && !m.submobjects.empty() ?
                                 (member == "get_first_handle" ? m.submobjects.front() : m.submobjects.back()).get() : nullptr;
            if (of && of->points.size() >= 2) { out = vec_text(member == "get_first_handle" ? of->points[1] : of->points[of->points.size() - 2]); return true; }
        }
        if (member == "has_tip" || member == "has_start_tip") { out = current_tip(m, member == "has_start_tip") ? "True" : "False"; return true; }
        if (member == "get_default_tip_length" && (m.attrs.count("tip_length") || m.attrs.count("ln_arc"))) {
            double tl = m.attrs.count("tip_length") ? m.attrs.at("tip_length") : 0.35;  // Arrow: limited by the length (line.py:669)
            if (m.attrs.count("max_tip_ratio")) { Vec3 s, e; line_ends(m, s, e); tl = std::min(tl, m.attrs.at("max_tip_ratio") * (e - s).norm()); }
            out = num_text(tl);
            return true;
        }
        if ((member == "get_vector" || member == "get_unit_vector" || member == "get_angle" || member == "get_slope") && !(m.attrs.count("x_min") && member == "get_unit_vector") &&
            (m.has_points() || m.type_name == "DashedLine")) {  // Line.get_vector / get_unit_vector / get_angle / get_slope (get_end() - get_start(), the tips included)
            Vec3 s, e;
            line_ends(m, s, e);
            Vec3 d = e - s;
            if (member == "get_vector") out = vec_text(d);
            else if (member == "get_unit_vector") out = vec_text(d.norm() == 0 ? d : d.normalized());
            else if (member == "get_angle") out = num_text(std::atan2(d.y, d.x));
            else out = num_text(std::tan(std::atan2(d.y, d.x)));
            return true;
        }
        if (member == "get_value" && m.attrs.count("angle_value")) { out = num_text(m.attrs.at("angle_value")); return true; }  // Angle.get_value()
        {
            // NumberLine.get_unit_size(): the length over the range; get_unit_vector(): the direction times that
            auto unit_size = [](const VMobject& line) {
                Vec3 s, e;
                line_ends(line, s, e);
                double span = line.attrs.count("x_max") ? line.attrs.at("x_max") - line.attrs.at("x_min") : 1;
                return span == 0 ? 0.0 : (e - s).norm() / span;
            };
            const VMobject* line = m.attrs.count("x_min") ? &m : nullptr;
            if (member == "get_unit_size" && line) { out = num_text(unit_size(*line)); return true; }
            if (member == "get_unit_vector" && line) {
                Vec3 s, e;
                line_ends(*line, s, e);
                // super().get_unit_vector() * self.unit_size: the attribute, as set when the line was made (a later scale() does not change it)
                double stored = line->attrs.count("nl_unit") ? line->attrs.at("nl_unit") * (line->attrs.count("nl_unit_negative") ? -1 : 1) : unit_size(*line);
                out = vec_text((e - s).normalized() * stored);
                return true;
            }
            if (member == "get_tick_range" && line) {
                NumberLineOptions o = number_line_options(*line);
                AxisNumbers a;
                a.x_min = o.x_min; a.x_max = o.x_max; a.step = o.x_step; a.exclude_origin_tick = o.exclude_origin_tick;
                a.include_tip = line->attrs.count("nl_include_tip") != 0;
                out = "[";
                for (double x : tick_range(a)) out += (out.size() > 1 ? ", " : "") + num_text(axis_function(*line, x));
                out += "]";
                return true;
            }
            int unit_dim = member == "get_x_unit_size" ? 0 : member == "get_y_unit_size" ? 1 : member == "get_z_unit_size" ? 2 : -1;
            if (unit_dim >= 0 && !line && axis_of(m, unit_dim)) { out = num_text(unit_size(*axis_of(m, unit_dim))); return true; }
        }
        if (member == "get_origin" && axis_of(m, 0)) { out = vec_text(coords_to_point(m, 0, 0, 0)); return true; }
        if (member == "get_x" || member == "get_y" || member == "get_z") {
            Vec3 c = m.get_center();
            out = num_text(member == "get_x" ? c.x : member == "get_y" ? c.y : c.z);
            return true;
        }
        if (member == "get_width") { out = num_text(m.width()); return true; }
        if (member == "get_height") { out = num_text(m.height()); return true; }
        if (member == "get_value") {
            auto n = m.attrs.find("number");
            if (n != m.attrs.end()) out = num_text(m.type_name == "Integer" ? std::nearbyint(n->second) : n->second);  // int(np.round(..))
            else if (!m.points.empty() && m.type_name == "ComplexValueTracker") out = "complex(" + num_text(m.points[0].x) + ", " + num_text(m.points[0].y) + ")";
            else if (!m.points.empty()) out = num_text(m.points[0].x);
            else return false;
            return true;
        }
        return false;
    }
    if (member == "func" && (m.type_name == "ArrowVectorField" || m.type_name == "StreamLines") && !m.tex_string.empty()) {  // VectorField.func(point)
        if (!python_value(*args, true, j)) return false;
        out = vec_text(Lambda(m.tex_string).map(Vec3(j[0].get<double>(), j[1].get<double>(), j[2].get<double>())));
        return true;
    }
    if (member == "get_boundary_point") {  // the anchor of the family farthest in that direction
        if (!python_value(*args, true, j)) return false;
        out = vec_text(boundary_point(m, Vec3(j[0].get<double>(), j[1].get<double>(), j[2].get<double>())));
        return true;
    }
    if (member == "get_coord" || member == "length_over_dim") {  // get_coord(dim, direction=ORIGIN), length_over_dim(dim)
        auto a = top_level_split(*args);
        json d;
        if (a.empty() || a.size() > 2 || !python_value(a[0], false, d)) return false;
        int dim = (int)std::lround(d.get<double>());
        if (dim < 0 || dim > 2) return false;
        if (member == "length_over_dim") { out = num_text(length_over_dim(m, dim)); return true; }
        Vec3 dir = ORIGIN;
        if (a.size() == 2) {
            std::string t = trimmed(a[1]);
            if (t.rfind("direction", 0) == 0 && t.find('=') != std::string::npos) t = t.substr(t.find('=') + 1);
            if (!python_value(t, true, j)) return false;
            dir = Vec3(j[0].get<double>(), j[1].get<double>(), j[2].get<double>());
        }
        out = num_text(coord(m.get_critical_point(dir), dim));
        return true;
    }
    if (member == "is_off_screen" && none) {  // mobject.py:1873: wholly outside the frame
        const double fx = frame_x_radius(), fy = frame_y_radius();
        bool off = m.get_critical_point(RIGHT).x < -fx || m.get_critical_point(LEFT).x > fx || m.get_critical_point(UP).y < -fy || m.get_critical_point(DOWN).y > fy;
        out = off ? "True" : "False";
        return true;
    }
    if (member == "get_x" || member == "get_y" || member == "get_z") {  // get_coord(dim, direction): the critical point's coordinate
        if (!python_value(*args, true, j)) return false;
        Vec3 c = m.get_critical_point(Vec3(j[0].get<double>(), j[1].get<double>(), j[2].get<double>()));
        out = num_text(member == "get_x" ? c.x : member == "get_y" ? c.y : c.z);
        return true;
    }
    if (member == "get_projection" && (m.has_points() || m.type_name == "DashedLine")) {  // Line.get_projection(point)
        if (!python_value(*args, true, j)) return false;
        Vec3 s, e;
        line_ends(m, s, e);
        Vec3 pt(j[0].get<double>(), j[1].get<double>(), j[2].get<double>()), u = (e - s).norm() == 0 ? e - s : (e - s).normalized();
        out = vec_text(s + u * (pt - s).dot(u));
        return true;
    }
    if (member == "get_point_from_function" && m.curve && m.attrs.count("t_min")) {  // ParametricFunction.get_point_from_function(t) = function(t)
        if (!python_value(*args, false, j)) return false;
        try { out = vec_text((*m.curve)(j.get<double>())); } catch (std::exception&) { return false; }
        return true;
    }
    if (member == "point_at_angle" && m.has_points()) {  // Circle.point_at_angle: the proportion angle / TAU, taken modulo 1
        if (!python_value(*args, false, j)) return false;
        double pr = j.get<double>() / TAU;
        out = vec_text(m.point_from_proportion(pr - std::floor(pr)));
        return true;
    }
    if (member == "get_value" && m.attrs.count("angle_value")) {  // Angle.get_value(degrees=False)
        std::string t = trimmed(*args);
        if (t.rfind("degrees", 0) == 0) { size_t eq = t.find('='); t = eq == std::string::npos ? t : trimmed(t.substr(eq + 1)); }
        double v = m.attrs.at("angle_value");
        out = num_text(t == "True" || t == "1" ? v / DEGREES : v);
        return true;
    }
    if (member == "get_corner" || member == "get_edge_center" || member == "get_critical_point") {
        if (!python_value(*args, true, j)) return false;
        out = vec_text(m.get_critical_point(Vec3(j[0].get<double>(), j[1].get<double>(), j[2].get<double>())));
        return true;
    }
    if (member == "get_nth_curve_points") {
        if (!python_value(*args, false, j)) return false;
        long long n = (long long)j.get<double>(), c = (long long)m.num_curves();
        if (n < 0) n += c;
        if (n < 0 || n >= c) return false;
        std::string o = "[";
        for (int k = 0; k < 4; ++k) o += (k ? ", " : "") + vec_text(m.points[(size_t)n * 4 + k]);
        out = o + "]";
        return true;
    }
    if (member == "proportion_from_point") {
        if (!python_value(*args, true, j)) return false;
        try { out = num_text(m.proportion_from_point(Vec3(j[0].get<double>(), j[1].get<double>(), j[2].get<double>()))); } catch (std::exception&) { return false; }
        return true;
    }
    if (member == "point_from_proportion") {
        if (!python_value(*args, false, j)) return false;
        // Manim raises for alpha outside [0, 1] and for a mobject without points (a group, a Text)
        double alpha = j.get<double>();
        if (alpha < 0 || alpha > 1) return false;
        if (m.type_name != "CurvesAsSubmobjects" && !m.has_points()) return false;
        try { out = vec_text(m.point_from_proportion(alpha)); } catch (std::exception&) { return false; }
        return true;
    }
    // graph.function(t) / get_point_from_function(t): the point of the curve; graph.underlying_function(x): the value
    if ((member == "function" || member == "get_point_from_function") && m.curve) {
        if (!python_value(*args, false, j)) return false;
        out = vec_text((*m.curve)(j.get<double>()));
        return true;
    }
    if (member == "underlying_function" && m.underlying_function) {
        if (!python_value(*args, false, j)) return false;
        out = num_text((*m.underlying_function)(j.get<double>()));
        return true;
    }
    // coordinate systems
    static const std::set<std::string> coords = {"c2p", "coords_to_point", "n2p", "number_to_point", "p2n", "point_to_number", "i2gp",
                                                 "input_to_graph_point", "pr2pt", "polar_to_point", "p2c", "point_to_coords", "i2gc",
                                                 "input_to_graph_coords", "angle_of_tangent", "slope_of_tangent", "pt2pr", "point_to_polar"};
    if (coords.count(member) && axis_of(m, 0)) {
        auto parts = top_level_split(*args);
        for (size_t i = 0; i < parts.size(); ++i) {  // c2p(*ax.i2gc(x, g)): an unpacked list (its value is there already) is its items
            std::string t = trimmed(parts[i]);
            if (t.size() < 3 || t[0] != '*') continue;
            t = trimmed(t.substr(1));
            if (t.size() < 2 || !((t.front() == '[' && t.back() == ']') || (t.front() == '(' && t.back() == ')'))) continue;
            auto items = top_level_split(t.substr(1, t.size() - 2));
            parts.erase(parts.begin() + (long)i);
            parts.insert(parts.begin() + (long)i, items.begin(), items.end());
            i += items.size();
            --i;
        }
        if (member.find("graph") != std::string::npos || member.find("i2g") == 0 || member.find("tangent") != std::string::npos) {
            // x=, graph=, dx= by name, in any order: put them where they are read
            std::vector<std::string> placed(3);
            size_t next = 0, top = 0;
            bool named = false;
            for (auto& part : parts) {
                std::string t = trimmed(part);
                size_t slot = t.rfind("x=", 0) == 0 ? 0 : t.rfind("graph=", 0) == 0 ? 1 : t.rfind("dx=", 0) == 0 ? 2 : 3;
                named |= slot < 3;
                if (slot == 3) { slot = next++; if (slot > 2) { named = false; break; } }
                placed[slot] = t;
                top = std::max(top, slot + 1);
            }
            if (named) { placed.resize(top); parts = placed; }
        }
        std::vector<double> n;
        auto numbers = [&](size_t count) {
            for (size_t i = 0; i < count && i < parts.size(); ++i) {
                if (!python_value(parts[i], false, j)) return false;
                n.push_back(j.get<double>());
            }
            return !n.empty();
        };
        // c2p with lists (Manim's coords_to_point): one list of points [[x1, y1], [x2, y2], ...] gives the list of their
        // points; lists of coordinates ([x1, x2, ...], [y1, y2, ...]) give points.T, the rows of all x, all y and all z.
        auto rows_of_numbers = [&](const std::string& text, std::vector<std::vector<double>>& rows) {
            std::string t = trimmed(text);
            if (t.size() < 2 || !((t.front() == '[' && t.back() == ']') || (t.front() == '(' && t.back() == ')'))) return false;
            for (auto& item : top_level_split(t.substr(1, t.size() - 2))) {
                std::string it = trimmed(item);
                if (it.empty()) continue;
                std::vector<double> row;
                if (it.front() == '[' || it.front() == '(') {
                    if (it.back() != (it.front() == '[' ? ']' : ')')) return false;
                    for (auto& cell : top_level_split(it.substr(1, it.size() - 2))) {
                        if (trimmed(cell).empty()) continue;
                        if (!python_value(cell, false, j)) return false;
                        row.push_back(j.get<double>());
                    }
                } else {
                    if (!python_value(it, false, j)) return false;
                    row.push_back(j.get<double>());
                }
                rows.push_back(row);
            }
            return !rows.empty();
        };
        if ((member == "c2p" || member == "coords_to_point") && !parts.empty() && m.type_name != "ComplexPlane" &&
            (trimmed(parts[0]).rfind("[", 0) == 0 || trimmed(parts[0]).rfind("(", 0) == 0) && !python_value(parts[0], false, j)) {
            std::vector<std::vector<double>> rows;
            bool nested = false;
            if (parts.size() == 1) {
                std::string inner = trimmed(parts[0]);
                inner = trimmed(inner.substr(1, inner.size() - 2));
                nested = !inner.empty() && (inner[0] == '[' || inner[0] == '(');
            }
            auto at = [](const std::vector<double>& r, size_t i) { return i < r.size() ? r[i] : std::nan(""); };
            if (nested) {
                if (!rows_of_numbers(parts[0], rows)) return false;
                for (auto& r : rows) if (r.empty() || r.size() != rows[0].size()) return false;
                if (rows.size() == 1) { out = vec_text(coords_to_point(m, at(rows[0], 0), at(rows[0], 1), at(rows[0], 2))); return true; }
                out = "[";
                for (size_t i = 0; i < rows.size(); ++i) out += (i ? ", " : "") + vec_text(coords_to_point(m, at(rows[i], 0), at(rows[i], 1), at(rows[i], 2)));
                out += "]";
                return true;
            }
            if (parts.size() >= 2) {
                for (auto& p : parts) {
                    std::vector<std::vector<double>> one;
                    if (!rows_of_numbers("[" + p + "]", one) || one.size() != 1) return false;
                    rows.push_back(one[0]);
                }
                for (auto& r : rows) if (r.empty() || r.size() != rows[0].size()) return false;
                std::vector<Vec3> pts;
                for (size_t i = 0; i < rows[0].size(); ++i) pts.push_back(coords_to_point(m, rows[0][i], rows[1][i], rows.size() > 2 ? rows[2][i] : std::nan("")));
                out = "[";
                for (int c = 0; c < 3; ++c) {
                    out += c ? ", [" : "[";
                    for (size_t i = 0; i < pts.size(); ++i) out += (i ? ", " : "") + num_text(c == 0 ? pts[i].x : c == 1 ? pts[i].y : pts[i].z);
                    out += "]";
                }
                out += "]";
                return true;
            }
        }
        if (member == "c2p" || member == "coords_to_point") {
            if (!numbers(3)) return false;
            out = vec_text(coords_to_point(m, n[0], n.size() > 1 ? n[1] : std::nan(""), n.size() > 2 ? n[2] : std::nan("")));
        } else if ((member == "n2p" || member == "number_to_point") && m.type_name == "ComplexPlane") {
            if (parts.size() != 1) return false;
            ExprValue z;
            try { z = Lambda("lambda t: " + parts[0]).call({ExprValue()}); } catch (...) { return false; }  // 2 + 1j, complex(1, 3), 3
            out = vec_text(coords_to_point(m, z.v.x, z.is_complex ? z.v.y : 0));
        } else if (member == "n2p" || member == "number_to_point") {
            if (!numbers(1)) return false;
            out = vec_text(number_to_point(*axis_of(m, 0), n[0]));
        } else if ((member == "p2n" || member == "point_to_number") && m.type_name == "ComplexPlane") {
            if (parts.size() != 1 || !python_value(parts[0], true, j)) return false;
            Vec3 c = point_to_coords(m, Vec3(j[0].get<double>(), j[1].get<double>(), j[2].get<double>()));
            out = "complex(" + num_text(c.x) + ", " + num_text(c.y) + ")";
        } else if (member == "p2n" || member == "point_to_number") {
            if (parts.size() != 1 || !python_value(parts[0], true, j)) return false;
            out = num_text(point_to_number(*axis_of(m, 0), Vec3(j[0].get<double>(), j[1].get<double>(), j[2].get<double>())));
        } else if (member == "p2c" || member == "point_to_coords") {
            if (parts.size() != 1 || !python_value(parts[0], true, j)) return false;
            Vec3 c = point_to_coords(m, Vec3(j[0].get<double>(), j[1].get<double>(), j[2].get<double>()));
            out = "[" + num_text(c.x) + ", " + num_text(c.y) + (axis_of(m, 2) ? ", " + num_text(c.z) : "") + "]";
        } else if (member == "pt2pr" || member == "point_to_polar") {  // (sqrt(x**2 + y**2), arctan2(y, x)) of p2c(point)
            if (parts.size() != 1 || !python_value(parts[0], true, j)) return false;
            Vec3 c = point_to_coords(m, Vec3(j[0].get<double>(), j[1].get<double>(), j[2].get<double>()));
            out = "[" + num_text(std::sqrt(c.x * c.x + c.y * c.y)) + ", " + num_text(std::atan2(c.y, c.x)) + "]";
        } else if (member == "pr2pt" || member == "polar_to_point") {
            if (!numbers(2) || n.size() < 2) return false;
            out = vec_text(coords_to_point(m, n[0] * std::cos(n[1]), n[0] * std::sin(n[1])));
        } else if (member == "i2gc" || member == "input_to_graph_coords" || member == "angle_of_tangent" || member == "slope_of_tangent") {
            // i2gc(x, graph) = (x, graph.underlying_function(x)); the tangent from the points at x and x + dx (dx = 1e-8)
            if (parts.size() < 2 || parts.size() > 3 || !ctx || !ctx->lookup) return false;
            auto bare = [](std::string t, const char* kw) {
                t.erase(0, t.find_first_not_of(" \t\n"));
                t.erase(t.find_last_not_of(" \t\n") + 1);
                size_t k = std::strlen(kw);
                if (t.compare(0, k, kw) == 0 && t.size() > k && t[k] == '=') t.erase(0, k + 1);
                return t;
            };
            if (!python_value(bare(parts[0], "x"), false, j)) return false;
            double x = j.get<double>(), dx = 1e-8;
            if (parts.size() == 3) {
                if (member == "i2gc" || member == "input_to_graph_coords" || !python_value(bare(parts[2], "dx"), false, j)) return false;
                dx = j.get<double>();
            }
            auto graph = ctx->lookup(bare(parts[1], "graph"));
            if (!graph || !graph->underlying_function) return false;
            if (member == "angle_of_tangent") out = num_text(angle_of_tangent(*graph, x, dx));
            else if (member == "slope_of_tangent") out = num_text(std::tan(angle_of_tangent(*graph, x, dx)));
            else out = "[" + num_text(x) + ", " + num_text((*graph->underlying_function)(x)) + "]";
        } else {
            if (parts.size() != 2 || !ctx || !ctx->lookup) return false;
            if (trimmed(parts[0]).rfind("x=", 0) == 0) parts[0] = trimmed(parts[0]).substr(2);
            if (!numbers(1)) return false;
            std::string id = parts[1];
            id.erase(0, id.find_first_not_of(" "));
            id.erase(id.find_last_not_of(" ") + 1);
            if (id.rfind("graph=", 0) == 0) id.erase(0, 6);
            auto graph = ctx->lookup(id);
            if (!graph) return false;
            out = vec_text(input_to_graph_point(m, n[0], *graph));
        }
        return true;
    }
    return false;
}

// Replaces the values read from the scene in a piece of Python by their current value.
// What the expression evaluator has no lists for, once the values are put in: len([a, b, c]) is the number of items.
static std::string reduce_lists(std::string s) {
    const size_t npos = std::string::npos;
    if (s.find("len(") == npos && s.find("sum([") == npos && s.find("max([") == npos && s.find("min([") == npos) return s;
    auto close_of = [&](size_t open) {
        int depth = 0;
        for (size_t k = open; k < s.size(); ++k) {
            if (s[k] == '(' || s[k] == '[') ++depth;
            else if ((s[k] == ')' || s[k] == ']') && --depth == 0) return k;
        }
        return npos;
    };
    for (size_t at = 0; (at = s.find("len(", at)) != npos;) {
        size_t close = close_of(at + 3), a = s.find_first_not_of(' ', at + 4);
        if ((at > 0 && (ident_char(s[at - 1]) || s[at - 1] == '.')) || close == npos || a == npos || a >= close) { at += 4; continue; }
        size_t b = s.find_last_not_of(' ', close - 1);
        if (s.compare(a, 9, "np.array(") == 0 && close_of(a + 8) == b) { a = s.find_first_not_of(' ', a + 9); b = s.find_last_not_of(' ', b - 1); }
        if (a == npos || b == npos || s[a] != '[' || close_of(a) != b) { at += 4; continue; }
        s = s.substr(0, at) + std::to_string(top_level_split(s.substr(a + 1, b - a - 1)).size()) + s.substr(close + 1);
    }
    for (const char* f : {"sum([", "max([", "min(["})  // sum([a, b]) is (a + b), max([a, b]) is max(a, b)
        for (size_t at = 0; (at = s.find(f, at)) != npos;) {
            const size_t open = at + 4, end = close_of(open), close = end == npos ? npos : s.find_first_not_of(' ', end + 1);
            if ((at > 0 && (ident_char(s[at - 1]) || s[at - 1] == '.')) || close == npos || s[close] != ')') { at += 5; continue; }
            auto items = top_level_split(s.substr(open + 1, end - open - 1));
            if (items.empty() || (items.size() < 2 && f[0] != 's')) { at += 5; continue; }
            std::string all;
            for (auto& x : items) if (x.find_first_not_of(' ') != npos) all += (all.empty() ? "" : f[0] == 's' ? " + " : ", ") + (f[0] == 's' ? "(" + x + ")" : x);
            if (all.empty()) all = "0";
            s = s.substr(0, at) + (f[0] == 's' ? "" : std::string(f, 3)) + "(" + all + ")" + s.substr(close + 1);
        }
    return s;
}

bool is_live_member(const std::string& member) {
    VMobject probe;
    probe.points = {ORIGIN, RIGHT / 3, RIGHT * 2 / 3, RIGHT};
    std::string out, none;
    try { return live_value(probe, member, &none, out) || live_value(probe, member, nullptr, out); } catch (std::exception&) { return false; }
}
static std::string live_values_text(const std::string& text, BuildCtx& ctx, const VMobject* self, const std::string& self_name);
static std::string live_values(const std::string& text, BuildCtx& ctx, const VMobject* self, const std::string& self_name) {
    if (text.find(" for ") == std::string::npos && text.find("*([") == std::string::npos) return reduce_lists(live_values_text(text, ctx, self, self_name));
    auto live = [&](const std::string& t) { return live_values(t, ctx, self, self_name); };
    return reduce_lists(live_values_text(unroll_comprehensions(text, live), ctx, self, self_name));
}
static std::string live_values_text(const std::string& text, BuildCtx& ctx, const VMobject* self, const std::string& self_name) {
    std::string out;
    for (size_t i = 0; i < text.size();) {
        char ch = text[i];
        if (ch == '"' || ch == '\'') {
            size_t end = text.find(ch, i + 1);
            end = end == std::string::npos ? text.size() : end + 1;
            bool f = i > 0 && (text[i - 1] == 'f' || text[i - 1] == 'F') && (i < 2 || !ident_char(text[i - 2]));
            if (!f) out += text.substr(i, end - i);
            else  // f"{tracker.get_value():.2f}": what is inside the braces
                for (size_t k = i; k < end; ++k) {
                    size_t close = text[k] == '{' && k + 1 < end && text[k + 1] != '{' ? text.find('}', k) : std::string::npos;
                    if (close == std::string::npos || close >= end) {
                        out += text[k];
                        if (text[k] == '{' && k + 1 < end && text[k + 1] == '{') out += text[++k];
                        continue;
                    }
                    out += "{" + live_values(text.substr(k + 1, close - k - 1), ctx, self, self_name) + "}";
                    k = close;
                }
            i = end;
            continue;
        }
        if (!ident_char(ch) || std::isdigit((unsigned char)ch) || (i > 0 && (ident_char(text[i - 1]) || text[i - 1] == '.'))) { out += text[i++]; continue; }
        size_t e = i;
        while (e < text.size() && ident_char(text[e])) ++e;
        std::string id = text.substr(i, e - i);
        // the ']' of an index that names a part: a number or a slice, or the key of a Graph / VDict (g["a"], g[(1, 2)]); npos otherwise
        auto index_end = [&](size_t lb, const std::string& owner) -> size_t {
            size_t rb = text.find(']', lb);
            if (rb != std::string::npos && rb > lb + 1 && text.find_first_not_of("0123456789-:", lb + 1) == rb) return rb;
            size_t k = text.find_first_not_of(' ', lb + 1);
            if (k == std::string::npos || (text[k] != '"' && text[k] != '\'' && text[k] != '(')) return std::string::npos;
            int depth = 0;
            for (rb = lb; rb < text.size(); ++rb) {
                char c2 = text[rb];
                if (c2 == '"' || c2 == '\'') { rb = text.find(c2, rb + 1); if (rb == std::string::npos) return rb; continue; }
                if (c2 == '[' || c2 == '(') ++depth;
                else if ((c2 == ']' || c2 == ')') && --depth == 0) break;
            }
            if (rb >= text.size() || text[rb] != ']') return std::string::npos;
            try { if (!ctx.lookup(owner + text.substr(lb, rb - lb + 1))) return std::string::npos; }
            catch (std::exception&) { return std::string::npos; }
            return rb;
        };
        while (e < text.size() && text[e] == '[' && ctx.lookup) {  // text[1].get_center(), s[1:].get_center(), g[0][2].width: a part of an object
            size_t rb = index_end(e, id);
            if (rb != std::string::npos && rb + 1 < text.size() && (text[rb + 1] == '.' || text[rb + 1] == '[') && rb > e + 1 &&
                ctx.lookup(id + text.substr(e, rb - e + 1))) {
                id += text.substr(e, rb - e + 1);
                e = rb + 1;
            } else break;
        }
        if (e < text.size() && text[e] == '[' && ctx.lookup && id != "np" && (ctx.lookup(id) || (!self_name.empty() && id == self_name))) {  // dots[state.i], dots[int(t.get_value())]
            int depth = 0;
            size_t close = e;
            for (; close < text.size(); ++close) if (text[close] == '[' || text[close] == '(') ++depth; else if ((text[close] == ']' || text[close] == ')') && --depth == 0) break;
            const std::string index = close < text.size() ? text.substr(e + 1, close - e - 1) : "";
            double k = 0;
            if (index.find_first_not_of("0123456789-: ") != std::string::npos && number_value(live_values(index, ctx, self, self_name), k) && k == std::floor(k)) {
                out += live_values(id + "[" + std::to_string((long long)k) + "]" + text.substr(close + 1), ctx, self, self_name);
                return out;
            }
        }
        while (e < text.size() && text[e] == '.' && ctx.lookup && id != "np" && id != "math") {  // m.get_entries()[0].get_corner(UL), eq.get_part_by_tex("x").get_top()
            static const std::set<std::string> accessors = {"get_rows", "get_columns", "get_entries", "get_entries_without_labels", "get_brackets", "get_mob_matrix",
                                                            "get_horizontal_lines", "get_vertical_lines", "get_row_labels", "get_col_labels", "get_labels",
                                                            "get_part_by_tex", "submobjects"};
            size_t n = e + 1;
            while (n < text.size() && ident_char(text[n])) ++n;
            const std::string name = text.substr(e + 1, n - e - 1);
            if (!accessors.count(name) || n >= text.size()) break;
            for (int depth = 0; n < text.size() && (depth > 0 || text[n] == '(' || text[n] == '[');) {  // its brackets and the indices after them
                if (text[n] == '"' || text[n] == '\'') { size_t q = text.find(text[n], n + 1); n = q == std::string::npos ? text.size() : q + 1; continue; }
                if (text[n] == '(' || text[n] == '[') ++depth; else if (text[n] == ')' || text[n] == ']') --depth;
                ++n;
            }
            MobPtr part;
            if (n < text.size() && text[n] == '.') try { part = ctx.lookup(id + text.substr(e, n - e)); } catch (std::exception&) {}
            if (!part) break;
            id += text.substr(e, n - e);
            e = n;
        }
        if (id == "len" && e < text.size() && text[e] == '(' && ctx.lookup) {  // len(m[0]), len(table.get_rows()): the parts of an object (Mobject.__len__)
            int depth = 0;
            size_t close = e;
            for (; close < text.size(); ++close) {
                if (text[close] == '(' || text[close] == '[') ++depth;
                else if ((text[close] == ')' || text[close] == ']') && --depth == 0) break;
            }
            std::string ref = close < text.size() ? text.substr(e + 1, close - e - 1) : std::string();
            size_t a = ref.find_first_not_of(" \t\n"), b = ref.find_last_not_of(" \t\n");
            ref = a == std::string::npos ? std::string() : ref.substr(a, b - a + 1);
            const bool points = ref.size() > 7 && ref.compare(ref.size() - 7, 7, ".points") == 0;  // len(eq[0][0].points)
            if (points) ref.resize(ref.size() - 7);
            MobPtr o;
            if (!ref.empty() && ident_char(ref[0]) && !std::isdigit((unsigned char)ref[0]) && (self_name.empty() || ctx.self_parts || ref.compare(0, self_name.size(), self_name) != 0)) {
                try { o = ctx.lookup(ref); } catch (std::exception&) {}
            }
            if (o) { out += std::to_string(points ? o->points.size() : o->submobjects.size() + (o->has_points() ? 1 : 0)); i = close + 1; continue; }
        }
        if ((id == "hasattr" || id == "getattr") && e < text.size() && text[e] == '(') {  // attributes set by mob.set(name=...)
            int depth = 0;
            size_t close = e;
            for (; close < text.size(); ++close) {
                if (text[close] == '(' || text[close] == '[') ++depth;
                else if ((text[close] == ')' || text[close] == ']') && --depth == 0) break;
            }
            auto parts = close < text.size() ? top_level_split(text.substr(e + 1, close - e - 1)) : std::vector<std::string>();
            if (parts.size() >= 2) {
                auto strip = [](std::string t) {
                    size_t a = t.find_first_not_of(" \t\n\"'"), b = t.find_last_not_of(" \t\n\"'");
                    return a == std::string::npos ? std::string() : t.substr(a, b - a + 1);
                };
                std::string owner = strip(parts[0]), name = strip(parts[1]), value;
                MobPtr o = !self_name.empty() && owner == self_name ? nullptr : ctx.lookup ? ctx.lookup(owner) : nullptr;
                const VMobject* m = !self_name.empty() && owner == self_name ? self : o.get();
                bool has = m && live_value(*m, name, nullptr, value);
                if (m && (id == "hasattr" || has || parts.size() > 2)) {
                    out += id == "hasattr" ? (has ? "True" : "False") : has ? value : "(" + live_values(parts[2], ctx, self, self_name) + ")";
                    i = close + 1;
                    continue;
                }
            }
        }
        size_t me = e + 1;
        while (e < text.size() && text[e] == '.' && me < text.size() && ident_char(text[me])) ++me;
        if (e >= text.size() || text[e] != '.' || me == e + 1) { out += id; i = e; continue; }
        std::string member = text.substr(e + 1, me - e - 1);
        // ax.x_axis.n2p(0), sq.target.get_center(): a part of an object that is named with a dot
        for (;;) {
            // (line.get_tip().get_center(): the tip itself is a part too, named with its call)
            const std::string call = (member == "get_tip" || member == "get_tips") && text.compare(me, 3, "().") == 0 ? "()" : "";
            me += call.size();
            size_t ix = me;  // chart.bars[0].get_top(), g.vertices[1].get_center(): the part named with a dot may be indexed
            while (ix < text.size() && text[ix] == '[' && ctx.lookup) {
                size_t rb = index_end(ix, id + "." + member + call + text.substr(me, ix - me));
                if (rb == std::string::npos) break;
                ix = rb + 1;
            }
            const std::string index = text.substr(me, ix - me);
            if (!(ix < text.size() && text[ix] == '.' && ctx.lookup && (self_name.empty() || id != self_name || ctx.self_parts) && ctx.lookup(id + "." + member + call + index))) { me -= call.size(); break; }
            size_t m2 = ix + 1;
            while (m2 < text.size() && ident_char(text[m2])) ++m2;
            if (m2 == ix + 1) { me -= call.size(); break; }
            id += "." + member + call + index;
            me = ix;
            e = me;
            me = m2;
            member = text.substr(e + 1, me - e - 1);
        }
        MobPtr other = !self_name.empty() && id == self_name ? nullptr : ctx.lookup ? ctx.lookup(id) : nullptr;
        const VMobject* m = !self_name.empty() && id == self_name ? self : other.get();
        std::string value;
        auto pick_items = [&]() {
            for (;;) {
                size_t rb = i < text.size() && text[i] == '[' && value.size() > 1 && value[0] == '[' ? text.find(']', i) : std::string::npos;
                std::string index = rb == std::string::npos ? "" : text.substr(i + 1, rb - i - 1);
                if (index.empty() || index.find_first_not_of("0123456789- ") != std::string::npos) break;
                auto items = top_level_split(value.substr(1, value.size() - 2));
                long long k = std::atoll(index.c_str());
                if (k < 0) k += (long long)items.size();
                if (k < 0 || k >= (long long)items.size()) break;
                value = items[(size_t)k].substr(items[(size_t)k].find_first_not_of(' '));
                i = rb + 1;
            }
        };
        if (m && member == "copy" && text.compare(me, 3, "().") == 0) {  // line.copy().rotate(PI / 2).get_unit_vector(): a copy that is only read
            MobPtr made = m->copy();
            size_t at = me + 2;
            for (;;) {  // the methods that change the copy, up to the one that reads it
                size_t n = at + 1, close = n;
                while (n < text.size() && ident_char(text[n])) ++n;
                if (at >= text.size() || text[at] != '.' || n >= text.size() || text[n] != '(' || !Registry::get().method(text.substr(at + 1, n - at - 1))) break;
                int depth = 0;
                for (close = n; close < text.size(); ++close) {
                    if (text[close] == '(' || text[close] == '[') ++depth;
                    else if ((text[close] == ')' || text[close] == ']') && --depth == 0) break;
                }
                if (close + 1 >= text.size() || text[close + 1] != '.') break;
                apply_method_chain(*made, text.substr(at + 1, close - at), ctx, self_name, self);
                at = close + 1;
            }
            size_t last = at + 1;
            while (last < text.size() && ident_char(text[last])) ++last;
            BuildCtx c = ctx;
            c.lookup = [outer = ctx.lookup, made](const std::string& ref) -> MobPtr {
                const std::string name = "copy__";
                if (ref.compare(0, name.size(), name) != 0 || (ref.size() > name.size() && ident_char(ref[name.size()]))) return outer ? outer(ref) : nullptr;
                return ref == name ? made : object_part([&](const std::string&) { return made; }, ref);
            };
            // (s.copy().scale(2) that nothing reads is a mobject, not a value: it stays as it is written)
            if (at < text.size() && text[at] == '.' && last > at + 1 && !Registry::get().method(text.substr(at + 1, last - at - 1)))
                return out + live_values_text("copy__" + text.substr(at), c, self, self_name);
        }
        if (m && me < text.size() && text[me] == '(') {
            int depth = 0;
            size_t close = me;
            for (; close < text.size(); ++close) {
                if (text[close] == '(' || text[close] == '[') ++depth;
                else if ((text[close] == ')' || text[close] == ']') && --depth == 0) break;
            }
            if (close < text.size()) {
                std::string args = live_values(text.substr(me + 1, close - me - 1), ctx, self, self_name);
                if (live_value(*m, member, &args, value, &ctx)) {
                    i = close + 1;
                    // tri.get_vertices()[2]: that item of the list (p.get_vertex_groups()[1][0]: of the list in the list)
                    pick_items();
                    out += value;
                    continue;
                }
            }
        } else if (size_t rb = me < text.size() && text[me] == '[' ? text.find(']', me) : std::string::npos;
                   m && member == "points" && rb != std::string::npos && rb > me + 1 && text.find_first_not_of("0123456789- ", me + 1) == rb) {  // c.points[-1]
            long long k = std::atoll(text.c_str() + me + 1), n = (long long)m->points.size();
            if (k < 0) k += n;
            if (k >= 0 && k < n) { out += vec_text(m->points[(size_t)k]); i = rb + 1; continue; }
        } else if (rb != std::string::npos && m && m->attrs.count("@" + member + ":n") && rb > me + 1 && text.find_first_not_of("0123456789- ", me + 1) == rb) {  // m.velocity[0]
            long long k = std::atoll(text.c_str() + me + 1), n = (long long)m->attrs.at("@" + member + ":n");
            if (k < 0) k += n;
            if (k >= 0 && k < n) { out += num_text(m->attrs.at("@" + member + ":" + std::to_string(k))); i = rb + 1; continue; }
        } else if (m && live_value(*m, member, nullptr, value)) {
            size_t after = text.find_first_not_of(' ', me);
            bool assigned = after != std::string::npos && text[after] == '=' && (after + 1 >= text.size() || text[after + 1] != '=');
            if (!assigned) { i = me; if (member == "points") pick_items(); out += value; continue; }
        }
        out += id;
        i = e;
    }
    return out;
}

// TracedPath(lambda: d.get_center() + UP): any expression that gives a point, read from the objects `ctx` knows.
bool eval_point_expression(const std::string& expr, BuildCtx& ctx, Vec3& out) {
    json j;
    if (!python_value(live_values(expr, ctx, nullptr, ""), true, j) || !j.is_array() || j.size() < 2 || !j[0].is_number() || !j[1].is_number()) return false;
    out = {j[0].get<double>(), j[1].get<double>(), j.size() > 2 && j[2].is_number() ? j[2].get<double>() : 0.0};
    return true;
}

bool live_numbers(const std::string& expr, BuildCtx& ctx, std::vector<double>& out) {
    const std::string text = live_values(expr, ctx, nullptr, "");
    double d = 0;
    Vec3 p;
    out.clear();
    if (number_value(text, d)) out = {d};
    else if (eval_point_expression(text, ctx, p)) out = {p.x, p.y, p.z};
    return !out.empty();
}

bool eval_condition(const std::string& expr, BuildCtx& ctx, double& out) {
    try {
        out = Lambda("lambda __t: " + live_values(expr, ctx, nullptr, "")).number(0.0);
        return !std::isnan(out);
    } catch (std::exception&) { return false; }
}

void apply_method_chain(VMobject& m, const std::string& chain, BuildCtx& ctx, const std::string& self_name, const VMobject* self) {
    // m.stretch_to_fit_width(w, about_edge=LEFT).move_to([m.get_center()[0], y, 0]): the second call reads the mobject
    // as the first one left it, so the values are put in call by call.
    std::vector<std::string> pieces(1);
    int depth = 0;
    for (size_t i = 0; i < chain.size(); ++i) {
        char ch = chain[i];
        if (ch == '"' || ch == '\'') {
            size_t end = chain.find(ch, i + 1);
            end = end == std::string::npos ? chain.size() - 1 : end;
            pieces.back() += chain.substr(i, end - i + 1);
            i = end;
            continue;
        }
        if (ch == '(' || ch == '[' || ch == '{') ++depth;
        else if (ch == ')' || ch == ']' || ch == '}') --depth;
        size_t before = pieces.back().find_last_not_of(" \t\n");
        if (ch == '.' && depth == 0 && before != std::string::npos && pieces.back()[before] == ')') { pieces.emplace_back(); continue; }
        pieces.back() += ch;
    }
    for (auto& piece : pieces) {
        std::vector<MethodCall> calls;
        std::string why;
        // the lambda of an updater reads the scene when it is called, not now
        bool later = piece.find("add_updater(") != std::string::npos || piece.find("remove_updater(") != std::string::npos;
        std::string text = later ? piece : live_values(piece, ctx, self ? self : &m, self_name);
        // m.become(Line(ORIGIN, d.get_center())): the argument is a mobject made on the spot, not the name of an object
        BuildCtx made = ctx;
        const std::string tmp = "__become_tmp";
        MobPtr built;
        {
            std::string t = trimmed(text);
            size_t open = t.find('(');
            if (!later && open != std::string::npos && t.back() == ')' && t.rfind("become(", 0) != 0) {  // m.match_points(Square(2)), m.next_to(Dot(), UP)
                auto args = top_level_split(t.substr(open + 1, t.size() - open - 2));
                std::map<std::string, MobPtr> made_here;
                for (auto& a : args) {
                    std::string arg = trimmed(a), key;
                    size_t eq = arg.find('='), paren = arg.find('(');
                    if (eq != std::string::npos && eq < paren) { key = arg.substr(0, eq + 1); arg = trimmed(arg.substr(eq + 1)); paren = arg.find('('); }
                    const bool maker = paren != std::string::npos && paren > 0 && std::isupper((unsigned char)arg[0]) && Registry::get().mobject(arg.substr(0, paren));
                    if (!maker && arg.find(".copy()") == std::string::npos) continue;
                    const std::string id = tmp + std::to_string(made_here.size());
                    MobPtr one;
                    try { one = built_from_expression(arg, ctx); } catch (std::exception&) { if (maker) throw; }  // (s.copy().get_center(): a value)
                    if (one) { built = made_here[id] = one; a = key + id; }
                }
                if (!made_here.empty()) {
                    text = t.substr(0, open + 1);
                    for (size_t k = 0; k < args.size(); ++k) text += (k ? ", " : "") + args[k];
                    text += ")";
                    auto outer = ctx.lookup;
                    made.lookup = [outer, made_here](const std::string& id) -> MobPtr {
                        auto it = made_here.find(id);
                        return it != made_here.end() ? it->second : outer ? outer(id) : nullptr;
                    };
                }
            } else if (t.rfind("become(", 0) == 0 && t.back() == ')') {
                auto args = top_level_split(t.substr(7, t.size() - 8));
                std::string first = args.empty() ? "" : trimmed(args[0]);
                size_t paren = first.find('(');
                if (paren != std::string::npos && paren > 0 && (std::isupper((unsigned char)first[0]) || first.find(".copy()") != std::string::npos) && first.find('=') != 0) {
                    built = built_from_expression(first, ctx);
                    args[0] = tmp;
                    std::string joined;
                    for (size_t k = 0; k < args.size(); ++k) joined += (k ? ", " : "") + args[k];
                    text = "become(" + joined + ")";
                    auto outer = ctx.lookup;
                    made.lookup = [outer, built, tmp](const std::string& id) -> MobPtr { return id == tmp ? built : outer ? outer(id) : nullptr; };
                }
            }
        }
        if (!method_chain_from_python(text, calls, &why)) throw std::runtime_error(piece + ": " + why);
        for (auto& call : calls) {
            auto* md = Registry::get().method(call.name);
            if (!md) continue;
            ParamReader r(md->params, call.params);
            md->apply(m, r, built ? made : ctx);
        }
    }
}

namespace {
struct BakedStore {
    std::mutex mu;
    std::map<std::string, std::shared_ptr<const BakedTable>> tables;
    std::vector<std::string> order;  // oldest first
    size_t bytes = 0;
};
BakedStore& baked_store() { static BakedStore s; return s; }
size_t baked_bytes(const BakedTable& t) {
    size_t n = t.keys.size() * sizeof(double);
    for (auto& r : t.rows) n += r.size();
    return n;
}
const size_t kBakedBytes = 768u << 20;  // a script that is saved again and again makes new tables: the oldest go
}  // namespace

void add_baked_table(const std::string& id, BakedTable table) {
    auto& st = baked_store();
    std::lock_guard<std::mutex> l(st.mu);
    if (st.tables.count(id)) return;
    st.bytes += baked_bytes(table);
    st.tables[id] = std::make_shared<const BakedTable>(std::move(table));
    st.order.push_back(id);
    while (st.bytes > kBakedBytes && st.order.size() > 1) {
        auto it = st.tables.find(st.order.front());
        if (it != st.tables.end()) { st.bytes -= baked_bytes(*it->second); st.tables.erase(it); }
        st.order.erase(st.order.begin());
    }
}
// The classes whose constructor cls goes through, nearest first, each with the keywords that are handed to it (read off
// Manim's constructors). B.set_default(k=v) changes cls where k is not one of them.
std::vector<std::pair<std::string, std::set<std::string>>> default_bases(const std::string& cls) {
    static const std::map<std::string, const char*> table{
        {"ScreenRectangle", "Rectangle height width; Polygon color; Polygram color; VMobject color"},
        {"FullScreenRectangle", "ScreenRectangle; Rectangle height width; Polygon color; Polygram color; "
            "VMobject color"},
        {"Arc", "VMobject"},
        {"ArcBetweenPoints", "Arc angle radius; VMobject"},
        {"CurvedArrow", "ArcBetweenPoints; Arc angle radius; VMobject"},
        {"CurvedDoubleArrow", "CurvedArrow; ArcBetweenPoints; Arc angle radius; VMobject"},
        {"Circle", "Arc angle color radius start_angle; VMobject color"},
        {"Dot", "Circle arc_center color fill_opacity radius stroke_width; "
            "Arc angle arc_center color fill_opacity radius start_angle stroke_width; "
            "VMobject color fill_opacity stroke_width"},
        {"AnnotationDot", "Dot fill_color radius stroke_color stroke_width; "
            "Circle arc_center color fill_color fill_opacity radius stroke_color stroke_width; "
            "Arc angle arc_center color fill_color fill_opacity radius start_angle stroke_color stroke_width; "
            "VMobject color fill_color fill_opacity stroke_color stroke_width"},
        {"LabeledDot", "Dot radius; Circle arc_center color fill_opacity radius stroke_width; "
            "Arc angle arc_center color fill_opacity radius start_angle stroke_width; "
            "VMobject color fill_opacity stroke_width"},
        {"Ellipse", "Circle; Arc angle color radius start_angle; VMobject color"},
        {"AnnularSector", "Arc angle color fill_opacity start_angle stroke_width; "
            "VMobject color fill_opacity stroke_width"},
        {"Sector", "AnnularSector inner_radius outer_radius; Arc angle color fill_opacity start_angle stroke_width; "
            "VMobject color fill_opacity stroke_width"},
        {"Annulus", "Circle color fill_opacity stroke_width; "
            "Arc angle color fill_opacity radius start_angle stroke_width; VMobject color fill_opacity stroke_width"},
        {"CubicBezier", "VMobject"},
        {"ArcPolygon", "VMobject"},
        {"ArcPolygonFromArcs", "VMobject"},
        {"Union", "VMobject"},
        {"Intersection", "VMobject"},
        {"Difference", "VMobject"},
        {"Exclusion", "VMobject"},
        {"LabeledLine", "Line; VMobject"},
        {"LabeledArrow", "LabeledLine; Arrow; Line buff stroke_width; VMobject stroke_width"},
        {"Line", "VMobject"},
        {"DashedLine", "Line; VMobject"},
        {"TangentLine", "Line; VMobject"},
        {"Elbow", "VMobject"},
        {"Arrow", "Line buff stroke_width; VMobject stroke_width"},
        {"Vector", "Arrow buff; Line buff stroke_width; VMobject stroke_width"},
        {"DoubleArrow", "Arrow; Line buff stroke_width; VMobject stroke_width"},
        {"Angle", "VMobject"},
        {"RightAngle", "Angle elbow radius; VMobject"},
        {"Polygram", "VMobject color"},
        {"Polygon", "Polygram; VMobject color"},
        {"RegularPolygram", "Polygram; VMobject color"},
        {"RegularPolygon", "RegularPolygram density; Polygram; VMobject color"},
        {"Star", "Polygon; Polygram; VMobject color"},
        {"Triangle", "RegularPolygon n; RegularPolygram density; Polygram; VMobject color"},
        {"Rectangle", "Polygon color; Polygram color; VMobject color"},
        {"Square", "Rectangle height width; Polygon color; Polygram color; VMobject color"},
        {"RoundedRectangle", "Rectangle; Polygon color; Polygram color; VMobject color"},
        {"Cutout", "VMobject"},
        {"ConvexHull", "Polygram; VMobject color"},
        {"SurroundingRectangle", "RoundedRectangle color corner_radius height width; Rectangle color height width; "
            "Polygon color; Polygram color; VMobject color"},
        {"BackgroundRectangle", "SurroundingRectangle buff color fill_opacity stroke_opacity stroke_width; "
            "RoundedRectangle color corner_radius fill_opacity height stroke_opacity stroke_width width; "
            "Rectangle color fill_opacity height stroke_opacity stroke_width width; "
            "Polygon color fill_opacity stroke_opacity stroke_width; "
            "Polygram color fill_opacity stroke_opacity stroke_width; "
            "VMobject color fill_opacity stroke_opacity stroke_width"},
        {"Underline", "Line buff; VMobject"},
        {"ParametricFunction", "VMobject"},
        {"FunctionGraph", "ParametricFunction color; VMobject color"},
        {"ImplicitFunction", "VMobject"},
        {"Brace", "VMobjectFromSVGPath background_stroke_color background_stroke_width fill_opacity path_obj stroke_width; "
            "VMobject background_stroke_color background_stroke_width fill_opacity stroke_width"},
        {"BraceBetweenPoints", "Brace direction; "
            "VMobjectFromSVGPath background_stroke_color background_stroke_width fill_opacity path_obj stroke_width; "
            "VMobject background_stroke_color background_stroke_width fill_opacity stroke_width"},
        {"ArcBrace", "Brace direction; "
            "VMobjectFromSVGPath background_stroke_color background_stroke_width fill_opacity path_obj stroke_width; "
            "VMobject background_stroke_color background_stroke_width fill_opacity stroke_width"},
        {"DecimalNumber", "VMobject fill_opacity stroke_width"},
        {"Integer", "DecimalNumber num_decimal_places number; VMobject fill_opacity stroke_width"},
        {"MathTex", "SingleStringMathTex tex_environment tex_template; "
            "VMobject color fill_color stroke_color fill_opacity stroke_opacity stroke_width"},
        {"Tex", "MathTex arg_separator tex_environment; SingleStringMathTex tex_environment tex_template; "
            "VMobject color fill_color stroke_color fill_opacity stroke_opacity stroke_width"},
        {"BulletedList", "Tex tex_environment; MathTex arg_separator tex_environment; "
            "SingleStringMathTex tex_environment tex_template; "
            "VMobject color fill_color stroke_color fill_opacity stroke_opacity stroke_width"},
        {"Title", "Tex; MathTex arg_separator tex_environment; SingleStringMathTex tex_environment tex_template; "
            "VMobject color fill_color stroke_color fill_opacity stroke_opacity stroke_width"},
        {"Text", "VMobject color fill_color stroke_color fill_opacity stroke_opacity stroke_width"},
        {"MarkupText", "VMobject color fill_color stroke_color fill_opacity stroke_opacity stroke_width"},
        {"Surface", "VMobject fill_color fill_opacity stroke_color stroke_width"},
        {"Sphere", "Surface resolution u_range v_range; VMobject fill_color fill_opacity stroke_color stroke_width"},
        {"Dot3D", "Sphere center radius resolution; Surface resolution u_range v_range; "
            "VMobject fill_color fill_opacity stroke_color stroke_width"},
        {"Cube", "VMobject fill_color fill_opacity stroke_width"},
        {"Prism", "Cube; VMobject fill_color fill_opacity stroke_width"},
        {"Cone", "Surface checkerboard_colors u_range v_range; "
            "VMobject fill_color fill_opacity stroke_color stroke_width"},
        {"Cylinder", "Surface resolution u_range v_range; VMobject fill_color fill_opacity stroke_color stroke_width"},
        {"Torus", "Surface resolution u_range v_range; VMobject fill_color fill_opacity stroke_color stroke_width"},
        {"NumberPlane", "Axes axis_config x_length x_range y_axis_config y_length y_range; VMobject"},
        {"ComplexPlane", "NumberPlane; Axes axis_config x_length x_range y_axis_config y_length y_range; VMobject"},
    };
    std::vector<std::pair<std::string, std::set<std::string>>> out;
    auto it = table.find(cls);
    if (it == table.end()) return out;
    std::stringstream bases(it->second);
    for (std::string one; std::getline(bases, one, ';');) {
        std::istringstream words(one);
        std::string base;
        words >> base;
        out.push_back({base, {std::istream_iterator<std::string>(words), std::istream_iterator<std::string>()}});
    }
    return out;
}
std::shared_ptr<const BakedTable> baked_table(const std::string& id) {
    auto& st = baked_store();
    std::lock_guard<std::mutex> l(st.mu);
    auto it = st.tables.find(id);
    return it == st.tables.end() ? nullptr : it->second;
}

thread_local LiveTables* t_live_tables = nullptr;
static ExprValue table_row(const std::string& row) {
    ExprValue v;
    const char* s = row.c_str();
    char* end = nullptr;
    v.is_vec = *s == '[';
    double* to[] = {&v.v.x, &v.v.y, &v.v.z};
    if (v.is_vec) ++s;
    for (int k = 0; k < (v.is_vec ? 3 : 1); ++k) { *to[k] = std::strtod(s, &end); if (end == s) break; s = *end == ',' ? end + 1 : end; }
    return v;
}
static ExprValue baked_value(const std::string& id, const ExprValue& x) {
    const BakedTable* t = nullptr;
    std::shared_ptr<const BakedTable> kept;
    bool live = false;
    if (t_live_tables) if (auto it = t_live_tables->tables.find(id); it != t_live_tables->tables.end()) { t = &it->second; live = true; }
    if (!t) { kept = baked_table(id); t = kept.get(); }
    if (!t || t->keys.size() != t->rows.size()) throw std::runtime_error("the values worked out for this function are not loaded (open the script again)");
    const double at = x.v.x;
    const size_t k = (size_t)(std::lower_bound(t->keys.begin(), t->keys.end(), at) - t->keys.begin());
    if (k < t->keys.size() && t->keys[k] == at) return table_row(t->rows[k]);
    if (live) {
        if (x.is_vec || x.is_complex) t_live_tables->points = true;
        else if (std::isfinite(at)) t_live_tables->missed[id].insert(at);
    }
    if (t->keys.empty()) return ExprValue();
    if (k == 0 || k >= t->keys.size()) return table_row(k == 0 ? t->rows.front() : t->rows.back());
    ExprValue a = table_row(t->rows[k - 1]), b = table_row(t->rows[k]);
    a.v = lerp(a.v, b.v, (at - t->keys[k - 1]) / (t->keys[k] - t->keys[k - 1]));
    return a;
}
static const bool s_tables_known = (set_expr_table(baked_value), true);

// The body of a lambda that does several things, as the importer writes a function with state or with calls on other
// objects: "(m.set(on=not m.on), other.set_stroke(opacity=(1 if m.on else 0)), m.set_color(RED) if m.on else None)".
// Each item reads the scene as the items before left it.
// mob.set_points_as_corners([ax.c2p(1, 2), ax.c2p(1.5, 2.25), ...]): a curve drawn again from data, which is what a baked
// updater does at every frame with hundreds of points. Read directly; anything else in the text: false, and the general
// way reads it.
static bool apply_corners_of_coords(VMobject& m, const std::string& s, BuildCtx& ctx, const std::string& self_name) {
    static const std::string call = ".set_points_as_corners([";
    size_t at = s.find(call);
    if (at == std::string::npos || at == 0 || s.size() < 2 || s.compare(s.size() - 2, 2, "])") != 0 || !ctx.lookup) return false;
    const std::string target = s.substr(0, at);
    for (char ch : target) if (!ident_char(ch)) return false;
    size_t i = at + call.size(), open = s.find(".c2p(", i);
    if (open == std::string::npos) return false;
    const std::string axes_id = s.substr(i, open - i), prefix = axes_id + ".c2p(";
    for (char ch : axes_id) if (!ident_char(ch)) return false;
    MobPtr axes = ctx.lookup(axes_id), other = target == self_name ? nullptr : ctx.lookup(target);
    if (!axes || !axis_of(*axes, 0) || (target != self_name && !other)) return false;
    std::vector<Vec3> points;
    const char* text = s.c_str();
    const size_t end = s.size() - 2;
    while (i < end) {
        if (s.compare(i, prefix.size(), prefix) != 0) return false;
        i += prefix.size();
        double n[3] = {0, std::nan(""), std::nan("")};
        int count = 0;
        for (;; ++count) {
            char* stop = nullptr;
            double v = std::strtod(text + i, &stop);
            if (stop == text + i || count >= 3) return false;
            n[count] = v;
            i = (size_t)(stop - text);
            if (s[i] == ')') { ++count; ++i; break; }
            if (s[i] != ',') return false;
            ++i;
            while (s[i] == ' ') ++i;
        }
        if (count < 2) return false;
        points.push_back(coords_to_point(*axes, n[0], n[1], n[2]));
        if (i < end) {
            if (s[i] != ',') return false;
            ++i;
            while (s[i] == ' ') ++i;
        }
    }
    if (points.empty()) return false;
    (other ? *other : m).set_points_as_corners(points);
    return true;
}

// lambda m: m[0].next_to(m[1], UP), lambda v: v.tracker.set_value(..): the parts of the argument are objects as well. The name of the
// argument hides an object of the scene with the same name.
static BuildCtx with_self(const BuildCtx& ctx, VMobject& m, const std::string& self_name) {
    BuildCtx c = ctx;
    c.self_parts = true;
    c.lookup = [outer = ctx.lookup, &m, self_name](const std::string& ref) -> MobPtr {
        size_t n = self_name.size();
        if (n == 0 || ref.compare(0, n, self_name) != 0 || (ref.size() > n && ref[n] != '.' && ref[n] != '[')) return outer ? outer(ref) : nullptr;
        return object_part([&m](const std::string&) { return MobPtr(MobPtr(), &m); }, ref);
    };
    return c;
}

void apply_statements(VMobject& m, const std::string& body, BuildCtx& ctx, const std::string& self_name) {
    if (!ctx.self_parts && !self_name.empty()) {
        BuildCtx c = with_self(ctx, m, self_name);
        apply_statements(m, body, c, self_name);
        return;
    }
    auto trim = [](const std::string& t) {
        size_t a = t.find_first_not_of(" \t\n"), b = t.find_last_not_of(" \t\n");
        return a == std::string::npos ? std::string() : t.substr(a, b - a + 1);
    };
    auto top_word = [](const std::string& t, const std::string& word, size_t from) {  // outside brackets and strings
        int depth = 0;
        for (size_t i = from; i < t.size(); ++i) {
            char ch = t[i];
            if (ch == '"' || ch == '\'') { i = t.find(ch, i + 1); if (i == std::string::npos) break; continue; }
            if (ch == '(' || ch == '[' || ch == '{') ++depth;
            else if (ch == ')' || ch == ']' || ch == '}') --depth;
            else if (depth == 0 && t.compare(i, word.size(), word) == 0) return i;
        }
        return std::string::npos;
    };
    std::string s = trim(body);
    if (s.empty() || s == "None") return;
    if (s.rfind("baked(", 0) == 0 && s.back() == ')') {  // what Python worked out for this value of the tracker (BakedTable)
        auto args = top_level_split(s.substr(6, s.size() - 7));
        if (args.size() != 2) throw std::runtime_error("baked(id, value) takes two arguments");
        std::string id = trim(args[0]);
        if (id.size() >= 2 && (id[0] == '\'' || id[0] == '"')) id = id.substr(1, id.size() - 2);
        auto table = baked_table(id);
        if (!table || table->keys.empty() || table->keys.size() != table->rows.size())
            throw std::runtime_error("the values Python computed for this updater are not loaded (open the script again)");
        double key = 0;
        if (!number_value(live_values(args[1], ctx, &m, self_name), key)) throw std::runtime_error("cannot evaluate " + trim(args[1]));
        auto& keys = table->keys;
        size_t k = (size_t)(std::lower_bound(keys.begin(), keys.end(), key) - keys.begin());
        if (k >= keys.size()) k = keys.size() - 1;
        else if (k > 0 && key - keys[k - 1] < keys[k] - key) --k;
        apply_statements(m, table->rows[k], ctx, "mob");
        return;
    }
    if (s.rfind("baked_calls(", 0) == 0 && s.back() == ')') {
        const auto args = top_level_split(s.substr(12, s.size() - 13));
        const std::string id = trim(args.at(0)).substr(1, trim(args[0]).size() - 2);
        size_t& done = ctx.clock->done[id];  // (one count for the mobject and its copies: an animation updates its starting mobject too)
        if (t_live_tables) if (auto it = t_live_tables->calls.find(id); it != t_live_tables->calls.end()) {  // being worked out: call by call
            double dt = 0;
            if (args.size() > 1) number_value(args[1], dt);
            if (done < it->second.rows.size()) apply_statements(m, std::string(it->second.rows[done]), ctx, "mob");
            else if (t_live_tables->record) t_live_tables->record(id, m, ctx, dt);
            ++done;
            return;
        }
        auto table = baked_table(id);
        if (!table || table->keys.size() != table->rows.size()) throw std::runtime_error("the values worked out for this updater are not loaded (open the script again)");
        // every call up to now that is not done yet (with another frame rate it is not one call a frame)
        for (bool more = true; more && done < table->rows.size() && table->keys[done] <= ctx.clock->now + 1e-5; ++done) {
            more = table->keys[done] < ctx.clock->now - 1e-5;  // (several at one time: the first frame of a play, its preparation)
            apply_statements(m, table->rows[done], ctx, "mob");
        }
        return;
    }
    if (s[0] == '(') {  // a tuple, when the bracket that opens it closes at the end
        int depth = 0;
        size_t close = 0;
        for (; close < s.size(); ++close) {
            char ch = s[close];
            if (ch == '"' || ch == '\'') { close = s.find(ch, close + 1); if (close == std::string::npos) break; continue; }
            if (ch == '(' || ch == '[' || ch == '{') ++depth;
            else if ((ch == ')' || ch == ']' || ch == '}') && --depth == 0) break;
        }
        if (close == s.size() - 1) {
            auto items = top_level_split(s.substr(1, s.size() - 2));
            for (size_t k = 0; k < items.size(); ++k) {
                const std::string item = trim(items[k]);
                size_t e = 0;
                while (e < item.size() && ident_char(item[e])) ++e;
                const size_t is = item.find_first_not_of(' ', e);
                if (e == 0 || is == std::string::npos || item.compare(is, 2, ":=") != 0) { apply_statements(m, item, ctx, self_name); continue; }
                // x := m.get_x(): the value it has now, in the items after it
                std::string value = trim(live_values(item.substr(is + 2), ctx, &m, self_name));
                double number = 0;
                std::vector<double> list;
                if (number_value(value, number)) value = num_text(number);
                else if (number_list(value, list)) {
                    value = "np.array([";
                    for (size_t j = 0; j < list.size(); ++j) value += (j ? ", " : "") + num_text(list[j]);
                    value += "])";
                } else value = "(" + value + ")";
                for (size_t j = k + 1; j < items.size(); ++j) {
                    const std::string name = item.substr(0, e), next = trim(items[j]);
                    const size_t own = next.compare(0, e, name) == 0 && next.find_first_not_of(' ', e) == next.find(":=") ? next.find(":=") : 0;  // x := x + 1
                    items[j] = next.substr(0, own) + substitute_name(next.substr(own), name, value);
                }
            }
            return;
        }
    }
    if (s[0] == '[' && s.back() == ']' && s.find(" for ") != std::string::npos) {  // [d.rotate(k) for k, d in enumerate(m)]: a loop
        auto live = [&](const std::string& t) {  // the parts of the mobjects that are gone through
            std::string out;
            for (size_t i = 0; i < t.size();) {
                size_t e = i;
                while (e < t.size() && ident_char(t[e])) ++e;
                if (e == i || std::isdigit((unsigned char)t[i]) || (i > 0 && t[i - 1] == '.')) { out += t[i++]; continue; }
                if (e < t.size() && t[e] == '[') { size_t close = t.find(']', e); if (close != std::string::npos) e = close + 1; }
                std::string id = t.substr(i, e - i);
                if (t.compare(e, 11, ".submobjects") == 0) e += 12;
                const bool plain = e >= t.size() || (t[e] != '.' && t[e] != '(' && t[e] != '[');
                MobPtr held = !plain || id == self_name ? nullptr : ctx.lookup ? ctx.lookup(id) : nullptr;
                const VMobject* g = plain && id == self_name ? &m : held.get();
                if (!g) { out += id; i = e; continue; }
                out += "[";
                for (size_t k = 0, n = g->submobjects.size() + (g->has_points() ? 1 : 0); k < n; ++k) out += (k ? ", " : "") + id + "[" + std::to_string(k) + "]";
                out += "]";
                i = e;
            }
            return live_values(out, ctx, &m, self_name);
        };
        std::string items = trim(unroll_comprehensions(s, live));
        if (items.find(" for ") != std::string::npos) throw std::runtime_error("cannot read the loop " + s);
        for (auto& item : top_level_split(items.substr(1, items.size() - 2))) apply_statements(m, item, ctx, self_name);
        return;
    }
    if (apply_corners_of_coords(m, s, ctx, self_name)) return;
    size_t iff = top_word(s, " if ", 0), els = iff == std::string::npos ? iff : top_word(s, " else ", iff);
    if (els != std::string::npos) {  // call if condition else call
        std::string cond = live_values(s.substr(iff + 4, els - iff - 4), ctx, &m, self_name);
        double yes = 0;
        if (!number_value(cond, yes)) throw std::runtime_error("cannot evaluate the condition " + trim(s.substr(iff + 4, els - iff - 4)));
        apply_statements(m, yes != 0 ? s.substr(0, iff) : s.substr(els + 6), ctx, self_name);
        return;
    }
    // target.method(...): the target is the lambda's argument or another object
    size_t i = 0, dot = std::string::npos;
    while (i < s.size()) {
        if (ident_char(s[i])) { ++i; continue; }
        if (s[i] == '[') { i = s.find(']', i); if (i == std::string::npos) break; ++i; continue; }
        if (s[i] != '.') break;
        size_t e = i + 1;
        while (e < s.size() && ident_char(s[e])) ++e;
        if (e < s.size() && s[e] == '(') { dot = i; break; }
        i = e;
    }
    if (dot == std::string::npos || dot == 0) throw std::runtime_error("cannot read " + s + " (expected object.method(...))");
    std::string target = s.substr(0, dot), chain = s.substr(dot + 1);
    if (target == self_name) { apply_method_chain(m, chain, ctx, self_name); return; }
    auto other = ctx.lookup ? ctx.lookup(target) : nullptr;
    if (!other && target.compare(0, self_name.size() + 1, self_name + "[") == 0) {  // mob[0].set_opacity(0.5): a member of the object itself
        MobPtr self(std::shared_ptr<void>(), &m);  // (not owned)
        auto whole = [&](const std::string& id) { return id == self_name ? self : ctx.lookup ? ctx.lookup(id) : nullptr; };
        other = object_part(whole, target);
    }
    if (!other) throw std::runtime_error(target + " is a Python-only or missing object");
    apply_method_chain(*other, chain, ctx, self_name, &m);
}

MobPtr build_object(const ObjectEntry& o, BuildCtx& ctx) {
    auto& reg = Registry::get();
    auto* def = reg.mobject(o.type);
    if (!def || !def->native) throw std::runtime_error(o.type + " is not available in the C++ engine");
    ParamReader r(def->params, o.params);
    auto m = def->build(r, ctx);
    if (!m) throw std::runtime_error(o.type + " could not be built");
    for (auto& call : o.methods) {
        auto* md = reg.method(call.name);
        if (!md) throw std::runtime_error("method " + call.name + " is not available in the C++ engine");
        ParamReader mr(md->params, call.params);
        md->apply(*m, mr, ctx);
    }
    return m;
}

static std::string trimmed(const std::string& t) {
    size_t a = t.find_first_not_of(" \t\n"), b = t.find_last_not_of(" \t\n");
    return a == std::string::npos ? std::string() : t.substr(a, b - a + 1);
}

// "lambda m, dt: m.rotate(dt).next_to(dot, UP)" -> an updater
// ---- VectorField.nudge (vector_field.py:215-283): a Runge-Kutta step of the field's function. The function is kept as text on the field
// (VMobject::tex_string).
static std::shared_ptr<Lambda> field_function(const VMobject& field) {
    if (field.tex_string.empty() || (field.type_name != "ArrowVectorField" && field.type_name != "StreamLines" && field.type_name != "VectorField"))
        throw std::runtime_error("nudge: " + field.type_name + " is not a vector field");
    static thread_local std::map<std::string, std::shared_ptr<Lambda>> cache;
    auto& slot = cache[field.tex_string];
    if (!slot) slot = std::make_shared<Lambda>(field.tex_string);
    return slot;
}
static void field_nudge(const VMobject& field, VMobject& mob, double dt, int substeps, bool pointwise) {
    auto fn = field_function(field);
    double step = dt / std::max(1, substeps);
    auto runge_kutta = [&](const Vec3& p) {
        Vec3 k1 = fn->map(p), k2 = fn->map(p + (k1 * 0.5) * step), k3 = fn->map(p + (k2 * 0.5) * step), k4 = fn->map(p + k3 * step);
        return (k1 + k2 * 2.0 + k3 * 2.0 + k4) * (step / 6.0);
    };
    for (int i = 0; i < substeps; ++i) {
        if (pointwise) mob.apply_function([&](const Vec3& p) { return p + runge_kutta(p); });
        else mob.shift(runge_kutta(mob.get_center()));
    }
}

static std::function<void(VMobject&, double)> updater_from_lambda(const std::string& lambda, const BuildCtx& ctx) {
    std::string s = trimmed(lambda);
    {   // field.get_nudge_updater(speed=1, pointwise=False): lambda mob, dt: field.nudge(mob, dt * speed, pointwise=pointwise)
        size_t open = s.find('(');
        std::string head = open == std::string::npos ? std::string() : trimmed(s.substr(0, open));
        static const std::string tail = ".get_nudge_updater";
        if (head.size() > tail.size() && head.compare(head.size() - tail.size(), tail.size(), tail) == 0 && s.back() == ')') {
            std::string field_id = head.substr(0, head.size() - tail.size());
            double speed = 1;
            bool pointwise = false;
            size_t index = 0;
            for (auto& arg : top_level_split(s.substr(open + 1, s.size() - open - 2))) {
                std::string a = trimmed(arg), key, value = a;
                size_t eq = a.find('=');
                if (eq != std::string::npos && a.find("==") == std::string::npos) { key = trimmed(a.substr(0, eq)); value = trimmed(a.substr(eq + 1)); }
                else key = index == 0 ? "speed" : "pointwise";
                ++index;
                if (key == "speed") speed = eval_number_text(value);
                else if (key == "pointwise") pointwise = value == "True";
            }
            BuildCtx c = ctx;
            return [field_id, speed, pointwise, c](VMobject& m, double dt) {
                auto field = c.lookup ? c.lookup(field_id) : nullptr;
                if (!field) throw std::runtime_error("get_nudge_updater: there is no vector field named '" + field_id + "'");
                field_nudge(*field, m, dt * speed, 1, pointwise);
            };
        }
    }
    size_t colon = 0;
    for (int depth = 0; colon < s.size() && (s[colon] != ':' || depth > 0); ++colon) {
        if (s[colon] == '(' || s[colon] == '[') ++depth;
        else if (s[colon] == ')' || s[colon] == ']') --depth;
    }
    if (s.rfind("lambda", 0) != 0 || colon >= s.size()) throw std::runtime_error("add_updater: expected a lambda, e.g. lambda m: m.next_to(dot, UP)");
    std::vector<std::string> names;
    for (auto& n : top_level_split(s.substr(6, colon - 6))) if (!trimmed(n).empty()) names.push_back(trimmed(n));
    std::string body = trimmed(s.substr(colon + 1));
    BuildCtx c0 = ctx;
    for (size_t k = names.size(); k-- > 1;) {  // lambda m, c=dot.get_center(): the default is worked out once, now (as in Python)
        size_t eq = names[k].find('=');
        const std::string key = trimmed(names[k].substr(0, eq));
        if (eq == std::string::npos || key == "dt") continue;
        std::string value = trimmed(live_values(trimmed(names[k].substr(eq + 1)), c0, nullptr, ""));
        if (value.find_first_of("+-*/% ") != std::string::npos && !value.empty() && value[0] != '[' && value[0] != '"' && value[0] != '\'' &&
            (value.rfind("np.array(", 0) != 0 || value.find(')') != value.size() - 1)) value = "(" + value + ")";
        body = substitute_name(body, key, value);
        names.erase(names.begin() + (long)k);
    }
    if (body.rfind("__animation_updater__(", 0) == 0 && body.back() == ')') {
        // turn_animation_into_updater(animation, cycle, delay) / cycle_animation (mobject_update_utils.py:184-248): the importer
        // wrote it as __animation_updater__(EXPR, cycle=BOOL, delay=NUM). The animation begins at the first frame.
        auto args = top_level_split(body.substr(22, body.size() - 23));
        std::string expr = args.empty() ? std::string() : trimmed(args[0]);
        bool cycle = false;
        double delay = 0;
        for (size_t i = 1; i < args.size(); ++i) {
            std::string a = trimmed(args[i]);
            size_t eq = a.find('=');
            if (eq == std::string::npos) continue;
            std::string k = trimmed(a.substr(0, eq)), v = trimmed(a.substr(eq + 1));
            if (k == "cycle") cycle = v == "True";
            else if (k == "delay") delay = std::atof(v.c_str());
        }
        struct State { AnimPtr anim; bool done = false, busy = false; double total = 0; };
        auto st = std::make_shared<State>();
        auto start = [expr, delay, st](BuildCtx& c) {
            AnimEntry e;
            std::string why;
            if (!animation_from_python(expr, e, &why)) throw std::runtime_error("turn_animation_into_updater: " + expr + ": " + why);
            auto* def = Registry::get().animation(e.type);
            if (!def || !def->native) throw std::runtime_error("turn_animation_into_updater: " + e.type + " is not available in the C++ engine");
            ParamReader r(def->params, e.params);
            auto anim = def->build(r, c);
            if (!anim) throw std::runtime_error("turn_animation_into_updater: the object of " + expr + " is missing or Python-only");
            anim->suspend_mobject_updating = false;
            anim->stepped = true;
            anim->begin();
            st->anim = anim;
            st->total = -delay;
        };
        // animation.begin() is part of the call: what the script does to the mobject after it is overwritten. (Objects that are
        // made later in the project are not there yet: then it begins at the first frame.)
        try { start(c0); } catch (std::exception&) { st->anim = nullptr; }
        return [cycle, st, start, c0](VMobject&, double dt) mutable {
            if (st->done || st->busy) return;  // busy: the copies the animation updates do not have this updater in Manim (begin() came first)
            struct Busy { bool& b; explicit Busy(bool& x) : b(x) { b = true; } ~Busy() { b = false; } } busy(st->busy);
            if (!st->anim) start(c0);
            auto& a = *st->anim;
            if (st->total >= 0) {
                double run_time = a.run_time;
                if (run_time <= 0) { a.interpolate(1); a.update_mobjects(dt); a.finish(); st->done = true; return; }
                double ratio = st->total / run_time, alpha = 0;
                if (cycle) alpha = ratio - std::floor(ratio);
                else {
                    alpha = std::clamp(ratio, 0.0, 1.0);
                    if (alpha >= 1) { a.finish(); st->done = true; return; }
                }
                a.interpolate(alpha);
                a.update_mobjects(dt);
            }
            st->total += dt;
        };
    }
    // lambda m: line.put_start_and_end_on(LEFT, m.get_center()): one call on another object is a statement like those of a tuple
    if (!names.empty() && !body.empty() && std::isalpha((unsigned char)body[0]) && body.rfind(names[0] + ".", 0) != 0 && body.find('.') < body.find('(') && body.back() == ')') {
        const std::string other = body.substr(0, body.find_first_of(".["));
        if (ctx.lookup && ctx.lookup(other)) body = "(" + body + ")";
    }
    if (names.empty() || body.empty() || (body.rfind(names[0] + ".", 0) != 0 && body.rfind(names[0] + "[", 0) != 0 && body[0] != '(' && body[0] != '['))
        throw std::runtime_error("the C++ engine understands updaters that call methods on their argument: lambda m: m.next_to(dot, UP)");
    std::string self = names[0], dt_name;
    if (names.size() > 1) {
        // Manim passes dt only to an updater with a parameter named exactly `dt` (mobject.py:1077, 1222); any other second
        // parameter is a TypeError unless it has a default value
        std::string second = names[1], base = trimmed(second.substr(0, second.find('=')));
        if (base == "dt") dt_name = base;
        else if (second.find('=') == std::string::npos)
            throw std::runtime_error("the updater takes 2 positional arguments but Manim calls it with 1: its second parameter must be named dt");
    }
    BuildCtx c = ctx;
    if (body.find(self + "[") != std::string::npos || body.find(" for ") != std::string::npos)  // m[0].rotate(dt), [d.shift(UP) for d in m]: parts of the argument
        return [body, self, dt_name, c](VMobject& m, double dt) {
            BuildCtx own = c;
            const MobPtr me(&m, [](VMobject*) {});
            own.lookup = [&](const std::string& id) -> MobPtr {
                const bool part = id.compare(0, self.size(), self) == 0 && id.size() > self.size() && (id[self.size()] == '[' || id[self.size()] == '.');
                return part ? object_part([&](const std::string&) { return me; }, id) : c.lookup ? c.lookup(id) : nullptr;
            };
            apply_statements(m, dt_name.empty() ? body : substitute_name(body, dt_name, num_text(dt)), own, self);
        };
    return [body, self, dt_name, c](VMobject& m, double dt) mutable {
        apply_statements(m, dt_name.empty() ? body : substitute_name(body, dt_name, num_text(dt)), c, self);
    };
}

bool live_truth(const std::string& expr, BuildCtx& ctx, bool& yes) {
    double v = 0;
    if (!number_value(live_values(expr, ctx, nullptr, ""), v)) return false;
    yes = v != 0;
    return true;
}

std::function<void(double)> scene_updater(const std::string& lambda, const BuildCtx& ctx) {
    const std::string s = trimmed(lambda);
    const size_t colon = s.find(':');
    if (s.rfind("lambda", 0) != 0 || colon == std::string::npos) throw std::runtime_error("self.add_updater: expected a lambda, e.g. lambda dt: dot.shift(dt * RIGHT)");
    const std::string name = trimmed(s.substr(6, colon - 6)), body = trimmed(s.substr(colon + 1));
    BuildCtx c = ctx;
    return [name, body, c](double dt) mutable {
        VMobject none;
        apply_statements(none, name.empty() ? body : substitute_name(body, name, num_text(dt)), c, "");
    };
}

// ---- what always_redraw built before
// A scene with updaters is played frame by frame up to t, for every frame that is rendered: the same function is asked with
// the same values again and again (frame 100 builds what frames 0..99 built). Two memories, both of pure results:
//  - the object entries a Python expression parses to (always the same for the same text);
//  - the mobject built from an expression that reads nothing but its own text (redraw_is_pure): given back as a copy.
// Emptied when the registry is rebuilt (other defaults), and when they get large.
namespace {
struct RedrawMemory {
    std::mutex mu;
    std::unordered_map<std::string, std::shared_ptr<const std::vector<ObjectEntry>>> parsed;
    std::unordered_map<std::string, std::shared_ptr<const VMobject>> built;
    size_t built_bytes = 0;
};
RedrawMemory& redraw_memory() { static RedrawMemory m; return m; }
const size_t kRedrawBytes = 256u << 20, kRedrawParsed = 20000;
}  // namespace

void clear_redraw_memory() {
    auto& mem = redraw_memory();
    std::lock_guard<std::mutex> l(mem.mu);
    mem.parsed.clear();
    mem.built.clear();
    mem.built_bytes = 0;
}

// Nothing in the text names an object of the scene, the scene itself, a file or a random number: what it builds depends on
// the text alone (and on the frame's size, which is in the key).
static bool redraw_is_pure(const std::string& expr, BuildCtx& ctx) {
    for (const char* word : {"random", "SVGMobject", "ImageMobject", "Code(", "open("})
        if (expr.find(word) != std::string::npos) return false;
    for (size_t i = 0; i < expr.size();) {
        unsigned char ch = (unsigned char)expr[i];
        if (!(std::isalpha(ch) || ch == '_')) { ++i; continue; }
        size_t b = i;
        while (i < expr.size() && (std::isalnum((unsigned char)expr[i]) || expr[i] == '_')) ++i;
        if (b > 0 && (expr[b - 1] == '.' || std::isdigit((unsigned char)expr[b - 1]))) continue;  // an attribute, 1e5
        std::string name = expr.substr(b, i - b);
        if (name == "self" || name == "config") return false;
        if (ctx.lookup && ctx.lookup(name)) return false;
    }
    return true;
}

// Nothing in the family that belongs to one evaluation (an updater holds that evaluation's context).
static bool redraw_can_be_kept(const VMobject& m, size_t& bytes) {
    if (!m.updaters.empty() || m.time_updater || m.target || m.saved_state || m.view_of || !m.hidden_parts.empty()) return false;
    bytes += sizeof(VMobject) + m.points.size() * sizeof(Vec3) + 256;
    for (auto& s : m.submobjects) if (!redraw_can_be_kept(*s, bytes)) return false;
    return true;
}

// always_redraw(lambda: Line(dot.get_center(), ORIGIN)): what the function returns now
static MobPtr redrawn(const std::string& lambda, BuildCtx& ctx) {
    std::string s = trimmed(lambda);
    size_t colon = s.find(':');
    if (s.rfind("lambda", 0) != 0 || colon == std::string::npos) throw std::runtime_error("always_redraw: expected lambda: Class(...)");
    try {
        std::string lv = pick_branches(live_values(trimmed(s.substr(colon + 1)), ctx, nullptr, ""));
        MobPtr r;
        auto& mem = redraw_memory();
        std::string key;
        if (!TexRecorder::current() && redraw_is_pure(lv, ctx)) {  // (a recorder: what is built now has empty formulas)
            const FrameConfig& fc = frame_config();
            char tail[160];
            std::snprintf(tail, sizeof tail, "\x1f%.17g %.17g %.17g %.17g %.17g %.17g", fc.width, fc.height, fc.background[0], fc.background[1], fc.background[2], ctx.fps);
            key = lv + tail;
            std::shared_ptr<const VMobject> hit;
            {
                std::lock_guard<std::mutex> l(mem.mu);
                auto it = mem.built.find(key);
                if (it != mem.built.end()) hit = it->second;
            }
            if (hit) r = hit->copy();
        }
        if (!r) {
            size_t warned = ctx.warnings ? ctx.warnings->size() : 0, bytes = 0;
            r = built_from_expression(lv, ctx);
            // (a build that had something to say is asked again next time, so that it says it again)
            if (!key.empty() && r && (!ctx.warnings || ctx.warnings->size() == warned) && redraw_can_be_kept(*r, bytes)) {
                std::shared_ptr<const VMobject> keep = r->copy();
                std::lock_guard<std::mutex> l(mem.mu);
                if (mem.built_bytes + bytes + key.size() > kRedrawBytes) { mem.built.clear(); mem.built_bytes = 0; }
                if (mem.built.emplace(key, keep).second) mem.built_bytes += bytes + key.size();
            }
        }
        return r;
    }
    catch (std::exception& e) { throw std::runtime_error(std::string("always_redraw: ") + e.what()); }
}

// The mobject a Python expression makes (the values it reads from the scene are already in it).
static MobPtr built_from_expression(const std::string& expr, BuildCtx& ctx) {
    std::shared_ptr<const std::vector<ObjectEntry>> known;
    auto& mem = redraw_memory();
    {
        std::lock_guard<std::mutex> l(mem.mu);
        auto it = mem.parsed.find(expr);
        if (it != mem.parsed.end()) known = it->second;
    }
    if (!known) {
        auto fresh = std::make_shared<std::vector<ObjectEntry>>();
        std::string why;
        if (!objects_from_python(expr, *fresh, &why) || fresh->empty())
            throw std::runtime_error("cannot read " + (why.empty() ? (expr.size() > 120 ? expr.substr(0, 120) + "..." : expr) : why));
        known = fresh;
        std::lock_guard<std::mutex> l(mem.mu);
        if (mem.parsed.size() >= kRedrawParsed) mem.parsed.clear();
        mem.parsed.emplace(expr, known);
    }
    const std::vector<ObjectEntry>& entries = *known;
    if (entries.size() == 1) return build_object(entries[0], ctx);
    // VGroup(Line(...), Text(...).next_to(Line(...), DOWN)): the inner ones first, known by their name while this is built
    std::map<std::string, MobPtr> inner;
    BuildCtx c = ctx;
    auto outer = ctx.lookup;
    c.lookup = [&inner, outer](const std::string& id) -> MobPtr {
        auto it = inner.find(id);
        if (it != inner.end()) return it->second;
        if (id.find_first_of("[.") != std::string::npos) {
            std::string base = id.substr(0, id.find_first_of("[."));
            if (inner.count(base)) return object_part([&inner](const std::string& n) -> MobPtr { auto f = inner.find(n); return f == inner.end() ? nullptr : f->second; }, id);
        }
        return outer ? outer(id) : nullptr;
    };
    MobPtr last;
    for (auto& e : entries) {
        last = build_object(e, c);
        inner[e.id] = last;
    }
    return last;
}

// np-style list of numbers: [1, 2, 3], (0, 5, 1), range(-4, 5), range(0, 10, 2)
static std::vector<double> numbers_or_range(const std::string& text) {
    std::string t = trimmed(text);
    if (t.rfind("range(", 0) == 0) {
        auto a = numbers_in(t.substr(5));
        double lo = 0, hi = 0, st = 1;
        if (a.size() == 1) hi = a[0];
        else if (a.size() >= 2) { lo = a[0]; hi = a[1]; if (a.size() >= 3) st = a[2]; }
        std::vector<double> out;
        if (st != 0) for (double x = lo; st > 0 ? x < hi : x > hi; x += st) out.push_back(x);
        return out;
    }
    if (std::vector<double> v; (t.find("np.") != std::string::npos || t.find("numpy.") != std::string::npos) && array_value(t, v)) return v;  // np.arange(0, 7, 2)
    return numbers_in(t);
}

// NumberLine.add_labels({x: label}): a string becomes Tex, a number MathTex(str(n)), anything else is an expression
static void number_line_add_labels(VMobject& line, const std::string& dict_text, BuildCtx& ctx, const Vec3* direction, double buff, double font_size,
                                   int cls) {
    NumberLineOptions o = number_line_options(line);
    if (cls < 0) cls = o.number_style.mob_class;  // label_constructor (the line's when none is given)
    Vec3 dir = direction ? *direction : o.label_direction;
    if (buff < 0) buff = o.line_to_number_buff;
    if (font_size <= 0) font_size = o.font_size;
    std::vector<std::pair<double, std::string>> items;  // in the order of the dict
    auto put = [&](const std::string& k, const std::string& v) {
        double x = eval_number_text(trimmed(k));
        for (auto& it : items) if (it.first == x) { it.second = trimmed(v); return; }
        items.push_back({x, trimmed(v)});
    };
    std::string text = trimmed(dict_text);
    if (text.rfind("dict(", 0) == 0 && text.back() == ')') text = trimmed(text.substr(5, text.size() - 6));
    if (!text.empty() && text[0] == '{') {
        for (auto& part : top_level_split(text.substr(1, text.rfind('}') - 1))) {
            int depth = 0;  // key: value (the first colon outside brackets and strings)
            for (size_t i = 0; i < part.size(); ++i) {
                if (part[i] == '"' || part[i] == '\'') { char q = part[i]; for (++i; i < part.size() && part[i] != q; ++i) if (part[i] == '\\') ++i; }
                else if (part[i] == '(' || part[i] == '[' || part[i] == '{') ++depth;
                else if (part[i] == ')' || part[i] == ']' || part[i] == '}') --depth;
                else if (part[i] == ':' && depth == 0) { put(part.substr(0, i), part.substr(i + 1)); break; }
            }
        }
    } else for (auto& [k, v] : vdict_pairs(text)) put(k, v);  // dict([(x, label), ...]), dict(zip(xs, labels))
    auto labels = VGroup();
    labels->attrs["is_labels"] = 1;
    for (auto& [x, val] : items) {
        std::string t = trimmed(val), s;
        char* end = nullptr;
        std::strtod(t.c_str(), &end);
        MobPtr label;
        if (py_string(t, s)) label = label_by_class(s, cls == 0 ? 1 : cls, font_size);  // a string: Tex when label_constructor is MathTex
        else if (!t.empty() && end && *end == 0) label = label_by_class(t, cls, font_size);
        else if (t.find('(') != std::string::npos) label = built_from_expression(t, ctx);
        else if (ctx.lookup && (label = ctx.lookup(t))) {}
        else label = Tex({t}, font_size);
        // label.font_size = font_size, also for a mobject that was given: the setters of Text and of MathTex / Tex scale it
        if (const bool text = label->attrs.count("text_initial_height") != 0; text || label->attrs.count("tex_initial_height")) {
            double ih = label->attrs[text ? "text_initial_height" : "tex_initial_height"], h = label->height();
            double now = ih > 0 ? h / ih * (text ? label->attrs["text_font_size"] : 960.0) : 0;
            if (now > 0 && std::abs(now - font_size) > 1e-12) label->scale(font_size / now);
        }
        Vec3 point = number_to_point(line, x);
        label->shift(point - label->get_critical_point(dir * -1.0) + dir * buff);  // next_to(point, direction, buff)
        labels->add(label);
    }
    line.add(labels);
}

// ---- MovingCamera.auto_zoom (moving_camera.py:187-290)
struct AutoZoom { double x = 0, y = 0, size = 1, margin = 0; bool by_width = true; };
// the objects: Mobject.__iter__ gives the mobject itself (when it has points) and then its submobjects
static std::vector<MobPtr> auto_zoom_list(const ParamReader& p, BuildCtx& c) {
    std::vector<MobPtr> ms;
    for (auto& id : p.strings("mobjects")) if (auto m = c.lookup(id)) ms.push_back(m);
    if (ms.empty()) if (auto g = c.lookup(p.s("mobjects"))) {
        if (!g->points.empty()) ms.push_back(g);
        for (auto& m : g->submobjects) ms.push_back(m);
    }
    return ms;
}
static AutoZoom auto_zoom_target(const VMobject& frame, const std::vector<MobPtr>& ms, bool only_in_frame, double margin) {
    double x0 = 0, x1 = 1, y0 = 0, y1 = 1;
    bool found = false;
    Vec3 fc = frame.get_center();
    double fw = frame.width(), fh = frame.height();
    for (auto& m : ms) {
        if (m.get() == &frame) continue;
        double l = m->get_critical_point(LEFT).x, r = m->get_critical_point(RIGHT).x;
        double u = m->get_critical_point(UP).y, d = m->get_critical_point(DOWN).y;
        // Camera.is_in_frame
        if (only_in_frame && (r < fc.x - fw / 2 || d > fc.y + fh / 2 || l > fc.x + fw / 2 || u < fc.y - fh / 2)) continue;
        if (!found) { x0 = l; x1 = r; y0 = d; y1 = u; found = true; }
        else { x0 = std::min(x0, l); x1 = std::max(x1, r); y0 = std::min(y0, d); y1 = std::max(y1, u); }
    }
    if (!found) throw std::runtime_error("Could not determine bounding box of the mobjects given to 'auto_zoom'.");
    AutoZoom z;
    double w = std::abs(x0 - x1), h = std::abs(y1 - y0);
    z.x = (x0 + x1) / 2; z.y = (y0 + y1) / 2; z.margin = margin;
    z.by_width = w / fw > h / fh;
    z.size = z.by_width ? w : h;
    return z;
}
static void auto_zoom_apply(VMobject& t, const AutoZoom& z) {
    Vec3 at = t.get_center();
    t.shift(Vec3{z.x - at.x, z.y - at.y, 0});
    rescale_to_fit(t, z.size + z.margin, z.by_width ? 0 : 1, false);
}

static std::vector<MethodDef> native_methods() {
    std::vector<MethodDef> v;
    auto other = [](BuildCtx& c, const ParamReader& p, const char* n) { return c.lookup(p.s(n)); };

    // ---- moving
    {
        auto more = P("more_vectors", PK::StringList, json::array(), "shift(*vectors): the further vectors, added to the first");
        more.positional = more.variadic = more.raw = true;
        v.push_back(Mth("shift", {pos(Pv("vector", V(RIGHT))), more}, [](VMobject& t, auto& p, BuildCtx& c) {
            Vec3 total = p.vec("vector");
            for (auto& item : p.strings("more_vectors")) {  // shift(UP, RIGHT) moves by UP + RIGHT
                json j;
                if (!python_value(live_values(item, c, &t, ""), true, j) || !j.is_array() || j.size() < 3) throw std::runtime_error("shift: cannot read the vector " + item);
                total = total + Vec3(j[0].get<double>(), j[1].get<double>(), j[2].get<double>());
            }
            t.shift(total);
        }));
    }
    {
        auto pt = Pmp("point"); pt.required = false;  // the editor's name; Manim's is point_or_mobject
        auto pom = Pmp("point_or_mobject"); pom.required = false; pom.positional = false;
        v.push_back(Mth("move_to", {pos(pt), Pv("aligned_edge", V(ORIGIN)), Pv("coor_mask", V(Vec3{1, 1, 1}))},
                        [](VMobject& t, auto& p, BuildCtx& c) {  // a point, or another mobject (its centre or that edge)
                            Vec3 edge = p.vec("aligned_edge", ORIGIN), mask = p.vec("coor_mask", Vec3{1, 1, 1}), at = ORIGIN;
                            const char* name = !p.is_set("point") && p.is_set("point_or_mobject") ? "point_or_mobject" : "point";
                            auto& r = p.raw(name);
                            if (r.is_string()) {
                                auto m = c.lookup(r.template get<std::string>());
                                if (!m) return;
                                at = m->get_critical_point(edge);
                            } else if (r.is_array()) at = p.vec(name);
                            Vec3 d = at - t.get_critical_point(edge);
                            t.shift({d.x * mask.x, d.y * mask.y, d.z * mask.z});
                        }));
        v.back().params.push_back(pom);
    }
    {
        auto sub = Pm("submobject_to_align", false); sub.required = false;
        v.push_back(Mth("next_to", {pos(Pmp("mobject_or_point")), pos(Pv("direction", V(RIGHT))), pos(Pf("buff", 0.25, 0, 2)),
                                    Pv("aligned_edge", V(ORIGIN)), sub, Pi("index_of_submobject_to_align", nullptr, -50, 50),
                                    Pv("coor_mask", V(Vec3{1, 1, 1}))},
                        [other](VMobject& t, auto& p, BuildCtx& c) {
                            Vec3 dir = p.vec("direction"), edge = p.vec("aligned_edge", ORIGIN), mask = p.vec("coor_mask", Vec3{1, 1, 1}), target;
                            bool has_index = p.is_set("index_of_submobject_to_align");
                            int index = p.i("index_of_submobject_to_align", 0);
                            auto sub_at = [&](VMobject& m) -> VMobject* { return mob_item(m, index, "next_to"); };  // mob[index]
                            if (p.raw("mobject_or_point").is_array()) target = p.vec("mobject_or_point");
                            else if (auto o = other(c, p, "mobject_or_point")) target = (has_index ? sub_at(*o) : o.get())->get_critical_point(edge + dir);
                            else return;
                            VMobject* aligner = &t;
                            if (auto s = p.is_set("submobject_to_align") ? other(c, p, "submobject_to_align") : nullptr) aligner = s.get();
                            else if (has_index) aligner = sub_at(t);
                            Vec3 d = target - aligner->get_critical_point(edge - dir) + dir * p.f("buff");
                            t.shift({d.x * mask.x, d.y * mask.y, d.z * mask.z});
                        }));
    }
    v.push_back(Mth("to_edge", {pos(Pv("edge", V(LEFT))), pos(Pf("buff", 0.5, 0, 2))},
                    [](VMobject& t, auto& p, auto&) { t.to_edge(p.vec("edge"), p.f("buff")); }));
    v.push_back(Mth("to_corner", {pos(Pv("corner", V(DL))), pos(Pf("buff", 0.5, 0, 2))},
                    [](VMobject& t, auto& p, auto&) { t.to_edge(p.vec("corner"), p.f("buff")); },
                    "mobject.to_corner(corner, buff) - move to a corner of the frame."));
    v.push_back(Mth("align_to", {pos(Pmp("mobject_or_point")), pos(Pv("direction", V(ORIGIN)))},
                    [other](VMobject& t, auto& p, BuildCtx& c) {
                        Vec3 dir = p.vec("direction"), target;
                        if (p.raw("mobject_or_point").is_array()) target = p.vec("mobject_or_point");
                        else if (auto o = other(c, p, "mobject_or_point")) target = o->get_critical_point(dir);
                        else return;
                        for (int dim = 0; dim < 3; ++dim)
                            if (coord(dir, dim) != 0) set_coord(t, coord(target, dim), dim, dir);
                    },
                    "mobject.align_to(other, direction) - line up one side (UP = top edges, LEFT = left edges...)."));
    v.push_back(Mth("center", {}, [](VMobject& t, auto&, auto&) { t.move_to(ORIGIN); }, "mobject.center() - move to the origin."));
    v.push_back(Mth("apply_to_family", {pos(P("func", PK::Python, "lambda m: m.set_color(RED)", "a Python lambda mobject -> method calls on it"))},
                    [](VMobject& t, auto& p, BuildCtx& c) {  // mobject.py:1367: func(mob) for every family member with points
                        const std::string f = p.s("func");
                        size_t at = f.find("lambda"), colon = f.find(':');
                        std::string name = at == std::string::npos || colon == std::string::npos || colon < at ? "" : trimmed(f.substr(at + 6, colon - at - 6));
                        std::string body = name.empty() ? "" : trimmed(f.substr(colon + 1));
                        if (name.empty() || body.compare(0, name.size() + 1, name + ".") != 0)
                            throw std::runtime_error("apply_to_family: func must be a lambda that calls methods of its argument, e.g. lambda m: m.set_color(RED)");
                        for (auto* m : t.family_with_points()) apply_method_chain(*m, body.substr(name.size() + 1), c, name);
                    }, "mobject.apply_to_family(lambda m: m.set_color(RED)) - the calls on every member that has points."));
    v.push_back(Mth("set_coord", {pos(Pf("value", 0.0, -8, 8)),
 pos(Pi("dim", 0, 0, 2)), pos(Pv("direction", V(ORIGIN)))},
                    [](VMobject& t, auto& p, auto&) { set_coord(t, p.f("value"), (int)p.i("dim"), p.vec("direction", ORIGIN)); },
                    "mobject.set_coord(value, dim, direction) - set one coordinate of the centre (or of a side)."));
    v.push_back(Mth("rescale_to_fit", {pos(Pf("length", 2.0, 0.01, 14)), pos(Pi("dim", 0, 0, 2)), pos(P("stretch", PK::Bool, false)), Pv("about_edge", nullptr),
                                       Pv("about_point", nullptr)},
                    [](VMobject& t, auto& p, auto&) { rescale_to_fit(t, p.f("length"), (int)p.i("dim"), p.b("stretch"), p); },
                    "mobject.rescale_to_fit(length, dim, stretch) - scale (or stretch) to a size along one axis."));
    for (int dim = 0; dim < 2; ++dim) {
        std::string axis = dim == 0 ? "x" : "y";

        v.push_back(Mth("set_" + axis, {pos(Pf(axis, 0.0, -8, 8)), Pv("direction", V(ORIGIN))},
                        [dim, axis](VMobject& t, auto& p, auto&) { set_coord(t, p.f(axis), dim, p.vec("direction", ORIGIN)); },
                        "mobject.set_" + axis + "(value) - set the " + axis + " coordinate of the centre."));
    }

    // ---- size and orientation
    v.push_back(Mth("scale", {pos(Pf("scale_factor", 2.0, 0, 5)), pos(P("scale_stroke", PK::Bool, false, "scale the stroke widths too")), Pv("about_point", nullptr),
                              Pv("about_edge", V(ORIGIN)), P("scale_tips", PK::Bool, false, "Arrow.scale: also scale the tips")},
                    [](VMobject& t, auto& p, auto&) {
                        if (p.b("scale_stroke"))  // VMobject.scale(scale_stroke=True): every member's widths times |factor|, before the scaling
                            for (auto* m : t.family()) { m->stroke_width *= std::abs(p.f("scale_factor")); m->background_stroke_width *= std::abs(p.f("scale_factor")); }
                        if (t.attrs.count("arrow")) {  // Arrow.scale keeps the tips and re-limits the stroke width
                            Vec3 at = p.is_set("about_point") ? p.vec("about_point") : ORIGIN;
                            arrow_scale(t, p.f("scale_factor"), p.is_set("about_point") ? &at : nullptr, p.vec("about_edge", ORIGIN), p.b("scale_tips"));
                        } else t.scale(p.f("scale_factor"), about(t, p));
                    }));
    v.push_back(Mth("rotate", {pos(Pa("angle", PI / 2)), Pv("axis", V(OUT)), Pv("about_point", nullptr), Pv("about_edge", nullptr)},
                    [](VMobject& t, auto& p, auto&) { t.rotate(p.f("angle"), p.vec("axis", OUT), about(t, p)); }));
    v.push_back(Mth("rotate_about_origin", {pos(Pa("angle", PI / 2)), Pv("axis", V(OUT))},
                    [](VMobject& t, auto& p, auto&) { t.rotate(p.f("angle"), p.vec("axis", OUT), ORIGIN); }));
    v.push_back(Mth("flip", {pos(Pv("axis", V(UP))), Pv("about_point", nullptr), Pv("about_edge", nullptr)},
                    [](VMobject& t, auto& p, auto&) { t.rotate(PI, p.vec("axis"), about(t, p)); }));
    v.push_back(Mth("stretch", {pos(Pf("factor", 2.0, 0, 5)), pos(Pi("dim", 0, 0, 2)), Pv("about_point", nullptr), Pv("about_edge", nullptr)},
                    [](VMobject& t, auto& p, auto&) {
                        if (!p.is_set("about_point") && !p.is_set("about_edge")) { t.stretch(p.f("factor"), p.i("dim")); return; }
                        Vec3 q = about(t, p);  // apply_points_function_about_point: the coordinate grows away from the point
                        int dim = p.i("dim");
                        double f = p.f("factor");
                        t.apply_points([&](const Vec3& pt) {
                            Vec3 r = pt;
                            double& c = dim == 0 ? r.x : dim == 1 ? r.y : r.z;
                            c = coord(q, dim) + f * (c - coord(q, dim));
                            return r;
                        });
                    }));
    struct Fit { const char* name; const char* param; int dim; bool stretch; };
    for (Fit f : {Fit{"scale_to_fit_width", "width", 0, false}, Fit{"scale_to_fit_height", "height", 1, false},
                  Fit{"stretch_to_fit_width", "width", 0, true}, Fit{"stretch_to_fit_height", "height", 1, true}}) {
        std::string pn = f.param;
        v.push_back(Mth(f.name, {pos(Pf(pn, 2.0, 0.01, 14)), Pv("about_edge", nullptr), Pv("about_point", nullptr)},
                        [f, pn](VMobject& t, auto& p, auto&) { rescale_to_fit(t, p.f(pn), f.dim, f.stretch, p); }));
    }
    // Mobject.__getattr__: set_width(5) is `mob.width = 5`, whose setter is scale_to_fit_width
    for (Fit f : {Fit{"set_width", "width", 0, false}, Fit{"set_height", "height", 1, false}, Fit{"set_depth", "depth", 2, false}}) {
        std::string pn = f.param;
        v.push_back(Mth(f.name, {pos(Pf(pn, 2.0, 0.01, 14))}, [f, pn](VMobject& t, auto& p, auto&) { rescale_to_fit(t, p.f(pn), f.dim, false); },
                        std::string("mobject.") + f.name + "(value): the same as scale_to_fit_" + pn + "(value)."));
    }
    v.push_back(Mth("scale_to_fit_depth", {pos(Pf("depth", 2.0, 0.01, 14)), Pv("about_edge", nullptr), Pv("about_point", nullptr)},
                    [](VMobject& t, auto& p, auto&) { rescale_to_fit(t, p.f("depth"), 2, false, p); }));
    v.push_back(Mth("stretch_to_fit_depth", {pos(Pf("depth", 2.0, 0.01, 14)), Pv("about_edge", nullptr), Pv("about_point", nullptr)},
                    [](VMobject& t, auto& p, auto&) { rescale_to_fit(t, p.f("depth"), 2, true, p); }));
    v.push_back(Mth("set", {Pf("width", nullptr, 0.01, 30), Pf("height", nullptr, 0.01, 30), Pf("depth", nullptr, 0.01, 30), Pf("font_size", nullptr, 0.01, 1000),
                            [] { auto d = Pm("target"); d.positional = d.required = false; d.help = "mob.target = other: what MoveToTarget goes to"; return d; }(),
                            [] { auto d = Pm("saved_state"); d.positional = d.required = false; d.help = "mob.saved_state = other: what Restore goes to"; return d; }(),
                            P("extra_kwargs", PK::Python, "", "other attributes (numbers, True / False): what mob.name = value does")},
                    [other](VMobject& t, auto& p, BuildCtx& c) {  // the width / height setters: scale_to_fit_...
                        // setattr: the attribute is the other object itself, not a copy
                        if (p.is_set("target")) { if (auto o = other(c, p, "target")) t.target = o; else throw std::runtime_error("set(target=...): there is no object named '" + p.s("target") + "'"); }
                        if (p.is_set("saved_state")) { if (auto o = other(c, p, "saved_state")) t.saved_state = o; else throw std::runtime_error("set(saved_state=...): there is no object named '" + p.s("saved_state") + "'"); }
                        if (p.is_set("width")) rescale_to_fit(t, p.f("width"), 0, false);
                        if (p.is_set("height")) rescale_to_fit(t, p.f("height"), 1, false);
                        if (p.is_set("depth")) rescale_to_fit(t, p.f("depth"), 2, false);  // the depth setter: scale_to_fit_depth
                        if (p.is_set("font_size")) {

                            // DecimalNumber.font_size setter: scale(font_val / self.font_size), font_size = height / initial_height * _font_size
                            // Text / MarkupText: height / initial_height / 0.05 * 2.4 * _font_size / 48; MathTex / Tex: height / initial_height / (1 / 960)
                            const bool text = t.attrs.count("text_initial_height") != 0, tex = t.attrs.count("tex_initial_height") != 0;
                            if (!text && !tex && (!t.attrs.count("initial_height") || !t.attrs.count("number")))
                                throw std::runtime_error("set(font_size=...) needs a DecimalNumber, Integer, Text, MarkupText, MathTex or Tex");
                            if (p.f("font_size") <= 0) throw std::runtime_error("font_size must be greater than 0.");
                            double ih = text ? t.attrs["text_initial_height"] : tex ? t.attrs["tex_initial_height"] : t.attrs["initial_height"], h = t.height();
                            double unit = text ? t.attrs["text_font_size"] : tex ? 960.0 : t.attrs["font_size"];
                            if (h > 0 && ih > 0) t.scale(p.f("font_size") / (h / ih * unit));
                        }
                        for (auto& item : top_level_split(p.s("extra_kwargs"))) {  // state a script keeps on the mobject
                            size_t eq = item.find('=');
                            double value = 0;
                            if (eq == std::string::npos) continue;
                            std::string name = item.substr(0, eq);
                            name.erase(0, name.find_first_not_of(" \t\n"));
                            name.erase(name.find_last_not_of(" \t\n") + 1);
                            std::string text = item.substr(eq + 1);
                            text.erase(0, text.find_first_not_of(" \t\n"));
                            text.erase(text.find_last_not_of(" \t\n") + 1);
                            // attributes that are real state of the mobject (setattr runs the property setters)
                            if (name == "fill_color" || name == "stroke_color" || name == "color") {
                                std::string c = text;
                                if (c.size() > 1 && (c[0] == '"' || c[0] == '\'')) c = c.substr(1, c.size() - 2);
                                Color col = parse_color(c);
                                for (auto* x : t.family()) {
                                    if (name != "stroke_color") { x->fill_color = col; x->fill_gradient.clear(); }
                                    if (name != "fill_color") { x->stroke_color = col; x->stroke_gradient.clear(); }
                                }
                                continue;
                            }
                            if (name == "submobjects" && text.size() > 1 && text[0] == '[' && text.back() == ']') {  // the list itself: [g[2], g[0], dot.copy()]
                                std::vector<MobPtr> members;
                                for (auto& part : top_level_split(text.substr(1, text.size() - 2))) {
                                    std::string id = trimmed(part);
                                    const bool copy = id.size() > 7 && id.compare(id.size() - 7, 7, ".copy()") == 0;
                                    if (id.empty()) continue;
                                    auto m = c.lookup ? c.lookup(copy ? id.substr(0, id.size() - 7) : id) : nullptr;
                                    if (!m) throw std::runtime_error("set(submobjects=...): there is no object named '" + id + "'");
                                    members.push_back(copy ? m->copy() : m);
                                }
                                t.submobjects = members;
                                t.dict_keys.clear();
                                continue;
                            }
                            if (name == "joint_type") { t.joint_type = joint_type_of(text); continue; }  // (this mobject only: a plain attribute)
                            if (name == "cap_style") { t.cap_style = cap_style_of(text); continue; }
                            // (fill_opacity and stroke_opacity are plain attributes in Manim: the camera reads the rgba rows, nothing changes)
                            if (number_value(text, value) && (name == "z_index" || name == "stroke_width")) {
                                for (auto* x : t.family()) {
                                    if (name == "z_index") x->z_index = value;
                                    else x->stroke_width = value;
                                }
                                continue;
                            }
                            if (t.attrs.count("ln_arc") && (name == "start" || name == "end")) {  // Line.start / Line.end, for generate_points()
                                Vec3 at = Lambda("lambda t: " + text).point(0);
                                const char* keys = name == "start" ? "sxsysz" : "exeyez";
                                for (int k = 0; k < 3; ++k) t.attrs[std::string("ln_") + keys[2 * k] + keys[2 * k + 1]] = k == 0 ? at.x : k == 1 ? at.y : at.z;
                                continue;
                            }
                            if (std::vector<double> list; !number_value(text, value)) {  // an array of numbers: a velocity, a position
                                if (Vec3 at; !number_list(text, list) && point_value(text, at)) list = {at.x, at.y, at.z};
                                if (list.empty()) throw std::runtime_error("set(" + name + "=...): only numbers, True / False and arrays of numbers are kept");
                                t.attrs.erase("@" + name);
                                t.attrs["@" + name + ":n"] = (double)list.size();
                                for (size_t k = 0; k < list.size(); ++k) t.attrs["@" + name + ":" + std::to_string(k)] = list[k];
                                continue;
                            }
                            t.attrs.erase("@" + name + ":n");
                            if (t.attrs.count("ln_arc") && (name == "buff" || name == "path_arc")) { t.attrs[name == "buff" ? "ln_buff" : "ln_arc"] = value; continue; }
                            t.attrs["@" + name] = value;
                        }
                    }, "mobject.set(width=...) or (height=...): scales it to that size. Any other name is kept as an attribute."));
    // Mobject.replace(mobject, dim_to_match=0, stretch=False): scale (or stretch both sizes) to the other, then move to its centre
    auto replace_with = [](VMobject& t, const VMobject& o, int dim, bool stretch) {
        if (stretch) {  // stretch_to_fit_width(mobject.width) / height: the properties (a VectorizedPoint has 0.01)
            rescale_to_fit(t, o.width(), 0, true);
            rescale_to_fit(t, o.height(), 1, true);
        } else {
            rescale_to_fit(t, length_over_dim(o, dim), dim, false);
        }
        t.shift(o.get_center() - t.get_center());
    };
    v.push_back(Mth("replace", {pos(Pm("mobject")), pos(Pi("dim_to_match", 0, 0, 2)), pos(P("stretch", PK::Bool, false))},
                    [other, replace_with](VMobject& t, auto& p, BuildCtx& c) {
                        auto o = other(c, p, "mobject");
                        if (o) replace_with(t, *o, p.i("dim_to_match"), p.b("stretch"));
                    },
                    "mobject.replace(other): scale to the size of the other object (stretch=True: both sizes) and move to its centre."));
    v.push_back(Mth("surround", {pos(Pm("mobject")), pos(Pi("dim_to_match", 0, 0, 1)), pos(P("stretch", PK::Bool, false)),
                                 pos(Pf("buff", nullptr, 0, 2, "0.25")), Pf("buffer_factor", nullptr, 0, 5, "Circle.surround: scales the circle by this factor (1.2)")},
                    [other, replace_with](VMobject& t, auto& p, BuildCtx& c) {
                        auto o = other(c, p, "mobject");
                        if (!o) return;
                        int dim = p.i("dim_to_match");
                        replace_with(t, *o, dim, p.b("stretch"));
                        static const std::set<std::string> circles = {"Circle", "Dot", "AnnotationDot", "LabeledDot", "Ellipse", "Annulus"};
                        if (circles.count(t.type_name)) {  // Circle.surround: width = hypot(width, height), then buffer_factor
                            rescale_to_fit(t, std::hypot(o->width(), o->height()), 0, false);
                            // Circle.surround(mobject, dim_to_match, stretch, buffer_factor): its fourth argument is the factor
                            t.scale(p.is_set("buffer_factor") ? p.f("buffer_factor") : p.is_set("buff") ? p.f("buff") : 1.2);
                            return;

                        }
                        double len = length_over_dim(*o, dim);
                        double buff = p.is_set("buff") ? p.f("buff") : 0.25;
                        if (len > 1e-12) { if (t.attrs.count("arrow")) arrow_scale(t, (len + buff) / len); else t.scale((len + buff) / len); }
                    },
                    "mobject.surround(other) - resize and move so that it encloses the other object."));

    // ---- matching another object
    struct Match { const char* name; int what; };  // 0 width, 1 height, 2 x, 3 y, 4 color, 5 style, 6 depth, 7 z
    for (Match mt : {Match{"match_width", 0}, Match{"match_height", 1}, Match{"match_depth", 6}, Match{"match_x", 2}, Match{"match_y", 3},
                     Match{"match_z", 7}, Match{"match_color", 4}, Match{"match_style", 5}}) {
        std::vector<ParamDef> ps = {pos(Pm(mt.what == 5 ? "vmobject" : "mobject"))};
        if (mt.what == 0 || mt.what == 1 || mt.what == 6)  // match_dim_size(**kwargs) -> rescale_to_fit(stretch, about_point, about_edge)
            for (auto& d : {P("stretch", PK::Bool, false), Pv("about_point", nullptr), Pv("about_edge", nullptr)}) ps.push_back(d);
        if (mt.what == 2 || mt.what == 3 || mt.what == 7) ps.push_back(pos(Pv("direction", V(ORIGIN))));
        if (mt.what == 5) ps.push_back(P("family", PK::Bool, true));  // match_style(vmobject, family=True)
        v.push_back(Mth(mt.name, ps,
                        [other, mt](VMobject& t, auto& p, BuildCtx& c) {
                            auto o = other(c, p, mt.what == 5 ? "vmobject" : "mobject");
                            if (!o) return;
                            switch (mt.what) {
                                case 0: rescale_to_fit(t, length_over_dim(*o, 0), 0, p.b("stretch"), p); break;
                                case 1: rescale_to_fit(t, length_over_dim(*o, 1), 1, p.b("stretch"), p); break;
                                case 6: rescale_to_fit(t, length_over_dim(*o, 2), 2, p.b("stretch"), p); break;
                                case 2: case 3: case 7: {  // match_coord(mobject, dim, direction): set_coord(mobject.get_coord(dim, direction), dim, direction)
                                    int dim = mt.what == 2 ? 0 : mt.what == 3 ? 1 : 2;
                                    Vec3 dir = p.vec("direction", ORIGIN);
                                    set_coord(t, coord(o->get_critical_point(dir), dim), dim, dir);
                                    break;
                                }
                                case 4: t.set_color(o->get_color()); break;
                                case 5: if (p.b("family", true)) t.match_style_family(*o); else t.match_style(*o); break;
                            }
                        }));
    }
    v.push_back(Mth("match_coord", {pos(Pm("mobject")), pos(Pi("dim", 0, 0, 2)), pos(Pv("direction", V(ORIGIN)))},
                    [other](VMobject& t, auto& p, BuildCtx& c) {
                        auto o = other(c, p, "mobject");
                        if (!o) return;
                        int dim = p.i("dim");
                        Vec3 dir = p.vec("direction", ORIGIN);
                        set_coord(t, coord(o->get_critical_point(dir), dim), dim, dir);
                    }, "mobject.match_coord(other, dim, direction)"));
    v.push_back(Mth("match_dim_size", {pos(Pm("mobject")), pos(Pi("dim", 0, 0, 2)), P("stretch", PK::Bool, false), Pv("about_point", nullptr), Pv("about_edge", nullptr)},
                    [other](VMobject& t, auto& p, BuildCtx& c) {
                        auto o = other(c, p, "mobject");
                        if (o) rescale_to_fit(t, length_over_dim(*o, p.i("dim")), p.i("dim"), p.b("stretch"), p);
                    }, "mobject.match_dim_size(other, dim, stretch=False)"));
    v.push_back(Mth("match_points", {pos(Pm("mobject")), P("copy_submobjects", PK::Bool, true)},
                    [other](VMobject& t, auto& p, BuildCtx& c) {  // the families are zipped: only the points are copied
                        auto o = other(c, p, "mobject");
                        if (!o) return;
                        auto a = t.family();
                        auto b = static_cast<const VMobject&>(*o).family();
                        for (size_t k = 0; k < a.size() && k < b.size(); ++k) a[k]->points = b[k]->points;
                    }, "mobject.match_points(other): the points of every family member become those of the other's."));

    // ---- style
    v.push_back(Mth("save_state", {}, [](VMobject& t, auto&, auto&) { t.saved_state = nullptr; t.saved_state = t.copy(); },
                    "mobject.save_state() - remember the object as it is now, for Restore."));
    v.push_back(Mth("restore", {}, [](VMobject& t, auto&, auto&) {
        if (!t.saved_state) throw std::runtime_error("restore() without save_state()");
        t.become_aligned(*t.saved_state);  // Mobject.restore: self.become(self.saved_state)
    }, "mobject.restore() - back to the saved state."));
    {   // ---- PMobject / Mobject1D methods (point_cloud_mobject.py:88-277, 337)
        auto need_cloud = [](VMobject& t, const char* what) { if (!t.point_cloud) throw std::runtime_error(std::string(what) + " is a method of a point cloud (PMobject)"); };
        auto fill_colors = [](VMobject& m) { if (m.point_colors.size() != m.points.size()) m.point_colors.assign(m.points.size(), m.stroke_color); };
        auto members = [](VMobject& t) { std::vector<VMobject*> out; for (auto* m : t.family_with_points()) if (m->point_cloud) out.push_back(m); return out; };
        v.push_back(Mth("add_points", {pos(P("points", PK::PointList, json::array())), pos(P("rgbas", PK::Python, nullptr, "one [r, g, b, a] per point")), pos(P("color", PK::Color, nullptr)), pos(Pf("alpha", 1.0, 0, 1))},
                        [need_cloud, fill_colors](VMobject& t, auto& p, auto&) {
            need_cloud(t, "add_points");
            auto pts = p.points("points");
            fill_colors(t);
            Color c = p.is_set("color") ? p.color("color") : t.stroke_color;
            c.a = p.f("alpha", 1.0);
            if (p.is_set("rgbas")) {  // rgbas: an N x 4 array, one row per point (else "points and rgbas must have same length")
                std::vector<double> nums;
                std::function<void(const json&)> flat = [&](const json& v) {
                    if (v.is_array()) for (auto& e : v) flat(e);
                    else if (v.is_number()) nums.push_back(v.template get<double>());
                    else if (v.is_string()) {
                        const std::string text = v.template get<std::string>();
                        const size_t before = nums.size();
                        try {  // the numbers between the brackets and commas may be computed: [i / 20, 0, 1 - i / 20, 1]
                            std::string item;
                            int inside = 0;
                            for (char ch : text) {
                                inside += ch == '('; inside -= ch == ')';
                                if (inside == 0 && (ch == '[' || ch == ']' || ch == ',')) {
                                    if (item.find_first_not_of(" \t\n") != std::string::npos) nums.push_back(eval_number_text(item));
                                    item.clear();
                                } else item += ch;
                            }
                            if (item.find_first_not_of(" \t\n") != std::string::npos) nums.push_back(eval_number_text(item));
                            return;
                        } catch (std::exception&) { nums.resize(before); }
                        for (size_t i = 0; i < text.size();) {
                            if (std::isdigit((unsigned char)text[i]) || ((text[i] == '.' || text[i] == '-') && i + 1 < text.size() && (std::isdigit((unsigned char)text[i + 1]) || text[i + 1] == '.'))) {
                                size_t used = 0;
                                try { nums.push_back(std::stod(text.substr(i), &used)); } catch (std::exception&) { used = 1; }
                                i += std::max<size_t>(used, 1);
                            } else if (std::isalpha((unsigned char)text[i]) || text[i] == '_') { while (i < text.size() && (std::isalnum((unsigned char)text[i]) || text[i] == '_')) ++i; }
                            else ++i;
                        }
                    }
                };
                flat(p.raw("rgbas"));
                if (nums.size() != pts.size() * 4) throw std::runtime_error("points and rgbas must have same length");
                for (size_t i = 0; i < pts.size(); ++i) { t.points.push_back(pts[i]); t.point_colors.push_back(Color{nums[4 * i], nums[4 * i + 1], nums[4 * i + 2], nums[4 * i + 3]}); }
                return;
            }
            for (auto& q : pts) { t.points.push_back(q); t.point_colors.push_back(c); }
        }, "pmobject.add_points(points, color=None, alpha=1)."));
        v.push_back(Mth("set_stroke_width", {pos(Pf("width", 4.0, 0, 20)), P("family", PK::Bool, true)}, [members](VMobject& t, auto& p, auto&) {
            if (!t.point_cloud) { for (auto* m : t.family()) m->stroke_width = p.f("width", 4.0); return; }  // (only a point cloud has this method in Manim)
            if (p.b("family", true)) for (auto* m : members(t)) m->stroke_width = p.f("width", 4.0);
            else t.stroke_width = p.f("width", 4.0);
        }, "pmobject.set_stroke_width(width): the size in pixels of every point."));
        v.push_back(Mth("thin_out", {pos(Pi("factor", 5, 1, 1000))}, [need_cloud, fill_colors, members](VMobject& t, auto& p, auto&) {
            need_cloud(t, "thin_out");
            int factor = p.i("factor", 5);
            if (factor == 0) throw std::runtime_error("arange: step must not be zero");
            for (auto* m : members(t)) {  // arr[np.arange(0, n, factor)], for the points and the colours
                fill_colors(*m);
                std::vector<Vec3> pts; std::vector<Color> cols;
                for (size_t i = 0; i < m->points.size(); i += (size_t)std::abs(factor)) { pts.push_back(m->points[i]); cols.push_back(m->point_colors[i]); }
                m->points = pts; m->point_colors = cols;
            }
        }, "pmobject.thin_out(factor=5): keeps every factor-th point."));
        auto fn_value = [](const Lambda& f, const Vec3& q) { return f.call({ExprValue{q, true, false}}); };
        v.push_back(Mth("sort_points", {pos(P("function", PK::Python, "lambda p: p[0]"))}, [need_cloud, fill_colors, members, fn_value](VMobject& t, auto& p, auto&) {
            need_cloud(t, "sort_points");
            Lambda f(p.s("function", "lambda p: p[0]"));
            for (auto* m : members(t)) {
                fill_colors(*m);
                std::vector<size_t> idx(m->points.size());
                std::vector<double> key(m->points.size());
                for (size_t i = 0; i < idx.size(); ++i) { idx[i] = i; key[i] = fn_value(f, m->points[i]).num(); }
                std::stable_sort(idx.begin(), idx.end(), [&](size_t a, size_t b) { return key[a] < key[b]; });
                std::vector<Vec3> pts; std::vector<Color> cols;
                for (size_t i : idx) { pts.push_back(m->points[i]); cols.push_back(m->point_colors[i]); }
                m->points = pts; m->point_colors = cols;
            }
        }, "pmobject.sort_points(function=lambda p: p[0]): the points sorted by the function."));
        v.push_back(Mth("filter_out", {pos(P("condition", PK::Python, "lambda p: p[0] > 0"))}, [need_cloud, fill_colors, members, fn_value](VMobject& t, auto& p, auto&) {
            need_cloud(t, "filter_out");
            Lambda f(p.s("condition"));
            for (auto* m : members(t)) {  // the points for which the condition holds are removed
                fill_colors(*m);
                std::vector<Vec3> pts; std::vector<Color> cols;
                for (size_t i = 0; i < m->points.size(); ++i)
                    if (!(fn_value(f, m->points[i]).num() != 0)) { pts.push_back(m->points[i]); cols.push_back(m->point_colors[i]); }
                m->points = pts; m->point_colors = cols;
            }
        }, "pmobject.filter_out(lambda p: condition): removes the points for which it is true."));
        v.push_back(Mth("add_line", {pos(Pv("start", V(ORIGIN))), pos(Pv("end", V(RIGHT))), P("color", PK::Color, nullptr)},
                        [need_cloud, fill_colors](VMobject& t, auto& p, auto&) {
            need_cloud(t, "add_line");
            Vec3 a = p.vec("start"), b = p.vec("end");
            double density = t.attrs.count("density") ? t.attrs["density"] : 10.0, length = (b - a).norm();
            std::vector<Vec3> pts;
            if (length == 0) pts = {a};
            else {
                double eps = (1.0 / density) / length;  // np.arange(0, 1, epsilon)
                long n = (long)std::ceil(1.0 / eps);
                for (long i = 0; i < n; ++i) pts.push_back(a * (1 - i * eps) + b * (i * eps));  // interpolate(start, end, t)
            }
            fill_colors(t);
            Color c = p.is_set("color") ? p.color("color") : t.stroke_color;
            for (auto& q : pts) { t.points.push_back(q); t.point_colors.push_back(c); }
        }, "mobject1d.add_line(start, end, color=None): points along the line."));
        v.push_back(Mth("ingest_submobjects", {}, [fill_colors](VMobject& t, auto&, auto&) {
            // PMobject.ingest_submobjects (point_cloud_mobject.py:199): the points and rgbas of the whole family become its own
            std::vector<Vec3> pts; std::vector<Color> cols;
            for (auto* m : t.family()) {
                if (!m->points.empty() && !m->point_cloud) throw std::runtime_error("ingest_submobjects: every part must be a point cloud");
                fill_colors(*m);
                for (size_t i = 0; i < m->points.size(); ++i) { Color k = m->point_colors[i]; k.a *= m->stroke_opacity; pts.push_back(m->points[i]); cols.push_back(k); }
            }
            t.points = pts; t.point_colors = cols; t.stroke_opacity = 1; t.point_cloud = true;
            t.submobjects.clear();
        }, "pmobject.ingest_submobjects(): the points of every submobject become points of this one; the submobjects go."));
        v.push_back(Mth("match_colors", {pos(Pm("mobject"))}, [need_cloud, fill_colors, other](VMobject& t, auto& p, BuildCtx& c) {
            // PMobject.match_colors (point_cloud_mobject.py:158): Mobject.align_data(self, mobject), then self.rgbas = mobject.rgbas
            need_cloud(t, "match_colors");
            auto o = other(c, p, "mobject");
            if (!o || !o->point_cloud) throw std::runtime_error("match_colors needs another point cloud");
            fill_colors(t); fill_colors(*o);
            VMobject& small = t.points.size() < o->points.size() ? t : *o;  // align_points_with_larger: stretch_array_to_length
            const size_t n = std::max(t.points.size(), o->points.size()), k = small.points.size();
            if (k != n && k > 0) {
                std::vector<Vec3> pts(n); std::vector<Color> cols(n);
                for (size_t i = 0; i < n; ++i) { size_t j = (size_t)((double)i / (double)n * (double)k); pts[i] = small.points[j]; cols[i] = small.point_colors[j]; }
                small.points = pts; small.point_colors = cols;
            }
            t.point_colors = o->point_colors;
        }, "pmobject.match_colors(other): the colour of every point of the other point cloud."));
    }
    v.push_back(Mth("add_display_frame", {Pf("buff", 0.0, 0, 2), Pf("stroke_width", 3.0, 0, 20), P("stroke_color", PK::Color, "#FFFFFF")},
                    [](VMobject& t, auto& p, auto&) {
        // ImageMobjectFromCamera.add_display_frame (image_mobject.py:337): SurroundingRectangle(self, stroke_width=3, stroke_color=WHITE, buff=0)
        if (t.type_name != "ImageMobjectFromCamera") throw std::runtime_error("add_display_frame is a method of ImageMobjectFromCamera");
        auto border = SurroundingRectangle(t, p.f("buff", 0.0));
        border->set_stroke(p.color("stroke_color", Color{1, 1, 1, 1}), p.f("stroke_width", 3.0));
        t.add(border);
    }, "image.add_display_frame(): a white border around the picture (ImageMobjectFromCamera)."));
    v.push_back(Mth("set_resampling_algorithm", {pos(P("resampling_algorithm", PK::Python, "RESAMPLING_ALGORITHMS['nearest']", "an int of PIL's Resampling, or RESAMPLING_ALGORITHMS['bicubic']")) },
                    [](VMobject& t, auto& p, auto&) {
        if (t.type_name != "ImageMobject" && t.type_name != "ImageMobjectFromCamera") throw std::runtime_error("set_resampling_algorithm: only an ImageMobject has a resampling algorithm");
        int value = resampling_value(p.raw("resampling_algorithm"));
        t.attrs["resampling_algorithm"] = value;
    }, "image.set_resampling_algorithm(RESAMPLING_ALGORITHMS['nearest']): how the image is scaled when it is drawn."));
    v.push_back(Mth("update", {pos(Pf("dt", 0.0, 0, 10)), P("recursive", PK::Bool, true)}, [](VMobject& t, auto& p, auto&) {
        // Mobject.update (mobject.py:1050): the updaters once with dt (nothing while updating is suspended)
        double dt = p.f("dt", 0);
        bool recursive = p.b("recursive", true);
        std::function<void(VMobject&)> run = [&](VMobject& m) {
            if (m.updating_suspended) return;
            auto fs = m.updaters;
            for (auto& f : fs) (*f)(m, dt);
            if (!recursive) return;
            auto subs = m.submobjects;
            for (auto& s : subs) run(*s);
        };
        run(t);
    }, "mobject.update(dt=0): calls every updater once."));
    v.push_back(Mth("generate_target", {P("use_deepcopy", PK::Bool, false)},
                    [](VMobject& t, auto&, auto&) { t.target = nullptr; t.target = t.copy(); },  // (mobject.py:1040: the copy has no target itself)
                    "mobject.generate_target() - the methods after it shape mobject.target, for MoveToTarget."));
    v.push_back(Mth("set_value", {[] { auto d = pos(Pf("number", 0.0)); d.or_complex = true; return d; }()}, [](VMobject& t, auto& p, auto&) {
        auto& r = p.raw("number");
        bool cx = r.is_array() && r.size() >= 2;
        double re = cx ? r[0].template get<double>() : p.f("number"), im = cx ? r[1].template get<double>() : 0;
        if (set_decimal_value(t, re, im, cx)) return;
        if (t.type_name == "ValueTracker" || t.type_name == "ComplexValueTracker") {
            // ComplexValueTracker.set_value: complex(z) in points[0]; ValueTracker.set_value: [[value, 0, 0]]
            if (cx && t.type_name == "ValueTracker") throw std::runtime_error("set_value() of a ValueTracker takes a real number (use ComplexValueTracker)");
            t.points = {{re, im, 0}};
            return;
        }
        throw std::runtime_error("set_value() needs a DecimalNumber, Integer or ValueTracker");
    }, "decimal.set_value(number)"));
    {
        auto values = P("values", PK::FloatList, json::array({1, 2, 3}));
        values.positional = values.required = true;
        v.push_back(Mth("change_bar_values", {values, P("update_colors", PK::Bool, true)}, [](VMobject& t, auto& p, auto&) {
            bar_chart_change_values(t, p.floats("values"), p.b("update_colors", true), python_floats(p.raw("values")));
        }, "chart.change_bar_values([...]): the bars take new heights (also as chart.animate.change_bar_values([...]))."));
    }
    // ValueTracker.increment_value(d_value) / DecimalNumber.increment_value(delta_t): set_value(get_value() + d)
    v.push_back(Mth("increment_value", {[] { auto d = pos(Pf("d_value", 1.0)); d.or_complex = true; return d; }(), P("delta_t", PK::Float, nullptr)}, [](VMobject& t, auto& p, auto&) {
        double d = p.is_set("delta_t") ? p.f("delta_t") : p.f("d_value", 1.0);
        if (auto& z = p.raw("d_value"); t.type_name == "ComplexValueTracker" && z.is_array() && z.size() >= 2) {
            if (t.points.empty()) t.points = {{0, 0, 0}};
            t.points[0] = t.points[0] + Vec3{z[0].template get<double>(), z[1].template get<double>(), 0};
            return;
        }
        if (t.type_name == "ValueTracker" || t.type_name == "ComplexValueTracker") {
            if (t.points.empty()) t.points = {{0, 0, 0}};
            t.points[0].x += d;
            return;
        }
        if (set_decimal_value(t, (t.type_name == "Integer" ? std::nearbyint(decimal_value(t)) : decimal_value(t)) + d)) return;  // Integer.get_value() rounds
        throw std::runtime_error("increment_value() needs a DecimalNumber, Integer or ValueTracker");
    }, "tracker.increment_value(d): the value plus d (also as tracker.animate.increment_value(d))."));
    // Graph / DiGraph: add_vertices, add_edges, remove_vertices, remove_edges, change_layout (graph.py:875-1275)
    {
        auto items = [](const std::string& name, const char* help) {
            auto d = P(name, PK::Python, json::array(), help);
            d.positional = d.variadic = d.raw = true;
            return d;
        };
        auto graph_of = [](VMobject& t, const char* what) {
            if (!t.graph_info || t.graph_info->part != 0) throw std::runtime_error(std::string(what) + " needs a Graph or DiGraph");
        };
        auto vertex_args = [] {
            return std::vector<ParamDef>{P("positions", PK::Python, nullptr, "{vertex: [x, y, 0]}: where the new vertices go (default: the centre of the graph)"),
                                         P("labels", PK::Python, nullptr, "True, or {vertex: MathTex(\"a\")}"), P("label_fill_color", PK::Color, "#000000"),
                                         P("vertex_type", PK::Python, nullptr), P("vertex_config", PK::Python, nullptr), P("vertex_mobjects", PK::Python, nullptr)};
        };
        auto warn_ignored = [](const ParamReader&, BuildCtx&, const char*) {};  // (vertex_type, edge_type and vertex_mobjects are read)
        {
            auto ps = std::vector<ParamDef>{items("vertices", "the identifiers of the new vertices")};
            for (auto& d : vertex_args()) ps.push_back(d);
            v.push_back(Mth("add_vertices", ps, [=](VMobject& t, auto& p, BuildCtx& c) {
                graph_of(t, "add_vertices");
                warn_ignored(p, c, "add_vertices");
                graph_add_vertices(t, graph_call_config(p, c, t.type_name == "DiGraph", "vertices", ""));
            }, "graph.add_vertices(5, 6, positions={5: [1, 1, 0]}): new vertices, by default at the centre of the graph."));
        }
        {
            auto ps = std::vector<ParamDef>{items("edges", "the new edges, as (u, v) pairs"), P("edge_type", PK::Python, nullptr), P("edge_config", PK::Python, nullptr)};
            for (auto& d : vertex_args()) ps.push_back(d);
            v.push_back(Mth("add_edges", ps, [=](VMobject& t, auto& p, BuildCtx& c) {
                graph_of(t, "add_edges");
                warn_ignored(p, c, "add_edges");
                graph_add_edges(t, graph_call_config(p, c, t.type_name == "DiGraph", "", "edges"));
            }, "graph.add_edges((1, 3), (2, 4)): new edges (a vertex that is not there is made)."));
        }
        v.push_back(Mth("remove_vertices", {items("vertices", "the vertices to remove, with their edges")}, [=](VMobject& t, auto& p, BuildCtx& c) {
            graph_of(t, "remove_vertices");
            auto cfg = graph_call_config(p, c, t.type_name == "DiGraph", "vertices", "");
            graph_remove_vertices(t, cfg.vertices);
        }, "graph.remove_vertices(2, 3): the vertices and the edges that end at them."));
        v.push_back(Mth("remove_edges", {items("edges", "the edges to remove, as (u, v) pairs")}, [=](VMobject& t, auto& p, BuildCtx& c) {
            graph_of(t, "remove_edges");
            auto cfg = graph_call_config(p, c, t.type_name == "DiGraph", "", "edges");
            graph_remove_edges(t, cfg.edges);
        }, "graph.remove_edges((1, 2)): the edges (the vertices stay)."));
        v.push_back(Mth("change_layout", {pos(P("layout", PK::Python, "\"spring\"", "\"circular\", \"spring\", ... or {vertex: [x, y, 0], ...}")),
                                          Pf("layout_scale", 2.0, 0.2, 6), P("layout_config", PK::Python, nullptr), P("partitions", PK::Python, nullptr),
                                          P("root_vertex", PK::Python, nullptr)},
                        [=](VMobject& t, auto& p, BuildCtx& c) {
            graph_of(t, "change_layout");
            auto cfg = graph_call_config(p, c, t.type_name == "DiGraph", "", "");
            graph_change_layout(t, cfg);
        }, "graph.change_layout(\"circular\"): the vertices move to the new layout (also as graph.animate.change_layout(...))."));
    }
    // ValueTracker in-place operators (value_tracker.py:93-193): tracker *= 2 is tracker.__imul__(2), set_value(get_value() * other)
    for (const char* op : {"__imul__", "__itruediv__", "__ifloordiv__", "__imod__", "__ipow__"}) {
        std::string name = op;
        v.push_back(Mth(name, {[] { auto d = pos(Pf("other", 1.0)); d.or_complex = true; return d; }()}, [name](VMobject& t, auto& p, auto&) {
            if (t.type_name != "ValueTracker" && t.type_name != "ComplexValueTracker") throw std::runtime_error(name + "() needs a ValueTracker");
            if (t.points.empty()) t.points = {{0, 0, 0}};
            if (t.type_name == "ComplexValueTracker") {
                auto& o = p.raw("other");
                const bool cx = o.is_array() && o.size() >= 2;
                const std::complex<double> a(t.points[0].x, t.points[0].y), b(cx ? o[0].template get<double>() : p.f("other", 1.0), cx ? o[1].template get<double>() : 0);
                if (name == "__ifloordiv__" || name == "__imod__") throw std::runtime_error(name + "(): a complex number has no floor division and no remainder");
                std::complex<double> z = name == "__imul__" ? a * b : name == "__itruediv__" ? a / b : std::pow(a, b);
                if (name == "__ipow__" && b.imag() == 0 && b.real() == std::floor(b.real()) && std::abs(b.real()) <= 100) {  // Python multiplies for a whole power
                    z = 1;
                    for (int k = 0; k < (int)std::abs(b.real()); ++k) z *= a;
                    if (b.real() < 0) z = 1.0 / z;
                }
                t.points[0].x = z.real();
                t.points[0].y = z.imag();
                return;
            }
            double a = t.points[0].x, b = p.f("other", 1.0), r = 0;
            if (name == "__imul__") r = a * b;
            else if (name == "__itruediv__") r = a / b;
            else if (name == "__ifloordiv__") r = std::floor(a / b);
            else if (name == "__imod__") { r = std::fmod(a, b); if (r != 0 && ((r < 0) != (b < 0))) r += b; }  // Python's sign
            else r = std::pow(a, b);
            t.points[0].x = r;
        }, "tracker " + std::string(name == "__imul__" ? "*=" : name == "__itruediv__" ? "/=" : name == "__ifloordiv__" ? "//=" : name == "__imod__" ? "%=" : "**=") + " other"));
    }
    // camera.auto_zoom(mobjects, margin, only_mobjects_in_frame, animate=False): the frame changes at once (a Call step); animate=True is the animation
    {
        auto ms = P("mobjects", PK::MobjectList, json::array());
        ms.positional = ms.required = true;
        v.push_back(Mth("auto_zoom", {ms, pos(Pf("margin", 0.0, 0, 5)), pos(P("only_mobjects_in_frame", PK::Bool, false)), pos(P("animate", PK::Bool, true))},
                        [](VMobject& t, auto& p, BuildCtx& c) {
            if (p.b("animate", true)) return;  // returns an animation builder that nobody plays
            AutoZoom z = auto_zoom_target(t, auto_zoom_list(p, c), p.b("only_mobjects_in_frame", false), p.f("margin"));
            auto_zoom_apply(t, z);
        }, "camera.auto_zoom(mobjects, margin=0, only_mobjects_in_frame=False, animate=False): the camera frame zooms on the mobjects at once."));
    }
    // VectorField.nudge / nudge_submobjects / fit_to_coordinate_system / start_submobject_movement / stop_submobject_movement (vector_field.py:192-389)
    v.push_back(Mth("nudge", {pos(Pm("mob")), pos(Pf("dt", 1.0)), pos(Pi("substeps", 1, 1, 100)), pos(P("pointwise", PK::Bool, false))},
                    [other](VMobject& t, auto& p, BuildCtx& c) {
        auto mob = other(c, p, "mob");
        if (!mob) throw std::runtime_error("nudge: there is no object named '" + p.s("mob") + "'");
        field_nudge(t, *mob, p.f("dt", 1.0), p.i("substeps", 1), p.b("pointwise", false));
    }, "field.nudge(mob, dt=1, substeps=1, pointwise=False): moves the object along the vector field (Runge-Kutta)."));
    v.push_back(Mth("nudge_submobjects", {pos(Pf("dt", 1.0)), pos(Pi("substeps", 1, 1, 100)), pos(P("pointwise", PK::Bool, false))},
                    [](VMobject& t, auto& p, auto&) {
        for (auto& m : t.submobjects) field_nudge(t, *m, p.f("dt", 1.0), p.i("substeps", 1), p.b("pointwise", false));
    }, "field.nudge_submobjects(dt=1, substeps=1, pointwise=False): nudges every submobject."));
    v.push_back(Mth("fit_to_coordinate_system", {pos(Pm("coordinate_system"))}, [other](VMobject& t, auto& p, BuildCtx& c) {
        auto cs = other(c, p, "coordinate_system");
        if (!cs) throw std::runtime_error("fit_to_coordinate_system: there is no coordinate system named '" + p.s("coordinate_system") + "'");
        VMobject& axes = *cs;
        t.apply_function([&axes](const Vec3& q) { return coords_to_point(axes, q.x, q.y, q.z); });
    }, "field.fit_to_coordinate_system(axes): the vector field is mapped into the coordinate system (once)."));
    v.push_back(Mth("start_submobject_movement", {pos(Pf("speed", 1.0)), pos(P("pointwise", PK::Bool, false))}, [](VMobject& t, auto& p, auto&) {
        t.updater_sources.resize(t.updaters.size());
        for (size_t i = t.updaters.size(); i-- > 0;)  // stop_submobject_movement() first
            if (t.updater_sources[i] == "__submobject_movement__") { t.updaters.erase(t.updaters.begin() + (long long)i); t.updater_sources.erase(t.updater_sources.begin() + (long long)i); }
        double speed = p.f("speed", 1.0);
        bool pointwise = p.b("pointwise", false);
        t.updaters.push_back(std::make_shared<const std::function<void(VMobject&, double)>>(
            [speed, pointwise](VMobject& g, double dt) { for (auto& m : g.submobjects) field_nudge(g, *m, dt * speed, 1, pointwise); }));
        t.updater_sources.push_back("__submobject_movement__");
    }, "field.start_submobject_movement(speed=1, pointwise=False): every submobject keeps moving along the field."));
    v.push_back(Mth("stop_submobject_movement", {}, [](VMobject& t, auto&, auto&) {
        t.updater_sources.resize(t.updaters.size());
        for (size_t i = t.updaters.size(); i-- > 0;)
            if (t.updater_sources[i] == "__submobject_movement__") { t.updaters.erase(t.updaters.begin() + (long long)i); t.updater_sources.erase(t.updater_sources.begin() + (long long)i); }
    }, "field.stop_submobject_movement(): ends start_submobject_movement()."));
    // StreamLines.start_animation(warm_up, flow_speed, time_width, rate_func, line_animation_class): the lines flow (an updater)
    v.push_back(Mth("start_animation", {P("warm_up", PK::Bool, true), Pf("flow_speed", 1.0, 0.01, 10), Pf("time_width", 0.3, 0.01, 2),
                                        P("rate_func", PK::RateFunc, "linear"), P("line_animation_class", PK::Python, "ShowPassingFlash")},
                    [](VMobject& t, auto& p, auto&) {
        if (t.type_name != "StreamLines") throw std::runtime_error("start_animation is a method of StreamLines");
        if (p.s("line_animation_class", "ShowPassingFlash") != "ShowPassingFlash")
            throw std::runtime_error("StreamLines.start_animation: only line_animation_class=ShowPassingFlash is available in the C++ engine");
        double flow_speed = p.f("flow_speed", 1.0), time_width = p.f("time_width", 0.3);
        double virtual_time = t.attrs.count("virtual_time") ? t.attrs["virtual_time"] : 3.0;
        std::string rate_name = p.s("rate_func", "linear");
        RateFunc rate = rate_func_by_name(rate_name);
        // random.random() in Manim (unseeded): any numbers do; these are the same at every evaluation
        std::mt19937_64 rng(20240607);
        for (auto& line : stream_line_list(t)) {
            line->hidden_parts["stream_full"] = line->copy();
            line->attrs["run_time"] = (line->attrs.count("duration") ? line->attrs["duration"] : virtual_time) / flow_speed;
            double time = (double)(rng() >> 11) / 9007199254740992.0 * virtual_time;
            line->attrs["time"] = p.b("warm_up", true) ? -time : time;
            stream_flash(*line, 0, time_width, rate);  // anim.begin()
        }
        t.attrs["flow_speed"] = flow_speed;
        t.attrs["time_width"] = time_width;
        t.attrs["flowing"] = 1;
        t.attr_text = rate_name;
        auto f = std::make_shared<const std::function<void(VMobject&, double)>>([](VMobject& g, double dt) {
            double fs = g.attrs["flow_speed"], tw = g.attrs["time_width"], vt = g.attrs.count("virtual_time") ? g.attrs["virtual_time"] : 3.0;
            RateFunc rt = rate_func_by_name(g.attr_text.empty() ? "linear" : g.attr_text);
            for (auto& line : stream_line_list(g)) {
                if (!line->attrs.count("time")) continue;
                double& time = line->attrs["time"];
                time += dt * fs;
                if (time >= vt) time -= vt;
                double run = line->attrs["run_time"];
                stream_flash(*line, run > 0 ? std::clamp(time / run, 0.0, 1.0) : 1.0, tw, rt);
            }
        });
        t.updater_sources.resize(t.updaters.size());
        t.updaters.push_back(f);
        t.updater_sources.push_back("__stream_flow__");
    }, "stream_lines.start_animation(warm_up, flow_speed, time_width): the stream lines flow continuously (an updater)."));
    {
        auto fn = P("update_function", PK::Python, "lambda m: m.next_to(other, UP)", "a lambda calling methods on its argument; a second argument is dt");
        fn.positional = fn.required = true;
        v.push_back(Mth("add_updater", {fn, P("index", PK::Int, nullptr), P("call_updater", PK::Bool, false),
                                        P("speed_aware", PK::Bool, false, "ChangeSpeed.add_updater(mobject, f): dt follows the speed of a playing ChangeSpeed")},
                        [](VMobject& t, auto& p, auto& c) {
            auto g = updater_from_lambda(p.s("update_function"), c);
            if (p.b("speed_aware", false))  // speedmodifier.py:235-277
                g = [g](VMobject& m, double dt) { auto& s = speed_state(); g(m, s.changing ? s.dt : dt); };
            auto f = std::make_shared<const std::function<void(VMobject&, double)>>(std::move(g));
            t.updater_sources.resize(t.updaters.size());
            long long size = (long long)t.updaters.size(), at = size;
            if (p.is_set("index")) {  // list.insert: a negative index counts from the end, then clamps
                at = p.i("index");
                if (at < 0) at += size;
                at = std::clamp<long long>(at, 0, size);
            }
            t.updaters.insert(t.updaters.begin() + at, f);
            t.updater_sources.insert(t.updater_sources.begin() + at, p.s("update_function"));
            if (p.b("call_updater", false)) (*f)(t, 0);
        }, "mobject.add_updater(lambda m: ...): called at every frame while the object is in the scene."));
    }
    {
        auto fn = P("update_function", PK::Python, "lambda m: m");
        fn.positional = true;
        v.push_back(Mth("remove_updater", {fn}, [](VMobject& t, auto& p, auto&) {
            auto flat = [](std::string s) { s.erase(std::remove(s.begin(), s.end(), ' '), s.end()); return s; };
            std::string want = flat(p.s("update_function"));
            t.updater_sources.resize(t.updaters.size());
            for (const char* list : {".updaters[", ".get_updaters()["})  // s.remove_updater(s.updaters[0])
                if (size_t at = want.find(list); at != std::string::npos && want.back() == ']' && want.rfind("lambda", 0) != 0) {
                    long long k = std::atoll(want.c_str() + at + std::strlen(list)), n = (long long)t.updaters.size();
                    if (k < 0) k += n;
                    if (k < 0 || k >= n) throw std::runtime_error("remove_updater: list index out of range");
                    want = flat(t.updater_sources[(size_t)k]);
                }
            for (size_t i = t.updaters.size(); i-- > 0;)  // every copy of it, as Manim does
                if (flat(t.updater_sources[i]) == want) {
                    t.updaters.erase(t.updaters.begin() + (long long)i);
                    t.updater_sources.erase(t.updater_sources.begin() + (long long)i);
                }
        }, "mobject.remove_updater(f): removes the updater that was added with the same function."));
    }
    {
        auto scale = P("colorscale", PK::Python, nullptr);
        scale.positional = true;
        v.push_back(Mth("set_fill_by_value", {pos(Pm("axes")), scale, Pi("axis", 2, 0, 2), P("colors", PK::Python, nullptr, "the old name of colorscale")},
                        [other](VMobject& t, auto& p, BuildCtx& c) {
            auto axes = other(c, p, "axes");
            if (!axes) throw std::runtime_error("set_fill_by_value needs the axes the surface is drawn in");
            if (!p.is_set("colorscale") && !p.is_set("colors")) return;  // colorscale=None: Manim warns and changes nothing
            std::string text = p.is_set("colorscale") ? p.s("colorscale") : p.s("colors");
            fill_by_value(t, *axes, p.i("axis", 2), text);
        }, "surface.set_fill_by_value(axes, colorscale=[(RED, -0.5), (GREEN, 0.5)], axis=2): colours each face by its height."));
    }
    v.push_back(Mth("clear_updaters", {pos(P("recursive", PK::Bool, true))},
                    [](VMobject& t, auto& p, auto&) { for (auto* f : p.b("recursive", true) ? t.family() : std::vector<VMobject*>{&t}) f->updaters.clear(); },
                    "mobject.clear_updaters(): removes every updater."));
    v.push_back(Mth("suspend_updating", {pos(P("recursive", PK::Bool, true))}, [](VMobject& t, auto& p, auto&) {
        for (auto* f : p.b("recursive", true) ? t.family() : std::vector<VMobject*>{&t}) f->updating_suspended = true;
    }));
    v.push_back(Mth("resume_updating", {pos(P("recursive", PK::Bool, true))}, [](VMobject& t, auto& p, auto&) {
        // mobject.py:1339: clear the flag (recursively), then self.update(dt=0, recursive=recursive)
        bool recursive = p.b("recursive", true);
        for (auto* f : recursive ? t.family() : std::vector<VMobject*>{&t}) f->updating_suspended = false;
        std::function<void(VMobject&)> run = [&](VMobject& m) {
            if (m.updating_suspended) return;
            auto fs = m.updaters;
            for (auto& f : fs) (*f)(m, 0);
            if (!recursive) return;
            auto subs = m.submobjects;
            for (auto& s : subs) run(*s);
        };
        run(t);
    }, "mobject.resume_updating(recursive=True): updating is on again, and the updaters run once with dt = 0."));
    {
        // add_coordinates(*axes_numbers, **kwargs): per axis a list of numbers, a dict {x: label} or None
        auto nums = P("axes_numbers", PK::StringList, json::array(), "per axis: [1, 2, 3], {1: \"Mon\"} or None");
        nums.positional = nums.variadic = nums.raw = true;
        std::vector<ParamDef> params = {nums, Pf("font_size", nullptr, 4, 100), Pi("num_decimal_places", nullptr, 0, 8),
                                        Pf("buff", nullptr, 0, 2), Pv("direction", nullptr),
                                        P("r_values", PK::FloatList, nullptr, "PolarPlane: the radii to label"),
                                        P("a_values", PK::FloatList, nullptr, "PolarPlane: the angles to label (fractions of a turn)")};
        for (auto& d : number_kwargs_params(true)) params.push_back(d);
        v.push_back(Mth("add_coordinates", params,
                        [](VMobject& t, auto& p, BuildCtx& c) {
            auto items = p.strings("axes_numbers");
            Vec3 dir_kw = p.vec("direction");
            bool kwargs = p.is_set("font_size") || p.is_set("num_decimal_places") || p.is_set("buff") || p.is_set("direction");
            for (auto& d : number_kwargs_params(true)) kwargs = kwargs || p.is_set(d.name.c_str());
            if (t.type_name == "PolarPlane") {  // add_coordinates(r_values, a_values), also positionally
                std::vector<double> rv = p.floats("r_values"), av = p.floats("a_values");
                bool has_r = p.is_set("r_values"), has_a = p.is_set("a_values");
                for (size_t i = 0; i < items.size() && i < 2; ++i) {
                    std::string text = trimmed(items[i]);
                    if (text == "None" || text.empty()) continue;
                    (i == 0 ? rv : av) = numbers_or_range(text);
                    (i == 0 ? has_r : has_a) = true;
                }
                if (polar_add_coordinates(t, has_r ? &rv : nullptr, has_a ? &av : nullptr)) return;
            }
            if (t.type_name == "ComplexPlane") {  // self.add(self.get_coordinate_labels(*numbers, **kwargs)): one group on the plane
                t.add(complex_plane_labels(t, items, p));
                return;
            }
            if (items.empty() && !kwargs) {
                if (!axes_add_coordinates(t)) throw std::runtime_error("add_coordinates needs Axes, NumberPlane or PolarPlane");
                for (int dim = 0; dim < 3; ++dim) if (auto* axis = axis_of(t, dim); axis && !axis->submobjects.empty()) axis->submobjects.back()->attrs["coordinate_labels"] = 1;
                return;
            }
            const std::string& ty = t.type_name;
            if (ty != "Axes" && ty != "ThreeDAxes" && ty != "NumberPlane" && ty != "ComplexPlane") throw std::runtime_error("add_coordinates needs Axes, NumberPlane or PolarPlane");
            if (items.empty()) for (int dim = 0; dim < 3; ++dim) if (axis_of(t, dim)) items.push_back("None");
            for (size_t i = 0; i < items.size() && i < 3; ++i) {
                auto* axis = const_cast<VMobject*>(axis_of(t, (int)i));
                if (!axis) break;
                std::string text = trimmed(items[i]);
                struct Mark { VMobject* axis; ~Mark() { if (!axis->submobjects.empty()) axis->submobjects.back()->attrs["coordinate_labels"] = 1; } } mark{axis};  // self.coordinate_labels
                if (text.rfind("{", 0) == 0 || text.rfind("dict(", 0) == 0) {
                    number_line_add_labels(*axis, text, c, p.is_set("direction") ? &dir_kw : nullptr, p.f("buff", -1), p.f("font_size", -1),
                                           p.is_set("label_constructor") ? label_class(p.s("label_constructor")) : -1);
                    continue;
                }
                std::vector<double> xs;
                bool all = text == "None" || text.empty();
                if (all && number_line_add_custom_labels(*axis)) continue;
                if (!all) xs = numbers_or_range(text);
                number_line_add_numbers(*axis, all ? nullptr : &xs, nullptr, p.f("font_size", -1),
                                        p.is_set("num_decimal_places") ? p.i("num_decimal_places") : -1,
                                        ty == "ComplexPlane" && i == 1 ? "i" : p.s("unit"), p.is_set("direction") ? &dir_kw : nullptr, p.f("buff", -1),
                                        number_kwargs(p, true));
            }
        }, "axes.add_coordinates(): numbers along the axes (PolarPlane: radius and angle labels). Lists of numbers or {x: label} per axis."));
    }
    {
        auto line_only = [](VMobject& t, const char* what) {
            if (!t.attrs.count("x_min")) throw std::runtime_error(std::string(what) + " needs a NumberLine (or an axis of Axes)");
        };
        std::vector<ParamDef> params = {pos(P("x_values", PK::FloatList, nullptr)), pos(P("excluding", PK::FloatList, nullptr)), Pf("font_size", nullptr, 4, 100),
                                        Pi("num_decimal_places", nullptr, 0, 8), Pv("direction", nullptr), Pf("buff", nullptr, 0, 2)};
        for (auto& d : number_kwargs_params(true)) params.push_back(d);
        v.push_back(Mth("add_numbers", params,
                        [line_only](VMobject& t, auto& p, auto&) {
                            line_only(t, "add_numbers");
                            auto xs = p.floats("x_values"), ex = p.floats("excluding");
                            Vec3 d = p.vec("direction");
                            number_line_add_numbers(t, p.is_set("x_values") ? &xs : nullptr, p.is_set("excluding") ? &ex : nullptr, p.f("font_size", -1),
                                                    p.is_set("num_decimal_places") ? p.i("num_decimal_places") : -1, p.s("unit"),
                                                    p.is_set("direction") ? &d : nullptr, p.f("buff", -1), number_kwargs(p, true));
                        }, "number_line.add_numbers(x_values, excluding, font_size): the numbers at the ticks (or at x_values)."));
        v.push_back(Mth("add_labels", {pos(P("dict_values", PK::Python, "{1: \"one\", 2: \"two\"}", "{position: label}")), Pv("direction", nullptr),
                                       Pf("buff", nullptr, 0, 2), Pf("font_size", nullptr, 4, 100), P("label_constructor", PK::Python, nullptr, "MathTex, Tex or Text")},
                        [line_only](VMobject& t, auto& p, BuildCtx& c) {
                            line_only(t, "add_labels");
                            Vec3 d = p.vec("direction");
                            number_line_add_labels(t, p.s("dict_values"), c, p.is_set("direction") ? &d : nullptr, p.f("buff", -1), p.f("font_size", -1),
                                                   p.is_set("label_constructor") ? label_class(p.s("label_constructor")) : -1);
                        }, "number_line.add_labels({1: \"one\"}): labels at given positions."));
        v.push_back(Mth("add_ticks", {}, [line_only](VMobject& t, auto&, auto&) {
            line_only(t, "add_ticks");
            number_line_add_ticks(t, number_line_options(t));
        }, "number_line.add_ticks()"));
        v.push_back(Mth("rotate_about_zero", {pos(Pa("angle", PI / 2)), Pv("axis", V(OUT))}, [line_only](VMobject& t, auto& p, auto&) {
            line_only(t, "rotate_about_zero");
            t.rotate(p.f("angle"), p.vec("axis", OUT), number_to_point(t, 0));
        }, "number_line.rotate_about_zero(angle)"));
        v.push_back(Mth("rotate_about_number", {pos(Pf("number", 0.0)), pos(Pa("angle", PI / 2)), Pv("axis", V(OUT))}, [line_only](VMobject& t, auto& p, auto&) {
            line_only(t, "rotate_about_number");
            t.rotate(p.f("angle"), p.vec("axis", OUT), number_to_point(t, p.f("number")));
        }, "number_line.rotate_about_number(number, angle)"));
    }
    {
        auto mobs = P("mobjects", PK::MobjectList, json::array());
        mobs.positional = mobs.variadic = true;
        // The items: object names; for a VDict also {"key": obj} (add) and "key" (remove)
        struct Item { MobPtr m; std::string key; bool has_key = false; };
        auto items_of = [](const ParamReader& p, BuildCtx& c) {
            std::vector<Item> out;
            for (auto& id : p.strings("mobjects")) {
                size_t a = id.find_first_not_of(" \t\n");
                if (a != std::string::npos && (id[a] == '{' || id[a] == '[' || id[a] == '(' || id.compare(a, 4, "zip(") == 0)) {
                    for (auto& [k, name] : vdict_pairs(id)) {  // VDict.add: dict(mapping_or_iterable).items()
                        auto m = c.lookup(name);
                        if (!m) throw std::runtime_error("there is no object named '" + name + "'");
                        out.push_back({m, k, true});
                    }
                } else if (a != std::string::npos && (id[a] == '"' || id[a] == '\'')) {
                    size_t e = id.find_last_not_of(" \t\n\"'");
                    out.push_back({nullptr, id.substr(a + 1, e - a), true});
                } else {
                    auto m = c.lookup(id);
                    if (!m) throw std::runtime_error("there is no object named '" + id + "'");
                    out.push_back({m, "", false});
                }
            }
            return out;
        };
        auto drop = [](VMobject& t, const MobPtr& m) {
            for (size_t k = t.submobjects.size(); k-- > 0;)
                if (t.submobjects[k] == m) {
                    t.submobjects.erase(t.submobjects.begin() + (long)k);
                    if (k < t.dict_keys.size()) t.dict_keys.erase(t.dict_keys.begin() + (long)k);
                }
        };
        auto add_one = [drop](VMobject& t, const MobPtr& m, const std::string& key, bool has_key) {
            drop(t, m);
            t.dict_keys.resize(t.submobjects.size());
            if (has_key && t.type_name == "VDict") {  // VDict.add_key_value_pair: the key now names this member
                for (auto& k : t.dict_keys) if (k == key) k.clear();
                if (t.attrs.count("show_keys")) {  // show_keys: the key is added to the member itself
                    auto label = Tex({key});
                    label->next_to(*m, LEFT);
                    m->add(label);
                }
                t.add(m);
                t.dict_keys.push_back(key);
            } else {
                t.add(m);
                if (t.type_name == "VDict") t.dict_keys.push_back("");
                else t.dict_keys.clear();
            }
        };
        v.push_back(Mth("add", {mobs}, [items_of, add_one](VMobject& t, auto& p, BuildCtx& c) {
            auto items = items_of(p, c);
            for (size_t i = 0; i < items.size(); ++i) {
                auto& it = items[i];
                // d.add([("key", mobject)]) arrives as the flat list "key", mobject
                if (!it.m && t.type_name == "VDict" && i + 1 < items.size() && items[i + 1].m && !items[i + 1].has_key) { add_one(t, items[++i].m, it.key, true); continue; }
                if (!it.m) throw std::runtime_error("add: a key needs a value (VDict.add({\"key\": mobject}))");
                add_one(t, it.m, it.key, it.has_key);
            }
        }, "group.add(a, b): makes the objects members of this one (VDict: add({\"key\": a}))."));
        v.push_back(Mth("add_to_back", {mobs}, [items_of, drop](VMobject& t, auto& p, BuildCtx& c) {
            size_t at = 0;
            for (auto& it : items_of(p, c)) {
                drop(t, it.m);
                t.submobjects.insert(t.submobjects.begin() + (long)std::min(at, t.submobjects.size()), it.m);
                if (t.type_name == "VDict") { t.dict_keys.resize(t.submobjects.size() - 1); t.dict_keys.insert(t.dict_keys.begin() + (long)std::min(at, t.dict_keys.size()), ""); }
                ++at;
            }
        }, "group.add_to_back(a, b): members that are drawn first."));
        v.push_back(Mth("insert", {pos(Pi("index", 0, -1000000, 1000000)), pos(Pm("mobject"))}, [drop](VMobject& t, auto& p, BuildCtx& c) {
            // Mobject._insert_submobjects (mobject.py:491): list.insert semantics; a member that is already there is moved
            auto m = c.lookup(p.s("mobject"));
            if (!m) throw std::runtime_error("insert: there is no object named '" + p.s("mobject") + "'");
            if (m.get() == &t) throw std::runtime_error("Cannot add Mobject as a submobject of itself.");
            long long n = (long long)t.submobjects.size(), index = p.i("index");
            long long norm = std::clamp<long long>(index >= 0 ? index : n + index, 0, n);
            if (n == 0) { t.add(m); return; }
            for (long long j : {norm - 1, norm}) if (j >= 0 && j < n && t.submobjects[(size_t)j] == m) return;
            long long old = -1;
            for (long long k = 0; k < n; ++k) if (t.submobjects[(size_t)k] == m) old = k;
            long long at = old < 0 ? norm : (norm < old ? norm : norm - 1);
            if (old >= 0) drop(t, m);
            t.dict_keys.clear();
            t.submobjects.insert(t.submobjects.begin() + (long)std::min<long long>(at, (long long)t.submobjects.size()), m);
        }, "group.insert(index, mobject): inserts a member at a place (list.insert); a member already there is moved."));
        v.push_back(Mth("remove", {mobs}, [items_of, drop](VMobject& t, auto& p, BuildCtx& c) {
            for (auto& it : items_of(p, c)) {
                if (it.m) { drop(t, it.m); continue; }
                MobPtr found;  // VDict.remove(key)
                for (size_t k = 0; k < t.submobjects.size() && k < t.dict_keys.size(); ++k) if (t.dict_keys[k] == it.key) found = t.submobjects[k];
                if (!found) throw std::runtime_error("remove: the VDict has no key '" + it.key + "'");
                drop(t, found);
            }
        }, "group.remove(a, b): the objects are no longer members (VDict: remove(\"key\"))."));
    }
    // Mobject.align_data and what it is made of (mobject.py:3116-3238), VMobject.align_points, Mobject.interpolate /
    // VMobject.interpolate_color (this mobject only, not its family), reset_points, VMobject.force_direction
    v.push_back(Mth("align_data", {pos(Pm("mobject")), P("skip_point_alignment", PK::Bool, false)}, [other](VMobject& t, auto& p, BuildCtx& c) {
        if (auto o = other(c, p, "mobject")) t.align_data_for_become(*o, p.b("skip_point_alignment"));
    }, "mobject.align_data(other): both get the same number of submobjects and of points, in the whole family."));
    v.push_back(Mth("align_points", {pos(Pm("mobject"))}, [other](VMobject& t, auto& p, BuildCtx& c) { if (auto o = other(c, p, "mobject")) t.align_points(*o); },
                    "vmobject.align_points(other): both get the same number of curves."));
    v.push_back(Mth("align_submobjects", {pos(Pm("mobject"))}, [other](VMobject& t, auto& p, BuildCtx& c) { if (auto o = other(c, p, "mobject")) t.align_submobjects(*o); },
                    "mobject.align_submobjects(other): the shorter list of submobjects gets faded copies."));
    v.push_back(Mth("null_point_align", {pos(Pm("mobject"))}, [other](VMobject& t, auto& p, BuildCtx& c) {
        auto o = other(c, p, "mobject");
        if (!o) return;
        if (!t.has_points() && o->has_points()) o->push_self_into_submobjects();
        else if (!o->has_points() && t.has_points()) t.push_self_into_submobjects();
    }, "mobject.null_point_align(other): of a shape and a group, the shape is pushed into its own submobjects."));
    v.push_back(Mth("push_self_into_submobjects", {}, [](VMobject& t, auto&, auto&) { t.push_self_into_submobjects(); },
                    "mobject.push_self_into_submobjects(): its points move into a new last submobject."));
    v.push_back(Mth("add_n_more_submobjects", {pos(Pi("n", 1, 0, 100))}, [](VMobject& t, auto& p, auto&) { t.add_n_more_submobjects(p.i("n")); },
                    "mobject.add_n_more_submobjects(n): n faded copies among the submobjects."));
    v.push_back(Mth("interpolate", {pos(Pm("mobject1")), pos(Pm("mobject2")), pos(Pf("alpha", 0.5, 0, 1))}, [other](VMobject& t, auto& p, BuildCtx& c) {
        auto a = other(c, p, "mobject1"), b = other(c, p, "mobject2");
        if (!a || !b) throw std::runtime_error("interpolate: two objects are needed");
        if (a->points.size() != b->points.size()) throw std::runtime_error("interpolate: the two objects have different numbers of points (Manim: operands could not be broadcast)");
        t.interpolate(*a, *b, p.f("alpha"));
    }, "mobject.interpolate(a, b, alpha): the points and colours between those of a and b (this mobject only)."));
    v.push_back(Mth("interpolate_color", {pos(Pm("mobject1")), pos(Pm("mobject2")), pos(Pf("alpha", 0.5, 0, 1))}, [other](VMobject& t, auto& p, BuildCtx& c) {
        auto a = other(c, p, "mobject1"), b = other(c, p, "mobject2");
        if (!a || !b) throw std::runtime_error("interpolate_color: two objects are needed");
        t.interpolate_style(*a, *b, p.f("alpha"));
    }, "vmobject.interpolate_color(a, b, alpha): the colours and widths between those of a and b (this mobject only)."));
    v.push_back(Mth("reset_points", {}, [](VMobject& t, auto&, auto&) { t.points.clear(); }, "mobject.reset_points(): no points (the submobjects stay)."));
    v.push_back(Mth("force_direction", {pos(P("target_direction", PK::String, "CW", "CW or CCW"))}, [](VMobject& t, auto& p, auto&) {
        std::string want = p.s("target_direction", "CW");
        if (want != "CW" && want != "CCW") throw std::runtime_error("Invalid input for force_direction. Use \"CW\" or \"CCW\"");
        double area = 0;  // shoelace_direction(get_start_anchors()): np.trapz(y, x) > 0 is clockwise
        for (size_t k = 4; k < t.points.size(); k += 4) area += (t.points[k].x - t.points[k - 4].x) * (t.points[k].y + t.points[k - 4].y) / 2;
        if ((area > 0 ? "CW" : "CCW") != want) std::reverse(t.points.begin(), t.points.end());
    }, "vmobject.force_direction(\"CW\"): the points in reverse order when the outline runs the other way."));
    v.push_back(Mth("become", {pos(Pm("mobject")), P("match_height", PK::Bool, false), P("match_width", PK::Bool, false),
                               P("match_depth", PK::Bool, false), P("match_center", PK::Bool, false), P("stretch", PK::Bool, false)},
                    [other](VMobject& t, auto& p, BuildCtx& c) {
        auto o = other(c, p, "mobject");
        if (!o) throw std::runtime_error("become: there is no object named '" + p.s("mobject") + "'");
        if (p.b("stretch") || p.b("match_height") || p.b("match_width") || p.b("match_depth") || p.b("match_center")) {
            o = o->copy();  // the copy of the other object is scaled and moved, not the other object
            if (p.b("stretch")) { rescale_to_fit(*o, t.height(), 1, true); rescale_to_fit(*o, t.width(), 0, true); rescale_to_fit(*o, length_over_dim(t, 2), 2, true); }
            else {
                if (p.b("match_height")) rescale_to_fit(*o, t.height(), 1, false);
                if (p.b("match_width")) rescale_to_fit(*o, t.width(), 0, false);
                if (p.b("match_depth")) rescale_to_fit(*o, length_over_dim(t, 2), 2, false);
            }
            if (p.b("match_center")) o->move_to(t.get_center());
        }
        if (o.get() != &t) t.become_aligned(*o);  // (without an option the other object is aligned too, as in Manim)
    }, "mobject.become(other): takes the shape and style of the other object."));
    {
        auto colors = P("colors", PK::StringList, json::array({"BLUE", "GREEN"}), "colour names");
        colors.positional = colors.variadic = colors.raw = true;
        auto by_gradient = [](VMobject& t, auto& p, auto&) {
            std::vector<Color> ref;
            for (auto& s : p.strings("colors")) for (auto& c : colors_in(s)) ref.push_back(c);
            if (ref.empty()) throw std::runtime_error("Need at least one color");
            if (t.point_cloud) {  // PMobject.set_color_by_gradient: rgbas = color_gradient(colors, len(self.points))
                t.point_colors = color_gradient(ref, t.points.size());
                return;
            }
            if (p.strings("colors").size() == 1) {  // one argument is set_color(colors[0]): a list is a gradient on every member
                for (auto* m : t.family()) { m->update_fill_rgbas(ref, {}); m->update_stroke_rgbas(ref, {}); if (m->image) m->tint_image(ref[0]); }
                return;
            }
            auto mobs = t.family_with_points();
            auto cols = color_gradient(ref, mobs.size());
            for (size_t i = 0; i < mobs.size(); ++i) { mobs[i]->update_fill_rgbas({cols[i]}, {}); mobs[i]->update_stroke_rgbas({cols[i]}, {}); }  // set_color(color, family=False)
        };
        v.push_back(Mth("set_color_by_gradient", {colors}, by_gradient, "mobject.set_color_by_gradient(BLUE, GREEN): the parts get colours between these."));
        v.push_back(Mth("set_submobject_colors_by_gradient", {colors}, by_gradient,
                        "mobject.set_submobject_colors_by_gradient(BLUE, GREEN): the parts get colours between these."));
    }
    {
        // set_colors_by_radial_gradient / set_submobject_colors_by_radial_gradient (mobject.py:2196-2242): by the distance of each part's centre
        auto center = Pv("center", nullptr);
        center.positional = true;
        std::vector<ParamDef> ps = {center, pos(Pf("radius", 1.0, 0.01, 20)), pos(P("inner_color", PK::Color, "#FFFFFF")), pos(P("outer_color", PK::Color, "#000000"))};
        auto radial = [](VMobject& t, auto& p, auto&) {
            Vec3 c = p.is_set("center") ? p.vec("center") : t.get_center();
            double radius = p.f("radius", 1);
            Color inner = p.color("inner_color", parse_color("WHITE")), outer = p.color("outer_color", parse_color("BLACK"));
            if (t.point_cloud) {  // PMobject.set_colors_by_radial_gradient: every point of every member, by its distance to the centre of self
                if (!(radius != 0)) throw std::runtime_error("float division by zero");
                for (auto* m : t.family_with_points()) {
                    if (!m->point_cloud) continue;
                    m->point_colors.clear();
                    for (auto& q : t.points) {  // distances = np.abs(self.points - center): the norm of the absolute differences
                        Vec3 d{std::abs(q.x - c.x), std::abs(q.y - c.y), std::abs(q.z - c.z)};
                        m->point_colors.push_back(Color::interp(inner, outer, d.norm() / radius));
                    }
                }
                return;
            }
            for (auto* m : t.family_with_points()) {
                double d = (m->get_center() - c).norm() / radius;
                if (!(radius != 0)) throw std::runtime_error("float division by zero");
                Color col = Color::interp(inner, outer, std::min(d, 1.0));
                m->update_fill_rgbas({col}, {}); m->update_stroke_rgbas({col}, {});  // set_color(color, family=False)
            }
        };
        v.push_back(Mth("set_colors_by_radial_gradient", ps, radial, "mobject.set_colors_by_radial_gradient(center, radius, inner_color, outer_color)."));
        v.push_back(Mth("set_submobject_colors_by_radial_gradient", ps, radial,
                        "mobject.set_submobject_colors_by_radial_gradient(center, radius, inner_color, outer_color)."));
    }
    v.push_back(Mth("set_color_by_tex", {pos(P("tex", PK::String, "x")), pos(P("color", PK::Color, "#FFFF00")), P("substring", PK::Bool, nullptr),
                                         P("case_sensitive", PK::Bool, nullptr)}, [](VMobject& t, auto& p, auto&) {
        for (auto* g : tex_parts_by_tex(t, p.s("tex"))) g->set_color(p.color("color"));
    }, "mathtex.set_color_by_tex(tex, color): colours the strings (and isolated substrings) that are exactly this TeX."));
    v.push_back(Mth("set_opacity_by_tex", {pos(P("tex", PK::String, "x")), pos(Pf("opacity", 0.5, 0, 1)), Pf("remaining_opacity", nullptr, 0, 1),
                                           P("substring", PK::Bool, nullptr), P("case_sensitive", PK::Bool, nullptr)},
                    [](VMobject& t, auto& p, auto&) {
        if (p.is_set("remaining_opacity")) t.set_opacity(p.f("remaining_opacity"));
        for (auto* g : tex_parts_by_tex(t, p.s("tex"))) g->set_opacity(p.f("opacity", 0.5));
    }, "mathtex.set_opacity_by_tex(tex, opacity, remaining_opacity)."));
    v.push_back(Mth("set_color_by_tex_to_color_map", {pos(P("texs_to_color_map", PK::Python, "{}")), P("substring", PK::Bool, nullptr),
                                                      P("case_sensitive", PK::Bool, nullptr)}, [](VMobject& t, auto& p, auto&) {
        for (auto& [tex, color] : color_map_of(p.s("texs_to_color_map"))) for (auto* g : tex_parts_by_tex(t, tex)) g->set_color(color);
    }, "mathtex.set_color_by_tex_to_color_map({\"x\": RED})."));
    {   // Paragraph._set_line_alignment / _set_all_lines_alignments / _set_line_to_initial_position / _set_all_lines_to_initial_positions
        auto line_of = [](VMobject& t, double n) -> VMobject& {
            long long k = (long long)n, count = (long long)t.submobjects.size();
            if (k < 0) k += count;
            if (t.type_name != "Paragraph" || k < 0 || k >= count) throw std::runtime_error("Paragraph: there is no line " + std::to_string((long long)n));
            return *t.submobjects[(size_t)k];
        };
        auto align = [](VMobject& t, VMobject& l, const std::string& alignment) {  // _change_alignment_for_a_line
            double y = l.get_center().y;
            if (alignment == "center") l.move_to({t.get_center().x, y, 0});
            else if (alignment == "right") l.move_to({t.get_critical_point(RIGHT).x - l.width() / 2, y, 0});
            else if (alignment == "left") l.move_to({t.get_critical_point(LEFT).x + l.width() / 2, y, 0});
        };
        auto initial = [](VMobject& t, VMobject& l) {  // self[line_no].move_to(self.get_center() + self.lines_initial_positions[line_no])
            auto x = l.attrs.find("line_initial_x"), y = l.attrs.find("line_initial_y");
            if (x == l.attrs.end() || y == l.attrs.end()) throw std::runtime_error("Paragraph: the line has no initial position");
            l.move_to(t.get_center() + Vec3{x->second, y->second, 0});
        };
        v.push_back(Mth("_set_line_alignment", {pos(P("alignment", PK::String, "left")), pos(Pi("line_no", 0, -100, 100))}, [line_of, align](VMobject& t, auto& p, auto&) {
            align(t, line_of(t, p.f("line_no")), p.s("alignment"));
        }, "paragraph._set_line_alignment(alignment, line_no)."));
        v.push_back(Mth("_set_all_lines_alignments", {pos(P("alignment", PK::String, "left"))}, [align](VMobject& t, auto& p, auto&) {
            if (t.type_name != "Paragraph") throw std::runtime_error("_set_all_lines_alignments is a method of Paragraph");
            for (auto& l : t.submobjects) align(t, *l, p.s("alignment"));
        }, "paragraph._set_all_lines_alignments(alignment)."));
        v.push_back(Mth("_set_line_to_initial_position", {pos(Pi("line_no", 0, -100, 100))}, [line_of, initial](VMobject& t, auto& p, auto&) {
            initial(t, line_of(t, p.f("line_no")));
        }, "paragraph._set_line_to_initial_position(line_no)."));
        v.push_back(Mth("_set_all_lines_to_initial_positions", {}, [initial](VMobject& t, auto&, auto&) {
            if (t.type_name != "Paragraph") throw std::runtime_error("_set_all_lines_to_initial_positions is a method of Paragraph");
            for (auto& l : t.submobjects) initial(t, *l);
        }, "paragraph._set_all_lines_to_initial_positions()."));
    }
    // BulletedList.fade_all_but(index_or_string, opacity=0.5): the chosen part keeps opacity 1, the others get `opacity`
    v.push_back(Mth("fade_all_but", {pos(P("index_or_string", PK::Python, "0")), pos(Pf("opacity", 0.5, 0, 1))}, [](VMobject& t, auto& p, auto&) {
        std::string text = p.s("index_or_string"), str;
        MobPtr part;
        if (py_string(text, str)) {
            part = tex_part_by_tex(t, str);
            if (!part) throw std::runtime_error("Could not locate part by provided tex string '" + str + "'.");
        } else {
            double n = 0;
            if (!number_value(text, n) || n != std::floor(n)) throw std::runtime_error("Expected int or string, got " + text);
            long long k = (long long)n, count = (long long)t.submobjects.size();
            if (k < 0) k += count;
            if (k < 0 || k >= count) throw std::runtime_error("fade_all_but: the index is out of range");
            part = t.submobjects[(size_t)k];
        }
        for (auto& other : t.submobjects) other->set_fill_opacity(other == part ? 1 : p.f("opacity", 0.5));
    }, "bulleted_list.fade_all_but(index_or_string, opacity=0.5): fades every item but one."));
    // MathTex.sort_alphabetically: the parts sorted by their TeX
    v.push_back(Mth("sort_alphabetically", {}, [](VMobject& t, auto&, auto&) {
        std::stable_sort(t.submobjects.begin(), t.submobjects.end(), [](const MobPtr& a, const MobPtr& b) { return a->tex_string < b->tex_string; });
    }, "mathtex.sort_alphabetically(): sorts the parts by their TeX."));
    v.push_back(Mth("shift_onto_screen", {Pf("buff", 0.5, 0, 2)}, [](VMobject& t, auto& p, auto&) { shift_onto_screen(t, p.f("buff", 0.5)); },
                    "mobject.shift_onto_screen(): moves it back inside the frame."));
    {   // BraceLabel.shift_brace / change_label / change_brace_label (brace.py:258-282)
        auto brace_of = [](VMobject& t) -> MobPtr {
            if ((t.type_name != "BraceLabel" && t.type_name != "BraceText") || t.submobjects.size() < 2) throw std::runtime_error("this is a method of BraceLabel and BraceText");
            auto h = t.hidden_parts.find("brace");
            return h != t.hidden_parts.end() ? h->second : t.submobjects[0];
        };
        auto shift_brace = [brace_of](VMobject& t, MobPtr obj, double buff, double sharpness) {
            brace_of(t);
            Vec3 dir{t.attrs.count("brace_dir_x") ? t.attrs["brace_dir_x"] : 0, t.attrs.count("brace_dir_y") ? t.attrs["brace_dir_y"] : -1,
                     t.attrs.count("brace_dir_z") ? t.attrs["brace_dir_z"] : 0};
            auto nb = Brace(*obj, dir, buff, sharpness);
            brace_put_at_tip(*nb, *t.submobjects[1], true, 0.25);
            t.hidden_parts["brace"] = nb;  // self.brace = Brace(...): the new brace is not added to the family, the old one stays drawn
        };
        auto change_label = [brace_of](VMobject& t, const std::vector<std::string>& text, double font_size, const ParamReader* kw = nullptr) {
            auto brace = brace_of(t);
            int ctor = t.attrs.count("label_ctor") ? (int)t.attrs["label_ctor"] : 0;
            if (text.empty()) throw std::runtime_error("change_label: no text");
            MobPtr label = ctor == 2 ? Text(text[0], font_size) : ctor == 1 ? Tex(text, font_size) : MathTex(text, font_size);
            if (kw && kw->is_set("color")) {  // label_constructor(*text, **kwargs): the glyphs of a Text have only a fill
                if (ctor != 2) label->set_color(kw->color("color"));
                else for (auto* g : label->family()) { g->fill_gradient.clear(); g->fill_color = kw->color("color"); }
            }
            t.submobjects.erase(t.submobjects.begin() + 1);  // remove(self.label), then add(new label)
            brace_put_at_tip(*brace, *label, true, 0.25);
            t.submobjects.push_back(label);
            t.hidden_parts.erase("label");
        };
        v.push_back(Mth("shift_brace", {pos(Pm("obj")), Pf("buff", 0.2, 0, 2), Pf("sharpness", 2.0, 0, 10)}, [other, shift_brace](VMobject& t, auto& p, BuildCtx& c) {
            auto o = other(c, p, "obj");
            if (!o) throw std::runtime_error("shift_brace: there is no object named '" + p.s("obj") + "'");
            shift_brace(t, o, p.f("buff", 0.2), p.f("sharpness", 2));
        }, "brace_label.shift_brace(obj): a new brace around obj; the label moves to its tip."));
        auto text = P("text", PK::StringList, json::array({"text"}), "the strings of the new label");
        text.positional = text.variadic = true;
        v.push_back(Mth("change_label", {text, Pf("font_size", 48.0, 4, 200), P("color", PK::Color, nullptr)}, [change_label](VMobject& t, auto& p, auto&) {
            change_label(t, p.strings("text"), p.f("font_size", 48), &p);
        }, "brace_label.change_label(\"new\"): a new label at the tip of the brace."));
        v.push_back(Mth("change_brace_label", {pos(Pm("obj")), text, Pf("font_size", 48.0, 4, 200), P("color", PK::Color, nullptr)}, [other, shift_brace, change_label](VMobject& t, auto& p, BuildCtx& c) {
            auto o = other(c, p, "obj");
            if (!o) throw std::runtime_error("change_brace_label: there is no object named '" + p.s("obj") + "'");
            shift_brace(t, o, 0.2, 2);
            change_label(t, p.strings("text"), p.f("font_size", 48), &p);
        }, "brace_label.change_brace_label(obj, \"new\"): shift_brace(obj), then change_label."));
    }
    v.push_back(Mth("put_at_tip", {pos(Pm("mob")), P("use_next_to", PK::Bool, true), Pf("buff", 0.25, 0, 2)}, [other](VMobject& t, auto& p, BuildCtx& c) {
        auto o = other(c, p, "mob");
        if (!o) throw std::runtime_error("put_at_tip: there is no object named '" + p.s("mob") + "'");
        brace_put_at_tip(t, *o, p.b("use_next_to", true), p.f("buff", 0.25));
    }, "brace.put_at_tip(mob): puts the object next to the tip of the brace."));
    // ---- Matrix and Table: colouring and backgrounds
    {
        auto colors = P("colors", PK::StringList, json::array({"RED", "GREEN"}), "one colour (or a list of colours) per column or row");
        colors.positional = colors.variadic = colors.raw = true;
        for (const char* which : {"column", "row"}) {
            std::string by = which, name = "set_" + by + "_colors";
            v.push_back(Mth(name, {colors}, [by, name](VMobject& t, auto& p, auto&) {
                MobPtr self;
                try { self = t.shared_from_this(); } catch (std::exception&) {}
                auto parts = self ? matrix_table_part(self, by == "column" ? "get_columns" : "get_rows") : nullptr;
                if (!parts) throw std::runtime_error(name + " is a method of Matrix and Table");
                size_t k = 0;
                for (auto& s : p.strings("colors")) {  // zip(colors, columns): one colour, or a list of colours, for each
                    if (k >= parts->submobjects.size()) break;
                    auto cols = colors_in(s);
                    auto& part = parts->submobjects[k++];
                    if (cols.size() == 1) part->set_color(cols[0]);
                    else if (cols.size() > 1)
                        for (auto* m : part->family()) { m->fill_color = m->stroke_color = cols[0]; m->fill_gradient = m->stroke_gradient = cols; }
                }
            }, "matrix." + name + "(RED, GREEN): the entries of each " + by + " get a colour."));
        }
        v.push_back(Mth("add_background_to_entries", {P("color", PK::Color, nullptr)}, [](VMobject& t, auto& p, auto&) {
            MobPtr self;
            try { self = t.shared_from_this(); } catch (std::exception&) {}
            auto entries = self ? matrix_table_part(self, "get_entries") : nullptr;
            if (!entries) throw std::runtime_error("add_background_to_entries is a method of Matrix and Table");
            for (auto& e : entries->submobjects) {
                auto r = BackgroundRectangle(*e, 0, 0.75);
                if (p.is_set("color")) r->fill_color = r->stroke_color = p.color("color");
                e->submobjects.insert(e->submobjects.begin(), r);
                e->hidden_parts["background_rectangle"] = r;
            }
        }, "matrix.add_background_to_entries(): a black rectangle behind each entry."));
        auto at = P("pos", PK::Python, "(1, 1)", "(row, column), counted from 1");
        at.positional = true;
        v.push_back(Mth("add_highlighted_cell", {at, P("color", PK::Color, "#FFFF00"), Pf("fill_opacity", 0.75, 0, 1), Pf("buff", 0.0, 0, 2),
                         Pf("stroke_width", nullptr, 0, 20), Pf("stroke_opacity", nullptr, 0, 1), P("stroke_color", PK::Color, nullptr)},
                        [](VMobject& t, auto& p, auto&) {
            MobPtr self;
            try { self = t.shared_from_this(); } catch (std::exception&) {}
            if (!self || !self->attrs.count("t_rows")) throw std::runtime_error("add_highlighted_cell is a method of Table");
            std::vector<int> at = cell_position(p.is_set("pos") ? p.s("pos") : "(1, 1)");
            auto cell = table_cell(self, at);
            auto bg = BackgroundRectangle(*cell, p.f("buff", 0.0), p.f("fill_opacity", 0.75));
            bg->fill_color = bg->stroke_color = p.color("color", parse_color("#FFFF00"));
            if (p.is_set("stroke_width")) bg->stroke_width = p.f("stroke_width");  // **kwargs of BackgroundRectangle
            if (p.is_set("stroke_opacity")) bg->stroke_opacity = p.f("stroke_opacity");
            if (p.is_set("stroke_color")) bg->stroke_color = p.color("stroke_color");
            t.submobjects.insert(t.submobjects.begin(), bg);  // add_to_back
            matrix_table_part(self, "get_entries", at)->hidden_parts["background_rectangle"] = bg;
        }, "table.add_highlighted_cell((2, 2), color=GREEN): a coloured rectangle behind one cell."));
    }
    {
        // add_background_rectangle(color=None, opacity=0.75, **kwargs): BackgroundRectangle(self, color=color, fill_opacity=opacity, **kwargs)
        auto add_bg = [](VMobject& t, const ParamReader& p) {
            auto b = p.pair("buff", 0.0);
            RectangleExtras x;
            x.radius_is_list = p.raw("corner_radius").is_array();
            x.corner_radius = x.radius_is_list ? p.floats("corner_radius") : std::vector<double>{p.f("corner_radius")};
            auto r = BackgroundRectangle(t, b.first, b.second, p.f("opacity", 0.75), 0, &x);
            if (p.is_set("color")) r->set_color(p.color("color"));
            if (p.is_set("stroke_width")) r->stroke_width = p.f("stroke_width");
            if (p.is_set("stroke_opacity")) r->stroke_opacity = p.f("stroke_opacity");
            r->attrs["is_background_rectangle"] = 1;  // mobject.background_rectangle
            t.submobjects.insert(t.submobjects.begin(), r);
        };
        std::vector<ParamDef> bg_params = {P("color", PK::Color, nullptr), Pf("opacity", 0.75, 0, 1),
                                           [] { auto b = Pf("buff", nullptr, 0, 2); b.or_list = true; return b; }(), Pf("stroke_width", nullptr, 0, 20),
                                           Pf("stroke_opacity", nullptr, 0, 1), [] { auto r = Pf("corner_radius", nullptr, 0, 2); r.or_list = true; return r; }()};
        v.push_back(Mth("add_background_rectangle", bg_params, [add_bg](VMobject& t, auto& p, auto&) { add_bg(t, p); },
                        "mobject.add_background_rectangle(): a dark rectangle behind it."));
        // mobject.py:2151-2165: the same for every submobject / every family member with points
        v.push_back(Mth("add_background_rectangle_to_submobjects", bg_params, [add_bg](VMobject& t, auto& p, auto&) {
            auto subs = t.submobjects;
            for (auto& m : subs) add_bg(*m, p);
        }, "mobject.add_background_rectangle_to_submobjects(): a background rectangle behind each submobject."));
        v.push_back(Mth("add_background_rectangle_to_family_members_with_points", bg_params, [add_bg](VMobject& t, auto& p, auto&) {
            for (auto* m : t.family_with_points()) add_bg(*m, p);
        }, "mobject.add_background_rectangle_to_family_members_with_points()."));
    }
    v.push_back(Mth("put_start_and_end_on", {pos(Pv("start", V(LEFT))), pos(Pv("end", V(RIGHT)))}, [](VMobject& t, auto& p, BuildCtx& c) {
        Vec3 cs, ce;
        line_ends(t, cs, ce);
        if ((ce - cs).norm() < 1e-8) {
            if (t.type_name == "Line" && t.attrs.count("ln_arc")) {  // Line: rebuilt between the new ends first (a collapsed line has lost them)
                line_set_points_by_ends(t, p.vec("start"), p.vec("end"), t.attrs.at("ln_buff"), t.attrs.at("ln_arc"));
            } else if (c.warnings) {  // a closed loop or a zero-length mobject is only shifted to the start point
                c.warnings->push_back("put_start_and_end_on has been called on a closed loop or zero-length mobject. " + t.type_name +
                                      " will be shifted to start point instead.");
            }
        }
        put_start_and_end_on(t, p.vec("start"), p.vec("end"));  // an Arrow keeps its tip size (Arrow.scale)
    }, "line.put_start_and_end_on(start, end)"));
    // ---- Line: set_angle, set_path_arc, set_points_by_ends (line.py:118, 201, 266); Arc.move_arc_center_to (arc.py:430)
    v.push_back(Mth("set_angle", {pos(Pa("angle", PI / 4)), Pv("about_point", nullptr)}, [](VMobject& t, auto& p, auto&) {
        Vec3 s0, e0;
        line_ends(t, s0, e0);
        Vec3 d = e0 - s0;
        t.rotate(p.f("angle") - std::atan2(d.y, d.x), OUT, p.is_set("about_point") ? p.vec("about_point") : s0);
    }, "line.set_angle(angle): rotate about the start so that the line has this angle."));
    for (const char* name : {"generate_points", "init_points"})  // Line.generate_points(): set_points_by_ends(self.start, self.end, self.buff, self.path_arc)
        v.push_back(Mth(name, {}, [name](VMobject& t, auto&, BuildCtx& c) {
            if (!t.attrs.count("ln_arc")) {
                if (c.warnings) c.warnings->push_back(std::string(name) + "() is only available for Line; " + t.type_name + " was left as it is");
                return;
            }
            line_set_points_by_ends(t, Vec3(t.attrs.at("ln_sx"), t.attrs.at("ln_sy"), t.attrs.at("ln_sz")),
                                    Vec3(t.attrs.at("ln_ex"), t.attrs.at("ln_ey"), t.attrs.at("ln_ez")), t.attrs.at("ln_buff"), t.attrs.at("ln_arc"));
        }, "line.generate_points(): the points again from line.start, line.end, line.buff and line.path_arc."));
    v.push_back(Mth("set_path_arc", {pos(Pa("new_value", 0.0))}, [](VMobject& t, auto& p, BuildCtx& c) {
        if (!t.attrs.count("ln_arc")) {  // Line and what is made from it (Arrow, DashedLine, TangentLine): only the own points change
            if (c.warnings) c.warnings->push_back("set_path_arc is only available for Line; " + t.type_name + " was left as it is");
            return;
        }
        t.attrs["ln_arc"] = p.f("new_value");  // init_points(): generate_points() from the stored start / end
        line_set_points_by_ends(t, Vec3(t.attrs.at("ln_sx"), t.attrs.at("ln_sy"), t.attrs.at("ln_sz")),
                                Vec3(t.attrs.at("ln_ex"), t.attrs.at("ln_ey"), t.attrs.at("ln_ez")), t.attrs.at("ln_buff"), t.attrs.at("ln_arc"));
    }, "line.set_path_arc(angle): make the line an arc of this angle (0: straight)."));
    {
        auto Pend2 = [](const char* n, const Vec3& def) { auto q = Pmp(n); q.required = false; q.def = V(def); return q; };
        v.push_back(Mth("set_points_by_ends", {pos(Pend2("start", LEFT)), pos(Pend2("end", RIGHT)), pos(Pf("buff", 0.0, 0, 2)), pos(Pa("path_arc", 0.0))},
                        [](VMobject& t, auto& p, BuildCtx& c) {
            if (!t.attrs.count("ln_arc")) {
                if (c.warnings) c.warnings->push_back("set_points_by_ends is only available for Line; " + t.type_name + " was left as it is");
                return;
            }
            Vec3 s0, e0;
            line_endpoints(p, c, s0, e0);  // a mobject end is its boundary point towards the other end
            // like Manim: path_arc decides whether it is an arc, the angle is the line's own path_arc
            double arc = p.f("path_arc") != 0 ? t.attrs.at("ln_arc") : 0;  // (line.py:118: the argument is only asked whether it is 0)
            line_set_points_by_ends(t, s0, e0, p.f("buff"), arc);
        }, "line.set_points_by_ends(start, end, buff=0, path_arc=0): new points between start and end (points or objects)."));
    }
    v.push_back(Mth("set_direction", {pos(Pv("direction", V(OUT)))}, [](VMobject& t, auto& p, auto&) {
        if (t.type_name != "Cone" && t.type_name != "Cylinder" && t.type_name != "Line3D" && t.type_name != "Arrow3D")
            throw std::runtime_error("set_direction is a method of Cone and Cylinder");
        set_direction(t, p.vec("direction"));
    }, "cone.set_direction(direction) / cylinder.set_direction(direction): turn the solid to point that way."));
    v.push_back(Mth("pop_tips", {}, [](VMobject& t, auto&, auto&) {  // TipableVMobject.pop_tips(): the tips come off, the ends stay
        Vec3 s0, e0;
        line_ends(t, s0, e0);
        size_t before = t.submobjects.size();
        MobPtr tip = current_tip(t, false), start_tip = current_tip(t, true);  // only self.tip and self.start_tip
        t.submobjects.erase(std::remove_if(t.submobjects.begin(), t.submobjects.end(), [&](const MobPtr& c) { return c == tip || c == start_tip; }), t.submobjects.end());
        if (t.submobjects.size() != before) put_start_and_end_on(t, s0, e0);
    }, "arrow.pop_tips(): takes the tips off."));
    v.push_back(Mth("move_arc_center_to", {pos(Pv("point", V(ORIGIN)))}, [](VMobject& t, auto& p, auto&) {
        Vec3 c0;
        arc_center_of(t, c0);
        t.shift(p.vec("point") - c0);
    }, "arc.move_arc_center_to(point): shift so that the centre of the arc is there."));
    {
        auto colors = P("colors", PK::StringList, json::array({"BLUE_D", "BLUE_E"}), "the colours of the checkerboard");
        colors.positional = colors.variadic = colors.raw = true;
        v.push_back(Mth("set_fill_by_checkerboard", {colors, Pf("opacity", nullptr, 0, 1)}, [](VMobject& t, auto& p, auto&) {
            std::vector<Color> cols;
            for (auto& s : p.strings("colors")) { auto c = colors_in(s); if (!c.empty()) cols.push_back(c[0]); }
            if (cols.empty()) throw std::runtime_error("set_fill_by_checkerboard needs at least one colour");
            for (auto& face : t.submobjects) {  // face (u_index + v_index) % n_colors
                auto u = face->attrs.find("u_index"), w = face->attrs.find("v_index");
                if (u == face->attrs.end() || w == face->attrs.end()) continue;
                face->set_fill(cols[(size_t)((long long)(u->second + w->second) % (long long)cols.size())], p.is_set("opacity") ? p.f("opacity") : -1);
            }
        }, "surface.set_fill_by_checkerboard(RED, BLUE, opacity=0.5): the faces take these colours in turn."));
    }
    auto Ptip = Pm("tip");
    Ptip.required = false;
    v.push_back(Mth("add_tip", {Ptip, pos(P("tip_shape", PK::Python, nullptr, "a tip class, e.g. ArrowCircleFilledTip or StealthTip")),
                                pos(Pf("tip_length", nullptr, 0.01, 2)), pos(Pf("tip_width", nullptr, 0.01, 2)), pos(P("at_start", PK::Bool, false))},
                    [](VMobject& t, auto& p, BuildCtx& c) {
                        if (p.is_set("tip") && !p.s("tip").empty()) {  // add_tip(tip=StealthTip(color=RED)): that tip, positioned
                            auto tip = c.lookup(p.s("tip"));
                            if (!tip) throw std::runtime_error("add_tip: there is no object named '" + p.s("tip") + "'");
                            add_tip(t, tip->copy(), p.b("at_start"));
                            return;
                        }
                        add_tip(t, p.s("tip_shape"), p.is_set("tip_length") ? p.f("tip_length") : -1, p.is_set("tip_width") ? p.f("tip_width") : -1,
                                p.b("at_start"), kept_tip_style(t));
                    }, "line.add_tip(tip, tip_shape, tip_length, tip_width, at_start): an arrow tip on a line or an arc."));
    v.push_back(Mth("set_length", {pos(Pf("length", 2.0, 0.1, 14))}, [](VMobject& t, auto& p, auto&) {
        Vec3 s, e;
        line_ends(t, s, e);
        double len = (e - s).norm();
        if (len <= 1e-12) return;
        if (t.attrs.count("arrow")) arrow_scale(t, p.f("length") / len);
        else t.scale(p.f("length") / len);
    }, "line.set_length(length)"));
    v.push_back(Mth("set_points_as_corners", {pos(P("points", PK::PointList, json::array({V(LEFT), V(UP), V(RIGHT)})))},
                    [](VMobject& t, auto& p, auto&) { t.set_points_as_corners(p.points("points")); },
                    "vmobject.set_points_as_corners(points): straight lines through the points."));
    v.push_back(Mth("set_points_smoothly", {pos(P("points", PK::PointList, json::array({V(LEFT), V(UP), V(RIGHT)})))},
                    [](VMobject& t, auto& p, auto&) { t.set_points_as_corners(p.points("points")); t.make_smooth(); },
                    "vmobject.set_points_smoothly(points): a smooth curve through the points."));
    // ---- path building (vectorized_mobject.py:796-1112)
    {
        auto pts = [](const char* n) { return pos(P(n, PK::PointList, json::array())); };
        v.push_back(Mth("set_points", {pts("points")}, [](VMobject& t, auto& p, auto&) { t.points = p.points("points"); },
                        "vmobject.set_points(points): the raw Bezier points (anchor, handle, handle, anchor, ...)."));
        v.push_back(Mth("append_points", {pts("new_points")}, [](VMobject& t, auto& p, auto&) {
            auto n = p.points("new_points");
            t.points.insert(t.points.end(), n.begin(), n.end());
        }, "vmobject.append_points(new_points)"));
        v.push_back(Mth("clear_points", {}, [](VMobject& t, auto&, auto&) { t.clear_points(); }, "vmobject.clear_points()"));
        v.push_back(Mth("start_new_path", {pos(Pv("point", V(ORIGIN)))}, [](VMobject& t, auto& p, auto&) { t.start_new_path(p.vec("point")); },
                        "vmobject.start_new_path(point): begin a new subpath at this point."));
        v.push_back(Mth("add_line_to", {pos(Pv("point", V(ORIGIN)))}, [](VMobject& t, auto& p, auto&) { t.add_line_to_checked(p.vec("point")); },
                        "vmobject.add_line_to(point): a straight line from the end of the path."));
        v.push_back(Mth("add_cubic_bezier_curve_to", {pos(Pv("handle1", V(ORIGIN))), pos(Pv("handle2", V(ORIGIN))), pos(Pv("anchor", V(ORIGIN)))},
                        [](VMobject& t, auto& p, auto&) { t.add_cubic_bezier_curve_to(p.vec("handle1"), p.vec("handle2"), p.vec("anchor")); },
                        "vmobject.add_cubic_bezier_curve_to(handle1, handle2, anchor)"));
        v.push_back(Mth("add_cubic_bezier_curve", {pos(Pv("anchor1", V(ORIGIN))), pos(Pv("handle1", V(ORIGIN))), pos(Pv("handle2", V(ORIGIN))),
                                                   pos(Pv("anchor2", V(ORIGIN)))},
                        [](VMobject& t, auto& p, auto&) {
                            t.points.insert(t.points.end(), {p.vec("anchor1"), p.vec("handle1"), p.vec("handle2"), p.vec("anchor2")});
                        }, "vmobject.add_cubic_bezier_curve(anchor1, handle1, handle2, anchor2)"));
        v.push_back(Mth("add_quadratic_bezier_curve_to", {pos(Pv("handle", V(ORIGIN))), pos(Pv("anchor", V(ORIGIN)))},
                        [](VMobject& t, auto& p, auto&) { t.add_quadratic_bezier_curve_to(p.vec("handle"), p.vec("anchor")); },
                        "vmobject.add_quadratic_bezier_curve_to(handle, anchor)"));
        auto smooth = P("points", PK::PointList, json::array());
        smooth.positional = smooth.variadic = true;
        v.push_back(Mth("add_smooth_curve_to", {smooth}, [](VMobject& t, auto& p, auto&) { t.add_smooth_curve_to(p.points("points")); },
                        "vmobject.add_smooth_curve_to(anchor) or (handle, anchor): continue smoothly."));
        v.push_back(Mth("add_points_as_corners", {pts("points")}, [](VMobject& t, auto& p, auto&) { t.add_points_as_corners(p.points("points")); },
                        "vmobject.add_points_as_corners(points): straight lines through the points, from the end of the path."));
        v.push_back(Mth("close_path", {}, [](VMobject& t, auto&, auto&) { t.close_path(); }, "vmobject.close_path()"));
        v.push_back(Mth("add_subpath", {pts("points")}, [](VMobject& t, auto& p, auto&) {
            auto n = p.points("points");
            if (n.size() % 4) throw std::runtime_error("add_subpath: the number of points must be a multiple of 4");
            t.points.insert(t.points.end(), n.begin(), n.end());
        }, "vmobject.add_subpath(points)"));
    }
    v.push_back(Mth("reverse_direction", {}, [](VMobject& t, auto&, auto&) { t.reverse_points(); }, "vmobject.reverse_direction()"));
    // VMobject.force_direction (vectorized_mobject.py:2161): reversed when shoelace_direction(get_start_anchors()) is the other one
    v.push_back(Mth("force_direction", {pos(P("target_direction", PK::String, "CW", "\"CW\" or \"CCW\""))}, [](VMobject& t, auto& p, auto&) {
        std::string want = p.s("target_direction", "CW");
        if (want != "CW" && want != "CCW") throw std::runtime_error("Invalid input for force_direction. Use \"CW\" or \"CCW\"");
        double area = 0;
        for (size_t i = 0; i + 4 < t.points.size(); i += 4) area += (t.points[i + 4].x - t.points[i].x) * (t.points[i].y + t.points[i + 4].y) / 2;
        if ((area > 0 ? "CW" : "CCW") != want) t.reverse_points();
    }, "vmobject.force_direction(\"CW\"): the path runs clockwise (or \"CCW\")."));
    // VMobject.append_vectorized_mobject (:1210): the points of the other one are appended (a path that was only begun is dropped)
    v.push_back(Mth("append_vectorized_mobject", {pos(Pm("vectorized_mobject"))}, [other](VMobject& t, auto& p, BuildCtx& c) {
        auto o = other(c, p, "vectorized_mobject");
        if (!o) throw std::runtime_error("append_vectorized_mobject: there is no object named '" + p.s("vectorized_mobject") + "'");
        if (t.has_new_path_started()) t.points.pop_back();
        t.points.insert(t.points.end(), o->points.begin(), o->points.end());
    }, "vmobject.append_vectorized_mobject(other): the path of the other object becomes a part of this one."));
    // VMobject.scale_handle_to_anchor_distances (:1245): every handle moves to factor times its distance from its anchor
    v.push_back(Mth("scale_handle_to_anchor_distances", {pos(Pf("factor", 1.0, 0, 10))}, [](VMobject& t, auto& p, auto&) {
        double k = p.f("factor", 1.0);
        for (auto* m : t.family_with_points())
            for (size_t i = 0; i + 3 < m->points.size(); i += 4) {
                m->points[i + 1] = m->points[i] + (m->points[i + 1] - m->points[i]) * k;
                m->points[i + 2] = m->points[i + 3] + (m->points[i + 2] - m->points[i + 3]) * k;
            }
    }, "vmobject.scale_handle_to_anchor_distances(factor)"));
    {
        auto pl = [](const char* n) { return pos(P(n, PK::PointList, json::array())); };
        // VMobject.set_anchors_and_handles (:821): curve k is anchors1[k], handles1[k], handles2[k], anchors2[k]
        v.push_back(Mth("set_anchors_and_handles", {pl("anchors1"), pl("handles1"), pl("handles2"), pl("anchors2")}, [](VMobject& t, auto& p, auto&) {
            auto a1 = p.points("anchors1"), h1 = p.points("handles1"), h2 = p.points("handles2"), a2 = p.points("anchors2");
            if (a1.size() != h1.size() || a1.size() != h2.size() || a1.size() != a2.size()) throw std::runtime_error("set_anchors_and_handles: the four lists must be equally long");
            t.points.clear();
            for (size_t i = 0; i < a1.size(); ++i) t.points.insert(t.points.end(), {a1[i], h1[i], h2[i], a2[i]});
        }, "vmobject.set_anchors_and_handles(anchors1, handles1, handles2, anchors2)"));
    }
    // VectorizedPoint.set_location (:2783): set_points([new_loc])
    v.push_back(Mth("set_location", {pos(Pv("new_loc", V(ORIGIN)))}, [](VMobject& t, auto& p, auto&) { t.points = {p.vec("new_loc")}; },
                    "point.set_location(new_loc): a VectorizedPoint moves there."));
    v.push_back(Mth("apply_matrix", {pos(P("matrix", PK::Python, "[[1, 1], [0, 1]]", "2 x 2 or 3 x 3")), Pv("about_point", nullptr), Pv("about_edge", nullptr)},
                    [](VMobject& t, auto& p, auto&) {
        Vec3 about_q = ORIGIN;  // apply_matrix works about the origin unless about_point / about_edge is given
        if (p.is_set("about_point") || p.is_set("about_edge")) about_q = about(t, p);
        // full_matrix[:rows, :cols] = matrix: any shape up to 3 x 3, placed into the identity (mobject.py:1618)
        auto rows = matrix_rows(p.s("matrix"), "apply_matrix");
        double m[3][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
        if (rows.empty() || rows.size() > 3) throw std::runtime_error("apply_matrix: the matrix has more than 3 rows");
        for (size_t r = 0; r < rows.size(); ++r) {
            if (rows[r].size() != rows[0].size() || rows[r].empty() || rows[r].size() > 3) throw std::runtime_error("apply_matrix: the rows must have the same length, 3 at most");
            for (size_t c = 0; c < rows[r].size(); ++c) m[r][c] = rows[r][c];
        }

        t.apply_points([&](const Vec3& q0) {
            Vec3 q = q0 - about_q;
            return Vec3(m[0][0] * q.x + m[0][1] * q.y + m[0][2] * q.z, m[1][0] * q.x + m[1][1] * q.y + m[1][2] * q.z,
                        m[2][0] * q.x + m[2][1] * q.y + m[2][2] * q.z) + about_q;
        });
    }, "mobject.apply_matrix(matrix): a linear map about the origin."));
    v.push_back(Mth("apply_function", {pos(P("function", PK::Python, "lambda p: p + 0.2 * np.sin(p[1]) * RIGHT", "a Python lambda point -> point")),
                                       Pv("about_point", nullptr), Pv("about_edge", nullptr)},
                    [](VMobject& t, auto& p, auto&) {
                        Lambda f(p.s("function"));
                        // VMobject.apply_function drops about_point / about_edge (vectorized_mobject.py:1227); a Group uses them
                        Vec3 q = ORIGIN;
                        if (!t.is_vmobject() && (p.is_set("about_point") || p.is_set("about_edge"))) q = about(t, p);
                        t.apply_function([&](const Vec3& pt) { return f.map(pt - q) + q; });
                    },
                    "mobject.apply_function(lambda p: ...): moves every point."));
    v.push_back(Mth("apply_complex_function", {pos(P("function", PK::Python, "lambda z: z**2", "a Python lambda complex -> complex")), Pv("about_point", nullptr),
                                               Pv("about_edge", nullptr)},
                    [](VMobject& t, auto& p, auto&) {
                        Lambda f(p.s("function"));
                        Vec3 q = ORIGIN;  // apply_function: about the origin unless about_point / about_edge is given
                        if (!t.is_vmobject() && (p.is_set("about_point") || p.is_set("about_edge"))) q = about(t, p);  // (a VMobject drops them)
                        t.apply_function([&](const Vec3& pt) {

                            Vec3 r = pt - q, o = r;
                            f.complex_map(r.x, r.y, 0, o.x, o.y);  // R3_func: the z coordinate stays
                            return Vec3(o.x, o.y, r.z) + q;
                        });
                    }, "mobject.apply_complex_function(lambda z: z**2): x and y are the real and imaginary part."));
    v.push_back(Mth("space_out_submobjects", {pos(Pf("factor", 1.5, 0.1, 5)), Pv("about_point", nullptr), Pv("about_edge", nullptr)},
                    [](VMobject& t, auto& p, auto&) {
                        double f = p.f("factor", 1.5);
                        t.scale(f, about(t, p));
                        auto subs = t.submobjects;
                        for (auto& s : subs) s->scale(1.0 / f);  // (each about its own centre)
                    }, "mobject.space_out_submobjects(factor=1.5): the parts move apart, they keep their size."));
    v.push_back(Mth("stretch_about_point", {pos(Pf("factor", 2.0, 0, 5)), pos(Pi("dim", 0, 0, 2)), pos(Pv("point", V(ORIGIN)))},
                    [](VMobject& t, auto& p, auto&) {
                        int dim = p.i("dim");
                        double f = p.f("factor");
                        Vec3 q = p.vec("point", ORIGIN);
                        t.apply_points([&](const Vec3& pt) {
                            Vec3 r = pt;
                            double& c = dim == 0 ? r.x : dim == 1 ? r.y : r.z;
                            c = coord(q, dim) + f * (c - coord(q, dim));
                            return r;
                        });
                    }, "mobject.stretch_about_point(factor, dim, point)"));
    v.push_back(Mth("pose_at_angle", {Pv("about_point", nullptr), Pv("about_edge", nullptr)},
                    [](VMobject& t, auto& p, auto&) { t.rotate(TAU / 14, RIGHT + UP, about(t, p)); },
                    "mobject.pose_at_angle(): rotated by TAU / 14 about RIGHT + UP (a 3D look)."));
    v.push_back(Mth("align_on_border", {pos(Pv("direction", V(LEFT))), pos(Pf("buff", 0.5, 0, 2))},
                    [](VMobject& t, auto& p, auto&) { t.to_edge(p.vec("direction"), p.f("buff")); },
                    "mobject.align_on_border(direction, buff): what to_edge does."));
    v.push_back(Mth("apply_function_to_position", {pos(P("function", PK::Python, "lambda p: p + RIGHT", "a Python lambda point -> point"))},
                    [](VMobject& t, auto& p, auto&) { Lambda f(p.s("function")); t.move_to(f.map(t.get_center())); },
                    "mobject.apply_function_to_position(f): moves the centre to f(centre)."));
    v.push_back(Mth("apply_function_to_submobject_positions", {pos(P("function", PK::Python, "lambda p: p + RIGHT", "a Python lambda point -> point"))},
                    [](VMobject& t, auto& p, auto&) {
                        Lambda f(p.s("function"));
                        auto subs = t.submobjects;
                        for (auto& s : subs) s->move_to(f.map(s->get_center()));
                    }, "mobject.apply_function_to_submobject_positions(f): each submobject's centre goes to f(centre)."));
    v.push_back(Mth("reverse_points", {}, [](VMobject& t, auto&, auto&) { for (auto* m : t.family_with_points()) m->reverse_points(); },
                    "mobject.reverse_points(): the point arrays of every part are reversed."));
    v.push_back(Mth("repeat", {pos(Pi("count", 2, 1, 20))}, [](VMobject& t, auto& p, auto&) {
        int count = p.i("count", 2);
        if (count < 1) throw std::runtime_error("reduce() of empty iterable with no initial value");
        for (auto* m : t.family_with_points()) {
            auto base = m->points;
            for (int k = 1; k < count; ++k) m->points.insert(m->points.end(), base.begin(), base.end());
        }
    }, "mobject.repeat(count): the points are repeated (makes transitions nicer)."));
    v.push_back(Mth("match_updaters", {pos(Pm("mobject"))}, [other](VMobject& t, auto& p, BuildCtx& c) {
        auto o = other(c, p, "mobject");
        if (!o) return;
        for (auto* f : t.family()) { f->updaters.clear(); f->updater_sources.clear(); }  // clear_updaters(), then the updaters of the other (not its parts)
        auto copy = o->updaters;
        auto sources = o->updater_sources;
        sources.resize(copy.size());
        t.updaters.insert(t.updaters.end(), copy.begin(), copy.end());
        t.updater_sources.insert(t.updater_sources.end(), sources.begin(), sources.end());
    }, "mobject.match_updaters(other): the updaters of the other object replace this one's."));
    v.push_back(Mth("set_z", {pos(Pf("z", 0.0, -8, 8)), Pv("direction", V(ORIGIN))},
                    [](VMobject& t, auto& p, auto&) { set_coord(t, p.f("z"), 2, p.vec("direction", ORIGIN)); }, "mobject.set_z(value)"));
    for (int dim : {1, 0})
        v.push_back(Mth(dim ? "divide_horizontally" : "divide_vertically",
                        {pos(P("p_list", PK::FloatList, json::array({0.5}))), P("colors", PK::Python, nullptr, "a list of colours"),
                         Pv("vect", V(dim ? DOWN : RIGHT))},
                        [dim](VMobject& t, auto& p, auto&) {
                            auto colors = p.is_set("colors") ? colors_in(p.s("colors"))
                                        : dim ? std::vector<Color>{parse_color("GREEN_E"), parse_color("BLUE_E")}
                                              : std::vector<Color>{parse_color("MAROON_B"), parse_color("YELLOW")};
                            sample_space_divide(t, p.floats("p_list"), dim, colors, p.vec("vect", dim ? DOWN : RIGHT));
                        }, "SampleSpace: split the rectangle into parts with these proportions."));
    v.push_back(Mth("add_title", {pos(P("title", PK::String, "Sample space")), Pf("buff", 0.25, 0, 2)}, [](VMobject& t, auto& p, auto&) {
        if (t.type_name != "SampleSpace") throw std::runtime_error("add_title() needs a SampleSpace");
        sample_space_add_title(t, p.s("title", "Sample space"), p.f("buff", 0.25));
    }, "space.add_title(\"title\"): a Tex above the SampleSpace."));
    v.push_back(Mth("add_braces_and_labels", {}, [](VMobject& t, auto&, auto&) {
        if (t.type_name != "SampleSpace") throw std::runtime_error("add_braces_and_labels() needs a SampleSpace");
        sample_space_add_braces_and_labels(t);
    }, "space.add_braces_and_labels(): the braces and labels made by get_*_braces_and_labels are added."));
    v.push_back(Mth("add_label", {pos(P("label", PK::String, ""))}, [](VMobject&, auto&, auto&) {},
                    "space.add_label(label): Manim only remembers the text (self.label)."));
    // VMobject.set_color / set_fill / set_stroke / set_background_stroke / set_style (vectorized_mobject.py:282-432): a colour list is a
    // gradient, family=False leaves the submobjects alone, background=True is the stroke behind the fill
    auto nodes_of = [](VMobject& t, const ParamReader& p) { return p.b("family", true) ? t.family() : std::vector<VMobject*>{&t}; };
    v.push_back(Mth("set_color", {pos(P("color", PK::Color, "#FFFF00")), P("family", PK::Bool, true), P("alpha", PK::Float, nullptr, "ImageMobject only: the alpha of every pixel")},
                    [nodes_of](VMobject& t, auto& p, auto&) {
                        auto cols = p.colors("color");
                        // ImageMobject.set_color(color, alpha=None, family=True): pixel_array[:, :, 3] = int(255 * alpha)
                        const double alpha = t.image && p.is_set("alpha") ? p.f("alpha", 1.0) : -1;
                        for (auto* m : nodes_of(t, p)) { set_fill_node(*m, cols, false, 0); set_stroke_node(*m, cols, false, 0, false, 0, false); if (m->image && !cols.empty()) m->tint_image(cols[0], alpha); }
                        for (auto* m : nodes_of(t, p)) if (m->point_cloud) { m->point_colors.clear(); m->stroke_opacity = 1; }  // PMobject.set_color: every row of rgbas, alpha 1
                    }, "mobject.set_color(RED) or set_color([RED, BLUE]): fill and stroke (a list is a gradient)."));
    // Mobject.fade_to (mobject.py:2248): every part with points goes a part of the way to the colour (opacities stay)
    v.push_back(Mth("fade_to", {pos(P("color", PK::Color, "#000000")), pos(Pf("alpha", 0.5, 0, 1)), P("family", PK::Bool, true)},
                    [](VMobject& t, auto& p, auto&) {
                        Color target = p.color("color", parse_color("BLACK"));
                        double alpha = p.f("alpha", 0.5);
                        std::function<void(VMobject&, bool)> fade = [&](VMobject& m, bool family) {
                            if (m.point_cloud) {  // PMobject.fade_to: rgbas = interpolate(rgbas, color, alpha)
                                for (auto& c : m.point_colors) { c.a *= m.stroke_opacity; c = Color::interp(c, target, alpha); }
                                m.stroke_color = Color::interp(m.stroke_color, target, alpha);
                                m.stroke_opacity = m.point_colors.empty() ? m.stroke_opacity * (1 - alpha) + alpha : 1;
                            } else if (!m.points.empty()) {
                                Color c = Color::interp(m.get_color(), target, alpha);
                                set_fill_node(m, {c}, false, 0);
                                set_stroke_node(m, {c}, false, 0, false, 0, false);
                            }
                            if (family) for (auto& s : m.submobjects) fade(*s, true);  // (the recursion always uses family=True)
                        };
                        fade(t, p.b("family", true));
                    }, "mobject.fade_to(BLACK, 0.5): the colour goes half-way to the other colour."));
    // Mobject.to_original_color: set_color(self.color), the colour the mobject was made with
    v.push_back(Mth("to_original_color", {}, [](VMobject& t, auto&, auto&) {
        Color c = parse_color("WHITE");
        if (t.attrs.count("orig_color_r")) c = Color{t.attrs["orig_color_r"], t.attrs["orig_color_g"], t.attrs["orig_color_b"], 1};
        t.set_color(c);
    }, "mobject.to_original_color(): back to the colour it was made with."));
    // Manim's defaults are None: what is not given stays as it is
    auto opacity_rows = Pf("opacity", nullptr, 0, 1);
    opacity_rows.or_list = true;  // set_fill([RED, GREEN], [0.2, 1]): generate_rgbas_array pairs colours and opacities
    v.push_back(Mth("set_fill", {pos(P("color", PK::Color, nullptr)), pos(opacity_rows), P("family", PK::Bool, true)},
                    [nodes_of](VMobject& t, auto& p, auto&) {
                        // Group is a plain Mobject: it has no set_fill, and Mobject.__getattr__ makes of set_fill(RED) the
                        // attribute `fill` (mobject.py:735); the members keep their style
                        if (t.type_name == "Group" || t.type_name == "PGroup") return;
                        auto cols = p.colors("color");
                        auto ops = p.floats("opacity");  // (a list of opacities: one per row)
                        for (auto* m : nodes_of(t, p)) set_fill_node(*m, cols, p.is_set("opacity"), p.f("opacity"), &ops);
                    }, "mobject.set_fill(color, opacity, family=True)"));
    v.push_back(Mth("set_stroke", {pos(P("color", PK::Color, nullptr)), pos(Pf("width", nullptr, 0, 20)), opacity_rows,
                                   P("background", PK::Bool, false), P("family", PK::Bool, true)},
                    [nodes_of](VMobject& t, auto& p, auto&) {
                        if (t.type_name == "Group" || t.type_name == "PGroup") return;  // (as set_fill: not a method of Group)
                        auto cols = p.colors("color");
                        auto ops = p.floats("opacity");
                        for (auto* m : nodes_of(t, p))
                            set_stroke_node(*m, cols, p.is_set("width"), p.f("width"), p.is_set("opacity"), p.f("opacity"), p.b("background"), &ops);
                    }, "mobject.set_stroke(color, width, opacity, background=False, family=True)"));
    v.push_back(Mth("set_background_stroke", {pos(P("color", PK::Color, nullptr)), pos(Pf("width", nullptr, 0, 20)), opacity_rows,
                                              P("family", PK::Bool, true)},
                    [nodes_of](VMobject& t, auto& p, auto&) {
                        auto cols = p.colors("color");
                        auto ops = p.floats("opacity");
                        for (auto* m : nodes_of(t, p)) set_stroke_node(*m, cols, p.is_set("width"), p.f("width"), p.is_set("opacity"), p.f("opacity"), true, &ops);
                    }, "mobject.set_background_stroke(color=BLACK, width=8): a stroke behind the fill (set_stroke(background=True))."));
    v.push_back(Mth("set_style", {P("fill_color", PK::Color, nullptr), Pf("fill_opacity", nullptr, 0, 1), P("stroke_color", PK::Color, nullptr),
                                  Pf("stroke_width", nullptr, 0, 20), Pf("stroke_opacity", nullptr, 0, 1),
                                  P("background_stroke_color", PK::Color, nullptr), Pf("background_stroke_width", nullptr, 0, 20),
                                  Pf("background_stroke_opacity", nullptr, 0, 1), Pf("sheen_factor", nullptr, -1, 1), Pv("sheen_direction", nullptr),
                                  P("family", PK::Bool, true)},
                    [nodes_of](VMobject& t, auto& p, auto&) {
                        auto fc = p.colors("fill_color"), sc = p.colors("stroke_color"), bc = p.colors("background_stroke_color");
                        if (t.type_name == "BackgroundRectangle") {
                            // BackgroundRectangle.set_style(fill_opacity, **kwargs): black, no stroke, that opacity; every other keyword is dropped
                            for (auto* m : t.family()) {
                                m->fill_gradient.clear(); m->stroke_gradient.clear();
                                set_fill_node(*m, {Color{0, 0, 0, 1}}, p.is_set("fill_opacity"), p.f("fill_opacity"));
                                set_stroke_node(*m, {Color{0, 0, 0, 1}}, true, 0, false, 0, false);
                            }
                            return;
                        }
                        for (auto* m : nodes_of(t, p)) {
                            set_fill_node(*m, fc, p.is_set("fill_opacity"), p.f("fill_opacity"));
                            set_stroke_node(*m, sc, p.is_set("stroke_width"), p.f("stroke_width"), p.is_set("stroke_opacity"), p.f("stroke_opacity"), false);
                            set_stroke_node(*m, bc, p.is_set("background_stroke_width"), p.f("background_stroke_width"),
                                            p.is_set("background_stroke_opacity"), p.f("background_stroke_opacity"), true);
                        }
                        if (p.is_set("sheen_factor") && p.f("sheen_factor") != 0) {  // "if sheen_factor:" set_sheen(factor, direction, family)
                            Vec3 d = p.vec("sheen_direction");
                            t.set_sheen(p.f("sheen_factor"), p.is_set("sheen_direction") ? &d : nullptr, p.b("family", true));
                        }
                    }, "mobject.set_style(fill_opacity=1, stroke_width=2, ...): what is given changes, the rest stays."));
    v.push_back(Mth("set_shade_in_3d", {pos(P("value", PK::Bool, true)), P("z_index_as_group", PK::Bool, false)},
                    [](VMobject& t, auto& p, auto&) { for (auto* m : t.family()) m->shade_in_3d = p.b("value", true); },
                    "mobject.set_shade_in_3d(): the shape is shaded by the light and depth-sorted in a 3D scene."));
    v.push_back(Mth("set_sheen", {pos(Pf("factor", 0.0, -1, 1)), pos(P("direction", PK::Vec3, nullptr)), P("family", PK::Bool, true)},
                    [](VMobject& t, auto& p, auto&) {
                        Vec3 d = p.vec("direction");
                        t.set_sheen(p.f("factor"), p.is_set("direction") ? &d : nullptr, p.b("family", true));
                    },
                    "mobject.set_sheen(0.3, UL): a second colour, brighter (or darker if negative) by this much, towards a direction."));
    v.push_back(Mth("set_sheen_direction", {pos(Pv("direction", V(Vec3{-1, 1, 0}))), P("family", PK::Bool, true)},
                    [nodes_of](VMobject& t, auto& p, auto&) { for (auto* m : nodes_of(t, p)) m->sheen_direction = p.vec("direction"); },
                    "mobject.set_sheen_direction(UP)"));
    v.push_back(Mth("rotate_sheen_direction", {pos(Pa("angle", PI / 2)), Pv("axis", V(OUT)), P("family", PK::Bool, true)},
                    [nodes_of](VMobject& t, auto& p, auto&) {
                        for (auto* m : nodes_of(t, p)) m->sheen_direction = rotate_vec(m->sheen_direction, p.f("angle"), p.vec("axis", OUT));
                    }, "mobject.rotate_sheen_direction(angle)"));
    v.push_back(Mth("set_cap_style", {pos(P("cap_style", PK::Python, "CapStyleType.AUTO", "CapStyleType.AUTO, ROUND, BUTT or SQUARE"))},
                    [](VMobject& t, auto& p, auto&) { t.cap_style = cap_style_of(p.s("cap_style", "AUTO")); },  // (this mobject only, as Manim)
                    "mobject.set_cap_style(CapStyleType.ROUND): the ends of the strokes."));
    // VMobject.set_opacity(opacity, family=True) / fade(darkness, family=True): family=False leaves the submobjects alone
    v.push_back(Mth("set_opacity", {pos(Pf("opacity", 0.5, 0, 1)), P("family", PK::Bool, true)}, [](VMobject& t, auto& p, auto&) {
        if (p.b("family", true)) { t.set_opacity(p.f("opacity")); return; }
        if (t.point_cloud || t.type_name == "Group" || t.type_name == "PGroup") return;
        t.fill_opacity = t.stroke_opacity = t.background_stroke_opacity = p.f("opacity");
        t.fill_opacities.clear(); t.stroke_opacities.clear();
    }));
    v.push_back(Mth("fade", {pos(Pf("darkness", 0.5, 0, 1)), P("family", PK::Bool, true)}, [](VMobject& t, auto& p, auto&) {
        if (p.b("family", true)) { t.fade(p.f("darkness")); return; }
        if (t.point_cloud) return;
        double k = 1 - p.f("darkness");
        if (t.image) { t.fill_opacity = t.stroke_opacity = k; return; }
        t.fill_opacity *= k; t.stroke_opacity *= k; t.background_stroke_opacity *= k;
        t.fill_opacities.clear(); t.stroke_opacities.clear();
    },
                    "mobject.fade(darkness) - make it more transparent."));
    v.push_back(Mth("set_z_index", {pos(Pf("z_index_value", 1.0, -10, 10)), P("family", PK::Bool, true)},
                    [](VMobject& t, auto& p, auto&) {
                        if (p.b("family", true)) { for (auto* x : t.family()) x->z_index = p.f("z_index_value"); }
                        else t.z_index = p.f("z_index_value");
                    }));

    // ---- groups
    for (const char* arrange_name : {"arrange", "arrange_submobjects"}) {  // (arrange_submobjects: the old name, mobject.py:3072)
    auto sub = Pm("submobject_to_align", false); sub.required = false;
    v.push_back(Mth(arrange_name, {pos(Pv("direction", V(RIGHT))), pos(Pf("buff", 0.25, 0, 2)), pos(P("center", PK::Bool, true)),
                                Pv("aligned_edge", V(ORIGIN)), Pv("coor_mask", V(Vec3{1, 1, 1})),
                                Pi("index_of_submobject_to_align", nullptr, -100, 100), sub},
                    [](VMobject& t, auto& p, BuildCtx& c) {
                        // m2.next_to(m1, direction, buff, **kwargs) for every neighbouring pair (mobject.py:2737-2765)
                        Vec3 dir = p.vec("direction"), edge = p.vec("aligned_edge", ORIGIN), mask = p.vec("coor_mask", Vec3{1, 1, 1});
                        bool by_index = p.is_set("index_of_submobject_to_align");
                        long idx = by_index ? p.i("index_of_submobject_to_align") : 0;
                        auto pick = [&](VMobject& m) -> VMobject* { return by_index ? mob_item(m, idx, "arrange") : &m; };
                        // next_to(..., submobject_to_align=s): s is the aligner of every member
                        MobPtr fixed = p.is_set("submobject_to_align") ? c.lookup(p.s("submobject_to_align")) : nullptr;
                        for (size_t i = 1; i < t.submobjects.size(); ++i) {
                            VMobject& m2 = *t.submobjects[i];
                            Vec3 target = pick(*t.submobjects[i - 1])->get_critical_point(edge + dir);
                            Vec3 aligner = (fixed ? fixed.get() : pick(m2))->get_critical_point(edge - dir);
                            Vec3 d = target - aligner + dir * p.f("buff");
                            m2.shift({d.x * mask.x, d.y * mask.y, d.z * mask.z});
                        }
                        if (p.b("center", true)) t.move_to(ORIGIN);
                    },
                    "group.arrange(direction, buff, center, aligned_edge) - put the members next to each other."));
    }
    v.push_back(Mth("arrange_in_grid", {Pi("rows", nullptr, 0, 20), Pi("cols", nullptr, 0, 20),
                                        P("buff", PK::Python, nullptr, "a number, or (horizontal, vertical)"),
                                        Pv("cell_alignment", V(ORIGIN)), P("row_alignments", PK::String, nullptr, "one of u c d per row, e.g. \"ucd\""),
                                        P("col_alignments", PK::String, nullptr, "one of l c r per column, e.g. \"lcr\""),
                                        P("row_heights", PK::Python, nullptr, "[1, None, 2]: a height per row (None: measured)"),
                                        P("col_widths", PK::Python, nullptr, "[1, None, 2]: a width per column (None: measured)"),
                                        P("flow_order", PK::String, "rd", "rd, dr, ...: where the next member goes")},
                    [](VMobject& t, auto& p, auto&) {
                        // Mobject.arrange_in_grid (mobject.py:2767-3020)
                        std::vector<MobPtr> mobs = t.submobjects;
                        Vec3 start_pos = t.get_center();
                        // [1, None, 2] / (1, 2): the items of a list written as text; None is nullopt
                        auto items = [](const json& r, const char* what) {
                            std::vector<std::optional<double>> out;
                            if (r.is_array()) { for (auto& x : r) out.push_back(x.is_number() ? std::optional<double>(x.get<double>()) : std::nullopt); return out; }
                            size_list(r.is_string() ? r.get<std::string>() : "", out, what);
                            return out;
                        };
                        std::vector<std::optional<double>> row_h, col_w;
                        if (p.is_set("row_heights")) row_h = items(p.raw("row_heights"), "row_heights");
                        if (p.is_set("col_widths")) col_w = items(p.raw("col_widths"), "col_widths");
                        std::string row_al = p.s("row_alignments"), col_al = p.s("col_alignments");
                        long rows = p.is_set("rows") ? p.i("rows") : 0, cols = p.is_set("cols") ? p.i("cols") : 0;
                        // rows / cols given implicitly by the alignments or sizes
                        if (cols <= 0) cols = p.is_set("col_alignments") ? (long)col_al.size() : p.is_set("col_widths") ? (long)col_w.size() : 0;
                        if (rows <= 0) rows = p.is_set("row_alignments") ? (long)row_al.size() : p.is_set("row_heights") ? (long)row_h.size() : 0;
                        long count = (long)mobs.size();
                        if (rows <= 0 && cols <= 0) cols = (long)std::ceil(std::sqrt((double)count));
                        if (rows <= 0) rows = (long)std::ceil(count / (double)cols);
                        if (cols <= 0) cols = (long)std::ceil(count / (double)rows);
                        if (rows * cols < count) throw std::runtime_error("arrange_in_grid: Too few rows and columns to fit all submobjetcs.");
                        double buff_x = 0.25, buff_y = 0.25;
                        if (p.is_set("buff")) {
                            const json& r = p.raw("buff");
                            if (r.is_number()) buff_x = buff_y = r.get<double>();
                            else {
                                auto b = items(r, "buff");
                                if (b.size() == 2 && b[0] && b[1]) { buff_x = *b[0]; buff_y = *b[1]; }
                                else if (b.size() == 1 && b[0]) buff_x = buff_y = *b[0];
                                else throw std::runtime_error("arrange_in_grid: buff must be a number or (horizontal, vertical)");
                            }
                        }
                        Vec3 cell = p.vec("cell_alignment", ORIGIN);
                        auto init_alignments = [&](const std::string& al, bool given, long num, bool is_row, const char* name) {
                            std::vector<Vec3> out;
                            if (!given) { for (long k = 0; k < num; ++k) out.push_back(is_row ? Vec3{cell.x, 0, 0} : Vec3{0, cell.y, 0}); return out; }
                            if ((long)al.size() != num) throw std::runtime_error(std::string("arrange_in_grid: ") + name + "_alignments has a mismatching size.");
                            for (char ch : al) {
                                if (is_row) out.push_back(ch == 'u' ? UP : ch == 'c' ? ORIGIN : ch == 'd' ? DOWN : throw std::runtime_error("arrange_in_grid: bad row_alignments"));
                                else out.push_back(ch == 'l' ? LEFT : ch == 'c' ? ORIGIN : ch == 'r' ? RIGHT : throw std::runtime_error("arrange_in_grid: bad col_alignments"));
                            }
                            return out;
                        };
                        auto row_dirs = init_alignments(row_al, p.is_set("row_alignments"), rows, true, "row");
                        auto col_dirs = init_alignments(col_al, p.is_set("col_alignments"), cols, false, "col");
                        std::string flow = p.s("flow_order", "rd");
                        std::function<long(long, long)> index;
                        if (flow == "dr") index = [=](long r, long c) { return (rows - r - 1) + c * rows; };
                        else if (flow == "dl") index = [=](long r, long c) { return (rows - r - 1) + (cols - c - 1) * rows; };
                        else if (flow == "ur") index = [=](long r, long c) { return r + c * rows; };
                        else if (flow == "ul") index = [=](long r, long c) { return r + (cols - c - 1) * rows; };
                        else if (flow == "rd") index = [=](long r, long c) { return (rows - r - 1) * cols + c; };
                        else if (flow == "ld") index = [=](long r, long c) { return (rows - r - 1) * cols + (cols - c - 1); };
                        else if (flow == "ru") index = [=](long r, long c) { return r * cols + c; };
                        else if (flow == "lu") index = [=](long r, long c) { return r * cols + (cols - c - 1); };
                        else throw std::runtime_error("arrange_in_grid: flow_order must be one of the following values: \"dr\", \"rd\", \"ld\" \"dl\", \"ru\", \"ur\", \"lu\", \"ul\".");
                        // the grid is filled from the bottom up
                        std::reverse(row_dirs.begin(), row_dirs.end());
                        std::reverse(row_h.begin(), row_h.end());
                        std::vector<VMobject*> grid((size_t)(rows * cols), nullptr);  // nullptr: the placeholder (size 0)
                        for (long r = 0; r < rows; ++r)
                            for (long c = 0; c < cols; ++c) {
                                long k = index(r, c);
                                grid[(size_t)(r * cols + c)] = k < count ? mobs[(size_t)k].get() : nullptr;
                            }
                        std::vector<double> measured_h((size_t)rows, 0.0), measured_w((size_t)cols, 0.0);
                        for (long r = 0; r < rows; ++r)
                            for (long c = 0; c < cols; ++c)
                                if (auto* m = grid[(size_t)(r * cols + c)]) {
                                    measured_h[(size_t)r] = std::max(measured_h[(size_t)r], m->height());
                                    measured_w[(size_t)c] = std::max(measured_w[(size_t)c], m->width());
                                }
                        auto init_sizes = [](const std::vector<std::optional<double>>& sizes, long num, const std::vector<double>& measures, const char* name) {
                            if (!sizes.empty() && (long)sizes.size() != num) throw std::runtime_error(std::string("arrange_in_grid: ") + name + " has a mismatching size.");
                            std::vector<double> out;
                            for (long k = 0; k < num; ++k) out.push_back(!sizes.empty() && sizes[(size_t)k] ? *sizes[(size_t)k] : measures[(size_t)k]);
                            return out;
                        };
                        auto heights = init_sizes(row_h, rows, measured_h, "row_heights");
                        auto widths = init_sizes(col_w, cols, measured_w, "col_widths");
                        double y = 0;
                        for (long r = 0; r < rows; ++r) {
                            double x = 0;
                            for (long c = 0; c < cols; ++c) {
                                if (auto* m = grid[(size_t)(r * cols + c)]) {
                                    Vec3 al = row_dirs[(size_t)r] + col_dirs[(size_t)c];
                                    Vec3 lo{x, y, 0}, hi{x + widths[(size_t)c], y + heights[(size_t)r], 0};  // the Line the member is moved to
                                    if (lo.x > hi.x) std::swap(lo.x, hi.x);  // (its box: a negative size swaps the sides)
                                    if (lo.y > hi.y) std::swap(lo.y, hi.y);

                                    auto pick = [](double d, double a, double b) { return d < 0 ? a : d > 0 ? b : (a + b) / 2; };
                                    Vec3 target{pick(al.x, lo.x, hi.x), pick(al.y, lo.y, hi.y), 0};
                                    m->shift(target - m->get_critical_point(al));
                                }
                                x += widths[(size_t)c] + buff_x;
                            }
                            y += heights[(size_t)r] + buff_y;
                        }
                        t.move_to(start_pos);
                    },
                    "group.arrange_in_grid(rows, cols, buff, cell_alignment, row_alignments, col_alignments, row_heights, col_widths, flow_order) - lay the members out in rows and columns."));
    // ---- the order of the submobjects, and the shape of the curves
    v.push_back(Mth("invert", {pos(P("recursive", PK::Bool, false))}, [](VMobject& t, auto& p, auto&) {
        std::function<void(VMobject&, bool)> inv = [&](VMobject& m, bool recursive) {
            if (recursive) for (auto& s : m.submobjects) inv(*s, true);
            std::reverse(m.submobjects.begin(), m.submobjects.end());
        };
        inv(t, p.b("recursive"));
    }, "group.invert(): the order of the submobjects is reversed (recursive=True: in the whole family)."));
    v.push_back(Mth("shuffle", {pos(P("recursive", PK::Bool, false))}, [](VMobject& t, auto& p, auto&) {
        std::mt19937 rng(12345);  // Manim uses an unseeded random.shuffle: any order is right; this one is repeatable
        std::function<void(VMobject&, bool)> sh = [&](VMobject& m, bool recursive) {
            if (recursive) for (auto& s : m.submobjects) sh(*s, true);
            std::shuffle(m.submobjects.begin(), m.submobjects.end(), rng);
        };
        sh(t, p.b("recursive"));
    }, "group.shuffle(): the submobjects in a random order."));
    // sort(submob_func=lambda m: m.width): the key is read from each submobject (a number); list.sort keeps equal keys in order
    auto sort_by_submob = [](VMobject& t, const std::string& lambda, BuildCtx& c) {
        size_t at = lambda.find("lambda"), colon = lambda.find(':');
        if (at == std::string::npos || colon == std::string::npos || colon < at) throw std::runtime_error("sort: submob_func must be a lambda, e.g. lambda m: m.width");
        std::string name = trimmed(lambda.substr(at + 6, colon - at - 6)), body = lambda.substr(colon + 1);
        std::vector<std::pair<double, MobPtr>> keyed;
        for (auto& m : t.submobjects) {
            json j;
            if (!python_value(live_values(body, c, m.get(), name), false, j) || !j.is_number()) throw std::runtime_error("sort: cannot evaluate submob_func" + body);
            keyed.push_back({j.get<double>(), m});
        }
        std::stable_sort(keyed.begin(), keyed.end(), [](auto& a, auto& b) { return a.first < b.first; });
        for (size_t i = 0; i < keyed.size(); ++i) t.submobjects[i] = keyed[i].second;
    };
    v.push_back(Mth("sort", {pos(P("point_to_num_func", PK::Python, "lambda p: p[0]", "a Python lambda point -> number (default: the x coordinate)")),
                             pos(P("submob_func", PK::Python, nullptr, "a Python lambda submobject -> number, e.g. lambda m: m.width"))},
                    [sort_by_submob](VMobject& t, auto& p, BuildCtx& c) {
                        if (p.is_set("submob_func")) { sort_by_submob(t, p.s("submob_func"), c); return; }
                        Lambda f(p.s("point_to_num_func", "lambda p: p[0]"));
                        std::vector<std::pair<double, MobPtr>> keyed;
                        for (auto& m : t.submobjects) keyed.push_back({f.call({ExprValue{m->get_center(), true}}).num(), m});
                        std::stable_sort(keyed.begin(), keyed.end(), [](auto& a, auto& b) { return a.first < b.first; });
                        for (size_t i = 0; i < keyed.size(); ++i) t.submobjects[i] = keyed[i].second;
                    }, "group.sort(): the submobjects ordered by the x coordinate of their centre (or by point_to_num_func)."));
    v.push_back(Mth("sort_submobjects", {pos(P("point_to_num_func", PK::Python, "lambda p: p[0]")), pos(P("submob_func", PK::Python, nullptr))},
                    [sort_by_submob](VMobject& t, auto& p, BuildCtx& c) {
                        if (p.is_set("submob_func")) { sort_by_submob(t, p.s("submob_func"), c); return; }

                        Lambda f(p.s("point_to_num_func", "lambda p: p[0]"));
                        std::vector<std::pair<double, MobPtr>> keyed;
                        for (auto& m : t.submobjects) keyed.push_back({f.call({ExprValue{m->get_center(), true}}).num(), m});
                        std::stable_sort(keyed.begin(), keyed.end(), [](auto& a, auto& b) { return a.first < b.first; });
                        for (size_t i = 0; i < keyed.size(); ++i) t.submobjects[i] = keyed[i].second;
                        (void)c;
                    }, "group.sort_submobjects(): another name for sort()."));
    v.push_back(Mth("shuffle_submobjects", {pos(P("recursive", PK::Bool, false))}, [](VMobject& t, auto& p, auto&) {
        std::mt19937 rng(12345);
        std::function<void(VMobject&, bool)> sh = [&](VMobject& m, bool recursive) {
            if (recursive) for (auto& s : m.submobjects) sh(*s, true);
            std::shuffle(m.submobjects.begin(), m.submobjects.end(), rng);
        };
        sh(t, p.b("recursive"));
    }, "group.shuffle_submobjects(): another name for shuffle()."));
    v.push_back(Mth("set_z_index_by_z_Point3D", {}, [](VMobject& t, auto&, auto&) {
        double z = t.get_center().z;
        for (auto* x : t.family()) x->z_index = z;
    }, "mobject.set_z_index_by_z_Point3D(): z_index becomes the z coordinate of the centre."));
    {
        auto radius = Pf("radius", 0.5, -2, 2);
        radius.or_list = true;
        v.push_back(Mth("round_corners", {pos(radius), pos(P("evenly_distribute_anchors", PK::Bool, false)), pos(Pi("components_per_rounded_corner", 2, 2, 20))},
                        [](VMobject& t, auto& p, auto&) {
                            auto& r = p.raw("radius");
                            std::vector<double> radii;
                            bool list = r.is_array();
                            if (list) for (auto& x : r) radii.push_back(x.is_number() ? x.template get<double>() : 0);
                            else radii.push_back(p.f("radius", 0.5));
                            round_corners(t, radii, list, p.b("evenly_distribute_anchors"), p.i("components_per_rounded_corner", 2));
                        }, "polygram.round_corners(radius=0.5, evenly_distribute_anchors=False, components_per_rounded_corner=2): rounds off the corners of a polygon."));
    }
    v.push_back(Mth("make_smooth", {}, [](VMobject& t, auto&, auto&) { t.make_smooth(); },
                    "vmobject.make_smooth(): smooth handles through the anchors of every subpath."));
    v.push_back(Mth("make_jagged", {}, [](VMobject& t, auto&, auto&) { t.make_jagged(); },
                    "vmobject.make_jagged(): every curve a straight segment between its anchors."));
    v.push_back(Mth("change_anchor_mode", {pos(P("mode", PK::String, "smooth", "smooth or jagged"))}, [](VMobject& t, auto& p, auto&) {
        std::string mode = p.s("mode", "smooth");
        if (mode != "smooth" && mode != "jagged") throw std::runtime_error("mode must be either \"jagged\" or \"smooth\"");
        t.change_anchor_mode(mode == "smooth");
    }, "vmobject.change_anchor_mode(\"smooth\" or \"jagged\")"));
    v.push_back(Mth("prepare_for_nonlinear_transform", {pos(Pi("num_inserted_curves", 50, 0, 200))}, [](VMobject& t, auto& p, auto&) {
                        int want = p.i("num_inserted_curves", 50);  // NumberPlane / PolarPlane: more curves, so that apply_function bends the lines
                        for (auto* m : t.family_with_points()) {
                            int have = (int)m->num_curves();
                            if (want > have) m->insert_n_curves(want - have);
                        }
                    }, "plane.prepare_for_nonlinear_transform(): inserts curves up to 50 in every part, for a smooth apply_function."));
    v.push_back(Mth("insert_n_curves", {pos(Pi("n", 1, 0, 100))}, [](VMobject& t, auto& p, auto&) { t.insert_n_curves(p.i("n")); },
                    "vmobject.insert_n_curves(n): n more curves, the shape stays."));
    v.push_back(Mth("pointwise_become_partial", {pos(Pm("vmobject")), pos(Pf("a", 0.0, 0, 1)), pos(Pf("b", 1.0, 0, 1))},
                    [other](VMobject& t, auto& p, BuildCtx& c) {
                        auto o = other(c, p, "vmobject");
                        if (o) t.pointwise_become_partial(*o, p.f("a"), p.f("b"), true);
                    }, "vmobject.pointwise_become_partial(other, a, b): the points are the part of other between the proportions a and b."));
    return v;
}

// _AnimationBuilder (mobject.py:3560-3619): generate_target() and the methods on it, where the expression stands. The animation is
// built from mobject.target later (prepare_animations). Without a scene only its duration is asked.
static AnimPtr method_animation(MobPtr m, std::function<void(VMobject&)> run, BuildCtx& c) {
    if (c.scene) {
        m->target = nullptr;
        auto target = m->copy();
        run(*target);
        m->target = target;
    }
    return mc::Animate(m, std::move(run), 0, true);
}

// `.animate.<method>` for a method: the target is a copy of the mobject with the method applied.
static AnimationDef Animate(const MethodDef& m) {
    std::vector<ParamDef> ps = {Pm("mobject")};
    for (auto& p : m.params) ps.push_back(p);
    auto apply = m.apply;
    auto d = A("animate." + m.name, "Animate (.animate)", with_path(ps), [apply](const ParamReader& p, BuildCtx& ctx) -> AnimPtr {
        auto mob = ctx.lookup(p.s("mobject"));
        if (!mob) return nullptr;
        // Keep copies: the target is computed later, in Animation::begin().
        auto defs = std::make_shared<std::vector<ParamDef>>(p.defs());
        auto vals = std::make_shared<json>(p.values());
        BuildCtx c2 = ctx;
        return method_animation(mob, [apply, defs, vals, c2](VMobject& t) mutable {
            ParamReader r(*defs, *vals);
            apply(t, r, c2);
        }, ctx);
    });
    d.animate_method = m.name;
    d.doc = "mobject.animate." + m.name + "(...) - smoothly interpolates to the result of the method.";
    return d;
}

// graph.animate.add_vertices / add_edges / remove_vertices / remove_edges (graph.py override_animate): the new mobjects are created
// (Create), the removed ones are uncreated (Uncreate). The graph is edited when the animation begins, as Manim does it when
// the animation is made; add_vertices adds its vertices to the graph when the animation is over (_on_finish).
namespace {
class GraphEditAnimation : public AnimationGroup {
public:
    using Edit = std::function<std::vector<MobPtr>(VMobject&, std::vector<GraphNewVertex>&)>;
    std::function<AnimPtr(MobPtr)> make;  // animate(animation=FadeIn, rate_func=..., lag_ratio=...): the animation of each part
    GraphEditAnimation(MobPtr g, Edit edit, bool removes, bool suspends = true)
        : AnimationGroup({}), graph_(std::move(g)), edit_(std::move(edit)), removes_(removes), suspends_(suspends) {}
    void setup_scene(Scene& s) override { scene_ = &s; }
    void begin() override {
        std::vector<MobPtr> mobs = edit_(*graph_, pending_);
        // AnimationGroup(..., group=self).begin: the graph's updating is suspended, so update_edges does not draw a new edge whole
        // while it is being created (remove_edges passes no group)
        if (suspends_) for (auto* f : graph_->family()) f->updating_suspended = true;
        anims.clear();
        for (auto& m : mobs) {
            // Scene.add_mobjects_from_animations / the introducer. remove_vertices: the group of the animation is the graph, which the
            // parts have left, and Uncreate introduces nothing: they are gone at once (remove_edges has them in its own Group)
            if (scene_ && !scene_->in_family(m.get()) && !(removes_ && suspends_)) scene_->add(m);
            if (AnimPtr own = make ? make(m) : nullptr) anims.push_back(own);
            else if (removes_) anims.push_back(Uncreate(m));
            else anims.push_back(std::make_shared<Create>(m));
        }
        starts.assign(anims.size(), 0.0);
        max_end = 1.0;
        for (auto& a : anims) a->begin();
    }
    void finish() override {
        AnimationGroup::finish();
        if (!suspends_) return;
        for (auto* f : graph_->family()) f->updating_suspended = false;  // group.resume_updating(): update(dt=0)
        graph_update_edges(*graph_);
    }
    void clean_up_from_scene(Scene& s) override {
        AnimationGroup::clean_up_from_scene(s);
        for (auto& v : pending_) { s.remove(v.mobject); graph_attach_vertex(*graph_, v); }
        pending_.clear();
    }
private:
    MobPtr graph_;
    Edit edit_;
    bool removes_;
    bool suspends_ = true;
    Scene* scene_ = nullptr;
    std::vector<GraphNewVertex> pending_;
};
}  // namespace

static AnimationDef GraphEdit(const MethodDef& m) {
    std::vector<ParamDef> ps = {Pm("mobject")};
    for (auto& p : m.params) ps.push_back(p);
    std::string name = m.name;
    auto d = A("animate." + name, "Animate (.animate)", ps, [name](const ParamReader& p, BuildCtx& ctx) -> AnimPtr {
        auto g = ctx.lookup(p.s("mobject"));
        if (!g) return nullptr;
        if (!g->graph_info || g->graph_info->part != 0) throw std::runtime_error(name + " needs a Graph or DiGraph");
        bool directed = g->type_name == "DiGraph";
        GraphConfig cfg = graph_call_config(p, ctx, directed, name.find("vertices") != std::string::npos && name != "add_edges" ? "vertices" : "",
                                            name.find("edges") != std::string::npos ? "edges" : "");
        GraphEditAnimation::Edit edit;
        if (name == "add_vertices") edit = [cfg](VMobject& t, std::vector<GraphNewVertex>& pending) {
            pending = graph_create_vertices(t, cfg);
            std::vector<MobPtr> out;
            for (auto& v : pending) out.push_back(v.mobject);
            return out;
        };
        else if (name == "add_edges") edit = [cfg](VMobject& t, std::vector<GraphNewVertex>&) { return graph_add_edges(t, cfg); };
        else if (name == "remove_vertices") edit = [cfg](VMobject& t, std::vector<GraphNewVertex>&) { return graph_remove_vertices(t, cfg.vertices); };
        else edit = [cfg](VMobject& t, std::vector<GraphNewVertex>&) { return graph_remove_edges(t, cfg.edges); };
        const bool removes = name.rfind("remove", 0) == 0;
        auto out = std::make_shared<GraphEditAnimation>(g, edit, removes, name != "remove_edges");
        // anim_args: `animation` (Create, Uncreate) gets the other keywords, animation(mobj, **anim_args)
        std::string kind = removes ? "Uncreate" : "Create", rate, lag;
        if (p.is_set("extra_kwargs"))
            for (auto& kw : top_level_split(p.s("extra_kwargs"))) {
                size_t eq = kw.find('=');
                if (eq == std::string::npos) continue;
                std::string k = trimmed(kw.substr(0, eq)), val = trimmed(kw.substr(eq + 1));
                if (k == "animation") kind = val; else if (k == "rate_func") rate = val; else if (k == "lag_ratio") lag = val;
            }
        const AnimationDef* def = Registry::get().animation(kind);
        if ((!rate.empty() || !lag.empty() || kind != (removes ? "Uncreate" : "Create")) && def && def->build && !def->params.empty())
            out->make = [def, rate, lag, ctx](MobPtr m) -> AnimPtr {
                BuildCtx c2 = ctx;
                c2.lookup = [m](const std::string&) { return m; };
                json values = Registry::get().default_params(def->params);
                for (auto& d : def->params) if (d.kind == PK::Mobject || d.kind == PK::MobjectList) { values[d.name] = d.kind == PK::Mobject ? json("part") : json::array({"part"}); break; }
                AnimPtr a = def->build(ParamReader(def->params, values), c2);
                if (a && !rate.empty()) a->rate_func = rate_func_by_name(rate.rfind("rate_functions.", 0) == 0 ? rate.substr(15) : rate);
                if (a && !lag.empty()) a->lag_ratio = std::atof(lag.c_str());
                return a;
            };
        return out;
    });
    d.animate_method = name;
    d.doc = "graph.animate." + name + "(...) - the new parts are created, the removed ones uncreated.";
    return d;
}

static std::vector<AnimationDef> native_animations() {
    std::vector<AnimationDef> v;
    auto mob = [](BuildCtx& c, const ParamReader& p, const char* n = "mobject") { return c.lookup(p.s(n)); };

    // ---- method calls as animations: obj.animate.a(...).b(...), ApplyMethod, ApplyFunction, the updater animations
    {
        // "scale(2).shift(UP)" -> a function applying those methods
        auto chain_function = [](const std::string& chain, BuildCtx& ctx, const std::string& self = "") {
            std::vector<MethodCall> calls;
            std::string why;
            BuildCtx c2 = ctx;
            if (!chain.empty() && chain[0] == '=')
                return std::function<void(VMobject&)>([chain, c2, self](VMobject& t) mutable {
                    try { apply_statements(t, chain.substr(1), c2, self); } catch (std::exception& e) {  // at a frame: a warning, once
                        std::string note = std::string("update function: ") + e.what();
                        if (c2.warnings && std::find(c2.warnings->begin(), c2.warnings->end(), note) == c2.warnings->end()) c2.warnings->push_back(note);
                    }
                });
            // set(width=s.width * 2) reads as "another attribute" (extra_kwargs) although the scene gives the number: the live way
            bool kept_text = false;
            if (method_chain_from_python(chain, calls, &why)) {
                for (auto& call : calls) kept_text |= call.name == "set" && call.params.contains("extra_kwargs") && call.params["extra_kwargs"].is_string() && !call.params["extra_kwargs"].template get<std::string>().empty();
                if (kept_text) { VMobject probe; kept_text = live_values(chain, c2, &probe, self) != chain; }
            }
            if (kept_text || (calls.clear(), !method_chain_from_python(chain, calls, &why))) {
                // m.move_to(axes.c2p(axes.p2c(line.get_center())[0], 1)): values read from the scene whenever it is applied
                VMobject probe;
                try { apply_method_chain(probe, chain, c2, self); } catch (std::exception&) {
                    if (live_values(chain, c2, &probe, self) == chain) throw std::runtime_error(chain + ": " + why);
                }
                return std::function<void(VMobject&)>([chain, c2, self](VMobject& t) mutable { apply_method_chain(t, chain, c2, self); });
            }
            return std::function<void(VMobject&)>([calls, c2](VMobject& t) mutable {
                for (auto& call : calls) {
                    auto* md = Registry::get().method(call.name);
                    if (!md) continue;
                    ParamReader r(md->params, call.params);
                    md->apply(t, r, c2);
                }
            });
        };
        // "lambda m, a: m.scale(2).shift(a * UP)" -> argument names and the calls after "m."
        auto split_lambda = [](const std::string& text, std::vector<std::string>& names, std::string& chain) {
            auto trim = [](std::string t) {
                size_t a = t.find_first_not_of(" \t\n"), b = t.find_last_not_of(" \t\n");
                return a == std::string::npos ? std::string() : t.substr(a, b - a + 1);
            };
            std::string s = trim(text);
            size_t colon = s.find(':');
            if (s.rfind("lambda", 0) != 0 || colon == std::string::npos) throw std::runtime_error("expected a lambda, e.g. lambda m: m.shift(UP)");
            std::string name;
            for (char ch : s.substr(6, colon - 6) + ",") {
                if (ch == ',') { if (!trim(name).empty()) names.push_back(trim(name)); name.clear(); } else name += ch;
            }
            std::string body = trim(s.substr(colon + 1));
            bind_lambda_defaults(names, body);
            if (!names.empty() && !body.empty() && body[0] == '(') { chain = "=" + body; return; }  // several statements: apply_statements
            if (!names.empty()) {  // m[0].shift(UP), m.tracker.set_value(1): a call on a part of the argument
                size_t e = names[0].size();
                bool part = body.compare(0, e, names[0]) == 0 && e < body.size() && body[e] == '[';
                if (body.rfind(names[0] + ".", 0) == 0) {
                    for (++e; e < body.size() && ident_char(body[e]);) ++e;
                    part = e < body.size() && (body[e] == '.' || body[e] == '[');
                }
                if (part) { chain = "=" + body; return; }
            }
            if (!names.empty() && !body.empty() && std::isalpha((unsigned char)body[0]) && body.rfind(names[0] + ".", 0) != 0 && body.find('.') < body.find('(') && body.back() == ')') {
                chain = "=(" + body + ")";  // a call on another object: a.move_to(UP * alpha)
                return;
            }
            if (names.empty() || body.rfind(names[0] + ".", 0) != 0)
                throw std::runtime_error("the C++ engine understands lambdas that call methods on their argument: lambda m: m.scale(2).shift(UP)");
            chain = body.substr(names[0].size() + 1);
        };
        v.push_back(A("animate", "Animate", with_path({Pm("mobject"), P("methods", PK::Python, "scale(2).shift(UP)", "method calls, applied in this order")}),
                      [chain_function](auto& p, auto& c) -> AnimPtr {
                          auto m = c.lookup(p.s("mobject"));
                          if (!m) return nullptr;
                          std::string chain = p.s("methods");
                          if (!chain.empty() && chain[0] == '.') chain.erase(0, 1);
                          return method_animation(m, chain_function(chain, c), c);
                      }, "mobject.animate.a(...).b(...) - several methods in one animation."));
        {
            auto method = P("method", PK::Python, "sq.shift", "a bound method: object.method"); method.positional = method.required = true;
            auto args = P("args", PK::StringList, json::array(), "the arguments of the method"); args.positional = args.variadic = args.raw = true;
            v.push_back(A("ApplyMethod", "Transform", with_path({method, args}), [chain_function](auto& p, auto& c) -> AnimPtr {
                std::string text = p.s("method"), list;
                size_t dot = text.rfind('.');
                if (dot == std::string::npos) throw std::runtime_error("ApplyMethod: method must be object.method");
                auto m = c.lookup(text.substr(0, dot));
                if (!m) return nullptr;
                auto args_in = p.strings("args");
                // create_target: a last positional dict is popped and passed as **method_kwargs
                std::string kw;
                if (!args_in.empty()) {
                    std::string d = args_in.back();
                    size_t b = d.find_first_not_of(" \t\n"), e = d.find_last_not_of(" \t\n");
                    if (b != std::string::npos && d[b] == '{' && d[e] == '}') {
                        args_in.pop_back();
                        std::string body = d.substr(b + 1, e - b - 1), item;
                        std::vector<std::string> items;
                        int depth = 0;
                        char quote = 0;
                        for (char ch : body) {
                            if (quote) { item += ch; if (ch == quote) quote = 0; continue; }
                            if (ch == '"' || ch == '\'') quote = ch;
                            if (ch == '(' || ch == '[' || ch == '{') ++depth;
                            if (ch == ')' || ch == ']' || ch == '}') --depth;
                            if (ch == ',' && depth == 0) { items.push_back(item); item.clear(); } else item += ch;
                        }
                        items.push_back(item);
                        auto trim = [](std::string t) {
                            size_t a = t.find_first_not_of(" \t\n"), z = t.find_last_not_of(" \t\n");
                            return a == std::string::npos ? std::string() : t.substr(a, z - a + 1);
                        };
                        for (auto& it : items) {
                            if (trim(it).empty()) continue;
                            int dep = 0;
                            size_t colon = std::string::npos;
                            char q = 0;
                            for (size_t i = 0; i < it.size() && colon == std::string::npos; ++i) {
                                char ch = it[i];
                                if (q) { if (ch == q) q = 0; continue; }
                                if (ch == '"' || ch == '\'') q = ch;
                                else if (ch == '(' || ch == '[' || ch == '{') ++dep;
                                else if (ch == ')' || ch == ']' || ch == '}') --dep;
                                else if (ch == ':' && dep == 0) colon = i;
                            }
                            if (colon == std::string::npos) throw std::runtime_error("ApplyMethod: cannot read the keyword dict " + d);
                            std::string key = trim(it.substr(0, colon)), val = trim(it.substr(colon + 1));
                            if (key.size() >= 2 && (key[0] == '"' || key[0] == '\'')) key = key.substr(1, key.size() - 2);
                            kw += (kw.empty() ? "" : ", ") + key + "=" + val;
                        }
                    }
                }
                for (auto& a : args_in) list += (list.empty() ? "" : ", ") + a;
                if (!kw.empty()) list += (list.empty() ? "" : ", ") + kw;
                return mc::Animate(m, chain_function(text.substr(dot + 1) + "(" + list + ")", c));
            }, "Animates a method call: ApplyMethod(sq.shift, UP)."));
        }
        auto fn = [](const char* n, const char* def) { auto f = P(n, PK::Python, def, "a Python lambda"); f.positional = f.required = true; return f; };
        v.push_back(A("ApplyFunction", "Transform", with_path({fn("function", "lambda m: m.scale(2).shift(UP)"), Pm("mobject")}),
                      [chain_function, split_lambda](auto& p, auto& c) -> AnimPtr {
                          auto m = c.lookup(p.s("mobject"));
                          if (!m) return nullptr;
                          std::vector<std::string> names;
                          std::string chain;
                          split_lambda(p.s("function"), names, chain);
                          return mc::Animate(m, chain_function(chain, c));
                      }, "Transforms the object into what the function makes of it."));
        // The function is applied to the object at every frame. Stateless evaluation replays the frames up to now,
        // from the state the object had when the animation began.
        class UpdateAnimation : public Animation {
        public:
            std::function<void(VMobject&, double)> update;
            double fps = 30;
            bool last_only = false;  // each call sets the whole state (a baked flip-book): the frames before do not matter
            UpdateAnimation(MobPtr m, std::function<void(VMobject&, double)> f, double fps_) : Animation(std::move(m)), update(std::move(f)), fps(fps_) {}
            void interpolate(double alpha) override {
                if (!starting) return;
                // frame by frame on the live mobject (what other animations of the play did to it stays), one call per frame
                if (stepped) { update(*mobject, rate_func(alpha)); return; }
                if (!known) { known = true; members = tree(*mobject); }
                size_t at = 0;
                put_back(*mobject, *starting, at);
                if (last_only) { update(*mobject, rate_func(alpha)); return; }
                update(*mobject, rate_func(0));  // begin()
                update(*mobject, rate_func(0));  // the first frame
                // one call per frame at k / fps; at the end the last frame (ceil(run_time * fps) of them), then finish()
                const double length = run_time * fps;
                const long steps = (long)std::ceil(alpha * length - 1e-6);
                for (long k = 1; k <= steps; ++k) update(*mobject, rate_func(k == steps ? alpha : std::min(alpha, k / length)));
            }
        private:
            // The state it began with, in the same members: the function may name them (lambda g, a: square.shift(a * UP), a square of g)
            bool known = false;
            std::vector<std::vector<MobPtr>> members;
            static std::vector<std::vector<MobPtr>> tree(const VMobject& m) {
                std::vector<std::vector<MobPtr>> all{m.submobjects};
                for (auto& s : m.submobjects) for (auto& below : tree(*s)) all.push_back(std::move(below));
                return all;
            }
            void put_back(VMobject& m, const VMobject& from, size_t& at) {
                if (at >= members.size() || members[at].size() != from.submobjects.size()) { m.become(from); return; }
                auto mine = members[at++];
                VMobject top = from;
                top.submobjects.clear(); m.submobjects.clear();
                m.become(top);
                m.submobjects = mine;
                for (size_t k = 0; k < mine.size(); ++k) put_back(*mine[k], *from.submobjects[k], at);
            }
        };
        for (bool with_alpha : {false, true})
            v.push_back(A(with_alpha ? "UpdateFromAlphaFunc" : "UpdateFromFunc", "Updaters",
                          {Pm("mobject"), fn("update_function", with_alpha ? "lambda m, a: m.set_opacity(a)" : "lambda m: m.next_to(other, UP)")},
                          [chain_function, split_lambda, with_alpha](auto& p, auto& c) -> AnimPtr {
                              auto m = c.lookup(p.s("mobject"));
                              if (!m) return nullptr;
                              std::vector<std::string> names;
                              std::string chain;
                              split_lambda(p.s("update_function"), names, chain);
                              std::function<void(VMobject&, double)> update;
                              if (!with_alpha || names.size() < 2) {
                                  auto f = chain_function(chain, c, names.empty() ? std::string() : names[0]);
                                  update = [f](VMobject& t, double) { f(t); };
                              } else {
                                  // the second argument is the progress: put its value into the text of the calls
                                  std::string name = names[1];
                                  BuildCtx c2 = c;
                                  auto with_value = [chain, name](double a) {
                                      char buf[40];
                                      std::snprintf(buf, sizeof buf, "(%.17g)", a);
                                      auto ident = [](char ch) { return std::isalnum((unsigned char)ch) || ch == '_'; };
                                      std::string out;
                                      for (size_t i = 0; i < chain.size();) {
                                          char quote = chain[i];
                                          if (quote == '"' || quote == '\'') {  // strings stay as they are
                                              size_t end = chain.find(quote, i + 1);
                                              end = end == std::string::npos ? chain.size() : end + 1;
                                              out += chain.substr(i, end - i);
                                              i = end;
                                              continue;
                                          }
                                          bool here = chain.compare(i, name.size(), name) == 0 && (i == 0 || (!ident(chain[i - 1]) && chain[i - 1] != '.')) &&
                                                      (i + name.size() >= chain.size() || !ident(chain[i + name.size()]));
                                          if (here) {
                                              size_t after = chain.find_first_not_of(' ', i + name.size());  // not a keyword: a=...
                                              if (after != std::string::npos && chain[after] == '=' && (after + 1 >= chain.size() || chain[after + 1] != '=')) here = false;
                                          }
                                          if (here) { out += buf; i += name.size(); } else out += chain[i++];
                                      }
                                      return out;
                                  };
                                  std::string self = names[0];
                                  if (chain[0] != '=') chain_function(with_value(0.5), c, self);  // report what cannot be read now, not at the first frame
                                  update = [with_value, chain_function, c2, self](VMobject& t, double a) mutable { chain_function(with_value(a), c2, self)(t); };
                              }
                              auto anim = std::make_shared<UpdateAnimation>(m, update, c.fps);
                              // `lambda m, a: (baked('id', a))` whose rows are each one become (flatten_manim.py
                              // bake_alpha: a picture or a prepared group put in place, mob.become(ImageMobject(...), ...),
                              // mob.become(vgroup_57)): the row of this alpha is the whole state, so the calls of the
                              // frames before are not made again
                              if (with_alpha && names.size() >= 2 && chain.rfind("=(baked('", 0) == 0) {
                                  size_t end = chain.find('\'', 9);
                                  auto table = end == std::string::npos ? nullptr : baked_table(chain.substr(9, end - 9));
                                  bool only = table && chain.compare(end, std::string::npos, "', " + names[1] + "))") == 0;
                                  for (size_t k = 0; only && k < table->rows.size(); ++k) {
                                      const std::string& row = table->rows[k];
                                      only = row.rfind("(mob.become(", 0) == 0 && row.size() > 2;  // (then more calls on it, nothing else)
                                      if (only) for (auto& call : top_level_split(row.substr(1, row.size() - 2))) only = only && trimmed(call).rfind("mob.", 0) == 0;
                                  }
                                  anim->last_only = only;
                              }
                              return anim;
                          }, with_alpha ? "Calls the function with the object and the progress (0 to 1) at every frame."
                                        : "Calls the function with the object at every frame."));
    }
    // ---- animations of animations. The children are Python expressions: "Create(sq)", "c.animate.shift(UP)".
    {
        auto child = [](const AnimEntry& e, BuildCtx& c, const std::string& what) -> AnimPtr {
            auto* def = Registry::get().animation(e.type);
            if (!def || !def->native) throw std::runtime_error(what + ": " + e.type + " is not available in the C++ engine");
            ParamReader r(def->params, e.params);
            auto a = def->build(r, c);
            if (!a) throw std::runtime_error(what + ": the object is missing or Python-only");
            return a;
        };
        auto children = [child](const ParamReader& p, BuildCtx& c) {
            std::vector<AnimPtr> out;
            for (auto& expr : p.strings("animations")) {
                AnimEntry e;
                std::string why;
                // (the values the expression reads from the scene first: d.animate.move_to(ax.c2p(1, 2)))
                if (!animation_from_python(live_values(expr, c, nullptr, ""), e, &why)) throw std::runtime_error(expr + ": " + why);
                out.push_back(child(e, c, expr));
            }
            if (c.scene) prepare_animations(out);
            return out;
        };
        auto anims = P("animations", PK::StringList, json::array(), "one animation per entry, written as Python: Create(sq)");
        anims.positional = anims.variadic = anims.raw = true; anims.required = true;
        // the group's own rate function is linear unless given; run_time stretches the whole group
        const ParamDef own = P("group", PK::Mobject, nullptr, "the group the animations belong to (their mobjects, when left out)");
        v.push_back(A("AnimationGroup", "Composition", {anims, Pf("lag_ratio", 0.0, 0, 1), own}, [children](auto& p, auto& c) -> AnimPtr {
            auto g = std::make_shared<AnimationGroup>(children(p, c), p.f("lag_ratio", 0));
            g->add_group = true;
            if (p.is_set("group")) g->own_group = c.lookup(p.s("group"));
            return g;
        }, "Several animations at once (lag_ratio staggers them)."));
        v.push_back(A("LaggedStart", "Composition", {anims, Pf("lag_ratio", 0.05, 0, 1), own}, [children](auto& p, auto& c) -> AnimPtr {
            auto g = std::make_shared<AnimationGroup>(children(p, c), p.f("lag_ratio", 0.05));
            g->add_group = true;
            if (p.is_set("group")) g->own_group = c.lookup(p.s("group"));
            return g;
        }, "Animations starting one shortly after the other."));
        v.push_back(A("Succession", "Composition", {anims, Pf("lag_ratio", 1.0, 0, 1), own}, [children](auto& p, auto& c) -> AnimPtr {
            auto g = std::make_shared<Succession>(children(p, c), p.f("lag_ratio", 1));
            if (p.is_set("group")) g->own_group = c.lookup(p.s("group"));
            return g;
        }, "Animations one after the other."));
        v.push_back(A("ChangeSpeed", "Speedmodifier",
                      {pos(P("anim", PK::Python, "sq.animate.shift(RIGHT * 3)", "the animation, written as Python")),
                       P("speedinfo", PK::Python, "{0.3: 1, 0.4: 0.1, 0.6: 0.1, 1: 1}", "progress of the animation -> speed from there on"),
                       P("affects_speed_updaters", PK::Bool, true)},
                      [child](auto& p, auto& c) -> AnimPtr {
                          AnimEntry e;
                          std::string why, expr = p.s("anim");
                          if (!animation_from_python(expr, e, &why)) throw std::runtime_error(expr + ": " + why);
                          auto a = child(e, c, expr);
                          std::map<double, double> info;
                          for (auto& [k, val] : dict_of(p.s("speedinfo"))) info[std::atof(k.c_str())] = std::atof(val.c_str());
                          if (!info.count(0)) info[0] = 1;
                          if (!info.count(1)) info[1] = info.rbegin()->second;
                          struct Segment { double lower, upper, start_time, init, fin, dur, prev; };
                          std::vector<Segment> segments;
                          double total = 0, prev = 0, init = info[0];
                          for (auto it = std::next(info.begin()); it != info.end(); ++it) {
                              double dur = it->first - prev, fin = it->second;
                              if (init + fin <= 0) throw std::runtime_error("ChangeSpeed: speeds must be positive");
                              double length = 2 / (init + fin) * dur;
                              segments.push_back({total, total + length, total, init, fin, dur, prev});
                              total += length;
                              prev = it->first;
                              init = fin;
                          }
                          RateFunc base = p.is_set("rate_func") ? rate_func_by_name(p.s("rate_func")) : a->rate_func;
                          // np.piecewise answers in the type of its argument: where the rate function gives the whole number 1 (at the
                          // end, for most of them) a result of 0.9999999999999999 is cut to 0, and the animation ends at its start
                          const std::string rate = p.is_set("rate_func") ? p.s("rate_func") : e.params.contains("rate_func") && e.params["rate_func"].is_string()
                                                 ? e.params["rate_func"].template get<std::string>() : dynamic_cast<AnimationGroup*>(a.get()) ? "linear" : "smooth";
                          static const std::set<std::string> whole{"smooth", "rush_from", "ease_in_elastic", "ease_in_out_elastic", "ease_in_out_expo", "ease_out_elastic", "ease_out_expo"};
                          // (these only for the whole number 1, which finish() hands to an interpolate_mobject; a sub_alpha is a float)
                          static const std::set<std::string> whole_of_whole{"linear", "ease_in_cubic", "ease_in_expo", "ease_in_quad", "ease_in_quart", "ease_in_quint", "ease_out_cubic",
                              "ease_out_quad", "ease_out_quart", "ease_out_quint", "smoothstep", "smootherstep", "smoothererstep"};
                          static const std::set<std::string> by_mobject{"Rotating", "MoveAlongPath", "PhaseFlow", "ChangingDecimal", "ChangeDecimalToValue", "UpdateFromAlphaFunc", "Wait"};
                          const bool whole_end = whole.count(rate) || (by_mobject.count(e.type) && whole_of_whole.count(rate));
                          // a play that goes on after this animation: alpha > 1, where @unit_interval gives the whole number 1
                          const bool whole_after = whole.count(rate) || whole_of_whole.count(rate) || rate.rfind("ease_", 0) == 0;
                          // ChangeSpeed.dt = (new_t - self.t) * anim.run_time, for the updaters of ChangeSpeed.add_updater; once per alpha
                          struct Track { bool seen = false; double last_in = 0, last_out = 0, prev = 0; };
                          auto track = std::make_shared<Track>();
                          bool affects = p.b("affects_speed_updaters", true);
                          double anim_run_time = a->run_time;
                          a->rate_func = [segments, total, base, track, affects, anim_run_time, whole_end, whole_after](double t) {
                              if (track->seen && t == track->last_in) return track->last_out;
                              double x = base(t), out = 0;  // np.piecewise: the last interval that contains x counts
                              for (auto& s : segments)
                                  if (s.lower / total <= x && x <= s.upper / total) {
                                      double u = (total * x - s.start_time) / s.dur;
                                      out = ((s.fin * s.fin - s.init * s.init) * u * u / 4 + s.init * u) * s.dur + s.prev;
                                  }
                              if ((t == 1 && whole_end) || (t > 1 && whole_after)) out = std::trunc(out);
                              if (affects) {
                                  auto& st = speed_state();
                                  st.changing = t != 1;
                                  st.dt = (out - track->prev) * anim_run_time;
                                  track->prev = out;
                              }
                              track->seen = true; track->last_in = t; track->last_out = out;
                              return out;
                          };
                          a->run_time *= total;
                          a->changes_speed = affects;
                          a->own_timing = true;
                          return a;
                      }, "Plays an animation with changing speed."));
        auto creator = P("arg_creator", PK::Python, "", "lambda m: (m, UP): the arguments of the animation of one submobject (empty: the submobject)");
        creator.positional = true;
        v.push_back(A("LaggedStartMap", "Composition",
                      {pos(P("animation_class", PK::Python, "FadeIn", "an animation class, applied to every submobject")), Pm("mobject"),
                       creator, pos(Pf("run_time", 2.0, 0.05, 10)), pos(Pf("lag_ratio", 0.05, 0, 1))},
                      [child](auto& p, auto& c) -> AnimPtr {
                          auto m = c.lookup(p.s("mobject"));
                          if (!m) return nullptr;
                          // LaggedStartMap.__init__: animation_class(*arg_creator(submob), **kwargs) for every submob of the mobject;
                          // run_time and lag_ratio are the group's, every other keyword goes to the animations
                          std::string creator = p.s("arg_creator"), name, body, kwargs;
                          size_t colon = creator.find(':');
                          if (creator.rfind("lambda", 0) == 0 && colon != std::string::npos) {
                              name = trimmed(creator.substr(6, colon - 6));
                              body = trimmed(creator.substr(colon + 1));
                              if (body.size() > 1 && (body[0] == '(' || body[0] == '[') && top_level_split(body).size() == 1) body = trimmed(body.substr(1, body.size() - 2));
                              while (!body.empty() && (body.back() == ',' || body.back() == ' ')) body.pop_back();
                          } else if (!creator.empty() && creator != "None") throw std::runtime_error("LaggedStartMap: cannot read arg_creator " + creator);
                          if (p.is_set("rate_func")) kwargs += ", rate_func=" + p.s("rate_func");
                          for (const char* k : {"remover", "introducer", "reverse_rate_function", "suspend_mobject_updating"})
                              if (p.is_set(k)) kwargs += std::string(", ") + k + (p.b(k) ? "=True" : "=False");
                          if (!p.s("extra_kwargs").empty()) kwargs += ", " + p.s("extra_kwargs");
                          std::string cls = p.s("animation_class");
                          std::vector<AnimPtr> out;
                          for (size_t i = 0, n = m->submobjects.size() + (m->has_points() ? 1 : 0); i < n; ++i) {  // (Mobject.split: itself first when it has points)
                              const std::string part = p.s("mobject") + "[" + std::to_string(i) + "]";
                              std::string args, why;
                              if (name.empty()) args = part;
                              else for (size_t k = 0; k < body.size();) {
                                  bool word = std::isalnum((unsigned char)body[k]) || body[k] == '_';
                                  size_t e = k + 1;
                                  while (word && e < body.size() && (std::isalnum((unsigned char)body[e]) || body[e] == '_')) ++e;
                                  std::string w = body.substr(k, e - k);
                                  args += w == name && (k == 0 || body[k - 1] != '.') ? part : w;
                                  k = e;
                              }
                              AnimEntry e;
                              const std::string text = cls + "(" + args + kwargs + ")";
                              if (!animation_from_python(live_values(text, c, nullptr, ""), e, &why)) throw std::runtime_error(text + ": " + why);
                              out.push_back(child(e, c, text));
                          }
                          auto g = std::make_shared<AnimationGroup>(out, p.f("lag_ratio", 0.05));
                          g->run_time = p.f("run_time", 2.0);
                          g->add_group = true;
                          g->own_timing = true;
                          return g;
                      }, "One animation per submobject, staggered."));
        v.push_back(A("Wait", "Composition", {Pf("run_time", 1.0, 0, 10)}, [](auto& p, auto&) -> AnimPtr {
            auto a = std::make_shared<AnimationGroup>(std::vector<AnimPtr>{});
            a->run_time = p.f("run_time", 1.0);
            return a;
        }, "Nothing happens for run_time seconds."));
        auto mobs = P("mobjects", PK::MobjectList, json::array());
        mobs.positional = mobs.variadic = true; mobs.required = true;
        v.push_back(A("Add", "Composition", {mobs, Pf("run_time", 0.0, 0, 10)}, [](auto& p, auto& c) -> AnimPtr {
            std::vector<MobPtr> ms;
            for (auto& id : p.strings("mobjects")) if (auto m = c.lookup(id)) ms.push_back(m);
            auto a = std::make_shared<AddMobjects>(ms);
            a->run_time = p.f("run_time", 0);
            a->introducer = true;
            a->own_timing = true;
            return a;
        }, "Adds objects to the scene instantly, inside play()."));
    }

    for (bool tex : {false, true})
        v.push_back(A(tex ? "TransformMatchingTex" : "TransformMatchingShapes", "Transform",
                      with_path({Pm("mobject"), Pm("target_mobject"), P("transform_mismatches", PK::Bool, false),
                       P("fade_transform_mismatches", PK::Bool, false), Pa("path_arc", 0.0),
                       P("key_map", PK::Python, "", "{\"a\": \"c\"}: parts paired by hand (their TeX strings)")}),
                      [tex](auto& p, auto& c) -> AnimPtr {
                          auto m = c.lookup(p.s("mobject")), t = c.lookup(p.s("target_mobject"));
                          if (!m || !t) return nullptr;
                          // key_map = {"a": "c", r"\pi": "x"}: string keys and values (TransformMatchingTex)
                          std::vector<std::pair<std::string, std::string>> key_map;
                          std::string text = p.s("key_map");
                          if (!text.empty()) {
                              auto string_at = [&](size_t& i, std::string& out) {
                                  i = text.find_first_of("\"'", i);
                                  if (i == std::string::npos) return false;
                                  char q = text[i];
                                  bool raw = i > 0 && (text[i - 1] == 'r' || text[i - 1] == 'R');
                                  out.clear();
                                  for (++i; i < text.size() && text[i] != q; ++i) {
                                      if (text[i] == '\\' && i + 1 < text.size() && !raw) { ++i; out += text[i] == 'n' ? '\n' : text[i] == 't' ? '\t' : text[i]; }
                                      else out += text[i];
                                  }
                                  ++i;
                                  return true;
                              };
                              size_t i = 0;
                              std::string k1, k2;
                              while (string_at(i, k1)) {
                                  size_t colon = text.find(':', i);
                                  if (colon == std::string::npos) break;
                                  i = colon + 1;
                                  if (!string_at(i, k2)) break;
                                  key_map.push_back({k1, k2});
                              }
                              if (key_map.empty() && c.warnings && text.find_first_not_of("{} \t") != std::string::npos) c.warnings->push_back("key_map " + text + " is not a dict of strings; it is ignored");
                              if (!tex && !key_map.empty() && c.warnings)
                                  c.warnings->push_back("key_map of TransformMatchingShapes: its keys are the shape hashes of Manim, which cannot be written; it is ignored");
                              if (!tex) key_map.clear();
                          }
                          auto g = TransformMatching::make(m, t, tex, p.b("transform_mismatches"), p.b("fade_transform_mismatches"), p.f("path_arc"), key_map);
                          // **kwargs go to every child animation; the group itself takes none (it stays linear, as long as its children)
                          for (auto& ch : g->anims) {
                              if (p.is_set("run_time")) ch->run_time = p.f("run_time");
                              if (p.is_set("rate_func")) ch->rate_func = rate_func_by_name(p.s("rate_func"));
                              if (p.is_set("lag_ratio")) ch->lag_ratio = p.f("lag_ratio");
                              if (p.is_set("suspend_mobject_updating")) ch->suspend_mobject_updating = p.b("suspend_mobject_updating");
                              apply_path_params(*ch, p, &c);
                          }
                          g->retime();
                          g->own_timing = true;
                          return g;
                      }, tex ? "Transforms the parts of a formula with the same TeX into each other; the rest fades."
                             : "Transforms parts with the same shape into each other; the rest fades."));

    // ---- animations driven by a Python lambda
    {
        auto fn = [](const char* n, const char* def) { auto f = P(n, PK::Python, def, "a Python lambda"); f.positional = f.required = true; return f; };
        v.push_back(A("ApplyPointwiseFunction", "Transform", with_path({fn("function", "lambda p: p + 0.3 * np.sin(p[1]) * RIGHT"), Pm("mobject"), Pf("run_time", 3.0, 0.05, 10)}),
                      [mob](auto& p, auto& c) -> AnimPtr {
                          auto m = mob(c, p);
                          if (!m) return nullptr;
                          auto f = std::make_shared<Lambda>(p.s("function"));
                          auto t = std::make_shared<Transform>(m, nullptr);
                          t->make_target = [f](const VMobject& src) {
                              auto copy = src.copy();
                              copy->apply_function([f](const Vec3& q) { return f->map(q); });
                              return copy;
                          };
                          t->run_time = 3;
                          return t;
                      }, "Moves every point of the object through a function."));
        v.push_back(A("ApplyPointwiseFunctionToCenter", "Transform", {fn("function", "lambda p: p + UP"), Pm("mobject")},
                      [](auto&, auto&) -> AnimPtr {
                          // super().__init__(mobject.move_to, **kwargs) leaves ApplyPointwiseFunction's `mobject` out
                          throw std::runtime_error("ApplyPointwiseFunctionToCenter does not work in Manim either (it raises TypeError: "
                                                   "ApplyPointwiseFunction.__init__() missing 1 required positional argument: 'mobject')");
                      }, "Broken in Manim (raises a TypeError when created)."));
        v.push_back(A("Homotopy", "Movement", {fn("homotopy", "lambda x, y, z, t: (x, y + t * np.sin(x), z)"), Pm("mobject"), Pf("run_time", 3.0, 0.05, 10)},
                      [mob](auto& p, auto& c) -> AnimPtr {
                          auto m = mob(c, p);
                          if (!m) return nullptr;
                          auto f = std::make_shared<Lambda>(p.s("homotopy"));
                          if (f->arity() != 4) throw std::runtime_error("Homotopy: the function takes (x, y, z, t)");
                          auto h = std::make_shared<Homotopy>(m, [f](const Vec3& q, double t) {
                              ExprValue x, y, z, tt;
                              x.v.x = q.x; y.v.x = q.y; z.v.x = q.z; tt.v.x = t;
                              return f->call({x, y, z, tt}).v;
                          });
                          h->run_time = 3;
                          return h;
                      }, "A function (x, y, z, t) -> point applied over time."));
    }

    v.push_back(A("Create", "Creation", {Pm("mobject"), Pf("lag_ratio", 1.0, 0, 1)}, [mob](auto& p, auto& c) -> AnimPtr {
        auto m = mob(c, p);
        if (m && m->type_name == "ManimBanner" && m->submobjects.size() >= 2) {  // Manim's @override_animation(Create)
            auto g = BannerCreate(m, p.f("run_time", 2.0));
            if (p.is_set("rate_func")) g->rate_func = rate_func_by_name(p.s("rate_func"));
            return g;
        }
        return m ? std::make_shared<Create>(m) : nullptr; }));
    {
        auto d = A("create", "Creation", {Pm("mobject"), P("line_animation", PK::Python, nullptr, "Table.create: Create (default), Write, FadeIn or GrowFromCenter"),
                                          P("label_animation", PK::Python, nullptr, "Table.create: Write (default)"),
                                          P("element_animation", PK::Python, nullptr, "Table.create: Create (default)"),
                                          P("entry_animation", PK::Python, nullptr, "Table.create: FadeIn (default), for the background rectangles")},
                   [mob](auto& p, auto& c) -> AnimPtr {
                       auto m = mob(c, p);
                       if (!m) return nullptr;
                       if (m->type_name == "StreamLines") {  // vector_field.py:965-1011: every line is created, in random order
                           double rt = p.is_set("run_time") ? p.f("run_time") : (m->attrs.count("virtual_time") ? m->attrs["virtual_time"] : 3.0);
                           auto lines = stream_line_list(*m);
                           double lag = p.is_set("lag_ratio") ? p.f("lag_ratio") : rt / 2 / std::max<size_t>(1, m->submobjects.size());
                           std::mt19937 rng(7);
                           std::shuffle(lines.begin(), lines.end(), rng);  // random.shuffle in Manim (unseeded)
                           std::vector<AnimPtr> anims;
                           for (auto& line : lines) {
                               auto a = std::make_shared<Create>(line);
                               a->run_time = rt;
                               if (p.is_set("rate_func")) a->rate_func = rate_func_by_name(p.s("rate_func"));
                               a->own_timing = true;
                               anims.push_back(a);
                           }
                           auto g = std::make_shared<AnimationGroup>(anims, lag);
                           g->own_timing = true;
                           return g;
                       }
                       if (m->attrs.count("t_rows")) return table_create(m, p);
                       if (m->type_name != "ManimBanner") return std::make_shared<Create>(m);
                       auto g = BannerCreate(m, p.f("run_time", 2.0));
                       if (p.is_set("rate_func")) g->rate_func = rate_func_by_name(p.s("rate_func"));
                       return g;
                   }, "banner.create(): the shapes spiral in and the M fades in; table.create(): the lines, the entries and the labels appear one after the other.");
        d.mobject_method = "create";
        v.push_back(d);
    }
    {   // BraceLabel.creation_anim(label_anim=FadeIn, brace_anim=GrowFromCenter): AnimationGroup(brace_anim(brace), label_anim(label))
        auto d = A("creation_anim", "Creation", {Pm("mobject"), P("label_anim", PK::Python, "FadeIn", "FadeIn, Write, Create or GrowFromCenter"),
                                                  P("brace_anim", PK::Python, "GrowFromCenter", "FadeIn, Write, Create or GrowFromCenter")},
                   [mob](auto& p, auto& c) -> AnimPtr {
                       auto m = mob(c, p);
                       if (!m) return nullptr;
                       if ((m->type_name != "BraceLabel" && m->type_name != "BraceText") || m->submobjects.size() < 2)
                           throw std::runtime_error("creation_anim is a method of BraceLabel and BraceText");
                       auto make = [](std::string kind, const MobPtr& target) -> AnimPtr {
                           size_t a = kind.find_first_not_of(" \t\"'"), b = kind.find_last_not_of(" \t\"'");
                           kind = a == std::string::npos ? "" : kind.substr(a, b - a + 1);
                           if (kind.rfind("manim.", 0) == 0) kind = kind.substr(6);
                           if (kind == "FadeIn") return FadeIn(target);
                           if (kind == "GrowFromCenter") return GrowFromCenter(target);
                           if (kind == "Write") return std::make_shared<Write>(target);
                           if (kind == "Create") return std::make_shared<Create>(target);
                           throw std::runtime_error("creation_anim: " + kind + " is not supported (FadeIn, GrowFromCenter, Write, Create)");
                       };
                       auto h = m->hidden_parts.find("brace");
                       MobPtr brace = h != m->hidden_parts.end() ? h->second : m->submobjects[0];
                       return std::make_shared<AnimationGroup>(std::vector<AnimPtr>{make(p.s("brace_anim", "GrowFromCenter"), brace),
                                                                                    make(p.s("label_anim", "FadeIn"), m->submobjects[1])});
                   }, "brace_label.creation_anim(): the brace grows from its centre while the label fades in.");
        d.mobject_method = "creation_anim";
        v.push_back(d);
    }
    {
        auto d = A("expand", "Creation", {Pm("mobject"), Pe("direction", "center", {"left", "center", "right"})},
                   [mob](auto& p, auto& c) -> AnimPtr {
                       auto m = mob(c, p);
                       if (!m) return nullptr;
                       auto a = BannerExpand(m, p.s("direction", "center"));
                       if (p.is_set("run_time")) a->run_time = p.f("run_time");
                       a->own_timing = true;
                       return a;
                   }, "banner.expand(): a ManimBanner's logo slides apart and shows the whole name.");
        d.mobject_method = "expand";
        v.push_back(d);
    }
    {   // StreamLines.end_animation(): the flowing lines end smoothly, fully displayed (vector_field.py:1024-1143)
        auto d = A("end_animation", "Vector fields", {Pm("mobject")}, [mob](auto& p, auto& c) -> AnimPtr {
            auto g = mob(c, p);
            if (!g) return nullptr;
            if (g->type_name != "StreamLines") throw std::runtime_error("end_animation is a method of StreamLines");
            bool real = c.scene != nullptr;  // false: only the duration is needed, the mobject must not change
            if (real && !(g->attrs.count("flowing") && g->attrs["flowing"] != 0))
                throw std::runtime_error("You have to start the animation before fading it out.");
            double fs = g->attrs.count("flow_speed") ? g->attrs["flow_speed"] : 1.0, tw = g->attrs.count("time_width") ? g->attrs["time_width"] : 0.3;
            double vt = g->attrs.count("virtual_time") ? g->attrs["virtual_time"] : 3.0;
            double max_run_time = vt / fs;
            RateFunc ease_out_sine = rate_func_by_name("ease_out_sine");
            double creation_starting_speed = ease_out_sine(0.001) * 1000;
            double creation_run_time = max_run_time / (1 + tw) * creation_starting_speed;  // starts as fast as the regular flash, then eases out
            double dt = 1.0 / c.fps;
            RateFunc flash_rate = rate_func_by_name(g->attr_text.empty() ? "linear" : g->attr_text);
            if (real) {  // self.remove_updater(self.flow_animation)
                g->attrs["flowing"] = 0;
                for (size_t i = g->updaters.size(); i-- > 0;)
                    if (i < g->updater_sources.size() && g->updater_sources[i] == "__stream_flow__") {
                        g->updaters.erase(g->updaters.begin() + (long long)i);
                        g->updater_sources.erase(g->updater_sources.begin() + (long long)i);
                    }
            }
            auto remove_line = [g](const MobPtr& line) {
                g->submobjects.erase(std::remove(g->submobjects.begin(), g->submobjects.end(), line), g->submobjects.end());
            };
            std::vector<AnimPtr> out;
            for (auto& line : stream_line_list(*g)) {
                auto create = std::make_shared<Create>(line);
                create->run_time = creation_run_time;
                create->rate_func = ease_out_sine;
                create->own_timing = true;
                double time = line->attrs.count("time") ? line->attrs["time"] : 0.0;
                double line_run = line->attrs.count("run_time") ? line->attrs["run_time"] : max_run_time;
                AnimPtr first;
                if (time <= 0) {
                    first = std::make_shared<StreamAlphaAnimation>(line, -time / fs, [](VMobject& m, double, double raw) {  // hide_and_wait
                        if (raw <= 0) m.stroke_opacity = 0;
                        else if (raw >= 1) m.stroke_opacity = 1;
                    });
                    if (real) { remove_line(line); stream_flash(*line, 1, tw, flash_rate); }  // line.anim.finish()
                } else {
                    double remaining = max_run_time - time / fs;
                    first = std::make_shared<StreamAlphaAnimation>(line, remaining, [=](VMobject& m, double, double raw) {  // finish_updater_cycle
                        // line.time += dt * flow_speed at every frame of `remaining` seconds, counted from the first frame
                        double now = time + std::round(raw * remaining / dt) * dt * fs;
                        m.attrs["time"] = now;
                        stream_flash(m, std::min(now / line_run, 1.0), tw, flash_rate);
                        if (raw >= 1) { remove_line(line); stream_flash(m, 1, tw, flash_rate); }
                    });
                }
                first->own_timing = true;
                out.push_back(std::make_shared<Succession>(std::vector<AnimPtr>{first, create}));
            }
            auto group = std::make_shared<AnimationGroup>(out);
            group->own_timing = true;
            return group;
        }, "stream_lines.end_animation(): the flowing stream lines end smoothly, fully displayed.");
        d.mobject_method = "end_animation";
        v.push_back(d);
    }
    {
        auto ms = P("mobjects", PK::MobjectList, json::array());
        ms.positional = true; ms.required = true;
        auto d = A("auto_zoom", "Camera", {Pm("mobject"), ms, Pf("margin", 0.0, 0, 5), P("only_mobjects_in_frame", PK::Bool, false), P("animate", PK::Bool, true)},
                   [mob](auto& p, auto& c) -> AnimPtr {
                       auto frame = mob(c, p);
                       if (!frame) return nullptr;
                       AutoZoom z = auto_zoom_target(*frame, auto_zoom_list(p, c), p.b("only_mobjects_in_frame", false), p.f("margin"));
                       return mc::Animate(frame, [z](VMobject& t) { auto_zoom_apply(t, z); });
                   }, "self.camera.auto_zoom(mobjects, margin): moves and scales the camera frame so that it shows these mobjects.");
        d.mobject_method = "auto_zoom";
        v.push_back(d);
    }
    {   // ZoomedScene.get_zoom_in_animation(): the zoomed camera's frame comes in from the whole screen
        auto d = A("get_zoom_in_animation", "Camera", {Pm("mobject"), Pm("camera_frame", false)}, [mob](auto& p, auto& c) -> AnimPtr {
            auto frame = mob(c, p);
            if (!frame) return nullptr;
            MobPtr full = p.is_set("camera_frame") ? mob(c, p, "camera_frame") : nullptr;  // self.camera.frame
            auto t = std::make_shared<Transform>(frame, nullptr);
            t->make_target = [](const VMobject& m) { return m.copy(); };
            t->make_start = [full](const VMobject& m) {
                auto s = m.copy();
                const FrameConfig& fc = frame_config();
                rescale_to_fit(*s, full ? full->width() : fc.camera_width > 0 ? fc.camera_width : fc.width, 0, true);
                rescale_to_fit(*s, full ? full->height() : fc.camera_width > 0 ? fc.camera_height : fc.height, 1, true);
                s->shift(-s->get_center());
                for (auto* x : s->family()) x->stroke_width = 0;
                return s;
            };
            t->run_time = p.f("run_time", 2.0);
            if (p.is_set("rate_func")) t->rate_func = rate_func_by_name(p.s("rate_func"));
            t->own_timing = true;
            return t;
        }, "self.get_zoom_in_animation() (ZoomedScene): the zoomed camera's frame shrinks from the whole screen to its place.");
        d.mobject_method = "get_zoom_in_animation";
        v.push_back(d);
        // ZoomedScene.get_zoomed_display_pop_out_animation(): the display comes out of the frame
        auto e = A("get_zoomed_display_pop_out_animation", "Camera", {Pm("mobject"), Pm("frame", false)}, [mob](auto& p, auto& c) -> AnimPtr {
            auto display = mob(c, p);
            if (!display) return nullptr;
            MobPtr frame = p.is_set("frame") ? mob(c, p, "frame") : display->view_of;
            if (!frame) throw std::runtime_error("get_zoomed_display_pop_out_animation: the zoomed camera's frame is missing");
            auto t = std::make_shared<Transform>(display, nullptr);
            t->make_target = [](const VMobject& m) { return m.copy(); };
            t->make_start = [frame](const VMobject& m) {  // display.replace(frame, stretch=True)
                auto s = m.copy();
                rescale_to_fit(*s, frame->width(), 0, true);
                rescale_to_fit(*s, frame->height(), 1, true);
                s->shift(frame->get_center() - s->get_center());
                return s;
            };
            return t;
        }, "self.get_zoomed_display_pop_out_animation() (ZoomedScene): the display grows out of the zoomed camera's frame.");
        e.mobject_method = "get_zoomed_display_pop_out_animation";
        v.push_back(e);
    }
    v.push_back(A("Uncreate", "Creation", {Pm("mobject")}, [mob](auto& p, auto& c) -> AnimPtr {
        auto m = mob(c, p); return m ? Uncreate(m) : nullptr; }));
    // Write(reverse=True) only inverts the order of the submobjects (remover defaults to reverse, introducer is not reverse);
    // Unwrite is Write(reverse=True, reverse_rate_function=True). stroke_width / stroke_color go to DrawBorderThenFill.
    auto write_stroke = [](Write& w, const ParamReader& p) {
        if (p.is_set("stroke_width")) w.stroke_width = p.f("stroke_width");
        if (p.is_set("stroke_color")) { w.has_stroke_color = true; w.stroke_color = p.color("stroke_color"); }
    };
    v.push_back(A("Write", "Creation", {Pm("vmobject"), P("reverse", PK::Bool, false), Pf("stroke_width", 2.0, 0, 10), P("stroke_color", PK::Color, nullptr)},
                  [mob, write_stroke](auto& p, auto& c) -> AnimPtr {
        auto m = mob(c, p, "vmobject");
        if (!m) return nullptr;
        auto w = std::make_shared<Write>(m, p.b("reverse"));
        write_stroke(*w, p);
        return w; }));
    v.push_back(A("Unwrite", "Creation", {Pm("vmobject"), P("reverse", PK::Bool, true), Pf("stroke_width", 2.0, 0, 10), P("stroke_color", PK::Color, nullptr)},
                  [mob, write_stroke](auto& p, auto& c) -> AnimPtr {
        auto m = mob(c, p, "vmobject");
        if (!m) return nullptr;
        auto w = std::make_shared<Write>(m, p.b("reverse", true), true);
        write_stroke(*w, p);
        return w; }));
    v.push_back(A("DrawBorderThenFill", "Creation", {Pm("vmobject"), Pf("stroke_width", 2.0, 0, 10), P("stroke_color", PK::Color, nullptr)},
                  [mob](auto& p, auto& c) -> AnimPtr {
                      auto m = mob(c, p, "vmobject");
                      if (!m) return nullptr;
                      auto a = std::make_shared<DrawBorderThenFill>(m);
                      a->stroke_width = p.f("stroke_width");
                      if (p.is_set("stroke_color")) { a->has_stroke_color = true; a->stroke_color = p.color("stroke_color"); }
                      return a;
                  }));
    auto fade = [mob](bool in) {
        return [in](const ParamReader& p, BuildCtx& c) -> AnimPtr {
            std::vector<AnimPtr> as;
            std::vector<MobPtr> ms;
            for (auto& id : p.strings("mobjects"))
                if (auto m = c.lookup(id)) ms.push_back(m);
            if (ms.empty()) return nullptr;
            // _Fade.__init__: shift = target_position - centre of the (group of) mobject(s), and FadeIn then starts there
            Vec3 shift = p.vec("shift");
            bool point_target = false;
            Vec3 target;
            if (!p.is_set("shift") && point_of(p, c, "target_position", target)) {
                MobPtr all = VGroup(ms);
                all->type_name = "Group";
                shift = target - (ms.size() == 1 ? ms[0]->get_center() : all->get_center());
                point_target = true;
            }
            // several mobjects: one Transform of Group(*mobjects), so shift, scale, rate_func and lag_ratio act on the group
            MobPtr whole = ms.size() == 1 ? ms[0] : VGroup(ms);
            if (ms.size() > 1) whole->type_name = "Group";  // (its centre counts every point, handles included)

            auto a = in ? FadeIn(whole, shift, p.f("scale", 1), point_target) : FadeOut(whole, shift, p.f("scale", 1));
            if (ms.size() > 1) a->restore_by_family = true;
            return a;
        };
    };
    auto mobs = P("mobjects", PK::MobjectList, json::array());
    mobs.positional = mobs.variadic = true; mobs.required = true;
    auto tpos = Pmp("target_position");
    tpos.positional = false; tpos.required = false;
    v.push_back(A("FadeIn", "Fading", with_path({mobs, Pv("shift", nullptr), tpos, Pf("scale", 1.0, 0, 5)}), fade(true)));
    v.push_back(A("FadeOut", "Fading", with_path({mobs, Pv("shift", nullptr), tpos, Pf("scale", 1.0, 0, 5)}), fade(false)));
    auto pc = P("point_color", PK::Color, nullptr, "Colour while the object is still a point");
    // optional colour parameter -> pointer (nullptr when it is not set)
    auto point_color = [](const ParamReader& p, Color& store) -> const Color* {
        if (!p.is_set("point_color")) return nullptr;
        store = p.color("point_color");
        return &store;
    };
    v.push_back(A("GrowFromCenter", "Growing", with_path({Pm("mobject"), pc}), [mob, point_color](auto& p, auto& c) -> AnimPtr {
        Color col; auto m = mob(c, p); return m ? GrowFromCenter(m, point_color(p, col)) : nullptr; }));
    auto gpoint = Pmp("point");  // a point or a mobject (its centre), like Manim's move_to
    gpoint.required = false; gpoint.def = V(ORIGIN);
    v.push_back(A("GrowFromPoint", "Growing", with_path({Pm("mobject"), gpoint, pc}), [mob, point_color](auto& p, auto& c) -> AnimPtr {
        Color col; auto m = mob(c, p);
        Vec3 at = ORIGIN;
        if (!m || !point_of(p, c, "point", at)) return m ? GrowFromPoint(m, ORIGIN, point_color(p, col)) : nullptr;
        return GrowFromPoint(m, at, point_color(p, col)); }));
    v.push_back(A("GrowFromEdge", "Growing", with_path({Pm("mobject"), Pv("edge", V(DOWN)), pc}), [mob, point_color](auto& p, auto& c) -> AnimPtr {
        Color col; auto m = mob(c, p); return m ? GrowFromEdge(m, p.vec("edge"), point_color(p, col)) : nullptr; }));
    v.push_back(A("SpinInFromNothing", "Growing", {Pm("mobject"), Pa("angle", PI / 2), pc}, [mob, point_color](auto& p, auto& c) -> AnimPtr {
        Color col; auto m = mob(c, p); return m ? SpinInFromNothing(m, p.f("angle"), point_color(p, col)) : nullptr; }));
    auto tf = [mob](int kind) {
        return [kind](const ParamReader& p, BuildCtx& c) -> AnimPtr {
            auto a = c.lookup(p.s("mobject")), b = c.lookup(p.s("target_mobject"));
            if (!a || !b) return nullptr;
            AnimPtr r = kind == 0 ? std::make_shared<Transform>(a, b) : kind == 1 ? ReplacementTransform(a, b)
                                                                                  : TransformFromCopy(a, b, c.scene);
            auto t = std::static_pointer_cast<Transform>(r);
            t->path_arc = p.f("path_arc");
            t->path_arc_axis = p.vec("path_arc_axis", OUT);
            if (kind == 0 && p.b("replace_mobject_with_target_in_scene")) t->replace_in_scene = true;
            return r;
        };
    };
    auto tgt = Pm("target_mobject");
    v.push_back(A("Transform", "Transform",
                  with_path({Pm("mobject"), tgt, path_params()[2], Pa("path_arc", 0.0), Pv("path_arc_axis", V(OUT)), path_params()[3],
                   P("replace_mobject_with_target_in_scene", PK::Bool, false)}), tf(0)));
    v.push_back(A("ReplacementTransform", "Transform", with_path({Pm("mobject"), tgt, Pa("path_arc", 0.0), Pv("path_arc_axis", V(OUT))}), tf(1)));
    v.push_back(A("TransformFromCopy", "Transform", with_path({Pm("mobject"), tgt, Pa("path_arc", 0.0), Pv("path_arc_axis", V(OUT))}), tf(2)));
    v.push_back(A("FadeToColor", "Transform", with_path({Pm("mobject"), [] { auto c = P("color", PK::Color, "#FFFF00"); c.positional = true; return c; }()}),
                  [mob](auto& p, auto& c) -> AnimPtr { auto m = mob(c, p); return m ? FadeToColor(m, p.color("color")) : nullptr; }));
    v.push_back(A("ScaleInPlace", "Transform", with_path({Pm("mobject"), [] { auto s = Pf("scale_factor", 2.0, 0, 5); s.positional = true; return s; }()}),
                  [mob](auto& p, auto& c) -> AnimPtr { auto m = mob(c, p); return m ? ScaleInPlace(m, p.f("scale_factor")) : nullptr; }));
    v.push_back(A("ShrinkToCenter", "Transform", with_path({Pm("mobject")}), [mob](auto& p, auto& c) -> AnimPtr {
        auto m = mob(c, p); return m ? ShrinkToCenter(m) : nullptr; }));
    ParamDef indicate_color = P("color", PK::Color, "#FFFF00");
    indicate_color.or_none = true;  // color=None: only the size changes
    v.push_back(A("Indicate", "Indication", {Pm("mobject"), Pf("scale_factor", 1.2, 0, 3), indicate_color, P("rate_func", PK::RateFunc, nullptr)},  // indication.py:152 order
                  [mob](auto& p, auto& c) -> AnimPtr {
                      auto m = mob(c, p);
                      if (!m) return nullptr;
                      const bool none = p.values().value("color", json()) == json("none");
                      auto a = Indicate(m, p.f("scale_factor"), none ? Color{} : p.color("color"), !none);
                      if (auto* t = dynamic_cast<Transform*>(a.get()); t && p.raw("color").is_array())
                          t->make_target = [cols = p.colors("color"), inner = t->make_target](const VMobject& src) {
                              auto s = inner(src);
                              color_rows(*s, cols);
                              return s;
                          };
                      return a;
                  }));
    v.push_back(A("Wiggle", "Indication",
                  {Pm("mobject"), Pf("scale_value", 1.1, 0.5, 2), Pa("rotation_angle", 0.01 * TAU), Pi("n_wiggles", 6, 1, 20),
                   Pv("scale_about_point", nullptr), Pv("rotate_about_point", nullptr)},
                  [mob](auto& p, auto& c) -> AnimPtr {
                      auto m = mob(c, p);
                      if (!m) return nullptr;
                      auto w = std::make_shared<Wiggle>(m);
                      w->scale_value = p.f("scale_value"); w->rotation_angle = p.f("rotation_angle"); w->n_wiggles = p.i("n_wiggles");
                      w->fps = c.fps > 0 ? c.fps : 30;
                      if (p.is_set("scale_about_point")) { w->has_scale_about = true; w->scale_about_point = p.vec("scale_about_point"); }
                      if (p.is_set("rotate_about_point")) { w->has_rotate_about = true; w->rotate_about_point = p.vec("rotate_about_point"); }
                      return w;
                  }));
    v.push_back(A("GrowArrow", "Growing", with_path({Pm("arrow"), pc}), [mob, point_color](auto& p, auto& c) -> AnimPtr {
        Color col; auto m = mob(c, p, "arrow"); return m ? GrowArrow(m, point_color(p, col)) : nullptr; }));
    v.push_back(A("ShowPassingFlash", "Indication", {Pm("mobject"), Pf("time_width", 0.1, 0.01, 1)},
                  [mob](auto& p, auto& c) -> AnimPtr {
                      auto m = mob(c, p);
                      return m ? std::make_shared<ShowPassingFlash>(m, p.f("time_width")) : nullptr;
                  }));
    v.push_back(A("Circumscribe", "Indication",
                  {Pm("mobject"), P("shape", PK::Python, "", "Rectangle (default) or Circle"), P("fade_in", PK::Bool, false),
                   P("fade_out", PK::Bool, false), Pf("time_width", 0.3, 0.01, 1), Pf("buff", 0.1, 0, 2), P("color", PK::Color, "#FFFF00"),
                   Pf("run_time", nullptr, 0.05, 10), Pf("stroke_width", 4.0, 0, 20)},  // indication.py:613 order: ..., fade_out, time_width, buff, color, run_time, stroke_width
                  [mob](auto& p, auto& c) -> AnimPtr {
                      auto m = mob(c, p);
                      if (!m) return nullptr;
                      auto a = Circumscribe(m, p.f("buff"), p.color("color"), p.f("time_width"), p.f("stroke_width"),
                                            p.s("shape") == "Circle", p.b("fade_in"), p.b("fade_out"), p.f("run_time", 1.0));
                      auto* g = dynamic_cast<AnimationGroup*>(a.get());
                      if (g && p.is_set("lag_ratio")) {
                          // run_time is that of the two halves; Succession(..., lag_ratio=0.5) then lasts as long as they do together
                          g->group_lag = p.f("lag_ratio");
                          g->retime();
                          if (p.is_set("rate_func")) g->rate_func = rate_func_by_name(p.s("rate_func"));
                          g->own_timing = true;
                      }
                      return a;
                  }));
    v.push_back(A("Rotate", "Movement",
                  with_path({Pm("mobject"), Pa("angle", PI), Pv("axis", V(OUT)), Pv("about_point", nullptr), Pv("about_edge", nullptr)}),
                  [mob](auto& p, auto& c) -> AnimPtr {
                      auto m = mob(c, p);
                      if (!m) return nullptr;
                      const Vec3 axis = p.vec("axis", OUT), about = p.is_set("about_point") ? p.vec("about_point") : m->get_center();
                      const double angle = p.f("angle");
                      if (p.is_set("path_arc") || p.is_set("path_arc_axis") || !p.s("path_func").empty()) {
                          // Transform(mobject, path_arc_centers=about_point, path_arc=angle, path_arc_axis=axis) to the turned copy
                          auto t = std::make_shared<Transform>(m, nullptr);
                          t->make_target = [angle, axis, about](const VMobject& mob) { auto s = mob.copy(); s->rotate(angle, axis, about); return s; };
                          t->has_path_func = true;  // (apply_path_params puts a given path_func here)
                          t->path_func = path_along_circles(p.is_set("path_arc") ? p.f("path_arc") : angle, about, p.is_set("path_arc_axis") ? p.vec("path_arc_axis", OUT) : axis);
                          return t;
                      }
                      auto r = std::make_shared<Rotate>(m, angle, axis);
                      r->has_about_point = true;  // Rotate.__init__: about_point = mobject.get_center() when the animation is made
                      r->about_point = about;
                      return r;
                  }));
    v.push_back(A("MoveAlongPath", "Movement", {Pm("mobject"), Pm("path")}, [](auto& p, auto& c) -> AnimPtr {
        auto m = c.lookup(p.s("mobject")), path = c.lookup(p.s("path"));
        return m && path ? std::make_shared<MoveAlongPath>(m, path) : nullptr; }));

    // ---- transform variants
    v.push_back(A("ClockwiseTransform", "Transform", with_path({Pm("mobject"), tgt, Pa("path_arc", -PI)}), tf(0)));
    v.push_back(A("CounterclockwiseTransform", "Transform", with_path({Pm("mobject"), tgt, Pa("path_arc", PI)}), tf(0)));
    auto cyclic = [](const ParamReader& p, BuildCtx& c) -> AnimPtr {
        std::vector<MobPtr> ms;
        for (auto& id : p.strings("mobjects"))
            if (auto m = c.lookup(id)) ms.push_back(m);
        return ms.empty() ? nullptr : CyclicReplace(ms, p.f("path_arc"));
    };
    v.push_back(A("CyclicReplace", "Transform", with_path({mobs, Pa("path_arc", PI / 2)}), cyclic,
                  "Each object moves to the place of the next one."));
    v.push_back(A("Swap", "Transform", with_path({mobs, Pa("path_arc", PI / 2)}), cyclic, "Two objects change places."));
    auto fade_tf = [](bool pieces) {
        return [pieces](const ParamReader& p, BuildCtx& c) -> AnimPtr {
            auto a = c.lookup(p.s("mobject")), b = c.lookup(p.s("target_mobject"));
            if (!a || !b) return nullptr;
            auto t = std::make_shared<FadeTransform>(a, b);
            t->stretch = p.b("stretch", true);
            t->dim_to_match = p.i("dim_to_match", 1);
            t->pieces = pieces;
            return t;
        };
    };
    v.push_back(A("FadeTransform", "Transform", with_path({Pm("mobject"), tgt, P("stretch", PK::Bool, true), Pi("dim_to_match", 1, 0, 2)}),
                  fade_tf(false), "Fades one object into another."));
    v.push_back(A("FadeTransformPieces", "Transform", with_path({Pm("mobject"), tgt, P("stretch", PK::Bool, true), Pi("dim_to_match", 1, 0, 2)}),
                  fade_tf(true)));
    {
        auto mat = P("matrix", PK::Python, "[[1, 1], [0, 1]]", "2x2 or 3x3 matrix, e.g. [[1, 1], [0, 2/3]]");
        mat.positional = mat.required = true;
        v.push_back(A("ApplyMatrix", "Transform", with_path({mat, Pm("mobject"), Pv("about_point", V(ORIGIN)), Pf("run_time", 3.0, 0.05, 10)}),
                      [mob](auto& p, auto& c) -> AnimPtr {
                          auto m = mob(c, p);
                          if (!m) return nullptr;
                          auto rows = matrix_rows(p.s("matrix"), "ApplyMatrix");
                          size_t n = rows.size();
                          if (n != 2 && n != 3) throw std::runtime_error("ApplyMatrix: Matrix has bad dimensions");
                          std::vector<double> mat9 = {1, 0, 0, 0, 1, 0, 0, 0, 1};
                          for (size_t r = 0; r < n; ++r) {
                              if (rows[r].size() != n) throw std::runtime_error("ApplyMatrix: Matrix has bad dimensions");
                              for (size_t k = 0; k < n; ++k) mat9[r * 3 + k] = rows[r][k];
                          }
                          return ApplyMatrix(m, mat9, p.vec("about_point", ORIGIN));
                      }));
    }

    // ---- creation
    // Manim's AddTextWordByWord ("currently broken" there): a Succession of ShowIncreasingSubsets(letter) and Animation(letter)
    // for every letter. A letter has no submobjects, so nothing is hidden: the text is simply there for the time it takes.
    v.push_back(A("AddTextWordByWord", "Creation", {Pm("text_mobject"), Pf("time_per_char", 0.06, 0.01, 1)},
                  [mob](auto& p, auto& c) -> AnimPtr {
                      auto m = mob(c, p, "text_mobject");
                      if (!m) return nullptr;
                      std::vector<AnimPtr> anims;
                      for (auto& word : m->submobjects) {
                          double len = (double)(word->has_points() ? 1 : 0) + (double)word->submobjects.size();  // Mobject.__len__
                          auto show = std::make_shared<ShowIncreasingSubsets>(word);
                          show->rate_func = linear;
                          show->run_time = p.f("time_per_char", 0.06) * len;
                          auto hold = std::make_shared<Animation>(word);
                          hold->run_time = 0.005 * std::pow(len, 1.5);
                          anims.push_back(show);
                          anims.push_back(hold);
                      }
                      if (anims.empty()) return nullptr;
                      auto g = std::make_shared<Succession>(std::move(anims));
                      if (p.is_set("rate_func")) g->rate_func = rate_func_by_name(p.s("rate_func"));
                      g->own_timing = true;  // Manim does not pass run_time on: the time is the sum of the letters
                      return g;
                  }, "Manim's (broken) word-by-word animation: the text is shown for 0.065 s per letter."));
    v.push_back(A("ShowPartial", "Creation", {Pm("mobject")}, [](auto&, auto&) -> AnimPtr {
        throw std::runtime_error("ShowPartial is the base class of Create and ShowPassingFlash: Manim raises 'Please use Create or ShowPassingFlash'");
    }, "Base class of Create / ShowPassingFlash; not an animation of its own (Manim raises an error)."));
    v.push_back(A("TransformAnimations", "Transform", {pos(P("start_anim", PK::Python, "")), pos(P("end_anim", PK::Python, ""))},
                  [](auto&, auto&) -> AnimPtr {
                      throw std::runtime_error("TransformAnimations does not work in Manim either (it raises AttributeError: 'target_copy' when it is played)");
                  }, "Broken in Manim (raises an error when played)."));
    // int_func=np.floor / np.ceil / np.round: how the subset size is made an integer
    auto int_func_param = [] { return P("int_func", PK::Python, "", "np.floor, np.ceil or np.round"); };
    auto int_func_of = [](const ParamReader& p, ShowIncreasingSubsets::Int fallback, ShowIncreasingSubsets& a) {
        std::string t = p.s("int_func");
        if (t.rfind("lambda", 0) == 0) {
            auto f = std::make_shared<Lambda>(t);
            a.int_lambda = [f](double x) { return f->number(x); };
            return fallback;
        }
        t.erase(std::remove_if(t.begin(), t.end(), [](char ch) { return ch == ' ' || ch == '\t'; }), t.end());
        if (t.empty()) return fallback;
        std::string name = t.substr(t.rfind('.') == std::string::npos ? 0 : t.rfind('.') + 1);
        if (name == "ceil") return ShowIncreasingSubsets::Int::Ceil;
        if (name == "trunc" || name == "int" || name == "fix") a.int_lambda = [](double x) { return std::trunc(x); };
        if (name == "floor" || a.int_lambda) return ShowIncreasingSubsets::Int::Floor;
        if (name == "round" || name == "rint" || name == "around") return ShowIncreasingSubsets::Int::Round;
        throw std::runtime_error("int_func=" + t + ": only np.floor, np.ceil and np.round are understood");
    };
    v.push_back(A("ShowIncreasingSubsets", "Creation", {Pm("group"), P("reverse_rate_function", PK::Bool, false), int_func_param()},
                  [mob, int_func_of](auto& p, auto& c) -> AnimPtr {
                      auto m = mob(c, p, "group");
                      if (!m) return nullptr;
                      auto a = std::make_shared<ShowIncreasingSubsets>(m);
                      a->reverse_rate = p.b("reverse_rate_function");
                      a->int_func = int_func_of(p, ShowIncreasingSubsets::Int::Floor, *a);
                      return a;
                  }, "Shows the members of a group one after the other."));
    auto one_by_one_group = P("group", PK::MobjectList, json::array());  // Group(*group): any iterable of mobjects
    one_by_one_group.positional = true; one_by_one_group.required = true;
    v.push_back(A("ShowSubmobjectsOneByOne", "Creation", {one_by_one_group, int_func_param()}, [int_func_of](auto& p, auto& c) -> AnimPtr {
        std::vector<MobPtr> ms;
        for (auto& id : p.strings("group"))
            if (auto x = c.lookup(id)) ms.push_back(x);
        if (ms.empty()) return nullptr;
        MobPtr m = ms.size() == 1 ? ms[0] : VGroup(ms);
        auto a = std::make_shared<ShowIncreasingSubsets>(m);
        a->int_func = int_func_of(p, ShowIncreasingSubsets::Int::Ceil, *a);
        a->one_by_one = true;
        a->fps = c.fps;
        return a;
    }, "Shows one member of a group at a time."));
    for (bool remove : {false, true})
        v.push_back(A(remove ? "RemoveTextLetterByLetter" : "AddTextLetterByLetter", "Creation",
                      {Pm("text"), Pf("time_per_char", 0.1, 0.01, 1), int_func_param()}, [remove, int_func_of](auto& p, auto& c) -> AnimPtr {
                          auto m = c.lookup(p.s("text"));
                          if (!m) return nullptr;
                          auto a = AddTextLetterByLetter(m, p.f("time_per_char"), c.fps, remove);
                          auto s = std::static_pointer_cast<ShowIncreasingSubsets>(a);
                          s->int_func = int_func_of(p, ShowIncreasingSubsets::Int::Ceil, *s);
                          return a;
                      }));
    for (bool untype : {false, true})
        v.push_back(A(untype ? "UntypeWithCursor" : "TypeWithCursor", "Creation",
                      {Pm("text"), Pm("cursor"), Pf("buff", 0.1, 0, 1), P("keep_cursor_y", PK::Bool, true), P("leave_cursor_on", PK::Bool, true),
                       Pf("time_per_char", 0.1, 0.01, 1), int_func_param()},
                      [untype, int_func_of](auto& p, auto& c) -> AnimPtr {
                          auto m = c.lookup(p.s("text")), cur = c.lookup(p.s("cursor"));
                          if (!m || !cur) return nullptr;
                          auto a = std::make_shared<TypeWithCursor>(m, cur, p.f("time_per_char", 0.1), c.fps, untype);
                          a->buff = p.f("buff", 0.1);
                          a->int_func = int_func_of(p, ShowIncreasingSubsets::Int::Ceil, *a);
                          a->keep_cursor_y = p.b("keep_cursor_y", true);
                          a->leave_cursor_on = p.b("leave_cursor_on", true);
                          return a;
                      }, untype ? "Removes text letter by letter, with a cursor." : "Types text letter by letter, with a cursor."));
    v.push_back(A("SpiralIn", "Creation", {Pm("shapes"), Pf("scale_factor", 8.0, 0, 20), Pf("fade_in_fraction", 0.3, 0.01, 1)},
                  [mob](auto& p, auto& c) -> AnimPtr {
                      auto m = mob(c, p, "shapes");
                      if (!m) return nullptr;
                      auto a = std::make_shared<SpiralIn>(m);
                      a->scale_factor = p.f("scale_factor");
                      a->fade_in_fraction = p.f("fade_in_fraction");
                      return a;
                  }, "The members of a group fly in on a spiral."));

    v.push_back(A("Animation", "Composition", {Pm("mobject")}, [mob](auto& p, auto& c) -> AnimPtr {
        auto m = mob(c, p);
        return m ? std::make_shared<Animation>(m) : nullptr;
    }, "The base animation: the object is shown, nothing changes."));
    v.push_back(A("MaintainPositionRelativeTo", "Movement", {Pm("mobject"), Pm("tracked_mobject")}, [mob](auto& p, auto& c) -> AnimPtr {
        auto m = mob(c, p), t = c.lookup(p.s("tracked_mobject"));
        return m && t ? std::make_shared<MaintainPositionRelativeTo>(m, t) : nullptr;
    }, "Keeps the object at the same offset from another one that moves in the same step (list it after that animation)."));
    {
        auto fn = [](const char* n, const char* def) { auto f = P(n, PK::Python, def, "a Python lambda"); f.positional = f.required = true; return f; };
        v.push_back(A("SmoothedVectorizedHomotopy", "Movement",
                      {fn("homotopy", "lambda x, y, z, t: (x, y + t * np.sin(x), z)"), Pm("mobject"), Pf("run_time", 3.0, 0.05, 10)},
                      [mob](auto& p, auto& c) -> AnimPtr {
                          auto m = mob(c, p);
                          if (!m) return nullptr;
                          auto f = std::make_shared<Lambda>(p.s("homotopy"));
                          if (f->arity() != 4) throw std::runtime_error("SmoothedVectorizedHomotopy: the function takes (x, y, z, t)");
                          struct Smoothed : Homotopy {
                              using Homotopy::Homotopy;
                              void interpolate_submobject(VMobject& sub, const VMobject& start, const std::vector<const VMobject*>& e, double a) override {
                                  Homotopy::interpolate_submobject(sub, start, e, a);
                                  auto kids = sub.submobjects;  // make_smooth works on the family: only this node here
                                  sub.submobjects.clear();
                                  sub.make_smooth();
                                  sub.submobjects = kids;
                              }
                          };
                          return std::make_shared<Smoothed>(m, [f](const Vec3& q, double t) {
                              ExprValue x, y, z, tt;
                              x.v.x = q.x; y.v.x = q.y; z.v.x = q.z; tt.v.x = t;
                              return f->call({x, y, z, tt}).v;
                          });
                      }, "A homotopy whose result is smoothed."));
        v.push_back(A("ApplyComplexFunction", "Transform", with_path({fn("function", "lambda z: z**2"), Pm("mobject")}),
                      [mob](auto& p, auto& c) -> AnimPtr {
                          auto m = mob(c, p);
                          if (!m) return nullptr;
                          auto f = std::make_shared<Lambda>(p.s("function"));
                          auto t = std::make_shared<Transform>(m, nullptr);
                          t->make_target = [f](const VMobject& src) {
                              auto copy = src.copy();
                              copy->apply_function([f](const Vec3& q) { Vec3 o = q; f->complex_map(q.x, q.y, 0, o.x, o.y); return o; });
                              return copy;
                          };
                          // (Manim's _init_path_func, which would bend the path by arg f(1), is never called in 0.22)
                          return t;
                      }, "Applies a complex function z -> w to the object."));
        v.push_back(A("ComplexHomotopy", "Movement", {fn("complex_homotopy", "lambda z, t: z**(1 + t)"), Pm("mobject"), Pf("run_time", 3.0, 0.05, 10)},
                      [mob](auto& p, auto& c) -> AnimPtr {
                          auto m = mob(c, p);
                          if (!m) return nullptr;
                          auto f = std::make_shared<Lambda>(p.s("complex_homotopy"));
                          if (f->arity() != 2) throw std::runtime_error("ComplexHomotopy: the function takes (z, t)");
                          return std::make_shared<Homotopy>(m, [f](const Vec3& q, double t) { Vec3 o = q; f->complex_map(q.x, q.y, t, o.x, o.y); return o; });
                      }, "A complex function (z, t) -> w applied over time."));
        v.push_back(A("PhaseFlow", "Movement", {fn("function", "lambda p: np.array([-p[1], p[0], 0])"), Pm("mobject"), Pf("virtual_time", 1.0, 0, 10)},
                      [mob](auto& p, auto& c) -> AnimPtr {
                          auto m = mob(c, p);
                          if (!m) return nullptr;
                          auto f = std::make_shared<Lambda>(p.s("function"));
                          auto a = std::make_shared<PhaseFlow>(m, [f](const Vec3& q) { return f->map(q); });
                          a->virtual_time = p.f("virtual_time", 1.0);
                          a->fps = c.fps;
                          return a;
                      }, "Every point of the object flows along a vector field."));
    }

    // ---- saved state, numbers
    v.push_back(A("Restore", "Transform", with_path({Pm("mobject"), Pa("path_arc", 0.0)}), [mob](auto& p, auto& c) -> AnimPtr {
        auto m = mob(c, p);
        if (!m) return nullptr;
        if (!m->saved_state) throw std::runtime_error("Restore: the object has no saved state (add the save_state method to it)");
        auto t = std::make_shared<Transform>(m, nullptr);
        t->make_target = [](const VMobject& src) { return src.saved_state ? src.saved_state->copy() : src.copy(); };
        t->path_arc = p.f("path_arc");
        return t;
    }, "Back to the state remembered by save_state()."));
    v.push_back(A("MoveToTarget", "Transform", with_path({Pm("mobject"), Pa("path_arc", 0.0)}), [mob](auto& p, auto& c) -> AnimPtr {
        auto m = mob(c, p);
        if (!m) return nullptr;
        if (!m->target && !c.scene) return std::make_shared<Transform>(m, m->copy());  // (only its duration is asked: generate_target() is a later step)
        if (!m->target) throw std::runtime_error("MoveToTarget: the object has no target (add the generate_target method to it)");
        auto t = std::make_shared<Transform>(m, m->target);
        t->path_arc = p.f("path_arc");
        return t;
    }, "Transforms the object into its target (generate_target, then methods on the target)."));
    v.push_back(A("ChangeDecimalToValue", "Numbers", {Pm("decimal_mob"), pos(Pf("target_number", 1.0))}, [](auto& p, auto& c) -> AnimPtr {
        auto m = c.lookup(p.s("decimal_mob"));
        if (!m) return nullptr;
        if (!m->attrs.count("number")) throw std::runtime_error("ChangeDecimalToValue needs a DecimalNumber or Integer");
        double start = decimal_value(*m), end = p.f("target_number");
        return std::make_shared<ChangingDecimal>(m, [start, end](double a) { return start + (end - start) * a; });
    }, "Counts a DecimalNumber to a value."));
    v.push_back(A("ChangingDecimal", "Numbers",
                  {Pm("decimal_mob"), pos(P("number_update_func", PK::Python, "lambda a: 10 * a", "a Python lambda: alpha -> number"))},
                  [](auto& p, auto& c) -> AnimPtr {
                      auto m = c.lookup(p.s("decimal_mob"));
                      if (!m) return nullptr;
                      if (!m->attrs.count("number")) throw std::runtime_error("ChangingDecimal needs a DecimalNumber or Integer");
                      auto f = std::make_shared<Lambda>(p.s("number_update_func"));
                      return std::make_shared<ChangingDecimal>(m, [f](double a) { return f->number(a); });
                  }, "A DecimalNumber showing f(alpha)."));

    // ---- movement and indication
    v.push_back(A("Rotating", "Movement",
                  {Pm("mobject"), Pa("angle", TAU), Pv("axis", V(OUT)), Pv("about_point", nullptr), Pv("about_edge", nullptr)},
                  [mob](auto& p, auto& c) -> AnimPtr {
                      auto m = mob(c, p);
                      if (!m) return nullptr;
                      auto r = Rotating(m, p.f("angle"), p.vec("axis", OUT));
                      if (p.is_set("about_point")) { r->has_about_point = true; r->about_point = p.vec("about_point"); }
                      if (p.is_set("about_edge")) r->about_edge = p.vec("about_edge");
                      return r;
                  }, "A steady rotation (linear, 5 seconds by default)."));
    v.push_back(A("ApplyWave", "Indication",
                  {Pm("mobject"), Pv("direction", V(UP)), Pf("amplitude", 0.2, 0, 2), P("wave_func", PK::RateFunc, "smooth"),
                   Pf("time_width", 1.0, 0.05, 3), Pi("ripples", 1, 1, 10)},
                  [mob](auto& p, auto& c) -> AnimPtr {
                      auto m = mob(c, p);
                      return m ? ApplyWave(m, p.vec("direction", UP), p.f("amplitude"), rate_func_by_name(p.s("wave_func", "smooth")),
                                           p.f("time_width"), p.i("ripples")) : nullptr;
                  }));
    v.push_back(A("Blink", "Indication",
                  {Pm("mobject"), Pf("time_on", 0.5, 0.05, 3), Pf("time_off", 0.5, 0.05, 3), Pi("blinks", 1, 1, 20),
                   P("hide_at_end", PK::Bool, false)},
                  [mob](auto& p, auto& c) -> AnimPtr {
                      auto m = mob(c, p);
                      return m ? std::make_shared<Blink>(m, p.f("time_on"), p.f("time_off"), p.i("blinks"), p.b("hide_at_end")) : nullptr;
                  }));
    v.push_back(A("Flash", "Indication",
                  {Pmp("point"), Pf("line_length", 0.2, 0, 2), Pi("num_lines", 12, 1, 60), Pf("flash_radius", 0.1, 0, 4),
                   Pf("line_stroke_width", 3.0, 0, 20), P("color", PK::Color, "#FFFF00"), Pf("time_width", 1.0, 0.05, 3)},
                  [](auto& p, auto& c) -> AnimPtr {
                      Vec3 at;
                      if (!point_of(p, c, "point", at)) return nullptr;
                      auto g = Flash(at, p.f("line_length"), p.i("num_lines"), p.f("flash_radius"), p.f("line_stroke_width"),
                                     p.color("color"), p.f("time_width"), p.f("run_time", 1.0));
                      // rate_func and lag_ratio belong to the flashes of the single lines
                      for (auto& a : g->anims) {
                          if (p.raw("color").is_array()) color_rows(*a->mobject, p.colors("color"));
                          if (p.is_set("rate_func")) a->rate_func = rate_func_by_name(p.s("rate_func"));
                          if (p.is_set("lag_ratio")) a->lag_ratio = p.f("lag_ratio");
                      }
                      g->own_timing = true;
                      return g;
                  }, "Lines flashing outwards from a point or an object."));
    v.push_back(A("FocusOn", "Indication", {Pmp("focus_point"), Pf("opacity", 0.2, 0, 1), P("color", PK::Color, "#888888")},
                  [](auto& p, auto& c) -> AnimPtr {
                      Vec3 at;
                      if (!point_of(p, c, "focus_point", at)) return nullptr;
                      MobPtr focus;
                      if (p.raw("focus_point").is_string()) focus = c.lookup(p.raw("focus_point").template get<std::string>());
                      auto a = FocusOn(at, p.f("opacity"), p.color("color"), focus);
                      if (auto* t = dynamic_cast<Transform*>(a.get()); t && p.raw("color").is_array())
                          for (auto& dot : {t->mobject, t->target}) if (dot) set_fill_node(*dot, p.colors("color"), false, 0);
                      return a;
                  }, "A spotlight shrinking onto a point or an object."));
    v.push_back(A("Broadcast", "Indication",
                  {Pm("mobject"), Pv("focal_point", V(ORIGIN)), Pi("n_mobs", 5, 1, 20), Pf("initial_opacity", 1.0, 0, 1),
                   Pf("final_opacity", 0.0, 0, 1), Pf("initial_width", 0.0, 0, 14), P("remover", PK::Bool, true),
                   Pf("lag_ratio", 0.2, 0, 1)},
                  [mob](auto& p, auto& c) -> AnimPtr {
                      auto m = mob(c, p);
                      if (!m) return nullptr;
                      auto g = Broadcast(m, p.vec("focal_point", ORIGIN), p.i("n_mobs"), p.f("initial_opacity"), p.f("final_opacity"),
                                         p.f("initial_width"), p.b("remover", true), p.f("lag_ratio", 0.2));
                      if (p.is_set("run_time")) g->run_time = p.f("run_time");
                      if (p.is_set("rate_func")) g->rate_func = rate_func_by_name(p.s("rate_func"));
                      g->own_timing = true;
                      return g;
                  }, "Copies of the object spreading out from a point, like a signal."));
    v.push_back(A("ShowPassingFlashWithThinningStrokeWidth", "Indication",
                  {Pm("vmobject"), Pi("n_segments", 10, 1, 40), Pf("time_width", 0.1, 0.01, 1)},
                  [mob](auto& p, auto& c) -> AnimPtr {
                      auto m = mob(c, p, "vmobject");
                      if (!m) return nullptr;
                      auto g = ShowPassingFlashWithThinningStrokeWidth(m, p.i("n_segments"), p.f("time_width"));
                      for (auto& a : g->anims) {  // run_time, rate_func and lag_ratio go to every flash
                          if (p.is_set("run_time")) a->run_time = p.f("run_time");
                          if (p.is_set("rate_func")) a->rate_func = rate_func_by_name(p.s("rate_func"));
                          if (p.is_set("lag_ratio")) a->lag_ratio = p.f("lag_ratio");
                      }
                      if (p.is_set("run_time")) g->run_time = g->max_end = p.f("run_time");
                      g->own_timing = true;
                      return g;
                  }));

    // .animate.<method> for every mobject method
    for (auto& m : native_methods()) {
        if (m.name == "add_vertices" || m.name == "add_edges" || m.name == "remove_vertices" || m.name == "remove_edges") v.push_back(GraphEdit(m));
        else v.push_back(Animate(m));
    }
    for (auto& d : v)  // Rotate(m, angle, axis): path_arc and path_arc_axis are those of the rotation unless they are given
        if (d.name == "Rotate")
            for (auto& q : d.params) if (q.name.rfind("path_arc", 0) == 0) q.def = nullptr;
    for (auto& d : v)
        if (d.name == "Indicate")
            for (auto& q : d.params) if (q.name == "color") q.or_none = true;
    for (auto& d : v)  // Indicate(m, path_arc=PI): Transform's keywords
        if (d.name == "Indicate" || d.name == "FocusOn")
            for (auto& q : with_path({})) if (!d.param(q.name)) d.params.push_back(q);
    return v;
}

// ------------------------------------------------------------------ registry
Registry& Registry::get() {
    static Registry r;
    return r;
}

static bool api_default_compatible(const ParamDef& d, const json& v) {
    if (v.is_null()) return false;
    switch (d.kind) {
        case PK::Float: case PK::Int: return v.is_number() && !d.angle;
        case PK::Bool: return v.is_boolean();
        case PK::String: case PK::Enum: return v.is_string();
        case PK::Color: return v.is_string() && !v.get<std::string>().empty() && v.get<std::string>()[0] == '#';
        case PK::Vec3: return v.is_array() && v.size() == 3;
        case PK::FloatList: return v.is_array() && !v.empty() && v[0].is_number();
        default: return false;
    }
}

static std::vector<ParamDef> params_from_api(const ApiClass& c, bool is_animation, bool vmobject_like) {
    std::vector<ParamDef> out;
    for (auto& ap : c.params) {
        if (ap.kind == "kwargs") continue;
        ParamDef d;
        d.name = ap.name;
        d.kind = pk_from_api_kind(ap.kind);
        if (ap.variadic && d.kind == PK::Python) { d.kind = PK::StringList; d.raw = true; }  // *args -> raw expressions
        d.required = ap.required || ap.variadic;
        d.positional = ap.positional_only || ap.variadic || ap.required;
        d.variadic = ap.variadic;
        d.help = (ap.annotation.empty() ? std::string() : ap.annotation + "\n") +
                 (ap.has_default ? "Manim default: " + ap.default_repr : "required");
        if (d.required) {
            switch (d.kind) {
                case PK::String: d.def = ""; break;
                case PK::MobjectList: case PK::StringList: case PK::PointList: case PK::FloatList: d.def = json::array(); break;
                case PK::Vec3: d.def = V(ORIGIN); break;
                case PK::Float: case PK::Int: d.def = 0; break;
                case PK::Bool: d.def = false; break;
                case PK::Python: d.def = ""; break;
                default: d.def = nullptr;
            }
        } else {
            d.def = nullptr;  // null = keep Manim's default, not exported
        }
        d.suggested = ap.default_value;
        if (d.kind == PK::Float && (ap.name.find("angle") != std::string::npos)) d.angle = true;
        out.push_back(d);
    }
    if (!is_animation) {
        if (vmobject_like)
            for (auto& s : common_style_params())
                if (std::none_of(out.begin(), out.end(), [&](auto& p) { return p.name == s.name; })) out.push_back(s);
        for (auto& s : common_post_params())
            if (s.name != "rotation" || std::none_of(out.begin(), out.end(), [&](auto& p) { return p.name == "rotation"; })) out.push_back(s);
    } else {
        for (auto& s : common_anim_params())
            if (std::none_of(out.begin(), out.end(), [&](auto& p) { return p.name == s.name; })) out.push_back(s);
    }
    return out;
}

void Registry::rebuild() {
    clear_redraw_memory();
    mobjects_ = native_mobjects();
    animations_ = native_animations();
    methods_ = native_methods();
    const ManimApi& api = manim_api();
    // Take default values from the installed Manim where they are compatible.
    auto sync_defaults = [&](std::vector<ParamDef>& params, const ApiClass* c) {
        if (!c) return;
        for (auto& p : params)
            if (auto* ap = c->param(p.name))
                if (ap->has_default && api_default_compatible(p, ap->default_value) && !p.post) p.def = ap->default_value;
    };
    for (auto& m : mobjects_) {
        auto it = api.mobjects.find(m.name);
        if (it != api.mobjects.end()) { sync_defaults(m.params, &it->second); if (m.doc.empty()) m.doc = it->second.doc; }
    }
    for (auto& a : animations_) {
        auto it = api.animations.find(a.name);
        if (it != api.animations.end()) { sync_defaults(a.params, &it->second); if (a.doc.empty()) a.doc = it->second.doc; }
    }
    // Every other Manim class becomes a Python-backed entry.
    std::set<std::string> have;
    for (auto& m : mobjects_) have.insert(m.name);
    for (auto& [name, c] : api.mobjects) {
        if (have.count(name) || name.empty() || name[0] == '_') continue;
        MobjectDef d;
        d.name = name; d.category = c.category(); d.doc = c.doc; d.native = false;
        bool vm = std::find(c.bases.begin(), c.bases.end(), "VMobject") != c.bases.end() || name == "VMobject";
        d.params = params_from_api(c, false, vm);
        mobjects_.push_back(std::move(d));
    }
    have.clear();
    for (auto& a : animations_) have.insert(a.name);
    for (auto& [name, c] : api.animations) {
        if (have.count(name) || name.empty() || name[0] == '_') continue;
        AnimationDef d;
        d.name = name; d.category = c.category(); d.doc = c.doc; d.native = false;
        d.params = params_from_api(c, true, false);
        animations_.push_back(std::move(d));
    }
}

const MethodDef* Registry::method(const std::string& n) const {
    for (auto& m : methods_) if (m.name == n) return &m;
    return nullptr;
}
const MobjectDef* Registry::mobject(const std::string& n) const {
    for (auto& m : mobjects_) if (m.name == n) return &m;
    return nullptr;
}
const AnimationDef* Registry::animation(const std::string& n) const {
    for (auto& a : animations_) if (a.name == n) return &a;
    return nullptr;
}
std::vector<std::string> Registry::mobject_categories() const {
    std::vector<std::string> c;
    for (auto& m : mobjects_) if (std::find(c.begin(), c.end(), m.category) == c.end()) c.push_back(m.category);
    return c;
}
std::vector<std::string> Registry::animation_categories() const {
    std::vector<std::string> c;
    for (auto& a : animations_) if (std::find(c.begin(), c.end(), a.category) == c.end()) c.push_back(a.category);
    return c;
}
json Registry::default_params(const std::vector<ParamDef>& defs) const {
    json j = json::object();
    for (auto& d : defs) j[d.name] = d.def;
    return j;
}

}  // namespace mc
