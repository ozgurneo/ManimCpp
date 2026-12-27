// The parts of Python's library that scripts with data use, for the runner: collections, and what is written in Python itself
// below. (random and numpy.random: py_random.cpp.) What is not here ends the run (Unsupported).
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "core/graphing.h"
#include "core/math.h"
#include "py_value.h"

namespace mc::py {
namespace {
using Attrs = std::map<std::string, V>;

const V& need(const Args& x, size_t at, const char* name = nullptr) {
    if (at < x.a.size()) return x.a[at];
    if (name) if (const V* v = x.key(name)) return *v;
    raise("TypeError", "missing an argument");
}
void only(const Args& x, std::initializer_list<const char*> names, const char* what) {
    for (auto& k : x.k) if (std::none_of(names.begin(), names.end(), [&](const char* n) { return k.first == n; })) throw Unsupported(std::string(what) + "(" + k.first + "=...)");
}

}  // namespace

// ---------------------------------------------------------------------------------------------- collections
void make_collections(Attrs& m) {
    auto def = [&](const char* n, std::function<V(Args&)> f) { m[n] = native(n, std::move(f), true); };
    auto fill = [](DictObj& d, const Args& x, size_t from) {
        if (x.a.size() > from) {
            if (x.a[from].t == T::Dict) for (auto& [k, v] : x.a[from].as<DictObj>().items) d.set(k, v);
            else for (auto& p : items_of(x.a[from])) { auto q = items_of(p); if (q.size() != 2) raise("ValueError", "dictionary update sequence"); d.set(q[0], q[1]); }
        }
        for (auto& [k, v] : x.k) d.set(str(k), v);
    };
    def("defaultdict", [fill](Args& x) { auto d = std::make_shared<DictObj>(); if (!x.a.empty()) d->make = x.a[0]; fill(*d, x, 1); return object(T::Dict, d); });
    def("ChainMap", [](Args& x) {  // (as one dictionary: the first that has a key gives the value)
        auto d = std::make_shared<DictObj>();
        for (size_t k = x.a.size(); k-- > 0;) { if (x.a[k].t != T::Dict) throw Unsupported("ChainMap of this"); for (auto& [a, b] : x.a[k].as<DictObj>().items) d->set(a, b); }
        return object(T::Dict, d);
    });
    def("OrderedDict", [fill](Args& x) { auto d = std::make_shared<DictObj>(); fill(*d, x, 0); return object(T::Dict, d); });
    def("Counter", [fill](Args& x) {
        auto d = std::make_shared<DictObj>();
        d->counts = true;
        if (!x.a.empty() && x.a[0].t != T::Dict) {
            if (!x.k.empty()) throw Unsupported("this Counter");
            for (auto& v : items_of(x.a[0])) { V* n = d->find(v); if (n) *n = integer(n->i + 1); else d->set(v, integer(1)); }
        } else fill(*d, x, 0);
        return object(T::Dict, d);
    });
    def("deque", [](Args& x) {
        only(x, {"maxlen"}, "deque");
        const V* m = x.get(1, "maxlen");
        V l = list(x.a.empty() ? std::vector<V>() : items_of(x.a[0]));
        l.as<ListObj>().deque = true;
        if (m && m->t != T::None) {
            auto& v = l.as<ListObj>().v;
            const long long most = l.as<ListObj>().most = to_index(*m);
            if ((long long)v.size() > most) v.erase(v.begin(), v.end() - most);
        }
        return l;
    });
    def("namedtuple", [](Args& x) {
        only(x, {"defaults"}, "namedtuple");
        auto names = std::make_shared<std::vector<std::string>>();
        const V& f = need(x, 1);
        if (f.t == T::Str) {
            std::string word;
            for (char c : text(f) + " ") if (c == ' ' || c == ',' || c == '\t' || c == '\n') { if (!word.empty()) names->push_back(word); word.clear(); } else word += c;
        } else for (auto& v : items_of(f)) names->push_back(text(v));
        std::vector<V> last;
        if (const V* d = x.key("defaults"); d && d->t != T::None) last = items_of(*d);
        const std::string kind = text(need(x, 0));
        return native(kind, [names, last, kind](Args& y) {
            std::vector<V> v = y.a;
            if (v.size() > names->size()) raise("TypeError", "too many arguments");
            for (size_t k = v.size(); k < names->size(); ++k) {
                if (const V* w = y.key((*names)[k].c_str())) v.push_back(*w);
                else if (k + last.size() >= names->size()) v.push_back(last[k + last.size() - names->size()]);
                else raise("TypeError", "missing an argument: '" + (*names)[k] + "'");
            }
            V t = list(v, T::Tuple);
            t.as<ListObj>().names = names;
            t.as<ListObj>().kind = kind;
            return t;
        }, true);
    });
}

// ---- what is written in Python itself: run by the runner the first time a script asks for one of these (numpy.linalg.eigh is
// numpy_linalg__eigh). Eigenvalues only of 2 by 2 matrices, the way LAPACK finds them: the signs of the vectors are its own.
const std::string& python_library() {
    static const std::string all = std::string(R"py(
from collections import namedtuple
def numpy__average(a, axis=None, weights=None):
    a = np.asarray(a)
    if weights is None:
        return np.mean(a, axis=axis)
    w = np.asarray(weights)
    if axis is not None or a.shape != w.shape:
        unsupported("this np.average")
    return np.sum(a * w) / np.sum(w)
def numpy__histogram(a, bins=10, range=None, density=None, weights=None):
    a = np.ravel(np.asarray(a))
    if weights is not None or isinstance(bins, str):
        unsupported("this np.histogram")
    if isinstance(bins, (int, float)):
        if range is not None:
            first, last = range
        elif a.size == 0:
            first, last = 0, 1
        else:
            first, last = np.min(a), np.max(a)
        if first == last:
            first, last = first - 0.5, last + 0.5
        edges = np.linspace(first, last, int(bins) + 1)
    else:
        edges = np.asarray(bins)
    s = np.sort(a)
    cum = np.append(np.searchsorted(s, edges[:-1], "left"), np.searchsorted(s, edges[-1], "right"))
    n = np.diff(cum)
    if density:
        return n / np.diff(edges) / np.sum(n), edges
    return n, edges
def numpy__histogram_bin_edges(a, bins=10, range=None, weights=None):
    return numpy__histogram(a, bins, range)[1]
def _least(a, b):
    t = np.transpose(a)
    m = np.dot(t, a)
    x = np.linalg.solve(m, np.dot(t, b))
    for _ in (1, 2):
        x = x + np.linalg.solve(m, np.dot(t, b - np.dot(a, x)))
    return x
def numpy__vander(x, N=None, increasing=False):
    x = np.asarray(x)
    n = x.size if N is None else N
    return np.stack([x ** (k if increasing else n - 1 - k) for k in range(n)], axis=1)
def numpy__polyfit(x, y, deg, rcond=None, full=False, w=None, cov=False):
    x, y = np.asarray(x) + 0.0, np.asarray(y) + 0.0
    if full or cov or w is not None or y.ndim != 1:
        unsupported("this np.polyfit")
    a = numpy__vander(x, deg + 1)
    scale = np.sqrt(np.sum(a * a, axis=0))
    return _least(a / scale, y) / scale
def numpy_linalg__lstsq(a, b, rcond=None):
    a, b = np.asarray(a) + 0.0, np.asarray(b) + 0.0
    x = _least(a, b)
    r = b - np.dot(a, x)
    rest = np.sum(r * r, axis=0)
    m, n = a.shape
    return x, (np.array([rest]) if np.ndim(rest) == 0 else rest) if m > n else np.array([]), n, None
def numpy_linalg__matrix_power(a, n):
    a = np.asarray(a)
    if n < 0:
        a, n = np.linalg.inv(a), -n
    r = np.eye(len(a)) if a.dtype == float else np.eye(len(a), dtype=int)
    for _ in range(n):
        r = np.dot(r, a)
    return r
def numpy_linalg__matrix_rank(a):
    m = [[float(v) for v in row] for row in np.asarray(a).tolist()]
    big = max(abs(v) for row in m for v in row)
    rank = 0
    for c in range(len(m[0])):
        p = max(range(rank, len(m)), key=lambda r: abs(m[r][c]), default=None)
        if p is None or abs(m[p][c]) <= big * 1e-13 * max(len(m), len(m[0])):
            continue
        m[rank], m[p] = m[p], m[rank]
        for r in range(rank + 1, len(m)):
            f = m[r][c] / m[rank][c]
            m[r] = [u - f * v for u, v in zip(m[r], m[rank])]
        rank += 1
    return rank
def _two(a, what):
    a = np.asarray(a) * 1.0
    if a.shape != (2, 2):
        unsupported(what + " of other than a 2 by 2 matrix")
    return a.tolist()
def _sign(a, b):
    return math.copysign(abs(a), b)
_Eigh = namedtuple("EighResult", ["eigenvalues", "eigenvectors"])
def numpy_linalg__eigh(a, UPLO="L"):  # LAPACK's dlaev2, and the smaller value first
    (a, _), (b, c) = _two(a, "np.linalg.eigh")
    sm, df = a + c, a - c
    adf, tb = abs(df), b + b
    ab = abs(tb)
    acmx, acmn = (a, c) if abs(a) > abs(c) else (c, a)
    rt = adf * math.sqrt(1 + (ab / adf) ** 2) if adf > ab else ab * math.sqrt(1 + (adf / ab) ** 2) if adf < ab else ab * math.sqrt(2)
    if b == 0:
        return _Eigh(np.array([a, c]), np.array([[1.0, 0.0], [0.0, 1.0]])) if a <= c else _Eigh(np.array([c, a]), np.array([[0.0, 1.0], [1.0, 0.0]]))
    if sm < 0:
        rt1, sgn1 = 0.5 * (sm - rt), -1
        rt2 = (acmx / rt1) * acmn - (b / rt1) * b
    elif sm > 0:
        rt1, sgn1 = 0.5 * (sm + rt), 1
        rt2 = (acmx / rt1) * acmn - (b / rt1) * b
    else:
        rt1, rt2, sgn1 = 0.5 * rt, -0.5 * rt, 1
    cs, sgn2 = (df + rt, 1) if df >= 0 else (df - rt, -1)
    if abs(cs) > ab:
        ct = -tb / cs
        sn = 1 / math.sqrt(1 + ct * ct)
        co = ct * sn
    else:
        tn = -cs / tb
        co = 1 / math.sqrt(1 + tn * tn)
        sn = tn * co
    if sgn1 == sgn2:
        co, sn = -sn, co
    if rt1 <= rt2:
        return _Eigh(np.array([rt1, rt2]), np.array([[co, -sn], [sn, co]]))
    return _Eigh(np.array([rt2, rt1]), np.array([[-sn, co], [co, sn]]))
def numpy_linalg__eigvalsh(a, UPLO="L"):
    return numpy_linalg__eigh(a)[0]
def _eig(m):  # LAPACK's dlanv2 (np.linalg.eig itself is left to Python: newer versions of NumPy give complex numbers there)
    (a, b), (c, d) = _two(m, "np.linalg.eig")
    cs, sn = 1.0, 0.0
    if c == 0:
        pass
    elif b == 0:
        cs, sn = 0.0, 1.0
        a, b, c, d = d, -c, 0.0, a
    else:
        p, bcmax = 0.5 * (a - d), max(abs(b), abs(c))
        bcmis = min(abs(b), abs(c)) * _sign(1, b) * _sign(1, c)
        scale = max(abs(p), bcmax)
        z = p / scale * p + bcmax / scale * bcmis
        if z < 0:
            unsupported("complex eigenvalues")
        z = p + _sign(math.sqrt(scale) * math.sqrt(z), p)
        a = d + z
        d = d - bcmax / z * bcmis
        tau = math.hypot(c, z)
        cs, sn = z / tau, c / tau
        b = b - c
    if a == d and b != 0:
        x, y = -b / 2.220446049250313e-16 / max(abs(a), 1e-300), 1.0
    else:
        x, y = (-b / (a - d) if b != 0 else 0.0), 1.0
    u, v = x * cs - y * sn, x * sn + y * cs
    n = math.hypot(u, v)
    return np.array([a, d]), np.array([[cs, u / n], [sn, v / n]])
def numpy__roots(p):
    p = [float(v) for v in p]
    while p and p[0] == 0:
        p = p[1:]
    zeros = 0
    while p and p[-1] == 0:
        p, zeros = p[:-1], zeros + 1
    if len(p) <= 1:
        r = []
    elif len(p) == 2:
        r = [-p[1] / p[0]]
    elif len(p) == 3:
        r = list(_eig([[-p[1] / p[0], -p[2] / p[0]], [1.0, 0.0]])[0])
    else:
        unsupported("np.roots of a higher degree")
    return np.array(r + [0.0] * zeros)
def numpy__polyder(p, m=1):
    p = np.asarray(p)
    for _ in range(m):
        p = p[:-1] * np.arange(len(p) - 1, 0, -1)
    return p
def numpy__polyint(p, m=1, k=0):
    p = np.asarray(p)
    for _ in range(m):
        p = np.append(p / np.arange(len(p), 0, -1), k + 0.0)
    return p
class numpy__poly1d:
    def __init__(self, c_or_r, r=False):
        if r:
            c = np.array([1.0])
            for z in c_or_r:
                c = np.convolve(c, [1.0, -z])
        else:
            c = np.asarray(c_or_r.coeffs if isinstance(c_or_r, numpy__poly1d) else c_or_r)
        self.coeffs = self.c = self.coef = self.coefficients = c
        self.order = self.o = len(c) - 1
    @property
    def roots(self):
        return numpy__roots(self.coeffs)
    r = roots
    def __call__(self, x):
        return np.polyval(self.coeffs, x)
    def __len__(self):
        return self.order
    def __getitem__(self, k):
        return self.coeffs[self.order - k] if 0 <= k <= self.order else 0
    def deriv(self, m=1):
        return numpy__poly1d(numpy__polyder(self.coeffs, m))
    def integ(self, m=1, k=0):
        return numpy__poly1d(numpy__polyint(self.coeffs, m, k))
def numpy__flip(m, axis=None):
    m = np.asarray(m)
    if m.ndim == 1 or (axis is not None and axis % m.ndim == 0):
        return m[::-1]
    return m[::-1, ::-1] if axis is None else m[:, ::-1]
def numpy__tile(a, reps):
    a = np.asarray(a)
    if isinstance(reps, int):
        return np.concatenate([a] * reps, axis=-1) if a.ndim else np.full(reps, a.item())
    row = np.atleast_2d(np.concatenate([np.atleast_1d(a)] * reps[-1], axis=-1))
    if len(reps) > 2:
        unsupported("np.tile of this")
    return np.concatenate([row] * reps[0], axis=0) if len(reps) == 2 else np.tile(a, reps[0])
def numpy__unique(a, return_index=False, return_inverse=False, return_counts=False):
    a = np.ravel(a)
    s = np.sort(a)
    if s.size:
        s = s[np.append([True], s[1:] != s[:-1])]
    if not (return_index or return_inverse or return_counts):
        return s
    v, out = a.tolist(), [s]
    if return_index:
        out.append(np.array([v.index(u) for u in s.tolist()]))
    if return_inverse:
        out.append(np.searchsorted(s, a))
    if return_counts:
        out.append(np.array([v.count(u) for u in s.tolist()]))
    return tuple(out)
def numpy__trace(a):
    return np.sum(np.diag(np.asarray(a)))
def numpy__triu(m, k=0):
    m = np.asarray(m)
    return np.array([[v if c - r >= k else 0 * v for c, v in enumerate(row)] for r, row in enumerate(m.tolist())])
def numpy__tril(m, k=0):
    m = np.asarray(m)
    return np.array([[v if c - r <= k else 0 * v for c, v in enumerate(row)] for r, row in enumerate(m.tolist())])
def numpy__fmod(a, b):
    r = np.abs(a) % np.abs(b)
    return np.where(np.asarray(a) < 0, -r, r)
def numpy__floor_divide(a, b):
    return np.asarray(a) // np.asarray(b) if np.ndim(a) or np.ndim(b) else a // b
def numpy__inner(a, b):
    return np.dot(a, np.transpose(b)) if np.ndim(b) > 1 else np.dot(a, b)
def numpy__vdot(a, b):
    return np.dot(np.ravel(a), np.ravel(b))
def numpy__kron(a, b):
    a, b = np.asarray(a), np.asarray(b)
    if a.ndim == 1 and b.ndim == 1:
        return np.ravel(np.outer(a, b))
    return np.vstack([np.hstack([v * b for v in row]) for row in a])
def numpy__cov(m, y=None, rowvar=True, bias=False, ddof=None):
    m = np.atleast_2d(np.asarray(m) + 0.0)
    if not rowvar and m.shape[0] != 1:
        m = np.transpose(m)
    if y is not None:
        m = np.vstack([m, np.asarray(y) + 0.0])
    d = m - np.mean(m, axis=1)[:, None]
    c = np.dot(d, np.transpose(d)) / (m.shape[1] - ((0 if bias else 1) if ddof is None else ddof))
    return c if len(c) > 1 else c[0][0]
def numpy__corrcoef(x, y=None, rowvar=True):
    c = numpy__cov(x, y, rowvar)
    if np.ndim(c) == 0:
        return c / c
    s = np.sqrt(np.diag(c))
    return np.clip(c / s[:, None] / s[None, :], -1, 1)
def numpy__atleast_2d(a):
    a = np.asarray(a)
    return a.reshape(1, -1) if a.ndim < 2 else a
)py") + R"py(def numpy__array_split(a, n, axis=0):
    a = np.asarray(a)
    if axis != 0:
        unsupported("np.array_split along an axis")
    if not isinstance(n, int):
        cut = [0] + [int(v) for v in n] + [len(a)]
        return [a[i:j] for i, j in zip(cut, cut[1:])]
    size, extra = divmod(len(a), n)
    out, at = [], 0
    for k in range(n):
        end = at + size + (1 if k < extra else 0)
        out.append(a[at:end])
        at = end
    return out
def numpy__split(a, n, axis=0):
    if isinstance(n, int) and len(a) % n:
        raise ValueError("array split does not result in an equal division")
    return numpy__array_split(a, n, axis)
def numpy__delete(a, obj, axis=None):
    a = np.asarray(a)
    if axis is None:
        a = np.ravel(a)
    elif axis != 0:
        unsupported("np.delete along an axis")
    if isinstance(obj, slice):
        unsupported("np.delete of a slice")
    gone = {int(k) % len(a) for k in ([obj] if np.ndim(obj) == 0 else obj)}
    keep = [k for k in range(len(a)) if k not in gone]
    return a[keep] if keep else a[:0]
def numpy__insert(a, obj, values, axis=None):
    a = np.asarray(a)
    if (axis is None and a.ndim > 1) or axis not in (None, 0) or np.ndim(obj):
        unsupported("this np.insert")
    k = int(obj) + (len(a) if obj < 0 else 0)
    v = [values] if np.ndim(values) == a.ndim - 1 else list(values)
    return np.array(list(a[:k]) + v + list(a[k:]))
def numpy__intersect1d(a, b):
    b = set(np.ravel(b).tolist())
    return np.array([v for v in np.unique(a).tolist() if v in b])
def numpy__union1d(a, b):
    return np.unique(np.concatenate([np.ravel(a), np.ravel(b)]))
def numpy__setdiff1d(a, b):
    b = set(np.ravel(b).tolist())
    return np.array([v for v in np.unique(a).tolist() if v not in b])
def numpy__isin(a, b, invert=False):
    b, a = set(np.ravel(b).tolist()), np.asarray(a)
    return np.array([(v in b) != invert for v in np.ravel(a).tolist()]).reshape(a.shape)
def numpy__digitize(x, bins, right=False):
    if bins[-1] < bins[0]:
        unsupported("np.digitize with falling edges")
    return np.searchsorted(bins, x, "left" if right else "right")
def numpy__rot90(m, k=1):
    m = np.asarray(m)
    for _ in range(k % 4):
        m = np.transpose(m)[::-1]
    return m
def numpy__fliplr(m):
    return np.asarray(m)[:, ::-1]
def numpy__flipud(m):
    return np.asarray(m)[::-1]
def numpy__swapaxes(a, i, j):
    a = np.asarray(a)
    return a if i % a.ndim == j % a.ndim else np.transpose(a) if a.ndim == 2 else unsupported("np.swapaxes of this")
def numpy__quantile(a, q):
    return np.percentile(a, q * 100) if np.ndim(q) == 0 else np.array([np.percentile(a, v * 100) for v in q])
def _real_ones(a):
    a = np.ravel(np.asarray(a))
    return a[~np.isnan(a)]
def numpy__nanmax(a):
    return np.max(_real_ones(a))
def numpy__nanmin(a):
    return np.min(_real_ones(a))
def numpy__nanmean(a):
    return np.mean(_real_ones(a))
def numpy__nansum(a):
    return np.sum(_real_ones(a))
def numpy__fromiter(it, dtype=float, count=-1):
    return np.array(list(it), dtype=dtype)
def numpy__fromfunction(f, shape, dtype=float):
    if len(shape) == 1:
        return f(np.arange(shape[0], dtype=dtype))
    a, b = np.meshgrid(np.arange(shape[0], dtype=dtype), np.arange(shape[1], dtype=dtype), indexing="ij")
    return f(a, b)
def numpy__vectorize(pyfunc=None, otypes=None):
    def run(*args):
        args = [np.asarray(a) for a in args]
        shape = max((a.shape for a in args), key=len)
        if shape == ():
            return pyfunc(*[a.item() for a in args])
        flat = [np.ravel(a) if a.shape == shape else [a.item()] * int(np.prod(shape)) if a.shape == () else unsupported("this np.vectorize") for a in args]
        return np.array([pyfunc(*z) for z in zip(*flat)]).reshape(shape)
    return run
def numpy__apply_along_axis(f, axis, a, *args, **kwargs):
    a = np.asarray(a)
    if a.ndim == 1:
        return f(a, *args, **kwargs)
    rows = a if axis % 2 == 1 else np.transpose(a)
    r = np.array([f(row, *args, **kwargs) for row in rows])
    return r if r.ndim == 1 or axis % 2 == 1 else np.transpose(r)
def numpy__ndindex(*shape):
    if len(shape) == 1 and not isinstance(shape[0], int):
        shape = tuple(shape[0])
    out = [()]
    for n in shape:
        out = [i + (k,) for i in out for k in range(n)]
    return iter(out)
def numpy__ndenumerate(a):
    a = np.asarray(a)
    return iter(list(zip(numpy__ndindex(a.shape), np.ravel(a))))
def numpy__lexsort(keys):
    keys = [list(k) for k in keys][::-1]
    return np.array(sorted(range(len(keys[0])), key=lambda i: tuple(k[i] for k in keys)))
def numpy__bincount(x, weights=None, minlength=0):
    x = [int(v) for v in x]
    out = [0] * max([minlength] + [v + 1 for v in x])
    for k, v in enumerate(x):
        out[v] += 1 if weights is None else weights[k]
    return np.array(out)
def numpy__gcd(a, b):
    return math.gcd(int(a), int(b)) if np.ndim(a) == 0 and np.ndim(b) == 0 else unsupported("np.gcd of arrays")
def numpy__lcm(a, b):
    return abs(int(a) * int(b)) // math.gcd(int(a), int(b)) if np.ndim(a) == 0 and np.ndim(b) == 0 else unsupported("np.lcm of arrays")
def numpy__fix(x):
    return np.trunc(x)
def numpy__blackman(n):
    k = np.arange(1 - n, n, 2)
    return 0.42 + 0.5 * np.cos(np.pi * k / (n - 1)) + 0.08 * np.cos(2.0 * np.pi * k / (n - 1))
def numpy__hanning(n):
    return 0.5 + 0.5 * np.cos(np.pi * np.arange(1 - n, n, 2) / (n - 1))
def numpy__hamming(n):
    return 0.54 + 0.46 * np.cos(np.pi * np.arange(1 - n, n, 2) / (n - 1))
class _Columns:
    def __getitem__(self, key):
        return np.column_stack(key if isinstance(key, tuple) else (key,))
class _Rows:
    def __getitem__(self, key):
        key = key if isinstance(key, tuple) else (key,)
        if any(isinstance(k, (slice, str)) for k in key):
            unsupported("np.r_ of a slice")
        return np.concatenate([np.atleast_1d(k) for k in key])
class _Grid:
    def __init__(self, open):
        self.open = open
    def one(self, s):
        step = 1 if s.step is None else s.step
        return np.arange(0 if s.start is None else s.start, s.stop, step)
    def __getitem__(self, key):
        if isinstance(key, slice):
            return self.one(key)
        if len(key) != 2:
            unsupported("np.mgrid of other than two ranges")
        a, b = np.meshgrid(self.one(key[0]), self.one(key[1]), indexing="ij")
        return (a[:, :1], b[:1]) if self.open else np.stack([a, b])
numpy__mgrid = _Grid(False)
numpy__ogrid = _Grid(True)
numpy__c_ = _Columns()
numpy__r_ = _Rows()
def math__prod(it, start=1):
    for v in it:
        start = start * v
    return start
def math__perm(n, k=None):
    r = 1
    for j in range(n if k is None else k):
        r *= n - j
    return r
def math__modf(x):
    whole = float(math.trunc(x))
    return (x - whole, whole)
def math__isqrt(n):
    r = int(math.sqrt(n))
    while r * r > n:
        r -= 1
    while (r + 1) * (r + 1) <= n:
        r += 1
    return r
def math__lcm(*n):
    r = 1
    for v in n:
        r = 0 if v == 0 else abs(r * v) // math.gcd(r, v)
    return r
def math__fsum(it):
    parts = []
    for x in it:
        x, i = float(x), 0
        for y in parts:
            if abs(x) < abs(y):
                x, y = y, x
            hi = x + y
            lo = y - (hi - x)
            if lo:
                parts[i] = lo
                i += 1
            x = hi
        parts[i:] = [x]
    return sum(parts[::-1], 0.0) if len(parts) < 3 else sum(sorted(parts, key=abs), 0.0)
string__ascii_lowercase = "abcdefghijklmnopqrstuvwxyz"
string__ascii_uppercase = "ABCDEFGHIJKLMNOPQRSTUVWXYZ"
string__ascii_letters = string__ascii_lowercase + string__ascii_uppercase
string__digits = "0123456789"
string__hexdigits = "0123456789abcdefABCDEF"
def operator__itemgetter(*keys):
    return (lambda x: x[keys[0]]) if len(keys) == 1 else (lambda x: tuple(x[k] for k in keys))
def operator__attrgetter(name):
    return lambda x: getattr(x, name)
def operator__add(a, b):
    return a + b
def operator__sub(a, b):
    return a - b
def operator__mul(a, b):
    return a * b
def operator__truediv(a, b):
    return a / b
def operator__neg(a):
    return -a
class abc__ABC:
    pass
def abc__abstractmethod(f):
    return f
class typing__Protocol:
    pass
typing__TYPE_CHECKING = False
def typing__TypeVar(name, *args, **kwargs):
    return None
def typing__cast(kind, x):
    return x
class logging_logger:
    def __init__(self, name="root"):
        self.name = name
    def setLevel(self, level):
        pass
    def debug(self, *args, **kwargs):
        pass
    def info(self, *args, **kwargs):
        pass
    def warning(self, *args, **kwargs):
        pass
    def error(self, *args, **kwargs):
        pass
    def exception(self, *args, **kwargs):
        pass
def logging__getLogger(name="root"):
    return logging_logger(name)
def logging__basicConfig(**kwargs):
    pass
def logging__debug(*args, **kwargs):
    pass
def logging__info(*args, **kwargs):
    pass
def logging__warning(*args, **kwargs):
    pass
def logging__error(*args, **kwargs):
    pass
logging__DEBUG = 10
logging__INFO = 20
logging__WARNING = 30
logging__ERROR = 40
def warnings__filterwarnings(*args, **kwargs):
    pass
def warnings__simplefilter(*args, **kwargs):
    pass
def warnings__warn(*args, **kwargs):
    pass
def bisect__bisect_right(a, x, lo=0, hi=None, *, key=None):
    hi = len(a) if hi is None else hi
    while lo < hi:
        mid = (lo + hi) // 2
        if x < (a[mid] if key is None else key(a[mid])):
            hi = mid
        else:
            lo = mid + 1
    return lo
def bisect__bisect(a, x, lo=0, hi=None, *, key=None):
    return bisect__bisect_right(a, x, lo, hi, key=key)
def bisect__bisect_left(a, x, lo=0, hi=None, *, key=None):
    hi = len(a) if hi is None else hi
    while lo < hi:
        mid = (lo + hi) // 2
        if (a[mid] if key is None else key(a[mid])) < x:
            lo = mid + 1
        else:
            hi = mid
    return lo
def bisect__insort(a, x, lo=0, hi=None, *, key=None):
    a.insert(bisect__bisect_right(a, x if key is None else key(x), lo, hi, key=key), x)
def bisect__insort_right(a, x, lo=0, hi=None, *, key=None):
    bisect__insort(a, x, lo, hi, key=key)
def bisect__insort_left(a, x, lo=0, hi=None, *, key=None):
    a.insert(bisect__bisect_left(a, x if key is None else key(x), lo, hi, key=key), x)
def heapq_down(heap, start, pos):
    new = heap[pos]
    while pos > start:
        parent = (pos - 1) >> 1
        if not new < heap[parent]:
            break
        heap[pos] = heap[parent]
        pos = parent
    heap[pos] = new
def heapq_up(heap, pos):
    end, start, new = len(heap), pos, heap[pos]
    child = 2 * pos + 1
    while child < end:
        if child + 1 < end and not heap[child] < heap[child + 1]:
            child += 1
        heap[pos] = heap[child]
        pos = child
        child = 2 * pos + 1
    heap[pos] = new
    heapq_down(heap, start, pos)
def heapq__heappush(heap, x):
    heap.append(x)
    heapq_down(heap, 0, len(heap) - 1)
def heapq__heappop(heap):
    last = heap.pop()
    if not heap:
        return last
    first, heap[0] = heap[0], last
    heapq_up(heap, 0)
    return first
def heapq__heapreplace(heap, x):
    first, heap[0] = heap[0], x
    heapq_up(heap, 0)
    return first
def heapq__heappushpop(heap, x):
    if heap and heap[0] < x:
        x, heap[0] = heap[0], x
        heapq_up(heap, 0)
    return x
def heapq__heapify(heap):
    for k in reversed(range(len(heap) // 2)):
        heapq_up(heap, k)
def heapq__nsmallest(n, data, key=None):
    return sorted(data, key=key)[:n]
def heapq__nlargest(n, data, key=None):
    return sorted(data, key=key, reverse=True)[:n]
def statistics__mean(data):
    data = list(data)
    s = math__fsum(data) / len(data)
    return int(s) if all(isinstance(v, int) for v in data) and s == int(s) else s
def statistics__fmean(data):
    data = list(data)
    return math__fsum(data) / len(data)
def statistics__median(data):
    d = sorted(data)
    n = len(d)
    if n == 0:
        raise ValueError("no median for empty data")
    return d[n // 2] if n % 2 else (d[n // 2 - 1] + d[n // 2]) / 2
def statistics__mode(data):
    data = list(data)
    return max(dict.fromkeys(data), key=data.count)
def statistics__variance(data):
    data = list(data)
    m = math__fsum(data) / len(data)
    return math__fsum([(v - m) ** 2 for v in data]) / (len(data) - 1)
def statistics__pvariance(data):
    data = list(data)
    m = math__fsum(data) / len(data)
    return math__fsum([(v - m) ** 2 for v in data]) / len(data)
def statistics__stdev(data):
    return math.sqrt(statistics__variance(data))
def statistics__pstdev(data):
    return math.sqrt(statistics__pvariance(data))
)py";
    return all;
}

// Functions of Manim's own that only compute (utils/space_ops.py, bezier.py, iterables.py, simple_functions.py, color/core.py,
// mobject_update_utils.py). MANIM_FUNCTIONS in tools/flatten_manim.py is the same text: change both.
const std::string& manim_library() {
    static const std::string all = R"py(
def always_shift(mobject, direction=RIGHT, rate=0.1):
    step = normalize(direction)
    mobject.add_updater(lambda mob, dt: mob.shift(dt * rate * step))
    return mobject
def always_rotate(mobject, rate=20 * DEGREES, **kwargs):
    mobject.add_updater(lambda mob, dt: mob.rotate(dt * rate, **kwargs))
    return mobject
def always(method, *args, **kwargs):
    mobject, name = method.__self__, method.__name__
    mobject.add_updater(lambda mob: getattr(mob, name)(*args, **kwargs))
    return mobject
def f_always(method, *arg_generators, **kwargs):
    mobject, name = method.__self__, method.__name__
    mobject.add_updater(lambda mob: getattr(mob, name)(*[g() for g in arg_generators], **kwargs))
    return mobject
)py";
    return all;
}
}  // namespace mc::py
