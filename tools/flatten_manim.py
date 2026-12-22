#!/usr/bin/env python3
"""Runs a Manim script once in real Python and writes it out "flattened": one plain statement per object, method call
and scene call, with every loop, helper function, comprehension and NumPy / SciPy computation already carried out.

    python tools/flatten_manim.py scene.py [-o flat.py] [--scene Name]

ManimCpp's importer does not run Python; it reads the text of a script. It reads flattened text without loss, so a
script that computes its data (a fit, a simulation, a file it loads) goes through this tool first: Python does the
computing, ManimCpp does the drawing. Manim itself is NOT needed, only what the script imports besides it (NumPy, ...).

How: `manim` is replaced by a stand-in module. Its classes do not draw; they write down how they were made and what was
called on them. A number that only the drawing engine knows (`text.width`, `ax.c2p(1, 2)`, `line.get_end()`) is kept
as the expression it was written as and ends up in the flattened text, where ManimCpp evaluates it.

What cannot be flattened is reported on stderr as `note: ...`; the statement is left out.
"""
import argparse
import inspect
import json
import math
import os
import re
import sys
import types
from pathlib import Path

import numpy as np

HERE = Path(__file__).resolve().parent


def find_api():
    for p in (HERE.parent / "data" / "manim_api.json", HERE / "data" / "manim_api.json", Path("data/manim_api.json")):
        if p.exists():
            return json.loads(p.read_text(encoding="utf-8"))
    sys.exit("flatten_manim: data/manim_api.json not found next to tools/")


API = find_api()


class NeedsEngine(Exception):
    """A value only the drawing engine knows was needed as a real number (in an `if`, an index, a NumPy call)."""


NOTES = []


def note(text):
    if text not in NOTES:
        NOTES.append(text)
        print("note: " + text, file=sys.stderr)


# ------------------------------------------------------------------------------------------------ writing values
def num(x):
    x = float(x)
    if x != x or x in (float("inf"), float("-inf")):
        return {"nan": "np.nan", "inf": "np.inf", "-inf": "-np.inf"}[str(x)]
    if x == int(x) and abs(x) < 1e15:
        return str(int(x)) + ".0" if not float(x).is_integer() else repr(float(x))
    return repr(float("%.10g" % x))


def text_of(v):
    """The Python text that stands for a value in the flattened script."""
    if isinstance(v, (Mob, Sym, Color, Anim, AnimBuilder, Named)):
        return v._text
    if isinstance(v, bool) or v is None:
        return repr(v)
    if isinstance(v, (int, np.integer)):
        return str(int(v))
    if isinstance(v, (float, np.floating)):
        return num(v)
    if isinstance(v, str):
        if "\\" in v and '"' not in v and "\n" not in v and not v.endswith("\\"):
            return 'r"' + v + '"'
        return json.dumps(v, ensure_ascii=False)
    if isinstance(v, np.ndarray):
        if v.ndim == 0:
            return text_of(v.item())
        return "[" + ", ".join(text_of(x) for x in v) + "]"
    if isinstance(v, (list, tuple)):
        return "[" + ", ".join(text_of(x) for x in v) + "]"
    if isinstance(v, dict):
        return "{" + ", ".join(text_of(k) + ": " + text_of(x) for k, x in v.items()) + "}"
    if isinstance(v, (set, frozenset)):
        return "[" + ", ".join(text_of(x) for x in v) + "]"
    if isinstance(v, type) and issubclass(v, (Mob, Anim)):
        return v._manim_name()
    if callable(v):
        return function_text(v)
    raise TypeError(f"cannot write a {type(v).__name__} into the flattened script")


def bare(v):
    """An expression as an argument: without the brackets around the whole of it."""
    t = text_of(v)
    if isinstance(v, Sym) and t.startswith("(") and t.endswith(")"):
        depth = 0
        for i, ch in enumerate(t):
            depth += ch == "("
            depth -= ch == ")"
            if depth == 0 and i < len(t) - 1:
                return t
        return t[1:-1]
    return t


def args_text(args, kwargs):
    parts = [bare(a) for a in args] + [f"{k}={bare(v)}" for k, v in kwargs.items()]
    return ", ".join(parts)


def function_text(f):
    """A function handed to Manim (a graph's function, a rate function): the text of a one-line lambda, as written."""
    if isinstance(f, Named):
        return f._text
    try:
        src = inspect.getsource(f)
    except (OSError, TypeError):
        raise TypeError("a function whose source cannot be read")
    if f.__name__ == "<lambda>":
        at = src.find("lambda")
        body = src[at:]
        depth = 0
        for i, ch in enumerate(body):  # up to the comma or bracket that ends the lambda
            if ch in "([{":
                depth += 1
            elif ch in ")]}":
                if depth == 0:
                    body = body[:i]
                    break
                depth -= 1
            elif ch == "," and depth == 0 and ":" in body[:i]:
                body = body[:i]
                break
        body = " ".join(body.split())
        return substitute_closure(f, body)
    lines = [l for l in src.splitlines() if l.strip() and not l.strip().startswith(("#", '"""', "'''"))]
    if len(lines) == 2 and lines[1].strip().startswith("return "):
        params = ", ".join(inspect.signature(f).parameters)
        return substitute_closure(f, f"lambda {params}: {lines[1].strip()[7:]}")
    raise TypeError(f"the function {f.__name__} has more than one statement")


