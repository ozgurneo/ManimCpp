// ManimCpp graphical interface (Dear ImGui + GLFW + OpenGL).
#include "gui.h"

#include <GLFW/glfw3.h>
#include <imgui.h>
#include <imgui_internal.h>  // SetKeyOwner: lets the completion list take Esc from the text box
#include <imgui_impl_glfw.h>
#include <imgui_impl_opengl3.h>
#include <misc/cpp/imgui_stdlib.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <cfloat>
#include <climits>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <set>
#include <future>
#include <sstream>

#include "core/geometry.h"
#include "core/renderer.h"
#include "model/manim_api.h"
#include "model/project.h"
#include "model/registry.h"
#include "tasks.h"

#ifndef GL_BGRA
#define GL_BGRA 0x80E1
#endif
#ifndef GL_CLAMP_TO_EDGE
#define GL_CLAMP_TO_EDGE 0x812F
#endif

namespace fs = std::filesystem;

namespace mc {

// ======================================================================== state
enum class Sel { None, Object, Step, Anim, Scene };

// The playback cache ("Render" next to Play): the frames of the preview, rendered in the background and kept packed, so that
// playing only has to show them. One render = one PlayJob; a job whose project is out of date is told to stop and its
// threads are left to finish the frame they are at (their results are not stored: `gen` has moved on).
struct FrameBoxes;
struct PlayJob {
    std::shared_ptr<TraceMemo> traces = std::make_shared<TraceMemo>();  // Exact: the threads share the points of a TracedPath
    Project proj;
    int w = 0, h = 0, fps = 30, gen = 0, start = 0;
    double total = 0;
    std::atomic<bool> stop{false};
    std::atomic<int> active{0};
    // fast: one thread plays the timeline once (EvalOptions::each_picture) and queues a copy of the scene for the frames
    // [first, first + count); the other threads draw them
    bool fast = false;
    int frames = 0;
    struct Picture { Scene scene; std::shared_ptr<const FrameBoxes> boxes; int first = 0, count = 0; LayerPlan layers; };
    LayerStore layers;  // what stays the same from frame to frame is drawn once
    std::mutex qmu;
    std::condition_variable qcv;
    std::deque<Picture> queue;
    bool played = false;  // the timeline is through: nothing more is queued
    std::atomic<int> reached{0};  // fast: the frames before this one are behind the player (the percentage of this pass)
};
// Where the objects are in a rendered frame: the rectangle of each on the picture (0..1 across it) and what is in the scene.
// Kept with the frame (the scene was evaluated for it anyway), so that a click and the outline of the selection need no
// evaluation while rendered frames are shown.
struct ObjBox { std::string id; float x0, y0, x1, y1; };
struct FrameBoxes {
    std::vector<ObjBox> boxes;  // sorted by id
    std::vector<std::string> visible;
    const ObjBox* find(const std::string& id) const {
        auto it = std::lower_bound(boxes.begin(), boxes.end(), id, [](const ObjBox& b, const std::string& x) { return b.id < x; });
        return it != boxes.end() && it->id == id ? &*it : nullptr;
    }
};
struct PlayCache {
    std::mutex mu;
    std::vector<std::shared_ptr<const FrameBoxes>> boxes;                // per frame, set with it
    std::vector<std::shared_ptr<const std::vector<uint32_t>>> frames;  // run-length packed BGRA; null = not rendered
    std::vector<char> busy;                                              // a thread is rendering it
    std::atomic<size_t> bytes{0};     // written under `mu`; the interface reads these two without it
    int gen = 0;
    std::atomic<bool> full{false};  // the memory limit was reached
    std::shared_ptr<PlayJob> job;
    std::vector<std::pair<std::thread, std::shared_ptr<PlayJob>>> threads;
    // main thread only: what the frames were rendered from
    int w = 0, h = 0, fps = 0;
    json key_rest, key_steps;
    bool fast = false;      // "Fast" was clicked last, not "Render": renders that start by themselves are fast too
    bool keep = false;      // "Keep rendered": every edit (and an opened project) renders what is missing by itself
    bool used = false;      // Render was clicked in this session: the timeline shows the bar
    double restart_at = 0;  // an edit stopped a render: start again at this time
};

struct App {
    Project proj;
    std::string path;
    Settings settings;

    Sel sel = Sel::Scene;
    std::string sel_obj;
    int sel_step = -1, sel_anim = -1;

    double time = 0;
    bool center_line = false;  // "Keep centered" in the timeline: while playing, the red line stays in the middle
    bool playing = false, loop = false;
    bool editor_view = false;   // show every object from the start
    bool bar_three_rows = false;  // the controls under the preview need two rows and the time slider one more (found while drawing them)
    bool fullscreen = false;    // only the preview, on the whole monitor (the button next to Deselect, F11)
    // Mini player (F10, the button next to full screen): the window is only the picture and one line of controls, as small as
    // a video player and as wide as the scene is (16:9), on top of the other windows. The frames are rendered in the background
    // by themselves; playing waits for them. The file is followed (unless there are unsaved changes here).
    bool player = false, player_top = true, buffering = false;
    ImVec2 player_area{0, 0};   // the room the picture has (preview_panel): the window's height is fitted to it
    int player_fw = 0, player_fh = 0;
    int player_drag = 0;        // the mouse is down on the picture: 1 moves the window, 2 / 3 change its size
    bool player_moved = false, bar_shown = false;
    double player_cx = 0, player_cy = 0;  // where the mouse went down (on the screen) and the window as it was then
    int player_x = 0, player_y = 0, player_w = 0, player_h = 0;
    float player_min_w = 400;
    double player_size_at = 0;  // when the picture last changed its size: the frames are rendered at it once it stays
    bool resizing = false;      // the preview has a new size and still shows the picture of the old one (render_preview)
    int resize_w = 0, resize_h = 0;
    double resize_at = 0;
    double bar_until = 0;       // full screen: the bar is shown until then (playing paused by itself, see cache_waits)
    bool bar_held = false;     // full screen: a control of the transport bar is being dragged or typed in, the bar stays
    // Which object follows which: `links[a]` = the objects a reads (next_to(b), a lambda that mentions b, the group it is in).
    // Shown in the preview for the selected object: green = moves when this one moves, purple = what this one follows.
    bool show_links = false;  // off: only the selection's own outline, nothing else drawn over the scene
    // The position guide: the point or direction parameter under the mouse in the Inspector (or the one clicked last),
    // drawn into the preview with what it is measured from.
    bool show_guide = true;
    std::string guide_owner, guide_name, guide_ref, guide_subject, guide_pin;  // method / class, parameter, reference object, moved object
    json guide_value;
    int guide_frame = -10, guide_hover_frame = -10;
    std::string guide_test;  // (testing) "owner.parameter" shown without the mouse
    std::map<std::string, std::set<std::string>> links;
    double links_time = -1;
    bool auto_animate = true;   // new objects get a Create/Write step
    EvalInfo info;
    bool dirty_render = true;
    double last_rendered_time = -1;
    // the part of the scene the preview shows (a moving camera frame changes it): what the overlay and the mouse use
    Vec3 view_center{0, 0, 0};
    double view_w = 8.0 * 16 / 9, view_h = 8.0;
    Camera3D cam3;  // the 3D camera of the frame that is shown: the overlay projects through it

    PlayCache cache;
    // The frames for playing are rendered at the scene's resolution (the wheel next to Render sets it, as the Inspector does).
    // While a file is followed the scene cannot be edited: the height chosen on the wheel is then put over what the file
    // says, at every reload (0: none).
    int follow_height = 0;
    bool shown_cached = false;  // the preview shows a frame of the cache
    std::shared_ptr<const FrameBoxes> shown_boxes;  // ... and where the objects are in it
    bool info_stale = false;    // ... and `info` is not the scene of that frame (it was not evaluated): no outlines, see preview_scene
    int scrub_frame = -10;      // the frame of the interface in which a time control was last held (see scrubbing)

    std::unique_ptr<Frame> frame;
    std::unique_ptr<Frame> cache_frame;  // a frame of the playback cache, at the size it was rendered in
    GLuint tex = 0;
    int tex_w = 0, tex_h = 0;
    std::shared_ptr<const std::vector<uint32_t>> tex_packed;  // the cached frame that is in the texture; null: another picture

    std::vector<json> undo;
    int undo_pos = -1;
    bool edited = false;    // something changed this frame
    bool modified = false;  // unsaved changes

    std::string lib_filter;
    bool lib_python = true;  // also list Python-only classes

    bool show_python = false, show_sync = false, show_render = false, show_log = false, show_settings = false,
         show_about = false, show_open = false, show_save_as = false;
    std::string path_input;

    // Explorer: the folder that is open, its directories as they were read last, and what each file holds
    // a file of the Explorer: a script (py, with its scenes), a project, or any other file (other: data, images, videos)
    struct DirEntry { std::string name, path; bool dir = false, py = false, other = false; uintmax_t size = 0; std::vector<std::string> scenes; };
    struct DirList { std::vector<DirEntry> items; double read_at = -1; };
    struct FileInfo { fs::file_time_type mtime; std::vector<std::string> scenes; bool project = false; };
    bool show_explorer = false, persist = true, show_open_folder = false, ask_switch = false;
    std::string folder, folder_input;
    std::map<std::string, DirList> dirs;
    std::map<std::string, FileInfo> files;
    std::string source_path, source_scene;    // the file (and the scene class of a script) the project was opened from
    std::string pending_path, pending_scene;  // what to open once the unsaved changes are dealt with
    // The file the project was opened from is watched (watch_tick). "Follow file" on: it is read again whenever it is saved
    // outside (in VS Code), and the editor is locked meanwhile: the file is where the scene is edited. Off: the menu bar
    // says that the file changed, Ctrl+R reads it.
    bool follow = false, watch_changed = false, clamp_time = false;
    bool watch_fast = false;  // the main loop has to come by often: the file is looked at by the clock, or is about to be read
    fs::file_time_type watch_loaded{}, watch_seen{};  // the file's time when it was read / when it was looked at last
    double watch_at = 0, watch_next = 0;              // when that time changed, when to look again
    double watch_flash = -10;                         // when a change of the file was noticed: "Following ..." is red for a second
    std::string watch_error;                          // the last reload failed: the project is still the one read before
    int reloads = 0;

    // Python code window: the text follows the project until the user edits it; "Apply" then
    // rebuilds the project from the text.
    std::string py_text;
    bool py_dirty = false;
    bool py_fresh = false;     // the project was just replaced by the code: the window's text is written again at once
    double py_check_at = -1;   // when the typo check of the edited text runs (-1: nothing to check)
    std::vector<std::string> py_notes;
    bool py_notes_open = false;      // the whole list of notes is shown (it can be thousands of lines: closed until asked for)
    std::string py_problem_shown;    // the "Python could not run this script" note the window was last opened for
    std::vector<std::string> py_issues;  // typo check of the edited text ("did you mean ...")
    std::string py_error;
    // completion popup of the code window
    std::vector<PyCompletion> py_comp;
    int py_comp_sel = 0;
    size_t py_comp_from = 0;       // start of the word being completed
    int py_cursor = -1;            // cursor position after the last frame
    ImVec2 py_caret;               // screen position of the cursor
    int py_accept = -1;            // entry clicked with the mouse, inserted on the next frame
    bool py_refocus = false;
    bool py_popup_hovered = false; // keeps the list alive while it is being clicked
    std::string video_path = "media/manimcpp_output.mp4";
    std::string status;
    double status_time = 0;

    BackgroundJob job;
    enum class After { None, ReloadApi } after = After::None;

    // preview drag
    bool dragging = false;
    Vec3 drag_start_pos;
    // what a drag changes: 0 the `position` parameter, 1 the point of the last move_to(...), 2 a shift(...) at the end of the
    // method calls (an object placed by next_to / to_edge / move_to(other) keeps that and is moved from there)
    // 3: a Call step `shift(...)` after the last call the script makes on the object before anything plays (a group that is
    // filled with group.add(...) is still empty when it is constructed, so nothing done at construction would move it)
    // 4: the end of a motion (see motion_*): the parameters of the animation that moves the object
    int drag_mode = 0;
    int drag_step = -1;
    int drag_anim = -1, drag_sub = 0;
    std::string drag_text;
    // Right click on an object: where it is before and after the step that moves it (the step at the current time, or the
    // next one that moves it, or else the last one before). Both outlines can be dragged.
    std::string motion_obj, motion_note;
    // A click on something that is in a group selects the group. A double click opens the group: its members are then selected
    // and dragged one by one, until Enter / Escape (or a click outside) closes it again.
    std::string group_edit, menu_obj;
    // "Edit function" (right click): the lambda of an always_redraw object or of an updater, in a window of its own
    bool fn_open = false;
    std::string fn_obj, fn_text, fn_title;
    int fn_where = 0, fn_index = 0;  // 0: the `func` parameter, 1: add_updater method call number fn_index, 2: Call step fn_index
    // "Value trackers" window: every ValueTracker with its value over the timeline, what changes it and what reads it.
    // The uses are read from the project, the curves come from one frame-by-frame evaluation on a background thread;
    // both are worked out again (0.4 s after the last change) when the preview was evaluated for an edit (`revision`).
    struct TrackerUse {
        std::string who, where, text;  // the object (or the target of the animation), "always_redraw · func", the expression
        int step = -1, anim = -1;      // the step (and the animation in it) it is in, or -1: in an object
        int fn_where = -1, fn_index = 0;  // >= 0: a function "Edit function" can open (see fn_where)
    };
    struct TrackerInfo { std::string id, type; std::vector<TrackerUse> writes, reads; std::set<std::string> indirect; };
    struct TrackerCurve { std::vector<double> t; std::vector<float> re, im; };  // per frame: time, value (im: ComplexValueTracker)
    struct TrackerJob {
        std::atomic<bool> cancel{false}, done{false};
        std::mutex mu;
        std::map<std::string, TrackerCurve> curves;
        std::string error;
    };
    bool show_trackers = false;
    int revision = 0, tr_revision = -1, tr_seen = -1;
    double tr_due = 0;
    bool tr_partial = false;  // tr_curves is being filled by the job that runs
    std::string tr_error;
    std::vector<TrackerInfo> trackers;
    std::map<std::string, TrackerCurve> tr_curves;
    std::shared_ptr<TrackerJob> tr_job;
    std::vector<std::pair<std::thread, std::shared_ptr<TrackerJob>>> tr_threads;
    bool motion_valid = false, motion_stale = false;  // stale: the project was edited, the outlines are worked out again
    int motion_step = -1, motion_seen_step = -2;
    Vec3 motion_lo0, motion_hi0, motion_lo1, motion_hi1;
    double motion_cost = 0;
    bool drag_shift_made = false, drag_blocked = false;
    ImVec2 drag_start_mouse;
};

static App* g = nullptr;
bool watch_folder(const std::string& dir);  // dialogs.cpp: the system tells when the source file's folder was written to
bool watch_poke();

static void set_status(const std::string& s) { g->status = s; g->status_time = ImGui::GetTime(); }
// "Follow file" is on and there is a file: nothing is edited here (the main loop takes back what a panel changed anyway)
static bool locked() { return g->follow && !g->source_path.empty(); }
// The source file as it is now is the one the project holds.
static void watch_mark() {
    std::error_code ec;
    g->watch_loaded = g->watch_seen = g->source_path.empty() ? fs::file_time_type{} : fs::last_write_time(fs::path(g->source_path), ec);
    g->watch_changed = false;
}

static void push_undo() {
    json j = g->proj.to_json();
    if (g->undo_pos >= 0 && g->undo[g->undo_pos] == j) return;
    g->undo.resize(g->undo_pos + 1);
    g->undo.push_back(j);
    if (g->undo.size() > 200) g->undo.erase(g->undo.begin());
    g->undo_pos = (int)g->undo.size() - 1;
}
static std::vector<std::string> group_members(const std::string& id);
// Works out App::links (at most twice a second: it reads every parameter of every object).
static void update_links() {
    if (g->links_time >= 0 && ImGui::GetTime() - g->links_time < 0.5) return;
    g->links_time = ImGui::GetTime();
    g->links.clear();
    std::set<std::string> ids;
    for (auto& o : g->proj.objects) ids.insert(o.id);
    auto read = [&](const std::string& owner, const std::string& text, const std::set<std::string>& skip) {
        for (size_t i = 0; i < text.size();) {
            char c = text[i];
            if (!(std::isalpha((unsigned char)c) || c == '_')) { ++i; continue; }
            size_t e = i;
            while (e < text.size() && (std::isalnum((unsigned char)text[e]) || text[e] == '_')) ++e;
            std::string word = text.substr(i, e - i);
            bool start = i == 0 || !(std::isalnum((unsigned char)text[i - 1]) || text[i - 1] == '_');
            if (start && word != owner && ids.count(word) && !skip.count(word)) g->links[owner].insert(word);
            i = e;
        }
    };
    static const std::set<std::string> prose = {"text", "tex_strings", "code", "font", "language", "extra_kwargs"};
    for (auto& o : g->proj.objects) {
        std::set<std::string> members;
        for (auto& m : group_members(o.id)) { members.insert(m); if (m != o.id) g->links[m].insert(o.id); }  // a member moves with its group
        if (o.params.is_object())
            for (auto& [k, v] : o.params.items()) if (!prose.count(k)) read(o.id, v.dump(), members);
        for (auto& c : o.methods) read(o.id, c.params.dump(), members);
    }
    for (auto& st : g->proj.steps)
        if (st.kind == StepKind::Call && !st.objects.empty() && st.code.rfind("add(", 0) != 0) read(st.objects[0], st.code, {});
}
// Everything that moves when `id` moves, directly or through others.
static std::set<std::string> followers_of(const std::string& id, std::set<std::string>* direct = nullptr) {
    std::set<std::string> out;
    std::vector<std::string> todo = {id};
    while (!todo.empty()) {
        std::string at = todo.back();
        todo.pop_back();
        for (auto& [who, reads] : g->links)
            if (reads.count(at) && who != id && out.insert(who).second) {
                if (direct && at == id) direct->insert(who);
                todo.push_back(who);
            }
    }
    return out;
}

static void deselect() {
    g->sel = Sel::Scene;
    g->sel_obj.clear();
    g->sel_step = g->sel_anim = -1;
    g->group_edit.clear();
    g->motion_obj.clear();
    g->guide_pin.clear();
}
static void mark_edited() { g->edited = true; g->modified = true; g->dirty_render = true; g->motion_stale = true; }
static void apply_snapshot(int pos) {
    g->undo_pos = pos;
    g->proj = Project::from_json(g->undo[pos]);
    g->dirty_render = true;
    g->modified = true;
    if (g->sel == Sel::Object && !g->proj.object(g->sel_obj)) g->sel = Sel::Scene;
    if ((g->sel == Sel::Step || g->sel == Sel::Anim) && g->sel_step >= (int)g->proj.steps.size()) g->sel = Sel::Scene;
}
static void do_undo() { if (g->undo_pos > 0 && !locked()) apply_snapshot(g->undo_pos - 1); }
static void do_redo() { if (g->undo_pos + 1 < (int)g->undo.size() && !locked()) apply_snapshot(g->undo_pos + 1); }

static void new_project() {
    g->proj = Project();
    g->path.clear();
    g->source_path.clear();  // no file to follow
    g->source_scene.clear();
    g->watch_error.clear();
    watch_mark();
    g->sel = Sel::Scene;
    g->time = 0;
    g->undo.clear();
    g->undo_pos = -1;
    push_undo();
    g->modified = false;
    g->dirty_render = true;
}

static std::string norm_path(const std::string& p) {
    std::error_code ec;
    fs::path a = fs::absolute(fs::path(p), ec);
    std::string s = (ec ? fs::path(p) : a).lexically_normal().string();
    while (s.size() > 3 && (s.back() == '/' || s.back() == '\\')) s.pop_back();
    return s;
}

// ---- reading a script, off the window's thread
// A script that computes its objects is run (import_script), by ManimCpp or once with Python, which takes seconds: the window
// goes on drawing and says that it is importing. One at a time; what is asked for meanwhile is read next (the last request wins).
struct ImportJob {
    std::thread th;
    std::atomic<bool> done{false};
    std::mutex mu;
    std::string stage;  // what it is doing now (mu)
    double progress = -1;  // how far, 0 to 1 (mu; -1: not known yet)
    std::string path, scene, err;
    std::string module_dir;  // apply: where the script the text came from lies
    bool reload = false, ok = false;
    bool apply = false;  // the text of the code window (a copy of it in a file of its own, deleted afterwards): "Apply to timeline"
    Project pr;
    std::vector<std::string> notes, issues;
    double started = 0;
};
static std::unique_ptr<ImportJob> import_job;
static struct { bool set = false, reload = false; std::string path, scene; } import_next;
static bool import_sync = false;  // (screenshots) a script is read at once
static bool import_running() { return import_job != nullptr; }
static void import_start(const std::string& path, const std::string& scene, bool reload, bool apply = false, const std::string& module_dir = "") {
    if (import_job) { import_next.set = true; import_next.reload = reload; import_next.path = path; import_next.scene = scene; return; }
    import_job = std::make_unique<ImportJob>();
    ImportJob* j = import_job.get();
    j->path = path; j->scene = scene; j->reload = reload; j->apply = apply; j->module_dir = module_dir;
    j->started = ImGui::GetTime();
    j->th = std::thread([j, settings = g->settings] {
        try {
            j->ok = import_script(j->path, j->pr, &j->notes, &j->err, &j->issues, j->scene, settings, [j](const std::string& what) {
                { std::lock_guard<std::mutex> l(j->mu); j->stage = what; }
                glfwPostEmptyEvent();
            }, j->module_dir, [j](double f) {
                { std::lock_guard<std::mutex> l(j->mu); j->progress = f; }
                glfwPostEmptyEvent();
            });
            if (j->ok) prepare_formulas(j->pr);
        } catch (std::exception& e) { j->ok = false; j->err = e.what(); }
        j->done = true;
        glfwPostEmptyEvent();  // the window may be waiting for an event
    });
}

static void opened(const std::string& p, const Project& pr, bool is_python);
// `scene`: the class to open when a script has several scenes (empty: the first one)
static bool open_project(const std::string& p, const std::string& scene = "") {
    Project pr;
    std::string err;
    bool is_python = fs::path(p).extension() == ".py";
    if (is_python && !import_sync) { import_start(p, scene, false); return true; }
    g->py_notes.clear();
    g->py_error.clear();
    g->py_issues.clear();
    if (is_python ? !import_script(p, pr, &g->py_notes, &err, &g->py_issues, scene, g->settings) : !pr.load(p, &err)) { set_status("Open failed: " + err); return false; }
    prepare_formulas(pr);
    opened(p, pr, is_python);
    return true;
}
static void opened(const std::string& p, const Project& pr, bool is_python) {
    size_t scenes = 0;
    if (is_python) {
        std::ifstream f(fs::path(p), std::ios::binary);
        std::stringstream ss;
        ss << f.rdbuf();
        scenes = python_scenes(ss.str()).size();
    }
    g->proj = pr;
    g->py_dirty = false;
    // Save writes a project file: in the script's own import folder (manimcpp_import/<script name>, next to it), one per
    // scene when the script has several
    g->path = !is_python ? p
                         : (fs::path(import_folder(p)) / fs::path(p).filename().replace_extension(scenes > 1 ? "." + pr.scene_name + ".json" : ".json"))
                               .string();
    g->source_path = norm_path(p);
    g->source_scene = is_python ? pr.scene_name : "";
    g->watch_error.clear();
    watch_mark();
    g->group_edit.clear();
    g->motion_obj.clear();
    g->sel = Sel::Scene;
    g->time = 0;
    g->undo.clear();
    g->undo_pos = -1;
    push_undo();
    g->modified = false;
    g->dirty_render = true;
    set_status("Opened " + p);
}

static void save_project(const std::string& p) {
    std::string err;
    if (g->proj.save(p, &err)) {
        g->path = p; g->modified = false; set_status("Saved " + p);
        // following a script: its project file is saved next to it, the script stays the file that is followed
        if (!locked() || norm_path(p) == g->source_path) { g->source_path = norm_path(p); g->source_scene.clear(); }
        watch_mark();  // written here, not outside
        g->dirs.clear();  // the Explorer shows the new file
    }
    else set_status("Save failed: " + err);
}

// Reads the file the project came from again (it was saved outside, or Ctrl+R). The time, the selection and the undo history
// stay, so what was changed here since is one Ctrl+Z away. A file that cannot be read leaves the project as it is.
// The scene at another height ("720p"): the usual 16:9 width, or the width that keeps the scene's own shape.
static void set_scene_height(Project& p, int h) {
    double aspect = p.pixel_width / (double)std::max(1, p.pixel_height);
    p.pixel_width = std::abs(aspect - 16.0 / 9) < 0.01 ? (h == 480 ? 854 : (int)std::lround(h * 16.0 / 9)) : std::max(16, (int)std::lround(h * aspect / 2) * 2);
    p.pixel_height = h;
}
static bool reloaded(const std::string& p, const Project& pr, bool ok, const std::string& err, const std::vector<std::string>& notes,
                     const std::vector<std::string>& issues);
// "Fresh start": the caches of importing are cleared (the last Python run, the engine's answers, the computed pictures)
// and the file is read again from the beginning
static bool reload_source();
static void fresh_start() {
    if (g->source_path.empty()) return;
    if (import_running()) { set_status("Still importing: try Fresh start again in a moment"); return; }
    size_t gone = clear_import_caches(g->source_path);
    reload_source();
    set_status("Fresh start: " + std::to_string(gone) + " cached files deleted, reading " + fs::path(g->source_path).filename().string() +
               " again from the beginning");
}
static bool reload_source() {
    if (g->source_path.empty()) return false;
    const std::string p = g->source_path;
    bool is_python = fs::path(p).extension() == ".py";
    watch_mark();  // also when it fails: not tried again until the file is saved again
    Project pr;
    std::string err, scene = g->source_scene;
    std::vector<std::string> notes, issues;
    if (is_python) {
        std::ifstream f(fs::path(p), std::ios::binary);
        std::stringstream ss;
        ss << f.rdbuf();
        auto scenes = python_scenes(ss.str());
        if (std::find(scenes.begin(), scenes.end(), scene) == scenes.end()) scene.clear();  // renamed or gone: the first one
    }
    if (is_python && !import_sync) { import_start(p, scene, true); return true; }
    bool ok = is_python ? import_script(p, pr, &notes, &err, &issues, scene, g->settings) : pr.load(p, &err);
    if (ok) prepare_formulas(pr);
    return reloaded(p, pr, ok, err, notes, issues);
}
static bool reloaded(const std::string& p, const Project& pr, bool ok, const std::string& err, const std::vector<std::string>& notes,
                     const std::vector<std::string>& issues) {
    bool is_python = fs::path(p).extension() == ".py";
    if (!ok) {
        g->watch_error = err.empty() ? "cannot read the file" : err;
        set_status("Reload failed: " + g->watch_error);
        return false;
    }
    bool had_edits = g->modified;
    g->proj = pr;
    if (g->follow && g->follow_height > 0) set_scene_height(g->proj, g->follow_height);  // the wheel next to Render
    g->py_notes = notes;
    g->py_issues = issues;
    g->py_error.clear();
    g->py_dirty = false;
    g->watch_error.clear();
    if (is_python) g->source_scene = pr.scene_name;
    if (g->sel == Sel::Object && !g->proj.object(g->sel_obj)) g->sel = Sel::Scene;
    if ((g->sel == Sel::Step || g->sel == Sel::Anim) && (g->sel_step < 0 || g->sel_step >= (int)g->proj.steps.size())) g->sel = Sel::Scene;
    if (g->sel == Sel::Anim && (g->sel_anim < 0 || g->sel_anim >= (int)g->proj.steps[(size_t)g->sel_step].anims.size())) g->sel = Sel::Step;
    if (!g->group_edit.empty() && !g->proj.object(g->group_edit)) g->group_edit.clear();
    if (!g->motion_obj.empty() && !g->proj.object(g->motion_obj)) g->motion_obj.clear();
    g->fn_open = false;
    g->dragging = false;
    push_undo();
    g->edited = false;
    g->modified = false;
    g->dirty_render = true;
    g->motion_stale = true;
    g->clamp_time = true;  // the timeline may be shorter now
    ++g->reloads;
    std::string msg = "Reloaded " + fs::path(p).filename().string();
    if (!issues.empty()) msg += " - " + issues[0] + (issues.size() > 1 ? " (+" + std::to_string(issues.size() - 1) + " more, see the Python window)" : "");
    else if (had_edits) msg += " (the changes made here: Ctrl+Z)";
    set_status(msg);
    return true;
}

static void set_follow(bool on) {
    g->follow = on;
    ImGui::MarkIniSettingsDirty();
    if (!on) { set_status("Follow file off: the editor is unlocked"); return; }
    if (g->source_path.empty()) { set_status("Follow file: open a script or a project first"); return; }
    if (g->modified || g->watch_changed || !g->watch_error.empty()) reload_source();  // from now on the project is what the file says
    else set_status("Following " + fs::path(g->source_path).filename().string() + ": the editor is locked, save the file to refresh");
}

// Looks at the source file when the system says that something in its folder was written (watch_folder, dialogs.cpp; once a
// second besides, in case that is missed), or ten times a second where there is no such call. A change is taken once the
// file's time has stayed the same for a moment: an editor may write a file in two steps.
static void watch_tick() {
    if (g->source_path.empty()) { watch_folder(""); g->watch_fast = false; return; }
    bool told = watch_folder(fs::absolute(fs::path(g->source_path)).parent_path().string());
    double now = ImGui::GetTime();
    if (!watch_poke() && now < g->watch_next) return;
    g->watch_next = now + (told ? 1.0 : 0.1);
    g->watch_fast = !told;
    struct Soon { ~Soon() { if (g->watch_changed && (g->follow || g->player)) { g->watch_next = ImGui::GetTime() + 0.05; g->watch_fast = true; } } } soon;  // about to be read
    std::error_code ec;
    auto m = fs::last_write_time(fs::path(g->source_path), ec);
    if (ec) return;  // being replaced just now (or deleted): the project stays
    if (m != g->watch_seen) {
        g->watch_seen = m;
        g->watch_at = now;
        if (m != g->watch_loaded) g->watch_flash = now;  // seen at this moment (the reload comes 0.15 s later)
    }
    g->watch_changed = m != g->watch_loaded;
    bool follow = g->follow || (g->player && !g->modified);  // the mini player shows the file as it is
    if (g->watch_changed && follow && now - g->watch_at >= 0.15) reload_source();
}

static void applied_python(const Project& pr, const std::vector<std::string>& notes, const std::vector<std::string>& issues);
// Every frame: takes what the import thread has read, and says so while it is reading.
static void import_tick() {
    if (!import_job) return;
    ImportJob& j = *import_job;
    const std::string name = j.apply ? "the code" : fs::path(j.path).filename().string();
    if (!j.done) {
        std::string stage;
        double progress;
        { std::lock_guard<std::mutex> l(j.mu); stage = j.stage; progress = j.progress; }
        char pct[16] = "";
        if (progress >= 0) snprintf(pct, sizeof pct, "%d %%", (int)(std::clamp(progress, 0.0, 1.0) * 100));
        const std::string title = "Importing " + name;
        set_status(title + (stage.empty() ? "" : " (" + stage + ")") + (*pct ? std::string(" ") + pct : std::string()) + " ...");
        if (j.reload && ImGui::GetTime() - j.started > 0.25) {
            // the file that is shown is read again: a line in the corner, the scene stays in sight
            const ImGuiViewport* vp = ImGui::GetMainViewport();
            const std::string text = "Updating" + (*pct ? " " + std::string(pct) : std::string()) + (stage.find("with Python") != std::string::npos ? "  (with Python)" : "");
            const ImVec2 ts = ImGui::CalcTextSize(text.c_str());
            const float top = g->player || g->fullscreen ? 8 : ImGui::GetFrameHeight() + 8;
            const ImVec2 b(vp->Pos.x + vp->Size.x - 8, vp->Pos.y + top + ts.y + 8), a(b.x - ts.x - 16, vp->Pos.y + top);
            ImDrawList* dl = ImGui::GetForegroundDrawList();
            dl->AddRectFilled(a, b, IM_COL32(24, 26, 30, 215), 5);
            dl->AddText(ImVec2(a.x + 8, a.y + 4), IM_COL32(210, 215, 225, 255), text.c_str());
        } else if (ImGui::GetTime() - j.started > 0.25) {  // (an ordinary script is read sooner than this)
            // the name, what it is doing (which line of the script it has reached), and a bar with the percentage
            const ImGuiViewport* vp = ImGui::GetMainViewport();
            ImDrawList* dl = ImGui::GetForegroundDrawList();
            const float fs = ImGui::GetFontSize(), line = ImGui::GetTextLineHeightWithSpacing();
            const std::string detail = stage.empty() ? "starting" : stage;
            float w = std::max({ImGui::CalcTextSize(title.c_str()).x, ImGui::CalcTextSize(detail.c_str()).x, fs * 26});
            float h = line * 2 + fs * 1.4f;
            ImVec2 pad(18, 12);
            ImVec2 a(vp->Pos.x + (vp->Size.x - w) / 2 - pad.x, vp->Pos.y + (vp->Size.y - h) / 2 - pad.y);
            ImVec2 b(a.x + w + pad.x * 2, a.y + h + pad.y * 2);
            dl->AddRectFilled(a, b, IM_COL32(24, 26, 30, 235), 6);
            dl->AddRect(a, b, IM_COL32(110, 150, 220, 255), 6);
            float x = a.x + pad.x, y = a.y + pad.y;
            dl->AddText(ImVec2(x, y), IM_COL32(235, 235, 235, 255), title.c_str());
            dl->AddText(ImVec2(x, y + line), IM_COL32(170, 175, 185, 255), detail.c_str());
            ImVec2 r0(x, y + line * 2 + fs * 0.2f), r1(x + w, y + line * 2 + fs * 1.3f);
            dl->AddRectFilled(r0, r1, IM_COL32(45, 48, 56, 255), 3);
            if (progress >= 0) {
                dl->AddRectFilled(r0, ImVec2(r0.x + (r1.x - r0.x) * (float)std::clamp(progress, 0.0, 1.0), r1.y), IM_COL32(90, 140, 220, 255), 3);
                ImVec2 ts = ImGui::CalcTextSize(pct);
                dl->AddText(ImVec2((r0.x + r1.x - ts.x) / 2, (r0.y + r1.y - ts.y) / 2), IM_COL32(245, 245, 245, 255), pct);
            }
        }
        return;
    }
    j.th.join();
    std::unique_ptr<ImportJob> job = std::move(import_job);
    if (job->apply) {
        std::error_code ec;
        fs::remove_all(fs::path(job->path).parent_path(), ec);
        if (!job->ok) { g->py_error = job->err; set_status("Python not applied: " + job->err); }
        else applied_python(job->pr, job->notes, job->issues);
    } else if (!job->reload) {
        if (!job->ok) set_status("Open failed: " + job->err);
        else {
            g->py_notes = job->notes;
            g->py_error.clear();
            g->py_issues = job->issues;
            opened(job->path, job->pr, true);
        }
    } else if (job->path == g->source_path) {  // (another file was opened meanwhile: not that one's business any more)
        reloaded(job->path, job->pr, job->ok, job->err, job->notes, job->issues);
    }
    if (import_next.set) {
        import_next.set = false;
        if (!import_next.reload) import_start(import_next.path, import_next.scene, false);
        else if (import_next.path == g->source_path) reload_source();
    }
}

bool open_with_system(const std::string& path);  // dialogs.cpp: with the program the system opens it with
bool show_in_folder(const std::string& path);    // dialogs.cpp: in Explorer / the Finder

// `code --goto file`: the file in the VS Code window that is open (or a new one). On a thread: the launcher takes a moment.
static std::atomic<int> vscode_failed{0};
static void open_in_vscode(const std::string& path) {
    if (path.empty()) return;
    std::string cmd = "code --goto " + shell_quote(path);
    std::thread([cmd] { if (run_quiet(cmd) != 0) vscode_failed = 1; }).detach();
    set_status("Opening " + fs::path(path).filename().string() + " in VS Code");
}

static void reload_api() {
    auto f = find_data_file("manim_api.json");
    if (manim_api().load(f)) set_status("Loaded Manim " + manim_api().manim_version + " API");
    else set_status("Could not load Manim API: " + manim_api().error);
    Registry::get().rebuild();
    g->dirty_render = true;
}

// ======================================================================== helpers
static ImU32 col(int r, int gg, int b, int a = 255) { return IM_COL32(r, gg, b, a); }
static const ImVec4 kNativeColor{0.45f, 0.85f, 0.55f, 1}, kPythonColor{0.95f, 0.75f, 0.35f, 1};

// ---------------------------------------------------------------- the Python finder
// Which Pythons and environments this computer has, and whether one of them can run the open script. Looked up on a
// thread (every Python is started once), again whenever the script, the chosen Python or the folders to search change.
// Shown in View > Python finder, in the "This script needs Python" window, and as one word in the menu bar: red when
// there is no Python that can be used.
std::string pick_folder(const std::string& start);  // dialogs.cpp
static bool reload_source();
struct PythonFinder {
    std::future<std::vector<PythonChoice>> looking;
    std::vector<PythonChoice> list;
    std::string key, list_key;
    bool looked = false;
};
static PythonFinder finder;

static std::string finder_script() { return fs::path(g->source_path).extension() == ".py" ? g->source_path : std::string(); }

// Every frame: takes a finished search, starts one when what it depends on changed.
static void python_finder_tick(bool wait = false) {
    // (not the choice itself: it changes which line is used, not what the lines are; a typed Python is one more line)
    std::string key = (g->settings.python_auto ? Settings().python : g->settings.python) + "\n" + finder_script();
    for (auto& f : g->settings.python_folders) key += "\n" + f;
    auto ready = [&] { return finder.looking.valid() && (wait || finder.looking.wait_for(std::chrono::seconds(0)) == std::future_status::ready); };
    if (ready()) { finder.list = finder.looking.get(); finder.list_key = finder.key; finder.looked = true; }
    if (key != finder.key && !finder.looking.valid()) {
        finder.key = key;
        finder.looked = false;
        finder.looking = std::async(std::launch::async, [settings = g->settings, script = finder_script()] {
            std::vector<PythonChoice> list;
            // (an exception here would come out of get() in the main loop and end the program: the list stays empty)
            try { list = list_pythons(settings, script); } catch (const std::exception& e) { std::fprintf(stderr, "Python finder: %s\n", e.what()); }
            glfwPostEmptyEvent();
            return list;
        });
        if (wait && ready()) { finder.list = finder.looking.get(); finder.list_key = finder.key; finder.looked = true; }
    }
}

// The line is this Python: chosen by its file, or by one of the commands that start it (`python`, `py`).
static bool python_finder_is(const PythonChoice& c, const std::string& chosen) {
    if (c.path == chosen || c.exe == chosen) return true;
    std::istringstream also(c.also);
    for (std::string a; std::getline(also, a, ',');) {
        while (!a.empty() && a.front() == ' ') a.erase(a.begin());
        if (a == chosen) return true;
    }
    return false;
}

// 0: still looking, 1: a Python that can run the open script (or any Python, with no script open), 2: Pythons, but
// none has what the script imports, 3: no Python at all.
// The line of the list that runs the script: the chosen Python, or with "Choose automatically" the first that can.
static const PythonChoice* python_finder_used() {
    if (!finder.looked) return nullptr;
    for (auto& c : finder.list) {
        if (g->settings.python_auto ? c.starts && c.missing.empty() : python_finder_is(c, g->settings.python)) return &c;
    }
    return nullptr;
}

// The file of a Python, for the user and for pip: the program it turned out to be, else what it was started as.
static std::string python_file(const PythonChoice& c) { return c.exe.empty() ? c.path : c.exe; }

static int python_finder_state() {
    if (!finder.looked) return 0;
    if (const PythonChoice* used = python_finder_used()) return !used->starts ? 3 : used->missing.empty() ? 1 : 2;
    if (!g->settings.python_auto) return 3;  // (a chosen Python that is not in the list: it was typed and is not there)
    for (auto& c : finder.list) if (c.starts) return 2;
    return 3;
}

// What a Python is called for the user: the environment's name (conda's envs/<name>, a virtual environment's folder),
// else what the path says.
static std::string python_env_name(const std::string& python) {
    fs::path p = fs::u8path(python);
    if (!p.has_parent_path()) return python;  // a command on PATH
    fs::path dir = p.parent_path();
    std::string leaf = dir.filename().string();
    if (leaf == "bin" || leaf == "Scripts") dir = dir.parent_path();
    if (dir == dir.root_path() || dir.filename().empty() || dir == "/usr" || dir == "/usr/local" || dir == "/opt/homebrew") return python;
    return dir.filename().u8string();
}

// What a bare command of the list is, for the tooltip: `py` is unknown to most.
static std::string python_command_note(const std::string& command) {
    if (command == "py") return "py is the Python launcher that python.org's installer and the Python install manager add: "
                                "it starts the newest Python installed, or the one asked for (py -3.12).";
    if (command == "python" || command == "python3") return command + " is the command of the terminal (the first Python on PATH).";
    return "";
}

// Installing what a Python lacks, asked for from the finder. Three steps in one window: the question (what goes where,
// confirmed by typing "yes", so that a stray click installs nothing), pip's output while it runs, and the result.
struct PythonInstall {
    BackgroundJob job;
    std::string python, missing, typed;
    std::string packages, unknown;  // what pip is asked for (the user can change it), the modules whose package is not known
    int stage = 0;  // 0 the question, 1 pip runs, 2 done
    bool open = false;
};
static PythonInstall py_install;

static void python_install_ui() {
    PythonInstall& in = py_install;
    if (in.open) { ImGui::OpenPopup("Install the missing libraries?"); in.open = false; }
    ImGui::SetNextWindowSize(ImVec2(ImGui::GetFontSize() * 40, 0), ImGuiCond_Appearing);
    if (!ImGui::BeginPopupModal("Install the missing libraries?", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;
    const std::string name = python_env_name(in.python);
    const std::string& packages = in.packages;
    if (in.stage == 1 && !in.job.running()) in.stage = 2;
    ImGui::PushTextWrapPos(ImGui::GetFontSize() * 38);
    if (in.stage == 0) {
        ImGui::TextDisabled("Installing them yourself in a terminal is the safest way: you see and decide every step. If you would "
                            "rather have ManimCpp try it from here:");
        ImGui::Spacing();
        ImGui::TextUnformatted("Are you sure that you want to install");
        // the names as pip knows them: filled in where ManimCpp knows them, typed by the user where it does not
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 30);
        ImGui::InputText("##packages", &in.packages);
        if (!in.unknown.empty())
            ImGui::TextColored({1, 0.72f, 0.35f, 1}, "The script also imports \"%s\", and ManimCpp does not know what its package is called (it is "
                               "not always the import's name). Add the name pip knows it by above, as its documentation says, or install it "
                               "yourself.", in.unknown.c_str());
        const bool valid = pip_packages_valid(in.packages);
        if (!valid && !in.packages.empty()) ImGui::TextColored({1, 0.45f, 0.4f, 1}, "Only package names, separated by spaces.");
        ImGui::Text("into the environment \"%s\", which is installed in", name.c_str());
        ImGui::TextColored({0.6f, 0.85f, 1, 1}, "    %s", in.python.c_str());
        ImGui::Spacing();
        ImGui::TextDisabled("They are downloaded from the Python Package Index (pypi.org) with this command, which changes that "
                            "environment and nothing else:");
        ImGui::TextDisabled("    %s", pip_install_command(in.python, valid ? in.packages : "...").c_str());
        ImGui::Spacing();
        ImGui::TextUnformatted("Type  yes  and press Enter to install.");
        ImGui::PopTextWrapPos();
        if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 8);
        bool entered = ImGui::InputText("##yes", &in.typed, ImGuiInputTextFlags_EnterReturnsTrue);
        std::string typed = in.typed;
        for (auto& ch : typed) ch = (char)std::tolower((unsigned char)ch);
        while (!typed.empty() && typed.back() == ' ') typed.pop_back();
        const bool yes = typed == "yes" && valid;
        ImGui::SameLine();
        ImGui::BeginDisabled(!yes);
        bool go = ImGui::Button("Install", ImVec2(110, 0));
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button("Cancel", ImVec2(110, 0))) ImGui::CloseCurrentPopup();
        if (yes && (go || entered)) {
            in.stage = 1;
            in.job.start("Install " + packages, pip_install_command(in.python, in.packages), [](int) { glfwPostEmptyEvent(); });
        }
    } else {
        const bool running = in.stage == 1, ok = in.job.exit_code() == 0;
        if (running) ImGui::Text("Installing %s into \"%s\" ...", packages.c_str(), name.c_str());
        else if (ok) ImGui::TextColored({0.45f, 0.85f, 0.5f, 1}, "Installed %s into \"%s\".", packages.c_str(), name.c_str());
        else ImGui::TextColored({1, 0.45f, 0.4f, 1}, "pip could not install them (it ended with code %d). What it said is below.", in.job.exit_code());
        ImGui::PopTextWrapPos();
        // what pip prints, as it prints it
        if (ImGui::BeginChild("##pip", ImVec2(ImGui::GetFontSize() * 38, ImGui::GetTextLineHeightWithSpacing() * 10), ImGuiChildFlags_Borders)) {
            ImGui::TextUnformatted(in.job.log().c_str());
            if (running) ImGui::SetScrollHereY(1.0f);
        }
        ImGui::EndChild();
        if (running) {
            ImGui::TextDisabled("This can take a minute.");
            glfwPostEmptyEvent();  // (frames keep coming: the output grows)
        } else {
            static bool refreshed = false;
            if (!refreshed) { finder.key.clear(); refreshed = true; }  // the list is looked up again: this Python has more now
            if (ok && !finder_script().empty()) {
                if (ImGui::Button("Run the script again", ImVec2(200, 0))) { refreshed = false; ImGui::CloseCurrentPopup(); g->py_problem_shown.clear(); reload_source(); }
                ImGui::SameLine();
            }
            if (ImGui::Button("Close", ImVec2(110, 0))) { refreshed = false; ImGui::CloseCurrentPopup(); }
            if (!ok) { ImGui::SameLine(); if (ImGui::Button("Copy what pip said")) ImGui::SetClipboardText(in.job.log().c_str()); }
        }
    }
    ImGui::EndPopup();
}

// The list (a click chooses), the folders to search, and the field for a Python that is somewhere else.
static void python_finder_ui() {
    const int state = python_finder_state();
    const std::string script = finder_script().empty() ? std::string() : fs::path(finder_script()).filename().string();
    const bool automatic = g->settings.python_auto;
    const PythonChoice* used = python_finder_used();
    if (state == 0) ImGui::TextDisabled("Looking for Python on this computer ...");
    else if (state == 1) ImGui::TextColored({0.45f, 0.85f, 0.5f, 1}, script.empty() ? "Python found." : "The Python marked \"in use\" can run %s.", script.c_str());
    else if (state == 2 && automatic) ImGui::TextColored({1, 0.45f, 0.4f, 1}, "Python found, but none has what %s imports.", script.c_str());
    else if (state == 2) ImGui::TextColored({1, 0.45f, 0.4f, 1}, "The chosen Python does not have what %s imports.", script.c_str());
    else if (automatic) ImGui::TextColored({1, 0.45f, 0.4f, 1}, "No Python found on this computer.");
    else ImGui::TextColored({1, 0.45f, 0.4f, 1}, "The chosen Python does not start.");
    // Automatic: the first Python that has what the script needs. Off: the one that is clicked, and no other, also
    // when it cannot run the script (which then fails and says what is missing).
    bool auto_box = automatic;
    if (ImGui::Checkbox("Choose automatically (the first Python that has what the script needs)", &auto_box)) {
        g->settings.python_auto = auto_box;
        if (auto_box) g->settings.python = Settings().python;
        else if (used) g->settings.python = python_file(*used);
        ImGui::MarkIniSettingsDirty();
    }
    ImGui::SetItemTooltip("On: ManimCpp picks. Off, or after a click on a line: only that Python is used,\n"
                          "and a script it cannot run is not run with another one.");
    const float row = ImGui::GetTextLineHeightWithSpacing();
    if (ImGui::BeginChild("##pythons", ImVec2(-FLT_MIN, row * std::clamp((float)finder.list.size() + 0.5f, 2.f, 7.5f)), ImGuiChildFlags_Borders)) {
        const char* home = std::getenv(
#ifdef _WIN32
            "USERPROFILE"
#else
            "HOME"
#endif
        );
        for (size_t k = 0; k < finder.list.size(); ++k) {
            const PythonChoice& c = finder.list[k];
            // what it lacks first (it must stay in sight), its version, then where it is (the program itself, not the
            // command that started it: `python` and `py` say nothing), a long path cut at its start
            std::string shown = python_file(c);
            if (home && *home && shown.rfind(home, 0) == 0) shown = "~" + shown.substr(std::strlen(home));
            const std::string status = !c.starts ? "does not start" : c.missing.empty() ? "ready" : "missing: " + c.missing;
            const ImVec4 colour = !c.starts ? ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled)
                                : c.missing.empty() ? ImVec4(0.45f, 0.85f, 0.5f, 1) : ImVec4(1, 0.6f, 0.45f, 1);
            const size_t room = 48;
            if (shown.size() > room) {
                size_t from = shown.size() - room;
                while (from < shown.size() && ((unsigned char)shown[from] & 0xC0) == 0x80) ++from;  // (a whole UTF-8 character)
                shown = "..." + shown.substr(from);
            }
            // the tooltip has everything: the file, the version, the commands that start it, the environment's name
            std::string tip = python_file(c);
            if (!c.version.empty()) tip += "\nPython " + c.version + ", environment \"" + python_env_name(python_file(c)) + "\"";
            if (!c.exe.empty() && c.exe != c.path) tip += "\nStarted as: " + c.path + (c.also.empty() ? "" : ", also as: " + c.also);
            else if (!c.also.empty()) tip += "\nAlso started as: " + c.also;
            for (const std::string& cmd : {c.path, c.also}) {
                std::istringstream parts(cmd);
                for (std::string a; std::getline(parts, a, ',');) {
                    while (!a.empty() && a.front() == ' ') a.erase(a.begin());
                    std::string note = python_command_note(a);
                    if (!note.empty()) tip += "\n" + note;
                }
            }
            if (!c.starts) tip += "\nIt could not be started, or it is not a Python.";
            ImGui::PushID((int)k);
            if (ImGui::Selectable("##choose", &c == used, ImGuiSelectableFlags_NoAutoClosePopups)) {
                g->settings.python = python_file(c);  // this one and no other
                g->settings.python_auto = false;
                ImGui::MarkIniSettingsDirty();
            }
            ImGui::SetItemTooltip("%s\nClick to use this one, and only this one.", tip.c_str());
            ImGui::SameLine(0, 0);
            ImGui::TextColored(colour, "%s", status.c_str());
            ImGui::SameLine(ImGui::GetFontSize() * 11);
            ImGui::TextDisabled("%s", c.version.c_str());
            ImGui::SameLine(ImGui::GetFontSize() * 15);
            ImGui::TextUnformatted(shown.c_str());
            if (&c == used) { ImGui::SameLine(); ImGui::TextColored({0.6f, 0.85f, 1, 1}, automatic ? "  in use (automatic)" : "  in use (chosen)"); }
            ImGui::PopID();
        }
    }
    ImGui::EndChild();
    // The Python in use lacks something. The safest way is said first: the user installs it in a terminal (the command is
    // there to copy) and has the list looked up again. Installing from here is the second choice, and asked about first.
    if (used && used->starts && !used->missing.empty()) {
        std::string unknown;
        const std::string packages = pip_packages(used->missing, &unknown), env = python_env_name(python_file(*used));
        ImGui::PushTextWrapPos(0);
        ImGui::TextUnformatted("The safest way: install the missing libraries yourself in a terminal, then press Refresh.");
        ImGui::PopTextWrapPos();
        if (!packages.empty()) {
            const std::string command = pip_install_command(python_file(*used), packages);
            if (ImGui::SmallButton("Copy##pip")) { ImGui::SetClipboardText(command.c_str()); set_status("Copied: paste it into the Terminal"); }
            ImGui::SameLine();
            ImGui::PushTextWrapPos(0);
            ImGui::TextColored({0.6f, 0.85f, 1, 1}, "%s", command.c_str());
            ImGui::PopTextWrapPos();
        }
        if (!unknown.empty()) {
            ImGui::PushTextWrapPos(0);
            ImGui::TextDisabled("(ManimCpp does not know what the package of \"%s\" is called: its documentation says how to install it.)", unknown.c_str());
            ImGui::PopTextWrapPos();
        }
        if (ImGui::Button("Refresh")) finder.key.clear();
        ImGui::SetItemTooltip("Looks at every Python again: press it after installing something.");
        ImGui::SameLine();
        if (ImGui::Button(("Or try installing into \"" + env + "\" from here...").c_str())) {
            py_install.python = python_file(*used);
            py_install.missing = used->missing;
            py_install.packages = packages;
            py_install.unknown = unknown;
            py_install.typed.clear();
            py_install.stage = 0;
            py_install.open = true;
        }
        ImGui::SetItemTooltip("ManimCpp runs the same command for you. Nothing is installed before you have confirmed it.");
        ImGui::Separator();
    } else if (automatic && state == 2) {
        ImGui::TextDisabled("Click the Python the libraries should go into: how to install them appears here.");
    }
    python_install_ui();
    // somewhere else: the system's folder window; that folder and the folders in it are searched, and remembered
    if (!(used && used->starts && !used->missing.empty())) {  // (there is one above while something is missing)
        if (ImGui::Button("Refresh")) finder.key.clear();
        ImGui::SetItemTooltip("Looks at every Python again: press it after installing a Python or a library.");
        ImGui::SameLine();
    }
    if (ImGui::Button("Add a folder to search...")) {
        std::string dir = pick_folder(g->settings.python_folders.empty() ? std::string() : g->settings.python_folders.back());
        if (!dir.empty() && std::find(g->settings.python_folders.begin(), g->settings.python_folders.end(), dir) == g->settings.python_folders.end()) {
            g->settings.python_folders.push_back(dir);
            ImGui::MarkIniSettingsDirty();
        }
    }
    ImGui::SetItemTooltip("Python or a virtual environment that is not in the list: choose the folder it is in\n"
                          "(the environment's own folder, or the folder that holds several).\n"
                          "What is found there is added to the list, and the folder is searched from now on.");
    for (size_t k = 0; k < g->settings.python_folders.size(); ++k) {
        ImGui::SameLine();
        ImGui::PushID((int)k + 1000);
        std::string name = fs::u8path(g->settings.python_folders[k]).filename().u8string();
        bool remove = ImGui::SmallButton((name + "  x").c_str());
        ImGui::SetItemTooltip("%s\nClick to stop searching this folder.", g->settings.python_folders[k].c_str());
        ImGui::PopID();
        if (remove) { g->settings.python_folders.erase(g->settings.python_folders.begin() + k); ImGui::MarkIniSettingsDirty(); break; }
    }
    // a Python that is in no list: its command or full path, typed; it is then the chosen one
    ImGui::BeginDisabled(automatic);
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 24);
    if (ImGui::InputText("Chosen Python", &g->settings.python)) ImGui::MarkIniSettingsDirty();
    ImGui::EndDisabled();
    ImGui::SetItemTooltip(automatic ? "Switch \"Choose automatically\" off (or click a line) to choose a Python yourself."
                                    : "The command or the full path of the Python that is used. One that is not in the list can be typed here.");
    if (g->settings.python.empty()) g->settings.python = Settings().python;
}

// The window of View > Python finder (and of a click on "Python" in the menu bar).
static void python_finder_window() {
    if (!g->show_settings) return;
    ImGui::SetNextWindowSize(ImVec2(ImGui::GetFontSize() * 46, 0), ImGuiCond_FirstUseEver);
    if (ImGui::Begin("Python finder", &g->show_settings, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 44);
        ImGui::TextDisabled("Ordinary Manim scripts need no Python. A script that computes what it draws (NumPy, SciPy ...) is run once with "
                            "one of these, which must have the packages the script imports.");
        ImGui::PopTextWrapPos();
        python_finder_ui();
        if (!finder_script().empty() && ImGui::Button("Run the script again", ImVec2(200, 0))) { g->py_problem_shown.clear(); reload_source(); }
    }
    ImGui::End();
}

// Why Python could not run the script, for the user: the sentence, the commands that put it right (each with a button
// that copies it), and what Python itself said.
static void python_problem_text(const PythonProblem& p) {
    ImGui::PushTextWrapPos(0);
    ImGui::TextColored({1, 0.72f, 0.35f, 1}, "This script could not be run, so the preview is empty or incomplete.");
    ImGui::TextUnformatted(p.what.c_str());
    ImGui::PopTextWrapPos();
    std::istringstream commands(p.command);
    int k = 0;
    for (std::string c; std::getline(commands, c); ++k) {
        ImGui::PushID(k);
        if (ImGui::SmallButton("Copy")) { ImGui::SetClipboardText(c.c_str()); set_status("Copied: paste it into the Terminal"); }
        ImGui::SameLine();
        ImGui::TextColored({0.6f, 0.85f, 1, 1}, "%s", c.c_str());
        ImGui::PopID();
    }
    if (!p.detail.empty()) {
        ImGui::PushTextWrapPos(0);
        ImGui::TextDisabled("Python said: %s", p.detail.c_str());
        ImGui::PopTextWrapPos();
    }
}

// A line of text that a click copies to the clipboard: the warnings and notes, which one wants to paste into a search or a
// message.
static void copyable_text(const ImVec4& color, const std::string& text, bool bullet = false) {
    if (bullet) ImGui::Bullet();
    ImGui::PushStyleColor(ImGuiCol_Text, color);
    ImGui::TextUnformatted(text.c_str());
    ImGui::PopStyleColor();
    if (ImGui::IsItemHovered()) { ImGui::SetMouseCursor(ImGuiMouseCursor_Hand); ImGui::SetTooltip("Click to copy"); }
    if (ImGui::IsItemClicked()) { ImGui::SetClipboardText(text.c_str()); set_status("Copied to the clipboard"); }
}

static void help_marker(const std::string& text) {
    if (text.empty()) return;
    ImGui::SameLine();
    ImGui::TextDisabled("(?)");
    if (ImGui::BeginItemTooltip()) {
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 30);
        ImGui::TextUnformatted(text.c_str());
        ImGui::PopTextWrapPos();
        ImGui::EndTooltip();
    }
}

static std::vector<std::string> object_ids() {
    std::vector<std::string> v;
    for (auto& o : g->proj.objects) v.push_back(o.id);
    return v;
}

static bool object_combo(const char* label, std::string& value) {
    bool changed = false;
    if (ImGui::BeginCombo(label, value.empty() ? "(none)" : value.c_str())) {
        for (auto& id : object_ids()) {
            bool s = id == value;
            if (ImGui::Selectable(id.c_str(), s)) { value = id; changed = true; }
        }
        ImGui::EndCombo();
    }
    return changed;
}

static bool color_editor(const char* label, json& v) {
    bool changed = false;
    std::string cur = v.is_string() && v != "None" ? v.get<std::string>() : "#FFFFFF";
    Color c = parse_color(cur);
    float rgb[3] = {(float)c.r, (float)c.g, (float)c.b};
    ImGui::PushID(label);
    if (ImGui::ColorEdit3("##c", rgb, ImGuiColorEditFlags_NoInputs)) {
        v = Color{std::round(rgb[0] * 255) / 255.0, std::round(rgb[1] * 255) / 255.0, std::round(rgb[2] * 255) / 255.0, 1}.to_hex_nearest();
        changed = true;
    }
    ImGui::SameLine();
    std::string shown = cur;
    for (auto& [n, h] : named_colors())
        if (h == cur || n == cur) { shown = n; break; }
    ImGui::SetNextItemWidth(-FLT_MIN);
    if (ImGui::BeginCombo("##named", shown.c_str(), ImGuiComboFlags_HeightLarge)) {
        int i = 0;
        for (auto& [n, h] : named_colors()) {
            if (n.find("GREY") != std::string::npos) continue;
            Color nc = Color::from_hex(h);
            ImGui::ColorButton(("##sw" + n).c_str(), ImVec4((float)nc.r, (float)nc.g, (float)nc.b, 1),
                               ImGuiColorEditFlags_NoTooltip, ImVec2(14, 14));
            ImGui::SameLine();
            if (ImGui::Selectable(n.c_str(), n == shown)) { v = h; changed = true; }
            ++i;
        }
        ImGui::EndCombo();
    }
    ImGui::PopID();
    return changed;
}

// ---- number fields. Every number of the editor goes through these: drag or slide as usual, and a right click (also
// Ctrl+click, or a double click on a drag field) turns the field into a text box that takes any number, with every digit.
// The range of a slider is only what it covers by dragging: a typed value outside of it is kept, and the slider then reaches it.
static ImGuiID s_type_id = 0;  // the field that was right clicked: it gets the keyboard on the next frame, which opens its text box
static void type_before(ImGuiID id) { if (s_type_id == id) { ImGui::SetKeyboardFocusHere(); s_type_id = 0; } }
static void type_after(ImGuiID id) { if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) s_type_id = id; }
// hi > lo: a slider over [lo, hi], or with `slide` off a drag field that stops at those. Otherwise a free drag field.
static bool number_field(const char* label, double* v, double lo = 0, double hi = 0, const char* fmt = "%.3f", float speed = 0.01f, bool slide = true) {
    ImGuiID id = ImGui::GetID(label);
    type_before(id);
    bool c;
    if (hi > lo && slide) {
        double a = std::min(lo, *v), b = std::max(hi, *v);
        c = ImGui::SliderScalar(label, ImGuiDataType_Double, v, &a, &b, fmt, ImGuiSliderFlags_NoRoundToFormat);
    } else {
        c = ImGui::DragScalar(label, ImGuiDataType_Double, v, speed, hi > lo ? &lo : nullptr, hi > lo ? &hi : nullptr, fmt, ImGuiSliderFlags_NoRoundToFormat);
    }
    type_after(id);
    return c;
}
static bool int_field(const char* label, int* v, int lo = 0, int hi = 0) {
    ImGuiID id = ImGui::GetID(label);
    type_before(id);
    bool c;
    if (hi > lo) {
        int a = std::min(lo, *v), b = std::max(hi, *v);
        c = ImGui::SliderInt(label, v, a, b);
    } else c = ImGui::DragInt(label, v);
    type_after(id);
    return c;
}
// A time in seconds: no upper limit (dragging goes on as far as the mouse does), never below `least`.
static bool seconds_field(const char* label, double* v, double least = 0) {
    bool c = number_field(label, v, 0, 0, "%.3f s", 0.02f);
    if (c && *v < least) *v = least;
    return c;
}
// Three numbers in a row (a point or a vector), each one a field of its own.
static bool number3_field(const char* label, double* v, float speed = 0.02f, const char* fmt = "%.3f") {
    bool c = false;
    ImGui::BeginGroup();
    ImGui::PushID(label);
    ImGui::PushMultiItemsWidths(3, ImGui::CalcItemWidth());
    for (int i = 0; i < 3; ++i) {
        ImGui::PushID(i);
        if (i > 0) ImGui::SameLine(0, ImGui::GetStyle().ItemInnerSpacing.x);
        c |= number_field("##c", &v[i], 0, 0, fmt, speed);
        ImGui::PopID();
        ImGui::PopItemWidth();
    }
    ImGui::PopID();
    const char* end = ImGui::FindRenderedTextEnd(label);
    if (end != label) { ImGui::SameLine(0, ImGui::GetStyle().ItemInnerSpacing.x); ImGui::TextUnformatted(label, end); }
    ImGui::EndGroup();
    return c;
}

static const char* kDirNames[] = {"ORIGIN", "UP", "DOWN", "LEFT", "RIGHT", "UL", "UR", "DL", "DR"};
static const Vec3 kDirs[] = {ORIGIN, UP, DOWN, LEFT, RIGHT, UL, UR, DL, DR};

static bool vec3_editor(const char* label, json& v) {
    double f[3] = {0, 0, 0};
    if (v.is_array())
        for (size_t i = 0; i < 3 && i < v.size(); ++i) f[i] = v[i].get<double>();
    bool changed = false;
    ImGui::PushID(label);
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - 70);
    if (number3_field("##v", f)) changed = true;
    ImGui::SameLine();
    ImGui::SetNextItemWidth(-FLT_MIN);
    if (ImGui::BeginCombo("##dir", "dir", ImGuiComboFlags_NoArrowButton)) {
        for (int i = 0; i < 9; ++i)
            if (ImGui::Selectable(kDirNames[i])) { f[0] = (float)kDirs[i].x; f[1] = (float)kDirs[i].y; f[2] = 0; changed = true; }
        ImGui::EndCombo();
    }
    ImGui::PopID();
    if (changed) v = json::array({f[0], f[1], f[2]});
    return changed;
}

static void rate_plot(const std::string& name) {
    float s[64];
    auto f = rate_func_by_name(name);
    for (int i = 0; i < 64; ++i) s[i] = (float)f(i / 63.0);
    ImGui::PlotLines("##rp", s, 64, 0, nullptr, -0.3f, 1.3f, ImVec2(-FLT_MIN, 40));
}

static bool rate_editor(const char* label, json& v) {
    bool changed = false;
    std::string cur = v.is_string() ? v.get<std::string>() : "smooth";
    ImGui::PushID(label);
    ImGui::SetNextItemWidth(-FLT_MIN);
    if (ImGui::BeginCombo("##rf", cur.c_str(), ImGuiComboFlags_HeightLarge)) {
        for (auto& n : rate_func_names()) {
            if (ImGui::Selectable(n.c_str(), n == cur)) { v = n; changed = true; }
            if (ImGui::IsItemHovered()) {
                ImGui::BeginTooltip();
                float s[48];
                auto f = rate_func_by_name(n);
                for (int i = 0; i < 48; ++i) s[i] = (float)f(i / 47.0);
                ImGui::PlotLines("##t", s, 48, 0, n.c_str(), -0.3f, 1.3f, ImVec2(160, 70));
                ImGui::EndTooltip();
            }
        }
        // Rate functions Manim has but C++ does not (preview uses smooth)
        for (auto& n : manim_api().rate_functions)
            if (!has_rate_func(n) && ImGui::Selectable((n + "  (Python only)").c_str(), n == cur)) { v = n; changed = true; }
        ImGui::EndCombo();
    }
    rate_plot(cur);
    ImGui::PopID();
    return changed;
}

// Who the parameters being drawn belong to (set by the Inspector before params_table): for the position guide.
static std::string s_guide_owner, s_guide_subject;

// Draws the editor for one parameter. Returns true if the value changed.
static bool param_editor(const ParamDef& d, json& params) {
    bool changed = false;
    ImGui::PushID(d.name.c_str());
    if (!params.is_object()) params = json::object();
    if (!params.contains(d.name)) params[d.name] = d.def;
    json& v = params[d.name];
    bool nullable = d.def.is_null() && !d.required;

    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(0);
    ImGui::AlignTextToFramePadding();
    if (nullable) {
        bool set = !v.is_null();
        if (ImGui::Checkbox("##set", &set)) {
            if (set) {
                switch (d.kind) {
                    case PK::Float: v = 1.0; break;
                    case PK::Int: v = 1; break;
                    case PK::Bool: v = true; break;
                    case PK::Color: v = "#FFFFFF"; break;
                    case PK::Vec3: v = json::array({0, 0, 0}); break;
                    case PK::RateFunc: v = "smooth"; break;
                    case PK::FloatList: case PK::PointList: case PK::MobjectList: case PK::StringList: v = json::array(); break;
                    default: v = ""; break;
                }
                if (!d.suggested.is_null()) v = d.suggested;  // Manim's own default
            } else {
                v = nullptr;
            }
            changed = true;
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Override Manim's default");
        ImGui::SameLine();
    }
    ImGui::TextUnformatted(d.name.c_str());
    if (!d.help.empty() && ImGui::IsItemHovered()) ImGui::SetTooltip("%s", d.help.c_str());

    ImGui::TableSetColumnIndex(1);
    ImGui::SetNextItemWidth(-FLT_MIN);
    if (nullable && v.is_null()) {
        ImGui::TextDisabled("Manim default");
        ImGui::PopID();
        return changed;
    }
    if (is_live_value(v)) {  // read from the scene when the object is built: ax.c2p(1, 2)
        if (v.is_object()) {
            std::string s = v["py"].get<std::string>();
            if (ImGui::InputText("##py", &s)) { v["py"] = s; changed = true; }
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("A Python expression, evaluated when the object is built");
        } else {
            for (size_t i = 0; i < v.size(); ++i) {
                ImGui::PushID((int)i);
                ImGui::SetNextItemWidth(-FLT_MIN);
                bool live = v[i].is_object();
                std::string s = live ? v[i]["py"].get<std::string>() : v[i].dump();
                if (live) { if (ImGui::InputText("##py", &s)) { v[i]["py"] = s; changed = true; } }
                else ImGui::TextUnformatted(s.c_str());
                ImGui::PopID();
            }
        }
        ImGui::PopID();
        return changed;
    }
    switch (d.kind) {
        case PK::Float: {
            double f = v.is_number() ? v.get<double>() : 0.0;
            bool c;
            if (d.angle) {
                double deg = f / DEGREES;
                c = number_field("##f", &deg, 0, 0, "%.2f deg", 1.0f);
                f = deg * DEGREES;
            } else if (d.name == "run_time" || d.name == "duration") {  // a time has no upper limit
                c = seconds_field("##f", &f);
            } else {
                c = number_field("##f", &f, d.vmin, d.vmax);
            }
            if (c) { v = f; changed = true; }
            break;
        }
        case PK::Int: {
            int i = v.is_number() ? (int)std::lround(v.get<double>()) : 0;
            bool c = int_field("##i", &i, (int)d.vmin, (int)d.vmax);
            if (c) { v = i; changed = true; }
            break;
        }
        case PK::Bool: {
            bool b = v.is_boolean() && v.get<bool>();
            if (ImGui::Checkbox("##b", &b)) { v = b; changed = true; }
            break;
        }
        case PK::String: {
            std::string s = v.is_string() ? v.get<std::string>() : "";
            bool c = d.name == "text" ? ImGui::InputTextMultiline("##s", &s, ImVec2(-FLT_MIN, ImGui::GetTextLineHeight() * 3))
                                      : ImGui::InputText("##s", &s);
            if (c) { v = s; changed = true; }
            break;
        }
        case PK::Python: {
            std::string s = v.is_string() ? v.get<std::string>() : (v.is_null() ? "" : v.dump());
            if (ImGui::InputTextWithHint("##py", "Python expression", &s)) { v = s; changed = true; }
            break;
        }
        case PK::Enum: {
            std::string s = v.is_string() ? v.get<std::string>() : "";
            if (ImGui::BeginCombo("##e", s.c_str())) {
                for (auto& o : d.options) if (ImGui::Selectable(o.c_str(), o == s)) { v = o; changed = true; }
                ImGui::EndCombo();
            }
            break;
        }
        case PK::Color: changed = color_editor("col", v); break;
        case PK::Vec3: changed = vec3_editor("vec", v); break;
        case PK::RateFunc: changed = rate_editor("rate", v); break;
        case PK::Mobject: {
            std::string s = v.is_string() ? v.get<std::string>() : "";
            if (object_combo("##m", s)) { v = s; changed = true; }
            break;
        }
        case PK::MobjectList: {
            if (!v.is_array()) v = json::array();
            std::string preview;
            for (auto& x : v) preview += (preview.empty() ? "" : ", ") + x.get<std::string>();
            if (ImGui::BeginCombo("##ml", preview.empty() ? "(none)" : preview.c_str())) {
                for (auto& id : object_ids()) {
                    bool in = std::find(v.begin(), v.end(), json(id)) != v.end();
                    if (ImGui::Checkbox(id.c_str(), &in)) {
                        if (in) v.push_back(id);
                        else v.erase(std::remove(v.begin(), v.end(), json(id)), v.end());
                        changed = true;
                    }
                }
                ImGui::EndCombo();
            }
            break;
        }
        case PK::FloatList: case PK::StringList: case PK::PointList: {
            if (!v.is_array()) v = json::array();
            int remove = -1;
            for (size_t i = 0; i < v.size(); ++i) {
                ImGui::PushID((int)i);
                ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - 28);
                if (d.kind == PK::FloatList) {
                    double f = v[i].is_number() ? v[i].get<double>() : 0;
                    if (number_field("##x", &f, 0, 0, "%.3f", 0.05f)) {
                        // (a whole number stays an int: the step 2.0 of a range gives its numbers a decimal place, as in Manim)
                        if (f == std::floor(f) && std::abs(f) < 1e15) v[i] = (long long)f; else v[i] = f;
                        changed = true;
                    }
                } else if (d.kind == PK::StringList) {
                    std::string s = v[i].is_string() ? v[i].get<std::string>() : "";
                    if (ImGui::InputText("##x", &s)) { v[i] = s; changed = true; }
                } else {
                    double f[3] = {0, 0, 0};
                    for (size_t k = 0; k < 3 && k < v[i].size(); ++k) f[k] = v[i][k].is_number() ? v[i][k].get<double>() : 0.0;
                    if (number3_field("##x", f)) { v[i] = json::array({f[0], f[1], f[2]}); changed = true; }
                }
                ImGui::SameLine();
                if (ImGui::SmallButton("x")) remove = (int)i;
                ImGui::PopID();
            }
            if (remove >= 0) { v.erase(v.begin() + remove); changed = true; }
            if (ImGui::SmallButton("+ add")) {
                if (d.kind == PK::FloatList) v.push_back(0);
                else if (d.kind == PK::StringList) v.push_back("");
                else v.push_back(v.empty() ? json::array({0, 0, 0}) : v.back());
                changed = true;
            }
            break;
        }
    }
    // reset-to-default button
    if (!d.def.is_null() && v != d.def) {
        ImGui::SameLine();
        if (ImGui::SmallButton("reset")) { v = d.def; changed = true; }
    }
    if (g->show_guide && (d.kind == PK::Vec3 || (d.kind == PK::Mobject && d.or_point))) {  // a point or a direction: the position guide
        char key[96];
        std::snprintf(key, sizeof key, "%s.%s@%p", s_guide_owner.c_str(), d.name.c_str(), (const void*)&params);
        int frame = ImGui::GetFrameCount();
        bool hovered = ImGui::TableGetHoveredRow() == ImGui::TableGetRowIndex() && ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem | ImGuiHoveredFlags_ChildWindows);
        if (hovered && ImGui::IsMouseClicked(0)) g->guide_pin = key;
        if (!g->guide_test.empty() && g->guide_test == s_guide_owner + "." + d.name) g->guide_pin = key;
        if (hovered || (g->guide_pin == key && g->guide_hover_frame != frame)) {
            g->guide_owner = s_guide_owner;
            g->guide_name = d.name;
            g->guide_subject = s_guide_subject;
            g->guide_value = v;
            g->guide_ref.clear();
            for (auto k : {"mobject_or_point", "point_or_mobject", "mobject"})
                if (d.name != k && params.contains(k) && params[k].is_string()) g->guide_ref = params[k].get<std::string>();
            g->guide_frame = frame;
            if (hovered) g->guide_hover_frame = frame;
        }
    }
    ImGui::PopID();
    return changed;
}

static bool params_table(const std::vector<ParamDef>& defs, json& params, const char* table_id = "params") {
    bool changed = false;
    if (ImGui::BeginTable(table_id, 2, ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_RowBg)) {
        ImGui::TableSetupColumn("name", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 9.5f);
        ImGui::TableSetupColumn("value", ImGuiTableColumnFlags_WidthStretch);
        for (auto& d : defs) changed |= param_editor(d, params);
        ImGui::EndTable();
    }
    return changed;
}

// ======================================================================== actions
static std::string default_intro_anim(const std::string& type) {
    auto* d = Registry::get().mobject(type);
    if (type == "Text" || type == "MathTex" || type == "Tex" || type == "MarkupText" || type == "Paragraph") return "Write";
    if (d && !d->native) return "FadeIn";
    return "Create";
}

static int insert_step_index() {
    if ((g->sel == Sel::Step || g->sel == Sel::Anim) && g->sel_step >= 0) return g->sel_step + 1;
    return (int)g->proj.steps.size();
}

static void fill_anim_targets(AnimEntry& a, const AnimationDef& d, const std::string& first) {
    a.params = Registry::get().default_params(d.params);
    std::vector<std::string> ids = object_ids();
    int mob_i = 0;
    for (auto& p : d.params) {
        if (p.kind == PK::Mobject) {
            std::string id = mob_i == 0 ? first : "";
            if (id.empty() || mob_i > 0)
                for (auto& x : ids) if (x != first) { id = x; break; }
            if (id.empty() && !ids.empty()) id = ids[0];
            a.params[p.name] = id;
            ++mob_i;
        } else if (p.kind == PK::MobjectList && p.required) {
            a.params[p.name] = first.empty() ? json::array() : json::array({first});
        }
    }
}

static void add_animation(const std::string& type, const std::string& target_hint = "") {
    auto* d = Registry::get().animation(type);
    if (!d) return;
    std::string target = target_hint;
    if (target.empty() && g->sel == Sel::Object) target = g->sel_obj;
    if (target.empty() && !g->proj.objects.empty()) target = g->proj.objects.back().id;
    AnimEntry a;
    a.type = type;
    fill_anim_targets(a, *d, target);
    if ((g->sel == Sel::Step || g->sel == Sel::Anim) && g->sel_step >= 0 && g->sel_step < (int)g->proj.steps.size() &&
        g->proj.steps[g->sel_step].kind == StepKind::Play) {
        auto& st = g->proj.steps[g->sel_step];
        st.anims.push_back(a);
        g->sel = Sel::Anim;
        g->sel_anim = (int)st.anims.size() - 1;
    } else {
        Step st;
        st.kind = StepKind::Play;
        st.anims.push_back(a);
        int at = insert_step_index();
        g->proj.steps.insert(g->proj.steps.begin() + at, st);
        g->sel = Sel::Anim;
        g->sel_step = at;
        g->sel_anim = 0;
    }
    mark_edited();
}

static void add_object(const std::string& type) {
    auto* d = Registry::get().mobject(type);
    if (!d) return;
    ObjectEntry o;
    o.type = type;
    o.id = g->proj.unique_id(type);
    o.params = Registry::get().default_params(d->params);
    g->proj.objects.push_back(o);
    g->sel = Sel::Object;
    g->sel_obj = o.id;
    if (g->auto_animate) {
        Step st;
        st.kind = StepKind::Play;
        AnimEntry a;
        a.type = default_intro_anim(type);
        if (auto* ad = Registry::get().animation(a.type)) fill_anim_targets(a, *ad, o.id);
        st.anims.push_back(a);
        g->proj.steps.push_back(st);
        EvalInfo inf;
        evaluate(g->proj, 1e18, &inf);
        g->time = inf.total;
    } else {
        g->proj.objects.back().add_at_start = true;
    }
    g->sel = Sel::Object;
    g->sel_obj = o.id;
    mark_edited();
}

static void add_step(StepKind k) {
    Step st;
    st.kind = k;
    if (k == StepKind::Code) { st.code = "# Python code, runs inside construct()\n"; st.duration = 0; }
    if (k == StepKind::Call) { st.code = "shift(UP)"; if (!g->proj.objects.empty()) st.objects = {g->proj.objects[0].id}; }
    if (k == StepKind::Camera) { st.method = "set_camera_orientation"; st.params = {{"phi", 70 * DEGREES}, {"theta", -45 * DEGREES}}; g->proj.three_d = true; }
    if ((k == StepKind::Add || k == StepKind::Remove) && g->sel == Sel::Object) st.objects.push_back(g->sel_obj);
    int at = insert_step_index();
    g->proj.steps.insert(g->proj.steps.begin() + at, st);
    g->sel = Sel::Step;
    g->sel_step = at;
    mark_edited();
}

static void delete_selection() {
    if (g->sel == Sel::Object) {
        g->proj.remove_object(g->sel_obj);
        g->sel = Sel::Scene;
    } else if (g->sel == Sel::Step && g->sel_step >= 0 && g->sel_step < (int)g->proj.steps.size()) {
        g->proj.steps.erase(g->proj.steps.begin() + g->sel_step);
        g->sel = Sel::Scene;
    } else if (g->sel == Sel::Anim && g->sel_step >= 0 && g->sel_step < (int)g->proj.steps.size()) {
        auto& st = g->proj.steps[g->sel_step];
        if (g->sel_anim >= 0 && g->sel_anim < (int)st.anims.size()) st.anims.erase(st.anims.begin() + g->sel_anim);
        if (st.anims.empty()) { g->proj.steps.erase(g->proj.steps.begin() + g->sel_step); g->sel = Sel::Scene; }
        else g->sel = Sel::Step;
    } else return;
    mark_edited();
}

static void start_python_render() {
    fs::path dir = fs::absolute(g->settings.output_dir);
    fs::create_directories(dir);
    fs::path py = dir / (g->proj.scene_name + ".py");
    std::ofstream(py) << g->proj.to_python();
    std::string cmd = shell_quote(g->settings.python) + " -m manim -q" + g->settings.manim_quality + " " +
                      shell_quote(py.string()) + " " + g->proj.scene_name + " --media_dir " + shell_quote((dir / "manim").string());
    g->job.start("Render with Python Manim", cmd);
    g->show_log = true;
}

static void start_native_render(bool fast = false) {
    Project copy = g->proj;
    Settings s = g->settings;
    std::string out = g->video_path;
    if (fast) {  // next to the exact render, so that the two can be compared: scene.mp4 -> scene_fast.mp4
        fs::path f(out);
        out = (f.parent_path() / (f.stem().string() + "_fast" + f.extension().string())).string();
    }
    g->job.start_fn(fast ? "Fast render with C++ engine" : "Render with C++ engine", [copy, s, out, fast](BackgroundJob& job) {
        if (fast) job.append("Fast render: the timeline is played once. Not always pixel-exact; use Render MP4 for the final video.\n");
        job.append("Rendering " + std::to_string(copy.pixel_width) + "x" + std::to_string(copy.pixel_height) + " @ " +
                   std::to_string(copy.fps) + " fps -> " + out + "\n");
        job.append("Encoder: " + pick_video_encoder(s, copy.pixel_width, copy.pixel_height) + ", frame threads: " +
                   std::to_string(s.threads > 0 ? s.threads : (int)std::max(1u, std::thread::hardware_concurrency())) + "\n");
        auto t0 = std::chrono::steady_clock::now();
        std::string err;
        bool ok = export_video(copy, out, s, [&job](double p) { job.set_progress(p); return !job.cancelled(); }, &err, fast);
        double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        job.append(ok ? "Done in " + std::to_string(secs) + " s\n" : "Failed: " + err + "\n");
        return ok ? 0 : 1;
    });
    g->show_log = true;
}

static void start_sync(bool upgrade) {
    std::string script = (fs::path(tools_dir()) / "sync_manim.py").string();
    std::string out = find_data_file("manim_api.json");
    std::string cmd = shell_quote(g->settings.python) + " " + shell_quote(script) + " --out " + shell_quote(out) +
                      (upgrade ? " --upgrade" : "");
    g->job.start(upgrade ? "Upgrade Manim and sync API" : "Sync Manim API", cmd);
    g->after = App::After::ReloadApi;
    g->show_log = true;
}

// File > Manimize: scene.py -> scene_manimized.py and scene_value_updater.py (tools/manimize.py). They are there already: asks.
static void request_open(const std::string& path, const std::string& scene = "");
static bool manimize_ask = false;
static std::string manimize_path;
static void start_manimize(const std::string& path, bool force) {
    std::error_code ec;
    manimize_path = path;
    if (!force && fs::exists(manimized_name(path), ec)) { manimize_ask = true; return; }
    Settings s = g->settings;
    g->job.start_fn("Manimize " + fs::path(path).filename().string(), [path, force, s](BackgroundJob& job) {
        job.append("Running the script once with Python ...\n");
        auto r = manimize_script(path, force, s, [&job](const std::string& line) { job.append(line + "\n"); }, [&job](double p) { job.set_progress(p); });
        return r == Manimized::Done || r == Manimized::Nothing ? 0 : 1;
    });
    g->show_log = true;
}
static void manimize_popup() {
    if (manimize_ask) { ImGui::OpenPopup("Manimized already"); manimize_ask = false; }
    if (!ImGui::BeginPopupModal("Manimized already", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;
    ImGui::Text("%s is there already.", fs::path(manimized_name(manimize_path)).filename().string().c_str());
    ImGui::TextUnformatted("For new numbers run the value updater next to it: it leaves your changes in the scene alone.\n"
                           "Writing both files again replaces those changes.");
    if (ImGui::Button("Open it")) { std::string made = manimized_name(manimize_path); ImGui::CloseCurrentPopup(); request_open(made); }
    ImGui::SameLine();
    if (ImGui::Button("Write both again")) { ImGui::CloseCurrentPopup(); start_manimize(manimize_path, true); }
    ImGui::SameLine();
    if (ImGui::Button("Cancel")) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
}

// ======================================================================== panels
static void library_panel() {
    ImGui::SetNextItemWidth(-FLT_MIN);
    ImGui::InputTextWithHint("##filter", "Search Manim classes...", &g->lib_filter);
    ImGui::Checkbox("Show Python-only classes", &g->lib_python);
    help_marker("Green = implemented natively in C++ (live preview).\nOrange = from your installed Manim; previewed "
                "as a placeholder and rendered with Python Manim.");
    std::string f = g->lib_filter;
    for (auto& c : f) c = (char)std::tolower((unsigned char)c);
    auto match = [&](const std::string& n) {
        if (f.empty()) return true;
        std::string l = n;
        for (auto& c : l) c = (char)std::tolower((unsigned char)c);
        return l.find(f) != std::string::npos;
    };
    auto& reg = Registry::get();
    if (ImGui::BeginTabBar("libtabs")) {
        if (ImGui::BeginTabItem("Mobjects")) {
            ImGui::BeginChild("mobs");
            for (auto& cat : reg.mobject_categories()) {
                std::vector<const MobjectDef*> items;
                for (auto& m : reg.mobjects())
                    if (m.category == cat && (m.native || g->lib_python) && match(m.name)) items.push_back(&m);
                if (items.empty()) continue;
                ImGuiTreeNodeFlags fl = (!f.empty() || items[0]->native) ? ImGuiTreeNodeFlags_DefaultOpen : 0;
                if (ImGui::TreeNodeEx(cat.c_str(), fl)) {
                    for (auto* m : items) {
                        ImGui::PushStyleColor(ImGuiCol_Text, m->native ? kNativeColor : kPythonColor);
                        if (ImGui::Selectable(m->name.c_str())) add_object(m->name);
                        ImGui::PopStyleColor();
                        if (ImGui::BeginItemTooltip()) {
                            ImGui::PushTextWrapPos(ImGui::GetFontSize() * 28);
                            ImGui::Text("%s  (%s)", m->name.c_str(), m->native ? "native C++" : "Python Manim");
                            if (!m->doc.empty()) ImGui::TextDisabled("%s", m->doc.c_str());
                            ImGui::Text("Click to add to the scene");
                            ImGui::PopTextWrapPos();
                            ImGui::EndTooltip();
                        }
                    }
                    ImGui::TreePop();
                }
            }
            ImGui::EndChild();
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Animations")) {
            ImGui::BeginChild("anims");
            for (auto& cat : reg.animation_categories()) {
                std::vector<const AnimationDef*> items;
                for (auto& a : reg.animations())
                    if (a.category == cat && (a.native || g->lib_python) && match(a.name)) items.push_back(&a);
                if (items.empty()) continue;
                ImGuiTreeNodeFlags fl = (!f.empty() || items[0]->native) ? ImGuiTreeNodeFlags_DefaultOpen : 0;
                if (ImGui::TreeNodeEx(cat.c_str(), fl)) {
                    for (auto* a : items) {
                        ImGui::PushStyleColor(ImGuiCol_Text, a->native ? kNativeColor : kPythonColor);
                        if (ImGui::Selectable(a->name.c_str())) add_animation(a->name);
                        ImGui::PopStyleColor();
                        if (ImGui::BeginItemTooltip()) {
                            ImGui::PushTextWrapPos(ImGui::GetFontSize() * 28);
                            ImGui::Text("%s  (%s)", a->name.c_str(), a->native ? "native C++" : "Python Manim");
                            if (!a->doc.empty()) ImGui::TextDisabled("%s", a->doc.c_str());
                            ImGui::Text("Click: add to the selected play step,\nor as a new step, on the selected object");
                            ImGui::PopTextWrapPos();
                            ImGui::EndTooltip();
                        }
                    }
                    ImGui::TreePop();
                }
            }
            ImGui::EndChild();
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }
}

static void objects_panel() {
    ImGui::TextDisabled("Scene objects");
    ImGui::SameLine(ImGui::GetContentRegionAvail().x - 40);
    ImGui::TextDisabled("start");
    help_marker("'start' = visible from the beginning (self.add before the first step)");
    int move_from = -1, move_to = -1;
    for (int i = 0; i < (int)g->proj.objects.size(); ++i) {
        auto& o = g->proj.objects[i];
        ImGui::PushID(i);
        auto* d = Registry::get().mobject(o.type);
        bool visible = std::find(g->info.visible.begin(), g->info.visible.end(), o.id) != g->info.visible.end();
        ImGui::PushStyleColor(ImGuiCol_Text, d && d->native ? (visible ? ImVec4(1, 1, 1, 1) : ImVec4(0.6f, 0.6f, 0.6f, 1)) : kPythonColor);
        std::string label = o.id + "  ";
        if (ImGui::Selectable(label.c_str(), g->sel == Sel::Object && g->sel_obj == o.id, ImGuiSelectableFlags_AllowOverlap,
                              ImVec2(ImGui::GetContentRegionAvail().x - 30, 0))) {
            g->sel = Sel::Object;
            g->sel_obj = o.id;
        }
        ImGui::PopStyleColor();
        if (ImGui::BeginDragDropSource()) {
            ImGui::SetDragDropPayload("OBJ_ROW", &i, sizeof(int));
            ImGui::Text("%s", o.id.c_str());
            ImGui::EndDragDropSource();
        }
        if (ImGui::BeginDragDropTarget()) {
            if (auto* pl = ImGui::AcceptDragDropPayload("OBJ_ROW")) { move_from = *(int*)pl->Data; move_to = i; }
            ImGui::EndDragDropTarget();
        }
        ImGui::SameLine(ImGui::GetContentRegionAvail().x + ImGui::GetCursorPosX() - 140);
        ImGui::TextDisabled("%s", o.type.c_str());
        ImGui::SameLine(ImGui::GetWindowContentRegionMax().x - 22);
        if (ImGui::Checkbox("##start", &o.add_at_start)) mark_edited();
        ImGui::PopID();
    }
    if (move_from >= 0 && move_from != move_to) {
        auto o = g->proj.objects[move_from];
        g->proj.objects.erase(g->proj.objects.begin() + move_from);
        g->proj.objects.insert(g->proj.objects.begin() + move_to, o);
        mark_edited();
    }
    if (g->proj.objects.empty()) ImGui::TextWrapped("Add objects from the library above.");
}

static void inspector_object() {
    auto* o = g->proj.object(g->sel_obj);
    if (!o) { g->sel = Sel::Scene; return; }
    auto* d = Registry::get().mobject(o->type);
    ImGui::PushStyleColor(ImGuiCol_Text, d && d->native ? kNativeColor : kPythonColor);
    ImGui::Text("%s", o->type.c_str());
    ImGui::PopStyleColor();
    ImGui::SameLine();
    ImGui::TextDisabled(d && d->native ? "native C++" : "rendered by Python Manim");
    if (d && !d->doc.empty()) { ImGui::PushTextWrapPos(); ImGui::TextDisabled("%s", d->doc.c_str()); ImGui::PopTextWrapPos(); }

    std::string id = o->id;
    ImGui::SetNextItemWidth(-FLT_MIN);
    if (ImGui::InputText("##id", &id, ImGuiInputTextFlags_EnterReturnsTrue)) {
        if (is_valid_identifier(id) && !g->proj.object(id)) {
            g->proj.rename_object(o->id, id);
            g->sel_obj = id;
            mark_edited();
            return;
        }
        set_status("Invalid or duplicate name: " + id);
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Variable name (press Enter to rename)");
    if (ImGui::Checkbox("Visible from start (self.add)", &o->add_at_start)) mark_edited();

    // quick animations
    ImGui::SeparatorText("Animate");
    for (const char* a : {"Create", "Write", "FadeIn", "FadeOut", "Indicate", "animate.shift", "Rotate", "Transform"}) {
        if (ImGui::SmallButton(a)) add_animation(a, o->id);
        ImGui::SameLine();
        if (ImGui::GetContentRegionAvail().x < 90) ImGui::NewLine();
    }
    ImGui::NewLine();
    if (!d) { ImGui::TextColored({1, 0.4f, 0.4f, 1}, "Unknown type"); return; }
    ImGui::SeparatorText("Parameters");
    std::vector<std::string> common = common_mobject_param_names();
    std::vector<ParamDef> own, style, place;
    for (auto& p : d->params) {
        bool is_common = std::find(common.begin(), common.end(), p.name) != common.end();
        if (!is_common) own.push_back(p);
        else if (p.post || p.name == "extra_kwargs") place.push_back(p);
        else style.push_back(p);
    }
    s_guide_owner = o->type;
    s_guide_subject = o->id;
    if (params_table(own, o->params, "own")) mark_edited();
    if (!style.empty() && ImGui::CollapsingHeader("Style", ImGuiTreeNodeFlags_DefaultOpen))
        if (params_table(style, o->params, "style")) mark_edited();
    if (ImGui::CollapsingHeader("Placement", ImGuiTreeNodeFlags_DefaultOpen))
        if (params_table(place, o->params, "place")) mark_edited();
    if (d->native) ImGui::TextDisabled("Tip: drag the object in the preview to move it. An object placed by method calls\n(next_to, to_edge...) gets a shift() at the end; always_redraw objects follow their function.");
    {   // what it is connected to: click a name to go there
        update_links();
        const std::string me = g->sel_obj;
        std::set<std::string> reads = g->links.count(me) ? g->links[me] : std::set<std::string>{}, direct, all = followers_of(me, &direct);
        std::string go;
        auto row = [&](const char* title, const std::set<std::string>& names, ImVec4 colour) {
            if (names.empty()) return;
            ImGui::TextColored(colour, "%s", title);
            int n = 0;
            for (auto& name : names) {
                if (n++ % 3) ImGui::SameLine();
                if (ImGui::SmallButton((name + "##link" + title).c_str())) go = name;
            }
        };
        if (!reads.empty() || !all.empty()) ImGui::SeparatorText("Connections");
        row("Follows (moves when these move):", reads, ImVec4(0.80f, 0.55f, 1.0f, 1.0f));
        row("Followed by (these move with it):", all, ImVec4(0.30f, 0.90f, 0.55f, 1.0f));
        if (!go.empty()) { g->sel = Sel::Object; g->sel_obj = go; }
    }

    // ---- method calls: .shift(...).to_corner(...) applied in order after the fields above
    if (ImGui::CollapsingHeader("Method calls", ImGuiTreeNodeFlags_DefaultOpen)) {
        auto& reg = Registry::get();
        int remove = -1, move_from = -1, move_to = -1;
        for (int i = 0; i < (int)o->methods.size(); ++i) {
            auto& call = o->methods[i];
            auto* md = reg.method(call.name);
            ImGui::PushID(i);
            bool open = ImGui::TreeNodeEx("##m", ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_AllowOverlap, ".%s()", call.name.c_str());
            if (md && ImGui::IsItemHovered()) ImGui::SetTooltip("%s", md->doc.c_str());
            ImGui::SameLine(ImGui::GetContentRegionAvail().x - 70);
            if (ImGui::SmallButton("up") && i > 0) { move_from = i; move_to = i - 1; }
            ImGui::SameLine();
            if (ImGui::SmallButton("dn") && i + 1 < (int)o->methods.size()) { move_from = i; move_to = i + 1; }
            ImGui::SameLine();
            if (ImGui::SmallButton("x")) remove = i;
            if (open) {
                s_guide_owner = call.name;
                if (md) { if (params_table(md->params, call.params, "mp")) mark_edited(); }
                else ImGui::TextColored(kPythonColor, "not available in the C++ engine");
                ImGui::TreePop();
            }
            ImGui::PopID();
        }
        if (remove >= 0) { o->methods.erase(o->methods.begin() + remove); mark_edited(); }
        if (move_from >= 0) { std::swap(o->methods[move_from], o->methods[move_to]); mark_edited(); }
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (ImGui::BeginCombo("##addmethod", "+ add a method call...")) {
            for (auto& m : reg.methods()) {
                if (ImGui::Selectable(m.name.c_str())) {
                    o->methods.push_back({m.name, reg.default_params(m.params)});
                    mark_edited();
                }
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", m.doc.c_str());
            }
            ImGui::EndCombo();
        }
    }
}

static void inspector_anim() {
    if (g->sel_step < 0 || g->sel_step >= (int)g->proj.steps.size()) { g->sel = Sel::Scene; return; }
    auto& st = g->proj.steps[g->sel_step];
    if (g->sel_anim < 0 || g->sel_anim >= (int)st.anims.size()) { g->sel = Sel::Step; return; }
    auto& a = st.anims[g->sel_anim];
    auto* d = Registry::get().animation(a.type);
    ImGui::PushStyleColor(ImGuiCol_Text, d && d->native ? kNativeColor : kPythonColor);
    ImGui::Text("%s", a.type.c_str());
    ImGui::PopStyleColor();
    ImGui::SameLine();
    ImGui::TextDisabled("in step %d", g->sel_step + 1);
    if (ImGui::SmallButton("<- step settings")) g->sel = Sel::Step;
    if (!d) { ImGui::TextColored({1, 0.4f, 0.4f, 1}, "Unknown animation type"); return; }
    if (!d->doc.empty()) { ImGui::PushTextWrapPos(); ImGui::TextDisabled("%s", d->doc.c_str()); ImGui::PopTextWrapPos(); }
    if (!d->native) ImGui::TextColored(kPythonColor, "Python-only: the preview just waits; use Render > Python Manim.");
    ImGui::SeparatorText("Parameters");
    s_guide_owner = a.type;
    s_guide_subject = a.params.is_object() && a.params.contains("mobject") && a.params["mobject"].is_string() ? a.params["mobject"].get<std::string>() : "";
    if (params_table(d->params, a.params)) mark_edited();
}

static void step_objects_editor(Step& st) {
    ImGui::Text("Objects:");
    for (auto& id : object_ids()) {
        bool in = std::find(st.objects.begin(), st.objects.end(), id) != st.objects.end();
        if (ImGui::Checkbox(id.c_str(), &in)) {
            if (in) st.objects.push_back(id);
            else st.objects.erase(std::remove(st.objects.begin(), st.objects.end(), id), st.objects.end());
            mark_edited();
        }
    }
}

// One project setting, shown in the scene settings and in every camera step. It is a ManimCpp option that Manim does not have.
static void near_clip_option() {
    ImGui::Separator();
    if (ImGui::Checkbox("Near-plane clipping (ManimCpp only)", &g->proj.near_clip)) mark_edited();
    help_marker("Cuts lines and shapes where they reach the camera, so they do not disappear when the camera comes close "
                "or when they pass behind it.\n\nThis is NOT how Manim works: Manim does not clip at the camera. In Manim "
                "(and here with this option off) a line that reaches the camera is thrown far out of the picture and is lost. "
                "A Python Manim render of this scene will look like it does with the option off.\n\nNo effect with "
                "SpecialThreeDScene (exponential projection: nothing goes behind the camera).");
    if (g->proj.near_clip)
        ImGui::TextColored({1, 0.8f, 0.3f, 1}, g->proj.special_3d ? "No effect in a SpecialThreeDScene." : "Differs from Manim: Manim does not clip.");
}

static void inspector_step() {
    if (g->sel_step < 0 || g->sel_step >= (int)g->proj.steps.size()) { g->sel = Sel::Scene; return; }
    auto& st = g->proj.steps[g->sel_step];
    ImGui::Text("Step %d: self.%s(...)", g->sel_step + 1, step_kind_name(st.kind));
    ImGui::SetNextItemWidth(-FLT_MIN);
    if (ImGui::InputTextWithHint("##label", "Label / comment", &st.label)) mark_edited();
    switch (st.kind) {
        case StepKind::Play: {
            bool auto_rt = st.run_time <= 0;
            if (ImGui::Checkbox("Automatic run_time", &auto_rt)) { st.run_time = auto_rt ? -1 : 1.0; mark_edited(); }
            if (!auto_rt) {
                if (seconds_field("run_time", &st.run_time, 0.001)) mark_edited();
                help_marker("Drag, or right click to type a number. There is no upper limit.");
            }
            if (number_field("LaggedStart lag", &st.lag_ratio, 0, 1)) { st.lag_ratio = std::max(0.0, st.lag_ratio); mark_edited(); }
            help_marker("0 = all animations play together. > 0 wraps them in LaggedStart(..., lag_ratio)");
            ImGui::SeparatorText("Animations");
            int del = -1;
            for (int i = 0; i < (int)st.anims.size(); ++i) {
                ImGui::PushID(i);
                auto& a = st.anims[i];
                std::string target = a.params.value("mobject", json("")).is_string() ? a.params.value("mobject", "") : "";
                if (target.empty() && a.params.contains("vmobject") && a.params["vmobject"].is_string()) target = a.params["vmobject"];
                if (target.empty() && a.params.contains("mobjects") && a.params["mobjects"].is_array() && !a.params["mobjects"].empty())
                    target = a.params["mobjects"][0].get<std::string>();
                if (ImGui::Selectable((a.type + "(" + target + ")").c_str(), false, ImGuiSelectableFlags_AllowOverlap,
                                      ImVec2(ImGui::GetContentRegionAvail().x - 30, 0))) {
                    g->sel = Sel::Anim;
                    g->sel_anim = i;
                }
                ImGui::SameLine();
                if (ImGui::SmallButton("x")) del = i;
                ImGui::PopID();
            }
            if (del >= 0) { st.anims.erase(st.anims.begin() + del); mark_edited(); }
            ImGui::TextDisabled("Add animations from the library (Animations tab).");
            break;
        }
        case StepKind::Wait: {
            if (seconds_field("duration", &st.duration)) mark_edited();
            help_marker("Drag, or right click to type a number. There is no upper limit.");
            break;
        }
        case StepKind::Add: case StepKind::Remove: step_objects_editor(st); break;
        case StepKind::Camera: {
            auto& methods = camera_methods();
            if (ImGui::BeginCombo("method", st.method.c_str())) {
                for (auto& m : methods)
                    if (ImGui::Selectable(m.c_str(), m == st.method)) { st.method = m; mark_edited(); }
                ImGui::EndCombo();
            }
            auto number = [&](const char* key, const char* label, double fallback, float lo, float hi, bool degrees) {
                bool on = st.params.contains(key) && st.params[key].is_number();
                ImGui::PushID(key);
                if (ImGui::Checkbox("##on", &on)) { if (on) st.params[key] = fallback; else st.params.erase(key); mark_edited(); }
                ImGui::SameLine();
                ImGui::BeginDisabled(!on);
                double v = (on ? st.params[key].get<double>() : fallback) / (degrees ? DEGREES : 1.0);
                if (number_field(label, &v, lo, hi, degrees ? "%.2f deg" : "%.3f") && on) { st.params[key] = v * (degrees ? DEGREES : 1.0); mark_edited(); }
                ImGui::EndDisabled();
                ImGui::PopID();
            };
            if (st.method == "set_camera_orientation" || st.method == "move_camera") {
                // Named angles: phi is measured from the z axis, theta around it (Manim's default is phi 0, theta -90)
                struct View { const char* name; double phi, theta; };
                static const View views[] = {
                    {"Flat (2D default)", 0, -90},  {"Three-quarter", 70, -45},    {"Three-quarter, right", 70, -135},
                    {"Manim docs (75 / 30)", 75, 30}, {"Isometric", 54.7356, -45}, {"Bird's eye", 30, -60},
                    {"Low angle", 85, -60},         {"Front (from -y)", 90, -90},  {"Back (from +y)", 90, 90},
                    {"Right side (from +x)", 90, 0}, {"Left side (from -x)", 90, 180}, {"Top, x to the right", 0, -90},
                    {"Top, turned 90", 0, 0},
                };
                auto get = [&](const char* k, double fallback) { return st.params.contains(k) && st.params[k].is_number() ? st.params[k].get<double>() / DEGREES : fallback; };
                const char* current = "Custom";
                for (auto& v : views)
                    if (std::abs(get("phi", 1e9) - v.phi) < 0.01 && std::abs(get("theta", 1e9) - v.theta) < 0.01) { current = v.name; break; }
                if (ImGui::BeginCombo("view", current)) {
                    for (auto& v : views)
                        if (ImGui::Selectable(v.name, current == v.name)) {
                            st.params["phi"] = v.phi * DEGREES; st.params["theta"] = v.theta * DEGREES;
                            mark_edited();
                        }
                    ImGui::EndCombo();
                }
                number("phi", "phi", 70 * DEGREES, 0, 180, true);
                number("theta", "theta", -45 * DEGREES, -360, 360, true);
                number("gamma", "gamma", 0, -180, 180, true);
                number("zoom", "zoom", 1, 0.1f, 5, false);
                number("focal_distance", "focal_distance", 20, 1, 100, false);
                {
                    bool on = st.params.contains("frame_center") && st.params["frame_center"].is_array() && st.params["frame_center"].size() >= 3;
                    if (ImGui::Checkbox("##fc", &on)) { if (on) st.params["frame_center"] = {0.0, 0.0, 0.0}; else st.params.erase("frame_center"); mark_edited(); }
                    ImGui::SameLine();
                    ImGui::BeginDisabled(!on);
                    double c[3] = {0, 0, 0};
                    if (on) for (int i = 0; i < 3; i++) c[i] = st.params["frame_center"][i].is_number() ? st.params["frame_center"][i].get<double>() : 0.0;
                    if (number3_field("frame_center", c, 0.05f) && on) { st.params["frame_center"] = {c[0], c[1], c[2]}; mark_edited(); }
                    ImGui::EndDisabled();
                }
                if (st.method == "move_camera") {
                    double rt = st.run_time > 0 ? st.run_time : 1.0;
                    if (seconds_field("run_time", &rt, 0.001)) { st.run_time = rt; mark_edited(); }
                }
            } else if (st.method.find("ambient") != std::string::npos || st.method.find("3dillusion") != std::string::npos) {
                if (st.method.compare(0, 5, "begin") == 0)
                    number("rate", "rate (rad/s)", st.method.find("ambient") != std::string::npos ? 0.02 : 1.0, -3, 3, false);
                if (st.method.find("ambient") != std::string::npos) {
                    std::string about = st.params.value("about", "theta");
                    if (ImGui::BeginCombo("about", about.c_str())) {
                        for (auto a : {"theta", "phi", "gamma"})
                            if (ImGui::Selectable(a, about == a)) { st.params["about"] = a; mark_edited(); }
                        ImGui::EndCombo();
                    }
                }
            } else step_objects_editor(st);
            if (!g->proj.three_d) ImGui::TextDisabled("Needs a ThreeDScene (scene settings).");
            else near_clip_option();
            break;
        }
        case StepKind::Call: {
            ImGui::TextDisabled("Method calls on an object, at this point of the timeline (takes no time).");
            std::string target = st.objects.empty() ? "" : st.objects[0];
            if (ImGui::BeginCombo("object", target.c_str())) {
                for (auto& id : object_ids())
                    if (ImGui::Selectable(id.c_str(), id == target)) { st.objects = {id}; mark_edited(); }
                ImGui::EndCombo();
            }
            if (ImGui::InputText("methods", &st.code)) mark_edited();
            ImGui::TextDisabled("e.g. shift(UP).set_color(RED)  or  add_updater(lambda m: m.next_to(dot, UP))");
            break;
        }
        case StepKind::Code: {
            ImGui::TextDisabled("Inserted verbatim into construct() (Python Manim only).");
            if (ImGui::InputTextMultiline("##code", &st.code, ImVec2(-FLT_MIN, ImGui::GetTextLineHeight() * 12))) mark_edited();
            if (seconds_field("preview gap", &st.duration)) mark_edited();
            break;
        }
    }
    ImGui::Separator();
    if (ImGui::Button("Move left") && g->sel_step > 0) {
        std::swap(g->proj.steps[g->sel_step], g->proj.steps[g->sel_step - 1]);
        g->sel_step--;
        mark_edited();
    }
    ImGui::SameLine();
    if (ImGui::Button("Move right") && g->sel_step + 1 < (int)g->proj.steps.size()) {
        std::swap(g->proj.steps[g->sel_step], g->proj.steps[g->sel_step + 1]);
        g->sel_step++;
        mark_edited();
    }
    ImGui::SameLine();
    if (ImGui::Button("Duplicate")) {
        g->proj.steps.insert(g->proj.steps.begin() + g->sel_step + 1, g->proj.steps[g->sel_step]);
        g->sel_step++;
        mark_edited();
    }
    ImGui::SameLine();
    if (ImGui::Button("Delete")) delete_selection();
}

static void inspector_scene() {
    ImGui::Text("Scene");
    std::string n = g->proj.scene_name;
    if (ImGui::InputText("Class name", &n) && is_valid_identifier(n)) { g->proj.scene_name = n; mark_edited(); }
    if (ImGui::Checkbox("ThreeDScene", &g->proj.three_d)) mark_edited();
    help_marker("A camera with an orientation (Camera steps): 3D mobjects are shaded and sorted by depth");
    if (g->proj.three_d) near_clip_option();
    json bg = g->proj.background;
    ImGui::Text("Background");
    ImGui::SameLine();
    if (color_editor("bg", bg)) { g->proj.background = bg.get<std::string>(); mark_edited(); }
    int wh[2] = {g->proj.pixel_width, g->proj.pixel_height};
    if (ImGui::InputInt2("Resolution", wh)) {
        g->proj.pixel_width = std::clamp(wh[0], 16, 7680);
        g->proj.pixel_height = std::clamp(wh[1], 16, 4320);
        mark_edited();
    }
    const char* presets[] = {"854x480", "1280x720", "1920x1080", "3840x2160", "1080x1920"};
    int pw[] = {854, 1280, 1920, 3840, 1080}, ph[] = {480, 720, 1080, 2160, 1920};
    for (int i = 0; i < 5; ++i) {
        if (ImGui::SmallButton(presets[i])) { g->proj.pixel_width = pw[i]; g->proj.pixel_height = ph[i]; mark_edited(); }
        ImGui::SameLine();
    }
    ImGui::NewLine();
    if (int_field("FPS", &g->proj.fps, 1, 120)) { g->proj.fps = std::clamp(g->proj.fps, 1, 1000); resolve_stop_conditions(g->proj); mark_edited(); }
    ImGui::Separator();
    ImGui::Checkbox("Auto-animate new objects", &g->auto_animate);
    help_marker("When you add an object, also add a Create/Write/FadeIn step for it.");
    ImGui::Separator();
    ImGui::Text("Duration: %.2f s, %zu objects, %zu steps", g->info.total, g->proj.objects.size(), g->proj.steps.size());
    if (g->info.python_only_objects || g->info.python_only_animations)
        ImGui::TextColored(kPythonColor, "%d object(s) and %d animation(s) need Python Manim to render.",
                           g->info.python_only_objects, g->info.python_only_animations);
    for (auto& w : g->info.warnings) copyable_text({1, 0.5f, 0.4f, 1}, w);
}

static void inspector_panel() {
    switch (g->sel) {
        case Sel::Object: inspector_object(); break;
        case Sel::Anim: inspector_anim(); break;
        case Sel::Step: inspector_step(); break;
        default: inspector_scene(); break;
    }
}

// ------------------------------------------------------------------ preview
static void upload_frame(const Frame* f = nullptr) {
    if (!f) f = g->frame.get();
    if (!f) return;
    g->tex_packed.reset();  // (render_preview sets it again after a cached frame)
    if (!g->tex) {
        glGenTextures(1, &g->tex);
        glBindTexture(GL_TEXTURE_2D, g->tex);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    }
    glBindTexture(GL_TEXTURE_2D, g->tex);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    int w = f->width(), h = f->height();
    if (w != g->tex_w || h != g->tex_h) {
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_BGRA, GL_UNSIGNED_BYTE, f->data());
        g->tex_w = w;
        g->tex_h = h;
    } else {
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_BGRA, GL_UNSIGNED_BYTE, f->data());
    }
}

// ------------------------------------------------------------------ playback cache
// Packed frame: a word below 2^31 is a run length followed by the pixel, a word with the top bit set is the number of
// single pixels that follow. A Manim frame is mostly background, so this is a few percent of the picture.
static std::shared_ptr<const std::vector<uint32_t>> pack_frame(const Frame& f) {
    // (20 ms of a 4K frame went here, as much as into drawing it: the pixels are read where they are, runs are compared eight
    // pixels at a time, and the words are written to a buffer the thread keeps)
    const size_t w = (size_t)f.width(), n = w * f.height();
    static thread_local std::vector<uint32_t> rows, buffer;
    const uint32_t* px = reinterpret_cast<const uint32_t*>(f.data());
    if ((size_t)f.stride() != w * 4 || (reinterpret_cast<uintptr_t>(f.data()) & 3)) {
        rows.resize(n);
        for (int y = 0; y < f.height(); ++y) std::memcpy(&rows[(size_t)y * w], f.data() + (size_t)y * f.stride(), w * 4);
        px = rows.data();
    }
    if (buffer.size() < n + n / 2 + 16) buffer.resize(n + n / 2 + 16);  // (at most a head for every four pixels)
    uint32_t* out = buffer.data();
    for (size_t i = 0; i < n;) {
        const uint32_t v = px[i];
        size_t r = i + 1;
        if (r < n && px[r] == v) {
            ++r;
            const uint64_t two = v | (uint64_t)v << 32;
            while (r + 8 <= n) {
                uint64_t q[4];
                std::memcpy(q, px + r, 32);
                if ((q[0] ^ two) | (q[1] ^ two) | (q[2] ^ two) | (q[3] ^ two)) break;
                r += 8;
            }
            while (r < n && px[r] == v) ++r;
        }
        if (r - i >= 3) { *out++ = (uint32_t)(r - i); *out++ = v; i = r; continue; }
        size_t e = i;  // single pixels up to the next run of three
        for (;;) {
            if (e + 2 >= n) { e = n; break; }
            if (px[e + 1] != px[e + 2]) e += 2;  // no run starts at e or at e + 1
            else if (px[e] == px[e + 1]) break;
            else ++e;
        }
        *out++ = 0x80000000u | (uint32_t)(e - i);
        std::memcpy(out, px + i, (e - i) * 4);
        out += e - i;
        i = e;
    }
    return std::make_shared<std::vector<uint32_t>>(buffer.data(), out);
}
static void unpack_frame(const std::vector<uint32_t>& v, Frame& f) {
    const size_t w = (size_t)f.width(), n = w * f.height();
    const bool direct = (size_t)f.stride() == w * 4 && !(reinterpret_cast<uintptr_t>(f.mutable_data()) & 3);
    std::vector<uint32_t> rows;
    if (!direct) rows.resize(n);
    uint32_t* px = direct ? reinterpret_cast<uint32_t*>(f.mutable_data()) : rows.data();
    size_t at = 0;
    for (size_t i = 0; i < v.size() && at < n;) {
        uint32_t head = v[i++];
        if (head & 0x80000000u) {
            size_t len = std::min<size_t>(head & 0x7fffffffu, std::min(n - at, v.size() - i));
            std::memcpy(px + at, &v[i], len * 4);
            i += len; at += len;
        } else if (i < v.size()) {
            size_t len = std::min<size_t>(head, n - at);
            std::fill_n(px + at, len, v[i++]);
            at += len;
        }
    }
    if (at < n) std::fill_n(px + at, n - at, 0u);
    if (!direct) {
        uint8_t* d = f.mutable_data();
        for (int y = 0; y < f.height(); ++y) std::memcpy(d + (size_t)y * f.stride(), &rows[(size_t)y * w], w * 4);
    }
    f.mark_dirty();
}
// Bytes of packed frames the cache may hold: a quarter of the machine's memory, 1.5 GB at least and 12 GB at most.
// (A fixed 1.5 GB ended a 4K 60 fps render of 13 s after 70%.)
unsigned long long physical_memory();
static const size_t kCacheLimit = (size_t)std::clamp<unsigned long long>(physical_memory() / 4, 1536ull << 20, 12288ull << 20);

// The rectangles of the objects of an evaluated scene on its picture (what `box_rect` of the preview gives, as fractions).
static std::shared_ptr<const FrameBoxes> frame_boxes(const Scene& s, const EvalInfo& info, const CameraConfig& cam) {
    auto out = std::make_shared<FrameBoxes>();
    out->visible = info.visible;
    Camera3D c3 = s.camera;
    Vec3 centre = c3.moving ? c3.moving_center : cam.frame_center;
    double vw = c3.moving && c3.moving_width > 0 ? c3.moving_width : cam.frame_width();
    double vh = c3.moving && c3.moving_height > 0 ? c3.moving_height : cam.frame_height;
    for (auto& entry : info.objects) {
        auto& m = entry.second;
        if (!m || m->has_points() + m->submobjects.size() == 0) continue;
        Vec3 lo, hi;
        m->bounding_box(lo, hi);
        ObjBox b{entry.first, 1e9f, 1e9f, -1e9f, -1e9f};
        auto add = [&](const Vec3& w) {
            float x = (float)((w.x - centre.x) / vw + 0.5), y = (float)(-(w.y - centre.y) / vh + 0.5);
            b.x0 = std::min(b.x0, x); b.y0 = std::min(b.y0, y); b.x1 = std::max(b.x1, x); b.y1 = std::max(b.y1, y);
        };
        if (!c3.on || m->fixed_in_frame || m->fixed_orientation) {
            Vec3 off = c3.on && !m->fixed_in_frame ? c3.project((lo + hi) * 0.5) - c3.frame_center - (lo + hi) * 0.5 : Vec3();
            add({lo.x + off.x, hi.y + off.y, 0});
            add({hi.x + off.x, lo.y + off.y, 0});
        } else {
            for (int k = 0; k < 8; ++k) add(c3.project({k & 1 ? hi.x : lo.x, k & 2 ? hi.y : lo.y, k & 4 ? hi.z : lo.z}) - c3.frame_center);
        }
        out->boxes.push_back(b);
    }
    return out;
}
static void cache_worker(PlayCache* c, std::shared_ptr<PlayJob> job) {
    EvalOptions opt;
    opt.traces = job->traces;
    Frame f(job->w, job->h);
    auto cam = job->proj.camera(job->w, job->h);
    for (;;) {
        int i = -1;
        {
            std::lock_guard<std::mutex> l(c->mu);
            if (job->stop || job->gen != c->gen) break;
            int n = (int)c->frames.size();
            for (int k = 0; k < n && i < 0; ++k) {  // from the playhead on, then the part before it
                int at = (job->start + k) % n;
                if (!c->frames[at] && !c->busy[at]) i = at;
            }
            if (i < 0) break;
            c->busy[i] = 1;
        }
        bool ok = true;
        std::shared_ptr<const FrameBoxes> boxes;
        try {
            EvalInfo info;
            Scene s = evaluate(job->proj, std::min(job->total, i / (double)job->fps), &info, opt);
            CameraConfig view = cam;
            view.view = s.camera;
            render_mobjects(f, s.mobjects, view);
            boxes = frame_boxes(s, info, cam);
        } catch (const std::exception&) { ok = false; }
        auto packed = pack_frame(f);
        std::lock_guard<std::mutex> l(c->mu);
        if (job->gen != c->gen || i >= (int)c->frames.size()) break;
        c->busy[i] = 0;
        if (!ok) { job->stop = true; break; }
        c->frames[i] = packed;
        if (i < (int)c->boxes.size()) c->boxes[i] = boxes;
        c->bytes += packed->size() * 4;
        if (c->bytes > kCacheLimit) { c->full = true; job->stop = true; break; }
    }
    --job->active;
}
// The fast render of the preview. The frames of the cache are at i / fps; a picture is for the frames from the one after the
// last picture to its own (steps need not start on a frame of that grid), and the scene at the end for the rest.
static void cache_fast_player(PlayCache* c, std::shared_ptr<PlayJob> job, int room) {
    struct Stop {};
    auto cam = job->proj.camera(job->w, job->h);
    int next = 0;
    LayerPlanner planner;
    auto put = [&](Scene& s, const EvalInfo& info, int end) {
        end = std::min(end, job->frames);
        if (end <= next) return;
        {   // frames kept from before an edit (the part of the timeline before the change): passed without planning, boxes or
            // a copy of the scene, so that the player reaches the change sooner (the plan only saves drawing work: the
            // picture is the same whatever frames the planner saw)
            std::lock_guard<std::mutex> l(c->mu);
            bool missing = job->gen != c->gen;
            for (int i = next; i < end && !missing && i < (int)c->frames.size(); ++i) missing = !c->frames[i];
            if (!missing) { next = end; job->reached = next; return; }
        }
        PlayJob::Picture pic;
        {
            CameraConfig view = cam;
            view.view = s.camera;
            pic.layers = planner.plan(s.mobjects, view);
        }
        pic.boxes = frame_boxes(s, info, cam);
        pic.scene = std::move(s);
        pic.first = next;
        pic.count = end - next;
        next = end;
        std::unique_lock<std::mutex> l(job->qmu);
        while (!job->stop && (int)job->queue.size() >= room) job->qcv.wait_for(l, std::chrono::milliseconds(50));
        if (job->stop) throw Stop();
        job->queue.push_back(std::move(pic));
        l.unlock();
        job->reached = next;
        job->qcv.notify_all();
    };
    try {
        EvalOptions opt;
        opt.each_picture = [&](double when, Scene& s, int repeat, const EvalInfo& now) {
            if (job->stop) throw Stop();
            put(s, now, (int)std::lround(when * job->fps) + repeat);
        };
        EvalInfo info;
        Scene last = evaluate(job->proj, 1e18, &info, opt);
        put(last, info, job->frames);
    } catch (Stop&) {
    } catch (const std::exception&) { job->stop = true; }
    { std::lock_guard<std::mutex> l(job->qmu); job->played = true; }
    job->reached = job->frames;
    job->qcv.notify_all();
    --job->active;
}
static void cache_fast_worker(PlayCache* c, std::shared_ptr<PlayJob> job) {
    Frame f(job->w, job->h);
    auto cam = job->proj.camera(job->w, job->h);
    for (;;) {
        PlayJob::Picture pic;
        {
            std::unique_lock<std::mutex> l(job->qmu);
            while (!job->stop && job->queue.empty() && !job->played) job->qcv.wait_for(l, std::chrono::milliseconds(50));
            if (job->stop || job->queue.empty()) break;
            pic = std::move(job->queue.front());
            job->queue.pop_front();
        }
        job->qcv.notify_all();
        {   // frames that are still there from before an edit stay
            std::lock_guard<std::mutex> l(c->mu);
            if (job->gen != c->gen) break;
            bool missing = false;
            for (int i = pic.first; i < pic.first + pic.count && i < (int)c->frames.size(); ++i) missing |= !c->frames[i];
            if (!missing) continue;
        }
        bool ok = true;
        try {
            CameraConfig view = cam;
            view.view = pic.scene.camera;
            job->layers.draw(f, pic.scene.mobjects, view, pic.layers);
        } catch (const std::exception&) { ok = false; }
        auto packed = pack_frame(f);
        std::lock_guard<std::mutex> l(c->mu);
        if (job->gen != c->gen) break;
        if (!ok) { job->stop = true; break; }
        bool stored = false;
        for (int i = pic.first; i < pic.first + pic.count && i < (int)c->frames.size(); ++i) {
            if (c->frames[i]) continue;
            c->frames[i] = packed;
            if (i < (int)c->boxes.size()) c->boxes[i] = pic.boxes;
            stored = true;
        }
        if (stored) c->bytes += packed->size() * 4;
        if (c->bytes > kCacheLimit) { c->full = true; job->stop = true; break; }
    }
    --job->active;
}

static bool cache_running() { auto& c = g->cache; return c.job && !c.job->stop && c.job->active > 0; }
static void cache_reap(bool all) {  // joins the threads that are done (all: waits for every one of them)
    auto& c = g->cache;
    for (size_t i = 0; i < c.threads.size();) {
        if (all || c.threads[i].second->active == 0) {
            if (c.threads[i].first.joinable()) c.threads[i].first.join();
            c.threads.erase(c.threads.begin() + i);
        } else ++i;
    }
}
static void cache_stop() {
    auto& c = g->cache;
    if (c.job) c.job->stop = true;
    c.restart_at = 0;
}
static int cache_frame_index(double t) {
    int n = (int)g->cache.frames.size();
    return n ? std::clamp((int)std::floor(t * std::max(1, g->cache.fps) + 1e-6), 0, n - 1) : -1;
}

// The object ids that `text` mentions (as whole words).
static void ids_in(const std::string& text, const std::set<std::string>& ids, std::set<std::string>& out) {
    for (size_t i = 0; i < text.size();) {
        if (!(std::isalpha((unsigned char)text[i]) || text[i] == '_')) { ++i; continue; }
        size_t e = i;
        while (e < text.size() && (std::isalnum((unsigned char)text[e]) || text[e] == '_')) ++e;
        std::string word = text.substr(i, e - i);
        if (ids.count(word)) out.insert(word);
        i = e;
    }
}
// The first frame that a change to the objects can show in, when the first `same_steps` steps are as they were (INT_MAX: none
// of those). The changed objects and everything that follows them (whatever mentions them in its parameters or method
// calls, and the members of a group, any number of links away) count as changed; they show from the first step that mentions one
// of them, or from the start when one of them is added before the first step or is a camera frame. Errs on the early side.
static int cache_first_frame(const json& old_rest, const json& rest, const json& steps, size_t same_steps, int fps) {
    if (!old_rest.is_object() || !old_rest.contains("objects") || !rest.contains("objects")) return 0;
    {
        json a = old_rest, b = rest;
        a.erase("objects");
        b.erase("objects");
        if (a != b) return 0;  // a scene setting
    }
    const json &oo = old_rest["objects"], &no = rest["objects"];
    std::map<std::string, const json*> was, is;
    std::set<std::string> ids, changed;
    for (auto& o : oo) { std::string id = o.value("id", ""); was[id] = &o; ids.insert(id); }
    for (auto& o : no) { std::string id = o.value("id", ""); is[id] = &o; ids.insert(id); }
    for (auto& id : ids)
        if (!was.count(id) || !is.count(id) || *was[id] != *is[id]) changed.insert(id);
    {   // another order (what is drawn on top) changes any frame
        std::vector<std::string> a, b;
        for (auto& o : oo) if (!changed.count(o.value("id", ""))) a.push_back(o.value("id", ""));
        for (auto& o : no) if (!changed.count(o.value("id", ""))) b.push_back(o.value("id", ""));
        if (a != b) return 0;
    }
    if (changed.empty()) return INT_MAX;
    std::map<std::string, std::set<std::string>> near;  // id -> the objects that change with it
    for (auto* objects : {&oo, &no})
        for (auto& o : *objects) {
            std::string id = o.value("id", ""), type = o.value("type", "");
            std::set<std::string> found;
            if (o.contains("params")) ids_in(o["params"].dump(), ids, found);
            if (o.contains("methods")) ids_in(o["methods"].dump(), ids, found);
            bool group = type.find("Group") != std::string::npos || type == "VDict";  // what is done to a group is done to its members
            for (auto& other : found) if (other != id) { near[other].insert(id); if (group) near[id].insert(other); }
        }
    std::vector<std::string> todo(changed.begin(), changed.end());
    while (!todo.empty()) {
        std::string at = todo.back();
        todo.pop_back();
        for (auto& other : near[at]) if (changed.insert(other).second) todo.push_back(other);
    }
    for (auto& id : changed)
        for (auto* entry : {was.count(id) ? was[id] : nullptr, is.count(id) ? is[id] : nullptr}) {
            if (!entry) continue;
            std::string type = entry->value("type", "");
            if (entry->value("add_at_start", false) || type == "CameraFrame" || type == "ZoomedCameraFrame" || type == "ZoomedDisplay") return 0;
        }
    for (size_t k = 0; k < same_steps && k < steps.size() && k < g->info.step_start.size(); ++k) {
        std::set<std::string> found;
        ids_in(steps[k].dump(), changed, found);
        if (!found.empty()) return std::max(0, (int)std::floor(g->info.step_start[k] * fps - 1e-6));
    }
    return INT_MAX;
}

// Compares the project with what the cached frames were rendered from and drops the frames that are out of date: all of
// them when a scene setting or the size of the preview changed, the frames from a step on when that step changed, the
// frames from where an object (or something linked with it) first shows when the object changed. Needs g->info of the current project. A render that was running starts again shortly.
// The size of the preview alone drops nothing: rendered frames stay and are shown scaled (full screen, a resized window),
// until the user renders again, which is `take_size`.
// The size the frames are rendered at: the scene's resolution, whatever size the picture has in the window.
static void cache_target(int& w, int& h) {
    w = std::max(16, g->proj.pixel_width);
    h = std::max(16, g->proj.pixel_height);
}
static void cache_sync(bool take_size = false) {
    auto& c = g->cache;
    if (!g->frame) return;
    int w = 0, h = 0, fps = std::max(1, g->proj.fps);
    cache_target(w, h);
    (void)take_size;  // (the size is the scene's, never the window's)
    json rest = g->proj.to_json();
    json steps = rest.contains("steps") ? rest["steps"] : json::array();
    rest.erase("steps");
    int n = (int)std::floor(g->info.total * fps + 1e-6) + 1;
    int from = INT_MAX;
    if (w != c.w || h != c.h || fps != c.fps) from = 0;
    else {
        size_t k = 0;
        while (k < steps.size() && k < c.key_steps.size() && steps[k] == c.key_steps[k]) ++k;
        if (k < steps.size() || k < c.key_steps.size()) {
            double t = k < g->info.step_start.size() ? g->info.step_start[k] : g->info.total;
            from = std::max(0, (int)std::floor(t * fps - 1e-6));
        }
        if (rest != c.key_rest) from = std::min(from, cache_first_frame(c.key_rest, rest, steps, k, fps));
        if (std::getenv("MANIMCPP_CACHE_DEBUG")) fprintf(stderr, "cache_sync: same steps %d of %d, from %d, n %d (was %d)\n", (int)k, (int)steps.size(), from, n, (int)c.frames.size());
    }
    if (from == INT_MAX && n == (int)c.frames.size()) return;
    bool was_running = cache_running() || c.restart_at > 0;
    {
        std::lock_guard<std::mutex> l(c.mu);
        ++c.gen;
        if (c.job) c.job->stop = true;
        c.frames.resize(n);
        c.boxes.resize(n);
        c.busy.assign(n, 0);
        size_t bytes = 0;
        std::set<const void*> counted;  // a picture that stands still is one buffer for many frames: counted once, as the workers do
        for (int i = 0; i < n; ++i) {
            if (i >= from) { c.frames[i].reset(); c.boxes[i].reset(); }
            else if (c.frames[i] && counted.insert(c.frames[i].get()).second) bytes += c.frames[i]->size() * 4;
        }
        c.bytes = bytes;
        c.full = false;
    }
    c.w = w; c.h = h; c.fps = fps;
    c.key_rest = std::move(rest);
    c.key_steps = std::move(steps);
    // the mini player and "Keep rendered" always render what is missing
    c.restart_at = was_running || g->player || c.keep ? ImGui::GetTime() + 0.4 : 0;
}

// `take_size`: at the size the preview has now (a click on Render); otherwise at the size the frames there are have.
static void cache_start(bool take_size = false) {
    auto& c = g->cache;
    if (!g->frame) return;
    cache_stop();
    cache_sync(take_size);
    cache_reap(false);
    c.used = true;
    auto job = std::make_shared<PlayJob>();
    job->proj = g->proj;
    job->w = c.w; job->h = c.h; job->fps = c.fps;
    job->total = g->info.total;
    job->start = std::max(0, cache_frame_index(g->time));
    int threads = g->settings.threads > 0 ? g->settings.threads : std::max(1, (int)std::thread::hardware_concurrency() - 1);  // one core stays for the editor
    {
        std::lock_guard<std::mutex> l(c.mu);
        job->gen = ++c.gen;
        std::fill(c.busy.begin(), c.busy.end(), 0);
        c.full = false;
        c.job = job;
    }
    job->fast = c.fast;
    if (job->fast) {
        { std::lock_guard<std::mutex> l(c.mu); job->frames = (int)c.frames.size(); }
        int workers = std::max(1, threads - 1);
        job->active = workers + 1;
        c.threads.emplace_back(std::thread(cache_fast_player, &c, job, workers * 2), job);
        for (int i = 0; i < workers; ++i) c.threads.emplace_back(std::thread(cache_fast_worker, &c, job), job);
        return;
    }
    job->active = threads;
    for (int i = 0; i < threads; ++i) c.threads.emplace_back(std::thread(cache_worker, &c, job), job);
}
// How far the render that runs is, for its percentage: a fast render plays the timeline from the start also after an edit
// late in it, so its percentage starts at 0 and counts the frames the player is past that are there (kept or drawn now);
// it would otherwise stand at the share of the frames that were kept until the player reaches the change. An exact render
// draws only what is missing: the frames there are.
static std::pair<int, int> cache_pass_progress() {
    auto& c = g->cache;
    std::lock_guard<std::mutex> l(c.mu);
    const int n = (int)c.frames.size();
    const bool fast_pass = c.fast && (c.restart_at > 0 || (c.job && c.job->fast && !c.job->stop));
    const int upto = !fast_pass ? n : c.restart_at > 0 ? 0 : std::min(n, c.job->reached.load());
    int done = 0;
    for (int i = 0; i < upto; ++i) done += c.frames[i] != nullptr;
    return {done, n};
}
// Rendered frames and their number.
static std::pair<int, int> cache_progress() {
    auto& c = g->cache;
    std::lock_guard<std::mutex> l(c.mu);
    int done = 0;
    for (auto& f : c.frames) done += f != nullptr;
    return {done, (int)c.frames.size()};
}
// While the frames are being rendered, playing must not run into the ones that are not there yet: the preview would have to
// evaluate them itself, next to the render threads that use every core, and the editor would stand still.
// It stops some frames in front of them (`kCacheMargin`), so that the last frame shown is not the last one there is.
static const int kCacheMargin = 1;
static bool cache_waits(double t) {
    auto& c = g->cache;
    if (g->editor_view || !(cache_running() || c.restart_at > 0)) return false;
    std::lock_guard<std::mutex> l(c.mu);
    int i = cache_frame_index(t), n = (int)c.frames.size();
    for (int k = i; k >= 0 && k < n && k <= i + kCacheMargin; ++k)
        if (!c.frames[k]) return true;
    return false;
}
static void cache_tick() {
    auto& c = g->cache;
    if (c.restart_at > 0 && ImGui::GetTime() >= c.restart_at && !ImGui::IsAnyItemActive()) cache_start();
    if (!c.threads.empty()) cache_reap(false);
}

// The part of the scene the picture shows, for the overlay and the mouse; returns the camera to render with.
static auto preview_view(const Scene& s, int w, int h) {
    auto cam = g->proj.camera(w, h);
    cam.view = s.camera;
    g->view_center = s.camera.moving ? s.camera.moving_center : cam.frame_center;
    g->view_w = s.camera.moving && s.camera.moving_width > 0 ? s.camera.moving_width : cam.frame_width();
    g->view_h = s.camera.moving && s.camera.moving_height > 0 ? s.camera.moving_height : cam.frame_height;
    g->cam3 = s.camera;
    return cam;
}
// Evaluates the scene at the current time without drawing it: the picture is a rendered frame, this is what is in it.
static void preview_scene() {
    if (!g->frame) return;
    EvalOptions opt;
    opt.show_all = g->editor_view;
    Scene s = evaluate(g->proj, g->time, &g->info, opt);
    preview_view(s, g->frame->width(), g->frame->height());
    g->info_stale = false;
}
// The mouse holds a control that moves the time (the ruler, the time slider, the curve of a value tracker). They are drawn
// after the preview, which therefore sees the hold of the frame before; it is over in the very frame the button is let go.
static void hold_time() { g->scrub_frame = ImGui::GetFrameCount(); }
static bool scrubbing() { return g->scrub_frame >= ImGui::GetFrameCount() - 1 && ImGui::IsMouseDown(ImGuiMouseButton_Left); }
static void render_preview(int w, int h) {
    w = std::max(w, 16);
    h = std::max(h, 16);
    g->resizing = false;
    if (!g->frame || g->frame->width() != w || g->frame->height() != h) {
        // A new size (the window is resized, full screen is switched): the picture there is stays, stretched, and the new one
        // is rendered once the size has stopped changing. Rendering at every size in between is what makes a resize stutter.
        if (g->frame && g->tex) {
            double now = ImGui::GetTime();
            if (g->resize_w != w || g->resize_h != h) { g->resize_w = w; g->resize_h = h; g->resize_at = now; }
            if (now - g->resize_at < 0.06) { g->resizing = true; return; }
        }
        g->frame = std::make_unique<Frame>(w, h);
        g->dirty_render = true;
    }
    // A rendered frame is the picture whenever there is one for this time, playing or paused. Paused in the editor, the
    // scene behind it is evaluated as well (`preview_scene`: where the objects are, for the outlines and the clicks) but not
    // drawn again. Not in the mini player (a video), and not while frames are still being rendered: the render threads have
    // every core, and evaluating next to them is the freeze at a pause; a click on the picture evaluates it then. Not while
    // the time is being dragged either: `info_stale` stays set, and the scene is evaluated once when the button is let go.
    bool busy = cache_running() || g->cache.restart_at > 0;
    bool scene_too = !g->playing && !g->player && !busy && !scrubbing();
    if (!g->dirty_render && g->last_rendered_time == g->time) {
        if (g->shown_cached && g->info_stale && scene_too) preview_scene();
        return;
    }
    if (!g->dirty_render && !g->editor_view && g->cache.w > 0 && g->cache.h > 0) {
        std::shared_ptr<const std::vector<uint32_t>> packed;
        {
            std::lock_guard<std::mutex> l(g->cache.mu);
            int i = cache_frame_index(g->time);
            if (i >= 0) packed = g->cache.frames[i];
            g->shown_boxes = i >= 0 && i < (int)g->cache.boxes.size() ? g->cache.boxes[i] : nullptr;
        }
        if (packed) {
            if (packed != g->tex_packed) {  // (a picture that stands still is the same buffer at every time: it is there already)
                // at the size it was rendered in, which need not be the preview's: the picture is drawn scaled
                if (!g->cache_frame || g->cache_frame->width() != g->cache.w || g->cache_frame->height() != g->cache.h)
                    g->cache_frame = std::make_unique<Frame>(g->cache.w, g->cache.h);
                unpack_frame(*packed, *g->cache_frame);
                upload_frame(g->cache_frame.get());
                g->tex_packed = packed;
            }
            g->last_rendered_time = g->time;
            g->shown_cached = true;
            g->info_stale = true;
            if (scene_too) preview_scene();
            return;
        }
    }
    g->shown_cached = false;
    g->shown_boxes.reset();
    g->info_stale = false;
    EvalOptions opt;
    opt.show_all = g->editor_view;
    Scene s = evaluate(g->proj, g->time, &g->info, opt);
    auto cam = preview_view(s, w, h);
    render_mobjects(*g->frame, s.mobjects, cam);
    upload_frame();
    bool check = g->dirty_render && (g->cache.used || !g->cache.frames.empty());
    if (g->dirty_render) ++g->revision;
    g->dirty_render = false;
    g->last_rendered_time = g->time;
    if (check) cache_sync();  // an edit: the frames it changes are not rendered any more
}

// A long lambda, one argument per line (and back): only for reading and editing, the project keeps one line.
static std::string unfold_function(const std::string& text) {
    std::string out;
    int depth = 0;
    for (size_t i = 0; i < text.size(); ++i) {
        char ch = text[i];
        if (ch == '"' || ch == '\'') {
            size_t end = text.find(ch, i + 1);
            end = end == std::string::npos ? text.size() - 1 : end;
            out += text.substr(i, end - i + 1);
            i = end;
            continue;
        }
        if (ch == '(' || ch == '[' || ch == '{') ++depth;
        else if (ch == ')' || ch == ']' || ch == '}') --depth;
        out += ch;
        if (ch == ',' && depth >= 1 && depth <= 2 && text.size() > 90) {
            out += "\n" + std::string((size_t)depth * 4, ' ');
            while (i + 1 < text.size() && text[i + 1] == ' ') ++i;
        }
    }
    return out;
}
static std::string fold_function(const std::string& text) {
    std::string out;
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '\r') continue;
        if (text[i] != '\n') { out += text[i]; continue; }
        while (i + 1 < text.size() && (text[i + 1] == ' ' || text[i + 1] == '\t')) ++i;
        if (!out.empty() && out.back() != ' ' && out.back() != '(' && out.back() != '[') out += ' ';
    }
    return out;
}
static std::string* function_slot() {  // where the function that is being edited lives now, or nullptr when it is gone
    auto* o = g->proj.object(g->fn_obj);
    if (!o) return nullptr;
    if (g->fn_where == 0) return o->params.contains("func") && o->params["func"].is_string() ? o->params["func"].get_ptr<std::string*>() : nullptr;
    if (g->fn_where == 1) {
        if (g->fn_index < 0 || g->fn_index >= (int)o->methods.size()) return nullptr;
        auto& ps = o->methods[(size_t)g->fn_index].params;
        return ps.contains("update_function") && ps["update_function"].is_string() ? ps["update_function"].get_ptr<std::string*>() : nullptr;
    }
    if (g->fn_index < 0 || g->fn_index >= (int)g->proj.steps.size()) return nullptr;
    return &g->proj.steps[(size_t)g->fn_index].code;
}
static void open_function(const std::string& id, int where, int index, const std::string& title) {
    g->fn_obj = id; g->fn_where = where; g->fn_index = index; g->fn_title = title;
    auto* slot = function_slot();
    g->fn_text = slot ? unfold_function(*slot) : "";
    g->fn_open = slot != nullptr;
}
static void function_window() {
    if (!g->fn_open) return;
    ImGui::SetNextWindowSize(ImVec2(820, 360), ImGuiCond_FirstUseEver);
    if (ImGui::Begin("Edit function", &g->fn_open)) {
        ImGui::TextDisabled("%s", g->fn_title.c_str());
        float buttons = ImGui::GetFrameHeightWithSpacing() * 2.4f;
        ImGui::InputTextMultiline("##fn", &g->fn_text, ImVec2(-FLT_MIN, std::max(60.f, ImGui::GetContentRegionAvail().y - buttons)),
                                  ImGuiInputTextFlags_AllowTabInput);
        auto apply = [] {
            if (auto* slot = function_slot()) { *slot = fold_function(g->fn_text); mark_edited(); }
            else g->fn_open = false;
        };
        if (ImGui::Button("Apply")) apply();
        ImGui::SameLine();
        if (ImGui::Button("Apply and close")) { apply(); g->fn_open = false; }
        ImGui::SameLine();
        if (ImGui::Button("Cancel")) g->fn_open = false;
        ImGui::TextDisabled("Evaluated at every frame. It may read the scene: tracker.get_value(), dot.get_center(), ax.c2p(x, y) ...");
    }
    ImGui::End();
}

// The objects a group holds: VGroup(a, b), group.add(c) as a method call or as a call before the first play.
static std::vector<std::string> group_members(const std::string& id) {
    std::vector<std::string> out;
    auto* o = g->proj.object(id);
    if (!o) return out;
    auto take = [&](const json& v) {
        if (v.is_array()) for (auto& x : v) if (x.is_string() && g->proj.object(x.get<std::string>())) out.push_back(x.get<std::string>());
    };
    if (o->params.contains("mobjects")) take(o->params["mobjects"]);
    for (auto& c : o->methods)
        if (c.name == "add") for (auto& [k, v] : c.params.items()) take(v);
    for (auto& st : g->proj.steps) {
        if (st.kind != StepKind::Call || st.objects.empty() || st.objects[0] != id || st.code.rfind("add(", 0) != 0) continue;
        size_t close = st.code.find(')');
        std::string name;
        for (char ch : st.code.substr(4, close == std::string::npos ? std::string::npos : close - 4) + ",") {
            if (ch == ',') { if (g->proj.object(name)) out.push_back(name); name.clear(); }
            else if (ch != ' ' && ch != '*') name += ch;
        }
    }
    return out;
}
static std::string parent_group(const std::string& id) {
    for (auto& o : g->proj.objects) {
        if (o.id == id) continue;
        for (auto& m : group_members(o.id)) if (m == id) return o.id;
    }
    return "";
}

// Finds the step that moves g->motion_obj and the object's box before and after it.
static void compute_motion() {
    double began = ImGui::GetTime();
    g->motion_valid = false;
    g->motion_step = -1;
    g->motion_seen_step = g->info.current_step;
    auto& I = g->info;
    std::vector<size_t> order;
    for (size_t k = 0; k < I.step_start.size() && k < I.step_duration.size(); ++k)
        if (I.step_duration[k] > 0 && I.step_start[k] + I.step_duration[k] > g->time + 1e-9) order.push_back(k);
    for (size_t k = std::min(I.step_start.size(), I.step_duration.size()); k-- > 0;)
        if (I.step_duration[k] > 0 && I.step_start[k] + I.step_duration[k] <= g->time + 1e-9) order.push_back(k);
    EvalOptions opt;
    opt.show_all = g->editor_view;
    int tried = 0;
    for (size_t k : order) {
        if (k >= g->proj.steps.size() || g->proj.steps[k].kind != StepKind::Play) continue;
        if (++tried > 16) break;
        EvalInfo e0, e1;
        evaluate(g->proj, I.step_start[k], &e0, opt);
        evaluate(g->proj, I.step_start[k] + I.step_duration[k], &e1, opt);
        auto a = e0.objects.find(g->motion_obj), b = e1.objects.find(g->motion_obj);
        if (a == e0.objects.end() || b == e1.objects.end()) continue;
        Vec3 lo0, hi0, lo1, hi1;
        a->second->bounding_box(lo0, hi0);
        b->second->bounding_box(lo1, hi1);
        if ((lo0 - lo1).norm() + (hi0 - hi1).norm() < 1e-3) continue;
        g->motion_lo0 = lo0; g->motion_hi0 = hi0; g->motion_lo1 = lo1; g->motion_hi1 = hi1;
        g->motion_step = (int)k;
        g->motion_valid = true;
        break;
    }
    g->motion_note = g->motion_valid ? "" : "No step moves this object.";
    g->motion_cost = ImGui::GetTime() - began;
}

static Vec3 screen_to_world(ImVec2 p, ImVec2 img_pos, ImVec2 img_size) {
    return {g->view_center.x + ((p.x - img_pos.x) / img_size.x - 0.5) * g->view_w,
            g->view_center.y - ((p.y - img_pos.y) / img_size.y - 0.5) * g->view_h, 0};
}

// The time, with what is rendered for playing along its lower edge.
static void time_slider(float width) {
    double t = g->time, t_end = std::max(0.01, g->info.total);
    ImGui::SetNextItemWidth(width);
    if (number_field("##time", &t, 0, t_end, "%.2f s")) { g->time = std::clamp(t, 0.0, t_end); g->playing = false; }
    if (ImGui::IsItemActive()) hold_time();
    if (g->cache.used) {  // as above the timeline: what is rendered for playing is green, the rest red (along the lower edge)
        std::vector<char> have;
        {
            std::lock_guard<std::mutex> l(g->cache.mu);
            have.reserve(g->cache.frames.size());
            for (auto& f : g->cache.frames) have.push_back(f != nullptr);
        }
        ImVec2 r0 = ImGui::GetItemRectMin(), r1 = ImGui::GetItemRectMax();
        float grab = ImGui::GetStyle().GrabMinSize, x_lo = r0.x + 2 + grab * 0.5f, x_hi = r1.x - 2 - grab * 0.5f;  // where the slider's handle goes
        double fps = std::max(1, g->cache.fps);
        auto tx = [&](double when) { return x_lo + (float)std::clamp(when / t_end, 0.0, 1.0) * (x_hi - x_lo); };
        auto* bar = ImGui::GetWindowDrawList();
        float y1 = r1.y - 1, y0 = y1 - 3;
        if (!have.empty() && x_hi > x_lo) {
            bar->AddRectFilled(ImVec2(x_lo, y0), ImVec2(x_hi, y1), col(190, 50, 45));
            for (size_t a = 0; a < have.size();) {
                size_t b = a;
                while (b < have.size() && have[b] == have[a]) ++b;
                if (have[a]) {
                    float x0 = a == 0 ? x_lo : tx(a / fps), x1 = b == have.size() ? x_hi : tx(b / fps);
                    bar->AddRectFilled(ImVec2(x0, y0), ImVec2(std::max(x1, x0 + 1), y1), col(60, 200, 90));
                }
                a = b;
            }
        }
    }
}

static void preview_panel() {
    ImVec2 avail = ImGui::GetContentRegionAvail();
    float bar_h = ImGui::GetFrameHeightWithSpacing() * (g->bar_three_rows ? 3.2f : 2.2f);
    if (g->player) bar_h = ImGui::GetFrameHeight() + ImGui::GetFrameHeightWithSpacing() + ImGui::GetStyle().WindowPadding.y * 2;  // the buttons, the time below them
    ImVec2 area(avail.x, std::max(50.f, avail.y - (g->fullscreen || g->player ? 0 : bar_h)));  // full screen, mini player: the bar lies over the picture
    g->player_area = area;
    double aspect = g->proj.pixel_width / (double)g->proj.pixel_height;
    ImVec2 size = area;
    if (size.x / size.y > aspect) size.x = (float)(size.y * aspect);
    else size.y = (float)(size.x / aspect);
    float scale = ImGui::GetIO().DisplayFramebufferScale.x;
    render_preview((int)(size.x * scale), (int)(size.y * scale));

    ImVec2 cur = ImGui::GetCursorScreenPos();
    ImVec2 img_pos(cur.x + (area.x - size.x) / 2, cur.y + (area.y - size.y) / 2);
    ImGui::SetCursorScreenPos(img_pos);
    if (g->tex) ImGui::Image((ImTextureID)(intptr_t)g->tex, size);
    else ImGui::Dummy(size);

    // selection outline + click to select + drag to move
    ImDrawList* dl = ImGui::GetWindowDrawList();
    // `flat_to_screen`: a point of the picture plane; `world_to_screen`: a point of the scene, seen through the 3D camera
    // when there is one (the renderer takes the camera's frame centre away twice, like Manim)
    auto flat_to_screen = [&](const Vec3& w) {
        return ImVec2(img_pos.x + (float)(((w.x - g->view_center.x) / g->view_w + 0.5) * size.x),
                      img_pos.y + (float)((-(w.y - g->view_center.y) / g->view_h + 0.5) * size.y));
    };
    auto world_to_screen = [&](const Vec3& w) { return flat_to_screen(g->cam3.on ? g->cam3.project(w) - g->cam3.frame_center : w); };
    // The rectangle around a box of the scene, on the screen. In a 3D scene it is the outline of the projected box; a
    // mobject that is fixed in the frame is not projected, one with a fixed orientation is only moved to where its centre is seen.
    auto box_rect = [&](const VMobject* m, const Vec3& lo, const Vec3& hi, double pad, ImVec2& a, ImVec2& b) {
        if (!g->cam3.on || (m && (m->fixed_in_frame || m->fixed_orientation))) {
            Vec3 off = g->cam3.on && m && !m->fixed_in_frame ? g->cam3.project((lo + hi) * 0.5) - g->cam3.frame_center - (lo + hi) * 0.5 : Vec3();
            a = flat_to_screen({lo.x - pad + off.x, hi.y + pad + off.y, 0});
            b = flat_to_screen({hi.x + pad + off.x, lo.y - pad + off.y, 0});
            return;
        }
        a = ImVec2(1e9f, 1e9f);
        b = ImVec2(-1e9f, -1e9f);
        for (int k = 0; k < 8; ++k) {
            ImVec2 q = world_to_screen({k & 1 ? hi.x + pad : lo.x - pad, k & 2 ? hi.y + pad : lo.y - pad, k & 4 ? hi.z + pad : lo.z - pad});
            a.x = std::min(a.x, q.x); a.y = std::min(a.y, q.y);
            b.x = std::max(b.x, q.x); b.y = std::max(b.y, q.y);
        }
    };
    // Draws that box. Through a 3D camera it is drawn as it lies in space: the four edges of a flat box (a 2D mobject, seen
    // at the camera's angle), the twelve edges of one that has depth.
    auto draw_box = [&](const VMobject* m, const Vec3& lo, const Vec3& hi, double pad, ImU32 colour, float thick) {
        if (!g->cam3.on || (m && (m->fixed_in_frame || m->fixed_orientation))) {
            ImVec2 a, b;
            box_rect(m, lo, hi, pad, a, b);
            dl->AddRect(a, b, colour, 0, 0, thick);
            return;
        }
        Vec3 size3 = hi - lo;
        bool flat[3] = {size3.x < 1e-6, size3.y < 1e-6, size3.z < 1e-6};
        auto corner = [&](int k) {
            return world_to_screen({flat[0] ? lo.x : (k & 1 ? hi.x + pad : lo.x - pad), flat[1] ? lo.y : (k & 2 ? hi.y + pad : lo.y - pad),
                                    flat[2] ? lo.z : (k & 4 ? hi.z + pad : lo.z - pad)});
        };
        for (int k = 0; k < 8; ++k)
            for (int axis = 0; axis < 3; ++axis) {
                if (k & (1 << axis) || flat[axis]) continue;  // each edge once, from its low end; none along a flat direction
                bool twice = false;  // a flat direction gives every edge two times
                for (int other = 0; other < 3; ++other) if (other != axis && flat[other] && (k & (1 << other))) twice = true;
                if (!twice) dl->AddLine(corner(k), corner(k | (1 << axis)), colour, thick);
            }
    };
    auto mob_of = [&](const std::string& id) -> const VMobject* {
        auto it = g->info.objects.find(id);
        return it == g->info.objects.end() ? nullptr : it->second.get();
    };
    if (g->sel == Sel::Object && !g->info_stale) {
        auto it = g->info.objects.find(g->sel_obj);
        if (it != g->info.objects.end() && it->second->has_points() + it->second->submobjects.size() > 0) {
            Vec3 lo, hi;
            it->second->bounding_box(lo, hi);
            draw_box(it->second.get(), lo, hi, 0, col(255, 220, 80, 180), 1.5f);
        }
    }
    if (g->show_links && g->sel == Sel::Object && !g->info_stale) {  // green: moves when the selected object moves; purple: what it follows
        update_links();
        auto box = [&](const std::string& id, Vec3& lo, Vec3& hi) {
            auto it = g->info.objects.find(id);
            if (it == g->info.objects.end() || !it->second || it->second->has_points() + it->second->submobjects.size() == 0) return false;
            it->second->bounding_box(lo, hi);
            return hi.x - lo.x > 1e-6 || hi.y - lo.y > 1e-6;
        };
        Vec3 lo, hi, slo, shi;
        bool has_sel = box(g->sel_obj, slo, shi);  // a ValueTracker has no place: outlines and names only, no lines
        ImVec2 sc = world_to_screen((slo + shi) * 0.5);
        std::string unseen;  // what the selection follows but cannot be outlined (trackers)
        auto mark = [&](const std::string& id, ImU32 colour, ImU32 faint, bool strong, double pad) {
            ImVec2 a, b;
            box_rect(mob_of(id), lo, hi, pad, a, b);
            draw_box(mob_of(id), lo, hi, pad, strong ? colour : faint, strong ? 1.5f : 1.0f);
            if (!strong) return;
            dl->AddText(ImGui::GetFont(), ImGui::GetFontSize() * 0.75f, ImVec2(a.x + 2, a.y - ImGui::GetFontSize() * 0.8f), colour, id.c_str());
            if (has_sel) dl->AddLine(sc, world_to_screen((lo + hi) * 0.5), faint, 1.0f);
        };
        std::set<std::string> direct, all = followers_of(g->sel_obj, &direct);
        for (auto& id : all)
            if (box(id, lo, hi)) mark(id, col(70, 230, 140, 230), col(70, 230, 140, 110), direct.count(id) > 0, 0);
        bool follows = false;
        if (g->links.count(g->sel_obj))
            for (auto& id : g->links[g->sel_obj]) {
                follows = true;
                if (box(id, lo, hi)) mark(id, col(205, 140, 255, 230), col(205, 140, 255, 110), true, 0.04);
                else unseen += (unseen.empty() ? "" : ", ") + id;
            }
        if (!all.empty() || follows) {
            ImVec2 at(img_pos.x + 8, img_pos.y + size.y - ImGui::GetFontSize() * 2 - 10);
            std::string up = "purple: what " + g->sel_obj + " follows" + (unseen.empty() ? "" : " (not drawn: " + unseen + ")");
            if (!all.empty()) dl->AddText(at, col(70, 230, 140, 255), ("green: moves when " + g->sel_obj + " changes").c_str());
            if (follows) dl->AddText(ImVec2(at.x, at.y + ImGui::GetFontSize() + 2), col(205, 140, 255, 255), up.c_str());
        }
    }
    // A rendered frame whose scene was not evaluated (playing, the mini player): the rectangles that were kept with the frame.
    // The selection stays outlined while the video goes on, and a click finds its object, at no cost.
    const FrameBoxes* fb = g->info_stale && g->shown_cached ? g->shown_boxes.get() : nullptr;
    auto fast_rect = [&](const std::string& id, ImVec2& a, ImVec2& b) {
        const ObjBox* x = fb ? fb->find(id) : nullptr;
        if (!x) return false;
        a = ImVec2(img_pos.x + x->x0 * size.x, img_pos.y + x->y0 * size.y);
        b = ImVec2(img_pos.x + x->x1 * size.x, img_pos.y + x->y1 * size.y);
        return true;
    };
    if (fb && g->sel == Sel::Object) {
        ImVec2 a, b;
        if (fast_rect(g->sel_obj, a, b)) dl->AddRect(a, b, col(255, 220, 80, 180), 0, 0, 1.5f);
        if (g->show_links) {
            update_links();
            auto mark = [&](const std::string& id, ImU32 colour, float pad) {
                if (!fast_rect(id, a, b)) return;
                dl->AddRect(ImVec2(a.x - pad, a.y - pad), ImVec2(b.x + pad, b.y + pad), colour, 0, 0, 1.5f);
                dl->AddText(ImGui::GetFont(), ImGui::GetFontSize() * 0.75f, ImVec2(a.x + 2, a.y - ImGui::GetFontSize() * 0.8f), colour, id.c_str());
            };
            std::set<std::string> direct, all = followers_of(g->sel_obj, &direct);
            for (auto& id : all) if (direct.count(id)) mark(id, col(70, 230, 140, 230), 0);
            if (g->links.count(g->sel_obj)) for (auto& id : g->links[g->sel_obj]) mark(id, col(205, 140, 255, 230), 3);
        }
    }
    if (g->show_guide && g->guide_frame >= ImGui::GetFrameCount() - 1) {  // what a point / direction parameter is measured from
        const std::string &name = g->guide_name, &owner = g->guide_owner;
        const ImU32 white = col(255, 255, 255, 230), faint = col(255, 255, 255, 80), hot = col(255, 170, 60, 255), purple = col(205, 140, 255, 255);
        float fs = ImGui::GetFontSize();
        auto fmt = [](double x) { char b[32]; std::snprintf(b, sizeof b, "%.3g", std::fabs(x) < 5e-7 ? 0.0 : x); return std::string(b); };
        auto vec_text = [&](const Vec3& v) { return "(" + fmt(v.x) + ", " + fmt(v.y) + ", " + fmt(v.z) + ")"; };
        auto arrow = [&](ImVec2 a, ImVec2 b, ImU32 c) {
            dl->AddLine(a, b, c, 2.0f);
            float dx = b.x - a.x, dy = b.y - a.y, len = std::sqrt(dx * dx + dy * dy);
            if (len < 4) return;
            dx /= len; dy /= len;
            dl->AddTriangleFilled(b, ImVec2(b.x - 10 * dx + 5 * dy, b.y - 10 * dy - 5 * dx), ImVec2(b.x - 10 * dx - 5 * dy, b.y - 10 * dy + 5 * dx), c);
        };
        auto dashed = [&](ImVec2 a, ImVec2 b, ImU32 c) {
            float dx = b.x - a.x, dy = b.y - a.y, len = std::sqrt(dx * dx + dy * dy);
            for (float t = 0; t < len; t += 10) {
                float e = std::min(t + 6, len);
                dl->AddLine(ImVec2(a.x + dx * t / len, a.y + dy * t / len), ImVec2(a.x + dx * e / len, a.y + dy * e / len), c, 1.5f);
            }
        };
        auto box = [&](const std::string& id, Vec3& lo, Vec3& hi) {
            auto it = g->info.objects.find(id);
            if (id.empty() || it == g->info.objects.end() || !it->second || it->second->has_points() + it->second->submobjects.size() == 0) return false;
            it->second->bounding_box(lo, hi);
            return true;
        };
        dl->PushClipRect(img_pos, ImVec2(img_pos.x + size.x, img_pos.y + size.y), true);
        // the scene's axes: ORIGIN is the centre of the scene, one tick is one unit
        double left = g->view_center.x - g->view_w / 2, right = left + g->view_w, bottom = g->view_center.y - g->view_h / 2, top = bottom + g->view_h;
        dl->AddLine(world_to_screen({left, 0, 0}), world_to_screen({right, 0, 0}), faint, 1.0f);
        dl->AddLine(world_to_screen({0, bottom, 0}), world_to_screen({0, top, 0}), faint, 1.0f);
        bool numbers = g->view_w <= 32;
        for (double x = std::ceil(left); x <= right && g->view_w < 200; ++x) {
            ImVec2 at = world_to_screen({x, 0, 0});
            dl->AddLine(ImVec2(at.x, at.y - 3), ImVec2(at.x, at.y + 3), faint, 1.0f);
            if (numbers && x != 0) dl->AddText(ImGui::GetFont(), fs * 0.7f, ImVec2(at.x - 4, at.y + 4), faint, fmt(x).c_str());
        }
        for (double y = std::ceil(bottom); y <= top && g->view_h < 200; ++y) {
            ImVec2 at = world_to_screen({0, y, 0});
            dl->AddLine(ImVec2(at.x - 3, at.y), ImVec2(at.x + 3, at.y), faint, 1.0f);
            if (numbers && y != 0) dl->AddText(ImGui::GetFont(), fs * 0.7f, ImVec2(at.x + 6, at.y - fs * 0.35f), faint, fmt(y).c_str());
        }
        ImVec2 o0 = world_to_screen(ORIGIN);
        dl->AddCircle(o0, 5, white, 0, 1.5f);
        dl->AddText(ImGui::GetFont(), fs * 0.8f, ImVec2(o0.x + 7, o0.y + 5), white, "ORIGIN (0, 0, 0)");
        dl->AddText(ImGui::GetFont(), fs * 0.8f, ImVec2(img_pos.x + size.x - fs * 5.5f, world_to_screen({0, 0, 0}).y - fs * 1.1f), faint, "RIGHT = +x");
        dl->AddText(ImGui::GetFont(), fs * 0.8f, ImVec2(o0.x + 7, img_pos.y + 4), faint, "UP = +y");

        Vec3 val, lo, hi, slo, shi;
        bool has_val = g->guide_value.is_array() && g->guide_value.size() >= 2;
        if (has_val)
            for (size_t i = 0; i < 3 && i < g->guide_value.size(); ++i) {
                if (!g->guide_value[i].is_number()) { has_val = false; break; }
                (i == 0 ? val.x : i == 1 ? val.y : val.z) = g->guide_value[i].get<double>();
            }
        bool has_subject = box(g->guide_subject, slo, shi);
        Vec3 sc = (slo + shi) * 0.5;
        std::string ref = g->guide_value.is_string() ? g->guide_value.get<std::string>() : g->guide_ref;
        bool has_ref = box(ref, lo, hi);
        std::vector<std::string> text;
        static const std::set<std::string> own_edge = {"aligned_edge", "about_edge"}, frame_edge = {"edge", "corner"};
        static const std::set<std::string> points = {"position", "point", "start", "end", "arc_center", "about_point", "point_or_mobject",
                                                     "mobject_or_point", "focus_point", "center", "start_point", "end_point", "vertex"};
        if (g->guide_value.is_string() && !ref.empty()) {  // move_to(other), next_to(other, ...)
            text.push_back(owner + "(" + name + " = " + ref + "): placed relative to the object " + ref + " (purple), wherever that is.");
            text.push_back("ORIGIN plays no role. Give [x, y, z] instead of an object to use a fixed point of the scene.");
        } else if (own_edge.count(name) && has_val) {
            text.push_back(name + " = " + vec_text(val) + " is a side or corner of the object itself, not a place in the scene:");
            text.push_back("ORIGIN = its centre, UP = middle of its top side, UL = its upper left corner (the nine dots).");
            if (owner == "next_to") text.push_back("next_to: that side of the object is lined up with the same side of " + (ref.empty() ? std::string("the other object") : ref) + ".");
            if (name == "about_edge") text.push_back("The object is scaled / rotated around that dot, which stays where it is.");
            if (has_subject)
                for (int ix = -1; ix <= 1; ++ix)
                    for (int iy = -1; iy <= 1; ++iy) {
                        bool chosen = (val.x > 0) - (val.x < 0) == ix && (val.y > 0) - (val.y < 0) == iy;
                        ImVec2 at = world_to_screen({sc.x + ix * (shi.x - slo.x) / 2, sc.y + iy * (shi.y - slo.y) / 2, 0});
                        if (chosen) dl->AddCircleFilled(at, 6, hot); else dl->AddCircle(at, 4, white, 0, 1.5f);
                    }
        } else if (frame_edge.count(name) && (owner == "to_edge" || owner == "to_corner") && has_val) {
            text.push_back(owner + "(" + vec_text(val) + "): a side or corner of the picture (the orange mark), not of ORIGIN.");
            text.push_back("LEFT = the left border, UR = the upper right corner. buff is the gap the object keeps to the border.");
            int ix = (val.x > 0) - (val.x < 0), iy = (val.y > 0) - (val.y < 0);
            ImVec2 a = world_to_screen({left, top, 0}), b = world_to_screen({right, bottom, 0});
            if (ix) dl->AddLine(ImVec2(ix < 0 ? a.x + 2 : b.x - 2, a.y), ImVec2(ix < 0 ? a.x + 2 : b.x - 2, b.y), hot, 4.0f);
            if (iy) dl->AddLine(ImVec2(a.x, iy > 0 ? a.y + 2 : b.y - 2), ImVec2(b.x, iy > 0 ? a.y + 2 : b.y - 2), hot, 4.0f);
            if (has_subject) arrow(world_to_screen(sc), world_to_screen({ix ? (ix < 0 ? left : right) : sc.x, iy ? (iy < 0 ? bottom : top) : sc.y, 0}), hot);
        } else if ((owner == "shift" || name == "vector" || name == "vectors") && has_val) {
            text.push_back(owner + "(" + vec_text(val) + ") moves the object BY this much from where it was (dashed outline):");
            text.push_back(fmt(std::fabs(val.x)) + (val.x < 0 ? " to the left, " : " to the right, ") + fmt(std::fabs(val.y)) + (val.y < 0 ? " down." : " up.") +
                           " ORIGIN plays no role: the same shift gives the same move anywhere.");
            if (has_subject) {
                bool before = g->sel == Sel::Object;  // a method call of the object is already done in the picture
                Vec3 from = before ? sc - val : sc, to = before ? sc : sc + val, d = from - sc;
                ImVec2 a = world_to_screen({slo.x + d.x, shi.y + d.y, 0}), b = world_to_screen({shi.x + d.x, slo.y + d.y, 0});
                if (before) { dashed(a, ImVec2(b.x, a.y), white); dashed(ImVec2(b.x, a.y), b, white); dashed(b, ImVec2(a.x, b.y), white); dashed(ImVec2(a.x, b.y), a, white); }
                arrow(world_to_screen(from), world_to_screen(to), hot);
            }
        } else if (name == "direction" && has_val && !ref.empty()) {
            text.push_back(owner + ": direction " + vec_text(val) + " is seen from " + ref + " (purple), not from ORIGIN:");
            text.push_back(owner == "align_to" ? "UP lines the top sides up, LEFT the left sides. Only the object's position along that direction changes."
                                               : "UP = above it, RIGHT = to its right, UR = at its upper right corner. buff is the gap between the two.");
            if (has_ref) {
                Vec3 rc = (lo + hi) * 0.5;
                int ix = (val.x > 0) - (val.x < 0), iy = (val.y > 0) - (val.y < 0);
                Vec3 edge{rc.x + ix * (hi.x - lo.x) / 2, rc.y + iy * (hi.y - lo.y) / 2, 0};
                arrow(world_to_screen(edge), world_to_screen({edge.x + ix * 0.8, edge.y + iy * 0.8, 0}), hot);
            }
        } else if (points.count(name) && has_val) {
            text.push_back(name + " = " + vec_text(val) + ": a place in the scene, measured from ORIGIN (the white circle, the centre of the scene).");
            text.push_back("x = " + fmt(val.x) + ": " + fmt(std::fabs(val.x)) + (val.x < 0 ? " to the LEFT" : " to the RIGHT") + " of ORIGIN.   y = " + fmt(val.y) + ": " +
                           fmt(std::fabs(val.y)) + (val.y < 0 ? " DOWN." : " UP.") + "   One tick = 1 unit.");
            text.push_back("The picture shows x from " + fmt(left) + " to " + fmt(right) + " and y from " + fmt(bottom) + " to " + fmt(top) + ".");
            if (std::fabs(g->view_center.x) > 1e-6 || std::fabs(g->view_center.y) > 1e-6 || std::fabs(g->view_w - 8.0 * g->proj.pixel_width / g->proj.pixel_height) > 0.05)
                text.push_back("The camera frame has been moved or zoomed here, so ORIGIN is not in the middle of the picture.");
            if (name == "position") text.push_back("It is where the object's centre goes (move_to); method calls further down move it on from there.");
            ImVec2 a = world_to_screen({val.x, 0, 0}), b = world_to_screen({val.x, val.y, 0});
            dashed(o0, a, hot);
            dashed(a, b, hot);
            dl->AddCircleFilled(b, 5, hot);
            dl->AddText(ImVec2((o0.x + a.x) / 2 - fs, a.y - fs * 1.2f), hot, ("x = " + fmt(val.x)).c_str());
            dl->AddText(ImVec2(b.x + 6, (a.y + b.y) / 2 - fs / 2), hot, ("y = " + fmt(val.y)).c_str());
        } else if (has_val) {
            text.push_back(name + " = " + vec_text(val) + " is a direction (RIGHT = (1, 0, 0), UP = (0, 1, 0), OUT = (0, 0, 1) towards you),");
            text.push_back("drawn here from the object's centre. It is not a place: ORIGIN plays no role.");
            Vec3 from = has_subject ? sc : Vec3{0, 0, 0};
            arrow(world_to_screen(from), world_to_screen(from + val), hot);
        }
        if (has_ref) {
            ImVec2 a = world_to_screen({lo.x - 0.05, hi.y + 0.05, 0}), b = world_to_screen({hi.x + 0.05, lo.y - 0.05, 0});
            dl->AddRect(a, b, purple, 0, 0, 2.0f);
            dl->AddText(ImGui::GetFont(), fs * 0.8f, ImVec2(a.x + 2, a.y - fs * 0.9f), purple, ref.c_str());
        }
        float width = 0;
        for (auto& line : text) width = std::max(width, ImGui::CalcTextSize(line.c_str()).x);
        if (!text.empty()) {
            ImVec2 at(img_pos.x + 8, img_pos.y + size.y - text.size() * (fs + 2) - fs * 2 - 22);  // above the legend of the links
            dl->AddRectFilled(ImVec2(at.x - 4, at.y - 3), ImVec2(at.x + width + 6, at.y + text.size() * (fs + 2) + 3), col(0, 0, 0, 190), 3);
            for (size_t i = 0; i < text.size(); ++i) dl->AddText(ImVec2(at.x, at.y + i * (fs + 2)), i == 0 ? hot : white, text[i].c_str());
        }
        dl->PopClipRect();
    }
    if (!g->group_edit.empty()) {  // the open group: a grey frame, Enter / Escape closes it
        auto it = g->info.objects.find(g->group_edit);
        if (it == g->info.objects.end() || !g->proj.object(g->group_edit)) g->group_edit.clear();
        else {
            Vec3 lo, hi;
            it->second->bounding_box(lo, hi);
            ImVec2 a, b;
            box_rect(it->second.get(), lo, hi, 0.1, a, b);
            draw_box(it->second.get(), lo, hi, 0.1, col(200, 200, 200, 150), 1.0f);
            std::string label = "editing group " + g->group_edit + "  (Enter: done)";
            dl->AddText(ImVec2(a.x + 2, a.y - ImGui::GetFontSize() - 2), col(200, 200, 200, 220), label.c_str());
            if (!ImGui::GetIO().WantTextInput && (ImGui::IsKeyPressed(ImGuiKey_Enter) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter) || ImGui::IsKeyPressed(ImGuiKey_Escape))) {
                g->sel = Sel::Object;
                g->sel_obj = g->group_edit;
                g->group_edit.clear();
            }
        }
    }
    // the motion of the object that was right-clicked: before (blue) and after (orange) the step that moves it
    if (!g->motion_obj.empty() && (g->sel != Sel::Object || g->sel_obj != g->motion_obj)) { g->motion_obj.clear(); g->motion_valid = false; }
    if (!scrubbing()) {  // (while the time is dragged the outlines stay as they are; worked out once it is let go)
        if (!g->motion_obj.empty() && !g->dragging && (g->motion_stale || g->motion_seen_step != g->info.current_step)) compute_motion();
        g->motion_stale = false;
    }
    if (!g->motion_obj.empty() && g->motion_valid) {
        ImVec2 a0, a1, b0, b1;
        box_rect(mob_of(g->motion_obj), g->motion_lo0, g->motion_hi0, 0, a0, a1);
        box_rect(mob_of(g->motion_obj), g->motion_lo1, g->motion_hi1, 0, b0, b1);
        ImVec2 ca((a0.x + a1.x) / 2, (a0.y + a1.y) / 2), cb((b0.x + b1.x) / 2, (b0.y + b1.y) / 2);
        if (!g->cam3.on) { dl->AddRectFilled(a0, a1, col(90, 170, 255, 30)); dl->AddRectFilled(b0, b1, col(255, 150, 60, 30)); }
        draw_box(mob_of(g->motion_obj), g->motion_lo0, g->motion_hi0, 0, col(90, 170, 255, 230), 2.0f);
        draw_box(mob_of(g->motion_obj), g->motion_lo1, g->motion_hi1, 0, col(255, 150, 60, 230), 2.0f);
        dl->AddLine(ca, cb, col(255, 255, 255, 170), 1.5f);
        float dx = cb.x - ca.x, dy = cb.y - ca.y, len = std::sqrt(dx * dx + dy * dy);
        if (len > 12) {  // arrow head at the end
            dx /= len; dy /= len;
            dl->AddTriangleFilled(cb, ImVec2(cb.x - 11 * dx + 5 * dy, cb.y - 11 * dy - 5 * dx), ImVec2(cb.x - 11 * dx - 5 * dy, cb.y - 11 * dy + 5 * dx),
                                  col(255, 255, 255, 200));
        }
        char label[64];
        std::snprintf(label, sizeof label, "before step %d", g->motion_step + 1);
        dl->AddText(ImVec2(a0.x + 3, a0.y - ImGui::GetFontSize() - 2), col(90, 170, 255, 255), label);
        std::snprintf(label, sizeof label, "after step %d", g->motion_step + 1);
        dl->AddText(ImVec2(b0.x + 3, b1.y + 2), col(255, 150, 60, 255), label);
    } else if (!g->motion_obj.empty() && !g->motion_note.empty()) {
        dl->AddText(ImVec2(img_pos.x + 8, img_pos.y + 8), col(255, 150, 60, 255), g->motion_note.c_str());
    }
    if (g->player) {  // a video: a click on the picture plays and pauses, nothing is selected or moved
        // The window has no title bar: a drag on the picture moves it, a drag on an upper corner changes its size (the
        // opposite lower corner stays, the picture keeps its aspect), a click without a drag plays and pauses.
        GLFWwindow* win = glfwGetCurrentContext();
        ImVec2 wp0 = ImGui::GetWindowPos(), ws0 = ImGui::GetWindowSize(), mp = ImGui::GetMousePos();
        float grip = ImGui::GetFrameHeight() * 1.2f;
        bool inside = mp.x >= wp0.x && mp.x < wp0.x + ws0.x && mp.y >= wp0.y && mp.y < wp0.y + ws0.y;
        int corner = !inside || mp.y > wp0.y + grip ? 0 : mp.x < wp0.x + grip ? 1 : mp.x > wp0.x + ws0.x - grip ? 2 : 0;
        double cx = 0, cy = 0;
        int wx = 0, wy = 0, ww = 0, wh = 0;
        glfwGetCursorPos(win, &cx, &cy);
        glfwGetWindowPos(win, &wx, &wy);
        glfwGetWindowSize(win, &ww, &wh);
        cx += wx; cy += wy;  // on the screen: the window moves under the mouse
        g->player_min_w = ImGui::GetFontSize() * 26;
        if (ImGui::IsItemHovered() && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
            g->player_drag = corner ? 1 + corner : 1;  // 1: maybe a move, 2 / 3: the size, from the upper left / right corner
            g->player_moved = false;
            g->player_cx = cx; g->player_cy = cy;
            g->player_x = wx; g->player_y = wy; g->player_w = ww; g->player_h = wh;
        }
        if (g->player_drag && ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            double dx = cx - g->player_cx, dy = cy - g->player_cy;
            if (std::abs(dx) > 4 || std::abs(dy) > 4) g->player_moved = true;
            if (g->player_moved && g->player_drag == 1) glfwSetWindowPos(win, g->player_x + (int)dx, g->player_y + (int)dy);
            else if (g->player_moved) {
                int nw = std::max((int)g->player_min_w, g->player_w + (int)(g->player_drag == 3 ? dx : -dx));
                int nh = std::max(1, (int)std::lround(nw / aspect));
                if (nw != ww || nh != wh) {
                    glfwSetWindowSize(win, nw, nh);
                    glfwSetWindowPos(win, g->player_drag == 3 ? g->player_x : g->player_x + g->player_w - nw, g->player_y + g->player_h - nh);
                }
            }
        } else if (g->player_drag) {
            if (!g->player_moved) {
                // A click: the object under the mouse is selected (outlined; with "Links" what it follows and what follows it),
                // nothing can be changed here. The outermost group first, a second click on it the member itself.
                // On nothing: the selection goes, or, with nothing selected, play / pause.
                if (!fb && g->info_stale) preview_scene();  // no rectangles with this frame: evaluated, not drawn again
                std::vector<std::string> candidates = fb ? fb->visible : g->info.visible;
                for (size_t k = 0; k < candidates.size() && k < 4000; ++k)
                    for (auto& m : group_members(candidates[k]))
                        if (std::find(candidates.begin(), candidates.end(), m) == candidates.end()) candidates.push_back(m);
                std::string hit;
                double best = 1e300;
                for (auto& id : candidates) {
                    ImVec2 ra, rb;
                    if (fb) {
                        if (!fast_rect(id, ra, rb)) continue;
                        ra.x -= 3; ra.y -= 3; rb.x += 3; rb.y += 3;
                    } else {
                        auto it = g->info.objects.find(id);
                        if (it == g->info.objects.end() || !it->second) continue;
                        Vec3 lo, hi;
                        it->second->bounding_box(lo, hi);
                        box_rect(it->second.get(), lo, hi, 0.05, ra, rb);
                    }
                    if (!(mp.x >= ra.x && mp.x <= rb.x && mp.y >= ra.y && mp.y <= rb.y)) continue;
                    double area = (double)(rb.x - ra.x) * (rb.y - ra.y);
                    if (area <= best) { best = area; hit = id; }
                }
                std::string top = hit;
                for (int k = 0; k < 16 && !top.empty(); ++k) {
                    std::string parent = parent_group(top);
                    if (parent.empty()) break;
                    top = parent;
                }
                if (!top.empty() && !(g->sel == Sel::Object && g->sel_obj == top)) hit = top;
                if (!hit.empty()) {
                    g->sel = Sel::Object;
                    g->sel_obj = hit;  // (the video goes on: the outline follows from the rectangles of each frame)
                } else if (g->sel == Sel::Object) deselect();
                else {
                    if (!g->playing && g->time >= g->info.total - 1e-6) g->time = 0;
                    g->playing = !g->playing;
                }
            }
            g->player_drag = 0;
        }
        if (inside || g->player_drag) {  // the two grips, while the mouse is in the window
            ImU32 c = col(255, 255, 255, 150);
            float m = 5, k = grip * 0.45f;
            ImVec2 a(wp0.x + m, wp0.y + m), b(wp0.x + ws0.x - m, wp0.y + m);
            dl->AddLine(a, ImVec2(a.x + k, a.y), c, 2); dl->AddLine(a, ImVec2(a.x, a.y + k), c, 2);
            dl->AddLine(b, ImVec2(b.x - k, b.y), c, 2); dl->AddLine(b, ImVec2(b.x, b.y + k), c, 2);
            int over = g->player_drag > 1 ? g->player_drag - 1 : g->player_drag ? 0 : corner;
            if (over) ImGui::SetMouseCursor(over == 1 ? ImGuiMouseCursor_ResizeNWSE : ImGuiMouseCursor_ResizeNESW);
        }
        if (g->buffering) dl->AddText(ImVec2(img_pos.x + 8, img_pos.y + 6), col(255, 220, 80), "rendering...");
        if (g->sel == Sel::Object) {  // there is no Inspector here: the name and the class of what is selected
            auto* o = g->proj.object(g->sel_obj);
            std::string name = g->sel_obj + (o ? "   " + o->type : "");
            ImVec2 ts = ImGui::CalcTextSize(name.c_str()), at(wp0.x + (ws0.x - ts.x) * 0.5f, wp0.y + 8);
            dl->AddRectFilled(ImVec2(at.x - 8, at.y - 4), ImVec2(at.x + ts.x + 8, at.y + ts.y + 4), col(20, 21, 26, 215), 5);
            dl->AddText(at, col(255, 235, 150), name.c_str());
        }
    } else if (ImGui::IsItemHovered()) {
        // a rendered frame is shown and the scene behind it was not evaluated (see `hold`): a click needs the scene
        if (g->info_stale && !g->playing && (ImGui::IsMouseClicked(ImGuiMouseButton_Left) || ImGui::IsMouseClicked(ImGuiMouseButton_Right)))
            preview_scene();  // evaluated, not drawn again: the picture stays
        ImVec2 mp = ImGui::GetMousePos();
        Vec3 w = screen_to_world(mp, img_pos, size);
        if (!g->cam3.on) ImGui::SetTooltip("(%.2f, %.2f)", w.x, w.y);  // through a 3D camera a point of the screen is a line
        // what is under the cursor: the selected object if it is there (a group chosen in the list can be dragged),
        // otherwise the smallest one, so that a member of a group is reachable
        // `raw`: the object itself, also when it is inside a group. Otherwise a member stands for its outermost group, or,
        // while a group is open (double click), for the member of that group it belongs to.
        auto pick = [&](bool raw = false) {
            std::vector<std::string> candidates = g->info.visible;
            for (size_t k = 0; k < candidates.size() && k < 4000; ++k)
                for (auto& m : group_members(candidates[k]))
                    if (std::find(candidates.begin(), candidates.end(), m) == candidates.end()) candidates.push_back(m);
            std::string hit;
            double best = 1e300;
            for (auto& id : candidates) {
                auto it = g->info.objects.find(id);
                if (it == g->info.objects.end() || !it->second) continue;
                Vec3 lo, hi;
                it->second->bounding_box(lo, hi);
                ImVec2 ra, rb;
                box_rect(it->second.get(), lo, hi, 0.05, ra, rb);
                if (!(mp.x >= ra.x && mp.x <= rb.x && mp.y >= ra.y && mp.y <= rb.y)) continue;
                double area = (double)(rb.x - ra.x) * (rb.y - ra.y);
                if (!raw && g->sel == Sel::Object && id == g->sel_obj && (g->group_edit.empty() || id != g->group_edit)) return id;
                if (area <= best) { best = area; hit = id; }
            }
            if (raw || hit.empty()) return hit;
            bool inside_open = hit == g->group_edit;
            for (int k = 0; k < 16 && hit != g->group_edit; ++k) {
                std::string parent = parent_group(hit);
                if (parent.empty()) break;
                if (parent == g->group_edit) { inside_open = true; break; }
                hit = parent;
            }
            if (!g->group_edit.empty() && !inside_open) g->group_edit.clear();  // a click outside closes the group
            if (hit == g->group_edit) hit.clear();  // the empty part of the open group
            return hit;
        };
        if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {  // open the group under the cursor
            std::string inner = pick(true), top = inner;
            for (int k = 0; k < 16 && !top.empty(); ++k) {
                std::string parent = parent_group(top);
                if (parent.empty() || top == g->group_edit) break;
                if (parent == g->group_edit) { break; }
                top = parent;
            }
            // the outermost group; inside an open group, the group one level deeper
            if (!top.empty() && !group_members(top).empty()) {
                g->group_edit = top;
                g->dragging = false;
            }
        }
        auto inside = [&](const Vec3& lo, const Vec3& hi) { return w.x >= lo.x - 0.05 && w.x <= hi.x + 0.05 && w.y >= lo.y - 0.05 && w.y <= hi.y + 0.05; };
        auto numbers = [](const json& v) {
            if (!v.is_array() || v.size() < 2) return false;
            for (auto& x : v) if (!x.is_number()) return false;
            return true;
        };
        auto point = [](const json& v) { return Vec3{v[0].get<double>(), v[1].get<double>(), v.size() > 2 ? v[2].get<double>() : 0.0}; };
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {  // the menu of the object under the cursor
            std::string hit = g->motion_valid && (inside(g->motion_lo0, g->motion_hi0) || inside(g->motion_lo1, g->motion_hi1)) ? g->motion_obj : pick();
            g->menu_obj = hit;
            if (!hit.empty()) { g->sel = Sel::Object; g->sel_obj = hit; }
            ImGui::OpenPopup("preview_menu");
        }
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
            std::string hit;
            bool after = false;
            if (g->motion_valid && !g->motion_obj.empty()) {
                if (inside(g->motion_lo1, g->motion_hi1)) after = true;
                else if (inside(g->motion_lo0, g->motion_hi0)) hit = g->motion_obj;
            }
            if (after) {  // the end of the motion: the animation of that step
                g->motion_note.clear();
                auto& st = g->proj.steps[(size_t)g->motion_step];
                int found = -1;
                for (size_t k = 0; k < st.anims.size(); ++k) {
                    auto& an = st.anims[k];
                    if (an.type.rfind("animate", 0) == 0 && an.params.contains("mobject") && an.params["mobject"] == g->motion_obj) found = (int)k;
                }
                if (found < 0) g->motion_note = "The end of this motion is not an .animate of this object (a tracker, an updater, a group or\nanother animation moves it): change that instead. The start can be dragged.";
                else {
                    auto& an = st.anims[(size_t)found];
                    bool edge = an.params.contains("aligned_edge") && !an.params["aligned_edge"].is_null();
                    g->drag_sub = -1;
                    if (an.type == "animate.shift" && an.params.contains("vector") && numbers(an.params["vector"])) { g->drag_sub = 0; g->drag_start_pos = point(an.params["vector"]); }
                    else if (an.type == "animate.move_to" && an.params.contains("point") && numbers(an.params["point"]) && !edge) { g->drag_sub = 1; g->drag_start_pos = point(an.params["point"]); }
                    else if (an.type == "animate" && an.params.contains("methods") && an.params["methods"].is_string()) {
                        g->drag_sub = 2;
                        g->drag_text = an.params["methods"].get<std::string>();
                        g->drag_start_pos = ORIGIN;
                        size_t tail = g->drag_text.rfind(".shift([");  // a shift a drag has added before
                        size_t from = tail == std::string::npos ? (g->drag_text.rfind("shift([", 0) == 0 ? 0 : tail) : tail + 1;
                        double x = 0, y = 0, z = 0;
                        int used = 0;
                        if (from != std::string::npos && std::sscanf(g->drag_text.c_str() + from, "shift([%lf, %lf, %lf])%n", &x, &y, &z, &used) == 3 &&
                            from + (size_t)used == g->drag_text.size()) {
                            g->drag_start_pos = {x, y, z};
                            g->drag_text.erase(tail == std::string::npos ? 0 : tail);
                        }
                    } else g->motion_note = "The end of this motion is set by " + an.type + ": edit that animation in the Inspector.";
                    if (g->drag_sub >= 0) {
                        g->dragging = true;
                        g->drag_mode = 4;
                        g->drag_anim = found;
                        g->drag_step = g->motion_step;
                        g->drag_start_mouse = mp;
                    }
                }
            } else if (hit.empty()) hit = pick();
            if (!after && !hit.empty()) {
                g->sel = Sel::Object;
                g->sel_obj = hit;
                auto* o = g->proj.object(hit);
                auto* d = o ? Registry::get().mobject(o->type) : nullptr;
                // built again at every frame, or moved by an updater: its place is what the function says
                std::function<bool(const std::string&, int)> is_computed = [&](const std::string& id, int depth) -> bool {
                    auto* x = g->proj.object(id);
                    if (!x || depth > 8) return false;
                    if (x->type == "always_redraw") return true;
                    for (auto& c : x->methods) if (c.name == "add_updater") return true;
                    for (auto& st : g->proj.steps)
                        if (st.kind == StepKind::Call && !st.objects.empty() && st.objects[0] == id && st.code.find("add_updater(") != std::string::npos) return true;
                    // a group of such objects
                    if (!x->params.contains("mobjects") || !x->params["mobjects"].is_array() || x->params["mobjects"].empty()) return false;
                    for (auto& m : x->params["mobjects"]) if (!m.is_string() || !is_computed(m.get<std::string>(), depth + 1)) return false;
                    return true;
                };
                bool computed = o && is_computed(hit, 0);
                int call_step = -1;  // the last call on this object before the first play / wait
                for (size_t k = 0; k < g->proj.steps.size(); ++k) {
                    auto& st = g->proj.steps[k];
                    if (st.kind == StepKind::Play || st.kind == StepKind::Wait) break;
                    if (st.kind == StepKind::Call && !st.objects.empty() && st.objects[0] == hit) call_step = (int)k;
                }
                g->drag_blocked = computed || locked();
                if (d && d->native && !computed && !locked()) {
                    g->dragging = true;
                    g->drag_start_mouse = mp;
                    g->drag_shift_made = false;
                    auto* last = o->methods.empty() ? nullptr : &o->methods.back();
                    bool edge = last && last->params.contains("aligned_edge") && !last->params["aligned_edge"].is_null();
                    if (call_step >= 0) {
                        g->drag_mode = 3;
                        g->drag_step = call_step;
                        g->drag_start_pos = ORIGIN;
                        double x = 0, y = 0, z = 0;
                        if (std::sscanf(g->proj.steps[(size_t)call_step].code.c_str(), "shift([%lf, %lf, %lf])", &x, &y, &z) == 3) {
                            g->drag_start_pos = {x, y, z};
                            g->drag_shift_made = true;
                        }
                    } else if (!last && d->param("position")) {
                        g->drag_mode = 0;
                        if (o->params.contains("position") && numbers(o->params["position"])) g->drag_start_pos = point(o->params["position"]);
                        else {
                            EvalInfo inf0;  // construction-time centre
                            evaluate(g->proj, -1, &inf0, EvalOptions{true});
                            auto bi = inf0.objects.find(hit);
                            g->drag_start_pos = bi != inf0.objects.end() ? bi->second->get_center() : ORIGIN;
                        }
                    } else if (last && last->name == "move_to" && last->params.contains("point") && numbers(last->params["point"]) && !edge) {
                        g->drag_mode = 1;
                        g->drag_start_pos = point(last->params["point"]);
                    } else {
                        g->drag_mode = 2;
                        g->drag_start_pos = ORIGIN;
                        if (last && last->name == "shift" && last->params.contains("vector") && numbers(last->params["vector"])) {
                            g->drag_start_pos = point(last->params["vector"]);
                            g->drag_shift_made = true;
                        }
                    }
                }
            }
        }
        if (g->drag_blocked && locked() && ImGui::IsMouseDown(ImGuiMouseButton_Left))
            ImGui::SetTooltip("Locked: the scene follows %s.\nEdit the file, or turn \"Follow file\" off to edit here.", fs::path(g->source_path).filename().string().c_str());
        else if (g->drag_blocked && ImGui::IsMouseDown(ImGuiMouseButton_Left))
            ImGui::SetTooltip("This object (or everything in this group) is placed by its function at every frame\n(always_redraw / updater): change the function, or move what it follows.");
    }
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) g->drag_blocked = false;
    if (ImGui::BeginPopup("preview_menu")) {
        const std::string id = g->menu_obj;
        if (id.empty()) ImGui::TextDisabled("No object here");
        else {
            ImGui::TextDisabled("%s", id.c_str());
            ImGui::Separator();
            bool shown = g->motion_obj == id;
            if (ImGui::MenuItem("Show where it moves (before / after)", nullptr, shown)) {
                if (shown) { g->motion_obj.clear(); g->motion_valid = false; }
                else { g->motion_obj = id; compute_motion(); }
            }
            if (!group_members(id).empty() && ImGui::MenuItem("Edit group (move its members one by one)")) { g->group_edit = id; g->dragging = false; }
            if (auto* o = g->proj.object(id)) {  // the functions that place or build it
                if (o->type == "always_redraw" && ImGui::MenuItem("Edit function...")) open_function(id, 0, 0, id + " = always_redraw(...)");
                for (size_t k = 0; k < o->methods.size(); ++k)
                    if (o->methods[k].name == "add_updater" && ImGui::MenuItem(("Edit updater " + std::to_string(k + 1) + "...").c_str()))
                        open_function(id, 1, (int)k, id + ".add_updater(...)");
                for (size_t k = 0; k < g->proj.steps.size(); ++k) {
                    auto& st = g->proj.steps[k];
                    if (st.kind == StepKind::Call && !st.objects.empty() && st.objects[0] == id && st.code.rfind("add_updater(", 0) == 0 &&
                        ImGui::MenuItem(("Edit updater (step " + std::to_string(k + 1) + ")...").c_str()))
                        open_function(id, 2, (int)k, id + "." + "add_updater(...)   (step " + std::to_string(k + 1) + ")");
                }
            }
        }
        if (!g->group_edit.empty() && ImGui::MenuItem("Finish editing the group", "Enter")) {
            g->sel = Sel::Object;
            g->sel_obj = g->group_edit;
            g->group_edit.clear();
        }
        ImGui::EndPopup();
    }
    if (g->dragging) {
        if (ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            ImVec2 mp = ImGui::GetMousePos();
            if (std::abs(mp.x - g->drag_start_mouse.x) + std::abs(mp.y - g->drag_start_mouse.y) > 2) {
                double ux = g->view_w / size.x, uy = g->view_h / size.y;
                Vec3 delta{(mp.x - g->drag_start_mouse.x) * ux, -(mp.y - g->drag_start_mouse.y) * uy, 0};
                const VMobject* dm = mob_of(g->sel_obj);
                if (g->cam3.on && !(dm && dm->fixed_in_frame)) {  // a step on the screen is a step in the camera's plane, at the object's depth
                    auto& c3 = g->cam3;
                    double depth = c3.rotate(g->drag_start_pos - c3.frame_center).z;
                    double factor = c3.focal_distance - depth > 1e-6 ? c3.focal_distance / (c3.focal_distance - depth) : 1;
                    delta = rotate_vec(rotate_vec(rotate_vec(delta * (1 / (factor * std::max(1e-9, c3.zoom))), -c3.gamma, OUT), c3.phi, RIGHT), c3.theta + PI / 2, OUT);
                }
                Vec3 np = g->drag_start_pos + delta;
                if (ImGui::GetIO().KeyShift) { np.x = std::round(np.x * 4) / 4; np.y = std::round(np.y * 4) / 4; }
                if (g->drag_mode == 4) {
                    bool ok = g->drag_step >= 0 && g->drag_step < (int)g->proj.steps.size() && g->drag_anim >= 0 &&
                              g->drag_anim < (int)g->proj.steps[(size_t)g->drag_step].anims.size();
                    if (ok) {
                        auto& an = g->proj.steps[(size_t)g->drag_step].anims[(size_t)g->drag_anim];
                        json value = json::array({np.x, np.y, np.z});
                        if (g->drag_sub == 0) an.params["vector"] = value;
                        else if (g->drag_sub == 1) an.params["point"] = value;
                        else {
                            char code[120];
                            std::snprintf(code, sizeof code, "shift([%.4g, %.4g, %.4g])", np.x, np.y, np.z);
                            an.params["methods"] = g->drag_text + (g->drag_text.empty() ? "" : ".") + code;
                        }
                        g->modified = true;
                        g->dirty_render = true;
                    }
                } else if (auto* o = g->proj.object(g->sel_obj)) {
                    json value = json::array({np.x, np.y, np.z});
                    if (g->drag_mode == 0) o->params["position"] = value;
                    else if (g->drag_mode == 1 && !o->methods.empty()) o->methods.back().params["point"] = value;
                    else if (g->drag_mode == 3) {
                        if (!g->drag_shift_made) {
                            Step call;
                            call.kind = StepKind::Call;
                            call.objects = {g->sel_obj};
                            g->proj.steps.insert(g->proj.steps.begin() + g->drag_step + 1, call);
                            ++g->drag_step;
                            g->drag_shift_made = true;
                        }
                        char code[120];
                        std::snprintf(code, sizeof code, "shift([%.4g, %.4g, %.4g])", np.x, np.y, np.z);
                        if (g->drag_step >= 0 && g->drag_step < (int)g->proj.steps.size()) g->proj.steps[(size_t)g->drag_step].code = code;
                    } else if (g->drag_mode == 2) {
                        if (!g->drag_shift_made) {
                            MethodCall call;
                            call.name = "shift";
                            o->methods.push_back(call);
                            g->drag_shift_made = true;
                        }
                        o->methods.back().params["vector"] = value;
                    }
                    g->modified = true;
                    g->dirty_render = true;
                }
            }
            if (!g->motion_obj.empty() && g->dirty_render && g->motion_cost < 0.03) compute_motion();  // the outlines follow while it is cheap
        } else {
            g->dragging = false;
            g->edited = true;
            if (!g->motion_obj.empty()) compute_motion();
        }
    }

    function_window();

    // transport bar. Full screen: it is hidden, and lies over the lower edge of the picture while the mouse is down there
    // (or holds one of its controls). A child window, so that a click on it is not a click on the picture.
    bool bar_child = false;
    if (g->fullscreen || g->player) {  // (the mini player: the same)
        ImVec2 wp = ImGui::GetWindowPos(), ws = ImGui::GetWindowSize(), mp = ImGui::GetIO().MousePos;
        bool near = mp.x >= wp.x && mp.x < wp.x + ws.x && mp.y >= wp.y + ws.y - bar_h * 1.5f && mp.y <= wp.y + ws.y;
        bool paused = !g->player && ImGui::GetTime() < g->bar_until;  // playing stopped in front of frames that are not rendered yet
        bool menu = g->bar_shown && ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopup);  // the list of the qualities is open
        g->bar_shown = near || g->bar_held || paused || menu;
        if (g->player && g->player_drag) g->bar_shown = false;  // the window is being moved
        if (!g->bar_shown) return;
        if (paused) {  // say so: it is a pause, not a freeze
            const char* note = "Paused: the next frames are still being rendered";
            ImVec2 ts = ImGui::CalcTextSize(note), at(wp.x + (ws.x - ts.x) * 0.5f, wp.y + ws.y - bar_h - ts.y - 14);
            auto* over = ImGui::GetWindowDrawList();
            over->AddRectFilled(ImVec2(at.x - 10, at.y - 5), ImVec2(at.x + ts.x + 10, at.y + ts.y + 5), col(20, 21, 26, 225), 5);
            over->AddText(at, col(255, 220, 80), note);
        }
        ImGui::SetCursorScreenPos(ImVec2(wp.x, wp.y + ws.y - bar_h));
        ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.07f, 0.075f, 0.09f, 0.88f));
        ImGui::BeginChild("##bar", ImVec2(ws.x, bar_h), ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoScrollbar);
        bar_child = true;
    } else ImGui::SetCursorScreenPos(ImVec2(cur.x, cur.y + area.y + 4));
    if (ImGui::Button(g->playing ? "Pause" : "Play", ImVec2(70, 0))) {
        if (!g->playing && g->time >= g->info.total - 1e-6) g->time = 0;
        g->playing = !g->playing;
    }
    ImGui::SameLine();
    {   // the playback cache
        auto pr = cache_progress();
        bool running = cache_running() || g->cache.restart_at > 0;
        char label[48];
        // the frames were rendered at another size than the preview has now (full screen, a resized window): they are shown
        // scaled, and rendering again at this size is up to the user
        int target_w = 0, target_h = 0;
        cache_target(target_w, target_h);
        bool other_size = !running && pr.first > 0 && g->frame && (g->cache.w != target_w || g->cache.h != target_h);
        // One control, two thumbwheels and a knob. The wheels show the size the frames are rendered at and how they are made
        // (Exact / Fast); the mouse wheel over one turns it. The ridged knob says Render. A click anywhere on the control
        // renders with what the wheels show; while that runs the knob says Stop and how far it is. (Python Manim is not on
        // the wheel: it writes a video file, which the preview cannot show frame by frame; it stays in the Render window.)
        if (running) {
            auto pass = cache_pass_progress();
            snprintf(label, sizeof label, "Stop %d%%", pass.second ? pass.first * 100 / pass.second : 0);
        }
        else if (g->cache.full) snprintf(label, sizeof label, "Full %d%%", pr.second ? pr.first * 100 / pr.second : 0);  // out of memory for frames
        else snprintf(label, sizeof label, other_size ? "Re-render" : "Render");
        bool complete = pr.second > 0 && pr.first == pr.second && g->cache.used;
        static const char* kModeName[] = {"Exact", "Fast"};
        static const char* kModeTip[] = {
            "Exact (C++): every frame is evaluated from the start of the scene, on all cores.\n"
            "The picture is the one \"Render MP4 with C++\" writes. Slow when the scene has updaters or always_redraw.",
            "Fast (C++): the scene is played once from start to end and every frame is taken on the way.\n"
            "Several times quicker with updaters or always_redraw. For checking while coding: almost always the\n"
            "same picture as Exact, but not guaranteed (an animation that depends on the frame before, like Wiggle)."};
        // the scene's resolution (what the Inspector shows): the frames for playing and a video export both have it.
        // A height that is none of these is one more entry, where it belongs in the order.
        static const int kHeights[] = {480, 720, 1080, 1440, 2160};
        static const char* kHeightNames[] = {"480p", "720p", "1080p", "1440p", "4K"};
        int kQuality[6];
        const char* kQualityName[6];
        char own_name[16];
        int kQualities = 0, quality = 0;
        {
            const int now = g->proj.pixel_height;
            bool listed = false;
            for (int hgt : kHeights) listed |= hgt == now;
            snprintf(own_name, sizeof own_name, "%dp", now);
            for (int i = 0; i < 5; ++i) {
                if (!listed && now < kHeights[i] && (i == 0 || now > kHeights[i - 1])) { kQuality[kQualities] = now; kQualityName[kQualities++] = own_name; }
                kQuality[kQualities] = kHeights[i]; kQualityName[kQualities++] = kHeightNames[i];
            }
            if (!listed && now > kHeights[4]) { kQuality[kQualities] = now; kQualityName[kQualities++] = own_name; }
            for (int i = 0; i < kQualities; ++i) if (kQuality[i] == now) quality = i;
        }
        // A wheel was turned: the frames there are not what it shows now, and nothing is rendered until Render is clicked
        // again (the user may still be choosing). After that click the frames follow the edits of the scene as before.
        auto render_off = [] {
            auto& c = g->cache;
            cache_stop();
            if (c.keep) c.restart_at = ImGui::GetTime() + 1.0;  // "Keep rendered": again, once the wheel has stayed for a second
            std::lock_guard<std::mutex> l(c.mu);
            ++c.gen;
            for (auto& fr : c.frames) fr.reset();
            for (auto& b : c.boxes) b.reset();
            c.bytes = 0;
        };
        auto set_mode = [&](bool fast) {
            if (g->cache.fast == fast) return;
            render_off();
            g->cache.fast = fast;
            ImGui::MarkIniSettingsDirty();
        };
        auto set_quality = [&](int q) {
            if (q == g->proj.pixel_height) return;
            render_off();
            set_scene_height(g->proj, q);
            if (locked()) {  // the file is followed: not an edit (those are taken back), the height is put over the file's
                g->follow_height = q;
                if (g->undo_pos >= 0) g->undo[g->undo_pos] = g->proj.to_json();
                g->dirty_render = true;
                g->motion_stale = true;
            } else {
                g->follow_height = 0;
                mark_edited();
            }
        };
        // how far each wheel is turned (the index it shows, in between while it turns): it runs after the choice
        static float mode_at = -1, quality_at = -1;
        auto turn_to = [](float& at, float to) {
            if (at < 0) at = to;
            if (at == to) return;
            float step = std::min(ImGui::GetIO().DeltaTime, 1 / 30.f) * std::max(7.f, std::abs(to - at) * 10);
            at = std::abs(to - at) <= step ? to : at + (to > at ? step : -step);
            glfwPostEmptyEvent();  // frames keep coming while it turns
        };
        turn_to(mode_at, g->cache.fast ? 1.f : 0.f);
        turn_to(quality_at, (float)quality);
        const ImGuiStyle& sty = ImGui::GetStyle();
        const float wh = ImGui::GetFrameHeight();
        auto widest = [&](const char* const* names, int n) {
            float w = 0;
            for (int i = 0; i < n; ++i) w = std::max(w, ImGui::CalcTextSize(names[i]).x);
            return w + sty.FramePadding.x * 2 + 8;
        };
        const float quality_w = widest(kQualityName, kQualities), mode_w = widest(kModeName, 2);
        const float knob_w = ImGui::CalcTextSize("Stop 100%").x + sty.FramePadding.x * 2 + 6;
        const ImVec2 w0 = ImGui::GetCursorScreenPos();
        const ImVec2 q1(w0.x + quality_w, w0.y + wh), m0(q1.x, w0.y), m1(m0.x + mode_w, q1.y), k0(m1.x, w0.y), k1(m1.x + knob_w, q1.y);
        bool wheel_clicked = ImGui::InvisibleButton("##cache", ImVec2(quality_w + mode_w + knob_w, wh));
        bool wheel_hovered = ImGui::IsItemHovered(), wheel_held = ImGui::IsItemActive();
        const float mouse_x = ImGui::GetIO().MousePos.x;
        if (wheel_hovered) {
            ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY);  // (the panel does not scroll meanwhile)
            float turn = ImGui::GetIO().MouseWheel;  // down: the next one
            if (turn != 0 && mouse_x < m0.x) set_quality(kQuality[std::clamp(quality + (turn < 0 ? 1 : -1), 0, kQualities - 1)]);
            else if (turn != 0 && mouse_x < k0.x) set_mode(turn < 0);
        }
        if (wheel_clicked) {
            if (running) cache_stop();
            else if (complete && !other_size && !g->cache.full)  // nothing is missing: a render would only play it all again
                set_status(fs::path(g->source_path).extension() == ".py"
                               ? "Every frame is rendered already. If the script changed on disk, Fresh start (Ctrl+Shift+R) reads it again."
                               : "Every frame is rendered already: an edit renders what it changes by itself.");
            else cache_start(true);
        }
        {
            ImDrawList* dl = ImGui::GetWindowDrawList();
            const float r = sty.FrameRounding;
            const ImU32 dark = IM_COL32(0, 0, 0, 120), clear = IM_COL32(0, 0, 0, 0);
            auto curve = [&](ImVec2 a, ImVec2 b) {  // a cylinder seen from the side: darker towards the top and the bottom
                dl->AddRectFilledMultiColor(a, ImVec2(b.x, a.y + wh * 0.42f), dark, dark, clear, clear);
                dl->AddRectFilledMultiColor(ImVec2(a.x, b.y - wh * 0.42f), b, clear, clear, dark, dark);
            };
            // a drum: the names one under the other, the chosen one in the middle and the edges of its neighbours in sight
            auto drum = [&](ImVec2 a, ImVec2 b, const char* const* names, int n, float at, ImDrawFlags corners) {
                dl->AddRectFilled(a, b, ImGui::GetColorU32(ImGuiCol_FrameBg), r, corners);
                dl->PushClipRect(a, b, true);
                const float row = wh * 0.58f, mid = a.y + wh * 0.5f;
                for (int k = 0; k < n; ++k) {
                    float away = std::abs(k - at);
                    if (away > 1.6f) continue;
                    ImVec2 ts = ImGui::CalcTextSize(names[k]);
                    ImVec4 col = ImGui::GetStyleColorVec4(ImGuiCol_Text);
                    col.w *= 1 - 0.55f * std::min(1.f, away);
                    dl->AddText(ImVec2(a.x + (b.x - a.x - ts.x) * 0.5f, mid + (k - at) * row - ts.y * 0.5f), ImGui::GetColorU32(col), names[k]);
                }
                ImU32 notch = ImGui::GetColorU32(ImGuiCol_Text, 0.35f);
                for (int k = 0; k + 1 < n; ++k) {  // the notch between two names, at both rims
                    float y = std::round(mid + (k + 0.5f - at) * row);
                    dl->AddLine(ImVec2(a.x + 2, y), ImVec2(a.x + 6, y), notch);
                    dl->AddLine(ImVec2(b.x - 6, y), ImVec2(b.x - 2, y), notch);
                }
                curve(a, b);
                dl->PopClipRect();
            };
            drum(w0, q1, kQualityName, kQualities, quality_at, ImDrawFlags_RoundCornersLeft);
            drum(m0, m1, kModeName, 2, mode_at, ImDrawFlags_RoundCornersNone);
            // the knob: ridged, in the colour of the button it replaces (green: every frame is rendered)
            ImU32 base = complete ? ImGui::GetColorU32(other_size ? ImVec4(0.55f, 0.42f, 0.15f, 0.9f) : ImVec4(0.18f, 0.45f, 0.25f, 0.9f))
                       : ImGui::GetColorU32(wheel_held ? ImGuiCol_ButtonActive : wheel_hovered ? ImGuiCol_ButtonHovered : ImGuiCol_Button);
            dl->AddRectFilled(k0, k1, base, r, ImDrawFlags_RoundCornersRight);
            dl->PushClipRect(k0, k1, true);
            for (float y = k0.y + 2.5f; y < k1.y - 1; y += 3) dl->AddLine(ImVec2(k0.x + 3, y), ImVec2(k1.x - 3, y), IM_COL32(0, 0, 0, 55));
            curve(k0, k1);
            dl->PopClipRect();
            ImVec2 ts = ImGui::CalcTextSize(label);
            ImVec2 tp(k0.x + (knob_w - ts.x) * 0.5f, k0.y + (wh - ts.y) * 0.5f);
            dl->AddText(ImVec2(tp.x + 1, tp.y + 1), IM_COL32(0, 0, 0, 160), label);
            dl->AddText(tp, ImGui::GetColorU32(ImGuiCol_Text), label);
            for (float x : {m0.x, k0.x}) dl->AddLine(ImVec2(x, w0.y + 1), ImVec2(x, k1.y - 1), IM_COL32(0, 0, 0, 140));
            // one frame around the wheels and the knob, in the knob's colour (opaque): they are one control
            dl->AddRect(w0, k1, base | IM_COL32_A_MASK, r, 0, 2.f);
        }
        if (wheel_hovered && mouse_x < m0.x) {
            std::string tip = "The scene's resolution: " + std::to_string(g->proj.pixel_width) + " x " + std::to_string(g->proj.pixel_height) +
                              " (Resolution in the Inspector is the same value).\n"
                              "Turn the mouse wheel here to change it: 480p, 720p, 1080p, 1440p, 4K.\n"
                              "The frames for playing and the video export are rendered at it.";
            if (locked()) tip += "\nThe file is followed: the choice is used here until the editor is closed, it is not written to the file.";
            if (g->cache.w > 0 && pr.first > 0) tip += "\nRendered now: " + std::to_string(g->cache.w) + " x " + std::to_string(g->cache.h);
            tip += "\nA click renders.";
            ImGui::SetTooltip("%s", tip.c_str());
        } else if (wheel_hovered && mouse_x < k0.x) {
            ImGui::SetTooltip("%s\n\nTurn the mouse wheel here for the other one:\n%s\n\nA click renders with the one shown.",
                              kModeTip[g->cache.fast ? 1 : 0], kModeTip[g->cache.fast ? 0 : 1]);
        } else if (wheel_hovered) {
            std::string tip = std::string(running ? "Stop the render." : "Render the frames of the preview in the background (") +
                              (running ? "" : std::string(kQualityName[quality]) + ", " + kModeName[g->cache.fast ? 1 : 0] + "), so that Play only has to show them.") +
                              "\nThe line above the timeline: green = rendered, red = not (yet, or changed since).";
            if (pr.second) tip += "\n" + std::to_string(pr.first) + " of " + std::to_string(pr.second) + " frames, " +
                                  std::to_string(g->cache.bytes >> 20) + " MB";
            if (other_size) tip += "\nRendered at " + std::to_string(g->cache.w) + " x " + std::to_string(g->cache.h) + ", it would now be " +
                                   std::to_string(target_w) + " x " + std::to_string(target_h) +
                                   ": the frames are shown scaled while playing.\nClick to render them again at this size.";
            if (g->cache.full) tip += "\nStopped: the memory for rendered frames is full (" + std::to_string(kCacheLimit >> 20) +
                                      " MB, a quarter of this machine's).\nThe frames that are missing are evaluated while playing. A lower resolution needs less.";
            if (g->editor_view) tip += "\nNot used while \"Editor view\" is on.";
            if (complete && !other_size && !running)
                tip += "\nEvery frame is rendered: a click starts nothing. An edit renders what it changes by itself;"
                       "\nif the script changed on disk, Fresh start (Ctrl+Shift+R) reads it again.";
            if (running && g->cache.fast)
                tip += "\nFast plays the timeline from the start, also after a change late in it: the frames before the change"
                       "\nare kept and passed quickly, so the percentage starts at 0 and climbs fast up to there.";
            ImGui::SetTooltip("%s", tip.c_str());
        }
    }
    ImGui::SameLine();
    bool narrow = g->player && ImGui::GetWindowWidth() < ImGui::GetFontSize() * 40;  // a small player: only what is needed
    // The row is as wide as its words, and those are wider with one system's interface font than with another's (macOS'
    // is the widest): where the whole row does not fit into the panel, the three long labels are shortened instead of the
    // last buttons being cut off. Where it fits, nothing changes. Where not even the short ones fit, the row is broken in two.
    bool compact = false, two_rows = false;
    const ImGuiStyle& st = ImGui::GetStyle();
    auto box = [&](const char* label) { return ImGui::GetFrameHeight() + st.ItemInnerSpacing.x + ImGui::CalcTextSize(label).x + st.ItemSpacing.x; };
    auto button = [&](const char* label) { return ImGui::CalcTextSize(label).x + st.FramePadding.x * 2 + st.ItemSpacing.x; };
    if (g->player && !narrow) {  // the mini player: short labels, and only what is needed where those do not fit either
        const float same = button("|<") + button(">|") + box("Loop") + box("Links") + button("Editor") - st.ItemSpacing.x;
        const float room = ImGui::GetContentRegionAvail().x + st.WindowPadding.x;  // (up to the window's edge: at Windows' default size the long row ends inside its padding)
        compact = same + box("Keep rendered") + box("On top") > room;
        narrow = same + box("Keep") + box("Top") > room;
    }
    if (!g->player) {
        const float same = button("|<") + button(">|") + box("Loop") + button("Mini") + box("Guide") + button("Deselect") + ImGui::GetFrameHeight();
        const float room = ImGui::GetContentRegionAvail().x;
        compact = same + box("Keep rendered") + box("Editor view") + box("Labels & links") > room;
        two_rows = same + box("Keep") + box("Editor") + box("Links") > room;
        if (two_rows) compact = false;  // (each half has room for the long labels)
    }
    g->bar_three_rows = false;
    if (!narrow) {
    if (ImGui::Checkbox(compact ? "Keep###keep" : "Keep rendered###keep", &g->cache.keep)) {
        ImGui::MarkIniSettingsDirty();
        if (g->cache.keep && !cache_running()) {
            auto pr = cache_progress();
            if (!(pr.second > 0 && pr.first == pr.second && g->cache.used)) cache_start(true);  // what is missing, now
        }
    }
    ImGui::SetItemTooltip("Keep rendered. On: the frames for playing are kept rendered. Every edit renders what it changed by itself\n"
                          "(a moment after the last one), with Fast or Exact as the wheel shows; a project or script that\n"
                          "is opened is rendered by itself too. Off: an edit renders by itself only while a render runs;\n"
                          "otherwise click Render.");
    ImGui::SameLine();
    if (ImGui::Button("|<")) { g->time = 0; g->playing = false; }
    ImGui::SameLine();
    if (ImGui::Button(">|")) { g->time = g->info.total; g->playing = false; }
    ImGui::SameLine();
    ImGui::Checkbox("Loop", &g->loop);
    if (!two_rows) ImGui::SameLine();
    }
    if (g->player) {
        if (!narrow) {
        ImGui::Checkbox(compact ? "Top###ontop" : "On top###ontop", &g->player_top);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Keep the player above the other windows (the editor you write the script in)");
        ImGui::SameLine();
        }
        if (ImGui::Checkbox("Links", &g->show_links)) ImGui::MarkIniSettingsDirty();
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Click an object in the picture: with this on, what moves with it is outlined green\nand what it follows purple, each with its name");
        ImGui::SameLine();
        if (ImGui::Button("Editor")) g->player = false;
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Leave the mini player: back to the editor (F10 or Esc)");
        // (no SameLine: the time slider has the line below, as wide as the window)
    } else {
    if (ImGui::Button("Mini")) g->player = true;
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Mini player (F10): a small window with only the picture and these controls, on top of the\nother windows. It follows the file and renders its frames by itself.");
    ImGui::SameLine();
    if (ImGui::Checkbox(compact ? "Editor###editorview" : "Editor view###editorview", &g->editor_view)) g->dirty_render = true;
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Editor view: show every object from the start, to arrange the layout");
    ImGui::SameLine();
    ImGui::Checkbox("Guide", &g->show_guide);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Point at (or click) a position or direction in the Inspector: the preview shows what it is measured from");
    ImGui::SameLine();
    if (ImGui::Checkbox(compact ? "Links###labelslinks" : "Labels & links###labelslinks", &g->show_links)) ImGui::MarkIniSettingsDirty();
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Labels & links. For the selected object: outline and name what moves with it (green) and what it follows (purple)");
    ImGui::SameLine();
    ImGui::BeginDisabled(g->sel == Sel::Scene && g->group_edit.empty() && g->motion_obj.empty());
    if (ImGui::Button("Deselect")) deselect();
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Select nothing (Esc)");
    ImGui::SameLine();
    {   // full screen: the preview alone, on the whole monitor. The icon is drawn (the font has no such sign).
        float s = ImGui::GetFrameHeight();
        ImVec2 a = ImGui::GetCursorScreenPos();
        if (ImGui::Button("##fullscreen", ImVec2(s, s))) g->fullscreen = !g->fullscreen;
        if (ImGui::IsItemHovered()) ImGui::SetTooltip(g->fullscreen ? "Leave full screen (F11 or Esc)" : "Full screen: only the preview (F11)");
        auto* dl = ImGui::GetWindowDrawList();
        ImU32 c = ImGui::GetColorU32(ImGuiCol_Text);
        float m = s * 0.26f, k = s * 0.22f, th = std::max(1.5f, s * 0.07f);
        for (int i = 0; i < 4; ++i) {  // four corners; they point inwards while the preview is full screen
            float sx = i % 2 ? -1.f : 1.f, sy = i / 2 ? -1.f : 1.f;
            ImVec2 p(i % 2 ? a.x + s - m : a.x + m, i / 2 ? a.y + s - m : a.y + m);
            if (g->fullscreen) p = ImVec2(p.x + sx * s * 0.12f, p.y + sy * s * 0.12f);
            float d = g->fullscreen ? -s * 0.2f : k;
            dl->AddLine(ImVec2(p.x + sx * d, p.y), p, c, th);
            dl->AddLine(ImVec2(p.x, p.y + sy * d), p, c, th);
        }
    }
    if (ImGui::GetContentRegionAvail().x - ImGui::GetItemRectMax().x + ImGui::GetWindowPos().x > 160) ImGui::SameLine();
    else g->bar_three_rows = two_rows;  // a line of its own
    }
    time_slider(-FLT_MIN);
    if (bar_child) {
        g->bar_held = GImGui->ActiveIdWindow == ImGui::GetCurrentWindow();
        ImGui::EndChild();
        ImGui::PopStyleColor();
    }
}

// ------------------------------------------------------------------ timeline
static std::string step_title(const Step& st) {
    switch (st.kind) {
        case StepKind::Play: {
            std::string s;
            for (auto& a : st.anims) s += (s.empty() ? "" : ", ") + a.type;
            return s.empty() ? "play()" : s;
        }
        case StepKind::Wait: return "wait";
        case StepKind::Add: return "add";
        case StepKind::Remove: return "remove";
        case StepKind::Code: return "python code";
        case StepKind::Camera: return st.method.empty() ? "camera" : st.method;
        case StepKind::Call: return st.objects.empty() ? (st.method.empty() ? std::string("call") : "self." + st.method) : st.objects[0] + "." + st.code;
    }
    return "";
}

static void timeline_panel() {
    if (ImGui::Button("+ Play")) { Step s; s.kind = StepKind::Play; int at = insert_step_index(); g->proj.steps.insert(g->proj.steps.begin() + at, s); g->sel = Sel::Step; g->sel_step = at; mark_edited(); }
    ImGui::SameLine();
    if (ImGui::Button("+ Wait")) add_step(StepKind::Wait);
    ImGui::SameLine();
    if (ImGui::Button("+ Add")) add_step(StepKind::Add);
    ImGui::SameLine();
    if (ImGui::Button("+ Remove")) add_step(StepKind::Remove);
    ImGui::SameLine();
    if (ImGui::Button("+ Python code")) add_step(StepKind::Code);
    ImGui::SameLine();
    if (ImGui::Button("+ Camera")) add_step(StepKind::Camera);
    ImGui::SameLine();
    if (ImGui::Button("+ Call")) add_step(StepKind::Call);
    ImGui::SameLine();
    if (ImGui::Checkbox("Keep centered", &g->center_line)) ImGui::MarkIniSettingsDirty();
    ImGui::SetItemTooltip("On: while the scene plays, the red line stays in the middle and the steps move under it.\nOff: the steps stand still and the line moves.");
    ImGui::SameLine();
    ImGui::TextDisabled("  t = %.2f / %.2f s", g->time, g->info.total);

    // "Keep centered": while the scene plays, the red line stays in the middle and the blocks move under it. ImGui keeps the scroll within the
    // timeline, so at the beginning and at the end the blocks stand still and the line moves. A line that is in view left of
    // the middle gets there by itself: the blocks wait for it instead of jumping. Worked out from the layout of the
    // frame before (it does not change while playing), so that the scroll and the line are of the same frame.
    static std::vector<float> laid_x, laid_w;
    static float view_w = 0, scroll_x = 0;
    auto x_at = [](const std::vector<float>& xs, const std::vector<float>& ws, double t) -> float {
        const size_t n = std::min(xs.size(), g->proj.steps.size());
        for (size_t i = 0; i < n && i < g->info.step_start.size() && i < g->info.step_duration.size(); ++i) {
            double s = g->info.step_start[i], d = g->info.step_duration[i];
            if (t < s + d || i + 1 == g->proj.steps.size()) return xs[i] + (d > 0 ? (float)((std::clamp(t, s, s + d) - s) / d) * ws[i] : 0);
        }
        return 0;
    };
    if (g->center_line && g->playing && view_w > 0) {
        const float line = std::floor(x_at(laid_x, laid_w, g->time)), middle = std::max(0.f, line - std::floor(view_w / 2));
        if (middle > scroll_x || line < scroll_x) ImGui::SetNextWindowScroll(ImVec2(middle, -1));
    }
    ImGui::BeginChild("tl", ImVec2(0, 0), ImGuiChildFlags_Borders, ImGuiWindowFlags_HorizontalScrollbar);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    float avail = ImGui::GetContentRegionAvail().x;
    view_w = ImGui::GetWindowWidth() - ImGui::GetStyle().WindowPadding.x * 2;
    scroll_x = ImGui::GetScrollX();
    double total = std::max(g->info.total, 1.0);
    float pps = std::max(90.f, (float)((avail - 20) / total));
    ImVec2 origin = ImGui::GetCursorScreenPos();
    float ruler_h = ImGui::GetFontSize() + 8, block_h = ImGui::GetContentRegionAvail().y - ruler_h - 6;
    block_h = std::max(block_h, 40.f);
    float min_w = 70;
    const size_t n_steps = g->proj.steps.size();

    // Calls next to one another (what a script does to its objects between two animations: often dozens) are one narrow
    // block, "12 calls", whose button lays them out to its right ("Show") and folds them again ("Hide"). The runs that are
    // open are kept by their first step; a call that is selected elsewhere (the object list) opens its run.
    static std::set<int> open_runs;
    static int seen_sel = -1;
    struct CallRun { int first, count; float x, w; };
    std::vector<CallRun> runs;
    std::vector<int> run_of(n_steps, -1);  // index into runs
    for (size_t i = 0; i < n_steps;) {
        size_t j = i;
        while (j < n_steps && g->proj.steps[j].kind == StepKind::Call) ++j;
        if (j - i >= 2) {
            for (size_t k = i; k < j; ++k) run_of[k] = (int)runs.size();
            runs.push_back({(int)i, (int)(j - i), 0, 0});
        }
        i = j > i ? j : i + 1;
    }
    {
        int sel = (g->sel == Sel::Step || g->sel == Sel::Anim) ? g->sel_step : -1;
        if (sel != seen_sel) {
            seen_sel = sel;
            if (sel >= 0 && sel < (int)n_steps && run_of[sel] >= 0) open_runs.insert(runs[run_of[sel]].first);
        }
    }
    const float button_w = std::max(ImGui::CalcTextSize("Show").x, ImGui::CalcTextSize("Hide").x) + ImGui::GetStyle().FramePadding.x * 2;

    // positions with a minimum width per step (instant steps get a small block); a folded call takes no room
    std::vector<float> xs, ws;
    float x = 0;
    for (size_t i = 0; i < n_steps; ++i) {
        if (run_of[i] >= 0) {
            CallRun& r = runs[run_of[i]];
            if (r.first == (int)i) {
                r.x = x;
                r.w = std::max(ImGui::CalcTextSize((std::to_string(r.count) + " calls").c_str()).x, button_w) + 8;
                x += r.w + 4;
            }
            if (!open_runs.count(r.first)) { xs.push_back(r.x + r.w); ws.push_back(0); continue; }
        }
        double d = i < g->info.step_duration.size() ? g->info.step_duration[i] : 0;
        float w = std::max(min_w, (float)(d * pps));
        xs.push_back(x);
        ws.push_back(w);
        x += w + 4;
    }
    float content_w = std::max(x + 40, avail);
    // time -> x mapping through the blocks
    auto time_to_x = [&](double t) -> float { return x_at(xs, ws, t); };
    laid_x = xs;
    laid_w = ws;
    auto x_to_time = [&](float px) -> double {
        for (size_t i = 0; i < g->proj.steps.size() && i < g->info.step_start.size(); ++i) {
            if (ws[i] <= 0) {  // a folded call: an instant, where its block of calls ends
                if (px < xs[i]) return g->info.step_start[i];
                continue;
            }
            if (px < xs[i] + ws[i] + 4 || i + 1 == g->proj.steps.size())
                return g->info.step_start[i] + std::clamp((px - xs[i]) / ws[i], 0.f, 1.f) * g->info.step_duration[i];
        }
        return g->info.step_start.empty() ? 0 : g->info.step_start.back();
    };

    // ruler (click/drag to scrub)
    ImGui::InvisibleButton("ruler", ImVec2(content_w, ruler_h));
    if (ImGui::IsItemActive()) { g->time = x_to_time(ImGui::GetMousePos().x - origin.x); g->playing = false; hold_time(); }
    dl->AddRectFilled(origin, ImVec2(origin.x + content_w, origin.y + ruler_h), col(40, 42, 48));
    for (size_t i = 0; i < xs.size(); ++i) {
        if (ws[i] <= 0) continue;
        char buf[32];
        snprintf(buf, sizeof buf, "%.1fs", i < g->info.step_start.size() ? g->info.step_start[i] : 0.0);
        dl->AddText(ImVec2(origin.x + xs[i] + 2, origin.y + 2), col(150, 150, 160), buf);
    }

    if (g->cache.used && !xs.empty()) {  // what is rendered for playing: green, the rest red
        std::vector<char> have;
        {
            std::lock_guard<std::mutex> l(g->cache.mu);
            have.reserve(g->cache.frames.size());
            for (auto& f : g->cache.frames) have.push_back(f != nullptr);
        }
        double fps = std::max(1, g->cache.fps);
        float end_x = xs.back() + ws.back();
        dl->AddRectFilled(ImVec2(origin.x, origin.y + ruler_h), ImVec2(origin.x + end_x, origin.y + ruler_h + 3), col(190, 50, 45));
        for (size_t a = 0; a < have.size();) {
            size_t b = a;
            while (b < have.size() && have[b] == have[a]) ++b;
            if (have[a]) {
                float x0 = a == 0 ? 0 : time_to_x(a / fps), x1 = b == have.size() ? end_x : time_to_x(b / fps);
                dl->AddRectFilled(ImVec2(origin.x + x0, origin.y + ruler_h), ImVec2(origin.x + std::max(x1, x0 + 1), origin.y + ruler_h + 3), col(60, 200, 90));
            }
            a = b;
        }
    }

    // the blocks of calls
    for (auto& r : runs) {
        ImVec2 p0(origin.x + r.x, origin.y + ruler_h + 4), p1(p0.x + r.w, p0.y + block_h);
        const bool open = open_runs.count(r.first) > 0;
        const bool holds_sel = (g->sel == Sel::Step || g->sel == Sel::Anim) && g->sel_step >= r.first && g->sel_step < r.first + r.count;
        ImGui::PushID(r.first);
        ImGui::PushID("calls");
        ImGui::SetCursorScreenPos(p0);
        ImGui::SetNextItemAllowOverlap();
        ImGui::InvisibleButton("run", ImVec2(r.w, block_h));
        bool hovered = ImGui::IsItemHovered();
        dl->AddRectFilled(p0, p1, col(42, 78, 58), 4);
        dl->AddRect(p0, p1, holds_sel && !open ? col(255, 220, 80) : hovered ? col(200, 200, 210) : col(20, 20, 24), 4, 0,
                    holds_sel && !open ? 2.f : 1.f);
        const std::string label = std::to_string(r.count) + " calls";
        dl->AddText(ImVec2(p0.x + 4, p0.y + 2), col(230, 230, 235), label.c_str());
        ImGui::SetCursorScreenPos(ImVec2(p0.x + 4, p0.y + ImGui::GetTextLineHeight() + 6));
        if (ImGui::SmallButton(open ? "Hide" : "Show")) {
            if (open) open_runs.erase(r.first); else open_runs.insert(r.first);
        }
        bool on_button = ImGui::IsItemHovered();
        if ((hovered || on_button) && ImGui::BeginTooltip()) {
            ImGui::Text("Steps %d to %d: %d calls in a row", r.first + 1, r.first + r.count, r.count);
            ImGui::TextDisabled(open ? "Hide folds them into this block again." : "Show lays them out to the right of this block.");
            ImGui::Separator();
            const int listed = std::min(r.count, 20);
            for (int k = 0; k < listed; ++k) ImGui::Text("%d  %s", r.first + k + 1, step_title(g->proj.steps[r.first + k]).c_str());
            if (r.count > listed) ImGui::TextDisabled("... and %d more", r.count - listed);
            ImGui::EndTooltip();
        }
        ImGui::PopID();
        ImGui::PopID();
    }

    int drop_from = -1, drop_to = -1;
    for (size_t i = 0; i < g->proj.steps.size(); ++i) {
        if (ws[i] <= 0) continue;  // folded into its block of calls
        auto& st = g->proj.steps[i];
        ImVec2 p0(origin.x + xs[i], origin.y + ruler_h + 4);
        ImVec2 p1(p0.x + ws[i], p0.y + block_h);
        ImGui::SetCursorScreenPos(p0);
        ImGui::PushID((int)i);
        ImGui::SetNextItemAllowOverlap();
        ImGui::InvisibleButton("blk", ImVec2(ws[i], block_h));
        bool hovered = ImGui::IsItemHovered();
        if (ImGui::IsItemClicked()) {
            g->sel = Sel::Step;
            g->sel_step = (int)i;
            if (i < g->info.step_start.size()) g->time = g->info.step_start[i] + g->info.step_duration[i];
            g->playing = false;
        }
        if (ImGui::BeginDragDropSource()) {
            int idx = (int)i;
            ImGui::SetDragDropPayload("STEP", &idx, sizeof(int));
            ImGui::Text("Move step %d", idx + 1);
            ImGui::EndDragDropSource();
        }
        if (ImGui::BeginDragDropTarget()) {
            if (auto* pl = ImGui::AcceptDragDropPayload("STEP")) { drop_from = *(int*)pl->Data; drop_to = (int)i; }
            ImGui::EndDragDropTarget();
        }
        ImU32 fill = st.kind == StepKind::Play ? col(52, 92, 140) : st.kind == StepKind::Wait ? col(70, 70, 78)
                   : st.kind == StepKind::Code ? col(120, 90, 40) : col(60, 110, 80);
        bool selected = (g->sel == Sel::Step || g->sel == Sel::Anim) && g->sel_step == (int)i;
        dl->AddRectFilled(p0, p1, fill, 4);
        dl->AddRect(p0, p1, selected ? col(255, 220, 80) : hovered ? col(200, 200, 210) : col(20, 20, 24), 4, 0, selected ? 2.f : 1.f);
        dl->PushClipRect(p0, p1, true);
        char head[64];
        snprintf(head, sizeof head, "%zu  %s", i + 1, step_kind_name(st.kind));
        dl->AddText(ImVec2(p0.x + 4, p0.y + 2), col(230, 230, 235), head);
        float ty = p0.y + ImGui::GetTextLineHeight() + 4;
        if (st.kind == StepKind::Play) {
            for (size_t k = 0; k < st.anims.size(); ++k) {
                auto& a = st.anims[k];
                auto* d = Registry::get().animation(a.type);
                ImVec2 r0(p0.x + 3, ty), r1(p1.x - 3, ty + ImGui::GetTextLineHeight() + 2);
                bool asel = g->sel == Sel::Anim && g->sel_step == (int)i && g->sel_anim == (int)k;
                dl->AddRectFilled(r0, r1, d && d->native ? col(70, 130, 90, asel ? 255 : 160) : col(150, 110, 40, asel ? 255 : 160), 3);
                std::string tgt;
                for (auto key : {"mobject", "vmobject"})
                    if (a.params.contains(key) && a.params[key].is_string()) { tgt = a.params[key]; break; }
                if (tgt.empty() && a.params.contains("mobjects") && a.params["mobjects"].is_array() && !a.params["mobjects"].empty())
                    tgt = a.params["mobjects"][0].get<std::string>();
                std::string label = a.type + (tgt.empty() ? "" : " " + tgt);
                dl->AddText(ImVec2(r0.x + 3, r0.y + 1), col(240, 240, 240), label.c_str());
                // clickable row
                ImGui::SetCursorScreenPos(r0);
                ImGui::PushID((int)k);
                if (ImGui::InvisibleButton("a", ImVec2(std::max(1.f, r1.x - r0.x), r1.y - r0.y))) {
                    g->sel = Sel::Anim;
                    g->sel_step = (int)i;
                    g->sel_anim = (int)k;
                }
                ImGui::PopID();
                ty = r1.y + 2;
            }
        } else if (st.kind == StepKind::Wait) {
            char b[32];
            snprintf(b, sizeof b, "%.2f s", st.duration);
            dl->AddText(ImVec2(p0.x + 4, ty), col(200, 200, 200), b);
        } else if (st.kind == StepKind::Add || st.kind == StepKind::Remove) {
            std::string s;
            for (auto& o : st.objects) s += (s.empty() ? "" : ", ") + o;
            dl->AddText(ImVec2(p0.x + 4, ty), col(200, 200, 200), s.c_str());
        } else if (!st.label.empty()) {
            dl->AddText(ImVec2(p0.x + 4, ty), col(200, 200, 200), st.label.c_str());
        } else if (st.kind == StepKind::Call) {  // what it does: obj.method(...)
            dl->AddText(ImVec2(p0.x + 4, ty), col(200, 200, 200), step_title(st).c_str());
        }
        dl->PopClipRect();
        if (hovered && ImGui::BeginTooltip()) {
            ImGui::Text("Step %zu: %s", i + 1, step_title(st).c_str());
            if (i < g->info.step_duration.size()) ImGui::TextDisabled("%.2f s (drag to reorder)", g->info.step_duration[i]);
            ImGui::EndTooltip();
        }
        ImGui::PopID();
    }
    if (drop_from >= 0 && drop_from != drop_to) {
        Step s = g->proj.steps[drop_from];
        g->proj.steps.erase(g->proj.steps.begin() + drop_from);
        g->proj.steps.insert(g->proj.steps.begin() + drop_to, s);
        g->sel = Sel::Step;
        g->sel_step = drop_to;
        mark_edited();
    }
    if (g->proj.steps.empty())
        dl->AddText(ImVec2(origin.x + 8, origin.y + ruler_h + 12), col(150, 150, 150),
                    "Timeline is empty. Add objects (they get a Create step) or animations from the library.");
    // playhead
    float px = origin.x + std::floor(time_to_x(g->time));  // (whole pixels, as the scroll: it does not tremble in the middle)
    dl->AddLine(ImVec2(px, origin.y), ImVec2(px, origin.y + ruler_h + 4 + block_h), col(255, 80, 80), 2);
    ImGui::SetCursorScreenPos(ImVec2(origin.x, origin.y + ruler_h + block_h + 6));
    ImGui::Dummy(ImVec2(content_w, 1));
    ImGui::EndChild();
}

// ------------------------------------------------------------------ windows
// ---- code completion popup ---------------------------------------------------------------
// The callback runs inside InputTextMultiline every frame while the code box has the focus. It
// tracks the cursor, refreshes the list while typing and inserts the chosen entry.
static void python_insert_completion(ImGuiInputTextCallbackData* data, int index) {
    if (index < 0 || index >= (int)g->py_comp.size()) return;
    const PyCompletion c = g->py_comp[index];
    int from = std::clamp((int)g->py_comp_from, 0, data->CursorPos);
    data->DeleteChars(from, data->CursorPos - from);
    data->InsertChars(from, c.insert.c_str());
    data->CursorPos = from + (int)c.insert.size();
    data->SelectionStart = data->SelectionEnd = data->CursorPos;
    g->py_comp.clear();
}

static void python_refresh_completions(ImGuiInputTextCallbackData* data, bool force) {
    size_t from = 0;
    g->py_comp = python_completions(std::string(data->Buf, data->BufTextLen), (size_t)data->CursorPos, &from, force);
    g->py_comp_from = from;
    g->py_comp_sel = 0;
}

static int python_code_callback(ImGuiInputTextCallbackData* data) {
    bool open = !g->py_comp.empty();
    if (data->EventFlag == ImGuiInputTextFlags_CallbackCompletion) {  // Tab
        if (open) python_insert_completion(data, g->py_comp_sel);
        else data->InsertChars(data->CursorPos, "    ");
        g->py_cursor = data->CursorPos;
        return 0;
    }
    if (data->EventFlag == ImGuiInputTextFlags_CallbackEdit) {  // the text changed: typing or deleting
        bool typed = data->CursorPos > 0 && g->py_cursor >= 0 && data->CursorPos >= g->py_cursor;
        if (typed || open) python_refresh_completions(data, false);
        return 0;
    }
    // ---- every frame
    if (g->py_accept >= 0) {  // an entry was clicked: the cursor is where it was before the click
        if (g->py_cursor >= 0) data->CursorPos = std::min(g->py_cursor, data->BufTextLen);
        python_insert_completion(data, g->py_accept);
        g->py_accept = -1;
        open = false;
    }
    if (open) {
        int n = (int)g->py_comp.size();
        // Up/Down already moved the text cursor; put it back and move the selection instead
        int step = (ImGui::IsKeyPressed(ImGuiKey_DownArrow) ? 1 : 0) - (ImGui::IsKeyPressed(ImGuiKey_UpArrow) ? 1 : 0);
        step += (ImGui::IsKeyPressed(ImGuiKey_PageDown) ? 8 : 0) - (ImGui::IsKeyPressed(ImGuiKey_PageUp) ? 8 : 0);
        if (step != 0 && g->py_cursor >= 0) {
            g->py_comp_sel = std::abs(step) == 1 ? (g->py_comp_sel + step + n) % n : std::clamp(g->py_comp_sel + step, 0, n - 1);
            data->CursorPos = data->SelectionStart = data->SelectionEnd = std::min(g->py_cursor, data->BufTextLen);
        } else if (ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false)) {
            // Enter already inserted a line break; take it out and insert the entry
            if (data->CursorPos > 0 && data->Buf[data->CursorPos - 1] == '\n') {
                data->DeleteChars(data->CursorPos - 1, 1);
                data->CursorPos = std::max(0, data->CursorPos);
            }
            python_insert_completion(data, g->py_comp_sel);
        } else if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
            g->py_comp.clear();
        } else if (data->CursorPos != g->py_cursor && data->CursorPos < (int)g->py_comp_from) {
            g->py_comp.clear();  // the cursor left the word
        } else if (data->CursorPos != g->py_cursor && !data->BufDirty) {
            python_refresh_completions(data, false);  // moved with the arrow keys or the mouse
        }
    }
    if (ImGui::GetIO().KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_Space, false)) python_refresh_completions(data, true);
    g->py_cursor = data->CursorPos;

    // where the cursor is on screen (the callback runs inside the text box's scrolling child window)
    const char* line = data->Buf + data->CursorPos;
    while (line > data->Buf && line[-1] != '\n') --line;
    int line_no = 0;
    for (const char* c = data->Buf; c < line; ++c) line_no += *c == '\n';
    ImVec2 pad = ImGui::GetStyle().FramePadding;
    float x = ImGui::CalcTextSize(line, data->Buf + data->CursorPos).x;
    g->py_caret = ImVec2(ImGui::GetWindowPos().x + pad.x + x - ImGui::GetScrollX(),
                         ImGui::GetWindowPos().y + pad.y + (line_no + 1) * ImGui::GetFontSize() - ImGui::GetScrollY());
    return 0;
}

// The list itself: drawn like a tooltip so the text box keeps the keyboard focus.
static void python_completion_popup() {
    g->py_popup_hovered = false;
    if (g->py_comp.empty()) return;
    int n = (int)g->py_comp.size();
    g->py_comp_sel = std::clamp(g->py_comp_sel, 0, n - 1);
    float row = ImGui::GetTextLineHeightWithSpacing();
    int rows = std::min(n, 10);
    float label_w = 0, detail_w = 0;
    for (auto& c : g->py_comp) {
        label_w = std::max(label_w, ImGui::CalcTextSize(c.label.c_str()).x);
        detail_w = std::max(detail_w, ImGui::CalcTextSize(c.detail.c_str()).x);
    }
    detail_w = std::min(detail_w, 360.f);
    ImVec2 size(label_w + detail_w + 60, rows * row + ImGui::GetStyle().WindowPadding.y * 2 + row);
    ImVec2 pos(g->py_caret.x, g->py_caret.y + 4);
    ImVec2 display = ImGui::GetIO().DisplaySize;
    if (pos.y + size.y > display.y) pos.y = g->py_caret.y - ImGui::GetFontSize() - size.y - 4;  // above the line
    pos.x = std::max(0.f, std::min(pos.x, display.x - size.x));
    ImGui::SetNextWindowPos(pos);
    ImGui::SetNextWindowSize(size);
    ImGuiWindowFlags flags = ImGuiWindowFlags_Tooltip | ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoMove |
                             ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
                             ImGuiWindowFlags_NoNav;
    if (ImGui::Begin("##py_complete", nullptr, flags)) {
        g->py_popup_hovered = ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows | ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
        ImGui::BeginChild("##list", ImVec2(0, rows * row));
        for (int i = 0; i < n; ++i) {
            auto& c = g->py_comp[i];
            ImGui::PushID(i);
            bool selected = i == g->py_comp_sel;
            if (ImGui::Selectable(c.label.c_str(), selected, ImGuiSelectableFlags_SpanAllColumns)) g->py_accept = i;
            if (selected) ImGui::SetScrollHereY(0.5f);
            ImGui::SameLine(label_w + 30);
            ImGui::TextDisabled("%s", c.detail.c_str());
            ImGui::PopID();
        }
        ImGui::EndChild();
        ImGui::TextDisabled("%d/%d   Up/Down select, Enter or Tab insert, Esc close, Ctrl+Space show", g->py_comp_sel + 1, n);
    }
    ImGui::End();
}

// Rebuilds the project from the text in the code window.
static void apply_python_code() {
    Project pr;
    std::vector<std::string> notes;
    std::string err;
    std::vector<std::string> issues;
    if (!Project::from_python(g->py_text, pr, &notes, &err, &issues)) {
        g->py_issues = issues;
        g->py_error = err;
        set_status("Python not applied: " + err);
        return;
    }
    if (!notes.empty() && !import_sync) {
        // The text computes its objects: as when such a script is opened, Python runs it once (import_script), on the thread.
        if (import_running()) { set_status("Still importing: apply again in a moment"); return; }
        static int counter = 0;
        std::error_code ec;
        fs::path dir = fs::temp_directory_path(ec) / ("manimcpp_apply_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) +
                                                      "_" + std::to_string(counter++));
        fs::create_directories(dir, ec);
        fs::path file = dir / "code.py";
        { std::ofstream out(file, std::ios::binary); out << g->py_text; }
        std::string from = g->source_path.empty() ? std::string() : fs::path(g->source_path).parent_path().string();
        import_start(file.string(), "", false, true, from);
        return;
    }
    applied_python(pr, notes, issues);
}
static void applied_python(const Project& pr, const std::vector<std::string>& notes, const std::vector<std::string>& issues) {
    g->proj = pr;
    g->py_notes = notes;
    g->py_issues = issues;
    g->py_error.clear();
    g->py_dirty = false;  // the window shows the regenerated (normalised) code again
    g->py_fresh = true;
    if (g->sel == Sel::Object && !g->proj.object(g->sel_obj)) g->sel = Sel::Scene;
    if ((g->sel == Sel::Step || g->sel == Sel::Anim) && g->sel_step >= (int)g->proj.steps.size()) g->sel = Sel::Scene;
    if (g->sel == Sel::Anim && g->sel_step >= 0 && g->sel_anim >= (int)g->proj.steps[g->sel_step].anims.size()) g->sel = Sel::Step;
    mark_edited();
    set_status(notes.empty() ? "Timeline rebuilt from the Python code"
                             : "Timeline rebuilt; " + std::to_string(notes.size()) + " line(s) kept as Python code steps");
}

static void python_window() {
    if (!g->show_python) return;
    ImGui::SetNextWindowSize(ImVec2(760, 600), ImGuiCond_FirstUseEver);
    {   // Never larger than nine tenths of the program's window: a double click on its corner or edge makes an ImGui window as
        // large as its content asks for, which for a long text is the whole program window, with every edge out of reach.
        const ImGuiViewport* vp = ImGui::GetMainViewport();
        ImGui::SetNextWindowSizeConstraints(ImVec2(360, 240), ImVec2(std::max(360.0f, vp->WorkSize.x * 0.9f), std::max(240.0f, vp->WorkSize.y * 0.9f)));
    }
    if (ImGui::Begin("Python (Manim) code", &g->show_python)) {
        {   // ... and all of it inside (also a window that was saved larger, or outside, before)
            const ImGuiViewport* vp = ImGui::GetMainViewport();
            ImVec2 pos = ImGui::GetWindowPos(), size = ImGui::GetWindowSize();
            ImVec2 to(std::clamp(pos.x, vp->WorkPos.x, std::max(vp->WorkPos.x, vp->WorkPos.x + vp->WorkSize.x - size.x)),
                      std::clamp(pos.y, vp->WorkPos.y, std::max(vp->WorkPos.y, vp->WorkPos.y + vp->WorkSize.y - size.y)));
            if ((to.x != pos.x || to.y != pos.y) && !ImGui::IsMouseDown(0)) ImGui::SetWindowPos(to);
        }
        // The project as code. Writing it takes time for a large project (code steps that hold data): then it is written
        // again twice a second at most, not at every frame.
        static std::string generated;
        static double generated_at = -1, generated_cost = 0;
        if (generated_at < 0 || generated_cost < 0.004 || ImGui::GetTime() - generated_at > 0.5 || g->py_fresh) {
            auto t0 = std::chrono::steady_clock::now();
            generated = g->proj.to_python();
            generated_cost = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
            generated_at = ImGui::GetTime();
            g->py_fresh = false;
        }
        if (!g->py_dirty && g->py_text != generated) g->py_text = generated;  // follow the project until the text is edited

        ImGui::BeginDisabled(!g->py_dirty);
        bool apply = ImGui::Button(g->py_dirty && !g->py_issues.empty() ? "Apply anyway" : "Apply to timeline");
        ImGui::SetItemTooltip("Rebuild every object and step from this code (Ctrl+Enter). Undo with Ctrl+Z.");
        ImGui::SameLine();
        if (ImGui::Button("Discard edits")) { g->py_dirty = false; g->py_text = generated; g->py_error.clear(); g->py_issues.clear(); }
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button("Copy")) ImGui::SetClipboardText(g->py_text.c_str());
        ImGui::SameLine();
        if (ImGui::Button("Save .py")) {
            std::string out = (g->path.empty() ? g->proj.scene_name : fs::path(g->path).stem().string()) + ".py";
            std::ofstream(out) << g->py_text;
            set_status("Wrote " + fs::absolute(out).string());
        }
        ImGui::SameLine();
        if (g->py_dirty && !g->py_issues.empty())
            ImGui::TextColored({1, 0.5f, 0.4f, 1}, "%zu possible mistake(s) - see below", g->py_issues.size());
        else if (g->py_dirty) ImGui::TextColored({1, 0.8f, 0.3f, 1}, "Edited - not applied yet, no mistakes found");
        else ImGui::TextDisabled("Live: follows the timeline. Edit the code, then Apply.");

        bool has_notes = !g->py_notes.empty() || !g->py_error.empty() || !g->py_issues.empty();
        float notes_h = has_notes ? ImGui::GetTextLineHeightWithSpacing() *
                                        (python_problem(g->py_notes) ? 9.f : g->py_notes_open ? 9.f :
                                         (float)std::min<size_t>(9, g->py_notes.size() + g->py_issues.size() + 3)) : 0;
        if (g->py_refocus) { ImGui::SetKeyboardFocusHere(); g->py_refocus = false; }
        // While the list is open, Esc closes the list; without this the text box would take
        // Esc as "cancel editing" and restore the text from before it got the focus.
        if (!g->py_comp.empty() && ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
            g->py_comp.clear();
            ImGui::SetKeyOwner(ImGuiKey_Escape, ImGui::GetID("##py_escape"), ImGuiInputFlags_LockThisFrame);
        }
        bool code_changed = ImGui::InputTextMultiline(
            "##code", &g->py_text, ImVec2(-FLT_MIN, -notes_h - (has_notes ? 4.0f : FLT_MIN)),
            // Tab goes to the callback: it inserts the selected entry, or four spaces
            ImGuiInputTextFlags_CallbackAlways | ImGuiInputTextFlags_CallbackEdit | ImGuiInputTextFlags_CallbackCompletion,
            python_code_callback);
        bool code_active = ImGui::IsItemActive();
        bool keep = code_active || g->py_popup_hovered || g->py_refocus;
        if (g->py_accept >= 0 && !code_active) g->py_refocus = true;  // clicked an entry: back to the text box
        else if (!keep) g->py_comp.clear();
        python_completion_popup();
        if (code_changed) {
            g->py_dirty = g->py_text != generated;
            g->py_check_at = ImGui::GetTime() + (g->py_text.size() > 20000 ? 0.4 : 0.0);  // a long text: once the typing pauses
        }
        if (g->py_check_at >= 0 && ImGui::GetTime() >= g->py_check_at) {
            // typo check while typing, before anything is applied
            g->py_check_at = -1;
            Project scratch;
            g->py_issues.clear();
            g->py_error.clear();
            if (g->py_dirty) Project::from_python(g->py_text, scratch, nullptr, &g->py_error, &g->py_issues);
        }
        if (g->py_dirty && ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows) && ImGui::GetIO().KeyCtrl &&
            ImGui::IsKeyPressed(ImGuiKey_Enter, false))
            apply = true;
        if (has_notes) {
            ImGui::BeginChild("##notes", ImVec2(-FLT_MIN, -FLT_MIN));
            // Python could not run the script: that is the reason for everything below it, so it is said first and in full
            PythonProblem problem;
            const bool blocked = python_problem(g->py_notes, &problem);
            if (blocked) python_problem_text(problem);
            // The notes themselves can be thousands of lines (a loop written out step by step): a count, and all of them
            // only when asked for. Every line is copied by a click on it, all of them by the button.
            const size_t first_note = blocked ? 1 : 0, n_notes = g->py_notes.size() - first_note;
            const size_t n_lines = n_notes + g->py_issues.size() + (g->py_error.empty() ? 0 : 1);
            const bool few = n_lines <= 6;
            if (n_lines) {
                if (!few) {
                    if (ImGui::SmallButton(g->py_notes_open ? "Hide the details" : ("Show all " + std::to_string(n_lines) + " details").c_str()))
                        g->py_notes_open = !g->py_notes_open;
                    ImGui::SameLine();
                }
                if (ImGui::SmallButton("Copy all")) {
                    std::string all = g->py_error.empty() ? "" : "Cannot apply: " + g->py_error + "\n";
                    for (auto& n : g->py_issues) all += n + "\n";
                    for (auto& n : g->py_notes) all += n + "\n";
                    ImGui::SetClipboardText(all.c_str());
                    set_status("Copied to the clipboard");
                }
                ImGui::SameLine();
                if (few || g->py_notes_open) ImGui::TextDisabled("or click a line to copy it");
                else ImGui::TextDisabled("%zu possible mistake(s), %zu line(s) the editor has no step for", g->py_issues.size(), n_notes);
            }
            if (!g->py_error.empty()) copyable_text({1, 0.5f, 0.4f, 1}, "Cannot apply: " + g->py_error);
            if (few || g->py_notes_open) {
                for (auto& n : g->py_issues) copyable_text({1, 0.6f, 0.45f, 1}, n);
                if (n_notes)
                    ImGui::TextDisabled("Lines the editor has no step for (kept as Python code steps, rendered only by Python Manim):");
                // (a note can hold a whole table of numbers, and there can be thousands: the start of each, the first 200)
                size_t shown = 0;
                for (size_t k = first_note; k < g->py_notes.size(); ++k) {
                    const std::string& n = g->py_notes[k];
                    if (++shown > 200) { ImGui::TextDisabled("... and %zu more (Copy all has them)", n_notes - 200); break; }
                    size_t cut = std::min(n.find('\n'), (size_t)300);
                    while (cut < n.size() && ((unsigned char)n[cut] & 0xC0) == 0x80) --cut;  // (a whole UTF-8 character)
                    if (cut >= n.size()) { copyable_text(ImGui::GetStyleColorVec4(ImGuiCol_Text), n, true); continue; }
                    ImGui::Bullet();
                    ImGui::TextUnformatted((n.substr(0, cut) + " ...").c_str());
                    if (ImGui::IsItemHovered()) { ImGui::SetMouseCursor(ImGuiMouseCursor_Hand); ImGui::SetTooltip("Click to copy (all of it)"); }
                    if (ImGui::IsItemClicked()) { ImGui::SetClipboardText(n.c_str()); set_status("Copied to the clipboard"); }
                }
            }
            ImGui::EndChild();
        }
        if (apply && g->py_dirty) apply_python_code();
    }
    ImGui::End();
}

static void sync_window() {
    if (!g->show_sync) return;
    ImGui::SetNextWindowSize(ImVec2(760, 600), ImGuiCond_FirstUseEver);
    if (ImGui::Begin("Manim sync & coverage", &g->show_sync)) {
        auto& api = manim_api();
        if (api.loaded) ImGui::Text("Manim API: version %s  (%s)", api.manim_version.c_str(), api.path.c_str());
        else ImGui::TextColored({1, 0.5f, 0.4f, 1}, "No Manim API loaded: %s", api.error.c_str());
        ImGui::TextWrapped("ManimCpp reads Manim's classes, parameters and defaults from data/manim_api.json. "
                           "Sync after upgrading Manim: new classes appear in the library at once (rendered with "
                           "Python Manim) and changed defaults are picked up by the C++ versions.");
        ImGui::BeginDisabled(g->job.running());
        if (ImGui::Button("Sync from installed Manim")) start_sync(false);
        ImGui::SameLine();
        if (ImGui::Button("pip install -U manim, then sync")) start_sync(true);
        ImGui::SameLine();
        if (ImGui::Button("Reload JSON")) reload_api();
        ImGui::EndDisabled();
        ImGui::SetNextItemWidth(260);
        ImGui::InputText("Python executable", &g->settings.python);

        auto& reg = Registry::get();
        int nm = 0, na = 0, tm = 0, ta = 0;
        for (auto& m : reg.mobjects()) { tm++; nm += m.native; }
        for (auto& a : reg.animations()) { if (!a.animate_method.empty()) continue; ta++; na += a.native; }
        ImGui::SeparatorText("Coverage");
        ImGui::Text("Mobjects: %d native C++ / %d total", nm, tm);
        ImGui::ProgressBar(tm ? nm / (float)tm : 0, ImVec2(-FLT_MIN, 0));
        ImGui::Text("Animations: %d native C++ / %d total", na, ta);
        ImGui::ProgressBar(ta ? na / (float)ta : 0, ImVec2(-FLT_MIN, 0));
        int nr = 0;
        for (auto& r : api.rate_functions) nr += has_rate_func(r);
        ImGui::Text("Rate functions: %d / %zu", nr, api.rate_functions.size());

        if (ImGui::CollapsingHeader("Native classes: parameters Manim has that C++ does not")) {
            ImGui::TextDisabled("These can still be passed through 'extra_kwargs' for Python rendering.");
            auto list = [&](auto& defs, bool anims) {
                for (auto& d : defs) {
                    if (!d.native) continue;
                    const ApiClass* c = anims ? (api.animations.count(d.name) ? &api.animations.at(d.name) : nullptr)
                                              : (api.mobjects.count(d.name) ? &api.mobjects.at(d.name) : nullptr);
                    if (!c) continue;
                    std::string missing;
                    for (auto& p : c->params)
                        if (p.kind != "kwargs" && !d.param(p.name)) missing += (missing.empty() ? "" : ", ") + p.name;
                    if (!missing.empty()) ImGui::BulletText("%s: %s", d.name.c_str(), missing.c_str());
                }
            };
            list(reg.mobjects(), false);
            list(reg.animations(), true);
        }
        if (ImGui::CollapsingHeader("Not yet ported to C++ (Python Manim renders these)")) {
            std::string s;
            for (auto& m : reg.mobjects()) if (!m.native) s += m.name + "  ";
            ImGui::TextWrapped("Mobjects: %s", s.c_str());
            s.clear();
            for (auto& a : reg.animations()) if (!a.native) s += a.name + "  ";
            ImGui::TextWrapped("Animations: %s", s.c_str());
        }
        bool any_change = false;
        if (!api.changes.is_null())
            for (auto sec : {"mobjects", "animations"})
                if (api.changes.contains(sec))
                    for (auto k : {"added", "removed", "changed"}) any_change |= !api.changes[sec][k].empty();
        if (any_change && ImGui::CollapsingHeader("Changes since the previous sync", ImGuiTreeNodeFlags_DefaultOpen)) {
            ImGui::Text("%s -> %s", api.changes.value("from_version", json("?")).dump().c_str(),
                        api.changes.value("to_version", json("?")).dump().c_str());
            for (auto sec : {"mobjects", "animations"}) {
                if (!api.changes.contains(sec)) continue;
                auto& c = api.changes[sec];
                auto join = [](const json& a) { std::string s; for (auto& x : a) s += x.get<std::string>() + " "; return s; };
                if (!c["added"].empty()) ImGui::TextWrapped("New %s: %s", sec, join(c["added"]).c_str());
                if (!c["removed"].empty()) ImGui::TextWrapped("Removed %s: %s", sec, join(c["removed"]).c_str());
                for (auto& [cls, ch] : c["changed"].items()) ImGui::BulletText("%s: %s", cls.c_str(), ch.dump().c_str());
            }
        }
    }
    ImGui::End();
}

static void render_window() {
    if (!g->show_render) return;
    ImGui::SetNextWindowSize(ImVec2(560, 330), ImGuiCond_FirstUseEver);
    if (ImGui::Begin("Render", &g->show_render)) {
        ImGui::SeparatorText("C++ engine (fast, native classes only)");
        ImGui::InputText("Output file", &g->video_path);
        ImGui::InputText("ffmpeg", &g->settings.ffmpeg);
        {
            // "auto" = GPU hardware encoder when ffmpeg has a working one, otherwise libx264.
#ifdef __APPLE__
            const char* labels[] = {"Auto (libx264: the fastest on a Mac)", "CPU (libx264)", "NVIDIA (h264_nvenc)", "Intel (h264_qsv)",
                                    "AMD (h264_amf)", "Apple (h264_videotoolbox)"};
#else
            const char* labels[] = {"Auto (GPU above 1080p, if available)", "CPU (libx264)", "NVIDIA (h264_nvenc)", "Intel (h264_qsv)",
                                    "AMD (h264_amf)", "Apple (h264_videotoolbox)"};
#endif
            const char* values[] = {"auto", "cpu", "h264_nvenc", "h264_qsv", "h264_amf", "h264_videotoolbox"};
            int ei = 0;
            for (int k = 0; k < 6; ++k) if (g->settings.encoder == values[k]) ei = k;
            if (ImGui::Combo("Encoder", &ei, labels, 6)) g->settings.encoder = values[ei];
            ImGui::SetNextItemWidth(120);
            ImGui::InputInt("Render threads (0 = all CPU cores)", &g->settings.threads);
            g->settings.threads = std::clamp(g->settings.threads, 0, 256);
        }
        ImGui::BeginDisabled(g->job.running());
        if (ImGui::Button("Render MP4 with C++")) start_native_render();
        ImGui::SameLine();
        if (ImGui::Button("Fast render")) start_native_render(true);
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("Plays the timeline once instead of once per frame: several times quicker when the scene has\n"
                              "updaters or always_redraw. Good for checking while coding; the picture is not always exactly\n"
                              "that of Render MP4. Writes <output>_fast.mp4, so the two can be compared.");
        ImGui::SameLine();
        if (ImGui::Button("Save current frame as PNG")) {
            std::string out = fs::path(g->video_path).replace_extension(".png").string();
            if (!fs::path(out).parent_path().empty()) fs::create_directories(fs::path(out).parent_path());
            EvalOptions o; o.show_all = g->editor_view;
            if (export_frame_png(g->proj, g->time, out, g->proj.pixel_width, g->proj.pixel_height, o)) set_status("Wrote " + out);
        }
        ImGui::EndDisabled();
        ImGui::SeparatorText("Python Manim (everything, incl. Python-only classes)");
        ImGui::InputText("Python", &g->settings.python);
        const char* q[] = {"l (480p15)", "m (720p30)", "h (1080p60)", "p (1440p60)", "k (2160p60)"};
        const char* qv = "lmhpk";
        int qi = (int)std::string(qv).find(g->settings.manim_quality);
        if (ImGui::Combo("Quality", &qi, q, 5)) g->settings.manim_quality = std::string(1, qv[qi]);
        ImGui::InputText("Output folder", &g->settings.output_dir);
        ImGui::BeginDisabled(g->job.running());
        if (ImGui::Button("Render with Python Manim")) start_python_render();
        ImGui::EndDisabled();
        if (g->job.running()) {
            ImGui::ProgressBar((float)g->job.progress(), ImVec2(-80, 0));
            ImGui::SameLine();
            if (ImGui::Button("Cancel")) g->job.cancel();
        }
    }
    ImGui::End();
}

static void log_window() {
    if (!g->show_log) return;
    ImGui::SetNextWindowSize(ImVec2(700, 360), ImGuiCond_FirstUseEver);
    if (ImGui::Begin("Job log", &g->show_log)) {
        ImGui::Text("%s %s", g->job.title().c_str(), g->job.running() ? "(running...)" : "");
        if (g->job.running() && g->job.progress() > 0) ImGui::ProgressBar((float)g->job.progress());
        std::string log = g->job.log();
        ImGui::BeginChild("log", ImVec2(0, 0), ImGuiChildFlags_Borders);
        ImGui::TextUnformatted(log.c_str());
        if (g->job.running()) ImGui::SetScrollHereY(1.0f);
        ImGui::EndChild();
    }
    ImGui::End();
}

// ======================================================================== value trackers
static bool is_tracker(const std::string& type) { return type == "ValueTracker" || type == "ComplexValueTracker"; }
// Where `id` stands as a name of its own in `text` (not as a part of a longer name), or npos.
static size_t find_name(const std::string& text, const std::string& id, size_t from = 0) {
    auto word = [](char c) { return std::isalnum((unsigned char)c) || c == '_'; };
    for (size_t i = text.find(id, from); i != std::string::npos; i = text.find(id, i + 1))
        if ((i == 0 || !word(text[i - 1])) && (i + id.size() >= text.size() || !word(text[i + id.size()]))) return i;
    return std::string::npos;
}
// Does the text change the tracker (tracker.set_value(...), tracker.animate..., tracker.increment_value(...))?
static bool changes_name(const std::string& text, const std::string& id) {
    for (size_t i = find_name(text, id); i != std::string::npos; i = find_name(text, id, i + 1))
        for (const char* m : {".animate", ".set_value", ".increment_value", ".__imul__", ".__itruediv__", ".__ifloordiv__", ".__imod__", ".__ipow__"})
            if (text.compare(i + id.size(), std::strlen(m), m) == 0) return true;
    return false;
}
// The part of a long expression around the first place it mentions `id`.
static std::string excerpt(const std::string& text, const std::string& id) {
    size_t at = find_name(text, id);
    if (text.size() <= 170 || at == std::string::npos) return text.substr(0, 170);
    int n = 0;
    for (size_t i = at; i != std::string::npos; i = find_name(text, id, i + 1)) ++n;
    size_t a = at > 50 ? at - 50 : 0, b = std::min(text.size(), at + id.size() + 90);
    while (a > 0 && ((unsigned char)text[a] & 0xC0) == 0x80) --a;  // not inside a UTF-8 character
    while (b < text.size() && ((unsigned char)text[b] & 0xC0) == 0x80) ++b;
    return (a ? "... " : "") + text.substr(a, b - a) + (b < text.size() ? " ..." : "") + (n > 1 ? "   (" + std::to_string(n) + " times)" : "");
}
static std::string value_text(const json& v) { return v.is_string() ? v.get<std::string>() : v.dump(); }
// An animation as it is written: animate.set_value(2.0)  rate_func=linear
static std::string anim_text(const AnimEntry& a) {
    static const std::set<std::string> skip = {"mobject", "vmobject", "run_time", "rate_func", "lag_ratio", "extra_kwargs"};
    std::string out = a.type, rate;
    if (a.params.is_object()) {
        std::vector<std::pair<std::string, std::string>> args;
        for (auto& [k, v] : a.params.items()) {
            if (k == "rate_func" && v.is_string()) rate = v.get<std::string>();
            if (skip.count(k) || v.is_null() || (v.is_string() && v.get<std::string>().empty())) continue;
            args.push_back({k, value_text(v)});
        }
        if (a.type == "animate" && a.params.contains("methods") && a.params["methods"].is_string()) out += "." + a.params["methods"].get<std::string>();
        else {
            out += "(";
            for (size_t i = 0; i < args.size(); ++i) out += (i ? ", " : "") + (args.size() == 1 ? "" : args[i].first + "=") + args[i].second;
            out += ")";
        }
    }
    return out + (rate.empty() ? "" : "   rate_func=" + rate);
}

// Reads the project: for every tracker, what changes it and what reads it.
static void trackers_scan() {
    g->trackers.clear();
    update_links();
    static const std::set<std::string> prose = {"text", "tex_strings", "code", "font", "language", "extra_kwargs"};
    for (auto& t : g->proj.objects) {
        if (!is_tracker(t.type)) continue;
        App::TrackerInfo tr;
        tr.id = t.id;
        tr.type = t.type;
        const std::string& id = t.id;
        for (size_t k = 0; k < t.methods.size(); ++k) {  // tracker.add_updater(lambda m, dt: m.increment_value(dt)) and the like
            App::TrackerUse u;
            u.who = id;
            u.where = "when it is made";
            std::string args;
            for (auto& [pk, pv] : t.methods[k].params.items())
                if (!pv.is_null() && !(pv.is_string() && pv.get<std::string>().empty())) args += (args.empty() ? "" : ", ") + value_text(pv);
            u.text = "." + t.methods[k].name + "(" + args + ")";
            if (t.methods[k].name == "add_updater") { u.fn_where = 1; u.fn_index = (int)k; }
            tr.writes.push_back(u);
        }
        std::set<std::string> readers;
        for (auto& o : g->proj.objects) {
            if (o.id == id) continue;
            if (o.params.is_object())
                for (auto& [pk, pv] : o.params.items()) {
                    if (prose.count(pk)) continue;
                    std::string text = value_text(pv);
                    if (find_name(text, id) == std::string::npos) continue;
                    App::TrackerUse u;
                    u.who = o.id;
                    u.where = o.type + " - " + pk;
                    u.text = excerpt(text, id);
                    if (o.type == "always_redraw" && pk == "func" && pv.is_string()) u.fn_where = 0;
                    tr.reads.push_back(u);
                    readers.insert(o.id);
                }
            for (size_t k = 0; k < o.methods.size(); ++k)
                for (auto& [pk, pv] : o.methods[k].params.items()) {
                    std::string text = value_text(pv);
                    if (find_name(text, id) == std::string::npos) continue;
                    App::TrackerUse u;
                    u.who = o.id;
                    u.where = "." + o.methods[k].name + "(" + pk + ")";
                    u.text = excerpt(text, id);
                    if (o.methods[k].name == "add_updater" && pk == "update_function" && pv.is_string()) { u.fn_where = 1; u.fn_index = (int)k; }
                    (changes_name(text, id) ? tr.writes : tr.reads).push_back(u);
                    readers.insert(o.id);
                }
        }
        for (size_t si = 0; si < g->proj.steps.size(); ++si) {
            auto& st = g->proj.steps[si];
            App::TrackerUse u;
            u.step = (int)si;
            if (st.kind == StepKind::Play) {
                for (size_t ai = 0; ai < st.anims.size(); ++ai) {
                    auto& a = st.anims[ai];
                    std::string tgt, all = a.params.dump();
                    for (auto key : {"mobject", "vmobject"})
                        if (a.params.contains(key) && a.params[key].is_string()) { tgt = a.params[key].get<std::string>(); break; }
                    if (tgt != id && find_name(all, id) == std::string::npos) continue;
                    u.anim = (int)ai;
                    u.who = tgt;
                    u.where = a.type;
                    u.text = anim_text(a);
                    bool writes = tgt == id || changes_name(all, id);
                    if (tgt != id) { u.text = excerpt(u.text, id); if (!tgt.empty()) readers.insert(tgt); }
                    (writes ? tr.writes : tr.reads).push_back(u);
                }
            } else if (st.kind == StepKind::Call && !st.objects.empty()) {
                bool own = st.objects[0] == id;
                if (!own && find_name(st.code, id) == std::string::npos) continue;
                u.who = st.objects[0];
                u.where = "call";
                u.text = st.objects[0] + "." + excerpt(st.code, id);
                if (st.code.rfind("add_updater(", 0) == 0) { u.fn_where = 2; u.fn_index = (int)si; }
                if (!own) readers.insert(st.objects[0]);
                (own || changes_name(st.code, id) ? tr.writes : tr.reads).push_back(u);
            } else if (st.kind == StepKind::Code) {
                if (find_name(st.code, id) == std::string::npos) continue;
                u.where = "Python code (only Python Manim runs it)";
                u.text = excerpt(st.code, id);
                (changes_name(st.code, id) ? tr.writes : tr.reads).push_back(u);
            } else if (std::find(st.objects.begin(), st.objects.end(), id) != st.objects.end()) {
                u.who = id;
                u.where = step_kind_name(st.kind);
                u.text = st.kind == StepKind::Add ? "self.add(" + id + "): its updaters run from here on"
                       : st.kind == StepKind::Remove ? "self.remove(" + id + ")" : st.method + "(" + id + ")";
                tr.reads.push_back(u);
            }
        }
        for (auto& f : followers_of(id)) if (!readers.count(f)) tr.indirect.insert(f);
        g->trackers.push_back(tr);
    }
}

// One evaluation of the whole timeline, frame by frame, on a thread of its own: the value of every tracker at every frame.
static void trackers_reap(bool all) {
    for (auto it = g->tr_threads.begin(); it != g->tr_threads.end();) {
        if (all) it->second->cancel = true;
        if (all || it->second->done) { it->first.join(); it = g->tr_threads.erase(it); }
        else ++it;
    }
}
static void trackers_start() {
    if (g->tr_job) g->tr_job->cancel = true;
    g->tr_job.reset();
    trackers_reap(false);
    std::vector<std::string> ids;
    for (auto& t : g->trackers) ids.push_back(t.id);
    if (ids.empty()) { g->tr_curves.clear(); return; }
    auto job = std::make_shared<App::TrackerJob>();
    g->tr_job = job;
    EvalOptions opt;
    opt.show_all = g->editor_view;
    opt.no_traces = true;
    g->tr_threads.emplace_back(std::thread([job, ids, opt, proj = g->proj]() mutable {
        struct Stop {};
        auto sample = [&](double t, const std::map<std::string, MobPtr>& objects) {
            if (job->cancel) throw Stop{};
            std::lock_guard<std::mutex> l(job->mu);
            for (auto& id : ids) {
                auto it = objects.find(id);
                if (it == objects.end() || !it->second || it->second->points.empty()) continue;  // not made yet
                auto& c = job->curves[id];
                const Vec3& p = it->second->points[0];
                if (!c.t.empty() && c.t.back() >= t - 1e-9) { c.re.back() = (float)p.x; c.im.back() = (float)p.y; continue; }
                c.t.push_back(t);
                c.re.push_back((float)p.x);
                c.im.push_back((float)p.y);
            }
        };
        opt.each_frame = sample;
        try {
            EvalInfo inf;
            evaluate(proj, 1e18, &inf, opt);
            sample(inf.total, inf.objects);
        } catch (Stop&) {
        } catch (std::exception& e) {
            std::lock_guard<std::mutex> l(job->mu);
            job->error = e.what();
        } catch (...) {
        }
        job->done = true;
    }), job);
}
static void trackers_tick() {
    double now = ImGui::GetTime();
    if (g->tr_seen != g->revision) { g->tr_seen = g->revision; g->tr_due = now + (g->tr_revision < 0 ? 0.0 : 0.4); }
    if (g->tr_revision != g->tr_seen && now >= g->tr_due && !ImGui::IsAnyItemActive()) {
        g->tr_revision = g->tr_seen;
        trackers_scan();
        trackers_start();
    }
    if (g->tr_job) {
        // the curves of the scene as it was stay until the new ones are complete, unless there are none yet
        bool done = g->tr_job->done;
        bool have = false;
        for (auto& t : g->trackers) have |= g->tr_curves.count(t.id) > 0;
        if (done || !have || g->tr_partial) {
            std::lock_guard<std::mutex> l(g->tr_job->mu);
            g->tr_curves = g->tr_job->curves;
            g->tr_error = g->tr_job->error;
            g->tr_partial = !done;
        }
        if (done) g->tr_job.reset();
    }
}
// The value at time t (between two frames: the earlier one), or with `after` at the first frame at or after t.
static bool curve_at(const App::TrackerCurve& c, double t, bool after, double& re, double& im) {
    if (c.t.empty()) return false;
    size_t i;
    if (after) {
        i = (size_t)(std::lower_bound(c.t.begin(), c.t.end(), t - 1e-6) - c.t.begin());
        if (i == c.t.size()) --i;
    } else {
        i = (size_t)(std::upper_bound(c.t.begin(), c.t.end(), t + 1e-6) - c.t.begin());
        if (i == 0) return false;
        --i;
    }
    re = c.re[i];
    im = c.im[i];
    return true;
}
static std::string tracker_value_text(bool complex, double re, double im) {
    char b[80];
    if (complex) snprintf(b, sizeof b, "%.4g %c %.4gj", re, im < 0 ? '-' : '+', std::abs(im));
    else snprintf(b, sizeof b, "%.4g", re);
    return b;
}
// The value over the whole timeline. The steps that change it are shaded; a click or a drag moves the playhead.
static void tracker_plot(const App::TrackerInfo& tr, const App::TrackerCurve* c) {
    bool complex = tr.type == "ComplexValueTracker";
    float w = std::max(60.f, ImGui::GetContentRegionAvail().x), h = ImGui::GetFontSize() * 4.6f;
    ImVec2 p0 = ImGui::GetCursorScreenPos(), p1(p0.x + w, p0.y + h);
    ImGui::InvisibleButton("plot", ImVec2(w, h));
    bool hovered = ImGui::IsItemHovered(), active = ImGui::IsItemActive();
    auto* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(p0, p1, col(18, 19, 24), 3);
    const double total = std::max(g->info.total, 1e-6);
    const float pad = 5;
    auto tx = [&](double t) { return p0.x + pad + (float)(std::clamp(t / total, 0.0, 1.0)) * (w - 2 * pad); };
    for (size_t k = 0; k < g->info.step_start.size() && k < g->info.step_duration.size(); ++k)
        if (g->info.step_duration[k] > 0 && k > 0) dl->AddLine(ImVec2(tx(g->info.step_start[k]), p0.y), ImVec2(tx(g->info.step_start[k]), p1.y), col(255, 255, 255, 18));
    for (auto& u : tr.writes) {
        if (u.step < 0 || u.step >= (int)g->info.step_start.size() || u.step >= (int)g->info.step_duration.size()) continue;
        double s = g->info.step_start[u.step], d = g->info.step_duration[u.step];
        if (d > 0) dl->AddRectFilled(ImVec2(tx(s), p0.y), ImVec2(tx(s + d), p1.y), col(230, 150, 60, 46));
        else dl->AddLine(ImVec2(tx(s), p0.y), ImVec2(tx(s), p1.y), col(230, 150, 60, 150));
    }
    double lo = 0, hi = 0;
    bool any = c && !c->t.empty();
    if (any) {
        lo = hi = c->re[0];
        for (size_t i = 0; i < c->t.size(); ++i) {
            lo = std::min(lo, (double)c->re[i]); hi = std::max(hi, (double)c->re[i]);
            if (complex) { lo = std::min(lo, (double)c->im[i]); hi = std::max(hi, (double)c->im[i]); }
        }
    }
    double span = hi - lo < 1e-9 ? 1.0 : hi - lo, base = hi - lo < 1e-9 ? lo - 0.5 : lo;
    auto ty = [&](double v) { return p1.y - pad - (float)((v - base) / span) * (h - 2 * pad); };
    if (any) {
        for (int part = complex ? 1 : 0; part >= 0; --part) {
            auto& v = part ? c->im : c->re;
            std::vector<ImVec2> pts;
            for (size_t i = 0; i < c->t.size(); ++i) {
                ImVec2 q(tx(c->t[i]), ty(v[i]));
                if (i > 0 && i + 1 < c->t.size() && std::abs(q.x - pts.back().x) < 0.5f && std::abs(q.y - pts.back().y) < 0.5f) continue;
                if (i > 0 && c->t[i] - c->t[i - 1] > 1.5 / std::max(1, g->proj.fps)) pts.push_back(ImVec2(q.x, pts.back().y));  // held, then a jump
                pts.push_back(q);
            }
            if (pts.size() == 1) pts.push_back(ImVec2(p1.x - pad, pts[0].y));
            dl->AddPolyline(pts.data(), (int)pts.size(), part ? col(240, 130, 200) : col(110, 195, 255), 0, 1.6f);
        }
        char b[48];
        snprintf(b, sizeof b, "%.4g", hi);
        dl->AddText(ImVec2(p0.x + 6, p0.y + 2), col(150, 150, 160), b);
        if (hi - lo >= 1e-9) {
            snprintf(b, sizeof b, "%.4g", lo);
            dl->AddText(ImVec2(p0.x + 6, p1.y - ImGui::GetFontSize() - 2), col(150, 150, 160), b);
        }
    } else {
        dl->AddText(ImVec2(p0.x + 8, p0.y + h * 0.5f - ImGui::GetFontSize() * 0.5f), col(150, 150, 160),
                    g->tr_job ? "working out the values..." : "no values (the tracker is never made)");
    }
    float px = tx(g->time);
    dl->AddLine(ImVec2(px, p0.y), ImVec2(px, p1.y), col(255, 220, 80));
    double re = 0, im = 0;
    if (any && curve_at(*c, g->time, false, re, im)) dl->AddCircleFilled(ImVec2(px, ty(re)), 3.5f, col(255, 220, 80));
    if (active) {
        g->time = std::clamp((double)(ImGui::GetIO().MousePos.x - p0.x - pad) / (w - 2 * pad), 0.0, 1.0) * g->info.total;
        g->playing = false;
        hold_time();
    }
    if (hovered && any) {
        double t = std::clamp((double)(ImGui::GetIO().MousePos.x - p0.x - pad) / (w - 2 * pad), 0.0, 1.0) * g->info.total;
        if (curve_at(*c, t, false, re, im)) ImGui::SetTooltip("%.2f s:  %s\nclick or drag to move the playhead", t, tracker_value_text(complex, re, im).c_str());
    }
}

static void trackers_window() {
    if (!g->show_trackers) return;
    ImGui::SetNextWindowSize(ImVec2(600, 640), ImGuiCond_FirstUseEver);
    {   // first over the Inspector, so that the preview stays visible
        const ImGuiViewport* vp = ImGui::GetMainViewport();
        ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x + vp->WorkSize.x - 8, vp->WorkPos.y + 8), ImGuiCond_FirstUseEver, ImVec2(1, 0));
    }
    if (ImGui::Begin("Value trackers", &g->show_trackers)) {
        trackers_tick();
        if (g->trackers.empty()) {
            ImGui::TextWrapped("This scene has no ValueTracker. A tracker is a number that is not drawn: animations change it "
                               "(tracker.animate.set_value(5)) and other objects read it (always_redraw, updaters).");
            if (ImGui::Button("+ ValueTracker")) {
                bool aa = g->auto_animate;
                g->auto_animate = false;
                add_object("ValueTracker");
                g->auto_animate = aa;
                if (!g->proj.objects.empty()) g->proj.objects.back().add_at_start = false;
            }
        } else {
            ImGui::TextDisabled("%zu tracker%s", g->trackers.size(), g->trackers.size() == 1 ? "" : "s");
            help_marker("Every ValueTracker of the scene: its value over the whole timeline (yellow line: the playhead; shaded: the steps "
                        "that change it), what changes it and what reads it. Click a row to go to the step or to select the object.");
            if (g->tr_job) { ImGui::SameLine(); ImGui::TextDisabled("   working out the values..."); }
            if (!g->tr_error.empty()) ImGui::TextColored({1, 0.5f, 0.4f, 1}, "%s", g->tr_error.c_str());
        }
        std::string go_obj;
        int go_step = -1, go_anim = -1;
        const ImVec4 kWrite{0.95f, 0.65f, 0.30f, 1}, kRead{0.30f, 0.90f, 0.55f, 1};
        for (auto& tr : g->trackers) {
            auto* o = g->proj.object(tr.id);
            if (!o) continue;  // removed since the scan
            bool complex = tr.type == "ComplexValueTracker";
            auto ci = g->tr_curves.find(tr.id);
            const App::TrackerCurve* c = ci == g->tr_curves.end() ? nullptr : &ci->second;
            // the value at the playhead: from the frame that is shown, or from the curve while cached frames play
            double re = 0, im = 0;
            bool have = false;
            auto bi = g->info.objects.find(tr.id);
            if (!g->info_stale && bi != g->info.objects.end() && bi->second && !bi->second->points.empty()) {
                re = bi->second->points[0].x; im = bi->second->points[0].y; have = true;
            } else if (c) have = curve_at(*c, g->time, false, re, im);
            ImGui::PushID(tr.id.c_str());
            std::string head = tr.id + "   =   " + (have ? tracker_value_text(complex, re, im) : std::string("-")) + "###head";
            if (ImGui::CollapsingHeader(head.c_str(), ImGuiTreeNodeFlags_DefaultOpen)) {
                ImGui::Indent(6);
                if (ImGui::SmallButton("Select")) go_obj = tr.id;
                ImGui::SetItemTooltip("Show it in the Inspector. With \"Links\" on, the preview outlines what follows it.");
                ImGui::SameLine();
                ImGui::TextDisabled("%s, starts at", tr.type.c_str());
                ImGui::SameLine();
                if (o->params.contains("value") && (o->params["value"].is_number() || o->params["value"].is_null())) {
                    double v = o->params["value"].is_number() ? o->params["value"].get<double>() : 0.0;
                    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 6);
                    if (number_field("##start", &v, 0, 0, "%.4g", 0.02f)) { o->params["value"] = v; mark_edited(); }
                    ImGui::SetItemTooltip("The value it is made with: %s(%g). Drag, or right click to type.", tr.type.c_str(), v);
                } else ImGui::TextDisabled("%s", o->params.contains("value") ? value_text(o->params["value"]).c_str() : "0");
                if (c && !c->t.empty()) {
                    auto mm = std::minmax_element(c->re.begin(), c->re.end());
                    ImGui::SameLine();
                    ImGui::TextDisabled("  range %.4g .. %.4g", *mm.first, *mm.second);
                }
                tracker_plot(tr, c);

                auto row = [&](const App::TrackerUse& u, int n, bool write) {
                    ImGui::PushID(n + (write ? 0 : 100000));
                    std::string label;
                    char b[96];
                    if (u.step >= 0) {
                        double s = u.step < (int)g->info.step_start.size() ? g->info.step_start[u.step] : 0;
                        double d = u.step < (int)g->info.step_duration.size() ? g->info.step_duration[u.step] : 0;
                        if (d > 0) snprintf(b, sizeof b, "step %d   %.2f - %.2f s", u.step + 1, s, s + d);
                        else snprintf(b, sizeof b, "step %d   %.2f s", u.step + 1, s);
                        label = b;
                        if (!u.who.empty() && u.who != tr.id) label += "   " + u.who;
                        if (write && c && u.who == tr.id) {  // what the step does to the value
                            double a0 = 0, a1 = 0, x = 0;
                            bool f0 = d > 0 ? curve_at(*c, s, false, a0, x) : curve_at(*c, s - 1e-4, false, a0, x);
                            bool f1 = curve_at(*c, s + d, true, a1, x);
                            if (f0 && f1) { snprintf(b, sizeof b, "      %.4g -> %.4g", a0, a1); label += b; }
                            else if (f1) { snprintf(b, sizeof b, "      -> %.4g", a1); label += b; }
                        }
                    } else {
                        label = u.who + "   (" + u.where + ")";
                    }
                    bool sel = u.step >= 0 ? (g->sel == Sel::Anim || g->sel == Sel::Step) && g->sel_step == u.step && (u.anim < 0 || g->sel_anim == u.anim)
                                           : g->sel == Sel::Object && g->sel_obj == u.who;
                    float edit_w = u.fn_where >= 0 ? ImGui::CalcTextSize("Edit function").x + 18 : 0;
                    if (ImGui::Selectable(label.c_str(), sel, ImGuiSelectableFlags_AllowOverlap, ImVec2(ImGui::GetContentRegionAvail().x - edit_w, 0))) {
                        if (u.step >= 0) { go_step = u.step; go_anim = u.anim; }
                        else go_obj = u.who;
                    }
                    if (u.fn_where >= 0) {
                        ImGui::SameLine();
                        if (ImGui::SmallButton("Edit function"))
                            open_function(u.who, u.fn_where, u.fn_index, u.fn_where == 0 ? u.who + " = always_redraw(...)" : u.who + ".add_updater(...)");
                    }
                    ImGui::Indent(14);
                    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
                    ImGui::PushTextWrapPos(0);
                    ImGui::TextUnformatted(u.text.c_str());
                    ImGui::PopTextWrapPos();
                    ImGui::PopStyleColor();
                    ImGui::Unindent(14);
                    ImGui::PopID();
                };
                ImGui::TextColored(kWrite, "Changed by");
                if (tr.writes.empty()) { ImGui::SameLine(); ImGui::TextDisabled("nothing: it keeps the value it starts with"); }
                for (size_t k = 0; k < tr.writes.size(); ++k) row(tr.writes[k], (int)k, true);
                ImGui::TextColored(kRead, "Read by");
                if (tr.reads.empty()) { ImGui::SameLine(); ImGui::TextDisabled("nothing: no object or animation uses its value"); }
                for (size_t k = 0; k < tr.reads.size(); ++k) row(tr.reads[k], (int)k, false);
                if (!tr.indirect.empty()) {
                    ImGui::TextDisabled("Through those also:");
                    for (auto& name : tr.indirect) {
                        ImGui::SameLine();
                        if (ImGui::GetContentRegionAvail().x < ImGui::CalcTextSize(name.c_str()).x + 16) ImGui::NewLine();
                        if (ImGui::SmallButton(name.c_str())) go_obj = name;
                    }
                }
                ImGui::Unindent(6);
                ImGui::Spacing();
            }
            ImGui::PopID();
        }
        if (!go_obj.empty() && g->proj.object(go_obj)) { g->sel = Sel::Object; g->sel_obj = go_obj; }
        if (go_step >= 0 && go_step < (int)g->proj.steps.size()) {
            g->sel = go_anim >= 0 ? Sel::Anim : Sel::Step;
            g->sel_step = go_step;
            g->sel_anim = go_anim;
            if (go_step < (int)g->info.step_start.size()) g->time = g->info.step_start[go_step];
            g->playing = false;
        }
    }
    ImGui::End();
}

static void path_popup(const char* title, bool& open, bool save) {
    if (open) { ImGui::OpenPopup(title); open = false; if (g->path_input.empty()) g->path_input = g->path.empty() ? "scene.json" : g->path; }
    if (ImGui::BeginPopupModal(title, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::Text(save ? "Save project as (path):" : "Open project (path):");
        ImGui::SetNextItemWidth(480);
        bool enter = ImGui::InputText("##path", &g->path_input, ImGuiInputTextFlags_EnterReturnsTrue);
        if (!save) {
            // quick list of .json files in the working directory and examples/
            for (auto dir : {fs::path("."), fs::path("examples"), fs::path(find_data_file("x")).parent_path().parent_path() / "examples"}) {
                std::error_code ec;
                if (!fs::is_directory(dir, ec)) continue;
                for (auto& e : fs::directory_iterator(dir, ec))
                    if ((e.path().extension() == ".json" || (!save && e.path().extension() == ".py")) && ImGui::Selectable(e.path().string().c_str())) g->path_input = e.path().string();
            }
        }
        if (ImGui::Button(save ? "Save" : "Open") || enter) {
            if (save) save_project(g->path_input);
            else open_project(g->path_input);
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel")) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
}

// ======================================================================== explorer
std::string pick_folder(const std::string& start);  // dialogs.cpp
bool window_fullscreen(GLFWwindow* window, bool on);  // dialogs.cpp
bool window_own_titlebar(GLFWwindow* window);         // dialogs.cpp: the menu bar is the title bar (Windows, macOS)
int window_titlebar_inset(GLFWwindow* window);
int window_titlebar_left(GLFWwindow* window);         // macOS: the room the system's window buttons take at the bar's left end
void window_titlebar_restore(GLFWwindow* window);     // after GLFW_DECORATED is switched on again
void app_menu();                                      // macOS: the application's menu at the top of the screen (after glfwInit)
void window_titlebar_layout(int height, int x0, int x1);
static bool own_titlebar = false;

static void set_folder(const std::string& p) {
    std::error_code ec;
    if (!fs::is_directory(fs::path(p), ec)) { set_status("Not a folder: " + p); return; }
    g->folder = norm_path(p);
    g->dirs.clear();
    g->show_explorer = true;
    ImGui::MarkIniSettingsDirty();
}
static void choose_folder() {
    std::string p = pick_folder(g->folder);
    if (!p.empty()) { set_folder(p); return; }
#if !defined(_WIN32) && !defined(__APPLE__)
    g->show_open_folder = true;  // no system dialog here (Linux): ask for the path
    g->folder_input = g->folder.empty() ? fs::current_path().string() : g->folder;
#endif
}
static void request_open(const std::string& path, const std::string& scene) {
    if (g->modified) { g->pending_path = path; g->pending_scene = scene; g->ask_switch = true; }
    else open_project(path, scene);
}

// Files and folders dragged from the system's file manager onto the window (GLFW's drop callback, every system). A folder
// becomes the Explorer's folder. A script (.py) or a project (.json) is opened, and the Explorer shows the folder it is
// in, so that it is listed there with its neighbours. Nothing is copied or moved.
static std::vector<std::string> dropped_paths;
static void take_dropped() {
    if (dropped_paths.empty()) return;
    std::vector<std::string> paths;
    paths.swap(dropped_paths);
    std::error_code ec;
    std::string folder, file;
    for (auto& p : paths) {
        fs::path path = fs::u8path(p);
        std::string ext = path.extension().string();
        for (auto& ch : ext) ch = (char)std::tolower((unsigned char)ch);
        if (fs::is_directory(path, ec)) { if (folder.empty()) folder = p; }
        else if ((ext == ".py" || ext == ".json") && file.empty()) file = p;
    }
    if (file.empty() && folder.empty()) { set_status("Drop a Manim script (.py), a project (.json) or a folder"); return; }
    if (!file.empty()) folder = fs::u8path(file).parent_path().u8string();
    if (!folder.empty() && (folder != g->folder || !g->show_explorer)) set_folder(folder);
    if (!file.empty()) request_open(file, "");
}

// What a file holds: the scene classes of a script, or whether a .json file is a project. Read again when the file changed.
static const App::FileInfo& file_info(const fs::path& p, bool py) {
    std::string key = p.string();
    std::error_code ec;
    auto mtime = fs::last_write_time(p, ec);
    auto it = g->files.find(key);
    if (it != g->files.end() && it->second.mtime == mtime) return it->second;
    App::FileInfo fi;
    fi.mtime = mtime;
    std::ifstream f(p, std::ios::binary);
    if (py) {
        std::stringstream ss;
        ss << f.rdbuf();
        fi.scenes = python_scenes(ss.str());
    } else {
        std::string head(8192, '\0');
        f.read(&head[0], (std::streamsize)head.size());
        head.resize((size_t)std::max<std::streamsize>(0, f.gcount()));
        fi.project = head.find("\"objects\"") != std::string::npos || head.find("\"steps\"") != std::string::npos;
    }
    return g->files[key] = fi;
}

// Everything in a directory, as the system's file manager shows it: folders, scripts, projects and every other file (the
// data a script loads, images, videos). Hidden files (.name) and __pycache__ are left out. Read again every two
// seconds while it is shown.
static const App::DirList& list_dir(const std::string& dir) {
    App::DirList& d = g->dirs[dir];
    double now = ImGui::GetTime();
    if (d.read_at >= 0 && now - d.read_at < 2.0) return d;
    d.read_at = now;
    d.items.clear();
    try {
        std::error_code ec;
        for (fs::directory_iterator it(fs::path(dir), fs::directory_options::skip_permission_denied, ec), end; !ec && it != end; it.increment(ec)) {
            App::DirEntry e;
            e.name = it->path().filename().string();
            e.path = it->path().string();
            if (e.name.empty() || e.name[0] == '.' || e.name == "__pycache__") continue;
            std::error_code ec2;
            if (it->is_directory(ec2)) {
                e.dir = true;
            } else {
                std::string ext = it->path().extension().string();
                if (ext == ".py") { e.py = true; e.scenes = file_info(it->path(), true).scenes; }
                else if (ext != ".json" || !file_info(it->path(), false).project) { e.other = true; e.size = it->file_size(ec2); }
            }
            d.items.push_back(e);
        }
    } catch (const std::exception&) {}  // a name that cannot be converted
    auto lower = [](std::string s) { for (auto& c : s) c = (char)std::tolower((unsigned char)c); return s; };
    std::sort(d.items.begin(), d.items.end(), [&](const App::DirEntry& a, const App::DirEntry& b) {
        return a.dir != b.dir ? a.dir : lower(a.name) < lower(b.name);
    });
    return d;
}

static void explorer_leaf(const std::string& label, const std::string& path, const std::string& scene, const std::string& dim) {
    bool current = path == g->source_path && (scene.empty() || scene == g->source_scene);
    ImGui::TreeNodeEx(label.c_str(), ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen | ImGuiTreeNodeFlags_SpanAvailWidth |
                                         (current ? ImGuiTreeNodeFlags_Selected : 0));
    if (ImGui::IsItemClicked()) request_open(path, scene);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", path.c_str());
    if (ImGui::BeginPopupContextItem()) {
        if (ImGui::MenuItem("Open")) request_open(path, scene);
        if (ImGui::MenuItem("Open in VS Code")) open_in_vscode(path);
        ImGui::EndPopup();
    }
    if (!dim.empty()) { ImGui::SameLine(); ImGui::TextDisabled("%s", dim.c_str()); }
}

// A size as a file manager writes it: 812 B, 4.9 KB, 51.4 MB.
static std::string size_text(uintmax_t n) {
    const char* unit[] = {"B", "KB", "MB", "GB", "TB"};
    double v = (double)n;
    int u = 0;
    while (v >= 1024 && u < 4) { v /= 1024; ++u; }
    char buf[32];
    std::snprintf(buf, sizeof buf, u == 0 ? "%.0f %s" : "%.1f %s", v, unit[u]);
    return buf;
}

// A file that is not a scene (the data a script loads, an image, a video, a helper script): shown in grey, with its size.
// A double click opens it with the system's program; a program or a script is never started that way, only shown.
static void explorer_file(const App::DirEntry& e, const char* why) {
    std::string ext = fs::path(e.name).extension().string();
    for (auto& ch : ext) ch = (char)std::tolower((unsigned char)ch);
    static const std::set<std::string> runs = {".exe", ".bat", ".cmd", ".com", ".msi", ".ps1", ".vbs", ".js", ".lnk", ".scr",
                                              ".sh", ".command", ".app", ".py", ".pyw", ".jar", ".reg"};
    const bool program = runs.count(ext) > 0;
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    ImGui::TreeNodeEx(e.name.c_str(), ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen | ImGuiTreeNodeFlags_SpanAvailWidth);
    ImGui::PopStyleColor();
    if (!program && ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && !open_with_system(e.path))
        set_status("No program is set to open " + e.name);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s\n%s%s", e.path.c_str(), why, program ? "" : "\nDouble click: open it with the system's program.");
    if (ImGui::BeginPopupContextItem()) {
        if (!program && ImGui::MenuItem("Open with the system's program")) { if (!open_with_system(e.path)) set_status("No program is set to open " + e.name); }
#ifdef __APPLE__
        if (ImGui::MenuItem("Show in Finder")) show_in_folder(e.path);
#else
        if (ImGui::MenuItem("Show in folder")) show_in_folder(e.path);
#endif
        if (ImGui::MenuItem("Open in VS Code")) open_in_vscode(e.path);
        if (ImGui::MenuItem("Copy path")) { ImGui::SetClipboardText(e.path.c_str()); set_status("Copied: " + e.path); }
        ImGui::EndPopup();
    }
    if (e.other) { ImGui::SameLine(); ImGui::TextDisabled("%s", size_text(e.size).c_str()); }
}

static void explorer_dir(const std::string& dir) {
    const std::vector<App::DirEntry> items = list_dir(dir).items;  // a copy: opening a file refreshes the lists
    if (items.empty()) { ImGui::TextDisabled("  (empty)"); return; }
    for (auto& e : items) {
        if (e.dir) {
            if (ImGui::TreeNodeEx(e.name.c_str(), ImGuiTreeNodeFlags_SpanAvailWidth)) { explorer_dir(e.path); ImGui::TreePop(); }
        } else if (e.other) {
            explorer_file(e, "Not a scene: a file the scripts can use (data, an image, ...).");
        } else if (!e.py) {
            explorer_leaf(e.name, e.path, "", "project");
        } else if (e.scenes.empty()) {
            explorer_file(e, "No scene in this file (no class with 'def construct'): a helper script.");
        } else if (e.scenes.size() == 1) {
            explorer_leaf(e.name, e.path, "", e.scenes[0]);
        } else {
            bool open = ImGui::TreeNodeEx(e.name.c_str(), ImGuiTreeNodeFlags_SpanAvailWidth | ImGuiTreeNodeFlags_DefaultOpen);
            ImGui::SameLine();
            ImGui::TextDisabled("%d scenes", (int)e.scenes.size());
            if (open) {
                for (auto& sc : e.scenes) explorer_leaf(sc, e.path, sc, "");
                ImGui::TreePop();
            }
        }
    }
}

static void explorer_panel() {
    if (ImGui::SmallButton("Folder...")) choose_folder();
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Open another folder");
    ImGui::SameLine();
    if (ImGui::SmallButton("Reload")) { g->dirs.clear(); g->files.clear(); }
    ImGui::SameLine();
    if (ImGui::SmallButton("Hide")) { g->show_explorer = false; ImGui::MarkIniSettingsDirty(); }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Ctrl+B (or View > Explorer) shows it again");
    ImGui::Separator();
    if (g->folder.empty()) {
        ImGui::TextWrapped("No folder is open. \"Folder...\" lists its files: Manim scripts (.py) with their scenes and projects "
                           "(.json), which a click opens in the editor, and the rest in grey (data, images), which a double click "
                           "opens with the system's program.");
        return;
    }
    std::string name = fs::path(g->folder).filename().string();
    ImGui::TextUnformatted(name.empty() ? g->folder.c_str() : name.c_str());
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", g->folder.c_str());
    ImGui::BeginChild("##tree", ImVec2(0, 0), false, ImGuiWindowFlags_HorizontalScrollbar);
    explorer_dir(g->folder);
    ImGui::EndChild();
}

// The popups of the Explorer: the folder path (where there is no system dialog) and the question about unsaved changes.
static void explorer_popups() {
    if (g->show_open_folder) { ImGui::OpenPopup("Open folder"); g->show_open_folder = false; }
    if (ImGui::BeginPopupModal("Open folder", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::Text("Folder (path):");
        ImGui::SetNextItemWidth(480);
        bool enter = ImGui::InputText("##folder", &g->folder_input, ImGuiInputTextFlags_EnterReturnsTrue);
        if (ImGui::Button("Open") || enter) { set_folder(g->folder_input); ImGui::CloseCurrentPopup(); }
        ImGui::SameLine();
        if (ImGui::Button("Cancel")) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    {   // A script that Python could not run: said once, in a window of its own, when the script is opened
        PythonProblem problem;
        bool blocked = python_problem(g->py_notes, &problem);
        const std::string key = blocked ? g->source_path + "\n" + g->py_notes[0] : "";
        if (key != g->py_problem_shown) {
            g->py_problem_shown = key;
            if (blocked) ImGui::OpenPopup("This script needs Python");
        }
        ImGui::SetNextWindowSize(ImVec2(ImGui::GetFontSize() * 46, 0), ImGuiCond_Appearing);
        if (ImGui::BeginPopupModal("This script needs Python", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
            if (blocked) python_problem_text(problem);
            ImGui::Spacing();
            ImGui::PushTextWrapPos(0);
            ImGui::TextDisabled("Paste a command into the Terminal, or choose a Python below, then press \"Run the script again\". "
                                "The full list of details is in View > Python code.");
            ImGui::PopTextWrapPos();
            ImGui::Separator();
            python_finder_ui();
            bool again = ImGui::Button("Run the script again", ImVec2(200, 0));
            ImGui::SameLine();
            if (ImGui::Button("Close", ImVec2(120, 0)) || again || !blocked) ImGui::CloseCurrentPopup();
            if (again) { g->py_problem_shown.clear(); reload_source(); }
            ImGui::EndPopup();
        }
    }
    manimize_popup();
    if (g->ask_switch) { ImGui::OpenPopup("Unsaved changes"); g->ask_switch = false; }
    if (ImGui::BeginPopupModal("Unsaved changes", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        std::string cur = g->path.empty() ? "The scene" : fs::path(g->path).filename().string();
        ImGui::Text("%s has changes that are not saved.", cur.c_str());
        std::string next = fs::path(g->pending_path).filename().string() + (g->pending_scene.empty() ? "" : " (" + g->pending_scene + ")");
        ImGui::TextDisabled("Opening: %s", next.c_str());
        ImGui::BeginDisabled(g->path.empty());
        if (ImGui::Button("Save and open")) {
            save_project(g->path);
            if (!g->modified) open_project(g->pending_path, g->pending_scene);
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button("Discard and open")) { open_project(g->pending_path, g->pending_scene); ImGui::CloseCurrentPopup(); }
        ImGui::SameLine();
        if (ImGui::Button("Cancel")) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
}

// The open folder and whether the Explorer is shown are kept in the editor's .ini file.
static void* state_open(ImGuiContext*, ImGuiSettingsHandler*, const char*) { return (void*)1; }
static void state_line(ImGuiContext*, ImGuiSettingsHandler*, void*, const char* line) {
    if (!g || !g->persist) return;
    if (std::strncmp(line, "Folder=", 7) == 0) g->folder = line + 7;
    else if (std::strncmp(line, "Explorer=", 9) == 0) g->show_explorer = std::atoi(line + 9) != 0;
    else if (std::strncmp(line, "Links=", 6) == 0) g->show_links = std::atoi(line + 6) != 0;
    else if (std::strncmp(line, "Trackers=", 9) == 0) g->show_trackers = std::atoi(line + 9) != 0;
    else if (std::strncmp(line, "Follow=", 7) == 0) g->follow = std::atoi(line + 7) != 0;
    else if (std::strncmp(line, "Fast=", 5) == 0) g->cache.fast = std::atoi(line + 5) != 0;
    else if (std::strncmp(line, "KeepCentered=", 13) == 0) g->center_line = std::atoi(line + 13) != 0;
    else if (std::strncmp(line, "Keep=", 5) == 0) g->cache.keep = std::atoi(line + 5) != 0;
    else if (std::strncmp(line, "Python=", 7) == 0 && line[7]) g->settings.python = line + 7;
    else if (std::strncmp(line, "PythonFolder=", 13) == 0 && line[13]) g->settings.python_folders.push_back(line + 13);
    else if (std::strncmp(line, "PythonAuto=", 11) == 0) g->settings.python_auto = std::atoi(line + 11) != 0;
}
static void state_write(ImGuiContext*, ImGuiSettingsHandler* h, ImGuiTextBuffer* buf) {
    if (!g) return;
    buf->appendf("[%s][State]\nFolder=%s\nExplorer=%d\nLinks=%d\nTrackers=%d\nFollow=%d\nFast=%d\nKeep=%d\nKeepCentered=%d\n", h->TypeName, g->folder.c_str(),
                 g->show_explorer ? 1 : 0, g->show_links ? 1 : 0, g->show_trackers ? 1 : 0, g->follow ? 1 : 0, g->cache.fast ? 1 : 0,
                 g->cache.keep ? 1 : 0, g->center_line ? 1 : 0);
    if (!g->settings.python_auto) buf->appendf("PythonAuto=0\nPython=%s\n", g->settings.python.c_str());  // (only when one was chosen)
    for (auto& f : g->settings.python_folders) buf->appendf("PythonFolder=%s\n", f.c_str());
    buf->appendf("\n");
}

// One of the three window buttons of the own title bar (0 minimize, 1 maximize / restore, 2 close), drawn with lines.
static bool window_button(const char* id, int kind, bool maximized, ImVec2 p, ImVec2 size) {
    ImGui::SetCursorScreenPos(p);
    bool hit = ImGui::InvisibleButton(id, size);
    bool hover = ImGui::IsItemHovered();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    if (hover) dl->AddRectFilled(p, ImVec2(p.x + size.x, p.y + size.y), kind == 2 ? IM_COL32(196, 43, 28, 255) : ImGui::GetColorU32(ImGuiCol_HeaderHovered));
    ImU32 c = hover && kind == 2 ? IM_COL32_WHITE : ImGui::GetColorU32(ImGuiCol_Text);
    float r = std::round(ImGui::GetFontSize() * 0.36f), th = std::max(1.0f, std::round(ImGui::GetFontSize() / 13.0f));
    ImVec2 m(std::round(p.x + size.x * 0.5f), std::round(p.y + size.y * 0.5f));
    if (kind == 0) dl->AddLine(ImVec2(m.x - r, m.y), ImVec2(m.x + r, m.y), c, th);
    else if (kind == 1 && !maximized) dl->AddRect(ImVec2(m.x - r, m.y - r), ImVec2(m.x + r, m.y + r), c, 0, 0, th);
    else if (kind == 1) {  // two windows, one behind the other
        float d = std::round(r * 0.45f);
        dl->AddRect(ImVec2(m.x - r, m.y - r + d), ImVec2(m.x + r - d, m.y + r), c, 0, 0, th);
        dl->AddLine(ImVec2(m.x - r + d, m.y - r + d), ImVec2(m.x - r + d, m.y - r), c, th);
        dl->AddLine(ImVec2(m.x - r + d, m.y - r), ImVec2(m.x + r, m.y - r), c, th);
        dl->AddLine(ImVec2(m.x + r, m.y - r), ImVec2(m.x + r, m.y + r - d), c, th);
        dl->AddLine(ImVec2(m.x + r, m.y + r - d), ImVec2(m.x + r - d, m.y + r - d), c, th);
    } else {
        dl->AddLine(ImVec2(m.x - r, m.y - r), ImVec2(m.x + r, m.y + r), c, th);
        dl->AddLine(ImVec2(m.x - r, m.y + r), ImVec2(m.x + r, m.y - r), c, th);
    }
    return hit;
}

static void menu_bar() {
    // Windows, macOS: there is no title bar, this bar is it (window_own_titlebar): a little higher, and the part of it
    // without anything to click moves the window. The window's buttons are at its right end, drawn here (Windows), or at
    // its left end, the system's own, with the menus starting after them (macOS).
    ImGuiStyle& st = ImGui::GetStyle();
    if (own_titlebar) ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(st.FramePadding.x, std::round(ImGui::GetFontSize() * 0.5f)));
    window_titlebar_layout(0, 0, 0);
    const float system_buttons = own_titlebar ? (float)window_titlebar_left(glfwGetCurrentContext()) : 0;
    if (ImGui::BeginMainMenuBar()) {
        if (system_buttons > 0) ImGui::SetCursorPosX(system_buttons);
        if (ImGui::BeginMenu("File")) {
            if (ImGui::MenuItem("New")) new_project();
            if (ImGui::MenuItem("Open...", "Ctrl+O")) g->show_open = true;
            if (ImGui::MenuItem("Open folder...")) choose_folder();
            if (ImGui::MenuItem("Save", "Ctrl+S")) { if (g->path.empty()) g->show_save_as = true; else save_project(g->path); }
            if (ImGui::MenuItem("Save as...")) g->show_save_as = true;
            ImGui::Separator();
            bool has_file = !g->source_path.empty();
            if (ImGui::MenuItem("Open in VS Code", nullptr, false, has_file)) open_in_vscode(g->source_path);
            if (ImGui::MenuItem("Reload from file", "Ctrl+R", false, has_file)) reload_source();
            if (ImGui::MenuItem("Fresh start (clear caches, read again)", "Ctrl+Shift+R", false, has_file)) fresh_start();
            ImGui::SetItemTooltip("Deletes what earlier imports kept (the last Python run, the drawing engine's answers,\n"
                                  "the pictures a script computed: manimcpp_import/<script name>/ next to the script)\n"
                                  "and reads the file again from the beginning.");
            if (ImGui::MenuItem("Follow file (lock the editor)", nullptr, g->follow)) set_follow(!g->follow);
            ImGui::SetItemTooltip("The scene is read again whenever its file is saved outside (in VS Code).\nNothing can be changed here meanwhile: the file is where the scene is edited.");
            ImGui::Separator();
            if (ImGui::MenuItem("Export Python (.py) / view code", "F5")) g->show_python = true;
            bool is_script = has_file && fs::path(g->source_path).extension() == ".py";
            if (ImGui::MenuItem("Manimize", nullptr, false, is_script && !g->job.running())) start_manimize(g->source_path, false);
            ImGui::SetItemTooltip("For a script that computes with other libraries (SciPy, pandas, ...). Runs it once and writes two files next to it:\n"
                                  "  <name>_manimized.py      the same script with the results written in: it needs only Manim, and opens here without Python\n"
                                  "  <name>_value_updater.py  the computations: run it to write new results, the scene stays as you left it");
            if (ImGui::MenuItem("Render...", "F6")) g->show_render = true;
            if (ImGui::MenuItem("Fast render (MP4)", nullptr, false, !g->job.running())) start_native_render(true);
            ImGui::SetItemTooltip("Plays the timeline once: quick, for checking while coding. Writes <output>_fast.mp4.");
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("Edit")) {
            if (ImGui::MenuItem("Undo", "Ctrl+Z", false, g->undo_pos > 0 && !locked())) do_undo();
            if (ImGui::MenuItem("Redo", "Ctrl+Y", false, g->undo_pos + 1 < (int)g->undo.size() && !locked())) do_redo();
            if (ImGui::MenuItem("Delete selection", "Del")) delete_selection();
            if (ImGui::MenuItem("Duplicate object", "Ctrl+D", false, g->sel == Sel::Object)) {
                if (auto* o = g->proj.object(g->sel_obj)) {
                    ObjectEntry c = *o;
                    c.id = g->proj.unique_id(o->type);
                    g->proj.objects.push_back(c);
                    g->sel_obj = c.id;
                    mark_edited();
                }
            }
            if (ImGui::MenuItem("Scene settings")) g->sel = Sel::Scene;
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("View")) {
            if (ImGui::MenuItem("Explorer (folder)", "Ctrl+B", &g->show_explorer)) ImGui::MarkIniSettingsDirty();
            if (ImGui::MenuItem("Value trackers", "F7", &g->show_trackers)) ImGui::MarkIniSettingsDirty();
            ImGui::MenuItem("Mini player", "F10", &g->player);
            ImGui::MenuItem("Full screen", "F11", &g->fullscreen);
            ImGui::MenuItem("Python code", nullptr, &g->show_python);
            ImGui::MenuItem("Python finder", nullptr, &g->show_settings);
            ImGui::MenuItem("Job log", nullptr, &g->show_log);
            if (ImGui::MenuItem("Editor view (all objects)", nullptr, &g->editor_view)) g->dirty_render = true;
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("Manim")) {
            if (ImGui::MenuItem("Sync & coverage...")) g->show_sync = true;
            if (ImGui::MenuItem("Sync API from installed Manim", nullptr, false, !g->job.running())) start_sync(false);
            if (ImGui::MenuItem("Upgrade Manim (pip) and sync", nullptr, false, !g->job.running())) start_sync(true);
            ImGui::Separator();
            if (ImGui::MenuItem("Render with Python Manim", nullptr, false, !g->job.running())) start_python_render();
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("Help")) {
            if (ImGui::MenuItem("About")) g->show_about = true;
            ImGui::EndMenu();
        }
        // the toggle, where it is seen: yellow while the editor is locked
        bool flash = locked() && ImGui::GetTime() - g->watch_flash < 1.0;  // a change of the file was just noticed
        ImGui::PushStyleColor(ImGuiCol_Text, flash ? ImVec4(1, 0.25f, 0.2f, 1) : locked() ? ImVec4(1, 0.8f, 0.3f, 1) : ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        std::string follow = locked() ? "Following " + fs::path(g->source_path).filename().string() + " (locked, read when saved)" : g->follow ? "Follow file: on" : "Follow file: off";
        if (ImGui::MenuItem((follow + "###follow").c_str())) set_follow(!g->follow);
        ImGui::PopStyleColor();
        ImGui::SetItemTooltip("On: the scene is read again whenever its file is saved outside (in VS Code),\nand nothing can be changed here. Click to switch.");
        {   // the Python finder in one word: red when no Python can be used; a click opens it
            const int state = python_finder_state();
            const char* word = state == 0 ? "Python: looking###python" : state == 1 ? "Python: ready###python"
                             : state == 2 ? "Python: packages missing###python" : "Python: not found###python";
            ImGui::PushStyleColor(ImGuiCol_Text, state == 1 ? ImVec4(0.45f, 0.85f, 0.5f, 1) : state == 0 ? ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled)
                                                                                                          : ImVec4(1, 0.35f, 0.3f, 1));
            if (ImGui::MenuItem(word)) g->show_settings = !g->show_settings;
            ImGui::PopStyleColor();
            ImGui::SetItemTooltip(state == 1 ? "A Python that can run scripts which compute was found. Click for the Python finder."
                                : state == 0 ? "Looking for Python on this computer ..."
                                : state == 2 ? "No Python on this computer has the packages the open script imports.\nClick for the Python finder: it lists them and what each is missing."
                                             : "No Python was found. Ordinary Manim scripts open without it; a script that computes does not.\nClick for the Python finder.");
        }
        if (fs::path(g->source_path).extension() == ".py") {  // a script: Fresh start, in reach
            if (ImGui::MenuItem("Fresh start")) fresh_start();
            ImGui::SetItemTooltip("Reads the script again from the beginning (Ctrl+Shift+R): the last Python run, the drawing\n"
                                  "engine's answers and the pictures the script computed are deleted first\n"
                                  "(in manimcpp_import/<script name>/ next to the script). Ctrl+R reads it again using them.");
        }
        if (!g->watch_error.empty()) ImGui::TextColored(ImVec4(1, 0.45f, 0.4f, 1), "file not read: %s", g->watch_error.c_str());
        else if (g->watch_changed && !g->follow) ImGui::TextColored(ImVec4(1, 0.8f, 0.3f, 1), "file changed on disk (Ctrl+R)");
        // status on the right
        std::string right = (g->path.empty() ? std::string("untitled") : fs::path(g->path).filename().string()) +
                            (g->modified ? " *" : "") + "   Manim " + (manim_api().loaded ? manim_api().manim_version : "?");
        float left_end = ImGui::GetCursorScreenPos().x;  // where the menus (and the notes after them) end
        ImVec2 bar_pos = ImGui::GetWindowPos(), bar_size = ImGui::GetWindowSize();
        float bw = own_titlebar && system_buttons == 0 ? std::round(bar_size.y * 1.7f) : 0, buttons = bw * 3;
        if (!g->status.empty() && ImGui::GetTime() - g->status_time < 6) {  // the status, as much of it as there is room for
            float room = bar_pos.x + bar_size.x - buttons - 16 - left_end - 24;
            std::string status = g->status, name = "   |   " + right;
            bool cut = false;
            while (!status.empty() && ImGui::CalcTextSize((status + (cut ? "..." : "") + name).c_str()).x > room) {
                do status.pop_back(); while (!status.empty() && ((unsigned char)status.back() & 0xC0) == 0x80);  // (a whole UTF-8 character)
                cut = true;
            }
            if (!status.empty()) right = status + (cut ? "..." : "") + name;
        }
        float w = ImGui::CalcTextSize(right.c_str()).x;
        ImGui::SameLine(bar_size.x - buttons - w - 16);
        ImGui::TextDisabled("%s", right.c_str());
        if (own_titlebar) {
            GLFWwindow* win = glfwGetCurrentContext();
            bool maximized = glfwGetWindowAttrib(win, GLFW_MAXIMIZED) != 0;
            ImVec2 p(bar_pos.x + bar_size.x - buttons, bar_pos.y), size(bw, bar_size.y);
            if (bw > 0) {
                if (window_button("##minimize", 0, maximized, p, size)) glfwIconifyWindow(win);
                if (window_button("##maximize", 1, maximized, ImVec2(p.x + bw, p.y), size)) { if (maximized) glfwRestoreWindow(win); else glfwMaximizeWindow(win); }
                if (window_button("##close", 2, maximized, ImVec2(p.x + bw * 2, p.y), size)) glfwSetWindowShouldClose(win, GLFW_TRUE);
            }
            // an open menu or dialog is closed by a click on the bar: nothing moves the window then
            if (!ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel))
                window_titlebar_layout((int)bar_size.y, (int)left_end, (int)p.x);
        }
        ImGui::EndMainMenuBar();
    }
    if (own_titlebar) ImGui::PopStyleVar();
    path_popup("Open project", g->show_open, false);
    path_popup("Save project", g->show_save_as, true);
    explorer_popups();
    if (g->show_about) { ImGui::OpenPopup("About ManimCpp"); g->show_about = false; }
    if (ImGui::BeginPopupModal("About ManimCpp", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::Text("ManimCpp - a C++ port of Manim Community Edition with a graphical editor.");
        ImGui::TextDisabled("Native engine: Cairo + Pango (like Manim's Cairo renderer). GUI: Dear ImGui.");
        ImGui::Text("Shortcuts: Space play/pause, Ctrl+Z/Y undo/redo, Del delete, Ctrl+S save, Ctrl+B explorer, Ctrl+R reload the file,");
        ImGui::Text("F5 code, F6 render, F7 trackers, F10 mini player, F11 full screen.");
        if (ImGui::Button("Close")) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
}

static void shortcuts() {
    ImGuiIO& io = ImGui::GetIO();
    if (io.WantTextInput) return;
    if (ImGui::IsKeyPressed(ImGuiKey_Space, false)) {
        if (!g->playing && g->time >= g->info.total - 1e-6) g->time = 0;
        g->playing = !g->playing;
    }
    if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_Z)) do_undo();
    if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_Y) || ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_Z)) do_redo();
    if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_S)) { if (g->path.empty()) g->show_save_as = true; else save_project(g->path); }
    if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_O)) g->show_open = true;
    if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_R)) reload_source();
    if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_R)) fresh_start();
    if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_B)) { g->show_explorer = !g->show_explorer; ImGui::MarkIniSettingsDirty(); }
    if (ImGui::IsKeyPressed(ImGuiKey_Delete, false)) delete_selection();
    if (ImGui::IsKeyPressed(ImGuiKey_F11, false)) g->fullscreen = !g->fullscreen;
    if (ImGui::IsKeyPressed(ImGuiKey_F10, false)) g->player = !g->player;
    if (ImGui::IsKeyPressed(ImGuiKey_Escape, false) && g->player && !g->fullscreen && !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopup)) { g->player = false; return; }
    if (ImGui::IsKeyPressed(ImGuiKey_Escape, false) && g->fullscreen && g->group_edit.empty() && !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopup)) { g->fullscreen = false; return; }
    if (ImGui::IsKeyPressed(ImGuiKey_Escape, false) && g->group_edit.empty() && !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopup)) deselect();
    if (ImGui::IsKeyPressed(ImGuiKey_F5, false)) g->show_python = !g->show_python;
    if (ImGui::IsKeyPressed(ImGuiKey_F6, false)) g->show_render = !g->show_render;
    if (ImGui::IsKeyPressed(ImGuiKey_F7, false)) { g->show_trackers = !g->show_trackers; ImGui::MarkIniSettingsDirty(); }
    if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow)) { g->time = std::max(0.0, g->time - 1.0 / g->proj.fps); g->playing = false; }
    if (ImGui::IsKeyPressed(ImGuiKey_RightArrow)) { g->time = std::min(g->info.total, g->time + 1.0 / g->proj.fps); g->playing = false; }
}

static void apply_style() {
    ImGuiStyle& s = ImGui::GetStyle();
    ImGui::StyleColorsDark();
    s.WindowRounding = 4; s.FrameRounding = 3; s.GrabRounding = 3; s.TabRounding = 3;
    s.WindowBorderSize = 1; s.FramePadding = ImVec2(6, 4); s.ItemSpacing = ImVec2(7, 5);
    ImVec4* c = s.Colors;
    c[ImGuiCol_WindowBg] = ImVec4(0.11f, 0.115f, 0.13f, 1);
    c[ImGuiCol_ChildBg] = ImVec4(0.09f, 0.095f, 0.11f, 1);
    c[ImGuiCol_Header] = ImVec4(0.20f, 0.36f, 0.55f, 0.6f);
    c[ImGuiCol_HeaderHovered] = ImVec4(0.25f, 0.45f, 0.68f, 0.8f);
    c[ImGuiCol_Button] = ImVec4(0.20f, 0.30f, 0.45f, 0.8f);
    c[ImGuiCol_FrameBg] = ImVec4(0.17f, 0.18f, 0.21f, 1);
    c[ImGuiCol_TitleBgActive] = ImVec4(0.14f, 0.22f, 0.34f, 1);
}

static void load_fonts(float scale) {
    ImGuiIO& io = ImGui::GetIO();
    const char* candidates[] = {
        "C:/Windows/Fonts/segoeui.ttf", "/System/Library/Fonts/SFNS.ttf", "/System/Library/Fonts/Helvetica.ttc",
        "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf", "/usr/share/fonts/TTF/DejaVuSans.ttf",
        "/usr/share/fonts/truetype/noto/NotoSans-Regular.ttf", "/usr/share/fonts/noto/NotoSans-Regular.ttf"};
    for (auto* p : candidates)
        if (fs::exists(p) && io.Fonts->AddFontFromFileTTF(p, 15.0f * scale)) return;
    ImFontConfig cfg;
    cfg.SizePixels = 13.0f * scale;
    io.Fonts->AddFontDefault(&cfg);
}

// ======================================================================== main loop
int run_gui(const GuiOptions& opt) {
    // The first text that is laid out costs 40-90 ms (Pango reads the system's fonts). That is done here on a thread of its
    // own while the window is being made, instead of in the first frame. (Joined when run_gui returns.)
    struct Warm {
        std::thread t{[] { try { Text("A"); } catch (...) {} startup_mark("fonts ready (background thread)"); }};
        ~Warm() { if (t.joinable()) t.join(); }
    } warm;
#ifdef __APPLE__
    // GLFW's own application menu costs about 70 ms at the first poll of events; app_menu() builds the same one.
    glfwInitHint(GLFW_COCOA_MENUBAR, GLFW_FALSE);
    // GLFW otherwise makes the application's Contents/Resources the working folder. Everything the editor writes (media/,
    // the LaTeX cache, its settings) would then go into the application itself, which fails where that is read-only: an
    // application started from the .dmg or not yet moved to Applications. The working folder is prepare_environment's.
    glfwInitHint(GLFW_COCOA_CHDIR_RESOURCES, GLFW_FALSE);
#endif
    if (!glfwInit()) { fprintf(stderr, "glfwInit failed\n"); return 1; }
    app_menu();
    startup_mark("glfwInit");
    const char* glsl = "#version 130";
#ifdef __APPLE__
    glsl = "#version 150";
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 2);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
    glfwWindowHint(GLFW_OPENGL_FORWARD_COMPAT, GL_TRUE);
#else
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 0);
#endif
    float sx = 1, sy = 1;
    GLFWwindow* win = glfwCreateWindow(opt.width, opt.height, "ManimCpp", nullptr, nullptr);
    if (!win) { fprintf(stderr, "could not create a window (OpenGL 3)\n"); glfwTerminate(); return 1; }
    startup_mark("window created");
    glfwSetDropCallback(win, [](GLFWwindow*, int count, const char** paths) {
        for (int i = 0; i < count; ++i) dropped_paths.emplace_back(paths[i]);
        glfwPostEmptyEvent();
    });
    own_titlebar = window_own_titlebar(win);  // Windows, macOS: no title bar, the menu bar takes its place
    if (own_titlebar) glfwSetWindowSize(win, opt.width, opt.height - window_titlebar_inset(win));  // the size asked for, as before
    glfwMakeContextCurrent(win);
    glfwSwapInterval(1);
    glfwGetWindowContentScale(win, &sx, &sy);
#ifdef __APPLE__
    sx = 1;  // macOS scales the framebuffer itself
#endif

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    io.IniFilename = "manimcpp_gui.ini";
    startup_mark("OpenGL context, ImGui context");
    apply_style();
    ImGui::GetStyle().ScaleAllSizes(sx);
    load_fonts(sx);
    startup_mark("interface font read");
    ImGui_ImplGlfw_InitForOpenGL(win, true);
    ImGui_ImplOpenGL3_Init(glsl);
    startup_mark("ImGui backends");

    App app;
    g = &app;
    app.persist = opt.screenshot_path.empty();  // a screenshot does not depend on what was open last
    {
        ImGuiSettingsHandler h;
        h.TypeName = "ManimCpp";
        h.TypeHash = ImHashStr("ManimCpp");
        h.ReadOpenFn = state_open;
        h.ReadLineFn = state_line;
        h.WriteAllFn = state_write;
        ImGui::AddSettingsHandler(&h);
        ImGui::LoadIniSettingsFromDisk(io.IniFilename);  // now, so that what the command line gives comes after it
        if (!app.persist) io.IniFilename = nullptr;      // and a screenshot does not write its state (no folder, test windows) back
    }
    startup_mark("settings read (manimcpp_gui.ini)");
    new_project();
    startup_mark("empty project");
    // a screenshot shows the project, not that it is being read (--window importing: it shows that)
    import_sync = !opt.screenshot_path.empty() && opt.window != "importing" && opt.window != "imported" && opt.window != "updating";
    {
        std::error_code ec;
        if (!opt.folder.empty()) set_folder(opt.folder);
        if (!opt.project_path.empty() && fs::is_directory(fs::path(opt.project_path), ec)) set_folder(opt.project_path);
        else if (!opt.project_path.empty() && opt.window != "apply") open_project(opt.project_path);
    }
    import_sync = false;
    if (!opt.drop.empty()) dropped_paths.push_back(opt.drop);
    startup_mark("project / folder opened");
    if (!manim_api().loaded) set_status("Manim API not loaded - use Manim > Sync");
    app.time = opt.time;
    if (!opt.select.empty()) {
        auto colon = opt.select.find(':');
        if (colon != std::string::npos) {
            app.sel = Sel::Anim;
            app.sel_step = std::atoi(opt.select.substr(0, colon).c_str());
            app.sel_anim = std::atoi(opt.select.substr(colon + 1).c_str());
        } else {
            app.sel = Sel::Object;
            app.sel_obj = opt.select;
        }
    }
    app.guide_test = opt.guide;
    if (opt.links) app.show_links = true;
    if (opt.follow) app.follow = true;
    app.show_python = opt.window == "python" || opt.window == "apply";
    app.show_sync = opt.window == "sync";
    app.show_render = opt.window == "render";
    app.show_settings = opt.window.rfind("python-", 0) == 0;
    // (testing) "python-install": the Python named by MANIMCPP_TEST_PYTHON is the chosen one and the question about
    // installing what it lacks is open; "python-install-run": it is answered with yes, and the screenshot waits for pip.
    if (opt.window.rfind("python-install", 0) == 0 && std::getenv("MANIMCPP_TEST_PYTHON")) {
        app.settings.python = std::getenv("MANIMCPP_TEST_PYTHON");
        app.settings.python_auto = false;
    }
    if (opt.window == "trackers") app.show_trackers = true;

    int frame_no = 0, frame_count = 0;
    bool on_monitor = false, was_maximized = false;  // the window is full screen (App::fullscreen asks for it)
    int win_x = 0, win_y = 0, win_w = opt.width, win_h = opt.height;
    if (opt.window == "fullscreen") app.fullscreen = true;  // (testing) the layout, in the window
    bool in_player = false, play_maximized = false, on_top = false;  // the window is the mini player (App::player asks for it)
    int play_x = 0, play_y = 0, play_w = opt.width, play_h = opt.height, fit_w = 0, fit_h = 0;  // fit_*: the size it was fitted to last
    if (opt.player || opt.window == "player" || opt.window == "player-bar" || opt.window == "updating") app.player = true;
    auto last = std::chrono::steady_clock::now();
    while (!glfwWindowShouldClose(win)) {
        // the first two frames (ImGui needs two for its layout) are not held up waiting for an event
        if (frame_count < 2 || app.playing || app.job.running() || app.dragging || app.resizing) glfwPollEvents();
        else glfwWaitEventsTimeout(cache_running() || app.cache.restart_at > 0 || import_running() ? 0.1 : app.watch_fast ? 0.05 : 0.25);  // a render: the bar keeps growing
        auto now = std::chrono::steady_clock::now();
        double dt = std::chrono::duration<double>(now - last).count();
        last = now;
        if (app.playing) {
            double next = app.time + dt;
            bool end = next >= app.info.total;
            if (end) next = app.loop ? 0 : app.info.total;
            app.buffering = false;
            if (app.player && cache_waits(next)) {
                app.buffering = true;  // like a video that is still loading: it goes on by itself when the frames are there
            } else if (cache_waits(next)) {  // the red part of the bar begins here: stop in front of it
                app.playing = false;
                app.bar_until = ImGui::GetTime() + 3.0;  // full screen: the hidden bar shows for three seconds
                set_status("Paused: the next frames are still being rendered");
            } else {
                app.time = next;
                if (end && !app.loop) app.playing = false;
            }
        }
        if (!app.job.running() && app.after == App::After::ReloadApi) {
            app.after = App::After::None;
            if (app.job.exit_code() == 0) reload_api();
        }

        if (!app.playing) app.buffering = false;
        if (app.player && app.fullscreen) app.fullscreen = false;  // one of the two: full screen gives way (and is restored first, below)
        if (app.player != in_player && app.fullscreen == on_monitor) {  // the mini player: a small window, and back
            in_player = app.player;
            if (in_player) {
                glfwGetWindowPos(win, &play_x, &play_y);
                glfwGetWindowSize(win, &play_w, &play_h);
                play_maximized = glfwGetWindowAttrib(win, GLFW_MAXIMIZED) != 0;
                if (play_maximized) glfwRestoreWindow(win);
                app.group_edit.clear();  // what is selected stays selected (it can be clicked there too), the editing states go
                app.motion_obj.clear();
                app.dragging = false;
                app.editor_view = false;
                app.player_size_at = ImGui::GetTime();
                // 640 wide (times the display's scale), as high as the picture needs (fitted below, once the layout is known),
                // in the lower right corner of the monitor the window is on
                int w = (int)(640 * sx), h = (int)(w * app.proj.pixel_height / (double)std::max(1, app.proj.pixel_width));
                int count = 0, ax = 0, ay = 0, aw = 0, ah = 0;
                GLFWmonitor** mons = glfwGetMonitors(&count);
                GLFWmonitor* mon = glfwGetPrimaryMonitor();
                for (int i = 0; i < count; ++i) {
                    int mx, my;
                    glfwGetMonitorPos(mons[i], &mx, &my);
                    const GLFWvidmode* m = glfwGetVideoMode(mons[i]);
                    int cx = play_x + play_w / 2, cy = play_y + play_h / 2;
                    if (m && cx >= mx && cx < mx + m->width && cy >= my && cy < my + m->height) mon = mons[i];
                }
                glfwSetWindowAttrib(win, GLFW_DECORATED, GLFW_FALSE);  // no title bar: the picture is the window (moved and sized in preview_panel)
                glfwSetWindowSize(win, w, h);
                if (mon) {
                    glfwGetMonitorWorkarea(mon, &ax, &ay, &aw, &ah);
                    int fl = 0, ft = 0, fr = 0, fb = 0;
                    glfwGetWindowFrameSize(win, &fl, &ft, &fr, &fb);
                    if (aw > 0 && ah > 0) glfwSetWindowPos(win, ax + aw - w - fr - (int)(16 * sx), ay + ah - h - fb - (int)(16 * sx));
                }
            } else {
                glfwSetWindowAttrib(win, GLFW_DECORATED, GLFW_TRUE);
                window_titlebar_restore(win);
                int inset = window_titlebar_inset(win);  // (GLFW counts a title bar that is not there)
                glfwSetWindowSize(win, play_w, play_h - inset);
                glfwSetWindowPos(win, play_x, play_y + inset);
                if (play_maximized) glfwMaximizeWindow(win);
            }
        }
        if ((in_player && app.player_top) != on_top) { on_top = in_player && app.player_top; glfwSetWindowAttrib(win, GLFW_FLOATING, on_top ? GLFW_TRUE : GLFW_FALSE); }
        if (app.fullscreen != on_monitor && opt.screenshot_path.empty()) {  // the window takes the monitor it is on, and gives it back
            on_monitor = app.fullscreen;
            if (window_fullscreen(win, on_monitor)) {
                // done in one step by the system (dialogs.cpp)
            } else if (on_monitor) {
                glfwGetWindowPos(win, &win_x, &win_y);
                glfwGetWindowSize(win, &win_w, &win_h);
                int count = 0;
                GLFWmonitor** mons = glfwGetMonitors(&count);
                GLFWmonitor* mon = glfwGetPrimaryMonitor();
                for (int i = 0; i < count; ++i) {
                    int mx, my;
                    glfwGetMonitorPos(mons[i], &mx, &my);
                    const GLFWvidmode* m = glfwGetVideoMode(mons[i]);
                    int cx = win_x + win_w / 2, cy = win_y + win_h / 2;
                    if (m && cx >= mx && cx < mx + m->width && cy >= my && cy < my + m->height) mon = mons[i];
                }
                // A window without a frame over the whole monitor, not an exclusive full screen mode: taking the monitor makes
                // the display blank and flicker. One pixel higher than the monitor, or Windows turns it into that mode by itself.
                if (const GLFWvidmode* m = mon ? glfwGetVideoMode(mon) : nullptr) {
                    int mx = 0, my = 0;
                    glfwGetMonitorPos(mon, &mx, &my);
                    was_maximized = glfwGetWindowAttrib(win, GLFW_MAXIMIZED) != 0;
                    if (was_maximized) { glfwRestoreWindow(win); glfwGetWindowPos(win, &win_x, &win_y); glfwGetWindowSize(win, &win_w, &win_h); }
                    glfwSetWindowAttrib(win, GLFW_DECORATED, GLFW_FALSE);
                    glfwSetWindowPos(win, mx, my);
                    glfwSetWindowSize(win, m->width, m->height + 1);
                }
            } else {
                glfwSetWindowAttrib(win, GLFW_DECORATED, GLFW_TRUE);
                window_titlebar_restore(win);
                int inset = window_titlebar_inset(win);
                glfwSetWindowSize(win, win_w, win_h - inset);
                glfwSetWindowPos(win, win_x, win_y + inset);
                if (was_maximized) glfwMaximizeWindow(win);
            }
        }
        ImGui_ImplOpenGL3_NewFrame();
        ImGui_ImplGlfw_NewFrame();
        // a screenshot does not depend on where the real mouse is (no hover, no tooltip)
        if (!opt.screenshot_path.empty()) ImGui::GetIO().AddMousePosEvent(-FLT_MAX, -FLT_MAX);
        if (opt.window == "player-bar") ImGui::GetIO().AddMousePosEvent(ImGui::GetIO().DisplaySize.x * 0.5f, ImGui::GetIO().DisplaySize.y - 4);  // (testing) the bar over the picture
        ImGui::NewFrame();
        static const bool loop_debug = std::getenv("MANIMCPP_LOOP_DEBUG") != nullptr;
        double lt0 = glfwGetTime(), lt_preview = 0, lt_timeline = 0, lt_objects = 0, lt_inspector = 0;
        cache_tick();
        import_tick();
        watch_tick();
        if (vscode_failed.exchange(0)) set_status("Could not start VS Code: is 'code' on PATH? (VS Code: \"Shell Command: Install 'code' command in PATH\")");
        shortcuts();
        python_finder_tick(!opt.screenshot_path.empty());  // (a screenshot waits for the list)
        take_dropped();
        if (!app.fullscreen && !app.player) menu_bar();
        else window_titlebar_layout(0, 0, 0);

        const ImGuiViewport* vp = ImGui::GetMainViewport();
        ImVec2 pos = vp->WorkPos, size = vp->WorkSize;
        if (app.fullscreen || app.player) {  // only the preview (and the windows that float over it)
            ImGui::SetNextWindowPos(pos);
            ImGui::SetNextWindowSize(size);
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
            ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0);
            ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0, 0, 0, 1));
            bool open = ImGui::Begin("Preview", nullptr, ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse |
                                                             ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoScrollbar |
                                                             ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoTitleBar);
            ImGui::PopStyleColor();
            ImGui::PopStyleVar(2);
            if (open) preview_panel();
            ImGui::End();
        } else {
        if (app.show_explorer) {  // a column of its own on the left, over the whole height
            float w = std::round(size.x * 0.17f);
            ImGui::SetNextWindowPos(pos);
            ImGui::SetNextWindowSize(ImVec2(w, size.y));
            if (ImGui::Begin("Explorer", nullptr, ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse |
                                                      ImGuiWindowFlags_NoBringToFrontOnFocus)) explorer_panel();
            ImGui::End();
            pos.x += w;
            size.x -= w;
        }
        float left_w = std::round(size.x * 0.19f), right_w = std::round(size.x * 0.25f);
        float bottom_h = std::round(size.y * 0.26f);
        ImGuiWindowFlags fixed = ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse |
                                 ImGuiWindowFlags_NoBringToFrontOnFocus;

        ImGui::SetNextWindowPos(pos);
        ImGui::SetNextWindowSize(ImVec2(left_w, (size.y - bottom_h) * 0.62f));
        if (ImGui::Begin("Library", nullptr, fixed)) {
            ImGui::BeginDisabled(locked());  // nothing is added while the file is followed
            library_panel();
            ImGui::EndDisabled();
        }
        ImGui::End();
        ImGui::SetNextWindowPos(ImVec2(pos.x, pos.y + (size.y - bottom_h) * 0.62f));
        ImGui::SetNextWindowSize(ImVec2(left_w, (size.y - bottom_h) * 0.38f));
        { double a = glfwGetTime(); if (ImGui::Begin("Objects", nullptr, fixed)) objects_panel(); lt_objects = glfwGetTime() - a; }
        ImGui::End();
        ImGui::SetNextWindowPos(ImVec2(pos.x + left_w, pos.y));
        ImGui::SetNextWindowSize(ImVec2(size.x - left_w - right_w, size.y - bottom_h));
        { double a = glfwGetTime(); if (ImGui::Begin("Preview", nullptr, fixed | ImGuiWindowFlags_NoScrollbar)) preview_panel(); lt_preview = glfwGetTime() - a; }
        ImGui::End();
        ImGui::SetNextWindowPos(ImVec2(pos.x + size.x - right_w, pos.y));
        ImGui::SetNextWindowSize(ImVec2(right_w, size.y - bottom_h));
        if (ImGui::Begin("Inspector", nullptr, fixed)) {
            if (locked()) {
                ImGui::TextColored(ImVec4(1, 0.8f, 0.3f, 1), "Locked: following %s", fs::path(app.source_path).filename().string().c_str());
                ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
                ImGui::TextWrapped("The values below are what the file says. Edit and save the file to change them.");
                ImGui::PopStyleColor();
                if (ImGui::SmallButton("Open in VS Code")) open_in_vscode(app.source_path);
                ImGui::SameLine();
                if (ImGui::SmallButton("Unlock")) set_follow(false);
                ImGui::Separator();
            }
            { double a = glfwGetTime(); inspector_panel(); lt_inspector = glfwGetTime() - a; }
        }
        ImGui::End();
        ImGui::SetNextWindowPos(ImVec2(pos.x, pos.y + size.y - bottom_h));
        ImGui::SetNextWindowSize(ImVec2(size.x, bottom_h));
        { double a = glfwGetTime(); if (ImGui::Begin("Timeline", nullptr, fixed)) timeline_panel(); lt_timeline = glfwGetTime() - a; }
        ImGui::End();
        }

        python_window();
        python_finder_window();
        sync_window();
        render_window();
        log_window();
        trackers_window();

        if (app.edited && locked()) {  // following the file: whatever a panel changed is taken back
            apply_snapshot(app.undo_pos);
            app.edited = app.modified = false;
            app.motion_stale = true;
            set_status("Locked: the scene follows " + fs::path(app.source_path).filename().string() + " (turn \"Follow file\" off to edit here)");
        }
        if (app.edited && !ImGui::IsAnyItemActive()) { push_undo(); app.edited = false; }
        if (in_player && app.player && app.frame) {
            bool mouse = ImGui::IsMouseDown(ImGuiMouseButton_Left) || glfwGetMouseButton(win, GLFW_MOUSE_BUTTON_LEFT) == GLFW_PRESS;
            // the window is as high as the picture needs at this width: no black bars, also after the user changed its size
            double want = app.player_area.x * app.proj.pixel_height / (double)std::max(1, app.proj.pixel_width);
            // (the window can be made any size: dragging its upper or lower edge alone changes the width to match)
            int ww = 0, wh = 0;
            glfwGetWindowSize(win, &ww, &wh);
            if (!mouse && app.player_area.x > 0 && std::abs(want - app.player_area.y) >= 1.0) {
                if (ww == fit_w && wh != fit_h) {
                    double aspect = app.proj.pixel_width / (double)std::max(1, app.proj.pixel_height);
                    ww = std::max((int)app.player_min_w, ww + (int)std::lround(app.player_area.y * aspect - app.player_area.x));
                    glfwSetWindowSize(win, ww, wh);
                    fit_h = wh;  // the height is the one the user chose; the next frame fits whatever is left (the least width)
                } else {
                    wh = std::max(1, wh + (int)std::lround(want - app.player_area.y));
                    glfwSetWindowSize(win, ww, wh);
                    fit_w = ww; fit_h = wh;
                }
            } else if (!mouse) { fit_w = ww; fit_h = wh; }
            // The frames are rendered by themselves, once, at the chosen quality (the window's size does not matter then;
            // with "Window" it is the size the picture has when it has stayed for a moment).
            double now_t = ImGui::GetTime();
            int fw0 = app.frame->width(), fh0 = app.frame->height();
            if (fw0 != app.player_fw || fh0 != app.player_fh || mouse) { app.player_fw = fw0; app.player_fh = fh0; app.player_size_at = now_t; }
            if (!app.cache.used && !app.resizing && !app.dirty_render && now_t - app.player_size_at > 0.4) cache_start(true);
        }
        // "Keep rendered": a project that was opened (nothing rendered yet) is rendered by itself, as the mini player does
        if (app.cache.keep && !app.cache.used && !app.player && app.frame && !app.resizing && !app.dirty_render && !import_running() &&
            !app.proj.steps.empty())
            cache_start(true);
        if (app.clamp_time && !app.dirty_render) { app.clamp_time = false; app.time = std::min(app.time, app.info.total); }

        if (frame_count < 3) startup_mark(frame_count == 0 ? "first frame built" : "next frame built");
        if (loop_debug && glfwGetTime() - lt0 > 0.3)
            fprintf(stderr, "loop %.2f s: preview %.2f, objects %.2f, inspector %.2f, timeline %.2f\n", glfwGetTime() - lt0, lt_preview,
                    lt_objects, lt_inspector, lt_timeline);
        ImGui::Render();
        int fw, fh;
        glfwGetFramebufferSize(win, &fw, &fh);
        glViewport(0, 0, fw, fh);
        glClearColor(0.08f, 0.08f, 0.09f, 1);
        glClear(GL_COLOR_BUFFER_BIT);
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());

        if (!opt.screenshot_path.empty()) ++frame_no;
        if (!opt.screenshot_path.empty() && opt.window.rfind("python-install", 0) == 0 && frame_no >= 3 && ImGui::GetTime() < 240) {
            static int step = 0;
            const PythonChoice* used = python_finder_used();
            if (step == 0 && used && !used->missing.empty()) {
                py_install.python = python_file(*used); py_install.missing = used->missing; py_install.stage = 0; py_install.open = true;
                py_install.packages = pip_packages(used->missing, &py_install.unknown);
                py_install.typed = opt.window == "python-install-run" ? "yes" : "";
                step = 1;
                frame_no = 3;
            } else if (step >= 1 && step < 12 && opt.window == "python-install-type") {  // the keys y, e, s as the keyboard sends them
                if (step == 5) io.AddInputCharacter('y');
                if (step == 7) io.AddInputCharacter('e');
                if (step == 9) io.AddInputCharacter('s');
                ++step;
                frame_no = 3;
            } else if (step == 1 && opt.window == "python-install-run") {
                if (py_install.stage == 0) { py_install.stage = 1; py_install.job.start("Install", pip_install_command(py_install.python, py_install.packages)); }
                if (py_install.stage != 2) frame_no = 3; else step = 2;
            }
        }
        if (!opt.render_cache.empty() && frame_no == 3 && !app.cache.used) {
            app.cache.fast = opt.render_cache.rfind("fast", 0) == 0 || opt.render_cache == "keep-edit";
            app.cache.keep = opt.render_cache == "keep-edit";  // (the edit below must render again by itself)
            cache_start();
        }
        if (!opt.render_cache.empty() && frame_no >= 3 && cache_running()) frame_no = 3;  // wait for the render, then three more frames
        if (!opt.screenshot_path.empty() && app.show_trackers && frame_no >= 3 && app.tr_job) frame_no = 3;  // wait for the curves
        if (!opt.screenshot_path.empty() && opt.window == "manimize" && frame_no >= 2) {  // (testing) File > Manimize, and its outcome in the log
            static bool begun = false;
            if (!begun) { begun = true; start_manimize(app.source_path, false); }
            if (app.job.running()) frame_no = 3;
        }
        if (!opt.screenshot_path.empty() && opt.window == "apply" && frame_no == 2) {  // (testing) the script as text in the code window, applied
            std::ifstream f(fs::path(opt.project_path), std::ios::binary);
            std::stringstream ss;
            ss << f.rdbuf();
            app.py_text = ss.str();
            app.py_dirty = true;
            apply_python_code();
        }
        if (!opt.screenshot_path.empty() && frame_no >= 3 && import_job) {  // (testing) the box while it reads / the project read on the thread
            std::string stage;
            double progress;
            { std::lock_guard<std::mutex> l(import_job->mu); stage = import_job->stage; progress = import_job->progress; }
            // (importing: the box once it is past reading the script, with a line and a percentage to show)
            if (opt.window == "imported" || opt.window == "apply" ||
                (opt.window == "importing" && (stage.empty() || progress < 0.2) && !import_job->done && ImGui::GetTime() < 120)) frame_no = 3;
        }
        // (testing) updating: the note in the corner, once the file was saved again (MANIMCPP_NO_RUNNER=1 makes it stay long enough)
        const bool updating = opt.window == "updating";
        if (updating && frame_no >= 3 && ImGui::GetTime() < 60 && !(import_job && import_job->reload && ImGui::GetTime() - import_job->started > 0.6)) frame_no = 3;
        // (testing) the mini player: the screenshot is taken when its frames are rendered (or after 20 s)
        if (!opt.screenshot_path.empty() && app.player && !updating && frame_no >= 3 && ImGui::GetTime() < 20 &&
            (!app.cache.used || cache_running() || app.cache.restart_at > 0)) frame_no = 3;
        // (testing) --follow: the screenshot is taken after the file was saved once (or 15 s), and after an edit was tried
        if (!opt.screenshot_path.empty() && opt.follow && frame_no >= 3 && app.reloads == 0 && ImGui::GetTime() < 15) frame_no = 3;
        if (!opt.screenshot_path.empty() && opt.follow && frame_no == 4 && !app.proj.objects.empty()) {
            app.proj.objects[0].methods.push_back({"shift", json{{"vector", {3, 0, 0}}}});
            mark_edited();
        }
        static bool fast_edited = false;  // (fast-edit: the edit is made, the render after it is being watched)
        if (!opt.render_cache.empty() && frame_no == 4) {
            if (opt.render_cache == "play" || opt.render_cache.rfind("fast-play", 0) == 0) app.playing = true;
            if (opt.render_cache.rfind("fast-play", 0) == 0) app.center_line = opt.render_cache != "fast-play-off";
            if (opt.render_cache == "pause") app.time += 1.0 / std::max(1, app.proj.fps);  // paused on another rendered frame
            if (opt.render_cache == "edit" && app.proj.steps.size() > 2) { app.proj.steps[2].label = "edited"; mark_edited(); }
            // fast-edit: an edit at 80 % of the steps; the render that follows prints its percentage (it starts at 0)
            if ((opt.render_cache == "fast-edit" || opt.render_cache == "keep-edit") && app.proj.steps.size() > 4 && !fast_edited) {  // (once: the wait above brings frame_no back here)
                fast_edited = true;
                app.proj.steps[app.proj.steps.size() * 4 / 5].label = "edited";
                mark_edited();
                if (!app.cache.keep) app.cache.restart_at = ImGui::GetTime() + 0.4;  // (as an edit while a render runs: it starts again)
            }
            if (opt.render_cache == "move") if (auto* o = app.proj.object(opt.select)) { o->methods.push_back({"shift", json{{"vector", {0.5, 0, 0}}}}); mark_edited(); }
        }
        if (opt.render_cache == "fast-play-back" && frame_no == 5) app.time = std::max(0.0, app.time - 1);  // (the line is centred by now)
        if (fast_edited) {
            static int printed = -1;
            static double since = ImGui::GetTime();
            auto pass = cache_pass_progress();
            int pct = pass.second ? pass.first * 100 / pass.second : 0;
            if (pct != printed) {
                fprintf(stderr, "pass %3d %%  at %.2f s  (running %d, restart in %.2f, frames %d of %d)\n", pct, ImGui::GetTime() - since,
                        (int)cache_running(), app.cache.restart_at > 0 ? app.cache.restart_at - ImGui::GetTime() : -1.0, cache_progress().first, pass.second);
                printed = pct;
            }
            if ((cache_running() || app.cache.restart_at > 0) && ImGui::GetTime() - since < 120) frame_no = 4;  // (5 is next)
        }
        if (!opt.render_cache.empty() && frame_no == 6) {
            auto pr = cache_progress();
            fprintf(stderr, "cache: %d of %d frames, %d MB, cached frame shown: %d\n", pr.first, pr.second, (int)(app.cache.bytes >> 20), (int)app.shown_cached);
        }
        if (!opt.screenshot_path.empty() && frame_no == 6) {
            std::vector<unsigned char> px((size_t)fw * fh * 4);
            glPixelStorei(GL_PACK_ALIGNMENT, 1);
            glReadPixels(0, 0, fw, fh, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
            Frame shot(fw, fh);
            uint8_t* d = shot.mutable_data();
            for (int y = 0; y < fh; ++y)
                for (int x = 0; x < fw; ++x) {
                    unsigned char* s = &px[((size_t)(fh - 1 - y) * fw + x) * 4];
                    uint8_t* o = d + y * shot.stride() + x * 4;
                    o[0] = s[2]; o[1] = s[1]; o[2] = s[0]; o[3] = 255;
                }
            shot.mark_dirty();
            shot.write_png(opt.screenshot_path);
            break;
        }
        glfwSwapBuffers(win);
        if (frame_count < 3) { startup_mark(frame_count == 0 ? "first frame on screen" : "next frame on screen"); ++frame_count; }
    }

    if (import_job) { import_job->th.join(); import_job.reset(); }
    cache_stop();
    cache_reap(true);
    trackers_reap(true);
    if (app.tex) glDeleteTextures(1, &app.tex);
    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplGlfw_Shutdown();
    ImGui::DestroyContext();
    glfwDestroyWindow(win);
    glfwTerminate();
    g = nullptr;
    return 0;
}

}  // namespace mc
