#pragma once
// Which statements of a script change what a value was read from. In Python `start = dot.get_center()` is the place of the dot
// at that line, whatever happens to the dot later; the importer and the runner (py_run.cpp) keep such a value as the text of
// the call, which may stand for it only as long as nothing it reads has changed. Both write every statement into a ChangeLog
// and ask it. When in doubt the answer is yes: that only costs a question to the engine.
#include <algorithm>
#include <cctype>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace mc::py {

class ChangeLog {
public:
    std::function<bool(const std::string&)> known;  // is it the name of an object?

    size_t size() const { return entries_.size(); }
    // One statement, its variables replaced by what they stand for
    void add(const std::string& line) {
        Entry e;
        const size_t eq = assigned(line);
        const std::string left = eq == std::string::npos ? "" : trimmed(line.substr(0, eq)), call = trimmed(eq == std::string::npos ? line : line.substr(eq + 1));
        const bool makes = name_only(left);
        if (!left.empty() && !makes) e.names = words(left);  // a.width = 3
        if (line.compare(0, 9, "# numeric") == 0) all_ = true;  // an updater that computes: what it changes is not known here
        else if (left.empty() && call.compare(0, 5, "self.") == 0) {
            const size_t open = call.find_first_of("(.", 5);
            const std::string m = call.substr(5, open == std::string::npos ? open : open - 5);
            static const std::set<std::string> still{"add", "remove", "bring_to_front", "bring_to_back", "add_foreground_mobject", "add_foreground_mobjects", "remove_foreground_mobject",
                "remove_foreground_mobjects", "add_sound", "next_section", "add_subcaption", "clear"};
            chains(call, [&](const std::string& w, bool, bool changes) { if (changes) e.names.push_back(w); });
            if (!still.count(m)) {
                if (m != "wait" && m != "pause" && m != "wait_until") for (auto& w : words(call)) e.names.push_back(w);
                if (m == "move_camera" || m.find("camera") != std::string::npos) e.names.push_back("camera");
                e.names.insert(e.names.end(), updated_.begin(), updated_.end());
                e.all = all_;
            }
        } else {
            const bool updater = line.find("always_") != std::string::npos || line.find("updater") != std::string::npos || line.find("TracedPath(") != std::string::npos;
            std::string first = makes ? left : "";
            chains(call, [&](const std::string& w, bool bare, bool changes) {
                if (changes) (updater ? updated_ : e.names).push_back(w);
                if (first.empty()) first = w;
                else if (bare) join(first, w);
            });
            if (updater && !first.empty()) updated_.push_back(first);
            const size_t dot = call.rfind(".set_", call.find('('));
            if (left.empty() && dot != std::string::npos && call.find('(') == call.rfind('(')) e.style = style(call.substr(dot + 1, call.find('(') - dot - 1));
        }
        entries_.push_back(std::move(e));
    }
    // Has a statement from number `from` on changed something `expr` reads? `from` moves behind what was looked at.
    bool changed(const std::string& expr, size_t& from) const {
        if (from >= entries_.size()) return false;
        std::set<std::string> roots;
        for (auto& w : words(expr)) roots.insert(find(w));
        const bool colours = expr.find("color") != std::string::npos || expr.find("opacity") != std::string::npos || expr.find("stroke") != std::string::npos;
        for (; from < entries_.size(); ++from) {
            auto& e = entries_[from];
            if (roots.empty() || (e.style && !colours)) continue;
            if (e.all) return true;
            for (auto& n : e.names) if (roots.count(find(n))) return true;
        }
        return false;
    }
    // Does the text read a value of an object (a.get_center(), a.width, ax.c2p(1, 2))?
    bool reading(const std::string& s) const {
        bool any = false;
        each_word(s, [&](size_t b, size_t e) {
            if (any || (b > 0 && s[b - 1] == '.') || e >= s.size() || (s[e] != '.' && s[e] != '[') || !known || !known(s.substr(b, e - b))) return;
            size_t k = e;
            while (k < s.size() && (s[k] == '.' || s[k] == '[' || s[k] == '(')) {
                if (s[k] != '.') { k = behind(s, k); continue; }
                size_t q = ++k;
                while (k < s.size() && word(s[k])) ++k;
                const std::string m = s.substr(q, k - q);
                if (k < s.size() && s[k] == '(' ? value_method(m) : value_attribute(m)) any = true;
            }
        });
        return any;
    }

private:
    struct Entry { std::vector<std::string> names; bool all = false, style = false; };
    std::vector<Entry> entries_;
    std::map<std::string, std::string> up_;  // objects that are parts of each other: one tree
    std::vector<std::string> updated_;       // what has an updater, or is changed by one
    bool all_ = false;