def substitute_closure(f, body):
    """Names a lambda takes from around it (numbers, arrays, objects) are written in as their values."""
    params = set(inspect.signature(f).parameters)
    names = {}
    if f.__closure__:
        for name, cell in zip(f.__code__.co_freevars, f.__closure__):
            try:
                names[name] = cell.cell_contents
            except ValueError:
                pass
    for name in f.__code__.co_names:
        if name not in names and name in f.__globals__ and name not in ("np", "math", "numpy"):
            names[name] = f.__globals__[name]

    def put(m):
        name = m.group(0)
        if name in params or name not in names:
            return name
        if m.start() > 0 and body[m.start() - 1] == ".":
            return name
        v = names[name]
        if isinstance(v, types.ModuleType) or (isinstance(v, type) and not issubclass(v, (Mob, Anim))):
            return name
        if callable(v) and not isinstance(v, (Mob, Named, Sym)):
            try:
                return "(" + function_text(v) + ")"
            except TypeError:
                return name
        try:
            t = text_of(v)
        except TypeError:
            return name
        return t if re.fullmatch(r"[\w.]+", t) else "(" + t + ")"

    return re.sub(r"[A-Za-z_]\w*", put, body)


# ------------------------------------------------------------------------------------------------ the flattened text
class Out:
    def __init__(self):
        self.lines = []
        self.counts = {}
        self.depth = 0  # > 0: inside an expression that is being built (always_redraw): nothing is written as a statement

    def name(self, cls):
        base = re.sub(r"(?<=[a-z0-9])(?=[A-Z])", "_", cls).lower()
        self.counts[base] = self.counts.get(base, 0) + 1
        return f"{base}_{self.counts[base]}"

    def emit(self, line):
        self.lines.append(line)


OUT = Out()


# ------------------------------------------------------------------------------------------------ values of the engine
class Sym:
    """A value only the engine knows, as the expression that gives it."""
    __array_priority__ = 1000

    def __array_ufunc__(self, ufunc, method, *inputs, **kwargs):  # np.sin(sym), array * sym
        ops = {"add": "+", "subtract": "-", "multiply": "*", "true_divide": "/", "divide": "/", "power": "**"}
        if method != "__call__" or kwargs:
            return NotImplemented
        if ufunc.__name__ in ops and len(inputs) == 2:
            a, b = inputs
            return a._op(ops[ufunc.__name__], b) if isinstance(a, Sym) else b._op(ops[ufunc.__name__], a, True)
        if len(inputs) == 1 and ufunc.__name__ in ("sin", "cos", "tan", "exp", "log", "log10", "log2", "sqrt", "arcsin", "arccos", "arctan",
                                                   "sinh", "cosh", "tanh", "floor", "ceil", "absolute", "negative", "square"):
            name = {"absolute": "abs", "negative": "-"}.get(ufunc.__name__, "np." + ufunc.__name__)
            return Sym(f"{name}({self._text})", True)
        return NotImplemented

    def __init__(self, text, atom=False):
        self._text = text if atom else "(" + text + ")"

    def _op(self, op, other, swap=False):
        t = text_of(other)
        if isinstance(other, (np.ndarray, list, tuple)):
            t = "np.array(" + t + ")"  # (a list cannot be multiplied or added to)
        a, b = (t, self._text) if swap else (self._text, t)
        return Sym(f"{a} {op} {b}")

    def __add__(self, o): return self._op("+", o)
    def __radd__(self, o): return self._op("+", o, True)
    def __sub__(self, o): return self._op("-", o)
    def __rsub__(self, o): return self._op("-", o, True)
    def __mul__(self, o): return self._op("*", o)
    def __rmul__(self, o): return self._op("*", o, True)
    def __truediv__(self, o): return self._op("/", o)
    def __rtruediv__(self, o): return self._op("/", o, True)
    def __pow__(self, o): return self._op("**", o)
    def __rpow__(self, o): return self._op("**", o, True)
    def __neg__(self): return Sym("-" + self._text)
    def __pos__(self): return self
    def __abs__(self): return Sym(f"abs({self._text})", True)
    # a comparison decides what the script does next: the engine is asked for the number
    def __lt__(self, o): return float(self) < float(o)
    def __le__(self, o): return float(self) <= float(o)
    def __gt__(self, o): return float(self) > float(o)
    def __ge__(self, o): return float(self) >= float(o)
    def __getitem__(self, k):
        if isinstance(k, slice):
            raise NeedsEngine(self._text)
        return Sym(f"{self._text}[{text_of(k)}]", True)

    def __iter__(self):  # x, y, z = point
        return iter([self[0], self[1], self[2]])

    def __getattr__(self, name):
        if name.startswith("__"):
            raise AttributeError(name)
        raise NeedsEngine(f"{self._text}.{name}")

    def _real(self):
        return ENGINE.value(self._text)

    def __float__(self): return float(self._real())
    def __int__(self): return int(self._real())
    def __index__(self): return int(self._real())
    def __bool__(self): return bool(self._real())
    def __round__(self, n=None): return round(float(self._real()), n)
    __hash__ = object.__hash__


