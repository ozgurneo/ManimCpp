#include "graphing.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cerrno>
#include <cstdint>
#include <cstdio>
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
        int places = 0;
        double st = c.radius_step;
        while (places < 8 && std::abs(st - std::nearbyint(st)) > 1e-9) { st *= 10; ++places; }
        xo.num_decimal_places = yo.num_decimal_places = places;
    }
    auto x = NumberLine(xo), y = NumberLine(yo);

    int ratio = std::max(1, c.faded_line_ratio);
    double rstep = c.radius_step / ratio, astep = TAU / azimuth_step / ratio;
    auto lines = VGroup(), faded = VGroup(), circles = VGroup(), faded_circles = VGroup();
    long nr = (long)std::ceil((R + rstep) / rstep - 1e-9), na = (long)std::ceil(TAU / astep - 1e-9);
    for (long k = 0; k < nr; ++k) (k % ratio == 0 ? circles : faded_circles)->add(Circle(k * rstep * unit));
    for (long k = 0; k < na; ++k) {
        auto l = Line(ORIGIN, RIGHT * (R * unit));
        l->rotate(k * astep + c.azimuth_offset, OUT, ORIGIN);
        (k % ratio == 0 ? lines : faded)->add(l);
    }
    for (auto& m : circles->submobjects) lines->add(m);
    for (auto& m : faded_circles->submobjects) faded->add(m);
    PlaneLineStyle faded_style = c.has_faded ? c.faded : PlaneLineStyle{c.background.color, c.background.width * 0.5, c.background.opacity * 0.5};
    for (auto* m : lines->family()) { m->stroke_color = c.background.color; m->stroke_width = c.background.width; m->stroke_opacity = c.background.opacity; }
    for (auto* m : faded->family()) { m->stroke_color = faded_style.color; m->stroke_width = faded_style.width; m->stroke_opacity = faded_style.opacity; }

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
    plane.add(VGroup({labels}));
    return true;
}

// ------------------------------------------------------------------ BarChart, SampleSpace
MobPtr BarChart(const std::vector<double>& values, const std::vector<std::string>& bar_names, std::vector<double> y_range,
                double x_length, double y_length, const std::vector<Color>& bar_colors, double bar_width, double bar_fill_opacity,
                double bar_stroke_width, const std::function<void(NumberLineOptions&, int)>& configure) {
    if (values.empty()) throw std::runtime_error("BarChart: values is empty");
    if (bar_names.size() > values.size()) throw std::runtime_error("BarChart: bar_names has more names than there are values");
    double n = (double)values.size();
    double vmax = *std::max_element(values.begin(), values.end()), vmin = *std::min_element(values.begin(), values.end());
    if (y_length <= 0) y_length = 2 * FRAME_Y_RADIUS - 4;
    double step = std::round(vmax / y_length * 100) / 100;
    if (y_range.size() < 2) y_range = {std::min(0.0, vmin), std::max(0.0, vmax), step};
    else if (y_range.size() == 2) y_range.push_back(step);
    if (y_range[2] <= 0 || y_range[1] <= y_range[0]) throw std::runtime_error("BarChart: y_range is empty (are all values 0 or negative?)");
    if (x_length <= 0) x_length = std::min(n, 2 * FRAME_X_RADIUS - 2);

    // x_axis_config = {"font_size": 24, "label_constructor": Tex}, y_axis_config = {"include_numbers": True}, tips=False,
    // then the caller's x_axis_config / y_axis_config / axis_config (Axes._update_default_configs)
    NumberLineOptions xo, yo;
    xo.x_min = 0; xo.x_max = n; xo.x_step = 1; xo.length = x_length; xo.include_tip = false; xo.exclude_origin_tick = true;
    xo.numbers_to_exclude = {0}; xo.num_decimal_places = 0; xo.font_size = 24;
    yo = xo;
    yo.x_min = y_range[0]; yo.x_max = y_range[1]; yo.x_step = y_range[2]; yo.length = y_length; yo.font_size = 36;
    yo.rotation = PI / 2; yo.label_direction = LEFT; yo.include_numbers = true;
    yo.num_decimal_places = 0;  // _decimal_places_from_step
    for (double st = y_range[2]; yo.num_decimal_places < 8 && std::abs(st - std::nearbyint(st)) > 1e-9; st *= 10) ++yo.num_decimal_places;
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
void bar_chart_change_values(VMobject& chart, const std::vector<double>& values, bool update_colors) {
    if (chart.type_name != "BarChart" || chart.submobjects.empty() || !chart.attrs.count("chart_ux"))
        throw std::runtime_error("change_bar_values() needs a BarChart");
    auto& a = chart.attrs;
    auto& bars = chart.submobjects[0]->submobjects;
    auto c2p = [&](double x, double y) { return Vec3{a["chart_ox"] + x * a["chart_ux"], a["chart_oy"] + y * a["chart_uy"], 0}; };
    size_t count = (size_t)a["chart_values"];
    (void)update_colors;  // the colours of the bars stay what the gradient gave them (a made-again bar takes its old colour)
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
            made->fill_color = bar->fill_color; made->stroke_color = bar->stroke_color;
            made->shift(c2p((double)i + 0.5, 0) - made->get_critical_point(value >= 0 ? DOWN : UP));
            bar = made;
        }
    }
    for (size_t i = 0; i < values.size(); ++i) a["value_" + std::to_string(i)] = values[i];  // self.values[:len(values)] = values
    a["chart_values"] = std::max<double>((double)count, (double)values.size());
}

