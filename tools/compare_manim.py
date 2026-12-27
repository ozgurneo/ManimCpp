#!/usr/bin/env python3
"""
compare_manim.py - Render every native C++ class with ManimCpp and with the real
Manim Community Edition and compare the pictures.

For each case it writes  <out>/<case>_manim.png, <out>/<case>_cpp.png and prints
the bounding box of what was drawn (in Manim units) plus the share of pixels that
differ. Use it after porting or changing a class.

    python tools/compare_manim.py --exe build/Release/manimcpp.exe [--out media/compare] [--only Arrow]

Needs a Python with Manim installed (run this script with that Python).
"""
import argparse
import json
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

W, H = 960, 540
UNIT = H / 8.0  # pixels per Manim unit


# --------------------------------------------------------------------------- cases
# (name, objects, animation or None)
#   objects:   list of (id, type, params)  - params use ManimCpp's project names
#   animation: (type, params, [alphas])    - compared at these points of the animation
SVG_FILE = "media/compare/_test.svg"
PNG_FILE = "media/compare/_test.png"
SVG_TEXT = """<svg xmlns="http://www.w3.org/2000/svg" xmlns:xlink="http://www.w3.org/1999/xlink" width="200" height="120" viewBox="0 0 200 120">
<defs><path id="leaf" d="M0 0 C 10 -20 30 -20 40 0 S 30 20 0 0 Z"/></defs>
<rect x="10" y="10" width="60" height="40" fill="#ff0000"/>
<rect x="90" y="10" width="50" height="40" rx="10" fill="none" stroke="#00ff00" stroke-width="3"/>
<circle cx="170" cy="30" r="20" fill="blue" fill-opacity="0.5" stroke="white"/>
<ellipse cx="40" cy="90" rx="30" ry="15" style="fill:#ffff00;stroke:none"/>
<g transform="translate(90 90) rotate(30) scale(1.2)" fill="#ff00ff">
<use xlink:href="#leaf"/>
<line x1="0" y1="-25" x2="40" y2="-25" stroke="#ffffff" stroke-width="2"/>
</g>
<polygon points="150,70 190,70 170,110" fill="#00ffff" stroke="#ffffff" stroke-width="1"/>
<polyline points="140,115 150,100 160,115" fill="none" stroke="#ff8800" stroke-width="2"/>
<path d="M100 60 q 10 -15 20 0 t 20 0 h 5 v 8 H 100 Z" fill="#888888"/>
</svg>
"""


def obj(id_, type_, **params):
    return (id_, type_, params)


SQ = obj("sq", "Square", side_length=2.0, position=[-2, 0.5, 0])
TXT = obj("txt", "Text", text="Manim")
ARROW = obj("arr", "Arrow", start=[-2, -1, 0], end=[2, 1, 0])
CIRC = obj("circ", "Circle", radius=1.2, position=[2, 0, 0])
L1 = obj("l1", "Line", start=[-2, -1, 0], end=[3, 0, 0])
L2 = obj("l2", "Line", start=[-2, -1, 0], end=[1, 2.5, 0])
TRI = obj("tri", "Triangle", position=[0, -2, 0])
BA = obj("ba", "Square", side_length=2.0, position=[-0.5, 0, 0])   # overlapping shapes for the boolean operations
BB = obj("bb", "Circle", radius=1.2, position=[0.6, 0.3, 0])
BC = obj("bc", "Triangle", position=[0.2, -0.9, 0], scale=1.5)
TXT2 = obj("txt2", "Text", text="C++", position=[2, 1, 0])
GRP = obj("g", "VGroup", mobjects=["sq", "circ", "tri"])

def cam(phi=70, theta=-45, **more):
    """A ThreeDScene with this camera orientation (degrees); fixed_in_frame / fixed_orientation: ids."""
    return ("_camera", "_camera", dict(phi=phi, theta=theta, **more))


CAM = cam()
HULL = [[-1.5, -1, -1], [1.5, -1, -1], [0, 1.5, -1], [0, 0, 1.5], [1, 1, 1], [0.1, 0.1, 0]]

THREE_D_CASES = [
    ("Sphere_flat", [obj("m", "Sphere", radius=2.0)]),
    ("Sphere_3d", [CAM, obj("m", "Sphere", radius=2.0)]),
    ("Sphere_res", [cam(60, 30), obj("m", "Sphere", radius=2.5, resolution="(12, 6)", checkerboard_colors="[RED_D, RED_E, YELLOW]", center=[1, 0, 0])]),
    ("Sphere_style", [CAM, obj("m", "Sphere", radius=2.0, fill_opacity=0.6, stroke_color="#FFFF00", stroke_width=2.0, checkerboard_colors="False",
                               fill_color="#FC6255")]),
    ("Dot3D_3d", [CAM, obj("m", "Dot3D", point=[1, 1, 1], radius=0.8, color="#83C167")]),
    ("Dot3D_opacity", [CAM, obj("m", "Dot3D", point=[0, 0, 1], radius=0.5, color="#FC6255", fill_opacity=0.2)]),
    ("Cube_flat", [obj("m", "Cube")]),
    ("Cube_3d", [CAM, obj("m", "Cube", side_length=3.0)]),
    ("Cube_style", [cam(60, -110), obj("m", "Cube", side_length=3.0, fill_color="#FC6255", fill_opacity=0.4, stroke_width=3.0)]),
    ("Prism_3d", [CAM, obj("m", "Prism", dimensions=[4, 2, 1])]),
    ("Cone_3d", [CAM, obj("m", "Cone", base_radius=1.5, height=2.5)]),
    ("Cone_dir", [cam(75, 30), obj("m", "Cone", base_radius=1.0, height=2.0, direction=[1, 1, 0.5], show_base=True, resolution="12")]),
    ("Cylinder_3d", [CAM, obj("m", "Cylinder", radius=1.5, height=3.0)]),
    ("Cylinder_dir", [cam(75, 30), obj("m", "Cylinder", radius=1.0, height=3.0, direction=[1, 0, 1], show_ends=False, resolution="(6, 12)")]),
    ("Line3D_3d", [CAM, obj("m", "Line3D", start=[-2, -2, -1], end=[2, 1, 2], thickness=0.1)]),
    ("Line3D_color", [CAM, obj("m", "Line3D", start=[-2, 0, 0], end=[2, 1, 2], thickness=0.2, color="#FFFF00")]),
    ("Arrow3D_3d", [CAM, obj("m", "Arrow3D", start=[-2, -2, -1], end=[2, 1, 2], thickness=0.05, height=0.6, base_radius=0.25)]),
    ("Arrow3D_color", [cam(60, 20), obj("m", "Arrow3D", start=[0, 0, 0], end=[2, 2, 2], thickness=0.08, height=0.8, base_radius=0.3, color="#FC6255")]),
    ("Torus_3d", [CAM, obj("m", "Torus", major_radius=2.0, minor_radius=0.7)]),
    ("Torus_flat", [obj("m", "Torus", major_radius=2.0, minor_radius=0.7)]),
    ("Surface_3d", [CAM, obj("m", "Surface", func="lambda u, v: np.array([u, v, 0.5 * np.sin(u) * np.cos(v)])", u_range=[-3, 3], v_range=[-3, 3],
                             resolution="16")]),
    ("Surface_saddle", [cam(65, 20), obj("m", "Surface", func="lambda u, v: np.array([u, v, 0.3 * (u**2 - v**2)])", u_range=[-2, 2], v_range=[-2, 2],
                                         resolution="(8, 12)", checkerboard_colors="[GREEN_D, GREEN_E]", fill_opacity=0.8)]),
    ("Tetrahedron_3d", [CAM, obj("m", "Tetrahedron", edge_length=3.0)]),
    ("Octahedron_3d", [CAM, obj("m", "Octahedron", edge_length=2.5)]),
    ("Icosahedron_3d", [CAM, obj("m", "Icosahedron", edge_length=2.0)]),
    ("Dodecahedron_3d", [CAM, obj("m", "Dodecahedron", edge_length=1.5)]),
    ("Dodecahedron_flat", [obj("m", "Dodecahedron", edge_length=1.5)]),
    ("Polyhedron_3d", [CAM, obj("m", "Polyhedron", vertex_coords=[[1, 1, 0], [1, -1, 0], [-1, -1, 0], [-1, 1, 0], [0, 0, 2]],
                                faces_list="[[0, 1, 4], [1, 2, 4], [2, 3, 4], [3, 0, 4], [0, 1, 2, 3]]")]),
    ("ConvexHull3D_3d", [CAM, obj("m", "ConvexHull3D", points=HULL)]),
    ("ThreeDAxes_flat", [obj("m", "ThreeDAxes")]),
    ("ThreeDAxes_3d", [CAM, obj("m", "ThreeDAxes")]),
    ("ThreeDAxes_ranges", [cam(60, 30), obj("m", "ThreeDAxes", x_range=[-3, 3, 1], y_range=[-3, 3, 1], z_range=[-2, 2, 1], x_length=6.0, y_length=6.0,
                                            z_length=4.0)]),
    ("ThreeD_zoom_gamma", [cam(60, 30, gamma=20, zoom=0.6), obj("ax", "ThreeDAxes"), obj("m", "Cube", side_length=2.0)]),
    ("ThreeD_focal", [cam(70, -45, focal_distance=6), obj("m", "Cube", side_length=3.0), obj("s", "Sphere", center=[3, 0, 0])]),
    ("ThreeD_frame_center", [cam(70, -45, frame_center=[1, 1, 0]), obj("ax", "ThreeDAxes"), obj("s", "Sphere", center=[1, 1, 0])]),
    ("ThreeD_mixed", [CAM, obj("ax", "ThreeDAxes"), obj("s", "Sphere", radius=1.5), obj("sq", "Square", side_length=5.0, color="#FFFF00"),
                      obj("l", "Arrow3D", start=[0, 0, 0], end=[3, 0, 2])]),
    ("ThreeD_fixed_in_frame", [cam(70, -45, fixed_in_frame=["t"]), obj("m", "Cube"), obj("t", "Text", text="Fixed", position=[-4, 3, 0])]),
    ("ThreeD_fixed_orientation", [cam(70, -45, fixed_orientation=["t"]), obj("m", "Cube"), obj("t", "Text", text="Label", position=[2, 2, 1])]),
    ("ManimBanner", [obj("m", "ManimBanner")]),
    ("ManimBanner_light", [obj("m", "ManimBanner", dark_theme=False, scale=0.5, position=[2, 1, 0])]),
    ("PointCloudDot", [obj("m", "PointCloudDot")]),
    ("PointCloudDot_style", [obj("m", "PointCloudDot", center=[1, 0.5, 0], radius=1.5, stroke_width=4.0, density=5.0, color="#FC6255")]),
    ("ThreeD_text", [cam(60, -60), obj("t", "Text", text="Tilted"), obj("c", "Circle", radius=2.0)]),
]

