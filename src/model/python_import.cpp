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
#include <cctype>
#include <cmath>
#include <cstring>
#include <cstdio>
#include <functional>
#include <map>
#include <regex>
#include <set>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>

#include "core/expr.h"
#include "core/graphing.h"
#include "core/tex.h"
#include "manim_api.h"
#include "project.h"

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
Value eval(const std::string& text);
std::string number_text(double v);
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
                out.s = number_text(n);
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
            if (name != "np.array" && name != "numpy.array" && name != "array" && name != "tuple" && name != "list") return fail();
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
            Vec3 p;
            if (as_vec(inner, p)) return make_vec(p);
            return inner.kind == Value::List ? inner : fail();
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
// TexTemplate variables of the script (tpl = TexTemplate(); tpl.add_to_preamble(...)): a template is stored by value and written
// as an inline TexTemplate(...) expression wherever tex_template=tpl is used. config.tex_template is the default of later objects.
thread_local std::map<std::string, mc::TexTemplate> t_templates;
thread_local std::string t_default_template;
// Square.set_default(fill_opacity=0.5): the keyword defaults of a class for every object made after it (Mobject.set_default)
thread_local std::map<std::string, std::vector<std::pair<std::string, std::string>>> t_class_defaults;

// ".get_rows()", ".get_entries((2, 2))": the accessors of a Matrix or Table that return a part of it. `end` is the index
// after the closing bracket.
bool accessor_call(const std::string& t, size_t i, const std::string& type, size_t& end) {
    bool matrix = type.find("Matrix") != std::string::npos, table = type.size() >= 5 && type.compare(type.size() - 5, 5, "Table") == 0;
    if (!matrix && !table) return false;
    if (i >= t.size() || t[i] != '.') return false;
    size_t e = i + 1;
    while (e < t.size() && (std::isalnum((unsigned char)t[e]) || t[e] == '_')) ++e;
    std::string name = t.substr(i + 1, e - i - 1);
    static const std::set<std::string> both = {"get_rows", "get_columns", "get_entries"};
    static const std::set<std::string> only_matrix = {"get_brackets"};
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
            std::string type = t_hooks && t_hooks->object_type ? t_hooks->object_type(t.substr(0, t.find_first_of("[."))) : "";
            size_t acc_end = 0;
            if (accessor_call(t, i, type, acc_end)) { i = acc_end; continue; }
            if ((type == "Rectangle" || type == "Square") && t.compare(i, 11, ".grid_lines") == 0 && (i + 11 == t.size() || !is_ident_char(t[i + 11]))) {
                i += 11;  // Rectangle.grid_lines
                continue;
            }
            {   // Text.chars, Code.code_lines / line_numbers / background, Title.underline, MathTex.get_part_by_tex("..")
                auto word = [&](const std::string& m) { return t.compare(i, m.size(), m) == 0 && (i + m.size() == t.size() || !is_ident_char(t[i + m.size()])); };
                bool is_text = type == "Text" || type == "MarkupText" || type == "Paragraph";
                bool is_tex = type == "MathTex" || type == "Tex" || type == "Title" || type == "BulletedList";
                if (is_text && word(".chars")) { i += 6; continue; }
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
            for (auto m : {".bars", ".horizontal_parts", ".vertical_parts", ".title"}) {  // BarChart.bars, SampleSpace's divisions and title
                size_t n = std::string(m).size();
                bool mine = m[1] == 'b' ? type == "BarChart" : type == "SampleSpace";
                if (mine && t.compare(i, n, m) == 0 && (i + n == t.size() || !is_ident_char(t[i + n]))) { i += n; ok = true; break; }
            }
            if (ok) continue;
            for (auto m : {".x_axis", ".y_axis", ".z_axis", ".target", ".display_frame", ".vertices", ".edges", ".tracker", ".value", ".label", ".faces", ".graph"}) {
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
                for (auto m : {".x_axis", ".y_axis", ".z_axis", ".get_x_axis()", ".get_y_axis()", ".get_z_axis()"}) after_axis = after_axis || ends(m);
                size_t n = 0;
                if (system)
                    for (auto m : {".get_x_axis()", ".get_y_axis()", ".get_z_axis()", ".get_axes()", ".axes"}) if (!n && word(m)) n = std::string(m).size();
                if (plane)
                    for (auto m : {".background_lines", ".faded_lines", ".x_lines", ".y_lines"}) if (!n && word(m)) n = std::string(m).size();
                if (line || after_axis)
                    for (auto m : {".ticks", ".numbers", ".labels", ".tip"}) if (!n && word(m)) n = std::string(m).size();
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

json live_json(const std::string& text) { return json{{"py", trim(text)}}; }

// An object given where one is expected: its name, a part of it (t[0]) or a constructor (Circle(radius=2)).
bool object_argument(const std::string& text, json& out) {
    std::string t = trim(text);
    if (is_object_ref(t)) { out = t; return true; }
    std::string id;
    if (t_hooks && t_hooks->inline_object && t_hooks->inline_object(t, id)) { out = id; return true; }
    return false;
}

// The value of an expression of numbers that the plain reader above does not know: i % 2 == 0, 2 ** 3, np.sin(0.5).
bool number_of(const std::string& text, double& out) {
    Value v = eval(text);
    if (v.kind == Value::Num) { out = v.n; return true; }
    if (v.kind == Value::Bool) { out = v.b ? 1 : 0; return true; }
    if (v.kind != Value::Fail) return false;
    try {
        Lambda f("lambda _unused: " + text);
        ExprValue r = f.call({ExprValue()});
        if (r.is_vec || r.is_complex || !std::isfinite(r.num())) return false;
        out = r.num();
        return true;
    } catch (std::exception&) { return false; }
}
bool vector_of(const std::string& text, Vec3& out) {
    Value v = eval(text);
    if (as_vec(v, out)) return true;
    if (v.kind != Value::Fail) return false;
    {   // a list of points is not a point: [[2 * math.cos(0), 0, 0], [0, 2, 0], ...]
        std::string t = trim(text);
        if (t.size() >= 2 && (t[0] == '[' || t[0] == '(') && match_bracket(t, 0) == t.size() - 1) {
            auto items = split_args(t.substr(1, t.size() - 2));
            if (items.size() < 2 || items.size() > 3) return false;
            for (auto& item : items) {
                std::string x = trim(item);
                if (!x.empty() && (x[0] == '[' || x[0] == '(') && match_bracket(x, 0) == x.size() - 1 && split_args(x.substr(1, x.size() - 2)).size() > 1) return false;
            }
        }
    }
    try {
        Lambda f("lambda _unused: " + text);
        ExprValue r = f.call({ExprValue()});
        if (!r.is_vec) return false;
        out = r.v;
        return std::isfinite(out.x) && std::isfinite(out.y) && std::isfinite(out.z);
    } catch (std::exception&) { return false; }
}
std::string number_text(double v) {
    char buf[40];
    if (std::abs(v - std::round(v)) < 1e-12 && std::abs(v) < 1e15) std::snprintf(buf, sizeof buf, "%lld", (long long)std::llround(v));
    else std::snprintf(buf, sizeof buf, "%.12g", v);
    return buf;
}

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
        bool ok = false;
        double n;
        char buf[80];
        if (e.size() >= 2 && (e[0] == '"' || e[0] == '\'') && skip_string(e, 0) == e.size() && fmt.empty()) { done = e.substr(1, e.size() - 2); ok = true; }
        else if (number_of(e, n)) ok = format_number(n, fmt, done);
        else if (fmt.empty() && e.find_first_of("\"'") != std::string::npos) {  // a string that has to be worked out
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
// interpolate_color(BLUE, RED, 0.25) -> "#rrggbb"
static bool color_expression(const std::string& text, std::string& hex) {
    std::string t = trim(text), name, args;
    while (t.size() > 1 && t[0] == '(' && match_bracket(t, 0) == t.size() - 1) t = trim(t.substr(1, t.size() - 2));
    size_t pos = 0;
    if (read_call(t, pos, name, args) && name == "color_gradient" && pos < t.size() && t[pos] == '[' && t.back() == ']') {
        // color_gradient([RED, GREEN, BLUE], 100)[k]: Manim's list of colours, one of them
        auto parts = split_args(args);
        double count = 0, index = 0;
        std::string list = parts.size() == 2 ? trim(parts[0]) : "";
        if (list.size() < 2 || (list[0] != '[' && list[0] != '(') || !number_of(parts[1], count) || !number_of(t.substr(pos + 1, t.size() - pos - 2), index)) return false;
        std::vector<Color> ref;
        for (auto& item : split_args(list.substr(1, list.size() - 2))) {
            std::string h;
            if (!color_expression(item, h)) return false;
            ref.push_back(Color::from_hex(h));
        }
        long long n = std::llround(count), k = std::llround(index);
        if (k < 0) k += n;
        if (ref.empty() || n < 1 || k < 0 || k >= n) return false;
        if (ref.size() == 1) { hex = ref[0].to_hex_nearest(); return true; }
        double alpha = n > 1 ? (double)(ref.size() - 1) * (double)k / (double)(n - 1) : 0;
        size_t floor = (size_t)alpha;
        double frac = alpha - (double)floor;
        if (k == n - 1) { floor = ref.size() - 2; frac = 1; }
        const Color &c0 = ref[floor], &c1 = ref[floor + 1];
        hex = Color{c0.r + (c1.r - c0.r) * frac, c0.g + (c1.g - c0.g) * frac, c0.b + (c1.b - c0.b) * frac, 1}.to_hex_nearest();
        return true;
    }
    pos = 0;
    if (!read_call(t, pos, name, args) || pos != t.size()) { hex = color_value(eval(t)); return !hex.empty(); }
    if (name != "interpolate_color") return false;
    auto parts = split_args(args);
    std::string a, b;
    double alpha;
    if (parts.size() != 3 || !color_expression(parts[0], a) || !color_expression(parts[1], b) || !number_of(parts[2], alpha)) return false;
    Color c0 = Color::from_hex(a), c1 = Color::from_hex(b);
    hex = Color{c0.r + (c1.r - c0.r) * alpha, c0.g + (c1.g - c0.g) * alpha, c0.b + (c1.b - c0.b) * alpha, 1}.to_hex_nearest();
    return true;
}

// The Color of an expression with Manim's colour methods and helpers: BLUE_E.darker(0.3), ManimColor("#336699"),
// ManimColor(0xFF8800), (1.0, 0.5, 0), rgb_to_color(...), average_color(RED, BLUE), RED.interpolate(BLUE, 0.5) ...
static bool color_text(const std::string& text, Color& out, int depth = 0) {
    if (depth > 8) return false;
    std::string t = trim(text);
    while (t.size() > 1 && t[0] == '(' && match_bracket(t, 0) == t.size() - 1 && split_args(t.substr(1, t.size() - 2)).size() == 1 &&
           t.find(',') == std::string::npos) t = trim(t.substr(1, t.size() - 2));
    if (t.empty()) return false;
    // a number-only literal list: floats are read as 0..1 and integers as 0..255 (all of them floats, else integers)
    auto channels = [&](const std::string& body, double alpha, Color& c) {
        auto parts = split_args(body);
        if (parts.size() != 3 && parts.size() != 4) return false;
        bool all_float = true;
        double n[4] = {0, 0, 0, alpha};
        for (size_t i = 0; i < parts.size(); ++i) {
            if (!number_of(parts[i], n[i])) return false;
            bool lit = parts[i].find('.') != std::string::npos || parts[i].find('e') != std::string::npos || parts[i].find("np.") != std::string::npos;
            all_float = all_float && lit;
        }
        double k = all_float ? 1.0 : 255.0;
        c = Color{n[0] / k, n[1] / k, n[2] / k, parts.size() == 4 ? n[3] / k : alpha};
        return true;
    };
    if ((t[0] == '(' || t[0] == '[') && match_bracket(t, 0) == t.size() - 1) return channels(t.substr(1, t.size() - 2), 1, out);
    if (starts_with(t, "np.array(") && t.back() == ')') return channels(trim(t.substr(9, t.size() - 10)).substr(1, trim(t.substr(9, t.size() - 10)).size() - 2), 1, out);
    if (std::all_of(t.begin(), t.end(), [](char c) { return std::isdigit((unsigned char)c); }) ||
        (t.size() > 2 && t[0] == '0' && (t[1] == 'x' || t[1] == 'X') && std::all_of(t.begin() + 2, t.end(), [](char c) { return std::isxdigit((unsigned char)c); }))) {
        unsigned long v = std::stoul(t, nullptr, t.size() > 1 && (t[1] == 'x' || t[1] == 'X') ? 16 : 10);
        out = Color{((v >> 16) & 0xFF) / 255.0, ((v >> 8) & 0xFF) / 255.0, (v & 0xFF) / 255.0, 1};
        return true;
    }
    if (t.back() != ')') {
        Value v = eval(t);
        std::string hex = color_value(v);
        if (hex.empty()) return false;
        out = Color::from_hex(hex);
        return true;
    }
    size_t open = std::string::npos;
    for (size_t i = 0; i < t.size();) {
        if (t[i] == '"' || t[i] == '\'') { i = skip_string(t, i); continue; }
        if (t[i] == '(' && match_bracket(t, i) == t.size() - 1) { open = i; break; }
        ++i;
    }
    if (open == std::string::npos || open == 0) return false;
    std::string head = trim(t.substr(0, open)), body = t.substr(open + 1, t.size() - open - 2);
    auto parts = split_args(body);
    std::vector<std::string> pos;  // positional arguments; keywords are looked up by name
    std::map<std::string, std::string> kw;
    for (auto& a : parts) {
        std::string k, v;
        if (split_keyword(a, k, v)) kw[k] = v; else pos.push_back(a);
    }
    auto arg = [&](size_t i, const char* name) -> std::string { return i < pos.size() ? pos[i] : kw.count(name) ? kw[name] : ""; };
    auto num = [&](const std::string& a, double dflt) { double n = dflt; return a.empty() ? dflt : number_of(a, n) ? n : std::nan(""); };
    auto mix = [](const Color& a, const Color& b, double k) { return Color{a.r + (b.r - a.r) * k, a.g + (b.g - a.g) * k, a.b + (b.b - a.b) * k, a.a}; };
    // receiver.method(...)
    int depth_b = 0;
    size_t dot = std::string::npos;
    for (size_t i = 0; i < head.size();) {
        if (head[i] == '"' || head[i] == '\'') { i = skip_string(head, i); continue; }
        if (head[i] == '(' || head[i] == '[') ++depth_b;
        else if (head[i] == ')' || head[i] == ']') --depth_b;
        else if (head[i] == '.' && depth_b == 0) dot = i;
        ++i;
    }
    if (head.compare(0, 11, "ManimColor.") != 0 && dot != std::string::npos) {
        std::string method = head.substr(dot + 1);
        Color r;
        static const std::set<std::string> methods = {"darker", "lighter", "interpolate", "invert", "contrasting"};
        if (methods.count(method) && color_text(head.substr(0, dot), r, depth + 1)) {
            if (method == "invert") { out = Color{1 - r.r, 1 - r.g, 1 - r.b, r.a}; return true; }
            if (method == "interpolate") {
                Color o;
                double k = num(arg(1, "alpha"), 0);
                if (std::isnan(k) || !color_text(arg(0, "other"), o, depth + 1)) return false;
                out = Color::interp(r, o, k);
                return true;
            }
            if (method == "contrasting") {
                double th = num(arg(0, "threshold"), 0.5);
                if (std::isnan(th)) return false;
                Color light{1, 1, 1, 1}, dark{0, 0, 0, 1};
                if (!arg(1, "light").empty() && !color_text(arg(1, "light"), light, depth + 1)) return false;
                if (!arg(2, "dark").empty() && !color_text(arg(2, "dark"), dark, depth + 1)) return false;
                double luminance = 0.30 * r.r + 0.59 * r.g + 0.11 * r.b;  // colorsys.rgb_to_yiq
                out = luminance < th ? light : dark;
                return true;
            }
            double k = num(arg(0, "blend"), 0.2);
            if (std::isnan(k)) return false;
            out = mix(r, method == "darker" ? Color{0, 0, 0, 1} : Color{1, 1, 1, 1}, k);
            return true;
        }
        return false;
    }
    if (head == "ManimColor" || head == "ManimColor.from_rgb" || head == "ManimColor.from_rgba" || head == "rgb_to_color" || head == "rgba_to_color") {
        double alpha = num(arg(1, "alpha"), 1);
        if (std::isnan(alpha) || pos.empty()) return false;
        std::string v = pos[0];
        if (head == "ManimColor") return color_text(v, out, depth + 1) && (out.a = alpha, true);
        std::string tt = trim(v);
        if (tt.size() > 1 && (tt[0] == '(' || tt[0] == '[') && match_bracket(tt, 0) == tt.size() - 1) return channels(tt.substr(1, tt.size() - 2), alpha, out);
        return false;
    }
    if (head == "ManimColor.from_hex" || head == "hex_to_color") return !pos.empty() && color_text(pos[0], out, depth + 1);
    if (head == "ManimColor.parse") return !pos.empty() && color_text(pos[0], out, depth + 1);
    if (head == "invert_color") {
        Color r;
        if (pos.size() != 1 || !color_text(pos[0], r, depth + 1)) return false;
        out = Color{1 - r.r, 1 - r.g, 1 - r.b, r.a};
        return true;
    }
    if (head == "average_color") {
        Color sum{0, 0, 0, 1};
        if (pos.empty()) return false;
        for (auto& a : pos) {
            Color r;
            if (!color_text(a, r, depth + 1)) return false;
            sum.r += r.r; sum.g += r.g; sum.b += r.b;
        }
        out = Color{sum.r / pos.size(), sum.g / pos.size(), sum.b / pos.size(), 1};
        return true;
    }
    if (head == "interpolate_color") {
        Color a, b;
        double k = num(arg(2, "alpha"), 0);
        if (pos.size() + kw.size() != 3 || std::isnan(k) || !color_text(arg(0, "color1"), a, depth + 1) || !color_text(arg(1, "color2"), b, depth + 1)) return false;
        out = Color{a.r + (b.r - a.r) * k, a.g + (b.g - a.g) * k, a.b + (b.b - a.b) * k, 1};
        return true;
    }
    return false;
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
std::string hoist_mapping_values(const std::string& text) {
    std::string t = trim(text);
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
        return "(" + at0 + " if " + var + " < (" + a + ") else (" + at1 + " if " + var + " > (" + b + ") else " + mid + "))";
    }
    if (name == "not_quite_there") {
        std::string f = arg(0, "func", "smooth"), proportion = arg(1, "proportion", "0.7");
        std::string inner = rate_func_applied(f, var, depth + 1);
        return inner.empty() ? "" : "((" + proportion + ") * " + inner + ")";
    }
    return "";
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
    size_t pos = 0;
    if (!read_call(t, pos, name, args) || pos != t.size()) return false;
    for (auto prefix : {"np.", "numpy."}) if (starts_with(name, prefix)) { name = name.substr(std::string(prefix).size()); break; }
    if (name != "uint8" && name != "array" && name != "asarray") return false;
    auto parts = split_args(args);
    return !parts.empty() && nested_numbers(parts[0], out);
}

bool to_param_json(const ParamDef& d, const std::string& text, json& out) {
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
    if (d.kind == PK::Python) { out = text; return true; }
    if (d.kind == PK::Color) {  // [RED, BLUE]: a colour list (a gradient; set_color([..]), fill_color=[..])
        std::string t = trim(text);
        if (t.size() >= 2 && ((t[0] == '[' && t.back() == ']') || (t[0] == '(' && t.back() == ')'))) {
            json list = json::array();
            bool all = true;
            for (auto& item : split_args(t.substr(1, t.size() - 2))) {
                Color c;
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
                Lambda f("lambda _unused: " + text);
                ExprValue r = f.call({ExprValue()});
                if (r.is_complex && !r.is_vec) { out = json::array({r.v.x, r.v.y}); return true; }
            } catch (std::exception&) {}
        }
        if (d.kind == PK::Mobject && object_argument(text, out)) return true;
        bool colour_of = d.kind == PK::Color && text.find("_color()") != std::string::npos;  // set_fill(other.get_color())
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
                if (numbers.size() <= 32) out = numbers;
                else out = live_json(t);
                return true;
            }
            if (looks_live(t)) { out = live_json(t); return true; }
        }
        return false;
    }
    if (v.kind == Value::None) {
        if (d.or_none) out = 0;
        else if (d.name == "tex_environment") out = "";  // Tex(tex_environment=None): no \begin / \end (an empty string is falsy too)
        else out = nullptr;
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
            out = v.n;
            return true;
        case PK::Int:
            if (v.kind != Value::Num || std::abs(v.n - std::round(v.n)) > 1e-9) return false;
            out = (long long)std::llround(v.n);
            return true;
        case PK::Bool: if (v.kind != Value::Bool) return false; out = v.b; return true;
        case PK::String:
            if (d.or_strings && v.kind == Value::List && !v.items.empty()) {
                out = json::array();
                for (auto& x : v.items) { if (x.kind != Value::Str) return false; out.push_back(x.s); }
                return true;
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
        case PK::Vec3: if (!as_vec(v, p)) return false; out = vec_json(p); return true;
        case PK::FloatList: {
            if (v.kind == Value::Num && d.name == "p_list") { out = json::array({v.n}); return true; }  // SampleSpace: tuplify(0.3)
            if (v.kind == Value::Vec && d.name == "p_list") {  // np.array([0.37, 0.13, 0.5]) is read as a point: take the numbers
                std::vector<double> numbers;
                if (array_value(text, numbers)) { out = numbers; return true; }
            }
            if (v.kind != Value::List) return false;
            out = json::array();
            bool keep_ints = d.name.size() > 6 && d.name.compare(d.name.size() - 6, 6, "_range") == 0;  // x_range=[-10, 10, 2]: Python's str(2) has no decimals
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
            if (v.kind == Value::Ident && d.name == "mobjects" && !d.variadic && t_hooks && t_hooks->is_object && t_hooks->is_object(v.s)) {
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
            for (auto& x : v.items) { if (x.kind != Value::Str) return false; out.push_back(x.s); }
            return true;
        }
        default: return false;
    }
}

// One element of a *args parameter.
bool to_variadic_item(const ParamDef& d, const std::string& text, json& out) {
    if (d.raw || d.kind == PK::Python) { out = text; return true; }
    Value v = eval(text);
    Vec3 p;
    if (d.kind == PK::PointList) {
        if (v.kind == Value::Fail && looks_live(text)) { out = live_json(text); return true; }
        if (!as_vec(v, p) && !(v.kind == Value::Fail && vector_of(text, p))) return false;
        out = vec_json(p);
        return true;
    }
    if (d.kind == PK::MobjectList) {
        std::string tt = trim(text);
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

// A keyword the editor has no field for: fine when Manim accepts it, a typo otherwise.
void check_keyword(const std::vector<ParamDef>& defs, const std::string& cls, CallKind kind, const std::string& name) {
    if (cls == "set") return;  // mob.name = value: any attribute
    std::set<std::string> accepted;
    bool complete = kind == CallKind::Method || manim_parameters(cls, kind == CallKind::Animation, accepted);
    for (auto& d : defs) if (!d.post && d.name != "extra_kwargs") accepted.insert(d.name);
    if (accepted.count(name)) return;
    std::vector<std::string> names(accepted.begin(), accepted.end());
    std::string hint = did_you_mean(name, names);
    if (complete || !hint.empty()) issue(cls + " has no parameter '" + name + "'." + hint);
}

void add_extra(json& params, const std::string& raw) {
    std::string cur = params.value("extra_kwargs", json("")).is_string() ? params["extra_kwargs"].get<std::string>() : "";
    params["extra_kwargs"] = cur.empty() ? raw : cur + ", " + raw;
}

// tpl = TexTemplate(...), tpl = TexTemplateLibrary.ctex, tpl.add_to_preamble(r"..."), tpl.add_to_document(...), tpl.tex_compiler = "xelatex",
// config.tex_template = tpl: read here, not kept as Python. False when the line is none of these (or cannot be read).
bool template_statement(const std::string& line) {
    auto ident = [](const std::string& t) { return is_valid_identifier(t); };
    auto is_template_expr = [](const std::string& r) { return starts_with(r, "TexTemplate(") || starts_with(r, "TexTemplateLibrary."); };
    size_t dot = line.find('.');
    size_t paren = line.find('(');
    // method calls
    if (dot != std::string::npos && paren != std::string::npos && dot < paren && !line.empty() && line.back() == ')') {
        std::string name = trim(line.substr(0, dot)), method = trim(line.substr(dot + 1, paren - dot - 1));
        auto it = t_templates.find(name);
        if (it == t_templates.end() || (method != "add_to_preamble" && method != "add_to_document")) return false;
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
            if (is_template_expr(rhs)) { t_default_template = mc::tex_template_expression(mc::parse_tex_template(rhs)); return true; }
            auto it = t_templates.find(rhs);
            if (it == t_templates.end()) return false;
            t_default_template = mc::tex_template_expression(it->second);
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
        if (is_template_expr(rhs)) { t_templates[lhs] = mc::parse_tex_template(rhs); return true; }
        auto it = t_templates.find(rhs);
        if (it != t_templates.end()) { t_templates[lhs] = it->second; return true; }
    } catch (std::exception&) {}
    return false;
}

// Inverse of call_args() in project.cpp: fills `params` from the text between a call's parentheses.
bool read_call_args(const std::vector<ParamDef>& defs, const std::string& args_in, const std::set<std::string>& skip,
                    json& params, std::string& why, const std::string& cls, CallKind kind) {
    std::string args = args_in;
    if (kind == CallKind::Mobject && !t_class_defaults.empty()) {  // set_default: the keywords the call does not give itself
        auto cd = t_class_defaults.find(cls);
        if (cd != t_class_defaults.end()) {
            std::set<std::string> given;
            size_t positional = 0;
            for (auto& a : split_args(args)) {
                std::string k, v;
                if (split_keyword(a, k, v)) given.insert(k); else ++positional;
            }
            std::vector<std::string> slots;  // the names that the positional arguments fill
            for (auto& d : defs) if (d.positional && !d.post && !skip.count(d.name)) slots.push_back(d.name);
            for (auto& d : defs) if (!d.positional && !d.post && !skip.count(d.name) && d.name != "extra_kwargs") slots.push_back(d.name);
            for (size_t i = 0; i < positional && i < slots.size(); ++i) given.insert(slots[i]);
            for (auto& [k, v] : cd->second)
                if (!given.count(k)) args += std::string(trim(args).empty() ? "" : ", ") + k + "=" + v;
        }
    }
    std::vector<const ParamDef*> order;  // slots for positional arguments
    for (auto& d : defs) if (d.positional && !d.post && !skip.count(d.name)) order.push_back(&d);
    for (auto& d : defs)
        if (!d.positional && !d.post && !skip.count(d.name) && d.name != "extra_kwargs") order.push_back(&d);
    bool has_extra = false;
    for (auto& d : defs) has_extra |= d.name == "extra_kwargs";

    size_t slot = 0;
    bool variadic_started = false;
    for (auto& arg : split_args(args)) {
        std::string name, value;
        if (split_keyword(arg, name, value)) {
            if (cls == "Text" && kind == CallKind::Mobject) {  // the long names of Text's per-word styling
                static const std::map<std::string, std::string> longs = {{"text2color", "t2c"}, {"text2font", "t2f"}, {"text2gradient", "t2g"},
                                                                         {"text2slant", "t2s"}, {"text2weight", "t2w"}};
                auto l = longs.find(name);
                if (l != longs.end()) { name = l->second; arg = name + "=" + value; }
            }
            if (name == "tex_template") {  // tex_template=tpl: the template written out
                auto t = t_templates.find(trim(value));
                if (t != t_templates.end()) { value = mc::tex_template_expression(t->second); arg = "tex_template=" + value; }
            }
            const ParamDef* d = nullptr;
            // (z_index= is a post parameter, but Manim takes it as a constructor keyword too)
            for (auto& x : defs) if (x.name == name && (!x.post || (name == "z_index" && kind == CallKind::Mobject)) && !skip.count(x.name) && x.name != "extra_kwargs") d = &x;
            json j;
            if (d && !d->variadic && to_param_json(*d, value, j)) { params[name] = j; continue; }
            if (d) value_hint(*d, value);
            else if (!skip.count(name)) check_keyword(defs, cls, kind, name);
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
        const ParamDef& d = *order[slot];
        json j;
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

// One `.method(args)` after a constructor (or as a statement of its own). The four placement
// methods fill the object's placement fields while that keeps the order of the calls; everything
// else, and anything after it, is stored as a method call.
bool apply_method(const MobjectDef& def, ObjectEntry& e, const std::string& method, const std::string& args, std::string& why) {
    static const std::vector<std::pair<std::string, std::string>> placement = {
        {"scale", "scale"}, {"rotate", "rotation"}, {"move_to", "position"}, {"set_z_index", "z_index"}};
    auto parts = split_args(args);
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
        if (!hint.empty() && !real) issue("no method '" + method + "'." + hint);
        why = "." + method + "() is not available in the editor";
        return false;
    }
    MethodCall call;
    call.name = method;
    call.params = Registry::get().default_params(md->params);
    if (!read_call_args(md->params, args, {}, call.params, why, method, CallKind::Method)) return false;
    e.methods.push_back(call);
    return true;
}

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
    std::vector<std::string>* notes;
    std::string pending_label;
    int add_counter_ = 0;  // order of the self.add(...) calls that make objects visible from the start
    int code_lines = 0;

    void note(const std::string& s) { if (notes) notes->push_back(s); }

    Step& new_step(StepKind k) {
        Step st;
        st.kind = k;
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
            if (auto* o = obj(line.substr(0, line.find_first_of("[.")))) base_type = o->type;
            {
                size_t acc_end = 0;
                if (i < line.size() && line[i] == '.' && accessor_call(line, i, base_type, acc_end) && acc_end < line.size() &&
                    (line[acc_end] == '.' || line[acc_end] == '[')) { i = acc_end; continue; }
            }
            bool is_graph = base_type == "Graph" || base_type == "DiGraph", is_variable = base_type == "Variable";
            bool is_poly = base_type == "Polyhedron" || base_type == "Tetrahedron" || base_type == "Octahedron" || base_type == "Icosahedron" ||
                           base_type == "Dodecahedron" || base_type == "ConvexHull3D";
            for (auto m : {".x_axis", ".y_axis", ".z_axis", ".display_frame", ".vertices", ".edges", ".tracker", ".value", ".label", ".faces", ".graph"}) {
                size_t n = std::string(m).size();
                bool graph_member = (m[1] == 'v' && m[2] == 'e') || m[1] == 'e';  // g.vertices[1].set_color(RED): a key follows
                bool var_member = (m[1] == 't' && m[2] == 'r') || (m[1] == 'v' && m[2] == 'a') || m[1] == 'l';
                bool poly_member = m[1] == 'f' || m[1] == 'g';  // o.faces[2].set_color(YELLOW), o.graph[0].set_color(RED)
                if ((graph_member && !is_graph) || (var_member && !is_variable) || (poly_member && !is_poly)) continue;
                if (line.compare(i, n, m) == 0 && i + n < line.size() && (line[i + n] == '.' || ((graph_member || poly_member) && line[i + n] == '['))) { i += n; member = true; }
            }
            for (auto m : {".bars", ".horizontal_parts", ".vertical_parts", ".title"}) {  // chart.bars[0].set_color(GREEN), space.horizontal_parts[0]...
                size_t n = std::string(m).size();
                bool mine = m[1] == 'b' ? base_type == "BarChart" : base_type == "SampleSpace";
                if (mine && !member && line.compare(i, n, m) == 0 && i + n < line.size() && (line[i + n] == '.' || line[i + n] == '[')) { i += n; member = true; }
            }
            if (!member && (base_type == "Rectangle" || base_type == "Square") && line.compare(i, 11, ".grid_lines") == 0 && i + 11 < line.size() && line[i + 11] == '.') {
                i += 11;  // r.grid_lines.set_stroke(width=1)
                member = true;
            }
            if (!member) {  // p.chars[1], k.code_lines[2], t.underline, m.get_part_by_tex("=")
                auto word = [&](const std::string& m) { return line.compare(i, m.size(), m) == 0 && i + m.size() < line.size() && (line[i + m.size()] == '.' || line[i + m.size()] == '['); };
                size_t n = 0;
                if (base_type == "Text" || base_type == "MarkupText" || base_type == "Paragraph") { if (word(".chars")) n = 6; }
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
                for (auto m : {".x_axis", ".y_axis", ".z_axis", ".get_x_axis()", ".get_y_axis()", ".get_z_axis()"}) after_axis = after_axis || ends(m);
                size_t n = 0;
                if (system) for (auto m : {".get_x_axis()", ".get_y_axis()", ".get_z_axis()", ".get_axes()", ".axes"}) if (!n && word(m)) n = std::string(m).size();
                if (plane) for (auto m : {".background_lines", ".faded_lines", ".x_lines", ".y_lines"}) if (!n && word(m)) n = std::string(m).size();
                if (line_type || after_axis) for (auto m : {".ticks", ".numbers", ".labels", ".tip"}) if (!n && word(m)) n = std::string(m).size();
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
    bool inline_object(const std::string& expr, std::string& id) {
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
            for (auto& st : p.steps) st.defines.erase(std::remove(st.defines.begin(), st.defines.end(), e.id), st.defines.end());
            pending_defines_.erase(std::remove(pending_defines_.begin(), pending_defines_.end(), e.id), pending_defines_.end());
        } else p.objects.push_back(e);
        if (!p.steps.empty()) pending_defines_.push_back(e.id);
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
                if (!o || (o->type != "NumberPlane" && o->type != "ComplexPlane" && o->type != "PolarPlane")) def = nullptr;
            }
            if (!def || def->mobject_method.empty()) {
                why = "." + type + "() does not make an object the editor knows";
                std::vector<std::string> names;
                for (auto& m : Registry::get().mobjects()) if (!m.mobject_method.empty()) names.push_back(m.name);
                std::string hint = did_you_mean(type, names);
                if (!hint.empty()) issue("no method '" + type + "'." + hint);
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
            if (!read_call(rhs, pos, method, margs)) { why = "cannot read " + rhs.substr(pos - 1); return false; }
            if (!apply_method(*def, e, method, margs, why)) return false;
        }
        for (auto& call : e.methods)
            if (auto* md = Registry::get().method(call.name)) check_refs(md->params, call.params);
        pending_label.clear();  // a comment above an object is not a step label
        define(e);
        return true;
    }

    // name.scale(k) and friends, as a separate statement before the timeline starts
    bool post_statement(const std::string& line) {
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
            *o = copy;
            return true;
        }
        if (!read_call(line, pos, method, args) || pos != line.size()) return false;
        if (!apply_method(*def, copy, method, args, why)) return false;
        if (!copy.methods.empty()) {  // group.add(d) with d defined after the group: the call has to wait for d (a Call step)
            auto later = [&](const json& v) {
                if (!v.is_string()) return false;
                std::string ref = v.get<std::string>(), base = ref.substr(0, ref.find_first_of("[."));
                for (auto& x : p.objects) {
                    if (x.id == base) return false;      // defined before the object the method is called on
                    if (x.id == o->id) break;
                }
                return obj(base) != nullptr;
            };
            bool waits = false;
            for (auto& [k, v] : copy.methods.back().params.items()) {
                waits |= later(v);
                if (v.is_array()) for (auto& x : v) waits |= later(x);
            }
            if (waits) return false;
        }
        if (!copy.methods.empty())
            if (auto* md = Registry::get().method(copy.methods.back().name)) check_refs(md->params, copy.methods.back().params);
        *o = copy;
        return true;
    }

    // sq.width = 3, sq.color = RED: the method that does the same. Any other name is state the script keeps on the
    // mobject (dot.t = 0): Manim's set(name=value) is setattr.
    static std::string setter_call(const std::string& name, const std::string& value, bool* known = nullptr) {
        static const std::map<std::string, std::string> setters = {
            {"width", "set(width=@)"}, {"height", "set(height=@)"}, {"color", "set_color(@)"}, {"fill_color", "set_fill(@)"},
            {"stroke_color", "set_stroke(@)"}, {"fill_opacity", "set_fill(opacity=@)"}, {"stroke_width", "set_stroke(width=@)"},
            {"stroke_opacity", "set_stroke(opacity=@)"}, {"z_index", "set_z_index(@)"}};
        auto it = setters.find(name);
        if (known) *known = it != setters.end();
        std::string call = it != setters.end() ? it->second : "set(" + name + "=@)";
        call.replace(call.find('@'), 1, value);
        return call;
    }

    // obj.shift(UP).set_color(RED) after the first step: a Call step
    bool call_statement(const std::string& line) {
        std::string target;
        size_t rest = 0;
        if (!split_target(line, target, rest)) return false;
        std::vector<MethodCall> calls;
        std::string chain = trim(line.substr(rest));
        if (starts_with(chain, "add({") && chain.back() == ')') {  // VDict.add({"k": Circle()}): the constructors become objects
            size_t open = chain.find('{'), close = match_bracket(chain, open);
            if (close != std::string::npos) chain = chain.substr(0, open) + hoist_mapping_values(chain.substr(open, close - open + 1)) + chain.substr(close + 1);
        }
        if (!method_chain_from_python(chain, calls) || calls.empty()) return false;
        for (auto& c : calls) {
            if (c.name == "generate_target") return false;
            if (auto* md = Registry::get().method(c.name)) check_refs(md->params, c.params);
        }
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
            if (o.id == id) { o.id = name; indexed_ = 0; index_.clear(); }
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
        size_t eq = top_level_word(line, "=");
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
        if (!in_ctor && !obj_class_.count(key)) return false;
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
    std::map<std::string, size_t> call_count_;
    int fn_depth_ = 0;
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
    void set_var(const std::string& name, const std::string& text) {
        Var v;
        double n;
        v.text = number_of(text, n) ? number_text(n) : trim(text);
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
            evaluate(p, 1e18, &info);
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
        if (vars.empty()) return s;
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
                for (auto& a : split_args(s.substr(e, colon - e))) inner.insert(trim(a.substr(0, a.find('='))));
                size_t end = colon + 1;
                for (int depth = 0; end < s.size(); ++end) {
                    char c = s[end];
                    if (c == '"' || c == '\'') { end = skip_string(s, end) - 1; continue; }
                    if (c == '(' || c == '[' || c == '{') ++depth;
                    else if (c == ')' || c == ']' || c == '}') { if (--depth < 0) break; }
                    else if (c == ',' && depth == 0) break;
                }
                out += s.substr(i, colon + 1 - i) + subst(s.substr(colon + 1, end - colon - 1), inner);
                i = end;
                continue;
            }
            if (id == "len" && e < s.size() && s[e] == '(') {
                size_t close = match_bracket(s, e);
                if (close != std::string::npos) {
                    std::string inner = trim(fold_indices(subst(s.substr(e + 1, close - e - 1), shadow))), base;
                    long n = -1;
                    if (is_list(inner)) n = (long)split_args(inner.substr(1, inner.size() - 2)).size();
                    else if (is_object_ref(inner, &base) && obj(base)) n = object_count(inner);
                    if (n >= 0) { out += std::to_string(n); i = close + 1; continue; }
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
                size_t close = e < s.size() && s[e] == '(' ? match_bracket(s, e) : std::string::npos;
                auto args = close == std::string::npos ? std::vector<std::string>{} : split_args(subst(s.substr(e + 1, close - e - 1), shadow));
                if (close != std::string::npos && args.size() == v.params.size()) {  // f(2): the body with the arguments put in
                    auto saved = vars;
                    for (size_t k = 0; k < args.size(); ++k) { Var a; a.text = trim(args[k]); vars[v.params[k]] = a; }
                    std::string body = subst(v.text);
                    vars = saved;
                    out += "(" + body + ")";
                    i = close + 1;
                } else {
                    std::string ps;
                    for (auto& a : v.params) ps += (ps.empty() ? "" : ", ") + a;
                    out += "lambda " + ps + ": " + v.text;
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
                if (before == std::string::npos || out[before] == '(' || out[before] == ',') {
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
    bool iter_items(const std::string& text, std::vector<std::string>& items) {
        std::string t = trim(text), name, args, base;
        size_t pos = 0;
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
                for (long k = 0; k < count && k < 100000; ++k) items.push_back(number_text(a + k * c));
                return true;
            }
            if ((name == "np.linspace" || name == "numpy.linspace") && numbers() && n.size() >= 2) {
                long count = n.size() > 2 ? std::lround(n[2]) : 50;
                for (long k = 0; k < count; ++k) items.push_back(number_text(count > 1 ? n[0] + (n[1] - n[0]) * k / (count - 1.0) : n[0]));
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
        if (is_object_ref(t, &base) && obj(base)) {
            long count = object_count(t);
            for (long k = 0; k < count; ++k) items.push_back(t + "[" + std::to_string(k) + "]");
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
    // [Dot(i * RIGHT) for i in range(3)] -> [Dot(0 * RIGHT), Dot(1 * RIGHT), Dot(2 * RIGHT)]; after a * the items themselves.
    std::string expand(const std::string& s) {
        if (s.find(" for ") == std::string::npos) return s;
        std::string out;
        for (size_t i = 0; i < s.size();) {
            char ch = s[i];
            if (ch == '"' || ch == '\'') { size_t e = skip_string(s, i); out += s.substr(i, e - i); i = e; continue; }
            size_t close = ch == '[' ? match_bracket(s, i) : std::string::npos;
            if (close == std::string::npos) { out += s[i++]; continue; }
            std::string inner = s.substr(i + 1, close - i - 1), list;
            size_t f = top_level_word(inner, " for "), in = f == std::string::npos ? f : top_level_word(inner, " in ", f + 5);
            std::vector<std::string> items;
            bool ok = in != std::string::npos;
            if (ok) {
                size_t again = top_level_word(inner, " for ", in + 4);  // [x for row in rows for x in row]
                size_t cond = again != std::string::npos ? again : top_level_word(inner, " if ", in + 4);
                std::string iter = inner.substr(in + 4, cond == std::string::npos ? std::string::npos : cond - in - 4);
                ok = iter_items(subst(expand(trim(iter))), items);
                auto saved = vars;
                for (size_t k = 0; ok && k < items.size(); ++k) {
                    if (!bind(inner.substr(f + 5, in - f - 5), items[k])) { ok = false; break; }
                    if (again != std::string::npos) {  // the rest is a comprehension of its own, per item
                        std::string rest = trim(expand("[" + inner.substr(0, f) + inner.substr(again) + "]"));
                        if (!whole_bracket(rest, '[') || top_level_word(rest.substr(1, rest.size() - 2), " for ") != std::string::npos) { ok = false; break; }
                        rest = trim(rest.substr(1, rest.size() - 2));
                        if (!rest.empty()) list += (list.empty() ? "" : ", ") + rest;
                        continue;
                    }
                    double keep = 1;
                    if (cond != std::string::npos && !number_of(subst(inner.substr(cond + 4)), keep)) { ok = false; break; }
                    if (keep != 0) list += (list.empty() ? "" : ", ") + subst(expand(trim(inner.substr(0, f))));
                }
                vars = saved;
            }
            if (!ok) { out += "[" + expand(inner) + "]"; i = close + 1; continue; }
            size_t star = out.find_last_not_of(' ');
            size_t before = star == std::string::npos || star == 0 ? std::string::npos : out.find_last_not_of(' ', star - 1);
            if (star != std::string::npos && out[star] == '*' && (before == std::string::npos || out[before] == '(' || out[before] == ',')) {
                out.erase(star);
                out += list;
            } else out += "[" + list + "]";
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
    bool assignment(const std::string& raw_text, const std::string& line) {
        size_t eq = top_level_word(line, "=");
        if (eq == std::string::npos || eq == 0 || eq + 1 >= line.size() || line[eq + 1] == '=') return false;
        char op = line[eq - 1];
        if (op == '!' || op == '<' || op == '>') return false;
        bool aug = op == '+' || op == '-' || op == '*' || op == '/' || op == '%';
        size_t op_len = aug ? 1 : 0;
        if (aug && (op == '*' || op == '/') && eq >= 2 && line[eq - 2] == op) op_len = 2;  // **= and //=
        std::string lhs = trim(line.substr(0, eq - op_len)), rhs = trim(subst(expand(trim(line.substr(eq + 1)))));
        if (!is_valid_identifier(lhs)) return false;
        rhs = unpack_stars(pick_items(camera_frame(choose(rhs))));  // zoomed_camera = self.zoomed_camera; frame = zoomed_camera.frame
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
                if (target && target->type == "ValueTracker" && (op == '*' || op == '/' || op == '%')) {  // __imul__, __itruediv__, __ifloordiv__, __imod__, __ipow__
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
            if (!loop_stack.empty()) for (size_t k : loop_stack) id += "_" + std::to_string(k);  // sq_2_3 in a nested loop
            else if (obj(id)) id = lhs + "_2";
            while (id != lhs && obj(id)) {
                size_t us = id.rfind('_');
                id = loop_stack.empty() ? id.substr(0, us + 1) + std::to_string(std::atoi(id.c_str() + us + 1) + 1) : id + "_";
            }
            mark_ = p.objects.size();
            if (object_statement(id + " = " + rhs, why)) {
                if (id == lhs) vars.erase(lhs);
                else { Var alias; alias.text = id; vars[lhs] = alias; }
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
                    while (!alias.text.empty() && alias.text.back() == '.') alias.text.pop_back();
                    // tg = d.generate_target(): generate_target returns d.target, so tg.shift(..) shapes the target
                    if (calls.size() == 1 && calls[0].name == "generate_target") { alias.text += ".target"; vars[lhs] = alias; return true; }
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
        if (starts_with(rhs, "lambda") && rhs.find(':') != std::string::npos) {
            size_t colon = rhs.find(':');
            for (auto& a : split_args(rhs.substr(6, colon - 6))) v.params.push_back(trim(a.substr(0, a.find('='))));
            v.is_lambda = true;
            v.text = trim(rhs.substr(colon + 1));
        } else if (val.kind == Value::Num) v.text = number_text(val.n);
        else if (val.kind == Value::Ident) {
            std::string base = val.s.substr(0, val.s.find('.'));
            if (color_value(val).empty() && !has_rate_func(val.s) && !obj(base) && val.s.find('.') == std::string::npos) return false;
            v.text = rhs;
        } else if (val.kind != Value::Fail) v.text = rhs;
        else if (Color cc; rhs.find('(') != std::string::npos && color_text(rhs, cc)) v.text = "\"" + cc.to_hex_nearest() + "\"";  // col = BLUE_E.darker(0.3)
        else if (number_of(rhs, n)) v.text = number_text(n);
        else if (vector_of(rhs, point)) v.text = "np.array([" + number_text(point.x) + ", " + number_text(point.y) + ", " + number_text(point.z) + "])";
        else if (looks_live(rhs) || is_list(rhs) || whole_bracket(rhs, '{')) v.text = rhs;
        else if (std::vector<double> numbers; array_value(rhs, numbers)) v.text = rhs;  // x = np.linspace(0, 1, 500): kept as it is written
        else {
            std::string base;
            if (!is_object_ref(rhs, &base) || !obj(base)) return false;
            v.text = rhs;
        }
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
            size_t end = close + 1, start = i;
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
        if (fn_depth_ == 0) { stmt_objects_ = p.objects.size(); stmt_steps_ = p.steps.size(); }
        if (gl) s.line = gl_names(s.line);
        if (starts_with(s.line, "self.bring_to_front(")) s.line = "self.add(" + s.line.substr(20);  // Scene.add moves it to the front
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
                else if (is_valid_identifier(name) && number_of(subst(line.substr(eq + 1)), n))  // dot.t = 0: state for an updater
                    line = trim(line.substr(0, dot)) + "." + setter_call(name, number_text(n));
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
                if (!w.empty() && number_of(w, n)) zoom_config["default_frame_stroke_width"] = n;
                if (!c.empty()) zoom_config["default_frame_stroke_color"] = unquote(c);
            } else if (k == "zoomed_camera_image_mobject_config") {
                std::string w = dict_value(v, "stroke_width"), c = dict_value(v, "stroke_color"), b = dict_value(v, "buff");
                if (!w.empty() && number_of(w, n)) zoom_config["display_frame_stroke_width"] = n;
                if (!c.empty()) zoom_config["display_frame_stroke_color"] = unquote(c);
                if (!b.empty() && number_of(b, n)) zoom_config["display_frame_buff"] = n;
            } else if (number_of(v, n)) zoom_config[k] = n;
            else if (vector_of(v, vec)) zoom_config[k] = json::array({vec.x, vec.y, vec.z});
        }
    }
    std::string zoomed(const std::string& line) {
        if (line.find("zoom") == std::string::npos) return line;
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
                    } else out += id + name.substr(4);
                    i = e;
                    hit = true;
                    break;
                }
            if (!hit) out += line[i++];
        }
        return out;
    }
    std::string camera_frame(const std::string& text) {
        static const std::string cam = "self.camera.";
        std::string line = zoomed(text);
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
        if (!items.empty() && !bind(h.substr(0, in), items[0])) { vars = saved; return false; }
        for (size_t k = 0; k < items.size() && !returning_; ++k) {
            if (!bind(h.substr(0, in), items[k])) break;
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
        for (size_t k = 0; k < 5000 && !returning_ && number_of(subst(cond), n) && n != 0; ++k) {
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
    bool truth(const std::string& cond, double& n) {
        std::string c = subst(cond);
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
            bool operator==(const Call& o) const { return text == o.text && plain == o.plain; }
            bool operator!=(const Call& o) const { return !(*this == o); }
        };
        std::vector<Call> calls;
        bool only_plain() const { for (auto& c : calls) if (!c.plain) return false; return !calls.empty(); }
        std::string chain(const std::string& self) const { std::string r = self; for (auto& c : calls) r += "." + c.chain; return r; }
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
        r.text = (a ? a->text : "None") + " if " + c + " else " + (b ? b->text : "None");
        return r;
    }
    int sym_depth_ = 0;
    std::string sym_expr(const std::string& x) { return camera_frame(fold_indices(choose(subst(expand(trim(x)))))); }
    bool sym_statement(const std::string& line, const std::string& self, Sym& st) {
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
        size_t eq = top_level_word(line, "=");
        if (eq != std::string::npos && eq > 0 && eq + 1 < line.size() && line[eq + 1] != '=' && std::string("!<>").find(line[eq - 1]) == std::string::npos) {
            char op = line[eq - 1];
            bool aug = op == '+' || op == '-' || op == '*' || op == '/';
            std::string lhs = trim(line.substr(0, aug ? eq - 1 : eq));
            size_t dot = lhs.rfind('.');
            if (dot != std::string::npos && dot > 0 && is_valid_identifier(lhs.substr(dot + 1))) {  // mob.t += dt: state kept on a mobject
                std::string owner = sym_expr(lhs.substr(0, dot)), name = lhs.substr(dot + 1), value = sym_expr(line.substr(eq + 1));
                bool mine = !self.empty() && trim(lhs.substr(0, dot)) == self;
                if (!mine && !(is_object_ref(owner) && obj(owner.substr(0, owner.find_first_of("[."))))) return false;
                if (aug) value = owner + "." + name + " " + op + " " + wrap(value);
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
                for (auto& n : names) if (!is_valid_identifier(n)) return false;
                if (names.size() < 2) return false;
                std::string value = sym_expr(line.substr(eq + 1));
                std::vector<std::string> items;
                if (whole_bracket(value, '[') || whole_bracket(value, '(')) items = split_args(value.substr(1, value.size() - 2));
                if (!items.empty() && items.size() != names.size()) return false;
                for (size_t k = 0; k < names.size(); ++k) {
                    Var item;
                    item.text = items.empty() ? wrap(value) + "[" + std::to_string(k) + "]" : trim(items[k]);
                    vars[names[k]] = item;
                }
                return true;
            }
            if (!is_valid_identifier(lhs)) return false;
            std::string rhs = sym_expr(line.substr(eq + 1));
            Var v;
            if (aug) {
                auto old = vars.find(lhs);
                if (old == vars.end() || old->second.is_lambda || old->second.is_function) return false;
                rhs = wrap(old->second.text) + " " + op + " " + wrap(rhs);
            }
            double n;
            if (!aug && starts_with(rhs, "lambda") && rhs.find(':') != std::string::npos) {
                size_t colon = rhs.find(':');
                for (auto& a : split_args(rhs.substr(6, colon - 6))) v.params.push_back(trim(a.substr(0, a.find('='))));
                v.is_lambda = true;
                v.text = trim(rhs.substr(colon + 1));
            } else v.text = number_of(rhs, n) ? number_text(n) : rhs;
            vars[lhs] = v;
            return true;
        }
        if (!self.empty() && starts_with(line, self + ".")) {  // mob.move_to(...)
            size_t pos = self.size() + 1;
            std::string method, args;
            if (!read_call(line, pos, method, args)) return false;
            Sym::Call c;
            c.plain = true;
            c.chain = sym_expr(line.substr(self.size() + 1));
            c.text = sym_expr(self) + "." + c.chain;
            st.calls.push_back(c);
            return true;
        }
        {   // other.set_stroke(opacity=1): a call on another object of the scene
            std::string text = sym_expr(line), target, method, args;
            if (split_method_call(text, target, method, args) && is_object_ref(target) && obj(target.substr(0, target.find_first_of("[.")))) {
                Sym::Call c;
                c.text = text;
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
        const auto vars_then = vars;
        vars = before;
        auto begins = [&](const Sym& s) { return s.calls.size() >= st.calls.size() && std::equal(st.calls.begin(), st.calls.end(), s.calls.begin()); };
        if (!sym_if(conds, bodies, k + 1, other) || !begins(then) || !begins(other) || then.returned != other.returned) {
            vars = before;
            return false;
        }
        for (size_t n = st.calls.size(), i = n, count = std::max(then.calls.size(), other.calls.size()); i < count; ++i)
            st.calls.push_back(either(i < then.calls.size() ? &then.calls[i] : nullptr, i < other.calls.size() ? &other.calls[i] : nullptr, c));
        for (auto& [name, v] : vars_then) {
            auto it = vars.find(name);
            if (it == vars.end()) vars[name] = v;
            else if (it->second.text != v.text && !v.is_lambda && !v.is_function && !it->second.is_lambda && !it->second.is_function)
                it->second.text = "(" + v.text + " if " + c + " else " + it->second.text + ")";
        }
        if (then.returned) {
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
            const std::string& line = L[i].line;
            if (j == i + 1) {
                if (!sym_statement(line, self, st)) return false;
                i = j;
                continue;
            }
            if (!starts_with(line, "if ") || line.back() != ':') return false;  // for, while, def, with
            std::vector<std::string> conds = {line.substr(3, line.size() - 4)};
            std::vector<std::function<bool(Sym&)>> bodies = {[&, i, j](Sym& s) { return sym_block(L, i + 1, j, self, s); }};
            while (j < b && !L[j].comment && L[j].indent == L[i].indent && (starts_with(L[j].line, "elif ") || L[j].line == "else:")) {
                size_t k = block_end(j), from = j;
                conds.push_back(L[j].line == "else:" ? "" : L[j].line.substr(5, L[j].line.size() - 6));
                bodies.push_back([&, from, k](Sym& s) { return sym_block(L, from + 1, k, self, s); });
                j = k;
            }
            if (!sym_if(conds, bodies, 0, st)) return false;
            i = j;
        }
        return true;
    }
    bool symbolic(const std::string& name, const std::vector<std::string>& values, Sym& st) {
        auto it = vars.find(name);
        if (it == vars.end() || sym_depth_ >= 16) return false;
        const Var f = it->second;
        const auto saved = vars;
        ++sym_depth_;
        for (size_t i = 0; i < values.size() && i < f.params.size(); ++i) {
            Var v;
            double n;
            v.text = number_of(values[i], n) ? number_text(n) : trim(values[i]);
            vars[f.params[i]] = v;
        }
        bool ok = sym_block(f.lines, 1, f.lines.size(), f.params.empty() ? "" : f.params[0], st);
        --sym_depth_;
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
        if (st.returned && st.calls.empty()) { result = st.ret; return true; }
        if (!st.returned && st.only_plain() && !values.empty()) {  // update(m): the calls on m
            result = st.chain(wrap(values[0]));
            return true;
        }
        return false;
    }
    // f given by name (always_redraw(get_dot), add_updater(update), axes.plot(signal)): the lambda that does the same
    bool function_lambda(const std::string& name, std::string& result) {
        const Var f = vars[name];
        std::vector<std::string> values;
        std::string params;
        for (size_t i = 0; i < f.params.size(); ++i) {
            if (!f.defaults[i].empty()) { values.push_back(subst(f.defaults[i])); continue; }
            if (values.size() != i) return false;  // a required parameter after an optional one
            values.push_back(f.params[i]);
            params += (params.empty() ? " " : ", ") + f.params[i];
        }
        Sym st;
        if (!symbolic(name, values, st)) return false;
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
        if (fn_depth_ >= 24) return false;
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
            if (obj(id)) {
                obj_class_[id] = f.ctor_of;
                for (auto& [k, v] : ctor_attrs_.back()) attrs_[id][k] = v;
            }
            ctor_stack_.pop_back();
            ctor_attrs_.pop_back();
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
            params.insert(n);
        }
        v.text = subst(trim(L[body[0]].line.substr(7)), params);
        vars[name] = v;
        return true;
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

    bool animation(const std::string& expr, AnimEntry& a, std::string& why) {
        auto& reg = Registry::get();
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
            size_t chain_start = pos;
            if (!read_call(expr, pos, method, args)) return false;
            bool chain = pos != expr.size();  // obj.animate.scale(2).shift(UP): the "animate" animation holds the calls as text
            auto* def = reg.animation(chain ? "animate" : "animate." + method);
            if (chain) {
                std::vector<MethodCall> calls;
                if (!def || !method_chain_from_python(expr.substr(chain_start), calls, &why)) return false;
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
            if (chain) a.params["methods"] = expr.substr(chain_start);
            else if (!read_call_args(def->params, args, {"mobject", "run_time", "rate_func", "lag_ratio", "extra_kwargs", "path_arc", "path_arc_axis", "path_func", "path_arc_centers"}, a.params, why,
                                     method, CallKind::Method))
                return false;
            check_refs(def->params, a.params);
            for (auto& o : split_args(opts)) {
                std::string k, v;
                json j;
                const ParamDef* d = split_keyword(o, k, v) ? def->param(k) : nullptr;
                if (d && (k == "run_time" || k == "rate_func" || k == "lag_ratio" || k == "path_arc" || k == "path_arc_axis" || k == "path_func" ||
                          k == "path_arc_centers") && to_param_json(*d, v, j)) a.params[k] = j;
                else add_extra(a.params, o);
            }
            return true;
        }
        size_t pos = 0;
        std::string type, args;
        if (!read_call(expr, pos, type, args) || pos != expr.size()) { why = "cannot read " + expr; return false; }
        size_t dot = type.rfind('.');
        if (dot != std::string::npos && is_valid_identifier(type.substr(0, dot))) {  // banner.expand(...)
            auto* md = reg.animation(type.substr(dot + 1));
            if (md && !md->mobject_method.empty()) {
                check_object(type.substr(0, dot));
                a.type = md->name;
                a.params = reg.default_params(md->params);
                a.params["mobject"] = type.substr(0, dot);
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
        if (!read_call_args(def->params, args, {}, a.params, why, type, CallKind::Animation)) return false;
        check_refs(def->params, a.params);
        return true;
    }

    bool play_statement(const std::string& args, std::string& why) {
        Step st;
        st.kind = StepKind::Play;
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
                std::string n = val.s;
                for (auto prefix : {"rate_functions.", "rf.", "manim.rate_functions."})
                    if (starts_with(n, prefix)) n = n.substr(std::string(prefix).size());
                if (val.kind != Value::Ident || !has_rate_func(n)) return false;
                st.group_rate_func = n;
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
        for (auto& arg : top) if (!keywords(arg)) positional.push_back(arg);
        if (positional.size() == 1) {
            // LaggedStart(a, b, lag_ratio=r) / AnimationGroup(a, b): a staggered step
            size_t pos = 0;
            std::string name, inner;
            const std::string& only = positional[0];
            if (read_call(only, pos, name, inner) && pos == only.size() &&
                (name == "LaggedStart" || name == "AnimationGroup")) {
                st.lag_ratio = name == "LaggedStart" ? 0.05 : 0.0;  // Manim's defaults
                positional.clear();
                in_group = true;
                for (auto& arg : split_args(inner)) if (!keywords(arg)) positional.push_back(arg);
                in_group = false;
                if (!outer_lag.empty()) { std::string k, v; split_keyword(outer_lag, k, v); st.lag_ratio = eval(v).n; outer_lag.clear(); }
                if (positional.size() < 2 && st.lag_ratio > 0) { why = "LaggedStart of one animation"; return false; }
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
        if (!outer_lag.empty()) shared.push_back(outer_lag);
        for (auto& e : positional) {
            AnimEntry a;
            if (!animation(e, a, why)) return false;
            for (auto& kw : shared) {  // play(..., rate_func=linear) applies to every animation
                std::string k, v;
                split_keyword(kw, k, v);
                auto* def = Registry::get().animation(a.type);
                const ParamDef* d = def ? def->param(k) : nullptr;
                json j;
                if (d && to_param_json(*d, v, j)) a.params[k] = j;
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
        std::string target = arg(0, fn == "turn_animation_into_updater" || fn == "cycle_animation" ? "animation" : "mobject", "");
        if (target.empty()) return "";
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
            return target + ".add_updater(lambda mob, dt: mob.shift(dt * (" + rate + ") * " + unit + "))";
        }
        if (fn == "always_rotate") {
            if (!target_of(target)) return "";
            std::string rate = arg(1, "rate", "20 * DEGREES"), more;
            for (auto& [k, v] : kw) if (k != "mobject" && k != "rate") more += ", " + k + "=" + v;
            return target + ".add_updater(lambda mob, dt: mob.rotate(dt * (" + rate + ")" + more + "))";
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
            auto call = [&](const std::string& a) {  // f_always: the arguments are functions, called at every frame
                if (fn == "always") return a;
                std::string t = trim(a);
                if (t.empty() || t.back() == ')' || t.rfind("lambda", 0) == 0) return a;
                return a + "()";
            };
            std::string call_args;
            for (size_t i = 1; i < pos.size(); ++i) call_args += (call_args.empty() ? "" : ", ") + call(pos[i]);
            for (auto& [k, v] : kw) call_args += (call_args.empty() ? "" : ", ") + k + "=" + call(v);
            return owner + ".add_updater(lambda mob: mob." + method + "(" + call_args + "))";
        }
        if (fn == "turn_animation_into_updater" || fn == "cycle_animation") {
            AnimEntry e;
            std::string why2;
            auto* saved_out = t_diag.out;  // the animation is read by an importer that knows no objects: its typo check is no use here
            t_diag.out = nullptr;
            bool read = animation_from_python(target, e, &why2);
            t_diag.out = saved_out;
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
        if (!is_valid_identifier(left) || !obj(left) || obj(left)->type != "VGroup" || right.empty()) return "";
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
    std::string group_operators(const std::string& line) {
        {   // d["k"] = mob  is  d.add({"k": mob})  (VDict.__setitem__ is add_key_value_pair)
            size_t br = line.find('[');
            if (br != std::string::npos && br > 0 && is_valid_identifier(trim(line.substr(0, br))) && obj(trim(line.substr(0, br))) &&
                obj(trim(line.substr(0, br)))->type == "VDict") {
                size_t close = match_bracket(line, br);
                if (close != std::string::npos) {
                    std::string rest = trim(line.substr(close + 1));
                    if (rest.size() > 1 && rest[0] == '=' && rest[1] != '=')
                        return trim(line.substr(0, br)) + ".add({" + trim(line.substr(br + 1, close - br - 1)) + ": " + trim(rest.substr(1)) + "})";
                }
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
        if (!def || !def->mobject_method.empty()) return false;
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
        std::string line = line_in;
        if (std::string helper = updater_helper(line); !helper.empty()) line = helper;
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
            if (at != std::string::npos && at > 0 && line.find('=') == std::string::npos) {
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
                    calls.push_back(name + rest.substr(open, close - open + 1));
                    pos = close + 1;
                    if (pos < rest.size()) { if (rest[pos] != '.') ok = false; else ++pos; }
                }
                if (ok && !calls.empty()) {
                    for (auto& c : calls) statement(raw_text, owner + ".add_updater(lambda mob: mob." + c + ", call_updater=True)");
                    return;
                }
            }
        }
        if (p.special_3d) line = special_scene_helpers(line);
        line = group_operators(line);
        if (starts_with(line, "self.add_updater(") && line.back() == ')' && match_bracket(line, 16) == line.size() - 1) {
            // Scene.add_updater(lambda dt: dot.shift(dt * RIGHT)): a scene updater that works on one object is that object's updater
            // (the scene's run at every frame of a play / wait, after the mobjects' own)
            std::string body = trim(line.substr(17, line.size() - 18));
            if (starts_with(body, "lambda dt:")) {
                std::string call = trim(body.substr(10));
                size_t dot = call.find('.');
                if (dot != std::string::npos && is_valid_identifier(call.substr(0, dot)) && obj(call.substr(0, dot))) {
                    line = call.substr(0, dot) + ".add_updater(lambda mob, dt: mob" + call.substr(dot) + ")";
                    note("line " + std::to_string(t_diag.line) + ": self.add_updater(lambda dt: ...) is an updater of '" + call.substr(0, dot) +
                         "' here (it only runs while that object is in the scene)");
                }
            }
        }
        if (starts_with(line, "self.camera.background_color")) {
            size_t eq = line.find('=');
            std::string c = eq == std::string::npos ? "" : color_value(eval(trim(line.substr(eq + 1))));
            if (!c.empty()) { p.background = c; return; }
            keep_as_code(raw_text, "background colour is not a plain colour");
            return;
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
                if (play_statement(args, why)) return;
            } else if (k == "wait" || k == "pause" || k == "wait_until") {
                // wait(duration=1, stop_condition=None, frozen_frame=None) / pause(duration=1) / wait_until(stop_condition, max_time=60)
                auto parts = split_args(args);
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
                    } else if (name == "frozen_frame") {
                        std::string t = trim(v);
                        if (t == "True") frozen = 1; else if (t == "False") frozen = 0; else if (t == "None") frozen = -1; else { ok = false; break; }
                    } else { ok = false; break; }
                }
                if (ok) {
                    if (has_condition) note("line " + std::to_string(t_diag.line) + ": " + (k == "wait_until" ? "wait_until(" : "wait(") +
                                            "stop_condition) cannot be evaluated here: the wait lasts its full " + number_text(dur) + " s");
                    auto& ws = new_step(StepKind::Wait);
                    ws.duration = dur;
                    ws.frozen_frame = frozen;
                    ws.stop_condition = has_condition;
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
                for (auto& i : ids) {  // self.add(chart, chart.get_bar_labels()): an object made right there
                    std::string base, made;
                    size_t paren = i.find('(');  // only a method of an object of the script: chart.get_bar_labels()
                    std::string head = paren == std::string::npos ? "" : i.substr(0, paren);
                    if (head.find('.') != std::string::npos && obj(head.substr(0, head.find_first_of("[."))) && !is_object_ref(i, &base) && inline_object(i, made)) i = made;
                    else if (k == "add" && paren != std::string::npos && !trim(i).empty() && std::isupper((unsigned char)trim(i)[0]) && inline_object(trim(i), made)) i = made;  // self.add(Circle())
                }
                if (ids_known(ids)) {
                    bool whole = true;
                    for (auto& i : ids) whole &= obj(i) != nullptr;
                    if (k == "add" && p.steps.empty() && whole) {  // visible from the start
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
        MethodCall call;
        call.name = name;
        call.params = Registry::get().default_params(md->params);
        if (!read_call_args(md->params, args, {}, call.params, w, name, CallKind::Method)) return fail(w);
        out.push_back(call);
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
    std::string w;
    bool ok = false;
    try { ok = im.object_statement("redrawn = " + trim(expr), w) && !im.p.objects.empty(); } catch (...) { t_hooks = before; throw; }
    t_hooks = before;
    if (ok) out = im.p.objects;
    if (why) *why = w.empty() && !ok ? "cannot read " + expr : w;
    return ok;
}

bool python_value(const std::string& text, bool vector, json& out) {
    ParamDef d;
    d.kind = vector ? PK::Vec3 : PK::Float;
    return to_param_json(d, text, out) && !out.is_null();
}

bool animation_from_python(const std::string& expr, AnimEntry& out, std::string* why) {
    Importer im;
    im.notes = nullptr;
    std::string w;
    bool ok = im.animation(trim(expr), out, w);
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
    t_progress_lines = (int)std::count(source.begin(), source.end(), '\n') + 1;
    t_progress_furthest = 0;
    Importer im;
    im.notes = notes;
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
    hooks.object_type = [&im](const std::string& id) { auto* o = im.obj(id); return o ? o->type : std::string(); };
    hooks.inline_object = [&im](const std::string& expr, std::string& id) { return im.inline_object(expr, id); };
    struct HookScope {
        ImportHooks* prev;
        explicit HookScope(ImportHooks* h) : prev(t_hooks) { t_hooks = h; }
        ~HookScope() { t_hooks = prev; }
    } hook_scope(&hooks);
    int line_no = 0;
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
    auto flush_outside = [&] {  // a function defined outside the scene class
        if (outside.size() >= 2 && !im.simple_def(outside, 0, outside.size())) im.full_def(outside, 0, outside.size());
        outside.clear();
    };

    const std::string code = join_triple_quoted(source);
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
        {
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
                if (starts_with(line, "def ") && (method_indent < 0 || indent <= method_indent)) {
                    method_indent = indent;
                    size_t e = 4;
                    while (e < line.size() && is_ident_char(line[e])) ++e;
                    std::string name = line.substr(4, e - 4);
                    if (name == "construct" && scene_cls.empty()) { scene_cls = cls; method = nullptr; }
                    else { method = &scanned[cls].methods[name]; method->clear(); method->push_back(s); }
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
        if (!in_construct) {
            if (starts_with(line, "from manimlib") || starts_with(line, "import manimlib")) {
                im.gl = true;
                im.note("a ManimGL script (manimlib): read as Manim Community, where ShowCreation is Create, Tex is MathTex, TexText is Tex");
            }
            if (starts_with(line, "config.")) {
                size_t eq = line.find('=');
                Value v = eq == std::string::npos ? Value() : eval(trim(line.substr(eq + 1)));
                std::string key = trim(line.substr(7, eq == std::string::npos ? std::string::npos : eq - 7));
                if (v.kind == Value::Num) {
                    if (key == "pixel_width") im.p.pixel_width = (int)std::lround(v.n);
                    else if (key == "pixel_height") im.p.pixel_height = (int)std::lround(v.n);
                    else if (key == "frame_rate") im.p.fps = std::max(1, (int)std::lround(v.n));
                    else if (key == "frame_width" && v.n > 0) im.p.frame_width = v.n;
                    else if (key == "frame_height" && v.n > 0) im.p.frame_height = v.n;
                    else if (key == "background_opacity") im.p.background_opacity = std::clamp(v.n, 0.0, 1.0);
                } else if (key == "transparent" && v.kind == Value::Bool) {
                    if (v.b) im.p.background_opacity = 0;
                } else if (key == "background_color") {
                    std::string c = color_value(v);
                    if (!c.empty()) im.p.background = c;
                    else im.note("config.background_color is not a plain colour: the background stays black");
                }
                static const std::vector<std::string> keys = {
                    "pixel_width", "pixel_height", "frame_rate", "frame_width", "frame_height", "background_color", "background_opacity",
                    "media_dir", "quality", "verbosity", "disable_caching", "preview", "renderer", "format", "transparent"};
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
            } else if (!found_construct && !line.empty() && !starts_with(line, "from ") && !starts_with(line, "import ")) {
                // R = 2 and def f(x): return ... before the scene: known to the statements of construct()
                Importer::SrcLine s;
                s.rel = s.line = line; s.indent = indent; s.no = line_no;
                if (indent > 0 && line.find("__init__(") != std::string::npos && !starts_with(line, "def ")) im.read_zoom_config(line);
                if (indent == 0) flush_outside();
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
                }
            }
            continue;
        }
        if (body_indent < 0) body_indent = indent;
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
    {   // the helper methods of the scene class (and of the classes it extends) are functions: self.make_title(...);
        // every other class is a mobject of the script
        std::set<std::string> scene_classes;
        for (std::string c = scene_cls; !c.empty() && scanned.count(c) && !scene_classes.count(c); c = scanned[c].base) scene_classes.insert(c);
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
    im.run(body, 0, body.size());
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
    out = im.p;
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
