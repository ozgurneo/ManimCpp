#include "py_syntax.h"

#include "core/math.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <functional>
#include <mutex>
#include <set>
#include <unordered_map>

namespace mc::py {

const char* op_text(Op op) {
    switch (op) {
        case Op::Add: return "+"; case Op::Sub: return "-"; case Op::Mul: return "*"; case Op::Div: return "/";
        case Op::FloorDiv: return "//"; case Op::Mod: return "%"; case Op::Pow: return "**"; case Op::MatMul: return "@";
        case Op::And: return "&"; case Op::Or: return "|"; case Op::Xor: return "^"; case Op::Shl: return "<<"; case Op::Shr: return ">>";
        case Op::Eq: return "=="; case Op::Ne: return "!="; case Op::Lt: return "<"; case Op::Le: return "<="; case Op::Gt: return ">";
        case Op::Ge: return ">="; case Op::Is: return "is"; case Op::IsNot: return "is not"; case Op::In: return "in";
        case Op::NotIn: return "not in"; case Op::Neg: return "-"; case Op::Pos: return "+"; case Op::Inv: return "~"; case Op::Not: return "not ";
        default: return "";
    }
}

namespace {
std::mutex g_names_mu;
std::unordered_map<std::string, int>& name_table() { static std::unordered_map<std::string, int> t; return t; }
std::deque<std::string>& name_list() { static std::deque<std::string> l; return l; }
}  // namespace
int name_id(const std::string& name) {
    std::lock_guard<std::mutex> l(g_names_mu);
    auto [it, made] = name_table().emplace(name, (int)name_list().size());
    if (made) name_list().push_back(name);
    return it->second;
}
const std::string& id_name(int id) {
    std::lock_guard<std::mutex> l(g_names_mu);
    return name_list()[(size_t)id];
}

std::string float_repr(double x) {
    if (std::isnan(x)) return "nan";
    if (std::isinf(x)) return x > 0 ? "inf" : "-inf";
    char buf[40];
    int digits = 1;
    // (most numbers are short: tried upwards from a guess, the shortest text that gives the number again)
    std::snprintf(buf, sizeof buf, "%.15e", x);
    if (std::strtod(buf, nullptr) != x) { std::snprintf(buf, sizeof buf, "%.16e", x); digits = 17; }
    else {
        const char* e = std::strchr(buf, 'e');
        const char* p = e - 1;
        while (*p == '0') --p;
        digits = 0;
        for (const char* q = buf; q <= p; ++q) digits += *q >= '0' && *q <= '9';
        if (digits < 1) digits = 1;
    }
    std::string s(buf);
    size_t e = s.find('e');
    int exp10 = std::atoi(s.c_str() + e + 1);
    std::string sign = s[0] == '-' ? "-" : "", d;
    for (size_t k = 0; k < e; ++k) if (s[k] >= '0' && s[k] <= '9') d += s[k];
    d = d.substr(0, (size_t)digits);
    while (d.size() > 1 && d.back() == '0') d.pop_back();
    if (exp10 < -4 || exp10 >= 16) {
        std::string m = d.substr(0, 1) + (d.size() > 1 ? "." + d.substr(1) : "");
        char ex[12];
        std::snprintf(ex, sizeof ex, "e%c%02d", exp10 < 0 ? '-' : '+', std::abs(exp10));
        return sign + m + ex;
    }
    if (exp10 < 0) return sign + "0." + std::string((size_t)(-exp10 - 1), '0') + d;
    if ((int)d.size() <= exp10 + 1) return sign + d + std::string((size_t)(exp10 + 1) - d.size(), '0') + ".0";
    return sign + d.substr(0, (size_t)exp10 + 1) + "." + d.substr((size_t)exp10 + 1);
}

std::string str_repr(const std::string& s) {
    char q = s.find('\'') != std::string::npos && s.find('"') == std::string::npos ? '"' : '\'';
    std::string out(1, q);
    for (char ch : s) {
        unsigned char c = (unsigned char)ch;
        if (ch == q || ch == '\\') { out += '\\'; out += ch; }
        else if (ch == '\n') out += "\\n";
        else if (ch == '\t') out += "\\t";
        else if (ch == '\r') out += "\\r";
        else if (c < 32 || c == 127) { char b[8]; std::snprintf(b, sizeof b, "\\x%02x", c); out += b; }
        else out += ch;
    }
    return out + q;
}

namespace {

enum class Tk : uint8_t { Name, Num, Str, Op, Newline, Indent, Dedent, End };
struct Token {
    Tk t;
    std::string s;  // Str: the text between the quotes, not yet decoded
    int line;
    size_t begin, end;
    bool raw = false, f = false;
};

[[noreturn]] void bad(int line, const std::string& what) { throw Unsupported("line " + std::to_string(line) + ": " + what); }

bool name_start(char c) { return std::isalpha((unsigned char)c) || c == '_' || (unsigned char)c >= 128; }
bool name_char(char c) { return name_start(c) || std::isdigit((unsigned char)c); }

// The end of a string that starts at `q` (its first quote): the position after the closing quote.
size_t string_end(const std::string& s, size_t q, bool f, int line, size_t& from, size_t& to) {
    char c = s[q];
    bool three = s.compare(q, 3, std::string(3, c)) == 0;
    size_t p = q + (three ? 3 : 1);
    from = p;
    int depth = 0;
    while (p < s.size()) {
        if (s[p] == '\\') { p += 2; continue; }
        if (f && depth == 0 && s[p] == '{' && p + 1 < s.size() && s[p + 1] == '{') { p += 2; continue; }
        if (f && s[p] == '{') { ++depth; ++p; continue; }
        if (f && s[p] == '}' && depth > 0) { --depth; ++p; continue; }
        if (s[p] == c && (!three || s.compare(p, 3, std::string(3, c)) == 0)) {
            // (Python 3.12: the same quote may be used inside the braces)
            if (depth > 0 && !three) { size_t a, b; p = string_end(s, p, false, line, a, b); continue; }
            to = p;
            return p + (three ? 3 : 1);
        }
        if (s[p] == '\n' && !three) break;
        ++p;
    }
    bad(line, "a string without an end");
}

std::vector<Token> tokens(const std::string& s) {
    std::vector<Token> out;
    std::vector<int> indents{0};
    size_t p = 0;
    int line = 1, depth = 0;
    bool fresh = true;  // at the start of a line
    if (s.compare(0, 3, "\xEF\xBB\xBF") == 0) p = 3;
    while (true) {
        if (fresh && depth == 0) {
            int col = 0;
            size_t q = p;
            while (q < s.size() && (s[q] == ' ' || s[q] == '\t' || s[q] == '\f')) { col = s[q] == '\t' ? (col / 8 + 1) * 8 : col + 1; ++q; }
            if (q >= s.size()) { p = q; }
            else if (s[q] == '\n') { p = q + 1; ++line; continue; }
            else if (s[q] == '#') { while (q < s.size() && s[q] != '\n') ++q; p = q; if (p < s.size()) { ++p; ++line; } continue; }
            else {
                p = q;
                if (col > indents.back()) { indents.push_back(col); out.push_back({Tk::Indent, "", line, p, p}); }
                while (col < indents.back()) { indents.pop_back(); out.push_back({Tk::Dedent, "", line, p, p}); }
                if (col != indents.back()) bad(line, "the indentation does not fit");
            }
            fresh = false;
        }
        while (p < s.size() && (s[p] == ' ' || s[p] == '\t' || s[p] == '\f')) ++p;
        if (p >= s.size()) break;
        char c = s[p];
        if (c == '#') { while (p < s.size() && s[p] != '\n') ++p; continue; }
        if (c == '\\' && p + 1 < s.size() && s[p + 1] == '\n') { p += 2; ++line; continue; }
        if (c == '\n') {
            if (depth == 0) { out.push_back({Tk::Newline, "", line, p, p}); fresh = true; }
            ++p; ++line;
            continue;
        }
        size_t b = p;
        if (name_start(c) || c == '"' || c == '\'') {
            size_t q = p;
            while (q < s.size() && name_char(s[q])) ++q;
            std::string word = s.substr(p, q - p);
            bool prefix = q < s.size() && (s[q] == '"' || s[q] == '\'') && word.size() <= 2;
            for (char w : word) if (!std::strchr("rRbBfFuU", w)) prefix = false;
            if (prefix) {
                Token t{Tk::Str, "", line, b, 0};
                for (char w : word) {
                    if (w == 'b' || w == 'B') bad(line, "bytes");
                    t.raw |= w == 'r' || w == 'R';
                    t.f |= w == 'f' || w == 'F';
                }
                size_t from = 0, to = 0;
                p = string_end(s, q, t.f, line, from, to);
                t.s = s.substr(from, to - from);
                t.end = p;
                for (size_t k = b; k < p; ++k) line += s[k] == '\n';
                out.push_back(std::move(t));
                continue;
            }
            p = q;
            out.push_back({Tk::Name, word, line, b, p});
            continue;
        }
        if (std::isdigit((unsigned char)c) || (c == '.' && p + 1 < s.size() && std::isdigit((unsigned char)s[p + 1]))) {
            std::string n;
            if (c == '0' && p + 1 < s.size() && std::strchr("xXbBoO", s[p + 1])) {
                n = s.substr(p, 2);
                p += 2;
                while (p < s.size() && (std::isalnum((unsigned char)s[p]) || s[p] == '_')) { if (s[p] != '_') n += s[p]; ++p; }
            } else {
                while (p < s.size()) {
                    char d = s[p];
                    if (std::isdigit((unsigned char)d) || d == '.') n += d;
                    else if (d == '_') {}
                    else if ((d == 'e' || d == 'E') && p + 1 < s.size() &&
                             (std::isdigit((unsigned char)s[p + 1]) || ((s[p + 1] == '-' || s[p + 1] == '+') && p + 2 < s.size() && std::isdigit((unsigned char)s[p + 2])))) {
                        n += d; n += s[++p];
                    } else break;
                    ++p;
                }
                if (p < s.size() && (s[p] == 'j' || s[p] == 'J')) { n += 'j'; ++p; }  // (read, not worked out: it may be in a plotted function)
            }
            out.push_back({Tk::Num, n, line, b, p});
            continue;
        }
        static const char* ops[] = {"**=", "//=", ">>=", "<<=", "...", "**", "//", ">>", "<<", "<=", ">=", "==", "!=", "->", "+=", "-=", "*=", "/=",
                                    "%=", "&=", "|=", "^=", "@=", ":="};
        std::string o(1, c);
        for (const char* x : ops) if (s.compare(p, std::strlen(x), x) == 0) { o = x; break; }
        if (o.size() == 1 && !std::strchr("+-*/%@&|^~<>()[]{},:.;=", c)) bad(line, std::string("the character ") + c);
        if (std::strchr("([{", o[0])) ++depth;
        if (std::strchr(")]}", o[0])) --depth;
        p += o.size();
        out.push_back({Tk::Op, o, line, b, p});
    }
    if (!out.empty() && out.back().t != Tk::Newline) out.push_back({Tk::Newline, "", line, p, p});
    while (indents.size() > 1) { indents.pop_back(); out.push_back({Tk::Dedent, "", line, p, p}); }
    out.push_back({Tk::End, "", line, p, p});
    return out;
}

void put_utf8(std::string& out, unsigned long c) {
    if (c < 0x80) out += (char)c;
    else if (c < 0x800) { out += (char)(0xC0 | (c >> 6)); out += (char)(0x80 | (c & 63)); }
    else if (c < 0x10000) { out += (char)(0xE0 | (c >> 12)); out += (char)(0x80 | ((c >> 6) & 63)); out += (char)(0x80 | (c & 63)); }
    else { out += (char)(0xF0 | (c >> 18)); out += (char)(0x80 | ((c >> 12) & 63)); out += (char)(0x80 | ((c >> 6) & 63)); out += (char)(0x80 | (c & 63)); }
}

std::string decode(const std::string& s, bool raw, int line) {
    if (raw) return s;
    std::string out;
    for (size_t p = 0; p < s.size(); ++p) {
        if (s[p] != '\\' || p + 1 >= s.size()) { out += s[p]; continue; }
        char c = s[++p];
        auto hex = [&](int n) {
            std::string h = s.substr(p + 1, (size_t)n);
            p += (size_t)n;
            put_utf8(out, std::strtoul(h.c_str(), nullptr, 16));
        };
        switch (c) {
            case '\n': break;
            case 'n': out += '\n'; break; case 't': out += '\t'; break; case 'r': out += '\r'; break;
            case 'a': out += '\a'; break; case 'b': out += '\b'; break; case 'f': out += '\f'; break; case 'v': out += '\v'; break;
            case '\\': case '\'': case '"': out += c; break;
            case 'x': hex(2); break; case 'u': hex(4); break; case 'U': hex(8); break;
            case 'N': bad(line, "\\N{...}");
            case '0': case '1': case '2': case '3': case '4': case '5': case '6': case '7': {
                unsigned long v = 0;
                size_t n = 0;
                while (n < 3 && p < s.size() && s[p] >= '0' && s[p] <= '7') { v = v * 8 + (unsigned long)(s[p] - '0'); ++p; ++n; }
                --p;
                put_utf8(out, v);
                break;
            }
            default: out += '\\'; out += c;
        }
    }
    return out;
}

const std::set<std::string>& keywords() {
    static const std::set<std::string> k{"False", "None", "True", "and", "as", "assert", "async", "await", "break", "class", "continue", "def", "del",
        "elif", "else", "except", "finally", "for", "from", "global", "if", "import", "in", "is", "lambda", "nonlocal", "not", "or", "pass", "raise",
        "return", "try", "while", "with", "yield"};
    return k;
}

struct Parser {
    std::vector<Token> t;
    size_t p = 0;
    int base_line = 0;  // for the expressions of f-strings
    bool inner = false;

