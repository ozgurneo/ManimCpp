#include "expr.h"

#include "rate_functions.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <complex>
#include <map>
#include <stdexcept>

namespace mc {

static thread_local ExprExternal t_external = nullptr;
void set_expr_external(ExprExternal f) { t_external = f; }

struct Lambda::Node {
    enum Kind { Num, Var, Vec, Unary, Binary, Call, Index, Cond } kind = Num;
    ExprValue value;                 // Num
    int var = 0;                     // Var
    std::string op;                  // Unary / Binary / Call
    std::vector<std::shared_ptr<const Node>> kids;
};

namespace {
using NodePtr = std::shared_ptr<const Lambda::Node>;
using Node = Lambda::Node;

ExprValue num(double d) { ExprValue e; e.v = {d, 0, 0}; return e; }
ExprValue vec(const Vec3& v) { ExprValue e; e.v = v; e.is_vec = true; return e; }
using cd = std::complex<double>;
ExprValue cplx(const cd& c) { ExprValue e; e.v = {c.real(), c.imag(), 0}; e.is_complex = true; return e; }
cd as_c(const ExprValue& e) { return e.is_complex ? cd(e.v.x, e.v.y) : cd(e.v.x, 0); }

bool cfn1(const std::string& f, const cd& z, ExprValue& out) {
    if (f == "exp") out = cplx(std::exp(z));
    else if (f == "sin") out = cplx(std::sin(z));
    else if (f == "cos") out = cplx(std::cos(z));
    else if (f == "tan") out = cplx(std::tan(z));
    else if (f == "sinh") out = cplx(std::sinh(z));
    else if (f == "cosh") out = cplx(std::cosh(z));
    else if (f == "tanh") out = cplx(std::tanh(z));
    else if (f == "log" || f == "ln") out = cplx(std::log(z));
    else if (f == "sqrt") out = cplx(std::sqrt(z));
    else if (f == "conj" || f == "conjugate") out = cplx(std::conj(z));
    else if (f == "abs" || f == "absolute") out = num(std::abs(z));
    else if (f == "angle" || f == "phase") out = num(std::arg(z));
    else if (f == "real") out = num(z.real());
    else if (f == "imag") out = num(z.imag());
    else if (f == "complex") out = cplx(z);
    else return false;
    return true;
}

double fn1(const std::string& f, double x, bool& ok) {
    ok = true;
    if (f == "sin") return std::sin(x);
    if (f == "cos") return std::cos(x);
    if (f == "tan") return std::tan(x);
    if (f == "arcsin" || f == "asin") return std::asin(x);
    if (f == "arccos" || f == "acos") return std::acos(x);
    if (f == "arctan" || f == "atan") return std::atan(x);
    if (f == "sinh") return std::sinh(x);
    if (f == "cosh") return std::cosh(x);
    if (f == "tanh") return std::tanh(x);
    if (f == "exp") return std::exp(x);
    if (f == "sigmoid") return 1.0 / (1.0 + std::exp(-x));
    if (f == "log" || f == "ln") return std::log(x);
    if (f == "log2") return std::log2(x);
    if (f == "log10") return std::log10(x);
    if (f == "sqrt") return std::sqrt(x);
    if (f == "cbrt") return std::cbrt(x);
    if (f == "abs" || f == "fabs" || f == "absolute") return std::abs(x);
    if (f == "floor") return std::floor(x);
    if (f == "ceil") return std::ceil(x);
    if (f == "round" || f == "rint") return std::nearbyint(x);
    if (f == "sign") return x > 0 ? 1 : x < 0 ? -1 : 0;
    if (f == "sinc") return x == 0 ? 1 : std::sin(PI * x) / (PI * x);
    if (f == "degrees") return x / DEGREES;
    if (f == "radians") return x * DEGREES;
    if (f == "float" || f == "int") return f == "int" ? std::trunc(x) : x;
    ok = false;
    return 0;
}

ExprValue eval(const Node& n, const std::vector<ExprValue>& a);

ExprValue binary(const std::string& op, const ExprValue& l, const ExprValue& r) {
    if ((l.is_complex || r.is_complex) && !l.is_vec && !r.is_vec) {
        cd a = as_c(l), b = as_c(r);
        if (op == "+") return cplx(a + b);
        if (op == "-") return cplx(a - b);
        if (op == "*") return cplx(a * b);
        if (op == "/") return cplx(a / b);
        if (op == "**") return cplx(std::pow(a, b));
        if (op == "==") return num(a == b);
        if (op == "!=") return num(a != b);
        throw std::runtime_error("operator " + op + " on complex numbers");
    }
    auto each = [&](double (*f)(double, double)) {
        if (!l.is_vec && !r.is_vec) return num(f(l.v.x, r.v.x));
        Vec3 x = l.is_vec ? l.v : Vec3{l.v.x, l.v.x, l.v.x}, y = r.is_vec ? r.v : Vec3{r.v.x, r.v.x, r.v.x};
        return vec({f(x.x, y.x), f(x.y, y.y), f(x.z, y.z)});
    };
    if (op == "+") return each([](double x, double y) { return x + y; });
    if (op == "-") return each([](double x, double y) { return x - y; });
    if (op == "*") return each([](double x, double y) { return x * y; });
    if (op == "/") return each([](double x, double y) { return x / y; });
    if (op == "//") return each([](double x, double y) { return std::floor(x / y); });
    if (op == "%") return each([](double x, double y) { return x - y * std::floor(x / y); });
    if (op == "**") return each([](double x, double y) { return std::pow(x, y); });
    if (op == "<") return num(l.v.x < r.v.x);
    if (op == ">") return num(l.v.x > r.v.x);
    if (op == "<=") return num(l.v.x <= r.v.x);
    if (op == ">=") return num(l.v.x >= r.v.x);
    if (op == "==") return num(l.v.x == r.v.x);
    if (op == "!=") return num(l.v.x != r.v.x);
    if (op == "and") return num(l.v.x != 0 && r.v.x != 0);
    if (op == "or") return num(l.v.x != 0 || r.v.x != 0);
    throw std::runtime_error("operator " + op);
}

ExprValue eval(const Node& n, const std::vector<ExprValue>& a) {
    switch (n.kind) {
        case Node::Num: return n.value;
        case Node::Var: return a[(size_t)n.var];
        case Node::Vec: {
            Vec3 v{0, 0, 0};
            if (n.kids.size() > 0) v.x = eval(*n.kids[0], a).v.x;
            if (n.kids.size() > 1) v.y = eval(*n.kids[1], a).v.x;
            if (n.kids.size() > 2) v.z = eval(*n.kids[2], a).v.x;
            return vec(v);
        }
        case Node::Unary: {
            ExprValue x = eval(*n.kids[0], a);
            if (n.op == "not") return num(x.v.x == 0);
            if (n.op == "-") { x.v = x.v * -1.0; }
            return x;
        }
        case Node::Binary: return binary(n.op, eval(*n.kids[0], a), eval(*n.kids[1], a));
        case Node::Cond: return eval(*n.kids[0], a).v.x != 0 ? eval(*n.kids[1], a) : eval(*n.kids[2], a);
        case Node::Index: {
            ExprValue x = eval(*n.kids[0], a);
            int i = (int)eval(*n.kids[1], a).v.x;
            if (i < 0) i += 3;
            return num(i == 0 ? x.v.x : i == 1 ? x.v.y : x.v.z);
        }
        case Node::Call: {
            std::vector<ExprValue> v;
            for (auto& k : n.kids) v.push_back(eval(*k, a));
            const std::string& f = n.op;
            if (f == "array" || f == "asarray") return v.at(0);
            if (v.size() == 2) {
                if (f == "pow" || f == "power") return binary("**", v[0], v[1]);
                if (f == "arctan2" || f == "atan2") return num(std::atan2(v[0].v.x, v[1].v.x));
                if (f == "min" || f == "minimum") return num(std::min(v[0].v.x, v[1].v.x));
                if (f == "max" || f == "maximum") return num(std::max(v[0].v.x, v[1].v.x));
                if (f == "hypot") return num(std::hypot(v[0].v.x, v[1].v.x));
                if (f == "dot") return num(v[0].v.dot(v[1].v));
                if (f == "cross") return vec(v[0].v.cross(v[1].v));
                if (f == "log") return num(std::log(v[0].v.x) / std::log(v[1].v.x));
            }
            if (v.size() == 3 && f == "clip") return num(std::min(std::max(v[0].v.x, v[1].v.x), v[2].v.x));
            if (v.size() == 2 && f == "complex") return cplx(cd(v[0].v.x, v[1].v.x));
            if (v.size() == 1 && (v[0].is_complex || f == "complex" || f == "real" || f == "imag" || f == "conj" || f == "angle")) {
                ExprValue out;
                if (cfn1(f, as_c(v[0]), out)) return out;
            }
            if (v.size() == 1) {
                if (f == "norm") return num(v[0].is_vec ? v[0].v.norm() : std::abs(v[0].v.x));
                if (f == "normalize") return vec(v[0].v.norm() > 0 ? v[0].v.normalized() : v[0].v);
                bool ok;
                if (!v[0].is_vec) { double r = fn1(f, v[0].v.x, ok); if (ok) return num(r); }
                else {
                    Vec3 r{fn1(f, v[0].v.x, ok), 0, 0};
                    if (ok) { r.y = fn1(f, v[0].v.y, ok); r.z = fn1(f, v[0].v.z, ok); return vec(r); }
                }
            }
            {   // utils.space_ops / utils.bezier / utils.rate_functions: plain functions in Manim, usable in a lambda
                auto V = [&](size_t i) { return v.at(i).v; };
                if (f == "rotate_vector" && (v.size() == 2 || v.size() == 3)) return vec(rotate_vec(V(0), V(1).x, v.size() == 3 ? V(2) : OUT));
                if (f == "angle_of_vector" && v.size() == 1) return num(std::atan2(V(0).y, V(0).x));
                if (f == "angle_between_vectors" && v.size() == 2) {
                    Vec3 a = V(0).norm() > 0 ? V(0).normalized() : V(0), b = V(1).norm() > 0 ? V(1).normalized() : V(1);
                    return num(2 * std::atan2((a - b).norm(), (a + b).norm()));
                }
                if ((f == "complex_to_R3" || f == "complex_to_r3") && v.size() == 1) return vec({V(0).x, V(0).y, 0});
                if ((f == "R3_to_complex" || f == "r3_to_complex") && v.size() == 1) return cplx(cd(V(0).x, V(0).y));
                if (f == "midpoint" && v.size() == 2) return vec((V(0) + V(1)) * 0.5);
                if (f == "interpolate" && v.size() == 3) {
                    double t = V(2).x;
                    if (v[0].is_vec || v[1].is_vec) return vec(V(0) * (1 - t) + V(1) * t);
                    return num((1 - t) * V(0).x + t * V(1).x);
                }
                if (f == "spherical_to_cartesian" && v.size() == 1) {
                    double r = V(0).x, th = V(0).y, ph = V(0).z;
                    return vec({r * std::cos(th) * std::sin(ph), r * std::sin(th) * std::sin(ph), r * std::cos(ph)});
                }
                if (f == "cartesian_to_spherical" && v.size() == 1) {
                    double r = V(0).norm();
                    if (r == 0) return vec({0, 0, 0});
                    return vec({r, std::atan2(V(0).y, V(0).x), std::acos(V(0).z / r)});
                }
                if ((f == "get_norm" || f == "length") && v.size() == 1) return num(V(0).norm());
                if (f == "cross" && v.size() == 2) return vec(V(0).cross(V(1)));
                bool numeric = !v.empty();
                std::vector<double> xs;
                for (auto& e : v) { numeric = numeric && !e.is_vec && !e.is_complex; xs.push_back(e.v.x); }
                double r;
                if (numeric && rate_function_call(f, xs, r)) return num(r);
            }
            ExprValue ext;
            if (t_external && t_external(f, v, ext)) return ext;
            throw std::runtime_error("function " + f + "() with " + std::to_string(v.size()) + " argument(s) is not supported");
        }
    }
    return num(0);
}

struct Parser {
    const std::string& s;
    const std::vector<std::string>& args;
    size_t i = 0;

