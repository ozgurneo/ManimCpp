#include "svg.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <map>
#include <sstream>
#include <stdexcept>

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
            if (auto colon = n.tag.find(':'); colon != std::string::npos) n.tag = n.tag.substr(colon + 1);  // svg:path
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

std::vector<double> numbers(const std::string& s) {
    std::vector<double> out;
    const char* p = s.c_str();
    while (*p) {
        char* end;
        double v = std::strtod(p, &end);
        if (end == p) { ++p; continue; }
        out.push_back(v);
        p = end;
    }
    return out;
}

Affine parse_transform(const std::string& t) {
    Affine m;
    size_t i = 0;
    while (i < t.size()) {
        size_t open = t.find('(', i), close = t.find(')', i);
        if (open == std::string::npos || close == std::string::npos || close < open) break;
        std::string name;
        for (size_t k = i; k < open; ++k) if (std::isalpha((unsigned char)t[k])) name += t[k];
        auto v = numbers(t.substr(open + 1, close - open - 1));
        Affine x;
        if (name == "matrix" && v.size() >= 6) x = {v[0], v[1], v[2], v[3], v[4], v[5]};
        else if (name == "translate" && !v.empty()) x = {1, 0, 0, 1, v[0], v.size() > 1 ? v[1] : 0};
        else if (name == "scale" && !v.empty()) x = {v[0], 0, 0, v.size() > 1 ? v[1] : v[0], 0, 0};
        else if (name == "rotate" && !v.empty()) {
            double r = v[0] * DEGREES, cs = std::cos(r), sn = std::sin(r);
            x = {cs, sn, -sn, cs, 0, 0};
            if (v.size() >= 3) x = Affine{1, 0, 0, 1, v[1], v[2]} * x * Affine{1, 0, 0, 1, -v[1], -v[2]};
        } else if (name == "skewX" && !v.empty()) x = {1, 0, std::tan(v[0] * DEGREES), 1, 0, 0};
        else if (name == "skewY" && !v.empty()) x = {1, std::tan(v[0] * DEGREES), 0, 1, 0, 0};
        m = m * x;
        i = close + 1;
    }
    return m;
}

// A length in user units (px).
double length(const std::string* s, double fallback = 0) {
    if (!s || s->empty()) return fallback;
    char* end;
    double v = std::strtod(s->c_str(), &end);
    if (end == s->c_str()) return fallback;
    std::string unit(end);
    if (unit == "pt") v *= 96.0 / 72.0;
    else if (unit == "mm") v *= 96.0 / 25.4;
    else if (unit == "cm") v *= 96.0 / 2.54;
    else if (unit == "in") v *= 96.0;
    else if (unit == "pc") v *= 16.0;
    return v;
}

// ---- style
struct Style {
    bool fill_none = false, stroke_none = true;
    Color fill{0, 0, 0, 1}, stroke{0, 0, 0, 1}, current{0, 0, 0, 1};  // current: the `color` property, what currentColor stands for
    double fill_opacity = 1, stroke_opacity = 1, stroke_width = 0;  // Manim's svg_default: stroke_width 0
    double fill_alpha = 1, stroke_alpha = 1;  // the alpha of rgba(), hsla() and #rrggbbaa colours
    bool display_none = false, non_scaling_stroke = false;
};

std::string trim_text(std::string v) {
    while (!v.empty() && std::isspace((unsigned char)v.back())) v.pop_back();
    while (!v.empty() && std::isspace((unsigned char)v.front())) v.erase(v.begin());
    return v;
}

// h in degrees, s and l in 0..1
Color hsl_color(double h, double s, double l, double a) {
    h = std::fmod(h, 360.0);
    if (h < 0) h += 360.0;
    auto f = [&](double n) {
        double k = std::fmod(n + h / 30.0, 12.0), amp = s * std::min(l, 1 - l);
        return l - amp * std::max(-1.0, std::min({k - 3, 9 - k, 1.0}));
    };
    return {f(0), f(8), f(4), a};
}