MOBJECT_CASES = [
    ("Circle", [obj("m", "Circle")]),
    ("Circle_filled", [obj("m", "Circle", radius=1.5, color="#83C167", fill_opacity=0.5, stroke_width=8)]),
    ("Dot", [obj("m", "Dot", point=[1, 1, 0], radius=0.3)]),
    ("Ellipse", [obj("m", "Ellipse", width=4.0, height=1.5)]),
    ("Arc", [obj("m", "Arc", radius=2.0, start_angle=0.5, angle=2.5)]),
    ("Annulus", [obj("m", "Annulus", inner_radius=1.0, outer_radius=2.0)]),
    ("Sector", [obj("m", "Sector", radius=2.0, start_angle=0.3, angle=1.2)]),
    ("Sector_arc_center", [obj("m", "Sector", radius=1.5, angle=1.2, arc_center=[-1, 0.5, 0])]),
    ("Circle_arc_center", [obj("m", "Circle", radius=0.7, arc_center=[1.5, 1, 0])]),
    ("Arrow_stroke_color", [obj("m", "Arrow", stroke_color="#FC6255")]),
    ("Square", [obj("m", "Square")]),
    ("Rectangle", [obj("m", "Rectangle", width=5.0, height=2.0)]),
    ("RoundedRectangle", [obj("m", "RoundedRectangle", width=5.0, height=3.0, corner_radius=0.8)]),
    ("Triangle", [obj("m", "Triangle")]),
    ("RegularPolygon5", [obj("m", "RegularPolygon", n=5)]),
    ("RegularPolygon6", [obj("m", "RegularPolygon", n=6)]),
    ("Star", [obj("m", "Star")]),
    ("Star7", [obj("m", "Star", n=7, outer_radius=2.0, density=3)]),
    ("Polygon", [obj("m", "Polygon", vertices=[[-2, -1, 0], [2, -1, 0], [1, 1.5, 0], [-1, 2, 0]])]),
    ("Line", [obj("m", "Line", start=[-3, -1, 0], end=[3, 2, 0])]),
    ("Line_buff", [obj("m", "Line", start=[-3, -1, 0], end=[3, 2, 0], buff=0.5)]),
    ("Line_path_arc", [obj("m", "Line", start=[-3, -1, 0], end=[3, 1, 0], path_arc=1.5)]),
    ("DashedLine", [obj("m", "DashedLine", start=[-3, -1, 0], end=[3, 2, 0])]),
    ("DashedLine_long", [obj("m", "DashedLine", start=[-4, 0, 0], end=[4, 0, 0], dash_length=0.4, dashed_ratio=0.3)]),
    ("Arrow", [obj("m", "Arrow")]),
    ("Arrow_long", [obj("m", "Arrow", start=[-4, -2, 0], end=[4, 2, 0])]),
    ("Arrow_short", [obj("m", "Arrow", start=[0, 0, 0], end=[0.6, 0.3, 0], buff=0.0)]),
    ("Arrow_nobuff", [obj("m", "Arrow", start=[-3, 0, 0], end=[3, 0, 0], buff=0.0, tip_length=0.6)]),
    ("DoubleArrow", [obj("m", "DoubleArrow", start=[-3, -1, 0], end=[3, 1, 0])]),
    ("Vector", [obj("m", "Vector", direction=[2, 1.5, 0])]),
    ("ArcBetweenPoints", [obj("m", "ArcBetweenPoints", start=[-2, -1, 0], end=[2, 1, 0])]),
    ("ArcBetweenPoints_big", [obj("m", "ArcBetweenPoints", start=[-2, 0, 0], end=[2, 0, 0], angle=3.0)]),
    ("CurvedArrow", [obj("m", "CurvedArrow", start_point=[-2, -1, 0], end_point=[2, 1, 0])]),
    ("CurvedDoubleArrow", [obj("m", "CurvedDoubleArrow", start_point=[-2, -1, 0], end_point=[2, 1, 0])]),
    ("Text", [obj("m", "Text", text="Hello Manim")]),
    ("Text_big_bold", [obj("m", "Text", text="Bold 96", font_size=96.0, weight="BOLD")]),
    ("Text_italic", [obj("m", "Text", text="italic gy", slant="ITALIC", color="#FFFF00")]),
    ("NumberLine", [obj("m", "NumberLine")]),
    ("NumberLine_range", [obj("m", "NumberLine", x_range=[-3, 3, 1], length=10.0, include_tip=True)]),
    ("Axes", [obj("m", "Axes")]),
    ("Axes_small", [obj("m", "Axes", x_range=[0, 5, 1], y_range=[0, 3, 1], x_length=6.0, y_length=4.0)]),
    ("Axes_notips", [obj("m", "Axes", x_range=[-2, 2, 1], y_range=[-1, 1, 0.5], x_length=8.0, y_length=4.0, tips=False)]),
    ("NumberPlane", [obj("m", "NumberPlane")]),
    ("NumberPlane_small", [obj("m", "NumberPlane", x_range=[-3, 3, 1], y_range=[-2, 2, 1])]),
    ("VGroup", [SQ, CIRC, obj("m", "VGroup", mobjects=["sq", "circ"])]),
    ("VGroup_arrange_in_grid", [SQ, CIRC, TRI, obj("m", "VGroup", mobjects=["sq", "circ", "tri"], _methods=[("arrange_in_grid", {"rows": 2, "cols": 2, "buff": 0.4})])]),
    ("Square_scale_stroke", [obj("m", "Square", stroke_width=20.0, _methods=[("scale", {"scale_factor": 0.5, "scale_stroke": True})])]),
    ("Circle_set_sheen", [obj("m", "Circle", fill_opacity=1.0, _methods=[("set_sheen", {"factor": -0.3, "direction": [1, -1, 0]})])]),
    ("SurroundingRectangle", [TXT, obj("m", "SurroundingRectangle", mobjects=["txt"])]),
    ("SurroundingRectangle_buff", [SQ, obj("m", "SurroundingRectangle", mobjects=["sq"], buff=0.5)]),
    ("BackgroundRectangle", [obj("bg", "Square", side_length=5.0, color="#FC6255", fill_opacity=1.0), TXT,
                             obj("m", "BackgroundRectangle", mobjects=["txt"], buff=0.2)]),
    ("SurroundingRectangle_group", [SQ, CIRC, obj("m", "SurroundingRectangle", mobjects=["sq", "circ"], buff=[0.5, 0.2], corner_radius=0.2)]),
    ("Rectangle_grid", [obj("m", "Rectangle", width=4.0, height=2.0, grid_xstep=1.0, grid_ystep=0.5)]),
    ("Square_round_corners", [obj("m", "Square", _methods=[("round_corners", {"radius": 0.3})])]),
    ("Polygram_expression_vertices", [obj("m", "Polygram", vertex_groups=["[[0, 2, 0], [-np.sqrt(3), -1, 0], [np.sqrt(3), -1, 0]]", "[[-np.sqrt(3), 1, 0], [0, -2, 0], [np.sqrt(3), 1, 0]]"])]),
    ("Underline", [TXT, obj("m", "Underline", mobject="txt")]),
    ("Cross", [SQ, obj("m", "Cross", mobject="sq")]),
    ("Cross_default", [obj("m", "Cross")]),
    # shared style / placement parameters
    ("Style_stroke_fill", [obj("m", "Square", fill_color="#58C4DD", fill_opacity=0.7, stroke_color="#FFFF00",
                               stroke_width=10.0, stroke_opacity=0.6)]),
    ("Post_scale_rotate", [obj("m", "Rectangle", scale=1.5, rotation=0.6, position=[1, -1, 0])]),
    # second batch
    ("NumberLine_asym", [obj("m", "NumberLine", x_range=[0, 5, 1])]),
    ("UnitInterval", [obj("m", "UnitInterval")]),
    ("ComplexPlane", [obj("m", "ComplexPlane")]),
    ("Group", [SQ, CIRC, obj("m", "Group", mobjects=["sq", "circ"])]),
    ("AnnularSector", [obj("m", "AnnularSector", inner_radius=1.0, outer_radius=2.5, angle=2.0, start_angle=0.5)]),
    ("AnnotationDot", [obj("m", "AnnotationDot", point=[1, 1, 0], radius=0.5)]),
    ("CubicBezier", [obj("m", "CubicBezier", start_anchor=[-3, -1, 0], start_handle=[-1, 3, 0], end_handle=[1, -3, 0],
                         end_anchor=[3, 1, 0])]),
    ("ArcPolygon", [obj("m", "ArcPolygon", vertices=[[-2, -1, 0], [2, -1, 0], [0, 2, 0]])]),
    ("ArcPolygon_radius", [obj("m", "ArcPolygon", vertices=[[-2, -1, 0], [2, -1, 0], [0, 2, 0]], radius=3.0, color="#FC6255")]),
    ("RegularPolygram", [obj("m", "RegularPolygram", num_vertices=5, radius=2.0)]),
    ("RegularPolygram6", [obj("m", "RegularPolygram", num_vertices=6, radius=2.0)]),
    ("RegularPolygram7_3", [obj("m", "RegularPolygram", num_vertices=7, density=3, radius=2.0, start_angle=0.3)]),
    ("ConvexHull", [obj("m", "ConvexHull", points=[[-2, -1, 0], [2, -1, 0], [1, 1, 0], [0, 0, 0], [-1, 2, 0], [0.5, -0.5, 0]])]),
    ("Cutout", [obj("big", "Square", side_length=5.0), obj("c1", "Circle", radius=1.0, position=[-1, 0.5, 0]),
                obj("t1", "Triangle", position=[1.2, -1, 0]),
                obj("m", "Cutout", main_shape="big", mobjects=["c1", "t1"], fill_opacity=1.0, color="#58C4DD")]),
    ("ScreenRectangle", [obj("m", "ScreenRectangle")]),
    ("FullScreenRectangle", [obj("m", "FullScreenRectangle", color="#83C167")]),
    ("TangentLine", [CIRC, obj("m", "TangentLine", vmob="circ", alpha=0.3, length=3.0, color="#FFFF00")]),
    ("Elbow", [obj("m", "Elbow", width=1.5, angle=0.5)]),
    ("Angle", [L1, L2, obj("m", "Angle", line1="l1", line2="l2")]),
    ("Angle_other_dot", [L1, L2, obj("m", "Angle", line1="l1", line2="l2", radius=1.2, other_angle=True, dot=True,
                                     dot_color="#FC6255", color="#FFFF00")]),
    ("Angle_quadrant", [L1, L2, obj("m", "Angle", line1="l1", line2="l2", radius=1.0, quadrant=[1, -1])]),
    ("Angle_arrows", [ARROW, obj("a2", "Arrow", start=[-2, -1, 0], end=[2, -2, 0]), obj("m", "Angle", line1="arr", line2="a2", radius=1.5)]),
    ("Angle_elbow", [L1, L2, obj("m", "Angle", line1="l1", line2="l2", elbow=True)]),
    ("RightAngle", [L1, obj("l3", "Line", start=[-2, -1, 0], end=[-3, 2, 0]), obj("m", "RightAngle", line1="l1", line2="l3", length=0.6)]),
    ("Brace", [SQ, obj("m", "Brace", mobject="sq")]),
    ("Brace_left", [SQ, obj("m", "Brace", mobject="sq", direction=[-1, 0, 0], buff=0.4)]),
    ("Brace_diag", [obj("l", "Line", start=[-2, -1, 0], end=[2, 1.5, 0]), obj("m", "Brace", mobject="l", direction=[-1, 1.6, 0])]),
    ("Brace_wide", [obj("r", "Rectangle", width=10.0, height=1.0), obj("m", "Brace", mobject="r", sharpness=1.0, color="#FFFF00")]),
    ("Brace_text", [TXT, obj("m", "Brace", mobject="txt", direction=[0, 1, 0])]),
    ("BraceBetweenPoints", [obj("m", "BraceBetweenPoints", point_1=[-2, -1, 0], point_2=[2, 1, 0])]),
    ("DashedVMobject", [obj("c", "Circle", radius=2.0), obj("m", "DashedVMobject", vmobject="c", position=[0, 0, 0])]),
    ("DashedVMobject_square", [SQ, obj("m", "DashedVMobject", vmobject="sq", num_dashes=20, dashed_ratio=0.7, position=[2, 0, 0])]),
    ("DashedVMobject_offset", [obj("c", "Circle", radius=2.0), obj("m", "DashedVMobject", vmobject="c", num_dashes=9, dash_offset=0.5,
                                                                   equal_lengths=False, position=[0, 0, 0])]),
    ("DashedVMobject_arc", [obj("a", "Arc", radius=2.0, angle=3.0), obj("m", "DashedVMobject", vmobject="a", num_dashes=8, dash_offset=0.3,
                                                                        position=[0, -2, 0])]),
    ("DashedVMobject_arrow", [ARROW, obj("m", "DashedVMobject", vmobject="arr", position=[0, 2, 0])]),
    # LaTeX
    ("MathTex", [obj("m", "MathTex", tex_strings=[r"x^2 + y^2 = z^2"])]),
    ("MathTex_parts", [obj("m", "MathTex", tex_strings=[r"\frac{a}{b}", "=", r"\int_0^1 f(x)\,dx"], font_size=72.0, color="#FFFF00")]),
    ("MathTex_colormap", [obj("m", "MathTex", tex_strings=[r"e^{i\pi} + 1 = 0"], tex_to_color_map='{"e": RED, r"\\pi": "#00FF00"}',
                              font_size=96.0)]),
    ("MathTex_isolate", [obj("m", "MathTex", tex_strings=[r"a x^2 + b x + c"], substrings_to_isolate=["x"], position=[1, 1, 0])]),
    ("MathTex_sqrt", [obj("m", "MathTex", tex_strings=[r"\sqrt{\frac{x+1}{2}} \leq \sum_{k=1}^{n} k"], scale=1.5)]),
    ("Tex", [obj("m", "Tex", tex_strings=[r"Hello \LaTeX"])]),
    ("Tex_parts", [obj("m", "Tex", tex_strings=["One ", "two ", r"$x^2$"], font_size=96.0)]),
    ("SingleStringMathTex", [obj("m", "SingleStringMathTex", tex_string=r"\alpha + \beta", font_size=96.0)]),
    ("Title", [obj("m", "Title", text_parts=["A title"])]),
    ("Title_match", [obj("m", "Title", text_parts=["Another ", "title"], match_underline_width_to_text=True, underline_buff=0.5)]),
    ("BulletedList", [obj("m", "BulletedList", items=["First item", "Second", "The third one"])]),
    ("BulletedList_buff", [obj("m", "BulletedList", items=["a", "b"], buff=1.0, dot_scale_factor=3.0, font_size=72.0)]),
    ("DecimalNumber", [obj("m", "DecimalNumber", number=3.14159)]),
    ("DecimalNumber_neg", [obj("m", "DecimalNumber", number=-1234567.891, num_decimal_places=1, font_size=72.0)]),
    ("DecimalNumber_sign", [obj("m", "DecimalNumber", number=2.5, include_sign=True, show_ellipsis=True, color="#FF0000")]),
    ("DecimalNumber_unit", [obj("m", "DecimalNumber", number=45.0, num_decimal_places=0, unit=r"^\circ", font_size=96.0)]),
    ("DecimalNumber_nocomma", [obj("m", "DecimalNumber", number=-0.001, group_with_commas=False)]),
    ("Integer", [obj("m", "Integer", number=1234)]),
    ("Integer_neg", [obj("m", "Integer", number=-7, font_size=120.0)]),
    ("Variable", [obj("m", "Variable", var=0.5, label="x")]),
    ("Variable_int", [obj("m", "Variable", var=12.0, label=r"\theta", var_type="Integer")]),
    ("BraceLabel", [SQ, obj("m", "BraceLabel", obj="sq", text=r"x^2")]),
    ("BraceLabel_left", [SQ, obj("m", "BraceLabel", obj="sq", text=r"\frac{1}{2}", brace_direction=[-1, 0, 0], buff=0.4)]),
    ("BraceLabel_up", [obj("l", "Line", start=[-3, 0, 0], end=[3, 0, 0]), obj("m", "BraceLabel", obj="l", text="6", brace_direction=[0, 1, 0],
                                                                                  font_size=72.0)]),
    ("BraceText", [SQ, obj("m", "BraceText", obj="sq", text="side")]),
    ("LabeledDot", [obj("m", "LabeledDot", label="A")]),
    ("LabeledDot_radius", [obj("m", "LabeledDot", label="42", radius=0.8, point=[2, 1, 0])]),
    ("Label", [obj("m", "Label", label=r"x + y")]),
    ("LabeledLine", [obj("m", "LabeledLine", label="0.5", start=[-3, -1, 0], end=[3, 2, 0])]),
    ("LabeledLine_pos", [obj("m", "LabeledLine", label="a", label_position=0.8, start=[-3, 0, 0], end=[3, 0, 0])]),
    ("LabeledArrow", [obj("m", "LabeledArrow", label="v", start=[-2, 1, 0], end=[2, -1, 0])]),
    # numbers on axes
    ("NumberLine_numbers", [obj("m", "NumberLine", x_range=[-5, 5, 1], include_numbers=True)]),
    ("NumberLine_numbers_tip", [obj("m", "NumberLine", x_range=[0, 4, 0.5], length=10.0, include_numbers=True, include_tip=True, font_size=24.0,
                                    label_direction=[0, 1, 0])]),
    ("NumberLine_include", [obj("m", "NumberLine", x_range=[-3, 3, 1], length=8.0, numbers_to_include=[-2, 0, 2.5], line_to_number_buff=0.5)]),
    ("NumberLine_log", [obj("m", "NumberLine", x_range=[0, 4, 1], length=8.0, include_numbers=True, scaling="LogBase(base=2)")]),
    ("NumberLine_rotation", [obj("m", "NumberLine", x_range=[-3, 3, 1], length=6.0, include_numbers=True, rotation=1.5707963267948966)]),
    ("NumberLine_exclude", [obj("m", "NumberLine", x_range=[-10, 10, 2], length=12.0, include_numbers=True, numbers_to_exclude=[0, 4])]),
    ("Axes_numbers", [obj("m", "Axes", x_range=[-3, 3, 1], y_range=[-2, 2, 1], x_length=8.0, y_length=5.0, axis_config='{"include_numbers": True}')]),
    ("Axes_numbers_xy", [obj("m", "Axes", x_range=[0, 10, 2], y_range=[0, 1, 0.25], x_length=9.0, y_length=5.0, tips=False,
                             axis_config='{"font_size": 24, "color": BLUE}', x_axis_config='{"include_numbers": True}',
                             y_axis_config='{"numbers_to_include": [0.5, 1]}')]),
    # paragraphs, matrices, tables
    ("Paragraph", [obj("m", "Paragraph", text=["First line", "the second one", "3"])]),
    ("Paragraph_center", [obj("m", "Paragraph", text=["Centred", "lines of text"], alignment="center", font_size=72.0, color="#FFFF00")]),
    ("Paragraph_right", [obj("m", "Paragraph", text=["a", "right aligned", "paragraph here"], alignment="right")]),
    ("Code", [obj("m", "Code", code_string="def square(x):\n    # comment\n    return x ** 2\n\nprint(square(3), 'done')", language="python")]),
    ("Code_window", [obj("m", "Code", code_string="#include <vector>\nint main() {\n\tstd::vector<int> v{1, 2};\n\treturn 0;\n}", language="cpp",
                         formatter_style="monokai", background="window", add_line_numbers=False)]),
    ("Matrix", [obj("m", "Matrix", matrix="[[1, 2], [3, 4]]")]),
    ("Matrix_tex", [obj("m", "Matrix", matrix=r'[[r"\pi", 0, "x^2"], [-1, r"\frac{1}{2}", 3]]', left_bracket="(", right_bracket=")", h_buff=1.6)]),
    ("Matrix_column", [obj("m", "Matrix", matrix="[[1], [2], [3], [4]]", v_buff=1.0, bracket_h_buff=0.5, color="#58C4DD")]),
    ("DecimalMatrix", [obj("m", "DecimalMatrix", matrix="[[3.456, 2.122], [33.2244, 12.33]]", h_buff=2.0)]),
    ("IntegerMatrix", [obj("m", "IntegerMatrix", matrix="[[26, 3], [-5, 0]]", stretch_brackets=False)]),
    ("MobjectMatrix", [SQ, CIRC, TRI, TXT, obj("m", "MobjectMatrix", matrix="[[sq, circ], [tri, txt]]", v_buff=3.0, h_buff=3.5)]),
    ("Table", [obj("m", "Table", table='[["First", "Second"], ["Third", "Fourth"]]')]),
    ("Table_labels", [obj("r1", "Text", text="R1"), obj("r2", "Text", text="R2"), obj("c1", "Text", text="C1"), obj("c2", "Text", text="C2"),
                      obj("m", "Table", table='[["a", "bb"], ["ccc", "d"]]', row_labels=["r1", "r2"], col_labels=["c1", "c2"],
                          include_outer_lines=True)]),
    ("Table_topleft", [obj("r1", "Text", text="R1"), obj("r2", "Text", text="R2"), obj("c1", "Text", text="C1"), obj("c2", "Text", text="C2"),
                       obj("tl", "Star"), obj("m", "Table", table='[["a", "bb"], ["ccc", "d"]]', row_labels=["r1", "r2"],
                                              col_labels=["c1", "c2"], top_left_entry="tl", v_buff=0.4, h_buff=0.6)]),
    ("MathTable", [obj("m", "MathTable", table=r'[["+", 0, 5], [0, 0, 5], [5, 5, r"x^2"]]', include_inner_lines=False, include_outer_lines=True)]),
    ("IntegerTable", [obj("m", "IntegerTable", table="[[0, 30, 45], [100, 2, -7]]", scale=0.8)]),
    ("DecimalTable", [obj("m", "DecimalTable", table="[[-2.0, 0.5], [3.14159, 100.0]]")]),
    ("MobjectTable", [SQ, CIRC, TRI, TXT, obj("m", "MobjectTable", table="[[sq, circ], [tri, txt]]")]),
    # graphing.h
    ("PolarPlane", [obj("m", "PolarPlane")]),
    ("PolarPlane_size", [obj("m", "PolarPlane", radius_max=3.0, size=6.0, radius_step=0.5, azimuth_step=12.0, faded_line_ratio=2,
                             azimuth_offset=0.3)]),
    ("PolarPlane_coords", [obj("m", "PolarPlane", radius_max=3.0, _methods=[("add_coordinates", {})])]),
    ("PolarPlane_degrees", [obj("m", "PolarPlane", radius_max=3.0, azimuth_units="degrees", azimuth_step=12.0, azimuth_direction="CW",
                                _methods=[("add_coordinates", {})])]),
    ("PolarPlane_tau", [obj("m", "PolarPlane", radius_max=2.0, size=5.0, azimuth_units="TAU radians", azimuth_compact_fraction=False,
                            azimuth_label_font_size=30.0, _methods=[("add_coordinates", {})])]),
    ("BarChart", [obj("m", "BarChart", values=[3, 5, 2, 4])]),
    ("BarChart_names", [obj("m", "BarChart", values=[-5, 40, -10, 20, -3], bar_names=["one", "two", "three", "four", "five"],
                            y_range=[-20, 50, 10], y_length=6.0, x_length=10.0)]),
    ("BarChart_colors", [obj("m", "BarChart", values=[0.2, 0.5, 0.3], bar_colors="[RED, BLUE]", bar_width=0.9, bar_fill_opacity=1.0,
                             bar_stroke_width=0.0, scale=0.8)]),
    ("SampleSpace", [obj("m", "SampleSpace")]),
    ("SampleSpace_div", [obj("m", "SampleSpace", width=5.0, height=4.0, _methods=[("divide_horizontally", {"p_list": [0.3]}),])]),
    ("SampleSpace_vdiv", [obj("m", "SampleSpace", _methods=[("divide_vertically", {"p_list": [0.2, 0.5]}),])]),
    ("ArrowVectorField", [obj("m", "ArrowVectorField", func="lambda pos: np.array([-pos[1], pos[0], 0]) / 2")]),
    ("ArrowVectorField_range", [obj("m", "ArrowVectorField", func="lambda pos: np.sin(pos[0] / 2) * UR + np.cos(pos[1] / 2) * LEFT",
                                    x_range=[-7, 7, 1], y_range=[-3, 3, 1], length_func="lambda x: x / 2",
                                    min_color_scheme_value=0.5, max_color_scheme_value=1.5, colors="[RED, YELLOW, BLUE]")]),
    ("ArrowVectorField_color", [obj("m", "ArrowVectorField", func="lambda pos: pos - LEFT * 2", color="#83C167", opacity=0.6,
                                    x_range=[-4, 4], y_range=[-2, 2])]),
    ("ArrowVectorField_z", [obj("m", "ArrowVectorField", func="lambda pos: np.array([-pos[1], pos[0], pos[2]]) / 2", x_range=[-3, 3, 1],
                                y_range=[-2, 2, 1], z_range=[-1, 1, 1], vector_config='{"stroke_width": 2}')]),
    ("ImageMobject_array", [obj("m", "ImageMobject", filename_or_array=[[0, 100, 30, 200], [255, 0, 5, 33]])]),
    ("StreamLines", [obj("m", "StreamLines", func="lambda pos: np.sin(pos[0] / 2) * UR + np.cos(pos[1] / 2) * LEFT", color="#FFFFFF")]),
    ("StreamLines_field", [obj("m", "StreamLines", func="lambda pos: np.array([-pos[1], pos[0], 0]) / 3", x_range=[-5, 5, 1],
                               y_range=[-3, 3, 1], stroke_width=3.0, virtual_time=2.0, max_anchors_per_line=30, padding=1.0)]),
    ("StreamLines_params", [obj("m", "StreamLines", func="lambda pos: np.array([-pos[1], pos[0], 0]) / 3", x_range=[-5, 5, 1],
                                y_range=[-3, 3, 1], stroke_width=3.0, virtual_time=2.0, max_anchors_per_line=30, padding=1.0, color="#FFFF00")]),
    ("ImplicitFunction", [obj("m", "ImplicitFunction", func="lambda x, y: x**2 + y**2 - 4")]),
    ("ImplicitFunction_curve", [obj("m", "ImplicitFunction", func="lambda x, y: x * y**2 - x**2 * y - 2", color="#FFFF00")]),
    ("ImplicitFunction_range", [obj("m", "ImplicitFunction", func="lambda x, y: np.sin(x * 2) - np.cos(y * 2) * y", x_range=[-4, 4],
                                    y_range=[-3, 3], min_depth=4, max_quads=800, use_smoothing=False)]),
    ("MarkupText", [obj("m", "MarkupText", text='<b>Bold</b>, <i>italic</i> and <span foreground="#58C4DD">blue</span>')]),
    ("MarkupText_deco", [obj("m", "MarkupText", text='H<sub>2</sub>O is <u>under</u> and <s>struck</s> x<sup>2</sup> <big>big</big> <tt>mono</tt>',
                             font_size=60.0, color="#FFFF00")]),
    ("MarkupText_gradient", [obj("m", "MarkupText", text='plain <gradient from="RED" to="BLUE">gradient here</gradient> &amp; after', font_size=40.0)]),
    ("MarkupText_all", [obj("m", "MarkupText", text="All of it in a gradient", gradient="[GREEN, YELLOW, RED]", weight="BOLD")]),
    ("MarkupText_lines", [obj("m", "MarkupText", text="first line\nsecond <b>line</b>", font_size=36.0)]),
    ("MarkupText_wrap", [obj("m", "MarkupText", text="This sentence is long enough that Pango has to wrap it into a second line, which Manim does at 500 points.",
                             font_size=30.0, justify=True)]),
    ("MarkupText_wrap2", [obj("m", "MarkupText", text="This sentence is long enough that Pango has to wrap it into a second line, which Manim does at 500 points. "
                              "It goes on <i>and on</i> so that there really are several lines to justify.", font_size=60.0, justify=True, scale=0.5)]),
    ("Graph", [obj("m", "Graph", vertices="[1, 2, 3, 4, 5]", edges="[(1, 2), (2, 3), (3, 4), (4, 5), (5, 1), (1, 3)]", layout='"circular"')]),
    ("Graph_planar", [obj("m", "Graph", vertices="[1, 2, 3, 4, 5, 6, 7, 8, 9]", edges="[(1, 2), (2, 3), (4, 5), (5, 6), (7, 8), (8, 9), (1, 4), (4, 7), (2, 5), (5, 8), (3, 6), (6, 9)]", layout='"planar"')]),
    ("Graph_labels", [obj("m", "Graph", vertices="[1, 2, 3, 4]", edges="[(1, 2), (2, 3), (3, 4)]", labels=True, layout='"shell"', layout_scale=3.0)]),
    ("Graph_dict", [obj("m", "Graph", vertices='["a", "b", "c"]', edges='[("a", "b"), ("b", "c")]', labels=True,
                        layout='{"a": [-2, 0, 0], "b": [0, 1.5, 0], "c": [2.5, -1, 0]}')]),
    ("DiGraph", [obj("m", "DiGraph", vertices="[1, 2, 3, 4]", edges="[(1, 2), (2, 3), (3, 4), (4, 1), (1, 3)]", layout='"circular"', layout_scale=3.0)]),
    ("DiGraph_labels", [obj("m", "DiGraph", vertices="[1, 2, 3]", edges="[(1, 2), (2, 3), (3, 1)]", labels=True, layout='"circular"', layout_scale=2.5)]),
    ("LabeledPolygram", [obj("m", "LabeledPolygram", vertex_groups=["[[-3, -2, 0], [3, -2, 0], [3, 2, 0], [1, 2, 0], [1, 0, 0], [-3, 0, 0]]"],
                             label="A", color="#58C4DD")]),
    ("LabeledPolygram_hole", [obj("m", "LabeledPolygram", vertex_groups=["[[-4, -3, 0], [4, -3, 0], [4, 3, 0], [-4, 3, 0]]",
                                                                           "[[-1, -1, 0], [-1, 2, 0], [3, 2, 0], [3, -1, 0]]"],
                                  label="hole", precision=0.05, fill_opacity=0.3)]),
    ("Union", [BA, BB, obj("m", "Union", vmobjects=["ba", "bb"], fill_opacity=0.5, color="#83C167")]),
    ("Intersection", [BA, BB, obj("m", "Intersection", vmobjects=["ba", "bb"], fill_opacity=0.5, color="#83C167")]),
    ("Difference", [BA, BB, obj("m", "Difference", subject="ba", clip="bb", fill_opacity=0.5, color="#83C167")]),
    ("Exclusion", [BA, BB, obj("m", "Exclusion", subject="ba", clip="bb", fill_opacity=0.5, color="#83C167")]),
    ("Union_three", [BA, BB, BC, obj("m", "Union", vmobjects=["ba", "bb", "bc"], fill_opacity=0.5, color="#FC6255")]),
    ("Intersection_three", [BA, BB, BC, obj("m", "Intersection", vmobjects=["ba", "bb", "bc"], fill_opacity=0.5, color="#FC6255")]),
    ("Difference_text", [BA, obj("t", "Text", text="Cut", font_size=96.0, position=[-0.5, 0.8, 0]),
                         obj("m", "Difference", subject="ba", clip="t", fill_opacity=0.8, color="#58C4DD")]),
    ("VDict", [SQ, CIRC, obj("m", "VDict", mapping_or_iterable='{"a": sq, "b": circ}', position=[1, 1, 0])]),
    ("VDict_keys", [SQ, CIRC, obj("m", "VDict", mapping_or_iterable='[("a", sq), ("b", circ)]', show_keys=True)]),
    # lambdas
    ("FunctionGraph", [obj("m", "FunctionGraph", function="lambda x: np.sin(x)")]),
    ("FunctionGraph_range", [obj("m", "FunctionGraph", function="lambda x: x**2 / 4 - 2 if x < 2 else -1 + 0.5 * np.cos(4 * x)",
                                 x_range=[-4, 5, 0.05], color="#FF0000")]),
    ("FunctionGraph_disc", [obj("m", "FunctionGraph", function="lambda x: 1 / x", x_range=[-4, 4, 0.1], discontinuities=[0.0], dt=0.25)]),
    ("FunctionGraph_jagged", [obj("m", "FunctionGraph", function="lambda x: abs(x % 2 - 1) * 2", x_range=[-5, 5, 0.25], use_smoothing=False)]),
    ("ParametricFunction", [obj("m", "ParametricFunction", function="lambda t: np.array([2 * np.cos(t), 2 * np.sin(t), 0])",
                                t_range=[0, 6.283185307179586])]),
    ("ParametricFunction_liss", [obj("m", "ParametricFunction", function="lambda t: (3 * np.sin(3 * t), 2 * np.sin(2 * t + PI / 4), 0)",
                                     t_range=[0, 6.283185307179586, 0.05], color="#58C4DD", stroke_width=8.0)]),
    ("ParametricFunction_spiral", [obj("m", "ParametricFunction", function="lambda t: t / 4 * np.cos(t) * RIGHT + t / 4 * np.sin(t) * UP",
                                       t_range=[0, 12, 0.2], scale=1.2)]),
    # tips and helpers
    ("Arrow_circle_tip", [obj("m", "Arrow", start=[-2, -1, 0], end=[2, 1, 0], tip_shape="ArrowCircleFilledTip")]),
    ("Arrow_square_tip", [obj("m", "Arrow", start=[-2, 0, 0], end=[2, 0, 0], tip_shape="ArrowSquareTip", color="#FFFF00")]),
    ("Arrow_stealth_tip", [obj("m", "Arrow", start=[-3, 1, 0], end=[1, -2, 0], tip_shape="StealthTip", stroke_width=3.0)]),
    ("Arrow_triangle_tip", [obj("m", "Arrow", start=[0, -2, 0], end=[0, 2, 0], tip_shape="ArrowTriangleTip")]),
    ("Arrow_circle_open_tip", [obj("m", "Arrow", start=[2, 2, 0], end=[-2, -1, 0], tip_shape="ArrowCircleTip", buff=0.0)]),
    ("DoubleArrow_tips", [obj("m", "DoubleArrow", start=[-3, 0, 0], end=[3, 1, 0], tip_shape="ArrowSquareFilledTip",
                              tip_shape_start="ArrowCircleTip")]),
    ("ArrowTriangleTip", [obj("m", "ArrowTriangleTip", length=1.0, width=2.0)]),
    ("ArrowTriangleFilledTip", [obj("m", "ArrowTriangleFilledTip", scale=4.0, color="#FF0000")]),
    ("ArrowCircleTip", [obj("m", "ArrowCircleTip", length=2.0)]),
    ("ArrowSquareFilledTip", [obj("m", "ArrowSquareFilledTip", length=1.5, position=[1, 1, 0])]),
    ("StealthTip", [obj("m", "StealthTip", length=3.0)]),
    ("ArcBrace", [obj("a", "Arc", radius=2.0, start_angle=0.5, angle=2.0), obj("m", "ArcBrace", arc="a")]),
    ("ArcBrace_small", [obj("a", "Arc", radius=0.5, start_angle=-1.0, angle=2.0), obj("m", "ArcBrace", arc="a")]),
    ("ArcBrace_left", [obj("a", "Arc", radius=3.0, start_angle=1.0, angle=1.5), obj("m", "ArcBrace", arc="a", direction=[-1, 0, 0])]),
    ("TangentialArc", [L1, L2, obj("m", "TangentialArc", line1="l1", line2="l2", radius=0.8)]),
    ("TangentialArc_corner", [L1, L2, obj("m", "TangentialArc", line1="l1", line2="l2", radius=0.5, corner=[-1, 1], color="#FFFF00")]),
    ("ArcPolygonFromArcs", [obj("a1", "ArcBetweenPoints", start=[-2, 0, 0], end=[2, 0, 0], angle=1.0),
                            obj("a2", "ArcBetweenPoints", start=[2, 0, 0], end=[0, 2, 0], angle=1.0),
                            obj("a3", "ArcBetweenPoints", start=[0.5, 2.5, 0], end=[-2, 0, 0], angle=-1.0),
                            obj("m", "ArcPolygonFromArcs", arcs=["a1", "a2", "a3"], fill_opacity=0.5, color="#83C167")]),
    ("Polygram", [obj("m", "Polygram", vertex_groups=["[[-2, -1, 0], [0, -1, 0], [-1, 1, 0]]", "[[1, 0, 0], [3, 0, 0], [3, 2, 0], [1, 2, 0]]"],
                      fill_opacity=0.5)]),
    ("CurvesAsSubmobjects", [obj("c", "Circle", radius=2.0, fill_opacity=0.3), obj("m", "CurvesAsSubmobjects", vmobject="c",
                                                                                   position=[1, 0, 0])]),
    ("ImageMobject", [obj("m", "ImageMobject", filename_or_array=PNG_FILE)]),
    ("ImageMobject_scaled", [obj("m", "ImageMobject", filename_or_array=PNG_FILE, scale_to_resolution=540.0, invert=True, position=[2, 1, 0],
                                 _methods=[("set_opacity", {"opacity": 0.6})])]),
    ("ImageMobject_rotated", [SQ, obj("m", "ImageMobject", filename_or_array=PNG_FILE, scale=3.0, rotation=0.5, position=[-1, 0, 0])]),
    ("SVGMobject", [obj("m", "SVGMobject", file_name=SVG_FILE)]),
    ("SVGMobject_width", [obj("m", "SVGMobject", file_name=SVG_FILE, width=6.0, position=[0, 1, 0])]),
    ("SVGMobject_color", [obj("m", "SVGMobject", file_name=SVG_FILE, height=5.0, color="#FFFF00", stroke_width=2.0)]),
    ("SVGMobject_style", [obj("m", "SVGMobject", file_name=SVG_FILE, height=4.0, fill_color="#83C167", stroke_color="#FC6255", stroke_width=3.0,
                              fill_opacity=0.5)]),
]