    const Token& at(size_t k = 0) const { return t[std::min(p + k, t.size() - 1)]; }
    int line() const { return at().line + base_line; }
    bool op(const char* s, size_t k = 0) const { return at(k).t == Tk::Op && at(k).s == s; }
    bool word(const char* s, size_t k = 0) const { return at(k).t == Tk::Name && at(k).s == s; }
    bool take(const char* s) {
        if ((at().t == Tk::Op || (at().t == Tk::Name && keywords().count(s))) && at().s == s) { ++p; return true; }
        return false;
    }
    void need(const char* s) { if (!take(s)) bad(line(), std::string("expected '") + s + "'"); }
    std::string name() {
        if (at().t != Tk::Name || keywords().count(at().s)) bad(line(), "expected a name");
        return t[p++].s;
    }
    NodeP make(K k) const {
        auto n = std::make_shared<Node>();
        n->k = k;
        n->line = line();
        n->begin = inner ? 0 : at().begin;
        return n;
    }
    NodeP done(NodeP n) const { n->end = inner || p == 0 ? 0 : t[p - 1].end; return n; }
    NodeP over(K k, const NodeP& first) const {  // a node that starts where `first` does
        auto n = make(k);
        n->line = first->line;
        n->begin = first->begin;
        n->a.push_back(first);
        return n;
    }

