#pragma once
// A ManimCpp project: the objects of a scene and a timeline of steps
// (self.play / self.wait / self.add / self.remove / raw Python code).
#include <exception>
#include <functional>
#include <future>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "core/animation.h"
#include "core/renderer.h"
#include "registry.h"

namespace mc {

using json = nlohmann::json;

// A method called on an object right after it is built: `.to_corner(UL)`, `.arrange(DOWN)`...
struct MethodCall {
    std::string name;  // a Registry method
    json params = json::object();
};

struct ObjectEntry {
    std::string id, type;
    json params = json::object();
    bool add_at_start = false;  // self.add(obj) before the first step
    int start_order = 0;        // > 0: position among the start objects in the order of the self.add(...) calls (draw order)
    // Applied in order after the constructor and the placement fields (scale, rotation, position).
    std::vector<MethodCall> methods;
};

struct AnimEntry {
    std::string type;
    json params = json::object();
};

// While one lives on this thread, Project::from_python reports the furthest line of the script it has run so far, and
// the number of lines (the editor's import box shows how far it is). Called from the importing thread.
struct ImportProgress {
    explicit ImportProgress(std::function<void(int line, int lines)> f);
    ~ImportProgress();
    ImportProgress(const ImportProgress&) = delete;
    ImportProgress& operator=(const ImportProgress&) = delete;
    std::function<void(int, int)> prev;
};

// One animation written as Python ("Create(sq, run_time=2)", "sq.animate.shift(UP)") -> entry. Used for the
// animations inside AnimationGroup / LaggedStart / Succession.
bool animation_from_python(const std::string& expr, AnimEntry& out, std::string* why = nullptr);
// "scale(2).shift(UP)" (what follows `obj.` or `obj.animate.`) -> method calls.
// "Dot(point=UP).scale(2)" -> an object entry (its id is left empty).
bool object_from_python(const std::string& expr, ObjectEntry& out, std::string* why = nullptr);
// The same, with the constructors written inside it (VGroup(Circle(), Square().next_to(...))): those come first, under names the
// last entry refers to.
bool objects_from_python(const std::string& expr, std::vector<ObjectEntry>& out, std::string* why = nullptr);
std::string unroll_comprehensions(const std::string& text, const std::function<std::string(const std::string&)>& live);  // [f(x) for x in ...] written out
std::string pick_branches(const std::string& text);  // A() if 0.3 > 0.5 else B(): the one that counts
// A Python expression made of numbers, constants and vectors -> its value as JSON (a number, or [x, y, z] with `vector`).
bool python_value(const std::string& text, bool vector, json& out);
// A Python string expression whose values are all there: f"{3.0000001:.4f}", "a" + "b". False for anything else.
bool python_string(const std::string& text, std::string& out);
bool method_chain_from_python(const std::string& chain, std::vector<MethodCall>& out, std::string* why = nullptr);
// While it is there, an expression read on this thread knows the class of an object by its name: which parts there are depends on
// it (chart.bars[1], g.vertices[2], arrow.tip). evaluate() has one; the importer uses its own objects.
struct ObjectTypes {
    using Of = std::function<std::string(const std::string& id)>;
    explicit ObjectTypes(Of of);
    ~ObjectTypes();
    ObjectTypes(const ObjectTypes&) = delete;
    ObjectTypes& operator=(const ObjectTypes&) = delete;
    Of of;
private:
    const ObjectTypes* before_;
};

enum class StepKind { Play, Wait, Add, Remove, Code, Camera, Call };
const char* step_kind_name(StepKind k);

struct Step {
    StepKind kind = StepKind::Play;
    std::vector<AnimEntry> anims;   // Play
    double run_time = -1;           // Play: <= 0 means "use the animations' own run_time"
    double lag_ratio = 0;           // Play: > 0 wraps the animations in LaggedStart
    // Play: keywords of the LaggedStart / AnimationGroup itself (the group's own rate function; Manim's default for a group is linear).
    // `group` wraps the animations in an AnimationGroup even when lag_ratio is 0.
    bool group = false;
    std::string group_rate_func;
    std::string rate_func;          // Camera / move_camera: the rate_func keyword of the play it makes (smooth when empty)
    double duration = 1;            // Wait (and preview spacing for Code)
    int frozen_frame = -1;          // Wait: wait(frozen_frame=...) / pause(): 1 = the updaters do not run, 0 = they do, -1 = not given
    bool stop_condition = false;    // Wait: wait(stop_condition=...) / wait_until: the updaters run
    std::string condition;          // ... the condition as a Python expression ("" when it cannot be read: the wait lasts its full time) and
    double max_duration = -1;       // the longest it may take; `duration` is what resolve_stop_conditions() found
    bool skip = false;              // Play / Wait of a section with skip_animations=True: no frames, only what it leaves behind
    std::vector<std::string> objects;  // Add / Remove
    // Add / Remove: the Scene method when it is not plain add / remove: "bring_to_back", "bring_to_front", "add_foreground_mobject(s)",
    // "remove_foreground_mobject(s)", "replace" (objects: old, new), "clear" (no objects). `method` is also used by Play / Camera.
    std::string code;               // Code: Python lines inserted verbatim. Call: the method calls, "shift(UP).set_color(RED)"
                                    // (Call: objects[0] is the object they are called on; takes no time. Without an object `method` is
                                    // the scene's add_updater / remove_updater and `code` its function, "lambda dt: ...")
    std::string label;
    // Objects that are built just before this step and not at the start: what their arguments read from the scene
    // (dot.get_center(), ax.c2p(1, 2), another object's copy()) is the state the scene has here.
    std::vector<std::string> defines;
    // Camera (ThreeDScene): `method` is set_camera_orientation, move_camera (takes run_time, 1 s when not set),
    // begin_ / stop_ambient_camera_rotation, begin_ / stop_3dillusion_camera_rotation, or add_ / remove_fixed_in_frame_mobjects
    // and add_ / remove_fixed_orientation_mobjects (these use `objects`). `params`: phi, theta, gamma (radians), zoom,
    // focal_distance, frame_center [x, y, z], rate, about ("theta", "phi", "gamma"), origin_phi, origin_theta.
    std::string method;
    json params = json::object();
};
// The methods a Camera step can call.
const std::vector<std::string>& camera_methods();

struct Project {
    std::string scene_name = "GeneratedScene";
    bool near_clip = false;   // ManimCpp only (not in Manim): the 3D camera clips at a plane in front of it (Camera3D::near_clip)
    bool special_3d = false;  // class X(SpecialThreeDScene): exponential projection, get_axes / get_sphere / set_camera_to_default_position
    std::string scene_base;  // a scene class the engine does not run (VectorScene, LinearTransformationScene): written as the base class again
    std::string background = "#000000";
    // config.background_color, when the script sets it ("" = Manim's BLACK): the colour of a BackgroundRectangle without one.
    // `background` is the camera's (self.camera.background_color), which those rectangles do not follow.
    std::string config_background;
    double background_opacity = 1.0;  // config.background_opacity (config.transparent = True: 0)
    // config.frame_width / config.frame_height; 0 = not set (the editor's own rule: 8 high, as wide as the pixels say).
    // Set, the camera follows Manim: it is frame_width wide and frame_width / aspect high (frame_height is not read).
    double frame_width = 0, frame_height = 0;
    int pixel_width = 1920, pixel_height = 1080, fps = 30;
    bool three_d = false;  // class ...(ThreeDScene): the camera has an orientation, 3D mobjects are shaded and sorted by depth
    std::vector<ObjectEntry> objects;
    std::vector<Step> steps;
    std::map<std::string, std::string> aliases;  // names a script gave to a part (e = m.get_entries()); from_python only, not saved