A3 = [0.25, 0.5, 0.75]
ANIMATION_CASES = [
    ("Create", [SQ], ("Create", dict(mobject="sq"), A3)),
    ("Create_text", [TXT], ("Create", dict(mobject="txt"), A3)),
    ("Uncreate", [SQ], ("Uncreate", dict(mobject="sq"), A3)),
    ("Write", [TXT], ("Write", dict(vmobject="txt"), A3)),
    ("Write_shape", [obj("sq", "Square", fill_opacity=0.5)], ("Write", dict(vmobject="sq"), A3)),
    ("Unwrite", [TXT], ("Unwrite", dict(vmobject="txt"), A3)),
    ("DrawBorderThenFill", [obj("sq", "Square", fill_opacity=0.8, color="#58C4DD")],
     ("DrawBorderThenFill", dict(vmobject="sq"), [0.25, 0.5, 0.6, 0.75, 0.9])),
    ("FadeIn", [SQ], ("FadeIn", dict(mobjects=["sq"]), A3)),
    ("FadeIn_shift", [SQ], ("FadeIn", dict(mobjects=["sq"], shift=[0, 1, 0]), A3)),
    ("FadeIn_scale", [SQ], ("FadeIn", dict(mobjects=["sq"], scale=0.3), A3)),
    ("FadeOut", [SQ], ("FadeOut", dict(mobjects=["sq"]), A3)),
    ("FadeOut_shift", [SQ], ("FadeOut", dict(mobjects=["sq"], shift=[1, 0, 0]), A3)),
    ("GrowFromCenter", [SQ], ("GrowFromCenter", dict(mobject="sq"), A3)),
    ("GrowFromPoint", [SQ], ("GrowFromPoint", dict(mobject="sq", point=[3, 2, 0]), A3)),
    ("GrowFromEdge", [SQ], ("GrowFromEdge", dict(mobject="sq", edge=[0, -1, 0]), A3)),
    ("SpinInFromNothing", [SQ], ("SpinInFromNothing", dict(mobject="sq"), A3)),
    ("GrowArrow", [ARROW], ("GrowArrow", dict(arrow="arr"), A3)),
    ("Transform", [SQ, CIRC], ("Transform", dict(mobject="sq", target_mobject="circ"), A3)),
    ("Transform_path_arc", [SQ, CIRC], ("Transform", dict(mobject="sq", target_mobject="circ", path_arc=1.5), A3)),
    ("Transform_text", [TXT, CIRC], ("Transform", dict(mobject="txt", target_mobject="circ"), A3)),
    ("ReplacementTransform", [SQ, CIRC], ("ReplacementTransform", dict(mobject="sq", target_mobject="circ"), A3)),
    ("TransformFromCopy", [SQ, CIRC], ("TransformFromCopy", dict(mobject="sq", target_mobject="circ"), A3)),
    ("FadeToColor", [SQ], ("FadeToColor", dict(mobject="sq", color="#FC6255"), A3)),
    ("ScaleInPlace", [SQ], ("ScaleInPlace", dict(mobject="sq", scale_factor=1.8), A3)),
    ("ShrinkToCenter", [SQ], ("ShrinkToCenter", dict(mobject="sq"), A3)),
    ("Indicate", [SQ], ("Indicate", dict(mobject="sq"), A3)),
    ("Wiggle", [SQ], ("Wiggle", dict(mobject="sq"), [0.1, 0.25, 0.4, 0.6])),
    ("ShowPassingFlash", [CIRC], ("ShowPassingFlash", dict(mobject="circ", time_width=0.3), A3)),
    ("Circumscribe", [TXT], ("Circumscribe", dict(mobject="txt"), [0.2, 0.4, 0.6, 0.8])),
    ("Rotate", [SQ], ("Rotate", dict(mobject="sq", angle=2.0), A3)),
    ("Rotate_about", [SQ], ("Rotate", dict(mobject="sq", angle=2.0, about_point=[0, 0, 0]), A3)),
    ("Rotate_about_edge_ignored", [SQ], ("Rotate", dict(mobject="sq", angle=2.0, about_edge=[-1, 0, 0]), A3)),  # Rotate rotates about the centre
    ("Rotate_squish_rate", [SQ], ("Rotate", dict(mobject="sq", angle=2.0, rate_func="lambda t: (smooth(0) if t < (0.2) else (smooth(1) if t > (0.8) else smooth(((t - (0.2)) / ((0.8) - (0.2))))))"), A3)),
    ("MoveAlongPath", [obj("d", "Dot", radius=0.2), CIRC], ("MoveAlongPath", dict(mobject="d", path="circ"), A3)),
    ("animate_shift", [SQ], ("animate.shift", dict(mobject="sq", vector=[2, 1, 0]), A3)),
    ("animate_move_to", [SQ], ("animate.move_to", dict(mobject="sq", point=[3, -2, 0]), A3)),
    ("animate_scale", [SQ], ("animate.scale", dict(mobject="sq", scale_factor=0.5), A3)),
    ("animate_rotate", [SQ], ("animate.rotate", dict(mobject="sq", angle=1.2), A3)),
    ("animate_set_color", [SQ], ("animate.set_color", dict(mobject="sq", color="#83C167"), A3)),
    ("animate_set_fill", [SQ], ("animate.set_fill", dict(mobject="sq", color="#58C4DD", opacity=0.8), A3)),
    ("animate_set_stroke", [SQ], ("animate.set_stroke", dict(mobject="sq", color="#FFFF00", width=12.0), A3)),
    ("animate_set_opacity", [obj("sq", "Square", fill_opacity=1.0)], ("animate.set_opacity", dict(mobject="sq", opacity=0.3), A3)),
    ("animate_next_to", [SQ, CIRC], ("animate.next_to", dict(mobject="sq", mobject_or_point="circ", direction=[0, 1, 0]), A3)),
    ("animate_to_edge", [SQ], ("animate.to_edge", dict(mobject="sq", edge=[1, 0, 0]), A3)),
    ("animate_stretch", [SQ], ("animate.stretch", dict(mobject="sq", factor=2.0, dim=0), A3)),
    ("animate_flip", [obj("tri", "Triangle", position=[1, 0, 0])], ("animate.flip", dict(mobject="tri", axis=[1, 0, 0]), A3)),
    # second batch
    ("ClockwiseTransform", [SQ, CIRC], ("ClockwiseTransform", dict(mobject="sq", target_mobject="circ"), A3)),
    ("CounterclockwiseTransform", [SQ, CIRC], ("CounterclockwiseTransform", dict(mobject="sq", target_mobject="circ"), A3)),
    ("CyclicReplace", [SQ, CIRC, TRI], ("CyclicReplace", dict(mobjects=["sq", "circ", "tri"]), A3)),
    ("Swap", [SQ, CIRC], ("Swap", dict(mobjects=["sq", "circ"]), A3)),
    ("FadeTransform", [SQ, CIRC], ("FadeTransform", dict(mobject="sq", target_mobject="circ"), A3)),
    ("FadeTransform_nostretch", [obj("r", "Rectangle", width=3.0, height=1.0, position=[-3, 1, 0], fill_opacity=0.5), CIRC],
     ("FadeTransform", dict(mobject="r", target_mobject="circ", stretch=False, dim_to_match=0), A3)),
    ("FadeTransformPieces", [TXT, TXT2], ("FadeTransformPieces", dict(mobject="txt", target_mobject="txt2"), A3)),
    ("ApplyMatrix", [SQ], ("ApplyMatrix", dict(matrix="[[1, 1], [0, 1]]", mobject="sq"), A3)),
    ("ApplyMatrix_expr", [SQ], ("ApplyMatrix", dict(matrix="[[1, 1], [0, 2/3]]", mobject="sq"), A3)),
    ("Transform_path_func", [SQ, CIRC], ("Transform", dict(mobject="sq", target_mobject="circ", path_func="utils.paths.clockwise_path()"), A3)),
    ("FadeIn_two_linear", [SQ, CIRC], ("FadeIn", dict(mobjects=["sq", "circ"], rate_func="linear"), A3)),
    ("GrowFromCenter_arrow", [obj("m", "Arrow", start=[-1, 0, 0], end=[3, 0, 0])], ("GrowFromCenter", dict(mobject="m"), A3)),
    ("ShowIncreasingSubsets", [TXT], ("ShowIncreasingSubsets", dict(group="txt"), A3)),
    ("ShowIncreasingSubsets_shapes", [SQ, CIRC, TRI, GRP], ("ShowIncreasingSubsets", dict(group="g"), [0.4, 0.6, 0.9])),
    ("ShowSubmobjectsOneByOne", [SQ, CIRC, TRI, GRP], ("ShowSubmobjectsOneByOne", dict(group="g"), [0.1, 0.5, 0.9])),
    ("AddTextLetterByLetter", [TXT], ("AddTextLetterByLetter", dict(text="txt"), A3)),
    ("RemoveTextLetterByLetter", [TXT], ("RemoveTextLetterByLetter", dict(text="txt"), A3)),
    ("SpiralIn", [SQ, CIRC, TRI, GRP], ("SpiralIn", dict(shapes="g"), [0.25, 0.5, 0.75, 0.9])),
    ("SpiralIn_text", [TXT], ("SpiralIn", dict(shapes="txt", scale_factor=3.0), [0.5, 0.8])),
    ("Rotating", [SQ], ("Rotating", dict(mobject="sq"), [0.1, 0.3, 0.6])),
    ("Rotating_about", [SQ], ("Rotating", dict(mobject="sq", angle=2.0, about_point=[0, 0, 0]), A3)),
    ("ApplyWave", [TXT], ("ApplyWave", dict(mobject="txt"), [0.2, 0.4, 0.5, 0.6, 0.8])),
    ("ApplyWave_ripples", [obj("r", "Rectangle", width=8.0, height=1.0)],
     ("ApplyWave", dict(mobject="r", ripples=3, amplitude=0.5, direction=[1, 1, 0], time_width=0.5), [0.2, 0.4, 0.5, 0.6, 0.8])),
    ("AnimationGroup", [SQ, CIRC], ("AnimationGroup", dict(animations=["Create(sq)", "FadeIn(circ, shift=UP)"]), A3)),
    ("AnimationGroup_lag", [SQ, CIRC, TRI], ("AnimationGroup", dict(animations=["Create(sq)", "GrowFromCenter(circ)", "Rotate(tri, angle=PI)"],
                                                                 lag_ratio=0.5), [0.2, 0.4, 0.6, 0.8])),
    ("LaggedStart", [SQ, CIRC, TRI], ("LaggedStart", dict(animations=["FadeIn(sq)", "FadeIn(circ)", "FadeIn(tri)"], lag_ratio=0.3),
                                      [0.2, 0.4, 0.6, 0.8])),
    ("LaggedStart_animate", [SQ, CIRC], ("LaggedStart", dict(animations=["sq.animate.shift(UP)", "circ.animate.scale(2)"], lag_ratio=0.5,
                                                              run_time=3.0), A3)),
    ("Succession_group", [SQ, CIRC, TRI], ("Succession", dict(animations=["Create(sq)", "FadeOut(circ)", "Rotate(tri, angle=PI / 2)"]),
                                           [0.1, 0.3, 0.5, 0.7, 0.9])),
    ("Succession_nested", [SQ, CIRC, TRI], ("Succession", dict(animations=["AnimationGroup(Create(sq), Create(circ))", "Indicate(tri)"]),
                                            [0.25, 0.5, 0.75])),
    ("ImageMobject_fade", [obj("m", "ImageMobject", filename_or_array=PNG_FILE, scale=2.0)], ("FadeIn", dict(mobjects=["m"]), [0.25, 0.5, 0.75])),
    ("animate_chain", [SQ], ("animate", dict(mobject="sq", methods="scale(2).shift(UP).set_color(RED)"), A3)),
    ("ApplyMethod", [SQ], ("ApplyMethod", dict(method="sq.shift", args=["UP * 2 + RIGHT"]), A3)),
    ("ApplyMethod_fill", [SQ], ("ApplyMethod", dict(method="sq.set_fill", args=["BLUE", "0.8"]), A3)),
    ("ApplyFunction", [SQ], ("ApplyFunction", dict(function="lambda m: m.scale(0.5).rotate(PI / 3).set_fill(BLUE, 0.5)", mobject="sq"), A3)),
    ("UpdateFromAlphaFunc", [SQ], ("UpdateFromAlphaFunc", dict(mobject="sq", update_function="lambda m, a: m.set_fill(GREEN, a).move_to(RIGHT * 3 * a)"), A3)),
    ("UpdateFromFunc", [SQ, CIRC], ("UpdateFromFunc", dict(mobject="sq", update_function="lambda m: m.next_to(circ, UP)"), A3)),
    ("ChangeSpeed", [SQ], ("ChangeSpeed", dict(anim="sq.animate.shift(RIGHT * 4)", speedinfo="{0.3: 1, 0.4: 0.1, 0.6: 0.1, 1: 1}"), [0.2, 0.5, 0.8])),
    ("ChangeSpeed_rotate", [SQ], ("ChangeSpeed", dict(anim="Rotate(sq, angle=PI)", speedinfo="{0.5: 2, 1: 0.2}"), [0.2, 0.5, 0.8])),
    ("LaggedStartMap", [SQ, CIRC, TRI, GRP], ("LaggedStartMap", dict(animation_class="FadeIn", mobject="g"), [0.2, 0.4, 0.6, 0.8])),
    ("LaggedStartMap_grow", [SQ, CIRC, TRI, GRP], ("LaggedStartMap", dict(animation_class="GrowFromCenter", mobject="g", lag_ratio=0.5), A3)),
    ("ApplyPointwiseFunction", [SQ], ("ApplyPointwiseFunction", dict(function="lambda p: p + 0.5 * np.sin(2 * p[1]) * RIGHT", mobject="sq"), A3)),
    ("ApplyPointwiseFunction_text", [TXT], ("ApplyPointwiseFunction", dict(function="lambda p: np.array([p[0], p[1] + p[0]**2 / 4, 0])",
                                                                         mobject="txt"), A3)),
    ("Homotopy", [SQ], ("Homotopy", dict(homotopy="lambda x, y, z, t: (x + t * np.sin(3 * y), y * (1 + t), z)", mobject="sq"), A3)),
    ("TransformMatchingShapes", [obj("a", "Text", text="the morse code", position=[0, 1, 0]), obj("b", "Text", text="here come dots", position=[0, -1, 0])],
     ("TransformMatchingShapes", dict(mobject="a", target_mobject="b", path_arc=1.5707963267948966), A3)),
    ("TransformMatchingShapes_tm", [obj("a", "Text", text="abc xyz", position=[-2, 1, 0]), obj("b", "Text", text="zyx cab!", position=[1, -1, 0])],
     ("TransformMatchingShapes", dict(mobject="a", target_mobject="b", transform_mismatches=True), A3)),
    ("TransformMatchingTex", [obj("a", "MathTex", tex_strings=["x", "^2", "+", "y", "^2", "=", "z", "^2"], font_size=72.0, position=[0, 1.5, 0]),
                              obj("b", "MathTex", tex_strings=["x", "^2", "=", "z", "^2", "-", "y", "^2"], font_size=72.0, position=[0, -1.5, 0])],
     ("TransformMatchingTex", dict(mobject="a", target_mobject="b"), A3)),
    ("TransformMatchingTex_tm", [obj("a", "MathTex", tex_strings=["a", "+", "b", "=", "c"], font_size=96.0, position=[-2, 1, 0]),
                                 obj("b", "MathTex", tex_strings=["a", "=", "c", "-", "d"], font_size=96.0, position=[2, -1, 0])],
     ("TransformMatchingTex", dict(mobject="a", target_mobject="b", transform_mismatches=True), A3)),
    ("Restore", [obj("s", "Square", _methods=[("save_state", {}), ("shift", {"vector": [3, 1, 0]}), ("scale", {"scale_factor": 0.5}),
                                             ("set_color", {"color": "#FF0000"})])], ("Restore", dict(mobject="s"), A3)),
    ("Restore_arc", [obj("s", "Triangle", fill_opacity=0.5, _methods=[("save_state", {}), ("rotate", {"angle": 2.0}), ("shift", {"vector": [-3, 0, 0]})])],
     ("Restore", dict(mobject="s", path_arc=1.5707963267948966), A3)),
    ("MoveToTarget", [obj("s", "Circle", _methods=[("generate_target", {}), ("shift", {"vector": [3, 1, 0]}), ("scale", {"scale_factor": 2.0}),
                                                   ("set_fill", {"color": "#FFFF00", "opacity": 0.5})])], ("MoveToTarget", dict(mobject="s"), A3)),
    ("ChangeDecimalToValue", [obj("d", "DecimalNumber", number=0.0, font_size=96.0)],
     ("ChangeDecimalToValue", dict(decimal_mob="d", target_number=1234.5), [0.1, 0.5, 0.9])),
    ("ChangeDecimalToValue_neg", [obj("d", "DecimalNumber", number=5.0, num_decimal_places=1, include_sign=True, color="#FFFF00", scale=2.0,
                                      position=[1, 1, 0])],
     ("ChangeDecimalToValue", dict(decimal_mob="d", target_number=-20.0), [0.1, 0.5, 0.9])),
    ("ChangingDecimal", [obj("d", "Integer", number=3, unit=r"^\circ")], ("ChangingDecimal", dict(decimal_mob="d", number_update_func="lambda a: 360 * a**2"),
                                                                    A3)),
    ("TypeWithCursor", [TXT, obj("cur", "Rectangle", width=0.1, height=0.5, fill_opacity=1.0, color="#FFFFFF", position=[-3, -1, 0])],
     ("TypeWithCursor", dict(text="txt", cursor="cur"), [0.0, 0.3, 0.6, 1.0])),
    ("TypeWithCursor_y", [TXT, obj("cur", "Rectangle", width=0.1, height=0.5, fill_opacity=1.0, color="#FFFF00", position=[-3, -1, 0])],
     ("TypeWithCursor", dict(text="txt", cursor="cur", keep_cursor_y=False, buff=0.3), [0.3, 0.6])),
    ("UntypeWithCursor", [TXT, obj("cur", "Rectangle", width=0.1, height=0.5, fill_opacity=1.0, color="#FFFFFF", position=[-3, 0, 0])],
     ("UntypeWithCursor", dict(text="txt", cursor="cur"), [0.2, 0.5, 0.8])),
    ("ApplyComplexFunction", [SQ], ("ApplyComplexFunction", dict(function="lambda z: z**2 / 2 + 1j", mobject="sq"), A3)),
    ("ApplyComplexFunction_exp", [SQ], ("ApplyComplexFunction", dict(function="lambda z: np.exp(z * 0.5j) * (1 + z.real / 4)", mobject="sq"), A3)),
    ("ComplexHomotopy", [SQ], ("ComplexHomotopy", dict(complex_homotopy="lambda z, t: z * np.exp(1j * t) + t * z**2 / 4", mobject="sq"), A3)),
    ("PhaseFlow", [SQ], ("PhaseFlow", dict(function="lambda p: np.array([-p[1], p[0], 0])", mobject="sq"), [0.2, 0.5, 1.0])),
    ("PhaseFlow_text", [TXT], ("PhaseFlow", dict(function="lambda p: np.array([np.sin(p[1] * 3), p[0] / 2, 0])", mobject="txt", virtual_time=2.0),
                               [0.5, 1.0])),
    ("Blink", [SQ], ("Blink", dict(mobject="sq", blinks=2), [0.1, 0.3, 0.5, 0.7, 0.9])),
    ("Flash", [], ("Flash", dict(point=[1, 1, 0], line_length=1.0, flash_radius=0.5, num_lines=8), A3)),
    ("Flash_mobject", [CIRC], ("Flash", dict(point="circ", flash_radius=1.4, color="#FC6255", time_width=0.3), A3)),
    ("FocusOn", [SQ], ("FocusOn", dict(focus_point=[2, 1, 0], opacity=0.5), [0.25, 0.5, 0.75, 0.9])),
    ("Broadcast", [CIRC], ("Broadcast", dict(mobject="circ", focal_point=[-1, 0, 0]), [0.2, 0.4, 0.6, 0.8])),
    ("Broadcast_filled", [obj("d", "Dot", radius=2.0, color="#58C4DD")], ("Broadcast", dict(mobject="d", n_mobs=3, initial_width=1.0), A3)),
    ("ShowPassingFlashWithThinningStrokeWidth", [obj("c", "Circle", radius=2.0, stroke_width=20.0)],
     ("ShowPassingFlashWithThinningStrokeWidth", dict(vmobject="c", time_width=0.5), A3)),
    ("Circumscribe_circle", [TXT], ("Circumscribe", dict(mobject="txt", shape="Circle"), [0.2, 0.4, 0.6, 0.8])),
    ("Circumscribe_fade_in", [TXT], ("Circumscribe", dict(mobject="txt", fade_in=True), [0.2, 0.4, 0.6, 0.8])),
    ("Circumscribe_fade_out", [TXT], ("Circumscribe", dict(mobject="txt", fade_out=True), [0.2, 0.4, 0.6, 0.8])),
    ("Circumscribe_fade_both", [TXT], ("Circumscribe", dict(mobject="txt", fade_in=True, fade_out=True, shape="Circle"), [0.2, 0.4, 0.6, 0.8])),
]