class Engine:
    """Asks ManimCpp for a number in the middle of the run (`if formula.width > 4.3:`): the statements so far, plus a
    ValueTracker that is given the expression, are handed to `manimcpp value`."""
    exe = None
    head = ("Flattened", "Scene")
    asked = {}

    def run(self, lines, *args):
        import subprocess
        import tempfile
        with tempfile.TemporaryDirectory() as d:
            p = Path(d) / "so_far.py"
            p.write_text(script_text(lines, *self.head), encoding="utf-8")
            env = dict(os.environ, MANIMCPP_NO_PYTHON="1")
            r = subprocess.run([self.exe, args[0], str(p), *args[1:]], capture_output=True, text=True, encoding="utf-8", errors="replace", env=env)
        out = r.stdout.strip().splitlines()
        if r.returncode != 0 or not out:
            raise NeedsEngine(f"{args[-1]}  (ManimCpp: {' '.join((r.stderr or r.stdout).split())[:300]})")
        return json.loads(out[-1])

    def ask(self, expr, what):
        if OUT.depth > 0 or SCOPE.symbolic or not self.exe:
            raise NeedsEngine(expr)
        key = (len(OUT.lines), what, expr)
        if key not in self.asked:
            if what == "len":
                self.asked[key] = self.run(OUT.lines, "value", "len:" + expr)[0]
            else:
                self.asked[key] = self.run(OUT.lines + [f"probe__ = ValueTracker(0 + ({expr}))", "self.add(probe__)"], "value", "probe__")[0]
        return self.asked[key]

    def value(self, expr): return self.ask(expr, "value")
    def length(self, ref): return int(self.ask(ref, "len"))


ENGINE = Engine()


class Named:
    """A name of Manim's that is written as it is: a rate function, a constant that is text."""

    def __init__(self, text, call=None):
        self._text = text
        self._call = call

    def __call__(self, *a, **k):
        if self._call:
            return self._call(*a, **k)
        return Named(f"{self._text}({args_text(a, k)})")

    def __repr__(self):
        return self._text


class Color(str):
    """A colour: behaves as its hex text in the script's own code, is written as the name it had."""

    def __new__(cls, hex_text, text=None):
        self = super().__new__(cls, hex_text)
        self._text = text or json.dumps(hex_text)
        return self

    def _derived(self, call):
        return Color(str(self), f"{self._text}.{call}")

    def to_hex(self, *a, **k): return str(self)
    def darker(self, blend=0.2): return self._derived(f"darker({num(blend)})")
    def lighter(self, blend=0.2): return self._derived(f"lighter({num(blend)})")
    def invert(self, *a): return self._derived("invert()")
    def opacity(self, o): return self._derived(f"opacity({num(o)})")
    def interpolate(self, other, alpha): return self._derived(f"interpolate({text_of(other)}, {num(alpha)})")
    def to_rgb(self): return np.array([int(str(self)[i:i + 2], 16) / 255 for i in (1, 3, 5)])


def make_color(value=None, alpha=1.0):
    if isinstance(value, Color):
        return value
    if isinstance(value, str):
        return Color(value if value.startswith("#") else value, json.dumps(value))
    if isinstance(value, (list, tuple, np.ndarray)):
        v = [float(x) for x in value][:3]
        if all(float(x).is_integer() for x in value) and max(v) > 1:
            v = [x / 255 for x in v]
        return Color("#" + "".join("%02X" % int(round(min(max(x, 0), 1) * 255)) for x in v))
    if isinstance(value, int):
        return Color("#%06X" % value)
    return Color("#FFFFFF")


# ------------------------------------------------------------------------------------------------ mobjects
VALUE_METHODS = {
    "c2p", "coords_to_point", "p2c", "point_to_coords", "n2p", "number_to_point", "p2n", "point_to_number", "i2gp",
    "input_to_graph_point", "i2gc", "input_to_graph_coords", "point_from_proportion", "proportion_from_point",
    "angle_of_tangent", "slope_of_tangent", "underlying_function", "polar_to_point", "pr2pt", "point_to_polar", "pt2pr",
    "get_value", "family_members_with_points", "get_family", "has_points", "is_off_screen",
}
MAKER_WORDS = ("label", "line", "area", "rect", "brace", "graph", "tex", "text", "cell", "row", "column", "entr", "tick_marks",
               "mobject", "group", "tip", "part", "secant", "grid", "dot", "arrow", "vector", "plane", "axes", "axis")
MAKERS = {"copy", "plot", "plot_line_graph", "plot_parametric_curve", "plot_implicit_curve", "plot_derivative_graph",
          "plot_antiderivative_graph", "plot_polar_graph", "plot_surface", "plot_vector_field", "generate_target"}
NUMBER_ATTRS = {"width", "height", "depth", "length", "font_size", "radius", "stroke_width", "fill_opacity", "stroke_opacity",
                "t_min", "t_max", "x_min", "x_max", "y_min", "y_max"}
POINT_METHOD = re.compile(r"get_(center|start|end|top|bottom|left|right|corner|edge_center|critical_point|boundary_point|"
                          r"center_of_mass|midpoint|vertices|anchors|points|all_points|start_and_end|x|y|z|coord|"
                          r"width|height|depth|angle|length|unit_vector|vector|value|arc_center|radius|color|fill_color|"
                          r"stroke_color|fill_opacity|stroke_opacity|stroke_width|num_curves|projection|origin|"
                          r"zenith_angle|nth_curve_points|last_point|first_point)$")


