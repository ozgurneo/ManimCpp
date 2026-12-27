#include "image_file.h"

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <stdexcept>
#include <utility>

namespace mc {
namespace {

[[noreturn]] void fail(const char* why) { throw std::runtime_error(why); }

// ---- JPEG: baseline and progressive, Huffman coded, 8 bits. IDCT, upsampling and colours use the integer arithmetic of libjpeg(-turbo).
const int ZIGZAG[64] = {0,  1,  8,  16, 9,  2,  3,  10, 17, 24, 32, 25, 18, 11, 4,  5,  12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13, 6,  7,  14, 21, 28,
                        35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51, 58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63};

struct Huffman {
    int mincode[18] = {}, maxcode[18] = {}, valptr[18] = {};  // by code length
    uint8_t values[256] = {};
    bool set = false;
};

struct Component {
    int id = 0, h = 1, v = 1, tq = 0, td = 0, ta = 0, pred = 0;
    int width = 0, height = 0;            // samples (downsampled_width, downsampled_height)
    int blocks_w = 0, blocks_h = 0;       // blocks of a scan of its own
    int stride_blocks = 0, rows_blocks = 0;  // blocks with the padding of whole MCUs
    std::vector<int16_t> coef;
    std::vector<uint8_t> samples;         // stride_blocks * 8 wide
};

class Jpeg {
    const uint8_t* d;
    size_t n, i = 2;
    int quant[4][64] = {};
    Huffman dc[4], ac[4];
    std::vector<Component> comp;
    int width = 0, height = 0, hmax = 1, vmax = 1, restart = 0, adobe = -1, eobrun = 0;
    bool progressive = false, jfif = false;
    uint32_t bits = 0;
    int nbits = 0;
    bool marker_hit = false;

    int u8(size_t k) const { return k < n ? d[k] : 0; }
    int u16(size_t k) const { return u8(k) << 8 | u8(k + 1); }

    int bit() {
        if (!nbits) {
            int b = 0;
            if (!marker_hit && i < n) {
                b = d[i];
                if (b == 0xFF) {
                    if (u8(i + 1) == 0) i += 2;
                    else { marker_hit = true; b = 0; }  // the data ends early: zeros, as libjpeg does
                } else ++i;
            }
            bits = (uint32_t)b;
            nbits = 8;
        }
        return bits >> --nbits & 1;
    }
    int receive(int s) { int v = 0; while (s--) v = v << 1 | bit(); return v; }
    static int extend(int v, int s) { return s && v < 1 << (s - 1) ? v - (1 << s) + 1 : v; }
    int decode(const Huffman& h) {
        int code = 0;
        for (int l = 1; l <= 16; ++l) {
            code = code << 1 | bit();
            if (h.maxcode[l] >= 0 && code <= h.maxcode[l] && code >= h.mincode[l]) return h.values[(h.valptr[l] + code - h.mincode[l]) & 255];
        }
        return 0;
    }

    void tables(int marker, size_t p, size_t end) {
        if (marker == 0xDB) {
            while (p < end) {
                int pq = u8(p) >> 4, tq = u8(p) & 3;
                ++p;
                for (int k = 0; k < 64; ++k) { quant[tq][ZIGZAG[k]] = pq ? u16(p) : u8(p); p += pq ? 2 : 1; }
            }
        } else {
            while (p + 17 <= end) {
                Huffman& h = (u8(p) >> 4 ? ac : dc)[u8(p) & 3];
                int code = 0, at = 0;
                for (int l = 1; l <= 16; ++l) {
                    int count = u8(p + l);
                    h.valptr[l] = at; h.mincode[l] = code;
                    h.maxcode[l] = count ? code + count - 1 : -1;
                    at += count;
                    code = (code + count) << 1;
                }
                if (at > 256) fail("a broken JPEG file");
                p += 17;
                for (int k = 0; k < at; ++k) h.values[k] = (uint8_t)u8(p + k);
                p += (size_t)at;
                h.set = true;
            }
        }
    }

