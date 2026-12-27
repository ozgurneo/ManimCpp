// NumPy for the runner: arrays of numbers (kept as double, with NumPy's kind) with views, broadcasting, indexing, and the
// functions scenes use. A function that is not here throws Unsupported.
#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>

#include "py_value.h"

namespace mc::py {

namespace {
const double kNaN = std::numeric_limits<double>::quiet_NaN(), kInf = std::numeric_limits<double>::infinity();
using Shape = std::vector<long long>;

std::string shape_text(const Shape& s) {
    std::string t = "(";
    for (auto x : s) t += std::to_string(x) + ",";
    if (s.size() > 1) t.pop_back();
    return t + ")";
}
Shape strides(const Shape& s) {
    Shape st(s.size());
    long long n = 1;
    for (size_t k = s.size(); k-- > 0;) { st[k] = n; n *= s[k]; }
    return st;
}
size_t count(const Shape& s) { size_t n = 1; for (auto x : s) n *= (size_t)x; return n; }

ArrObj& arr(const V& v) { return v.as<ArrObj>(); }

// Calls f(position in the buffer) for every element, in order.
template <class F> void each(const ArrObj& a, F f) {
    size_t n = a.size();
    if (!n) return;
    if (a.plain()) { for (size_t k = 0; k < n; ++k) f(a.off + k); return; }
    size_t dims = a.shape.size();
    Shape at(dims, 0);
    long long p = (long long)a.off;
    for (;;) {
        f((size_t)p);
        size_t k = dims;
        for (;;) {
            if (k == 0) return;
            --k;
            p += a.stride[k];
            if (++at[k] < a.shape[k]) break;
            p -= a.stride[k] * a.shape[k];
            at[k] = 0;
        }
    }
}
V element(const ArrObj& a, size_t pos) {
    if (a.kind == 'O') return (*a.ob)[pos];
    double x = (*a.d)[pos];
    if (a.kind == 'b') { V v = boolean(x != 0); v.np = true; return v; }
    return a.kind == 'i' ? integer((long long)x, true) : real(x, true);
}
std::vector<double> numbers(const V& v) {
    auto& a = arr(v);
    std::vector<double> out;
    out.reserve(a.size());
    if (a.kind == 'O') ask_together(*a.ob);
    if (a.kind == 'O') each(a, [&](size_t p) { out.push_back(to_real((*a.ob)[p])); });
    else each(a, [&](size_t p) { out.push_back((*a.d)[p]); });
    return out;
}
std::vector<V> objects(const V& v) {
    auto& a = arr(v);
    std::vector<V> out;
    out.reserve(a.size());
    each(a, [&](size_t p) { V e = element(a, p); if (a.kind != 'O') e.np = false; out.push_back(e); });
    return out;
}
V make(Shape shape, char kind, std::vector<double> d) {
    auto a = std::make_shared<ArrObj>();
    a->kind = kind;
    a->stride = strides(shape);
    a->shape = std::move(shape);
    a->d = std::make_shared<std::vector<double>>(std::move(d));
    return object(T::Arr, a);
}
V make(Shape shape, std::vector<V> o) {
    auto a = std::make_shared<ArrObj>();
    a->kind = 'O';
    a->stride = strides(shape);
    a->shape = std::move(shape);
    a->ob = std::make_shared<std::vector<V>>(std::move(o));
    return object(T::Arr, a);
}
V scalar_or(V a) {  // NumPy gives a number, not an array without dimensions
    auto& x = arr(a);
    return x.shape.empty() ? element(x, x.off) : a;
}
char kind_of(const V& v) { return v.t == T::Arr ? arr(v).kind : v.t == T::Bool ? 'b' : v.t == T::Int ? 'i' : v.t == T::Float ? 'f' : 'O'; }
char wider(char a, char b) {
    auto r = [](char c) { return c == 'b' ? 0 : c == 'i' ? 1 : c == 'f' ? 2 : 3; };
    return r(a) >= r(b) ? a : b;
}
double cut(char kind, double x) { return kind == 'i' ? std::trunc(x) : kind == 'b' ? (double)(x != 0) : x; }

V copy_as(const V& v, char kind) {
    auto& a = arr(v);
    if (kind == 'O') return make(a.shape, objects(v));
    auto d = numbers(v);
    if (kind != a.kind) for (auto& x : d) {
        if (kind == 'i' && !std::isfinite(x)) throw Unsupported("nan as a whole number");
        x = cut(kind, x);
    }
    return make(a.shape, kind, std::move(d));
}
V broadcast(const V& v, const Shape& to) {
    auto& a = arr(v);
    auto n = std::make_shared<ArrObj>(a);
    n->shape = to;
    n->stride.assign(to.size(), 0);
    if (a.shape.size() > to.size()) raise("ValueError", "could not broadcast input array from shape " + shape_text(a.shape) + " into shape " + shape_text(to));
    size_t lead = to.size() - a.shape.size();
    for (size_t k = 0; k < a.shape.size(); ++k) {
        if (a.shape[k] == to[lead + k]) n->stride[lead + k] = a.stride[k];
        else if (a.shape[k] != 1) raise("ValueError", "could not broadcast input array from shape " + shape_text(a.shape) + " into shape " + shape_text(to));
    }
    return object(T::Arr, n);
}
Shape common(const Shape& a, const Shape& b) {
    Shape out(std::max(a.size(), b.size()), 1);
    for (size_t k = 0; k < out.size(); ++k) {
        long long x = k < a.size() ? a[a.size() - 1 - k] : 1, y = k < b.size() ? b[b.size() - 1 - k] : 1;
        if (x != y && x != 1 && y != 1) raise("ValueError", "operands could not be broadcast together with shapes " + shape_text(a) + " " + shape_text(b));
        out[out.size() - 1 - k] = x == 1 ? y : x;
    }
    return out;
}
V reshaped(const V& v, Shape to) {
    size_t n = arr(v).size(), known = 1;
    int open = -1;
    for (size_t k = 0; k < to.size(); ++k) { if (to[k] < 0) open = (int)k; else known *= (size_t)to[k]; }
    if (open >= 0) to[(size_t)open] = known ? (long long)(n / known) : 0;
    if (count(to) != n) raise("ValueError", "cannot reshape array of size " + std::to_string(n) + " into shape " + shape_text(to));
    V p = arr(v).plain() ? object(T::Arr, std::make_shared<ArrObj>(arr(v))) : copy_as(v, arr(v).kind);  // (a view when it can be one)
    arr(p).shape = to;
    arr(p).stride = strides(to);
    return p;
}
V transposed(const V& v, std::vector<size_t> order = {}) {
    auto n = std::make_shared<ArrObj>(arr(v));
    size_t dims = n->shape.size();
    if (order.empty()) for (size_t k = 0; k < dims; ++k) order.push_back(dims - 1 - k);
    for (size_t k = 0; k < dims; ++k) { n->shape[k] = arr(v).shape[order[k]]; n->stride[k] = arr(v).stride[order[k]]; }
    return object(T::Arr, n);
}
size_t axis_of(long long axis, size_t dims) {
    if (axis < 0) axis += (long long)dims;
    if (axis < 0 || axis >= (long long)dims) raise("AxisError", "axis " + std::to_string(axis) + " is out of bounds for array of dimension " + std::to_string(dims));
    return (size_t)axis;
}
V axis_last(const V& v, size_t axis) {
    std::vector<size_t> order;
    for (size_t k = 0; k < arr(v).shape.size(); ++k) if (k != axis) order.push_back(k);
    order.push_back(axis);
    return transposed(v, order);
}
V axis_back(const V& v, size_t axis) {  // the last axis goes to `axis`
    std::vector<size_t> order;
    size_t dims = arr(v).shape.size();
    for (size_t k = 0; k < dims - 1; ++k) order.push_back(k);
    order.insert(order.begin() + (long long)axis, dims - 1);
    return transposed(v, order);
}

double arith(Op op, double x, double y, bool whole) {
    switch (op) {
        case Op::Add: return x + y;
        case Op::Sub: return x - y;
        case Op::Mul: return x * y;
        case Op::Div: return x / y;
        case Op::FloorDiv: return whole && y == 0 ? 0 : std::floor(x / y);
        case Op::Mod: { if (y == 0) return whole ? 0 : kNaN; double m = std::fmod(x, y); return m != 0 && (m < 0) != (y < 0) ? m + y : m; }
        case Op::Pow: return y == 2 ? x * x : y == 0.5 && !whole ? std::sqrt(x) : std::pow(x, y);
        case Op::And: return (double)((long long)x & (long long)y);
        case Op::Or: return (double)((long long)x | (long long)y);
        case Op::Xor: return (double)((long long)x ^ (long long)y);
        case Op::Shl: return (double)((long long)x << (long long)y);
        case Op::Shr: return (double)((long long)x >> (long long)y);
        case Op::Eq: return x == y; case Op::Ne: return x != y; case Op::Lt: return x < y; case Op::Le: return x <= y;
        case Op::Gt: return x > y; case Op::Ge: return x >= y;
        default: throw Unsupported("an operation on arrays");
    }
}
char known(char kind) { return kind == 'O' ? 'f' : kind; }  // of numbers(...): what the engine knows is asked for there
bool compares(Op op) { return op >= Op::Eq && op <= Op::Ge; }

V matmul(const V& a, const V& b);
}  // namespace

bool ArrObj::plain() const {
    long long n = 1;
    for (size_t k = shape.size(); k-- > 0;) { if (shape[k] != 1 && stride[k] != n) return false; n *= shape[k]; }
    return true;
}

V array_new(Shape shape, char kind) { size_t n = count(shape); return make(std::move(shape), kind, std::vector<double>(n, 0.0)); }
double array_at(const ArrObj& a, size_t k) {
    size_t p = a.off;
    for (size_t d = a.shape.size(); d-- > 0;) { p += (size_t)((long long)(k % (size_t)a.shape[d]) * a.stride[d]); k /= (size_t)a.shape[d]; }
    return (*a.d)[p];
}

V array_of(const V& v, char kind) {
    if (v.t == T::Arr) return kind && kind != arr(v).kind ? copy_as(v, kind) : v;
    if (v.number()) { char k = kind ? kind : kind_of(v); return make({}, k, {cut(k, v.real())}); }
    if (v.t == T::List || v.t == T::Tuple || v.t == T::Range) {
        auto items = items_of(v);
        if (items.empty()) return array_new({0}, kind ? kind : 'f');
        bool flat = true;
        char k = 'b';
        if (is_point(items[0]) || is_point_list(items[0]) || std::any_of(items.begin(), items.end(), [](const V& x) { return x.t == T::Arr || x.t == T::List || x.t == T::Tuple; })) for (auto& x : items) if (x.t == T::Sym) x = array_of(x);  // np.array([a.get_center(), b.get_center()])
        for (auto& x : items) { if (!x.number() && x.t != T::Sym) flat = false; k = wider(k, kind_of(x)); }
        if (flat) {
            if (k == 'O') {
                if (kind) { ask_together(items); std::vector<double> d; for (auto& x : items) d.push_back(to_real(x)); return make({(long long)items.size()}, kind, std::move(d)); }
                return make({(long long)items.size()}, items);
            }
            std::vector<double> d;
            d.reserve(items.size());
            for (auto& x : items) d.push_back(kind ? cut(kind, x.real()) : x.real());
            return make({(long long)items.size()}, kind ? kind : k, std::move(d));
        }
        std::vector<V> rows;
        k = 'b';
        for (auto& x : items) {
            if (x.t != T::Arr && x.t != T::List && x.t != T::Tuple && x.t != T::Range) {
                if (x.number() || x.t == T::Sym) raise("ValueError", "setting an array element with a sequence. The requested array has an inhomogeneous shape");
                throw Unsupported("an array of " + type_name(x));
            }
            rows.push_back(array_of(x, kind));
            k = wider(k, arr(rows.back()).kind);
            if (arr(rows.back()).shape != arr(rows[0]).shape)
                raise("ValueError", "setting an array element with a sequence. The requested array has an inhomogeneous shape");
        }
        Shape s = arr(rows[0]).shape;
        s.insert(s.begin(), (long long)rows.size());
        if (k == 'O') { std::vector<V> all; for (auto& r : rows) { auto o = objects(r); all.insert(all.end(), o.begin(), o.end()); } return make(s, all); }
        std::vector<double> all;
        for (auto& r : rows) { auto d = numbers(r); all.insert(all.end(), d.begin(), d.end()); }
        return make(s, k, std::move(all));
    }
    if (v.t == T::Sym) if (const V* w = engine_value(v)) return array_of(*w, kind);
    if (v.t == T::Sym && is_point_list(v)) {
        std::vector<V> rows, all;
        for (auto& r : items_of(v)) { rows.push_back(list(items_of(r))); for (auto& x : items_of(rows.back())) all.push_back(x); }
        ask_together(all);
        return copy_as(array_of(list(std::move(rows))), kind ? kind : 'f');
    }
    if (v.t == T::Sym && is_point(v)) { auto p = items_of(v); ask_together(p); return copy_as(array_of(list(std::move(p))), kind ? kind : 'f'); }
    if (v.t == T::Sym) { const char k = kind ? kind : 'f'; return make({}, k, {cut(k, to_real(v))}); }  // a number
    throw Unsupported("an array of " + type_name(v));
}

std::vector<V> array_rows(const V& v) {
    auto& a = arr(v);
    if (a.shape.empty()) raise("TypeError", "iteration over a 0-d array");
    std::vector<V> out;
    out.reserve((size_t)a.shape[0]);
    for (long long k = 0; k < a.shape[0]; ++k) {
        size_t p = (size_t)((long long)a.off + k * a.stride[0]);
        if (a.shape.size() == 1) { out.push_back(element(a, p)); continue; }
        auto n = std::make_shared<ArrObj>(a);
        n->off = p;
        n->shape.erase(n->shape.begin());
        n->stride.erase(n->stride.begin());
        out.push_back(object(T::Arr, n));
    }
    return out;
}
V array_list(const V& v) {
    auto& a = arr(v);
    if (a.shape.empty()) { V e = element(a, a.off); if (a.kind != 'O') e.np = false; return e; }
    if (a.shape.size() == 1) return list(objects(v));
    std::vector<V> out;
    for (auto& r : array_rows(v)) out.push_back(array_list(r));
    return list(out);
}

namespace {
// What an index picks: a view, or (with an array of positions or a mask in it) a list of places in the buffer.
struct Picked { V view; bool fancy = false; std::vector<size_t> places; Shape shape; };
Picked pick(const V& v, const V& index) {
    auto& a = arr(v);
    std::vector<V> idx = index.t == T::Tuple ? index.as<ListObj>().v : std::vector<V>{index};
    size_t used = 0;
    bool dots = false;
    for (auto& x : idx) {
        if (x.t == T::Sym) x = integer(to_index(x));
        if (x.t == T::List) x = array_of(x);
        if (x.t == T::Arr && arr(x).shape.empty()) x = element(arr(x), arr(x).off);
        if (x.t == T::Ellipsis) dots = true;
        else if (x.t == T::Arr && arr(x).kind == 'b') used += arr(x).shape.size();
        else if (x.t != T::None) ++used;
    }
    if (used > a.shape.size()) raise("IndexError", "too many indices for array");
    if (!dots) { V e; e.t = T::Ellipsis; idx.push_back(e); }
    auto n = std::make_shared<ArrObj>(a);
    n->shape.clear();
    n->stride.clear();
    std::vector<std::pair<size_t, V>> fancy;  // axis of n -> positions
    size_t axis = 0;
    long long off = (long long)a.off;
    for (auto& x : idx) {
        if (x.t == T::Ellipsis) {
            for (size_t k = a.shape.size() - used; k > 0; --k, ++axis) { n->shape.push_back(a.shape[axis]); n->stride.push_back(a.stride[axis]); }
        } else if (x.t == T::None) { n->shape.push_back(1); n->stride.push_back(0); }
        else if (x.t == T::Slice) {
            auto& s = x.as<SliceObj>();
            long long len = a.shape[axis], step = s.step.t == T::None ? 1 : to_index(s.step);
            if (step == 0) raise("ValueError", "slice step cannot be zero");
            auto put = [&](const V& e, long long none) {
                if (e.t == T::None) return none;
                long long k = to_index(e);
                if (k < 0) k += len;
                return step > 0 ? std::clamp(k, 0LL, len) : std::clamp(k, -1LL, len - 1);
            };
            long long from = put(s.from, step > 0 ? 0 : len - 1), to = put(s.to, step > 0 ? len : -1);
            long long m = step > 0 ? (to - from + step - 1) / step : (from - to - step - 1) / -step;
            off += from * a.stride[axis];
            if (m <= 0) { m = 0; off = (long long)a.off; }
            n->shape.push_back(m);
            n->stride.push_back(a.stride[axis] * step);
            ++axis;
        } else if (x.t == T::Arr) {
            auto& q = arr(x);
            if (q.kind == 'b') {
                std::vector<std::vector<double>> where(q.shape.size());
                for (size_t k = 0; k < q.shape.size(); ++k)
                    if (q.shape[k] != a.shape[axis + k]) raise("IndexError", "boolean index did not match indexed array");
                auto d = numbers(x);
                for (size_t k = 0; k < d.size(); ++k) if (d[k] != 0) {
                    size_t r = k;
                    for (size_t j = q.shape.size(); j-- > 0;) { where[j].push_back((double)(r % (size_t)q.shape[j])); r /= (size_t)q.shape[j]; }
                }
                for (auto& w : where) {
                    fancy.emplace_back(n->shape.size(), make({(long long)w.size()}, 'i', w));
                    n->shape.push_back(a.shape[axis]);
                    n->stride.push_back(a.stride[axis]);
                    ++axis;
                }
            } else if (q.kind == 'i' || q.size() == 0) {
                fancy.emplace_back(n->shape.size(), x);
                n->shape.push_back(a.shape[axis]);
                n->stride.push_back(a.stride[axis]);
                ++axis;
            } else raise("IndexError", "arrays used as indices must be of integer (or boolean) type");
        } else if (x.integer()) {
            long long k = x.i, len = a.shape[axis];
            if (k < 0) k += len;
            if (k < 0 || k >= len)
                raise("IndexError", "index " + std::to_string(x.i) + " is out of bounds for axis " + std::to_string(axis) + " with size " + std::to_string(len));
            if (idx.size() > 2 && !fancy.empty()) throw Unsupported("an array and a number as indices");
            off += k * a.stride[axis];
            ++axis;
        } else raise("IndexError", "only integers, slices (`:`), ellipsis (`...`), numpy.newaxis (`None`) and integer or boolean arrays are valid indices");
    }
    n->off = (size_t)off;
    Picked out;
    if (fancy.empty()) { out.view = object(T::Arr, n); return out; }
    out.fancy = true;
    Shape s;
    for (auto& f : fancy) s = common(s, arr(f.second).shape);
    bool together = true;
    for (size_t k = 1; k < fancy.size(); ++k) together &= fancy[k].first == fancy[k - 1].first + 1;
    std::vector<std::vector<double>> pos;
    for (auto& f : fancy) pos.push_back(numbers(broadcast(f.second, s)));
    // the array without the picked axes, for each place in s
    ArrObj rest = *n;
    std::vector<long long> step, len;
    for (size_t k = fancy.size(); k-- > 0;) {
        size_t ax = fancy[k].first;
        step.insert(step.begin(), n->stride[ax]);
        len.insert(len.begin(), n->shape[ax]);
        rest.shape.erase(rest.shape.begin() + (long long)ax);
        rest.stride.erase(rest.stride.begin() + (long long)ax);
    }
    size_t m = count(s), before = together ? fancy[0].first : 0;
    std::vector<size_t> bases;
    for (size_t j = 0; j < m; ++j) {
        long long p = 0;
        for (size_t k = 0; k < pos.size(); ++k) {
            long long q = (long long)pos[k][j];
            if (q < 0) q += len[k];
            if (q < 0 || q >= len[k]) raise("IndexError", "index " + std::to_string((long long)pos[k][j]) + " is out of bounds for axis with size " + std::to_string(len[k]));
            p += q * step[k];
        }
        bases.push_back((size_t)p);
    }
    // order: the axes before, the picked ones, the axes after
    ArrObj head = rest, tail = rest;
    head.shape.assign(rest.shape.begin(), rest.shape.begin() + (long long)before);
    head.stride.assign(rest.stride.begin(), rest.stride.begin() + (long long)before);
    tail.shape.assign(rest.shape.begin() + (long long)before, rest.shape.end());
    tail.stride.assign(rest.stride.begin() + (long long)before, rest.stride.end());
    tail.off = 0;
    std::vector<size_t> tails;
    // (steps can be negative: as offsets that wrap around, which adding undoes)
    each(tail, [&](size_t p) { tails.push_back(p); });
    each(head, [&](size_t h) { for (size_t b : bases) for (size_t t : tails) out.places.push_back(h + b + t); });
    out.shape = head.shape;
    out.shape.insert(out.shape.end(), s.begin(), s.end());
    out.shape.insert(out.shape.end(), tail.shape.begin(), tail.shape.end());
    return out;
}
}  // namespace

V array_item(const V& v, const V& index) {
    auto& a = arr(v);
    if (index.integer() && a.shape.size() == 1) {  // the usual one
        long long k = index.i < 0 ? index.i + a.shape[0] : index.i;
        if (k < 0 || k >= a.shape[0]) raise("IndexError", "index " + std::to_string(index.i) + " is out of bounds for axis 0 with size " + std::to_string(a.shape[0]));
        return element(a, (size_t)((long long)a.off + k * a.stride[0]));
    }
    Picked p = pick(v, index);
    if (!p.fancy) return scalar_or(p.view);
    if (a.kind == 'O') { std::vector<V> o; for (size_t q : p.places) o.push_back((*a.ob)[q]); return make(p.shape, o); }
    std::vector<double> d;
    d.reserve(p.places.size());
    for (size_t q : p.places) d.push_back((*a.d)[q]);
    return make(p.shape, a.kind, std::move(d));
}
void array_set(const V& v, const V& index, const V& value) {
    auto& a = arr(v);
    Picked p = pick(v, index);
    V x = array_of(value);
    Shape to = p.fancy ? p.shape : arr(p.view).shape;
    while (arr(x).shape.size() > to.size() && !arr(x).shape.empty() && arr(x).shape[0] == 1) x = array_rows(x)[0].t == T::Arr ? array_rows(x)[0] : array_of(array_rows(x)[0]);
    V b = broadcast(x, to);
    std::vector<size_t> places = p.places;
    if (!p.fancy) each(arr(p.view), [&](size_t q) { places.push_back(q); });
    if (a.kind == 'O') { auto o = objects(b); for (size_t k = 0; k < places.size(); ++k) (*a.ob)[places[k]] = o[k]; return; }
    auto d = numbers(b);  // (a copy: the value may be a part of the array itself)
    for (size_t k = 0; k < places.size(); ++k) {
        if (a.kind == 'i' && !std::isfinite(d[k])) raise("ValueError", "cannot convert float NaN to integer");
        (*a.d)[places[k]] = cut(a.kind, d[k]);
    }
}

V array_binary(Op op, const V& x, const V& y) {
    if (op == Op::MatMul) return matmul(array_of(x), array_of(y));
    V a = array_of(x), b = array_of(y);
    auto &p = arr(a), &q = arr(b);
    Shape s = common(p.shape, q.shape);
    if (p.kind == 'O' || q.kind == 'O') {
        auto l = objects(broadcast(a, s)), r = objects(broadcast(b, s));
        std::vector<V> out;
        for (size_t k = 0; k < l.size(); ++k) out.push_back(compares(op) ? compare(op, l[k], r[k]) : binary(op, l[k], r[k]));
        return scalar_or(make(s, out));
    }
    char kind = wider(p.kind, q.kind);
    bool whole = kind != 'f';
    if (kind == 'b' && op == Op::Sub) raise("TypeError", "numpy boolean subtract, the `-` operator, is not supported");
    if (kind == 'b' && op == Op::Add) op = Op::Or;
    if (op >= Op::And && op <= Op::Shr && kind == 'f') raise("TypeError", "ufunc 'bitwise_and' not supported for the input types");
    if (op == Op::Pow && kind == 'i') for (double e : numbers(b)) if (e < 0) raise("ValueError", "Integers to negative integer powers are not allowed.");
    char out = compares(op) ? 'b' : op == Op::Div ? 'f' : kind == 'b' && op != Op::And && op != Op::Or && op != Op::Xor && op != Op::Mul ? 'i' : kind;
    size_t n = count(s);
    std::vector<double> d(n);
    const double *u = p.d->data(), *w = q.d->data();
    if (p.shape == s && q.shape == s && p.plain() && q.plain()) { u += p.off; w += q.off; for (size_t k = 0; k < n; ++k) d[k] = arith(op, u[k], w[k], whole); }
    else if (q.size() == 1 && p.shape == s && p.plain()) { u += p.off; double c = w[q.off]; for (size_t k = 0; k < n; ++k) d[k] = arith(op, u[k], c, whole); }
    else if (p.size() == 1 && q.shape == s && q.plain()) { w += q.off; double c = u[p.off]; for (size_t k = 0; k < n; ++k) d[k] = arith(op, c, w[k], whole); }
    else {
        V l = broadcast(a, s), r = broadcast(b, s);
        size_t k = 0;
        each(arr(l), [&](size_t i) { d[k++] = u[i]; });
        k = 0;
        each(arr(r), [&](size_t i) { d[k] = arith(op, d[k], w[i], whole); ++k; });
    }
    if (out == 'i') for (double e : d) if (std::fabs(e) > 9e15) throw Unsupported("very large whole numbers");
    return scalar_or(make(s, out, std::move(d)));
}
void array_inplace(Op op, const V& a, const V& b) {
    V r = array_of(array_binary(op, a, b));
    auto& x = arr(a);
    if (wider(x.kind, arr(r).kind) != x.kind) raise("UFuncTypeError", "Cannot cast ufunc output to the array's type");
    if (arr(r).shape != x.shape) raise("ValueError", "non-broadcastable output operand");
    V all; all.t = T::Ellipsis;
    array_set(a, all, r);
}
V array_unary(Op op, const V& v) {
    auto& a = arr(v);
    if (a.kind == 'O') { auto o = objects(v); for (auto& x : o) x = unary(op, x); return make(a.shape, o); }
    auto d = numbers(v);
    for (auto& x : d) x = op == Op::Neg ? -x : op == Op::Inv ? (a.kind == 'b' ? (double)(x == 0) : -x - 1) : x;
    if (op == Op::Inv && a.kind == 'f') raise("TypeError", "ufunc 'invert' not supported for the input types");
    return make(a.shape, a.kind, std::move(d));
}

namespace {
V matmul(const V& a, const V& b) {
    auto &p = arr(a), &q = arr(b);
    if (p.kind == 'O' || q.kind == 'O') return matmul(p.kind == 'O' ? copy_as(a, 'f') : a, q.kind == 'O' ? copy_as(b, 'f') : b);
    size_t m = p.shape.size(), n = q.shape.size();
    if (!m || !n) raise("ValueError", "matmul: Input operand does not have enough dimensions");
    if (m > 2 || n > 2) throw Unsupported("a product of arrays with more than two dimensions");
    V l = m == 1 ? reshaped(a, {1, p.shape[0]}) : a, r = n == 1 ? reshaped(b, {q.shape[0], 1}) : b;
    long long rows = arr(l).shape[0], in = arr(l).shape[1], cols = arr(r).shape[1];
    if (in != arr(r).shape[0]) raise("ValueError", "shapes " + shape_text(p.shape) + " and " + shape_text(q.shape) + " not aligned");
    auto x = numbers(l), y = numbers(r);
    std::vector<double> d((size_t)(rows * cols), 0);
    for (long long i = 0; i < rows; ++i) for (long long k = 0; k < in; ++k) for (long long j = 0; j < cols; ++j)
        d[(size_t)(i * cols + j)] += x[(size_t)(i * in + k)] * y[(size_t)(k * cols + j)];
    Shape s;
    if (m == 2) s.push_back(rows);
    if (n == 2) s.push_back(cols);
    return scalar_or(make(s, wider(p.kind, q.kind), std::move(d)));
}

char dtype(const V* v) {  // dtype=float, "int", np.float64
    if (!v || v->t == T::None) return 0;
    std::string n = v->t == T::Str ? text(*v) : v->t == T::Native ? v->as<NativeObj>().name : "";
    if (n.rfind("dtype:", 0) == 0) n.erase(0, 6);
    if (n == "float" || n == "float64" || n == "double" || n == "f8" || n == "d") return 'f';
    if (n == "int" || n == "int64" || n == "i8" || n == "intp") return 'i';
    if (n == "bool" || n == "bool_" || n == "?") return 'b';
    if (n == "object") return 'O';
    throw Unsupported("the dtype " + (n.empty() ? type_name(*v) : n));
}
void only(const Args& x, std::initializer_list<const char*> names, const char* who) {  // no keyword that would be left unread
    for (auto& [n, v] : x.k) if (std::none_of(names.begin(), names.end(), [&, &n = n](const char* m) { return n == m; })) throw Unsupported(std::string(who) + "(" + n + "=)");
}
const V& need(const Args& x, size_t at, const char* name) {
    const V* v = x.get(at, name);
    if (!v) raise("TypeError", std::string("missing required argument: '") + name + "'");
    return *v;
}
Shape shape_from(const V& v) {
    if (v.integer()) return {v.i};
    if (v.t == T::Float) raise("TypeError", "'float' object cannot be interpreted as an integer");
    Shape s;
    for (auto& x : items_of(v)) s.push_back(to_index(x));
    return s;
}
bool given(const V* v) { return v && v->t != T::None; }

// One number for each line along `axis` (none: of the whole array).
template <class F> V reduce(const V& v, const V* axis, bool keep, char kind, F f) {
    V a = array_of(v);
    if (arr(a).kind == 'O') a = copy_as(a, 'f');
    if (!given(axis)) {
        auto d = numbers(a);
        V r = make({}, kind, {f(d)});
        if (keep) return reshaped(r, Shape(arr(a).shape.size(), 1));
        return scalar_or(r);
    }
    if (axis->t == T::Tuple) throw Unsupported("several axes");
    size_t ax = axis_of(to_index(*axis), arr(a).shape.size());
    V t = axis_last(a, ax);
    auto d = numbers(t);
    size_t n = (size_t)arr(a).shape[ax];
    Shape s = arr(t).shape;
    s.pop_back();
    std::vector<double> out;
    std::vector<double> line(n);
    for (size_t k = 0; k < count(s); ++k) {
        std::copy(d.begin() + (long long)(k * n), d.begin() + (long long)((k + 1) * n), line.begin());
        out.push_back(f(line));
    }
    if (keep) s.insert(s.begin() + (long long)ax, 1);
    return scalar_or(make(s, kind, std::move(out)));
}
double sum_of(const double* d, size_t n) {  // NumPy's way of adding (pairwise), so that the last digits are its
    if (n < 8) { double s = n ? d[0] : 0; for (size_t k = 1; k < n; ++k) s += d[k]; return s; }
    if (n <= 128) {
        double r[8];
        for (int k = 0; k < 8; ++k) r[k] = d[k];
        size_t i = 8;
        for (; i < n - n % 8; i += 8) for (int k = 0; k < 8; ++k) r[k] += d[i + (size_t)k];
        double s = ((r[0] + r[1]) + (r[2] + r[3])) + ((r[4] + r[5]) + (r[6] + r[7]));
        for (; i < n; ++i) s += d[i];
        return s;
    }
    size_t h = n / 2;
    h -= h % 8;
    return sum_of(d, h) + sum_of(d + h, n - h);
}
double sum_of(const std::vector<double>& d) { return sum_of(d.data(), d.size()); }

V reduction(const std::string& n, Args& x) {
    const V& v = need(x, 0, "a");
    const V* axis = x.get(1, "axis");
    only(x, {"a", "axis", "keepdims", "ddof"}, n.c_str());
    if (x.a.size() > 2) throw Unsupported(n + " with more arguments");
    const V* kd = x.key("keepdims");
    bool keep = kd && truth(*kd);
    V a = array_of(v);
    char k = arr(a).kind;
    if (k == 'O' && n == "sum" && !given(axis)) {
        auto o = objects(a);
        V s = o.empty() ? integer(0) : o[0];
        for (size_t i = 1; i < o.size(); ++i) s = binary(Op::Add, s, o[i]);
        return s;
    }
    auto none_in = [](const std::vector<double>& d, const char* what) {
        if (d.empty()) raise("ValueError", std::string("zero-size array to reduction operation ") + what + " which has no identity");
    };
    auto nan_in = [](const std::vector<double>& d) { for (double e : d) if (e != e) return true; return false; };
    if (n == "sum") return reduce(a, axis, keep, k == 'b' ? 'i' : k, [](std::vector<double>& d) { return sum_of(d); });
    if (n == "prod") return reduce(a, axis, keep, k == 'b' ? 'i' : k, [](std::vector<double>& d) { double p = 1; for (double e : d) p *= e; return p; });
    if (n == "max" || n == "amax") return reduce(a, axis, keep, k, [&](std::vector<double>& d) { none_in(d, "maximum"); return nan_in(d) ? kNaN : *std::max_element(d.begin(), d.end()); });
    if (n == "min" || n == "amin") return reduce(a, axis, keep, k, [&](std::vector<double>& d) { none_in(d, "minimum"); return nan_in(d) ? kNaN : *std::min_element(d.begin(), d.end()); });
    if (n == "ptp") return reduce(a, axis, keep, k, [&](std::vector<double>& d) { none_in(d, "maximum"); return *std::max_element(d.begin(), d.end()) - *std::min_element(d.begin(), d.end()); });
    if (n == "mean" || n == "average") return reduce(a, axis, keep, 'f', [](std::vector<double>& d) { return sum_of(d) / (double)d.size(); });
    if (n == "any") return reduce(a, axis, keep, 'b', [](std::vector<double>& d) { for (double e : d) if (e != 0) return 1.0; return 0.0; });
    if (n == "all") return reduce(a, axis, keep, 'b', [](std::vector<double>& d) { for (double e : d) if (e == 0) return 0.0; return 1.0; });
    if (n == "argmax") return reduce(a, axis, keep, 'i', [&](std::vector<double>& d) { if (d.empty()) raise("ValueError", "attempt to get argmax of an empty sequence"); return (double)(std::max_element(d.begin(), d.end()) - d.begin()); });
    if (n == "argmin") return reduce(a, axis, keep, 'i', [&](std::vector<double>& d) { if (d.empty()) raise("ValueError", "attempt to get argmin of an empty sequence"); return (double)(std::min_element(d.begin(), d.end()) - d.begin()); });
    if (n == "median") return reduce(a, axis, keep, 'f', [](std::vector<double>& d) { if (d.empty()) return kNaN; std::sort(d.begin(), d.end()); size_t m = d.size() / 2; return d.size() % 2 ? d[m] : (d[m - 1] + d[m]) / 2; });
    if (n == "std" || n == "var") {
        const V* dd = x.key("ddof");
        double less = dd ? to_real(*dd) : 0;
        return reduce(a, axis, keep, 'f', [&](std::vector<double>& d) {
            double m = sum_of(d) / (double)d.size();
            for (double& e : d) e = (e - m) * (e - m);
            double s = sum_of(d) / ((double)d.size() - less);
            return n == "std" ? std::sqrt(s) : s;
        });
    }
    if (n == "count_nonzero") return reduce(a, axis, keep, 'i', [](std::vector<double>& d) { double c = 0; for (double e : d) c += e != 0; return c; });
    throw Unsupported("np." + n);
}
V clip(Args& x) {
    only(x, {"a", "a_min", "a_max", "min", "max"}, "clip");
    const V *lo = x.get(1, "a_min"), *hi = x.get(2, "a_max");
    if (!lo) lo = x.key("min");
    if (!hi) hi = x.key("max");
    V r = array_of(need(x, 0, "a"));
    auto limit = [&](const V* b, bool low) {
        if (!given(b)) return;
        V o = array_of(*b);
        char k = known(wider(arr(r).kind, arr(o).kind));
        Shape s = common(arr(r).shape, arr(o).shape);
        auto p = numbers(broadcast(r, s)), q = numbers(broadcast(o, s));
        for (size_t i = 0; i < p.size(); ++i) p[i] = p[i] != p[i] ? p[i] : low ? std::max(p[i], q[i]) : std::min(p[i], q[i]);
        r = make(s, k, std::move(p));
    };
    limit(lo, true);
    limit(hi, false);
    return scalar_or(r);
}
V rounded(Args& x) {
    only(x, {"a", "decimals"}, "round");
    V a = array_of(need(x, 0, "a"));
    if (arr(a).kind != 'f') return scalar_or(a);
    const V* n = x.get(1, "decimals");
    int k = n ? (int)to_index(*n) : 0;
    double p = std::pow(10.0, std::abs(k));
    auto d = numbers(a);
    for (auto& e : d) e = k == 0 ? std::nearbyint(e) : k > 0 ? std::nearbyint(e * p) / p : std::nearbyint(e / p) * p;
    return scalar_or(make(arr(a).shape, 'f', std::move(d)));
}
V joined(std::vector<V> parts, long long axis) {  // np.concatenate
    if (parts.empty()) raise("ValueError", "need at least one array to concatenate");
    char k = 'b';
    for (auto& p : parts) { p = array_of(p); k = wider(k, arr(p).kind); }
    size_t dims = arr(parts[0]).shape.size();
    if (!dims) raise("ValueError", "zero-dimensional arrays cannot be concatenated");
    size_t ax = axis_of(axis, dims);
    Shape s = arr(parts[0]).shape;
    s[ax] = 0;
    for (auto& p : parts) {
        auto& q = arr(p).shape;
        if (q.size() != dims) raise("ValueError", "all the input array dimensions must match exactly");
        for (size_t j = 0; j < dims; ++j) if (j != ax && q[j] != s[j]) raise("ValueError", "all the input array dimensions except for the concatenation axis must match exactly");
        s[ax] += q[ax];
    }
    // each block of an array: everything from the axis on, one after the other
    size_t outer = 1;
    for (size_t j = 0; j < ax; ++j) outer *= (size_t)s[j];
    if (k == 'O') {
        std::vector<std::vector<V>> in;
        for (auto& p : parts) in.push_back(objects(p));
        std::vector<V> out;
        for (size_t o = 0; o < outer; ++o) for (auto& d : in) { size_t m = d.size() / outer; out.insert(out.end(), d.begin() + (long long)(o * m), d.begin() + (long long)((o + 1) * m)); }
        return make(s, out);
    }
    std::vector<std::vector<double>> in;
    for (auto& p : parts) in.push_back(numbers(p));
    std::vector<double> out;
    out.reserve(count(s));
    for (size_t o = 0; o < outer; ++o) for (auto& d : in) { size_t m = d.size() / outer; out.insert(out.end(), d.begin() + (long long)(o * m), d.begin() + (long long)((o + 1) * m)); }
    return make(s, k, std::move(out));
}
V stacked(std::vector<V> parts, long long axis) {
    if (parts.empty()) raise("ValueError", "need at least one array to stack");
    Shape first = arr(array_of(parts[0])).shape;
    for (auto& p : parts) {
        p = array_of(p);
        Shape s = arr(p).shape;
        if (s != first) raise("ValueError", "all input arrays must have the same shape");
        size_t ax = axis_of(axis, s.size() + 1);
        s.insert(s.begin() + (long long)ax, 1);
        p = reshaped(p, s);
    }
    return joined(parts, axis);
}
V flat_copy(const V& v) { V a = array_of(v); return reshaped(a, {(long long)arr(a).size()}); }

V along(const V& v, const V* axis, const std::function<std::vector<double>(std::vector<double>&)>& f, char kind = 0) {  // a new line for each line
    V a = array_of(v);
    if (arr(a).kind == 'O') a = copy_as(a, 'f');
    if (!kind) kind = arr(a).kind;
    if (!given(axis)) { auto d = numbers(a); auto r = f(d); long long n = (long long)r.size(); return make({n}, kind, std::move(r)); }
    size_t ax = axis_of(to_index(*axis), arr(a).shape.size());
    V t = axis_last(a, ax);
    auto d = numbers(t);
    Shape s = arr(t).shape;
    size_t n = (size_t)s.back(), lines = n ? d.size() / n : 0;
    std::vector<double> out;
    size_t len = 0;
    for (size_t k = 0; k < lines; ++k) {
        std::vector<double> line(d.begin() + (long long)(k * n), d.begin() + (long long)((k + 1) * n));
        auto r = f(line);
        len = r.size();
        out.insert(out.end(), r.begin(), r.end());
    }
    s.back() = (long long)len;
    return axis_back(make(s, kind, std::move(out)), ax);
}
V sorted(Args& x, bool places) {
    only(x, {"a", "axis", "kind"}, "sort");
    const V& v = need(x, 0, "a");
    V last = integer(-1);
    const V* axis = x.get(1, "axis");
    if (!axis) axis = &last;
    return along(v, axis, [&](std::vector<double>& d) {
        if (!places) { std::stable_sort(d.begin(), d.end()); return d; }
        std::vector<double> at(d.size());
        std::iota(at.begin(), at.end(), 0.0);
        std::stable_sort(at.begin(), at.end(), [&](double p, double q) { return d[(size_t)p] < d[(size_t)q]; });
        return at;
    }, places ? 'i' : 0);
}
V cumulative(Args& x, bool product) {
    only(x, {"a", "axis"}, "cumsum");
    V a = array_of(need(x, 0, "a"));
    if (arr(a).kind == 'b') a = copy_as(a, 'i');
    return along(a, x.get(1, "axis"), [&](std::vector<double>& d) { for (size_t k = 1; k < d.size(); ++k) d[k] = product ? d[k] * d[k - 1] : d[k] + d[k - 1]; return d; });
}

struct Fn { const char* name; double (*f)(double); };
const Fn kFunctions[] = {
    {"sin", std::sin}, {"cos", std::cos}, {"tan", std::tan}, {"arcsin", std::asin}, {"arccos", std::acos}, {"arctan", std::atan},
    {"sinh", std::sinh}, {"cosh", std::cosh}, {"tanh", std::tanh}, {"arcsinh", std::asinh}, {"arccosh", std::acosh}, {"arctanh", std::atanh},
    {"exp", std::exp}, {"exp2", std::exp2}, {"expm1", std::expm1}, {"log", std::log}, {"log2", std::log2}, {"log10", std::log10}, {"log1p", std::log1p},
    {"sqrt", std::sqrt}, {"cbrt", std::cbrt}, {"floor", std::floor}, {"ceil", std::ceil}, {"trunc", std::trunc}, {"rint", std::nearbyint},
    {"deg2rad", [](double x) { return x * 0.017453292519943295; }}, {"radians", [](double x) { return x * 0.017453292519943295; }},
    {"rad2deg", [](double x) { return x * 57.29577951308232; }}, {"degrees", [](double x) { return x * 57.29577951308232; }},
    {"sinc", [](double x) { double y = 3.141592653589793 * (x == 0 ? 1.0e-20 : x); return std::sin(y) / y; }}};

// np.sin(x) of a value of the engine: the same call as text
const char* symbolic(const std::string& n) {
    static const char* ok[] = {"sin", "cos", "tan", "exp", "log", "log10", "log2", "sqrt", "arcsin", "arccos", "arctan", "sinh", "cosh", "tanh", "floor", "ceil", "square"};
    for (auto s : ok) if (n == s) return s;
    return nullptr;
}
V elementwise(const std::string& n, const V& v, const std::function<double(double)>& f, bool keep_int, char kind = 0) {
    if (v.t == T::Sym) {
        if (n == "abs" || n == "absolute" || n == "fabs") return symbol("abs(" + engine_text(v) + ")", true);
        if (n == "negative") return symbol("-(" + engine_text(v) + ")", true);
        if (auto s = symbolic(n)) return symbol(std::string("np.") + s + "(" + engine_text(v) + ")", true);
        raise("TypeError", "operand type(s) all returned NotImplemented");
    }
    if (v.number() && !kind) { double r = f(v.real()); return v.integer() && keep_int ? integer((long long)r, true) : real(r, true); }
    V a = array_of(v);
    if (arr(a).kind == 'O') a = copy_as(a, 'f');
    auto d = numbers(a);
    for (auto& x : d) x = f(x);
    return scalar_or(make(arr(a).shape, kind ? kind : arr(a).kind != 'f' && keep_int ? (arr(a).kind == 'b' ? 'i' : arr(a).kind) : 'f', std::move(d)));
}
V pairwise(const V& a, const V& b, const std::function<double(double, double)>& f, char kind = 0) {
    V p = array_of(a), q = array_of(b);
    if (arr(p).kind == 'O') p = copy_as(p, 'f');
    if (arr(q).kind == 'O') q = copy_as(q, 'f');
    Shape s = common(arr(p).shape, arr(q).shape);
    char k = kind ? kind : wider(arr(p).kind, arr(q).kind);
    auto x = numbers(broadcast(p, s)), y = numbers(broadcast(q, s));
    for (size_t i = 0; i < x.size(); ++i) x[i] = f(x[i], y[i]);
    return scalar_or(make(s, k, std::move(x)));
}
V cross(const V& x, const V& y) {
    V a = array_of(x), b = array_of(y);
    if (arr(a).shape != Shape{3} || arr(b).shape != Shape{3}) throw Unsupported("np.cross of these arrays");
    auto p = numbers(a), q = numbers(b);
    return make({3}, known(wider(arr(a).kind, arr(b).kind)), {p[1] * q[2] - p[2] * q[1], p[2] * q[0] - p[0] * q[2], p[0] * q[1] - p[1] * q[0]});
}
V solve(const V& m, const V& r, bool det) {  // Gauss with the largest pivot
    V a = array_of(m);
    if (arr(a).shape.size() != 2 || arr(a).shape[0] != arr(a).shape[1]) raise("LinAlgError", "Last 2 dimensions of the array must be square");
    size_t n = (size_t)arr(a).shape[0];
    auto x = numbers(a);
    std::vector<double> y;
    size_t c = 0;
    Shape s;
    if (!det) { V b = array_of(r); s = arr(b).shape; if (s.empty() || (size_t)s[0] != n) raise("ValueError", "solve: the shapes do not fit"); y = numbers(b); c = n ? y.size() / n : 0; }
    double d = 1;
    for (size_t k = 0; k < n; ++k) {
        size_t p = k;
        for (size_t i = k + 1; i < n; ++i) if (std::fabs(x[i * n + k]) > std::fabs(x[p * n + k])) p = i;
        if (x[p * n + k] == 0) { if (det) return real(0, true); raise("LinAlgError", "Singular matrix"); }
        if (p != k) { d = -d; for (size_t j = 0; j < n; ++j) std::swap(x[k * n + j], x[p * n + j]); for (size_t j = 0; j < c; ++j) std::swap(y[k * c + j], y[p * c + j]); }
        d *= x[k * n + k];
        for (size_t i = k + 1; i < n; ++i) {
            double f = x[i * n + k] / x[k * n + k];
            for (size_t j = k; j < n; ++j) x[i * n + j] -= f * x[k * n + j];
            for (size_t j = 0; j < c; ++j) y[i * c + j] -= f * y[k * c + j];
        }
    }
    if (det) return real(d, true);
    for (size_t k = n; k-- > 0;) for (size_t j = 0; j < c; ++j) {
        for (size_t i = k + 1; i < n; ++i) y[k * c + j] -= x[k * n + i] * y[i * c + j];
        y[k * c + j] /= x[k * n + k];
    }
    return make(s, 'f', std::move(y));
}
V norm(Args& x) {
    only(x, {"x", "axis", "ord", "keepdims"}, "norm");
    const V* ord = x.get(1, "ord");
    if (given(ord) && !(ord->number() && ord->real() == 2)) throw Unsupported("np.linalg.norm with ord");
    const V& v = need(x, 0, "x");
    V a = array_of(v);
    if (arr(a).kind == 'O') a = copy_as(a, 'f');
    const V* kd = x.key("keepdims");
    return reduce(a, x.get(2, "axis"), kd && truth(*kd), 'f', [](std::vector<double>& d) { double s = 0; for (double e : d) s += e * e; return std::sqrt(s); });
}
}  // namespace

V array_attr(const V& v, const std::string& n) {
    auto& a = arr(v);
    auto method = [&](std::function<V(Args&)> f) {
        return native(n, [f, v](Args& x) { x.a.insert(x.a.begin(), v); return f(x); });
    };
    if (n == "shape") { std::vector<V> s; for (auto d : a.shape) s.push_back(integer(d)); return list(s, T::Tuple); }
    if (n == "T") return transposed(v);
    if (n == "ndim") return integer((long long)a.shape.size());
    if (n == "size") return integer((long long)a.size());
    if (n == "flat") return flat_copy(v);
    if (n == "dtype") return native(a.kind == 'f' ? "dtype:float" : a.kind == 'i' ? "dtype:int" : a.kind == 'b' ? "dtype:bool" : "dtype:object", [](Args&) -> V { throw Unsupported("a dtype that is called"); }, true);
    static const char* reductions[] = {"sum", "prod", "max", "min", "ptp", "mean", "any", "all", "argmax", "argmin", "std", "var"};
    for (auto r : reductions) if (n == r) return method([n](Args& x) { return reduction(n, x); });
    if (n == "copy") return method([](Args& x) { return copy_as(x.a[0], arr(x.a[0]).kind); });
    if (n == "tolist") return method([](Args& x) { return array_list(x.a[0]); });
    if (n == "item") return method([](Args& x) {
        if (x.a.size() > 1) throw Unsupported("item(i)");
        if (arr(x.a[0]).size() != 1) raise("ValueError", "can only convert an array of size 1 to a Python scalar");
        return array_list(flat_copy(x.a[0])).as<ListObj>().v[0];
    });
    if (n == "astype") return method([](Args& x) { return copy_as(x.a[0], dtype(&need(x, 1, "dtype"))); });
    if (n == "reshape") return method([](Args& x) {
        only(x, {}, "reshape");
        return reshaped(x.a[0], x.a.size() == 2 ? shape_from(x.a[1]) : shape_from(list(std::vector<V>(x.a.begin() + 1, x.a.end()))));
    });
    if (n == "ravel") return method([](Args& x) { return flat_copy(x.a[0]); });
    if (n == "flatten") return method([](Args& x) { return flat_copy(copy_as(x.a[0], arr(x.a[0]).kind)); });
    if (n == "squeeze") return method([](Args& x) {
        if (x.a.size() > 1 || !x.k.empty()) throw Unsupported("squeeze(axis)");
        Shape s;
        for (auto d : arr(x.a[0]).shape) if (d != 1) s.push_back(d);
        return reshaped(x.a[0], s);
    });
    if (n == "transpose") return method([](Args& x) {
        if (x.a.size() == 1) return transposed(x.a[0]);
        std::vector<size_t> o;
        for (auto d : x.a.size() == 2 ? shape_from(x.a[1]) : shape_from(list(std::vector<V>(x.a.begin() + 1, x.a.end())))) o.push_back(axis_of(d, arr(x.a[0]).shape.size()));
        if (o.size() != arr(x.a[0]).shape.size()) raise("ValueError", "axes don't match array");
        return transposed(x.a[0], o);
    });
    if (n == "round") return method(rounded);
    if (n == "clip") return method(clip);
    if (n == "cumsum") return method([](Args& x) { return cumulative(x, false); });
    if (n == "dot") return method([](Args& x) { return matmul(x.a[0], array_of(need(x, 1, "b"))); });
    if (n == "argsort") return method([](Args& x) { return sorted(x, true); });
    if (n == "sort") return method([](Args& x) { V all; all.t = T::Ellipsis; V s = sorted(x, false); array_set(x.a[0], all, s); return none(); });
    if (n == "fill") return method([](Args& x) { V all; all.t = T::Ellipsis; array_set(x.a[0], all, need(x, 1, "value")); return none(); });
    V u;
    u.t = T::Unset;
    return u;
}

// ---- str(a), repr(a): numpy's arrayprint.py (numbers of one array all in the same width, lines of 75 characters)
namespace {
struct Print { int precision = 8; bool suppress = false, known = true; };
thread_local Print t_print;
std::vector<std::string> number_texts(const std::vector<double>& d, char kind) {
    std::vector<std::string> s;
    auto wide = [&] { size_t w = 0; for (auto& t : s) w = std::max(w, t.size()); for (auto& t : s) t.insert(0, w - t.size(), ' '); };
    if (kind != 'f') { for (double v : d) s.push_back(kind == 'b' ? (v != 0 ? "True" : "False") : std::to_string((long long)v)); wide(); return s; }
    double big = 0, small = kInf;
    for (double v : d) { if (!std::isfinite(v)) throw Unsupported("the text of an array with inf or nan"); if (v != 0) { big = std::max(big, std::fabs(v)); small = std::min(small, std::fabs(v)); } }
    const bool power = big > 0 && (big >= 1e8 || (!t_print.suppress && (small < 1e-4 || big / small > 1000)));
    const int digits = t_print.precision;
    std::vector<std::string> tail, exponent;
    char buf[400];
    for (double v : d) {
        int p = 0;  // the shortest that gives the number back
        for (; p < 17; ++p) { std::snprintf(buf, sizeof buf, "%.*e", p, v); if (std::strtod(buf, nullptr) == v) break; }
        std::string e = buf;
        const int ten = std::atoi(e.c_str() + e.find('e') + 1);
        if (power) std::snprintf(buf, sizeof buf, "%.*e", std::min(p, digits), v);
        else std::snprintf(buf, sizeof buf, "%.*f", std::min(std::max(p - ten, 0), digits), v);
        std::string t = buf;
        const size_t at = t.find('e');
        exponent.push_back(at == std::string::npos ? "" : t.substr(at));
        if (at != std::string::npos) t.resize(at);
        if (t.find('.') == std::string::npos) t += ".";
        while (t.back() == '0') t.pop_back();
        const size_t dot = t.find('.');
        s.push_back(t.substr(0, dot + 1));
        tail.push_back(t.substr(dot + 1));
    }
    size_t most = 0;
    for (auto& t : tail) most = std::max(most, t.size());
    for (size_t k = 0; k < s.size(); ++k) s[k] += tail[k] + std::string(most - tail[k].size(), power ? '0' : ' ') + exponent[k];
    wide();
    return s;
}
}  // namespace
std::string array_text(const V& a, bool repr) {
    const char kind = arr(a).kind;
    if (kind == 'O' || arr(a).size() > 1000 || !t_print.known) throw Unsupported("the text of a numpy.ndarray");
    const Shape s = arr(a).shape;
    const auto t = number_texts(numbers(a), kind);
    const std::string sep = repr ? ", " : " ";
    size_t at = 0;
    std::function<std::string(size_t, size_t, size_t)> part = [&](size_t dim, size_t indent, size_t room) -> std::string {
        if (dim == s.size()) return t[at++];
        std::string all;
        const std::string pad(indent + 1, ' ');
        if (dim + 1 == s.size()) {  // as many as fit on a line
            std::string line = pad;
            for (long long k = 0; k < s[dim]; ++k) {
                const std::string word = t[at++];
                const bool last = k + 1 == s[dim];
                if (line.size() + word.size() > (last ? room : room - (repr ? 1 : 0)) && line.size() > pad.size()) { while (line.back() == ' ') line.pop_back(); all += line + "\n"; line = pad; }
                line += word + (last ? "" : sep);
            }
            all += line;
            return "[" + all.substr(pad.size()) + "]";
        }
        for (long long k = 0; k < s[dim]; ++k) all += (k ? (repr ? "," : "") + std::string(s.size() - dim - 1, '\n') + pad : "") + part(dim + 1, indent + 1, room - 1);
        return "[" + all + "]";
    };
    if (s.empty()) return repr ? "array(" + t[0] + ")" : t[0];
    if (repr && arr(a).size() == 0) throw Unsupported("the text of an empty array");
    const std::string body = part(0, repr ? 6 : 0, 74);
    return repr ? "array(" + body + ")" : body;
}

void print_as_usual() { t_print = Print(); }

V numpy_module() {
    static const std::map<std::string, std::function<V(Args&)>>* const table = [] {
        auto* t = new std::map<std::string, std::function<V(Args&)>>;
        auto& f = *t;
        for (auto& e : kFunctions) {
            std::string n = e.name;
            auto g = e.f;
            f[n] = [n, g](Args& x) { only(x, {}, n.c_str()); if (x.a.size() != 1) throw Unsupported("np." + n + " with more arguments"); return elementwise(n, x.a[0], g, n == "floor" || n == "ceil" || n == "trunc"); };
        }
        for (std::string n : {"abs", "absolute", "fabs"}) f[n] = [n](Args& x) { return elementwise(n, need(x, 0, "x"), [](double v) { return std::fabs(v); }, true); };
        f["square"] = [](Args& x) { return elementwise("square", need(x, 0, "x"), [](double v) { return v * v; }, true); };
        f["negative"] = [](Args& x) { return elementwise("negative", need(x, 0, "x"), [](double v) { return -v; }, true); };
        f["sign"] = [](Args& x) { return elementwise("sign", need(x, 0, "x"), [](double v) { return v > 0 ? 1.0 : v < 0 ? -1.0 : v; }, true); };
        f["isnan"] = [](Args& x) { return elementwise("isnan", need(x, 0, "x"), [](double v) { return (double)(v != v); }, true, 'b'); };
        f["isinf"] = [](Args& x) { return elementwise("isinf", need(x, 0, "x"), [](double v) { return (double)std::isinf(v); }, true, 'b'); };
        f["isfinite"] = [](Args& x) { return elementwise("isfinite", need(x, 0, "x"), [](double v) { return (double)std::isfinite(v); }, true, 'b'); };
        f["logical_not"] = [](Args& x) { return elementwise("logical_not", need(x, 0, "x"), [](double v) { return (double)(v == 0); }, true, 'b'); };
        f["nan_to_num"] = [](Args& x) { only(x, {}, "nan_to_num"); return elementwise("nan_to_num", need(x, 0, "x"), [](double v) { return v != v ? 0 : std::isinf(v) ? std::copysign(std::numeric_limits<double>::max(), v) : v; }, true); };
        for (auto r : {"sum", "prod", "max", "amax", "min", "amin", "ptp", "mean", "any", "all", "argmax", "argmin", "std", "var", "median", "count_nonzero"}) {
            std::string n = r;
            f[n] = [n](Args& x) { return reduction(n, x); };
        }
        auto two = [&](const char* n, double (*g)(double, double), char kind) { std::string s = n; f[s] = [s, g, kind](Args& x) { only(x, {}, s.c_str()); if (x.a.size() != 2) throw Unsupported("np." + s); return pairwise(x.a[0], x.a[1], g, kind); }; };
        two("maximum", [](double a, double b) { return a != a || b != b ? kNaN : std::max(a, b); }, 0);
        two("minimum", [](double a, double b) { return a != a || b != b ? kNaN : std::min(a, b); }, 0);
        two("fmax", [](double a, double b) { return std::fmax(a, b); }, 0);
        two("fmin", [](double a, double b) { return std::fmin(a, b); }, 0);
        two("arctan2", [](double a, double b) { return std::atan2(a, b); }, 'f');
        two("hypot", [](double a, double b) { return std::hypot(a, b); }, 'f');
        two("logical_and", [](double a, double b) { return (double)(a != 0 && b != 0); }, 'b');
        two("logical_or", [](double a, double b) { return (double)(a != 0 || b != 0); }, 'b');
        two("heaviside", [](double a, double b) { return a < 0 ? 0 : a > 0 ? 1 : b; }, 'f');
        for (auto& [n, o] : std::vector<std::pair<const char*, Op>>{{"add", Op::Add}, {"subtract", Op::Sub}, {"multiply", Op::Mul}, {"divide", Op::Div}, {"power", Op::Pow}, {"mod", Op::Mod}}) {
            Op op = o;
            std::string s = n;
            f[s] = [op, s](Args& x) { only(x, {}, s.c_str()); if (x.a.size() != 2) throw Unsupported("np." + s); bool sym = x.a[0].t == T::Sym || x.a[1].t == T::Sym; return sym ? binary(op, x.a[0], x.a[1]) : array_binary(op, x.a[0], x.a[1]); };
        }
        f["array"] = [](Args& x) {
            only(x, {"object", "dtype", "copy"}, "array");
            const V& v = need(x, 0, "object");
            char k = dtype(x.get(1, "dtype"));
            if (v.t == T::Arr) return copy_as(v, k ? k : arr(v).kind);
            return array_of(v, k);
        };
        f["asarray"] = f["ascontiguousarray"] = [](Args& x) { only(x, {"a", "dtype"}, "asarray"); return array_of(need(x, 0, "a"), dtype(x.get(1, "dtype"))); };
        f["atleast_1d"] = [](Args& x) { V a = array_of(need(x, 0, "a")); return arr(a).shape.empty() ? reshaped(a, {1}) : a; };
        auto filled = [](Args& x, double v) {
            only(x, {"shape", "dtype"}, "zeros");
            char k = dtype(x.get(1, "dtype"));
            V a = array_new(shape_from(need(x, 0, "shape")), k ? k : 'f');
            for (auto& e : *arr(a).d) e = v;
            return a;
        };
        f["zeros"] = [filled](Args& x) { return filled(x, 0); };
        f["empty"] = [filled](Args& x) { return filled(x, 0); };
        f["ones"] = [filled](Args& x) { return filled(x, 1); };
        auto like = [](Args& x, const V& value, size_t at) {
            only(x, {"a", "dtype", "fill_value"}, "full_like");
            V a = array_of(need(x, 0, "a"));
            char k = dtype(x.get(at, "dtype"));
            if (!k) k = arr(a).kind;
            if (k == 'O') throw Unsupported("an array of objects like another");
            V b = array_new(arr(a).shape, k), all;
            all.t = T::Ellipsis;
            array_set(b, all, value);
            return b;
        };
        f["zeros_like"] = f["empty_like"] = [like](Args& x) { return like(x, integer(0), 1); };
        f["ones_like"] = [like](Args& x) { return like(x, integer(1), 1); };
        f["full_like"] = [like](Args& x) { return like(x, need(x, 1, "fill_value"), 2); };
        f["full"] = [](Args& x) {
            only(x, {"shape", "fill_value", "dtype"}, "full");
            V v = array_of(need(x, 1, "fill_value"), dtype(x.get(2, "dtype")));
            return copy_as(broadcast(v, shape_from(need(x, 0, "shape"))), arr(v).kind);
        };
        f["eye"] = f["identity"] = [](Args& x) {
            only(x, {"dtype"}, "eye");
            if (x.a.size() != 1) throw Unsupported("np.eye with more arguments");
            long long n = to_index(x.a[0]);
            V a = array_new({n, n}, x.key("dtype") ? dtype(x.key("dtype")) : 'f');
            for (long long k = 0; k < n; ++k) (*arr(a).d)[(size_t)(k * n + k)] = 1;
            return a;
        };
        f["diag"] = [](Args& x) {
            V a = array_of(need(x, 0, "v"));
            if (arr(a).shape.empty() || arr(a).shape.size() > 2 || x.a.size() > 1 || !x.k.empty()) throw Unsupported("np.diag of this");
            auto d = numbers(a);
            if (arr(a).shape.size() == 2) {
                std::vector<double> on;
                for (long long k = 0; k < std::min(arr(a).shape[0], arr(a).shape[1]); ++k) on.push_back(d[(size_t)(k * arr(a).shape[1] + k)]);
                const Shape s{(long long)on.size()};
                return make(s, arr(a).kind, std::move(on));
            }
            size_t n = d.size();
            V r = array_new({(long long)n, (long long)n}, arr(a).kind);
            for (size_t k = 0; k < n; ++k) (*arr(r).d)[k * n + k] = d[k];
            return r;
        };
        f["seterr"] = [](Args&) { return none(); };
        f["set_printoptions"] = [](Args& x) {
            for (auto& [k, v] : x.k) {
                if (k == "precision") t_print.precision = (int)to_index(v);
                else if (k == "suppress") t_print.suppress = truth(v);
                else if (k != "threshold" && k != "edgeitems" && k != "linewidth") t_print.known = false;
            }
            return none();
        };
        f["array2string"] = [](Args& x) { return str(array_text(array_of(need(x, 0, "a")), false)); };
        f["arange"] = [](Args& x) {
            only(x, {"dtype"}, "arange");
            if (x.a.empty() || x.a.size() > 3) throw Unsupported("np.arange");
            for (auto& v : x.a) if (v.t == T::Sym) v = real(to_real(v)); else if (!v.number()) raise("TypeError", "arange: a number is needed");
            V from = x.a.size() > 1 ? x.a[0] : integer(0), to = x.a.size() > 1 ? x.a[1] : x.a[0], step = x.a.size() > 2 ? x.a[2] : integer(1);
            char k = dtype(x.key("dtype")), kk = k ? k : from.t == T::Float || to.t == T::Float || step.t == T::Float ? 'f' : 'i';
            if (step.real() == 0) raise("ZeroDivisionError", "division by zero");
            double n = std::ceil((to.real() - from.real()) / step.real());
            if (n > 5e7) throw Unsupported("a very large array");
            std::vector<double> d;
            double a = from.real(), s = (a + step.real()) - a;
            for (long long i = 0; i < (long long)n; ++i) d.push_back(cut(kk, a + (double)i * s));
            long long m = (long long)d.size();
            return make({m}, kk, std::move(d));
        };
        f["linspace"] = [](Args& x) {
            only(x, {"start", "stop", "num", "endpoint"}, "linspace");
            if (x.a.size() > 4) throw Unsupported("np.linspace with more arguments");
            const V& p = need(x, 0, "start");
            const V& q = need(x, 1, "stop");
            if (p.t == T::Arr || q.t == T::Arr || p.t == T::List || q.t == T::List) {
                V a = array_of(p), b = array_of(q);
                if (x.get(3, "endpoint")) throw Unsupported("np.linspace of arrays without its end");
                long long n = x.get(2, "num") ? to_index(*x.get(2, "num")) : 50;
                std::vector<V> rows;
                V step = array_binary(Op::Div, array_binary(Op::Sub, b, a), integer(std::max(1LL, n - 1)));
                for (long long k = 0; k < n; ++k) rows.push_back(k == n - 1 && n > 1 ? array_of(b, 'f') : array_binary(Op::Add, array_binary(Op::Mul, step, integer(k)), a));
                return stacked(rows, 0);
            }
            double a = to_real(p), b = to_real(q);
            const V* m = x.get(2, "num");
            long long n = m ? to_index(*m) : 50;
            const V* e = x.get(3, "endpoint");
            bool end = !e || truth(*e);
            if (n < 0) raise("ValueError", "Number of samples must be non-negative.");
            if (n > 50000000) throw Unsupported("a very large array");
            double div = (double)(end ? n - 1 : n), delta = b - a, step = div > 0 ? delta / div : 0;
            std::vector<double> d((size_t)n);
            for (long long k = 0; k < n; ++k) d[(size_t)k] = (step == 0 && div > 0 ? (double)k / div * delta : (double)k * step) + a;
            if (end && n > 1) d.back() = b;
            return make({n}, 'f', std::move(d));
        };
        auto spaced = [f](Args& x, bool geom) {
            only(x, {}, "logspace");
            if (x.a.size() > 3 || x.a.size() < 2) throw Unsupported("np.logspace");
            double a = to_real(x.a[0]), b = to_real(x.a[1]);
            Args y = x;
            if (geom) { if (a <= 0 || b <= 0) throw Unsupported("np.geomspace"); y.a[0] = real(std::log10(a)); y.a[1] = real(std::log10(b)); }
            V l = f.at("linspace")(y);
            for (auto& e : *arr(l).d) e = std::pow(10.0, e);
            if (geom && !arr(l).d->empty()) { arr(l).d->front() = a; if (arr(l).d->size() > 1) arr(l).d->back() = b; }
            return l;
        };
        f["logspace"] = [spaced](Args& x) { return spaced(x, false); };
        f["geomspace"] = [spaced](Args& x) { return spaced(x, true); };
        f["concatenate"] = [](Args& x) {
            only(x, {"arrays", "axis"}, "concatenate");
            const V* ax = x.get(1, "axis");
            if (ax && ax->t == T::None) { std::vector<V> p; for (auto& v : items_of(x.a[0])) p.push_back(flat_copy(v)); return joined(p, 0); }
            return joined(items_of(need(x, 0, "arrays")), ax ? to_index(*ax) : 0);
        };
        f["stack"] = [](Args& x) { only(x, {"arrays", "axis"}, "stack"); const V* ax = x.get(1, "axis"); return stacked(items_of(need(x, 0, "arrays")), ax ? to_index(*ax) : 0); };
        f["vstack"] = [](Args& x) {
            only(x, {}, "vstack");
            std::vector<V> p;
            for (auto& v : items_of(need(x, 0, "tup"))) { V a = array_of(v); p.push_back(arr(a).shape.size() < 2 ? reshaped(a, {1, (long long)arr(a).size()}) : a); }
            return joined(p, 0);
        };
        f["hstack"] = [](Args& x) {
            only(x, {}, "hstack");
            std::vector<V> p;
            for (auto& v : items_of(need(x, 0, "tup"))) { V a = array_of(v); p.push_back(arr(a).shape.empty() ? reshaped(a, {1}) : a); }
            return joined(p, p.empty() || arr(p[0]).shape.size() == 1 ? 0 : 1);
        };
        f["column_stack"] = [](Args& x) {
            only(x, {}, "column_stack");
            std::vector<V> p;
            for (auto& v : items_of(need(x, 0, "tup"))) { V a = array_of(v); p.push_back(arr(a).shape.size() < 2 ? reshaped(a, {(long long)arr(a).size(), 1}) : a); }
            return joined(p, 1);
        };
        f["append"] = [](Args& x) {
            only(x, {"axis"}, "append");
            const V* ax = x.get(2, "axis");
            if (given(ax)) return joined({need(x, 0, "arr"), need(x, 1, "values")}, to_index(*ax));
            return joined({flat_copy(need(x, 0, "arr")), flat_copy(need(x, 1, "values"))}, 0);
        };
        f["interp"] = [](Args& x) {
            only(x, {"left", "right"}, "interp");
            if (x.a.size() < 3) raise("TypeError", "interp() missing arguments");
            V at = array_of(x.a[0], 'f'), xs = array_of(x.a[1], 'f'), ys = array_of(x.a[2], 'f');
            auto q = numbers(at), p = numbers(xs), y = numbers(ys);
            if (p.empty()) raise("ValueError", "array of sample points is empty");
            if (p.size() != y.size()) raise("ValueError", "fp and xp are not of the same length.");
            const V *l = x.get(3, "left"), *r = x.get(4, "right");
            double left = given(l) ? to_real(*l) : y[0], right = given(r) ? to_real(*r) : y.back();
            for (auto& e : q) {
                if (e != e) continue;
                if (e < p[0]) { e = left; continue; }
                if (e > p.back()) { e = right; continue; }
                size_t j = (size_t)(std::upper_bound(p.begin(), p.end(), e) - p.begin()) - 1;
                if (j + 1 >= p.size() || p[j] == e) { e = y[j]; continue; }
                double slope = (y[j + 1] - y[j]) / (p[j + 1] - p[j]);
                e = slope * (e - p[j]) + y[j];
            }
            return scalar_or(make(arr(at).shape, 'f', std::move(q)));
        };
        f["where"] = [](Args& x) {
            only(x, {}, "where");
            V c = array_of(need(x, 0, "condition"));
            if (x.a.size() == 1) {
                auto d = numbers(c);
                auto& s = arr(c).shape;
                std::vector<std::vector<double>> w(s.size());
                for (size_t k = 0; k < d.size(); ++k) if (d[k] != 0) { size_t r = k; for (size_t j = s.size(); j-- > 0;) { w[j].push_back((double)(r % (size_t)s[j])); r /= (size_t)s[j]; } }
                std::vector<V> out;
                for (auto& e : w) { long long n = (long long)e.size(); out.push_back(make({n}, 'i', e)); }
                return list(out, T::Tuple);
            }
            V a = array_of(need(x, 1, "x")), b = array_of(need(x, 2, "y"));
            Shape s = common(common(arr(c).shape, arr(a).shape), arr(b).shape);
            char k = wider(arr(a).kind, arr(b).kind);
            auto m = numbers(broadcast(c, s));
            if (k == 'O') { auto p = objects(broadcast(a, s)), q = objects(broadcast(b, s)); for (size_t i = 0; i < m.size(); ++i) if (m[i] == 0) p[i] = q[i]; return scalar_or(make(s, p)); }
            auto p = numbers(broadcast(a, s)), q = numbers(broadcast(b, s));
            for (size_t i = 0; i < m.size(); ++i) if (m[i] == 0) p[i] = q[i];
            return scalar_or(make(s, k, std::move(p)));
        };
        f["piecewise"] = [](Args& x) {
            only(x, {}, "piecewise");
            V a = array_of(need(x, 0, "x"));
            auto conds = items_of(need(x, 1, "condlist")), funcs = items_of(need(x, 2, "funclist"));
            if (x.a.size() > 3) throw Unsupported("piecewise with more arguments");
            if (!conds.empty() && conds[0].t == T::Bool && arr(a).size() > 1) throw Unsupported("piecewise with one condition as a list");
            auto at = numbers(a);
            std::vector<double> r(at.size(), 0);
            std::vector<char> done(at.size(), 0);
            auto value = [&](const V& g, size_t i) { return g.t == T::Func || g.t == T::Native ? to_real(call(g, Args{{real(at[i], true)}, {}})) : to_real(g); };
            for (size_t k = 0; k < conds.size() && k < funcs.size(); ++k) {
                auto m = numbers(broadcast(array_of(conds[k]), arr(a).shape));
                for (size_t i = 0; i < m.size(); ++i) if (m[i] != 0) { r[i] = value(funcs[k], i); done[i] = 1; }
            }
            if (funcs.size() == conds.size() + 1) for (size_t i = 0; i < r.size(); ++i) if (!done[i]) r[i] = value(funcs.back(), i);
            if (arr(a).kind == 'i') for (double& v : r) v = std::trunc(v);
            return scalar_or(make(arr(a).shape, arr(a).kind, std::move(r)));
        };
        f["select"] = [](Args& x) {
            only(x, {"default"}, "select");
            auto conds = items_of(need(x, 0, "condlist")), choices = items_of(need(x, 1, "choicelist"));
            const V* d = x.get(2, "default");
            V r = d ? *d : integer(0);
            for (size_t k = std::min(conds.size(), choices.size()); k-- > 0;) {
                V c = array_of(conds[k]), a = array_of(choices[k]), b = array_of(r);
                Shape s = common(common(arr(c).shape, arr(a).shape), arr(b).shape);
                auto m = numbers(broadcast(c, s)), p = numbers(broadcast(a, s)), q = numbers(broadcast(b, s));
                for (size_t i = 0; i < m.size(); ++i) if (m[i] == 0) p[i] = q[i];
                r = scalar_or(make(s, wider(arr(a).kind, arr(b).kind), std::move(p)));
            }
            return r;
        };
        f["nonzero"] = [f](Args& x) { return f.at("where")(x); };
        f["flatnonzero"] = [f](Args& x) { Args y; y.a = {flat_copy(need(x, 0, "a"))}; return f.at("where")(y).as<ListObj>().v[0]; };
        f["argwhere"] = [f](Args& x) { Args y; y.a = {need(x, 0, "a")}; auto w = f.at("where")(y).as<ListObj>().v; return transposed(stacked(w, 0)); };
        f["clip"] = clip;
        f["round"] = f["around"] = rounded;
        f["sort"] = [](Args& x) { return sorted(x, false); };
        f["argsort"] = [](Args& x) { return sorted(x, true); };
        f["cumsum"] = [](Args& x) { return cumulative(x, false); };
        f["cumprod"] = [](Args& x) { return cumulative(x, true); };
        f["diff"] = [](Args& x) {
            only(x, {"axis"}, "diff");
            if (x.a.size() > 1) throw Unsupported("np.diff with more arguments");
            V last = integer(-1);
            const V* ax = x.key("axis");
            return along(need(x, 0, "a"), ax ? ax : &last, [](std::vector<double>& d) { std::vector<double> r; for (size_t k = 1; k < d.size(); ++k) r.push_back(d[k] - d[k - 1]); return r; });
        };
        f["gradient"] = [](Args& x) {
            only(x, {}, "gradient");
            V a = array_of(need(x, 0, "f"), 'f');
            if (arr(a).shape.size() != 1 || x.a.size() > 2) throw Unsupported("np.gradient of this");
            auto y = numbers(a);
            size_t n = y.size();
            if (n < 2) raise("ValueError", "Shape of array too small to calculate a numerical gradient");
            std::vector<double> r(n);
            if (x.a.size() == 2 && !x.a[1].number()) {
                auto p = numbers(array_of(x.a[1], 'f'));
                if (p.size() != n) raise("ValueError", "when 1d, distances must match the length of the corresponding dimension");
                bool even = true;
                for (size_t k = 2; k < n; ++k) even &= p[k] - p[k - 1] == p[1] - p[0];
                for (size_t k = 1; k + 1 < n; ++k) {
                    double h = p[k] - p[k - 1], g = p[k + 1] - p[k];
                    r[k] = even ? (y[k + 1] - y[k - 1]) / (2. * h) : -g / (h * (h + g)) * y[k - 1] + (g - h) / (h * g) * y[k] + h / (g * (h + g)) * y[k + 1];
                }
                r[0] = (y[1] - y[0]) / (p[1] - p[0]);
                r[n - 1] = (y[n - 1] - y[n - 2]) / (p[n - 1] - p[n - 2]);
            } else {
                double h = x.a.size() == 2 ? x.a[1].real() : 1;
                for (size_t k = 1; k + 1 < n; ++k) r[k] = (y[k + 1] - y[k - 1]) / (2. * h);
                r[0] = (y[1] - y[0]) / h;
                r[n - 1] = (y[n - 1] - y[n - 2]) / h;
            }
            return make({(long long)n}, 'f', std::move(r));
        };
        f["trapezoid"] = f["trapz"] = [](Args& x) {
            only(x, {"x", "dx"}, "trapezoid");
            V a = array_of(need(x, 0, "y"), 'f');
            if (arr(a).shape.size() != 1) throw Unsupported("np.trapezoid of this");
            auto y = numbers(a);
            const V *p = x.get(1, "x"), *h = x.get(2, "dx");
            std::vector<double> q, t;
            if (given(p)) q = numbers(array_of(*p, 'f'));
            for (size_t k = 1; k < y.size(); ++k) t.push_back((q.empty() ? (h ? to_real(*h) : 1) : q[k] - q[k - 1]) * (y[k] + y[k - 1]) / 2.0);
            return real(sum_of(t), true);
        };
        f["convolve"] = [](Args& x) {
            only(x, {"mode"}, "convolve");
            V a = array_of(need(x, 0, "a")), b = array_of(need(x, 1, "v"));
            auto p = numbers(a), q = numbers(b);
            if (p.empty() || q.empty()) raise("ValueError", "a cannot be empty");
            std::string mode = x.get(2, "mode") ? text(*x.get(2, "mode")) : "full";
            size_t n = p.size(), m = q.size();
            std::vector<double> r(n + m - 1, 0);
            for (size_t i = 0; i < n; ++i) for (size_t j = 0; j < m; ++j) r[i + j] += p[i] * q[j];
            size_t small = std::min(n, m), big = std::max(n, m);
            if (mode == "same") r = std::vector<double>(r.begin() + (long long)((small - 1) / 2), r.begin() + (long long)((small - 1) / 2 + big));
            else if (mode == "valid") r = std::vector<double>(r.begin() + (long long)(small - 1), r.begin() + (long long)big);
            long long l = (long long)r.size();
            return make({l}, wider(arr(a).kind, arr(b).kind), std::move(r));
        };
        f["polyval"] = [](Args& x) {
            V r = integer(0, true);
            const V& at = need(x, 1, "x");
            V q = at.number() ? at : array_of(at);
            for (auto& c : items_of(need(x, 0, "p"))) r = binary(Op::Add, binary(Op::Mul, r, q), c);
            return r;
        };
        f["poly1d"] = [f](Args& x) {
            only(x, {}, "poly1d");
            if (x.a.size() != 1) throw Unsupported("poly1d with roots");
            V p = array_of(x.a[0]);
            std::string text;
            for (double c : numbers(p)) text += (text.empty() ? "[" : ", ") + float_repr(c);
            auto polyval = f.at("polyval");
            return native("poly1d(" + text + "]", [p, polyval](Args& y) { Args z; z.a = {p, need(y, 0, "x")}; return polyval(z); });
        };
        f["vectorize"] = [](Args& x) {
            only(x, {}, "vectorize");
            const V g = need(x, 0, "pyfunc");
            if (x.a.size() != 1) throw Unsupported("vectorize with more arguments");
            V r = native("vectorize", [g](Args& y) {
                if (y.a.size() != 1 || !y.k.empty()) throw Unsupported("a vectorized function of several arguments");
                if (y.a[0].number()) return call(g, y);
                V a = array_of(y.a[0]);
                std::vector<V> out;
                for (double v : numbers(a)) { Args one; one.a = {arr(a).kind == 'i' ? integer((long long)v, true) : real(v, true)}; out.push_back(call(g, one)); }
                V flat = array_of(list(out));
                return make(arr(a).shape, arr(flat).kind, numbers(flat));
            });
            r.as<NativeObj>().made_of = {g};
            return r;
        };
        f["dot"] = [](Args& x) {
            const V &a = need(x, 0, "a"), &b = need(x, 1, "b");
            if (a.number() || b.number()) return array_binary(Op::Mul, a, b);
            V p = array_of(a), q = array_of(b);
            return matmul(arr(p).kind == 'O' ? copy_as(p, 'f') : p, arr(q).kind == 'O' ? copy_as(q, 'f') : q);
        };
        f["matmul"] = [](Args& x) { return matmul(array_of(need(x, 0, "a")), array_of(need(x, 1, "b"))); };
        f["cross"] = [](Args& x) { if (x.a.size() != 2 || !x.k.empty()) throw Unsupported("np.cross"); return cross(x.a[0], x.a[1]); };
        f["outer"] = [](Args& x) { V a = flat_copy(need(x, 0, "a")), b = flat_copy(need(x, 1, "b")); return array_binary(Op::Mul, reshaped(a, {(long long)arr(a).size(), 1}), b); };
        f["meshgrid"] = [](Args& x) {
            only(x, {"indexing"}, "meshgrid");
            const V* m = x.key("indexing");
            bool ij = m && text(*m) == "ij";
            if (x.a.size() != 2) throw Unsupported("np.meshgrid of other than two arrays");
            V a = flat_copy(x.a[0]), b = flat_copy(x.a[1]);
            long long n = (long long)arr(a).size(), k = (long long)arr(b).size();
            Shape s = ij ? Shape{n, k} : Shape{k, n};
            V p = broadcast(ij ? reshaped(a, {n, 1}) : a, s), q = broadcast(ij ? b : reshaped(b, {k, 1}), s);
            return list({copy_as(p, arr(a).kind), copy_as(q, arr(b).kind)}, T::Tuple);
        };
        f["reshape"] = [](Args& x) { return reshaped(array_of(need(x, 0, "a")), shape_from(need(x, 1, "shape"))); };
        f["ravel"] = [](Args& x) { return flat_copy(need(x, 0, "a")); };
        f["transpose"] = [](Args& x) { if (x.a.size() != 1) throw Unsupported("np.transpose with axes"); return transposed(array_of(x.a[0])); };
        f["copy"] = [](Args& x) { V a = array_of(need(x, 0, "a")); return copy_as(a, arr(a).kind); };
        f["roll"] = [](Args& x) {
            only(x, {"axis"}, "roll");
            V a = array_of(need(x, 0, "a"));
            long long n = to_index(need(x, 1, "shift"));
            Shape s = arr(a).shape;
            const V* ax = x.get(2, "axis");
            V r = along(a, ax, [n](std::vector<double>& d) { long long m = (long long)d.size(); if (m) std::rotate(d.begin(), d.begin() + (((-n) % m) + m) % m, d.end()); return d; });
            return given(ax) ? r : reshaped(r, s);
        };
        f["repeat"] = [](Args& x) {
            only(x, {"axis"}, "repeat");
            long long n = to_index(need(x, 1, "repeats"));
            return along(need(x, 0, "a"), x.get(2, "axis"), [n](std::vector<double>& d) { std::vector<double> r; for (double e : d) r.insert(r.end(), (size_t)std::max(0LL, n), e); return r; });
        };
        f["searchsorted"] = [](Args& x) {
            only(x, {"side"}, "searchsorted");
            auto d = numbers(array_of(need(x, 0, "a")));
            const V* s = x.get(2, "side");
            bool right = s && text(*s) == "right";
            return elementwise("searchsorted", array_of(need(x, 1, "v")), [&](double v) { return (double)((right ? std::upper_bound(d.begin(), d.end(), v) : std::lower_bound(d.begin(), d.end(), v)) - d.begin()); }, true, 'i');
        };
        f["isclose"] = [](Args& x) {
            only(x, {"rtol", "atol"}, "isclose");
            const V *r = x.get(2, "rtol"), *t = x.get(3, "atol");
            const double rel = r ? to_real(*r) : 1e-5, abs = t ? to_real(*t) : 1e-8;
            return pairwise(need(x, 0, "a"), need(x, 1, "b"), [=](double a, double b) { return (double)(a == b || std::fabs(a - b) <= abs + rel * std::fabs(b)); }, 'b');
        };
        f["allclose"] = [f](Args& x) { V c = f.at("isclose")(x); return boolean(c.t == T::Arr ? truth(array_attr(c, "all").as<NativeObj>().f(*std::make_unique<Args>())) : truth(c)); };
        f["array_equal"] = [](Args& x) { V a = array_of(need(x, 0, "a")), b = array_of(need(x, 1, "b")); return boolean(arr(a).shape == arr(b).shape && numbers(a) == numbers(b)); };
        f["expand_dims"] = [](Args& x) { V a = array_of(need(x, 0, "a")); Shape s = arr(a).shape; size_t ax = axis_of(to_index(need(x, 1, "axis")), s.size() + 1); s.insert(s.begin() + (long long)ax, 1); return reshaped(a, s); };
        f["ndim"] = [](Args& x) { return integer((long long)arr(array_of(need(x, 0, "a"))).shape.size()); };
        f["shape"] = [](Args& x) { return array_attr(array_of(need(x, 0, "a")), "shape"); };
        f["size"] = [](Args& x) { return integer((long long)arr(array_of(need(x, 0, "a"))).size()); };
        f["squeeze"] = [](Args& x) { V a = array_of(need(x, 0, "a")); Args y; y.a.assign(x.a.begin() + 1, x.a.end()); y.k = x.k; return array_attr(a, "squeeze").as<NativeObj>().f(y); };
        f["percentile"] = [](Args& x) {
            only(x, {}, "percentile");
            if (x.a.size() != 2 || !x.a[1].number()) throw Unsupported("np.percentile of this");
            double q = x.a[1].real() / 100;
            return reduce(x.a[0], nullptr, false, 'f', [q](std::vector<double>& d) {
                std::sort(d.begin(), d.end());
                double p = q * (double)(d.size() - 1);
                size_t k = (size_t)p;
                return k + 1 < d.size() ? d[k] + (d[k + 1] - d[k]) * (p - (double)k) : d[k];
            });
        };
        f["float64"] = f["double"] = [](Args& x) { return x.a[0].t == T::Arr ? copy_as(x.a[0], 'f') : real(to_real(x.a[0]), true); };
        f["int64"] = f["intp"] = [](Args& x) { return x.a[0].t == T::Arr ? copy_as(x.a[0], 'i') : integer((long long)to_real(x.a[0]), true); };
        f["uint8"] = [](Args& x) {  // the pixels of a picture written out; anything that is computed with would have to wrap at 256
            if (x.a.size() != 1 || x.a[0].t != T::List) throw Unsupported("np.uint8 of this");
            V a = array_of(x.a[0], 'i');
            if (a.as<ArrObj>().shape.size() < 2) throw Unsupported("np.uint8 of this");
            for (double v : *a.as<ArrObj>().d) if (!(v >= 0 && v <= 255)) throw Unsupported("np.uint8 of numbers outside 0..255");
            return a;
        };
        return t;
    }();
    auto m = std::make_shared<ModuleObj>();
    m->name = "numpy";
    for (auto& [n, f] : *table) m->attrs[n] = native(n, f, n == "float64" || n == "int64" || n == "double" || n == "intp");
    for (auto n : {"ndarray", "floating", "integer", "number", "bool_"}) m->attrs[n] = native(n, [n](Args&) -> V { throw Unsupported(std::string("np.") + n); }, true);
    m->attrs["pi"] = real(3.141592653589793);
    m->attrs["e"] = real(2.718281828459045);
    m->attrs["inf"] = real(kInf);
    m->attrs["nan"] = real(kNaN);
    m->attrs["newaxis"] = none();
    auto l = std::make_shared<ModuleObj>();
    l->name = "numpy.linalg";
    l->attrs["norm"] = native("norm", norm);
    l->attrs["solve"] = native("solve", [](Args& x) { return solve(need(x, 0, "a"), need(x, 1, "b"), false); });
    l->attrs["det"] = native("det", [](Args& x) { return solve(need(x, 0, "a"), none(), true); });
    l->attrs["inv"] = native("inv", [](Args& x) {
        V a = array_of(need(x, 0, "a"));
        long long n = arr(a).shape.empty() ? 0 : arr(a).shape[0];
        V one = array_new({n, n});
        for (long long k = 0; k < n; ++k) (*arr(one).d)[(size_t)(k * n + k)] = 1;
        return solve(a, one, false);
    });
    l->attrs["matrix_power"] = native("matrix_power", [](Args& x) {
        V a = array_of(need(x, 0, "a"));
        long long p = to_index(need(x, 1, "n")), n = arr(a).shape.empty() ? 0 : arr(a).shape[0];
        if (arr(a).shape != Shape{n, n}) raise("LinAlgError", "Last 2 dimensions of the array must be square");
        V one = array_new({n, n}, p < 0 ? 'f' : arr(a).kind);
        for (long long k = 0; k < n; ++k) (*arr(one).d)[(size_t)(k * n + k)] = 1;
        if (p < 0) { V i = array_new({n, n}); for (long long k = 0; k < n; ++k) (*arr(i).d)[(size_t)(k * n + k)] = 1; a = solve(a, i, false); p = -p; }
        if (p > 10000) throw Unsupported("a very large matrix power");
        for (; p > 0; --p) one = matmul(one, a);
        return one;
    });
    m->attrs["linalg"] = object(T::Module, l);
    auto random = std::make_shared<ModuleObj>();
    random->name = "numpy.random";
    m->attrs["random"] = object(T::Module, random);
    return object(T::Module, m);
}

}  // namespace mc::py
