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
void Scene::add(const std::vector<MobPtr>& ms) {
    // Scene.add: restructure_mobjects(to_remove=the families of the new and the foreground mobjects), then append both
    std::vector<MobPtr> added;
    for (auto& m : ms) if (m) added.push_back(m);
    added.insert(added.end(), foreground.begin(), foreground.end());
    std::set<const VMobject*> fam;
    for (auto& m : added) for (auto* f : m->family()) fam.insert(f);
    restructure(fam);
    mobjects.insert(mobjects.end(), added.begin(), added.end());
}
void Scene::remove(const std::vector<MobPtr>& ms) {
    std::set<const VMobject*> gone;  // Scene.remove: restructure_mobjects(extract_families=False), both lists
    for (auto& m : ms) if (m) gone.insert(m.get());
    if (gone.empty()) return;
    restructure(gone);
    std::vector<MobPtr> out;
    restructure_list(foreground, gone, out);
    foreground = std::move(out);
}
void Scene::remove(const MobPtr& m) { remove(std::vector<MobPtr>{m}); }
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
    if (!replace_in_list(mobjects, a, b) && !replace_in_list(foreground, a, b)) add(b);  // Manim raises ValueError; the preview adds the target
}

// ------------------------------------------------------------------ Animation
void Animation::begin() {
    starting = mobject->copy();
    interpolate(0);
}