    void frame(size_t p) {
        if (u8(p) != 8) fail("a JPEG file with more than 8 bits per colour");
        height = u16(p + 1); width = u16(p + 3);
        int count = u8(p + 5);
        if (!width || !height || !count || count > 4) fail("a broken JPEG file");
        if (count != 1 && count != 3) fail("a CMYK JPEG file");
        comp.assign((size_t)count, Component());
        for (int k = 0; k < count; ++k) {
            Component& c = comp[(size_t)k];
            c.id = u8(p + 6 + 3 * k); c.h = u8(p + 7 + 3 * k) >> 4; c.v = u8(p + 7 + 3 * k) & 15; c.tq = u8(p + 8 + 3 * k) & 3;
            if (c.h < 1 || c.h > 4 || c.v < 1 || c.v > 4) fail("a broken JPEG file");
            hmax = std::max(hmax, c.h); vmax = std::max(vmax, c.v);
        }
        const int mx = (width + 8 * hmax - 1) / (8 * hmax), my = (height + 8 * vmax - 1) / (8 * vmax);
        for (auto& c : comp) {
            if (hmax % c.h || vmax % c.v) fail("a JPEG file with unusual sampling");
            c.width = (width * c.h + hmax - 1) / hmax; c.height = (height * c.v + vmax - 1) / vmax;
            c.blocks_w = (c.width + 7) / 8; c.blocks_h = (c.height + 7) / 8;
            c.stride_blocks = mx * c.h; c.rows_blocks = my * c.v;
            c.coef.assign((size_t)c.stride_blocks * c.rows_blocks * 64, 0);
        }
    }

    void block(Component& c, int16_t* b, int ss, int se, int ah, int al) {
        if (!progressive) {
            int s = decode(dc[c.td]);
            c.pred += extend(receive(s & 15), s & 15);
            b[0] = (int16_t)c.pred;
            for (int k = 1; k < 64; ++k) {
                int rs = decode(ac[c.ta]), r = rs >> 4;
                s = rs & 15;
                if (!s) { if (r != 15) break; k += 15; continue; }
                k += r;
                int v = extend(receive(s), s);
                if (k < 64) b[ZIGZAG[k]] = (int16_t)v;
            }
        } else if (ss == 0) {
            if (ah == 0) {
                int s = decode(dc[c.td]) & 15;
                c.pred += extend(receive(s), s);
                b[0] = (int16_t)(c.pred * (1 << al));
            } else if (bit()) b[0] = (int16_t)(b[0] | 1 << al);
        } else if (ah == 0) {
            if (eobrun) { --eobrun; return; }
            for (int k = ss; k <= se; ++k) {
                int rs = decode(ac[c.ta]), r = rs >> 4, s = rs & 15;
                if (!s) {
                    if (r != 15) { eobrun = (1 << r) - 1; if (r) eobrun += receive(r); break; }
                    k += 15;
                    continue;
                }
                k += r;
                int v = extend(receive(s), s);
                if (k < 64) b[ZIGZAG[k]] = (int16_t)(v * (1 << al));
            }
        } else {
            const int p1 = 1 << al, m1 = -p1;
            auto refine = [&](int16_t& v) { if (bit() && !(v & p1)) v = (int16_t)(v + (v >= 0 ? p1 : m1)); };
            int k = ss;
            if (!eobrun)
                for (; k <= se; ++k) {
                    int rs = decode(ac[c.ta]), r = rs >> 4, s = rs & 15, v = 0;
                    if (s) v = bit() ? p1 : m1;
                    else if (r != 15) { eobrun = 1 << r; if (r) eobrun += receive(r); break; }
                    for (; k <= se; ++k) {
                        int16_t& at = b[ZIGZAG[k]];
                        if (at) refine(at);
                        else if (--r < 0) break;
                    }
                    if (v && k < 64) b[ZIGZAG[k]] = (int16_t)v;
                }
            if (eobrun) {
                for (; k <= se; ++k) if (int16_t& at = b[ZIGZAG[k]]) refine(at);
                --eobrun;
            }
        }
    }

