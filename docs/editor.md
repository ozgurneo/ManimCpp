# Editor and rendering notes

The editor (`src/app/gui.cpp`, one file, global `g`) and how frames get rendered and exported.
Most features have a `--screenshot` test switch, listed with each. A screenshot ignores the real mouse (no hover); `--size WxH`
sets the window (default 1600x960; the Store screenshots in `packaging/windows/store-screenshots/` are 1920x1080).

## Editor features

- **The menu bar is the title bar (Windows and macOS; `window_own_titlebar` in dialogs.cpp).** On Windows the window keeps its frame style (shadow,
  resizing, snapping) but `WM_NCCALCSIZE` gives the title bar's place to the client area; `menu_bar()` draws the minimize /
  maximize / close buttons at its right end and reports the part of the bar with nothing to click (`window_titlebar_layout`),
  which `WM_NCHITTEST` answers with `HTCAPTION` (not while a menu or dialog is open: the click closes it). GLFW still counts a
  title bar, so `glfwSetWindowSize` / `glfwSetWindowPos` on the decorated window are corrected by `window_titlebar_inset`.
  Off while the window has no caption (mini player, full screen) and on Linux.
  macOS (`dialogs_mac.mm`): the system's title bar is made transparent with the content under it, its three round buttons stay
  at the left and the menus start after them (`window_titlebar_left`; the editor draws no buttons of its own there); how
  the bar moves the window is described in [macos.md](macos.md).

- **Editing in the preview (gui.cpp).** The overlay maps through `g->view_*` (the moving camera frame when there is one). In a
  3D scene it also goes through `g->cam3` (the `Camera3D` of the frame shown): `world_to_screen` projects, `box_rect` outlines the
  projected bounding box (fixed-in-frame mobjects unprojected, fixed-orientation ones moved to their projected centre), picking
  tests those screen rectangles, and a drag moves the object in the camera's plane at its own depth (so z changes too). A drag
  edits what places the object (`drag_mode`: the `position` parameter, the point of its last `move_to`, a trailing `shift`, a Call
  step `shift(...)` before the first play, or the end of an animation); `is_computed` objects (`always_redraw`, updaters) cannot be
  dragged. Right click: before / after outlines of a motion (`compute_motion`), "Edit group" (also double click; `group_edit`,
  `pick` then returns the member), "Edit function" (`function_window`). "Links" (`update_links`, `followers_of`): object ids found
  in parameters, method calls and Call steps; the selected object's followers are outlined green, what it follows purple, and the
  Inspector lists both under "Connections". "Guide": the point / direction parameter under the mouse in the Inspector (or the one
  clicked last; `param_editor` fills `g->guide_*`) is drawn into the preview with what it is measured from (ORIGIN and the scene's
  axes, the other object, a side of the object or of the frame); `--guide owner.parameter` shows it in a screenshot. `--screenshot out.png --select id --time t` shows the overlay without clicking.