    // ---------------------------------------------------------------- expressions
    NodeP test() {  // no walrus, no tuple
        if (word("lambda")) {
            auto n = make(K::Lambda);
            ++p;
            n->params = params(":");
            need(":");
            n->a.push_back(test());
            return done(n);
        }
        auto e = disjunction();
        if (word("if")) {
            auto n = make(K::IfExp);
            n->begin = e->begin; n->line = e->line;
            ++p;
            auto c = disjunction();
            need("else");
            auto f = test();
            n->a = {c, e, f};
            return done(n);
        }
        return e;
    }
    NodeP named() {
        auto e = test();
        if (op(":=")) {
            if (e->k != K::Name) bad(line(), ":=");
            auto n = over(K::Walrus, e);
            ++p;
            n->a.push_back(test());
            return done(n);
        }
        return e;
    }
    NodeP star_or_named() {
        if (op("*")) { auto n = make(K::Star); ++p; n->a.push_back(binary(0)); return done(n); }
        return named();
    }
    bool ends() const {  // nothing more of a tuple follows
        if (at().t == Tk::Newline || at().t == Tk::End) return true;
        if (at().t == Tk::Op) {
            static const std::set<std::string> e{")", "]", "}", "=", ":", ";", "+=", "-=", "*=", "/=", "//=", "%=", "**=", "&=", "|=", "^=", "@=", ">>=", "<<="};
            return e.count(at().s) > 0;
        }
        return word("in") || word("for") || word("if");
    }
    NodeP tuple_or(NodeP first) {
        if (!op(",")) return first;
        auto n = over(K::Tuple, first);
        while (take(",")) { if (ends()) break; n->a.push_back(star_or_named()); }
        return done(n);
    }
    NodeP expressions() {
        if (word("await")) bad(line(), at().s);
        if (word("yield")) {
            auto n = make(K::Yield);
            ++p;
            n->is_int = take("from");
            if (n->is_int || !ends()) n->a.push_back(tuple_or(star_or_named()));
            return done(n);
        }
        return tuple_or(star_or_named());
    }
    static bool mark_yields(const NodeP& n) {
        if (!n || n->k == K::Def || n->k == K::Lambda || n->k == K::Class) return false;
        bool any = n->k == K::Yield;
        for (auto* v : {&n->a, &n->b, &n->c, &n->d}) for (auto& x : *v) any |= mark_yields(x);
        return n->yields = any;
    }

    NodeP disjunction() { return logic("or", Op::Or, [this] { return logic("and", Op::And, [this] { return inversion(); }); }); }
    template <class F> NodeP logic(const char* w, Op o, F next) {
        auto e = next();
        if (!word(w)) return e;
        auto n = over(K::Bool, e);
        n->op = o;
        while (take(w)) n->a.push_back(next());
        return done(n);
    }
    NodeP inversion() {
        if (word("not")) { auto n = make(K::Un); n->op = Op::Not; ++p; n->a.push_back(inversion()); return done(n); }
        auto e = binary(0);
        auto next = [&]() -> Op {
            if (at().t == Tk::Op) {
                static const std::pair<const char*, Op> c[] = {{"==", Op::Eq}, {"!=", Op::Ne}, {"<", Op::Lt}, {"<=", Op::Le}, {">", Op::Gt}, {">=", Op::Ge}};
                for (auto& [s, o] : c) if (at().s == s) { ++p; return o; }
                return Op::None;
            }
            if (word("in")) { ++p; return Op::In; }
            if (word("not") && word("in", 1)) { p += 2; return Op::NotIn; }
            if (word("is")) { ++p; if (take("not")) return Op::IsNot; return Op::Is; }
            return Op::None;
        };
        if (no_in && word("in")) return e;  // `for x in ...`: the target
        Op o = next();
        if (o == Op::None) return e;
        auto n = over(K::Compare, e);
        while (o != Op::None) { n->ops.push_back(o); n->a.push_back(binary(0)); o = next(); }
        return done(n);
    }
    bool no_in = false;

