// manimcpp-editor.exe, Windows only: starts the editor (manimcpp.exe next to it) without a console window.
//
// manimcpp.exe is a console program, because it is also the command line (manimcpp render ..., manimcpp import ...).
// Started from the Start menu or Explorer, Windows opens a console window for it, which then stays behind the editor.
// This program has no console (the "windows" subsystem) and starts manimcpp.exe with CREATE_NO_WINDOW: the editor gets
// a console that has no window, and the programs it starts (Python, ffmpeg, LaTeX) share it, so none of them opens a
// window either. The Start menu entries point here (installer.iss, make_msix.py); the arguments are passed on as they
// are, and so is the working folder.
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <string>

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR args, int) {
    std::wstring self(32768, L'\0');
    self.resize(GetModuleFileNameW(nullptr, &self[0], (DWORD)self.size()));
    std::wstring exe = self.substr(0, self.find_last_of(L"\\/") + 1) + L"manimcpp.exe";
    std::wstring command = L"\"" + exe + L"\"" + (args && *args ? L" " + std::wstring(args) : std::wstring());
    STARTUPINFOW si = {};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi = {};
    if (!CreateProcessW(exe.c_str(), &command[0], nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        std::wstring text = L"ManimCpp could not be started:\n" + exe;
        MessageBoxW(nullptr, text.c_str(), L"ManimCpp", MB_ICONERROR);
        return 1;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return 0;
}
