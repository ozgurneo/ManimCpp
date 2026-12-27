// Manim's named colours. Generated from manim 0.22.1; more are registered at
// runtime from data/manim_api.json when Manim adds new ones.
#include <stdexcept>
#include "math.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <mutex>

namespace mc {

static std::vector<std::pair<std::string, std::string>>& table() {
    static std::vector<std::pair<std::string, std::string>> t = {
    {"BLACK", "#000000"},
    {"BLUE", "#58C4DD"},
    {"BLUE_A", "#C7E9F1"},
    {"BLUE_B", "#9CDCEB"},
    {"BLUE_C", "#58C4DD"},
    {"BLUE_D", "#29ABCA"},
    {"BLUE_E", "#236B8E"},
    {"DARKER_GRAY", "#222222"},
    {"DARKER_GREY", "#222222"},
    {"DARK_BLUE", "#236B8E"},
    {"DARK_BROWN", "#8B4513"},
    {"DARK_GRAY", "#444444"},
    {"DARK_GREY", "#444444"},
    {"GOLD", "#F0AC5F"},
    {"GOLD_A", "#F7C797"},
    {"GOLD_B", "#F9B775"},
    {"GOLD_C", "#F0AC5F"},
    {"GOLD_D", "#E1A158"},
    {"GOLD_E", "#C78D46"},
    {"GRAY", "#888888"},
    {"GRAY_A", "#DDDDDD"},
    {"GRAY_B", "#BBBBBB"},
    {"GRAY_BROWN", "#736357"},
    {"GRAY_C", "#888888"},
    {"GRAY_D", "#444444"},
    {"GRAY_E", "#222222"},
    {"GREEN", "#83C167"},
    {"GREEN_A", "#C9E2AE"},
    {"GREEN_B", "#A6CF8C"},
    {"GREEN_C", "#83C167"},
    {"GREEN_D", "#77B05D"},
    {"GREEN_E", "#699C52"},
    {"GREY", "#888888"},
    {"GREY_A", "#DDDDDD"},
    {"GREY_B", "#BBBBBB"},
    {"GREY_BROWN", "#736357"},
    {"GREY_C", "#888888"},
    {"GREY_D", "#444444"},
    {"GREY_E", "#222222"},
    {"LIGHTER_GRAY", "#DDDDDD"},
    {"LIGHTER_GREY", "#DDDDDD"},
    {"LIGHT_BROWN", "#CD853F"},
    {"LIGHT_GRAY", "#BBBBBB"},
    {"LIGHT_GREY", "#BBBBBB"},
    {"LIGHT_PINK", "#DC75CD"},
    {"LOGO_BLACK", "#343434"},
    {"LOGO_BLUE", "#525893"},
    {"LOGO_GREEN", "#87C2A5"},
    {"LOGO_RED", "#E07A5F"},
    {"LOGO_WHITE", "#ECE7E2"},
    {"MAROON", "#C55F73"},
    {"MAROON_A", "#ECABC1"},
    {"MAROON_B", "#EC92AB"},
    {"MAROON_C", "#C55F73"},
    {"MAROON_D", "#A24D61"},
    {"MAROON_E", "#94424F"},
    {"ORANGE", "#FF862F"},
    {"PINK", "#D147BD"},
    {"PURE_BLUE", "#0000FF"},
    {"PURE_CYAN", "#00FFFF"},
    {"PURE_GREEN", "#00FF00"},
    {"PURE_MAGENTA", "#FF00FF"},
    {"PURE_RED", "#FF0000"},
    {"PURE_YELLOW", "#FFFF00"},
    {"PURPLE", "#9A72AC"},
    {"PURPLE_A", "#CAA3E8"},
    {"PURPLE_B", "#B189C6"},
    {"PURPLE_C", "#9A72AC"},
    {"PURPLE_D", "#715582"},
    {"PURPLE_E", "#644172"},
    {"RED", "#FC6255"},
    {"RED_A", "#F7A1A3"},
    {"RED_B", "#FF8080"},
    {"RED_C", "#FC6255"},
    {"RED_D", "#E65A4C"},
    {"RED_E", "#CF5044"},
    {"TEAL", "#5CD0B3"},
    {"TEAL_A", "#ACEAD7"},
    {"TEAL_B", "#76DDC0"},
    {"TEAL_C", "#5CD0B3"},
    {"TEAL_D", "#55C1A7"},
    {"TEAL_E", "#49A88F"},
    {"WHITE", "#FFFFFF"},
    {"YELLOW", "#F7D96F"},
    {"YELLOW_A", "#FFF1B6"},
    {"YELLOW_B", "#FFEA94"},
    {"YELLOW_C", "#F7D96F"},
    {"YELLOW_D", "#F4D345"},
    {"YELLOW_E", "#E8C11C"}
    };
    return t;
}

const std::vector<std::pair<std::string, std::string>>& named_colors() { return table(); }

void register_named_color(const std::string& name, const std::string& hex) {
    for (auto& [n, h] : table())
        if (n == name) { h = hex; return; }
    table().emplace_back(name, hex);
}

static std::string upper(std::string s) {
    for (auto& c : s) c = (char)std::toupper((unsigned char)c);
    return s;
}

bool lookup_named_color(const std::string& name, Color& out) {
    std::string u = upper(name);
    for (auto& [n, h] : table())
        if (n == u) { out = Color::from_hex(h); return true; }
    return false;
}

Color Color::from_hex(const std::string& hex) {
    std::string h = hex;
    if (!h.empty() && h[0] == '#') h = h.substr(1);
    else if (h.size() > 2 && h[0] == '0' && (h[1] == 'x' || h[1] == 'X')) h = h.substr(2);
    unsigned v[4] = {255, 255, 255, 255};
    if (h.size() == 12) {  // "#RRRRGGGGBBBB": a computed colour (to_hex_nearest)
        unsigned w[3] = {0, 0, 0};
        for (size_t i = 0; i < 3; ++i) std::sscanf(h.substr(i * 4, 4).c_str(), "%x", &w[i]);
        return {w[0] / 65535.0, w[1] / 65535.0, w[2] / 65535.0, 1};
    }
    if (h.size() == 3 || h.size() == 4) {  // Manim doubles every digit of the 3 and 4 digit forms
        for (size_t i = 0; i < h.size(); ++i) { unsigned x; std::sscanf(std::string(2, h[i]).c_str(), "%x", &x); v[i] = x; }
    } else {
        for (size_t i = 0; i * 2 + 1 < h.size() && i < 4; ++i) std::sscanf(h.substr(i * 2, 2).c_str(), "%x", &v[i]);
    }
    return {v[0] / 255.0, v[1] / 255.0, v[2] / 255.0, v[3] / 255.0};
}

// ManimColor.to_hex: int(value * 255) truncates
std::string Color::to_hex() const {
    char buf[16];
    auto c = [](double x) { return (int)(std::clamp(x, 0.0, 1.0) * 255); };
    std::snprintf(buf, sizeof buf, "#%02X%02X%02X", c(r), c(g), c(b));
    return buf;
}

// For folding a computed colour (interpolate_color, ManimColor((0.1, 0.5, 0.9)) ...) into a colour parameter: "#RRGGBB" when it is
// one of those, else "#RRRRGGGGBBBB". Cairo takes a colour with 16 bits a channel, so that is all a picture can show of it; with
// 8 bits the filled area was off by one level.
std::string Color::to_hex_nearest() const {
    char buf[16];
    auto eight = [](double x) { x = std::clamp(x, 0.0, 1.0) * 255; return std::abs(x - std::round(x)) < 1e-6; };
    if (!eight(r) || !eight(g) || !eight(b)) {
        auto w = [](double x) { return (unsigned)(std::clamp(x, 0.0, 1.0) * 65535.0 + 0.5); };  // _cairo_color_double_to_short
        std::snprintf(buf, sizeof buf, "#%04X%04X%04X", w(r), w(g), w(b));
        return buf;
    }
    auto c = [](double x) { return (int)std::lround(std::clamp(x, 0.0, 1.0) * 255); };
    std::snprintf(buf, sizeof buf, "#%02X%02X%02X", c(r), c(g), c(b));
    return buf;
}

Color parse_color(const std::string& s) {
    Color c;
    if (s.empty()) return Color{1, 1, 1, 1};
    if (s[0] == '#') return Color::from_hex(s);
    if (lookup_named_color(s, c)) return c;
    if (s.size() > 2 && s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) return Color::from_hex(s);  // 0xRRGGBB
    throw std::runtime_error("Invalid color: '" + s + "' is not a Manim colour name or hex string");  // Manim: ValueError
}

}  // namespace mc

