#include "graphing.h"
#include "np_exact.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <random>
#include <set>
#include <stdexcept>

#include "expr.h"
#include "geometry.h"
#include "rate_functions.h"
#include "svg.h"
#include "tex.h"

namespace mc {

#define FRAME_X_RADIUS (frame_x_radius())
#define FRAME_Y_RADIUS (frame_y_radius())

std::vector<Color> color_gradient(const std::vector<Color>& ref, size_t n) {
    std::vector<Color> out;
    if (n == 0 || ref.empty()) return out;
    if (ref.size() == 1) return std::vector<Color>(n, ref[0]);
    size_t nc = ref.size();
    for (size_t i = 0; i < n; ++i) {
        double alpha = n == 1 ? 0 : (double)i * (nc - 1) / (n - 1);  // np.linspace(0, nc - 1, n)
        size_t floor_i = (size_t)alpha;
        double frac = alpha - std::floor(alpha);
        if (i + 1 == n) { floor_i = nc - 2; frac = 1; }
        floor_i = std::min(floor_i, nc - 2);
        out.push_back(Color::interp(ref[floor_i], ref[floor_i + 1], frac));
    }
    return out;
}

// Built mobjects that are expensive and depend only on their parameters: kept by key, handed out as copies.
template <class F>
static MobPtr cached(const std::string& key, F build) {
    static std::mutex mu;
    static std::map<std::string, MobPtr> cache;
    MobPtr proto;
    {
        std::lock_guard<std::mutex> lock(mu);
        auto it = cache.find(key);
        if (it != cache.end()) proto = it->second;
    }
    if (!proto) {
        proto = build();
        std::lock_guard<std::mutex> lock(mu);
        if (cache.size() >= 64) cache.clear();
        cache[key] = proto;
    }
    return proto->copy();
}
static std::string key_of(const std::vector<double>& v) {
    std::string s;
    char buf[40];
    for (double x : v) { std::snprintf(buf, sizeof buf, "%.17g,", x); s += buf; }
    return s + ";";
}
static std::string key_of_colors(const std::vector<Color>& v) {
    std::string s;
    for (auto& c : v) s += c.to_hex();
    return s + ";";
}

// ------------------------------------------------------------------ PolarPlane
static const char* const POLAR = "polar_";

PolarConfig::PolarConfig() {
    radius.include_ticks = false; radius.include_tip = false; radius.stroke_width = 2; radius.line_to_number_buff = 0.1;
    radius.label_direction = DL; radius.font_size = 24; radius.numbers_to_exclude = {0}; radius.exclude_origin_tick = true;
    background = PlaneLineStyle{C("BLUE_D"), 2, 1};
    faded = PlaneLineStyle{C("BLUE_D"), 1, 0.5};
}

MobPtr PolarPlane(const PolarConfig& c) {
    const std::string& units = c.azimuth_units;
    if (units != "PI radians" && units != "TAU radians" && units != "degrees" && units != "gradians" && !units.empty())
        throw std::runtime_error("PolarPlane: azimuth_units must be PI radians, TAU radians, degrees, gradians or None");
    if (c.azimuth_direction != "CW" && c.azimuth_direction != "CCW") throw std::runtime_error("PolarPlane: azimuth_direction must be CW or CCW");
    if (c.radius_step <= 0 || c.radius_max <= 0) throw std::runtime_error("PolarPlane: radius_max and radius_step must be positive");
    double azimuth_step = c.azimuth_step > 0 ? c.azimuth_step : units == "degrees" ? 36 : units == "gradians" ? 40 : units.empty() ? 1 : 20;
    double R = c.radius_max, unit = c.size > 0 ? c.size / (2 * R) : 1;
    NumberLineOptions xo = c.radius, yo = c.radius;  // Axes(x_range=y_range=(-R, R, step), x_length=y_length=size, axis_config=radius_config)
    for (auto* o : {&xo, &yo}) { o->x_min = -R; o->x_max = R; o->x_step = c.radius_step; o->length = c.size > 0 ? c.size : -1; }
    yo.rotation = PI / 2; yo.label_direction = LEFT;  // y_axis_config
    if (xo.num_decimal_places < 0) {  // _decimal_places_from_step
        // of str(step), and the step is an item of np.array((-radius_max, radius_max, radius_step)): "1.0" unless both are ints
        int places = c.int_range ? 0 : 1;
        double st = c.radius_step * (c.int_range ? 1 : 10);
        while (places < 8 && std::abs(st - std::nearbyint(st)) > 1e-9) { st *= 10; ++places; }
        xo.num_decimal_places = yo.num_decimal_places = places;
    }
    if (c.configure) { c.configure(xo, 0); c.configure(yo, 1); }  // x_axis_config / y_axis_config (**kwargs of Axes)
    for (auto* o : {&xo, &yo}) o->exclude_origin_tick = o->scale_base <= 0;  // Axes sets it after the configs
    auto x = NumberLine(xo), y = NumberLine(yo);

    int ratio = std::max(1, c.faded_line_ratio);
    double rstep = c.radius_step / ratio, astep = TAU / azimuth_step / ratio;
    auto lines = VGroup(), faded = VGroup(), circles = VGroup(), faded_circles = VGroup();
    long nr = (long)std::ceil((R + rstep) / rstep - 1e-9), na = (long)std::ceil(TAU / astep - 1e-9);
    for (long k = 0; k < nr; ++k) (k % ratio == 0 ? circles : faded_circles)->add(Circle(k * rstep * unit));
    for (long k = 0; k < na; ++k) {
        auto l = Line(ORIGIN, RIGHT * (R * unit));
        l->rotate(k * astep + c.azimuth_offset, OUT, ORIGIN);
        // VMobject.rotate turns the sheen direction with the line: a colour list in a line style runs along each ray
        l->sheen_direction = rotate_vec(UL, k * astep + c.azimuth_offset, OUT);
        (k % ratio == 0 ? lines : faded)->add(l);
    }
    for (auto& m : circles->submobjects) lines->add(m);
    for (auto& m : faded_circles->submobjects) faded->add(m);
    c.background.apply(*lines);
    (c.has_faded ? c.faded : c.background.halved()).apply(*faded);  // (a given faded_line_style sets its keys only: Line, Circle keep the rest)

    auto g = VGroup({faded, lines, x, y});
    g->type_name = "PolarPlane";
    g->attrs[std::string(POLAR) + "radius_max"] = R;
    g->attrs[std::string(POLAR) + "radius_step"] = c.radius_step;
    g->attrs[std::string(POLAR) + "azimuth_step"] = azimuth_step;
    g->attrs[std::string(POLAR) + "compact"] = c.azimuth_compact_fraction;
    g->attrs[std::string(POLAR) + "offset"] = c.azimuth_offset;
    g->attrs[std::string(POLAR) + "direction"] = c.azimuth_direction == "CCW" ? 1 : -1;
    g->attrs[std::string(POLAR) + "buff"] = c.azimuth_label_buff;
    g->attrs[std::string(POLAR) + "font_size"] = c.azimuth_label_font_size;
    g->attr_text = units;
    return g;
}

// Python's "%g"
static std::string format_g(double v) {
    char buf[40];
    std::snprintf(buf, sizeof buf, "%g", v);
    return buf;
}

// PolarPlane.get_radian_label
static std::string radian_label(double number, const std::string& units, bool compact) {
    std::string constant = units == "PI radians" ? "\\pi" : "\\tau";
    double division = number * (units == "PI radians" ? 2 : 1);
    long num = 0, den = 1;  // Fraction(division).limit_denominator(100)
    double best = 1e18;
    for (long d = 1; d <= 100; ++d) {
        long n = std::lround(division * d);
        double err = std::abs(division - (double)n / d);
        if (err < best - 1e-12) { best = err; num = n; den = d; }
    }
    if (num == 0) return "0";
    if (num == 1 && den == 1) return constant;
    if (num == 1) return compact ? "\\tfrac{" + constant + "}{" + std::to_string(den) + "}" : "\\tfrac{1}{" + std::to_string(den) + "}" + constant;
    if (den == 1) return std::to_string(num) + constant;
    return compact ? "\\tfrac{" + std::to_string(num) + constant + "}{" + std::to_string(den) + "}"
                   : "\\tfrac{" + std::to_string(num) + "}{" + std::to_string(den) + "}" + constant;
}

MobPtr polar_get_radian_label(const VMobject& plane, double number, double font_size) {
    auto it = plane.attrs.find(std::string(POLAR) + "compact");
    const std::string& units = plane.attr_text;
    if (plane.type_name != "PolarPlane" || (units != "PI radians" && units != "TAU radians"))
        throw std::runtime_error("get_radian_label needs a PolarPlane with azimuth_units 'PI radians' or 'TAU radians'");  // Manim: KeyError
    return MathTex({radian_label(number, units, it != plane.attrs.end() && it->second != 0)}, font_size);
}

bool polar_add_coordinates(VMobject& plane, const std::vector<double>* r_values, const std::vector<double>* a_values) {
    auto attr = [&](const char* n) { auto it = plane.attrs.find(std::string(POLAR) + n); return it == plane.attrs.end() ? 0.0 : it->second; };
    if (plane.type_name != "PolarPlane" || plane.submobjects.size() < 4 || attr("radius_max") <= 0) return false;
    auto& x_axis = plane.submobjects[2];
    std::vector<double> radii;
    if (r_values) radii = *r_values;
    else {  // [r for r in x_axis.get_tick_range() if r >= 0]
        AxisNumbers a;
        a.x_min = -attr("radius_max"); a.x_max = attr("radius_max"); a.step = attr("radius_step");
        a.exclude_origin_tick = true;
        for (double r : tick_range(a)) if (r >= 0) radii.push_back(r);
    }
    if (!radii.empty() || r_values) number_line_add_numbers(*x_axis, &radii);  // x_axis.add_numbers(r_values): the axis' font size, buff, direction

    const std::string units = plane.attr_text;
    double step = attr("azimuth_step"), d = attr("direction"), offset = attr("offset"), font = attr("font_size"), buff = attr("buff");
    double right = plane.get_critical_point(RIGHT).x;
    auto labels = VGroup();
    std::vector<double> angles;
    if (a_values) angles = *a_values;
    else for (long k = 0; k < (long)std::ceil(step - 1e-9); ++k) angles.push_back(k / step);  // np.arange(0, 1, 1 / azimuth_step)
    for (double i : angles) {
        Vec3 point{right * std::cos(d * i * TAU + offset), right * std::sin(d * i * TAU + offset), 0};
        std::string tex = units == "degrees" ? format_g(360 * i) + "^{\\circ}" : units == "gradians" ? format_g(400 * i) + "^{g}"
                        : units.empty() ? format_g(i) : radian_label(i, units, attr("compact") != 0);
        auto label = MathTex({tex}, font);
        // next_to(point, direction=point, aligned_edge=point): the centre goes to point + buff * point
        label->move_to(point + point * buff);
        labels->add(label);
    }
    // self.coordinate_labels = VGroup(r_mobs, a_mobs), and r_mobs is what x_axis.add_numbers returns: the axis itself. The
    // plane holds its x axis twice then (VMobject::copy keeps that for a mobject marked "shared_parts").
    auto both = VGroup({x_axis, labels});
    both->attrs["part_coordinate_labels"] = 1;
    plane.attrs["shared_parts"] = 1;
    plane.add(both);
    return true;
}

// ------------------------------------------------------------------ BarChart, SampleSpace
// Python's str() of a number: "3" for an int, the shortest text that reads back as the same float otherwise ("3.0", "0.17", "1e-05")
static std::string python_number_str(double v, bool is_float) {
    char buf[64];
    if (!is_float || !std::isfinite(v)) { std::snprintf(buf, sizeof buf, "%.0f", v); return buf; }
    int digits = 1;
    for (; digits < 17; ++digits) { std::snprintf(buf, sizeof buf, "%.*e", digits - 1, v); if (std::strtod(buf, nullptr) == v) break; }
    std::snprintf(buf, sizeof buf, "%.*e", digits - 1, v);
    std::string t(buf), d, sign = v < 0 || (v == 0 && std::signbit(v)) ? "-" : "";
    size_t e = t.find('e');
    int exp10 = std::atoi(t.c_str() + e + 1);
    for (size_t k = 0; k < e; ++k) if (t[k] >= '0' && t[k] <= '9') d += t[k];
    while (d.size() > 1 && d.back() == '0') d.pop_back();
    if (exp10 < -4 || exp10 >= 16) {
        std::snprintf(buf, sizeof buf, "e%c%02d", exp10 < 0 ? '-' : '+', std::abs(exp10));
        return sign + d.substr(0, 1) + (d.size() > 1 ? "." + d.substr(1) : "") + buf;
    }
    if (exp10 < 0) return sign + "0." + std::string((size_t)(-exp10 - 1), '0') + d;
    if ((int)d.size() <= exp10 + 1) return sign + d + std::string((size_t)(exp10 + 1) - d.size(), '0') + ".0";
    return sign + d.substr(0, (size_t)exp10 + 1) + "." + d.substr((size_t)exp10 + 1);
}

namespace { std::string python_number_text(double v, bool is_float) { return python_number_str(v, is_float); } }

MobPtr BarChart(const std::vector<double>& values, const std::vector<std::string>& bar_names, std::vector<double> y_range,
                double x_length, double y_length, const std::vector<Color>& bar_colors, double bar_width, double bar_fill_opacity,
                double bar_stroke_width, const std::function<void(NumberLineOptions&, int)>& configure,
                const std::vector<bool>& float_values, bool float_step) {
    if (values.empty()) throw std::runtime_error("BarChart: values is empty");
    if (bar_names.size() > values.size()) throw std::runtime_error("BarChart: bar_names has more names than there are values");
    double n = (double)values.size();
    double vmax = *std::max_element(values.begin(), values.end()), vmin = *std::min_element(values.begin(), values.end());
    if (y_length <= 0) y_length = 2 * FRAME_Y_RADIUS - 4;
    double step;  // round(max(values) / y_length, 2): Python rounds the exact decimal value of the float (0.175 is 0.17499..., so 0.17)
    { char buf[400]; std::snprintf(buf, sizeof buf, "%.2f", vmax / y_length); step = std::strtod(buf, nullptr); }
    if (y_range.size() < 3) float_step = true;  // round(max(values) / y_length, 2) is a float: "1.0" has one decimal place
    if (y_range.size() < 2) y_range = {std::min(0.0, vmin), std::max(0.0, vmax), step};
    else if (y_range.size() == 2) y_range.push_back(step);
    if (y_range[2] == 0 || y_range[1] <= y_range[0]) throw std::runtime_error("BarChart: y_range is empty (are all values 0?)");
    if (x_length <= 0) x_length = std::min(n, 2 * FRAME_X_RADIUS - 2);

    // x_axis_config = {"font_size": 24, "label_constructor": Tex}, y_axis_config = {"include_numbers": True}, tips=False,
    // then the caller's x_axis_config / y_axis_config / axis_config (Axes._update_default_configs)
    NumberLineOptions xo, yo;
    xo.x_min = 0; xo.x_max = n; xo.x_step = 1; xo.length = x_length; xo.include_tip = false; xo.exclude_origin_tick = true;
    xo.numbers_to_exclude = {0}; xo.num_decimal_places = 0; xo.font_size = 24;
    yo = xo;
    yo.x_min = y_range[0]; yo.x_max = y_range[1]; yo.x_step = y_range[2]; yo.length = y_length; yo.font_size = 36;
    yo.rotation = PI / 2; yo.label_direction = LEFT; yo.include_numbers = true;
    yo.num_decimal_places = 0;  // _decimal_places_from_step: what str(step) has after the point
    {
        std::string st = python_number_str(y_range[2], float_step || y_range[2] != std::floor(y_range[2]));
        size_t dot = st.find('.');
        if (dot != std::string::npos) yo.num_decimal_places = (int)(st.size() - dot - 1);
    }
    if (configure) { configure(xo, 0); configure(yo, 1); }
    auto g = Axes(xo, yo);
    g->type_name = "BarChart";
    double ux = x_length / n, uy = y_length / (y_range[1] - y_range[0]);
    Vec3 origin = Vec3{-n * ux / 2, -(y_range[0] + y_range[1]) * uy / 2, 0};  // c2p(0, 0)
    auto c2p = [&](double x, double y) { return origin + Vec3{x * ux, y * uy, 0}; };
    auto x_axis = g->submobjects[0], y_axis = g->submobjects[1];

    auto bars = VGroup();
    std::vector<Color> refs = bar_colors;
    if (refs.empty()) for (const char* hex : {"#003f5c", "#58508d", "#bc5090", "#ff6361", "#ffa600"}) refs.push_back(Color::from_hex(hex));
    auto colors = color_gradient(refs, values.size());
    g->attrs["bar_colors"] = (double)refs.size();  // self.bar_colors: change_bar_values(update_colors=True) colours the bars again
    for (size_t k = 0; k < refs.size(); ++k)
        for (int ch = 0; ch < 3; ++ch) g->attrs["bar_color_" + std::to_string(k) + "_" + std::to_string(ch)] = ch == 0 ? refs[k].r : ch == 1 ? refs[k].g : refs[k].b;
    for (size_t i = 0; i < values.size(); ++i) {
        auto bar = Rectangle(bar_width * ux, std::abs(values[i]) * uy);
        bar->stroke_width = bar_stroke_width;
        bar->fill_opacity = bar_fill_opacity;
        bar->fill_color = bar->stroke_color = colors[i];
        Vec3 dir = values[i] >= 0 ? UP : DOWN;
        bar->shift(c2p(i + 0.5, 0) - bar->get_critical_point(-dir));
        bars->add(bar);
    }
    g->submobjects.insert(g->submobjects.begin(), bars);
    bars->attrs["is_bars"] = 1;
    // what change_bar_values / get_bar_labels need later (Manim keeps self.values and bar_width... on the chart)
    g->attrs["chart_ux"] = ux; g->attrs["chart_uy"] = uy;
    g->attrs["chart_ox"] = origin.x; g->attrs["chart_oy"] = origin.y;
    g->attrs["bar_width"] = bar_width; g->attrs["bar_fill_opacity"] = bar_fill_opacity; g->attrs["bar_stroke_width"] = bar_stroke_width;
    g->attrs["chart_n"] = n; g->attrs["chart_values"] = (double)values.size();
    for (size_t i = 0; i < values.size(); ++i) g->attrs["value_" + std::to_string(i)] = values[i];
    for (size_t i = 0; i < values.size() && i < float_values.size(); ++i) if (float_values[i]) g->attrs["value_float_" + std::to_string(i)] = 1;

    if (!bar_names.empty()) {
        auto labels = VGroup();
        for (size_t i = 0; i < bar_names.size(); ++i) {
            Vec3 dir = values[i] < 0 ? UP : DOWN;
            auto label = Tex({bar_names[i]});
            label->scale(xo.font_size / 48.0);  // label.font_size = x_axis.font_size
            label->shift(c2p(i + 0.5, 0) - label->get_critical_point(-dir) + dir * xo.line_to_number_buff);
            labels->add(label);
        }
        x_axis->add(labels);
    }
    return g;
}

// BarChart.change_bar_values: every bar is stretched from its base (flipped when the sign changes); a bar of height 0 is made again.
void bar_chart_change_values(VMobject& chart, const std::vector<double>& values, bool update_colors, const std::vector<bool>& float_values) {
    if (chart.type_name != "BarChart" || chart.submobjects.empty() || !chart.attrs.count("chart_ux"))
        throw std::runtime_error("change_bar_values() needs a BarChart");
    auto& a = chart.attrs;
    auto& bars = chart.submobjects[0]->submobjects;
    auto c2p = [&](double x, double y) { return Vec3{a["chart_ox"] + x * a["chart_ux"], a["chart_oy"] + y * a["chart_uy"], 0}; };
    size_t count = (size_t)a["chart_values"];
    for (size_t i = 0; i < bars.size() && i < values.size(); ++i) {
        auto& bar = bars[i];
        double chart_val = i < count ? a["value_" + std::to_string(i)] : 0, value = values[i];
        Vec3 bar_lim;
        Vec3 aligned_edge;
        if (chart_val > 0) { bar_lim = bar->get_critical_point(DOWN); aligned_edge = DOWN; }
        else { bar_lim = bar->get_critical_point(UP); aligned_edge = UP; }
        if (chart_val != 0) {
            double quotient = value / chart_val;
            if (quotient < 0) aligned_edge = chart_val > 0 ? UP : DOWN;
            bar->stretch_to_fit(std::abs(quotient) * bar->height(), 1);
            bar->shift(bar_lim - bar->get_critical_point(aligned_edge));  // move_to(bar_lim, aligned_edge)
        } else {  // _create_bar: the old bar has no height; Manim moves the removed one, the new one stays where it was made
            auto made = Rectangle(a["bar_width"] * a["chart_ux"], std::abs(value) * a["chart_uy"]);
            made->stroke_width = a["bar_stroke_width"];
            made->fill_opacity = a["bar_fill_opacity"];
            made->shift(c2p((double)i + 0.5, 0) - made->get_critical_point(value >= 0 ? DOWN : UP));
            bar = made;
        }
    }
    if (update_colors && a.count("bar_colors")) {  // _update_colors: self.bars.set_color_by_gradient(*self.bar_colors); a made-again bar is white without it
        std::vector<Color> refs((size_t)a["bar_colors"]);
        for (size_t k = 0; k < refs.size(); ++k) {
            std::string key = "bar_color_" + std::to_string(k) + "_";
            refs[k] = Color{a[key + "0"], a[key + "1"], a[key + "2"], 1};
        }
        if (refs.size() == 1) chart.submobjects[0]->set_color(refs[0]);
        else if (!refs.empty()) {
            std::vector<VMobject*> mobs;
            for (auto* m : chart.submobjects[0]->family()) if (!m->points.empty()) mobs.push_back(m);
            auto colors = color_gradient(refs, mobs.size());
            for (size_t k = 0; k < mobs.size(); ++k) { mobs[k]->fill_color = mobs[k]->stroke_color = colors[k]; }
        }
    }
    for (size_t i = 0; i < values.size(); ++i) {  // self.values[:len(values)] = values
        a["value_" + std::to_string(i)] = values[i];
        a.erase("value_float_" + std::to_string(i));
        if (i < float_values.size() && float_values[i]) a["value_float_" + std::to_string(i)] = 1;
    }
    a["chart_values"] = std::max<double>((double)count, (double)values.size());
}

// BarChart.get_bar_labels: the value of every bar, above it (below for a negative one)
MobPtr bar_chart_labels(const VMobject& chart, const Color* color, double font_size, double buff, const std::string& constructor, const std::function<MobPtr(const std::string&)>& make) {
    if (chart.type_name != "BarChart" || chart.submobjects.empty() || !chart.attrs.count("chart_ux"))
        throw std::runtime_error("get_bar_labels() needs a BarChart");
    auto labels = VGroup();
    auto& bars = chart.submobjects[0]->submobjects;
    size_t count = (size_t)chart.attrs.at("chart_values");
    for (size_t i = 0; i < bars.size() && i < count; ++i) {
        double value = chart.attrs.at("value_" + std::to_string(i));
        std::string buf = python_number_str(value, value != std::floor(value) || chart.attrs.count("value_float_" + std::to_string(i)));  // str(value)
        auto label = make ? make(buf) : constructor == "MathTex" ? MathTex({buf}) : constructor == "Text" ? Text(buf) : constructor == "MarkupText" ? MarkupText(buf) : Tex({buf});
        label->set_color(color ? *color : bars[i]->fill_color);
        label->scale(font_size / 48.0);
        label->next_to(*bars[i], value >= 0 ? UP : DOWN, buff);
        labels->add(label);
    }
    return labels;
}

MobPtr SampleSpace(double height, double width) {
    auto m = Rectangle(width, height);
    m->type_name = "SampleSpace";
    m->fill_color = C("GRAY_D"); m->fill_opacity = 1;
    m->stroke_color = C("GRAY_B"); m->stroke_width = 0.5;
    return m;
}

void sample_space_divide(VMobject& space, std::vector<double> p_list, int dim, const std::vector<Color>& colors, const Vec3& vect) {
    double sum = 0;
    for (double p : p_list) sum += p;
    if (std::abs(1.0 - sum) > 1e-4) p_list.push_back(1.0 - sum);  // EPSILON = 0.0001
    auto cols = color_gradient(colors, p_list.size());
    double w = space.width(), h = space.height();
    Vec3 center = space.get_center(), last = space.get_critical_point(-vect);
    auto parts = VGroup();
    for (size_t i = 0; i < p_list.size(); ++i) {
        auto part = SampleSpace(h, w);
        part->fill_color = cols[i];
        part->move_to(center);
        part->stretch(p_list[i], dim);
        part->shift(last - part->get_critical_point(-vect));
        last = part->get_critical_point(vect);
        parts->add(part);
    }
    parts->attrs[dim == 1 ? "horizontal_parts" : "vertical_parts"] = 1;  // SampleSpace.horizontal_parts / vertical_parts
    space.add(parts);
}

// ------------------------------------------------------------------ vector fields
namespace {
struct Field {
    Lambda func;
    std::shared_ptr<Lambda> scheme;
    double lo, hi;
    std::vector<Color> colors;
    Field(const FieldConfig& c) : func(c.func), lo(c.min_color_scheme_value), hi(c.max_color_scheme_value), colors(c.colors) {
        if (!c.color_scheme.empty()) scheme = std::make_shared<Lambda>(c.color_scheme);
        if (colors.empty()) colors = {C("BLUE_E"), C("GREEN"), C("YELLOW"), C("RED")};
    }
    Color color_at(const Vec3& pos) const {  // VectorField.pos_to_rgb
        Vec3 vec = func.map(pos);
        double value = vec.norm();
        if (scheme) { ExprValue arg; arg.v = vec; arg.is_vec = true; value = scheme->call({arg}).num(); }
        value = std::clamp(value, lo, hi);
        double alpha = (hi > lo ? (value - lo) / (hi - lo) : 0) * (colors.size() - 1);
        size_t i = std::min((size_t)alpha, colors.size() - 1), j = std::min((size_t)(alpha + 1), colors.size() - 1);
        return Color::interp(colors[i], colors[j], alpha - std::floor(alpha));
    }
};

// [min, max] or [min, max, step] -> the values of np.arange(min, max + step, step) (the list [min, max, step] after Manim has added step to max)
struct FieldRange {
    std::vector<double> values;
    double lo = 0, stop = 0, step = 0.5;
};
FieldRange field_range(std::vector<double> r, double lo, double hi) {
    if (r.size() < 2) r = {std::floor(lo), std::ceil(hi)};
    if (r.size() == 2) r.push_back(0.5);
    if (r[2] <= 0) throw std::runtime_error("vector field: the step of a range must be positive");
    FieldRange out;
    out.lo = r[0]; out.step = r[2]; out.stop = r[1] + r[2];
    long n = (long)std::ceil((out.stop - r[0]) / r[2]);  // numpy's length of arange, in double arithmetic
    for (long k = 0; k < n; ++k) out.values.push_back(r[0] + k * r[2]);
    return out;
}
// the z range: [0, 0] (one layer) unless z_range or three_dimensions is set (then z_range, or a copy of the y range)
FieldRange field_z_range(const FieldConfig& c) {
    if (!c.three_dimensions && c.z_range.empty()) return field_range({0, 0}, 0, 0);
    return field_range(c.z_range.empty() ? c.y_range : c.z_range, -FRAME_Y_RADIUS, FRAME_Y_RADIUS);
}
std::vector<double> field_values(std::vector<double> r, double lo, double hi) { return field_range(std::move(r), lo, hi).values; }
std::string field_key(const FieldConfig& c) {
    return c.func + "\n" + c.color_scheme + "\n" + c.length_func + "\n" + (c.single_color ? c.color.to_hex() : "-") + key_of_colors(c.colors) +
           key_of(c.x_range) + key_of(c.y_range) + key_of(c.z_range) + (c.three_dimensions ? "3d" : "2d") + c.vector_config +
           key_of({c.min_color_scheme_value, c.max_color_scheme_value, c.opacity, c.noise_factor, c.dt, c.virtual_time, c.padding,
                   c.stroke_width, (double)c.n_repeats, (double)c.max_anchors_per_line});
}
}  // namespace

// ArrowVectorField.get_vector(point): the arrow of the field at a point (not dimmed by `opacity`, which the constructor sets afterwards)
static MobPtr field_vector(const FieldConfig& c, const Vec3& point) {
    Field field(c);
    Lambda length(c.length_func.empty() ? "lambda norm: 0.45 * sigmoid(norm)" : c.length_func);
    Vec3 output = field.func.map(point);
    double norm = output.norm();
    if (norm != 0) output *= length.number(norm) / norm;
    auto vect = c.make_vector ? c.make_vector(output) : Vector(output);
    vect->shift(point);
    vect->set_color(c.single_color ? c.color : field.color_at(point));
    return vect;
}
MobPtr field_get_vector(const VMobject& field, const Vec3& point) {
    auto it = field.hidden_parts.find("get_vector");
    if (it == field.hidden_parts.end() || it->second->updaters.empty()) throw std::runtime_error("get_vector() needs an ArrowVectorField");
    VMobject out;
    out.points = {point};
    (*it->second->updaters[0])(out, 0);
    return std::make_shared<VMobject>(out);
}

MobPtr ArrowVectorField(const FieldConfig& c) {
    return cached("ArrowVectorField\n" + field_key(c), [&] {
        Field field(c);
        Lambda length(c.length_func.empty() ? "lambda norm: 0.45 * sigmoid(norm)" : c.length_func);
        auto g = VMobject::make("ArrowVectorField");
        g->tex_string = c.func;  // what nudge() needs
        auto zs = field_z_range(c).values;
        for (double x : field_values(c.x_range, -FRAME_X_RADIUS, FRAME_X_RADIUS))
            for (double y : field_values(c.y_range, -FRAME_Y_RADIUS, FRAME_Y_RADIUS))
                for (double z : zs) {
                    Vec3 point{x, y, z}, output = field.func.map(point);
                    double norm = output.norm();
                    if (norm != 0) output *= length.number(norm) / norm;
                    auto vect = c.make_vector ? c.make_vector(output) : Vector(output);  // Vector(output, **vector_config)
                    vect->shift(point);
                    vect->set_color(c.single_color ? c.color : field.color_at(point));
                    g->add(vect);
                }
        g->set_opacity(c.opacity);
        // what get_vector() needs later: the configuration, kept as a function on a hidden part (it turns a mobject that holds
        // the point into the vector there)
        auto maker = VMobject::make("VMobject");
        FieldConfig cfg = c;
        maker->updaters.push_back(std::make_shared<const std::function<void(VMobject&, double)>>(
            [cfg](VMobject& out, double) { out = *field_vector(cfg, out.points.empty() ? Vec3() : out.points[0]); }));
        g->hidden_parts["get_vector"] = maker;
        return g;
    });
}

// numpy's default_rng(seed): SeedSequence + PCG64, as far as random() needs it
namespace {
struct Pcg64 {
    uint64_t state_hi = 0, state_lo = 0, inc_hi = 0, inc_lo = 0;
    static void mul128(uint64_t ah, uint64_t al, uint64_t bh, uint64_t bl, uint64_t& rh, uint64_t& rl) {
        uint64_t a0 = al & 0xffffffffu, a1 = al >> 32, b0 = bl & 0xffffffffu, b1 = bl >> 32;
        uint64_t p00 = a0 * b0, p01 = a0 * b1, p10 = a1 * b0, p11 = a1 * b1;
        uint64_t mid = (p00 >> 32) + (p01 & 0xffffffffu) + (p10 & 0xffffffffu);
        rl = (p00 & 0xffffffffu) | (mid << 32);
        rh = p11 + (p01 >> 32) + (p10 >> 32) + (mid >> 32) + ah * bl + al * bh;
    }
    void step() {
        uint64_t h, l;
        mul128(state_hi, state_lo, 0x2360ED051FC65DA4ull, 0x4385DF649FCCF645ull, h, l);
        uint64_t nl = l + inc_lo;
        state_hi = h + inc_hi + (nl < l ? 1 : 0);
        state_lo = nl;
    }
    explicit Pcg64(uint32_t seed) {
        // SeedSequence(seed).generate_state(4, uint64)
        uint32_t pool[4], hash_const = 0x43b0d7e5u;
        auto hashmix = [&](uint32_t value) {
            value ^= hash_const;
            hash_const *= 0x931e8875u;
            value *= hash_const;
            value ^= value >> 16;
            return value;
        };
        auto mix = [](uint32_t x, uint32_t y) {
            uint32_t r = 0xca01f9ddu * x - 0x4973f715u * y;
            return r ^ (r >> 16);
        };
        for (int i = 0; i < 4; ++i) pool[i] = hashmix(i == 0 ? seed : 0);
        for (int src = 0; src < 4; ++src)
            for (int dst = 0; dst < 4; ++dst)
                if (src != dst) pool[dst] = mix(pool[dst], hashmix(pool[src]));
        uint32_t words[8], hc = 0x8b51f9ddu;
        for (int i = 0; i < 8; ++i) {
            uint32_t v = pool[i % 4];
            v ^= hc;
            hc *= 0x58f38dedu;
            v *= hc;
            v ^= v >> 16;
            words[i] = v;
        }
        uint64_t s[4];
        for (int i = 0; i < 4; ++i) s[i] = (uint64_t)words[2 * i] | ((uint64_t)words[2 * i + 1] << 32);
        // pcg64_set_seed: state = s[0]:s[1], increment = s[2]:s[3]
        inc_hi = (s[2] << 1) | (s[3] >> 63);
        inc_lo = (s[3] << 1) | 1;
        step();
        uint64_t nl = state_lo + s[1];
        state_hi += s[0] + (nl < state_lo ? 1 : 0);
        state_lo = nl;
        step();
    }
    uint64_t next() {
        step();
        uint64_t x = state_hi ^ state_lo;
        unsigned rot = (unsigned)(state_hi >> 58);
        return (x >> rot) | (x << ((64 - rot) & 63));
    }
    double random() { return (double)(next() >> 11) * (1.0 / 9007199254740992.0); }
};
}  // namespace
std::function<uint64_t()> numpy_pcg64(uint32_t seed) { auto g = std::make_shared<Pcg64>(seed); return [g] { return g->next(); }; }

MobPtr StreamLines(const FieldConfig& c) {
    return cached("StreamLines\n" + field_key(c), [&] {
        auto field = std::make_shared<Field>(c);
        FieldRange rx = field_range(c.x_range, -FRAME_X_RADIUS, FRAME_X_RADIUS), ry = field_range(c.y_range, -FRAME_Y_RADIUS, FRAME_Y_RADIUS), rz = field_z_range(c);
        auto &xs = rx.values, &ys = ry.values, &zs = rz.values;
        double x_step = rx.step, y_step = ry.step;
        double x_lo = rx.lo, x_hi = rx.stop, y_lo = ry.lo, y_hi = ry.stop;
        double noise = c.noise_factor >= 0 ? c.noise_factor : y_step / 2, half = noise / 2, pad = c.padding;
        if (c.dt <= 0) throw std::runtime_error("StreamLines: dt must be positive");
        long max_steps = (long)std::ceil(c.virtual_time / c.dt) + 1;
        auto outside = [&](const Vec3& p) {
            return p.x < x_lo - pad || p.x > x_hi + pad - x_step || p.y < y_lo - pad || p.y > y_hi + pad - y_step ||
                   p.z < rz.lo - pad || p.z > rz.stop + pad - rz.step;
        };
        std::shared_ptr<const std::function<Color(const Vec3&)>> color_field;
        if (!c.single_color)
            color_field = std::make_shared<const std::function<Color(const Vec3&)>>([field](const Vec3& p) { return field->color_at(p); });
        Pcg64 rng(0);
        auto g = VMobject::make("StreamLines");
        g->tex_string = c.func;
        g->attrs["virtual_time"] = c.virtual_time;  // stream_lines.virtual_time (start_animation / end_animation / create read it)
        for (int rep = 0; rep < std::max(1, c.n_repeats); ++rep)
            for (double x : xs)
                for (double y : ys)
                  for (double z : zs) {
                    double r0 = rng.random(), r1 = rng.random(), r2 = rng.random();
                    std::vector<Vec3> points{{x - half + noise * r0, y - half + noise * r1, z - half + noise * r2}};
                    for (long k = 0; k < max_steps; ++k) {
                        Vec3 next = points.back() + field->func.map(points.back()) * c.dt;
                        if (outside(next)) break;
                        points.push_back(next);
                    }
                    size_t step = std::max<size_t>(1, points.size() / (size_t)std::max(1, c.max_anchors_per_line));
                    std::vector<Vec3> anchors;
                    for (size_t k = 0; k < points.size(); k += step) anchors.push_back(points[k]);
                    auto line = VMobject::make("StreamLine");
                    line->attrs["duration"] = (double)max_steps * c.dt;  // line.duration = step * dt, where Manim's `step` is max_steps
                    if (anchors.size() >= 2) {
                        line->set_points_as_corners(anchors);
                        line->make_smooth();
                    }
                    line->stroke_width = c.stroke_width;
                    line->stroke_opacity = c.opacity;
                    if (c.single_color) line->stroke_color = c.color;
                    else if (rz.lo != 0 || rz.stop != 0.5 || rz.step != 0.5) {
                        // np.any(self.z_range != [0, 0.5, 0.5]): set_stroke([pos_to_color(p) for p in line.get_anchors()]), a gradient
                        std::vector<Color> rows;
                        for (size_t k = 0; k + 3 < line->points.size(); k += 4)
                            for (size_t e : {k, k + 3}) { Color col = field->color_at(line->points[e]); col.a = c.opacity; rows.push_back(col); }
                        if (!rows.empty()) line->set_stroke_rgbas(rows);
                    }
                    else line->color_field = color_field;
                    g->add(line);
                }
        return g;
    });
}

// ------------------------------------------------------------------ ImplicitFunction (the isosurfaces package's plot_isoline)
namespace {
struct VP { double x = 0, y = 0, val = 0; };
struct Cell {
    VP v[4];
    int depth = 0;
    Cell* child[4] = {nullptr, nullptr, nullptr, nullptr};
    bool has_children() const { return child[0] != nullptr; }
};
struct Tri {
    VP v[3];
    Tri* next = nullptr;
    Tri* prev = nullptr;
    bool has_bisect = false, visited = false;
    VP bisect;
};

struct Isoline {
    const Lambda& fn;
    double tol_x, tol_y;
    std::deque<Cell> cells;
    std::deque<Tri> tris;
    std::map<std::pair<double, double>, Tri*> hanging;
    double x_base = 0, x_factor = 1, y_base = 0, y_factor = 1;  // plot_implicit_curve: func(x_scale.function(x), y_scale.function(y))

