#pragma once
// A small SVG reader: enough for dvisvgm's output (LaTeX) and for ordinary drawings (SVGMobject).
#include <map>
#include <string>
#include <vector>

#include "mobject.h"

namespace mc {

// One drawn element, in SVG coordinates (y down), with the ids of the <g> elements around it (outermost first).
struct SvgShape {
    MobPtr mob;
    std::vector<std::string> groups;
    std::vector<std::string> named;  // the keys of SVGMobject.id_to_vgroup_dict this shape is in ("root" is left out): the elements around it
};

// Parses SVG text the way svgelements and SVGMobject do. The viewBox of the root is ignored, as in Manim. svg_default: the attributes
// (fill, stroke-width...) of the group around everything, Manim's SVGMobject(svg_default=). Throws std::runtime_error on malformed input.
std::vector<SvgShape> parse_svg(const std::string& xml, const std::map<std::string, std::string>& svg_default = {{"stroke-width", "0"}},
                                const VMobject* path_style = nullptr);  // path_style: the style a <path> starts with (path_string_config)

// Manim's SVGMobject: the shapes of a file, flipped upright, centred and scaled to `height` (or `width` if >= 0).
MobPtr SVGMobject(const std::string& file_name, double height = 2, double width = -1, bool should_center = true,
                  const std::map<std::string, std::string>& svg_default = {{"stroke-width", "0"}}, const VMobject* path_style = nullptr);

}  // namespace mc