const std::map<std::string, const char*>& css_colors() {
    static const std::map<std::string, const char*> css = {
        {"aliceblue", "f0f8ff"}, {"antiquewhite", "faebd7"}, {"aqua", "00ffff"}, {"aquamarine", "7fffd4"}, {"azure", "f0ffff"},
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
        {"pink", "ffc0cb"}, {"plum", "dda0dd"}, {"powderblue", "b0e0e6"}, {"purple", "800080"}, {"rebeccapurple", "663399"},
        {"red", "ff0000"}, {"rosybrown", "bc8f8f"}, {"royalblue", "4169e1"}, {"saddlebrown", "8b4513"}, {"salmon", "fa8072"},
        {"sandybrown", "f4a460"}, {"seagreen", "2e8b57"}, {"seashell", "fff5ee"}, {"sienna", "a0522d"}, {"silver", "c0c0c0"},
        {"skyblue", "87ceeb"}, {"slateblue", "6a5acd"}, {"slategray", "708090"}, {"slategrey", "708090"}, {"snow", "fffafa"},
        {"springgreen", "00ff7f"}, {"steelblue", "4682b4"}, {"tan", "d2b48c"}, {"teal", "008080"}, {"thistle", "d8bfd8"},
        {"tomato", "ff6347"}, {"turquoise", "40e0d0"}, {"violet", "ee82ee"}, {"wheat", "f5deb3"}, {"white", "ffffff"},
        {"whitesmoke", "f5f5f5"}, {"yellow", "ffff00"}, {"yellowgreen", "9acd32"}};
    return css;
}

// `current`: what currentColor stands for; `alpha` receives the alpha of rgba(), hsla() and #rgba / #rrggbbaa colours
bool svg_color(std::string v, Color& out, bool& none, double& alpha, const Color& current = {0, 0, 0, 1}) {
    v = trim_text(v);
    if (v.empty() || v == "inherit") return false;
    none = false;
    alpha = 1;
    std::string lower = v;
    for (auto& ch : lower) ch = (char)std::tolower((unsigned char)ch);
    if (lower == "none" || lower == "transparent") { none = true; return true; }
    if (lower == "currentcolor") { out = current; return true; }
    if (v[0] == '#') {
        std::string h = v.substr(1);
        if (h.find_first_not_of("0123456789abcdefABCDEF") != std::string::npos) return false;
        if (h.size() == 3 || h.size() == 4) { std::string e; for (char ch : h) { e += ch; e += ch; } h = e; }
        if (h.size() != 6 && h.size() != 8) return false;
        out = Color::from_hex("#" + h.substr(0, 6));
        if (h.size() == 8) alpha = std::stoi(h.substr(6, 2), nullptr, 16) / 255.0;
        return true;
    }
    auto args = [&](size_t from) {  // numbers of "rgb(255, 0 0 / 50%)", percentages scaled to 0..1 by the caller
        std::vector<double> n;
        std::vector<bool> pct;
        const char* p = v.c_str() + from;
        while (*p) {
            char* end;
            double x = std::strtod(p, &end);
            if (end == p) { ++p; continue; }
            n.push_back(x);
            pct.push_back(*end == '%');
            p = end;
        }
        return std::make_pair(n, pct);
    };
    bool fn_rgb = lower.compare(0, 4, "rgb(") == 0 || lower.compare(0, 5, "rgba(") == 0, fn_hsl = lower.compare(0, 4, "hsl(") == 0 || lower.compare(0, 5, "hsla(") == 0;
    if (fn_rgb || fn_hsl) {
        auto [n, pct] = args(v.find('(') + 1);
        if (n.size() < 3) return false;
        if (n.size() >= 4) alpha = std::clamp(pct[3] ? n[3] / 100.0 : n[3], 0.0, 1.0);
        if (fn_rgb) {
            auto ch = [&n = n, &pct = pct](size_t k) { return std::clamp(pct[k] ? n[k] / 100.0 : n[k] / 255.0, 0.0, 1.0); };
            out = {ch(0), ch(1), ch(2), 1};
        } else out = hsl_color(n[0], std::clamp(n[1] / 100.0, 0.0, 1.0), std::clamp(n[2] / 100.0, 0.0, 1.0), 1);
        return true;
    }
    auto it = css_colors().find(lower);
    if (it == css_colors().end()) return false;
    out = Color::from_hex(std::string("#") + it->second);
    return true;
}

void apply_property(Style& st, const std::string& k, const std::string& v) {
    if (k == "color") { bool none; double a; svg_color(v, st.current, none, a); }
    else if (k == "fill") { double a; if (svg_color(v, st.fill, st.fill_none, a, st.current)) st.fill_alpha = a; }
    else if (k == "stroke") { double a; if (svg_color(v, st.stroke, st.stroke_none, a, st.current)) st.stroke_alpha = a; }
    else if (k == "fill-opacity") st.fill_opacity = std::strtod(v.c_str(), nullptr);
    else if (k == "stroke-opacity") st.stroke_opacity = std::strtod(v.c_str(), nullptr);
    else if (k == "stroke-width") st.stroke_width = length(&v);
    else if (k == "display") { std::string t = trim_text(v); for (auto& ch : t) ch = (char)std::tolower((unsigned char)ch); st.display_none = t == "none"; }
    else if (k == "vector-effect") st.non_scaling_stroke = trim_text(v) == "non-scaling-stroke";
}