// ---------------------------------------------------------------------------------------------------------------------
// Colour expressions (color_expr.h): utils/color/core.py on text. Values are not clamped, as in Manim.
#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include "color_expr.h"

namespace mc {
namespace {

const double kNaN = std::numeric_limits<double>::quiet_NaN();

// numpy's remainder and floor_divide (npy_divmod)
double np_mod(double a, double b) {
    if (b == 0) return kNaN;
    double m = std::fmod(a, b);
    if (m != 0) { if ((b < 0) != (m < 0)) m += b; } else m = std::copysign(0.0, b);
    return m;
}
double np_floordiv(double a, double b) {
    if (b == 0) return a / b;
    double m = std::fmod(a, b), d = (a - m) / b;
    if (m != 0 && (b < 0) != (m < 0)) d -= 1.0;
    if (d == 0) return std::copysign(0.0, a / b);
    double f = std::floor(d);
    return d - f > 0.5 ? f + 1.0 : f;
}
double py_mod1(double h) { double m = std::fmod(h, 1.0); return m < 0 ? m + 1.0 : m; }

// colorsys
void rgb_to_hsv(const double* c, double* o) {
    double r = c[0], g = c[1], b = c[2], maxc = std::max({r, g, b}), minc = std::min({r, g, b}), range = maxc - minc;
    o[2] = maxc;
    if (minc == maxc) { o[0] = o[1] = 0; return; }
    o[1] = range / maxc;
    double rc = (maxc - r) / range, gc = (maxc - g) / range, bc = (maxc - b) / range;
    double h = r == maxc ? bc - gc : g == maxc ? 2.0 + rc - bc : 4.0 + gc - rc;
    o[0] = py_mod1(h / 6.0);
}
void hsv_to_rgb(const double* c, double* o) {
    double h = c[0], s = c[1], v = c[2];
    if (s == 0.0) { o[0] = o[1] = o[2] = v; return; }
    if (!std::isfinite(h)) { o[0] = o[1] = o[2] = kNaN; return; }
    double t6 = h * 6.0, tr = std::trunc(t6), f = t6 - tr, p = v * (1.0 - s), q = v * (1.0 - s * f), t = v * (1.0 - s * (1.0 - f));
    int i = (int)std::fmod(tr, 6.0);
    if (i < 0) i += 6;
    const double rows[6][3] = {{v, t, p}, {q, v, p}, {p, v, t}, {p, q, v}, {t, p, v}, {v, p, q}};
    for (int k = 0; k < 3; ++k) o[k] = rows[i][k];
}
void rgb_to_hls(const double* c, double* o) {
    double r = c[0], g = c[1], b = c[2], maxc = std::max({r, g, b}), minc = std::min({r, g, b}), sum = maxc + minc, range = maxc - minc;
    o[1] = sum / 2.0;
    if (minc == maxc) { o[0] = o[2] = 0; return; }
    o[2] = o[1] <= 0.5 ? range / sum : range / (2.0 - maxc - minc);
    double rc = (maxc - r) / range, gc = (maxc - g) / range, bc = (maxc - b) / range;
    double h = r == maxc ? bc - gc : g == maxc ? 2.0 + rc - bc : 4.0 + gc - rc;
    o[0] = py_mod1(h / 6.0);
}
double hls_v(double m1, double m2, double hue) {
    hue = py_mod1(hue);
    if (hue < 1.0 / 6.0) return m1 + (m2 - m1) * hue * 6.0;
    if (hue < 0.5) return m2;
    if (hue < 2.0 / 3.0) return m1 + (m2 - m1) * (2.0 / 3.0 - hue) * 6.0;
    return m1;
}
void hls_to_rgb(double h, double l, double s, double* o) {
    if (s == 0.0) { o[0] = o[1] = o[2] = l; return; }
    double m2 = l <= 0.5 ? l * (1.0 + s) : l + s - l * s, m1 = 2.0 * l - m2;
    o[0] = hls_v(m1, m2, h + 1.0 / 3.0); o[1] = hls_v(m1, m2, h); o[2] = hls_v(m1, m2, h - 1.0 / 3.0);
}

using CV = ColorValue;
CV num(double n, bool is_int = false) { CV v; v.kind = CV::Num; v.n = n; v.is_int = is_int; return v; }
CV arr(std::vector<double> a, bool is_int = false) { CV v; v.kind = CV::Arr; v.arr = std::move(a); v.is_int = is_int; return v; }
CV str(const std::string& s) { CV v; v.kind = CV::Str; v.s = s; return v; }
// cls._construct_from_space(space): ManimColor(rgba) or HSV(hsva)
CV space(const double* sp, bool hsv) { CV v; v.kind = CV::Col; v.hsv = hsv; for (int k = 0; k < 4; ++k) v.sp[k] = sp[k]; return v; }
// cls._from_internal(rgba)
CV internal(const double* rgba, bool hsv) {
    if (!hsv) return space(rgba, false);
    double sp[4];
    rgb_to_hsv(rgba, sp);
    sp[3] = rgba[3];
    return space(sp, true);
}
long long to_integer(const CV& c) {  // (rgb * 255).astype(np.byte), big endian
    double v[4];
    c.rgba(v);
    long long out = 0;
    for (int k = 0; k < 3; ++k) out = (out << 8) | (unsigned char)(long long)std::trunc(std::isfinite(v[k]) ? std::clamp(v[k] * 255, -1e15, 1e15) : 0.0);
    return out;
}
CV from_integer(long long value, double alpha) {
    double sp[4] = {((value >> 16) & 255) / 255.0, ((value >> 8) & 255) / 255.0, (value & 255) / 255.0, alpha};
    return space(sp, false);
}

struct Parser {
    const std::string& s;
    const ColorHooks& h;
    int depth;
    size_t i = 0;
    Parser(const std::string& text, const ColorHooks& hooks, int d) : s(text), h(hooks), depth(d) {}

