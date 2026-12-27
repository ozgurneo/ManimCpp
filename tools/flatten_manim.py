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
import ast
import copy
import functools
import hashlib
import inspect
import json
import linecache
import math
import os
import random
import re
import struct
import sys
import textwrap
import threading
import types
import zlib
from pathlib import Path


def conda_libraries():
    """A Python of Conda finds its libraries (MKL) through PATH, which only activating the environment sets. ManimCpp starts
    it without that, and np.linalg.inv then ends the whole process without a message. Windows only."""
    root = Path(sys.prefix)
    if os.name == "nt" and (root / "conda-meta").is_dir():
        folders = [root, root / "Library" / "mingw-w64" / "bin", root / "Library" / "usr" / "bin", root / "Library" / "bin"]
        os.environ["PATH"] = os.pathsep.join([str(f) for f in folders if f.is_dir()] + [os.environ.get("PATH", "")])


conda_libraries()

import numpy as np  # noqa: E402

HERE = Path(__file__).resolve().parent


def find_api():
    for p in (HERE.parent / "data" / "manim_api.json", HERE / "data" / "manim_api.json", Path("data/manim_api.json")):
        if p.exists():
            return json.loads(p.read_text(encoding="utf-8"))
    sys.exit("flatten_manim: data/manim_api.json not found next to tools/")


API = find_api()


class StopRun(Exception):
    """Raised by manimize.py once it has the values it wants from a scene."""


class NeedsEngine(Exception):
    """A value only the drawing engine knows was needed as a real number (in an `if`, an index, a NumPy call)."""


NOTES = []


def note(text):
    if text not in NOTES:
        NOTES.append(text)
        sys.stderr.write("note: " + text + "\n")  # (in one piece: the progress lines come from another thread)


# ------------------------------------------------------------------------------------------------ pictures
# ImageMobject(array): a picture the script computed (a NumPy array of pixels). Written into the text it would be a list
# of every pixel, megabytes per picture, which the engine then reads for minutes; so it is saved as a PNG file and the
# picture is made from that file. Small arrays (an icon, a test pattern) stay as written.
IMAGES = {"dir": Path("media/images")}  # (main sets it from --images)
SMALL_IMAGE = 4096                      # pixels: up to this many, the array stays in the text


def write_png(path, rgba):
    """An RGBA picture (height x width x 4, uint8) as a PNG file, with nothing but zlib (Pillow is not needed)."""
    h, w = rgba.shape[:2]
    rows = np.concatenate([np.zeros((h, 1), np.uint8), rgba.reshape(h, w * 4)], axis=1)  # filter byte 0 before each row

    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data) & 0xFFFFFFFF)

    data = (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0)) +
            chunk(b"IDAT", zlib.compress(rows.tobytes(), 6)) + chunk(b"IEND", b""))
    tmp = path.with_name(path.name + ".part")
    tmp.write_bytes(data)
    os.replace(tmp, path)  # (whole or not at all: another import may read it meanwhile)


def image_file(value, small=SMALL_IMAGE):
    """The PNG file of a computed picture, or None when it stays in the text (small, or not an array of pixels). A file
    name that exists becomes its whole path with `/`: `str(Path(__file__).with_name("assets") / "a.png")` is relative
    and has backslashes on Windows, and the project is not always kept next to the script."""
    if isinstance(value, (str, os.PathLike)):
        try:
            f = Path(value)
            return f.resolve().as_posix() if f.is_file() else None
        except (OSError, ValueError):
            return None
    if not isinstance(value, (np.ndarray, list, tuple)):
        return None
    try:
        a = np.asarray(value)
    except ValueError:
        return None
    if a.ndim not in (2, 3) or a.shape[0] * a.shape[1] <= small or a.dtype.kind not in "biuf":
        return None
    # utils/images.py change_to_rgba_array: grey and one channel become three, three get an opaque alpha. Numbers are
    # bytes (as the engine reads a pixel list: rounded, modulo 256)
    if a.ndim == 2:
        a = a[:, :, None]
    if a.shape[2] == 1:
        a = np.repeat(a, 3, axis=2)
    if a.shape[2] == 3:
        a = np.concatenate([a, np.full(a.shape[:2] + (1,), 255, dtype=a.dtype)], axis=2)
    if a.shape[2] != 4:
        return None
    if a.dtype != np.uint8:  # (bytes already, as a picture read with PIL is: nothing to convert)
        a = (np.rint(a).astype(np.int64) & 255).astype(np.uint8) if a.dtype.kind == "f" else (a.astype(np.int64) & 255).astype(np.uint8)
    a = np.ascontiguousarray(a)
    name = "array_" + hashlib.sha1(struct.pack("<II", a.shape[0], a.shape[1]) + a.tobytes()).hexdigest()[:20] + ".png"
    folder = IMAGES["dir"]
    folder.mkdir(parents=True, exist_ok=True)
    path = (folder / name).resolve()
    if not path.exists():  # (the same picture is the same file: made once)
        write_png(path, a)
    return path.as_posix()


def pixels_of(kwargs):
    """ImageMobject.pixel_array: the picture as height x width x 4 bytes (image_mobject.py:198, utils/images.py change_to_rgba_array).
    What the script then writes into it is taken over by paint_pixels."""
    source = kwargs.get("filename_or_array")
    if isinstance(source, (str, os.PathLike)):
        from PIL import Image
        a = np.array(Image.open(source).convert(kwargs.get("image_mode", "RGBA")))
    else:
        a = np.array(source)
    if a.ndim == 2:
        a = a[:, :, None]
    if a.shape[2] == 1:
        a = a.repeat(3, axis=2)
    if a.shape[2] == 3:
        a = np.append(a, 255 * np.ones(a.shape[:2] + (1,), dtype="uint8"), axis=2)
    if kwargs.get("invert"):
        a[:, :, :3] = 255 - a[:, :, :3]
    return a


PAINTED = []  # the ImageMobjects whose pixel_array the script has taken


def paint_pixels(shown):
    """What the script wrote into the `pixel_array` of its pictures, before the scene goes on (shown) or ends. A picture nothing
    has shown yet is made from the new pixels at once; later the new picture takes its place, upright and as large as the old one."""
    for mob in PAINTED:
        d = mob.__dict__
        now = d.get("pixel_array")
        if isinstance(now, np.ndarray) and not (now.shape == d["_pixels"].shape and np.array_equal(now, d["_pixels"])):
            path = image_file(now, 0)
            at = d.get("_line", -1)
            if path is None:
                note(f"{d['_text']}.pixel_array: not an array of pixels; left out")
            elif not d.get("_shown") and now.shape[:2] == d["_pixels"].shape[:2] and 0 <= at < len(OUT.lines) and OUT.lines[at].startswith(f"{d['_text']} = "):
                keep = {k: v for k, v in d["_kwargs"].items() if k in ("scale_to_resolution", "resampling_algorithm", "z_index")}
                OUT.lines[at] = f"{d['_text']} = ImageMobject({args_text((path,), keep)})"
            else:
                OUT.lines.append(f"{d['_text']}.become(ImageMobject({json.dumps(path)}), stretch=True, match_center=True)")
            d["_pixels"] = now.copy()
        d["_shown"] = d.get("_shown", False) or shown


# ------------------------------------------------------------------------------------------------ writing values
def num(x):
    x = float(x)
    if x != x or x in (float("inf"), float("-inf")):
        return {"nan": "np.nan", "inf": "np.inf", "-inf": "-np.inf"}[str(x)]
    if x == int(x) and abs(x) < 1e15:
        return str(int(x)) + ".0" if not float(x).is_integer() else repr(float(x))
    return repr(float("%.10g" % x))


def nums(a):
    """[num(x) for x in a] for a flat array of floats, much quicker: `%.10g` for all of them in one go. What it writes
    with a decimal point and without an exponent is what num() writes, and digits alone lack its ".0" (from 1e10 on there is
    an exponent); the others (large, tiny, negative whole numbers, nan) go through it."""
    values = a.tolist()
    return [t if "." in t and "e" not in t else t + ".0" if t.isdigit() else num(x)
            for t, x in zip(("%.10g " * len(values) % tuple(values)).split(), values)]


def timed(v):
    """A run time: all its digits, the number of frames hangs on the last one."""
    if isinstance(v, (float, np.floating)) and v == v and abs(v) != float("inf") and float(num(v)) != float(v):
        return repr(float(v))
    return bare(v)


def timed_args(args, kwargs):  # of wait() and Wait(): the first one is the duration
    return ", ".join(([timed(args[0])] if args else []) + ([args_text(args[1:], kwargs)] if args[1:] or kwargs else []))


class Members(list):
    """g[1:3]: a list for the script's loops, written and used as the group it is in Manim."""

    def __init__(self, items, group):
        super().__init__(items)
        self._group, self._made = group, None

    def _as_group(self):
        if self._made is None:
            self._made = MOB_CLASSES[self._group](*self)
        return self._made

    def __getattr__(self, name):
        if name.startswith("__"):
            raise AttributeError(name)
        return getattr(self._as_group(), name)


for _n in ("copy", "remove", "insert", "sort"):
    setattr(Members, _n, property(lambda self, n=_n: getattr(self._as_group(), n)))


def text_of(v):
    """The Python text that stands for a value in the flattened script."""
    if isinstance(v, (Mob, Sym, Color, Anim, AnimBuilder, Named)):
        return v._text
    if isinstance(v, Members):
        return v._made._text if v._made is not None else f"{v._group}({', '.join(text_of(x) for x in v)})"
    if isinstance(v, bool) or v is None:
        return repr(v)
    if isinstance(v, (int, np.integer)):
        return str(int(v))
    if isinstance(v, (float, np.floating)):
        # (every digit in a statement: a range up to PI must not end before its last tick; ten in the rows of a table)
        x = float(v)
        return num(x) if (SCOPE.recording is not None and not SCOPE.symbolic) or x - x != 0 else repr(x)
    if isinstance(v, str):
        if "\\" in v and '"' not in v and "\n" not in v and not v.endswith("\\"):
            return 'r"' + v + '"'
        return json.dumps(v, ensure_ascii=False)
    if isinstance(v, np.ndarray):
        if v.ndim == 0:
            return text_of(v.item())
        return "[" + ", ".join(text_of(x) for x in v) + "]"
    if isinstance(v, (list, tuple)):
        if v and all([type(x) is Sym for x in v]):  # (the points c2p gives for an array: thousands, at every frame)
            return "[" + ", ".join([x._text for x in v]) + "]"
        return "[" + ", ".join([text_of(x) for x in v]) + "]"
    if isinstance(v, dict):
        return "{" + ", ".join(key_text(k) + ": " + text_of(x) for k, x in v.items()) + "}"
    if isinstance(v, GraphText):
        return v.text()
    if isinstance(v, (set, frozenset, range)):
        return "[" + ", ".join(text_of(x) for x in v) + "]"
    if isinstance(v, type) and issubclass(v, (Mob, Anim)):
        return v._manim_name()
    if callable(v):
        return function_text(v)
    raise TypeError(f"cannot write a {type(v).__name__} into the flattened script")


def key_text(k):
    """The key of a dict or of g[...]: a tuple (the edge or a vertex of a graph) stays a tuple."""
    if not isinstance(k, tuple):
        return text_of(k)
    return "(" + ", ".join(key_text(x) for x in k) + ("," if len(k) == 1 else "") + ")"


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


def argument(v):
    """One number, or one place, in all its digits: a picture as wide as the frame ends on the last pixel with
    14.222222222222221 and one before it with 14.22222222. (Lists of points and tables keep ten digits.)"""
    if isinstance(v, (float, np.floating)) and not isinstance(v, Color) and math.isfinite(v):
        return repr(float(v))
    if isinstance(v, np.ndarray) and v.ndim == 1 and len(v) <= 3 and v.dtype.kind == "f" and np.isfinite(v).all():
        return "[" + ", ".join(repr(x) for x in v.tolist()) + "]"
    return bare(v)


def args_text(args, kwargs):
    parts = [argument(a) for a in args] + [f"{k}={timed(v) if k in ('run_time', 'duration') else argument(v)}" for k, v in kwargs.items()]
    return ", ".join(parts)


def function_text(f):
    """A function handed to Manim (a graph's function, a rate function): the text of a one-line lambda, as written."""
    if isinstance(f, Named):
        return f._text
    if id(f) in KEPT:
        return KEPT[id(f)][0]
    if isinstance(f, np.ufunc):
        return f"lambda x: np.{f.__name__}(x)"
    if isinstance(f, types.BuiltinFunctionType) and f.__module__ == "math":
        return f"lambda x: math.{f.__name__}(x)"
    if isinstance(f, np.vectorize):
        return function_text(f.pyfunc)
    if isinstance(f, functools.partial) and not f.keywords:
        return f"lambda x: ({function_text(f.func)})(" + "".join(text_of(a) + ", " for a in f.args) + "x)"
    if own_instance(f):  # an object with __call__
        f = f.__call__
    if isinstance(f, np.poly1d):
        return "lambda x: np.polyval([" + ", ".join(repr(float(c)) for c in f.coeffs) + "], x)"
    try:
        src = inspect.getsource(f)
    except (OSError, TypeError):
        raise TypeError("a function whose source cannot be read")
    if f.__name__ == "<lambda>":
        if f in WRITING:
            raise TypeError("a lambda that calls itself")
        WRITING.append(f)
        try:
            return lambda_text(f, src)
        finally:
            WRITING.pop()
    own = any(v is f for v in f.__globals__.values()) if not f.__closure__ else any(c.cell_contents is f for c in f.__closure__ if c != types.CellType())
    itself = own and f.__name__ in f.__code__.co_names + f.__code__.co_freevars and not CALLS_ONLY[0]  # it needs its name
    body = None if itself else statements_as_lambda(f, src)
    if body is None and not CALLS_ONLY[0]:
        params = params_text(f)
        try:
            value = FunctionValue(f).of(ast.parse(textwrap.dedent(src)).body[0].body, {}) if params and not itself else None
        except Exception:
            value = None
        if value is not None:
            return f"lambda {params}: " + substitute_closure(f, ast.unparse(value))
        if params and f not in WRITING:
            WRITING.append(f)
            try:
                text = written_out(f, src, params) or branches_as_lambda(f, src)
            finally:
                WRITING.pop()
            if text:
                return text
    if body is None:
        raise TypeError(f"the function {f.__name__} has statements that cannot be one expression (if, for, ...)")
    return with_defaults(f, body)


def lambda_text(f, src):
    body = lambda_source(f) or src[src.find("lambda"):]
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
    if f.__defaults__:  # lambda x, i=i: the value it had when the lambda was made
        params, depth = params_text(f), 0
        for i, ch in enumerate(body):
            depth += (ch in "([{") - (ch in ")]}")
            if ch == ":" and depth == 0:
                break
        if params:
            return f"lambda {params}" + substitute_closure(f, body[i:])
    return substitute_closure(f, body)


LAMBDAS = {}  # file -> its text and its lambdas


def lambda_source(f):
    """The text of this lambda: the line may have several (a, b = f(lambda ...), g(lambda ...)), one of them inside another."""
    path, line = f.__code__.co_filename, f.__code__.co_firstlineno
    if path not in LAMBDAS:
        text = "".join(linecache.getlines(path))
        try:
            LAMBDAS[path] = text, [n for n in ast.walk(ast.parse(text)) if isinstance(n, ast.Lambda)]
        except SyntaxError:
            LAMBDAS[path] = text, []
    text, found = LAMBDAS[path]
    found = [n for n in found if n.lineno == line]
    if len(found) > 1:  # the same code
        def kind(c):
            return c.co_varnames, set(c.co_names) | set(c.co_freevars), {repr(x) for x in c.co_consts if not isinstance(x, (types.CodeType, type(None)))}
        alike = [n for n in found if kind(next(c for c in compile(ast.fix_missing_locations(ast.Expression(n)), path, "eval").co_consts
                                               if isinstance(c, types.CodeType) and c.co_name == "<lambda>")) == kind(f.__code__)]
        if hasattr(f.__code__, "co_positions"):  # (Python 3.11: where the code was written)
            places = [p for p in f.__code__.co_positions() if p[0] and p[2] is not None and p[1] and p[3] is not None and p[3] > p[2]]
            inside = [n for n in found if all((n.body.lineno, n.body.col_offset) <= (p[0], p[2]) and (p[1], p[3]) <= (n.body.end_lineno, n.body.end_col_offset) for p in places)]
            if places and inside:
                alike = [max(inside, key=lambda n: (n.lineno, n.col_offset))]
        found = alike
    return ast.get_source_segment(text, found[0]) if found else None


CALLS_ONLY = [False]  # the function moves something: its `if` and `for` are not written as one expression


WRITING = []


def written_out(f, src, params):
    """A function with `while`, lists it fills, `try`: its source, run by exec() where it is called.
    lambda x: (lambda d: (exec('def f(x): ...', d), d['f'](x))[1])({'np': np, 'math': math})"""
    fn = ast.parse(textwrap.dedent(src)).body[0]
    if any(isinstance(n, (ast.ClassDef, ast.Import, ast.ImportFrom, ast.With, ast.Yield, ast.YieldFrom)) for n in ast.walk(fn)) or fn.decorator_list \
            or not any(isinstance(n, ast.Return) and n.value for n in ast.walk(fn)):
        return None
    names = ", ".join(inspect.signature(f).parameters)
    st = fn.body[1:] if ast.get_docstring(fn) is not None else fn.body
    body = f"def {f.__name__}({names}):\n" + "\n".join("    " + line for s in st for line in ast.unparse(s).splitlines()) + "\n"
    head = body.index("\n") + 1
    body = body[:head] + substitute_closure(f, body[head:])
    return f"lambda {params}: (lambda d: (exec({body!r}, d), d['{f.__name__}']({names}))[1])({{'np': np, 'math': math}})" if len(body) <= 20000 else None