- The row of controls under the preview measures itself: when its words do not fit into the panel (the interface font
  of macOS is wider than Windows'), "Keep rendered", "Editor view" and "Labels & links" are drawn as "Keep", "Editor"
  and "Links" (`compact` in `preview_panel`; the ids after `###` stay the same). Where the row fits, nothing changes;
  where not even the short labels fit, the long ones go on two rows (`two_rows`), and `bar_three_rows` leaves room for the slider.
- **Python finder** (`python_finder_*` in gui.cpp; `list_pythons`, `find_python`, `python_candidates` in tasks.cpp).
  `python_finder_tick` runs every frame: it starts a search on a thread whenever the open script, `Settings::python` or
  `Settings::python_folders` changed, and takes the result. `python_finder_state` (looking / ready / packages missing /
  not found) colours the word in the menu bar; `python_finder_ui` is the list, "Add a folder to search..." (the
  system's folder dialog) and the field, used by View > Python finder and by the "This script needs Python" window.
  A click on a line chooses that Python and no other (`Settings::python_auto` false); "Choose automatically" is the
  first that can run the script. For the Python in use that lacks something, the finder first gives the command to run in a
  terminal and "Refresh" (said to be the safest way), then `python_install_ui`: "Or try installing ... from here", a
  question that is confirmed by typing "yes", then `pip install` as a `BackgroundJob` with its output shown. The
  package names come from `pip_names()` in tasks.cpp (module -> package, well-known ones only); a module that is not
  there is asked for, and what the user types is checked by `pip_packages_valid` before it goes into the command.
  `--window python-install` / `python-install-run` with `MANIMCPP_TEST_PYTHON` show the two steps (the second really
  installs: point it at a throwaway environment).
  The choice and the folders are in `manimcpp_gui.ini` (`PythonAuto=`, `Python=`, `PythonFolder=`). `--window python-finder` with
  `--screenshot` shows it (a screenshot waits for the search).
  Each line is one Python, not one name: every candidate is started once and says what it is (`sys.executable`,
  `PythonChoice::exe`) and its version, and a command (`python`, `py`) or a path that turns out to be a Python already
  listed is folded into that line (`also`, named in the tooltip). The line shows the program's file, not the command.
  Where `python_candidates` looks: the configured command; `.venv`-like folders next to the script; the folders the
  user added; on Windows `py`, the registry (PEP 514, `registered_pythons`: python.org's installer, the Microsoft
  Store, the Python install manager, Anaconda), `%LOCALAPPDATA%\Python` (the install manager), `Programs\Python`,
  `Program Files\Python3*`, `C:\Python3*`, the Store's `WindowsApps`, Miniconda / Anaconda in the user's folder,
  `C:\Users\Public`, `ProgramData` and `%LOCALAPPDATA%`, uv's Pythons; on macOS / Linux Homebrew, python.org's
  framework, conda in the usual folders, pyenv, uv, the system's. On every system `~/.conda/environments.txt`, conda's
  own list of every environment it made, wherever that is.
- **Dropping files on the window** (`take_dropped`, GLFW's drop callback, every system): a folder becomes the Explorer's
  folder; a `.py` or `.json` is opened and the Explorer shows the folder it is in. Nothing is copied. `--drop path` with
  `--screenshot` does the same for testing.
- **Explorer (gui.cpp, `explorer_panel`).** File > Open folder (the system dialog, `pick_folder` in `src/app/dialogs.cpp`, which keeps
  `<windows.h>` out of gui.cpp) or a folder on the command line; Ctrl+B / View > Explorer / "Hide" shows and hides the column. It lists
  every folder and file (`list_dir`; hidden ones and `__pycache__` left out): `.py` files with their scene classes (`python_scenes`:
  every class with its own `construct`), `.json` projects, and in grey with its size every other file (`explorer_file`: the data a
  script loads, images, helper scripts), which a double click opens with the system's program (`open_with_system` in dialogs.cpp;
  never a program or a script) and whose right-click menu has "Show in folder" (`show_in_folder`), "Open in VS Code" and "Copy
  path". A click on a scene opens it (`open_project(path, scene)`; `select_python_scene` renames the `construct`
  of the other classes, so the importer reads the chosen one), after asking about unsaved changes. A script with several scenes saves to
  `<script>.<Scene>.json`. The folder and the visibility are kept in `manimcpp_gui.ini` (a settings handler; not read for `--screenshot`).
- **Importing (gui.cpp, `import_start` / `import_tick`).** A script is read on a thread (`import_script`: with Python once
  when it computes, which takes seconds), for Open and for the reload of Follow file alike. Meanwhile the window goes on
  drawing the project it has; the status says "Importing <file> ..." and, after a quarter of a second, a box in the middle
  of the window says so too, with what it is doing, the line of the script it has reached and a bar with the percentage
  (`ImportJob::progress`). `import_script` weighs the parts: reading the script 0-15 %, the Python run 15-85 %, reading what
  Python wrote 85-100 %. The C++ importer reports the furthest line it has run (`ImportProgress` in project.h, a hook in
  `Importer::run`); `tools/flatten_manim.py` traces only the script's own lines while the scenes run (`Progress`,
  `sys.settrace`) and prints `progress: <fraction> <text>` lines, which `import_script` takes out of the log as they come
  (a script with several scenes counts each scene as an equal part). The furthest line is the measure because a scene's
  parts are mostly written in the order they play. One import at a time: what is asked for meanwhile is read next, the last request wins. A
  screenshot reads at once (`import_sync`), `--screenshot out.png script.py --window importing` shows the box (once it is past 20 %), `--window imported` the project once the thread has read it,
  `--window apply` the script put into the code window as text and applied. "Apply to timeline" in the code window takes the same
  way when the text leaves Python code behind: the text goes into a file of its own in the temporary folder and is imported from
  there (`ImportJob::apply`); the folder of the script the project came from is where its own imports are looked for.
  The code window: its text (`Project::to_python`) is written again at every frame only while that is quick (under 4 ms; otherwise
  twice a second), the typo check of a long text waits until the typing pauses, a note is shown up to its first line break or
  300 characters, and the window is kept inside the program's window and under nine tenths of its size (a double click on an
  ImGui window's edge makes it as large as its content).
