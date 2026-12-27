#pragma once
// Rendering to video (C++ engine -> ffmpeg) and running external commands
// (Python Manim, the API sync script) in the background.
#include <atomic>
#include <cstdio>
#include <functional>
#include <memory>
#include <mutex>
#include <map>
#include <string>
#include <thread>
#include <vector>

#include "core/renderer.h"

#include "model/project.h"

namespace mc {

struct Settings {
#ifdef _WIN32
    std::string python = "python";    // used for Manim and tools/sync_manim.py
#else
    std::string python = "python3";   // used for Manim and tools/sync_manim.py
#endif
    // Which Python runs a script that computes. true: the first one found that has what the script imports (`python`
    // is tried first). false: `python` and no other; the user chose it, and a script it cannot run fails and says so.
    bool python_auto = true;
    // Folders the user pointed at to look for more Pythons and environments in (each one, and the folders inside it)
    std::vector<std::string> python_folders;
    std::string ffmpeg = "ffmpeg";
    // H.264 encoder for the C++ render: "auto" uses the GPU's hardware encoder when ffmpeg has a
    // working one (NVIDIA nvenc, Intel qsv, AMD amf, Apple videotoolbox) and libx264 otherwise.
    // "auto" does so only above 1080p, and never on macOS: libx264 is as fast or faster there (see pick_video_encoder).
    // "gpu" asks for the hardware one at every size.
    // "cpu" forces libx264; any other value is passed to ffmpeg as the encoder name.
    std::string encoder = "auto";
    int threads = 0;                  // frame-rendering threads; 0 = one per CPU core
    std::string manim_quality = "m";  // l, m, h, p, k
    std::string output_dir = "media";
};

// Renders the project with the native engine. Returns false and fills err on failure.
// fast: the timeline is played once instead of once per frame (much quicker with updaters; the picture can differ a little
// from the exact render, see docs/editor.md).
bool export_video(const Project& p, const std::string& out_path, const Settings& s,
                  const std::function<bool(double progress)>& on_progress, std::string* err, bool fast = false);
// The ffmpeg encoder export_video will use for these settings ("libx264", "h264_qsv", ...).
// The hardware probe runs once per ffmpeg path and is cached.
std::string pick_video_encoder(const Settings& s, int width, int height);
// Runs a command through the shell, hiding its output. Returns its exit code.
int run_quiet(const std::string& command);

// With MANIMCPP_STARTUP=1 in the environment: prints "<ms since the first call>  <what>" to stderr. For finding out where
// the time until the editor's first picture goes (main.cpp and run_gui call it at every step); nothing otherwise.
void startup_mark(const char* what);
// popen() that copes with quoted program paths on Windows.
FILE* open_pipe(const std::string& command, const char* mode);
int close_pipe(FILE* f);

// The fast render draws what stays the same from frame to frame once. The frames come in order on one thread
// (LayerPlanner::plan: how many entries from the bottom of the draw order are as they were, and a name for that picture) and
// are drawn on others (LayerStore::draw: that picture is drawn by the first thread that needs it, the others start from a
// copy and draw only what lies on top). The result is pixel for pixel what render_mobjects draws.
struct LayerPlan { size_t count = 0; uint64_t key = 0; };
class LayerPlanner {
public:
    LayerPlan plan(const std::vector<MobPtr>& mobjects, const CameraConfig& cam);
private:
    std::vector<uint64_t> kept_, last_;  // fingerprints (the camera's first): of the kept picture, of the frame before
    int rest_run_ = 0;                   // more has come to rest for this many frames ...
    size_t rest_min_ = 0;                // ... at least up to here
};
class LayerStore {
public:
    void draw(Frame& frame, const std::vector<MobPtr>& mobjects, const CameraConfig& cam, const LayerPlan& plan);
private:
    struct Picture { std::mutex mu; std::vector<uint8_t> pixels; bool ready = false; uint64_t used = 0; };
    std::mutex mu_;
    std::map<uint64_t, std::shared_ptr<Picture>> pictures_;
    uint64_t clock_ = 0;
};

bool export_frame_png(const Project& p, double t, const std::string& out_path, int w, int h, const EvalOptions& opt = {});

// Runs a shell command, streaming its output into a log.
class BackgroundJob {
public:
    ~BackgroundJob();
    bool start(const std::string& title, const std::string& command, std::function<void(int exit_code)> on_done = nullptr);
    bool start_fn(const std::string& title, std::function<int(BackgroundJob&)> fn);
    bool running() const { return running_; }
    std::string title() const;
    std::string log() const;
    void append(const std::string& s);
    double progress() const { return progress_; }
    void set_progress(double p) { progress_ = p; }
    int exit_code() const { return exit_code_; }
    void cancel() { cancel_ = true; }
    bool cancelled() const { return cancel_; }

private:
    mutable std::mutex mu_;
    std::string title_, log_;
    std::atomic<bool> running_{false}, cancel_{false};
    std::atomic<double> progress_{0};
    std::atomic<int> exit_code_{0};
    std::thread th_;
};

// Reads a Manim script as a project, as Project::load_python does, and when that leaves Python code behind (the script
// computes its objects: helper functions, loops over data, NumPy) runs the script once with Python:
// tools/flatten_manim.py writes it out as plain statements, which are imported instead. Python needs what the script
// imports (NumPy, SciPy ...), not Manim. Without Python, or when that run fails, the first result stays (a note says why).
// `stage` is told what is being done (shown while the editor waits). Safe to call on a background thread.
// `module_dir`: a folder the script's own imports are also looked for in (the script is a copy of text from elsewhere).
// When Python could not run the script, the FIRST note import_script gives says so, in a form the editor shows on its
// own instead of among thousands of others. python_problem reads it back: `what` is the sentence for the user (Python is
// not installed / a package the script imports is missing / Python stopped with an error), `command` what to type in a
// terminal to put it right (empty when there is no such command), `detail` what Python itself said.
struct PythonProblem { std::string what, command, detail; };
bool python_problem(const std::vector<std::string>& notes, PythonProblem* out = nullptr);

// Every Python found on this computer, for choosing one: the configured command, the usual installations (Homebrew,
// python.org, the Microsoft Store and the Python install manager, Anaconda / Miniconda, pyenv, uv, the system's), every
// environment conda made (its list, ~/.conda/environments.txt), pyenv's versions, and virtual environments in the usual
// folders and next to `script` (.venv, venv, env in its folder and the three above it). On Windows also every Python
// registered for the system (PEP 514: python.org's installer, the Store, the install manager and the `py` launcher).
// `path`: the command or file it is started as; `exe`: the program it turns out to be (sys.executable; a command such as
// `python` or `py` is resolved to it) and `version`, both empty when it does not start; `also`: the other commands and
// paths of the search that start the same Python ("py", a symlink), so each Python is listed once. `starts`: it runs;
// `missing`: the modules the script imports that it does not have (empty: it can run the script).
// Starts each of them once, so it takes a moment: call it on a thread.
struct PythonChoice { std::string path, exe, version, also, missing; bool starts = false; };
std::vector<PythonChoice> list_pythons(const Settings& settings, const std::string& script);
// For installing what a Python lacks. A module is not always called what its package is called (cv2 is in
// opencv-python), so only modules from a list of well-known packages are translated:
// pip_packages gives the package names of the modules in `missing` (as PythonChoice::missing has them) that are known,
// and puts the others into `unknown`; nothing is guessed for those, the user is asked.
// pip_install_command: "<python>" -m pip install <packages>, for package names as pip knows them.
// pip_packages_valid: the text is package names and nothing else (it goes into a command line).
std::string pip_packages(const std::string& missing, std::string* unknown = nullptr);
std::string pip_install_command(const std::string& python, const std::string& packages);
bool pip_packages_valid(const std::string& packages);

bool import_script(const std::string& path, Project& p, std::vector<std::string>* notes = nullptr, std::string* err = nullptr,
                   std::vector<std::string>* issues = nullptr, const std::string& scene = "", const Settings& s = Settings(),
                   const std::function<void(const std::string&)>& stage = nullptr, const std::string& module_dir = "",
                   const std::function<void(double)>& progress = nullptr);
// The Manimizer (tools/manimize.py): writes <script>_manimized.py (the script with the results of its computations written
// in, needing only Manim, and opened by this program without Python) and <script>_value_updater.py (the computations; run
// it to write new results) next to the script. For a script that is manimized already only the part this program reads is
// made again. `say` gets each line of the outcome as it comes, `progress` 0 to 1.
// There: the files exist and `force` is not set (nothing is written).
enum class Manimized { Done, Nothing, There, Failed };
Manimized manimize_script(const std::string& path, bool force, const Settings& s, const std::function<void(const std::string&)>& say,
                          const std::function<void(double)>& progress = nullptr);
std::string manimized_name(const std::string& script);  // scene.py -> scene_manimized.py
// The folder an import of a script writes into, its own one next to it: "manimcpp_import/<script name>". It holds
// images/ (the pictures the script computes, as PNG), flatten_answers/ (the engine's answers to tools/flatten_manim.py)
// and the project file Save writes for the script. Absolute.
std::string import_folder(const std::string& script);
// "Fresh start": forgets the last Python run of a script (kept in memory) and deletes flatten_answers/ and images/ of its
// import_folder (and of media/, where they were before 0.1.8); other scripts keep theirs, so the next import does everything from the beginning.
// Returns how many files went. The LaTeX cache (media/Tex) stays: a formula's file is named by its own text.
size_t clear_import_caches(const std::string& script);
// The program itself (argv[0], absolute): tools/flatten_manim.py asks it for values only the engine knows.
void set_program_path(const std::string& path);
// The program's own file, absolute. On Windows the system's answer, not argv[0]: started by its name from PATH, or as
// the Store package's alias ("manimcpp" in a terminal, a link in WindowsApps), argv[0] is not where the program and its
// data/ and tools/ are.
std::string program_file(const char* argv0);

std::string shell_quote(const std::string& s);
std::string tools_dir();  // folder containing sync_manim.py

// Call first in main. macOS: a program started from the Finder gets neither the shell's PATH nor a folder to work in,
// so this adds the usual places of ffmpeg, LaTeX and Python to PATH and, for the installed ManimCpp.app, makes
// ~/ManimCpp the working folder (media/, the editor's settings; examples/ is copied there the first time).
// Windows: the ffmpeg.exe next to the program (the downloads have one) goes first on PATH. Nothing on Linux.
void prepare_environment(const std::string& executable_dir);

}  // namespace mc
