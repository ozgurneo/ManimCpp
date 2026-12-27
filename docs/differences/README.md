# Where ManimCpp and Manim differ

ManimCpp draws the same pictures as Manim Community. This page shows where it does not, starting with the largest
differences, and says why.

**The largest differences we found are scenes where Manim does not agree with itself:** it draws them differently each time
it is started.

## The numbers

The comparison draws 648 frames with Manim 0.22.1 and with ManimCpp: objects, animations, cameras and 3D
(measured on a Mac, December 2026).

| | Frames |
|---|---|
| Identical in every byte | 624 |
| No pixel differs by more than 16 of 255 | 15 |
| Random in Manim (1 and 2 below) | 4 |
| Really different, in at most 1.8 % of the drawing (3 below) | 5 |

The percentages on this page are the share of the drawn pixels that differ by more than 16 of 255.

## 1. `ConvexHull3D`: Manim draws another picture each time

![Three runs of the same scene in Manim, and ManimCpp](hull.png)

The same script, three starts of Manim. The large face on the left is light in one and dark in the others. We ran it 24 times:

- Manim drew 23 different pictures. Two of its own runs differ in up to 59 % of the drawing.
- ManimCpp draws the same picture every time. In 3 of the 24 runs Manim's picture was the same as ours, apart from shades too
  close to see. The furthest run is 59 % away from ours, as far as Manim's runs are from each other.

**Why:** Manim keeps the corners and faces of the hull in Python sets (`manim/utils/qhull.py`), ordered by a hash of the
coordinates' bytes. Python changes those hashes at every start, on purpose, as a protection against attacks. So the faces
come out in another order, and some face the other way, which changes how they are lit.

## 2. `TransformMatchingTex` with `transform_mismatches=True`: one of two

![Two runs of the same animation in Manim, and ManimCpp](formula.png)

The middle of an animation from `a + b = c` to `a = c - d`. `+` and `b` have no partner in the new formula, and `-` and `d` have
none in the old one. In one run `+` becomes `-` and `b` becomes `d`; in another they cross over.

- In 24 runs Manim drew one version 13 times and the other 11 times. They differ in 60 % of the drawing.
- ManimCpp always draws the first one, identical to Manim's in every byte.

**Why:** the parts without a partner are collected by walking through a Python set of texts
(`manim/animation/transform_matching_parts.py`), and that order changes at every start too.

## 3. Real differences

These are the same in every run of Manim, so they are ours.

![The shared edge of two faces](edge.png)

- **An edge that two 3D faces share.** When both faces are equally far from the camera, the last digit of a calculation decides
  which is drawn on top, and the edge gets the shade of one or the other. It is one line in this `Polyhedron` (1.8 %), and
  under 0.2 % in a `Torus`, a `Cone` and two mixed 3D scenes.
- **One column of pixels** on the axis of the cylinder in Manim's own example `ExampleCylinder`.
- **Boolean operations** (`Union`, `Difference`...) can list their curves in another order than Manim. That can be seen while one is
  being drawn with `Create`.
- **`Text` without a font** uses the default font of the system, in both programs. The same script therefore looks different on
  another computer, with Manim too.

## Try it yourself

`PYTHONHASHSEED` fixes Python's hashes, so these commands give the pictures above. Without it, every start is a new draw.

```bash
PYTHONHASHSEED=9 manim -s -qh hull.py Hull
PYTHONHASHSEED=7 manim -s -qh hull.py Hull
manimcpp frame hull.py 0 hull_cpp.png

PYTHONHASHSEED=2 manim -qh formula.py Formula     # look at the middle of the video
PYTHONHASHSEED=0 manim -qh formula.py Formula
manimcpp frame formula.py 1 formula_cpp.png
```

In PowerShell, write `$env:PYTHONHASHSEED=9` on a line before the command.

The whole comparison: `python tools/compare_manim.py --exe build/manimcpp`, with a Python that has Manim. If you find a
difference that is not on this page, please [open an issue](https://github.com/ozgurneo/ManimCpp/issues) with the script.
