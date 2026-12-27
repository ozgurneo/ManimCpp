#include "svg.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <sstream>
#include <stdexcept>
#include <utility>

#include "geometry.h"

namespace mc {
namespace {

struct Node {
    std::string tag;
    std::map<std::string, std::string> attr;
    std::vector<Node> children;
    const std::string* get(const std::string& k) const {
        auto it = attr.find(k);
        return it == attr.end() ? nullptr : &it->second;
    }
};

// ---- XML: elements and attributes only
struct Xml {
    const std::string& s;
    size_t i = 0;
    std::map<std::string, std::string> ns;  // xmlns:prefix -> address
    explicit Xml(const std::string& text) : s(text) {}

    bool starts(const char* t) const { return s.compare(i, std::strlen(t), t) == 0; }
    void skip_to(const char* t) {
        size_t p = s.find(t, i);
        i = p == std::string::npos ? s.size() : p + std::strlen(t);
    }
    static std::string unescape(const std::string& v) {
        if (v.find('&') == std::string::npos) return v;
        std::string o;
        for (size_t k = 0; k < v.size(); ++k) {
            if (v[k] == '&') {
                static const std::pair<const char*, char> ents[] = {{"&amp;", '&'}, {"&lt;", '<'}, {"&gt;", '>'}, {"&quot;", '"'}, {"&apos;", '\''}};
                bool hit = false;
                for (auto& [e, c] : ents)
                    if (v.compare(k, std::strlen(e), e) == 0) { o += c; k += std::strlen(e) - 1; hit = true; break; }
                if (hit) continue;
                if (size_t e = v.find(';', k); v[k + 1] == '#' && e != std::string::npos) {  // &#65; &#x41;
                    const bool hex = k + 2 < v.size() && (v[k + 2] == 'x' || v[k + 2] == 'X');
                    const unsigned long c = std::strtoul(v.c_str() + k + (hex ? 3 : 2), nullptr, hex ? 16 : 10);
                    if (c > 0 && c < 128) { o += (char)c; k = e; continue; }
                }
            }
            o += v[k];
        }
        return o;
    }
    // Parses the children of `parent` up to its closing tag.
    void children(Node& parent) {
        while (i < s.size()) {
            size_t lt = s.find('<', i);
            if (lt == std::string::npos) { i = s.size(); return; }
            i = lt;
            if (starts("<!--")) { skip_to("-->"); continue; }
            if (starts("<![CDATA[")) { skip_to("]]>"); continue; }
            if (starts("<?")) { skip_to("?>"); continue; }
            if (starts("<!")) { skip_to(">"); continue; }
            if (starts("</")) { skip_to(">"); return; }
            ++i;
            Node n;
            while (i < s.size() && !std::isspace((unsigned char)s[i]) && s[i] != '>' && s[i] != '/') n.tag += s[i++];
            bool closed = false;
            while (i < s.size()) {
                while (i < s.size() && std::isspace((unsigned char)s[i])) ++i;
                if (i >= s.size()) break;
                if (s[i] == '>') { ++i; break; }
                if (s[i] == '/') { closed = true; skip_to(">"); break; }
                std::string key, val;
                while (i < s.size() && s[i] != '=' && s[i] != '>' && s[i] != '/' && !std::isspace((unsigned char)s[i])) key += s[i++];
                while (i < s.size() && std::isspace((unsigned char)s[i])) ++i;
                if (i < s.size() && s[i] == '=') {
                    ++i;
                    while (i < s.size() && std::isspace((unsigned char)s[i])) ++i;
                    if (i < s.size() && (s[i] == '"' || s[i] == '\'')) {
                        char q = s[i++];
                        size_t e = s.find(q, i);
                        if (e == std::string::npos) e = s.size();
                        val = s.substr(i, e - i);
                        i = std::min(s.size(), e + 1);
                    }
                }
                if (!key.empty()) n.attr[key] = unescape(val);
            }
            for (auto& [k, v] : n.attr) if (k.compare(0, 6, "xmlns:") == 0) ns[k.substr(6)] = v;
            if (auto colon = n.tag.find(':'); colon != std::string::npos) {  // svg:path is a path, sodipodi:path is not
                auto it = ns.find(n.tag.substr(0, colon));
                if (it == ns.end() || it->second.compare(0, 26, "http://www.w3.org/2000/svg") == 0) n.tag = n.tag.substr(colon + 1);
            }
            if (!closed && n.tag == "style") {  // the text of a style sheet (children() skips text)
                size_t e = s.find("</", i);
                std::string text = s.substr(i, e == std::string::npos ? std::string::npos : e - i);
                for (const char* w : {"<![CDATA[", "]]>"})
                    for (size_t k; (k = text.find(w)) != std::string::npos;) text.erase(k, std::strlen(w));
                n.attr["#text"] = text;
                i = e == std::string::npos ? s.size() : e;
                skip_to(">");
            } else if (!closed) children(n);
            parent.children.push_back(std::move(n));
        }
    }
};

// ---- transforms
struct Affine {
    double a = 1, b = 0, c = 0, d = 1, e = 0, f = 0;
    Vec3 apply(const Vec3& p) const { return {a * p.x + c * p.y + e, b * p.x + d * p.y + f, 0}; }
    Affine operator*(const Affine& o) const {  // this after o
        return {a * o.a + c * o.b, b * o.a + d * o.b, a * o.c + c * o.d, b * o.c + d * o.d, a * o.e + c * o.f + e, b * o.e + d * o.f + f};
    }
    bool identity() const { return a == 1 && b == 0 && c == 0 && d == 1 && e == 0 && f == 0; }
};

// The next number of a text as svgelements finds it: [-+]?[0-9]*\.?[0-9]+([eE][-+]?[0-9]+)? ("10." is 10, then a dot). false: none left.
bool next_float(const std::string& s, size_t& i, double& v) {
    auto digit = [&](size_t k) { return k < s.size() && std::isdigit((unsigned char)s[k]); };
    for (; i < s.size(); ++i) {
        size_t k = i;
        if (s[k] == '+' || s[k] == '-') ++k;
        if (!digit(k) && !(k < s.size() && s[k] == '.' && digit(k + 1))) continue;
        while (digit(k)) ++k;
        if (k < s.size() && s[k] == '.' && digit(k + 1)) { ++k; while (digit(k)) ++k; }
        if (k < s.size() && (s[k] == 'e' || s[k] == 'E')) {
            size_t e = k + 1;
            if (e < s.size() && (s[e] == '+' || s[e] == '-')) ++e;
            if (digit(e)) { while (digit(e)) ++e; k = e; }
        }
        v = std::strtod(s.substr(i, k - i).c_str(), nullptr);
        i = k;
        return true;
    }
    return false;
}

std::vector<double> numbers(const std::string& s) {
    std::vector<double> out;
    double v;
    for (size_t i = 0; next_float(s, i, v);) out.push_back(v);
    return out;
}

std::string trim_text(std::string v) {
    while (!v.empty() && std::isspace((unsigned char)v.back())) v.pop_back();
    while (!v.empty() && std::isspace((unsigned char)v.front())) v.erase(v.begin());
    return v;
}

std::string lower_text(std::string v) {
    for (auto& ch : v) ch = (char)std::tolower((unsigned char)ch);
    return v;
}

// Python's float(text): the whole text has to be a number.
bool whole_float(const std::string& text, double& v) {
    std::string t = trim_text(text);
    char* end;
    v = std::strtod(t.c_str(), &end);
    return !t.empty() && *end == 0 && lower_text(t).find('x') == std::string::npos;
}

// svgelements' Length in pixels (96 per inch): the first number of the text and the letters after it; `relative` is what 100% stands for.
double length_px(const std::string& s, double relative) {
    size_t i = 0;
    double v;
    if (!next_float(s, i, v)) return 0;
    size_t e = i;
    while (e < s.size() && (std::isalpha((unsigned char)s[e]) || s[e] == '%')) ++e;
    std::string unit = s.substr(i, e - i);
    if (unit == "%") return v / 100.0 * relative;
    if (unit == "mm") return v * 96.0 * 0.0393701;
    if (unit == "cm") return v * 96.0 * 0.393701;
    if (unit == "in") return v * 96.0;
    if (unit == "pt") return v * 4.0 / 3.0;
    if (unit == "pc") return v * 16.0;
    return v;
}

// svgelements' Matrix.parse: the functions of SVG 1.1 and of CSS (translatex, scaley, skew...), angles in deg (the default), rad, grad, turn
Affine parse_transform(const std::string& text, double width, double height) {
    Affine m;
    std::string t = lower_text(text);
    size_t i = 0;
    while (i < t.size()) {
        size_t open = t.find('(', i), close = open == std::string::npos ? open : t.find(')', open);
        if (close == std::string::npos) break;
        size_t e = open;
        while (e > i && std::isspace((unsigned char)t[e - 1])) --e;
        size_t b = e;
        while (b > i && std::isalpha((unsigned char)t[b - 1])) --b;
        std::string name = t.substr(b, e - b), arg = t.substr(open + 1, close - open - 1);
        std::vector<std::string> v;  // the number and its unit
        double x;
        for (size_t k = 0;;) {
            size_t from = k;
            if (!next_float(arg, k, x)) break;
            while (from < k && !(std::isdigit((unsigned char)arg[from]) || std::strchr("+-.", arg[from]))) ++from;
            while (k < arg.size() && std::isspace((unsigned char)arg[k])) ++k;
            size_t u = k;
            while (u < arg.size() && (std::isalpha((unsigned char)arg[u]) || arg[u] == '%')) ++u;
            v.push_back(arg.substr(from, k - from) + arg.substr(k, u - k));
            k = u;
        }
        auto num = [&](size_t k) { size_t p = 0; double r = 0; if (k < v.size()) next_float(v[k], p, r); return r; };
        auto len = [&](size_t k, double rel) { return k < v.size() ? length_px(v[k], rel) : 0.0; };
        auto angle = [&](size_t k) {
            auto ends = [&](const char* u) { size_t n = std::strlen(u); return v[k].size() >= n && v[k].compare(v[k].size() - n, n, u) == 0; };
            if (k >= v.size()) return 0.0;
            return ends("deg") ? TAU * num(k) / 360.0 : ends("grad") ? TAU * num(k) / 400.0 : ends("rad") ? num(k) : ends("turn") ? TAU * num(k)
                 : ends("%") ? TAU * (num(k) / 100.0) : TAU * num(k) / 360.0;
        };
        auto about = [&](const Affine& a, size_t k) {  // a around the point given by the arguments k and k + 1
            double px = len(k, width), py = len(k + 1, height);
            m = px == 0 && py == 0 ? m * a : m * Affine{1, 0, 0, 1, px, py} * a * Affine{1, 0, 0, 1, -px, -py};
        };
        if (!v.empty()) {
            if (name == "matrix" && v.size() >= 6) m = m * Affine{num(0), num(1), num(2), num(3), len(4, width), len(5, height)};
            else if (name == "translate") m = m * Affine{1, 0, 0, 1, len(0, width), len(1, height)};
            else if (name == "translatex") m = m * Affine{1, 0, 0, 1, len(0, width), 0};
            else if (name == "translatey") m = m * Affine{1, 0, 0, 1, 0, len(0, height)};
            else if (name == "scale") {
                double sx = num(0), sy = v.size() > 1 ? num(1) : sx;
                if (v.size() > 2) m = m * Affine{1, 0, 0, 1, num(2), num(3)} * Affine{sx, 0, 0, sy, 0, 0} * Affine{1, 0, 0, 1, -num(2), -num(3)};
                else m = m * Affine{sx, 0, 0, sy, 0, 0};
            } else if (name == "scalex") m = m * Affine{num(0), 0, 0, 1, 0, 0};
            else if (name == "scaley") m = m * Affine{1, 0, 0, num(0), 0, 0};
            else if (name == "rotate") { double r = angle(0), cs = std::cos(r), sn = std::sin(r); about({cs, sn, -sn, cs, 0, 0}, 1); }
            else if (name == "skew" && v.size() > 1) about({1, std::tan(angle(1)), std::tan(angle(0)), 1, 0, 0}, 2);
            else if (name == "skewx") about({1, std::tan(0.0), std::tan(angle(0)), 1, 0, 0}, 1);
            else if (name == "skewy") about({1, std::tan(angle(0)), std::tan(0.0), 1, 0, 0}, 1);
        }
        i = close + 1;
    }
    return m;
}

// ---- style
const std::map<std::string, const char*>& css_colors() {
    static const std::map<std::string, const char*> css = {
        {"aliceblue", "faf8ff"}, {"antiquewhite", "faebd7"}, {"aqua", "00ffff"}, {"aquamarine", "7fffd4"}, {"azure", "f0ffff"},
        {"beige", "f5f5dc"}, {"bisque", "ffe4c4"}, {"black", "000000"}, {"blanchedalmond", "ffebcd"}, {"blue", "0000ff"},
        {"blueviolet", "8a2be2"}, {"brown", "a52a2a"}, {"burlywood", "deb887"}, {"cadetblue", "5f9ea0"}, {"chartreuse", "7fff00"},
        {"chocolate", "d2691e"}, {"coral", "ff7f50"}, {"cornflowerblue", "6495ed"}, {"cornsilk", "fff8dc"}, {"crimson", "dc143c"},
        {"cyan", "00ffff"}, {"darkblue", "00008b"}, {"darkcyan", "008b8b"}, {"darkgoldenrod", "b8860b"}, {"darkgray", "a9a9a9"},
        {"darkgreen", "006400"}, {"darkgrey", "a9a9a9"}, {"darkkhaki", "bdb76b"}, {"darkmagenta", "8b008b"}, {"darkolivegreen", "556b2f"},
        {"darkorange", "ff8c00"}, {"darkorchid", "9932cc"}, {"darkred", "8b0000"}, {"darksalmon", "e9967a"}, {"darkseagreen", "8fbc8f"},
        {"darkslateblue", "483d8b"}, {"darkslategray", "2f4f4f"}, {"darkslategrey", "2f4f4f"}, {"darkturquoise", "00ced1"},
        {"darkviolet", "9400d3"}, {"deeppink", "ff1493"}, {"deepskyblue", "00bfff"}, {"dimgray", "696969"}, {"dimgrey", "696969"},
        {"dodgerblue", "1e90ff"}, {"firebrick", "b22222"}, {"floralwhite", "fffaf0"}, {"forestgreen", "228b22"}, {"fuchsia", "ff00ff"},
        {"gainsboro", "dcdcdc"}, {"ghostwhite", "f8f8ff"}, {"gold", "ffd700"}, {"goldenrod", "daa520"}, {"gray", "808080"},
        {"grey", "808080"}, {"green", "008000"}, {"greenyellow", "adff2f"}, {"honeydew", "f0fff0"}, {"hotpink", "ff69b4"},
        {"indianred", "cd5c5c"}, {"indigo", "4b0082"}, {"ivory", "fffff0"}, {"khaki", "f0e68c"}, {"lavender", "e6e6fa"},
        {"lavenderblush", "fff0f5"}, {"lawngreen", "7cfc00"}, {"lemonchiffon", "fffacd"}, {"lightblue", "add8e6"}, {"lightcoral", "f08080"},
        {"lightcyan", "e0ffff"}, {"lightgoldenrodyellow", "fafad2"}, {"lightgray", "d3d3d3"}, {"lightgreen", "90ee90"},
        {"lightgrey", "d3d3d3"}, {"lightpink", "ffb6c1"}, {"lightsalmon", "ffa07a"}, {"lightseagreen", "20b2aa"}, {"lightskyblue", "87cefa"},
        {"lightslategray", "778899"}, {"lightslategrey", "778899"}, {"lightsteelblue", "b0c4de"}, {"lightyellow", "ffffe0"},
        {"lime", "00ff00"}, {"limegreen", "32cd32"}, {"linen", "faf0e6"}, {"magenta", "ff00ff"}, {"maroon", "800000"},
        {"mediumaquamarine", "66cdaa"}, {"mediumblue", "0000cd"}, {"mediumorchid", "ba55d3"}, {"mediumpurple", "9370db"},
        {"mediumseagreen", "3cb371"}, {"mediumslateblue", "7b68ee"}, {"mediumspringgreen", "00fa9a"}, {"mediumturquoise", "48d1cc"},
        {"mediumvioletred", "c71585"}, {"midnightblue", "191970"}, {"mintcream", "f5fffa"}, {"mistyrose", "ffe4e1"}, {"moccasin", "ffe4b5"},
        {"navajowhite", "ffdead"}, {"navy", "000080"}, {"oldlace", "fdf5e6"}, {"olive", "808000"}, {"olivedrab", "6b8e23"},
        {"orange", "ffa500"}, {"orangered", "ff4500"}, {"orchid", "da70d6"}, {"palegoldenrod", "eee8aa"}, {"palegreen", "98fb98"},
        {"paleturquoise", "afeeee"}, {"palevioletred", "db7093"}, {"papayawhip", "ffefd5"}, {"peachpuff", "ffdab9"}, {"peru", "cd853f"},
        {"pink", "ffc0cb"}, {"plum", "dda0dd"}, {"powderblue", "b0e0e6"}, {"purple", "800080"}, {"red", "ff0000"}, {"rosybrown", "bc8f8f"}, {"royalblue", "4169e1"}, {"saddlebrown", "8b4513"}, {"salmon", "fa8072"},
        {"sandybrown", "f4a460"}, {"seagreen", "2e8b57"}, {"seashell", "fff5ee"}, {"sienna", "a0522d"}, {"silver", "c0c0c0"},
        {"skyblue", "87ceeb"}, {"slateblue", "6a5acd"}, {"slategray", "708090"}, {"slategrey", "708090"}, {"snow", "fffafa"},
        {"springgreen", "00ff7f"}, {"steelblue", "4682b4"}, {"tan", "d2b48c"}, {"teal", "008080"}, {"thistle", "d8bfd8"},
        {"tomato", "ff6347"}, {"turquoise", "40e0d0"}, {"violet", "ee82ee"}, {"wheat", "f5deb3"}, {"white", "ffffff"},
        {"whitesmoke", "f5f5f5"}, {"yellow", "ffff00"}, {"yellowgreen", "9acd32"}};
    return css;
}

// Color.parse of svgelements: 0xRRGGBBAA. An unknown word, url(#gradient) and "inherit" are black. false: the element is dropped (a ValueError).
bool svg_color(const std::string& v, uint32_t& out) {
    auto pack = [](double r, double g, double b, double opacity) {
        auto crimp = [](double x) { return x > 255 ? 255u : x < 0 ? 0u : (uint32_t)x; };
        return crimp(r) << 24 | crimp(g) << 16 | crimp(b) << 8 | crimp(std::nearbyint(std::clamp(opacity, 0.0, 1.0) * 255.0));
    };
    out = 0xFF;
    size_t h0 = !v.empty() && v[0] == '#' ? 1 : 0;
    if (v.size() >= h0 + 3 && v.size() <= h0 + 8 && v.find_first_not_of("0123456789abcdefABCDEF", h0) == std::string::npos) {
        std::string h = v.substr(h0);
        if (h.size() == 3 || h.size() == 4) { std::string e; for (char ch : h) { e += ch; e += ch; } h = e; }
        if (h.size() == 6) h += "FF";
        if (h.size() == 8) out = (uint32_t)std::stoul(h, nullptr, 16);
        return true;
    }
    bool rgb = v.compare(0, 4, "rgb(") == 0 || v.compare(0, 5, "rgba(") == 0, hsl = v.compare(0, 4, "hsl(") == 0 || v.compare(0, 5, "hsla(") == 0;
    if (rgb || hsl) {  // "rgb(1, 2, 3)", "rgba(10%, 20%, 30%, 0.5)", "hsl(120, 50%, 50%)": only with commas
        size_t open = v.find('('), close = v.find(')', open);
        std::vector<double> n;
        std::vector<bool> pct, whole;
        bool ok = close != std::string::npos;
        std::istringstream parts(v.substr(open + 1, ok ? close - open - 1 : 0));
        for (std::string part; ok && std::getline(parts, part, ',');) {
            part = trim_text(part);
            pct.push_back(!part.empty() && part.back() == '%');
            if (pct.back()) part.pop_back();
            whole.push_back(part.find_first_of(".eE") == std::string::npos);
            double x = 0;
            ok = !part.empty() && part.find_first_not_of("0123456789+-.eE") == std::string::npos && part.back() != '.' && whole_float(part, x);
            n.push_back(x);
        }
        ok = ok && (n.size() == 3 || (n.size() == 4 && !pct[3])) && (rgb ? pct[0] == pct[1] && pct[1] == pct[2] : !pct[0] && pct[1] && pct[2]);
        if (ok) {
            double opacity = n.size() == 4 ? n[3] : 1;
            if (rgb && !pct[0]) {
                if (!whole[0] || !whole[1] || !whole[2]) return false;  // int("1.5")
                out = pack(n[0], n[1], n[2], opacity);
            } else if (rgb) {
                const double ratio = 255.0 / 100.0;
                out = pack(std::nearbyint(n[0] * ratio), std::nearbyint(n[1] * ratio), std::nearbyint(n[2] * ratio), opacity);
            } else {
                double h = TAU * n[0] / 360.0 / TAU, s = std::clamp(n[1] / 100.0, 0.0, 1.0), l = std::clamp(n[2] / 100.0, 0.0, 1.0);
                double v2 = l < 0.5 ? l * (1.0 + s) : (l + s) - (s * l), v1 = 2 * l - v2;
                auto hue = [&](double vh) {
                    if (vh < 0) vh += 1;
                    if (vh > 1) vh -= 1;
                    return 6.0 * vh < 1.0 ? v1 + (v2 - v1) * 6.0 * vh : 2.0 * vh < 1 ? v2 : 3 * vh < 2.0 ? v1 + (v2 - v1) * ((2.0 / 3.0) - vh) * 6.0 : v1;
                };
                out = s == 0 ? pack(255.0 * l, 255.0 * l, 255.0 * l, opacity) : pack(255.0 * hue(h + 1.0 / 3.0), 255.0 * hue(h), 255.0 * hue(h - 1.0 / 3.0), opacity);
            }
            return true;
        }
    }
    std::string name;
    for (char ch : v) if (ch != ' ') name += (char)std::tolower((unsigned char)ch);
    if (name == "transparent") { out = 0; return true; }
    auto it = css_colors().find(name);
    if (!name.empty() && name.size() < 10 && name.find_first_not_of("0123456789") == std::string::npos) out = (uint32_t)std::stoul(name);  // int(v)
    if (it != css_colors().end()) out = (uint32_t)std::stoul(std::string(it->second) + "FF", nullptr, 16);
    return true;
}

// The attributes of an element and, through `parent`, everything it inherits: svgelements hands down every attribute, x, width and rx included,
// except id, class and viewBox; below a <use> its x, y, width and height are gone.
struct Values {
    const Values* parent = nullptr;
    std::map<std::string, std::string> attr;
    bool use = false;
    Affine transform, viewport;  // the transforms down to here; those of the nested <svg> around (non-scaling-stroke)

