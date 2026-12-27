#pragma once
// Python source text -> syntax tree, for the runner (py_run.cpp). Not all of Python: what scenes are written with. Anything else
// throws Unsupported, and the script goes to a real Python instead.
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace mc::py {

// The script uses something the runner does not have. Never an error of the script.
struct Unsupported : std::runtime_error {
    using std::runtime_error::runtime_error;
};

enum class Op : uint8_t { None, Add, Sub, Mul, Div, FloorDiv, Mod, Pow, MatMul, And, Or, Xor, Shl, Shr,
                          Eq, Ne, Lt, Le, Gt, Ge, Is, IsNot, In, NotIn, Neg, Pos, Inv, Not };
const char* op_text(Op op);

struct Node;
using NodeP = std::shared_ptr<Node>;

struct Param {
    enum Kind { Plain, Star, KeywordOnly, DoubleStar } kind = Plain;
    std::string name;
    int id = 0;
    NodeP fallback;  // the default, or null
};

enum class K : uint8_t {
    // expressions: a, b, c are the lists of children
    Num,      // i / num, `is_int`
    Str,      // s
    FStr,     // a: Str and FVal
    FVal,     // a[0], s: the conversion (r, s, a or nothing), b[0]: the format (an FStr), if any
    Name,     // s, id
    Const,    // s: None True False ...
    Tuple, List, Set,  // a (may hold Star)
    Dict,     // a: keys (null for **x), b: values
    Bin,      // op, a[0], a[1]
    Un,       // op, a[0]
    Bool,     // op And / Or, a
    Compare,  // a: operands, ops
    IfExp,    // a: condition, then, else
    Lambda,   // params, a[0]
    Call,     // a[0], b: arguments (may hold Star), c: Keyword
    Keyword,  // s: the name (empty: **x), a[0]
    Attr,     // a[0], s, id
    Index,    // a[0], a[1]
    Slice,    // a: three, null where left out
    Star,     // a[0]
    ListComp, SetComp, GenExp,  // a[0], c: CompFor
    DictComp, // a[0]: a[1], c: CompFor
    CompFor,  // a[0]: target, a[1]: items, b: conditions
    Walrus,   // a[0]: Name, a[1]
    Yield,    // a[0] or nothing; is_int: yield from
    // statements
    Expr,     // a[0]
    Assign,   // a: targets, b[0]: value; names: the name that has an annotation (Pass: x: int without a value)
    AugAssign,  // a[0], op, b[0]
    If, While,  // a[0], b, c: else
    For,      // a[0]: target, a[1]: items, b, c: else
    Def,      // s, id, params, b, c: decorators
    Class,    // s, id, a: bases, b, c: decorators
    Return,   // a[0] or nothing
    Import,   // names (the module, the name it gets) in pairs; ids of the second
    From,     // s: module; names in pairs (`*` alone)
    Pass, Break, Continue,
    Del,      // a
    Assert,   // a[0], a[1]
    Raise,    // a[0] or nothing
    Try,      // b, a: Handler, c: else, d: finally
    Handler,  // a[0]: type or nothing, s / id: name, b
    With,     // a: the managers, c: a target for each (or null), b
    Global, Nonlocal,  // names
};

struct Node {
    K k;
    Op op = Op::None;
    bool is_int = false, yields = false;  // yields: there is a yield in this statement (of a Def: it is a generator)
    int line = 0, id = 0;
    size_t begin = 0, end = 0;  // where it is in the source text (expressions of an f-string: 0, 0)
    long long i = 0;
    double num = 0;
    std::string s;
    std::vector<NodeP> a, b, c, d;
    std::vector<Op> ops;
    std::vector<Param> params;
    std::vector<std::string> names;
};

int name_id(const std::string& name);  // every name has one number, the same in the whole program
const std::string& id_name(int id);

std::vector<NodeP> parse(const std::string& source);  // throws Unsupported, also for a syntax error (Python then says what it is)
std::string unparse_statements(const std::vector<NodeP>& st, int indent = 0);  // of a function: no class, import, with
std::string unparse(const NodeP& expression);         // as Python's ast.unparse writes it
std::string unparse_statement(const NodeP& statement, int indent);  // a new line and the statement, for each of its lines

std::string float_repr(double x);          // 0.1, 1e-05, 2.0, inf
std::string str_repr(const std::string& s);  // 'text'

}  // namespace mc::py
