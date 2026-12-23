// Everything the editor asks the operating system for directly: the "choose a folder" dialog, the window's title bar and
// full screen, watching a folder, the machine's memory. Kept in a file of its own so that <windows.h> stays out of gui.cpp.
// Every function has a branch for Windows and one for the other systems (macOS, Linux) that either does the same or
// returns "not available", in which case gui.cpp uses its fallback. See "One source, three systems" in CLAUDE.md.
#include <atomic>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <thread>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shobjidl.h>
#include <dwmapi.h>
#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "shell32.lib")
#define GLFW_EXPOSE_NATIVE_WIN32
#endif
#include <GLFW/glfw3.h>
#ifdef _WIN32
#include <GLFW/glfw3native.h>
#else
#include <unistd.h>
#endif

namespace mc {

#ifdef __APPLE__
// dialogs_mac.mm (Objective-C++, compiled on macOS only)
bool mac_own_titlebar(GLFWwindow* window);
void mac_titlebar_restore(GLFWwindow* window);
void mac_titlebar_layout(int height, int x0, int x1);
int mac_titlebar_left(GLFWwindow* window);
void mac_app_menu();
std::string mac_pick_folder(const std::string& start);
#endif

// The application's own menu where the system has one outside the window (macOS: the bar at the top of the screen, with
// Hide, Quit and the Window menu). Call once, after glfwInit. Nothing on Windows and Linux.
void app_menu() {
#ifdef __APPLE__
    mac_app_menu();
#endif
}

// Returns the chosen folder (UTF-8), or "" when the dialog was cancelled or there is no such dialog on this system
// (Linux; Windows and macOS have one).
std::string pick_folder(const std::string& start) {
    std::string out;
#ifdef _WIN32
    auto wide = [](const std::string& s) {
        std::wstring w(MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0), L'\0');
        if (!w.empty()) MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), &w[0], (int)w.size());
        return w;
    };
    HRESULT init = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    IFileOpenDialog* dlg = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg)))) {
        DWORD options = 0;
        dlg->GetOptions(&options);
        dlg->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM);
        dlg->SetTitle(L"Open folder");
        if (!start.empty()) {
            IShellItem* at = nullptr;
            if (SUCCEEDED(SHCreateItemFromParsingName(wide(start).c_str(), nullptr, IID_PPV_ARGS(&at)))) { dlg->SetFolder(at); at->Release(); }
        }
        IShellItem* item = nullptr;
        if (SUCCEEDED(dlg->Show(GetActiveWindow())) && SUCCEEDED(dlg->GetResult(&item))) {
            PWSTR w = nullptr;
            if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &w)) && w) {
                int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
                if (n > 1) { out.resize(n - 1); WideCharToMultiByte(CP_UTF8, 0, w, -1, &out[0], n, nullptr, nullptr); }
                CoTaskMemFree(w);
            }
            item->Release();
        }
        dlg->Release();
    }
    if (SUCCEEDED(init)) CoUninitialize();
#elif defined(__APPLE__)
    out = mac_pick_folder(start);
#else
    (void)start;
#endif
    return out;
}

// Full screen as a window without a frame over the monitor it is on, and back. One change of the window (style, place and
// size together), so nothing in between is ever drawn; no display mode is changed.
// False where there is no such call (the caller then uses GLFW's).
bool window_fullscreen(GLFWwindow* window, bool on) {
#ifdef _WIN32
    static WINDOWPLACEMENT placement = {sizeof(WINDOWPLACEMENT)};
    static LONG_PTR style = 0;
    static RECT rect = {};
    HWND h = window ? glfwGetWin32Window(window) : nullptr;
    if (!h) return false;
    // No window animation for this: restoring a window otherwise slides / zooms it into place.
    BOOL no_transitions = TRUE;
    DwmSetWindowAttribute(h, DWMWA_TRANSITIONS_FORCEDISABLED, &no_transitions, sizeof no_transitions);
    struct Again { HWND h; ~Again() { BOOL off = FALSE; DwmSetWindowAttribute(h, DWMWA_TRANSITIONS_FORCEDISABLED, &off, sizeof off); } } again{h};
    if (on) {
        MONITORINFO mi = {sizeof(MONITORINFO)};
        if (!GetWindowPlacement(h, &placement) || !GetWindowRect(h, &rect) || !GetMonitorInfoW(MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST), &mi)) return false;
        style = GetWindowLongPtrW(h, GWL_STYLE);
        SetWindowLongPtrW(h, GWL_STYLE, style & ~(LONG_PTR)(WS_CAPTION | WS_THICKFRAME | WS_MAXIMIZE));
        // one pixel higher than the monitor: a window of exactly its size is turned into an exclusive full screen by the
        // graphics driver, which blanks the display
        SetWindowPos(h, HWND_TOP, mi.rcMonitor.left, mi.rcMonitor.top, mi.rcMonitor.right - mi.rcMonitor.left,
                     mi.rcMonitor.bottom - mi.rcMonitor.top + 1, SWP_NOOWNERZORDER | SWP_FRAMECHANGED | SWP_NOCOPYBITS);
    } else if (style) {
        // Style, place and size in one step, to where the window was (maximized too: the style says so and the rectangle is
        // the maximized one). SWP_NOCOPYBITS: the system must not keep the full screen picture in the smaller window, which
        // shows as the picture jumping to a corner before the editor is drawn again.
        SetWindowLongPtrW(h, GWL_STYLE, style);
        SetWindowPos(h, nullptr, rect.left, rect.top, rect.right - rect.left, rect.bottom - rect.top,
                     SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_FRAMECHANGED | SWP_NOCOPYBITS);
        SetWindowPlacement(h, &placement);  // nothing moves any more; this gives a maximized window its "restored" place back
    }
    return true;