    const std::string* get(const std::string& k) const {
        const bool own = k == "id" || k == "class" || k == "viewBox" || k == "preserveAspectRatio", box = k == "x" || k == "y" || k == "width" || k == "height";
        for (const Values* v = this; v; v = v->parent) {
            auto it = v->attr.find(k);
            if (it != v->attr.end()) return &it->second;
            if (own || (box && v->parent && v->parent->use)) return nullptr;
        }
        return nullptr;
    }
};

// The rules of the <style> blocks: selector (`*`, tag, #id, .class, tag.class) -> declarations, like svgelements.
using StyleSheet = std::map<std::string, std::string>;

void add_style_sheet(StyleSheet& sheet, std::string css) {
    for (size_t a; (a = css.find("/*")) != std::string::npos;) {  // comments
        size_t b = css.find("*/", a + 2);
        css.erase(a, b == std::string::npos ? std::string::npos : b + 2 - a);
    }
    for (size_t a; (a = css.find("//")) != std::string::npos;) css.erase(a, std::min(css.size(), css.find('\n', a)) - a);
    size_t i = 0;
    while (i < css.size()) {
        size_t open = css.find('{', i);
        if (open == std::string::npos) break;
        size_t close = css.find('}', open);
        if (close == std::string::npos) break;
        std::string body = trim_text(css.substr(open + 1, close - open - 1));
        std::istringstream sels(css.substr(i, open - i));
        std::string sel;
        while (std::getline(sels, sel, ',')) {
            sel = trim_text(sel);
            auto [slot, fresh] = sheet.emplace(sel, body);
            if (fresh) continue;
            if (slot->second.empty() || slot->second.back() != ';') slot->second += ';';
            slot->second += body;
        }
        i = close + 1;
    }
}

struct Walker {
    StyleSheet sheet;  // filled while walking: a rule counts for the elements after its <style>
    std::map<std::string, const Node*> ids;
    std::vector<SvgShape> out;
    std::vector<std::string> groups;
    // SVGMobject.get_mobjects_from: every element makes a VGroup under its id (a later one with the same id takes the name over) or
    // under "numbered_group_N"; numbers 0 to 2 are the root and the two groups modify_xml_tree puts around everything
    std::vector<std::pair<std::string, int>> around;
    std::map<std::string, int> latest;
    std::vector<std::vector<std::pair<std::string, int>>> of_shape;
    int numbered = 3, serial = 0;
    int depth = 0;
    const VMobject* path_style = nullptr;
    bool drawn = true;  // false inside <defs>, <clipPath> and <pattern> (a <symbol>, <mask> or <marker> elsewhere is drawn, as in Manim)
    double width = 1000, height = 1000;  // what percentages stand for