    double value(double x, double y) const { return fn.number(scale_function(x_base, x_factor, x), scale_function(y_base, y_factor, y)); }
    VP at(double x, double y) const { return {x, y, value(x, y)}; }
    VP midpoint(const VP& a, const VP& b) const { return at((a.x + b.x) / 2, (a.y + b.y) / 2); }
    VP intersect_zero(const VP& p1, const VP& p2) const {
        double denom = p1.val - p2.val, k1 = -p2.val / denom, k2 = p1.val / denom;
        return at(k1 * p1.x + k2 * p2.x, k1 * p1.y + k2 * p2.y);
    }
    static int sign(double v) { return v > 0 ? 1 : v < 0 ? -1 : 0; }

    Cell* make_cell(double x0, double y0, double x1, double y1, int depth) {
        cells.emplace_back();
        Cell* c = &cells.back();
        for (int i = 0; i < 4; ++i) c->v[i] = at(x0 + (i & 1) * (x1 - x0), y0 + ((i >> 1) & 1) * (y1 - y0));
        c->depth = depth;
        return c;
    }
    bool should_descend(const Cell& c) const {
        if (c.v[3].x - c.v[0].x < 10 * tol_x && c.v[3].y - c.v[0].y < 10 * tol_y) return false;
        int nans = 0;
        for (auto& p : c.v) nans += std::isnan(p.val) ? 1 : 0;
        if (nans == 4) return false;
        if (nans > 0) return true;
        for (int i = 1; i < 4; ++i) if (sign(c.v[i].val) != sign(c.v[0].val)) return true;
        return false;
    }
    Cell* build_tree(double x0, double y0, double x1, double y1, int min_depth, long max_cells) {
        max_cells = std::max(max_cells, 1L << (2 * std::min(min_depth, 12)));
        Cell* root = make_cell(x0, y0, x1, y1, 0);
        std::deque<Cell*> queue{root};
        long leaves = 1;
        while (!queue.empty() && leaves < max_cells) {
            Cell* q = queue.front();
            queue.pop_front();
            if (q->depth < min_depth || should_descend(*q)) {
                for (int i = 0; i < 4; ++i) {
                    const VP& p = q->v[i];
                    q->child[i] = make_cell((q->v[0].x + p.x) / 2, (q->v[0].y + p.y) / 2, (q->v[3].x + p.x) / 2, (q->v[3].y + p.y) / 2, q->depth + 1);
                    queue.push_back(q->child[i]);
                }
                leaves += 3;
            }
        }
        return root;
    }

    void set_next(Tri* t1, Tri* t2, VP p1, VP p2) {  // p1 positive, p2 not
        if (!(p1.val > 0 && 0 >= p2.val)) return;
        VP pt;
        bool is_zero;
        for (;;) {  // binary_search_zero
            if (std::abs(p2.x - p1.x) < tol_x && std::abs(p2.y - p1.y) < tol_y) {
                pt = intersect_zero(p1, p2);
                is_zero = pt.val == 0 || sign(pt.val - p1.val) == sign(p2.val - pt.val);
                break;
            }
            VP mid = midpoint(p1, p2);
            if (mid.val == 0) { pt = mid; is_zero = true; break; }
            if ((mid.val > 0) == (p1.val > 0)) p1 = mid; else p2 = mid;
        }
        if (!is_zero) return;
        t1->bisect = pt; t1->has_bisect = true;
        t1->next = t2;
        t2->prev = t1;
    }
    void next_sandwich(Tri* a, Tri* b, Tri* c) {
        const VP center = b->v[2], x = b->v[0], y = b->v[1];
        if (center.val > 0 && 0 >= y.val) set_next(b, c, center, y);
        if (x.val > 0 && 0 >= center.val) set_next(b, a, x, center);
        std::pair<double, double> id{x.x + y.x, x.y + y.y};
        if (y.val > 0 && 0 >= x.val) {
            auto it = hanging.find(id);
            if (it != hanging.end()) { set_next(b, it->second, y, x); hanging.erase(it); } else hanging[id] = b;
        } else if (y.val <= 0 && 0 < x.val) {
            auto it = hanging.find(id);
            if (it != hanging.end()) { set_next(it->second, b, x, y); hanging.erase(it); } else hanging[id] = b;
        }
    }
    void four_triangles(const VP& a, const VP& b, const VP& c, const VP& d, const VP& center) {
        Tri* t[4];
        const VP* corners[5] = {&a, &b, &c, &d, &a};
        for (int i = 0; i < 4; ++i) {
            tris.emplace_back();
            t[i] = &tris.back();
            t[i]->v[0] = *corners[i]; t[i]->v[1] = *corners[i + 1]; t[i]->v[2] = center;
        }
        for (int i = 0; i < 4; ++i) next_sandwich(t[i], t[(i + 1) % 4], t[(i + 2) % 4]);
    }
    VP edge_dual(const VP& p1, const VP& p2) const {
        if ((p1.val > 0) != (p2.val > 0)) return midpoint(p1, p2);
        const double dt = 0.01;
        double df1 = value(p1.x * (1 - dt) + p2.x * dt, p1.y * (1 - dt) + p2.y * dt);
        double df2 = value(p1.x * dt + p2.x * (1 - dt), p1.y * dt + p2.y * (1 - dt));
        if ((df1 > 0) == (df2 > 0)) return midpoint(p1, p2);
        return intersect_zero({p1.x, p1.y, df1}, {p2.x, p2.y, df2});
    }
    VP face_dual(const Cell& q) const { return midpoint(q.v[0], q.v[3]); }

