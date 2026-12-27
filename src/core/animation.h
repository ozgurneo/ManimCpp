#pragma once
// Animations, ported from manim.animation.* (same timing, lag and alignment rules).
#include <functional>
#include <memory>
#include <set>
#include <vector>

#include "mobject.h"
#include "renderer.h"
#include "rate_functions.h"

namespace mc {

struct Scene {
    std::vector<MobPtr> mobjects;
    std::vector<MobPtr> foreground;  // Scene.foreground_mobjects: Scene.add puts them behind everything it adds
    Camera3D camera;  // ThreeDScene: copy it into CameraConfig::view before rendering
    bool contains(const MobPtr& m) const;
    bool in_family(const VMobject* m) const;  // in the scene, directly or inside a group
    void add(const MobPtr& m) { if (m) add(std::vector<MobPtr>{m}); }
    void add(const std::vector<MobPtr>& ms);     // Scene.add(*mobjects): all of them at once (a mobject given twice is there twice)
    void remove(const std::vector<MobPtr>& ms);
    void restructure(const std::set<const VMobject*>& to_remove);  // Scene.restructure_mobjects
    void remove(const MobPtr& m);
    void replace(const MobPtr& old_m, const MobPtr& new_m);
};

class Animation {
public:
    MobPtr mobject;
    double run_time = 1.0;
    RateFunc rate_func = [](double t) { return smooth(t); };
    double lag_ratio = 0.0;
    bool remover = false;
    bool introducer = false;
    bool reverse_order = false;    // stagger from the last submobject to the first (Unwrite's reverse=True)
    bool reverse_rate = false;     // Manim's reverse_rate_function
    // Manim's Animation.clean_up_from_scene only removes the mobject; FadeOut (interpolate(0)) and ShowPassingFlash also
    // write the state of the start back, member by member (the members stay the same objects).
    bool restore_on_remove = false;
    bool restore_by_family = false; // (not read any more: the state is always written member by member)
    bool suspend_mobject_updating = true;  // Manim: the updaters of the mobject stop while the animation plays
    bool changes_speed = false;    // a ChangeSpeed: its finish() gives the updaters of ChangeSpeed.add_updater their own dt back
    bool stepped = false;          // evaluated frame by frame on the live mobject (UpdateFromFunc then runs once per call)
    bool own_timing = false;       // run_time / rate_func / lag_ratio were already applied where the class wants them

    explicit Animation(MobPtr m) : mobject(std::move(m)) {}
    virtual ~Animation() = default;