    NodeP binary(int level) {
        static const std::vector<std::vector<std::pair<const char*, Op>>> levels{
            {{"|", Op::Or}}, {{"^", Op::Xor}}, {{"&", Op::And}}, {{"<<", Op::Shl}, {">>", Op::Shr}}, {{"+", Op::Add}, {"-", Op::Sub}},
            {{"*", Op::Mul}, {"/", Op::Div}, {"//", Op::FloorDiv}, {"%", Op::Mod}, {"@", Op::MatMul}}};
        if (level == (int)levels.size()) return unary();
        auto e = binary(level + 1);
        for (;;) {
            Op o = Op::None;
            if (at().t == Tk::Op) for (auto& [s, x] : levels[(size_t)level]) if (at().s == s) o = x;
            if (o == Op::None) return e;
            auto n = over(K::Bin, e);
            n->op = o;
            ++p;
            n->a.push_back(binary(level + 1));
            e = done(n);
        }
    }
    // One level of brackets, signs or powers takes about 5 KB of stack, and a thread has 512 KB on macOS: 60 levels at most
    struct Nested {
        static int& depth() { static thread_local int d = 0; return d; }
        Nested() { ++depth(); }
        ~Nested() { --depth(); }
        Nested(const Nested&) = delete;
        Nested& operator=(const Nested&) = delete;
    };
    NodeP unary() {
        const Nested level;
        if (Nested::depth() > 60 || mc::stack_used() > mc::kStackForNesting) bad(line(), "very many brackets in each other");
        Op o = op("-") ? Op::Neg : op("+") ? Op::Pos : op("~") ? Op::Inv : Op::None;
        if (o != Op::None) { auto n = make(K::Un); n->op = o; ++p; n->a.push_back(unary()); return done(n); }
        auto e = primary();
        if (op("**")) { auto n = over(K::Bin, e); n->op = Op::Pow; ++p; n->a.push_back(unary()); return done(n); }
        return e;
    }
    NodeP primary() {
        auto e = atom();
        for (;;) {
            if (op(".")) {
                auto n = over(K::Attr, e);
                ++p;
                n->s = name();
                n->id = name_id(n->s);
                e = done(n);
            } else if (op("(")) {
                auto n = over(K::Call, e);
                ++p;
                arguments(*n);
                e = done(n);
            } else if (op("[")) {
                auto n = over(K::Index, e);
                ++p;
                n->a.push_back(subscript());
                need("]");
                e = done(n);
            } else return e;
        }
    }
    void arguments(Node& n) {
        bool keep = no_in;
        no_in = false;
        while (!op(")")) {
            if (op("**")) { auto k = make(K::Keyword); ++p; k->a.push_back(test()); n.c.push_back(done(k)); }
            else if (at().t == Tk::Name && op("=", 1) && !keywords().count(at().s)) {
                auto k = make(K::Keyword);
                k->s = at().s;
                p += 2;
                k->a.push_back(test());
                n.c.push_back(done(k));
            } else {
                auto x = star_or_named();
                if (word("for")) x = comprehension(K::GenExp, x, nullptr, x->begin);
                n.b.push_back(x);
            }
            if (!take(",")) break;
        }
        need(")");
        no_in = keep;
    }
    NodeP subscript() {
        bool keep = no_in;
        no_in = false;
        auto one = [&]() -> NodeP {
            if (op("*")) bad(line(), "a star in an index");
            auto n = make(K::Slice);
            NodeP x;
            if (!op(":")) { x = named(); if (!op(":")) return x; }
            n->a = {x, nullptr, nullptr};
            need(":");
            if (!op(":") && !op("]") && !op(",")) n->a[1] = test();
            if (take(":") && !op("]") && !op(",")) n->a[2] = test();
            return done(n);
        };
        auto first = one();
        if (op(",")) {
            auto n = over(K::Tuple, first);
            while (take(",")) { if (op("]")) break; n->a.push_back(one()); }
            first = done(n);
        }
        no_in = keep;
        return first;
    }
    NodeP comprehension(K kind, NodeP element, NodeP value, size_t begin) {
        auto n = make(kind);
        n->line = element->line;
        n->begin = begin;
        n->a.push_back(element);
        if (value) n->a.push_back(value);
        while (word("for")) {
            auto f = make(K::CompFor);
            ++p;
            f->a.push_back(target());
            need("in");
            f->a.push_back(disjunction());
            while (take("if")) {
                auto c = disjunction();
                if (op(":=")) { auto w = over(K::Walrus, c); ++p; w->a.push_back(test()); c = done(w); }
                f->b.push_back(c);
            }
            n->c.push_back(done(f));
        }
        if (word("async")) bad(line(), "async");
        return done(n);
    }
    NodeP target() {
        bool keep = no_in;
        no_in = true;
        auto e = tuple_or(star_or_named());
        no_in = keep;
        return e;
    }
    NodeP atom() {
        auto n = make(K::Const);
        const Token& k = at();
        bool keep = no_in;
        if (k.t == Tk::Num) {
            n->k = K::Num;
            ++p;
            const std::string& s = k.s;
            if (s.size() > 1 && s.back() == 'j') { n->num = std::strtod(s.c_str(), nullptr); n->s = "j"; }
            else if (s.size() > 1 && s[0] == '0' && std::isalpha((unsigned char)s[1])) {
                int base = s[1] == 'x' || s[1] == 'X' ? 16 : s[1] == 'b' || s[1] == 'B' ? 2 : 8;
                if (s.size() > 17 && base == 16) bad(k.line, "a very large number");
                n->is_int = true;
                n->i = std::strtoll(s.c_str() + 2, nullptr, base);
            } else if (s.find_first_of(".eE") == std::string::npos) {
                if (s.size() > 18) bad(k.line, "a very large number");
                n->is_int = true;
                n->i = std::strtoll(s.c_str(), nullptr, 10);
            } else n->num = std::strtod(s.c_str(), nullptr);
            return done(n);
        }
        if (k.t == Tk::Str) return strings();
        if (k.t == Tk::Name) {
            if (k.s == "None" || k.s == "True" || k.s == "False") { n->s = k.s; ++p; return done(n); }
            if (keywords().count(k.s)) bad(line(), "'" + k.s + "' here");
            n->k = K::Name;
            n->s = k.s;
            n->id = name_id(k.s);
            ++p;
            return done(n);
        }
        if (op("...")) { n->s = "..."; ++p; return done(n); }
        if (op("(")) {
            size_t begin = n->begin;
            ++p;
            no_in = false;
            NodeP e;
            if (op(")")) { n->k = K::Tuple; e = n; }
            else {
                if (word("yield")) { e = expressions(); no_in = keep; need(")"); return e; }
                e = star_or_named();
                if (word("for")) e = comprehension(K::GenExp, e, nullptr, begin);
                else e = tuple_or(e);
            }
            no_in = keep;
            need(")");
            // (a node in brackets begins at the bracket: the text of a lambda ends before a bracket that is not its own)
            if (e->k == K::Tuple || e->k == K::GenExp) { e->begin = begin; done(e); return e; }
            auto copy = std::make_shared<Node>(*e);
            copy->begin = begin;
            return done(copy);
        }
        if (op("[")) {
            ++p;
            no_in = false;
            n->k = K::List;
            if (!op("]")) {
                auto e = star_or_named();
                if (word("for")) n = comprehension(K::ListComp, e, nullptr, n->begin);
                else {
                    n->a.push_back(e);
                    while (take(",")) { if (op("]")) break; n->a.push_back(star_or_named()); }
                }
            }
            no_in = keep;
            need("]");
            return done(n);
        }
        if (op("{")) {
            ++p;
            no_in = false;
            n->k = K::Dict;
            if (!op("}")) {
                auto pair = [&] {
                    if (take("**")) { n->a.push_back(nullptr); n->b.push_back(binary(0)); return; }
                    n->a.push_back(test());
                    need(":");
                    n->b.push_back(test());
                };
                if (op("**")) pair();
                else {
                    auto e = star_or_named();
                    if (take(":")) {
                        auto v = test();
                        if (word("for")) { n = comprehension(K::DictComp, e, v, n->begin); no_in = keep; need("}"); return done(n); }
                        n->a.push_back(e);
                        n->b.push_back(v);
                    } else {
                        if (word("for")) n = comprehension(K::SetComp, e, nullptr, n->begin);
                        else {
                            n->k = K::Set;
                            n->a.push_back(e);
                            while (take(",")) { if (op("}")) break; n->a.push_back(star_or_named()); }
                        }
                        no_in = keep;
                        need("}");
                        return done(n);
                    }
                }
                while (take(",")) { if (op("}")) break; pair(); }
            }
            no_in = keep;
            need("}");
            return done(n);
        }
        bad(line(), "not an expression");
    }

