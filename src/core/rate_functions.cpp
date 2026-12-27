#include "rate_functions.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <memory>

#include "expr.h"
#include "math.h"

namespace mc {

static double sigmoid(double x) { return 1.0 / (1.0 + std::exp(-x)); }
static double clip(double t) { return std::clamp(t, 0.0, 1.0); }

double linear(double t) { return clip(t); }
double smooth(double t, double inflection) {
    t = clip(t);
    if (t >= 1) return 1;  // (exactly, as numpy's exp gives it: the last frame of an animation is its end state to the last bit)
    double err = sigmoid(-inflection / 2);
    return std::clamp((sigmoid(inflection * (t - 0.5)) - err) / (1 - 2 * err), 0.0, 1.0);
}
static double rush_into(double t, double inflection = 10) { return t > 1 ? 1 : 2 * smooth(clip(t) / 2.0, inflection); }
static double rush_from(double t, double inflection = 10) { return t < 0 ? 0 : 2 * smooth(clip(t) / 2.0 + 0.5, inflection) - 1; }
static double slow_into(double t) { t = clip(t); return std::sqrt(1 - (1 - t) * (1 - t)); }
static double double_smooth(double t) {
    t = clip(t);
    return t < 0.5 ? 0.5 * smooth(2 * t) : 0.5 * (1 + smooth(2 * t - 1));
}
static double there_and_back(double t, double inflection) {
    t = clip(t);
    return smooth(t < 0.5 ? 2 * t : 2 * (1 - t), inflection);
}
double there_and_back(double t) { return there_and_back(t, 10.0); }
static double there_and_back_with_pause(double t, double pause_ratio = 1.0 / 3) {
    t = clip(t);
    double a = 2.0 / (1.0 - pause_ratio);  // rate_functions.py:223
    if (t < 0.5 - pause_ratio / 2) return smooth(a * t);
    if (t < 0.5 + pause_ratio / 2) return 1;
    return smooth(a - a * t);
}
static double running_start(double t, double pull = -0.5) {
    // 7-point bezier [0, 0, pull, pull, 1, 1, 1]
    t = clip(t);
    double c[7] = {0, 0, pull, pull, 1, 1, 1};
    for (int n = 6; n > 0; --n)
        for (int i = 0; i < n; ++i) c[i] = c[i] * (1 - t) + c[i + 1] * t;
    return c[0];
}
static double wiggle(double t, double wiggles = 2) { t = clip(t); return there_and_back(t) * std::sin(wiggles * PI * t); }
static double lingering(double t) { t = clip(t); return t < 0.8 ? t / 0.8 : 1.0; }
static double exponential_decay(double t, double half_life = 0.1) { return t > 1 ? 1 : 1 - std::exp(-clip(t) / half_life); }
static double smoothstep(double t) { t = clip(t); return 3 * t * t - 2 * t * t * t; }
static double smootherstep(double t) { t = clip(t); return t * t * t * (10 - 15 * t + 6 * t * t); }
static double smoothererstep(double t) {
    t = clip(t);
    return 35 * std::pow(t, 4) - 84 * std::pow(t, 5) + 70 * std::pow(t, 6) - 20 * std::pow(t, 7);
}

// easings.net formulas, as used by Manim
static double ease_in_sine(double t) { return 1 - std::cos(clip(t) * PI / 2); }
static double ease_out_sine(double t) { return std::sin(clip(t) * PI / 2); }
static double ease_in_out_sine(double t) { return -(std::cos(PI * clip(t)) - 1) / 2; }
static double ease_in_quad(double t) { t = clip(t); return t * t; }
static double ease_out_quad(double t) { t = clip(t); return 1 - (1 - t) * (1 - t); }
static double ease_in_out_quad(double t) { t = clip(t); return t < 0.5 ? 2 * t * t : 1 - std::pow(-2 * t + 2, 2) / 2; }
static double ease_in_cubic(double t) { t = clip(t); return t * t * t; }
static double ease_out_cubic(double t) { t = clip(t); return 1 - std::pow(1 - t, 3); }
static double ease_in_out_cubic(double t) { t = clip(t); return t < 0.5 ? 4 * t * t * t : 1 - std::pow(-2 * t + 2, 3) / 2; }
static double ease_in_quart(double t) { return std::pow(clip(t), 4); }
static double ease_out_quart(double t) { return 1 - std::pow(1 - clip(t), 4); }
static double ease_in_out_quart(double t) { t = clip(t); return t < 0.5 ? 8 * std::pow(t, 4) : 1 - std::pow(-2 * t + 2, 4) / 2; }
static double ease_in_quint(double t) { return std::pow(clip(t), 5); }
static double ease_out_quint(double t) { return 1 - std::pow(1 - clip(t), 5); }
static double ease_in_out_quint(double t) { t = clip(t); return t < 0.5 ? 16 * std::pow(t, 5) : 1 - std::pow(-2 * t + 2, 5) / 2; }
static double ease_in_expo(double t) { t = clip(t); return t == 0 ? 0 : std::pow(2, 10 * t - 10); }
static double ease_out_expo(double t) { t = clip(t); return t == 1 ? 1 : 1 - std::pow(2, -10 * t); }
static double ease_in_out_expo(double t) {
    t = clip(t);
    if (t == 0 || t == 1) return t;
    return t < 0.5 ? std::pow(2, 20 * t - 10) / 2 : (2 - std::pow(2, -20 * t + 10)) / 2;
}
static double ease_in_circ(double t) { t = clip(t); return 1 - std::sqrt(1 - t * t); }
static double ease_out_circ(double t) { t = clip(t); return std::sqrt(1 - (t - 1) * (t - 1)); }
static double ease_in_out_circ(double t) {
    t = clip(t);
    return t < 0.5 ? (1 - std::sqrt(1 - std::pow(2 * t, 2))) / 2 : (std::sqrt(1 - std::pow(-2 * t + 2, 2)) + 1) / 2;
}
static const double c1 = 1.70158, c2 = c1 * 1.525, c3 = c1 + 1, c4 = TAU / 3, c5 = TAU / 4.5;
static double ease_in_back(double t) { t = clip(t); return c3 * t * t * t - c1 * t * t; }
static double ease_out_back(double t) { t = clip(t); return 1 + c3 * std::pow(t - 1, 3) + c1 * std::pow(t - 1, 2); }
static double ease_in_out_back(double t) {
    t = clip(t);
    return t < 0.5 ? (std::pow(2 * t, 2) * ((c2 + 1) * 2 * t - c2)) / 2
                   : (std::pow(2 * t - 2, 2) * ((c2 + 1) * (t * 2 - 2) + c2) + 2) / 2;
}
static double ease_in_elastic(double t) {
    t = clip(t);
    if (t == 0 || t == 1) return t;
    return -std::pow(2, 10 * t - 10) * std::sin((t * 10 - 10.75) * c4);
}
static double ease_out_elastic(double t) {
    t = clip(t);
    if (t == 0 || t == 1) return t;
    return std::pow(2, -10 * t) * std::sin((t * 10 - 0.75) * c4) + 1;
}
static double ease_in_out_elastic(double t) {
    t = clip(t);
    if (t == 0 || t == 1) return t;
    return t < 0.5 ? -(std::pow(2, 20 * t - 10) * std::sin((20 * t - 11.125) * c5)) / 2
                   : (std::pow(2, -20 * t + 10) * std::sin((20 * t - 11.125) * c5)) / 2 + 1;
}
static double ease_out_bounce(double t) {
    t = clip(t);
    const double n1 = 7.5625, d1 = 2.75;
    if (t < 1 / d1) return n1 * t * t;
    if (t < 2 / d1) { t -= 1.5 / d1; return n1 * t * t + 0.75; }
    if (t < 2.5 / d1) { t -= 2.25 / d1; return n1 * t * t + 0.9375; }
    t -= 2.625 / d1;
    return n1 * t * t + 0.984375;
}
static double ease_in_bounce(double t) { return 1 - ease_out_bounce(1 - clip(t)); }
static double ease_in_out_bounce(double t) {
    t = clip(t);
    return t < 0.5 ? (1 - ease_out_bounce(1 - 2 * t)) / 2 : (1 + ease_out_bounce(2 * t - 1)) / 2;
}

static const std::map<std::string, RateFunc>& table() {
    static const std::map<std::string, RateFunc> t = {
        {"linear", linear},
        {"smooth", [](double x) { return smooth(x); }},
        {"rush_into", [](double x) { return rush_into(x); }},
        {"rush_from", [](double x) { return rush_from(x); }},
        {"slow_into", slow_into},
        {"double_smooth", double_smooth},
        {"there_and_back", [](double x) { return there_and_back(x); }},
        {"there_and_back_with_pause", [](double x) { return there_and_back_with_pause(x); }},
        {"running_start", [](double x) { return running_start(x); }},
        {"wiggle", [](double x) { return wiggle(x); }},
        {"lingering", lingering},
        {"exponential_decay", [](double x) { return exponential_decay(x); }},
        {"smoothstep", smoothstep},
        {"smootherstep", smootherstep},
        {"smoothererstep", smoothererstep},
        {"ease_in_sine", ease_in_sine}, {"ease_out_sine", ease_out_sine}, {"ease_in_out_sine", ease_in_out_sine},
        {"ease_in_quad", ease_in_quad}, {"ease_out_quad", ease_out_quad}, {"ease_in_out_quad", ease_in_out_quad},
        {"ease_in_cubic", ease_in_cubic}, {"ease_out_cubic", ease_out_cubic}, {"ease_in_out_cubic", ease_in_out_cubic},
        {"ease_in_quart", ease_in_quart}, {"ease_out_quart", ease_out_quart}, {"ease_in_out_quart", ease_in_out_quart},
        {"ease_in_quint", ease_in_quint}, {"ease_out_quint", ease_out_quint}, {"ease_in_out_quint", ease_in_out_quint},
        {"ease_in_expo", ease_in_expo}, {"ease_out_expo", ease_out_expo}, {"ease_in_out_expo", ease_in_out_expo},
        {"ease_in_circ", ease_in_circ}, {"ease_out_circ", ease_out_circ}, {"ease_in_out_circ", ease_in_out_circ},
        {"ease_in_back", ease_in_back}, {"ease_out_back", ease_out_back}, {"ease_in_out_back", ease_in_out_back},
        {"ease_in_elastic", ease_in_elastic}, {"ease_out_elastic", ease_out_elastic},
        {"ease_in_out_elastic", ease_in_out_elastic},
        {"ease_in_bounce", ease_in_bounce}, {"ease_out_bounce", ease_out_bounce},
        {"ease_in_out_bounce", ease_in_out_bounce},
    };
    return t;
}

RateFunc rate_func_by_name(const std::string& n) {
    if (n.rfind("lambda", 0) == 0) {  // rate_func=lambda t: 0.5 * t: a Python lambda of the time (the rate functions of Manim work inside it)
        auto f = std::make_shared<Lambda>(n);
        return [f](double t) { return f->number(t); };
    }
    auto it = table().find(n);
    return it == table().end() ? RateFunc([](double x) { return smooth(x); }) : it->second;
}
bool has_rate_func(const std::string& n) { return table().count(n) > 0; }

// A rate function called with its time and (optionally) its own parameters inside a lambda: smooth(t, 5), there_and_back_with_pause(t, 0.5)
bool rate_function_call(std::string name, const std::vector<double>& a, double& out) {
    for (const char* prefix : {"manim.utils.rate_functions.", "utils.rate_functions.", "manim.rate_functions.", "rate_functions.", "rf."})
        if (name.rfind(prefix, 0) == 0) { name.erase(0, std::char_traits<char>::length(prefix)); break; }
    if (a.empty() || a.size() > 2) return false;
    double t = a[0];
    bool two = a.size() == 2;
    if (name == "smooth") out = smooth(t, two ? a[1] : 10.0);
    else if (two && name == "rush_into") out = rush_into(t, a[1]);
    else if (two && name == "rush_from") out = rush_from(t, a[1]);
    else if (two && name == "there_and_back") out = there_and_back(t, a[1]);
    else if (name == "there_and_back_with_pause") out = there_and_back_with_pause(t, two ? a[1] : 1.0 / 3);
    else if (two && name == "there_and_back") out = t < 0 || t > 1 ? 0 : smooth(t < 0.5 ? 2 * t : 2 * (1 - t), a[1]);
    else if (two && name == "rush_into") out = t < 0 ? 0 : t > 1 ? 1 : 2 * smooth(t / 2.0, a[1]);
    else if (two && name == "rush_from") out = t < 0 ? 0 : t > 1 ? 1 : 2 * smooth(t / 2.0 + 0.5, a[1]) - 1;
    else if (name == "running_start") out = running_start(t, two ? a[1] : -0.5);
    else if (name == "wiggle") out = wiggle(t, two ? a[1] : 2.0);
    else if (name == "exponential_decay") out = exponential_decay(t, two ? a[1] : 0.1);
    else if (!two && name == "sigmoid") out = sigmoid(t);
    else if (!two && table().count(name)) out = table().at(name)(t);
    else return false;
    return true;
}
const std::vector<std::string>& rate_func_names() {
    static std::vector<std::string> names = [] {
        std::vector<std::string> v;
        for (auto& [k, _] : table()) v.push_back(k);
        return v;
    }();
    return names;
}

}  // namespace mc