    virtual void begin();
    virtual void interpolate(double alpha);  // alpha in [0,1], before the rate function
    virtual void finish() { interpolate(1.0); }
    // Manim's Animation.update_mobjects: the updaters of the animated mobject are suspended, but the copies the animation
    // interpolates between (start and target) keep theirs and are updated at every frame.
    virtual void update_mobjects(double dt);
    virtual void setup_scene(Scene& s);
    // Scene.add_mobjects_from_animations: what Scene.play adds before any animation begins (every non-introducer's mobject)
    virtual void add_to_scene(Scene& s);
    virtual void hide_at_construction() {}  // what the constructor does to the mobject in Manim (ShowIncreasingSubsets hides its members)
    virtual void clean_up_from_scene(Scene& s);

protected:
    MobPtr starting;
    std::vector<MobPtr> extra;  // e.g. Transform's target copy, zipped with the families
    virtual void interpolate_submobject(VMobject& sub, const VMobject& start, const std::vector<const VMobject*>& extra,
                                        double alpha) {}
    double sub_alpha(double alpha, size_t index, size_t n) const;
};

using AnimPtr = std::shared_ptr<Animation>;

// Manim's ChangeSpeed.dt / ChangeSpeed.is_changing_dt (class attributes there): the dt that ChangeSpeed.add_updater updaters see
// while a ChangeSpeed animation with affects_speed_updaters plays. Per thread, reset at the start of every evaluation.
struct SpeedState { double dt = 0; bool changing = false; };
SpeedState& speed_state();
inline void end_animation(Animation& a) { if (a.changes_speed) speed_state().changing = false; a.finish(); }  // ChangeSpeed.finish

// ---- creation ----
class Create : public Animation {
public:
    explicit Create(MobPtr m, bool reverse = false);
protected:
    void interpolate_submobject(VMobject& sub, const VMobject& start, const std::vector<const VMobject*>&, double a) override;
};
AnimPtr Uncreate(MobPtr m);

class DrawBorderThenFill : public Animation {
public:
    double stroke_width = 2.0;
    bool has_stroke_color = false;
    Color stroke_color;  // outline colour; default: each submobject's own colour
    explicit DrawBorderThenFill(MobPtr m);
    void begin() override;
protected:
    void interpolate_submobject(VMobject& sub, const VMobject& start, const std::vector<const VMobject*>& ex, double a) override;
};

class Write : public DrawBorderThenFill {
public:
    // reverse: Manim's Write(reverse=True): the order of the submobjects is inverted, the animation removes its mobject instead of
    // introducing it (remover = reverse unless given). reverse_rate: reverse_rate_function, which only Unwrite sets.
    explicit Write(MobPtr m, bool reverse = false, bool reverse_rate = false);
    void begin() override;
    void clean_up_from_scene(Scene& s) override;
private:
    bool reverse = false;  // Unwrite: Manim inverts the order of the submobjects (recursively) while it runs
};

// ---- transform family ----
using MobFactory = std::function<MobPtr(const VMobject&)>;

class Transform : public Animation {
public:
    MobPtr target;                // original target (for ReplacementTransform)
    double path_arc = 0;
    Vec3 path_arc_axis{0, 0, 1};
    bool replace_in_scene = false;
    double spiral_angle = 0;      // non-zero: Manim's spiral_path(angle) instead of path_arc
    MobFactory make_start;        // optional: state the mobject jumps to at begin()
    MobFactory make_target;       // optional: computes the target from the mobject
    MobPtr prepared_target;       // .animate: the target as it is when the play is written (prepare_animate_targets)
    // Manim's path_func parameter (wins over path_arc_centers and path_arc); nullptr = a straight path
    bool has_path_func = false;
    std::function<Vec3(const Vec3&, const Vec3&, double)> path_func;
    // path_arc_centers (one centre for every point): path_along_circles(path_arc, centre, path_arc_axis)
    bool has_arc_center = false;
    Vec3 path_arc_center;
    // _MethodAnimation.finish: the methods of .animate run on the mobject itself when the animation ends
    std::function<void(VMobject&)> on_finish;