    void index(const Node& n) {
        if (auto* id = n.get("id")) ids[*id] = &n;
        for (auto& c : n.children) index(c);
    }

    // SVG.parse: the attributes (lowest), the style sheet, the style attribute (highest); currentColor; the transform
    void compile(Values& v, const std::string& tag) {
        std::string style;
        auto rule = [&](const std::string& sel, bool separate) {
            auto it = sheet.find(sel);
            if (it == sheet.end()) return;
            if (separate && !style.empty()) style += ';';
            style += it->second;
        };
        rule("*", false);
        rule(tag, false);
        if (auto* id = v.get("id")) rule("#" + *id, true);
        if (auto* cls = v.get("class")) {
            std::istringstream names(*cls);
            for (std::string name; std::getline(names, name, ' ');) { rule("." + name, true); rule(tag + "." + name, true); }
        }
        if (auto it = v.attr.find("style"); it != v.attr.end()) style += (style.empty() ? "" : ";") + it->second;
        std::istringstream items(style);
        for (std::string item; std::getline(items, item, ';');) {
            auto colon = item.find(':');
            if (colon == std::string::npos || item.find(':', colon + 1) != std::string::npos) continue;
            v.attr[trim_text(item.substr(0, colon))] = trim_text(item.substr(colon + 1));
        }
        for (auto k : {"fill", "stroke"})
            if (auto it = v.attr.find(k); it != v.attr.end() && it->second == "currentColor") it->second = *v.get("color");
        if (v.parent) { v.transform = v.parent->transform; v.viewport = v.parent->viewport; }
        if (auto it = v.attr.find("transform"); it != v.attr.end()) v.transform = v.transform * parse_transform(it->second, width, height);
    }

