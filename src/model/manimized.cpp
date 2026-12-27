#include "manimized.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <nlohmann/json.hpp>
#include <stdexcept>

#include "project.h"
#include "registry.h"

namespace mc {

namespace {
const char* const kBegin = "\n# >>> manimcpp";
const char* const kEnd = "\n# <<< manimcpp";

uint32_t crc32_of(const std::string& s) {
    uint32_t c = 0xFFFFFFFFu;
    for (unsigned char ch : s) {
        c ^= ch;
        for (int k = 0; k < 8; ++k) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u)));
    }
    return ~c;
}

// Deflate (RFC 1951), only unpacking.
class Inflater {
public:
    Inflater(const std::string& data, size_t start, size_t limit) : s_(data), at_(start), limit_(limit) {}
    std::string run() {
        for (bool last = false; !last;) {
            last = bits(1) != 0;
            int type = bits(2);
            if (type == 0) stored();
            else if (type == 1) { fixed(); codes(); }
            else if (type == 2) { dynamic(); codes(); }
            else fail();
        }
        return std::move(out_);
    }

private:
    struct Huffman { int count[16] = {0}; std::vector<int> symbol; };
    const std::string& s_;
    size_t at_, limit_;
    uint32_t held_ = 0;
    int held_bits_ = 0;
    std::string out_;
    Huffman lengths_, distances_;