    Transform(MobPtr m, MobPtr target_mob);
    void begin() override;
    void update_mobjects(double dt) override;
    void finish() override;
    void clean_up_from_scene(Scene& s) override;
protected:
    MobPtr target_copy, target_made;  // target_made: the target when it is not an object of the scene, kept for its updaters
    std::function<Vec3(const Vec3&, const Vec3&, double)> path;
    void interpolate_submobject(VMobject& sub, const VMobject& start, const std::vector<const VMobject*>& ex, double a) override;
};

AnimPtr ReplacementTransform(MobPtr a, MobPtr b);
AnimPtr TransformFromCopy(MobPtr a, MobPtr b, Scene* scene_for_copy);
// point_target: the shift came from target_position (FadeIn then starts at the target instead of coming from -shift)
AnimPtr FadeIn(MobPtr m, const Vec3& shift = ORIGIN, double scale = 1.0, bool point_target = false);
AnimPtr FadeOut(MobPtr m, const Vec3& shift = ORIGIN, double scale = 1.0);
// point_color: colour the mobject has while it is still a point (nullptr = its own colour)
AnimPtr GrowFromCenter(MobPtr m, const Color* point_color = nullptr);
AnimPtr GrowFromPoint(MobPtr m, const Vec3& point, const Color* point_color = nullptr);
AnimPtr GrowFromEdge(MobPtr m, const Vec3& edge, const Color* point_color = nullptr);
AnimPtr ShrinkToCenter(MobPtr m);
AnimPtr SpinInFromNothing(MobPtr m, double angle = PI / 2, const Color* point_color = nullptr);
AnimPtr Indicate(MobPtr m, double scale_factor = 1.2, const Color& color = Color::from_hex("#FFFF00"), bool recolor = true);
AnimPtr FadeToColor(MobPtr m, const Color& color);
AnimPtr ScaleInPlace(MobPtr m, double scale_factor);
// `.animate` style: target = copy of the mobject with `method` applied.
// run_on_finish: obj.animate semantics (the method also runs on the mobject itself at the end); ApplyMethod / ApplyFunction do not.
AnimPtr Animate(MobPtr m, std::function<void(VMobject&)> method, double path_arc = 0, bool run_on_finish = false);

// A short moving segment of the outline (Manim's ShowPassingFlash)
class ShowPassingFlash : public Animation {
public:
    double time_width = 0.1;
    ShowPassingFlash(MobPtr m, double time_width = 0.1);
protected:
    void interpolate_submobject(VMobject& sub, const VMobject& start, const std::vector<const VMobject*>&, double a) override;
};
// circle: surround with a circle instead of a rectangle. fade_in / fade_out: Manim's variants (FadeIn + Uncreate,
// Create + FadeOut, FadeIn + FadeOut), each half taking run_time / 2.
AnimPtr Circumscribe(MobPtr m, double buff = 0.1, const Color& color = Color::from_hex("#FFFF00"), double time_width = 0.3,
                     double stroke_width = 4, bool circle = false, bool fade_in = false, bool fade_out = false,
                     double run_time = 1);
AnimPtr GrowArrow(MobPtr arrow, const Color* point_color = nullptr);

class Rotate : public Animation {
public:
    double angle;
    Vec3 axis{0, 0, 1};
    bool has_about_point = false;
    Vec3 about_point;
    Vec3 about_edge{0, 0, 0};  // used when there is no about_point, by Rotating only (Rotate ignores about_edge)
    bool honour_about_edge = false;
    Rotate(MobPtr m, double angle, const Vec3& axis = OUT);
    void begin() override;
    void interpolate(double alpha) override;
protected:
    void interpolate_submobject(VMobject& sub, const VMobject& start, const std::vector<const VMobject*>&, double a) override;
};

class MoveAlongPath : public Animation {
public:
    MobPtr path;
    MoveAlongPath(MobPtr m, MobPtr path);
    void interpolate(double alpha) override;
};

class Wiggle : public Animation {
public:
    double scale_value = 1.1, rotation_angle = 0.01 * TAU;
    int n_wiggles = 6;
    double fps = 30;  // a frame depends on the frames before it (see interpolate)
    bool has_scale_about = false, has_rotate_about = false;
    Vec3 scale_about_point, rotate_about_point;  // default: the mobject's centre
    explicit Wiggle(MobPtr m);
    void interpolate(double alpha) override;
};

// Several animations played together, optionally staggered (AnimationGroup / LaggedStart).
class AnimationGroup : public Animation {
public:
    std::vector<AnimPtr> anims;
    double group_lag = 0;
    std::vector<double> starts;
    double max_end = 1;
    bool add_group = false;  // Scene.play adds Group(*mobjects of the non-introducer children) as one mobject
    AnimationGroup(std::vector<AnimPtr> a, double lag_ratio = 0);
    MobPtr own_group;        // AnimationGroup(..., group=g): the mobject of the animation instead of that Group
    void retime();  // starts / max_end / run_time again, after a child's run_time was changed
    void update_mobjects(double dt) override;
    void begin() override;
    void interpolate(double alpha) override;
    void finish() override;
    void setup_scene(Scene& s) override;
    void add_to_scene(Scene& s) override;
    void hide_at_construction() override { for (auto& a : anims) a->hide_at_construction(); }
    void clean_up_from_scene(Scene& s) override;
    // AnimationGroup.group: the mobjects of the children that are not introducers, each one once (a child group is nullptr here;
    // `children` has the animation of every entry)
    void group_of(std::vector<MobPtr>& mobjects, std::vector<Animation*>& children) const;
protected:
    // AnimationGroup.anims_begun / anims_finished / anim_group_time: which children the last interpolate() had running
    std::vector<char> begun, finished;
    double group_time = 0;
};

// TransformMatchingShapes / TransformMatchingTex: parts with the same shape (or the same TeX string) are transformed
// into each other, the rest fades out and in (or is transformed, with the mismatch options).
class TransformMatching : public AnimationGroup {
public:
    static std::shared_ptr<TransformMatching> make(MobPtr m, MobPtr target, bool by_tex, bool transform_mismatches = false,
                                                   bool fade_transform_mismatches = false, double path_arc = 0,
                                                   const std::vector<std::pair<std::string, std::string>>& key_map = {});
    TransformMatching(std::vector<AnimPtr> a, MobPtr m, MobPtr tgt, std::vector<MobPtr> groups)
        : AnimationGroup(std::move(a)), source(std::move(m)), target(std::move(tgt)), to_remove(std::move(groups)) {
        add_group = true;  // Scene.play adds the Group as one mobject: the copies align_data adds to its members are drawn
    }
    void clean_up_from_scene(Scene& s) override;
private:
    MobPtr source, target;
    std::vector<MobPtr> to_remove;
};

// prepare_animation() of the arguments of play() / AnimationGroup / Succession: every `m.animate...` is built only after all of
// them were written down, and takes m.target as it is then. Two for one mobject share the target of the last one.
void prepare_animations(const std::vector<AnimPtr>& anims);

// Keeps the offset of a mobject to another one that moves in the same play() call (that one's place is a frame old when it comes later).
class MaintainPositionRelativeTo : public Animation {
public:
    MobPtr tracked;
    Vec3 diff;
    MaintainPositionRelativeTo(MobPtr m, MobPtr tracked_mobject)
        : Animation(std::move(m)), tracked(std::move(tracked_mobject)) { diff = mobject->get_center() - tracked->get_center(); }
    void begin() override {}
    void interpolate(double) override { mobject->shift(tracked->get_center() + diff - mobject->get_center()); }
};

// PhaseFlow: every point follows the vector field `function`, one Euler step per frame like Manim (so the result
// depends on the frame rate, as it does there).
class PhaseFlow : public Animation {
public:
    std::function<Vec3(const Vec3&)> function;
    double virtual_time = 1, fps = 30;
    PhaseFlow(MobPtr m, std::function<Vec3(const Vec3&)> f) : Animation(std::move(m)), function(std::move(f)) { rate_func = linear; }
    void begin() override { last = 0; last_frame = 0; Animation::begin(); }
    void interpolate(double alpha) override;
private:
    double last = 0;      // last_alpha, when the live mobject is moved on from frame to frame (stepped)
    long last_frame = 0;
};

// ChangingDecimal / ChangeDecimalToValue: the number shown by a DecimalNumber follows f(alpha).
class ChangingDecimal : public Animation {
public:
    std::function<double(double)> number_update_func;
    ChangingDecimal(MobPtr decimal, std::function<double(double)> f) : Animation(std::move(decimal)), number_update_func(std::move(f)) {}
    void begin() override {}
    void interpolate(double alpha) override;
};

// Manim's Add: puts mobjects into the scene, in no time.
class AddMobjects : public AnimationGroup {
public:
    std::vector<MobPtr> mobs;
    explicit AddMobjects(std::vector<MobPtr> m) : AnimationGroup({}), mobs(std::move(m)) { run_time = 0; }
    // Add.__init__: one mobject, or Group(*mobjects), as an introducer (added when it is not in the scene yet)
    void setup_scene(Scene& s) override { if (mobs.size() != 1) s.add(VGroup(mobs)); else if (!s.in_family(mobs[0].get())) s.add(mobs[0]); }
    void add_to_scene(Scene&) override {}
};

// Scene.play, before anything begins: the targets of the .animate animations, as they are when the play is written.
void prepare_animate_targets(const std::vector<AnimPtr>& anims);

// Animations played one after the other. Only the active one has begun, exactly like Manim.
class Succession : public AnimationGroup {
public:
    explicit Succession(std::vector<AnimPtr> a, double lag_ratio = 1);
    void begin() override;
    void interpolate(double alpha) override;
    void finish() override;
    void setup_scene(Scene& s) override;
    void update_mobjects(double dt) override;
    // Set by the evaluation when it plays frame by frame: Animation.begin suspends the updating of the child's mobject when the
    // child begins, Animation.finish resumes it (and updates once) when the child ends, not when the Succession does
    std::function<void(const std::shared_ptr<Animation>&)> on_child_begin, on_child_finish;
private:
    Scene* scene = nullptr;
    size_t active = 0;
    void start_active();
    void next();
};

// ---- transform variants ----
// Transform of several mobjects at once: each one moves to the place of the next (Manim's CyclicReplace / Swap).
AnimPtr CyclicReplace(std::vector<MobPtr> mobjects, double path_arc = PI / 2);
// matrix: 3x3, row major. The target is the mobject with every point p replaced by M (p - about) + about.
AnimPtr ApplyMatrix(MobPtr m, const std::vector<double>& matrix, const Vec3& about_point = ORIGIN);

// Cross-fade: the mobject fades out while taking the target's place and size, the target fades in from the mobject's.
class FadeTransform : public Animation {
public:
    MobPtr source, target;
    bool stretch = true, pieces = false;  // pieces: FadeTransformPieces, submobject by submobject
    int dim_to_match = 1;
    double path_arc = 0;
    Vec3 path_arc_axis{0, 0, 1};
    bool has_path_func = false;  // Transform's path_func / path_arc_centers: FadeTransform passes its kwargs on to Transform
    std::function<Vec3(const Vec3&, const Vec3&, double)> path_func;
    bool has_arc_center = false;
    Vec3 path_arc_center;
    FadeTransform(MobPtr m, MobPtr target_mob);
    void begin() override;
    void clean_up_from_scene(Scene& s) override;
protected:
    MobPtr saved;
    std::function<Vec3(const Vec3&, const Vec3&, double)> path;
    void ghost_to(VMobject& src, const VMobject& dst) const;
    void interpolate_submobject(VMobject& sub, const VMobject& start, const std::vector<const VMobject*>& ex, double a) override;
};

// ---- movement / indication ----
// Every point p moves to function(p, t), t being the (rate adjusted) progress.
class Homotopy : public Animation {
public:
    std::function<Vec3(const Vec3&, double)> function;
    Homotopy(MobPtr m, std::function<Vec3(const Vec3&, double)> f);
protected:
    void interpolate_submobject(VMobject& sub, const VMobject& start, const std::vector<const VMobject*>&, double a) override;
};
AnimPtr ApplyWave(MobPtr m, const Vec3& direction = UP, double amplitude = 0.2, RateFunc wave_func = nullptr,
                  double time_width = 1, int ripples = 1);
std::shared_ptr<Rotate> Rotating(MobPtr m, double angle = TAU, const Vec3& axis = OUT);
std::shared_ptr<AnimationGroup> Flash(const Vec3& point, double line_length = 0.2, int num_lines = 12, double flash_radius = 0.1,
                                      double line_stroke_width = 3, const Color& color = Color::from_hex("#FFFF00"),
                                      double time_width = 1, double run_time = 1);
// focus: a Mobject as focus_point; the spotlight follows it (little_dot.add_updater(lambda d: d.move_to(self.focus_point)))
AnimPtr FocusOn(const Vec3& focus_point, double opacity = 0.2, const Color& color = Color::from_hex("#888888"), MobPtr focus = nullptr);
std::shared_ptr<AnimationGroup> Broadcast(MobPtr m, const Vec3& focal_point = ORIGIN, int n_mobs = 5,
                                          double initial_opacity = 1, double final_opacity = 0, double initial_width = 0,
                                          bool remover = true, double lag_ratio = 0.2);
std::shared_ptr<AnimationGroup> ShowPassingFlashWithThinningStrokeWidth(MobPtr m, int n_segments = 10, double time_width = 0.1);

class Blink : public Animation {
public:
    double time_on, time_off;
    int blinks;
    bool hide_at_end;
    Blink(MobPtr m, double time_on = 0.5, double time_off = 0.5, int blinks = 1, bool hide_at_end = false);
    void begin() override { over = false; Animation::begin(); }
    void add_to_scene(Scene& s) override { s.add(VGroup({mobject})); }  // a Succession: Scene.play adds its Group, which goes on top
    void interpolate(double alpha) override;
private:
    bool over = false;  // the last of its animations is finished: nothing more happens to the mobject (stepped)
};

// ---- creation ----
// Shows the first k submobjects, k growing with time. Like Manim it works with set_opacity(0 / 1), so every
// submobject ends up fully opaque, fill included.
class ShowIncreasingSubsets : public Animation {
public:
    enum class Int { Floor, Ceil, Round } int_func = Int::Floor;
    std::function<double(double)> int_lambda;  // int_func=lambda x: ... (wins over int_func)
    bool one_by_one = false;  // ShowSubmobjectsOneByOne: only the newest one is visible
    double fps = 30;          // the frames of the play: what ShowSubmobjectsOneByOne and the cursor leave behind depends on them
    explicit ShowIncreasingSubsets(MobPtr group);
    void interpolate(double alpha) override;
    size_t index_at(double alpha, size_t count) const;  // how many of `count` members are shown
    void hide_at_construction() override { for (auto& m : mobject->submobjects) m->set_opacity(0); }
};
// TypeWithCursor / UntypeWithCursor: letters appear one by one with a cursor mobject after the last one.
class TypeWithCursor : public ShowIncreasingSubsets {
public:
    MobPtr cursor;
    double buff = 0.1;
    bool keep_cursor_y = true, leave_cursor_on = true;
    TypeWithCursor(MobPtr text, MobPtr cursor_mob, double time_per_char = 0.1, double fps = 30, bool untype = false);
    void hide_at_construction() override { for (auto& m : all) m->set_opacity(0); }
    void begin() override;
    void interpolate(double alpha) override;
    void finish() override;
    void clean_up_from_scene(Scene& s) override;
private:
    std::vector<MobPtr> all;
    double y_cursor = 0, initial_y = 0;
    Vec3 cursor_home;  // where the cursor is when the animation begins
};
// fps: Manim never types faster than one letter per frame
AnimPtr AddTextLetterByLetter(MobPtr text, double time_per_char = 0.1, double fps = 30, bool remove = false);

// ManimBanner: Create(banner) is the logo spiralling in, banner.expand() slides the shapes aside and uncovers "anim".
AnimPtr BannerCreate(MobPtr banner, double run_time = 2);
AnimPtr BannerExpand(MobPtr banner, const std::string& direction = "center");

class SpiralIn : public Animation {
public:
    double scale_factor = 8, fade_in_fraction = 0.3;
    explicit SpiralIn(MobPtr shapes);
    void begin() override;
    void interpolate(double alpha) override;
private:
    MobPtr shapes;
    Vec3 center;
};

}  // namespace mc
