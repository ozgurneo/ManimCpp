# Changes

What is new in each version of ManimCpp, newest first. The macOS and Windows downloads on the
[Releases](https://github.com/ozgurneo/ManimCpp/releases/latest) page are always the newest ones.

## 0.1.7 (23 December 2026)

- Python finder, Windows: Miniconda / Anaconda installed for all users (`C:\Users\Public\miniconda3`) and its
  environments were not found, nor a Python installed by the new Python install manager or the Microsoft Store, nor one
  installed into a folder of one's own choice. The finder now reads conda's own list of every environment it made
  (on every system) and Windows' list of installed Pythons, and looks in the install manager's, the Store's, uv's and
  the all-users folders.
- Python finder: each line now says which Python it is. Until now a command such as `python` or `py` was listed as
  that word, with no version and no place, and both could be the same Python twice. Every line is one Python, with
  its version and the file it is, and the commands that start it are in the tooltip (`py` is the Python launcher).
  A chosen Python is remembered by its file, so it stays the same when PATH changes.

## 0.1.6 (23 December 2026)

- A script that computes what it draws needs Python with the packages it imports, and a new Mac or PC has neither.
  When that is why a script stays empty, the editor now says so in a window of its own: whether Python itself is
  missing or one of the script's packages, and the command that installs it, with a button to copy it.
- Python is looked for in the places it is usually installed in (Homebrew, python.org, Anaconda / Miniconda, pyenv,
  the system's), and the one that has the script's packages is used. Until now only the command `python3` (`python`
  on Windows) was tried, which a program started from the Finder or the Start menu often does not find, or which is a
  Python without the packages.
- **Python finder** (View > Python finder, or a click on "Python" in the menu bar): every Python and environment found
  (conda environments, pyenv versions, virtual environments in the usual folders and a `.venv` next to the script),
  each with whether it has what the open script needs or what it is missing, and which one is in use. With "Choose
  automatically" (the default) the first one that can run the script is used. A click on a line chooses that Python
  and no other: a script it cannot run then fails and says what is missing, instead of being run with another one.
  "Add a folder to search..." opens the system's folder window for a Python or environments kept somewhere else.
  All of it is remembered.
- When the Python in use lacks something, the finder says the safest way first: the command to run yourself in a
  terminal (with a button to copy it), then "Refresh". For those who prefer it, "Or try installing ... from here"
  does it from the editor: a window says what would be installed, into which environment and where that is, and asks
  to type "yes"; pip's output is shown while it runs, and "Run the script again" follows. Only libraries whose package name is known are filled in (a
  module is not always called what its package is called); for the others the name is asked, not guessed.
- The menu bar says "Python: ready" in green, or in red "Python: not found" / "Python: packages missing", so it can be
  checked before a script fails. The window that opens when a script could not be run has the same finder in it, and
  "Run the script again".
- macOS, built from source and started from a terminal (`build/manimcpp`): nothing could be typed into any field, and
  the program had no Dock icon. (The downloaded application was not affected.)
- The list of details under the code is closed until asked for ("Show all ... details"); it could be thousands of lines.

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