    static bool hidden(const Values& v) { auto* d = v.get("display"); return d && lower_text(*d) == "none"; }

    // A nested <svg>: Viewbox.transform; the size stays the base of percentages for everything that follows, as in svgelements
    void nested(Values& v) {
        auto len = [&](const char* k, const char* none, double rel) { auto* t = v.get(k); return length_px(t ? *t : none, rel); };
        const double w = len("width", "100%", width), h = len("height", "100%", height), x = len("x", "0", width), y = len("y", "0", height);
        width = w; height = h;
        auto* box = v.get("viewBox");
        if (!box) return;
        auto b = numbers(*box);
        if (b.size() < 4) return;
        std::string align = "xMidyMid", how = "meet";
        if (auto* par = v.get("preserveAspectRatio")) {
            size_t sp = par->find(' ');
            align = par->substr(0, sp);
            if (sp != std::string::npos) how = par->substr(sp + 1, par->find(' ', sp + 1) - sp - 1);
        }
        double sx = w / b[2], sy = h / b[3];
        if (align != "none" && how == "meet") sx = sy = std::min(sx, sy);
        else if (align != "none" && how == "slice") sx = sy = std::max(sx, sy);
        double tx = x - b[0] * sx, ty = y - b[1] * sy;
        align = lower_text(align);
        for (auto& [word, part] : {std::make_pair("mid", 0.5), std::make_pair("max", 1.0)}) {
            if (align.find(std::string("x") + word) != std::string::npos) tx += (w - b[2] * sx) * part;
            if (align.find(std::string("y") + word) != std::string::npos) ty += (h - b[3] * sy) * part;
        }
        v.transform = v.transform * Affine{1, 0, 0, 1, tx, ty} * Affine{sx, 0, 0, sy, 0, 0};
        v.viewport = v.transform;
        width = b[2]; height = b[3];
    }

