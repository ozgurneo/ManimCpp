# Changes

What is new in each version of ManimCpp, newest first. The macOS and Windows downloads on the
[Releases](https://github.com/ozgurneo/ManimCpp/releases/latest) page are always the newest ones.

## 0.1.5 (22 December 2026)

- macOS: the application wrote its files (the formula cache, `media/`, its settings) into itself instead of into the
  `ManimCpp` folder in the home folder. Started from the .dmg, or before it was moved to Applications, that failed:
  formulas were missing, and a script that computes with NumPy / SciPy and contains a formula stayed empty with a long
  list of notes.

## 0.1.4 (22 December 2026)

- macOS: scripts that compute what they draw (NumPy / SciPy) now open with the Python that comes with macOS
  (Python 3.9); they stayed empty before.
- When Python cannot run such a script, the reason is the first note instead of the last, and a missing package is
  named with the command that installs it.

## 0.1.3 (22 December 2026)

- Windows: an installer, `ManimCpp-Windows-x64-Setup.exe`: one file to download and start. It needs no administrator
  rights, adds ManimCpp to the Start menu and works in `Documents\ManimCpp`. The `.zip` stays for use without installing.
- Windows: FFmpeg is inside both downloads, so video export works without installing anything else.

## 0.1.2 (22 December 2026)

- Windows: a ready download, `ManimCpp-Windows-x64.zip` (unpack and start `manimcpp.exe`; FFmpeg is not inside).
- Scripts that compute what they draw now open: a fit with NumPy / SciPy, helper functions with defaults, objects made
  in comprehensions over data, updaters that redraw a curve from arrays. Such a script is run once with Python when it
  is opened (Python with the packages the script imports; Manim is not needed). Scripts that worked before are read as
  before, without Python.
- The editor says "Importing ..." while a script is read, and stays usable meanwhile.
- `ax.x_axis.n2p(0)` and other values of a part that is named with a dot are read.
- The Python code window: applying a long script no longer makes the editor slow, and the window stays inside the
  program's window (it could grow larger than the screen, with no edge left to make it smaller).

## 0.1.1 (22 December 2026)

- Drag a Manim script (`.py`), a project (`.json`) or a folder from the Finder or the Windows Explorer onto the window:
  the file is opened and the Explorer shows its folder.
- macOS: "Open folder..." and the Explorer's "Folder..." button use the system's folder window instead of a typed path.
- Warnings and notes can be copied: click a line in the Python code window or a warning in the Inspector, or use
  "Copy all".

## 0.1.0 (22 December 2026)

The first public version.

- The editor and the C++ engine build from one source on Windows, macOS and Linux.
- macOS: a ready application (Apple Silicon, macOS 15 or newer) with FFmpeg inside, as a .dmg. The menu bar takes the
  place of the title bar, as on Windows.
- `render`, `frame`, `info` and `python` on the command line accept a Manim script (`.py`) as well as a project.
- Video export converts colours about twice as fast; the pictures are unchanged.
- The editor starts faster.
- The Render control under the preview has one border around its two wheels and its button.