    void ws() { while (i < s.size() && std::isspace((unsigned char)s[i])) ++i; }
    bool at(const char* tok) { ws(); return s.compare(i, std::strlen(tok), tok) == 0; }
    bool eat(const char* tok) { if (!at(tok)) return false; i += std::strlen(tok); return true; }
    static bool word(char c) { return std::isalnum((unsigned char)c) || c == '_'; }
    // the index after the bracket that opens at `open`, or npos
    size_t close_of(size_t open) const {
        int d = 0;
        for (size_t k = open; k < s.size(); ++k) {
            char c = s[k];
            if (c == '"' || c == '\'') {
                size_t j = k + 1;
                while (j < s.size() && s[j] != c) j += s[j] == '\\' ? 2 : 1;
                if (j >= s.size()) return std::string::npos;
                k = j;
            } else if (c == '(' || c == '[' || c == '{') ++d;
            else if (c == ')' || c == ']' || c == '}') { if (--d == 0) return k + 1; }
        }
        return std::string::npos;
    }
    // the arguments between the brackets at `open`: positional values and keywords
    bool arguments(size_t open, size_t end, std::vector<std::string>& pos, std::vector<std::pair<std::string, std::string>>& kw) const {
        size_t from = open + 1;
        int d = 0;
        for (size_t k = open + 1; k < end; ++k) {
            char c = s[k];
            if (c == '"' || c == '\'') { size_t j = k + 1; while (j < end && s[j] != c) j += s[j] == '\\' ? 2 : 1; k = j; continue; }
            if (c == '(' || c == '[' || c == '{') ++d;
            else if ((c == ')' || c == ']' || c == '}') && k + 1 < end) --d;
            if ((c == ',' && d == 0) || k + 1 == end) {
                std::string a = s.substr(from, k - from);
                from = k + 1;
                size_t b = a.find_first_not_of(" \t\r\n"), e = a.find_last_not_of(" \t\r\n");
                if (b == std::string::npos) continue;
                a = a.substr(b, e + 1 - b);
                size_t w = 0;
                while (w < a.size() && word(a[w])) ++w;
                size_t q = a.find_first_not_of(" \t", w);
                if (w > 0 && !std::isdigit((unsigned char)a[0]) && q != std::string::npos && a[q] == '=' && (q + 1 >= a.size() || a[q + 1] != '=')) kw.push_back({a.substr(0, w), a.substr(q + 1)});
                else if (!kw.empty()) return false;
                else pos.push_back(a);
            }
        }
        return true;
    }
    CV sub(const std::string& text) const { return depth > 40 ? CV{} : color_expr_at(text, h, depth + 1); }
    static CV color_expr_at(const std::string& text, const ColorHooks& hooks, int depth) {
        Parser p(text, hooks, depth);
        CV v = p.expr();
        p.ws();
        return p.i == text.size() ? v : CV{};
    }

    struct Call {
        std::vector<CV> pos;
        std::vector<std::pair<std::string, CV>> kw;
        bool ok = true;
        const CV* get(size_t k, const char* name) const {
            if (k < pos.size()) return &pos[k];
            for (auto& [n, v] : kw) if (n == name) return &v;
            return nullptr;
        }
        bool number(size_t k, const char* name, double dflt, double& out) const {
            const CV* v = get(k, name);
            out = dflt;
            if (!v) return true;
            if (v->kind != CV::Num) return false;
            out = v->n;
            return true;
        }
    };
    Call call(size_t open, size_t end) const {
        Call c;
        std::vector<std::string> pos;
        std::vector<std::pair<std::string, std::string>> kw;
        if (!arguments(open, end, pos, kw)) { c.ok = false; return c; }
        for (auto& a : pos) { c.pos.push_back(sub(a)); c.ok = c.ok && c.pos.back().kind != CV::Fail; }
        for (auto& [n, a] : kw) { c.kw.push_back({n, sub(a)}); c.ok = c.ok && c.kw.back().second.kind != CV::Fail; }
        return c;
    }