    // The mobject of a shape (SVGMobject.get_mob_from_shape_element), its transform and its stroke width applied as svgelements' reify does:
    // a rect, circle or ellipse that is turned, skewed or mirrored keeps the plain stroke width.
    MobPtr shape(const std::string& t, const Values& v) {
        const Affine& a = v.transform;
        auto len = [&](const char* k, double none, double rel) { auto* s = v.get(k); return s ? length_px(*s, rel) : none; };
        const bool upright = a.a * a.d >= 0 && a.b == 0 && a.c == 0 && a.a != 0 && a.d != 0;
        const double sx = upright ? a.a : 1, sy = upright ? a.d : 1, tx = upright ? a.e : 0, ty = upright ? a.f : 0;
        MobPtr m;
        bool reified = true;
        if (t == "path") {
            auto* d = v.get("d");
            if (!d) return nullptr;
            m = VMobject::make("VMobjectFromSVGPath");
            if (path_style) {
                m->fill_color = path_style->fill_color; m->fill_opacity = path_style->fill_opacity;
                m->stroke_color = path_style->stroke_color; m->stroke_opacity = path_style->stroke_opacity;
            }
            const double mat[6] = {a.a, a.b, a.c, a.d, a.e, a.f};
            m->points = svg_path_points(*d, a.identity() ? nullptr : mat);
        } else if (t == "rect") {
            double w = len("width", 1, width), h = len("height", 1, height), x = len("x", 0, width), y = len("y", 0, height);
            const bool has_x = v.get("rx"), has_y = v.get("ry");
            double rx = has_x ? len("rx", 0, w) : has_y ? len("ry", 0, h) : 0, ry = has_y ? len("ry", 0, h) : rx;
            if (rx == 0 || ry == 0) rx = ry = 0;
            else { rx = std::min(rx, w / 2.0); ry = std::min(ry, h / 2.0); }
            x = x * sx + tx; y = y * sy + ty; rx *= sx; ry *= sy; w *= sx; h *= sy;
            if (w == 0 || h == 0) return nullptr;  // is_degenerate: no width or no height
            if (rx == 0 || ry == 0) m = Rectangle(w, h);
            else {
                m = RoundedRectangle(w, h * rx / ry, rx);
                m->stretch_to_fit(h, 1);
            }
            m->shift({x + w / 2, y + h / 2, 0});
            reified = upright;
        } else if (t == "circle" || t == "ellipse") {
            const bool has_r = v.get("r");
            double rx = has_r ? len("r", 1, width) : len("rx", 1, width), ry = has_r ? len("r", 1, height) : len("ry", 1, height);
            const double cx = len("cx", 0, width) * sx + tx, cy = len("cy", 0, height) * sy + ty;
            rx *= sx; ry *= sy;
            if (rx == 0 || ry == 0) return nullptr;  // a zero radius is not drawn
            m = Circle(rx);
            if (rx != ry) m->stretch_to_fit(2 * ry, 1);
            m->shift({cx, cy, 0});
            reified = upright;
        } else if (t == "line") {
            m = Line(a.apply({len("x1", 0, width), len("y1", 0, height), 0}), a.apply({len("x2", 0, width), len("y2", 0, height), 0}));
        } else {  // polygon, polyline
            auto* pts = v.get("points");
            if (!pts) return nullptr;
            auto n = numbers(*pts);
            std::vector<Vec3> p;
            for (size_t k = 0; k + 1 < n.size(); k += 2) p.push_back(a.apply({n[k], n[k + 1], 0}));
            if (p.empty()) return nullptr;
            if (t == "polygon") m = Polygon(p);
            else { m = VMobject::make("VMobject"); m->set_points_as_corners(p); }
        }
        if (!m || !m->has_points()) return nullptr;
        // apply_style_to_mobject: what is "none" keeps the colour of the class it builds (red for a circle, blue for a polygon)
        uint32_t fill = 0, stroke = 0;
        const std::string &fs = *v.get("fill"), &ss = *v.get("stroke");
        const bool filled = fs != "none", stroked = ss != "none";
        if ((filled && !svg_color(fs, fill)) || (stroked && !svg_color(ss, stroke))) return nullptr;
        auto paint = [&](uint32_t c, const char* k, Color& color, double& opacity) {
            double o = (c & 255) / 255.0, x;
            if (auto* s = v.get(k); s && whole_float(*s, x)) o = std::clamp(std::nearbyint(x * 255.0), 0.0, 255.0) / 255.0;
            color = {(c >> 24) / 255.0, (c >> 16 & 255) / 255.0, (c >> 8 & 255) / 255.0, 1};
            opacity = o;
        };
        if (filled) paint(fill, "fill-opacity", m->fill_color, m->fill_opacity);
        m->stroke_width = 0;
        if (stroked) {
            paint(stroke, "stroke-opacity", m->stroke_color, m->stroke_opacity);
            m->stroke_width = len("stroke-width", 1, std::sqrt(width * width + height * height));
            auto* ve = v.get("vector-effect");
            const Affine& s = ve && ve->find("non-scaling-stroke") != std::string::npos ? v.viewport : a;
            if (reified) m->stroke_width *= std::sqrt(std::fabs(s.a * s.d - s.c * s.b));
        }
        if (!reified) for (auto& p : m->points) p = a.apply(p);
        return m;
    }