    NodeP strings() {
        auto n = make(K::Str);
        bool f = false;
        std::vector<NodeP> parts;
        auto text = [&](const std::string& s) {
            if (s.empty()) return;
            if (!parts.empty() && parts.back()->k == K::Str) { parts.back()->s += s; return; }
            auto x = make(K::Str);
            x->s = s;
            parts.push_back(x);
        };
        while (at().t == Tk::Str) {
            const Token k = at();
            ++p;
            if (!k.f) { text(decode(k.s, k.raw, k.line)); continue; }
            f = true;
            pieces(k.s, k.raw, k.line + base_line, false, parts, text);
        }
        if (!f) { for (auto& x : parts) n->s += x->s; return done(n); }
        n->k = K::FStr;
        n->a = parts;
        return done(n);
    }
    template <class T> void pieces(const std::string& s, bool raw, int ln, bool spec, std::vector<NodeP>& parts, T& text) {
        std::string plain;
        auto flush = [&] { text(decode(plain, raw, ln)); plain.clear(); };
        for (size_t q = 0; q < s.size();) {
            if (s[q] == '\\' && !raw && q + 1 < s.size()) { plain += s[q]; plain += s[q + 1]; q += 2; continue; }
            if (s[q] == '{' && q + 1 < s.size() && s[q + 1] == '{' && !spec) { plain += '{'; q += 2; continue; }
            if (s[q] == '}') { plain += '}'; q += q + 1 < s.size() && s[q + 1] == '}' ? 2 : 1; continue; }
            if (s[q] != '{') { plain += s[q++]; continue; }
            flush();
            size_t b = ++q;
            int depth = 0;
            for (; q < s.size(); ++q) {
                char c = s[q];
                if (c == '\'' || c == '"') { size_t x, y; q = string_end(s, q, false, ln, x, y) - 1; continue; }
                if (std::strchr("([{", c)) ++depth;
                else if (depth > 0 && std::strchr(")]}", c)) --depth;
                else if (depth == 0 && (c == '}' || c == ':' || (c == '!' && q + 1 < s.size() && s[q + 1] != '='))) break;
            }
            if (q >= s.size()) bad(ln, "an f-string without an end");
            std::string e = s.substr(b, q - b);
            size_t last = e.find_last_not_of(" \t\n");
            if (last == std::string::npos) bad(ln, "an empty expression in an f-string");
            const bool said = e[last] == '=' && (last == 0 || !std::strchr("=!<>", e[last - 1]));  // f"{x=}": the expression too
            if (said) { text(e); e.resize(last); }
            Parser sub;
            sub.inner = true;
            sub.base_line = ln - 1;
            sub.t = tokens("(" + e + ")");
            auto v = make(K::FVal);
            v->a.push_back(sub.expressions());
            if (sub.at().t != Tk::Newline) bad(ln, "an expression in an f-string");
            if (s[q] == '!') { v->s = s.substr(q + 1, 1); q += 2; }
            else if (said && s[q] != ':') v->s = "r";
            if (q < s.size() && s[q] == ':') {
                size_t from = ++q;
                for (depth = 0; q < s.size(); ++q) {
                    if (s[q] == '{') ++depth;
                    else if (s[q] == '}' && depth-- == 0) break;
                }
                auto sp = make(K::FStr);
                auto add = [&](const std::string& x) {
                    if (x.empty()) return;
                    auto y = make(K::Str);
                    y->s = x;
                    sp->a.push_back(y);
                };
                std::string inner_text = s.substr(from, q - from);
                if (inner_text.find('{') == std::string::npos) add(inner_text);
                else pieces_spec(inner_text, raw, ln, sp->a, add);
                v->b.push_back(sp);
            }
            if (q >= s.size() || s[q] != '}') bad(ln, "an f-string");
            ++q;
            parts.push_back(v);
        }
        flush();
    }
    // (a function of its own: the format may hold {expressions}, not formats of formats)
    void pieces_spec(const std::string& s, bool, int ln, std::vector<NodeP>& parts, const std::function<void(const std::string&)>& text);

    std::vector<Param> params(const char* end) {
        std::vector<Param> out;
        bool keyword_only = false;
        while (!op(end)) {
            if (take("/")) { if (!take(",")) break; continue; }
            Param q;
            if (take("**")) q.kind = Param::DoubleStar;
            else if (take("*")) {
                if (take(",")) { keyword_only = true; continue; }
                q.kind = Param::Star;
                keyword_only = true;
            } else if (keyword_only) q.kind = Param::KeywordOnly;
            q.name = name();
            q.id = name_id(q.name);
            if (end[0] == ')' && take(":")) test();  // the annotation
            if (take("=")) q.fallback = test();
            out.push_back(std::move(q));
            if (!take(",")) break;
        }
        return out;
    }