    [[noreturn]] void fail(const std::string& why) const { throw std::runtime_error("cannot evaluate `" + s + "`: " + why); }
    void ws() { while (i < s.size() && std::isspace((unsigned char)s[i])) ++i; }
    bool eat(const char* t) {
        ws();
        size_t n = std::char_traits<char>::length(t);
        if (s.compare(i, n, t) != 0) return false;
        if (std::isalpha((unsigned char)t[0]) && i + n < s.size() && (std::isalnum((unsigned char)s[i + n]) || s[i + n] == '_')) return false;
        i += n;
        return true;
    }
    static NodePtr make(Node::Kind k, const std::string& op, std::vector<NodePtr> kids) {
        auto n = std::make_shared<Node>();
        n->kind = k; n->op = op; n->kids = std::move(kids);
        return n;
    }
    static NodePtr constant(const ExprValue& v) { auto n = std::make_shared<Node>(); n->value = v; return n; }

    NodePtr ternary() {
        NodePtr a = or_();
        if (eat("if")) {
            NodePtr c = or_();
            if (!eat("else")) fail("`if` without `else`");
            NodePtr b = ternary();
            return make(Node::Cond, "", {c, a, b});
        }
        return a;
    }
    NodePtr or_() { NodePtr l = and_(); while (eat("or")) l = make(Node::Binary, "or", {l, and_()}); return l; }
    NodePtr and_() { NodePtr l = not_(); while (eat("and")) l = make(Node::Binary, "and", {l, not_()}); return l; }
    NodePtr not_() { return eat("not") ? make(Node::Unary, "not", {not_()}) : compare(); }
    NodePtr compare() {
        NodePtr l = sum();
        for (const char* op : {"<=", ">=", "==", "!=", "<", ">"})
            if (eat(op)) return make(Node::Binary, op, {l, sum()});
        return l;
    }
    NodePtr sum() {
        NodePtr l = product();
        for (;;) {
            if (eat("+")) l = make(Node::Binary, "+", {l, product()});
            else if (eat("-")) l = make(Node::Binary, "-", {l, product()});
            else return l;
        }
    }
    NodePtr product() {
        NodePtr l = unary();
        for (;;) {
            ws();
            if (s.compare(i, 2, "**") == 0) return l;
            if (eat("//")) l = make(Node::Binary, "//", {l, unary()});
            else if (eat("*")) l = make(Node::Binary, "*", {l, unary()});
            else if (eat("/")) l = make(Node::Binary, "/", {l, unary()});
            else if (eat("%")) l = make(Node::Binary, "%", {l, unary()});
            else if (eat("@")) l = make(Node::Call, "dot", {l, unary()});
            else return l;
        }
    }
    NodePtr unary() {
        if (eat("-")) return make(Node::Unary, "-", {unary()});
        if (eat("+")) return unary();
        return power();
    }
    NodePtr power() {
        NodePtr base = postfix();
        if (eat("**")) return make(Node::Binary, "**", {base, unary()});  // right associative, binds tighter than unary minus
        return base;
    }
    NodePtr postfix() {
        NodePtr n = atom();
        for (;;) {
            if (eat("[")) {
                NodePtr idx = ternary();
                if (!eat("]")) fail("expected ]");
                n = make(Node::Index, "", {n, idx});
            } else if (eat(".real")) n = make(Node::Call, "real", {n});
            else if (eat(".imag")) n = make(Node::Call, "imag", {n});
            else if (eat(".conjugate()")) n = make(Node::Call, "conj", {n});
            else return n;
        }
    }
    std::vector<NodePtr> list(const char* close) {
        std::vector<NodePtr> items;
        if (eat(close)) return items;
        for (;;) {
            items.push_back(ternary());
            if (eat(",")) { if (eat(close)) return items; continue; }
            if (!eat(close)) fail(std::string("expected ") + close);
            return items;
        }
    }
    NodePtr atom() {
        ws();
        if (i >= s.size()) fail("unexpected end");
        char c = s[i];
        if (std::isdigit((unsigned char)c) || c == '.') {
            size_t used = 0;
            double d = std::stod(s.substr(i), &used);
            i += used;
            if (i < s.size() && (s[i] == 'j' || s[i] == 'J')) { ++i; return constant(cplx(cd(0, d))); }
            return constant(num(d));
        }
        if (c == '(') {
            ++i;
            auto items = list(")");
            if (items.size() == 1) return items[0];
            return make(Node::Vec, "", items);
        }
        if (c == '[') { ++i; return make(Node::Vec, "", list("]")); }
        if (!std::isalpha((unsigned char)c) && c != '_') fail(std::string("unexpected `") + c + "`");
        std::string name;
        while (i < s.size() && (std::isalnum((unsigned char)s[i]) || s[i] == '_' || s[i] == '.')) name += s[i++];
        // z.real / z.imag on an argument: leave the attribute to postfix()
        for (const char* attr : {".real", ".imag", ".conjugate"}) {
            size_t n = std::char_traits<char>::length(attr);
            if (name.size() > n && name.compare(name.size() - n, n, attr) == 0) { name.erase(name.size() - n); i -= n; break; }
        }
        for (size_t k = 0; k < args.size(); ++k)
            if (args[k] == name) { auto n = std::make_shared<Node>(); n->kind = Node::Var; n->var = (int)k; return n; }
        for (const char* prefix : {"np.linalg.", "numpy.linalg.", "np.", "numpy.", "math.", "manim.utils.space_ops.", "utils.space_ops.", "space_ops.", "manim.utils.bezier.", "utils.bezier.", "bezier."})
            if (name.rfind(prefix, 0) == 0) { name = name.substr(std::char_traits<char>::length(prefix)); break; }
        if (eat("(")) return make(Node::Call, name, list(")"));
        if (name == "j" || name == "1j") return constant(cplx(cd(0, 1)));
        static const std::map<std::string, double> nums = {{"pi", PI}, {"PI", PI}, {"TAU", TAU}, {"tau", TAU}, {"e", 2.718281828459045},
                                                           {"DEGREES", DEGREES}, {"True", 1}, {"False", 0}, {"inf", HUGE_VAL},
                                                           {"SMALL_BUFF", 0.1}, {"MED_SMALL_BUFF", 0.25}, {"MED_LARGE_BUFF", 0.5}, {"LARGE_BUFF", 1.0},
                                                           {"DEFAULT_DOT_RADIUS", 0.08}, {"DEFAULT_SMALL_DOT_RADIUS", 0.04}, {"DEFAULT_DASH_LENGTH", 0.05},
                                                           {"DEFAULT_ARROW_TIP_LENGTH", 0.35}, {"DEFAULT_MOBJECT_TO_EDGE_BUFFER", 0.5},
                                                           {"DEFAULT_MOBJECT_TO_MOBJECT_BUFFER", 0.25}, {"DEFAULT_WAIT_TIME", 1.0},
                                                           {"DEFAULT_STROKE_WIDTH", 4.0}, {"DEFAULT_FONT_SIZE", 48.0},
                                                           {"SCALE_FACTOR_PER_FONT_POINT", 1.0 / 960}};
        static const std::map<std::string, Vec3> vecs = {{"ORIGIN", ORIGIN}, {"UP", UP}, {"DOWN", DOWN}, {"LEFT", LEFT}, {"RIGHT", RIGHT},
                                                         {"UL", UL}, {"UR", UR}, {"DL", DL}, {"DR", DR}, {"IN", IN}, {"OUT", OUT},
                                                         {"X_AXIS", RIGHT}, {"Y_AXIS", UP}, {"Z_AXIS", OUT}};
        if (auto it = nums.find(name); it != nums.end()) return constant(num(it->second));
        if (auto it = vecs.find(name); it != vecs.end()) return constant(vec(it->second));
        fail("unknown name `" + name + "`");
    }
};
}  // namespace

namespace {
// ---- arrays (array_value)
struct Arr {
    std::vector<double> d;
    bool scalar = false, mask = false;
};
Arr scalar_arr(double x) { Arr a; a.d = {x}; a.scalar = true; return a; }

struct ArrayParser {
    const std::string& s;
    size_t i = 0;
    static constexpr size_t limit = 4000000;