    // b is to the right of a (row) or above it (column)
    void crossing(Cell* a, Cell* b, bool row) {
        int a1 = row ? 1 : 2, a2 = 3, b1 = 0, b2 = row ? 2 : 1;
        if (a->has_children() && b->has_children()) { crossing(a->child[a1], b->child[b1], row); crossing(a->child[a2], b->child[b2], row); }
        else if (a->has_children()) { crossing(a->child[a1], b, row); crossing(a->child[a2], b, row); }
        else if (b->has_children()) { crossing(a, b->child[b1], row); crossing(a, b->child[b2], row); }
        else {
            VP fa = face_dual(*a), fb = face_dual(*b);
            if (a->depth < b->depth) {
                const VP& p = b->v[row ? 2 : 0];
                const VP& q = b->v[row ? 0 : 1];
                four_triangles(p, fb, q, fa, edge_dual(p, q));
            } else {
                const VP& p = a->v[row ? 3 : 2];
                const VP& q = a->v[row ? 1 : 3];
                four_triangles(p, fb, q, fa, edge_dual(p, q));
            }
        }
    }
    void inside(Cell* q) {
        if (!q->has_children()) return;
        for (auto* ch : q->child) inside(ch);
        crossing(q->child[0], q->child[1], true);
        crossing(q->child[2], q->child[3], true);
        crossing(q->child[0], q->child[2], false);
        crossing(q->child[1], q->child[3], false);
    }
    std::vector<std::vector<Vec3>> trace() {
        std::vector<std::vector<Vec3>> curves;
        for (auto& start : tris) {
            if (start.visited || !start.next) continue;
            std::vector<Vec3> curve;
            Tri* t = &start;
            bool closed = false;
            while (t->prev) {
                t = t->prev;
                if (t == &start) { closed = true; break; }
            }
            while (t && !t->visited) {
                if (t->has_bisect) curve.push_back({t->bisect.x, t->bisect.y, 0});
                t->visited = true;
                t = t->next;
            }
            if (closed && !curve.empty()) curve.push_back(curve[0]);
            curves.push_back(curve);
        }
        return curves;
    }
};
}  // namespace

MobPtr ImplicitFunction(const std::string& func, std::vector<double> xr, std::vector<double> yr, int min_depth, int max_quads,
                        bool use_smoothing, const std::array<double, 4>& scaling) {
    if (xr.size() < 2) xr = {-FRAME_X_RADIUS, FRAME_X_RADIUS};
    if (yr.size() < 2) yr = {-FRAME_Y_RADIUS, FRAME_Y_RADIUS};
    if (xr[1] <= xr[0] || yr[1] <= yr[0]) throw std::runtime_error("ImplicitFunction: empty range");
    std::string key = "ImplicitFunction\n" + func + "\n" + key_of(xr) + key_of(yr) + key_of({(double)min_depth, (double)max_quads, use_smoothing ? 1.0 : 0.0}) +
                      key_of({scaling[0], scaling[1], scaling[2], scaling[3]});
    return cached(key, [&] {
        Lambda fn(func);
        if (fn.arity() != 2) throw std::runtime_error("ImplicitFunction: func must take two arguments (lambda x, y: ...)");
        Isoline iso{fn, (xr[1] - xr[0]) / 1000, (yr[1] - yr[0]) / 1000, {}, {}, {}};
        iso.x_base = scaling[0]; iso.x_factor = scaling[1]; iso.y_base = scaling[2]; iso.y_factor = scaling[3];
        Cell* root = iso.build_tree(xr[0], yr[0], xr[1], yr[1], std::clamp(min_depth, 0, 10), max_quads);
        iso.inside(root);
        auto m = VMobject::make("ImplicitFunction");
        for (auto& curve : iso.trace()) {
            if (curve.empty()) continue;
            // start_new_path(curve[0]), add_points_as_corners(curve[1:]): a curve of one point stays as that point, which the
            // next start_new_path completes to a curve of no length
            if (m->points.size() % 4 == 1) m->points.insert(m->points.end(), 3, m->points.back());
            if (curve.size() < 2) { m->points.push_back(curve[0]); continue; }
            VMobject part;
            part.set_points_as_corners(curve);
            m->points.insert(m->points.end(), part.points.begin(), part.points.end());
        }
        if (use_smoothing) {
            if (m->points.size() % 4 == 1) m->points.pop_back();  // (a last single point is no subpath for change_anchor_mode)
            m->make_smooth();
        }
        return m;
    });
}

// ------------------------------------------------------------------ LabeledPolygram
Vec3 polylabel(const std::vector<std::vector<Vec3>>& rings_in, double precision, double* radius) {
#ifdef __clang__
#pragma clang fp contract(off)  // on ARM, a * b + c in one step rounds differently from NumPy, and the label lands elsewhere
#endif
    struct Seg { double x0, y0, x1, y1; };
    std::vector<Seg> segs;
    double minx = 1e300, miny = 1e300, maxx = -1e300, maxy = -1e300;
    for (auto ring : rings_in) {
        if (ring.size() < 2) continue;
        if (!(ring.front() == ring.back())) ring.push_back(ring.front());
        for (size_t i = 0; i + 1 < ring.size(); ++i) segs.push_back({ring[i].x, ring[i].y, ring[i + 1].x, ring[i + 1].y});
        for (auto& p : ring) { minx = std::min(minx, p.x); maxx = std::max(maxx, p.x); miny = std::min(miny, p.y); maxy = std::max(maxy, p.y); }
    }
    if (segs.empty()) throw std::runtime_error("LabeledPolygram: no vertices");
    double area = 0, cx = 0, cy = 0;
    for (auto& s : segs) {
        double f = s.x0 * s.y1 - s.x1 * s.y0;
        area += f / 2; cx += (s.x0 + s.x1) * f; cy += (s.y0 + s.y1) * f;
    }
    if (area == 0) throw std::runtime_error("LabeledPolygram: the polygon has no area");
    cx /= 6 * area; cy /= 6 * area;
    auto distance = [&](double x, double y) {
        double best = 1e300;
        bool on_edge = false;
        int crossings = 0;
        for (auto& s : segs) {
            double dx = s.x1 - s.x0, dy = s.y1 - s.y0, len2 = dx * dx + dy * dy;
            // (the order of Manim's operations: the last digit decides between cells that are equally far)
            double t = len2 > 0 ? std::clamp(dx / len2 * (x - s.x0) + dy / len2 * (y - s.y0), 0.0, 1.0) : 0;
            double ex = s.x0 + dx * t - x, ey = s.y0 + dy * t - y;
            best = std::min(best, std::sqrt(ex * ex + ey * ey));
            if (std::min(s.x0, s.x1) <= x && x <= std::max(s.x0, s.x1) && std::min(s.y0, s.y1) <= y && y <= std::max(s.y0, s.y1) &&
                std::abs(dx * (y - s.y0) - dy * (x - s.x0)) <= 1e-8)
                on_edge = true;
            if ((s.y0 > y) != (s.y1 > y) && x < dx / dy * (y - s.y0) + s.x0) ++crossings;
        }
        return on_edge || crossings % 2 == 1 ? best : -best;
    };
    struct Cell { double x, y, h, d, p; };
    auto cell = [&](double x, double y, double h) { double d = distance(x, y); return Cell{x, y, h, d, d + h * std::sqrt(2.0)}; };
    double s = std::min(maxx - minx, maxy - miny), h = s / 2;
    if (s <= 0) throw std::runtime_error("LabeledPolygram: the polygon has no area");
    // Manim's queue hands out the cell with the smallest distance first. Cells with the same distance are common (a polygon with
    // parallel sides), and which of them comes first decides where the label goes: the steps are those of Python's heapq.
    std::vector<Cell> queue;
    auto sift_down = [&](size_t pos) {
        Cell item = queue[pos];
        for (; pos > 0 && item.d < queue[(pos - 1) / 2].d; pos = (pos - 1) / 2) queue[pos] = queue[(pos - 1) / 2];
        queue[pos] = item;
    };
    auto push = [&](const Cell& c) { queue.push_back(c); sift_down(queue.size() - 1); };
    auto pop = [&]() {
        Cell last = queue.back();
        queue.pop_back();
        if (queue.empty()) return last;
        Cell first = queue[0];
        size_t pos = 0, child = 1;
        for (; child < queue.size(); child = 2 * pos + 1) {
            if (child + 1 < queue.size() && !(queue[child].d < queue[child + 1].d)) ++child;
            queue[pos] = queue[child];
            pos = child;
        }
        queue[pos] = last;
        sift_down(pos);
        return first;
    };
    for (double y = miny; y < maxy; y += s)
        for (double x = minx; x < maxx; x += s) push(cell(x + h, y + h, h));
    Cell best = cell(cx, cy, 0), box = cell((minx + maxx) / 2, (miny + maxy) / 2, 0);
    if (box.d > best.d) best = box;
    while (!queue.empty()) {
        Cell c = pop();
        if (c.d > best.d) best = c;
        if (c.p - best.d > precision) {
            double h2 = c.h / 2;
            for (auto& dir : {std::pair<int, int>{-1, -1}, {1, -1}, {-1, 1}, {1, 1}}) push(cell(c.x + dir.first * h2, c.y + dir.second * h2, h2));
        }
    }
    if (radius) *radius = best.d;
    return {best.x, best.y, 0};
}

MobPtr LabeledPolygram(const std::vector<std::vector<Vec3>>& vertex_groups, const LabelConfig& label, double precision) {
    auto m = Polygram(vertex_groups);
    m->type_name = "LabeledPolygram";
    auto l = Label(label);
    double radius = 0;
    Vec3 pole = polylabel(vertex_groups, precision > 0 ? precision : 0.01, &radius);
    l->move_to(pole);
    m->add(l);
    m->attrs["pole_x"] = pole.x; m->attrs["pole_y"] = pole.y; m->attrs["radius"] = radius;
    return m;
}

MobPtr LabeledPolygram(const std::vector<std::vector<Vec3>>& vertex_groups, const std::string& label, double precision) {
    LabelConfig c;
    c.text = label;
    return LabeledPolygram(vertex_groups, c, precision);
}

// ------------------------------------------------------------------ Graph, DiGraph
// A vertex as the key Manim has for it: 1 + 1 is 2, 'a' is a, a tuple (0, 1) stays a tuple (written "(0, 1)")
std::string graph_key_name(const std::string& text) {
    size_t a = text.find_first_not_of(" \t\r\n"), b = text.find_last_not_of(" \t\r\n");
    if (a == std::string::npos) return std::string();
    std::string t = text.substr(a, b - a + 1);
    if (t.size() >= 2 && (t[0] == '"' || t[0] == '\'') && t.back() == t[0] && t.find(t[0], 1) == t.size() - 1) return t.substr(1, t.size() - 2);
    if (t.size() >= 2 && t[0] == '(' && t.back() == ')') {
        int depth = 0;
        bool whole = true;  // (1, 2), not (1) + (2)
        std::vector<std::string> items(1);
        for (size_t i = 0; i < t.size(); ++i) {
            char ch = t[i];
            if (ch == '"' || ch == '\'') { size_t e = t.find(ch, i + 1); if (e == std::string::npos) e = t.size() - 1; items.back() += t.substr(i, e - i + 1); i = e; continue; }
            if (ch == '(' || ch == '[') { if (depth++ == 0) continue; }
            else if (ch == ')' || ch == ']') { if (--depth == 0) { if (i + 1 != t.size()) whole = false; continue; } }
            if (ch == ',' && depth == 1) items.emplace_back(); else items.back() += ch;
        }
        if (whole && items.size() > 1) {
            if (items.back().find_first_not_of(" \t\r\n") == std::string::npos) items.pop_back();  // (1,)
            std::string r = "(";
            for (size_t i = 0; i < items.size(); ++i) r += (i ? ", " : "") + graph_key_name(items[i]);
            return r + ")";
        }
    }
    if (t.find_first_of("+-*/%", 1) != std::string::npos && t.find_first_of("\"'") == std::string::npos) {
        std::vector<double> v;
        if (array_value("np.array([" + t + "])", v) && v.size() == 1 && std::isfinite(v[0])) return python_number_text(v[0], v[0] != std::floor(v[0]));
    }
    return t;
}
namespace {
// networkx.rescale_layout: centred, the largest coordinate becomes `scale`
void rescale_layout(std::vector<Vec3>& pos, double scale) {
    if (pos.empty()) return;
    Vec3 mean;
    for (auto& p : pos) mean += p;
    mean = mean / (double)pos.size();
    double lim = 0;
    for (auto& p : pos) { p -= mean; lim = std::max({lim, std::abs(p.x), std::abs(p.y), std::abs(p.z)}); }
    if (lim > 0) for (auto& p : pos) p *= scale / lim;
}

std::string trim_text(const std::string& t) {
    size_t a = t.find_first_not_of(" \t\r\n"), b = t.find_last_not_of(" \t\r\n");
    return a == std::string::npos ? std::string() : t.substr(a, b - a + 1);
}
std::string unquote(std::string t) {
    t = trim_text(t);
    if (t.size() >= 2 && (t[0] == '"' || t[0] == '\'') && t.back() == t[0]) t = t.substr(1, t.size() - 2);
    return t;
}
// "[a, [b, c]]" / "(1, 2)" -> the items of the outer list as text (brackets of the items kept)
std::vector<std::string> list_items(const std::string& text) {
    std::string t = trim_text(text);
    if (t.size() >= 2 && (t[0] == '[' || t[0] == '(')) t = t.substr(1, t.size() - 2);
    std::vector<std::string> out;
    std::string cur;
    int depth = 0;
    for (size_t i = 0; i < t.size(); ++i) {
        char c = t[i];
        if (c == '"' || c == '\'') {
            size_t e = t.find(c, i + 1);
            if (e == std::string::npos) e = t.size() - 1;
            cur += t.substr(i, e - i + 1);
            i = e;
            continue;
        }
        if (c == '[' || c == '(' || c == '{') ++depth;
        else if (c == ']' || c == ')' || c == '}') --depth;
        if (c == ',' && depth == 0) { out.push_back(trim_text(cur)); cur.clear(); }
        else cur += c;
    }
    if (!trim_text(cur).empty()) out.push_back(trim_text(cur));
    return out;
}
std::vector<std::vector<std::string>> nested_names(const std::string& text) {
    std::vector<std::vector<std::string>> out;
    for (auto& row : list_items(text)) {
        std::vector<std::string> names;
        for (auto& n : list_items(row)) names.push_back(unquote(n));
        out.push_back(names);
    }
    return out;
}
// A vertex / edge key: 1, "a", (1, 2) -> its parts
std::vector<std::string> key_parts(const std::string& key) {
    std::string t = trim_text(key);
    std::vector<std::string> out;
    if (!t.empty() && t[0] == '(') { for (auto& p : list_items(t)) out.push_back(graph_key_name(p)); }
    else out.push_back(graph_key_name(t));
    return out;
}
bool same_name(const std::string& a, const std::string& b) {
    if (a == b) return true;
    char *ea = nullptr, *eb = nullptr;
    double x = std::strtod(a.c_str(), &ea), y = std::strtod(b.c_str(), &eb);
    return !a.empty() && !b.empty() && *ea == 0 && *eb == 0 && x == y;
}

// numpy.random.RandomState(seed).rand(): the legacy Mersenne twister, 53 bits per number
struct LegacyRandom {
    std::mt19937 mt;
    explicit LegacyRandom(uint32_t seed) : mt(seed) {}
    double rand() { uint32_t a = mt() >> 5, b = mt() >> 6; return (a * 67108864.0 + b) / 9007199254740992.0; }
};

struct LayoutInput {
    std::vector<std::string> names;
    std::vector<std::pair<size_t, size_t>> edges;
    bool directed = false;
    double scale = 2;
    const GraphConfig* cfg = nullptr;
};

bool cfg_has(const GraphConfig& c, const char* key) { auto it = c.layout_config.find(key); return it != c.layout_config.end() && it->second != "None"; }
double cfg_num(const GraphConfig& c, const char* key, double fallback) {
    if (!cfg_has(c, key)) return fallback;
    std::string v = c.layout_config.at(key);
    if (v.size() >= 2 && v.compare(v.size() - 2, 2, "pi") == 0 && (v.compare(0, 3, "np.") == 0 || v.compare(0, 5, "math.") == 0)) return PI;
    if (v == "True") return 1;
    if (v == "False") return 0;
    char* end = nullptr;
    double x = std::strtod(v.c_str(), &end);
    return end == v.c_str() ? fallback : x;
}

// layout_config={"pos": {1: [0, 0], ...}} or {"dist": {1: {2: 3}}}: the entries of the dict, the keys as vertex names
std::vector<std::pair<std::string, std::string>> cfg_dict(std::string text) {
    std::vector<std::pair<std::string, std::string>> out;
    size_t a = text.find('{'), b = text.rfind('}');
    if (a == std::string::npos || b == std::string::npos || b < a) return out;
    for (auto& item : list_items("[" + text.substr(a + 1, b - a - 1) + "]")) {
        int depth = 0;
        for (size_t i = 0; i < item.size(); ++i) {
            char ch = item[i];
            if (ch == '"' || ch == '\'') { size_t e = item.find(ch, i + 1); if (e == std::string::npos) break; i = e; continue; }
            if (ch == '(' || ch == '[' || ch == '{') ++depth;
            else if (ch == ')' || ch == ']' || ch == '}') --depth;
            else if (ch == ':' && depth == 0) { out.push_back({graph_key_name(item.substr(0, i)), trim_text(item.substr(i + 1))}); break; }
        }
    }
    return out;
}
Vec3 cfg_point(const std::string& text) {
    size_t a = text.find_first_of("[("), b = text.find_last_of("])");
    if (a == std::string::npos || b == std::string::npos) return {};
    auto xyz = list_items(text.substr(a, b - a + 1));
    auto at = [&](size_t i) { return i < xyz.size() ? std::atof(xyz[i].c_str()) : 0.0; };
    return {at(0), at(1), at(2)};
}
bool cfg_3d(const GraphConfig& c) { return cfg_num(c, "dim", 2) == 3; }  // layout_config={"dim": 3}

// numpy's sine or cosine of 32-bit numbers, bit by bit: the last digits of the circular layout, from which kamada_kawai starts
float numpy_sincos(float x, bool cosine) {
    const float q = std::nearbyint(x * 0.636619746685028076171875f);
    float r = std::fma(q, -1.57079601287841796875f, x);
    r = std::fma(q, -3.1391647326017846e-7f, r);
    r = std::fma(q, -5.390302529957765e-15f, r);
    const float r2 = r * r;
    float c = std::fma(2.4372266125283204e-5f, r2, -1.388652017340064e-3f), s = std::fma(2.8404097065504175e-6f, r2, -1.9856491417158395e-4f);
    c = std::fma(std::fma(std::fma(c, r2, 4.166661947965622e-2f), r2, -0.5f), r2, 1.0f);
    s = std::fma(std::fma(s, r2, 8.333397097885609e-3f), r2, -0.16666667163372040f);
    s = std::fma(s * r2, r, r);
    const int quadrant = (int)q + (cosine ? 1 : 0);
    const float v = quadrant & 1 ? c : s;
    return quadrant & 2 ? -v : v;
}
std::vector<Vec3> circular_layout(size_t n, double scale) {
    std::vector<Vec3> pos(n);
    for (size_t i = 0; n > 1 && i < n; ++i) {
        const float theta = (float)(i * (1.0 / n) * 2 * PI);
        pos[i] = Vec3{numpy_sincos(theta, true), numpy_sincos(theta, false), 0};
    }
    rescale_layout(pos, scale);
    return pos;
}

std::vector<Vec3> shell_layout(const LayoutInput& in) {
    size_t n = in.names.size();
    std::vector<Vec3> pos(n);
    if (n <= 1) return pos;
    std::vector<std::vector<size_t>> shells;
    if (cfg_has(*in.cfg, "nlist")) {
        for (auto& row : nested_names(in.cfg->layout_config.at("nlist"))) {
            std::vector<size_t> s;
            for (auto& name : row) {
                size_t k = 0;
                while (k < n && !same_name(in.names[k], name)) ++k;
                if (k == n) throw std::runtime_error("Graph: the shell layout names the vertex " + name + ", which is not in the graph");
                s.push_back(k);
            }
            shells.push_back(s);
        }
    }
    if (shells.empty()) { shells.emplace_back(); for (size_t i = 0; i < n; ++i) shells[0].push_back(i); }
    double bump = in.scale / shells.size(), radius = shells[0].size() == 1 ? 0.0 : bump;
    double rotate = cfg_num(*in.cfg, "rotate", PI / shells.size()), first = rotate;
    for (auto& shell : shells) {
        for (size_t i = 0; i < shell.size(); ++i) {
            double theta = TAU * i / shell.size() + first;
            pos[shell[i]] = Vec3{radius * std::cos(theta), radius * std::sin(theta), 0};
        }
        radius += bump;
        first += rotate;
    }
    return pos;
}

std::vector<Vec3> spiral_layout(const LayoutInput& in) {
    size_t n = in.names.size();
    std::vector<Vec3> pos(n);
    if (n <= 1) return pos;
    double resolution = cfg_num(*in.cfg, "resolution", 0.35);
    if (cfg_num(*in.cfg, "equidistant", 0) != 0) {
        double chord = 1, step = 0.5, theta = resolution;
        theta += chord / (step * theta);
        for (size_t i = 0; i < n; ++i) {
            double r = step * theta;
            theta += chord / r;
            pos[i] = Vec3{std::cos(theta) * r, std::sin(theta) * r, 0};
        }
    } else {
        for (size_t i = 0; i < n; ++i) pos[i] = Vec3{i * std::cos(resolution * i), i * std::sin(resolution * i), 0};
    }
    rescale_layout(pos, in.scale);
    return pos;
}

std::vector<Vec3> random_layout(const LayoutInput& in) {
    size_t n = in.names.size();
    std::vector<Vec3> pos(n);
    LegacyRandom legacy(cfg_has(*in.cfg, "seed") ? (uint32_t)cfg_num(*in.cfg, "seed", 0) : 0u);  // (unseeded: Manim's is random)
    for (size_t i = 0; i < n; ++i) {  // rng.rand(n, 2): row by row; Manim then maps [0, 1) to [-scale, scale)
        double x = legacy.rand(), y = legacy.rand();
        pos[i] = Vec3{2 * in.scale * (x - 0.5), 2 * in.scale * (y - 0.5), 0};
    }
    return pos;
}

std::vector<size_t> python_set_order(const std::vector<std::string>& names, const std::vector<size_t>& items);

std::vector<Vec3> multipartite_layout(const LayoutInput& in) {
    const GraphConfig& c = *in.cfg;
    if (c.partitions.empty()) throw std::runtime_error("Graph: the partite layout requires partitions parameter to contain the partition of the vertices");
    size_t n = in.names.size();
    std::vector<size_t> subset(n, c.partitions.size());  // the vertices that are in no partition get a side of their own
    for (size_t i = 0; i < c.partitions.size(); ++i)
        for (auto& v : c.partitions[i]) {
            size_t k = 0;
            while (k < n && !same_name(in.names[k], v)) ++k;
            if (k == n) throw std::runtime_error("Graph: the partition names the vertex " + v + ", which is not in the graph");
            subset[k] = i;
        }
    std::map<size_t, std::vector<size_t>> layers;
    for (size_t i = 0; i < n; ++i) layers[subset[i]].push_back(i);
    std::vector<Vec3> pos(n);
    double width = (double)layers.size();
    size_t li = 0;
    for (auto& [key, members] : layers) {
        const std::vector<size_t> layer = python_set_order(in.names, members);  // networkx.utils.groups: a side is a set
        double height = (double)layer.size();
        for (size_t j = 0; j < layer.size(); ++j) pos[layer[j]] = Vec3{(double)li - (width - 1) / 2, (double)j - (height - 1) / 2, 0};
        ++li;
    }
    rescale_layout(pos, in.scale);
    return pos;
}

// networkx' dense Fruchterman-Reingold (spring_layout), 50 iterations
std::vector<Vec3> spring_layout(const LayoutInput& in) {
    size_t n = in.names.size();
    std::vector<Vec3> pos(n);
    if (n <= 1) return pos;
    const bool solid = cfg_3d(*in.cfg);
    std::vector<std::pair<std::string, std::string>> given;  // pos={1: [0, 0]}: where vertices start; the others in its domain
    double domain = 1;
    if (cfg_has(*in.cfg, "pos")) {
        given = cfg_dict(in.cfg->layout_config.at("pos"));
        domain = -1e300;
        for (auto& [name, p] : given) { Vec3 q = cfg_point(p); domain = std::max({domain, q.x, q.y, solid ? q.z : q.x}); }
        if (domain == 0 || given.empty()) domain = 1;
    }
    auto start = [&](auto next) {
        for (auto& p : pos) { p.x = next() * domain; p.y = next() * domain; if (solid) p.z = next() * domain; }
    };
    if (cfg_has(*in.cfg, "seed")) {
        LegacyRandom rng((uint32_t)cfg_num(*in.cfg, "seed", 0));
        start([&] { return rng.rand(); });
    } else {  // Manim's start is random without a seed; evaluation here must give the same picture every time
        Pcg64 rng(0);
        start([&] { return rng.random(); });
    }
    if (!given.empty() && cfg_has(*in.cfg, "center")) { Vec3 c = cfg_point(in.cfg->layout_config.at("center")); for (auto& p : pos) p += c; }
    for (auto& [name, p] : given) for (size_t i = 0; i < n; ++i) if (same_name(name, in.names[i])) pos[i] = cfg_point(p);
    std::vector<bool> held(n, false);
    const bool fixed = cfg_has(*in.cfg, "fixed");
    if (fixed) for (auto& name : list_items(in.cfg->layout_config.at("fixed"))) for (size_t i = 0; i < n; ++i) if (same_name(graph_key_name(name), in.names[i])) held[i] = true;
    int iterations = (int)cfg_num(*in.cfg, "iterations", 50);
    double threshold = cfg_num(*in.cfg, "threshold", 1e-4), k = cfg_num(*in.cfg, "k", (fixed ? domain : 1) * std::sqrt(1.0 / n));
    double lox = 1e300, hix = -1e300, loy = 1e300, hiy = -1e300;
    for (auto& p : pos) { lox = std::min(lox, p.x); hix = std::max(hix, p.x); loy = std::min(loy, p.y); hiy = std::max(hiy, p.y); }
    double t = std::max(hix - lox, hiy - loy) * 0.1, dt = t / (iterations + 1);
    std::vector<std::vector<double>> A(n, std::vector<double>(n, 0.0));
    for (auto& e : in.edges) { A[e.first][e.second] = 1; if (!in.directed) A[e.second][e.first] = 1; }
    for (int iteration = 0; iteration < iterations; ++iteration) {
        std::vector<Vec3> disp(n);
        for (size_t i = 0; i < n; ++i)
            for (size_t j = 0; j < n; ++j) {
                Vec3 delta = pos[i] - pos[j];
                double d = std::max(delta.norm(), 0.01);
                disp[i] += delta * (k * k / (d * d) - A[i][j] * d / k);
            }
        double moved = 0;
        for (size_t i = 0; i < n; ++i) {
            double length = disp[i].norm();
            length = std::max(length, 0.01);  // np.clip(length, a_min=0.01)
            Vec3 step = held[i] ? Vec3() : disp[i] * (t / length);
            pos[i] += step;
            moved += step.dot(step);
        }
        t -= dt;
        if (std::sqrt(moved) / n < threshold) break;
    }
    if (!fixed) rescale_layout(pos, in.scale);
    return pos;
}

// numpy.linalg.eig of a symmetric matrix: LAPACK's dgeev step by step (dgebal, dgehd2, dlahqr, dtrevc), because the sign of an
// eigenvector is whatever its reflections and rotations leave. values[j] belongs to the column vectors[.][j].
void lapack_eig(std::vector<std::vector<double>> h, std::vector<double>& values, std::vector<std::vector<double>>& z) {
    const int n = (int)h.size();
    const double ulp = 2.220446049250313e-16, safmin = 2.2250738585072014e-308;
    auto sign = [](double a, double b) { return std::copysign(std::abs(a), b); };
    auto swap_both = [&](int a, int b) {
        if (a == b) return;
        for (int i = 0; i < n; ++i) std::swap(h[i][a], h[i][b]);
        std::swap(h[a], h[b]);
    };
    // dgebal: a row without entries beside the diagonal (a vertex without edges) goes to the end; no scaling when symmetric
    std::vector<int> moved(n);
    for (int i = 0; i < n; ++i) moved[i] = i;
    int ihi = n - 1;
    for (bool again = true; again && ihi > 0;) {
        again = false;
        for (int i = ihi; i >= 0 && ihi > 0; --i) {
            bool alone = true;
            for (int j = 0; j <= ihi && alone; ++j) alone = i == j || h[i][j] == 0;
            if (!alone) continue;
            moved[ihi] = i;
            swap_both(i, ihi);
            again = true;
            --ihi;
        }
    }
    // dlarfg: the reflection that leaves only the first of the m numbers x
    auto reflection = [&](double* x, int m) {
        double norm = 0;
        for (int i = 1; i < m; ++i) norm = std::hypot(norm, x[i]);
        if (norm == 0) return 0.0;
        double beta = -sign(std::hypot(x[0], norm), x[0]), tau = (beta - x[0]) / beta;
        for (int i = 1; i < m; ++i) x[i] /= x[0] - beta;
        x[0] = beta;
        return tau;
    };
    // dgehd2 / dorghr: Hessenberg form, z the product of the reflections
    z.assign(n, std::vector<double>(n, 0.0));
    for (int i = 0; i < n; ++i) z[i][i] = 1;
    for (int i = 0; i < ihi; ++i) {
        const int m = ihi - i;
        std::vector<double> v(m);
        for (int k = 0; k < m; ++k) v[k] = h[i + 1 + k][i];
        double tau = reflection(v.data(), m), beta = v[0];
        v[0] = 1;
        if (tau != 0) {
            for (int r = 0; r <= ihi; ++r) {
                double sum = 0;
                for (int k = 0; k < m; ++k) sum += h[r][i + 1 + k] * v[k];
                for (int k = 0; k < m; ++k) h[r][i + 1 + k] -= tau * sum * v[k];
            }
            for (int c = i + 1; c < n; ++c) {
                double sum = 0;
                for (int k = 0; k < m; ++k) sum += h[i + 1 + k][c] * v[k];
                for (int k = 0; k < m; ++k) h[i + 1 + k][c] -= tau * sum * v[k];
            }
            for (int r = 0; r < n; ++r) {
                double sum = 0;
                for (int k = 0; k < m; ++k) sum += z[r][i + 1 + k] * v[k];
                for (int k = 0; k < m; ++k) z[r][i + 1 + k] -= tau * sum * v[k];
            }
        }
        h[i + 1][i] = beta;
        for (int k = 2; k <= m; ++k) h[i + k][i] = 0;
    }
    // dlahqr: double shift QR, the rotations go into z
    const double smlnum = safmin * ((ihi + 1) / ulp);
    auto H = [&](int r, int c) -> double& { return h[r][c]; };
    int deflations = 0;
    for (int i = ihi; i >= 0;) {
        int l = 0, its = 0;
        const int most = 30 * std::max(10, ihi + 1);
        for (; its <= most; ++its) {
            int k = i;
            for (; k > l; --k) {
                double sub = std::abs(H(k, k - 1));
                if (sub <= smlnum) break;
                double tst = std::abs(H(k - 1, k - 1)) + std::abs(H(k, k));
                if (tst == 0) { if (k >= 2) tst += std::abs(H(k - 1, k - 2)); if (k < ihi) tst += std::abs(H(k + 1, k)); }
                if (sub <= ulp * tst) {
                    double sup = std::abs(H(k - 1, k)), d = std::abs(H(k, k)), e = std::abs(H(k - 1, k - 1) - H(k, k));
                    double ab = std::max(sub, sup), ba = std::min(sub, sup), aa = std::max(d, e), bb = std::min(d, e), s = aa + ab;
                    if (ba * (ab / s) <= std::max(smlnum, ulp * (bb * (aa / s)))) break;
                }
            }
            l = k;
            if (l > 0) H(l, l - 1) = 0;
            if (l >= i - 1) break;
            ++deflations;
            double h11, h21, h12, h22;
            if (deflations % 20 == 0) {
                double s = std::abs(H(i, i - 1)) + std::abs(H(i - 1, i - 2));
                h11 = h22 = 0.75 * s + H(i, i); h12 = -0.4375 * s; h21 = s;
            } else if (deflations % 10 == 0) {
                double s = std::abs(H(l + 1, l)) + std::abs(H(l + 2, l + 1));
                h11 = h22 = 0.75 * s + H(l, l); h12 = -0.4375 * s; h21 = s;
            } else { h11 = H(i - 1, i - 1); h21 = H(i, i - 1); h12 = H(i - 1, i); h22 = H(i, i); }
            double s = std::abs(h11) + std::abs(h12) + std::abs(h21) + std::abs(h22), r1 = 0, r2 = 0, im = 0;
            if (s != 0) {
                h11 /= s; h21 /= s; h12 /= s; h22 /= s;
                double tr = (h11 + h22) / 2, det = (h11 - tr) * (h22 - tr) - h12 * h21, disc = std::sqrt(std::abs(det));
                if (det >= 0) { r1 = r2 = tr * s; im = disc * s; }
                else { r1 = tr + disc; r2 = tr - disc; r1 = r2 = (std::abs(r1 - h22) <= std::abs(r2 - h22) ? r1 : r2) * s; }
            }
            double v[3] = {0, 0, 0};
            int m = i - 2;
            for (; m >= l; --m) {
                double q = std::abs(H(m, m) - r2) + std::abs(im) + std::abs(H(m + 1, m)), h21s = H(m + 1, m) / q;
                v[0] = h21s * H(m, m + 1) + (H(m, m) - r1) * ((H(m, m) - r2) / q) + im * (im / q);
                v[1] = h21s * (H(m, m) + H(m + 1, m + 1) - r1 - r2);
                v[2] = h21s * H(m + 2, m + 1);
                q = std::abs(v[0]) + std::abs(v[1]) + std::abs(v[2]);
                for (double& x : v) x /= q;
                if (m == l) break;
                double around = std::abs(H(m - 1, m - 1)) + std::abs(H(m, m)) + std::abs(H(m + 1, m + 1));
                if (std::abs(H(m, m - 1)) * (std::abs(v[1]) + std::abs(v[2])) <= ulp * std::abs(v[0]) * around) break;
            }
            for (int c = m; c <= i - 1; ++c) {
                const int nr = std::min(3, i - c + 1);
                if (c > m) for (int q = 0; q < nr; ++q) v[q] = H(c + q, c - 1);
                double tau = reflection(v, nr);
                if (c > m) { H(c, c - 1) = v[0]; H(c + 1, c - 1) = 0; if (c < i - 1) H(c + 2, c - 1) = 0; }
                else if (m > l) H(c, c - 1) *= 1 - tau;
                const double v2 = v[1], v3 = nr == 3 ? v[2] : 0;
                auto turn = [&](double& a, double& b, double* d) {
                    double sum = a + v2 * b + (d ? v3 * *d : 0);
                    a -= sum * tau; b -= sum * (tau * v2);
                    if (d) *d -= sum * (tau * v3);
                };
                for (int j = c; j < n; ++j) turn(H(c, j), H(c + 1, j), nr == 3 ? &H(c + 2, j) : nullptr);
                for (int j = 0; j <= std::min(c + 3, i); ++j) turn(H(j, c), H(j, c + 1), nr == 3 ? &H(j, c + 2) : nullptr);
                for (int j = 0; j < n; ++j) turn(z[j][c], z[j][c + 1], nr == 3 ? &z[j][c + 2] : nullptr);
            }
        }
        if (l == i - 1) {  // dlanv2: the last two rows in triangular form
            double &a = H(i - 1, i - 1), &b = H(i - 1, i), &c = H(i, i - 1), &d = H(i, i), cs = 1, sn = 0;
            if (c == 0) {}
            else if (b == 0) { cs = 0; sn = 1; std::swap(a, d); b = -c; c = 0; }
            else if (a - d != 0 || std::signbit(b) == std::signbit(c)) {
                double temp = a - d, p = 0.5 * temp, bcmax = std::max(std::abs(b), std::abs(c));
                double bcmis = std::min(std::abs(b), std::abs(c)) * sign(1, b) * sign(1, c);
                double scale = std::max(std::abs(p), bcmax), q = (p / scale) * p + (bcmax / scale) * bcmis;
                if (q >= 4 * ulp / 2) {
                    q = p + sign(std::sqrt(scale) * std::sqrt(q), p);
                    a = d + q; d -= (bcmax / q) * bcmis;
                    double tau = std::hypot(c, q);
                    cs = q / tau; sn = c / tau; b -= c; c = 0;
                } else {
                    double sigma = b + c, tau = std::hypot(sigma, temp);
                    cs = std::sqrt(0.5 * (1 + std::abs(sigma) / tau)); sn = -(p / (tau * cs)) * sign(1, sigma);
                    double aa = a * cs + b * sn, bb = -a * sn + b * cs, cc = c * cs + d * sn, dd = -c * sn + d * cs;
                    a = aa * cs + cc * sn; b = bb * cs + dd * sn; c = -aa * sn + cc * cs; d = -bb * sn + dd * cs;
                    temp = 0.5 * (a + d); a = d = temp;
                    if (c != 0 && b == 0) { b = -c; c = 0; std::swap(cs, sn); cs = -cs; }
                    else if (c != 0 && std::signbit(b) == std::signbit(c)) {
                        double sab = std::sqrt(std::abs(b)), sac = std::sqrt(std::abs(c));
                        p = sign(sab * sac, c); tau = 1 / std::sqrt(std::abs(b + c));
                        a = temp + p; d = temp - p; b -= c; c = 0;
                        double cs1 = sab * tau, sn1 = sac * tau, old = cs;
                        cs = old * cs1 - sn * sn1; sn = old * sn1 + sn * cs1;
                    }
                }
            }
            auto rot = [&](double& x, double& y) { double t = cs * x + sn * y; y = cs * y - sn * x; x = t; };
            for (int j = i + 1; j < n; ++j) rot(H(i - 1, j), H(i, j));
            for (int j = 0; j < i - 1; ++j) rot(H(j, i - 1), H(j, i));
            for (int j = 0; j < n; ++j) rot(z[j][i - 1], z[j][i]);
        }
        deflations = 0;
        i = l - 1;
        if (its > most) break;  // (does not converge: Manim raises)
    }
    values.resize(n);
    for (int i = 0; i < n; ++i) values[i] = h[i][i];
    // dtrevc: the eigenvectors of the triangular matrix, by back substitution, times z; dgebak; length 1
    std::vector<std::vector<double>> out(n, std::vector<double>(n, 0.0));
    for (int k = n - 1; k >= 0; --k) {
        std::vector<double> x(n, 0.0);
        x[k] = 1;
        const double smin = std::max(ulp * std::abs(values[k]), safmin * (n / ulp));
        for (int j = 0; j < k; ++j) x[j] = -h[j][k];
        for (int j = k - 1; j >= 0; --j) {
            double div = h[j][j] - values[k];
            if (std::abs(div) < smin) div = smin;
            x[j] /= div;
            for (int r = 0; r < j; ++r) x[r] -= x[j] * h[r][j];
        }
        double norm = 0;
        for (int r = 0; r < n; ++r) { for (int j = 0; j <= k; ++j) out[r][k] += z[r][j] * x[j]; norm = std::hypot(norm, out[r][k]); }
        for (int r = 0; r < n; ++r) out[r][k] /= norm;
    }
    for (int i = ihi + 1; i < n; ++i) if (moved[i] != i) std::swap(out[i], out[moved[i]]);
    z = out;
}

// networkx.spectral_layout: the eigenvectors of the Laplacian that belong to the two smallest non-zero eigenvalues
std::vector<Vec3> spectral_layout(const LayoutInput& in) {
    size_t n = in.names.size();
    std::vector<Vec3> pos(n);
    if (n <= 2) return pos;  // networkx: no scaling for one or two vertices
    std::vector<std::vector<double>> A(n, std::vector<double>(n, 0.0)), L(n, std::vector<double>(n, 0.0));
    for (auto& e : in.edges) { A[e.first][e.second] = 1; if (!in.directed) A[e.second][e.first] = 1; }
    for (size_t i = 0; i < n; ++i)
        for (size_t j = 0; j < n; ++j) if (j != i) { L[i][j] = -(in.directed ? A[i][j] + A[j][i] : A[i][j]); L[i][i] -= L[i][j]; }
    for (auto& row : L) for (double& x : row) x += 0.0;  // no -0
    std::vector<double> values;
    std::vector<std::vector<double>> vectors;
    lapack_eig(L, values, vectors);
    std::vector<size_t> order(n);
    for (size_t i = 0; i < n; ++i) order[i] = i;
    std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) { return values[a] < values[b]; });
    const bool solid = cfg_3d(*in.cfg) && n > 3;
    for (size_t i = 0; i < n; ++i) { pos[i].x = vectors[i][order[1]]; pos[i].y = vectors[i][order[2]]; if (solid) pos[i].z = vectors[i][order[3]]; }
    rescale_layout(pos, in.scale);
    return pos;
}