    json to_json() const;
    static Project from_json(const json& j);
    bool save(const std::string& path, std::string* err = nullptr) const;
    bool load(const std::string& path, std::string* err = nullptr);

    ObjectEntry* object(const std::string& id);
    const ObjectEntry* object(const std::string& id) const;
    std::string unique_id(const std::string& type) const;
    bool zoomed() const;         // a ZoomedScene: there is a ZoomedCameraFrame / ZoomedDisplay object
    bool moving_camera() const;  // a MovingCameraScene: there is a CameraFrame object (self.camera.frame)
    void rename_object(const std::string& old_id, const std::string& new_id);
    void remove_object(const std::string& id);

    CameraConfig camera(int w = -1, int h = -1) const;
    std::string to_python() const;
    // Inverse of to_python(): rebuilds the objects and the timeline from Manim code. Lines the
    // editor has no equivalent for become "Code" steps (kept verbatim) and are listed in `notes`.
    // Returns false (and sets err) only when the text has no construct() method.
    // `issues` receives likely typos with their line ("line 7: Circle has no parameter 'raduis'.
    // Did you mean 'radius'?"); the import itself still succeeds.
    static bool from_python(const std::string& code, Project& out, std::vector<std::string>* notes = nullptr,
                            std::string* err = nullptr, std::vector<std::string>* issues = nullptr);
    // `scene`: the class to read when the file has several scenes (empty: the first one)
    bool load_python(const std::string& path, std::vector<std::string>* notes = nullptr, std::string* err = nullptr,
                     std::vector<std::string>* issues = nullptr, const std::string& scene = "");
};
// The scene classes of a script: every class that has a construct() of its own, in the order of the file.
std::vector<std::string> python_scenes(const std::string& code);
// The script with only that scene left to read: the construct() of every other class gets another name.
std::string select_python_scene(const std::string& code, const std::string& scene);

struct EvalInfo {
    std::vector<double> step_start, step_duration;
    std::vector<int> step_frames;  // how many frames Manim writes for each step (the time axis itself is continuous)
    double total = 0;
    int current_step = -1;
    double step_alpha = 0;
    std::vector<std::string> warnings;
    int python_only_objects = 0, python_only_animations = 0;
    std::map<std::string, MobPtr> objects;  // built objects, by id (state at time t)
    std::vector<std::string> visible;       // ids currently in the scene, in draw order
    // For the video export; complete only after an evaluation of the whole timeline (t = 1e18):
    std::vector<char> step_frozen;  // a wait of which every frame is the same picture
    std::vector<size_t> failed_conditions;  // resolve_stops: the waits whose stop_condition cannot be evaluated
    bool one_pass = false;          // each_picture gives exactly the pictures evaluate(p, time) gives, frame for frame
};

// The object or the part a name of the script stands for after evaluate(p, t, &info): m, m[0], entries_1[2] (a name in `aliases`).
MobPtr named_object(const Project& p, const EvalInfo& info, const std::string& ref);

// Not used any more: a TracedPath is an updater (TracedPath.update_path, registry.cpp), so its points come with the frames
// that are played. (Kept for the callers that still hand one over.)
struct TraceMemo {
    struct Sample { int got = -1; Vec3 point; std::exception_ptr error; };  // got: see trace_point in evaluate
    using Samples = std::vector<Sample>;                                    // one per TracedPath, in the order of the objects
    std::mutex mu;
    std::map<long long, std::shared_future<std::shared_ptr<const Samples>>> frames;
};

struct EvalOptions {
    bool show_all = false;  // editor view: every object visible from the start
    bool no_traces = false;  // not used any more (see TraceMemo)
    // Only the picture is wanted: the steps after t are left out (EvalInfo: no total, and only the steps up to t).
    bool only_picture = false;
    // Only the end counts, not the way there: a play / wait is stepped at its first and last frame alone (the importer asks
    // how many parts a group has). Not for updaters that add up dt.
    bool ends_only = false;
    std::shared_ptr<TraceMemo> traces;  // not used any more (see TraceMemo)
    // Called at every frame up to t (after the animations and the updaters of that frame) with the time and the built objects:
    // one evaluation gives a value over the whole timeline (the editor's tracker panel). The scene is then evaluated frame by
    // frame also when it has no updater. Throwing from it ends the evaluation (the exception leaves evaluate).
    std::function<void(double, const std::map<std::string, MobPtr>&)> each_frame;
    // The fast render: ONE evaluation (t = 1e18) hands out the picture of every video frame in order, instead of one
    // evaluation per frame. `picture` is a copy that is safe to draw on another thread while the evaluation goes on; `repeat`
    // is how many frames show it (a wait that writes frozen frames). Close to, but not always exactly, what evaluate(p, time)
    // gives: see docs/engine.md. Throwing from it ends the evaluation. `now` has `objects` (the LIVE objects by id, only to be
    // read during the call) and `visible` of that moment, nothing else.
    std::function<void(double time, Scene& picture, int repeat, const EvalInfo& now)> each_picture;
    bool resolve_stops = false;  // internal (resolve_stop_conditions): a wait with a condition is played until it holds
};

// wait(stop_condition=...): plays the timeline once and sets the `duration` of those waits to the frames it took until the condition
// held. Called when a script was imported and when the frame rate changes. `failed`: the steps whose condition cannot be evaluated.
void resolve_stop_conditions(Project& p, std::vector<size_t>* failed = nullptr);

// Rebuilds the scene and plays the timeline up to time t (seconds).
Scene evaluate(const Project& p, double t, EvalInfo* info = nullptr, const EvalOptions& opt = {});

// Compiles the formulas of a project that are not compiled yet, several at a time. Called when a project has been opened;
// without it evaluate compiles them one after the other as it meets them.
void prepare_formulas(const Project& p);

// Code completion for the Python window: what can be typed at `cursor` (a byte offset in `code`).
// `replace_from` receives the start of the word being typed; accepting an entry replaces
// code[replace_from, cursor) with its `insert` text. With `force` (Ctrl+Space) it also answers
// where nothing has been typed yet.
struct PyCompletion {
    std::string label;   // shown in the list
    std::string insert;  // text to insert, e.g. "Circle(" or "radius="
    std::string detail;  // right-hand column: kind, default value, object type...
};
std::vector<PyCompletion> python_completions(const std::string& code, size_t cursor, size_t* replace_from, bool force = false);

// Python source for one value of a parameter.
std::string py_value(const ParamDef& d, const json& v);
bool is_valid_identifier(const std::string& s);

}  // namespace mc