    static bool word(char c) { return std::isalnum((unsigned char)c) || c == '_' || (unsigned char)c >= 128; }
    static std::string trimmed(const std::string& s) {
        size_t a = s.find_first_not_of(" \t\r\n"), b = s.find_last_not_of(" \t\r\n");
        return a == std::string::npos ? "" : s.substr(a, b - a + 1);
    }
    static bool name_only(const std::string& s) { return !s.empty() && std::all_of(s.begin(), s.end(), word); }
    static size_t text_end(const std::string& s, size_t i) { const char q = s[i]; for (++i; i < s.size() && s[i] != q; ++i) if (s[i] == '\\') ++i; return std::min(i + 1, s.size()); }
    static size_t behind(const std::string& s, size_t i) {  // the bracket that closes the one at i
        int d = 0;
        while (i < s.size()) {
            if (s[i] == '"' || s[i] == '\'') { i = text_end(s, i); continue; }
            d += s[i] == '(' || s[i] == '[' || s[i] == '{';
            d -= s[i] == ')' || s[i] == ']' || s[i] == '}';
            ++i;
            if (d == 0) return i;
        }
        return s.size();
    }
    static size_t assigned(const std::string& s) {  // the `=` of a statement
        int d = 0;
        for (size_t i = 0; i < s.size(); ++i) {
            if (s[i] == '"' || s[i] == '\'') { i = text_end(s, i) - 1; continue; }
            d += s[i] == '(' || s[i] == '[' || s[i] == '{';
            d -= s[i] == ')' || s[i] == ']' || s[i] == '}';
            if (d == 0 && s[i] == '=') return i > 0 && (s[i - 1] == '!' || s[i - 1] == '<' || s[i - 1] == '>') ? std::string::npos : i + 1 < s.size() && s[i + 1] == '=' ? std::string::npos : i;
        }
        return std::string::npos;
    }
    template <class F> static void each_word(const std::string& s, F f) {
        for (size_t i = 0; i < s.size();) {
            if (s[i] == '"' || s[i] == '\'') { i = text_end(s, i); continue; }
            if (!word(s[i])) { ++i; continue; }
            size_t b = i;
            while (i < s.size() && word(s[i])) ++i;
            f(b, i);
        }
    }
    std::vector<std::string> words(const std::string& s) const {  // the objects a text names
        std::vector<std::string> out;
        each_word(s, [&](size_t b, size_t e) {
            const std::string w = s.substr(b, e - b);
            if (w == "camera") out.push_back(w);
            else if ((b == 0 || s[b - 1] != '.') && known && known(w)) out.push_back(w);
        });
        return out;
    }
    // Every object the text names, with what follows it: bare (the object itself or a part of it is given, not a value read from
    // it), changes (a method that changes it is called)
    template <class F> void chains(const std::string& s, F f) const {
        each_word(s, [&](size_t b, size_t e) {
            const std::string w = s.substr(b, e - b);
            if (w == "camera" && b > 0) { if (e < s.size() && s[e] == '.') f(w, false, s.compare(e, 7, ".frame.") == 0); return; }
            if ((b > 0 && s[b - 1] == '.') || !known || !known(w)) return;
            bool bare = true, changes = false;
            for (size_t k = e; k < s.size() && (s[k] == '.' || s[k] == '[' || s[k] == '(');) {
                if (s[k] != '.') { k = behind(s, k); continue; }
                const size_t q = ++k;
                while (k < s.size() && word(s[k])) ++k;
                const std::string m = s.substr(q, k - q);
                if (k < s.size() && s[k] == '(') { if (reads(m)) { bare = false; break; } changes = true; }
                else if (value_attribute(m) || m == "animate") { bare = false; break; }
            }
            f(w, bare, changes);
        });
    }
    std::string find(const std::string& n) const { auto it = up_.find(n); return it == up_.end() || it->second == n ? n : find(it->second); }
    void join(const std::string& a, const std::string& b) { const std::string x = find(a), y = find(b); if (x != y) up_[x] = y; }
    static bool value_attribute(const std::string& m) {
        static const std::set<std::string> all{"width", "height", "depth", "radius", "font_size", "stroke_width", "length", "points"};
        return all.count(m) > 0;
    }
    static bool value_method(const std::string& m) {
        static const std::set<std::string> all{"c2p", "coords_to_point", "p2c", "point_to_coords", "n2p", "number_to_point", "p2n", "point_to_number", "i2gp", "input_to_graph_point", "i2gc",
            "input_to_graph_coords", "point_from_proportion", "proportion_from_point", "angle_of_tangent", "slope_of_tangent", "polar_to_point", "pr2pt", "point_to_polar", "pt2pr", "point_at_angle"};
        if (all.count(m)) return true;
        if (m.compare(0, 4, "get_") != 0) return false;
        for (const char* part : {"center", "start", "end", "top", "bottom", "left", "right", "corner", "critical_point", "boundary_point", "midpoint", "vertices", "anchors", "points", "coord", "width",
                 "height", "depth", "angle", "length", "vector", "value", "radius", "color", "opacity", "projection", "origin", "_x", "_y", "_z"})
            if (m.find(part) != std::string::npos && m.find("label") == std::string::npos && m.find("line") == std::string::npos && m.find("tex") == std::string::npos) return true;
        return false;
    }
    static bool reads(const std::string& m) {  // a method that leaves its object as it is
        static const std::set<std::string> all{"copy", "add_updater", "save_state", "generate_target", "set_z_index", "animate"};
        return all.count(m) || value_method(m) || m.compare(0, 4, "get_") == 0 || m.compare(0, 4, "plot") == 0;
    }
    static bool style(const std::string& m) {
        static const std::set<std::string> all{"set_color", "set_fill", "set_stroke", "set_opacity", "set_color_by_gradient", "set_sheen", "set_background_stroke"};
        return all.count(m) > 0;
    }
};

}  // namespace mc::py
