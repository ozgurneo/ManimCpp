#pragma once
// Class registry: every Mobject / Animation the GUI can create, with a parameter
// schema. Native classes are implemented in C++; all other Manim classes are
// generated from data/manim_api.json and rendered through Python Manim.
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "core/animation.h"
#include "core/mobject.h"

namespace mc {

using json = nlohmann::json;

enum class PK {
    Float, Int, Bool, String, Color, Vec3, FloatList, PointList, RateFunc, Mobject, MobjectList, StringList, Enum, Python
};
const char* pk_name(PK k);
PK pk_from_api_kind(const std::string& kind);

struct ParamDef {
    std::string name;
    PK kind = PK::Float;
    json suggested;           // Manim's default, used when the user switches an override on
    json def;                 // default value (null = "use Manim's default", not exported)
    std::string help;
    double vmin = 0, vmax = 0;  // slider range hint (0,0 = free drag)
    bool angle = false;       // edit in degrees, stored/exported in radians
    bool positional = false;  // exported as a positional argument
    bool variadic = false;    // *args (list exported as several positional args)
    bool required = false;
    bool raw = false;         // list items are Python expressions, exported verbatim
    bool post = false;        // applied as a method call after construction (move_to, rotate...)
    bool or_object = false;   // a String parameter that also takes an object: stored as "@id" (Label(label=Text(...)))
    bool or_none = false;     // a Float parameter whose explicit None is stored as 0 (SVGMobject height=None: no scaling; null stays Manim's default); a Color's as "none" (Indicate)
    bool or_strings = false;  // a String parameter that also takes a list of strings (BraceLabel's text): stored as an array
    bool or_list = false;     // a Float parameter that also takes a list of numbers (buff=(x, y), radius=[0.1, 0.2]): stored as an array
    bool or_complex = false;  // a Float parameter that also takes a complex number (-2+1j): stored as [re, im]
    bool or_point = false;    // a Mobject parameter that also takes a point: [x, y, z] instead of an object id
    bool keep_int = false;    // a Float parameter whose int form is kept (3 is stored as 3, not 3.0): PolarPlane's radius_max goes into a NumPy array, and str() of its step differs
    std::vector<std::string> options;  // for Enum
};

class ParamReader {
public:
    ParamReader(const std::vector<ParamDef>& defs, const json& values) : defs_(defs), v_(values) {}
    bool is_set(const std::string& n) const;  // value present and non-null
    const json& raw(const std::string& n) const;
    double f(const std::string& n, double fallback = 0) const;
    std::pair<double, double> pair(const std::string& n, double fallback = 0) const;  // an or_list parameter: (x, y), a number gives (n, n)
    int i(const std::string& n, int fallback = 0) const;
    bool b(const std::string& n, bool fallback = false) const;
    std::string s(const std::string& n, const std::string& fallback = "") const;
    Color color(const std::string& n, const Color& fallback = {1, 1, 1, 1}) const;  // a colour list gives its first colour
    std::vector<Color> colors(const std::string& n) const;                          // one colour, or a list of colours (a gradient)
    Vec3 vec(const std::string& n, const Vec3& fallback = ORIGIN) const;
    std::vector<double> floats(const std::string& n) const;
    std::vector<Vec3> points(const std::string& n) const;
    std::vector<std::string> strings(const std::string& n) const;
    const json& values() const { return v_; }
    const std::vector<ParamDef>& defs() const { return defs_; }

private:
    const std::vector<ParamDef>& defs_;
    const json& v_;
    mutable std::map<std::string, json> live_;  // values that were expressions ({"py": "ax.c2p(1, 2)"}), evaluated
    static json null_;
};

// Where the updaters whose calls were worked out one by one (baked_calls) are in one evaluation: the time, and how many calls were done
struct FrameClock { double now = 0; std::map<std::string, size_t> done; };
struct BuildCtx {
    std::shared_ptr<FrameClock> clock = std::make_shared<FrameClock>();
    std::function<MobPtr(const std::string& id)> lookup;
    Scene* scene = nullptr;
    double fps = 30;
    std::vector<std::string>* warnings = nullptr;  // what a builder has to tell the user (shown with the evaluation warnings)
    bool self_parts = false;  // `lookup` knows the argument of the lambda as well (m[0], m.tracker): with_self
};

// The truth of an expression that reads the scene ("dot.get_x() > 2"); false when it cannot be read.
bool live_truth(const std::string& expr, BuildCtx& ctx, bool& yes);
// self.add_updater(lambda dt: dot.shift(dt * RIGHT)): the function, which finds its mobjects with ctx.lookup
std::function<void(double dt)> scene_updater(const std::string& lambda, const BuildCtx& ctx);

// A parameter value that is read from the scene when the object is built: {"py": "ax.c2p(1, 2)"}, {"py": "dot.get_center() + UP"}.
// (A list may hold such items.) ParamReader evaluates them with the context of the innermost LiveScope.
bool is_live_value(const json& v);
// c.get_center(), line.get_start(), sq.width: a value the engine reads from an object (not a method that changes it)
bool is_live_member(const std::string& member);
struct LiveScope {
    explicit LiveScope(BuildCtx* ctx);
    ~LiveScope();
    LiveScope(const LiveScope&) = delete;
private:
    BuildCtx* prev_;
};
// "t[0]", "g[1][2]", "g[1:3]" (a new group of those members), "ax.x_axis", "sq.target": a part of the object that
// `lookup` finds for the leading name. nullptr when there is no such object or part.
MobPtr object_part(const std::function<MobPtr(const std::string&)>& lookup, const std::string& ref);

struct MobjectDef {
    std::string name, category, doc;
    bool native = false;
    bool style_family = true;  // false for containers: Manim styles only the group node
    std::vector<ParamDef> params;
    std::function<MobPtr(const ParamReader&, BuildCtx&)> build;
    // A mobject that a method of another object returns: `graph = ax.plot(lambda x: x**2)`, `d2 = dot.copy()`.
    // The object it is called on is the parameter "mobject".
    std::string mobject_method;
    const ParamDef* param(const std::string& n) const;
};

struct AnimationDef {
    std::string name, category, doc;
    bool native = false;
    std::vector<ParamDef> params;
    std::function<AnimPtr(const ParamReader&, BuildCtx&)> build;
    // ".animate" style animations are exported as `mob.animate.<method>(args...)`
    std::string animate_method;
    // An animation that a method of the mobject returns: `banner.expand(direction="left")`
    std::string mobject_method;
    const ParamDef* param(const std::string& n) const;
};

// A mobject method the editor knows: usable as a call on an object after it is built
// (`circle = Circle().to_corner(UL)`) and as an animation (`circle.animate.to_corner(UL)`).
struct MethodDef {
    std::string name, doc;
    std::vector<ParamDef> params;
    std::function<void(VMobject&, const ParamReader&, BuildCtx&)> apply;
    const ParamDef* param(const std::string& n) const;
};

// Applies "shift(UP).set_color(RED)" to a mobject. Values of the scene may be used in the arguments:
// dot.get_center(), tracker.get_value(), sq.width ... (`self_name`: what the mobject itself is called in the text).
void apply_method_chain(VMobject& m, const std::string& chain, BuildCtx& ctx, const std::string& self_name = "", const VMobject* self = nullptr);
void apply_statements(VMobject& m, const std::string& body, BuildCtx& ctx, const std::string& self_name);
// The point an expression gives ("d.get_center() + UP", "np.array([tr.get_value(), 1, 0])"), values read through ctx.lookup.
bool eval_point_expression(const std::string& expr, BuildCtx& ctx, Vec3& out);
// A condition ("sq.get_x() > 2 and tr.get_value() < 1") as a number, 0 when it does not hold. False: it cannot be evaluated.
bool eval_condition(const std::string& expr, BuildCtx& ctx, double& out);
// What an updater does, worked out by Python beforehand (tools/flatten_manim.py) for every value its ValueTracker takes:
// `lambda mob: (baked('ID', tracker.get_value()))` applies the row whose key is nearest to the value. A row is statements
// on `mob` and on other objects, as apply_statements reads them. The tables are constants: one id always names the same
// content (the id is a hash of it), so they are kept for the whole run and shared by every copy of a project.
struct BakedTable { std::vector<double> keys; std::vector<std::string> rows; };  // keys ascending
void add_baked_table(const std::string& id, BakedTable table);
std::shared_ptr<const BakedTable> baked_table(const std::string& id);
std::vector<std::pair<std::string, std::set<std::string>>> default_bases(const std::string& cls);
// The numbers of an expression as the scene is now: one, or the three of a point
bool live_numbers(const std::string& expr, BuildCtx& ctx, std::vector<double>& out);
// A function of one number that cannot be written as an expression (loops, attributes of objects): baked_value('ID', x) in a lambda.
// Rows are "1.5" or "[1, 2, 0]"; between two keys the values are interpolated. While a script is run the tables grow: what the
// engine asks for that is not in them yet is noted in `missed`, and the evaluation is done again with it (Runner::engine).
struct LiveTables {
    std::map<std::string, BakedTable> tables;
    std::map<std::string, std::set<double>> missed;
    bool points = false;  // one was called with a point
    // baked_calls('ID'): what an updater did at each of its calls, in order (keys: the time of the call). It is worked out in one
    // evaluation that goes from frame to frame: at a call that is not in the table yet `record` runs the function of the script,
    // which reads the objects as they are then and changes them.
    std::map<std::string, BakedTable> calls;
    std::function<void(const std::string& id, VMobject& m, BuildCtx& ctx, double dt)> record;
};
extern thread_local LiveTables* t_live_tables;
// Builds a project object (constructor and method calls) outside a project.
MobPtr build_object(const struct ObjectEntry& entry, BuildCtx& ctx);

class Registry {
public:
    static Registry& get();
    void rebuild();  // call after (re)loading manim_api.json

    const MobjectDef* mobject(const std::string& name) const;
    const AnimationDef* animation(const std::string& name) const;
    const std::vector<MobjectDef>& mobjects() const { return mobjects_; }
    const std::vector<AnimationDef>& animations() const { return animations_; }
    const MethodDef* method(const std::string& name) const;
    const std::vector<MethodDef>& methods() const { return methods_; }
    std::vector<std::string> mobject_categories() const;
    std::vector<std::string> animation_categories() const;
    json default_params(const std::vector<ParamDef>& defs) const;

private:
    Registry() { rebuild(); }
    std::vector<MobjectDef> mobjects_;
    std::vector<AnimationDef> animations_;
    std::vector<MethodDef> methods_;
};

// Parameters every mobject gets (style + placement)
const std::vector<std::string>& common_mobject_param_names();
const std::vector<std::string>& common_animation_param_names();

}  // namespace mc
