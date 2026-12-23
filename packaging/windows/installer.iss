; The Windows installer, ManimCpp-Windows-x64-Setup.exe: one file that puts ManimCpp into the Start menu.
; Made by `python packaging/windows/make_zip.py --installer` (Inno Setup's ISCC), from the same folder the .zip holds.
;
; Installs for the user who runs it, without administrator rights: the program goes to
; %LOCALAPPDATA%\Programs\ManimCpp, and it works in Documents\ManimCpp (media/, the editor's settings, a copy of the
; examples), as the macOS application works in ~/ManimCpp. Uninstalling leaves Documents\ManimCpp alone.

#ifndef AppVersion
  #define AppVersion "0.0.0"
#endif
#ifndef Stage
  #define Stage "..\..\dist\ManimCpp"
#endif
#ifndef Out
  #define Out "..\..\dist"
#endif
#ifndef Url
  #define Url "https://github.com/ozgurneo/ManimCpp"
#endif

[Setup]
AppId={{6B0E5F0A-3C0B-4F57-9E55-7D1A4E1C7A21}
AppName=ManimCpp
AppVersion={#AppVersion}
AppPublisher=ManimCpp
AppPublisherURL={#Url}
AppSupportURL={#Url}
DefaultDirName={autopf}\ManimCpp
DefaultGroupName=ManimCpp
DisableProgramGroupPage=yes
PrivilegesRequired=lowest
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
OutputDir={#Out}
OutputBaseFilename=ManimCpp-Windows-x64-Setup
Compression=lzma2/max
SolidCompression=yes
WizardStyle=modern
SetupIconFile=icon.ico
UninstallDisplayIcon={app}\manimcpp.exe
UninstallDisplayName=ManimCpp {#AppVersion}
LicenseFile={#Stage}\LICENSE.txt

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"; Flags: unchecked

[Dirs]
Name: "{userdocs}\ManimCpp"; Flags: uninsneveruninstall

[Files]
Source: "{#Stage}\*"; DestDir: "{app}"; Flags: recursesubdirs ignoreversion
; the examples once more, where the program works: they are the user's from then on (not replaced, not removed)
Source: "{#Stage}\examples\*"; DestDir: "{userdocs}\ManimCpp\examples"; Flags: recursesubdirs onlyifdoesntexist uninsneveruninstall

[Icons]
; manimcpp-editor.exe starts manimcpp.exe without a console window (src/app/launcher_win.cpp)
Name: "{autoprograms}\ManimCpp"; Filename: "{app}\manimcpp-editor.exe"; WorkingDir: "{userdocs}\ManimCpp"
Name: "{autodesktop}\ManimCpp"; Filename: "{app}\manimcpp-editor.exe"; WorkingDir: "{userdocs}\ManimCpp"; Tasks: desktopicon

[Run]
Filename: "{app}\manimcpp-editor.exe"; WorkingDir: "{userdocs}\ManimCpp"; Description: "{cm:LaunchProgram,ManimCpp}"; Flags: nowait postinstall skipifsilent