    [[noreturn]] static void fail() { throw std::runtime_error("the packed data is damaged"); }
    int byte() { if (at_ >= s_.size()) fail(); return (unsigned char)s_[at_++]; }
    int bits(int n) {
        while (held_bits_ < n) { held_ |= (uint32_t)byte() << held_bits_; held_bits_ += 8; }
        int v = (int)(held_ & ((1u << n) - 1u));
        held_ >>= n;
        held_bits_ -= n;
        return v;
    }
    void put(char c) { if (out_.size() >= limit_) throw std::runtime_error("the packed data is too large"); out_ += c; }
    static Huffman table(const std::vector<int>& len) {
        Huffman h;
        for (int l : len) ++h.count[l];
        h.count[0] = 0;
        int offset[16] = {0};
        for (int l = 1; l < 15; ++l) offset[l + 1] = offset[l] + h.count[l];
        h.symbol.assign(len.size(), 0);
        for (size_t k = 0; k < len.size(); ++k) if (len[k]) h.symbol[(size_t)offset[len[k]]++] = (int)k;
        return h;
    }
    int decode(const Huffman& h) {
        int code = 0, first = 0, index = 0;
        for (int l = 1; l <= 15; ++l) {
            code |= bits(1);
            int count = h.count[l];
            if (code - count < first) {
                size_t at = (size_t)(index + (code - first));
                if (at >= h.symbol.size()) fail();
                return h.symbol[at];
            }
            index += count;
            first = (first + count) << 1;
            code <<= 1;
        }
        fail();
    }
    void stored() {
        held_ = 0;
        held_bits_ = 0;
        int n = byte();
        n |= byte() << 8;
        byte();
        byte();
        while (n-- > 0) put((char)byte());
    }
    void fixed() {
        std::vector<int> len(288, 8);
        for (size_t k = 144; k < 256; ++k) len[k] = 9;
        for (size_t k = 256; k < 280; ++k) len[k] = 7;
        lengths_ = table(len);
        distances_ = table(std::vector<int>(30, 5));
    }
    void dynamic() {
        static const int order[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
        size_t nlen = (size_t)bits(5) + 257, ndist = (size_t)bits(5) + 1, ncode = (size_t)bits(4) + 4;
        std::vector<int> len(19, 0);
        for (size_t k = 0; k < ncode; ++k) len[(size_t)order[k]] = bits(3);
        Huffman h = table(len);
        len.clear();
        while (len.size() < nlen + ndist) {
            int sym = decode(h), repeat = 1, value = sym;
            if (sym == 16) { if (len.empty()) fail(); value = len.back(); repeat = 3 + bits(2); }
            else if (sym == 17) { value = 0; repeat = 3 + bits(3); }
            else if (sym == 18) { value = 0; repeat = 11 + bits(7); }
            for (; repeat > 0; --repeat) len.push_back(value);
        }
        if (len.size() != nlen + ndist) fail();
        lengths_ = table(std::vector<int>(len.begin(), len.begin() + (std::ptrdiff_t)nlen));
        distances_ = table(std::vector<int>(len.begin() + (std::ptrdiff_t)nlen, len.end()));
    }
    void codes() {
        static const int lbase[29] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
        static const int lextra[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
        static const int dbase[30] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145,
                                      8193, 12289, 16385, 24577};
        static const int dextra[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
        for (;;) {
            int sym = decode(lengths_);
            if (sym < 256) { put((char)sym); continue; }
            if (sym == 256) return;
            sym -= 257;
            if (sym >= 29) fail();
            int n = lbase[sym] + bits(lextra[sym]);
            int d = decode(distances_);
            if (d >= 30) fail();
            size_t back = (size_t)(dbase[d] + bits(dextra[d]));
            if (back > out_.size()) fail();
            for (; n > 0; --n) put(out_[out_.size() - back]);
        }
    }
};

// A table of curves: whole numbers, each row the difference to the one before (packed_table in tools/manimize.py)
BakedTable unpack_table(const nlohmann::json& t) {
    BakedTable table;
    table.keys = t.at("keys").get<std::vector<double>>();
    if (!t.contains("curves")) { table.rows = t.at("rows").get<std::vector<std::string>>(); return table; }
    const std::string call = t.at("axes").get<std::string>() + ".c2p(";
    const double sx = std::pow(10.0, t.at("digits").at(0).get<int>()), sy = std::pow(10.0, t.at("digits").at(1).get<int>());
    std::vector<long long> x, y;
    for (auto& row : t.at("curves")) {
        auto dx = row.at(0).get<std::vector<long long>>(), dy = row.at(1).get<std::vector<long long>>();
        if (dx.size() != dy.size()) throw std::runtime_error("the packed data is damaged");
        if (dx.size() == x.size()) for (size_t k = 0; k < x.size(); ++k) { x[k] += dx[k]; y[k] += dy[k]; }
        else { x = dx; y = dy; }
        std::string text = "(mob.set_points_as_corners([";
        char buf[80];
        for (size_t k = 0; k < x.size(); ++k) {
            std::snprintf(buf, sizeof buf, "%.10g, %.10g)", (double)x[k] / sx, (double)y[k] / sy);
            text += (k ? ", " : "") + call + buf;
        }
        table.rows.push_back(text + "]))");
    }
    return table;
}
}  // namespace

std::string base64_decode(const std::string& text) {
    std::string out;
    uint32_t held = 0;
    int n = 0;
    for (char c : text) {
        int v = c >= 'A' && c <= 'Z' ? c - 'A' : c >= 'a' && c <= 'z' ? c - 'a' + 26 : c >= '0' && c <= '9' ? c - '0' + 52 : c == '+' ? 62 : c == '/' ? 63 : -1;
        if (v < 0) continue;
        held = (held << 6) | (uint32_t)v;
        n += 6;
        if (n >= 8) { n -= 8; out += (char)((held >> n) & 0xFFu); }
    }
    return out;
}

std::string zlib_inflate(const std::string& data, size_t limit) {
    if (data.size() < 6 || (data[0] & 0x0F) != 8) throw std::runtime_error("the packed data is damaged");
    std::string out = Inflater(data, 2, limit).run();
    uint32_t a = 1, b = 0;  // Adler-32 at the end
    for (unsigned char c : out) { a = (a + c) % 65521u; b = (b + a) % 65521u; }
    uint32_t want = 0;
    for (size_t k = data.size() - 4; k < data.size(); ++k) want = (want << 8) | (unsigned char)data[k];
    if (want != ((b << 16) | a)) throw std::runtime_error("the packed data is damaged");
    return out;
}

bool read_manimized(const std::string& script, const std::string& scene, std::string& code, std::vector<std::string>& notes) {
    size_t at = script.rfind(kBegin);
    if (at == std::string::npos) return false;
    // the checksum line "# 1 0123abcd" follows the comment; the packed lines follow it
    size_t version = script.find("\n# 1 ", at + 1), end = script.find(kEnd, at + 1);
    if (version == std::string::npos || end == std::string::npos || version > end) return false;
    std::string above;
    // (a byte order mark is an editor's, not a change)
    for (size_t k = script.compare(0, 3, "\xEF\xBB\xBF") == 0 ? 3 : 0; k <= at; ++k) if (script[k] != '\r') above += script[k];
    while (!above.empty() && (above.back() == '\n' || above.back() == ' ' || above.back() == '\t')) above.pop_back();
    if ((uint32_t)std::strtoul(script.c_str() + version + 5, nullptr, 16) != crc32_of(above)) return false;
    size_t data = script.find('\n', version + 1);
    if (data == std::string::npos || data > end) return false;
    try {
        auto j = nlohmann::json::parse(zlib_inflate(base64_decode(script.substr(data, end - data))));
        std::string name = scene;
        if (name.empty()) for (auto& s : python_scenes(above)) if (j.at("scenes").contains(s)) { name = s; break; }
        if (!j.at("scenes").contains(name)) return false;
        auto& s = j["scenes"][name];
        std::vector<std::pair<std::string, BakedTable>> tables;
        for (auto& [id, t] : s.at("tables").items()) tables.emplace_back(id, unpack_table(t));
        code = s.at("text").get<std::string>();
        notes = s.at("notes").get<std::vector<std::string>>();
        for (auto& [id, t] : tables) if (!t.keys.empty() && t.keys.size() == t.rows.size()) add_baked_table(id, std::move(t));
        return true;
    } catch (std::exception&) { return false; }  // (as if there were no block: the script is read the usual way)
}

}  // namespace mc