// The rules of the <style> blocks: selector (`*`, tag, #id, .class, tag.class) -> declarations, like svgelements.
using StyleSheet = std::map<std::string, std::string>;

void add_style_sheet(StyleSheet& sheet, std::string css) {
    for (size_t a; (a = css.find("/*")) != std::string::npos;) {  // comments
        size_t b = css.find("*/", a + 2);
        css.erase(a, b == std::string::npos ? std::string::npos : b + 2 - a);
    }
    size_t i = 0;
    while (i < css.size()) {
        size_t open = css.find('{', i);
        if (open == std::string::npos) break;
        size_t close = css.find('}', open);
        if (close == std::string::npos) close = css.size();
        std::string body = trim_text(css.substr(open + 1, close - open - 1));
        std::istringstream sels(css.substr(i, open - i));
        std::string sel;
        while (std::getline(sels, sel, ',')) {
            sel = trim_text(sel);
            if (sel.empty()) continue;
            auto& slot = sheet[sel];
            if (!slot.empty() && slot.back() != ';') slot += ';';
            slot += body;
        }
        i = close + 1;
    }
}

void apply_declarations(Style& st, const std::string& decls) {  // "fill:#fff; stroke:none"
    std::istringstream items(decls);
    std::string item;
    while (std::getline(items, item, ';')) {
        auto colon = item.find(':');
        if (colon == std::string::npos) continue;
        apply_property(st, trim_text(item.substr(0, colon)), item.substr(colon + 1));
    }
}

Style style_of(const Node& n, Style st, const StyleSheet& sheet = {}) {
    for (auto k : {"color", "fill", "stroke", "fill-opacity", "stroke-opacity", "stroke-width", "display", "vector-effect"})
        if (auto* v = n.get(k)) apply_property(st, k, *v);
    // style sheet (lowest), then the inline style (highest): `*`, tag, #id, then each class and tag.class
    auto rule = [&](const std::string& sel) { auto it = sheet.find(sel); if (it != sheet.end()) apply_declarations(st, it->second); };
    if (!sheet.empty()) {
        rule("*");
        rule(n.tag);
        if (auto* id = n.get("id")) rule("#" + *id);
        if (auto* cls = n.get("class")) {
            std::istringstream names(*cls);
            std::string name;
            while (std::getline(names, name, ' ')) {
                if (name.empty()) continue;
                rule("." + name);
                rule(n.tag + "." + name);
            }
        }
    }
    if (auto* css = n.get("style")) apply_declarations(st, *css);
    return st;
}

struct Walker {
    StyleSheet sheet;
    std::map<std::string, const Node*> ids;
    std::vector<SvgShape> out;
    std::vector<std::string> groups;
    int depth = 0;

    void index(const Node& n) {
        if (n.tag == "style") if (auto* t = n.get("#text")) add_style_sheet(sheet, *t);
        if (auto* id = n.get("id")) ids[*id] = &n;
        for (auto& c : n.children) index(c);
    }

    MobPtr shape(const Node& n) {
        const std::string& t = n.tag;
        if (t == "path") {
            auto* d = n.get("d");
            if (!d) return nullptr;
            auto m = VMobject::make("VMobjectFromSVGPath");
            m->points = svg_path_points(*d);
            return m;
        }
        if (t == "rect") {
            double w = length(n.get("width")), h = length(n.get("height")), x = length(n.get("x")), y = length(n.get("y"));
            if (w == 0 || h == 0) return nullptr;  // svgelements drops a rect without width or height
            double rx = length(n.get("rx")), ry = length(n.get("ry"), rx);
            if (rx == 0) rx = ry;
            MobPtr m;
            if (rx == 0 || ry == 0) m = Rectangle(w, h);
            else {
                m = RoundedRectangle(w, h * rx / ry, rx);
                m->stretch_to_fit(h, 1);
            }
            m->shift({x + w / 2, y + h / 2, 0});
            return m;
        }
        if (t == "circle" || t == "ellipse") {
            double rx = length(n.get(t == "circle" ? "r" : "rx")), ry = t == "circle" ? rx : length(n.get("ry"), rx);
            if (rx == 0 || ry == 0) return nullptr;  // a zero radius is not drawn
            auto m = Circle(rx);
            if (rx != ry) m->stretch_to_fit(2 * ry, 1);
            m->shift({length(n.get("cx")), length(n.get("cy")), 0});
            return m;
        }
        if (t == "line") return Line({length(n.get("x1")), length(n.get("y1")), 0}, {length(n.get("x2")), length(n.get("y2")), 0});
        if (t == "polygon" || t == "polyline") {
            auto* pts = n.get("points");
            if (!pts) return nullptr;
            auto v = numbers(*pts);
            std::vector<Vec3> p;
            for (size_t k = 0; k + 1 < v.size(); k += 2) p.push_back({v[k], v[k + 1], 0});
            if (t == "polygon") return Polygon(p);
            auto m = VMobject::make("VMobject");
            m->set_points_as_corners(p);
            return m;
        }
        return nullptr;
    }

