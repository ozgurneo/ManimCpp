// Python -> project: reads a Manim scene (the code ManimCpp exports, or code written by hand in
// the same style) back into objects and timeline steps. It is the inverse of Project::to_python().
//
// Understood:
//   config.pixel_width / pixel_height / frame_rate = ...
//   class Name(Scene):  /  def construct(self):
//   self.camera.background_color = COLOR
//   name = Class(args...)[.scale(k)][.rotate(a)][.move_to(p)][.set_z_index(z)]
//   name.scale(k) / .rotate(a) / .move_to(p) / .set_z_index(z)      (before the first step)
//   self.add(...) / self.remove(...) / self.wait(t)
//   self.play(Anim(...), obj.animate.method(...), LaggedStart(..., lag_ratio=r), run_time=t)
//   "# comment" right before a step  -> the step's label
// Anything else inside construct() is kept verbatim as a "Code" step, so no line is lost: it is
// exported again unchanged and Python Manim still runs it, but the C++ preview skips it.
#include <deque>
#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <map>
#include <regex>
#include <set>
#include <sstream>
#include <string>
#include <memory>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "core/color_expr.h"
#include "core/expr.h"
#include "core/graphing.h"
#include "core/tex.h"
#include "manim_api.h"
#include "project.h"
#include "py_changes.h"

namespace mc {

namespace {

std::string trim(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && std::isspace((unsigned char)s[a])) ++a;
    while (b > a && std::isspace((unsigned char)s[b - 1])) --b;
    return s.substr(a, b - a);
}
bool starts_with(const std::string& s, const std::string& p) { return s.compare(0, p.size(), p) == 0; }
bool is_ident_char(char c) { return std::isalnum((unsigned char)c) || c == '_'; }

// Index just past the string literal that starts at s[i] (a quote character).
size_t skip_string(const std::string& s, size_t i) {
    char q = s[i];
    if (s.compare(i, 3, std::string(3, q)) == 0) {  // triple-quoted
        size_t e = s.find(std::string(3, q), i + 3);
        return e == std::string::npos ? s.size() : e + 3;
    }
    for (++i; i < s.size(); ++i) {
        if (s[i] == '\\') ++i;
        else if (s[i] == q) return i + 1;
    }
    return s.size();
}

// Position of the bracket matching the opening one at s[open], or npos.
size_t match_bracket(const std::string& s, size_t open) {
    int depth = 0;
    for (size_t i = open; i < s.size();) {
        char c = s[i];
        if (c == '"' || c == '\'') { i = skip_string(s, i); continue; }
        if (c == '(' || c == '[' || c == '{') ++depth;
        else if (c == ')' || c == ']' || c == '}') { if (--depth == 0) return i; }
        ++i;
    }
    return std::string::npos;
}

// Splits "a, f(b, c), d=[1, 2]" at the top-level commas.
std::vector<std::string> split_args(const std::string& s) {
    std::vector<std::string> out;
    int depth = 0;
    size_t start = 0;
    bool lambda_args = false;  // inside "lambda x, y:" the commas separate its arguments
    for (size_t i = 0; i < s.size();) {
        char c = s[i];
        if (c == '"' || c == '\'') { i = skip_string(s, i); continue; }
        if (depth == 0 && s.compare(i, 6, "lambda") == 0 && (i == 0 || !is_ident_char(s[i - 1])) &&
            (i + 6 >= s.size() || !is_ident_char(s[i + 6]))) { lambda_args = true; i += 6; continue; }
        if (c == '(' || c == '[' || c == '{') ++depth;
        else if (c == ')' || c == ']' || c == '}') --depth;
        else if (c == ':' && depth == 0) lambda_args = false;
        else if (c == ',' && depth == 0 && !lambda_args) { out.push_back(trim(s.substr(start, i - start))); start = i + 1; }
        ++i;
    }
    std::string last = trim(s.substr(start));
    if (!last.empty()) out.push_back(last);
    return out;
}

// "name=value" at the top level -> true, with the two halves.
bool split_keyword(const std::string& arg, std::string& name, std::string& value) {
    size_t i = 0;
    while (i < arg.size() && is_ident_char(arg[i])) ++i;
    if (i == 0 || std::isdigit((unsigned char)arg[0])) return false;
    size_t j = i;
    while (j < arg.size() && arg[j] == ' ') ++j;
    if (j >= arg.size() || arg[j] != '=' || (j + 1 < arg.size() && arg[j + 1] == '=')) return false;
    name = arg.substr(0, i);
    value = trim(arg.substr(j + 1));
    return true;
}

// Removes a trailing "# comment" that is not inside a string.
std::string strip_comment(const std::string& s) {
    for (size_t i = 0; i < s.size();) {
        if (s[i] == '"' || s[i] == '\'') { i = skip_string(s, i); continue; }
        if (s[i] == '#') return s.substr(0, i);
        ++i;
    }
    return s;
}

// `a = Dot(); b = Dot()`: the statements of a line, split at the ';' outside brackets and strings (one piece when it is not a plain
// sequence of simple statements: `if x: a; b` keeps its meaning)
static std::vector<std::string> split_semicolons(const std::string& s) {
    std::vector<std::string> out;
    int depth = 0;
    size_t from = 0;
    for (size_t i = 0; i < s.size();) {
        char c = s[i];
        if (c == '"' || c == '\'') { i = skip_string(s, i); continue; }
        if (c == '(' || c == '[' || c == '{') ++depth;
        else if (c == ')' || c == ']' || c == '}') --depth;
        else if (c == ';' && depth == 0) { out.push_back(s.substr(from, i - from)); from = i + 1; }
        ++i;
    }
    out.push_back(s.substr(from));
    std::vector<std::string> kept;
    for (auto& piece : out) if (!trim(piece).empty()) kept.push_back(piece);
    if (kept.size() < 2) return {s};
    static const char* compound[] = {"if ", "elif ", "else", "for ", "while ", "def ", "class ", "try", "except", "finally", "with ", "lambda"};
    for (auto& piece : kept) {
        std::string t = trim(piece);
        for (auto* k : compound) if (t.rfind(k, 0) == 0) return {s};
        if (!t.empty() && t.back() == ':') return {s};
    }
    return kept;
}

int bracket_balance(const std::string& s) {
    int depth = 0;
    for (size_t i = 0; i < s.size();) {
        char c = s[i];
        if (c == '"' || c == '\'') { i = skip_string(s, i); continue; }
        if (c == '(' || c == '[' || c == '{') ++depth;
        else if (c == ')' || c == ']' || c == '}') --depth;
        ++i;
    }
    return depth;
}

// ------------------------------------------------------------------ typo check
// Problems that look like mistakes (a misspelt class, parameter, object, colour...) are reported
// with the line number and the closest known name, compiler style.
struct Diagnostics { std::vector<std::string>* out = nullptr; int line = 0; };
thread_local Diagnostics t_diag;
// ImportProgress (project.h): the furthest line run so far, of how many
thread_local std::function<void(int, int)> t_progress;
thread_local int t_progress_lines = 0, t_progress_furthest = 0;
static void progress_at(int line) {
    if (!t_progress || line <= t_progress_furthest) return;
    t_progress_furthest = line;
    t_progress(line, t_progress_lines);
}

void issue(const std::string& msg) {
    if (!t_diag.out) return;
    std::string text = "line " + std::to_string(t_diag.line) + ": " + msg;  // once, also when a loop repeats the line
    if (std::find(t_diag.out->begin(), t_diag.out->end(), text) == t_diag.out->end()) t_diag.out->push_back(text);
}

// Edit distance ignoring case, where two swapped neighbours ("raduis") count as one mistake.
size_t edit_distance(const std::string& a, const std::string& b) {
    auto low = [](char c) { return (char)std::tolower((unsigned char)c); };
    std::vector<std::vector<size_t>> d(a.size() + 1, std::vector<size_t>(b.size() + 1));
    for (size_t i = 0; i <= a.size(); ++i) d[i][0] = i;
    for (size_t j = 0; j <= b.size(); ++j) d[0][j] = j;
    for (size_t i = 1; i <= a.size(); ++i)
        for (size_t j = 1; j <= b.size(); ++j) {
            size_t cost = low(a[i - 1]) == low(b[j - 1]) ? 0 : 1;
            d[i][j] = std::min({d[i - 1][j] + 1, d[i][j - 1] + 1, d[i - 1][j - 1] + cost});
            if (i > 1 && j > 1 && low(a[i - 1]) == low(b[j - 2]) && low(a[i - 2]) == low(b[j - 1]))
                d[i][j] = std::min(d[i][j], d[i - 2][j - 2] + 1);
        }
    return d[a.size()][b.size()];
}

// The candidate closest to `name`, if it is close enough to be a likely typo.
std::string closest(const std::string& name, const std::vector<std::string>& candidates) {
    std::string best;
    size_t best_d = std::max<size_t>(1, name.size() / 3) + 1;
    for (auto& c : candidates) {
        if (c == name) return c;
        size_t d = edit_distance(name, c);
        if (d < best_d) { best_d = d; best = c; }
    }
    return best;
}
std::string did_you_mean(const std::string& name, const std::vector<std::string>& candidates) {
    std::string c = closest(name, candidates);
    return c.empty() || c == name ? "" : " Did you mean '" + c + "'?";
}

// Every constructor parameter Manim accepts for a class, following **kwargs up the base classes.
// Returns false when the chain cannot be followed to the end (then nothing can be ruled out).
bool manim_parameters(const std::string& cls, bool animation, std::set<std::string>& names) {
    auto& api = manim_api();
    if (!api.loaded) return false;
    auto& table = animation ? api.animations : api.mobjects;
    std::string cur = cls;
    for (int depth = 0; depth < 16; ++depth) {
        auto it = table.find(cur);
        if (it == table.end()) return false;
        bool forwards = false;
        for (auto& p : it->second.params) {
            if (p.kind == "kwargs") forwards = true;
            else names.insert(p.name);
        }
        if (!forwards) return true;
        if (it->second.bases.empty()) return false;
        cur = it->second.bases[0];
    }
    return false;
}

// ------------------------------------------------------------------ expression values
struct Value {
    enum Kind { Fail, Num, Vec, Str, Bool, None, Ident, List } kind = Fail;
    double n = 0;
    Vec3 v;
    bool b = false;
    bool is_int = false;  // Num: written as an integer (2, not 2.0): Python's str() of it has no decimals
    std::string s;  // Str: contents, Ident: dotted name
    std::vector<Value> items;
};

Value make_num(double n) { Value v; v.kind = Value::Num; v.n = n; return v; }
Value make_vec(const Vec3& p) { Value v; v.kind = Value::Vec; v.v = p; return v; }

// A list of two or three numbers also works as a point.
bool as_vec(const Value& x, Vec3& out) {
    if (x.kind == Value::Vec) { out = x.v; return true; }
    if (x.kind == Value::List && (x.items.size() == 2 || x.items.size() == 3)) {
        for (auto& i : x.items) if (i.kind != Value::Num) return false;
        out = {x.items[0].n, x.items[1].n, x.items.size() > 2 ? x.items[2].n : 0.0};
        return true;
    }
    return false;
}

bool number_of(const std::string& text, double& out);
std::unique_ptr<Lambda> formula_of(const std::string& text);
Value eval(const std::string& text);
std::string number_text(double v);
static std::string typed_text(const std::string& text, double n);
std::string float_text(double v);
bool format_number(double n, std::string fmt, std::string& done);
std::string fill_fstring(const std::string& prefix, const std::string& lit, const std::function<std::string(const std::string&)>& value);

// Recursive-descent evaluator for the literal expressions that appear as arguments:
// numbers, strings ("a" + "b", f"{2:.1f}", str(3)), True/False/None, lists and tuples, np.array(...), Manim constants,
// + - * / on numbers and vectors, `a if c else b` with a condition of numbers, and plain (dotted) names.
class Expr {
public:
    explicit Expr(const std::string& text) : s_(text) {}
    Value parse() {
        Value v = ternary();
        ws();
        if (i_ != s_.size()) v.kind = Value::Fail;
        return v;
    }

private:
    const std::string& s_;
    size_t i_ = 0;

    // How many brackets and signs deep it is, on this thread (a part can be read by an Expr of its own). It calls itself for
    // each, and the editor reads scripts on a thread, whose stack is small (512 KB on macOS): 100 at most (Python: 200).
    struct Nested {
        static int& depth() { static thread_local int d = 0; return d; }
        Nested() { ++depth(); }
        ~Nested() { --depth(); }
        Nested(const Nested&) = delete;
        Nested& operator=(const Nested&) = delete;
    };

    void ws() { while (i_ < s_.size() && std::isspace((unsigned char)s_[i_])) ++i_; }
    bool eat(char c) { ws(); if (i_ < s_.size() && s_[i_] == c) { ++i_; return true; } return false; }
    static Value fail() { return Value(); }

    // Where the expression that starts at `from` ends: a `,` or a closing bracket of its own level, the end, or `word`.
    size_t scan(size_t from, const char* word) const {
        int depth = 0;
        size_t n = word ? std::char_traits<char>::length(word) : 0;
        for (size_t k = from; k < s_.size();) {
            char c = s_[k];
            if (c == '"' || c == '\'') { k = skip_string(s_, k); continue; }
            if (c == '(' || c == '[' || c == '{') ++depth;
            else if (c == ')' || c == ']' || c == '}') { if (depth-- == 0) return k; }
            else if (depth == 0 && c == ',') return k;
            else if (depth == 0 && word && s_.compare(k, n, word) == 0 && (k == 0 || !is_ident_char(s_[k - 1])) &&
                     (k + n >= s_.size() || !is_ident_char(s_[k + n])))
                return k;
            ++k;
        }
        return s_.size();
    }
    // a if c else b: only the chosen side is read (the other one may not have a value at all)
    Value ternary() {
        ws();
        size_t q = scan(i_, "if");
        if (q >= s_.size() || s_.compare(q, 2, "if") != 0) return sum();
        size_t e = scan(q + 2, "else");
        if (e >= s_.size() || s_.compare(e, 4, "else") != 0) return fail();
        double n = 0;
        if (!number_of(s_.substr(q + 2, e - q - 2), n)) return fail();
        if (n != 0) {
            std::string a = s_.substr(i_, q - i_);
            Value v = Expr(a).parse();
            i_ = scan(e + 4, nullptr);
            return v;
        }
        i_ = e + 4;
        return ternary();
    }
    Value sum() {
        Value a = product();
        for (;;) {
            ws();
            if (i_ >= s_.size() || (s_[i_] != '+' && s_[i_] != '-')) return a;
            char op = s_[i_++];
            Value b = product();
            Vec3 va, vb;
            if (a.kind == Value::Num && b.kind == Value::Num) { bool ints = a.is_int && b.is_int; a = make_num(op == '+' ? a.n + b.n : a.n - b.n); a.is_int = ints; }
            else if (op == '+' && a.kind == Value::Str && b.kind == Value::Str) a.s += b.s;  // "Distance = 2 " + "\u03BB"
            else if (as_vec(a, va) && as_vec(b, vb)) a = make_vec(op == '+' ? va + vb : va - vb);
            else return fail();
        }
    }
    Value product() {
        Value a = unary();
        for (;;) {
            ws();
            if (i_ >= s_.size() || (s_[i_] != '*' && s_[i_] != '/')) return a;
            if (i_ + 1 < s_.size() && s_[i_ + 1] == s_[i_]) return fail();  // ** and //
            char op = s_[i_++];
            Value b = unary();
            Vec3 va, vb;
            if (a.kind == Value::Num && b.kind == Value::Num) {
                if (op == '/' && b.n == 0) return fail();
                bool ints = op == '*' && a.is_int && b.is_int;
                a = make_num(op == '*' ? a.n * b.n : a.n / b.n);
                a.is_int = ints;
            } else if (op == '*' && a.kind == Value::Num && as_vec(b, vb)) a = make_vec(vb * a.n);
            else if (op == '*' && b.kind == Value::Num && as_vec(a, va)) a = make_vec(va * b.n);
            else if (op == '/' && b.kind == Value::Num && b.n != 0 && as_vec(a, va)) a = make_vec(va * (1.0 / b.n));
            else return fail();
        }
    }
    Value unary() {
        const Nested level;
        if (Nested::depth() > 100 || stack_used() > kStackForNesting) return fail();
        ws();
        if (i_ < s_.size() && (s_[i_] == '-' || s_[i_] == '+')) {
            char op = s_[i_++];
            Value a = unary();
            Vec3 va;
            if (a.kind == Value::Num) { Value r = make_num(op == '-' ? -a.n : a.n); r.is_int = a.is_int; return r; }
            if (as_vec(a, va)) return make_vec(op == '-' ? va * -1.0 : va);
            return fail();
        }
        return primary();
    }
    Value sequence(char close) {
        Value l;
        l.kind = Value::List;
        ws();
        if (eat(close)) return l;
        for (;;) {
            Value x = ternary();
            if (x.kind == Value::Fail) return fail();
            l.items.push_back(x);
            if (eat(',')) { if (eat(close)) return l; continue; }
            if (eat(close)) return l;
            return fail();
        }
    }
    Value primary() {
        ws();
        if (i_ >= s_.size()) return fail();
        char c = s_[i_];
        if (std::isdigit((unsigned char)c) || (c == '.' && i_ + 1 < s_.size() && std::isdigit((unsigned char)s_[i_ + 1]))) {
            size_t used = 0;
            double n = 0;
            try { n = std::stod(s_.substr(i_), &used); } catch (...) { return fail(); }
            bool integer = s_.substr(i_, used).find_first_of(".eExXoObB") == std::string::npos;
            i_ += used;
            Value r = make_num(n);
            r.is_int = integer;
            return r;
        }
        if (string_start(i_)) return strings();
        if (c == '[') { ++i_; return sequence(']'); }
        if (c == '(') {
            ++i_;
            Value l = sequence(')');
            if (l.kind == Value::List && l.items.size() == 1) return l.items[0];  // (expr)
            return l;
        }
        if (!std::isalpha((unsigned char)c) && c != '_') return fail();
        std::string name;
        while (i_ < s_.size() && (is_ident_char(s_[i_]) || s_[i_] == '.')) name += s_[i_++];
        ws();
        if (i_ < s_.size() && s_[i_] == '(' && (name == "str" || name == "format")) {  // str(3), format(2.5, ".1f")
            size_t close = match_bracket(s_, i_);
            if (close == std::string::npos) return fail();
            auto parts = split_args(s_.substr(i_ + 1, close - i_ - 1));
            i_ = close + 1;
            Value out;
            out.kind = Value::Str;
            double n = 0;
            if (name == "str" && parts.size() == 1) {
                Value x = eval(parts[0]);
                if (x.kind == Value::Str) return x;
                if (x.kind == Value::Num) n = x.n;
                else if (!number_of(parts[0], n)) return fail();
                out.s = x.kind == Value::Num && !x.is_int ? float_text(n) : typed_text(parts[0], n);
                return out;
            }
            if (name == "format" && parts.size() == 2) {
                Value fmt = eval(parts[1]);
                if (fmt.kind != Value::Str || !number_of(parts[0], n) || !format_number(n, fmt.s, out.s)) return fail();
                return out;
            }
            return fail();
        }
        if (i_ < s_.size() && s_[i_] == '(') {
            // np.array([...]) / array(...) / tuple(...) / list(...): just the wrapped sequence
            if (name != "np.array" && name != "numpy.array" && name != "array" && name != "tuple" && name != "list" && name != "reversed") return fail();
            ++i_;
            Value inner = ternary();
            if (!eat(')')) return fail();
            if (name == "list" && inner.kind == Value::Str) {  // list("abcde"): one string per character (UTF-8 aware)
                Value out;
                out.kind = Value::List;
                for (size_t k = 0; k < inner.s.size();) {
                    size_t len = 1;
                    unsigned char ch = (unsigned char)inner.s[k];
                    if (ch >= 0xF0) len = 4; else if (ch >= 0xE0) len = 3; else if (ch >= 0xC0) len = 2;
                    Value one;
                    one.kind = Value::Str;
                    one.s = inner.s.substr(k, len);
                    out.items.push_back(one);
                    k += len;
                }
                return out;
            }
            if (name == "reversed" && inner.kind == Value::List) std::reverse(inner.items.begin(), inner.items.end());
            if (name != "np.array" && name != "numpy.array" && name != "array" && inner.kind == Value::List) return inner;  // list([1, 2.0]): 1 stays an int
            Vec3 p;
            if (as_vec(inner, p)) return make_vec(p);
            return inner.kind == Value::List ? inner : fail();
        }
        if (name == "config" && i_ < s_.size() && s_[i_] == '[') {  // config["frame_width"]
            size_t close = match_bracket(s_, i_);
            Value key = close == std::string::npos ? fail() : eval(s_.substr(i_ + 1, close - i_ - 1));
            if (key.kind != Value::Str) return fail();
            i_ = close + 1;
            return named("config." + key.s);
        }
        return named(name);
    }
    // "..." / r"..." / f"...": how long the prefix is, or npos
    size_t string_start(size_t at) const {
        size_t n = 0;
        while (n < 2 && at + n < s_.size() && std::string("fFrR").find(s_[at + n]) != std::string::npos) ++n;
        return at + n < s_.size() && (s_[at + n] == '"' || s_[at + n] == '\'') ? n + 1 : 0;
    }
    // One or more string literals in a row ("a" f"{1}" "c" is one string in Python).
    Value strings() {
        Value all;
        all.kind = Value::Str;
        for (;;) {
            size_t n = string_start(i_);
            if (n == 0) return all;
            std::string prefix = s_.substr(i_, n - 1);
            Value one;
            if (prefix.find_first_of("fF") != std::string::npos) {
                size_t end = skip_string(s_, i_ + n - 1);
                std::string filled = fill_fstring(prefix, s_.substr(i_ + n - 1, end - (i_ + n - 1)), [](const std::string& e) { return e; });
                // a value is missing: fill_fstring gave the f-string back (f"...", rf"...") or a sum of pieces. Only a
                // plain string ("..." or r"...") is done; rf"..." also starts with r, and parsing it again would
                // fill it again, without end (a stack overflow)
                const size_t q = !filled.empty() && filled[0] == 'r' ? 1 : 0;
                if (filled.size() <= q || (filled[q] != '"' && filled[q] != '\'')) return fail();
                one = Expr(filled).parse();
                i_ = end;
            } else {
                i_ += n - 1;
                one = string_literal(!prefix.empty());
            }
            if (one.kind != Value::Str) return fail();
            all.s += one.s;
            ws();
        }
    }
    Value string_literal(bool raw = false) {
        char q = s_[i_];
        if (s_.compare(i_, 3, std::string(3, q)) == 0) return fail();  // triple-quoted: keep as raw Python
        Value v;
        v.kind = Value::Str;
        for (++i_; i_ < s_.size(); ++i_) {
            char c = s_[i_];
            if (c == q) { ++i_; return v; }
            if (c == '\\' && i_ + 1 < s_.size()) {
                char e = s_[++i_];
                if (raw) { v.s += c; v.s += e; }  // a raw string keeps the backslash (also before a quote)
                else if (e == 'n') v.s += '\n';
                else if (e == 'r') v.s += '\r';
                else if (e == 't') v.s += '\t';
                else if (e == '\\' || e == '"' || e == '\'') v.s += e;
                else if ((e == 'u' || e == 'U' || e == 'x') && i_ + (e == 'u' ? 4 : e == 'U' ? 8 : 2) < s_.size()) {  // "\u03BB"
                    size_t n = e == 'u' ? 4 : e == 'U' ? 8 : 2;
                    std::string hex = s_.substr(i_ + 1, n);
                    if (hex.find_first_not_of("0123456789abcdefABCDEF") != std::string::npos) { v.s += c; v.s += e; continue; }
                    unsigned long cp = std::strtoul(hex.c_str(), nullptr, 16);
                    i_ += n;
                    if (cp < 0x80) v.s += (char)cp;
                    else if (cp < 0x800) { v.s += (char)(0xC0 | (cp >> 6)); v.s += (char)(0x80 | (cp & 0x3F)); }
                    else if (cp < 0x10000) { v.s += (char)(0xE0 | (cp >> 12)); v.s += (char)(0x80 | ((cp >> 6) & 0x3F)); v.s += (char)(0x80 | (cp & 0x3F)); }
                    else { v.s += (char)(0xF0 | (cp >> 18)); v.s += (char)(0x80 | ((cp >> 12) & 0x3F)); v.s += (char)(0x80 | ((cp >> 6) & 0x3F)); v.s += (char)(0x80 | (cp & 0x3F)); }
                }
                else { v.s += c; v.s += e; }  // Python keeps unknown escapes: "\pi" is \pi
            } else {
                v.s += c;
            }
        }
        return fail();
    }
    static Value named(const std::string& name) {
        static const std::map<std::string, Vec3> vecs = {
            {"ORIGIN", ORIGIN}, {"UP", UP}, {"DOWN", DOWN}, {"LEFT", LEFT}, {"RIGHT", RIGHT}, {"UL", UL}, {"UR", UR},
            {"DL", DL}, {"DR", DR}, {"IN", IN}, {"OUT", OUT}, {"X_AXIS", RIGHT}, {"Y_AXIS", UP}, {"Z_AXIS", OUT}};
        static const std::map<std::string, double> nums = {
            {"PI", PI}, {"TAU", TAU}, {"DEGREES", DEGREES}, {"np.pi", PI}, {"math.pi", PI}, {"pi", PI},
            {"SMALL_BUFF", 0.1}, {"MED_SMALL_BUFF", 0.25}, {"MED_LARGE_BUFF", 0.5}, {"LARGE_BUFF", 1.0},
            {"DEFAULT_STROKE_WIDTH", 4.0}, {"DEFAULT_FONT_SIZE", 48.0}, {"DEFAULT_DOT_RADIUS", 0.08},
            {"DEFAULT_SMALL_DOT_RADIUS", 0.04}, {"DEFAULT_DASH_LENGTH", 0.05}, {"DEFAULT_ARROW_TIP_LENGTH", 0.35},
            {"DEFAULT_MOBJECT_TO_EDGE_BUFFER", 0.5}, {"DEFAULT_MOBJECT_TO_MOBJECT_BUFFER", 0.25}, {"DEFAULT_WAIT_TIME", 1.0},
            {"DEFAULT_POINTWISE_FUNCTION_RUN_TIME", 3.0}, {"SCALE_FACTOR_PER_FONT_POINT", 1.0 / 960}, {"DEFAULT_POINT_DENSITY_2D", 25},
            {"DEFAULT_POINT_DENSITY_1D", 10}, {"DEFAULT_POINT_DENSITY_1D_CURVE", 10}, {"START_X", 30}, {"START_Y", 20}};
        if (auto it = vecs.find(name); it != vecs.end()) return make_vec(it->second);
        if (auto it = nums.find(name); it != nums.end()) return make_num(it->second);
        if (name.compare(0, 7, "config.") == 0) {  // what a script reads from config (utils.py: top, bottom, left_side, right_side)
            const std::string key = name.substr(7);
            const double fx = frame_x_radius(), fy = frame_y_radius();
            if (key == "frame_width") return make_num(2 * fx);
            if (key == "frame_height") return make_num(2 * fy);
            if (key == "frame_x_radius") return make_num(fx);
            if (key == "frame_y_radius") return make_num(fy);
            if (key == "top") return make_vec(UP * fy);
            if (key == "bottom") return make_vec(DOWN * fy);
            if (key == "left_side") return make_vec(LEFT * fx);
            if (key == "right_side") return make_vec(RIGHT * fx);
        }
        Value v;
        if (name == "True" || name == "False") { v.kind = Value::Bool; v.b = name == "True"; return v; }
        if (name == "None") { v.kind = Value::None; return v; }
        v.kind = Value::Ident;
        v.s = name;
        return v;
    }
};

std::string fill_fstring(const std::string& prefix, const std::string& lit, const std::function<std::string(const std::string&)>& value);
Value eval(const std::string& text) {
    size_t a = text.find_first_not_of(" \t\n");
    if (a != std::string::npos && a + 2 < text.size() && (text[a] == 'f' || text[a] == 'F') && (text[a + 1] == '"' || text[a + 1] == '\'')) {
        std::string t = trim(text);  // f"{x:.2f} cycles" with numbers in the braces is a string
        if (skip_string(t, 1) == t.size()) {
            std::string filled = fill_fstring("f", t.substr(1), [](const std::string& e) { return e; });
            if (!filled.empty() && filled[0] != 'f') return Expr(filled).parse();
        }
    }
    return Expr(text).parse();
}

json vec_json(const Vec3& p) { return json::array({p.x, p.y, p.z}); }

// Hex string for a colour expression (name, "#hex" or "NAME" string), or "" if it is not one.
// from manim.utils.color.XKCD import AVOCADO, from manim.utils.color import XKCD as X, from manim.utils.color.X11 import *
thread_local std::map<std::string, std::pair<std::string, std::string>> t_palette_names;  // AVOCADO -> (XKCD, AVOCADO)
thread_local std::map<std::string, std::string> t_palette_ns_alias;                        // X -> XKCD
thread_local std::vector<std::string> t_palette_star;

std::string color_value(const Value& v) {
    std::string s = v.kind == Value::Ident || v.kind == Value::Str ? v.s : "";
    if (s.empty()) return "";
    if (s[0] == '#') return s;
    if (v.kind == Value::Str && s.size() > 2 && s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) return "#" + s.substr(2);
    if (starts_with(s, "ManimColor.")) return "";
    for (auto& [name, hex] : named_colors())
        if (name == s) return hex;
    if (v.kind == Value::Ident) {  // XKCD.AQUA, X11.ALICEBLUE, or a name imported from one of the palette modules
        std::string hex, ns = s.substr(0, s.find('.')), name = s.find('.') == std::string::npos ? "" : s.substr(s.find('.') + 1);
        auto alias = t_palette_ns_alias.find(ns);
        if (alias != t_palette_ns_alias.end()) ns = alias->second;
        if (!name.empty() && lookup_palette_color(ns, name, hex)) return hex;
        auto imported = t_palette_names.find(s);
        if (imported != t_palette_names.end() && lookup_palette_color(imported->second.first, imported->second.second, hex)) return hex;
        for (auto& star : t_palette_star)
            if (lookup_palette_color(star, s, hex)) return hex;
    }
    Color c;  // Manim looks a string up as name.upper(): "red" is RED
    if (v.kind == Value::Str && lookup_named_color(s, c)) return c.to_hex();
    return "";
}

// What the importer knows while it reads a script: its objects, and how to make one from a constructor that is
// written inside another call (VGroup(Circle(), Square())).
struct ImportHooks {
    std::function<bool(const std::string& id)> is_object;
    std::function<std::string(const std::string& id)> object_type;  // "Graph", "Variable"...: the parts only some classes have
    std::function<bool(const std::string& expr, std::string& id)> inline_object;
};
thread_local ImportHooks* t_hooks = nullptr;
thread_local const ObjectTypes* t_object_types = nullptr;
// TexTemplate variables of the script (tpl = TexTemplate(); tpl.add_to_preamble(...)): a template is stored by value and written
// as an inline TexTemplate(...) expression wherever tex_template=tpl is used. config.tex_template is the default of later objects.
thread_local std::map<std::string, mc::TexTemplate> t_templates;
thread_local std::string t_default_template;
// Square.set_default(fill_opacity=0.5): the keyword defaults of a class for every object made after it (Mobject.set_default)
thread_local std::map<std::string, std::vector<std::pair<std::string, std::string>>> t_class_defaults;
// The ones that change cls: its own and those of the classes it is made from
std::vector<std::pair<std::string, std::string>> class_defaults(const std::string& cls) {
    std::vector<std::pair<std::string, std::string>> out;
    if (t_class_defaults.empty()) return out;
    if (auto own = t_class_defaults.find(cls); own != t_class_defaults.end()) out = own->second;
    for (auto& [base, handed] : default_bases(cls))
        if (auto of = t_class_defaults.find(base); of != t_class_defaults.end())
            for (auto& kv : of->second)
                if (!handed.count(kv.first) && std::none_of(out.begin(), out.end(), [&](auto& a) { return a.first == kv.first; })) out.push_back(kv);
    return out;
}

bool is_accessor_name(const std::string& name) {  // methods of Manim that are read elsewhere (accessor_call, live_value): not typos
    static const std::set<std::string> names = {"get_rows", "get_columns", "get_entries", "get_entries_without_labels", "get_horizontal_lines",
                                                "get_vertical_lines", "get_row_labels", "get_col_labels", "get_labels", "get_brackets", "get_mob_matrix",
                                                "get_center", "get_right", "get_left", "get_top", "get_bottom", "get_corner", "get_edge_center", "get_critical_point",
                                                "get_boundary_point", "get_start", "get_end", "get_start_and_end", "get_midpoint", "get_vertices", "get_anchors",
                                                "get_points", "get_all_points", "get_x", "get_y", "get_z", "get_unit_vector", "get_angle", "get_length", "get_color",
                                                "get_fill_color", "get_stroke_color", "get_value", "get_tip"};
    return names.count(name) > 0;
}

// ".submobjects" of any object, followed by an index or by nothing: the members without the mobject itself (g[0] counts it)
bool submobjects_at(const std::string& t, size_t i) { return t.compare(i, 12, ".submobjects") == 0 && (i + 12 == t.size() || t[i + 12] == '['); }

// ".get_rows()", ".get_entries((2, 2))": the accessors of a Matrix or Table that return a part of it. `end` is the index
// after the closing bracket.
bool accessor_call(const std::string& t, size_t i, const std::string& type, size_t& end) {
    // TipableVMobject.get_tip() / get_tips(): the tips themselves (arc.py:245-268), on any line or arc
    for (const char* m : {".get_tips()", ".get_tip()"})  // (Brace.get_tip() is a point)
        if (type.find("Brace") == std::string::npos && t.compare(i, std::strlen(m), m) == 0) { end = i + std::strlen(m); return true; }
    bool matrix = type.find("Matrix") != std::string::npos || type == "coordinate_label", table = type.size() >= 5 && type.compare(type.size() - 5, 5, "Table") == 0;
    if (!matrix && !table) return false;
    if (i >= t.size() || t[i] != '.') return false;
    size_t e = i + 1;
    while (e < t.size() && (std::isalnum((unsigned char)t[e]) || t[e] == '_')) ++e;
    std::string name = t.substr(i + 1, e - i - 1);
    static const std::set<std::string> both = {"get_rows", "get_columns", "get_entries"};
    static const std::set<std::string> only_matrix = {"get_brackets", "get_mob_matrix"};
    // the attributes behind the accessors: m.mob_matrix[0][1], m.elements, m.brackets, t.mob_table, t.horizontal_lines
    static const std::set<std::string> matrix_attrs = {"mob_matrix", "elements", "brackets"};
    static const std::set<std::string> table_attrs = {"mob_table", "elements", "elements_without_labels", "horizontal_lines", "vertical_lines"};
    if ((e >= t.size() || t[e] != '(') && ((matrix && matrix_attrs.count(name)) || (table && table_attrs.count(name)))) { end = e; return true; }
    static const std::set<std::string> only_table = {"get_entries_without_labels", "get_horizontal_lines", "get_vertical_lines",
                                                     "get_row_labels", "get_col_labels", "get_labels"};
    if (!both.count(name) && !(matrix && only_matrix.count(name)) && !(table && only_table.count(name))) return false;
    if (e >= t.size() || t[e] != '(') return false;
    int d = 0;
    for (size_t k = e; k < t.size(); ++k) {
        if (t[k] == '(') ++d;
        else if (t[k] == ')' && --d == 0) { end = k + 1; return true; }
    }
    return false;
}

// "t[0]", "g[1][2:]", "ax.x_axis", "sq.target" (or a plain name): `base` receives the leading name.
bool is_object_ref(const std::string& text, std::string* base = nullptr) {
    std::string t = trim(text);
    size_t i = 0;
    while (i < t.size() && is_ident_char(t[i])) ++i;
    if (i == 0 || std::isdigit((unsigned char)t[0])) return false;
    if (base) *base = t.substr(0, i);
    if (t_hooks && t_hooks->is_object && !t_hooks->is_object(t.substr(0, i))) return false;
    while (i < t.size()) {
        if (t[i] == '[') {
            size_t close = t.find(']', i);
            if (close == std::string::npos) return false;
            // an index or slice; a Graph's vertex or edge key: g["a"], g[(1, 2)]
            size_t first = t.find_first_not_of(' ', i + 1);
            bool graph_key = first != std::string::npos && first < close && (t[first] == '"' || t[first] == '\'' || t[first] == '(');
            if (!graph_key)
                for (size_t k = i + 1; k < close; ++k) if (!std::isdigit((unsigned char)t[k]) && t[k] != '-' && t[k] != ':' && t[k] != ' ') return false;
            i = close + 1;
        } else if (t[i] == '.') {
            bool ok = false;
            std::string type = t_hooks && t_hooks->object_type ? t_hooks->object_type(t.substr(0, t.find_first_of("[."))) :
                               t_object_types ? t_object_types->of(t.substr(0, t.find_first_of("[."))) : "";
            size_t acc_end = 0;
            if (accessor_call(t, i, type, acc_end)) { i = acc_end; continue; }
            if (submobjects_at(t, i)) { i += 12; continue; }
            if ((type == "Rectangle" || type == "Square" || type == "RoundedRectangle" || type == "SurroundingRectangle" || type == "BackgroundRectangle") && t.compare(i, 11, ".grid_lines") == 0 && (i + 11 == t.size() || !is_ident_char(t[i + 11]))) {
                i += 11;  // Rectangle.grid_lines
                continue;
            }
            {   // parts that are attributes in Manim: a.tip / a.start_tip, line.label (LabeledLine, LabeledArrow, LabeledPolygram),
                // label.background_rect / .rendered_label / .frame (Label, also after .label), mob.background_rectangle
                auto word = [&](const std::string& m) { return t.compare(i, m.size(), m) == 0 && (i + m.size() == t.size() || !is_ident_char(t[i + m.size()])); };
                auto ends = [&](const char* m) { size_t n = std::strlen(m); return i >= n && t.compare(i - n, n, m) == 0; };
                bool labeled = type == "LabeledLine" || type == "LabeledArrow" || type == "LabeledPolygram";
                bool line_like = type != "NumberLine" && type != "UnitInterval" && !ends("_axis") && !ends("_axis()");
                size_t n = 0;
                if (labeled && word(".label")) n = 6;
                if (!n && (type == "BraceLabel" || type == "BraceText")) for (auto m : {".brace", ".label"}) if (!n && word(m)) n = 6;  // BraceLabel.brace / .label
                if (!n && (type == "Label" || (labeled && ends(".label"))))
                    for (auto m : {".background_rect", ".rendered_label", ".frame"}) if (!n && word(m)) n = std::string(m).size();
                if (!n && word(".background_rectangle")) n = 21;
                if (!n && line_like && !type.empty()) for (auto m : {".start_tip", ".tip"}) if (!n && word(m)) n = std::string(m).size();
                if (n) { i += n; continue; }
            }
            {   // Text.chars, Code.code_lines / line_numbers / background, Title.underline, MathTex.get_part_by_tex("..")
                auto word = [&](const std::string& m) { return t.compare(i, m.size(), m) == 0 && (i + m.size() == t.size() || !is_ident_char(t[i + m.size()])); };
                bool is_text = type == "Text" || type == "MarkupText" || type == "Paragraph";
                bool is_tex = type == "MathTex" || type == "Tex" || type == "Title" || type == "BulletedList";
                if (is_text && word(".chars")) { i += 6; continue; }
                if (type == "SVGMobject" && word(".id_to_vgroup_dict") && i + 18 < t.size() && t[i + 18] == '[') { i += 18; continue; }
                if (type == "Paragraph" && word(".lines_text")) { i += 11; continue; }
                if (type == "Paragraph" && word(".lines_chars")) { i += 12; continue; }
                if (type == "Code") {
                    size_t n = 0;
                    for (auto m : {".code_lines", ".line_numbers", ".background"}) if (!n && word(m)) n = std::string(m).size();
                    if (n) { i += n; continue; }
                }
                if (type == "Title" && word(".underline")) { i += 10; continue; }
                if (is_tex && t.compare(i, 17, ".get_part_by_tex(") == 0) {
                    size_t close = match_bracket(t, i + 16);
                    if (close != std::string::npos) { i = close + 1; continue; }
                }
            }
            bool graph = type == "Graph" || type == "DiGraph", variable = type == "Variable";
            bool polyhedron = type == "Polyhedron" || type == "Tetrahedron" || type == "Octahedron" || type == "Icosahedron" || type == "Dodecahedron" ||
                              type == "ConvexHull3D";
            for (auto m : {".bars", ".horizontal_parts", ".vertical_parts", ".title", ".stream_lines"}) {  // BarChart.bars, SampleSpace's divisions and title
                size_t n = std::string(m).size();
                bool mine = type == (m[1] == 'b' ? "BarChart" : m[1] == 's' ? "StreamLines" : "SampleSpace");
                if (mine && t.compare(i, n, m) == 0 && (i + n == t.size() || !is_ident_char(t[i + n]))) { i += n; ok = true; break; }
            }
            if (ok) continue;
            for (auto m : {".x_axis", ".y_axis", ".z_axis", ".target", ".saved_state", ".display_frame", ".vertices", ".edges", ".tracker", ".value", ".label", ".faces", ".graph"}) {
                size_t n = std::string(m).size();
                bool graph_member = m[1] == 'v' && m[2] == 'e' || m[1] == 'e';
                bool var_member = m[1] == 't' && m[2] == 'r' || m[1] == 'v' && m[2] == 'a' || m[1] == 'l';
                bool poly_member = m[1] == 'f' || m[1] == 'g';  // Polyhedron.faces, Polyhedron.graph
                if ((graph_member && !graph) || (var_member && !variable) || (poly_member && !polyhedron)) continue;
                if (t.compare(i, n, m) == 0 && (i + n == t.size() || !is_ident_char(t[i + n]))) { i += n; ok = true; break; }
            }
            if (!ok) {   // coordinate systems: ax.get_x_axis(), ax.get_axes(), ax.axes, plane.background_lines; number lines: nl.ticks, nl.numbers, nl.labels, nl.tip
                // (a part of an axis is one too: ax.x_axis.numbers)
                auto word = [&](const std::string& m) { return t.compare(i, m.size(), m) == 0 && (i + m.size() == t.size() || !is_ident_char(t[i + m.size()])); };
                bool system = type == "Axes" || type == "ThreeDAxes" || type == "NumberPlane" || type == "ComplexPlane" || type == "PolarPlane";
                bool plane = type == "NumberPlane" || type == "ComplexPlane";
                bool line = type == "NumberLine" || type == "UnitInterval";
                auto ends = [&](const char* m) { size_t n = std::strlen(m); return i >= n && t.compare(i - n, n, m) == 0; };
                bool after_axis = false;
                for (auto m : {".x_axis", ".y_axis", ".z_axis", ".get_x_axis()", ".get_y_axis()", ".get_z_axis()", ".get_axis(0)", ".get_axis(1)", ".get_axis(2)", ".axes[0]", ".axes[1]", ".axes[2]", ".get_axes()[0]", ".get_axes()[1]"}) after_axis = after_axis || ends(m);
                size_t n = 0;
                if (system)
                    for (auto m : {".get_x_axis()", ".get_y_axis()", ".get_z_axis()", ".get_axes()", ".axes", ".get_axis(0)", ".get_axis(1)", ".get_axis(2)"}) if (!n && word(m)) n = std::string(m).size();
                if (plane)
                    for (auto m : {".background_lines", ".faded_lines", ".x_lines", ".y_lines"}) if (!n && word(m)) n = std::string(m).size();
                if (line || after_axis)
                    for (auto m : {".ticks", ".numbers", ".labels", ".tip", ".get_tick_marks()"}) if (!n && word(m)) n = std::string(m).size();
                for (auto m : {".start_tip", ".tip"}) if (!n && word(m)) n = std::string(m).size();  // arrow.tip, line.start_tip (assign_tip_attr)
                if (type == "get_secant_slope_group")
                    for (auto m : {".dx_line", ".df_line", ".dx_label", ".df_label", ".secant_line"}) if (!n && word(m)) n = std::string(m).size();
                if (type == "get_graph_label" && word(".dot")) n = 4;
                if (system && word(".coordinate_labels")) n = 18;
                if (n) { i += n; continue; }
            }
            if (!ok) return false;
        } else return false;
    }
    return true;
}

// ax @ (1, 2) is ax.c2p(1, 2), nl @ 4 is nl.n2p(4), p @ ax is ax.p2c(p), p @ nl is nl.p2n(p) (the __matmul__ / __rmatmul__ of
// CoordinateSystem and NumberLine). Only when the object is known; anything else is left as it is.
std::string rewrite_matmul(const std::string& s) {
    if (s.find('@') == std::string::npos || !t_hooks || !t_hooks->is_object) return s;
    auto base_of = [](const std::string& t) { return t.substr(0, t.find_first_of("[.")); };
    auto is_obj = [&](const std::string& t) { return !t.empty() && t.find('(') == std::string::npos && is_ident_char(t[0]) && !std::isdigit((unsigned char)t[0]) && t_hooks->is_object(base_of(t)); };
    auto is_line = [&](const std::string& t) {
        if (!t_hooks->object_type) return false;
        std::string ty = t_hooks->object_type(base_of(t));
        return ty == "NumberLine" || ty == "UnitInterval";
    };
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '"' || s[i] == '\'') { i = skip_string(s, i) - 1; continue; }
        if (s[i] != '@' || (i + 1 < s.size() && s[i + 1] == '=')) continue;
        size_t le = i;  // the left operand: names, dots and bracket groups before the @
        while (le > 0 && s[le - 1] == ' ') --le;
        size_t ls = le;
        while (ls > 0) {
            char c = s[ls - 1];
            if (is_ident_char(c) || c == '.') { --ls; continue; }
            if (c == ')' || c == ']') {
                int depth = 0;
                size_t k = ls;
                while (k > 0) {
                    char d = s[--k];
                    if (d == ')' || d == ']') ++depth;
                    else if (d == '(' || d == '[') { if (--depth == 0) break; }
                }
                if (depth != 0) { ls = le; break; }
                ls = k;
                continue;
            }
            break;
        }
        size_t rs = i + 1;
        while (rs < s.size() && s[rs] == ' ') ++rs;
        size_t re = rs;
        if (re < s.size() && s[re] == '-') ++re;
        while (re < s.size()) {
            char c = s[re];
            if (is_ident_char(c) || c == '.') { ++re; continue; }
            if (c == '(' || c == '[') {
                size_t close = match_bracket(s, re);
                if (close == std::string::npos) { re = rs; break; }
                re = close + 1;
                continue;
            }
            break;
        }
        if (ls >= le || re <= rs) continue;
        std::string L = s.substr(ls, le - ls), R = trim(s.substr(rs, re - rs)), repl;
        bool bracketed = (R[0] == '(' || R[0] == '[') && match_bracket(R, 0) == R.size() - 1;
        if (is_obj(L) && !is_line(L) && bracketed) repl = L + ".c2p(" + R.substr(1, R.size() - 2) + ")";
        else if (is_obj(L) && is_line(L) && !bracketed && !is_obj(R)) repl = L + ".n2p(" + R + ")";
        else if (is_obj(R) && !is_obj(L)) repl = R + (is_line(R) ? ".p2n(" : ".p2c(") + L + ")";
        else continue;
        return rewrite_matmul(s.substr(0, ls) + repl + s.substr(re));
    }
    return s;
}

// An expression that reads the scene: it mentions `object.` for an object of the script (ax.c2p(1, 2), dot.get_center() + UP).
bool looks_live(const std::string& text) {
    if (!t_hooks || !t_hooks->is_object) return false;
    for (size_t i = 0; i < text.size();) {
        if (text[i] == '"' || text[i] == '\'') { i = skip_string(text, i); continue; }
        if (!is_ident_char(text[i]) || std::isdigit((unsigned char)text[i]) || (i > 0 && (is_ident_char(text[i - 1]) || text[i - 1] == '.'))) { ++i; continue; }
        size_t e = i;
        while (e < text.size() && is_ident_char(text[e])) ++e;
        if (e < text.size() && (text[e] == '.' || text[e] == '[') && t_hooks->is_object(text.substr(i, e - i))) return true;
        i = e;
    }
    return false;
}

bool number_of(const std::string& text, double& out);
// v[(0+1)%3], v[0+1] of an unrolled loop: an index that is plain integer arithmetic is worked out (the engine reads only numbers there)
std::string fold_indices(const std::string& text) {
    std::string out;
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '"' || text[i] == '\'') { size_t e = skip_string(text, i); out += text.substr(i, e - i); i = e - 1; continue; }
        size_t close = text[i] == '[' && i > 0 && (is_ident_char(text[i - 1]) || text[i - 1] == ')' || text[i - 1] == ']') ? text.find(']', i) : std::string::npos;
        std::string inner = close == std::string::npos ? "" : text.substr(i + 1, close - i - 1);
        double n = 0;
        if (!inner.empty() && inner.find_first_not_of("0123456789+-*/%() ") == std::string::npos && (inner.find_first_of("+*/%(") != std::string::npos || inner.find('-', inner.find_first_not_of(" -")) != std::string::npos) &&
            number_of(inner, n) && n == std::floor(n)) {
            out += "[" + std::to_string((long long)n) + "]";
            i = close;
        } else out += text[i];
    }
    return out;
}

json live_json(const std::string& text) { return json{{"py", fold_indices(trim(text))}}; }

// An object given where one is expected: its name, a part of it (t[0]) or a constructor (Circle(radius=2)).
bool object_argument(const std::string& text, json& out) {
    std::string t = trim(text);
    if (is_object_ref(t)) { out = t; return true; }
    if (size_t k = t.rfind(".get_tip()"); k != std::string::npos && k + 10 == t.size() && t_hooks && t_hooks->object_type &&
                                          t_hooks->object_type(t.substr(0, t.find_first_of("[."))).find("Brace") != std::string::npos) return false;  // Brace.get_tip() is a point
    std::string id;
    if (t_hooks && t_hooks->inline_object && t_hooks->inline_object(t, id)) { out = id; return true; }
    return false;
}

// The value of an expression of numbers that the plain reader above does not know: i % 2 == 0, 2 ** 3, np.sin(0.5).
// `text` as a formula ("lambda _unused: <text>"), or null when it is not one.
// A text that does not parse is remembered, and the parser is not asked about it again: whether a text parses depends
// on the text and nothing else, and the importer asks about the same texts over and over (a loop of a script that
// computes is written out step by step, 600 times the same lines). The parser says no by throwing through a dozen
// nested calls, which is slow everywhere and very slow on macOS (each of those calls costs a search through the
// system's libraries): for a script with such a loop that was two thirds of the time of reading it.
// What the formula gives when it is called is not remembered, only that the text is not a formula.
std::unique_ptr<Lambda> formula_of(const std::string& text) {
    static thread_local std::unordered_set<std::string> not_a_formula;
    const bool keep = text.size() <= 512;  // (a long text is a table of numbers: one of a kind)
    if (keep && not_a_formula.count(text)) return nullptr;
    try {
        return std::make_unique<Lambda>("lambda _unused: " + text);
    } catch (std::exception&) {
        if (keep) {
            if (not_a_formula.size() > 200000) not_a_formula.clear();
            not_a_formula.insert(text);
        }
        return nullptr;
    }
}

static bool color_number(const std::string& text, double& out);
static bool color_vector(const std::string& text, Vec3& out);
bool number_of(const std::string& text, double& out) {
    Value v = eval(text);
    if (v.kind == Value::Num) { out = v.n; return true; }
    if (v.kind == Value::Bool) { out = v.b ? 1 : 0; return true; }
    if (v.kind != Value::Fail) return false;
    auto f = formula_of(text);
    try {
        if (f) {
            ExprValue r = f->call({ExprValue()});
            if (!(r.is_vec || r.is_complex || !std::isfinite(r.num()))) { out = r.num(); return true; }
        }
    } catch (std::exception&) {}
    return color_number(text, out);
}
bool vector_of(const std::string& text, Vec3& out) {
    Value v = eval(text);
    if (as_vec(v, out)) return true;
    if (v.kind != Value::Fail) return false;
    {   // a list of points is not a point: [[2 * math.cos(0), 0, 0], [0, 2, 0], ...]
        std::string t = trim(text);
        if (t.size() >= 2 && (t[0] == '[' || t[0] == '(') && match_bracket(t, 0) == t.size() - 1) {
            auto items = split_args(t.substr(1, t.size() - 2));
            const bool brackets_only = t[0] == '(' && items.size() == 1 && trim(items[0]).size() + 2 == t.size();  // (a + b), not (a,)
            if (brackets_only) return vector_of(t.substr(1, t.size() - 2), out);  // (UP * 2 + ...): only brackets
            if (items.size() < 2 || items.size() > 3) return false;
            for (auto& item : items) {
                std::string x = trim(item);
                if (!x.empty() && (x[0] == '[' || x[0] == '(') && match_bracket(x, 0) == x.size() - 1 && split_args(x.substr(1, x.size() - 2)).size() > 1) return false;
            }
        }
    }
    auto f = formula_of(text);
    if (!f) return color_vector(text, out);
    try {
        ExprValue r = f->call({ExprValue()});
        if (!r.is_vec) return color_vector(text, out);
        out = r.v;
        return std::isfinite(out.x) && std::isfinite(out.y) && std::isfinite(out.z);
    } catch (std::exception&) { return color_vector(text, out); }
}
std::string exact_text(double v) {  // the shortest text that gives this very number again (times: the count of frames hangs on the last digit)
    char buf[40];
    for (int digits = 12; digits <= 17; ++digits) { std::snprintf(buf, sizeof buf, "%.*g", digits, v); if (std::strtod(buf, nullptr) == v) break; }
    return buf;
}
std::string number_text(double v) {
    char buf[40];
    if (std::abs(v - std::round(v)) < 1e-12 && std::abs(v) < 1e15) { std::snprintf(buf, sizeof buf, "%lld", (long long)std::llround(v)); return buf; }
    return exact_text(v);
}

// repr() of a Python float: the fewest digits that give it back, 1.0, 0.30000000000000004, 1e-05
static std::string real_text(double v) {
    if (v == 0 || !std::isfinite(v)) return v == 0 ? "0.0" : number_text(v);
    char buf[48];
    int digits = 1;
    for (; digits < 17; ++digits) { std::snprintf(buf, sizeof buf, "%.*e", digits - 1, v); if (std::strtod(buf, nullptr) == v) break; }
    const int exponent = std::atoi(std::strchr(buf, 'e') + 1);
    if (exponent < -4 || exponent >= 16) { std::snprintf(buf, sizeof buf, "%.*g", digits, v); return buf; }
    std::snprintf(buf, sizeof buf, "%.*f", std::max(1, digits - 1 - exponent), v);
    return buf;
}
static bool float_typed(const std::string& text);
// The value n of a number expression, as str() writes it
static std::string typed_text(const std::string& text, double n) { return float_typed(text) ? real_text(n) : number_text(n); }

// A float as Python's str() writes it: the shortest text that reads back as the same number, with ".0" for a whole one.
std::string float_text(double v) { return real_text(v); }

// A number as an f-string writes it: ".2f", "d", ",", ",.1f" (False for the formats this does not know).
bool format_number(double n, std::string fmt, std::string& done) {
    char buf[80];
    size_t comma = fmt.find(',');
    if (comma != std::string::npos) fmt.erase(comma, 1);
    if (fmt.empty()) done = number_text(n);
    else if (fmt == "d") { std::snprintf(buf, sizeof buf, "%lld", (long long)std::llround(n)); done = buf; }
    else if (fmt.size() <= 8 && std::string("fgeFGE").find(fmt.back()) != std::string::npos && fmt.find_first_not_of("0123456789.+fgeFGE") == std::string::npos) {
        std::snprintf(buf, sizeof buf, ("%" + fmt).c_str(), n);
        done = buf;
    } else return false;
    if (comma != std::string::npos) {  // 1,234,567.5
        size_t from = done.find_first_of("0123456789"), to = done.find_first_not_of("0123456789", from);
        if (to == std::string::npos) to = done.size();
        if (from != std::string::npos) for (size_t k = to; k > from + 3; k -= 3) done.insert(k - 3, ",");
    }
    return true;
}

// The contents of a string as they are written between quotes.
static std::string escaped(const std::string& s, char q) {
    std::string out;
    for (char c : s) {
        if (c == '\\' || c == q) { out += '\\'; out += c; }
        else if (c == '\n') out += "\\n";
        else if (c == '\t') out += "\\t";
        else out += c;
    }
    return out;
}

// f"x = {x:.2f}": the string when every {} is a value; otherwise an f-string again, with what `value` knows put in.
// When what is put in has quotes of its own (a string chosen by a condition), the pieces are joined with + instead:
// ("x = " + str("a" if c else "b")).
std::string fill_fstring(const std::string& prefix, const std::string& lit, const std::function<std::string(const std::string&)>& value) {
    char q = lit[0];
    if (lit.size() < 2 || lit.compare(0, 3, std::string(3, q)) == 0) return prefix + lit;
    bool raw = prefix.find_first_of("rR") != std::string::npos, complete = true, quoted = false;
    std::string body = lit.substr(1, lit.size() - 2), plain, kept;
    std::vector<std::pair<bool, std::string>> pieces;  // text (as written) / expression
    auto text = [&](const std::string& t) {
        plain += t;
        if (pieces.empty() || pieces.back().first) pieces.push_back({false, ""});
        pieces.back().second += t;
        for (char c : t) { kept += c; if (c == '{' || c == '}') kept += c; }
    };
    for (size_t i = 0; i < body.size(); ++i) {
        char c = body[i];
        if ((c == '{' || c == '}') && i + 1 < body.size() && body[i + 1] == c) { text(std::string(1, c)); ++i; continue; }
        if (c != '{') { text(std::string(1, c)); continue; }
        size_t close = body.find('}', i);
        if (close == std::string::npos) return prefix + lit;
        std::string expr = body.substr(i + 1, close - i - 1), fmt;
        int depth = 0;
        for (size_t k = 0; k < expr.size(); ++k) {
            if (expr[k] == '(' || expr[k] == '[') ++depth;
            else if (expr[k] == ')' || expr[k] == ']') --depth;
            else if (expr[k] == ':' && depth == 0) { fmt = expr.substr(k + 1); expr = expr.substr(0, k); break; }
        }
        std::string e = value(expr), done;
        if (trim(e) == "manim.__version__") e = "\"0.22.1\"";  // the Manim this engine follows (data/manim_api.json)
        bool ok = false;
        double n;
        char buf[80];
        if (e.size() >= 2 && (e[0] == '"' || e[0] == '\'') && skip_string(e, 0) == e.size() && fmt.empty()) { done = e.substr(1, e.size() - 2); ok = true; }
        else if (number_of(e, n)) {
            Value v = fmt.empty() ? eval(e) : Value();  // f"{i}" of a float (1.0, 3 / 1, an item of np.linspace) keeps its ".0"
            if (v.kind == Value::Num && !v.is_int) { done = float_text(v.n); ok = true; }
            else ok = fmt.empty() ? (done = typed_text(e, n), true) : format_number(n, fmt, done);
        } else if (fmt.empty() && e.find_first_of("\"'") != std::string::npos) {  // a string that has to be worked out
            Value v = eval(e);
            if (v.kind == Value::Str) { done = escaped(v.s, q); ok = true; }
        }
        (void)buf;
        if (ok) text(done);
        else {
            complete = false;
            kept += "{" + e + (fmt.empty() ? "" : ":" + fmt) + "}";
            if (e.find_first_of("\"'") != std::string::npos) quoted = true;
            pieces.push_back({true, fmt.empty() ? "str(" + e + ")" : "format(" + e + ", \"" + fmt + "\")"});
        }
        i = close;
    }
    if (complete) return std::string(raw ? "r" : "") + q + plain + q;
    if (!quoted) return prefix + q + kept + q;
    std::string joined;
    for (auto& [is_expr, t] : pieces) {
        if (!is_expr && t.empty()) continue;
        joined += (joined.empty() ? "" : " + ") + (is_expr ? t : std::string(raw ? "r" : "") + q + t + q);
    }
    return "(" + joined + ")";
}

// Converts one argument to the JSON the project stores for this parameter. Returns false when
// the expression is not a plain value of the right kind (the caller then keeps it as raw Python).
bool read_call(const std::string& s, size_t& pos, std::string& name, std::string& args);
// Whether a number expression is a float in Python (1 - 3/10, PI, 2.0 * k) and not an int (3, int(255 * 0.5), 7 // 2):
// a colour of three floats is read as 0..1, any other as 0..255
static bool float_typed(const std::string& text) {
    std::string t = trim(text);
    while (t.size() > 1 && t[0] == '(' && match_bracket(t, 0) == t.size() - 1) t = trim(t.substr(1, t.size() - 2));
    if (t.empty()) return false;
    std::vector<std::string> operands;
    std::string cur;
    for (size_t i = 0; i < t.size();) {
        if (t[i] == '(' || t[i] == '[') { size_t e = match_bracket(t, i); if (e == std::string::npos) return false; cur += t.substr(i, e - i + 1); i = e + 1; continue; }
        if (t[i] == '/' && (i + 1 >= t.size() || t[i + 1] != '/')) return true;
        bool exponent = (t[i] == '-' || t[i] == '+') && i > 1 && (t[i - 1] == 'e' || t[i - 1] == 'E') && std::isdigit((unsigned char)trim(cur + "0")[0]);  // 1e-3
        if (std::strchr("+-*/%", t[i]) && !exponent) { operands.push_back(cur); cur.clear(); i += t[i] == '/' ? 2 : 1; continue; }
        cur += t[i++];
    }
    if (!operands.empty()) {
        operands.push_back(cur);
        for (auto& o : operands) if (float_typed(o)) return true;
        return false;
    }
    if (std::isdigit((unsigned char)t[0]) || t[0] == '.') return t.compare(0, 2, "0x") != 0 && t.find_first_of(".eE") != std::string::npos;
    size_t open = t.find('(');
    if (open != std::string::npos && t.back() == ')') {
        std::string head = trim(t.substr(0, open));
        auto args = split_args(t.substr(open + 1, t.size() - open - 2));
        if (head == "int" || head == "len" || head == "ord" || head == "math.floor" || head == "math.ceil") return false;
        if (head == "round") return args.size() > 1;
        if (head == "abs" || head == "min" || head == "max" || head == "sum") { for (auto& a : args) if (float_typed(a)) return true; return false; }
        return true;
    }
    static const std::set<std::string> constants = {"PI", "TAU", "DEGREES", "pi", "tau", "e"};
    size_t dot = t.rfind('.');
    return constants.count(dot == std::string::npos ? t : t.substr(dot + 1)) > 0;
}

// The value of an expression with Manim's colour classes, methods, operators and helpers (core/color_expr.h), with the
// importer's names: BLUE_E.darker(0.3), ManimColor("#336699"), (BLUE + RED) / 2, HSV((0.6, 0.8, 0.9)), color_gradient([RED, BLUE], 5)[2],
// BLUE.to_hsv()[0], average_color(RED, BLUE)...
static thread_local int t_color_depth = 0;
static ColorValue color_value_of(const std::string& text) {
    ColorHooks hooks;
    hooks.name = [](const std::string& name, Color& out) {
        std::string hex = color_value(eval(name));
        if (hex.empty()) return false;
        out = Color::from_hex(hex);
        return true;
    };
    hooks.other = [](const std::string& t, ColorValue& out) {
        Value v = eval(t);
        if (v.kind == Value::Num || v.kind == Value::Bool) { out.kind = ColorValue::Num; out.n = v.kind == Value::Num ? v.n : v.b ? 1 : 0; out.is_int = v.kind == Value::Bool || v.is_int; return true; }
        if (v.kind == Value::Str) { out.kind = ColorValue::Str; out.s = v.s; return true; }
        if (v.kind == Value::None) { out.kind = ColorValue::None; return true; }
        if (v.kind == Value::Vec) { out.kind = ColorValue::Arr; out.arr = {v.v.x, v.v.y, v.v.z}; return true; }
        if (v.kind != Value::Fail) return false;
        double n;
        std::vector<double> numbers;
        if (number_of(t, n)) { out.kind = ColorValue::Num; out.n = n; return true; }
        if (array_value(t, numbers) && !numbers.empty() && numbers.size() <= 4) { out.kind = ColorValue::Arr; out.arr = numbers; return true; }
        return false;
    };
    struct Guard { Guard() { ++t_color_depth; } ~Guard() { --t_color_depth; } } guard;
    if (t_color_depth > 4) return {};
    return color_expr(text, hooks);
}
// ... as the colour Manim makes of it: ManimColor(value)
static bool color_text(const std::string& text, Color& out, int = 0) {
    ColorValue v = as_manim_color(color_value_of(text));
    if (v.kind != ColorValue::Col) return false;
    out = v.color();
    return true;
}
static bool color_expression(const std::string& text, std::string& hex) {
    Color c;
    if (!color_text(text, c)) return false;
    hex = c.to_hex_nearest();
    return true;
}

// A number or a point that comes from a colour: BLUE.to_hsv()[0], int(GOLD), color_to_rgb(RED) * 2
static bool from_color(const std::string& text) {
    if (t_color_depth > 0) return false;
    for (const char* k : {".to_", "_to_", "HSV", "ManimColor", "int(", "[", ".hue", ".saturation", ".value"}) if (text.find(k) != std::string::npos) return true;
    return false;
}
static bool color_number(const std::string& text, double& out) {
    if (!from_color(text)) return false;
    ColorValue v = color_value_of(text);
    if (v.kind != ColorValue::Num || !std::isfinite(v.n)) return false;
    out = v.n;
    return true;
}
static bool color_vector(const std::string& text, Vec3& out) {
    if (!from_color(text)) return false;
    ColorValue v = color_value_of(text);
    if (v.kind != ColorValue::Arr || (v.arr.size() != 2 && v.arr.size() != 3)) return false;
    out = Vec3{v.arr[0], v.arr[1], v.arr.size() > 2 ? v.arr[2] : 0.0};
    return true;
}

static std::string fold_colors(const std::string& text, bool cut) {
    std::string folded;
    for (size_t i = 0; i < text.size();) {
        char c = text[i];
        if (c == '"' || c == '\'') { size_t j = skip_string(text, i); folded += text.substr(i, j - i); i = j; continue; }
        if (!(std::isalpha((unsigned char)c) || c == '_') || (i > 0 && (std::isalnum((unsigned char)text[i - 1]) || text[i - 1] == '_' || text[i - 1] == '.'))) { folded += c; ++i; continue; }
        size_t j = i;
        while (j < text.size() && (std::isalnum((unsigned char)text[j]) || text[j] == '_' || text[j] == '.')) ++j;
        size_t close = j < text.size() && text[j] == '(' ? match_bracket(text, j) : std::string::npos;
        while (close != std::string::npos && close + 1 < text.size() && text[close + 1] == '.') {  // rgb_to_color(...).darker(0.2)
            size_t k = close + 2;
            while (k < text.size() && is_ident_char(text[k])) ++k;
            size_t next = k < text.size() && text[k] == '(' ? match_bracket(text, k) : std::string::npos;
            if (next == std::string::npos) break;
            close = next;
        }
        Color col;
        bool is_color = false;
        if (close != std::string::npos && close < text.size() && text.compare(i, 3, "np.") != 0) {
            // Only what is a colour by itself: sum(layers) is a number, although ManimColor(10) exists.
            ColorValue v = color_value_of(text.substr(i, close + 1 - i));
            if (cut || v.kind == ColorValue::Col || (v.kind == ColorValue::Str && !v.s.empty() && v.s[0] == '#')) {
                v = as_manim_color(v);
                if (v.kind == ColorValue::Col) { col = v.color(); is_color = true; }
            }
        }
        if (is_color) {
            folded += "\"" + (cut ? col.to_hex() : col.to_hex_nearest()) + "\"";
            i = close + 1;
            continue;
        }
        folded += text.substr(i, j - i);
        i = j;
    }
    return folded;
}

// {"a": sq, "b": c} -> (key, value text) pairs, values stripped
std::vector<std::pair<std::string, std::string>> mc_dict_values(const std::string& text) {
    std::vector<std::pair<std::string, std::string>> out;
    std::string t = trim(text);
    if (t.size() < 2 || t[0] != '{' || t.back() != '}') return out;
    for (auto& item : split_args(t.substr(1, t.size() - 2))) {
        size_t colon = std::string::npos;
        int depth = 0;
        for (size_t i = 0; i < item.size() && colon == std::string::npos; ++i) {
            char ch = item[i];
            if (ch == '"' || ch == '\'') { i = skip_string(item, i) - 1; continue; }
            if (ch == '(' || ch == '[' || ch == '{') ++depth;
            else if (ch == ')' || ch == ']' || ch == '}') --depth;
            else if (ch == ':' && depth == 0) colon = i;
        }
        if (colon != std::string::npos) out.push_back({trim(item.substr(0, colon)), trim(item.substr(colon + 1))});
    }
    return out;
}

// {"a": Circle(), "b": sq}: the mobjects made on the spot in a mapping become objects of the script (VDict, VDict.add)
// [("a", x), ("b", y)] and zip(["a", "b"], [x, y]), the other forms a VDict takes: as the literal {"a": x, "b": y}. Else the text.
static std::string mapping_literal(const std::string& text) {
    std::string t = trim(text);
    std::vector<std::pair<std::string, std::string>> pairs;
    auto inside = [](const std::string& x, char open) -> std::string {  // the content of [..] or (..) when x is all of it
        if (x.size() < 2 || x[0] != open || match_bracket(x, 0) != x.size() - 1) return "\x01";
        return x.substr(1, x.size() - 2);
    };
    if (starts_with(t, "zip(") && match_bracket(t, 3) == t.size() - 1) {
        auto lists = split_args(t.substr(4, t.size() - 5));
        if (lists.size() != 2) return text;
        std::string ks = trim(lists[0]), vs = trim(lists[1]);
        std::string ki = inside(ks, ks.empty() ? '[' : ks[0]), vi = inside(vs, vs.empty() ? '[' : vs[0]);
        if (ki == "\x01" || vi == "\x01" || (ks[0] != '[' && ks[0] != '(') || (vs[0] != '[' && vs[0] != '(')) return text;
        auto k = split_args(ki), v = split_args(vi);
        for (size_t i = 0; i < k.size() && i < v.size(); ++i) pairs.push_back({trim(k[i]), trim(v[i])});
    } else if (!t.empty() && (t[0] == '[' || t[0] == '(')) {
        std::string in = inside(t, t[0]);
        if (in == "\x01") return text;
        for (auto& item : split_args(in)) {
            std::string it = trim(item), pi = it.empty() ? "\x01" : inside(it, it[0]);
            if (it.empty()) continue;
            if (pi == "\x01" || (it[0] != '(' && it[0] != '[')) return text;
            auto kv = split_args(pi);
            std::string key = kv.size() == 2 ? trim(kv[0]) : "";
            if (key.empty() || !(key[0] == '"' || key[0] == '\'' || std::isdigit((unsigned char)key[0]))) return text;  // (a key: a text or a number)
            pairs.push_back({key, trim(kv[1])});
        }
    } else return text;
    if (pairs.empty()) return text;
    std::string out = "{";
    for (size_t i = 0; i < pairs.size(); ++i) out += (i ? ", " : "") + pairs[i].first + ": " + pairs[i].second;
    return out + "}";
}

std::string hoist_mapping_values(const std::string& text) {
    std::string t = mapping_literal(text);
    if (t.size() < 2 || t[0] != '{' || t.back() != '}') return text;
    std::string out = "{";
    bool first = true;
    for (auto& item : split_args(t.substr(1, t.size() - 2))) {
        int depth = 0;
        size_t colon = std::string::npos;
        for (size_t i = 0; i < item.size() && colon == std::string::npos; ++i) {
            char ch = item[i];
            if (ch == '"' || ch == '\'') { i = skip_string(item, i) - 1; continue; }
            if (ch == '(' || ch == '[' || ch == '{') ++depth;
            else if (ch == ')' || ch == ']' || ch == '}') --depth;
            else if (ch == ':' && depth == 0) colon = i;
        }
        std::string piece = item;
        if (colon != std::string::npos) {
            std::string value = trim(item.substr(colon + 1)), id;
            if (!is_object_ref(value) && std::isupper((unsigned char)value[0]) && t_hooks && t_hooks->inline_object && t_hooks->inline_object(value, id))
                piece = item.substr(0, colon + 1) + " " + id;
        }
        out += (first ? "" : ", ") + trim(piece);
        first = false;
    }
    return out + "}";
}

// The expression of a rate function applied to `var`: smooth -> "smooth(t)", squish_rate_func(smooth, 0.2, 0.8) and
// not_quite_there(smooth, 0.5) (rate_functions.py:258-291) -> the formulas of their inner `result(t)`. "" when it is neither.
static std::string rate_func_applied(const std::string& text, const std::string& var, int depth = 0) {
    std::string t = trim(text), name, args;
    if (depth > 4) return "";
    for (auto prefix : {"manim.utils.rate_functions.", "utils.rate_functions.", "rate_functions.", "manim.rate_functions.", "rf."})
        if (starts_with(t, prefix)) { t = t.substr(std::string(prefix).size()); break; }
    size_t pos = 0;
    if (t.size() > 1 && t[0] == '(' && match_bracket(t, 0) == t.size() - 1) return rate_func_applied(t.substr(1, t.size() - 2), var, depth + 1);
    if (starts_with(t, "lambda ")) {  // the body with `var` in the place of its parameter
        size_t colon = t.find(':');
        std::string p = colon == std::string::npos ? "" : trim(t.substr(7, colon - 7)), out;
        if (!is_valid_identifier(p) || t.find("lambda", 7) != std::string::npos || t.find_first_of("'\"") != std::string::npos) return "";
        for (size_t i = colon + 1; i < t.size();) {
            size_t e = i;
            while (e < t.size() && is_ident_char(t[e])) ++e;
            if (e == i) { out += t[i++]; continue; }
            std::string w = t.substr(i, e - i);
            out += w == p && t[i - 1] != '.' ? "(" + var + ")" : w;
            i = e;
        }
        return "(" + trim(out) + ")";
    }
    if (is_valid_identifier(t) && has_rate_func(t)) return t + "(" + var + ")";
    if (!read_call(t, pos, name, args) || pos != t.size()) return "";
    for (auto prefix : {"manim.utils.rate_functions.", "utils.rate_functions.", "rate_functions.", "manim.rate_functions.", "rf."})
        if (starts_with(name, prefix)) { name = name.substr(std::string(prefix).size()); break; }
    std::vector<std::string> pos_args;
    std::map<std::string, std::string> kw;
    for (auto& a : split_args(args)) {
        std::string k, v;
        if (split_keyword(a, k, v)) kw[k] = v; else pos_args.push_back(trim(a));
    }
    auto arg = [&](size_t i, const char* key, const std::string& dflt) {
        if (i < pos_args.size()) return pos_args[i];
        auto it = kw.find(key);
        return it == kw.end() ? dflt : it->second;
    };
    if (name == "squish_rate_func") {
        std::string f = arg(0, "func", ""), a = arg(1, "a", "0.4"), b = arg(2, "b", "0.6");
        if (f.empty()) return "";
        std::string at0 = rate_func_applied(f, "0", depth + 1), at1 = rate_func_applied(f, "1", depth + 1);
        std::string mid = rate_func_applied(f, "((" + var + " - (" + a + ")) / ((" + b + ") - (" + a + ")))", depth + 1);
        if (at0.empty() || at1.empty() || mid.empty()) return "";
        double lo, hi;
        if (number_of(a, lo) && number_of(b, hi) && lo == hi) return "(" + a + ")";  // `if a == b: return a`
        return "(" + at0 + " if " + var + " < (" + a + ") else (" + at1 + " if " + var + " > (" + b + ") else " + mid + "))";
    }
    if (name == "not_quite_there") {
        std::string f = arg(0, "func", "smooth"), proportion = arg(1, "proportion", "0.7");
        std::string inner = rate_func_applied(f, var, depth + 1);
        return inner.empty() ? "" : "((" + proportion + ") * " + inner + ")";
    }
    return "";
}

// f = squish_rate_func(smooth, 0.2, 0.6): as the lambda it is; anything else stays as it is.
static std::string made_rate_func(const std::string& rhs) {
    size_t pos = 0;
    std::string name, args;
    if (!read_call(rhs, pos, name, args) || pos != rhs.size()) return rhs;
    name = name.substr(name.rfind('.') + 1);  // (npos + 1 is 0)
    if (name != "squish_rate_func" && name != "not_quite_there") return rhs;
    std::string body = rate_func_applied(rhs, "t");
    return body.empty() ? rhs : "lambda t: " + body;
}

// np.uint8([[0, 100], [255, 5]]) / np.array([[...]], dtype=np.uint8): a nested list of numbers (a picture's pixels) as JSON
static bool nested_numbers(const std::string& text, json& out, int depth = 0) {
    std::string t = trim(text);
    if (depth > 4 || t.size() < 2 || t[0] != '[' || t.back() != ']' || match_bracket(t, 0) != t.size() - 1) return false;
    out = json::array();
    for (auto& item : split_args(t.substr(1, t.size() - 2))) {
        std::string it = trim(item);
        json j;
        if (!it.empty() && it[0] == '[') { if (!nested_numbers(it, j, depth + 1)) return false; }
        else { double n; if (!number_of(it, n)) return false; j = n; }
        out.push_back(j);
    }
    return !out.empty();
}
static bool image_array_text(const std::string& text, json& out) {
    std::string t = trim(text), name, args;
    if (nested_numbers(t, out)) return true;  // (as the runner writes a small picture)
    size_t pos = 0;
    if (!t.empty() && t[0] == '[') return nested_numbers(t, out);  // (the rows alone: how the runner writes an array of bytes)
    if (!read_call(t, pos, name, args) || pos != t.size()) return false;
    for (auto prefix : {"np.", "numpy."}) if (starts_with(name, prefix)) { name = name.substr(std::string(prefix).size()); break; }
    if (name != "uint8" && name != "array" && name != "asarray") return false;
    auto parts = split_args(args);
    return !parts.empty() && nested_numbers(parts[0], out);
}

// b.width, [a.width, a.height, 0]: the value is, or holds, an attribute of an object of the script
static bool reads_attribute(const Value& x) {
    if (x.kind == Value::Ident) return x.s.find('.') != std::string::npos && looks_live(x.s);
    if (x.kind == Value::List) for (auto& item : x.items) if (reads_attribute(item)) return true;
    return false;
}

// The numbers of an array given for a range (x_range=np.array([0, 3, 1])): ints when the array has only ints, because the
// numbers of an axis take their decimal places from str(step) ("1" or "1.0")
json range_numbers(const ParamDef& d, std::string text, const std::vector<double>& numbers) {
    bool ints = d.name.size() > 6 && d.name.compare(d.name.size() - 6, 6, "_range") == 0;
    for (double x : numbers) ints = ints && x == std::floor(x) && std::abs(x) < 1e15;
    for (size_t i = 0; ints && i < text.size();) {
        if (std::isalpha((unsigned char)text[i])) {
            size_t e = i;
            while (e < text.size() && is_ident_char(text[e])) ++e;
            std::string word = text.substr(i, e - i);
            if ((word == "np" || word == "numpy") && e < text.size() && text[e] == '.') ++e;
            else ints = word == "array" || word == "arange" || word == "asarray" || word == "int" || word == "abs";
            i = e;
        } else { ints = text[i] != '.' && !(text[i] == '/' && text.compare(i, 2, "//") != 0); i += text.compare(i, 2, "//") == 0 ? 2 : 1; }
    }
    if (!ints) return numbers;
    json out = json::array();
    for (double x : numbers) out.push_back((long long)x);
    return out;
}
// [0] * 5, [RED, BLUE] * 2 + [GREEN]: Python lists that are repeated and joined, written out. Empty: it is not that.
std::string repeated_list(const std::string& text) {
    std::string out;
    bool any = false;
    for (size_t i = text.find_first_not_of(' '); i < text.size();) {
        if (text[i] != '[') return "";
        size_t close = match_bracket(text, i);
        if (close == std::string::npos) return "";
        std::string inner = trim(text.substr(i + 1, close - i - 1));
        long times = 1;
        i = text.find_first_not_of(' ', close + 1);
        if (i != std::string::npos && text[i] == '*' && i + 1 < text.size() && text[i + 1] != '*') {
            char* end = nullptr;
            const char* from = text.c_str() + i + 1;
            times = std::strtol(from, &end, 10);
            if (end == from || times < 0 || times > 100000) return "";
            i = text.find_first_not_of(' ', (size_t)(end - text.c_str()));
            any = true;
        }
        for (long k = 0; k < times && !inner.empty(); ++k) out += (out.empty() ? "" : ", ") + inner;
        if (i == std::string::npos) return any || close + 1 < text.size() ? "[" + out + "]" : "";
        if (text[i] != '+') return "";
        any = true;
        i = text.find_first_not_of(' ', i + 1);
        if (i == std::string::npos) return "";
    }
    return "";
}
bool to_variadic_item(const ParamDef& d, const std::string& text, json& out);
bool to_param_json(const ParamDef& d, const std::string& text, json& out) {
    if (std::string t = trim(text); t.size() > 8 && t[0] == '(' && t.back() == ')') {  // (lambda t: smooth(t, 4)): the brackets of a variable written in
        int depth = 0;
        size_t close = 0;
        for (; close < t.size(); ++close) { if (t[close] == '"' || t[close] == '\'') { close = skip_string(t, close) - 1; continue; } if (t[close] == '(') ++depth; if (t[close] == ')' && --depth == 0) break; }
        const std::string inner = trim(t.substr(1, t.size() - 2));
        if (close == t.size() - 1 && inner.rfind("lambda", 0) == 0 && split_args(inner).size() == 1) return to_param_json(d, inner, out);
    }
    if (std::string all = text.find("]") != std::string::npos && text.find_first_of("*+") != std::string::npos ? repeated_list(text) : ""; !all.empty() && all != text)
        return to_param_json(d, all, out);
    if (d.kind == PK::String && d.name == "filename_or_array" && image_array_text(text, out)) return true;
    if (d.kind == PK::RateFunc && trim(text).rfind("lambda", 0) == 0) {
        try { Lambda check(trim(text)); out = trim(text); return true; } catch (std::exception&) { return false; }
    }  // rate_func=lambda t: 0.5 * t
    if (d.kind == PK::RateFunc && trim(text).find('(') != std::string::npos) {  // rate_func=squish_rate_func(smooth, 0.2, 0.8)
        std::string body = rate_func_applied(text, "t");
        if (body.empty()) return false;
        try { Lambda check("lambda t: " + body); } catch (std::exception&) { return false; }
        out = "lambda t: " + body;
        return true;
    }
    if (d.kind == PK::Python && d.name == "mapping_or_iterable") { out = hoist_mapping_values(text); return true; }
    if (d.kind == PK::Python && (d.name == "t2c" || d.name == "t2f" || d.name == "t2g" || d.name == "t2s" || d.name == "t2w")) {
        // the keys of Text's dicts are any expression that gives a string ({str(i + 1): YELLOW}, {word.upper(): RED}): written out
        std::string t = trim(text);
        if (t.size() >= 2 && t[0] == '{' && match_bracket(t, 0) == t.size() - 1) {
            {   // {k: RED for k in ["one", "two"]}: one entry for each item of a list that is written out
                std::string inner = t.substr(1, t.size() - 2);
                size_t f = std::string::npos, in = std::string::npos;
                int depth = 0;
                for (size_t i = 0; i < inner.size();) {
                    char c = inner[i];
                    if (c == '"' || c == '\'') { i = skip_string(inner, i); continue; }
                    if (c == '(' || c == '[' || c == '{') ++depth;
                    else if (c == ')' || c == ']' || c == '}') --depth;
                    else if (depth == 0 && f == std::string::npos && inner.compare(i, 5, " for ") == 0) f = i;
                    else if (depth == 0 && f != std::string::npos && in == std::string::npos && inner.compare(i, 4, " in ") == 0) in = i;
                    ++i;
                }
                std::string name = in == std::string::npos ? "" : trim(inner.substr(f + 5, in - f - 5)), list = in == std::string::npos ? "" : trim(inner.substr(in + 4));
                bool plain = !name.empty() && std::all_of(name.begin(), name.end(), [](char c) { return is_ident_char(c); }) && list.size() >= 2 &&
                             (list[0] == '[' || list[0] == '(') && match_bracket(list, 0) == list.size() - 1;
                if (plain) {
                    std::string entry = inner.substr(0, f), all = "{";
                    for (auto& item : split_args(list.substr(1, list.size() - 2))) {
                        std::string one;
                        for (size_t i = 0; i < entry.size();) {  // the loop variable, where it stands as a name
                            if (entry[i] == '"' || entry[i] == '\'') { size_t e = skip_string(entry, i); one += entry.substr(i, e - i); i = e; continue; }
                            bool here = entry.compare(i, name.size(), name) == 0 && (i == 0 || !(is_ident_char(entry[i - 1]) || entry[i - 1] == '.')) &&
                                        (i + name.size() >= entry.size() || !is_ident_char(entry[i + name.size()]));
                            bool literal = (item[0] == '"' || item[0] == '\'') && skip_string(item, 0) == item.size();
                            if (here) { one += literal ? item : "(" + item + ")"; i += name.size(); } else one += entry[i++];
                        }
                        all += (all.size() > 1 ? ", " : "") + one;
                    }
                    return to_param_json(d, all + "}", out);
                }
            }
            std::string out_text = "{";
            bool changed = false;
            for (auto& item : split_args(t.substr(1, t.size() - 2))) {
                size_t colon = std::string::npos;
                int depth = 0;
                for (size_t i = 0; i < item.size() && colon == std::string::npos;) {
                    char c = item[i];
                    if (c == '"' || c == '\'') { i = skip_string(item, i); continue; }
                    if (c == '(' || c == '[' || c == '{') ++depth;
                    else if (c == ')' || c == ']' || c == '}') --depth;
                    else if (c == ':' && depth == 0) colon = i;
                    ++i;
                }
                std::string key = colon == std::string::npos ? item : trim(item.substr(0, colon));
                if (colon != std::string::npos && !key.empty() && key[0] != '"' && key[0] != '\'') {
                    Value kv = eval(key);
                    if (kv.kind == Value::Str) {
                        std::string lit = "\"";
                        for (char c : kv.s) { if (c == '"' || c == '\\') lit += '\\'; if (c == '\n') lit += "\\n"; else if (c == '\t') lit += "\\t"; else lit += c; }
                        key = lit + "\"";
                        changed = true;
                    }
                }
                out_text += (out_text.size() > 1 ? ", " : "") + (colon == std::string::npos ? item : key + ":" + item.substr(colon + 1));
            }
            if (changed) return to_param_json(d, out_text + "}", out);
        }
    }
    // a computed colour (rgb_to_color([1, 0.5, 0]), interpolate_color(RED, BLUE, 0.5)) in a list or dict is written as its hex
    // string; Text's colour dicts and lists cut it to 8 bits as ManimColor(v).to_hex() does
    if (d.kind == PK::Python) { out = fold_colors(text, d.name == "t2c" || d.name == "t2g" || d.name == "gradient"); return true; }
    if (d.kind == PK::Color) {  // [RED, BLUE]: a colour list (a gradient; set_color([..]), fill_color=[..])
        std::string t = trim(text);
        if (starts_with(t, "color_gradient(") && match_bracket(t, 14) == t.size() - 1) {  // color_gradient([RED, BLUE], 4): the list it gives
            auto parts = split_args(t.substr(15, t.size() - 16));
            double count = 0;
            if (parts.size() == 2 && number_of(parts[1], count) && count >= 1 && count <= 4096) {
                std::string items;
                for (long long k = 0; k < std::llround(count); ++k) items += (k ? ", " : "") + t + "[" + std::to_string(k) + "]";
                t = "[" + items + "]";
            }
        }
        if (t.size() >= 2 && ((t[0] == '[' && t.back() == ']') || (t[0] == '(' && t.back() == ')'))) {
            json list = json::array();
            bool all = true;
            for (auto& item : split_args(t.substr(1, t.size() - 2))) {
                Color c;
                std::string hex;
                if (item.find("color_gradient(") != std::string::npos && color_expression(item, hex)) { list.push_back(hex); continue; }
                if (!color_text(item, c)) { all = false; break; }
                list.push_back(c.to_hex_nearest());
            }
            if (all && !list.empty()) { out = list.size() == 1 ? list[0] : list; return true; }
        }
    }
    if (d.kind == PK::Color && (text.find("interpolate_color(") != std::string::npos || text.find("color_gradient(") != std::string::npos)) {
        std::string hex;
        if (color_expression(text, hex)) { out = hex; return true; }
    }
    Value v = eval(text);
    // b.width, c.radius, [a.width, a.height, 0]: an attribute of an object on its own is a name to eval(); it is read
    // from the scene like any other expression with an object in it (b.width / 2)
    if ((d.kind == PK::Float || d.kind == PK::Int || d.kind == PK::Vec3 || d.kind == PK::Color || d.kind == PK::FloatList || d.kind == PK::PointList ||
         (d.kind == PK::Mobject && d.or_point)) && (v.kind == Value::Ident || v.kind == Value::List) && looks_live(text)) {
        if (reads_attribute(v)) v.kind = Value::Fail;
    }
    if (d.kind == PK::String && v.kind != Value::Str && !d.or_object && !d.or_strings) {
        // Text(f"{ax.slope_of_tangent(1.5, g):.4f}"): an f-string with a number read from the scene, filled in when the object is built
        std::string ft = trim(text);
        if (ft.size() > 3 && (ft[0] == 'f' || ft[0] == 'F') && (ft[1] == '"' || ft[1] == '\'') && skip_string(ft, 1) == ft.size() &&
            ft.compare(1, 3, "\"\"\"") != 0 && ft.compare(1, 3, "'''") != 0 && looks_live(ft.substr(2, ft.size() - 3))) {
            out = live_json(ft);
            return true;
        }
    }
    if (d.or_object && v.kind != Value::Str && v.kind != Value::Num && v.kind != Value::None && object_argument(text, out)) {
        out = "@" + out.get<std::string>();
        return true;
    }
    if (d.kind == PK::Color && v.kind != Value::None && color_value(v).empty() && text.find("_color()") == std::string::npos) {
        Color c;
        if (color_text(text, c)) { out = c.to_hex_nearest(); return true; }
    }
    if (v.kind == Value::Fail) {
        if (d.or_complex && d.kind == PK::Float) {  // -2+1j: a complex number is [re, im]
            try {
                if (auto f = formula_of(text)) {
                    ExprValue r = f->call({ExprValue()});
                    if (r.is_complex && !r.is_vec) { out = json::array({r.v.x, r.v.y}); return true; }
                }
            } catch (std::exception&) {}
        }
        if ((d.kind == PK::Mobject || (d.kind == PK::MobjectList && d.name == "group" && !d.variadic)) && object_argument(text, out)) return true;  // (ShowSubmobjectsOneByOne(m[0:3]))
        bool colour_of = d.kind == PK::Color && (text.find("_color()") != std::string::npos || (trim(text).size() > 5 && trim(text).compare(trim(text).size() - 5, 5, "color") == 0));  // set_fill(other.get_color()), color=other.fill_color
        if ((d.kind == PK::Float || d.kind == PK::Int || d.kind == PK::Vec3 || (d.kind == PK::Mobject && d.or_point) || colour_of) && looks_live(text)) {
            out = live_json(text);
            return true;
        }
        double number = 0;
        Vec3 point;
        if (d.kind == PK::Float && number_of(text, number)) { out = number; return true; }
        if (d.kind == PK::Int && number_of(text, number) && std::abs(number - std::round(number)) < 1e-9) { out = (long long)std::llround(number); return true; }
        if ((d.kind == PK::Vec3 || (d.kind == PK::Mobject && d.or_point)) && vector_of(text, point)) { out = vec_json(point); return true; }
        std::string t = trim(text);
        bool list = d.kind == PK::PointList || d.kind == PK::FloatList || d.kind == PK::MobjectList;
        if (list && t.size() >= 2 && ((t[0] == '[' && t.back() == ']') || (t[0] == '(' && t.back() == ')'))) {
            ParamDef one = d;  // the items one by one: some are plain values, some are read from the scene
            one.kind = d.kind == PK::PointList ? PK::Vec3 : d.kind == PK::FloatList ? PK::Float : PK::Mobject;
            one.or_point = false;
            out = json::array();
            bool items = true;
            for (auto& item : split_args(t.substr(1, t.size() - 2))) {
                json j;
                if (!to_param_json(one, item, j) || j.is_null()) { items = false; break; }
                out.push_back(j);
            }
            if (items) return true;
            if (d.kind != PK::FloatList) return false;
        }
        if (d.kind == PK::FloatList) {  // np.linspace(0, 1, 500), 2 * np.abs(np.cos(x)): worked out when the object is built
            std::vector<double> numbers;
            if (array_value(t, numbers)) {
                if (numbers.size() <= 32) out = range_numbers(d, t, numbers);
                else out = live_json(t);
                return true;
            }
            if (t.rfind("range(", 0) == 0 && t.back() == ')' && match_bracket(t, 5) == t.size() - 1) {  // range(stop) / range(start, stop[, step])
                std::vector<long long> a;
                bool whole = true;
                for (auto& item : split_args(t.substr(6, t.size() - 7))) {
                    Value n = eval(item);
                    whole = whole && n.kind == Value::Num && n.n == std::floor(n.n);
                    if (whole) a.push_back((long long)n.n);
                }
                if (whole && !a.empty() && a.size() <= 3 && !(a.size() == 3 && a[2] == 0)) {
                    long long lo = a.size() == 1 ? 0 : a[0], hi = a.size() == 1 ? a[0] : a[1], st = a.size() == 3 ? a[2] : 1;
                    out = json::array();
                    for (long long x = lo; st > 0 ? x < hi : x > hi; x += st) out.push_back(x);
                    return true;
                }
            }
            if (looks_live(t)) { out = live_json(t); return true; }
        }
        return false;
    }
    if (v.kind == Value::None) {
        if (d.or_none) out = d.kind == PK::Color ? json("none") : json(0);
        else if (d.name == "tex_environment") out = "";  // Tex(tex_environment=None): no \begin / \end (an empty string is falsy too)
        else out = nullptr;
        return true;
    }
    // Dot(arrow.tip.base), Circle(radius=tip.length): an attribute of an object that is not a part of it, read when it is built
    if (v.kind == Value::Ident && (d.kind == PK::Float || d.kind == PK::Int || d.kind == PK::Vec3 || (d.kind == PK::Mobject && d.or_point)) &&
        text.find('.') != std::string::npos && !is_object_ref(text) && looks_live(text)) {
        out = live_json(text);
        return true;
    }
    Vec3 p;
    switch (d.kind) {
        case PK::Float:
            if (d.or_list && v.kind == Value::List && !v.items.empty()) {
                out = json::array();
                for (auto& x : v.items) { if (x.kind != Value::Num) return false; out.push_back(x.n); }
                return true;
            }
            if (v.kind != Value::Num) return false;
            if (d.keep_int && v.is_int) out = (long long)std::llround(v.n);
            else out = v.n;
            return true;
        case PK::Int:
            if (v.kind != Value::Num || std::abs(v.n - std::round(v.n)) > 1e-9) return false;
            out = (long long)std::llround(v.n);
            return true;
        case PK::Bool:
            if (v.kind == Value::Num) { out = v.n != 0; return true; }  // other_angle=1, a loop over (1, False), (1.5, True) unrolled as 0 / 1
            if (v.kind != Value::Bool) return false;
            out = v.b;
            return true;
        case PK::String:
            if (d.or_strings && v.kind == Value::List && !v.items.empty()) {
                out = json::array();
                for (auto& x : v.items) { if (x.kind != Value::Str) return false; out.push_back(x.s); }
                return true;
            }
            if (d.or_strings && v.kind == Value::Num && d.name == "text") {  // BraceLabel(obj, 12): label_constructor(str(text))
                ParamDef as_tex = d;
                as_tex.kind = PK::StringList; as_tex.name = "tex_strings";
                return to_variadic_item(as_tex, text, out);
            }
            if (d.name == "determinant" && v.kind == Value::Num) {  // get_det_text(determinant=3): int | str
                char buf[64];
                if (std::abs(v.n - std::round(v.n)) < 1e-9) std::snprintf(buf, sizeof buf, "%lld", (long long)std::llround(v.n));
                else std::snprintf(buf, sizeof buf, "%.15g", v.n);
                out = buf;
                return true;
            }
            if (v.kind != Value::Str) return false;
            out = v.s;
            return true;
        case PK::Enum:
            if (v.kind != Value::Str && v.kind != Value::Ident) return false;
            out = v.s;
            return true;
        case PK::Color: {
            std::string c = color_value(v);
            if (c.empty()) return false;
            out = c;
            return true;
        }
        case PK::Vec3:
            if (!as_vec(v, p) && !(v.kind == Value::List && v.items.size() == 1 && as_vec(v.items[0], p))) {  // (Dot([p]): NumPy adds a row to a point)
                // [arrow.tip.length, 2, 0]: a list with an attribute of an object in it, read when it is built
                if (v.kind != Value::List || !looks_live(text)) return false;
                out = live_json(text);
                return true;
            }
            out = vec_json(p);
            return true;
        case PK::FloatList: {
            if (v.kind == Value::Num && d.name == "p_list") { out = json::array({v.n}); return true; }  // SampleSpace: tuplify(0.3)
            if (v.kind == Value::Vec) {  // np.array([0.37, 0.13, 0.5]) is read as a point: take the numbers
                std::vector<double> numbers;
                if (array_value(text, numbers)) { out = range_numbers(d, text, numbers); return true; }
            }
            if (v.kind != Value::List) return false;
            out = json::array();
            bool keep_ints = d.name.size() > 6 && d.name.compare(d.name.size() - 6, 6, "_range") == 0;  // x_range=[-10, 10, 2]: Python's str(2) has no decimals
            if (d.name == "values") keep_ints = true;  // BarChart([1, 2.0]): get_bar_labels writes str(value), "1" and "2.0"
            for (auto& x : v.items) {
                if (x.kind != Value::Num) return false;
                if (keep_ints && x.is_int) out.push_back((long long)std::llround(x.n)); else out.push_back(x.n);
            }
            return true;
        }
        case PK::PointList: {
            if (v.kind != Value::List) return false;
            out = json::array();
            for (auto& x : v.items) { if (!as_vec(x, p)) return false; out.push_back(vec_json(p)); }
            return true;
        }
        case PK::RateFunc: {
            if (v.kind != Value::Ident) return false;
            std::string n = v.s;
            for (auto prefix : {"rate_functions.", "rf.", "manim.rate_functions."})
                if (starts_with(n, prefix)) n = n.substr(std::string(prefix).size());
            if (!has_rate_func(n)) return false;
            out = n;
            return true;
        }
        case PK::Mobject:
            if (v.kind == Value::Ident) { out = v.s; return true; }
            if (d.or_point && as_vec(v, p)) { out = vec_json(p); return true; }
            return false;
        case PK::MobjectList: {
            // camera.auto_zoom(group): Manim iterates the mobject itself (then its submobjects), so one object is a list of one
            if (v.kind == Value::Ident && d.name == "mobjects" && !d.variadic && (!t_hooks || !t_hooks->is_object || t_hooks->is_object(v.s))) {
                out = json::array({v.s});
                return true;
            }
            // ShowSubmobjectsOneByOne(group): Group(*group) unpacks one object into its submobjects (the object itself is kept)
            if (v.kind == Value::Ident && d.name == "group" && !d.variadic && t_hooks && t_hooks->is_object && t_hooks->is_object(v.s)) { out = v.s; return true; }
            if (v.kind != Value::List) return false;
            out = json::array();
            for (auto& x : v.items) { if (x.kind != Value::Ident) return false; out.push_back(x.s); }
            return true;
        }
        case PK::StringList: {
            if (v.kind == Value::Str && d.name == "substrings_to_isolate") {  // list("xy") == ["x", "y"]
                out = json::array();
                for (size_t i = 0; i < v.s.size();) {
                    size_t n = 1;
                    unsigned char c = (unsigned char)v.s[i];
                    if (c >= 0xF0) n = 4; else if (c >= 0xE0) n = 3; else if (c >= 0xC0) n = 2;
                    out.push_back(v.s.substr(i, n));
                    i += n;
                }
                return true;
            }
            if (v.kind != Value::List) return false;
            out = json::array();
            std::vector<std::string> given;
            if (d.name == "bar_names") given = split_args(text.substr(text.find('[') + 1, text.rfind(']') - text.find('[') - 1));  // Tex(2024): its str()
            for (size_t i = 0; i < v.items.size(); ++i) {
                auto& x = v.items[i];
                if (x.kind == Value::Num && given.size() == v.items.size()) out.push_back(trim(given[i]));
                else if (x.kind != Value::Str) return false;
                else out.push_back(x.s);
            }
            return true;
        }
        default: return false;
    }
}

// One element of a *args parameter.
bool to_variadic_item(const ParamDef& d, const std::string& text, json& out) {
    if (d.raw || d.kind == PK::Python) { out = fold_colors(text, false); return true; }
    Value v = eval(text);
    Vec3 p;
    if (d.kind == PK::PointList) {
        if ((v.kind == Value::Fail || reads_attribute(v)) && looks_live(text)) { out = live_json(text); return true; }
        if (!as_vec(v, p) && !(v.kind == Value::Fail && vector_of(text, p))) return false;
        out = vec_json(p);
        return true;
    }
    if (d.kind == PK::MobjectList) {
        std::string tt = trim(text);
        if (d.name == "mobjects" && mapping_literal(tt) != tt) tt = mapping_literal(tt);                                                 // VDict.add([("k", obj)])
        if (d.name == "mobjects" && tt.size() >= 2 && tt[0] == '{' && tt.back() == '}') { out = hoist_mapping_values(tt); return true; }  // VDict.add({"k": obj})
        if (d.name == "mobjects" && v.kind == Value::Str) { out = "\"" + v.s + "\""; return true; }                                      // VDict.remove("k")
        if (v.kind == Value::Fail) return object_argument(text, out);
        if (v.kind != Value::Ident) return false;
        out = v.s;
        return true;
    }
    if (d.kind == PK::StringList) {
        if (v.kind == Value::Num && d.name == "tex_strings") {  // MathTex(1, "+", 2.5): str(string)
            char buf[40];
            if (v.is_int) std::snprintf(buf, sizeof buf, "%lld", (long long)std::llround(v.n));
            else {
                for (int prec = 1; prec <= 17; ++prec) { std::snprintf(buf, sizeof buf, "%.*g", prec, v.n); if (std::strtod(buf, nullptr) == v.n) break; }
                if (std::string(buf).find_first_of(".eEn") == std::string::npos) std::strcat(buf, ".0");
            }
            out = std::string(buf);
            return true;
        }
        if (v.kind != Value::Str) return false;
        out = v.s;
        return true;
    }
    return false;
}

// A value that could not be read: say so when it is a misspelt colour, rate function or constant.
void value_hint(const ParamDef& d, const std::string& text) {
    Value v = eval(text);
    if (v.kind != Value::Ident || v.s.find('.') != std::string::npos) return;
    std::vector<std::string> names;
    if (d.kind == PK::Color) {
        for (auto& [n, hex] : named_colors()) names.push_back(n);
        issue("'" + v.s + "' is not a Manim colour." + did_you_mean(v.s, names));
    } else if (d.kind == PK::RateFunc) {
        names = rate_func_names();
        issue("'" + v.s + "' is not a rate function." + did_you_mean(v.s, names));
    } else if (d.kind == PK::Vec3 || d.kind == PK::Float || d.kind == PK::Int) {
        names = {"ORIGIN", "UP", "DOWN", "LEFT", "RIGHT", "UL", "UR", "DL", "DR", "IN", "OUT", "PI", "TAU", "DEGREES",
                 "SMALL_BUFF", "MED_SMALL_BUFF", "MED_LARGE_BUFF", "LARGE_BUFF"};
        std::string c = closest(v.s, names);
        if (!c.empty()) issue("'" + v.s + "' is not defined. Did you mean '" + c + "'?");
    } else if (d.kind == PK::Bool) {
        std::string c = closest(v.s, {"True", "False"});
        if (!c.empty()) issue("'" + v.s + "' is not defined. Did you mean '" + c + "'?");
    }
}

enum class CallKind { Mobject, Animation, Method };

// A method that passes its **kwargs on to a class: get_area(..., z_index=-1) are keywords of Polygon. Null for the others.
const char* kwargs_class_of(const std::string& method) {
    if (method == "plot" || method == "plot_parametric_curve" || method == "plot_polar_graph" || method == "plot_derivative_graph" || method == "plot_antiderivative_graph") return "ParametricFunction";
    return method == "get_area" ? "Polygon" : method == "get_vector" ? "Arrow" : method == "plot_implicit_curve" ? "ImplicitFunction" :
           method == "plot_line_graph" ? "VGroup" : method == "plot_surface" ? "Surface" : nullptr;
}

// A keyword the editor has no field for: fine when Manim accepts it, a typo otherwise.
void check_keyword(const std::vector<ParamDef>& defs, const std::string& cls, CallKind kind, const std::string& name) {
    if (cls == "set") return;  // mob.name = value: any attribute
    if (cls == "LaggedStartMap") return;  // (**kwargs go to the animation class)
    if (cls == "coordinate_label" && !std::any_of(defs.begin(), defs.end(), [&](const ParamDef& d) { return d.name == name; })) {
        if (auto* matrix = Registry::get().mobject("Matrix")) check_keyword(matrix->params, "Matrix", CallKind::Mobject, name);  // (**kwargs go to Matrix)
        return;
    }
    std::set<std::string> accepted;
    bool complete = kind == CallKind::Method || manim_parameters(cls, kind == CallKind::Animation, accepted);
    for (auto& d : defs) if (!d.post && d.name != "extra_kwargs") accepted.insert(d.name);
    if (accepted.count(name)) return;
    if (const char* to = kwargs_class_of(cls)) {
        std::set<std::string> of_class;
        if (manim_parameters(to, false, of_class) && of_class.count(name)) return;
    }
    std::vector<std::string> names(accepted.begin(), accepted.end());
    std::string hint = did_you_mean(name, names);
    if (complete || !hint.empty()) issue(cls + " has no parameter '" + name + "'." + hint);
}

void add_extra(json& params, const std::string& raw) {
    std::string cur = params.value("extra_kwargs", json("")).is_string() ? params["extra_kwargs"].get<std::string>() : "";
    params["extra_kwargs"] = cur.empty() ? raw : cur + ", " + raw;
}

// The template an expression gives: TexTemplate(...), TexFontTemplates.comfortaa, tpl, tpl.copy(), tpl.add_to_preamble(r"...")
bool template_value(const std::string& text, mc::TexTemplate& out) {
    std::string t = trim(text);
    size_t e = 0;
    while (e < t.size() && is_ident_char(t[e])) ++e;
    auto it = t_templates.find(t.substr(0, e));
    if (it != t_templates.end()) t = mc::tex_template_expression(it->second) + t.substr(e);
    else if (!starts_with(t, "TexTemplate(") && !starts_with(t, "TexTemplateLibrary.") && !starts_with(t, "TexFontTemplates.")) return false;
    try { out = mc::parse_tex_template(t); return true; } catch (std::exception&) { return false; }
}

// tpl = TexTemplate(...), tpl = TexTemplateLibrary.ctex, tpl.add_to_preamble(r"..."), tpl.add_to_document(...), tpl.tex_compiler = "xelatex",
// config.tex_template = tpl: read here, not kept as Python. False when the line is none of these (or cannot be read).
bool template_statement(const std::string& line) {
    auto ident = [](const std::string& t) { return is_valid_identifier(t); };
    size_t dot = line.find('.');
    size_t paren = line.find('(');
    // method calls
    if (dot != std::string::npos && paren != std::string::npos && dot < paren && !line.empty() && line.back() == ')') {
        std::string name = trim(line.substr(0, dot)), method = trim(line.substr(dot + 1, paren - dot - 1));
        auto it = t_templates.find(name);
        if (it == t_templates.end() || (method != "add_to_preamble" && method != "add_to_document")) return false;
        if (mc::TexTemplate made; line.find('=') == std::string::npos && template_value(line, made)) { it->second = made; return true; }  // (a chain of them too)
        auto parts = split_args(line.substr(paren + 1, line.size() - paren - 2));
        std::string text;
        bool prepend = false;
        bool have = false;
        for (auto& a : parts) {
            std::string k, v;
            if (split_keyword(a, k, v)) { if (k == "prepend") prepend = trim(v) == "True"; else if (k != "txt") return false; else { if (!mc::python_string_literal(v, text)) return false; have = true; } }
            else if (!have) { if (!mc::python_string_literal(a, text)) return false; have = true; }
            else prepend = trim(a) == "True";
        }
        if (!have) return false;
        if (method == "add_to_preamble") it->second.preamble = prepend ? text + "\n" + it->second.preamble : it->second.preamble + "\n" + text;
        else it->second.post_doc_commands += text;
        return true;
    }
    size_t eq = line.find('=');
    if (eq == std::string::npos || (eq + 1 < line.size() && line[eq + 1] == '=')) return false;
    std::string lhs = trim(line.substr(0, eq)), rhs = trim(line.substr(eq + 1));
    try {
        if (lhs == "config.tex_template" || lhs == "tex_template") {
            mc::TexTemplate made;
            if (!template_value(rhs, made)) return false;
            t_default_template = mc::tex_template_expression(made);
            return true;
        }
        size_t ld = lhs.find('.');
        if (ld != std::string::npos) {  // tpl.tex_compiler = "xelatex"
            auto it = t_templates.find(trim(lhs.substr(0, ld)));
            std::string field = trim(lhs.substr(ld + 1)), value;
            if (it == t_templates.end() || !mc::python_string_literal(rhs, value)) return false;
            if (field == "tex_compiler") it->second.tex_compiler = value;
            else if (field == "output_format") it->second.output_format = value;
            else if (field == "documentclass") it->second.documentclass = value;
            else if (field == "preamble") it->second.preamble = value;
            else if (field == "post_doc_commands") it->second.post_doc_commands = value;
            else if (field == "placeholder_text") it->second.placeholder_text = value;
            else return false;
            return true;
        }
        if (!ident(lhs)) return false;
        if (mc::TexTemplate made; template_value(rhs, made)) { t_templates[lhs] = made; return true; }
    } catch (std::exception&) {}
    return false;
}

// Positional arguments of a constructor fill Manim's parameters in the order of Manim's signature (data/manim_api.json):
// Circle(radius, color), Dot(point, radius, stroke_width, fill_opacity, color), Annulus(inner, outer, fill_opacity, ...).
// Up to the first one that is not a parameter here (or to *args, after which Manim takes keywords only); the other
// parameters follow in the registry's order.
static void manim_positional_order(const std::vector<ParamDef>& defs, const std::set<std::string>& skip, const std::string& cls,
                                   std::vector<const ParamDef*>& order) {
    auto& api = manim_api();
    auto c = api.mobjects.find(cls);
    if (!api.loaded || c == api.mobjects.end()) return;
    std::vector<const ParamDef*> first;
    for (auto& a : c->second.params) {
        if (a.kind == "kwargs") break;
        const ParamDef* d = nullptr;
        for (auto& x : defs) if (x.name == a.name && !x.post && !skip.count(x.name) && x.name != "extra_kwargs") d = &x;
        if (!d || d->variadic != a.variadic) break;
        first.push_back(d);
        if (a.variadic) break;
    }
    for (auto* d : order) if (std::find(first.begin(), first.end(), d) == first.end()) first.push_back(d);
    // (the Python export writes the registry's positional parameters first and in their order: those must stay in front)
    for (size_t i = 0; i < order.size() && order[i]->positional; ++i)
        if (first[i] != order[i]) return;
    order = std::move(first);
}

// Matrix(a @ b), Matrix(np.linalg.inv(a)), IntegerMatrix(a.T): the runner works the rows out (py_array.cpp)
bool computed_rows(const std::string& text) {
    std::string t = trim(text);
    if (t.empty() || t[0] == '[' || t[0] == '(' || t[0] == '"' || t[0] == '\'') return false;
    for (const char* w : {"@", ").T", ".linalg", ".dot(", ".matmul(", ".reshape(", ".transpose(", "np.eye", "np.identity", "np.zeros", "np.ones", "np.diag", "np.full", ".round("})
        if (t.find(w) != std::string::npos) return true;
    return false;
}

// Inverse of call_args() in project.cpp: fills `params` from the text between a call's parentheses.
// set_default for the objects a lambda makes (always_redraw(lambda: Text("a"))): it is read when the scene is drawn, so the
// keywords are written into it here.
std::string defaults_in_lambdas(const std::string& s) {
    if (t_class_defaults.empty()) return s;
    size_t from = s.find("lambda");
    if (from == std::string::npos) return s;
    std::string out = s.substr(0, from);
    for (size_t i = from; i < s.size();) {
        if (s[i] == '"' || s[i] == '\'') { size_t e = std::max(i + 1, skip_string(s, i)); out += s.substr(i, e - i); i = e; continue; }
        if (!is_ident_char(s[i]) || (i > 0 && (is_ident_char(s[i - 1]) || s[i - 1] == '.'))) { out += s[i++]; continue; }
        size_t e = i;
        while (e < s.size() && is_ident_char(s[e])) ++e;
        const std::string cls = s.substr(i, e - i);
        const auto defaults = e >= s.size() || s[e] != '(' ? std::vector<std::pair<std::string, std::string>>() : class_defaults(cls);
        const MobjectDef* def = defaults.empty() ? nullptr : Registry::get().mobject(cls);
        const size_t close = def ? match_bracket(s, e) : std::string::npos;
        if (close == std::string::npos) { out += cls; i = e; continue; }
        std::string args = defaults_in_lambdas("lambda " + s.substr(e + 1, close - e - 1)).substr(7);
        std::vector<const ParamDef*> order;
        for (auto& d : def->params) if (d.positional && !d.post) order.push_back(&d);
        for (auto& d : def->params) if (!d.positional && !d.post && d.name != "extra_kwargs") order.push_back(&d);
        manim_positional_order(def->params, {}, cls, order);
        std::set<std::string> given;
        size_t positional = 0;
        for (auto& a : split_args(args)) {
            std::string k, v;
            if (split_keyword(a, k, v)) given.insert(k); else ++positional;
        }
        for (size_t k = 0; k < positional && k < order.size(); ++k) given.insert(order[k]->name);
        for (auto& [k, v] : defaults) if (!given.count(k)) args += std::string(trim(args).empty() ? "" : ", ") + k + "=" + v;
        out += cls + "(" + args + ")";
        i = close + 1;
    }
    return out;
}

bool read_call_args(const std::vector<ParamDef>& defs, const std::string& args_in, const std::set<std::string>& skip,
                    json& params, std::string& why, const std::string& cls, CallKind kind) {
    std::string args = args_in;
    std::vector<const ParamDef*> order;  // slots for positional arguments
    for (auto& d : defs) if (d.positional && !d.post && !skip.count(d.name)) order.push_back(&d);
    for (auto& d : defs)
        if (!d.positional && !d.post && !skip.count(d.name) && d.name != "extra_kwargs") order.push_back(&d);
    if (kind == CallKind::Mobject) manim_positional_order(defs, skip, cls, order);
    if (kind == CallKind::Mobject && !t_class_defaults.empty()) {  // set_default: the keywords the call does not give itself (an animation: with_defaults)
        const auto defaults = class_defaults(cls);
        if (!defaults.empty()) {
            std::set<std::string> given;
            size_t positional = 0;
            for (auto& a : split_args(args)) {
                std::string k, v;
                if (split_keyword(a, k, v)) given.insert(k); else ++positional;
            }
            for (size_t i = 0; i < positional && i < order.size() && !order[i]->variadic; ++i) given.insert(order[i]->name);  // the names that the positional arguments fill
            for (auto& [k, v] : defaults)
                if (!given.count(k)) args += std::string(trim(args).empty() ? "" : ", ") + k + "=" + v;
        }
    }
    // VMobject.set_default(stroke_width=8) wraps the __init__ of the base class, which every subclass calls: the keyword holds
    // unless the call, or a class in between with a parameter of that name, gives it
    if (const ApiClass* api = kind == CallKind::Mobject && !t_class_defaults.empty() ? manim_api().find(cls) : nullptr) {
        std::set<std::string> given;
        for (auto& a : split_args(args)) if (std::string k, v; split_keyword(a, k, v)) given.insert(k);
        const ApiClass* below = api;
        for (auto& base : api->bases) {
            if (below) for (auto& q : below->params) given.insert(q.name);
            below = manim_api().find(base);
            auto cd = t_class_defaults.find(base);
            if (cd == t_class_defaults.end()) continue;
            for (auto& [k, v] : cd->second) if (given.insert(k).second) args += std::string(trim(args).empty() ? "" : ", ") + k + "=" + v;
        }
    }
    bool has_extra = false;
    for (auto& d : defs) has_extra |= d.name == "extra_kwargs";

    size_t slot = 0;
    bool variadic_started = false;
    bool star_angle_none = false;  // Star(start_angle=None): regular_vertices chooses (0 for even n, TAU / 4 for odd n), not the default TAU / 4
    for (auto& arg : split_args(args)) {
        std::string name, value;
        if (split_keyword(arg, name, value)) {
            if (cls == "Star" && kind == CallKind::Mobject && name == "start_angle") star_angle_none = trim(value) == "None";
            if (cls == "Text" && kind == CallKind::Mobject) {  // the long names of Text's per-word styling
                static const std::map<std::string, std::string> longs = {{"text2color", "t2c"}, {"text2font", "t2f"}, {"text2gradient", "t2g"},
                                                                         {"text2slant", "t2s"}, {"text2weight", "t2w"}};
                auto l = longs.find(name);
                if (l != longs.end()) { name = l->second; arg = name + "=" + value; }
            }
            if (name == "tex_template") {  // tex_template=tpl: the template written out
                mc::TexTemplate t;
                if (template_value(value, t)) { value = mc::tex_template_expression(t); arg = "tex_template=" + value; }
            }
            if (name == "color" && kind == CallKind::Mobject && trim(value) == "None") {  // Mobject.__init__: ManimColor.parse(None) is black
                static const std::set<std::string> shapes = {"VMobject", "Circle", "Arc", "ArcBetweenPoints", "Ellipse", "Annulus", "AnnularSector", "Sector",
                    "Line", "DashedLine", "Polygon", "Polygram", "RegularPolygon", "RegularPolygram", "Rectangle", "Square", "RoundedRectangle", "Triangle",
                    "Star", "ArcPolygon", "ArcPolygonFromArcs", "CubicBezier", "Elbow"};
                if (shapes.count(cls)) { value = "BLACK"; arg = "color=BLACK"; }
            }
            const ParamDef* d = nullptr;
            // Mobject.__init__(z_index=) sets the layer of the object alone, not of its submobjects (the z_index parameter is
            // set_z_index(), the whole family): kept as a keyword of the constructor
            if (name == "z_index" && kind == CallKind::Mobject && has_extra && !skip.count(name)) { add_extra(params, arg); continue; }
            // (z_index= is a post parameter, but Manim takes it as a constructor keyword too)
            for (auto& x : defs) if (x.name == name && (!x.post || (name == "z_index" && (kind == CallKind::Mobject || kwargs_class_of(cls)))) && !skip.count(x.name) && x.name != "extra_kwargs") d = &x;
            json j;
            if (d && !d->variadic && to_param_json(*d, value, j)) { params[name] = j; continue; }
            if (d) value_hint(*d, value);
            else if (!skip.count(name) && cls != "LaggedStartMap") check_keyword(defs, cls, kind, name);  // (its keywords go to the animations)
            if (!has_extra) { why = "cannot read " + arg; return false; }
            add_extra(params, arg);  // unknown keyword or a computed value: passed through as Python
            continue;
        }
        if (starts_with(arg, "*") && slot < order.size() && order[slot]->variadic && order[slot]->kind == PK::PointList && looks_live(trim(arg.substr(1)))) {
            if (!variadic_started) params[order[slot]->name] = json::array();  // Polygon(*sq.get_vertices()): the points are read when the object is built
            variadic_started = true;
            params[order[slot]->name].push_back(live_json("*" + trim(arg.substr(1))));
            continue;
        }
        if (starts_with(arg, "*")) { why = "argument unpacking (" + arg + ")"; return false; }
        if (slot >= order.size()) { why = "too many positional arguments"; return false; }
        if (kind == CallKind::Method && cls == "set_style" && slot == 0) {  // BackgroundRectangle.set_style(fill_opacity, **kwargs): a number first
            json op;
            for (auto& x : defs)
                if (x.name == "fill_opacity" && to_param_json(x, arg, op)) { params["fill_opacity"] = op; slot = 2; break; }
            if (slot == 2) continue;
        }
        const ParamDef& d = *order[slot];
        json j;
        if (kind == CallKind::Mobject && (d.name == "matrix" || d.name == "table") && computed_rows(arg)) { why = "the rows are computed: " + arg; return false; }
        if (d.variadic) {
            // VGroup([a, b], c): an iterable argument is unpacked (VGroup.add); a list or tuple of mobjects is flattened here
            std::vector<std::string> flat;
            std::function<void(const std::string&)> flatten = [&](const std::string& item) {
                std::string t = trim(item);
                if (d.kind == PK::MobjectList && d.name == "mobjects" && t.size() >= 2 &&
                    ((t[0] == '[' && t.back() == ']') || (t[0] == '(' && t.back() == ')')) && match_bracket(t, 0) == t.size() - 1 &&
                    t.find(" for ") == std::string::npos) {
                    for (auto& x : split_args(t.substr(1, t.size() - 2))) flatten(x);
                } else flat.push_back(item);
            };
            flatten(arg);
            for (auto& item : flat) {
                if (std::string all = item.find(']') != std::string::npos && d.kind != PK::MobjectList ? repeated_list(trim(item)) : ""; !all.empty()) item = all;  // [RED, BLUE] * 2
                if (!to_variadic_item(d, item, j)) { why = "cannot read " + item; return false; }
                if (!variadic_started) params[d.name] = json::array();  // replaces the default value
                variadic_started = true;
                params[d.name].push_back(j);
            }
            continue;  // *args takes every remaining positional argument
        }
        if (!to_param_json(d, arg, j)) { value_hint(d, arg); why = "cannot read " + arg + " for " + d.name; return false; }
        params[d.name] = j;
        ++slot;
    }
    if (cls == "Polygram" && kind == CallKind::Mobject && !variadic_started) params["vertex_groups"] = json::array();  // Polygram(): no points (the editor's default is a sample triangle)
    if (star_angle_none && (!params.contains("n") || params["n"].is_null() || params["n"].is_number()))
        params["start_angle"] = (params.contains("n") && params["n"].is_number() ? std::llround(params["n"].get<double>()) : 5) % 2 == 0 ? 0.0 : TAU / 4;
    return true;
}

// "Name(args)rest" at s[pos]: reads the dotted name and the argument text, leaves pos after ')'.
bool read_call(const std::string& s, size_t& pos, std::string& name, std::string& args) {
    size_t i = pos;
    while (i < s.size() && (is_ident_char(s[i]) || s[i] == '.')) ++i;
    if (i == pos || i >= s.size() || s[i] != '(') return false;
    size_t close = match_bracket(s, i);
    if (close == std::string::npos) return false;
    name = s.substr(pos, i - pos);
    args = s.substr(i + 1, close - i - 1);
    pos = close + 1;
    return true;
}

// Getters that are read as values (s = line.get_start()): Manim's names, not typos of a registered method.
static bool real_getter(const std::string& method) {
    static const std::set<std::string> getters = {"get_start", "get_end", "get_start_and_end", "get_center", "get_top", "get_bottom", "get_left",
        "get_right", "get_corner", "get_edge_center", "get_direction", "get_tip", "get_x", "get_y", "get_z", "get_width", "get_height", "get_depth",
        "get_vertices", "get_length", "get_angle", "get_vector", "get_unit_vector", "get_midpoint", "get_zenith", "get_nadir", "get_value",
        "get_anchors", "get_all_points", "get_color", "get_slope", "get_coord", "get_origin", "get_location", "get_boundary_point"};
    return getters.count(method) != 0;
}
// One `.method(args)` after a constructor (or as a statement of its own). The four placement
// methods fill the object's placement fields while that keeps the order of the calls; everything
// else, and anything after it, is stored as a method call.
// Arrow.scale(factor, scale_tips=False, **kwargs) (line.py:610) has its own names and order: written as the editor's scale
std::string arrow_scale_args(const std::string& type, const std::string& args) {
    if (type != "Arrow" && type != "DoubleArrow" && type != "Vector" && type != "LabeledArrow") return args;
    auto parts = split_args(args);
    std::string out, k, v;
    for (size_t i = 0; i < parts.size(); ++i) {
        std::string part = trim(parts[i]);
        if (split_keyword(part, k, v)) { if (k == "factor") part = "scale_factor=" + v; }
        else if (i == 1) part = "scale_tips=" + part;
        out += (i ? ", " : "") + part;
    }
    return out;
}

bool apply_method(const MobjectDef& def, ObjectEntry& e, const std::string& method, const std::string& args_in, std::string& why) {
    static const std::vector<std::pair<std::string, std::string>> placement = {
        {"scale", "scale"}, {"rotate", "rotation"}, {"move_to", "position"}, {"set_z_index", "z_index"}};
    const std::string args = method == "scale" ? arrow_scale_args(e.type, args_in) : args_in;
    auto parts = split_args(args);
    if (method == "set" && parts.size() > 1) {  // set(height=2, width=3): setattr per keyword in the order written, the last one wins
        for (auto& one : parts) if (!apply_method(def, e, method, one, why)) return false;
        return true;
    }
    std::string k, v;
    json as_object;  // move_to(text[0]): a part of an object is a mobject argument, not a point (the method moves to its centre)
    bool object_arg = method == "move_to" && parts.size() == 1 && object_argument(parts[0], as_object);
    if (e.methods.empty() && parts.size() == 1 && !object_arg && !split_keyword(parts[0], k, v)) {
        for (size_t i = 0; i < placement.size(); ++i) {
            if (placement[i].first != method) continue;
            // only while no later placement field is set: scale, rotate, move_to are applied in that order
            bool later_set = false;
            for (size_t j = i; j < placement.size(); ++j) {
                const ParamDef* dj = def.param(placement[j].second);
                later_set |= dj && e.params.contains(dj->name) && !e.params[dj->name].is_null() && e.params[dj->name] != dj->def;
            }
            const ParamDef* d = def.param(placement[i].second);
            if (d && !d->post && placement[i].second == "rotation") d = nullptr;  // NumberLine(rotation=...) is a constructor argument
            json j;
            bool self_reference = false;  // scale((3) / sq.side_length) on sq itself cannot be a parameter of sq: it reads the object being built
            if (!later_set && d && to_param_json(*d, parts[0], j) && j.is_object() && j.contains("py") && j["py"].is_string()) {
                std::string py = j["py"].get<std::string>();
                for (size_t at = py.find(e.id); at != std::string::npos && !self_reference; at = py.find(e.id, at + 1))
                    self_reference = (at == 0 || !is_ident_char(py[at - 1])) && at + e.id.size() < py.size() && (py[at + e.id.size()] == '.' || py[at + e.id.size()] == '[');
            }
            if (!later_set && !self_reference && d && to_param_json(*d, parts[0], j) && !j.is_null()) { e.params[d->name] = j; return true; }
        }
    }
    auto* md = Registry::get().method(method);
    if (!md) {
        std::vector<std::string> names;
        for (auto& m : Registry::get().methods()) names.push_back(m.name);
        std::string hint = did_you_mean(method, names);
        bool real = method == "get_axes" || method == "get_x_axis" || method == "get_y_axis" || method == "get_z_axis";  // parts of an object, not typos
        real = real || method.find('.') != std::string::npos;  // arrow.tip.set_color(RED): a call on a part, read as one by the caller
        real = real || is_accessor_name(method) || is_live_member(method) || real_getter(method);
        if (!hint.empty() && !real) issue("no method '" + method + "'." + hint);
        why = "." + method + "() is not available in the editor";
        return false;
    }
    MethodCall call;
    call.name = method;
    call.params = Registry::get().default_params(md->params);
    std::string method_args = args;
    if (method == "set_color" && e.type == "ImageMobject") {  // ImageMobject.set_color(color, alpha=None, family=True): alpha is the second
        auto parts = split_args(args);
        std::string k, val;
        const char* names[3] = {"", "alpha=", "family="};
        bool plain = parts.size() >= 2 && parts.size() <= 3;
        for (size_t i = 0; plain && i < parts.size(); ++i) if (i > 0 && !split_keyword(parts[i], k, val)) parts[i] = names[i] + std::string(trim(parts[i])); else if (i > 0) break;
        if (plain) { method_args.clear(); for (auto& part : parts) method_args += (method_args.empty() ? "" : ", ") + part; }
    }
    if (!read_call_args(md->params, method_args, {}, call.params, why, method, CallKind::Method)) return false;
    e.methods.push_back(call);
    return true;
}

static thread_local size_t t_var_at = 0;
static thread_local bool t_var_live = false;
struct Importer {
    Project p;
    // p.object(id) with an index: a script can make a hundred thousand objects in loops. The importer only appends
    // objects and takes the last ones away again; a hit is checked, and the index is rebuilt when the end has changed.
    mutable std::unordered_map<std::string, size_t> index_;
    mutable size_t indexed_ = 0;
    void reindex() const {
        index_.clear();
        for (size_t i = 0; i < p.objects.size(); ++i) index_[p.objects[i].id] = i;
        indexed_ = p.objects.size();
    }
    const ObjectEntry* obj(const std::string& id) const {
        const auto& objects = p.objects;
        bool stale = indexed_ > objects.size();
        if (!stale && indexed_ > 0) {  // is the last object that was indexed still there?
            auto last = index_.find(objects[indexed_ - 1].id);
            stale = last == index_.end() || last->second != indexed_ - 1;
        }
        if (stale) reindex();
        for (; indexed_ < objects.size(); ++indexed_) index_[objects[indexed_].id] = indexed_;
        auto it = index_.find(id);
        if (it == index_.end()) return nullptr;
        if (it->second < objects.size() && objects[it->second].id == id) return &objects[it->second];
        reindex();  // an object was renamed
        it = index_.find(id);
        return it == index_.end() ? nullptr : &objects[it->second];
    }
    ObjectEntry* obj(const std::string& id) { return const_cast<ObjectEntry*>(static_cast<const Importer*>(this)->obj(id)); }
    // Project::unique_id (line1, line2, ...) without looking at every object each time; forgotten when objects are taken away
    std::map<std::string, std::pair<std::string, size_t>> id_hints_;
    std::string fresh_id(const std::string& type) {
        auto& hint = id_hints_[type];
        if (hint.first.empty()) {
            std::string id = p.unique_id(type);
            size_t digits = id.size();
            while (digits > 0 && std::isdigit((unsigned char)id[digits - 1])) --digits;
            hint = {id.substr(0, digits), (size_t)std::atoll(id.c_str() + digits)};
            return id;
        }
        size_t n = hint.second + 1;
        while (obj(hint.first + std::to_string(n))) ++n;
        hint.second = n;
        return hint.first + std::to_string(n);
    }
    // Which objects name an object in their parameters or methods (a.next_to(b): a names b), kept up to date as objects are
    // defined and changed. Never forgets (a stale entry only makes one more Call step). See post_statement.
    std::unordered_map<std::string, std::set<std::string>> named_by_;
    size_t named_scanned_ = 0;
    template <class F> void each_ref(const ObjectEntry& x, F&& f) const {
        auto scan = [&](const std::string& t) {
            for (size_t i = 0; i < t.size();) {
                if (std::isalpha((unsigned char)t[i]) || t[i] == '_') {
                    size_t j = i;
                    while (j < t.size() && (std::isalnum((unsigned char)t[j]) || t[j] == '_')) ++j;
                    std::string w = t.substr(i, j - i);
                    if (w != x.id && obj(w)) f(w);
                    i = j;
                } else ++i;
            }
        };
        if (x.type == "always_redraw") return;  // (built again every frame: it reads the objects as they are then)
        scan(x.params.dump());
        for (auto& m : x.methods)
            if (m.name != "add_updater") scan(m.params.dump());
    }
    void note_refs(const ObjectEntry& x) { each_ref(x, [&](const std::string& w) { named_by_[w].insert(x.id); }); }
    void scan_refs() {
        if (named_scanned_ > p.objects.size()) { named_by_.clear(); named_scanned_ = 0; }
        for (; named_scanned_ < p.objects.size(); ++named_scanned_) note_refs(p.objects[named_scanned_]);
    }
    size_t position(const std::string& id) const { auto* o = obj(id); return o ? (size_t)(o - p.objects.data()) : (size_t)-1; }
    // Has an object that was defined after `id` (or after a member of it) already read it? Then a method called on it now
    // must not be folded into its definition: the reader was built from the object as it was (Manim runs statements in order).
    // A plain VGroup(a, b) without methods does not read its members, it is them: what reads the group counts instead.
    bool read_since_defined(const std::string& id) {
        scan_refs();
        std::set<std::string> same = {id};
        std::vector<std::string> todo = {id};
        auto plain_group = [](const ObjectEntry& x) { return (x.type == "VGroup" || x.type == "Group") && x.methods.empty() && x.params.size() <= 1; };
        for (size_t k = 0; k < todo.size() && k < 4096; ++k) {
            const std::string s = todo[k];
            const ObjectEntry* so = obj(s);
            if (!so) continue;
            if (so->type == "VGroup" || so->type == "Group" || so->type == "VDict")
                each_ref(*so, [&](const std::string& w) { if (same.insert(w).second) todo.push_back(w); });  // its members move with it
            auto it = named_by_.find(s);
            if (it == named_by_.end()) continue;
            const size_t at = position(s);
            for (auto& reader : it->second) {
                if (same.count(reader)) continue;
                const ObjectEntry* r = obj(reader);
                if (!r || position(reader) < at) continue;
                if (plain_group(*r)) { same.insert(reader); todo.push_back(reader); continue; }
                return true;
            }
        }
        return false;
    }
    // Was `id` (or a group that holds it) copied since it was defined? copy() takes the updaters, the target and the saved
    // state along (copy.deepcopy), so a call that changes those afterwards must not be folded into the definition either.
    bool copied_since_defined(const std::string& id) {
        scan_refs();
        std::set<std::string> same = {id};
        std::vector<std::string> todo = {id};
        const size_t at = position(id);
        for (size_t k = 0; k < todo.size() && k < 4096; ++k) {
            auto it = named_by_.find(todo[k]);
            if (it == named_by_.end()) continue;
            for (auto& reader : it->second) {
                const ObjectEntry* r = obj(reader);
                if (!r || same.count(reader) || position(reader) < at) continue;
                if (r->type == "copy" || r->type == "deepcopy") return true;
                if ((r->type == "VGroup" || r->type == "Group") && same.insert(reader).second) todo.push_back(reader);
            }
        }
        return false;
    }
    std::vector<std::string>* notes;
    std::string pending_label;
    int add_counter_ = 0;  // order of the self.add(...) calls that make objects visible from the start
    int calls_unrolled_ = 0;
    int code_lines = 0;

    void note(const std::string& s) { if (notes) notes->push_back(s); }

    bool skip_section_ = false;  // next_section(skip_animations=True): the plays and waits from here on write no frames
    Step& new_step(StepKind k) {
        Step st;
        st.kind = k;
        st.skip = skip_section_ && (k == StepKind::Wait || k == StepKind::Play);
        st.label = pending_label;
        pending_label.clear();
        p.steps.push_back(st);
        take_defines();
        return p.steps.back();
    }
    void take_defines() {
        if (p.steps.empty()) return;
        for (auto& id : pending_defines_) p.steps.back().defines.push_back(id);
        pending_defines_.clear();
    }

    void keep_as_code(const std::string& text_in, const std::string& why) {
        std::string text = text_in;
        if (!frame_id_.empty()) {  // auto_zoom is a method of the camera, not of its frame (the frame object stands in for self.camera.frame)
            const std::string from = frame_id_ + ".auto_zoom(";
            for (size_t at = 0; (at = text.find(from, at)) != std::string::npos;) {
                if (at > 0 && (is_ident_char(text[at - 1]) || text[at - 1] == '.')) { at += from.size(); continue; }
                text.replace(at, from.size(), "self.camera.auto_zoom(");
            }
        }
        ++code_lines;
        note("kept as Python: " + trim(text).substr(0, 70) + (why.empty() ? "" : "   (" + why + ")"));
        if (mark_ != std::string::npos && mark_ < p.objects.size()) {  // objects made for this statement
            for (size_t i = mark_; i < p.objects.size(); ++i)
                pending_defines_.erase(std::remove(pending_defines_.begin(), pending_defines_.end(), p.objects[i].id), pending_defines_.end());
            p.objects.resize(mark_);
        id_hints_.clear();
        }
        // objects defined since that step are built just before the next step: a new step keeps the script's order
        if (!p.steps.empty() && p.steps.back().kind == StepKind::Code && pending_label.empty() && pending_defines_.empty()) {
            p.steps.back().code += "\n" + text;
            return;
        }
        Step& st = new_step(StepKind::Code);
        st.duration = 0;
        st.code = text;
    }

    std::vector<std::string> object_ids() const {
        std::vector<std::string> ids;
        for (auto& o : p.objects) ids.push_back(o.id);
        return ids;
    }
    void check_object(const std::string& ref) {
        std::string id = ref.substr(0, ref.find_first_of("[."));  // "t[0]", "ax.x_axis": the object is t, ax
        if (id.empty() || obj(id)) return;
        issue("no object named '" + id + "'." + did_you_mean(id, object_ids()));
    }
    std::string object_type_of(std::string id) const {  // c = chart.copy(): c is a BarChart
        for (int k = 0; k < 20; ++k) {
            auto* o = obj(id);
            if (!o) break;
            if (o->type != "copy" || !o->params.contains("mobject") || !o->params["mobject"].is_string()) return o->type;
            id = o->params["mobject"].get<std::string>();
        }
        return "";
    }
    // "t[0].set_color(RED)" -> "t[0]" and what follows the dot. The target is an object of the script, or a part of one.
    bool split_target(const std::string& line, std::string& target, size_t& rest) const {
        size_t i = 0;
        while (i < line.size() && is_ident_char(line[i])) ++i;
        if (i == 0 || (!any_owner_ && !obj(line.substr(0, i)))) return false;
        for (;;) {
            if (i < line.size() && line[i] == '[') {
                size_t close = line.find(']', i);
                if (close == std::string::npos) return false;
                i = close + 1;
                continue;
            }
            bool member = false;
            std::string base_type;
            base_type = object_type_of(line.substr(0, line.find_first_of("[.")));
            {
                size_t acc_end = 0;
                if (i < line.size() && line[i] == '.' && accessor_call(line, i, base_type, acc_end) && acc_end < line.size() &&
                    (line[acc_end] == '.' || line[acc_end] == '[')) { i = acc_end; continue; }
                if (i + 12 < line.size() && submobjects_at(line, i)) { i += 12; continue; }
            }
            bool is_graph = base_type == "Graph" || base_type == "DiGraph", is_variable = base_type == "Variable";
            bool is_poly = base_type == "Polyhedron" || base_type == "Tetrahedron" || base_type == "Octahedron" || base_type == "Icosahedron" ||
                           base_type == "Dodecahedron" || base_type == "ConvexHull3D";
            for (auto m : {".x_axis", ".y_axis", ".z_axis", ".target", ".display_frame", ".vertices", ".edges", ".tracker", ".value", ".label", ".faces", ".graph"}) {
                size_t n = std::string(m).size();
                bool graph_member = (m[1] == 'v' && m[2] == 'e') || m[1] == 'e';  // g.vertices[1].set_color(RED): a key follows

                bool var_member = (m[1] == 't' && m[2] == 'r') || (m[1] == 'v' && m[2] == 'a') || m[1] == 'l';
                bool poly_member = m[1] == 'f' || m[1] == 'g';  // o.faces[2].set_color(YELLOW), o.graph[0].set_color(RED)
                if ((graph_member && !is_graph) || (var_member && !is_variable) || (poly_member && !is_poly)) continue;
                if (line.compare(i, n, m) == 0 && i + n < line.size() && (line[i + n] == '.' || ((graph_member || poly_member || var_member) && line[i + n] == '['))) { i += n; member = true; }
            }
            for (auto m : {".target", ".saved_state"}) {  // a.target.shift(UP), a.target[0].set_color(RED), a.saved_state.set_color(RED)
                size_t n = std::string(m).size();
                if (line.compare(i, n, m) == 0 && i + n < line.size() && (line[i + n] == '.' || line[i + n] == '[')) { i += n; member = true; }
            }
            for (auto m : {".bars", ".horizontal_parts", ".vertical_parts", ".title", ".stream_lines"}) {  // chart.bars[0].set_color(GREEN), space.horizontal_parts[0]...
                size_t n = std::string(m).size();
                bool mine = base_type == (m[1] == 'b' ? "BarChart" : m[1] == 's' ? "StreamLines" : "SampleSpace");
                if (mine && !member && line.compare(i, n, m) == 0 && i + n < line.size() && (line[i + n] == '.' || line[i + n] == '[')) { i += n; member = true; }
            }
            if (!member && (base_type == "Rectangle" || base_type == "Square" || base_type == "RoundedRectangle" || base_type == "SurroundingRectangle" || base_type == "BackgroundRectangle") && line.compare(i, 11, ".grid_lines") == 0 && i + 11 < line.size() &&
                (line[i + 11] == '.' || line[i + 11] == '[')) {
                i += 11;  // r.grid_lines.set_stroke(width=1), r.grid_lines[0].set_color(RED)
                member = true;
            }
            if (!member && base_type == "SVGMobject" && line.compare(i, 19, ".id_to_vgroup_dict[") == 0) { i += 18; member = true; }
            if (!member) {  // a.tip.set_color(RED), l.label.shift(UP), l.label.frame.set_stroke(..), m.background_rectangle.set_fill(..) (as in is_object_ref)
                auto word = [&](const std::string& m) { return line.compare(i, m.size(), m) == 0 && i + m.size() < line.size() && (line[i + m.size()] == '.' || line[i + m.size()] == '['); };
                auto ends = [&](const char* m) { size_t n = std::strlen(m); return i >= n && line.compare(i - n, n, m) == 0; };
                bool labeled = base_type == "LabeledLine" || base_type == "LabeledArrow" || base_type == "LabeledPolygram";
                bool line_like = base_type != "NumberLine" && base_type != "UnitInterval" && !ends("_axis") && !ends("_axis()");
                size_t n = 0;
                if (labeled && word(".label")) n = 6;
                if (!n && (base_type == "BraceLabel" || base_type == "BraceText")) for (auto m : {".brace", ".label"}) if (!n && word(m)) n = 6;
                if (!n && (base_type == "Label"|| (labeled && ends(".label"))))
                    for (auto m : {".background_rect", ".rendered_label", ".frame"}) if (!n && word(m)) n = std::string(m).size();
                if (!n && word(".background_rectangle")) n = 21;
                if (!n && line_like && !base_type.empty()) for (auto m : {".start_tip", ".tip"}) if (!n && word(m)) n = std::string(m).size();
                if (n) { i += n; member = true; }
            }
            if (!member) {  // p.chars[1], k.code_lines[2], t.underline, m.get_part_by_tex("=")
                auto word = [&](const std::string& m) { return line.compare(i, m.size(), m) == 0 && i + m.size() < line.size() && (line[i + m.size()] == '.' || line[i + m.size()] == '['); };
                size_t n = 0;
                if (base_type == "Text" || base_type == "MarkupText" || base_type == "Paragraph") { if (word(".chars")) n = 6; }
                if (!n && base_type == "Paragraph") n = word(".lines_text") ? 11 : word(".lines_chars") ? 12 : 0;
                else if (base_type == "Code") { for (auto m : {".code_lines", ".line_numbers", ".background"}) if (!n && word(m)) n = std::string(m).size(); }
                else if (base_type == "Title" && word(".underline")) n = 10;
                if (!n && (base_type == "MathTex" || base_type == "Tex" || base_type == "Title" || base_type == "BulletedList") &&
                    line.compare(i, 17, ".get_part_by_tex(") == 0) {
                    size_t close = match_bracket(line, i + 16);
                    if (close != std::string::npos && close + 1 < line.size() && (line[close + 1] == '.' || line[close + 1] == '[')) n = close + 1 - i;
                }
                if (n) { i += n; member = true; }
            }
            if (!member) {  // ax.get_x_axis().set_color(RED), ax.axes, plane.background_lines, nl.numbers, ax.x_axis.ticks (as in is_object_ref)
                auto word = [&](const std::string& m) { return line.compare(i, m.size(), m) == 0 && i + m.size() < line.size() && (line[i + m.size()] == '.' || line[i + m.size()] == '['); };
                auto ends = [&](const char* m) { size_t n = std::strlen(m); return i >= n && line.compare(i - n, n, m) == 0; };
                bool system = base_type == "Axes" || base_type == "ThreeDAxes" || base_type == "NumberPlane" || base_type == "ComplexPlane" || base_type == "PolarPlane";
                bool plane = base_type == "NumberPlane" || base_type == "ComplexPlane", line_type = base_type == "NumberLine" || base_type == "UnitInterval";
                bool after_axis = false;
                for (auto m : {".x_axis", ".y_axis", ".z_axis", ".get_x_axis()", ".get_y_axis()", ".get_z_axis()", ".get_axis(0)", ".get_axis(1)", ".get_axis(2)", ".axes[0]", ".axes[1]", ".axes[2]", ".get_axes()[0]", ".get_axes()[1]"}) after_axis = after_axis || ends(m);
                size_t n = 0;
                if (system) for (auto m : {".get_x_axis()", ".get_y_axis()", ".get_z_axis()", ".get_axes()", ".axes", ".get_axis(0)", ".get_axis(1)", ".get_axis(2)"}) if (!n && word(m)) n = std::string(m).size();
                if (plane) for (auto m : {".background_lines", ".faded_lines", ".x_lines", ".y_lines"}) if (!n && word(m)) n = std::string(m).size();
                if (line_type || after_axis) for (auto m : {".ticks", ".numbers", ".labels", ".tip", ".get_tick_marks()"}) if (!n && word(m)) n = std::string(m).size();
                for (auto m : {".start_tip", ".tip"}) if (!n && word(m)) n = std::string(m).size();
                if (base_type == "get_secant_slope_group")  // s.dx_line.set_color(..), l.dot.scale(2), p.coordinate_labels.set_color(..)
                    for (auto m : {".dx_line", ".df_line", ".dx_label", ".df_label", ".secant_line"}) if (!n && word(m)) n = std::string(m).size();
                if (base_type == "get_graph_label" && word(".dot")) n = 4;
                if (system && word(".coordinate_labels")) n = 18;
                if (n) { i += n; member = true; }
            }
            if (!member) break;
        }
        if (i >= line.size() || line[i] != '.' || !is_object_ref(line.substr(0, i))) return false;
        target = line.substr(0, i);
        rest = i + 1;
        return true;
    }
    // The objects made while a statement is read (VGroup(Circle(), Square()) makes two) go away again when the
    // statement turns out to be one the editor cannot use.
    bool any_owner_ = false;  // always_redraw(lambda: ax.plot(...)): the objects of the scene are not known here
    size_t mark_ = std::string::npos;
    std::vector<std::string> pending_defines_;  // built just before the next step
    std::set<std::string> inline_ids_;
    // obj.add(Dot(...)) that becomes a Call step: the objects written inside the call, in the order they were made.
    // post_statement reads the call first and call_statement reads it again: it names the same objects in the step's text
    // (the engine reads only names there) and does not make them twice.
    struct InlineMade { std::string expr, id; bool used = false; };
    std::vector<InlineMade> inline_made_;
    bool inline_record_ = false, inline_reuse_ = false;
    int inline_depth_ = 0;
    bool inline_object(const std::string& expr, std::string& id) {
        if (inline_reuse_ && inline_depth_ == 0)
            for (auto& m : inline_made_) if (!m.used && m.expr == trim(expr)) { m.used = true; id = m.id; return true; }
        ++inline_depth_;
        bool ok = false;
        try { ok = inline_object_make(expr, id); } catch (...) { --inline_depth_; throw; }
        --inline_depth_;
        if (ok && inline_record_ && inline_depth_ == 0) { inline_made_.push_back({trim(expr), id, inline_reuse_}); }
        return ok;
    }
    bool inline_object_make(const std::string& expr, std::string& id) {
        size_t pos = 0;
        std::string type, args;
        if (!read_call(expr, pos, type, args)) return false;
        auto* def = Registry::get().mobject(type);
        std::string target;
        size_t rest = 0;
        if (!def && split_target(expr, target, rest)) {  // dot.copy(), ax.plot(...)
            size_t q = rest;
            std::string method, margs;
            if (!read_call(expr, q, method, margs)) return false;
            def = Registry::get().mobject(method);
            if (!def || def->mobject_method.empty()) return false;
            type = method;
        } else if (!def || !def->mobject_method.empty()) return false;
        id = fresh_id(type);
        while (inline_ids_.count(id)) id += "_";  // an outer constructor that is still being read has this name already
        inline_ids_.insert(id);
        std::string why;
        size_t before = p.objects.size();
        if (!object_statement(id + " = " + expr, why) || p.objects.size() <= before || p.objects.back().id != id) return false;
        if ((type == "remove_vertices" || type == "remove_edges") && is_object_ref(target) && rest < expr.size()) {  // ... and the graph loses them
            size_t q = rest;
            std::string method, margs;
            if (read_call(expr, q, method, margs)) statement(expr.substr(0, q), expr.substr(0, q));
        }
        return true;
    }
    // Every parameter that refers to other objects must name an existing one.
    void check_refs(const std::vector<ParamDef>& defs, const json& params) {
        for (auto& d : defs) {
            if (!params.contains(d.name)) continue;
            auto& v = params[d.name];
            if (d.kind == PK::Mobject && v.is_string()) check_object(v.get<std::string>());
            if (d.kind == PK::MobjectList && v.is_array())
                for (auto& x : v) {
                    if (!x.is_string()) continue;
                    std::string t = trim(x.get<std::string>());
                    if (!t.empty() && (t[0] == '"' || t[0] == '\'')) continue;  // VDict.remove("key")
                    if (!t.empty() && t[0] == '{') {                              // VDict.add({"key": obj})
                        for (auto& [k, val] : mc_dict_values(t)) check_object(val);
                        continue;
                    }
                    check_object(t);
                }
        }
    }
    static bool looks_like_class(const std::string& n) {
        return !n.empty() && std::isupper((unsigned char)n[0]) && n.find('.') == std::string::npos;
    }

    // self.set_camera_orientation(phi=75 * DEGREES, theta=30 * DEGREES), self.move_camera(...), ...
    bool camera_statement(const std::string& method, const std::string& args, std::string& why) {
        auto parts = split_args(args);
        Step st;
        st.kind = StepKind::Camera;
        st.method = method;
        if (method.find("fixed_") != std::string::npos) {
            std::vector<std::string> ids;
            for (auto& part : parts) {
                std::string k, v;
                if (method == "add_fixed_orientation_mobjects" && split_keyword(part, k, v) && (k == "use_static_center_func" || k == "center_func")) {
                    Value val = eval(v);
                    if (k == "use_static_center_func") {
                        if (val.kind != Value::Bool) { why = "use_static_center_func is not True or False"; return false; }
                        if (val.b) st.params[k] = true;
                    } else if (val.kind != Value::None) {  // lambda: point, worked out once: the object stays at that point
                        std::string body = trim(v);
                        if (!starts_with(body, "lambda")) { why = "center_func is not a lambda"; return false; }
                        size_t colon = body.find(':');
                        Vec3 point;
                        Value pv = colon == std::string::npos ? Value() : eval(trim(body.substr(colon + 1)));
                        if (colon == std::string::npos || trim(body.substr(6, colon - 6)) != "" || !as_vec(pv, point)) { why = "center_func is not a lambda that gives a fixed point"; return false; }
                        st.params[k] = {point.x, point.y, point.z};
                    }
                } else ids.push_back(part);
            }
            if (!ids_known(ids)) { why = "objects the editor does not know"; return false; }
            st.objects = ids;
        } else {
            std::vector<std::string> order;
            if (method == "set_camera_orientation" || method == "move_camera") order = {"phi", "theta", "gamma", "zoom", "focal_distance", "frame_center"};
            else if (method == "begin_ambient_camera_rotation") order = {"rate", "about"};
            else if (method == "stop_ambient_camera_rotation") order = {"about"};
            else if (method == "begin_3dillusion_camera_rotation") order = {"rate", "origin_phi", "origin_theta"};
            else if (method == "light_source.move_to" || method == "light_source.shift") order = {"point"};
            else if (method == "should_apply_shading") order = {"value"};
            for (size_t i = 0; i < parts.size(); ++i) {
                std::string k, v;
                if (!split_keyword(parts[i], k, v)) {
                    if (i >= order.size()) { why = "too many arguments"; return false; }
                    k = order[i]; v = parts[i];
                }
                Value val = eval(v);
                Vec3 point;
                if (k == "run_time" && method == "move_camera" && val.kind == Value::Num) { st.run_time = val.n; continue; }
                if (k == "rate_func" && method == "move_camera") {  // the play's rate_func: smooth by default
                    std::string n = val.s;
                    for (auto prefix : {"rate_functions.", "rf.", "manim.rate_functions."})
                        if (starts_with(n, prefix)) n = n.substr(std::string(prefix).size());
                    if (val.kind != Value::Ident || !has_rate_func(n)) { why = "rate_func is not a rate function of Manim"; return false; }
                    st.rate_func = n;
                    continue;
                }
                if (k == "added_anims" && method == "move_camera") {  // the animations that play while the camera moves
                    std::string list = trim(v);
                    if (list.size() < 2 || list[0] != '[') { why = "added_anims is not a list"; return false; }
                    for (auto& expr : split_args(list.substr(1, list.size() - 2))) {
                        AnimEntry a;
                        if (!animation(trim(expr), a, why)) return false;
                        st.anims.push_back(a);
                    }
                    if (!st.anims.empty()) st.kind = StepKind::Play;
                    continue;
                }
                if (std::find(order.begin(), order.end(), k) == order.end()) { why = "'" + k + "' is not supported here"; return false; }
                if (val.kind == Value::None) continue;
                if (k == "frame_center" && val.kind == Value::Ident && ids_known({trim(v)})) { st.params[k] = trim(v); continue; }  // frame_center=sphere: its centre
                if (k == "frame_center" || k == "point") {
                    if (!as_vec(val, point)) { why = k + " is not a point"; return false; }
                    st.params[k] = {point.x, point.y, point.z};
                } else if (k == "about") {
                    if (val.kind != Value::Str) { why = "about is not a string"; return false; }
                    st.params[k] = val.s;
                } else {
                    if (val.kind != Value::Num) { why = k + " is not a number"; return false; }
                    st.params[k] = val.n;
                }
            }
        }
        st.label = pending_label;
        pending_label.clear();
        p.steps.push_back(st);
        take_defines();
        if (!p.three_d && method != "activate_zooming") { p.three_d = true; note("the scene uses " + method + ": treated as a ThreeDScene"); }
        return true;
    }

    bool ids_known(const std::vector<std::string>& ids) const {
        for (auto& i : ids) {
            std::string base;
            if (!is_object_ref(i, &base) || !obj(base)) return false;
        }
        return !ids.empty();
    }
    // The object is built where the script defines it: before the first step, or just before the next one.
    void define(const ObjectEntry& e) {
        if (auto* old = obj(e.id)) {
            *old = e;
            note_refs(*old);
            for (auto& st : p.steps) st.defines.erase(std::remove(st.defines.begin(), st.defines.end(), e.id), st.defines.end());
            pending_defines_.erase(std::remove(pending_defines_.begin(), pending_defines_.end(), e.id), pending_defines_.end());
        } else p.objects.push_back(e);
        if (!p.steps.empty()) pending_defines_.push_back(e.id);
    }

    // Graph(...): what the text alone does not give (a layout that is a function, a comprehension among the options) is noted,
    // so that the script is run
    void graph_arguments(const std::string& id, const std::string& args) {
        auto given = split_args(args);
        for (size_t i = 0; i < given.size(); ++i) {
            std::string a = trim(given[i]), value = a;
            size_t eq = a.find('=');
            const bool keyword = eq != std::string::npos && is_valid_identifier(trim(a.substr(0, eq)));
            if (keyword) value = trim(a.substr(eq + 1));
            const bool layout = keyword ? trim(a.substr(0, eq)) == "layout" : i == 4;
            if (layout && !value.empty() && value != "None" && value[0] != '"' && value[0] != '\'' && value[0] != '{') note(id + ": the layout " + value.substr(0, 40) + " is a function");
            else if (value.find(" for ") != std::string::npos && value.find(" in ") != std::string::npos) note(id + ": " + a.substr(0, 60) + " is computed");
        }
    }
    // name = Class(args).post(...)...
    bool object_statement(const std::string& line, std::string& why) {
        size_t eq = line.find('=');
        if (eq == std::string::npos) return false;
        std::string id = trim(line.substr(0, eq));
        if (!is_valid_identifier(id)) return false;
        std::string rhs = trim(line.substr(eq + 1));
        size_t pos = 0;
        std::string type, args, owner;
        const MobjectDef* def = nullptr;
        if (split_target(rhs, owner, pos)) {  // graph = ax.plot(...), d2 = dot.copy(), part = tex[0].copy()
            if (!read_call(rhs, pos, type, args)) return false;
            def = Registry::get().mobject(type);
            if (def && type == "get_vector") {  // NumberPlane / PolarPlane.get_vector makes an Arrow; Line.get_vector is a vector (a number, not an object)
                auto* o = obj(owner);
                if (!o || (o->type != "NumberPlane" && o->type != "ComplexPlane" && o->type != "PolarPlane" && o->type != "ArrowVectorField")) def = nullptr;
            }
            if (!def || def->mobject_method.empty()) {
                why = "." + type + "() does not make an object the editor knows";
                std::vector<std::string> names;
                for (auto& m : Registry::get().mobjects()) if (!m.mobject_method.empty()) names.push_back(m.name);
                std::string hint = did_you_mean(type, names);
                static const std::set<std::string> getters = {  // s = line.get_start(): Manim's getters, read as values by the caller
                    "get_start", "get_end", "get_center", "get_top", "get_bottom", "get_left", "get_right", "get_corner", "get_edge_center",
                    "get_critical_point", "get_x", "get_y", "get_z", "get_width", "get_height", "get_midpoint", "get_boundary_point",
                    "get_center_of_mass", "get_all_points", "get_anchors", "get_angle", "get_length", "get_value", "get_color",
                    "get_fill_color", "get_stroke_color", "get_fill_opacity", "get_stroke_width", "get_stroke_opacity", "get_vertices",
                    "get_nadir", "get_zenith", "get_arc_center", "get_arc_length", "get_slope", "get_unit_vector", "get_vector",
                    "get_num_points", "get_num_curves", "get_first_point", "get_last_point", "get_start_and_end", "get_direction",
                    "get_projection", "get_tip", "get_tips", "get_origin", "get_unit_size", "get_x_unit_size", "get_y_unit_size",
                    "get_start_anchors", "get_end_anchors", "get_coord", "get_axes", "get_axis", "get_x_axis", "get_y_axis", "get_z_axis",
                    "get_tick_range", "get_tick_marks", "get_family"};
                // (names Manim has, close to one that makes an object: a value or a part, no typo)
                static const std::set<std::string> real{"add_braces_and_labels", "add_highlighted_cell", "get_axes", "get_center", "get_col_labels", "get_color",
                    "get_edges", "get_fill_color", "get_labels", "get_num_curves", "get_row_labels", "get_stroke_color", "get_subdivision_braces_and_labels",
                    "get_tex", "get_tick", "get_top", "get_unit_vector", "get_x_axis_label", "get_y_axis_label", "get_z_axis_label"};
                if (!hint.empty() && !real.count(type) && !getters.count(type) && !is_accessor_name(type) && !is_live_member(type) && !real_getter(type)) issue("no method '" + type + "'." + hint);
                return false;
            }
        } else {
            pos = 0;
            if (!read_call(rhs, pos, type, args)) return false;
            def = Registry::get().mobject(type);
            if (def && !def->mobject_method.empty()) def = nullptr;  // plot(...) on its own is not a class
        }
        if (!def) {
            why = type + " is not a Manim mobject class";
            if (looks_like_class(type) && !Registry::get().animation(type)) {
                std::vector<std::string> names;
                for (auto& m : Registry::get().mobjects()) names.push_back(m.name);
                std::string hint = did_you_mean(type, names);
                if (!hint.empty()) issue("no Manim class named '" + type + "'." + hint);
            }
            return false;
        }
        ObjectEntry e;
        e.id = id;
        e.type = type;
        e.params = Registry::get().default_params(def->params);
        if ((def->name == "NumberLine" || def->name == "Axes") && (p.frame_width > 0 || p.frame_height > 0)) {  // the default range is the frame's
            const int rx = (int)std::nearbyint((p.frame_width > 0 ? p.frame_width : 128.0 / 9) / 2), ry = (int)std::nearbyint((p.frame_height > 0 ? p.frame_height : 8.0) / 2);
            e.params["x_range"] = json::array({-rx, rx, 1});
            if (def->name == "Axes") e.params["y_range"] = json::array({-ry, ry, 1});
        }
        if (!owner.empty()) e.params["mobject"] = owner;
        if (!read_call_args(def->params, args, owner.empty() ? std::set<std::string>{} : std::set<std::string>{"mobject"}, e.params, why, type,
                            owner.empty() ? CallKind::Mobject : CallKind::Method))
            return false;
        if (!t_default_template.empty() && def->param("tex_template") && (!e.params.contains("tex_template") || e.params["tex_template"].is_null()))
            e.params["tex_template"] = t_default_template;  // config.tex_template
        check_refs(def->params, e.params);
        while (pos < rhs.size()) {  // .scale(..).move_to(..)
            if (rhs[pos] != '.') { why = "cannot read " + rhs.substr(pos); return false; }
            ++pos;
            std::string method, margs;
            const size_t dot_at = pos - 1;
            if (!read_call(rhs, pos, method, margs)) { why = "cannot read " + rhs.substr(pos - 1); return false; }
            if (!Registry::get().method(method)) {  // Circle().get_pieces(4): what was made so far gets a name, the method makes this object from it
                auto* made = Registry::get().mobject(method);
                std::string hoisted;
                if (made && !made->mobject_method.empty() && inline_object(rhs.substr(0, dot_at), hoisted)) return object_statement(id + " = " + hoisted + rhs.substr(dot_at), why);
            }
            if (!apply_method(*def, e, method, margs, why)) return false;
        }
        for (auto& call : e.methods)

            if (auto* md = Registry::get().method(call.name)) check_refs(md->params, call.params);
        if (type == "Graph" || type == "DiGraph") graph_arguments(id, args);
        pending_label.clear();  // a comment above an object is not a step label
        define(e);
        return true;
    }

    // name.scale(k) and friends, as a separate statement before the timeline starts
    bool post_statement(const std::string& line) {
        inline_made_.clear();
        struct Recording { bool& on; Recording(bool& b) : on(b) { on = true; } ~Recording() { on = false; } } recording(inline_record_);
        if (!p.steps.empty()) return false;
        size_t dot = line.find('.');
        if (dot == std::string::npos) return false;
        ObjectEntry* o = obj(trim(line.substr(0, dot)));
        if (!o) return false;
        size_t pos = dot + 1;
        std::string method, args;
        auto* def = Registry::get().mobject(o->type);
        if (!def) return false;
        ObjectEntry copy = *o;  // leave the object untouched when the call cannot be read
        const std::string oid = o->id;  // (an object written inside the call is defined while it is read: `o` is not safe after that)
        const size_t objects_before = p.objects.size();
        std::string why;
        if (line.compare(pos, 7, "target.") == 0) {  // name.target.shift(..).scale(..) after name.generate_target()
            bool generated = false;
            for (auto& c : o->methods) generated |= c.name == "generate_target";
            if (!generated) return false;
            pos += 6;
            while (pos < line.size()) {
                if (line[pos] != '.') return false;
                ++pos;
                if (!read_call(line, pos, method, args) || !apply_method(*def, copy, method, args, why)) return false;
            }
            if (!(o = obj(oid))) return false;
            *o = copy;
            note_refs(*o);
            return true;
        }
        if (!read_call(line, pos, method, args) || pos != line.size()) return false;
        // after name.generate_target() the methods kept with the object are those of name.target: a call on the object
        // itself is a step, in the script's order
        for (auto& c : o->methods) if (c.name == "generate_target") return false;
        if (!apply_method(*def, copy, method, args, why)) return false;
        if (!(o = obj(oid))) return false;
        if (p.objects.size() > objects_before) {  // r.next_to(Circle(), UP): the Circle was defined just now, after r, which reads it.
            bool reads_back = false;              // It goes in front of r (unless it reads r itself: then the call waits, below)
            const size_t at = (size_t)(o - p.objects.data());
            std::set<std::string> moved;          // the new ones, and what was defined after r that they read: r.become(b.copy()), b after r
            for (size_t i = objects_before; i < p.objects.size(); ++i) moved.insert(p.objects[i].id);
            for (size_t i = p.objects.size(); i-- > at;)
                if (moved.count(p.objects[i].id)) each_ref(p.objects[i], [&](const std::string& w) { moved.insert(w); });
            reads_back = moved.count(oid) != 0;
            if (!reads_back && at < objects_before) {
                std::stable_partition(p.objects.begin() + at, p.objects.end(), [&](const ObjectEntry& x) { return moved.count(x.id) != 0; });
                indexed_ = 0; index_.clear();
                if (!(o = obj(oid))) return false;
            }
        }
        // something was built from it already: the call is a step, in the script's order (not for what only the object itself sees)
        static const std::set<std::string> own_state = {"add_updater", "remove_updater", "clear_updaters", "suspend_updating", "resume_updating"};  // (save_state and generate_target copy the object as it is now)
        if (method == "add_updater" && starts_with(args, "lambda")) {  // lambda m, c=dot.get_center(): the value of now, so a step
            const size_t colon = top_level_word(args, ":"), eq = args.find('=');
            if (eq != std::string::npos && eq < colon && looks_live(args.substr(eq + 1, colon - eq - 1))) return false;
        }
        const bool starts_now = args.find("__animation_updater__(") != std::string::npos;  // turn_animation_into_updater(Write(words)): it takes words as it is now
        if (own_state.count(method) && !starts_now ? copied_since_defined(oid) : read_since_defined(oid)) return false;
        if (!own_state.count(method))  // turn_animation_into_updater(...) has taken its start from the object: what follows is a step
            for (auto& m : o->methods) if (m.name == "add_updater" && m.params.dump().find("__animation_updater__(") != std::string::npos) return false;
        {   // group.add(d), path.set_points_as_corners([dot.get_center(), LEFT]), c.move_to(s.get_right()) with d / dot / s defined after
            // the object: the call has to wait for it (a Call step). Every name in what the call changed is looked at.
            std::set<std::string> after;
            bool passed = false;
            for (auto& x : p.objects) {
                if (passed) after.insert(x.id);
                if (x.id == oid) passed = true;
            }
            std::function<bool(const json&)> later = [&](const json& v) -> bool {
                if (v.is_array() || v.is_object()) { for (auto& x : v) if (later(x)) return true; return false; }
                if (!v.is_string() || after.empty()) return false;
                const std::string t = v.get<std::string>();
                for (size_t i = 0; i < t.size();) {
                    if (t[i] == '"' || t[i] == '\'') { i = skip_string(t, i); continue; }
                    if (!(std::isalpha((unsigned char)t[i]) || t[i] == '_')) { ++i; continue; }
                    size_t e = i;
                    while (e < t.size() && is_ident_char(t[e])) ++e;
                    if ((i == 0 || t[i - 1] != '.') && after.count(t.substr(i, e - i))) return true;
                    i = e;
                }
                return false;
            };
            bool waits = !copy.methods.empty() && later(copy.methods.back().params);
            for (auto& [k, v] : copy.params.items()) if (!o->params.contains(k) || o->params[k] != v) waits = waits || later(v);
            if (waits) return false;
        }
        // t.move_to(line.get_end()) with the line defined after t: the place is read from an object that is built later, so
        // the call is a step too
        for (auto& [k, v] : copy.params.items()) {
            if (!v.is_object() || !v.contains("py") || !v["py"].is_string() || (o->params.contains(k) && o->params[k] == v)) continue;
            const std::string py = v["py"].get<std::string>();
            for (size_t i = 0; i < py.size();) {
                if (!is_ident_char(py[i]) || std::isdigit((unsigned char)py[i]) || (i > 0 && py[i - 1] == '.')) { ++i; continue; }
                size_t e = i;
                while (e < py.size() && is_ident_char(py[e])) ++e;
                const ObjectEntry* other = obj(py.substr(i, e - i));
                if (other && other > o) return false;
                i = e;
            }
        }
        if (!copy.methods.empty())
            if (auto* md = Registry::get().method(copy.methods.back().name)) check_refs(md->params, copy.methods.back().params);
        *o = copy;
        note_refs(*o);
        return true;
    }

    bool list_of_objects(const std::string& s) {  // [a, g[2], b.copy()]: objects of the script and their parts
        if (s.size() < 2 || s[0] != '[' || match_bracket(s, 0) != s.size() - 1) return false;
        for (auto& part : split_args(s.substr(1, s.size() - 2))) {
            std::string id = trim(part), base;
            if (id.size() > 7 && id.compare(id.size() - 7, 7, ".copy()") == 0) id.resize(id.size() - 7);
            if (!is_object_ref(id, &base) || !obj(base)) return false;
        }
        return true;
    }
    // sq.width = 3, sq.color = RED: the method that does the same. Any other name is state the script keeps on the
    // mobject (dot.t = 0): Manim's set(name=value) is setattr.
    static std::string setter_call(const std::string& name, const std::string& value, bool* known = nullptr) {
        static const std::map<std::string, std::string> setters = {
            {"width", "set(width=@)"}, {"height", "set(height=@)"}, {"depth", "set(depth=@)"}, {"color", "set_color(@)"}, {"fill_color", "set_fill(@)"},
            {"stroke_color", "set_stroke(@)"}, {"stroke_width", "set_stroke(width=@)"}, {"z_index", "set_z_index(@)"}};
        // (fill_opacity and stroke_opacity are not here: plain attributes in Manim, which draws from the rgba rows)
        auto it = setters.find(name);
        if (known) *known = it != setters.end();
        std::string call = it != setters.end() ? it->second : "set(" + name + "=@)";
        call.replace(call.find('@'), 1, value);
        return call;
    }

    // g.add(Circle()), a.next_to(Square(), UP) in a Call step: a mobject made inside the call becomes an object of the script and
    // the step names it (the text of the step is read again when it runs, where nothing can be defined any more)
    std::string hoist_call_objects(const std::string& chain) {
        std::string out;

        size_t pos = 0;
        bool changed = false;
        while (pos < chain.size()) {
            const bool dot = chain[pos] == '.';
            if (dot) ++pos;
            std::string name, args;
            if (!read_call(chain, pos, name, args)) return chain;
            std::string rebuilt;
            for (auto& part : split_args(args)) {
                std::string k, v, piece = trim(part), id;
                const std::string value = split_keyword(part, k, v) ? trim(v) : piece;
                const size_t paren = value.find('(');
                const bool made = paren != std::string::npos && paren > 0 && std::isupper((unsigned char)value[0]) && value.back() == ')' && !is_object_ref(value) &&
                                  Registry::get().mobject(value.substr(0, paren)) && name != "become";  // (become(Constructor(...)) is made when the step runs)
                const bool copied = value.find(".copy()") != std::string::npos && value.back() == ')' && !is_object_ref(value);  // b.copy().scale(0.5)
                if ((made || copied) && inline_object(value, id)) {
                    piece = (piece == value ? "" : k + "=") + id;
                    changed = true;
                }
                rebuilt += (rebuilt.empty() ? "" : ", ") + piece;
            }
            out += std::string(out.empty() && !dot ? "" : ".") + name + "(" + rebuilt + ")";
        }
        if (changed && !out.empty() && out[0] == '.' && (chain.empty() || chain[0] != '.')) out.erase(0, 1);
        return changed ? out : chain;
    }

    // obj.shift(UP).set_color(RED) after the first step: a Call step
    bool call_statement(const std::string& line) {
        std::string target;
        size_t rest = 0;
        if (!split_target(line, target, rest)) return false;
        std::vector<MethodCall> calls;
        std::string chain = trim(line.substr(rest));
        size_t add_at = starts_with(chain, "remove(") && chain.find(").add({") != std::string::npos ? chain.find(").add({") + 2 : 0;  // (d["k"] = Circle() on a key that is there)
        std::string add_call = chain.substr(add_at);
        if ((starts_with(add_call, "add({") || starts_with(add_call, "add([(") || starts_with(add_call, "add(zip(")) && chain.back() == ')') {  // VDict.add({"k": Circle()}): the constructors become objects
            size_t open = add_at + 4, close = chain[open] == 'z' ? match_bracket(chain, open + 3) : match_bracket(chain, open);
            if (close != std::string::npos) chain = chain.substr(0, open) + hoist_mapping_values(chain.substr(open, close - open + 1)) + chain.substr(close + 1);
        }
        chain = hoist_call_objects(chain);
        if (chain.find("scale(") != std::string::npos)  // arrow.scale(0.5, True), arrow.scale(factor=2)
            if (auto* o = obj(target)) {
                std::string rebuilt, name, args;
                size_t pos = 0;
                bool ok = true;
                while (ok && pos < chain.size()) {
                    if (chain[pos] == '.') ++pos;
                    if (!(ok = read_call(chain, pos, name, args))) break;
                    rebuilt += (rebuilt.empty() ? "" : ".") + name + "(" + (name == "scale" ? arrow_scale_args(o->type, args) : args) + ")";
                }
                if (ok) chain = rebuilt;
            }
        {
            struct Reading { Importer& im; Reading(Importer& i) : im(i) { im.inline_record_ = im.inline_reuse_ = true; }
                             ~Reading() { im.inline_record_ = im.inline_reuse_ = false; } } reading(*this);
            if (!method_chain_from_python(chain, calls) || calls.empty()) return false;
        }
        for (auto& m : inline_made_) {  // c.add(Dot(c.point_at_angle(1))) is the step c.add(dot_1)
            size_t at = m.used ? chain.find(m.expr) : std::string::npos;
            if (at != std::string::npos) chain.replace(at, m.expr.size(), m.id);
        }
        inline_made_.clear();
        for (auto& c : calls)
            if (auto* md = Registry::get().method(c.name)) check_refs(md->params, c.params);
        Step& st = new_step(StepKind::Call);
        st.objects = {target};
        st.code = chain;
        return true;
    }

    // ------------------------------------------------------------ variables, loops, conditions
    // The importer does not run Python: it unrolls. A variable is the text it stands for (`r = 2`, `p = ax.c2p(1, 2)`,
    // `colors = [RED, BLUE]`, `f = lambda x: x**2`, an object made in a loop), put in place wherever the name is used;
    // a `for` loop is its body once per item; an `if` is the branch its condition selects.
    struct SrcLine { std::string rel, line; int indent = 0, no = 0; bool comment = false; };
    struct Var {
        std::string text; std::vector<std::string> params; bool is_lambda = false;
        // def f(a, b=2): several statements. A call runs the statements in place (see call_function).
        bool is_function = false, emitted = false;
        std::vector<std::string> defaults;  // per parameter; "" = required
        std::vector<SrcLine> lines;         // the def line and its body
        std::string kwargs;                 // the name of a **kwargs parameter
        std::string ctor_of, self_name;     // the __init__ of a class of the script, and what `self` is called in it
        size_t at = t_var_at, seen = t_var_at;  // the statement it was made at; how far changed_since() has looked
        bool live = t_var_live;                 // made while a function is read that runs at every frame
        int reads = -1;                         // a value read from an object (dot.get_center()): 1, not: 0, not known yet: -1
    };
    // ---- classes of the script that are mobjects (class Box(VGroup)): __init__ is a function that returns the object,
    // a method `m` the function Box__m(object, ...); `self.rect = ...` is remembered per object, so box.rect is that object.
    struct ClassInfo { std::string base; std::set<std::string> methods; };
    std::map<std::string, ClassInfo> classes_;
    std::set<std::string> class_methods_;                                // every method name, to find calls quickly
    std::map<std::string, std::string> obj_class_;                       // object id -> class
    std::map<std::string, std::map<std::string, std::string>> attrs_;    // object id -> attribute -> what it stands for
    std::vector<std::map<std::string, std::string>> ctor_attrs_;         // of the constructors that are running
    std::vector<std::pair<std::string, std::string>> ctor_stack_;        // their class and `self` name
    static std::string unwrapped(std::string t) {
        t = trim(t);
        while (t.size() >= 2 && t[0] == '(' && match_bracket(t, 0) == t.size() - 1) t = trim(t.substr(1, t.size() - 2));
        return t;
    }
    // a = Box("one"): the object the constructor made (labeledbox_0) takes the name the script gives it, when it was made
    // by this very statement and the name is free. Returns the name the object has afterwards.
    size_t stmt_objects_ = 0, stmt_steps_ = 0;
    bool calls_later_ = false;  // subst leaves the calls of the script's functions to expand_calls
    std::string adopt(const std::string& name, const std::string& id) {
        if (id == name || fn_depth_ > 0 || !loop_stack.empty() || !is_valid_identifier(id) || !is_valid_identifier(name) || obj(name) ||
            !obj_class_.count(id))
            return id;
        size_t at = 0;
        while (at < p.objects.size() && p.objects[at].id != id) ++at;
        if (at >= p.objects.size() || at < stmt_objects_) return id;
        const std::regex word("\\b" + id + "\\b");
        auto renamed = [&](const std::string& t) { return std::regex_replace(t, word, name); };
        auto in_json = [&](json& j) { j = json::parse(renamed(j.dump())); };
        for (size_t i = stmt_objects_; i < p.objects.size(); ++i) {
            auto& o = p.objects[i];
            if (o.id == id) { o.id = name; indexed_ = 0; index_.clear(); named_by_.clear(); named_scanned_ = 0; }
            in_json(o.params);
            for (auto& m : o.methods) in_json(m.params);
        }
        for (size_t i = stmt_steps_; i < p.steps.size(); ++i) {
            auto& st = p.steps[i];
            for (auto& x : st.objects) x = renamed(x);
            for (auto& x : st.defines) x = renamed(x);
            for (auto& a : st.anims) in_json(a.params);
            st.code = renamed(st.code);
            in_json(st.params);
        }
        for (auto& x : pending_defines_) if (x == id) x = name;
        if (auto c = obj_class_.find(id); c != obj_class_.end()) { obj_class_[name] = c->second; obj_class_.erase(id); }
        if (auto a = attrs_.find(id); a != attrs_.end()) { attrs_[name] = a->second; attrs_.erase(id); }
        return name;
    }
    // box.rect, box.inner.label: followed through the attributes; `pos` is moved behind what was read
    bool attribute(const std::string& s, const std::string& id, size_t& pos, std::string& value) {
        if (attrs_.empty() && ctor_attrs_.empty()) return false;
        auto var = vars.find(id);
        std::string cur = var != vars.end() && !var->second.is_function && !var->second.is_lambda ? unwrapped(var->second.text) : id;
        bool any = false, first = true;
        while (pos < s.size() && s[pos] == '.') {
            size_t q = pos + 1;
            while (q < s.size() && is_ident_char(s[q])) ++q;
            if (q == pos + 1 || (q < s.size() && s[q] == '(')) break;
            std::string name = s.substr(pos + 1, q - pos - 1);
            if (live_attrs_.count(name)) break;
            const std::map<std::string, std::string>* m = nullptr;
            if (first && !ctor_stack_.empty() && id == ctor_stack_.back().second && ctor_attrs_.back().count(name)) m = &ctor_attrs_.back();
            else if (auto it = attrs_.find(cur); it != attrs_.end() && it->second.count(name)) m = &it->second;
            if (!m) break;
            cur = unwrapped(m->at(name));
            pos = q;
            any = true;
            first = false;
        }
        if (any) value = cur;
        return any;
    }
    std::string class_of(const std::string& base) {
        if (!ctor_stack_.empty() && base == ctor_stack_.back().second) return ctor_stack_.back().first;
        auto it = obj_class_.find(unwrapped(subst(base)));
        return it == obj_class_.end() ? std::string() : it->second;
    }
    // box.highlight(YELLOW) -> Box__highlight(box, YELLOW), for the methods the script's classes define
    std::string class_calls(std::string s) {
        if (class_methods_.empty()) return s;
        for (size_t at = s.find(".animate"); at != std::string::npos; at = s.find(".animate", at + 1)) {  // box.animate(run_time=2).grow(2)
            size_t b = at, pos = at + 8;
            while (b > 0 && (is_ident_char(s[b - 1]) || s[b - 1] == '.')) --b;
            const std::string base = s.substr(b, at - b), cls = base.empty() ? "" : class_of(base);
            if (cls.empty()) continue;
            std::string options;
            if (pos < s.size() && s[pos] == '(') {
                const size_t close = match_bracket(s, pos);
                if (close == std::string::npos) break;
                options = s.substr(pos + 1, close - pos - 1);
                pos = close + 1;
            }
            while (pos < s.size() && s[pos] == '.') {
                size_t next = pos + 1;
                std::string method, args, found;
                if (!read_call(s, next, method, args)) break;
                for (std::string c = cls; !c.empty() && classes_.count(c); c = classes_[c].base) if (classes_[c].methods.count(method)) { found = c; break; }
                if (found.empty()) { pos = next; continue; }
                if (auto over = overrides_.find(found + "__" + method); over != overrides_.end()) {  // @override_animate(grow): that method makes the animation
                    std::string given;
                    for (auto& o : split_args(options)) { std::string k, v; if (split_keyword(o, k, v)) given += (given.empty() ? "" : ", ") + ("\"" + k + "\": ") + v; }
                    s = s.substr(0, b) + found + "__" + over->second + "(" + base + (trim(args).empty() ? "" : ", " + args) + ", anim_args={" + given + "})" + s.substr(next);
                    break;
                }
                std::vector<std::string> values = {base};
                bool plain = true;
                auto& f = vars[found + "__" + method];
                for (auto& a : split_args(args)) { std::string k, v; plain = plain && !split_keyword(a, k, v); values.push_back(trim(a)); }
                for (size_t k = values.size(); k < f.defaults.size(); ++k) values.push_back(f.defaults[k]);
                Sym st;
                plain = plain && f.is_function && values.size() == f.params.size() && symbolic(found + "__" + method, values, st);
                st.ret.clear();
                st.prune();
                if (!plain || !st.only_plain()) { pos = next; continue; }
                const std::string chain = st.chain("");
                s = s.substr(0, pos) + chain + s.substr(next);
                pos += chain.size();
            }
        }
        std::string typed, owner;
        if (const size_t at = s.find(".add_updater("); at != std::string::npos && !class_of(s.substr(0, at)).empty()) {
            const std::string f = trim(s.substr(at + 13));
            owner = s.substr(0, at);
            if (starts_with(f, "lambda ")) { size_t e = 7; while (e < f.size() && is_ident_char(f[e])) ++e; typed = f.substr(7, e - 7); }
        }
        if (const size_t at = s.find(".add_updater("); at != std::string::npos) {  // box.add_updater(box.step), box.add_updater(Box.step)
            const size_t close = match_bracket(s, at + 12);
            const std::string f = close == std::string::npos ? "" : trim(s.substr(at + 13, close - at - 13));
            const size_t dot = f.rfind('.');
            if (dot != std::string::npos && is_valid_identifier(f.substr(dot + 1)) && class_methods_.count(f.substr(dot + 1))) {
                const std::string base = f.substr(0, dot), method = f.substr(dot + 1);
                const bool bound = !classes_.count(base);
                std::string found;
                for (std::string cls = bound ? class_of(base) : base; !cls.empty() && classes_.count(cls); cls = classes_[cls].base) if (classes_[cls].methods.count(method)) { found = cls; break; }
                auto fn = vars.find(found + "__" + method);
                if (!found.empty() && fn != vars.end() && fn->second.params.size() >= (bound ? 2u : 1u)) {
                    std::string params, args;
                    for (size_t k = 0; k < fn->second.params.size(); ++k) {
                        const std::string& n = fn->second.params[k];
                        if (!(k == 0 && bound)) params += (params.empty() ? " " : ", ") + n;
                        args += (k ? ", " : "") + (k == 0 ? (bound ? base : s.substr(0, at)) : n);
                    }
                    s = s.substr(0, at + 13) + "lambda" + params + ": " + found + "__" + method + "(" + args + ")" + s.substr(close);
                    return s;
                }
            }
        }
        for (size_t i = 0; i < s.size(); ++i) {
            char ch = s[i];
            if (ch == '"' || ch == '\'') { i = skip_string(s, i) - 1; continue; }
            if (ch != '.' || i == 0) continue;
            size_t e = i + 1;
            while (e < s.size() && is_ident_char(s[e])) ++e;
            if (e >= s.size() || s[e] != '(' || !class_methods_.count(s.substr(i + 1, e - i - 1))) continue;
            size_t b = i;  // the object: names, dots and indices before the dot
            while (b > 0) {
                char c = s[b - 1];
                if (is_ident_char(c) || c == '.') { --b; continue; }
                if (c == ']') { size_t open = s.rfind('[', b - 1); if (open == std::string::npos) break; b = open; continue; }
                break;
            }
            std::string base = s.substr(b, i - b), method = s.substr(i + 1, e - i - 1);
            size_t close = match_bracket(s, e);
            if (base.empty() || close == std::string::npos) continue;
            if (!typed.empty() && base == typed) base = owner;  // box.add_updater(lambda m, dt: m.step(dt)): m is the box
            std::string cls = class_of(base), found;
            for (int depth = 0; !cls.empty() && depth < 16; ++depth) {
                auto it = classes_.find(cls);
                if (it == classes_.end()) break;
                if (it->second.methods.count(method)) { found = cls; break; }
                cls = it->second.base;
            }
            if (found.empty()) continue;
            std::string args = trim(s.substr(e + 1, close - e - 1));
            std::string call = found + "__" + method + "(" + base + (args.empty() ? "" : ", " + args) + ")";
            s = s.substr(0, b) + call + s.substr(close + 1);
            i = b + found.size() + method.size() + 2;  // inside the new call: its arguments are looked at too
        }
        return s;
    }
    // self.rect = Rectangle(...) in a class of the script (or box.rect = ... outside it)
    bool attribute_assignment(const SrcLine& src) {
        const std::string& line = src.line;
        size_t eq = Importer::top_level_word(line, "=");
        if (eq == std::string::npos || eq == 0 || eq + 1 >= line.size() || line[eq + 1] == '=' || std::string("!<>+-*/").find(line[eq - 1]) != std::string::npos) return false;
        std::string lhs = trim(line.substr(0, eq));
        size_t dot = lhs.rfind('.');
        if (dot == std::string::npos || dot == 0) return false;
        std::string base = lhs.substr(0, dot), name = lhs.substr(dot + 1);
        bool known = false;
        setter_call(name, "", &known);
        if (!is_valid_identifier(name) || known || base == "self") return false;
        bool in_ctor = !ctor_stack_.empty() && base == ctor_stack_.back().second;
        std::string key = in_ctor ? "" : unwrapped(subst(base));
        if (!in_ctor && (!obj_class_.count(key) || live_attrs_.count(name))) return false;
        // made like a variable of that name, which then goes back to what it was
        // (the value is worked out first: `self.label = Text(label)` reads the parameter `label`)
        std::string value, rhs = camera_frame(fold_indices(choose(subst(expand(trim(line.substr(eq + 1)))))));
        auto old = vars.find(name);
        bool had = old != vars.end();
        Var before = had ? old->second : Var();
        vars.erase(name);
        if (assignment(name + " = " + rhs, name + " = " + rhs)) {
            auto now = vars.find(name);
            value = now == vars.end() ? name : now->second.is_lambda || now->second.is_function ? std::string() : now->second.text;
        }
        if (value.empty()) value = rhs;
        vars.erase(name);
        if (had) vars[name] = before;
        (in_ctor ? ctor_attrs_.back() : attrs_[key])[name] = value;
        return true;
    }
    // class Box(VGroup) with its methods (name -> the def and its body) -> functions
    void define_class(const std::string& cls, const std::string& base, const std::map<std::string, std::vector<SrcLine>>& methods) {
        std::string inst;  // what `self` is called: the class name in lower case
        for (char ch : cls) inst += (char)std::tolower((unsigned char)ch);
        if (inst == cls) inst += "_";
        static const std::regex self_word("\\bself\\b");
        ClassInfo info;
        info.base = base;
        for (const char* n : {"generate_points", "init_points", "init_colors"})  // called by Mobject.__init__: the runner does that
            if (methods.count(n)) note("the class " + cls + " makes its own points (" + n + ")");
        for (auto& [name, lines] : methods)
            if (!lines.empty() && starts_with(lines[0].rel, "@override_animate(")) overrides_[cls + "__" + trim(lines[0].rel.substr(18, lines[0].rel.find(')') - 18))] = name;
        auto define = [&](std::vector<SrcLine> lines, const std::string& name, bool ctor) {
            for (auto& l : lines) { l.line = std::regex_replace(l.line, self_word, inst); l.rel = std::regex_replace(l.rel, self_word, inst); }
            std::string& head = lines[0].line;
            size_t open = head.find('(');
            if (open == std::string::npos) return false;
            head = "def " + (ctor ? cls : cls + "__" + name) + head.substr(open);
            open = head.find('(');
            if (ctor) {  // the object is made where Python calls the base class; `self` is returned
                size_t comma = head.find(',', open);
                size_t close = match_bracket(head, open);
                if (close == std::string::npos) return false;
                head = head.substr(0, open + 1) + (comma != std::string::npos && comma < close ? trim(head.substr(comma + 1)) : head.substr(close));
                int indent = lines.size() > 1 ? lines[1].indent : lines[0].indent + 4;
                bool made = false;
                for (size_t k = 1; k < lines.size(); ++k) {
                    std::string& l = lines[k].line;
                    size_t init = l.find(".__init__(");
                    if (init == std::string::npos || l.back() != ')') continue;
                    std::string args = trim(l.substr(init + 10, l.size() - init - 11));
                    if (!starts_with(l, "super(")) {  // Base.__init__(self, ...)
                        if (args == inst) args.clear();
                        else if (starts_with(args, inst + ",")) args = trim(args.substr(inst.size() + 1));
                    }
                    l = inst + " = " + base + "(" + args + ")";
                    lines[k].rel = l;
                    made = true;
                }
                SrcLine make, ret;
                make.indent = ret.indent = indent;
                make.no = ret.no = lines[0].no;
                make.line = make.rel = inst + " = " + base + "()";
                ret.line = ret.rel = "return " + inst;
                if (!made) lines.insert(lines.begin() + 1, make);
                lines.push_back(ret);
            }
            std::string fname = ctor ? cls : cls + "__" + name;
            if (!(!ctor && simple_def(lines, 0, lines.size())) && !full_def(lines, 0, lines.size())) return false;
            if (ctor) { vars[fname].ctor_of = cls; vars[fname].self_name = inst; }
            return true;
        };
        bool has_init = false;
        for (auto& [name, lines] : methods) {
            if (lines.empty()) continue;
            if (name == "__init__") has_init = define(lines, name, true);
            else if (define(lines, name, false)) { info.methods.insert(name); class_methods_.insert(name); }
        }
        if (!has_init && !methods.count("__init__")) {  // no __init__: the base class's, with keyword arguments
            SrcLine head, body;
            head.line = head.rel = "def __init__(self, **kwargs):";
            body.line = body.rel = "super().__init__(**kwargs)";
            body.indent = 4;
            define({head, body}, "__init__", true);
        }
        classes_[cls] = info;
    }
    std::map<std::string, std::string> overrides_;  // Box__grow -> _grow_anim, for @override_animate(grow)
    std::map<std::string, size_t> call_count_;
    int fn_depth_ = 0;
    std::set<std::string> expanding_, endless_;  // one-line functions being put into a text, and those that call themselves
    bool returning_ = false;
    std::string return_text_;
    std::map<std::string, Var> vars;
    std::vector<size_t> loop_stack;  // the iteration numbers of the loops being unrolled
    int body_indent = 0;

    static bool whole_bracket(const std::string& t, char open) {
        return t.size() >= 2 && t[0] == open && match_bracket(t, 0) == t.size() - 1;
    }
    static bool is_list(const std::string& t) { return whole_bracket(t, '[') || whole_bracket(t, '('); }
    // What can stand in an expression without parentheses.
    static std::string wrap(const std::string& t) {
        if (t.empty()) return t;
        if ((t[0] == '"' || t[0] == '\'') && skip_string(t, 0) == t.size()) return t;
        if (is_list(t) || whole_bracket(t, '{')) return t;
        {   // f(x).g(y)[2]: a call or an index after a name binds tighter than anything around it
            size_t k = 0;
            auto name = [&] { while (k < t.size() && (is_ident_char(t[k]) || t[k] == '.')) ++k; };
            name();
            while (k > 0 && k < t.size() && (t[k] == '(' || t[k] == '[')) {
                size_t close = match_bracket(t, k);
                if (close == std::string::npos) break;
                k = close + 1;
                name();
            }
            if (k > 0 && k == t.size() && !std::isdigit((unsigned char)t[0])) return t;
        }
        for (char c : t) if (!is_ident_char(c) && c != '.' && c != '[' && c != ']' && c != ':') return "(" + t + ")";
        return t;
    }
    // `start = dot.get_center()` is the place at that line. The variable stands for the text of the call here, so when the dot has
    // moved before the variable is used (or a function that runs at every frame uses it), the script is one for the runner,
    // which works the value out (import_script starts it because of the note).
    py::ChangeLog changes_;
    int in_lambda_ = 0;
    struct Later { std::string name, text; size_t at; };
    std::map<std::string, Later> later_;  // used in a function that runs later: looked at when the script has been read
    void log_change(const std::string& line) {
        if (!changes_.known) changes_.known = [this](const std::string& id) { return obj(id) != nullptr; };
        changes_.add(line);
        t_var_at = changes_.size();
    }
    void value_used(const std::string& name, Var& v) {
        if (v.is_lambda || v.is_function || v.live || !changes_.known) return;
        if (v.reads < 0) v.reads = changes_.reading(v.text);
        if (!v.reads) return;
        if (in_lambda_ > 0 || sym_depth_ > 0) later_.insert({name + "|" + std::to_string(v.at), {name, v.text, v.at}});
        else if (changes_.changed(v.text, v.seen)) { read_too_late(name); v.reads = 0; }
    }
    void read_too_late(const std::string& name) {
        const std::string s = "the value of `" + name + "` is worked out where it is used, but what it was read from has changed by then";
        if (notes && std::find(notes->begin(), notes->end(), s) == notes->end()) note(s);
    }
    void values_used_later() { for (auto& [key, l] : later_) if (size_t from = l.at; changes_.changed(l.text, from)) read_too_late(l.name); }
    void set_var(const std::string& name, const std::string& text) {
        Var v;
        double n;
        v.text = number_of(text, n) ? typed_text(text, n) : trim(text);
        if (Value pv = eval(text); pv.kind == Value::Num && !pv.is_int) v.text = float_text(pv.n);  // a float stays one: str(x), f"{x}" write 1.0
        vars[name] = v;
    }
    // Binds the targets of a loop (`i`, `i, c`, `(a, b)`) to one item.
    bool bind(const std::string& targets, const std::string& item) {
        std::string t = trim(targets);
        if (whole_bracket(t, '(')) t = trim(t.substr(1, t.size() - 2));
        auto names = split_args(t);
        if (names.size() == 1) {
            std::string n = trim(names[0]);
            if (!is_valid_identifier(n)) return false;
            set_var(n, item);
            return true;
        }
        std::string it = trim(item);
        if (!is_list(it)) return false;
        auto parts = split_args(it.substr(1, it.size() - 2));
        if (parts.size() != names.size()) return false;
        for (size_t i = 0; i < names.size(); ++i)
            if (!bind(names[i], parts[i])) return false;  // for (u, v), e in g.edges.items(): the targets nest
        return true;
    }
    // g.vertices and g.edges are dicts in Manim: `for v in g.vertices` gives the vertex names, `for e in g.edges` the (u, v) pairs,
    // .values() the mobjects, .items() both. The project so far is evaluated to know the vertices and edges.
    bool graph_dict_items(const std::string& text, std::vector<std::string>& items) {
        std::string t = trim(text), mode = "keys";
        for (const char* m : {".keys()", ".values()", ".items()"}) {
            size_t n = std::strlen(m);
            if (t.size() > n && t.compare(t.size() - n, n, m) == 0) { mode = std::string(m + 1, n - 3); t = t.substr(0, t.size() - n); break; }
        }
        bool vertices = t.size() > 9 && t.compare(t.size() - 9, 9, ".vertices") == 0;
        bool edges = t.size() > 6 && t.compare(t.size() - 6, 6, ".edges") == 0;
        if (!vertices && !edges) return false;
        std::string ref = t.substr(0, t.size() - (vertices ? 9 : 6)), base;
        if (!is_object_ref(ref, &base) || !obj(base)) return false;
        try {
            EvalInfo info;
            evaluate(p, 1e18, &info);
            auto whole = [&](const std::string& id) -> MobPtr {
                auto it = info.objects.find(id);
                return it == info.objects.end() ? nullptr : it->second;
            };
            MobPtr g = ref.find_first_of("[.") == std::string::npos ? whole(ref) : object_part(whole, ref);
            if (!g || !g->graph_info || g->graph_info->part != 0) return false;
            const GraphInfo& gi = *g->graph_info;
            auto name_text = [](const std::string& n) {
                char* end = nullptr;
                std::strtod(n.c_str(), &end);
                return !n.empty() && *end == 0 ? n : "\"" + n + "\"";
            };
            auto add = [&](const std::string& key) {
                std::string value = ref + (vertices ? ".vertices[" : ".edges[") + key + "]";
                items.push_back(mode == "keys" ? key : mode == "values" ? value : "(" + key + ", " + value + ")");
            };
            if (vertices) for (auto& v : gi.vertices) add(name_text(v));
            else for (auto& e : gi.edges) add("(" + name_text(e.first) + ", " + name_text(e.second) + ")");
            return true;
        } catch (std::exception&) { return false; }
    }
    // How many parts an object has (len(group), for m in group): the project so far is evaluated.
    long object_count(const std::string& ref) const {
        try {
            EvalInfo info;
            EvalOptions opt;
            opt.ends_only = true;  // (stepping through every frame of the updaters took a second per question)
            auto adds_dt = [](const std::vector<MethodCall>& calls) {
                for (auto& c : calls) if (c.name.find("updater") != std::string::npos && c.params.dump().find("dt") != std::string::npos) return true;
                return false;
            };
            for (auto& o : p.objects) if (adds_dt(o.methods)) opt.ends_only = false;
            for (auto& st : p.steps) if (st.code.find("updater") != std::string::npos && st.code.find("dt") != std::string::npos) opt.ends_only = false;
            evaluate(p, 1e18, &info, opt);
            auto whole = [&](const std::string& id) -> MobPtr {
                auto it = info.objects.find(id);
                return it == info.objects.end() ? nullptr : it->second;
            };
            MobPtr m = ref.find_first_of("[.") == std::string::npos ? whole(ref) : object_part(whole, ref);
            return m ? (long)m->submobjects.size() + (m->has_points() ? 1 : 0) : -1;  // len(): the mobject's own points count (Mobject.__len__)
        } catch (std::exception&) { return -1; }
    }
    // f"x_{i}" with the values of the variables: a plain string. The text as it is when something in it is not a value.
    std::string fstring(const std::string& prefix, const std::string& lit, const std::set<std::string>& shadow) {
        return fill_fstring(prefix, lit, [&](const std::string& e) { return subst(e, shadow); });
    }
    // The text with the variables replaced by what they stand for.
    std::string subst(const std::string& s, const std::set<std::string>& outer = {}) { return class_names(rewrite_matmul(subst_plain(s, outer))); }
    // A Manim class by name: `ApplyWave.__name__` is the string "ApplyWave" (the Indications scene of indication.py keeps its classes in a list)
    static bool is_manim_class(const std::string& n) {
        return !n.empty() && std::isupper((unsigned char)n[0]) && (Registry::get().mobject(n) || Registry::get().animation(n));
    }
    static std::string class_names(const std::string& s) {
        if (s.find(".__name__") == std::string::npos) return s;
        std::string out;
        for (size_t i = 0; i < s.size();) {
            if (s[i] == '"' || s[i] == '\'') { size_t e = skip_string(s, i); out += s.substr(i, e - i); i = e; continue; }
            if (is_ident_char(s[i]) && (i == 0 || (!is_ident_char(s[i - 1]) && s[i - 1] != '.'))) {
                size_t e = i;
                while (e < s.size() && is_ident_char(s[e])) ++e;
                if (s.compare(e, 9, ".__name__") == 0 && (e + 9 >= s.size() || !is_ident_char(s[e + 9])) && is_manim_class(s.substr(i, e - i))) {
                    out += "\"" + s.substr(i, e - i) + "\"";
                    i = e + 9;
                    continue;
                }
                out += s.substr(i, e - i);
                i = e;
                continue;
            }
            out += s[i++];
        }
        return out;
    }
    std::string subst_plain(const std::string& s, const std::set<std::string>& outer = {}) {
        if (size_t k = s.find(".index_of_part("); k != std::string::npos) {  // m.index_of_part(m[2]) is 2
            size_t from = k, open = k + 14, close = match_bracket(s, open);
            while (from > 0 && is_ident_char(s[from - 1])) --from;
            const std::string id = s.substr(from, k - from), arg = close == std::string::npos ? "" : trim(s.substr(open + 1, close - open - 1));
            const size_t n = id.size();
            if (n > 0 && arg.size() > n + 2 && arg.compare(0, n, id) == 0 && arg[n] == '[' && arg.find_first_not_of("0123456789", n + 1) == arg.size() - 1 && arg.back() == ']')
                return subst_plain(s.substr(0, from) + arg.substr(n + 1, arg.size() - n - 2) + s.substr(close + 1), outer);
        }
        if (size_t k = s.find(".get_tex_string()"); k != std::string::npos) return subst_plain(s.substr(0, k) + ".tex_string" + s.substr(k + 17), outer);  // (it returns self.tex_string)
        if (vars.empty() && s.find(".tex_string") == std::string::npos) return s;  // (m.tex_string of an object is replaced here too)
        if (s.find("self.") != std::string::npos) {  // self.func, self.func(t): the scene's helper method is the function `func`
            std::string t;
            for (size_t i = 0; i < s.size();) {
                if (s[i] == '"' || s[i] == '\'') { size_t e = skip_string(s, i); t += s.substr(i, e - i); i = e; continue; }
                if (s.compare(i, 5, "self.") == 0 && (i == 0 || (!is_ident_char(s[i - 1]) && s[i - 1] != '.'))) {
                    size_t k = i + 5;
                    while (k < s.size() && is_ident_char(s[k])) ++k;
                    auto helper = vars.find(s.substr(i + 5, k - i - 5));
                    if (k > i + 5 && helper != vars.end() && (helper->second.is_function || helper->second.is_lambda) && (k >= s.size() || s[k] != '.')) { i += 5; continue; }
                }
                t += s[i++];
            }
            if (t != s) return subst_plain(t, outer);
        }
        std::set<std::string> shadow = outer;
        for (size_t f = s.find(" for "); f != std::string::npos; f = s.find(" for ", f + 5)) {  // a comprehension left as it is
            size_t in = s.find(" in ", f + 5);
            if (in == std::string::npos) break;
            std::string targets = s.substr(f + 5, in - f - 5);
            for (char& c : targets) if (c == '(' || c == ')') c = ' ';
            for (auto& n : split_args(targets)) shadow.insert(trim(n));
        }
        std::string out;
        for (size_t i = 0; i < s.size();) {
            char ch = s[i];
            if (ch == '"' || ch == '\'') { size_t e = skip_string(s, i); out += s.substr(i, e - i); i = e; continue; }
            if (!is_ident_char(ch) || std::isdigit((unsigned char)ch) || (i > 0 && (is_ident_char(s[i - 1]) || s[i - 1] == '.'))) { out += s[i++]; continue; }
            size_t e = i;
            while (e < s.size() && is_ident_char(s[e])) ++e;
            std::string id = s.substr(i, e - i);
            if (e < s.size() && (s[e] == '"' || s[e] == '\'')) {  // a string prefix: f"...", r"...", rf"..."
                size_t end = skip_string(s, e);
                bool f = id.find_first_of("fF") != std::string::npos && id.size() <= 2;
                out += f ? fstring(id, s.substr(e, end - e), shadow) : id + s.substr(e, end - e);
                i = end;
                continue;
            }
            if (id == "lambda") {  // its parameters hide variables of the same name
                size_t colon = s.find(':', e);
                if (colon == std::string::npos) { out += s.substr(i); break; }
                std::set<std::string> inner = shadow;
                for (int depth = 0, k = (int)e; k < (int)s.size(); ++k) {  // (a default value may have brackets with a : in them)
                    if (s[k] == '(' || s[k] == '[' || s[k] == '{') ++depth;
                    else if (s[k] == ')' || s[k] == ']' || s[k] == '}') --depth;
                    else if (s[k] == ':' && depth == 0) { colon = (size_t)k; break; }
                }
                std::string header;  // lambda x, k=k: the default value is worked out outside the lambda (the loop variable)
                std::vector<std::pair<std::string, std::string>> fixed;
                const bool alpha_function = s.find("UpdateFromAlphaFunc(") != std::string::npos;  // (gives its function two arguments)
                for (auto& a : split_args(s.substr(e, colon - e))) {
                    size_t eq = a.find('=');
                    const std::string name = trim(a.substr(0, eq));
                    if (eq != std::string::npos && name != "dt" && !alpha_function) {  // k=k: a plain value or an object is put into the body
                        std::string value = trim(subst(a.substr(eq + 1), shadow));
                        if (is_valid_identifier(value) || (!value.empty() && !looks_live(value) && value.find("lambda") == std::string::npos)) { fixed.push_back({name, value}); continue; }
                    }
                    inner.insert(name);
                    header += (header.empty() ? " " : ", ") + trim(a.substr(0, eq)) + (eq == std::string::npos ? "" : "=" + trim(subst(a.substr(eq + 1), shadow)));
                }
                size_t end = colon + 1;
                for (int depth = 0; end < s.size(); ++end) {
                    char c = s[end];
                    if (c == '"' || c == '\'') { end = skip_string(s, end) - 1; continue; }
                    if (c == '(' || c == '[' || c == '{') ++depth;
                    else if (c == ')' || c == ']' || c == '}') { if (--depth < 0) break; }
                    else if (c == ',' && depth == 0) break;
                }
                std::map<std::string, Var> hidden;
                std::vector<std::string> unknown;
                for (auto& [name, value] : fixed) {
                    auto it = vars.find(name);
                    if (it != vars.end()) hidden[name] = it->second; else unknown.push_back(name);
                    Var v;
                    v.text = value;
                    vars[name] = v;
                    inner.erase(name);
                }
                ++in_lambda_;
                std::string body = trim(s.substr(colon + 1, end - colon - 1)), did;
                out += (header.find('=') == std::string::npos && fixed.empty() ? s.substr(i, colon + 1 - i) : "lambda" + header + ":");
                if (lambda_does(body, inner, did)) out += " " + did;
                else out += subst(s.substr(colon + 1, end - colon - 1), inner);
                --in_lambda_;
                for (auto& [name, v] : hidden) vars[name] = v;
                for (auto& name : unknown) vars.erase(name);
                i = end;
                continue;
            }
            if (id == "len" && e < s.size() && s[e] == '(') {
                size_t close = match_bracket(s, e);
                if (close != std::string::npos) {
                    std::string inner = trim(fold_indices(subst(s.substr(e + 1, close - e - 1), shadow))), base;
                    long n = -1;
                    const size_t each = is_list(inner) ? top_level_word(inner.substr(1, inner.size() - 2), " for ") : std::string::npos;
                    if (each != std::string::npos) {  // len([k for k in table.get_rows()]): as many as there are parts, not one
                        const std::string rest = inner.substr(1 + each + 5, inner.size() - 7 - each);
                        const size_t in = top_level_word(rest, " in ");
                        const std::string of = in == std::string::npos ? "" : trim(rest.substr(in + 4));
                        if (top_level_word(of, " for ") == std::string::npos && top_level_word(of, " if ") == std::string::npos && is_object_ref(of, &base) && obj(base)) n = object_count(of);
                        if (n < 0 && shadow.empty()) note("cannot count " + inner);
                    } else if (is_list(inner)) n = (long)split_args(inner.substr(1, inner.size() - 2)).size();
                    else if (is_object_ref(inner, &base) && obj(base)) n = object_count(inner);
                    if (n >= 0) { out += std::to_string(n); i = close + 1; continue; }
                }
            }
            if (e < s.size() && s[e] == '.' && !shadow.count(id)) {  // m.tex_string, m.get_tex_string(), m.tex_strings of a MathTex / Tex: the strings it was made of
                auto var = vars.find(id);
                const ObjectEntry* o = obj(var != vars.end() && !var->second.is_function && !var->second.is_lambda ? unwrapped(var->second.text) : id);
                size_t n = 0;
                bool list = false;
                for (const char* w : {".tex_strings", ".tex_string"})
                    if (!n && s.compare(e, std::strlen(w), w) == 0 && (e + std::strlen(w) == s.size() || !is_ident_char(s[e + std::strlen(w)]))) { n = std::strlen(w); list = std::string(w) == ".tex_strings"; }
                if (o && n && (o->type == "MathTex" || o->type == "Tex") && o->params.contains("tex_strings") && o->params["tex_strings"].is_array()) {
                    auto literal = [](const std::string& t) {
                        std::string q = "\"";
                        for (char c : t) { if (c == '\\' || c == '"') q += '\\'; if (c == '\n') q += "\\n"; else q += c; }
                        return q + "\"";
                    };
                    std::string sep = o->params.contains("arg_separator") && o->params["arg_separator"].is_string() ? o->params["arg_separator"].get<std::string>()
                                                                                                                 : o->type == "MathTex" ? " " : "";
                    std::string joined, items;
                    bool plain = true;  // (Manim splits at {{ }} and drops empty strings: left to Python)
                    for (auto& x : o->params["tex_strings"]) {
                        if (!x.is_string() || x.get<std::string>().empty() || x.get<std::string>().find("{{") != std::string::npos) { plain = false; break; }
                        joined += (items.empty() ? "" : sep) + x.get<std::string>();
                        items += (items.empty() ? "" : ", ") + literal(x.get<std::string>());
                    }
                    if (plain && !items.empty()) { out += list ? "[" + items + "]" : literal(joined); i = e + n; continue; }
                }
            }
            if (e < s.size() && s[e] == '.' && !shadow.count(id)) {  // box.rect: an attribute a class of the script has set
                size_t pos = e;
                std::string value;
                if (attribute(s, id, pos, value)) { out += wrap(value); i = pos; continue; }
            }
            auto it = vars.find(id);
            size_t after = s.find_first_not_of(' ', e);
            bool keyword = after != std::string::npos && s[after] == '=' && (after + 1 >= s.size() || s[after + 1] != '=');
            if (it == vars.end() || shadow.count(id) || keyword) { out += id; i = e; continue; }
            value_used(id, it->second);
            const Var v = it->second;
            if (v.is_function) {  // inside a lambda, or given by name: what the function works out, as one expression
                size_t close = e < s.size() && s[e] == '(' ? match_bracket(s, e) : std::string::npos;
                if (calls_later_ && close != std::string::npos) { out += id; i = e; continue; }  // expand_calls runs it
                std::string result;
                if (close != std::string::npos && symbolic_call(id, subst(s.substr(e + 1, close - e - 1), shadow), result)) {
                    out += wrap(result);
                    i = close + 1;
                } else if (close == std::string::npos && function_lambda(id, result)) {
                    out += result;
                    i = e;
                } else {
                    emit_function(id);
                    out += id;
                    i = e;
                }
                continue;
            }
            if (whole_bracket(v.text, '{') && out.size() >= 2 && out.compare(out.size() - 2, 2, "**") == 0) {  // Line(a, b, **style)
                std::string kw;
                for (auto& item : split_args(v.text.substr(1, v.text.size() - 2))) {
                    size_t colon = top_level_word(item, ":");
                    if (colon == std::string::npos) continue;
                    Value key = eval(trim(item.substr(0, colon)));
                    if (key.kind == Value::Str) kw += (kw.empty() ? "" : ", ") + key.s + "=" + trim(item.substr(colon + 1));
                }
                out.erase(out.size() - 2);
                out += kw;
                i = e;
                continue;
            }
            if (v.is_lambda) {
                // One that calls itself would be put in for ever (its condition is not worked out here): the call stays
                const std::string self = id + ":" + v.text;
                if (expanding_.count(self) && endless_.insert(self).second) note(id + "() calls itself: the editor cannot unroll it here");
                if (endless_.count(self)) { out += id; i = e; continue; }
                size_t close = e < s.size() && s[e] == '(' ? match_bracket(s, e) : std::string::npos;
                auto args = close == std::string::npos ? std::vector<std::string>{} : split_args(subst(s.substr(e + 1, close - e - 1), shadow));
                if (close != std::string::npos && (args.size() != v.params.size() || std::any_of(args.begin(), args.end(), [](const std::string& a) { std::string k, w; return split_keyword(a, k, w); }))) {
                    std::vector<std::string> full = v.defaults;  // f(2, mu=1): by name, and the default values
                    full.resize(v.params.size());
                    size_t next = 0;
                    bool known = !args.empty() || !v.params.empty();
                    for (auto& a : args) {
                        std::string k, w;
                        size_t at = next;
                        if (split_keyword(a, k, w)) at = (size_t)(std::find(v.params.begin(), v.params.end(), k) - v.params.begin());
                        else { w = trim(a); ++next; }
                        if (at >= full.size() || w.empty() || w[0] == '*') { known = false; break; }
                        full[at] = trim(w);
                    }
                    if (known && std::none_of(full.begin(), full.end(), [](const std::string& a) { return a.empty(); })) args = full;
                }
                if (close != std::string::npos && args.size() == v.params.size()) {  // f(2): the body with the arguments put in
                    auto saved = vars;
                    for (size_t k = 0; k < args.size(); ++k) { Var a; a.text = trim(args[k]); vars[v.params[k]] = a; }
                    expanding_.insert(self);
                    std::string body = subst(v.text);
                    expanding_.erase(self);
                    vars = saved;
                    if (endless_.count(self)) { out += id; i = e; continue; }
                    out += "(" + body + ")";
                    i = close + 1;
                } else {
                    std::string ps;
                    for (size_t k = 0; k < v.params.size(); ++k)
                        ps += (ps.empty() ? "" : ", ") + v.params[k] + (k < v.defaults.size() && !v.defaults[k].empty() ? "=" + v.defaults[k] : "");
                    out += close != std::string::npos ? "(lambda " + ps + ": " + v.text + ")" : "lambda " + ps + ": " + v.text;
                    i = e;
                }
                continue;
            }
            if (is_list(v.text) && e < s.size() && s[e] == '[') {  // colors[i]
                size_t close = match_bracket(s, e);
                double n = 0;
                auto items = split_args(v.text.substr(1, v.text.size() - 2));
                std::string index = close == std::string::npos ? "" : subst(s.substr(e + 1, close - e - 1), shadow);
                if (index.find(':') != std::string::npos && index.find_first_of("([") == std::string::npos) {  // items[1:], items[::2]
                    std::vector<std::string> parts(1);
                    for (char c : index) { if (c == ':') parts.emplace_back(); else parts.back() += c; }
                    double b[3] = {0, 0, 1};
                    bool has[3] = {false, false, false}, ok = parts.size() <= 3;
                    for (size_t k = 0; ok && k < parts.size(); ++k)
                        if (!trim(parts[k]).empty()) { has[k] = true; ok = number_of(parts[k], b[k]); }
                    long long count = (long long)items.size(), st = std::llround(b[2]);
                    if (ok && st != 0) {
                        auto norm = [&](double x) { long long k = std::llround(x); if (k < 0) k += count; return std::max(-1LL, std::min(count, k)); };
                        long long from = has[0] ? norm(b[0]) : (st > 0 ? 0 : count - 1), to = has[1] ? norm(b[1]) : (st > 0 ? count : -1);
                        std::string list;
                        for (long long k = from; st > 0 ? k < to : k > to; k += st)
                            if (k >= 0 && k < count) list += (list.empty() ? "" : ", ") + trim(items[(size_t)k]);
                        out += "[" + list + "]";
                        i = close + 1;
                        continue;
                    }
                }
                if (close != std::string::npos && number_of(subst(s.substr(e + 1, close - e - 1), shadow), n)) {
                    long long k = std::llround(n);
                    if (k < 0) k += (long long)items.size();
                    if (k >= 0 && k < (long long)items.size()) { out += wrap(trim(items[(size_t)k])); i = close + 1; continue; }
                }
            }
            size_t star = out.find_last_not_of(' ');
            if (is_list(v.text) && star != std::string::npos && out[star] == '*') {  // f(*items): the items themselves
                size_t before = star == 0 ? std::string::npos : out.find_last_not_of(' ', star - 1);
                if (before == std::string::npos || out[before] == '(' || out[before] == '[' || out[before] == ',') {
                    out.erase(star);
                    out += v.text.substr(1, v.text.size() - 2);
                    i = e;
                    continue;
                }
            }
            out += wrap(v.text);
            i = e;
        }
        return out;
    }
    // The items a loop runs over: range(...), a list, enumerate(...), zip(...), np.linspace(...), the parts of an object.
    // for m in g.get_family() / g.family_members_with_points() (mobject.py:2667, 2711): the object and every member below it, as
    // parts (g, g[0], g[0][1], ...); a member that is there twice comes once
    bool family_items(const std::string& ref, bool with_points, std::vector<std::string>& items) {
        MobPtr top = resolve_parts({ref})[0];
        if (!top) return false;
        bool ok = true;
        std::set<const VMobject*> seen;
        std::function<void(const VMobject&, const std::string&)> walk = [&](const VMobject& m, const std::string& name) {
            if (m.graph_info || m.type_name == "VDict" || m.type_name == "SampleSpace") ok = false;  // (their [] is not a position)
            if (!seen.insert(&m).second) return;
            if (!with_points || m.has_points()) items.push_back(name);
            const size_t first = m.has_points() ? 1 : 0;  // (with points of its own the mobject itself is item 0)
            for (size_t k = 0; k < m.submobjects.size(); ++k) walk(*m.submobjects[k], name + "[" + std::to_string(k + first) + "]");
        };
        walk(*top, ref);
        return ok;
    }
    bool iter_items(const std::string& text, std::vector<std::string>& items) {
        std::string t = trim(text), name, args, base;
        while (t.size() > 2 && t[0] == '(' && match_bracket(t, 0) == t.size() - 1) {  // ([1, 2]): only brackets, not (1, 2) nor (1,)
            const std::string inner = trim(t.substr(1, t.size() - 2));
            if (inner.empty() || inner.back() == ',' || split_args(inner).size() != 1 || top_level_word(inner, " for ") != std::string::npos) break;
            t = inner;
        }
        size_t pos = 0;
        for (const char* m : {".get_family()", ".family_members_with_points()"}) {
            const size_t n = std::strlen(m);
            if (t.size() <= n || t.compare(t.size() - n, n, m) != 0) continue;
            const std::string ref = t.substr(0, t.size() - n);
            if (is_object_ref(ref, &base) && obj(base)) return family_items(ref, m[1] == 'f', items);
        }

        if (t.find(".vertices") != std::string::npos || t.find(".edges") != std::string::npos) {
            size_t before = items.size();
            if (graph_dict_items(t, items)) return true;
            items.resize(before);
            bool dict = (t.size() > 9 && t.compare(t.size() - 9, 9, ".vertices") == 0) || (t.size() > 6 && t.compare(t.size() - 6, 6, ".edges") == 0);
            if (dict) return false;  // a dict of a graph that cannot be read: not a group to unroll
        }
        if (read_call(t, pos, name, args) && pos == t.size()) {
            auto parts = split_args(args);
            std::vector<double> n(parts.size());
            auto numbers = [&] {
                for (size_t i = 0; i < parts.size(); ++i) {
                    std::string k, v;
                    if (!number_of(split_keyword(parts[i], k, v) ? v : parts[i], n[i])) return false;
                }
                return !parts.empty();
            };
            if ((name == "range" || name == "np.arange" || name == "numpy.arange") && numbers()) {
                double a = n.size() > 1 ? n[0] : 0, b = n.size() > 1 ? n[1] : n[0], c = n.size() > 2 ? n[2] : 1;
                if (c == 0) return false;
                long count = (long)std::ceil((b - a) / c - 1e-12);
                bool whole = std::none_of(parts.begin(), parts.end(), float_typed);
                for (long k = 0; k < count && k < 100000; ++k) items.push_back(whole ? number_text(a + k * c) : real_text(a + k * ((a + c) - a)));
                return true;
            }
            if ((name == "np.linspace" || name == "numpy.linspace") && numbers() && n.size() >= 2) {
                double from = n[0], to = n[1], number = 50, endpoint = 1;  // (start, stop, num=50, endpoint=True)
                for (size_t i = 0; i < parts.size(); ++i) {
                    std::string k, v;
                    if (!split_keyword(parts[i], k, v)) k = i == 0 ? "start" : i == 1 ? "stop" : i == 2 ? "num" : i == 3 ? "endpoint" : "";
                    if (k == "start") from = n[i]; else if (k == "stop") to = n[i]; else if (k == "num") number = n[i]; else if (k == "endpoint") endpoint = n[i]; else return false;
                }
                const long count = std::lround(number), gaps = endpoint != 0 ? count - 1 : count;
                const double step = gaps > 0 ? (to - from) / (double)gaps : 0;  // numpy's order: k * step + start, the last one is the end
                for (long k = 0; k < count; ++k) items.push_back(real_text(k > 0 && endpoint != 0 && k == count - 1 ? to : k * step + from));
                return true;
            }
            std::vector<std::vector<std::string>> lists;
            auto sub_lists = [&](size_t count) {
                for (size_t i = 0; i < count; ++i) { lists.emplace_back(); if (!iter_items(parts[i], lists.back())) return false; }
                return true;
            };
            if (name == "enumerate" && !parts.empty() && sub_lists(1)) {
                double start = 0;
                if (parts.size() > 1) { std::string k, v; if (!number_of(split_keyword(parts[1], k, v) ? v : parts[1], start)) return false; }
                for (size_t k = 0; k < lists[0].size(); ++k) items.push_back("(" + number_text(start + k) + ", " + trim(lists[0][k]) + ")");
                return true;
            }
            if (name == "zip" && parts.size() >= 2 && sub_lists(parts.size())) {
                size_t count = lists[0].size();
                for (auto& l : lists) count = std::min(count, l.size());
                for (size_t k = 0; k < count; ++k) {
                    std::string tuple;
                    for (auto& l : lists) tuple += (tuple.empty() ? "" : ", ") + trim(l[k]);
                    items.push_back("(" + tuple + ")");
                }
                return true;
            }
            if ((name == "reversed" || name == "list" || name == "tuple") && parts.size() == 1 && sub_lists(1)) {
                items = lists[0];
                if (name == "reversed") std::reverse(items.begin(), items.end());
                return true;
            }
            return false;
        }
        if (is_list(t)) { items = split_args(t.substr(1, t.size() - 2)); return true; }
        if (size_t plus = top_level_word(t, "+"); plus != std::string::npos) {  // points[1:] + points[:1]
            auto whole = [](std::string x) {  // (["a"]): without the brackets put around a value
                for (x = trim(x); whole_bracket(x, '(') && split_args(x.substr(1, x.size() - 2)).size() == 1 && x[x.size() - 2] != ','; ) x = trim(x.substr(1, x.size() - 2));
                return x;
            };
            std::vector<std::string> a, b;
            const std::string left = whole(t.substr(0, plus)), right = whole(t.substr(plus + 1));
            if (!is_list(left) || !(is_list(right) || top_level_word(right, "+") != std::string::npos) || !iter_items(left, a) || !iter_items(right, b)) return false;
            items = a;
            items.insert(items.end(), b.begin(), b.end());
            return true;
        }
        if (t.size() > 1 && (t[0] == '"' || t[0] == '\'') && skip_string(t, 0) == t.size() && t.find('\\') == std::string::npos) {  // for s in "abc"
            for (size_t k = 1; k + 1 < t.size();) {
                size_t e = k + 1;
                while (e + 1 < t.size() && ((unsigned char)t[e] & 0xC0) == 0x80) ++e;
                items.push_back("\"" + t.substr(k, e - k) + "\"");
                k = e;
            }
            return t.find('"', 1) == t.size() - 1 || t[0] == '\'';
        }
        if (is_object_ref(t, &base) && obj(base)) {
            if (MobPtr g = resolve_parts({t})[0]; g && g->graph_info && g->graph_info->part == 0) {  // for m in graph: the parts as they lie in it (g[0] is a vertex)
                std::vector<std::string> v, e;
                if (!graph_dict_items(t + ".vertices.values()", v) || !graph_dict_items(t + ".edges.values()", e)) return false;
                std::map<size_t, std::string> places;
                for (size_t k = 0; k < v.size(); ++k) places[g->graph_info->vertex_slot[k]] = v[k];
                for (size_t k = 0; k < e.size(); ++k) places[g->graph_info->edge_slot[k]] = e[k];
                for (auto& [slot, name] : places) items.push_back(name);
                return true;
            }
            long count = object_count(t);
            for (long k = 0; k < count; ++k) items.push_back(t + "[" + std::to_string(k) + "]");
            if (count > 0 && items.size() == (size_t)count) name_members(items);
            return count >= 0;
        }
        return false;
    }
    static size_t top_level_word(const std::string& s, const std::string& word, size_t from = 0) {
        int depth = 0;
        for (size_t i = from; i < s.size(); ++i) {
            char c = s[i];
            if (c == '"' || c == '\'') { i = skip_string(s, i) - 1; continue; }
            if (c == '(' || c == '[' || c == '{') ++depth;
            else if (c == ')' || c == ']' || c == '}') --depth;
            else if (depth == 0 && s.compare(i, word.size(), word) == 0) return i;
        }
        return std::string::npos;
    }
    // The inside of sum(...) / max(...) / min(...) when it is a generator over items that are known: the items joined.
    bool generator_fold(const std::string& name, const std::string& inner, std::string& out) {
        size_t f = top_level_word(inner, " for "), in = f == std::string::npos ? f : top_level_word(inner, " in ", f + 5);
        if (in == std::string::npos || top_level_word(inner, ",") != std::string::npos || top_level_word(inner, " for ", in + 4) != std::string::npos) return false;
        size_t cond = top_level_word(inner, " if ", in + 4);
        std::vector<std::string> items, terms;
        if (!iter_items(subst(expand(trim(inner.substr(in + 4, cond == std::string::npos ? std::string::npos : cond - in - 4)))), items)) return false;
        auto saved = vars;
        bool ok = true;
        for (size_t k = 0; ok && k < items.size(); ++k) {
            double keep = 1;
            if (!bind(inner.substr(f + 5, in - f - 5), items[k]) || (cond != std::string::npos && !number_of(subst(inner.substr(cond + 4)), keep))) { ok = false; break; }
            if (keep != 0) terms.push_back("(" + subst(expand(trim(inner.substr(0, f)))) + ")");
        }
        vars = saved;
        if (!ok || (terms.empty() && name != "sum")) return false;
        if (terms.empty()) { out = "0"; return true; }
        out = terms.back();
        for (size_t k = terms.size() - 1; k-- > 0;) out = name == "sum" ? terms[k] + " + " + out : name + "(" + terms[k] + ", " + out + ")";
        if (name == "sum" && terms.size() > 1) out = "(" + out + ")";
        return true;
    }
    std::function<std::string(const std::string&)> live_;  // unroll_comprehensions: puts in the values a list or a condition reads from the scene
    // [Dot(i * RIGHT) for i in range(3)] -> [Dot(0 * RIGHT), Dot(1 * RIGHT), Dot(2 * RIGHT)]; after a * the items themselves.
    std::string expand(const std::string& s) {
        if (s.find(" for ") == std::string::npos) return s;
        std::string out;
        for (size_t i = 0; i < s.size();) {
            char ch = s[i];
            if (ch == '"' || ch == '\'') { size_t e = skip_string(s, i); out += s.substr(i, e - i); i = e; continue; }
            if (ch == '(') {  // sum(np.sin(f * x) / f for f in freqs) -> ((np.sin(1 * x) / 1) + (np.sin(2 * x) / 2)); max / min likewise
                std::string name, folded;
                for (const char* n : {"sum", "max", "min"}) {
                    size_t len = std::strlen(n);
                    if (out.size() >= len && out.compare(out.size() - len, len, n) == 0 && (out.size() == len || !(is_ident_char(out[out.size() - len - 1]) || out[out.size() - len - 1] == '.'))) name = n;
                }
                size_t end = name.empty() ? std::string::npos : match_bracket(s, i);
                if (end != std::string::npos && generator_fold(name, s.substr(i + 1, end - i - 1), folded)) {
                    out.erase(out.size() - name.size());
                    out += folded;
                    i = end + 1;
                    continue;
                }
            }
            size_t close = ch == '[' || ch == '(' || (ch == '{' && (i == 0 || s[i - 1] != '\\')) ? match_bracket(s, i) : std::string::npos;
            if (ch == '(' && close != std::string::npos) {  // a generator: *(Dot() for k in range(3)), VGroup(Dot() for k in range(3))
                const std::string gen = s.substr(i + 1, close - i - 1);
                const size_t f = top_level_word(gen, " for "), before = out.find_last_not_of(' ');
                if (f == std::string::npos || top_level_word(gen, " in ", f) == std::string::npos || before == std::string::npos ||
                    (top_level_word(gen, ",") < f)) close = std::string::npos;
                else if (is_ident_char(out[before])) {
                    std::string list = expand("[" + gen + "]");
                    if (list.find(" for ") != std::string::npos) list = gen;  // (not worked out: as it was)
                    out += "(" + list + ")";
                    i = close + 1;
                    continue;
                } else if (out[before] != '*') close = std::string::npos;
            }
            if (close == std::string::npos) { out += s[i++]; continue; }
            const std::string open(1, ch), shut = ch == '[' ? "]" : "}";
            std::string inner = s.substr(i + 1, close - i - 1), list;
            size_t f = top_level_word(inner, " for "), in = f == std::string::npos ? f : top_level_word(inner, " in ", f + 5);
            std::vector<std::string> items;
            bool ok = in != std::string::npos;
            if (ok) {
                size_t again = top_level_word(inner, " for ", in + 4);  // [x for row in rows for x in row]
                size_t cond = again != std::string::npos ? again : top_level_word(inner, " if ", in + 4);
                std::string iter = inner.substr(in + 4, cond == std::string::npos ? std::string::npos : cond - in - 4);
                iter = subst(expand(trim(iter)));
                ok = iter_items(live_ ? live_(iter) : iter, items);
                auto saved = vars;
                for (size_t k = 0; ok && k < items.size(); ++k) {
                    if (!bind(inner.substr(f + 5, in - f - 5), items[k])) { ok = false; break; }
                    if (again != std::string::npos) {  // the rest is a comprehension of its own, per item
                        std::string rest = trim(expand(open + inner.substr(0, f) + inner.substr(again) + shut));
                        if (!whole_bracket(rest, ch) || top_level_word(rest.substr(1, rest.size() - 2), " for ") != std::string::npos) { ok = false; break; }
                        rest = trim(rest.substr(1, rest.size() - 2));
                        if (!rest.empty()) list += (list.empty() ? "" : ", ") + rest;
                        continue;
                    }
                    double keep = 1;
                    if (cond != std::string::npos) {
                        const std::string test = subst(inner.substr(cond + 4));
                        if (!number_of(live_ ? live_(test) : test, keep)) { ok = false; break; }
                    }
                    if (keep != 0) list += (list.empty() ? "" : ", ") + subst(expand(trim(inner.substr(0, f))));
                }
                vars = saved;
            }
            if (!ok) { out += open + expand(inner) + shut; i = close + 1; continue; }
            size_t star = out.find_last_not_of(' ');
            size_t before = star == std::string::npos || star == 0 ? std::string::npos : out.find_last_not_of(' ', star - 1);
            if (star != std::string::npos && out[star] == '*' && (before == std::string::npos || out[before] == '(' || out[before] == '[' || out[before] == ',')) {
                out.erase(star);
                out += list;
            } else out += open + list + shut;
            i = close + 1;
        }
        return out;
    }
    // BLUE if i % 2 == 0 else RED, when the condition is something the importer can work out
    std::string choose(const std::string& s) {
        if (s.find(" if ") == std::string::npos || s.find(" else ") == std::string::npos) return s;
        std::string t;
        for (size_t i = 0; i < s.size();) {
            char c = s[i];
            if (c == '"' || c == '\'') { size_t e = skip_string(s, i); t += s.substr(i, e - i); i = e; continue; }
            size_t close = c == '(' || c == '[' ? match_bracket(s, i) : std::string::npos;
            if (close == std::string::npos) { t += s[i++]; continue; }
            std::string inner;
            for (auto& piece : split_args(s.substr(i + 1, close - i - 1))) inner += (inner.empty() ? "" : ", ") + choose(trim(piece));
            t += c + inner + s[close];
            i = close + 1;
        }
        std::string k, v, prefix, body = t;
        if (split_keyword(t, k, v)) { prefix = k + "="; body = v; }
        if (starts_with(trim(body), "lambda")) return t;
        size_t a = top_level_word(body, " if "), b = a == std::string::npos ? a : top_level_word(body, " else ", a + 4);
        double n;
        if (b == std::string::npos || !number_of(body.substr(a + 4, b - a - 4), n)) return t;
        return prefix + choose(trim(n != 0 ? body.substr(0, a) : body.substr(b + 6)));
    }
    // The items of a list a variable holds: Dot() becomes an object once, here, and the list holds its name.
    std::string hoist(const std::string& items) {
        std::string out;
        for (auto& item : split_args(items)) {
            std::string id, t = trim(item);
            if (!t.empty() && std::isupper((unsigned char)t[0]) && t.find('(') != std::string::npos && inline_object(t, id)) t = id;
            else {  // box.shift(UP) in a list: the call, and the box
                std::string target;
                size_t rest = 0;
                std::vector<MethodCall> calls;
                if (split_target(t, target, rest) && rest < t.size() && method_chain_from_python(trim(t.substr(rest)), calls) && !calls.empty()) {
                    statement(t, t);
                    t = trim(t.substr(0, rest));
                    while (!t.empty() && t.back() == '.') t.pop_back();
                }
            }
            out += (out.empty() ? "" : ", ") + t;
        }
        return out;
    }
    void rollback() {  // the objects made for a statement that is not used after all
        if (mark_ == std::string::npos || mark_ >= p.objects.size()) return;
        for (size_t i = mark_; i < p.objects.size(); ++i)
            pending_defines_.erase(std::remove(pending_defines_.begin(), pending_defines_.end(), p.objects[i].id), pending_defines_.end());
        p.objects.resize(mark_);
        id_hints_.clear();
    }
    // name = value, name += value. True when the line was dealt with.
    bool assignment(const std::string& raw_text, const std::string& line_in) {
        const std::string line = defaults_in_lambdas(line_in);
        size_t eq = Importer::top_level_word(line, "=");
        if (eq == std::string::npos || eq == 0 || eq + 1 >= line.size() || line[eq + 1] == '=') return false;
        char op = line[eq - 1];
        if (op == '!' || op == '<' || op == '>') return false;
        bool aug = op == '+' || op == '-' || op == '*' || op == '/' || op == '%';
        size_t op_len = aug ? 1 : 0;
        if (aug && (op == '*' || op == '/') && eq >= 2 && line[eq - 2] == op) op_len = 2;  // **= and //=
        if (!aug && top_level_word(line.substr(0, eq), ",") != std::string::npos) {  // a, b = Dot(LEFT), Dot(RIGHT): one after the other
            auto names = split_args(line.substr(0, eq)), items = split_args(line.substr(eq + 1));
            bool ok = names.size() > 1 && names.size() == items.size(), objects = false;
            for (auto& n : names) { n = trim(n); ok = ok && is_valid_identifier(n); }
            for (auto& x : items) {
                x = trim(x);
                objects = objects || (!x.empty() && std::isupper((unsigned char)x[0]) && x.find('(') != std::string::npos);
                for (auto& n : names) ok = ok && !Sym::names(x, n);
            }
            if (ok && objects) {
                for (size_t k = 0; k < names.size(); ++k) {
                    SrcLine one;
                    one.line = one.rel = names[k] + " = " + items[k];
                    one.no = t_diag.line;
                    run_statement(one);
                }
                return true;
            }
        }
        std::string lhs = trim(line.substr(0, eq - op_len)), rhs = trim(subst(expand(trim(line.substr(eq + 1)))));
        if (size_t dot = lhs.find('.'); dot != std::string::npos && (!aug || op_len == 1)) {  // h.hue = 0.5, h.s += 0.1: the setters of an HSV colour
            static const char* parts[] = {"hue", "saturation", "value", "h", "s", "v"};
            auto hv = vars.find(lhs.substr(0, dot));
            int at = -1;
            for (int k = 0; k < 6; ++k) if (lhs.substr(dot + 1) == parts[k]) at = k % 3;
            double n;
            if (hv != vars.end() && at >= 0 && starts_with(hv->second.text, "HSV((") && number_of(rhs, n)) {
                ColorValue cv = color_value_of(hv->second.text);
                if (cv.kind == ColorValue::Col) {
                    cv.sp[at] = !aug ? n : op == '+' ? cv.sp[at] + n : op == '-' ? cv.sp[at] - n : op == '*' ? cv.sp[at] * n : op == '/' ? cv.sp[at] / n : std::fmod(cv.sp[at], n);
                    hv->second.text = cv.text();
                    return true;
                }
            }
        }
        if (!is_valid_identifier(lhs)) return false;
        rhs = angle_lines(unpack_stars(pick_items(camera_frame(choose(rhs)))));  // zoomed_camera = self.zoomed_camera; frame = zoomed_camera.frame
        if (rhs == "self.zoomed_camera" || rhs == "self.camera") { Var v; v.text = rhs; vars[lhs] = v; return true; }
        if (is_list(rhs)) rhs = rhs[0] + hoist(rhs.substr(1, rhs.size() - 2)) + rhs.back();  // sq.width = 3, a, b = ...: left to the rest of the importer
        auto var = vars.find(lhs);
        if (aug) {
            if (var == vars.end() || var->second.is_lambda) {
                auto* target = obj(lhs);
                if (target && (op == '+' || op == '-') && (target->type == "ValueTracker" || target->type == "ComplexValueTracker")) {
                    statement(raw_text, lhs + ".increment_value(" + (op == '-' ? "-(" + rhs + ")" : rhs) + ")");  // ValueTracker.__iadd__ / __isub__
                    return true;
                }
                if (target && (target->type == "ValueTracker" || target->type == "ComplexValueTracker") && (op == '*' || op == '/' || op == '%')) {  // __imul__, __itruediv__, __ifloordiv__, __imod__, __ipow__
                    const char* name = op == '%' ? "__imod__" : op == '*' ? (op_len == 2 ? "__ipow__" : "__imul__") : (op_len == 2 ? "__ifloordiv__" : "__itruediv__");
                    statement(raw_text, lhs + "." + name + "(" + rhs + ")");
                    return true;
                }
                if (op != '+' || op_len != 1 || !obj(lhs)) return false;
                statement(raw_text, lhs + ".add(" + rhs + ")");  // group += dot
                return true;
            }
            const std::string old = var->second.text;
            if (op == '+' && whole_bracket(old, '[') && whole_bracket(rhs, '[')) {
                std::string a = trim(old.substr(1, old.size() - 2)), b = trim(rhs.substr(1, rhs.size() - 2));
                rhs = "[" + a + (a.empty() || b.empty() ? "" : ", ") + b + "]";
            } else rhs = wrap(old) + " " + std::string(op_len, op) + " " + wrap(rhs);
        } else {
            // an object? A name that is already taken (always in a loop) gets a new one, and the variable points to it.
            std::string id = lhs, why;
            if (obj(lhs) && vars.find(lhs) == vars.end()) {  // g = g + c: a new group under the same name (the old one stays what it was)
                std::string e = group_operation(rhs);
                if (!e.empty()) rhs = e;
            }
            if (std::string e = tracker_operation(rhs); !e.empty()) rhs = e;
            if (!loop_stack.empty()) for (size_t k : loop_stack) id += "_" + std::to_string(k);  // sq_2_3 in a nested loop
            else if (obj(id)) id = lhs + "_2";
            while (id != lhs && obj(id)) {
                size_t us = id.rfind('_');
                id = loop_stack.empty() ? id.substr(0, us + 1) + std::to_string(std::atoi(id.c_str() + us + 1) + 1) : id + "_";
            }
            auto ends = [&](const char* m) { size_t n = std::strlen(m); return rhs.size() > n && rhs.compare(rhs.size() - n, n, m) == 0; };
            if ((ends(".get_tip()") || ends(".get_tips()")) && is_object_ref(rhs)) {  // the tips themselves, not copies: another name for them
                Var alias;
                alias.text = rhs;
                vars[lhs] = alias;
                return true;
            }
            mark_ = p.objects.size();
            if (object_statement(id + " = " + rhs, why)) {
                log_change(id + " = " + rhs);
                if (id == lhs) vars.erase(lhs);
                else { Var alias; alias.text = id; vars[lhs] = alias; }
                // t = a.pop_tips(): t is the group of the tips (made just now), and a loses them
                if (ends(".pop_tips()") && is_object_ref(rhs.substr(0, rhs.size() - 11))) statement(rhs, rhs);
                // r = g.remove_vertices(1): r is the group of what came off, and g loses it
                for (const char* m : {".remove_vertices(", ".remove_edges("}) {
                    size_t at = rhs.find(m);
                    if (at != std::string::npos && is_object_ref(rhs.substr(0, at)) && rhs.back() == ')' && rhs.find(").", at) == std::string::npos) statement(rhs, rhs);
                }
                return true;
            }
            rollback();
            {   // b = a.shift(UP): the call, and b is another name for a (Manim's methods return the mobject)
                std::string target;
                size_t rest = 0;
                std::vector<MethodCall> calls;
                if (split_target(rhs, target, rest) && rest < rhs.size() && method_chain_from_python(trim(rhs.substr(rest)), calls) && !calls.empty()) {
                    statement(rhs, rhs);
                    Var alias;
                    alias.text = trim(rhs.substr(0, rest));
                    if (calls[0].name == "add_edges" || calls[0].name == "add_vertices") note(lhs + ": what " + calls[0].name + " gives back (the new parts) is not the graph");
                    while (!alias.text.empty() && alias.text.back() == '.') alias.text.pop_back();
                    // tg = d.generate_target(): generate_target returns d.target, so tg.shift(..) shapes the target
                    if (calls[0].name == "generate_target") { alias.text += ".target"; vars[lhs] = alias; return true; }
                    alias.text = adopt(lhs, alias.text);
                    if (alias.text == lhs) vars.erase(lhs); else vars[lhs] = alias;
                    return true;
                }
            }
        }
        Var v;
        double n;
        Vec3 point;
        Value val = eval(rhs);
        {   // VectorField.scale_func(func, k) = lambda p: func(p * k), VectorField.shift_func(func, v) = lambda p: func(p - v) (vector_field.py:136-190)
            size_t pos = 0;
            std::string fname, fargs;
            if (!aug && read_call(rhs, pos, fname, fargs) && pos == rhs.size() &&
                (fname == "VectorField.scale_func" || fname == "VectorField.shift_func" || fname == "ArrowVectorField.scale_func" ||
                 fname == "ArrowVectorField.shift_func" || fname == "StreamLines.scale_func" || fname == "StreamLines.shift_func")) {
                auto parts = split_args(fargs);
                std::string f_param, f_body;  // the function: a lambda written out (the variable is already expanded) or a name
                if (!parts.empty()) {
                    std::string f = trim(parts[0]);
                    auto base = vars.find(f);
                    size_t colon = f.find(':');
                    if (base != vars.end() && base->second.is_lambda && base->second.params.size() == 1) { f_param = base->second.params[0]; f_body = base->second.text; }
                    else if (starts_with(f, "lambda") && colon != std::string::npos) {
                        auto ps = split_args(f.substr(6, colon - 6));
                        if (ps.size() == 1) { f_param = trim(ps[0]); f_body = trim(f.substr(colon + 1)); }
                    }
                }
                if (parts.size() == 2 && !f_param.empty()) {
                    bool scale = fname.find("scale_func") != std::string::npos;
                    Var outer;
                    outer.is_lambda = true;
                    outer.params = {"pos_"};
                    Var arg;
                    arg.text = scale ? "np.asarray(pos_ * (" + trim(parts[1]) + "))" : "np.asarray(pos_ - (" + trim(parts[1]) + "))";  // (not a bare (...): that reads as a tuple)
                    auto saved = vars;
                    vars[f_param] = arg;
                    std::string body = subst(f_body);
                    vars = saved;
                    outer.text = body;
                    vars[lhs] = outer;
                    pending_label.clear();
                    return true;
                }
            }
        }
        rhs = made_rate_func(rhs);
        if (starts_with(rhs, "lambda") && rhs.find(':') != std::string::npos) {
            size_t colon = rhs.find(':');
            for (auto& a : split_args(rhs.substr(6, colon - 6))) {
                v.params.push_back(trim(a.substr(0, a.find('='))));
                v.defaults.push_back(a.find('=') == std::string::npos ? "" : subst(trim(a.substr(a.find('=') + 1))));
            }
            v.is_lambda = true;
            v.text = trim(rhs.substr(colon + 1));
        } else if (val.kind == Value::Num) v.text = val.is_int ? typed_text(rhs, val.n) : float_text(val.n);  // (x = 2.0 stays a float: f"{x}" writes 2.0)
        else if (val.kind == Value::Ident) {
            std::string base = val.s.substr(0, val.s.find('.'));
            if (color_value(val).empty() && !has_rate_func(val.s) && !obj(base) && val.s.find('.') == std::string::npos) return false;
            v.text = rhs;
        } else if (val.kind != Value::Fail) v.text = rhs;
        else if (ColorValue cc = rhs.find_first_of("([~") != std::string::npos || rhs.find_first_of("+-*/%&|^") != std::string::npos ? color_value_of(rhs) : ColorValue{}; cc.kind == ColorValue::Col)
            v.text = cc.text();  // col = BLUE_E.darker(0.3): with every digit, and an HSV stays one
        else if (cc.kind == ColorValue::List && !cc.items.empty() && std::all_of(cc.items.begin(), cc.items.end(), [](const ColorValue& x) { return x.kind == ColorValue::Col; })) {
            v.text = "[";  // cols = color_gradient([RED, BLUE], 5)
            for (auto& item : cc.items) v.text += (v.text.size() > 1 ? ", " : "") + item.text();
            v.text += "]";
        }
        else if (cc.kind == ColorValue::Str) v.text = "\"" + cc.s + "\"";  // h = RED.to_hex()
        else if (cc.kind == ColorValue::Arr && cc.arr.size() == 4) {  // rgba = color_to_rgba(RED, 0.5)
            v.text = "np.array([";
            for (size_t k = 0; k < cc.arr.size(); ++k) v.text += (k ? ", " : "") + number_text(cc.arr[k]) + (cc.is_int || number_text(cc.arr[k]).find_first_of(".en") != std::string::npos ? "" : ".0");
            v.text += "])";
        }
        else if (number_of(rhs, n)) v.text = typed_text(rhs, n);
        else if (vector_of(rhs, point)) v.text = "np.array([" + number_text(point.x) + ", " + number_text(point.y) + ", " + number_text(point.z) + "])";
        else if (looks_live(rhs) || is_list(rhs) || whole_bracket(rhs, '{')) v.text = rhs;
        else if (std::vector<double> numbers; array_value(rhs, numbers)) v.text = rhs;  // x = np.linspace(0, 1, 500): kept as it is written
        else {
            std::string base;
            if (!is_object_ref(rhs, &base) || !obj(base)) return false;
            v.text = rhs;
        }
        if (!v.is_lambda && v.text.find(".animate") != std::string::npos) remember_targets(v.text);
        if (!aug && v.text == rhs && !rhs.empty() && rhs.back() == ']') { std::vector<std::string> one = {rhs}; name_members(one); v.text = one[0]; }
        if (!aug && !v.is_lambda && adopt(lhs, v.text) == lhs) { vars.erase(lhs); pending_label.clear(); return true; }
        vars[lhs] = v;
        pending_label.clear();
        return true;
    }

    // group[4 - 1] -> group[3]
    static std::string fold_indices(const std::string& s) {
        std::string out;
        for (size_t i = 0; i < s.size();) {
            char ch = s[i];
            if (ch == '"' || ch == '\'') { size_t e = skip_string(s, i); out += s.substr(i, e - i); i = e; continue; }
            size_t close = ch == '[' && i > 0 && (is_ident_char(s[i - 1]) || s[i - 1] == ']') ? match_bracket(s, i) : std::string::npos;
            if (close != std::string::npos) {
                std::string inner = s.substr(i + 1, close - i - 1);
                double n;
                bool plain = !inner.empty() && inner.find_first_not_of("0123456789-") == std::string::npos;
                if (!plain && inner.find(':') == std::string::npos && number_of(inner, n) && std::fabs(n - std::round(n)) < 1e-9) {
                    out += "[" + std::to_string((long long)std::llround(n)) + "]";
                    i = close + 1;
                    continue;
                }
            }
            out += s[i++];
        }
        return unpack_stars(pick_items(out));
    }
    // [a, b, c][1] -> b and [a, b, c][1:] -> [b, c], for a list that is written out (Levels[i - 1][j] after Levels[i - 1]
    // has become its items)
    static std::string pick_items(std::string s) {
        for (size_t i = 0; i < s.size(); ++i) {
            char ch = s[i];
            if (ch == '"' || ch == '\'') { i = skip_string(s, i) - 1; continue; }
            if (ch != '[') continue;
            size_t before = i == 0 ? std::string::npos : s.find_last_not_of(' ', i - 1);
            if (before != std::string::npos && (is_ident_char(s[before]) || s[before] == ']' || s[before] == ')' || s[before] == '"' || s[before] == '\'')) continue;
            size_t close = match_bracket(s, i);
            if (close == std::string::npos || close + 1 >= s.size() || s[close + 1] != '[') continue;
            size_t iclose = match_bracket(s, close + 1);
            if (iclose == std::string::npos) continue;
            std::string index = trim(s.substr(close + 2, iclose - close - 2));
            auto items = split_args(s.substr(i + 1, close - i - 1));
            long long n = (long long)items.size();
            auto whole = [](const std::string& t, long long& v) {
                if (t.empty() || t.find_first_not_of("0123456789-") != std::string::npos || t == "-") return false;
                v = std::atoll(t.c_str());
                return true;
            };
            std::string picked;
            size_t colon = index.find(':');
            long long a = 0, b = n;
            if (colon == std::string::npos) {
                if (!whole(index, a)) continue;
                if (a < 0) a += n;
                if (a < 0 || a >= n) continue;
                picked = trim(items[(size_t)a]);
            } else {
                std::string lo = trim(index.substr(0, colon)), hi = trim(index.substr(colon + 1));
                if (hi.find(':') != std::string::npos || (!lo.empty() && !whole(lo, a)) || (!hi.empty() && !whole(hi, b))) continue;
                if (a < 0) a += n;
                if (b < 0) b += n;
                a = std::clamp<long long>(a, 0, n);
                b = std::clamp<long long>(b, a, n);
                picked = "[";
                for (long long k = a; k < b; ++k) picked += (k > a ? ", " : "") + trim(items[(size_t)k]);
                picked += "]";
            }
            s = s.substr(0, i) + picked + s.substr(iclose + 1);
            --i;  // the item may be a list that is indexed again
        }
        return s;
    }
    // VGroup(*[a, b, c]) -> VGroup(a, b, c)
    static std::string unpack_stars(std::string s) {
        for (size_t i = 0; i + 1 < s.size(); ++i) {
            char ch = s[i];
            if (ch == '"' || ch == '\'') { i = skip_string(s, i) - 1; continue; }
            if (ch != '*' || (s[i + 1] != '[' && s[i + 1] != '(')) continue;
            size_t before = i == 0 ? std::string::npos : s.find_last_not_of(' ', i - 1);
            if (before == std::string::npos || (s[before] != '(' && s[before] != ',')) continue;
            size_t close = match_bracket(s, i + 1);
            if (close == std::string::npos) continue;
            std::string inner = trim(s.substr(i + 2, close - i - 2));
            if (top_level_word(inner, " for ") != std::string::npos) continue;  // a comprehension that could not be worked out
            // *(np.array(rows) - 1): brackets around one expression, not a tuple; what it unpacks to has to be computed
            if (s[i + 1] == '(' && !inner.empty() && top_level_word(inner, ",") == std::string::npos) continue;
            size_t end = close + 1, start = i;
            {   // *[None] * 4: the list is repeated before it is unpacked; anything else after it is not an unpacking this can write out
                size_t after = s.find_first_not_of(' ', end);
                if (after != std::string::npos && s[after] != ',' && s[after] != ')' && s[after] != ']') {
                    size_t d = s[after] == '*' ? s.find_first_not_of(' ', after + 1) : std::string::npos, e = d;
                    while (e != std::string::npos && e < s.size() && std::isdigit((unsigned char)s[e])) ++e;
                    size_t stop = e == std::string::npos ? e : s.find_first_not_of(' ', e);
                    if (inner.find('(') != std::string::npos) continue;  // (*[Square()] * 3 is one square three times, not three)
                    if (d == std::string::npos || e == d || e - d > 3 || (stop != std::string::npos
 && s[stop] != ',' && s[stop] != ')' && s[stop] != ']')) continue;
                    int times = std::atoi(s.substr(d, e - d).c_str());
                    std::string all;
                    for (int k = 0; k < times && !inner.empty(); ++k) all += (k ? ", " : "") + inner;
                    inner = all;
                    end = e;
                }
            }
            if (inner.empty()) {  // nothing: the comma goes too

                size_t after = s.find_first_not_of(' ', end);
                if (after != std::string::npos && s[after] == ',') end = after + 1;
                else if (s[before] == ',') start = before;
            }
            s = s.substr(0, start) + inner + s.substr(end);
            i = start == 0 ? 0 : start - 1;
        }
        return s;
    }
    // config.frame_width, config["frame_x_radius"], config.top...: the value it has here (not where one is set)
    std::string config_values(const std::string& line, bool background = true) const {
        const std::string key = "config";
        if (line.find(key) == std::string::npos || vars.count(key)) return line;
        const double fw = p.frame_width > 0 ? p.frame_width : 128.0 / 9, fh = p.frame_height > 0 ? p.frame_height : 8.0;
        auto value = [&](const std::string& n) -> std::string {
            if (n == "frame_width") return number_text(fw);
            if (n == "frame_height") return number_text(fh);
            if (n == "frame_x_radius") return number_text(fw / 2);
            if (n == "frame_y_radius") return number_text(fh / 2);
            if (n == "aspect_ratio") return number_text(p.pixel_width / (double)p.pixel_height);
            if (n == "pixel_width") return std::to_string(p.pixel_width);
            if (n == "pixel_height") return std::to_string(p.pixel_height);
            if (n == "frame_rate") return std::to_string(p.fps);
            if (n == "top") return "(" + number_text(fh / 2) + " * UP)";
            if (n == "bottom") return "(" + number_text(fh / 2) + " * DOWN)";
            if (n == "left_side") return "(" + number_text(fw / 2) + " * LEFT)";
            if (n == "right_side") return "(" + number_text(fw / 2) + " * RIGHT)";
            if (n == "background_color" && background) return "ManimColor(\"" + (!background_now_.empty() ? background_now_ : p.config_background.empty() ? "#000000" : p.config_background) + "\")";
            return "";
        };
        std::string out;
        for (size_t i = 0; i < line.size();) {
            if (line[i] == '"' || line[i] == '\'') { size_t e = skip_string(line, i); out += line.substr(i, e - i); i = e; continue; }
            if (line.compare(i, key.size(), key) == 0 && (i == 0 || (!is_ident_char(line[i - 1]) && line[i - 1] != '.'))) {
                size_t e = i + key.size();
                std::string name;
                if (e < line.size() && line[e] == '.') { size_t b = ++e; while (e < line.size() && is_ident_char(line[e])) ++e; name = line.substr(b, e - b); }
                else if (e + 1 < line.size() && line[e] == '[' && (line[e + 1] == '"' || line[e + 1] == '\'')) {
                    size_t q = skip_string(line, e + 1);
                    if (q < line.size() && line[q] == ']') { name = line.substr(e + 2, q - e - 3); e = q + 1; }
                }
                size_t next = line.find_first_not_of(' ', e);
                const bool set = i == 0 && next != std::string::npos && (line[next] == '=' || (next + 1 < line.size() && line[next + 1] == '=')) && line.compare(next, 2, "==") != 0;
                std::string v = set ? "" : value(name);
                if (!v.empty()) { out += v; i = e; continue; }
            }
            out += line[i++];
        }
        return out;
    }
    // config.background_color set in the middle of construct(): the background rectangles made from there on take it
    std::string background_now_;
    std::string own_background(const std::string& line) const {
        if (background_now_.empty() || line.find("ackground") == std::string::npos) return line;
        std::string out = line;
        for (const std::string head : {"BackgroundRectangle(", ".add_background_rectangle("})
            for (size_t at = 0; (at = out.find(head, at)) != std::string::npos; at += head.size()) {
                if (head[0] != '.' && at > 0 && (is_ident_char(out[at - 1]) || out[at - 1] == '.')) continue;
                const size_t open = at + head.size() - 1, close = match_bracket(out, open);
                if (close == std::string::npos) continue;
                bool given = false;
                auto args = split_args(out.substr(open + 1, close - open - 1));
                for (auto& a : args) { std::string k, v; if (split_keyword(a, k, v)) given |= k == "color"; else given |= head[0] == '.'; }
                if (!given) out.insert(close, std::string(args.empty() ? "" : ", ") + "color=\"" + background_now_ + "\"");
            }
        return out;
    }
    // self.mobjects: the top-level objects in the scene at this point of the script (found by playing what was read so far),
    // written out as a list: *[FadeOut(m) for m in self.mobjects] becomes FadeOut(a), FadeOut(b).
    std::string scene_mobjects(const std::string& line) {
        const std::string key = "self.mobjects";
        size_t at = line.find(key);
        if (at == std::string::npos) return line;
        std::string list;
        bool computed = false;
        std::string out;
        size_t from = 0;
        while (at != std::string::npos) {
            size_t end = at + key.size();
            bool word = (at == 0 || !(is_ident_char(line[at - 1]) || line[at - 1] == '.')) && (end >= line.size() || !is_ident_char(line[end]));
            out += line.substr(from, at - from);
            if (!word) out += key;
            else {
                if (!computed) {
                    computed = true;
                    try {
                        EvalOptions opt;
                        opt.no_traces = true;
                        EvalInfo info;
                        evaluate(p, 1e9, &info, opt);
                        std::set<std::string> seen;
                        // what is in the list and not on the screen (the empty mobject of every Wait, the Group of an AnimationGroup) is
                        // known to the runner only. It counts where the animations of the list do not all play at once
                        bool others = false, counts = starts_with(line, "for ") || starts_with(line, "while ") || line.find("len(" + key) != std::string::npos || line.find(key + "[") != std::string::npos;
                        for (const char* k : {"LaggedStart", "Succession", "lag_ratio", "enumerate("}) counts |= line.find(k) != std::string::npos;
                        for (auto& st : p.steps) others |= st.kind == StepKind::Wait || (st.kind == StepKind::Play && (st.group || std::any_of(st.anims.begin(), st.anims.end(), [](const AnimEntry& a) {
                            return a.type == "Succession" || a.type == "AnimationGroup" || a.type == "LaggedStart" || a.type == "LaggedStartMap" || a.type == "Flash" || a.type == "Circumscribe"; })));
                        if (others && counts) note("self.mobjects: the empty mobjects that wait() and the groups of animations leave in the scene are not counted here");
                        for (auto& id : info.visible) if (seen.insert(id).second) list += (list.empty() ? "" : ", ") + id;
                    } catch (...) {}
                }
                out += "[" + list + "]";
            }
            from = end;
            at = line.find(key, from);
        }
        return out + line.substr(from);
    }
    void run_statement(const SrcLine& src) {
        SrcLine s = src;
        t_var_at = changes_.size();
        if (fn_depth_ == 0) { stmt_objects_ = p.objects.size(); stmt_steps_ = p.steps.size(); }
        if (gl) s.line = gl_names(s.line);
        if (starts_with(s.line, "self.bring_to_front(")) s.line = "self.add(" + s.line.substr(20);  // Scene.add moves it to the front
        s.line = config_values(own_background(s.line));
        s.line = scene_mobjects(s.line);
        s.line = camera_frame(s.line);
        if (s.line != src.line) {  // frame = self.camera.frame.save_state() is now frame = frame.save_state(): the call alone
            size_t eq = s.line.find('=');
            std::string name = eq == std::string::npos ? "" : trim(s.line.substr(0, eq)), value = eq == std::string::npos ? "" : trim(s.line.substr(eq + 1));
            if (is_valid_identifier(name) && obj(name) && value == name) s.line = "pass";
            else if (is_valid_identifier(name) && obj(name) && starts_with(value, name + ".")) s.line = value;
            s.rel = s.line;
        }
        {
            if (s.line.find(" for ") != std::string::npos && s.line.find('[') != std::string::npos) {
                bool functions = !class_methods_.empty();
                for (auto& [k, v] : vars) functions = functions || v.is_function;
                calls_later_ = true;
                std::string items = functions ? expand(s.line) : s.line;  // [make(i) for i in range(3)]: one call per item
                calls_later_ = false;
                if (items != s.line) s.line = s.rel = items;
            }
            std::string called = class_calls(s.line);  // box.highlight() -> Box__highlight(box)
            if (called != s.line) s.line = s.rel = called;
            std::string expanded = expand_calls(s.line);
            if (expanded != s.line) {
                if (expanded == "None") return;  // a call for what it does
                s.line = s.rel = expanded;
            }
        }
        if (const size_t eq = s.line.find(" = "); eq != std::string::npos && is_valid_identifier(s.line.substr(0, eq)))  // w = always_shift(d, UP): done here, and w is d
            for (const char* fn : {"always_shift(", "always_rotate(", "always(", "f_always(", "turn_animation_into_updater(", "cycle_animation("}) {
                const std::string call = trim(s.line.substr(eq + 3));
                if (!starts_with(call, fn) || match_bracket(call, std::strlen(fn) - 1) != call.size() - 1) continue;
                const std::string made = s.line.substr(0, eq) + " = " + angle_lines(unpack_stars(pick_items(camera_frame(choose(subst(expand(call)))))));
                if (hoist_updater_helpers(s.line, made).empty()) return;
            }
        if (attribute_assignment(s)) return;
        if (!class_methods_.empty() && is_object_ref(s.line) && obj(s.line.substr(0, s.line.find_first_of("[.")))) return;  // box.highlight() returned the box
        if (fn_depth_ > 0 && (s.line == "return" || starts_with(s.line, "return "))) {
            return_text_ = s.line.size() > 7 ? camera_frame(fold_indices(choose(subst(expand(trim(s.line.substr(7))))))) : "";
            // Dot(), VGroup(a, b): an object of its own, made here
            std::string id;
            if (!return_text_.empty() && std::isupper((unsigned char)return_text_[0]) && return_text_.find('(') != std::string::npos &&
                inline_object(return_text_, id))
                return_text_ = id;
            returning_ = true;
            return;
        }
        if (s.line == "pass") return;
        if (assignment(s.rel, s.line)) return;
        {   // Levels[i].append(x): a list inside a list variable
            size_t open = s.line.find('['), dot = s.line.find("].append(");
            auto it = open == std::string::npos || dot == std::string::npos || open > dot ? vars.end() : vars.find(s.line.substr(0, open));
            double n = 0;
            if (it != vars.end() && whole_bracket(it->second.text, '[') && match_bracket(s.line, open) == dot && s.line.back() == ')' &&
                number_of(subst(s.line.substr(open + 1, dot - open - 1)), n)) {
                auto items = split_args(it->second.text.substr(1, it->second.text.size() - 2));
                long long k = std::llround(n);
                if (k < 0) k += (long long)items.size();
                std::string inner = k >= 0 && k < (long long)items.size() ? trim(items[(size_t)k]) : "";
                if (whole_bracket(inner, '[')) {
                    std::string add = hoist(trim(subst(expand(s.line.substr(dot + 9, s.line.size() - dot - 10))))), old = trim(inner.substr(1, inner.size() - 2)), all;
                    items[(size_t)k] = "[" + old + (old.empty() || add.empty() ? "" : ", ") + add + "]";
                    for (auto& x : items) all += (all.empty() ? "" : ", ") + trim(x);
                    vars[s.line.substr(0, open)].text = "[" + all + "]";
                    return;
                }
            }
        }
        {   // items.append(x) on a list variable
            size_t dot = s.line.find('.');
            auto it = dot == std::string::npos ? vars.end() : vars.find(s.line.substr(0, dot));
            size_t pos = dot + 1;
            std::string method, args;
            if (it != vars.end() && whole_bracket(it->second.text, '[') && read_call(s.line, pos, method, args) && pos == s.line.size() &&
                (method == "append" || method == "extend")) {
                std::string add = trim(subst(expand(args))), old = trim(it->second.text.substr(1, it->second.text.size() - 2));
                if (method == "extend" && is_list(add)) add = trim(add.substr(1, add.size() - 2));
                add = hoist(add);
                vars[s.line.substr(0, dot)].text = "[" + old + (old.empty() || add.empty() ? "" : ", ") + add + "]";
                return;
            }
        }
        std::string line = camera_frame(fold_indices(choose(subst(expand(s.line)))));
        {   // ManimGL: the camera is turned through its frame
            std::string turned;
            if (gl_camera(line, turned)) {
                if (!p.three_d) { p.three_d = true; note("the camera is turned (set_euler_angles): treated as a ThreeDScene"); }
                line = turned;
            }
        }
        {   // self.play(..., **play_kw) with play_kw = {"run_time": 3}
            size_t stars = line.find("**");
            while (stars != std::string::npos) {
                size_t e = stars + 2;
                while (e < line.size() && is_ident_char(line[e])) ++e;
                auto it = vars.find(line.substr(stars + 2, e - stars - 2));
                size_t before = stars == 0 ? std::string::npos : line.find_last_not_of(' ', stars - 1);
                if (it == vars.end() || !whole_bracket(it->second.text, '{') || before == std::string::npos || (line[before] != ',' && line[before] != '(')) {
                    stars = line.find("**", stars + 2);
                    continue;
                }
                std::string kw;
                for (auto& item : split_args(it->second.text.substr(1, it->second.text.size() - 2))) {
                    size_t colon = top_level_word(item, ":");
                    if (colon == std::string::npos) continue;
                    Value key = eval(trim(item.substr(0, colon)));
                    if (key.kind == Value::Str) kw += (kw.empty() ? "" : ", ") + key.s + "=" + trim(item.substr(colon + 1));
                }
                line = line.substr(0, stars) + kw + line.substr(e);
                stars = line.find("**", stars + kw.size());
            }
        }
        {   // sq.side_length += 1, sq.side_length /= 2: a property with a setter, so it is `sq.side_length = sq.side_length + (1)`
            size_t eq = top_level_word(line, "="), dot = eq == std::string::npos || eq < 2 ? std::string::npos : line.rfind('.', eq);
            std::string base;
            if (dot != std::string::npos && eq + 1 < line.size() && line[eq + 1] != '=' && std::string("+-*/").find(line[eq - 1]) != std::string::npos &&
                std::string("*/").find(line[eq - 2]) == std::string::npos && trim(line.substr(dot + 1, eq - 1 - dot - 1)) == "side_length" &&
                is_object_ref(line.substr(0, dot), &base) && obj(base) && (obj(base)->type == "Square" || obj(base)->type == "Rectangle")) {
                std::string target = trim(line.substr(0, dot));
                line = target + ".side_length = " + target + ".side_length " + line[eq - 1] + " (" + trim(line.substr(eq + 1)) + ")";
            }
        }
        {   // sq.width = 3, sq.color = RED, ...: the method that does the same
            size_t eq = top_level_word(line, "="), dot = eq == std::string::npos ? eq : line.rfind('.', eq);
            std::string base;
            if (dot != std::string::npos && eq + 1 < line.size() && line[eq + 1] != '=' && std::string("!<>+-*/").find(line[eq - 1]) == std::string::npos &&
                is_object_ref(line.substr(0, dot), &base) && obj(base)) {
                std::string name = trim(line.substr(dot + 1, eq - dot - 1));
                bool known = false;
                double n;
                std::string call = setter_call(name, trim(line.substr(eq + 1)), &known);
                if (name == "side_length" && (obj(base)->type == "Square" || obj(base)->type == "Rectangle")) {  // Square.side_length setter: scale(value / side_length)
                    std::string target = trim(line.substr(0, dot));
                    line = target + ".scale((" + trim(line.substr(eq + 1)) + ") / " + target + ".side_length)";
                }
                else if (name == "aspect_ratio" && (obj(base)->type == "ScreenRectangle" || obj(base)->type == "FullScreenRectangle")) {  // setter: stretch_to_fit_width(value * height)
                    std::string target = trim(line.substr(0, dot));
                    line = target + ".stretch_to_fit_width((" + trim(line.substr(eq + 1)) + ") * " + target + ".height)";
                }
                else if (known) line = trim(line.substr(0, dot)) + "." + call;
                else if ((name == "start" || name == "end") && (obj(base)->type == "Line" || obj(base)->type == "DashedLine" || obj(base)->type == "Arrow" ||
                                                                obj(base)->type == "DoubleArrow" || obj(base)->type == "TangentLine"))
                    line = trim(line.substr(0, dot)) + "." + call;  // line.start = UP: Line.start, read again by generate_points()
                else if (name == "points") line = trim(line.substr(0, dot)) + ".set_points(" + trim(line.substr(eq + 1)) + ")";  // a.points = np.array([...])
                else if (name == "joint_type" || name == "cap_style") line = trim(line.substr(0, dot)) + "." + call;  // b.joint_type = LineJointType.BEVEL
                else if (name == "target" || name == "saved_state")  // a.target = other: what MoveToTarget / Restore go to (setattr, as set() does)
                    line = trim(line.substr(0, dot)) + ".set(" + name + "=" + trim(line.substr(eq + 1)) + ")";
                else if (name == "submobjects" && list_of_objects(subst(trim(line.substr(eq + 1)))))  // g.submobjects = [g[2], g[0], g[1]]
                    line = trim(line.substr(0, dot)) + ".set(submobjects=" + subst(trim(line.substr(eq + 1))) + ")";
                else if (name == "font_size" && !number_of(subst(line.substr(eq + 1)), n))  // t.font_size = t.font_size * 2: the setter, with a value read from an object
                    line = trim(line.substr(0, dot)) + ".set(font_size=" + trim(line.substr(eq + 1)) + ")";
                else if (is_valid_identifier(name) && number_of(subst(line.substr(eq + 1)), n))  // dot.t = 0: state for an updater
                    line = trim(line.substr(0, dot)) + "." + setter_call(name, number_text(n));
                else if (std::string value = number_array(trim(subst(line.substr(eq + 1)))); is_valid_identifier(name) && !value.empty()) {  // dot.velocity = RIGHT * 2 + UP
                    state_sizes_[name] = (int)split_args(value.substr(10, value.size() - 12)).size();
                    line = trim(line.substr(0, dot)) + "." + setter_call(name, value);
                }
                else if (Vec3 at; is_valid_identifier(name) && as_vec(eval(subst(line.substr(eq + 1))), at))  // dot.velocity = np.array([1, 0, 0])
                    line = trim(line.substr(0, dot)) + ".set(" + name + "=[" + number_text(at.x) + ", " + number_text(at.y) + ", " + number_text(at.z) + "])";
            }
        }
        {   // self.activate_zooming(animate=True) is the activation and two plays
            std::string flat = line;
            flat.erase(std::remove(flat.begin(), flat.end(), ' '), flat.end());
            if (starts_with(flat, "self.activate_zooming(")) {
                zoom_object("ZoomedCameraFrame"); zoom_object("ZoomedDisplay");
                statement("self.activate_zooming()", "self.activate_zooming()");
                if (flat == "self.activate_zooming(animate=True)" || flat == "self.activate_zooming(True)") {
                    // the frame comes with the first play and the display with the second (zoomed_scene.py:139-156): the camera step only
                    // registers them (camera.add_image_mobject_from_camera) and makes them foreground mobjects
                    if (!p.steps.empty() && p.steps.back().kind == StepKind::Camera && p.steps.back().method == "activate_zooming") p.steps.back().params["animate"] = true;
                    for (auto anim : {"self.play(self.get_zoom_in_animation())", "self.play(self.get_zoomed_display_pop_out_animation())"}) {
                        std::string l = zoomed(anim);
                        statement(l, l);
                    }
                }
                return;
            }
        }
        statement(line == s.line && s.indent <= body_indent ? s.rel : line, line);
    }
    // MovingCameraScene: self.camera.frame is an object of the project (type CameraFrame)
    // ManimGL (from manimlib import *): the same scene in Manim Community's words.
    bool gl = false;
    std::string gl_names(const std::string& line) {
        static const std::map<std::string, std::string> classes = {
            {"ShowCreation", "Create"}, {"TexText", "Tex"}, {"Tex", "MathTex"}, {"OldTex", "MathTex"}, {"OldTexText", "Tex"},
            {"ParametricCurve", "ParametricFunction"}, {"ShowCreationThenDestruction", "ShowPassingFlash"},
            {"ShowCreationThenFadeOut", "ShowCreationThenFadeOut"}, {"FadeInFromPoint", "FadeIn"}, {"Square3D", "Square"},
            {"GREY_A", "LIGHTER_GRAY"}, {"GREY_B", "LIGHT_GRAY"}, {"GREY_C", "GRAY"}, {"GREY_D", "DARK_GRAY"}, {"GREY_E", "DARKER_GRAY"}};
        static const std::map<std::string, std::string> methods = {
            {"set_height", "scale_to_fit_height"}, {"set_width", "scale_to_fit_width"}, {"get_grid", "get_grid"}};
        std::string out;
        // ManimGL set_backstroke(color=BLACK, width=3, background=True) is set_stroke(..., background=True): the stroke behind the fill
        std::string text = line;
        for (size_t at = text.find(".set_backstroke("); at != std::string::npos; at = text.find(".set_backstroke(", at + 1)) {
            size_t open = at + 15, close = match_bracket(text, open);
            if (close == std::string::npos) break;
            std::string color = "BLACK", width = "3";
            size_t next = 0;
            for (auto& a : split_args(text.substr(open + 1, close - open - 1))) {
                std::string k, v;
                if (split_keyword(a, k, v)) { if (k == "color") color = trim(v); else if (k == "width") width = trim(v); }
                else { if (next == 0) color = trim(a); else if (next == 1) width = trim(a); ++next; }
            }
            std::string repl = ".set_background_stroke(color=" + color + ", width=" + width + ")";
            text = text.substr(0, at) + repl + text.substr(close + 1);
        }
        for (size_t i = 0; i < text.size();) {
            const std::string& line = text;
            char ch = line[i];
            if (ch == '"' || ch == '\'') { size_t e = skip_string(line, i); out += line.substr(i, e - i); i = e; continue; }
            if (!is_ident_char(ch) || std::isdigit((unsigned char)ch) || (i > 0 && is_ident_char(line[i - 1]))) { out += line[i++]; continue; }
            size_t e = i;
            while (e < line.size() && is_ident_char(line[e])) ++e;
            std::string id = line.substr(i, e - i);
            bool member = i > 0 && line[i - 1] == '.';
            bool call = e < line.size() && line[e] == '(';
            auto& table = member ? methods : classes;
            auto it = table.find(id);
            if (it != table.end() && (!member || call)) out += it->second;
            else out += id;
            i = e;
        }
        return out;
    }
    // frame.set_euler_angles(theta=..., phi=...) and its .animate form: ManimGL's way to turn the camera.
    // ManimGL's theta is 0 where Manim Community's is -90 degrees. False: not such a statement.
    bool gl_camera(const std::string& line, std::string& rewritten) {
        static const std::string key = ".set_euler_angles(";
        if (line.find(key) == std::string::npos) return false;
        auto convert = [&](const std::string& args, std::string& out) {
            static const char* order[3] = {"theta", "phi", "gamma"};
            size_t next = 0;
            for (auto& a : split_args(args)) {
                std::string k, v;
                if (!split_keyword(a, k, v)) { if (next >= 3) return false; k = order[next++]; v = a; }
                if (k != "theta" && k != "phi" && k != "gamma") return false;
                out += (out.empty() ? "" : ", ") + k + "=" + (k == "theta" ? "(" + trim(v) + ") - 90 * DEGREES" : trim(v));
            }
            return true;
        };
        auto euler = [&](const std::string& expr, bool animate, std::string& out) {  // <frame>[.animate].set_euler_angles(args)
            std::string t = trim(expr);
            size_t at = t.find(key);
            if (at == std::string::npos) return false;
            std::string owner = t.substr(0, at);
            if (animate) { if (owner.size() < 8 || owner.compare(owner.size() - 8, 8, ".animate") != 0) return false; owner.erase(owner.size() - 8); }
            auto* o = obj(owner);
            if (!((o && o->type == "CameraFrame") || owner == "self.camera.frame")) return false;
            size_t open = at + key.size() - 1, close = match_bracket(t, open);
            return close == t.size() - 1 && convert(t.substr(open + 1, close - open - 1), out);
        };
        std::string cam;
        if (euler(line, false, cam)) { rewritten = "self.set_camera_orientation(" + cam + ")"; return true; }
        if (!starts_with(line, "self.play(") || match_bracket(line, 9) != line.size() - 1) return false;
        std::string others, keywords;
        bool found = false;
        for (auto& a : split_args(line.substr(10, line.size() - 11))) {
            std::string k, v, one;
            if (split_keyword(a, k, v)) { if (k == "run_time") keywords += ", " + trim(a); continue; }
            if (!found && euler(a, true, one)) { cam = one; found = true; }
            else others += (others.empty() ? "" : ", ") + trim(a);
        }
        if (!found) return false;
        rewritten = "self.move_camera(" + cam + (others.empty() ? "" : ", added_anims=[" + others + "]") + keywords + ")";
        return true;
    }
    std::string frame_id_;
    json zoom_config = json::object();  // ZoomedScene.__init__(self, zoom_factor=..., ...)
    // ZoomedScene: self.zoomed_camera.frame and self.zoomed_display are objects too
    std::string zoom_object(const char* type) {
        for (auto& o : p.objects) if (o.type == type) return o.id;
        std::string id = std::string(type) == "ZoomedDisplay" ? "zoomed_display" : "zoomed_frame", why;
        if (obj(id) || vars.count(id)) id = p.unique_id(id);
        ObjectEntry e;
        e.id = id; e.type = type;
        auto* def = Registry::get().mobject(type);
        e.params = Registry::get().default_params(def->params);
        for (auto& d : def->params) if (zoom_config.contains(d.name)) e.params[d.name] = zoom_config[d.name];
        p.objects.push_back(e);  // there from the start, like Manim's setup()
        return id;
    }
    void read_zoom_config(const std::string& line) {
        size_t open = line.find("__init__(");
        size_t close = open == std::string::npos ? open : match_bracket(line, open + 8);
        if (close == std::string::npos) return;
        for (auto& arg : split_args(line.substr(open + 9, close - open - 9))) {
            std::string k, v;
            double n;
            Vec3 vec;
            if (!split_keyword(arg, k, v)) continue;
            // the value text of "key": value inside a dict literal (up to the next , or }); empty if the key is not there
            auto dict_value = [](const std::string& text, const std::string& key) {
                for (const char* q : {"\"", "'"}) {
                    size_t at = text.find(q + key + q);
                    if (at == std::string::npos) continue;
                    size_t colon = text.find(':', at);
                    if (colon == std::string::npos) continue;
                    size_t end = text.find_first_of(",}", colon);
                    return trim(text.substr(colon + 1, end == std::string::npos ? end : end - colon - 1));
                }
                return std::string();
            };
            auto unquote = [](std::string s) { if (s.size() >= 2 && (s[0] == '"' || s[0] == '\'') && s.back() == s[0]) s = s.substr(1, s.size() - 2); return s; };
            if (k == "zoomed_camera_config") {
                std::string w = dict_value(v, "default_frame_stroke_width"), c = dict_value(v, "default_frame_stroke_color");
                if (w.empty()) zoom_config["default_frame_stroke_width"] = 0.0;  // (the dict takes the place of the scene's own: MovingCamera's default)
                std::string bg = dict_value(v, "background_color"), bo = dict_value(v, "background_opacity");
                if (!bg.empty() && !color_value(eval(bg)).empty()) zoom_config["zoomed_camera_background_color"] = color_value(eval(bg));
                if (!bo.empty() && number_of(bo, n)) zoom_config["zoomed_camera_background_opacity"] = n;
                if (!w.empty() && number_of(w, n)) zoom_config["default_frame_stroke_width"] = n;
                if (!c.empty()) zoom_config["default_frame_stroke_color"] = unquote(c);
            } else if (k == "zoomed_camera_image_mobject_config") {
                std::string w = dict_value(v, "stroke_width"), c = dict_value(v, "stroke_color"), b = dict_value(v, "buff");
                if (c.empty()) c = dict_value(v, "color");
                if (v.find("default_display_frame_config") != std::string::npos) {  // what it leaves out is SurroundingRectangle's
                    zoom_config["display_frame_stroke_width"] = 4.0;
                    zoom_config["display_frame_stroke_color"] = "#FFFF00";
                    zoom_config["display_frame_buff"] = 0.1;
                }
                if (!w.empty() && number_of(w, n)) zoom_config["display_frame_stroke_width"] = n;
                if (!c.empty()) zoom_config["display_frame_stroke_color"] = unquote(c);
                if (!b.empty() && number_of(b, n)) zoom_config["display_frame_buff"] = n;
            } else if (number_of(v, n)) zoom_config[k] = n;
            else if (vector_of(v, vec)) zoom_config[k] = json::array({vec.x, vec.y, vec.z});
        }
    }
    static std::string moving_frame_id(const Project& p) {
        for (auto& o : p.objects) if (o.type == "CameraFrame") return o.id;
        return "";
    }
    std::string zoomed(std::string line) {
        if (line.find("zoom") == std::string::npos) return line;
        for (size_t at; (at = line.find("self.get_zoom_factor()")) != std::string::npos;)  // ZoomedScene.get_zoom_factor
            line.replace(at, 22, "(self.zoomed_camera.frame.height / self.zoomed_display.height)");
        // ImageMobjectFromCamera(self.zoomed_camera): the camera stays as it is written, its frame has to be an object
        if (line.find("ImageMobjectFromCamera(") != std::string::npos && line.find("self.zoomed_camera") != std::string::npos) zoom_object("ZoomedCameraFrame");
        static const std::vector<std::pair<std::string, const char*>> names = {
            {"self.zoomed_camera.frame", "ZoomedCameraFrame"}, {"self.zoomed_display", "ZoomedDisplay"},
            {"self.get_zoom_in_animation", "ZoomedCameraFrame"}, {"self.get_zoomed_display_pop_out_animation", "ZoomedDisplay"}};
        std::string out;
        for (size_t i = 0; i < line.size();) {
            if (line[i] == '"' || line[i] == '\'') { size_t e = skip_string(line, i); out += line.substr(i, e - i); i = e; continue; }
            bool hit = false;
            if (line.compare(i, 5, "self.") == 0 && (i == 0 || !is_ident_char(line[i - 1])))
                for (auto& [name, type] : names) {
                    size_t e = i + name.size();
                    if (line.compare(i, name.size(), name) != 0 || (e < line.size() && is_ident_char(line[e]))) continue;
                    std::string id = zoom_object(type);
                    if (name.compare(0, 8, "self.get") != 0) out += id;
                    else if (std::string(type) == "ZoomedDisplay" && e < line.size() && line[e] == '(') {  // it needs the frame
                        size_t next = line.find_first_not_of(' ', e + 1);
                        out += id + name.substr(4) + "(frame=" + zoom_object("ZoomedCameraFrame") + (next != std::string::npos && line[next] == ')' ? "" : ", ");
                        ++e;
                    } else if (name == "self.get_zoom_in_animation" && e < line.size() && line[e] == '(' && moving_frame_id(p) != "") {  // it reads the size of self.camera.frame
                        size_t next = line.find_first_not_of(' ', e + 1);
                        out += id + name.substr(4) + "(camera_frame=" + moving_frame_id(p) + (next != std::string::npos && line[next] == ')' ? "" : ", ");
                        ++e;
                    } else out += id + name.substr(4);
                    i = e;
                    hit = true;
                    break;
                }
            if (!hit) out += line[i++];
        }
        return out;
    }
    bool plain_camera_ = false;  // a Scene with the ordinary Camera
    bool something_shown() const {
        for (auto& st : p.steps) if (st.kind == StepKind::Play || st.kind == StepKind::Wait || (st.kind == StepKind::Camera && st.method == "move_camera")) return true;
        return false;
    }
    std::string camera_frame(const std::string& text) {
        static const std::string cam = "self.camera.";
        std::string line = zoomed(text);
        for (size_t at; (at = line.find("self.renderer.camera.")) != std::string::npos;) line.erase(at + 5, 9);  // the same camera
        if (line.find(cam) == std::string::npos) return line;
        for (auto& o : p.objects) if (o.type == "CameraFrame") frame_id_ = o.id;
        auto make = [&](const std::string& wanted) {
            if (!frame_id_.empty()) return;
            std::string id = obj(wanted) || vars.count(wanted) ? p.unique_id("frame") : wanted, why;
            if (object_statement(id + " = CameraFrame()", why)) frame_id_ = id;
        };
        size_t eq = line.find('=');
        if (eq != std::string::npos && trim(line.substr(eq + 1)) == "self.camera.frame" && is_valid_identifier(trim(line.substr(0, eq)))) {
            std::string name = trim(line.substr(0, eq));  // frame = self.camera.frame
            make(name);
            if (frame_id_.empty()) return line;
            if (name != frame_id_) { Var alias; alias.text = frame_id_; vars[name] = alias; }
            return "pass";
        }
        {   // the setters of MovingCamera (moving_camera.py:72-127): frame_center = x is frame.move_to(x); frame_width / frame_height = w
            // stretch only that dimension (stretch_to_fit_width / stretch_to_fit_height)
            static const std::vector<std::pair<std::string, std::string>> setters = {
                {"frame_center", "move_to"}, {"frame_width", "stretch_to_fit_width"}, {"frame_height", "stretch_to_fit_height"}};
            size_t at = line.find_first_not_of(" \t");
            for (auto& [name, method] : setters) {
                std::string head = cam + name;
                if (at == std::string::npos || line.compare(at, head.size(), head) != 0) continue;
                size_t k = line.find_first_not_of(" \t", at + head.size());
                if (k == std::string::npos || line[k] != '=' || (k + 1 < line.size() && line[k + 1] == '=')) continue;
                if (plain_camera_ && something_shown()) {  // Camera keeps the cairo context of its first picture
                    note("line " + std::to_string(t_diag.line) + ": self.camera." + name + " of a plain Scene has no effect once something was drawn (as in Manim); a MovingCameraScene can do it");
                    return "pass";
                }
                make("frame");
                if (frame_id_.empty()) break;
                return line.substr(0, at) + frame_id_ + "." + method + "(" + trim(line.substr(k + 1)) + ")";
            }
        }
        static const std::vector<std::pair<std::string, std::string>> reads = {
            {"frame_width", ".width"}, {"frame_height", ".height"}, {"frame_center", ".get_center()"}, {"auto_zoom", ".auto_zoom"}, {"frame", ""}};
        std::string out;
        for (size_t i = 0; i < line.size();) {
            if (line[i] == '"' || line[i] == '\'') { size_t e = skip_string(line, i); out += line.substr(i, e - i); i = e; continue; }
            bool hit = false;
            if (line.compare(i, cam.size(), cam) == 0 && (i == 0 || !is_ident_char(line[i - 1])))
                for (auto& [name, as] : reads) {
                    size_t e = i + cam.size() + name.size();
                    if (line.compare(i + cam.size(), name.size(), name) != 0 || (e < line.size() && is_ident_char(line[e]))) continue;
                    make("frame");
                    if (frame_id_.empty()) break;
                    out += frame_id_ + as;
                    i = e;
                    hit = true;
                    break;
                }
            if (!hit) out += line[i++];
        }
        return out;
    }
    void keep_block(const std::vector<SrcLine>& L, size_t a, size_t b, const std::string& why) {
        std::string text;
        size_t cut = (size_t)std::max(0, L[a].indent - body_indent);
        std::set<std::string> own;  // the names the block assigns itself
        for (size_t k = a; k < b; ++k) {
            const std::string& l = L[k].line;
            std::string targets;
            size_t in = starts_with(l, "for ") ? top_level_word(l, " in ") : std::string::npos, eq = top_level_word(l, "=");
            if (in != std::string::npos) targets = l.substr(4, in - 4);
            else if (eq != std::string::npos && eq > 0 && eq + 1 < l.size() && l[eq + 1] != '=')
                targets = l.substr(0, std::string("+-*/").find(l[eq - 1]) != std::string::npos ? eq - 1 : eq);
            for (char& c : targets) if (c == '(' || c == ')') c = ' ';
            for (auto& n : split_args(targets)) if (is_valid_identifier(trim(n))) own.insert(trim(n));
        }
        for (auto& n : own) {
            auto it = vars.find(n);
            if (it != vars.end() && !it->second.is_lambda) text += (text.empty() ? "" : "\n") + n + " = " + it->second.text;
        }
        for (size_t k = a; k < b; ++k) {
            if (L[k].comment) continue;
            std::istringstream lines(subst(L[k].rel, own));
            std::string l;
            while (std::getline(lines, l)) {
                size_t lead = 0;
                while (lead < l.size() && lead < cut && (l[lead] == ' ' || l[lead] == '\t')) ++lead;
                text += (text.empty() ? "" : "\n") + l.substr(lead);
            }
        }
        mark_ = std::string::npos;
        keep_as_code(text, why);
    }
    bool loop(const std::vector<SrcLine>& L, size_t a, size_t b) {
        const std::string& head = L[a].line;
        std::string h = head.substr(4, head.size() - 5);
        size_t in = top_level_word(h, " in ");
        if (in == std::string::npos) return false;
        for (size_t k = a + 1; k < b; ++k) if (L[k].line == "break" || L[k].line == "continue") return false;
        std::vector<std::string> items;
        if (!iter_items(subst(expand(trim(h.substr(in + 4)))), items) || items.size() > 5000) return false;
        auto saved = vars;
        const size_t began = changes_.size();
        if (!items.empty() && !bind(h.substr(0, in), items[0])) { vars = saved; return false; }
        for (size_t k = 0; k < items.size() && !returning_; ++k) {
            t_var_at = began;  // (the items were read before the first turn)
            if (!bind(h.substr(0, in), items[k])) break;
            t_var_at = changes_.size();
            loop_stack.push_back(k);
            run(L, a + 1, b);
            loop_stack.pop_back();
        }
        return true;
    }
    // while count < 3: as long as the condition is a value the importer can work out
    bool while_loop(const std::vector<SrcLine>& L, size_t a, size_t b) {
        const std::string& head = L[a].line;
        std::string cond = head.substr(6, head.size() - 7);
        for (size_t k = a + 1; k < b; ++k) if (L[k].line == "break" || L[k].line == "continue") return false;
        double n;
        if (!number_of(subst(cond), n)) return false;
        std::string last;
        int same = 0, before = code_lines;
        for (size_t k = 0; k < 5000 && !returning_ && number_of(subst(cond), n) && n != 0; ++k) {
            const std::string now = subst(cond);
            same = now == last ? same + 1 : 0;
            last = now;
            if (same > 100 || (same > 2 && code_lines > before)) { keep_as_code(head, "the importer does not see what ends this loop"); break; }
            loop_stack.push_back(k);
            run(L, a + 1, b);
            loop_stack.pop_back();
        }
        return true;
    }
    // if / elif / else: the branch whose condition holds. False when a condition is not a value the importer can work out.
    // `x is None` / `x is not None` (alone, or joined by and / or) with what x stands for: True or False.
    static std::string fold_none(const std::string& cond) {
        std::string out, term;
        auto flush = [&] {
            std::string t = trim(term);
            static const std::pair<const char*, bool> tails[] = {{" is not None", false}, {" is None", true}};
            {   // `A is B` / `A is not B` between two Manim classes: the same name or not
                for (auto [word, positive] : {std::pair<const char*, bool>{" is not ", false}, std::pair<const char*, bool>{" is ", true}}) {
                    size_t at = t.find(word);
                    if (at == std::string::npos) continue;
                    std::string a = trim(t.substr(0, at)), b = trim(t.substr(at + std::char_traits<char>::length(word)));
                    if (!is_manim_class(a) || !is_manim_class(b)) continue;
                    term = ((a == b) == positive) ? " True " : " False ";
                    out += term;
                    term.clear();
                    return;
                }
            }
            for (auto& [tail, positive] : tails) {
                size_t n = std::char_traits<char>::length(tail);
                if (t.size() <= n || t.compare(t.size() - n, n, tail) != 0) continue;
                std::string x = trim(t.substr(0, t.size() - n));
                while (whole_bracket(x, '(')) x = trim(x.substr(1, x.size() - 2));
                bool none = x == "None";
                if (!none && is_valid_identifier(x) && x != "True" && x != "False") break;  // a name without a value: not known
                term = (none == positive) ? " True " : " False ";
                break;
            }
            out += term;
            term.clear();
        };
        int depth = 0;
        for (size_t i = 0; i < cond.size(); ++i) {
            char c = cond[i];
            if (c == '"' || c == '\'') { size_t e = skip_string(cond, i); term += cond.substr(i, e - i); i = e - 1; continue; }
            if (c == '(' || c == '[' || c == '{') ++depth;
            else if (c == ')' || c == ']' || c == '}') --depth;
            if (depth == 0)
                for (auto word : {" and ", " or "}) {
                    size_t n = std::char_traits<char>::length(word);
                    if (cond.compare(i, n, word) == 0) { flush(); out += word; i += n - 1; c = 0; break; }
                }
            if (c) term += c;
        }
        flush();
        return out;
    }
    // a.is_off_screen() (mobject.py:1873) with the object as it is at this point of the script: True or False
    std::string object_tests(const std::string& c) {
        const std::string key = ".is_off_screen()";
        size_t at = c.find(key), b = at;
        if (at == std::string::npos) return c;
        while (b > 0 && (is_ident_char(c[b - 1]) || c[b - 1] == '[' || c[b - 1] == ']' || c[b - 1] == '.' || c[b - 1] == ':')) --b;
        std::string ref = c.substr(b, at - b), base;
        if (!is_object_ref(ref, &base) || !obj(base)) return c;
        MobPtr m = resolve_parts({ref})[0];
        if (!m) return c;
        const double fx = frame_x_radius(), fy = frame_y_radius();
        bool off = m->get_critical_point(LEFT).x > fx || m->get_critical_point(RIGHT).x < -fx || m->get_critical_point(DOWN).y > fy || m->get_critical_point(UP).y < -fy;
        return c.substr(0, b) + (off ? "True" : "False") + object_tests(c.substr(at + key.size()));
    }
    bool truth(const std::string& cond, double& n) {
        std::string c = object_tests(subst(cond));
        for (const char* no : {"", "not "})  // if tracker: ValueTracker.__bool__ is the truth of its value
            if (auto* o = starts_with(c, no) ? obj(trim(c.substr(std::strlen(no)))) : nullptr; o && o->type == "ValueTracker")
                if (MobPtr m = resolve_parts({o->id})[0]; m && !m->points.empty()) { n = (m->points[0].x != 0) == (*no == 0) ? 1 : 0; return true; }
        return number_of(c, n) || number_of(fold_none(c), n);
    }

    // ---- functions read as values (inside a lambda, or given by name): nothing is made, every local variable is the
    // expression it stands for, and a condition that is only known at each frame becomes `a if c else b`.
    struct Sym {
        std::string ret;
        bool returned = false;
        // What the function does, in order: "m.shift(UP)", "other.set_color(RED)", "m.set(on=True) if c else None".
        // `plain`: a call on the function's first parameter (`chain` is the call without it).
        struct Call {
            std::string text, chain;
            bool plain = false;
            std::string let;  // not a call: `x_was := m.get_x()`, a value that a later call changes
            bool operator==(const Call& o) const { return text == o.text && plain == o.plain; }
            bool operator!=(const Call& o) const { return !(*this == o); }
        };
        std::vector<Call> calls;
        std::map<std::string, std::string> lets;  // local variables with a live value -> the name that value has in `calls`
        size_t done() const { size_t n = 0; for (auto& c : calls) n += c.let.empty(); return n; }
        bool only_plain() const { for (auto& c : calls) if (!c.plain) return false; return !calls.empty(); }
        std::string chain(const std::string& self) const { std::string r = self; for (auto& c : calls) r += "." + c.chain; return r; }
        static bool names(const std::string& text, const std::string& name) {
            for (size_t at = text.find(name); at != std::string::npos; at = text.find(name, at + 1))
                if ((at == 0 || (!is_ident_char(text[at - 1]) && text[at - 1] != '.')) && (at + name.size() >= text.size() || !is_ident_char(text[at + name.size()]))) return true;
            return false;
        }
        void prune() {  // the values nothing asks for
            for (size_t k = calls.size(); k-- > 0;) {
                if (calls[k].let.empty()) continue;
                bool used = names(ret, calls[k].let);
                for (size_t j = k + 1; j < calls.size() && !used; ++j) used = names(calls[j].text, calls[k].let);
                if (!used) calls.erase(calls.begin() + (long long)k);
            }
        }
        std::string tuple() const {
            std::string r = "(";
            for (auto& c : calls) r += c.text + ", ";
            return r.substr(0, r.size() - (calls.size() > 1 ? 2 : 1)) + ")";
        }
    };
    // target.method(args) -> the three parts; the target may be the lambda's argument or an object
    bool split_method_call(const std::string& text, std::string& target, std::string& method, std::string& args) {
        size_t i = 0;
        while (i < text.size()) {
            if (is_ident_char(text[i])) { ++i; continue; }
            if (text[i] == '[') { i = text.find(']', i); if (i == std::string::npos) return false; ++i; continue; }
            if (text[i] != '.') return false;
            size_t e = i + 1;
            while (e < text.size() && is_ident_char(text[e])) ++e;
            if (e < text.size() && text[e] == '(') {
                target = text.substr(0, i);
                size_t pos = i + 1;
                return i > 0 && read_call(text, pos, method, args) && pos == text.size();
            }
            i = e;
        }
        return false;
    }
    // The calls of the two branches of an if: one call with `a if c else b` arguments when they are the same call,
    // `call if c else other` otherwise.
    Sym::Call either(const Sym::Call* a, const Sym::Call* b, const std::string& c) {
        Sym::Call r;
        std::string ta, tb, ma, mb, aa, ab;
        if (a && b && split_method_call(a->text, ta, ma, aa) && split_method_call(b->text, tb, mb, ab) && ta == tb && ma == mb) {
            auto xa = split_args(aa), xb = split_args(ab);
            std::string merged;
            bool ok = xa.size() == xb.size();
            for (size_t i = 0; ok && i < xa.size(); ++i) {
                std::string ka, va, kb, vb;
                bool kwa = split_keyword(xa[i], ka, va), kwb = split_keyword(xb[i], kb, vb);
                if (!kwa) va = trim(xa[i]);
                if (!kwb) vb = trim(xb[i]);
                ok = kwa == kwb && ka == kb && va.compare(0, 1, "*") != 0;
                merged += (i ? ", " : "") + (kwa ? ka + "=" : std::string()) + (trim(va) == trim(vb) ? trim(va) : "(" + trim(va) + " if " + c + " else " + trim(vb) + ")");
            }
            if (ok) {
                r.plain = a->plain && b->plain;
                r.chain = ma + "(" + merged + ")";
                r.text = ta + "." + r.chain;
                return r;
            }
        }
        r.text = (a ? branch_text(a->text) : "None") + " if " + c + " else " + (b ? b->text : "None");
        return r;
    }
    // (a call that is itself `x if c else y` needs brackets before another ` if `)
    std::string branch_text(const std::string& t) { return top_level_word(t, " if ") != std::string::npos ? "(" + t + ")" : t; }
    // Does the text read `id` (m.get_x(), dot.velocity)? With an empty id: any mobject that is not a tracker.
    bool sym_reads(const std::string& text, const std::string& id, const std::string& attr = "") {
        for (size_t i = 0; i < text.size();) {
            if (text[i] == '"' || text[i] == '\'') { i = skip_string(text, i); continue; }
            size_t e = i;
            while (e < text.size() && is_ident_char(text[e])) ++e;
            if (e == i) { ++i; continue; }
            const std::string name = text.substr(i, e - i);
            const bool start = (i == 0 || text[i - 1] != '.') && e < text.size() && (text[e] == '.' || text[e] == '[');
            i = e;
            if (!start) continue;
            if (!attr.empty()) { if (name == id && text.compare(e, attr.size() + 1, "." + attr) == 0 && !is_ident_char(text[e + attr.size() + 1])) return true; continue; }
            if (name == id) return true;
            auto* o = obj(name);
            if (id.empty() && (sym_loop_.count(name) || (o && o->type != "ValueTracker" && o->type != "ComplexValueTracker"))) return true;
        }
        return false;
    }
    // Before a call on `target`: the variables that were read from what it changes keep the value they have now.
    void sym_freeze(Sym& st, const std::string& target, const std::string& attr = "") {
        const std::string root = target.substr(0, target.find_first_of("[."));
        auto* o = obj(root);
        const bool tracker = o && (o->type == "ValueTracker" || o->type == "ComplexValueTracker");
        for (auto& [name, let] : st.lets) {
            auto it = vars.find(name);
            if (it == vars.end() || it->second.text == let) continue;
            if (attr.empty() ? sym_reads(it->second.text, root) || (!tracker && sym_reads(it->second.text, "")) : sym_reads(it->second.text, root, attr)) it->second.text = let;
        }
    }
    void sym_let(Sym& st, const std::string& name, const std::string& text) {  // a local variable: a candidate, prune() drops the ones nothing needs
        st.lets.erase(name);
        if (!sym_live(text) || (!text.empty() && whole_bracket(text, '['))) return;
        std::string let = name + "_was";
        for (int k = 2;; ++k) {
            bool taken = obj(let) != nullptr;
            for (auto& c : st.calls) taken = taken || c.let == let;
            if (!taken) break;
            let = name + "_was" + std::to_string(k);
        }
        Sym::Call c;
        c.let = let;
        c.text = let + " := " + text;
        st.calls.push_back(c);
        st.lets[name] = let;
    }
    bool sym_live(const std::string& text) {
        if (sym_reads(text, "")) return true;
        for (auto& o : p.objects) if ((o.type == "ValueTracker" || o.type == "ComplexValueTracker") && sym_reads(text, o.id)) return true;
        return false;
    }
    int sym_depth_ = 0;
    std::vector<std::string> sym_names_;  // the functions being read
    bool sym_last_ = true;  // nothing of the function comes after the block that is read
    std::set<std::string> sym_loop_;  // the names of a loop that runs at the frame, and the function's first argument
    std::set<std::string> sym_used_;  // local mobjects that something else holds: their text is a copy, so they must not change any more
    // VGroup(x) -> VGroup(x, y), [x] -> [x, y]: what was added
    static bool added_to(const std::string& a, const std::string& b, std::string& more) {
        if (a.size() < 2 || b.size() <= a.size() || b.back() != a.back() || b.compare(0, a.size() - 1, a, 0, a.size() - 1) != 0) return false;
        if (!whole_bracket(a, '[') && !((starts_with(a, "VGroup(") || starts_with(a, "Group(")) && match_bracket(a, a.find('(')) == a.size() - 1)) return false;
        more = trim(b.substr(a.size() - 1, b.size() - a.size()));
        if (!more.empty() && more[0] == ',') more = trim(more.substr(1));
        return !more.empty();
    }
    // `for k, d in ITER:` in a function that is read as an expression
    bool sym_for(const std::vector<SrcLine>& L, size_t i, size_t j, const std::string& self, Sym& st) {
        const std::string& line = L[i].line;
        const size_t in = top_level_word(line, " in ");
        if (in == std::string::npos) return false;
        const std::string targets = trim(line.substr(4, in - 4)), iter = sym_expr(line.substr(in + 4, line.size() - in - 5));
        std::vector<std::string> items;
        if (iter_items(iter, items)) {
            if (items.size() > 300) return false;
            for (auto& item : items) if (!bind(targets, item) || !sym_block(L, i + 1, j, self, st) || st.returned) return false;
            return true;
        }
        // The number of rounds is known at the frame only: the body once, with the names of the loop left in it, as
        // [... for k in ITER]. It may put things into one group (or list), or call methods.
        std::vector<std::string> names;
        std::string flat = targets;
        for (char& c : flat) if (c == '(' || c == ')') c = ' ';
        for (auto& n : split_args(flat)) { names.push_back(trim(n)); if (!is_valid_identifier(names.back())) return false; }
        size_t from = i + 1, to = j;
        std::string cond;
        while (from < to && L[from].comment) ++from;
        if (from < to && starts_with(L[from].line, "if ") && L[from].line.back() == ':') {  // the whole body under an if
            size_t k = from + 1;
            while (k < to && (L[k].comment || L[k].indent > L[from].indent)) ++k;
            if (k < to) return false;
            cond = L[from].line.substr(3, L[from].line.size() - 4);
            ++from;
        }
        const auto before = vars;
        const auto loop_before = sym_loop_;
        for (auto& n : names) { vars.erase(n); sym_loop_.insert(n); }
        if (!cond.empty()) cond = " if " + sym_expr(cond);
        Sym body;
        sym_last_ = false;
        const bool ok = sym_block(L, from, to, self, body) && !body.returned;
        const auto after = vars;
        vars = before;
        sym_loop_ = loop_before;
        if (!ok) return false;
        std::string tail;
        for (auto& [name, v] : before) {
            auto it = after.find(name);
            if (it == after.end() || it->second.text == v.text || std::find(names.begin(), names.end(), name) != names.end()) continue;
            const std::string& a = v.text;
            if (!tail.empty() || !added_to(a, it->second.text, tail)) return false;
            const std::string head = a.substr(0, a.size() - 1), sep = head.back() == '(' || head.back() == '[' ? "" : ", ";
            const std::string each = split_args(tail).size() == 1 ? tail + " for " + targets + " in " + iter + cond
                                                                 : "item_ for " + targets + " in " + iter + cond + " for item_ in [" + tail + "]";
            if (!cond.empty() && split_args(tail).size() > 1) return false;
            vars[name].text = head + sep + "*[" + each + "]" + a.back();
        }
        body.prune();
        if (!body.calls.empty()) {
            if (!tail.empty()) return false;
            sym_freeze(st, "");
            Sym::Call loop;
            loop.text = "[" + (body.calls.size() == 1 ? body.calls[0].text : body.tuple()) + " for " + targets + " in " + iter + cond + "]";
            st.calls.push_back(loop);
        }
        return true;
    }
    // The local mobjects named in `text` are held by something now
    void sym_hold(const std::string& text) {
        for (size_t i = 0; i < text.size();) {
            if (text[i] == '"' || text[i] == '\'') { i = skip_string(text, i); continue; }
            size_t e = i;
            while (e < text.size() && is_ident_char(text[e])) ++e;
            if (e == i) { ++i; continue; }
            auto it = i > 0 && text[i - 1] == '.' ? vars.end() : vars.find(text.substr(i, e - i));
            if (it != vars.end() && !it->second.text.empty() && std::isupper((unsigned char)it->second.text[0])) sym_used_.insert(it->first);
            i = e;
        }
    }
    std::string sym_expr(const std::string& x) { return camera_frame(fold_indices(choose(subst(expand(trim(x)))))); }
    bool sym_statement(const std::string& line_in, const std::string& self, Sym& st) {
        std::string line = line_in;
        if (const size_t at = line.find(".remove_updater("); at != std::string::npos && line.back() == ')') {  // an updater that removes itself
            std::string f = trim(line.substr(at + 16, line.size() - at - 17));
            if (starts_with(f, "self.")) f = f.substr(5);
            for (auto& name : sym_names_) if (name == f) { line = line.substr(0, at) + ".remove_updater(" + line.substr(0, at) + ".updaters[-1])"; break; }
        }
        if (line == "pass") return true;
        if (line == "return" || starts_with(line, "return ")) {
            st.ret = line.size() > 7 ? sym_expr(line.substr(7)) : "None";
            st.returned = true;
            return true;
        }
        if (starts_with(line, "if ")) {  // if x < 0: x = 0
            size_t colon = top_level_word(line, ":");
            if (colon == std::string::npos) return false;
            std::string body = trim(line.substr(colon + 1));
            return sym_if({trim(line.substr(3, colon - 3))}, {[&, body](Sym& s) { return sym_statement(body, self, s); }}, 0, st);
        }
        size_t eq = Importer::top_level_word(line, "=");
        if (eq != std::string::npos && eq > 0 && eq + 1 < line.size() && line[eq + 1] != '=' && std::string("!<>").find(line[eq - 1]) == std::string::npos) {
            char op = line[eq - 1];
            bool aug = op == '+' || op == '-' || op == '*' || op == '/' || op == '%';
            const size_t op_len = !aug ? 0 : eq > 2 && (op == '*' || op == '/') && line[eq - 2] == op ? 2 : 1;  // **= and //=
            const std::string sign(op_len, op);
            std::string lhs = trim(line.substr(0, eq - op_len)), index;
            if (!aug && whole_bracket(lhs, '(')) lhs = trim(lhs.substr(1, lhs.size() - 2));  // (x, y, z) = pos
            if (!lhs.empty() && lhs.back() == ']' && lhs.find('[') != std::string::npos) {  // m.velocity[0] *= -1: the array with another item
                const size_t open = lhs.rfind('[');
                double k = 0;
                if (!number_of(sym_expr(lhs.substr(open + 1, lhs.size() - open - 2)), k)) return false;
                lhs = trim(lhs.substr(0, open));
                const std::string base = sym_expr(lhs);
                const size_t dot = base.rfind('.');
                auto size = state_sizes_.find(dot == std::string::npos ? lhs : base.substr(dot + 1));
                const int n = size == state_sizes_.end() ? 3 : size->second, at = (int)k < 0 ? (int)k + n : (int)k;
                if (at < 0 || at >= n) return false;
                auto item = [&](int j) { return wrap(base) + "[" + std::to_string(j) + "]"; };
                std::string all;
                for (int j = 0; j < n; ++j) all += (j ? ", " : "") + (j != at ? item(j) : aug ? item(j) + " " + sign + " " + wrap(sym_expr(line.substr(eq + 1))) : sym_expr(line.substr(eq + 1)));
                return sym_statement(lhs + " = np.array([" + all + "])", self, st);
            }
            size_t dot = lhs.rfind('.');
            if (dot != std::string::npos && dot > 0 && is_valid_identifier(lhs.substr(dot + 1)) && top_level_word(lhs, ",") == std::string::npos) {  // mob.t += dt: state kept on a mobject
                std::string owner = sym_expr(lhs.substr(0, dot)), name = lhs.substr(dot + 1), value = sym_expr(line.substr(eq + 1));
                bool mine = !self.empty() && trim(lhs.substr(0, dot)) == self;
                if (!mine && !sym_loop_.count(owner.substr(0, owner.find_first_of("[."))) && !(is_object_ref(owner) && obj(owner.substr(0, owner.find_first_of("[."))))) return false;
                if (aug) value = owner + "." + name + " " + sign + " " + wrap(value);
                bool known = false;
                setter_call(name, "", &known);
                sym_freeze(st, owner, known ? "" : name);
                Sym::Call c;
                c.plain = mine;
                c.chain = setter_call(name, value);
                c.text = owner + "." + c.chain;
                st.calls.push_back(c);
                return true;
            }
            if (!aug && top_level_word(lhs, ",") != std::string::npos) {  // x, y, z = pos: each name is that item of the value
                std::string names_text = lhs;
                if (names_text.size() > 2 && ((names_text[0] == '(' && names_text.back() == ')') || (names_text[0] == '[' && names_text.back() == ']')))
                    names_text = names_text.substr(1, names_text.size() - 2);
                std::vector<std::string> names;
                for (auto& n : split_args(names_text)) names.push_back(trim(n));
                bool attributes = names.size() > 1;  // m.x, m.v = m.x + m.v * dt, m.v - m.x * dt: both from the values before
                for (auto& n : names) attributes = attributes && n.rfind('.') != std::string::npos && is_valid_identifier(n.substr(n.rfind('.') + 1)) && n.substr(0, n.rfind('.')) == names[0].substr(0, names[0].rfind('.'));
                bool some = false;
                for (auto& n : names) some = some || n.find('.') != std::string::npos;
                if (some && !attributes) {  // a.v, b.v = b.v, a.v: the values first, then one by one
                    std::string rhs = sym_expr(line.substr(eq + 1));
                    if (whole_bracket(rhs, '(') || whole_bracket(rhs, '[')) rhs = rhs.substr(1, rhs.size() - 2);
                    auto items = split_args(rhs);
                    if (items.size() != names.size()) return false;
                    std::vector<std::string> held;
                    for (size_t k = 0; k < names.size(); ++k) {
                        Var v;
                        v.text = trim(items[k]);
                        held.push_back("item_" + std::to_string(k));
                        vars[held[k]] = v;
                        sym_let(st, held[k], v.text);
                    }
                    for (size_t k = 0; k < names.size(); ++k) if (!sym_statement(names[k] + " = " + held[k], self, st)) return false;
                    return true;
                }
                if (attributes) {
                    const std::string mine = trim(names[0].substr(0, names[0].rfind('.'))), owner = sym_expr(mine);
                    if (mine != self && !(is_object_ref(owner) && obj(owner.substr(0, owner.find_first_of("[."))))) return false;
                    std::string rhs = sym_expr(line.substr(eq + 1));
                    if (whole_bracket(rhs, '(') || whole_bracket(rhs, '[')) rhs = rhs.substr(1, rhs.size() - 2);
                    auto items = split_args(rhs);
                    if (items.size() != names.size()) return false;
                    Sym::Call c;
                    c.plain = mine == self;
                    for (size_t k = 0; k < names.size(); ++k) {
                        const std::string n = names[k].substr(names[k].rfind('.') + 1);
                        bool known = false;
                        setter_call(n, "", &known);
                        if (known) return false;
                        sym_freeze(st, owner, n);
                        c.chain += (k ? ", " : "set(") + n + "=" + trim(items[k]);
                    }
                    c.chain += ")";
                    c.text = owner + "." + c.chain;
                    st.calls.push_back(c);
                    return true;
                }
                for (auto& n : names) if (!is_valid_identifier(n)) return false;
                if (names.size() < 2) return false;
                std::string value = sym_expr(line.substr(eq + 1));
                std::vector<std::string> items;
                if (whole_bracket(value, '[') || whole_bracket(value, '(')) items = split_args(value.substr(1, value.size() - 2));
                if (items.empty() && top_level_word(value, ",") != std::string::npos) items = split_args(value);  // a, b = 1, 2
                if (!items.empty() && items.size() != names.size()) return false;
                for (size_t k = 0; k < names.size(); ++k) {
                    Var item;
                    item.text = items.empty() ? wrap(value) + "[" + std::to_string(k) + "]" : trim(items[k]);
                    vars[names[k]] = item;
                    sym_let(st, names[k], item.text);
                }
                return true;
            }
            if (!is_valid_identifier(lhs)) return false;
            sym_hold(line.substr(eq + 1));
            sym_used_.erase(lhs);
            std::string rhs = sym_expr(line.substr(eq + 1));
            Var v;
            if (aug) {
                auto old = vars.find(lhs);
                if (old == vars.end() || old->second.is_lambda || old->second.is_function) return false;
                rhs = wrap(old->second.text) + " " + sign + " " + wrap(rhs);
            }
            double n;
            if (!aug) rhs = made_rate_func(rhs);
            if (!aug && starts_with(rhs, "lambda") && rhs.find(':') != std::string::npos) {
                size_t colon = rhs.find(':');
                for (auto& a : split_args(rhs.substr(6, colon - 6))) {
                    v.params.push_back(trim(a.substr(0, a.find('='))));
                    v.defaults.push_back(a.find('=') == std::string::npos ? "" : subst(trim(a.substr(a.find('=') + 1))));
                }
                v.is_lambda = true;
                v.text = trim(rhs.substr(colon + 1));
            } else v.text = number_of(rhs, n) ? typed_text(rhs, n) : rhs;
            vars[lhs] = v;
            if (v.is_lambda) st.lets.erase(lhs); else sym_let(st, lhs, v.text);
            return true;
        }
        if (!self.empty() && starts_with(line, self + ".") && (line.find('.', self.size() + 1) > line.find('(') || starts_with(sym_expr(line), sym_expr(self) + "."))) {  // mob.move_to(...) (box.label.move_to(...) with a label the class has: that object)
            size_t pos = self.size() + 1;
            std::string method, args;
            if (!read_call(line, pos, method, args)) return false;
            Sym::Call c;
            c.plain = true;
            const std::string owner = sym_expr(self);
            if (pos < line.size()) sym_freeze(st, owner);  // m.shift(a).set_x(p): p is what it was before the shift
            c.chain = sym_expr(line.substr(self.size() + 1));
            c.text = owner + "." + c.chain;
            sym_freeze(st, owner);
            st.calls.push_back(c);
            return true;
        }
        {   // g.add(Dot()), items.append(x), g.arrange(RIGHT): a group or a list the function makes
            size_t dot = line.find('.'), pos = dot + 1;
            auto it = dot == std::string::npos ? vars.end() : vars.find(line.substr(0, dot));
            std::string method, args;
            if (it != vars.end() && !it->second.is_function && !it->second.is_lambda && !it->second.text.empty() && read_call(line, pos, method, args)) {
                const std::string name = it->first, old = it->second.text;
                const size_t open = old.find('(');
                const bool made = std::isupper((unsigned char)old[0]) && open != std::string::npos && Registry::get().mobject(old.substr(0, open));
                const bool group = (starts_with(old, "VGroup(") || starts_with(old, "Group(")) && match_bracket(old, open) == old.size() - 1;
                if ((group && method == "add" && pos == line.size()) || (whole_bracket(old, '[') && method == "append" && pos == line.size())) {
                    if (sym_used_.count(name)) return false;
                    sym_hold(args);
                    const std::string item = sym_expr(args);
                    vars[name].text = old.substr(0, old.size() - 1) + (old[old.size() - 2] == '(' || old[old.size() - 2] == '[' ? "" : ", ") + item + old.back();
                    return true;
                }
                if (made) {
                    if (sym_used_.count(name)) return false;
                    sym_hold(line.substr(dot));
                    vars[name].text = old + sym_expr(line.substr(dot));
                    return true;
                }
            }
        }
        {   // other.set_stroke(opacity=1): a call on another object of the scene
            {   // step(m, dt): a helper that does something, in place
                size_t pos = 0;
                std::string name, given;
                if (read_call(line, pos, name, given) && pos == line.size()) {
                    if (starts_with(name, "self.")) name = name.substr(5);
                    auto f = vars.find(name);
                    std::vector<std::string> values;
                    if (f != vars.end() && f->second.is_function) {
                        for (auto& a : split_args(given)) values.push_back(sym_expr(a));
                        for (size_t k = values.size(); k < f->second.defaults.size(); ++k) values.push_back(sym_expr(f->second.defaults[k]));
                        bool ok = values.size() == f->second.params.size();
                        for (auto& v : values) { std::string k, x; ok = ok && !v.empty() && !split_keyword(v, k, x) && v[0] != '*'; }
                        Sym inner;
                        if (!ok || !symbolic(name, values, inner)) return false;
                        inner.prune();
                        if (inner.returned && inner.ret != "None" && inner.calls.empty()) return true;
                        if (inner.returned && inner.ret != "None") return false;
                        if (inner.calls.empty()) return true;
                        sym_freeze(st, "");
                        for (auto& v : values) if (is_object_ref(v)) sym_freeze(st, v);
                        Sym::Call c;
                        c.text = inner.calls.size() == 1 ? inner.calls[0].text : inner.tuple();
                        st.calls.push_back(c);
                        return true;
                    }
                }
            }
            std::string text = sym_expr(line), target, method, args;
            const bool part = split_method_call(text, target, method, args) && sym_loop_.count(target.substr(0, target.find_first_of("[.")));  // m[0], a loop's d
            if (part || (!target.empty() && is_object_ref(target) && obj(target.substr(0, target.find_first_of("[."))))) {
                Sym::Call c;
                if (match_bracket(line, line.find('(')) != line.size() - 1) { sym_freeze(st, target); text = sym_expr(line); }
                c.text = text;
                sym_freeze(st, target);
                st.calls.push_back(c);
                return true;
            }
        }
        return false;
    }
    bool sym_if(const std::vector<std::string>& conds, const std::vector<std::function<bool(Sym&)>>& bodies, size_t k, Sym& st) {
        if (k >= conds.size()) return true;
        if (conds[k].empty()) return bodies[k](st);  // else
        std::string c = sym_expr(conds[k]);
        double n;
        if (number_of(c, n) || number_of(fold_none(c), n)) return n != 0 ? bodies[k](st) : sym_if(conds, bodies, k + 1, st);
        const auto before = vars;
        Sym then = st, other = st;
        if (!bodies[k](then)) { vars = before; return false; }
        auto vars_then = vars;
        vars = before;
        auto begins = [&](const Sym& s) { return s.calls.size() >= st.calls.size() && std::equal(st.calls.begin(), st.calls.end(), s.calls.begin()); };
        if (!sym_if(conds, bodies, k + 1, other) || !begins(then) || !begins(other) ||
            (then.returned != other.returned && !(sym_last_ && (then.returned ? then : other).ret == "None"))) {  // (an updater that ends early)
            vars = before;
            return false;
        }
        const size_t from = st.calls.size();
        const bool changes = then.done() != st.done() || other.done() != st.done();
        if (changes) {
            // (a variable that was read before keeps its value in both branches)
            auto all = vars_then;
            for (auto& [name, let] : st.lets) {
                auto a = all.find(name), b = vars.find(name);
                auto was = before.find(name);
                if (a == all.end() || b == vars.end() || was == before.end() || a->second.text == b->second.text) continue;
                if ((a->second.text == let || a->second.text == was->second.text) && (b->second.text == let || b->second.text == was->second.text)) all[name].text = b->second.text = let;
            }
            for (auto& [name, v] : all) if (auto it = vars.find(name); it != vars.end() && it->second.text != v.text && !v.is_lambda && !v.is_function) {
                sym_let(st, "if", c);  // the condition as it was: it is asked again for the variable
                if (auto let = st.lets.find("if"); let != st.lets.end()) { c = let->second; st.lets.erase(let); }
                break;
            }
            vars_then = all;
        }
        const size_t lets_end = st.calls.size();
        Sym a_, b_;
        a_.calls.assign(then.calls.begin() + (long long)from, then.calls.end());
        b_.calls.assign(other.calls.begin() + (long long)from, other.calls.end());
        if (changes) {
            a_.prune();
            b_.prune();
            if (a_.calls.size() <= 1 && b_.calls.size() <= 1)
                st.calls.push_back(either(a_.calls.empty() ? nullptr : &a_.calls[0], b_.calls.empty() ? nullptr : &b_.calls[0], c));
            else {  // several calls: the condition is asked once
                auto side = [](const Sym& s) { return s.calls.empty() ? std::string("None") : s.calls.size() == 1 && s.calls[0].let.empty() ? s.calls[0].text : s.tuple(); };
                Sym::Call group;
                group.text = side(a_) + " if " + c + " else " + side(b_);
                st.calls.push_back(group);
            }
            std::set<std::string> inner;  // values that only one branch knows
            for (auto* s : {&then, &other}) for (size_t k = from; k < s->calls.size(); ++k) if (!s->calls[k].let.empty()) inner.insert(s->calls[k].let);
            for (size_t k = from; k < lets_end; ++k) inner.erase(st.calls[k].let);
            for (auto& let : inner) for (std::map<std::string, Var>* all : {&vars_then, &vars}) for (auto& [name, v] : *all) {
                auto was = before.find(name);
                if (was != before.end() && Sym::names(v.text, let)) { vars = before; return false; }
            }
        }
        for (auto& [name, v] : vars_then) {
            auto it = vars.find(name);
            if (it == vars.end()) vars[name] = v;
            else if (std::string more; it->second.text != v.text && added_to(it->second.text, v.text, more)) {  // if c: g.add(x)
                std::string& t = it->second.text;
                t = t.substr(0, t.size() - 1) + (t[t.size() - 2] == '(' || t[t.size() - 2] == '[' ? "" : ", ") + "*([" + more + "] if " + c + " else [])" + t.back();
            } else if (it->second.text != v.text && !v.is_lambda && !v.is_function && !it->second.is_lambda && !it->second.is_function)
                it->second.text = "(" + v.text + " if " + c + " else " + it->second.text + ")";
        }
        for (auto& [name, v] : vars) if (auto was = before.find(name); !v.is_lambda && !v.is_function && (was == before.end() || was->second.text != v.text)) {
            auto let = st.lets.find(name);
            if (let == st.lets.end() || let->second != v.text) sym_let(st, name, v.text);
        }
        if (then.returned && other.returned) {
            st.returned = true;
            st.ret = "(" + then.ret + " if " + c + " else " + other.ret + ")";
        }
        return true;
    }
    bool sym_block(const std::vector<SrcLine>& L, size_t a, size_t b, const std::string& self, Sym& st) {
        for (size_t i = a; i < b && !st.returned;) {
            if (L[i].comment) { ++i; continue; }
            auto block_end = [&](size_t from) {
                size_t j = from + 1;
                while (j < b && (L[j].indent > L[from].indent || (L[j].comment && j + 1 < b && L[j + 1].indent > L[from].indent))) ++j;
                return j;
            };
            size_t j = block_end(i);
            std::string line = L[i].line;
            if (j == i + 1 && starts_with(line, "if ") && j < b && !L[j].comment && L[j].line != "else:" && !starts_with(L[j].line, "elif ") && !starts_with(L[j].line, "else:")) {  // if dt == 0: return
                const size_t colon = top_level_word(line, ":");
                const std::string then = colon == std::string::npos ? "" : trim(line.substr(colon + 1));
                if (then == "return" || starts_with(then, "return ")) {
                    const bool last_before = sym_last_;
                    const bool ok = sym_if({trim(line.substr(3, colon - 3)), ""}, {[&, then](Sym& s) { return sym_statement(then, self, s); }, [&, j](Sym& s) { return sym_block(L, j, b, self, s); }}, 0, st);
                    sym_last_ = last_before;
                    return ok;
                }
            }
            if (j == i + 1) {
                if (!sym_statement(line, self, st)) return false;
                i = j;
                continue;
            }
            if (starts_with(line, "for ") && line.back() == ':' && !(j < b && L[j].line == "else:")) {
                const bool last_before = sym_last_;
                sym_last_ = false;
                const bool ok = sym_for(L, i, j, self, st);
                sym_last_ = last_before;
                if (!ok) return false;
                i = j;
                continue;
            }
            if (!starts_with(line, "if ") || line.back() != ':') return false;  // while, def, with
            std::vector<std::string> conds = {line.substr(3, line.size() - 4)};
            std::vector<std::function<bool(Sym&)>> bodies = {[&, i, j](Sym& s) { return sym_block(L, i + 1, j, self, s); }};
            while (j < b && !L[j].comment && L[j].indent == L[i].indent && (starts_with(L[j].line, "elif ") || L[j].line == "else:")) {
                size_t k = block_end(j), from = j;
                conds.push_back(L[j].line == "else:" ? "" : L[j].line.substr(5, L[j].line.size() - 6));
                bodies.push_back([&, from, k](Sym& s) { return sym_block(L, from + 1, k, self, s); });
                j = k;
            }
            if (!conds.back().empty()) {  // `if dt == 0: return`, `if a: return x`: the rest is the else of it
                size_t last = j;
                while (last > i + 1 && L[last - 1].comment) --last;
                if (L[last - 1].line == "return" || starts_with(L[last - 1].line, "return ")) {
                    conds.push_back("");
                    bodies.push_back([&, j](Sym& s) { return sym_block(L, j, b, self, s); });
                    j = b;
                }
            }
            const bool last_before = sym_last_;
            sym_last_ = last_before && j >= b;
            const bool ok = sym_if(conds, bodies, 0, st);
            sym_last_ = last_before;
            if (!ok) return false;
            i = j;
        }
        return true;
    }
    bool symbolic(const std::string& name, const std::vector<std::string>& values, Sym& st) {
        auto it = vars.find(name);
        if (it == vars.end() || sym_depth_ >= 16 || stack_used() > kStackForNesting / 4 * 3) return false;
        const Var f = it->second;
        const auto saved = vars;
        ++sym_depth_;
        const bool live_before = t_var_live;
        t_var_live = true;
        sym_names_.push_back(name);
        for (size_t i = 0; i < values.size() && i < f.params.size(); ++i) {
            Var v;
            double n;
            v.text = number_of(values[i], n) ? typed_text(values[i], n) : trim(values[i]);
            vars[f.params[i]] = v;
        }
        const auto loop_before = sym_loop_, used_before = sym_used_;
        sym_used_.clear();
        const bool last_before = sym_last_;
        sym_last_ = true;
        if (!f.params.empty() && !values.empty() && values[0] == f.params[0]) sym_loop_.insert(f.params[0]);  // (the argument of an updater: m[0].shift(UP))
        bool ok = sym_block(f.lines, 1, f.lines.size(), f.params.empty() ? "" : f.params[0], st);
        sym_loop_ = loop_before;
        sym_used_ = used_before;
        sym_last_ = last_before;
        sym_names_.pop_back();
        --sym_depth_;
        t_var_live = live_before;
        vars = saved;
        return ok;
    }
    // f(a, b) inside an expression: the expression it returns
    bool symbolic_call(const std::string& name, const std::string& args, std::string& result) {
        const Var f = vars[name];
        std::vector<std::string> values = f.defaults;
        std::vector<bool> given(values.size(), false);
        size_t next = 0;
        for (auto& a : split_args(args)) {
            std::string k, v;
            if (split_keyword(a, k, v)) {
                auto it = std::find(f.params.begin(), f.params.end(), k);
                if (it == f.params.end()) return false;
                values[(size_t)(it - f.params.begin())] = trim(v);
                given[(size_t)(it - f.params.begin())] = true;
            } else {
                if (next >= values.size() || trim(a).compare(0, 1, "*") == 0) return false;
                values[next] = trim(a);
                given[next++] = true;
            }
        }
        for (size_t i = 0; i < values.size(); ++i) if (!given[i] && f.defaults[i].empty()) return false;
        Sym st;
        if (!symbolic(name, values, st)) return false;
        st.prune();
        if (st.returned && st.calls.empty()) { result = st.ret; return true; }
        if (!st.returned && st.only_plain() && !values.empty()) {  // update(m): the calls on m
            result = st.chain(wrap(values[0]));
            return true;
        }
        return false;
    }
    // add_updater(lambda m, dt: step(m, dt, 2)): what a function does that is more than one chain of calls
    bool lambda_does(const std::string& body, const std::set<std::string>& own, std::string& result) {
        size_t pos = 0;
        std::string name, args;
        if (!read_call(body, pos, name, args) || pos != body.size()) return false;
        if (starts_with(name, "self.")) name = name.substr(5);
        auto it = vars.find(name);
        if (it == vars.end() || !it->second.is_function) return false;
        const auto loop_before = sym_loop_;
        const auto saved = vars;
        for (auto& n : own) { sym_loop_.insert(n); vars.erase(n); }
        Sym st;
        const bool ok = sym_statement(body, "", st);
        sym_loop_ = loop_before;
        vars = saved;
        st.prune();
        if (!ok || st.calls.empty()) return false;
        const std::string& only = st.calls[0].text;
        result = st.calls.size() == 1 && (whole_bracket(only, '(') || own.count(only.substr(0, only.find('.')))) ? only : st.tuple();
        return true;
    }
    // f given by name (always_redraw(get_dot), add_updater(update), axes.plot(signal)): the lambda that does the same
    bool function_lambda(const std::string& name, std::string& result) {
        const Var f = vars[name];
        std::vector<std::string> values;
        std::string params;
        for (size_t i = 0; i < f.params.size(); ++i) {
            if (i == 1 && f.params[i] == "dt" && !f.defaults[0].size() && !f.defaults[i].empty()) {  // def update(m, dt=0): an updater gets it
                values.push_back("dt");
                params += ", dt=" + subst(f.defaults[i]);
                continue;
            }
            if (!f.defaults[i].empty()) { values.push_back(subst(f.defaults[i])); continue; }
            if (values.size() != i) return false;  // a required parameter after an optional one
            values.push_back(f.params[i]);
            params += (params.empty() ? " " : ", ") + f.params[i];
        }
        Sym st;
        if (!symbolic(name, values, st)) return false;
        st.prune();
        if (st.returned && st.calls.empty()) { result = "lambda" + params + ": " + st.ret; return true; }
        if (!st.returned && !st.calls.empty() && !f.params.empty()) {  // several things, or state: a tuple of calls
            result = "lambda" + params + ": " + (st.only_plain() ? st.chain(f.params[0]) : st.tuple());
            return true;
        }
        return false;
    }

    bool condition(const std::vector<SrcLine>& L, const std::vector<std::pair<size_t, size_t>>& branches) {
        for (auto& [a, b] : branches) {
            const std::string& head = L[a].line;
            double n = 1;
            if (head != "else:") {
                size_t from = starts_with(head, "elif ") ? 5 : 3;
                if (!truth(head.substr(from, head.size() - from - 1), n)) return false;
            }
            if (n != 0) { run(L, a + 1, b); return true; }
        }
        return true;
    }
    // def f(a, b): statements; return value  -> a function whose calls are unrolled
    bool full_def(const std::vector<SrcLine>& L, size_t a, size_t b) {
        size_t pos = 4;
        std::string name, args;
        const std::string& head = L[a].line;
        if (!read_call(head, pos, name, args) || head.substr(pos) != ":" || !is_valid_identifier(name)) return false;
        Var v;
        v.is_function = true;
        for (auto& x : split_args(args)) {
            std::string t = trim(x);
            if (starts_with(t, "**") && is_valid_identifier(t.substr(2))) { v.kwargs = t.substr(2); continue; }  // keywords passed on
            if (t.empty() || t[0] == '*') return false;  // *args
            size_t eq = t.find('=');
            std::string n = trim(t.substr(0, std::min(eq, t.find(':'))));
            if (n == "self") continue;
            if (!is_valid_identifier(n)) return false;
            v.params.push_back(n);
            v.defaults.push_back(eq == std::string::npos ? "" : trim(t.substr(eq + 1)));
        }
        for (size_t k = a + 1; k < b; ++k)
            if (!L[k].comment && (starts_with(L[k].line, "yield") || starts_with(L[k].line, "global ") || starts_with(L[k].line, "nonlocal "))) return false;
        v.lines.assign(L.begin() + (long long)a, L.begin() + (long long)b);
        vars[name] = v;
        return true;
    }
    // The def itself as Python, once: something uses the function in a way that cannot be unrolled.
    void emit_function(const std::string& name) {
        auto it = vars.find(name);
        if (it == vars.end() || !it->second.is_function || it->second.emitted) return;
        it->second.emitted = true;
        const std::vector<SrcLine> lines = it->second.lines;
        std::string text;
        size_t cut = (size_t)std::max(0, lines[0].indent);
        for (auto& l : lines) {
            if (l.comment) continue;
            text += (text.empty() ? "" : "\n") + std::string((size_t)std::max(0, l.indent - (int)cut), ' ') + l.line;
        }
        size_t saved = mark_;
        mark_ = std::string::npos;
        keep_as_code(text, "a function the editor cannot unroll here");
        mark_ = saved;
    }
    // f(args): the statements of f, with its parameters bound, run here; the text of what it returns.
    bool call_function(const std::string& name, const std::string& args, std::string& result) {
        const Var f = vars[name];
        if (fn_depth_ >= 24 || ++calls_unrolled_ > 20000) return false;  // (a recursion the importer does not see the end of)
        if (stack_used() > kStackForNesting / 2) return false;  // (what is unrolled is read as well, which takes the other half)
        std::vector<std::string> values = f.defaults;
        std::vector<bool> given(values.size(), false);
        size_t next = 0;
        std::string extra;  // keywords for **kwargs: a dict
        for (auto& a : split_args(args)) {
            std::string k, v;
            if (split_keyword(a, k, v)) {
                auto it = std::find(f.params.begin(), f.params.end(), k);
                if (it == f.params.end()) {
                    if (f.kwargs.empty()) return false;
                    extra += (extra.empty() ? "" : ", ") + ("\"" + k + "\": ") + camera_frame(fold_indices(choose(subst(expand(trim(v))))));
                    continue;
                }
                values[(size_t)(it - f.params.begin())] = trim(v);
                given[(size_t)(it - f.params.begin())] = true;
            } else {
                if (next >= values.size() || trim(a).compare(0, 1, "*") == 0) return false;
                values[next] = trim(a);
                given[next++] = true;
            }
        }
        for (size_t i = 0; i < values.size(); ++i) if (!given[i] && f.defaults[i].empty()) return false;
        for (auto& v : values) v = camera_frame(fold_indices(choose(subst(expand(v)))));  // in the caller's scope
        auto saved = vars;
        if (!f.kwargs.empty()) { Var kw; kw.text = "{" + extra + "}"; vars[f.kwargs] = kw; }
        if (!f.ctor_of.empty()) { ctor_stack_.push_back({f.ctor_of, f.self_name}); ctor_attrs_.emplace_back(); }
        bool was_returning = returning_;
        std::string was_text = return_text_;
        returning_ = false;
        return_text_.clear();
        loop_stack.push_back(call_count_[name]++);
        ++fn_depth_;
        for (size_t i = 0; i < values.size(); ++i) {
            vars.erase(f.params[i]);
            if (!assignment(f.params[i] + " = " + values[i], f.params[i] + " = " + values[i])) { Var v; v.text = values[i]; vars[f.params[i]] = v; }
        }
        run(f.lines, 1, f.lines.size());
        --fn_depth_;
        loop_stack.pop_back();
        result = return_text_;
        if (!f.ctor_of.empty()) {  // the object knows its class and what the constructor has put on `self`
            std::string id = unwrapped(result);
            std::vector<SrcLine> now;
            if (obj(id)) {
                obj_class_[id] = f.ctor_of;
                for (auto& [k, v] : ctor_attrs_.back()) {
                    attrs_[id][k] = v;
                    if (live_attrs_.count(k)) { SrcLine set; set.line = set.rel = id + "." + k + " = " + v; set.no = t_diag.line; now.push_back(set); }
                }
            }
            ctor_stack_.pop_back();
            ctor_attrs_.pop_back();
            for (auto& l : now) run_statement(l);
        }
        returning_ = was_returning;
        return_text_ = was_text;
        for (auto& [k, v] : saved) if (v.is_function && vars.count(k) && vars[k].emitted) v.emitted = true;
        vars = saved;
        return true;
    }
    // Every call of a function defined in the script, replaced by what it returns (the statements have run by then).
    std::string expand_calls(const std::string& s) {
        bool any = false;
        for (auto& [k, v] : vars) any = any || v.is_function;
        if (!any) return s;
        std::string out;
        for (size_t i = 0; i < s.size();) {
            char ch = s[i];
            if (ch == '"' || ch == '\'') { size_t e = skip_string(s, i); out += s.substr(i, e - i); i = e; continue; }
            if (!is_ident_char(ch) || std::isdigit((unsigned char)ch) || (i > 0 && is_ident_char(s[i - 1]))) { out += s[i++]; continue; }
            size_t e = i;
            while (e < s.size() && is_ident_char(s[e])) ++e;
            std::string id = s.substr(i, e - i);
            if (id == "lambda") {  // what is inside a lambda runs later, at every frame: left alone
                size_t end = e;
                for (int depth = 0; end < s.size(); ++end) {
                    char c = s[end];
                    if (c == '"' || c == '\'') { end = skip_string(s, end) - 1; continue; }
                    if (c == '(' || c == '[' || c == '{') ++depth;
                    else if (c == ')' || c == ']' || c == '}') { if (--depth < 0) break; }
                }
                out += s.substr(i, end - i);
                i = end;
                continue;
            }
            bool method = i >= 5 && s.compare(i - 5, 5, "self.") == 0 && (i == 5 || !is_ident_char(s[i - 6]));
            auto it = (i > 0 && s[i - 1] == '.' && !method) ? vars.end() : vars.find(id);
            if (it == vars.end() || !it->second.is_function) { out += id; i = e; continue; }
            size_t close = e < s.size() && s[e] == '(' ? match_bracket(s, e) : std::string::npos;
            std::string result;
            if (close != std::string::npos && call_function(id, expand_calls(s.substr(e + 1, close - e - 1)), result)) {
                if (method) out.erase(out.size() - 5);
                out += result.empty() ? "None" : wrap(result);
                i = close + 1;
            } else if (close == std::string::npos) {  // given by name: subst() makes a lambda of it
                out += id;
                i = e;
            } else {
                emit_function(id);
                out += id;
                i = e;
            }
        }
        return out;
    }
    // def f(x): return expr  -> a function variable
    bool simple_def(const std::vector<SrcLine>& L, size_t a, size_t b) {
        std::vector<size_t> body;
        for (size_t k = a + 1; k < b; ++k) if (!L[k].comment) body.push_back(k);
        size_t pos = 4;
        std::string name, args;
        const std::string& head = L[a].line;
        if (body.size() != 1 || !starts_with(L[body[0]].line, "return ") || !read_call(head, pos, name, args) || head.substr(pos) != ":" ||
            !is_valid_identifier(name))
            return false;
        Var v;
        v.is_lambda = true;
        std::set<std::string> params;
        for (auto& x : split_args(args)) {
            std::string n = trim(x.substr(0, x.find_first_of("=:")));
            if (n == "self") continue;
            v.params.push_back(n);
            v.defaults.push_back(x.find('=') == std::string::npos ? "" : subst(trim(x.substr(x.find('=') + 1))));
            params.insert(n);
        }
        v.text = subst(trim(L[body[0]].line.substr(7)), params);
        vars[name] = v;
        return true;
    }
    std::set<std::string> live_attrs_;        // attributes that functions change while the scene plays
    std::map<std::string, int> state_sizes_;  // attributes that hold an array: how many numbers
    // [1, 0, 0], np.array([2, 0]), RIGHT * 2 + UP as np.array([...]); "" for anything else
    static std::string number_array(const std::string& text) {
        std::vector<double> list;
        Vec3 v;
        if (text.empty() || text[0] == '"' || text[0] == '\'') return "";
        if (vector_of(text, v) && !is_list(text)) list = {v.x, v.y, v.z};
        else if (std::string why; !array_value(text, list, &why) || list.empty() || list.size() > 64) return "";
        std::string out = "np.array([";
        for (size_t k = 0; k < list.size(); ++k) out += (k ? ", " : "") + number_text(list[k]);
        return out + "])";
    }
    static size_t lambda_colon(const std::string& text, size_t at) {
        int depth = 0;
        for (size_t i = at; i < text.size(); ++i) {
            if (text[i] == '(' || text[i] == '[' || text[i] == '{') ++depth;
            else if (text[i] == ')' || text[i] == ']' || text[i] == '}') { if (--depth < 0) return std::string::npos; }
            else if (text[i] == ':' && depth == 0) return i;
        }
        return std::string::npos;
    }
    // A line with a lambda that is called at the frames: add_updater(lambda ...), or f = lambda ... with add_updater(f) somewhere
    static bool frame_lambda(const std::string& line, const std::string& all) {
        const size_t at = line.find("lambda");
        if (at == std::string::npos) return false;
        for (const char* fn : {"add_updater(", "always_redraw(", "UpdateFromFunc(", "UpdateFromAlphaFunc("}) if (line.find(fn) != std::string::npos) return true;
        const size_t eq = line.find('=');
        const std::string name = eq == std::string::npos || eq > at ? "" : trim(line.substr(0, eq));
        if (!is_valid_identifier(name)) return false;
        for (const char* fn : {"add_updater(", "always_redraw("}) if (all.find(fn + name + ")") != std::string::npos || all.find(fn + name + ",") != std::string::npos) return true;
        return false;
    }
    static std::vector<std::string> loop_names(const std::string& line) {
        const size_t in = line.find(" in ");
        std::string t = in == std::string::npos ? "" : line.substr(4, in - 4);
        for (char& c : t) if (c == '(' || c == ')') c = ' ';
        std::vector<std::string> out;
        for (auto& n : split_args(t)) out.push_back(trim(n));
        return out;
    }
    // Python looks a variable up when a function runs: `speed = 3` after add_updater(lambda m, dt: m.rotate(speed * dt)) counts, and
    // the lambdas made in a loop all see its last `i`. The numbers for which that makes a difference go into `copies`.
    template <class Defs>
    void read_later(const std::vector<SrcLine>& L, const Defs& defs, std::set<std::string>& held, std::set<std::string>& copies) {
        std::string all;
        for (auto& l : L) if (!l.comment) all += l.line + "\n";
        auto end_of = [&](size_t i) { size_t j = i + 1; while (j < L.size() && (L[j].comment || L[j].indent > L[i].indent)) ++j; return j; };
        std::vector<bool> in_def(L.size(), false);
        struct Closure { size_t at; std::set<std::string> reads; };
        std::vector<Closure> closures;
        auto words = [](const std::string& text, const std::set<std::string>& own, std::set<std::string>& out) {
            for (size_t i = 0; i < text.size();) {
                const bool f = i > 0 && (text[i - 1] == 'f' || text[i - 1] == 'F');
                if ((text[i] == '"' || text[i] == '\'') && !f) { i = skip_string(text, i); continue; }
                size_t e = i;
                while (e < text.size() && is_ident_char(text[e])) ++e;
                if (e == i) { ++i; continue; }
                std::string w = text.substr(i, e - i);
                if (w == "self" && e < text.size() && text[e] == '.') { size_t k = e + 1; while (k < text.size() && is_ident_char(text[k])) ++k; w = text.substr(i, k - i); e = k; }
                if ((i == 0 || text[i - 1] != '.') && !own.count(w)) out.insert(w);
                i = e;
            }
        };
        for (auto& d : defs) {
            Closure c;
            c.at = d.in == &L ? d.a : 0;
            for (size_t k = d.a + 1; k < d.b; ++k) if (!(*d.in)[k].comment && d.frames) words((*d.in)[k].line, d.own, c.reads);
            if (d.in == &L) for (size_t k = d.a; k < d.b; ++k) in_def[k] = true;
            if (d.frames) closures.push_back(c);
        }
        for (size_t i = 0; i < L.size(); ++i) {
            if (L[i].comment || in_def[i] || !frame_lambda(L[i].line, all)) continue;
            for (size_t at = L[i].line.find("lambda"); at != std::string::npos; at = L[i].line.find("lambda", at + 6)) {
                const size_t colon = lambda_colon(L[i].line, at);
                if (colon == std::string::npos) break;
                Closure c;
                c.at = i;
                std::set<std::string> own;
                for (auto& a : split_args(L[i].line.substr(at + 6, colon - at - 6))) own.insert(trim(a.substr(0, a.find('='))));
                words(L[i].line.substr(colon + 1), own, c.reads);
                closures.push_back(c);
            }
        }
        if (closures.empty()) return;
        // what is assigned where; only numbers and what is worked out from numbers
        static const std::regex plain("^(self\\.)?([A-Za-z_]\\w*)\\s*(\\+|-|\\*\\*?|//?|%)?=(?!=)\\s*(.*)$"), word("[A-Za-z_][\\w.]*");
        std::map<std::string, std::vector<std::pair<size_t, std::string>>> values;
        std::map<std::string, std::vector<std::pair<size_t, size_t>>> loops;
        std::set<std::string> other;
        for (size_t i = 0; i < L.size(); ++i) {
            if (L[i].comment || in_def[i]) continue;
            std::smatch m;
            if (starts_with(L[i].line, "for ")) {
                const size_t in = L[i].line.find(" in ");
                const std::string iter = in == std::string::npos ? "" : trim(L[i].line.substr(in + 4));
                auto names = loop_names(L[i].line);
                for (size_t k = 0; k < names.size(); ++k) {
                    const bool number = starts_with(iter, "range(") || (k == 0 && names.size() > 1 && starts_with(iter, "enumerate(")) || starts_with(iter, "np.linspace(") || starts_with(iter, "np.arange(") ||
                                        (names.size() == 1 && iter[0] == '[' && iter.find_first_not_of("0123456789.,+-*/ []():") == std::string::npos);
                    if (!number) other.insert(names[k]);
                    loops[names[k]].push_back({i, end_of(i)});
                }
            } else if (std::regex_match(L[i].line, m, plain)) values[m[1].str() + m[2].str()].push_back({i, m[4].str()});
        }
        auto numeric = [&](const std::string& name, const std::string& text) {
            if (text.empty() || text.find_first_of("\"'{") != std::string::npos || text[0] == '[') return false;
            for (std::sregex_iterator it(text.begin(), text.end(), word), end; it != end; ++it) {
                const std::string w = it->str();
                static const std::set<std::string> known = {"PI", "TAU", "DEGREES", "UP", "DOWN", "LEFT", "RIGHT", "UL", "UR", "DL", "DR", "ORIGIN", "IN", "OUT", "int", "float", "abs", "min", "max", "round", "True", "False"};
                if (it->position() > 0 && std::isdigit((unsigned char)text[(size_t)it->position() - 1])) continue;  // 1e5
                if (w == name || known.count(w) || starts_with(w, "np.") || starts_with(w, "math.")) continue;
                if (loops.count(w) && !other.count(w)) continue;
                return false;
            }
            return true;
        };
        for (auto& c : closures) for (auto& name : c.reads) {
            if (held.count(name) || other.count(name) || copies.count(name)) continue;
            bool later = false, ok = true;
            for (auto& [at, text] : values.count(name) ? values[name] : std::vector<std::pair<size_t, std::string>>()) {
                ok = ok && numeric(name, text);
                later = later || (at > c.at && c.at > 0);
                for (size_t i = 0; i < at; ++i)  // both in one loop
                    later = later || (!L[i].comment && !in_def[i] && starts_with(L[i].line, "for ") && c.at > i && c.at < end_of(i) && at < end_of(i));
            }
            if (loops.count(name)) for (auto& [a, b] : loops[name]) later = later || (c.at > a && c.at < b) || (c.at > 0 && c.at < a);
            if (starts_with(name, "self.")) { if (ok && values.count(name)) held.insert(name); }
            else if (later && ok && (values.count(name) || loops.count(name))) copies.insert(name);
        }
    }
    // Scene.wait(stop_condition=...): the timeline so far and that wait are played, up to the frame after which the condition is true
    bool wait_ends(const std::string& condition, double longest, int frozen, double& duration) {
        Project q = p;
        for (auto& id : pending_defines_) if (!q.steps.empty()) q.steps.back().defines.push_back(id);
        Step st;
        st.kind = StepKind::Wait;
        st.duration = longest;
        st.frozen_frame = frozen;
        st.stop_condition = true;
        q.steps.push_back(st);
        double start = 0;
        try {
            EvalInfo all;
            evaluate(q, 0, &all);
            if (all.step_start.empty()) return false;
            start = all.step_start.back();
        } catch (std::exception&) { return false; }
        struct Found {};
        bool readable = true;
        EvalOptions opt;
        opt.no_traces = true;
        opt.each_frame = [&](double t, const std::map<std::string, MobPtr>& objects) {
            if (t < start - 1e-9) return;
            BuildCtx ctx;
            ctx.fps = q.fps;
            ctx.lookup = [&](const std::string& id) -> MobPtr {
                auto it = objects.find(id);
                if (it != objects.end()) return it->second;
                return object_part([&](const std::string& n) -> MobPtr { auto k = objects.find(n); return k == objects.end() ? nullptr : k->second; }, id);
            };
            bool yes = false;
            if (!live_truth(condition, ctx, yes)) { readable = false; throw Found(); }
            if (yes) { duration = (std::llround((t - start) * q.fps) + 1) / (double)std::max(1, q.fps); throw Found(); }
        };
        duration = longest;
        try { evaluate(q, start + longest, nullptr, opt); } catch (Found&) {} catch (std::exception&) { return false; }
        return readable;
    }
    // Mobject classes written inside construct() are the script's like any other
    void nested_classes(std::vector<SrcLine>& L) {
        auto end_of = [&](size_t i, size_t stop) { size_t j = i + 1; while (j < stop && (L[j].comment || L[j].indent > L[i].indent)) ++j; return j; };
        for (size_t i = 0; i < L.size();) {
            const std::string line = L[i].line;
            if (L[i].comment || !starts_with(line, "class ") || line.back() != ':') { ++i; continue; }
            const size_t j = end_of(i, L.size());
            size_t e = 6;
            while (e < line.size() && is_ident_char(line[e])) ++e;
            const size_t open = line.find('(', e), close = line.find_first_of(",)", open == std::string::npos ? e : open);
            const std::string cls = line.substr(6, e - 6), base = open == std::string::npos || close == std::string::npos ? "" : trim(line.substr(open + 1, close - open - 1));
            std::map<std::string, std::vector<SrcLine>> methods;
            bool plain = !base.empty() && base.find("Scene") == std::string::npos && (Registry::get().mobject(base) || classes_.count(base));
            std::string decorator;
            for (size_t k = i + 1; k < j && plain;) {
                if (L[k].comment) { ++k; continue; }
                if (starts_with(L[k].line, "@override_animate(")) { decorator = L[k++].line; continue; }
                const size_t stop = end_of(k, j);
                size_t n = 4;
                while (n < L[k].line.size() && is_ident_char(L[k].line[n])) ++n;
                plain = starts_with(L[k].line, "def ");
                if (plain) {
                    auto& lines = methods[L[k].line.substr(4, n - 4)];
                    lines.assign(L.begin() + (long long)k, L.begin() + (long long)stop);
                    if (!decorator.empty()) lines[0].rel = decorator;
                    decorator.clear();
                }
                k = stop;
            }
            if (!plain) { i = j; continue; }
            define_class(cls, base, methods);
            L.erase(L.begin() + (long long)i, L.begin() + (long long)j);
        }
    }
    // Variables that functions change while the scene plays (`self.t += dt`, `nonlocal x`, `v[0] += dt`, `state["w"] = ...` in an
    // updater) become attributes of one tracker, `state`: state.t. Nothing else has to know about them.
    void hold_state(std::vector<SrcLine>& body) {
        std::vector<std::vector<SrcLine>*> functions;  // the script's own functions outside construct()
        for (auto& [name, v] : vars) if (v.is_function) functions.push_back(&v.lines);
        std::string all;
        for (auto& l : body) if (!l.comment) all += l.line + "\n";
        struct Def { std::vector<SrcLine>* in; size_t a, b; std::set<std::string> own, held; bool frames = false; };
        std::vector<Def> defs;
        auto find_defs = [&](std::vector<SrcLine>& L) {
            for (size_t i = 0; i < L.size(); ++i) {
                if (L[i].comment || !starts_with(L[i].line, "def ")) continue;
                size_t j = i + 1;
                while (j < L.size() && (L[j].comment || L[j].indent > L[i].indent)) ++j;
                Def d;
                d.in = &L; d.a = i; d.b = j;
                defs.push_back(d);
            }
        };
        find_defs(body);
        for (auto* f : functions) find_defs(*f);
        static const std::regex assigned("^(self\\.)?([A-Za-z_]\\w*)\\s*(\\[[^\\]]*\\])?\\s*(\\+|-|\\*\\*?|//?|%)?=(?!=)\\s*(.*)$"), tuple("^\\(?((self\\.)?[A-Za-z_]\\w*(\\s*,\\s*(self\\.)?[A-Za-z_]\\w*)+)\\)?\\s*=(?!=)");
        std::set<std::string> held, dicts, bad;  // "self.t", "x"
        std::string defs_text;
        for (auto& d : defs) for (size_t k = d.a + 1; k < d.b; ++k) if (!(*d.in)[k].comment) defs_text += (*d.in)[k].line + "\n";
        for (auto& d : defs) {
            auto& L = *d.in;
            size_t pos = 4;
            std::string name, args;
            if (!read_call(L[d.a].line, pos, name, args)) continue;
            for (auto& x : split_args(args)) d.own.insert(trim(x.substr(0, x.find_first_of("=:"))));
            // given by name to something (add_updater(step), always_redraw(self.line)), or called in a lambda
            if (const size_t of_class = name.find("__"); of_class != std::string::npos && of_class > 0) name = name.substr(of_class + 2);  // Box__step: m.step(dt)
            const std::regex by_name("([(,=]|\\breturn)\\s*(self\\.)?" + name + "\\s*[,)\\n]"), in_lambda("lambda[^\\n]*\\b" + name + "\\(");
            for (auto* text : {&all, &defs_text}) d.frames = d.frames || std::regex_search(*text, by_name) || std::regex_search(*text, in_lambda);
        }
        for (bool more = true; more;) {  // a helper one of them calls runs at the frames too
            more = false;
            for (auto& d : defs) if (d.frames) for (auto& e : defs) {
                if (e.frames) continue;
                size_t pos = 4;
                std::string name, args;
                read_call((*e.in)[e.a].line, pos, name, args);
                if (const size_t of_class = name.find("__"); of_class != std::string::npos && of_class > 0) name = name.substr(of_class + 2);
                const std::regex call("\\b" + name + "\\(");
                for (size_t k = d.a + 1; k < d.b && !e.frames; ++k) if (!(*d.in)[k].comment && std::regex_search((*d.in)[k].line, call)) e.frames = more = true;
            }
        }
        for (auto& d : defs) {
            auto& L = *d.in;
            std::set<std::string> outer;
            for (size_t k = d.a + 1; k < d.b; ++k)
                if (!L[k].comment && (starts_with(L[k].line, "nonlocal ") || starts_with(L[k].line, "global ")))
                    for (auto& n : split_args(L[k].line.substr(L[k].line.find(' ')))) outer.insert(trim(n));
            for (size_t k = d.a + 1; k < d.b; ++k) {
                std::smatch m;
                if (L[k].comment) continue;
                std::string line = L[k].line;
                if (starts_with(line, "if ")) { size_t colon = top_level_word(line, ":"); if (colon + 1 < line.size()) line = trim(line.substr(colon + 1)); }
                if (std::regex_search(line, m, tuple)) {
                    for (auto& n : split_args(m[1])) {
                        const std::string t = trim(n);
                        if (starts_with(t, "self.") || outer.count(t)) { if (d.frames) held.insert(t); } else d.own.insert(t);
                    }
                    continue;
                }
                if (!std::regex_match(line, m, assigned)) continue;
                const std::string name = m[1].str() + m[2].str();
                const bool self = m[1].matched && !d.own.count("self_"), item = m[3].matched;
                if (!d.frames) { if (!self && !item && !outer.count(name)) d.own.insert(name); continue; }
                if (self || outer.count(name) || (item && !d.own.count(name))) held.insert(name);
                else if (!item) d.own.insert(name);
            }
        }
        static const std::regex on_object("^[A-Za-z_]\\w*\\.([A-Za-z_]\\w*)\\s*(\\[[^\\]]*\\])?\\s*(\\+|-|\\*\\*?|//?|%)?=(?!=)");
        for (auto& d : defs) for (size_t k = d.a + 1; k < d.b && d.frames; ++k) {  // m.velocity = ...: kept on the mobject, not a value of the script's class
            std::smatch m;
            const std::string& l = (*d.in)[k].line;
            if (!(*d.in)[k].comment && std::regex_search(l, m, on_object) && !starts_with(l, "self.")) live_attrs_.insert(m[1].str());
        }
        std::set<std::string> copies;
        read_later(body, defs, held, copies);
        if (held.empty() && copies.empty()) return;
        // What they hold: numbers, arrays of numbers, or a dict of them
        for (auto* L : {&body}) for (auto& l : *L) {
            std::smatch m;
            if (l.comment || !std::regex_match(l.line, m, assigned) || m[3].matched || m[4].matched) continue;
            const std::string name = m[1].str() + m[2].str(), value = trim(m[5]);
            if (!held.count(name) || value.empty()) continue;
            size_t e = 0;
            while (e < value.size() && (is_ident_char(value[e]) || value[e] == '.')) ++e;
            if (value[0] == '{') dicts.insert(name);
            else if (value[0] == '"' || value[0] == '\'' || value == "None" || value == "[]" || (std::isupper((unsigned char)value[0]) && e < value.size() && value[e] == '(')) bad.insert(name);
        }
        for (auto& n : bad) held.erase(n);
        if (held.empty() && copies.empty()) return;
        std::string id = "state";
        while (obj(id) || std::regex_search(all + defs_text, std::regex("\\b" + id + "\\b"))) id += "_";
        auto rename = [&](const std::string& text, const std::set<std::string>& own) {
            std::function<std::string(const std::string&)> go = [&](const std::string& t) {
                std::string r;
                int depth = 0;
                for (size_t i = 0; i < t.size();) {
                    if (t[i] == '(' || t[i] == '[' || t[i] == '{') ++depth;
                    else if (t[i] == ')' || t[i] == ']' || t[i] == '}') --depth;
                    if (t[i] == '"' || t[i] == '\'') {
                        const size_t end = skip_string(t, i);
                        const bool f = i > 0 && (t[i - 1] == 'f' || t[i - 1] == 'F') && (i < 2 || !is_ident_char(t[i - 2]));
                        for (; i < end; ++i) {
                            const size_t close = f && t[i] == '{' && i + 1 < end && t[i + 1] != '{' ? t.find('}', i) : std::string::npos;
                            r += t[i];
                            if (close == std::string::npos || close >= end) continue;
                            r += go(t.substr(i + 1, close - i - 1)) + "}";
                            i = close;
                        }
                        continue;
                    }
                    size_t e = i;
                    while (e < t.size() && is_ident_char(t[e])) ++e;
                    if (e == i) { r += t[i++]; continue; }
                    std::string word = t.substr(i, e - i);
                    if (word == "self" && e < t.size() && t[e] == '.') {
                        size_t f = e + 1;
                        while (f < t.size() && is_ident_char(t[f])) ++f;
                        if (held.count(t.substr(i, f - i))) { word = t.substr(i, f - i); e = f; }
                    }
                    const size_t after = t.find_first_not_of(' ', e);
                    const bool keyword = after != std::string::npos && t[after] == '=' && (after + 1 >= t.size() || t[after + 1] != '=') && depth > 0 && word.find('.') == std::string::npos;
                    if (!held.count(word) || own.count(word) || (i > 0 && t[i - 1] == '.') || keyword) { r += t.substr(i, e - i); i = e; continue; }
                    std::string name = word.substr(word.find('.') + 1);
                    if (dicts.count(word) && e + 1 < t.size() && t[e] == '[' && (t[e + 1] == '"' || t[e + 1] == '\'')) {  // state["w"]
                        const size_t close = t.find(']', e);
                        if (close != std::string::npos && close > e + 3) { name += "_" + t.substr(e + 2, close - e - 3); e = close + 1; }
                    }
                    r += id + "." + name;
                    i = e;
                }
                return r;
            };
            return go(text);
        };
        // names of `copies` in what runs at the frames are the attributes: everything of a function, the lambdas of a line
        std::function<std::string(const std::string&, const std::set<std::string>&, bool)> mirrored = [&](const std::string& text, const std::set<std::string>& own, bool lambdas_only) {
            if (lambdas_only) {
                if (!frame_lambda(text, all)) return text;
                std::string out;
                size_t from = 0;
                for (size_t at = text.find("lambda"); at != std::string::npos; at = text.find("lambda", from)) {
                    const size_t colon = lambda_colon(text, at);
                    if (colon == std::string::npos) break;
                    size_t end = colon + 1;
                    for (int depth = 0; end < text.size(); ++end) {
                        const char c = text[end];
                        if (c == '"' || c == '\'') { end = skip_string(text, end) - 1; continue; }
                        if (c == '(' || c == '[' || c == '{') ++depth;
                        else if ((c == ')' || c == ']' || c == '}') && --depth < 0) break;
                        else if (c == ',' && depth == 0) break;
                    }
                    std::set<std::string> mine = own;
                    for (auto& a : split_args(text.substr(at + 6, colon - at - 6))) mine.insert(trim(a.substr(0, a.find('='))));
                    out += text.substr(from, colon + 1 - from) + mirrored(text.substr(colon + 1, end - colon - 1), mine, false);
                    from = end;
                }
                return out + text.substr(from);
            }
            const auto held_before = held;
            held = copies;
            std::string out = rename(text, own);
            held = held_before;
            return out;
        };
        auto rewrite = [&](std::vector<SrcLine>& L, bool construct) {
            std::vector<SrcLine> out;
            std::vector<Def> mine;
            for (auto& d : defs) if (d.in == &L) mine.push_back(d);
            for (size_t i = 0; i < L.size(); ++i) {
                SrcLine l = L[i];
                if (l.comment) { out.push_back(l); continue; }
                std::set<std::string> own;
                for (auto& d : mine) if (i > d.a && i < d.b) own.insert(d.own.begin(), d.own.end());
                const bool inside = std::any_of(mine.begin(), mine.end(), [&](const Def& d) { return i > d.a && i < d.b; });
                bool frames = false;
                for (auto& d : mine) if (i > d.a && i < d.b) frames = frames || d.frames;
                if (!copies.empty() && (frames || !construct)) l.line = mirrored(l.line, own, false);
                else if (!copies.empty() && !inside) l.line = mirrored(l.line, own, true);
                if (starts_with(l.line, "nonlocal ") || starts_with(l.line, "global ")) l.line = "pass";
                std::smatch m;
                if (construct && std::regex_match(l.line, m, assigned) && !m[3].matched && !m[4].matched && dicts.count(m[1].str() + m[2].str()) && l.line.back() == '}') {
                    const std::string dict = trim(m[5]);  // d = {"w": 1, "t": 0}: an attribute each
                    for (auto& item : split_args(dict.substr(1, dict.size() - 2))) {
                        const size_t colon = top_level_word(item, ":");
                        if (colon == std::string::npos) continue;
                        SrcLine one = l;
                        std::string key = trim(item.substr(0, colon));
                        if (key.size() > 2) key = key.substr(1, key.size() - 2);
                        one.line = one.rel = id + "." + m[2].str() + "_" + key + " = " + rename(trim(item.substr(colon + 1)), own);
                        out.push_back(one);
                    }
                    continue;
                }
                if (std::regex_search(l.line, m, tuple) && !std::any_of(mine.begin(), mine.end(), [&](const Def& d) { return i > d.a && i < d.b; })) {
                    auto names = split_args(m[1]), values = split_args(l.line.substr((size_t)m.length(0)));
                    bool any = false;
                    for (auto& n : names) any = any || held.count(trim(n));
                    if (any && names.size() == values.size()) {  // x, v = 0, 1
                        for (size_t k = 0; k < names.size(); ++k) {
                            SrcLine one = l;
                            one.line = one.rel = rename(trim(names[k]) + " = " + trim(values[k]), own);
                            out.push_back(one);
                        }
                        continue;
                    }
                }
                const std::string now = l.line == "pass" ? l.line : rename(l.line, own);
                if (now != L[i].line) l.line = l.rel = now;
                out.push_back(l);
                if (copies.empty() || !construct || inside) continue;
                std::vector<std::string> set;  // x = 3: state.x = x
                size_t next = i + 1;
                while (next < L.size() && L[next].comment) ++next;
                if (starts_with(L[i].line, "for ") && next < L.size() && L[next].indent > L[i].indent)
                    for (auto& n : loop_names(L[i].line)) set.push_back(n);
                else if (std::regex_match(L[i].line, m, assigned) && !m[3].matched) set.push_back(m[1].str() + m[2].str());
                for (auto& n : set) {
                    if (!copies.count(n)) continue;
                    SrcLine one = l;
                    if (starts_with(L[i].line, "for ")) one.indent = L[next].indent;
                    one.line = one.rel = id + "." + n.substr(n.find('.') + 1) + " = " + n;
                    out.push_back(one);
                }
            }
            L = out;
        };
        std::vector<std::vector<SrcLine>> methods;
        rewrite(body, true);
        for (auto* f : functions) rewrite(*f, false);
        for (auto& [name, v] : vars) if (v.is_lambda) v.text = rename(v.text, std::set<std::string>(v.params.begin(), v.params.end()));
        SrcLine make;
        make.line = make.rel = id + " = ValueTracker(0)";
        make.indent = body.empty() ? body_indent : body[0].indent;
        make.no = body.empty() ? 0 : body[0].no;
        body.insert(body.begin(), make);
    }
    // The lines [a, b) of one block.
    void run(const std::vector<SrcLine>& L, size_t a, size_t b) {
        for (size_t i = a; i < b && !returning_;) {
            if (L[i].comment) {  // a comment line: the label of the next step
                if (!starts_with(L[i].line, "unknown type")) pending_label = L[i].line;
                ++i;
                continue;
            }
            auto block_end = [&](size_t from) {
                size_t j = from + 1;
                while (j < b && (L[j].indent > L[from].indent || (L[j].comment && j + 1 < b && L[j + 1].indent > L[from].indent))) ++j;
                return j;
            };
            size_t j = block_end(i);
            t_diag.line = L[i].no;
            progress_at(L[i].no);
            const std::string& line = L[i].line;
            if (j == i + 1) { run_statement(L[i]); i = j; continue; }
            bool done = false;
            if (starts_with(line, "for ") && line.back() == ':') done = loop(L, i, j);
            else if (starts_with(line, "if ") && line.back() == ':') {
                std::vector<std::pair<size_t, size_t>> branches = {{i, j}};
                while (j < b && !L[j].comment && L[j].indent == L[i].indent && (starts_with(L[j].line, "elif ") || L[j].line == "else:")) {
                    size_t k = block_end(j);
                    branches.push_back({j, k});
                    j = k;
                }
                done = condition(L, branches);
            } else if (starts_with(line, "while ") && line.back() == ':') done = while_loop(L, i, j);
            else if (starts_with(line, "def ") && line.back() == ':') done = simple_def(L, i, j) || full_def(L, i, j);
            if (!done) keep_block(L, i, j, "a block the editor cannot unroll");
            i = j;
        }
    }

    // a = d.animate.shift(UP); d.shift(RIGHT); self.play(a): Manim makes the target (and shifts it) where .animate stands, here the
    // step does it when it plays. When the mobject changed in between, a note sends the script to the runner, which writes the
    // target down where it belongs (early_targets in py_run.cpp).
    struct EarlyTarget { std::string owner, text; size_t line; };
    std::vector<EarlyTarget> early_;
    std::vector<std::string> done_lines_;
    void remember_targets(const std::string& text) {
        for (size_t an = text.find(".animate"); an != std::string::npos; an = text.find(".animate", an + 8)) {
            size_t from = an, to = an + 8;
            while (from > 0 && (is_ident_char(text[from - 1]) || text[from - 1] == '.' || text[from - 1] == '[' || text[from - 1] == ']')) --from;
            while (from < an && text[from] == '[') ++from;  // [a.animate..., b.animate...]
            while (to < text.size() && (text[to] == '(' || text[to] == '.' || is_ident_char(text[to]))) {
                size_t close = text[to] == '(' ? match_bracket(text, to) : to;
                if (close == std::string::npos) break;
                to = close + 1;
            }
            if (from < an) early_.push_back({text.substr(from, text.find_first_of(".[", from) - from), text.substr(from, to - from), done_lines_.size()});
        }
    }
    void check_early_targets(const std::string& args) {
        for (size_t k = 0; k < early_.size();) {
            const EarlyTarget e = early_[k];
            if (args.find(e.text) == std::string::npos) { ++k; continue; }
            early_.erase(early_.begin() + k);
            std::set<std::string> same = {e.owner};  // the mobject, its members and the groups it is in
            for (bool up : {false, true}) {
                std::vector<std::string> todo(same.begin(), same.end());
                for (size_t i = 0; i < todo.size() && i < 4096; ++i)
                    for (auto& x : p.objects) {
                        if (x.type != "VGroup" && x.type != "Group" && x.type != "VDict") continue;
                        if (!up && x.id == todo[i]) each_ref(x, [&](const std::string& w) { if (same.insert(w).second) todo.push_back(w); });
                        if (up) each_ref(x, [&](const std::string& w) { if (w == todo[i] && same.insert(x.id).second) todo.push_back(x.id); });
                    }
            }
            for (size_t i = e.line; i < done_lines_.size(); ++i) {
                const std::string& l = done_lines_[i];
                if (starts_with(l, "self.") && !starts_with(l, "self.play(")) continue;
                bool named = false;
                for (size_t a = 0; a < l.size() && !named; ++a) {
                    if (!is_ident_char(l[a])) continue;
                    size_t b = a;
                    while (b < l.size() && is_ident_char(l[b])) ++b;
                    named = same.count(l.substr(a, b - a)) > 0;
                    a = b;
                }
                if (named) { note("the target of " + e.text + " is made when it plays, not where it was written: " + e.owner + " changed in between"); return; }
            }
        }
    }

    // The objects made inside the text of a nested animation: LaggedStart(Create(Square()), ...) -> LaggedStart(Create(square), ...)
    static std::vector<std::string> flat_animations(const std::string& text) {
        std::string t = trim(text);
        if (t.size() < 2 || !((t[0] == '[' && t.back() == ']') || (t[0] == '(' && t.back() == ')')) || match_bracket(t, 0) != t.size() - 1) return {t};
        std::vector<std::string> out;
        for (auto& part : split_args(t.substr(1, t.size() - 2))) for (auto& x : flat_animations(part)) out.push_back(x);
        return out;
    }
    bool hoist_anims_ = true;
    std::string hoist_anim_objects(const std::string& text) {
        if (!hoist_anims_ || text.find("lambda") != std::string::npos) return text;
        std::string out;
        for (size_t i = 0; i < text.size();) {
            char ch = text[i];
            if (ch == '"' || ch == '\'') { size_t e = skip_string(text, i); out += text.substr(i, e - i); i = e; continue; }
            if (!is_ident_char(ch)) { out += ch; ++i; continue; }
            size_t e = i;
            while (e < text.size() && is_ident_char(text[e])) ++e;
            std::string name = text.substr(i, e - i);
            bool starts = i == 0 || text[i - 1] != '.';
            auto* def = starts && std::isupper((unsigned char)ch) && e < text.size() && text[e] == '(' && !Registry::get().animation(name) ? Registry::get().mobject(name) : nullptr;
            size_t close = def && def->mobject_method.empty() ? match_bracket(text, e) : std::string::npos;
            if (close == std::string::npos) { out += name; i = e; continue; }
            while (close + 1 < text.size() && text[close + 1] == '.') {  // Square().shift(UP), but not Square().animate
                size_t m = close + 2;
                while (m < text.size() && is_ident_char(text[m])) ++m;
                size_t end = m < text.size() && text[m] == '(' ? match_bracket(text, m) : std::string::npos;
                if (end == std::string::npos || text.compare(close + 2, m - close - 2, "animate") == 0) break;
                close = end;
            }
            std::string id, expr = text.substr(i, close + 1 - i);
            out += inline_object(expr, id) ? id : expr;
            i = close + 1;
        }
        return out;
    }

    // Create(a).set_run_time(2).set_rate_func(linear).set_name("x") -> Create(a), {"run_time=2", "rate_func=linear"}
    static std::string without_setters(const std::string& expr, std::vector<std::string>& set) {
        size_t pos = 0;
        std::string type, args;
        if (!read_call(expr, pos, type, args)) return expr;
        const std::string plain = expr.substr(0, pos);
        std::vector<std::string> found;
        while (pos < expr.size()) {
            std::string method, value;
            if (expr[pos++] != '.' || !read_call(expr, pos, method, value)) return expr;
            if (method == "set_name") continue;
            if (method != "set_run_time" && method != "set_rate_func") return expr;
            std::string k, v;
            found.push_back(method.substr(4) + "=" + (split_keyword(value, k, v) ? v : value));
        }
        set = found;
        return plain;
    }

    // FadeIn.set_default(run_time=0.4): the keywords an animation (and those inside a group) does not give itself, written into its
    // call. The defaults of a base class reach the classes that leave the parameter as the base has it.
    std::string with_defaults(const std::string& text) {
        bool any = false;
        for (auto& [cls, kw] : t_class_defaults) any |= !kw.empty() && Registry::get().animation(cls);
        if (!any) return text;
        std::string t = trim(text);
        if (t.size() > 1 && (t[0] == '[' || t[0] == '(') && match_bracket(t, 0) == t.size() - 1) {
            std::string out;
            for (auto& part : split_args(t.substr(1, t.size() - 2))) out += (out.empty() ? "" : ", ") + with_defaults(part);
            return "[" + out + "]";
        }
        std::string type, args;
        size_t pos = 0, an = t.find(".animate");
        const bool builder = an != std::string::npos && (is_valid_identifier(t.substr(0, an)) || is_object_ref(t.substr(0, an)));
        if (builder) {
            type = "MoveToTarget";
            pos = an + 8;
            if (pos < t.size() && t[pos] == '(') {
                size_t close = match_bracket(t, pos);
                if (close == std::string::npos) return text;
                args = t.substr(pos + 1, close - pos - 1);
                pos = close + 1;
            }
        } else if (!read_call(t, pos, type, args)) return text;
        auto* def = Registry::get().animation(type);
        if (!def || !def->animate_method.empty() || !def->mobject_method.empty()) return text;
        std::set<std::string> given;
        std::vector<std::string> names;
        for (auto& d : def->params) if (d.positional && !d.variadic) names.push_back(d.name);
        std::string out, mapped;
        size_t at = 0;
        for (auto& a : split_args(args)) {
            std::string k, v;
            if (split_keyword(a, k, v)) given.insert(k);
            else {
                if (type == "LaggedStartMap" && at == 0) mapped = trim(a);
                if (at < names.size()) given.insert(names[at]);
                ++at;
            }
            out += (out.empty() ? "" : ", ") + (split_keyword(a, k, v) ? a : with_defaults(a));
        }
        auto add = [&](const std::string& cls, bool base) {
            auto cd = t_class_defaults.find(cls);
            if (cd == t_class_defaults.end()) return;
            auto *own = manim_api().find(type), *of = manim_api().find(cls);
            for (auto& [k, v] : cd->second) {
                if (given.count(k)) continue;
                if (base && (type == "Write" || type == "Unwrite") && (k == "run_time" || k == "lag_ratio")) continue;  // (worked out from the length and handed on)
                if (base && own && of && own->param(k) && (!of->param(k) || own->param(k)->default_repr != of->param(k)->default_repr)) continue;
                given.insert(k);
                out += (out.empty() ? "" : ", ") + k + "=" + v;
            }
        };
        std::vector<std::string> chain = {type};
        for (size_t i = 0; i < chain.size() && i < 20; ++i) {
            add(chain[i], i > 0);
            if (auto* c = manim_api().find(chain[i])) for (auto& b : c->bases) chain.push_back(b);
        }
        if (!mapped.empty()) { given.insert({"run_time", "lag_ratio"}); add(mapped, false); }
        return (builder ? t.substr(0, an + 8) + (out.empty() ? "" : "(" + out + ")") : type + "(" + out + ")") + t.substr(pos);
    }
    // setattr(animation, key, value), what .animate(...) and play(..., key=value) do after the animation was made (transform.py:
    // 165-198): path_arc makes the path again with the axis as it is then, path_func replaces it, path_arc_axis and
    // path_arc_centers alone change nothing. False when the key is none of them.
    static bool set_path_attribute(json& params, const std::string& k, const json& j, json& axis) {
        if (k == "path_arc_axis") { axis = j; return true; }
        if (k == "path_arc_centers") return true;
        if (k != "path_arc" && k != "path_func") return false;
        if (k == "path_func") { if (!j.is_string() || (j != "" && j != "None")) params[k] = j; return true; }
        params[k] = j;
        params["path_arc_axis"] = axis;
        params["path_func"] = params["path_arc_centers"] = "";
        return true;
    }
    bool animation(const std::string& expr, AnimEntry& a, std::string& why) {
        auto& reg = Registry::get();
        std::vector<std::string> set;
        const std::string plain = without_setters(expr, set);
        if (plain != expr) {
            if (!animation(plain, a, why)) return false;
            auto* d = reg.animation(a.type);
            for (auto& kw : set) {
                std::string k, v;
                json j;
                split_keyword(kw, k, v);
                if (d && d->param(k) && to_param_json(*d->param(k), v, j)) a.params[k] = j;
                else add_extra(a.params, kw);
            }
            return true;
        }
        size_t an = expr.find(".animate");
        if (an != std::string::npos && (is_valid_identifier(expr.substr(0, an)) || is_object_ref(expr.substr(0, an)))) {
            // obj.animate[(opts)].method(args)
            std::string target = expr.substr(0, an);
            size_t pos = an + 8;
            std::string opts;
            if (pos < expr.size() && expr[pos] == '(') {
                size_t close = match_bracket(expr, pos);
                if (close == std::string::npos) return false;
                opts = expr.substr(pos + 1, close - pos - 1);
                pos = close + 1;
            }
            if (pos >= expr.size() || expr[pos] != '.') { why = "cannot read " + expr; return false; }
            ++pos;
            std::string method, args;
            std::string text = expr.substr(pos);
            if (!read_call(expr, pos, method, args)) return false;
            bool chain = pos != expr.size();  // obj.animate.scale(2).shift(UP): the "animate" animation holds the calls as text
            if (!chain)  // a method with a parameter called mobject (become, match_x, replace, surround...): that name is the animated object's
                if (auto* own = reg.animation("animate." + method)) {
                    int named = 0;
                    for (auto& d : own->params) named += d.name == "mobject";
                    chain = named > 1;
                }
            auto* def = reg.animation(chain ? "animate" : "animate." + method);
            if (chain) {
                std::vector<MethodCall> calls;
                if (hoist_anims_) text = hoist_call_objects(text);  // a.animate.become(b.copy().scale(0.5))
                if (!def || !method_chain_from_python(text, calls, &why)) return false;
            }
            if (!def) {
                why = ".animate." + method + " is not available in the editor";
                std::vector<std::string> names;
                for (auto& x : reg.animations()) if (!x.animate_method.empty()) names.push_back(x.animate_method);
                std::string hint = did_you_mean(method, names);
                if (!hint.empty()) issue("no method '" + method + "' after .animate." + hint);
                return false;
            }
            check_object(target);
            a.type = def->name;
            a.params = reg.default_params(def->params);
            a.params["mobject"] = target;
            if (chain) a.params["methods"] = text;
            else if (!read_call_args(def->params, args, {"mobject", "run_time", "rate_func", "lag_ratio", "extra_kwargs", "path_arc", "path_arc_axis", "path_func", "path_arc_centers"}, a.params, why,
                                     method, CallKind::Method))
                return false;
            check_refs(def->params, a.params);
            json axis = json::array({0.0, 0.0, 1.0});
            for (auto& o : split_args(opts)) {
                std::string k, v;
                json j;
                const ParamDef* d = split_keyword(o, k, v) ? def->param(k) : nullptr;
                // _AnimationBuilder.build: setattr(anim, key, value) for every keyword (remover, reverse_rate_function, ...)
                // (Graph.add_vertices and the like give them to the animation of each part as well)
                if ((k == "rate_func" || k == "lag_ratio") && (def->name.rfind("animate.add_", 0) == 0 || def->name.rfind("animate.remove_", 0) == 0)) add_extra(a.params, o);
                if (d && (k == "run_time" || k == "rate_func" || k == "lag_ratio" || k == "path_arc" || k == "path_arc_axis" || k == "path_func" ||
                          k == "path_arc_centers" || k == "remover" || k == "introducer" || k == "reverse_rate_function" ||
                          k == "suspend_mobject_updating") && to_param_json(*d, v, j)) { if (!set_path_attribute(a.params, k, j, axis)) a.params[k] = j; }
                else add_extra(a.params, o);
            }
            return true;
        }
        size_t pos = 0;
        std::string type, args;
        if (!read_call(expr, pos, type, args)) { why = "cannot read " + expr; return false; }
        if (pos != expr.size()) { why = "cannot read " + expr; return false; }
        size_t dot = type.rfind('.');
        if (dot != std::string::npos && is_valid_identifier(type.substr(0, dot))) {  // banner.expand(...)
            auto* md = reg.animation(type.substr(dot + 1));
            if (md && !md->mobject_method.empty()) {
                check_object(type.substr(0, dot));
                a.type = md->name;
                a.params = reg.default_params(md->params);
                a.params["mobject"] = type.substr(0, dot);
                if (md->name == "auto_zoom") {  // auto_zoom(VGroup(a, b)), auto_zoom([a, Dot()]): the objects written in the call are made first
                    std::string made;
                    for (auto& item : split_args(args)) {
                        std::string t = trim(item), k, v, id;
                        if (split_keyword(t, k, v)) { if (k == "mobjects") t = trim(v); else k += "="; } else k.clear();
                        if (k.empty() || k == "mobjects") {
                            if (k == "mobjects") k += "=";
                            if (is_list(t)) t = t[0] + hoist(t.substr(1, t.size() - 2)) + t.back();
                            else if (!t.empty() && std::isupper((unsigned char)t[0]) && t.find('(') != std::string::npos && inline_object(t, id)) t = id;
                            made += (made.empty() ? "" : ", ") + k + t;
                        } else made += (made.empty() ? "" : ", ") + t;
                    }
                    return read_call_args(md->params, made, {"mobject"}, a.params, why, md->mobject_method, CallKind::Method);
                }
                return read_call_args(md->params, args, {"mobject"}, a.params, why, md->mobject_method, CallKind::Method);
            }
        }
        auto* def = reg.animation(type);
        if (!def || !def->animate_method.empty() || !def->mobject_method.empty()) {
            why = type + " is not a Manim animation class";
            if (looks_like_class(type)) {
                std::vector<std::string> names;
                for (auto& x : reg.animations()) if (x.animate_method.empty()) names.push_back(x.name);
                std::string hint = did_you_mean(type, names);
                if (!hint.empty()) issue("no Manim animation named '" + type + "'." + hint);
            }
            return false;
        }
        a.type = type;
        a.params = reg.default_params(def->params);
        if (type == "ApplyMethod" || type == "ChangeSpeed") args = hoist_anim_objects(args);  // (the objects written in the call are made first)
        if (!read_call_args(def->params, args, {}, a.params, why, type, CallKind::Animation)) return false;
        if (type == "LaggedStartMap" && a.params["arg_creator"].is_string()) {  // (the runner writes the animations out)
            std::string creator = a.params["arg_creator"].get<std::string>();
            for (size_t i = 0; i + 1 < creator.size(); ++i)
                if (std::isupper((unsigned char)creator[i]) && (i == 0 || (!is_ident_char(creator[i - 1]) && creator[i - 1] != '.'))) {
                    size_t e = i;
                    while (e < creator.size() && is_ident_char(creator[e])) ++e;
                    if (e < creator.size() && creator[e] == '(') { why = "arg_creator makes objects"; return false; }
                }
        }
        if (def->param("animations") && a.params["animations"].is_array()) {
            json flat = json::array();  // (flatten_iterable_parameters: AnimationGroup([a, b]) is AnimationGroup(a, b))
            for (auto& x : a.params["animations"]) {
                if (!x.is_string()) { flat.push_back(x); continue; }
                for (auto& part : flat_animations(x.get<std::string>())) flat.push_back(hoist_anim_objects(part));
            }
            a.params["animations"] = flat;
        }
        if (type == "Unwrite") a.params["rate_func"] = nullptr;  // Unwrite.__init__ takes rate_func and does not pass it on (creation.py:520-527)
        if (type == "ApplyMatrix" && a.params["matrix"].is_string()) {  // rot @ m, np.linalg.inv(m): worked out by the runner
            std::string m = a.params["matrix"].get<std::string>();
            for (auto word : {"@", ".T", "np.linalg.", "np.dot(", "np.eye(", "np.identity("})
                if (m.find(word) != std::string::npos) { why = "the matrix is computed"; return false; }
        }
        if (type == "ApplyFunction" && a.params["function"].is_string()) {  // lambda m: Circle(): not a chain of calls on m, so the runner calls it
            std::string f = trim(a.params["function"].get<std::string>());
            size_t colon = f.find(':');
            if (starts_with(f, "lambda ") && colon != std::string::npos) {
                std::string body = trim(f.substr(colon + 1)), name = trim(f.substr(7, colon - 7));
                while (whole_bracket(body, '(')) body = trim(body.substr(1, body.size() - 2));
                if (is_valid_identifier(name) && body != name && !starts_with(body, name + ".") && split_args(body).size() == 1) {
                    why = "the function makes another object";
                    return false;
                }
            }
        }
        check_refs(def->params, a.params);
        return true;
    }

    // play([a, b]), LaggedStart([a, b], lag_ratio=0.3), AnimationGroup(*[a, b]): Manim flattens the lists (flatten_iterable_parameters)
    static std::vector<std::string> without_lists(const std::string& arg) {
        std::string e = trim(arg);
        if (starts_with(e, "*[") || starts_with(e, "*(")) e = trim(e.substr(1));
        std::vector<std::string> out;
        if (e.size() > 1 && (e[0] == '[' || e[0] == '(') && match_bracket(e, 0) == e.size() - 1) {
            for (auto& x : split_args(e.substr(1, e.size() - 2))) for (auto& y : without_lists(x)) out.push_back(y);
            return out;
        }
        size_t pos = 0;
        std::string name, inner, k, v;
        if (e.find('[') == std::string::npos || !read_call(e, pos, name, inner) || pos != e.size() || (name != "LaggedStart" && name != "AnimationGroup" && name != "Succession"))
            return {arg};
        std::string all;
        for (auto& x : split_args(inner)) {
            if (split_keyword(x, k, v)) { all += (all.empty() ? "" : ", ") + trim(x); continue; }
            for (auto& y : without_lists(x)) all += (all.empty() ? "" : ", ") + trim(y);
        }
        return {name + "(" + all + ")"};
    }
    bool play_statement(const std::string& args, std::string& why) {
        Step st;
        st.kind = StepKind::Play;
        st.skip = skip_section_;
        std::vector<std::string> exprs;
        std::vector<std::string> shared;  // keyword arguments of play() other than run_time
        bool in_group = false;
        std::string outer_lag;  // play(..., lag_ratio=r): Manim sets it on every animation (setattr), no LaggedStart
        auto keywords = [&](const std::string& arg) {
            std::string k, v;
            if (!split_keyword(arg, k, v)) return false;
            Value val = eval(v);
            if (k == "run_time" && val.kind == Value::Num) st.run_time = val.n;
            else if (k == "lag_ratio" && val.kind == Value::Num && in_group) st.lag_ratio = val.n;
            else if (in_group && k == "rate_func") {  // the group's own rate function; its children keep theirs
                ParamDef rate;
                rate.kind = PK::RateFunc;
                rate.name = "rate_func";
                json n;
                if (!to_param_json(rate, v, n) || !n.is_string()) return false;
                st.group_rate_func = n.get<std::string>();
                st.group = true;
            }
            else if (in_group) issue("the keyword '" + k + "' of LaggedStart / AnimationGroup belongs to the group itself (not to its animations); it is ignored");
            else if (k == "lag_ratio" && val.kind == Value::Num) outer_lag = arg;
            else if (k == "subcaption" || k == "subcaption_duration" || k == "subcaption_offset") {}  // play() parameters, not animation ones
            else shared.push_back(arg);
            return true;
        };
        auto top = split_args(args);
        std::vector<std::string> positional;
        for (auto& arg : top) if (!keywords(arg)) for (auto& e : without_lists(arg)) positional.push_back(with_defaults(e));
        if (positional.size() == 1) {  // play(Wait(2)) alone is the wait itself (Scene.wait plays one): frozen frames when nothing moves
            size_t pos = 0;
            std::string name, inner;
            if (read_call(positional[0], pos, name, inner) && pos == positional[0].size() && name == "Wait") {
                static const char* slots[] = {"run_time", "stop_condition", "frozen_frame", "rate_func"};
                std::string call;
                size_t at = 0;
                for (auto& part : split_args(inner)) {
                    std::string k, v;
                    if (!split_keyword(part, k, v)) { k = at < 4 ? slots[at++] : ""; v = part; }
                    if (k == "run_time" && st.run_time > 0) continue;
                    if (k == "run_time") k = "duration";
                    if (k == "duration" || k == "stop_condition" || k == "frozen_frame") call += (call.empty() ? "" : ", ") + k + "=" + v;
                }
                if (st.run_time > 0) call += (call.empty() ? "" : ", ") + std::string("duration=") + exact_text(st.run_time);
                statement("self.play(" + args + ")", "self.wait(" + call + ")");
                return true;
            }
        }
        const double played = st.run_time;
        if (positional.size() == 1) {
            // LaggedStart(a, b, lag_ratio=r) / AnimationGroup(a, b): a staggered step
            size_t pos = 0;
            std::string name, inner;
            std::vector<std::string> set;
            const std::string only = without_setters(positional[0], set);
            auto plain = [&] {  // its other keywords (remover, suspend_mobject_updating...) are the group's: it stays an animation of the step
                for (auto& arg : split_args(inner)) {
                    std::string k, v;
                    if (split_keyword(arg, k, v) && k != "run_time" && k != "lag_ratio" && k != "rate_func") return false;
                }
                return true;
            };
            if (read_call(only, pos, name, inner) && pos == only.size() &&
                (name == "LaggedStart" || name == "AnimationGroup") && plain()) {
                st.lag_ratio = name == "LaggedStart" ? 0.05 : 0.0;  // Manim's defaults
                st.group = true;  // (also with one animation: the group has its own rate function and resumes the updaters once more)
                positional.clear();
                in_group = true;
                for (auto& arg : split_args(inner)) if (!keywords(arg)) for (auto& x : flat_animations(arg)) positional.push_back(x);
                for (auto& kw : set) keywords(kw);
                in_group = false;
                if (positional.empty()) { why = "a group without animations"; return false; }
                // Scene.compile_animations: setattr(animation, key, value), and the animation is the group. lag_ratio set afterwards
                // changes nothing (the timings were built in AnimationGroup.__init__); rate_func is the group's own, the children keep theirs
                outer_lag.clear();
                for (auto it = shared.begin(); it != shared.end();) {
                    std::string k, v;
                    split_keyword(*it, k, v);
                    if (k != "rate_func") { ++it; continue; }
                    in_group = true;
                    bool taken = keywords(*it);
                    in_group = false;
                    if (!taken) { why = "rate_func of the group is not a rate function of Manim"; return false; }
                    it = shared.erase(it);
                }
            }
        }
        {   // self.camera.zoom_tracker.animate.set_value(2): what move_camera plays (the trackers of the ThreeDCamera)
            static const char* fields[] = {"phi", "theta", "gamma", "zoom", "focal_distance"};
            json cam = json::object();
            for (size_t i = 0; i < positional.size();) {
                std::string e = positional[i];
                e.erase(std::remove(e.begin(), e.end(), ' '), e.end());
                bool taken = false;
                for (auto f : fields) {
                    std::string head = std::string("self.camera.") + f + "_tracker.animate.set_value(";
                    if (e.compare(0, head.size(), head) != 0 || e.back() != ')' || match_bracket(e, head.size() - 1) != e.size() - 1) continue;
                    Value v = eval(e.substr(head.size(), e.size() - 1 - head.size()));
                    if (v.kind != Value::Num) continue;
                    cam[f] = v.n;
                    taken = true;
                }
                if (taken) positional.erase(positional.begin() + i); else ++i;
            }
            if (!cam.empty()) {
                if (in_group) { why = "camera trackers inside an animation group"; return false; }
                st.method = "move_camera";
                st.params = cam;
                for (auto it = shared.begin(); it != shared.end();) {
                    std::string k, v;
                    split_keyword(*it, k, v);
                    Value val = eval(v);
                    if (k == "rate_func") {
                        std::string n = val.s;
                        for (auto prefix : {"rate_functions.", "rf.", "manim.rate_functions."})
                            if (starts_with(n, prefix)) n = n.substr(std::string(prefix).size());
                        if (val.kind != Value::Ident || !has_rate_func(n)) { why = "rate_func is not a rate function of Manim"; return false; }
                        st.rate_func = n;
                    }
                    ++it;  // (the other keywords stay in `shared` for the added animations)
                }
                if (positional.empty()) {
                    st.kind = StepKind::Camera;
                    st.label = pending_label;
                    pending_label.clear();
                    p.steps.push_back(st);
                    take_defines();
                    if (!p.three_d) { p.three_d = true; note("the scene moves the camera: treated as a ThreeDScene"); }
                    return true;
                }
                if (!p.three_d) { p.three_d = true; note("the scene moves the camera: treated as a ThreeDScene"); }
            }
        }
        if (positional.empty()) { why = "no animations"; return false; }
        if (played > 0) st.run_time = played;  // play(LaggedStart(..., run_time=2), run_time=0.7): play's own is set last
        if (!outer_lag.empty()) shared.push_back(outer_lag);
        for (auto& e : positional)  // play(Flash(d), rate_func=linear): set on the group, not on its flashes as Flash(d, rate_func=linear) does
            if (starts_with(e, "Flash(") || starts_with(e, "ShowPassingFlashWithThinningStrokeWidth("))
                for (auto& kw : shared)
                    if (std::string k, v; split_keyword(kw, k, v) && (k == "rate_func" || k == "lag_ratio")) { e = "AnimationGroup(" + e + ")"; break; }
        for (auto& e : positional) {
            AnimEntry a;
            // TransformMatching...(**kwargs) hands its keywords to its animations; play() sets them on the group they are in
            // (setattr), where only the rate function has an effect
            if (starts_with(e, "TransformMatchingShapes(") || starts_with(e, "TransformMatchingTex(")) {
                std::string rate, k, v;
                for (auto& kw : shared) if (split_keyword(kw, k, v) && k == "rate_func") rate = kw;
                if (!animation(rate.empty() ? e : "AnimationGroup(" + e + ", " + rate + ")", a, why)) return false;
                st.anims.push_back(a);
                continue;
            }
            if (!animation(e, a, why)) return false;
            if (a.type == "LaggedStartMap") {  // play(LaggedStartMap(...), rate_func=f): f is the group's, not that of its animations
                std::string rate;
                for (auto& kw : shared) { std::string k, v; split_keyword(kw, k, v); if (k == "rate_func") rate = v; }
                AnimEntry outer;
                if (!rate.empty()) {
                    if (!animation("AnimationGroup(" + e + ")", outer, why)) return false;
                    a = outer;
                }
            }
            json axis = a.params.value("path_arc_axis", json());
            if (axis.is_null()) axis = json::array({0.0, 0.0, 1.0});
            for (auto& kw : shared) {  // play(..., rate_func=linear) applies to every animation
                std::string k, v;
                split_keyword(kw, k, v);
                auto* def = Registry::get().animation(a.type);
                if (k == "lag_ratio" && def && (def->param("animations") || a.type == "LaggedStartMap")) continue;  // (the timings of a group are made in its __init__)
                const ParamDef* d = def ? def->param(k) : nullptr;
                json j;
                if (d && to_param_json(*d, v, j)) {
                    // what __init__ has used up already (fading.py:42-60, transform.py): the attribute set afterwards is not read
                    static const std::set<std::string> used{"FadeIn.shift", "FadeIn.scale", "FadeIn.target_position", "FadeOut.shift", "FadeOut.scale", "FadeOut.target_position",
                                                            "GrowFromEdge.edge", "AddTextLetterByLetter.time_per_char", "RemoveTextLetterByLetter.time_per_char", "TypeWithCursor.time_per_char",
                                                            "UntypeWithCursor.time_per_char", "AddTextWordByWord.time_per_char", "FadeToColor.color", "ScaleInPlace.scale_factor", "ApplyMatrix.about_point", "SpinInFromNothing.angle"};
                    if (!used.count(a.type + "." + k) && !set_path_attribute(a.params, k, j, axis)) a.params[k] = j;
                }
                else add_extra(a.params, kw);
            }
            st.anims.push_back(a);
        }
        st.label = pending_label;
        pending_label.clear();
        p.steps.push_back(st);
        take_defines();
        return true;
    }

    // One statement inside construct().
    // always_shift / always_rotate / always / f_always / turn_animation_into_updater / cycle_animation / ChangeSpeed.add_updater
    // (animation/updaters/mobject_update_utils.py, speedmodifier.py) are calls that add an updater: written as the add_updater
    // call that Manim's function makes. "" when the line is none of them.
    std::string fixed_argument(const std::string& name, std::string& value) const {
        std::string base;
        if (!looks_live(value) || is_object_ref(value, &base)) return "";
        const std::string out = ", " + name + "_=" + value;
        value = name + "_";
        return out;
    }
    // s = always_rotate(Square()), self.add(always_shift(Dot(), UP)): those functions give their mobject back
    std::string hoist_updater_helpers(const std::string& raw_text, const std::string& line) {
        for (const char* fn : {"always_shift(", "always_rotate(", "always(", "f_always(", "turn_animation_into_updater(", "cycle_animation("}) {
            size_t at = line.find(fn), lambda = line.find("lambda");
            if (at == std::string::npos || at > lambda || (at > 0 && (is_ident_char(line[at - 1]) || line[at - 1] == '.'))) continue;
            const size_t open = at + std::strlen(fn) - 1, close = match_bracket(line, open);
            if (close == std::string::npos) return line;
            auto args = split_args(line.substr(open + 1, close - open - 1));
            if (args.empty()) return line;
            const std::string head = trim(line.substr(0, at)), tail = line.substr(close + 1);
            std::string name, id, first = trim(args[0]);
            if (!head.empty() && head.back() == '=' && tail.empty() && is_valid_identifier(trim(head.substr(0, head.size() - 1)))) name = trim(head.substr(0, head.size() - 1));
            if (head.empty() && tail.empty()) return line;  // a statement of its own
            if (starts_with(fn, "always_") && !is_object_ref(first) && !obj(first)) {
                if (!inline_object(first, id)) return line;
                args[0] = id;
            }
            std::string call = std::string(fn);
            for (size_t k = 0; k < args.size(); ++k) call += (k ? ", " : "") + trim(args[k]);
            const std::string helper = updater_helper(call + ")");
            const size_t end = helper.find(".add_updater(");
            if (end == std::string::npos) return line;
            const std::string owner = helper.substr(0, end);
            statement(raw_text, helper);
            if (!name.empty()) { Var v; v.text = owner; vars[name] = v; return ""; }
            return hoist_updater_helpers(raw_text, line.substr(0, at) + owner + tail);
        }
        return line;
    }
    std::string updater_helper(const std::string& line) {
        size_t open = line.find('(');
        if (open == std::string::npos || line.back() != ')' || match_bracket(line, open) != line.size() - 1) return "";
        std::string fn = trim(line.substr(0, open));
        static const std::set<std::string> names = {"always_shift", "always_rotate", "always", "f_always", "turn_animation_into_updater",
                                                    "cycle_animation", "ChangeSpeed.add_updater"};
        if (!names.count(fn)) return "";
        std::vector<std::string> pos;
        std::map<std::string, std::string> kw;
        std::string extra_kwargs;  // **kwargs and keywords that go on to the method
        for (auto& a : split_args(line.substr(open + 1, line.size() - open - 2))) {
            std::string k, v;
            if (split_keyword(a, k, v)) kw[k] = v; else pos.push_back(trim(a));
        }
        auto arg = [&](size_t i, const char* name, const std::string& dflt) -> std::string {
            if (i < pos.size()) return pos[i];
            auto it = kw.find(name);
            return it == kw.end() ? dflt : it->second;
        };
        auto target_of = [&](const std::string& t) { return is_object_ref(t) || obj(t) != nullptr; };
        // an argument that reads the scene (dot.get_center()) has the value of now at every frame: a default value of the lambda
        auto fix = [&](const std::string& name, std::string& value) -> std::string { return fixed_argument(name, value); };
        const bool of_anim = fn == "turn_animation_into_updater" || fn == "cycle_animation";
        std::string target = arg(0, of_anim ? "animation" : "mobject", "");
        if (target.empty()) return "";
        if (std::string id; fn.rfind("always_", 0) == 0 && !target_of(target) && inline_object(target, id)) target = id;  // always_rotate(Triangle())
        if (size_t at = 0; of_anim) {  // cycle_animation(Transform(Square(), Circle())): the mobjects written inside become objects
            std::string type, args, made;
            if (read_call(target, at, type, args) && at == target.size() && Registry::get().animation(type)) {
                for (auto& a : split_args(args)) {
                    std::string k, v, id;
                    const bool named = split_keyword(a, k, v);
                    if (!named) v = trim(a);
                    if (!v.empty() && std::isupper((unsigned char)v[0]) && inline_object(v, id)) v = id;
                    made += (made.empty() ? "" : ", ") + (named ? k + "=" + v : v);
                }
                target = type + "(" + made + ")";
            }
        }
        if (fn == "always_shift") {
            if (!target_of(target)) return "";
            std::string direction = arg(1, "direction", "RIGHT"), rate = arg(2, "rate", "0.1");
            Vec3 v;
            std::string unit = "normalize(" + direction + ")";
            if (vector_of(direction, v)) {  // normalize(): a zero vector stays zero
                double n = std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
                if (n > 0) v = {v.x / n, v.y / n, v.z / n};
                unit = "np.array([" + number_text(v.x) + ", " + number_text(v.y) + ", " + number_text(v.z) + "])";
            }
            std::string fixed = fix("rate", rate);  // (worked out when always_shift is called)
            fixed += fix("unit", unit);
            return target + ".add_updater(lambda mob, dt" + fixed + ": mob.shift(dt * (" + rate + ") * " + unit + "))";
        }
        if (fn == "always_rotate") {
            if (!target_of(target)) return "";
            std::string rate = arg(1, "rate", "20 * DEGREES"), more, fixed = fix("rate", rate);
            for (auto& [k, v] : kw) if (k != "mobject" && k != "rate") { std::string value = v; fixed += fix("arg_" + k, value); more += ", " + k + "=" + value; }
            return target + ".add_updater(lambda mob, dt" + fixed + ": mob.rotate(dt * (" + rate + ")" + more + "))";
        }
        if (fn == "always" || fn == "f_always") {
            size_t dot = std::string::npos;
            int depth = 0;
            for (size_t i = 0; i < target.size(); ++i) {
                if (target[i] == '(' || target[i] == '[') ++depth;
                else if (target[i] == ')' || target[i] == ']') --depth;
                else if (target[i] == '.' && depth == 0) dot = i;
            }
            if (dot == std::string::npos) return "";
            std::string owner = target.substr(0, dot), method = target.substr(dot + 1);
            if (!target_of(owner) || !is_valid_identifier(method)) return "";
            std::string call_args, fixed;
            for (size_t i = 1; i < pos.size(); ++i) {
                std::string t = pos[i];
                if (fn == "f_always") {  // the positional arguments are functions, called at every frame
                    size_t colon = t.find(':');
                    if (t.rfind("lambda", 0) == 0 && colon != std::string::npos && trim(t.substr(6, colon - 6)).empty()) {
                        t = trim(t.substr(colon + 1));
                        if (!is_list(t) && top_level_word(t, " ") != std::string::npos) t = "(" + t + ")";
                    } else if (!t.empty() && t.back() != ')') t += "()";
                } else fixed += fix("arg_" + std::to_string(i), t);
                call_args += (call_args.empty() ? "" : ", ") + t;
            }
            for (auto& [k, v] : kw) {
                std::string value = v;
                fixed += fix("arg_" + k, value);
                call_args += (call_args.empty() ? "" : ", ") + k + "=" + value;
            }
            return owner + ".add_updater(lambda mob" + fixed + ": mob." + method + "(" + call_args + "))";
        }
        if (fn == "turn_animation_into_updater" || fn == "cycle_animation") {
            if (target.size() > 8 && target.compare(target.size() - 8, 8, ".build()") == 0) target.erase(target.size() - 8);  // s.animate.shift(UP).build()
            AnimEntry e;
            std::string why2;
            auto* saved_out = t_diag.out;  // the animation is read by an importer that knows no objects: its typo check is no use here
            t_diag.out = nullptr;
            bool read = animation_from_python(target, e, &why2);
            t_diag.out = saved_out;
            if (read && e.params.contains("mobjects") && e.params["mobjects"].is_array() && e.params["mobjects"].size() == 1)
                e.params["mobject"] = e.params["mobjects"][0];  // FadeIn(*mobjects)
            for (const char* other : {"vmobject", "decimal_mob", "arrow", "text", "group"})
                if (read && !e.params.contains("mobject") && e.params.contains(other)) e.params["mobject"] = e.params[other];
            if (read && e.type == "ApplyMethod" && e.params.contains("method") && e.params["method"].is_string())  // ApplyMethod(m.shift, UP)
                if (std::string m = e.params["method"].get<std::string>(); m.find('.') != std::string::npos) e.params["mobject"] = m.substr(0, m.rfind('.'));
            if (!read || !e.params.contains("mobject") || !e.params["mobject"].is_string()) return "";
            std::string owner = e.params["mobject"].get<std::string>();
            if (!target_of(owner)) return "";
            bool cycle = fn == "cycle_animation" || arg(99, "cycle", "False") == "True";
            std::string delay = arg(99, "delay", "0");
            if (fn == "turn_animation_into_updater") {
                if (pos.size() > 1) cycle = pos[1] == "True";
                if (pos.size() > 2) delay = pos[2];
            }
            return owner + ".add_updater(lambda mob, dt: __animation_updater__(" + target + ", cycle=" + (cycle ? "True" : "False") + ", delay=" + delay + "))";
        }
        // ChangeSpeed.add_updater(mobject, update_function, index=None, call_updater=False)
        if (!target_of(target) || pos.size() + kw.size() < 2) return "";
        std::string f = arg(1, "update_function", ""), rest;
        if (f.empty()) return "";
        std::string index = arg(2, "index", ""), call_updater = arg(3, "call_updater", "");
        if (!index.empty() && index != "None") rest += ", index=" + index;
        if (!call_updater.empty()) rest += ", call_updater=" + call_updater;
        return target + ".add_updater(" + f + rest + ", speed_aware=True)";
    }

    // stream_lines.virtual_time / .flow_speed / .time_width in an expression (self.wait(sl.virtual_time / sl.flow_speed)): their values
    std::string stream_attributes(const std::string& text) {
        static const std::regex attr("\\b([A-Za-z_]\\w*)\\.(virtual_time|flow_speed|time_width)\\b");
        std::string out;
        auto last = text.cbegin();
        for (auto it = std::sregex_iterator(text.begin(), text.end(), attr); it != std::sregex_iterator(); ++it) {
            auto& m = *it;
            ObjectEntry* o = obj(m[1].str());
            if (!o || o->type != "StreamLines") continue;
            std::string name = m[2].str();
            double value = name == "virtual_time" ? 3.0 : name == "flow_speed" ? 1.0 : 0.3;
            auto number = [&](const json& params) { if (params.contains(name) && params[name].is_number()) value = params[name].get<double>(); };
            if (name == "virtual_time") number(o->params);
            else for (auto& c : o->methods) if (c.name == "start_animation") number(c.params);
            out.append(last, text.cbegin() + m.position(0));
            out += "(" + number_text(value) + ")";
            last = text.cbegin() + m.position(0) + m.length(0);
        }
        out.append(last, text.cend());
        return out;
    }

    // ---- VGroup operators (vectorized_mobject.py:2366-2378): g + m and g - m are new groups made of the members of g
    // The objects the references stand for now (one evaluation, so the pointers can be compared)
    std::vector<MobPtr> resolve_parts(const std::vector<std::string>& refs) const {
        std::vector<MobPtr> out(refs.size());
        try {
            EvalInfo info;
            evaluate(p, 1e18, &info);
            auto whole = [&](const std::string& id) -> MobPtr {
                auto it = info.objects.find(id);
                return it == info.objects.end() ? nullptr : it->second;
            };
            for (size_t i = 0; i < refs.size(); ++i)
                out[i] = refs[i].find_first_of("[.") == std::string::npos ? whole(refs[i]) : object_part(whole, refs[i]);
        } catch (std::exception&) {}
        return out;
    }
    // top = stack[-1] and for m in stack: name the member there is now. Where the script takes members out of groups (or puts some
    // in before others) the place says something else later, so the object itself is named when it has a name.
    bool members_move_ = false;    // the script does such a thing
    int members_named_ = 0;        // (each costs an evaluation: a script that asks in a long loop keeps the places)
    void name_members(std::vector<std::string>& refs) {
        std::string base;
        if (!members_move_ || members_named_ > 400 || refs.empty()) return;
        for (auto& r : refs) {
            const std::string t = trim(r);
            if (t.size() < 4 || t.back() != ']' || t.find_first_of(".:\"'(") != std::string::npos || !is_object_ref(t, &base)) return;
            auto o = obj(base);
            if (!o || (o->type != "VGroup" && o->type != "Group")) return;
        }
        ++members_named_;
        std::vector<std::string> all = refs;
        for (auto& o : p.objects) all.push_back(o.id);
        auto found = resolve_parts(all);
        for (size_t i = 0; i < refs.size(); ++i)
            for (size_t k = refs.size(); found[i] && k < all.size(); ++k) if (found[k] == found[i]) { refs[i] = all[k]; break; }
    }
    // "g + Triangle()", "g - a": the text of the VGroup(...) that stands for it; "" when the text is no such operation
    std::string group_operation(const std::string& text) {
        int depth = 0;
        size_t at = std::string::npos;
        char op = 0;
        for (size_t i = 0; i < text.size(); ++i) {
            char ch = text[i];
            if (ch == '"' || ch == '\'') { i = skip_string(text, i) - 1; continue; }
            if (ch == '(' || ch == '[' || ch == '{') ++depth;
            else if (ch == ')' || ch == ']' || ch == '}') --depth;
            else if (depth == 0 && (ch == '+' || ch == '-') && i > 0 && i + 1 < text.size() && text[i - 1] == ' ' && text[i + 1] == ' ') {
                if (at != std::string::npos) return "";  // more than one operator
                at = i;
                op = ch;
            }
        }
        if (at == std::string::npos) return "";
        std::string left = trim(text.substr(0, at)), right = trim(text.substr(at + 1)), base;
        if (starts_with(left, "VGroup(") && match_bracket(left, 6) == left.size() - 1 && !right.empty()) {  // VGroup(Square()) + Circle()
            std::string id;
            if (inline_object(left, id)) left = id;
        }
        if (!is_valid_identifier(left)
 || !obj(left) || obj(left)->type != "VGroup" || right.empty()) return "";
        std::vector<std::string> refs;
        MobPtr g;
        if (op == '+') g = resolve_parts({left})[0];
        if (op == '+') {
            if (!g) return "";
            std::string rb;
            if (!is_object_ref(right, &rb) && !(std::isupper((unsigned char)right[0]) && right.find('(') != std::string::npos)) return "";
            for (size_t k = 0; k < g->submobjects.size(); ++k) refs.push_back(left + "[" + std::to_string(k) + "]");
            refs.push_back(right);
        } else {
            if (!is_object_ref(right, &base) || !obj(base)) return "";
            auto both = resolve_parts({left, right});
            g = both[0];
            MobPtr gone = both[1];
            if (!g || !gone) return "";
            for (size_t k = 0; k < g->submobjects.size(); ++k)
                if (g->submobjects[k] != gone) refs.push_back(left + "[" + std::to_string(k) + "]");
        }
        std::string out = "VGroup(";
        for (size_t k = 0; k < refs.size(); ++k) out += (k ? ", " : "") + refs[k];
        return out + ")";
    }
    std::string rewrite_group_ops(const std::string& s) {
        std::string out;
        for (size_t i = 0; i < s.size();) {
            char ch = s[i];
            if (ch == '"' || ch == '\'') { size_t e = skip_string(s, i); out += s.substr(i, e - i); i = e; continue; }
            if (ch != '(') { out += ch; ++i; continue; }
            size_t close = match_bracket(s, i);
            if (close == std::string::npos) { out += s.substr(i); break; }
            std::string inner = s.substr(i + 1, close - i - 1);
            bool call = i > 0 && (is_ident_char(s[i - 1]) || s[i - 1] == ']' || s[i - 1] == ')');
            std::string id;
            if (!call) {
                std::string e = group_operation(trim(inner));
                if (!e.empty() && inline_object(e, id)) { out += id; i = close + 1; continue; }
            }
            std::string joined;
            auto pieces = split_args(inner);
            for (size_t k = 0; k < pieces.size(); ++k) {
                std::string piece = rewrite_group_ops(pieces[k]);
                if (call) {
                    std::string e = group_operation(trim(piece));
                    if (!e.empty() && inline_object(e, id)) piece = id;
                }
                joined += (k ? ", " : "") + trim(piece);
            }
            out += "(" + (pieces.empty() ? inner : joined) + ")";
            i = close + 1;
        }
        return out;
    }
    // angle.get_lines() is VGroup(*self.lines) (line.py:1096): a new group of the two lines themselves
    std::string angle_lines(const std::string& line) {
        size_t at = line.find(".get_lines()");
        if (at == std::string::npos) return line;
        size_t start = at;
        while (start > 0 && is_ident_char(line[start - 1])) --start;
        if (start > 0 && (line[start - 1] == '.' || line[start - 1] == ']')) return line;
        auto* o = obj(line.substr(start, at - start));
        if (!o || (o->type != "Angle" && o->type != "RightAngle") || !o->params.contains("line1") || !o->params.contains("line2") ||
            !o->params["line1"].is_string() || !o->params["line2"].is_string()) return line;
        std::string group = "VGroup(" + o->params["line1"].get<std::string>() + ", " + o->params["line2"].get<std::string>() + ")";
        return line.substr(0, start) + group + angle_lines(line.substr(at + 12));
    }
    // t + 1, t * 2, t ** 2 ...: a new ValueTracker with the value worked out (value_tracker.py:97-192); "" for anything else
    std::string tracker_operation(const std::string& text) const {
        size_t e = 0;
        while (e < text.size() && is_ident_char(text[e])) ++e;
        const ObjectEntry* o = e ? obj(text.substr(0, e)) : nullptr;
        const size_t op = text.find_first_not_of(' ', e);
        if (!o || o->type != "ValueTracker" || op == std::string::npos || op + 1 >= text.size() || !std::strchr("+-*/%", text[op])) return "";
        return "ValueTracker(" + text.substr(0, e) + ".get_value()" + text.substr(e) + ")";
    }
    std::string group_operators(const std::string& line) {
        {   // d["k"] = mob  is  d.add({"k": mob})  (VDict.__setitem__ is add_key_value_pair)
            size_t br = line.find('[');
            if (br != std::string::npos && br > 0 && is_valid_identifier(trim(line.substr(0, br))) && obj(trim(line.substr(0, br))) &&
                obj(trim(line.substr(0, br)))->type == "VDict") {
                size_t close = match_bracket(line, br);
                if (close != std::string::npos) {
                    std::string rest = trim(line.substr(close + 1));
                    if (rest.size() > 1 && rest[0] == '=' && rest[1] != '=') {
                        // VDict.__setitem__: a key that is there is removed first (add() alone keeps the old member)
                        std::string name = trim(line.substr(0, br)), key = trim(line.substr(br + 1, close - br - 1)), bare = key;
                        if (bare.size() > 1 && (bare[0] == '"' || bare[0] == '\'')) bare = bare.substr(1, bare.size() - 2);
                        MobPtr d = resolve_parts({name})[0];
                        bool there = d && std::find(d->dict_keys.begin(), d->dict_keys.end(), bare) != d->dict_keys.end();
                        return name + (there ? ".remove(" + key + ")" : "") + ".add({" + key + ": " + trim(rest.substr(1)) + "})";
                    }
                }
            }
        }
        {   // g[0] = Circle(): the member at that place is replaced (Mobject.__setitem__ is submobjects[key] = value)
            size_t br = line.find('[');
            std::string name = br == std::string::npos ? "" : trim(line.substr(0, br));
            size_t close = br == std::string::npos ? br : match_bracket(line, br);
            if (close != std::string::npos && is_valid_identifier(name) && obj(name) && (obj(name)->type == "VGroup" || obj(name)->type == "Group")) {
                std::string rest = trim(line.substr(close + 1)), key = trim(line.substr(br + 1, close - br - 1));
                double k = 0;
                MobPtr g = rest.size() > 1 && rest[0] == '=' && rest[1] != '=' && number_of(subst(key), k) && k == std::floor(k) ? resolve_parts({name})[0] : nullptr;
                int n = g ? (int)g->submobjects.size() : 0, at = (int)k < 0 ? (int)k + n : (int)k;
                std::string value = g ? trim(rest.substr(1)) : "", id;
                if (g && !is_valid_identifier(value) && inline_object(value, id)) value = id;
                if (g && at >= 0 && at < n)
                    return name + ".insert(" + std::to_string(at) + ", " + value + ").remove(" + name + "[" + std::to_string(at + 1) + "])";
            }
        }
        if (line.find(" + ") == std::string::npos && line.find(" - ") == std::string::npos && line.find(" -= ") == std::string::npos) return line;
        size_t sub = line.find(" -= ");
        if (sub != std::string::npos) {  // g -= m  is  g.remove(m)
            std::string name = trim(line.substr(0, sub));
            if (is_valid_identifier(name) && obj(name) && obj(name)->type == "VGroup") return name + ".remove(" + trim(line.substr(sub + 4)) + ")";
        }
        std::string t = line;
        size_t eq = t.find(" = ");
        if (eq != std::string::npos && is_valid_identifier(trim(t.substr(0, eq)))) {  // h = g + Triangle()
            std::string e = group_operation(trim(t.substr(eq + 3)));
            if (!e.empty()) return trim(t.substr(0, eq)) + " = " + e;
        }
        return rewrite_group_ops(line);
    }

    // Class.set_default(k=v, ...) changes the keyword defaults of that class; Class.set_default() puts the originals back.
    bool set_default_statement(const std::string& line) {
        size_t dot = line.find(".set_default(");
        if (dot == std::string::npos || line.back() != ')') return false;
        std::string cls = trim(line.substr(0, dot));
        if (!is_valid_identifier(cls) || obj(cls)) return false;
        const MobjectDef* def = Registry::get().mobject(cls);
        const AnimationDef* anim = Registry::get().animation(cls);
        if (cls != "VMobject" && (!def || !def->mobject_method.empty()) && (!anim || !anim->animate_method.empty() || !anim->mobject_method.empty()) && cls != "Animation") return false;
        size_t open = dot + 12;
        if (match_bracket(line, open) != line.size() - 1) return false;
        std::string inner = trim(line.substr(open + 1, line.size() - open - 2));
        if (inner.empty()) { t_class_defaults.erase(cls); return true; }
        std::vector<std::pair<std::string, std::string>> add;
        for (auto& a : split_args(inner)) {
            std::string k, v;
            if (!split_keyword(a, k, v)) return false;
            add.push_back({k, trim(v)});
        }
        auto& list = t_class_defaults[cls];
        for (auto& [k, v] : add) {
            bool found = false;
            for (auto& e : list) if (e.first == k) { e.second = v; found = true; }
            if (!found) list.push_back({k, v});
        }
        return true;
    }

    // SpecialThreeDScene.get_axes / get_sphere / set_camera_to_default_position (three_d_scene.py:437-544), written out
    std::string special_scene_helpers(std::string line) {
        auto replace_all = [](std::string& s, const std::string& from, const std::string& to) {
            for (size_t at = s.find(from); at != std::string::npos; at = s.find(from, at + to.size())) s.replace(at, from.size(), to);
        };
        // cut_axes_at_radius (the three pieces of every axis, shaded in 3D) and the extra point of every tick are not made
        replace_all(line, "self.get_axes()", "ThreeDAxes(num_axis_pieces=1, axis_config={\"unit_size\": 2, \"numbers_with_elongated_ticks\": [0, 1, 2], \"stroke_width\": 2})");
        replace_all(line, "self.set_camera_to_default_position()", "self.set_camera_orientation(phi=70*DEGREES, theta=-110*DEGREES)");
        for (size_t at = line.find("self.get_sphere("); at != std::string::npos; at = line.find("self.get_sphere(", at + 1)) {
            size_t close = match_bracket(line, at + 15);
            if (close == std::string::npos) break;
            std::string args = line.substr(at + 16, close - at - 16), given;
            bool radius = false, resolution = false;
            for (auto& part : split_args(args)) {
                std::string k, v;
                if (split_keyword(part, k, v)) { radius |= k == "radius"; resolution |= k == "resolution"; }
                given += (given.empty() ? "" : ", ") + trim(part);
            }
            std::string all = std::string(radius ? "" : "radius=2, ") + (resolution ? "" : "resolution=(24, 48), ") + given;
            while (!all.empty() && (all.back() == ' ' || all.back() == ',')) all.pop_back();
            std::string made = "Sphere(" + all + ")";
            line.replace(at, close - at + 1, made);
        }
        return line;
    }
    void statement(const std::string& raw_text, const std::string& line_in) {
        std::string why;
        mark_ = p.objects.size();
        std::string line = hoist_updater_helpers(raw_text, line_in);
        if (const size_t at = line.find(".updaters."); at != std::string::npos && is_object_ref(line.substr(0, at)) && line.back() == ')') {  // sq.updaters.pop()
            const std::string m = line.substr(0, at), call = line.substr(at + 10), arg = trim(call.substr(call.find('(') + 1, call.size() - call.find('(') - 2));
            if (starts_with(call, "pop(")) line = m + ".remove_updater(" + m + ".updaters[" + (arg.empty() ? "-1" : arg) + "])";
            else if (starts_with(call, "append(")) line = m + ".add_updater(" + arg + ")";
            else if (call == "clear()") line = m + ".clear_updaters(recursive=False)";
        }
        if (line.empty()) return;
        log_change(line);
        line = defaults_in_lambdas(line);
        if (!early_.empty()) done_lines_.push_back(line);
        // self.renderer.camera is self.camera (the ThreeDLightSourcePosition example of the documentation)
        for (size_t at = line.find("self.renderer.camera"); at != std::string::npos; at = line.find("self.renderer.camera", at))
            line.replace(at, 20, "self.camera");
        {   // phi, theta, focal_distance, gamma, zoom = self.camera.get_value_trackers(): names for the five trackers
            size_t eq = line.find('=');
            if (eq != std::string::npos && trim(line.substr(eq + 1)) == "self.camera.get_value_trackers()") {
                static const char* order[] = {"phi", "theta", "focal_distance", "gamma", "zoom"};
                auto names = split_args(trim(line.substr(0, eq)));
                bool ok = names.size() == 5;
                for (auto& n : names) { n = trim(n); ok = ok && is_valid_identifier(n); }
                if (ok) {
                    for (size_t k = 0; k < 5; ++k) { Var v; v.text = std::string("self.camera.") + order[k] + "_tracker"; vars[names[k]] = v; }
                    return;
                }
            }
        }
        if (std::string helper = updater_helper(line); !helper.empty()) line = helper;
        if (size_t at = line.find(".generate_target("); at != std::string::npos) {  // a.generate_target().shift(UP): it returns a.target, which moves
            size_t eq = line.find('='), close = match_bracket(line, at + 16);
            std::string lhs = eq < at ? trim(line.substr(0, eq)) : "", owner = trim(line.substr(eq < at ? eq + 1 : 0, eq < at ? at - eq - 1 : at));
            if (close != std::string::npos && close + 1 < line.size() && line[close + 1] == '.' && (is_object_ref(owner) || obj(owner)) &&
                (lhs.empty() || is_valid_identifier(lhs))) {
                statement(raw_text, owner + line.substr(at, close + 1 - at));
                statement(raw_text, owner + ".target" + line.substr(close + 1));
                if (!lhs.empty()) { Var alias; alias.text = owner + ".target"; vars[lhs] = alias; }
                return;
            }
        }
        {   // mob.always.next_to(a, UP).shift(x): each call is mob.add_updater(lambda m: m.call, call_updater=True) (_UpdaterBuilder)
            size_t at = std::string::npos;
            int depth = 0;
            for (size_t i = 0; i + 8 <= line.size(); ++i) {
                char ch = line[i];
                if (ch == '(' || ch == '[' || ch == '{') ++depth;
                else if (ch == ')' || ch == ']' || ch == '}') --depth;
                else if (ch == '"' || ch == '\'') { size_t e = line.find(ch, i + 1); if (e == std::string::npos) break; i = e; }
                else if (depth == 0 && line.compare(i, 8, ".always.") == 0) { at = i; break; }
            }
            if (at != std::string::npos && at > 0 && top_level_word(line, "=") == std::string::npos) {
                std::string owner = trim(line.substr(0, at)), rest = line.substr(at + 8);
                std::vector<std::string> calls;
                size_t pos = 0;
                bool ok = is_object_ref(owner) || obj(owner) != nullptr;
                while (ok && pos < rest.size()) {
                    size_t open = rest.find('(', pos);
                    if (open == std::string::npos) { ok = false; break; }
                    std::string name = trim(rest.substr(pos, open - pos));
                    size_t close = match_bracket(rest, open);
                    if (!is_valid_identifier(name) || close == std::string::npos) { ok = false; break; }
                    std::string call_args, fixed;  // (the arguments are worked out now, once)
                    for (auto& a : split_args(rest.substr(open + 1, close - open - 1))) {
                        std::string k, v, value = split_keyword(a, k, v) ? v : a;
                        fixed += fixed_argument("arg_" + (k.empty() ? std::to_string(call_args.size()) : k), value);
                        call_args += (call_args.empty() ? "" : ", ") + (k.empty() ? "" : k + "=") + value;
                    }
                    calls.push_back("lambda mob" + fixed + ": mob." + name + "(" + call_args + ")");
                    pos = close + 1;
                    if (pos < rest.size()) { if (rest[pos] != '.') ok = false; else ++pos; }
                }
                if (ok && !calls.empty()) {
                    for (auto& c : calls) statement(raw_text, owner + ".add_updater(" + c + ", call_updater=True)");
                    return;
                }
            }
        }
        if (p.special_3d) line = special_scene_helpers(line);
        line = angle_lines(group_operators(line));
        for (const char* fn : {"add_updater(", "remove_updater("}) {  // Scene.add_updater(lambda dt: dot.shift(dt * RIGHT))
            const size_t open = 4 + std::strlen(fn);
            if (!starts_with(line, std::string("self.") + fn) || match_bracket(line, open) != line.size() - 1) continue;
            std::string body = trim(line.substr(open + 1, line.size() - open - 2));
            if (starts_with(body, "func=")) body = trim(body.substr(5));
            if (is_valid_identifier(body) && vars.count(body) && vars[body].is_function) function_lambda(body, body);
            if (!starts_with(body, "lambda")) break;
            Step& st = new_step(StepKind::Call);
            st.objects = {"self"};
            st.code = fn + body + ")";
            return;
        }
        if (starts_with(line, "self.next_section(") && line.back() == ')' && match_bracket(line, 17) == line.size() - 1) {
            // next_section(name="unnamed", section_type=DefaultSectionType.NORMAL, skip_animations=False): only the last changes the video
            bool skip = false, ok = true;
            size_t at = 0;
            for (auto& part : split_args(line.substr(18, line.size() - 19))) {
                std::string k, v;
                if (!split_keyword(part, k, v)) { k = at == 2 ? "skip_animations" : ""; v = part; ++at; }
                if (k != "skip_animations") continue;
                skip = trim(v) == "True";
                ok = skip || trim(v) == "False";
            }
            if (ok) { skip_section_ = skip; return; }
        }
        if (starts_with(line, "self.camera.background_color")) {
            size_t eq = line.find('=');
            std::string given = eq == std::string::npos ? "" : trim(line.substr(eq + 1));
            if (starts_with(given, "ManimColor(") && match_bracket(given, 10) == given.size() - 1) given = given.substr(11, given.size() - 12);
            std::string c = given.empty() ? "" : color_value(eval(given));
            if (Color cc; c.empty() && eq != std::string::npos && color_text(line.substr(eq + 1), cc)) c = cc.to_hex_nearest();
            if (!c.empty()) {
                if (!something_shown()) { p.background = c; return; }  // else from here on only
                auto& st = new_step(StepKind::Camera);
                st.method = "background_color";
                st.params = {{"color", c}};
                return;
            }
            keep_as_code(raw_text, "background colour is not a plain colour");
            return;
        }
        if (starts_with(line, "config.background_color") || starts_with(line, "config[\"background_color\"]")) {
            // in construct(): the camera has its colour already, the BackgroundRectangles made from here on take this one
            size_t eq = line.find('=');
            std::string c = eq == std::string::npos ? "" : color_value(eval(trim(line.substr(eq + 1))));
            if (Color cc; c.empty() && eq != std::string::npos && color_text(line.substr(eq + 1), cc)) c = cc.to_hex_nearest();
            if (!c.empty()) { (p.objects.empty() ? p.config_background : background_now_) = c; return; }
        }
        if (starts_with(line, "self.camera.background_opacity")) {
            size_t eq = line.find('=');
            Value v = eq == std::string::npos ? Value() : eval(trim(line.substr(eq + 1)));
            if (v.kind == Value::Num) { p.background_opacity = std::clamp(v.n, 0.0, 1.0); return; }
            keep_as_code(raw_text, "background opacity is not a plain number");
            return;
        }
        {   // set_to_default_angled_camera_orientation(**kwargs) is set_camera_orientation with phi=70 deg, theta=-135 deg unless the keywords say otherwise
            std::string head = "self.set_to_default_angled_camera_orientation(";
            if (starts_with(line, head) && match_bracket(line, head.size() - 1) == line.size() - 1) {
                std::string args = line.substr(head.size(), line.size() - 1 - head.size()), given;
                bool phi = false, theta = false;
                for (auto& part : split_args(args)) {
                    std::string k, v;
                    if (split_keyword(part, k, v)) { phi |= k == "phi"; theta |= k == "theta"; }
                    given += (given.empty() ? "" : ", ") + trim(part);
                }
                std::string all = std::string(phi ? "" : "phi=70*DEGREES, ") + (theta ? "" : "theta=-135*DEGREES, ") + given;
                while (!all.empty() && (all.back() == ' ' || all.back() == ',')) all.pop_back();
                if (camera_statement("set_camera_orientation", all, why)) return;
                keep_as_code(raw_text, why);
                return;
            }
        }
        {   // self.camera.set_zoom(2), self.camera.phi_tracker.set_value(1), self.camera.light_source.move_to(3 * IN)
            static const char* fields[] = {"phi", "theta", "gamma", "zoom", "focal_distance"};
            std::string flat = line;
            flat.erase(std::remove(flat.begin(), flat.end(), ' '), flat.end());
            for (auto f : fields)
                for (std::string head : {std::string("self.camera.set_") + f + "(", std::string("self.camera.") + f + "_tracker.set_value("}) {
                    std::string h = head;
                    if (flat.compare(0, h.size(), h) != 0 || flat.back() != ')' || match_bracket(flat, h.size() - 1) != flat.size() - 1) continue;
                    if (camera_statement("set_camera_orientation", std::string(f) + "=" + flat.substr(h.size(), flat.size() - 1 - h.size()), why)) return;
                    keep_as_code(raw_text, why);
                    return;
                }
            for (auto b : {"True", "False"})  // self.camera.should_apply_shading = False
                if (flat == std::string("self.camera.should_apply_shading=") + b) {
                    if (camera_statement("should_apply_shading", std::string("value=") + (b[0] == 'T' ? "1" : "0"), why)) return;
                    keep_as_code(raw_text, why);
                    return;
                }
            for (auto m : {"move_to", "shift"}) {
                std::string h = std::string("self.camera.light_source.") + m + "(";
                if (flat.compare(0, h.size(), h) != 0 || flat.back() != ')' || match_bracket(flat, h.size() - 1) != flat.size() - 1) continue;
                if (camera_statement(std::string("light_source.") + m, flat.substr(h.size(), flat.size() - 1 - h.size()), why)) return;
                keep_as_code(raw_text, why);
                return;
            }
        }
        for (auto& method : camera_methods()) {  // ThreeDScene
            std::string head = "self." + method + "(";
            if (!starts_with(line, head)) continue;
            size_t close = match_bracket(line, head.size() - 1);
            if (close != line.size() - 1) break;
            if (camera_statement(method, line.substr(head.size(), close - head.size()), why)) return;
            keep_as_code(raw_text, why);
            return;
        }
        for (auto kind : {"add", "remove", "wait", "play", "pause", "wait_until", "clear", "bring_to_back", "bring_to_front",
                          "add_foreground_mobject", "add_foreground_mobjects", "remove_foreground_mobject", "remove_foreground_mobjects", "replace"}) {
            std::string head = std::string("self.") + kind + "(";
            if (!starts_with(line, head)) continue;
            size_t close = match_bracket(line, head.size() - 1);
            if (close != line.size() - 1) break;
            std::string args = line.substr(head.size(), close - head.size());
            std::string k = kind;
            if (k == "play") {
                if (!early_.empty()) check_early_targets(args);
                if (play_statement(args, why)) return;
            } else if (k == "wait" || k == "pause" || k == "wait_until") {
                // wait(duration=1, stop_condition=None, frozen_frame=None) / pause(duration=1) / wait_until(stop_condition, max_time=60)
                auto parts = split_args(args);
                std::string condition;
                double dur = k == "wait_until" ? 60.0 : 1.0;
                int frozen = k == "pause" ? 1 : -1;
                bool ok = true, has_condition = false;
                const char* slots[3] = {"duration", "stop_condition", "frozen_frame"};
                if (k == "pause") { slots[0] = "duration"; slots[1] = ""; slots[2] = ""; }
                if (k == "wait_until") { slots[0] = "stop_condition"; slots[1] = "max_time"; slots[2] = ""; }
                size_t at = 0;
                for (auto& part : parts) {
                    std::string kw, v, name;
                    bool keyword = split_keyword(part, kw, v);
                    if (keyword) name = kw; else { if (at >= 3) { ok = false; break; } name = slots[at++]; v = part; }
                    if (name == "duration" || name == "max_time") {
                        Value val = eval(stream_attributes(v));
                        if (val.kind != Value::Num) { ok = false; break; }
                        dur = val.n;
                    } else if (name == "stop_condition") {
                        has_condition = trim(v) != "None";
                        condition = trim(v);
                        if (is_valid_identifier(condition) && vars.count(condition) && vars[condition].is_function) function_lambda(condition, condition);
                        size_t colon = condition.find(':');
                        condition = starts_with(condition, "lambda") && colon != std::string::npos && trim(condition.substr(6, colon - 6)).empty() ? trim(condition.substr(colon + 1)) : "";
                    } else if (name == "frozen_frame") {
                        std::string t = trim(v);
                        if (t == "True") frozen = 1; else if (t == "False") frozen = 0; else if (t == "None") frozen = -1; else { ok = false; break; }
                    } else { ok = false; break; }
                }
                if (ok) {
                    if (has_condition && condition.empty()) note("line " + std::to_string(t_diag.line) + ": " + (k == "wait_until" ? "wait_until(" : "wait(") +
                                            "stop_condition) cannot be evaluated here: the wait lasts its full " + number_text(dur) + " s");
                    auto& ws = new_step(StepKind::Wait);
                    ws.duration = dur;
                    ws.frozen_frame = frozen;
                    ws.stop_condition = has_condition;
                    if (!condition.empty()) { ws.condition = condition; ws.max_duration = dur; }
                    return;
                }
            } else if (k == "clear" || k == "bring_to_back" || k == "bring_to_front" || k.find("foreground") != std::string::npos || k == "replace") {
                auto ids = split_args(args);
                if (k == "clear" ? ids.empty() : ids_known(ids)) {
                    bool whole = true;
                    for (auto& i : ids) whole &= obj(i) != nullptr;
                    if (whole && (k != "replace" || ids.size() == 2)) {
                        bool is_remove = k == "clear" || k == "replace" || starts_with(k, "remove_foreground");
                        auto& ss = new_step(is_remove ? StepKind::Remove : StepKind::Add);
                        ss.objects = ids;
                        if (k != "bring_to_front") ss.method = k;  // bring_to_front is Scene.add
                        return;
                    }
                }
                why = k == "clear" ? "clear() takes no arguments" : "objects the editor does not know";
                for (auto& i : ids) if (is_valid_identifier(i)) check_object(i);
            } else {
                auto ids = split_args(args);
                if (ids.empty() && (k == "add" || k == "remove")) return;  // self.add(*[]): nothing
                for (auto& i : ids) {  // self.add(chart, chart.get_bar_labels()): an object made right there
                    std::string base, made;
                    size_t paren = i.find('(');  // only a method of an object of the script: chart.get_bar_labels()
                    std::string head = paren == std::string::npos ? "" : i.substr(0, paren);
                    if (head.find('.') != std::string::npos && obj(head.substr(0, head.find_first_of("[."))) && !is_object_ref(i, &base) && inline_object(i, made)) i = made;
                    else if (k == "add" && paren != std::string::npos && !trim(i).empty() && (std::isupper((unsigned char)trim(i)[0]) || starts_with(trim(i), "always_redraw(")) && inline_object(trim(i), made)) i = made;  // self.add(Circle())
                }
                if (ids_known(ids)) {
                    bool whole = true;
                    for (auto& i : ids) whole &= obj(i) != nullptr;
                    bool once = true;  // self.add(a, a), self.add(g, a) with a in g: Scene.add lists both (they are updated twice), in one call
                    for (size_t i = 0; whole && i < ids.size(); ++i)
                        for (size_t j = 0; j < ids.size(); ++j)
                            once &= i == j || (trim(ids[i]) != trim(ids[j]) && ((obj(ids[i])->type != "VGroup" && obj(ids[i])->type != "Group") ||
                                    obj(ids[i])->params.dump().find("\"" + trim(ids[j]) + "\"") == std::string::npos));
                    if (k == "add" && p.steps.empty() && whole && once) {  // visible from the start
                        for (auto& i : ids) { obj(i)->add_at_start = true; obj(i)->start_order = ++add_counter_; }
                        return;
                    }
                    new_step(k == "add" ? StepKind::Add : StepKind::Remove).objects = ids;
                    return;
                }
                why = "objects the editor does not know";
                for (auto& i : ids) if (is_valid_identifier(i)) check_object(i);
            }
            keep_as_code(raw_text, why);
            return;
        }
        if (template_statement(line)) return;
        if (set_default_statement(line)) return;
        if (starts_with(line, "self.add_subcaption(")) return;  // (written next to the video, not into it)
        for (const char* ctor : {"VGroup(", "Group("}) {  // VGroup(ax, g).scale(0.6).to_edge(LEFT): a group of objects of the script, then the chain on it
            size_t n = std::strlen(ctor);
            if (!starts_with(line, ctor)) continue;
            size_t close = match_bracket(line, n - 1);
            if (close == std::string::npos || close + 1 >= line.size() || line[close + 1] != '.') break;
            bool all = true;
            auto members = split_args(line.substr(n, close - n));
            for (auto& a : members) all &= is_valid_identifier(trim(a)) && obj(trim(a));
            if (!all || members.empty()) break;
            std::string gid = fresh_id("VGroup");
            statement(raw_text, gid + " = " + line.substr(0, close + 1));
            statement(raw_text, gid + line.substr(close + 1));
            return;
        }
        if (object_statement(line, why) || post_statement(line) || call_statement(line)) return;
        if (starts_with(line, "self.")) {  // self.paly(...), self.camera.backgroud_color = ...
            size_t e = 5;
            while (e < line.size() && (is_ident_char(line[e]) || line[e] == '.')) ++e;
            std::string name = line.substr(5, e - 5);
            static const std::vector<std::string> known = {
                "play", "wait", "add", "remove", "clear", "bring_to_front", "bring_to_back", "add_foreground_mobject",
                "add_foreground_mobjects", "remove_foreground_mobject", "remove_foreground_mobjects", "replace", "add_updater",
                "remove_updater", "add_sound", "get_top_level_mobjects", "update_self", "update_mobjects", "update_meshes", "setup",
                "tear_down", "construct", "render", "get_mobject_family_members", "is_top_level", "get_moving_mobjects",
                "get_moving_and_static_mobjects", "restructure_mobjects", "get_restructured_mobject_list", "add_safe_mobjects_from_list",
                "add_mobjects_from_animations", "compile_animations", "get_time_progression", "get_run_time", "validate_run_time",
                "update_to_time", "should_update_mobjects", "is_current_animation_frozen_frame", "interactive_embed", "embed",
                "interact", "next_section", "pause", "wait_until", "add_subcaption", "camera.background_color", "camera.frame",
                "renderer", "mobjects", "time", "move_camera", "set_camera_orientation",
                "begin_ambient_camera_rotation", "stop_ambient_camera_rotation", "add_fixed_in_frame_mobjects",
                "add_fixed_orientation_mobjects", "begin_3dillusion_camera_rotation", "stop_3dillusion_camera_rotation"};
            std::string c = closest(name, known);
            if (!c.empty() && c != name) issue("Scene has no attribute '" + name + "'. Did you mean '" + c + "'?");
        }
        keep_as_code(raw_text, why);
    }
};

}  // namespace

ObjectTypes::ObjectTypes(Of f) : of(std::move(f)), before_(t_object_types) { t_object_types = this; }
ObjectTypes::~ObjectTypes() { t_object_types = before_; }

bool method_chain_from_python(const std::string& chain, std::vector<MethodCall>& out, std::string* why) {
    std::string s = trim(chain), w;
    size_t pos = 0;
    auto fail = [&](const std::string& reason) { if (why) *why = reason; return false; };
    while (pos < s.size()) {
        if (s[pos] == '.') ++pos;
        std::string name, args;
        if (!read_call(s, pos, name, args)) return fail("cannot read the method calls " + s);
        auto* md = Registry::get().method(name);
        if (!md) return fail("." + name + "() is not available in the editor");
        std::vector<std::string> pieces = {args};
        if (name == "set" && split_args(args).size() > 1) pieces = split_args(args);  // one setattr per keyword, in the order written
        for (auto& piece : pieces) {
            MethodCall call;
            call.name = name;
            call.params = Registry::get().default_params(md->params);
            if (!read_call_args(md->params, piece, {}, call.params, w, name, CallKind::Method)) return fail(w);
            out.push_back(call);
        }
    }
    return !out.empty() || fail("no method call");
}

bool object_from_python(const std::string& expr, ObjectEntry& out, std::string* why) {
    Importer im;
    im.notes = nullptr;
    im.any_owner_ = true;
    std::string w;
    bool ok = im.object_statement("redrawn = " + trim(expr), w) && !im.p.objects.empty();
    if (ok) { out = im.p.objects.back(); out.id.clear(); }
    if (why) *why = w.empty() && !ok ? "cannot read " + expr : w;
    return ok;
}

bool objects_from_python(const std::string& expr, std::vector<ObjectEntry>& out, std::string* why) {
    Importer im;
    im.notes = nullptr;
    im.any_owner_ = true;
    ImportHooks hooks;
    hooks.inline_object = [&im](const std::string& e, std::string& id) { return im.inline_object(e, id); };
    ImportHooks* before = t_hooks;
    t_hooks = &hooks;
    // While a script is imported this may run for an evaluation: `ax` is not among the objects of `im`, which is no typo
    auto* messages = t_diag.out;
    t_diag.out = nullptr;
    std::string w;
    bool ok = false;
    try { ok = im.object_statement("redrawn = " + trim(expr), w) && !im.p.objects.empty(); } catch (...) { t_hooks = before; t_diag.out = messages; throw; }
    t_hooks = before;
    t_diag.out = messages;
    if (ok) out = im.p.objects;
    if (why) *why = w.empty() && !ok ? "cannot read " + expr : w;
    return ok;
}

// always_redraw(lambda: VGroup(*[Dot(...) for k in range(int(t.get_value()))])): how many there are is only known at the frame.
// `live` puts the values of the scene into the list (and the condition); the items still read theirs.
std::string unroll_comprehensions(const std::string& text, const std::function<std::string(const std::string&)>& live) {
    Importer im;
    im.notes = nullptr;
    im.live_ = live;
    std::string s = im.expand(text);
    // *([a, b] if c else []): the items of the list that counts now
    for (size_t at = s.find("*(["); at != std::string::npos; at = s.find("*([", at)) {
        const size_t close = match_bracket(s, at + 1);
        const std::string inner = close == std::string::npos ? "" : s.substr(at + 2, close - at - 2);
        const size_t iff = Importer::top_level_word(inner, " if "), els = iff == std::string::npos ? iff : Importer::top_level_word(inner, " else ", iff);
        double yes = 0;
        if (els == std::string::npos || !number_of(live(inner.substr(iff + 4, els - iff - 4)), yes)) { at += 2; continue; }
        std::string list = trim(yes != 0 ? inner.substr(0, iff) : inner.substr(els + 6));
        list = list.size() >= 2 ? trim(list.substr(1, list.size() - 2)) : "";
        size_t from = at, to = close + 1;
        if (list.empty()) {  // nothing: its comma goes too
            const size_t before = s.find_last_not_of(' ', at - 1), after = s.find_first_not_of(' ', to);
            if (after != std::string::npos && s[after] == ',') to = after + 1;
            else if (at > 0 && s[before] == ',') from = before;
        }
        s = s.substr(0, from) + list + s.substr(to);
        at = from;
    }
    return s;
}

// always_redraw(lambda: Square() if t.get_value() < 1 else VGroup(Dot() if a else Circle())): the ones that count now
std::string pick_branches(const std::string& text) {
    if (text.find(" if ") == std::string::npos) return text;
    Importer im;
    im.notes = nullptr;
    std::string s = trim(text);
    for (std::string was; was != s;) {
        was = s;
        s = trim(im.choose(s));
        while (Importer::whole_bracket(s, '(') && Importer::top_level_word(s.substr(1, s.size() - 2), ",") == std::string::npos) s = trim(s.substr(1, s.size() - 2));
    }
    return s;
}

bool python_string(const std::string& text, std::string& out) {
    ParamDef d;
    d.kind = PK::String;
    json j;
    if (!to_param_json(d, text, j) || !j.is_string()) return false;
    out = j.get<std::string>();
    return true;
}

bool python_value(const std::string& text, bool vector, json& out) {
    ParamDef d;
    d.kind = vector ? PK::Vec3 : PK::Float;
    return to_param_json(d, text, out) && !out.is_null();
}

bool animation_from_python(const std::string& expr, AnimEntry& out, std::string* why) {
    Importer im;
    im.notes = nullptr;
    im.hoist_anims_ = false;
    struct Quiet {  // (the objects of the script are not known here: nothing it misses is a typo)
        std::vector<std::string>* out = t_diag.out;
        Quiet() { t_diag.out = nullptr; }
        ~Quiet() { t_diag.out = out; }
    } quiet;
    std::string w;
    const bool ok = im.animation(trim(expr), out, w);
    if (why) *why = w;
    return ok;
}

// '''several
// lines''' -> "several\nlines", followed by as many line breaks as it had, so that the line numbers stay right.
static std::string join_triple_quoted(const std::string& code) {
    std::string out;
    for (size_t i = 0; i < code.size();) {
        char c = code[i];
        if (c == '#') { size_t e = code.find('\n', i); if (e == std::string::npos) e = code.size(); out += code.substr(i, e - i); i = e; continue; }
        if (c != '"' && c != '\'') { out += c; ++i; continue; }
        size_t e = skip_string(code, i);
        std::string lit = code.substr(i, e - i);
        bool triple = lit.size() >= 6 && lit.compare(0, 3, std::string(3, c)) == 0;
        if (!triple || lit.find('\n') == std::string::npos) { out += lit; i = e; continue; }
        std::string text = "\"";
        size_t breaks = 0;
        for (size_t k = 3; k + 3 < lit.size(); ++k) {
            char ch = lit[k];
            if (ch == '\r') continue;
            if (ch == '\n') { text += "\\n"; ++breaks; }
            else if (ch == '"') text += "\\\"";
            else if (ch == '\\' && k + 4 < lit.size()) { text += ch; text += lit[++k]; }
            else text += ch;
        }
        out += text + "\"" + std::string(breaks, '\n');
        i = e;
    }
    return out;
}

ImportProgress::ImportProgress(std::function<void(int, int)> f) : prev(std::move(t_progress)) { t_progress = std::move(f); }
ImportProgress::~ImportProgress() { t_progress = std::move(prev); }

bool Project::from_python(const std::string& source, Project& out, std::vector<std::string>* notes, std::string* err,
                          std::vector<std::string>* issues) {
    stack_used();  // measured from here
    t_progress_lines = (int)std::count(source.begin(), source.end(), '\n') + 1;
    t_progress_furthest = 0;
    t_var_at = 0;
    Importer im;
    im.notes = notes;
    static const std::regex moves(R"((\w+)\s*\.\s*(remove|insert|add_to_back|pop|sort|shuffle|invert)\s*\()");
    for (std::sregex_iterator m(source.begin(), source.end(), moves), end; m != end; ++m) im.members_move_ |= (*m)[1] != "self";
    t_templates.clear();
    t_palette_names.clear();
    t_palette_ns_alias.clear();
    t_palette_star.clear();
    t_default_template.clear();
    t_class_defaults.clear();
    struct Scope {  // route issue() to this call's list
        explicit Scope(std::vector<std::string>* o) { t_diag.out = o; t_diag.line = 0; }
        ~Scope() { t_diag.out = nullptr; }
    } scope(issues);
    ImportHooks hooks;
    hooks.is_object = [&im](const std::string& id) { return im.obj(id) != nullptr; };
    hooks.object_type = [&im](const std::string& id) { return im.object_type_of(id); };
    hooks.inline_object = [&im](const std::string& expr, std::string& id) { return im.inline_object(expr, id); };
    struct HookScope {
        ImportHooks* prev;
        explicit HookScope(ImportHooks* h) : prev(t_hooks) { t_hooks = h; }
        ~HookScope() { t_hooks = prev; }
    } hook_scope(&hooks);
    int line_no = 0;
    std::string decorator;  // @override_animate(grow), for the def after it
    std::vector<Importer::SrcLine> body;  // the statements of construct()
    std::vector<Importer::SrcLine> outside;  // a function or a constant defined outside the class
    bool in_construct = false, found_construct = false;
    int def_indent = -1, body_indent = -1;
    // every class of the file: its base and its methods (construct of the scene class is read as before)
    struct ScanClass { std::string base; std::map<std::string, std::vector<Importer::SrcLine>> methods; };
    std::map<std::string, ScanClass> scanned;
    std::vector<std::string> class_order;
    std::string cls, scene_cls;
    std::vector<Importer::SrcLine>* method = nullptr;
    int method_indent = -1;
    std::vector<std::pair<std::string, int>> unread;  // statements of the module that are not read here
    auto flush_outside = [&] {  // a function defined outside the scene class
        if (outside.size() >= 2 && !im.simple_def(outside, 0, outside.size())) im.full_def(outside, 0, outside.size());
        outside.clear();
    };

    const std::string code = join_triple_quoted(source);
    if (code.find("\n    @override_animation(") != std::string::npos)  // (a note: the script is then run, py_run.cpp, which knows it)
        im.note("a class of the script replaces an animation (@override_animation): the animation of Manim is used");
    std::istringstream in(code);
    std::string physical;
    std::deque<std::string> pending;  // the later statements of a line with ';'
    for (;;) {
        bool from_pending = !pending.empty();
        if (from_pending) { physical = pending.front(); pending.pop_front(); }
        else if (!std::getline(in, physical)) break;
        if (!physical.empty() && physical.back() == '\r') physical.pop_back();
        t_diag.line = from_pending ? line_no : ++line_no;
        // join lines until the brackets are balanced
        std::string text = physical, logical = strip_comment(physical);
        while (bracket_balance(logical) > 0 && std::getline(in, physical)) {
            ++line_no;
            if (!physical.empty() && physical.back() == '\r') physical.pop_back();
            text += "\n" + physical;
            std::string more = trim(strip_comment(physical));
            if (!more.empty()) logical += (more[0] == '.' ? "" : " ") + more;
        }
        int indent = 0;
        while (indent < (int)text.size() && (text[indent] == ' ' || text[indent] == '\t')) ++indent;
        {   // if n == 0: return p -> the block it is
            const std::string t = trim(logical);
            size_t colon = std::string::npos;
            for (auto word : {"if ", "elif ", "else:", "else :", "for ", "while "}) if (starts_with(t, word)) colon = Importer::top_level_word(t, ":");
            if (colon != std::string::npos && colon + 1 < t.size() && t.substr(0, colon).find("lambda") == std::string::npos && t[colon + 1] != '=') {
                pending.push_front(text.substr(0, indent) + "    " + trim(t.substr(colon + 1)));
                text = logical = text.substr(0, indent) + t.substr(0, colon + 1);
            }
            auto pieces = split_semicolons(logical);
            if (pieces.size() > 1) {
                std::string pad = text.substr(0, indent);
                for (size_t k = 1; k < pieces.size(); ++k) pending.push_back(pad + trim(pieces[k]));
                text = pad + trim(pieces[0]);
                logical = text;
            }
        }
        std::string line = trim(logical);
        std::string full = trim(text);
        if (full.empty()) continue;

        if (in_construct && indent <= def_indent && !line.empty()) in_construct = false;  // left the method
        if (!in_construct && !line.empty()) {
            if (indent == 0) {
                method = nullptr;
                method_indent = -1;
                cls.clear();
                if (starts_with(line, "class ")) {
                    size_t e = 6;
                    while (e < line.size() && is_ident_char(line[e])) ++e;
                    cls = line.substr(6, e - 6);
                    size_t open = line.find('(', e), close = line.find_first_of(",)", open == std::string::npos ? e : open);
                    scanned[cls].base = open == std::string::npos || close == std::string::npos ? "" : trim(line.substr(open + 1, close - open - 1));
                    class_order.push_back(cls);
                }
            } else if (!cls.empty()) {
                Importer::SrcLine s;
                s.rel = s.line = line; s.indent = indent; s.no = line_no;
                if (starts_with(line, "@override_animate(")) decorator = line;
                if (starts_with(line, "def ") && (method_indent < 0 || indent <= method_indent)) {
                    method_indent = indent;
                    size_t e = 4;
                    while (e < line.size() && is_ident_char(line[e])) ++e;
                    std::string name = line.substr(4, e - 4);
                    if (name == "construct" && scene_cls.empty()) { scene_cls = cls; method = nullptr; }
                    else { method = &scanned[cls].methods[name]; method->clear(); if (!decorator.empty()) s.rel = decorator; method->push_back(s); }
                    decorator.clear();
                } else if (method && indent > method_indent) method->push_back(s);
                else if (indent <= method_indent) method = nullptr;
            }
        }
        if (!in_construct && indent == 0 && !line.empty() && !starts_with(line, "def ")) flush_outside();
        if (starts_with(line, "from manim.utils.color") || starts_with(line, "from manim.utils import color")) {
            size_t imp = line.find(" import ");
            std::string mod = trim(line.substr(5, imp == std::string::npos ? std::string::npos : imp - 5)), names = imp == std::string::npos ? "" : line.substr(imp + 8);
            std::string ns = mod.find("color.") != std::string::npos ? mod.substr(mod.rfind('.') + 1) : "";
            names.erase(std::remove(names.begin(), names.end(), '('), names.end());
            names.erase(std::remove(names.begin(), names.end(), ')'), names.end());
            for (auto& item : split_args(names)) {
                std::string it = trim(item), local = it, orig = it;
                size_t as = it.find(" as ");
                if (as != std::string::npos) { orig = trim(it.substr(0, as)); local = trim(it.substr(as + 4)); }
                if (ns.empty()) { if (is_color_palette(orig)) t_palette_ns_alias[local] = orig; }  // from manim.utils.color import XKCD as X
                else if (orig == "*") { if (is_color_palette(ns)) t_palette_star.push_back(ns); }
                else if (is_color_palette(ns)) t_palette_names[local] = {ns, orig};
            }
        }
        if (!in_construct && line.find("config") != std::string::npos) {
            if (starts_with(line, "config[")) {  // config["frame_width"] = 20
                size_t q = line.size() > 7 && (line[7] == '"' || line[7] == '\'') ? skip_string(line, 7) : std::string::npos;
                if (q != std::string::npos && q < line.size() && line[q] == ']') line = "config." + line.substr(8, q - 9) + line.substr(q + 1);
            }
            if (starts_with(line, "config.update(") && line.back() == ')') {  // config.update({"frame_width": 20, ...})
                std::string given = trim(line.substr(14, line.size() - 15));
                if (given.size() > 2 && given[0] == '{' && match_bracket(given, 0) == given.size() - 1) {
                    for (auto& item : split_args(given.substr(1, given.size() - 2))) {
                        const size_t colon = im.top_level_word(item, ":");
                        const std::string k = colon == std::string::npos ? "" : trim(item.substr(0, colon));
                        if (k.size() > 2 && (k[0] == '"' || k[0] == '\''))
                            pending.push_back(text.substr(0, indent) + "config." + k.substr(1, k.size() - 2) + " = " + trim(item.substr(colon + 1)));
                    }
                    continue;
                }
            }
            if (indent == 0 && starts_with(line, "config")) {  // several settings at once: config.pixel_width, config.pixel_height = 300, 200
                const size_t eq = line.find(" = ");
                auto names = eq == std::string::npos ? std::vector<std::string>() : split_args(line.substr(0, eq)), values = eq == std::string::npos ? names : split_args(line.substr(eq + 3));
                if (names.size() > 1 && names.size() == values.size()) {
                    for (size_t k = 0; k < names.size(); ++k) pending.push_back(trim(names[k]) + " = " + trim(values[k]));
                    continue;
                }
            }
            line = im.config_values(line);
        }
        if (!in_construct) {
            if (starts_with(line, "config[")) {  // config["frame_rate"] = 30
                static const std::regex item("^config\\[[\"']([a-z_]+)[\"']\\]\\s*(=[^=].*)$");
                line = std::regex_replace(line, item, "config.$1 $2");
            }
            if (starts_with(line, "config.update(")) unread.push_back({line, line_no});
            if (starts_with(line, "from manimlib") || starts_with(line, "import manimlib")) {
                im.gl = true;
                im.note("a ManimGL script (manimlib): read as Manim Community, where ShowCreation is Create, Tex is MathTex, TexText is Tex");
            }
            const bool in_function = indent > 0 && (cls.empty() || method);  // of another scene, or a function: not run for this one
            if (indent == 0 && line.find(".set_default(") != std::string::npos) im.set_default_statement(line);
            if (starts_with(line, "config.") && !in_function) {
                size_t eq = line.find('=');
                Value v = eq == std::string::npos ? Value() : eval(im.subst(trim(line.substr(eq + 1))));
                if (double n; eq != std::string::npos && v.kind == Value::Fail && number_of(im.subst(trim(line.substr(eq + 1))), n)) { v.kind = Value::Num; v.n = n; }
                std::string key = trim(line.substr(7, eq == std::string::npos ? std::string::npos : eq - 7));
                if (v.kind == Value::Num) {
                    if (key == "pixel_width") im.p.pixel_width = (int)std::lround(v.n);
                    else if (key == "pixel_height") im.p.pixel_height = (int)std::lround(v.n);
                    else if (key == "frame_rate") im.p.fps = std::max(1, (int)std::lround(v.n));
                    else if (key == "frame_width" && v.n > 0) im.p.frame_width = v.n;
                    else if (key == "frame_height" && v.n > 0) im.p.frame_height = v.n;
                    else if (key == "frame_x_radius" && v.n > 0) im.p.frame_width = 2 * v.n;  // (the setters of _config/utils.py)
                    else if (key == "frame_y_radius" && v.n > 0) im.p.frame_height = 2 * v.n;
                    else if (key == "background_opacity") im.p.background_opacity = std::clamp(v.n, 0.0, 1.0);
                } else if (key == "frame_size") {  // (width, height) in pixels
                    auto wh = split_args(trim(line.substr(eq + 1)).size() > 2 ? trim(line.substr(eq + 1)).substr(1, trim(line.substr(eq + 1)).size() - 2) : "");
                    double pw, ph;
                    if (wh.size() == 2 && number_of(wh[0], pw) && number_of(wh[1], ph) && pw >= 1 && ph >= 1) { im.p.pixel_width = (int)pw; im.p.pixel_height = (int)ph; }
                } else if (key == "quality" && v.kind == Value::Str) {  // constants.py QUALITIES
                    static const std::map<std::string, std::vector<int>> sizes = {
                        {"fourk_quality", {3840, 2160, 60}}, {"production_quality", {2560, 1440, 60}}, {"high_quality", {1920, 1080, 60}},
                        {"medium_quality", {1280, 720, 30}}, {"low_quality", {854, 480, 15}}, {"example_quality", {854, 480, 30}}};
                    auto q = sizes.find(v.s);
                    if (q != sizes.end()) { im.p.pixel_width = q->second[0]; im.p.pixel_height = q->second[1]; im.p.fps = q->second[2]; }
                } else if (key == "transparent" && v.kind == Value::Bool) {
                    if (v.b) im.p.background_opacity = 0;
                } else if (key == "background_color") {
                    std::string c = color_value(v);
                    if (Color cc; c.empty() && color_text(line.substr(eq + 1), cc)) c = cc.to_hex_nearest();
                    if (!c.empty()) im.p.background = im.p.config_background = c;  // the camera is made after this line and takes it too
                    else im.note("config.background_color is not a plain colour: the background stays black");
                }
                static const std::vector<std::string> keys = {
                    "pixel_width", "pixel_height", "frame_rate", "frame_width", "frame_height", "background_color", "background_opacity",
                    "frame_x_radius", "frame_y_radius", "frame_size", "media_dir", "quality", "verbosity", "disable_caching", "preview", "renderer", "format", "transparent"};
                std::string c = closest(key, keys);
                if (!c.empty() && c != key) issue("config has no setting '" + key + "'. Did you mean '" + c + "'?");
            } else if (starts_with(line, "class ") && !found_construct) {
                size_t e = 6;
                while (e < line.size() && is_ident_char(line[e])) ++e;
                im.p.scene_name = line.substr(6, e - 6);
                im.p.three_d = line.find("ThreeDScene", e) != std::string::npos;
                im.p.special_3d = line.find("SpecialThreeDScene", e) != std::string::npos;
                for (const char* base : {"LinearTransformationScene", "VectorScene"})  // their setup() and helpers (apply_matrix, add_vector...) are not ported
                    if (line.find(std::string("(") + base + ")", e) != std::string::npos || line.find(std::string("(") + base + ",", e) != std::string::npos) {
                        im.p.scene_base = base;
                        im.note(std::string("the scene class is ") + base + ": its setup (the plane and the basis vectors) and its methods (apply_matrix, add_vector, ...) are not available in the C++ engine; the preview shows only what the script itself builds, and the export keeps the base class");
                        break;
                    }
            } else if (starts_with(line, "def construct") && !found_construct) {
                in_construct = found_construct = true;
                def_indent = indent;
                body_indent = -1;
            } else if (!line.empty() && !starts_with(line, "from ") && !starts_with(line, "import ")) {
                // R = 2 and def f(x): return ... outside the scene, before or after it: known to the statements of construct(),
                // which runs when the whole file was read
                Importer::SrcLine s;
                s.rel = s.line = line; s.indent = indent; s.no = line_no;
                if (indent == 0) flush_outside();
                if (indent == 0 && im.set_default_statement(line)) continue;
                if (indent == 0 && starts_with(line, "def ") && line.back() == ':') outside = {s};
                else if (!outside.empty() && indent > 0) outside.push_back(s);
                else {
                    size_t eq = line.find('=');
                    double n;
                    Vec3 v;
                    std::string name = eq == std::string::npos ? "" : trim(line.substr(0, eq)), value = eq == std::string::npos ? "" : trim(line.substr(eq + 1));
                    if (indent == 0 && is_valid_identifier(name) &&
                        (number_of(value, n) || vector_of(value, v) || !color_value(eval(value)).empty() || Importer::is_list(value)))
                        im.set_var(name, value);
                    else if (size_t colon = value.find(':'); indent == 0 && is_valid_identifier(name) && starts_with(value, "lambda ") && value.find('=') > colon) {
                        s.line = "def " + name + "(" + trim(value.substr(7, colon - 7)) + "):";  // F = lambda p: ...: a function
                        outside = {s};
                        s.line = "return " + trim(value.substr(colon + 1));
                        s.indent = 4;
                        outside.push_back(s);
                        flush_outside();
                    }
                    else if (indent == 0) unread.push_back({line, line_no});
                }
            }
            continue;
        }
        if (body_indent < 0) body_indent = indent;
        if (line.find("config") != std::string::npos) line = im.config_values(line, false);  // (also in the conditions of blocks)
        if (line.empty()) {  // a comment line: label for the next step
            Importer::SrcLine c;
            c.comment = true;
            c.line = trim(full.substr(1));
            c.indent = indent;
            c.no = t_diag.line;
            body.push_back(c);
            continue;
        }
        // Code steps keep their text relative to the body's indentation.
        std::string rel;
        {
            std::istringstream ls(text);
            std::string l;
            bool first = true;
            while (std::getline(ls, l)) {
                size_t cut = 0;
                while (cut < l.size() && (int)cut < body_indent && (l[cut] == ' ' || l[cut] == '\t')) ++cut;
                rel += (first ? "" : "\n") + l.substr(cut);
                first = false;
            }
        }
        Importer::SrcLine s;
        s.rel = rel; s.line = line; s.indent = indent; s.no = t_diag.line;
        body.push_back(s);
    }
    if (!found_construct) {
        if (err)
            *err = code.find("def ") != std::string::npos || code.find("class ") != std::string::npos
                       ? "this file has no scene: it defines functions or classes, but no class with 'def construct(self):'. "
                         "Paste the file that contains the Scene class (helpers can go above it in the same text)."
                       : "no 'def construct(self):' found";
        return false;
    }
    flush_outside();
    // W, H = 3, 2; if ...; config.update(...): when the scene can see the difference, the script is one for the runner
    for (auto& [line, no] : unread) {
        static const std::regex harmless("^(\"|'|r\"|@|class |if __name__|print\\(|import |from |pass$|(np|numpy)\\.(set_printoptions|seterr)\\(|warnings\\.|logging\\.|sys\\.|os\\.|matplotlib\\.|plt\\.)");
        if (std::regex_search(line, harmless)) continue;
        bool matters = true;
        size_t eq = Importer::top_level_word(line, "=");
        if (eq != std::string::npos && line.find_first_of("[.") >= eq) {  // names nobody uses
            matters = false;
            static const std::regex word("[A-Za-z_][A-Za-z_0-9]*");
            const std::string left = line.substr(0, line.find(':') < eq ? line.find(':') : eq);
            for (std::sregex_iterator it(left.begin(), left.end(), word), end; it != end; ++it) {
                const std::regex whole("\\b" + it->str() + "\\b");
                matters |= std::distance(std::sregex_iterator(code.begin(), code.end(), whole), std::sregex_iterator()) > 1;
            }
        }
        if (matters) im.note("kept as Python: " + line.substr(0, 70) + "   (line " + std::to_string(no) + ", outside the scene)");
    }
    {   // the helper methods of the scene class (and of the classes it extends) are functions: self.make_title(...);
        // every other class is a mobject of the script
        std::set<std::string> scene_classes;
        for (std::string c = scene_cls; !c.empty() && scanned.count(c) && !scene_classes.count(c); c = scanned[c].base) scene_classes.insert(c);
        {   // ZoomedScene.__init__(self, zoom_factor=...): only the scene's own __init__ (and those of its base classes, the base first)
            std::vector<std::string> chain;
            for (std::string c = scene_cls; !c.empty() && scanned.count(c) && std::find(chain.begin(), chain.end(), c) == chain.end(); c = scanned[c].base) chain.push_back(c);
            for (size_t k = chain.size(); k-- > 0;) {
                auto it = scanned[chain[k]].methods.find("__init__");
                if (it == scanned[chain[k]].methods.end()) continue;
                for (auto& l : it->second) if (l.line.find("__init__(") != std::string::npos && !starts_with(l.line, "def ")) im.read_zoom_config(l.line);
            }
        }
        for (auto& c : class_order) {
            auto& sc = scanned[c];
            if (scene_classes.count(c)) {
                for (auto& [name, lines] : sc.methods)
                    if (lines.size() >= 2 && !im.vars.count(name) && !im.simple_def(lines, 0, lines.size())) im.full_def(lines, 0, lines.size());
            } else if (!sc.base.empty() && sc.base.find("Scene") == std::string::npos && !sc.methods.count("construct") &&
                       !sc.methods.count("another_scene_construct"))
                im.define_class(c, sc.base, sc.methods);
        }
    }
    im.body_indent = std::max(0, body_indent);
    {   // Scene.render: __init__() and setup() of the scene class come before construct(), tear_down() after it. super().setup() is the
        // one of the base class when the script has it, else nothing that has to be written down here.
        std::function<std::vector<Importer::SrcLine>(std::string, const std::string&, int)> statements = [&](std::string c, const std::string& name, int depth) {
            std::vector<Importer::SrcLine> out;
            for (std::set<std::string> seen; scanned.count(c) && seen.insert(c).second && !scanned[c].methods.count(name);) c = scanned[c].base;
            auto known = scanned.find(c);
            if (known == scanned.end() || !known->second.methods.count(name) || depth > 8) return out;
            auto& lines = known->second.methods[name];
            int first = -1;
            const size_t open = lines[0].line.find('('), close = open == std::string::npos ? open : match_bracket(lines[0].line, open);
            if (close != std::string::npos)
                for (auto& a : split_args(lines[0].line.substr(open + 1, close - open - 1))) {  // def __init__(self, n=3, **kwargs)
                    std::string k, v;
                    if (!split_keyword(a, k, v)) continue;
                    Importer::SrcLine s = lines[0];
                    s.line = s.rel = trim(k.substr(0, k.find(':'))) + " = " + v; s.indent = im.body_indent;
                    out.push_back(s);
                }
            for (size_t k = 1; k < lines.size(); ++k) {
                Importer::SrcLine s = lines[k];
                if (first < 0) first = s.indent;
                s.indent += im.body_indent - first;
                const size_t call = s.line.find("." + name + "(");
                std::string from = call == std::string::npos ? "" : trim(s.line.substr(0, call));
                if (from.compare(0, 6, "super(") == 0) from = known->second.base;
                else if (from == "self" || (from != known->second.base && from.find("Scene") == std::string::npos)) from.clear();
                if (!from.empty()) { for (auto& l : statements(from, name, depth + 1)) out.push_back(l); continue; }
                if (s.line[0] == '"' || s.line[0] == '\'' || s.line == "pass") continue;  // its doc string
                out.push_back(s);
            }
            return out;
        };
        std::string root = scene_cls;
        bool own_camera = false;  // super().__init__(camera_class=...)
        for (std::set<std::string> seen; scanned.count(root) && seen.insert(root).second; root = scanned[root].base)
            if (auto init = scanned[root].methods.find("__init__"); init != scanned[root].methods.end())
                for (auto& l : init->second) own_camera |= l.line.find("camera_class") != std::string::npos;
        im.plain_camera_ = root == "Scene" && !own_camera;
        auto before = statements(scene_cls, "__init__", 0);
        for (auto& l : statements(scene_cls, "setup", 0)) before.push_back(l);
        body.insert(body.begin(), before.begin(), before.end());
        for (auto& l : statements(scene_cls, "tear_down", 0)) body.push_back(l);
    }
    im.nested_classes(body);
    im.hold_state(body);
    im.run(body, 0, body.size());
    im.values_used_later();
    // color=getattr(Colors, name.upper()): not a value yet. The note makes a run of the script work it out (py_run.cpp)
    for (auto& o : im.p.objects)
        for (auto& [k, v] : o.params.items())
            if (v.is_string() && (starts_with(v.get<std::string>(), "getattr(") || v.get<std::string>().find("=getattr(") != std::string::npos)) { im.note(o.id + ": " + k + "=" + v.get<std::string>() + " cannot be read"); break; }
    // Manim's camera is frame_width wide and frame_width / aspect high, where the config frame is 8 x 14.22 unless the script says
    // otherwise (it is not recomputed when pixel_width / pixel_height are set): a portrait or square script needs that written down.
    if (im.p.frame_width <= 0 && im.p.frame_height <= 0 && im.p.pixel_width * 9 != im.p.pixel_height * 16)
        im.p.frame_width = 8.0 * 16.0 / 9.0;
    // A lone self.wait() that carries the exporter's marker comment is what it writes for an empty timeline (a script that
    // says self.wait() itself keeps its 1 s).
    if (im.p.steps.size() == 1 && im.p.steps[0].kind == StepKind::Wait && im.p.steps[0].duration == 1.0 &&
        code.find("self.wait()  # manimcpp: empty timeline") != std::string::npos &&
        im.p.steps[0].label.empty())
        im.p.steps.clear();
    for (auto& [name, v] : im.vars)
        if (!v.is_lambda && !v.is_function && v.text != name && v.text.find_first_of(".[") != std::string::npos) im.p.aliases[name] = v.text;
    out = im.p;
    std::vector<size_t> failed;
    resolve_stop_conditions(out, &failed);
    for (size_t i : failed) if (notes) notes->push_back("step " + std::to_string(i + 1) + ": the stop_condition cannot be evaluated here: the wait lasts its full " + number_text(out.steps[i].duration) + " s");
    return true;
}

// Calls f(class name, position of "def construct") for every construct() method of the script.
static void each_construct(const std::string& code, const std::function<void(const std::string&, size_t)>& f) {
    std::string cls;
    for (size_t at = 0; at < code.size();) {
        size_t end = code.find('\n', at);
        if (end == std::string::npos) end = code.size();
        size_t i = at;
        while (i < end && (code[i] == ' ' || code[i] == '\t')) ++i;
        if (i < end && code[i] != '#' && code[i] != '\r') {
            if (i == at) {
                cls.clear();
                if (code.compare(i, 6, "class ") == 0) {
                    size_t e = i + 6;
                    while (e < end && is_ident_char(code[e])) ++e;
                    cls = code.substr(i + 6, e - i - 6);
                }
            } else if (!cls.empty() && code.compare(i, 13, "def construct") == 0 && i + 13 < end && (code[i + 13] == '(' || code[i + 13] == ' '))
                f(cls, i);
        }
        at = end + 1;
    }
}
std::vector<std::string> python_scenes(const std::string& code) {
    std::vector<std::string> out;
    each_construct(code, [&](const std::string& cls, size_t) { if (std::find(out.begin(), out.end(), cls) == out.end()) out.push_back(cls); });
    return out;
}
std::string select_python_scene(const std::string& code, const std::string& scene) {
    std::vector<size_t> others;
    bool found = false;
    each_construct(code, [&](const std::string& cls, size_t at) { if (cls == scene) found = true; else others.push_back(at); });
    if (!found) return code;
    std::string out = code;
    for (size_t k = others.size(); k-- > 0;) out.replace(others[k], 13, "def another_scene_construct");
    return out;
}

// ====================================================================== code completion
namespace {

using Completions = std::vector<PyCompletion>;

void add(Completions& out, const std::string& label, const std::string& insert, const std::string& detail) {
    for (auto& c : out) if (c.label == label) return;
    out.push_back({label, insert, detail});
}

void add_colors(Completions& out) {
    for (auto& [name, hex] : named_colors()) add(out, name, name, "colour " + hex);
}
void add_rate_functions(Completions& out) {
    for (auto& n : rate_func_names()) add(out, n, "rate_functions." + n, "rate function");
}
void add_directions(Completions& out) {
    for (auto n : {"ORIGIN", "UP", "DOWN", "LEFT", "RIGHT", "UL", "UR", "DL", "DR", "IN", "OUT"}) add(out, n, n, "direction");
}
void add_numbers(Completions& out) {
    for (auto n : {"PI", "TAU", "DEGREES"}) add(out, n, n, "constant");
}
void add_objects(Completions& out, const Project& p, const std::string& suffix = "") {
    for (auto& o : p.objects) add(out, o.id, o.id + suffix, "object (" + o.type + ")");
}
void add_mobject_classes(Completions& out) {
    for (auto& m : Registry::get().mobjects()) add(out, m.name, m.name + "(", m.native ? "mobject" : "mobject (Python Manim only)");
}
void add_animation_classes(Completions& out) {
    for (auto& a : Registry::get().animations())
        if (a.animate_method.empty()) add(out, a.name, a.name + "(", a.native ? "animation" : "animation (Python Manim only)");
}

// Values that fit a parameter of this kind.
void add_values(Completions& out, PK kind, bool angle, const std::vector<std::string>& options, const Project& p) {
    switch (kind) {
        case PK::Color: add_colors(out); break;
        case PK::RateFunc: add_rate_functions(out); break;
        case PK::Vec3: case PK::PointList: add_directions(out); break;
        case PK::Bool: add(out, "True", "True", "bool"); add(out, "False", "False", "bool"); break;
        case PK::Mobject: case PK::MobjectList: add_objects(out, p); break;
        case PK::Enum: for (auto& o : options) add(out, o, "\"" + o + "\"", "option"); break;
        case PK::Float: if (angle) add_numbers(out); break;
        default: break;
    }
}

// "name=" entries for every parameter of a class: the editor's own first, then the ones Manim
// inherits from the base classes.
void add_parameters(Completions& out, const std::string& cls, bool animation, const std::vector<ParamDef>& defs,
                    const std::set<std::string>& used) {
    auto& api = manim_api();
    auto& table = animation ? api.animations : api.mobjects;
    for (auto& d : defs) {
        if (d.post || d.name == "extra_kwargs" || d.variadic || used.count(d.name)) continue;
        std::string detail = pk_name(d.kind);
        if (!d.def.is_null()) detail += " = " + py_value(d, d.def);
        add(out, d.name + "=", d.name + "=", detail);
    }
    std::string cur = cls;
    for (int depth = 0; depth < 16 && api.loaded; ++depth) {
        auto it = table.find(cur);
        if (it == table.end()) break;
        bool forwards = false;
        for (auto& ap : it->second.params) {
            if (ap.kind == "kwargs") { forwards = true; continue; }
            if (ap.variadic || used.count(ap.name)) continue;
            add(out, ap.name + "=", ap.name + "=",
                ap.kind + (ap.has_default ? " = " + ap.default_repr : "") + (cur == cls ? "" : "  (" + cur + ")"));
        }
        if (!forwards || it->second.bases.empty()) break;
        cur = it->second.bases[0];
    }
}

// Kind of a named parameter, from the editor's schema or from the Manim API.
bool parameter_kind(const std::string& cls, bool animation, const std::vector<ParamDef>& defs, const std::string& name,
                    PK& kind, bool& angle, std::vector<std::string>& options) {
    for (auto& d : defs)
        if (d.name == name) { kind = d.kind; angle = d.angle; options = d.options; return true; }
    auto& api = manim_api();
    auto& table = animation ? api.animations : api.mobjects;
    std::string cur = cls;
    for (int depth = 0; depth < 16; ++depth) {
        auto it = table.find(cur);
        if (it == table.end()) return false;
        if (auto* ap = it->second.param(name)) {
            kind = pk_from_api_kind(ap->kind);
            angle = name.find("angle") != std::string::npos;
            return true;
        }
        if (it->second.bases.empty()) return false;
        cur = it->second.bases[0];
    }
    return false;
}

struct CallContext {
    bool in_call = false;
    std::string callee;        // dotted name before the innermost open '('
    std::string segment;       // text of the current argument, up to the word being typed
    int index = 0;             // number of arguments before it
    std::set<std::string> used_keywords;
};

// Finds the innermost unclosed '(' before `upto` and describes the argument being typed.
CallContext call_context(const std::string& code, size_t upto, bool& in_string_or_comment) {
    std::vector<size_t> open;  // positions of unclosed brackets
    in_string_or_comment = false;
    for (size_t i = 0; i < upto;) {
        char c = code[i];
        if (c == '#') {
            size_t e = code.find('\n', i);
            if (e == std::string::npos || e >= upto) { in_string_or_comment = true; break; }
            i = e;
            continue;
        }
        if (c == '"' || c == '\'') {
            size_t e = skip_string(code, i);
            if (e > upto || (e == code.size() && (e < 2 || code[e - 1] != c))) { in_string_or_comment = true; break; }
            i = e;
            continue;
        }
        if (c == '(' || c == '[' || c == '{') open.push_back(i);
        else if ((c == ')' || c == ']' || c == '}') && !open.empty()) open.pop_back();
        else if (c == '\n' && !open.empty()) {
            // a statement cannot continue past a line that starts a new one: drop stale brackets
            size_t n = i + 1;
            while (n < upto && (code[n] == ' ' || code[n] == '\t')) ++n;
            if (code.compare(n, 5, "self.") == 0 || code.compare(n, 4, "def ") == 0 || code.compare(n, 6, "class ") == 0) open.clear();
        }
        ++i;
    }
    CallContext cx;
    if (in_string_or_comment || open.empty() || code[open.back()] != '(') return cx;
    size_t lp = open.back(), b = lp;
    while (b > 0 && (is_ident_char(code[b - 1]) || code[b - 1] == '.')) --b;
    cx.callee = code.substr(b, lp - b);
    // `x.animate(run_time=2).shift(` -> treat as x.animate.shift
    if (!cx.callee.empty() && cx.callee[0] == '.' && b > 0 && code[b - 1] == ')') {
        size_t depth = 0, k = b - 1;
        for (;; --k) {
            if (code[k] == ')') ++depth;
            else if (code[k] == '(' && --depth == 0) break;
            if (k == 0) break;
        }
        size_t b2 = k;
        while (b2 > 0 && (is_ident_char(code[b2 - 1]) || code[b2 - 1] == '.')) --b2;
        cx.callee = code.substr(b2, k - b2) + cx.callee;
    }
    cx.in_call = true;
    std::string inside = code.substr(lp + 1, upto - lp - 1);
    auto args = split_args(inside);
    std::string t = trim(inside);
    bool fresh = t.empty() || t.back() == ',';  // nothing typed for the current argument yet
    if (!fresh && !args.empty()) { cx.segment = args.back(); args.pop_back(); }
    cx.index = (int)args.size();
    for (auto& a : args) {
        std::string k, v;
        if (split_keyword(a, k, v)) { cx.used_keywords.insert(k); --cx.index; }
    }
    cx.index = std::max(0, cx.index);
    return cx;
}

}  // namespace

std::vector<PyCompletion> python_completions(const std::string& code, size_t cursor, size_t* replace_from, bool force) {
    cursor = std::min(cursor, code.size());
    size_t start = cursor;
    while (start > 0 && is_ident_char(code[start - 1])) --start;
    if (replace_from) *replace_from = start;
    std::string prefix = code.substr(start, cursor - start);
    if (!prefix.empty() && std::isdigit((unsigned char)prefix[0])) return {};  // a number

    Project proj;  // the objects defined so far
    Project::from_python(code, proj);

    auto& reg = Registry::get();
    Completions all;
    bool needs_prefix = false;  // generic positions only answer once something is typed

    bool skip = false;
    CallContext cx = call_context(code, start, skip);
    if (skip) return {};

    if (start > 0 && code[start - 1] == '.') {
        // ---- attribute of something: self. / obj. / obj.animate. / rate_functions. / config.
        size_t e = start - 1, b = e;
        while (b > 0 && (is_ident_char(code[b - 1]) || code[b - 1] == '.')) --b;
        std::string owner = code.substr(b, e - b);
        bool after_call = e > 0 && code[e - 1] == ')';
        if (after_call && owner.empty()) {  // `x.animate(run_time=2).` or `Circle().`: what was called?
            size_t depth = 0, k = e - 1;
            for (;; --k) {
                if (code[k] == ')') ++depth;
                else if (code[k] == '(' && --depth == 0) break;
                if (k == 0) break;
            }
            size_t b2 = k;
            while (b2 > 0 && (is_ident_char(code[b2 - 1]) || code[b2 - 1] == '.')) --b2;
            owner = code.substr(b2, k - b2);
            if (owner.empty()) owner = "()";
        }
        auto ends_with = [&](const std::string& suffix) {
            return owner.size() >= suffix.size() && owner.compare(owner.size() - suffix.size(), suffix.size(), suffix) == 0;
        };
        if (owner == "self") {
            add(all, "play", "play(", "self.play(animations..., run_time=)");
            add(all, "wait", "wait(", "self.wait(seconds)");
            add(all, "add", "add(", "self.add(objects...)");
            add(all, "remove", "remove(", "self.remove(objects...)");
            add(all, "camera.background_color", "camera.background_color = ", "scene background");
        } else if (owner == "self.camera") {
            add(all, "background_color", "background_color = ", "scene background");
        } else if (owner == "config") {
            for (auto n : {"pixel_width", "pixel_height", "frame_rate"}) add(all, n, std::string(n) + " = ", "render setting");
        } else if (owner == "rate_functions" || owner == "rf") {
            for (auto& n : rate_func_names()) add(all, n, n, "rate function");
        } else if (ends_with(".animate")) {
            for (auto& a : reg.animations())
                if (!a.animate_method.empty()) add(all, a.animate_method, a.animate_method + "(", ".animate method");
        } else if (!owner.empty() || after_call) {
            bool is_object = proj.object(owner) != nullptr;
            if (is_object) add(all, "animate", "animate.", "animate a method inside self.play(...)");
            for (auto& m : reg.methods()) {
                std::string sig;
                for (auto& d : m.params) sig += (sig.empty() ? "" : ", ") + d.name;
                add(all, m.name, m.name + "(", "(" + sig + ")");
            }
        }
    } else if (cx.in_call) {
        std::string kw_name, kw_value;
        bool value_position = split_keyword(cx.segment + "x", kw_name, kw_value) && !kw_name.empty() &&
                              cx.segment.find('=') != std::string::npos;
        // which class or method is being called
        const std::vector<ParamDef>* defs = nullptr;
        std::string cls = cx.callee;
        bool animation = false, method = false;
        size_t an = cls.find(".animate.");
        if (an != std::string::npos) {
            if (auto* d = reg.animation("animate." + cls.substr(an + 9))) { defs = &d->params; method = true; }
        } else if (cls.rfind('.') != std::string::npos && reg.method(cls.substr(cls.rfind('.') + 1)) &&
                   cls.compare(0, 5, "self.") != 0) {
            defs = &reg.method(cls.substr(cls.rfind('.') + 1))->params;  // obj.to_corner( or Circle().shift(
            method = true;
        } else if (auto* m = reg.mobject(cls)) {
            defs = &m->params;
        } else if (auto* a = reg.animation(cls)) {
            defs = &a->params;
            animation = true;
        }
        bool plays = cls == "self.play" || cls == "LaggedStart" || cls == "AnimationGroup" || cls == "Succession";
        if (value_position) {
            PK kind = PK::Python;
            bool angle = false;
            std::vector<std::string> options;
            if (kw_name == "rate_func") kind = PK::RateFunc;
            else if (defs) parameter_kind(cls, animation, *defs, kw_name, kind, angle, options);
            add_values(all, kind, angle, options, proj);
            needs_prefix = all.empty();
            if (all.empty()) { add_directions(all); add_numbers(all); add_colors(all); add_objects(all, proj); }
        } else if (!cx.segment.empty()) {
            // in the middle of an expression such as `2 * `
            add_directions(all); add_numbers(all); add_objects(all, proj); add_colors(all);
            needs_prefix = true;
        } else if (plays) {
            add_objects(all, proj, ".animate.");
            add_animation_classes(all);
            if (cls == "self.play") add(all, "run_time=", "run_time=", "seconds for the whole step");
            else add(all, "lag_ratio=", "lag_ratio=", "stagger between the animations");
        } else if (cls == "self.add" || cls == "self.remove") {
            add_objects(all, proj);
        } else if (defs) {
            // the positional slot at this index, then every keyword
            std::vector<const ParamDef*> slots;
            for (auto& d : *defs) if (d.positional && !d.post && !(method && d.name == "mobject")) slots.push_back(&d);
            if (!slots.empty()) {
                const ParamDef& d = *slots[std::min<size_t>(cx.index, slots.size() - 1)];
                if ((size_t)cx.index < slots.size() || d.variadic) add_values(all, d.kind, d.angle, d.options, proj);
            }
            if (!method) add_parameters(all, cls, animation, *defs, cx.used_keywords);
            else  // keyword arguments of the method
                for (auto& d : *defs)
                    if (!d.positional && !cx.used_keywords.count(d.name))
                        add(all, d.name + "=", d.name + "=", std::string(pk_name(d.kind)) + (d.def.is_null() ? "" : " = " + py_value(d, d.def)));
        } else {
            add_directions(all); add_numbers(all); add_objects(all, proj); add_colors(all);
            needs_prefix = true;
        }
    } else {
        // ---- statement level
        size_t ls = code.rfind('\n', start == 0 ? 0 : start - 1);
        ls = ls == std::string::npos ? 0 : ls + 1;
        std::string before = trim(code.substr(ls, start - ls));
        if (!before.empty() && before.back() == '=') {
            add_mobject_classes(all);  // name = <class>
        } else if (before.empty()) {
            add(all, "self.play(", "self.play(", "play animations");
            add(all, "self.wait(", "self.wait(", "pause");
            add(all, "self.add(", "self.add(", "show objects without animation");
            add(all, "self.remove(", "self.remove(", "hide objects");
            add_objects(all, proj);
            needs_prefix = true;
        } else {
            add_directions(all); add_numbers(all); add_objects(all, proj); add_colors(all);
            needs_prefix = true;
        }
    }
    if (prefix.empty() && needs_prefix && !force) return {};

    // prefix matches first (in their natural order), then entries that contain the text
    auto lower = [](std::string s) { for (auto& c : s) c = (char)std::tolower((unsigned char)c); return s; };
    std::string lp = lower(prefix);
    Completions starts, contains;
    for (auto& c : all) {
        std::string l = lower(c.label);
        if (l.compare(0, lp.size(), lp) == 0) starts.push_back(c);
        else if (lp.size() >= 2 && l.find(lp) != std::string::npos) contains.push_back(c);
    }
    starts.insert(starts.end(), contains.begin(), contains.end());
    // nothing to offer when the only match is exactly what is already typed
    if (starts.size() == 1 && (starts[0].insert == prefix || starts[0].label == prefix) && starts[0].insert == starts[0].label) return {};
    if (starts.size() > 300) starts.resize(300);
    return starts;
}

}  // namespace mc