// The step length of MINPACK-2's dcsrch / dcstep (More and Thuente), as L-BFGS-B uses it: ftol 1e-3, gtol 0.9, xtol 0.1.
// `phi(step, slope)` gives the cost at a step. False when no step was found in 20 tries.
bool more_thuente(double f0, double g0, double& stp, double stpmax, const std::function<double(double, double&)>& phi) {
    const double ftol = 1e-3, gtol = 0.9, xtol = 0.1;
    bool brackt = false;
    int stage = 1;
    const double gtest = ftol * g0;
    double width = stpmax, width1 = 2 * width, stx = 0, fx = f0, gx = g0, sty = 0, fy = f0, gy = g0, stmin = 0, stmax = stp + 4 * stp;
    auto step = [&](double& dx, double& dy, double& vx, double& vy, double fp, double dp) {  // dcstep
        const double sgnd = dp * (dx / std::abs(dx));
        double stpf;
        if (fp > vx) {
            double theta = 3 * (vx - fp) / (stp - stx) + dx + dp, s = std::max({std::abs(theta), std::abs(dx), std::abs(dp)});
            double gamma = s * std::sqrt((theta / s) * (theta / s) - (dx / s) * (dp / s));
            if (stp < stx) gamma = -gamma;
            double r = ((gamma - dx) + theta) / (((gamma - dx) + gamma) + dp), stpc = stx + r * (stp - stx);
            double stpq = stx + ((dx / ((vx - fp) / (stp - stx) + dx)) / 2) * (stp - stx);
            stpf = std::abs(stpc - stx) < std::abs(stpq - stx) ? stpc : stpc + (stpq - stpc) / 2;
            brackt = true;
        } else if (sgnd < 0) {
            double theta = 3 * (vx - fp) / (stp - stx) + dx + dp, s = std::max({std::abs(theta), std::abs(dx), std::abs(dp)});
            double gamma = s * std::sqrt((theta / s) * (theta / s) - (dx / s) * (dp / s));
            if (stp > stx) gamma = -gamma;
            double r = ((gamma - dp) + theta) / (((gamma - dp) + gamma) + dx), stpc = stp + r * (stx - stp);
            double stpq = stp + (dp / (dp - dx)) * (stx - stp);
            stpf = std::abs(stpc - stp) > std::abs(stpq - stp) ? stpc : stpq;
            brackt = true;
        } else if (std::abs(dp) < std::abs(dx)) {
            double theta = 3 * (vx - fp) / (stp - stx) + dx + dp, s = std::max({std::abs(theta), std::abs(dx), std::abs(dp)});
            double gamma = s * std::sqrt(std::max(0.0, (theta / s) * (theta / s) - (dx / s) * (dp / s)));
            if (stp > stx) gamma = -gamma;
            double r = ((gamma - dp) + theta) / ((gamma + (dx - dp)) + gamma);
            double stpc = r < 0 && gamma != 0 ? stp + r * (stx - stp) : stp > stx ? stmax : stmin;
            double stpq = stp + (dp / (dp - dx)) * (stx - stp);
            if (brackt) {
                stpf = std::abs(stpc - stp) < std::abs(stpq - stp) ? stpc : stpq;
                double edge = stp + 0.66 * (sty - stp);
                stpf = stp > stx ? std::min(edge, stpf) : std::max(edge, stpf);
            } else {
                stpf = std::abs(stpc - stp) > std::abs(stpq - stp) ? stpc : stpq;
                stpf = std::max(stmin, std::min(stmax, stpf));
            }
        } else if (brackt) {
            double theta = 3 * (fp - vy) / (sty - stp) + dy + dp, s = std::max({std::abs(theta), std::abs(dy), std::abs(dp)});
            double gamma = s * std::sqrt((theta / s) * (theta / s) - (dy / s) * (dp / s));
            if (stp > sty) gamma = -gamma;
            double r = ((gamma - dp) + theta) / (((gamma - dp) + gamma) + dy);
            stpf = stp + r * (sty - stp);
        } else stpf = stp > stx ? stmax : stmin;
        if (fp > vx) { sty = stp; vy = fp; dy = dp; }
        else {
            if (sgnd < 0) { sty = stx; vy = vx; dy = dx; }
            stx = stp; vx = fp; dx = dp;
        }
        stp = stpf;
    };
    for (int tries = 0; tries < 20; ++tries) {
        double g = 0, f = phi(stp, g), ft = f0 + stp * gtest;
        if (stage == 1 && f <= ft && g >= 0) stage = 2;
        if (f <= ft && std::abs(g) <= gtol * -g0) return true;
        if (brackt && (stp <= stmin || stp >= stmax)) return true;                       // (warnings: the step is taken)
        if (brackt && stmax - stmin <= xtol * stmax) return true;
        if (stp == stpmax && f <= ft && g <= gtest) return true;
        if (stp == 0 && (f > ft || g >= gtest)) return true;
        if (stage == 1 && f <= fx && f > ft) {
            double vx = fx - stx * gtest, vy = fy - sty * gtest, dx = gx - gtest, dy = gy - gtest;
            step(dx, dy, vx, vy, f - stp * gtest, g - gtest);
            fx = vx + stx * gtest; fy = vy + sty * gtest; gx = dx + gtest; gy = dy + gtest;
        } else step(gx, gy, fx, fy, f, g);
        if (brackt) {
            if (std::abs(sty - stx) >= 0.66 * width1) stp = stx + 0.5 * (sty - stx);
            width1 = width;
            width = std::abs(sty - stx);
            stmin = std::min(stx, sty); stmax = std::max(stx, sty);
        } else { stmin = stp + 1.1 * (stp - stx); stmax = stp + 4 * (stp - stx); }
        stp = std::min(std::max(stp, 0.0), stpmax);
        if (brackt && (stp <= stmin || stp >= stmax || stmax - stmin <= xtol * stmax)) stp = stx;
    }
    return false;
}

// networkx.kamada_kawai_layout: the stress energy, from the circular layout, minimised like scipy's L-BFGS-B without bounds
std::vector<Vec3> kamada_kawai_layout(const LayoutInput& in) {
    size_t n = in.names.size();
    const bool solid = cfg_3d(*in.cfg);
    std::vector<Vec3> pos = circular_layout(n, 1);
    if (n == 0) return pos;
    if (solid) { Pcg64 rng(0); for (auto& p : pos) { p.x = rng.random(); p.y = rng.random(); p.z = rng.random(); } }  // (random in networkx)
    if (cfg_has(*in.cfg, "pos"))
        for (auto& [name, p] : cfg_dict(in.cfg->layout_config.at("pos"))) for (size_t i = 0; i < n; ++i) if (same_name(name, in.names[i])) pos[i] = cfg_point(p);
    std::vector<std::vector<double>> dist(n, std::vector<double>(n, 1e6));
    if (cfg_has(*in.cfg, "dist")) {  // the wanted distances {1: {2: 1}}; a pair that is not in it stays at 1e6
        for (auto& [a, row] : cfg_dict(in.cfg->layout_config.at("dist")))
            for (auto& [b, d] : cfg_dict(row))
                for (size_t i = 0; i < n; ++i) for (size_t j = 0; j < n; ++j) if (same_name(a, in.names[i]) && same_name(b, in.names[j])) dist[i][j] = std::atof(d.c_str());
    } else {
        std::vector<std::vector<size_t>> adj(n);
        for (auto& e : in.edges) { adj[e.first].push_back(e.second); if (!in.directed) adj[e.second].push_back(e.first); }
        for (size_t s = 0; s < n; ++s) {
            std::deque<size_t> q{s};
            dist[s][s] = 0;
            while (!q.empty()) {
                size_t u = q.front(); q.pop_front();
                for (size_t v : adj[u]) if (dist[s][v] > 5e5) { dist[s][v] = dist[s][u] + 1; q.push_back(v); }
            }
        }
    }
    std::vector<std::vector<double>> inv(n, std::vector<double>(n));
    for (size_t i = 0; i < n; ++i) for (size_t j = 0; j < n; ++j) inv[i][j] = 1.0 / (dist[i][j] + (i == j ? 1e-3 : 0.0));
    const double meanweight = 1e-3;
    const size_t dim = solid ? 3 : 2;
    using Numbers = std::vector<double>;
    auto cost = [&](const Numbers& x, Numbers& grad) {
        double c = 0;
        grad.assign(dim * n, 0.0);
        for (size_t i = 0; i < n; ++i)
            for (size_t j = 0; j < n; ++j) {
                if (i == j) continue;
                double delta[3] = {0, 0, 0}, sq = 0;
                for (size_t a = 0; a < dim; ++a) { delta[a] = x[dim * i + a] - x[dim * j + a]; sq += delta[a] * delta[a]; }
                double sep = std::sqrt(sq), off = sep * inv[i][j] - 1.0;
                c += 0.5 * off * off;
                if (sep == 0) continue;
                double f = inv[i][j] * off / sep;
                for (size_t a = 0; a < dim; ++a) { grad[dim * i + a] += delta[a] * f; grad[dim * j + a] -= delta[a] * f; }
            }
        for (size_t a = 0; a < dim; ++a) {
            double sum = 0;
            for (size_t i = 0; i < n; ++i) sum += x[dim * i + a];
            c += 0.5 * meanweight * sum * sum;
            for (size_t i = 0; i < n; ++i) grad[dim * i + a] += meanweight * sum;
        }
        return c;
    };
    Numbers x(dim * n), g;
    for (size_t i = 0; i < n; ++i) { x[dim * i] = pos[i].x; x[dim * i + 1] = pos[i].y; if (solid) x[dim * i + 2] = pos[i].z; }
    double f = cost(x, g);
    std::vector<Numbers> S, Y;  // the last ten steps and changes of the gradient
    auto dotp = [](const Numbers& a, const Numbers& b) { double s = 0; for (size_t i = 0; i < a.size(); ++i) s += a[i] * b[i]; return s; };
    auto largest = [](const Numbers& a) { double m = 0; for (double v : a) m = std::max(m, std::abs(v)); return m; };
    const double eps = 2.220446049250313e-16, ftol = 2.2204460492503131e-9;
    for (int iter = 0; iter < 15000 && largest(g) > 1e-5; ++iter) {
        Numbers d = g, alpha(S.size());  // two-loop recursion
        for (size_t i = S.size(); i-- > 0;) {
            alpha[i] = dotp(S[i], d) / dotp(Y[i], S[i]);
            for (size_t k = 0; k < d.size(); ++k) d[k] -= alpha[i] * Y[i][k];
        }
        if (!S.empty()) { double gamma = dotp(S.back(), Y.back()) / dotp(Y.back(), Y.back()); for (double& v : d) v *= gamma; }
        for (size_t i = 0; i < S.size(); ++i) {
            double beta = dotp(Y[i], d) / dotp(Y[i], S[i]);
            for (size_t k = 0; k < d.size(); ++k) d[k] += S[i][k] * (alpha[i] - beta);
        }
        for (double& v : d) v = -v;
        const double slope = dotp(g, d);
        double step = iter == 0 ? std::min(1.0 / std::sqrt(dotp(d, d)), 1e10) : 1.0, fn = f, gd = slope;
        Numbers xn = x, gn = g;
        bool found = slope < 0 && more_thuente(f, slope, step, 1e10, [&](double t, double& at) {
            for (size_t k = 0; k < x.size(); ++k) xn[k] = x[k] + t * d[k];
            fn = cost(xn, gn);
            at = gd = dotp(gn, d);
            return fn;
        });
        if (!found) {  // begin again with the steepest descent, or give up when it was that
            if (S.empty()) break;
            S.clear(); Y.clear();
            continue;
        }
        Numbers s(x.size()), y(x.size());
        for (size_t k = 0; k < x.size(); ++k) { s[k] = step * d[k]; y[k] = gn[k] - g[k]; }
        const double drop = f - fn, most = std::max({std::abs(f), std::abs(fn), 1.0});
        x = xn; g = gn; f = fn;
        if (largest(g) <= 1e-5 || drop <= ftol * most) break;
        if ((gd - slope) * step > eps * -slope * step) {
            S.push_back(s); Y.push_back(y);
            if (S.size() > 10) { S.erase(S.begin()); Y.erase(Y.begin()); }
        }
    }
    for (size_t i = 0; i < n; ++i) pos[i] = Vec3{x[dim * i], x[dim * i + 1], solid ? x[dim * i + 2] : 0};
    rescale_layout(pos, in.scale);
    return pos;
}

// Manim's _tree_layout (SageMath's tree layout)
std::vector<Vec3> tree_layout(const LayoutInput& in) {
    const GraphConfig& c = *in.cfg;
    size_t n = in.names.size();
    if (!c.has_root_vertex) throw std::runtime_error("Graph: the tree layout requires the root_vertex parameter");
    size_t root = 0;
    while (root < n && !same_name(in.names[root], c.root_vertex)) ++root;
    if (root == n) throw std::runtime_error("Graph: the root_vertex " + c.root_vertex + " is not a vertex of the graph");
    // T.neighbors(v): in the order the edges were added; the successors of a DiGraph
    std::vector<std::vector<size_t>> nb(n);
    std::set<std::pair<size_t, size_t>> seen;
    size_t edge_count = 0;
    for (auto& e : in.edges) {
        auto key = in.directed ? e : std::make_pair(std::min(e.first, e.second), std::max(e.first, e.second));
        if (!seen.insert(key).second) continue;
        ++edge_count;
        nb[e.first].push_back(e.second);
        if (!in.directed && e.first != e.second) nb[e.second].push_back(e.first);
    }
    {   // nx.is_tree: n - 1 edges and connected (weakly)
        std::vector<std::vector<size_t>> und(n);
        for (auto& e : in.edges) { und[e.first].push_back(e.second); und[e.second].push_back(e.first); }
        std::vector<bool> vis(n, false);
        std::vector<size_t> stack{0};
        vis[0] = true;
        size_t count = 0;
        while (!stack.empty()) { size_t u = stack.back(); stack.pop_back(); ++count; for (size_t v : und[u]) if (!vis[v]) { vis[v] = true; stack.push_back(v); } }
        if (n == 0 || edge_count != n - 1 || count != n) throw std::runtime_error("Graph: the tree layout must be used with trees");
    }
    std::map<size_t, std::vector<size_t>> children;
    children[root] = nb[root];
    std::vector<std::vector<size_t>> stack{children[root]};
    std::vector<size_t> stick{root};
    std::map<size_t, size_t> parent;
    for (size_t ch : children[root]) parent[ch] = root;
    std::map<size_t, std::pair<double, int>> pos;
    std::vector<double> obstruction(n, 0.0);
    int o = (c.layout_config.count("orientation") && unquote(c.layout_config.at("orientation")) != "down") ? 1 : -1;
    auto at = [&](int y) -> double& { return obstruction[(size_t)(y < 0 ? y + (int)n : y)]; };  // Python's negative index
    std::function<void(size_t, double)> slide = [&](size_t v, double dx) {
        std::vector<size_t> level{v};
        while (!level.empty()) {
            std::vector<size_t> next;
            for (size_t u : level) {
                auto& pr = pos[u];
                pr.first += dx;
                at(pr.second) = std::max(pr.first + 1, at(pr.second));
                for (size_t ch : children[u]) next.push_back(ch);
            }
            level = next;
        }
    };
    while (!stack.empty()) {
        if (stack.back().empty()) {
            size_t p = stick.back();
            stick.pop_back();
            stack.pop_back();
            auto cp = children[p];
            int y = o * (int)stack.size();
            double x;
            if (cp.empty()) { x = at(y); pos[p] = {x, y}; }
            else {
                x = 0;
                for (size_t ch : cp) x += pos[ch].first;
                x /= (double)cp.size();
                pos[p] = {x, y};
                double ox = at(y);
                if (x < ox) { slide(p, ox - x); x = ox; }
            }
            at(y) = x + 1;
            continue;
        }
        size_t t = stack.back().back();
        stack.back().pop_back();
        size_t pt = parent[t];
        std::vector<size_t> ct;
        for (size_t u : nb[t]) if (u != pt) ct.push_back(u);
        for (size_t ch : ct) parent[ch] = t;
        children[t] = ct;
        stack.push_back(ct);
        stick.push_back(t);
    }
    double x_min = 1e300, x_max = -1e300, y_min = 1e300, y_max = -1e300;
    for (auto& [v, p] : pos) { x_min = std::min(x_min, p.first); x_max = std::max(x_max, p.first); y_min = std::min(y_min, (double)p.second); y_max = std::max(y_max, (double)p.second); }
    Vec3 center{(x_min + x_max) / 2, (y_min + y_max) / 2, 0};
    double height = y_max - y_min, width = x_max - x_min;
    double sfx = 1, sfy = 1;
    if (cfg_has(c, "vertex_spacing")) {
        auto sp = list_items(c.layout_config.at("vertex_spacing"));
        if (sp.size() >= 2) { sfx = std::atof(sp[0].c_str()); sfy = std::atof(sp[1].c_str()); }
    } else if (c.layout_scale_pair.size() >= 2) {  // scale=(3, 2): each direction to its own size (None, nan here: as it is)
        double s0 = c.layout_scale_pair[0], s1 = c.layout_scale_pair[1];
        sfx = !std::isnan(s0) && width > 0 ? 2 * s0 / width : 1;
        sfy = !std::isnan(s1) && height > 0 ? 2 * s1 / height : 1;
    } else if (width > 0 || height > 0) sfx = sfy = 2 * in.scale / std::max(width, height);
    std::vector<Vec3> out(n);
    for (auto& [v, p] : pos) out[v] = Vec3{(p.first - center.x) * sfx, (p.second - center.y) * sfy, 0};
    return out;
}
// ---- networkx.planar_layout: the left-right planarity test (check_planarity), the combinatorial embedding and
// combinatorial_embedding_to_pos (Chrobak-Payne), ported line by line so that the positions are the same as networkx'.
// CPython's set of ints is imitated where networkx depends on its order (set.pop() of the canonical ordering, the first
// element of a component).
struct PySet {
    struct Entry { int64_t hash = 0; int key = -1; int state = 0; };  // state 0: empty, 1: active, 2: dummy
    std::vector<Entry> table = std::vector<Entry>(8);
    size_t fill = 0, used = 0, finger = 0;
    const std::vector<int64_t>* hashes = nullptr;
    explicit PySet(const std::vector<int64_t>* h) : hashes(h) {}
    int64_t hash_of(int k) const { return (*hashes)[(size_t)k]; }
    void resize(size_t minused) {
        size_t newsize = 8;
        while (newsize <= minused) newsize <<= 1;
        std::vector<Entry> old = std::move(table);
        table.assign(newsize, Entry());
        size_t mask = newsize - 1;
        for (auto& e : old) {
            if (e.state != 1) continue;
            size_t i = (size_t)e.hash & mask, perturb = (size_t)e.hash;
            for (;;) {
                size_t probes = (i + 9 <= mask) ? 9 : 0;
                bool done = false;
                for (size_t j = i; j <= i + probes; ++j) if (table[j].state == 0) { table[j] = e; done = true; break; }
                if (done) break;
                perturb >>= 5;
                i = (i * 5 + 1 + perturb) & mask;
            }
        }
        fill = used;
    }
    void add(int key) {
        int64_t hash = hash_of(key);
        size_t mask = table.size() - 1, i = (size_t)hash & mask, perturb = (size_t)hash;
        long freeslot = -1;
        for (;;) {
            size_t probes = (i + 9 <= mask) ? 9 : 0;
            for (size_t j = i; j <= i + probes; ++j) {
                Entry& e = table[j];
                if (e.state == 0) {
                    if (freeslot >= 0) { Entry& f = table[(size_t)freeslot]; f.key = key; f.hash = hash; f.state = 1; ++used; return; }
                    e.key = key; e.hash = hash; e.state = 1; ++fill; ++used;
                    if (fill * 5 >= mask * 3) resize(used > 50000 ? used * 2 : used * 4);
                    return;
                }
                if (e.state == 1 && e.hash == hash && e.key == key) return;
                if (e.state == 2) freeslot = (long)j;  // the last removed entry on the way, as in CPython, not the first
            }
            perturb >>= 5;
            i = (i * 5 + 1 + perturb) & mask;
        }
    }
    void discard(int key) {
        int64_t hash = hash_of(key);
        size_t mask = table.size() - 1, i = (size_t)hash & mask, perturb = (size_t)hash;
        for (;;) {
            size_t probes = (i + 9 <= mask) ? 9 : 0;
            for (size_t j = i; j <= i + probes; ++j) {
                Entry& e = table[j];
                if (e.state == 0) return;
                if (e.state == 1 && e.hash == hash && e.key == key) { e.state = 2; e.hash = -1; --used; return; }
            }
            perturb >>= 5;
            i = (i * 5 + 1 + perturb) & mask;
        }
    }
    int pop() {
        if (used == 0) throw std::runtime_error("planar layout: pop from an empty set");
        size_t mask = table.size() - 1, at = finger & mask;
        while (table[at].state != 1) { ++at; if (at > mask) at = 0; }
        int key = table[at].key;
        table[at].state = 2; table[at].hash = -1; --used;
        finger = at + 1;
        return key;
    }
    int first() const { for (auto& e : table) if (e.state == 1) return e.key; return -1; }
};

// The order Python goes through set(items) in. Only for whole numbers: the hash of a string is another one at every run
// of Python, so those keep the order they were added in.
std::vector<size_t> python_set_order(const std::vector<std::string>& names, const std::vector<size_t>& items) {
    std::vector<int64_t> hashes(names.size(), 0);
    for (size_t k : items) {
        char* end = nullptr;
        const long long v = std::strtoll(names[k].c_str(), &end, 10);
        if (names[k].empty() || *end) return items;
        hashes[k] = v == -1 ? -2 : (int64_t)v;
    }
    PySet set(&hashes);
    for (size_t k : items) set.add((int)k);
    std::vector<size_t> out;
    for (auto& e : set.table) if (e.state == 1) out.push_back((size_t)e.key);
    return out;
}

struct PlanarEmbedding {
    struct Half { int cw = -1, ccw = -1; };
    std::vector<std::vector<int>> keys;        // the successors of every node, in the order of networkx' dict
    std::vector<std::map<int, Half>> half;
    explicit PlanarEmbedding(size_t n = 0) : keys(n), half(n) {}
    size_t size() const { return keys.size(); }
    bool has_edge(int v, int w) const { return half[(size_t)v].count(w) != 0; }
    int leftmost(int v) const { return keys[(size_t)v].empty() ? -1 : keys[(size_t)v].back(); }
    int cw(int v, int w) const { return half[(size_t)v].at(w).cw; }
    int ccw(int v, int w) const { return half[(size_t)v].at(w).ccw; }
    void raw_add(int s, int e, int cw_, int ccw_) {
        auto& h = half[(size_t)s];
        if (!h.count(e)) keys[(size_t)s].push_back(e);
        h[e].cw = cw_; h[e].ccw = ccw_;
    }
    void add_half_edge(int s, int e, int cw_ = -1, int ccw_ = -1) {
        auto& succ = half[(size_t)s];
        if (!succ.empty()) {
            int left = leftmost(s);
            bool move = true;
            if (cw_ >= 0) {
                if (!succ.count(cw_)) throw std::runtime_error("planar layout: invalid clockwise reference node");
                if (ccw_ >= 0) throw std::runtime_error("planar layout: only one of cw/ccw can be specified");
                int ref_ccw = succ[cw_].ccw;
                raw_add(s, e, cw_, ref_ccw);
                succ[ref_ccw].cw = e;
                succ[cw_].ccw = e;
                move = cw_ != left;
            } else if (ccw_ >= 0) {
                if (!succ.count(ccw_)) throw std::runtime_error("planar layout: invalid counterclockwise reference node");
                int ref_cw = succ[ccw_].cw;
                raw_add(s, e, ref_cw, ccw_);
                succ[ref_cw].ccw = e;
                succ[ccw_].cw = e;
            } else throw std::runtime_error("planar layout: node already has out-half-edges, a reference node is required");
            if (move) {  // succs[leftmost] = succs.pop(leftmost): the leftmost neighbour is kept as the last key
                auto& k = keys[(size_t)s];
                k.erase(std::find(k.begin(), k.end(), left));
                k.push_back(left);
            }
        } else {
            if (cw_ >= 0 || ccw_ >= 0) throw std::runtime_error("planar layout: invalid reference node");
            raw_add(s, e, e, e);
        }
    }
    void add_half_edge_first(int s, int e) { add_half_edge(s, e, leftmost(s)); }
    void connect_components(int v, int w) {
        add_half_edge(v, w, leftmost(v));
        add_half_edge(w, v, leftmost(w));
    }
    // neighbors_cw_order is a generator: it reads the structure again at every step, the body may add half-edges
    template <class F> void for_neighbors_cw(int v, F body) const {
        if (half[(size_t)v].empty()) return;
        int start = leftmost(v);
        body(start);
        int cur = cw(v, start);
        while (start != cur) { body(cur); cur = cw(v, cur); }
    }
    std::vector<int> neighbors_cw_order(int v) const {
        std::vector<int> out;
        for_neighbors_cw(v, [&](int w) { out.push_back(w); });
        return out;
    }
    std::pair<int, int> next_face_half_edge(int v, int w) const { return {w, ccw(w, v)}; }
};