    // ManimColor(value, alpha)
    CV manim_color(const CV& v, double alpha) const {
        double sp[4] = {0, 0, 0, alpha};
        switch (v.kind) {
            case CV::None: return space(sp, false);
            case CV::Col: v.rgba(sp); return space(sp, false);
            case CV::Num: return v.is_int ? from_integer((long long)v.n, alpha) : CV{};
            case CV::Str: {
                // re_hex: after "#" or "0x", three to eight hex digits
                for (size_t k = 0; k < v.s.size(); ++k) {
                    bool after = (k >= 1 && v.s[k - 1] == '#') || (k >= 2 && v.s[k - 2] == '0' && (v.s[k - 1] == 'x' || v.s[k - 1] == 'X'));
                    if (!after) continue;
                    size_t e = k;
                    while (e < v.s.size() && e - k < 8 && std::isxdigit((unsigned char)v.s[e])) ++e;
                    if (e - k < 3) continue;
                    std::string hex = v.s.substr(k, e - k);
                    if (hex.size() == 3 || hex.size() == 4) { std::string d; for (char c : hex) d += std::string(2, c); hex = d; }
                    if (hex.size() == 6) hex += "FF";
                    else if (hex.size() == 8) alpha = (double)(std::stoul(hex, nullptr, 16) & 255) / 255;
                    else return {};
                    unsigned long t = std::stoul(hex, nullptr, 16);
                    double c[4] = {((t >> 24) & 255) / 255.0, ((t >> 16) & 255) / 255.0, ((t >> 8) & 255) / 255.0, alpha};
                    return space(c, false);
                }
                Color c;
                if (!lookup_named_color(v.s, c)) return {};
                double d[4] = {c.r, c.g, c.b, alpha};
                return space(d, false);
            }
            case CV::Arr: {
                if (v.arr.size() != 3 && v.arr.size() != 4) return {};
                double k = v.is_int ? 255.0 : 1.0;
                for (size_t j = 0; j < v.arr.size(); ++j) sp[j] = v.arr[j] / k;
                return space(sp, false);
            }
            default: return {};
        }
    }
    // a colour where Manim wants a ManimColor; the text of one (a variable the importer or the runner wrote out) counts as well
    CV as_color(const CV& v) const { return v.kind == CV::Col ? v : v.kind == CV::Str ? manim_color(v, 1.0) : CV{}; }
    static std::vector<CV> items_of(const CV& v) {
        if (v.kind == CV::List) return v.items;
        std::vector<CV> out;
        if (v.kind == CV::Arr) for (double x : v.arr) out.push_back(num(x, v.is_int));
        return out;
    }
    static CV interpolate(const CV& a, const CV& b, double t) {
        double sp[4];
        for (int k = 0; k < 4; ++k) sp[k] = a.sp[k] * (1 - t) + b.sp[k] * t;
        return space(sp, a.hsv);
    }

    CV class_method(bool hsv, const std::string& name, const Call& c) const {
        double alpha = 1, rgba[4];
        if (name.empty()) {  // the constructor
            if (!hsv) { if (!c.number(1, "alpha", 1.0, alpha)) return {}; const CV* v = c.get(0, "value"); return v ? manim_color(*v, alpha) : CV{}; }
            const CV* v = c.get(0, "hsv");
            if (!v || v->kind != CV::Arr || !c.number(1, "alpha", 1.0, alpha) || (v->arr.size() != 3 && v->arr.size() != 4)) return {};
            double sp[4] = {v->arr[0], v->arr[1], v->arr[2], v->arr.size() == 4 ? v->arr[3] : alpha};
            return space(sp, true);
        }
        auto made = [&](const CV& m) { if (m.kind != CV::Col) return CV{}; m.rgba(rgba); return internal(rgba, hsv); };
        if (name == "from_rgb") { const CV* v = c.get(0, "rgb"); return v && c.number(1, "alpha", 1.0, alpha) ? made(manim_color(*v, alpha)) : CV{}; }
        if (name == "from_hex") { const CV* v = c.get(0, "hex_str"); return v && v->kind == CV::Str && c.number(1, "alpha", 1.0, alpha) ? made(manim_color(*v, alpha)) : CV{}; }
        if (name == "from_rgba") {
            const CV* v = c.get(0, "rgba");
            if (!v) return {};
            if (!hsv) return manim_color(*v, 1.0);
            Call k; k.pos.push_back(*v);
            return class_method(true, "", k);
        }
        if (name == "from_hsv" || name == "from_hsl") {
            const CV* v = c.get(0, name == "from_hsv" ? "hsv" : "hsl");
            if (!v || v->kind != CV::Arr || v->arr.size() != 3 || !c.number(1, "alpha", 1.0, alpha)) return {};
            // colorsys hands a whole v (or l) through as it is, and ManimColor reads a tuple that is not all floats as 0..255
            double rgb[3];
            auto whole = [&](size_t k) { return v->whole.size() == 3 ? v->whole[k] != 0 : v->is_int; };
            bool ints = name == "from_hsv" ? whole(2) : v->arr[1] == 0.0 ? whole(2) : whole(1) && whole(2) && v->arr[2] > 0.5;
            if (name == "from_hsv") hsv_to_rgb(v->arr.data(), rgb); else hls_to_rgb(v->arr[0], v->arr[2], v->arr[1], rgb);
            return made(manim_color(arr({rgb[0], rgb[1], rgb[2]}, ints), alpha));
        }
        if (name == "parse") {
            const CV* v = c.get(0, "color");
            if (!v || !c.number(1, "alpha", 1.0, alpha)) return {};
            if (v->kind != CV::List && v->kind != CV::Arr) return made(manim_color(*v, alpha));
            CV out; out.kind = CV::List;
            for (auto& item : items_of(*v)) { out.items.push_back(made(manim_color(item, alpha))); if (out.items.back().kind != CV::Col) return {}; }
            return out;
        }
        return {};
    }

