#include "tasks.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <set>
#include <vector>

#include "model/manim_api.h"
#include "model/manimized.h"
#include "model/py_run.h"

#ifdef _WIN32
#define popen _popen
#define pclose _pclose
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>  // (the registry: the Pythons installed on this computer, PEP 514; the Store package, Documents)
#include <appmodel.h>
#include <shlobj.h>
#endif

namespace fs = std::filesystem;

namespace mc {

std::string shell_quote(const std::string& s) {
#ifdef _WIN32
    return "\"" + s + "\"";
#else
    std::string o = "'";
    for (char c : s) { if (c == '\'') o += "'\\''"; else o += c; }
    return o + "'";
#endif
}

void prepare_environment(const std::string& executable_dir) {
#ifdef __APPLE__
    std::error_code ec;
    fs::path exe(executable_dir);
    std::string path = std::getenv("PATH") ? std::getenv("PATH") : "";
    auto listed = [&](const std::string& dir) { return (":" + path + ":").find(":" + dir + ":") != std::string::npos; };
    // the ffmpeg that comes inside the application goes first, the system's places for the rest last
    if (fs::exists(exe / "ffmpeg", ec) && !listed(exe.string())) path = exe.string() + (path.empty() ? "" : ":") + path;
    for (const char* dir : {"/opt/homebrew/bin", "/usr/local/bin", "/Library/TeX/texbin"})
        if (!listed(dir) && fs::is_directory(dir, ec)) path += (path.empty() ? "" : ":") + std::string(dir);
    setenv("PATH", path.c_str(), 1);

    const std::string tail = ".app/Contents/MacOS";
    std::string e = exe.lexically_normal().string();
    while (!e.empty() && e.back() == '/') e.pop_back();
    bool in_app = e.size() >= tail.size() && e.compare(e.size() - tail.size(), tail.size(), tail) == 0;
    const char* home = std::getenv("HOME");
    if (in_app && home && *home && fs::current_path(ec) == fs::path("/")) {  // (started from a terminal: stays where it was started)
        fs::path work = fs::path(home) / "ManimCpp";
        bool fresh = !fs::exists(work, ec);
        fs::create_directories(work, ec);
        if (fresh) fs::copy(exe / ".." / "Resources" / "examples", work / "examples", fs::copy_options::recursive, ec);
        fs::current_path(work, ec);
    }
#elif defined(_WIN32)
    // the ffmpeg.exe that comes with the download (next to the program) is found without being on PATH
    std::error_code ec;
    if (fs::exists(fs::path(executable_dir) / "ffmpeg.exe", ec)) {
        const char* path = std::getenv("PATH");
        _putenv_s("PATH", (executable_dir + ";" + (path ? path : "")).c_str());
    }
    // Installed from the Microsoft Store (an MSIX package, packaging/windows/make_msix.py): started from the Start menu
    // it is in its own folder (or in Windows'), which cannot be written to. It works in Documents\ManimCpp then, as the
    // installer's shortcut makes it (installer.iss), with a copy of the examples when there is none. Started from a
    // terminal (the alias "manimcpp") it stays where it was started.
    UINT32 name_length = 0;
    if (GetCurrentPackageFullName(&name_length, nullptr) != APPMODEL_ERROR_NO_PACKAGE) {
        fs::path here = fs::current_path(ec), exe = fs::path(executable_dir);
        wchar_t windows[MAX_PATH] = {};
        GetWindowsDirectoryW(windows, MAX_PATH);
        auto inside = [&](const fs::path& dir) {
            std::wstring h = here.lexically_normal().wstring(), d = dir.lexically_normal().wstring();
            return !d.empty() && h.size() >= d.size() && _wcsnicmp(h.c_str(), d.c_str(), d.size()) == 0;
        };
        PWSTR docs = nullptr;
        if ((inside(exe) || inside(fs::path(windows))) && SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Documents, 0, nullptr, &docs))) {
            fs::path work = fs::path(docs) / "ManimCpp";
            fs::create_directories(work, ec);
            if (!fs::exists(work / "examples", ec)) fs::copy(exe / "examples", work / "examples", fs::copy_options::recursive, ec);
            fs::current_path(work, ec);
        }
        if (docs) CoTaskMemFree(docs);
    }
#else
    (void)executable_dir;
#endif
}

std::string tools_dir() {
    auto api = find_data_file("manim_api.json");
    fs::path p = fs::path(api).parent_path().parent_path() / "tools";
    return p.string();
}

bool export_frame_png(const Project& p, double t, const std::string& out, int w, int h, const EvalOptions& opt) {
    auto cam = p.camera(w, h);
    Frame f(cam.pixel_width, cam.pixel_height);
    EvalOptions picture = opt;
    picture.only_picture = true;
    Scene s = evaluate(p, t, nullptr, picture);
    cam.view = s.camera;
    render_mobjects(f, s.mobjects, cam);
    return f.write_png(out);
}

// ------------------------------------------------------------------ layers of the fast render
LayerPlan LayerPlanner::plan(const std::vector<MobPtr>& mobjects, const CameraConfig& cam) {
    auto entries = draw_entries(mobjects, cam);
    if (entries.empty()) { kept_.clear(); last_.clear(); rest_run_ = 0; return {}; }
    auto mix = [](uint64_t h, uint64_t w) { h = (h ^ w) * 0xFF51AFD7ED558CCDull; return h ^ (h >> 29); };
    auto bits = [](double v) { uint64_t w; std::memcpy(&w, &v, 8); return w; };
    std::vector<uint64_t> now;
    now.reserve(entries.size() + 1);
    {   // what the camera does to every entry
        uint64_t c = mix(cam.pixel_width, cam.pixel_height);
        for (double v : {cam.frame_height, cam.background.r, cam.background.g, cam.background.b, cam.background.a, cam.frame_center.x,
                         cam.frame_center.y, cam.frame_center.z, cam.view.moving ? 1.0 : 0.0, cam.view.moving_center.x, cam.view.moving_center.y,
                         cam.view.moving_center.z, cam.view.moving_width, cam.view.moving_height,
                         cam.view.has_background ? 1.0 : 0.0, cam.view.background.r, cam.view.background.g, cam.view.background.b})
            c = mix(c, bits(v));
        now.push_back(c);
    }
    for (auto& e : entries) now.push_back(e.look);
    auto same = [&](const std::vector<uint64_t>& other) {
        size_t i = 0;
        while (i < other.size() && i < now.size() && other[i] == now[i]) ++i;
        return i;
    };
    std::vector<uint64_t> work(entries.size() + 2, 0);  // work[k]: of the first k fingerprints (the camera's is none)
    for (size_t i = 0; i < entries.size(); ++i) work[i + 2] = work[i + 1] + entries[i].weight;
    const uint64_t kWorth = 200;  // points: below this a picture is not worth keeping (or changing)
    size_t rested = same(last_);
    if (!kept_.empty() && same(kept_) == kept_.size()) {
        // more has come to rest since: it joins the picture when it has stayed for some frames
        if (rested > kept_.size() && work[rested] - work[kept_.size()] >= kWorth) {
            rest_min_ = rest_run_ ? std::min(rest_min_, rested) : rested;
            if (++rest_run_ >= 6) { kept_.assign(now.begin(), now.begin() + rest_min_); rest_run_ = 0; }
        } else rest_run_ = 0;
    } else {  // the picture no longer holds: what is as in the frame before is the new one
        kept_.assign(now.begin(), now.begin() + rested);
        rest_run_ = 0;
    }
    last_ = now;
    if (kept_.size() < 2 || work[kept_.size()] < kWorth || work[kept_.size()] * 20 < work.back()) return {};
    LayerPlan p;
    p.count = kept_.size() - 1;
    p.key = 0x2545F4914F6CDD1Dull;
    for (uint64_t h : kept_) p.key = mix(p.key, h);
    return p;
}

void LayerStore::draw(Frame& frame, const std::vector<MobPtr>& mobjects, const CameraConfig& cam, const LayerPlan& plan) {
    if (plan.count == 0) { render_mobjects(frame, mobjects, cam); return; }
    std::shared_ptr<Picture> pic;
    {
        std::lock_guard<std::mutex> l(mu_);
        auto& slot = pictures_[plan.key];
        if (!slot) slot = std::make_shared<Picture>();
        pic = slot;
        pic->used = ++clock_;
        while (pictures_.size() > 4) {  // (frames are drawn a little out of order: the last few pictures are still asked for)
            auto oldest = pictures_.begin();
            for (auto it = pictures_.begin(); it != pictures_.end(); ++it) if (it->second->used < oldest->second->used) oldest = it;
            pictures_.erase(oldest);
        }
    }
    const size_t bytes = (size_t)frame.stride() * frame.height();
    {
        std::lock_guard<std::mutex> l(pic->mu);
        if (!pic->ready || pic->pixels.size() != bytes) {
            render_layer(frame, mobjects, cam, 0, plan.count, nullptr);
            pic->pixels.assign(frame.data(), frame.data() + bytes);
            pic->ready = true;
        }
    }
    render_layer(frame, mobjects, cam, plan.count, (size_t)-1, pic->pixels.data());
}