# Parameters ManimCpp applies as method calls after the constructor.
POST = ("scale", "rotation", "position", "z_index")
# Parameters that hold ids of other objects.
REF_PARAMS = {"subject", "clip", "mobject", "vmobject", "target_mobject", "arrow", "path", "mobject_or_point", "vmob", "line1", "line2",
              "main_shape", "obj", "arc"}
# animation parameters that name the animated object
MOVER_PARAMS = ("mobject", "vmobject", "arrow", "group", "shapes", "text", "decimal_mob")
ANIM_REF_PARAMS = REF_PARAMS | {"group", "shapes", "text", "point", "focus_point", "decimal_mob", "cursor"}
POSITIONAL = {"text", "mobject", "vmobject", "target_mobject", "arrow", "path", "start_point", "end_point", "vmob", "alpha",
              "line1", "line2", "main_shape", "num_vertices", "start_anchor", "start_handle", "end_handle", "end_anchor",
              "point_1", "point_2", "obj", "label", "number", "var", "tex_string", "file_name", "arc", "subject", "clip", "filename_or_array"}
STRING_ARGS = ("tex_strings", "text_parts", "items")  # *args of strings
CLASS_PARAMS = ("label_constructor", "var_type", "tip_shape", "tip_shape_start", "element_to_mobject")       # a Manim class, by name
LIST_PARAMS = ("x_range", "y_range", "z_range", "quadrant", "corner", "numbers_to_include", "numbers_to_exclude", "bar_names")  # passed as plain lists