def params_text(f):
    """"x, k=2" (without self); None: there is a default that cannot be written, *args or no parameter"""
    parts = []
    for p in inspect.signature(f).parameters.values():
        if p.kind is not p.POSITIONAL_OR_KEYWORD:
            return None
        try:
            parts.append(p.name if p.default is p.empty else f"{p.name}={text_of(p.default)}")
        except TypeError:
            return None
    return ", ".join(parts)


class Written(ast.NodeTransformer):
    """The local names of an expression, written in as their values."""
    def __init__(self, local):
        self.local = local

    def visit_Name(self, node):
        return self.local.get(node.id, node) if isinstance(node.ctx, ast.Load) else node


class FunctionValue:
    """A function with `if`, `for` and names assigned again, as one expression: its value for any x. of() gives None (or
    an error) when it has something else."""
    def __init__(self, f):
        self.f = f
        self.params = list(inspect.signature(f).parameters)
        self.around = dict(f.__globals__)
        for name, cell in zip(f.__code__.co_freevars, f.__closure__ or ()):
            self.around[name] = cell.cell_contents

    @staticmethod
    def put(node, local):
        node = Written(local).visit(copy.deepcopy(node))
        if sum(1 for _ in ast.walk(node)) > 10000:
            raise TypeError("a very long function")
        return node

    @staticmethod
    def uses(node, name):
        return any(isinstance(n, ast.Name) and n.id == name for n in ast.walk(node))

    @staticmethod
    def returns(st):
        return any(isinstance(n, ast.Return) for s in st for n in ast.walk(s))

    def assign(self, target, value, local):
        if isinstance(target, ast.Name):
            local[target.id] = value
            return True
        if not isinstance(target, (ast.Tuple, ast.List)):
            return False
        pair = isinstance(value, (ast.Tuple, ast.List)) and len(value.elts) == len(target.elts)
        for k, t in enumerate(target.elts):
            if not isinstance(t, ast.Name):
                return False
            local[t.id] = value.elts[k] if pair else ast.Subscript(value, ast.Constant(k), ast.Load())
        return True

    def block(self, st, local):
        held = lambda names, n: names.get(n, ast.Name(n, ast.Load()))
        for s in st:
            if isinstance(s, ast.Pass) or (isinstance(s, ast.Expr) and isinstance(s.value, ast.Constant)):
                continue
            if isinstance(s, ast.Assign):
                v = self.put(s.value, local)
                if not all([self.assign(t, v, local) for t in s.targets]):
                    return False
            elif isinstance(s, ast.AugAssign) and isinstance(s.target, ast.Name):
                local[s.target.id] = self.put(ast.BinOp(ast.Name(s.target.id, ast.Load()), s.op, s.value), local)
            elif isinstance(s, ast.If):
                c, yes, no = self.put(s.test, local), dict(local), dict(local)
                if not self.block(s.body, yes) or not self.block(s.orelse, no):
                    return False
                for n in {**yes, **no}:
                    a, b = held(yes, n), held(no, n)
                    local[n] = a if a is b else self.put(ast.IfExp(c, a, b), {})
            elif isinstance(s, ast.For) and not s.orelse:
                one, items = s.body[0], self.put(s.iter, local)
                if len(s.body) == 1 and isinstance(one, ast.AugAssign) and isinstance(one.op, ast.Add) and isinstance(one.target, ast.Name) \
                        and isinstance(s.target, ast.Name) and not self.uses(one.value, one.target.id):
                    # s += f(k): sum((f(k) for k in items), s)
                    inner = {n: v for n, v in local.items() if n != s.target.id}
                    if any(self.uses(v, s.target.id) for v in inner.values()):
                        return False
                    gen = ast.GeneratorExp(self.put(one.value, inner), [ast.comprehension(s.target, items, [], 0)])
                    local[one.target.id] = ast.Call(ast.Name("sum", ast.Load()), [gen, held(local, one.target.id)], [])
                    continue
                if any(self.uses(items, p) for p in self.params):
                    return False
                values = list(eval(compile(ast.fix_missing_locations(ast.Expression(items)), "", "eval"), self.around))
                if len(values) > 200:
                    return False
                for v in values:
                    if not self.assign(s.target, ast.parse("(" + text_of(v) + ")").body[0].value, local) or not self.block(s.body, local):
                        return False
            else:
                return False
        return True

    def of(self, st, local):
        for k, s in enumerate(st):
            if isinstance(s, ast.Return):
                return self.put(s.value, local) if s.value is not None else None
            if isinstance(s, ast.If) and self.returns([s]):
                a = self.of(s.body + st[k + 1:], dict(local))
                b = self.of(s.orelse + st[k + 1:], dict(local)) if a is not None else None
                return self.put(ast.IfExp(self.put(s.test, local), a, b), {}) if b is not None else None
            if self.returns([s]) or not self.block([s], local):
                return None
        return None


class NoExpression(Exception):
    pass


def unparsed(node):
    """ast.unparse, twice: it keeps the brackets a node needed in the first place where it stands in several."""
    return ast.unparse(ast.parse(ast.unparse(node), mode="eval"))


def fold_name(target, value, local):
    if isinstance(target, ast.Name):
        local[target.id] = value
        return
    if not isinstance(target, (ast.Tuple, ast.List)):
        raise NoExpression
    items = isinstance(value, (ast.Tuple, ast.List)) and len(value.elts) == len(target.elts)
    for k, t in enumerate(target.elts):
        fold_name(t, value.elts[k] if items else ast.Subscript(value, ast.Constant(k), ast.Load()), local)


def fold(f, stmts, local, calls):
    """Statements folded into expressions: (names, calls, result, whether it returned). A name holds the expression it was
    given last (None: only one branch of an `if` has it)."""
    local, calls = dict(local), list(calls)

    class Inline(ast.NodeTransformer):
        def visit_Name(self, node):
            if isinstance(node.ctx, ast.Load) and node.id in local:
                if local[node.id] is None:
                    raise NoExpression
                return local[node.id]
            return node

    def put_in(node):
        out = Inline().visit(copy.deepcopy(node))
        if sum(1 for _ in ast.walk(out)) > 40000:
            raise NoExpression
        return out

    for i, st in enumerate(stmts):
        if isinstance(st, ast.Pass):
            continue
        if isinstance(st, ast.Assign):
            value = put_in(st.value)
            for target in st.targets:
                fold_name(target, value, local)
        elif isinstance(st, ast.AugAssign) and isinstance(st.target, ast.Name):
            local[st.target.id] = put_in(ast.BinOp(ast.Name(st.target.id, ast.Load()), st.op, st.value))
        elif isinstance(st, ast.Expr) and isinstance(st.value, ast.Call):
            calls.append(put_in(st.value))
        elif isinstance(st, ast.Return):
            return local, calls, put_in(st.value) if st.value is not None else None, True
        elif isinstance(st, ast.If):
            test = put_in(st.test)
            returns = any(isinstance(x, ast.Return) for x in ast.walk(st))
            rest = stmts[i + 1:] if returns else []  # the rest belongs to the branch that does not return
            yes, no = (fold(f, b + rest, local, calls) for b in (st.body, st.orelse))
            if len(yes[1]) != len(calls) or len(no[1]) != len(calls):
                raise NoExpression
            if returns:
                if yes[2] is None or no[2] is None:
                    raise NoExpression
                return local, calls, ast.IfExp(test, yes[2], no[2]), True
            both = {}
            for name in [*no[0], *(n for n in yes[0] if n not in no[0])]:
                a, b, before = yes[0].get(name), no[0].get(name), local.get(name)
                if a is b:
                    both[name] = a
                elif a is None or b is None:
                    both[name] = None
                elif b is before and isinstance(a, ast.BinOp) and isinstance(a.op, ast.Add) and a.left is before:
                    # total = total + e in one branch: total + (e if test else 0), so that a loop does not double it
                    both[name] = ast.BinOp(before, ast.Add(), ast.IfExp(test, a.right, ast.Constant(0)))
                else:
                    both[name] = ast.IfExp(test, a, b)
            local.clear()
            local.update(both)
        elif isinstance(st, ast.For) and not st.orelse:
            cells = {n: c.cell_contents for n, c in zip(f.__code__.co_freevars, f.__closure__ or ()) if n not in local}
            try:
                code = compile(ast.fix_missing_locations(ast.Expression(put_in(st.iter))), "<for>", "eval")
                items = list(eval(code, {**f.__globals__, **cells}))
                values = [ast.parse("(" + text_of(x) + ")", mode="eval").body for x in items[:501]]
            except NoExpression:
                raise
            except Exception:  # (a parameter: not known here)
                raise NoExpression from None
            if len(items) > 500:
                raise NoExpression
            for value in values:
                fold_name(st.target, value, local)
                new, calls, _, over = fold(f, st.body, local, calls)
                local.clear()
                local.update(new)
                if over:
                    raise NoExpression
        else:
            raise NoExpression
    return local, calls, None, False


def statements_as_lambda(f, src):
    """A `def` made of plain statements as one lambda: local names (`width = ...`) are written into the places that use
    them, the calls (`m.stretch_to_fit_width(width)`) become a tuple, a last `return x` is the value. `if` gives
    `a if test else b`, a `for` over values that are there already (not a parameter) is unrolled. None when the body has
    anything else."""
    try:
        tree = ast.parse(textwrap.dedent(src))
    except SyntaxError:
        return None
    fn = next((n for n in tree.body if isinstance(n, (ast.FunctionDef, ast.AsyncFunctionDef))), None)
    if fn is None:
        return None
    stmts = list(fn.body)
    if stmts and isinstance(stmts[0], ast.Expr) and isinstance(stmts[0].value, ast.Constant) \
            and isinstance(stmts[0].value.value, str):
        stmts = stmts[1:]  # the docstring
    try:
        _, calls, result, _ = fold(f, stmts, {}, [])
    except NoExpression:
        return None
    params = ", ".join(inspect.signature(f).parameters)
    if result is not None and calls:
        return None  # calls and a value: not one expression Manim's callers would use
    if result is not None:
        return f"lambda {params}: {unparsed(result)}"
    if not calls:
        return f"lambda {params}: None"
    if len(calls) == 1:
        return f"lambda {params}: {unparsed(calls[0])}"
    return f"lambda {params}: (" + ", ".join(unparsed(c) for c in calls) + ")"


def own_instance(v):
    """An object of a class the script wrote (not one of Manim's)."""
    return not isinstance(v, (Mob, Anim, Sym, Named, Color, type)) and type(v).__module__ == "__flatten__" and hasattr(v, "__dict__")


def with_defaults(f, text):
    """lambda t, n=k: ...: the defaults have the values they got where the function was made."""
    ps = list(inspect.signature(f).parameters.values())
    if any(p.kind != p.POSITIONAL_OR_KEYWORD for p in ps) or all(p.default is p.empty for p in ps):
        return substitute_closure(f, text)
    depth, colon = 0, 6
    while colon < len(text) and (depth or text[colon] != ":"):
        depth += (text[colon] in "([{") - (text[colon] in ")]}")
        colon += 1
    if colon >= len(text):
        return substitute_closure(f, text)
    try:
        head = ", ".join(p.name + ("" if p.default is p.empty else "=" + text_of(p.default)) for p in ps)
    except TypeError:
        return substitute_closure(f, text)
    return "lambda " + head + substitute_closure(f, text[colon:])


def branches_as_lambda(f, src):
    """def f(p): ... if p[0] > 0: return a ... return b  ->  lambda p: a if p[0] > 0 else b. None when a statement is something
    else than names set to values, conditions and a return on every way through."""
    try:
        fn = next(n for n in ast.parse(textwrap.dedent(src)).body if isinstance(n, ast.FunctionDef))
    except (SyntaxError, StopIteration):
        return None
    budget = [400]

    def put(node, local):
        class Inline(ast.NodeTransformer):
            def visit_Name(self, n):
                return local.get(n.id, n) if isinstance(n.ctx, ast.Load) else n
        return Inline().visit(copy.deepcopy(node))

    def value(stmts, local):
        local = dict(local)
        for k, st in enumerate(stmts):
            budget[0] -= 1
            if budget[0] < 0:
                return None
            if isinstance(st, ast.Return):
                return put(st.value, local) if st.value is not None else None
            if isinstance(st, ast.Pass) or (isinstance(st, ast.Expr) and isinstance(st.value, ast.Constant)):
                continue
            if isinstance(st, ast.Assign) and len(st.targets) == 1:
                to, v = st.targets[0], put(st.value, local)
                if isinstance(to, ast.Name):
                    local[to.id] = v
                    continue
                if not isinstance(to, (ast.Tuple, ast.List)) or not all(isinstance(x, ast.Name) for x in to.elts):
                    return None
                each = isinstance(v, (ast.Tuple, ast.List))
                if each and len(v.elts) != len(to.elts):
                    return None
                for i, x in enumerate(to.elts):
                    local[x.id] = v.elts[i] if each else ast.Subscript(v, ast.Constant(i), ast.Load())
                continue
            if not isinstance(st, ast.If):
                return None
            ways = [value(list(b) + stmts[k + 1:], local) for b in (st.body, st.orelse)]
            return None if None in ways else ast.IfExp(put(st.test, local), *ways)
        return None

    v = value(fn.body, {})
    return None if v is None else f"lambda {', '.join(inspect.signature(f).parameters)}: {ast.unparse(v)}"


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
    if getattr(f, "__self__", None) is not None and f.__code__.co_varnames:
        names[f.__code__.co_varnames[0]] = f.__self__

    def put(m):
        name, *rest = m.group(0).split(".")
        if name in params or name not in names or names[name] is f:
            return m.group(0)
        v = names[name]
        while rest and own_instance(v) and hasattr(v, rest[0]):  # self.amp, wave.f: the value of that attribute
            v = getattr(v, rest.pop(0))
        t = value(v)
        return m.group(0) if t is None else "".join([t] + ["." + r for r in rest])

    def value(v):
        if isinstance(v, types.ModuleType) or (isinstance(v, type) and not issubclass(v, (Mob, Anim))):
            return None
        if callable(v) and not isinstance(v, (Mob, Named, Sym)):
            try:
                return "(" + function_text(v) + ")"
            except TypeError:
                return None
        try:
            t = text_of(v)
        except TypeError:
            return None
        return t if re.fullmatch(r"[\w.]+", t) else "(" + t + ")"

    return re.sub(r"(?<![\w.])[A-Za-z_]\w*(?:\.[A-Za-z_]\w*)*", put, body)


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
        if PAINTED and line.startswith(("self.play(", "self.wait(", "self.pause(")):
            paint_pixels(True)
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
    def __mod__(self, o): return float(self) % float(o)  # the engine is asked for the number
    def __rmod__(self, o): return float(o) % float(self)
    def __floordiv__(self, o): return float(self) // float(o)
    def __rfloordiv__(self, o): return float(o) // float(self)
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

    def _point_list(self):
        """A list of points (its length is asked for): x.get_vertices(), one group of x.get_vertex_groups()."""
        t = self._text
        if t.endswith((".get_vertices()", ".get_anchors()", ".get_start_anchors()", ".get_end_anchors()", ".get_all_points()", ".get_vertex_groups()",
                       ".get_tick_range()")):
            return True
        if t.endswith(")"):  # x, y = ax.p2c(p): two or three numbers; r, theta = ax.point_to_polar(p)
            depth = 0
            for i in range(len(t) - 1, -1, -1):
                depth += (t[i] == ")") - (t[i] == "(")
                if depth == 0:
                    if t[:i].endswith((".p2c", ".point_to_coords", ".pt2pr", ".point_to_polar", ".i2gc", ".input_to_graph_coords")):
                        return True
                    break
        return t.endswith("]") and t[:t.rfind("[")].endswith(".get_vertex_groups()")

    def __iter__(self):  # x, y, z = point; the rows of get_vertices() and its like: as many as the engine says
        n = int(ENGINE.value(f"len({self._text})")) if self._point_list() else 3
        return iter([self[k] for k in range(n)])

    def __len__(self):
        if self._point_list():
            return int(ENGINE.value(f"len({self._text})"))
        raise TypeError("object of type 'Sym' has no len()")

    def __getattr__(self, name):
        if name.startswith("__"):
            raise AttributeError(name)
        raise NeedsEngine(f"{self._text}.{name}")

    def _real(self):
        return ENGINE.value(self._text)

    def __float__(self): return float(self._real())
    def __format__(self, spec):  # f"{line.get_length():.3f}": the number as it is at this place of the script
        return format(float(self._real()), spec) if spec else str(self)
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
        text = script_text(lines, *self.head)
        # The answer depends only on this text, the question and the program (evaluation is stateless), so it is kept on
        # disk (flatten_answers, next to the images folder: manimcpp_import next to the script): after a small change to the script the questions before
        # the change are answered from there, the ones after it are asked again. The files the text names (pictures,
        # SVGs) count with their size and date: a picture made again with other pixels has another size.
        key = self.answer_key(text, args)
        known = self.recall(key)
        if known is not None:
            return known
        with tempfile.TemporaryDirectory() as d:
            p = Path(d) / "so_far.py"
            p.write_text(text, encoding="utf-8")
            env = dict(os.environ, MANIMCPP_NO_PYTHON="1", MANIMCPP_NO_RUNNER="1")
            r = subprocess.run([self.exe, args[0], str(p), *args[1:]], capture_output=True, text=True, encoding="utf-8", errors="replace", env=env)
        out = r.stdout.strip().splitlines()
        if r.returncode != 0 or not out:
            raise NeedsEngine(f"{args[-1]}  (ManimCpp: {' '.join((r.stderr or r.stdout).split())[:300]})")
        answer = json.loads(out[-1])
        self.remember(key, out[-1])
        return answer

    def answer_key(self, text, args):
        h = hashlib.sha1()
        try:
            st = os.stat(self.exe)
            h.update(f"{self.exe}|{st.st_size}|{st.st_mtime_ns}".encode("utf-8"))
        except OSError:
            return None
        h.update(repr(args).encode("utf-8"))
        h.update(text.encode("utf-8"))
        for name in sorted(set(re.findall(r'"([^"\n]{1,400}\.\w{2,5})"', text))):
            try:
                st = os.stat(name)
                h.update(f"|{name}|{st.st_size}|{st.st_mtime_ns}".encode("utf-8"))
            except (OSError, ValueError):
                pass
        return h.hexdigest()

    def answers_dir(self):
        return IMAGES["dir"].parent / "flatten_answers"

    def recall(self, key):
        if key is None:
            return None
        try:
            return json.loads((self.answers_dir() / (key + ".json")).read_text(encoding="utf-8"))
        except (OSError, ValueError):
            return None

    def remember(self, key, line):
        if key is None:
            return
        try:
            folder = self.answers_dir()
            folder.mkdir(parents=True, exist_ok=True)
            part = folder / (key + ".part")
            part.write_text(line, encoding="utf-8")
            os.replace(part, folder / (key + ".json"))
            if not getattr(self, "_pruned", False):  # (once a run: the oldest go when there are many)
                self._pruned = True
                files = sorted(folder.glob("*.json"), key=lambda f: f.stat().st_mtime)
                for f in files[:max(0, len(files) - 20000)]:
                    f.unlink()
        except OSError:
            pass

    def ask(self, expr, what):
        if OUT.depth > 0 or SCOPE.symbolic or not self.exe:
            raise NeedsEngine(expr)
        key = (len(OUT.lines), what, expr)
        if key not in self.asked:
            # columns_1[1] after columns_1 = table_1.get_columns(): the importer has no object of that name, only the parts it stands for
            if what == "len":
                name = re.match(r"\w+", expr)[0]
                made = next((x for x in reversed(OUT.lines) if x.startswith(name + " = ")), "")
                if ".get_" in made:
                    expr = made[len(name) + 3:] + expr[len(name):]
            if what in ("len", "family", "tex", "points"):
                self.asked[key] = self.run(OUT.lines, "value", what + ":" + expr)[0]
            else:
                self.asked[key] = self.run(OUT.lines + [f"probe__ = ValueTracker(0 + ({expr}))", "self.add(probe__)"], "value", "probe__")[0]
        return self.asked[key]

    def value(self, expr): return self.ask(expr, "value")
    def length(self, ref):
        if ref.endswith(".points"):  # len(part.points)
            return int(self.ask(ref[:-7], "points"))
        return int(self.ask(ref, "len"))
    def tex(self, ref):  # tex_string of a formula or of a part of one; "" when it is not one or cannot be asked
        try:
            return self.ask(ref, "tex")
        except NeedsEngine:
            return ""

    def family(self, ref): return self.ask(ref, "family")  # [[the indices that lead to a member, whether it has points], ...]


