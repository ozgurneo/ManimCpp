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
- The same pictures as Manim's Cairo renderer, with the same sizes, line widths and timing. The few known differences are
  listed on the project's page.
- Fast video export to MP4 on all processor cores, with FFmpeg included.
- Many scripts that compute what they draw, also with NumPy, open without Python. Those that use other libraries, such as
  SciPy, are run once with your own Python, then played by the engine.
- Python Manim stays available: any scene can also be rendered with Manim itself.

Good to know:
- Formulas (MathTex, Tex) need a LaTeX installation, such as MiKTeX or TeX Live.
- Scripts that use other libraries, such as SciPy, and rendering with Python Manim, need Python with those packages.
  ManimCpp finds the Pythons on your computer and can install a missing package for you.
- ManimCpp works in Documents\ManimCpp, where rendered videos and the example scenes are kept.
- Type "manimcpp" in a terminal for the command line (render, import, a single frame).

ManimCpp is free and open source (MIT licence): https://github.com/ozgurneo/ManimCpp
ManimCpp is an independent project. It is not affiliated with, or endorsed by, the Manim Community project or 3Blue1Brown.

## What's new in this version

- Compared with Manim 0.22.1 again, all of it: several hundred differences in drawing and timing are gone.
- Many scripts that compute with Python and NumPy open without Python.
- Videos of scenes with updaters render much faster, and scenes with many formulas open faster.
- Manimizer (File > Manimize): turns a script that computes with other libraries into one that needs only Manim.
- "Keep centered" and "Keep rendered" in the editor, and the time slider is back in the mini player.

The changes of every version: https://github.com/ozgurneo/ManimCpp/blob/main/CHANGELOG.md

## Product features (up to 20, each up to 200 characters)

- Opens Manim scripts (.py) and plays them at once, without rendering first
- Edit objects and animations in an inspector and on a timeline; the preview follows every change
- Follow file: the scene is shown again each time you save the script in your code editor
- Mini player: a small preview window that stays on top
- Native engine for Manim's classes: geometry, text, LaTeX formulas, graphs, axes, tables, 3D and camera moves
- Draws like Manim's Cairo renderer, with the same sizes and timing
- Fast MP4 export on all processor cores, FFmpeg included
- Saves every project as a ready-to-run Manim Python file
- Command line included: render, import and single frames from a terminal

## Search terms (up to 7)

manim, animation, math, mathematics, video, latex, python

## Copyright and trademark info

© 2026 Ozgur Eroglu. MIT licence. ManimCpp is not affiliated with the Manim Community project or 3Blue1Brown.

## Additional system requirements (optional)

Formulas need LaTeX (MiKTeX or TeX Live). Scripts that use libraries such as SciPy, and rendering with
Python Manim, need Python.

## Privacy policy URL (Submission > Properties)

https://github.com/ozgurneo/ManimCpp/blob/main/PRIVACY.md

## Website and support contact (Submission > Properties)

Website: https://github.com/ozgurneo/ManimCpp
Support contact: https://github.com/ozgurneo/ManimCpp/issues

## Category (Submission > Properties)

Category: Developer tools (or: Education)

## Why the app needs "runFullTrust" (Submission > Submission options > Restricted capabilities)

The field takes about 500 characters. This text (444) was sent with the first submission:

ManimCpp is a Win32 desktop editor for Manim animations (C++, packaged as MSIX), so it needs full trust. It starts
programs the user has installed: Python to run the user's scripts, FFmpeg (included) to export MP4 video, and LaTeX to
typeset formulas. It reads and writes the user's scripts, projects and videos in folders the user chooses, and offers a
"manimcpp" terminal alias. It collects no data. Source (MIT): github.com/ozgurneo/ManimCpp

## Age rating (Submission > Age ratings)

The questionnaire: the app has no user-generated content shared with others, no chat, no purchases, no location, no
violence, and it does not connect to the internet by itself. Answer "no" to each, which gives the lowest rating.

## Screenshots (Submission > Store listings > Screenshots)

packaging/windows/store-screenshots/ has three, 1920x1080, in this order: 1_area.png (a graph with formulas, a formula
selected), 2_surface.png (a 3D surface, the camera move selected), 3_intro.png (the intro scene, the star's parameters).
`sh make.sh` in that folder makes them again from the Release
build (`--size 1920x1080`; a screenshot ignores the mouse). Suggested captions, up to 200 characters each:

1. Open a Manim script and it plays at once: formulas, graphs and every animation as a block on the timeline.
2. 3D scenes and camera moves, edited in the Inspector while the preview follows.
3. Select an object to change its parameters; the preview shows the change at once.

## Store logos (Submission > Store listings > Store logos)

packaging/windows/store-art/ (made by `python packaging/windows/make_store_art.py` from the application icon):
9:16 poster art `poster-720x1080.png`, 1:1 box art `box-1080x1080.png`, app tile icons `tile-300x300.png`,
`tile-150x150.png`, `tile-71x71.png`. The larger sizes (1440x2160, 2160x2160) are left out; one size of each is enough.