- **Fresh start (gui.cpp, `fresh_start`; the menu bar when a script is open, File menu, Ctrl+Shift+R).** `clear_import_caches`
  (tasks.cpp) forgets the last Python run (`g_flat`) and deletes `flatten_answers` and `images` of `import_folder` (`manimcpp_import/<script name>` next to the script; and of `media/`, where they were before), then the file is
  read again (`reload_source`). Ctrl+R reads it again with them. The LaTeX cache (`media/Tex`) stays: a formula's file is
  named by its own text.
- **"Keep centered"** (`timeline_panel`, `center_line`, off by default, kept in the .ini): while the scene plays, the red line stays in the middle and the blocks move
  under it; at the beginning and the end of the timeline the blocks stand still and the line moves. A line that is
  in view left of the middle is not jumped to: the blocks wait until it reaches the middle. Not while paused: the scroll is
  then the user's. Test: `--render-cache fast-play --time t`; `fast-play-off` is the same with the switch off; `fast-play-back` goes back a second after centring, so the
  blocks must stay where they are.
- **Calls in a row (gui.cpp, `timeline_panel`).** Two or more `call` steps next to one another (what a script does to its
  objects between two animations, often dozens) are drawn as one narrow block, "12 calls", whose button lays them out to
  its right ("Show") and folds them again ("Hide"); its tooltip lists them. A folded call takes no room (width 0, at the
  end of its block: `x_to_time` steps over it). The open runs are kept by their first step (`open_runs`); a call selected
  elsewhere (the object list) opens its run, and a folded run that holds the selection has a yellow outline.
  `--screenshot out.png p.json --select 10:0` selects step 10 and so opens the run it is in.
- **Follow file (gui.cpp, `watch_tick` / `reload_source` / `locked`).** The file the project was opened from (`g->source_path`) is
  looked at (`last_write_time`) when Windows reports a write in its folder (`watch_folder` in dialogs.cpp: a thread on
  `FindFirstChangeNotification` that wakes the main loop; once a second besides), elsewhere ten times a second; a change counts
  once the time has stayed the same for 0.15 s. The moment it is noticed "Following ..." in the menu bar turns red for a second. With "Follow file"
  on (the item right of Help, File menu, `--follow`, kept in the .ini) it is read again by `reload_source`, which keeps the time, the
  selection and the undo history (a file without a `construct` leaves the project as it is, the menu bar says why), and the editor is
  locked: the Library is disabled, a preview drag does not start, undo / redo are off, and whatever a panel still changes
  (`g->edited`) is taken back at the end of the frame from the last undo snapshot. Off: the menu bar says "file changed on disk",
  Ctrl+R reloads. "Open in VS Code" (File menu, the locked Inspector, right click in the Explorer) runs `code --goto <file>` on a
  thread. `--screenshot out.png --follow` waits (15 s at most) until the file was saved once, then tries an edit, so the picture
  shows both the reload and the lock.