ENGINE = Engine()


def _smooth(t, inflection=10.0):
    error = 1 / (1 + math.exp(inflection / 2))
    return min(max((1 / (1 + math.exp(-inflection * (t - 0.5))) - error) / (1 - 2 * error), 0), 1)


# rate functions as numbers (utils/rate_functions.py), for an animation of the script that asks for them while it is worked out
RATES = {
    "linear": lambda t: t, "smooth": _smooth, "rush_into": lambda t: 2 * _smooth(t / 2), "rush_from": lambda t: 2 * _smooth(t / 2 + 0.5) - 1,
    "slow_into": lambda t: math.sqrt(1 - (1 - t) * (1 - t)),
    "double_smooth": lambda t: 0.5 * _smooth(2 * t) if t < 0.5 else 0.5 * (1 + _smooth(2 * t - 1)),
    "there_and_back": lambda t: _smooth(2 * t if t < 0.5 else 2 * (1 - t)),
    "wiggle": lambda t: _smooth(2 * t if t < 0.5 else 2 * (1 - t)) * math.sin(2 * math.pi * t),
    "smoothstep": lambda t: 3 * t ** 2 - 2 * t ** 3, "smootherstep": lambda t: 6 * t ** 5 - 15 * t ** 4 + 10 * t ** 3,
    "ease_in_sine": lambda t: 1 - math.cos(t * math.pi / 2), "ease_out_sine": lambda t: math.sin(t * math.pi / 2),
    "ease_in_out_sine": lambda t: -(math.cos(math.pi * t) - 1) / 2,
}
for _n, _name in ((2, "quad"), (3, "cubic"), (4, "quart"), (5, "quint")):
    RATES["ease_in_" + _name] = lambda t, n=_n: t ** n
    RATES["ease_out_" + _name] = lambda t, n=_n: 1 - (1 - t) ** n
    RATES["ease_in_out_" + _name] = lambda t, n=_n: 2 ** (n - 1) * t ** n if t < 0.5 else 1 - (-2 * t + 2) ** n / 2


class Named:
    """A name of Manim's that is written as it is: a rate function, a constant that is text."""

    def __init__(self, text, call=None):
        self._text = text
        self._call = call
        self.__name__ = text.rsplit(".", 1)[-1]

    def __call__(self, *a, **k):
        if self._call:
            return self._call(*a, **k)
        rate = RATES.get(self._text.replace("rate_functions.", ""))
        if rate and len(a) == 1 and not k and isinstance(a[0], (int, float)):
            return rate(min(max(float(a[0]), 0.0), 1.0))  # smooth(0.3): the number, when it is asked with a number
        return Named(f"{self._text}({args_text(a, k)})")

    def __repr__(self):
        return self._text


class NamedEnum:
    """LineJointType, CapStyleType: Enum classes of Manim whose members are written by their name."""

    def __init__(self, cls, names):
        self._members = []
        for i, n in enumerate(names):
            member = Named(f"{cls}.{n}")
            member.name, member.value = n, i
            self._members.append(member)
            setattr(self, n, member)

    def __iter__(self):
        return iter(self._members)

    def __len__(self):
        return len(self._members)

    def __getitem__(self, name):
        return getattr(self, name)

    def __call__(self, value):
        return value if isinstance(value, Named) else dict(enumerate(self._members))[value]


class Color(str):
    """A colour: behaves as its hex text in the script's own code, is written as the name it had."""

    def __new__(cls, hex_text, text=None):
        self = super().__new__(cls, hex_text)
        self._text = text or json.dumps(hex_text)
        return self

    def _derived(self, call, other=None, t=0):  # (other: the colour it goes towards)
        a = np.array([int(str(self)[i:i + 2], 16) / 255 for i in (1, 3, 5)])
        b = a if other is None else np.array([int(str(other)[i:i + 2], 16) / 255 for i in (1, 3, 5)])
        return Color("#" + "".join("%02X" % int(x * 255) for x in a + (b - a) * t), f"{self._text}.{call}")

    def to_hex(self, *a, **k): return str(self)
    def darker(self, blend=0.2): return self._derived(f"darker({num(blend)})", "#000000", blend)
    def lighter(self, blend=0.2): return self._derived(f"lighter({num(blend)})", "#FFFFFF", blend)
    def invert(self, *a): return Color("#" + "".join("%02X" % (255 - int(str(self)[i:i + 2], 16)) for i in (1, 3, 5)), f"{self._text}.invert()")
    def opacity(self, o): return self._derived(f"opacity({num(o)})")
    def interpolate(self, other, alpha): return self._derived(f"interpolate({text_of(other)}, {num(alpha)})", other, alpha)
    def to_rgb(self): return np.array([int(str(self)[i:i + 2], 16) / 255 for i in (1, 3, 5)])


def make_color(value=None, alpha=1.0):
    if isinstance(value, Color):
        return value
    if isinstance(value, str):
        return Color(value if value.startswith("#") else value, json.dumps(value))
    if isinstance(value, (list, tuple, np.ndarray)):
        v = [float(x) for x in value][:3]
        if not all(isinstance(x, float) for x in value):  # (one whole number among them and all are parts of 255)
            v = [x / 255 for x in v]
            return Color("#" + "".join("%02X" % int(min(max(x + 1e-9, 0), 1) * 255) for x in v))
        return Color("#" + "".join("%02X" % int(min(max(x, 0), 1) * 255) for x in v), f"ManimColor([{', '.join(num(x) for x in v)}])")  # (to_hex() cuts off)
    if isinstance(value, int):
        return Color("#%06X" % value)
    return Color("#000000")


def _colour_from(value):
    if isinstance(value, list) and value and not isinstance(value[0], (int, float)):
        return [make_color(v) for v in value]
    return make_color(value)


for _n in ("from_rgb", "from_rgba", "from_hex", "parse"):
    setattr(make_color, _n, _colour_from)
make_color.from_hsv = lambda hsv: make_color(list(__import__("colorsys").hsv_to_rgb(*hsv)))


# ------------------------------------------------------------------------------------------------ mobjects
VALUE_METHODS = {
    "c2p", "coords_to_point", "p2c", "point_to_coords", "n2p", "number_to_point", "p2n", "point_to_number", "i2gp",
    "input_to_graph_point", "i2gc", "input_to_graph_coords", "point_from_proportion", "proportion_from_point",
    "angle_of_tangent", "slope_of_tangent", "underlying_function", "polar_to_point", "pr2pt", "point_to_polar", "pt2pr",
    "get_value", "family_members_with_points", "get_family", "has_points", "is_off_screen", "has_tip", "has_start_tip", "point_at_angle", "stop_angle",
}
MAKER_WORDS = ("label", "line", "area", "rect", "brace", "graph", "tex", "text", "cell", "row", "column", "entr", "tick_marks",
               "mobject", "group", "tip", "part", "secant", "grid", "dot", "arrow", "vector", "plane", "axes", "axis", "bracket")
MAKERS = {"copy", "plot", "plot_line_graph", "plot_parametric_curve", "plot_implicit_curve", "plot_derivative_graph",
          "plot_antiderivative_graph", "plot_polar_graph", "plot_surface", "plot_vector_field", "generate_target", "get_subcurve",
          "coordinate_label"}
NUMBER_ATTRS = {"width", "height", "depth", "length", "font_size", "radius", "stroke_width", "fill_opacity", "stroke_opacity", "unit_size",
                "t_min", "t_max", "x_min", "x_max", "y_min", "y_max"}
# attributes the constructors store (arc.py, polygram.py, line.py): the keyword when it was given, else read by the engine
STORED_ATTRS = {"x_length", "y_length", "z_length", "start_angle", "angle", "arc_center", "inner_radius", "outer_radius", "corner_radius", "buff", "num_components",
                "side_length"}
# what setting means something to Manim on any mobject (besides NUMBER_ATTRS and the parameters of its class)
MOB_ATTRS = {"color", "fill_color", "stroke_color", "z_index", "points", "name", "dim", "background_stroke_color",
             "background_stroke_width", "background_stroke_opacity", "sheen_factor", "sheen_direction", "joint_type", "cap_style"}
POINT_METHOD = re.compile(r"get_(center|start|end|top|bottom|left|right|corner|edge_center|critical_point|boundary_point|"
                          r"center_of_mass|midpoint|vertices|anchors|points|all_points|start_and_end|x|y|z|coord|"
                          r"width|height|depth|angle|length|unit_vector|vector|value|arc_center|radius|color|fill_color|"
                          r"stroke_color|fill_opacity|stroke_opacity|stroke_width|num_curves|projection|origin|"
                          r"zenith_angle|nth_curve_points|last_point|first_point|vertex_groups)$")


def is_maker(name):
    if name in MAKERS:
        return True
    if not name.startswith("get_") or POINT_METHOD.match(name):
        return False
    return any(w in name for w in MAKER_WORDS)


def put_members(d, given, at, counted=False):
    """Mobject._insert_submobjects: a mobject is a member once (given twice, the last place counts); one that is there moves."""
    add = [a for i, a in enumerate(given) if not any(b is a for b in given[i + 1:])]
    m = d["_members"]
    n = len(m)
    to = n if at < 0 and not counted else min(max(at if at >= 0 else n + at, 0), n)
    for a in add:
        for k in range(len(m) - 1, -1, -1):
            if m[k] is a:
                del m[k]
                if k < to:
                    to -= 1
    m[to:to] = add


POINTLESS = {"SVGMobject", "Text", "MarkupText", "Paragraph", "Code", "Tex", "MathTex", "SingleStringMathTex", "BulletedList",
             "Title", "DecimalNumber", "Integer", "Variable", "Matrix", "IntegerMatrix", "DecimalMatrix", "MobjectMatrix", "Table", "MathTable", "IntegerTable",
             "DecimalTable", "MobjectTable", "Axes", "ThreeDAxes", "NumberPlane", "ComplexPlane", "PolarPlane", "BarChart", "VGroup", "Group"}


class MemberList(list):
    """g.submobjects: the list itself in Manim, so a change of it is a change of the group."""

    def __init__(self, owner, items=None):
        super().__init__(owner.__dict__["_members"] if items is None else items)
        self._owner = owner

    def _change(self, call, *args):
        self._owner._call(call, args, {})
        self[:] = self._owner.__dict__["_members"]

    def append(self, x): self._change("add", x)
    def extend(self, xs): self._change("add", *list(xs))
    def insert(self, i, x): self._change("insert", i, x)
    def remove(self, x): self._change("remove", x)
    def reverse(self): self._change("invert")
    def clear(self): self._change("remove", *list(self))

    def pop(self, i=-1):
        r = self[i]
        self._change("remove", r)
        return r

    def sort(self, *a, **k): raise NotImplementedError("submobjects.sort")


CLASS_DEFAULTS = {}


def set_default(cls, kwargs):
    """Square.set_default(color=RED): written where it stands."""
    name = cls.__dict__.get("_manim")
    if not name:
        raise NotImplementedError("set_default of a class of the script")
    if kwargs:
        CLASS_DEFAULTS.setdefault(name, {}).update(kwargs)
    else:
        CLASS_DEFAULTS.pop(name, None)
    line = f"{name}.set_default({args_text((), kwargs)})"
    if CONFIG._in_scene:
        OUT.emit(line)
    else:
        CONFIG._lines.append(line)


def gives_animation(cls, name):
    """The methods that return an animation: Table.create, BraceLabel.creation_anim ..."""
    if name == "create":
        return cls.endswith("Table") or cls in ("ManimBanner", "StreamLines")
    return (name, cls) in (("expand", "ManimBanner"), ("creation_anim", "BraceLabel"), ("creation_anim", "BraceText"), ("end_animation", "StreamLines"))


def make_elements(cls, args, kwargs):
    """Table(..., element_to_mobject=a function of the script): called for each entry, the result is a MobjectTable / MobjectMatrix."""
    f = kwargs.get("element_to_mobject")
    if cls not in ("Table", "Matrix") or not isinstance(f, (types.FunctionType, types.MethodType)):
        return cls, args, kwargs
    if f.__name__ == "<lambda>" and f.__code__.co_argcount == 1 and not isinstance(f, types.MethodType):  # lambda s: Text(s, font="Arial"): the engine reads it
        call = ast.parse(function_text(f), mode="eval").body.body
        name = f.__code__.co_varnames[0]
        if (isinstance(call, ast.Call) and isinstance(call.func, ast.Name) and call.func.id in ("Text", "Paragraph", "Tex", "MathTex", "Integer", "DecimalNumber")
                and len(call.args) == 1 and isinstance(call.args[0], ast.Name) and call.args[0].id == name
                and all(k.arg and not any(isinstance(n, (ast.Call, ast.JoinedStr)) or (isinstance(n, ast.Name) and n.id == name) for n in ast.walk(k.value)) for k in call.keywords)):
            return cls, args, kwargs
    rest = dict(kwargs)
    config = rest.pop("element_to_mobject_config", None) or {}
    rest.pop("element_to_mobject")
    given = args[0] if args else rest.pop("table" if cls == "Table" else "matrix")
    return f"Mobject{cls}", ([[f(x, **config) for x in row] for row in given],) + tuple(args[1:]), rest


HALF_SET = {}  # id of a VGroup -> (it, its members after the first half of b[i], b[j] = b[j], b[i])