# --------------------------------------------------------------------------- Manim side
def manim_build(type_, params, built):
    import manim
    import numpy as np

    p = dict(params)
    methods = p.pop("_methods", [])
    post = {k: p.pop(k) for k in POST if k in p and not (type_ == "NumberLine" and k == "rotation")}  # (its own keyword)
    scope = {**vars(manim), "np": np}
    args = []
    if type_ in ("Polygon", "ArcPolygon"):
        args = [np.array(v, float) for v in p.pop("vertices")]
    elif type_ == "ConvexHull":
        args = [np.array(v, float) for v in p.pop("points")]
    elif type_ in ("VGroup", "Group", "SurroundingRectangle", "BackgroundRectangle"):
        args = [built[i] for i in p.pop("mobjects")]
    elif type_ == "ArcBetweenPoints":
        args = [np.array(p.pop("start"), float), np.array(p.pop("end"), float)]
    if "function" in p:
        args = [eval(p.pop("function"), {**vars(manim), "np": np})]
    if "func" in p:
        args = [eval(p.pop("func"), {**vars(manim), "np": np})]
    for k in ("length_func", "color_scheme", "colors", "bar_colors", "gradient"):
        if k in p: p[k] = eval(p[k], {**vars(manim), "np": np})
    if "vmobjects" in p:
        args = [built[i] for i in p.pop("vmobjects")]
    if "mapping_or_iterable" in p:
        args = [eval(p.pop("mapping_or_iterable"), vars(manim), built)]
    for k in ("resolution", "checkerboard_colors"):
        if k in p: p[k] = eval(p[k], vars(manim))
    if type_ == "Polyhedron":
        args = [[np.array(v, float) for v in p.pop("vertex_coords")], eval(p.pop("faces_list"))]
    if type_ == "ConvexHull3D":
        args = [np.array(v, float) for v in p.pop("points")]
    if type_ == "Prism":
        p["dimensions"] = list(p["dimensions"])
    if type_ in ("Graph", "DiGraph"):
        args = [eval(p.pop("vertices")), eval(p.pop("edges"))]
        p["layout"] = eval(p["layout"])
    if type_ == "BarChart":
        args = [list(p.pop("values"))]
    if type_ == "Paragraph":
        args = list(p.pop("text"))
    for k in ("matrix", "table"):
        if k in p:
            args = [eval(p.pop(k), vars(manim), built)]
    for k in ("row_labels", "col_labels"):
        if k in p: p[k] = [built[i] for i in p[k]]
    if "top_left_entry" in p:
        p["top_left_entry"] = built[p["top_left_entry"]]
    if "arcs" in p:
        args = [built[i] for i in p.pop("arcs")]
    if "vertex_groups" in p:
        args = [eval(g, scope) for g in p.pop("vertex_groups")]
    if isinstance(p.get("buff"), list): p["buff"] = tuple(p["buff"])
    for k in ("scaling", "vector_config"):
        if isinstance(p.get(k), str): p[k] = eval(p[k], scope)
    if type_ == "ImageMobject" and isinstance(p["filename_or_array"], list):
        return manim.ImageMobject(np.uint8(p.pop("filename_or_array")), **p)
    for k in STRING_ARGS:
        if k in p: args = list(p.pop(k))
    for k in CLASS_PARAMS:
        if k in p: p[k] = getattr(manim, p[k])
    for k in ("axis_config", "x_axis_config", "y_axis_config"):
        if k in p: p[k] = eval(p[k], vars(manim))
    if "tex_to_color_map" in p:
        p["tex_to_color_map"] = eval(p["tex_to_color_map"], vars(manim))
    holes = [built[i] for i in p.pop("mobjects")] if type_ == "Cutout" else []
    for k in list(p):
        if k in POSITIONAL and not (type_ == "LabeledPolygram" and k == "label"):  # keyword-only there
            v = p.pop(k)
            args.append(built[v] if k in REF_PARAMS else (np.array(v, float) if isinstance(v, list) else v))
    args += holes
    kw = {k: (np.array(v, float) if isinstance(v, list) and k not in LIST_PARAMS and isinstance(v[0], (int, float, list)) else v)
          for k, v in p.items()}
    m = getattr(manim, type_)(*args, **kw)
    if "scale" in post: m.scale(post["scale"])
    if "rotation" in post: m.rotate(post["rotation"])
    if "position" in post: m.move_to(np.array(post["position"], float))
    if "z_index" in post: m.set_z_index(post["z_index"])
    receiver = m
    for name, mp in methods:  # method calls after construction; after generate_target they go to the target
        if name == "generate_target":
            receiver = m.generate_target()
            continue
        getattr(receiver, name)(*[np.array(v, float) if isinstance(v, list) else v for v in mp.values()])
    return m