    CV method(const CV& self, const std::string& name, const Call& c) const {
        double v[4], a = 0;
        self.rgba(v);
        if (name == "to_integer") return num((double)to_integer(self), true);
        if (name == "to_rgb") return arr({v[0], v[1], v[2]});
        if (name == "to_rgba") return arr({v[0], v[1], v[2], v[3]});
        if (name == "to_int_rgb") return arr({std::trunc(v[0] * 255), std::trunc(v[1] * 255), std::trunc(v[2] * 255)}, true);
        if (name == "to_int_rgba") return arr({std::trunc(v[0] * 255), std::trunc(v[1] * 255), std::trunc(v[2] * 255), std::trunc(v[3] * 255)}, true);
        if (name == "to_rgba_with_alpha") return c.get(0, "alpha") && c.number(0, "alpha", 0, a) ? arr({v[0], v[1], v[2], a}) : CV{};
        if (name == "to_int_rgba_with_alpha")
            return c.get(0, "alpha") && c.number(0, "alpha", 0, a) ? arr({std::trunc(v[0] * 255), std::trunc(v[1] * 255), std::trunc(v[2] * 255), std::trunc(a * 255)}, true) : CV{};
        if (name == "to_hex") {
            if (!c.number(0, "with_alpha", 0, a)) return {};
            std::string out = "#";
            for (int k = 0; k < (a != 0 ? 4 : 3); ++k) {
                if (!(v[k] > -1.0 / 255 && v[k] < 1e6)) return {};
                char b[24];
                std::snprintf(b, sizeof b, "%02X", (unsigned)(long long)(v[k] * 255));
                out += b;
            }
            return str(out);
        }
        if (name == "to_hsv") { double o[3]; rgb_to_hsv(v, o); return arr({o[0], o[1], o[2]}); }
        if (name == "to_hsl") { double o[3]; rgb_to_hls(v, o); return arr({o[0], o[2], o[1]}); }
        if (name == "invert") {
            if (!c.number(0, "with_alpha", 0, a)) return {};
            double sp[4];
            for (int k = 0; k < 4; ++k) sp[k] = k < 3 || a != 0 ? 1.0 - self.sp[k] : self.sp[k];
            return space(sp, self.hsv);
        }
        if (name == "interpolate") {
            const CV* o = c.get(0, "other");
            if (!o || !c.get(1, "alpha") || !c.number(1, "alpha", 0, a)) return {};
            CV other = as_color(*o);
            return other.kind == CV::Col ? interpolate(self, other, a) : CV{};
        }
        if (name == "darker" || name == "lighter") {
            if (!c.number(0, "blend", 0.2, a)) return {};
            double end[4] = {0, 0, 0, 1};
            if (name == "lighter") end[0] = end[1] = end[2] = 1;
            CV out = interpolate(self, internal(end, self.hsv), a);
            out.sp[3] = self.sp[3];
            return out;
        }
        if (name == "contrasting") {
            if (!c.number(0, "threshold", 0.5, a)) return {};
            double luminance = 0.30 * v[0] + 0.59 * v[1] + 0.11 * v[2];  // colorsys.rgb_to_yiq
            const CV* given = luminance < a ? c.get(1, "light") : c.get(2, "dark");
            if (given && given->kind != CV::None) return as_color(*given);
            double end[4] = {0, 0, 0, 1};
            if (luminance < a) end[0] = end[1] = end[2] = 1;
            return internal(end, self.hsv);
        }
        if (name == "opacity") {
            if (!c.get(0, "opacity") || !c.number(0, "opacity", 1, a)) return {};
            CV out = self;
            out.sp[3] = a;
            return out;
        }
        if (name == "into") { const CV* k = c.get(0, "class_type"); return k && k->kind == CV::Class ? internal(v, k->hsv) : CV{}; }
        return {};
    }

    CV function(const std::string& name, const Call& c) const {
        double a = 1, v[4];
        auto first = [&]() { return c.pos.empty() ? CV{} : c.pos[0]; };
        if (name == "color_to_rgb" || name == "color_to_rgba" || name == "color_to_int_rgb" || name == "color_to_int_rgba" || name == "hex_to_rgb") {
            CV col = manim_color(first(), 1.0);
            if (col.kind != CV::Col || !c.number(1, "alpha", 1.0, a)) return {};
            Call k;
            if (name == "color_to_rgba" || name == "color_to_int_rgba") k.pos.push_back(num(a));
            return method(col, name == "color_to_rgb" || name == "hex_to_rgb" ? "to_rgb" : name == "color_to_rgba" ? "to_rgba_with_alpha" :
                               name == "color_to_int_rgb" ? "to_int_rgb" : "to_int_rgba_with_alpha", k);
        }
        if (name == "rgb_to_color" || name == "rgba_to_color" || name == "hex_to_color") return manim_color(first(), 1.0);
        if (name == "rgb_to_hex") { CV col = manim_color(first(), 1.0); return col.kind == CV::Col ? method(col, "to_hex", Call{}) : CV{}; }
        if (name == "invert_color") { CV col = as_color(first()); return col.kind == CV::Col ? method(col, "invert", Call{}) : CV{}; }
        if (name == "interpolate_color") {
            const CV *p = c.get(0, "color1"), *q = c.get(1, "color2");
            if (!p || !q || !c.get(2, "alpha") || !c.number(2, "alpha", 0, a)) return {};
            CV x = as_color(*p), y = as_color(*q);
            return x.kind == CV::Col && y.kind == CV::Col ? interpolate(x, y, a) : CV{};
        }
        if (name == "average_color") {
            double sum[4] = {0, 0, 0, 1};
            if (c.pos.empty() || !c.kw.empty()) return {};
            for (auto& item : c.pos) {
                CV col = manim_color(item, 1.0);
                if (col.kind != CV::Col) return {};
                col.rgba(v);
                for (int k = 0; k < 3; ++k) sum[k] += v[k];
            }
            for (int k = 0; k < 3; ++k) sum[k] /= (double)c.pos.size();
            return space(sum, false);
        }
        if (name == "color_gradient") {
            const CV *refs = c.get(0, "reference_colors"), *count = c.get(1, "length_of_output");
            if (!refs || !count || count->kind != CV::Num || count->n < 0 || count->n > 1e6) return {};
            CV out; out.kind = CV::List;
            long long n = (long long)count->n;
            if (n == 0) return out;
            std::vector<CV> parsed;
            for (auto& item : items_of(*refs)) { parsed.push_back(manim_color(item, 1.0)); if (parsed.back().kind != CV::Col) return {}; }
            if (parsed.empty()) return {};
            if (parsed.size() == 1) { out.items.assign((size_t)n, parsed[0]); return out; }
            double last = (double)(parsed.size() - 1), step = n > 1 ? last / (double)(n - 1) : 0;
            for (long long k = 0; k < n; ++k) {
                double alpha = k == n - 1 && n > 1 ? last : (double)k * step, t = alpha - std::floor(alpha);
                size_t at = (size_t)alpha;
                if (k == n - 1) { t = 1; at = parsed.size() - 2; }
                double x[4], y[4], sp[4] = {0, 0, 0, 1};
                parsed[at].rgba(x); parsed[at + 1].rgba(y);
                for (int j = 0; j < 3; ++j) sp[j] = x[j] * (1 - t) + y[j] * t;
                out.items.push_back(space(sp, false));
            }
            return out;
        }
        if (name == "get_shaded_rgb") {  // rgb + 0.5 * dot(normal, to_sun) ** 3, halved when it is negative
            if (c.pos.size() != 4 || !c.kw.empty()) return {};
            for (auto& x : c.pos) if (x.kind != CV::Arr || x.arr.size() != 3) return {};
            double d[3], len = 0, light = 0;
            for (int k = 0; k < 3; ++k) { d[k] = c.pos[3].arr[k] - c.pos[1].arr[k]; len += d[k] * d[k]; }
            len = std::sqrt(len);
            for (int k = 0; k < 3; ++k) light += c.pos[2].arr[k] * (len > 0 ? d[k] / len : 0.0);
            light = 0.5 * light * light * light;
            if (light < 0) light *= 0.5;
            return arr({c.pos[0].arr[0] + light, c.pos[0].arr[1] + light, c.pos[0].arr[2] + light});
        }
        if (name == "int") {
            CV x = first();
            if (x.kind == CV::Col) return num((double)to_integer(x), true);
            return x.kind == CV::Num ? num(std::trunc(x.n), true) : CV{};
        }
        if ((name == "sum" || name == "max" || name == "min" || name == "len") && c.pos.size() == 1 && c.kw.empty() && c.pos[0].kind == CV::Arr && !c.pos[0].arr.empty()) {
            auto& x = c.pos[0].arr;
            if (name == "len") return num((double)x.size(), true);
            double out = name == "sum" ? 0 : x[0];
            for (double e : x) out = name == "sum" ? out + e : name == "max" ? std::max(out, e) : std::min(out, e);
            return num(out, c.pos[0].is_int);
        }
        if (name == "float") { CV x = first(); return x.kind == CV::Num ? num(x.n) : CV{}; }
        if (name == "np.array" || name == "numpy.array" || name == "np.asarray") {  // one float among them and all are floats
            CV v = first();
            if (v.kind == CV::Arr && v.whole.size() == v.arr.size()) {
                v.is_int = std::all_of(v.whole.begin(), v.whole.end(), [](char w) { return w != 0; });
                v.whole.assign(v.arr.size(), v.is_int ? 1 : 0);
            }
            return v;
        }
        if (name == "tuple" || name == "list") return first();
        if (name == "interpolate" && c.pos.size() == 3 && c.pos[2].kind == CV::Num) return binary(binary(num(1 - c.pos[2].n), c.pos[0], '*'), binary(num(c.pos[2].n), c.pos[1], '*'), '+');
        return {};
    }