class Mob:
    _manim = None  # the Manim class this stands for
    set_default = classmethod(lambda cls, **kwargs: set_default(cls, kwargs))

    @classmethod
    def _manim_name(cls):
        for c in cls.__mro__:
            if c.__dict__.get("_manim"):
                return c.__dict__["_manim"]
        return "VMobject"

    @classmethod
    def from_three_points(cls, *args, **kwargs):
        """Circle.from_three_points(p1, p2, p3), Angle.from_three_points(A, B, C): a new mobject."""
        new = Mob.__new__(cls)
        d = new.__dict__
        d["_members"], d["_kwargs"], d["_updaters"] = [], dict(kwargs), []
        call = f"{cls._manim_name()}.from_three_points({args_text(args, kwargs)})"
        if OUT.depth > 0:
            d["_text"], d["_inline"] = call, True
        else:
            d["_text"], d["_inline"] = OUT.name(cls._manim_name()), False
            OUT.emit(f"{d['_text']} = {call}")
        return new

    @classmethod
    def from_networkx(cls, nxgraph, **kwargs):
        if cls._manim_name() not in GRAPHS:
            raise AttributeError(f"type object '{cls.__name__}' has no attribute 'from_networkx'")
        return cls(list(nxgraph.nodes), list(nxgraph.edges), **kwargs)

    def __init__(self, *args, **kwargs):
        d = self.__dict__
        d["_members"] = []
        d["_tracked"] = False  # a VGroup / Group the script made: _members is its list of submobjects, in Manim's order
        d["_kwargs"] = dict(kwargs)
        d["_updaters"] = []
        cls = self._manim_name()
        if cls == "ImageMobject":  # a computed picture: from a PNG file (see image_file)
            if args and image_file(args[0]):
                args = (image_file(args[0]),) + tuple(args[1:])
            elif image_file(kwargs.get("filename_or_array")):
                kwargs = dict(kwargs, filename_or_array=image_file(kwargs["filename_or_array"]))
                d["_kwargs"] = dict(kwargs)
        params = [p["name"] for p in API["mobjects"].get(cls, {}).get("params", []) if not p.get("variadic")]
        for p, a in zip(params, args):
            d["_kwargs"].setdefault(p, a)
        cls, args, kwargs = make_elements(cls, args, kwargs)
        if OUT.depth > 0:  # (a statement gets what set_default() said when it is read)
            kwargs = {**{k: v for k, v in CLASS_DEFAULTS.get(cls, {}).items() if k not in params[:len(args)]}, **kwargs}
        if cls in GRAPHS:
            nodes, edges = ([list(x) if isinstance(x, list) else x for x in d["_kwargs"].get(k, ())] for k in ("vertices", "edges"))
            for k, x in (("vertices", nodes), ("edges", edges)):  # (a range, dict keys, a generator)
                if k in kwargs:
                    kwargs[k] = x
                elif params.index(k) < len(args):
                    args = args[:params.index(k)] + (x,) + args[params.index(k) + 1:]
            args, kwargs = graph_arguments(params, args, kwargs, nodes, edges, cls == "DiGraph")
        call = f"{cls}({args_text(args, kwargs)})"
        if OUT.depth > 0:
            d["_text"] = call
            d["_inline"] = True
        else:
            d["_text"] = OUT.name(cls)
            d["_inline"] = False
            d["_line"] = len(OUT.lines)
            OUT.emit(f"{d['_text']} = {call}")
        if cls in GRAPHS:
            put_graph_parts(self, nodes, edges)
        if cls in ("MathTex", "Tex", "SingleStringMathTex") and args and all(isinstance(a, str) for a in args):
            d["tex_string"] = kwargs.get("arg_separator", " " if cls == "MathTex" else "").join(args)
        if cls == "VDict":
            d["_members"] = [a for a in flat(args) if isinstance(a, Mob)]
        elif cls in GROUPS:
            d["_tracked"] = True
            insert_members(self, 0, [a for a in flat(args) if isinstance(a, Mob)])

    # ---- what the script does with it
    def _call(self, name, args, kwargs):
        d = self.__dict__
        if not args and not kwargs:  # for t in line.get_tick_marks(), for axis in ax.get_axes(): the parts themselves
            if name == "get_tick_marks":
                return Part(self, "ticks")
            if name in ("get_axes", "get_x_axis", "get_y_axis", "get_z_axis"):
                return Part(self, name[4:])
        if name == "add_updater":
            return add_updater(self, *args, **kwargs)
        if name == "auto_zoom" and d["_text"] == "self.camera" and (args[3] if len(args) > 3 else kwargs.get("animate", True)):
            b = AnimBuilder(f"self.camera.auto_zoom({args_text(args, kwargs)})", self.frame)  # an animation of the frame
            b._targets.append((name, args))
            return b
        if name == "remove_updater" and callable(args[0] if args else kwargs.get("update_function")):
            # written as the lambda it was added as; an updater that computes is written as a table: then only when it is the last one
            f = args[0] if args else kwargs["update_function"]
            left = [u for u in d["_updaters"] if u != f]
            if len(left) == len(d["_updaters"]):
                return self
            d["_updaters"] = left
            try:
                text = read_updater(f)
            except Exception:
                text = None
            if text is not None:
                OUT.emit(f"{d['_text']}.remove_updater({text})")
                return self
            if not left:
                OUT.emit(f"{d['_text']}.clear_updaters()")
                return self
        if name == "become" and len(args) == 1 and not kwargs and isinstance(args[0], Mob) and args[0].__dict__.get("_copy_of") is self:
            args[0].__dict__["_copy_of"] = None
            SCOPE.copies -= 1
            return self
        if name == "creation_anim" or (name in ("create", "unwrite", "expand") and (self._manim_name() == "ManimBanner" or (name == "create" and "Table" in self._manim_name()))):
            a = Anim.__new__(anim_class("Unwrite" if name == "unwrite" else "Create"))  # methods that give an animation
            a._text, a._args, a._kwargs = f"{d['_text']}.{name}({args_text(args, kwargs)})", (self,), kwargs
            return a
        if name == "update":  # what the updaters do, once, here (the engine runs them at every frame besides)
            for f in list(d["_updaters"]):
                try:
                    run_updater(self, f, None)
                except NeedsEngine:
                    raise
                except Exception as e:
                    note(f"{d['_text']}.update(): {type(e).__name__}: {str(e)[:120]}; left out")
            return self
        if name == "index_of_part" and len(args) == 1 and isinstance(args[0], Mob):  # MathTex.index_of_part(m[2])
            k = re.fullmatch(re.escape(d["_text"]) + r"\[(-?\d+)\]", args[0].__dict__["_text"])
            if k:
                return int(k[1]) + (len(self) if int(k[1]) < 0 else 0)
        if name == "get_tex_string" and not d.get("_inline") and ENGINE.tex(d["_text"]):
            return ENGINE.tex(d["_text"])
        if name in ("get_family", "family_members_with_points") and OUT.depth == 0 and not SCOPE.symbolic and not d.get("_inline"):
            return family_list(self, name[0] == "f")
        if name == "get_tex_string" and "tex_string" in d:
            return d["tex_string"]
        if name == "get_updaters":
            return list(d["_updaters"])
        if name == "get_style":  # b.set_style(**a.get_style()) (vectorized_mobject.py:434)
            return {key: value_call(self, f"get_{key}", (), {}) for key in ("stroke_opacity", "stroke_width", "fill_color", "fill_opacity", "stroke_color")}
        if gives_animation(self._manim_name(), name):  # self.play(table.create())
            return Named(f"{d['_text']}.{name}({args_text(args, kwargs)})")
        if name == "has_time_based_updater":
            return any(takes_dt(f) for f in d["_updaters"])
        if self._manim_name() == "ImageMobject":
            if name == "get_pixel_array":
                return self.pixel_array
            if name in ("set_color", "set_opacity", "fade", "become"):
                d["_repainted"] = True
        if name in VALUE_METHODS or (name.startswith("get_") and not is_maker(name)) or name.startswith("is_"):
            return value_call(self, name, args, kwargs)
        if is_maker(name):
            return made_by(self, name, args, kwargs)
        if "_graph" in d and name in GRAPH_EDITS and SCOPE.recording is None and not d["_inline"]:
            return graph_call(self, name, args, kwargs)
        tracked = d.get("_tracked")
        if name in ("shuffle", "shuffle_submobjects") and not args and not kwargs and OUT.depth == 0 and not SCOPE.symbolic and not d.get("_inline"):
            now = list(d["_members"]) if tracked else [Part(self, None, p) for p, _ in ENGINE.family(d["_text"]) if p.count("[") == 1]
            random.shuffle(now)  # Mobject.shuffle: the order is Python's, known here
            if tracked:
                d["_members"] = now
            OUT.emit(f"{d['_text']}.set(submobjects={text_of(now)})")
            return self
        if tracked and name in ("add", "add_to_back"):
            insert_members(self, len(d["_members"]) if name == "add" else 0, [a for a in flat(args) if isinstance(a, Mob)])
        elif tracked and name == "insert" and len(args) == 2 and isinstance(args[0], (int, np.integer)) and isinstance(args[1], Mob):
            insert_members(self, int(args[0]), [args[1]])
        elif tracked and name == "invert":
            invert_members(self, bool(args[0] if args else kwargs.get("recursive")))
        elif name in REORDERS or (tracked and name == "insert"):  # from here on the engine is asked for the members
            d["_tracked"] = False
            if name in ("become", "align_data"):  # (the argument is aligned too)
                for a in args:
                    if isinstance(a, Mob):
                        a.__dict__["_tracked"] = False
        elif name in ("add", "add_to_back", "insert"):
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
            return AnimBuilder(f"{d['_text']}.animate", self)
        if name in ("submobjects", "submobjects_list") and d["_members"]:
            return MemberList(self)
        if name == "submobjects" and self._manim_name() not in ("Graph", "DiGraph", "VDict", "SampleSpace"):  # what the engine made (the shapes of an SVGMobject, the letters of a Text): its members as parts
            if OUT.depth == 0 and not SCOPE.symbolic and not d["_inline"]:
                return MemberList(self, [Part(self, None, path) for path, _ in ENGINE.family(d["_text"]) if path.count("]") == 1])
            if self._manim_name() in POINTLESS:
                return self  # (without points of its own m.submobjects[k] is m[k])
        if name == "pixel_array" and self._manim_name() == "ImageMobject" and not d.get("_repainted"):
            d["pixel_array"] = pixels_of(d["_kwargs"])
            d["_pixels"] = d["pixel_array"].copy()
            if not d["_inline"]:
                PAINTED.append(self)
            return d["pixel_array"]
        if name in ("text", "original_text") and self._manim_name() in ("Text", "MarkupText") and isinstance(d["_kwargs"].get("text"), str):
            # Text.__init__ ends with self.text = text_without_tabs.replace(" ", "").replace("\n", ""); original_text is the argument
            given = d["_kwargs"]["text"]
            return given if name == "original_text" else given.replace("\t", "").replace(" ", "").replace("\n", "")
        # (.label is never the text the constructor got: LabeledLine.label is the Label, BraceLabel.label and Variable.label the formula)
        if name in ("color", "fill_color", "stroke_color"):  # (it may have been set since)
            return value_call(self, "get_" + name, (), {})
        if name in ("x_range", "y_range", "z_range") and self._manim_name() in ("Axes", "ThreeDAxes", "NumberPlane", "NumberLine") \
                and isinstance(d["_kwargs"].get(name), (list, tuple)) and len(d["_kwargs"][name]) == 2:
            return [*d["_kwargs"][name], 1]  # x_range = [*x_range, default_step]
        if name in d["_kwargs"] and not isinstance(d["_kwargs"][name], Mob) and name not in NUMBER_ATTRS and name != "label":
            return d["_kwargs"][name]
        if name in NUMBER_ATTRS or name in STORED_ATTRS:
            return Sym(f"{d['_text']}.{name}", True)
        if name == "tex_string" and not d.get("_inline") and ENGINE.tex(d["_text"]):
            return ENGINE.tex(d["_text"])
        return Part(self, name)

    def __setattr__(self, name, value):
        if name.startswith("_"):
            self.__dict__[name] = value
            return
        if self.__dict__.get("_inline") and (name in MOB_ATTRS or name in NUMBER_ATTRS) and not isinstance(value, Mob) and not callable(value):
            # polygon.stroke_width = 1 in an always_redraw
            self._text += f".set_points({text_of(value)})" if name == "points" else f".set({name}={text_of(value)})"
        if name == "pixel_array" and self._manim_name() == "ImageMobject":  # (see paint_pixels; bake_alpha looks at it itself)
            if "pixel_array" not in self.__dict__ and OUT.depth == 0:
                try:
                    self.pixel_array
                except Exception:
                    pass
            self.__dict__[name] = value
            return
        named = isinstance(value, Named) and name in ("joint_type", "cap_style")  # line.joint_type = LineJointType.ROUND
        if (named or isinstance(value, (Mob, int, float, str, bool, np.ndarray, list, tuple, Sym, Color))) and not self.__dict__.get("_inline"):
            self.__dict__[name] = value
            if isinstance(value, Mob) and name in ("target", "saved_state"):  # what MoveToTarget / Restore go to
                line = f"{self.__dict__['_text']}.{name} = {text_of(value)}"
                (SCOPE.recording if SCOPE.recording is not None else OUT.lines).append(line)
            if isinstance(value, Mob) or (callable(value) and not named):
                return  # (a script's own bookkeeping: `self.rect = rect`)
            if type(self).__module__ == "__flatten__" and name not in MOB_ATTRS and name not in NUMBER_ATTRS:
                return  # (a class of the script, `class Plot(VGroup)`, keeping its own data: `self.xr = (0, 10)`)
            line = f"{self.__dict__['_text']}.{name} = {text_of(value)}"
            (SCOPE.recording if SCOPE.recording is not None else OUT.lines).append(line)
        else:
            self.__dict__[name] = value

    def __getitem__(self, k):
        if "_graph" in self.__dict__:
            for parts in (self.vertices, self.edges):
                if k in parts:
                    return parts[k]
            raise ValueError(f"Could not find {k} in vertices or edges")
        m = self.__dict__["_members"] if self.__dict__.get("_tracked") else []
        if m and isinstance(k, (int, np.integer)):
            return m[k]
        if m and isinstance(k, slice):
            return Members(m[k], "Group" if self._manim_name() == "Group" else "VGroup")
        if isinstance(k, slice):
            t = ":".join("" if x is None else text_of(x) for x in (k.start, k.stop, k.step))
            if k.step is None:
                t = t.rstrip(":")
                t += "" if ":" in t else ":"  # g[1:] stays a slice (g[1] is one member)
            return Part(self, None, f"[{t}]")
        return Part(self, None, f"[{text_of(k)}]")

    def __iter__(self):
        m = self.__dict__["_members"] if self.__dict__.get("_tracked") else []
        if m:
            return iter(list(m))
        if "_graph" in self.__dict__:
            return iter([*self.vertices.values(), *self.edges.values()])
        n = ENGINE.length(self.__dict__['_text'])
        return iter([Part(self, None, f"[{i}]") for i in range(n)])

    def __len__(self):
        m = self.__dict__["_members"] if self.__dict__.get("_tracked") else []
        return len(m) if m else ENGINE.length(self.__dict__['_text'])

    def __setitem__(self, k, value):
        # VGroup.__setitem__: submobjects[key] = value, written as the insert and the remove that do the same
        d = self.__dict__
        if self._manim_name() == "VGroup" and d.get("_tracked") and self._set_members_of(k, value):
            return
        if not isinstance(k, (int, np.integer)) or not isinstance(value, Mob) or self._manim_name() != "VGroup":
            raise TypeError(f"'{type(self).__name__}' object does not support item assignment")
        n = len(self)
        k = int(k) + n if k < 0 else int(k)
        if k < 0 or k >= n:
            raise IndexError("list assignment index out of range")
        if d.get("_tracked") and any(value is m for m in d["_members"]):
            raise NeedsEngine("a member put into its group a second time")
        old = d["_members"][k] if d.get("_tracked") else None
        self._call("insert", (k, value), {})
        self._call("remove", (old if d.get("_tracked") else Part(self, None, f"[{k + 1}]"),), {})

    def _set_members_of(self, k, value):
        # b[i], b[j] = b[j], b[i] and b[0:2] = [...]: all taken out and put in again in the new order. Between the two halves
        # of a swap one member is there twice: HALF_SET keeps that list until the other half
        half = HALF_SET.get(id(self))
        to = list(half[1] if half else self.__dict__["_members"])
        value = list(value) if isinstance(k, slice) else value
        if not all(isinstance(m, Mob) for m in (value if isinstance(k, slice) else [value])):
            return False
        to[k] = value
        if len({id(m) for m in to}) < len(to):
            HALF_SET[id(self)] = (self, to)
            return True
        if not half and not isinstance(k, slice):
            return False  # (one other member: the insert and the remove)
        HALF_SET.pop(id(self), None)
        old = list(self.__dict__["_members"])
        if old:
            self._call("remove", tuple(old), {})
        if to:
            self._call("add", tuple(to), {})
        return True

    # VGroup.__add__ / __sub__ (vectorized_mobject.py:2366): a new VGroup of the submobjects and the other one / without it
    def __add__(self, o):
        if self._manim_name() != "VGroup" or not isinstance(o, Mob):
            return NotImplemented
        return MOB_CLASSES["VGroup"](*list(self), o)

    def __sub__(self, o):
        if self._manim_name() != "VGroup" or not isinstance(o, Mob):
            return NotImplemented
        return MOB_CLASSES["VGroup"](*list(self))._call("remove", (o,), {})

    def __bool__(self): return True
    __hash__ = object.__hash__
    def __eq__(self, o): return self is o

    # g += m, g + m, ax @ (x, y)
    def __iadd__(self, o): return self._call("add", (o,), {})
    def __isub__(self, o): return self._call("remove", (o,), {})
    def __matmul__(self, o): return value_call(self, "c2p", tuple(o) if isinstance(o, (tuple, list)) else (o,), {})


# ---- Graph, DiGraph: g.vertices and g.edges are dicts of the script (the keys in Manim's order), the values parts: g[(1, 2)]
GRAPHS = {"Graph", "DiGraph"}
GRAPH_EDITS = {"add_vertices", "add_edges", "remove_vertices", "remove_edges", "change_layout"}


class GraphText:
    """The vertices and edges of a graph, its options, a layout: tuples stay tuples in the text."""

    def __init__(self, value):
        self.value = value

    def text(self, v=None):
        v = self.value if v is None else v
        if isinstance(v, dict):
            return "{" + ", ".join(key_text(k) + ": " + self.text(x) for k, x in v.items()) + "}"
        if isinstance(v, list):
            return "[" + ", ".join(self.text(x) if x is not None else "None" for x in v) + "]"
        return key_text(v)


def graph_arguments(names, args, kwargs, nodes, edges, directed):
    """The arguments of Graph(...) or change_layout(...) as they are written: a layout that is a function is called here,
    once (_determine_graph_layout), and becomes the dict of positions it gives."""
    args, kwargs = list(args), dict(kwargs)

    def given(name):
        i = names.index(name) if name in names else len(args)
        return args[i] if i < len(args) else kwargs.get(name)

    f = given("layout")
    if callable(f) and not isinstance(f, (Mob, Sym, Named)):
        config = dict(given("layout_config") or {})
        for name in ("partitions", "root_vertex"):
            if given(name) is not None:
                config.setdefault(name, given(name))
        try:
            import networkx as nx
            graph = nx.DiGraph() if directed else nx.Graph()
            graph.add_nodes_from(nodes)
            graph.add_edges_from(edges)
        except ImportError:
            graph = list(nodes)
        scale = given("layout_scale")
        places = {k: np.asarray(v, dtype=float) for k, v in f(graph, scale=2 if scale is None else scale, **config).items()}
        i = names.index("layout")
        if i < len(args):
            args[i:] = [places]
        else:
            kwargs["layout"] = places
        for name in ("layout_scale", "layout_config", "partitions", "root_vertex"):
            kwargs.pop(name, None)
    return [graph_value(a) for a in args], {k: graph_value(v) for k, v in kwargs.items()}