    [[noreturn]] void fail(const std::string& why) const { throw std::runtime_error(why); }
    void ws() { while (i < s.size() && std::isspace((unsigned char)s[i])) ++i; }
    bool eat(const char* t) {
        ws();
        size_t n = std::char_traits<char>::length(t);
        if (s.compare(i, n, t) != 0) return false;
        if (std::isalpha((unsigned char)t[0]) && i + n < s.size() && (std::isalnum((unsigned char)s[i + n]) || s[i + n] == '_')) return false;
        i += n;
        return true;
    }
    template <class F> Arr zip(const Arr& a, const Arr& b, F f, bool mask = false) {
        if (!a.scalar && !b.scalar && a.d.size() != b.d.size()) fail("arrays of different length");
        Arr r;
        r.scalar = a.scalar && b.scalar;
        r.mask = mask;
        size_t n = a.scalar ? b.d.size() : a.d.size();
        r.d.resize(n);
        for (size_t k = 0; k < n; ++k) r.d[k] = f(a.d[a.scalar ? 0 : k], b.d[b.scalar ? 0 : k]);
        return r;
    }
    template <class F> Arr map(Arr a, F f) { for (auto& x : a.d) x = f(x); a.mask = false; return a; }
    double number(const Arr& a) { if (!a.scalar) fail("expected a number"); return a.d[0]; }