def is_maker(name):
    if name in MAKERS:
        return True
    if not name.startswith("get_") or POINT_METHOD.match(name):
        return False
    return any(w in name for w in MAKER_WORDS)


class Mob:
    _manim = None  # the Manim class this stands for

    @classmethod
    def _manim_name(cls):
        for c in cls.__mro__:
            if c.__dict__.get("_manim"):
                return c.__dict__["_manim"]
        return "VMobject"

    def __init__(self, *args, **kwargs):
        d = self.__dict__
        d["_members"] = []
        d["_kwargs"] = dict(kwargs)
        d["_updaters"] = []
        cls = self._manim_name()
        params = [p["name"] for p in API["mobjects"].get(cls, {}).get("params", []) if not p.get("variadic")]
        for p, a in zip(params, args):
            d["_kwargs"].setdefault(p, a)
        call = f"{cls}({args_text(args, kwargs)})"
        if OUT.depth > 0:
            d["_text"] = call
            d["_inline"] = True
        else:
            d["_text"] = OUT.name(cls)
            d["_inline"] = False
            OUT.emit(f"{d['_text']} = {call}")
        if cls in GROUPS:
            d["_members"] = [a for a in flat(args) if isinstance(a, Mob)]

    # ---- what the script does with it
    def _call(self, name, args, kwargs):
        d = self.__dict__
        if name == "add_updater":
            return add_updater(self, *args, **kwargs)
        if name == "update":  # what the updaters do, once, here (the engine runs them at every frame besides)
            for f in list(d["_updaters"]):
                try:
                    run_updater(self, f, None)
                except NeedsEngine:
                    raise
                except Exception as e:
                    note(f"{d['_text']}.update(): {type(e).__name__}: {str(e)[:120]}; left out")
            return self
        if name in VALUE_METHODS or (name.startswith("get_") and not is_maker(name)) or name.startswith("is_"):
            return value_call(self, name, args, kwargs)
        if is_maker(name):
            return made_by(self, name, args, kwargs)
        if name in ("add", "add_to_back", "insert"):
            d["_members"] += [a for a in flat(args) if isinstance(a, Mob)]
        elif name == "remove":
            d["_members"] = [m for m in d["_members"] if not any(m is a for a in args)]
        elif name in ("clear_updaters", "remove_updater"):
            d["_updaters"] = []
        text = f"{d['_text']}.{name}({args_text(args, kwargs)})"
        if d.get("_inline"):
            d["_text"] = text
        elif SCOPE.recording is not None:
            SCOPE.recording.append(text)
        else:
            OUT.emit(text)
        return self

    def __getattr__(self, name):
        if name.startswith("__") and name.endswith("__"):
            raise AttributeError(name)
        d = self.__dict__
        if name == "animate":
            return AnimBuilder(f"{d['_text']}.animate")
        if name in ("submobjects", "submobjects_list") and d["_members"]:
            return list(d["_members"])
        if name in d["_kwargs"] and not isinstance(d["_kwargs"][name], Mob) and name not in NUMBER_ATTRS:
            return d["_kwargs"][name]
        if name in NUMBER_ATTRS:
            return Sym(f"{d['_text']}.{name}", True)
        return Part(self, name)

    def __setattr__(self, name, value):
        if name.startswith("_"):
            self.__dict__[name] = value
            return
        if isinstance(value, (Mob, int, float, str, bool, np.ndarray, list, tuple, Sym, Color)) and not self.__dict__.get("_inline"):
            self.__dict__[name] = value
            if isinstance(value, Mob) or callable(value):
                return  # (a script's own bookkeeping: `self.rect = rect`)
            line = f"{self.__dict__['_text']}.{name} = {text_of(value)}"
            (SCOPE.recording if SCOPE.recording is not None else OUT.lines).append(line)
        else:
            self.__dict__[name] = value

    def __getitem__(self, k):
        m = self.__dict__["_members"]
        if m and isinstance(k, (int, np.integer)):
            return m[k]
        if m and isinstance(k, slice):
            return m[k]
        if isinstance(k, slice):
            t = ":".join("" if x is None else text_of(x) for x in (k.start, k.stop, k.step))
            return Part(self, None, f"[{t.rstrip(':') if k.step is None else t}]")
        return Part(self, None, f"[{text_of(k)}]")

    def __iter__(self):
        m = self.__dict__["_members"]
        if m:
            return iter(list(m))
        n = ENGINE.length(self.__dict__['_text'])
        return iter([Part(self, None, f"[{i}]") for i in range(n)])

    def __len__(self):
        m = self.__dict__["_members"]
        return len(m) if m else ENGINE.length(self.__dict__['_text'])

    def __bool__(self): return True
    __hash__ = object.__hash__
    def __eq__(self, o): return self is o

    # g += m, g + m, ax @ (x, y)
    def __iadd__(self, o): return self._call("add", (o,), {})
    def __isub__(self, o): return self._call("remove", (o,), {})
    def __matmul__(self, o): return value_call(self, "c2p", tuple(o) if isinstance(o, (tuple, list)) else (o,), {})


