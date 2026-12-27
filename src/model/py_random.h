#pragma once
// Random numbers of the runner (py_run.cpp): Python's `random` and NumPy's `np.random`, number for number what they give for a
// seed. Without a seed any numbers are right; here they are the same at every reading of the script.
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "py_value.h"

namespace mc::py {

struct PyRandom;     // random.Random
struct NumpyRandom;  // np.random.RandomState and np.random.Generator

std::shared_ptr<PyRandom> python_random(const V& seed = V());
void random_seed(PyRandom& r, const V& seed);
size_t random_below(PyRandom& r, size_t n);
std::vector<size_t> random_order(PyRandom& r, size_t n);  // what random.shuffle does to a list of n: the old place of each item
std::map<std::string, V> random_methods(const std::shared_ptr<PyRandom>& r);

std::shared_ptr<NumpyRandom> numpy_random(const V& seed = V());
void random_seed(NumpyRandom& r, const V& seed);
V numpy_random_module(const std::shared_ptr<NumpyRandom>& r);

}  // namespace mc::py