def manim_animation(type_, params, built):
    import manim
    import numpy as np

    p = dict(params)
    conv = lambda v: np.array(v, float) if isinstance(v, list) else v
    if type_.startswith("animate."):
        m = built[p.pop("mobject")]
        vals = [built[v] if k in REF_PARAMS else conv(v) for k, v in p.items()]
        return getattr(m.animate, type_.split(".")[1])(*vals).build()
    scope = {**vars(manim), "np": np, **built}
    if type_ == "animate":
        return eval(f"{p['mobject']}.animate.{p['methods']}", scope).build()
    if type_ == "ApplyMethod":
        return eval(f"ApplyMethod({p['method']}, {', '.join(p['args'])})", scope)
    if type_ in ("UpdateFromFunc", "UpdateFromAlphaFunc"):
        return getattr(manim, type_)(built[p["mobject"]], eval(p["update_function"], scope))
    if type_ == "ChangeSpeed":
        return eval(f"ChangeSpeed({p['anim']}, speedinfo={p['speedinfo']}, affects_speed_updaters=False)", scope)
    for k in ("function", "homotopy", "complex_homotopy", "rate_func", "path_func"):
        if isinstance(p.get(k), str):
            p[k] = eval(p[k], {**vars(manim), "np": np})
    if type_ in ("ChangeDecimalToValue", "ChangingDecimal"):
        k = "target_number" if type_ == "ChangeDecimalToValue" else "number_update_func"
        v = p.pop(k)
        return getattr(manim, type_)(built[p.pop("decimal_mob")], eval(v, {**vars(manim), "np": np}) if isinstance(v, str) else v, **p)
    if "function" in p or "homotopy" in p or "complex_homotopy" in p:
        k = "function" if "function" in p else "homotopy" if "homotopy" in p else "complex_homotopy"
        args = [p.pop(k), built[p.pop("mobject")]]
    elif "animations" in p:  # animations of animations, written as Python
        args = [eval(e, vars(manim), built) for e in p.pop("animations")]
    elif "animation_class" in p:
        args = [getattr(manim, p.pop("animation_class")), built[p.pop("mobject")]]
    elif "mobjects" in p:
        args = [built[i] for i in p.pop("mobjects")]
    else:
        args = [built[p.pop(k)] for k in list(p) if k in ANIM_REF_PARAMS and isinstance(p[k], str)]
    if type_ == "ApplyMatrix":
        args.insert(0, eval(p.pop("matrix"), scope))
    if "shape" in p:
        p["shape"] = getattr(manim, p["shape"])
    if type_ in ("FadeToColor", "ScaleInPlace"):
        args.append(p.popitem()[1])
    return getattr(manim, type_)(*args, **{k: conv(v) for k, v in p.items()})