class Part(Mob):
    """`ax.x_axis`, `group[2]`, and, when it is called, a method of the object it was taken from."""

    def __init__(self, owner, name, suffix=None):
        d = self.__dict__
        d["_owner"], d["_name"] = owner, name
        d["_members"], d["_kwargs"], d["_updaters"] = [], {}, []
        d["_inline"] = owner.__dict__.get("_inline", False)
        d["_text"] = owner.__dict__["_text"] + (suffix if suffix is not None else "." + name)

    def __call__(self, *args, **kwargs):
        if self.__dict__["_name"] is None:
            raise TypeError("not a method")
        return self.__dict__["_owner"]._call(self.__dict__["_name"], args, kwargs)


def flat(items):
    out = []
    for a in items:
        if isinstance(a, (list, tuple)):
            out += flat(a)
        elif isinstance(a, types.GeneratorType):
            out += flat(list(a))
        else:
            out.append(a)
    return out


def value_call(mob, name, args, kwargs):
    ref = mob.__dict__["_text"]
    if name == "get_value" and isinstance(mob, ValueTrackerMob) and not SCOPE.symbolic:
        SCOPE.read.add(mob)
        return mob.__dict__["_value"]
    if name in ("c2p", "coords_to_point") and len(args) == 1 and isinstance(args[0], np.ndarray) and args[0].ndim == 2:
        return [Sym(f"{ref}.c2p({args_text(tuple(row), {})})", True) for row in args[0]]  # one point per row
    return Sym(f"{ref}.{name}({args_text(args, kwargs)})", True)


def made_by(mob, name, args, kwargs):
    """A method that gives a new mobject: `ax.plot(...)`, `m.copy()`, `table.get_rows()`."""
    new = Mob.__new__(MOB_CLASSES["VMobject"])
    d = new.__dict__
    d["_members"], d["_kwargs"], d["_updaters"] = [], dict(kwargs), []
    call = f"{mob.__dict__['_text']}.{name}({args_text(args, kwargs)})"
    if OUT.depth > 0 or mob.__dict__.get("_inline"):
        d["_text"], d["_inline"] = call, True
    else:
        d["_text"], d["_inline"] = OUT.name("copy" if name == "copy" else name.replace("get_", "")), False
        OUT.emit(f"{d['_text']} = {call}")
    return new


class ValueTrackerMob(Mob):
    _manim = "ValueTracker"

    def __init__(self, value=0, **kwargs):
        super().__init__(value, **kwargs)
        self.__dict__["_value"] = value

    def _call(self, name, args, kwargs):
        if name == "set_value" and args and not isinstance(args[0], Sym):
            self.__dict__["_value"] = args[0]
        elif name == "increment_value" and args and not isinstance(args[0], Sym):
            self.__dict__["_value"] = self.__dict__["_value"] + args[0]
        return super()._call(name, args, kwargs)


GROUPS = {"VGroup", "Group", "VDict"}
MOB_CLASSES = {}


def mob_class(name):
    if name not in MOB_CLASSES:
        base = ValueTrackerMob if name in ("ValueTracker", "ComplexValueTracker") else Mob
        MOB_CLASSES[name] = type(name, (base,), {"_manim": name})
    return MOB_CLASSES[name]


# ------------------------------------------------------------------------------------------------ animations
class Anim:
    _manim = None

    @classmethod
    def _manim_name(cls):
        for c in cls.__mro__:
            if c.__dict__.get("_manim"):
                return c.__dict__["_manim"]
        return "Animation"

    def __init__(self, *args, **kwargs):
        self._text = f"{self._manim_name()}({args_text(args, kwargs)})"
        self._args = args

    def __getattr__(self, name):
        if name.startswith("_"):
            raise AttributeError(name)

        def method(*a, **k):
            self._text += f".{name}({args_text(a, k)})"
            return self
        return method


ANIM_CLASSES = {}


def anim_class(name):
    if name not in ANIM_CLASSES:
        ANIM_CLASSES[name] = type(name, (Anim,), {"_manim": name})
    return ANIM_CLASSES[name]


class AnimBuilder:
    """`m.animate.shift(UP).scale(2)`"""

    def __init__(self, text):
        self._text = text
        self._targets = []

    def __call__(self, **kwargs):
        self._text += f"({args_text((), kwargs)})"
        return self

    def __getattr__(self, name):
        if name.startswith("_"):
            raise AttributeError(name)

        def method(*a, **k):
            self._text += f".{name}({args_text(a, k)})"
            self._targets.append((name, a))
            return self
        return method


# ------------------------------------------------------------------------------------------------ updaters
class Scope:
    recording = None   # the calls made while an updater is being read
    symbolic = False   # a ValueTracker gives its expression, not its number
    read = set()       # the trackers whose number was read


SCOPE = Scope()


