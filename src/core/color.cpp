// Manim's named colours. Generated from manim 0.22.1; more are registered at
// runtime from data/manim_api.json when Manim adds new ones.
#include <stdexcept>
#include "math.h"
#include <cctype>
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

// the nearest 8-bit colour: for folding a computed colour (interpolate_color...) into a "#RRGGBB" parameter, and for colour pickers
std::string Color::to_hex_nearest() const {
    char buf[16];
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