void Animation::setup_scene(Scene& s) {
    // Manim: an introducer adds its mobject itself, and Scene.play adds every other animated mobject that is not
    // in the scene yet (Scene.add_mobjects_from_animations: add_to_scene).
    if (!mobject || !introducer) return;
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
        fd[i]->copy_style(*fs[i]);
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
    double v = alpha * full - index * lag_ratio;  // (Manim's rate functions stay in 0 .. 1 themselves, a lambda of the script does not)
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
    if (remover) s.remove(mobject);
    if (!restore_on_remove || !starting) return;  // (also without remover: play(FadeOut(m), remover=False) shows m again)
    // FadeOut.clean_up_from_scene: interpolate(0), which is the faded end, not the start, with a rate function that is not 0 there
    if (dynamic_cast<Transform*>(this) && rate_func(reverse_rate ? 1 : 0) != 0) interpolate(0);
    else restore_state(*mobject, *starting);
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
    for (auto* sm : outline->family()) { sm->update_fill_rgbas({}, {0.0}); sm->fill_opacity = 0; }  // (a gradient: its first row)
    for (auto* sm : outline->family()) {
        // Manim get_outline: set_fill(opacity=0), then get_stroke_color (the stroke colour either way); the opacity is kept.
        // set_stroke has family=True and the members come parent first: a member with points paints its submobjects,
        // and these then find that colour as their own (creation.py:257-269)
        if (!sm->has_points()) continue;
        auto rows = sm->stroke_rgbas();  // get_stroke_color: the first row of a gradient
        Color c = has_stroke_color ? stroke_color : rows.empty() ? sm->stroke_color : Color{rows[0].r, rows[0].g, rows[0].b, 1};
        // set_stroke(color=one colour): update_rgbas_array cuts a gradient down to that row
        for (auto* f : sm->family()) { f->update_stroke_rgbas({c}, {}); f->stroke_width = stroke_width; }
    }
    extra = {outline};
    interpolate(0);
}
void DrawBorderThenFill::interpolate_submobject(VMobject& sub, const VMobject& start, const std::vector<const VMobject*>& ex,
                                                double a) {
    const VMobject& outline = *ex[0];
    if (a < 0.5) {  // integer_interpolate(0, 2, alpha) limits alpha to [0, 1]
        sub.pointwise_become_partial(outline, 0, std::max(0.0, a * 2));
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
    target_copy = prepared_target ? prepared_target : make_target ? make_target(*mobject) : (target ? target->copy() : mobject->copy());
    prepared_target = nullptr;
    // .animate: _AnimationBuilder.__init__ calls mobject.generate_target() and applies the methods to that target
    // (mobject.py:3352), so a target prepared before is replaced
    if (on_finish && target_copy) { target_copy->target = nullptr; mobject->target = nullptr; mobject->target = target && !make_target ? target : target_copy->copy(); }
    if (has_path_func) path = path_func;
    else if (has_arc_center) path = path_along_circles(path_arc, path_arc_center, path_arc_axis);
    else path = spiral_angle != 0 ? spiral_path(spiral_angle, path_arc_axis) : path_along_arc(path_arc, path_arc_axis);
    mobject->align_data(*target_copy);
    // (create_starting_mobject works on a copy: a member without points, a number or a group, never takes the faded style)
    starting = make_start ? make_start(*mobject) : mobject->copy();
    extra = {target_copy};
    target_made = nullptr;
    if (make_target || !target)
        for (auto* f : target_copy->family()) if (!f->updaters.empty()) { target_made = target_copy->copy(); break; }
    interpolate(0);
}

void Transform::update_mobjects(double dt) {  // get_all_mobjects: starting_mobject, target_mobject, target_copy
    if (starting) run_updaters(*starting, dt);
    if (auto& t = make_target || !target ? target_made : target) if (t != mobject) run_updaters(*t, dt);
    if (target_copy) run_updaters(*target_copy, dt);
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
    t->restore_on_remove = true;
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

AnimPtr Indicate(MobPtr m, double sf, const Color& c, bool recolor) {
    auto t = make_tf(std::move(m));
    t->rate_func = there_and_back;
    t->make_target = [sf, c, recolor](const VMobject& mob) {
        auto s = mob.copy();
        scale_mob(*s, sf);
        if (recolor) s->set_color(c);  // (Indicate(color=None): set_color(None) leaves the colours)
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

void prepare_animations(const std::vector<AnimPtr>& anims) {
    for (auto& a : anims) {
        auto* t = dynamic_cast<Transform*>(a.get());
        if (!t || !t->on_finish || !t->make_target || !t->mobject || !t->mobject->target) continue;
        t->target = t->mobject->target;
        t->make_target = nullptr;
    }
}

// ------------------------------------------------------------------ ShowPassingFlash / Circumscribe
ShowPassingFlash::ShowPassingFlash(MobPtr m, double tw) : Animation(std::move(m)), time_width(tw) {
    introducer = true;
    remover = true;
    restore_on_remove = true;  // ShowPassingFlash.clean_up_from_scene: pointwise_become_partial(start, 0, 1)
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
    Vec3 point, arrow_end;
    line_ends(*arrow, point, arrow_end);  // arrow.get_start(): the point of the start tip of a DoubleArrow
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
Rotate::Rotate(MobPtr m, double a, const Vec3& ax) : Animation(std::move(m)), angle(a), axis(ax) {
    if (mobject) about_point = mobject->get_center();  // Rotate.__init__ (not when it begins: Succession(s.animate.shift(UP), Rotate(s)))
}
void Rotate::begin() {
    // Rotate sets about_point = get_center() itself, so about_edge is ignored; Rotating passes it on to rotate()
    if (!has_about_point && honour_about_edge) about_point = mobject->get_critical_point(about_edge);
    // Rotate is a Transform to a rotated copy along path_along_circles(angle, about_point) (rotation.py:118-146): the copy
    // is updated at every frame like the start, so what an updater of the mobject adds is not turned with it
    if (!honour_about_edge) {
        auto target = mobject->copy();
        target->rotate(angle, axis, about_point);
        extra = {target};
    }
    Animation::begin();
}
void Rotate::interpolate(double alpha) {
    // Rotating: become(starting_mobject), then rotate(..., about_point=None, about_edge): the centre is that of the start now
    if (honour_about_edge && !has_about_point && starting) about_point = starting->get_critical_point(about_edge);
    Animation::interpolate(alpha);
}
void Rotate::interpolate_submobject(VMobject& sub, const VMobject& start, const std::vector<const VMobject*>& ex, double a) {
    // the style too: another animation of the same play may have changed it (FadeIn before a Rotate that began with it faded)
    if (!ex.empty() && ex[0] && ex[0]->points.size() == start.points.size()) sub.interpolate(start, *ex[0], a, path_along_circles(angle, about_point, axis));
    else {
        sub.interpolate(start, start, 0, path_along_arc(0, OUT));
        sub.points = start.points;
        for (auto& p : sub.points) p = about_point + rotate_vec(p - about_point, a * angle, axis);
    }
    // Rotating does become(start).rotate(alpha * angle): the sheen direction turns with it. Rotate is a Transform to the turned
    // copy: the direction goes straight from the one to the other (interpolate_color)
    sub.copy_style(start);
    sub.sheen_direction = honour_about_edge ? rotate_vec(start.sheen_direction, a * angle, axis)
                                            : lerp(start.sheen_direction, rotate_vec(start.sheen_direction, angle, axis), a);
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
    auto fs = starting->family_with_points();  // (get_all_families_zipped: the members with points)
    // One frame as Manim does it (indication.py:556): every member gets its starting points, then member.scale() and
    // member.rotate(), which work on the member's whole family (Arrow.scale takes the tips off and puts them back), about
    // self.mobject.get_center() as it is at that moment. The members not reached yet are still as the frame before left
    // them, so a frame depends on the frames before it.
    auto frame = [&](double at) {
        auto fm = mobject->family_with_points();
        for (size_t i = 0; i < std::min(fm.size(), fs.size()); ++i) {
            double a = sub_alpha(at, i, fs.size());
            double s = lerp(1.0, scale_value, there_and_back(a));  // Manim: interpolate(1, scale_value, there_and_back(alpha))
            double ang = there_and_back(a) * std::sin(n_wiggles * PI * a) * rotation_angle;
            fm[i]->points = fs[i]->points;
            Vec3 cs = has_scale_about ? scale_about_point : mobject->get_center();
            if (fm[i]->attrs.count("arrow")) arrow_scale(*fm[i], s, &cs); else fm[i]->scale(s, cs);
            fm[i]->rotate(ang, OUT, has_rotate_about ? rotate_about_point : mobject->get_center());
        }
    };
    alpha = std::clamp(alpha, 0.0, 1.0);
    if (stepped) { frame(alpha); return; }  // on the live mobject, as the frame before and the other animations of the play left it
    size_t members = mobject->family_with_points().size(), n_points = 0;
    for (auto* f : fs) n_points += f->points.size();
    double frames = std::max(1.0, fps * run_time);
    // (one member: nothing is left over from the frame before. A very large family: only this frame, from the start)
    if (members > 1 && (double)members * (double)n_points * alpha * frames < 2e8) {
        auto fm = mobject->family_with_points();
        for (size_t i = 0; i < std::min(fm.size(), fs.size()); ++i) fm[i]->points = fs[i]->points;  // (only the points: the style is not Wiggle's)
        double last = 0;
        frame(0);  // begin()
        for (long k = 0; k / frames <= alpha + 1e-9; ++k) frame(last = k / frames);
        if (alpha - last > 1e-9) frame(alpha);
    } else frame(alpha);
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
static void group_members(const AnimationGroup& g, std::vector<MobPtr>& out);
void AnimationGroup::begin() {
    // AnimationGroup.begin (composition.py:84): the updating of the group is suspended before its animations begin, so the
    // copies they go between are made suspended and no updater runs while the group plays (a single animation copies first)
    begun.assign(anims.size(), 0);
    finished.assign(anims.size(), 0);
    group_time = 0;
    if (suspend_mobject_updating) {   // the group has not the mobjects of introducers: those are suspended when their animation begins, after it has copied them
        std::vector<MobPtr> members;
        group_members(*this, members);
        for (auto& m : members) for (auto* f : m->family()) f->updating_suspended = true;
    }
    for (auto& a : anims) a->begin();
}
// AnimationGroup.update_mobjects: only the children the last interpolate() left running (none before the first one)
void AnimationGroup::update_mobjects(double dt) {
    for (size_t i = 0; i < anims.size(); ++i)
        if (i >= begun.size() || (begun[i] && !finished[i])) anims[i]->update_mobjects(dt);
}
// AnimationGroup.interpolate (composition.py:176): a child that has not begun yet is not touched, one that has ended is moved
// to its end once and then left alone; when the rate function takes the time back, the children go back to their start.
void AnimationGroup::interpolate(double alpha) {
    const double time = rate_func(alpha) * max_end;
    const bool back = time < group_time;
    if (begun.size() != anims.size()) { begun.assign(anims.size(), 0); finished.assign(anims.size(), 0); }
    std::vector<size_t> now;
    for (size_t i = 0; i < anims.size(); ++i) {
        const bool now_begun = time >= starts[i], now_finished = time > starts[i] + anims[i]->run_time;
        if ((begun[i] || now_begun) && (!finished[i] || !now_finished)) now.push_back(i);
        begun[i] = now_begun;
        finished[i] = now_finished;
    }
    // one jump to this time instead of the frames before it: what is over comes first, in the order in which it ended (two that move one mobject)
    if (!stepped && !back)
        std::stable_sort(now.begin(), now.end(), [&](size_t x, size_t y) {
            if (!finished[x] || !finished[y]) return finished[x] > finished[y];
            return starts[x] + anims[x]->run_time < starts[y] + anims[y]->run_time;
        });
    for (size_t i : now) {
        const double end = starts[i] + anims[i]->run_time;
        const bool zero = end - starts[i] == 0;
        double sub = (time - starts[i]) / (zero ? 1.0 : end - starts[i]);
        if (back) { if (sub < 0 || zero) sub = 0; }
        else if (sub > 1 || zero) sub = 1;
        anims[i]->interpolate(sub);
    }
    group_time = time;
}
void AnimationGroup::finish() { for (auto& a : anims) end_animation(*a); std::fill(begun.begin(), begun.end(), 1); std::fill(finished.begin(), finished.end(), 1); }
void AnimationGroup::group_of(std::vector<MobPtr>& mobjects, std::vector<Animation*>& children) const {
    for (auto& a : anims) {
        if (a->introducer) continue;
        bool is_group = dynamic_cast<const AnimationGroup*>(a.get()) != nullptr;
        if (!is_group && !a->mobject) continue;
        if (!is_group) {  // remove_list_redundancies keeps the last one
            auto it = std::find(mobjects.begin(), mobjects.end(), a->mobject);
            if (it != mobjects.end()) { children.erase(children.begin() + (it - mobjects.begin())); mobjects.erase(it); }
        }
        mobjects.push_back(is_group ? nullptr : a->mobject);
        children.push_back(a.get());
    }
}
void AnimationGroup::setup_scene(Scene& s) { for (auto& a : anims) a->setup_scene(s); }
static void group_members(const AnimationGroup& g, std::vector<MobPtr>& out) {
    if (g.own_group) { out.push_back(g.own_group); return; }
    for (auto& a : g.anims) {
        if (a->introducer) continue;
        if (auto* sub = dynamic_cast<const AnimationGroup*>(a.get())) { if (sub->own_group) out.push_back(sub->own_group); else group_members(*sub, out); }
        else if (a->mobject) out.push_back(a->mobject);
    }
}
void AnimationGroup::add_to_scene(Scene& s) {
    if (own_group) { if (!s.in_family(own_group.get())) s.add(own_group); return; }
    if (!add_group) { for (auto& a : anims) a->add_to_scene(s); return; }
    // AnimationGroup.__init__: group = Group(*remove_list_redundancies(mobjects of the non-introducers)), which Scene.play
    // adds (the members leave the places they had and go to the end, in animation order)
    std::function<std::vector<MobPtr>(const AnimationGroup&)> group = [&](const AnimationGroup& g) {
        std::vector<MobPtr> all, members;  // (a group in the group is a Group of its own: a mobject of both has two places, and is updated twice)
        for (auto& a : g.anims) {
            auto* sub = dynamic_cast<const AnimationGroup*>(a.get());
            if (a->introducer) continue;
            if (sub && !sub->own_group) { auto inner = group(*sub); if (!inner.empty()) all.push_back(VGroup(inner)); }
            else if (MobPtr m = sub ? sub->own_group : a->mobject) all.push_back(m);
        }
        std::set<const VMobject*> used;
        for (auto it = all.rbegin(); it != all.rend(); ++it)  // remove_list_redundancies keeps the last occurrence
            if (used.insert(it->get()).second) members.push_back(*it);
        std::reverse(members.begin(), members.end());
        return members;
    };
    const std::vector<MobPtr> members = group(*this);
    s.add(members.empty() ? std::vector<MobPtr>{} : std::vector<MobPtr>{VGroup(members)});  // (an empty Group: only the foreground moves)
}
// AnimationGroup.clean_up_from_scene: a remover group makes removers of its children
void AnimationGroup::clean_up_from_scene(Scene& s) {
    for (auto& a : anims) {
        if (remover) a->remover = true;
        a->clean_up_from_scene(s);
    }
}


void PhaseFlow::interpolate(double alpha) {
    // Every call moves the live mobject on (movement.py:237), so what an updater does to it in between stays. Evaluated at a
    // single time, the frames before are gone through from the start.
    if (!stepped) { restore_state(*mobject, *starting); last = 0; last_frame = 0; }
    alpha = std::clamp(alpha, 0.0, 1.0);
    double frames = std::max(1.0, fps * run_time);
    auto step = [&](double to) {
        double dt = virtual_time * (rate_func(to) - rate_func(last));
        mobject->apply_function([&](const Vec3& p) { return p + function(p) * dt; });
        last = to;
    };
    while ((last_frame + 1) / frames <= alpha + 1e-9) step(++last_frame / frames);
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
    // center() and set(height=1) of the member with its own submobjects: the box of an Arrow has the tip in it
    MobPtr tmp = m.copy();
    tmp->shift(ORIGIN - tmp->get_center());
    double h = tmp->height();
    if (h != 0) scale_mob(*tmp, 1 / h);
    std::string key;
    for (auto& p : tmp->points)
        for (double v : {p.x, p.y, p.z}) key += std::to_string((long long)std::nearbyint(v * 1000)) + ",";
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
    if (m->has_points()) {
        out.add(shape_key(*m), m);
        m->saved_state = nullptr;  // get_mobject_key: mobject.save_state() ... mobject.restore(), so what was saved before is gone
        m->saved_state = m->copy();
    }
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
Succession::Succession(std::vector<AnimPtr> a, double lag_ratio) : AnimationGroup(std::move(a), lag_ratio) { add_group = true; }
void Succession::start_active() {
    if (active >= anims.size()) return;
    if (scene) anims[active]->setup_scene(*scene);
    anims[active]->begin();
    if (on_child_begin) on_child_begin(anims[active]);
}
void Succession::update_mobjects(double dt) { if (active < anims.size()) anims[active]->update_mobjects(dt); }
void Succession::next() {
    if (active < anims.size()) { end_animation(*anims[active]); if (on_child_finish) on_child_finish(anims[active]); }
    ++active;
    start_active();
}
void Succession::setup_scene(Scene& s) {
    scene = &s;
    // Succession._setup_scene: only an introducer adds the other mobjects here (Scene.play has added the Group of a plain one)
    if (introducer) for (auto& a : anims)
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
    anims[active]->interpolate(rt != 0 ? (time - starts[active]) / rt : 1.0);
}
void Succession::finish() { while (active < anims.size()) next(); }

// m.animate.method(...) makes its target when it is written (mobject.py:3563, generate_target and the methods on that target), and
// the animation takes m.target when its group (or play) is constructed, after all the arguments of that group were written
// (_AnimationBuilder.build). So in Succession(d1.animate.move_to(d2), d2.animate.move_to(d3)) d1 goes to where d2 was, and of two
// .animate of one mobject in a group both go to the target of the one written last.
static void animate_builders(const std::vector<AnimPtr>& anims, std::map<const VMobject*, Transform*>& latest) {
    std::vector<Transform*> direct;
    for (auto& a : anims) {
        if (auto* g = dynamic_cast<AnimationGroup*>(a.get())) { animate_builders(g->anims, latest); continue; }
        auto* t = dynamic_cast<Transform*>(a.get());
        if (t && t->on_finish && t->make_target && t->mobject) { latest[t->mobject.get()] = t; direct.push_back(t); }
    }
    for (auto* t : direct) {
        try { t->prepared_target = latest[t->mobject.get()]->make_target(*t->mobject); }
        catch (std::exception&) { t->prepared_target = nullptr; }  // (a method that fails: begin() says so)
    }
}
void prepare_animate_targets(const std::vector<AnimPtr>& anims) {
    std::map<const VMobject*, Transform*> latest;
    animate_builders(anims, latest);
}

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
            // mobject.width / height: a VectorizedPoint (what a mobject without members is filled up with) says 0.01
            src.stretch_to_fit(dst.width(), 0);
            src.stretch_to_fit(dst.height(), 1);
        } else {
            src.bounding_box(slo, shi);
            // rescale_to_fit(target.length_over_dim(dim), dim): nothing when the source has no length there (dim 2 in a flat scene)
            int d = dim_to_match;
            double want = d == 0 ? hi.x - lo.x : d == 1 ? hi.y - lo.y : hi.z - lo.z, have = d == 0 ? shi.x - slo.x : d == 1 ? shi.y - slo.y : shi.z - slo.z;
            if (have != 0) src.scale(want / have);
        }
        src.shift(dst.get_center() - src.get_center());
    }
    src.set_opacity(0);
}

void FadeTransform::begin() {
    saved = source->copy();
    source->saved_state = saved->copy();  // FadeTransform.__init__: mobject.save_state(); a later Restore(mobject) finds it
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
    std::vector<MobPtr> lines;
    if (num_lines > 0) num_lines = (int)std::ceil(TAU / (TAU / num_lines));  // np.arange(0, TAU, TAU / num_lines): rounding can give one more
    for (int i = 0; i < num_lines; ++i) {
        auto line = Line(point + RIGHT * flash_radius, point + RIGHT * (flash_radius + line_length));
        line->rotate(TAU * i / num_lines, OUT, point);
        line->set_color(color);
        line->stroke_width = line_stroke_width;
        auto f = std::make_shared<ShowPassingFlash>(line, time_width);
        f->run_time = run_time;
        anims.push_back(f);
        lines.push_back(line);
    }
    auto g = std::make_shared<AnimationGroup>(anims);
    g->own_group = VGroup(lines);  // super().__init__(*animations, group=self.lines)
    return g;
}

namespace {
class FocusOnAnim : public Transform {
public:
    MobPtr focus;
    using Transform::Transform;
    // The target dot's updater runs in update_mobjects, before the frame: an animation of the point that comes later in the play
    // has not moved it yet
    void update_mobjects(double dt) override {
        if (focus && target_copy) target_copy->move_to(focus->get_center());
        Transform::update_mobjects(dt);
    }
    void interpolate(double alpha) override {
        if (!stepped && focus && target_copy) target_copy->move_to(focus->get_center());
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
        if (w > 1e-12) scale_mob(*mob, initial_width / w);  // mob.set(width=...): an Arrow keeps the size of its tip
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
// Succession(*[on, off] * blinks, on): the children end at the running sums of their run times (np.add.accumulate), and the
// Succession goes to the next one as soon as current_time >= that end. -> the child that is active at `t`; total: the last end
static size_t blink_child(double time_on, double time_off, int blinks, bool hide_at_end, double t, double& total) {
    size_t n = (size_t)blinks * 2 + (hide_at_end ? 0 : 1), active = n;
    double start = 0;
    total = 0;
    for (size_t i = 0; i < n; ++i) {
        double rt = i % 2 == 0 ? time_on : time_off;
        if (active == n && !(t >= start + rt)) active = i;
        total = start + rt;
        start += rt;
    }
    return active;
}
Blink::Blink(MobPtr m, double on, double off, int n, bool hide)
    : Animation(std::move(m)), time_on(on), time_off(off), blinks(std::max(0, n)), hide_at_end(hide) {
    rate_func = linear;  // a Succession
    blink_child(time_on, time_off, blinks, hide_at_end, 0, run_time);
}
void Blink::interpolate(double alpha) {
    double total = 0;
    blink_child(time_on, time_off, blinks, hide_at_end, 0, total);
    size_t n = (size_t)blinks * 2 + (hide_at_end ? 0 : 1), active = blink_child(time_on, time_off, blinks, hide_at_end, rate_func(alpha) * total, total);
    if (stepped && over) return;
    over = active >= n;
    bool visible = active >= n ? !hide_at_end : active % 2 == 0;
    mobject->set_opacity(visible ? 1 : 0);
}

// ------------------------------------------------------------------ ShowIncreasingSubsets and friends
ShowIncreasingSubsets::ShowIncreasingSubsets(MobPtr group) : Animation(std::move(group)) { restore_on_remove = false; }
size_t ShowIncreasingSubsets::index_at(double alpha, size_t count) const {
    double n = (double)count, x = (reverse_rate ? 1 - rate_func(alpha) : rate_func(alpha)) * n;
    double k = int_lambda ? std::trunc(int_lambda(x)) : int_func == Int::Ceil ? std::ceil(x) : int_func == Int::Round ? std::nearbyint(x) : std::floor(x);
    if (k < 0) k += n;  // all_submobs[:index]: Python counts a negative index from the end (a rate function that goes below 0)
    return (size_t)std::clamp(k, 0.0, n);
}
void ShowIncreasingSubsets::interpolate(double alpha) {
    auto& subs = mobject->submobjects;
    double index = (double)index_at(alpha, subs.size());
    if (one_by_one) {
        // ShowSubmobjectsOneByOne.update_submobject_list hides the members before the newest one and shows that one; the ones
        // after it stay as an earlier frame left them (a count that goes down, reverse_rate_function, leaves them all visible).
        // So: the calls Manim has made up to here, begin's interpolate(0) and one per frame (creation.py:656-665)
        auto call = [&](double a) {
            size_t k = index_at(a, subs.size());
            for (size_t i = 0; i + 1 < k; ++i) subs[i]->set_opacity(0);
            if (k > 0) subs[k - 1]->set_opacity(1);
        };
        for (auto& m : subs) m->set_opacity(0);  // (the constructor)
        call(0);
        const double step = 1.0 / std::max(1.0, fps);
        if (run_time > 0)
            for (long long k = 0; k * step < run_time && k * step <= alpha * run_time + 1e-9; ++k) call(k * step / run_time);
        call(alpha);
        return;
    }
    for (size_t i = 0; i < subs.size(); ++i) subs[i]->set_opacity((double)i < index ? 1 : 0);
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
    this->fps = fps;
    introducer = !untype;
    remover = untype;
    reverse_rate = untype;
}
void TypeWithCursor::begin() {
    y_cursor = cursor->get_center().y;
    initial_y = mobject->get_center().y;
    cursor->set_opacity(0);
    auto& subs = mobject->submobjects;  // Mobject.add: a member that is there already moves to the end
    subs.erase(std::remove(subs.begin(), subs.end(), cursor), subs.end());
    mobject->add(cursor);
    cursor_home = cursor->get_center();
    interpolate(0);
}
void TypeWithCursor::interpolate(double alpha) {
    size_t index = index_at(alpha, all.size());
    for (size_t i = 0; i < all.size(); ++i) all[i]->set_opacity(i < index ? 1 : 0);
    if (all.empty()) return;
    if (index != 0 && all[index - 1] == cursor) {
        // the text had the cursor as a member already (UntypeWithCursor after TypeWithCursor): it is the last "letter", and
        // cursor.next_to(cursor) moves it right by its width and buff at every call: begin, and each frame with this index
        int calls = index_at(0, all.size()) == index ? 1 : 0;
        const double step = 1.0 / std::max(1.0, fps);
        for (long long k = 0; run_time > 0 && k * step < run_time && k * step <= alpha * run_time + 1e-9; ++k) calls += index_at(k * step / run_time, all.size()) == index;
        if (alpha >= 1) ++calls;  // finish
        cursor->move_to(cursor_home);
        cursor->shift(RIGHT * (calls * (cursor->width() + buff)));
    }
    else if (index != 0) cursor->next_to(*all[index - 1], RIGHT, buff);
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
    shapes = starting->copy();  // (update_mobjects runs the updaters of `starting`; the places come from the constructor)
    center = mobject->get_center();
    for (auto& shape : mobject->submobjects) {  // the constructor: move_to(initial_position), save_state(): what a later Restore(shape) goes to
        const Vec3 at = shape->get_center();
        shape->saved_state = nullptr;
        auto s = shape->copy();
        s->shift((at - center) * scale_factor);
        shape->saved_state = s;
    }
    interpolate(0);
}
void SpiralIn::interpolate(double alpha) {
    double a = rate_func(alpha);
    size_t n = std::min(mobject->submobjects.size(), shapes->submobjects.size());
    for (size_t i = 0; i < n; ++i) {
        VMobject& shape = *mobject->submobjects[i];
        const VMobject& original = *shapes->submobjects[i];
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