def read_updater(f, param="mob"):
    """Calls an updater once with stand-ins and returns it as a lambda, or raises when it computes with real numbers."""
    takes_dt = globals()["takes_dt"](f)
    me = Mob.__new__(MOB_CLASSES["VMobject"])
    me.__dict__.update(_members=[], _kwargs={}, _updaters=[], _text=param, _inline=False)
    saved = (SCOPE.recording, SCOPE.symbolic, OUT.depth)
    SCOPE.recording, SCOPE.symbolic = [], True
    try:
        f(*([me, Sym("dt", True)] if takes_dt else [me]))
        calls = SCOPE.recording
    finally:
        SCOPE.recording, SCOPE.symbolic, OUT.depth = saved
    head = f"lambda {param}, dt" if takes_dt else f"lambda {param}"
    if not calls:
        return f"{head}: None"
    # calls on the mobject itself, one after the other, are one chain
    chained = []
    for c in calls:
        if chained and c.startswith(param + ".") and chained[-1].startswith(param + ".") and "=" not in c.split("(")[0]:
            chained[-1] += c[len(param):]
        else:
            chained.append(c)
    return f"{head}: {chained[0]}" if len(chained) == 1 else f"{head}: ({', '.join(chained)})"


def takes_dt(f):
    return len([p for p in inspect.signature(f).parameters.values() if p.default is inspect.Parameter.empty]) >= 2


def run_updater(mob, f, recording):
    """Calls an updater with the real numbers of this moment. `recording`: a list that takes its statements (None: they
    are written into the script)."""
    if takes_dt(f):
        raise TypeError("an updater with dt that computes cannot be worked out beforehand")
    saved = (SCOPE.recording, SCOPE.symbolic, OUT.depth)
    SCOPE.recording, SCOPE.symbolic = recording, False
    if recording is not None:
        OUT.depth += 1  # objects made on the way are written where they are used
    try:
        f(mob)
    finally:
        SCOPE.recording, SCOPE.symbolic, OUT.depth = saved


def add_updater(mob, f, *args, **kwargs):
    ref = mob.__dict__["_text"]
    mob.__dict__["_updaters"].append(f)
    try:
        text = read_updater(f)
    except Exception as e:  # it computes: NumPy on a tracker's number, an index, an `if`
        NUMERIC.append((mob, f, len(OUT.lines)))
        OUT.emit(f"# numeric updater {len(NUMERIC) - 1} of {ref}")
        return mob
    OUT.emit(f"{ref}.add_updater({text})")
    return mob


NUMERIC = []  # (mobject, function, line of the placeholder): updaters that must be run in Python
BAKED = {}    # id -> {"keys": [...], "rows": [...]}: what those updaters do, for every value of their tracker


def bake():
    """The updaters that compute (`mob.set_points_as_corners(ax.c2p(model(tracker.get_value())))`) are run here for every
    value their ValueTracker has at a frame, and what they did is kept as text per value: a table ManimCpp looks up."""
    if not NUMERIC:
        return
    values = None
    for n, (mob, f, line) in enumerate(NUMERIC):
        ref = mob.__dict__["_text"]
        try:
            if not ENGINE.exe:
                raise NeedsEngine("ManimCpp is needed for the values of the trackers (--manimcpp)")
            SCOPE.read = set()
            run_updater(mob, f, [])
            trackers = list(SCOPE.read)
            if len(trackers) != 1:
                raise TypeError(f"it computes with {len(trackers)} ValueTrackers (one is what can be worked out beforehand)")
            if values is None:
                values = ENGINE.run([l for l in OUT.lines], "trackers")["values"]
            tracker = trackers[0]
            keys = values.get(tracker.__dict__["_text"]) or [float(tracker.__dict__["_value"])]
            rows, saved = [], tracker.__dict__["_value"]
            me = re.compile(r"(?<![\w.])" + re.escape(ref) + r"(?![\w])")
            try:
                for v in keys:
                    tracker.__dict__["_value"] = v
                    calls = []
                    run_updater(mob, f, calls)
                    rows.append("(" + ", ".join(me.sub("mob", c) for c in calls if "(" in c) + ")" if calls else "None")
            finally:
                tracker.__dict__["_value"] = saved
            import hashlib
            h = hashlib.sha1(("\n".join(rows) + repr(keys)).encode("utf-8")).hexdigest()[:20]
            BAKED[h] = {"keys": [float(k) for k in keys], "rows": rows}
            OUT.lines[line] = f"{ref}.add_updater(lambda mob: (baked('{h}', {tracker.__dict__['_text']}.get_value())))"
        except Exception as e:
            note(f"the updater of {ref} computes with values that change and could not be worked out beforehand "
                 f"({type(e).__name__}: {str(e)[:160]}); left out")


def always_redraw(f):
    OUT.depth += 1
    saved = SCOPE.symbolic
    SCOPE.symbolic = True
    try:
        made = f()
        text = made.__dict__["_text"]
    except Exception as e:
        note(f"always_redraw: the function computes with values that change ({type(e).__name__}: {str(e)[:120]}); left out")
        text = None
    finally:
        OUT.depth -= 1
        SCOPE.symbolic = saved
    new = Mob.__new__(MOB_CLASSES["VMobject"])
    new.__dict__.update(_members=[], _kwargs={}, _updaters=[], _inline=False, _text=OUT.name("redrawn"))
    OUT.emit(f"{new.__dict__['_text']} = always_redraw(lambda: {text})" if text else f"{new.__dict__['_text']} = VMobject()")
    return new