// BarChart.get_bar_labels: the value of every bar, above it (below for a negative one)
MobPtr bar_chart_labels(const VMobject& chart, const Color* color, double font_size, double buff, bool math_tex) {
    if (chart.type_name != "BarChart" || chart.submobjects.empty() || !chart.attrs.count("chart_ux"))
        throw std::runtime_error("get_bar_labels() needs a BarChart");
    auto labels = VGroup();
    auto& bars = chart.submobjects[0]->submobjects;
    size_t count = (size_t)chart.attrs.at("chart_values");
    for (size_t i = 0; i < bars.size() && i < count; ++i) {
        double value = chart.attrs.at("value_" + std::to_string(i));
        char buf[64];
        if (value == std::floor(value) && std::abs(value) < 1e15) std::snprintf(buf, sizeof buf, "%.0f", value);  // str(value) of an int
        else std::snprintf(buf, sizeof buf, "%.15g", value);
        auto label = math_tex ? MathTex({buf}) : Tex({buf});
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
    double random() {
        step();
        uint64_t x = state_hi ^ state_lo;
        unsigned rot = (unsigned)(state_hi >> 58);
        uint64_t out = (x >> rot) | (x << ((64 - rot) & 63));
        return (double)(out >> 11) * (1.0 / 9007199254740992.0);
    }
};
}  // namespace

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

    VP at(double x, double y) const { return {x, y, fn.number(x, y)}; }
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
        double df1 = fn.number(p1.x * (1 - dt) + p2.x * dt, p1.y * (1 - dt) + p2.y * dt);
        double df2 = fn.number(p1.x * dt + p2.x * (1 - dt), p1.y * dt + p2.y * (1 - dt));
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
                        bool use_smoothing) {
    if (xr.size() < 2) xr = {-FRAME_X_RADIUS, FRAME_X_RADIUS};
    if (yr.size() < 2) yr = {-FRAME_Y_RADIUS, FRAME_Y_RADIUS};
    if (xr[1] <= xr[0] || yr[1] <= yr[0]) throw std::runtime_error("ImplicitFunction: empty range");
    std::string key = "ImplicitFunction\n" + func + "\n" + key_of(xr) + key_of(yr) + key_of({(double)min_depth, (double)max_quads, use_smoothing ? 1.0 : 0.0});
    return cached(key, [&] {
        Lambda fn(func);
        if (fn.arity() != 2) throw std::runtime_error("ImplicitFunction: func must take two arguments (lambda x, y: ...)");
        Isoline iso{fn, (xr[1] - xr[0]) / 1000, (yr[1] - yr[0]) / 1000, {}, {}, {}};
        Cell* root = iso.build_tree(xr[0], yr[0], xr[1], yr[1], std::clamp(min_depth, 0, 10), max_quads);
        iso.inside(root);
        auto m = VMobject::make("ImplicitFunction");
        for (auto& curve : iso.trace()) {
            if (curve.size() < 2) continue;
            VMobject part;
            part.set_points_as_corners(curve);
            m->points.insert(m->points.end(), part.points.begin(), part.points.end());
        }
        if (use_smoothing) m->make_smooth();
        return m;
    });
}

