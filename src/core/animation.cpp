#include "animation.h"

#include <algorithm>
#include <map>
#include <set>
#include <stdexcept>
#include <string>

#include "geometry.h"
#include "graphing.h"
#include "tex.h"

namespace mc {

// ------------------------------------------------------------------ Scene
bool Scene::contains(const MobPtr& m) const { return std::find(mobjects.begin(), mobjects.end(), m) != mobjects.end(); }
bool Scene::in_family(const VMobject* m) const {
    for (auto& top : mobjects)
        for (auto* f : static_cast<const VMobject&>(*top).family())
            if (f == m) return true;
    return false;
}
// Manim's Scene.get_restructured_mobject_list: drop the mobjects of `to_remove`; a top-level mobject that has one of them in
// its family is dissolved in place (its other members take its slot, recursively).
static void restructure_list(const std::vector<MobPtr>& list, const std::set<const VMobject*>& to_remove, std::vector<MobPtr>& out) {
    for (auto& mob : list) {
        if (to_remove.count(mob.get())) continue;
        std::set<const VMobject*> intersect;
        for (auto* f : static_cast<const VMobject&>(*mob).family())
            if (to_remove.count(f)) intersect.insert(f);
        if (!intersect.empty()) restructure_list(mob->submobjects, intersect, out);
        else out.push_back(mob);
    }
}
void Scene::restructure(const std::set<const VMobject*>& to_remove) {
    std::vector<MobPtr> out;
    restructure_list(mobjects, to_remove, out);
    mobjects = std::move(out);
}
void Scene::add(const MobPtr& m) {
    if (!m) return;
    // Scene.add: restructure_mobjects(to_remove=the new mobjects' families), then append
    std::set<const VMobject*> fam;
    for (auto* f : m->family()) fam.insert(f);
    restructure(fam);
    mobjects.push_back(m);
}
void Scene::remove(const MobPtr& m) {
    if (!m) return;
    restructure({m.get()});  // Scene.remove: restructure_mobjects(extract_families=False)
}
static bool replace_in_list(std::vector<MobPtr>& list, const MobPtr& old_m, const MobPtr& new_m) {
    auto it = std::find(list.begin(), list.end(), new_m);
    if (it != list.end()) {
        if (old_m == new_m) return true;
        list.erase(it);
    }
    for (auto& m : list)
        if (m == old_m) { m = new_m; return true; }
    for (auto& m : list)  // breadth first: the children of every entry after the entries themselves
        if (replace_in_list(m->submobjects, old_m, new_m)) return true;
    return false;
}
void Scene::replace(const MobPtr& a, const MobPtr& b) {
    if (!replace_in_list(mobjects, a, b)) add(b);  // Manim raises ValueError; the preview adds the target
}

// ------------------------------------------------------------------ Animation
void Animation::begin() {
    starting = mobject->copy();
    interpolate(0);
}

void Animation::setup_scene(Scene& s) {
    if (!mobject) return;
    // Manim: an introducer adds its mobject itself, and Scene.play adds every other animated mobject that is not
    // in the scene yet (Scene.add_mobjects_from_animations).
    if (!s.in_family(mobject.get())) s.add(mobject);  // _setup_scene: only when not in the scene yet
}

void Animation::add_to_scene(Scene& s) {
    if (!introducer && mobject && !s.in_family(mobject.get())) s.add(mobject);
}

// Points and style of a whole family, without replacing the submobject pointers (other objects may refer to them).
static void restore_state(VMobject& dst, const VMobject& src) {
    auto fd = dst.family();
    auto fs = src.family();
    if (fd.size() != fs.size()) { dst.become(src); return; }
    for (size_t i = 0; i < fd.size(); ++i) {
        fd[i]->points = fs[i]->points;
        fd[i]->match_style(*fs[i]);
    }
}

static void run_updaters(VMobject& m, double dt) {
    if (m.updating_suspended) return;
    auto fs = m.updaters;
    for (auto& f : fs) (*f)(m, dt);
    auto subs = m.submobjects;
    for (auto& s : subs) run_updaters(*s, dt);
}
SpeedState& speed_state() { thread_local SpeedState s; return s; }

void Animation::update_mobjects(double dt) {
    if (starting) run_updaters(*starting, dt);
    for (auto& e : extra) if (e) run_updaters(*e, dt);
}

double Animation::sub_alpha(double alpha, size_t index, size_t n) const {
    double full = (n > 0 ? (n - 1) : 0) * lag_ratio + 1;
    double v = std::clamp(alpha * full - index * lag_ratio, 0.0, 1.0);
    return reverse_rate ? rate_func(1 - v) : rate_func(v);
}

void Animation::interpolate(double alpha) {
    auto fm = mobject->family_with_points();
    auto fs = starting->family_with_points();
    std::vector<std::vector<const VMobject*>> fe;
    for (auto& e : extra) fe.push_back(static_cast<const VMobject&>(*e).family_with_points());
    size_t n = std::min(fm.size(), fs.size());
    for (auto& f : fe) n = std::min(n, f.size());
    std::vector<const VMobject*> ex(fe.size());
    for (size_t i = 0; i < n; ++i) {
        for (size_t k = 0; k < fe.size(); ++k) ex[k] = fe[k][i];
        interpolate_submobject(*fm[i], *fs[i], ex, sub_alpha(alpha, reverse_order ? n - 1 - i : i, n));
    }
}

void Animation::clean_up_from_scene(Scene& s) {
    if (!remover) return;
    s.remove(mobject);
    if (restore_on_remove && starting) {
        if (restore_by_family) restore_state(*mobject, *starting);  // FadeOut.clean_up_from_scene: interpolate(0)
        else mobject->become(*starting);
    }
}

// ------------------------------------------------------------------ Create / Uncreate
Create::Create(MobPtr m, bool reverse) : Animation(std::move(m)) {
    lag_ratio = 1.0;
    introducer = !reverse;
    remover = reverse;
    reverse_rate = reverse;
    restore_on_remove = false;  // only FadeOut resets its mobject; Uncreate leaves it collapsed
}
void Create::interpolate_submobject(VMobject& sub, const VMobject& start, const std::vector<const VMobject*>&, double a) {
    sub.pointwise_become_partial(start, 0, a);
}
AnimPtr Uncreate(MobPtr m) { return std::make_shared<Create>(std::move(m), true); }

// ------------------------------------------------------------------ DrawBorderThenFill / Write
DrawBorderThenFill::DrawBorderThenFill(MobPtr m) : Animation(std::move(m)) {
    run_time = 2;
    rate_func = [](double t) {
        t = std::clamp(t, 0.0, 1.0);
        return t < 0.5 ? 0.5 * smooth(2 * t) : 0.5 * (1 + smooth(2 * t - 1));
    };
    introducer = true;
}
void DrawBorderThenFill::begin() {
    starting = mobject->copy();
    auto outline = starting->copy();
    for (auto* sm : outline->family()) {
        // Manim get_outline: set_fill(opacity=0), then get_stroke_color (the stroke colour either way); the opacity is kept
        Color c = has_stroke_color ? stroke_color : sm->stroke_color;
        sm->fill_opacity = 0;
        sm->stroke_color = c;
        sm->stroke_width = stroke_width;
    }
    extra = {outline};
    interpolate(0);
}
void DrawBorderThenFill::interpolate_submobject(VMobject& sub, const VMobject& start, const std::vector<const VMobject*>& ex,
                                                double a) {
    const VMobject& outline = *ex[0];
    if (a < 0.5) {
        sub.pointwise_become_partial(outline, 0, a * 2);
        sub.match_style(outline);
    } else {
        sub.interpolate(outline, start, std::min(1.0, a * 2 - 1));
    }
}

Write::Write(MobPtr m, bool reverse, bool reverse_rate_function) : DrawBorderThenFill(std::move(m)) {
    size_t len = mobject->family_with_points().size();
    lag_ratio = std::min(4.0 / std::max<size_t>(1, len), 0.2);
    run_time = len < 15 ? 1.0 : 2.0;
    rate_func = linear;
    this->reverse = reverse;
    reverse_rate = reverse_rate_function;
    remover = reverse;
    introducer = !reverse;
    restore_on_remove = false;
}
static void invert_family(VMobject& m) {
    for (auto& s : m.submobjects) invert_family(*s);
    std::reverse(m.submobjects.begin(), m.submobjects.end());
}
void Write::begin() {
    if (reverse) invert_family(*mobject);
    DrawBorderThenFill::begin();
}
void Write::clean_up_from_scene(Scene& s) {
    DrawBorderThenFill::clean_up_from_scene(s);
    if (reverse) invert_family(*mobject);
}

// ------------------------------------------------------------------ Transform
Transform::Transform(MobPtr m, MobPtr t) : Animation(std::move(m)), target(std::move(t)) {}

void Transform::begin() {
    target_copy = make_target ? make_target(*mobject) : (target ? target->copy() : mobject->copy());
    if (make_start) restore_state(*mobject, *make_start(*mobject));  // member by member: the members of a Group(a, b) stay the same objects
    if (has_path_func) path = path_func;
    else if (has_arc_center) path = path_along_circles(path_arc, path_arc_center, path_arc_axis);
    else path = spiral_angle != 0 ? spiral_path(spiral_angle, path_arc_axis) : path_along_arc(path_arc, path_arc_axis);
    mobject->align_data(*target_copy);
    starting = mobject->copy();
    extra = {target_copy};
    interpolate(0);
}

void Transform::finish() {
    if (on_finish) {  // _MethodAnimation.finish: the methods, then Transform.finish
        try { on_finish(*mobject); } catch (std::exception&) {}  // the same text already ran on the target copy (and warned there)
    }
    Animation::finish();
}

void Transform::interpolate_submobject(VMobject& sub, const VMobject& start, const std::vector<const VMobject*>& ex, double a) {
    sub.interpolate(start, *ex[0], a, path);
}

void Transform::clean_up_from_scene(Scene& s) {
    if (replace_in_scene && target) s.replace(mobject, target);
    else Animation::clean_up_from_scene(s);
}

AnimPtr ReplacementTransform(MobPtr a, MobPtr b) {
    auto t = std::make_shared<Transform>(std::move(a), std::move(b));
    t->replace_in_scene = true;
    return t;
}

namespace {
// TransformFromCopy: Transform(target_mobject, mobject) played backwards (interpolate(1 - alpha)); the animated mobject is the target
class TransformFromCopyAnim : public Transform {
public:
    using Transform::Transform;
    void interpolate(double alpha) override { Transform::interpolate(1 - alpha); }
};
}  // namespace
AnimPtr TransformFromCopy(MobPtr a, MobPtr b, Scene*) { return std::make_shared<TransformFromCopyAnim>(std::move(b), std::move(a)); }

static std::shared_ptr<Transform> make_tf(MobPtr m) { return std::make_shared<Transform>(m, nullptr); }

// mobject.scale(factor) as Manim runs it: Arrow.scale keeps the size of the tips (scale_tips=False)
static void scale_mob(VMobject& m, double factor) {
    if (m.attrs.count("arrow")) arrow_scale(m, factor); else m.scale(factor);
}

AnimPtr FadeIn(MobPtr m, const Vec3& shift, double scale, bool point_target) {
    auto t = make_tf(std::move(m));
    t->introducer = true;
    t->make_target = [](const VMobject& mob) { return mob.copy(); };
    t->make_start = [shift, scale, point_target](const VMobject& mob) {
        auto s = mob.copy();
        s->fade(1);
        s->shift(point_target ? shift : -shift);
        scale_mob(*s, scale);  // Manim: the faded copy is scaled by `scale`
        return s;
    };
    return t;
}

AnimPtr FadeOut(MobPtr m, const Vec3& shift, double scale) {
    auto t = make_tf(std::move(m));
    t->remover = true;
    t->make_target = [shift, scale](const VMobject& mob) {
        auto s = mob.copy();
        s->fade(1);
        s->shift(shift);
        scale_mob(*s, scale);
        return s;
    };
    return t;
}

AnimPtr GrowFromPoint(MobPtr m, const Vec3& p, const Color* point_color) {
    auto t = make_tf(std::move(m));
    t->introducer = true;
    t->make_target = [](const VMobject& mob) { return mob.copy(); };
    bool has_color = point_color != nullptr;
    Color color = has_color ? *point_color : Color{};
    t->make_start = [p, has_color, color](const VMobject& mob) {
        auto s = mob.copy();
        scale_mob(*s, 0);  // an Arrow keeps its tip size here (GrowArrow scales the tips too)
        s->move_to(p);
        if (has_color) s->set_color(color);
        return s;
    };
    return t;
}

AnimPtr GrowFromCenter(MobPtr m, const Color* point_color) {
    Vec3 c = m->get_center();
    return GrowFromPoint(std::move(m), c, point_color);
}

AnimPtr GrowFromEdge(MobPtr m, const Vec3& edge, const Color* point_color) {
    Vec3 p = m->get_critical_point(edge);
    return GrowFromPoint(std::move(m), p, point_color);
}

AnimPtr SpinInFromNothing(MobPtr m, double angle, const Color* point_color) {
    auto a = GrowFromCenter(std::move(m), point_color);
    std::static_pointer_cast<Transform>(a)->spiral_angle = angle;  // Manim: path_func=spiral_path(angle)
    return a;
}

AnimPtr ScaleInPlace(MobPtr m, double f) {
    auto t = make_tf(std::move(m));
    t->make_target = [f](const VMobject& mob) { auto s = mob.copy(); scale_mob(*s, f); return s; };
    return t;
}

AnimPtr ShrinkToCenter(MobPtr m) { return ScaleInPlace(std::move(m), 0); }

AnimPtr Indicate(MobPtr m, double sf, const Color& c) {
    auto t = make_tf(std::move(m));
    t->rate_func = there_and_back;
    t->make_target = [sf, c](const VMobject& mob) {
        auto s = mob.copy();
        scale_mob(*s, sf);
        s->set_color(c);
        return s;
    };
    return t;
}

AnimPtr FadeToColor(MobPtr m, const Color& c) {
    auto t = make_tf(std::move(m));
    t->make_target = [c](const VMobject& mob) { auto s = mob.copy(); s->set_color(c); return s; };
    return t;
}

AnimPtr Animate(MobPtr m, std::function<void(VMobject&)> method, double path_arc, bool run_on_finish) {
    auto t = make_tf(std::move(m));
    t->path_arc = path_arc;
    t->make_target = [method](const VMobject& mob) { auto s = mob.copy(); method(*s); return s; };
    if (run_on_finish) t->on_finish = method;
    return t;
}

// ------------------------------------------------------------------ ShowPassingFlash / Circumscribe
ShowPassingFlash::ShowPassingFlash(MobPtr m, double tw) : Animation(std::move(m)), time_width(tw) {
    introducer = true;
    remover = true;
}
void ShowPassingFlash::interpolate_submobject(VMobject& sub, const VMobject& start, const std::vector<const VMobject*>&, double a) {
    double upper = a * (1 + time_width), lower = upper - time_width;
    sub.pointwise_become_partial(start, std::clamp(lower, 0.0, 1.0), std::clamp(upper, 0.0, 1.0));
}

AnimPtr Circumscribe(MobPtr m, double buff, const Color& color, double tw, double sw, bool circle, bool fade_in,
                     bool fade_out, double run_time) {
    // sizes come from width / height (all points); the centre is move_to(mobject) / replace(mobject): get_center() (the anchors' box)
    Vec3 lo, hi;
    m->bounding_box(lo, hi);
    Vec3 center = m->get_center();
    MobPtr r;
    if (circle) {  // Circle.surround: the diameter is the diagonal of the bounding box
        r = Circle(std::hypot(hi.x - lo.x, hi.y - lo.y) / 2 + buff);
        r->shift(center);
    } else {
        r = VMobject::make("Rectangle");
        double hw = (hi.x - lo.x) / 2 + buff, hh = (hi.y - lo.y) / 2 + buff;
        double x0 = center.x - hw, x1 = center.x + hw, y0 = center.y - hh, y1 = center.y + hh;
        r->set_points_as_corners({{x1, y1, 0}, {x0, y1, 0}, {x0, y0, 0}, {x1, y0, 0}, {x1, y1, 0}});
    }
    r->stroke_color = r->fill_color = color;
    r->stroke_width = sw;
    AnimPtr first, second;
    if (!fade_in && !fade_out) {
        // Succession(ShowPassingFlash(frame, time_width, run_time=run_time), **kwargs): the user's rate_func / lag_ratio go to the
        // Succession, the flash keeps its own (smooth)
        first = std::make_shared<ShowPassingFlash>(r, tw);
        first->run_time = run_time;
        return std::make_shared<Succession>(std::vector<AnimPtr>{first});
    }
    if (fade_in && fade_out) { first = FadeIn(r); second = FadeOut(r); }
    else if (fade_in) { r->reverse_points(); first = FadeIn(r); second = Uncreate(r); }
    else { first = std::make_shared<Create>(r); second = FadeOut(r); }
    first->run_time = second->run_time = run_time / 2;
    return std::make_shared<Succession>(std::vector<AnimPtr>{first, second});
}

AnimPtr GrowArrow(MobPtr arrow, const Color* point_color) {
    Vec3 point = arrow->start_point();
    auto t = make_tf(std::move(arrow));
    t->introducer = true;
    t->make_target = [](const VMobject& mob) { return mob.copy(); };
    bool has_color = point_color != nullptr;
    Color color = has_color ? *point_color : Color{};
    t->make_start = [point, has_color, color](const VMobject& mob) {
        // start_arrow.scale(0, scale_tips=True, about_point=self.point): the tips shrink too, the stroke width follows the length
        auto s = mob.copy();
        if (s->attrs.count("arrow")) arrow_scale(*s, 0, &point, ORIGIN, true);
        else s->scale(0, point);
        if (has_color) s->set_color(color);
        return s;
    };
    return t;
}

// ------------------------------------------------------------------ Rotate
Rotate::Rotate(MobPtr m, double a, const Vec3& ax) : Animation(std::move(m)), angle(a), axis(ax) {}
void Rotate::begin() {
    // Rotate sets about_point = get_center() itself, so about_edge is ignored; Rotating passes it on to rotate()
    if (!has_about_point) about_point = honour_about_edge ? mobject->get_critical_point(about_edge) : mobject->get_center();
    Animation::begin();
}
void Rotate::interpolate_submobject(VMobject& sub, const VMobject& start, const std::vector<const VMobject*>&, double a) {
    sub.points = start.points;
    for (auto& p : sub.points) p = about_point + rotate_vec(p - about_point, a * angle, axis);
}

// ------------------------------------------------------------------ MoveAlongPath
MoveAlongPath::MoveAlongPath(MobPtr m, MobPtr p) : Animation(std::move(m)), path(std::move(p)) {}
void MoveAlongPath::interpolate(double alpha) {
    if (!path) return;
    mobject->move_to(path->point_from_proportion(rate_func(alpha)));
}

// ------------------------------------------------------------------ Wiggle
Wiggle::Wiggle(MobPtr m) : Animation(std::move(m)) { run_time = 2; }
void Wiggle::interpolate(double alpha) {
    double a = rate_func(alpha);
    double s = lerp(1.0, scale_value, there_and_back(a));  // Manim: interpolate(1, scale_value, there_and_back(alpha))
    double ang = there_and_back(a) * std::sin(n_wiggles * PI * a) * rotation_angle;
    auto fm = mobject->family();
    auto fs = starting->family();
    for (size_t i = 0; i < std::min(fm.size(), fs.size()); ++i) {
        // interpolate_submobject: get_scale_about_point / get_rotate_about_point read self.mobject.get_center() anew for every
        // member, so the members already done (scaled, rotated) and the ones still at the last frame both count
        fm[i]->points = fs[i]->points;
        Vec3 cs = has_scale_about ? scale_about_point : mobject->get_center();
        for (auto& p : fm[i]->points) p = cs + (p - cs) * s;
        Vec3 cr = has_rotate_about ? rotate_about_point : mobject->get_center();
        for (auto& p : fm[i]->points) p = cr + rotate_vec(p - cr, ang);
    }
}

// ------------------------------------------------------------------ AnimationGroup
AnimationGroup::AnimationGroup(std::vector<AnimPtr> a, double lag) : Animation(nullptr), anims(std::move(a)), group_lag(lag) {
    rate_func = linear;
    retime();
}
void AnimationGroup::retime() {
    // Manim's AnimationGroup timing: each child starts lag_ratio * (previous run_time) after the previous one.
    starts.clear();
    double start = 0, end = 0;
    for (size_t i = 0; i < anims.size(); ++i) {
        if (i > 0) start += anims[i - 1]->run_time * group_lag;
        starts.push_back(start);
        end = std::max(end, start + anims[i]->run_time);
    }
    max_end = end > 0 ? end : 1.0;
    run_time = max_end;
}
void AnimationGroup::begin() { for (auto& a : anims) a->begin(); }
void AnimationGroup::interpolate(double alpha) {
    double time = rate_func(alpha) * max_end;
    for (size_t i = 0; i < anims.size(); ++i) {
        double rt = anims[i]->run_time;
        anims[i]->interpolate(rt > 0 ? std::clamp((time - starts[i]) / rt, 0.0, 1.0) : 1.0);
    }
}
void AnimationGroup::finish() { for (auto& a : anims) a->finish(); }
void AnimationGroup::setup_scene(Scene& s) { for (auto& a : anims) a->setup_scene(s); }
static void group_members(const AnimationGroup& g, std::vector<MobPtr>& out) {
    for (auto& a : g.anims) {
        if (a->introducer) continue;
        if (auto* sub = dynamic_cast<const AnimationGroup*>(a.get())) group_members(*sub, out);
        else if (a->mobject) out.push_back(a->mobject);
    }
}
void AnimationGroup::add_to_scene(Scene& s) {
    if (!add_group) { for (auto& a : anims) a->add_to_scene(s); return; }
    // AnimationGroup.__init__: group = Group(*remove_list_redundancies(mobjects of the non-introducers)), which Scene.play
    // adds (the members leave the places they had and go to the end, in animation order)
    std::vector<MobPtr> all, members;
    group_members(*this, all);
    std::set<const VMobject*> used;
    for (auto it = all.rbegin(); it != all.rend(); ++it)  // remove_list_redundancies keeps the last occurrence
        if (used.insert(it->get()).second) members.push_back(*it);
    std::reverse(members.begin(), members.end());
    if (!members.empty()) s.add(VGroup(members));
}
void AnimationGroup::clean_up_from_scene(Scene& s) { for (auto& a : anims) a->clean_up_from_scene(s); }


void PhaseFlow::interpolate(double alpha) {
    restore_state(*mobject, *starting);
    alpha = std::clamp(alpha, 0.0, 1.0);
    double frames = std::max(1.0, fps * run_time), last = 0;
    auto step = [&](double to) {
        double dt = virtual_time * (rate_func(to) - rate_func(last));
        mobject->apply_function([&](const Vec3& p) { return p + function(p) * dt; });
        last = to;
    };
    for (long k = 1; k / frames <= alpha + 1e-9; ++k) step(k / frames);
    if (alpha - last > 1e-9) step(alpha);
}

void ChangingDecimal::interpolate(double alpha) {
    double a = rate_func(std::clamp(alpha, 0.0, 1.0));
    set_decimal_value(*mobject, number_update_func(reverse_rate ? 1 - a : a));
}

// ------------------------------------------------------------------ TransformMatchingShapes / Tex
namespace {
// TransformMatchingShapes.get_mobject_key: the points, centred, at height 1, rounded to 3 decimals
std::string shape_key(const VMobject& m) {
    Vec3 lo, hi;
    VMobject tmp;
    tmp.points = m.points;
    tmp.bounding_box(lo, hi);
    Vec3 c = tmp.get_center();
    double h = hi.y - lo.y, f = h > 1e-12 ? 1 / h : 1;
    std::string key;
    for (auto& p : m.points)
        for (double v : {(p.x - c.x) * f, (p.y - c.y) * f, (p.z - c.z) * f}) key += std::to_string((long)std::nearbyint(v * 1000)) + ",";
    return key;
}
struct PartMap {
    std::vector<std::string> keys;  // in order of first appearance
    std::map<std::string, MobPtr> groups;
    void add(const std::string& k, const MobPtr& part) {
        auto& g = groups[k];
        if (!g) { g = VMobject::make("VGroup"); keys.push_back(k); }
        g->add(part);
    }
};
void collect(const MobPtr& m, bool by_tex, PartMap& out) {
    if (by_tex) {
        if (m->tex_string.empty()) { for (auto& s : m->submobjects) collect(s, true, out); return; }  // a group of formulas
        for (auto& part : m->submobjects) out.add(part->tex_string, part);
        return;
    }
    if (m->has_points()) out.add(shape_key(*m), m);
    for (auto& s : m->submobjects) collect(s, false, out);
}
}  // namespace

std::shared_ptr<TransformMatching> TransformMatching::make(MobPtr m, MobPtr target, bool by_tex, bool transform_mismatches,
                                                           bool fade_mismatches, double path_arc,
                                                           const std::vector<std::pair<std::string, std::string>>& key_map) {
    PartMap src, dst;
    collect(m, by_tex, src);
    collect(target, by_tex, dst);
    auto group = [] { return VMobject::make("VGroup"); };
    MobPtr ts = group(), tt = group(), fs = group(), ft = group(), kms = group(), kmt = group();
    for (auto& k : src.keys)
        if (dst.groups.count(k)) { ts->add(src.groups[k]); tt->add(dst.groups[k]); }
    // key_map: parts that do not match by their key but are paired by hand; they leave both maps (after the matching ones
    // were collected, as in Manim, so a key that is in both maps is in both groups)
    for (auto& [k1, k2] : key_map)
        if (src.groups.count(k1) && dst.groups.count(k2)) {
            kms->add(src.groups[k1]);
            kmt->add(dst.groups[k2]);
            src.groups.erase(k1);
            dst.groups.erase(k2);
        }
    for (auto& k : src.keys) if (src.groups.count(k) && !dst.groups.count(k)) fs->add(src.groups[k]);
    for (auto& k : dst.keys) if (dst.groups.count(k) && !src.groups.count(k)) ft->add(dst.groups[k]);
    MobPtr ft_copy = ft->copy();
    std::vector<AnimPtr> anims;
    auto tr = std::make_shared<Transform>(ts, tt);
    tr->path_arc = path_arc;
    anims.push_back(tr);
    if (!kms->submobjects.empty()) {
        auto f = std::make_shared<FadeTransform>(kms, kmt);
        f->pieces = true;
        f->path_arc = path_arc;
        anims.push_back(f);
    }
    if (transform_mismatches) {
        auto t2 = std::make_shared<Transform>(fs, ft);
        t2->path_arc = path_arc;
        t2->replace_in_scene = true;
        anims.push_back(t2);
    } else if (fade_mismatches) {
        auto f = std::make_shared<FadeTransform>(fs, ft);
        f->pieces = true;
        f->path_arc = path_arc;
        anims.push_back(f);
    } else {
        anims.push_back(FadeOut(fs, ft->get_center() - fs->get_center()));
        anims.push_back(FadeIn(ft_copy, ft->get_center() - ft_copy->get_center()));
    }
    return std::make_shared<TransformMatching>(anims, m, target, std::vector<MobPtr>{ts, fs, ft_copy, ft, kms, kmt});
}

void TransformMatching::clean_up_from_scene(Scene& s) {
    for (auto& a : anims) a->interpolate(0);  // the source is put back as it was, then replaced by the target
    for (auto& g : to_remove) s.remove(g);
    s.remove(source);
    s.add(target);
}

// ------------------------------------------------------------------ Succession
Succession::Succession(std::vector<AnimPtr> a) : AnimationGroup(std::move(a), 1.0) { add_group = true; }
void Succession::start_active() {
    if (active >= anims.size()) return;
    if (scene) anims[active]->setup_scene(*scene);
    anims[active]->begin();
}
void Succession::next() {
    if (active < anims.size()) anims[active]->finish();
    ++active;
    start_active();
}
void Succession::setup_scene(Scene& s) {
    scene = &s;
    // Scene.play adds the group's mobject: every child's mobject that is not introduced by its animation
    for (auto& a : anims)
        if (!a->introducer && a->mobject && !s.in_family(a->mobject.get())) s.add(a->mobject);
}
void Succession::begin() {
    active = 0;
    hide_at_construction();  // the children were constructed (and hid their members) before the first one began
    start_active();
}
void Succession::interpolate(double alpha) {
    double time = rate_func(alpha) * max_end;
    while (active < anims.size() && time >= starts[active] + anims[active]->run_time) next();
    if (active >= anims.size()) return;
    double rt = anims[active]->run_time;
    anims[active]->interpolate(rt > 0 ? std::clamp((time - starts[active]) / rt, 0.0, 1.0) : 1.0);
}
void Succession::finish() { while (active < anims.size()) next(); }

// ------------------------------------------------------------------ CyclicReplace / ApplyMatrix
// CyclicReplace.__init__: only a Group / VGroup (and its subclasses: Axes, Table...) is used as the group itself; a MathTex, Tex,
// Text or DecimalNumber becomes Group(m), a cycle of one
static bool is_group_class(const VMobject& m) {
    static const std::set<std::string> svg_like = {"MathTex", "Tex", "SingleStringMathTex", "Text", "MarkupText", "Title", "DecimalNumber",
                                                   "Integer", "Variable", "SVGMobject", "Brace", "ImageMobject"};
    return !m.has_points() && !m.submobjects.empty() && !svg_like.count(m.type_name);
}

AnimPtr CyclicReplace(std::vector<MobPtr> mobs, double path_arc) {
    std::shared_ptr<Transform> t;
    // the temporary Group is the animated mobject, so Scene.play adds it (the members go on top of the scene)
    t = std::make_shared<Transform>(mobs.size() == 1 && is_group_class(*mobs[0]) ? mobs[0] : VGroup(mobs), nullptr);
    t->path_arc = path_arc;
    t->make_target = [](const VMobject& g) {
        auto target = g.copy();
        size_t n = target->submobjects.size();
        for (size_t k = 0; k < n; ++k) target->submobjects[(k + n - 1) % n]->move_to(g.submobjects[k]->get_center());
        return target;
    };
    return t;
}

AnimPtr ApplyMatrix(MobPtr m, const std::vector<double>& mat, const Vec3& about) {
    if (mat.size() != 9) return nullptr;
    auto a = Animate(std::move(m), [mat, about](VMobject& t) {
        t.apply_points([&](const Vec3& p) {
            Vec3 q = p - about;
            return about + Vec3{mat[0] * q.x + mat[1] * q.y + mat[2] * q.z, mat[3] * q.x + mat[4] * q.y + mat[5] * q.z,
                                mat[6] * q.x + mat[7] * q.y + mat[8] * q.z};
        });
    });
    a->run_time = 3;  // DEFAULT_POINTWISE_FUNCTION_RUN_TIME
    return a;
}

// ------------------------------------------------------------------ FadeTransform
FadeTransform::FadeTransform(MobPtr m, MobPtr t) : Animation(VGroup({m, t->copy()})), source(std::move(m)), target(std::move(t)) {}

// Mobject.replace, then invisible
void FadeTransform::ghost_to(VMobject& src, const VMobject& dst) const {
    if (dst.has_points() || !dst.submobjects.empty()) {
        Vec3 lo, hi, slo, shi;
        dst.bounding_box(lo, hi);
        if (stretch) {
            src.stretch_to_fit(hi.x - lo.x, 0);
            src.stretch_to_fit(hi.y - lo.y, 1);
        } else {
            src.bounding_box(slo, shi);
            double want = dim_to_match == 0 ? hi.x - lo.x : hi.y - lo.y, have = dim_to_match == 0 ? shi.x - slo.x : shi.y - slo.y;
            if (have > 1e-12) src.scale(want / have);
        }
        src.shift(dst.get_center() - src.get_center());
    }
    src.set_opacity(0);
}

void FadeTransform::begin() {
    saved = source->copy();
    if (pieces) mobject->submobjects[0]->align_submobjects(*mobject->submobjects[1]);
    auto ending = mobject->copy();
    starting = mobject->copy();
    auto ghost = [this](VMobject& a, const VMobject& b) {
        if (!pieces) { ghost_to(a, b); return; }
        auto fa = a.family();
        auto fb = b.family();
        for (size_t i = 0; i < std::min(fa.size(), fb.size()); ++i) ghost_to(*fa[i], *fb[i]);
    };
    ghost(*starting->submobjects[1], *starting->submobjects[0]);
    ghost(*ending->submobjects[0], *ending->submobjects[1]);
    extra = {ending};
    if (has_path_func) path = path_func;
    else if (has_arc_center) path = path_along_circles(path_arc, path_arc_center, path_arc_axis);
    else path = path_along_arc(path_arc, path_arc_axis);
    interpolate(0);
}

void FadeTransform::interpolate_submobject(VMobject& sub, const VMobject& start, const std::vector<const VMobject*>& ex, double a) {
    sub.interpolate(start, *ex[0], a, path);
}

void FadeTransform::clean_up_from_scene(Scene& s) {
    s.remove(mobject);
    if (saved) restore_state(*source, *saved);
    s.add(target);
}

// ------------------------------------------------------------------ Homotopy / ApplyWave
Homotopy::Homotopy(MobPtr m, std::function<Vec3(const Vec3&, double)> f) : Animation(std::move(m)), function(std::move(f)) {
    run_time = 3;
}
void Homotopy::interpolate_submobject(VMobject& sub, const VMobject& start, const std::vector<const VMobject*>&, double a) {
    // VMobject.apply_function: the handles are pulled close to their anchors first (factor 0.01) and pushed out
    // again afterwards, so a curve bends with its anchors instead of with its control points.
    sub.points = start.points;
    auto& pts = sub.points;
    size_t i = 0;
    for (; i + 3 < pts.size(); i += 4) {
        Vec3 a1 = function(pts[i], a), a2 = function(pts[i + 3], a);
        Vec3 h1 = function(pts[i] + (pts[i + 1] - pts[i]) * 0.01, a), h2 = function(pts[i + 3] + (pts[i + 2] - pts[i + 3]) * 0.01, a);
        pts[i] = a1;
        pts[i + 1] = a1 + (h1 - a1) * 100;
        pts[i + 2] = a2 + (h2 - a2) * 100;
        pts[i + 3] = a2;
    }
    for (; i < pts.size(); ++i) pts[i] = function(pts[i], a);  // incomplete group: Mobject.apply_function maps every point
}

AnimPtr ApplyWave(MobPtr m, const Vec3& direction, double amplitude, RateFunc wave_func, double time_width, int ripples) {
    if (!wave_func) wave_func = [](double t) { return smooth(t); };
    Vec3 lo, hi;
    m->bounding_box(lo, hi, true);  // get_left()[0] / get_right()[0]: the anchors only
    double x_min = lo.x, x_max = hi.x;
    Vec3 vect = direction.normalized() * amplitude;
    ripples = std::max(1, ripples);
    auto wave = [wave_func, ripples](double t) -> double {
        t = 1 - t;
        if (!(t < 1) || !(t > 0)) return 0;
        int phases = ripples * 2;
        int phase = (int)(t * phases);
        if (phase == 0) return wave_func(t * phases);  // the first ripple swells up
        if (phase == phases - 1) {                      // the last one settles down
            t -= (double)phase / phases;
            return (1 - wave_func(t * phases)) * (2 * (ripples % 2) - 1);
        }
        phase = (phase - 1) / 2;                        // in between: swing from one side to the other
        t -= (2.0 * phase + 1) / phases;
        return (1 - 2 * wave_func(t * ripples)) * (1 - 2 * (phase % 2));
    };
    auto a = std::make_shared<Homotopy>(std::move(m), [=](const Vec3& p, double t) {
        double upper = t * (1 + time_width), lower = upper - time_width;
        double relative_x = x_max > x_min ? (p.x - x_min) / (x_max - x_min) : 0.5;
        double wave_phase = time_width != 0 ? (relative_x - lower) / (upper - lower) : 0;
        return p + vect * wave(wave_phase);
    });
    a->run_time = 2;
    return a;
}

// ------------------------------------------------------------------ Rotating / Flash / FocusOn / Broadcast
std::shared_ptr<Rotate> Rotating(MobPtr m, double angle, const Vec3& axis) {
    auto r = std::make_shared<Rotate>(std::move(m), angle, axis);
    r->run_time = 5;
    r->rate_func = linear;
    r->honour_about_edge = true;
    return r;
}

std::shared_ptr<AnimationGroup> Flash(const Vec3& point, double line_length, int num_lines, double flash_radius,
                                      double line_stroke_width, const Color& color, double time_width, double run_time) {
    std::vector<AnimPtr> anims;
    for (int i = 0; i < num_lines; ++i) {
        auto line = Line(point + RIGHT * flash_radius, point + RIGHT * (flash_radius + line_length));
        line->rotate(TAU * i / num_lines, OUT, point);
        line->set_color(color);
        line->stroke_width = line_stroke_width;
        auto f = std::make_shared<ShowPassingFlash>(line, time_width);
        f->run_time = run_time;
        anims.push_back(f);
    }
    return std::make_shared<AnimationGroup>(anims);
}

namespace {
class FocusOnAnim : public Transform {
public:
    MobPtr focus;
    using Transform::Transform;
    void interpolate(double alpha) override {
        if (focus && target_copy) target_copy->move_to(focus->get_center());  // the target dot's updater runs before every frame
        Transform::interpolate(alpha);
    }
};
}  // namespace

AnimPtr FocusOn(const Vec3& focus_point, double opacity, const Color& color, MobPtr focus) {
    auto big = Dot(ORIGIN, frame_x_radius() + frame_y_radius());  // frame_x_radius + frame_y_radius
    big->fill_color = color;
    big->fill_opacity = 0;
    auto little = Dot(focus_point, 0);
    little->fill_color = color;
    little->fill_opacity = opacity;
    auto t = std::make_shared<FocusOnAnim>(big, little);
    t->focus = std::move(focus);
    t->run_time = 2;
    t->remover = true;
    return t;
}

std::shared_ptr<AnimationGroup> Broadcast(MobPtr m, const Vec3& focal_point, int n_mobs, double initial_opacity,
                                          double final_opacity, double initial_width, bool remover, double lag_ratio) {
    bool filled = m->fill_opacity != 0;
    auto set_opacity = [filled](VMobject& x, double o) {
        if (filled) x.set_opacity(o);
        else for (auto* f : x.family()) f->stroke_opacity = o;
    };
    std::vector<AnimPtr> anims;
    for (int i = 0; i < n_mobs; ++i) {
        auto mob = m->copy();
        set_opacity(*mob, final_opacity);
        mob->move_to(focal_point);
        auto saved = mob->copy();  // save_state; the animation is Restore(mob)
        double w = mob->width();
        if (w > 1e-12) mob->scale(initial_width / w);
        set_opacity(*mob, initial_opacity);
        auto t = std::make_shared<Transform>(mob, saved);
        t->remover = remover;
        anims.push_back(t);
    }
    auto g = std::make_shared<AnimationGroup>(anims, lag_ratio);
    g->run_time = 3;
    return g;
}

std::shared_ptr<AnimationGroup> ShowPassingFlashWithThinningStrokeWidth(MobPtr m, int n_segments, double time_width) {
    std::vector<AnimPtr> anims;
    double max_width = m->stroke_width;
    for (int i = 0; i < n_segments; ++i) {
        double f = n_segments > 1 ? (double)i / (n_segments - 1) : 0;  // widths 0..max, time widths max..0
        auto c = m->copy();
        c->set_stroke_width(max_width * f);
        anims.push_back(std::make_shared<ShowPassingFlash>(c, time_width * (1 - f)));
    }
    return std::make_shared<AnimationGroup>(anims);
}

// ------------------------------------------------------------------ Blink
Blink::Blink(MobPtr m, double on, double off, int n, bool hide)
    : Animation(std::move(m)), time_on(on), time_off(off), blinks(std::max(0, n)), hide_at_end(hide) {
    rate_func = linear;  // a Succession
    run_time = blinks * (time_on + time_off) + (hide_at_end ? 0 : time_on);
}
void Blink::interpolate(double alpha) {
    double cycle = time_on + time_off, total = blinks * cycle + (hide_at_end ? 0 : time_on);
    double t = rate_func(alpha) * total;
    bool visible = t >= blinks * cycle ? !hide_at_end : std::fmod(t, cycle) < time_on;
    mobject->set_opacity(visible ? 1 : 0);
}

// ------------------------------------------------------------------ ShowIncreasingSubsets and friends
ShowIncreasingSubsets::ShowIncreasingSubsets(MobPtr group) : Animation(std::move(group)) { restore_on_remove = false; }
void ShowIncreasingSubsets::interpolate(double alpha) {
    auto& subs = mobject->submobjects;
    double n = (double)subs.size();
    double value = reverse_rate ? 1 - rate_func(alpha) : rate_func(alpha);
    double x = value * n, rounded = int_func == Int::Ceil ? std::ceil(x) : int_func == Int::Round ? std::nearbyint(x) : std::floor(x);
    double index = std::clamp(rounded, 0.0, n);
    for (size_t i = 0; i < subs.size(); ++i) {
        bool on = one_by_one ? (double)(i + 1) == index : (double)i < index;
        subs[i]->set_opacity(on ? 1 : 0);
    }
}

AnimPtr AddTextLetterByLetter(MobPtr text, double time_per_char, double fps, bool remove) {
    size_t n = text->submobjects.size();
    auto a = std::make_shared<ShowIncreasingSubsets>(std::move(text));
    a->int_func = ShowIncreasingSubsets::Int::Ceil;
    a->rate_func = linear;
    a->run_time = std::max(1.0 / std::max(1.0, fps), time_per_char) * (double)n;
    a->introducer = !remove;
    a->remover = remove;
    a->reverse_rate = remove;
    return a;
}

TypeWithCursor::TypeWithCursor(MobPtr text, MobPtr cursor_mob, double time_per_char, double fps, bool untype)
    : ShowIncreasingSubsets(std::move(text)), cursor(std::move(cursor_mob)) {
    all = mobject->submobjects;
    int_func = Int::Ceil;
    rate_func = linear;
    run_time = std::max(1.0 / std::max(1.0, fps), time_per_char) * (double)all.size();
    introducer = !untype;
    remover = untype;
    reverse_rate = untype;
}
void TypeWithCursor::begin() {
    y_cursor = cursor->get_center().y;
    initial_y = mobject->get_center().y;
    cursor->set_opacity(0);
    mobject->add(cursor);
    interpolate(0);
}
void TypeWithCursor::interpolate(double alpha) {
    double n = (double)all.size();
    double value = reverse_rate ? 1 - rate_func(alpha) : rate_func(alpha);
    size_t index = (size_t)std::clamp(std::ceil(value * n), 0.0, n);
    for (size_t i = 0; i < all.size(); ++i) all[i]->set_opacity(i < index ? 1 : 0);
    if (all.empty()) return;
    if (index != 0) cursor->next_to(*all[index - 1], RIGHT, buff);
    else cursor->move_to(all[0]->get_center());
    cursor->shift(UP * ((keep_cursor_y ? y_cursor : initial_y) - cursor->get_center().y));
    cursor->set_opacity(1);
}
void TypeWithCursor::finish() {
    if (!leave_cursor_on) {
        auto& s = mobject->submobjects;
        s.erase(std::remove(s.begin(), s.end(), cursor), s.end());
    }
    interpolate(1);  // ends with cursor.set_opacity(1), also when the cursor was just taken out (Manim's order)
}
void TypeWithCursor::clean_up_from_scene(Scene& s) {
    if (!leave_cursor_on) s.remove(cursor);
    ShowIncreasingSubsets::clean_up_from_scene(s);
}

// ------------------------------------------------------------------ SpiralIn
SpiralIn::SpiralIn(MobPtr shapes) : Animation(std::move(shapes)) { introducer = true; }
void SpiralIn::begin() {
    starting = mobject->copy();
    center = mobject->get_center();
    interpolate(0);
}
void SpiralIn::interpolate(double alpha) {
    double a = rate_func(alpha);
    size_t n = std::min(mobject->submobjects.size(), starting->submobjects.size());
    for (size_t i = 0; i < n; ++i) {
        VMobject& shape = *mobject->submobjects[i];
        const VMobject& original = *starting->submobjects[i];
        restore_state(shape, original);
        Vec3 final_position = original.get_center();
        Vec3 initial_position = final_position + (final_position - center) * scale_factor;
        shape.shift((initial_position - final_position) * (1 - a));
        shape.rotate(TAU * a, OUT, center);
        shape.rotate(-TAU * a, OUT, shape.center_of_mass());
        double fo = original.fill_opacity, so = original.stroke_opacity;
        double k = fade_in_fraction > 0 ? std::min(1.0, a / fade_in_fraction) : 1.0;
        for (auto* f : shape.family()) { f->fill_opacity = fo * k; f->stroke_opacity = so * k; }
    }
}

// ------------------------------------------------------------------ ManimBanner
AnimPtr BannerCreate(MobPtr banner, double run_time) {
    if (banner->submobjects.size() < 2) throw std::runtime_error("Create: this ManimBanner has no shapes");
    auto spiral = std::make_shared<SpiralIn>(banner->submobjects[0]);
    spiral->run_time = run_time;
    auto fade = FadeIn(banner->submobjects[1]);
    fade->run_time = run_time / 2;
    auto g = std::make_shared<AnimationGroup>(std::vector<AnimPtr>{spiral, fade}, 0.1);
    g->own_timing = true;
    return g;
}

namespace {
// Manim's Succession of two UpdateFromAlphaFuncs (slide_and_uncover for 2/3 of the time, slide_back for the rest),
// written as a function of alpha: nothing is carried from frame to frame.
class BannerExpandAnim : public Animation {
public:
    int dir;  // -1 left, 0 center, 1 right
    BannerExpandAnim(MobPtr b, int d) : Animation(std::move(b)), dir(d) { run_time = 1.5; }
    void begin() override {
        if (mobject->type_name != "ManimBanner" || mobject->submobjects.size() != 2)
            throw std::runtime_error("expand() needs a ManimBanner that has not been expanded yet");
        shapes = mobject->submobjects[0];
        M = mobject->submobjects[1];
        if (shapes->submobjects.size() < 3) throw std::runtime_error("expand(): the banner has lost its shapes");
        anim = ManimBannerAnim(*mobject, &sf);
        clone = anim->submobjects.back()->copy();
        clone->move_to(shapes->get_center());
        shapes0 = shapes->copy(); M0 = M->copy(); anim0 = anim->copy(); clone0 = clone->copy();
        interpolate(0);
    }
    void interpolate(double alpha) override {
        static const RateFunc cubic = rate_func_by_name("ease_in_out_cubic");
        const double offset = 6.25 * sf, overshoot = 0.8 * sf;
        const double s = dir > 0 ? 1.0 : dir == 0 ? 0.5 : 0.0, l = 1.0 - s;
        bool back = alpha >= 2.0 / 3 - 1e-9, done = alpha >= 1 - 1e-9;
        double out = (back ? 1.0 : cubic(alpha * 1.5)) * (offset + overshoot);
        double in = back ? smooth(std::clamp((alpha - 2.0 / 3) * 3, 0.0, 1.0)) * overshoot : 0.0;
        auto put = [](VMobject& m, const VMobject& from, double dx) {
            restore_state(m, from);
            m.shift(RIGHT * dx);
        };
        put(*shapes, *shapes0, s * (out - in));
        put(*M, *M0, -l * (out - in));
        put(*anim, *anim0, -l * (out - in));
        put(*clone, *clone0, -l * (out - in));
        // a letter appears once the square has passed it (on the way out)
        double square = shapes0->submobjects[1]->get_center().x + s * out;
        std::vector<MobPtr> seen;
        for (size_t i = 0; i < anim->submobjects.size(); ++i) {
            auto& letter = anim->submobjects[i];
            bool passed = square > anim0->submobjects[i]->get_center().x - l * out;
            if (passed) seen.insert(seen.begin(), letter);
            if (passed || back) letter->set_opacity(1);
        }
        if (back) {
            clone->set_opacity(1);
            clone->move_to(anim->submobjects.back()->get_center());
        }
        auto& subs = mobject->submobjects;
        subs.clear();
        // Manim also leaves the uncovered letters in the banner next to "anim"; a family lists them once, so they are dropped here
        if (done) subs.push_back(shapes);
        if (back) subs.push_back(anim);
        if (!back) subs.insert(subs.end(), seen.begin(), seen.end());
        if (!done) subs.push_back(shapes);
        subs.push_back(M);
        if (!done) subs.push_back(clone);
    }
    void finish() override { interpolate(1.0); }
private:
    MobPtr shapes, M, anim, clone, shapes0, M0, anim0, clone0;
    double sf = 1;
};
}  // namespace

AnimPtr BannerExpand(MobPtr banner, const std::string& direction) {
    if (direction != "left" && direction != "right" && direction != "center")
        throw std::runtime_error("expand(): direction must be 'left', 'right' or 'center'");
    return std::make_shared<BannerExpandAnim>(std::move(banner), direction == "left" ? -1 : direction == "right" ? 1 : 0);
}

}  // namespace mc
