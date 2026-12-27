#include "expr.h"

#include "rate_functions.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <complex>
#include <cstring>
#include <functional>
#include <map>
#include <stdexcept>
#include <unordered_map>

namespace mc {

static thread_local ExprExternal t_external = nullptr;
void set_expr_external(ExprExternal f) { t_external = f; }
static std::atomic<ExprTable> g_table{nullptr};
void set_expr_table(ExprTable f) { g_table = f; }

struct Lambda::Node {
    enum Kind { Num, Var, Vec, Unary, Binary, Call, Index, Cond, Fold, Table } kind = Num;
    ExprValue value;                 // Num
    int var = 0;                     // Var; Fold: where the names of its `for` start
    int names = 0;                   // Fold: how many there are
    std::string op;                  // Unary / Binary / Call / Fold (sum, max, min, prod)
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
    if (f == "trunc" || f == "fix") return std::trunc(x);
    if (f == "factorial") return x < 0 ? std::nan("") : std::nearbyint(std::tgamma(std::floor(x) + 1));
    if (f == "gamma") return std::tgamma(x);
    if (f == "erf") return std::erf(x);
    if (f == "erfc") return std::erfc(x);
    if (f == "square") return x * x;
    if (f == "exp2") return std::exp2(x);
    if (f == "expm1") return std::expm1(x);
    if (f == "log1p") return std::log1p(x);
    if (f == "arcsinh" || f == "asinh") return std::asinh(x);
    if (f == "arccosh" || f == "acosh") return std::acosh(x);
    if (f == "arctanh" || f == "atanh") return std::atanh(x);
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

ExprValue eval(const Node& n, const std::vector<ExprValue>& a);

// What a `for` in a lambda goes through: range(), a list, zip(), enumerate(), np.linspace(), np.arange(). One row per turn.
std::vector<std::vector<ExprValue>> turns(const Node& n, const std::vector<ExprValue>& a) {
    std::vector<std::vector<ExprValue>> rows;
    auto full = [&] { if (rows.size() > 100000) throw std::runtime_error("too many items in a `for`"); };
    if (n.kind == Node::Vec) {
        for (auto& k : n.kids) {
            rows.emplace_back();
            if (k->kind == Node::Vec) for (auto& x : k->kids) rows.back().push_back(eval(*x, a));
            else rows.back().push_back(eval(*k, a));
        }
        return rows;
    }
    if (n.kind == Node::Call && n.op == "zip") {
        std::vector<std::vector<std::vector<ExprValue>>> all;
        size_t count = std::string::npos;
        for (auto& k : n.kids) { all.push_back(turns(*k, a)); count = std::min(count, all.back().size()); }
        for (size_t r = 0; !all.empty() && r < count; ++r) {
            rows.emplace_back();
            for (auto& l : all) { if (l[r].size() != 1) throw std::runtime_error("zip() of lists of points"); rows.back().push_back(l[r][0]); }
        }
        return rows;
    }
    if (n.kind == Node::Call && n.op == "enumerate" && (n.kids.size() == 1 || n.kids.size() == 2)) {
        double k = n.kids.size() == 2 ? eval(*n.kids[1], a).v.x : 0;
        rows = turns(*n.kids[0], a);
        for (auto& r : rows) { if (r.size() != 1) throw std::runtime_error("enumerate() of points"); r.insert(r.begin(), num(k++)); }
        return rows;
    }
    std::vector<double> v;
    if (n.kind == Node::Call) for (auto& k : n.kids) v.push_back(eval(*k, a).v.x);
    if (n.kind == Node::Call && (n.op == "range" || n.op == "arange") && !v.empty() && v.size() < 4) {
        const double from = v.size() > 1 ? v[0] : 0, to = v.size() > 1 ? v[1] : v[0], step = v.size() > 2 ? v[2] : 1;
        if (step == 0) throw std::runtime_error("range() arg 3 must not be zero");
        const double count = std::ceil((to - from) / step);
        for (double k = 0; k < count; ++k) { full(); rows.push_back({num(from + k * step)}); }
        return rows;
    }
    if (n.kind == Node::Call && n.op == "linspace" && (v.size() == 2 || v.size() == 3)) {
        const double count = v.size() == 3 ? v[2] : 50;
        for (double k = 0; k < count; ++k) { full(); rows.push_back({num(count > 1 ? v[0] + k * ((v[1] - v[0]) / (count - 1)) : v[0])}); }
        return rows;
    }
    throw std::runtime_error("a `for` over this is not supported");
}

// bezier([p0, p1, ...])(t): the control points, then t (bezier.py:60-130, whose formulas for up to 4 points are these)
ExprValue bezier_at(const std::vector<ExprValue>& v) {
    const size_t n = v.size() - 2;
    const double t = v.back().v.x;
    Vec3 sum{0, 0, 0};
    double choose = 1;
    for (size_t k = 0; k <= n; ++k) {
        sum = sum + v[k].v * (choose * std::pow(1 - t, (double)(n - k)) * std::pow(t, (double)k));
        choose = choose * (double)(n - k) / (double)(k + 1);
    }
    return v[0].is_vec ? vec(sum) : num(sum.x);
}

ExprValue eval(const Node& n, const std::vector<ExprValue>& a) {
    switch (n.kind) {
        case Node::Fold: {  // sum(f(k) for k in range(n) if ...): kids are the item, the list, and the condition
            std::vector<ExprValue> b(a);
            ExprValue r = num(n.op == "prod" ? 1 : 0);
            bool any = false;
            for (auto& row : turns(*n.kids[1], a)) {
                std::vector<ExprValue> given = row;
                if (given.size() == 1 && n.names > 1 && given[0].is_vec) given = {num(row[0].v.x), num(row[0].v.y), num(row[0].v.z)};
                if (given.size() != (size_t)n.names && n.names > 1) throw std::runtime_error("the names of a `for` do not fit its items");
                if (n.names == 1 && row.size() > 1) given = {vec({row[0].v.x, row[1].v.x, row.size() > 2 ? row[2].v.x : 0})};
                b.resize((size_t)n.var);
                b.insert(b.end(), given.begin(), given.end());
                if (n.kids.size() > 2 && eval(*n.kids[2], b).v.x == 0) continue;
                const ExprValue x = eval(*n.kids[0], b);
                if (n.op == "sum" || n.op == "prod") r = !any && n.op == "sum" ? x : binary(n.op == "sum" ? "+" : "*", r, x);
                else if (!any || (n.op == "max" ? x.v.x > r.v.x : x.v.x < r.v.x)) r = x;
                any = true;
            }
            if (!any && (n.op == "max" || n.op == "min")) throw std::runtime_error(n.op + "() of an empty sequence");
            return r;
        }
        case Node::Num: return n.value;
        case Node::Var: return a[(size_t)n.var];
        case Node::Vec: {
            if (n.kids.size() > 3) throw std::runtime_error("a list of more than 3 numbers");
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
        case Node::Table: {
            const ExprTable table = g_table;
            if (!table) throw std::runtime_error("baked_value() has no tables here");
            return table(n.op, eval(*n.kids[0], a));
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
            if (f == "vector @ rows") {  // np.dot(p, M): the rows of M, each times a number of p
                Vec3 sum = v[1].v * v[0].v.x;
                if (v.size() > 2) sum = sum + v[2].v * v[0].v.y;
                if (v.size() > 3) sum = sum + v[3].v * v[0].v.z;
                return vec(sum);
            }
            if (f == "rows @ vector") return vec({v[1].v.dot(v[0].v), v.size() > 2 ? v[2].v.dot(v[0].v) : 0, v.size() > 3 ? v[3].v.dot(v[0].v) : 0});
            if (f == "array" || f == "asarray") return v.at(0);
            if (f == "slice") {  // p[:2], p[1:]: what is cut off is 0 (its length, the sum with another one like it)
                Vec3 out;
                int from = (int)v.at(1).v.x, to = std::min(3, (int)v.at(2).v.x);
                if (from < 0) from = std::max(0, from + 3);
                if (to < 0) to += 3;
                const Vec3& p = v.at(0).v;
                const double at[3] = {p.x, p.y, p.z};
                double* put[3] = {&out.x, &out.y, &out.z};
                for (int k = from; k < to; ++k) *put[k - from] = at[k];
                return vec(out);
            }
            if ((f == "zeros" || f == "ones") && v.size() == 1 && !v[0].is_vec && v[0].v.x == 3) return f[0] == 'z' ? vec({0, 0, 0}) : vec({1, 1, 1});
            if (v.size() == 2) {
                if (f == "pow" || f == "power") return binary("**", v[0], v[1]);
                if (f == "arctan2" || f == "atan2") return num(std::atan2(v[0].v.x, v[1].v.x));
                if (f == "min" || f == "minimum") return num(std::min(v[0].v.x, v[1].v.x));
                if (f == "max" || f == "maximum") return num(std::max(v[0].v.x, v[1].v.x));
                if (f == "hypot") return num(std::hypot(v[0].v.x, v[1].v.x));
                if (f == "dot") return num(v[0].v.dot(v[1].v));
                if (f == "cross") return vec(v[0].v.cross(v[1].v));
                if (f == "log") return num(std::log(v[0].v.x) / std::log(v[1].v.x));
                if (f == "mod" || f == "remainder") return binary("%", v[0], v[1]);
                if (f == "fmod") return num(std::fmod(v[0].v.x, v[1].v.x));
                if (f == "heaviside") return num(v[0].v.x < 0 ? 0 : v[0].v.x > 0 ? 1 : v[1].v.x);
                if ((f == "round" || f == "around") && !v[0].is_vec) { const double m = std::pow(10.0, v[1].v.x); return num(std::nearbyint(v[0].v.x * m) / m); }
                if (f == "comb" || f == "binom") {
                    double r = v[1].v.x < 0 || v[1].v.x > v[0].v.x ? 0 : 1;
                    for (double k = 1; k <= v[1].v.x && r > 0; ++k) r = r * (v[0].v.x - v[1].v.x + k) / k;
                    return num(std::nearbyint(r));
                }
            }
            if (v.size() == 3 && f == "clip") return num(std::min(std::max(v[0].v.x, v[1].v.x), v[2].v.x));
            if (v.size() == 3 && f == "where" && !v[0].is_vec) return v[0].v.x != 0 ? v[1] : v[2];  // np.where(x > 0, a, b) of one number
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
            if (v.size() >= 2 && f == "bezier()") return bezier_at(v);
            if (!v.empty() && f == "center_of_mass()") {
                Vec3 sum{0, 0, 0};
                for (auto& e : v) sum = sum + e.v;
                return vec(sum * (1.0 / (double)v.size()));
            }
            if (v.size() == 4 && f == "line_intersection()") {  // space_ops.py:680, through homogeneous coordinates
                auto H = [&](size_t i) { return Vec3{v[i].v.x, v[i].v.y, 1}; };
                for (auto& e : v) if (e.v.z != 0) throw std::runtime_error("Coords must be in the xy-plane.");
                const Vec3 p = H(0).cross(H(1)).cross(H(2).cross(H(3)));
                if (p.z == 0) throw std::runtime_error("The lines are parallel, there is no unique intersection point.");
                return vec({p.x / p.z, p.y / p.z, 0});
            }
            if (v.size() == 2 && f == "mid") return binary("/", binary("+", v[0], v[1]), num(2));
            if (v.size() == 3 && f == "inverse_interpolate") return binary("/", binary("-", v[2], v[0]), binary("-", v[1], v[0]));
            if (v.size() == 5 && f == "match_interpolate") {
                const ExprValue t = binary("/", binary("-", v[4], v[2]), binary("-", v[3], v[2]));
                return binary("+", binary("*", binary("-", num(1), t), v[0]), binary("*", t, v[1]));
            }
            ExprValue ext;
            if (t_external && t_external(f, v, ext)) return ext;
            throw std::runtime_error("function " + f + "() with " + std::to_string(v.size()) + " argument(s) is not supported");
        }
    }
    return num(0);
}

// One level of brackets, signs or powers. The readers call themselves for each (up to 3.3 KB of stack), and a thread's
// stack is small (512 KB on macOS): 100 levels at most. (Python stops at 200.)
struct Nested {
    static int& depth() { static thread_local int d = 0; return d; }
    Nested() { ++depth(); }
    ~Nested() { --depth(); }
    Nested(const Nested&) = delete;
    Nested& operator=(const Nested&) = delete;
    static bool too_deep() { return depth() > 100 || stack_used() > kStackForNesting; }
};

struct Parser {
    const std::string& s;
    const std::vector<std::string>& args;
    size_t i = 0;
    std::vector<std::string> locals = {};  // the names of the `for`s around this place (numbered after args)
    std::map<std::string, NodePtr> bound = {};  // the parameters of a lambda that is called where it is written

    // The names of `for a, b in` when the bracket that was just opened holds ITEM for NAMES in ...
    bool generator(std::vector<std::string>& names) const {
        int depth = 0;
        char quote = 0;
        for (size_t k = i; k < s.size() && depth >= 0; ++k) {
            const char c = s[k];
            if (quote) { if (c == quote) quote = 0; continue; }
            if (c == '"' || c == '\'') quote = c;
            else if (c == '(' || c == '[' || c == '{') ++depth;
            else if (c == ')' || c == ']' || c == '}') --depth;
            else if (depth == 0 && c == ',') return false;
            else if (depth == 0 && s.compare(k, 5, " for ") == 0) {
                const size_t in = s.find(" in ", k + 4);
                if (in == std::string::npos) return false;
                std::string name;
                for (size_t q = k + 5; q <= in; ++q) {
                    if (std::isalnum((unsigned char)s[q]) || s[q] == '_') name += s[q];
                    else if (!name.empty()) { names.push_back(name); name.clear(); }
                }
                return !names.empty();
            }
        }
        return false;
    }
    NodePtr fold(const std::string& name, const std::vector<std::string>& names, const char* close) {
        auto n = std::make_shared<Node>();
        n->kind = Node::Fold;
        n->op = name;
        n->var = (int)(args.size() + locals.size());
        n->names = (int)names.size();
        locals.insert(locals.end(), names.begin(), names.end());
        NodePtr item = ternary(), cond;
        ws();
        i = s.find(" in ", i) + 4;
        NodePtr list;
        {
            const std::vector<std::string> inner = locals;
            locals.resize((size_t)n->var - args.size());  // (the list is worked out outside)
            list = or_();
            locals = inner;
        }
        if (eat("if")) cond = or_();
        locals.resize((size_t)n->var - args.size());
        if (!eat(close)) fail(std::string("expected ") + close);
        n->kids = {item, list};
        if (cond) n->kids.push_back(cond);
        return n;
    }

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
        NodePtr l = sum(), all;
        for (bool more = true; more;) {  // -1 < x < 1: both must hold
            more = false;
            for (const char* op : {"<=", ">=", "==", "!=", "<", ">"})
                if (eat(op)) {
                    NodePtr r = sum(), one = make(Node::Binary, op, {l, r});
                    all = all ? make(Node::Binary, "and", {all, one}) : one;
                    l = r;
                    more = true;
                    break;
                }
        }
        return all ? all : l;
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
            else if (eat("@")) l = dot(l, unary());
            else return l;
        }
    }
    // A matrix written out, [[a, b, c], [d, e, f], [g, h, i]], also in np.array(...), .T, np.transpose(...): its rows
    static bool rows_of(const NodePtr& n, std::vector<NodePtr>& rows, bool& turned) {
        if (n->kind == Node::Call && n->kids.size() == 1 && (n->op == "array" || n->op == "asarray" || n->op == "transpose")) {
            if (n->op == "transpose") turned = !turned;
            return rows_of(n->kids[0], rows, turned);
        }
        if (n->kind != Node::Vec || n->kids.empty() || n->kids.size() > 3) return false;
        for (auto& k : n->kids) if (k->kind != Node::Vec) return false;
        rows = n->kids;
        return true;
    }
    static NodePtr dot(const NodePtr& a, const NodePtr& b) {  // np.dot, @: of two vectors, or of a vector and a matrix
        std::vector<NodePtr> rows;
        bool turned = false;
        const bool left = rows_of(a, rows, turned);
        if (!left) { turned = false; if (!rows_of(b, rows, turned)) return make(Node::Call, "dot", {a, b}); }
        rows.insert(rows.begin(), left ? b : a);
        return make(Node::Call, left != turned ? "rows @ vector" : "vector @ rows", rows);
    }
    NodePtr unary() {
        const Nested level;
        if (Nested::too_deep()) fail("too many nested brackets");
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
                NodePtr idx = eat(":") ? nullptr : ternary();
                if (!idx || eat(":")) {
                    ws();
                    NodePtr to = i < s.size() && s[i] == ']' ? constant(num(3)) : ternary();
                    if (!eat("]")) fail("expected ]");
                    n = make(Node::Call, "slice", {n, idx ? idx : constant(num(0)), to});
                    continue;
                }
                if (!eat("]")) fail("expected ]");
                n = make(Node::Index, "", {n, idx});
            } else if (eat(".T")) n = make(Node::Call, "transpose", {n});
            else if (eat(".real")) n = make(Node::Call, "real", {n});
            else if (eat(".imag")) n = make(Node::Call, "imag", {n});
            else if (eat(".conjugate()")) n = make(Node::Call, "conj", {n});
            else return n;
        }
    }
    // axes.c2p(*f(u, v)): the coordinates one by one
    static void unpack(NodePtr x, std::vector<NodePtr>& items) {
        while (x->kind == Node::Call && x->kids.size() == 1 && (x->op == "array" || x->op == "asarray")) x = x->kids[0];
        if (x->kind == Node::Vec) items.insert(items.end(), x->kids.begin(), x->kids.end());
        else for (int k = 0; k < 3; ++k) items.push_back(make(Node::Index, "", {x, constant(num(k))}));
    }
    std::vector<NodePtr> list(const char* close, bool call = false) {
        std::vector<NodePtr> items;
        if (eat(close)) return items;
        for (;;) {
            if (call && eat("*")) unpack(ternary(), items);
            else items.push_back(ternary());
            if (eat(",")) { if (eat(close)) return items; continue; }
            if (!eat(close)) fail(std::string("expected ") + close);
            return items;
        }
    }
    static std::string without_module(const std::string& name) {
        for (const char* prefix : {"np.linalg.", "numpy.linalg.", "np.", "numpy.", "math.", "manim.utils.space_ops.", "utils.space_ops.", "space_ops.", "manim.utils.bezier.", "utils.bezier.", "bezier."})
            if (name.rfind(prefix, 0) == 0) return name.substr(std::char_traits<char>::length(prefix));
        return name;
    }
    // The arguments of a call, its keywords at their places: smooth(t, inflection=6)
    std::vector<NodePtr> arguments(const std::string& name) {
        static const std::map<std::string, std::vector<std::string>> places = {
            {"smooth", {"t", "inflection"}}, {"there_and_back", {"t", "inflection"}}, {"rush_into", {"t", "inflection"}}, {"rush_from", {"t", "inflection"}},
            {"there_and_back_with_pause", {"t", "pause_ratio"}}, {"running_start", {"t", "pull_factor"}}, {"wiggle", {"t", "wiggles"}},
            {"exponential_decay", {"t", "half_life"}}, {"interpolate", {"start", "end", "alpha"}}, {"inverse_interpolate", {"start", "end", "value"}},
            {"match_interpolate", {"new_start", "new_end", "old_start", "old_end", "old_value"}}, {"rotate_vector", {"vector", "angle", "axis"}},
            {"midpoint", {"point1", "point2"}}, {"angle_between_vectors", {"v1", "v2"}}, {"clip", {"a", "min_a", "max_a"}},
            {"func", {"func", "a", "b"}}, {"bezier", {"points"}}, {"center_of_mass", {"points"}}, {"line_intersection", {"line1", "line2"}}};
        auto of = places.find(name.substr(name.rfind('.') == std::string::npos ? 0 : name.rfind('.') + 1));
        std::vector<NodePtr> items;
        if (eat(")")) return items;
        for (;;) {
            ws();
            size_t q = i, at = items.size();
            while (q < s.size() && (std::isalnum((unsigned char)s[q]) || s[q] == '_')) ++q;
            size_t eq = q;
            while (eq < s.size() && s[eq] == ' ') ++eq;
            if (of != places.end() && q > i && eq < s.size() && s[eq] == '=' && (eq + 1 >= s.size() || s[eq + 1] != '=')) {
                auto& names = of->second;
                at = (size_t)(std::find(names.begin(), names.end(), s.substr(i, q - i)) - names.begin());
                if (at == names.size()) fail(name + "() has no argument `" + s.substr(i, q - i) + "`");
                i = eq + 1;
            }
            if (at == items.size() && eat("*")) unpack(ternary(), items);
            else {
                if (items.size() <= at) items.resize(at + 1);
                items[at] = ternary();
            }
            const bool more = eat(",");
            if (eat(")")) break;
            if (!more) fail("expected )");
        }
        for (auto& k : items) if (!k) fail(name + "(): an argument is missing");
        return items;
    }
    // [p, q, r], np.array([p, q, r]): the values in it, each a node
    std::vector<NodePtr> listed(NodePtr n) {
        while (n->kind == Node::Call && (n->op == "array" || n->op == "asarray") && n->kids.size() == 1) n = n->kids[0];
        if (n->kind != Node::Vec) fail("expected a list");
        return n->kids;
    }
    // A function that is made by one: bezier(points), squish_rate_func(smooth, 0.2, 0.7), not_quite_there(linear), smooth.
    // What it gives is made for the argument that follows.
    using Applied = std::function<NodePtr(const NodePtr&)>;
    static bool makes_function(const std::string& name) {
        const std::string last = name.substr(name.rfind('.') == std::string::npos ? 0 : name.rfind('.') + 1);
        return last == "bezier" || last == "squish_rate_func" || last == "not_quite_there";
    }
    Applied function(std::string name) {
        name = name.substr(name.rfind('.') == std::string::npos ? 0 : name.rfind('.') + 1);
        if (!makes_function(name)) return [name](const NodePtr& t) { return make(Node::Call, name, {t}); };
        if (!eat("(")) fail("expected ( after " + name);
        if (name == "bezier") {
            auto a = arguments(name);
            if (a.size() != 1) fail("bezier() takes one list of points");
            auto points = listed(a[0]);
            if (points.empty()) fail("bezier() without points");
            return [points](const NodePtr& t) { auto k = points; k.push_back(t); return make(Node::Call, "bezier()", k); };
        }
        ws();
        if (s.compare(i, 5, "func=") == 0) i += 5;
        std::string inner;
        while (i < s.size() && (std::isalnum((unsigned char)s[i]) || s[i] == '_' || s[i] == '.')) inner += s[i++];
        Applied f = inner.empty() ? function("smooth") : function(inner);
        const bool squish = name == "squish_rate_func";
        NodePtr a = constant(num(squish ? 0.4 : 0.7)), b = constant(num(0.6));
        for (int k = 0; !eat(")"); ++k) {
            if ((!inner.empty() || k > 0) && !eat(",")) fail("expected )");
            ws();
            if (s.compare(i, 2, "b=") == 0) { i += 2; k = 1; }
            else if (s.compare(i, 2, "a=") == 0) { i += 2; k = 0; }
            else if (s.compare(i, 11, "proportion=") == 0) i += 11;
            (k == 0 ? a : b) = ternary();
        }
        if (!squish) return [a, f](const NodePtr& t) { return make(Node::Binary, "*", {a, f(t)}); };
        return [a, b, f](const NodePtr& t) {
            auto less = [](const NodePtr& x, const NodePtr& y) { return make(Node::Binary, "<", {x, y}); };
            auto part = make(Node::Binary, "/", {make(Node::Binary, "-", {t, a}), make(Node::Binary, "-", {b, a})});
            auto inside = make(Node::Cond, "", {less(t, a), f(constant(num(0))), make(Node::Cond, "", {less(b, t), f(constant(num(1))), f(part)})});
            return make(Node::Cond, "", {make(Node::Binary, "==", {a, b}), a, inside});
        };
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
            if (eat("lambda")) {  // (lambda u, v: u + v)(a, b): the arguments in the place of the names
                std::vector<std::string> names;
                while (!eat(":")) {
                    ws();
                    std::string name;
                    while (i < s.size() && (std::isalnum((unsigned char)s[i]) || s[i] == '_')) name += s[i++];
                    if (name.empty()) fail("the parameters of the inner lambda");
                    names.push_back(name);
                    eat(",");
                }
                const size_t body = i;
                int depth = 1;
                for (; i < s.size() && depth; ++i) depth += std::strchr("([{", s[i]) ? 1 : std::strchr(")]}", s[i]) ? -1 : 0;
                if (depth || !eat("(")) fail("a lambda that is not called");
                const auto given = list(")", true);
                if (given.size() != names.size()) fail("the inner lambda takes " + std::to_string(names.size()) + " arguments");
                const size_t end = i;
                const auto outer = bound;
                for (size_t k = 0; k < names.size(); ++k) bound[names[k]] = given[k];
                i = body;
                NodePtr n = ternary();
                if (!eat(")")) fail("expected )");
                bound = outer;
                i = end;
                return n;
            }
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
            if (name.size() > n && name.compare(name.size() - n, n, attr) == 0 && name.compare(0, name.size() - n, "np") != 0 && name.compare(0, name.size() - n, "numpy") != 0) {
                name.erase(name.size() - n); i -= n; break;  // (np.real(z) is a function)
            }
        }
        for (size_t k = locals.size(); k-- > 0;)
            if (locals[k] == name) { auto n = std::make_shared<Node>(); n->kind = Node::Var; n->var = (int)(args.size() + k); return n; }
        if (auto b = bound.find(name); b != bound.end()) return b->second;
        for (size_t k = 0; k < args.size(); ++k)
            if (args[k] == name) { auto n = std::make_shared<Node>(); n->kind = Node::Var; n->var = (int)k; return n; }
        name = without_module(name);
        if (makes_function(name)) {
            Applied f = function(name);
            if (!eat("(")) fail("expected ( after " + name + "(...)");
            auto t = list(")");
            if (t.size() != 1) fail(name + "(...) is a function of one number");
            return f(t[0]);
        }
        if (eat("(")) {
            if (name == "baked_value") {  // baked_value('ID', x)
                ws();
                const char q = i < s.size() ? s[i] : ' ';
                const size_t end = q == '\'' || q == '"' ? s.find(q, i + 1) : std::string::npos;
                if (end == std::string::npos) fail("baked_value() needs the name of a table");
                const std::string id = s.substr(i + 1, end - i - 1);
                i = end + 1;
                if (!eat(",")) fail("expected ,");
                auto rest = list(")");
                if (rest.size() != 1) fail("baked_value() takes one value");
                return make(Node::Table, id, rest);
            }
            if (name == "sum" || name == "max" || name == "min" || name == "prod") {
                const size_t start = i;
                std::vector<std::string> names;
                if (generator(names)) return fold(name, names, ")");
                if (eat("[")) {
                    names.clear();
                    if (generator(names)) { NodePtr n = fold(name, names, "]"); if (eat(")")) return n; fail("expected )"); }
                    auto items = list("]");  // sum([a, b, c, d])
                    if (eat(")") && !items.empty()) {
                        NodePtr n = items[0];
                        for (size_t k = 1; k < items.size(); ++k) n = name == "sum" || name == "prod" ? make(Node::Binary, name == "sum" ? "+" : "*", {n, items[k]}) : make(Node::Call, name, {n, items[k]});
                        return n;
                    }
                }
                i = start;
            }
            auto a = arguments(name);
            if ((name == "dot" || name == "matmul") && a.size() == 2) return dot(a[0], a[1]);
            if (name == "center_of_mass" && a.size() == 1) return make(Node::Call, "center_of_mass()", listed(a[0]));
            if (name == "line_intersection" && a.size() == 2) {
                auto k = listed(a[0]), l = listed(a[1]);
                k.insert(k.end(), l.begin(), l.end());
                return make(Node::Call, "line_intersection()", k);
            }
            return make(Node::Call, name, a);
        }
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
        const Nested level;
        if (Nested::too_deep()) fail("too many nested brackets");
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
    // A text that is not an array is remembered with the reason (the answer depends on the text alone, and the importer
    // asks about the same texts again and again; see formula_of in python_import.cpp for why that matters).
    static thread_local std::unordered_map<std::string, std::string> not_an_array;
    const bool keep = text.size() <= 512;
    if (keep) {
        auto known = not_an_array.find(text);
        if (known != not_an_array.end()) { if (why) *why = known->second; return false; }
    }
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
        if (keep) {
            if (not_an_array.size() > 200000) not_an_array.clear();
            not_an_array.emplace(text, e.what());
        }
        return false;
    }
}