#else
    (void)window; (void)on;
    return false;
#endif
}

// ---------------------------------------------------------------- noticing that the source file was saved
// The system says when something in the file's folder was written (instead of looking at the file ten times a second): a
// thread waits for that, sets a flag and wakes the main loop. One thread per folder; the one of the folder before ends within
// a second.
#ifdef _WIN32
static std::atomic<int> watch_gen{0};
static std::atomic<bool> watch_hit{false};
static std::string watch_dir;
static bool watch_active = false;
#endif

// Watches `dir` (UTF-8; empty: nothing). Cheap to call every frame with the same folder. False: the caller has to look at the
// file itself (no such call on this system, or the folder cannot be watched).
bool watch_folder(const std::string& dir) {
#ifdef _WIN32
    if (dir == watch_dir) return watch_active;
    watch_dir = dir;
    watch_active = false;
    int gen = ++watch_gen;
    if (dir.empty()) return false;
    std::wstring w((size_t)MultiByteToWideChar(CP_UTF8, 0, dir.c_str(), -1, nullptr, 0), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, dir.c_str(), -1, w.data(), (int)w.size());
    HANDLE h = FindFirstChangeNotificationW(w.c_str(), FALSE, FILE_NOTIFY_CHANGE_LAST_WRITE | FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_SIZE);
    if (h == INVALID_HANDLE_VALUE || !h) return false;
    watch_active = true;
    std::thread([h, gen] {
        for (;;) {
            DWORD r = WaitForSingleObject(h, 1000);
            if (watch_gen.load() != gen) break;
            if (r == WAIT_OBJECT_0) {
                watch_hit = true;
                glfwPostEmptyEvent();
                if (!FindNextChangeNotification(h)) break;
            } else if (r != WAIT_TIMEOUT) break;
        }
        FindCloseChangeNotification(h);
    }).detach();
    return true;
#else
    (void)dir;
    return false;
#endif
}

// True once after something in the watched folder was written.
// The memory the machine has, in bytes (0: not known).
unsigned long long physical_memory() {
#ifdef _WIN32
    MEMORYSTATUSEX m;
    m.dwLength = sizeof m;
    return GlobalMemoryStatusEx(&m) ? m.ullTotalPhys : 0;
#else
    long pages = sysconf(_SC_PHYS_PAGES), size = sysconf(_SC_PAGESIZE);  // macOS and Linux
    return pages > 0 && size > 0 ? (unsigned long long)pages * (unsigned long long)size : 0;
#endif
}

bool watch_poke() {
#ifdef _WIN32
    return watch_hit.exchange(false);
#else
    return false;
#endif
}

// ---------------------------------------------------------------- the menu bar as the title bar
// The window keeps its frame (shadow, resizing, snapping, the maximize animation) but its client area also covers the title
// bar, where the editor draws its menu bar and its own minimize / maximize / close buttons. The empty part of that bar is
// reported as the caption, so dragging, double click and the system menu are the system's own.
// Not while the window has no caption (the mini player, full screen): then everything is as GLFW made it.
// macOS has the same in dialogs_mac.mm, with the system's own three buttons kept at the left of the bar
// (window_titlebar_left) instead of buttons drawn by the editor.
#ifdef _WIN32
static WNDPROC bar_prev = nullptr;
static int bar_h = 0, bar_x0 = 0, bar_x1 = 0;  // client pixels: the bar's height, the part of it that moves the window

static bool bar_on(HWND h) {
    LONG_PTR s = GetWindowLongPtrW(h, GWL_STYLE);
    return (s & WS_CAPTION) == WS_CAPTION && (s & WS_THICKFRAME);
}