    void scan(size_t p) {
        int count = u8(p++);
        std::vector<Component*> in;
        for (int k = 0; k < count; ++k, p += 2)
            for (auto& c : comp) if (c.id == u8(p)) { c.td = u8(p + 1) >> 4 & 3; c.ta = u8(p + 1) & 3; in.push_back(&c); break; }
        if (in.empty()) fail("a broken JPEG file");
        const int ss = u8(p), se = std::min(63, u8(p + 1)), ah = u8(p + 2) >> 4, al = u8(p + 2) & 15;
        const bool alone = in.size() == 1;
        const int mx = alone ? in[0]->blocks_w : in[0]->stride_blocks / in[0]->h, my = alone ? in[0]->blocks_h : in[0]->rows_blocks / in[0]->v;
        auto reset = [&] { nbits = 0; marker_hit = false; eobrun = 0; for (auto* c : in) c->pred = 0; };
        reset();
        int left = restart;
        for (int y = 0; y < my; ++y)
            for (int x = 0; x < mx; ++x) {
                if (restart && left-- == 0) {
                    while (i + 1 < n && !(d[i] == 0xFF && d[i + 1] >= 0xD0 && d[i + 1] <= 0xD7)) {
                        if (d[i] == 0xFF && d[i + 1] != 0 && d[i + 1] != 0xFF) break;
                        ++i;
                    }
                    if (u8(i) == 0xFF && u8(i + 1) >= 0xD0 && u8(i + 1) <= 0xD7) i += 2;
                    reset();
                    left = restart - 1;
                }
                for (auto* c : in)
                    for (int v = 0; v < (alone ? 1 : c->v); ++v)
                        for (int h = 0; h < (alone ? 1 : c->h); ++h) {
                            const size_t at = alone ? (size_t)y * c->stride_blocks + x : (size_t)(y * c->v + v) * c->stride_blocks + x * c->h + h;
                            block(*c, &c->coef[at * 64], ss, se, ah, al);
                        }
            }
    }

    static void idct(const int16_t* in, const int* q, uint8_t* out, size_t stride) {  // jidctint.c, jpeg_idct_islow
        int64_t w[64];
        auto pass = [](const int64_t* s, int64_t* o, size_t step, int shift) {
            const int64_t half = (int64_t)1 << (shift - 1);
            int64_t z1 = (s[2] + s[6]) * 4433, t2 = z1 - s[6] * 15137, t3 = z1 + s[2] * 6270;
            int64_t t0 = (s[0] + s[4]) * 8192, t1 = (s[0] - s[4]) * 8192;
            const int64_t t10 = t0 + t3, t13 = t0 - t3, t11 = t1 + t2, t12 = t1 - t2;
            t0 = s[7]; t1 = s[5]; t2 = s[3]; t3 = s[1];
            z1 = t0 + t3;
            int64_t z2 = t1 + t2, z3 = t0 + t2, z4 = t1 + t3;
            const int64_t z5 = (z3 + z4) * 9633;
            t0 *= 2446; t1 *= 16819; t2 *= 25172; t3 *= 12299;
            z1 *= -7373; z2 *= -20995; z3 = z3 * -16069 + z5; z4 = z4 * -3196 + z5;
            t0 += z1 + z3; t1 += z2 + z4; t2 += z2 + z3; t3 += z1 + z4;
            const int64_t r[8] = {t10 + t3, t11 + t2, t12 + t1, t13 + t0, t13 - t0, t12 - t1, t11 - t2, t10 - t3};
            for (size_t k = 0; k < 8; ++k) o[k * step] = (r[k] + half) >> shift;
        };
        int64_t s[8];
        for (size_t x = 0; x < 8; ++x) {
            for (size_t k = 0; k < 8; ++k) s[k] = (int64_t)in[k * 8 + x] * q[k * 8 + x];
            pass(s, w + x, 8, 11);
        }
        for (size_t y = 0; y < 8; ++y) {
            pass(w + y * 8, s, 1, 18);
            for (size_t x = 0; x < 8; ++x) out[y * stride + x] = (uint8_t)std::clamp<int64_t>(s[x] + 128, 0, 255);
        }
    }

