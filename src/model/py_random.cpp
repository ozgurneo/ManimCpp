#include "py_random.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <set>

#include "core/math.h"

namespace mc::py {
namespace {

// The Mersenne twister (MT19937), as Python's _randommodule.c and numpy's _mt19937 use it
struct Twister {
    uint32_t s[624] = {};
    int at = 624;
    void init(uint32_t seed) {
        s[0] = seed;
        for (uint32_t k = 1; k < 624; ++k) s[k] = 1812433253u * (s[k - 1] ^ (s[k - 1] >> 30)) + k;
        at = 624;
    }
    void init(const std::vector<uint32_t>& key) {  // init_by_array
        init(19650218u);
        size_t i = 1, j = 0;
        for (size_t k = std::max<size_t>(624, key.size()); k; --k) {
            s[i] = (s[i] ^ ((s[i - 1] ^ (s[i - 1] >> 30)) * 1664525u)) + key[j] + (uint32_t)j;
            if (++i >= 624) { s[0] = s[623]; i = 1; }
            if (++j >= key.size()) j = 0;
        }
        for (size_t k = 623; k; --k) {
            s[i] = (s[i] ^ ((s[i - 1] ^ (s[i - 1] >> 30)) * 1566083941u)) - (uint32_t)i;
            if (++i >= 624) { s[0] = s[623]; i = 1; }
        }
        s[0] = 0x80000000u;
    }
    uint32_t next() {
        if (at >= 624) {
            for (int k = 0; k < 624; ++k) {
                uint32_t y = (s[k] & 0x80000000u) | (s[(k + 1) % 624] & 0x7fffffffu);
                s[k] = s[(k + 397) % 624] ^ (y >> 1) ^ (y & 1 ? 0x9908b0dfu : 0u);
            }
            at = 0;
        }
        uint32_t y = s[at++];
        y ^= y >> 11;
        y ^= (y << 7) & 0x9d2c5680u;
        y ^= (y << 15) & 0xefc60000u;
        return y ^ (y >> 18);
    }
    double real() { uint32_t a = next() >> 5, b = next() >> 6; return (a * 67108864.0 + b) / 9007199254740992.0; }
};

std::string sha512(const std::string& text) {  // random.seed("text") adds the digest to the text
    static const uint64_t K[80] = {
        0x428a2f98d728ae22, 0x7137449123ef65cd, 0xb5c0fbcfec4d3b2f, 0xe9b5dba58189dbbc, 0x3956c25bf348b538, 0x59f111f1b605d019, 0x923f82a4af194f9b, 0xab1c5ed5da6d8118,
        0xd807aa98a3030242, 0x12835b0145706fbe, 0x243185be4ee4b28c, 0x550c7dc3d5ffb4e2, 0x72be5d74f27b896f, 0x80deb1fe3b1696b1, 0x9bdc06a725c71235, 0xc19bf174cf692694,
        0xe49b69c19ef14ad2, 0xefbe4786384f25e3, 0x0fc19dc68b8cd5b5, 0x240ca1cc77ac9c65, 0x2de92c6f592b0275, 0x4a7484aa6ea6e483, 0x5cb0a9dcbd41fbd4, 0x76f988da831153b5,
        0x983e5152ee66dfab, 0xa831c66d2db43210, 0xb00327c898fb213f, 0xbf597fc7beef0ee4, 0xc6e00bf33da88fc2, 0xd5a79147930aa725, 0x06ca6351e003826f, 0x142929670a0e6e70,
        0x27b70a8546d22ffc, 0x2e1b21385c26c926, 0x4d2c6dfc5ac42aed, 0x53380d139d95b3df, 0x650a73548baf63de, 0x766a0abb3c77b2a8, 0x81c2c92e47edaee6, 0x92722c851482353b,
        0xa2bfe8a14cf10364, 0xa81a664bbc423001, 0xc24b8b70d0f89791, 0xc76c51a30654be30, 0xd192e819d6ef5218, 0xd69906245565a910, 0xf40e35855771202a, 0x106aa07032bbd1b8,
        0x19a4c116b8d2d0c8, 0x1e376c085141ab53, 0x2748774cdf8eeb99, 0x34b0bcb5e19b48a8, 0x391c0cb3c5c95a63, 0x4ed8aa4ae3418acb, 0x5b9cca4f7763e373, 0x682e6ff3d6b2b8a3,
        0x748f82ee5defb2fc, 0x78a5636f43172f60, 0x84c87814a1f0ab72, 0x8cc702081a6439ec, 0x90befffa23631e28, 0xa4506cebde82bde9, 0xbef9a3f7b2c67915, 0xc67178f2e372532b,
        0xca273eceea26619c, 0xd186b8c721c0c207, 0xeada7dd6cde0eb1e, 0xf57d4f7fee6ed178, 0x06f067aa72176fba, 0x0a637dc5a2c898a6, 0x113f9804bef90dae, 0x1b710b35131c471b,
        0x28db77f523047d84, 0x32caab7b40c72493, 0x3c9ebe0a15c9bebc, 0x431d67c49c100d4c, 0x4cc5d4becb3e42b6, 0x597f299cfc657e2a, 0x5fcb6fab3ad6faec, 0x6c44198c4a475817};
    uint64_t h[8] = {0x6a09e667f3bcc908, 0xbb67ae8584caa73b, 0x3c6ef372fe94f82b, 0xa54ff53a5f1d36f1, 0x510e527fade682d1, 0x9b05688c2b3e6c1f, 0x1f83d9abfb41bd6b, 0x5be0cd19137e2179};
    std::string m = text + '\x80';
    while (m.size() % 128 != 120) m += '\0';
    for (int k = 7; k >= 0; --k) m += (char)((uint64_t)text.size() * 8 >> (8 * k));
    auto rot = [](uint64_t x, int n) { return x >> n | x << (64 - n); };
    for (size_t p = 0; p < m.size(); p += 128) {
        uint64_t w[80], v[8];
        for (size_t k = 0; k < 16; ++k) { w[k] = 0; for (size_t j = 0; j < 8; ++j) w[k] = w[k] << 8 | (unsigned char)m[p + 8 * k + j]; }
        for (int k = 16; k < 80; ++k)
            w[k] = w[k - 16] + w[k - 7] + (rot(w[k - 15], 1) ^ rot(w[k - 15], 8) ^ w[k - 15] >> 7) + (rot(w[k - 2], 19) ^ rot(w[k - 2], 61) ^ w[k - 2] >> 6);
        std::copy(h, h + 8, v);
        for (int k = 0; k < 80; ++k) {
            uint64_t a = v[7] + (rot(v[4], 14) ^ rot(v[4], 18) ^ rot(v[4], 41)) + ((v[4] & v[5]) ^ (~v[4] & v[6])) + K[k] + w[k];
            uint64_t b = (rot(v[0], 28) ^ rot(v[0], 34) ^ rot(v[0], 39)) + ((v[0] & v[1]) ^ (v[0] & v[2]) ^ (v[1] & v[2]));
            for (int j = 7; j > 0; --j) v[j] = v[j - 1];
            v[4] += a;
            v[0] = a + b;
        }
        for (int k = 0; k < 8; ++k) h[k] += v[k];
    }
    std::string out;
    for (uint64_t x : h) for (int k = 7; k >= 0; --k) out += (char)(x >> (8 * k));
    return out;
}

uint64_t float_hash(double v) {  // hash(float) of Python, as an unsigned number
    if (!std::isfinite(v)) return std::isinf(v) ? (v > 0 ? 314159u : (uint64_t)-314159) : 0;
    const uint64_t mod = (1ull << 61) - 1;
    int e = 0;
    double m = std::frexp(v, &e);
    const bool minus = m < 0;
    m = std::fabs(m);
    uint64_t x = 0;
    while (m != 0) {
        x = ((x << 28) & mod) | x >> 33;
        m *= 268435456.0;
        e -= 28;
        uint64_t y = (uint64_t)m;
        m -= (double)y;
        x += y;
        if (x >= mod) x -= mod;
    }
    e = e >= 0 ? e % 61 : 60 - (-1 - e) % 61;
    x = ((x << e) & mod) | x >> (61 - e);
    if (minus) x = (uint64_t)0 - x;
    return x == (uint64_t)-1 ? (uint64_t)-2 : x;
}

const V* given(const V* v) { return v && v->t != T::None ? v : nullptr; }
const V& need(const Args& x, size_t at, const char* name) {
    const V* v = x.get(at, name);
    if (!v) raise("TypeError", std::string("missing the argument '") + name + "'");
    return *v;
}
double number(const Args& x, size_t at, const char* name, double fallback) { const V* v = x.get(at, name); return v ? to_real(*v) : fallback; }
double number(const Args& x, size_t at, const char* name) { return to_real(need(x, at, name)); }
void only(const Args& x, size_t most, std::initializer_list<const char*> names, const std::string& who) {
    if (x.a.size() > most) raise("TypeError", who + "() takes at most " + std::to_string(most) + " arguments");
    for (auto& kv : x.k) if (std::none_of(names.begin(), names.end(), [&](const char* n) { return kv.first == n; })) throw Unsupported(who + "(" + kv.first + "=...)");
}
size_t whole(double x) { return (size_t)std::max(0.0, x); }

}  // namespace

// ------------------------------------------------------------------------------------------------ random
struct PyRandom {
    Twister mt;
    double saved = 0;  // gauss_next
    bool has = false;
    double real() { return mt.real(); }
    uint64_t bits(int k) {  // getrandbits
        uint64_t r = 0;
        for (int at = 0; k > 0; at += 32, k -= 32) { uint64_t w = mt.next(); if (k < 32) w >>= 32 - k; r |= w << at; }
        return r;
    }
    uint64_t below(uint64_t n) {  // _randbelow_with_getrandbits
        if (!n) return 0;
        int k = 0;
        for (uint64_t m = n; m; m >>= 1) ++k;
        uint64_t r = bits(k);
        while (r >= n) r = bits(k);
        return r;
    }
    double normal() {  // normalvariate(0, 1): Kinderman and Monahan
        static const double magic = 4 * std::exp(-0.5) / std::sqrt(2.0);
        for (;;) {
            double a = real(), b = 1.0 - real(), z = magic * (a - 0.5) / b;
            if (z * z / 4.0 <= -std::log(b)) return z;
        }
    }
    double gauss() {
        if (has) { has = false; return saved; }
        double a = real() * TAU, g = std::sqrt(-2.0 * std::log(1.0 - real()));
        saved = std::sin(a) * g;
        has = true;
        return std::cos(a) * g;
    }
    double gamma(double alpha, double beta) {
        if (alpha <= 0 || beta <= 0) raise("ValueError", "gammavariate: alpha and beta must be > 0.0");
        if (alpha == 1) return -std::log(1.0 - real()) * beta;
        if (alpha > 1) {
            static const double log4 = std::log(4.0), magic = 1.0 + std::log(4.5);
            const double inv = std::sqrt(2.0 * alpha - 1.0), b = alpha - log4, c = alpha + inv;
            for (;;) {
                double u = real();
                if (!(1e-7 < u && u < 0.9999999)) continue;
                double w = 1.0 - real(), v = std::log(u / (1.0 - u)) / inv, x = alpha * std::exp(v), z = u * u * w, r = b + c * v - x;
                if (r + magic - 4.5 * z >= 0 || r >= std::log(z)) return x * beta;
            }
        }
        const double e = std::exp(1.0);
        for (;;) {
            double b = (e + alpha) / e, p = b * real(), x = p <= 1 ? std::pow(p, 1.0 / alpha) : -std::log((b - p) / alpha), u = real();
            if (p > 1 ? u <= std::pow(x, alpha - 1.0) : u <= std::exp(-x)) return x * beta;
        }
    }
    std::vector<size_t> sample(size_t n, size_t k) {
        if (k > n) raise("ValueError", "Sample larger than population or is negative");
        double set = 21;
        if (k > 5) set += std::pow(4.0, std::ceil(std::log((double)k * 3) / std::log(4.0)));
        std::vector<size_t> out(k);
        if ((double)n <= set) {
            std::vector<size_t> pool(n);
            for (size_t i = 0; i < n; ++i) pool[i] = i;
            for (size_t i = 0; i < k; ++i) { size_t j = (size_t)below(n - i); out[i] = pool[j]; pool[j] = pool[n - i - 1]; }
        } else {
            std::set<size_t> used;
            for (size_t i = 0; i < k; ++i) { size_t j; do j = (size_t)below(n); while (!used.insert(j).second); out[i] = j; }
        }
        return out;
    }
};

void random_seed(PyRandom& r, const V& seed) {
    std::vector<uint32_t> key;
    r.has = false;
    auto put = [&](uint64_t x) { key.push_back((uint32_t)x); if (x >> 32) key.push_back((uint32_t)(x >> 32)); };
    if (seed.t == T::None) put(20260518);  // (the time in Python)
    else if (seed.integer()) put(seed.i < 0 ? (uint64_t)0 - (uint64_t)seed.i : (uint64_t)seed.i);
    else if (seed.t == T::Float) put(float_hash(seed.f));
    else if (seed.t == T::Str) {
        std::string all = text(seed);
        all += sha512(all);  // a number written with the bytes, the largest first
        for (size_t k = all.size(); k > 0;) { uint32_t w = 0; for (int j = 0; j < 4 && k > 0; ++j) w |= (uint32_t)(unsigned char)all[--k] << (8 * j); key.push_back(w); }
        while (key.size() > 1 && !key.back()) key.pop_back();
    } else raise("TypeError", "The only supported seed types are: None, int, float, str, bytes, and bytearray.");
    r.mt.init(key);
}
std::shared_ptr<PyRandom> python_random(const V& seed) { auto r = std::make_shared<PyRandom>(); random_seed(*r, seed); return r; }
size_t random_below(PyRandom& r, size_t n) { return (size_t)r.below(n); }
std::vector<size_t> random_order(PyRandom& r, size_t n) {
    std::vector<size_t> p(n);
    for (size_t k = 0; k < n; ++k) p[k] = k;
    for (size_t k = n; k-- > 1;) std::swap(p[k], p[(size_t)r.below(k + 1)]);
    return p;
}

std::map<std::string, V> random_methods(const std::shared_ptr<PyRandom>& r) {
    std::map<std::string, V> m;
    auto def = [&](const char* n, std::function<V(Args&)> f) { m[n] = native(n, std::move(f)); };
    auto numbers = [&](const char* n, std::vector<std::pair<const char*, double>> ps, std::function<double(std::vector<double>&)> f) {
        const std::string name = n;
        def(n, [name, ps, f](Args& x) {
            if (x.a.size() > ps.size()) raise("TypeError", name + "() takes " + std::to_string(ps.size()) + " arguments");
            std::vector<double> v;
            for (size_t k = 0; k < ps.size(); ++k) v.push_back(std::isnan(ps[k].second) ? number(x, k, ps[k].first) : number(x, k, ps[k].first, ps[k].second));
            for (auto& kv : x.k) if (std::none_of(ps.begin(), ps.end(), [&](auto& p) { return kv.first == p.first; })) raise("TypeError", name + "() got an unexpected keyword argument '" + kv.first + "'");
            return real(f(v));
        });
    };
    const double none_ = std::nan("");
    def("seed", [r](Args& x) { if (x.a.size() > 1 || x.key("version")) throw Unsupported("random.seed with a version"); const V* a = x.get(0, "a"); random_seed(*r, a ? *a : none()); return none(); });
    numbers("random", {}, [r](auto&) { return r->real(); });
    numbers("uniform", {{"a", none_}, {"b", none_}}, [r](auto& v) { return v[0] + (v[1] - v[0]) * r->real(); });
    numbers("normalvariate", {{"mu", 0}, {"sigma", 1}}, [r](auto& v) { return v[0] + r->normal() * v[1]; });
    numbers("gauss", {{"mu", 0}, {"sigma", 1}}, [r](auto& v) { return v[0] + r->gauss() * v[1]; });
    numbers("lognormvariate", {{"mu", 0}, {"sigma", 1}}, [r](auto& v) { return std::exp(v[0] + r->normal() * v[1]); });
    numbers("expovariate", {{"lambd", 1}}, [r](auto& v) { return -std::log(1.0 - r->real()) / v[0]; });
    numbers("gammavariate", {{"alpha", none_}, {"beta", none_}}, [r](auto& v) { return r->gamma(v[0], v[1]); });
    numbers("betavariate", {{"alpha", none_}, {"beta", none_}}, [r](auto& v) { double y = r->gamma(v[0], 1); return y != 0 ? y / (y + r->gamma(v[1], 1)) : 0; });
    numbers("paretovariate", {{"alpha", none_}}, [r](auto& v) { return std::pow(1.0 - r->real(), -1.0 / v[0]); });
    numbers("weibullvariate", {{"alpha", none_}, {"beta", none_}}, [r](auto& v) { return v[0] * std::pow(-std::log(1.0 - r->real()), 1.0 / v[1]); });
    numbers("vonmisesvariate", {{"mu", none_}, {"kappa", none_}}, [r](auto& v) {
        if (v[1] <= 1e-6) return TAU * r->real();
        const double s = 0.5 / v[1], a = s + std::sqrt(1.0 + s * s);
        double z;
        for (;;) {
            z = std::cos(PI * r->real());
            double d = z / (a + z), u = r->real();
            if (u < 1.0 - d * d || u <= (1.0 - d) * std::exp(d)) break;
        }
        const double q = 1.0 / a, f = std::acos((q + z) / (1.0 + q * z)), t = std::fmod(r->real() > 0.5 ? v[0] + f : v[0] - f, TAU);
        return t < 0 ? t + TAU : t;
    });
    def("triangular", [r](Args& x) {
        only(x, 3, {"low", "high", "mode"}, "triangular");
        double low = number(x, 0, "low", 0), high = number(x, 1, "high", 1), u = r->real();
        const V* mode = given(x.get(2, "mode"));
        if (mode && high == low) return real(low);
        double c = mode ? (to_real(*mode) - low) / (high - low) : 0.5;
        if (u > c) { u = 1.0 - u; c = 1.0 - c; std::swap(low, high); }
        return real(low + (high - low) * std::sqrt(u * c));
    });
    def("getrandbits", [r](Args& x) { long long k = to_index(need(x, 0, "k")); if (k < 0) raise("ValueError", "number of bits must be non-negative"); if (k > 62) throw Unsupported("very large whole numbers"); return integer((long long)r->bits((int)k)); });
    auto range = [r](const Args& x, bool closed) {
        only(x, 3, {"a", "b", "start", "stop", "step"}, closed ? "randint" : "randrange");
        for (auto& v : x.a) if (!v.integer()) raise("TypeError", "'" + type_name(v) + "' object cannot be interpreted as an integer");
        long long from = to_index(need(x, 0, closed ? "a" : "start")), step = 1;
        const V* stop = given(x.get(1, closed ? "b" : "stop"));
        if (!stop) { if (closed) raise("TypeError", "randint() missing 1 required positional argument: 'b'"); if (from <= 0) raise("ValueError", "empty range for randrange()"); return integer((long long)r->below((uint64_t)from)); }
        if (const V* s = x.get(2, "step")) step = to_index(*s);
        if (!step) raise("ValueError", "zero step for randrange()");
        long long width = to_index(*stop) + closed - from, n = step > 0 ? (width + step - 1) / step : (width + step + 1) / step;
        if (n <= 0 || (step > 0 ? width <= 0 : width >= 0)) raise("ValueError", "empty range in randrange()");
        return integer(from + step * (long long)r->below((uint64_t)n));
    };
    def("randrange", [range](Args& x) { return range(x, false); });
    def("randint", [range](Args& x) { return range(x, true); });
    def("choice", [r](Args& x) {
        const V& seq = need(x, 0, "seq");
        if (seq.t == T::Set) raise("TypeError", "'set' object is not subscriptable");
        if (seq.t == T::Range) { auto& q = seq.as<RangeObj>(); if (q.size() > 0) return integer(q.from + q.step * (long long)r->below((uint64_t)q.size())); }
        auto items = items_of(seq);
        if (items.empty()) raise("IndexError", "Cannot choose from an empty sequence");
        return items[(size_t)r->below(items.size())];
    });
    def("choices", [r](Args& x) {
        only(x, 2, {"population", "weights", "cum_weights", "k"}, "choices");
        auto items = items_of(need(x, 0, "population"));
        const V *w = given(x.get(1, "weights")), *c = given(x.key("cum_weights")), *k = x.key("k");
        const size_t n = items.size(), count = k ? whole((double)to_index(*k)) : 1;
        std::vector<V> out;
        if (!w && !c) {
            for (size_t j = 0; j < count; ++j) out.push_back(items.at((size_t)std::floor(r->real() * ((double)n + 0.0))));
            return list(out);
        }
        std::vector<double> cum;
        for (auto& v : items_of(c ? *c : *w)) cum.push_back(to_real(v) + (c || cum.empty() ? 0 : cum.back()));
        if (cum.size() != n) raise("ValueError", "The number of weights does not match the population");
        if (cum.back() <= 0) raise("ValueError", "Total of weights must be greater than zero");
        for (size_t j = 0; j < count; ++j) out.push_back(items[(size_t)(std::upper_bound(cum.begin(), cum.end() - 1, r->real() * cum.back()) - cum.begin())]);
        return list(out);
    });
    def("sample", [r](Args& x) {
        only(x, 2, {"population", "k", "counts"}, "sample");
        const V& p = need(x, 0, "population");
        if (p.t == T::Set || p.t == T::Dict) raise("TypeError", "Population must be a sequence.  For dicts or sets, use sorted(d).");
        long long k = to_index(need(x, 1, "k"));
        if (k < 0) raise("ValueError", "Sample larger than population or is negative");
        auto items = items_of(p);
        std::vector<V> out;
        if (const V* c = given(x.key("counts"))) {
            std::vector<long long> cum;
            for (auto& v : items_of(*c)) cum.push_back(to_index(v) + (cum.empty() ? 0 : cum.back()));
            if (cum.size() != items.size()) raise("ValueError", "The number of counts does not match the population");
            for (size_t j : r->sample(cum.empty() ? 0 : (size_t)cum.back(), (size_t)k)) out.push_back(items[(size_t)(std::upper_bound(cum.begin(), cum.end() - 1, (long long)j) - cum.begin())]);
        } else for (size_t j : r->sample(items.size(), (size_t)k)) out.push_back(items[j]);
        return list(out);
    });
    def("shuffle", [r](Args& x) {
        const V v = shuffled_list(need(x, 0, "x"));
        if (v.t == T::Arr) {
            auto& a = v.as<ArrObj>();
            if (a.shape.size() != 1) throw Unsupported("random.shuffle of an array of rows");
            V old = array_attr(v, "copy").as<NativeObj>().f(*std::make_unique<Args>()), at = list();
            for (size_t k : random_order(*r, (size_t)a.shape[0])) at.as<ListObj>().v.push_back(integer((long long)k));
            V all;
            all.t = T::Ellipsis;
            array_set(v, all, array_item(old, array_of(at, 'i')));
            return none();
        }
        if (v.t != T::List) raise("TypeError", "'" + type_name(v) + "' object does not support item assignment");
        auto& items = v.as<ListObj>().v;
        auto old = items;
        auto order = random_order(*r, old.size());
        for (size_t k = 0; k < old.size(); ++k) items[k] = old[order[k]];
        list_changed(v);
        return none();
    });
    return m;
}

// ------------------------------------------------------------------------------------------------ np.random
struct NumpyRandom {
    bool pcg = false;  // a Generator (default_rng), else a RandomState
    Twister mt;
    uint64_t hi = 0, lo = 0, inc_hi = 0, inc_lo = 0;  // PCG64
    uint32_t half = 0;
    bool has_half = false, has_gauss = false;
    double gauss = 0;