- **Mini player (gui.cpp, `App::player`; F10, "Mini" in the transport bar, View > Mini player, `--player`).** The fullscreen layout
  (only the Preview window, no menu bar) in a small window: the main loop saves the window's place, makes it 640 wide (times the
  display scale) in the lower right corner of its monitor, floating (`GLFW_FLOATING`, the "On top" checkbox), and after every frame
  fits the height to the room the picture has (`player_area`), so the picture is exactly the scene's aspect at any size the user
  drags it to (a drag of the upper or lower edge alone changes the width instead: `fit_w` / `fit_h`). The window has no title bar
  (`GLFW_DECORATED` off) and is exactly the picture: the bar (the buttons, and below them the time slider, as wide as the window)
  lies over its lower edge while the mouse is near (as in full screen; `bar_shown`; `--window player-bar` tests it), a drag on the picture moves the window, a drag on an upper corner (the grips drawn there)
  changes its size with the opposite lower corner fixed (`player_drag` in `preview_panel`), a click without a drag selects the object under
  the mouse (read only: its outline, its name at the top, and with "Links" in the bar what it follows and what follows it;
  the outermost group first, a second click the member), on nothing it takes the selection away or, with none, plays / pauses.
  Neither needs an evaluation: the cache worker keeps, with every frame, the rectangle of every object on the picture
  (`FrameBoxes`, `frame_boxes`; `g->shown_boxes` for the frame shown), so the click is a lookup and the outline (and the links)
  stay on while the video plays. A narrow player leaves out |<, >|, Loop and On top. The playback cache runs by itself: started once (at the
  quality chosen next to Render, so the window's size does not matter), restarted by `cache_sync` after every change (`|| g->player`), and playing waits for missing
  frames instead of pausing (`App::buffering`). The file is followed as with "Follow file", unless the editor has unsaved changes.
  `--screenshot out.png --player` waits for the render. A file that is read again (this one, or "Follow file") shows a small
  "Updating 40 %" in the upper right corner instead of the import box (`import_tick`; `--window updating` tests it).
- **Value trackers window (gui.cpp, `trackers_window`; F7, View > Value trackers).** `trackers_scan` reads the project: per
  `ValueTracker` / `ComplexValueTracker` what changes it (animations that target it, Call steps, text with `.animate` / `.set_value` /
  `.increment_value`) and what reads it (parameters, method calls, animations, code that mention its name; `followers_of` for the
  rest). The curves come from one evaluation of the whole timeline on a thread (`trackers_start`) with `EvalOptions::each_frame`,
  a hook `evaluate` calls at every frame (it makes the evaluation frame by frame; throwing from it cancels). Both are redone 0.4 s
  after the preview was evaluated for an edit (`App::revision`). `--screenshot out.png --window trackers` tests it.

## CPU and GPU

- Rasterising is Cairo on the CPU. There is no GPU rasteriser; the roadmap item is an OpenGL renderer.
- Preview: one Cairo frame per redraw at preview size, uploaded as an OpenGL texture; ImGui draws on the GPU.
- Playback cache (gui.cpp, `PlayCache`; "Render" next to Play): the preview's frames are rendered by background threads (all cores
  but one, starting at the playhead) and kept run-length packed (`pack_frame`; about 0.5 MB a frame at 1080p; the limit `kCacheLimit` is a quarter of the machine's memory, between 1.5 and 12 GB, and the knob says "Full NN%" when it stopped a render).
  Their size is the scene's resolution (`cache_target`), independent of the window; the wheel next to Render sets it (below).
  `render_preview` shows a cached frame
  whenever there is one for the time (`shown_cached`), playing or paused. Paused in the editor it also evaluates the scene
  without drawing it (`preview_scene`; `info_stale` until then), which is all the outlines and the clicks need; not while frames
  are being rendered (a click does it then) and not in the mini player. `--render-cache pause` tests it.
  While the mouse holds a time control (the ruler, the time slider, a tracker's curve: `hold_time`, `scrubbing`) over rendered
  frames, nothing is evaluated: the outlines come from the rectangles kept with the frames, and the scene (and the
  before / after outlines, `compute_motion`) is evaluated once when the button is let go. A frame that is not rendered is
  still evaluated and drawn at every move. A cached picture that is in the texture already (`App::tex_packed`; one buffer
  serves all the frames of a still part) is not unpacked and uploaded again. `cache_sync` runs after every
  redraw caused by an edit: a change to a scene setting or the preview size drops every frame, a change to a step the
  frames from that step on, a change to an object the frames from the first step that mentions it or one of its followers
  (`cache_first_frame`: whatever mentions it in parameters or method calls, and the members of a group; every frame when one
  of them is added at the start or is a camera frame; `MANIMCPP_CACHE_DEBUG=1` prints the decision); a render that was running starts again 0.4 s after the last edit. The timeline draws the
  state under the ruler (green rendered, red not). `--render-cache on|play|edit|move` with `--screenshot` (and `--select id` for `move`) tests it.
  A fast render plays the timeline from the start also after an edit late in it (`evaluate` cannot start in the middle):
  the frames kept from before the edit are passed without layer plan, boxes or a copy of the scene (`cache_fast_player`,
  `put`), and the knob shows the percentage of this pass (`cache_pass_progress`, `PlayJob::reached`: the frames behind the
  player that are there), so it starts at 0 and climbs quickly through the kept part instead of standing at the kept share.
  A click on Render when every frame is there starts nothing and says so (with Fresh start for a script changed on disk).
  `--render-cache fast-edit` renders, edits the step at 80 % and prints the percentage while it renders again;
  `MANIMCPP_LOOP_DEBUG=1` prints the parts of a pass of the window's loop that took longer than 0.3 s.
- Keep rendered (checkbox before `|<`, `PlayCache::keep`, saved as `Keep=` in the ini): the render starts by itself when
  frames are missing and no player runs, and again 0.4 s after an edit (`cache_sync` sets `restart_at` also when the render
  was not running) or 1 s after it was stopped. `--render-cache keep-edit` makes the same edit without starting the render
  by hand and prints the percentage.
- `export_video` (`src/app/tasks.cpp`): frames are rendered on all CPU cores (`Settings::threads`,
  0 = all) and written to ffmpeg in order. `Settings::encoder = "auto"` is libx264 up to 1080p (and at
  every size on macOS); above that it probes ffmpeg for a working hardware H.264 encoder (`h264_nvenc`, `h264_qsv`,
  `h264_amf`, `h264_videotoolbox`) and uses libx264 when there is none; "gpu" probes at every size. If a hardware encode fails, the render is retried with libx264.
  BGRA -> YUV420 conversion happens in the render threads. Measured here (`--fast`, 390 to 660 frames): 1080p takes the same
  time with either (3.1 s), and the probe costs 0.8 s before the first video; 4K 7.3 s with libx264, 6.5 s with the hardware one.
  This machine: Intel Core Ultra 7 258V (8 cores), Intel Arc 140V -> `h264_qsv`.
- Fast render (Render window, File > Fast render (MP4), `manimcpp render ... --fast`): `export_video(..., fast = true)`. One
  thread plays the timeline once and hands a copy of the scene to the render threads for every frame
  (`EvalOptions::each_picture`, [engine.md](engine.md)); the exact render evaluates every frame from the start, which with
  updaters would cost frames² / 2: the exact render therefore plays such a scene once too when that is the same picture
  (`EvalInfo::one_pass`, [engine.md](engine.md); 19 scenes, byte-identical videos: SSOCT_depth_change 59 s -> 5 s, peak_fitting 112 s -> 15 s). The editor writes `<output>_fast.mp4` next to the exact video so that the two can be compared.
  Measured (1080p30, 8 cores): Z_OCT_rainbow 8.5 s -> 2.3 s, SSOCT_depth_change 104 s -> 4.2 s, SSOCT_realistic 28 s -> 3.6 s,
  same picture. Unchanged content is not drawn again ([engine.md](engine.md), "What is not drawn again"); the kept strokes
  also help the exact render (SSOCT_realistic 28 s -> 14.8 s) and the preview (4K60, 781 frames: fast 9 s, exact 67 s).
  What limits the fast preview now (measured with temporary timers; put them back before optimising further): at 1080p the
  one thread that plays the scene (SSOCT_realistic, 391 frames: about 1.1 s, of which the scene's updaters 0.6 s and 0.2 s each
  for the copy of the scene, the layer plan and the object boxes), at 4K the drawing. `pack_frame` was as expensive as the
  drawing at 4K (20 ms a frame) until it read the pixels in place and compared runs eight pixels at a time (4 ms; the same
  words as before).
  `--screenshot out.png --window render` shows the button.
- Render under the preview is one control drawn by hand (an `InvisibleButton` and the draw list): two thumbwheels, the
  scene's resolution (480p, 720p, 1080p, 1440p, 4K, and the scene's own height when it is none of these; the same value as
  Resolution in the Inspector, `set_scene_height`; there is no separate preview quality any more, the cache is rendered at
  the scene's resolution; while a file is followed the choice is `App::follow_height`, put over what the file says at every
  reload and not written anywhere) and Exact or Fast (the mouse wheel over a
  wheel turns it, `SetItemKeyOwner(ImGuiKey_MouseWheelY)`), and a ridged knob that says Render, or Stop and the percentage
  while it runs. A click anywhere on it renders with what the wheels show. One frame in the knob's colour goes around
  the wheels and the knob (blue, green when every frame is rendered), which is what shows that they are one control. Turning a wheel stops the render and drops the frames (
ender_off):
  nothing is rendered until Render is clicked again; after that click the frames follow the edits of the scene as before. The mode wheel chooses how the playback cache is filled (`PlayCache::fast`, kept in the .ini as `Fast=`). Fast: `cache_fast_player` plays the timeline once and queues the pictures, `cache_fast_worker`
  threads draw them. A picture is stored for the cache frames (i / fps) from the one after the last picture up to its own,
  the scene at the end for the rest. Renders that start by themselves (after an edit, the mini player) use the switch too;
  changing it drops the frames and, if a render was asked for before, renders them again. Python Manim is not a third
  position: it writes a video file, not frames the preview can show (it stays in the Render window). Measured: Z_OCT_rainbow 19.8 s -> 5.1 s, SSOCT_depth_zero 88 s -> 7.1 s (with the start of the editor).
  `--render-cache fast` with `--screenshot` tests it.