    static double apply(double x, double y, char op) {
        switch (op) {
            case '+': return x + y;
            case '-': return x - y;
            case '*': return x * y;
            case '/': return x / y;
            case 'f': return np_floordiv(x, y);
            case '%': return np_mod(x, y);
            default: return std::pow(x, y);
        }
    }
    static CV binary(const CV& a, const CV& b, char op) {
        if (a.kind == CV::Num && b.kind == CV::Num) {
            if ((op == '/' || op == 'f' || op == '%') && b.n == 0) return {};
            return num(apply(a.n, b.n, op), a.is_int && b.is_int && op != '/' && !(op == 'p' && b.n < 0));
        }
        // a number on the left is Manim's __radd__, __rsub__...: every one of them is `self op other`
        if (a.kind == CV::Col || b.kind == CV::Col) {
            const CV &self = a.kind == CV::Col ? a : b, &other = a.kind == CV::Col ? b : a;
            if (other.kind != CV::Num && other.kind != CV::Col) return {};
            double sp[4];
            for (int k = 0; k < 4; ++k) sp[k] = apply(self.sp[k], other.kind == CV::Num ? other.n : other.sp[k], op);
            return space(sp, self.hsv);
        }
        if (a.kind == CV::Arr || b.kind == CV::Arr) {
            if ((a.kind != CV::Arr && a.kind != CV::Num) || (b.kind != CV::Arr && b.kind != CV::Num)) return {};
            if (a.kind == CV::Arr && b.kind == CV::Arr && a.arr.size() != b.arr.size()) return {};
            size_t n = a.kind == CV::Arr ? a.arr.size() : b.arr.size();
            std::vector<double> out(n);
            for (size_t k = 0; k < n; ++k) out[k] = apply(a.kind == CV::Arr ? a.arr[k] : a.n, b.kind == CV::Arr ? b.arr[k] : b.n, op);
            return arr(out, a.is_int && b.is_int && op != '/');
        }
        return {};
    }
    static CV bits(const CV& a, const CV& b, char op) {
        if (a.kind == CV::Num && b.kind == CV::Num && a.is_int && b.is_int) {
            long long x = (long long)a.n, y = (long long)b.n;
            return num((double)(op == '&' ? x & y : op == '|' ? x | y : x ^ y), true);
        }
        if (a.kind != CV::Col || b.kind != CV::Col) return {};
        long long x = to_integer(a), y = to_integer(b);
        CV out = from_integer(op == '&' ? x & y : op == '|' ? x | y : x ^ y, 1.0);
        out.hsv = a.hsv;
        return out;
    }