    void walk(const Node& n, Affine aff, Style st) {
        static const char* skipped[] = {"defs", "symbol", "clipPath", "mask", "style", "metadata", "title", "desc", "pattern",
                                        "linearGradient", "radialGradient", "marker", "filter", "text"};
        for (auto s : skipped) if (n.tag == s) return;
        if (++depth > 64) { --depth; return; }  // <use> cycles
        st = style_of(n, st, sheet);
        if (st.display_none) { --depth; return; }  // display:none drops the element and its children
        if (auto* t = n.get("transform")) aff = aff * parse_transform(*t);
        auto* id = n.get("id");
        if (id) groups.push_back(*id);
        if (n.tag == "use") {
            auto* href = n.get("href");
            if (!href) href = n.get("xlink:href");
            aff = aff * Affine{1, 0, 0, 1, length(n.get("x")), length(n.get("y"))};
            if (href && !href->empty() && (*href)[0] == '#') {
                auto it = ids.find(href->substr(1));
                if (it != ids.end()) {
                    // the referenced element itself is drawn even when it sits in <defs>
                    const Node& target = *it->second;
                    if (target.tag == "symbol") for (auto& c : target.children) walk(c, aff, st);
                    else walk(target, aff, st);
                }
            }
        } else if (auto m = shape(n)) {
            if (m->has_points()) {
                if (!aff.identity()) for (auto& p : m->points) p = aff.apply(p);
                // Without a fill or stroke Manim keeps the colour of the class it builds (white, red for Circle);
                // that shows when stroke_width or fill_opacity is set on the SVGMobject afterwards.
                Color unset = n.tag == "circle" || n.tag == "ellipse" ? parse_color("RED") : Color{1, 1, 1, 1};
                m->fill_color = st.fill_none ? Color{1, 1, 1, 1} : st.fill;
                m->fill_opacity = st.fill_none ? 0 : st.fill_opacity * st.fill_alpha;
                m->stroke_color = st.stroke_none ? unset : st.stroke;
                m->stroke_opacity = st.stroke_opacity * st.stroke_alpha;
                // implicit_stroke_width: the width scales with the transform (sqrt of |det|), unless non-scaling-stroke
                double det = std::fabs(aff.a * aff.d - aff.b * aff.c);
                m->stroke_width = st.stroke_none ? 0 : st.stroke_width * (st.non_scaling_stroke ? 1.0 : std::sqrt(det));
                out.push_back({m, groups});
            }
        } else {
            for (auto& c : n.children) walk(c, aff, st);
        }
        if (id) groups.pop_back();
        --depth;
    }
};

}  // namespace

std::vector<SvgShape> parse_svg(const std::string& xml) {
    Node root;
    Xml x(xml);
    x.children(root);
    const Node* svg = nullptr;
    for (auto& c : root.children) if (c.tag == "svg") svg = &c;
    if (!svg) throw std::runtime_error("not an SVG file");
    Walker w;
    w.index(*svg);
    // like Manim, the viewBox and the size of the root element are ignored: only the shapes count
    Style st = style_of(*svg, Style(), w.sheet);
    for (auto& c : svg->children) w.walk(c, Affine(), st);
    return std::move(w.out);
}

MobPtr SVGMobject(const std::string& file_name, double height, double width, bool should_center) {
    std::ifstream f(file_name, std::ios::binary);
    if (!f) {  // seek_full_path_from_defaults: the name, then with ".svg"
        f.clear();
        f.open(file_name + ".svg", std::ios::binary);
    }
    if (!f) throw std::runtime_error("cannot open " + file_name);
    std::stringstream ss;
    ss << f.rdbuf();
    auto g = VMobject::make("SVGMobject");
    for (auto& s : parse_svg(ss.str())) g->add(s.mob);
    g->rotate(PI, RIGHT);  // flip(RIGHT): SVG's y axis points down
    for (auto* m : g->family()) for (auto& p : m->points) p.z = 0;
    if (should_center) g->move_to(ORIGIN);
    if (height > 0 && g->height() > 1e-12) g->scale(height / g->height());
    if (width > 0 && g->width() > 1e-12) g->scale(width / g->width());
    return g;
}

}  // namespace mc