    // ---------------------------------------------------------------- statements
    std::vector<NodeP> block() {
        need(":");
        std::vector<NodeP> out;
        if (at().t != Tk::Newline) { simple(out); return out; }
        ++p;
        if (at().t != Tk::Indent) bad(line(), "expected an indented block");
        ++p;
        while (at().t != Tk::Dedent && at().t != Tk::End) statement(out);
        if (at().t == Tk::Dedent) ++p;
        return out;
    }
    void simple(std::vector<NodeP>& out) {
        for (;;) {
            out.push_back(small());
            if (take(";")) { if (at().t == Tk::Newline) { ++p; return; } continue; }
            if (at().t != Tk::Newline) bad(line(), "a statement");
            ++p;
            return;
        }
    }
    NodeP small() {
        auto n = make(K::Pass);
        if (at().t == Tk::Name) {
            const std::string w = at().s;
            if (w == "pass") { ++p; return n; }
            if (w == "break") { ++p; n->k = K::Break; return n; }
            if (w == "continue") { ++p; n->k = K::Continue; return n; }
            if (w == "return") { ++p; n->k = K::Return; if (!ends()) n->a.push_back(expressions()); return done(n); }
            if (w == "global" || w == "nonlocal") {
                ++p;
                n->k = w == "global" ? K::Global : K::Nonlocal;
                do n->names.push_back(name()); while (take(","));
                return n;
            }
            if (w == "del") { ++p; n->k = K::Del; auto e = expressions(); if (e->k == K::Tuple) n->a = e->a; else n->a = {e}; return done(n); }
            if (w == "assert") { ++p; n->k = K::Assert; n->a.push_back(test()); if (take(",")) n->a.push_back(test()); return done(n); }
            if (w == "raise") { ++p; n->k = K::Raise; if (!ends()) { n->a.push_back(test()); if (take("from")) test(); } return done(n); }
            if (w == "import") {
                ++p;
                n->k = K::Import;
                do {
                    std::string m = name(), first = m;
                    while (take(".")) m += "." + name();
                    bool as = take("as");
                    n->names.push_back(m);
                    n->names.push_back(as ? name() : first);
                    n->names.push_back(as ? "as" : "");
                } while (take(","));
                return done(n);
            }
            if (w == "from") {
                ++p;
                n->k = K::From;
                while (op(".") || op("...")) { n->s += at().s; ++p; }
                if (!word("import")) { n->s += name(); while (take(".")) n->s += "." + name(); }
                need("import");
                if (take("*")) { n->names = {"*", "*"}; return done(n); }
                bool br = take("(");
                do {
                    if (br && op(")")) break;
                    std::string m = name();
                    n->names.push_back(m);
                    n->names.push_back(take("as") ? name() : m);
                } while (take(","));
                if (br) need(")");
                return done(n);
            }
        }
        auto e = expressions();
        if (op("=")) {
            n->k = K::Assign;
            n->a.push_back(e);
            while (take("=")) n->a.push_back(expressions());
            n->b.push_back(n->a.back());
            n->a.pop_back();
            return done(n);
        }
        if (op(":")) {  // x: int = 3
            ++p;
            test();
            if (e->k == K::Name) n->names.push_back(e->s);
            if (!take("=")) return done(n);
            n->k = K::Assign;
            n->a.push_back(e);
            n->b.push_back(expressions());
            return done(n);
        }
        static const std::pair<const char*, Op> aug[] = {{"+=", Op::Add}, {"-=", Op::Sub}, {"*=", Op::Mul}, {"/=", Op::Div}, {"//=", Op::FloorDiv},
            {"%=", Op::Mod}, {"**=", Op::Pow}, {"@=", Op::MatMul}, {"&=", Op::And}, {"|=", Op::Or}, {"^=", Op::Xor}, {"<<=", Op::Shl}, {">>=", Op::Shr}};
        for (auto& [s, o] : aug) if (op(s)) {
            ++p;
            n->k = K::AugAssign;
            n->op = o;
            n->a.push_back(e);
            n->b.push_back(expressions());
            return done(n);
        }
        n->k = K::Expr;
        n->a.push_back(e);
        return done(n);
    }
    // match x: is written as the if / elif it stands for. A case is a condition; the names it gives are put with :=
    int matches = 0;
    NodeP leaf(K k, const std::string& s) const {
        auto n = make(k);
        n->begin = 0;
        n->s = s;
        if (k == K::Name) n->id = name_id(s);
        return n;
    }
    NodeP whole(long long i) const { auto n = leaf(K::Num, ""); n->is_int = true; n->i = i; return n; }
    NodeP with(K k, std::vector<NodeP> a, Op op = Op::None) const { auto n = leaf(k, ""); n->a = std::move(a); n->op = op; if (k == K::Compare) n->ops = {op}; return n; }
    NodeP call(const char* f, NodeP x, NodeP y = nullptr) const { auto n = with(K::Call, {leaf(K::Name, f)}); n->b.push_back(std::move(x)); if (y) n->b.push_back(std::move(y)); return n; }
    NodeP gives(const std::string& to, const NodeP& x) const { return with(K::Bool, {with(K::Walrus, {leaf(K::Name, to), x}), leaf(K::Const, "True")}, Op::Or); }
    NodeP pattern(const NodeP& x) {
        NodeP c = one_pattern(x);
        while (take("|")) c = with(K::Bool, {c, one_pattern(x)}, Op::Or);
        if (take("as")) c = with(K::Bool, {c, gives(name(), x)}, Op::And);
        return c;
    }
    NodeP one_pattern(const NodeP& x) {
        if (op("(") || op("[")) {
            const char* close = op("(") ? ")" : "]";
            ++p;
            bool several = false;
            NodeP c = sequence(x, close, several);
            need(close);
            return c;
        }
        if (op("{")) bad(line(), "a dict in a case");
        if (at().t == Tk::Name && !keywords().count(at().s) && !op(".", 1)) {
            if (op("(", 1)) bad(line(), "a class in a case");
            const std::string n = name();
            return n == "_" ? leaf(K::Const, "True") : gives(n, x);
        }
        const bool constant = word("None") || word("True") || word("False");
        const bool keep = no_in;
        no_in = true;
        auto v = bitwise_free();
        no_in = keep;
        return with(K::Compare, {x, v}, constant ? Op::Is : Op::Eq);
    }
    NodeP bitwise_free() {  // a number, a text, a dotted name
        auto v = op("-") ? nullptr : primary();
        if (!v) { auto n = make(K::Un); ++p; n->op = Op::Neg; n->a.push_back(primary()); v = done(n); }
        return v;
    }
    // the patterns up to `close`: one without a comma stands for itself in round brackets
    NodeP sequence(const NodeP& x, const std::string& close, bool& several) {
        const size_t begin = p;
        int depth = 0;
        several = close == "]";
        size_t count = 0, star = std::string::npos;
        for (size_t q = p; at(q - p).t != Tk::End && at(q - p).t != Tk::Newline; ++q) {
            const Token& k = at(q - p);
            if (k.t != Tk::Op && !(k.t == Tk::Name && k.s == "if" && close == ":")) continue;
            if (depth == 0 && (k.s == close || k.s == "if")) break;
            if (k.s == "(" || k.s == "[" || k.s == "{") ++depth;
            else if (k.s == ")" || k.s == "]" || k.s == "}") --depth;
            else if (depth == 0 && k.s == ",") several = true;
        }
        p = begin;
        if (!several) return pattern(x);
        std::vector<NodeP> parts;
        auto item = [&](long long i) { return with(K::Index, {x, whole(i)}); };
        std::vector<std::pair<size_t, std::string>> rest;
        std::vector<std::pair<size_t, size_t>> later;  // the ones behind *rest: the token they start at, their place
        auto ends_here = [&] { return op(close.c_str()) || word("if"); };
        while (!ends_here()) {
            if (take("*")) { if (star != std::string::npos) bad(line(), "two stars in a case"); star = count; rest.push_back({count, name()}); }
            else {
                if (star != std::string::npos) later.push_back({p, count});
                parts.push_back(pattern(star == std::string::npos ? item((long long)count) : x));  // (behind the star: read again below)
                if (star != std::string::npos) parts.pop_back();
            }
            ++count;
            if (!take(",")) break;
        }
        const size_t after = p;
        const long long least = (long long)(star == std::string::npos ? count : count - 1);
        for (auto& [from, place] : later) { p = from; parts.push_back(pattern(item((long long)place - (long long)count))); }
        p = after;
        for (auto& [place, to] : rest) if (to != "_") {
            auto cut = with(K::Slice, {whole((long long)place), with(K::Bin, {call("len", x), whole(least - (long long)place)}, Op::Sub), nullptr});
            parts.push_back(gives(to, call("list", with(K::Index, {x, cut}))));
        }
        auto c = with(K::Bool, {call("isinstance", x, with(K::Tuple, {leaf(K::Name, "list"), leaf(K::Name, "tuple")})),
                                with(K::Compare, {call("len", x), whole(least)}, star == std::string::npos ? Op::Eq : Op::Ge)}, Op::And);
        c->a.insert(c->a.end(), parts.begin(), parts.end());
        return c;
    }
    bool match_statement(std::vector<NodeP>& out) {
        const size_t begin = p;
        if (at(1).t == Tk::Newline || (at(1).t == Tk::Op && !op("(", 1) && !op("[", 1) && !op("-", 1) && !op("{", 1))) return false;
        ++p;
        auto subject = expressions();
        if (!op(":") || at(1).t != Tk::Newline || at(2).t != Tk::Indent || !word("case", 3)) { p = begin; return false; }
        p += 3;
        const std::string x = "match_subject_" + std::to_string(++matches);
        auto set = with(K::Assign, {leaf(K::Name, x)});
        set->b.push_back(subject);
        out.push_back(set);
        std::vector<NodeP>* to = &out;
        while (word("case")) {
            auto n = make(K::If);
            ++p;
            bool several = false;
            NodeP c = sequence(leaf(K::Name, x), ":", several);
            if (take("if")) c = with(K::Bool, {c, named()}, Op::And);
            n->a.push_back(c);
            n->b = block();
            to->push_back(n);
            to = &n->c;
        }
        if (at().t != Tk::Dedent) bad(line(), "expected a case");
        ++p;
        return true;
    }
    void statement(std::vector<NodeP>& out) {
        if (at().t == Tk::Newline) { ++p; return; }
        auto n = make(K::Pass);
        std::vector<NodeP> decorators;
        while (op("@")) { ++p; decorators.push_back(named()); if (at().t != Tk::Newline) bad(line(), "a decorator"); ++p; }
        if (at().t == Tk::Name) {
            const std::string w = at().s;
            if (w == "if" || w == "while") { out.push_back(condition()); return; }
            if (w == "match" && match_statement(out)) return;
            if (w == "for") {
                ++p;
                n->k = K::For;
                n->a.push_back(target());
                need("in");
                n->a.push_back(expressions());
                n->b = block();
                if (take("else")) n->c = block();
                out.push_back(n);
                return;
            }
            if (w == "def") {
                ++p;
                n->k = K::Def;
                n->s = name();
                n->id = name_id(n->s);
                need("(");
                n->params = params(")");
                need(")");
                if (take("->")) test();
                n->b = block();
                for (auto& s : n->b) n->yields |= mark_yields(s);
                n->c = decorators;
                done(n);
                out.push_back(n);
                return;
            }
            if (w == "class") {
                ++p;
                n->k = K::Class;
                n->s = name();
                n->id = name_id(n->s);
                if (take("(")) {
                    while (!op(")")) {
                        if (op("*") || op("**") || (at().t == Tk::Name && op("=", 1))) bad(line(), "a class with keywords");
                        n->a.push_back(test());
                        if (!take(",")) break;
                    }
                    need(")");
                }
                n->b = block();
                n->c = decorators;
                out.push_back(n);
                return;
            }
            if (w == "try") {
                ++p;
                n->k = K::Try;
                n->b = block();
                while (word("except")) {
                    auto h = make(K::Handler);
                    ++p;
                    if (op("*")) bad(line(), "except*");
                    if (!op(":")) h->a.push_back(test());
                    if (take("as")) { h->s = name(); h->id = name_id(h->s); }
                    h->b = block();
                    n->a.push_back(h);
                }
                if (take("else")) n->c = block();
                if (take("finally")) n->d = block();
                out.push_back(n);
                return;
            }
            if (w == "with") {
                ++p;
                n->k = K::With;
                do {
                    n->a.push_back(test());
                    n->c.push_back(take("as") ? target() : nullptr);
                } while (take(","));
                n->b = block();
                out.push_back(n);
                return;
            }
            if (w == "async") bad(line(), "'" + w + "'");
        }
        if (!decorators.empty()) bad(line(), "a decorator");
        simple(out);
    }
    NodeP condition() {
        auto n = make(word("while") ? K::While : K::If);
        ++p;
        n->a.push_back(named());
        n->b = block();
        if (n->k == K::If && word("elif")) { n->c.push_back(condition()); return n; }
        if (take("else")) n->c = block();
        return n;
    }
};

void Parser::pieces_spec(const std::string& s, bool raw, int ln, std::vector<NodeP>& parts, const std::function<void(const std::string&)>& text) {
    auto add = [&](const std::string& x) { text(x); };
    pieces(s, raw, ln, true, parts, add);
}

// ------------------------------------------------------------------------------------------------ back to text (ast.unparse)
enum { P_TUPLE = 1, P_TEST, P_OR, P_AND, P_NOT, P_CMP, P_BOR, P_BXOR, P_BAND, P_SHIFT, P_ARITH, P_TERM, P_FACTOR, P_POWER, P_ATOM };
int level(Op o) {
    switch (o) {
        case Op::Or: return P_BOR; case Op::Xor: return P_BXOR; case Op::And: return P_BAND; case Op::Shl: case Op::Shr: return P_SHIFT;
        case Op::Add: case Op::Sub: return P_ARITH; case Op::Pow: return P_POWER;
        default: return P_TERM;
    }
}
std::string un(const NodeP& n, int around);
std::string un_list(const std::vector<NodeP>& v) {
    std::string s;
    for (auto& x : v) s += (s.empty() ? "" : ", ") + un(x, P_TEST);
    return s;
}
std::string un_params(const std::vector<Param>& ps) {
    std::string s;
    bool star = false;
    for (auto& q : ps) {
        if (!s.empty()) s += ", ";
        if (q.kind == Param::Star) star = true;
        if (q.kind == Param::KeywordOnly && !star) { s += "*, "; star = true; }
        s += (q.kind == Param::Star ? "*" : q.kind == Param::DoubleStar ? "**" : "") + q.name + (q.fallback ? "=" + un(q.fallback, P_TEST) : "");
    }
    return s;
}
std::string un_fstring(const Node& n) {
    std::string s;
    for (auto& x : n.a) {
        if (x->k == K::Str) { for (char c : x->s) { s += c; if (c == '{' || c == '}') s += c; } continue; }
        std::string e = un(x->a[0], P_TEST + 1);
        s += "{" + std::string(e[0] == '{' ? " " : "") + e + (x->s.empty() ? "" : "!" + x->s) + (x->b.empty() ? "" : ":" + un_fstring(*x->b[0])) + "}";
    }
    return s;
}
std::string un(const NodeP& n, int around) {
    auto br = [&](int mine, const std::string& s) { return mine < around ? "(" + s + ")" : s; };
    switch (n->k) {
        case K::Num: return n->s == "j" ? float_repr(n->num) + "j" : n->is_int ? std::to_string(n->i) : float_repr(n->num);
        case K::Str: return str_repr(n->s);
        case K::FStr: {
            std::string s = un_fstring(*n);
            char q = s.find('\'') == std::string::npos ? '\'' : '"';
            return std::string("f") + q + s + q;
        }
        case K::Name: case K::Const: return n->s;
        case K::Tuple: return "(" + un_list(n->a) + (n->a.size() == 1 ? ",)" : ")");
        case K::List: return "[" + un_list(n->a) + "]";
        case K::Set: return "{" + un_list(n->a) + "}";
        case K::Dict: {
            std::string s;
            for (size_t k = 0; k < n->a.size(); ++k)
                s += (k ? ", " : "") + (n->a[k] ? un(n->a[k], P_TEST) + ": " + un(n->b[k], P_TEST) : "**" + un(n->b[k], P_BOR));
            return "{" + s + "}";
        }
        case K::Bin: {
            int l = level(n->op);
            bool power = n->op == Op::Pow;
            return br(l, un(n->a[0], power ? l + 1 : l) + " " + op_text(n->op) + " " + un(n->a[1], power ? l : l + 1));
        }
        case K::Un: { int l = n->op == Op::Not ? P_NOT : P_FACTOR; return br(l, op_text(n->op) + un(n->a[0], l)); }
        case K::Bool: {
            int l = n->op == Op::Or ? P_OR : P_AND;
            std::string s;
            for (auto& x : n->a) s += (s.empty() ? "" : n->op == Op::Or ? " or " : " and ") + un(x, l + 1);
            return br(l, s);
        }
        case K::Compare: {
            std::string s = un(n->a[0], P_CMP + 1);
            for (size_t k = 0; k < n->ops.size(); ++k) s += std::string(" ") + op_text(n->ops[k]) + " " + un(n->a[k + 1], P_CMP + 1);
            return br(P_CMP, s);
        }
        case K::IfExp: return br(P_TEST, un(n->a[1], P_TEST + 1) + " if " + un(n->a[0], P_TEST + 1) + " else " + un(n->a[2], P_TEST));
        case K::Lambda: { std::string ps = un_params(n->params); return br(P_TEST, "lambda" + (ps.empty() ? "" : " " + ps) + ": " + un(n->a[0], P_TEST)); }
        case K::Call: {
            std::string s = un_list(n->b);
            if (n->b.size() == 1 && n->c.empty() && n->b[0]->k == K::GenExp) return un(n->a[0], P_ATOM) + s;
            for (auto& x : n->c) s += (s.empty() ? "" : ", ") + (x->s.empty() ? "**" : x->s + "=") + un(x->a[0], P_TEST);
            return un(n->a[0], P_ATOM) + "(" + s + ")";
        }
        case K::Attr: {
            std::string s = un(n->a[0], P_ATOM);
            return s + (n->a[0]->k == K::Num && n->a[0]->is_int ? " ." : ".") + n->s;
        }
        case K::Index: {
            const auto& i = n->a[1];
            std::string s = i->k == K::Tuple && !i->a.empty() ? un_list(i->a) + (i->a.size() == 1 ? "," : "") : un(i, P_TEST);
            return un(n->a[0], P_ATOM) + "[" + s + "]";
        }
        case K::Slice:
            return (n->a[0] ? un(n->a[0], P_TEST) : "") + ":" + (n->a[1] ? un(n->a[1], P_TEST) : "") + (n->a[2] ? ":" + un(n->a[2], P_TEST) : "");
        case K::Star: return "*" + un(n->a[0], P_BOR);
        case K::ListComp: case K::SetComp: case K::GenExp: case K::DictComp: {
            std::string s = un(n->a[0], P_TEST) + (n->k == K::DictComp ? ": " + un(n->a[1], P_TEST) : "");
            for (auto& f : n->c) {
                s += " for " + un(f->a[0], P_TUPLE) + " in " + un(f->a[1], P_TEST + 1);
                for (auto& c : f->b) s += " if " + un(c, P_TEST + 1);
            }
            return n->k == K::ListComp ? "[" + s + "]" : n->k == K::GenExp ? "(" + s + ")" : "{" + s + "}";
        }
        case K::Walrus: return "(" + n->a[0]->s + " := " + un(n->a[1], P_ATOM) + ")";
        default: throw Unsupported("an expression");
    }
}

}  // namespace

std::string unparse(const NodeP& e) { return un(e, P_TEST); }
std::string unparse_statements(const std::vector<NodeP>& st, int indent) {
    const std::string in(4 * (size_t)indent, ' ');
    std::string s;
    for (auto& p : st) {
        const Node& n = *p;
        auto block = [&](const std::string& head, const std::vector<NodeP>& b) { s += in + head + ":\n" + unparse_statements(b, indent + 1); };
        auto rest = [&](const std::vector<NodeP>& b) { if (!b.empty()) block("else", b); };
        switch (n.k) {
            case K::Expr: s += in + unparse(n.a[0]) + "\n"; break;
            case K::Assign: s += in; for (auto& t : n.a) s += unparse(t) + " = "; s += unparse(n.b[0]) + "\n"; break;
            case K::AugAssign: s += in + unparse(n.a[0]) + " " + op_text(n.op) + "= " + unparse(n.b[0]) + "\n"; break;
            case K::If: block("if " + unparse(n.a[0]), n.b); rest(n.c); break;
            case K::While: block("while " + unparse(n.a[0]), n.b); rest(n.c); break;
            case K::For: block("for " + unparse(n.a[0]) + " in " + unparse(n.a[1]), n.b); rest(n.c); break;
            case K::Def: if (!n.c.empty()) throw Unsupported("a decorator here"); block("def " + n.s + "(" + un_params(n.params) + ")", n.b); break;
            case K::Return: s += in + "return" + (n.a.empty() ? "" : " " + unparse(n.a[0])) + "\n"; break;
            case K::Pass: s += in + "pass\n"; break;
            case K::Break: s += in + "break\n"; break;
            case K::Continue: s += in + "continue\n"; break;
            case K::Raise: s += in + "raise" + (n.a.empty() ? "" : " " + unparse(n.a[0])) + "\n"; break;
            case K::Try:
                block("try", n.b);
                for (auto& h : n.a) block("except" + (h->a.empty() || !h->a[0] ? "" : " " + unparse(h->a[0])) + (h->s.empty() ? "" : " as " + h->s), h->b);
                rest(n.c);
                if (!n.d.empty()) block("finally", n.d);
                break;
            default: throw Unsupported("this statement in a function that is written out");
        }
    }
    return s;
}

std::string unparse_statement(const NodeP& n, int indent) {
    const std::string start = "\n" + std::string((size_t)indent, ' ');
    auto open = [](const NodeP& e) { return e->k == K::Tuple && e->a.size() > 1 ? un_list(e->a) : un(e, P_TEST); };  // a, b
    auto block = [&](const std::vector<NodeP>& b) { std::string s; for (auto& x : b) s += unparse_statement(x, indent + 4); return s; };
    std::string s = start;
    switch (n->k) {
        case K::Expr: return s + un(n->a[0], P_TEST);
        case K::Assign: for (auto& t : n->a) s += open(t) + " = "; return s + open(n->b[0]);
        case K::AugAssign: return s + un(n->a[0], P_TEST) + " " + op_text(n->op) + "= " + un(n->b[0], P_TEST);
        case K::Return: return s + (n->a.empty() ? "return" : "return " + open(n->a[0]));
        case K::Pass: return s + "pass";
        case K::Global: case K::Nonlocal:
            s += n->k == K::Global ? "global " : "nonlocal ";
            for (size_t k = 0; k < n->names.size(); ++k) s += (k ? ", " : "") + n->names[k];
            return s;
        case K::For: return s + "for " + open(n->a[0]) + " in " + un(n->a[1], P_TEST) + ":" + block(n->b);
        case K::If:
            s += "if " + un(n->a[0], P_TEST) + ":" + block(n->b);
            if (n->c.size() == 1 && n->c[0]->k == K::If) return s + start + "el" + unparse_statement(n->c[0], indent).substr(start.size());
            return n->c.empty() ? s : s + start + "else:" + block(n->c);
        default: throw Unsupported("a statement");
    }
}

std::vector<NodeP> parse(const std::string& source) {
    std::string s;
    s.reserve(source.size());
    for (char c : source) if (c != '\r') s += c;
    Parser q;
    q.t = tokens(s);
    std::vector<NodeP> out;
    while (q.at().t != Tk::End) q.statement(out);
    return out;
}

}  // namespace mc::py