def render_manim(cases, out):
    import manim
    from manim import config
    from PIL import Image

    config.pixel_width, config.pixel_height, config.frame_rate = W, H, 30
    config.dry_run = True
    config.disable_caching = True
    config.verbosity = "ERROR"

    def shot(scene, path):
        scene.renderer.update_frame(scene)
        Image.fromarray(scene.renderer.get_frame()).convert("RGB").save(path)

    for name, objects, anim in cases:
        try:
            camera = next((prm for id_, _, prm in objects if id_ == "_camera"), None)
            objects = [o for o in objects if o[0] != "_camera"]
            scene = manim.ThreeDScene() if camera else manim.Scene()
            built = {}
            for id_, type_, params in objects:
                built[id_] = manim_build(type_, params, built)
            if camera:
                import numpy as np
                c = dict(camera)
                fixed_frame, fixed_orientation = c.pop("fixed_in_frame", []), c.pop("fixed_orientation", [])
                for k in ("phi", "theta", "gamma"):
                    if k in c: c[k] = c[k] * manim.DEGREES
                if "frame_center" in c: c["frame_center"] = np.array(c["frame_center"], float)
                scene.set_camera_orientation(**c)
                scene.add(*[b for i, b in built.items() if i not in fixed_frame + fixed_orientation])
                if fixed_frame: scene.add_fixed_in_frame_mobjects(*[built[i] for i in fixed_frame])
                if fixed_orientation: scene.add_fixed_orientation_mobjects(*[built[i] for i in fixed_orientation])
            if anim is None:
                # static case: show the helper objects too, exactly like the C++ editor view
                scene.add(*built.values())
                shot(scene, out / f"{name}_manim.png")
                continue
            type_, params, alphas = anim
            targets = [v for k, v in params.items() if k in REF_PARAMS and k not in ("mobject", "vmobject", "arrow")]
            a = manim_animation(type_, params, built)
            intro = a.is_introducer() if hasattr(a, "is_introducer") else getattr(a, "introducer", False)
            intro = intro or type_ == "LaggedStartMap"  # the cases here map an introducing animation: the group is not shown before
            # like the C++ evaluation: objects are in the scene only when an animation introduces them,
            # except the animated object of a non-introducing animation
            if not intro:
                movers = [built[params[k]] for k in MOVER_PARAMS if k in params]
                movers += [built[i] for i in params.get("mobjects", [])]
                scene.add(*movers)
            a._setup_scene(scene)
            if not intro and a.mobject not in scene.mobjects:  # Scene.play adds every animated mobject
                scene.add(a.mobject)
            a.begin()
            last = 0
            for al in alphas:
                if type_ == "PhaseFlow":  # integrated frame by frame, as Scene.play does at 30 fps
                    for k in range(last + 1, int(round(al * 30))):
                        a.interpolate(k / 30)
                    last = int(round(al * 30))
                a.update_mobjects(1 / 30)  # updaters of the animation's own mobjects (FocusOn's target follows its point)
                a.interpolate(al)
                shot(scene, out / f"{name}@{al}_manim.png")
        except Exception as e:  # noqa: BLE001 - report and continue with the other cases
            print(f"  manim failed for {name}: {type(e).__name__}: {e}")