    // jdsample.c: a component in the size of the picture (the triangle filter for 2:1, plain copies otherwise)
    std::vector<uint8_t> upsample(const Component& c) const {
        const int fx = hmax / c.h, fy = vmax / c.v;
        const size_t stride = (size_t)c.stride_blocks * 8, w = (size_t)c.width;
        std::vector<uint8_t> out((size_t)width * height);
        std::vector<int> sum(w);
        std::vector<uint8_t> line(w * (size_t)fx + 2);
        const bool fancy_h = fx == 2 && w > 2;
        for (int y = 0; y < height; ++y) {
            const int sy = y / fy;
            const uint8_t* row = &c.samples[(size_t)sy * stride];
            const uint8_t* near_row = &c.samples[(size_t)std::clamp(y % fy == 0 ? sy - 1 : sy + 1, 0, c.height - 1) * stride];
            if (fancy_h && fy == 1) {
                for (size_t x = 0; x < w; ++x) {
                    line[2 * x] = (uint8_t)(x ? (row[x] * 3 + row[x - 1] + 1) >> 2 : row[x]);
                    line[2 * x + 1] = (uint8_t)(x + 1 < w ? (row[x] * 3 + row[x + 1] + 2) >> 2 : row[x]);
                }
            } else if (fancy_h && fy == 2) {
                for (size_t x = 0; x < w; ++x) sum[x] = row[x] * 3 + near_row[x];
                for (size_t x = 0; x < w; ++x) {
                    line[2 * x] = (uint8_t)(x ? (sum[x] * 3 + sum[x - 1] + 8) >> 4 : (sum[x] * 4 + 8) >> 4);
                    line[2 * x + 1] = (uint8_t)(x + 1 < w ? (sum[x] * 3 + sum[x + 1] + 7) >> 4 : (sum[x] * 4 + 7) >> 4);
                }
            } else if (fx == 1 && fy == 2) {
                for (size_t x = 0; x < w; ++x) line[x] = (uint8_t)((row[x] * 3 + near_row[x] + (y % 2 ? 2 : 1)) >> 2);
            } else for (size_t x = 0; x < w * (size_t)fx; ++x) line[x] = row[x / (size_t)fx];
            std::memcpy(&out[(size_t)y * width], line.data(), (size_t)width);
        }
        return out;
    }

public:
    explicit Jpeg(const std::string& s) : d(reinterpret_cast<const uint8_t*>(s.data())), n(s.size()) {}