struct LRPlanarity {
    using Edge = std::pair<int, int>;
    static constexpr int NIL = -1;
    struct Interval {
        Edge low{NIL, NIL}, high{NIL, NIL};
        bool empty() const { return low.first == NIL && high.first == NIL; }
    };
    using IntervalP = std::shared_ptr<Interval>;
    struct ConflictPair {
        IntervalP left, right;
        ConflictPair(IntervalP l, IntervalP r) : left(std::move(l)), right(std::move(r)) {}
    };
    using PairP = std::shared_ptr<ConflictPair>;

    size_t n;
    std::vector<std::vector<int>> adjs;  // the undirected copy of G, neighbours in networkx' insertion order
    size_t size_edges = 0;
    std::vector<int> roots;
    std::vector<int> height;  // -1: None
    std::map<Edge, int> lowpt, lowpt2, nesting_depth;
    std::map<int, Edge> parent_edge;
    std::set<Edge> dg_edges;
    std::vector<std::vector<int>> dg_succ;
    std::vector<std::vector<int>> ordered_adjs;
    std::map<Edge, Edge> ref;
    std::map<Edge, int> side;
    std::vector<PairP> S;
    std::map<Edge, PairP> stack_bottom;
    std::map<Edge, Edge> lowpt_edge;
    std::map<int, int> left_ref, right_ref;
    PlanarEmbedding embedding;
    IntervalP default_interval = std::make_shared<Interval>();  // ConflictPair(left=Interval(), right=Interval()): one shared object, as in Python

    PairP new_pair() { return std::make_shared<ConflictPair>(default_interval, default_interval); }
    Edge pe(int v) const { auto it = parent_edge.find(v); return it == parent_edge.end() ? Edge{NIL, NIL} : it->second; }
    static bool is_none(const Edge& e) { return e.first == NIL; }
    int low_of(const Edge& e) const { auto it = lowpt.find(e); if (it == lowpt.end()) throw std::runtime_error("planar layout: lowpt of a missing edge"); return it->second; }
    Edge get_ref(const Edge& e) const { auto it = ref.find(e); return it == ref.end() ? Edge{NIL, NIL} : it->second; }
    int get_side(const Edge& e) { auto it = side.find(e); return it == side.end() ? 1 : it->second; }
    PairP top() const { return S.empty() ? nullptr : S.back(); }

    // g_adj: the neighbours of every node as networkx' G[v] lists them (for a directed graph the successors)
    LRPlanarity(const std::vector<std::vector<int>>& g_adj, bool directed) : n(g_adj.size()), embedding(g_adj.size()) {
        // self.G = nx.Graph(); G.add_edges_from(G.edges without self loops): the edges in the order of G.edges
        adjs.assign(n, {});
        auto add = [&](int u, int v) {
            if (std::find(adjs[(size_t)u].begin(), adjs[(size_t)u].end(), v) != adjs[(size_t)u].end()) return;
            adjs[(size_t)u].push_back(v);
            adjs[(size_t)v].push_back(u);
            ++size_edges;
        };
        std::set<int> seen;
        for (size_t u = 0; u < n; ++u) {
            for (int v : g_adj[u]) {
                if (!directed && seen.count(v)) continue;  // Graph.edges: every edge once
                if ((int)u != v) add((int)u, v);
            }
            seen.insert((int)u);
        }
        height.assign(n, -1);
        dg_succ.assign(n, {});
        ordered_adjs.assign(n, {});
    }

    void dfs_orientation(int root) {
        std::vector<int> stack{root};
        std::map<int, size_t> ind;
        std::set<Edge> skip_init;
        while (!stack.empty()) {
            int v = stack.back();
            stack.pop_back();
            Edge e = pe(v);
            size_t start = ind[v];
            for (size_t k = start; k < adjs[(size_t)v].size(); ++k) {
                int w = adjs[(size_t)v][k];
                Edge vw{v, w};
                if (!skip_init.count(vw)) {
                    if (dg_edges.count(vw) || dg_edges.count({w, v})) { ++ind[v]; continue; }
                    dg_edges.insert(vw);
                    dg_succ[(size_t)v].push_back(w);
                    lowpt[vw] = height[(size_t)v];
                    lowpt2[vw] = height[(size_t)v];
                    if (height[(size_t)w] < 0) {  // tree edge
                        parent_edge[w] = vw;
                        height[(size_t)w] = height[(size_t)v] + 1;
                        stack.push_back(v);
                        stack.push_back(w);
                        skip_init.insert(vw);
                        break;
                    } else lowpt[vw] = height[(size_t)w];  // back edge
                }
                nesting_depth[vw] = 2 * lowpt[vw];
                if (lowpt2[vw] < height[(size_t)v]) nesting_depth[vw] += 1;  // chordal
                if (!is_none(e)) {
                    if (lowpt[vw] < lowpt[e]) { lowpt2[e] = std::min(lowpt[e], lowpt2[vw]); lowpt[e] = lowpt[vw]; }
                    else if (lowpt[vw] > lowpt[e]) lowpt2[e] = std::min(lowpt2[e], lowpt[vw]);
                    else lowpt2[e] = std::min(lowpt2[e], lowpt2[vw]);
                }
                ++ind[v];
            }
        }
    }

    bool conflicting(const Interval& i, const Edge& b) const { return !i.empty() && low_of(i.high) > low_of(b); }
    int lowest(const ConflictPair& p) const {
        if (p.left->empty()) return low_of(p.right->low);
        if (p.right->empty()) return low_of(p.left->low);
        return std::min(low_of(p.left->low), low_of(p.right->low));
    }

    bool add_constraints(const Edge& ei, const Edge& e) {
        PairP P = new_pair();
        for (;;) {  // merge return edges of e_i into P.right
            PairP Q = S.back();
            S.pop_back();
            if (!Q->left->empty()) std::swap(Q->left, Q->right);
            if (!Q->left->empty()) return false;  // not planar
            if (low_of(Q->right->low) > low_of(e)) {
                if (P->right->empty()) P->right = std::make_shared<Interval>(*Q->right);
                else ref[P->right->low] = Q->right->high;
                P->right->low = Q->right->low;
            } else ref[Q->right->low] = lowpt_edge[e];
            if (top() == stack_bottom[ei]) break;
        }
        while (conflicting(*top()->left, ei) || conflicting(*top()->right, ei)) {  // merge conflicting return edges of e_1..e_i-1 into P.left
            PairP Q = S.back();
            S.pop_back();
            if (conflicting(*Q->right, ei)) std::swap(Q->left, Q->right);
            if (conflicting(*Q->right, ei)) return false;  // not planar
            ref[P->right->low] = Q->right->high;
            if (!is_none(Q->right->low)) P->right->low = Q->right->low;
            if (P->left->empty()) P->left = std::make_shared<Interval>(*Q->left);
            else ref[P->left->low] = Q->left->high;
            P->left->low = Q->left->low;
        }
        if (!(P->left->empty() && P->right->empty())) S.push_back(P);
        return true;
    }

    void remove_back_edges(const Edge& e) {
        int u = e.first;
        while (!S.empty() && lowest(*top()) == height[(size_t)u]) {  // drop entire conflict pairs
            PairP P = S.back();
            S.pop_back();
            if (!is_none(P->left->low)) side[P->left->low] = -1;
        }
        if (!S.empty()) {  // one more conflict pair to consider
            PairP P = S.back();
            S.pop_back();
            while (!is_none(P->left->high) && P->left->high.second == u) P->left->high = get_ref(P->left->high);
            if (is_none(P->left->high) && !is_none(P->left->low)) {  // just emptied
                ref[P->left->low] = P->right->low;
                side[P->left->low] = -1;
                P->left->low = Edge{NIL, NIL};
            }
            while (!is_none(P->right->high) && P->right->high.second == u) P->right->high = get_ref(P->right->high);
            if (is_none(P->right->high) && !is_none(P->right->low)) {
                ref[P->right->low] = P->left->low;
                side[P->right->low] = -1;
                P->right->low = Edge{NIL, NIL};
            }
            S.push_back(P);
        }
        if (low_of(e) < height[(size_t)u]) {  // e has a return edge: the side of e is the side of a highest return edge
            Edge hl = top()->left->high, hr = top()->right->high;
            if (!is_none(hl) && (is_none(hr) || low_of(hl) > low_of(hr))) ref[e] = hl;
            else ref[e] = hr;
        }
    }

    bool dfs_testing(int root) {
        std::vector<int> stack{root};
        std::map<int, size_t> ind;
        std::set<Edge> skip_init;
        while (!stack.empty()) {
            int v = stack.back();
            stack.pop_back();
            Edge e = pe(v);
            bool skip_final = false;
            size_t start = ind[v];
            for (size_t k = start; k < ordered_adjs[(size_t)v].size(); ++k) {
                int w = ordered_adjs[(size_t)v][k];
                Edge ei{v, w};
                if (!skip_init.count(ei)) {
                    stack_bottom[ei] = top();
                    if (ei == pe(w)) {  // tree edge
                        stack.push_back(v);
                        stack.push_back(w);
                        skip_init.insert(ei);
                        skip_final = true;
                        break;
                    }
                    lowpt_edge[ei] = ei;  // back edge
                    auto right = std::make_shared<Interval>();
                    right->low = right->high = ei;
                    S.push_back(std::make_shared<ConflictPair>(default_interval, right));
                }
                if (low_of(ei) < height[(size_t)v]) {  // integrate new return edges
                    if (w == ordered_adjs[(size_t)v][0]) lowpt_edge[e] = lowpt_edge[ei];
                    else if (!add_constraints(ei, e)) return false;
                }
                ++ind[v];
            }
            if (!skip_final && !is_none(e)) remove_back_edges(e);
        }
        return true;
    }

    int sign(const Edge& e0) {
        std::vector<Edge> stack{e0};
        std::map<Edge, Edge> old_ref;
        Edge e = e0;
        while (!stack.empty()) {
            e = stack.back();
            stack.pop_back();
            Edge r = get_ref(e);
            if (!is_none(r)) {
                stack.push_back(e);
                stack.push_back(r);
                old_ref[e] = r;
                ref[e] = Edge{NIL, NIL};
            } else {
                Edge o = old_ref.count(e) ? old_ref[e] : Edge{NIL, NIL};
                side[e] = get_side(e) * get_side(o);
            }
        }
        return get_side(e);
    }

    void dfs_embedding(int root) {
        std::vector<int> stack{root};
        std::map<int, size_t> ind;
        while (!stack.empty()) {
            int v = stack.back();
            stack.pop_back();
            size_t start = ind[v];
            for (size_t k = start; k < ordered_adjs[(size_t)v].size(); ++k) {
                int w = ordered_adjs[(size_t)v][k];
                ++ind[v];
                Edge ei{v, w};
                if (ei == pe(w)) {  // tree edge
                    embedding.add_half_edge_first(w, v);
                    left_ref[v] = w;
                    right_ref[v] = w;
                    stack.push_back(v);
                    stack.push_back(w);
                    break;
                }
                if (get_side(ei) == 1) embedding.add_half_edge(w, v, -1, right_ref.at(w));  // back edge
                else {
                    embedding.add_half_edge(w, v, left_ref.at(w), -1);
                    left_ref[w] = v;
                }
            }
        }
    }

    // false: not planar
    bool run() {
        if (n > 2 && size_edges > 3 * n - 6) return false;
        for (size_t v = 0; v < n; ++v)
            if (height[v] < 0) {
                height[v] = 0;
                roots.push_back((int)v);
                dfs_orientation((int)v);
            }
        auto sorted_adjs = [&](int v) {
            std::vector<int> s = dg_succ[(size_t)v];
            std::stable_sort(s.begin(), s.end(), [&](int a, int b) { return nesting_depth[{v, a}] < nesting_depth[{v, b}]; });
            return s;
        };
        for (size_t v = 0; v < n; ++v) ordered_adjs[v] = sorted_adjs((int)v);
        for (int r : roots) if (!dfs_testing(r)) return false;
        for (size_t u = 0; u < n; ++u)
            for (int v : dg_succ[u]) { Edge e{(int)u, v}; nesting_depth[e] = sign(e) * nesting_depth[e]; }
        for (size_t v = 0; v < n; ++v) {
            ordered_adjs[v] = sorted_adjs((int)v);
            int previous = -1;
            for (int w : ordered_adjs[v]) { embedding.add_half_edge((int)v, w, -1, previous); previous = w; }
        }
        for (int r : roots) dfs_embedding(r);
        return true;
    }
};

// nx.combinatorial_embedding_to_pos(embedding) with fully_triangulate=False
std::vector<std::pair<long, long>> combinatorial_embedding_to_pos(PlanarEmbedding embedding, const std::vector<int64_t>& hashes) {
    using P = std::pair<int, int>;
    size_t N = embedding.size();
    std::vector<std::pair<long, long>> pos(N);
    if (N < 4) {
        static const std::pair<long, long> defaults[3] = {{0, 0}, {2, 0}, {1, 1}};
        for (size_t i = 0; i < N; ++i) pos[i] = defaults[i];
        return pos;
    }
    // ---- triangulate_embedding
    {
        // 1. one component: connected_components(), the first element of every component set
        std::vector<int> component_nodes;
        std::vector<bool> seen_all(N, false);
        for (size_t v = 0; v < N; ++v) {
            if (seen_all[v]) continue;
            PySet seen(&hashes);
            seen.add((int)v);
            std::set<int> in_seen{(int)v};
            std::vector<int> next_level{(int)v};
            while (!next_level.empty()) {
                std::vector<int> this_level = std::move(next_level);
                next_level.clear();
                bool full = false;
                for (int u : this_level) {
                    for (int w : embedding.keys[(size_t)u])
                        if (!in_seen.count(w)) { seen.add(w); in_seen.insert(w); next_level.push_back(w); }
                    if (in_seen.size() == N) { full = true; break; }
                }
                if (full) break;
            }
            for (int w : in_seen) seen_all[(size_t)w] = true;
            component_nodes.push_back(seen.first());
        }
        for (size_t i = 0; i + 1 < component_nodes.size(); ++i) embedding.connect_components(component_nodes[i], component_nodes[i + 1]);
    }
    // 2. faces, 2-connectedness, the outer face (the face with the most nodes)
    std::vector<int> outer_face;
    std::vector<std::vector<int>> face_list;
    size_t outer_index = (size_t)-1;
    {
        std::set<P> edges_visited;
        auto make_bi_connected = [&](int starting_node, int outgoing_node) {
            std::vector<int> face_list_;
            if (edges_visited.count({starting_node, outgoing_node})) return face_list_;
            edges_visited.insert({starting_node, outgoing_node});
            int v1 = starting_node, v2 = outgoing_node;
            face_list_.push_back(starting_node);
            std::set<int> face_set{starting_node};
            int v3 = embedding.next_face_half_edge(v1, v2).second;
            while (v2 != starting_node || v3 != outgoing_node) {
                if (v1 == v2) throw std::runtime_error("planar layout: invalid half-edge");
                if (face_set.count(v2)) {  // v2 encountered twice: an edge makes the face 2-connected
                    embedding.add_half_edge(v1, v3, -1, v2);
                    embedding.add_half_edge(v3, v1, v2, -1);
                    edges_visited.insert({v2, v3});
                    edges_visited.insert({v3, v1});
                    v2 = v1;
                } else {
                    face_set.insert(v2);
                    face_list_.push_back(v2);
                }
                v1 = v2;
                auto nx = embedding.next_face_half_edge(v2, v3);
                v2 = nx.first; v3 = nx.second;
                edges_visited.insert({v1, v2});
            }
            return face_list_;
        };
        for (size_t v = 0; v < N; ++v)
            embedding.for_neighbors_cw((int)v, [&](int w) {
                auto face = make_bi_connected((int)v, w);
                if (!face.empty()) {
                    face_list.push_back(face);
                    if (face.size() > outer_face.size()) { outer_face = face; outer_index = face_list.size() - 1; }
                }
            });
    }
    // 3. triangulate the internal faces
    for (size_t fi = 0; fi < face_list.size(); ++fi) {
        if (fi == outer_index) continue;
        int v1 = face_list[fi][0], v2 = face_list[fi][1];
        int v3 = embedding.next_face_half_edge(v1, v2).second;
        int v4 = embedding.next_face_half_edge(v2, v3).second;
        if (v1 == v2 || v1 == v3) continue;
        while (v1 != v4) {
            if (embedding.has_edge(v1, v3)) { v1 = v2; v2 = v3; v3 = v4; }
            else {
                embedding.add_half_edge(v1, v3, -1, v2);
                embedding.add_half_edge(v3, v1, v2, -1);
                v2 = v3; v3 = v4;
            }
            v4 = embedding.next_face_half_edge(v2, v3).second;
        }
    }
    // ---- get_canonical_ordering
    std::vector<std::pair<int, std::vector<int>>> node_list(N);
    {
        int v1 = outer_face[0], v2 = outer_face[1];
        std::map<int, int> chords;
        std::set<int> marked;
        PySet ready(&hashes);
        for (int v : outer_face) ready.add(v);
        std::map<int, int> ccw_nbr, cw_nbr;
        int prev = v2;
        for (size_t idx = 2; idx < outer_face.size(); ++idx) { ccw_nbr[prev] = outer_face[idx]; prev = outer_face[idx]; }
        ccw_nbr[prev] = v1;
        prev = v1;
        for (size_t idx = outer_face.size() - 1; idx > 0; --idx) { cw_nbr[prev] = outer_face[idx]; prev = outer_face[idx]; }
        auto is_outer_face_nbr = [&](int x, int y) {
            if (!ccw_nbr.count(x)) return cw_nbr.at(x) == y;
            if (!cw_nbr.count(x)) return ccw_nbr.at(x) == y;
            return ccw_nbr.at(x) == y || cw_nbr.at(x) == y;
        };
        auto is_on_outer_face = [&](int x) { return !marked.count(x) && (ccw_nbr.count(x) || x == v1); };
        for (int v : outer_face)
            for (int nbr : embedding.neighbors_cw_order(v))
                if (is_on_outer_face(nbr) && !is_outer_face_nbr(v, nbr)) { ++chords[v]; ready.discard(v); }
        node_list[0] = {v1, {}};
        node_list[1] = {v2, {}};
        ready.discard(v1);
        ready.discard(v2);
        for (size_t k = N - 1; k > 1; --k) {
            int v = ready.pop();
            marked.insert(v);
            int wp = -1, wq = -1;
            for (int nbr : embedding.neighbors_cw_order(v)) {
                if (marked.count(nbr)) continue;
                if (is_on_outer_face(nbr)) {
                    if (nbr == v1) wp = v1;
                    else if (nbr == v2) wq = v2;
                    else if (cw_nbr.at(nbr) == v) wp = nbr;
                    else wq = nbr;
                }
                if (wp >= 0 && wq >= 0) break;
            }
            if (wp < 0 || wq < 0) throw std::runtime_error("planar layout: no canonical ordering");
            std::vector<int> wp_wq{wp};
            int nbr = wp;
            while (nbr != wq) {
                int next_nbr = embedding.ccw(v, nbr);
                wp_wq.push_back(next_nbr);
                cw_nbr[nbr] = next_nbr;
                ccw_nbr[next_nbr] = nbr;
                nbr = next_nbr;
            }
            if (wp_wq.size() == 2) {  // a chord between wp and wq
                if (--chords[wp] == 0) ready.add(wp);
                if (--chords[wq] == 0) ready.add(wq);
            } else {
                std::set<int> new_face(wp_wq.begin() + 1, wp_wq.end() - 1);
                // iteration order of the python set: only the order of the ready_to_pick insertions depends on it
                std::vector<int> order;
                {
                    PySet ordered(&hashes);
                    for (size_t i = 1; i + 1 < wp_wq.size(); ++i) ordered.add(wp_wq[i]);
                    for (auto& e : ordered.table) if (e.state == 1) order.push_back(e.key);
                }
                for (int w : order) {
                    ready.add(w);
                    for (int nb : embedding.neighbors_cw_order(w))
                        if (is_on_outer_face(nb) && !is_outer_face_nbr(w, nb)) {
                            ++chords[w];
                            ready.discard(w);
                            if (!new_face.count(nb)) { ++chords[nb]; ready.discard(nb); }
                        }
                }
            }
            node_list[k] = {v, wp_wq};
        }
    }
    // ---- relative positions
    auto floor_div = [](long a, long b) { long q = a / b; if ((a % b != 0) && ((a < 0) != (b < 0))) --q; return q; };
    std::map<int, int> left_t_child, right_t_child;
    std::map<int, long> delta_x, y_coordinate;
    int v1 = node_list[0].first, v2 = node_list[1].first, v3 = node_list[2].first;
    delta_x[v1] = 0; y_coordinate[v1] = 0; right_t_child[v1] = v3; left_t_child[v1] = -1;
    delta_x[v2] = 1; y_coordinate[v2] = 0; right_t_child[v2] = -1; left_t_child[v2] = -1;
    delta_x[v3] = 1; y_coordinate[v3] = 1; right_t_child[v3] = v2; left_t_child[v3] = -1;
    for (size_t k = 3; k < node_list.size(); ++k) {
        int vk = node_list[k].first;
        const auto& cn = node_list[k].second;
        int wp = cn[0], wp1 = cn[1], wq = cn.back(), wq1 = cn[cn.size() - 2];
        bool adds_mult_tri = cn.size() > 2;
        delta_x[wp1] += 1;
        delta_x[wq] += 1;
        long delta_x_wp_wq = 0;
        for (size_t i = 1; i < cn.size(); ++i) delta_x_wp_wq += delta_x[cn[i]];
        delta_x[vk] = floor_div(-y_coordinate[wp] + delta_x_wp_wq + y_coordinate[wq], 2);
        y_coordinate[vk] = floor_div(y_coordinate[wp] + delta_x_wp_wq + y_coordinate[wq], 2);
        delta_x[wq] = delta_x_wp_wq - delta_x[vk];
        if (adds_mult_tri) delta_x[wp1] -= delta_x[vk];
        right_t_child[wp] = vk;
        right_t_child[vk] = wq;
        if (adds_mult_tri) { left_t_child[vk] = wp1; right_t_child[wq1] = -1; }
        else left_t_child[vk] = -1;
    }
    // ---- absolute positions
    std::map<int, std::pair<long, long>> absolute;
    absolute[v1] = {0, y_coordinate[v1]};
    std::vector<int> remaining{v1};
    auto set_position = [&](int parent, std::map<int, int>& tree) {
        int child = tree.at(parent);
        if (child >= 0) {
            long child_x = absolute[parent].first + delta_x[child];
            absolute[child] = {child_x, y_coordinate[child]};
            remaining.push_back(child);
        }
    };
    while (!remaining.empty()) {
        int parent = remaining.back();
        remaining.pop_back();
        set_position(parent, left_t_child);
        set_position(parent, right_t_child);
    }
    for (size_t i = 0; i < N; ++i) pos[i] = absolute.at((int)i);
    return pos;
}

// the python hash of a vertex name: an integer hashes to itself (-1 to -2), anything else is hashed like a string would be
int64_t python_hash_of(const std::string& name) {
    char* end = nullptr;
    errno = 0;
    long long v = std::strtoll(name.c_str(), &end, 10);
    if (!name.empty() && *end == 0 && errno == 0) {
        const long long M = 2305843009213693951LL;  // 2**61 - 1
        long long a = v < 0 ? -v : v;
        a %= M;
        long long h = v < 0 ? -a : a;
        return h == -1 ? -2 : h;
    }
    uint64_t h = 1469598103934665603ULL;
    for (unsigned char c : name) { h ^= c; h *= 1099511628211ULL; }
    return (int64_t)(h >> 3);
}

std::vector<Vec3> planar_layout(const LayoutInput& in) {
    size_t n = in.names.size();
    std::vector<Vec3> out(n);
    if (n == 0) return out;
    std::vector<std::vector<int>> adj(n);  // G[v]: nx adjacency (the neighbours in the order the edges were added)
    for (auto& e : in.edges) {
        auto has = [&](size_t u, size_t v) { return std::find(adj[u].begin(), adj[u].end(), (int)v) != adj[u].end(); };
        if (!has(e.first, e.second)) adj[e.first].push_back((int)e.second);
        if (!in.directed && !has(e.second, e.first)) adj[e.second].push_back((int)e.first);
    }
    LRPlanarity lr(adj, in.directed);
    if (!lr.run()) throw std::runtime_error("Graph: the layout 'planar' needs a planar graph (NetworkXException: G is not planar.)");
    std::vector<int64_t> hashes(n);
    for (size_t i = 0; i < n; ++i) hashes[i] = python_hash_of(in.names[i]);
    auto pos = combinatorial_embedding_to_pos(lr.embedding, hashes);
    for (size_t i = 0; i < n; ++i) out[i] = Vec3{(double)pos[i].first, (double)pos[i].second, 0};
    rescale_layout(out, in.scale);
    return out;
}
}  // namespace

// the submobject of a vertex / edge: the built order is the vertices, then the edges (add_vertices / add_edges append, like Manim's add)
static size_t vertex_slot_of(const GraphInfo& info, size_t i) { return info.vertex_slot.empty() ? i : info.vertex_slot[i]; }
static size_t edge_slot_of(const GraphInfo& info, size_t k) { return info.edge_slot.empty() ? info.vertices.size() + k : info.edge_slot[k]; }
static bool graph_intact(const VMobject& g, const GraphInfo& info) {
    return info.total == 0 ? g.submobjects.size() == info.vertices.size() + info.edges.size() : g.submobjects.size() == info.total;
}