# ------------------------------------------------------------------------------------------------ the scene
class SceneBase:
    _manim = "Scene"

    def __init__(self, *a, **k):
        self.__dict__["camera"] = Mob.__new__(MOB_CLASSES["VMobject"])
        self.camera.__dict__.update(_members=[], _kwargs={}, _updaters=[], _inline=False, _text="self.camera")
        self.__dict__["mobjects"] = []
        self.__dict__["renderer"] = self.camera
        self.__dict__["time"] = 0.0

    def play(self, *anims, **kwargs):
        items = flat(anims)
        OUT.emit(f"self.play({args_text(items, kwargs)})")
        for a in items:
            if isinstance(a, AnimBuilder):  # a tracker that was animated has its new number afterwards
                for owner in TRACKERS:
                    if a._text.startswith(owner.__dict__["_text"] + ".animate"):
                        for name, args in a._targets:
                            if name == "set_value" and args:
                                owner.__dict__["_value"] = args[0]
                            if name == "increment_value" and args:
                                owner.__dict__["_value"] += args[0]

    def wait(self, *a, **k): OUT.emit(f"self.wait({args_text(a, k)})")
    def pause(self, *a, **k): OUT.emit(f"self.pause({args_text(a, k)})")
    def setup(self): pass
    def tear_down(self): pass

    def __getattr__(self, name):
        if name.startswith("__"):
            raise AttributeError(name)

        def method(*a, **k):
            OUT.emit(f"self.{name}({args_text(flat(a) if name in ('add', 'remove', 'bring_to_front', 'bring_to_back', 'add_foreground_mobjects') else a, k)})")
            return self
        return method


TRACKERS = []
_vt_init = ValueTrackerMob.__init__


def _tracked_init(self, *a, **k):
    _vt_init(self, *a, **k)
    TRACKERS.append(self)


ValueTrackerMob.__init__ = _tracked_init

SCENES = {}


def scene_class(name):
    if name not in SCENES:
        SCENES[name] = type(name, (SceneBase,), {"_manim": name})
    return SCENES[name]


class Config:
    """`config.background_color = WHITE` is written down; reading gives Manim's defaults."""

    def __init__(self):
        f = API.get("frame", {})
        self.__dict__["_values"] = {"frame_height": float(f.get("height", 8.0)), "frame_width": float(f.get("width", 128 / 9)),
                                     "pixel_width": 1920, "pixel_height": 1080, "frame_rate": 60, "background_color": Color("#000000", "BLACK"),
                                     "frame_x_radius": float(f.get("width", 128 / 9)) / 2, "frame_y_radius": float(f.get("height", 8.0)) / 2,
                                     "media_dir": "media", "quality": "high_quality", "preview": False, "disable_caching": False}
        self.__dict__["_lines"] = []

    def __getattr__(self, name):
        if name in self._values:
            return self._values[name]
        raise AttributeError(name)

    def __setattr__(self, name, value):
        self._values[name] = value
        try:
            self._lines.append(f"config.{name} = {text_of(value)}")
        except TypeError:
            pass

    __getitem__ = __getattr__
    __setitem__ = __setattr__


CONFIG = Config()


# ------------------------------------------------------------------------------------------------ the stand-in module
def build_module():
    m = types.ModuleType("manim")
    ns = {}
    for name in API["mobjects"]:
        ns[name] = mob_class(name)
    for name in ("VMobject", "Mobject", "VGroup", "Group", "VDict", "ValueTracker"):
        ns[name] = mob_class(name)
    for name in API["animations"]:
        ns[name] = anim_class(name)
    for name in ("Scene", "MovingCameraScene", "ThreeDScene", "ZoomedScene", "VectorScene", "LinearTransformationScene", "SpecialThreeDScene"):
        ns[name] = scene_class(name)
    for name in API["rate_functions"]:
        ns[name] = Named(name)
    ns["rate_functions"] = types.SimpleNamespace(**{n: Named("rate_functions." + n) for n in API["rate_functions"]})
    for name, value in API["colors"].items():
        hex_text = value if isinstance(value, str) else (value.get("hex") if isinstance(value, dict) else None)
        ns[name] = Color(hex_text or "#FFFFFF", name)
    for name, value in API["constants"].items():
        if isinstance(value, (list, tuple)):
            ns[name] = np.array(value, dtype=float)
        elif isinstance(value, (int, float)):
            ns[name] = value
        elif isinstance(value, str):
            ns[name] = Named(name)
    ns.update(PI=math.pi, TAU=2 * math.pi, DEGREES=math.pi / 180, ORIGIN=np.zeros(3), UP=np.array([0., 1, 0]), DOWN=np.array([0., -1, 0]),
              LEFT=np.array([-1., 0, 0]), RIGHT=np.array([1., 0, 0]), IN=np.array([0., 0, -1]), OUT=np.array([0., 0, 1]),
              UL=np.array([-1., 1, 0]), UR=np.array([1., 1, 0]), DL=np.array([-1., -1, 0]), DR=np.array([1., -1, 0]),
              X_AXIS=np.array([1., 0, 0]), Y_AXIS=np.array([0., 1, 0]), Z_AXIS=np.array([0., 0, 1]),
              SMALL_BUFF=0.1, MED_SMALL_BUFF=0.25, MED_LARGE_BUFF=0.5, LARGE_BUFF=1.0, DEFAULT_STROKE_WIDTH=4,
              DEFAULT_FONT_SIZE=48, DEFAULT_MOBJECT_TO_EDGE_BUFFER=0.5, DEFAULT_MOBJECT_TO_MOBJECT_BUFFER=0.25)
    for name in ("NORMAL", "ITALIC", "OBLIQUE", "BOLD", "THIN", "ULTRALIGHT", "LIGHT", "SEMILIGHT", "BOOK", "MEDIUM", "SEMIBOLD",
                 "ULTRABOLD", "HEAVY", "ULTRAHEAVY"):
        ns[name] = Named(name)
    ns["config"] = CONFIG
    ns["ManimColor"] = make_color
    ns["always_redraw"] = always_redraw
    ns["np"] = np
    ns["interpolate_color"] = lambda a, b, t: Color(str(a), f"interpolate_color({text_of(a)}, {text_of(b)}, {text_of(t)})")
    ns["color_gradient"] = lambda colors, n: [Color(str(colors[0]), f"color_gradient({text_of(list(colors))}, {n})[{i}]") for i in range(n)]
    ns["rgb_to_color"] = make_color
    ns["interpolate"] = lambda a, b, t: (1 - t) * a + t * b
    ns["normalize"] = lambda v: np.asarray(v, dtype=float) / (np.linalg.norm(v) or 1)
    ns["rotate_vector"] = _rotate_vector
    ns["angle_of_vector"] = lambda v: math.atan2(v[1], v[0])
    ns["smooth"] = Named("smooth")
    ns["linear"] = Named("linear")
    m.__dict__.update(ns)
    m.__all__ = [k for k in ns if not k.startswith("_")]
    return m


