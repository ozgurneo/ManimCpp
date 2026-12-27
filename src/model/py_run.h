#pragma once
#include <functional>
#include <string>
#include <utility>
#include <vector>

#include "registry.h"

namespace mc {

// Runs a Manim script without Python: the C++ counterpart of tools/flatten_manim.py. It executes the script (functions, loops,
// NumPy arrays) with stand-ins for Manim's classes, which write down what is made and called, and gives the script "flattened":
// one plain statement per object, method call and scene call, which Project::from_python reads without loss. The same script
// gives the same text here and there; tools/compare_flatten.py checks that. See docs/importer.md, "The runner".
struct FlatScript {
    std::string code;
    std::vector<std::pair<std::string, BakedTable>> tables;  // of the updaters that compute; add_baked_table before reading `code`
    std::vector<std::string> notes;                          // what was left out
};
// False (with the reason) when the script uses something the runner does not have, or ends in an error: then a real Python
// has to run it. `scene`: the class to run (empty: the first one). `line`: told how far it is.
bool run_script(const std::string& script, const std::string& path, const std::string& scene, FlatScript& out, std::string& why,
                const std::function<void(int line)>& line = nullptr);
// Whether the script calls a function of manim.utils (interpolate, bezier, normalize, ...)
bool uses_manim_utils(const std::string& script);

// The rows of a matrix written as a Python expression of numbers (m @ m, m.T, np.linalg.inv(m)). False when it is none.
bool py_matrix(const std::string& expr, std::vector<std::vector<double>>& rows);

// Does an updater / always_redraw of the script read a name that gets another value after it was made (or in the loop it is made
// in)? Python looks the name up at every frame, the importer writes the value of then: such a script is one for the runner.
bool updaters_read_rewritten_names(const std::string& script);

// "entries_1[0]" with a line "entries_1 = m.get_entries()" among the lines: "m.get_entries()[0]", the part of an object that the
// name stands for (the importer keeps such a name as text, so the engine does not know it as an object).
std::string part_behind_name(const std::vector<std::string>& lines, std::string ref);

}  // namespace mc