static LRESULT CALLBACK bar_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCCALCSIZE && wp && bar_on(h)) {
        auto* p = (NCCALCSIZE_PARAMS*)lp;
        LONG top = p->rgrc[0].top;
        LRESULT r = CallWindowProcW(bar_prev, h, msg, wp, lp);  // the sides and the bottom keep their (invisible) resize border
        UINT dpi = GetDpiForWindow(h);
        // a maximized window reaches over the monitor's edge by its frame, at the top too
        p->rgrc[0].top = top + (IsZoomed(h) ? GetSystemMetricsForDpi(SM_CYSIZEFRAME, dpi) + GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi) : 0);
        return r;
    }
    if (msg == WM_NCHITTEST && bar_on(h)) {
        LRESULT r = CallWindowProcW(bar_prev, h, msg, wp, lp);
        if (r != HTCLIENT) return r;
        POINT pt = {(short)LOWORD(lp), (short)HIWORD(lp)};
        RECT c = {};
        ScreenToClient(h, &pt);
        GetClientRect(h, &c);
        UINT dpi = GetDpiForWindow(h);
        if (!IsZoomed(h) && pt.y < MulDiv(4, dpi, 96)) {  // the upper edge resizes (thin: the menus are right below it)
            int corner = MulDiv(12, dpi, 96);
            return pt.x < corner ? HTTOPLEFT : pt.x >= c.right - corner ? HTTOPRIGHT : HTTOP;
        }
        if (pt.y < bar_h && pt.x >= bar_x0 && pt.x < bar_x1) return HTCAPTION;
        return r;
    }
    return CallWindowProcW(bar_prev, h, msg, wp, lp);
}
#endif

// Call once, right after the window is made. False where the system's title bar stays.
bool window_own_titlebar(GLFWwindow* window) {
#ifdef _WIN32
    HWND h = window ? glfwGetWin32Window(window) : nullptr;
    if (!h || bar_prev) return false;
    bar_prev = (WNDPROC)SetWindowLongPtrW(h, GWLP_WNDPROC, (LONG_PTR)bar_proc);
    if (!bar_prev) return false;
    SetWindowPos(h, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    return true;
#elif defined(__APPLE__)
    return mac_own_titlebar(window);
#else
    (void)window;
    return false;
#endif
}

// The width at the left end of the bar that the system's own window buttons take (macOS: close, minimize, zoom). 0: the
// system draws none there, the editor draws its own at the right end (Windows).
int window_titlebar_left(GLFWwindow* window) {
#ifdef __APPLE__
    return mac_titlebar_left(window);
#else
    (void)window;
    return 0;
#endif
}

// Call after glfwSetWindowAttrib(window, GLFW_DECORATED, GLFW_TRUE): GLFW's frame is the system's plain one again, this
// makes it the one with the own title bar where that has to be done again (macOS; Windows keeps it by itself).
void window_titlebar_restore(GLFWwindow* window) {
#ifdef __APPLE__
    mac_titlebar_restore(window);
#else
    (void)window;
#endif
}

// How much higher the client area is than GLFW thinks (pixels): glfwSetWindowSize(w, h - inset) gives a client area of
// w x h, glfwSetWindowPos(x, y + inset) puts its corner at x, y. 0 without the own title bar.
int window_titlebar_inset(GLFWwindow* window) {
#ifdef _WIN32
    HWND h = window ? glfwGetWin32Window(window) : nullptr;
    if (!h || !bar_prev || !bar_on(h)) return 0;
    RECT r = {};
    AdjustWindowRectExForDpi(&r, (DWORD)GetWindowLongPtrW(h, GWL_STYLE), FALSE, (DWORD)GetWindowLongPtrW(h, GWL_EXSTYLE), GetDpiForWindow(h));
    return -r.top;
#else
    (void)window;
    return 0;
#endif
}

// Every frame: the height of the bar and the part of it (x0..x1) with nothing to click. 0, 0, 0: no part moves the window.
void window_titlebar_layout(int height, int x0, int x1) {
#ifdef _WIN32
    bar_h = height; bar_x0 = x0; bar_x1 = x1;
#elif defined(__APPLE__)
    mac_titlebar_layout(height, x0, x1);
#else
    (void)height; (void)x0; (void)x1;
#endif
}

#ifndef _WIN32
// (sh) 'it'\''s'
static std::string sh_quote(const std::string& s) {
    std::string o = "'";
    for (char c : s) { if (c == '\'') o += "'\\''"; else o += c; }
    return o + "'";
}
static void run_detached(const std::string& cmd) { std::thread([cmd] { (void)std::system((cmd + " >/dev/null 2>&1").c_str()); }).detach(); }
#endif

// A file with the program the system opens it with (a double click in Explorer / the Finder). False when that could not
// be started.
bool open_with_system(const std::string& path) {
#ifdef _WIN32
    std::wstring w = std::filesystem::u8path(path).wstring();
    return (INT_PTR)ShellExecuteW(nullptr, L"open", w.c_str(), nullptr, nullptr, SW_SHOWNORMAL) > 32;
#elif defined(__APPLE__)
    run_detached("open " + sh_quote(path));
    return true;
#else
    run_detached("xdg-open " + sh_quote(path));
    return true;
#endif
}

// The folder of a file in the system's file manager, with the file selected where it can (Linux: only the folder).
bool show_in_folder(const std::string& path) {
#ifdef _WIN32
    std::wstring args = L"/select,\"" + std::filesystem::u8path(path).wstring() + L"\"";
    return (INT_PTR)ShellExecuteW(nullptr, L"open", L"explorer.exe", args.c_str(), nullptr, SW_SHOWNORMAL) > 32;
#elif defined(__APPLE__)
    run_detached("open -R " + sh_quote(path));
    return true;
#else
    run_detached("xdg-open " + sh_quote(std::filesystem::u8path(path).parent_path().u8string()));
    return true;
#endif
}

}  // namespace mc