def _rotate_vector(v, angle, axis=(0, 0, 1)):
    v, axis = np.asarray(v, dtype=float), np.asarray(axis, dtype=float)
    axis = axis / np.linalg.norm(axis)
    return v * math.cos(angle) + np.cross(axis, v) * math.sin(angle) + axis * np.dot(axis, v) * (1 - math.cos(angle))


# ------------------------------------------------------------------------------------------------ running the script
def script_text(lines, scene="Flattened", base="Scene"):
    head = ["from manim import *", ""] + CONFIG._lines + ["", "", f"class {scene}({base}):", "    def construct(self):"]
    return "\n".join(head + ["        " + l for l in (lines or ["pass"])]) + "\n"


STOPPED = False  # a scene could not be run to its end


def run(path, scene_name=None):
    fake = build_module()
    sys.modules["manim"] = fake
    for sub in ("manim.utils", "manim.utils.color", "manim.utils.rate_functions", "manim.constants"):
        sys.modules[sub] = fake
    src = Path(path).read_text(encoding="utf-8")
    module = types.ModuleType("__flatten__")
    module.__file__ = str(path)
    sys.modules["__flatten__"] = module
    sys.path.insert(0, str(Path(path).resolve().parent))
    import linecache
    linecache.cache[str(path)] = (len(src), None, src.splitlines(True), str(path))
    exec(compile(src, str(path), "exec"), module.__dict__)
    scenes = [v for v in module.__dict__.values() if isinstance(v, type) and issubclass(v, SceneBase) and v.__module__ == "__flatten__"]
    if scene_name:
        scenes = [s for s in scenes if s.__name__ == scene_name]
    if not scenes:
        sys.exit("flatten_manim: no scene class in " + str(path))
    parts = []
    for cls in scenes:
        OUT.lines, OUT.counts = [], {}
        NUMERIC.clear()
        TRACKERS.clear()
        base = next((c.__dict__["_manim"] for c in cls.__mro__ if c.__dict__.get("_manim")), "Scene")
        ENGINE.head, ENGINE.asked = (cls.__name__, base), {}
        scene = cls()
        try:
            scene.setup()
            scene.construct()
        except NeedsEngine as e:
            global STOPPED
            STOPPED = True
            note(f"{cls.__name__}: stopped where the script needs a value only the drawing engine knows: {e}")
        bake()
        parts.append(script_text(OUT.lines, cls.__name__, base))
    first, rest = parts[0], [p.split("\n\n\n", 1)[1] for p in parts[1:]]
    return "\n\n".join([first.rstrip("\n")] + [r.rstrip("\n") for r in rest]) + "\n"


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("script")
    ap.add_argument("-o", "--output", default="", help="where the flattened script is written (default: standard output)")
    ap.add_argument("--scene", default="", help="only this scene class")
    ap.add_argument("--manimcpp", default="", help="the manimcpp program, asked for values only the engine knows")
    ap.add_argument("--path", default="", help="a folder the script's own imports are also looked for in")
    ap.add_argument("--baked", default="", help="where the tables of the updaters that compute are written (JSON)")
    args = ap.parse_args()
    ENGINE.exe = str(Path(args.manimcpp).resolve()) if args.manimcpp else None
    if args.path:
        sys.path.insert(0, str(Path(args.path).resolve()))
    text = run(args.script, args.scene or None)
    if args.baked:
        Path(args.baked).write_text(json.dumps(BAKED), encoding="utf-8")
    if args.output:
        # (not Path.write_text(newline=...): that needs Python 3.10, and macOS' own Python is 3.9)
        with open(args.output, "w", encoding="utf-8", newline="\n") as f:
            f.write(text)
    else:
        sys.stdout.reconfigure(encoding="utf-8")
        sys.stdout.write(text)
    sys.exit(2 if STOPPED else 0)  # 2: the text ends where the scene could not be run further


if __name__ == "__main__":
    main()
