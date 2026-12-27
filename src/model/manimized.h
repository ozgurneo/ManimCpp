#pragma once
#include <string>
#include <vector>

namespace mc {

// A script made by the Manimizer (tools/manimize.py) ends in a comment block: the script flattened, compressed, for opening
// it without Python. True when `script` has one that belongs to the text above it (its checksum fits) and holds `scene`
// (empty: the first scene). `code` is then the flattened script, its tables (BakedTable) are registered, and `notes` are
// what could not be flattened when the block was made.
bool read_manimized(const std::string& script, const std::string& scene, std::string& code, std::vector<std::string>& notes);

// The two steps of unpacking the block, for the tests. Both throw std::runtime_error on data that is damaged.
std::string base64_decode(const std::string& text);         // other characters than base64's are skipped
std::string zlib_inflate(const std::string& data, size_t limit = (size_t)1 << 30);

}  // namespace mc
