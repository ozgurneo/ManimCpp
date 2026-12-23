# Changes

What is new in each version of ManimCpp, newest first. The macOS and Windows downloads on the
[Releases](https://github.com/ozgurneo/ManimCpp/releases/latest) page are always the newest ones.

## 0.1.9 (23 December 2026)

- Windows: a package for the Microsoft Store (`packaging/windows/make_msix.py`, made by the GitHub workflow). Installed from
  the Store, ManimCpp works in Documents\ManimCpp like the installed version, and `manimcpp` can be typed in a terminal.
- Windows: started from the Start menu (installer or Store), the editor no longer opens an empty console window behind
  it. The Start menu entry starts `manimcpp-editor.exe`; `manimcpp.exe` stays the program for the terminal.
- Windows: `manimcpp` typed in a terminal when its folder is on PATH found neither its data nor its Python tool, and
  scripts that compute were then imported without Python.

## 0.1.8 (23 December 2026)

- Scripts that compute big pictures open now. A script that loaded its data from a NumPy file next to it and showed it as
  pictures (`ImageMobject(array)`, an OCT B-scan made of 40 strips, a 3D volume) made the editor close by itself, or
  wait for many minutes. Each computed picture is now kept as a PNG file in `manimcpp_import/<script name>/images`, and the editor keeps
  decoded pictures in memory instead of reading them again for every frame.
- The editor closed by itself while opening a script with an `rf"..."` string whose braces hold a value the script
  computes (a LaTeX formula with `{NFFT}` in it).
- Pictures side by side meet without a thin dark line between them, as in Manim: an upright picture is placed on whole
  pixels, and its edges are no longer faded.
- `self.play(*[FadeOut(m) for m in self.mobjects])` in a script that computes fades out what is on the screen (it did
  nothing). A class of the script built on `VGroup` that keeps its own numbers (`self.xr = (0, 10)`) no longer leaves
  "kept as Python" notes.
- A script that computes and passes a function of several lines to Manim (`UpdateFromAlphaFunc(cover, wipe)`, where
  `wipe` sets a width and then moves the object) opens. Python stopped with "the function wipe has more than one
  statement", and the editor showed the script half converted, with a long list of notes. Plain statements (names
  set once, calls, a last `return`) are now written as one lambda. A picture file the script names through its own
  folder (`Path(__file__).with_name("assets") / "a.png"`) is found also when the project is saved elsewhere.
- A flip-book plays: an `ImageMobject` of the script's own class that shows numbered PNG frames one after another as an
  `UpdateFromAlphaFunc` runs (a volume that grows B-scan by B-scan and then turns) stayed on its first frame. The frames
  are now worked out once in Python, and each frame of the video shows the right one without replaying those before it.
- A scene with an `UpdateFromAlphaFunc` that plays next to other animations no longer makes every later frame slow to
  draw, when its function only changes its own object.
- Timeline: calls in a row (what a script does to its objects between two animations, often dozens) are one narrow
  block, "12 calls", with a Show button that lays them out to its right, which then says Hide. A call block that is open says
  what it does (`text_5.to_edge(...)`).
- Importing a script shows how far it is: what it is doing, the line of the script it has reached (also while Python
  runs it), and a bar with the percentage.
- A script that computes opens again much faster after a small change (here 49 s the first time, 7 s after changing a
  text). The values only the drawing engine can work out (how wide a text is) are remembered in `manimcpp_import/<script name>/flatten_answers`,
  exactly for the script as it was up to that point, so only what comes after a change is asked again. Only the scene
  that is opened is run, not every scene of the script.
- "Fresh start" (in the menu bar when a script is open, File menu, Ctrl+Shift+R) reads the script again from the beginning,
  after deleting what earlier imports kept: the last Python run, the drawing engine's answers and the pictures the script
  computed.
- An `UpdateFromAlphaFunc` whose function calls another function of the script (`lambda m, a: set_lam(m, 1 - a)`, where
  `set_lam` puts one of 51 prepared groups in place) plays; it gave a warning for every frame ("update function: cannot
  read (lambda group, lam: ...)"). Such an animation no longer makes every later frame slow to draw.
- Render (Fast) after a change late in the video: the percentage starts at 0 and climbs quickly through the part that was
  kept, instead of standing at 81 % until the change is reached, and that part is passed faster (here 75 % of the video
  in 1.5 s). A click on Render when every frame is rendered starts nothing and says so; for a script changed on disk,
  Fresh start reads it again.
- "Keep rendered" checkbox next to Render: when ticked, the preview is rendered again by itself after every edit, so the
  video stays complete without clicking Render. The choice is remembered.
- Scripts that compute pictures (flip-books of PNG frames) import about twice as fast: pictures that are already bytes
  are not converted again (8.4 s -> 4.2 s for a 1400-step script after a small edit).
- What importing a script makes is kept in its own folder next to it, `manimcpp_import/<script name>/`: the pictures it
  computed, the remembered answers of the drawing engine, and the project file Save writes. Scripts in the same folder no
  longer share these, and Fresh start clears only the files of the script that is open.
- Explorer: every file of the folder is listed, not only scripts and projects. Data, images and helper scripts are shown
  in grey with their size; a double click opens one with the system's program, and the right-click menu has "Show in
  folder" (the Finder on macOS), "Open in VS Code" and "Copy path".
- Windows: the editor closed by itself a few seconds after it opened when the user's folder has a letter such as "Ö"
  or "ü" in its name (0.1.7). The Python finder asked each Python where it is, and Python answered in the system's
  old code page, which the finder could not read. It now asks for the answer as UTF-8, reads an answer in the old code
  page anyway, and nothing that goes wrong while looking for Python can close the editor any more.
- Windows: the program and the installer have the ManimCpp icon (it was the blank one of a program without an icon),
  and the file's Properties say its version.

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
