#pragma once
// Loads data/manim_api.json (written by tools/sync_manim.py from the installed
// Manim) so the app knows every Manim class, parameter and default.
#include <map>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

namespace mc {

using json = nlohmann::json;

struct ApiParam {
    std::string name, kind, annotation, default_repr;
    bool required = false, variadic = false, positional_only = false, has_default = false;
    json default_value;  // null when the default is not JSON-representable
};

struct ApiClass {
    std::string name, module, doc;
    std::vector<std::string> bases;
    bool abstract = false;
    std::vector<ApiParam> params;
    const ApiParam* param(const std::string& n) const;
    std::string category() const;  // e.g. "Geometry", "Text", "Creation"
};

struct ManimApi {
    std::string manim_version, path;
    std::map<std::string, ApiClass> mobjects, animations;
    std::vector<std::string> rate_functions;
    std::map<std::string, std::string> colors;
    json changes;  // contents of manim_api_changes.json, if present
    bool loaded = false;
    std::string error;

    bool load(const std::string& file);
    const ApiClass* find(const std::string& name) const;
};

ManimApi& manim_api();
// Locates data/manim_api.json next to the executable or in the working directory.
std::string find_data_file(const std::string& name);
void set_executable_dir(const std::string& dir);

}  // namespace mc