def graph_value(v): return GraphText(v) if isinstance(v, (dict, list, tuple)) else v


def put_graph_parts(mob, vertices, edges):
    d = mob.__dict__
    d["_graph"] = True
    d["vertices"] = {v: Part(mob, None, f"[{key_text(v)}]") for v in vertices}
    d["edges"] = {tuple(e): Part(mob, None, f"[{key_text(tuple(e))}]") for e in edges}


def edit_graph(mob, name, args, kwargs):
    """The arguments of a method that changes the graph, as they are written, and the parts it adds."""
    d, new = mob.__dict__, []

    def add(parts, key):
        if key not in parts:
            parts[key] = Part(mob, None, f"[{key_text(key)}]")
        new.append(parts[key])

    if name == "change_layout":
        args, kwargs = graph_arguments(["layout", "layout_scale", "layout_config", "partitions", "root_vertex"], args, kwargs,
                                       d["vertices"], d["edges"], mob._manim_name() == "DiGraph")
        return args, kwargs, new
    if name == "add_vertices":
        for v in args:
            add(d["vertices"], v)
    elif name == "add_edges":
        for v in {v for e in args for v in e}:
            if v not in d["vertices"]:
                add(d["vertices"], v)
        for e in args:
            add(d["edges"], tuple(e))
    elif name == "remove_vertices":
        for v in args:
            d["vertices"].pop(v, None)
            for e in [e for e in d["edges"] if v in e]:
                del d["edges"][e]
    else:
        for e in args:
            d["edges"].pop(tuple(e), None)
    return [graph_value(a) for a in args], {k: graph_value(v) for k, v in kwargs.items()}, new


def graph_call(mob, name, args, kwargs):
    """g.add_edges(...) and the like: what they return is written down too, but a group the script throws away takes its
    line back (__del__: at once in CPython)."""
    args, kwargs, new = edit_graph(mob, name, args, kwargs)
    call = f"{mob.__dict__['_text']}.{name}({args_text(args, kwargs)})"
    if name == "change_layout" or name == "add_vertices":
        OUT.emit(call)
        return mob if name == "change_layout" else new
    if "GraphGroup" not in MOB_CLASSES:
        MOB_CLASSES["GraphGroup"] = type("GraphGroup", (mob_class("VGroup"),), {"__del__": forget_group})
    cls = MOB_CLASSES["GraphGroup"]
    if name == "add_edges":
        OUT.emit(call)
        group = cls(*new)
        group._line, group._instead = len(OUT.lines), None
        return group
    group = Mob.__new__(cls)  # remove_vertices, remove_edges: the engine gives the group of what was removed
    d = group.__dict__
    d["_members"], d["_kwargs"], d["_updaters"], d["_tracked"], d["_inline"] = [], {}, [], False, False
    d["_text"] = OUT.name("VGroup")
    OUT.emit(f"{d['_text']} = {call}")
    group._line, group._instead = len(OUT.lines), call
    return group


def forget_group(group):
    if len(OUT.lines) == group.__dict__.get("_line") and OUT.lines[-1].startswith(group.__dict__["_text"] + " = "):
        OUT.lines[-1:] = [group._instead] if group._instead else []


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

    __self__ = property(lambda self: self.__dict__["_owner"])
    __name__ = property(lambda self: self.__dict__["_name"])


REORDERS = {"sort", "sort_submobjects", "shuffle", "shuffle_submobjects", "become", "restore", "align_data", "align_submobjects",
            "add_n_more_submobjects", "null_point_align", "push_self_into_submobjects", "set_submobjects"}


def insert_members(mob, index, given):
    """Mobject._insert_submobjects (mobject.py:491), for add / add_to_back / insert: a member that is there already is moved."""
    unique = []  # remove_list_redundancies: the last of each stays
    for a in reversed(given):
        if not any(a is u for u in unique):
            unique.insert(0, a)
    if not unique:
        return
    s = mob.__dict__["_members"]
    if not s:
        mob.__dict__["_members"] = unique
        return
    n = len(s)
    norm = min(max(index if index >= 0 else n + index, 0), n)
    if len(unique) == 1:
        one = unique[0]
        if any(s[j] is one for j in (norm - 1, norm) if 0 <= j < n):
            return
        old = next((k for k in range(n) if s[k] is one), -1)
        if old < 0:
            s.insert(norm, one)
            return
        at = norm if norm < old else norm - 1
        s.pop(old)
        s.insert(at, one)
        return
    head = [x for x in s[:norm] if not any(x is u for u in unique)]
    tail = [x for x in s[norm:] if not any(x is u for u in unique)]
    mob.__dict__["_members"] = head + unique + tail


def invert_members(mob, recursive):
    """Mobject.invert"""
    if recursive:
        for c in mob.__dict__["_members"]:
            if isinstance(c, Mob):
                invert_members(c, True)
    mob.__dict__["_members"].reverse()


def family_list(mob, with_points):
    """get_family() / family_members_with_points(): the object and every member below it, as the script's own objects where
    it made the groups and as parts (g[1][0]) elsewhere. One question to the engine."""
    out = []
    for path, points in ENGINE.family(mob.__dict__["_text"]):
        if with_points and not points:
            continue
        cur = mob
        for k in re.findall(r"\[(\d+)\]", path):
            d = cur.__dict__
            cur = d["_members"][int(k)] if d.get("_tracked") and int(k) < len(d["_members"]) else Part(cur, None, f"[{k}]")
        out.append(cur)
    return out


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
        if args[0].dtype.kind == "f" and args[0].shape[1] in (2, 3):
            columns = [nums(column) for column in args[0].T]
            return [Sym(f"{ref}.c2p({', '.join(row)})", True) for row in zip(*columns)]
        return [Sym(f"{ref}.c2p({args_text(tuple(row), {})})", True) for row in args[0]]  # one point per row
    if name == "get_start_and_end" and not args and not kwargs:  # s, e = line.get_start_and_end()
        return (Sym(f"{ref}.get_start()", True), Sym(f"{ref}.get_end()", True))
    return Sym(f"{ref}.{name}({args_text(args, kwargs)})", True)