// ------------------------------------------------------------------ a script that needs Python once
namespace {
std::string g_program;
struct Flattened { std::string key, text; std::vector<std::string> notes; bool ok = false; };
std::mutex g_flat_mu;
Flattened g_flat;  // the last script that was run: following a file imports it again at every save of anything
std::string read_file(const fs::path& p) {
    FILE* f = std::fopen(p.string().c_str(), "rb");
    if (!f) return {};
    std::string out;
    char buf[65536];
    for (size_t n; (n = std::fread(buf, 1, sizeof buf, f)) > 0;) out.append(buf, n);
    std::fclose(f);
    return out;
}
}  // namespace
std::string import_folder(const std::string& script) {
    std::error_code ec;
    fs::path p = fs::absolute(fs::path(script), ec);
    return (p.parent_path() / "manimcpp_import" / p.stem()).string();  // (one per script: its own files only)
}
size_t clear_import_caches(const std::string& script) {
    { std::lock_guard<std::mutex> l(g_flat_mu); g_flat = Flattened(); }
    size_t gone = 0;
    std::error_code ec;
    for (const fs::path& base : {fs::path(import_folder(script)), fs::absolute(fs::path("media"), ec)})
        for (const char* sub : {"flatten_answers", "images"}) {
            fs::path dir = base / sub;
            if (!fs::is_directory(dir, ec)) continue;
            for (auto it = fs::directory_iterator(dir, ec); !ec && it != fs::directory_iterator(); it.increment(ec)) ++gone;
            fs::remove_all(dir, ec);
        }
    return gone;
}
namespace {

}  // namespace

void set_program_path(const std::string& path) { g_program = path; }
std::string program_file(const char* argv0) {
#ifdef _WIN32
    std::wstring self(32768, L'\0');
    DWORD n = GetModuleFileNameW(nullptr, &self[0], (DWORD)self.size());
    if (n > 0 && n < self.size()) return fs::path(self.substr(0, n)).string();
#endif
    std::error_code ec;
    return fs::absolute(fs::path(argv0), ec).string();
}