# --------------------------------------------------------------------------- ManimCpp side
def cpp_object(id_, type_, params, add_at_start):
    p = dict(params)
    methods = [{"name": n, "params": mp} for n, mp in p.pop("_methods", [])]
    o = {"id": id_, "type": type_, "params": p, "add_at_start": add_at_start}
    if methods:
        o["methods"] = methods
    return o


def render_cpp(cases, out, exe):
    for name, objects, anim in cases:
        camera = next((prm for id_, _, prm in objects if id_ == "_camera"), None)
        objects = [o for o in objects if o[0] != "_camera"]
        proj = {"format": "manimcpp-project", "version": 1, "scene_name": "Case", "background": "#000000",
                "pixel_width": W, "pixel_height": H, "fps": 30, "objects": [], "steps": []}
        if anim is None:
            for id_, type_, params in objects:
                proj["objects"].append(cpp_object(id_, type_, params, True))
            times = [(None, 0.0)]
        else:
            type_, params, alphas = anim
            movers = {params[k] for k in MOVER_PARAMS if k in params} | set(params.get("mobjects", []))
            introducers = ("TypeWithCursor", "LaggedStartMap", "Create", "Write", "DrawBorderThenFill", "FadeIn", "GrowFromCenter", "GrowFromPoint",
                           "GrowFromEdge", "SpinInFromNothing", "GrowArrow", "AddTextLetterByLetter", "SpiralIn")
            for id_, t, prm in objects:
                proj["objects"].append(cpp_object(id_, t, prm, id_ in movers and type_ not in introducers))
            p = dict(params)
            p["run_time"] = 1.0
            total = 1.0
            if type_ == "ChangeSpeed":  # its run time follows from the speeds (ChangeSpeed.get_scaled_total_time)
                del p["run_time"]
                info = dict(sorted({0: 1, **eval(p["speedinfo"])}.items()))
                info.setdefault(1, list(info.values())[-1])
                nodes = sorted(info.items())
                total = sum((b[0] - a[0]) * 2 / (a[1] + b[1]) for a, b in zip(nodes, nodes[1:]))
            proj["steps"].append({"kind": "play", "animations": [{"type": type_, "params": p}]})
            times = [(al, al * total) for al in alphas]
        if camera:
            import math
            c = dict(camera)
            fixed = [("add_fixed_in_frame_mobjects", c.pop("fixed_in_frame", [])), ("add_fixed_orientation_mobjects", c.pop("fixed_orientation", []))]
            for k in ("phi", "theta", "gamma"):
                if k in c: c[k] = math.radians(c[k])
            proj["three_d"] = True
            steps = [{"kind": "camera", "method": "set_camera_orientation", "params": c}]
            steps += [{"kind": "camera", "method": m, "objects": ids} for m, ids in fixed if ids]
            proj["steps"] = steps + proj["steps"]
        pj = out / f"{name}.json"
        pj.write_text(json.dumps(proj, indent=1))
        for al, t in times:
            png = out / (f"{name}_cpp.png" if al is None else f"{name}@{al}_cpp.png")
            r = subprocess.run([exe, "frame", str(pj), str(t), str(png)], capture_output=True, text=True)
            if r.returncode != 0:
                print(f"  manimcpp failed for {name}: {r.stderr.strip()[:200]}")


# --------------------------------------------------------------------------- comparison
def bbox_units(a):
    import numpy as np

    mask = a.max(axis=2) > 12
    if not mask.any():
        return None
    ys, xs = np.where(mask)
    return ((xs.min() - W / 2) / UNIT, (xs.max() + 1 - W / 2) / UNIT, (H / 2 - ys.max() - 1) / UNIT, (H / 2 - ys.min()) / UNIT)


def compare(out, only=None):
    import numpy as np
    from PIL import Image

    rows = []
    for mp in sorted(out.glob("*_manim.png")):
        key = mp.name[: -len("_manim.png")]
        cp = out / f"{key}_cpp.png"
        if only and only.lower() not in key.lower():
            continue
        if not cp.exists():
            rows.append((1.0, key, "no C++ image", ""))
            continue
        a = np.asarray(Image.open(mp).convert("RGB")).astype(int)
        b = np.asarray(Image.open(cp).convert("RGB")).astype(int)
        diff = np.abs(a - b).max(axis=2)
        drawn = (a.max(axis=2) > 12) | (b.max(axis=2) > 12)
        bad = (diff > 48).sum() / max(1, drawn.sum())  # share of the drawn area that clearly differs
        ba, bb = bbox_units(a), bbox_units(b)
        if ba and bb:
            box = max(abs(x - y) for x, y in zip(ba, bb))
            detail = "manim x[%.2f,%.2f] y[%.2f,%.2f]  cpp x[%.2f,%.2f] y[%.2f,%.2f]" % (ba + bb)
        else:
            box = 0.0 if ba == bb else 9.99
            detail = f"manim box {ba}  cpp box {bb}"
        rows.append((bad, key, "bbox off by %.3f" % box, detail))
        Image.fromarray(np.concatenate([a, b, np.stack([diff] * 3, axis=2).clip(0, 255)], axis=1).astype("uint8")).save(
            out / f"{key}_diff.png")
    rows.sort(reverse=True)
    print(f"{'case':34} {'differs':>8}  bounding box")
    for bad, key, box, detail in rows:
        flag = "OK " if bad < 0.08 else "?? " if bad < 0.25 else "BAD"
        print(f"{flag} {key:30} {bad * 100:7.1f}%  {box}   {detail}")
    print(f"\n{sum(r[0] < 0.08 for r in rows)} of {len(rows)} frames match (under 8% of the drawn pixels differ).")
    print(f"Side-by-side images (Manim | ManimCpp | difference): {out}/*_diff.png")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--exe", default="build/Release/manimcpp.exe", help="ManimCpp executable")
    ap.add_argument("--out", default="media/compare")
    ap.add_argument("--only", help="only cases whose name contains this text")
    ap.add_argument("--skip-manim", action="store_true", help="reuse the Manim images from the last run")
    args = ap.parse_args()
    out = Path(args.out)
    out.mkdir(parents=True, exist_ok=True)
    Path(SVG_FILE).parent.mkdir(parents=True, exist_ok=True)
    Path(SVG_FILE).write_text(SVG_TEXT, encoding="utf8", newline="\n")
    if not Path(PNG_FILE).exists():  # a small picture with colour ramps and a transparent corner
        import numpy as np
        from PIL import Image
        yy, xx = np.mgrid[0:120, 0:200]
        px = np.zeros((120, 200, 4), np.uint8)
        px[..., 0] = xx * 255 // 199
        px[..., 1] = yy * 255 // 119
        px[..., 2] = ((xx // 20 + yy // 20) % 2) * 255
        px[..., 3] = np.where((xx < 60) & (yy < 40), 90, 255)
        Image.fromarray(px, "RGBA").save(PNG_FILE)
    cases = [(n, o, None) for n, o in MOBJECT_CASES + THREE_D_CASES] + ANIMATION_CASES
    if args.only:
        cases = [c for c in cases if args.only.lower() in c[0].lower()]
    if not args.skip_manim:
        render_manim(cases, out)
    if Path(args.exe).exists():
        # four parts at the same time: every case has its own files
        exe = str(Path(args.exe).resolve())
        with ThreadPoolExecutor(4) as pool:
            list(pool.map(lambda k: render_cpp(cases[k::4], out, exe), range(4)))
    else:
        print(f"{args.exe} not found: only the Manim reference images were written")
        return 0
    compare(out, args.only)
    return 0


if __name__ == "__main__":
    sys.exit(main())