    Arr ternary() {
        Arr a = or_();
        if (eat("if")) {
            Arr c = or_();
            if (!eat("else")) fail("`if` without `else`");
            Arr b = ternary();
            return number(c) != 0 ? a : b;
        }
        return a;
    }
    Arr or_() { Arr l = and_(); while (eat("or")) { Arr r = and_(); l = scalar_arr(number(l) != 0 || number(r) != 0); } return l; }
    Arr and_() { Arr l = not_(); while (eat("and")) { Arr r = not_(); l = scalar_arr(number(l) != 0 && number(r) != 0); } return l; }
    Arr not_() { if (eat("not")) return scalar_arr(number(not_()) == 0); return compare(); }
    Arr compare() {
        Arr l = bit_or();
        if (eat("<=")) return zip(l, bit_or(), [](double x, double y) { return double(x <= y); }, true);
        if (eat(">=")) return zip(l, bit_or(), [](double x, double y) { return double(x >= y); }, true);
        if (eat("==")) return zip(l, bit_or(), [](double x, double y) { return double(x == y); }, true);
        if (eat("!=")) return zip(l, bit_or(), [](double x, double y) { return double(x != y); }, true);
        if (eat("<")) return zip(l, bit_or(), [](double x, double y) { return double(x < y); }, true);
        if (eat(">")) return zip(l, bit_or(), [](double x, double y) { return double(x > y); }, true);
        return l;
    }
    Arr bit_or() { Arr l = bit_and(); while (eat("|")) l = zip(l, bit_and(), [](double x, double y) { return double(x != 0 || y != 0); }, true); return l; }
    Arr bit_and() { Arr l = sum(); while (eat("&")) l = zip(l, sum(), [](double x, double y) { return double(x != 0 && y != 0); }, true); return l; }
    Arr sum() {
        Arr l = product();
        for (;;) {
            if (eat("+")) l = zip(l, product(), [](double x, double y) { return x + y; });
            else if (eat("-")) l = zip(l, product(), [](double x, double y) { return x - y; });
            else return l;
        }
    }
    Arr product() {
        Arr l = unary();
        for (;;) {
            ws();
            if (s.compare(i, 2, "**") == 0) return l;
            if (eat("//")) l = zip(l, unary(), [](double x, double y) { return std::floor(x / y); });
            else if (eat("*")) l = zip(l, unary(), [](double x, double y) { return x * y; });
            else if (eat("/")) l = zip(l, unary(), [](double x, double y) { return x / y; });
            else if (eat("%")) l = zip(l, unary(), [](double x, double y) { return x - y * std::floor(x / y); });
            else return l;
        }
    }
    Arr unary() {
        if (eat("-")) return map(unary(), [](double x) { return -x; });
        if (eat("+")) return unary();
        if (eat("~")) { Arr a = map(unary(), [](double x) { return double(x == 0); }); a.mask = true; return a; }
        return power();
    }
    Arr power() {
        Arr base = postfix();
        if (eat("**")) return zip(base, unary(), [](double x, double y) { return std::pow(x, y); });
        return base;
    }
    Arr postfix() {
        Arr a = atom();
        for (;;) {
            if (eat("[")) {
                if (a.scalar) fail("a number cannot be indexed");
                // a slice a[1:], a[::2], a[2:10:3]?
                size_t close = i;
                int depth = 0;
                std::vector<size_t> colons;
                for (; close < s.size(); ++close) {
                    char ch = s[close];
                    if (ch == '(' || ch == '[') ++depth;
                    else if (ch == ')') --depth;
                    else if (ch == ']') { if (depth-- == 0) break; }
                    else if (ch == ':' && depth == 0) colons.push_back(close);
                }
                if (close >= s.size()) fail("expected ]");
                long long n = (long long)a.d.size();
                if (!colons.empty()) {
                    std::string part[3];
                    size_t from = i;
                    for (size_t k = 0; k <= colons.size() && k < 3; ++k) {
                        size_t to = k < colons.size() ? colons[k] : close;
                        part[k] = s.substr(from, to - from);
                        from = to + 1;
                    }
                    auto value = [&](const std::string& t, long long def) {
                        if (t.find_first_not_of(" \t") == std::string::npos) return def;
                        ArrayParser p{t};
                        Arr v = p.ternary();
                        return (long long)std::llround(p.number(v));
                    };
                    long long step = value(part[2], 1);
                    if (step == 0) fail("slice step 0");
                    auto norm = [&](long long k) { if (k < 0) k += n; return std::max(-1LL, std::min(n, k)); };
                    long long b = value(part[0], step > 0 ? 0 : n - 1), e = value(part[1], step > 0 ? n : -n - 1);
                    b = norm(b);
                    e = part[1].find_first_not_of(" \t") == std::string::npos ? (step > 0 ? n : -1) : norm(e);
                    Arr r;
                    for (long long k = b; step > 0 ? k < e : k > e; k += step) if (k >= 0 && k < n) r.d.push_back(a.d[(size_t)k]);
                    a = r;
                    i = close + 1;
                    continue;
                }
                Arr idx = ternary();
                if (!eat("]")) fail("expected ]");
                if (idx.scalar) {
                    long long k = std::llround(idx.d[0]);
                    if (k < 0) k += n;
                    if (k < 0 || k >= n) fail("index out of range");
                    a = scalar_arr(a.d[(size_t)k]);
                } else if (idx.mask) {
                    if (idx.d.size() != a.d.size()) fail("a mask of another length");
                    Arr r;
                    for (size_t k = 0; k < a.d.size(); ++k) if (idx.d[k] != 0) r.d.push_back(a.d[k]);
                    a = r;
                } else {
                    Arr r;
                    for (double x : idx.d) {
                        long long k = std::llround(x);
                        if (k < 0) k += n;
                        if (k < 0 || k >= n) fail("index out of range");
                        r.d.push_back(a.d[(size_t)k]);
                    }
                    a = r;
                }
            } else if (eat(".tolist()") || eat(".copy()") || eat(".flatten()")) {
            } else if (eat(".size")) a = scalar_arr((double)a.d.size());
            else return a;
        }
    }
    // [a, b, c] or (a, b, c): numbers and arrays, joined
    Arr sequence(const char* close) {
        Arr r;
        if (eat(close)) return r;
        for (;;) {
            Arr x = ternary();
            r.d.insert(r.d.end(), x.d.begin(), x.d.end());
            if (r.d.size() > limit) fail("too many numbers");
            if (eat(",")) { if (eat(close)) return r; continue; }
            if (!eat(close)) fail(std::string("expected ") + close);
            return r;
        }
    }
    Arr call(const std::string& f) {
        std::vector<Arr> v;
        std::map<std::string, Arr> kw;
        if (!eat(")"))
            for (;;) {
                ws();
                size_t k = i;
                while (k < s.size() && (std::isalnum((unsigned char)s[k]) || s[k] == '_')) ++k;
                size_t eq = k;
                while (eq < s.size() && s[eq] == ' ') ++eq;
                if (k > i && eq < s.size() && s[eq] == '=' && (eq + 1 >= s.size() || s[eq + 1] != '=')) {
                    std::string name = s.substr(i, k - i);
                    i = eq + 1;
                    kw[name] = ternary();
                } else v.push_back(ternary());
                if (eat(",")) { if (eat(")")) break; continue; }
                if (!eat(")")) fail("expected )");
                break;
            }
        auto arg = [&](size_t k, const char* name, double def) {
            if (k < v.size()) return number(v[k]);
            auto it = kw.find(name);
            return it == kw.end() ? def : number(it->second);
        };
        auto sized = [&](double n) { if (!(n >= 0) || n > (double)limit) fail("too many numbers"); return (size_t)std::llround(n); };
        size_t n = v.size();
        if (f == "arange" && n >= 1) {
            double a = n == 1 ? 0 : number(v[0]), b = n == 1 ? number(v[0]) : number(v[1]), st = arg(2, "step", 1);
            if (st == 0) fail("arange with step 0");
            Arr r;
            size_t count = sized(std::max(0.0, std::ceil((b - a) / st)));
            for (size_t k = 0; k < count; ++k) r.d.push_back(a + (double)k * st);
            return r;
        }
        if (f == "linspace" && n >= 2) {
            double a = number(v[0]), b = number(v[1]);
            size_t count = sized(arg(2, "num", 50));
            bool endpoint = arg(99, "endpoint", 1) != 0;
            Arr r;
            double div = endpoint ? (double)count - 1 : (double)count;
            for (size_t k = 0; k < count; ++k) r.d.push_back(div > 0 ? a + (b - a) * (double)k / div : a);
            if (endpoint && count > 1) r.d.back() = b;
            return r;
        }
        if ((f == "array" || f == "asarray" || f == "list" || f == "tuple" || f == "concatenate" || f == "hstack") && n == 1) { v[0].scalar = false; return v[0]; }
        if (f == "append" && n == 2) { Arr r = v[0]; r.scalar = false; r.d.insert(r.d.end(), v[1].d.begin(), v[1].d.end()); return r; }
        if (f == "sort" || f == "sorted") { if (n != 1) fail("sort"); std::sort(v[0].d.begin(), v[0].d.end()); return v[0]; }
        if (f == "unique" && n == 1) {
            std::sort(v[0].d.begin(), v[0].d.end());
            v[0].d.erase(std::unique(v[0].d.begin(), v[0].d.end()), v[0].d.end());
            return v[0];
        }
        if ((f == "flip" || f == "reversed") && n == 1) { std::reverse(v[0].d.begin(), v[0].d.end()); return v[0]; }
        if ((f == "zeros_like" || f == "ones_like") && n == 1) return map(v[0], [&](double) { return f[0] == 'z' ? 0.0 : 1.0; });
        if (f == "full_like" && n == 2) { double x = number(v[1]); return map(v[0], [x](double) { return x; }); }
        if ((f == "zeros" || f == "ones") && n == 1) { Arr r; r.d.assign(sized(number(v[0])), f[0] == 'z' ? 0.0 : 1.0); return r; }
        if (f == "full" && n == 2) { Arr r; r.d.assign(sized(number(v[0])), number(v[1])); return r; }
        if (f == "where" && n == 3) {
            Arr r = zip(v[0], zip(v[1], v[2], [](double x, double) { return x; }), [](double c, double) { return c; });
            for (size_t k = 0; k < r.d.size(); ++k)
                r.d[k] = r.d[k] != 0 ? v[1].d[v[1].scalar ? 0 : k] : v[2].d[v[2].scalar ? 0 : k];
            r.mask = false;
            return r;
        }
        if (f == "clip" && n == 3) {
            double lo = number(v[1]), hi = number(v[2]);
            return map(v[0], [=](double x) { return std::min(std::max(x, lo), hi); });
        }
        if ((f == "maximum" || f == "fmax" || (f == "max" && n == 2))) { if (n != 2) fail(f); return zip(v[0], v[1], [](double x, double y) { return std::max(x, y); }); }
        if ((f == "minimum" || f == "fmin" || (f == "min" && n == 2))) { if (n != 2) fail(f); return zip(v[0], v[1], [](double x, double y) { return std::min(x, y); }); }
        if ((f == "power" || f == "pow") && n == 2) return zip(v[0], v[1], [](double x, double y) { return std::pow(x, y); });
        if ((f == "arctan2" || f == "atan2") && n == 2) return zip(v[0], v[1], [](double x, double y) { return std::atan2(x, y); });
        if ((f == "mod" || f == "fmod") && n == 2) return zip(v[0], v[1], [](double x, double y) { return x - y * std::floor(x / y); });
        if (f == "round" && n == 2) { double m = std::pow(10.0, number(v[1])); return map(v[0], [m](double x) { return std::nearbyint(x * m) / m; }); }
        if (n == 1 && !v[0].scalar) {
            auto& d = v[0].d;
            if (f == "len" || f == "size") return scalar_arr((double)d.size());
            if (f == "sum") { double t = 0; for (double x : d) t += x; return scalar_arr(t); }
            if (f == "mean" && !d.empty()) { double t = 0; for (double x : d) t += x; return scalar_arr(t / (double)d.size()); }
            if ((f == "max" || f == "amax") && !d.empty()) return scalar_arr(*std::max_element(d.begin(), d.end()));
            if ((f == "min" || f == "amin") && !d.empty()) return scalar_arr(*std::min_element(d.begin(), d.end()));
            if (f == "cumsum") { double t = 0; return map(v[0], [&t](double x) { return t += x; }); }
            if (f == "diff") { Arr r; for (size_t k = 1; k < d.size(); ++k) r.d.push_back(d[k] - d[k - 1]); return r; }
        }
        if (n == 1) {
            bool ok = true;
            fn1(f, 0.5, ok);
            if (ok) return map(v[0], [&](double x) { return fn1(f, x, ok); });
        }
        fail("function " + f + "() is not supported in an array expression");
    }
    Arr atom() {
        ws();
        if (i >= s.size()) fail("unexpected end");
        char c = s[i];
        if (std::isdigit((unsigned char)c) || c == '.') {
            size_t used = 0;
            double d = 0;
            try { d = std::stod(s.substr(i), &used); } catch (std::exception&) { fail("not a number"); }
            i += used;
            return scalar_arr(d);
        }
        if (c == '(') {
            ++i;
            size_t start = i;
            Arr first = ternary();
            if (eat(")")) return first;  // (expr)
            i = start;
            return sequence(")");
        }
        if (c == '[') { ++i; return sequence("]"); }
        if (!std::isalpha((unsigned char)c) && c != '_') fail(std::string("unexpected `") + c + "`");
        std::string name;
        while (i < s.size() && (std::isalnum((unsigned char)s[i]) || s[i] == '_' || s[i] == '.')) name += s[i++];
        for (const char* attr : {".tolist", ".copy", ".flatten", ".size"}) {
            size_t n = std::char_traits<char>::length(attr);
            if (name.size() > n && name.compare(name.size() - n, n, attr) == 0) { name.erase(name.size() - n); i -= n; break; }
        }
        for (const char* prefix : {"np.", "numpy.", "math."})
            if (name.rfind(prefix, 0) == 0) { name = name.substr(std::char_traits<char>::length(prefix)); break; }
        if (eat("(")) return call(name);
        static const std::map<std::string, double> nums = {{"pi", PI}, {"PI", PI}, {"TAU", TAU}, {"tau", TAU}, {"e", 2.718281828459045},
                                                           {"DEGREES", DEGREES}, {"True", 1}, {"False", 0}, {"inf", HUGE_VAL}};
        if (auto it = nums.find(name); it != nums.end()) return scalar_arr(it->second);
        fail("unknown name `" + name + "`");
    }
};
}  // namespace

bool array_value(const std::string& text, std::vector<double>& out, std::string* why) {
    try {
        ArrayParser p{text};
        Arr a = p.ternary();
        p.ws();
        if (p.i != text.size()) p.fail("unexpected `" + text.substr(p.i, 20) + "`");
        if (a.scalar) p.fail("a number, not a list");
        out = std::move(a.d);
        return true;
    } catch (std::exception& e) {
        if (why) *why = e.what();
        return false;
    }
}

Lambda::Lambda(const std::string& source) {
    size_t i = 0;
    while (i < source.size() && std::isspace((unsigned char)source[i])) ++i;
    if (source.compare(i, 6, "lambda") != 0) throw std::runtime_error("expected a lambda, e.g. lambda x: np.sin(x) (got `" + source + "`)");
    size_t colon = source.find(':', i);
    if (colon == std::string::npos) throw std::runtime_error("lambda without `:`");
    std::string name;
    for (size_t k = i + 6; k <= colon; ++k) {
        char c = source[k];
        if (c == ',' || c == ':') { if (!name.empty()) args_.push_back(name); name.clear(); }
        else if (!std::isspace((unsigned char)c)) name += c;
    }
    std::string body = source.substr(colon + 1);
    Parser p{body, args_};
    body_ = p.ternary();
    p.ws();
    if (p.i != body.size()) p.fail("unexpected `" + body.substr(p.i) + "`");
}

ExprValue Lambda::call(const std::vector<ExprValue>& args) const { return eval(*body_, args); }
double Lambda::number(double x) const { return call({num(x)}).v.x; }
double Lambda::number(double x, double y) const { return call({num(x), num(y)}).v.x; }
Vec3 Lambda::point(double t) const {
    ExprValue r = call({num(t)});
    return r.is_vec ? r.v : Vec3{t, r.v.x, 0};
}
Vec3 Lambda::map(const Vec3& p) const {
    ExprValue r = args_.size() >= 3 ? call({num(p.x), num(p.y), num(p.z)}) : call({vec(p)});
    return r.is_vec ? r.v : Vec3{r.v.x, 0, 0};
}

void Lambda::complex_map(double re, double im, double t, double& out_re, double& out_im) const {
    std::vector<ExprValue> a = {cplx(cd(re, im))};
    if (args_.size() >= 2) a.push_back(num(t));
    ExprValue r = call(a);
    out_re = r.v.x;
    out_im = r.is_complex ? r.v.y : 0;
}

}  // namespace mc