    static void mul128(uint64_t ah, uint64_t al, uint64_t bh, uint64_t bl, uint64_t& rh, uint64_t& rl) {
        uint64_t a0 = al & 0xffffffffu, a1 = al >> 32, b0 = bl & 0xffffffffu, b1 = bl >> 32;
        uint64_t p00 = a0 * b0, p01 = a0 * b1, p10 = a1 * b0, p11 = a1 * b1, mid = (p00 >> 32) + (p01 & 0xffffffffu) + (p10 & 0xffffffffu);
        rl = (p00 & 0xffffffffu) | (mid << 32);
        rh = p11 + (p01 >> 32) + (p10 >> 32) + (mid >> 32) + ah * bl + al * bh;
    }
    void step() {
        uint64_t h, l;
        mul128(hi, lo, 0x2360ED051FC65DA4ull, 0x4385DF649FCCF645ull, h, l);
        lo = l + inc_lo;
        hi = h + inc_hi + (lo < l ? 1 : 0);
    }
    void seed_pcg(const std::vector<uint32_t>& entropy) {  // SeedSequence(entropy).generate_state(4, uint64), pcg64_set_seed
        uint32_t pool[4], c = 0x43b0d7e5u;
        auto hashmix = [&](uint32_t v) { v ^= c; c *= 0x931e8875u; v *= c; return v ^ (v >> 16); };
        auto mix = [](uint32_t x, uint32_t y) { uint32_t r = 0xca01f9ddu * x - 0x4973f715u * y; return r ^ (r >> 16); };
        for (size_t k = 0; k < 4; ++k) pool[k] = hashmix(k < entropy.size() ? entropy[k] : 0);
        for (int from = 0; from < 4; ++from) for (int to = 0; to < 4; ++to) if (from != to) pool[to] = mix(pool[to], hashmix(pool[from]));
        for (size_t k = 4; k < entropy.size(); ++k) for (auto& p : pool) p = mix(p, hashmix(entropy[k]));
        uint64_t s[4] = {};
        c = 0x8b51f9ddu;
        for (int k = 0; k < 8; ++k) {
            uint32_t v = pool[k % 4] ^ c;
            c *= 0x58f38dedu;
            v *= c;
            s[k / 2] |= (uint64_t)(v ^ (v >> 16)) << (k % 2 ? 32 : 0);
        }
        hi = lo = 0;
        inc_hi = (s[2] << 1) | (s[3] >> 63);
        inc_lo = (s[3] << 1) | 1;
        step();
        uint64_t l = lo + s[1];
        hi += s[0] + (l < lo ? 1 : 0);
        lo = l;
        step();
        has_half = false;
    }
    uint64_t next64() {
        if (!pcg) { uint64_t a = mt.next(); return a << 32 | mt.next(); }
        step();
        uint64_t x = hi ^ lo;
        unsigned rot = (unsigned)(hi >> 58);
        return (x >> rot) | (x << ((64 - rot) & 63));
    }
    uint32_t next32() {
        if (!pcg) return mt.next();
        if (has_half) { has_half = false; return half; }
        uint64_t x = next64();
        has_half = true;
        half = (uint32_t)(x >> 32);
        return (uint32_t)x;
    }
    double real() { return pcg ? (double)(next64() >> 11) * (1.0 / 9007199254740992.0) : mt.real(); }
    uint64_t upto(uint64_t most, bool masked = false) {  // 0 ... most: rejection with a mask (RandomState, every shuffle), Lemire's way (Generator)
        if (!most) return 0;
        if (most == 0xffffffffu) return next32();
        if (!pcg || masked) {
            uint64_t mask = most, v;
            for (int k = 1; k < 64; k *= 2) mask |= mask >> k;
            do v = (most <= 0xffffffffu ? next32() : next64()) & mask; while (v > most);
            return v;
        }
        if (most > 0xffffffffu) {
            const uint64_t n = most + 1;
            if (!n) return next64();
            uint64_t h, l;
            mul128(0, next64(), 0, n, h, l);
            if (l < n) { const uint64_t least = (~(uint64_t)0 - most) % n; while (l < least) mul128(0, next64(), 0, n, h, l); }
            return h;
        }
        const uint32_t n = (uint32_t)most + 1;
        uint64_t m = (uint64_t)next32() * n;
        if ((uint32_t)m < n) { const uint32_t least = (0xffffffffu - (uint32_t)most) % n; while ((uint32_t)m < least) m = (uint64_t)next32() * n; }
        return m >> 32;
    }
    double normal() {
        if (pcg) return ziggurat();
        if (has_gauss) { has_gauss = false; return gauss; }
        double a, b, r;
        do { a = 2.0 * real() - 1.0; b = 2.0 * real() - 1.0; r = a * a + b * b; } while (r >= 1.0 || r == 0.0);
        const double f = std::sqrt(-2.0 * std::log(r) / r);
        gauss = f * a;
        has_gauss = true;
        return f * b;
    }
    struct Ziggurat {  // the tables of numpy's ziggurat_constants.h (Marsaglia and Tsang, 256 layers)
        double w[256], f[256];
        uint64_t k[256];
        Ziggurat() {
            const double m = 4503599627370496.0, r = 3.6541528853610088, area = 0.00492867323399;
            double x = r, before = r;
            const double q = area / std::exp(-0.5 * r * r);
            k[0] = (uint64_t)(r / q * m);
            k[1] = 0;
            w[0] = q / m; w[255] = r / m;
            f[0] = 1; f[255] = std::exp(-0.5 * r * r);
            for (int i = 254; i >= 1; --i) {
                x = std::sqrt(-2.0 * std::log(area / x + std::exp(-0.5 * x * x)));
                k[i + 1] = (uint64_t)(x / before * m);
                before = x;
                f[i] = std::exp(-0.5 * x * x);
                w[i] = x / m;
            }
        }
    };
    double ziggurat() {
        static const Ziggurat t;
        const double r = 3.6541528853610087963519472518, inv = 0.27366123732975827203338247596;
        for (;;) {
            uint64_t u = next64();
            const int i = (int)(u & 0xff);
            u >>= 8;
            const uint64_t a = (u >> 1) & 0x000fffffffffffffull;
            double x = (double)a * t.w[i];
            if (u & 1) x = -x;
            if (a < t.k[i]) return x;
            if (i == 0) {
                for (;;) {
                    const double xx = -inv * std::log1p(-real()), yy = -std::log1p(-real());
                    if (yy + yy > xx * xx) return (a >> 8) & 1 ? -(r + xx) : r + xx;
                }
            }
            if ((t.f[i - 1] - t.f[i]) * real() + t.f[i] < std::exp(-0.5 * x * x)) return x;
        }
    }
    void shuffle(std::vector<size_t>& p, bool masked = true, size_t first = 1) { for (size_t k = p.size(); k-- > first;) std::swap(p[k], p[(size_t)upto(k, masked)]); }
};

void random_seed(NumpyRandom& r, const V& seed) {
    r.has_gauss = false;
    std::vector<uint32_t> key;
    auto put = [&](long long x) {
        if (x < 0) raise("ValueError", r.pcg ? "expected non-negative integer" : "Seed must be between 0 and 2**32 - 1");
        key.push_back((uint32_t)x);
        if ((uint64_t)x >> 32) { if (!r.pcg) raise("ValueError", "Seed must be between 0 and 2**32 - 1"); key.push_back((uint32_t)((uint64_t)x >> 32)); }
    };
    if (seed.t == T::None) put(20260518);
    else if (seed.integer()) put(seed.i);
    else {
        for (auto& v : items_of(seed)) put(to_index(v));
        if (!r.pcg) { if (key.empty()) raise("ValueError", "Seed must be non-empty"); r.mt.init(key); return; }
    }
    if (r.pcg) r.seed_pcg(key); else r.mt.init(key[0]);
}
std::shared_ptr<NumpyRandom> numpy_random(const V& seed) { auto r = std::make_shared<NumpyRandom>(); random_seed(*r, seed); return r; }

namespace {
using NumpyP = std::shared_ptr<NumpyRandom>;

std::vector<long long> shape_of(const V& v) {
    std::vector<long long> s;
    if (v.integer()) s.push_back(v.i); else for (auto& x : items_of(v)) s.push_back(to_index(x));
    for (auto n : s) if (n < 0) raise("ValueError", "negative dimensions are not allowed");
    return s;
}
// One number, or an array of them in the shape `size`
V filled(const V* size, char kind, const std::function<double()>& f) {
    if (!given(size)) return kind == 'i' ? integer((long long)f(), true) : real(f(), true);
    V a = array_new(shape_of(*size), kind);
    if (a.as<ArrObj>().size() > 20000000) throw Unsupported("a very large array");
    for (auto& x : *a.as<ArrObj>().d) x = f();
    return a;
}
// a + b * draw(), a and b numbers or arrays
V scaled(const V& a, const V& b, const V* size, const std::function<double()>& draw) {
    if (a.number() && b.number()) { const double p = a.real(), q = b.real(); return filled(size, 'f', [&] { return p + q * draw(); }); }
    V u = array_of(a, 'f'), v = array_of(b, 'f');
    V shape = given(size) ? *size : array_attr(array_of(array_binary(Op::Add, u, v)), "shape");
    return array_binary(Op::Add, u, array_binary(Op::Mul, v, filled(&shape, 'f', draw)));
}
V places(const std::vector<size_t>& p) { V a = array_new({(long long)p.size()}, 'i'); for (size_t k = 0; k < p.size(); ++k) (*a.as<ArrObj>().d)[k] = (double)p[k]; return a; }
std::vector<size_t> in_order(size_t n) { std::vector<size_t> p(n); for (size_t k = 0; k < n; ++k) p[k] = k; return p; }

V choice(const NumpyP& r, Args& x) {
    only(x, r->pcg ? 5 : 4, {"a", "size", "replace", "p", "axis", "shuffle"}, "choice");
    if (x.a.size() > 4 || x.key("axis")) throw Unsupported("choice(axis=...)");
    const V& a = need(x, 0, "a");
    const V *size = given(x.get(1, "size")), *rep = x.get(2, "replace"), *p = given(x.get(3, "p")), *mix = x.key("shuffle");
    const bool replace = !rep || truth(*rep), mixed = !mix || truth(*mix);
    std::vector<V> items;
    size_t n;
    bool rows = false;
    V all;
    if (a.integer()) n = whole((double)a.i);
    else {
        if (a.t == T::Arr) { all = a; rows = true; }
        else {
            items = items_of(a);
            bool plain = !items.empty(), nested = false;
            for (auto& v : items) { plain = plain && v.number(); nested = nested || v.t == T::List || v.t == T::Tuple || v.t == T::Arr; }
            if (nested && !r->pcg) raise("ValueError", "a must be 1-dimensional");
            if (plain || nested) { all = array_of(a); rows = true; }
        }
        if (rows) { n = (size_t)all.as<ArrObj>().shape[0]; if (!r->pcg && all.as<ArrObj>().shape.size() != 1) raise("ValueError", "a must be 1-dimensional"); }
        else n = items.size();
    }
    if (!n) raise("ValueError", "'a' cannot be empty unless no samples are taken");
    size_t count = 1;
    if (size) for (auto d : shape_of(*size)) count *= (size_t)d;
    std::vector<double> weight;
    if (p) {
        double sum = 0;
        for (auto& v : items_of(*p)) { weight.push_back(to_real(v)); sum += weight.back(); if (weight.back() < 0) raise("ValueError", "probabilities are not non-negative"); }
        if (weight.size() != n) raise("ValueError", "'a' and 'p' must have same size");
        if (std::fabs(sum - 1) > 1.5e-8) raise("ValueError", "probabilities do not sum to 1");
    }
    auto pick = [&](const std::vector<double>& u) {
        std::vector<double> cdf;
        for (double w : weight) cdf.push_back(w + (cdf.empty() ? 0 : cdf.back()));
        const double last = cdf.back();
        for (auto& c : cdf) c /= last;
        std::vector<size_t> out;
        for (double v : u) out.push_back((size_t)(std::upper_bound(cdf.begin(), cdf.end(), v) - cdf.begin()));
        return out;
    };
    auto draws = [&](size_t k) { std::vector<double> u(k); for (auto& v : u) v = r->real(); return u; };
    std::vector<size_t> at;
    if (replace) {
        if (p) at = pick(draws(count));
        else for (size_t k = 0; k < count; ++k) at.push_back((size_t)r->upto(n - 1));
    } else {
        if (count > n) raise("ValueError", "Cannot take a larger sample than population when replace is False");
        if (p) {
            if ((size_t)std::count_if(weight.begin(), weight.end(), [](double w) { return w > 0; }) < count) raise("ValueError", "Fewer non-zero entries in p than size");
            while (at.size() < count) {
                auto u = draws(count - at.size());
                for (size_t k : at) weight[k] = 0;
                for (size_t k : pick(u)) if (std::find(at.begin(), at.end(), k) == at.end()) at.push_back(k);
            }
        } else if (!r->pcg) { at = in_order(n); r->shuffle(at); at.resize(count); }
        else if (n > 10000 && count > n / (mixed ? 50 : 20)) {
            at = in_order(n);
            r->shuffle(at, false, std::max<size_t>(n - count, 1));
            at.erase(at.begin(), at.end() - (long long)count);
        } else {  // Floyd
            std::set<size_t> used;
            for (size_t j = n - count; j < n; ++j) { size_t v = (size_t)r->upto(j); if (!used.insert(v).second) { v = j; used.insert(j); } at.push_back(v); }
            if (mixed) r->shuffle(at, false);
        }
    }
    if (!size) return a.integer() ? integer((long long)at[0], true) : rows ? array_item(all, integer((long long)at[0])) : items[at[0]];
    V out;
    if (a.integer()) out = places(at);
    else if (rows) out = array_item(all, places(at));
    else { std::vector<V> v; for (size_t k : at) v.push_back(items[k]); out = array_of(list(v), 'O'); }
    auto s = shape_of(*size);
    if (s.size() == 1) return out;
    if (rows && all.as<ArrObj>().shape.size() > 1) throw Unsupported("choice of rows in several dimensions");
    Args y{{}, {}};
    y.a.push_back(out);
    for (auto d : s) y.a.push_back(integer(d));
    y.a.erase(y.a.begin());
    return array_attr(out, "reshape").as<NativeObj>().f(y);
}
// shuffle(x) in place: a list or the rows of an array
void shuffle(NumpyRandom& r, const V& v) {
    if (v.t == T::List) {
        auto& items = v.as<ListObj>().v;
        auto old = items;
        auto at = in_order(old.size());
        r.shuffle(at);
        for (size_t k = 0; k < at.size(); ++k) items[k] = old[at[k]];
        list_changed(v);
        return;
    }
    if (v.t != T::Arr) raise("TypeError", "'" + type_name(v) + "' object does not support item assignment");
    auto at = in_order((size_t)v.as<ArrObj>().shape.at(0));
    r.shuffle(at);
    V all;
    all.t = T::Ellipsis;
    array_set(v, all, array_item(v, places(at)));
}

std::map<std::string, V> numpy_methods(const NumpyP& r) {
    std::map<std::string, V> m;
    auto def = [&](const char* n, std::function<V(Args&)> f) { m[n] = native(n, std::move(f)); };
    auto unit = [r] { return r->real(); };
    auto bell = [r] { return r->normal(); };
    const V zero = real(0), one = real(1);
    auto or_ = [](const V* v, const V& other) { return v ? *v : other; };
    auto sizes = [&](const char* n, std::function<double()> f) { const std::string name = n; def(n, [name, f](Args& x) { only(x, 1, {"size"}, name); return filled(x.get(0, "size"), 'f', f); }); };
    auto dims = [&](const char* n, std::function<double()> f) {
        def(n, [f](Args& x) { V s = list(x.a, T::Tuple); return filled(x.a.empty() ? nullptr : &s, 'f', f); });
    };
    sizes("random", unit);
    sizes("standard_normal", bell);
    def("uniform", [=](Args& x) {
        only(x, 3, {"low", "high", "size"}, "uniform");
        V low = or_(x.get(0, "low"), zero), high = or_(x.get(1, "high"), one);
        auto plain = [](const V& v) { return v.number() ? v : v.t == T::Sym ? real(to_real(v)) : array_of(v, 'f'); };
        low = plain(low);
        high = plain(high);
        return scaled(low, binary(Op::Sub, high, low), x.get(2, "size"), unit);
    });
    def("normal", [=](Args& x) {
        only(x, 3, {"loc", "scale", "size"}, "normal");
        return scaled(or_(x.get(0, "loc"), zero), or_(x.get(1, "scale"), one), x.get(2, "size"), bell);
    });
    def("choice", [r](Args& x) { return choice(r, x); });
    def("shuffle", [r](Args& x) { only(x, 1, {}, "shuffle"); shuffle(*r, shuffled_list(need(x, 0, "x"))); return none(); });
    def("permutation", [r](Args& x) {
        only(x, 1, {}, "permutation");
        const V& v = need(x, 0, "x");
        if (v.integer()) { auto at = in_order(whole((double)v.i)); r->shuffle(at); return places(at); }
        V a = array_of(v);
        auto at = in_order((size_t)a.as<ArrObj>().shape.at(0));
        r->shuffle(at);
        return array_item(a, places(at));
    });
    auto integers = [r](Args& x, bool closed) {
        const V &a = need(x, 0, "low"), *b = given(x.get(1, "high"));
        if (!a.number() || (b && !b->number())) throw Unsupported("random whole numbers between arrays");
        const long long low = b ? (long long)std::ceil(a.real()) : 0, high = (long long)std::ceil(b ? b->real() : a.real()) - (closed ? 0 : 1);
        if (low > high) raise("ValueError", closed ? "low > high" : "low >= high");
        const uint64_t most = (uint64_t)high - (uint64_t)low;
        return filled(x.get(2, "size"), 'i', [&] { return (double)(low + (long long)r->upto(most)); });
    };
    if (r->pcg) {
        def("integers", [integers](Args& x) { only(x, 3, {"low", "high", "size", "endpoint"}, "integers"); const V* e = x.key("endpoint"); return integers(x, e && truth(*e)); });
        return m;
    }
    def("seed", [r](Args& x) { const V* s = x.get(0, "seed"); random_seed(*r, s ? *s : none()); return none(); });
    dims("rand", unit);
    dims("randn", bell);
    for (auto n : {"random_sample", "ranf", "sample"}) sizes(n, unit);
    def("randint", [integers](Args& x) { only(x, 3, {"low", "high", "size"}, "randint"); return integers(x, false); });
    def("random_integers", [integers](Args& x) { only(x, 3, {"low", "high", "size"}, "random_integers"); if (!x.get(1, "high")) { V h = need(x, 0, "low"); x = Args{{integer(1), h}, x.k}; } return integers(x, true); });
    sizes("standard_exponential", [r] { return -std::log(1.0 - r->real()); });
    def("exponential", [=](Args& x) { only(x, 2, {"scale", "size"}, "exponential"); return scaled(zero, or_(x.get(0, "scale"), one), x.get(1, "size"), [r] { return -std::log(1.0 - r->real()); }); });
    def("poisson", [r](Args& x) {
        only(x, 2, {"lam", "size"}, "poisson");
        const double lam = number(x, 0, "lam", 1), least = std::exp(-lam);
        if (lam < 0) raise("ValueError", "lam < 0 or lam contains NaNs");
        if (lam >= 10) throw Unsupported("np.random.poisson with a large mean");
        return filled(x.get(1, "size"), 'i', [&] {
            if (lam == 0) return 0.0;
            double k = 0, p = 1;
            for (;;) { p *= r->real(); if (p > least) ++k; else return k; }
        });
    });
    return m;
}
V as_module(const std::string& name, std::map<std::string, V> attrs) {
    auto m = std::make_shared<ModuleObj>();
    m->name = name;
    m->attrs = std::move(attrs);
    return object(T::Module, m);
}
}  // namespace

V numpy_random_module(const NumpyP& r) {
    auto m = numpy_methods(r);
    for (bool pcg : {false, true}) {
        const char* n = pcg ? "default_rng" : "RandomState";
        m[n] = native(n, [pcg](Args& x) {
            const V* s = x.get(0, "seed");
            if (s && s->t == T::Module) return *s;  // (default_rng(a generator) is that one)
            auto g = std::make_shared<NumpyRandom>();
            g->pcg = pcg;
            random_seed(*g, s ? *s : none());
            return as_module(pcg ? "np.random.Generator" : "np.random.RandomState", numpy_methods(g));
        });
    }
    return as_module("np.random", std::move(m));
}

}  // namespace mc::py