MobPtr graph_item(const VMobject& g, const std::string& key) {
    auto info = g.graph_info;
    if (!info) return nullptr;
    auto parts = key_parts(key);
    size_t n = info->vertices.size();
    long vi = -1, ei = -1;
    const std::string whole = graph_key_name(key);  // (a vertex may be a tuple itself)
    for (size_t i = 0; i < n && vi < 0; ++i) if (same_name(info->vertices[i], whole)) vi = (long)i;
    if (vi < 0 && parts.size() == 2)
        for (size_t i = 0; i < info->edges.size() && ei < 0; ++i)
            if (same_name(info->edges[i].first, parts[0]) && same_name(info->edges[i].second, parts[1])) ei = (long)i;
    if (info->part == 1) {
        if (vi < 0 || g.submobjects.size() <= (size_t)vi) throw std::runtime_error("KeyError: " + trim_text(key));
        return g.submobjects[(size_t)vi];
    }
    if (info->part == 2) {
        if (ei < 0 || g.submobjects.size() <= (size_t)ei) throw std::runtime_error("KeyError: " + trim_text(key));
        return g.submobjects[(size_t)ei];
    }
    if (!graph_intact(g, *info)) throw std::runtime_error("the graph has been changed, its vertices and edges cannot be found by name");
    if (vi >= 0) return g.submobjects[vertex_slot_of(*info, (size_t)vi)];
    if (ei >= 0) return g.submobjects[edge_slot_of(*info, (size_t)ei)];
    throw std::runtime_error("Could not find " + trim_text(key) + " in vertices or edges");
}

MobPtr graph_member(const MobPtr& g, const std::string& member) {
    if (!g || !g->graph_info || g->graph_info->part != 0 || (member != "vertices" && member != "edges")) return nullptr;
    const GraphInfo& old = *g->graph_info;
    if (!graph_intact(*g, old)) return nullptr;
    auto group = VMobject::make("VGroup");
    auto info = std::make_shared<GraphInfo>(old);
    info->part = member == "vertices" ? 1 : 2;
    info->vertex_slot.clear(); info->edge_slot.clear(); info->total = 0; info->config = nullptr;
    if (member == "vertices") for (size_t i = 0; i < old.vertices.size(); ++i) group->submobjects.push_back(g->submobjects[vertex_slot_of(old, i)]);
    else for (size_t k = 0; k < old.edges.size(); ++k) group->submobjects.push_back(g->submobjects[edge_slot_of(old, k)]);
    group->graph_info = info;
    return group;
}

// Graph.update_edges / DiGraph.update_edges. (Manim reads buff and path_arc from the whole edge_config dict, which
// has none of them: the edges are straight lines between the vertices once an updater has run.)
void graph_update_edges(VMobject& g) {
    auto info = g.graph_info;
    if (!info || info->part != 0 || !graph_intact(g, *info)) return;
    size_t n = info->vertices.size();
    std::map<std::string, size_t> index;
    for (size_t i = 0; i < n; ++i) index.emplace(info->vertices[i], i);
    for (size_t k = 0; k < info->edges.size(); ++k) {
        auto a = index.find(info->edges[k].first), b = index.find(info->edges[k].second);
        if (a == index.end() || b == index.end()) continue;
        VMobject& u = *g.submobjects[vertex_slot_of(*info, a->second)];
        VMobject& v = *g.submobjects[vertex_slot_of(*info, b->second)];
        VMobject& edge = *g.submobjects[edge_slot_of(*info, k)];
        if (!info->directed) {
            edge.points = Line(u.get_center(), v.get_center())->points;
            continue;
        }
        MobPtr tip;  // pop_tips
        for (auto it = edge.submobjects.begin(); it != edge.submobjects.end(); ++it)
            if (is_arrow_tip(**it)) { tip = *it; edge.submobjects.erase(it); break; }
        Vec3 dir = (v.get_center() - u.get_center()).normalized();
        edge.points = Line(boundary_point(u, dir), boundary_point(v, -dir))->points;
        if (tip) add_tip(edge, tip, false);
    }
}

namespace {
double graph_number(const std::string& v) { return std::atof(v.c_str()); }
// keyword arguments of a Dot / Line (Manim passes them to the constructor): applied to the node itself
void graph_style(VMobject& m, const GraphKwargs& kw, const char* what) {
    for (auto& [k, v] : kw) {
        if (k == "color") m.fill_color = m.stroke_color = parse_color(v);
        else if (k == "fill_color") m.fill_color = parse_color(v);
        else if (k == "stroke_color") m.stroke_color = parse_color(v);
        else if (k == "fill_opacity") m.fill_opacity = graph_number(v);
        else if (k == "stroke_opacity") m.stroke_opacity = graph_number(v);
        else if (k == "stroke_width") m.stroke_width = graph_number(v);
        else if (k == "background_stroke_color") m.background_stroke_color = parse_color(v);
        else if (k == "background_stroke_width") m.background_stroke_width = graph_number(v);
        else if (k == "z_index") m.z_index = graph_number(v);
        else if (k == "radius" || k == "buff" || k == "path_arc" || k == "label") {}  // read by the caller
        else throw std::runtime_error(std::string("Graph: the ") + what + " option '" + k + "' is not available in the C++ engine");
    }
}
// the Dot (or LabeledDot) of a vertex, at the origin; `kw` are its vertex_config options
MobPtr graph_make_vertex(const GraphConfig& c, const std::string& name, const GraphKwargs& kw) {
    for (auto& [k, m] : c.vertex_mobjects) if (m && same_name(k, name)) return m;  // self.vertices.update(vertex_mobjects)
    bool any_labels = c.labels || !c.label_mobjects.empty() || !c.label_built.empty();
    if (!c.vertex_type.empty() && c.vertex_type != "Dot" && c.make && !(any_labels && c.vertex_type == "LabeledDot")) return c.make(c.vertex_type, kw, nullptr, nullptr);
    MobPtr label;
    auto lm = c.label_mobjects.find(name);
    for (auto& [k, m] : c.label_built) if (m && same_name(k, name)) label = m;
    if (label) {}
    else if (lm != c.label_mobjects.end()) {
        const auto& spec = lm->second;
        label = spec[0] == "Text" ? Text(spec[1]) : spec[0] == "Tex" ? Tex({spec[1]}) : MathTex({spec[1]});
        if (!spec[2].empty()) label->set_color(parse_color(spec[2]));
    } else if (c.labels) {
        label = MathTex({name}, 48, "align*", " ", {}, {}, c.label_fill_color);  // MathTex(v, color=label_fill_color)
    }
    double radius = kw.count("radius") ? graph_number(kw.at("radius")) : -1;
    MobPtr dot;
    if (any_labels && label) {
        if (radius < 0) radius = (kw.count("buff") ? graph_number(kw.at("buff")) : 0.1) + std::hypot(label->width(), label->height()) / 2;
        dot = Dot(ORIGIN, radius);
        dot->type_name = "LabeledDot";
        graph_style(*dot, kw, "vertex_config");
        label->move_to(dot->get_center());
        dot->add(label);
    } else {
        dot = radius < 0 ? Dot() : Dot(ORIGIN, radius);
        graph_style(*dot, kw, "vertex_config");
    }
    return dot;
}
// the vertex options of `name` in `c`: its own vertex_config entry stands in for the defaults, it does not add to them
const GraphKwargs& graph_vertex_kwargs(const GraphConfig& c, const std::string& name) {
    auto own = c.vertex_config.find(name);
    return own != c.vertex_config.end() ? own->second : c.default_vertex_config;
}
// one edge: a Line, or from rim to rim with a tip for an arrow
MobPtr graph_make_edge(const GraphConfig& c, const VMobject& du, const VMobject& dv, const std::pair<std::string, std::string>& name) {
    auto own = c.edge_config.find(name);
    const GraphKwargs& kw = own != c.edge_config.end() ? own->second : c.default_edge_config;
    auto own_tip = c.tip_config.find(name);
    const GraphKwargs& tkw = own_tip != c.tip_config.end() ? own_tip->second : c.default_tip_config;
    double buff = kw.count("buff") ? graph_number(kw.at("buff")) : 0, path_arc = kw.count("path_arc") ? graph_number(kw.at("path_arc")) : 0;
    Vec3 a = du.get_center(), b = dv.get_center();
    Vec3 dir = (b - a).normalized();
    bool arrow = c.directed;  // (a loop (v, v): the direction is zero, get_boundary_point gives the first point of the vertex for both ends)
    // DiGraph: from the rim of one vertex to the rim of the other (Mobject.get_boundary_point), then Line.add_tip()
    MobPtr edge;
    if (!c.edge_type.empty() && c.edge_type != "Line" && c.make) {  // edge_type(start=, end=, z_index=-1, **edge_config)
        Vec3 from = arrow ? boundary_point(du, dir) : a, to = arrow ? boundary_point(dv, -dir) : b;
        GraphKwargs with = kw;
        if (!with.count("z_index")) with["z_index"] = "-1";  // (the class decides what of it reaches its parts: the dashes of a DashedLine)
        edge = c.make(c.edge_type, with, &from, &to);
    } else {
        edge = arrow ? Line(boundary_point(du, dir), boundary_point(dv, -dir), buff, path_arc) : Line(a, b, buff, path_arc);
        graph_style(*edge, kw, "edge_config");
    }
    if (!kw.count("z_index")) edge->z_index = -1;  // only the line: the tip stays on layer 0
    if (arrow) {
        std::string shape;
        double length = -1, width = -1;
        for (auto& [k2, v] : tkw) {
            if (k2 == "tip_shape") shape = v;
            else if (k2 == "tip_length") length = graph_number(v);
            else if (k2 == "tip_width") width = graph_number(v);
            else throw std::runtime_error("Graph: the tip_config option '" + k2 + "' is not available in the C++ engine (tip_shape, tip_length, tip_width)");
        }
        add_tip(*edge, shape, length, width, false, nullptr);
    }
    return edge;
}
// _determine_graph_layout: the positions of the vertices (a dict is used as it is)
std::vector<Vec3> graph_layout(const GraphConfig& c, const std::vector<std::string>& names, const std::vector<std::pair<size_t, size_t>>& edges) {
    size_t n = names.size();
    std::vector<Vec3> pos(n);
    if (!c.positions.empty()) {
        std::vector<bool> placed(n, false);
        for (size_t i = 0; i < n; ++i)
            for (auto& [name, p] : c.positions) if (same_name(name, names[i])) { pos[i] = p; placed[i] = true; }
        for (size_t i = 0; i < n; ++i) if (!placed[i]) throw std::runtime_error("Graph: the layout has no position for the vertex " + names[i]);
        return pos;
    }
    LayoutInput in;
    in.names = names; in.edges = edges; in.directed = c.directed; in.scale = c.layout_scale; in.cfg = &c;
    const std::string& l = c.layout;
    // layout_scale=(3, 1.5): networkx' rescale_layout multiplies each column by its own factor (pos *= scale / lim); the tree
    // layout reads the tuple itself, shell and random cannot work with one (Manim raises)
    const bool pair_scale = c.layout_scale_pair.size() >= 2 && l != "tree";
    if (pair_scale && (l == "shell" || l == "random")) throw std::runtime_error("Graph: the " + l + " layout needs a number as layout_scale");
    if (pair_scale) in.scale = 1;
    if (l == "circular") pos = circular_layout(n, in.scale);
    else if (l == "shell") pos = shell_layout(in);
    else if (l == "spring") pos = spring_layout(in);
    else if (l == "spiral") pos = spiral_layout(in);
    else if (l == "random") pos = random_layout(in);
    else if (l == "partite") pos = multipartite_layout(in);
    else if (l == "tree") pos = tree_layout(in);
    else if (l == "spectral") pos = spectral_layout(in);
    else if (l == "kamada_kawai") pos = kamada_kawai_layout(in);
    else if (l == "planar") pos = planar_layout(in);
    else throw std::runtime_error("Graph: the layout '" + l + "' is not available in the C++ engine (circular, kamada_kawai, partite, planar, random, shell, spectral, spiral, spring, tree or a dict of positions)");
    if (pair_scale && !(l == "spring" && cfg_has(c, "fixed")))
        for (auto& q : pos) { q.x *= c.layout_scale_pair[0]; q.y *= c.layout_scale_pair[1]; if (c.layout_scale_pair.size() > 2) q.z *= c.layout_scale_pair[2]; }
    if (cfg_has(c, "center") && l != "tree") {  // layout_config={"center": [1, 1]}: networkx adds it after the scaling (random: before Manim's own)
        Vec3 center = cfg_point(c.layout_config.at("center"));
        const bool free = l != "spring" || !cfg_has(c, "fixed") || n <= 1;  // spring with fixed vertices stays as it is
        if (l == "spectral" && n == 2) pos[1] = center * 2;
        else if (free) for (auto& q : pos) q += l == "random" ? center * (2 * c.layout_scale) : center;
    }
    if (l == "partite" && cfg_has(c, "align") && unquote(c.layout_config.at("align")) == "horizontal") for (auto& q : pos) std::swap(q.x, q.y);  // pos[:, ::-1]
    return pos;
}
std::vector<std::pair<size_t, size_t>> graph_edge_indices(const GraphInfo& info) {
    std::vector<std::pair<size_t, size_t>> out;
    for (auto& e : info.edges) {
        size_t a = 0, b = 0;
        for (size_t i = 0; i < info.vertices.size(); ++i) { if (info.vertices[i] == e.first) a = i; if (info.vertices[i] == e.second) b = i; }
        out.push_back({a, b});
    }
    return out;
}
// the options the graph was made with, plus the ones of a later call (the call wins)
GraphKwargs merged(const GraphKwargs& base, const GraphKwargs& over) {
    GraphKwargs out = base;
    for (auto& [k, v] : over) out[k] = v;
    return out;
}
std::shared_ptr<GraphInfo> editable_info(VMobject& g, const char* what) {
    if (!g.graph_info || g.graph_info->part != 0) throw std::runtime_error(std::string(what) + " needs a Graph or DiGraph");
    if (!graph_intact(g, *g.graph_info)) throw std::runtime_error(std::string(what) + ": the graph has been changed, its vertices and edges cannot be found by name");
    auto info = std::make_shared<GraphInfo>(*g.graph_info);
    size_t n = info->vertices.size();
    if (info->vertex_slot.empty()) for (size_t i = 0; i < n; ++i) info->vertex_slot.push_back(i);
    if (info->edge_slot.empty()) for (size_t k = 0; k < info->edges.size(); ++k) info->edge_slot.push_back(n + k);
    if (!info->config) info->config = std::make_shared<GraphConfig>();
    return info;
}
long graph_vertex_index(const GraphInfo& info, const std::string& name) {
    for (size_t i = 0; i < info.vertices.size(); ++i) if (same_name(info.vertices[i], name)) return (long)i;
    return -1;
}
}  // namespace

std::vector<GraphNewVertex> graph_create_vertices(const VMobject& g, const GraphConfig& c) {
    if (!g.graph_info || g.graph_info->part != 0) throw std::runtime_error("add_vertices needs a Graph or DiGraph");
    const GraphInfo& info = *g.graph_info;
    Vec3 center = g.get_center();  // graph_center = self.get_center(): the same for all of them
    GraphConfig base = info.config ? *info.config : GraphConfig();
    std::vector<GraphNewVertex> out;
    std::vector<std::string> seen;
    for (auto& name : c.vertices) {
        if (graph_vertex_index(info, name) >= 0 || std::find(seen.begin(), seen.end(), name) != seen.end())
            throw std::runtime_error("Vertex identifier '" + name + "' is already used for a vertex in this graph.");
        seen.push_back(name);
        GraphConfig vc;
        vc.labels = c.labels;
        vc.label_fill_color = c.label_fill_color;
        vc.label_mobjects = c.label_mobjects;
        vc.label_built = c.label_built;
        vc.vertex_type = c.vertex_type; vc.make = c.make; vc.vertex_mobjects = c.vertex_mobjects;  // (of the call: Manim's default is Dot again)
        // _create_vertex: the graph's default_vertex_config, then the options of the call
        auto own = c.vertex_config.find(name);
        vc.default_vertex_config = merged(base.default_vertex_config, own != c.vertex_config.end() ? own->second : c.default_vertex_config);
        Vec3 at = center;
        for (auto& [k, p] : c.positions) if (same_name(k, name)) at = p;
        GraphNewVertex nv;
        nv.name = name;
        nv.position = at;
        nv.mobject = graph_make_vertex(vc, name, vc.default_vertex_config);
        nv.mobject->move_to(at);
        out.push_back(nv);
    }
    return out;
}

MobPtr graph_attach_vertex(VMobject& g, const GraphNewVertex& v) {
    auto info = editable_info(g, "add_vertices");
    if (graph_vertex_index(*info, v.name) >= 0) throw std::runtime_error("Vertex identifier '" + v.name + "' is already used for a vertex in this graph.");
    v.mobject->move_to(v.position);
    info->vertices.push_back(v.name);
    info->vertex_slot.push_back(g.submobjects.size());
    g.add(v.mobject);
    info->total = g.submobjects.size();
    g.graph_info = info;
    return v.mobject;
}

std::vector<MobPtr> graph_add_vertices(VMobject& g, const GraphConfig& c) {
    std::vector<MobPtr> out;
    for (auto& v : graph_create_vertices(g, c)) out.push_back(graph_attach_vertex(g, v));
    return out;
}

std::vector<MobPtr> graph_add_edges(VMobject& g, const GraphConfig& c) {
    auto info0 = editable_info(g, "add_edges");
    // edge_vertices = set(it.chain(*edges)); new_vertices = [v for v in edge_vertices if v not in self.vertices]: a python set's order
    std::vector<std::string> names;
    std::vector<int64_t> hashes;
    std::map<std::string, int> id;
    std::vector<int> chain;
    for (auto& e : c.edges)
        for (const std::string* s : {&e.first, &e.second}) {
            if (!id.count(*s)) { id[*s] = (int)names.size(); names.push_back(*s); hashes.push_back(python_hash_of(*s)); }
            chain.push_back(id[*s]);
        }
    PySet set(&hashes);
    for (int k : chain) set.add(k);
    GraphConfig vertex_call = c;
    vertex_call.vertices.clear();
    for (auto& e : set.table) if (e.state == 1 && graph_vertex_index(*info0, names[(size_t)e.key]) < 0) vertex_call.vertices.push_back(names[(size_t)e.key]);
    std::vector<MobPtr> added = graph_add_vertices(g, vertex_call);
    for (auto& e : c.edges) {
        auto info = editable_info(g, "add_edges");
        long u = graph_vertex_index(*info, e.first), v = graph_vertex_index(*info, e.second);
        GraphConfig ec;  // _add_edge: Line(start, end, z_index=-1, **edge_config), the graph's default_edge_config updated by the call
        ec.directed = false;  // Manim's default edge_type is Line, also in a DiGraph: no tip
        ec.edge_type = c.edge_type; ec.make = c.make;
        GraphConfig base = info->config ? *info->config : GraphConfig();
        auto own = c.edge_config.find(e);
        ec.default_edge_config = merged(merged(base.default_edge_config, c.default_edge_config), own != c.edge_config.end() ? own->second : GraphKwargs());
        MobPtr edge = graph_make_edge(ec, *g.submobjects[vertex_slot_of(*info, (size_t)u)], *g.submobjects[vertex_slot_of(*info, (size_t)v)], e);
        bool known = false;  // self.edges[(u, v)] = ...: a repeated edge keeps its place in the dict, and the old line stays among the submobjects
        for (size_t k = 0; k < info->edges.size(); ++k)
            if (info->edges[k] == e) { info->edge_slot[k] = g.submobjects.size(); known = true; }
        if (!known) { info->edges.push_back(e); info->edge_slot.push_back(g.submobjects.size()); }
        g.add(edge);
        info->total = g.submobjects.size();
        g.graph_info = info;
        added.push_back(edge);
    }
    return added;
}

std::vector<MobPtr> graph_remove_edges(VMobject& g, const std::vector<std::pair<std::string, std::string>>& edges) {
    std::vector<MobPtr> removed;
    for (auto& e : edges) {
        auto info = editable_info(g, "remove_edges");
        long at = -1;
        for (size_t k = 0; k < info->edges.size(); ++k) if (info->edges[k] == e) at = (long)k;
        if (at < 0) throw std::runtime_error("The graph does not contain a edge '(" + e.first + ", " + e.second + ")'");
        size_t slot = info->edge_slot[(size_t)at];
        removed.push_back(g.submobjects[slot]);
        g.submobjects.erase(g.submobjects.begin() + (long)slot);
        info->edges.erase(info->edges.begin() + at);
        info->edge_slot.erase(info->edge_slot.begin() + at);
        for (auto& s : info->vertex_slot) if (s > slot) --s;
        for (auto& s : info->edge_slot) if (s > slot) --s;
        info->total = g.submobjects.size();
        g.graph_info = info;
    }
    return removed;
}

std::vector<MobPtr> graph_remove_vertices(VMobject& g, const std::vector<std::string>& vertices) {
    std::vector<MobPtr> removed;
    for (auto& name : vertices) {
        auto info0 = editable_info(g, "remove_vertices");
        long vi = graph_vertex_index(*info0, name);
        if (vi < 0) throw std::runtime_error("The graph does not contain a vertex with identifier '" + name + "'");
        std::vector<std::pair<std::string, std::string>> incident;  // edge_tuples = [e for e in self.edges if vertex in e]
        for (auto& e : info0->edges) if (same_name(e.first, name) || same_name(e.second, name)) incident.push_back(e);
        auto edges = graph_remove_edges(g, incident);
        removed.insert(removed.end(), edges.begin(), edges.end());
        auto info = editable_info(g, "remove_vertices");
        vi = graph_vertex_index(*info, name);
        size_t slot = info->vertex_slot[(size_t)vi];
        removed.push_back(g.submobjects[slot]);
        g.submobjects.erase(g.submobjects.begin() + (long)slot);
        info->vertices.erase(info->vertices.begin() + vi);
        info->vertex_slot.erase(info->vertex_slot.begin() + vi);
        for (auto& s : info->vertex_slot) if (s > slot) --s;
        for (auto& s : info->edge_slot) if (s > slot) --s;
        info->total = g.submobjects.size();
        g.graph_info = info;
    }
    return removed;
}

void graph_change_layout(VMobject& g, const GraphConfig& c) {
    auto info = editable_info(g, "change_layout");
    GraphConfig lc = c;
    lc.directed = info->directed;
    auto pos = graph_layout(lc, info->vertices, graph_edge_indices(*info));
    for (size_t i = 0; i < info->vertices.size(); ++i) g.submobjects[info->vertex_slot[i]]->move_to(pos[i]);
}

MobPtr Graph(const GraphConfig& c) {
    std::vector<std::string> names;
    std::map<std::string, size_t> index;
    for (auto& v : c.vertices) if (index.emplace(v, names.size()).second) names.push_back(v);  // nx: a repeated name is the same vertex
    size_t n = names.size();
    std::vector<std::pair<size_t, size_t>> edges;
    std::vector<std::pair<std::string, std::string>> edge_names;
    for (auto& e : c.edges) {
        if (!index.count(e.first) || !index.count(e.second)) throw std::runtime_error("Graph: the edge (" + e.first + ", " + e.second + ") names an unknown vertex");
        edges.push_back({index[e.first], index[e.second]});
        edge_names.push_back(e);
    }
    std::vector<Vec3> pos = graph_layout(c, names, edges);

    auto g = VMobject::make(c.directed ? "DiGraph" : "Graph");
    std::vector<MobPtr> dots;
    for (size_t i = 0; i < n; ++i) {
        MobPtr dot = graph_make_vertex(c, names[i], graph_vertex_kwargs(c, names[i]));
        dot->move_to(pos[i]);
        dots.push_back(dot);
        g->add(dot);
    }
    for (size_t k = 0; k < edges.size(); ++k) g->add(graph_make_edge(c, *dots[edges[k].first], *dots[edges[k].second], edge_names[k]));
    auto info = std::make_shared<GraphInfo>();
    info->directed = c.directed;
    info->vertices = names;
    info->edges = edge_names;
    for (size_t i = 0; i < n; ++i) info->vertex_slot.push_back(i);
    for (size_t k = 0; k < edges.size(); ++k) info->edge_slot.push_back(n + k);
    info->total = g->submobjects.size();
    GraphConfig kept;  // what add_vertices / add_edges / change_layout need later
    kept.directed = c.directed;
    kept.default_vertex_config = c.default_vertex_config;
    kept.default_edge_config = c.default_edge_config;
    kept.default_tip_config = c.default_tip_config;
    kept.layout_scale = c.layout_scale;
    info->config = std::make_shared<GraphConfig>(kept);
    g->graph_info = info;
    g->updaters.push_back(std::make_shared<const std::function<void(VMobject&, double)>>([](VMobject& self, double) { graph_update_edges(self); }));
    return g;
}

