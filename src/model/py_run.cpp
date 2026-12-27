#include "py_run.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <future>
#include <iterator>
#include <limits>
#include <map>
#include <optional>
#include <mutex>
#include <set>
#include <sstream>
#include <thread>

#include "core/color_expr.h"
#include "core/expr.h"
#include "core/rate_functions.h"
#include "core/tex.h"
#include "manim_api.h"
#include "project.h"
#include "py_changes.h"
#include "py_random.h"
#include "py_value.h"

namespace mc::py {
namespace fs = std::filesystem;

struct Env : Obj {
    std::shared_ptr<Env> up;
    bool global = false, comp = false, cls = false;
    const Node* def = nullptr;  // of the function that runs in it
    std::vector<std::pair<int, V>> vars;
    std::unordered_map<int, V> g;                    // of the module
    std::vector<std::pair<int, char>> declared;      // global / nonlocal
    V* own(int id) {
        if (global) { auto it = g.find(id); return it == g.end() ? nullptr : &it->second; }
        for (auto& [n, v] : vars) if (n == id) return &v;
        return nullptr;
    }
    void put(int id, V v) {
        if (V* x = own(id)) { *x = std::move(v); return; }
        if (global) g[id] = std::move(v); else vars.emplace_back(id, std::move(v));
    }
};
using EnvP = std::shared_ptr<Env>;
using ClassP = std::shared_ptr<ClassObj>;

// ------------------------------------------------------------------------------------------------ small things
void raise(const std::string& type, const std::string& text) { throw PyError{type, text, V()}; }
V none() { return V(); }
V boolean(bool b) { V v; v.t = T::Bool; v.i = b; return v; }
V integer(long long i, bool np) { V v; v.t = T::Int; v.i = i; v.np = np; return v; }
V real(double f, bool np) { V v; v.t = T::Float; v.f = f; v.np = np; return v; }
V str(std::string s) { auto o = std::make_shared<StrObj>(); o->s = std::move(s); return object(T::Str, o); }
V list(std::vector<V> v, T t) { auto o = std::make_shared<ListObj>(); o->v = std::move(v); return object(t, o); }
V native(const std::string& name, std::function<V(Args&)> f, bool type) {
    auto o = std::make_shared<NativeObj>();
    o->name = name;
    o->f = std::move(f);
    o->type = type;
    return object(T::Native, o);
}
const std::string& text(const V& v) {
    if (v.t == T::Sym) if (const V* w = engine_value(v); w && w->t == T::Str) return w->as<StrObj>().s;  // m.get_color()
    if (v.t != T::Str) raise("TypeError", "expected str, not " + type_name(v));
    return v.as<StrObj>().s;
}
static V unset() { V v; v.t = T::Unset; return v; }
static V named(const std::string& t, const V& fn = V()) { auto o = std::make_shared<NamedObj>(); o->text = t; o->fn = fn; return object(T::Named, o); }
// the functions of utils/rate_functions.py in the order they are defined in: rate_functions.__dict__ (those that take one number)
static const std::vector<std::string>& rate_function_names() {
    static const std::vector<std::string> names{
        "sigmoid", "linear", "smooth", "smoothstep", "smootherstep", "smoothererstep", "rush_into", "rush_from",
        "slow_into", "double_smooth", "there_and_back", "there_and_back_with_pause", "running_start", "wiggle",
        "lingering", "exponential_decay", "ease_in_sine", "ease_out_sine", "ease_in_out_sine", "ease_in_quad",
        "ease_out_quad", "ease_in_out_quad", "ease_in_cubic", "ease_out_cubic", "ease_in_out_cubic", "ease_in_quart",
        "ease_out_quart", "ease_in_out_quart", "ease_in_quint", "ease_out_quint", "ease_in_out_quint",
        "ease_in_expo", "ease_out_expo", "ease_in_out_expo", "ease_in_circ", "ease_out_circ", "ease_in_out_circ",
        "ease_in_back", "ease_out_back", "ease_in_out_back", "ease_in_elastic", "ease_out_elastic",
        "ease_in_out_elastic", "ease_in_bounce", "ease_out_bounce", "ease_in_out_bounce"};
    return names;
}
static std::string json_text(const std::string& s) { return nlohmann::json(s).dump(-1, ' ', false, nlohmann::json::error_handler_t::replace); }
static V color(const std::string& hex, const std::string& text = "") {
    auto o = std::make_shared<StrObj>();
    o->s = hex;
    o->text = text.empty() ? json_text(hex) : text;
    o->color = true;
    return object(T::Str, o);
}

bool IterObj::next(V& out) {
    if (at < v.size()) { out = v[at++]; return true; }
    return more && more(out);
}
long long RangeObj::size() const {
    if (step > 0) return to > from ? (to - from + step - 1) / step : 0;
    return from > to ? (from - to - step - 1) / -step : 0;
}
const V* ClassObj::find(const std::string& n, const ClassObj* after) const {
    bool on = !after;
    for (auto& c : mro) {
        if (on) { auto it = c->dict.find(n); if (it != c->dict.end()) return &it->second; }
        if (c.get() == after) on = true;
    }
    return nullptr;
}
bool ClassObj::is(const ClassObj* c) const { for (auto& m : mro) if (m.get() == c) return true; return false; }

static size_t hash_of(const V& v) {
    switch (v.t) {
        case T::None: return 7;
        case T::Bool: case T::Int: return std::hash<double>()((double)v.i);
        case T::Float: return std::hash<double>()(v.f);
        case T::Str: return std::hash<std::string>()(v.as<StrObj>().s);
        case T::Tuple: { size_t h = 17; for (auto& x : v.as<ListObj>().v) h = h * 31 + hash_of(x); return h; }
        case T::Set: if (v.as<DictObj>().frozen) { size_t h = 19; for (auto& [k, w] : v.as<DictObj>().items) h += hash_of(k) * 31; return h; } [[fallthrough]];
        case T::List: case T::Dict: case T::Arr: raise("TypeError", "unhashable type: '" + type_name(v) + "'");
        default: return std::hash<const void*>()(v.o.get());
    }
}
V* DictObj::find(const V& k) {
    auto [b, e] = index.equal_range(hash_of(k));
    for (; b != e; ++b) if (same(items[b->second].first, k)) return &items[b->second].second;
    return nullptr;
}
void DictObj::set(const V& k, V v) {
    if (V* x = find(k)) { *x = std::move(v); return; }
    index.emplace(hash_of(k), items.size());
    items.emplace_back(k, std::move(v));
}
bool DictObj::erase(const V& k) {
    size_t n = items.size();
    for (size_t j = 0; j < n; ++j) if (same(items[j].first, k)) {
        items.erase(items.begin() + (long long)j);
        index.clear();
        for (size_t q = 0; q < items.size(); ++q) index.emplace(hash_of(items[q].first), q);
        return true;
    }
    return false;
}
static V dict() { return object(T::Dict, std::make_shared<DictObj>()); }
static V set_from(const std::vector<V>& items) { auto d = std::make_shared<DictObj>(); for (auto& x : items) d->set(x, none()); return object(T::Set, d); }

static const V& attribute_only(const V& module, const std::string& n) { return module.as<ModuleObj>().attrs.at(n); }
static V attribute_of(const V& module, const std::string& n, Args& x) { return attribute_only(module, n).as<NativeObj>().f(x); }

static std::vector<std::string> letters(const std::string& s) {  // a str as its characters
    std::vector<std::string> out;
    for (size_t p = 0; p < s.size();) {
        unsigned char c = (unsigned char)s[p];
        size_t n = c < 0x80 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4;
        out.push_back(s.substr(p, n));
        p += n;
    }
    return out;
}
static size_t letter_count(const std::string& s) { size_t n = 0; for (char c : s) n += ((unsigned char)c & 0xC0) != 0x80; return n; }

// ------------------------------------------------------------------------------------------------ the runner
namespace {

const std::set<std::string> kValueMethods{"c2p", "coords_to_point", "p2c", "point_to_coords", "n2p", "number_to_point", "p2n", "point_to_number", "i2gp",
    "input_to_graph_point", "i2gc", "input_to_graph_coords", "point_from_proportion", "proportion_from_point", "angle_of_tangent", "slope_of_tangent",
    "underlying_function", "polar_to_point", "pr2pt", "point_to_polar", "pt2pr", "get_value", "family_members_with_points", "get_family", "has_points", "is_off_screen",
    "has_tip", "has_start_tip", "point_at_angle", "stop_angle"};
const char* kMakerWords[] = {"label", "line", "area", "rect", "brace", "graph", "tex", "text", "cell", "row", "column", "entr", "tick_marks", "mobject", "group",
    "tip", "part", "secant", "grid", "dot", "arrow", "vector", "plane", "axes", "axis", "bracket"};
const std::set<std::string> kMakers{"copy", "plot", "plot_line_graph", "plot_parametric_curve", "plot_implicit_curve", "plot_derivative_graph",
    "plot_antiderivative_graph", "plot_polar_graph", "plot_surface", "plot_vector_field", "generate_target", "get_subcurve", "coordinate_label"};
const std::set<std::string> kNumberAttrs{"width", "height", "depth", "length", "font_size", "radius", "stroke_width", "fill_opacity", "stroke_opacity", "unit_size",
    "t_min", "t_max", "x_min", "x_max", "y_min", "y_max"};
// attributes the constructors store (arc.py, polygram.py, line.py): the keyword when it was given, else read by the engine
const std::set<std::string> kStoredAttrs{"x_length", "y_length", "z_length", "start_angle", "angle", "arc_center", "inner_radius", "outer_radius", "corner_radius", "buff", "num_components",
    "side_length"};
const std::set<std::string> kMobAttrs{"color", "fill_color", "stroke_color", "z_index", "points", "name", "dim", "background_stroke_color",
    "background_stroke_width", "background_stroke_opacity", "sheen_factor", "sheen_direction", "joint_type", "cap_style"};
const std::set<std::string> kPointWords{"center", "start", "end", "top", "bottom", "left", "right", "corner", "edge_center", "critical_point", "boundary_point",
    "center_of_mass", "midpoint", "vertices", "anchors", "points", "all_points", "start_and_end", "x", "y", "z", "coord", "width", "height", "depth", "angle", "length",
    "unit_vector", "vector", "value", "arc_center", "radius", "color", "fill_color", "stroke_color", "fill_opacity", "stroke_opacity", "stroke_width", "num_curves",
    "projection", "origin", "zenith_angle", "nth_curve_points", "last_point", "first_point", "vertex_groups"};
const std::set<std::string> kRemovers{"FadeOut", "Uncreate", "Unwrite", "RemoveTextLetterByLetter", "UntypeWithCursor", "ShowPassingFlash",
    "ShowPassingFlashWithThinningStrokeWidth", "Broadcast"};
const std::set<std::string> kReplacers{"ReplacementTransform", "FadeTransform", "FadeTransformPieces", "TransformMatchingShapes", "TransformMatchingTex"};

bool is_maker(const std::string& n) {
    if (kMakers.count(n)) return true;
    if (n.rfind("get_", 0) != 0 || kPointWords.count(n.substr(4))) return false;
    for (auto w : kMakerWords) if (n.find(w) != std::string::npos) return true;
    return false;
}

thread_local bool t_all_digits = false;  // while the calls of an updater are worked out: one adds to the other
std::string num(double x) {
    if (x != x) return "np.nan";
    if (std::isinf(x)) return x > 0 ? "np.inf" : "-np.inf";
    if (t_all_digits || (x == std::floor(x) && std::fabs(x) < 1e15)) return float_repr(x);
    char b[40];
    // Ten digits, as "%.10g" writes them, without it (tables have a million numbers): the digits as a whole number. Where
    // rounding hangs on the last bit, and for very small and large numbers, the slow way decides.
    double m = std::fabs(x);
    if (m >= 1e-4 && m < 1e9) {
        static const double tens[] = {1, 1e1, 1e2, 1e3, 1e4, 1e5, 1e6, 1e7, 1e8, 1e9, 1e10, 1e11, 1e12, 1e13};
        int e = 0;  // the digits before the point; negative: zeros after it
        if (m >= 1) while (m >= tens[e]) ++e; else while (m * tens[-e + 1] < 1 && e > -3) --e;
        double y = m * tens[10 - e], whole = std::floor(y), rest = y - whole;
        if (std::fabs(rest - 0.5) > 1e-4 && y >= 1e9 && y < 9999999999.0) {
            unsigned long long d = (unsigned long long)whole + (rest > 0.5);
            int after = 10 - e;
            while (after > 0 && d % 10 == 0) { d /= 10; --after; }
            if (after > 0) {
                char* p = b + sizeof b;
                for (int k = 0; k < after; ++k) { *--p = (char)('0' + d % 10); d /= 10; }
                *--p = '.';
                do { *--p = (char)('0' + d % 10); d /= 10; } while (d);
                if (x < 0) *--p = '-';
                return std::string(p, (size_t)(b + sizeof b - p));
            }
        }
    }
    std::snprintf(b, sizeof b, "%.10g", x);
    if (std::strchr(b, '.') && !std::strchr(b, 'e')) return b;
    return float_repr(std::strtod(b, nullptr));
}

// A run time: all its digits, the number of frames hangs on the last one.
std::string time_num(double x) {
    std::string t = num(x);
    if (!std::isfinite(x) || std::strtod(t.c_str(), nullptr) == x) return t;
    char b[40];
    for (int digits = 11; digits <= 17; ++digits) { std::snprintf(b, sizeof b, "%.*g", digits, x); if (std::strtod(b, nullptr) == x) break; }
    return b;
}

// `name` where it is a whole name (not a part of another one, not an attribute) becomes `to`.
std::string replace_name(const std::string& s, const std::string& name, const std::string& to) {
    auto word = [](char c) { return std::isalnum((unsigned char)c) || c == '_' || (unsigned char)c >= 128; };
    std::string out;
    size_t done = 0, at = s.find(name);
    while (at != std::string::npos) {
        bool whole = (at == 0 || (!word(s[at - 1]) && s[at - 1] != '.')) && (at + name.size() >= s.size() || !word(s[at + name.size()]));
        if (whole) { out.append(s, done, at - done); out += to; done = at + name.size(); at = s.find(name, done); }
        else at = s.find(name, at + 1);
    }
    return out + s.substr(done);
}
std::string joined(const std::vector<std::string>& v, const std::string& by = ", ") {
    std::string s;
    for (size_t k = 0; k < v.size(); ++k) s += (k ? by : "") + v[k];
    return s;
}

enum class Flow { Next, Break, Continue, Return };

struct Runner;
extern thread_local Runner* R;  // the one that runs on this thread

struct Runner {
    ChangeLog changes;                         // every statement of `lines`
    std::vector<std::weak_ptr<SymObj>> read_values;  // the values of the engine that are still expressions
    bool later = false;                        // the text is of a function that runs in an animation: a value from outside it is fixed
    std::string source, path;
    std::function<void(int)> tell;
    int furthest = 0, at_line = 0;
    const char* stack_start = nullptr;
    long long steps = 0;
    EnvP globals = std::make_shared<Env>();
    std::map<std::string, V> manim, builtins;
    std::unordered_map<int, V> builtin_ids;
    std::map<std::string, ClassP> mob_classes, anim_classes, scene_classes, errors;
    std::vector<std::weak_ptr<Env>> envs;
    ClassP plain;  // object
    V returned;
    std::vector<PyError> handling;  // for a bare `raise`

    // what is written down
    std::vector<std::string> lines, config_lines, notes;
    bool in_scene = false;  // setup() / construct() of the scene is running
    std::map<std::string, int> counts;
    int inside = 0;  // > 0: in an expression that is being built (always_redraw): nothing is written as a statement
    std::vector<std::string>* recording = nullptr;
    std::shared_ptr<Obj> param;  // the mobject an updater that is being read was called with
    int copies = 0;              // its copies that were not given back with become() yet
    bool symbolic = false;
    std::vector<V> read, trackers;
    struct Numeric { V mob, f; size_t line; bool unsure; };  // unsure: read as computing because the runner lacks something
    std::vector<Numeric> numeric;
    // An updater that keeps something between its calls, takes dt or reads what only the engine knows: it is called at every frame
    // while the engine goes through the scene, and what it did is kept call by call (LiveTables::calls)
    struct Framed { std::string id; V mob, f; bool dt = false, scene = false; size_t line = 0; bool off = false; };
    std::vector<Framed> framed;
    BuildCtx* now = nullptr;       // the scene of the frame an updater is called at
    VMobject* now_mob = nullptr;   // its mobject
    std::string now_name;
    size_t applied = 0;            // how many of the recorded calls the engine has done
    std::exception_ptr broke;
    std::map<const Obj*, std::pair<std::string, V>> kept_functions;               // updaters written as they are: the name in the text
    std::map<std::pair<const void*, std::string>, std::string> state_;  // what they change: its name in the text
    struct State { std::function<V()> value; std::string name, last; };
    std::vector<State> states;                                          // and what the script last set it to
    std::vector<std::pair<std::string, BakedTable>> baked;
    std::map<std::string, double> asked;
    std::set<std::string> refused;
    std::map<std::string, std::vector<std::pair<std::string, bool>>> asked_family;
    std::map<std::string, std::string> asked_tex;
    std::string scene_name = "Flattened", scene_base = "Scene";
    std::map<std::string, V> config;
    std::shared_ptr<PyRandom> random = python_random();
    std::shared_ptr<NumpyRandom> np_random = numpy_random();
    // manim.utils: the functions that compute are Python text (data/manim_utils.py), read when one of them is called
    EnvP utils_env;
    std::map<std::string, V> utils_only;  // the ones `from manim import *` does not bring
    const V* of_manim(const std::string& n) const {
        auto a = manim.find(n), b = utils_only.find(n);
        return a != manim.end() ? &a->second : b != utils_only.end() ? &b->second : nullptr;
    }
    V utils_function(const std::string& name);


    // Tables made side by side (bake_together): several runners run the script, each makes some of the tables
    using TrackerValues = std::map<std::string, std::set<double>>;  // the values every ValueTracker has at a frame
    bool one_by_one = false, again = false;  // again: the tables depend on their order, all is to be done one by one
    double engine_time = 0;                  // of the run, spent in ask()

    explicit Runner(const std::string& script, const std::string& file) : path(file) {
        for (char c : script) if (c != '\r') source += c;
        globals->global = true;
        print_as_usual();
        make_builtins();
        make_manim();
        changes.known = [this](const std::string& n) { return names.count(n) > 0; };
    }
    std::set<std::string> names;  // of the objects written so far
    ~Runner() {  // (functions and the places they were made in hold each other)
        for (auto& w : envs) if (auto e = w.lock()) { e->vars.clear(); e->up.reset(); }
        globals->g.clear();
        if (utils_env) utils_env->g.clear();
        if (vector_scenes) vector_scenes->g.clear();
    }
    void note(const std::string& s) { if (std::find(notes.begin(), notes.end(), s) == notes.end()) notes.push_back(s); }
    void step(const Node& n) {
        if (++steps > 40000000) throw Unsupported("a very long computation");
        if (n.line > 0) at_line = n.line;
        if (n.line > furthest) { furthest = n.line; if (tell) tell(furthest); }
    }
    EnvP make_env(const EnvP& up) { auto e = std::make_shared<Env>(); e->up = up; envs.push_back(e); if (envs.size() > 100000) { envs.erase(std::remove_if(envs.begin(), envs.end(), [](auto& w) { return w.expired(); }), envs.end()); } return e; }

    // ============================================================================================ expressions
    V* look(const EnvP& e, int id) {
        for (Env* x = e.get(); x; x = x->up.get()) if (V* v = x->own(id)) return v;
        auto it = builtin_ids.find(id);
        return it == builtin_ids.end() ? nullptr : &it->second;
    }
    void store(const EnvP& env, int id, V v) {
        Env* e = env.get();
        while (e->comp && e->up) e = e->up.get();  // (a walrus in a comprehension)
        for (auto& [n, how] : e->declared) if (n == id) {
            if (how == 'g') { globals->put(id, std::move(v)); return; }
            for (Env* x = e->up.get(); x && !x->global; x = x->up.get()) if (V* o = x->own(id)) { *o = std::move(v); return; }
        }
        e->put(id, std::move(v));
    }

    V eval(const NodeP& p, const EnvP& e) {
        const Node& n = *p;
        switch (n.k) {
            case K::Num: if (n.s == "j") throw Unsupported("complex numbers"); return n.is_int ? integer(n.i) : real(n.num);
            case K::Yield: throw Unsupported("a yield here");
            case K::Str: return str(n.s);
            case K::FStr: return str(fstring(n, e));
            case K::Name:
                if (V* v = look(e, n.id)) return *v;
                if (const V* v = from_manim(n.s)) return *v;
                raise("NameError", "name '" + n.s + "' is not defined");
            case K::Const:
                if (n.s == "None") return none();
                if (n.s == "...") { V v; v.t = T::Ellipsis; return v; }
                return boolean(n.s == "True");
            case K::Tuple: return list(several(n.a, e), T::Tuple);
            case K::List: return list(several(n.a, e));
            case K::Set: return set_from(several(n.a, e));
            case K::Dict: return eval_dict(n, e);
            case K::Bin: { V a = eval(n.a[0], e), b = eval(n.a[1], e); return binary(n.op, a, b); }
            case K::Un: {
                V a = eval(n.a[0], e);
                return n.op == Op::Not ? boolean(!truth(a)) : unary(n.op, a);
            }
            case K::Bool: {
                V v;
                for (auto& x : n.a) { v = eval(x, e); if (truth(v) == (n.op == Op::Or)) return v; }
                return v;
            }
            case K::Compare: return eval_compare(n, e);
            case K::IfExp: return eval(truth(eval(n.a[0], e)) ? n.a[1] : n.a[2], e);
            case K::Lambda: return function(p, e, "<lambda>");
            case K::Call: return eval_call(n, e);
            case K::Attr: return attribute(eval(n.a[0], e), n.s);
            case K::Index: { V a = eval(n.a[0], e); return item(a, eval(n.a[1], e)); }
            case K::Slice: {
                auto s = std::make_shared<SliceObj>();
                if (n.a[0]) s->from = eval(n.a[0], e);
                if (n.a[1]) s->to = eval(n.a[1], e);
                if (n.a[2]) s->step = eval(n.a[2], e);
                return object(T::Slice, s);
            }
            case K::ListComp: case K::SetComp: case K::GenExp: case K::DictComp: return comprehension(n, e);
            case K::Walrus: { V v = eval(n.a[1], e); store(e, n.a[0]->id, v); return v; }
            default: throw Unsupported("line " + std::to_string(n.line) + ": this expression");
        }
    }
    std::vector<V> several(const std::vector<NodeP>& v, const EnvP& e) {
        std::vector<V> out;
        out.reserve(v.size());
        for (auto& x : v) {
            if (x->k == K::Star) { auto s = items_of(eval(x->a[0], e)); out.insert(out.end(), s.begin(), s.end()); }
            else out.push_back(eval(x, e));
        }
        return out;
    }
    V eval_dict(const Node& n, const EnvP& e) {
        V d = dict();
        for (size_t k = 0; k < n.a.size(); ++k) {
            if (n.a[k]) { V key = eval(n.a[k], e); d.as<DictObj>().set(key, eval(n.b[k], e)); continue; }
            V o = eval(n.b[k], e);
            if (o.t != T::Dict) raise("TypeError", "'" + type_name(o) + "' object is not a mapping");
            for (auto& [a, b] : o.as<DictObj>().items) d.as<DictObj>().set(a, b);
        }
        return d;
    }
    V eval_compare(const Node& n, const EnvP& e) {
        V a = eval(n.a[0], e), r;
        for (size_t k = 0; k < n.ops.size(); ++k) {
            V b = eval(n.a[k + 1], e);
            r = compare(n.ops[k], a, b);
            if (k + 1 < n.ops.size() && !truth(r)) return r;
            a = b;
        }
        return r;
    }
    V comprehension(const Node& n, const EnvP& up) {
        auto e = make_env(up);
        e->comp = true;
        std::vector<V> out;
        V d = n.k == K::DictComp ? dict() : V();
        std::function<void(size_t)> level = [&](size_t k) {
            if (k == n.c.size()) {
                step(n);
                if (n.k == K::DictComp) { V key = eval(n.a[0], e); d.as<DictObj>().set(key, eval(n.a[1], e)); }
                else out.push_back(eval(n.a[0], e));
                return;
            }
            const Node& f = *n.c[k];
            auto it = iterator(eval(f.a[1], e));
            V x;
            while (it->next(x)) {
                if (f.a[0]->k == K::Name) e->put(f.a[0]->id, x); else assign_in(f.a[0], x, e);
                bool yes = true;
                for (auto& c : f.b) if (!truth(eval(c, e))) { yes = false; break; }
                if (yes) level(k + 1);
            }
        };
        // (a lambda made in it sees the last value of the variable, as in Python: one place for all rounds)
        level(0);
        if (n.k == K::DictComp) return d;
        if (n.k == K::SetComp) return set_from(out);
        if (n.k == K::GenExp) return iter_of(std::move(out));
        return list(std::move(out));
    }
    void assign_in(const NodeP& target, const V& v, const EnvP& e) {  // into this very place (the targets of a comprehension)
        if (target->k == K::Name) { e->put(target->id, v); return; }
        if (target->k != K::Tuple && target->k != K::List) throw Unsupported("this target of a comprehension");
        spread(target->a, v, [&](const NodeP& t, const V& x) { assign_in(t, x, e); });
    }
    template <class F> void spread(const std::vector<NodeP>& to, const V& v, F f) {
        auto items = items_of(v);
        size_t star = to.size();
        for (size_t k = 0; k < to.size(); ++k) if (to[k]->k == K::Star) star = k;
        if (star == to.size()) {
            if (items.size() < to.size()) raise("ValueError", "not enough values to unpack (expected " + std::to_string(to.size()) + ", got " + std::to_string(items.size()) + ")");
            if (items.size() > to.size()) raise("ValueError", "too many values to unpack (expected " + std::to_string(to.size()) + ")");
            for (size_t k = 0; k < to.size(); ++k) f(to[k], items[k]);
            return;
        }
        size_t after = to.size() - star - 1;
        if (items.size() < star + after) raise("ValueError", "not enough values to unpack");
        for (size_t k = 0; k < star; ++k) f(to[k], items[k]);
        f(to[star]->a[0], list(std::vector<V>(items.begin() + (long long)star, items.end() - (long long)after)));
        for (size_t k = 0; k < after; ++k) f(to[star + 1 + k], items[items.size() - after + k]);
    }
    std::string fstring(const Node& n, const EnvP& e) {
        std::string s;
        for (auto& x : n.a) {
            if (x->k == K::Str) { s += x->s; continue; }
            V v = eval(x->a[0], e);
            if (x->s == "r" || x->s == "a") v = str(str_of(v, true));
            else if (x->s == "s") v = str(str_of(v));
            s += format(v, x->b.empty() ? "" : fstring(*x->b[0], e));
        }
        return s;
    }
    V function(const NodeP& def, const EnvP& e, const std::string& name) {
        auto f = std::make_shared<FuncObj>();
        f->def = def;
        f->name = name;
        f->env = e;
        while (f->env->cls && f->env->up) f->env = f->env->up;  // (a class is no place its functions look into)
        for (auto& p : def->params) f->fallbacks.push_back(p.fallback ? eval(p.fallback, e) : unset());
        f->self = unset();
        return object(T::Func, f);
    }
    V eval_call(const Node& n, const EnvP& e) {
        const Node& fn = *n.a[0];
        if (fn.k == K::Name && fn.s == "super" && n.b.empty()) {  // super() finds its class and object itself
            static const int cls = name_id("__class__"), self = name_id("__self__");
            V *c = look(e, cls), *s = look(e, self);
            if (!c || !s) raise("RuntimeError", "super(): no arguments");
            auto o = std::make_shared<SuperObj>();
            o->after = &c->as<ClassObj>();
            o->self = *s;
            return object(T::Super, o);
        }
        V f = eval(n.a[0], e);
        Args x;
        x.a = several(n.b, e);
        for (auto& k : n.c) {
            V v = eval(k->a[0], e);
            if (!k->s.empty()) { x.k.emplace_back(k->s, v); continue; }
            if (v.t != T::Dict) raise("TypeError", "argument after ** must be a mapping, not " + type_name(v));
            for (auto& [a, b] : v.as<DictObj>().items) {
                for (auto& [have, _] : x.k) if (have == text(a)) raise("TypeError", "got multiple values for keyword argument '" + have + "'");
                x.k.emplace_back(text(a), b);
            }
        }
        if (n.line > furthest) step(n);
        return invoke(f, std::move(x));
    }

    // ============================================================================================ calls
    V invoke(const V& f, Args x) {
        switch (f.t) {
            case T::Func: return symbolic && computes_one(x) ? symbolic_call(f, x) : run_function(f, x);
            case T::Native: return f.as<NativeObj>().f(x);
            case T::Class: return instance(f, x);
            case T::Module: {  // LineJointType(1), CapStyleType(CapStyleType.ROUND)
                const std::vector<std::string>* names = enum_names(f.as<ModuleObj>().name);
                if (!names) throw Unsupported(f.as<ModuleObj>().name);
                if (x.a.size() == 1 && x.a[0].t == T::Named) return x.a[0];
                const double at = x.a.size() == 1 ? to_real(x.a[0]) : -1;
                if (at < 0 || at >= (double)names->size() || at != std::floor(at)) raise("ValueError", "no member of " + f.as<ModuleObj>().name);
                return module_attribute(f, (*names)[(size_t)at]);
            }
            case T::Mob: {
                auto& m = f.as<MobObj>();
                if (const V* c = m.cls ? m.cls->find("__call__") : nullptr) return invoke(bind(*c, f, m.cls.get()), std::move(x));
                if (!m.has_part) raise("TypeError", "'" + type_name(f) + "' object is not callable");
                return mob_call(m.owner, m.part, x);
            }
            case T::Builder: { auto& b = f.as<BuilderObj>(); b.options = args_text(x); b.kwargs = args_text(x); b.given = x.k; f.as<BuilderObj>().text += "(" + b.options + ")"; return f; }
            case T::Named: {  // smooth(0.3) is a number; squish_rate_func(smooth, 0, 0.5) another function
                V made;
                bool live = false;
                for (auto& v : x.a) live = live || v.t == T::Sym || v.t == T::Mob;
                for (auto& [k, v] : x.k) live = live || v.t == T::Sym;
                if (const V& fn = f.as<NamedObj>().fn; fn.t != T::None && !live) {
                    made = invoke(fn, x);
                    if (made.t != T::Func && made.t != T::Native && made.t != T::Named) return made;
                }
                std::vector<double> d;
                for (auto& a : x.a) if (a.number()) d.push_back(a.real());
                double r = 0;
                std::string called = f.as<NamedObj>().text;
                if (called.rfind("rate_functions.", 0) == 0) called.erase(0, 15);
                if (made.t == T::None && x.k.empty() && d.size() == x.a.size() && rate_function_call(called, d, r)) return real(r);
                return named(f.as<NamedObj>().text + "(" + args_text(x) + ")", made);
            }
            case T::Inst: {
                auto& i = f.as<InstObj>();
                if (const V* c = i.cls->find("__call__")) return invoke(bind(*c, f, i.cls.get()), std::move(x));
                raise("TypeError", "'" + type_name(f) + "' object is not callable");
            }
            case T::Sym: raise("NeedsEngine", f.as<SymObj>().text);
            default: raise("TypeError", "'" + type_name(f) + "' object is not callable");
        }
    }
    V run_function(const V& fv, Args& x) {
        FuncObj& f = fv.as<FuncObj>();
        const Node& d = *f.def;
        auto keep = fv.o;
        auto e = make_env(f.env);
        e->def = f.def.get();
        if (f.self.t != T::Unset) x.a.insert(x.a.begin(), f.self);
        if (f.owner) {
            static const int cls = name_id("__class__"), self = name_id("__self__");
            e->put(cls, object(T::Class, f.owner->shared_from_this()));
            if (!x.a.empty()) e->put(self, x.a[0]);
        }
        size_t at = 0;
        std::vector<char> used(x.k.size(), 0);
        bool star = false, rest = false;
        for (size_t k = 0; k < d.params.size(); ++k) {
            auto& p = d.params[k];
            if (p.kind == Param::Star) { e->put(p.id, list(std::vector<V>(x.a.begin() + (long long)std::min(at, x.a.size()), x.a.end()), T::Tuple)); star = true; continue; }
            if (p.kind == Param::DoubleStar) { rest = true; continue; }
            int by = -1;
            for (size_t j = 0; j < x.k.size(); ++j) if (x.k[j].first == p.name) by = (int)j;
            if (p.kind == Param::Plain && at < x.a.size()) {
                if (by >= 0) raise("TypeError", f.name + "() got multiple values for argument '" + p.name + "'");
                e->put(p.id, x.a[at++]);
            } else if (by >= 0) { e->put(p.id, x.k[(size_t)by].second); used[(size_t)by] = 1; }
            else if (f.fallbacks[k].t != T::Unset) e->put(p.id, f.fallbacks[k]);
            else raise("TypeError", f.name + "() missing 1 required argument: '" + p.name + "'");
        }
        if (!star && at < x.a.size()) raise("TypeError", f.name + "() takes " + std::to_string(at) + " positional arguments but " + std::to_string(x.a.size()) + " were given");
        V more = rest ? dict() : V();
        for (size_t j = 0; j < x.k.size(); ++j) if (!used[j]) {
            if (!rest) raise("TypeError", f.name + "() got an unexpected keyword argument '" + x.k[j].first + "'");
            more.as<DictObj>().set(str(x.k[j].first), x.k[j].second);
        }
        if (rest) e->put(d.params.back().id, more);
        // A Python call takes several C++ calls, and a thread's stack is small (512 KB on macOS): a script that goes very
        // deep is Python's
        char here = 0;
        if (std::llabs((long long)(&here - stack_start)) > 300 * 1024) throw Unsupported("functions that call each other very deeply");
        if (d.k == K::Lambda) return eval(d.a[0], e);
        if (d.yields) return generator(f.def, e);
        returned = none();
        if (run(d.b, e) == Flow::Return) { V r = std::move(returned); returned = none(); return r; }
        return none();
    }
    // ---- a function with yield: its statements run up to the next yield whenever a value is asked for. The blocks it is in are kept
    // here, so that it can go on in the middle of a loop.
    struct Block { const Node* n; const std::vector<NodeP>* body; size_t at; std::shared_ptr<IterObj> it; bool from; };
    struct Generator { NodeP def; EnvP env; std::vector<Block> in; const Node* waits = nullptr; };
    V generator(const NodeP& def, const EnvP& e) {
        auto g = std::make_shared<Generator>();
        g->def = def;
        g->env = e;
        g->in.push_back({nullptr, &def->b, 0, nullptr, false});
        auto i = std::make_shared<IterObj>();
        i->more = [this, g](V& out) { return resume(*g, out); };
        return object(T::Iter, i);
    }
    bool resume(Generator& g, V& out) {
        const EnvP e = g.env;
        if (g.waits) { for (auto& t : g.waits->a) assign(t, none(), e); g.waits = nullptr; }  // x = yield y
        while (!g.in.empty()) {
            const size_t top = g.in.size() - 1;
            if (g.in[top].from) { auto it = g.in[top].it; if (it->next(out)) return true; g.in.pop_back(); continue; }  // yield from
            if (g.in[top].at >= g.in[top].body->size()) {  // the end of a block: a loop goes round
                const Node* n = g.in[top].n;
                bool more = false;
                if (n && n->k == K::While) more = truth(eval(n->a[0], e));
                else if (n && n->k == K::For) { auto it = g.in[top].it; V x; if ((more = it->next(x))) assign(n->a[0], x, e); }
                if (more) { step(*n); g.in[top].at = 0; } else if (n) g.in[top] = {nullptr, &n->c, 0, nullptr, false}; else g.in.pop_back();
                continue;
            }
            const NodeP s = (*g.in[top].body)[g.in[top].at++];
            if (!s->yields) {
                const Flow f = exec(s, e);
                if (f == Flow::Return) { returned = none(); g.in.clear(); }
                else if (f != Flow::Next) {  // break, continue: out of the blocks inside the loop
                    while (!g.in.empty() && !g.in.back().n) g.in.pop_back();
                    if (g.in.empty()) throw Unsupported("break outside a loop");
                    if (f == Flow::Break) g.in.pop_back(); else g.in.back().at = g.in.back().body->size();
                }
                continue;
            }
            step(*s);
            const Node* y = s->k == K::Expr ? s->a[0].get() : s->k == K::Assign ? s->b[0].get() : nullptr;
            if (y && y->k == K::Yield) {
                if (s->k == K::Assign) g.waits = s.get();
                if (y->is_int) { if (g.waits) throw Unsupported("the value of yield from"); g.in.push_back({nullptr, nullptr, 0, iterator(eval(y->a[0], e)), true}); continue; }
                out = y->a.empty() ? none() : eval(y->a[0], e);
                return true;
            }
            if (s->k == K::If) g.in.push_back({nullptr, truth(eval(s->a[0], e)) ? &s->b : &s->c, 0, nullptr, false});
            else if (s->k == K::While) g.in.push_back({s.get(), &s->b, s->b.size(), nullptr, false});
            else if (s->k == K::For) g.in.push_back({s.get(), &s->b, s->b.size(), iterator(eval(s->a[1], e)), false});
            else if (s->k == K::Try && s->a.empty()) { g.in.push_back({nullptr, &s->d, 0, nullptr, false}); g.in.push_back({nullptr, &s->b, 0, nullptr, false}); }
            else throw Unsupported("a yield here");
        }
        return false;
    }
    // with a as x, b: what @contextmanager made is its generator; an object with __enter__ and __exit__
    Flow with(const Node& n, const EnvP& e, size_t k = 0) {
        if (k == n.a.size()) return run(n.b, e);
        V c = eval(n.a[k], e), v;
        const V *enter = c.t == T::Inst ? c.as<InstObj>().cls->find("__enter__") : nullptr, *leave = enter ? c.as<InstObj>().cls->find("__exit__") : nullptr;
        if (c.t == T::Iter) { if (!c.as<IterObj>().next(v)) raise("RuntimeError", "generator didn't yield"); }
        else if (enter && leave) v = invoke(bind(*enter, c, c.as<InstObj>().cls.get()), {});
        else throw Unsupported("with a " + type_name(c));
        auto end = [&] { V x; if (leave) invoke(bind(*leave, c, c.as<InstObj>().cls.get()), Args{{none(), none(), none()}, {}}); else c.as<IterObj>().next(x); };
        if (n.c[k]) assign(n.c[k], v, e);
        const Flow f = with(n, e, k + 1);
        const V keep = returned;
        end();
        returned = keep;
        return f;
    }
    V bind(const V& a, const V& self, ClassObj* cls) {
        if (a.t != T::Func) return a;
        auto& f = a.as<FuncObj>();
        if (f.wrap == 's') return a;
        auto b = std::make_shared<FuncObj>(f);
        b->self = f.wrap == 'c' ? object(T::Class, cls->shared_from_this()) : self;
        V m = object(T::Func, b);
        if (f.wrap == 'k') {  // functools.cached_property: the first value stays with the object
            V r = invoke(m, {});
            if (self.t == T::Inst) self.as<InstObj>().attrs[f.name] = r; else if (self.t == T::Mob) self.as<MobObj>().attrs[f.name] = r;
            return r;
        }
        return f.wrap == 'p' ? invoke(m, {}) : m;
    }
    V instance(const V& cv, Args& x) {
        auto c = std::static_pointer_cast<ClassObj>(cv.o);
        const V* init = c->find("__init__");
        V self;
        if (!c->members.empty()) {  // Colour(2): the member with that value
            for (auto& m : c->members) if (same(m.as<InstObj>().attrs["value"], need(x, 0))) return m;
            raise("ValueError", str_of(need(x, 0), true) + " is not a valid " + c->name);
        }
        if (c->kind == 'a' && !x.a.empty() && x.a[0].t == T::Mob) {  // Animation.__new__: a method of the mobject's class with @override_animation(this class)
            bool use = true;
            for (auto& [k, v] : x.k) if (k == "use_override") use = truth(v);
            if (use)
                if (auto& mob = *x.a[0].as<MobObj>().cls; mob.own)
                    for (auto& k : mob.mro)
                        for (auto& [name, fn] : k->dict)
                            if (fn.t == T::Func && fn.as<FuncObj>().attrs.count("_override_animation") && fn.as<FuncObj>().attrs["_override_animation"].o == c && mob.find(name)->o == fn.o) {
                                Args rest = x;
                                rest.a.erase(rest.a.begin());
                                return invoke(bind(fn, x.a[0], &mob), std::move(rest));
                            }
        }
        if (c->kind == 'm') { auto o = std::make_shared<MobObj>(); o->cls = c; self = object(T::Mob, o); }
        else if (c->kind == 'a') { auto o = std::make_shared<AnimObj>(); o->cls = c; self = object(T::Anim, o); }
        else {
            if (c->find("__new__")) throw Unsupported("__new__");
            auto o = std::make_shared<InstObj>();
            o->cls = c;
            self = object(T::Inst, o);
            if (c->kind == 's') scene_attrs(*o);
        }
        if (init) invoke(bind(*init, self, c.get()), std::move(x));
        else base_init(self, x);
        return self;
    }
    void base_init(const V& self, Args& x) {
        if (self.t == T::Mob) mob_init(self, x);
        else if (self.t == T::Anim) anim_init(self, x);
        else if (self.as<InstObj>().cls->data) fill_fields(self, x);
        else {
            auto& i = self.as<InstObj>();
            if (i.cls->kind == 'e') { i.attrs["args"] = list(x.a, T::Tuple); return; }
            if (i.cls->kind == 's' && i.cls->manim == "ZoomedScene" && !x.k.empty()) {  // its settings go with the scene
                scene_init = args_text({}, x.k);
                for (auto& [k, v] : x.k) i.attrs[k] = v;
            }
            if (i.cls->kind == 's') {  // Scene.__init__ seeds both generators: with random_seed, config.seed or anew
                const V *given = x.get(3, "random_seed"), seed = given && given->t != T::None ? *given : config["seed"];
                i.attrs["random_seed"] = seed;
                random_seed(*random, seed);
                random_seed(*np_random, seed);
                return;
            }
            if (!x.a.empty() || !x.k.empty()) raise("TypeError", i.cls->name + "() takes no arguments");
        }
    }

    // @dataclass: its __init__
    void fill_fields(const V& self, Args& x) {
        auto& i = self.as<InstObj>();
        std::vector<std::string> names;
        for (size_t k = i.cls->mro.size(); k-- > 0;)
            if (i.cls->mro[k]->data) for (auto& f : i.cls->mro[k]->fields) if (std::find(names.begin(), names.end(), f) == names.end()) names.push_back(f);
        if (x.a.size() > names.size()) raise("TypeError", i.cls->name + "() takes " + std::to_string(names.size()) + " arguments");
        for (auto& [k, v] : x.k) if (std::find(names.begin(), names.end(), k) == names.end()) raise("TypeError", i.cls->name + "() got an unexpected keyword argument '" + k + "'");
        for (size_t k = 0; k < names.size(); ++k) {
            const V *given = x.get(k, names[k].c_str()), *usual = i.cls->find(names[k]);
            if (!given && !usual) raise("TypeError", i.cls->name + "() missing the argument '" + names[k] + "'");
            const bool made = !given && usual->t == T::Native && usual->as<NativeObj>().name == "dataclasses.field";
            i.attrs[names[k]] = given ? *given : made ? invoke(*usual, {}) : *usual;
        }
        if (const V* post = i.cls->find("__post_init__")) invoke(bind(*post, self, i.cls.get()), {});
    }

    // ============================================================================================ attributes
    static V method(const std::string& n, std::function<V(Args&)> f) { return native(n, std::move(f)); }
    V attribute(const V& o, const std::string& n) {
        V v = find_attribute(o, n);
        if (v.t == T::Unset) raise("AttributeError", "'" + type_name(o) + "' object has no attribute '" + n + "'");
        return v;
    }
    V find_attribute(const V& o, const std::string& n) {
        bool dunder = n.size() > 4 && n.compare(0, 2, "__") == 0 && n.compare(n.size() - 2, 2, "__") == 0;
        switch (o.t) {
            case T::Module: return module_attribute(o, n);
            case T::Slice: { auto& s = o.as<SliceObj>(); const V& v = n == "start" ? s.from : n == "stop" ? s.to : s.step; if (n != "start" && n != "stop" && n != "step") raise("AttributeError", n); return v.t == T::Unset ? none() : v; }
            case T::Str: return str_attribute(o, n);
            case T::List: case T::Tuple:
                return list_attribute(o, n);
            case T::Dict: return dict_attribute(o, n);
            case T::Set: return set_attribute(o, n);
            case T::Arr: { V v = array_attr(o, n); if (v.t == T::Unset) throw Unsupported("the method " + n + " of an array"); return v; }
            case T::Bool: case T::Int: case T::Float: {
                if (n == "real") return o;
                if (n == "bit_length" && o.integer()) return method(n, [o](Args&) { long long k = 0; for (unsigned long long u = (unsigned long long)std::llabs(o.i); u; u >>= 1) ++k; return integer(k); });
                if (n == "is_integer") return method(n, [o](Args&) { return boolean(o.real() == std::floor(o.real())); });
                if (!o.np) { if (dunder) throw Unsupported(n); return unset(); }
                V v = array_attr(array_of(o), n);
                if (v.t == T::Unset) throw Unsupported("the method " + n + " of a NumPy number");
                return v;
            }
            case T::Func: {
                auto& f = o.as<FuncObj>();
                auto it = f.attrs.find(n);
                if (it != f.attrs.end()) return it->second;
                if (n == "__name__" || n == "__qualname__") return str(f.name);
                if (n == "__self__" && f.self.t != T::Unset) return f.self;
                if (dunder) throw Unsupported(n);
                return unset();
            }
            case T::Native:
                if (n == "__name__") return str(o.as<NativeObj>().name);
                if (n == "__name__") return str(o.as<NativeObj>().name);
                if (o.as<NativeObj>().name == "ManimColor" || o.as<NativeObj>().name == "HSV" || o.as<NativeObj>().name == "RGBA") {
                    const std::string cls = o.as<NativeObj>().name;
                    return method(n, [this, cls, n](Args& x) { return color_call(cls + "." + n, x); });
                }
                throw Unsupported(o.as<NativeObj>().name + "." + n);
            case T::Class: {
                auto& c = o.as<ClassObj>();
                if (const V* v = c.find(n)) return v->t == T::Func && v->as<FuncObj>().wrap == 'c' ? bind(*v, o, &c) : *v;
                if (n == "__name__") return str(c.name);
                if (n == "set_default" && (c.kind == 'm' || c.kind == 'a')) return method(n, [this, o](Args& x) {
                    if (o.as<ClassObj>().own) throw Unsupported("set_default of a class of the script");
                    const std::string line = o.as<ClassObj>().manim + ".set_default(" + args_text(x) + ")";
                    auto& now = class_defaults[o.as<ClassObj>().manim];
                    if (x.k.empty()) now.clear();
                    for (auto& given : x.k) { now.erase(std::remove_if(now.begin(), now.end(), [&](auto& kv) { return kv.first == given.first; }), now.end()); now.push_back(given); }
                    if (in_scene) emit(line); else config_lines.push_back(line);
                    return none();
                });
                if (n == "__init__") return method(n, [this](Args& x) { V s = x.a.at(0); x.a.erase(x.a.begin()); base_init(s, x); return none(); });
                if (c.kind == 'm' && n == "from_three_points") {  // Circle.from_three_points(p1, p2, p3), Angle.from_three_points(A, B, C): a new mobject
                    auto cls = std::static_pointer_cast<ClassObj>(o.o);
                    return method(n, [this, n, cls](Args& x) {
                        auto w = std::make_shared<MobObj>();
                        w->cls = cls;
                        w->kwargs = x.k;
                        const std::string call = cls->manim + "." + n + "(" + args_text(x) + ")";
                        w->inl = inside > 0;
                        if (w->inl) w->text = call;
                        else { w->text = new_name(cls->manim); emit(w->text + " = " + call); }
                        return object(T::Mob, w);
                    });
                }
                if (n == "set_default" && (c.kind == 'm' || c.kind == 'a') && !c.own) return method(n, [this, cls = c.manim](Args& x) {
                    const std::string l = cls + ".set_default(" + args_text(x) + ")";
                    if (in_scene) emit(l); else config_lines.push_back(l);
                    return none();
                });
                if (c.kind == 'm' && !dunder) return method(n, [this, n](Args& x) {  // VGroup.add(self, ...)
                    if (x.a.empty() || x.a[0].t != T::Mob) raise("AttributeError", n);
                    V s = x.a[0]; x.a.erase(x.a.begin()); return mob_call(s, n, x); });
                if (dunder) throw Unsupported(n);
                return unset();
            }
            case T::Inst: return instance_attribute(o, n, dunder);
            case T::Super: return super_attribute(o, n);
            case T::Sym:
                if (dunder) return unset();
                if (V c = color_of(o); c.t == T::Str) return attribute(c, n);  // q.get_color().darker()
                if (const V* v = symbolic ? nullptr : settled(o)) return attribute(*v, n);  // .get_center().tolist()
                raise("NeedsEngine", o.as<SymObj>().text + "." + n);
            case T::Mob: return mob_attribute(o, n, dunder);
            case T::Anim: {
                auto& a = o.as<AnimObj>();
                auto it = a.attrs.find(n);
                if (it != a.attrs.end()) return it->second;
                if (const V* v = a.cls->find(n)) return bind(*v, o, a.cls.get());
                if (V v = anim_attribute(o, n); v.t != T::Unset) return v;
                if (n[0] == '_') return unset();
                if (kAnimAttrs.count(n)) return anim_value(a, n);
                if (n == "get_sub_alpha") return method(n, [this, o](Args& x) {  // (animation.py:420)
                    double lag = to_real(attribute(o, "lag_ratio")), alpha = to_real(need(x, 0)), full = (to_real(need(x, 2)) - 1) * lag + 1;
                    double v = alpha * full - to_real(x.a[1]) * lag;
                    return invoke(attribute(o, "rate_func"), Args{{real(truth(attribute(o, "reverse_rate_function")) ? 1 - v : v)}, {}});
                });
                if (n == "get_run_time" || n == "get_rate_func") return method(n, [this, o, n](Args&) { return attribute(o, n.substr(4)); });
                if (n == "is_remover" || n == "is_introducer") return method(n, [this, o, n](Args&) { return attribute(o, n.substr(3)); });
                if (n == "set_run_time" || n == "set_rate_func") return method(n, [this, o, n](Args& x) {
                    if (const V* v = x.get(0, n.c_str() + 4)) { const V value = *v; set_attribute(o, n.substr(4), value); }
                    return o;
                });
                return method(n, [this, o, n](Args& x) { o.as<AnimObj>().text += "." + n + "(" + (n == "set_run_time" ? timed_args(x) : args_text(x)) + ")"; return o; });
            }
            case T::Builder:
                if (n[0] == '_') return unset();
                return method(n, [this, o, n](Args& x) {
                    auto& b = o.as<BuilderObj>();
                    if (b.owner.t == T::Mob)  // @override_animate(grow): that method makes the animation of box.animate.grow()
                        if (const V* f = b.owner.as<MobObj>().cls->find(n); f && f->t == T::Func && f->as<FuncObj>().attrs.count("_override_animate")) {
                            if (!b.targets.empty()) raise("NotImplementedError", "Method chaining is currently not supported for overridden animations");
                            V options = dict();
                            for (auto& [k, v] : b.given) set_item(options, str(k), v);
                            const V maker = f->as<FuncObj>().attrs["_override_animate"];
                            Args all = x;
                            all.k.emplace_back("anim_args", options);
                            return invoke(bind(maker, b.owner, b.owner.as<MobObj>().cls.get()), std::move(all));
                        }
                    if ((n == "shuffle" || n == "shuffle_submobjects") && b.target.t != T::Mob && b.owner.t == T::Mob && inside == 0 && !symbolic) {
                        const std::string& g = b.owner.as<MobObj>().text;  // the target as an object, with what was called before
                        const std::string calls = b.text.substr(std::min(b.text.size(), g.size() + 8 + (b.kwargs.empty() ? 0 : b.kwargs.size() + 2)));
                        b.target = mob_call(b.owner, "copy", {});
                        b.shuffled = true;
                        if (!calls.empty()) emit(b.target.as<MobObj>().text + calls);
                        b.text = "Transform(" + g + ", " + b.target.as<MobObj>().text + (b.kwargs.empty() ? "" : ", " + b.kwargs) + ")";
                    }
                    if (b.shuffled) {
                        if (n.rfind("shuffle", 0) == 0) b.targets.emplace_back("shuffle", x.a);
                        mob_call(b.target, n, x);
                        return o;
                    }
                    if (b.owner.t == T::Mob && inside == 0 && !symbolic && (b.target.t == T::Mob || own_method(*b.owner.as<MobObj>().cls, n))) return on_target(o, n, x);
                    const bool edit = b.owner.t == T::Mob && b.owner.as<MobObj>().graph && graph_edit(n);
                    if (edit) edit_graph(b.owner.as<MobObj>(), n, x);
                    b.calls.push_back(n + "(" + (edit ? graph_args(x) : args_text(x)) + ")");
                    b.text += "." + b.calls.back();
                    b.targets.emplace_back(n, x.a);
                    return o;
                });
            case T::Named: {  // LineJointType.ROUND.name / .value
                const std::string& t = o.as<NamedObj>().text;
                const size_t dot = t.find('.');
                if (auto* e = dot == std::string::npos ? nullptr : enum_names(t.substr(0, dot)); e && (n == "name" || n == "value")) {
                    auto& all = *e;
                    return n == "name" ? str(t.substr(dot + 1)) : integer(std::find(all.begin(), all.end(), t.substr(dot + 1)) - all.begin());
                }
                if (n == "__name__") return str(t.substr(t.rfind('.') + 1));  // of a rate function
                if (dunder) throw Unsupported(n);
                return unset();
            }
            case T::Range: if (n == "start" || n == "stop" || n == "step") { auto& r = o.as<RangeObj>(); return integer(n == "start" ? r.from : n == "stop" ? r.to : r.step); } return unset();
            default: if (dunder) throw Unsupported(n); return unset();
        }
    }
    V instance_attribute(const V& o, const std::string& n, bool dunder) {
        auto& i = o.as<InstObj>();
        auto it = i.attrs.find(n);
        if (it != i.attrs.end() && n == "mobjects" && i.cls->kind == 's' && it->second.t == T::List) {
            list_changed(o);
            name_shown(std::vector<V>(it->second.as<ListObj>().v));
            read_list = it->second;
            read_items = it->second.as<ListObj>().v;
        }
        if (it != i.attrs.end()) return it->second;
        if (const V* v = i.cls->find(n)) return bind(*v, o, i.cls.get());
        if (n == "__class__") return object(T::Class, i.cls);
        if (dunder) throw Unsupported(n);
        if (i.cls->kind == 's') return scene_method(o, n);
        if (const V* g = i.cls->find("__getattr__")) return invoke(bind(*g, o, i.cls.get()), Args{{str(n)}, {}});
        return unset();
    }
    V super_attribute(const V& o, const std::string& n) {
        auto& s = o.as<SuperObj>();
        V self = s.self;
        ClassObj* c = self.t == T::Mob ? self.as<MobObj>().cls.get() : self.t == T::Anim ? self.as<AnimObj>().cls.get() : self.t == T::Inst ? self.as<InstObj>().cls.get()
                      : self.t == T::Class ? &self.as<ClassObj>() : nullptr;
        if (!c) raise("TypeError", "super(type, obj): obj must be an instance or subtype of type");
        if (const V* v = c->find(n, s.after)) return bind(*v, self, c);
        if (n == "__init__") return method(n, [this, self](Args& x) { base_init(self, x); return none(); });
        if (self.t == T::Mob && (n == "generate_points" || n == "init_points" || n == "init_colors")) return method(n, [self](Args&) { return self; });
        if (self.t == T::Mob) return method(n, [this, self, n](Args& x) { return mob_call(self, n, x); });
        if (self.t == T::Anim) if (V v = anim_attribute(self, n); v.t != T::Unset) return v;
        if (self.t == T::Anim && (n == "begin" || n == "finish" || n == "clean_up_from_scene")) return method(n, [](Args&) { return none(); });
        if (self.t == T::Anim && kAnimAttrs.count(n)) return attribute(self, n);
        if (self.t == T::Inst && c->kind == 's') return scene_method(self, n);
        return unset();
    }
    void set_attribute(const V& o, const std::string& n, const V& v) {
        switch (o.t) {
            case T::Inst: {
                auto& i = o.as<InstObj>();
                const V* c = i.cls->find(n);
                if ((c && c->t == T::Func && c->as<FuncObj>().wrap == 'p') || i.cls->find("__setattr__")) throw Unsupported("a property that is set");
                i.attrs[n] = v;
                if (n == "mobjects" && i.cls->kind == 's' && in_scene && v.t == T::List) {  // the script gives the scene another list
                    emit("self.clear()");
                    if (!v.as<ListObj>().v.empty()) emit("self.add(" + args_text(v.as<ListObj>().v) + ")");
                }
                return;
            }
            case T::Mob: mob_set(o, n, v); return;
            case T::Anim: {
                auto& a = o.as<AnimObj>();
                a.attrs[n] = v;
                static const std::set<std::string> later = {"path_arc", "path_func", "point_color", "stroke_width", "stroke_color"};  // (read when it begins)
                if (a.text.empty() || (!kAnimAttrs.count(n) && !later.count(n)) || n == "mobject") return;
                const bool own = !a.plain.empty();
                // an.run_time = 2: written as the method of Animation, the others as the keyword they have in the constructor
                if (!own && (n == "run_time" || n == "rate_func")) {
                    const std::string set = ".set_" + n + "(" + (n == "run_time" ? timed(v) : text_of(v)) + ")";
                    a.tail += set;
                    a.text += set;
                    return;
                }
                a.args.k.erase(std::remove_if(a.args.k.begin(), a.args.k.end(), [&](auto& kv) { return kv.first == n; }), a.args.k.end());
                a.args.k.emplace_back(n, v);
                (own ? a.plain : a.text) = a.cls->manim + "(" + args_text(a.args) + ")" + a.tail;
                return;
            }
            case T::Class: o.as<ClassObj>().dict[n] = v; return;
            case T::Func: o.as<FuncObj>().attrs[n] = v; return;
            case T::Module:
                if (o.as<ModuleObj>().name == "config") {
                    if ((n == "frame_x_radius" || n == "frame_y_radius") && v.number()) config[n == "frame_x_radius" ? "frame_width" : "frame_height"] = binary(Op::Mul, integer(2), v);
                    else config[n] = v;
                    if (n == "seed") return;  // (what it seeds is worked out here)
                    if (in_scene && n == "background_color") {  // in construct(): the camera has its colour already; stays where it is
                        try { emit("config." + n + " = " + text_of(v)); } catch (PyError&) {}
                        return;
                    }
                    if (in_scene) { note("config." + n + " is set inside construct(): the camera is made before that, and what is built after it keeps the old value here"); return; }
                    try { config_lines.push_back("config." + n + " = " + text_of(v)); } catch (PyError&) {}
                    return;
                }
                if (o.as<ModuleObj>().name == "TexTemplate") { o.as<ModuleObj>().attrs[n] = v.t == T::List ? item(v, integer(0)) : v; template_changed(o); return; }
                throw Unsupported("setting an attribute of a module");
            case T::Sym: raise("NeedsEngine", o.as<SymObj>().text);
            case T::Str: {  // h.hue = 0.5: the setters of an HSV colour change the colour itself
                auto& so = const_cast<StrObj&>(o.as<StrObj>());
                static const std::set<std::string> parts = {"hue", "saturation", "value", "h", "s", "v"};
                if (!so.color || !parts.count(n) || so.text.compare(0, 4, "HSV(") != 0 || !v.number()) raise("AttributeError", "'" + type_name(o) + "' object has no attribute '" + n + "'");
                std::string t[4];
                for (int k = 0; k < 4; ++k) t[k] = text_of(color_value(so.text + "[" + std::to_string(k) + "]"));
                t[n[0] == 'h' ? 0 : n[0] == 's' ? 1 : 2] = num(v.real());
                V made = color_value("HSV((" + t[0] + ", " + t[1] + ", " + t[2] + ", " + t[3] + "))");
                so.s = made.as<StrObj>().s;
                so.text = made.as<StrObj>().text;
                return;
            }
            case T::Arr: throw Unsupported("setting ." + n + " of an array");
            default: raise("AttributeError", "'" + type_name(o) + "' object has no attribute '" + n + "'");
        }
    }
    // LineJointType, CapStyleType (Enum classes of manim.constants): the members in Manim's order, written as LineJointType.ROUND
    static const std::vector<std::string>* enum_names(const std::string& cls) {
        static const std::map<std::string, std::vector<std::string>> all = {{"LineJointType", {"AUTO", "ROUND", "BEVEL", "MITER"}}, {"CapStyleType", {"AUTO", "ROUND", "BUTT", "SQUARE"}}};
        auto it = all.find(cls);
        return it == all.end() ? nullptr : &it->second;
    }
    V module_attribute(const V& o, const std::string& n) {
        auto& m = o.as<ModuleObj>();
        if (m.name == "config" && n == "update") return method(n, [this, o](Args& x) {
            for (auto& a : x.a) { if (a.t != T::Dict) raise("TypeError", "config.update()"); for (auto& [k, v] : a.as<DictObj>().items) set_attribute(o, text(k), v); }
            for (auto& [k, v] : x.k) set_attribute(o, k, v);
            return none();
        });
        if (m.name == "config" && !config.count(n)) {  // what Manim works out from the sizes (_config/utils.py)
            const V &w = config["frame_width"], &h = config["frame_height"];
            if (n == "frame_x_radius") return binary(Op::Div, w, integer(2));
            if (n == "frame_y_radius") return binary(Op::Div, h, integer(2));
            if (n == "aspect_ratio") return binary(Op::Div, config["pixel_width"], config["pixel_height"]);
            if (n == "frame_size") return list({config["pixel_width"], config["pixel_height"]}, T::Tuple);
            if (n == "top" || n == "bottom") return array_binary(Op::Mul, binary(Op::Div, h, integer(2)), manim[n == "top" ? "UP" : "DOWN"]);
            if (n == "right_side" || n == "left_side") return array_binary(Op::Mul, binary(Op::Div, w, integer(2)), manim[n == "right_side" ? "RIGHT" : "LEFT"]);
        }
        if (m.name == "rate_functions" && n == "__dict__") {
            V d = dict();
            for (auto& f : rate_function_names()) d.as<DictObj>().set(str(f), m.attrs.at(f));
            return d;
        }
        if (m.name == "config") { auto it = config.find(n); if (it == config.end()) raise("AttributeError", n); return it->second; }
        auto it = m.attrs.find(n);
        if (it != m.attrs.end()) return it->second;
        if (std::string hex; lookup_palette_color(m.name, n, hex)) return color(hex, m.name + "." + n);  // XKCD.MANGO
        if (m.name == "manim") { if (const V* k = of_manim(n)) return *k; if (const V* k = from_manim(n)) return *k; raise("AttributeError", "module 'manim' has no attribute '" + n + "'"); }
        if (m.name == "TexTemplate" && (n == "copy" || n == "add_to_preamble" || n == "add_to_document")) return template_method(o, n);
        if (m.name == "TexTemplateLibrary" || m.name == "TexFontTemplates") {
            try { return m.attrs[n] = tex_template(parse_tex_template(m.name + "." + n)); }
            catch (std::runtime_error&) { raise("AttributeError", "type object '" + m.name + "' has no attribute '" + n + "'"); }
        }
        if (const V* f = from_library(m.name, n)) return *f;
        throw Unsupported(m.name + "." + n);
    }
    // rotation_matrix, always_shift...: written in Python (manim_library)
    EnvP manim_env;
    const V* from_manim(const std::string& n) {
        if (n.empty() || n[0] == '_') return nullptr;
        const std::string& all = manim_library();
        if (all.find("\ndef " + n + "(") == std::string::npos && all.find("\nclass " + n + ":") == std::string::npos && all.find("\n" + n + " = ") == std::string::npos) return nullptr;
        if (manim_env) return manim_env->own(name_id(n));
        auto env = manim_env = std::make_shared<Env>();
        env->global = true;
        for (auto& [name, v] : manim) env->g[name_id(name)] = v;
        env->g[name_id("math")] = module("math");
        env->g[name_id("random")] = module("random");
        const int line = at_line;
        const auto tree = parse(all);
        run(tree, env);
        at_line = line;
        for (auto& s : tree) {
            const std::string name = s->k == K::Assign ? s->a[0]->s : s->s;
            if (const V* v = env->own(name_id(name)); v && !manim.count(name)) manim[name] = *v;
        }
        auto k = manim.find(n);
        return k == manim.end() ? nullptr : &k->second;
    }
    // numpy.polyfit, math.prod...: written in Python (python_library)
    EnvP library;
    const V* from_library(const std::string& module_name, const std::string& n) {
        static const std::string& all = python_library();
        std::string id = module_name + "__" + n;
        std::replace(id.begin(), id.end(), '.', '_');
        if (all.find("def " + id + "(") == std::string::npos && all.find("class " + id + ":") == std::string::npos && all.find("\n" + id + " = ") == std::string::npos) return nullptr;
        if (!library) {
            library = std::make_shared<Env>();
            library->global = true;
            library->g[name_id("np")] = manim["np"];
            library->g[name_id("math")] = module("math");
            library->g[name_id("unsupported")] = native("unsupported", [](Args& x) -> V { throw Unsupported(text(need(x, 0))); });
            const int line = at_line;
            run(parse(all), library);
            at_line = line;
        }
        return library->own(name_id(id));
    }

    // ---------------------------------------------------------------- of Python's own values
    static const V& need(const Args& x, size_t at) { if (at >= x.a.size()) raise("TypeError", "missing an argument"); return x.a[at]; }
    static void none_named(const Args& x) { if (!x.k.empty()) throw Unsupported("the keyword " + x.k[0].first); }
    // Colours: Manim's arithmetic on the text (core/color_expr.h). A colour that comes out is written with its numbers, so that
    // the importer reads the same one; a number, an array, a text or a list is the value itself.
    V color_made(const ColorValue& cv, const std::string& expr, bool symbolic) {
        switch (cv.kind) {
            case ColorValue::Col: {
                bool plain = !expr.empty() && std::all_of(expr.begin(), expr.end(), [](char c) { return std::isalnum((unsigned char)c) || c == '_' || c == '.'; });
                return color(cv.color().to_hex(), plain ? expr : std::string(cv.hsv ? "HSV" : "ManimColor") + "((" + num(cv.sp[0]) + ", " + num(cv.sp[1]) + ", " + num(cv.sp[2]) + ", " + num(cv.sp[3]) + "))");
            }
            case ColorValue::Num: return cv.is_int ? integer((long long)cv.n) : real(cv.n);
            case ColorValue::Arr: { std::vector<V> v; for (double x : cv.arr) v.push_back(cv.is_int ? integer((long long)x) : real(x)); return array_of(list(v)); }
            case ColorValue::Str: return str(cv.s);
            case ColorValue::List: { std::vector<V> v; for (auto& item : cv.items) v.push_back(color_made(item, "", false)); return list(v); }
            default:
                if (symbolic) return color("#FFFFFF", expr);  // (of the colour an object has in the scene: the importer's)
                throw Unsupported("the colour " + expr);
        }
    }
    V color_value(const std::string& expr, bool symbolic = false) {
        ColorHooks hooks;
        hooks.name = [](const std::string& name, Color& out) {
            size_t dot = name.find('.');
            std::string hex;
            if (dot == std::string::npos) return lookup_named_color(name, out);
            if (!lookup_palette_color(name.substr(0, dot), name.substr(dot + 1), hex)) return false;
            out = Color::from_hex(hex);
            return true;
        };
        return color_made(color_expr(expr, hooks), expr, symbolic);
    }
    V color_call(const std::string& head, Args& x) {
        std::string t = head + "(";
        bool symbolic = false;
        std::function<bool(const V&)> live = [&](const V& v) {
            if (v.t == T::Sym || v.t == T::Mob) return true;
            if (v.t == T::List || v.t == T::Tuple) for (auto& i : v.as<ListObj>().v) if (live(i)) return true;
            return false;
        };
        auto add = [&](const V& v, const std::string& key) {
            symbolic = symbolic || live(v);
            t += (t.back() == '(' ? "" : ", ") + key + (v.t == T::Native ? v.as<NativeObj>().name : text_of(v));
        };
        std::function<V(const V&)> known = [&](const V& v) {  // interpolate_color(a.get_color(), RED, 0.5): the colour it has here
            if (v.t == T::Sym) { V c = color_of(v); return c.t == T::Str ? c : v; }
            if ((v.t != T::List && v.t != T::Tuple) || !live(v)) return v;
            std::vector<V> l;
            for (auto& i : v.as<ListObj>().v) l.push_back(known(i));
            return list(l, v.t);
        };
        for (auto& v : x.a) add(known(v), "");
        for (auto& [k, v] : x.k) add(known(v), k + "=");
        return color_value(t + ")", symbolic);
    }
    V str_attribute(const V& o, const std::string& n) {
        auto& so = o.as<StrObj>();
        if (so.color) {
            static const std::set<std::string> methods = {"to_integer", "to_rgb", "to_int_rgb", "to_rgba", "to_int_rgba", "to_rgba_with_alpha", "to_int_rgba_with_alpha", "to_hex",
                                                          "to_hsv", "to_hsl", "invert", "interpolate", "darker", "lighter", "contrasting", "opacity", "into"};
            static const std::set<std::string> parts = {"hue", "saturation", "value", "h", "s", "v"};
            const std::string t = so.text;
            if (methods.count(n)) return method(n, [this, t, n](Args& x) { return color_call(t + "." + n, x); });
            if (parts.count(n) && t.compare(0, 4, "HSV(") == 0) return color_value(t + "." + n);
        }
        const std::string s = so.s;
        auto ascii = [s] { for (char c : s) if ((unsigned char)c >= 128) throw Unsupported("the case of letters beyond ASCII"); };
        if (n == "upper" || n == "lower" || n == "capitalize" || n == "title" || n == "swapcase") return method(n, [=](Args&) {
            ascii();
            std::string r = s;
            bool start = true;
            for (char& c : r) {
                bool a = std::isalpha((unsigned char)c) != 0;
                bool up = n == "upper" || ((n == "capitalize" || n == "title") && start) || (n == "swapcase" && std::islower((unsigned char)c));
                c = (char)(up ? std::toupper((unsigned char)c) : std::tolower((unsigned char)c));
                start = n == "title" ? !a : false;
            }
            return str(r);
        });
        if (n == "strip" || n == "lstrip" || n == "rstrip") return method(n, [=](Args& x) {
            std::string set = x.a.empty() || x.a[0].t == T::None ? " \t\n\r\f\v" : text(x.a[0]);
            size_t a = n == "rstrip" ? 0 : s.find_first_not_of(set), b = n == "lstrip" ? s.size() : s.find_last_not_of(set) + 1;
            return str(a == std::string::npos || b <= a ? "" : s.substr(a, b - a));
        });
        if (n == "split" || n == "rsplit") return method(n, [=](Args& x) {
            none_named(x);
            std::vector<V> out;
            long long most = x.a.size() > 1 ? to_index(x.a[1]) : -1;
            if (n == "rsplit" && most >= 0) throw Unsupported("rsplit with a limit");
            if (x.a.empty() || x.a[0].t == T::None) {
                if (most >= 0) throw Unsupported("split with a limit");
                for (size_t p = 0;;) { size_t a = s.find_first_not_of(" \t\n\r\f\v", p); if (a == std::string::npos) break; size_t b = std::min(s.size(), s.find_first_of(" \t\n\r\f\v", a)); out.push_back(str(s.substr(a, b - a))); p = b; }
                return list(out);
            }
            const std::string by = text(x.a[0]);
            if (by.empty()) raise("ValueError", "empty separator");
            size_t p = 0;
            for (;;) { size_t q = most == 0 ? std::string::npos : s.find(by, p); if (q == std::string::npos) break; out.push_back(str(s.substr(p, q - p))); p = q + by.size(); --most; }
            out.push_back(str(s.substr(p)));
            return list(out);
        });
        if (n == "splitlines") return method(n, [=](Args&) { std::vector<V> out; std::string l; for (char c : s) { if (c == '\n') { out.push_back(str(l)); l.clear(); } else l += c; } if (!l.empty()) out.push_back(str(l)); return list(out); });
        if (n == "join") return method(n, [=](Args& x) { std::vector<std::string> p; for (auto& v : items_of(need(x, 0))) p.push_back(text(v)); return str(joined(p, s)); });
        if (n == "replace") return method(n, [=](Args& x) {
            const std::string a = text(need(x, 0)), b = text(need(x, 1));
            if (x.a.size() > 2 || a.empty()) throw Unsupported("replace like this");
            std::string r;
            size_t p = 0, q;
            while ((q = s.find(a, p)) != std::string::npos) { r += s.substr(p, q - p) + b; p = q + a.size(); }
            return str(r + s.substr(p));
        });
        if (n == "startswith" || n == "endswith") return method(n, [=](Args& x) {
            if (x.a.size() != 1) throw Unsupported(n);
            for (auto& v : x.a[0].t == T::Tuple ? x.a[0].as<ListObj>().v : std::vector<V>{x.a[0]}) {
                auto& p = text(v);
                if (s.size() >= p.size() && s.compare(n == "startswith" ? 0 : s.size() - p.size(), p.size(), p) == 0) return boolean(true);
            }
            return boolean(false);
        });
        if (n == "find" || n == "index" || n == "rfind") return method(n, [=](Args& x) {
            if (x.a.size() != 1) throw Unsupported(n);
            size_t p = n == "rfind" ? s.rfind(text(x.a[0])) : s.find(text(x.a[0]));
            if (p == std::string::npos && n == "index") raise("ValueError", "substring not found");
            return integer(p == std::string::npos ? -1 : (long long)letter_count(s.substr(0, p)));
        });
        if (n == "count") return method(n, [=](Args& x) { auto& a = text(need(x, 0)); if (a.empty()) throw Unsupported(n); long long c = 0; for (size_t p = s.find(a); p != std::string::npos; p = s.find(a, p + a.size())) ++c; return integer(c); });
        if (n == "isdigit" || n == "isalpha" || n == "isalnum" || n == "isspace" || n == "isupper" || n == "islower" || n == "isnumeric") return method(n, [=](Args&) {
            ascii();
            bool r = !s.empty(), some = false;
            for (char ch : s) {
                int c = (unsigned char)ch;
                if (n == "isupper" || n == "islower") { some |= std::isalpha(c) != 0; r &= !(n == "isupper" ? std::islower(c) : std::isupper(c)); }
                else { some = true; r &= (n == "isalpha" ? std::isalpha(c) : n == "isalnum" ? std::isalnum(c) : n == "isspace" ? std::isspace(c) : std::isdigit(c)) != 0; }
            }
            return boolean(r && some);
        });
        if (n == "zfill" || n == "rjust" || n == "ljust" || n == "center") return method(n, [=](Args& x) {
            long long w = to_index(need(x, 0)), have = (long long)letter_count(s);
            std::string fill = x.a.size() > 1 ? text(x.a[1]) : n == "zfill" ? "0" : " ", l, r;
            if (n == "zfill" && !s.empty() && (s[0] == '-' || s[0] == '+')) { std::string z; for (long long k = have; k < w; ++k) z += '0'; return str(s.substr(0, 1) + z + s.substr(1)); }
            long long gap = std::max(0LL, w - have), left = n == "ljust" ? 0 : n == "center" ? gap / 2 + (gap & w & 1) : gap;
            for (long long k = 0; k < gap; ++k) (k < left ? l : r) += fill;
            return str(l + s + r);
        });
        if (n == "format") return method(n, [this, s](Args& x) { return str(format_fields(s, x)); });
        if (n == "partition") return method(n, [=](Args& x) { auto& a = text(need(x, 0)); size_t p = s.find(a); return p == std::string::npos ? list({str(s), str(""), str("")}, T::Tuple) : list({str(s.substr(0, p)), str(a), str(s.substr(p + a.size()))}, T::Tuple); });
        if (n == "removeprefix") return method(n, [=](Args& x) { auto& a = text(need(x, 0)); return str(s.compare(0, a.size(), a) == 0 ? s.substr(a.size()) : s); });
        if (n == "removesuffix") return method(n, [=](Args& x) { auto& a = text(need(x, 0)); return str(s.size() >= a.size() && s.compare(s.size() - a.size(), a.size(), a) == 0 ? s.substr(0, s.size() - a.size()) : s); });
        throw Unsupported("the method " + n + " of a str");
    }
    std::string format_fields(const std::string& s, Args& x) {
        std::string out;
        size_t next = 0;
        for (size_t p = 0; p < s.size(); ++p) {
            if ((s[p] == '{' || s[p] == '}') && p + 1 < s.size() && s[p + 1] == s[p]) { out += s[p++]; continue; }
            if (s[p] != '{') { out += s[p]; continue; }
            size_t q = s.find('}', p);
            if (q == std::string::npos) raise("ValueError", "expected '}' before end of string");
            std::string f = s.substr(p + 1, q - p - 1), spec;
            if (f.find('{') != std::string::npos || f.find('!') != std::string::npos) throw Unsupported("this format");
            size_t c = f.find(':');
            if (c != std::string::npos) { spec = f.substr(c + 1); f.resize(c); }
            if (f.find_first_of(".[") != std::string::npos) throw Unsupported("this format");
            V v;
            if (f.empty()) v = need(x, next++);
            else if (std::isdigit((unsigned char)f[0])) v = need(x, (size_t)std::atoi(f.c_str()));
            else { const V* k = x.key(f.c_str()); if (!k) raise("KeyError", f); v = *k; }
            out += format(v, spec);
            p = q;
        }
        return out;
    }
    V list_attribute(const V& o, const std::string& n) {
        auto& l = o.as<ListObj>().v;
        (void)l;
        if (auto& names = o.as<ListObj>().names) {
            for (size_t k = 0; k < names->size(); ++k) if ((*names)[k] == n) return l[k];
            if (n == "_asdict") return method(n, [o](Args&) { V d = dict(); auto& t = o.as<ListObj>(); for (size_t k = 0; k < t.v.size(); ++k) d.as<DictObj>().set(str((*t.names)[k]), t.v[k]); return d; });
            if (n == "_replace") return method(n, [o](Args& x) {
                V r = object(T::Tuple, std::make_shared<ListObj>(o.as<ListObj>()));
                auto& t = r.as<ListObj>();
                for (auto& [k, v] : x.k) { auto at = std::find(t.names->begin(), t.names->end(), k); if (at == t.names->end()) raise("ValueError", "Got unexpected field names"); t.v[(size_t)(at - t.names->begin())] = v; }
                return r;
            });
            if (n == "_fields") { std::vector<V> f; for (auto& s : *names) f.push_back(str(s)); return list(f, T::Tuple); }
        }
        if (o.as<ListObj>().deque) {
            if (const long long most = o.as<ListObj>().most; most >= 0) {  // what is too much falls out at the other end
                if (n == "append" || n == "extend") return method(n, [o, n, most](Args& x) {
                    auto more = n == "append" ? std::vector<V>{need(x, 0)} : items_of(need(x, 0));
                    auto& v = o.as<ListObj>().v;
                    v.insert(v.end(), more.begin(), more.end());
                    if ((long long)v.size() > most) v.erase(v.begin(), v.end() - most);
                    return none();
                });
                if (n == "appendleft") return method(n, [o, most](Args& x) { auto& v = o.as<ListObj>().v; v.insert(v.begin(), need(x, 0)); if ((long long)v.size() > most) v.pop_back(); return none(); });
                if (n == "maxlen") return integer(most);
            }
            if (n == "popleft") return method(n, [o](Args&) { auto& v = o.as<ListObj>().v; if (v.empty()) raise("IndexError", "pop from an empty deque"); V r = v.front(); v.erase(v.begin()); return r; });
            if (n == "appendleft") return method(n, [o](Args& x) { auto& v = o.as<ListObj>().v; v.insert(v.begin(), need(x, 0)); return none(); });
            if (n == "rotate") return method(n, [o](Args& x) { auto& v = o.as<ListObj>().v; long long k = x.a.empty() ? 1 : to_index(x.a[0]), s = (long long)v.size(); if (s) std::rotate(v.begin(), v.begin() + (((-k) % s) + s) % s, v.end()); return none(); });
        }
        auto place = [o](const V& i) { auto& v = o.as<ListObj>().v; long long k = to_index(i); if (k < 0) k += (long long)v.size(); if (k < 0 || k >= (long long)v.size()) raise("IndexError", "pop index out of range"); return k; };
        if (n == "index") return method(n, [o](Args& x) { auto& v = o.as<ListObj>().v; for (size_t k = 0; k < v.size(); ++k) if (same(v[k], need(x, 0))) return integer((long long)k); raise("ValueError", "is not in list"); });
        if (n == "count") return method(n, [o](Args& x) { long long c = 0; for (auto& v : o.as<ListObj>().v) c += same(v, need(x, 0)); return integer(c); });
        if (o.t == T::Tuple) { if (n.compare(0, 2, "__") == 0) throw Unsupported(n); return unset(); }
        if (o.as<ListObj>().owner.t == T::Mob) {  // g.submobjects is the list itself in Manim: a change of it is a change of the group
            V own = o.as<ListObj>().owner;
            auto change = [this, o, own](const std::string& call, std::vector<V> args) {
                Args a;
                a.a = std::move(args);
                mob_call(own, call, a);
                o.as<ListObj>().v = own.as<MobObj>().members.empty() ? children(own) : own.as<MobObj>().members;
                return none();
            };
            if (n == "append") return method(n, [change](Args& x) { return change("add", {need(x, 0)}); });
            if (n == "extend") return method(n, [change](Args& x) { return change("add", items_of(need(x, 0))); });
            if (n == "insert") return method(n, [change](Args& x) { return change("insert", {need(x, 0), need(x, 1)}); });
            if (n == "remove") return method(n, [change](Args& x) { return change("remove", {need(x, 0)}); });
            if (n == "reverse") return method(n, [change](Args&) { return change("invert", {}); });
            if (n == "clear") return method(n, [change, o](Args&) { return change("remove", o.as<ListObj>().v); });
            if (n == "pop") return method(n, [change, o, place](Args& x) {
                auto& v = o.as<ListObj>().v;
                if (v.empty()) raise("IndexError", "pop from empty list");
                V r = v[(size_t)(x.a.empty() ? (long long)v.size() - 1 : place(x.a[0]))];
                change("remove", {r});
                return r;
            });
            if (n == "sort") return method(n, [this, o](Args& x) { o.as<ListObj>().v = in_order(o.as<ListObj>().v, x); list_changed(o); return none(); });
        }
        if (n == "append") return method(n, [o](Args& x) { o.as<ListObj>().v.push_back(need(x, 0)); return none(); });
        if (n == "extend") return method(n, [o](Args& x) { auto s = items_of(need(x, 0)); auto& v = o.as<ListObj>().v; v.insert(v.end(), s.begin(), s.end()); return none(); });
        if (n == "insert") return method(n, [o](Args& x) { auto& v = o.as<ListObj>().v; long long k = to_index(need(x, 0)), m = (long long)v.size(); if (k < 0) k += m; v.insert(v.begin() + std::clamp(k, 0LL, m), need(x, 1)); return none(); });
        if (n == "pop") return method(n, [o, place](Args& x) { auto& v = o.as<ListObj>().v; if (v.empty()) raise("IndexError", "pop from empty list"); long long k = x.a.empty() ? (long long)v.size() - 1 : place(x.a[0]); V r = v[(size_t)k]; v.erase(v.begin() + k); return r; });
        if (n == "remove") return method(n, [o](Args& x) { auto& v = o.as<ListObj>().v; for (size_t k = 0; k < v.size(); ++k) if (same(v[k], need(x, 0))) { v.erase(v.begin() + (long long)k); return none(); } raise("ValueError", "list.remove(x): x not in list"); });
        if (n == "reverse") return method(n, [o](Args&) { auto& v = o.as<ListObj>().v; std::reverse(v.begin(), v.end()); return none(); });
        if (n == "copy") return method(n, [o](Args&) { return list(o.as<ListObj>().v); });
        if (n == "clear") return method(n, [o](Args&) { o.as<ListObj>().v.clear(); return none(); });
        if (n == "sort") return method(n, [this, o](Args& x) { o.as<ListObj>().v = in_order(o.as<ListObj>().v, x); return none(); });
        if (n.compare(0, 2, "__") == 0) throw Unsupported(n);
        return unset();
    }
    V dict_attribute(const V& o, const std::string& n) {
        auto pairs = [o] { std::vector<V> v; for (auto& [a, b] : o.as<DictObj>().items) v.push_back(list({a, b}, T::Tuple)); return v; };
        if (n == "items") return method(n, [pairs](Args&) { return list(pairs()); });
        if (n == "keys") return method(n, [o](Args&) { return list(items_of(o)); });
        if (n == "values") return method(n, [o](Args&) { std::vector<V> v; for (auto& [a, b] : o.as<DictObj>().items) v.push_back(b); return list(v); });
        if (n == "get") return method(n, [o](Args& x) { V* v = o.as<DictObj>().find(need(x, 0)); return v ? *v : x.a.size() > 1 ? x.a[1] : none(); });
        if (n == "setdefault") return method(n, [o](Args& x) { auto& d = o.as<DictObj>(); if (V* v = d.find(need(x, 0))) return *v; V v = x.a.size() > 1 ? x.a[1] : none(); d.set(x.a[0], v); return v; });
        if (n == "pop") return method(n, [o](Args& x) { auto& d = o.as<DictObj>(); if (V* v = d.find(need(x, 0))) { V r = *v; d.erase(x.a[0]); return r; } if (x.a.size() > 1) return x.a[1]; raise("KeyError", str_of(x.a[0], true)); });
        if (n == "update") return method(n, [o](Args& x) {
            auto& d = o.as<DictObj>();
            if (d.counts) {
                auto more = [&](const V& k, const V& v) { V* have = d.find(k); d.set(k, have ? binary(Op::Add, *have, v) : v); };
                if (!x.a.empty()) { if (x.a[0].t == T::Dict) for (auto& [a, b] : x.a[0].as<DictObj>().items) more(a, b); else for (auto& a : items_of(x.a[0])) more(a, integer(1)); }
                for (auto& [a, b] : x.k) more(str(a), b);
                return none();
            }
            if (!x.a.empty()) { if (x.a[0].t == T::Dict) { auto c = x.a[0].as<DictObj>().items; for (auto& [a, b] : c) d.set(a, b); } else for (auto& p : items_of(x.a[0])) { auto q = items_of(p); if (q.size() != 2) raise("ValueError", "dictionary update sequence"); d.set(q[0], q[1]); } }
            for (auto& [a, b] : x.k) d.set(str(a), b);
            return none();
        });
        if (n == "copy") return method(n, [o](Args&) { return object(T::Dict, std::make_shared<DictObj>(o.as<DictObj>())); });
        if (n == "clear") return method(n, [o](Args&) { o.as<DictObj>().items.clear(); o.as<DictObj>().index.clear(); return none(); });
        if (n == "most_common" && o.as<DictObj>().counts) return method(n, [pairs](Args& x) {
            auto v = pairs();
            std::stable_sort(v.begin(), v.end(), [](const V& a, const V& b) { return truth(compare(Op::Gt, a.as<ListObj>().v[1], b.as<ListObj>().v[1])); });
            if (!x.a.empty() && x.a[0].t != T::None) v.resize(std::min(v.size(), (size_t)std::max(0LL, to_index(x.a[0]))));
            return list(v);
        });
        if (n.compare(0, 2, "__") == 0) throw Unsupported(n);
        return unset();
    }
    V set_attribute(const V& o, const std::string& n) {
        if (n == "add") return method(n, [o](Args& x) { o.as<DictObj>().set(need(x, 0), none()); return none(); });
        if (n == "discard" || n == "remove") return method(n, [o, n](Args& x) { if (!o.as<DictObj>().erase(need(x, 0)) && n == "remove") raise("KeyError", str_of(x.a[0], true)); return none(); });
        if (n == "update") return method(n, [o](Args& x) { for (auto& a : x.a) for (auto& v : items_of(a)) o.as<DictObj>().set(v, none()); return none(); });
        if (n == "copy") return method(n, [o](Args&) { return object(T::Set, std::make_shared<DictObj>(o.as<DictObj>())); });
        for (auto& [m, op] : std::vector<std::pair<const char*, Op>>{{"union", Op::Or}, {"intersection", Op::And}, {"difference", Op::Sub}, {"symmetric_difference", Op::Xor}})
            if (n == m) { Op p = op; return method(n, [o, p](Args& x) { return binary(p, o, set_from(items_of(need(x, 0)))); }); }
        throw Unsupported("the method " + n + " of a set");
    }
    std::vector<V> in_order(std::vector<V> v, Args& x) {
        const V *key = x.key("key"), *rev = x.key("reverse");
        std::vector<std::pair<V, V>> k;
        for (auto& e : v) k.emplace_back(key && key->t != T::None ? invoke(*key, Args{{e}, {}}) : e, e);
        bool back = rev && truth(*rev);
        if (back) std::reverse(k.begin(), k.end());  // (equal ones keep their order)
        std::stable_sort(k.begin(), k.end(), [](auto& a, auto& b) { return truth(compare(Op::Lt, a.first, b.first)); });
        if (back) std::reverse(k.begin(), k.end());
        for (size_t j = 0; j < v.size(); ++j) v[j] = k[j].second;
        return v;
    }

    // ---------------------------------------------------------------- items
    static void bounds(const V& s, long long len, long long& from, long long& to, long long& step) {
        auto& x = s.as<SliceObj>();
        step = x.step.t == T::None ? 1 : to_index(x.step);
        if (step == 0) raise("ValueError", "slice step cannot be zero");
        auto put = [&](const V& e, long long other) {
            if (e.t == T::None) return other;
            long long k = to_index(e);
            if (k < 0) k += len;
            return step > 0 ? std::clamp(k, 0LL, len) : std::clamp(k, -1LL, len - 1);
        };
        from = put(x.from, step > 0 ? 0 : len - 1);
        to = put(x.to, step > 0 ? len : -1);
    }
    template <class C> static C cut(const C& v, const V& s) {
        long long a, b, st;
        bounds(s, (long long)v.size(), a, b, st);
        C out;
        for (long long k = a; st > 0 ? k < b : k > b; k += st) out.push_back(v[(size_t)k]);
        return out;
    }
    static size_t place(const V& i, size_t n, const char* what) {
        if (!i.integer() && i.t != T::Sym) raise("TypeError", std::string(what) + " indices must be integers or slices, not " + type_name(i));
        long long k = to_index(i);
        if (k < 0) k += (long long)n;
        if (k < 0 || k >= (long long)n) raise("IndexError", std::string(what) + " index out of range");
        return (size_t)k;
    }
    V item(const V& o, const V& i) {
        switch (o.t) {
            case T::List: case T::Tuple: { auto& v = o.as<ListObj>().v; if (i.t == T::Slice) return list(cut(v, i), o.t); return v[place(i, v.size(), "list")]; }
            case T::Str: { auto l = letters(text(o)); if (i.t == T::Slice) return str(joined(cut(l, i), "")); return str(l[place(i, l.size(), "string")]); }
            case T::Dict: {
                auto& d = o.as<DictObj>();
                if (V* v = d.find(i)) return *v;
                if (d.counts) return integer(0);
                if (d.make.t != T::None) { V v = invoke(d.make, {}); d.set(i, v); return v; }
                raise("KeyError", str_of(i, true));
            }
            case T::Range: {
                auto& r = o.as<RangeObj>();
                if (i.t == T::Slice) { long long a, b, s; bounds(i, r.size(), a, b, s); auto n = std::make_shared<RangeObj>(); n->from = r.from + a * r.step; n->to = r.from + b * r.step; n->step = r.step * s; return object(T::Range, n); }
                return integer(r.from + (long long)place(i, (size_t)r.size(), "range") * r.step);
            }
            case T::Arr: return array_item(o, i);
            case T::Sym:
                if (const V* v = fixed_value(o)) return item(*v, i);
                if (i.t == T::Slice) { if (const V* v = settled(o)) return item(*v, i); return array_item(array_of(o), i); }  // s.get_vertices()[::2]
                return symbol(sym_text(o) + "[" + text_of(i) + "]", true);
            case T::Mob: return mob_item(o, i);
            case T::Module: if (o.as<ModuleObj>().name == "config" || enum_names(o.as<ModuleObj>().name)) return attribute(o, text(i)); break;
            case T::Class:
                for (auto& m : o.as<ClassObj>().members) if (i.t == T::Str && text(m.as<InstObj>().attrs["name"]) == text(i)) return m;
                return o;  // list[int] in an annotation that is evaluated
            case T::Native: if (o.as<NativeObj>().type) return o; break;
            case T::Inst: if (const V* f = o.as<InstObj>().cls->find("__getitem__")) return invoke(bind(*f, o, o.as<InstObj>().cls.get()), Args{{i}, {}}); break;
            default: break;
        }
        raise("TypeError", "'" + type_name(o) + "' object is not subscriptable");
    }
    void set_item(const V& o, const V& i, const V& v) {
        switch (o.t) {
            case T::List: {
                auto& l = o.as<ListObj>().v;
                const V group = o.as<ListObj>().owner;
                if (group.t == T::Mob) {  // g.submobjects[0], g.submobjects[2] = ...: a change of the group, once the statement is over
                    if (!group.as<MobObj>().tracked) throw Unsupported("setting an item of the submobjects of this object");
                    if (i.t != T::Slice) {
                        auto it = std::find_if(lists_changed.begin(), lists_changed.end(), [&](auto& c) { return c.first.o == group.o; });
                        if (it == lists_changed.end()) it = lists_changed.insert(it, {group, list(l)});
                        it->second.as<ListObj>().v.at(place(i, l.size(), "list")) = v;
                        l[place(i, l.size(), "list")] = v;
                        return;
                    }
                }
                if (i.t != T::Slice) { l[place(i, l.size(), "list")] = v; return; }
                long long a, b, s;
                bounds(i, (long long)l.size(), a, b, s);
                if (s != 1) throw Unsupported("setting a slice with a step");
                auto n = items_of(v);
                l.erase(l.begin() + a, l.begin() + std::max(a, b));
                l.insert(l.begin() + a, n.begin(), n.end());
                list_changed(o);
                return;
            }
            case T::Dict: o.as<DictObj>().set(i, v); return;
            case T::Arr: array_set(o, i, v); array_changed(o); return;
            case T::Module: set_attribute(o, text(i), v); return;
            case T::Inst: if (const V* f = o.as<InstObj>().cls->find("__setitem__")) { invoke(bind(*f, o, o.as<InstObj>().cls.get()), Args{{i, v}, {}}); return; } break;
            case T::Mob: {  // VGroup.__setitem__: submobjects[key] = value, written as the insert and the remove that do the same
                auto& m = o.as<MobObj>();
                if (m.cls->manim == "VGroup" && set_members_of(o, i, v)) return;
                if (i.t != T::Int || v.t != T::Mob || m.cls->manim != "VGroup") break;
                long long n = length_of(o), k = i.i < 0 ? i.i + n : i.i;
                if (k < 0 || k >= n) raise("IndexError", "list assignment index out of range");
                if (m.tracked && std::any_of(m.members.begin(), m.members.end(), [&](const V& x) { return x.o == v.o; })) throw Unsupported("a member put into its group a second time");
                V old = m.tracked ? m.members[(size_t)k] : V();
                mob_call(o, "insert", Args{{integer(k), v}, {}});
                mob_call(o, "remove", Args{{m.tracked ? old : part(o, "", "[" + std::to_string(k + 1) + "]", false)}, {}});
                return;
            }
            default: break;
        }
        raise("TypeError", "'" + type_name(o) + "' object does not support item assignment");
    }

    // g.submobjects = [...], and items of it that were set: the members are taken out and put in again in the new order, once
    // the statement is over (a swap sets one after the other)
    std::vector<std::pair<V, V>> lists_changed;
    void members_set(const V& group, const std::vector<V>& to) {
        auto& m = group.as<MobObj>();
        for (auto& v : to) if (v.t != T::Mob) raise("TypeError", "submobjects must be mobjects");
        if (!now) { set_members(group, to); return; }
        std::vector<V> old = m.tracked ? m.members : all_items(group);
        if (!m.tracked) for (auto& v : to) if (v.as<MobObj>().text.rfind(m.text + "[", 0) == 0) throw Unsupported("members of a group in another order");
        if (!old.empty()) mob_call(group, "remove", Args{old, {}});
        if (!to.empty()) mob_call(group, "add", Args{to, {}});
    }
    void flush_lists() {
        auto l = std::move(lists_changed);
        lists_changed.clear();
        for (auto& [group, to] : l) members_set(group, to.as<ListObj>().v);
    }
    // b[i], b[j] = b[j], b[i] and b[0:2] = [...] on a VGroup whose members are known: all taken out and put in again in the new
    // order. Between the two halves of a swap one member is there twice: `half_set` keeps that list until the other half
    std::vector<std::pair<V, std::vector<V>>> half_set;
    bool set_members_of(const V& o, const V& i, const V& v) {
        auto& m = o.as<MobObj>();
        auto half = std::find_if(half_set.begin(), half_set.end(), [&](auto& h) { return h.first.o == o.o; });
        auto twice = [](const std::vector<V>& l) { for (size_t a = 0; a < l.size(); ++a) for (size_t b = 0; b < a; ++b) if (l[a].o == l[b].o) return true; return false; };
        if (!m.tracked) return false;
        V to = list(half != half_set.end() ? half->second : m.members);
        for (auto& x : i.t == T::Slice ? items_of(v) : std::vector<V>{v}) if (x.t != T::Mob) return false;
        set_item(to, i, v);
        auto l = to.as<ListObj>().v;
        if (twice(l)) { if (half != half_set.end()) half->second = l; else half_set.push_back({o, l}); return true; }
        if (half == half_set.end() && i.t != T::Slice) return false;  // (one other member: the insert and the remove)
        if (half != half_set.end()) half_set.erase(half);
        const auto old = m.members;
        if (!old.empty()) mob_call(o, "remove", Args{old, {}});
        if (!l.empty()) mob_call(o, "add", Args{l, {}});
        return true;
    }

    // ---------------------------------------------------------------- iterating
    static V iter_of(std::vector<V> v) { auto i = std::make_shared<IterObj>(); i->v = std::move(v); return object(T::Iter, i); }
    std::shared_ptr<IterObj> iterator(const V& v) {
        if (v.t == T::Iter) return std::static_pointer_cast<IterObj>(v.o);
        auto i = std::make_shared<IterObj>();
        if (v.t == T::List) {  // (the list may grow while it is gone through)
            auto l = std::static_pointer_cast<ListObj>(v.o);
            auto k = std::make_shared<size_t>(0);
            i->more = [l, k](V& out) { if (*k >= l->v.size()) return false; out = l->v[(*k)++]; return true; };
        } else i->v = all_items(v);
        return i;
    }
    bool any_order = false;  // the caller does not care about the order of a set
    std::vector<V> all_items(const V& v) {
        std::vector<V> out;
        switch (v.t) {
            case T::List: case T::Tuple: return v.as<ListObj>().v;
            case T::Iter: { V x; auto& i = v.as<IterObj>(); while (i.next(x)) { out.push_back(x); if (out.size() > 20000000) throw Unsupported("an iterator without an end"); } return out; }
            case T::Range: { auto& r = v.as<RangeObj>(); long long n = r.size(); if (n > 50000000) throw Unsupported("a very long range"); for (long long k = 0; k < n; ++k) out.push_back(integer(r.from + k * r.step)); return out; }
            case T::Str: for (auto& c : letters(text(v))) out.push_back(str(c)); return out;
            case T::Dict: for (auto& [a, b] : v.as<DictObj>().items) out.push_back(a); return out;
            case T::Set: {
                bool whole = true;
                for (auto& [a, b] : v.as<DictObj>().items) { out.push_back(a); whole &= a.integer(); }
                if (any_order) return out;
                // the order of a set is Python's own affair: small whole numbers come in ascending order, others nobody knows
                if (!whole && out.size() > 1) throw Unsupported("going through a set");
                std::sort(out.begin(), out.end(), [](const V& a, const V& b) { return a.i < b.i; });
                return out;
            }
            case T::Module:
                if (auto* e = enum_names(v.as<ModuleObj>().name)) { for (auto& n : *e) out.push_back(module_attribute(v, n)); return out; }
                break;
            case T::Arr: return array_rows(v);
            case T::Sym: {  // x, y, z = point; the rows of get_vertices() and its like: as many as the engine says
                if (const V* w = fixed_value(v)) return all_items(*w);
                const std::string& t = sym_text(v);
                long long n = point_list(t) || number_list(t) ? (long long)ask("len(" + t + ")", false) : 3;
                for (long long k = 0; k < n; ++k) out.push_back(symbol(t + "[" + std::to_string(k) + "]", true));
                return out;
            }
            case T::Mob: {
                auto& m = v.as<MobObj>();
                if (m.tracked && !m.members.empty()) return m.members;
                if (m.graph) {
                    for (const char* parts : {"vertices", "edges"}) for (auto& [key, p] : m.attrs[parts].as<DictObj>().items) out.push_back(p);
                    return out;
                }
                long long n = length(m.text);
                for (long long k = 0; k < n; ++k) out.push_back(part(v, "", "[" + std::to_string(k) + "]", false));
                return out;
            }
            case T::Class: if (!v.as<ClassObj>().members.empty()) return v.as<ClassObj>().members; break;
            case T::Inst: {
                auto& i = v.as<InstObj>();
                if (const V* f = i.cls->find("__iter__")) return all_items(invoke(bind(*f, v, i.cls.get()), {}));
                break;
            }
            default: break;
        }
        raise("TypeError", "'" + type_name(v) + "' object is not iterable");
    }
    // A value of the engine that is a list of points (its length is asked for): x.get_vertices(), one group of x.get_vertex_groups()
    static bool point_list(const std::string& t) {
        static const char* getters[] = {".get_vertices()", ".get_anchors()", ".get_start_anchors()", ".get_end_anchors()", ".get_all_points()",
                                        ".get_vertex_groups()", ".get_tick_range()"};
        auto ends = [&](const std::string& s, const std::string& e) { return s.size() >= e.size() && s.compare(s.size() - e.size(), e.size(), e) == 0; };
        for (const char* g : getters) if (ends(t, g)) return true;
        size_t open = t.rfind('[');  // x.get_vertex_groups()[1]
        return !t.empty() && t.back() == ']' && open != std::string::npos && ends(t.substr(0, open), ".get_vertex_groups()");
    }
    // x, y = ax.p2c(p): two or three numbers; r, theta = ax.point_to_polar(p)
    static bool number_list(const std::string& t) {
        if (t.empty() || t.back() != ')') return false;
        int depth = 0;
        size_t i = t.size();
        while (i-- > 0) { if (t[i] == ')') ++depth; else if (t[i] == '(' && --depth == 0) break; }
        if (depth != 0 || i >= t.size()) return false;
        for (const std::string g : {".p2c", ".point_to_coords", ".pt2pr", ".point_to_polar", ".i2gc", ".input_to_graph_coords"})
            if (i >= g.size() && t.compare(i - g.size(), g.size(), g) == 0) return true;
        return false;
    }
    long long length_of(const V& v) {
        switch (v.t) {
            case T::List: case T::Tuple: return (long long)v.as<ListObj>().v.size();
            case T::Dict: case T::Set: return (long long)v.as<DictObj>().items.size();
            case T::Str: return (long long)letter_count(text(v));
            case T::Range: return v.as<RangeObj>().size();
            case T::Arr: if (v.as<ArrObj>().shape.empty()) raise("TypeError", "len() of unsized object"); return v.as<ArrObj>().shape[0];
            case T::Mob: if (long long n = point_count(v.as<MobObj>().text); n >= 0) return n;  // len(part.points)
                { auto& m = v.as<MobObj>(); return !m.tracked || m.members.empty() ? length(m.text) : (long long)m.members.size(); }
            case T::Class: if (!v.as<ClassObj>().members.empty()) return (long long)v.as<ClassObj>().members.size(); break;
            case T::Inst: if (const V* f = v.as<InstObj>().cls->find("__len__")) return to_index(invoke(bind(*f, v, v.as<InstObj>().cls.get()), {})); break;
            case T::Sym: if (point_list(v.as<SymObj>().text) || number_list(v.as<SymObj>().text)) return (long long)ask("len(" + v.as<SymObj>().text + ")", false); break;
            case T::Module: if (auto* e = enum_names(v.as<ModuleObj>().name)) return (long long)e->size(); break;
            default: break;
        }
        raise("TypeError", "object of type '" + type_name(v) + "' has no len()");
    }

    // ============================================================================================ statements
    Flow run(const std::vector<NodeP>& body, const EnvP& e) {
        for (auto& s : body) { Flow f = exec(s, e); if (f != Flow::Next) return f; }
        return Flow::Next;
    }
    void assign(const NodeP& t, const V& v, const EnvP& e) {
        switch (t->k) {
            case K::Name: store(e, t->id, v); return;
            case K::Attr: set_attribute(eval(t->a[0], e), t->s, v); return;
            case K::Index: { V o = eval(t->a[0], e); set_item(o, eval(t->a[1], e), v); points_changed(t->a[0], o, e); return; }
            case K::Tuple: case K::List: spread(t->a, v, [&](const NodeP& x, const V& y) { assign(x, y, e); }); return;
            default: throw Unsupported("line " + std::to_string(t->line) + ": this assignment");
        }
    }
    Flow exec(const NodeP& p, const EnvP& e) {
        const Node& n = *p;
        step(n);
        switch (n.k) {
            case K::Expr: forget_group(eval(n.a[0], e)); return Flow::Next;
            case K::Assign: { V v = eval(n.b[0], e); for (auto& t : n.a) assign(t, v, e); if (!lists_changed.empty()) flush_lists(); return Flow::Next; }
            case K::AugAssign: augmented(n, e); return Flow::Next;
            case K::With: return with(n, e);
            case K::If: return run(truth(eval(n.a[0], e)) ? n.b : n.c, e);
            case K::While: {
                while (truth(eval(n.a[0], e))) {
                    step(n);
                    Flow f = run(n.b, e);
                    if (f == Flow::Break) return Flow::Next;
                    if (f == Flow::Return) return f;
                }
                return run(n.c, e);
            }
            case K::For: {
                auto it = iterator(eval(n.a[1], e));
                V x;
                while (it->next(x)) {
                    assign(n.a[0], x, e);
                    Flow f = run(n.b, e);
                    if (f == Flow::Break) return Flow::Next;
                    if (f == Flow::Return) return f;
                }
                return run(n.c, e);
            }
            case K::Def: {
                V f = function(p, e, n.s);
                for (size_t k = n.c.size(); k-- > 0;) f = invoke(eval(n.c[k], e), Args{{f}, {}});
                store(e, n.id, f);
                return Flow::Next;
            }
            case K::Class: make_class(n, e); return Flow::Next;
            case K::Return: returned = n.a.empty() ? none() : eval(n.a[0], e); return Flow::Return;
            case K::Import: case K::From: import(n, e); return Flow::Next;
            case K::Pass: return Flow::Next;
            case K::Break: return Flow::Break;
            case K::Continue: return Flow::Continue;
            case K::Global: case K::Nonlocal: for (auto& s : n.names) e->declared.emplace_back(name_id(s), n.k == K::Global ? 'g' : 'n'); return Flow::Next;
            case K::Del: for (auto& t : n.a) remove(t, e); return Flow::Next;
            case K::Assert: if (!truth(eval(n.a[0], e))) raise("AssertionError", n.a.size() > 1 ? str_of(eval(n.a[1], e)) : ""); return Flow::Next;
            case K::Raise: throw_value(n, e); return Flow::Next;
            case K::Try: return attempt(n, e);
            default: throw Unsupported("line " + std::to_string(n.line) + ": this statement");
        }
    }
    void augmented(const Node& n, const EnvP& e) {
        auto apply = [&](const V& a, const V& b) -> V {
            if (a.t == T::Arr && b.t != T::Sym) { array_inplace(n.op, a, b); array_changed(a); return a; }
            if (a.t == T::List && n.op == Op::Add) { auto s = items_of(b); auto& v = a.as<ListObj>().v; v.insert(v.end(), s.begin(), s.end()); return a; }
            if (a.t == T::Mob && a.as<MobObj>().tracker) {  // tracker += 1.5: increment_value; tracker *= 2: set_value (value_tracker.py)
                if (b.t == T::Mob) raise("ValueError", "Cannot increment ValueTracker by a Mobject. Please provide a scalar value.");
                if (n.op == Op::Add) return mob_call(a, "increment_value", Args{{b}, {}});
                if (n.op == Op::Sub) return mob_call(a, "increment_value", Args{{unary(Op::Neg, b)}, {}});
                return mob_call(a, "set_value", Args{{binary(n.op, value_call(a, "get_value", {}), b)}, {}});
            }
            if (a.t == T::Mob && (n.op == Op::Add || n.op == Op::Sub)) { Args x{{b}, {}}; return mob_call(a, n.op == Op::Add ? "add" : "remove", x); }
            if ((a.t == T::Set || a.t == T::Dict) && n.op != Op::MatMul) { a.as<DictObj>() = binary(n.op, a, b).as<DictObj>(); return a; }
            return binary(n.op, a, b);
        };
        const Node& t = *n.a[0];
        if (t.k == K::Name) {
            V* v = look(e, t.id);
            if (!v) raise("NameError", "name '" + t.s + "' is not defined");
            V a = *v;
            store(e, t.id, apply(a, eval(n.b[0], e)));
        } else if (t.k == K::Attr) {
            V o = eval(t.a[0], e), a = attribute(o, t.s);
            set_attribute(o, t.s, apply(a, eval(n.b[0], e)));
        } else if (t.k == K::Index) {
            V o = eval(t.a[0], e), i = eval(t.a[1], e), a = item(o, i);
            set_item(o, i, apply(a, eval(n.b[0], e)));
            points_changed(t.a[0], o, e);
        } else throw Unsupported("this assignment");
    }
    void points_changed(const NodeP& t, const V& o, const EnvP& e) {  // m.points[:, 1] += 1: the array is the mobject's own
        if (t->k != K::Attr || t->s != "points" || o.t != T::Arr) return;
        if (V m = eval(t->a[0], e); m.t == T::Mob) set_attribute(m, "points", o);
    }
    void remove(const NodeP& t, const EnvP& e) {
        if (t->k == K::Name) {
            if (e->global) { if (!e->g.erase(t->id)) raise("NameError", t->s); return; }
            for (size_t k = 0; k < e->vars.size(); ++k) if (e->vars[k].first == t->id) { e->vars.erase(e->vars.begin() + (long long)k); return; }
            raise("NameError", t->s);
        }
        if (t->k != K::Index) throw Unsupported("this del");
        V o = eval(t->a[0], e), i = eval(t->a[1], e);
        if (o.t == T::Dict) { if (!o.as<DictObj>().erase(i)) raise("KeyError", str_of(i, true)); return; }
        if (o.t != T::List) throw Unsupported("this del");
        auto& l = o.as<ListObj>().v;
        if (i.t != T::Slice) { l.erase(l.begin() + (long long)place(i, l.size(), "list")); list_changed(o); return; }
        long long a, b, s;
        bounds(i, (long long)l.size(), a, b, s);
        if (s != 1) throw Unsupported("this del");
        if (b > a) l.erase(l.begin() + a, l.begin() + b);
        list_changed(o);
    }
    void throw_value(const Node& n, const EnvP& e) {
        if (n.a.empty()) { if (handling.empty()) raise("RuntimeError", "No active exception to reraise"); throw PyError(handling.back()); }
        V v = eval(n.a[0], e);
        if (v.t == T::Class) v = invoke(v, {});
        if (v.t != T::Inst || v.as<InstObj>().cls->kind != 'e') raise("TypeError", "exceptions must derive from BaseException");
        throw PyError{v.as<InstObj>().cls->name, str_of(v), v};
    }
    Flow attempt(const Node& n, const EnvP& e) {
        auto last = [&](Flow f) { if (n.d.empty()) return f; V keep = returned; Flow g = run(n.d, e); if (g != Flow::Next) return g; returned = keep; return f; };
        Flow f = Flow::Next;
        try {
            f = run(n.b, e);
            if (f == Flow::Next) f = run(n.c, e);  // (an error in `else` is not one of the handlers' in Python; rare enough)
        } catch (PyError& x) {
            PyError err = x;
            auto it = errors.find(err.type);
            ClassP cls = err.value.t == T::Inst ? err.value.as<InstObj>().cls : it != errors.end() ? it->second : errors["Exception"];
            const Node* use = nullptr;
            for (auto& h : n.a) {
                if (h->a.empty()) { use = h.get(); break; }
                V t = eval(h->a[0], e);
                for (auto& c : t.t == T::Tuple ? t.as<ListObj>().v : std::vector<V>{t}) if (c.t == T::Class && cls->is(&c.as<ClassObj>())) use = h.get();
                if (use) break;
            }
            if (!use) { last(Flow::Next); throw err; }
            if (err.value.t != T::Inst) { auto o = std::make_shared<InstObj>(); o->cls = cls; o->attrs["args"] = list({str(err.text)}, T::Tuple); err.value = object(T::Inst, o); }
            if (!use->s.empty()) store(e, use->id, err.value);
            handling.push_back(err);
            try { f = run(use->b, e); } catch (...) { handling.pop_back(); last(Flow::Next); throw; }
            handling.pop_back();
        }
        return last(f);
    }
    void make_named_tuple(const Node& n, const EnvP& e) {  // class P(NamedTuple): x: float; y: float = 0
        auto in = make_env(e);
        in->cls = true;
        run(n.b, in);
        std::vector<V> fields, defaults;
        for (auto& s : n.b) if (!s->names.empty() && (s->k == K::Assign || s->k == K::Pass)) {
            fields.push_back(str(s->names[0]));
            if (const V* d = in->own(name_id(s->names[0]))) defaults.push_back(*d);
        }
        if (in->vars.size() > defaults.size()) throw Unsupported("a NamedTuple with methods");
        store(e, n.id, invoke(attribute(module("collections"), "namedtuple"), Args{{str(n.s), list(fields)}, {{"defaults", list(defaults)}}}));
    }
    void make_class(const Node& n, const EnvP& e) {
        auto c = std::make_shared<ClassObj>();
        c->name = n.s;
        c->own = true;
        for (auto& b : n.a) {
            V v = eval(b, e);
            if (v.t == T::Class) c->bases.push_back(std::static_pointer_cast<ClassObj>(v.o));
            else if (v.t == T::Native && v.as<NativeObj>().name == "NamedTuple" && n.a.size() == 1) { make_named_tuple(n, e); return; }
            else throw Unsupported("a class made from " + type_name(v));
        }
        if (c->bases.empty()) c->bases.push_back(plain);
        // the order in which the bases are searched (C3)
        std::vector<std::vector<ClassP>> todo;
        for (auto& b : c->bases) todo.push_back(b->mro);
        todo.push_back(c->bases);
        c->mro.push_back(c);
        for (;;) {
            todo.erase(std::remove_if(todo.begin(), todo.end(), [](auto& l) { return l.empty(); }), todo.end());
            if (todo.empty()) break;
            ClassP next;
            for (auto& l : todo) {
                bool later = false;
                for (auto& o : todo) for (size_t k = 1; k < o.size(); ++k) later |= o[k] == l[0];
                if (!later) { next = l[0]; break; }
            }
            if (!next) raise("TypeError", "Cannot create a consistent method resolution order (MRO)");
            c->mro.push_back(next);
            for (auto& l : todo) if (l[0] == next) l.erase(l.begin());
        }
        for (auto& m : c->mro) if (m->kind && !c->kind) { c->kind = m->kind; c->manim = m->manim; }
        auto in = make_env(e);
        in->cls = true;
        run(n.b, in);
        for (auto& [id, v] : in->vars) {
            if (v.t == T::Func && v.as<FuncObj>().def->k == K::Def && !v.as<FuncObj>().owner) v.as<FuncObj>().owner = c.get();
            c->dict[id_name(id)] = v;
        }
        for (auto& s : n.b) if (!s->names.empty() && (s->k == K::Assign || s->k == K::Pass)) c->fields.push_back(s->names[0]);
        kept.push_back(c);
        V v = object(T::Class, c);
        if (enum_class && c->is(enum_class.get())) {
            long long last = 0;
            for (auto& [id, x] : in->vars) {
                const std::string& name = id_name(id);
                if (x.t == T::Func || name[0] == '_') continue;
                if (c->find("__init__")) throw Unsupported("an Enum with an __init__");
                V value = x.t == T::Native && x.as<NativeObj>().name == "enum.auto" ? integer(last + 1) : x;
                if (value.integer()) last = value.i;
                auto same_value = std::find_if(c->members.begin(), c->members.end(), [&](const V& m) { return same(m.as<InstObj>().attrs["value"], value); });
                if (same_value != c->members.end()) { c->dict[name] = *same_value; continue; }  // another name for it
                auto m = std::make_shared<InstObj>();
                m->cls = c;
                m->attrs["name"] = str(name);
                m->attrs["value"] = value;
                c->members.push_back(object(T::Inst, m));
                c->dict[name] = c->members.back();
            }
        }
        for (size_t k = n.c.size(); k-- > 0;) v = invoke(eval(n.c[k], e), Args{{v}, {}});
        store(e, n.id, v);
        if (e->global && c->kind == 's') scenes.push_back(c);
    }
    std::vector<ClassP> kept, scenes;
    ClassP enum_class;

    V module(const std::string& name) {
        for (const char* part : {"manim.animation", "manim.mobject", "manim.scene", "manim.camera"})  // from manim.animation.movement import ComplexHomotopy
            if (name.rfind(part, 0) == 0) return module("manim");
        static const std::map<std::string, std::string> same_as{{"manim.utils", "manim"}, {"manim.utils.color", "manim"}, {"manim.utils.rate_functions", "manim"}, {"manim.utils.paths", "manim"}, {"manim.constants", "manim"}};
        auto it = same_as.find(name);
        static const std::set<std::string> of_utils{"space_ops", "bezier", "paths", "simple_functions", "iterables", "color.core", "color.manim_colors"};
        const std::string n = it != same_as.end() ? it->second : name.rfind("manim.utils.", 0) == 0 && of_utils.count(name.substr(12)) ? "manim" : name;
        auto have = modules.find(n);
        if (have != modules.end()) return have->second;
        auto m = std::make_shared<ModuleObj>();
        m->name = n;
        V v = object(T::Module, m);
        if (n == "numpy") v = manim["np"];
        else if (n == "numpy.linalg") v = attribute(manim["np"], "linalg");
        else if (n == "math" || n == "cmath") { if (n == "math") make_math(m->attrs); }
        else if (n == "itertools") make_itertools(m->attrs);
        else if (n == "numpy.random") v = attribute(manim["np"], "random");
        else if (n == "random") {
            m->attrs = random_methods(random);
            m->attrs["Random"] = native("Random", [](Args& x) {
                auto o = std::make_shared<ModuleObj>();
                o->name = "random.Random";
                o->attrs = random_methods(python_random(x.a.empty() ? none() : x.a[0]));
                return object(T::Module, o);
            });
        }
        else if (n == "collections") make_collections(m->attrs);
        else if (n == "enum") {
            enum_class = std::make_shared<ClassObj>();
            enum_class->name = "Enum";
            enum_class->mro = {enum_class, plain};
            enum_class->bases = {plain};
            m->attrs["Enum"] = object(T::Class, enum_class);
            m->attrs["auto"] = native("auto", [](Args&) { return native("enum.auto", [](Args&) { return none(); }); });
            m->attrs["unique"] = native("unique", [](Args& x) { return need(x, 0); });
        } else if (n == "dataclasses") {
            m->attrs["dataclass"] = native("dataclass", [](Args& x) {
                auto mark = [](Args& y) { if (need(y, 0).t != T::Class) throw Unsupported("dataclass of this"); y.a[0].as<ClassObj>().data = true; return y.a[0]; };
                for (auto& [k, val] : x.k) if (k == "order" && truth(val)) throw Unsupported("dataclass(order=True)");
                return x.a.empty() ? native("dataclass", mark) : mark(x);
            });
            m->attrs["field"] = native("field", [this](Args& x) {
                const V *d = x.key("default"), *f = x.key("default_factory");
                if ((!d && !f) || x.k.size() > 1) throw Unsupported("this dataclasses.field");
                V keep = d ? *d : *f;
                const bool make = !d;
                return native("dataclasses.field", [this, keep, make](Args&) { return make ? invoke(keep, {}) : keep; });
            });
        }
        else if (n == "functools") {
            m->attrs["wraps"] = native("wraps", [](Args& x) { need(x, 0); return native("wraps", [](Args& y) { return need(y, 0); }); });
            m->attrs["cached_property"] = native("cached_property", [](Args& x) {
                if (x.a.size() != 1 || x.a[0].t != T::Func) throw Unsupported("this decorator");
                auto f = std::make_shared<FuncObj>(x.a[0].as<FuncObj>());
                f->wrap = 'k';
                return object(T::Func, f);
            });
            m->attrs["partial"] = native("partial", [this](Args& x) {
                V f = need(x, 0);
                Args first{std::vector<V>(x.a.begin() + 1, x.a.end()), x.k};
                V made = native("partial", [this, f, first](Args& y) {
                    Args all = first;
                    all.a.insert(all.a.end(), y.a.begin(), y.a.end());
                    for (auto& [k, val] : y.k) { bool set = false; for (auto& [j, w] : all.k) if (j == k) { w = val; set = true; } if (!set) all.k.emplace_back(k, val); }
                    return invoke(f, all);
                });
                if (first.k.empty()) { made.as<NativeObj>().made_of = first.a; made.as<NativeObj>().made_of.insert(made.as<NativeObj>().made_of.begin(), f); }
                return made;
            });
            m->attrs["reduce"] = native("reduce", [this](Args& x) {
                auto v2 = items_of(need(x, 1));
                size_t k = 0;
                if (x.a.size() < 3 && v2.empty()) raise("TypeError", "reduce() of empty iterable with no initial value");
                V r = x.a.size() > 2 ? x.a[2] : v2[k++];
                for (; k < v2.size(); ++k) r = invoke(x.a[0], Args{{r, v2[k]}, {}});
                return r;
            });
            m->attrs["lru_cache"] = m->attrs["cache"] = native("lru_cache", [](Args& x) { if (x.a.size() == 1 && x.a[0].t == T::Func) return x.a[0]; return native("lru_cache", [](Args& y) { return need(y, 0); }); });
        } else if (n == "time") {  // (a clock says nothing about a scene: it stands still)
            for (auto t : {"time", "perf_counter", "monotonic", "process_time"}) m->attrs[t] = native(t, [](Args&) { return real(0); });
            m->attrs["sleep"] = native("sleep", [](Args&) { return none(); });
        } else if (n == "shutil") m->attrs["which"] = native("which", [](Args& x) { if (x.a.size() != 1 || !x.k.empty()) throw Unsupported("shutil.which"); return which(text(x.a[0])); });
        else if (n == "contextlib") m->attrs["contextmanager"] = native("contextmanager", [](Args& x) { return need(x, 0); });
        else if (n == "copy") {
            m->attrs["copy"] = native("copy", [](Args& x) { return copied(need(x, 0), false); });
            m->attrs["deepcopy"] = native("deepcopy", [](Args& x) { return copied(need(x, 0), true); });
        } else if (n == "typing" || n == "__future__" || n == "collections.abc") {
            for (auto t : {"Any", "Callable", "Dict", "Iterable", "Iterator", "List", "Literal", "Optional", "Sequence", "Set", "Tuple", "Type", "Union", "Final", "annotations",
                           "ClassVar", "Generator", "Mapping", "MutableMapping", "Collection", "Hashable", "NoReturn", "Self", "TypeAlias", "Annotated"})
                m->attrs[t] = native(t, [](Args&) -> V { throw Unsupported("typing"); }, true);
            m->attrs["NamedTuple"] = native("NamedTuple", [](Args&) -> V { throw Unsupported("typing.NamedTuple()"); }, true);
        }
        return modules[n] = v;  // (another one is there under its name; using it ends the run)
    }
    std::map<std::string, V> modules;
    static V copied(const V& v, bool deep) {
        auto in = [&](const V& x) { return deep ? copied(x, true) : x; };
        switch (v.t) {
            case T::List: { std::vector<V> o; for (auto& x : v.as<ListObj>().v) o.push_back(in(x)); return list(o); }
            case T::Tuple: { std::vector<V> o; for (auto& x : v.as<ListObj>().v) o.push_back(in(x)); return list(o, T::Tuple); }
            case T::Dict: { V d = dict(); for (auto& [a, b] : v.as<DictObj>().items) d.as<DictObj>().set(a, in(b)); return d; }
            case T::Arr: { Args x; return array_attr(v, "copy").as<NativeObj>().f(x); }
            case T::None: case T::Bool: case T::Int: case T::Float: case T::Str: return v;
            default: throw Unsupported("copy of " + type_name(v));
        }
    }
    static V which(const std::string& name) {
        const char* p = std::getenv("PATH");
        std::string all = p ? p : "";
#ifdef _WIN32
        const char sep = ';';
        const std::vector<std::string> ends{".exe", ".com", ".bat", ".cmd"};
#else
        const char sep = ':';
        const std::vector<std::string> ends{""};
#endif
        std::error_code ec;
        for (size_t a = 0; a <= all.size();) {
            size_t b = std::min(all.size(), all.find(sep, a));
            if (b > a) for (auto& x : ends) { fs::path f = fs::u8path(all.substr(a, b - a)) / fs::u8path(name + x); if (fs::is_regular_file(f, ec)) return str(f.u8string()); }
            a = b + 1;
        }
        return none();
    }
    void import(const Node& n, const EnvP& e) {
        if (n.k == K::Import) {
            for (size_t k = 0; k < n.names.size(); k += 3) {
                const std::string &m = n.names[k], &as = n.names[k + 1];
                bool dotted = m.find('.') != std::string::npos && n.names[k + 2].empty();
                store(e, name_id(as), module(dotted ? as : m));
            }
            return;
        }
        if (!n.s.empty() && n.s[0] == '.') throw Unsupported("a relative import");
        V m = module(n.s);
        bool is_manim = m.as<ModuleObj>().name == "manim";
        if (n.names[0] == "*") {
            if (n.s.rfind("manim.opengl", 0) == 0) return;  // (the OpenGL renderer's names: the gallery's scripts import them without need)
            if (is_manim) { for (auto& [k, v] : manim) store(e, name_id(k), v); return; }
            if (m.as<ModuleObj>().name == "math") { for (auto& [k, v] : m.as<ModuleObj>().attrs) store(e, name_id(k), v); return; }
            throw Unsupported("from " + n.s + " import *");
        }
        for (size_t k = 0; k < n.names.size(); k += 2) {
            V v;
            static const std::set<std::string> parts{"space_ops", "bezier", "paths", "simple_functions", "iterables", "color"};
            if (n.s == "manim.utils" && parts.count(n.names[k])) v = m;
            else if (is_manim) { const V* f = of_manim(n.names[k]); if (!f) f = from_manim(n.names[k]); if (!f) raise("ImportError", "cannot import name '" + n.names[k] + "' from 'manim'"); v = *f; }
            else {
                auto& a = m.as<ModuleObj>().attrs;
                auto it = a.find(n.names[k]);
                if (it != a.end()) v = it->second;
                else if (const V* f = from_library(n.s, n.names[k])) v = *f;
                else { auto u = std::make_shared<ModuleObj>(); u->name = n.s + "." + n.names[k]; v = object(T::Module, u); }  // (as long as nobody uses it)
            }
            store(e, name_id(n.names[k + 1]), v);
        }
    }

    // ============================================================================================ writing values
    std::string text_of(const V& v) {
        switch (v.t) {
            case T::Mob: return v.as<MobObj>().text;
            case T::Sym: return sym_text(v);
            case T::Anim: return v.as<AnimObj>().text;
            case T::Builder: return v.as<BuilderObj>().text;
            case T::Named: return v.as<NamedObj>().text;
            case T::None: return "None";
            case T::Bool: return v.i ? "True" : "False";
            case T::Int: return std::to_string(v.i);
            // (every digit in a statement: a range up to PI must not end before its last tick; ten in the rows of a table)
            case T::Float: return (recording && !symbolic) || !std::isfinite(v.f) ? num(v.f) : float_repr(v.f);
            case T::Str: {
                auto& s = v.as<StrObj>();
                if (s.color) return s.text;
                if (s.s.find('\\') != std::string::npos && s.s.find('"') == std::string::npos && s.s.find('\n') == std::string::npos && s.s.back() != '\\') return "r\"" + s.s + "\"";
                return json_text(s.s);
            }
            case T::Arr: if (v.as<ArrObj>().shape.empty()) return text_of(array_list(v)); return "[" + texts(array_rows(v)) + "]";
            case T::Tuple: if (graph_text) return key_text(v); [[fallthrough]];
            case T::List:
                return "[" + texts(v.as<ListObj>().v) + "]";
            case T::Set: case T::Range: return "[" + texts(all_items(v)) + "]";
            case T::Dict: {
                std::string s;
                for (auto& [a, b] : v.as<DictObj>().items) s += (s.empty() ? "" : ", ") + key_text(a) + ": " + text_of(b);
                return "{" + s + "}";
            }
            case T::Class: if (v.as<ClassObj>().kind == 'm' || v.as<ClassObj>().kind == 'a') return v.as<ClassObj>().manim; throw Unsupported("a class of the script as a value");
            case T::Func: case T::Native: return function_text(v);
            case T::Inst: if (numbers_ok && v.as<InstObj>().cls->find("__call__")) return function_text(v); if (v.as<InstObj>().cls->find("__call__")) return function_text(attribute(v, "__call__")); raise("TypeError", "cannot write a " + type_name(v) + " into the flattened script");
            case T::Module: {
                auto& o = v.as<ModuleObj>();
                if (o.name != "TexTemplate") throw Unsupported(o.name);
                TexTemplate t;
                for (auto& [n, to] : tex_fields(t)) *to = text(o.attrs[n]);
                return tex_template_expression(t);
            }
            default: raise("TypeError", "cannot write a " + type_name(v) + " into the flattened script");
        }
    }
    std::string key_text(const V& v) {  // the key of a dict or of g[...]: a tuple (the edge or a vertex of a graph) stays a tuple
        if (v.t != T::Tuple) return text_of(v);
        std::string s;
        for (auto& x : v.as<ListObj>().v) s += (s.empty() ? "" : ", ") + key_text(x);
        return "(" + s + (v.as<ListObj>().v.size() == 1 ? ",)" : ")");
    }
    std::string texts(const std::vector<V>& v) {
        std::string s;
        for (size_t k = 0; k < v.size(); ++k) { if (k) s += ", "; s += text_of(v[k]); }
        return s;
    }
    std::string bare(const V& v) {
        std::string t = text_of(v);
        if (v.t != T::Sym || t.size() < 2 || t[0] != '(' || t.back() != ')') return t;
        int d = 0;
        for (size_t k = 0; k < t.size(); ++k) { d += t[k] == '('; d -= t[k] == ')'; if (d == 0 && k + 1 < t.size()) return t; }
        return t.substr(1, t.size() - 2);
    }
    // A TexTemplate is a module with its fields: what is written into the flattened script is TexTemplate(field="...", ...)
    static std::vector<std::pair<std::string, std::string*>> tex_fields(TexTemplate& t) {
        return {{"tex_compiler", &t.tex_compiler}, {"output_format", &t.output_format}, {"documentclass", &t.documentclass}, {"preamble", &t.preamble},
                {"placeholder_text", &t.placeholder_text}, {"post_doc_commands", &t.post_doc_commands}};
    }
    void template_changed(const V& t) { if (auto it = config.find("tex_template"); it != config.end() && it->second.o == t.o) set_attribute(manim["config"], "tex_template", t); }
    V tex_template(TexTemplate t) {
        auto o = std::make_shared<ModuleObj>();
        o->name = "TexTemplate";
        for (auto& [n, from] : tex_fields(t)) o->attrs[n] = str(*from);
        o->attrs["description"] = str("");
        return object(T::Module, o);
    }
    V template_method(const V& t, const std::string& n) {
        return method(n, [this, t, n](Args& x) {
            auto& m = t.as<ModuleObj>();
            if (n == "copy") {
                TexTemplate c;
                for (auto& [f, to] : tex_fields(c)) *to = text(m.attrs[f]);
                return tex_template(c);
            }
            const V *txt = x.get(0, "txt"), *front = n == "add_to_preamble" ? x.get(1, "prepend") : nullptr;
            if (!txt) raise("TypeError", n + "() missing 1 required positional argument: 'txt'");
            V& p = m.attrs[n == "add_to_preamble" ? "preamble" : "post_doc_commands"];
            p = str(n == "add_to_document" ? text(p) + text(*txt) : front && truth(*front) ? text(*txt) + "\n" + text(p) : text(p) + "\n" + text(*txt));
            template_changed(t);
            return t;
        });
    }
    // An argument that is one number, or one place, in all its digits: a picture as wide as the frame ends on the last pixel with
    // 14.222222222222221 and one before it with 14.22222222. (Lists of points and tables keep ten digits.)
    std::string argument(const V& v) {
        if (v.t == T::Float && std::isfinite(v.f)) return float_repr(v.f);
        if (v.t == T::Arr && v.as<ArrObj>().shape.size() == 1 && v.as<ArrObj>().shape[0] <= 3) {
            std::string s;
            for (auto& x : array_rows(v)) s += (s.empty() ? "" : ", ") + (x.t == T::Float && std::isfinite(x.f) ? float_repr(x.f) : text_of(x));
            return "[" + s + "]";
        }
        return bare(v);
    }
    std::string args_text(const std::vector<V>& a, const Kwargs& k = {}) {
        std::string s;
        for (auto& v : a) s += (s.empty() ? "" : ", ") + argument(v);
        for (auto& [n, v] : k) {
            struct Back { bool& b; bool old; ~Back() { b = old; } } back{numbers_ok, numbers_ok};
            numbers_ok |= n == "rate_func";
            s += (s.empty() ? "" : ", ") + n + "=" + (n == "run_time" || n == "duration" ? timed(v) : argument(v));
        }
        return s;
    }
    std::string timed(const V& v) { return v.t == T::Float ? time_num(v.f) : bare(v); }
    std::string timed_args(const Args& x) {  // of wait() and Wait(): the first one is the duration
        std::string rest = args_text({}, x.k), s;
        for (size_t k = 0; k < x.a.size(); ++k) s += (k ? ", " : "") + (k ? bare(x.a[k]) : timed(x.a[k]));
        return s + (s.empty() || rest.empty() ? "" : ", ") + rest;
    }
    std::string args_text(const Args& x) { return args_text(x.a, x.k); }
    std::string numbers_text(const Args& x) {  // of a mobject: a function in it is one of numbers
        struct Back { bool& b; bool old; ~Back() { b = old; } } back{numbers_ok, numbers_ok};
        numbers_ok = true;
        return args_text(x.a, x.k);
    }

    static std::vector<const Param*> open_params(const FuncObj& f) {  // without `self`
        std::vector<const Param*> out;
        for (auto& p : f.def->params) out.push_back(&p);
        if (f.self.t != T::Unset && !out.empty()) out.erase(out.begin());
        return out;
    }
    bool takes_dt(const V& f) {
        if (f.t == T::Named) return true;
        if (f.t == T::Native && f.as<NativeObj>().name == "redraw") return false;
        if (f.t != T::Func) throw Unsupported("an updater that is not a function of the script");
        int n = 0;
        for (auto p : open_params(f.as<FuncObj>())) { if (p->name == "dt") return true; n += !p->fallback; }  // (def f(m, dt=0) gets it too)
        return n >= 2;
    }
    std::string function_written(const V& v) {
        if (v.t == T::Native) {
            auto& f = v.as<NativeObj>();
            if (f.name == "ManimColor" || f.name == "HSV" || f.name == "RGBA") return f.name;
            if (f.made_of.size() == 1) return function_text(f.made_of[0]);
            if (f.made_of.size() > 1) {  // partial(f, 2): lambda x: f(2, x)
                std::string s = "lambda x: (" + function_text(f.made_of[0]) + ")(";
                for (size_t k = 1; k < f.made_of.size(); ++k) s += text_of(f.made_of[k]) + ", ";
                return s + "x)";
            }
            auto& np = manim["np"].as<ModuleObj>().attrs;
            auto it = np.find(f.name);
            if (it != np.end() && it->second.o == v.o) return "lambda x: np." + f.name + "(x)";
            if (auto u = manim.find(f.name); u != manim.end() && u->second.o == v.o) return f.name;
            auto& mt = module("math").as<ModuleObj>().attrs;
            if (auto m = mt.find(f.name); m != mt.end() && m->second.o == v.o) return "lambda x: math." + f.name + "(x)";
            if (f.name.rfind("poly1d(", 0) == 0) return "lambda x: np.polyval(" + f.name.substr(7) + ", x)";
            throw Unsupported("the function " + f.name + " as a value");
        }
        if (auto k = kept_functions.find(v.o.get()); k != kept_functions.end()) return k->second.first;
        auto& f = v.as<FuncObj>();
        std::string body;
        if (f.def->k == K::Def && utils_env && f.env == utils_env) return f.name;
        struct Busy { std::vector<const Node*>& v; bool on; ~Busy() { if (on) v.pop_back(); } } busy{being_written, f.def->k == K::Lambda};
        if (busy.on) {
            if (std::find(being_written.begin(), being_written.end(), f.def.get()) != being_written.end()) { busy.on = false; throw Unsupported("a lambda that calls itself"); }
            being_written.push_back(f.def.get());
        }
        if (f.def->k == K::Lambda) {
            const Node& n = *f.def;
            if (n.end <= n.begin) throw Unsupported("a lambda in an f-string");
            std::string s = source.substr(n.begin, n.end - n.begin);
            s = s.substr(s.find("lambda"));  // (it may have been written in brackets)
            int d = 0;
            for (size_t k = 0; k < s.size(); ++k) {
                if (s[k] == '"' || s[k] == '\'') { char q = s[k]; for (++k; k < s.size() && s[k] != q; ++k) if (s[k] == '\\') ++k; continue; }
                if (std::strchr("([{", s[k])) ++d;
                else if (std::strchr(")]}", s[k]) && d-- == 0) { s.resize(k); break; }
            }
            bool gap = false;
            for (char c : s) { if (std::isspace((unsigned char)c)) { gap = true; continue; } if (gap && !body.empty()) body += ' '; gap = false; body += c; }
            if (!f.fallbacks.empty()) {  // lambda x, i=i: the value it had when the lambda was made
                size_t colon = std::string::npos;
                for (size_t k = 0, deep = 0; k < body.size() && colon == std::string::npos; ++k) {
                    if (std::strchr("([{", body[k])) ++deep;
                    else if (std::strchr(")]}", body[k])) --deep;
                    else if (body[k] == ':' && !deep) colon = k;
                }
                std::string ps = params_text(f);
                if (!ps.empty() && colon != std::string::npos && ps.find('=') != std::string::npos) return "lambda " + ps + with_values(f, body.substr(colon));
            }
        } else {
            const bool itself = uses_name(f.def->b, f.def->id) && !calls_only;  // (it calls itself: it needs its name)
            if (!itself) body = statements_as_lambda(f);
            if (body.empty() && !calls_only) {
                std::string ps = params_text(f);
                NodeP value;
                try { value = ps.empty() || itself ? nullptr : function_value(f); } catch (PyError&) {} catch (Unsupported&) {}
                if (value) return "lambda " + ps + ": " + with_values(f, unparse(value));
                try { if (!ps.empty()) return written_out(f, ps); } catch (Unsupported&) {}
            }
            if (body.empty()) body = branches_as_lambda(f);
            if (body.empty()) raise("TypeError", "the function " + f.name + " has statements that cannot be one expression (if, for, ...)");
        }
        return with_defaults(f, body);
    }
    // lambda t, n=k: ...: the defaults have the values they got where the function was made
    std::string with_defaults(const FuncObj& f, const std::string& text) {
        auto& ps = f.def->params;
        bool any = false;
        for (size_t k = 0; k < ps.size() && k < f.fallbacks.size(); ++k) {
            if (ps[k].kind != Param::Plain) return with_values(f, text);
            any = any || f.fallbacks[k].t != T::Unset;
        }
        size_t colon = 6;
        for (int d = 0; colon < text.size() && (d || text[colon] != ':'); ++colon) d += std::strchr("([{", text[colon]) ? 1 : std::strchr(")]}", text[colon]) ? -1 : 0;
        if (!any || colon >= text.size()) return with_values(f, text);
        std::string head;
        try {
            for (size_t k = f.self.t != T::Unset ? 1 : 0; k < ps.size(); ++k)
                head += (head.empty() ? "" : ", ") + ps[k].name + (f.fallbacks[k].t != T::Unset ? "=" + text_of(f.fallbacks[k]) : "");
        } catch (PyError&) { return with_values(f, text); }
        return "lambda " + head + with_values(f, text.substr(colon));
    }
    // A function with `while`, lists it fills, `try`: its source, run by exec() where it is called (Python and run_lambda do that).
    // lambda x: (lambda d: (exec('def f(x): ...', d), d['f'](x))[1])({'np': np, 'math': math})
    std::string written_out(const FuncObj& f, const std::string& ps) {
        struct Busy { std::vector<const Node*>& v; ~Busy() { v.pop_back(); } };
        if (std::find(being_written.begin(), being_written.end(), f.def.get()) != being_written.end()) throw Unsupported("functions that call each other");
        being_written.push_back(f.def.get());
        Busy done{being_written};
        std::string names;
        for (auto p : open_params(f)) names += (names.empty() ? "" : ", ") + p->name;
        std::vector<NodeP> st = f.def->b;
        if (!st.empty() && st[0]->k == K::Expr && st[0]->a[0]->k == K::Str) st.erase(st.begin());
        if (!returns_somewhere(st)) throw Unsupported("a function without a value");
        const std::string body = "def " + f.name + "(" + names + "):\n" + with_values(f, unparse_statements(st, 1));
        if (body.size() > 20000) throw Unsupported("a very long function");
        return "lambda " + ps + ": (lambda d: (exec(" + str_repr(body) + ", d), d['" + f.name + "'](" + names + "))[1])({'np': np, 'math': math})";
    }
    static bool returns_somewhere(const std::vector<NodeP>& st) {
        for (auto& s : st) {
            if (s->k == K::Return && !s->a.empty()) return true;
            for (auto* l : {&s->b, &s->c, &s->d}) if (s->k != K::Def && s->k != K::Expr && s->k != K::Assign && s->k != K::AugAssign && returns_somewhere(*l)) return true;
            if (s->k == K::Try) for (auto& h : s->a) if (returns_somewhere(h->b)) return true;
        }
        return false;
    }
    std::vector<const Node*> being_written;
    std::map<std::string, std::vector<NodeP>> exec_parsed;
    std::vector<EnvP> exec_envs;
    bool calls_only = false;  // the function moves something: its `if` and `for` are not written as one expression
    // "x, k=2" (without self); empty: there is a default that cannot be written, *args or no parameter
    std::string params_text(const FuncObj& f) {
        std::string s;
        for (size_t k = 0; k < f.def->params.size(); ++k) {
            auto& p = f.def->params[k];
            if (p.kind != Param::Plain) return "";
            if (k == 0 && f.self.t != T::Unset) continue;
            s += (s.empty() ? "" : ", ") + p.name;
            if (k < f.fallbacks.size() && f.fallbacks[k].t != T::Unset) { try { s += "=" + text_of(f.fallbacks[k]); } catch (PyError&) { return ""; } }
        }
        return s;
    }
    // ---- a function with `if`, `for` and names assigned again, as one expression: its value for any x
    using Names = std::map<int, NodeP>;
    static NodeP node_of(K k, std::vector<NodeP> a) { auto n = std::make_shared<Node>(); n->k = k; n->a = std::move(a); return n; }
    static NodeP name_node(int id) { auto n = std::make_shared<Node>(); n->k = K::Name; n->id = id; n->s = id_name(id); return n; }
    static size_t node_count(const NodeP& n) { if (!n) return 0; size_t c = 1; for (auto* l : {&n->a, &n->b, &n->c, &n->d}) for (auto& x : *l) c += node_count(x); return c; }
    static bool uses(const NodeP& n, int id) {
        if (!n) return false;
        if (n->k == K::Name && n->id == id) return true;
        for (auto* l : {&n->a, &n->b, &n->c, &n->d}) for (auto& x : *l) if (uses(x, id)) return true;
        return false;
    }
    static bool uses_name(const std::vector<NodeP>& st, int id) { for (auto& s : st) if (uses(s, id)) return true; return false; }
    static bool returns(const std::vector<NodeP>& st) {
        for (auto& s : st) if (s->k == K::Return || (s->k == K::If && (returns(s->b) || returns(s->c))) || (s->k == K::For && returns(s->b))) return true;
        return false;
    }
    static NodeP sized(NodeP n) { if (node_count(n) > 5000) throw Unsupported("a very long function"); return n; }
    static NodeP held(const Names& local, int id) { auto it = local.find(id); return it != local.end() ? it->second : name_node(id); }
    static bool assign_value(const NodeP& target, const NodeP& value, Names& local) {
        if (target->k == K::Name) { local[target->id] = value; return true; }
        if (target->k != K::Tuple && target->k != K::List) return false;
        const bool pair = (value->k == K::Tuple || value->k == K::List) && value->a.size() == target->a.size();
        for (size_t k = 0; k < target->a.size(); ++k) {
            auto at = std::make_shared<Node>();
            at->k = K::Num; at->is_int = true; at->i = (long long)k;
            if (target->a[k]->k != K::Name || !assign_value(target->a[k], pair ? value->a[k] : node_of(K::Index, {value, at}), local)) return false;
        }
        return true;
    }
    // Statements without a `return`: what the names are afterwards. False: something else is in them.
    bool block_values(const FuncObj& f, const std::vector<NodeP>& st, Names& local) {
        for (auto& p : st) {
            const Node& s = *p;
            if (s.k == K::Pass || (s.k == K::Expr && s.a[0]->k == K::Str)) continue;
            if (s.k == K::Assign) { NodeP v = sized(inlined(s.b[0], local)); for (auto& t : s.a) if (!assign_value(t, v, local)) return false; }
            else if (s.k == K::AugAssign && s.a[0]->k == K::Name) {
                auto n = std::make_shared<Node>();
                n->k = K::Bin; n->op = s.op; n->a = {held(local, s.a[0]->id), inlined(s.b[0], local)};
                local[s.a[0]->id] = sized(n);
            } else if (s.k == K::If) {
                NodeP c = inlined(s.a[0], local);
                Names yes = local, no = local;
                if (!block_values(f, s.b, yes) || !block_values(f, s.c, no)) return false;
                std::set<int> both;
                for (auto& [id, v] : yes) both.insert(id);
                for (auto& [id, v] : no) both.insert(id);
                for (int id : both) {
                    NodeP a = held(yes, id), b = held(no, id);
                    local[id] = a == b ? a : sized(node_of(K::IfExp, {c, a, b}));
                }
            } else if (s.k == K::For && s.c.empty()) {
                const Node& one = *s.b[0];
                NodeP items = inlined(s.a[1], local);
                if (s.b.size() == 1 && one.k == K::AugAssign && one.op == Op::Add && one.a[0]->k == K::Name && s.a[0]->k == K::Name && !uses(one.b[0], one.a[0]->id)) {
                    // s += f(k): sum((f(k) for k in items), s)
                    Names in = local;
                    in.erase(s.a[0]->id);
                    for (auto& [id, v] : in) if (uses(v, s.a[0]->id)) return false;
                    auto each = node_of(K::CompFor, {s.a[0], items});
                    auto gen = node_of(K::GenExp, {inlined(one.b[0], in)});
                    gen->c = {each};
                    auto sum = node_of(K::Call, {name_node(name_id("sum"))});
                    sum->b = {gen, held(local, one.a[0]->id)};
                    local[one.a[0]->id] = sized(sum);
                    continue;
                }
                for (auto p2 : open_params(f)) if (uses(items, p2->id)) return false;
                std::vector<V> values = items_of(eval(items, f.env));
                if (values.size() > 200) return false;
                for (auto& v : values) {
                    auto text = parse("(" + text_of(v) + ")");
                    if (!assign_value(s.a[0], text[0]->a[0], local) || !block_values(f, s.b, local)) return false;
                }
            } else return false;
        }
        return true;
    }
    NodeP value_from(const FuncObj& f, std::vector<NodeP> st, Names local) {
        for (size_t k = 0; k < st.size(); ++k) {
            const Node s = *st[k];
            if (s.k == K::Return) return s.a.empty() ? nullptr : inlined(s.a[0], local);
            if (s.k == K::If && returns({st[k]})) {
                auto rest = [&](std::vector<NodeP> v) { v.insert(v.end(), st.begin() + (long long)k + 1, st.end()); return v; };
                NodeP a = value_from(f, rest(s.b), local), b = a ? value_from(f, rest(s.c), local) : nullptr;
                return b ? sized(node_of(K::IfExp, {inlined(s.a[0], local), a, b})) : nullptr;
            }
            if (returns({st[k]}) || !block_values(f, {st[k]}, local)) return nullptr;
        }
        return nullptr;
    }
    NodeP function_value(const FuncObj& f) { return value_from(f, f.def->b, {}); }
    static NodeP inlined(const NodeP& n, const std::map<int, NodeP>& local) {
        if (!n) return n;
        if (n->k == K::Name) { auto it = local.find(n->id); if (it != local.end()) return it->second; }
        auto c = std::make_shared<Node>(*n);
        for (auto* l : {&c->a, &c->b, &c->c, &c->d}) for (auto& x : *l) x = inlined(x, local);
        return c;
    }
    // The statements of a function folded into expressions: a name holds the expression it was given last, `if` gives
    // `a if test else b`, a `for` over values that are there already (not a parameter) is unrolled.
    struct Folded {
        std::map<int, NodeP> local;  // null: a name only one branch of an `if` has
        std::vector<NodeP> calls;
        NodeP result;
        bool over = false;
    };
    static NodeP folded_node(K k, std::vector<NodeP> parts, Op op = Op::None) { auto n = std::make_shared<Node>(); n->k = k; n->a = std::move(parts); n->op = op; return n; }
    static NodeP folded_int(long long i) { auto n = folded_node(K::Num, {}); n->is_int = true; n->i = i; n->num = (double)i; return n; }
    static bool uses(const NodeP& n, const std::function<bool(const Node&)>& what) {
        if (!n) return false;
        if (what(*n)) return true;
        for (auto* l : {&n->a, &n->b, &n->c, &n->d}) for (auto& x : *l) if (uses(x, what)) return true;
        return false;
    }
    bool fold_name(const NodeP& target, const NodeP& value, Folded& out) {
        if (target->k == K::Name) { out.local[target->id] = value; return true; }
        if (target->k != K::Tuple && target->k != K::List) return false;
        const bool items = (value->k == K::Tuple || value->k == K::List) && value->a.size() == target->a.size();
        for (size_t k = 0; k < target->a.size(); ++k)
            if (target->a[k]->k == K::Star || !fold_name(target->a[k], items ? value->a[k] : folded_node(K::Index, {value, folded_int((long long)k)}), out)) return false;
        return true;
    }
    bool fold(const FuncObj& f, const std::vector<NodeP>& st, Folded& out) {
        auto put_in = [&](const NodeP& n, NodeP& to) {
            if (uses(n, [&](const Node& x) { if (x.k != K::Name) return false; auto it = out.local.find(x.id); return it != out.local.end() && !it->second; })) return false;
            to = inlined(n, out.local);
            int size = 0;
            return !uses(to, [&](const Node&) { return ++size > 20000; });
        };
        for (size_t k = 0; k < st.size() && !out.over; ++k) {
            const Node& s = *st[k];
            NodeP v;
            if (s.k == K::Pass) continue;
            if (s.k == K::Assign) {
                if (!put_in(s.b[0], v)) return false;
                for (auto& target : s.a) if (!fold_name(target, v, out)) return false;
            }
            else if (s.k == K::AugAssign && s.a[0]->k == K::Name) {
                if (!put_in(folded_node(K::Bin, {s.a[0], s.b[0]}, s.op), v)) return false;
                out.local[s.a[0]->id] = v;
            } else if (s.k == K::Expr && s.a[0]->k == K::Call) { if (!put_in(s.a[0], v)) return false; out.calls.push_back(v); }
            else if (s.k == K::Return) { if (!s.a.empty() && s.a[0] && !put_in(s.a[0], out.result)) return false; out.over = true; }
            else if (s.k == K::If) {
                if (!put_in(s.a[0], v)) return false;
                Folded yes = out, no = out;
                std::vector<NodeP> then = s.b, otherwise = s.c;
                const bool returns = uses(st[k], [](const Node& x) { return x.k == K::Return; });
                if (returns) for (auto* b : {&then, &otherwise}) b->insert(b->end(), st.begin() + (long)k + 1, st.end());  // the rest belongs to the branch that does not return
                if (!fold(f, then, yes) || !fold(f, otherwise, no) || yes.calls.size() != out.calls.size() || no.calls.size() != out.calls.size()) return false;
                if (returns) {
                    if (!yes.result || !no.result) return false;
                    out.result = folded_node(K::IfExp, {v, yes.result, no.result});
                    out.over = true;
                    return true;
                }
                std::map<int, NodeP> both = no.local;
                for (auto& [id, x] : yes.local) {
                    auto other = no.local.find(id), before = out.local.find(id);
                    if (other == no.local.end()) both[id] = nullptr;
                    else if (other->second == x || !x || !other->second) both[id] = other->second == x ? x : nullptr;
                    // total = total + e in one branch: total + (e if test else 0), so that a loop does not double it
                    else if (before != out.local.end() && other->second == before->second && x->k == K::Bin && x->op == Op::Add && x->a[0] == before->second)
                        both[id] = folded_node(K::Bin, {x->a[0], folded_node(K::IfExp, {v, x->a[1], folded_int(0)})}, Op::Add);
                    else both[id] = folded_node(K::IfExp, {v, x, other->second});
                }
                for (auto& [id, x] : no.local) if (!yes.local.count(id)) both[id] = nullptr;
                out.local = both;
            } else if (s.k == K::For && s.c.empty()) {
                if (!put_in(s.a[1], v)) return false;
                std::vector<V> items;
                try { items = all_items(eval(v, f.env)); } catch (PyError&) { return false; }  // (a parameter: not known here)
                if (items.size() > 500) return false;
                for (auto& item : items) {
                    NodeP value;
                    try { value = parse("(" + text_of(item) + ")").at(0)->a.at(0); } catch (PyError&) { return false; }
                    if (!fold_name(s.a[0], value, out) || !fold(f, s.b, out) || out.over) return false;
                }
            } else return false;
        }
        return true;
    }
    std::string statements_as_lambda(const FuncObj& f) {  // empty: it cannot be one expression
        std::vector<NodeP> st = f.def->b;
        if (!st.empty() && st[0]->k == K::Expr && st[0]->a[0]->k == K::Str) st.erase(st.begin());
        Folded body;
        if (!fold(f, st, body)) return "";
        auto& calls = body.calls;
        const NodeP result = body.result;
        std::string ps;
        for (auto p : open_params(f)) ps += (ps.empty() ? "" : ", ") + p->name + (p->fallback ? "=0" : "");  // (with_defaults has the values)
        const std::string head = "lambda " + ps + ": ";
        if (result) return calls.empty() ? head + unparse(result) : "";
        if (calls.empty()) return head + "None";
        if (calls.size() == 1) return head + unparse(calls[0]);
        std::string s;
        for (auto& c : calls) s += (s.empty() ? "" : ", ") + unparse(c);
        return head + "(" + s + ")";
    }
    // def f(p): ... if p[0] > 0: return a ... return b  ->  lambda p: a if p[0] > 0 else b. Null when a statement is something else
    // than names set to values, conditions and a return on every way through.
    static NodeP returned_value(std::vector<NodeP> st, std::map<int, NodeP> local, int& budget) {
        for (size_t k = 0; k < st.size(); ++k) {
            const Node& s = *st[k];
            if (--budget < 0) return nullptr;
            if (s.k == K::Return) return s.a.empty() ? nullptr : inlined(s.a[0], local);
            if (s.k == K::Pass || (s.k == K::Expr && s.a[0]->k == K::Str)) continue;
            if (s.k == K::Assign && s.a.size() == 1) {
                NodeP to = s.a[0], v = inlined(s.b[0], local);
                if (to->k == K::Name) { local[to->id] = v; continue; }
                if (to->k != K::Tuple && to->k != K::List) return nullptr;
                const bool each = v->k == K::Tuple || v->k == K::List;
                if (each && v->a.size() != to->a.size()) return nullptr;
                for (size_t i = 0; i < to->a.size(); ++i) {
                    if (to->a[i]->k != K::Name) return nullptr;
                    if (each) { local[to->a[i]->id] = v->a[i]; continue; }
                    auto at = std::make_shared<Node>(*v), n = std::make_shared<Node>(*v);
                    for (auto* m : {at.get(), n.get()}) { m->a.clear(); m->b.clear(); m->c.clear(); m->d.clear(); m->params.clear(); m->ops.clear(); }
                    n->k = K::Num; n->i = (long long)i; n->num = (double)i; n->is_int = true;
                    at->k = K::Index; at->a = {v, n};
                    local[to->a[i]->id] = at;
                }
                continue;
            }
            if (s.k != K::If) return nullptr;
            NodeP ways[2];
            for (int w = 0; w < 2; ++w) {
                std::vector<NodeP> rest = w == 0 ? s.b : s.c;
                rest.insert(rest.end(), st.begin() + (long long)k + 1, st.end());
                if (!(ways[w] = returned_value(rest, local, budget))) return nullptr;
            }
            auto n = std::make_shared<Node>(s);
            n->k = K::IfExp; n->a = {inlined(s.a[0], local), ways[0], ways[1]}; n->b.clear(); n->c.clear();
            return n;
        }
        return nullptr;
    }
    std::string branches_as_lambda(const FuncObj& f) {
        int budget = 400;
        NodeP v = returned_value(f.def->b, {}, budget);
        if (!v) return "";
        std::string ps;
        for (auto p : open_params(f)) ps += (ps.empty() ? "" : ", ") + p->name;
        return "lambda " + ps + ": " + unparse(v);
    }
    static void bound_names(const NodeP& n, std::set<std::string>& out) {  // of the comprehensions and lambdas in it
        if (!n) return;
        std::function<void(const NodeP&)> names = [&](const NodeP& t) { if (t->k == K::Name) out.insert(t->s); for (auto& x : t->a) if (x) names(x); };
        if (n->k == K::CompFor || n->k == K::For || n->k == K::AugAssign) names(n->a[0]);
        if (n->k == K::Assign) for (auto& t : n->a) names(t);
        if (n->k == K::Def) out.insert(n->s);
        for (auto& p : n->params) out.insert(p.name);
        for (auto* l : {&n->a, &n->b, &n->c, &n->d}) for (auto& x : *l) bound_names(x, out);
    }
    // Names a lambda takes from around it (numbers, arrays, objects) are written in as their values.
    std::string with_values(const FuncObj& f, const std::string& body) {
        std::set<std::string> own;
        bound_names(f.def, own);
        for (auto p : f.def->params) own.insert(p.name);
        std::string out;
        auto word = [](char c) { return std::isalnum((unsigned char)c) || c == '_' || (unsigned char)c >= 128; };
        int braces = 0;     // in {...} of an f-string
        char quote = 0;
        bool fs_ = false;
        for (size_t k = 0; k < body.size();) {
            char c = body[k];
            if (quote && !braces) {
                if (c == '\\' && k + 1 < body.size()) { out += c; out += body[k + 1]; k += 2; continue; }
                if (c == quote) quote = 0;
                else if (fs_ && c == '{') { if (k + 1 < body.size() && body[k + 1] == '{') { out += "{{"; k += 2; continue; } braces = 1; }
                out += c; ++k;
                continue;
            }
            if (quote && c == '{') ++braces;
            if (quote && c == '}') --braces;
            if (!quote && (c == '"' || c == '\'')) { quote = c; fs_ = k > 0 && (body[k - 1] == 'f' || body[k - 1] == 'F' || (k > 1 && (body[k - 2] == 'f' || body[k - 2] == 'F') && word(body[k - 1]))); out += c; ++k; continue; }
            if (!word(c) || std::isdigit((unsigned char)c)) {
                if (std::isdigit((unsigned char)c)) { while (k < body.size() && (word(body[k]) || body[k] == '.')) out += body[k++]; continue; }
                out += c; ++k;
                continue;
            }
            size_t q = k;
            while (q < body.size() && word(body[q])) ++q;
            std::string name = body.substr(k, q - k);
            size_t next = q;
            while (next < body.size() && body[next] == ' ') ++next;
            bool keyword = next < body.size() && body[next] == '=' && (next + 1 >= body.size() || body[next + 1] != '=');
            if (std::string value; !keyword && (k == 0 || body[k - 1] != '.') && instance_text(f, name, body, q, value)) { out += value; k = q; continue; }
            bool skip = own.count(name) || keyword || (k > 0 && body[k - 1] == '.') || (q < body.size() && (body[q] == '"' || body[q] == '\''));
            out += skip ? name : value_text(f, name);
            k = q;
        }
        return out;
    }
    // self.amp, wave.f of an object the script made from its own class: the value of that attribute. `q`: where the text goes on.
    bool instance_text(const FuncObj& f, const std::string& name, const std::string& body, size_t& q, std::string& out) {
        V v;
        if (f.self.t != T::Unset && !f.def->params.empty() && f.def->params[0].name == name) v = f.self;
        else { V* found = nullptr; for (Env* e = f.env.get(); e && !found; e = e->up.get()) found = e->own(name_id(name)); if (found) v = *found; }
        if (v.t != T::Inst) return false;
        for (auto p : open_params(f)) if (p->name == name) return false;
        size_t at = q;
        try {
            while (v.t == T::Inst && at < body.size() && body[at] == '.') {
                size_t e = at + 1;
                while (e < body.size() && (std::isalnum((unsigned char)body[e]) || body[e] == '_')) ++e;
                v = attribute(v, body.substr(at + 1, e - at - 1));
                at = e;
            }
            if (v.t == T::Inst) v = attribute(v, "__call__");
            const bool function = v.t == T::Func || v.t == T::Native;
            std::string t = function ? function_text(v) : text_of(v);
            bool plain = !function;
            for (char c : t) plain = plain && (std::isalnum((unsigned char)c) || c == '_' || c == '.');
            out = plain ? t : "(" + t + ")";
        } catch (PyError&) { return false; } catch (Unsupported&) { return false; }
        q = at;
        return true;
    }
    std::string value_text(const FuncObj& f, const std::string& name) {
        int id = name_id(name);
        V* v = nullptr;
        for (Env* e = f.env.get(); e && !v; e = e->up.get()) { v = e->own(id); if (v && e->global && (name == "np" || name == "math" || name == "numpy")) return name; }
        if (!v || v->t == T::Module) return name;
        if (v->t == T::Class && v->as<ClassObj>().kind != 'm' && v->as<ClassObj>().kind != 'a') return name;
        if (v->t == T::Func || v->t == T::Native) { try { return "(" + function_text(*v) + ")"; } catch (PyError&) { return name; } catch (Unsupported&) { return name; } }
        std::string t;
        try { t = text_of(*v); } catch (PyError&) { return name; }
        for (char c : t) if (!std::isalnum((unsigned char)c) && c != '_' && c != '.' && (unsigned char)c < 128) return "(" + t + ")";
        return t;
    }

    // ============================================================================================ the engine
    std::string script_text(const std::vector<std::string>& body) {
        std::string s = "from manim import *\n\n";
        for (auto& l : config_lines) s += l + "\n";
        s += "\n\nclass " + scene_name + "(" + scene_base + "):\n";
        if (!scene_init.empty()) s += "    def __init__(self, **kwargs):\n        super().__init__(" + scene_init + ", **kwargs)\n\n";
        s += "    def construct(self):\n";
        if (body.empty()) s += "        pass\n";
        for (auto& l : body) s += "        " + l + "\n";
        return s;
    }
    Project so_far(const std::vector<std::string>& body) {
        for (auto& [id, t] : baked) add_baked_table(id, t);
        Project p;
        std::string err;
        if (!Project::from_python(script_text(body), p, nullptr, &err, nullptr)) raise("NeedsEngine", err);
        return p;
    }
    // ---- a function of one number that cannot be written as an expression (a loop, a method, a dictionary): a table of its values
    // where the engine wants them. The engine is asked with what is there, says what it missed, and is asked again.
    struct Sampled { std::string id; V f; Args args; size_t at; };  // args.a[at] is the number
    std::vector<Sampled> sampled;
    LiveTables live;
    bool new_sampled = false, numbers_ok = false;  // numbers_ok: the function being written is one of numbers (a graph's, a rate function)
    void engine(const std::vector<std::string>& body, EvalInfo& info, const EvalOptions& o = {}) {
        new_sampled = false;
        for (int turn = 0; turn < 8; ++turn) {
            live.missed.clear();
            {
                struct Back { LiveTables* old; ~Back() { t_live_tables = old; } } back{t_live_tables};
                t_live_tables = &live;
                info = EvalInfo();
                evaluate(so_far(body), 1e18, &info, o);
            }
            if (live.points) raise("TypeError", "a function of points that computes");
            if (live.missed.empty()) return;
            auto missed = live.missed;
            for (auto& f : sampled) if (auto it = missed.find(f.id); it != missed.end()) add_samples(f, it->second);
        }
    }
    bool table_text(const V& v, std::string& out) {  // a number, a point, or a colour as its three parts
        if (v.t == T::Str && v.as<StrObj>().color) {
            try {
                const Color c = parse_color(v.as<StrObj>().s);
                out = "[" + float_repr(c.r) + ", " + float_repr(c.g) + ", " + float_repr(c.b) + "]";
                return true;
            } catch (std::runtime_error&) { return false; }
        }
        if (v.number()) { out = float_repr(v.real()); return true; }
        if (v.t != T::Arr && v.t != T::List && v.t != T::Tuple) return false;
        auto l = all_items(v);
        if (l.empty() || l.size() > 3) return false;
        out = "[";
        for (auto& x : l) { if (!x.number()) return false; out += (out.size() > 1 ? ", " : "") + float_repr(x.real()); }
        out += "]";
        return true;
    }
    void add_samples(const Sampled& s, const std::set<double>& keys) {
        if (keys.size() > 500000) throw Unsupported("a function with very many values");
        auto& t = live.tables[s.id];
        std::map<double, std::string> rows;
        for (size_t k = 0; k < t.keys.size(); ++k) rows[t.keys[k]] = t.rows[k];
        auto read_before = read;
        read.clear();
        for (double x : keys) {
            Args a = s.args;
            a.a[s.at] = real(x);
            std::vector<std::string> calls;
            std::string r;
            {
                Moment now(*this, &calls, false, 1);
                if (!table_text(invoke(s.f, a), r)) raise("TypeError", "a function that gives neither a number nor a point");
            }
            if (!calls.empty()) raise("TypeError", "a function that computes and changes objects");
            rows[x] = r;
        }
        if (!read.empty() && s.args.k.empty() && symbolic_made.count(s.id)) raise("TypeError", "a function that computes with a ValueTracker and a number");
        read = read_before;
        t.keys.clear(); t.rows.clear();
        for (auto& [k, r] : rows) { t.keys.push_back(k); t.rows.push_back(r); }
    }
    std::set<std::string> symbolic_made;
    std::map<std::string, Kwargs> class_defaults;  // set_default
    std::string sample(const V& f, Args args, size_t at) {
        const std::string id = "fn" + std::to_string(sampled.size() + 1) + "_";
        sampled.push_back({id, f, std::move(args), at});
        live.tables[id];
        new_sampled = true;
        if (symbolic) symbolic_made.insert(id);
        return id;
    }
    static bool computes_one(const Args& x) {
        int n = 0;
        for (auto& v : x.a) { if (v.t == T::Mob || v.t == T::Inst) return false; n += v.t == T::Sym; }
        return n == 1 && std::none_of(x.k.begin(), x.k.end(), [](auto& kv) { return kv.second.t == T::Sym || kv.second.t == T::Mob; });
    }
    V symbolic_call(const V& f, Args& x) {  // f(t.get_value()) in an updater
        const size_t had = recording ? recording->size() : 0;
        try { Args y = x; return run_function(f, y); }
        catch (PyError& e) { if (e.type != "NeedsEngine" && e.type != "TypeError") throw; if ((recording ? recording->size() : 0) != had) throw; }
        size_t at = 0;
        while (x.a[at].t != T::Sym) ++at;
        const std::string t = text_of(x.a[at]);
        bool color = false;
        for (double d : {1.0, 0.37, 2.9}) {
            Args y = x;
            y.a[at] = real(d);
            std::vector<std::string> calls;
            auto keep = read;
            try { Moment now(*this, &calls, false, 1); const V r = invoke(f, y); color = r.t == T::Str && r.as<StrObj>().color; read = keep; break; }
            catch (PyError&) {} catch (Unsupported&) {}
            read = keep;
        }
        const std::string value = "baked_value('" + sample(f, x, at) + "', " + t + ")";
        return symbol(color ? "ManimColor(" + value + ")" : value, true);
    }
    // Is the text that was written for a function right? 1: yes, 0: cannot be told, -1: no
    int text_gives(const V& f, const std::string& t, size_t params) {
        std::unique_ptr<Lambda> l;
        try { l = std::make_unique<Lambda>(t); } catch (std::exception&) {}
        int seen = 0;
        for (bool point : {false, true}) {
            for (double x : {0.37, 1.3, -0.7, 2.9}) {
                Args a;
                std::vector<ExprValue> e;
                for (size_t k = 0; k < params; ++k) {
                    ExprValue v;
                    if (point) { v.is_vec = true; v.v = {x, x * 0.6 + 0.2, 0}; a.a.push_back(array_of(list({real(v.v.x), real(v.v.y), real(0)}))); }
                    else { v.v.x = x + 0.21 * (double)k; a.a.push_back(real(v.v.x)); }
                    e.push_back(v);
                }
                V r;
                std::vector<std::string> calls;
                try { Moment now(*this, &calls, false, 1); auto keep = read; r = invoke(f, a); read = keep; } catch (PyError&) { continue; } catch (Unsupported&) { continue; }
                std::string text;
                if (!calls.empty() || !table_text(r, text)) return 0;
                if (!l) return -1;
                ++seen;
                try {
                    const ExprValue got = l->call(e);
                    std::vector<double> want;
                    if (r.number()) want.push_back(r.real()); else for (auto& i : all_items(r)) want.push_back(i.real());
                    if (got.is_vec == r.number()) return -1;
                    const double have[] = {got.v.x, got.v.y, got.v.z};
                    for (size_t k = 0; k < want.size(); ++k) if (std::isfinite(want[k]) && std::abs(have[k] - want[k]) > 1e-6 * std::max(1.0, std::abs(want[k]))) return -1;
                } catch (std::exception&) { return -1; }
            }
            if (seen) return 1;
        }
        return 0;
    }
    std::string function_text(const V& v) {
        if (!numbers_ok || (v.t != T::Func && v.t != T::Inst)) return function_written(v);
        numbers_ok = false;
        struct Back { bool& b; ~Back() { b = true; } } back{numbers_ok};
        V f = v;
        if (v.t == T::Inst) { const V* c = v.as<InstObj>().cls->find("__call__"); if (!c) throw Unsupported("an object of the script as a value"); f = bind(*c, v, v.as<InstObj>().cls.get()); }
        std::string t, why;
        std::exception_ptr failed;
        try { t = function_written(f); } catch (PyError&) { failed = std::current_exception(); } catch (Unsupported&) { failed = std::current_exception(); }
        size_t params = 0;
        for (auto p : open_params(f.as<FuncObj>())) params += !p->fallback && p->kind == Param::Plain;
        if (!params || symbolic) { if (failed && (!params || params > 1)) std::rethrow_exception(failed); if (!failed) return t; }
        const int good = symbolic ? -1 : text_gives(f, t, params);
        if (!failed && good >= 0) return t;
        if (params == 1 && good) return "lambda x: baked_value('" + sample(f, Args{{none()}, {}}, 0) + "', x)";
        if (failed) std::rethrow_exception(failed);
        throw Unsupported("a function of several numbers that computes");
    }
    // ---- values read from an object (start = dot.get_center()): Python has the number of that line, whatever the object does
    // afterwards. The expression stands for it until a statement changes what it reads; then the engine is asked for what it
    // was, at the place it was read at.
    const std::string& sym_text(const V& v) {
        auto& s = v.as<SymObj>();
        if (!s.fixed && !s.live && (symbolic || inside > 0 || later || changes.changed(s.text, s.seen))) fix(std::static_pointer_cast<SymObj>(v.o));
        return s.text;
    }
    const V* fixed_value(const V& v) { sym_text(v); auto& s = v.as<SymObj>(); return s.fixed == 1 ? &s.value : nullptr; }
    // the value itself, for what needs the numbers (np.linalg.norm(a.get_center() - b.get_center())); null: not to be had
    const V* settled(const V& v) {
        auto& s = v.as<SymObj>();
        if (!s.fixed && !s.live) fix(std::static_pointer_cast<SymObj>(v.o));
        return s.fixed == 1 ? &s.value : nullptr;
    }
    void fix(const std::shared_ptr<SymObj>& first) {
        std::vector<std::shared_ptr<SymObj>> all;  // with it, the others something has changed since: one question for all
        for (auto& w : read_values) if (auto s = w.lock()) if (!s->fixed && s != first && all.size() < 200 && changes.changed(s->text, s->seen)) all.push_back(s);
        all.push_back(first);
        read_values.erase(std::remove_if(read_values.begin(), read_values.end(), [](auto& w) { auto s = w.lock(); return !s || s->fixed; }), read_values.end());
        std::set<std::string> two;  // ax.p2c(p) of two axes
        for (auto& v : all) if (number_list(v->text)) { try { if (ask("len(" + v->text + ")", false) == 2) two.insert(v->text); } catch (PyError&) {} }
        std::map<size_t, std::vector<std::string>> probes;  // before which statement
        const auto began = std::chrono::steady_clock::now();
        for (size_t k = 0; k < all.size(); ++k) {
            const std::string &t = all[k]->text, n = "probe" + std::to_string(k) + "_";
            auto& to = probes[all[k]->at];
            if (point_list(t)) to.push_back(n + "p = VMobject().set_points_as_corners(" + t + ")");
            else if (t.size() > 8 && t.compare(t.size() - 8, 8, "_color()") == 0) to.push_back(n + "c = Dot(color=" + t + ")");
            else {
                to.push_back(n + "v = ValueTracker(0 + (" + t + "))");
                for (int i = 0; i < 3; ++i) to.push_back(n + std::to_string(i) + " = ValueTracker(0 + (" + t + ")[" + std::to_string(i) + "])");
            }
        }
        std::vector<std::string> body;
        for (size_t k = 0; k <= std::min(lines.size(), probes.rbegin()->first); ++k) {
            if (auto it = probes.find(k); it != probes.end()) {
                body.insert(body.end(), it->second.begin(), it->second.end());
                body.push_back("self.add(" + it->second.back().substr(0, it->second.back().find(' ')) + ")");  // (an object is built just before the next step)
            }
            if (k < lines.size() && k < probes.rbegin()->first) body.push_back(lines[k]);
        }
        EvalInfo info;
        try { engine(body, info); } catch (PyError&) {} catch (std::exception&) {}
        engine_time += std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count();
        for (size_t k = 0; k < all.size(); ++k) {
            auto of = [&](const char* w) -> MobPtr { auto o = info.objects.find("probe" + std::to_string(k) + "_" + w); return o == info.objects.end() || o->second->points.empty() ? nullptr : o->second; };
            auto& s = *all[k];
            s.fixed = 2;
            if (auto c = of("c")) s.value = color(c->fill_color.to_hex_nearest());
            else if (auto p = of("p")) {
                std::vector<V> rows;
                for (size_t i = 0; i <= p->points.size(); i += 4) {  // (corners: the first point of each line, and the end)
                    const Vec3 q = i < p->points.size() ? p->points[i] : p->points.back();
                    rows.push_back(list({real(q.x), real(q.y), real(q.z)}));
                }
                s.value = array_of(list(rows), 'f');
            } else if (auto v = of("v")) s.value = real(v->points[0].x, true);
            else if (auto x = of("0"), y = of("1"), z = of("2"); x && y && number_list(s.text) && (!z || two.count(s.text)))
                s.value = array_of(list({real(x->points[0].x), real(y->points[0].x)}), 'f');  // axes.p2c(p): as many numbers as axes
            else if (x && y && z) s.value = array_of(list({real(x->points[0].x), real(y->points[0].x), real(z->points[0].x)}), 'f');
            else continue;
            s.fixed = 1;
            s.text = text_of(s.value);
        }
    }
    // columns_1[1] after columns_1 = table_1.get_columns(): the importer has no object of that name, only the parts it stands for
    std::string named_part(const std::string& expr) const {
        const size_t n = std::min(expr.find_first_of("[."), expr.size());
        const std::string head = expr.substr(0, n) + " = ";
        for (size_t k = lines.size(); k-- > 0;)
            if (lines[k].compare(0, head.size(), head) == 0) return lines[k].find(".get_") == std::string::npos ? expr : lines[k].substr(head.size()) + expr.substr(n);
        return expr;
    }
    double ask(const std::string& expr, bool len, std::vector<std::pair<std::string, bool>>* family = nullptr) {
        if (now && !symbolic && !family) {
            do_recorded();
            if (len) {
                MobPtr m = now->lookup(expr);
                if (!m) m = now->lookup(named_part(expr));
                if (!m) raise("NeedsEngine", expr);
                return (double)(m->submobjects.size() + (m->has_points() && !m->graph_info && m->type_name != "VDict" ? 1 : 0));
            }
            std::vector<double> d;
            try { if (live_numbers(expr, *now, d) && d.size() == 1) return d[0]; } catch (std::exception&) {}
        }
        if (inside > 0 || symbolic) raise("NeedsEngine", expr);
        const std::string key = std::to_string(lines.size()) + (family ? "|family|" : len ? "|len|" : "|value|") + expr;
        if (family) { auto f = asked_family.find(key); if (f != asked_family.end()) { *family = f->second; return 0; } }
        auto it = asked.find(key);
        if (it != asked.end()) return it->second;
        if (refused.count(key)) raise("NeedsEngine", expr);
        auto body = lines;
        // (with len too: an object is built just before the step after it, so there has to be one. Without it, a table defined
        // after star.scale(0.3) was built before the star)
        body.push_back(len ? "probe__ = ValueTracker(0)" : "probe__ = ValueTracker(0 + (" + expr + "))");
        body.push_back("self.add(probe__)");
        EvalInfo info;
        const auto began = std::chrono::steady_clock::now();
        engine(body, info);
        engine_time += std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count();
        auto whole = [&](const std::string& id) -> MobPtr { auto o = info.objects.find(id); return o == info.objects.end() ? nullptr : o->second; };
        MobPtr m = whole(len ? expr : "probe__");
        if (!m && len && expr.find_first_of("[.") != std::string::npos) m = object_part(whole, expr);
        if (!m && len) m = object_part(whole, named_part(expr));
        if (!m && len) m = named_object(so_far(body), info, expr);
        if (!m && len) {
            const std::string part = part_behind_name(body, expr);
            if (part != expr && part.find_first_of("[.") != std::string::npos) m = object_part(whole, part);
        }
        if (!m || (!len && m->points.empty())) raise("NeedsEngine", expr);
        if (family) {  // get_family(): every member as the indices that lead to it, and whether it has points
            std::function<void(const VMobject&, const std::string&)> walk = [&](const VMobject& x, const std::string& path) {
                family->emplace_back(path, x.has_points());
                for (size_t k = 0; k < x.submobjects.size(); ++k) walk(*x.submobjects[k], path + "[" + std::to_string(k + (x.has_points() ? 1 : 0)) + "]");
            };
            walk(*m, "");
            asked_family[key] = *family;
            return 0;
        }
        // Mobject.__len__: the submobjects, and the mobject itself when it has points (split())
        return asked[key] = len ? (double)(m->submobjects.size() + (m->has_points() && !m->graph_info && m->type_name != "VDict" ? 1 : 0)) : m->points[0].x;
    }
    // Several numbers in one question; what the engine has no number for stays unknown (`refused`)
    void ask_all(const std::vector<std::string>& exprs) {
        if (inside > 0 || symbolic) return;
        const std::string head = std::to_string(lines.size()) + "|value|";
        std::vector<std::string> left;
        for (auto& e : exprs) if (!asked.count(head + e) && !refused.count(head + e)) left.push_back(e);
        if (left.empty()) return;
        auto body = lines;
        for (size_t k = 0; k < left.size(); ++k) {
            const std::string p = "probe_" + std::to_string(k) + "__";
            body.push_back(p + " = ValueTracker(0 + (" + left[k] + "))");
            body.push_back("self.add(" + p + ")");
        }
        EvalInfo info;
        const auto began = std::chrono::steady_clock::now();
        evaluate(so_far(body), 1e18, &info);
        engine_time += std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count();
        for (size_t k = 0; k < left.size(); ++k) {
            auto o = info.objects.find("probe_" + std::to_string(k) + "__");
            if (o == info.objects.end() || !o->second || o->second->points.empty()) refused.insert(head + left[k]);
            else asked[head + left[k]] = o->second->points[0].x;
        }
    }
    // mob.points as they are at this place of the script. The array remembers its mobject: a change in it (p[0] = UP, p += RIGHT)
    // is one of the mobject.
    // circle.get_color(): the colour as it is at this place of the script (None: not a colour, or not known here)
    std::map<std::string, V> asked_colors;
    V color_of(const V& v) {
        const std::string& t = v.as<SymObj>().text;
        auto ends = [&](const std::string& e) { return t.size() > e.size() && t.compare(t.size() - e.size(), e.size(), e) == 0; };
        if (inside > 0 || symbolic || recording || !(ends(".get_color()") || ends(".get_fill_color()") || ends(".get_stroke_color()"))) return none();
        const std::string key = std::to_string(lines.size()) + "|" + t;
        if (auto it = asked_colors.find(key); it != asked_colors.end()) return it->second;
        EvalInfo info;
        { auto body = lines; body.push_back("probe__ = ValueTracker(0)"); body.push_back("self.add(probe__)"); evaluate(so_far(body), 1e18, &info); }
        auto whole = [&](const std::string& id) -> MobPtr { auto f = info.objects.find(id); return f == info.objects.end() ? nullptr : f->second; };
        const std::string id = t.substr(0, t.rfind(".get_"));
        MobPtr m = whole(id);
        if (!m && id.find_first_of("[.") != std::string::npos) m = object_part(whole, id);
        if (!m) return asked_colors[key] = none();
        const Color& c = ends(".get_fill_color()") || (ends(".get_color()") && m->fill_opacity != 0) ? m->fill_color : m->stroke_color;
        std::string rgb;
        for (double x : {c.r, c.g, c.b}) { char b[40]; std::snprintf(b, sizeof b, "%.12f, ", x); rgb += b; }
        return asked_colors[key] = color_value("ManimColor((" + rgb + "1.0))");
    }
    struct PointsOf { V array, owner; size_t at; };
    std::map<const std::vector<double>*, PointsOf> point_arrays;
    std::map<std::string, V> asked_points;
    V points_of(const V& o) {
        auto& m = o.as<MobObj>();
        const std::string key = std::to_string(lines.size()) + "|" + m.text;
        if (auto it = asked_points.find(key); it != asked_points.end()) return it->second;
        auto body = lines;
        if (m.inl) { body.push_back("probe__ = " + m.text); body.push_back("self.add(probe__)"); }
        EvalInfo info;
        const auto began = std::chrono::steady_clock::now();
        evaluate(so_far(body), 1e18, &info);
        engine_time += std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count();
        auto whole = [&](const std::string& id) -> MobPtr { auto f = info.objects.find(id); return f == info.objects.end() ? nullptr : f->second; };
        const std::string id = m.inl ? "probe__" : m.text;
        MobPtr p = whole(id);
        if (!p && id.find_first_of("[.") != std::string::npos) p = object_part(whole, id);
        if (!p) raise("NeedsEngine", m.text + ".points");
        V a = array_new({(long long)p->points.size(), 3}, 'f');
        auto& d = *a.as<ArrObj>().d;
        for (size_t k = 0; k < p->points.size(); ++k) { d[3 * k] = p->points[k].x; d[3 * k + 1] = p->points[k].y; d[3 * k + 2] = p->points[k].z; }
        if (!m.inl) point_arrays[&d] = {a, o, lines.size()};
        return asked_points[key] = a;
    }
    void array_changed(const V& v) {
        auto it = point_arrays.find(v.as<ArrObj>().d.get());
        if (it == point_arrays.end()) return;
        if (it->second.at != lines.size()) throw Unsupported("a change of points that were read before other statements");
        auto p = it->second;
        mob_set(p.owner, "points", p.array);
        it->second.at = lines.size();
        asked_points[std::to_string(lines.size()) + "|" + p.owner.as<MobObj>().text] = p.array;
    }
    // tex_string of a formula or of a part of one (for p in eq: if p.tex_string == "="); empty: it is not one
    std::string tex_of(const std::string& ref) {
        if (inside > 0 || symbolic) return "";
        const std::string key = std::to_string(lines.size()) + "|" + ref;
        auto it = asked_tex.find(key);
        if (it != asked_tex.end()) return it->second;
        EvalInfo info;
        const Project p = so_far(lines);
        evaluate(p, 1e18, &info);
        MobPtr m = named_object(p, info, ref);
        return asked_tex[key] = m ? m->tex_string : "";
    }
    // len(x.points): the points of the mobject itself; -1 when `ref` is not that
    long long point_count(const std::string& ref) {
        if (ref.size() < 8 || ref.compare(ref.size() - 7, 7, ".points") != 0 || inside > 0 || symbolic) return -1;
        const std::string key = std::to_string(lines.size()) + "|points|" + ref;
        auto it = asked.find(key);
        if (it != asked.end()) return (long long)it->second;
        EvalInfo info;
        const Project p = so_far(lines);
        evaluate(p, 1e18, &info);
        MobPtr m = named_object(p, info, ref.substr(0, ref.size() - 7));
        if (!m) return -1;
        return (long long)(asked[key] = (double)m->points.size());
    }
    // Mobject._insert_submobjects (mobject.py:491), for add / add_to_back / insert: a member that is there already is moved
    void insert_members(MobObj& m, long long index, const std::vector<V>& given) {
        std::vector<V> unique;  // remove_list_redundancies: the last of each stays
        for (size_t k = given.size(); k-- > 0;)
            if (std::none_of(unique.begin(), unique.end(), [&](const V& u) { return u.o == given[k].o; })) unique.insert(unique.begin(), given[k]);
        if (unique.empty()) return;
        auto& s = m.members;
        if (s.empty()) { s = unique; return; }
        long long n = (long long)s.size(), norm = std::clamp(index >= 0 ? index : n + index, 0LL, n);
        auto in = [&](const V& v) { return std::any_of(unique.begin(), unique.end(), [&](const V& u) { return u.o == v.o; }); };
        if (unique.size() == 1) {
            for (long long j : {norm - 1, norm}) if (j >= 0 && j < n && s[(size_t)j].o == unique[0].o) return;
            long long old = -1;
            for (long long k = 0; k < n && old < 0; ++k) if (s[(size_t)k].o == unique[0].o) old = k;
            if (old < 0) { s.insert(s.begin() + norm, unique[0]); return; }
            long long at = norm < old ? norm : norm - 1;
            s.erase(s.begin() + old);
            s.insert(s.begin() + at, unique[0]);
            return;
        }
        std::vector<V> head, tail;
        for (long long k = 0; k < n; ++k) if (!in(s[(size_t)k])) (k < norm ? head : tail).push_back(s[(size_t)k]);
        s = head;
        s.insert(s.end(), unique.begin(), unique.end());
        s.insert(s.end(), tail.begin(), tail.end());
    }
    // VGroup.__add__ / __sub__ (vectorized_mobject.py:2366): a new VGroup of the submobjects and the other one / without it
    V group_operator(const V& a, const V& b, bool add) {
        Args x{all_items(a), {}};
        if (add) x.a.push_back(b);
        V g = instance(object(T::Class, mob_classes["VGroup"]), x);
        if (!add) mob_call(g, "remove", Args{{b}, {}});
        return g;
    }
    void invert_members(MobObj& m, bool recursive) {  // Mobject.invert
        if (recursive) for (auto& c : m.members) if (c.t == T::Mob) invert_members(c.as<MobObj>(), true);
        std::reverse(m.members.begin(), m.members.end());
    }
    // get_family() / family_members_with_points(): the object and every member below it, as the script's own objects where
    // it made the groups and as parts (g[1][0]) elsewhere. One question to the engine.
    V family_list(const V& o, bool with_points) {
        std::vector<std::pair<std::string, bool>> shape;
        ask(o.as<MobObj>().text, true, &shape);
        std::vector<V> out;
        for (auto& [path, points] : shape) {
            if (with_points && !points) continue;
            V cur = o;
            for (size_t i = 0; i < path.size();) {
                size_t close = path.find(']', i);
                long long k = std::atoll(path.c_str() + i + 1);
                auto& c = cur.as<MobObj>();
                cur = c.tracked && k < (long long)c.members.size() ? c.members[(size_t)k] : part(cur, "", path.substr(i, close + 1 - i), false);
                i = close + 1;
            }
            out.push_back(cur);
        }
        return list(std::move(out));
    }
    // mobject.submobjects of something the script did not put together itself
    V submobject_list(const V& o) {
        std::vector<std::pair<std::string, bool>> shape;
        ask(o.as<MobObj>().text, true, &shape);
        std::vector<V> out;
        for (auto& [path, points] : shape)
            if (!path.empty() && path.find(']') + 1 == path.size()) out.push_back(part(o, "", path, false));
        return list(std::move(out));
    }
    static bool pointless(const std::string& cls) {
        static const std::set<std::string> names{"SVGMobject", "Text", "MarkupText", "Paragraph", "Code", "Tex", "MathTex", "SingleStringMathTex", "BulletedList",
            "Title", "DecimalNumber", "Integer", "Variable", "Matrix", "IntegerMatrix", "DecimalMatrix", "MobjectMatrix", "Table", "MathTable", "IntegerTable",
            "DecimalTable", "MobjectTable", "Axes", "ThreeDAxes", "NumberPlane", "ComplexPlane", "PolarPlane", "BarChart", "VGroup", "Group"};
        return names.count(cls) > 0;
    }
    long long length(const std::string& ref) { return (long long)ask(ref, true); }
    // The submobjects of an object (without the object itself, which g[0] is when it has points)
    std::vector<V> children(const V& o) {
        auto& m = o.as<MobObj>();
        if (m.tracked && !m.members.empty()) return m.members;
        std::vector<std::pair<std::string, bool>> shape;
        ask(m.text, true, &shape);
        std::vector<V> out;
        for (auto& [path, points] : shape) if (!path.empty() && path.find('[', 1) == std::string::npos) out.push_back(part(o, "", path, false));
        return out;
    }
    void set_members(const V& o, const std::vector<V>& members) {  // g.submobjects = [...]
        auto& m = o.as<MobObj>();
        const std::string line = m.text + ".set(submobjects=[" + texts(members) + "])";
        if (recording) recording->push_back(line); else emit(line);
        // a = t[0]; t.shuffle(): a is still that letter, which has another place now
        std::vector<std::pair<std::string, std::string>> moved;
        long long first = -1;
        for (auto& c : m.tracked ? std::vector<V>() : members) {  // (the places of an object with points begin at 1)
            const std::string& t = c.as<MobObj>().text;
            if (t.compare(0, m.text.size() + 1, m.text + "[") == 0 && t.find(']') == t.size() - 1) { const long long k = std::atoll(t.c_str() + m.text.size() + 1); first = first < 0 ? k : std::min(first, k); moved.push_back({t, ""}); }
            else { moved.clear(); break; }
        }
        if (!moved.empty() && first <= 1 && moved.size() == members.size()) {
            for (size_t k = 0; k < moved.size(); ++k) moved[k].second = m.text + "[" + std::to_string((long long)k + first) + "]";
            for (auto& w : parts_made) if (auto p = w.lock()) for (auto& [from, to] : moved)
                if (p->text.compare(0, from.size(), from) == 0) { p->text = to + p->text.substr(from.size()); break; }
        }
        m.attrs.erase("submobjects");
        if (m.tracked || m.cls->manim == "VGroup" || m.cls->manim == "Group") { m.members = members; m.tracked = true; }
        else if (!m.members.empty()) m.members = members;
    }
    void shuffle_members(const V& o, bool recursive) {  // Mobject.shuffle: random.shuffle(self.submobjects)
        auto old = children(o);
        if (recursive) for (auto& c : old) shuffle_members(c, true);
        if (old.size() < 2) return;
        std::vector<V> now;
        for (size_t k : random_order(*random, old.size())) now.push_back(old[k]);
        set_members(o, now);
    }

    // ============================================================================================ mobjects
    void emit(const std::string& l) {
        if (now) throw Unsupported("a statement of the scene in an updater");
        lines.push_back(l);
        changes.add(l);
        if (!framed.empty() && inside == 0 && !symbolic && (l.rfind("self.play(", 0) == 0 || l.rfind("self.wait(", 0) == 0 || l.find(".resume_updating(") != std::string::npos)) go_through();
        if (!new_sampled || inside > 0 || symbolic) return;  // Manim calls the function now: a loop variable in it has its value of now
        EvalInfo info;
        EvalOptions o;
        if (l.rfind("self.play(", 0) == 0) { o.no_traces = true; o.each_frame = [](double, const std::map<std::string, MobPtr>&) {}; }
        const auto began = std::chrono::steady_clock::now();
        engine(lines, info, o);
        engine_time += std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count();
    }
    std::string new_name(const std::string& cls) {
        std::string b;
        for (size_t k = 0; k < cls.size(); ++k) {
            if (k && std::isupper((unsigned char)cls[k]) && (std::islower((unsigned char)cls[k - 1]) || std::isdigit((unsigned char)cls[k - 1]))) b += '_';
            b += (char)std::tolower((unsigned char)cls[k]);
        }
        b += "_" + std::to_string(++counts[b]);
        names.insert(b);
        return b;
    }
    static void flat(const std::vector<V>& items, std::vector<V>& out) {
        for (auto& a : items) {
            if (a.t == T::List || a.t == T::Tuple) flat(a.as<ListObj>().v, out);
            else if (a.t == T::Iter) flat(items_of(a), out);
            else out.push_back(a);
        }
    }
    static std::vector<V> flat(const std::vector<V>& items) { std::vector<V> out; flat(items, out); return out; }
    static std::vector<V> mobs(const std::vector<V>& items) { std::vector<V> out; for (auto& a : flat(items)) if (a.t == T::Mob) out.push_back(a); return out; }
    // Mobject._insert_submobjects: a mobject is a member once (given twice, the last place counts); one that is there moves
    static void put_members(MobObj& m, const std::vector<V>& given, long long at, bool counted = false) {
        std::vector<V> add;
        for (size_t i = 0; i < given.size(); ++i) {
            bool again = false;
            for (size_t j = i + 1; j < given.size(); ++j) again |= given[j].o == given[i].o;
            if (!again) add.push_back(given[i]);
        }
        long long n = (long long)m.members.size(), to = at < 0 && !counted ? n : std::clamp(at >= 0 ? at : n + at, 0LL, n);
        for (auto& a : add)
            for (size_t k = m.members.size(); k-- > 0;)
                if (m.members[k].o == a.o) { m.members.erase(m.members.begin() + (long long)k); if ((long long)k < to) --to; }
        m.members.insert(m.members.begin() + std::clamp(to, 0LL, (long long)m.members.size()), add.begin(), add.end());
    }
    V new_mob(const std::string& text, bool inl) {
        auto m = std::make_shared<MobObj>();
        m->cls = mob_classes["VMobject"];
        m->text = text;
        m->inl = inl;
        return object(T::Mob, m);
    }
    void picture(V& v) {  // ImageMobject(...)
        if (v.t == T::Str) { std::error_code ec; fs::path f = fs::u8path(text(v)); if (fs::is_regular_file(f, ec)) { f = fs::weakly_canonical(f, ec); v = str(f.generic_u8string()); } return; }
        if (v.t == T::Arr || v.t == T::List || v.t == T::Tuple) {
            V a = array_of(v);
            auto& s = a.as<ArrObj>().shape;
            if (s.size() < 2 || s[0] * s[1] > 4096) throw Unsupported("a computed picture");
        }
    }
    // element_to_mobject=lambda s: Text(s, font="Arial"): the engine reads it. Any other function of the script is called for each entry.
    static bool plain_element(const NodeP& f) {
        if (f->k == K::Name) return f->s == "Text" || f->s == "Paragraph" || f->s == "Tex" || f->s == "MathTex" || f->s == "Integer" || f->s == "DecimalNumber";
        if (f->k != K::Lambda || f->params.size() != 1) return false;
        const NodeP& c = f->a[0];
        if (c->k != K::Call || c->a[0]->k != K::Name || !plain_element(c->a[0]) || c->b.size() != 1 || c->b[0]->k != K::Name || c->b[0]->id != f->params[0].id) return false;
        std::function<bool(const NodeP&)> fixed = [&](const NodeP& n) {
            if (!n) return true;
            if (n->k == K::Call || n->k == K::FStr || (n->k == K::Name && n->id == f->params[0].id)) return false;
            for (auto* v : {&n->a, &n->b, &n->c, &n->d}) for (auto& y : *v) if (!fixed(y)) return false;
            return true;
        };
        for (auto& k : c->c) if (k->s.empty() || !fixed(k)) return false;
        return true;
    }
    bool make_elements(Args& x) {
        const V* f = x.key("element_to_mobject");
        if (!f || f->t != T::Func || plain_element(f->as<FuncObj>().def)) return false;
        const V make = *f, *given = x.get(0, x.key("table") ? "table" : "matrix"), *config = x.key("element_to_mobject_config");
        if (!given) return false;
        std::vector<V> rows;
        for (auto& row : items_of(*given)) {
            std::vector<V> made;
            for (auto& item : items_of(row)) {
                Args one{{item}, {}};
                if (config && config->t == T::Dict) for (auto& [k, v] : config->as<DictObj>().items) one.k.emplace_back(text(k), v);
                made.push_back(invoke(make, one));
            }
            rows.push_back(list(made));
        }
        const V all = list(rows);
        Kwargs rest;
        for (auto& [k, v] : x.k) if (k != "element_to_mobject" && k != "element_to_mobject_config" && k != "table" && k != "matrix") rest.emplace_back(k, v);
        if (x.a.empty()) x.a.push_back(all); else x.a[0] = all;
        x.k = rest;
        return true;
    }
    void mob_init(const V& self, Args x) {
        auto& m = self.as<MobObj>();
        std::string cls = m.cls->manim;
        for (auto& a : x.a) if (a.t == T::Iter) a = list(items_of(a));  // (a generator is gone through once, by whoever comes first)
        if ((cls == "Table" || cls == "Matrix") && make_elements(x)) cls = "Mobject" + cls;
        if (cls == "ImageMobject") { if (!x.a.empty()) picture(x.a[0]); else for (auto& [k, v] : x.k) if (k == "filename_or_array") picture(v); }
        if (!class_defaults.empty() && inside > 0) {  // (a statement gets them when it is read)
            auto it = manim_api().mobjects.find(cls);
            Kwargs all;
            if (auto own = class_defaults.find(cls); own != class_defaults.end()) all = own->second;
            for (auto& [base, handed] : default_bases(cls))
                if (auto of = class_defaults.find(base); of != class_defaults.end())
                    for (auto& kv : of->second)
                        if (!handed.count(kv.first) && std::none_of(all.begin(), all.end(), [&](auto& a) { return a.first == kv.first; })) all.push_back(kv);
            for (auto& [k, v] : all) {
                bool have = x.key(k.c_str()) != nullptr;
                size_t at = 0;
                if (it != manim_api().mobjects.end()) for (auto& p : it->second.params) { if (p.variadic || at >= x.a.size()) break; have |= p.name == k; ++at; }
                if (!have) x.k.emplace_back(k, v);
            }
        }
        m.kwargs = x.k;
        auto api = manim_api().mobjects.find(cls);
        if (api != manim_api().mobjects.end()) {
            size_t at = 0;
            for (auto& p : api->second.params) {
                if (p.variadic) continue;
                if (at >= x.a.size()) break;
                bool have = false;
                for (auto& [k, v] : m.kwargs) have |= k == p.name;
                if (!have) m.kwargs.emplace_back(p.name, x.a[at]);
                ++at;
            }
        }
        std::vector<V> nodes, edges;
        const bool graph = cls == "Graph" || cls == "DiGraph";
        if (graph) {
            for (auto& [k, v] : m.kwargs) if (k == "vertices" || k == "edges") (k == "edges" ? edges : nodes) = all_items(v);
            for (size_t k = 0; k < 2; ++k) {  // (a range, dict keys)
                if (k < x.a.size()) x.a[k] = list(k ? edges : nodes);
                for (auto& [name, v] : x.k) if (name == (k ? "edges" : "vertices")) v = list(k ? edges : nodes);
            }
            graph_arguments({"vertices", "edges", "labels", "label_fill_color", "layout", "layout_scale", "layout_config"}, x, nodes);
        }
        const std::string call = cls + "(" + (graph ? graph_args(x) : numbers_text(x)) + ")";
        m.inl = inside > 0;
        if (m.inl) m.text = call;
        else { m.text = new_name(cls); emit(m.text + " = " + call); }
        if (graph) put_graph_parts(m, nodes, edges);
        if (cls == "MathTex" || cls == "Tex" || cls == "SingleStringMathTex") {  // MathTex.tex_string: the strings, joined
            const V* by = x.key("arg_separator");
            std::string tex, sep = by && by->t == T::Str ? text(*by) : cls == "MathTex" ? " " : "";
            bool known = !x.a.empty();
            for (size_t k = 0; k < x.a.size(); ++k) { known = known && x.a[k].t == T::Str; if (known) tex += (k ? sep : "") + text(x.a[k]); }
            if (known) m.attrs["tex_string"] = str(tex);
        }
        if (cls == "VDict") m.members = mobs(x.a);
        if (cls == "VGroup" || cls == "Group") { m.tracked = true; insert_members(m, 0, mobs(x.a)); }
        if (cls == "ValueTracker" || cls == "ComplexValueTracker") {
            m.tracker = true;
            const V* v = x.get(0, "value");
            m.value = v ? *v : integer(0);
            trackers.push_back(self);
        }
        if (const V* g = m.cls->own ? m.cls->find("generate_points") : nullptr) {  // Mobject.__init__ calls it
            if (cls != "VMobject" && cls != "Mobject" && cls != "VGroup" && cls != "Group") throw Unsupported("generate_points of a class made from " + cls);
            invoke(bind(*g, self, m.cls.get()), {});
        }
    }
    std::vector<std::weak_ptr<MobObj>> parts_made;
    // ---- Graph, DiGraph: g.vertices and g.edges are dicts of the script (the keys in Manim's order), the values parts: g[(1, 2)]
    // The arguments as they are written: a layout that is a function is called here, once (_determine_graph_layout), and
    // becomes the dict of positions it gives.
    bool graph_text = false;  // tuples stay tuples in the text
    size_t group_line = 0;    // the text had so many lines when a method of a graph gave back a group ...
    std::string group_instead;  // ... and this stands in its last line when the script throws the group away
    std::string graph_args(const Args& x) {
        struct Tuples { bool& on; bool was; ~Tuples() { on = was; } } t{graph_text, graph_text};
        graph_text = true;
        return args_text(x);
    }
    void graph_arguments(const std::vector<std::string>& names, Args& x, const std::vector<V>& nodes) {
        auto given = [&](const char* n) -> V {
            size_t i = (size_t)(std::find(names.begin(), names.end(), n) - names.begin());
            if (i < names.size() && i < x.a.size()) return x.a[i];
            const V* v = x.key(n);
            return v ? *v : none();
        };
        V f = given("layout");
        if (f.t != T::Func && f.t != T::Native) return;
        Args call{{list(nodes)}, {}};
        V scale = given("layout_scale"), config = given("layout_config");
        call.k.emplace_back("scale", scale.t == T::None ? integer(2) : scale);
        if (config.t == T::Dict) for (auto& [k, v] : config.as<DictObj>().items) call.k.emplace_back(text(k), v);
        for (const char* n : {"partitions", "root_vertex"}) if (V v = given(n); v.t != T::None && !call.key(n)) call.k.emplace_back(n, v);
        V places;
        try { places = invoke(f, call); }
        catch (PyError& e) { if (e.type == "AttributeError" || e.type == "TypeError") throw Unsupported("a layout function that asks the networkx graph"); throw; }
        if (places.t != T::Dict) throw Unsupported("a layout function that gives no dict");
        V d = dict();
        for (auto& [k, v] : places.as<DictObj>().items) d.as<DictObj>().set(k, array_as_floats(v));
        size_t i = (size_t)(std::find(names.begin(), names.end(), "layout") - names.begin());
        if (i < x.a.size()) { x.a.resize(i); x.a.push_back(d); }
        Kwargs left;
        for (auto& [k, v] : x.k) if (k == "layout") left.emplace_back(k, d); else if (k != "layout_scale" && k != "layout_config" && k != "partitions" && k != "root_vertex") left.emplace_back(k, v);
        x.k = left;
    }
    V array_as_floats(const V& v) {
        std::vector<V> out;
        for (auto& c : all_items(v)) out.push_back(real(to_real(c)));
        return list(out);
    }
    V graph_part(MobObj& m, const V& key) { return new_mob(m.text + "[" + key_text(key) + "]", m.inl); }
    void put_graph_parts(MobObj& m, const std::vector<V>& nodes, const std::vector<V>& edges) {
        m.attrs["vertices"] = dict();
        m.attrs["edges"] = dict();
        m.graph = true;
        for (auto& v : nodes) m.attrs["vertices"].as<DictObj>().set(v, graph_part(m, v));
        for (auto& e : edges) { V key = list(all_items(e), T::Tuple); m.attrs["edges"].as<DictObj>().set(key, graph_part(m, key)); }
    }
    static bool graph_edit(const std::string& n) { return n == "add_vertices" || n == "add_edges" || n == "remove_vertices" || n == "remove_edges" || n == "change_layout"; }
    // a method that changes the graph: its arguments as they are written; gives the parts it adds
    std::vector<V> edit_graph(MobObj& m, const std::string& n, Args& x) {
        auto& vertices = m.attrs["vertices"].as<DictObj>();
        auto& edges = m.attrs["edges"].as<DictObj>();
        std::vector<V> added, nodes;
        auto add = [&](DictObj& to, const V& key) { if (!to.find(key)) to.set(key, graph_part(m, key)); added.push_back(*to.find(key)); };
        if (n == "change_layout") {
            for (auto& [k, v] : vertices.items) nodes.push_back(k);
            graph_arguments({"layout", "layout_scale", "layout_config", "partitions", "root_vertex"}, x, nodes);
        } else if (n == "add_vertices") for (auto& v : x.a) add(vertices, v);
        else if (n == "add_edges") {
            std::vector<V> ends;  // for v in set(it.chain(*edges)): small numbers come in their order
            for (auto& e : x.a) for (auto& v : all_items(e)) if (!vertices.find(v) && std::none_of(ends.begin(), ends.end(), [&](const V& u) { return same(u, v); })) ends.push_back(v);
            if (std::all_of(ends.begin(), ends.end(), [](const V& v) { return v.t == T::Int; })) std::sort(ends.begin(), ends.end(), [](const V& a, const V& b) { return a.i < b.i; });
            for (auto& v : ends) add(vertices, v);
            for (auto& e : x.a) add(edges, list(all_items(e), T::Tuple));
        } else if (n == "remove_vertices") {
            for (auto& v : x.a) {
                vertices.erase(v);
                std::vector<V> gone;
                for (auto& [e, p] : edges.items) for (auto& u : e.as<ListObj>().v) if (same(u, v)) { gone.push_back(e); break; }
                for (auto& e : gone) edges.erase(e);
            }
        } else for (auto& e : x.a) edges.erase(list(all_items(e), T::Tuple));
        return added;
    }
    V make_group(const std::vector<V>& members) { Args x{members, {}}; return instance(object(T::Class, mob_classes["VGroup"]), x); }
    V graph_call(const V& o, const std::string& n, Args x) {
        auto& m = o.as<MobObj>();
        std::vector<V> added = edit_graph(m, n, x);
        const std::string call = m.text + "." + n + "(" + graph_args(x) + ")";
        if (n == "change_layout") { emit(call); return o; }
        if (n == "add_vertices") { emit(call); return list(added); }
        V r;
        if (n == "add_edges") {
            emit(call);
            r = make_group(added);
            group_instead.clear();
        } else {  // the engine gives the group of what was removed
            r = new_mob(new_name("VGroup"), false);
            emit(r.as<MobObj>().text + " = " + call);
            group_instead = call;
        }
        group_line = lines.size();
        return r;
    }
    void forget_group(const V& v) {  // g.add_edges(...) as a statement: what it gives back is not written down
        if (v.t != T::Mob || !group_line || lines.size() != group_line || lines.back().rfind(v.as<MobObj>().text + " = ", 0) != 0) return;
        lines.pop_back();
        if (!group_instead.empty()) lines.push_back(group_instead);
        group_line = 0;
    }
    V part(const V& owner, const std::string& name, const std::string& suffix, bool is_name) {
        auto& o = owner.as<MobObj>();
        V p = new_mob(o.text + (is_name ? "." + name : suffix), o.inl);
        auto& m = p.as<MobObj>();
        m.owner = owner;
        m.part = name;
        m.has_part = is_name;
        if (inside == 0 && !symbolic) parts_made.push_back(std::static_pointer_cast<MobObj>(p.o));
        return p;
    }
    // ---- a copy (or the target) of an object of a class of the script: of that class, with its attributes. One that is a
    // member of the object is the same member of the copy.
    static bool path_to(const V& from, const V& m, std::string& path) {
        if (from.o == m.o) return true;
        auto& l = from.as<MobObj>().members;
        for (size_t k = 0; k < l.size(); ++k) if (l[k].t == T::Mob) {
            const std::string old = path;
            path += "[" + std::to_string(k) + "]";
            if (path_to(l[k], m, path)) return true;
            path = old;
        }
        return false;
    }
    V mapped(const V& o, const V& r, const V& v) {
        if (v.t == T::Mob) {
            std::string path;
            const std::string &own = o.as<MobObj>().text, &t = v.as<MobObj>().text;
            if (!own.empty() && t.size() > own.size() && t[own.size()] == '[' && t.compare(0, own.size(), own) == 0) path = t.substr(own.size());  // (o is a copy itself)
            else if (!path_to(o, v, path)) return v;
            return path.empty() ? r : twin(v, r.as<MobObj>().text + path);
        }
        if (v.t == T::List || v.t == T::Tuple) { std::vector<V> l; for (auto& x : v.as<ListObj>().v) l.push_back(mapped(o, r, x)); return list(std::move(l), v.t); }
        if (v.t == T::Dict) { V d = dict(); for (auto& [k, x] : v.as<DictObj>().items) d.as<DictObj>().set(k, mapped(o, r, x)); return d; }
        return v;
    }
    static void as_copy(const V& o, const V& r) { auto &m = o.as<MobObj>(), &w = r.as<MobObj>(); w.cls = m.cls; w.kwargs = m.kwargs; }
    void map_attrs(const V& o, const V& r) { for (auto& [k, v] : o.as<MobObj>().attrs) if (k != "target" && k != "saved_state") r.as<MobObj>().attrs[k] = mapped(o, r, v); }
    V twin(const V& o, const std::string& text) {
        V r = new_mob(text, o.as<MobObj>().inl);
        as_copy(o, r);
        map_attrs(o, r);
        return r;
    }
    static bool own_method(const ClassObj& c, const std::string& n) { const V* v = c.own ? c.find(n) : nullptr; return v && v->t == T::Func; }
    // box.animate.highlight(): a method of the script's class works on the target, box.target; the animation is MoveToTarget(box)
    V on_target(const V& builder, const std::string& n, Args& x) {
        auto& b = builder.as<BuilderObj>();
        auto& m = b.owner.as<MobObj>();
        if (b.target.t != T::Mob) {
            const std::string head = m.text + ".animate";
            std::string options;
            if (b.text.compare(head.size(), 1, "(") == 0) {
                int d = 0;
                size_t e = head.size();
                do { d += b.text[e] == '('; d -= b.text[e] == ')'; ++e; } while (d > 0 && e < b.text.size());
                options = b.text.substr(head.size() + 1, e - head.size() - 2);
            }
            b.target = mob_call(b.owner, "generate_target", {});
            b.text = "MoveToTarget(" + m.text + (options.empty() ? "" : ", " + options) + ")";
            for (auto& [name, args] : b.targets) mob_call(b.target, name, Args{args, {}});
        }
        invoke(attribute(b.target, n), x);
        return builder;
    }
    V mob_attribute(const V& o, const std::string& n, bool dunder) {
        auto& m = o.as<MobObj>();
        auto it = m.attrs.find(n);
        if (it != m.attrs.end()) return it->second;
        if (const V* v = m.cls->find(n)) return bind(*v, o, m.cls.get());
        if (m.has_part && n == "__self__") return m.owner;  // always(m.next_to, ...)
        if (m.has_part && n == "__name__") return str(m.part);
        if (dunder) { if (n == "__class__") return object(T::Class, m.cls); if (n == "__dict__") throw Unsupported(n); return unset(); }
        if (n == "animate") {
            auto b = std::make_shared<BuilderObj>();
            b->text = m.text + ".animate";
            b->owner = o;
            b->born = lines.size();
            builders.push_back(b);
            return object(T::Builder, b);
        }
        if (n == "submobjects" && m.members.empty() && !m.tracked && !m.inl && inside == 0 && !symbolic && !recording) {  // the letters of a Text
            V l = list(children(o));
            l.as<ListObj>().owner = o;
            return l;
        }
        if ((n == "submobjects" || n == "submobjects_list") && !m.members.empty()) { V l = list(m.members); l.as<ListObj>().owner = o; return l; }
        if (n == "pixel_array" && m.cls->manim == "ImageMobject") throw Unsupported("the pixels of a picture");
        if (n == "submobjects" && m.cls->manim != "Graph" && m.cls->manim != "DiGraph" && m.cls->manim != "VDict" && m.cls->manim != "SampleSpace") {  // what the engine made (the shapes of an SVGMobject, the letters of a Text): its members as parts
            if (inside == 0 && !symbolic && !m.inl) { V l = submobject_list(o); l.as<ListObj>().owner = o; return l; }
            if (pointless(m.cls->manim)) return o;  // (without points of its own m.submobjects[k] is m[k])
        }
        if ((n == "text" || n == "original_text") && (m.cls->manim == "Text" || m.cls->manim == "MarkupText")) {
            // Text.__init__ ends with self.text = text_without_tabs.replace(" ", "").replace("\n", ""); original_text is the argument
            const V* given = nullptr;
            for (auto& [k, v] : m.kwargs) if (k == "text" && v.t == T::Str) given = &v;
            if (given && n == "original_text") return *given;
            if (given) {
                std::string out;
                for (char c : given->as<StrObj>().s) if (c != ' ' && c != '\n' && c != '\t') out += c;  // (a tab became blanks first)
                return str(out);
            }
        }
        if (n == "points" && !symbolic) if (V p = points_now(o); p.t != T::Unset) return p;
        // (.label is never the text the constructor got: LabeledLine.label is the Label, BraceLabel.label and Variable.label the formula)
        if (!m.text.empty() && (n == "color" || n == "fill_color" || n == "stroke_color")) return value_call(o, "get_" + n, {});  // (it may have been set since)
        if ((n == "x_range" || n == "y_range" || n == "z_range") &&
            (m.cls->manim == "Axes" || m.cls->manim == "ThreeDAxes" || m.cls->manim == "NumberPlane" || m.cls->manim == "NumberLine"))
            for (auto& [k, v] : m.kwargs)
                if (k == n && (v.t == T::List || v.t == T::Tuple) && v.as<ListObj>().v.size() == 2)
                    return list({v.as<ListObj>().v[0], v.as<ListObj>().v[1], integer(1)});  // x_range = [*x_range, default_step]
        if (!kNumberAttrs.count(n) && n != "label") for (auto& [k, v] : m.kwargs) if (k == n && v.t != T::Mob) return v;
        if (now && n == "submobjects") return list(all_items(o));
        if (n == "points" && inside == 0 && !symbolic && !recording && !now) return points_of(o);
        if (kNumberAttrs.count(n) || kStoredAttrs.count(n)) return read_now(m, "." + n);
        if (n == "tex_string" && !m.inl) { std::string tex = tex_of(m.text); if (!tex.empty()) return str(tex); }
        return part(o, n, "", true);
    }
    bool three_numbers(const V& v) {
        const auto all = all_items(v);
        return all.size() == 3 && std::all_of(all.begin(), all.end(), [](const V& c) { return c.number(); });
    }
    void mob_set(const V& o, const std::string& n, const V& v) {
        auto& m = o.as<MobObj>();
        if (n == "pixel_array" && m.cls->manim == "ImageMobject") throw Unsupported("the pixels of a picture");
        if (n == "points" && !m.text.empty() && (now || m.inl || recording || inside > 0 || symbolic) && (v.t == T::Arr || v.t == T::List)) { mob_call(o, "set_points", Args{{v}, {}}); return; }
        if (n == "submobjects" && !m.text.empty() && (v.t == T::List || v.t == T::Tuple)) { members_set(o, v.as<ListObj>().v); return; }
        if (n != "points" || m.inl) m.attrs[n] = v;  // (points: they are read again, another call may move them)
        if (m.inl && (kMobAttrs.count(n) || kNumberAttrs.count(n)) && v.t != T::Mob && v.t != T::Func)  // polygon.stroke_width = 1 in an always_redraw
            m.text += n == "points" ? ".set_points(" + text_of(v) + ")" : ".set(" + n + "=" + text_of(v) + ")";
        if (n[0] == '_' || m.inl || m.text.empty()) return;  // (no text yet: before super().__init__())
        bool plain_value = v.t == T::Mob || v.t == T::Bool || (v.t == T::Int && !v.np) || v.t == T::Float || v.t == T::Str || v.t == T::Arr || v.t == T::List || v.t == T::Tuple || v.t == T::Sym
                           || (v.t == T::Named && (n == "joint_type" || n == "cap_style"));
        if (v.t == T::Mob && (n == "target" || n == "saved_state")) {  // what MoveToTarget / Restore go to
            std::string line = m.text + "." + n + " = " + text_of(v);
            if (now) throw Unsupported("setting the " + n + " of a mobject in an updater");
            if (recording) recording->push_back(line); else emit(line);
        }
        if (!plain_value || v.t == T::Mob) return;
        const bool camera = m.text == "self.camera" && n == "background_color";  // (a colour is a text, but not the script's own)
        const bool state = !camera && !kMobAttrs.count(n) && !kNumberAttrs.count(n) && !kStoredAttrs.count(n);  // what the script keeps on it: the engine has numbers and points
        if (state && (v.t == T::Str || ((v.t == T::Arr || v.t == T::List || v.t == T::Tuple) && !three_numbers(v)))) return;
        if (m.cls->own && !kMobAttrs.count(n) && !kNumberAttrs.count(n)) return;
        std::string line = now ? m.text + ".set(" + n + "=" + text_of(v) + ")" : m.text + "." + n + " = " + text_of(v);
        if (recording) recording->push_back(line); else emit(line);
    }
    V mob_item(const V& o, const V& k) {
        auto& m = o.as<MobObj>();
        if (m.graph) {
            for (const char* n : {"vertices", "edges"}) if (V* v = m.attrs[n].as<DictObj>().find(k)) return *v;
            raise("ValueError", "Could not find " + str_of(k, false) + " in vertices or edges");
        }
        if (m.tracked && !m.members.empty() && k.t == T::Int) return m.members[place(k, m.members.size(), "list")];
        if (k.t == T::Slice) {
            auto& s = k.as<SliceObj>();
            auto t = [&](const V& x) { return x.t == T::None ? std::string() : text_of(x); };
            std::string r = t(s.from) + ":" + t(s.to) + ":" + t(s.step);
            if (s.step.t == T::None) while (!r.empty() && r.back() == ':') r.pop_back();
            if (r.find(':') == std::string::npos) r += ":";  // g[1:] stays a slice (g[1] is one member)
            V p = part(o, "", "[" + r + "]", false);
            if (m.tracked && !m.members.empty()) {  // Mobject.__getitem__: a group of the same members
                p.as<MobObj>().members = cut(m.members, k);
                p.as<MobObj>().tracked = true;
            }
            return p;
        }
        return part(o, "", "[" + text_of(k) + "]", false);
    }
    // m.points as an array: what the engine has at this place of the script. Unset: not to be had (the object is being changed by
    // a function that is read, or is an expression itself)
    std::map<std::string, V> points_known;
    V points_now(const V& o, bool family = false) {
        auto& m = o.as<MobObj>();
        const size_t end = m.text.find_first_of(".[");
        if (now) {
            MobPtr p = object_now(m);
            if (!p) return unset();
            std::vector<V> rows;
            std::function<void(const VMobject&)> add = [&](const VMobject& x) {
                for (auto& q : x.points) rows.push_back(list({real(q.x), real(q.y), real(q.z)}));
                if (family) for (auto& c : x.submobjects) add(*c);
            };
            add(*p);
            return rows.empty() ? array_new({0, 3}) : array_of(list(rows), 'f');
        }
        if (m.inl || !names.count(m.text.substr(0, end))) return unset();
        if (recording) for (auto& r : *recording) if (r.find(m.text.substr(0, end)) != std::string::npos) return unset();
        const std::string key = std::to_string(lines.size()) + (family ? "|all|" : "|own|") + m.text;
        auto known = points_known.find(key);
        if (known == points_known.end()) {
            EvalInfo info;
            const auto began = std::chrono::steady_clock::now();
            auto body = lines;  // (an object is built just before the step after it: there has to be one)
            body.push_back("probe__ = ValueTracker(0)");
            body.push_back("self.add(probe__)");
            engine(body, info);
            engine_time += std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count();
            auto whole = [&](const std::string& id) -> MobPtr { auto f = info.objects.find(id); return f == info.objects.end() ? nullptr : f->second; };
            MobPtr p = whole(m.text);
            if (!p && end != std::string::npos) p = object_part(whole, m.text);
            if (!p) return unset();
            std::vector<V> rows;
            std::function<void(const VMobject&)> add = [&](const VMobject& x) {
                for (auto& q : x.points) rows.push_back(array_of(list({real(q.x), real(q.y), real(q.z)}), 'f'));
                if (family) for (auto& c : x.submobjects) add(*c);
            };
            add(*p);
            known = points_known.emplace(key, rows.empty() ? array_new({0, 3}) : array_of(list(rows), 'f')).first;
        }
        Args none_;
        return array_attr(known->second, "copy").as<NativeObj>().f(none_);
    }
    V value_call(const V& o, const std::string& n, const Args& x) {
        auto& m = o.as<MobObj>();
        if (n == "get_value" && m.tracker && now && !symbolic) return read_now(m, ".get_value()");
        if (n == "get_value" && m.tracker && !symbolic) {
            if (std::none_of(read.begin(), read.end(), [&](const V& r) { return r.o == o.o; })) read.push_back(o);
            if (m.moves && !inside) return symbol(m.text + ".get_value()", true);  // (an updater changes it: the engine knows)
            return m.value;
        }
        if ((n == "c2p" || n == "coords_to_point") && x.a.size() == 1 && x.a[0].t == T::Arr && x.a[0].as<ArrObj>().shape.size() == 2) {
            auto& a = x.a[0].as<ArrObj>();
            std::vector<V> out;
            if (a.kind == 'f') {
                size_t rows = (size_t)a.shape[0], cols = (size_t)a.shape[1];
                out.reserve(rows);
                const std::string head = m.text + ".c2p(";
                for (size_t r = 0; r < rows; ++r) {
                    std::string s = head;
                    for (size_t c = 0; c < cols; ++c) { if (c) s += ", "; s += num((*a.d)[(size_t)((long long)a.off + (long long)r * a.stride[0] + (long long)c * a.stride[1])]); }
                    out.push_back(symbol(s + ")", true));
                }
                return list(std::move(out));
            }
            for (auto& r : array_rows(x.a[0])) out.push_back(symbol(m.text + ".c2p(" + args_text(array_rows(r)) + ")", true));
            return list(std::move(out));
        }
        if ((n == "get_points" || n == "get_all_points") && !symbolic && x.a.empty() && x.k.empty()) if (V p = points_now(o, n == "get_all_points"); p.t != T::Unset) return p;
        if ((n == "get_vertices" || n == "get_start_anchors" || n == "get_end_anchors") && !symbolic && x.a.empty() && x.k.empty())  // points[::4], points[3::4]
            if (V p = points_now(o); p.t == T::Arr) {
                auto s = std::make_shared<SliceObj>();
                s->from = integer(n == "get_end_anchors" ? 3 : 0);
                s->to = none();
                s->step = integer(4);
                return array_item(p, object(T::Slice, s));
            }
        if (n == "get_start_and_end" && x.a.empty() && x.k.empty())  // s, e = line.get_start_and_end()
            return list({read_now(m, ".get_start()"), read_now(m, ".get_end()")}, T::Tuple);
        return read_now(m, "." + n + "(" + args_text(x) + ")");
    }
    // ---- while an updater runs in the engine's frame: what it recorded is done first, then the engine is asked
    void do_recorded() {
        for (; recording && applied < recording->size(); ++applied) apply_statements(*now_mob, std::string((*recording)[applied]), *now, now_name);
    }
    MobPtr object_now(const MobObj& m) {
        do_recorded();
        if (!m.inl) return now->lookup(m.text);
        auto x = VMobject::make("VMobject");
        apply_statements(*x, "made__.become(" + m.text + ")", *now, "made__");
        return x;
    }
    // m.get_center(), m.width: the expression, or in an updater that runs in the engine's frame the number or point it is now
    V read_now(const MobObj& m, const std::string& suffix) {
        if (!now || symbolic) return symbol(m.text + suffix, true);
        std::vector<double> d;
        try {
            BuildCtx c = *now;
            MobPtr made;
            if (m.inl) {
                made = object_now(m);
                c.lookup = [&, before = now->lookup](const std::string& id) -> MobPtr {
                    if (id.rfind("made__", 0) != 0) return before(id);
                    return id == "made__" ? made : object_part([&](const std::string&) { return made; }, id);
                };
            } else do_recorded();
            if (point_list(suffix)) {
                auto line = VMobject::make("VMobject");
                apply_statements(*line, "line__.set_points_as_corners(" + (m.inl ? "made__" : m.text) + suffix + ")", c, "line__");
                std::vector<V> rows;
                for (size_t i = 0; i <= line->points.size() && !line->points.empty(); i += 4) {
                    const Vec3 q = i < line->points.size() ? line->points[i] : line->points.back();
                    rows.push_back(list({real(q.x), real(q.y), real(q.z)}));
                }
                return array_of(list(rows), 'f');
            }
            if (live_numbers((m.inl ? "made__" : m.text) + suffix, c, d)) return d.size() == 1 ? real(d[0], true) : array_of(list({real(d[0]), real(d[1]), real(d[2])}), 'f');
        } catch (std::exception&) {}
        return symbol(m.text + suffix, true);
    }
    // The methods that return an animation: Table.create, BraceLabel.creation_anim ...
    static bool gives_animation(const std::string& cls, const std::string& n) {
        const bool table = cls.size() >= 5 && cls.compare(cls.size() - 5, 5, "Table") == 0;
        return (n == "create" && (table || cls == "ManimBanner" || cls == "StreamLines")) || (n == "expand" && cls == "ManimBanner") ||
               (n == "creation_anim" && (cls == "BraceLabel" || cls == "BraceText")) || (n == "end_animation" && cls == "StreamLines");
    }
    V mob_call(const V& o, const std::string& n, Args x) {
        auto& m = o.as<MobObj>();
        if (x.a.empty() && x.k.empty()) {  // for t in line.get_tick_marks(), for axis in ax.get_axes(): the parts themselves
            if (n == "get_tick_marks") return part(o, "ticks", "", true);
            if (n == "get_axes" || n == "get_x_axis" || n == "get_y_axis" || n == "get_z_axis") return part(o, n.substr(4), "", true);
        }
        if (m.tracker && n == "set_value" && !x.a.empty()) m.value = x.a[0];
        else if (m.tracker && n == "increment_value" && !x.a.empty()) m.value = binary(Op::Add, m.value, x.a[0]);
        for (auto& a : x.a) if (a.t == T::Iter) a = list(items_of(a));
        if (n == "add_updater") {
            const V* f = x.get(0, "update_function");
            if (!f) raise("TypeError", "add_updater() missing 1 required positional argument: 'update_function'");
            std::string more;  // index and call_updater
            for (size_t i = 1; i < x.a.size() && i < 3; ++i) more += std::string(i == 1 ? ", index=" : ", call_updater=") + text_of(x.a[i]);
            for (auto& [k, v] : x.k) if (k == "index" || k == "call_updater") more += ", " + k + "=" + text_of(v);
            return add_updater(o, *f, more);
        }
        if (n == "remove_updater" && !now && !symbolic && !recording && !x.a.empty()) return remove_updater(o, x.a[0]);
        if (now && m.tracked && (n == "add" || n == "add_to_back" || n == "insert" || n == "remove")) { m.tracked = false; m.members.clear(); }  // the engine knows its members
        if (n == "auto_zoom" && m.text == "self.camera") {  // MovingCamera.auto_zoom: an animation of the frame, or (animate=False) done at once
            const V* animate = x.get(3, "animate");
            if (!animate || truth(*animate)) {
                auto b = std::make_shared<BuilderObj>();
                b->text = m.text + ".auto_zoom(" + args_text(x) + ")";
                b->owner = attribute(o, "frame");
                b->targets.emplace_back(n, x.a);
                return object(T::Builder, b);
            }
        }
        if (n == "update") {  // what the updaters do, once, here (the engine runs them at every frame besides)
            for (auto& f : std::vector<V>(m.updaters)) {
                try { run_updater(o, f, nullptr); }
                catch (PyError& e) { if (e.type == "NeedsEngine") throw; note(m.text + ".update(): " + e.type + ": " + e.text.substr(0, 120) + "; left out"); }
            }
            return o;
        }
        if ((n == "get_family" || n == "family_members_with_points") && inside == 0 && !symbolic && !m.inl) return family_list(o, n[0] == 'f');
        if (n == "get_updaters") return list(m.updaters);
        if (n == "get_pixel_array" && m.cls->manim == "ImageMobject") throw Unsupported("the pixels of a picture");
        if (n == "get_style") {  // b.set_style(**a.get_style()) (vectorized_mobject.py:434)
            V d = dict();
            for (const char* key : {"stroke_opacity", "stroke_width", "fill_color", "fill_opacity", "stroke_color"}) d.as<DictObj>().set(str(key), value_call(o, std::string("get_") + key, {}));
            return d;
        }
        if (gives_animation(m.cls->manim, n)) {  // self.play(table.create())
            auto a = std::make_shared<AnimObj>();
            a->cls = anim_classes["Create"];
            a->text = m.text + "." + n + "(" + args_text(x) + ")";
            a->args.a = {o};
            return object(T::Anim, a);
        }
        if (n == "index_of_part" && x.a.size() == 1 && x.a[0].t == T::Mob) {  // MathTex.index_of_part(m[2])
            const std::string& ref = x.a[0].as<MobObj>().text;
            size_t open = ref.rfind('[');
            if (open == m.text.size() && ref.compare(0, open, m.text) == 0 && ref.find_first_not_of("-0123456789", open + 1) == ref.size() - 1) {
                long long k = std::atoll(ref.c_str() + open + 1);
                return integer(k < 0 ? k + length(m.text) : k);
            }
        }
        if (n == "get_tex_string" && m.attrs.count("tex_string")) return m.attrs["tex_string"];
        if (n == "get_tex_string" && !m.inl) { std::string tex = tex_of(m.text); if (!tex.empty()) return str(tex); }
        if (n == "has_time_based_updater") { bool any = false; for (auto& f : m.updaters) any |= takes_dt(f); return boolean(any); }
        if (kValueMethods.count(n) || (n.rfind("get_", 0) == 0 && !is_maker(n)) || n.rfind("is_", 0) == 0) return value_call(o, n, x);
        if (n == "become" && x.a.size() == 1 && x.k.empty() && x.a[0].t == T::Mob && x.a[0].as<MobObj>().attrs.count("__copy_of__") && x.a[0].as<MobObj>().attrs["__copy_of__"].o == o.o) {
            x.a[0].as<MobObj>().attrs.erase("__copy_of__");
            --copies;
            return o;
        }
        if (n == "creation_anim" || ((n == "create" || n == "unwrite" || n == "expand") && (m.cls->manim == "ManimBanner" || (n == "create" && m.cls->manim.find("Table") != std::string::npos)))) {
            // methods that give an animation: table.create(), brace_label.creation_anim(), banner.create()
            auto a = std::make_shared<AnimObj>();
            a->cls = anim_classes[n == "unwrite" ? "Unwrite" : "Create"];
            a->text = m.text + "." + n + "(" + args_text(x) + ")";
            a->args = Args{{o}, x.k};
            return object(T::Anim, a);
        }
        if (n == "copy" && param && param == o.o && x.a.empty() && x.k.empty()) {
            // an updater that works on a copy of its mobject and gives it back (m = mob.copy(); ...; mob.become(m)): the calls
            // are those of the mobject itself. A copy that is not given back cannot be read this way (`copies` stays).
            V r = new_mob(m.text, false);
            r.as<MobObj>().attrs["__copy_of__"] = o;
            ++copies;
            return r;
        }
        if (is_maker(n)) {
            const std::string call = m.text + "." + n + "(" + numbers_text(x) + ")";
            V r = new_mob(call, true);
            auto& w = r.as<MobObj>();
            w.kwargs = x.k;
            if (n == "get_graph_label" || n == "get_secant_slope_group")  // label.dot is the Dot, group.dx_label the label: parts, not the keywords
                w.kwargs.erase(std::remove_if(w.kwargs.begin(), w.kwargs.end(), [](const auto& kv) { return kv.first == "dot" || kv.first == "dx_label"; }), w.kwargs.end());
            if (n == "copy" && m.cls->own) as_copy(o, r);
            if (!(inside > 0 || m.inl)) { std::string b = n; if (b != "copy") for (size_t p; (p = b.find("get_")) != std::string::npos;) b.erase(p, 4); w.inl = false; w.text = new_name(b); emit(w.text + " = " + call); }
            if (n == "copy" && m.cls->own) map_attrs(o, r);
            if (n == "generate_target" && m.cls->own) { m.attrs["target"] = twin(o, m.text + ".target"); return m.attrs["target"]; }
            if (n == "copy" && m.graph) {
                auto keys = [&](const char* k) { std::vector<V> v; for (auto& [a, b] : m.attrs[k].as<DictObj>().items) v.push_back(a); return v; };
                put_graph_parts(w, keys("vertices"), keys("edges"));
            }
            return r;
        }
        if ((n == "shuffle" || n == "shuffle_submobjects") && inside == 0 && !symbolic && !m.inl) {
            const V* r = x.get(0, "recursive");
            shuffle_members(o, r && truth(*r));
            return o;
        }
        if (n == "invert" && !m.tracked && x.a.empty() && x.k.empty() && inside == 0 && !symbolic && !m.inl &&
            std::any_of(parts_made.begin(), parts_made.end(), [&](const auto& w) { auto p = w.lock(); return p && p->owner.o == o.o; })) {
            auto now = children(o);  // (its parts are held by the script: they keep the letter they are)
            std::reverse(now.begin(), now.end());
            set_members(o, now);
            return o;
        }
        if (m.graph && graph_edit(n) && !recording && !m.inl) return graph_call(o, n, x);
        static const std::set<std::string> reorders{"sort", "sort_submobjects", "shuffle", "shuffle_submobjects", "become", "restore", "align_data",
            "align_submobjects", "add_n_more_submobjects", "null_point_align", "push_self_into_submobjects", "set_submobjects"};
        if (m.tracked && (n == "add" || n == "add_to_back")) insert_members(m, n == "add" ? (long long)m.members.size() : 0, mobs(x.a));
        else if (m.tracked && n == "insert" && x.a.size() == 2 && x.a[0].t == T::Int && x.a[1].t == T::Mob) insert_members(m, x.a[0].i, {x.a[1]});
        else if (m.tracked && n == "invert") { const V* r = x.get(0, "recursive"); invert_members(m, r && truth(*r)); }
        else if (reorders.count(n) || (m.tracked && n == "insert")) {  // from here on the engine is asked for the members
            m.tracked = false;
            if (n == "become" || n == "align_data") for (auto& a : x.a) if (a.t == T::Mob) a.as<MobObj>().tracked = false;  // (the argument is aligned too)
        }
        else if (n == "add" || n == "add_to_back" || n == "insert") { auto a = mobs(x.a); m.members.insert(m.members.end(), a.begin(), a.end()); }
        else if (n == "remove") m.members.erase(std::remove_if(m.members.begin(), m.members.end(), [&](const V& v) { for (auto& a : x.a) if (a.o == v.o) return true; return false; }), m.members.end());
        else if (n == "clear_updaters" || n == "remove_updater") m.updaters.clear();
        std::string t = m.text + "." + n + "(" + args_text(x) + ")";
        if (m.inl) m.text = t;
        else if (recording) recording->push_back(t);
        else emit(t);
        return o;
    }

    // ============================================================================================ updaters
    struct Moment {  // what is changed while a function is called for what it does
        Runner& r;
        std::vector<std::string>* rec;
        bool sym;
        int in;
        Moment(Runner& x, std::vector<std::string>* recording, bool symbolic, int more) : r(x), rec(x.recording), sym(x.symbolic), in(x.inside) {
            r.recording = recording;
            r.symbolic = symbolic;
            r.inside += more;
        }
        ~Moment() { r.recording = rec; r.symbolic = sym; r.inside = in; }
    };
    std::string read_updater(const V& f) {  // the updater as a lambda; throws when it computes with real numbers
        bool dt = takes_dt(f);
        std::vector<std::string> calls;
        {
            Moment now(*this, &calls, true, 1);  // (a mobject made in it is made at every frame: its text, not a name)
            Args x{{new_mob("mob", false)}, {}};
            if (dt) x.a.push_back(symbol("dt", true));
            struct Param { Runner& r; std::shared_ptr<Obj> p; int c; ~Param() { r.param = p; r.copies = c; } } kept{*this, param, copies};
            param = x.a[0].o;
            copies = 0;
            invoke(f, x);
            if (copies) raise("TypeError", "a copy of the mobject that is not given back");
        }
        const std::string head = dt ? "lambda mob, dt: " : "lambda mob: ";
        if (calls.empty()) return head + "None";
        std::vector<std::string> chain;  // calls on the mobject itself, one after the other, are one chain
        for (auto& c : calls) {
            if (!chain.empty() && c.rfind("mob.", 0) == 0 && chain.back().rfind("mob.", 0) == 0 && c.substr(0, c.find('(')).find('=') == std::string::npos) chain.back() += c.substr(3);
            else chain.push_back(c);
        }
        return head + (chain.size() == 1 ? chain[0] : "(" + joined(chain) + ")");
    }
    void run_updater(const V& mob, const V& f, std::vector<std::string>* calls) {
        if (takes_dt(f)) raise("TypeError", "an updater with dt that computes cannot be worked out beforehand");
        Moment now(*this, calls, false, calls ? 1 : 0);
        invoke(f, Args{{mob}, {}});
    }
    // What a function that is called later reads may be another thing then: a name that gets a new value after it was handed
    // over (or in the loop it is in), an attribute that several places set, data that an updater changes.
    struct Written { int line, from, to; };
    std::map<std::pair<const Node*, int>, std::vector<Written>> written;  // of the names of a function (null: of the file)
    std::map<std::string, std::vector<Written>> written_attrs;
    std::set<int> state_names;
    std::set<std::string> state_attrs, param_attrs, outer_attrs;
    void look_for_writes(const std::vector<NodeP>& tree) {
        // t = ValueTracker(0): t += 1.5 and group += dot change the object, the name keeps it
        std::set<std::pair<const Node*, int>> objects, others;
        std::function<void(const NodeP&, const Node*)> kinds = [&](const NodeP& n, const Node* def) {
            if (!n) return;
            static const std::set<std::string> in_place{"ValueTracker", "ComplexValueTracker", "VGroup", "Group"};
            if (n->k == K::Assign) for (auto& t : n->a) if (t->k == K::Name) (n->b[0]->k == K::Call && in_place.count(n->b[0]->a[0]->s) ? objects : others).insert({def, t->id});
            const Node* in = n->k == K::Def || n->k == K::Lambda ? n.get() : def;
            for (auto* v : {&n->a, &n->b, &n->c, &n->d}) for (auto& x : *v) kinds(x, in);
        };
        for (auto& s : tree) kinds(s, nullptr);
        static const std::set<std::string> set_up{"construct", "setup", "__init__", "__post_init__"};
        std::function<int(const NodeP&)> last_line = [&](const NodeP& n) { int l = n ? n->line : 0; if (n) for (auto* v : {&n->a, &n->b, &n->c, &n->d}) for (auto& x : *v) l = std::max(l, last_line(x)); return l; };
        struct Place { const Node* def; bool called, nested; int from, to; };
        std::function<void(const NodeP&, const Place&)> look = [&](const NodeP& n, const Place& at) {
            if (!n) return;
            auto base = [](NodeP b) { while (b && (b->k == K::Attr || b->k == K::Index)) b = b->a[0]; return b; };
            auto is_param = [&](const NodeP& b) { return at.def && b && b->k == K::Name && b->s != "self" && std::any_of(at.def->params.begin(), at.def->params.end(), [&](auto& p) { return p.id == b->id; }); };
            std::function<void(const NodeP&, bool)> target = [&](const NodeP& t, bool again) {
                if (t->k == K::Tuple || t->k == K::List) { for (auto& x : t->a) target(x, again); return; }
                if (t->k == K::Star) { target(t->a[0], again); return; }
                const Written w{n->line, at.from, at.to};
                if (t->k == K::Name) { written[{at.def, t->id}].push_back(w); return; }
                NodeP b = base(t), holder = t;
                while (holder->k == K::Index) holder = holder->a[0];
                if (is_param(b)) { if (t->k == K::Attr) param_attrs.insert(t->s); return; }
                const bool later = at.called || at.nested;
                if (holder->k == K::Attr) { written_attrs[holder->s].push_back(w); if ((later && (again || t->k == K::Index)) || at.nested) state_attrs.insert(holder->s); }
                else if (holder->k == K::Name) { written[{at.def, holder->id}].push_back(w); if (later) state_names.insert(holder->id); }
            };
            if (n->k == K::Assign) for (auto& t : n->a) target(t, false);
            if (n->k == K::AugAssign && !(n->a[0]->k == K::Name && objects.count({at.def, n->a[0]->id}) && !others.count({at.def, n->a[0]->id}))) target(n->a[0], true);
            if (n->k == K::Global || n->k == K::Nonlocal) for (auto& s : n->names) state_names.insert(name_id(s));
            if (n->k == K::Call && n->a[0]->k == K::Attr) {
                static const std::set<std::string> changes_it{"append", "extend", "insert", "pop", "popleft", "appendleft", "remove", "update", "clear", "setdefault", "add"};
                NodeP holder = n->a[0]->a[0];
                while (holder->k == K::Index) holder = holder->a[0];
                if (changes_it.count(n->a[0]->s) && !is_param(holder)) {
                    if (holder->k == K::Name) { if (at.called || at.nested) state_names.insert(holder->id); else written[{at.def, holder->id}].push_back({n->line, at.from, at.to}); }
                    if (holder->k == K::Attr) { if (at.called || at.nested) state_attrs.insert(holder->s); else written_attrs[holder->s].push_back({n->line, at.from, at.to}); }
                }
            }
            if (n->k == K::Attr && at.nested && !is_param(base(n))) outer_attrs.insert(n->s);
            Place in = at;
            if (n->k == K::Def || n->k == K::Lambda) in = {n.get(), n->k == K::Def && !set_up.count(n->s), at.def != nullptr, 0, 0};
            if (n->k == K::For || n->k == K::While) { in.from = n->line; in.to = last_line(n); }
            if (n->k == K::For) { for (auto& t : {n->a[0]}) { Place keep = in; if (t->k == K::Name) written[{at.def, t->id}].push_back({n->line, keep.from, keep.to}); else for (auto& x : t->a) if (x->k == K::Name) written[{at.def, x->id}].push_back({n->line, keep.from, keep.to}); } }
            for (auto* v : {&n->a, &n->b, &n->c, &n->d}) for (auto& x : *v) look(x, in);
        };
        for (auto& s : tree) look(s, {nullptr, false, false, 0, 0});
    }
    bool written_later(const std::vector<Written>& w) const { return std::any_of(w.begin(), w.end(), [&](auto& x) { return x.line > at_line || (x.to && x.from <= at_line && at_line <= x.to); }); }
    // Does calling f change something of the script that is still there at the next call (self.t += dt, points.append(...)), or read
    // something that may have changed by then?
    bool keeps_state(const V& fv, bool made) {
        if (fv.t != T::Func) return false;
        std::set<const Node*> seen;
        return keeps_state(fv.as<FuncObj>(), made, seen);
    }
    bool keeps_state(const FuncObj& f, bool made, std::set<const Node*>& seen) {
        if (!f.def || !seen.insert(f.def.get()).second) return false;
        std::set<int> local;
        for (size_t k = f.self.t == T::Unset ? 0 : 1; k < f.def->params.size(); ++k) local.insert(f.def->params[k].id);
        std::set<int> outer;
        std::function<void(const NodeP&)> names = [&](const NodeP& t) {
            if (!t) return;
            if (t->k == K::Name) { if (!outer.count(t->id)) local.insert(t->id); }
            else if (t->k == K::Tuple || t->k == K::List || t->k == K::Star) for (auto& x : t->a) names(x);
        };
        std::function<void(const NodeP&)> first = [&](const NodeP& n) {
            if (!n) return;
            if (n->k == K::Global || n->k == K::Nonlocal) for (auto& s : n->names) { outer.insert(name_id(s)); local.erase(name_id(s)); }
            if (n->k == K::Assign) for (auto& t : n->a) names(t);
            if (n->k == K::For || n->k == K::CompFor) names(n->a[0]);
            if (n->k == K::Def) return;
            for (auto* l : {&n->a, &n->b, &n->c, &n->d}) for (auto& x : *l) first(x);
        };
        const std::vector<NodeP> body = f.def->k == K::Lambda ? f.def->a : f.def->b;
        for (auto& s : body) first(s);
        // what the expression a.b.c is, where that can be told without running anything
        std::function<V(const NodeP&)> value = [&](const NodeP& n) -> V {
            if (!n) return unset();
            if (n->k == K::Name) {
                if (local.count(n->id)) return unset();
                if (!f.def->params.empty() && f.self.t != T::Unset && f.def->params[0].id == n->id) return f.self;
                for (auto e = f.env; e; e = e->up) if (V* v = e->own(n->id)) return *v;
                return unset();
            }
            if (n->k == K::Attr) {
                V o = value(n->a[0]);
                const std::map<std::string, V>* attrs = o.t == T::Inst ? &o.as<InstObj>().attrs : o.t == T::Mob ? &o.as<MobObj>().attrs : o.t == T::Module ? &o.as<ModuleObj>().attrs : nullptr;
                if (attrs) if (auto it = attrs->find(n->s); it != attrs->end()) return it->second;
                const ClassObj* c = o.t == T::Inst ? o.as<InstObj>().cls.get() : o.t == T::Mob ? o.as<MobObj>().cls.get() : nullptr;
                if (c) if (const V* m = c->find(n->s); m && m->t == T::Func) return bind(*m, o, const_cast<ClassObj*>(c));
            }
            if (n->k == K::Index) return value(n->a[0]);
            return unset();
        };
        auto base = [&](NodeP n) { while (n && (n->k == K::Attr || n->k == K::Index)) n = n->a[0]; return n; };
        auto outside = [&](const NodeP& target) {  // self.x, data[k]: of something that is not made in the function
            if (target->k == K::Name) return outer.count(target->id) != 0;
            if (target->k != K::Attr && target->k != K::Index) return false;
            NodeP b = base(target);
            return b && b->k == K::Name && !local.count(b->id);
        };
        static const std::set<std::string> changes_it{"append", "extend", "insert", "pop", "popleft", "appendleft", "remove", "update", "clear", "setdefault", "add"};
        std::function<bool(const NodeP&)> any = [&](const NodeP& n) -> bool {
            if (!n) return false;
            if (n->k == K::AugAssign && outside(n->a[0])) return true;
            if (n->k == K::Name && !local.count(n->id)) {
                const Node* where = nullptr;
                bool there = false;
                for (auto e = f.env; e && !there; e = e->up) if (e->own(n->id)) { there = true; where = e->def; }
                const V now_ = there ? value(n) : unset();
                if (there && now_.t != T::Module && now_.t != T::Func && now_.t != T::Class && (f.self.t == T::Unset || now_.o != f.self.o)) {
                    if (state_names.count(n->id) && now_.t != T::Mob) return true;
                    if (auto w = written.find({where, n->id}); w != written.end() && written_later(w->second)) return true;
                }
            }
            if (n->k == K::Attr && base(n) && base(n)->k == K::Name && !kMobAttrs.count(n->s) && !kNumberAttrs.count(n->s)) {
                const bool mine = local.count(base(n)->id) != 0;
                if (mine && param_attrs.count(n->s) && outer_attrs.count(n->s)) return true;  // m.v here, ball.v in another function
                if (!mine) {
                    const V now_ = value(n);
                    if (now_.t != T::Unset && now_.t != T::Mob && now_.t != T::Func && now_.t != T::Native && (state_attrs.count(n->s) || param_attrs.count(n->s))) return true;
                    if (now_.t != T::Unset && now_.t != T::Func && now_.t != T::Native) if (auto w = written_attrs.find(n->s); w != written_attrs.end() && w->second.size() > 1 && written_later(w->second)) return true;
                }
            }
            if (n->k == K::Assign) for (auto& t : n->a) if (t->k != K::Name ? outside(t) : outer.count(t->id) != 0) return true;
            if (n->k == K::Call) {
                const NodeP& c = n->a[0];
                if (c->k == K::Name && c->s == "next") return true;
                if (c->k == K::Attr) {
                    const V of = value(c->a[0]);
                    if (of.t == T::Module && of.as<ModuleObj>().name.find("random") != std::string::npos) return true;
                    if (changes_it.count(c->s) && base(c) && base(c)->k == K::Name && !local.count(base(c)->id) && (of.t != T::Mob || made)) return true;
                }
                const V called = value(c);
                if (called.t == T::Func && keeps_state(called.as<FuncObj>(), made, seen)) return true;
            }
            for (auto* l : {&n->a, &n->b, &n->c, &n->d}) for (auto& x : *l) if (any(x)) return true;
            return false;
        };
        for (auto& s : body) if (any(s)) return true;
        return false;
    }
    bool one_tracker(const V& mob, const V& f) {  // a table over the values of one ValueTracker does it
        if (takes_dt(f)) return false;
        auto before = read;
        read.clear();
        size_t n = 0;
        try { std::vector<std::string> calls; run_updater(mob, f, &calls); n = read.size(); } catch (PyError& e) { if (e.type != "NeedsEngine") { read = before; throw; } }
        read = before;
        return n == 1;
    }
    V add_framed(const V& mob, const V& f, bool scene = false) {
        Framed u;
        u.id = "calls" + std::to_string(framed.size() + 1) + "_";
        u.mob = mob;
        u.f = f;
        u.scene = scene;
        u.dt = scene || takes_dt(f);
        u.line = lines.size();
        live.calls[u.id];
        framed.push_back(u);
        emit(mob.as<MobObj>().text + ".add_updater(" + framed_text(u) + ")");
        return mob;
    }
    static std::string framed_text(const Framed& u) { return u.dt ? "lambda mob, dt: (baked_calls('" + u.id + "', dt))" : "lambda mob: (baked_calls('" + u.id + "'))"; }
    static bool same_function(const V& a, const V& b) {
        if (a.o == b.o) return true;
        return a.t == T::Func && b.t == T::Func && a.as<FuncObj>().def == b.as<FuncObj>().def && a.as<FuncObj>().self.o == b.as<FuncObj>().self.o && a.as<FuncObj>().env == b.as<FuncObj>().env;
    }
    V remove_updater(const V& mob, const V& f) {
        auto& m = mob.as<MobObj>();
        std::string t;
        for (auto& u : framed) if (u.mob.o == mob.o && same_function(u.f, f)) t = framed_text(u);
        const bool only = m.updaters.size() == 1 && same_function(m.updaters[0], f);
        if (t.empty() && !only) try { t = read_updater(f); } catch (PyError&) {} catch (Unsupported&) {}  // the text it was added as
        if (t.empty() && !only) { Args x{{f}, {}}; t = args_text(x); }
        m.updaters.erase(std::remove_if(m.updaters.begin(), m.updaters.end(), [&](const V& u) { return same_function(u, f); }), m.updaters.end());
        emit(m.text + (t.empty() ? ".clear_updaters(False)" : ".remove_updater(" + t + ")"));
        return mob;
    }
    // One evaluation of the script so far: the calls of the updaters that are not known yet are done in it, frame by frame.
    void go_through() {
        if (engine_time > 120) throw Unsupported("updaters that would take minutes to work out");
        broke = nullptr;
        size_t failed = 0;
        live.record = [&](const std::string& id, VMobject& m, BuildCtx& ctx, double dt) {
            auto u = std::find_if(framed.begin(), framed.end(), [&](auto& x) { return x.id == id; });
            if (u == framed.end() || u->off || broke) return;
            std::vector<std::string> calls;
            const size_t before = applied;
            struct Back { Runner& r; size_t a; std::string n; ~Back() { r.now = nullptr; r.now_mob = nullptr; r.applied = a; r.now_name = n; } } back{*this, before, now_name};
            auto& t = live.calls[id];
            try {
                Moment moment(*this, &calls, false, 1);
                struct Digits { Digits() { t_all_digits = true; } ~Digits() { t_all_digits = false; } } digits;
                now_name = u->mob.as<MobObj>().text;
                BuildCtx here = ctx;  // the name is the mobject it is called for: a copy, when an animation updates one
                const MobPtr self(MobPtr(), &m);
                here.lookup = [&](const std::string& id) -> MobPtr {
                    if (id.compare(0, now_name.size(), now_name) != 0 || (id.size() > now_name.size() && id[now_name.size()] != '.' && id[now_name.size()] != '[')) return ctx.lookup(id);
                    return id.size() == now_name.size() ? self : object_part([&](const std::string&) { return self; }, id);
                };
                now = &here;
                now_mob = &m;
                applied = 0;
                Args x;
                if (!u->scene) x.a.push_back(u->mob);
                if (u->dt) x.a.push_back(real(dt));
                invoke(u->f, x);
                do_recorded();
            } catch (...) { broke = std::current_exception(); failed = (size_t)(u - framed.begin()); return; }
            double key = ctx.clock->now;
            if (!t.keys.empty() && key <= t.keys.back()) key = t.keys.back() + 1e-9;
            t.keys.push_back(key);
            t.rows.push_back(calls.empty() ? "None" : row_of(calls, now_name));
        };
        EvalInfo info;
        EvalOptions o;
        o.no_traces = true;
        o.each_frame = [](double, const std::map<std::string, MobPtr>&) {};
        const auto began = std::chrono::steady_clock::now();
        try { engine(lines, info, o); } catch (...) { live.record = nullptr; throw; }
        live.record = nullptr;
        engine_time += std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count();
        asked.clear();
        if (!broke) return;
        auto& u = framed[failed];
        u.off = true;
        live.calls[u.id] = BakedTable();
        try { std::rethrow_exception(broke); }
        catch (PyError& e) { note("the updater of " + u.mob.as<MobObj>().text + " could not be worked out (" + e.type + ": " + e.text.substr(0, 160) + "); left out"); }
    }
    std::string state_text(const V& x) {
        if (x.t != T::Int && x.t != T::Float && x.t != T::Arr) raise("TypeError", "not a number");
        return x.t == T::Arr ? "np.array(" + text_of(x) + ")" : text_of(x);
    }
    void write_states() {  // before the scene goes on: what the script has set anew since
        for (auto& s : states) {
            std::string t;
            try { t = state_text(s.value()); } catch (PyError&) { continue; }
            if (t != s.last) emit(s.name + " = " + (s.last = t));
        }
    }
    std::string free_name(const std::string& name, const std::set<std::string>& more = {}) const {
        std::string out = name;
        for (int k = 2;; ++k) {
            bool taken = more.count(out) > 0;
            for (auto& [f, n] : kept_functions) taken |= n.first == out;
            for (auto& [f, n] : state_) taken |= n == out;
            if (!taken) return out;
            out = name + "_" + std::to_string(k);
        }
    }
    // An updater with dt that keeps something from frame to frame (`nonlocal t; t += dt`, `m.velocity = ...`,
    // `self.t += dt`) cannot be one expression: the function itself is written, with the values it takes from around it in
    // place and what it changes as variables of the text. Its name there, or empty: not one of these. `state_only`: empty as
    // well when it changes nothing but the mobject. (keep_function in tools/flatten_manim.py is the same.)
    std::string keep_function(const V& v, bool state_only) {
        if (auto k = kept_functions.find(v.o.get()); k != kept_functions.end()) return k->second.first;
        if (v.t != T::Func || recording) return "";
        auto& f = v.as<FuncObj>();
        if (f.def->k != K::Def || f.self.t != T::Unset || !f.def->c.empty()) return "";
        std::set<std::string> own, declared;
        for (auto& p : f.def->params) { if (p.fallback || p.kind != Param::Plain) return ""; own.insert(p.name); }
        std::vector<NodeP> body = f.def->b;
        if (body.size() > 1 && body[0]->k == K::Expr && body[0]->a[0]->k == K::Str) body.erase(body.begin());
        std::set<std::pair<std::string, std::string>> changed;
        bool state = false, plain = true;
        std::function<void(const NodeP&)> target = [&](const NodeP& t) {
            if (t->k == K::Name) own.insert(t->s);
            else if (t->k == K::Tuple || t->k == K::List || t->k == K::Star) for (auto& x : t->a) target(x);
            else state = true;
            if (t->k == K::Attr && t->a[0]->k == K::Name) changed.insert({t->a[0]->s, t->s});
        };
        std::function<void(const NodeP&, bool)> look = [&](const NodeP& n, bool statement) {
            if (!n) return;
            if (statement) switch (n->k) {
                case K::Assign: for (auto& t : n->a) target(t); break;
                case K::AugAssign: target(n->a[0]); break;
                case K::For: target(n->a[0]); if (!n->c.empty()) plain = false; break;
                case K::Global: case K::Nonlocal: declared.insert(n->names.begin(), n->names.end()); break;
                case K::If: case K::Expr: case K::Return: case K::Pass: break;
                default: plain = false; return;
            }
            if (n->k == K::FStr || n->k == K::Lambda) plain = false;
            if (n->k == K::CompFor || n->k == K::Walrus) target(n->a[0]);
            for (auto& x : n->a) look(x, false);
            for (auto& x : n->b) look(x, n->k == K::If || n->k == K::For);
            for (auto& x : n->c) look(x, n->k == K::If);
            for (auto& x : n->d) look(x, false);
        };
        for (auto& n : body) look(n, true);
        if (!plain || (state_only && !state && declared.empty())) return "";
        for (auto& n : declared) own.erase(n);

        using Key = std::pair<const void*, std::string>;
        std::map<Key, std::string> made;
        std::vector<State> before;
        auto value = [&](const std::string& name) {
            std::pair<Env*, V*> at{nullptr, nullptr};
            const int id = name_id(name);
            for (Env* e = f.env.get(); e && !at.second; e = e->up.get()) if (V* x = e->own(id)) at = {e, x};
            return at;
        };
        auto written = [&](const V& x) {
            if (x.t == T::Arr) return "np.array(" + text_of(x) + ")";
            switch (x.t) {
                case T::Mob: case T::Sym: case T::Named: case T::Bool: case T::Int: case T::Float: case T::Str: case T::List: case T::Tuple: break;
                default: raise("TypeError", "not a value");
            }
            std::string t = text_of(x);
            for (char c : t) if (!std::isalnum((unsigned char)c) && c != '_' && c != '.' && (unsigned char)c < 128) return "(" + t + ")";
            return t;
        };
        auto variable = [&](const Key& key, const std::string& name, const V& x, std::function<V()> read) {  // one for every function that changes it
            if (auto k = state_.find(key); k != state_.end()) return k->second;
            if (auto k = made.find(key); k != made.end()) return k->second;
            const std::string first = state_text(x);
            std::set<std::string> more;
            for (auto& [k, n] : made) more.insert(n);
            const std::string n = name.rfind("self.", 0) == 0 ? name : free_name(name, more);
            before.push_back({std::move(read), n, first});
            return made[key] = n;
        };
        auto named = [](const std::string& text) { auto n = std::make_shared<Node>(); n->k = K::Name; n->s = text; return n; };
        std::function<NodeP(const NodeP&)> put = [&](const NodeP& n) -> NodeP {
            if (!n) return n;
            if (n->k == K::Name && !own.count(n->s)) {
                auto [env, x] = value(n->s);
                if (!x) { if (declared.count(n->s)) raise("TypeError", "no value yet"); return n; }  // (one of Python's own)
                if (declared.count(n->s)) {
                    std::shared_ptr<Env> at = f.env;
                    while (at.get() != env) at = at->up;
                    return named(variable({env, n->s}, n->s, *x, [at, id = name_id(n->s)] { V* now = at->own(id); return now ? *now : none(); }));
                }
                if (x->t == T::Module) return n;
                if (env->global) {
                    auto it = manim.find(n->s);
                    if (it != manim.end() && it->second.t == x->t && (x->o ? it->second.o == x->o : text_of(it->second) == text_of(*x))) return n;
                }
                auto k = state_.find({env, n->s});
                return named(k != state_.end() ? k->second : written(*x));
            }
            if (n->k == K::Attr && n->a[0]->k == K::Name && !own.count(n->a[0]->s) && !declared.count(n->a[0]->s)) {
                V* x = value(n->a[0]->s).second;
                if (x && x->t == T::Inst && x->as<InstObj>().cls->kind == 's') {
                    auto& attrs = x->as<InstObj>().attrs;
                    auto it = attrs.find(n->s);
                    if (it == attrs.end()) raise("TypeError", "not a value");
                    const Key key{x->o.get(), n->s};
                    if (changed.count({n->a[0]->s, n->s}) || state_.count(key)) 
                        return named(variable(key, "self." + n->s, it->second, [scene = *x, attr = n->s] { return scene.as<InstObj>().attrs[attr]; }));
                    return named(written(it->second));
                }
            }
            auto c = std::make_shared<Node>(*n);
            if (n->k == K::Global || n->k == K::Nonlocal) {
                c->k = K::Nonlocal;
                for (auto& name : c->names) name = put(named(name))->s;
            }
            for (auto* l : {&c->a, &c->b, &c->c, &c->d}) for (auto& x : *l) x = put(x);
            return c;
        };
        std::string text;
        try {
            for (auto& n : body) text += unparse_statement(put(n), 12);
        } catch (PyError&) { return ""; } catch (Unsupported&) { return ""; }
        state_.insert(made.begin(), made.end());
        const std::string name = free_name(f.def->s);
        kept_functions[v.o.get()] = {name, v};
        for (auto& l : before) { emit(l.name + " = " + l.last); states.push_back(l); }
        std::string ps;
        for (auto& p : f.def->params) ps += (ps.empty() ? "" : ", ") + p.name;
        emit("def " + name + "(" + ps + "):" + text);
        return name;
    }
    V add_updater(const V& mob, const V& f, const std::string& more = "") {
        auto& m = mob.as<MobObj>();
        m.updaters.push_back(f);
        m.moves = true;
        const bool dt = f.t == T::Func && takes_dt(f);
        if (std::string name = dt ? keep_function(f, true) : ""; !name.empty()) { emit(m.text + ".add_updater(" + name + ")"); return mob; }
        std::string t;
        bool unsure = false;
        const bool state = keeps_state(f, false);
        if (state) return add_framed(mob, f);
        try { t = read_updater(f); } catch (PyError&) {} catch (Unsupported&) { unsure = true; }  // it computes
        if (t.empty() && dt) t = keep_function(f, false);
        if (t.empty() && !unsure && !one_tracker(mob, f)) return add_framed(mob, f);
        if (t.empty()) { numeric.push_back({mob, f, lines.size(), unsure}); emit("# numeric updater " + std::to_string(numeric.size() - 1) + " of " + m.text); }
        else emit(m.text + ".add_updater(" + t + more + ")");
        return mob;
    }
    static std::string table_name(const BakedTable& t) {  // from what is in it
        unsigned long long h[2] = {1469598103934665603ULL, 88172645463325252ULL};
        auto add = [&](const std::string& s) { for (char c : s) { h[0] = (h[0] ^ (unsigned char)c) * 1099511628211ULL; h[1] = (h[1] + (unsigned char)c) * 6364136223846793005ULL + 1; } };
        for (double k : t.keys) add(float_repr(k) + ",");
        for (auto& r : t.rows) add(r + "\n");
        char b[40];
        std::snprintf(b, sizeof b, "%016llx%04llx", h[0], (h[1] >> 32) & 0xFFFF);
        return b;
    }
    std::string row_of(const std::vector<std::string>& calls, const std::string& ref) {
        std::vector<std::string> items;
        for (auto& c : calls) if (c.find('(') != std::string::npos) items.push_back(replace_name(c, ref, "mob"));
        return "(" + joined(items) + ")";
    }
    TrackerValues tracker_values() {
        TrackerValues values;
        EvalOptions o;
        o.no_traces = true;
        o.each_frame = [&](double, const std::map<std::string, MobPtr>& objects) {
            for (auto& [id, m] : objects) if (m && m->type_name == "ValueTracker" && !m->points.empty()) values[id].insert(m->points[0].x);
        };
        EvalInfo info;
        engine(lines, info, o);
        return values;
    }
    static std::vector<double> keys_of(const TrackerValues& values, const MobObj& tracker) {
        auto it = values.find(tracker.text);
        std::vector<double> keys;
        if (it != values.end()) keys.assign(it->second.begin(), it->second.end());
        if (keys.empty()) keys.push_back(to_real(tracker.value));
        return keys;
    }
    // The rows of one updater at these values of its tracker; none: at every value it has.
    BakedTable table_of(const Numeric& n, const TrackerValues& values, const std::vector<double>* only = nullptr) {
        const std::string ref = n.mob.as<MobObj>().text;
        read.clear();
        std::vector<std::string> first;
        run_updater(n.mob, n.f, &first);
        if (read.size() != 1) raise("TypeError", "it computes with several ValueTrackers");
        V tracker = read[0];
        auto& tm = tracker.as<MobObj>();
        BakedTable t;
        t.keys = only ? *only : keys_of(values, tm);
        struct Back { V& v; V old; ~Back() { v = old; } } back{tm.value, tm.value};
        for (double k : t.keys) {
            tm.value = real(k);
            std::vector<std::string> calls;
            run_updater(n.mob, n.f, &calls);
            t.rows.push_back(calls.empty() ? "None" : row_of(calls, ref));
        }
        return t;
    }
    // The tables of several updaters, each made by a runner of its own on a thread. An updater that keeps something between
    // its calls, or for another updater, would give other rows than one after the other: a few rows of every table are made
    // here as well, in the usual order, and when one differs (or anything is thrown) `again` asks for the usual way.
    bool bake_together() {
        const size_t cores = std::thread::hardware_concurrency(), n = std::min(numeric.size(), cores > 1 ? cores - 1 : 0);
        if (one_by_one || n < 2) return false;
        std::promise<TrackerValues> promise;
        std::shared_future<TrackerValues> values = promise.get_future().share();
        std::vector<BakedTable> made(numeric.size());
        std::vector<std::string> names(numeric.size());
        std::vector<char> good(numeric.size(), 0);
        std::vector<std::thread> threads;
        const size_t count = numeric.size();
        bool fine = true;
        try {
            for (size_t w = 0; w < n; ++w) threads.emplace_back([&, w, known = asked] {
                try {
                    Runner r(source, path);
                    struct Current { ~Current() { R = nullptr; } } current;
                    R = &r;
                    r.asked = known;
                    if (!r.perform(scene_name) || r.numeric.size() != count) return;
                    const TrackerValues& v = values.get();
                    for (size_t k = w; k < count; k += n) {
                        made[k] = r.table_of(r.numeric[k], v);
                        names[k] = table_name(made[k]);
                        good[k] = 1;
                    }
                } catch (...) {}  // (its tables are not good: one by one, where it is reported)
            });
        } catch (...) { fine = false; }  // (no more threads)
        try { promise.set_value(tracker_values()); } catch (...) { fine = false; promise.set_exception(std::current_exception()); }
        for (auto& t : threads) t.join();
        for (char g : good) fine = fine && g;
        try {
            for (size_t k = 0; fine && k < count; ++k) {
                const auto& t = made[k];
                const std::vector<double> some{t.keys[t.keys.size() / 2], t.keys.front(), t.keys.back()};
                const BakedTable check = table_of(numeric[k], values.get(), &some);
                fine = check.rows[0] == t.rows[t.keys.size() / 2] && check.rows[1] == t.rows.front() && check.rows[2] == t.rows.back();
            }
        } catch (...) { fine = false; }
        if (!fine) { again = true; return true; }
        for (size_t k = 0; k < count; ++k) {
            const std::string ref = numeric[k].mob.as<MobObj>().text;
            read.clear();
            std::vector<std::string> calls;
            run_updater(numeric[k].mob, numeric[k].f, &calls);
            lines[numeric[k].line] = ref + ".add_updater(lambda mob: (baked('" + names[k] + "', " + read[0].as<MobObj>().text + ".get_value())))";
            baked.emplace_back(names[k], std::move(made[k]));
        }
        return true;
    }
    void bake() {
        TrackerValues values;
        bool have = false;
        for (auto& [mob, f, line, unsure] : numeric) {
            const std::string ref = mob.as<MobObj>().text;
            try {
                read.clear();
                std::vector<std::string> first;
                run_updater(mob, f, &first);
                if (read.size() != 1) raise("TypeError", "it computes with " + std::to_string(read.size()) + " ValueTrackers (one is what can be worked out beforehand)");
                if (!have) { values = tracker_values(); have = true; }
                V tracker = read[0];
                auto& tm = tracker.as<MobObj>();
                BakedTable t;
                t.keys = keys_of(values, tm);
                struct Back { V& v; V old; ~Back() { v = old; } } back{tm.value, tm.value};
                for (double k : t.keys) {
                    tm.value = real(k);
                    std::vector<std::string> calls;
                    run_updater(mob, f, &calls);
                    t.rows.push_back(calls.empty() ? "None" : row_of(calls, ref));
                }
                std::string name = table_name(t);
                lines[line] = ref + ".add_updater(lambda mob: (baked('" + name + "', " + tm.text + ".get_value())))";
                baked.emplace_back(name, std::move(t));
            } catch (PyError& e) {
                if (unsure) throw Unsupported("the updater of " + ref);
                note("the updater of " + ref + " computes with values that change and could not be worked out beforehand (" + e.type + ": " + e.text.substr(0, 160) + "); left out");
            }
        }
    }
    V always_redraw(const V& f) {
        std::string t;
        bool computes = false;
        auto by_frame = [&]() -> V {  // Manim's own way: the object f() gives, and an updater that makes it become f()
            V m = invoke(f, {});
            if (m.t != T::Mob) raise("AttributeError", "'" + type_name(m) + "' object has no attribute 'add_updater'");
            V up = native("redraw", [this, f](Args& x) { V made = invoke(f, {}); if (made.o == need(x, 0).o) return made; return mob_call(x.a[0], "become", Args{{made}, {}}); });
            m.as<MobObj>().updaters.push_back(up);
            m.as<MobObj>().moves = true;
            return add_framed(m, up);
        };
        if (!recording && inside == 0 && !symbolic && keeps_state(f, true)) return by_frame();
        {
            Moment now(*this, recording, true, 1);
            try {
                V made = invoke(f, {});
                if (made.t != T::Mob) raise("AttributeError", "'" + type_name(made) + "' object has no attribute '_text'");
                t = made.as<MobObj>().text;
            } catch (PyError& e) {
                if (recording || inside > 1) note("always_redraw: the function computes with values that change (" + e.type + ": " + e.text.substr(0, 120) + "); left out");
                else computes = true;
            }
        }
        if (computes) {
            auto before = read;
            read.clear();
            bool one = false;
            try { std::vector<std::string> calls; Moment now(*this, &calls, false, 1); invoke(f, {}); one = read.size() == 1; } catch (PyError& e) { if (e.type != "NeedsEngine") throw; }
            read = before;
            if (!one) return by_frame();
        }
        if (computes) {  // f() once, and an updater that does mob.become(f()): it computes, a table is made of it
            std::string now_text;
            {
                Moment now(*this, nullptr, false, 1);
                V made = invoke(f, {});
                if (made.t != T::Mob) raise("AttributeError", "'" + type_name(made) + "' object has no attribute '_text'");
                now_text = made.as<MobObj>().text;
            }
            V m = new_mob(new_name("redrawn"), false);
            emit(m.as<MobObj>().text + " = " + now_text);
            V up = native("redraw", [this, f](Args& x) { V made = invoke(f, {}); return mob_call(need(x, 0), "become", Args{{made}, {}}); });
            m.as<MobObj>().updaters.push_back(up);
            m.as<MobObj>().moves = true;
            numeric.push_back({m, up, lines.size(), false});
            emit("# numeric updater " + std::to_string(numeric.size() - 1) + " of " + m.as<MobObj>().text);
            return m;
        }
        V m = new_mob(new_name("redrawn"), false);
        emit(m.as<MobObj>().text + (t.empty() ? " = VMobject()" : " = always_redraw(lambda: " + t + ")"));
        return m;
    }

    // always_shift(mob, RIGHT), cycle_animation(Rotate(mob)), ...: written as they are (the importer knows them); they return the mobject
    V updater_helper(const std::string& name, Args& x) {
        const bool of_anim = name == "turn_animation_into_updater" || name == "cycle_animation";
        const V* first = x.get(0, of_anim ? "animation" : "mobject");
        const V* mob = first;
        if (inside > 0 || symbolic || recording) throw Unsupported(name + "() in a function that is run at every frame");
        if (first && first->t == T::Anim) {
            auto& an = first->as<AnimObj>();
            if (!an.plain.empty()) throw Unsupported(name + "() of this animation");
            mob = an.args.get(0, "mobject");
            if (mob && mob->t != T::Mob) mob = an.args.get(1, "mobject");  // Homotopy(function, mobject)
            if (mob && mob->t == T::Mob && an.cls->name == "ApplyMethod" && mob->as<MobObj>().owner.t == T::Mob) mob = &mob->as<MobObj>().owner;  // ApplyMethod(m.shift, UP)
        }
        if (first && first->t == T::Builder) mob = &first->as<BuilderObj>().owner;
        if (!mob || mob->t != T::Mob || (first->t == T::Mob) == of_anim) raise("TypeError", name + "() of " + (first ? type_name(*first) : std::string("NoneType")));
        V m = *mob;
        emit(name + "(" + args_text(x) + ")");
        m.as<MobObj>().moves = true;
        return m;
    }

    // ============================================================================================ animations
    // What Animation.__init__ keeps under the name of its keyword (animation.py:131-165)
    inline static const std::set<std::string> kAnimAttrs = {"run_time", "rate_func", "lag_ratio", "remover", "introducer", "reverse_rate_function",
                                                            "suspend_mobject_updating", "mobject"};
    V anim_value(const AnimObj& a, const std::string& n) {
        if (const V* v = a.args.key(n.c_str())) return *v;
        if (n == "mobject") {
            for (auto& v : a.args.a) if (v.t == T::Mob) return v;
            throw Unsupported("the mobject of an animation");
        }
        // Write, the groups and the text animations work their run time out
        static const std::set<std::string> computed = {"Write", "Unwrite", "AnimationGroup", "LaggedStart", "LaggedStartMap", "Succession", "AddTextLetterByLetter",
            "RemoveTextLetterByLetter", "TypeWithCursor", "UntypeWithCursor", "AddTextWordByWord", "TransformMatchingShapes", "TransformMatchingTex", "Blink",
            "Circumscribe", "Flash", "Broadcast", "ShowPassingFlashWithThinningStrokeWidth", "ChangeSpeed", "Add"};
        if (!computed.count(a.cls->manim)) {
            std::vector<std::string> todo = {a.cls->manim};
            for (size_t i = 0; i < todo.size(); ++i) {
                auto c = manim_api().animations.find(todo[i]);
                if (c == manim_api().animations.end()) continue;
                if (auto* p = c->second.param(n); p && !p->required) {
                    size_t at = 0;
                    if (i == 0) for (auto& q : c->second.params) { if (q.name == n) { if (at < a.args.a.size()) return a.args.a[at]; break; } ++at; }
                    if (p->default_value.is_boolean()) return boolean(p->default_value.get<bool>());
                    if (p->default_value.is_number()) return real(p->default_value.get<double>());
                    if (p->default_repr.rfind("<function ", 0) == 0) return named(p->default_repr.substr(10, p->default_repr.size() - 11));
                    break;
                }
                for (auto& b : c->second.bases) todo.push_back(b);
            }
        }
        throw Unsupported("the " + n + " of " + a.cls->manim);
    }
    void anim_init(const V& self, Args x) {
        auto& a = self.as<AnimObj>();
        for (auto& v : x.a) if (v.t == T::Iter) v = list(items_of(v));
        x.k.erase(std::remove_if(x.k.begin(), x.k.end(), [](auto& kv) { return kv.first == "use_override"; }), x.k.end());
        if (a.cls->manim == "UpdateFromAlphaFunc") bake_alpha(x);
        if (a.cls->manim == "ApplyFunction") apply_function(a, x);
        const Args given = x;  // (with the functions themselves)
        for (auto& v : x.a) if (v.t == T::Func) v = function_later(v);
        for (auto& [k, v] : x.k) if (v.t == T::Func) v = function_later(v);
        a.text = a.cls->manim + "(" + (a.cls->manim == "Wait" ? timed_args(x) : args_text(x)) + ")";
        a.args = x;
        if (a.cls->manim == "LaggedStartMap") { const size_t before = lines.size(); try { mapped(a, given); } catch (PyError&) { lines.resize(before); } catch (Unsupported&) { lines.resize(before); } }
        for (const char* n : kHooks) if (own_method(*a.cls, n)) {
            a.plain = a.text;
            a.text = "own_animation_" + std::to_string(++own_count) + "_";
            customs.push_back(self);
            break;
        }
    }
    // LaggedStartMap(Transform, group, lambda m: (m, Square().move_to(m))): the function is called for every member, as in Manim,
    // and what it made is written out as the LaggedStart it is (LaggedStartMap.__init__)
    void mapped(AnimObj& a, const Args& x) {
        const V *cls = x.get(0, "animation_class"), *mob = x.get(1, "mobject"), *f = x.get(2, "arg_creator");
        if (!cls || cls->t != T::Class || !mob || !f || f->t == T::None) return;
        const V *rt = x.get(3, "run_time"), *lag = x.get(4, "lag_ratio");
        std::vector<std::pair<std::string, V>> kw;
        for (auto& k : x.k)
            if (k.first != "animation_class" && k.first != "mobject" && k.first != "arg_creator" && k.first != "run_time" && k.first != "lag_ratio") kw.push_back(k);
        std::string out;
        for (auto& m : items_of(*mob)) out += cls->as<ClassObj>().manim + "(" + args_text(items_of(invoke(*f, Args{{m}, {}})), kw) + "), ";
        a.text = "LaggedStart(" + out + "run_time=" + (rt ? timed(*rt) : "2") + ", lag_ratio=" + (lag ? bare(*lag) : "0.05") + ")";
    }
    // ---- animations of the script's own classes (class Count(Animation) with interpolate_mobject): what they do at every frame is
    // worked out when they are played and kept as a table, as for an UpdateFromAlphaFunc. Until then `text` is a stand-in.
    static constexpr const char* kHooks[] = {"interpolate_mobject", "interpolate", "interpolate_submobject", "begin", "finish", "clean_up_from_scene", "create_target",
                                             "create_starting_mobject"};
    std::vector<V> customs;
    int own_count = 0;
    static V anim_mobject(const V& o) { const V* m = o.as<AnimObj>().args.get(0, o.as<AnimObj>().cls->manim == "ApplyMethod" ? "" : "mobject"); return m ? *m : unset(); }
    // What Animation itself has, for the methods of such a class; Unset: something else
    V anim_attribute(const V& o, const std::string& n) {
        auto& a = o.as<AnimObj>();
        if (n == "mobject") return anim_mobject(o);
        if (!a.cls->own) return unset();
        const V* given = a.args.key(n.c_str());
        if (n == "run_time") return given ? *given : real(1);
        if (n == "rate_func") return given ? *given : named(a.cls->manim == "Rotating" || a.cls->manim == "MoveAlongPath" ? "linear" : "smooth");
        if (n == "lag_ratio") return given ? *given : real(0);
        if (n == "remover" || n == "introducer") return given ? *given : boolean(false);
        if (n == "target_mobject" || n == "target_copy") { const V* t = a.args.get(1, "target_mobject"); return t ? *t : unset(); }
        if (n == "starting_mobject") {
            if (own_method(*a.cls, "create_starting_mobject")) a.attrs[n] = invoke(attribute(o, "create_starting_mobject"), {});
            else a.attrs[n] = start_copy(anim_mobject(o));
            return a.attrs[n];
        }
        if (n == "begin") return method(n, [this, o](Args&) { attribute(o, "starting_mobject"); return none(); });
        if (n == "create_starting_mobject") return method(n, [this, o](Args&) { return start_copy(anim_mobject(o)); });
        if (n == "finish" || n == "clean_up_from_scene" || n == "_setup_scene") return method(n, [](Args&) { return none(); });
        if (n == "get_run_time" || n == "get_rate_func") return method(n, [this, o, n](Args&) { return attribute(o, n.substr(4)); });
        if (n == "set_run_time" || n == "set_rate_func") return method(n, [this, o, n](Args& x) { set_attribute(o, n.substr(4), need(x, 0)); return o; });
        if (n == "is_remover" || n == "is_introducer") return method(n, [this, o, n](Args&) { return attribute(o, n.substr(3)); });
        if (n == "get_sub_alpha") return method(n, [this, o](Args& x) {  // Animation.get_sub_alpha (animation.py:363)
            const double lag = to_real(attribute(o, "lag_ratio")), full = (to_real(need(x, 2)) - 1) * lag + 1;
            return invoke(attribute(o, "rate_func"), Args{{real(to_real(need(x, 0)) * full - to_real(need(x, 1)) * lag)}, {}});
        });
        if (n == "interpolate" || n == "interpolate_mobject" || n == "interpolate_submobject") {
            if (n == "interpolate" && own_method(*a.cls, "interpolate_mobject")) return method(n, [this, o](Args& x) { return invoke(attribute(o, "interpolate_mobject"), x); });
            if (a.cls->manim == "Animation" && n != "interpolate_submobject" && own_method(*a.cls, "interpolate_submobject")) return method(n, [this, o](Args& x) { each_member(o, need(x, 0)); return none(); });
            if (a.cls->manim == "Animation") return method(n, [](Args&) { return none(); });
            return method(n, [n](Args&) -> V { raise("TypeError", "super()." + n + "()"); });
        }
        return unset();
    }
    V start_copy(const V& m) {  // (written before the play, also while the frames are worked out)
        if (m.t != T::Mob) raise("TypeError", "the animation has no mobject");
        struct Out { Runner& r; int in; std::vector<std::string>* rec; bool sym; ~Out() { r.inside = in; r.recording = rec; r.symbolic = sym; } } out{*this, inside, recording, symbolic};
        inside = 0; recording = nullptr; symbolic = false;
        return mob_call(m, "copy", {});
    }
    void each_member(const V& o, const V& alpha) {  // Animation.interpolate_mobject (animation.py:340)
        auto &now = attribute(o, "__family__").as<ListObj>().v, &start = attribute(o, "__start_family__").as<ListObj>().v;
        for (size_t k = 0; k < std::min(now.size(), start.size()); ++k)
            invoke(attribute(o, "interpolate_submobject"), Args{{now[k], start[k], invoke(attribute(o, "get_sub_alpha"), Args{{alpha, integer((long long)k), integer((long long)now.size())}, {}})}, {}});
    }
    std::string own_animation(const V& o, bool& frames, bool in_group) {  // begin(), and the frames as a table
        auto& a = o.as<AnimObj>();
        frames = false;
        const V m = anim_mobject(o);
        if (m.t != T::Mob) throw Unsupported("an animation of the script without a mobject");
        if (own_method(*a.cls, "create_target")) {
            V t = invoke(attribute(o, "create_target"), {});
            if (t.t != T::Mob) throw Unsupported("create_target");
            Args y;
            y.a = {m, t};
            for (auto& kv : a.args.k) if (kv.first != "mobject" && kv.first != "target_mobject") y.k.push_back(kv);
            a.args = y;
            a.plain = a.cls->manim + "(" + args_text(y) + ")";
        }
        if (own_method(*a.cls, "begin")) invoke(attribute(o, "begin"), {});
        const bool members = own_method(*a.cls, "interpolate_submobject");
        if (!members && !own_method(*a.cls, "interpolate_mobject") && !own_method(*a.cls, "interpolate")) return a.plain;
        const std::string ref = m.as<MobObj>().text;
        const double time = to_real(attribute(o, "run_time"));
        std::string tail = ", run_time=" + num(time) + ", rate_func=linear";
        for (const char* n : {"remover", "introducer"}) if (const V* v = a.args.key(n)) tail += std::string(", ") + n + "=" + text_of(*v);
        if (kRemovers.count(a.cls->manim) && !a.args.key("remover")) tail += ", remover=True";
        const V* sus = a.args.key("suspend_mobject_updating");
        tail += ", suspend_mobject_updating=" + (sus ? text_of(*sus) : std::string("True")) + ")";
        try {
            if (members) {
                a.attrs["__family__"] = family_list(m, true);
                a.attrs["__start_family__"] = family_list(attribute(o, "starting_mobject"), true);
            }
            BakedTable t;
            // (inside a LaggedStart it does not begin on a frame: closer together, the nearest row is taken)
            const double frames_in = std::max(time * (in_group ? std::clamp(std::floor(60 / std::max(time, 0.01)), 1.0, 10.0) : 1) * 60, 1e-6);
            for (int k = 0; k < 3601; ++k) {
                const double alpha = std::min(1.0, k / frames_in);
                std::vector<std::string> calls;
                {
                    Moment now(*this, &calls, false, 1);
                    invoke(attribute(o, "interpolate"), Args{{real(alpha)}, {}});
                }
                t.keys.push_back(alpha);
                std::string r = row_of(calls, ref);
                t.rows.push_back(r == "()" ? "None" : r);
                if (alpha >= 1) break;
            }
            std::string name = table_name(t);
            baked.emplace_back(name, std::move(t));
            frames = true;
            return "UpdateFromAlphaFunc(" + ref + ", lambda m, a: (baked('" + name + "', a))" + tail;
        } catch (PyError& e) {
            note("what the animation " + a.cls->name + " does as it runs could not be worked out beforehand (" + e.type + ": " + e.text.substr(0, 160) + ")");
            return "Animation(" + ref + ", run_time=" + num(time) + ")";
        }
    }
    std::string with_customs(const V&, const std::vector<V>& items, const Kwargs& k, const std::vector<V>& own) {
        std::vector<std::pair<std::string, std::string>> texts;
        bool any = false;
        for (auto& c : own) {
            const bool direct = std::any_of(items.begin(), items.end(), [&](const V& i) { return i.o == c.o; });
            if (direct)  // Scene.play sets the keywords on every animation it is given
                for (auto& [n, v] : k) if (n == "run_time" || n == "rate_func" || n == "lag_ratio") set_attribute(c, n, v);
            bool frames = false;
            texts.emplace_back(c.as<AnimObj>().text, own_animation(c, frames, !direct));
            any |= frames;
        }
        // the table is made for the real progress: rate_func=... of the play goes to the others alone
        Kwargs rest;
        const V* rate = nullptr;
        for (auto& kv : k) if (any && kv.first == "rate_func") rate = &kv.second; else rest.push_back(kv);
        std::string s;
        for (auto& i : items) {
            std::string t = bare(i);
            if (rate && i.t == T::Anim && i.as<AnimObj>().plain.empty()) {
                Args y = i.as<AnimObj>().args;
                bool have = false;
                for (auto& [n, v] : y.k) if (n == "rate_func") { v = *rate; have = true; }
                if (!have) y.k.emplace_back("rate_func", *rate);
                t = i.as<AnimObj>().cls->manim + "(" + args_text(y) + ")" + i.as<AnimObj>().tail;
            } else if (rate && i.t == T::Builder) {
                const size_t at = t.find(".animate");
                if (at == std::string::npos || t.compare(at + 8, 1, ".") != 0) throw Unsupported("a rate function for several animations");
                t.insert(at + 8, "(rate_func=" + text_of(*rate) + ")");
            }
            s += (s.empty() ? "" : ", ") + t;
        }
        const std::string more = args_text({}, rest);
        if (!more.empty()) s += ", " + more;
        for (auto& [from, to] : texts) s = replace_name(s, from, to);
        return s;
    }
    V function_later(const V& f) {
        struct Later { bool& l; bool old; ~Later() { l = old; } } now{later, later};
        later = true;
        try { return named(function_text(f)); } catch (PyError&) { return f; } catch (Unsupported&) { return f; }
    }
    // ApplyFunction(f, m) is Transform(m, f(m.copy())): written that way when f is more than a chain of calls on its argument
    void apply_function(AnimObj& a, Args& x) {
        const V *f = x.get(0, "function"), *mob = x.get(1, "mobject");
        if (!f || !mob || f->t != T::Func || mob->t != T::Mob) return;
        auto& fn = f->as<FuncObj>();
        auto ps = open_params(fn);
        try {
            std::string s = function_text(*f), start = ps.empty() ? "" : "lambda " + ps[0]->name + ": ";
            if (ps.empty() || s.compare(0, start.size() + ps[0]->name.size() + 1, start + ps[0]->name + ".") == 0) return;
        } catch (PyError&) {} catch (Unsupported&) {}
        Args none_, given;
        given.a.push_back(invoke(attribute(*mob, "copy"), none_));
        V r = invoke(*f, given);
        if (r.t != T::Mob) raise("TypeError", "Functions passed to ApplyFunction must return object of type Mobject");
        Args y;
        y.a = {*mob, r};
        for (auto& [k, v] : x.k) if (k != "function" && k != "mobject") y.k.emplace_back(k, v);
        a.cls = anim_classes["Transform"];
        x = y;
    }
    // A function of alpha that is not one plain lambda (it calls another function of the script): what it does at every frame,
    // 60 a second, as a table.
    void bake_alpha(Args& x) {
        V* f = x.a.size() > 1 ? &x.a[1] : nullptr;
        for (auto& [k, v] : x.k) if (k == "update_function" && !f) f = &v;
        const V* mob = x.get(0, "mobject");
        if (!f || !mob || mob->t != T::Mob || f->t != T::Func) return;
        auto& m = mob->as<MobObj>();
        if (m.cls->manim == "ImageMobject") throw Unsupported("a picture that changes");
        bool simple = false;
        struct Calls { bool& b; ~Calls() { b = false; } } only{calls_only};
        calls_only = true;
        try { simple = function_text(*f).find("(lambda") == std::string::npos; } catch (PyError&) {} catch (Unsupported&) {}
        if (simple) return;
        const V* rt = x.key("run_time");
        try {
            int n = std::max(2, std::min((int)std::nearbyint((rt ? to_real(*rt) : 1.0) * 60) + 1, 2000));
            BakedTable t;
            for (int k = 0; k < n; ++k) {
                double alpha = (double)k / (n - 1);
                std::vector<std::string> calls;
                {
                    Moment now(*this, &calls, false, 1);
                    invoke(*f, Args{{*mob, real(alpha)}, {}});
                }
                t.keys.push_back(alpha);
                std::string r = row_of(calls, m.text);
                t.rows.push_back(r == "()" ? "None" : r);
            }
            std::string name = table_name(t);
            baked.emplace_back(name, std::move(t));
            *f = named("lambda m, a: (baked('" + name + "', a))");
        } catch (PyError& e) {
            note("what the update function of " + m.text + " does as the animation runs could not be worked out beforehand (" + e.type + ": " + e.text.substr(0, 160) + ")");
        }
    }

    // ============================================================================================ the scene
    void scene_attrs(InstObj& s) {
        s.attrs["camera"] = new_mob("self.camera", false);
        if (s.cls->manim == "MovingCameraScene" || s.cls->manim == "ZoomedScene")  // one object, however often it is asked for
            s.attrs["camera"].as<MobObj>().attrs["frame"] = new_mob("self.camera.frame", false);
        s.attrs["renderer"] = new_mob("self.renderer", false);
        s.attrs["renderer"].as<MobObj>().attrs["camera"] = s.attrs["camera"];
        s.attrs["mobjects"] = list();
        s.attrs["time"] = real(0);
        if (s.cls->manim == "ZoomedScene") {
            V camera = new_mob("self.zoomed_camera", false);
            camera.as<MobObj>().attrs["frame"] = new_mob("self.zoomed_camera.frame", false);
            s.attrs["zoomed_camera"] = camera;
            s.attrs["zoomed_display"] = new_mob("self.zoomed_display", false);
            for (auto& [k, v] : std::vector<std::pair<const char*, double>>{{"zoom_factor", 0.15}, {"image_frame_stroke_width", 3}, {"zoomed_display_height", 3}, {"zoomed_display_width", 3}})
                s.attrs[k] = real(v);
        }
    }
    std::vector<V>& shown(const V& scene) {
        V& v = scene.as<InstObj>().attrs["mobjects"];
        if (v.t != T::List) v = list();
        return v.as<ListObj>().v;
    }
    bool on_screen(const V& scene, const V& m) {
        std::vector<V> todo = shown(scene);
        while (!todo.empty()) {
            V x = todo.back();
            todo.pop_back();
            if (x.o == m.o) return true;
            if (x.t == T::Mob) for (auto& s : x.as<MobObj>().members) todo.push_back(s);
        }
        return false;
    }
    // Scene.restructure_mobjects: a group that holds one of them is taken apart. The list is a new one (a loop over the old one goes on)
    void drop(const V& scene, const std::vector<V>& ms) {
        std::set<const Obj*> gone;
        std::function<void(const V&)> family = [&](const V& m) { if (gone.insert(m.o.get()).second && m.t == T::Mob) for (auto& s : m.as<MobObj>().members) family(s); };
        for (auto& m : ms) family(m);
        std::function<bool(const V&)> holds = [&](const V& m) {
            if (gone.count(m.o.get())) return true;
            if (m.t == T::Mob) for (auto& s : m.as<MobObj>().members) if (holds(s)) return true;
            return false;
        };
        std::vector<V> kept;
        std::function<void(const std::vector<V>&)> keep = [&](const std::vector<V>& from) {
            for (auto& m : from) if (!gone.count(m.o.get())) { if (holds(m)) keep(m.as<MobObj>().members); else kept.push_back(m); }
        };
        keep(shown(scene));
        scene.as<InstObj>().attrs["mobjects"] = list(kept);
    }
    // restructure_mobjects: a group one of `out` is in goes, its other members stay
    static std::vector<V> without(const std::vector<V>& mobjects, const std::vector<V>& out) {
        std::vector<V> kept_;
        std::function<bool(const V&)> has = [&](const V& x) {
            for (auto& a : out) if (a.o == x.o) return true;
            if (x.t == T::Mob) for (auto& s : x.as<MobObj>().members) if (has(s)) return true;
            return false;
        };
        std::function<void(const V&)> keep = [&](const V& x) {
            for (auto& a : out) if (a.o == x.o) return;
            if (!has(x)) { kept_.push_back(x); return; }
            for (auto& s : x.as<MobObj>().members) keep(s);
        };
        for (auto& x : mobjects) keep(x);
        return kept_;
    }
    std::vector<V>* foreground(const V& scene) {  // the list LinearTransformationScene has
        auto& at = scene.as<InstObj>().attrs;
        return at.count("_from_play") && at["foreground_mobjects"].t == T::List ? &at["foreground_mobjects"].as<ListObj>().v : nullptr;
    }
    void take(const V& scene, const std::vector<V>& ms) {  // Scene.remove: from the foreground too
        drop(scene, ms);
        if (auto* l = foreground(scene)) l->erase(std::remove_if(l->begin(), l->end(), [&](const V& x) { for (auto& m : ms) if (m.o == x.o) return true; return false; }), l->end());
    }
    void put(const V& scene, const std::vector<V>& items, bool front = false) {
        std::vector<V> ms;
        for (auto& m : items) if (m.t == T::Mob) ms.push_back(m);
        if (auto* l = front ? nullptr : foreground(scene)) {  // Scene.add: what is in the foreground is added again on top
            for (auto& f : *l) if (std::none_of(ms.begin(), ms.end(), [&](const V& m) { return m.o == f.o; })) ms.push_back(f);
            shown(scene) = without(shown(scene), ms);
        }
        drop(scene, ms);
        auto& l = shown(scene);
        l.insert(front ? l.begin() : l.end(), ms.begin(), ms.end());
    }
    // The empty mobject of a Wait and the Group of an AnimationGroup stay in Scene.mobjects (one FadeOut each for a script that goes
    // through the list). They get a name when the script reads the list.
    V stand_in(const char* cls, const std::vector<V>& members = {}) {
        V m = new_mob("", false);
        if (mob_classes.count(cls)) m.as<MobObj>().cls = mob_classes[cls];
        m.as<MobObj>().members = members;
        return m;
    }
    void name_stand_ins(const std::vector<V>& ms) {
        for (auto& v : ms) {
            if (v.t != T::Mob || !v.as<MobObj>().text.empty()) continue;
            auto& m = v.as<MobObj>();
            name_stand_ins(m.members);
            m.text = new_name(m.cls->manim);
            emit(m.text + " = " + m.cls->manim + "(" + args_text(m.members) + ")");
        }
    }
    // self.mobjects is read: a Group that is now a mobject of the script takes the place of the one the scene has
    void name_shown(const std::vector<V>& ms) {
        size_t first = ms.size();
        auto unnamed = [](const V& m) { return m.t == T::Mob && m.as<MobObj>().text.empty(); };
        for (size_t k = ms.size(); k-- > 0;) if (unnamed(ms[k]) && !ms[k].as<MobObj>().members.empty()) first = k;
        name_stand_ins(ms);
        std::vector<V> again;
        for (size_t k = first; k < ms.size(); ++k)
            if (ms[k].t == T::Mob && !(ms[k].as<MobObj>().members.empty() && (ms[k].as<MobObj>().cls->manim == "Mobject" || ms[k].as<MobObj>().cls->manim == "Group"))) again.push_back(ms[k]);
        if (!again.empty()) emit("self.add(" + args_text(again) + ")");
    }
    // self.mobjects.remove(m), .reverse(), ...: what the script did to the list it read is what the scene has from here on
    V read_list;
    std::vector<V> read_items;
    void list_changed(const V& scene) {
        const V l = read_list;
        read_list = unset();
        if (l.t != T::List || l.o != scene.as<InstObj>().attrs["mobjects"].o) return;
        const std::vector<V> now = l.as<ListObj>().v;
        if (now.size() == read_items.size() && std::equal(now.begin(), now.end(), read_items.begin(), [](const V& a, const V& b) { return a.o == b.o; })) return;
        emit("self.clear()");
        if (!now.empty()) emit("self.add(" + args_text(now) + ")");
    }
    bool introduces(const V& a) {
        static const std::set<std::string> names{"Create", "DrawBorderThenFill", "Write", "ShowIncreasingSubsets", "ShowSubmobjectsOneByOne", "AddTextLetterByLetter",
            "AddTextWordByWord", "SpiralIn", "TypeWithCursor", "FadeIn", "GrowFromPoint", "GrowFromCenter", "GrowFromEdge", "GrowArrow", "SpinInFromNothing", "ShowPassingFlash", "Add"};
        if (a.t != T::Anim) return false;
        auto& an = a.as<AnimObj>();
        if (const V* v = an.args.key("introducer")) return truth(*v);
        const V* reverse = an.args.key("reverse");
        return names.count(an.cls->manim) && !(an.cls->manim == "Write" && reverse && truth(*reverse));
    }
    // Animation.mobject, as far as the script gives it (Unset: something the animation made and takes away again)
    V animated(const V& a) {
        if (a.t == T::Builder) return a.as<BuilderObj>().owner;
        if (a.t != T::Anim) return V();
        auto& an = a.as<AnimObj>();
        const std::string& name = an.cls->manim;
        static const std::set<std::string> several{"FadeIn", "FadeOut", "Add", "Swap", "CyclicReplace"};
        if (name == "Wait") return stand_in("Mobject");
        auto yes = [&](const char* k) { const V* v = an.args.key(k); return v && truth(*v); };
        if ((name == "Circumscribe" && !yes("fade_in") && !yes("fade_out")) || name == "ShowPassingFlashWithThinningStrokeWidth") return stand_in("Group");
        if (name == "Broadcast" || name == "FocusOn" || name == "Flash" || name == "Circumscribe") return V();
        if (name == "AnimationGroup" || name == "LaggedStart" || name == "Succession") {
            if (const V* g = an.args.key("group")) return *g;
            std::vector<V> all, ms;
            for (auto& c : flat(an.args.a)) if (!introduces(c)) { V m = animated(c); if (m.t == T::Mob) all.push_back(m); }
            for (size_t k = 0; k < all.size(); ++k) {  // remove_list_redundancies keeps the last one
                bool again = false;
                for (size_t n = k + 1; n < all.size(); ++n) again |= all[n].o == all[k].o;
                if (!again) ms.push_back(all[k]);
            }
            return stand_in("Group", ms);
        }
        if (name == "LaggedStartMap") {
            const V *cls = an.args.get(0, "animation_class"), *m = an.args.get(1, "mobject");
            if (!cls || cls->t != T::Class || !m || m->t != T::Mob) return V();
            auto one = std::make_shared<AnimObj>();
            one->cls = std::static_pointer_cast<ClassObj>(cls->o);
            return introduces(object(T::Anim, one)) ? stand_in("Group") : stand_in("Group", m->as<MobObj>().members);
        }
        std::vector<V> ms;
        for (auto& m : flat(an.args.a)) if (m.t == T::Mob) ms.push_back(m);
        if (const V* m = an.args.key("mobject")) if (m->t == T::Mob) ms.insert(ms.begin(), *m);
        if (ms.empty()) return V();
        if (name == "TransformFromCopy" && ms.size() > 1) return ms[1];
        return (several.count(name) && ms.size() > 1) || name == "Blink" ? stand_in("Group", ms) : ms[0];
    }
    // Scene.play: add_mobjects_from_animations for all of them, then _setup_scene of each (introducers); at the end clean_up_from_scene
    void introduce(const V& scene, const V& a) {
        if (a.t == T::Anim && !introduces(a) && (a.as<AnimObj>().cls->manim == "AnimationGroup" || a.as<AnimObj>().cls->manim == "LaggedStart" || a.as<AnimObj>().cls->manim == "Succession")) {
            for (auto& c : flat(a.as<AnimObj>().args.a)) introduce(scene, c);
            return;
        }
        if (a.t == T::Anim && a.as<AnimObj>().cls->manim == "LaggedStartMap") {
            const V *cls = a.as<AnimObj>().args.get(0, "animation_class"), *m = a.as<AnimObj>().args.get(1, "mobject");
            if (!cls || cls->t != T::Class || !m || m->t != T::Mob) return;
            auto one = std::make_shared<AnimObj>();
            one->cls = std::static_pointer_cast<ClassObj>(cls->o);
            if (!introduces(object(T::Anim, one))) return;
            const auto members = m->as<MobObj>().members;
            for (auto& s : members.empty() ? std::vector<V>{*m} : members) if (!on_screen(scene, s)) put(scene, {s});
            return;
        }
        if (!introduces(a)) return;
        V m = animated(a);
        if (m.t == T::Mob && !on_screen(scene, m)) put(scene, {m});
    }
    void played(const V& scene, const std::vector<V>& items, bool end, bool remover = false) {
        if (!end) {
            for (auto& a : items) if (!introduces(a)) { V m = animated(a); if (m.t == T::Mob && !on_screen(scene, m)) put(scene, {m}); }
            for (auto& a : items) introduce(scene, a);
            return;
        }
        for (auto& a : items) {
            if (a.t != T::Anim) continue;
            auto& an = a.as<AnimObj>();
            std::string name = an.cls->manim;
            auto yes = [&](const char* k) { const V* v = an.args.key(k); return v && truth(*v); };
            const bool removes = remover || yes("remover");
            if (name == "AnimationGroup" || name == "LaggedStart" || name == "Succession") { played(scene, flat(an.args.a), end, removes); continue; }
            auto args = an.args.a;
            if (name == "LaggedStartMap" && args.size() >= 2) { if (args[0].t == T::Class && args[0].as<ClassObj>().kind == 'a') name = args[0].as<ClassObj>().manim; args.erase(args.begin()); }
            std::vector<V> ms;
            for (auto& m : flat(args)) if (m.t == T::Mob) ms.push_back(m);
            if (ms.empty()) continue;
            const bool replaces = kReplacers.count(name) || yes("replace_mobject_with_target_in_scene");
            if (replaces && ms.size() >= 2) {
                bool there = false;
                if (name.find("Fade") == std::string::npos && name.find("Matching") == std::string::npos && !on_screen(scene, ms[1]))  // Scene.replace: in its place
                    for (auto& x : shown(scene)) if (!there && x.o == ms[0].o) { x = ms[1]; there = true; }
                if (!there) { drop(scene, {ms[0]}); put(scene, {ms[1]}); }
            } else if (kRemovers.count(name) || removes) take(scene, ms);
        }
    }
    // a = d.animate.shift(UP); d.shift(RIGHT); self.play(a): the target was made (and shifted) where .animate stands
    // (_AnimationBuilder.__init__), so it is written there when something happened to the mobject since
    std::vector<std::weak_ptr<BuilderObj>> builders;
    // a mobject, what is in it and the groups it is in, as the lines written so far make them
    std::vector<std::string> with_groups(const std::string& name) const {
        std::vector<std::string> out = {name}, defs;
        for (auto& l : lines) if (l.find(" = VGroup(") != std::string::npos || l.find(" = Group(") != std::string::npos) defs.push_back(l);
        for (size_t k = defs.size(); k-- > 0;) {
            const size_t eq = defs[k].find(" = "), open = defs[k].find('(');
            if (std::find(out.begin(), out.end(), defs[k].substr(0, eq)) == out.end()) continue;
            std::string word;
            for (char c : defs[k].substr(open + 1)) {
                if (std::isalnum((unsigned char)c) || c == '_') { word += c; continue; }
                if (!word.empty() && !std::isdigit((unsigned char)word[0])) out.push_back(word);
                word.clear();
            }
        }
        for (auto& l : defs) {
            const size_t eq = l.find(" = ");
            for (size_t i = 0, n = out.size(); i < n; ++i)
                if (replace_name(l.substr(eq), out[i], "") != l.substr(eq)) { out.push_back(l.substr(0, eq)); break; }
        }
        return out;
    }
    void early_targets(const std::vector<V>& items, std::string& line) {
        for (auto& it : items) {
            if (it.t == T::Anim) { early_targets(flat(it.as<AnimObj>().args.a), line); continue; }
            if (it.t != T::Builder) continue;
            auto& b = it.as<BuilderObj>();
            auto& m = b.owner.as<MobObj>();
            if (b.calls.empty() || m.inl || m.cls->manim.find("ValueTracker") != std::string::npos || line.find(b.text) == std::string::npos) continue;
            bool changed = false;
            const auto names = with_groups(m.text.substr(0, m.text.find_first_of(".[")));
            auto named = [&](const std::string& l) { for (auto& n : names) if (replace_name(l, n, "") != l) return true; return false; };
            for (size_t k = b.born; k < lines.size(); ++k)
                changed = changed || ((lines[k].rfind("self.", 0) != 0 || lines[k].rfind("self.play(", 0) == 0) && named(lines[k]));
            if (!changed) continue;
            line.replace(line.find(b.text), b.text.size(), "MoveToTarget(" + m.text + (b.options.empty() ? "" : ", " + b.options) + ")");
            std::vector<std::string> made = {m.text + ".generate_target()"};
            for (auto& c : b.calls) made.push_back(m.text + ".target." + c);
            const size_t at = b.born;
            lines.insert(lines.begin() + at, made.begin(), made.end());
            for (auto& u : numeric) if (u.line >= at) u.line += made.size();
            for (auto& w : builders) if (auto o = w.lock()) if (o->born >= at) o->born += made.size();
        }
    }
    // Scene.moving_mobjects, which LinearTransformationScene uses as a list of its own: after a play everything from the
    // first mobject that moved on (get_moving_mobjects), after a wait what is in the foreground; Scene.add adds to it as long
    // as it is not empty. Kept only for that class (its setup() makes the list); `_from_play`: the ones a play put there.
    void moved(const V& scene, const std::vector<V>& items) {
        auto& at = scene.as<InstObj>().attrs;
        if (!at.count("_from_play")) return;
        std::vector<V> anim, front = at["foreground_mobjects"].t == T::List ? at["foreground_mobjects"].as<ListObj>().v : std::vector<V>(), m;
        std::function<void(const std::vector<V>&)> collect = [&](const std::vector<V>& v) {
            for (auto& a : v) {
                if (a.t == T::Mob) anim.push_back(a);
                else if (a.t == T::Builder) anim.push_back(a.as<BuilderObj>().owner);
                else if (a.t == T::Anim) {
                    auto args = flat(a.as<AnimObj>().args.a);
                    if (a.as<AnimObj>().cls->manim.find("Transform") != std::string::npos && !args.empty()) args.resize(1);
                    collect(args);
                }
            }
        };
        collect(items);
        std::function<bool(const V&)> moves = [&](const V& x) {
            for (auto* l : {&anim, &front}) for (auto& a : *l) if (a.o == x.o) return true;
            if (x.t != T::Mob) return false;
            if (!x.as<MobObj>().updaters.empty()) return true;
            for (auto& s : x.as<MobObj>().members) if (moves(s)) return true;
            return false;
        };
        auto& l = shown(scene);
        for (size_t k = 0; k < l.size(); ++k) if (moves(l[k])) { m.assign(l.begin() + (long long)k, l.end()); break; }
        at["_any_play"] = boolean(true);  // (a wait leaves its own empty mobject on the list)
        at["_from_play"] = list(m);
        at["moving_mobjects"] = list(m);
    }
    void also_moving(const V& scene, const std::vector<V>& added) {  // Scene.add
        auto& at = scene.as<InstObj>().attrs;
        if (!at.count("_from_play") || at["moving_mobjects"].t != T::List) return;
        if (at["moving_mobjects"].as<ListObj>().v.empty() && !at.count("_any_play")) return;
        std::vector<V> all = added;
        if (at["foreground_mobjects"].t == T::List) for (auto& f : at["foreground_mobjects"].as<ListObj>().v) all.push_back(f);
        for (auto* name : {"moving_mobjects", "_from_play"}) at[name].as<ListObj>().v = without(at[name].as<ListObj>().v, all);
        auto& m = at["moving_mobjects"].as<ListObj>().v;
        for (auto& a : all) { m.erase(std::remove_if(m.begin(), m.end(), [&](const V& x) { return x.o == a.o; }), m.end()); m.push_back(a); }
    }
    std::string scene_init;  // ZoomedScene.__init__(self, ...): the keywords
    V scene_method(const V& s, const std::string& n) {
        list_changed(s);
        if (s.as<InstObj>().cls->manim == "ZoomedScene") {
            if (n == "get_zoom_factor" || n == "get_zoom_in_animation" || n == "get_zoomed_display_pop_out_animation")
                return method(n, [this, n](Args& x) { return symbol("self." + n + "(" + args_text(x) + ")", true); });
            if (n == "activate_zooming") return method(n, [this, s, n](Args& x) {
                emit("self." + n + "(" + args_text(x) + ")");
                put(s, {s.as<InstObj>().attrs["zoomed_camera"].as<MobObj>().attrs["frame"], s.as<InstObj>().attrs["zoomed_display"]});
                return none();
            });
        }
        if (n == "setup" || n == "tear_down") return method(n, [](Args&) { return none(); });
        if (n == "wait" || n == "pause") return method(n, [this, s, n](Args& x) { write_states(); emit("self." + n + "(" + timed_args(x) + ")"); put(s, {stand_in("Mobject")}); moved(s, {}); return none(); });
        if (n == "play") return method(n, [this, s](Args& x) {
            auto items = flat(x.a);
            write_states();
            std::string line = args_text(items, x.k);
            std::vector<V> own;
            for (auto& c : customs) if (line.find(c.as<AnimObj>().text) != std::string::npos) own.push_back(c);
            if (!own.empty()) line = with_customs(s, items, x.k, own);
            line = "self.play(" + line + ")";
            if (own.empty()) early_targets(items, line);
            emit(line);
            for (auto& a : items) if (a.t == T::Anim) for (auto& [k, v] : x.k) a.as<AnimObj>().attrs[k] = v;  // (setattr on each animation)
            played(s, items, false);
            moved(s, items);
            played(s, items, true);
            for (auto& c : own) {
                for (const char* n : {"finish", "clean_up_from_scene"}) if (own_method(*c.as<AnimObj>().cls, n)) invoke(attribute(c, n), n[0] == 'f' ? Args{} : Args{{s}, {}});
                customs.erase(std::remove_if(customs.begin(), customs.end(), [&](const V& v) { return v.o == c.o; }), customs.end());
            }
            std::function<void(const std::vector<V>&)> finish = [&](const std::vector<V>& all) {
                for (auto& a : all) {  // _MethodAnimation.finish calls the methods on the mobject itself: shuffled once more, then Transform.finish
                    if (a.t == T::Anim) { std::string g = a.as<AnimObj>().cls->manim; if (g == "AnimationGroup" || g == "LaggedStart" || g == "Succession") finish(flat(a.as<AnimObj>().args.a)); }
                    if (a.t == T::Builder) for (auto& [name, args] : a.as<BuilderObj>().targets) if (name == "shuffle") {
                        auto& b = a.as<BuilderObj>();
                        shuffle_members(b.owner, !args.empty() && truth(args[0]));
                        auto to = children(b.target), now = children(b.owner);
                        for (size_t k = 0; k < std::min(to.size(), now.size()); ++k) mob_call(now[k], "become", Args{{to[k]}, {}});
                    }
                }
            };
            finish(items);
            for (auto& a : items) if (a.t == T::Builder) {  // a tracker that was animated has its new number afterwards
                auto& b = a.as<BuilderObj>();
                for (auto& t : trackers) {
                    auto& m = t.as<MobObj>();
                    if (b.text.rfind(m.text + ".animate", 0) != 0) continue;
                    for (auto& [name, args] : b.targets) {
                        if (name == "set_value" && !args.empty()) m.value = args[0];
                        if (name == "increment_value" && !args.empty()) m.value = binary(Op::Add, m.value, args[0]);
                    }
                }
            }
            return none();
        });
        if (n == "add_updater") return method(n, [this, s, n](Args& x) {
            const V f = need(x, 0);
            std::string t;
            if (!keeps_state(f, false)) try { t = args_text(x); } catch (PyError&) {}
            if (!t.empty()) { emit("self." + n + "(" + t + ")"); return none(); }
            V m = new_mob(new_name("scene_updater"), false);  // an object without points that has it
            emit(m.as<MobObj>().text + " = VMobject()");
            emit("self.add(" + m.as<MobObj>().text + ")");
            add_framed(m, f, true);
            return none();
        });
        return method(n, [this, s, n](Args& x) {
            static const std::set<std::string> lists{"add", "remove", "bring_to_front", "bring_to_back", "add_foreground_mobjects"};
            static const std::set<std::string> adds{"add", "add_foreground_mobjects", "add_fixed_in_frame_mobjects", "add_fixed_orientation_mobjects", "bring_to_front"};
            auto all = flat(x.a);
            emit("self." + n + "(" + (lists.count(n) ? args_text(all, x.k) : args_text(x)) + ")");
            auto& at = s.as<InstObj>().attrs;
            if (n == "add_foreground_mobjects" && at.count("_from_play") && at["foreground_mobjects"].t == T::List) {
                auto& front = at["foreground_mobjects"].as<ListObj>().v;
                for (auto& a : all) front.erase(std::remove_if(front.begin(), front.end(), [&](const V& x) { return x.o == a.o; }), front.end());
                front.insert(front.end(), all.begin(), all.end());
            }
            if (adds.count(n)) { also_moving(s, all); put(s, all); }
            else if (n == "bring_to_back") put(s, all, true);
            else if (n == "remove" || n == "remove_foreground_mobjects") take(s, all);
            else if (n == "clear") s.as<InstObj>().attrs["mobjects"] = list();
            else if (n == "wait_until") put(s, {stand_in("Mobject")});
            return s;
        });
    }

    // ============================================================================================ names that are there
    ClassP base_class(const std::string& name, char kind) {
        auto c = std::make_shared<ClassObj>();
        c->name = c->manim = name;
        c->kind = kind;
        c->mro = {c, plain};
        kept.push_back(c);
        return c;
    }
    ClassP error_class(const std::string& name, const std::vector<std::string>& bases) {
        auto c = base_class(name, 'e');
        c->mro = {c};
        for (auto& b : bases) for (auto& m : errors[b]->mro) if (std::find(c->mro.begin(), c->mro.end(), m) == c->mro.end()) c->mro.push_back(m);
        if (bases.empty()) c->mro.push_back(plain);
        errors[name] = c;
        builtins[name] = object(T::Class, c);
        return c;
    }
    void make_manim();
    void make_builtins();
    void make_math(std::map<std::string, V>& m);
    void make_itertools(std::map<std::string, V>& m);
    bool is_instance(const V& v, const V& c);
    std::string format(const V& v, const std::string& spec);
    std::string percent(const std::string& s, const V& args);
    V make_color(const V& v);
    // ManimColor.from_rgb((0, 0.5, 1)), from_hsv((0.3, 1, 1)) ... (utils/color/core.py)
    V color_maker(const std::string& n) {
        if (n == "from_rgb" || n == "from_rgba" || n == "from_hex" || n == "parse") return native(n, [this](Args& x) {
            if (x.a.size() != 1 || !x.k.empty()) throw Unsupported("a colour with an opacity");
            if (x.a[0].t == T::List && !x.a[0].as<ListObj>().v.empty() && !x.a[0].as<ListObj>().v[0].number()) {
                std::vector<V> all;
                for (auto& c : x.a[0].as<ListObj>().v) all.push_back(make_color(c));
                return list(all);
            }
            return make_color(x.a[0]);
        });
        if (n == "gradient") return manim["color_gradient"];
        if (n == "from_hsv") return native(n, [this](Args& x) {  // colorsys.hsv_to_rgb
            const auto c = all_items(need(x, 0));
            if (x.a.size() != 1 || !x.k.empty() || c.size() != 3) throw Unsupported("a colour with an opacity");
            const double h = to_real(c[0]), s = to_real(c[1]), v = to_real(c[2]), i = std::trunc(h * 6), f = h * 6 - i;
            const double p = v * (1 - s), q = v * (1 - s * f), t = v * (1 - s * (1 - f));
            const double all[6][3] = {{v, t, p}, {q, v, p}, {p, v, t}, {p, q, v}, {t, p, v}, {v, p, q}};
            const double* r = all[(((long long)i % 6) + 6) % 6];
            return make_color(list({real(r[0]), real(r[1]), real(r[2])}));
        });
        throw Unsupported("ManimColor." + n);
    }

    // VectorScene, LinearTransformationScene: classes written in Python (data/vector_space_scene.py), run as if the script had them
    void make_vector_scenes() {
        std::ifstream f(find_data_file("vector_space_scene.py"), std::ios::binary);
        std::string code;
        for (std::istreambuf_iterator<char> it(f), end; it != end; ++it) if (*it != '\r') code += *it;
        if (code.empty()) return;
        auto tree = parse(code);
        std::function<void(const NodeP&)> elsewhere = [&](const NodeP& n) {  // (not lines of the script)
            if (!n) return;
            n->line = 0;
            for (auto* l : {&n->a, &n->b, &n->c, &n->d}) for (auto& x : *l) elsewhere(x);
            for (auto& p : n->params) elsewhere(p.fallback);
        };
        for (auto& n : tree) elsewhere(n);
        vector_scenes = make_env(nullptr);
        vector_scenes->global = true;
        for (auto& [k, v] : manim) vector_scenes->g[name_id(k)] = v;
        run(tree, vector_scenes);
        for (auto n : {"VectorScene", "LinearTransformationScene"}) if (V* v = vector_scenes->own(name_id(n))) manim[n] = *v;
        scenes.clear();
    }
    EnvP vector_scenes;
    // Runs the script up to the end of construct(). False: there is no such scene.
    bool perform(const std::string& scene) {
        char here = 0;
        stack_start = &here;
        auto tree = parse(source);
        if (source.find("VectorScene") != std::string::npos || source.find("LinearTransformationScene") != std::string::npos) make_vector_scenes();
        look_for_writes(tree);
        for (auto& s : tree) {
            try { run({s}, globals); } catch (Unsupported& u) {  // what the scene does not use does not matter
                const bool named = s->k == K::Def || s->k == K::Class, set = s->k == K::Assign && s->a.size() == 1 && s->a[0]->k == K::Name;
                if (!named && !set) throw;
                auto broken = std::make_shared<ModuleObj>();
                broken->name = u.what();
                store(globals, named ? s->id : s->a[0]->id, object(T::Module, broken));
            }
        }
        ClassP pick;
        for (auto& c : scenes) if (scene.empty() ? !pick && c->find("construct") : c->name == scene) pick = c;
        if (!pick) return false;
        scene_name = pick->name;
        scene_base = pick->manim;
        if (auto seed = config.find("seed"); seed != config.end() && seed->second.integer())  // Scene.__init__
            for (auto lib : {"random", "numpy.random"}) invoke(attribute(module(lib), "seed"), Args{{seed->second}, {}});
        Args x;
        V s = instance(object(T::Class, pick), x);
        in_scene = true;
        invoke(attribute(s, "setup"), {});
        invoke(attribute(s, "construct"), {});
        invoke(attribute(s, "tear_down"), {});
        if (!half_set.empty()) throw Unsupported("a member put into its group a second time");
        return true;
    }
    bool go(const std::string& scene, FlatScript& out, std::string& why) {
        char here = 0;
        const auto began = std::chrono::steady_clock::now();
        if (!perform(scene)) { why = "there is no scene class"; return false; }
        stack_start = &here;
        // (a script that itself takes long is not run several times)
        const double took = std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count() - engine_time;
        if (took > 0.3 || !bake_together()) bake();
        if (again) return false;
        if (!sampled.empty()) {  // every frame once more: a graph is also asked at the places a dot on it goes to
            EvalInfo info;
            EvalOptions o;
            o.no_traces = true;
            o.each_frame = [](double, const std::map<std::string, MobPtr>&) {};
            engine(lines, info, o);
            for (auto& f : sampled) {
                auto& t = live.tables[f.id];
                if (t.keys.empty()) continue;
                const std::string name = table_name(t), from = "baked_value('" + f.id + "'", to = "baked_value('" + name + "'";
                auto rename = [&](std::string& l) { for (size_t at = l.find(from); at != std::string::npos; at = l.find(from, at + to.size())) l.replace(at, from.size(), to); };
                for (auto& l : lines) rename(l);
                for (auto& [id, b] : baked) for (auto& r : b.rows) rename(r);
                if (std::none_of(baked.begin(), baked.end(), [&](auto& b) { return b.first == name; })) baked.emplace_back(name, t);
            }
        }
        for (auto& u : framed) {
            auto& t = live.calls[u.id];
            if (u.off || t.keys.empty()) { t = BakedTable{{0.0}, {"None"}}; }
            const std::string name = table_name(t) + "_" + u.id.substr(5, u.id.size() - 6), from = "baked_calls('" + u.id + "'", to = "baked_calls('" + name + "'";
            for (auto& l : lines) for (size_t at = l.find(from); at != std::string::npos; at = l.find(from, at + to.size())) l.replace(at, from.size(), to);
            baked.emplace_back(name, t);
        }
        out.code = script_text(lines);
        out.tables = std::move(baked);
        out.notes = notes;
        return true;
    }
};
thread_local Runner* R = nullptr;

// ------------------------------------------------------------------------------------------------ formats
std::string Runner::format(const V& v, const std::string& spec) {
    if (v.t == T::Sym) {  // f"{line.get_length():.3f}": the number as it is at this place of the script
        if (spec.empty()) return str_of(v);
        return format(real(to_real(v)), spec);
    }
    if (spec.empty()) return str_of(v);
    if (!v.number() && v.t != T::Str) raise("TypeError", "unsupported format string passed to " + type_name(v) + ".__format__");
    auto c = letters(spec);
    size_t p = 0;
    std::string fill = " ";
    char align = 0, sign = '-';
    bool zero = false, alt = false;
    auto is = [&](size_t k, const char* set) { return k < c.size() && c[k].size() == 1 && std::strchr(set, c[k][0]); };
    if (is(1, "<>^=")) { fill = c[0]; align = c[1][0]; p = 2; } else if (is(0, "<>^=")) { align = c[0][0]; p = 1; }
    if (is(p, "+- ")) sign = c[p++][0];
    if (is(p, "#")) { alt = true; ++p; }
    if (is(p, "0")) { zero = true; ++p; }
    int width = 0, prec = -1;
    char group = 0, type = 0;
    while (is(p, "0123456789")) width = width * 10 + (c[p++][0] - '0');
    if (is(p, ",_")) group = c[p++][0];
    if (is(p, ".")) { ++p; prec = 0; while (is(p, "0123456789")) prec = prec * 10 + (c[p++][0] - '0'); }
    if (p < c.size()) type = c[p++][0];
    if (p != c.size() || width > 10000 || prec > 300) raise("ValueError", "Invalid format specifier '" + spec + "'");
    std::string body, lead;
    if (v.t == T::Str) {
        if (type && type != 's') raise("ValueError", std::string("Unknown format code '") + type + "' for object of type 'str'");
        auto l = letters(text(v));
        if (prec >= 0 && (size_t)prec < l.size()) l.resize((size_t)prec);
        body = joined(l, "");
        if (!align) align = '<';
    } else {
        bool whole = v.integer() && (!type || std::strchr("dxXobcn", type));
        if (!whole && type && std::strchr("dxXobc", type)) raise("ValueError", std::string("Unknown format code '") + type + "' for object of type 'float'");
        bool neg = whole ? v.i < 0 : std::signbit(v.real()) && v.real() == v.real();
        if (whole) {
            unsigned long long u = neg ? 0ULL - (unsigned long long)v.i : (unsigned long long)v.i;
            if (type == 'c') body = std::string(1, (char)v.i);
            else {
                unsigned b = type == 'x' || type == 'X' ? 16 : type == 'o' ? 8 : type == 'b' ? 2 : 10;
                do { body.insert(body.begin(), (type == 'X' ? "0123456789ABCDEF" : "0123456789abcdef")[u % b]); u /= b; } while (u);
                if (alt && b != 10) lead = std::string("0") + type;
            }
        } else {
            double x = std::fabs(v.real());
            bool pc = type == '%';
            if (pc) x *= 100;
            char t = pc ? 'f' : type ? type : 'g';
            if (t == 'n') t = 'g';
            if (!std::strchr("eEfFgG", t)) raise("ValueError", std::string("Unknown format code '") + type + "'");
            if (std::isnan(x)) body = "nan";
            else if (std::isinf(x)) body = "inf";
            else if (!type && prec < 0) body = float_repr(x);
            else {
                char f[8], b[400];
                std::snprintf(f, sizeof f, "%%%s.*%c", alt ? "#" : "", t);
                std::snprintf(b, sizeof b, f, prec < 0 ? 6 : prec, x);
                body = b;
                if (!type && body.find_first_of(".en") == std::string::npos) body += ".0";
            }
            if (pc) body += "%";
        }
        if (group) {
            size_t e = 0;
            while (e < body.size() && std::isdigit((unsigned char)body[e])) ++e;
            for (long long k = (long long)e - 3; k > 0; k -= 3) body.insert((size_t)k, 1, group);
        }
        lead = std::string(neg ? "-" : sign == '-' ? "" : std::string(1, sign)) + lead;
        if (!align) { align = zero ? '=' : '>'; if (zero) fill = "0"; }
    }
    if (zero && align != '=' && fill == " ") fill = "0";
    long long gap = (long long)width - (long long)letter_count(lead + body);
    std::string l, r;
    for (long long k = 0; k < gap; ++k) (align == '<' || (align == '^' && k >= gap / 2) ? r : l) += fill;
    return align == '=' ? lead + l + body : l + lead + body + r;
}
std::string Runner::percent(const std::string& s, const V& args) {
    std::vector<V> v = args.t == T::Tuple ? args.as<ListObj>().v : std::vector<V>{args};
    std::string out;
    size_t at = 0;
    for (size_t p = 0; p < s.size(); ++p) {
        if (s[p] != '%') { out += s[p]; continue; }
        size_t q = p + 1;
        while (q < s.size() && std::strchr("-+ #0123456789.", s[q])) ++q;
        if (q >= s.size()) raise("ValueError", "incomplete format");
        char c = s[q];
        std::string flags = s.substr(p + 1, q - p - 1);
        p = q;
        if (c == '%') { out += '%'; continue; }
        if (!std::strchr("disrfFeEgG", c)) throw Unsupported("this % format");
        if (at >= v.size()) raise("TypeError", "not enough arguments for format string");
        V x = v[at++];
        char b[500];
        if (c == 's' || c == 'r') { if (!flags.empty()) throw Unsupported("this % format"); out += str_of(x, c == 'r'); continue; }
        if (c == 'd' || c == 'i') { std::snprintf(b, sizeof b, ("%" + flags + "lld").c_str(), (long long)to_real(x)); out += b; continue; }
        std::snprintf(b, sizeof b, ("%" + flags + c).c_str(), to_real(x));
        out += b;
    }
    if (at < v.size() && args.t != T::Dict) raise("TypeError", "not all arguments converted during string formatting");
    return out;
}
}  // namespace

// ------------------------------------------------------------------------------------------------ operations
V symbol(const std::string& text, bool atom) {
    auto o = std::make_shared<SymObj>();
    o->text = atom ? text : "(" + text + ")";
    if (R) {
        o->at = o->seen = R->changes.size();
        o->live = R->symbolic || R->inside > 0;
        if (!o->live) R->read_values.push_back(o);
    }
    return object(T::Sym, o);
}
std::string type_name(const V& v) {
    switch (v.t) {
        case T::None: return "NoneType"; case T::Bool: return v.np ? "numpy.bool" : "bool"; case T::Int: return v.np ? "numpy.int64" : "int"; case T::Float: return v.np ? "numpy.float64" : "float";
        case T::Str: return v.as<StrObj>().color ? "Color" : "str"; case T::List: return "list"; case T::Tuple: return "tuple"; case T::Dict: return "dict"; case T::Set: return "set";
        case T::Range: return "range"; case T::Slice: return "slice"; case T::Iter: return "generator"; case T::Arr: return "numpy.ndarray"; case T::Func: return "function";
        case T::Native: return v.as<NativeObj>().type ? "type" : "builtin_function_or_method"; case T::Class: return "type"; case T::Inst: return v.as<InstObj>().cls->name;
        case T::Super: return "super"; case T::Module: return "module"; case T::Sym: return "Sym"; case T::Mob: return v.as<MobObj>().cls->name;
        case T::Anim: return v.as<AnimObj>().cls->name; case T::Builder: return "AnimBuilder"; case T::Named: return "Named"; case T::Ellipsis: return "ellipsis";
        default: return "object";
    }
}
std::vector<V> items_of(const V& v) { return R->all_items(v); }
V shuffled_list(const V& v) {
    if (v.t != T::Mob) return v;
    const bool own = v.as<MobObj>().has_part && v.as<MobObj>().part == "submobjects";  // text.submobjects
    V o = own ? v.as<MobObj>().owner : v, l = list(R->children(o));
    l.as<ListObj>().owner = o;
    return l;
}
void list_changed(const V& l) { if (l.t == T::List && l.as<ListObj>().owner.t == T::Mob) R->set_members(l.as<ListObj>().owner, l.as<ListObj>().v); }
V call(const V& f, Args args) { return R->invoke(f, std::move(args)); }

bool is_point_list(const V& v) { return v.t == T::Sym && R->inside == 0 && !R->symbolic && R->point_list(v.as<SymObj>().text); }
bool is_point(const V& v) {
    if (v.t != T::Sym || R->inside > 0 || R->symbolic || is_point_list(v)) return false;
    const std::string& t = v.as<SymObj>().text;
    if (!t.empty() && t.back() == ']') return t.rfind('[') != std::string::npos && R->point_list(t.substr(0, t.rfind('[')));  // c.get_vertices()[0]
    for (const char* n : {".get_x()", ".get_y()", ".get_z()", ".get_value()", ".get_length()", ".get_angle()", ".width", ".height", ".get_width()", ".get_height()"})
        if (const size_t k = std::char_traits<char>::length(n); t.size() >= k && t.compare(t.size() - k, k, n) == 0) return false;
    auto gives = [](const std::string& expr) {
        try { R->ask(expr, false); return true; }
        catch (PyError& e) { if (e.type != "NeedsEngine") throw; return false; }
    };
    R->ask_all({t, t + "[0]", t + "[1]", t + "[2]"});
    return !gives(t) && gives(t + "[0]");
}
void ask_together(const std::vector<V>& v) {
    std::vector<std::string> t;
    for (auto& x : v) if (x.t == T::Sym) t.push_back(x.as<SymObj>().text);
    if (t.size() > 1) R->ask_all(t);
}
double to_real(const V& v) {
    if (v.number()) return v.real();
    if (v.t == T::Sym) {
        if (const V* w = R->fixed_value(v)) return to_real(*w);
        return R->ask(R->sym_text(v), false);
    }
    if (v.t == T::Arr && v.as<ArrObj>().size() == 1) { Args x; return to_real(array_attr(v, "item").as<NativeObj>().f(x)); }
    if (v.t == T::Str) {
        std::string s = text(v);
        size_t a = s.find_first_not_of(" \t\n"), b = s.find_last_not_of(" \t\n");
        s = a == std::string::npos ? "" : s.substr(a, b - a + 1);
        char* end = nullptr;
        double d = std::strtod(s.c_str(), &end);
        if (s.empty() || *end || s.find_first_of("xX") != std::string::npos) raise("ValueError", "could not convert string to float: " + str_repr(text(v)));
        return d;
    }
    raise("TypeError", "float() argument must be a string or a real number, not '" + type_name(v) + "'");
}
const V* engine_value(const V& v) { return R->symbolic ? nullptr : R->settled(v); }
const std::string& engine_text(const V& v) { return R->sym_text(v); }
long long to_index(const V& v) {
    if (v.integer()) return v.i;
    if (v.t == T::Sym) return (long long)to_real(v);
    if (v.t == T::Arr && v.as<ArrObj>().kind == 'i' && v.as<ArrObj>().shape.empty()) return (long long)to_real(v);
    raise("TypeError", "'" + type_name(v) + "' object cannot be interpreted as an integer");
}
bool truth(const V& v) {
    switch (v.t) {
        case T::None: return false;
        case T::Bool: case T::Int: return v.i != 0;
        case T::Float: return v.f != 0;
        case T::Str: return !v.as<StrObj>().s.empty();
        case T::List: case T::Tuple: return !v.as<ListObj>().v.empty();
        case T::Dict: case T::Set: return !v.as<DictObj>().items.empty();
        case T::Range: return v.as<RangeObj>().size() > 0;
        case T::Arr:
            if (v.as<ArrObj>().size() != 1) raise("ValueError", "The truth value of an array with more than one element is ambiguous. Use a.any() or a.all()");
            return to_real(v) != 0;
        case T::Sym: return to_real(v) != 0;
        case T::Inst: if (v.as<InstObj>().cls->find("__bool__")) throw Unsupported("__bool__"); if (v.as<InstObj>().cls->find("__len__")) return R->length_of(v) > 0; return true;
        default: return true;
    }
}
bool same(const V& a, const V& b) {
    if ((a.t == T::Sym) != (b.t == T::Sym)) {  // a.get_color() in (RED, BLUE)
        const V *x = a.t == T::Sym ? engine_value(a) : &a, *y = b.t == T::Sym ? engine_value(b) : &b;
        if (x && y) return same(*x, *y);
    }
    if (a.number() && b.number()) return a.integer() && b.integer() ? a.i == b.i : a.real() == b.real();
    if (a.t == T::Native || b.t == T::Native) {  // a.dtype == float, == "float64", == np.float64
        auto n = [](const V& v) { return v.t == T::Native ? v.as<NativeObj>().name : v.t == T::Str ? text(v) : std::string(); };
        std::string x = n(a), y = n(b);
        if (x.rfind("dtype:", 0) == 0 || y.rfind("dtype:", 0) == 0) {
            for (auto* s : {&x, &y}) { if (s->rfind("dtype:", 0) == 0) s->erase(0, 6); if (*s == "float64" || *s == "int64") s->resize(s->size() - 2); if (*s == "bool_") *s = "bool"; }
            return x == y;
        }
    }
    if (a.t != b.t) {
        if (a.t == T::Arr || b.t == T::Arr) return truth(compare(Op::Eq, a, b));
        return false;
    }
    switch (a.t) {
        case T::None: case T::Ellipsis: return true;
        case T::Str: return a.as<StrObj>().s == b.as<StrObj>().s;
        case T::List: case T::Tuple: {
            if (a.o == b.o) return true;
            auto &x = a.as<ListObj>().v, &y = b.as<ListObj>().v;
            if (x.size() != y.size()) return false;
            for (size_t k = 0; k < x.size(); ++k) if (!same(x[k], y[k])) return false;
            return true;
        }
        case T::Dict: case T::Set: {
            auto &x = a.as<DictObj>(), &y = b.as<DictObj>();
            if (x.items.size() != y.items.size()) return false;
            for (auto& [k, v] : x.items) { V* w = y.find(k); if (!w || !same(v, *w)) return false; }
            return true;
        }
        case T::Range: { auto &x = a.as<RangeObj>(), &y = b.as<RangeObj>(); return x.size() == y.size() && x.from == y.from && x.step == y.step; }
        case T::Arr: return a.o == b.o || truth(compare(Op::Eq, a, b));
        case T::Inst:
            if (a.o != b.o) if (const V* f = a.as<InstObj>().cls->find("__eq__")) return truth(R->invoke(R->bind(*f, a, a.as<InstObj>().cls.get()), Args{{b}, {}}));
            if (a.o != b.o && a.as<InstObj>().cls == b.as<InstObj>().cls && a.as<InstObj>().cls->data) {
                auto &x = a.as<InstObj>().attrs, &y = b.as<InstObj>().attrs;
                return x.size() == y.size() && std::all_of(x.begin(), x.end(), [&](auto& kv) { auto it = y.find(kv.first); return it != y.end() && same(kv.second, it->second); });
            }
            return a.o == b.o;
        default: return a.o == b.o;
    }
}
static const char* dunder(Op op, bool right) {
    switch (op) {
        case Op::Add: return right ? "__radd__" : "__add__"; case Op::Sub: return right ? "__rsub__" : "__sub__"; case Op::Mul: return right ? "__rmul__" : "__mul__";
        case Op::Div: return right ? "__rtruediv__" : "__truediv__"; case Op::Pow: return right ? "__rpow__" : "__pow__"; case Op::MatMul: return right ? "__rmatmul__" : "__matmul__";
        case Op::Mod: return right ? "__rmod__" : "__mod__"; case Op::FloorDiv: return right ? "__rfloordiv__" : "__floordiv__";
        case Op::Lt: return right ? "__gt__" : "__lt__"; case Op::Gt: return right ? "__lt__" : "__gt__"; case Op::Le: return right ? "__ge__" : "__le__"; case Op::Ge: return right ? "__le__" : "__ge__";
        default: return "";
    }
}
static bool by_method(Op op, const V& a, const V& b, V& out) {
    if (a.t == T::Inst) if (const V* f = a.as<InstObj>().cls->find(dunder(op, false))) { out = R->invoke(R->bind(*f, a, a.as<InstObj>().cls.get()), Args{{b}, {}}); return true; }
    if (b.t == T::Inst) if (const V* f = b.as<InstObj>().cls->find(dunder(op, true))) { out = R->invoke(R->bind(*f, b, b.as<InstObj>().cls.get()), Args{{a}, {}}); return true; }
    return false;
}
static V sym_op(Op op, const V& a, const V& b) {
    if (op != Op::Add && op != Op::Sub && op != Op::Mul && op != Op::Div && op != Op::Pow) {
        const V *x = a.t == T::Sym ? engine_value(a) : &a, *y = b.t == T::Sym ? engine_value(b) : &b;  // v @ w, length % 2: the numbers
        if (x && y) return binary(op, *x, *y);
        raise("TypeError", std::string("unsupported operand type(s) for ") + op_text(op) + ": '" + type_name(a) + "' and '" + type_name(b) + "'");
    }
    auto t = [&](const V& v) { std::string s = R->text_of(v); return v.t == T::Arr || v.t == T::List || v.t == T::Tuple ? "np.array(" + s + ")" : s; };
    return symbol(t(a) + " " + op_text(op) + " " + t(b));
}
V compare(Op op, const V& a, const V& b) {
    if (op == Op::Is || op == Op::IsNot) {
        bool r = a.t == b.t && (a.number() ? a.real() == b.real() && a.np == b.np : a.t == T::Str ? text(a) == text(b) : a.o == b.o);
        return boolean(r == (op == Op::Is));
    }
    if (op == Op::In || op == Op::NotIn) {
        bool r = false;
        if (b.t == T::Str) r = text(b).find(text(a)) != std::string::npos;
        else if (b.t == T::Dict || b.t == T::Set) r = b.as<DictObj>().find(a) != nullptr;
        else if (b.t == T::Inst && b.as<InstObj>().cls->find("__contains__")) throw Unsupported("__contains__");
        else if (b.t == T::Arr && a.number()) { for (size_t k = 0; k < b.as<ArrObj>().size() && b.as<ArrObj>().kind != 'O'; ++k) r |= array_at(b.as<ArrObj>(), k) == a.real(); }
        else for (auto& x : items_of(b)) if (x.o && x.o == a.o ? true : same(x, a)) { r = true; break; }
        return boolean(r == (op == Op::In));
    }
    if (a.t == T::Sym || b.t == T::Sym) {  // m.get_color() == RED, m.get_x() == 0
        const V *x = a.t == T::Sym ? engine_value(a) : &a, *y = b.t == T::Sym ? engine_value(b) : &b;
        if (x && y) return compare(op, *x, *y);
        if (op == Op::Eq || op == Op::Ne) return boolean((to_real(a) == to_real(b)) == (op == Op::Eq));
    }
    if (a.t == T::Arr || b.t == T::Arr) {
        if (a.t == T::None || b.t == T::None || a.t == T::Str || b.t == T::Str) throw Unsupported("an array compared with this");
        return array_binary(op, a, b);
    }
    if (op == Op::Eq || op == Op::Ne) return boolean(same(a, b) == (op == Op::Eq));
    if (a.t == T::Sym || b.t == T::Sym || (a.number() && b.number())) {
        double x = to_real(a), y = to_real(b);
        V r = boolean(op == Op::Lt ? x < y : op == Op::Le ? x <= y : op == Op::Gt ? x > y : x >= y);
        r.np = a.np || b.np;
        return r;
    }
    if (a.t == T::Str && b.t == T::Str) { int c = text(a).compare(text(b)); return boolean(op == Op::Lt ? c < 0 : op == Op::Le ? c <= 0 : op == Op::Gt ? c > 0 : c >= 0); }
    if ((a.t == T::List || a.t == T::Tuple) && a.t == b.t) {
        auto &x = a.as<ListObj>().v, &y = b.as<ListObj>().v;
        for (size_t k = 0; k < std::min(x.size(), y.size()); ++k) if (!same(x[k], y[k])) return compare(op, x[k], y[k]);
        return compare(op, integer((long long)x.size()), integer((long long)y.size()));
    }
    V out;
    if (by_method(op, a, b, out)) return out;
    if (a.t == T::Set) throw Unsupported("comparing sets");
    raise("TypeError", std::string("'") + op_text(op) + "' not supported between instances of '" + type_name(a) + "' and '" + type_name(b) + "'");
}
V unary(Op op, const V& v) {
    if (v.t == T::Sym && op == Op::Inv) if (V c = R->color_of(v); c.t == T::Str) return unary(op, c);
    if (v.t == T::Sym) { if (op == Op::Pos) return v; if (op == Op::Neg) return symbol("-" + R->sym_text(v)); }
    if (v.t == T::Str && v.as<StrObj>().color && op == Op::Inv) return R->color_value("~" + R->text_of(v));
    if (v.t == T::Arr) return array_unary(op, v);
    if (v.t == T::Float && op != Op::Inv) return real(op == Op::Neg ? -v.f : v.f, v.np);
    if (v.integer()) { if (v.t == T::Bool && v.np && op == Op::Inv) { V r = boolean(!v.i); r.np = true; return r; } return integer(op == Op::Neg ? -v.i : op == Op::Inv ? ~v.i : v.i, v.np); }
    if (v.t == T::Inst) throw Unsupported("an operator of a class of the script");
    raise("TypeError", std::string("bad operand type for unary ") + op_text(op) + ": '" + type_name(v) + "'");
}
static V number_op(Op op, const V& a, const V& b) {
    bool np = a.np || b.np;
    if (a.integer() && b.integer()) {
        long long x = a.i, y = b.i;
        if (a.t == T::Bool && b.t == T::Bool && op >= Op::And && op <= Op::Xor) return boolean(op == Op::And ? x & y : op == Op::Or ? x | y : x ^ y);
        double r = 0;
        switch (op) {
            case Op::Add: r = (double)x + (double)y; break; case Op::Sub: r = (double)x - (double)y; break; case Op::Mul: r = (double)x * (double)y; break;
            case Op::FloorDiv: case Op::Mod: {
                if (!y) { if (np) return integer(0, true); raise("ZeroDivisionError", "integer division or modulo by zero"); }
                long long q = x / y, m = x % y;
                if (m && (m < 0) != (y < 0)) { --q; m += y; }
                return integer(op == Op::Mod ? m : q, np);
            }
            case Op::Pow: {
                if (y < 0) { if (np) raise("ValueError", "Integers to negative integer powers are not allowed."); if (!x) raise("ZeroDivisionError", "0.0 cannot be raised to a negative power"); return real(std::pow((double)x, (double)y)); }
                if (std::pow(std::fabs((double)x), (double)y) > 9e18) throw Unsupported("very large whole numbers");
                long long p = 1;
                for (long long k = 0; k < y && p != 0; ++k) { p *= x; if (x == 1 || x == -1) { p = x == 1 || y % 2 == 0 ? 1 : -1; break; } }
                return integer(p, np);
            }
            case Op::And: return integer(x & y, np); case Op::Or: return integer(x | y, np); case Op::Xor: return integer(x ^ y, np);
            case Op::Shl: if (y < 0 || y > 40 || std::llabs(x) > (1LL << 22)) throw Unsupported("very large whole numbers"); return integer(x * (1LL << y), np);
            case Op::Shr: if (y < 0 || y > 62) throw Unsupported("this shift"); return integer(x >> y, np);
            default: break;
        }
        if (op != Op::Div && op != Op::MatMul) {
            if (std::fabs(r) > 9e18) throw Unsupported("very large whole numbers");
            return integer(op == Op::Add ? x + y : op == Op::Sub ? x - y : x * y, np);
        }
    }
    double x = a.real(), y = b.real();
    switch (op) {
        case Op::Add: return real(x + y, np); case Op::Sub: return real(x - y, np); case Op::Mul: return real(x * y, np);
        case Op::Div: if (y == 0 && !np) raise("ZeroDivisionError", "division by zero"); return real(x / y, np);
        case Op::FloorDiv: if (y == 0 && !np) raise("ZeroDivisionError", "float floor division by zero"); return real(std::floor(x / y), np);
        case Op::Mod: { if (y == 0) { if (np) return real(std::numeric_limits<double>::quiet_NaN(), true); raise("ZeroDivisionError", "float modulo"); } double m = std::fmod(x, y); return real(m != 0 && (m < 0) != (y < 0) ? m + y : m, np); }
        case Op::Pow:
            if (x < 0 && y != std::floor(y)) { if (np) return real(std::numeric_limits<double>::quiet_NaN(), true); throw Unsupported("complex numbers"); }
            if (x == 0 && y < 0 && !np) raise("ZeroDivisionError", "0.0 cannot be raised to a negative power");
            return real(std::pow(x, y), np);
        default: raise("TypeError", std::string("unsupported operand type(s) for ") + op_text(op) + ": '" + type_name(a) + "' and '" + type_name(b) + "'");
    }
}
V binary(Op op, const V& a, const V& b) {
    if (a.number() && b.number()) return number_op(op, a, b);
    if (a.t == T::Mob && op == Op::MatMul) return R->value_call(a, "c2p", Args{b.t == T::Tuple || b.t == T::List ? b.as<ListObj>().v : std::vector<V>{b}, {}});
    if (a.t == T::Mob && a.as<MobObj>().tracker && b.t != T::Mob)  // tracker + 1: a new tracker with that value
        return R->invoke(R->manim[a.as<MobObj>().cls->manim], Args{{binary(op, R->value_call(a, "get_value", {}), b)}, {}});
    if (a.t == T::Mob && b.t == T::Mob && (op == Op::Add || op == Op::Sub) && a.as<MobObj>().cls->manim == "VGroup") return R->group_operator(a, b, op == Op::Add);
    if (a.t == T::Sym) if (V c = R->color_of(a); c.t == T::Str) return binary(op, c, b);  // q.get_color() + RED
    if (b.t == T::Sym) if (V c = R->color_of(b); c.t == T::Str) return binary(op, a, c);
    if ((a.t == T::Str && a.as<StrObj>().color) || (b.t == T::Str && b.as<StrObj>().color)) {  // ManimColor.__add__ ... __xor__
        const V& o = a.t == T::Str && a.as<StrObj>().color ? b : a;
        bool known = op == Op::Add || op == Op::Sub || op == Op::Mul || op == Op::Div || op == Op::FloorDiv || op == Op::Mod || op == Op::Pow || op == Op::And || op == Op::Or || op == Op::Xor;
        if (known && (o.number() || (o.t == T::Str && o.as<StrObj>().color))) return R->color_value("(" + R->text_of(a) + " " + op_text(op) + " " + R->text_of(b) + ")");
    }
    if (a.t == T::Str && op == Op::Mod) return str(R->percent(text(a), b));
    V out;
    if (by_method(op, a, b, out)) return out;
    if ((a.t == T::Sym || b.t == T::Sym) && (op == Op::Mod || op == Op::FloorDiv) && (a.t == T::Sym || a.number()) && (b.t == T::Sym || b.number()))
        return number_op(op, a.t == T::Sym ? real(to_real(a)) : a, b.t == T::Sym ? real(to_real(b)) : b);  // number.get_value() % 2: the engine is asked for it
    // ax.p2c(p) * 0.1: an array of two or three numbers, not a point
    if (a.t == T::Sym && R->number_list(a.as<SymObj>().text)) if (const V* w = engine_value(a)) return binary(op, *w, b);
    if (b.t == T::Sym && R->number_list(b.as<SymObj>().text)) if (const V* w = engine_value(b)) return binary(op, a, *w);
    if (a.t == T::Sym || b.t == T::Sym) return sym_op(op, a, b);
    if (a.t == T::Arr || b.t == T::Arr) {
        const V& o = a.t == T::Arr ? b : a;
        if (o.t != T::Arr && !o.number() && o.t != T::List && o.t != T::Tuple)
            raise("TypeError", std::string("unsupported operand type(s) for ") + op_text(op) + ": '" + type_name(a) + "' and '" + type_name(b) + "'");
        return array_binary(op, a, b);
    }
    if (a.t == T::Str && b.t == T::Str && op == Op::Add) return str(text(a) + text(b));
    if ((a.t == T::List || a.t == T::Tuple) && b.t == a.t && op == Op::Add) { auto v = a.as<ListObj>().v; auto& w = b.as<ListObj>().v; v.insert(v.end(), w.begin(), w.end()); return list(v, a.t); }
    if (op == Op::Mul && (a.integer() || b.integer())) {
        const V &s = a.integer() ? b : a, &n = a.integer() ? a : b;
        if (s.t == T::Str) { std::string r; for (long long k = 0; k < n.i; ++k) r += text(s); return str(r); }
        if (s.t == T::List || s.t == T::Tuple) {  // (a NumPy whole number times a list makes an array)
            if (n.np) return array_binary(op, a, b);
            std::vector<V> r; for (long long k = 0; k < n.i; ++k) r.insert(r.end(), s.as<ListObj>().v.begin(), s.as<ListObj>().v.end()); return list(r, s.t);
        }
    }
    if ((a.np && (b.t == T::List || b.t == T::Tuple)) || (b.np && (a.t == T::List || a.t == T::Tuple))) return array_binary(op, a, b);
    if (a.t == T::Set && b.t == T::Set) {
        auto d = std::make_shared<DictObj>();
        auto &x = a.as<DictObj>(), &y = b.as<DictObj>();
        for (auto& [k, v] : x.items) if (op == Op::Or || (op == Op::And && y.find(k)) || ((op == Op::Sub || op == Op::Xor) && !y.find(k))) d->set(k, v);
        if (op == Op::Or || op == Op::Xor) for (auto& [k, v] : y.items) if (op == Op::Or || !x.find(k)) d->set(k, v);
        return object(T::Set, d);
    }
    if (a.t == T::Dict && b.t == T::Dict && op == Op::Or) { auto d = std::make_shared<DictObj>(a.as<DictObj>()); for (auto& [k, v] : b.as<DictObj>().items) d->set(k, v); return object(T::Dict, d); }
    if (a.t == T::Native || a.t == T::Class) if (op == Op::Or) return a;  // int | None in an annotation
    if (a.t == T::Module || b.t == T::Module) throw Unsupported((a.t == T::Module ? a : b).as<ModuleObj>().name);
    raise("TypeError", std::string("unsupported operand type(s) for ") + op_text(op) + ": '" + type_name(a) + "' and '" + type_name(b) + "'");
}
std::string str_of(const V& v, bool repr) {
    auto inner = [](const std::vector<V>& l) { std::string s; for (auto& x : l) s += (s.empty() ? "" : ", ") + str_of(x, true); return s; };
    switch (v.t) {
        case T::None: return "None";
        case T::Bool: return repr && v.np ? (v.i ? "np.True_" : "np.False_") : v.i ? "True" : "False";
        case T::Int: return repr && v.np ? "np.int64(" + std::to_string(v.i) + ")" : std::to_string(v.i);
        case T::Float: return repr && v.np ? "np.float64(" + float_repr(v.f) + ")" : float_repr(v.f);
        case T::Str: return repr ? str_repr(text(v)) : text(v);
        case T::List: return "[" + inner(v.as<ListObj>().v) + "]";
        case T::Tuple: if (auto& t = v.as<ListObj>(); t.names) {
            std::string s;
            for (size_t k = 0; k < t.v.size(); ++k) s += (k ? ", " : "") + (*t.names)[k] + "=" + str_of(t.v[k], true);
            return t.kind + "(" + s + ")";
        }
            return "(" + inner(v.as<ListObj>().v) + (v.as<ListObj>().v.size() == 1 ? ",)" : ")");
        case T::Dict: { std::string s; for (auto& [a, b] : v.as<DictObj>().items) s += (s.empty() ? "" : ", ") + str_of(a, true) + ": " + str_of(b, true); return "{" + s + "}"; }
        case T::Named: return v.as<NamedObj>().text;
        case T::Sym: if (const V* w = engine_value(v)) return str_of(*w, repr); raise("NeedsEngine", v.as<SymObj>().text);
        case T::Inst: {
            auto& i = v.as<InstObj>();
            const V* f = repr ? nullptr : i.cls->find("__str__");
            if (!f) f = i.cls->find("__repr__");
            if (f) return text(R->invoke(R->bind(*f, v, i.cls.get()), {}));
            if (i.cls->kind == 'e' && !repr) { auto it = i.attrs.find("args"); if (it == i.attrs.end() || it->second.as<ListObj>().v.empty()) return ""; auto& a = it->second.as<ListObj>().v; return a.size() == 1 ? str_of(a[0]) : str_of(it->second); }
            break;
        }
        case T::Arr: return array_text(v, repr);
        default: break;
    }
    throw Unsupported("the text of a " + type_name(v));
}

// ------------------------------------------------------------------------------------------------ what is there from the start
namespace {
bool Runner::is_instance(const V& v, const V& c) {
    if (c.t == T::Tuple) { for (auto& x : c.as<ListObj>().v) if (is_instance(v, x)) return true; return false; }
    if (c.t == T::Class) {
        auto* k = &c.as<ClassObj>();
        if (k == plain.get()) return true;
        if (v.t == T::Mob) return v.as<MobObj>().cls->is(k);
        if (v.t == T::Anim) return v.as<AnimObj>().cls->is(k);
        if (v.t == T::Inst) return v.as<InstObj>().cls->is(k);
        return false;
    }
    if (c.t != T::Native) raise("TypeError", "isinstance() arg 2 must be a type, a tuple of types, or a union");
    const std::string& n = c.as<NativeObj>().name;
    if (n == "int") return v.integer() && (!v.np);
    if (n == "float") return v.t == T::Float;
    if (n == "bool") return v.t == T::Bool && !v.np;
    if (n == "str") return v.t == T::Str;
    if (n == "list") return v.t == T::List;
    if (n == "tuple") return v.t == T::Tuple;
    if (n == "dict") return v.t == T::Dict;
    if (n == "set") return v.t == T::Set;
    if (n == "range") return v.t == T::Range;
    if (n == "slice") return v.t == T::Slice;
    if (n == "ndarray") return v.t == T::Arr;
    if (n == "floating" || n == "float64") return v.t == T::Float && v.np;
    if (n == "integer" || n == "int64") return v.t == T::Int && v.np;
    if (n == "bool_") return v.t == T::Bool && v.np;
    if (n == "number") return (v.t == T::Int || v.t == T::Float) && v.np;
    throw Unsupported("isinstance(x, " + n + ")");
}

void Runner::make_builtins() {
    plain = std::make_shared<ClassObj>();
    plain->name = "object";
    plain->mro = {plain};
    auto& b = builtins;
    b["object"] = object(T::Class, plain);
    auto def = [&](const std::string& n, std::function<V(Args&)> f, bool type = false) { b[n] = native(n, std::move(f), type); };
    def("len", [this](Args& x) { return integer(length_of(need(x, 0))); });
    def("range", [](Args& x) {
        auto r = std::make_shared<RangeObj>();
        if (x.a.empty() || x.a.size() > 3) raise("TypeError", "range expected 1 to 3 arguments");
        if (x.a.size() == 1) r->to = to_index(x.a[0]);
        else { r->from = to_index(x.a[0]); r->to = to_index(x.a[1]); if (x.a.size() > 2) r->step = to_index(x.a[2]); }
        if (!r->step) raise("ValueError", "range() arg 3 must not be zero");
        return object(T::Range, r);
    }, true);
    def("enumerate", [this](Args& x) {
        const V* s = x.get(1, "start");
        long long k = s ? to_index(*s) : 0;
        std::vector<V> out;
        for (auto& v : all_items(need(x, 0))) out.push_back(list({integer(k++), v}, T::Tuple));
        return iter_of(out);
    }, true);
    def("zip", [this](Args& x) {
        if (const V* s = x.key("strict")) if (truth(*s)) throw Unsupported("zip(strict=True)");
        std::vector<std::shared_ptr<IterObj>> its;
        for (auto& v : x.a) its.push_back(iterator(v));
        std::vector<V> out;
        while (!its.empty()) {
            std::vector<V> row(its.size());
            bool all = true;
            for (size_t k = 0; k < its.size() && all; ++k) all = its[k]->next(row[k]);
            if (!all) break;
            out.push_back(list(std::move(row), T::Tuple));
            if (out.size() > 20000000) throw Unsupported("an iterator without an end");
        }
        return iter_of(std::move(out));
    }, true);
    def("map", [this](Args& x) {
        V f = need(x, 0);
        std::vector<std::shared_ptr<IterObj>> its;
        for (size_t k = 1; k < x.a.size(); ++k) its.push_back(iterator(x.a[k]));
        std::vector<V> out;
        for (;;) {
            Args y;
            bool all = !its.empty();
            for (auto& i : its) { V v; all = all && i->next(v); y.a.push_back(v); }
            if (!all) break;
            step(Node{K::Pass});
            out.push_back(invoke(f, std::move(y)));
        }
        return iter_of(std::move(out));
    }, true);
    def("filter", [this](Args& x) { std::vector<V> out; for (auto& v : all_items(need(x, 1))) if (truth(x.a[0].t == T::None ? v : invoke(x.a[0], Args{{v}, {}}))) out.push_back(v); return iter_of(out); }, true);
    def("reversed", [this](Args& x) { auto v = all_items(need(x, 0)); std::reverse(v.begin(), v.end()); return iter_of(v); }, true);
    // what does not depend on the order of a set (sorted by a key: the order of equal ones does)
    auto unordered = [this](const V& v) { const bool was = any_order; any_order = true; auto r = all_items(v); any_order = was; return r; };
    def("sorted", [this, unordered](Args& x) { return list(in_order(x.key("key") ? all_items(need(x, 0)) : unordered(need(x, 0)), x)); });
    def("sum", [this](Args& x) { const V* s = x.get(1, "start"); V r = s ? *s : integer(0); for (auto& v : all_items(need(x, 0))) r = binary(Op::Add, r, v); return r; });
    for (bool low : {true, false}) def(low ? "min" : "max", [this, low, unordered](Args& x) {
        auto v = x.a.size() == 1 ? x.key("key") ? all_items(x.a[0]) : unordered(x.a[0]) : x.a;
        const V *key = x.key("key"), *other = x.key("default");
        if (v.empty()) { if (other) return *other; raise("ValueError", std::string(low ? "min" : "max") + "() iterable argument is empty"); }
        auto of = [&](const V& e) { return key && key->t != T::None ? invoke(*key, Args{{e}, {}}) : e; };
        V best = v[0], k = of(best);
        for (size_t j = 1; j < v.size(); ++j) { V q = of(v[j]); if (truth(compare(low ? Op::Lt : Op::Gt, q, k))) { best = v[j]; k = q; } }
        return best;
    });
    def("abs", [](Args& x) {
        V v = need(x, 0);
        if (v.t == T::Sym) return symbol("abs(" + R->sym_text(v) + ")", true);
        if (v.t == T::Float) return real(std::fabs(v.f), v.np);
        if (v.integer()) return integer(std::llabs(v.i), v.np);
        if (v.t == T::Arr) return attribute_of(numpy_module(), "abs", x);
        raise("TypeError", "bad operand type for abs(): '" + type_name(v) + "'");
    });
    def("round", [](Args& x) {
        V v = need(x, 0);
        const V* n = x.get(1, "ndigits");
        bool whole = !n || n->t == T::None;
        if (v.integer()) { if (!whole && to_index(*n) < 0) throw Unsupported("round to tens"); return integer(v.i, v.np); }
        if (v.t == T::Arr) return attribute_of(numpy_module(), "round", x);
        double d = to_real(v);
        if (whole) { if (!std::isfinite(d)) raise("ValueError", "cannot convert float NaN to integer"); return integer((long long)std::nearbyint(d)); }
        long long k = to_index(*n);
        if (v.np || k < 0) { double p = std::pow(10.0, (double)std::llabs(k)); return real(k < 0 ? std::nearbyint(d / p) * p : std::nearbyint(d * p) / p, v.np); }
        char s[400];
        std::snprintf(s, sizeof s, "%.*f", (int)std::min(k, 60LL), d);
        return real(std::strtod(s, nullptr));
    });
    def("int", [](Args& x) {
        if (x.a.empty()) return integer(0);
        if (const V* b = x.get(1, "base")) {  // int("ff", 16), int("101", 2)
            const long long base = to_index(*b);
            std::string s = text(x.a[0]);
            s.erase(std::remove(s.begin(), s.end(), '_'), s.end());
            const size_t sign = !s.empty() && (s[0] == '-' || s[0] == '+') ? 1 : 0;
            if (s.size() > sign + 2 && s[sign] == '0' && std::strchr(base == 16 ? "xX" : base == 2 ? "bB" : base == 8 ? "oO" : "?", s[sign + 1])) s.erase(sign, 2);
            char* end = nullptr;
            const long long r = std::strtoll(s.c_str(), &end, (int)base);
            if (base < 2 || base > 36 || s.size() > 15) throw Unsupported("int with this base");
            if (s.empty() || *end) raise("ValueError", "invalid literal for int() with base " + std::to_string(base) + ": " + str_repr(text(x.a[0])));
            return integer(r);
        }
        const V& v = x.a[0];
        if (v.integer()) return integer(v.i);
        if (v.t == T::Str) { double d = 0; try { d = to_real(v); } catch (PyError&) { raise("ValueError", "invalid literal for int() with base 10: " + str_repr(text(v))); } if (text(v).find_first_of(".eEn") != std::string::npos) raise("ValueError", "invalid literal for int() with base 10: " + str_repr(text(v))); if (std::fabs(d) > 9e15) throw Unsupported("very large whole numbers"); return integer((long long)d); }
        double d = to_real(v);
        if (std::isnan(d)) raise("ValueError", "cannot convert float NaN to integer");
        if (std::isinf(d)) raise("OverflowError", "cannot convert float infinity to integer");
        if (std::fabs(d) > 9e18) throw Unsupported("very large whole numbers");
        return integer((long long)d);
    }, true);
    def("float", [](Args& x) { return real(x.a.empty() ? 0 : to_real(x.a[0])); }, true);
    def("bool", [](Args& x) { return boolean(!x.a.empty() && truth(x.a[0])); }, true);
    def("str", [](Args& x) { if (x.a.empty()) return str(""); if (x.a.size() > 1) throw Unsupported("str of bytes"); return str(str_of(x.a[0])); }, true);
    def("repr", [](Args& x) { return str(str_of(need(x, 0), true)); });
    def("list", [this](Args& x) { return list(x.a.empty() ? std::vector<V>() : all_items(x.a[0])); }, true);
    def("tuple", [this](Args& x) { return list(x.a.empty() ? std::vector<V>() : all_items(x.a[0]), T::Tuple); }, true);
    def("set", [this, unordered](Args& x) { return set_from(x.a.empty() ? std::vector<V>() : unordered(x.a[0])); }, true);
    def("frozenset", [this, unordered](Args& x) { V s = set_from(x.a.empty() ? std::vector<V>() : unordered(x.a[0])); s.as<DictObj>().frozen = true; return s; }, true);
    def("dict", [this](Args& x) { V d = dict(); Args y = x; invoke(attribute(d, "update"), y); return d; }, true);
    def("any", [this](Args& x) { for (auto& v : all_items(need(x, 0))) if (truth(v)) return boolean(true); return boolean(false); });
    def("all", [this](Args& x) { for (auto& v : all_items(need(x, 0))) if (!truth(v)) return boolean(false); return boolean(true); });
    def("print", [](Args&) { return none(); });
    def("isinstance", [this](Args& x) { return boolean(is_instance(need(x, 0), need(x, 1))); });
    def("issubclass", [](Args& x) { if (need(x, 0).t != T::Class || need(x, 1).t != T::Class) throw Unsupported("issubclass"); return boolean(x.a[0].as<ClassObj>().is(&x.a[1].as<ClassObj>())); });
    def("callable", [](Args& x) { const V& v = need(x, 0); return boolean(v.t == T::Func || v.t == T::Native || v.t == T::Class || v.t == T::Named || v.t == T::Builder || (v.t == T::Mob && v.as<MobObj>().owner.t == T::Mob)); });
    def("hasattr", [this](Args& x) { try { return boolean(find_attribute(need(x, 0), text(need(x, 1))).t != T::Unset); } catch (PyError& e) { if (e.type != "AttributeError") throw; return boolean(false); } });
    def("getattr", [this](Args& x) {
        V v = unset();
        try { v = find_attribute(need(x, 0), text(need(x, 1))); } catch (PyError& e) { if (e.type != "AttributeError" || x.a.size() < 3) throw; }
        if (v.t != T::Unset) return v;
        if (x.a.size() > 2) return x.a[2];
        raise("AttributeError", "'" + type_name(x.a[0]) + "' object has no attribute '" + text(x.a[1]) + "'");
    });
    def("setattr", [this](Args& x) { set_attribute(need(x, 0), text(need(x, 1)), need(x, 2)); return none(); });
    def("type", [this](Args& x) {
        if (x.a.size() != 1) throw Unsupported("type with three arguments");
        const V& v = x.a[0];
        if (v.t == T::Mob) return object(T::Class, v.as<MobObj>().cls);
        if (v.t == T::Anim) return object(T::Class, v.as<AnimObj>().cls);
        if (v.t == T::Inst) return object(T::Class, v.as<InstObj>().cls);
        if (type_name(v).rfind("numpy.", 0) == 0) { auto& np = manim["np"].as<ModuleObj>().attrs; auto t = np.find(type_name(v).substr(6)); if (t != np.end()) return t->second; }
        auto it = builtins.find(type_name(v));
        if (it == builtins.end()) throw Unsupported("type of a " + type_name(v));
        return it->second;
    }, true);
    def("id", [](Args& x) { return integer((long long)(std::hash<const void*>()(need(x, 0).o.get()) >> 2)); });
    def("divmod", [](Args& x) { return list({binary(Op::FloorDiv, need(x, 0), need(x, 1)), binary(Op::Mod, x.a[0], x.a[1])}, T::Tuple); });
    def("pow", [](Args& x) { if (x.a.size() != 2) throw Unsupported("pow with three arguments"); return binary(Op::Pow, x.a[0], x.a[1]); });
    def("ord", [](Args& x) { auto& s = text(need(x, 0)); if (s.size() != 1) throw Unsupported("ord of this"); return integer((unsigned char)s[0]); });
    def("chr", [](Args& x) { long long c = to_index(need(x, 0)); if (c < 0 || c > 127) throw Unsupported("chr of this"); return str(std::string(1, (char)c)); });
    def("format", [this](Args& x) { return str(format(need(x, 0), x.a.size() > 1 ? text(x.a[1]) : "")); });
    def("iter", [this](Args& x) { if (x.a.size() != 1) throw Unsupported("iter with two arguments"); return object(T::Iter, iterator(x.a[0])); });
    def("next", [](Args& x) {
        if (need(x, 0).t != T::Iter) throw Unsupported("next of a " + type_name(x.a[0]));
        V v;
        if (x.a[0].as<IterObj>().next(v)) return v;
        if (x.a.size() > 1) return x.a[1];
        raise("StopIteration", "");
    });
    def("slice", [](Args& x) { auto s = std::make_shared<SliceObj>(); if (x.a.size() == 1) s->to = x.a[0]; else { s->from = need(x, 0); s->to = need(x, 1); if (x.a.size() > 2) s->step = x.a[2]; } return object(T::Slice, s); }, true);
    def("super", [](Args& x) {
        if (x.a.size() != 2 || x.a[0].t != T::Class) throw Unsupported("super like this");
        auto o = std::make_shared<SuperObj>();
        o->after = &x.a[0].as<ClassObj>();
        o->self = x.a[1];
        return object(T::Super, o);
    });
    for (auto& [n, w] : std::vector<std::pair<const char*, char>>{{"staticmethod", 's'}, {"classmethod", 'c'}, {"property", 'p'}}) {
        char c = w;
        def(n, [c](Args& x) { if (x.a.size() != 1 || x.a[0].t != T::Func) throw Unsupported("this decorator"); auto f = std::make_shared<FuncObj>(x.a[0].as<FuncObj>()); f->wrap = c; return object(T::Func, f); });
    }
    error_class("BaseException", {});
    error_class("Exception", {"BaseException"});
    for (auto& [n, base] : std::vector<std::pair<const char*, const char*>>{{"ArithmeticError", "Exception"}, {"LookupError", "Exception"}, {"ValueError", "Exception"},
             {"TypeError", "Exception"}, {"AttributeError", "Exception"}, {"NameError", "Exception"}, {"RuntimeError", "Exception"}, {"AssertionError", "Exception"},
             {"StopIteration", "Exception"}, {"ImportError", "Exception"}, {"OSError", "Exception"}, {"NeedsEngine", "Exception"}, {"Warning", "Exception"},
             {"ZeroDivisionError", "ArithmeticError"}, {"OverflowError", "ArithmeticError"}, {"KeyError", "LookupError"}, {"IndexError", "LookupError"},
             {"NotImplementedError", "RuntimeError"}, {"RecursionError", "RuntimeError"}, {"ModuleNotFoundError", "ImportError"}, {"FileNotFoundError", "OSError"},
             {"LinAlgError", "ValueError"}, {"UFuncTypeError", "TypeError"}, {"UserWarning", "Warning"}}) error_class(n, {base});
    error_class("AxisError", {"ValueError", "IndexError"});
    for (auto n : {"NeedsEngine", "LinAlgError", "UFuncTypeError", "AxisError"}) b.erase(n);
    // what is there in Python and not here: said by its name
    for (std::string n : {"open", "input", "eval", "exec", "compile", "globals", "locals", "vars", "dir", "bytes", "bytearray", "complex", "memoryview", "hash", "delattr", "hex", "oct", "bin", "ascii", "__import__"})
        def(n, [n](Args&) -> V { throw Unsupported(n + "()"); }, n == "complex" || n == "bytes");
    def("exec", [this](Args& x) {  // of a function that is written out (written_out)
        const V &src = need(x, 0), &d = need(x, 1);
        if (src.t != T::Str || d.t != T::Dict) throw Unsupported("exec()");
        auto known = exec_parsed.find(text(src));
        if (known == exec_parsed.end()) known = exec_parsed.emplace(text(src), parse(text(src))).first;
        EnvP e = make_env(globals);
        exec_envs.push_back(e);
        for (auto& [k, v] : d.as<DictObj>().items) if (k.t == T::Str) e->put(name_id(text(k)), v);
        run(known->second, e);
        for (auto& [id, v] : e->vars) d.as<DictObj>().set(str(id_name(id)), v);
        return none();
    });
    b["__name__"] = str("__flatten__");
    b["__file__"] = str(path);
    for (auto& [n, v] : b) builtin_ids[name_id(n)] = v;
}

void Runner::make_math(std::map<std::string, V>& m) {
    struct Fn { const char* n; double (*f)(double); };
    static const Fn fns[] = {{"sin", std::sin}, {"cos", std::cos}, {"tan", std::tan}, {"asin", std::asin}, {"acos", std::acos}, {"atan", std::atan}, {"sinh", std::sinh},
        {"cosh", std::cosh}, {"tanh", std::tanh}, {"asinh", std::asinh}, {"acosh", std::acosh}, {"atanh", std::atanh}, {"exp", std::exp}, {"expm1", std::expm1}, {"log1p", std::log1p},
        {"log2", std::log2}, {"log10", std::log10}, {"sqrt", std::sqrt}, {"fabs", std::fabs}, {"erf", std::erf}, {"erfc", std::erfc}, {"gamma", std::tgamma}, {"lgamma", std::lgamma},
        {"radians", [](double x) { return x * 0.017453292519943295; }}, {"degrees", [](double x) { return x * 57.29577951308232; }}};
    for (auto& e : fns) {
        auto f = e.f;
        m[e.n] = native(e.n, [f](Args& x) { double a = to_real(need(x, 0)), r = f(a); if (std::isnan(r) && !std::isnan(a)) raise("ValueError", "math domain error"); if (std::isinf(r) && !std::isinf(a)) raise("ValueError", "math range error"); return real(r); });
    }
    auto def = [&](const char* n, std::function<V(Args&)> f) { m[n] = native(n, std::move(f)); };
    def("log", [](Args& x) { double a = to_real(need(x, 0)); if (a <= 0) raise("ValueError", "math domain error"); return real(x.a.size() > 1 ? std::log(a) / std::log(to_real(x.a[1])) : std::log(a)); });
    def("floor", [](Args& x) { return integer((long long)std::floor(to_real(need(x, 0)))); });
    def("ceil", [](Args& x) { return integer((long long)std::ceil(to_real(need(x, 0)))); });
    def("trunc", [](Args& x) { return integer((long long)to_real(need(x, 0))); });
    def("atan2", [](Args& x) { return real(std::atan2(to_real(need(x, 0)), to_real(need(x, 1)))); });
    def("pow", [](Args& x) { return real(std::pow(to_real(need(x, 0)), to_real(need(x, 1)))); });
    def("fmod", [](Args& x) { return real(std::fmod(to_real(need(x, 0)), to_real(need(x, 1)))); });
    def("copysign", [](Args& x) { return real(std::copysign(to_real(need(x, 0)), to_real(need(x, 1)))); });
    def("hypot", [](Args& x) { double s = 0; for (auto& v : x.a) s = std::hypot(s, to_real(v)); return real(s); });
    def("dist", [](Args& x) { auto a = items_of(need(x, 0)), b = items_of(need(x, 1)); if (a.size() != b.size()) raise("ValueError", "both points must have the same number of dimensions"); double s = 0; for (size_t k = 0; k < a.size(); ++k) s = std::hypot(s, to_real(a[k]) - to_real(b[k])); return real(s); });
    def("isclose", [](Args& x) { if (!x.k.empty()) throw Unsupported("math.isclose with tolerances"); double a = to_real(need(x, 0)), b = to_real(need(x, 1)); return boolean(std::fabs(a - b) <= 1e-9 * std::max(std::fabs(a), std::fabs(b))); });
    def("isnan", [](Args& x) { return boolean(std::isnan(to_real(need(x, 0)))); });
    def("isinf", [](Args& x) { return boolean(std::isinf(to_real(need(x, 0)))); });
    def("isfinite", [](Args& x) { return boolean(std::isfinite(to_real(need(x, 0)))); });
    def("gcd", [](Args& x) { long long a = 0; for (auto& v : x.a) { long long b = std::llabs(to_index(v)); while (b) { long long t = a % b; a = b; b = t; } } return integer(a); });
    def("factorial", [](Args& x) { long long n = to_index(need(x, 0)), r = 1; if (n < 0) raise("ValueError", "factorial() not defined for negative values"); if (n > 20) throw Unsupported("very large whole numbers"); for (long long k = 2; k <= n; ++k) r *= k; return integer(r); });
    def("comb", [](Args& x) { long long n = to_index(need(x, 0)), k = to_index(need(x, 1)); if (k > n) return integer(0); double r = 1; for (long long j = 1; j <= k; ++j) r = r * (double)(n - k + j) / (double)j; if (r > 9e15) throw Unsupported("very large whole numbers"); return integer((long long)std::nearbyint(r)); });
    m["pi"] = real(3.141592653589793);
    m["e"] = real(2.718281828459045);
    m["tau"] = real(6.283185307179586);
    m["inf"] = real(std::numeric_limits<double>::infinity());
    m["nan"] = real(std::numeric_limits<double>::quiet_NaN());
}
void Runner::make_itertools(std::map<std::string, V>& m) {
    auto def = [&](const char* n, std::function<V(Args&)> f) { m[n] = native(n, std::move(f)); };
    def("chain", [this](Args& x) { std::vector<V> o; for (auto& v : x.a) { auto s = all_items(v); o.insert(o.end(), s.begin(), s.end()); } return iter_of(o); });
    def("product", [this](Args& x) {
        std::vector<std::vector<V>> p;
        for (auto& v : x.a) p.push_back(all_items(v));
        const V* r = x.key("repeat");
        if (r) { auto one = p; p.clear(); for (long long k = 0; k < to_index(*r); ++k) p.insert(p.end(), one.begin(), one.end()); }
        std::vector<V> o{list({}, T::Tuple)};
        for (auto& l : p) { std::vector<V> n; for (auto& a : o) for (auto& b : l) { auto t = a.as<ListObj>().v; t.push_back(b); n.push_back(list(t, T::Tuple)); } o = n; if (o.size() > 5000000) throw Unsupported("a very large product"); }
        return iter_of(o);
    });
    for (bool perm : {false, true}) def(perm ? "permutations" : "combinations", [this, perm](Args& x) {
        auto v = all_items(need(x, 0));
        size_t r = x.a.size() > 1 ? (size_t)to_index(x.a[1]) : v.size();
        std::vector<V> o;
        std::vector<size_t> at;
        std::function<void()> go = [&] {
            if (at.size() == r) { std::vector<V> t; for (size_t k : at) t.push_back(v[k]); o.push_back(list(t, T::Tuple)); if (o.size() > 2000000) throw Unsupported("very many combinations"); return; }
            for (size_t k = perm || at.empty() ? 0 : at.back() + 1; k < v.size(); ++k) { if (std::find(at.begin(), at.end(), k) != at.end()) continue; at.push_back(k); go(); at.pop_back(); }
        };
        go();
        return iter_of(o);
    });
    def("cycle", [this](Args& x) {
        auto v = std::make_shared<std::vector<V>>(all_items(need(x, 0)));
        auto k = std::make_shared<size_t>(0);
        auto i = std::make_shared<IterObj>();
        i->more = [v, k](V& out) { if (v->empty()) return false; out = (*v)[(*k)++ % v->size()]; return true; };
        return object(T::Iter, i);
    });
    def("count", [](Args& x) {
        auto at = std::make_shared<V>(x.a.empty() ? integer(0) : x.a[0]);
        V step = x.a.size() > 1 ? x.a[1] : integer(1);
        auto i = std::make_shared<IterObj>();
        i->more = [at, step](V& out) { out = *at; *at = binary(Op::Add, *at, step); return true; };
        return object(T::Iter, i);
    });
    def("repeat", [](Args& x) {
        V v = need(x, 0);
        if (x.a.size() > 1) return iter_of(std::vector<V>((size_t)std::max(0LL, to_index(x.a[1])), v));
        auto i = std::make_shared<IterObj>();
        i->more = [v](V& out) { out = v; return true; };
        return object(T::Iter, i);
    });
    def("accumulate", [this](Args& x) { if (x.a.size() > 1 || !x.k.empty()) throw Unsupported("accumulate with a function"); std::vector<V> o; for (auto& v : all_items(need(x, 0))) o.push_back(o.empty() ? v : binary(Op::Add, o.back(), v)); return iter_of(o); });
    def("islice", [this](Args& x) {
        long long a = x.a.size() > 2 ? to_index(x.a[1]) : 0, b = to_index(x.a.size() > 2 ? x.a[2] : need(x, 1));
        if (x.a.size() > 3) throw Unsupported("islice with a step");
        auto it = iterator(x.a[0]);
        std::vector<V> o;
        V v;
        for (long long k = 0; k < b && it->next(v); ++k) if (k >= a) o.push_back(v);
        return iter_of(o);
    });
    def("zip_longest", [this](Args& x) {
        std::vector<std::vector<V>> p;
        size_t n = 0;
        for (auto& v : x.a) { p.push_back(all_items(v)); n = std::max(n, p.back().size()); }
        const V* f = x.key("fillvalue");
        std::vector<V> o;
        for (size_t k = 0; k < n; ++k) { std::vector<V> t; for (auto& l : p) t.push_back(k < l.size() ? l[k] : f ? *f : none()); o.push_back(list(t, T::Tuple)); }
        return iter_of(o);
    });
}

// The text of data/manim_utils.py, once, and the names in it (true: not in `from manim import *`)
static const std::string& utils_text() {
    static const std::string all = [] {
        std::ifstream f(fs::u8path(find_data_file("manim_utils.py")), std::ios::binary);
        std::string s((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        s.erase(std::remove(s.begin(), s.end(), '\r'), s.end());
        return s;
    }();
    return all;
}
static const std::vector<std::pair<std::string, bool>>& utils_names() {
    static const std::vector<std::pair<std::string, bool>> names = [] {
        std::vector<std::pair<std::string, bool>> out;
        bool hidden = false;
        std::istringstream in(utils_text());
        for (std::string l; std::getline(in, l);) {
            if (l.rfind("# ====", 0) == 0) hidden = true;
            if (l.rfind("def ", 0) == 0) out.emplace_back(l.substr(4, l.find('(') - 4), hidden);
        }
        return out;
    }();
    return names;
}
V Runner::utils_function(const std::string& name) {
    if (!utils_env) {
        auto tree = parse(utils_text());
        std::function<void(const NodeP&)> unnumbered = [&](const NodeP& n) {  // (the lines are not the script's)
            if (!n) return;
            n->line = 0;
            for (auto* l : {&n->a, &n->b, &n->c, &n->d}) for (auto& x : *l) unnumbered(x);
            for (auto& p : n->params) unnumbered(p.fallback);
        };
        for (auto& n : tree) unnumbered(n);
        auto e = std::make_shared<Env>();
        e->global = true;
        e->put(name_id("np"), manim["np"]);
        e->put(name_id("math"), module("math"));
        utils_env = e;
        run(tree, e);
    }
    V* v = utils_env->own(name_id(name));
    if (!v) throw Unsupported(name);
    return *v;
}

V Runner::make_color(const V& v) {
    if (v.t == T::Str) return v.as<StrObj>().color ? v : color(text(v));
    if (v.t == T::List || v.t == T::Tuple || v.t == T::Arr) {
        // three floats are 0..1, any other numbers 0..255; the string is ManimColor.to_hex (which truncates), what is written keeps the digits
        std::vector<double> d;
        bool whole = false;  // (one whole number among them and all are parts of 255: color/core.py)
        for (auto& x : items_of(v)) { d.push_back(to_real(x)); whole |= x.t != T::Float; }
        if (d.size() < 3) raise("ValueError", "a colour needs three numbers");
        d.resize(3);
        if (whole) for (double& x : d) x /= 255;
        const double e = whole ? 1e-9 : 0;
        const Color c{d[0] + e, d[1] + e, d[2] + e, 1};
        return whole ? color(c.to_hex()) : color(c.to_hex(), "ManimColor([" + num(d[0]) + ", " + num(d[1]) + ", " + num(d[2]) + "])");  // (to_hex() cuts off)
    }
    if (v.integer()) { char b[24]; std::snprintf(b, sizeof b, "#%06llX", v.i); return color(b); }
    return color("#000000");
}
void Runner::make_manim() {
    auto& api = manim_api();
    auto& m = manim;
    auto add = [&](std::map<std::string, ClassP>& to, const std::string& n, char kind) { if (!to.count(n)) to[n] = base_class(n, kind); m[n] = object(T::Class, to[n]); };
    for (auto& [n, c] : api.mobjects) add(mob_classes, n, 'm');
    for (auto n : {"VMobject", "Mobject", "VGroup", "Group", "VDict", "ValueTracker"}) add(mob_classes, n, 'm');
    for (auto n : {"get_det_text", "index_labels"}) add(mob_classes, n, 'm');  // functions that make a mobject, called like a class
    for (auto& [n, c] : api.animations) add(anim_classes, n, 'a');
    for (auto n : {"Scene", "MovingCameraScene", "ThreeDScene", "ZoomedScene", "VectorScene", "LinearTransformationScene", "SpecialThreeDScene"}) add(scene_classes, n, 's');
    auto rates = std::make_shared<ModuleObj>();
    rates->name = "rate_functions";
    for (auto& n : api.rate_functions) {
        const std::string name = n;
        V f = native(name, [name](Args& x) {
            std::vector<double> v;
            for (auto& a : x.a) v.push_back(to_real(a));
            for (auto& [k, a] : x.k) { if (k == "t") v.insert(v.begin(), to_real(a)); else v.push_back(to_real(a)); }
            double r = 0;
            if (!rate_function_call(name, v, r)) throw Unsupported(name + "() with these arguments");
            return real(r);
        });
        m[n] = named(n, f);
        rates->attrs[n] = named("rate_functions." + n, f);
    }
    for (auto n : {"squish_rate_func", "not_quite_there"}) { m[n] = named(n); rates->attrs[n] = named(n); }  // they make a rate function
    rates->attrs["sigmoid"] = named("rate_functions.sigmoid");
    m["rate_functions"] = object(T::Module, rates);
    auto utils = std::make_shared<ModuleObj>(), paths = std::make_shared<ModuleObj>();  // manim.utils.paths: written as they are
    utils->name = "utils";
    paths->name = "paths";
    for (auto n : {"straight_path", "path_along_arc", "clockwise_path", "counterclockwise_path", "spiral_path", "path_along_circles"})
        paths->attrs[n] = named(std::string("utils.paths.") + n);
    utils->attrs["paths"] = m["paths"] = object(T::Module, paths);
    utils->attrs["rate_functions"] = m["rate_functions"];
    m["utils"] = object(T::Module, utils);
    for (auto& [n, hex] : api.colors) m[n] = color(hex.empty() ? "#FFFFFF" : hex, n);
    auto vec = [&](const char* n, double x, double y, double z) { m[n] = array_of(list({real(x), real(y), real(z)})); };
    vec("ORIGIN", 0, 0, 0); vec("UP", 0, 1, 0); vec("DOWN", 0, -1, 0); vec("LEFT", -1, 0, 0); vec("RIGHT", 1, 0, 0); vec("IN", 0, 0, -1); vec("OUT", 0, 0, 1);
    vec("UL", -1, 1, 0); vec("UR", 1, 1, 0); vec("DL", -1, -1, 0); vec("DR", 1, -1, 0); vec("X_AXIS", 1, 0, 0); vec("Y_AXIS", 0, 1, 0); vec("Z_AXIS", 0, 0, 1);
    for (auto& [n, x] : std::vector<std::pair<const char*, double>>{{"PI", 3.141592653589793}, {"TAU", 6.283185307179586}, {"DEGREES", 0.017453292519943295}, {"SMALL_BUFF", 0.1},
             {"MED_SMALL_BUFF", 0.25}, {"MED_LARGE_BUFF", 0.5}, {"DEFAULT_MOBJECT_TO_EDGE_BUFFER", 0.5}, {"DEFAULT_MOBJECT_TO_MOBJECT_BUFFER", 0.25}}) m[n] = real(x);
    for (auto& [n, x] : std::vector<std::pair<const char*, double>>{{"DEFAULT_DOT_RADIUS", 0.08}, {"DEFAULT_SMALL_DOT_RADIUS", 0.04}, {"DEFAULT_DASH_LENGTH", 0.05}, {"DEFAULT_ARROW_TIP_LENGTH", 0.35},
             {"DEFAULT_POINTWISE_FUNCTION_RUN_TIME", 3.0}, {"DEFAULT_WAIT_TIME", 1.0}, {"SCALE_FACTOR_PER_FONT_POINT", 1.0 / 960}}) m[n] = real(x);
    m["RESAMPLING_ALGORITHMS"] = dict();
    for (auto& [n, k] : std::vector<std::pair<const char*, int>>{{"nearest", 0}, {"none", 0}, {"lanczos", 1}, {"antialias", 1}, {"bilinear", 2}, {"linear", 2}, {"bicubic", 3},
             {"cubic", 3}, {"box", 4}, {"hamming", 5}}) m["RESAMPLING_ALGORITHMS"].as<DictObj>().set(str(n), integer(k));
    for (auto& [n, x] : std::vector<std::pair<const char*, int>>{{"DEFAULT_STROKE_WIDTH", 4}, {"DEFAULT_FONT_SIZE", 48}, {"LARGE_BUFF", 1}, {"DEFAULT_POINT_DENSITY_1D", 10}, {"DEFAULT_POINT_DENSITY_2D", 25},
             {"START_X", 30}, {"START_Y", 20}, {"SHIFT_VALUE", 65505}, {"CTRL_VALUE", 65507}}) m[n] = integer(x);
    m["DEFAULT_QUALITY"] = str("high_quality");
    m["QUALITIES"] = dict();
    struct Quality { const char *name, *flag; int height, width, rate; };
    for (auto& q : {Quality{"fourk_quality", "k", 2160, 3840, 60}, Quality{"production_quality", "p", 1440, 2560, 60}, Quality{"high_quality", "h", 1080, 1920, 60}, Quality{"medium_quality", "m", 720, 1280, 30},
                    Quality{"low_quality", "l", 480, 854, 15}, Quality{"example_quality", nullptr, 480, 854, 30}}) {
        V d = dict();
        d.as<DictObj>().set(str("flag"), q.flag ? str(q.flag) : none());
        d.as<DictObj>().set(str("pixel_height"), integer(q.height));
        d.as<DictObj>().set(str("pixel_width"), integer(q.width));
        d.as<DictObj>().set(str("frame_rate"), integer(q.rate));
        m["QUALITIES"].as<DictObj>().set(str(q.name), d);
    }
    for (auto n : {"NORMAL", "ITALIC", "OBLIQUE", "BOLD", "THIN", "ULTRALIGHT", "LIGHT", "SEMILIGHT", "BOOK", "MEDIUM", "SEMIBOLD", "ULTRABOLD", "HEAVY", "ULTRAHEAVY"}) m[n] = named(n);
    for (const char* n : {"LineJointType", "CapStyleType"}) {
        auto o = std::make_shared<ModuleObj>();
        o->name = n;
        for (auto& x : *enum_names(n)) o->attrs[x] = named(std::string(n) + "." + x);
        m[n] = object(T::Module, o);
    }
    m["TexTemplate"] = native("TexTemplate", [this](Args& x) {
        V t = tex_template(TexTemplate());
        static const std::vector<std::string> order{"tex_compiler", "description", "output_format", "documentclass", "preamble", "placeholder_text", "post_doc_commands"};
        for (size_t k = 0; k < order.size(); ++k)
            if (const V* v = x.get(k, order[k].c_str())) t.as<ModuleObj>().attrs[order[k]] = v->t == T::List ? item(*v, integer(0)) : *v;
        return t;
    });
    for (const char* n : {"TexTemplateLibrary", "TexFontTemplates"}) { auto o = std::make_shared<ModuleObj>(); o->name = n; m[n] = object(T::Module, o); }
    auto cfg = std::make_shared<ModuleObj>();
    cfg->name = "config";
    m["config"] = object(T::Module, cfg);
    config = {{"frame_height", real(8.0)}, {"frame_width", real(128.0 / 9)}, {"pixel_width", integer(1920)}, {"pixel_height", integer(1080)}, {"frame_rate", integer(60)},
              {"background_color", color("#000000", "BLACK")}, {"media_dir", str("media")},
              {"quality", str("high_quality")}, {"preview", boolean(false)}, {"disable_caching", boolean(false)}};
    config["seed"] = none();
    config["tex_template"] = tex_template(TexTemplate());
    m["np"] = numpy_module();
    m["np"].as<ModuleObj>().attrs["random"] = numpy_random_module(np_random);
    auto def = [&](const char* n, std::function<V(Args&)> f) { m[n] = native(n, std::move(f)); };
    def("override_animation", [](Args& x) {  // the decorator: marks the method, Animation.__new__ (instance) looks for it
        V cls = need(x, 0);
        return native("override_animation", [cls](Args& y) { V f = need(y, 0); if (f.t == T::Func) f.as<FuncObj>().attrs["_override_animation"] = cls; return f; });
    });
    def("override_animate", [](Args& x) {  // the decorator: the method that makes the animation of x.animate.method()
        V of = need(x, 0);
        return native("override_animate", [of](Args& y) { V f = need(y, 0); if (of.t == T::Func) of.as<FuncObj>().attrs["_override_animate"] = f; return f; });
    });
    for (std::string n : {"LinearBase", "LogBase"}) def(n.c_str(), [this, n](Args& x) { return named(n + "(" + args_text(x) + ")"); });  // said again as they are
    def("tempconfig", [this](Args& x) {  // with tempconfig({...}): the settings from before come back
        const V want = need(x, 0), settings = manim["config"];
        if (want.t != T::Dict) throw Unsupported("tempconfig of this");
        auto i = std::make_shared<IterObj>();
        auto before = std::make_shared<std::optional<std::map<std::string, V>>>();
        i->more = [this, want, settings, before](V& out) {
            const bool first = !*before;
            if (first) { *before = config; for (auto& [k, v] : want.as<DictObj>().items) set_attribute(settings, text(k), v); }
            else for (auto& [k, v] : want.as<DictObj>().items) if (auto was = (*before)->find(text(k)); was != (*before)->end()) set_attribute(settings, text(k), was->second);
            out = none();
            return first;
        };
        return object(T::Iter, i);
    });
    for (auto& [n, hidden] : utils_names()) {
        const std::string name = n;
        static const std::set<std::string> written{"straight_path", "clockwise_path", "counterclockwise_path", "path_along_arc", "spiral_path", "path_along_circles"};
        V f = native(name, [this, name](Args& x) { return invoke(utils_function(name), x); });
        if (hidden || name == "spiral_path" || name == "path_along_circles") utils_only[name] = written.count(name) ? named(name, f) : f;
        else if (auto it = m.find(name); it != m.end() && it->second.t == T::Named) it->second.as<NamedObj>().fn = rates->attrs[name].as<NamedObj>().fn = f;  // squish_rate_func
        else m[name] = written.count(name) ? named(name, f) : f;
    }
    for (const char* n : {"always_shift", "always_rotate", "turn_animation_into_updater", "cycle_animation"})
        def(n, [this, name = std::string(n)](Args& x) { return updater_helper(name, x); });
    for (const char* n : {"index_labels", "get_det_text"})
        def(n, [this, n](Args& x) {
            const std::string call = std::string(n) + "(" + args_text(x) + ")";
            V m = new_mob(call, inside > 0);
            if (inside == 0) { m.as<MobObj>().text = new_name(n); emit(m.as<MobObj>().text + " = " + call); }
            return m;
        });
    def("print_family", [](Args&) { return none(); });
    auto logger = std::make_shared<ModuleObj>();
    logger->name = "logger";
    for (const char* n : {"debug", "info", "warning", "error", "critical", "exception", "log", "setLevel"}) logger->attrs[n] = native(n, [](Args&) { return none(); });
    m["logger"] = object(T::Module, logger);
    // random_color(): random.choice of Manim's colours, in the order of manim_colors.py
    static const char* const kColors =
        "WHITE GRAY_A GREY_A GRAY_B GREY_B GRAY_C GREY_C GRAY_D GREY_D GRAY_E GREY_E BLACK LIGHTER_GRAY LIGHTER_GREY LIGHT_GRAY LIGHT_GREY GRAY GREY DARK_GRAY "
        "DARK_GREY DARKER_GRAY DARKER_GREY PURE_RED PURE_GREEN PURE_BLUE PURE_CYAN PURE_MAGENTA PURE_YELLOW BLUE_A BLUE_B BLUE_C BLUE_D BLUE_E BLUE DARK_BLUE "
        "TEAL_A TEAL_B TEAL_C TEAL_D TEAL_E TEAL GREEN_A GREEN_B GREEN_C GREEN_D GREEN_E GREEN YELLOW_A YELLOW_B YELLOW_C YELLOW_D YELLOW_E YELLOW GOLD_A GOLD_B "
        "GOLD_C GOLD_D GOLD_E GOLD RED_A RED_B RED_C RED_D RED_E RED MAROON_A MAROON_B MAROON_C MAROON_D MAROON_E MAROON PURPLE_A PURPLE_B PURPLE_C PURPLE_D "
        "PURPLE_E PURPLE PINK LIGHT_PINK ORANGE LIGHT_BROWN DARK_BROWN GRAY_BROWN GREY_BROWN LOGO_WHITE LOGO_GREEN LOGO_BLUE LOGO_RED LOGO_BLACK";
    auto palette = [this] { std::vector<V> v; std::istringstream in(kColors); for (std::string n; in >> n;) v.push_back(color_value(n)); return v; };
    def("random_color", [this, palette](Args&) { auto v = palette(); return v[random_below(*random, v.size())]; });
    def("random_bright_color", [this, palette](Args&) { auto v = palette(); return color_value("(" + text_of(v[random_below(*random, v.size())]) + " + WHITE) * 0.5"); });
    def("RandomColorGenerator", [this, palette](Args& x) {
        const V *seed = x.get(0, "seed"), *given = x.get(1, "sample_colors");
        auto r = seed && seed->t != T::None ? python_random(*seed) : random;
        auto colors = given && given->t != T::None ? items_of(*given) : palette();
        auto o = std::make_shared<ModuleObj>();
        o->name = "RandomColorGenerator";
        o->attrs["next"] = native("next", [r, colors](Args&) { return colors.at(random_below(*r, colors.size())); });
        o->attrs["colors"] = list(colors);
        return object(T::Module, o);
    });
    for (const char* n : {"ManimColor", "RGBA", "HSV", "rgb_to_color", "rgba_to_color", "rgb_to_hex", "hex_to_rgb", "color_to_rgb", "color_to_rgba", "color_to_int_rgb",
                          "color_to_int_rgba", "invert_color", "interpolate_color", "average_color", "color_gradient", "get_shaded_rgb"})
        def(n, [this, n](Args& x) { return color_call(n, x); });
    for (const char* n : {"XKCD", "X11", "SVGNAMES", "DVIPSNAMES", "BS381", "AS2700"}) { auto mod = std::make_shared<ModuleObj>(); mod->name = n; m[n] = object(T::Module, mod); }
    def("always_redraw", [this](Args& x) { if (x.a.size() != 1 || !x.k.empty()) raise("TypeError", "always_redraw() takes 1 positional argument"); return always_redraw(x.a[0]); });
    // matrix.py:60-72: the array environment of a matrix as TeX, and the MathTex made of it
    auto matrix_tex = [](const V& m) {
        std::vector<std::string> rows;
        size_t cols = 0;
        for (auto& row : items_of(m)) {
            std::vector<std::string> cells;
            if (row.t == T::List || row.t == T::Tuple || row.t == T::Arr) for (auto& c : items_of(row)) cells.push_back(str_of(c));
            else cells.push_back(str_of(row));  // one dimension: a column
            cols = cells.size();
            rows.push_back(joined(cells, " & "));
        }
        return "\\left[ \\begin{array}{" + std::string(cols, 'c') + "}" + joined(rows, " \\\\ ") + "\\end{array} \\right]";
    };
    def("matrix_to_tex_string", [matrix_tex](Args& x) { return str(matrix_tex(need(x, 0))); });
    def("matrix_to_mobject", [this, matrix_tex](Args& x) { Args y{{str(matrix_tex(need(x, 0)))}, {}}; return instance(object(T::Class, mob_classes["MathTex"]), y); });
}
}  // namespace

}  // namespace mc::py

namespace mc {
bool updaters_read_rewritten_names(const std::string& script) {
    if (script.find("always_redraw(") == std::string::npos && script.find("add_updater(") == std::string::npos && script.find("element_to_mobject") == std::string::npos) return false;
    using namespace py;
    Runner* before = R;
    struct Back { Runner* r; ~Back() { R = r; } } back{before};
    try {
        Runner r(script, "");
        R = &r;
        const auto tree = parse(script);
        r.look_for_writes(tree);
        bool found = false;
        std::function<void(const NodeP&, const NodeP&)> look = [&](const NodeP& n, const NodeP& def) {
            if (!n || found) return;
            if (n->k == K::Call && !n->b.empty() && (n->a[0]->s == "always_redraw" || n->a[0]->s == "add_updater")) {
                NodeP f = n->b[0];
                if (f->k == K::Name && def) for (auto& s : def->b) if (s->k == K::Def && s->id == f->id) { f = s; break; }
                if (f->k == K::Lambda || f->k == K::Def) {
                    std::set<int> local;
                    std::function<void(const NodeP&, bool)> names = [&](const NodeP& x, bool read) {
                        if (!x || found) return;
                        if (!read) {
                            for (auto& p : x->params) local.insert(p.id);
                            if (x->k == K::Assign) for (auto& t : x->a) if (t->k == K::Name) local.insert(t->id);
                            if (x->k == K::For || x->k == K::CompFor) { if (x->a[0]->k == K::Name) local.insert(x->a[0]->id); else for (auto& t : x->a[0]->a) if (t->k == K::Name) local.insert(t->id); }
                        } else {
                            r.at_line = n->line;
                            if (x->k == K::Name && !local.count(x->id)) if (auto w = r.written.find({def.get(), x->id}); w != r.written.end()) found |= r.written_later(w->second);
                            if (x->k == K::Attr && x->a[0]->k == K::Name && x->a[0]->s == "self")
                                if (auto w = r.written_attrs.find(x->s); w != r.written_attrs.end()) found |= w->second.size() > 1 && r.written_later(w->second);
                        }
                        for (auto* v : {&x->a, &x->b, &x->c, &x->d}) for (auto& c : *v) names(c, read);
                    };
                    names(f, false);
                    names(f, true);
                }
            }
            if (n->k == K::Keyword && n->s == "element_to_mobject") found |= !Runner::plain_element(n->a[0]);
            const NodeP in = n->k == K::Def ? n : def;
            for (auto* v : {&n->a, &n->b, &n->c, &n->d}) for (auto& c : *v) look(c, in);
        };
        for (auto& s : tree) look(s, nullptr);
        return found;
    } catch (...) { return false; }
}
std::string part_behind_name(const std::vector<std::string>& lines, std::string ref) {
    for (int depth = 0; depth < 20; ++depth) {
        size_t n = 0;
        while (n < ref.size() && (std::isalnum((unsigned char)ref[n]) || ref[n] == '_')) ++n;
        const std::string head = ref.substr(0, n) + " = ";
        std::string value;
        for (auto it = lines.rbegin(); it != lines.rend() && value.empty(); ++it) {
            size_t at = it->find_first_not_of(" \t");
            if (at != std::string::npos && it->compare(at, head.size(), head) == 0) value = it->substr(at + head.size());
        }
        while (!value.empty() && std::isspace((unsigned char)value.back())) value.pop_back();
        size_t dot = value.find('.'), call = value.find('(');
        if (value.empty() || !(std::islower((unsigned char)value[0]) || value[0] == '_') || value.find_first_of("[.") == std::string::npos ||
            (call != std::string::npos && (dot == std::string::npos || dot > call)))
            break;
        ref = value + ref.substr(n);
    }
    return ref;
}

bool run_script(const std::string& script, const std::string& path, const std::string& scene, FlatScript& out, std::string& why, const std::function<void(int)>& line) {
    py::Runner* before = py::R;
    struct Back { py::Runner* r; ~Back() { py::R = r; } } back{before};
    try {
        for (bool one_by_one : {false, true}) {
            py::Runner r(script, path);
            py::R = &r;
            r.tell = line;
            r.one_by_one = one_by_one;
            try {
                bool done = r.go(scene, out, why);
                if (done || !r.again) return done;  // (again: once more, its tables one by one)
            } catch (py::PyError& e) {
                why = "line " + std::to_string(r.furthest) + ": " + e.type + ": " + e.text;
                return false;
            } catch (py::Unsupported& e) {
                why = e.what();
                why = (why.rfind("line ", 0) == 0 ? "" : "line " + std::to_string(r.furthest) + ": ") + why + ": not known here";
                return false;
            }
        }
    } catch (std::exception& e) { why = e.what(); }
    return false;
}

bool uses_manim_utils(const std::string& script) {
    for (auto& [n, hidden] : py::utils_names())
        for (size_t p = script.find(n + "("); p != std::string::npos; p = script.find(n + "(", p + 1))
            if (n[0] != '_' && (p == 0 || !(std::isalnum((unsigned char)script[p - 1]) || script[p - 1] == '_'))) return true;
    return false;
}

bool py_matrix(const std::string& expr, std::vector<std::vector<double>>& rows) {
    if (expr.find("random") != std::string::npos) return false;
    static std::mutex mu;  // (the same text at every frame; its value never changes)
    static std::map<std::string, std::vector<std::vector<double>>> known;
    {
        std::lock_guard<std::mutex> l(mu);
        auto it = known.find(expr);
        if (it != known.end()) { rows = it->second; return !rows.empty(); }
    }
    py::Runner* before = py::R;
    struct Back { py::Runner* r; ~Back() { py::R = r; } } back{before};
    std::vector<std::vector<double>> found;
    try {
        char here = 0;
        py::Runner r("from manim import *\nimport math\nvalue__ = (" + expr + ")\n", "");
        py::R = &r;
        r.stack_start = &here;
        r.inside = 1;  // (nothing may ask the engine)
        r.run(py::parse(r.source), r.globals);
        auto a = py::array_of(*r.globals->own(py::name_id("value__")), 'f');
        for (auto& row : py::array_rows(a)) {
            found.emplace_back();
            for (auto& x : py::items_of(row)) found.back().push_back(py::to_real(x));
        }
    } catch (py::PyError&) { found.clear(); } catch (std::exception&) { found.clear(); }
    std::lock_guard<std::mutex> l(mu);
    if (known.size() > 1000) known.clear();
    known[expr] = rows = found;
    return !rows.empty();
}

// A lambda the evaluator of core/expr.cpp cannot read: one runner per thread, which keeps the functions it has made.
static bool run_lambda(const std::string& source, const std::vector<ExprValue>* args, ExprValue* out) {
    using namespace py;
    struct Known { std::unique_ptr<Runner> r; std::unordered_map<std::string, V> f; ~Known() { f.clear(); } };
    static thread_local Known known;
    Runner* before = R;
    struct Back { Runner* r; ~Back() { R = r; } } back{before};
    char here = 0;
    auto fails = [](const std::string& why) -> std::runtime_error { return std::runtime_error("the function cannot be worked out: " + why); };
    try {
        if (!known.r) {
            known.r = std::make_unique<Runner>("from manim import *\nimport math\nimport numpy as np\nimport numpy\n", "");
            R = known.r.get();
            R->stack_start = &here;
            R->run(parse(R->source), R->globals);
        }
        R = known.r.get();
        R->stack_start = &here;
        R->steps = 0;
        auto it = known.f.find(source);
        if (it == known.f.end()) {
            V f;
            f.t = T::Unset;
            try {
                auto tree = parse("(" + source + ")");
                if (tree.size() == 1 && tree[0]->k == K::Expr && tree[0]->a[0]->k == K::Lambda) {
                    std::set<std::string> own;
                    Runner::bound_names(tree[0], own);
                    bool all = true;  // the names are its own or Manim's (not an object of the scene)
                    std::function<void(const NodeP&)> look = [&](const NodeP& n) {
                        if (!n) return;
                        if (n->k == K::Name && !own.count(n->s) && !R->look(R->globals, n->id)) all = false;
                        for (auto* l : {&n->a, &n->b, &n->c, &n->d}) for (auto& x : *l) look(x);
                        for (auto& p : n->params) look(p.fallback);
                    };
                    look(tree[0]);
                    if (all) f = R->eval(tree[0]->a[0], R->globals);
                }
            } catch (PyError&) {} catch (Unsupported&) {}
            if (known.f.size() > 2000) known.f.clear();
            it = known.f.emplace(source, f).first;
        }
        if (it->second.t == T::Unset) { if (args) throw std::runtime_error("cannot evaluate `" + source + "`"); return false; }
        if (!args) return true;
        const V f = it->second;
        Args x;
        for (auto& a : *args) {
            if (a.is_complex) throw std::runtime_error("complex numbers in `" + source + "`");
            if (a.is_vec) { V p = array_new({3}); auto& d = *p.as<ArrObj>().d; d[0] = a.v.x; d[1] = a.v.y; d[2] = a.v.z; x.a.push_back(p); }
            else x.a.push_back(real(a.v.x, true));
        }
        struct Clear { ~Clear() { for (auto& e : R->exec_envs) e->vars.clear(); R->exec_envs.clear(); } } clear;  // (a function and its place hold each other)
        V v = call(f, std::move(x));
        *out = ExprValue();
        if (v.number()) { out->v.x = to_real(v); return true; }
        if (v.t != T::Arr && v.t != T::List && v.t != T::Tuple) throw std::runtime_error("`" + source + "` gives a " + type_name(v));
        if (v.t == T::Arr && v.as<ArrObj>().size() == 1) { out->v.x = array_at(v.as<ArrObj>(), 0); return true; }
        auto items = items_of(v);
        if (items.size() < 2 || items.size() > 3) throw std::runtime_error("`" + source + "` gives a list of " + std::to_string(items.size()));
        out->is_vec = true;
        out->v = Vec3{to_real(items[0]), to_real(items[1]), items.size() > 2 ? to_real(items[2]) : 0};
        return true;
    } catch (PyError& e) { throw fails(e.type + ": " + e.text);
    } catch (Unsupported& e) { throw fails(e.what()); }
}
static const bool lambda_runner_set = (set_lambda_runner(run_lambda), true);
}  // namespace mc
