# Microsoft Store listing

The texts for the app's Store listing in Partner Center (Submission > Store listings > English). Copy each part into its
field. Lengths are within the Store's limits.

## Product name

ManimCpp

## Short description (up to 1000 characters; shown at the top on some devices)

Make math animations the Manim way, in an editor: open a Manim script and see it play at once, change it while it plays,
and render it to video.

## Description (up to 10,000 characters)

ManimCpp is an editor for Manim animations, the kind of mathematical animations made popular by explanatory math videos.
It is a rewrite of Manim Community Edition in C++, so scenes play live while you edit them, without waiting for a render.

Open a Manim script (.py) and ManimCpp shows it at once: every object, every animation as a block on a timeline, and a
preview you can scrub and play. Change a colour, a position or the timing of an animation in the editor, and the preview
follows. Or keep writing the script in your code editor: with "Follow file", ManimCpp shows the scene again every time you
save, and the mini player keeps a small preview on top of your other windows.

You can also build scenes without code: choose objects and animations from the library, set their parameters in the
inspector and arrange them on the timeline. Every project can be saved as a ready-to-run Manim Python file.

What is inside:
- A native engine for the classes of Manim: geometry, text, formulas, graphs, coordinate systems, tables, 3D surfaces and
  camera moves, all 45 rate functions and the familiar animations (Create, Write, Transform, FadeIn and many more).
- Frame-for-frame the same drawing as Manim's Cairo renderer, with the same sizes, line widths and timing.
- Fast video export to MP4 on all processor cores, with FFmpeg included.
- Scripts that compute what they draw (with NumPy, SciPy and the like) are run once with your own Python, then played by
  the engine.
- Python Manim stays available: any scene can also be rendered with Manim itself.

Good to know:
- Formulas (MathTex, Tex) need a LaTeX installation, such as MiKTeX or TeX Live.
- Scripts that compute with NumPy or other libraries, and rendering with Python Manim, need Python with those packages.
  ManimCpp finds the Pythons on your computer and can install a missing package for you.
- ManimCpp works in Documents\ManimCpp, where rendered videos and the example scenes are kept.
- Type "manimcpp" in a terminal for the command line (render, import, a single frame).

ManimCpp is free and open source (MIT licence): https://github.com/ozgurneo/ManimCpp
ManimCpp is an independent project. It is not affiliated with, or endorsed by, the Manim Community project or 3Blue1Brown.

## What's new in this version

First version in the Microsoft Store. The changes of every version: https://github.com/ozgurneo/ManimCpp/blob/main/CHANGELOG.md

## Product features (up to 20, each up to 200 characters)

- Opens Manim scripts (.py) and plays them at once, without rendering first
- Edit objects and animations in an inspector and on a timeline; the preview follows every change
- Follow file: the scene is shown again each time you save the script in your code editor
- Mini player: a small preview window that stays on top
- Native engine for Manim's classes: geometry, text, LaTeX formulas, graphs, axes, tables, 3D and camera moves
- Draws like Manim's Cairo renderer, frame for frame
- Fast MP4 export on all processor cores, FFmpeg included
- Saves every project as a ready-to-run Manim Python file
- Command line included: render, import and single frames from a terminal

## Search terms (up to 7)

manim, animation, math, mathematics, video, latex, python

## Copyright and trademark info

© 2026 Ozgur Eroglu. MIT licence. ManimCpp is not affiliated with the Manim Community project or 3Blue1Brown.

## Additional system requirements (optional)

Formulas need LaTeX (MiKTeX or TeX Live). Scripts that compute, and rendering with Python Manim, need Python.

## Privacy policy URL (Submission > Properties)

https://github.com/ozgurneo/ManimCpp/blob/main/PRIVACY.md

## Website and support contact (Submission > Properties)

Website: https://github.com/ozgurneo/ManimCpp
Support contact: https://github.com/ozgurneo/ManimCpp/issues

## Category (Submission > Properties)

Category: Developer tools (or: Education)

## Why the app needs "runFullTrust" (Submission > Submission options > Restricted capabilities)

ManimCpp is a desktop editor (a Win32 program). It starts programs the user has installed: Python (to run the user's
scripts), FFmpeg (to export video) and LaTeX (to typeset formulas), and it reads and writes the user's script, project and
video files in folders the user chooses. This needs the full-trust desktop app model.

## Age rating (Submission > Age ratings)

The questionnaire: the app has no user-generated content shared with others, no chat, no purchases, no location, no
violence, and it does not connect to the internet by itself. Answer "no" to each, which gives the lowest rating.

## Screenshots (Submission > Store listings > Screenshots)

At least one, 1366x768 or larger (16:9 works well). Take them from the editor with a scene open, for example
examples/intro.py playing, and the timeline of a larger script. docs/editor.png (1600x960) can be one.
