#pragma once
// The values of the runner (py_run.cpp): Python's own, NumPy arrays (py_array.cpp) and the stand-ins for what Manim makes.
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "py_syntax.h"

namespace mc::py {

enum class T : uint8_t { None, Bool, Int, Float, Str, List, Tuple, Dict, Set, Range, Slice, Iter, Arr, Func, Native, Class, Inst, Super, Module,
                         Sym, Mob, Anim, Builder, Named, Ellipsis, Unset };

struct Obj { virtual ~Obj() = default; };
struct V {
    T t = T::None;
    bool np = false;  // a NumPy number (np.float64): dividing it by zero is no error, and it is written differently in a list
    union { long long i; double f; };
    std::shared_ptr<Obj> o;
    V() : i(0) {}
    template <class X> X& as() const { return *static_cast<X*>(o.get()); }
    bool number() const { return t == T::Bool || t == T::Int || t == T::Float; }
    bool integer() const { return t == T::Bool || t == T::Int; }
    double real() const { return t == T::Float ? f : (double)i; }  // of a number
};
using Kwargs = std::vector<std::pair<std::string, V>>;
struct Args {
    std::vector<V> a;
    Kwargs k;
    // the argument at `at`, or by name; null when it is not there. A keyword that is read is marked as known
    const V* get(size_t at, const char* name) const {
        if (at < a.size()) return &a[at];
        for (auto& [n, v] : k) if (n == name) return &v;
        return nullptr;
    }
    const V* key(const char* name) const { return get((size_t)-1, name); }
};

struct StrObj : Obj { std::string s, text; bool color = false; };  // a colour: its hex text, and how it is written (`BLUE`)
struct ListObj : Obj {  // List, Tuple (owner: the mobject whose `submobjects` this is; names: of a namedtuple)
    std::vector<V> v;
    V owner;
    std::shared_ptr<std::vector<std::string>> names;  // namedtuple
    std::string kind;                                 // ... its class
    bool deque = false;
    long long most = -1;  // deque(maxlen=...)
};
struct DictObj : Obj {                                             // Dict, Set (values unused)
    std::vector<std::pair<V, V>> items;
    std::unordered_multimap<size_t, size_t> index;
    V make;               // defaultdict: called for a key that is missing
    bool counts = false;  // Counter
    bool frozen = false;  // frozenset
    V* find(const V& k);
    void set(const V& k, V v);
    bool erase(const V& k);
};
struct RangeObj : Obj { long long from = 0, to = 0, step = 1; long long size() const; };
struct SliceObj : Obj { V from, to, step; };
struct IterObj : Obj {
    std::vector<V> v;
    size_t at = 0;
    std::function<bool(V&)> more;  // without an end (itertools.cycle)
    bool next(V& out);
};
struct ArrObj : Obj {
    char kind = 'f';  // f float, i int, b bool, O objects
    std::shared_ptr<std::vector<double>> d;
    std::shared_ptr<std::vector<V>> ob;
    size_t off = 0;
    std::vector<long long> shape, stride;
    size_t size() const { size_t n = 1; for (auto s : shape) n *= (size_t)s; return n; }
    bool plain() const;  // in one piece, in order
};
struct ClassObj;
struct Env;
struct FuncObj : Obj {
    NodeP def;
    std::shared_ptr<Env> env;
    std::vector<V> fallbacks;  // of the parameters (Unset: none)
    std::string name;
    ClassObj* owner = nullptr;  // the class it is a method of
    V self;                     // bound to it (Unset: not bound)
    std::map<std::string, V> attrs;
    char wrap = 0;  // 's' staticmethod, 'c' classmethod, 'p' property
};
struct NativeObj : Obj { std::string name; std::function<V(Args&)> f; bool type = false; std::vector<V> made_of; };  // made_of: np.vectorize(f), partial(f, a, b)
struct ClassObj : Obj, std::enable_shared_from_this<ClassObj> {
    std::string name, manim;  // manim: the Manim class it stands for (of the class itself or the nearest base)
    char kind = 0;            // m mobject, a animation, s scene, e exception, 0 a class of the script
    bool own = false;         // written in the script
    std::vector<std::shared_ptr<ClassObj>> bases, mro;
    std::map<std::string, V> dict;
    std::vector<std::string> fields;  // the names with an annotation, in order
    bool data = false;                // @dataclass
    std::vector<V> members;           // of an Enum
    const V* find(const std::string& n, const ClassObj* after = nullptr) const;
    bool is(const ClassObj* c) const;
};
struct InstObj : Obj { std::shared_ptr<ClassObj> cls; std::map<std::string, V> attrs; };
struct SuperObj : Obj { ClassObj* after; V self; };
struct ModuleObj : Obj { std::string name; std::map<std::string, V> attrs; };
struct SymObj : Obj {  // a value only the engine knows, as the expression that gives it
    std::string text;
    size_t at = 0, seen = 0;  // the statement it was read at; how far the statements after it were looked at
    bool live = false;        // read in a function that runs at every frame: always the value of then
    char fixed = 0;           // 1: `value` is what it was at `at`; 2: that cannot be worked out, the expression stays
    V value;
};
struct NamedObj : Obj { std::string text; V fn; };  // fn: the function itself, when it can be called with numbers (smooth(0.3))
struct MobObj : Obj {
    std::shared_ptr<ClassObj> cls;
    std::string text, part;  // part: taken from `owner` under this name
    bool inl = false, has_part = false, tracker = false;
    bool graph = false;  // a Graph / DiGraph: attrs has the dicts `vertices` and `edges`
    bool tracked = false;  // a VGroup / Group the script made: `members` is its list of submobjects, in Manim's order
    std::vector<V> members, updaters;
    Kwargs kwargs;
    std::map<std::string, V> attrs;
    V value;  // of a ValueTracker
    bool moves = false;  // it has had an updater
    V owner;
};
struct AnimObj : Obj {
    std::shared_ptr<ClassObj> cls;
    std::string text, plain;  // plain: of a class of the script with methods of its own, the call without them (`text` is a stand-in)
    std::string tail;         // what was set on it since: .set_run_time(2)
    Args args;
    std::map<std::string, V> attrs;
};
struct BuilderObj : Obj {
    std::string text, options; std::vector<std::string> calls; size_t born = 0;
    std::vector<std::pair<std::string, std::vector<V>>> targets;
    V owner, target;  // target: a method of the script's class was called: the calls go to owner.target from then on
    std::string kwargs;
    std::vector<std::pair<std::string, V>> given;  // the same as values: anim_args of an @override_animate method
    bool shuffled = false;  // the target is that of an animate.shuffle(), an object of its own
};

// An exception of the script's Python.
struct PyError {
    std::string type, text;
    V value;
};
[[noreturn]] void raise(const std::string& type, const std::string& text);

V none();
V boolean(bool b);
V integer(long long i, bool np = false);
V real(double f, bool np = false);
V str(std::string s);
V list(std::vector<V> v = {}, T t = T::List);
V symbol(const std::string& text, bool atom = false);
V native(const std::string& name, std::function<V(Args&)> f, bool type = false);
template <class X> V object(T t, std::shared_ptr<X> o) { V v; v.t = t; v.o = std::move(o); return v; }
const std::string& text(const V& v);  // of a Str
void ask_together(const std::vector<V>& v);  // the numbers of these are wanted next: one question to the engine for all
bool is_point_list(const V& v);  // c.get_vertices()
bool is_point(const V& v);  // a Sym that is a point (circle.get_center()), not a number (circle.width)

// what needs the runner (py_run.cpp)
V binary(Op op, const V& a, const V& b);
V compare(Op op, const V& a, const V& b);
V unary(Op op, const V& a);
bool truth(const V& v);
bool same(const V& a, const V& b);        // ==
double to_real(const V& v);               // float(v): asks the engine for a Sym
long long to_index(const V& v);
const V* engine_value(const V& v);        // a Sym's number or point; null when the engine cannot say
const std::string& engine_text(const V& v);  // a Sym as text that still stands for its value
std::vector<V> items_of(const V& v);      // every item of something that can be iterated
V call(const V& f, Args args);
std::string type_name(const V& v);
std::string str_of(const V& v, bool repr = false);
V shuffled_list(const V& v);              // what shuffle() works on: a list; of an object the list of its submobjects
void list_changed(const V& list);         // its items have a new order: when it is an object's list of submobjects, so has that

// py_array.cpp
V array_of(const V& v, char kind = 0);    // np.asarray
V array_new(std::vector<long long> shape, char kind = 'f');
V array_item(const V& a, const V& index);
void array_set(const V& a, const V& index, const V& value);
V array_binary(Op op, const V& a, const V& b);
void array_inplace(Op op, const V& a, const V& b);
V array_unary(Op op, const V& a);
V array_attr(const V& a, const std::string& name);  // Unset when there is none
std::vector<V> array_rows(const V& a);
V array_list(const V& a);                           // tolist()
double array_at(const ArrObj& a, size_t k);         // the k-th number, in order
V numpy_module();
std::string array_text(const V& a, bool repr);  // str(a), repr(a)
void print_as_usual();                          // np.set_printoptions of a script before is forgotten

void make_collections(std::map<std::string, V>& m);
const std::string& python_library();
const std::string& manim_library();

}  // namespace mc::py
