#pragma once
// All of manim.utils.rate_functions, same names and formulas.
#include <functional>
#include <string>
#include <vector>

namespace mc {

using RateFunc = std::function<double(double)>;

RateFunc rate_func_by_name(const std::string& name);  // unknown names fall back to smooth
const std::vector<std::string>& rate_func_names();
bool has_rate_func(const std::string& name);
bool rate_function_call(std::string name, const std::vector<double>& args, double& out);  // smooth(t, inflection), ...

double smooth(double t, double inflection = 10.0);
double linear(double t);
double there_and_back(double t);

}  // namespace mc