static LambdaRunner s_lambda_runner = nullptr;
void set_lambda_runner(LambdaRunner f) { s_lambda_runner = f; }

Lambda::Lambda(const std::string& given) {
    size_t i = 0;
    while (i < given.size() && std::isspace((unsigned char)given[i])) ++i;
    std::string source = given;
    if (given.compare(i, 6, "lambda") != 0) {
        // a function by its name, ax.plot(np.sin): the same as lambda x: np.sin(x)
        size_t e = given.find_last_not_of(" \t\r\n");
        std::string name = e == std::string::npos ? std::string() : given.substr(i, e - i + 1);
        if (name.size() > 2 && name[0] == '(' && name.back() == ')') {  // (lambda x: x): an item of a tuple of functions
            int open = 0;
            size_t k = 0;
            for (; k < name.size(); ++k) if (name[k] == '(') ++open; else if (name[k] == ')' && --open == 0) break;
            if (k + 1 == name.size()) { *this = Lambda(name.substr(1, name.size() - 2)); return; }
        }
        bool dotted = !name.empty() && (std::isalpha((unsigned char)name[0]) || name[0] == '_');
        for (char c : name) dotted = dotted && (std::isalnum((unsigned char)c) || c == '_' || c == '.');
        const std::string maker = name.substr(0, name.find('('));
        dotted = dotted || (!name.empty() && name.back() == ')' && Parser::makes_function(maker));  // bezier([...])
        if (!dotted) throw std::runtime_error("expected a lambda, e.g. lambda x: np.sin(x) (got `" + given + "`)");
        source = "lambda x: " + name + "(x)";
        i = 0;
    }
    size_t colon = std::string::npos;
    std::string name;
    std::vector<std::string> default_texts;
    int depth = 0;
    for (size_t k = i + 6; k < source.size(); ++k) {  // the parameters, up to the first `:` outside brackets
        char c = source[k];
        if (c == '(' || c == '[' || c == '{') ++depth;
        else if (c == ')' || c == ']' || c == '}') --depth;
        if (depth == 0 && (c == ',' || c == ':')) {
            size_t eq = name.find('=');
            std::string id = name.substr(0, eq);
            id.erase(std::remove_if(id.begin(), id.end(), [](char ch) { return std::isspace((unsigned char)ch) != 0; }), id.end());
            if (!id.empty()) {
                args_.push_back(id);
                if (eq != std::string::npos) default_texts.push_back(name.substr(eq + 1));
                else if (!default_texts.empty()) throw std::runtime_error("lambda: a parameter without a default follows one with a default");
            }
            name.clear();
            if (c == ':') { colon = k; break; }
        } else name += c;
    }
    if (colon == std::string::npos) throw std::runtime_error("lambda without `:`");
    for (auto& text : default_texts) {  // k=0.3: a value, worked out once (Python does it when the lambda is made)
        static const std::vector<std::string> none;
        Parser dp{text, none, 0};
        auto node = dp.ternary();
        dp.ws();
        if (dp.i != text.size()) dp.fail("unexpected `" + text.substr(dp.i) + "`");
        defaults_.push_back(eval(*node, {}));
    }
    std::string body = source.substr(colon + 1);
    source_ = source.substr(i);
    try {
        Parser p{body, args_, 0};
        body_ = p.ternary();
        p.ws();
        if (p.i != body.size()) p.fail("unexpected `" + body.substr(p.i) + "`");
    } catch (std::exception&) {
        interpreted_ = s_lambda_runner && s_lambda_runner(source_, nullptr, nullptr);
        if (!interpreted_) throw;
    }
}