// ---------------------------------------------------------------- why Python could not run a script
namespace {
const char* const kPythonFailed = "Python could not run this script, so everything the script computes is missing.";

// The packages ManimCpp knows the name of on the Python Package Index: module -> package. A module that is not here is
// not installed on a guess (a wrong name installs somebody else's package): the user is asked for the name.
const std::map<std::string, std::string>& pip_names() {
    static const std::map<std::string, std::string> names = {
        // the name differs
        {"cv2", "opencv-python"}, {"PIL", "pillow"}, {"sklearn", "scikit-learn"}, {"skimage", "scikit-image"}, {"yaml", "pyyaml"},
        {"bs4", "beautifulsoup4"}, {"mpl_toolkits", "matplotlib"}, {"dateutil", "python-dateutil"}, {"attr", "attrs"},
        // the name is the same
        {"numpy", "numpy"}, {"scipy", "scipy"}, {"matplotlib", "matplotlib"}, {"pandas", "pandas"}, {"sympy", "sympy"},
        {"mpmath", "mpmath"}, {"networkx", "networkx"}, {"numba", "numba"}, {"seaborn", "seaborn"}, {"plotly", "plotly"},
        {"statsmodels", "statsmodels"}, {"xarray", "xarray"}, {"h5py", "h5py"}, {"astropy", "astropy"}, {"lmfit", "lmfit"},
        {"uncertainties", "uncertainties"}, {"pint", "pint"}, {"shapely", "shapely"}, {"trimesh", "trimesh"}, {"imageio", "imageio"},
        {"tqdm", "tqdm"}, {"requests", "requests"}, {"pygments", "pygments"}, {"colour", "colour"}, {"svgelements", "svgelements"},
        {"noise", "noise"}, {"torch", "torch"}, {"jax", "jax"}, {"tensorflow", "tensorflow"}, {"pyvista", "pyvista"},
        {"joblib", "joblib"}, {"numexpr", "numexpr"}, {"openpyxl", "openpyxl"}, {"tifffile", "tifffile"}};
    return names;
}

// What a script imports that does not come with Python: the module names, or (pip = true) the names pip knows them by.
// A module that is a file or a folder next to the script (`script`: its path) is the script's own and is left out.
std::vector<std::string> script_packages(const std::string& text, bool pip = true, const std::string& script = "") {
    std::error_code ec;
    const fs::path dir = script.empty() ? fs::path() : fs::absolute(fs::u8path(script), ec).parent_path();
    static const std::set<std::string> standard = {
        "__future__", "abc", "argparse", "array", "bisect", "cmath", "collections", "colorsys", "copy", "csv", "dataclasses",
        "datetime", "decimal", "enum", "fractions", "functools", "glob", "heapq", "inspect", "io", "itertools", "json", "logging",
        "math", "numbers", "operator", "os", "pathlib", "pickle", "random", "re", "shutil", "statistics", "string", "struct",
        "subprocess", "sys", "tempfile", "textwrap", "time", "types", "typing", "warnings", "manim", "manimlib"};
    const std::map<std::string, std::string>& pip_name = pip_names();
    std::vector<std::string> out;
    std::istringstream lines(text);
    for (std::string line; std::getline(lines, line);) {
        size_t i = line.find_first_not_of(" \t");
        if (i == std::string::npos) continue;
        size_t skip = line.compare(i, 7, "import ") == 0 ? 7 : line.compare(i, 5, "from ") == 0 ? 5 : 0;
        if (!skip) continue;
        size_t a = line.find_first_not_of(' ', i + skip), b = a;
        while (b < line.size() && (std::isalnum((unsigned char)line[b]) || line[b] == '_')) ++b;
        if (a == std::string::npos || b == a) continue;
        std::string module = line.substr(a, b - a);
        if (standard.count(module)) continue;
        if (!dir.empty() && (fs::exists(dir / (module + ".py"), ec) || fs::is_directory(dir / module, ec))) continue;
        auto named = pip_name.find(module);
        std::string package = !pip || named == pip_name.end() ? module : named->second;  // (pip: python_failed_note sorts out the unknown)
        if (std::find(out.begin(), out.end(), package) == out.end()) out.push_back(package);
    }
    return out;
}

// A path from text that is usually UTF-8 but may not be: what a Python printed (on Windows it writes its own path in
// the system's ANSI code page when its output goes to a pipe, so an "Ö" arrives as one byte that is not UTF-8), or
// what conda wrote into its list. fs::u8path throws on such a byte, and that exception, on the finder's thread, took
// the editor down at startup for everyone whose user folder has such a letter (0.1.7). Text that is not UTF-8 is
// read as the system's ANSI code page on Windows, and as the bytes they are elsewhere; nothing throws.
bool valid_utf8(const std::string& s) {
    for (size_t i = 0; i < s.size();) {
        unsigned char c = (unsigned char)s[i];
        int n = c < 0x80 ? 0 : (c & 0xE0) == 0xC0 ? 1 : (c & 0xF0) == 0xE0 ? 2 : (c & 0xF8) == 0xF0 ? 3 : -1;
        if (n < 0 || i + n >= s.size()) return false;
        for (int k = 1; k <= n; ++k) if (((unsigned char)s[i + k] & 0xC0) != 0x80) return false;
        i += n + 1;
    }
    return true;
}
fs::path path_from_text(const std::string& s) {
    if (valid_utf8(s)) return fs::u8path(s);
#ifdef _WIN32
    DWORD cp = 0;  // (the process itself runs in UTF-8, so CP_ACP would be UTF-8 again: ask for the system's own page)
    if (!GetLocaleInfoEx(LOCALE_NAME_SYSTEM_DEFAULT, LOCALE_IDEFAULTANSICODEPAGE | LOCALE_RETURN_NUMBER, (LPWSTR)&cp,
                         sizeof cp / sizeof(wchar_t)) || cp == 0) cp = 1252;
    int n = MultiByteToWideChar(cp, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w((size_t)std::max(n, 0), L'\0');
    if (n > 0) MultiByteToWideChar(cp, 0, s.data(), (int)s.size(), &w[0], n);
    return fs::path(w);
#else
    return fs::path(s);
#endif
}

#ifdef _WIN32
// The Pythons registered on this computer (PEP 514): HKCU and HKLM, Software\Python\<company>\<tag>\InstallPath, with
// ExecutablePath or the folder. Everything that installs a Python writes itself there: python.org's installer (also
// into a folder of the user's choice), the Microsoft Store, the Python install manager, Anaconda. The `py` launcher
// reads the same list.
std::vector<std::string> registered_pythons() {
    std::vector<std::string> out;
    auto subkeys = [](HKEY key) {
        std::vector<std::wstring> names;
        wchar_t name[256];
        for (DWORD i = 0;; ++i) {
            DWORD n = 256;
            if (RegEnumKeyExW(key, i, name, &n, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS) break;
            names.emplace_back(name, n);
        }
        return names;
    };
    auto value = [](HKEY key, const wchar_t* name) {
        wchar_t buf[1024];
        DWORD n = sizeof buf;
        if (RegGetValueW(key, nullptr, name, RRF_RT_REG_SZ, nullptr, buf, &n) != ERROR_SUCCESS) return std::wstring();
        return std::wstring(buf);
    };
    struct Root { HKEY hive; REGSAM view; };
    for (Root root : {Root{HKEY_CURRENT_USER, 0}, Root{HKEY_LOCAL_MACHINE, KEY_WOW64_64KEY}, Root{HKEY_LOCAL_MACHINE, KEY_WOW64_32KEY}}) {
        HKEY python;
        if (RegOpenKeyExW(root.hive, L"Software\\Python", 0, KEY_READ | root.view, &python) != ERROR_SUCCESS) continue;
        for (auto& company : subkeys(python)) {
            if (company == L"PyLauncher") continue;  // (the launcher itself, not a Python)
            HKEY ck;
            if (RegOpenKeyExW(python, company.c_str(), 0, KEY_READ | root.view, &ck) != ERROR_SUCCESS) continue;
            for (auto& tag : subkeys(ck)) {
                HKEY ik;
                if (RegOpenKeyExW(ck, (tag + L"\\InstallPath").c_str(), 0, KEY_READ | root.view, &ik) != ERROR_SUCCESS) continue;
                std::wstring exe = value(ik, L"ExecutablePath");
                if (exe.empty()) { std::wstring dir = value(ik, nullptr); if (!dir.empty()) exe = (fs::path(dir) / "python.exe").wstring(); }
                if (!exe.empty()) out.push_back(fs::path(exe).u8string());
                RegCloseKey(ik);
            }
            RegCloseKey(ck);
        }
        RegCloseKey(python);
    }
    return out;
}
#endif

// Every place a Python is usually installed in, the configured one first. A program started from the Finder or the Start
// menu does not have the terminal's PATH, and a computer often has several Pythons of which only one has the packages
// (Homebrew's, python.org's, Anaconda's, the system's), so `python3` alone finds the wrong one or none.
std::vector<std::string> python_candidates(const std::string& configured, const std::string& script = "",
                                           const std::vector<std::string>& folders = {}) {
    std::vector<std::string> out;
    std::error_code ec;
    auto add = [&](const fs::path& p) {
        std::string s = p.string();
        if (!s.empty() && fs::exists(p, ec) && std::find(out.begin(), out.end(), s) == out.end()) out.push_back(s);
    };
    auto newest_first = [&](const fs::path& dir, const std::string& prefix, const fs::path& rest) {
        std::vector<fs::path> found;
        if (fs::is_directory(dir, ec))
            for (auto& e : fs::directory_iterator(dir, ec))
                if (e.path().filename().string().rfind(prefix, 0) == 0) found.push_back(e.path() / rest);
        std::sort(found.rbegin(), found.rend());
        for (auto& p : found) add(p);
    };
    // a Python inside an environment folder: bin/python3 (macOS, Linux), Scripts\python.exe or python.exe (Windows)
    auto add_env = [&](const fs::path& env) {  // (one entry per environment)
#ifdef _WIN32
        if (fs::exists(env / "Scripts" / "python.exe", ec)) add(env / "Scripts" / "python.exe");
        else add(env / "python.exe");
#else
        if (fs::exists(env / "bin" / "python3", ec)) add(env / "bin" / "python3");
        else add(env / "bin" / "python");
#endif
    };
    auto add_envs_in = [&](const fs::path& dir) {  // every environment that is a folder of `dir`, by name
        std::vector<fs::path> found;
        if (fs::is_directory(dir, ec))
            for (auto& e : fs::directory_iterator(dir, ec))
                if (e.is_directory(ec)) found.push_back(e.path());
        std::sort(found.begin(), found.end());
        for (auto& p : found) add_env(p);
    };
    // every environment conda ever made, wherever it is (an installation for all users in C:\Users\Public, a folder of
    // the user's choice): conda writes each one's folder into ~/.conda/environments.txt
    auto add_conda_list = [&](const char* home) {
        if (!home) return;
        std::ifstream f(fs::path(home) / ".conda" / "environments.txt");
        for (std::string line; std::getline(f, line);) {
            while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
            if (!line.empty()) add_env(path_from_text(line));
        }
    };
    // virtual environments next to the script: its folder and the three above it (a project's .venv)
    auto add_script_envs = [&] {
        fs::path dir = script.empty() ? fs::path() : fs::absolute(path_from_text(script), ec).parent_path();
        for (int up = 0; up < 4 && !dir.empty(); ++up, dir = dir.parent_path()) {
            for (const char* name : {".venv", "venv", "env", ".env"}) add_env(dir / name);
            if (dir == dir.root_path()) break;
        }
        // the folders the user chose: a Python in it, the folder as an environment, and every folder inside it as one
        for (auto& f : folders) {
            fs::path dir = path_from_text(f);
#ifdef _WIN32
            add(dir / "python.exe");
#else
            add(dir / "python3");
#endif
            add_env(dir);
            add_envs_in(dir);
            add_envs_in(dir / "envs");
        }
    };
#ifdef _WIN32
    out.push_back(configured);  // (a command on PATH)
    add_script_envs();
    if (configured != "py") out.push_back("py");  // the launcher python.org installs
    const char* local = std::getenv("LOCALAPPDATA");
    const char* roaming = std::getenv("APPDATA");
    const char* home = std::getenv("USERPROFILE");
    const char* pub = std::getenv("PUBLIC");
    // every Python registered for this computer (PEP 514): python.org's installer, the Microsoft Store, the Python
    // install manager (python.org's new one, `py`), Anaconda; also one installed into a folder of the user's choice
    for (auto& p : registered_pythons()) add(p);
    if (local) add_envs_in(fs::path(local) / "Python");  // the install manager: pythoncore-3.14-64, ...
    if (local) newest_first(fs::path(local) / "Programs" / "Python", "Python3", "python.exe");  // python.org, for this user
    for (const char* var : {"ProgramFiles", "ProgramFiles(x86)"})  // python.org, for all users
        if (const char* dir = std::getenv(var)) newest_first(fs::path(dir), "Python3", "python.exe");
    newest_first("C:/", "Python3", "python.exe");  // python.org's old default, pyenv-win's copies
    if (local) newest_first(fs::path(local) / "Microsoft" / "WindowsApps", "PythonSoftwareFoundation.Python.", "python.exe");  // the Store
    std::vector<fs::path> conda;
    for (const char* name : {"miniconda3", "anaconda3", "miniforge3", "mambaforge"}) {
        if (home) conda.push_back(fs::path(home) / name);
        if (pub) conda.push_back(fs::path(pub) / name);  // "install for all users" puts it into C:\Users\Public
        conda.push_back(fs::path("C:/ProgramData") / name);
        if (local) conda.push_back(fs::path(local) / name);
    }
    for (auto& root : conda) add(root / "python.exe");
    add_conda_list(home);
    for (auto& root : conda) add_envs_in(root / "envs");
    if (home) {
        add_envs_in(fs::path(home) / ".conda" / "envs");
        add_envs_in(fs::path(home) / ".virtualenvs");
        add_envs_in(fs::path(home) / ".venvs");
        add_envs_in(fs::path(home) / "Envs");
        add_envs_in(fs::path(home) / ".pyenv" / "pyenv-win" / "versions");
    }
    if (roaming) add_envs_in(fs::path(roaming) / "uv" / "python");  // uv's own Pythons
#else
    bool use_configured = true;
#ifdef __APPLE__
    // macOS' own /usr/bin/python3 is only a stand-in until Apple's developer tools are installed: starting it then opens
    // Apple's "install the tools?" window and runs nothing. It is not tried in that case.
    const bool apple_python = fs::exists("/Library/Developer/CommandLineTools/usr/bin/python3", ec) || fs::exists("/Applications/Xcode.app", ec);
    if (configured == "python3" && !apple_python) {
        std::istringstream dirs(std::getenv("PATH") ? std::getenv("PATH") : "");
        for (std::string d; std::getline(dirs, d, ':');)
            if (fs::exists(fs::path(d) / "python3", ec)) { use_configured = d != "/usr/bin"; break; }
    }
#endif
    if (use_configured) out.push_back(configured);
    add_script_envs();
    const char* home = std::getenv("HOME");
    add("/opt/homebrew/bin/python3");
    add("/usr/local/bin/python3");
    newest_first("/Library/Frameworks/Python.framework/Versions", "3", fs::path("bin") / "python3");  // python.org
    for (const char* name : {"miniconda3", "anaconda3", "miniforge3", "mambaforge", "opt/anaconda3", "opt/miniconda3", "opt/miniforge3"})
        if (home) add(fs::path(home) / name / "bin" / "python3");
    for (const char* dir : {"/opt/anaconda3", "/opt/miniconda3", "/opt/miniforge3", "/opt/homebrew/anaconda3",
                            "/opt/homebrew/Caskroom/miniconda/base", "/opt/homebrew/Caskroom/miniforge/base"})
        add(fs::path(dir) / "bin" / "python3");
    if (home) add(fs::path(home) / ".pyenv" / "shims" / "python3");
    // environments: conda's (every installation's envs/ and ~/.conda/envs), pyenv's versions, virtualenvwrapper's
    std::vector<fs::path> conda = {"/opt/anaconda3", "/opt/miniconda3", "/opt/miniforge3", "/opt/homebrew/anaconda3",
                                   "/opt/homebrew/Caskroom/miniconda/base", "/opt/homebrew/Caskroom/miniforge/base"};
    if (home)
        for (const char* name : {"miniconda3", "anaconda3", "miniforge3", "mambaforge", "opt/anaconda3", "opt/miniconda3", "opt/miniforge3"})
            conda.push_back(fs::path(home) / name);
    add_conda_list(home);
    for (auto& root : conda) add_envs_in(root / "envs");
    if (home) {
        add_envs_in(fs::path(home) / ".conda" / "envs");
        add_envs_in(fs::path(home) / ".pyenv" / "versions");
        add_envs_in(fs::path(home) / ".virtualenvs");
        add_envs_in(fs::path(home) / ".venvs");
        add_envs_in(fs::path(home) / ".local" / "share" / "uv" / "python");  // uv's own Pythons
    }
#ifdef __APPLE__
    if (apple_python) add("/usr/bin/python3");
#else
    add("/usr/bin/python3");
#endif
#endif
    return out;
}

// One Python, asked what it is and what it lacks (a line of list_pythons), without importing anything: a real import of
// NumPy and SciPy takes several times as long as starting Python does. Never throws.
PythonChoice ask_python(const std::string& python, const std::vector<std::string>& modules) {
    // Each Python says what it is (sys.executable: `python` and `py` are commands, and a symlink is another name), its
    // version, and which of the modules it lacks; one line, tab-separated, the last line it prints (a launcher may
    // print a notice of its own first). Written as UTF-8 bytes (.encode() without an argument), not with print: on
    // Windows print would use the ANSI code page for a pipe, which path_from_text then has to guess. No quotes inside:
    // the same text goes through cmd.exe and through sh.
    static const std::string ask = "import importlib.util as u,sys;sys.stdout.buffer.write((chr(9).join([sys.executable,sys.version.split()[0]]"
                                   "+[m for m in sys.argv[1:] if u.find_spec(m) is None])+chr(10)).encode())";
    PythonChoice c;
    c.path = python;
    try {
        std::string cmd = shell_quote(python) + " -c " + shell_quote(ask), said;
        for (auto& m : modules) cmd += " " + m;
        int code = -1;
        if (FILE* f = open_pipe(cmd + " 2>&1", "r")) {
            char buf[1024];
            while (std::fgets(buf, sizeof buf, f)) said += buf;
            code = close_pipe(f);
        }
        while (!said.empty() && (said.back() == '\n' || said.back() == '\r' || said.back() == ' ')) said.pop_back();
        c.starts = code == 0;
        if (c.starts) {
            std::string line = said.substr(said.find_last_of('\n') == std::string::npos ? 0 : said.find_last_of('\n') + 1);
            std::vector<std::string> fields;
            for (size_t a = 0, b; a <= line.size(); a = b + 1) {
                b = line.find('\t', a);
                if (b == std::string::npos) b = line.size();
                fields.push_back(line.substr(a, b - a));
            }
            if (fields.size() >= 2) { c.exe = path_from_text(fields[0]).u8string(); c.version = fields[1]; }
            for (size_t i = 2; i < fields.size(); ++i) if (!fields[i].empty()) c.missing += (c.missing.empty() ? "" : " ") + fields[i];
        }
    } catch (const std::exception& e) {  // (nothing of this may end the program: shown as one that does not start)
        std::fprintf(stderr, "Python finder: %s: %s\n", python.c_str(), e.what());
        c = PythonChoice();
        c.path = python;
    }
    return c;
}

// The same Python under two names is one: the file, as the system knows it. The Python of a virtual environment is
// itself, although it may be a link to the one the environment was made from: its packages are its own.
std::string python_file(const std::string& exe) {
    std::error_code ec;
    const fs::path given = path_from_text(exe), dir = given.parent_path();
    const bool env = fs::exists(dir / "pyvenv.cfg", ec) || fs::exists(dir.parent_path() / "pyvenv.cfg", ec);
    ec.clear();
    fs::path p = env ? fs::weakly_canonical(dir, ec) / given.filename() : fs::weakly_canonical(given, ec);
    std::string s = ec ? exe : p.u8string();
#ifdef _WIN32
    for (auto& ch : s) ch = (char)std::tolower((unsigned char)ch);
#endif
    return s;
}

// The Python to run a script with: the first of the candidates that has every module the script imports. Without one,
// the first that starts at all (the note then names what it lacks), and the configured one when none starts. `file`:
// which Python that is (python_file) when it has every module, otherwise empty. `refused`: the ones that turned out not to do.
std::string find_python(const std::string& configured, const std::vector<std::string>& modules, const std::string& script,
                        const std::vector<std::string>& folders, bool automatic, const std::set<std::string>& refused, std::string& file) {
    file.clear();
    if (!automatic) return configured;  // the user chose this one: no other is used in its place
    static std::mutex mu;
    static std::map<std::string, std::pair<std::string, std::string>> found;  // (what worked is remembered; what did not is tried again)
    std::string key = configured + "\n" + script;
    for (auto& f : folders) key += "\n" + f;
    for (auto& m : modules) key += " " + m;
    {
        std::lock_guard<std::mutex> l(mu);
        auto it = found.find(key);
        if (it != found.end() && !refused.count(it->second.second)) { file = it->second.second; return it->second.first; }
    }
    std::string starts;
    std::set<std::string> asked;  // each Python is started once, whatever its names are
    for (auto& python : python_candidates(configured, script, folders)) {
        if (asked.count(python_file(python))) continue;
        const PythonChoice c = ask_python(python, modules);
        if (!c.starts) continue;
        const std::string id = python_file(c.exe.empty() ? python : c.exe);
        asked.insert(id);
        if (starts.empty()) starts = python;
        if (!c.missing.empty() || refused.count(id)) continue;
        std::lock_guard<std::mutex> l(mu);
        found[key] = {python, id};
        file = id;
        return python;
    }
    return starts.empty() ? configured : starts;
}

// The note for the three cases, from the last line Python (or the shell) printed.
std::string python_failed_note(const std::string& last, const std::string& python_path, const std::string& script_text,
                               const std::string& script, const std::vector<std::string>& folders, bool automatic) {
    auto has = [&](const char* part) { return last.find(part) != std::string::npos; };
    const std::string python = python_path.find(' ') == std::string::npos ? python_path : shell_quote(python_path);
    std::string modules, unknown;
    for (auto& m : script_packages(script_text, false, script)) modules += " " + m;
    std::string packages = pip_packages(modules, &unknown);
    if (!packages.empty()) packages = " " + packages;
    // (a module whose package ManimCpp does not know is named, not guessed)
    const std::string ask = unknown.empty() ? "" : " ManimCpp does not know what the package of \"" + unknown + "\" is called: install it as its "
                                                   "documentation says.";
    std::string what, command;
    const std::string missing = "No module named '";
    size_t at = last.find(missing);
    if (last.empty() || has("command not found") || has("not recognized") || has("No such file") || has("Python was not found") ||
        has("xcode-select") || has("developer tools") || has("developer path")) {
        what = "Python is not installed on this computer. ManimCpp opens ordinary Manim scripts without it, but this script "
               "computes what it draws, and for that it is run once with Python.";
#if defined(__APPLE__)
        what += " Install it with the first command below (a window from Apple asks to install the \"command line developer tools\")" +
                std::string(packages.empty() ? "." : ", then install what the script uses with the second.");
        command = "xcode-select --install";
        if (!packages.empty()) command += "\n" + python + " -m pip install" + packages;
#elif defined(_WIN32)
        what += " Install Python from https://www.python.org/downloads/ (tick \"Add python.exe to PATH\")" +
                std::string(packages.empty() ? "." : ", then install what the script uses with the command below.");
        if (!packages.empty()) command = python + " -m pip install" + packages;
#else
        what += " Install Python 3 and pip with your system's package manager" +
                std::string(packages.empty() ? "." : ", then install what the script uses with the command below.");
        if (!packages.empty()) command = python + " -m pip install" + packages;
#endif
    } else if (at != std::string::npos) {
        std::string module = last.substr(at + missing.size());
        module = module.substr(0, module.find_first_of("'."));
        if (automatic)
            what = "The script uses the Python package \"" + module + "\", and none of the " +
                   std::to_string(python_candidates(python_path, script, folders).size()) + " Pythons found on this computer has it. Install what the "
                   "script uses with the command below, or add the folder of another Python, then try again.";
        else
            what = "The script uses the Python package \"" + module + "\", and the Python that is chosen (" + python_path + ") does not have it. "
                   "Install what the script uses into it with the command below, or choose another Python or \"Choose automatically\" in the "
                   "list, then try again.";
        if (!packages.empty()) command = python + " -m pip install" + packages;
    } else {
        what = "Python stopped with an error while it ran the script. The same error would stop the script in Python Manim; "
               "the details say where.";
    }
    if (!command.empty() || has("No module named")) what += ask;
    std::string note = std::string(kPythonFailed) + "\n" + what + "\n";
    std::istringstream commands(command);
    for (std::string c; std::getline(commands, c);) note += "  $ " + c + "\n";
    return note + "(" + (last.empty() ? "'" + python + "' did not start" : last) + ")";
}
}  // namespace

std::vector<PythonChoice> list_pythons(const Settings& settings, const std::string& script) {
    const std::string& configured = settings.python;
    std::vector<std::string> modules;
    if (!script.empty()) modules = script_packages(read_file(fs::u8path(script)), false, script);
    // A Python that was found ready stays ready for this run of the program (packages are not taken away meanwhile);
    // one that lacked something is asked again, since that is what the user is about to change.
    static std::mutex mu;
    static std::map<std::string, PythonChoice> ready;
    std::string wanted;
    for (auto& m : modules) wanted += " " + m;
    auto identity = python_file;  // the same Python under two names is one line
    std::vector<PythonChoice> out;
    std::map<std::string, size_t> seen;  // identity -> line
    for (auto& python : python_candidates(configured, script, settings.python_folders)) {
        PythonChoice c;
        c.path = python;
        bool known = false;
        {
            std::lock_guard<std::mutex> l(mu);
            auto it = ready.find(python + "\n" + wanted);
            if (it != ready.end()) { c = it->second; known = true; }
        }
        if (!known) {
            c = ask_python(python, modules);
            if (c.starts && c.missing.empty()) { std::lock_guard<std::mutex> l(mu); ready[python + "\n" + wanted] = c; }
        }
        if (!c.exe.empty()) {
            auto it = seen.find(identity(c.exe));
            if (it != seen.end()) {  // the same Python again, under another name: noted on its line
                PythonChoice& first = out[it->second];
                if (python != first.path && identity(python) != it->first && first.also.find(python) == std::string::npos)
                    first.also += (first.also.empty() ? "" : ", ") + python;
                continue;
            }
            seen[identity(c.exe)] = out.size();
        }
        out.push_back(c);
    }
    return out;
}

std::string pip_packages(const std::string& missing, std::string* unknown) {
    std::istringstream modules(missing);
    std::string out;
    if (unknown) unknown->clear();
    for (std::string m; modules >> m;) {
        auto named = pip_names().find(m);
        if (named != pip_names().end()) { if ((" " + out + " ").find(" " + named->second + " ") == std::string::npos) out += (out.empty() ? "" : " ") + named->second; }
        else if (unknown) *unknown += (unknown->empty() ? "" : " ") + m;
    }
    return out;
}

bool pip_packages_valid(const std::string& packages) {
    bool any = false;
    for (unsigned char c : packages) {
        if (std::isalnum(c)) any = true;
        else if (!std::strchr(" ._-[],=<>!~", c)) return false;  // (nothing a shell would read as more than a name)
    }
    return any && packages.find_first_not_of(' ') != std::string::npos && packages[packages.find_first_not_of(' ')] != '-';
}

std::string pip_install_command(const std::string& python, const std::string& packages) {
    return shell_quote(python) + " -m pip install " + packages;
}

bool python_problem(const std::vector<std::string>& notes, PythonProblem* out) {
    if (notes.empty() || notes[0].rfind(kPythonFailed, 0) != 0) return false;
    if (!out) return true;
    *out = PythonProblem();
    std::istringstream lines(notes[0]);
    std::string line;
    std::getline(lines, line);  // the sentence itself
    while (std::getline(lines, line)) {
        if (line.rfind("  $ ", 0) == 0) out->command += (out->command.empty() ? "" : "\n") + line.substr(4);
        else if (line.size() >= 2 && line.front() == '(' && line.back() == ')') out->detail = line.substr(1, line.size() - 2);
        else out->what += (out->what.empty() ? "" : " ") + line;
    }
    return true;
}

bool import_script(const std::string& path, Project& p, std::vector<std::string>* notes, std::string* err,
                   std::vector<std::string>* issues, const std::string& scene, const Settings& s,
                   const std::function<void(const std::string&)>& stage, const std::string& module_dir,
                   const std::function<void(double)>& progress) {
    // How far it is, for the editor's import box: reading the script 0-15 %, running it with Python 15-85 %, reading
    // what Python made of it 85-100 % (a script that needs no Python is done after the first). Each part says which line
    // it has reached; the box is told when the whole percent changes.
    int shown = -1;
    auto report = [&](double from, double to, double part) {  // true when the whole percent changed
        if (!progress) return false;
        double f = from + (to - from) * std::clamp(part, 0.0, 1.0);
        if ((int)(f * 100) == shown) return false;
        shown = (int)(f * 100);
        progress(f);
        return true;
    };
    auto lines_of = [&](const char* what, double from, double to) {
        return [&, what, from, to](int line, int lines) {
            if (report(from, to, lines > 0 ? (double)line / lines : 0) && stage)
                stage(std::string(what) + ", line " + std::to_string(line) + " of " + std::to_string(lines));
        };
    };
    const bool log = std::getenv("MANIMCPP_IMPORT_LOG") != nullptr;
    auto since = std::chrono::steady_clock::now();
    auto took = [&](const char* what) {  // MANIMCPP_IMPORT_LOG: the time of each part
        auto now = std::chrono::steady_clock::now();
        if (log) std::fprintf(stderr, "%6.0f ms  %s\n", std::chrono::duration<double, std::milli>(now - since).count(), what);
        since = now;
    };
    std::vector<std::string> n1, i1;
    {   // a manimized script brings what Python made of it along (as long as its text is as it was)
        std::string code, e;
        Project ready;
        if (read_manimized(read_file(path), scene, code, n1) && Project::from_python(code, ready, &n1, &e, nullptr)) {
            p = ready;
            if (notes) *notes = n1;
            if (issues) issues->clear();
            return true;
        }
        n1.clear();
    }
    {
        if (stage) stage("reading the script");
        report(0, 0.15, 0);
        ImportProgress lines(progress ? std::function<void(int, int)>(lines_of("reading the script", 0, 0.15)) : nullptr);
        if (!p.load_python(path, &n1, err, &i1, scene)) return false;
        took("read as it is");
    }
    auto give = [&](const std::vector<std::string>& n, const std::vector<std::string>& i) {
        if (notes) *notes = n;
        if (issues) *issues = i;
        return true;
    };
    const bool late = n1.empty() && updaters_read_rewritten_names(read_file(path));
    if (n1.empty() && !late) {
        // Everything was read, but an expression with a function of manim.utils may be one only a run of the script can work out
        // (split_bezier(...), proportions_along_bezier_curve_for_point(...)[0]): the drawing says so
        EvalInfo info;
        if (uses_manim_utils(read_file(path))) evaluate(p, 1e18, &info);
        if (std::none_of(info.warnings.begin(), info.warnings.end(), [](const std::string& w) { return w.find("cannot evaluate") != std::string::npos || w.find("cannot read") != std::string::npos; })) return give(n1, i1);
    }
    // only the scene that is opened: a script with several (a whole video and its parts) is not run several times.
    // With none asked for, the one the importer took (the first)
    std::string run_scene = scene;
    if (run_scene.empty()) {
        auto scenes = python_scenes(read_file(path));
        if (scenes.size() > 1 && std::find(scenes.begin(), scenes.end(), p.scene_name) != scenes.end()) run_scene = p.scene_name;
    }
    auto on = [](const char* name) { const char* v = std::getenv(name); return v && *v && *v != '0'; };
    // what a run of the script gave (the runner's or Python's), read
    auto take = [&](const std::string& text, const std::vector<std::string>& left_out, const char* doing, double from) {
        if (stage) stage(doing);
        report(from, 1, 0);
        Project p2;
        std::vector<std::string> n2, i2;
        std::string err2;
        {
            ImportProgress lines(progress ? std::function<void(int, int)>(lines_of(doing, from, 1)) : nullptr);
            if (!Project::from_python(text, p2, &n2, &err2, &i2)) return false;
        }
        took("reading what it made");
        n2.insert(n2.end(), left_out.begin(), left_out.end());
        for (auto& i : i2)  // "line 7: ..." counts the lines of the flattened text
            if (i.rfind("line ", 0) == 0 && i.find(": ") != std::string::npos) i.erase(0, i.find(": ") + 2);
        p = p2;
        if (notes) *notes = n2;
        if (issues) *issues = i2;
        return true;
    };
    if (!on("MANIMCPP_NO_RUNNER")) {  // ManimCpp runs it itself (py_run.cpp); what it does not know goes to Python
        const std::string text = read_file(path);
        const int all = (int)std::count(text.begin(), text.end(), '\n') + 1;
        FlatScript made;
        std::string why;
        bool ok = run_script(text, path, run_scene, made, why, progress ? std::function<void(int)>([&](int line) { lines_of("running the script", 0.15, 0.7)(line, all); }) : nullptr);
        took("the runner");
        if (log) std::fprintf(stderr, "ManimCpp's own runner: %s\n", ok ? "done" : why.c_str());
        if (ok) {
            for (auto& [id, t] : made.tables) add_baked_table(id, std::move(t));
            if (take(made.code, made.notes, "reading the scene", 0.7)) return true;
        }
        shown = -1;
    }
    if (late) {
        n1.push_back("an updater reads a name that gets another value later: the value it had when the updater was made is used");
        return give(n1, i1);
    }
    fs::path tool = fs::path(tools_dir()) / "flatten_manim.py";
    std::error_code ec;
    if (on("MANIMCPP_NO_PYTHON") || g_program.empty() || !fs::exists(tool, ec)) return give(n1, i1);

    Flattened flat;
    std::string key = s.python + (s.python_auto ? "\nauto\n" : "\nchosen\n") + path + "\n" + scene + "\n" + read_file(path);
    for (auto& f : s.python_folders) key += "\n" + f;
    {
        std::lock_guard<std::mutex> l(g_flat_mu);
        if (g_flat.key == key) flat = g_flat;
    }
    if (flat.key.empty()) {
        if (stage) stage("running the script with Python");
        static std::atomic<int> counter{0};
        fs::path dir = fs::temp_directory_path(ec) / ("manimcpp_import_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) +
                                                      "_" + std::to_string(counter++));
        fs::create_directories(dir, ec);
        fs::path out = dir / "flat.py", baked = dir / "baked.json";
        const std::string script_text = read_file(path);
        const std::vector<std::string> modules = script_packages(script_text, false, path);
        std::set<std::string> refused;  // Pythons that have a package the script imports but cannot import it
        std::string python_id, python = find_python(s.python, modules, path, s.python_folders, s.python_auto, refused, python_id);
        std::string cmd = " " + shell_quote(tool.string()) + " " + shell_quote(path) + " -o " + shell_quote(out.string()) + " --baked " +
                          shell_quote(baked.string()) + " --manimcpp " +shell_quote(g_program);
        if (!run_scene.empty()) cmd += " --scene " + shell_quote(run_scene);
        if (!module_dir.empty()) cmd += " --path " + shell_quote(module_dir);
        // the pictures the script computes (ImageMobject(array)) are kept as PNG files in the script's import folder; the
        // engine's answers go next to them (flatten_manim.py: images/../flatten_answers)
        cmd += " --images " + shell_quote((fs::path(import_folder(path)) / "images").string());
        std::string log;
        int code = -1;
        for (;;) {
            log.clear();
            code = -1;
            FILE* f = open_pipe(shell_quote(python) + cmd + " 2>&1", "r");
            if (!f) break;
            char buf[4096];
            report(0.15, 0.85, 0);
            while (std::fgets(buf, sizeof buf, f)) {
                // "progress: 0.4123 line 512 of 820, scene 1 of 4 (OCTVideo)" (flatten_manim.py Progress): not part of the log
                if (std::strncmp(buf, "progress: ", 10) == 0) {
                    char* rest = nullptr;
                    double part = std::strtod(buf + 10, &rest);
                    std::string where = rest ? rest : "";
                    while (!where.empty() && (where.back() == '\n' || where.back() == '\r')) where.pop_back();
                    if (!where.empty() && where[0] == ' ') where.erase(0, 1);
                    report(0.15, 0.85, part);
                    if (stage) stage("running the script with Python" + (where.empty() ? std::string() : ", " + where));
                    continue;
                }
                log += buf;
            }
            code = close_pipe(f);
            if (std::getenv("MANIMCPP_IMPORT_LOG")) std::fprintf(stderr, "%s%s\n-> %d\n%s\n", shell_quote(python).c_str(), cmd.c_str(), code, log.c_str());
            // find_python only looked whether the packages are there. When one cannot be imported after all (a broken
            // installation), the next Python is tried; any other error is the script's own and stays
            if (code == 0 || modules.empty() || python_id.empty()) break;
            std::string imports = "import sys";
            for (auto& m : modules) imports += ", " + m;
            if (run_quiet(shell_quote(python) + " -c " + shell_quote(imports)) == 0) break;
            refused.insert(python_id);
            python = find_python(s.python, modules, path, s.python_folders, s.python_auto, refused, python_id);
        }
        flat.key = key;
        std::string last;
        std::stringstream lines(log);
        for (std::string line; std::getline(lines, line);) {
            while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
            if (line.rfind("note: ", 0) == 0) flat.notes.push_back(line.substr(6));
            else if (!line.empty()) last = line;
        }
        flat.ok = code == 0 && fs::exists(out, ec);
        if (flat.ok) {
            flat.text = read_file(out);
            try {
                json j = json::parse(read_file(baked));
                for (auto& [id, t] : j.items()) {
                    BakedTable table;
                    table.keys = t.at("keys").get<std::vector<double>>();
                    table.rows = t.at("rows").get<std::vector<std::string>>();
                    if (!table.keys.empty() && table.keys.size() == table.rows.size()) add_baked_table(id, std::move(table));
                }
            } catch (std::exception&) {}  // (no table: the script has no updater that computes)
        } else if (last.empty() && !flat.notes.empty()) {
            // Python did run and stopped with a note of its own (what the script needs that only the engine knows): that note is
            // the reason, not "Python is not installed"
        } else {
            flat.notes.clear();
            flat.notes.push_back(python_failed_note(last, python, script_text, path, s.python_folders, s.python_auto));
        }
        fs::remove_all(dir, ec);
        // (a run that failed is not kept: the next try may be after the missing package was installed)
        if (flat.ok) { std::lock_guard<std::mutex> l(g_flat_mu); g_flat = flat; }
    }
    if (!flat.ok) { n1.insert(n1.begin(), flat.notes.begin(), flat.notes.end()); return give(n1, i1); }  // (first: the one line that matters)
    return take(flat.text, flat.notes, "reading what Python made of it", 0.85) || give(n1, i1);
}

std::string manimized_name(const std::string& script) {
    fs::path f(script);
    return (f.parent_path() / (f.stem().string() + "_manimized.py")).string();
}

Manimized manimize_script(const std::string& path, bool force, const Settings& s, const std::function<void(const std::string&)>& say,
                          const std::function<void(double)>& progress) {
    fs::path tool = fs::path(tools_dir()) / "manimize.py";
    std::error_code ec;
    if (!fs::exists(path, ec)) { say("There is no file " + path); return Manimized::Failed; }
    if (g_program.empty() || !fs::exists(tool, ec)) { say("tools/manimize.py is missing"); return Manimized::Failed; }
    const std::string script_text = read_file(path);
    const std::vector<std::string> modules = script_packages(script_text, false, path);
    std::set<std::string> refused;
    std::string python_id, python = find_python(s.python, modules, path, s.python_folders, s.python_auto, refused, python_id);
    FILE* f = open_pipe(shell_quote(python) + " " + shell_quote(tool.string()) + " " + shell_quote(path) + " --manimcpp " + shell_quote(g_program) +
                        (force ? " --force" : "") + " 2>&1", "r");
    if (!f) { say("Python could not be started"); return Manimized::Failed; }
    std::string last, result;
    auto take = [&](std::string line) {
        while (!line.empty() && (line.back() == '\n' || line.back() == '\r')) line.pop_back();
        if (line.rfind("progress: ", 0) == 0) { if (progress) progress(std::strtod(line.c_str() + 10, nullptr)); return; }
        if (line.rfind("result: ", 0) == 0) { result = line.substr(8); return; }  // the last line, when all went well
        if (line.empty()) return;
        last = line;
        say(line);
    };
    std::string line;
    char buf[4096];
    while (std::fgets(buf, sizeof buf, f)) {
        line += buf;
        if (line.back() == '\n') { take(line); line.clear(); }
    }
    if (!line.empty()) take(line);
    close_pipe(f);
    if (result == "done") return Manimized::Done;
    if (result == "nothing") return Manimized::Nothing;
    if (result == "exists") return Manimized::There;
    say(python_failed_note(last, python, script_text, path, s.python_folders, s.python_auto));
    return Manimized::Failed;
}

// ------------------------------------------------------------------ shell helpers
FILE* open_pipe(const std::string& command, const char* mode) {
#ifdef _WIN32
    // cmd.exe strips the first and the last quote of a command line that starts with a quote,
    // which breaks `"C:\path\ffmpeg.exe" ... "out file.mp4"`. An outer pair of quotes prevents that.
    return _popen(("\"" + command + "\"").c_str(), mode);
#else
    FILE* f = popen(command.c_str(), mode[0] == 'w' ? "w" : "r");
    // A program that ends early (ffmpeg with an encoder it cannot use) must be an error of fwrite, not the signal that ends
    // this one. After popen: the program started must not inherit it.
    static const bool ignored = std::signal(SIGPIPE, SIG_IGN) != SIG_ERR;
    (void)ignored;
    return f;
#endif
}
int close_pipe(FILE* f) { return pclose(f); }

int run_quiet(const std::string& command) {
#ifdef _WIN32
    return std::system(("\"" + command + " >NUL 2>&1\"").c_str());
#else
    return std::system((command + " >/dev/null 2>&1").c_str());
#endif
}

void startup_mark(const char* what) {
    static const bool on = [] { const char* e = std::getenv("MANIMCPP_STARTUP"); return e && *e && *e != '0'; }();
    if (!on) return;
    static const auto t0 = std::chrono::steady_clock::now();
    static auto last = t0;
    auto now = std::chrono::steady_clock::now();
    std::fprintf(stderr, "startup %7.1f ms (+%6.1f)  %s\n", std::chrono::duration<double, std::milli>(now - t0).count(),
                 std::chrono::duration<double, std::milli>(now - last).count(), what);
    last = now;
}

// ------------------------------------------------------------------ video encoder (GPU when there is one)
namespace {
struct Encoder { const char* name; const char* args; const char* pix_fmt; };
// Quality settings are roughly equivalent to libx264 -crf 18.
const Encoder kCpuEncoder = {"libx264", "-preset veryfast -crf 18", "yuv420p"};
const Encoder kHardwareEncoders[] = {
    {"h264_nvenc", "-preset p5 -rc vbr -cq 19 -b:v 0", "yuv420p"},       // NVIDIA
    {"h264_qsv", "-preset medium -global_quality 19", "nv12"},            // Intel (Arc, Iris, UHD)
    {"h264_amf", "-quality quality -rc cqp -qp_i 18 -qp_p 20", "nv12"},   // AMD
    {"h264_videotoolbox", "-q:v 65", "yuv420p"},                          // Apple
};

const Encoder* hardware_encoder(const std::string& name) {
    for (auto& e : kHardwareEncoders) if (name == e.name) return &e;
    return nullptr;
}

std::string encoder_flags(const std::string& name) {
    if (name == kCpuEncoder.name) return std::string("-c:v libx264 ") + kCpuEncoder.args + " -pix_fmt " + kCpuEncoder.pix_fmt;
    if (auto* e = hardware_encoder(name)) return "-c:v " + name + " " + e->args + " -pix_fmt " + e->pix_fmt;
    return "-c:v " + name + " -pix_fmt yuv420p";  // user-chosen encoder, ffmpeg defaults
}

// Encodes a few frames with every hardware encoder; the first one that works wins. Having the
// encoder compiled into ffmpeg is not enough, the matching GPU and driver must be there too.
std::string probe_hardware_encoder(const std::string& ffmpeg) {
    for (auto& e : kHardwareEncoders) {
        std::string cmd = shell_quote(ffmpeg) + " -hide_banner -loglevel error -f lavfi -i color=c=black:s=640x360:r=30"
                          " -frames:v 5 " + encoder_flags(e.name) + " -f null -";
        if (run_quiet(cmd) == 0) return e.name;
    }
    return "";
}
}  // namespace

std::string pick_video_encoder(const Settings& st, int width, int height) {
    if (st.encoder == "cpu" || st.encoder == kCpuEncoder.name) return kCpuEncoder.name;
    if (!st.encoder.empty() && st.encoder != "auto" && st.encoder != "gpu") return st.encoder;
#ifdef __APPLE__
    // On a Mac "auto" is libx264. Apple's hardware encoder is the slower one for what this program writes: measured on
    // an M1 it took 1.5 to 2 times as long (1080p and 4K, the exact and the fast render) and made files three times the
    // size, because drawing the frames is quicker than it encodes them. It is still there to choose by name ("gpu" or
    // "Apple (h264_videotoolbox)" in the Render window). The numbers are in docs/macos.md.
    if (st.encoder != "gpu") return kCpuEncoder.name;
#else
    // Up to 1080p "auto" is libx264 too: measured on Windows (Core Ultra 7, h264_qsv), both take the same time there, and
    // finding out which hardware encoder works costs 0.8 s before the first video. At 4K the hardware one is 10% faster.
    if (st.encoder != "gpu" && (long long)width * height <= 1920LL * 1080) return kCpuEncoder.name;
#endif
    (void)width; (void)height;
    static std::mutex mu;
    static std::map<std::string, std::string> cache;  // ffmpeg path -> hardware encoder ("" = none)
    std::lock_guard<std::mutex> lock(mu);
    auto it = cache.find(st.ffmpeg);
    if (it == cache.end()) it = cache.emplace(st.ffmpeg, probe_hardware_encoder(st.ffmpeg)).first;
    return it->second.empty() ? kCpuEncoder.name : it->second;
}

// ------------------------------------------------------------------ video export
// BGRA -> planar YUV 4:2:0 (BT.601 limited range, what ffmpeg's own conversion produces by
// default). Done here, in the render threads, because ffmpeg converts on a single core and the
// pipe then carries 1.5 instead of 4 bytes per pixel. Width and height must be even.
//
// This is the largest single cost of a 4K render, so the two inner loops are kept in the form that
// MSVC, Clang and GCC all turn into SIMD code (SSE / NEON): one plain loop per output row, each
// writing to its own array, nothing else in the body. Twice as fast as one loop that does both.
static void luma_row(const uint8_t* p, int w, uint8_t* out) {
    for (int x = 0; x < w; ++x)
        out[x] = (uint8_t)(((66 * p[4 * x + 2] + 129 * p[4 * x + 1] + 25 * p[4 * x] + 128) >> 8) + 16);
}

// One row of U and of V from two rows of pixels: the colour is the average of each 2x2 block.
static void chroma_row(const uint8_t* r0, const uint8_t* r1, int half, uint8_t* u, uint8_t* v) {
    for (int x = 0; x < half; ++x) {
        int b = (r0[8 * x] + r0[8 * x + 4] + r1[8 * x] + r1[8 * x + 4] + 2) >> 2;
        int g = (r0[8 * x + 1] + r0[8 * x + 5] + r1[8 * x + 1] + r1[8 * x + 5] + 2) >> 2;
        int r = (r0[8 * x + 2] + r0[8 * x + 6] + r1[8 * x + 2] + r1[8 * x + 6] + 2) >> 2;
        u[x] = (uint8_t)(((-38 * r - 74 * g + 112 * b + 128) >> 8) + 128);
        v[x] = (uint8_t)(((112 * r - 94 * g - 18 * b + 128) >> 8) + 128);
    }
}

static void bgra_to_yuv420(const uint8_t* src, int stride, int w, int h, uint8_t* dst) {
    uint8_t* yp = dst;
    uint8_t* up = dst + (size_t)w * h;
    uint8_t* vp = up + (size_t)(w / 2) * (h / 2);
    for (int y = 0; y < h; y += 2) {
        const uint8_t* r0 = src + (size_t)y * stride;
        const uint8_t* r1 = r0 + stride;
        luma_row(r0, w, yp + (size_t)y * w);
        luma_row(r1, w, yp + (size_t)(y + 1) * w);
        chroma_row(r0, r1, w / 2, up + (size_t)(y / 2) * (w / 2), vp + (size_t)(y / 2) * (w / 2));
    }
}

// Frames are independent (the scene is rebuilt from the project for each time), so they are
// rasterised on all CPU cores and handed to ffmpeg in order.
//
// fast: the timeline is played ONCE, on one thread, which hands a copy of the scene to the other threads for every frame
// (EvalOptions::each_picture). A scene with updaters is otherwise replayed from the start for each of its frames.
static bool export_video_with(const Project& p, const std::string& out, const Settings& st, const std::string& encoder,
                              const std::function<bool(double)>& on_progress, std::string* err, bool fast) {
    EvalInfo info;
    EvalOptions info_opt;
    info_opt.no_traces = true;  // (a TracedPath is evaluated once per frame it has traced: only the times are needed here)
    // The fast render needs the times only to say how far it is: durations are known without playing the timeline (a wait can be
    // one frame off, its updaters are not there yet). The exact one plays it once to know the frames and what they need.
    evaluate(p, fast ? 0 : 1e18, &info, info_opt);
    double total = std::max(info.total, 1.0 / p.fps);
    int frames = std::max(1, (int)std::ceil(total * p.fps));
    // Manim's frames: every step has its own whole number of frames (a play ceil(run_time * fps), a static wait int(duration * fps))
    // and the next one starts on a frame boundary; the times are those of the continuous axis from the start of the step.
    // A wait that shows one picture is drawn once and written as often as it has frames.
    struct Shot { double time; int repeat; };
    std::vector<Shot> shots;
    if (info.step_frames.size() == info.step_start.size()) {
        int counted = 0;
        for (size_t k = 0; k < info.step_frames.size(); ++k) {
            const int n = info.step_frames[k];
            counted += n;
            if (n > 0 && info.step_frozen[k]) shots.push_back({std::min(total, info.step_start[k]), n});
            else for (int j = 0; j < n; ++j) shots.push_back({std::min(total, info.step_start[k] + j / (double)p.fps), 1});
        }
        if (counted) frames = counted;
    }
    if (shots.empty()) {  // no step takes time: one picture
        for (int i = 0; i < frames; ++i) shots.push_back({std::min(total, i / (double)p.fps), 1});
        fast = false;
    } else fast |= info.one_pass;  // a scene with updaters: one evaluation gives the same pictures as one per frame
    auto cam = p.camera();
    int w = cam.pixel_width & ~1, h = cam.pixel_height & ~1;
    cam.pixel_width = w; cam.pixel_height = h;
    if (!fs::path(out).parent_path().empty()) fs::create_directories(fs::path(out).parent_path());
    std::string cmd = shell_quote(st.ffmpeg) + " -y -loglevel error -f rawvideo -pix_fmt yuv420p -s " + std::to_string(w) + "x" +
                      std::to_string(h) + " -r " + std::to_string(p.fps) + " -i - " + encoder_flags(encoder) + " " +
                      shell_quote(out);
    FILE* pipe = open_pipe(cmd, "wb");
    if (!pipe) { if (err) *err = "could not start ffmpeg (" + st.ffmpeg + ")"; return false; }
    std::setvbuf(pipe, nullptr, _IOFBF, 1 << 20);  // large writes: the default pipe buffer is tiny

    int n_threads = st.threads > 0 ? st.threads : (int)std::max(1u, std::thread::hardware_concurrency());
    n_threads = std::min(n_threads, frames);
    const int window = n_threads * 2;  // finished frames waiting for the writer, bounds memory use
    const size_t frame_bytes = (size_t)w * h * 3 / 2;  // YUV 4:2:0

    if (fast) {
        struct Work { int seq; Scene scene; int repeat; LayerPlan layers; };
        LayerPlanner planner;
        LayerStore store;
        struct Stop {};
        std::mutex mu;
        std::condition_variable cv_work, cv_ready, cv_space;
        std::deque<Work> work;
        std::map<int, std::pair<std::vector<uint8_t>, int>> ready;  // seq -> pixels, how many frames show them
        std::vector<std::vector<uint8_t>> spare;
        int produced = 0, next_write = 0;
        bool finished = false, stop = false;
        std::string failure;
        auto fail = [&](const std::string& what) {
            std::lock_guard<std::mutex> l(mu);
            if (failure.empty()) failure = what;
            stop = true;
        };
        std::thread producer([&] {
            try {
                EvalOptions o;
                o.each_picture = [&](double, Scene& s, int repeat, const EvalInfo&) {
                    CameraConfig view = cam;
                    view.view = s.camera;
                    LayerPlan layers = planner.plan(s.mobjects, view);
                    std::unique_lock<std::mutex> l(mu);
                    cv_space.wait(l, [&] { return stop || produced < next_write + window; });
                    if (stop) throw Stop();
                    work.push_back(Work{produced++, std::move(s), repeat, layers});
                    l.unlock();
                    cv_work.notify_one();
                };
                EvalInfo scratch;
                evaluate(p, 1e18, &scratch, o);
            } catch (Stop&) {
            } catch (std::exception& e) { fail(e.what());
            } catch (...) { fail("render stopped"); }
            { std::lock_guard<std::mutex> l(mu); finished = true; }
            cv_work.notify_all();
            cv_ready.notify_all();
        });
        auto worker = [&] {
            try {
                Frame f(w, h);
                for (;;) {
                    std::unique_lock<std::mutex> l(mu);
                    cv_work.wait(l, [&] { return stop || finished || !work.empty(); });
                    if (stop || work.empty()) return;
                    Work job = std::move(work.front());
                    work.pop_front();
                    std::vector<uint8_t> buf;
                    if (!spare.empty()) { buf = std::move(spare.back()); spare.pop_back(); }
                    l.unlock();
                    buf.resize(frame_bytes);
                    CameraConfig view = cam;
                    view.view = job.scene.camera;
                    store.draw(f, job.scene.mobjects, view, job.layers);
                    bgra_to_yuv420(f.data(), f.stride(), w, h, buf.data());
                    l.lock();
                    ready.emplace(job.seq, std::make_pair(std::move(buf), job.repeat));
                    l.unlock();
                    cv_ready.notify_all();
                }
            } catch (std::exception& e) {
                fail(e.what());
                cv_ready.notify_all(); cv_space.notify_all(); cv_work.notify_all();
            } catch (...) {
                fail("render stopped");
                cv_ready.notify_all(); cv_space.notify_all(); cv_work.notify_all();
            }
        };
        std::vector<std::thread> pool;
        for (int k = 0; k < n_threads; ++k) pool.emplace_back(worker);
        int written = 0;
        for (int seq = 0;; ++seq) {
            std::pair<std::vector<uint8_t>, int> item;
            {
                std::unique_lock<std::mutex> l(mu);
                cv_ready.wait(l, [&] { return stop || ready.count(seq) || (finished && seq >= produced); });
                if (stop || !ready.count(seq)) break;
                item = std::move(ready[seq]);
                ready.erase(seq);
            }
            bool ok = true;
            bool cancelled = false;
            for (int k = 0; k < item.second && ok && !cancelled; ++k) {
                ok = fwrite(item.first.data(), 1, frame_bytes, pipe) == frame_bytes;
                ++written;
                cancelled = ok && on_progress && !on_progress(std::min(1.0, written / (double)frames));
            }
            {
                std::lock_guard<std::mutex> l(mu);
                next_write = seq + 1;
                spare.push_back(std::move(item.first));
            }
            cv_space.notify_all();
            if (!ok) { fail("ffmpeg stopped accepting frames (encoder " + encoder + ")"); break; }
            if (cancelled) { fail("cancelled"); break; }
        }
        { std::lock_guard<std::mutex> l(mu); stop = true; }
        cv_space.notify_all(); cv_work.notify_all(); cv_ready.notify_all();
        producer.join();
        for (auto& th : pool) th.join();
        int rc = close_pipe(pipe);
        if (!failure.empty()) { if (err) *err = failure; return false; }
        if (rc != 0) { if (err) *err = "ffmpeg exited with code " + std::to_string(rc) + " (encoder " + encoder + ")"; return false; }
        return true;
    }

    std::mutex mu;
    std::condition_variable cv_ready, cv_space;
    std::map<int, std::vector<uint8_t>> ready;
    std::vector<std::vector<uint8_t>> spare;  // recycled buffers
    int next_write = 0;
    std::atomic<int> next_frame{0};
    bool stop = false;
    std::string worker_error;
    auto worker_failed = [&](const std::string& what) {
        std::lock_guard<std::mutex> l(mu);
        if (worker_error.empty()) worker_error = what;
        stop = true;
        cv_ready.notify_all();
        cv_space.notify_all();
    };
    EvalOptions picture_opt;
    picture_opt.only_picture = true;
    picture_opt.traces = std::make_shared<TraceMemo>();

    auto worker = [&] {
        try {
            Frame f(w, h);
            for (;;) {
                int i = next_frame++;
                if (i >= (int)shots.size()) return;
                std::vector<uint8_t> buf;
                {
                    std::unique_lock<std::mutex> l(mu);
                    cv_space.wait(l, [&] { return stop || i < next_write + window; });
                    if (stop) return;
                    if (!spare.empty()) { buf = std::move(spare.back()); spare.pop_back(); }
                }
                buf.resize(frame_bytes);
                Scene s = evaluate(p, shots[i].time, nullptr, picture_opt);
                CameraConfig view = cam;
                view.view = s.camera;
                render_mobjects(f, s.mobjects, view);
                bgra_to_yuv420(f.data(), f.stride(), w, h, buf.data());
                {
                    std::lock_guard<std::mutex> l(mu);
                    ready.emplace(i, std::move(buf));
                }
                cv_ready.notify_all();
            }
        } catch (std::exception& e) { worker_failed(e.what());
        } catch (...) { worker_failed("render stopped"); }
    };
    std::vector<std::thread> pool;
    for (int k = 0; k < n_threads; ++k) pool.emplace_back(worker);

    std::string failure;
    int written = 0;
    for (int i = 0; i < (int)shots.size() && failure.empty(); ++i) {
        std::vector<uint8_t> buf;
        {
            std::unique_lock<std::mutex> l(mu);
            cv_ready.wait(l, [&] { return stop || ready.count(i); });
            if (!ready.count(i)) { failure = worker_error.empty() ? "render stopped" : worker_error; break; }
            buf = std::move(ready[i]);
            ready.erase(i);
        }
        for (int k = 0; k < shots[i].repeat && failure.empty(); ++k) {
            if (fwrite(buf.data(), 1, frame_bytes, pipe) != frame_bytes) failure = "ffmpeg stopped accepting frames (encoder " + encoder + ")";
            else if (on_progress && !on_progress(++written / (double)frames)) failure = "cancelled";
        }
        {
            std::lock_guard<std::mutex> l(mu);
            next_write = i + 1;
            spare.push_back(std::move(buf));
        }
        cv_space.notify_all();
    }
    {
        std::lock_guard<std::mutex> l(mu);
        stop = true;
    }
    cv_space.notify_all();
    cv_ready.notify_all();
    for (auto& th : pool) th.join();
    int rc = close_pipe(pipe);
    if (!failure.empty()) { if (err) *err = failure; return false; }
    if (rc != 0) { if (err) *err = "ffmpeg exited with code " + std::to_string(rc) + " (encoder " + encoder + ")"; return false; }
    return true;
}

bool export_video(const Project& p, const std::string& out, const Settings& st,
                  const std::function<bool(double)>& on_progress, std::string* err, bool fast) {
    std::string encoder = pick_video_encoder(st, p.camera().pixel_width, p.camera().pixel_height);
    std::string e;
    if (export_video_with(p, out, st, encoder, on_progress, &e, fast)) return true;
    // A hardware encoder picked automatically can still refuse a job (resolution limits, a busy
    // GPU, a driver update). Fall back to the CPU encoder instead of failing the render.
    bool automatic = st.encoder.empty() || st.encoder == "auto" || st.encoder == "gpu";
    if (automatic && e != "cancelled" && encoder != kCpuEncoder.name) {
        if (export_video_with(p, out, st, kCpuEncoder.name, on_progress, &e, fast)) return true;
    }
    if (err) *err = e;
    return false;
}

// ------------------------------------------------------------------ BackgroundJob
BackgroundJob::~BackgroundJob() {
    if (th_.joinable()) th_.join();
}
std::string BackgroundJob::title() const { std::lock_guard<std::mutex> l(mu_); return title_; }
std::string BackgroundJob::log() const { std::lock_guard<std::mutex> l(mu_); return log_; }
void BackgroundJob::append(const std::string& s) {
    std::lock_guard<std::mutex> l(mu_);
    log_ += s;
    if (log_.size() > 200000) log_.erase(0, log_.size() - 150000);
}

bool BackgroundJob::start_fn(const std::string& title, std::function<int(BackgroundJob&)> fn) {
    if (running_) return false;
    if (th_.joinable()) th_.join();
    {
        std::lock_guard<std::mutex> l(mu_);
        title_ = title;
        log_.clear();
    }
    cancel_ = false;
    progress_ = 0;
    running_ = true;
    th_ = std::thread([this, fn] {
        exit_code_ = fn(*this);
        running_ = false;
    });
    return true;
}

bool BackgroundJob::start(const std::string& title, const std::string& command, std::function<void(int)> on_done) {
    return start_fn(title, [command, on_done](BackgroundJob& job) {
        job.append("$ " + command + "\n");
        FILE* pipe = open_pipe(command + " 2>&1", "r");
        if (!pipe) { job.append("failed to start\n"); return -1; }
        char buf[512];
        while (fgets(buf, sizeof buf, pipe)) job.append(buf);
        int rc = close_pipe(pipe);
        job.append(rc == 0 ? "\n[done]\n" : "\n[exit code " + std::to_string(rc) + "]\n");
        if (on_done) on_done(rc);
        return rc;
    });
}

}  // namespace mc