    RasterImage read() {
        while (i + 3 < n) {
            if (d[i] != 0xFF || d[i + 1] == 0xFF || d[i + 1] == 0) { ++i; continue; }
            const int marker = d[i + 1];
            i += 2;
            if (marker == 0xD9) break;
            if (marker >= 0xD0 && marker <= 0xD8) continue;
            const size_t p = i + 2, end = std::min(n, i + (size_t)u16(i));
            i = std::max(end, p);
            if (marker == 0xDB || marker == 0xC4) tables(marker, p, end);
            else if (marker == 0xC0 || marker == 0xC1 || marker == 0xC2) { progressive = marker == 0xC2; frame(p); }
            else if (marker >= 0xC3 && marker <= 0xCF) fail("a JPEG file of an unusual kind");
            else if (marker == 0xDD) restart = u16(p);
            else if (marker == 0xE0 && n > p + 4 && std::memcmp(d + p, "JFIF", 4) == 0) jfif = true;
            else if (marker == 0xEE && n > p + 11 && std::memcmp(d + p, "Adobe", 5) == 0) adobe = u8(p + 11);
            else if (marker == 0xDA) { if (comp.empty()) fail("a broken JPEG file"); scan(p); }
        }
        if (comp.empty()) fail("a broken JPEG file");
        std::vector<std::vector<uint8_t>> plane;
        for (auto& c : comp) {
            const size_t stride = (size_t)c.stride_blocks * 8;
            c.samples.assign(stride * c.rows_blocks * 8, 0);
            for (int y = 0; y < c.rows_blocks; ++y)
                for (int x = 0; x < c.stride_blocks; ++x)
                    idct(&c.coef[((size_t)y * c.stride_blocks + x) * 64], quant[c.tq], &c.samples[(size_t)y * 8 * stride + (size_t)x * 8], stride);
            plane.push_back(upsample(c));
        }
        // default_decompress_parms: YCbCr unless the file says RGB (an Adobe marker with 0, or components named R, G, B)
        const bool rgb = comp.size() == 3 && !jfif && (adobe == 0 || (adobe < 0 && comp[0].id == 'R' && comp[1].id == 'G' && comp[2].id == 'B'));
        RasterImage out;
        out.width = width; out.height = height;
        out.rgba.resize((size_t)width * height * 4);
        for (size_t k = 0; k < (size_t)width * height; ++k) {
            uint8_t* px = &out.rgba[k * 4];
            px[3] = 255;
            if (comp.size() == 1) { px[0] = px[1] = px[2] = plane[0][k]; continue; }
            if (rgb) { for (size_t ch = 0; ch < 3; ++ch) px[ch] = plane[ch][k]; continue; }
            const int64_t y = plane[0][k], cb = plane[1][k] - 128, cr = plane[2][k] - 128;  // jdcolor.c
            px[0] = (uint8_t)std::clamp<int64_t>(y + ((91881 * cr + 32768) >> 16), 0, 255);
            px[1] = (uint8_t)std::clamp<int64_t>(y + ((-22554 * cb - 46802 * cr + 32768) >> 16), 0, 255);
            px[2] = (uint8_t)std::clamp<int64_t>(y + ((116130 * cb + 32768) >> 16), 0, 255);
        }
        return out;
    }
};

// ---- GIF: the first frame
RasterImage read_gif(const std::string& s) {
    auto u8 = [&](size_t k) { return k < s.size() ? (int)(uint8_t)s[k] : 0; };
    auto u16 = [&](size_t k) { return u8(k) | u8(k + 1) << 8; };
    RasterImage out;
    out.width = u16(6); out.height = u16(8);
    size_t i = 13, global = 13;
    const int flags = u8(10);
    if (flags & 128) i += (size_t)3 << ((flags & 7) + 1);
    int transparent = -1;
    while (i < s.size() && u8(i) == 0x21) {  // extensions
        if (u8(i + 1) == 0xF9 && (u8(i + 3) & 1)) transparent = u8(i + 6);
        i += 2;
        while (u8(i)) i += (size_t)u8(i) + 1;
        ++i;
    }
    if (u8(i) != 0x2C || !out.width || !out.height) fail("a broken GIF file");
    const int x0 = u16(i + 1), y0 = u16(i + 3), w = u16(i + 5), h = u16(i + 7), local = u8(i + 9);
    i += 10;
    size_t table = global;
    if (local & 128) { table = i; i += (size_t)3 << ((local & 7) + 1); }
    const int min_size = u8(i++);
    if (min_size < 1 || min_size > 11 || !w || !h) fail("a broken GIF file");
    std::string data;
    while (int len = u8(i)) { data += s.substr(std::min(s.size(), i + 1), (size_t)len); i += (size_t)len + 1; }
    std::vector<int> prefix(4096), length(4096);
    std::vector<uint8_t> last(4096), index;
    const int clear = 1 << min_size;
    for (int k = 0; k < clear; ++k) { last[(size_t)k] = (uint8_t)k; length[(size_t)k] = 1; }
    int size = min_size + 1, next = clear + 2, prev = -1;
    size_t at = 0;
    auto first_of = [&](int c) { while (length[(size_t)c] > 1) c = prefix[(size_t)c]; return last[(size_t)c]; };
    while (at + (size_t)size <= data.size() * 8 && index.size() < (size_t)w * h) {
        int code = 0;
        for (int k = 0; k < size; ++k, ++at) code |= ((uint8_t)data[at / 8] >> (at % 8) & 1) << k;
        if (code == clear) { size = min_size + 1; next = clear + 2; prev = -1; continue; }
        if (code == clear + 1) break;
        if (code > next || (code == next && prev < 0) || (code >= clear && prev < 0)) break;
        if (prev >= 0 && next < 4096) {
            prefix[(size_t)next] = prev; length[(size_t)next] = length[(size_t)prev] + 1;
            last[(size_t)next] = first_of(code == next ? prev : code);
            ++next;
            if (next == 1 << size && size < 12) ++size;
        }
        const size_t len = (size_t)length[(size_t)code], from = index.size();
        index.resize(from + len);
        for (int c = code, k = (int)len - 1; k >= 0; --k) { index[from + (size_t)k] = last[(size_t)c]; if (k) c = prefix[(size_t)c]; }
        prev = code;
    }
    index.resize((size_t)w * h);
    auto put = [&](int x, int y, int c) {
        if (x < 0 || y < 0 || x >= out.width || y >= out.height) return;
        uint8_t* px = &out.rgba[((size_t)y * out.width + x) * 4];
        for (size_t k = 0; k < 3; ++k) px[k] = (uint8_t)u8(table + 3 * (size_t)c + k);
        px[3] = c == transparent ? 0 : 255;
    };
    out.rgba.assign((size_t)out.width * out.height * 4, 0);
    if (w < out.width || h < out.height || x0 || y0)
        for (int y = 0; y < out.height; ++y) for (int x = 0; x < out.width; ++x) put(x, y, transparent >= 0 ? transparent : u8(11));
    int row = 0;
    auto emit = [&](int y) { for (int x = 0; x < w; ++x) put(x0 + x, y0 + y, index[(size_t)row * w + x]); ++row; };
    if (local & 64) { for (auto& p : {std::pair<int, int>{0, 8}, {4, 8}, {2, 4}, {1, 2}}) for (int y = p.first; y < h; y += p.second) emit(y); }
    else for (int y = 0; y < h; ++y) emit(y);
    return out;
}

// ---- BMP: 1, 4, 8, 24 and 32 bits without compression
RasterImage read_bmp(const std::string& s) {
    auto u8 = [&](size_t k) { return k < s.size() ? (uint32_t)(uint8_t)s[k] : 0u; };
    auto u32 = [&](size_t k) { return u8(k) | u8(k + 1) << 8 | u8(k + 2) << 16 | u8(k + 3) << 24; };
    const uint32_t start = u32(10), header = u32(14), bpp = u8(28) | u8(29) << 8, packing = u32(30);
    const int w = (int)u32(18), hh = (int)u32(22), h = hh < 0 ? -hh : hh;
    if (header < 40 || w <= 0 || h <= 0 || w > 65535 || h > 65535 || (packing != 0 && !(packing == 3 && bpp == 32))) fail("a BMP file of an unusual kind");
    if (bpp != 1 && bpp != 4 && bpp != 8 && bpp != 24 && bpp != 32) fail("a BMP file of an unusual kind");
    RasterImage out;
    out.width = w; out.height = h;
    out.rgba.resize((size_t)w * h * 4);
    const size_t stride = ((size_t)w * bpp + 31) / 32 * 4;
    const bool alpha = bpp == 32 && packing == 3 && header >= 56 && u32(66) == 0xFF000000u;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const size_t row = start + (size_t)(hh < 0 ? y : h - 1 - y) * stride;
            uint8_t* px = &out.rgba[((size_t)y * w + x) * 4];
            size_t at = row + (size_t)x * bpp / 8;
            px[3] = alpha ? (uint8_t)u8(at + 3) : 255;
            if (bpp < 24) at = 14 + (size_t)header + 4 * (size_t)(u8(at) >> (8 - bpp - (size_t)x * bpp % 8) & ((1u << bpp) - 1));
            px[0] = (uint8_t)u8(at + 2); px[1] = (uint8_t)u8(at + 1); px[2] = (uint8_t)u8(at);
        }
    return out;
}

}  // namespace

RasterImage decode_image(const std::string& b) {
    if (b.size() > 4 && (uint8_t)b[0] == 0xFF && (uint8_t)b[1] == 0xD8) return Jpeg(b).read();
    if (b.compare(0, 4, "GIF8") == 0) return read_gif(b);
    if (b.compare(0, 2, "BM") == 0) return read_bmp(b);
    fail("not a PNG, JPEG, GIF or BMP file");
}

}  // namespace mc