ExprValue Lambda::call(const std::vector<ExprValue>& args) const {
    ExprValue out;
    if (interpreted_) { s_lambda_runner(source_, &args, &out); return out; }
    try {
        if (defaults_.empty() || args.size() >= args_.size()) return eval(*body_, args);
        std::vector<ExprValue> all = args;  // the parameters that were left out take their default values
        size_t first = args_.size() - defaults_.size();
        for (size_t k = std::max(all.size(), first); k < args_.size(); ++k) all.push_back(defaults_[k - first]);
        return eval(*body_, all);
    } catch (std::exception&) {  // a function the evaluator does not have
        if (!s_lambda_runner || !s_lambda_runner(source_, nullptr, nullptr)) throw;
        s_lambda_runner(source_, &args, &out);
        return out;
    }
}
double Lambda::number(double x) const { return call({num(x)}).v.x; }
double Lambda::number(double x, double y) const { return call({num(x), num(y)}).v.x; }
Vec3 Lambda::point(double t) const {
    ExprValue r = call({num(t)});
    return r.is_vec ? r.v : Vec3{t, r.v.x, 0};
}
Vec3 Lambda::map(const Vec3& p) const {
    ExprValue r = arity() >= 3 ? call({num(p.x), num(p.y), num(p.z)}) : call({vec(p)});
    return r.is_vec ? r.v : Vec3{r.v.x, 0, 0};
}

void Lambda::complex_map(double re, double im, double t, double& out_re, double& out_im) const {
    std::vector<ExprValue> a = {cplx(cd(re, im))};
    if (arity() >= 2) a.push_back(num(t));
    ExprValue r = call(a);
    out_re = r.v.x;
    out_im = r.is_complex ? r.v.y : 0;
}

}  // namespace mc
