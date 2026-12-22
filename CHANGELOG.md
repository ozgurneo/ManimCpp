# Changes

What is new in each version of ManimCpp, newest first. The macOS download on the
[Releases](https://github.com/ozgurneo/ManimCpp/releases/latest) page is always the newest one.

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