def made_by(mob, name, args, kwargs):
    """A method that gives a new mobject: `ax.plot(...)`, `m.copy()`, `table.get_rows()`."""
    new = Mob.__new__(MOB_CLASSES["VMobject"])
    d = new.__dict__
    d["_members"], d["_kwargs"], d["_updaters"] = [], dict(kwargs), []
    if name == "copy" and SCOPE.param is mob and not args and not kwargs:
        # an updater that works on a copy of its mobject and gives it back (m = mob.copy(); ...; mob.become(m)): the calls
        # are those of the mobject itself. A copy that is not given back cannot be read this way (SCOPE.copies stays).
        d["_text"], d["_inline"], d["_copy_of"] = mob.__dict__["_text"], False, mob
        SCOPE.copies += 1
        return new
    if name in ("get_graph_label", "get_secant_slope_group"):  # label.dot is the Dot, group.dx_label the label: parts, not the keywords
        for key in ("dot", "dx_label"):
            d["_kwargs"].pop(key, None)
    call = f"{mob.__dict__['_text']}.{name}({args_text(args, kwargs)})"
    if OUT.depth > 0 or mob.__dict__.get("_inline"):
        d["_text"], d["_inline"] = call, True
    else:
        d["_text"], d["_inline"] = OUT.name("copy" if name == "copy" else name.replace("get_", "")), False
        OUT.emit(f"{d['_text']} = {call}")
    if name == "copy" and "_graph" in mob.__dict__:
        put_graph_parts(new, mob.vertices, mob.edges)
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

    # tracker += 1.5: increment_value; tracker *= 2: set_value; tracker + 1: a new tracker (value_tracker.py)
    def __iadd__(self, o): return self._call("increment_value", (o,), {})
    def __isub__(self, o): return self._call("increment_value", (-o,), {})
    def __imul__(self, o): return self._call("set_value", (self.get_value() * o,), {})
    def __itruediv__(self, o): return self._call("set_value", (self.get_value() / o,), {})
    def __ifloordiv__(self, o): return self._call("set_value", (self.get_value() // o,), {})
    def __imod__(self, o): return self._call("set_value", (self.get_value() % o,), {})
    def __ipow__(self, o): return self._call("set_value", (self.get_value() ** o,), {})
    def __add__(self, o): return type(self)(self.get_value() + o)
    def __sub__(self, o): return type(self)(self.get_value() - o)
    def __mul__(self, o): return type(self)(self.get_value() * o)
    def __truediv__(self, o): return type(self)(self.get_value() / o)
    def __floordiv__(self, o): return type(self)(self.get_value() // o)
    def __mod__(self, o): return type(self)(self.get_value() % o)
    def __pow__(self, o): return type(self)(self.get_value() ** o)


GROUPS = {"VGroup", "Group", "VDict"}
MOB_CLASSES = {}


def mob_class(name):
    if name not in MOB_CLASSES:
        base = ValueTrackerMob if name in ("ValueTracker", "ComplexValueTracker") else Mob
        MOB_CLASSES[name] = type(name, (base,), {"_manim": name})
    return MOB_CLASSES[name]


# ------------------------------------------------------------------------------------------------ animations
def apply_function(anim, args, kwargs):
    """ApplyFunction(f, m) is Transform(m, f(m.copy())): written that way when f is more than a chain of calls on its argument."""
    f = args[0] if args else kwargs.get("function")
    mob = args[1] if len(args) > 1 else kwargs.get("mobject")
    if not isinstance(mob, Mob) or not inspect.isfunction(f):
        return args, kwargs
    try:
        name = next(iter(inspect.signature(f).parameters))
        if function_text(f).startswith(f"lambda {name}: {name}."):
            return args, kwargs
    except (TypeError, StopIteration):
        pass
    target = f(mob.copy())
    if not isinstance(target, Mob):
        raise TypeError("Functions passed to ApplyFunction must return object of type Mobject")
    anim.__class__ = anim_class("Transform")
    return (mob, target), {k: v for k, v in kwargs.items() if k not in ("function", "mobject")}


class Anim:
    _manim = None
    set_default = classmethod(lambda cls, **kwargs: set_default(cls, kwargs))

    @classmethod
    def _manim_name(cls):
        for c in cls.__mro__:
            if c.__dict__.get("_manim"):
                return c.__dict__["_manim"]
        return "Animation"

    def __new__(cls, mobject=None, *args, use_override=True, **kwargs):
        if isinstance(mobject, Mob) and use_override:  # a method of the mobject's class with @override_animation(this class)
            for c in type(mobject).__mro__:
                for name, f in c.__dict__.items():
                    if getattr(f, "_override_animation", None) is cls and getattr(type(mobject), name) is f:
                        return f(mobject, *args, **kwargs)
        return super().__new__(cls)

    def __init__(self, *args, **kwargs):
        if "_text" in self.__dict__:  # what an override returned is an animation of the same class: ready
            return
        self._baked = False
        kwargs.pop("use_override", None)
        for a in flat(args):
            if isinstance(a, Anim):
                a._bake({})  # (in a group)
        if self._manim_name() == "UpdateFromAlphaFunc":  # a function the engine cannot run: a table (bake_alpha)
            fa = 1 if len(args) > 1 else None
            f = args[1] if fa else kwargs.get("update_function")
            mob = args[0] if args else kwargs.get("mobject")
            baked_f = bake_alpha(mob, f, kwargs.get("run_time", 1.0)) if isinstance(mob, Mob) and callable(f) else None
            if baked_f is not None:
                if fa:
                    args = (args[0], baked_f) + tuple(args[2:])
                else:
                    kwargs = dict(kwargs, update_function=baked_f)
        if self._manim_name() == "ApplyFunction":
            args, kwargs = apply_function(self, args, kwargs)
        self._args = args
        self._kwargs = kwargs
        self._tail = ""
        self._text = f"{self._manim_name()}({(timed_args if self._manim_name() == 'Wait' else args_text)(args, kwargs)})"
        if self._manim_name() == "LaggedStartMap":
            self._mapped(*args, **kwargs)

    # LaggedStartMap(Transform, group, lambda m: (m, Square().move_to(m))): the function is called for every member, as in
    # Manim, and what it made is written out as the LaggedStart it is (LaggedStartMap.__init__)
    def _mapped(self, animation_class=None, mobject=None, arg_creator=None, run_time=2, lag_ratio=0.05, **kwargs):
        if not (isinstance(animation_class, type) and issubclass(animation_class, Anim)) or arg_creator is None:
            return
        out = "".join(f"{animation_class._manim_name()}({args_text(list(arg_creator(m)), kwargs)}), " for m in mobject)
        self._text = f"LaggedStart({out}run_time={timed(run_time)}, lag_ratio={text_of(lag_ratio)})"

    # What Animation.__init__ keeps under the name of its keyword (animation.py:131-165); COMPUTED work their run time out
    ATTRS = {"run_time", "rate_func", "lag_ratio", "remover", "introducer", "reverse_rate_function", "suspend_mobject_updating", "mobject"}
    COMPUTED = {"Write", "Unwrite", "AnimationGroup", "LaggedStart", "LaggedStartMap", "Succession", "AddTextLetterByLetter",
                "RemoveTextLetterByLetter", "TypeWithCursor", "UntypeWithCursor", "AddTextWordByWord", "TransformMatchingShapes",
                "TransformMatchingTex", "Blink", "Circumscribe", "Flash", "Broadcast", "ShowPassingFlashWithThinningStrokeWidth",
                "ChangeSpeed", "Add"}

    def __setattr__(self, name, value):
        object.__setattr__(self, name, value)
        later = ("path_arc", "path_func", "point_color", "stroke_width", "stroke_color")  # (read when it begins)
        if (name not in Anim.ATTRS and name not in later) or name == "mobject" or "_text" not in self.__dict__:
            return
        # an.run_time = 2: written as the method of Animation, the others as the keyword they have in the constructor
        if name in ("run_time", "rate_func"):
            self._tail += f".set_{name}({timed(value) if name == 'run_time' else args_text((value,), {})})"
        else:
            self._kwargs = {k: v for k, v in self._kwargs.items() if k != name}
            self._kwargs[name] = value
        self._text = f"{self._manim_name()}({args_text(self._args, self._kwargs)}){self._tail}"

    def begin(self): pass
    def finish(self): pass
    def clean_up_from_scene(self, scene): pass

    def get_sub_alpha(self, alpha, index, num_submobjects):  # (animation.py:420)
        value = alpha * ((num_submobjects - 1) * self.lag_ratio + 1) - index * self.lag_ratio
        return self.rate_func(1 - value if self.reverse_rate_function else value)

    def _bake(self, play):
        """class Count(Animation): def interpolate_mobject(self, alpha): ... : an animation the script wrote itself. What it
        does at every frame, 60 a second, becomes the table of an UpdateFromAlphaFunc. What begin() / finish() do stands
        before / after the play."""
        f = getattr(type(self), "interpolate", None) or getattr(type(self), "interpolate_mobject", None)
        # interpolate_submobject(self, submobject, start, alpha): called for each member with points (a Transform has a target as well)
        each = None if f or self._manim_name() not in ("Animation", "Create") else getattr(type(self), "interpolate_submobject", None)
        if (f is None and each is None) or self._baked:
            return self._baked
        for k in ("run_time", "rate_func"):
            if k in play:
                self.__dict__[k] = play[k]
        try:
            mob, run_time, ref = self.mobject, self.run_time, self.mobject.__dict__["_text"]
            # what the constructor read from a mobject is a number since then, not what it is at each frame
            for k, v in list(self.__dict__.items()):
                if isinstance(v, Sym) and not v._point_list():
                    try:
                        self.__dict__[k] = np.array([float(ENGINE.value(f"{v._text}[{i}]")) for i in range(3)])
                    except NeedsEngine:
                        self.__dict__[k] = float(ENGINE.value(v._text))
            if "starting_mobject" not in self.__dict__:
                self.starting_mobject = mob.copy()
            self.begin()
            members = []  # for i, s in enumerate(self.mobject): s is mob[i] in a row

            def walk(g, path):
                if g.__dict__.get("_tracked"):
                    for i, x in enumerate(g.__dict__["_members"]):
                        if x.__dict__["_text"].isidentifier():
                            members.append((x.__dict__["_text"], f"{path}[{i}]"))
                        walk(x, f"{path}[{i}]")
            walk(mob, "mob")
            pairs = list(zip(mob.family_members_with_points(), self.starting_mobject.family_members_with_points())) if each else []
            count = max(2, min(int(round(float(run_time) * 60)) + 1, 2000))
            keys, rows = [], []
            for k in range(count):
                calls = []
                saved = (SCOPE.recording, SCOPE.symbolic, OUT.depth)
                SCOPE.recording, SCOPE.symbolic = calls, False
                OUT.depth += 1
                try:
                    if f:
                        f(self, k / (count - 1))
                    for i, (sub, start) in enumerate(pairs):
                        each(self, sub, start, self.get_sub_alpha(k / (count - 1), i, len(pairs)))
                finally:
                    SCOPE.recording, SCOPE.symbolic, OUT.depth = saved
                for name, path in members:
                    calls = [replace_name(c, name, path) if name in c else c for c in calls]
                items = [replace_name(c, ref, "mob") for c in calls if "(" in c]
                keys.append(k / (count - 1))
                rows.append("(" + ", ".join(items) + ")" if items else "None")
            h = hashlib.sha1(("\n".join(rows) + repr(keys)).encode("utf-8")).hexdigest()[:20]
            BAKED[h] = {"keys": keys, "rows": rows}
            kw = {"rate_func": Named("linear"), "run_time": run_time}
            kw.update((n, getattr(self, n)) for n in ("remover", "introducer", "suspend_mobject_updating"))
            self._text = f"UpdateFromAlphaFunc({args_text((mob, Named(f'''lambda m, a: (baked('{h}', a))''')), kw)})"
            self._baked = True
        except Exception as e:
            note(f"what the animation {type(self).__name__} does as it runs could not be worked out beforehand "
                 f"({type(e).__name__}: {str(e)[:160]})")
        return self._baked

    def _value(self, name):
        if name in self._kwargs:
            return self._kwargs[name]
        if name == "mobject":
            for m in self._args:
                if isinstance(m, Mob):
                    return m
        todo = [] if self._manim_name() in Anim.COMPUTED or name == "mobject" else [self._manim_name()]
        for i, cls in enumerate(todo):
            api = API["animations"].get(cls)
            if api is None:
                continue
            for at, p in enumerate(api["params"]):
                if p["name"] == name and not p["required"]:
                    if i == 0 and at < len(self._args):
                        return self._args[at]
                    if "default" in p:
                        return p["default"]
                    if p.get("default_repr", "").startswith("<function "):
                        return Named(p["default_repr"][10:-1])
            todo.extend(b for b in api["bases"] if b not in todo)  # (the loop goes on with them)
        raise AttributeError(f"the {name} of {self._manim_name()}")

    def __getattr__(self, name):
        if name.startswith("_"):
            raise AttributeError(name)
        if name in Anim.ATTRS:
            return self._value(name)
        if name in ("get_run_time", "get_rate_func", "is_remover", "is_introducer"):
            return lambda: getattr(self, name[4:] if name.startswith("get_") else name[3:])
        if name in ("set_run_time", "set_rate_func"):
            def setter(*a, **k):
                setattr(self, name[4:], a[0] if a else k[name[4:]])
                return self
            return setter

        def method(*a, **k):
            self._text += f".{name}({(timed_args if name == 'set_run_time' else args_text)(a, k)})"
            return self
        return method


ANIM_CLASSES = {}


def anim_class(name):
    if name not in ANIM_CLASSES:
        ANIM_CLASSES[name] = type(name, (Anim,), {"_manim": name})
    return ANIM_CLASSES[name]


BUILDERS = []


def with_groups(name):
    """A mobject, what is in it and the groups it is in, as the lines written so far make them."""
    names = [name]
    defs = [l.split(" = ", 1) for l in OUT.lines if " = VGroup(" in l or " = Group(" in l]
    for g, text in reversed(defs):
        if g in names:
            names += re.findall(r"(?<!\w)[A-Za-z_]\w*", text.split("(", 1)[1])
    for g, text in defs:
        if any(re.search(r"(?<![\w.])" + re.escape(n) + r"(?!\w)", text) for n in names):
            names.append(g)
    return names


# a = d.animate.shift(UP); d.shift(RIGHT); self.play(a): the target was made (and shifted) where .animate stands
# (_AnimationBuilder.__init__), so it is written there when something happened to the mobject since
def early_targets(items, line):
    for b in items:
        if isinstance(b, Anim):
            line = early_targets(flat(b._args), line)
        if not isinstance(b, AnimBuilder) or not b._calls or b._owner is None:
            continue
        d = b._owner.__dict__
        me = d["_text"]
        if d.get("_inline") or "ValueTracker" in b._owner._manim_name() or b._text not in line:
            continue
        names = with_groups(re.split(r"[.\[]", me)[0])
        whole = re.compile(r"(?<![\w.])(?:" + "|".join(map(re.escape, names)) + r")(?!\w)")
        if not any((not l.startswith("self.") or l.startswith("self.play(")) and whole.search(l) for l in OUT.lines[b._born:]):
            continue
        line = line.replace(b._text, f"MoveToTarget({me}{', ' if b._options else ''}{b._options})", 1)
        made, at = [f"{me}.generate_target()"] + [f"{me}.target.{c}" for c in b._calls], b._born
        OUT.lines[at:at] = made
        NUMERIC[:] = [(m, f, n + len(made) if n >= at else n) for m, f, n in NUMERIC]
        for o in BUILDERS:
            if o._born >= at:
                o._born += len(made)
    return line


class AnimBuilder:
    """`m.animate.shift(UP).scale(2)`"""

    def __init__(self, text, owner=None):
        self._text = text
        self._targets = []
        self._options = ""
        self._given = {}
        self._calls = []
        self._born = len(OUT.lines)
        self._owner = owner  # the mobject (for the scene's list of what is on screen)
        BUILDERS.append(self)

    def __call__(self, **kwargs):
        self._options = args_text((), kwargs)
        self._given = kwargs
        self._text += f"({self._options})"
        return self

    def __getattr__(self, name):
        if name.startswith("_"):
            raise AttributeError(name)

        own = getattr(type(self._owner), name, None) if self._owner is not None else None
        if getattr(own, "_override_animate", None) is not None:  # @override_animate(grow): that method makes the animation
            if self._calls:
                raise NotImplementedError("Method chaining is currently not supported for overridden animations")
            return lambda *a, **k: own._override_animate(self._owner, *a, anim_args=self._given, **k)

        def method(*a, **k):
            if self._owner is not None and "_graph" in self._owner.__dict__ and name in GRAPH_EDITS:
                a, k, _ = edit_graph(self._owner, name, a, k)
            self._calls.append(f"{name}({args_text(a, k)})")
            self._text += "." + self._calls[-1]
            self._targets.append((name, a))
            return self
        return method


# ------------------------------------------------------------------------------------------------ updaters
class Scope:
    recording = None   # the calls made while an updater is being read
    symbolic = False   # a ValueTracker gives its expression, not its number
    param = None       # the mobject an updater that is being read was called with
    copies = 0         # its copies that were not given back with become() yet
    read = set()       # the trackers whose number was read


SCOPE = Scope()


def read_updater(f, param="mob"):
    """Calls an updater once with stand-ins and returns it as a lambda, or raises when it computes with real numbers."""
    takes_dt = globals()["takes_dt"](f)
    me = Mob.__new__(MOB_CLASSES["VMobject"])
    me.__dict__.update(_members=[], _kwargs={}, _updaters=[], _text=param, _inline=False)
    saved = (SCOPE.recording, SCOPE.symbolic, OUT.depth)
    kept = (SCOPE.param, SCOPE.copies)
    SCOPE.recording, SCOPE.symbolic = [], True
    SCOPE.param, SCOPE.copies = me, 0
    OUT.depth += 1  # (a mobject made in it is made at every frame: its text, not a name)
    try:
        f(*([me, Sym("dt", True)] if takes_dt else [me]))
        calls = SCOPE.recording
        if SCOPE.copies:
            raise TypeError("a copy of the mobject that is not given back")
    finally:
        SCOPE.recording, SCOPE.symbolic, OUT.depth = saved
        SCOPE.param, SCOPE.copies = kept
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
    ps = inspect.signature(f).parameters
    return "dt" in ps or len([p for p in ps.values() if p.default is inspect.Parameter.empty]) >= 2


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


def keep_function(f, state_only):
    """An updater with dt that keeps something from frame to frame (`nonlocal t; t += dt`, `m.velocity = ...`,
    `self.t += dt`) cannot be one expression: the function itself is written, with the values it takes from around it in
    place and what it changes as variables of the flattened script. Its name there, or None: not one of these.
    `state_only`: None as well when it changes nothing but the mobject."""
    if id(f) in KEPT:
        return KEPT[id(f)][0]
    if not isinstance(f, types.FunctionType) or f.__name__ == "<lambda>" or f.__defaults__ or f.__kwdefaults__ or SCOPE.recording is not None:
        return None
    try:
        fn = ast.parse(textwrap.dedent(inspect.getsource(f))).body[0]
    except (OSError, TypeError, SyntaxError):
        return None
    if not isinstance(fn, ast.FunctionDef) or fn.decorator_list or fn.args.vararg or fn.args.kwarg or fn.args.kwonlyargs:
        return None
    if isinstance(fn.body[0], ast.Expr) and isinstance(fn.body[0].value, ast.Constant) and len(fn.body) > 1:
        fn.body = fn.body[1:]  # the docstring
    declared, own, changed, state = set(), {a.arg for a in fn.args.args}, set(), False
    for n in ast.walk(fn):
        if isinstance(n, ast.stmt) and not isinstance(n, (ast.FunctionDef, ast.Assign, ast.AugAssign, ast.If, ast.For, ast.Expr, ast.Return, ast.Pass, ast.Nonlocal, ast.Global)) \
                or isinstance(n, ast.FunctionDef) and n is not fn or isinstance(n, ast.For) and n.orelse or isinstance(n, (ast.JoinedStr, ast.Lambda)):
            return None
        if isinstance(n, (ast.Nonlocal, ast.Global)):
            declared.update(n.names)
        elif isinstance(n, ast.Name) and isinstance(n.ctx, ast.Store):
            own.add(n.id)
        elif isinstance(n, (ast.Attribute, ast.Subscript)) and isinstance(n.ctx, ast.Store):
            state = True
            if isinstance(n, ast.Attribute) and isinstance(n.value, ast.Name):
                changed.add((n.value.id, n.attr))
    if state_only and not state and not declared:
        return None
    own -= declared
    cells = dict(zip(f.__code__.co_freevars, f.__closure__ or ()))
    made, lines = {}, []

    def written(v):
        if isinstance(v, np.ndarray):
            return "np.array(" + text_of(v) + ")"
        if not isinstance(v, (Mob, Sym, Color, Named, bool, int, float, str, np.integer, np.floating, list, tuple)):
            raise TypeError("not a value")
        t = text_of(v)
        return t if re.fullmatch(r"[\w.]+", t) else "(" + t + ")"

    def variable(key, name, v, read):  # what the function changes: one variable for every function that changes it
        if key not in KEPT_STATE and key not in made:
            text = state_text(v)
            made[key] = name if name.startswith("self.") else free_name(name)
            lines.append([read, made[key], text])
        return made.get(key) or KEPT_STATE[key]

    class Values(ast.NodeTransformer):
        def value(self, name):
            if name in cells:
                return cells[name].cell_contents
            return f.__globals__[name]

        def state(self, name):
            return variable(id(cells[name]) if name in cells else name, name, self.value(name), lambda: self.value(name))

        def visit_Name(self, node):
            name = node.id
            if name in own:
                return node
            if name in declared:
                return ast.Name(self.state(name), node.ctx)
            if name not in cells and name not in f.__globals__:
                return node  # one of Python's own
            v = self.value(name)
            if isinstance(v, types.ModuleType) or name not in cells and sys.modules["manim"].__dict__.get(name) is v:
                return node
            key = id(cells[name]) if name in cells else name
            return ast.Name(KEPT_STATE[key] if key in KEPT_STATE else written(v), node.ctx)

        def visit_Attribute(self, node):
            if isinstance(node.value, ast.Name) and node.value.id not in own and node.value.id not in declared:
                scene = self.value(node.value.id) if node.value.id in cells or node.value.id in f.__globals__ else None
                if isinstance(scene, SceneBase):
                    v = scene.__dict__[node.attr]
                    key = "self." + node.attr
                    if (node.value.id, node.attr) in changed or key in KEPT_STATE:
                        return ast.Name(variable(key, key, v, lambda: scene.__dict__[node.attr]), node.ctx)
                    return ast.Name(written(v), node.ctx)
            return self.generic_visit(node)

        def visit_Nonlocal(self, node):
            return ast.Nonlocal([self.state(n) for n in node.names])
        visit_Global = visit_Nonlocal

    try:
        fn.body = [Values().visit(s) for s in fn.body]
    except (KeyError, ValueError, TypeError):
        return None
    KEPT_STATE.update(made)
    name = free_name(f.__name__)
    KEPT[id(f)] = (name, f)
    for s in lines:
        OUT.emit(f"{s[1]} = {s[2]}")
        STATES.append(s)
    fn.name = name
    OUT.emit(ast.unparse(fn).replace("\n", "\n        "))
    return name


def state_text(v):
    if isinstance(v, bool) or not isinstance(v, (int, float, np.integer, np.floating, np.ndarray)):
        raise TypeError("not a number")
    return "np.array(" + text_of(v) + ")" if isinstance(v, np.ndarray) else text_of(v)


def write_states():
    """Before the scene goes on: what the script has set anew since."""
    for s in STATES:
        try:
            text = state_text(s[0]())
        except (TypeError, ValueError):
            continue
        if text != s[2]:
            s[2] = text
            OUT.emit(f"{s[1]} = {text}")


def free_name(name):
    taken = {n for n, _ in KEPT.values()} | set(KEPT_STATE.values())
    k, out = 1, name
    while out in taken:
        k += 1
        out = f"{name}_{k}"
    return out


KEPT = {}        # id of a function -> (its name in the flattened script, the function): the updaters written as they are
KEPT_STATE = {}  # what they change -> its name in the flattened script
STATES = []      # [function that reads it, its name there, what the script last set it to]


def add_updater(mob, update_function, *args, **kwargs):
    f = update_function
    more = "".join(f", {k}={text_of(v)}" for k, v in [*zip(("index", "call_updater"), args), *kwargs.items()])
    ref = mob.__dict__["_text"]
    mob.__dict__["_updaters"].append(f)
    if takes_dt(f):
        name = keep_function(f, True)
        if name:
            OUT.emit(f"{ref}.add_updater({name})")
            return mob
    try:
        text = read_updater(f)
    except Exception as e:  # it computes: NumPy on a tracker's number, an index, an `if`
        name = keep_function(f, False) if takes_dt(f) else None
        if name:
            OUT.emit(f"{ref}.add_updater({name})")
            return mob
        NUMERIC.append((mob, f, len(OUT.lines)))
        OUT.emit(f"# numeric updater {len(NUMERIC) - 1} of {ref}")
        return mob
    OUT.emit(f"{ref}.add_updater({text}{more})")
    return mob


NUMERIC = []  # (mobject, function, line of the placeholder): updaters that must be run in Python
BAKED = {}    # id -> {"keys": [...], "rows": [...]}: what those updaters do, for every value of their tracker


def bake_alpha(mob, f, run_time):
    """An UpdateFromAlphaFunc whose function the engine cannot run is run here instead, for alpha at every frame (60 a
    second), and kept as a table: `lambda m, a: (baked(id, a))`, a row of statements per alpha. Two cases:
    - a flip-book of pictures, `lambda m, a: m.show(a * 59)` where the script's own class swaps `pixel_array`: each
      picture becomes a PNG (image_file) and its row puts it in place, `mob.become(ImageMobject(...), stretch=True,
      match_center=True)` (the size and place the object has), besides what else the function did;
    - a function that is not one plain lambda, such as one that calls another function of the script
      (`lambda m, a: set_lam(m, 1 - a)` with `def set_lam(group, lam): group.become(cache[i])`): its row is what it did,
      `mob.become(vgroup_57)`.
    None when neither applies: the function is written as it is."""
    try:
        image = mob._manim_name() == "ImageMobject"
        try:
            CALLS_ONLY[0] = True
            plain = "(lambda" not in function_text(f)  # (another function of the script, written in place: not readable)
        except TypeError:
            plain = False
        finally:
            CALLS_ONLY[0] = False
        if not image and plain:
            return None
        before = mob.__dict__.get("pixel_array")
        count = max(2, min(int(round(float(run_time) * 60)) + 1, 2000))
        ref = mob.__dict__["_text"]
        me = re.compile(r"(?<![\w.])" + re.escape(ref) + r"(?![\w])")
        keys, rows, files, changed = [], [], {}, False
        for k in range(count):
            alpha = k / (count - 1)
            calls = []
            saved = (SCOPE.recording, SCOPE.symbolic, OUT.depth)
            SCOPE.recording, SCOPE.symbolic = calls, False
            OUT.depth += 1
            try:
                f(mob, alpha)
            finally:
                SCOPE.recording, SCOPE.symbolic, OUT.depth = saved
            items = [me.sub("mob", c) for c in calls if "(" in c]
            pixels = mob.__dict__.get("pixel_array")
            if image and isinstance(pixels, np.ndarray) and (pixels is not before or changed):
                changed = True
                if id(pixels) not in files:  # (the script keeps the arrays it read: the same one is not written twice)
                    files[id(pixels)] = (pixels, image_file(pixels))
                path = files[id(pixels)][1]
                if path is None:
                    return None
                items.append(f"mob.become(ImageMobject({json.dumps(path)}), stretch=True, match_center=True)")
            keys.append(alpha)
            rows.append("(" + ", ".join(items) + ")" if items else "None")
        if image and not changed and plain:
            return None
        h = hashlib.sha1(("\n".join(rows) + repr(keys)).encode("utf-8")).hexdigest()[:20]
        BAKED[h] = {"keys": keys, "rows": rows}
        return Named(f"lambda m, a: (baked('{h}', a))")  # (in brackets: the engine reads it as statements)
    except Exception as e:
        note(f"what the update function of {mob.__dict__.get('_text')} does as the animation runs could not be worked "
             f"out beforehand ({type(e).__name__}: {str(e)[:160]})")
        return None


def replace_name(text, name, new):
    """`name` where it is a whole name (not a part of another one, not an attribute) becomes `new`. As
    re.sub(r"(?<![\\w.])name(?![\\w])", new, text), without trying the pattern at each of the many characters."""
    whole = re.compile(r"(?<![\w.])" + re.escape(name) + r"(?![\w])")
    out, done, at = [], 0, text.find(name)
    while at >= 0:
        if whole.match(text, at):
            out += [text[done:at], new]
            done = at + len(name)
            at = text.find(name, done)
        else:
            at = text.find(name, at + 1)
    return "".join(out) + text[done:]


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
            try:
                for v in keys:
                    tracker.__dict__["_value"] = v
                    calls = []
                    run_updater(mob, f, calls)
                    rows.append("(" + ", ".join(replace_name(c, ref, "mob") for c in calls if "(" in c) + ")" if calls else "None")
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


def updater_helper(name):
    """always_shift(mob, RIGHT), cycle_animation(Rotate(mob)), ...: written as they are; they return the mobject."""
    def helper(*args, **kwargs):
        first = args[0] if args else kwargs.get("animation", kwargs.get("mobject"))
        mob = first
        if isinstance(first, Anim):
            mob = next((a for a in first._args[:2] if isinstance(a, Mob)), first._kwargs.get("mobject"))  # Homotopy(function, mobject)
            if first._manim_name() == "ApplyMethod" and isinstance(mob, Part):  # ApplyMethod(m.shift, UP)
                mob = mob.__dict__["_owner"]
        if not isinstance(mob, Mob) or isinstance(first, Anim) != name.endswith(("updater", "animation")):
            raise TypeError(f"{name}() of {type(first).__name__}")
        OUT.emit(f"{name}({args_text(args, kwargs)})")
        return mob
    return helper


# ------------------------------------------------------------------------------------------------ the scene
def family_of(mobs):
    out, todo = [], [m for m in mobs if isinstance(m, Mob)]
    while todo:
        m = todo.pop()
        out.append(m)
        todo += [x for x in m.__dict__.get("_members", []) if isinstance(x, Mob)]
    return out


# The empty mobject of a Wait and the Group of an AnimationGroup stay in Scene.mobjects (one FadeOut each for a script that goes
# through the list). They get a name when the script reads the list.
def stand_in(cls, members=()):
    new = Mob.__new__(mob_class(cls))
    new.__dict__.update(_members=list(members), _kwargs={}, _updaters=[], _inline=False, _text="")
    return new


def name_stand_ins(mobs):
    for m in mobs:
        if not isinstance(m, Mob) or m.__dict__["_text"]:
            continue
        name_stand_ins(m.__dict__["_members"])
        m.__dict__["_text"] = OUT.name(m._manim_name())
        OUT.emit(f"{m.__dict__['_text']} = {m._manim_name()}({args_text(m.__dict__['_members'], {})})")


def name_shown(mobs):
    """self.mobjects is read: a Group that is now a mobject of the script takes the place of the one the scene has."""
    first = next((k for k, m in enumerate(mobs) if not m.__dict__["_text"] and m.__dict__["_members"]), len(mobs))
    name_stand_ins(mobs)
    again = [m for m in mobs[first:] if m.__dict__.get("_members") or m._manim_name() not in ("Mobject", "Group")]
    if again:
        OUT.emit(f"self.add({args_text(again, {})})")


INTRODUCERS = {"Create", "DrawBorderThenFill", "Write", "ShowIncreasingSubsets", "ShowSubmobjectsOneByOne", "AddTextLetterByLetter",
               "AddTextWordByWord", "SpiralIn", "TypeWithCursor", "FadeIn", "GrowFromPoint", "GrowFromCenter", "GrowFromEdge",
               "GrowArrow", "SpinInFromNothing", "ShowPassingFlash", "Add"}


def introduces_name(cls):
    return isinstance(cls, type) and issubclass(cls, Anim) and cls._manim_name() in INTRODUCERS


def introduces(a):
    if not isinstance(a, Anim):
        return False
    if "introducer" in a._kwargs:
        return bool(a._kwargs["introducer"])
    return a._manim_name() in INTRODUCERS and not (a._manim_name() == "Write" and a._kwargs.get("reverse"))


def animated(a):
    """Animation.mobject, as far as the script gives it (None: something the animation made and takes away again)."""
    if isinstance(a, AnimBuilder):
        return a._owner
    if not isinstance(a, Anim):
        return None
    name = a._manim_name()
    if name == "Wait":
        return stand_in("Mobject")
    fades = a._kwargs.get("fade_in") or a._kwargs.get("fade_out")
    if (name == "Circumscribe" and not fades) or name == "ShowPassingFlashWithThinningStrokeWidth":
        return stand_in("Group")
    if name in ("Broadcast", "FocusOn", "Flash", "Circumscribe"):
        return None
    if name in SceneBase.GROUPS:
        if a._kwargs.get("group") is not None:
            return a._kwargs["group"]
        every = [m for m in (animated(c) for c in flat(a._args) if not introduces(c)) if m is not None]
        return stand_in("Group", [m for k, m in enumerate(every) if not any(m is x for x in every[k + 1:])])
    if name == "LaggedStartMap":
        cls, m = (list(a._args) + [None, None])[:2]
        m = a._kwargs.get("mobject", m)
        if not isinstance(m, Mob):
            return None
        return stand_in("Group", [] if introduces_name(a._kwargs.get("animation_class", cls)) else m.__dict__["_members"])
    mobs = [m for m in flat(a._args) if isinstance(m, Mob)]
    if isinstance(a._kwargs.get("mobject"), Mob):
        mobs.insert(0, a._kwargs["mobject"])
    if not mobs:
        return None
    if name == "TransformFromCopy" and len(mobs) > 1:
        return mobs[1]
    several = name in ("FadeIn", "FadeOut", "Add", "Swap", "CyclicReplace") and len(mobs) > 1
    return stand_in("Group", mobs) if several or name == "Blink" else mobs[0]


SCENE_INIT = {"args": ""}  # ZoomedScene.__init__(self, ...): the keywords, which go with the scene


class SceneBase:
    _manim = "Scene"

    def __init__(self, *a, **k):
        self.__dict__["camera"] = Mob.__new__(MOB_CLASSES["VMobject"])
        self.camera.__dict__.update(_members=[], _kwargs={}, _updaters=[], _inline=False, _text="self.camera")
        self.__dict__["_shown"] = []
        self.__dict__["renderer"] = Mob.__new__(MOB_CLASSES["VMobject"])
        self.renderer.__dict__.update(_members=[], _kwargs={}, _updaters=[], _inline=False, _text="self.renderer", camera=self.camera)
        self.__dict__["time"] = 0.0

        def part(text):
            m = Mob.__new__(MOB_CLASSES["VMobject"])
            m.__dict__.update(_members=[], _kwargs={}, _updaters=[], _inline=False, _text=text)
            return m
        if type(self)._manim_base() in ("MovingCameraScene", "ZoomedScene"):  # one object, however often it is asked for
            self.camera.__dict__["frame"] = part("self.camera.frame")
        if type(self)._manim_base() == "ZoomedScene":
            self.__dict__["zoomed_camera"] = part("self.zoomed_camera")
            self.zoomed_camera.__dict__["frame"] = part("self.zoomed_camera.frame")
            self.__dict__["zoomed_display"] = part("self.zoomed_display")
            self.__dict__.update(zoom_factor=0.15, image_frame_stroke_width=3, zoomed_display_height=3, zoomed_display_width=3)
            self.__dict__.update(k)
            SCENE_INIT["args"] = args_text((), k)

    @classmethod
    def _manim_base(cls):
        return next((c.__dict__["_manim"] for c in cls.__mro__ if c.__dict__.get("_manim")), "Scene")

    # self.mobjects as Manim keeps it (scene.py): what is on the screen, at the top level, in the order it was added. A
    # script reads it to clear the screen: `self.play(*[FadeOut(m) for m in self.mobjects])`.
    @property
    def mobjects(self):
        self._list_changed()
        name_shown(self._shown)
        self.__dict__["_read"] = (self._shown, list(self._shown))
        return self._shown

    # self.mobjects.remove(m), .reverse(), ...: what the script did to the list it read is what the scene has from here on
    def _list_changed(self):
        now, before = self.__dict__.pop("_read", (None, None))
        if now is None or now is not self._shown or (len(now) == len(before) and all(a is b for a, b in zip(now, before))):
            return
        OUT.emit("self.clear()")
        if now:
            OUT.emit(f"self.add({args_text(now, {})})")

    @mobjects.setter
    def mobjects(self, value):  # the script gives the scene another list
        self.__dict__["_shown"] = list(value)
        if CONFIG.__dict__["_in_scene"]:
            OUT.emit("self.clear()")
            if value:
                OUT.emit(f"self.add({args_text(self._shown, {})})")

    def _on_screen(self, m):
        return any(m is x for x in family_of(self._shown))

    # Scene.restructure_mobjects: a group that holds one of them is taken apart. The list is a new one (a loop over the old one goes on)
    def _drop(self, *mobs):
        gone = {id(x) for x in family_of(mobs)}
        kept = []

        def keep(items):
            for m in items:
                if id(m) in gone:
                    continue
                if any(id(x) in gone for x in family_of([m])):
                    keep(m.__dict__["_members"])
                else:
                    kept.append(m)
        keep(self._shown)
        self.__dict__["_shown"] = kept

    def _take(self, *mobs):  # Scene.remove: from the foreground too (a list only LinearTransformationScene has here)
        self._drop(*mobs)
        if "_from_play" in self.__dict__:
            front = self.__dict__["foreground_mobjects"]
            front[:] = [x for x in front if not any(x is m for m in mobs)]

    def _put(self, *mobs, front=False):
        mobs = [m for m in mobs if isinstance(m, Mob)]
        if "_from_play" in self.__dict__ and not front:  # Scene.add: what is in the foreground is added again on top
            mobs += [f for f in self.__dict__["foreground_mobjects"] if not any(f is m for m in mobs)]
            self._shown[:] = self._without(self._shown, mobs)
        self._drop(*mobs)  # (Scene.add: removed first, so that it is added on top)
        self.__dict__["_shown"] = (mobs + self._shown) if front else (self._shown + mobs)

    # Scene.play: add_mobjects_from_animations for all of them, then _setup_scene of each (introducers); at the end
    # clean_up_from_scene: a remover takes its mobject away and a replacing transform puts the target in its place.
    REMOVERS = {"FadeOut", "Uncreate", "Unwrite", "RemoveTextLetterByLetter", "UntypeWithCursor", "ShowPassingFlash",
                "ShowPassingFlashWithThinningStrokeWidth", "Broadcast"}
    REPLACERS = {"ReplacementTransform", "FadeTransform", "FadeTransformPieces", "TransformMatchingShapes", "TransformMatchingTex"}
    GROUPS = {"AnimationGroup", "LaggedStart", "Succession"}

    def _introduce(self, a):
        if not isinstance(a, Anim):
            return
        name = a._manim_name()
        if name in self.GROUPS and not introduces(a):
            for c in flat(a._args):
                self._introduce(c)
            return
        if name == "LaggedStartMap":
            cls, m = (list(a._args) + [None, None])[:2]
            m = a._kwargs.get("mobject", m)
            if isinstance(m, Mob) and introduces_name(a._kwargs.get("animation_class", cls)):
                for x in m.__dict__.get("_members") or [m]:
                    if not self._on_screen(x):
                        self._put(x)
            return
        if introduces(a):
            m = animated(a)
            if m is not None and not self._on_screen(m):
                self._put(m)

    def _played(self, items, end, remover=False):
        if not end:
            for a in items:
                if not introduces(a):
                    m = animated(a)
                    if m is not None and not self._on_screen(m):
                        self._put(m)
            for a in items:
                self._introduce(a)
            return
        for a in items:
            if not isinstance(a, Anim):
                continue
            name, kw = a._manim_name(), a._kwargs
            removes = remover or kw.get("remover")
            if name in self.GROUPS:
                self._played(flat(a._args), end, removes)
                continue
            args = list(a._args)
            if name == "LaggedStartMap" and len(args) >= 2:  # LaggedStartMap(FadeOut, group): the class, then the mobject
                cls = args[0]
                name = cls._manim_name() if isinstance(cls, type) and issubclass(cls, Anim) else name
                args = args[1:]
            mobs = [m for m in flat(args) if isinstance(m, Mob)]
            if not mobs:
                continue
            replaces = name in self.REPLACERS or kw.get("replace_mobject_with_target_in_scene")
            if replaces and len(mobs) >= 2:
                at = [i for i, x in enumerate(self._shown) if x is mobs[0]]
                if at and "Fade" not in name and "Matching" not in name and not self._on_screen(mobs[1]):  # Scene.replace: in its place
                    self._shown[at[0]] = mobs[1]
                else:
                    self._drop(mobs[0])
                    self._put(mobs[1])
            elif name in self.REMOVERS or removes:
                self._take(*mobs)

    # Scene.moving_mobjects, which LinearTransformationScene uses as a list of its own (see moved() in py_run.cpp)
    def _moved(self, items):
        if "_from_play" not in self.__dict__:
            return
        anim, front = [], list(self.__dict__.get("foreground_mobjects", []))

        def collect(v):
            for a in v:
                if isinstance(a, Mob):
                    anim.append(a)
                elif isinstance(a, AnimBuilder):
                    anim.append(a._owner)
                elif isinstance(a, Anim):
                    args = flat(a._args)
                    collect(args[:1] if "Transform" in a._manim_name() else args)

        collect(items)

        def moves(x):
            return any(a is x for a in anim + front) or bool(x.__dict__.get("_updaters")) or any(moves(s) for s in x.__dict__.get("_members", []) if isinstance(s, Mob))

        k = next((k for k, x in enumerate(self._shown) if moves(x)), len(self._shown))
        self.__dict__["_any_play"] = True  # (a wait leaves its own empty mobject on the list)
        self.__dict__["_from_play"] = list(self._shown[k:])
        self.__dict__["moving_mobjects"] = list(self._shown[k:])

    @staticmethod
    def _without(mobjects, out):  # restructure_mobjects: a group one of them is in goes, its other members stay
        def has(x):
            return any(a is x for a in out) or any(has(s) for s in x.__dict__.get("_members", []) if isinstance(s, Mob))

        def keep(x):
            if any(a is x for a in out):
                return []
            return [x] if not has(x) else [y for s in x.__dict__["_members"] for y in keep(s)]

        return [y for x in mobjects for y in keep(x)]

    def _also_moving(self, added):  # Scene.add
        if "_from_play" not in self.__dict__ or not (self.__dict__.get("moving_mobjects") or self.__dict__.get("_any_play")):
            return
        every = list(added) + list(self.__dict__.get("foreground_mobjects", []))

        for name in ("moving_mobjects", "_from_play"):
            self.__dict__[name][:] = self._without(self.__dict__[name], every)
        m = self.__dict__["moving_mobjects"]
        for a in every:
            m[:] = [x for x in m if x is not a] + [a]

    def play(self, *anims, **kwargs):
        self._list_changed()
        items = flat(anims)
        write_states()
        own = [a for a in items if isinstance(a, Anim) and a._bake(kwargs)]  # their run_time and rate_func are in their table
        shared = dict(kwargs)
        if own and "rate_func" in shared:
            rate = shared.pop("rate_func")
            for a in items:
                if isinstance(a, Anim) and not a._baked:
                    a.rate_func = rate
                elif isinstance(a, AnimBuilder):
                    head = a._owner.__dict__["_text"] + ".animate"
                    if a._text.startswith(head + "."):
                        a._text = f"{head}(rate_func={text_of(rate)}){a._text[len(head):]}"
        line = f"self.play({args_text(items, shared)})"
        OUT.emit(line if own else early_targets(items, line))
        for a in own:
            a.finish()
        for a in items:
            if isinstance(a, Anim):
                a.__dict__.update(kwargs)  # (setattr on each animation)
        self._played(items, False)
        self._moved(items)
        self._played(items, True)
        for a in items:
            if isinstance(a, AnimBuilder):  # a tracker that was animated has its new number afterwards
                for owner in TRACKERS:
                    if a._text.startswith(owner.__dict__["_text"] + ".animate"):
                        for name, args in a._targets:
                            if name == "set_value" and args:
                                owner.__dict__["_value"] = args[0]
                            if name == "increment_value" and args:
                                owner.__dict__["_value"] += args[0]

    def wait(self, *a, **k):
        self._list_changed()
        write_states()
        OUT.emit(f"self.wait({timed_args(a, k)})")
        self._put(stand_in("Mobject"))
        self._moved([])

    def pause(self, *a, **k):
        self._list_changed()
        write_states()
        OUT.emit(f"self.pause({timed_args(a, k)})")
        self._put(stand_in("Mobject"))
        self._moved([])

    def setup(self): pass
    def tear_down(self): pass

    def __getattr__(self, name):
        if name.startswith("__"):
            raise AttributeError(name)
        self._list_changed()
        if type(self)._manim_base() == "ZoomedScene":
            if name in ("get_zoom_factor", "get_zoom_in_animation", "get_zoomed_display_pop_out_animation"):
                return lambda *a, **k: Sym(f"self.{name}({args_text(a, k)})", True)
            if name == "activate_zooming":
                def activate(*a, **k):
                    OUT.emit(f"self.{name}({args_text(a, k)})")
                    self._put(self.zoomed_camera.frame, self.zoomed_display)
                return activate

        def method(*a, **k):
            OUT.emit(f"self.{name}({args_text(flat(a) if name in ('add', 'remove', 'bring_to_front', 'bring_to_back', 'add_foreground_mobjects') else a, k)})")
            if name == "add_foreground_mobjects" and "_from_play" in self.__dict__:
                front = self.__dict__["foreground_mobjects"]
                front[:] = [x for x in front if not any(x is y for y in flat(a))] + flat(a)
            if name in ("add", "add_foreground_mobjects", "add_fixed_in_frame_mobjects", "add_fixed_orientation_mobjects", "bring_to_front"):
                self._also_moving(flat(a))
                self._put(*flat(a))  # (ThreeDScene's add_fixed_* add them to the scene too)
            elif name == "bring_to_back":
                self._put(*flat(a), front=True)
            elif name in ("remove", "remove_foreground_mobjects"):
                self._take(*flat(a))
            elif name == "clear":
                self.__dict__["_shown"] = []
            elif name == "wait_until":
                self._put(stand_in("Mobject"))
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
        v = self.__dict__["_values"]  # utils.py: frame_y_radius * UP, ...
        v.update(top=np.array([0., v["frame_y_radius"], 0]), bottom=np.array([0., -v["frame_y_radius"], 0]),
                 left_side=np.array([-v["frame_x_radius"], 0., 0]), right_side=np.array([v["frame_x_radius"], 0., 0]))
        self.__dict__["_lines"] = []
        self.__dict__["_in_scene"] = False  # setup() / construct() of the scene is running

    def __getattr__(self, name):
        v = self._values
        if name in ("frame_x_radius", "frame_y_radius"):
            return v["frame_width" if name == "frame_x_radius" else "frame_height"] / 2
        if name == "aspect_ratio":
            return v["pixel_width"] / v["pixel_height"]
        if name == "frame_size":
            return v["pixel_width"], v["pixel_height"]
        if name in ("top", "bottom", "left_side", "right_side"):
            x, y = {"top": (0.0, 1), "bottom": (0.0, -1), "left_side": (-1, 0.0), "right_side": (1, 0.0)}[name]
            return np.array([x * v["frame_width"] / 2, y * v["frame_height"] / 2, 0.0])
        if name in self._values:
            return self._values[name]
        raise AttributeError(name)

    def __setattr__(self, name, value):
        if name in ("frame_x_radius", "frame_y_radius"):
            name, value = "frame_width" if name == "frame_x_radius" else "frame_height", 2 * value
        self._values[name] = value
        if self._in_scene and name != "background_color":
            note(f"config.{name} is set inside construct(): the camera is made before that, and what is built after it keeps the old value here")
            return
        try:
            if self._in_scene and name == "background_color":  # the camera has its colour already; stays where it is
                OUT.emit(f"config.{name} = {text_of(value)}")
                return
            self._lines.append(f"config.{name} = {text_of(value)}")
        except TypeError:
            pass

    def update(self, values):
        for name, value in dict(values).items():
            setattr(self, name, value)

    __getitem__ = __getattr__
    __setitem__ = __setattr__


CONFIG = Config()


# ------------------------------------------------------------------------------------------------ the stand-in module
# the functions of utils/rate_functions.py in the order they are defined in: rate_functions.__dict__ (those that take one number)
RATE_FUNCTIONS = """
    sigmoid linear smooth smoothstep smootherstep smoothererstep rush_into rush_from slow_into double_smooth
    there_and_back there_and_back_with_pause running_start wiggle lingering exponential_decay ease_in_sine
    ease_out_sine ease_in_out_sine ease_in_quad ease_out_quad ease_in_out_quad ease_in_cubic ease_out_cubic
    ease_in_out_cubic ease_in_quart ease_out_quart ease_in_out_quart ease_in_quint ease_out_quint
    ease_in_out_quint ease_in_expo ease_out_expo ease_in_out_expo ease_in_circ ease_out_circ ease_in_out_circ
    ease_in_back ease_out_back ease_in_out_back ease_in_elastic ease_out_elastic ease_in_out_elastic
    ease_in_bounce ease_out_bounce ease_in_out_bounce
""".split()


def build_module():
    m = types.ModuleType("manim")
    ns = {}
    for name in API["mobjects"]:
        ns[name] = mob_class(name)
    for name in ("VMobject", "Mobject", "VGroup", "Group", "VDict", "ValueTracker"):
        ns[name] = mob_class(name)
    for name in ("get_det_text", "index_labels"):  # functions that make a mobject, called like a class
        ns[name] = mob_class(name)
    for name in API["animations"]:
        ns[name] = anim_class(name)
    for name in ("Scene", "MovingCameraScene", "ThreeDScene", "ZoomedScene", "VectorScene", "LinearTransformationScene", "SpecialThreeDScene"):
        ns[name] = scene_class(name)
    for name in API["rate_functions"]:
        ns[name] = Named(name)
    ns["rate_functions"] = types.SimpleNamespace(**{n: Named("rate_functions." + n) for n in RATE_FUNCTIONS + API["rate_functions"]})
    for name in ("squish_rate_func", "not_quite_there"):  # they make a rate function
        ns[name] = Named(name)
        setattr(ns["rate_functions"], name, ns[name])
    paths = {n: Named("utils.paths." + n) for n in ("straight_path", "path_along_arc", "clockwise_path", "counterclockwise_path", "spiral_path",
                                                    "path_along_circles")}  # manim.utils.paths: written as they are
    ns.update(paths, paths=types.SimpleNamespace(**paths))
    ns["utils"] = types.SimpleNamespace(paths=ns["paths"], rate_functions=ns["rate_functions"])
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
    ns["RESAMPLING_ALGORITHMS"] = {"nearest": 0, "none": 0, "lanczos": 1, "antialias": 1, "bilinear": 2, "linear": 2, "bicubic": 3, "cubic": 3, "box": 4, "hamming": 5}
    ns["config"] = CONFIG
    ns["RESAMPLING_ALGORITHMS"] = {"nearest": 0, "none": 0, "lanczos": 1, "antialias": 1, "bilinear": 2, "linear": 2, "bicubic": 3, "cubic": 3, "box": 4, "hamming": 5}
    ns["ManimColor"] = make_color
    ns["override_animation"] = _override_animation
    ns["override_animate"] = _override_animate
    ns["always_redraw"] = always_redraw
    for name in ("always_shift", "always_rotate", "turn_animation_into_updater", "cycle_animation"):
        ns[name] = updater_helper(name)
    ns["np"] = np
    ns["interpolate_color"] = lambda a, b, t: Color(str(a if isinstance(t, Sym) else make_color(a).interpolate(make_color(b), t)), f"interpolate_color({text_of(a)}, {text_of(b)}, {text_of(t)})")
    ns["color_gradient"] = lambda colors, n: [Color(str(colors[0]), f"color_gradient({text_of(list(colors))}, {n})[{i}]") for i in range(n)]
    ns["rgb_to_color"] = make_color
    ns["interpolate"] = lambda a, b, t: (1 - t) * a + t * b
    ns["normalize"] = lambda v: np.asarray(v, dtype=float) / (np.linalg.norm(v) or 1)
    ns["rotate_vector"] = _rotate_vector
    ns["angle_of_vector"] = lambda v: math.atan2(v[1], v[0])
    ns["matrix_to_tex_string"] = _matrix_to_tex_string
    ns["matrix_to_mobject"] = lambda matrix: ns["MathTex"](_matrix_to_tex_string(matrix))
    ns["smooth"] = Named("smooth")
    ns["linear"] = Named("linear")
    ns.update(DEFAULT_DOT_RADIUS=0.08, DEFAULT_SMALL_DOT_RADIUS=0.04, DEFAULT_DASH_LENGTH=0.05, DEFAULT_ARROW_TIP_LENGTH=0.35, LARGE_BUFF=1,
              DEFAULT_POINTWISE_FUNCTION_RUN_TIME=3.0, DEFAULT_WAIT_TIME=1.0, SCALE_FACTOR_PER_FONT_POINT=1 / 960,
              DEFAULT_POINT_DENSITY_1D=10, DEFAULT_POINT_DENSITY_2D=25)
    ns["LineJointType"] = NamedEnum("LineJointType", ("AUTO", "ROUND", "BEVEL", "MITER"))
    ns["CapStyleType"] = NamedEnum("CapStyleType", ("AUTO", "ROUND", "BUTT", "SQUARE"))
    ns["random_color"] = lambda: ns[random.choice(PALETTE.split())]  # Manim's, in the order of manim_colors.py
    hidden = {}
    for name, f in utils_functions().items():  # bezier, midpoint, compass_directions, ...: the runner has the same ones
        if name not in ns:
            (hidden if f[1] else ns)[name] = f[0]
    m.__dict__.update(hidden)
    env = dict(ns, math=math, random=random)
    exec(compile(MANIM_FUNCTIONS, "manim", "exec"), env)
    ns.update((k, v) for k, v in env.items() if k not in ns and k not in ("math", "random", "__builtins__"))
    for name in ("LinearBase", "LogBase"):
        ns[name] = lambda *a, _n=name, **k: Named(f"{_n}({args_text(a, k)})")
    # VectorScene, LinearTransformationScene: classes written in Python that both runners execute (data/vector_space_scene.py)
    source = next((p for p in (HERE.parent / "data" / "vector_space_scene.py", HERE / "data" / "vector_space_scene.py") if p.is_file()), None)
    if source:
        own = dict(ns, __name__="manim")
        exec(compile(source.read_text(encoding="utf-8"), str(source), "exec"), own)
        for name in ("VectorScene", "LinearTransformationScene"):
            ns[name] = own[name]
    m.__dict__.update(ns)
    m.__all__ = [k for k in ns if not k.startswith("_")]
    return m


# What Manim has that adds updaters. src/model/py_lib.cpp (manim_library) is the same text: change both.
MANIM_FUNCTIONS = """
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
"""


PALETTE = ("WHITE GRAY_A GREY_A GRAY_B GREY_B GRAY_C GREY_C GRAY_D GREY_D GRAY_E GREY_E BLACK LIGHTER_GRAY LIGHTER_GREY LIGHT_GRAY LIGHT_GREY GRAY GREY "
           "DARK_GRAY DARK_GREY DARKER_GRAY DARKER_GREY PURE_RED PURE_GREEN PURE_BLUE PURE_CYAN PURE_MAGENTA PURE_YELLOW BLUE_A BLUE_B BLUE_C BLUE_D "
           "BLUE_E BLUE DARK_BLUE TEAL_A TEAL_B TEAL_C TEAL_D TEAL_E TEAL GREEN_A GREEN_B GREEN_C GREEN_D GREEN_E GREEN YELLOW_A YELLOW_B YELLOW_C "
           "YELLOW_D YELLOW_E YELLOW GOLD_A GOLD_B GOLD_C GOLD_D GOLD_E GOLD RED_A RED_B RED_C RED_D RED_E RED MAROON_A MAROON_B MAROON_C MAROON_D "
           "MAROON_E MAROON PURPLE_A PURPLE_B PURPLE_C PURPLE_D PURPLE_E PURPLE PINK LIGHT_PINK ORANGE LIGHT_BROWN DARK_BROWN GRAY_BROWN GREY_BROWN "
           "LOGO_WHITE LOGO_GREEN LOGO_BLUE LOGO_RED LOGO_BLACK")


def utils_functions():
    """data/manim_utils.py: {name: (function, whether `from manim import *` leaves it out)}. The makers of path functions stay
    their text (path_func=spiral_path(PI)), which the importer reads."""
    path = HERE.parent / "data" / "manim_utils.py"
    if not path.exists():
        return {}
    text = path.read_text(encoding="utf-8")
    space = {"np": np, "math": math}
    exec(compile(text, str(path), "exec"), space)
    out, hidden = {}, False
    for line in text.splitlines():
        hidden = hidden or line.startswith("# ====")
        if line.startswith("def ") and line[4] != "_":
            name = line[4:line.index("(")]
            maker = (lambda n: lambda *a, **k: Named(f"{n}({args_text(a, k)})"))(name)
            out[name] = (maker if "path" in name else space[name], hidden or name in ("spiral_path", "path_along_circles"))
    return out


def _matrix_to_tex_string(matrix):  # manim/mobject/matrix.py
    matrix = np.array(matrix).astype("str")
    if matrix.ndim == 1:
        matrix = matrix.reshape((matrix.size, 1))
    rows = [" & ".join(row) for row in matrix]
    return "\\left[ \\begin{array}{%s}" % ("c" * matrix.shape[1]) + " \\\\ ".join(rows) + "\\end{array} \\right]"


def _override_animation(cls):
    def mark(f):
        f._override_animation = cls
        return f
    return mark


def _override_animate(method):
    def mark(f):
        method._override_animate = f
        return f
    return mark


def _rotate_vector(v, angle, axis=(0, 0, 1)):
    v, axis = np.asarray(v, dtype=float), np.asarray(axis, dtype=float)
    axis = axis / np.linalg.norm(axis)
    return v * math.cos(angle) + np.cross(axis, v) * math.sin(angle) + axis * np.dot(axis, v) * (1 - math.cos(angle))


# ------------------------------------------------------------------------------------------------ running the script
def script_text(lines, scene="Flattened", base="Scene"):
    head = ["from manim import *", ""] + CONFIG._lines + ["", "", f"class {scene}({base}):"]
    if SCENE_INIT["args"]:
        head += ["    def __init__(self, **kwargs):", f"        super().__init__({SCENE_INIT['args']}, **kwargs)", ""]
    head += ["    def construct(self):"]
    return "\n".join(head + ["        " + l for l in (lines or ["pass"])]) + "\n"


STOPPED = False  # a scene could not be run to its end


class Progress:
    """`progress: <fraction> <text>` lines on standard error while the scenes run, for the editor's import box (read by
    import_script as they come). The furthest line of the script reached so far is the measure: a scene's parts are
    mostly written in the order they play. A thread looks ten times a second where the script is (a trace function
    would slow down every line of it)."""

    def __init__(self, path, total):
        self.file = str(path)
        self.total = max(1, total)
        self.scene, self.scenes, self.name = 0, 1, ""
        self.furthest, self.shown = 0, -1.0
        self.main = threading.get_ident()
        self.stopped, self.thread = threading.Event(), None

    def watch(self):
        while not self.stopped.wait(0.1):
            frame = sys._current_frames().get(self.main)
            while frame is not None:  # the script's own frames, from the innermost call out
                if frame.f_code.co_filename == self.file:
                    self.furthest = max(self.furthest, frame.f_lineno or 0)
                frame = frame.f_back
            self.show()

    def show(self, force=False):
        f = (self.scene + min(1.0, self.furthest / self.total)) / self.scenes
        if not force and abs(f - self.shown) < 0.002:
            return
        self.shown = f
        where = f"line {self.furthest} of {self.total}" if self.furthest else "starting"
        if self.scenes > 1:
            where += f", scene {self.scene + 1} of {self.scenes} ({self.name})"
        sys.stderr.write(f"progress: {f:.4f} {where}\n")
        sys.stderr.flush()

    def start(self, k, n, name):
        self.scene, self.scenes, self.name, self.furthest = k, n, name, 0
        self.show(True)
        if hasattr(sys, "_current_frames"):
            self.stopped.clear()
            self.thread = threading.Thread(target=self.watch, daemon=True)
            self.thread.start()

    def stop(self):  # (nothing is written after this: the last line a failed run prints is its error)
        self.stopped.set()
        if self.thread is not None:
            self.thread.join()
            self.thread = None


def run(path, scene_name=None, prepare=None):
    """prepare: (manimize.py) changes the script before it runs: source text -> syntax tree. Its StopRun ends a scene early."""
    fake = build_module()
    sys.modules["manim"] = fake
    for sub in ("manim.utils", "manim.utils.color", "manim.utils.rate_functions", "manim.constants", "manim.opengl", "manim.utils.space_ops",
                "manim.utils.bezier", "manim.utils.paths", "manim.utils.simple_functions", "manim.utils.iterables"):
        sys.modules[sub] = fake
    src = Path(path).read_text(encoding="utf-8-sig")
    for sub in set(re.findall(r"\bfrom\s+(manim(?:\.\w+)+)\s+import\b", src)):  # from manim.animation.movement import ComplexHomotopy
        sys.modules.setdefault(sub, fake)
    module = types.ModuleType("__flatten__")
    module.__file__ = str(path)
    sys.modules["__flatten__"] = module
    sys.path.insert(0, str(Path(path).resolve().parent))
    import linecache
    linecache.cache[str(path)] = (len(src), None, src.splitlines(True), str(path))
    exec(compile(prepare(src) if prepare else src, str(path), "exec"), module.__dict__)
    scenes = [v for v in module.__dict__.values() if isinstance(v, type) and issubclass(v, SceneBase) and v.__module__ == "__flatten__"]
    if scene_name:
        scenes = [s for s in scenes if s.__name__ == scene_name]
    if not scenes:
        sys.exit("flatten_manim: no scene class in " + str(path))
    parts = []
    progress = Progress(path, src.count("\n") + 1)
    for k, cls in enumerate(scenes):
        OUT.lines, OUT.counts = [], {}
        NUMERIC.clear()
        KEPT.clear()
        KEPT_STATE.clear()
        STATES.clear()
        BUILDERS.clear()
        TRACKERS.clear()
        SCENE_INIT["args"] = ""
        base = next((c.__dict__["_manim"] for c in cls.__mro__ if c.__dict__.get("_manim")), "Scene")
        ENGINE.head, ENGINE.asked = (cls.__name__, base), {}
        progress.start(k, len(scenes), cls.__name__)
        try:
            if isinstance(CONFIG._values.get("seed"), int):  # Scene.__init__
                __import__("random").seed(CONFIG.seed)
                np.random.seed(CONFIG.seed)
            scene = cls()
            CONFIG.__dict__["_in_scene"] = True
            scene.setup()
            scene.construct()
            if HALF_SET:
                raise NeedsEngine("a member put into its group a second time")
            scene.tear_down()
        except StopRun:
            pass
        except NeedsEngine as e:
            global STOPPED
            STOPPED = True
            note(f"{cls.__name__}: stopped where the script needs a value only the drawing engine knows: {e}")
        finally:
            CONFIG.__dict__["_in_scene"] = False
            progress.stop()
        if prepare:
            continue
        paint_pixels(False)
        PAINTED.clear()
        bake()
        parts.append(script_text(OUT.lines, cls.__name__, base))
    if prepare:
        return ""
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
    ap.add_argument("--images", default="", help="where the pictures the script computes are saved as PNG (default: media/images)")
    args = ap.parse_args()
    if args.images:
        IMAGES["dir"] = Path(args.images)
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