// ------------------------------------------------------------------ boolean operations
namespace {
using Curve = std::array<Vec3, 4>;

void box(const Curve& c, double& x0, double& y0, double& x1, double& y1);
void halves(const Curve& c, Curve& l, Curve& r);
// Winding number of the closed curves around p (Skia's paths are filled by the non-zero rule, the direction counts). A curve
// counts as its chord wherever p is outside the box of its control points, and is halved where p is inside.
int curve_winding(const Curve& c, const Vec3& p, int depth) {
    double x0, y0, x1, y1;
    box(c, x0, y0, x1, y1);
    if (p.y < y0 || p.y >= y1 || p.x > x1) return 0;
    if (p.x < x0 || depth > 48 || std::max(x1 - x0, y1 - y0) < 1e-13) {
        const Vec3 &a = c[0], &b = c[3];
        double cross = (b.x - a.x) * (p.y - a.y) - (p.x - a.x) * (b.y - a.y);
        if (a.y <= p.y) return b.y > p.y && (p.x < x0 || cross > 0) ? 1 : 0;
        return b.y <= p.y && (p.x < x0 || cross < 0) ? -1 : 0;
    }
    Curve l, r;
    halves(c, l, r);
    return curve_winding(l, p, depth + 1) + curve_winding(r, p, depth + 1);
}
int winding(const std::vector<Curve>& shape, const Vec3& p) {
    int w = 0;
    for (auto& c : shape) w += curve_winding(c, p, 0);
    return w;
}

// The path Manim hands to Skia (boolean_ops.py:_convert_vmobject_to_skia_path): the mobject's own points, every subpath a
// contour (Skia closes an open one when it fills). `first`: where each contour starts (pathops' keep_starting_points).
std::vector<Curve> closed_curves(const VMobject& m, std::vector<Vec3>* first = nullptr) {
    std::vector<Curve> out;
    // only the mobject's own points are read: a VGroup, Text or MathTex is an empty path,
    // and one non-finite point makes the whole path a single zero point
    for (auto& pt : m.points) if (!std::isfinite(pt.x) || !std::isfinite(pt.y) || !std::isfinite(pt.z)) return {};
    for (auto& sp : m.subpaths()) {
        if (sp.size() < 4) continue;
        if (first) first->push_back(sp[0]);
        size_t begin = out.size();
        for (size_t i = 0; i + 3 < sp.size(); i += 4) out.push_back({sp[i], sp[i + 1], sp[i + 2], sp[i + 3]});
        if (!approx(sp.back(), sp.front()))
            out.push_back({sp.back(), lerp(sp.back(), sp.front(), 1.0 / 3), lerp(sp.back(), sp.front(), 2.0 / 3), sp.front()});
        // every curve starts exactly where the one before ends (a gap of 1e-16 would let a winding number slip through)
        for (size_t i = begin; i < out.size(); ++i) out[i][3] = out[i + 1 < out.size() ? i + 1 : begin][0];
    }
    for (auto& c : out) for (auto& q : c) q.z = 0;  // (Skia's points are 2D)
    return out;
}
void box(const Curve& c, double& x0, double& y0, double& x1, double& y1) {
    x0 = x1 = c[0].x; y0 = y1 = c[0].y;
    for (int i = 1; i < 4; ++i) { x0 = std::min(x0, c[i].x); x1 = std::max(x1, c[i].x); y0 = std::min(y0, c[i].y); y1 = std::max(y1, c[i].y); }
}
void halves(const Curve& c, Curve& l, Curve& r) {
    Vec3 ab = lerp(c[0], c[1], 0.5), bc = lerp(c[1], c[2], 0.5), cd = lerp(c[2], c[3], 0.5), abc = lerp(ab, bc, 0.5), bcd = lerp(bc, cd, 0.5),
         m = lerp(abc, bcd, 0.5);
    l = {c[0], ab, abc, m};
    r = {m, bcd, cd, c[3]};
}
void intersect(const Curve& a, double a0, double a1, const Curve& b, double b0, double b1, std::vector<std::pair<double, double>>& hits,
               int& budget) {
    if (--budget < 0) return;
    double ax0, ay0, ax1, ay1, bx0, by0, bx1, by1;
    box(a, ax0, ay0, ax1, ay1);
    box(b, bx0, by0, bx1, by1);
    if (ax1 < bx0 || bx1 < ax0 || ay1 < by0 || by1 < ay0) return;
    const double eps = 1e-9;
    double sa = std::max(ax1 - ax0, ay1 - ay0), sb = std::max(bx1 - bx0, by1 - by0);
    if (sa < eps && sb < eps) { hits.push_back({(a0 + a1) / 2, (b0 + b1) / 2}); return; }
    Curve l, r;
    if (sa >= sb) {
        halves(a, l, r);
        double am = (a0 + a1) / 2;
        intersect(l, a0, am, b, b0, b1, hits, budget);
        intersect(r, am, a1, b, b0, b1, hits, budget);
    } else {
        halves(b, l, r);
        double bm = (b0 + b1) / 2;
        intersect(a, a0, a1, l, b0, bm, hits, budget);
        intersect(a, a0, a1, r, bm, b1, hits, budget);
    }
}
// Distance from p to the curve, and the parameter of the nearest point.
double curve_distance(const Curve& c, const Vec3& p, double* t_out = nullptr) {
    double x0, y0, x1, y1;
    box(c, x0, y0, x1, y1);
    int best = 0;
    double best_d = 1e300;
    const int N = 24;
    for (int k = 0; k <= N; ++k) {
        double d = (bezier(c[0], c[1], c[2], c[3], (double)k / N) - p).norm();
        if (d < best_d) { best_d = d; best = k; }
    }
    double lo = std::max(0.0, (best - 1.0) / N), hi = std::min(1.0, (best + 1.0) / N), t = (double)best / N;
    for (int it = 0; it < 40; ++it) {  // ternary search around the best sample
        double m1 = lo + (hi - lo) / 3, m2 = hi - (hi - lo) / 3;
        double d1 = (bezier(c[0], c[1], c[2], c[3], m1) - p).norm(), d2 = (bezier(c[0], c[1], c[2], c[3], m2) - p).norm();
        if (d1 < d2) hi = m2; else lo = m1;
    }
    t = (lo + hi) / 2;
    double d = (bezier(c[0], c[1], c[2], c[3], t) - p).norm();
    if (d > best_d) { d = best_d; t = (double)best / N; }
    if (t_out) *t_out = t;
    return d;
}
Vec3 curve_tangent(const Curve& c, double t) {
    Vec3 d = (c[1] - c[0]) * (3 * (1 - t) * (1 - t)) + (c[2] - c[1]) * (6 * (1 - t) * t) + (c[3] - c[2]) * (3 * t * t);
    if (d.norm() < 1e-12) d = c[3] - c[0];
    return d.normalized();
}

// op: 0 union, 1 intersection, 2 difference, 3 exclusion. What pathops does with the paths (operations.py): union is
// Simplify of all contours in one path (filled where the winding numbers of all operands together are not 0, so two shapes
// drawn in opposite directions leave their overlap empty), the others are Op(one, two) with each path filled by the
// non-zero rule. Afterwards fix_winding turns outer contours counter-clockwise and holes clockwise, and
// keep_starting_points lets a contour start at the first point of an operand that is one of its vertices.
// Every curve is cut where another one crosses it (curves of the same operand too: a shape that crosses itself), a piece
// stays when the result is filled on exactly one side of it, and the pieces are joined into contours.
// Not Skia's: which contour comes first, and where a contour starts that has no first point of an operand on it.
struct BoolResult { std::vector<Curve> curves; std::vector<Vec3> first; };
BoolResult boolean_curves(const std::vector<std::vector<Curve>>& groups, const std::vector<Vec3>& first_points, int op) {
    struct Piece { Curve c; int group = 0; double key = 0; bool line = false; size_t src = 0; double t0 = 0, t1 = 1; bool rev = false; };
    std::vector<Curve> all;
    std::vector<int> group_of;
    for (size_t g = 0; g < groups.size(); ++g)
        for (auto& c : groups[g]) {
            double len = (c[1] - c[0]).norm() + (c[2] - c[1]).norm() + (c[3] - c[2]).norm();
            if (len < 1e-9) continue;  // (the closing curve of length 0 of an earlier result)
            all.push_back(c);
            group_of.push_back((int)g);
        }
    std::vector<size_t> next_of(all.size());  // the curve that follows in the same contour
    for (size_t i = 0, begin = 0; i < all.size(); ++i) {
        bool last = i + 1 == all.size() || group_of[i + 1] != group_of[i] || !(all[i + 1][0] == all[i][3]);
        next_of[i] = last ? begin : i + 1;
        if (last) begin = i + 1;
    }
    std::vector<std::vector<double>> cuts(all.size());
    for (size_t i = 0; i < all.size(); ++i)
        for (size_t j = i + 1; j < all.size(); ++j) {
            double ax0, ay0, ax1, ay1, bx0, by0, bx1, by1;
            box(all[i], ax0, ay0, ax1, ay1);
            box(all[j], bx0, by0, bx1, by1);
            if (ax1 < bx0 || bx1 < ax0 || ay1 < by0 || by1 < ay0) continue;
            std::vector<std::pair<double, double>> hits;
            int budget = 6000;
            intersect(all[i], 0, 1, all[j], 0, 1, hits, budget);
            if (budget < 0) {  // overlapping or touching curves (a shared edge): cut each where the other one starts and ends
                const double on = 1e-6;
                double t;
                for (int e : {0, 3}) {
                    if (curve_distance(all[i], all[j][e], &t) < on) cuts[i].push_back(t);
                    if (curve_distance(all[j], all[i][e], &t) < on) cuts[j].push_back(t);
                }
                continue;
            }
            for (auto& h : hits) { cuts[i].push_back(h.first); cuts[j].push_back(h.second); }
        }
    auto is_line = [](const Curve& c) {
        Vec3 d = c[3] - c[0];
        double n = d.norm();
        if (n < 1e-12) return false;
        for (int k : {1, 2}) {
            Vec3 e = c[k] - c[0];
            if (std::abs(d.x * e.y - d.y * e.x) / n > 1e-9) return false;
        }
        return true;
    };
    std::vector<Piece> pieces;
    for (size_t i = 0; i < all.size(); ++i) {
        // Where two curves only touch, the hits spread along them (they stay closer than the search can tell apart): one cut
        // in the middle of such a run, and none when the run reaches an end of the curve.
        std::vector<double> ts{0};
        std::sort(cuts[i].begin(), cuts[i].end());
        auto at = [&](double t) { return bezier(all[i][0], all[i][1], all[i][2], all[i][3], t); };
        for (size_t k = 0; k < cuts[i].size();) {
            size_t e = k;
            while (e + 1 < cuts[i].size() && (at(cuts[i][e + 1]) - at(cuts[i][e])).norm() < 1e-4) ++e;
            bool at_end = (at(cuts[i][k]) - all[i][0]).norm() < 1e-6 || (at(cuts[i][e]) - all[i][3]).norm() < 1e-6;
            if (!at_end) ts.push_back(cuts[i][(k + e) / 2]);
            k = e + 1;
        }
        ts.push_back(1);
        double from = 0;
        for (double t : ts) {
            if (t - from < 1e-9) continue;
            if (1 - t < 1e-9) t = 1;
            Piece piece;
            partial_bezier(all[i].data(), from, t, piece.c.data());
            if (from == 0) piece.c[0] = all[i][0];
            if (t == 1) piece.c[3] = all[i][3];
            piece.group = group_of[i];
            piece.key = (double)i + from;
            piece.src = i; piece.t0 = from; piece.t1 = t;
            piece.line = is_line(all[i]);
            if (piece.line) { piece.c[1] = lerp(piece.c[0], piece.c[3], 1.0 / 3); piece.c[2] = lerp(piece.c[0], piece.c[3], 2.0 / 3); }
            pieces.push_back(piece);
            from = t;
        }
    }
    auto filled = [&](const Vec3& p) {
        if (op == 0) { int w = 0; for (auto& g : groups) w += winding(g, p); return w != 0; }
        bool a = winding(groups[0], p) != 0, b = winding(groups[1], p) != 0;
        return op == 1 ? a && b : op == 2 ? a && !b : a != b;
    };
    auto reversed = [](const Curve& c) { return Curve{c[3], c[2], c[1], c[0]}; };
    const double same = 1e-6;
    std::vector<Piece> kept;
    std::vector<Vec3> mids;
    for (auto& piece : pieces) {
        Vec3 mid = bezier(piece.c[0], piece.c[1], piece.c[2], piece.c[3], 0.5);
        bool twice = false;  // the same edge of two shapes (or twice in one): it is looked at once
        for (size_t k = 0; k < kept.size() && !twice; ++k)
            twice = (mids[k] - mid).norm() < same && (((kept[k].c[0] - piece.c[0]).norm() < same && (kept[k].c[3] - piece.c[3]).norm() < same) ||
                                                       ((kept[k].c[0] - piece.c[3]).norm() < same && (kept[k].c[3] - piece.c[0]).norm() < same));
        if (twice) continue;
        Vec3 tan = curve_tangent(piece.c, 0.5), left{-tan.y, tan.x, 0};
        const double d = 1e-5;
        bool on_left = filled(mid + left * d), on_right = filled(mid - left * d);
        if (on_left == on_right) continue;  // inside or outside on both sides (also every contour without an area: a Line)
        if (!on_left) { piece.c = reversed(piece.c); piece.key = -piece.key; piece.rev = true; }  // the filled side is on the left: outlines counter-clockwise, holes clockwise
        kept.push_back(piece);
        mids.push_back(mid);
    }
    // (pieces that were dropped as "the same edge" may have been the ones kept the other way round: the first of them decides)
    // join the pieces into closed contours; where several continue, the one that turns left most (each area gets its own contour)
    BoolResult out;
    std::vector<bool> used(kept.size(), false), first_used(first_points.size(), false);
    const double tol = 1e-5;
    for (size_t first = 0; first < kept.size(); ++first) {
        if (used[first]) continue;
        used[first] = true;
        std::vector<Piece> loop{kept[first]};
        for (;;) {
            Vec3 end = loop.back().c[3];
            if ((end - loop[0].c[0]).norm() < tol) break;
            Vec3 in = curve_tangent(loop.back().c, 1);
            size_t best = kept.size();
            double best_turn = -1e9;
            const Piece& cur = loop.back();
            for (size_t k = 0; k < kept.size(); ++k) {
                if (used[k] || (kept[k].c[0] - end).norm() >= tol) continue;
                // where two contours only touch, each one goes on along itself (a hole that touches the outline stays a contour)
                const Piece& q = kept[k];
                bool goes_on = q.rev == cur.rev && (!cur.rev ? (q.src == cur.src ? q.t0 == cur.t1 : cur.t1 == 1 && q.t0 == 0 && next_of[cur.src] == q.src)
                                                             : (q.src == cur.src ? q.t1 == cur.t0 : cur.t0 == 0 && q.t1 == 1 && next_of[q.src] == cur.src));
                if (goes_on) { best = k; break; }
                Vec3 o = curve_tangent(kept[k].c, 0);
                double turn = std::atan2(in.x * o.y - in.y * o.x, in.x * o.x + in.y * o.y);
                if (turn > PI - 1e-7) turn = -PI;  // (straight back is the last choice)
                if (turn > best_turn) { best_turn = turn; best = k; }
            }
            if (best == kept.size()) break;
            used[best] = true;
            loop.push_back(kept[best]);
            loop.back().c[0] = end;
        }
        if ((loop.back().c[3] - loop[0].c[0]).norm() >= tol) continue;  // (did not close: not a contour)
        loop.back().c[3] = loop[0].c[0];
        // Skia's path writer joins lines that go on straight (also over the start of the contour)
        auto straight_on = [](const Piece& a, const Piece& b) {
            if (!a.line || !b.line) return false;
            Vec3 d = a.c[3] - a.c[0], e = b.c[3] - b.c[0];
            return std::abs(d.x * e.y - d.y * e.x) <= 1e-9 * d.norm() * e.norm() && d.x * e.x + d.y * e.y > 0;
        };
        for (size_t turns = 0; turns < loop.size() && loop.size() > 1 && straight_on(loop.back(), loop[0]); ++turns) std::rotate(loop.rbegin(), loop.rbegin() + 1, loop.rend());
        std::vector<Piece> merged;
        for (auto& piece : loop) {
            if (!merged.empty() && straight_on(merged.back(), piece)) {
                Piece& m = merged.back();
                m.c[3] = piece.c[3];
                m.c[1] = lerp(m.c[0], m.c[3], 1.0 / 3); m.c[2] = lerp(m.c[0], m.c[3], 2.0 / 3);
            } else merged.push_back(piece);
        }
        // keep_starting_points: the first point of an operand (those of the first operand first) that is a vertex of the contour
        bool restarted = false;
        for (size_t f = 0; f < first_points.size() && !restarted; ++f)
            for (size_t k = 0; k < merged.size() && !restarted && !first_used[f]; ++k)
                if (std::abs(merged[k].c[0].x - first_points[f].x) < same && std::abs(merged[k].c[0].y - first_points[f].y) < same) {
                    std::rotate(merged.begin(), merged.begin() + k, merged.end());
                    restarted = first_used[f] = true;  // (a second contour through the same point keeps its own start)
                }
        if (!restarted && (op == 1 || op == 2)) {  // (seen in Skia's results: such a contour starts with the pieces of the second shape)
            size_t at = merged.size();
            for (size_t k = 0; k < merged.size(); ++k)
                if (merged[k].group == 1 && (at == merged.size() || merged[k].key < merged[at].key)) at = k;
            if (at < merged.size()) std::rotate(merged.begin(), merged.begin() + at, merged.end());
        }
        out.first.push_back(merged[0].c[0]);
        for (auto& piece : merged) out.curves.push_back(piece.c);
        // _convert_skia_path_to_vmobject: CLOSE is add_line_to(start). A contour that pathops wrote again from a first point
        // has no line back to its start, so that is the closing side; every other contour ends at its start already and
        // gets a line of length 0.
        if (!(restarted && merged.back().line)) out.curves.push_back({merged[0].c[0], merged[0].c[0], merged[0].c[0], merged[0].c[0]});
    }
    return out;
}
}  // namespace

MobPtr BooleanOperation(const std::string& op_name, const std::vector<const VMobject*>& shapes) {
    int op = op_name == "Union" ? 0 : op_name == "Intersection" ? 1 : op_name == "Difference" ? 2 : op_name == "Exclusion" ? 3 : -1;
    if (op < 0) throw std::runtime_error("unknown boolean operation " + op_name);
    if (shapes.size() < 2) throw std::runtime_error(op_name + ": at least 2 mobjects needed");
    if (op >= 2 && shapes.size() != 2) throw std::runtime_error(op_name + " takes exactly 2 mobjects");
    BoolResult result;
    if (op == 0) {  // union(paths): all of them in one path
        std::vector<std::vector<Curve>> groups;
        std::vector<Vec3> first;
        for (auto* shape : shapes) groups.push_back(closed_curves(*shape, &first));
        result = boolean_curves(groups, first, op);
    } else {  // Intersection: the result so far with the next one
        result.curves = closed_curves(*shapes[0], &result.first);
        for (size_t i = 1; i < shapes.size(); ++i) {
            std::vector<Vec3> first = result.first;
            auto next = closed_curves(*shapes[i], &first);
            result = boolean_curves({result.curves, next}, first, op);
        }
    }
    auto m = VMobject::make(op_name);
    for (auto& c : result.curves) m->points.insert(m->points.end(), c.begin(), c.end());
    return m;
}

// ------------------------------------------------------------------ logo, point cloud, changing mobjects
#include "logo_paths.inc"

static MobPtr logo_letter(int index, double scale) {
    auto shapes = parse_svg(std::string("<svg><path d=\"") + MANIM_SVG_PATHS[index] + "\"/></svg>");
    if (shapes.empty()) throw std::runtime_error("ManimBanner: the logo path could not be read");
    auto m = shapes[0].mob;
    m->type_name = "VMobjectFromSVGPath";
    m->rotate(PI, RIGHT);
    m->move_to(ORIGIN);
    m->stroke_width = 0;
    m->stroke_color = parse_color("WHITE");  // a VMobject's default: what Write / Unwrite draw the outline with
    m->scale(scale);
    return m;
}

MobPtr ManimBanner(bool dark_theme) {
    Color font = parse_color(dark_theme ? "#ece6e2" : "#343434");
    auto M = logo_letter(0, 7 * 48.0 / 960);
    M->fill_color = font; M->fill_opacity = 1;
    M->shift(LEFT * 2.25 + UP * 1.5);
    auto filled = [](MobPtr m, const char* hex, const Vec3& by) {
        m->stroke_color = m->fill_color = parse_color(hex);
        m->fill_opacity = 1;
        m->shift(by);
        return m;
    };
    auto circle = filled(Circle(), "#81b29a", LEFT), square = filled(Square(), "#454866", UP), triangle = filled(Triangle(), "#e07a5f", RIGHT);
    auto g = VGroup({VGroup({triangle, square, circle}), M});
    g->type_name = "ManimBanner";
    g->attrs["dark_theme"] = dark_theme ? 1 : 0;  // font_color: the letters "anim" keep it whatever happens to the M
    g->move_to(ORIGIN);
    return g;
}

MobPtr ManimBannerAnim(const VMobject& banner, double* scale_factor) {
    if (banner.submobjects.size() < 2) throw std::runtime_error("expand() needs a ManimBanner");
    const VMobject& M = *banner.submobjects[1];
    auto m0 = logo_letter(0, 7 * 48.0 / 960);
    auto bottom = [](const VMobject& m) { return m.get_critical_point(DOWN).y; };
    auto anim = VGroup({});
    for (int i = 0; i < 4; ++i) {
        auto tex = logo_letter(i + 1, 48.0 / 960);
        if (i > 0) tex->next_to(*anim, RIGHT, 0.01);
        tex->shift(UP * (bottom(*m0) - bottom(*tex)));
        anim->add(tex);
    }
    Color font = banner.attrs.count("dark_theme") ? parse_color(banner.attrs.at("dark_theme") != 0 ? "#ece6e2" : "#343434") : M.fill_color;
    for (auto* f : anim->family()) { f->fill_color = font; f->fill_opacity = 1; }
    double sf = m0->height() > 0 ? M.height() / m0->height() : 1.0;
    if (scale_factor) *scale_factor = sf;
    anim->scale(0.75748 * m0->height() / anim->height() * sf);
    anim->next_to(M, RIGHT, 0.06);
    anim->shift(UP * (bottom(M) - bottom(*anim)));
    anim->set_opacity(0);
    return anim;
}

MobPtr PointCloudDot(const Vec3& center, double radius, double stroke_width, double density, const Color& color) {
    if (density <= 0) throw std::runtime_error("PointCloudDot: density must be positive");
    auto m = VMobject::make("PointCloudDot");
    m->point_cloud = true;
    m->stroke_color = m->fill_color = color;
    m->stroke_width = stroke_width;
    double eps = 1.0 / density;
    int rings = (int)std::ceil((radius - eps) / eps);  // np.arange(eps, radius, eps): numpy's length in double arithmetic
    for (int i = 0; i < rings; ++i) {
        double r = eps + i * eps;
        int n = (int)(TAU * (r + eps) / eps);
        const double step = n > 1 ? TAU / (n - 1) : 0;  // np.linspace: k * step, the last one the end itself
        for (int k = 0; k < n; ++k) {
            double theta = n > 1 && k == n - 1 ? TAU : k * step;
            m->points.push_back(Vec3(r * std::cos(theta), r * std::sin(theta), 0) + center);
        }
    }
    return m;
}

MobPtr AnimatedBoundary(const MobPtr& vmobject, const BoundaryConfig& config) {
    if (!vmobject) throw std::runtime_error("AnimatedBoundary needs a mobject");
    BoundaryConfig c = config;
    if (c.colors.empty()) c.colors = {parse_color("BLUE_D"), parse_color("BLUE_B"), parse_color("BLUE_E"), parse_color("GREY_BROWN")};
    auto g = VMobject::make("AnimatedBoundary");
    for (int i = 0; i < 2; ++i) {
        auto copy = vmobject->copy();
        for (auto* m : copy->family()) { m->stroke_width = 0; m->fill_opacity = 0; }
        g->add(copy);
    }
    RateFunc draw = rate_func_by_name(c.draw_rate_func), fade = rate_func_by_name(c.fade_rate_func);
    // AnimatedBoundary.update_boundary_copies, as a function of the time that has passed
    g->time_updater = std::make_shared<const std::function<void(VMobject&, double)>>([vmobject, c, draw, fade](VMobject& self, double total) {
        if (self.submobjects.size() < 2) return;
        double time = std::max(0.0, total) * c.cycle_rate;
        size_t n = c.colors.size(), index = (size_t)time % n;
        double alpha = time - std::floor(time), draw_alpha = draw(alpha), fade_alpha = fade(alpha);
        double lo = 0, hi = draw_alpha;
        if (c.back_and_forth && (long long)time % 2 == 1) { lo = 1 - draw_alpha; hi = 1; }
        auto become_partial = [&](VMobject& copy, double a, double b) {
            auto f1 = copy.family_with_points();
            auto f2 = static_cast<const VMobject&>(*vmobject).family_with_points();
            for (size_t i = 0; i < f1.size() && i < f2.size(); ++i) f1[i]->pointwise_become_partial(*f2[i], a, b);
        };
        VMobject &growing = *self.submobjects[0], &fading = *self.submobjects[1];
        become_partial(growing, lo, hi);
        growing.set_stroke(c.colors[index], c.max_stroke_width);
        if (time >= 1) {
            become_partial(fading, 0, 1);
            fading.set_stroke(c.colors[(index + n - 1) % n], (1 - fade_alpha) * c.max_stroke_width);
        }
    });
    return g;
}

MobPtr TracedPath(const std::vector<Vec3>& samples, double stroke_width, const Color& stroke_color, double dissipating_time, double fps) {
    auto m = VMobject::make("TracedPath");
    m->stroke_color = stroke_color;
    m->stroke_width = stroke_width;
    if (samples.empty()) return m;
    m->start_new_path(samples[0]);
    for (auto& p : samples) m->add_line_to(p);
    if (dissipating_time > 0) {  // one curve goes for every frame after the first dissipating_time seconds
        size_t drop = 0;
        for (size_t k = 1; k <= samples.size(); ++k) if (k / fps > dissipating_time) ++drop;
        drop = std::min(drop, m->points.size() / 4);
        m->points.erase(m->points.begin(), m->points.begin() + (long long)(drop * 4));
    }
    return m;
}

// ------------------------------------------------------------------ coordinate systems
const VMobject* axis_of(const VMobject& cs, int dim) {
    const std::string& t = cs.type_name;
    size_t first = t == "NumberPlane" || t == "ComplexPlane" ? 2 : t == "PolarPlane" ? 2 : t == "BarChart" ? 1 : 0;  // (BarChart: the bars come first)
    if (cs.attrs.count("x_min")) return dim == 0 ? &cs : nullptr;  // a NumberLine
    size_t i = first + (size_t)dim, dims = t == "ThreeDAxes" ? 3 : 2;
    if (dim < 0 || (size_t)dim >= dims || i >= cs.submobjects.size() || !cs.submobjects[i]->attrs.count("x_min")) return nullptr;
    return cs.submobjects[i].get();
}

static const VMobject& need_axis(const VMobject& cs, int dim) {
    auto* a = axis_of(cs, dim);
    if (!a) throw std::runtime_error(cs.type_name + " is not a coordinate system (Axes, NumberPlane, NumberLine...)");
    return *a;
}
static double attr(const VMobject& m, const char* n, double fallback = 0) {
    auto it = m.attrs.find(n);
    return it == m.attrs.end() ? fallback : it->second;
}
static double origin_shift(const VMobject& axis) {
    double lo = axis_function(axis, attr(axis, "x_min")), hi = axis_function(axis, attr(axis, "x_max"));  // axis.x_min / x_max are scaled
    return lo > 0 ? lo : hi < 0 ? hi : 0;
}

Vec3 number_to_point(const VMobject& line, double x) {
    Vec3 s, e;
    line_ends(line, s, e);
    double lo = attr(line, "x_min"), hi = attr(line, "x_max", 1);
    x = axis_inverse(line, x);  // scaling.inverse_function
    return np_interpolate(s, e, hi == lo ? 0 : (x - lo) / (hi - lo));  // interpolate(start, end, alpha) = (1 - alpha) * start + alpha * end
}

double point_to_number(const VMobject& line, const Vec3& p) {
    Vec3 s, e;
    line_ends(line, s, e);
    Vec3 u = (e - s).normalized();
    double full = (e - s).dot(u);
    const double t = full == 0 ? 0 : (p - s).dot(u) / full;
    return axis_function(line, (1 - t) * attr(line, "x_min") + t * attr(line, "x_max", 1));  // interpolate(), to the last bit (get_area compares it)
}

Vec3 coords_to_point(const VMobject& cs, double x, double y, double z) {
    const VMobject& xa = need_axis(cs, 0);
    Vec3 origin = number_to_point(xa, origin_shift(xa)), p = number_to_point(xa, x);
    if (auto* ya = axis_of(cs, 1); ya && !std::isnan(y)) p = p + (number_to_point(*ya, y) - origin);  // points += axis.n2p(nums) - origin
    if (auto* za = axis_of(cs, 2); za && !std::isnan(z)) p = p + (number_to_point(*za, z) - origin);
    return p;
}

Vec3 point_to_coords(const VMobject& cs, const Vec3& p) {
    Vec3 out;
    out.x = point_to_number(need_axis(cs, 0), p);
    if (auto* ya = axis_of(cs, 1)) out.y = point_to_number(*ya, p);
    if (auto* za = axis_of(cs, 2)) out.z = point_to_number(*za, p);
    return out;
}