    void walk(const Node& n, const Values& parent) {
        if (depth > 200) return;  // <use> cycles
        Values v;
        v.parent = &parent;
        v.attr = n.attr;
        compile(v, n.tag);
        if (hidden(v)) return;  // display:none drops the element and its children
        if (n.tag == "style") { if (auto* t = n.get("#text")) add_style_sheet(sheet, *t); return; }
        ++depth;
        const std::string* id = n.get("id");
        if (id) groups.push_back(*id);
        const std::string& t = n.tag;
        const bool drawn_before = drawn, is_shape = t == "path" || t == "rect" || t == "circle" || t == "ellipse" || t == "line" || t == "polygon" || t == "polyline";
        const bool counts = drawn && (is_shape || t == "g" || t == "svg" || t == "use");
        if (counts) {
            around.push_back({id ? *id : "numbered_group_" + std::to_string(numbered++), ++serial});
            latest[around.back().first] = serial;
        }
        if (t == "defs" || t == "clipPath" || t == "pattern") drawn = false;
        if (t == "svg") nested(v);
        else if (t == "use") {
            auto *x = v.get("x"), *y = v.get("y");
            v.transform = v.transform * Affine{1, 0, 0, 1, x ? length_px(*x, width) : 0, y ? length_px(*y, height) : 0};
            v.use = true;
        } else if (is_shape)
            if (auto m = drawn ? shape(t, v) : nullptr) {
                out.push_back({m, groups, {}});
                of_shape.emplace_back(around.begin(), around.end() - 1);  // (not in the group of its own name)
            }
        for (auto& c : n.children) walk(c, v);
        if (t == "use") {
            auto* href = n.get("href");
            if (!href) href = n.get("xlink:href");
            auto it = href && !href->empty() ? ids.find(href->substr(1)) : ids.end();
            if (it != ids.end()) walk(*it->second, v);  // also drawn when it stands in <defs>
        }
        drawn = drawn_before;
        if (counts) around.pop_back();
        if (id) groups.pop_back();
        --depth;
    }
};

}  // namespace

std::vector<SvgShape> parse_svg(const std::string& xml, const std::map<std::string, std::string>& svg_default, const VMobject* path_style) {
    Node root;
    Xml x(xml);
    x.children(root);
    const Node* svg = nullptr;
    for (auto& c : root.children) if (c.tag == "svg") svg = &c;
    if (!svg) throw std::runtime_error("not an SVG file");
    Walker w;
    w.path_style = path_style;
    for (auto& c : svg->children) w.index(c);
    // SVGMobject.modify_xml_tree: the children of the root stand in two groups, one with svg_default, one with the style of the root.
    // Nothing else of the root counts: not its viewBox, size, transform, color or class.
    Values base, config, style;
    base.attr = {{"color", "black"}, {"fill", "black"}, {"stroke", "none"}};
    config.parent = &base;
    config.attr = svg_default;
    style.parent = &config;
    for (auto k : {"fill", "fill-opacity", "stroke", "stroke-opacity", "stroke-width", "style"})
        if (auto* v = svg->get(k)) style.attr[k] = *v;
    w.compile(style, "g");
    for (auto& c : svg->children) w.walk(c, style);
    for (size_t k = 0; k < w.out.size(); ++k)
        for (auto& [name, at] : w.of_shape[k]) if (w.latest[name] == at) w.out[k].named.push_back(name);
    return std::move(w.out);
}

MobPtr SVGMobject(const std::string& file_name, double height, double width, bool should_center,
                  const std::map<std::string, std::string>& svg_default, const VMobject* path_style) {
    std::ifstream f(file_name, std::ios::binary);
    if (!f) {  // seek_full_path_from_defaults: the name, then with ".svg"
        f.clear();
        f.open(file_name + ".svg", std::ios::binary);
    }
    if (!f) throw std::runtime_error("cannot open " + file_name);
    std::stringstream ss;
    ss << f.rdbuf();
    auto g = VMobject::make("SVGMobject");
    for (auto& s : parse_svg(ss.str(), svg_default, path_style)) {
        for (auto& name : s.named) s.mob->attrs["svg_group:" + name] = 1;  // id_to_vgroup_dict
        g->add(s.mob);
    }
    g->rotate(PI, RIGHT);  // flip(RIGHT): SVG's y axis points down
    for (auto* m : g->family()) for (auto& p : m->points) p.z = 0;
    if (should_center) g->move_to(ORIGIN);
    if (height > 0 && g->height() > 1e-12) g->scale(height / g->height());
    if (width > 0 && g->width() > 1e-12) g->scale(width / g->width());
    return g;
}

}  // namespace mc