// ------------------------------------------------------------------ LabeledPolygram
Vec3 polylabel(const std::vector<std::vector<Vec3>>& rings_in, double precision, double* radius) {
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
            double t = len2 > 0 ? std::clamp(((x - s.x0) * dx + (y - s.y0) * dy) / len2, 0.0, 1.0) : 0;
            best = std::min(best, std::hypot(s.x0 + dx * t - x, s.y0 + dy * t - y));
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
    // Manim's queue hands out the cell with the smallest distance first
    auto later = [](const Cell& a, const Cell& b) { return a.d > b.d; };
    std::vector<Cell> queue;
    auto push = [&](const Cell& c) { queue.push_back(c); std::push_heap(queue.begin(), queue.end(), later); };
    for (double y = miny; y < maxy; y += s)
        for (double x = minx; x < maxx; x += s) push(cell(x + h, y + h, h));
    Cell best = cell(cx, cy, 0), box = cell((minx + maxx) / 2, (miny + maxy) / 2, 0);
    if (box.d > best.d) best = box;
    while (!queue.empty()) {
        std::pop_heap(queue.begin(), queue.end(), later);
        Cell c = queue.back();
        queue.pop_back();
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
namespace {
// networkx.rescale_layout: centred, the largest coordinate becomes `scale`
void rescale_layout(std::vector<Vec3>& pos, double scale) {
    if (pos.empty()) return;
    Vec3 mean;
    for (auto& p : pos) mean += p;
    mean = mean / (double)pos.size();
    double lim = 0;
    for (auto& p : pos) { p -= mean; lim = std::max({lim, std::abs(p.x), std::abs(p.y)}); }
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
    if (!t.empty() && t[0] == '(') { for (auto& p : list_items(t)) out.push_back(unquote(p)); }
    else out.push_back(unquote(t));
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

std::vector<Vec3> circular_layout(size_t n, double scale) {
    std::vector<Vec3> pos(n);
    for (size_t i = 0; i < n; ++i) pos[i] = n == 1 ? Vec3() : Vec3{std::cos(TAU * i / n), std::sin(TAU * i / n), 0};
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
    for (auto& [key, layer] : layers) {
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
    if (cfg_has(*in.cfg, "seed")) {
        LegacyRandom rng((uint32_t)cfg_num(*in.cfg, "seed", 0));
        for (auto& p : pos) { p.x = rng.rand(); p.y = rng.rand(); }
    } else {  // Manim's start is random without a seed; evaluation here must give the same picture every time
        Pcg64 rng(0);
        for (auto& p : pos) { p.x = rng.random(); p.y = rng.random(); }
    }
    int iterations = (int)cfg_num(*in.cfg, "iterations", 50);
    double threshold = cfg_num(*in.cfg, "threshold", 1e-4), k = cfg_num(*in.cfg, "k", std::sqrt(1.0 / n));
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
            if (length < 0.01) length = 0.1;
            Vec3 step = disp[i] * (t / length);
            pos[i] += step;
            moved += step.dot(step);
        }
        t -= dt;
        if (std::sqrt(moved) / n < threshold) break;
    }
    rescale_layout(pos, in.scale);
    return pos;
}

// the eigenvectors of a symmetric matrix (Jacobi rotations)
void jacobi_eigen(std::vector<std::vector<double>> a, std::vector<double>& values, std::vector<std::vector<double>>& vectors) {
    size_t n = a.size();
    vectors.assign(n, std::vector<double>(n, 0.0));
    for (size_t i = 0; i < n; ++i) vectors[i][i] = 1;
    for (int sweep = 0; sweep < 100; ++sweep) {
        double off = 0;
        for (size_t i = 0; i < n; ++i) for (size_t j = i + 1; j < n; ++j) off += a[i][j] * a[i][j];
        if (off < 1e-22) break;
        for (size_t p = 0; p < n; ++p)
            for (size_t q = p + 1; q < n; ++q) {
                if (std::abs(a[p][q]) < 1e-300) continue;
                double theta = (a[q][q] - a[p][p]) / (2 * a[p][q]);
                double t = (theta >= 0 ? 1 : -1) / (std::abs(theta) + std::sqrt(theta * theta + 1));
                double c = 1 / std::sqrt(t * t + 1), s = t * c;
                for (size_t k = 0; k < n; ++k) {
                    double akp = a[k][p], akq = a[k][q];
                    a[k][p] = c * akp - s * akq; a[k][q] = s * akp + c * akq;
                }
                for (size_t k = 0; k < n; ++k) {
                    double apk = a[p][k], aqk = a[q][k];
                    a[p][k] = c * apk - s * aqk; a[q][k] = s * apk + c * aqk;
                }
                for (size_t k = 0; k < n; ++k) {
                    double vkp = vectors[k][p], vkq = vectors[k][q];
                    vectors[k][p] = c * vkp - s * vkq; vectors[k][q] = s * vkp + c * vkq;
                }
            }
    }
    values.resize(n);
    for (size_t i = 0; i < n; ++i) values[i] = a[i][i];
}

// networkx.spectral_layout: the eigenvectors of the Laplacian that belong to the two smallest non-zero eigenvalues
// (their sign is arbitrary in networkx as well)
std::vector<Vec3> spectral_layout(const LayoutInput& in) {
    size_t n = in.names.size();
    std::vector<Vec3> pos(n);
    if (n <= 2) return pos;  // networkx: no scaling for one or two vertices
    std::vector<std::vector<double>> L(n, std::vector<double>(n, 0.0));
    for (auto& e : in.edges) {
        if (e.first == e.second) continue;
        L[e.first][e.second] = L[e.second][e.first] = -1;
    }
    for (size_t i = 0; i < n; ++i) { double d = 0; for (size_t j = 0; j < n; ++j) if (j != i) d -= L[i][j]; L[i][i] = d; }
    std::vector<double> values;
    std::vector<std::vector<double>> vectors;
    jacobi_eigen(L, values, vectors);
    std::vector<size_t> order(n);
    for (size_t i = 0; i < n; ++i) order[i] = i;
    std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) { return values[a] < values[b]; });
    for (size_t i = 0; i < n; ++i) { pos[i].x = vectors[i][order[1]]; pos[i].y = vectors[i][order[2]]; }
    rescale_layout(pos, in.scale);
    return pos;
}

// networkx.kamada_kawai_layout: L-BFGS on the stress energy, started from the circular layout
std::vector<Vec3> kamada_kawai_layout(const LayoutInput& in) {
    size_t n = in.names.size();
    std::vector<Vec3> pos = circular_layout(n, 1);
    if (n <= 1) return pos;
    std::vector<std::vector<double>> dist(n, std::vector<double>(n, 1e6));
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
    std::vector<std::vector<double>> inv(n, std::vector<double>(n));
    for (size_t i = 0; i < n; ++i) for (size_t j = 0; j < n; ++j) inv[i][j] = 1.0 / (dist[i][j] + (i == j ? 1e-3 : 0.0));
    const double meanweight = 1e-3;
    auto cost = [&](const std::vector<double>& x, std::vector<double>& grad) {
        double c = 0;
        grad.assign(2 * n, 0.0);
        for (size_t i = 0; i < n; ++i)
            for (size_t j = 0; j < n; ++j) {
                if (i == j) continue;
                double dx = x[2 * i] - x[2 * j], dy = x[2 * i + 1] - x[2 * j + 1];
                double sep = std::hypot(dx, dy), off = sep * inv[i][j] - 1.0;
                c += 0.5 * off * off;
                if (sep == 0) continue;
                double f = inv[i][j] * off / sep;
                grad[2 * i] += dx * f; grad[2 * i + 1] += dy * f;
                grad[2 * j] -= dx * f; grad[2 * j + 1] -= dy * f;
            }
        double sx = 0, sy = 0;
        for (size_t i = 0; i < n; ++i) { sx += x[2 * i]; sy += x[2 * i + 1]; }
        c += 0.5 * meanweight * (sx * sx + sy * sy);
        for (size_t i = 0; i < n; ++i) { grad[2 * i] += meanweight * sx; grad[2 * i + 1] += meanweight * sy; }
        return c;
    };
    std::vector<double> x(2 * n), g, xn, gn;
    for (size_t i = 0; i < n; ++i) { x[2 * i] = pos[i].x; x[2 * i + 1] = pos[i].y; }
    double f = cost(x, g);
    std::vector<std::vector<double>> S, Y;
    auto dotp = [](const std::vector<double>& a, const std::vector<double>& b) { double s = 0; for (size_t i = 0; i < a.size(); ++i) s += a[i] * b[i]; return s; };
    for (int iter = 0; iter < 1000; ++iter) {
        double gmax = 0;
        for (double v : g) gmax = std::max(gmax, std::abs(v));
        if (gmax < 1e-5) break;
        std::vector<double> d = g, alpha(S.size());  // two-loop recursion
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
        double slope = dotp(g, d);
        if (slope >= 0) { S.clear(); Y.clear(); d = g; for (double& v : d) v = -v; slope = -dotp(g, g); }
        double step = S.empty() ? std::min(1.0, 1.0 / std::max(gmax, 1e-12)) : 1.0, fn = f;
        int tries = 0;
        for (; tries < 40; ++tries) {
            xn = x;
            for (size_t k = 0; k < x.size(); ++k) xn[k] += step * d[k];
            fn = cost(xn, gn);
            if (fn <= f + 1e-4 * step * slope) break;
            step *= 0.5;
        }
        if (tries == 40) break;
        std::vector<double> s(x.size()), y(x.size());
        for (size_t k = 0; k < x.size(); ++k) { s[k] = xn[k] - x[k]; y[k] = gn[k] - g[k]; }
        if (dotp(s, y) > 1e-12) { S.push_back(s); Y.push_back(y); if (S.size() > 10) { S.erase(S.begin()); Y.erase(Y.begin()); } }
        double drop = f - fn;
        x = xn; g = gn; f = fn;
        if (drop <= 2.2e-9 * std::max(std::abs(f), 1.0)) break;
    }
    for (size_t i = 0; i < n; ++i) pos[i] = Vec3{x[2 * i], x[2 * i + 1], 0};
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
                if (e.state == 2 && freeslot < 0) freeslot = (long)j;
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
    if (parts.size() == 1) for (size_t i = 0; i < n && vi < 0; ++i) if (same_name(info->vertices[i], parts[0])) vi = (long)i;
    if (parts.size() == 2)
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
        if (dir.norm() == 0) { edge.points = Line(u.get_center(), v.get_center())->points; if (tip) edge.add(tip); continue; }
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
    bool any_labels = c.labels || !c.label_mobjects.empty();
    MobPtr label;
    auto lm = c.label_mobjects.find(name);
    if (lm != c.label_mobjects.end()) {
        const auto& spec = lm->second;
        label = spec[0] == "Text" ? Text(spec[1]) : spec[0] == "Tex" ? Tex({spec[1]}) : MathTex({spec[1]});
        if (!spec[2].empty()) label->set_color(parse_color(spec[2]));
    } else if (c.labels) {
        label = MathTex({name});
        label->set_color(c.label_fill_color);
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
    bool arrow = c.directed && dir.norm() != 0;
    // DiGraph: from the rim of one vertex to the rim of the other (Mobject.get_boundary_point), then Line.add_tip()
    MobPtr edge = arrow ? Line(boundary_point(du, dir), boundary_point(dv, -dir), buff, path_arc) : Line(a, b, buff, path_arc);
    graph_style(*edge, kw, "edge_config");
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
    if (l == "circular") pos = circular_layout(n, c.layout_scale);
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

// Non-zero winding number of p in the closed shape (the curves as polylines)
bool inside(const std::vector<Curve>& shape, const Vec3& p) {
    int winding = 0;
    const int N = 24;
    for (auto& c : shape) {
        Vec3 prev = c[0];
        for (int k = 1; k <= N; ++k) {
            Vec3 q = k == N ? c[3] : bezier(c[0], c[1], c[2], c[3], (double)k / N);
            double cross = (q.x - prev.x) * (p.y - prev.y) - (p.x - prev.x) * (q.y - prev.y);
            if (prev.y <= p.y) { if (q.y > p.y && cross > 0) ++winding; }
            else if (q.y <= p.y && cross < 0) --winding;
            prev = q;
        }
    }
    return winding != 0;
}


// Skia's fix_winding: every outer loop runs counter-clockwise and every hole clockwise (nesting depth by the even-odd
// rule), so the keep / reverse rules below do not depend on how the operands were drawn.
std::vector<Curve> closed_curves(const VMobject& m) {
    std::vector<std::vector<Curve>> loops;
    // only the mobject's own points are read (boolean_ops.py:_convert_vmobject_to_skia_path): a VGroup, Text or MathTex is an empty path,
    // and one non-finite point makes the whole path a single zero point
    for (auto& pt : m.points) if (!std::isfinite(pt.x) || !std::isfinite(pt.y) || !std::isfinite(pt.z)) return {};
    for (auto& sp : m.subpaths()) {
        std::vector<Curve> loop;
        for (size_t i = 0; i + 3 < sp.size(); i += 4) loop.push_back({sp[i], sp[i + 1], sp[i + 2], sp[i + 3]});
        if (sp.size() >= 4 && !approx(sp.back(), sp.front()))
            loop.push_back({sp.back(), lerp(sp.back(), sp.front(), 1.0 / 3), lerp(sp.back(), sp.front(), 2.0 / 3), sp.front()});
        if (!loop.empty()) loops.push_back(std::move(loop));
    }
    std::vector<Curve> out;
    for (size_t i = 0; i < loops.size(); ++i) {
        double area = 0;  // shoelace over the curves as polylines
        for (auto& c : loops[i]) {
            Vec3 prev = c[0];
            for (int k = 1; k <= 8; ++k) {
                Vec3 q = bezier(c[0], c[1], c[2], c[3], k / 8.0);
                area += prev.x * q.y - q.x * prev.y;
                prev = q;
            }
        }
        int depth = 0;
        for (size_t j = 0; j < loops.size(); ++j)
            if (j != i && inside(loops[j], loops[i][0][0] * 0.999 + bezier(loops[i][0][0], loops[i][0][1], loops[i][0][2], loops[i][0][3], 0.5) * 0.001)) ++depth;
        bool want_ccw = depth % 2 == 0;
        if (std::abs(area) > 1e-12 && (area > 0) != want_ccw) {
            std::reverse(loops[i].begin(), loops[i].end());
            for (auto& c : loops[i]) c = {c[3], c[2], c[1], c[0]};
        }
        out.insert(out.end(), loops[i].begin(), loops[i].end());
    }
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
double shape_distance(const std::vector<Curve>& shape, const Vec3& p) {
    double best = 1e300;
    for (auto& c : shape) {
        double x0, y0, x1, y1;
        box(c, x0, y0, x1, y1);
        double dx = std::max({x0 - p.x, 0.0, p.x - x1}), dy = std::max({y0 - p.y, 0.0, p.y - y1});
        if (std::hypot(dx, dy) >= best) continue;
        best = std::min(best, curve_distance(c, p));
    }
    return best;
}
Vec3 curve_tangent(const Curve& c, double t) {
    Vec3 d = (c[1] - c[0]) * (3 * (1 - t) * (1 - t)) + (c[2] - c[1]) * (6 * (1 - t) * t) + (c[3] - c[2]) * (3 * t * t);
    if (d.norm() < 1e-12) d = c[3] - c[0];
    return d.normalized();
}

// op: 0 union, 1 intersection, 2 difference, 3 exclusion
std::vector<Curve> boolean_curves(const std::vector<Curve>& A, const std::vector<Curve>& B, int op) {
    if (op == 3) {  // exclusion: what is in A only, and what is in B only
        auto out = boolean_curves(A, B, 2), other = boolean_curves(B, A, 2);
        out.insert(out.end(), other.begin(), other.end());
        return out;
    }
    std::vector<std::vector<double>> cut_a(A.size()), cut_b(B.size());
    for (size_t i = 0; i < A.size(); ++i)
        for (size_t j = 0; j < B.size(); ++j) {
            std::vector<std::pair<double, double>> hits;
            int budget = 6000;
            intersect(A[i], 0, 1, B[j], 0, 1, hits, budget);
            if (budget < 0) {  // overlapping curves (a shared edge): cut each where the other one starts and ends
                const double on = 1e-6;
                double t;
                for (int e : {0, 3}) {
                    if (curve_distance(A[i], B[j][e], &t) < on) { cut_a[i].push_back(t); cut_b[j].push_back((double)(e == 3)); }
                    if (curve_distance(B[j], A[i][e], &t) < on) { cut_b[j].push_back(t); cut_a[i].push_back((double)(e == 3)); }
                }
                continue;
            }
            for (auto& h : hits) { cut_a[i].push_back(h.first); cut_b[j].push_back(h.second); }
        }
    auto pieces = [](const std::vector<Curve>& shape, std::vector<std::vector<double>>& cuts) {
        std::vector<Curve> out;
        for (size_t i = 0; i < shape.size(); ++i) {
            auto& ts = cuts[i];
            ts.push_back(0); ts.push_back(1);
            std::sort(ts.begin(), ts.end());
            double from = 0;
            for (double t : ts) {
                if (t - from < 1e-6) continue;
                if (1 - t < 1e-6) t = 1;
                Curve piece;
                partial_bezier(shape[i].data(), from, t, piece.data());
                if (from == 0) piece[0] = shape[i][0];
                if (t == 1) piece[3] = shape[i][3];
                out.push_back(piece);
                from = t;
            }
        }
        return out;
    };
    std::vector<Curve> kept;
    auto reversed = [](const Curve& c) { return Curve{c[3], c[2], c[1], c[0]}; };
    // A piece that runs along the other outline (a shared edge) has no inside / outside. Skia resolves it by the sides
    // the two interiors are on: the same side keeps the edge once (union, intersection) or drops it (difference); opposite
    // sides drop it (union, intersection) or keep the edge of A (difference).
    enum Where { Outside, Inside, SameSide, OppositeSide };
    auto classify = [](const Curve& piece, const std::vector<Curve>& own, const std::vector<Curve>& other) {
        Vec3 mid = bezier(piece[0], piece[1], piece[2], piece[3], 0.5);
        if (shape_distance(other, mid) < 1e-6) {
            Vec3 tan = curve_tangent(piece, 0.5), left{-tan.y, tan.x, 0};
            const double d = 1e-5;
            return inside(own, mid + left * d) == inside(other, mid + left * d) ? SameSide : OppositeSide;
        }
        return inside(other, mid) ? Inside : Outside;
    };
    for (auto& piece : pieces(A, cut_a)) {
        Where w = classify(piece, A, B);
        bool keep = w == SameSide ? op != 2 : w == OppositeSide ? op == 2 : (op == 1) == (w == Inside);  // union and difference keep the part of A outside B
        if (keep) kept.push_back(piece);
    }
    for (auto& piece : pieces(B, cut_b)) {
        Where w = classify(piece, B, A);
        if (w == SameSide || w == OppositeSide) continue;
        bool in = w == Inside;
        if (op == 0 && !in) kept.push_back(piece);
        else if (op == 1 && in) kept.push_back(piece);
        else if (op == 2 && in) kept.push_back(reversed(piece));
    }
    // join the pieces into closed loops
    std::vector<Curve> out;
    std::vector<bool> used(kept.size(), false);
    const double tol = 1e-4;
    for (size_t first = 0; first < kept.size(); ++first) {
        if (used[first]) continue;
        used[first] = true;
        size_t loop_begin = out.size();
        out.push_back(kept[first]);
        for (;;) {
            Vec3 end = out.back()[3];
            if (approx(end, out[loop_begin][0], tol)) break;
            size_t best = kept.size();
            bool flip = false;
            double best_d = tol;
            for (size_t k = 0; k < kept.size(); ++k) {
                if (used[k]) continue;
                double d0 = (kept[k][0] - end).norm(), d1 = (kept[k][3] - end).norm();
                if (d0 < best_d) { best_d = d0; best = k; flip = false; }
                if (d1 < best_d) { best_d = d1; best = k; flip = true; }
            }
            if (best == kept.size()) break;
            used[best] = true;
            Curve next = flip ? reversed(kept[best]) : kept[best];
            next[0] = end;
            out.push_back(next);
        }
        if (approx(out.back()[3], out[loop_begin][0], tol)) out.back()[3] = out[loop_begin][0];
    }
    return out;
}
}  // namespace

MobPtr BooleanOperation(const std::string& op_name, const std::vector<const VMobject*>& shapes) {
    int op = op_name == "Union" ? 0 : op_name == "Intersection" ? 1 : op_name == "Difference" ? 2 : op_name == "Exclusion" ? 3 : -1;
    if (op < 0) throw std::runtime_error("unknown boolean operation " + op_name);
    if (shapes.size() < 2) throw std::runtime_error(op_name + ": at least 2 mobjects needed");
    if (op >= 2 && shapes.size() != 2) throw std::runtime_error(op_name + " takes exactly 2 mobjects");
    auto result = closed_curves(*shapes[0]);
    for (size_t i = 1; i < shapes.size(); ++i) result = boolean_curves(result, closed_curves(*shapes[i]), op);
    auto m = VMobject::make(op_name);
    for (auto& c : result) m->points.insert(m->points.end(), c.begin(), c.end());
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
        for (int k = 0; k < n; ++k) {
            double theta = n > 1 ? TAU * k / (n - 1) : 0;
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
    return lerp(s, e, hi == lo ? 0 : (x - lo) / (hi - lo));
}

double point_to_number(const VMobject& line, const Vec3& p) {
    Vec3 s, e;
    line_ends(line, s, e);
    Vec3 u = (e - s).normalized();
    double full = (e - s).dot(u);
    return axis_function(line, lerp(attr(line, "x_min"), attr(line, "x_max", 1), full == 0 ? 0 : (p - s).dot(u) / full));
}

Vec3 coords_to_point(const VMobject& cs, double x, double y, double z) {
    const VMobject& xa = need_axis(cs, 0);
    Vec3 origin = number_to_point(xa, origin_shift(xa)), p = number_to_point(xa, x);
    if (auto* ya = axis_of(cs, 1); ya && !std::isnan(y)) p = p + number_to_point(*ya, y) - origin;
    if (auto* za = axis_of(cs, 2); za && !std::isnan(z)) p = p + number_to_point(*za, z) - origin;
    return p;
}

Vec3 point_to_coords(const VMobject& cs, const Vec3& p) {
    Vec3 out;
    out.x = point_to_number(need_axis(cs, 0), p);
    if (auto* ya = axis_of(cs, 1)) out.y = point_to_number(*ya, p);
    if (auto* za = axis_of(cs, 2)) out.z = point_to_number(*za, p);
    return out;
}

// c2p is affine: the frame is taken once, so a graph does not hold on to the axes.
// With a LogBase / LinearBase(scale_factor) axis it is not (n2p goes through the scaling): the axes are kept as they are then.
struct CoordFrame {
    Vec3 o, ex, ey, ez;
    bool scaled = false;
    struct Axis { bool present = false; Vec3 s, d; double lo = 0, base = 0, factor = 1; };
    Axis axis[3];
    Vec3 origin_point;
    explicit CoordFrame(const VMobject& cs) {
        for (int dim = 0; dim < 3; ++dim)
            if (auto* a = axis_of(cs, dim)) {
                Axis& r = axis[dim];
                Vec3 s, e;
                line_ends(*a, s, e);
                double lo = attr(*a, "x_min"), hi = attr(*a, "x_max", 1);
                r.present = true; r.s = s; r.lo = lo; r.d = hi == lo ? Vec3{0, 0, 0} : (e - s) / (hi - lo);
                r.base = attr(*a, "nl_scale_base"); r.factor = attr(*a, "nl_scale_factor", 1);
                scaled |= r.base > 0 || r.factor != 1;
            }
        if (scaled) { origin_point = number_to_point(*axis_of(cs, 0), origin_shift(*axis_of(cs, 0))); return; }
        o = coords_to_point(cs, 0, 0, 0);
        ex = coords_to_point(cs, 1, 0, 0) - o;
        ey = coords_to_point(cs, 0, 1, 0) - o;
        ez = coords_to_point(cs, 0, 0, 1) - o;
    }
    Vec3 n2p(int dim, double v) const {
        const Axis& r = axis[dim];
        return r.s + r.d * (scale_inverse(r.base, r.factor, v) - r.lo);
    }
    Vec3 at(double x, double y, double z = 0) const {
        if (!scaled) return o + ex * x + ey * y + ez * z;
        Vec3 p = n2p(0, x);
        if (axis[1].present && !std::isnan(y)) p = p + n2p(1, y) - origin_point;
        if (axis[2].present && !std::isnan(z)) p = p + n2p(2, z) - origin_point;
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

MobPtr axes_plot_parametric(const MobPtr& cs_ptr, const std::string& function, const std::vector<double>& t_range, bool use_smoothing) {
    const VMobject& cs = *cs_ptr;
    Lambda f(function);
    CoordFrame frame(cs);
    bool three = axis_of(cs, 2) != nullptr;
    auto g = ParametricCurve([frame, f, three](double t) { Vec3 p = f.point(t); return frame.at(p.x, p.y, three ? p.z : 0); },
                             t_range.empty() ? std::vector<double>{0, 1} : t_range, use_smoothing);
    g->curve = std::make_shared<const std::function<Vec3(double)>>([cs_ptr, f, three](double t) {
        Vec3 p = f.point(t);
        return coords_to_point(*cs_ptr, p.x, p.y, three ? p.z : 0);
    });
    g->attrs["parameter_curve"] = 1;  // underlying_function is the curve itself: i2gp(t, graph) is the point at the parameter t
    return g;
}

MobPtr axes_plot_polar(const MobPtr& cs_ptr, const std::string& r_func, const std::vector<double>& theta_range, bool use_smoothing) {
    const VMobject& cs = *cs_ptr;
    Lambda f(r_func);
    CoordFrame frame(cs);
    auto g = ParametricCurve([frame, f](double th) { double r = f.number(th); return frame.at(r * std::cos(th), r * std::sin(th)); },
                             theta_range.empty() ? std::vector<double>{0, TAU} : theta_range, use_smoothing);
    g->curve = std::make_shared<const std::function<Vec3(double)>>([cs_ptr, f](double th) {
        double r = f.number(th);
        return coords_to_point(*cs_ptr, r * std::cos(th), r * std::sin(th));
    });
    g->attrs["parameter_curve"] = 1;
    return g;
}

MobPtr axes_plot_implicit(const VMobject& cs, const std::string& func, int min_depth, int max_quads, bool use_smoothing) {
    const VMobject &xa = need_axis(cs, 0), &ya = need_axis(cs, 1);
    auto g = ImplicitFunction(func, {attr(xa, "x_min"), attr(xa, "x_max")}, {attr(ya, "x_min"), attr(ya, "x_max")}, min_depth, max_quads, use_smoothing);
    CoordFrame frame(cs);
    g->apply_points([&](const Vec3& p) { return frame.at(p.x, p.y); });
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
        Vec3 at(double v) const { v = scale_inverse(base, factor, v); return lerp(s, e, hi == lo ? 0 : (v - lo) / (hi - lo)); }
    };
    const VMobject& xa = need_axis(cs, 0);
    const VMobject *ya = axis_of(cs, 1), *za = axis_of(cs, 2);
    Ends ex(xa), ey(ya ? *ya : xa), ez(za ? *za : xa);
    std::vector<Vec3> vertices;
    vertices.reserve(x.size());
    for (size_t i = 0; i < x.size(); ++i) {
        double zi = z.empty() ? 0 : z[i];
        Vec3 origin = ex.at(origin_shift(xa)), p = ex.at(x[i]);
        if (ya && !std::isnan(y[i])) p = p + ey.at(y[i]) - origin;
        if (za && !std::isnan(zi)) p = p + ez.at(zi) - origin;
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
    if (!graph.curve) throw std::runtime_error("get_riemann_rectangles needs a graph made by axes.plot(...)");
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
    for (long k = 0; k < n; ++k) {
        double x = lo + k * c.dx;
        double sample = c.input_sample_type == "right" ? x + c.dx : c.input_sample_type == "center" ? x + 0.5 * c.dx : x;
        Vec3 graph_point = input_to_graph_point(cs, sample, graph);
        double y_point = bounded ? need_function(*bounded)(x) : ya ? origin_shift(*ya) : 0;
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
    if (dot) m->add(make_dot ? make_dot(point) : Dot(point));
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

MobPtr axes_vertical_lines_to_graph(const VMobject& cs, const VMobject& graph, const std::vector<double>& x_range, int num_lines) {
    const VMobject& xa = need_axis(cs, 0);
    double lo = x_range.size() >= 2 ? x_range[0] : attr(xa, "x_min"), hi = x_range.size() >= 2 ? x_range[1] : attr(xa, "x_max");
    auto g = VGroup();
    for (int i = 0; i < num_lines; ++i)
        g->add(axes_line_to_point(cs, 0, input_to_graph_point(cs, num_lines > 1 ? lo + (hi - lo) * i / (num_lines - 1.0) : lo, graph)));
    return g;
}

MobPtr axes_T_label(const VMobject& cs, double x_val, const VMobject& graph, const MobPtr& label, const Color* label_color,
                    double triangle_size, const Color& triangle_color, const Color& line_color, bool dashed) {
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
    auto line = axes_line_to_point(cs, 0, input_to_graph_point(cs, x_val, graph), dashed);
    for (auto* m : line->family()) m->stroke_color = m->fill_color = line_color;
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
    auto labels = VGroup();
    MobPtr dxl, dfl;
    if (c.dx_label) { dxl = c.dx_label; labels->add(dxl); group->add(dxl); }
    if (c.dy_label) { dfl = c.dy_label; labels->add(dfl); group->add(dfl); }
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