// c2p with the ends and the range of each axis read once, so a graph does not hold on to the axes. The arithmetic is that of
// number_to_point, term by term: the points are Manim's to the last bit (get_area and p2c compare them).
struct CoordFrame {
    struct Axis { bool present = false; Vec3 s, e; double lo = 0, hi = 1, base = 0, factor = 1; };
    Axis axis[3];
    Vec3 origin;
    explicit CoordFrame(const VMobject& cs) {
        for (int dim = 0; dim < 3; ++dim)
            if (auto* a = axis_of(cs, dim)) {
                Axis& r = axis[dim];
                r.present = true;
                line_ends(*a, r.s, r.e);
                r.lo = attr(*a, "x_min"); r.hi = attr(*a, "x_max", 1);
                r.base = attr(*a, "nl_scale_base"); r.factor = attr(*a, "nl_scale_factor", 1);
            }
        const VMobject& xa = need_axis(cs, 0);
        origin = number_to_point(xa, origin_shift(xa));
    }
    Vec3 n2p(int dim, double v) const {
        const Axis& r = axis[dim];
        return np_interpolate(r.s, r.e, r.hi == r.lo ? 0 : (scale_inverse(r.base, r.factor, v) - r.lo) / (r.hi - r.lo));
    }
    Vec3 at(double x, double y, double z = 0) const {
        Vec3 p = n2p(0, x);
        if (axis[1].present) p = p + (n2p(1, y) - origin);
        if (axis[2].present) p = p + (n2p(2, z) - origin);
        return p;
    }
};

static const std::function<double(double)>& need_function(const VMobject& graph) {
    if (!graph.underlying_function) throw std::runtime_error("this needs a graph made by axes.plot(...)");
    return *graph.underlying_function;
}

Vec3 input_to_graph_point(const VMobject& cs, double x, const VMobject& graph) {
    if ((graph.underlying_function || graph.attrs.count("parameter_curve")) && graph.curve) return (*graph.curve)(x);
    // utils.simple_functions.binary_search(function, target, 0, 1), tolerance 1e-4, ported literally (including the swap branch and
    // the failure: None when the target loses its bracket at any step)
    auto fx = [&](double a) { return point_to_coords(cs, graph.point_from_proportion(a)).x; };
    double lh = 0, rh = 1, mh = (lh + rh) / 2;
    bool found = true;
    while (std::abs(rh - lh) > 1e-4) {
        mh = (lh + rh) / 2;
        double lx = fx(lh), mx = fx(mh), rx = fx(rh);
        if (lx == x) { mh = lh; break; }
        if (rx == x) { mh = rh; break; }
        if (lx <= x && x <= rx) { if (mx > x) rh = mh; else lh = mh; }
        else if (lx > x && x > rx) std::swap(lh, rh);
        else { found = false; break; }
    }
    if (!found) {
        Vec3 s = graph.points.empty() ? Vec3{} : point_to_coords(cs, graph.points.front()), e = graph.points.empty() ? Vec3{} : point_to_coords(cs, graph.points.back());
        throw std::runtime_error("x=" + std::to_string(x) + " not located in the range of the graph ([" + std::to_string(s.x) + ", " + std::to_string(e.x) + "])");
    }
    return graph.point_from_proportion(mh);
}

void shift_onto_screen(VMobject& m, double buff) {
    for (const Vec3& vect : {UP, DOWN, LEFT, RIGHT}) {
        double max_val = (vect.x != 0 ? FRAME_X_RADIUS : FRAME_Y_RADIUS) - buff;
        if (m.get_critical_point(vect).dot(vect) > max_val) m.to_edge(vect, buff);
    }
}

static void next_to_point(VMobject& m, const Vec3& point, const Vec3& direction, double buff) {
    m.shift(point - m.get_critical_point(direction * -1.0) + direction * buff);
}

MobPtr axes_plot(const MobPtr& cs_ptr, const std::function<double(double)>& f, const std::vector<double>& x_range, bool use_smoothing,
                 const std::vector<double>& discontinuities, double dt) {
    const VMobject& cs = *cs_ptr;
    const VMobject& xa = need_axis(cs, 0);
    std::vector<double> t = {attr(xa, "x_min"), attr(xa, "x_max"), attr(xa, "x_step", 1)};
    for (size_t i = 0; i < x_range.size() && i < 3; ++i) t[i] = x_range[i];
    if (x_range.size() < 3) t[2] /= 10;  // num_sampled_graph_points_per_tick
    CoordFrame frame(cs);
    // ParametricFunction(scaling=x_axis.scaling): the sample times t are passed through scaling.function
    auto g = ParametricCurve([frame, f](double x) { return frame.at(x, f(x)); }, t, use_smoothing, discontinuities, dt,
                             attr(xa, "nl_scale_base"), attr(xa, "nl_scale_factor", 1));
    g->underlying_function = std::make_shared<const std::function<double(double)>>(f);
    // Manim's graph.function is lambda t: self.coords_to_point(t, function(t)): it asks the axes as they are now.
    g->curve = std::make_shared<const std::function<Vec3(double)>>([cs_ptr, f](double x) { return coords_to_point(*cs_ptr, x, f(x)); });
    return g;
}

MobPtr axes_plot_parametric(const MobPtr& cs_ptr, const std::string& function, const std::vector<double>& t_range, bool use_smoothing,
                            const std::vector<double>& discontinuities, double dt) {
    const VMobject& cs = *cs_ptr;
    Lambda f(function);
    CoordFrame frame(cs);
    bool three = axis_of(cs, 2) != nullptr;
    auto g = ParametricCurve([frame, f, three](double t) { Vec3 p = f.point(t); return frame.at(p.x, p.y, three ? p.z : 0); },
                             t_range.empty() ? std::vector<double>{0, 1} : t_range, use_smoothing, discontinuities, dt);
    g->curve = std::make_shared<const std::function<Vec3(double)>>([cs_ptr, f, three](double t) {
        Vec3 p = f.point(t);
        return coords_to_point(*cs_ptr, p.x, p.y, three ? p.z : 0);
    });
    g->attrs["parameter_curve"] = 1;  // underlying_function is the curve itself: i2gp(t, graph) is the point at the parameter t
    return g;
}

MobPtr axes_plot_polar(const MobPtr& cs_ptr, const std::string& r_func, const std::vector<double>& theta_range, bool use_smoothing,
                       const std::vector<double>& discontinuities, double dt) {
    const VMobject& cs = *cs_ptr;
    Lambda f(r_func);
    CoordFrame frame(cs);
    auto g = ParametricCurve([frame, f](double th) { double r = f.number(th); return frame.at(r * std::cos(th), r * std::sin(th)); },
                             theta_range.empty() ? std::vector<double>{0, TAU} : theta_range, use_smoothing, discontinuities, dt);
    g->curve = std::make_shared<const std::function<Vec3(double)>>([cs_ptr, f](double th) {
        double r = f.number(th);
        return coords_to_point(*cs_ptr, r * std::cos(th), r * std::sin(th));
    });
    g->attrs["parameter_curve"] = 1;
    return g;
}

MobPtr axes_plot_implicit(const VMobject& cs, const std::string& func, int min_depth, int max_quads, bool use_smoothing) {
    const VMobject &xa = need_axis(cs, 0), &ya = need_axis(cs, 1);
    auto g = ImplicitFunction(func, {attr(xa, "x_min"), attr(xa, "x_max")}, {attr(ya, "x_min"), attr(ya, "x_max")}, min_depth, max_quads, use_smoothing,
                              {attr(xa, "nl_scale_base"), attr(xa, "nl_scale_factor", 1), attr(ya, "nl_scale_base"), attr(ya, "nl_scale_factor", 1)});
    // graph.stretch(get_x_unit_size(), 0, about_point=ORIGIN).stretch(get_y_unit_size(), 1, about_point=ORIGIN).shift(get_origin()):
    // the curve does not follow a rotation of the axes
    auto unit_size = [](const VMobject& axis) {  // get_length() / (x_range[1] - x_range[0])
        Vec3 s, e;
        line_ends(axis, s, e);
        return (e - s).norm() / (attr(axis, "x_max") - attr(axis, "x_min"));
    };
    double ux = unit_size(xa), uy = unit_size(ya);
    Vec3 origin = coords_to_point(cs, 0, 0);
    g->apply_points([&](const Vec3& p) { return Vec3{p.x * ux, p.y * uy, p.z} + origin; });
    return g;
}

MobPtr axes_plot_line_graph(const VMobject& cs, const std::vector<double>& x, const std::vector<double>& y, const std::vector<double>& z,
                            const Color& line_color, bool add_vertex_dots, double vertex_dot_radius) {
    if (x.size() != y.size() || (!z.empty() && z.size() != x.size())) throw std::runtime_error("plot_line_graph: x_values and y_values differ in length");
    // coords_to_point for every vertex, with the ends and the range of each axis read once (thousands of vertices are usual).
    // The arithmetic is that of number_to_point, term by term, so the points are the same to the last bit.
    struct Ends {
        Vec3 s, e;
        double lo = 0, hi = 1, base = 0, factor = 1;
        explicit Ends(const VMobject& line) {
            line_ends(line, s, e);
            lo = attr(line, "x_min"); hi = attr(line, "x_max", 1);
            base = attr(line, "nl_scale_base"); factor = attr(line, "nl_scale_factor", 1);
        }
        Vec3 at(double v) const { v = scale_inverse(base, factor, v); return np_interpolate(s, e, hi == lo ? 0 : (v - lo) / (hi - lo)); }
    };
    const VMobject& xa = need_axis(cs, 0);
    const VMobject *ya = axis_of(cs, 1), *za = axis_of(cs, 2);
    Ends ex(xa), ey(ya ? *ya : xa), ez(za ? *za : xa);
    std::vector<Vec3> vertices;
    vertices.reserve(x.size());
    for (size_t i = 0; i < x.size(); ++i) {
        double zi = z.empty() ? 0 : z[i];
        Vec3 origin = ex.at(origin_shift(xa)), p = ex.at(x[i]);
        if (ya && !std::isnan(y[i])) p = p + (ey.at(y[i]) - origin);
        if (za && !std::isnan(zi)) p = p + (ez.at(zi) - origin);
        vertices.push_back(p);
    }
    auto dict = VMobject::make("VDict");
    auto line = VMobject::make("VGroup");
    line->stroke_color = line->fill_color = line_color;
    line->set_points_as_corners(vertices);
    dict->add(line);
    dict->dict_keys = {"line_graph"};  // line_graph["line_graph"], line_graph["vertex_dots"]
    if (add_vertex_dots) {
        auto dots = VGroup();
        for (auto& v : vertices) dots->add(Dot(v, vertex_dot_radius));
        dict->add(dots);
        dict->dict_keys.push_back("vertex_dots");
    }
    return dict;
}

double angle_of_tangent(const VMobject& graph, double x, double dx) {
    // angle_of_vector(i2gc(x + dx) - i2gc(x)), i2gc(x) = (x, underlying_function(x))
    auto& f = need_function(graph);
    double x1 = x + dx;
    return std::atan2(f(x1) - f(x), x1 - x);
}

MobPtr axes_plot_derivative(const MobPtr& cs, const VMobject& graph, const std::vector<double>& x_range, bool use_smoothing,
                            const std::vector<double>& discontinuities, double dt) {
    auto f = need_function(graph);
    // slope_of_tangent: tan(angle_of_tangent(x, graph)) with dx = 1e-8
    auto g = axes_plot(cs, [f](double x) { double x1 = x + 1e-8; return std::tan(std::atan2(f(x1) - f(x), x1 - x)); }, x_range, use_smoothing,
                       discontinuities, dt);
    g->stroke_color = g->fill_color = C("GREEN");
    return g;
}

MobPtr axes_plot_antiderivative(const MobPtr& cs, const VMobject& graph, double y_intercept, int samples, const std::vector<double>& x_range,
                                bool use_smoothing, const std::vector<double>& discontinuities, double dt) {
    auto f = need_function(graph);
    samples = std::max(2, samples);
    return axes_plot(cs, [f, y_intercept, samples](double x) {
        double sum = 0, step = x / (samples - 1), prev = f(0);  // np.trapezoid over np.linspace(0, x, samples)
        for (int i = 1; i < samples; ++i) {
            double cur = f(step * i);
            sum += (prev + cur) / 2 * step;
            prev = cur;
        }
        return sum + y_intercept;
    }, x_range, use_smoothing, discontinuities, dt);
}

static void set_colors(VMobject& m, const std::vector<Color>& colors) {
    if (colors.empty()) return;
    m.fill_color = m.stroke_color = colors[0];
    m.fill_gradient = m.stroke_gradient = colors.size() > 1 ? colors : std::vector<Color>{};
}

MobPtr axes_get_area(const VMobject& cs, const VMobject& graph, const std::vector<double>& x_range, const std::vector<Color>& colors,
                     double opacity, const VMobject* bounded) {
    if (!graph.curve) throw std::runtime_error("get_area needs a graph made by axes.plot(...)");
    double a = x_range.size() >= 2 ? x_range[0] : attr(graph, "t_min"), b = x_range.size() >= 2 ? x_range[1] : attr(graph, "t_max");
    if (bounded) {
        if (!bounded->curve) throw std::runtime_error("get_area: bounded_graph must be made by axes.plot(...)");
        a = std::max(a, attr(*bounded, "t_min"));
        b = std::min(b, attr(*bounded, "t_max"));
    }
    auto part = [&](const VMobject& g) {
        std::vector<Vec3> pts = {(*g.curve)(a)};
        for (auto& p : g.points) { double x = point_to_coords(cs, p).x; if (a <= x && x <= b) pts.push_back(p); }
        pts.push_back((*g.curve)(b));
        return pts;
    };
    std::vector<Vec3> points;
    if (!bounded) {
        points.push_back(coords_to_point(cs, a));  // c2p(a): a point of the x axis
        for (auto& p : part(graph)) points.push_back(p);
        points.push_back(coords_to_point(cs, b));
    } else {
        points = part(graph);
        auto other = part(*bounded);
        points.insert(points.end(), other.rbegin(), other.rend());
    }
    auto m = Polygon(points);
    m->set_opacity(opacity);
    set_colors(*m, colors.empty() ? std::vector<Color>{C("BLUE"), C("GREEN")} : colors);
    return m;
}

MobPtr axes_riemann_rectangles(const VMobject& cs, const VMobject& graph, const RiemannConfig& c, const VMobject* bounded) {
    // with an x_range any mobject will do (input_to_graph_point searches it); without one Manim reads graph.t_min
    if (!graph.curve && c.x_range.size() < 2) throw std::runtime_error("get_riemann_rectangles needs a graph made by axes.plot(...), or an x_range");
    if (c.dx == 0) throw std::runtime_error("get_riemann_rectangles: dx must not be 0");  // numpy: ZeroDivisionError; a negative dx is an empty or reversed arange
    double lo, hi;
    if (c.x_range.size() >= 2) { lo = c.x_range[0]; hi = c.x_range[1]; }
    else if (!bounded) { lo = attr(graph, "t_min"); hi = attr(graph, "t_max"); }
    else { lo = std::max(attr(graph, "t_min"), attr(*bounded, "t_min")); hi = std::min(attr(graph, "t_max"), attr(*bounded, "t_max")); }
    long n = std::max(0L, (long)std::ceil((hi - lo) / c.dx));  // np.arange(lo, hi, dx)
    if (n == 0) return VGroup();
    auto colors = color_gradient(c.colors.empty() ? std::vector<Color>{C("BLUE"), C("GREEN")} : c.colors, (size_t)n);
    auto group = VGroup();
    const VMobject* ya = axis_of(cs, 1);
    // _origin_shift(self.y_range): of the range as written, not of the scaled one (a LogBase axis from 1 has its base line at "1")
    double y_origin = !ya ? 0 : attr(*ya, "x_min") > 0 ? attr(*ya, "x_min") : attr(*ya, "x_max") < 0 ? attr(*ya, "x_max") : 0;
    double delta = (lo + c.dx) - lo;  // numpy fills arange with first + k * (second - first)
    for (long k = 0; k < n; ++k) {
        double x = lo + k * delta;
        double sample = c.input_sample_type == "right" ? x + c.dx : c.input_sample_type == "center" ? x + 0.5 * c.dx : x;
        Vec3 graph_point = input_to_graph_point(cs, sample, graph);
        double y_point = bounded ? need_function(*bounded)(x) : y_origin;
        Vec3 p1 = coords_to_point(cs, x, y_point), p2 = coords_to_point(cs, x + c.width_scale_factor * c.dx, y_point);
        Vec3 mn{std::min({p1.x, p2.x, graph_point.x}), std::min({p1.y, p2.y, graph_point.y}), 0};
        Vec3 mx{std::max({p1.x, p2.x, graph_point.x}), std::max({p1.y, p2.y, graph_point.y}), 0};
        auto rect = Rectangle(mx.x - mn.x, mx.y - mn.y);  // Rectangle().replace(points, stretch=True)
        rect->move_to((mn + mx) * 0.5);
        Color color = colors[(size_t)k];
        if (point_to_coords(cs, graph_point).y < y_point && c.show_signed_area) color = Color{1 - color.r, 1 - color.g, 1 - color.b, color.a};
        rect->fill_color = color;
        rect->fill_opacity = c.fill_opacity;
        rect->stroke_color = c.blend ? color : c.stroke_color;
        rect->stroke_width = c.stroke_width;
        group->add(rect);
    }
    return group;
}

MobPtr axes_graph_label(const VMobject& cs, const VMobject& graph, const MobPtr& label, double x_val, const Vec3& direction, double buff,
                        const Color* color, bool dot, const std::function<MobPtr(const Vec3&)>& make_dot) {
    auto m = label;
    m->set_color(color ? *color : graph.get_color());
    Vec3 point;
    if (std::isnan(x_val)) {  // search from right to left
        const VMobject& xa = need_axis(cs, 0);
        double lo = attr(xa, "x_min"), hi = attr(xa, "x_max");
        for (int i = 0; i < 100; ++i) {
            point = input_to_graph_point(cs, hi + (lo - hi) * i / 99.0, graph);
            if (point.y < FRAME_Y_RADIUS) break;
        }
    } else point = input_to_graph_point(cs, x_val, graph);
    next_to_point(*m, point, direction, buff);
    shift_onto_screen(*m);
    if (dot) {
        m->add(make_dot ? make_dot(point) : Dot(point));
        m->submobjects.back()->attrs["part_dot"] = 1;  // label_object.dot
    }
    return m;
}

MobPtr axes_axis_label(const VMobject& cs, int dim, const MobPtr& label, const Vec3* edge, const Vec3* direction, double buff,
                       const double* rotation, const Vec3* rotation_axis) {
    bool three = axis_of(cs, 2) != nullptr;
    Vec3 e = edge ? *edge : dim == 2 ? OUT : UR;
    Vec3 d = direction ? *direction : dim == 2 ? RIGHT : dim == 1 && !three ? UP * 0.5 + RIGHT : UR;
    auto m = label;
    next_to_point(*m, need_axis(cs, dim).get_critical_point(e), d, buff);
    shift_onto_screen(*m, 0.25);
    // ThreeDAxes.get_y_axis_label / get_z_axis_label: rotation (PI / 2), rotation_axis (OUT / RIGHT)
    if (three && dim == 1) m->rotate(rotation ? *rotation : PI / 2, rotation_axis ? *rotation_axis : OUT);
    if (dim == 2) m->rotate(rotation ? *rotation : PI / 2, rotation_axis ? *rotation_axis : RIGHT);
    return m;
}

MobPtr axes_axis_labels(const VMobject& cs, const MobPtr& x_label, const MobPtr& y_label, const MobPtr& z_label) {
    auto g = VGroup({axes_axis_label(cs, 0, x_label), axes_axis_label(cs, 1, y_label)});
    if (axis_of(cs, 2) && z_label) g->add(axes_axis_label(cs, 2, z_label));
    return g;
}

Vec3 axes_axis_projection(const VMobject& cs, int index, const Vec3& point) {
    Vec3 s, e;
    line_ends(need_axis(cs, index), s, e);
    Vec3 u = (e - s).normalized();
    return s + u * (point - s).dot(u);
}

MobPtr axes_line_to_point(const VMobject& cs, int index, const Vec3& point, bool dashed, double dash_length, double dashed_ratio, double buff,
                          double path_arc) {
    const VMobject& axis = need_axis(cs, index);
    Vec3 s, e;
    line_ends(axis, s, e);
    Vec3 u = (e - s).normalized(), foot = s + u * (point - s).dot(u);  // axis.get_projection(point)
    auto line = dashed ? DashedLine(foot, point, dash_length, dashed_ratio, buff, path_arc) : Line(foot, point, buff, path_arc);  // line_config
    for (auto* m : line->family()) { m->stroke_color = m->fill_color = Color{1, 1, 1, 1}; m->stroke_width = 2; }
    return line;
}

MobPtr axes_vertical_lines_to_graph(const VMobject& cs, const VMobject& graph, const std::vector<double>& x_range, int num_lines,
                                    const AxisLineMaker& line) {
    const VMobject& xa = need_axis(cs, 0);
    double lo = x_range.size() >= 2 ? x_range[0] : attr(xa, "x_min"), hi = x_range.size() >= 2 ? x_range[1] : attr(xa, "x_max");
    auto g = VGroup();
    double step = num_lines > 1 ? (hi - lo) / (num_lines - 1.0) : 0;  // np.linspace: k * step + start, and the last one is stop itself
    for (int i = 0; i < num_lines; ++i) {
        Vec3 point = input_to_graph_point(cs, num_lines > 1 && i == num_lines - 1 ? hi : i * step + lo, graph);
        g->add(line ? line(point) : axes_line_to_point(cs, 0, point));
    }
    return g;
}

MobPtr axes_T_label(const VMobject& cs, double x_val, const VMobject& graph, const MobPtr& label, const Color* label_color,
                    double triangle_size, const Color& triangle_color, const Color& line_color, bool dashed, const AxisLineMaker& maker) {
    auto group = VGroup();
    auto triangle = RegularPolygon(3, 1, PI / 2);
    triangle->stroke_width = 0;
    triangle->set_fill(triangle_color, 1);
    if (triangle->height() > 1e-12) triangle->scale(triangle_size / triangle->height());
    triangle->shift(coords_to_point(cs, x_val, 0) - triangle->get_critical_point(UP));
    if (label) {
        auto t = label;
        if (label_color) t->set_color(*label_color);
        t->next_to(*triangle, DOWN);
        group->add(t);
    }
    Vec3 on_graph = input_to_graph_point(cs, x_val, graph);
    auto line = maker ? maker(on_graph) : axes_line_to_point(cs, 0, on_graph, dashed);
    if (!maker) for (auto* m : line->family()) m->stroke_color = m->fill_color = line_color;
    group->add(triangle);
    group->add(line);
    return group;
}

MobPtr axes_secant_slope_group(const VMobject& cs, double x, const VMobject& graph, const SecantConfig& c) {
    const VMobject& xa = need_axis(cs, 0);
    double dx = c.dx != 0 ? c.dx : (attr(xa, "x_max") - attr(xa, "x_min")) / 10;
    Vec3 p1 = input_to_graph_point(cs, x, graph), p2 = input_to_graph_point(cs, x + dx, graph), interim{p2.x, p1.y, 0};
    auto group = VGroup();
    auto dx_line = Line(p1, interim), df_line = Line(interim, p2);
    dx_line->set_color(c.dx_line_color);
    df_line->set_color(c.dy_line_color ? *c.dy_line_color : graph.get_color());
    group->add(dx_line);
    group->add(df_line);
    dx_line->attrs["part_dx_line"] = 1;  // group.dx_line, group.df_line... (object_part finds them by these marks)
    df_line->attrs["part_df_line"] = 1;
    auto labels = VGroup();
    MobPtr dxl, dfl;
    if (c.dx_label) { dxl = c.dx_label; labels->add(dxl); group->add(dxl); dxl->attrs["part_dx_label"] = 1; }
    if (c.dy_label) { dfl = c.dy_label; labels->add(dfl); group->add(dfl); dfl->attrs["part_df_label"] = 1; }
    if (!labels->submobjects.empty()) {
        double max_width = 0.8 * dx_line->width(), max_height = 0.8 * df_line->height();
        if (labels->width() > max_width && labels->width() > 1e-12) labels->scale(max_width / labels->width());
        if (labels->height() > max_height && labels->height() > 1e-12) labels->scale(max_height / labels->height());
    }
    double sign = dx > 0 ? 1 : dx < 0 ? -1 : 0;
    if (dxl) { dxl->next_to(*dx_line, DOWN * sign, dxl->height() / 2); dxl->set_color(dx_line->get_color()); }
    if (dfl) { dfl->next_to(*df_line, RIGHT * sign, dfl->height() / 2); dfl->set_color(df_line->get_color()); }
    if (c.include_secant_line) {
        auto secant = Line(p1, p2);
        secant->set_color(c.secant_line_color);
        double len = (p2 - p1).norm();
        if (len > 1e-12) secant->scale(c.secant_line_length / len);
        secant->attrs["part_secant_line"] = 1;
        group->add(secant);
    }
    return group;
}

bool axes_add_coordinates(VMobject& cs) {
    const std::string& t = cs.type_name;
    if (t != "Axes" && t != "ThreeDAxes" && t != "NumberPlane" && t != "ComplexPlane") return false;
    for (int dim = 0; dim < 3; ++dim) {
        auto* axis = const_cast<VMobject*>(axis_of(cs, dim));
        if (!axis) continue;
        // axis.add_numbers(): the font size, buffer, direction and exclusions the axis was configured with
        // (ComplexPlane: the imaginary numbers carry the unit i)
        if (number_line_add_custom_labels(*axis)) continue;  // values is None and axis.scaling.custom_labels
        number_line_add_numbers(*axis, nullptr, nullptr, -1, -1, t == "ComplexPlane" && dim == 1 ? "i" : "");
    }
    return true;
}


// SampleSpace.add_title: Tex(title), no wider than the space, above it
void sample_space_add_title(VMobject& space, const std::string& title, double buff) {
    auto t = Tex({title});
    if (t->width() > space.width()) t->scale(space.width() / t->width());  // title_mob.width = self.width
    t->next_to(space, UP, buff);
    t->attrs["title"] = 1;
    space.add(t);
}

// SampleSpace.get_side / top / bottom_braces_and_labels: a Brace and a MathTex label for every part; the group of the parts keeps
// them as `braces` and `labels` (add_braces_and_labels puts them into the space)
MobPtr sample_space_braces_and_labels(VMobject& space, bool horizontal, const std::vector<std::string>& labels, const Vec3& direction,
                                      double buff, double label_scale) {
    const char* which = horizontal ? "horizontal_parts" : "vertical_parts";
    MobPtr parts;
    for (auto& x : space.submobjects) if (x->attrs.count(which)) parts = x;
    if (!parts) throw std::runtime_error(std::string("SampleSpace has no ") + which + " (call divide_" + (horizontal ? "horizontally" : "vertically") + " first)");
    auto label_mobs = VGroup(), braces = VGroup();
    for (size_t i = 0; i < labels.size() && i < parts->submobjects.size(); ++i) {
        auto brace = Brace(*parts->submobjects[i], direction, buff);
        auto label = MathTex({labels[i]});
        label->scale(label_scale);
        label->next_to(*brace, direction, buff);
        braces->add(brace);
        label_mobs->add(label);
    }
    parts->hidden_parts["braces"] = braces;
    parts->hidden_parts["labels"] = label_mobs;
    return VGroup({braces, label_mobs});
}

// SampleSpace.add_braces_and_labels: the braces and labels of the divisions that have them
void sample_space_add_braces_and_labels(VMobject& space) {
    for (const char* which : {"horizontal_parts", "vertical_parts"}) {
        MobPtr parts;
        for (auto& x : space.submobjects) if (x->attrs.count(which)) parts = x;
        if (!parts) continue;
        for (const char* sub : {"braces", "labels"}) {
            auto it = parts->hidden_parts.find(sub);
            if (it != parts->hidden_parts.end()) space.add(it->second);
        }
    }
}

}  // namespace mc
