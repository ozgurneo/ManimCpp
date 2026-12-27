// Manim's colour arithmetic on the text of an expression (utils/color/core.py): ManimColor / HSV constructors and class methods,
// the methods and operators of a colour, color_gradient, average_color... Used by the importer and by the runner.
#pragma once
#include <functional>
#include <string>
#include <vector>
#include "math.h"

namespace mc {

struct ColorValue {
    enum Kind { Fail, Num, Col, Arr, Str, List, None, Class } kind = Fail;
    double n = 0;
    bool is_int = false;          // Num: a whole number of Python; Arr: no entry is a float
    double sp[4] = {0, 0, 0, 1};  // Col: ManimColor._internal_space (r g b a; h s v a of an HSV)
    bool hsv = false;             // Col: an HSV; Class: HSV
    std::vector<double> arr;
    std::vector<char> whole;      // Arr written as a tuple: which entries are whole numbers
    std::string s;
    std::vector<ColorValue> items;
    void rgba(double out[4]) const;  // ManimColor._internal_value
    Color color() const;
    std::string text() const;        // an expression that gives this value again, with every digit
};

struct ColorHooks {
    std::function<bool(const std::string& name, Color& out)> name;         // BLUE, XKCD.MANGO: a colour by its (dotted) name
    std::function<bool(const std::string& text, ColorValue& out)> other;   // any other name, call or attribute: a number or an array
};

ColorValue color_expr(const std::string& text, const ColorHooks& hooks);
ColorValue as_manim_color(const ColorValue& v, double alpha = 1.0);  // ManimColor(v, alpha): a Col, or Fail

}  // namespace mc
