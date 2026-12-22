#pragma once
// A small SVG reader: enough for dvisvgm's output (LaTeX) and for ordinary drawings (SVGMobject).
#include <string>
#include <vector>

#include "mobject.h"

namespace mc {

// One drawn element, in SVG coordinates (y down), with the ids of the <g> elements around it (outermost first).
struct SvgShape {
    MobPtr mob;
    std::vector<std::string> groups;
};

// Parses SVG text. The viewBox is ignored, as in Manim. Throws std::runtime_error on malformed input.
std::vector<SvgShape> parse_svg(const std::string& xml);

// Manim's SVGMobject: the shapes of a file, flipped upright, centred and scaled to `height` (or `width` if >= 0).
MobPtr SVGMobject(const std::string& file_name, double height = 2, double width = -1, bool should_center = true);

}  // namespace mc
