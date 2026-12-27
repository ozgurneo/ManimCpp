#pragma once
// A small evaluator for the Python lambdas Manim takes as parameters:
//   lambda x: np.sin(x) * x**2          lambda t: np.array([np.cos(t), np.sin(t), 0])
//   lambda x, y: x**2 + y**2 - 1        lambda p: p + 0.2 * np.sin(p[1]) * RIGHT
// Numbers and 3-vectors, arithmetic, comparisons, `a if c else b`, indexing, and the usual np / math functions.
#include <memory>
#include <string>
#include <vector>

#include "math.h"

namespace mc {

struct ExprValue {
    Vec3 v{0, 0, 0};
    bool is_vec = false;
    bool is_complex = false;  // v.x + v.y i
    double num() const { return v.x; }
};

// A function the evaluator does not know itself (axes.c2p(u, v, w) inside a lambda): asked on the calling thread.
using ExprExternal = bool (*)(const std::string& name, const std::vector<ExprValue>& args, ExprValue& out);
void set_expr_external(ExprExternal f);

// baked_value('ID', x): the value at x of a function that was worked out beforehand (a table of the registry). Throws when it is not there.
using ExprTable = ExprValue (*)(const std::string& id, const ExprValue& x);
void set_expr_table(ExprTable f);

// Runs a lambda the evaluator cannot read (np.piecewise, np.interp, a comprehension, another lambda in it): the interpreter of
// py_run.cpp. Without arguments (null) it only says whether it can; an error of the lambda is a std::runtime_error.
using LambdaRunner = bool (*)(const std::string& source, const std::vector<ExprValue>* args, ExprValue* out);
void set_lambda_runner(LambdaRunner f);

// A NumPy expression that is a list of numbers: np.linspace(0, 1, 5) * 2, a[(a > 1) & (a < 3)],
// np.unique(np.sort(np.concatenate([x, y]))), 2 * np.abs(np.cos(PI * d / x)). False (with the reason) for anything else.
bool array_value(const std::string& text, std::vector<double>& out, std::string* why = nullptr);

class Lambda {
public:
    // Throws std::runtime_error (with the reason) when the text is not a lambda this evaluator understands.
    explicit Lambda(const std::string& source);
    size_t arity() const { return args_.size() - defaults_.size(); }  // (the parameters without a default value)
    ExprValue call(const std::vector<ExprValue>& args) const;
    double number(double x) const;                 // f(x) -> number
    double number(double x, double y) const;       // f(x, y) -> number
    Vec3 point(double t) const;                    // f(t) -> point (a number becomes [t, f(t), 0])
    Vec3 map(const Vec3& p) const;                 // f(point) -> point; with 3 arguments f(x, y, z)
    // f(z) or f(z, t) with z = x + iy -> (re, im)
    void complex_map(double re, double im, double t, double& out_re, double& out_im) const;

    struct Node;
private:
    std::vector<std::string> args_;
    std::vector<ExprValue> defaults_;  // lambda x, k=0.3: the values of the last parameters, used when a call leaves them out
    std::shared_ptr<const Node> body_;
    std::string source_;               // for the LambdaRunner
    bool interpreted_ = false;         // the evaluator cannot read it at all
};

}  // namespace mc