    CV expr() {
        CV v = bxor();
        while (v.kind != CV::Fail && at("|") && !at("||")) { ++i; v = bits(v, bxor(), '|'); }
        return v;
    }
    CV bxor() {
        CV v = band();
        while (v.kind != CV::Fail && at("^")) { ++i; v = bits(v, band(), '^'); }
        return v;
    }
    CV band() {
        CV v = sum();
        while (v.kind != CV::Fail && at("&") && !at("&&")) { ++i; v = bits(v, sum(), '&'); }
        return v;
    }
    CV sum() {
        CV v = product();
        while (v.kind != CV::Fail && (at("+") || at("-"))) { char op = s[i++]; v = binary(v, product(), op); }
        return v;
    }
    CV product() {
        CV v = unary();
        while (v.kind != CV::Fail) {
            char op;
            if (at("**")) break;
            if (eat("//")) op = 'f';
            else if (at("*") || at("/") || at("%")) op = s[i++];
            else break;
            v = binary(v, unary(), op);
        }
        return v;
    }
    CV unary() {
        if (eat("-")) { CV v = unary(); return v.kind == CV::Num || v.kind == CV::Arr ? binary(num(0, v.is_int), v, '-') : CV{}; }
        if (eat("+")) { CV v = unary(); return v.kind == CV::Num || v.kind == CV::Arr ? v : CV{}; }
        if (eat("~")) { CV v = unary(); return v.kind == CV::Col ? method(v, "invert", Call{}) : CV{}; }
        return power();
    }
    CV power() {
        CV v = postfix(atom());
        if (v.kind != CV::Fail && eat("**")) v = binary(v, unary(), 'p');
        return v;
    }
    CV postfix(CV v) {
        while (v.kind != CV::Fail) {
            ws();
            if (i < s.size() && s[i] == '.' && i + 1 < s.size() && (std::isalpha((unsigned char)s[i + 1]) || s[i + 1] == '_')) {
                size_t e = i + 1;
                while (e < s.size() && word(s[e])) ++e;
                std::string name = s.substr(i + 1, e - i - 1);
                size_t k = e;
                while (k < s.size() && std::isspace((unsigned char)s[k])) ++k;
                if (k < s.size() && s[k] == '(') {
                    size_t end = close_of(k);
                    if (end == std::string::npos) return {};
                    Call c = call(k, end);
                    i = end;
                    if (!c.ok) return {};
                    if (v.kind == CV::Class) v = class_method(v.hsv, name, c);
                    else { CV self = as_color(v); v = self.kind == CV::Col ? method(self, name, c) : CV{}; }
                } else {
                    static const char* parts[] = {"hue", "saturation", "value", "h", "s", "v"};
                    int found = -1;
                    for (int j = 0; j < 6; ++j) if (name == parts[j]) found = j % 3;
                    if (v.kind != CV::Col || !v.hsv || found < 0) return {};
                    v = num(v.sp[found]);
                    i = e;
                }
            } else if (i < s.size() && s[i] == '(' && v.kind == CV::Class) {
                size_t end = close_of(i);
                if (end == std::string::npos) return {};
                Call c = call(i, end);
                i = end;
                v = c.ok ? class_method(v.hsv, "", c) : CV{};
            } else if (i < s.size() && s[i] == '[') {
                size_t end = close_of(i);
                if (end == std::string::npos) return {};
                std::string inside = s.substr(i + 1, end - i - 2);
                i = end;
                size_t count = v.kind == CV::Col ? 4 : v.kind == CV::Arr ? v.arr.size() : v.kind == CV::List ? v.items.size() : 0;
                size_t colon = inside.find(':');
                if (colon != std::string::npos && v.kind == CV::Arr) {  // a[:3], a[1:]
                    auto bound = [&](const std::string& t, long long dflt, long long& out) {
                        out = dflt;
                        if (t.find_first_not_of(" \t") == std::string::npos) return true;
                        CV b = sub(t);
                        if (b.kind != CV::Num || !b.is_int) return false;
                        out = (long long)b.n;
                        if (out < 0) out += (long long)count;
                        out = std::clamp(out, 0LL, (long long)count);
                        return true;
                    };
                    long long from, to;
                    if (inside.find(':', colon + 1) != std::string::npos || !bound(inside.substr(0, colon), 0, from) || !bound(inside.substr(colon + 1), (long long)count, to)) return {};
                    v = arr(from < to ? std::vector<double>(v.arr.begin() + from, v.arr.begin() + to) : std::vector<double>{}, v.is_int);
                    continue;
                }
                CV index = sub(inside);
                if (index.kind != CV::Num || !index.is_int || count == 0) return {};
                long long k = (long long)index.n;
                if (k < 0) k += (long long)count;
                if (k < 0 || k >= (long long)count) return {};
                v = v.kind == CV::Col ? num(v.sp[k]) : v.kind == CV::Arr ? num(v.arr[(size_t)k], v.is_int) : v.items[(size_t)k];
            } else break;
        }
        return v;
    }
    CV atom() {
        ws();
        if (i >= s.size()) return {};
        char c = s[i];
        if (c == '"' || c == '\'') {
            size_t j = i + 1;
            std::string out;
            while (j < s.size() && s[j] != c) { if (s[j] == '\\' && j + 1 < s.size()) ++j; out += s[j++]; }
            if (j >= s.size()) return {};
            i = j + 1;
            return str(out);
        }
        if (c == '(' || c == '[') {
            size_t end = close_of(i);
            if (end == std::string::npos) return {};
            std::vector<std::string> pos;
            std::vector<std::pair<std::string, std::string>> kw;
            bool comma = false;
            { int d = 0; for (size_t k = i + 1; k + 1 < end; ++k) { char x = s[k]; if (x == '"' || x == '\'') { size_t j = k + 1; while (j < end && s[j] != x) j += s[j] == '\\' ? 2 : 1; k = j; } else if (x == '(' || x == '[' || x == '{') ++d; else if (x == ')' || x == ']' || x == '}') --d; else if (x == ',' && d == 0) comma = true; } }
            if (!arguments(i, end, pos, kw) || !kw.empty()) return {};
            bool tuple = c == '[' || comma;
            i = end;
            if (!tuple) return pos.size() == 1 ? sub(pos[0]) : CV{};
            std::vector<CV> items;
            bool numbers = true, ints = false;
            for (auto& a : pos) { items.push_back(sub(a)); if (items.back().kind == CV::Fail) return {}; numbers = numbers && items.back().kind == CV::Num; ints = ints || items.back().is_int; }
            if (numbers && !items.empty()) {
                CV out = arr({}, ints);
                for (auto& x : items) { out.arr.push_back(x.n); out.whole.push_back(x.is_int ? 1 : 0); }
                return out;
            }
            CV out; out.kind = CV::List; out.items = items;
            return out;
        }
        if (std::isdigit((unsigned char)c) || (c == '.' && i + 1 < s.size() && std::isdigit((unsigned char)s[i + 1]))) {
            if (c == '0' && i + 1 < s.size() && (s[i + 1] == 'x' || s[i + 1] == 'X')) {
                size_t e = i + 2;
                while (e < s.size() && (std::isxdigit((unsigned char)s[e]) || s[e] == '_')) ++e;
                std::string digits;
                for (size_t k = i + 2; k < e; ++k) if (s[k] != '_') digits += s[k];
                if (digits.empty() || digits.size() > 15) return {};
                i = e;
                return num((double)std::stoull(digits, nullptr, 16), true);
            }
            size_t e = i;
            bool whole = true;
            std::string digits;
            for (; e < s.size(); ++e) {
                char x = s[e];
                if (std::isdigit((unsigned char)x)) digits += x;
                else if (x == '.') { whole = false; digits += x; }
                else if ((x == 'e' || x == 'E') && e + 1 < s.size() && (std::isdigit((unsigned char)s[e + 1]) || ((s[e + 1] == '-' || s[e + 1] == '+') && e + 2 < s.size() &&
                         std::isdigit((unsigned char)s[e + 2])))) { whole = false; digits += 'e'; if (!std::isdigit((unsigned char)s[e + 1])) digits += s[++e]; }
                else if (x != '_') break;
            }
            if (e < s.size() && (word(s[e]))) return {};
            i = e;
            try { return num(std::stod(digits), whole); } catch (std::exception&) { return {}; }
        }
        if (!(std::isalpha((unsigned char)c) || c == '_')) return {};
        // a dotted name
        std::vector<size_t> ends;
        size_t e = i;
        for (;;) {
            while (e < s.size() && word(s[e])) ++e;
            ends.push_back(e);
            if (e + 1 < s.size() && s[e] == '.' && (std::isalpha((unsigned char)s[e + 1]) || s[e + 1] == '_')) ++e; else break;
        }
        std::string head = s.substr(i, ends[0] - i), whole = s.substr(i, ends.back() - i);
        if (head == "None" && ends.size() == 1) { i = e; CV v; v.kind = CV::None; return v; }
        if ((head == "True" || head == "False") && ends.size() == 1) { i = e; return num(head == "True" ? 1 : 0, true); }
        if (head == "ManimColor" || head == "RGBA" || head == "HSV") { i = ends[0]; CV v; v.kind = CV::Class; v.hsv = head == "HSV"; return v; }
        size_t after = e;
        while (after < s.size() && std::isspace((unsigned char)s[after])) ++after;
        if (after < s.size() && s[after] == '(') {
            static const char* known[] = {"color_to_rgb", "color_to_rgba", "color_to_int_rgb", "color_to_int_rgba", "hex_to_rgb", "rgb_to_color", "rgba_to_color", "hex_to_color",
                                          "rgb_to_hex", "invert_color", "interpolate_color", "average_color", "color_gradient", "get_shaded_rgb", "sum", "max", "min", "len", "int", "float", "tuple", "list", "np.array",
                                          "numpy.array", "np.asarray", "interpolate"};
            for (auto k : known) {
                if (whole != k) continue;
                size_t end = close_of(after), start = i;
                if (end == std::string::npos) return {};
                Call call_ = call(after, end);
                CV v = call_.ok ? function(whole, call_) : CV{};
                if (v.kind == CV::Fail) { i = start; break; }  // (int(x), interpolate(a, b, t) of other things: the caller's)
                i = end;
                return v;
            }
        }
        // the longest part of the name that is a colour; what follows are its methods
        if (h.name) {
            for (size_t k = ends.size(); k-- > 0;) {
                if (k + 1 == ends.size() && after < s.size() && s[after] == '(') continue;  // a call
                Color col;
                if (!h.name(s.substr(i, ends[k] - i), col)) continue;
                i = ends[k];
                double sp[4] = {col.r, col.g, col.b, col.a};
                return space(sp, false);
            }
        }
        // something else: all of it, with its calls, indices and attributes
        size_t end = e;
        for (;;) {
            size_t k = end;
            while (k < s.size() && std::isspace((unsigned char)s[k])) ++k;
            if (k < s.size() && (s[k] == '(' || s[k] == '[')) { end = close_of(k); if (end == std::string::npos) return {}; }
            else if (end + 1 < s.size() && s[end] == '.' && (std::isalpha((unsigned char)s[end + 1]) || s[end + 1] == '_')) { ++end; while (end < s.size() && word(s[end])) ++end; }
            else break;
        }
        CV v;
        if (!h.other || !h.other(s.substr(i, end - i), v)) return {};
        i = end;
        return v;
    }
};

}  // namespace

void ColorValue::rgba(double out[4]) const {
    if (!hsv) { for (int k = 0; k < 4; ++k) out[k] = sp[k]; return; }
    hsv_to_rgb(sp, out);
    out[3] = 1.0;  // (HSV.__alpha is only ever set by ManimColor.__init__(None))
}
Color ColorValue::color() const {
    double v[4];
    rgba(v);
    for (double& x : v) if (!std::isfinite(x)) x = 0;
    return Color{v[0], v[1], v[2], v[3]};
}
std::string ColorValue::text() const {
    char b[160];
    std::snprintf(b, sizeof b, "%s((%.17g, %.17g, %.17g, %.17g))", hsv ? "HSV" : "ManimColor", sp[0] + 0.0, sp[1] + 0.0, sp[2] + 0.0, sp[3] + 0.0);
    std::string out = b;
    // (a whole number would be read as one of 0..255)
    for (size_t k = out.find('(') + 2, from = k; k < out.size(); ++k) {
        if (out[k] != ',' && out[k] != ')') continue;
        std::string part = out.substr(from, k - from);
        if (part.find_first_of(".en") == std::string::npos) { out.insert(k, ".0"); k += 2; }
        from = k + 2;
        if (out[k] == ')') break;
    }
    return out;
}

ColorValue color_expr(const std::string& text, const ColorHooks& hooks) { return Parser::color_expr_at(text, hooks, 0); }
ColorValue as_manim_color(const ColorValue& v, double alpha) {
    static const std::string none;
    static const ColorHooks hooks;
    return Parser(none, hooks, 0).manim_color(v, alpha);
}

}  // namespace mc
