#!/usr/bin/env python3
"""The Manimizer: turns a script that computes with other libraries into one that needs only Manim.

    python tools/manimize.py scene.py --manimcpp <the program> [--force]

It runs scene.py once and writes two files next to it:

  scene_manimized.py       the same script. A statement that computes (it calls SciPy, pandas, a file, or a function of the
                           script that only computes) is replaced by its result, `x, y = Values.x, Values.y`; the results
                           are in the class `Values` at the top. What only served to compute is gone, the rest is the
                           text it was.
  scene_value_updater.py   the computing part, taken over word for word. Running it computes again and rewrites the values
                           in scene_manimized.py, between two marks, and nothing else in that file.

At the end of scene_manimized.py there is a comment block with the script flattened (flatten_manim.py) for ManimCpp, which
opens the file from it without Python. It counts only while the text above it is unchanged (a checksum). For a file that
is manimized already, this tool only makes that block again.

See "The Manimizer" in docs/importer.md.
"""
import argparse
import ast
import base64
import hashlib
import json
import os
import pickle
import random
import re
import subprocess
import sys
import tempfile
import zlib
from pathlib import Path

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parent))
import flatten_manim as flat  # noqa: E402

VALUES_BEGIN = "# >>> values"
VALUES_END = "# <<< values"
BLOCK_BEGIN = "# >>> manimcpp"
BLOCK_END = "# <<< manimcpp"

# How values are written as Python text. Also pasted into every value updater, which has to do the same without this file.
WRITER = r'''
class NotAValue(Exception):
    pass


def literal(v, digits=12):
    """Python text for a number, string, array, list, dict ... Large arrays keep 8 significant digits of their spread."""
    if v is None or isinstance(v, (bool, str, bytes)):
        return repr(v)
    if isinstance(v, np.generic):
        v = v.item()
    if isinstance(v, (bool, int)):
        return repr(v)
    if isinstance(v, float):
        if v != v or v in (float("inf"), float("-inf")):
            return {"nan": "np.nan", "inf": "np.inf", "-inf": "-np.inf"}[str(v)]
        return repr(float(f"{v:.{digits}g}"))
    if isinstance(v, complex):
        return f"complex({literal(v.real, digits)}, {literal(v.imag, digits)})"
    if type(v) is np.ndarray and v.dtype.kind in "biufcU":
        usual = v.dtype.kind == "U" or v.dtype in (np.dtype(float), np.dtype(int), np.dtype("int64"), np.dtype(bool), np.dtype(complex))
        kind = "" if usual else f", dtype=np.{v.dtype.name}"
        if v.size == 0:
            return f"np.zeros({v.shape}{kind})"
        if v.size > 400000:
            raise NotAValue("an array of %d numbers is too large to write into a script" % v.size)
        return "np.array(" + literal(v.tolist(), digits_for(v)) + kind + ")"
    if type(v) is list:
        return "[" + ", ".join(literal(x, digits) for x in v) + "]"
    if type(v) is tuple:
        return "(" + ", ".join(literal(x, digits) for x in v) + ("," if len(v) == 1 else "") + ")"
    if type(v) is dict:
        return "{" + ", ".join(literal(k) + ": " + literal(x, digits) for k, x in v.items()) + "}"
    if type(v) is set and v:
        return "{" + ", ".join(sorted(literal(x) for x in v)) + "}"
    if type(v) is range:
        return repr(v)
    raise NotAValue("an object of the type " + type(v).__name__ + " cannot be written into a script")


def digits_for(v):
    """1550.000123 among values near 1550 needs more digits than among values from 0 to 2000."""
    if v.dtype.kind != "f" or v.size <= 64:
        return 12
    known = v[np.isfinite(v)].astype(float)
    if known.size == 0:
        return 8
    largest, spread = float(np.abs(known).max()), float(np.ptp(known))
    if largest < 1e15 and (known == np.rint(known)).all():
        return 16
    return min(16, 8 + max(0, int(np.ceil(np.log10(largest / spread))))) if spread > 0 else 12


def values_text(settings, values):
    """The part between the marks: settings the scene uses too, then the class Values. Both are name -> text."""
    lines = [f"{name} = {text}" for name, text in settings.items()]
    if values:
        lines += ([""] if lines else []) + ["", "class Values:"] + [f"    {name} = {text}" for name, text in values.items()]
    return "\n".join(lines) + "\n"
'''
exec(WRITER)

# Of what `import *` brings, the names that are only numbers: a computation may use them, and its updater defines them
PLAIN = {"PI": "np.pi", "TAU": "2 * np.pi", "DEGREES": "np.pi / 180"}
PLAIN.update({n: f"np.array({v})" for n, v in dict(
    ORIGIN=[0., 0., 0.], UP=[0., 1., 0.], DOWN=[0., -1., 0.], LEFT=[-1., 0., 0.], RIGHT=[1., 0., 0.], IN=[0., 0., -1.],
    OUT=[0., 0., 1.]).items()})
# Modules that are there wherever Manim is and that read nothing from outside: a call of theirs may stay in the scene
HOME = set("manim numpy math cmath itertools functools operator typing dataclasses collections enum string textwrap re copy "
           "shutil os sys pathlib time datetime colorsys fractions decimal statistics abc contextlib warnings __future__ json csv "
           "heapq bisect types".split())
READS = {"load", "loadtxt", "genfromtxt", "fromfile"}  # np.<these>: a file
# np.random.<these> make a generator of their own; the others share one state, which stands as the name "np.random" here
OWN_RANDOM = {"default_rng", "Generator", "RandomState", "SeedSequence", "PCG64", "MT19937", "Philox", "SFC64"}
SHARED = "np.random"


def scan(node):
    """(names read, names written) by a statement or expression, functions inside it included: of those only what they
    take from outside."""
    reads, writes = set(), set()

    def visit(n):
        if isinstance(n, (ast.FunctionDef, ast.AsyncFunctionDef, ast.Lambda)):
            a = n.args
            for d in a.defaults + [d for d in a.kw_defaults if d]:
                visit(d)
            for d in getattr(n, "decorator_list", []):
                visit(d)
            params = {x.arg for x in a.posonlyargs + a.args + a.kwonlyargs + [y for y in (a.vararg, a.kwarg) if y]}
            r, w = set(), set()
            for b in n.body if isinstance(n.body, list) else [n.body]:
                br, bw = scan(b)
                r |= br
                w |= bw
            outside = {x for g in ast.walk(n) if isinstance(g, (ast.Global, ast.Nonlocal)) for x in g.names}
            reads.update(r - params - (w - outside))
            writes.update(w & outside)
            if not isinstance(n, ast.Lambda):
                writes.add(n.name)
        elif isinstance(n, ast.ClassDef):
            for b in n.bases + [k.value for k in n.keywords] + n.decorator_list:
                visit(b)
            r, w = set(), set()
            for b in n.body:
                br, bw = scan(b)
                r |= br
                w |= bw
            reads.update(r - w)
            writes.add(n.name)
        elif isinstance(n, (ast.ListComp, ast.SetComp, ast.GeneratorExp, ast.DictComp)):
            own = {x.id for g in n.generators for x in ast.walk(g.target) if isinstance(x, ast.Name)}
            r = {x for c in ast.iter_child_nodes(n) for x in scan(c)[0]}
            first = scan(n.generators[0].iter)[0]
            reads.update((r - own) | first)
        elif isinstance(n, ast.Name):
            if not isinstance(n.ctx, ast.Store):  # (del x needs x)
                reads.add(n.id)
            if not isinstance(n.ctx, ast.Load):
                writes.add(n.id)
        elif isinstance(n, (ast.Import, ast.ImportFrom)):
            writes.update((x.asname or x.name.split(".")[0]) for x in n.names)
        else:
            if isinstance(n, ast.AugAssign) and isinstance(n.target, ast.Name):
                reads.add(n.target.id)
            if isinstance(n, ast.ExceptHandler) and n.name:
                writes.add(n.name)
            for c in ast.iter_child_nodes(n):
                visit(c)

    visit(node)
    return reads, writes


def changed_in_place(node):
    """xs in xs.append(1), x[0] = 1, x.sort(): objects a statement changes without assigning them."""
    out = set()
    for n in ast.walk(node):
        base = None
        if isinstance(n, ast.Expr) and isinstance(n.value, ast.Call) and isinstance(n.value.func, ast.Attribute):
            base = n.value.func.value
        elif isinstance(n, (ast.Subscript, ast.Attribute)) and isinstance(n.ctx, ast.Store):
            base = n.value
        while isinstance(base, (ast.Subscript, ast.Attribute)):
            base = base.value
        if isinstance(base, ast.Name):
            out.add(base.id)
    return out


def called(node):
    """Names of the functions called when the statement runs (not in functions it defines)."""
    out = set()

    def visit(n):
        if isinstance(n, (ast.FunctionDef, ast.Lambda, ast.ClassDef)):
            return
        if isinstance(n, ast.Call) and isinstance(n.func, ast.Name):
            out.add(n.func.id)
        for c in ast.iter_child_nodes(n):
            visit(c)

    visit(node)
    return out


def imports_in(node):
    """The imports of a statement of the module, those in a try or an if included."""
    if isinstance(node, (ast.Import, ast.ImportFrom)):
        yield node
    elif isinstance(node, (ast.Try, ast.If, ast.With)):
        for c in ast.iter_child_nodes(node):
            yield from imports_in(c)
    elif isinstance(node, ast.ExceptHandler):
        for c in node.body:
            yield from imports_in(c)


def imported(node):
    """(name, module) of every name an import statement brings."""
    for a in node.names:
        relative = isinstance(node, ast.ImportFrom) and node.level > 0
        yield (a.asname or a.name.split(".")[0]), ("." if relative else "") + ((node.module or "") if isinstance(node, ast.ImportFrom) else a.name), a.name


def from_outside(name, module, original):
    """from numpy import loadtxt, from numpy.random import normal."""
    return module == "numpy" and original in READS | {"random"} or module.startswith("numpy.random")


def shown(t):
    t = " ".join(t.split())
    return t if len(t) <= 90 else t[:87] + "..."


def first_place(name, text):
    m = re.search(r"(?<!\w)" + re.escape(name) + r"(?!\w)", text)
    return m.start() if m else len(text)


RANDOM = (np.random.Generator, np.random.RandomState, random.Random)
ADVICE = "(give the numbers it draws a name on a line of their own, such as a = result.slope or ys = f(xs), directly in construct() " \
    "or at the top of the script, and manimize again)"


def only_data(v, depth=0):
    """Whether v can be looked at: the stand-ins for Manim's objects would take that for a use."""
    t = type(v)
    if v is None or t in (bool, int, float, complex, str, bytes, range, np.ndarray) or isinstance(v, np.generic):
        return not (t is np.ndarray and v.dtype.kind == "O") or all(only_data(x, depth + 1) for x in v.flat)
    if depth > 20:
        return False
    if t in (list, tuple, set, frozenset):
        return all(only_data(x, depth + 1) for x in v)
    if t is dict:
        return all(only_data(k, depth + 1) and only_data(x, depth + 1) for k, x in v.items())
    if isinstance(v, RANDOM):
        return True
    if t.__module__ == "__flatten__":  # a class of the script
        inside = getattr(v, "__dict__", None)
        return not isinstance(v, flat.SceneBase) and not hasattr(t, "_manim") and isinstance(inside, dict) and only_data(inside, depth + 1)
    return t.__module__.split(".")[0] not in ("manim", "flatten_manim", "builtins", "__main__", "module")


def fingerprint(v):
    """A number that changes when the object does, None when that cannot be said."""
    try:
        if v is random:
            return hash(random.getstate())
        if callable(v) or isinstance(v, type(sys)) or not only_data(v):
            return None
        if type(v) is np.ndarray and v.dtype.kind != "O":
            return hash((v.shape, v.tobytes()))
        return hash(pickle.dumps(v, 4))
    except Exception:  # (whatever another library's object raises when it is copied)
        return None


class Item:
    """A statement of the module or of a construct()."""

    def __init__(self, node, scene):
        self.node, self.scene = node, scene  # scene: the class name, "" for the module
        self.reads, self.writes = scan(node)
        self.touched = set() if isinstance(node, (ast.FunctionDef, ast.ClassDef)) else changed_in_place(node)
        self.outer = set()      # of these, the names of the module that a statement of construct() changes
        self.drawing = False
        self.captured = False   # its results are written in its place
        self.eligible = False
        self.found = {}         # name -> literal text, or a NotAValue (after the run)
        self.saved = {}         # name -> its name in Values
        self.attribute = False  # self.data = ...: its names are "self.data"

    def as_attribute(self, me):
        """self.data = compute(): only the right side counts for what the statement reads."""
        n = self.node
        if isinstance(n, ast.Assign) and len(n.targets) == 1:
            t = n.targets[0]
            if isinstance(t, ast.Attribute) and isinstance(t.value, ast.Name) and t.value.id == me:
                return scan(n.value)[0], f"{me}.{t.attr}"
        return None, None


class Manimizer:
    def __init__(self, path):
        self.path = Path(path)
        self.src = self.path.read_text(encoding="utf-8-sig")
        self.notes = []
        self.random = {SHARED}  # names that hold a random generator (after the run)
        self.reported = set()   # lines a note names already
        self.load()
        if any(i.captured for i in self.everything()) and self.one_per_line():
            self.load()

    def load(self):
        self.lines = self.src.split("\n")
        self.tree = ast.parse(self.src)
        self.manim_names = set(flat.build_module().__all__) - {"np"} - set(PLAIN)
        self.module = [Item(n, "") for n in self.tree.body]
        self.scenes = {}
        self.classify_module()
        self.classify_scenes()

    def one_per_line(self):
        """a = f(); b = 2 and def construct(self): a = f() get lines of their own: lines are what is replaced."""
        raw = [l.encode("utf-8") for l in self.lines]
        cuts = []
        for items in [self.module] + list(self.scenes.values()):
            for k, i in enumerate(items):
                n = i.node
                if getattr(n, "decorator_list", None) or not raw[n.lineno - 1][:n.col_offset].strip():
                    continue
                before = items[k - 1].node if k and items[k - 1].node.end_lineno == n.lineno else None
                line = raw[n.lineno - 1]
                pad = line[:len(line) - len(line.lstrip())]
                if before is None:
                    pad += b"    "
                elif before.lineno != before.end_lineno:
                    first = raw[before.lineno - 1]
                    pad = first[:len(first) - len(first.lstrip())]
                cuts.append((n.lineno - 1, before.end_col_offset if before else n.col_offset, n.col_offset, pad))
        inline = {}
        for line, a, b, pad in sorted(cuts, key=lambda c: c[1], reverse=True):
            # (the later statements of def construct(self): a = 1; b = 2 stand as deep as the first)
            deeper = any(c[0] == line and c[1] == c[2] for c in cuts) and a != b
            raw[line] = raw[line][:a] + b"\n" + pad + (b"    " if deeper else b"") + raw[line][b:]
        self.src = b"\n".join(raw).decode("utf-8")
        return bool(cuts)

    # ---- what draws, what comes from other libraries, what computes
    def classify_module(self):
        self.foreign = set()    # names that stand for another library
        self.outside = set()    # names of NumPy's own functions that read files or draw random numbers
        self.numpy = {"np", "numpy"}
        self.brought = set()    # every imported name
        self.draws = set()      # names of the module that have to do with Manim
        own = {w for i in self.module for w in i.writes if not isinstance(i.node, (ast.Import, ast.ImportFrom))}
        self.manim_names -= own
        for i in self.module:
            for node in imports_in(i.node):
                for name, mod, original in imported(node):
                    self.brought.add(name)
                    if mod.split(".")[0] in ("manim", "manimlib"):
                        if original != "*" and name not in PLAIN and name != "np":
                            self.draws.add(name)
                    elif mod == "numpy" and isinstance(node, ast.Import):
                        self.numpy.add(name)
                    elif from_outside(name, mod, original):
                        self.outside.add(name)
                    elif mod.split(".")[0] not in HOME:
                        self.foreign.add(name)
        self.draws |= self.manim_names
        self.makes = set()      # classes of the script that compute: what they make cannot be written down
        self.computes = set()   # functions of the script that only compute (with NumPy or another library)
        for i in self.module:
            self.look(i)
        grown = True
        while grown:
            grown = False
            for i in self.module:
                if isinstance(i.node, (ast.Import, ast.ImportFrom)):
                    continue
                if (i.reads & self.draws) and not i.writes <= self.draws:
                    self.draws |= i.writes
                    grown = True
        while True:
            before = len(self.computes)
            for i in self.module:
                if isinstance(i.node, (ast.FunctionDef, ast.ClassDef)) and not (i.writes & self.draws):
                    if i.outside or i.reads & (self.foreign | self.computes | {"np", "numpy"}):
                        self.computes |= i.writes
                        if isinstance(i.node, ast.ClassDef):
                            self.makes |= i.writes
            if len(self.computes) == before:
                break
        self.walk(self.module, set(), set())

    def look(self, i):
        """What reaches outside the script: open(...), np.loadtxt(...), np.random...: numbers that a scene must hold."""
        i.outside = bool(i.reads & self.outside)
        i.file = False
        for n in ast.walk(i.node):
            if isinstance(n, ast.Call):
                f = n.func
                if isinstance(f, ast.Name) and f.id == "open" or isinstance(f, ast.Attribute) and f.attr in ("read_text", "read_bytes", "open"):
                    i.outside = i.file = True
            if isinstance(n, ast.Attribute) and isinstance(n.value, ast.Name) and n.value.id in self.numpy and n.attr in READS:
                i.outside = i.file = True
            if isinstance(n, ast.Attribute) and isinstance(n.value, ast.Name) and n.value.id in self.numpy and n.attr == "random":
                i.outside = True
            if isinstance(n, ast.Attribute) and isinstance(n.value, ast.Attribute) and n.value.attr == "random" and \
                    isinstance(n.value.value, ast.Name) and n.value.value.id in self.numpy and n.attr not in OWN_RANDOM:
                i.reads.add(SHARED)
        i.touched -= self.numpy
        n = i.node
        if isinstance(n, ast.Expr) and isinstance(n.value, ast.Call):
            # rng.shuffle(data), heapq.heapify(h), fill(xs): what is given may be what is changed
            i.given = {x.id for x in n.value.args if isinstance(x, ast.Name)} - self.brought
        else:
            i.given = set()

    def classify_scenes(self):
        bases = set("Scene MovingCameraScene ThreeDScene ZoomedScene VectorScene LinearTransformationScene SpecialThreeDScene".split())
        for i in self.module:
            n = i.node
            if not isinstance(n, ast.ClassDef):
                continue
            named = {b.id if isinstance(b, ast.Name) else b.attr if isinstance(b, ast.Attribute) else "" for b in n.bases}
            if not named & (bases | set(self.scenes)):
                continue
            body = next((f for f in n.body if isinstance(f, ast.FunctionDef) and f.name == "construct"), None)
            items = [Item(s, n.name) for s in body.body] if body else []
            for it in items:
                self.look(it)
            me = body.args.args[0].arg if body and body.args.args else "self"
            self.me = me
            self.walk(items, {me}, self.tainted)
            self.scenes[n.name] = items

    def walk(self, items, draws, tainted):
        """Which statements compute. draws: local names that have to do with the scene; tainted: names that hold what
        another library made."""
        draws, tainted = set(draws), set(tainted)
        computes = set()  # functions defined in construct() that only compute
        local = set()
        for i in items:
            n = i.node
            if isinstance(n, (ast.Import, ast.ImportFrom)):
                if i.scene:
                    for name, mod, original in imported(n):
                        if mod.split(".")[0] not in HOME or from_outside(name, mod, original):
                            tainted.add(name)
                            self.brought.add(name)
                continue
            hidden = {x for x in i.reads if x in local}  # (a local name hides the module's)
            drawing = bool((i.reads - hidden) & self.draws or i.reads & draws)
            i.drawing = drawing
            if not drawing:
                i.touched |= i.given
            i.taints = i.outside or bool((i.reads - hidden) & self.foreign or i.reads & tainted)
            defines = isinstance(n, (ast.FunctionDef, ast.ClassDef))
            i.taints = i.taints or not defines and bool((called(n) - hidden) & self.makes)
            works = i.taints or bool((called(n) - hidden) & self.computes or called(n) & computes)
            if isinstance(n, ast.FunctionDef):
                (computes.add if works and not drawing else computes.discard)(n.name)
            ends = any(isinstance(x, (ast.Return, ast.Yield, ast.Await)) for x in ast.walk(n)) and not defines
            i.eligible = works and not drawing and not defines and not ends and not (isinstance(n, ast.Expr) and not i.touched)
            i.captured = i.eligible
            if i.scene and not i.eligible:
                reads, name = i.as_attribute(self.me)
                if name and self.me not in reads and works and not ((reads - hidden) & self.draws or reads & draws):
                    i.captured = i.attribute = True
                    i.reads, i.writes, i.touched = reads, {name}, set()
                    continue
            written = i.writes | (i.touched if i.eligible else set())
            local |= i.writes
            if drawing:
                draws |= i.writes | (i.touched - self.brought)  # (pts.append(ax.c2p(1, 2)): pts is drawn)
            else:
                draws -= i.writes
            if i.taints and not defines:
                tainted |= written
            else:
                tainted -= i.writes
        if items is self.module:
            self.tainted = tainted

    def everything(self):
        return self.module + [i for items in self.scenes.values() for i in items]

    # ---- the run
    def capture(self, folder):
        """Runs the script, keeps what every statement that computes left in its variables, and sees which others every
        statement changed (a list a function was given, a second name for it, a random generator)."""
        items = self.everything()
        last = {}
        for k, i in enumerate(items):
            i.key, i.seen = k, False
            if i.captured and i.scene:
                last[i.scene] = k
        before = {}

        def look(names, module):
            now = {(True, n): fingerprint(v) for n, v in module.items() if not n.startswith("__")}
            if names is not module:
                now.update({(False, n): fingerprint(v) for n, v in names.items()})
            now[True, SHARED] = hash(pickle.dumps(np.random.get_state()))
            for d in (module, names):
                self.random |= {n for n, v in d.items() if isinstance(v, RANDOM) or v is random}
            return now

        def start(names, module):
            before["now"] = look(names, module)

        def record(key, names, module):
            i = items[key]
            now, old = look(names, module), before["now"]
            before["now"] = now
            if not i.seen:
                i.seen = True
                for where, n in now:
                    if now[where, n] is None or old.get((where, n)) in (None, now[where, n]) or not where and n in i.writes:
                        continue
                    if where and i.scene and n in names and n != SHARED:
                        continue  # (hidden by a local name)
                    if where and not i.scene and n in i.writes:
                        continue
                    i.touched.add(n)
                    if where and i.scene:
                        i.outer.add(n)
                if i.captured:
                    for name in i.writes | i.touched:
                        try:
                            if name in self.random:
                                raise NotAValue("later lines take random numbers after it")
                            if name in i.outer:
                                raise NotAValue("it changes a variable of the module")
                            if i.attribute:
                                me, _, part = name.partition(".")
                                value = getattr(names[me], part)
                            else:
                                hidden = f"_{i.scene.lstrip('_')}{name}" if name.startswith("__") else name  # (__x in a class)
                                value = names[hidden] if hidden in names else module[name]
                            i.found[name] = literal(value)
                        except NotAValue as e:
                            i.found[name] = e
                        except RecursionError:
                            i.found[name] = NotAValue("it contains itself")
                        except (KeyError, AttributeError):
                            pass
            if last.get(i.scene) == key:
                raise flat.StopRun()

        def prepare(_):
            tree = ast.parse(self.src)
            for node, item in list(zip(tree.body, self.module)):
                if isinstance(node, ast.ClassDef) and node.name in self.scenes:
                    f = next((x for x in node.body if isinstance(x, ast.FunctionDef) and x.name == "construct"), None)
                    if f:
                        f.body = self.with_records(f.body, self.scenes[node.name], node.name not in last)
            tree.body = self.with_records(tree.body, self.module, False)
            return ast.fix_missing_locations(tree)

        import builtins
        builtins.__manimize_start__ = start
        builtins.__manimize_record__ = record
        builtins.__manimize_stop__ = flat.StopRun
        here = os.getcwd()
        os.chdir(folder)  # (what the script reads from a file is named from where it lies)
        try:
            flat.run(self.path.resolve(), None, prepare)
        finally:
            os.chdir(here)

    @staticmethod
    def with_records(body, items, stop_at_once):
        if stop_at_once:  # a scene that computes nothing need not run
            return ast.parse("raise __manimize_stop__()").body + body
        out, started = [], False
        for node, i in zip(body, items):
            future = isinstance(node, ast.ImportFrom) and node.module == "__future__" or \
                isinstance(node, ast.Expr) and isinstance(node.value, ast.Constant) and not started
            if not started and not future:
                out += ast.parse("__manimize_start__(locals(), globals())").body
                started = True
            out.append(node)
            if started:
                call = ast.parse(f"__manimize_record__({i.key}, locals(), globals())").body[0]
                for x in ast.walk(call):
                    if hasattr(x, "lineno"):
                        x.lineno = x.end_lineno = node.end_lineno
                out.append(call)
        return out

    # ---- what stays and what goes
    def settle(self):
        """A statement whose result cannot be written down stays, and so does what it needs."""
        while True:
            changed = False
            for items in [self.module] + list(self.scenes.values()):
                for k, i in enumerate(items):
                    if not i.captured:
                        continue
                    later = set()
                    for j in items[k + 1:]:
                        if not j.captured:
                            later |= (self.kept_reads(j) if items is self.module else self.with_functions(j.reads)) | j.touched
                    if items is self.module:
                        for scene in self.scenes.values():
                            for j in scene:
                                if not j.captured:
                                    later |= self.with_functions(j.reads)
                        for j in self.module:  # (functions above it read it when they are called)
                            if isinstance(j.node, (ast.FunctionDef, ast.ClassDef)) and self.stays(j):
                                later |= self.kept_reads(j)
                    where = self.text(i.node)
                    i.needed = sorted((n for n in (i.writes | i.touched) if n in later or i.attribute),
                                      key=lambda n: (first_place(n, where), n))
                    bad = [n for n in i.needed if not isinstance(i.found.get(n), str)]
                    if bad:
                        i.captured = False
                        changed = True
                        why = i.found.get(bad[0])
                        self.note(i, f"`{shown(self.text(i.node))}` stays, {bad[0]}: " + (str(why) if why else "its value is not known"))
            if not changed:
                break

    def note(self, i, text):
        self.reported.add(i.node.lineno)
        self.notes.append(f"line {i.node.lineno}: {text}")

    def with_functions(self, names):
        """The names, and what the functions of the script among them read."""
        out, new = set(names), set(names)
        while new:
            new = {r for i in self.module if isinstance(i.node, ast.FunctionDef) and i.writes & new for r in i.reads} - out
            out |= new
        return out

    def kept_reads(self, i):
        """What a class or function of the module reads, for a scene without the statements that are replaced."""
        if isinstance(i.node, ast.ClassDef) and i.node.name in self.scenes:
            reads = set()
            for part in i.node.body:
                if not (isinstance(part, ast.FunctionDef) and part.name == "construct"):
                    reads |= scan(part)[0]
            for b in i.node.bases:
                reads |= scan(b)[0]
            local = set()
            for j in self.scenes[i.node.name]:
                if self.stays(j):
                    reads |= j.reads - local
                local |= j.writes
            return reads
        return i.reads

    def stays(self, i):
        return not i.captured and not getattr(i, "gone", False)

    def text(self, node):
        first = min([node.lineno] + [d.lineno for d in getattr(node, "decorator_list", [])])
        return "\n".join(self.lines[first - 1:node.end_lineno])

    def with_comments(self, node):
        """(first, last) line of a statement with the comment lines right above it."""
        first = min([node.lineno] + [d.lineno for d in getattr(node, "decorator_list", [])])
        while first > 1 and self.lines[first - 2].strip().startswith("#") and not re.match(r"\s*#\s*[-=]{4,}", self.lines[first - 2]):
            first -= 1
        return first, node.end_lineno

    def computing_part(self):
        """The statements the updater needs: the captured ones and, backwards, all that they read. None when a computation
        needs a line that draws: it is no longer captured then, and all is to be settled again."""
        needs = set()
        parts = {}
        for name, items in self.scenes.items():
            wanted, take = set(), []
            for i in reversed(items):
                needed = (i.writes | i.touched) & wanted
                if i.captured or needed:
                    if not i.captured and i.drawing:
                        after = items[items.index(i) + 1:]
                        if needed <= self.random:
                            # NumPy's own random numbers may as well stay. Of the others the values are right, but the
                            # updater draws other ones: main says so
                            own = [j for j in after if j.captured and j.reads & needed and not self.with_functions(j.reads) & self.foreign]
                            for j in own:
                                j.captured = False
                                self.note(j, f"`{shown(self.text(j.node))}` stays: line {i.node.lineno}, which draws, takes random numbers before it")
                            if own:
                                return None
                            continue
                        users = [j for j in after if j.captured and j.reads & needed] or [j for j in after if j.captured]
                        for j in users:
                            j.captured = False
                            self.note(j, f"`{shown(self.text(j.node))}` stays, it needs line {i.node.lineno}, which draws: `{shown(self.text(i.node))}`")
                        return None
                    take.append(i)
                    wanted = (wanted - i.writes) | self.with_functions(i.reads) | i.touched
            parts[name] = take[::-1]
            needs |= wanted
        module = []
        grown = True
        while grown:
            grown = False
            for i in self.module:
                if i in module or (i.writes & self.draws) or not (i.writes | i.touched) or isinstance(i.node, ast.ClassDef) and i.node.name in self.scenes:
                    continue
                if i.captured or (i.writes | i.touched) & needs:
                    module.append(i)
                    needs |= i.reads
                    grown = True
        module.sort(key=lambda i: i.node.lineno)
        return module, parts, needs

    def build(self):
        found = None
        while found is None:
            self.settle()
            captured = [i for i in self.everything() if i.captured]
            if not captured:
                self.still_foreign()
                return None
            found = self.computing_part()
        module, parts, needs = found
        words = set(re.findall(r"\w+", self.src))
        self.klass = next(n for n in ["Values"] + [f"Values{k}" for k in range(2, 99)] if n not in words)
        # names in Values: the variable's, with a number when two statements give one name different values
        self.values, used = {}, {"np", "complex", "range"}
        for i in captured:
            for n in i.needed:
                n0 = n.split(".")[-1]
                if n0.startswith("__"):  # (Python writes the class into such names)
                    n0 = "v" + n0
                name, k = n0, 2
                while name in used:
                    name, k = f"{n0}_{k}", k + 1
                used.add(name)
                i.saved[n] = name
                self.values[name] = i.found[n]
        for name, items in parts.items():  # what is defined or imported in construct() for the computing only
            while True:
                used_names = set().union(*(j.reads | j.touched for j in self.scenes[name] if self.stays(j)))
                gone = [i for i in items if self.stays(i) and isinstance(i.node, (ast.Import, ast.ImportFrom, ast.FunctionDef))
                        and not i.writes & used_names]
                for i in gone:
                    i.gone = True
                if not gone:
                    break
        # what the scene no longer uses: only things that served the computing (or stood for another library)
        served = set(module) | {i for i in self.module if isinstance(i.node, (ast.Import, ast.ImportFrom)) and i.writes & (self.foreign | self.outside)}
        while True:
            used_names = set()
            for i in self.module:
                if self.stays(i):
                    used_names |= self.kept_reads(i) | i.touched
            gone = [i for i in served if self.stays(i) and not ((i.writes | i.touched) & used_names)
                    and not (isinstance(i.node, ast.ImportFrom) and any(a.name == "*" for a in i.node.names))]
            for i in gone:
                i.gone = True
            if not gone:
                break
        # settings both sides use go between the marks, so that there is one place for each: the updater
        self.settings = {}
        for i in module:
            if self.stays(i) and isinstance(i.node, ast.Assign) and self.is_setting(i):
                text = self.text(i.node)
                self.settings.update(dict.fromkeys(sorted(i.writes, key=lambda n: first_place(n, text))))
                i.setting = True
        self.still_foreign()
        return self.scene_text(), self.updater_text(module, parts, needs)

    def is_setting(self, i):
        """Names that get a value once and keep it."""
        if not i.writes or not all(isinstance(x, ast.Name) for t in i.node.targets for x in (t.elts if isinstance(t, (ast.Tuple, ast.List)) else [t])):
            return False
        for j in self.everything():
            if j is not i and i.writes & (j.writes | j.touched if not j.scene else j.outer):
                return False
        env = sys.modules["__flatten__"].__dict__
        try:
            return all(literal(env[n]) for n in i.writes)
        except (NotAValue, KeyError, RecursionError):
            return False

    def still_foreign(self):
        for i in self.everything():
            if isinstance(i.node, (ast.Import, ast.ImportFrom)) or i.captured or getattr(i, "gone", False):
                continue
            if isinstance(i.node, ast.ClassDef) and i.node.name in self.scenes:
                reads = {x for p in i.node.body if not (isinstance(p, ast.FunctionDef) and p.name == "construct") for x in scan(p)[0]}
            else:
                reads = i.reads
            if i.node.lineno in self.reported:
                continue
            left = sorted(reads & self.foreign)
            in_class = isinstance(i.node, ast.ClassDef) and i.node.name in self.scenes
            if left:
                self.note(i, f"still uses {', '.join(left)}: `{shown(self.text(i.node))}` "
                          + ("(move what computes out of the class, as a function of the script, and manimize again)" if in_class else ADVICE))
            elif i.file and (in_class or not isinstance(i.node, (ast.FunctionDef, ast.ClassDef))):
                if in_class and not self.file_outside_construct(i.node):
                    continue
                self.note(i, f"still reads a file: `{shown(self.text(i.node))}`")

    def file_outside_construct(self, node):
        for part in node.body:
            if not (isinstance(part, ast.FunctionDef) and part.name == "construct"):
                item = Item(part, "")
                self.look(item)
                if item.file:
                    return True
        return False

    # ---- the two files
    def scene_text(self):
        lines = list(self.lines)
        out = {}
        drop = set()
        for i in self.everything():
            n = i.node
            if i.captured:
                first = self.lines[n.lineno - 1]
                indent = first[:len(first) - len(first.lstrip())]
                pairs = list(i.saved.items())
                new = indent + ", ".join(a for a, _ in pairs) + " = " + ", ".join(f"{self.klass}.{b}" for _, b in pairs) if pairs else None
                comment = self.lines[n.end_lineno - 1].encode("utf-8")[n.end_col_offset:].decode("utf-8").strip()
                if new and comment.startswith("#"):
                    new += "  " + comment
                if not new and i.scene and all(j is i or j.captured and not j.saved or getattr(j, "gone", False) for j in self.scenes[i.scene]) \
                        and i is self.scenes[i.scene][-1]:
                    new = indent + "pass"
                for k in range(n.lineno, n.end_lineno + 1):
                    drop.add(k)
                if new:
                    out[n.lineno] = new
            elif getattr(i, "gone", False) or getattr(i, "setting", False):
                a, b = self.with_comments(n)
                drop.update(range(a, b + 1))
        body = []
        doc = self.tree.body[0] if self.tree.body and isinstance(self.tree.body[0], ast.Expr) else None
        # the values stand below the imports, but above the first line that takes one
        takes = min([i.node.lineno for i in self.module if i.captured or getattr(i, "setting", False)], default=len(lines) + 1)
        head_end = max([i.node.end_lineno for i in self.module if i.node.lineno < takes and any(True for _ in imports_in(i.node))]
                       + [doc.end_lineno if doc else 0])
        if head_end == 0:
            body.append("\0")
        for k, l in enumerate(lines, 1):
            if k in out:
                body.append(out[k])
            elif k not in drop:
                body.append(l)
            if k == head_end:
                body.append("\0")
        text = "\n".join(body)
        # the blank lines around what went away
        text = re.sub(r"\n{4,}", "\n\n\n", text)
        text = re.sub(r"\n+\0\n*", "\n\0", text)
        above = "\n".join(l for l in text.split("\0")[0].split("\n") if not l.lstrip().startswith("#"))
        star = re.search(r"^from manim import \*", above, re.M) or re.search(r"^import numpy as np\b", above, re.M)
        numpy = "" if star else "import numpy as np\n"
        return text.replace("\0", numpy + "\n" + VALUES_BEGIN + f": written by {self.updater_name()}, change them there\n\0"
                            + VALUES_END + "\n\n\n", 1).rstrip("\n") + "\n"

    def stem(self): return self.path.stem
    def updater_name(self): return self.stem() + "_value_updater.py"
    # (two files of one script: the updater finds the scene by its name)
    def scene_name(self): return self.stem() + "_manimized.py"

    def updater_text(self, module, parts, needs):
        def block(i, dedent=0):
            a, b = self.with_comments(i.node)
            return "\n".join(l[dedent:] if l[:dedent].strip() == "" and k not in inside else l for k, l in enumerate(self.lines[a - 1:b], a))

        def deeper(i):
            a, _ = self.with_comments(i.node)
            return "\n".join("    " + l if l.strip() and k not in inside else l for k, l in enumerate(block(i, i.node.col_offset).split("\n"), a))

        # lines that begin inside a text of several lines: they are not moved
        inside = {k for n in ast.walk(self.tree) if isinstance(n, (ast.Constant, ast.JoinedStr)) and hasattr(n, "end_lineno")
                  for k in range(n.lineno + 1, n.end_lineno + 1)}

        imports = [i for i in module if isinstance(i.node, (ast.Import, ast.ImportFrom))]
        star = [i for i in imports if "manim" in self.text(i.node).split()]
        code = [i for i in module if i not in imports]
        text = [f'"""Computes the numbers of {self.scene_name()} and writes them into it. Made by ManimCpp\'s Manimizer from {self.path.name}.',
                "", "Change the computation or its settings here, then run this file. Only the lines between the marks", f"`{VALUES_BEGIN}` and `{VALUES_END}` "
                f"of {self.scene_name()} are rewritten: colours, texts, times and", "everything else you changed in the scene stay as they are.",
                "", f"    python {self.updater_name()}            write the values", f"    python {self.updater_name()} --check    only say whether they are up to date", '"""']
        body = ["import copy", "import sys", "from pathlib import Path", "", "import numpy as np"]
        for i in imports:
            t = block(i)
            if i not in star and t.strip() not in ("import numpy as np", "import copy", "import sys", "from pathlib import Path"):
                body.append(t)
        plain = [n for n in PLAIN if n in needs]
        if plain:
            body += ["", "# (as in Manim)"] + [f"{n} = {PLAIN[n]}" for n in plain]
        body += ["", f'SCENE = Path(__file__).resolve().with_name("{self.scene_name()}")', "found = {}  # name in Values -> value", "",
                 "", "def save(**values):", "    found.update(copy.deepcopy(values))", "", ""]
        writer = WRITER.strip("\n")
        comp = ["# ---------------------------------------------------------------- the computation, as it was in " + self.path.name]
        previous = None
        for i in code:
            if previous is not None:
                if isinstance(i.node, ast.FunctionDef) or isinstance(previous.node, ast.FunctionDef):
                    comp += ["", ""]
                elif self.with_comments(i.node)[0] - previous.node.end_lineno > 1:
                    comp.append("")
            comp.append(block(i))
            if i.captured and i.saved:
                comp.append("\0save(" + ", ".join(f"{b}={a}" for a, b in i.saved.items()) + ")")
            previous = i
        comp += ["", ""]
        calls = []
        for name, items in parts.items():
            if not items:
                continue
            calls.append(f"compute_{name}()")
            comp.append(f"def compute_{name}():")
            if any(i.attribute for i in items):
                me = next(n for i in items if i.attribute for n in i.writes).split(".")[0]
                comp.append(f"    {me} = type('Scene', (), {{}})()")
            for i in items:
                comp.append(deeper(i))
                if i.captured and i.saved:
                    comp.append("    \0save(" + ", ".join(f"{b}={a}" for a, b in i.saved.items()) + ")")
            comp += ["", ""]
        settings = "{" + ", ".join(f'"{n}": literal({n})' for n in self.settings) + "}"
        end = ["# ---------------------------------------------------------------- writing them into the scene", "def main():"]
        end += ["    " + c for c in calls]
        end += [f"    new = values_text({settings}, {{name: literal(v) for name, v in found.items()}})",
                "    text = read(SCENE)",
                f'    begin, end = text.find("{VALUES_BEGIN}"), text.find("{VALUES_END}")',
                "    if begin < 0 or end < begin:",
                f'        sys.exit("the marks `{VALUES_BEGIN}` and `{VALUES_END}` are missing in " + SCENE.name)',
                '    begin = text.index("\\n", begin) + 1',
                "    same = text[begin:end] == new",
                '    if "--check" in sys.argv:',
                "        if not same:",
                '            sys.exit("the values in " + SCENE.name + " are not what this file computes")',
                '        print("the values are up to date")',
                "        return",
                "    done = prepared(text[:begin] + new + text[end:])",
                "    if read(SCENE) != text:",
                '        sys.exit(SCENE.name + " was changed in the meantime, nothing is written: run this again")',
                "    if done != text:",
                "        write(SCENE, done)",
                '    print("the values are up to date" if same else "new values written into " + SCENE.name)',
                "", "", 'if __name__ == "__main__":', "    main()"]
        writer = writer.replace('"class Values:"', f'"class {self.klass}:"')
        head, computing = "\n".join(text + body), "\n".join(comp).rstrip("\n")
        tail = "# ---------------------------------------------------------------- values as Python text\n" + writer + "\n\n\n" + \
            "# ---------------------------------------------------------------- the part for ManimCpp\n" + REFRESH + "\n\n\n" + "\n".join(end) + "\n"
        # names of the script that this file uses for itself: those here get a "_"
        own = "copy sys Path SCENE found save NotAValue literal digits_for values_text prepared read write main".split()
        usual = {"copy": "import copy", "sys": "import sys", "Path": "from pathlib import Path"}
        taken = set()
        for i in code + [i for items in parts.values() for i in items]:
            taken |= i.writes
        for i in imports + [i for items in parts.values() for i in items if isinstance(i.node, (ast.Import, ast.ImportFrom))]:
            taken |= {n for n in i.writes if usual.get(n) != self.text(i.node).strip()}
        for n in own:
            if n in taken:
                if n in usual:
                    head = head.replace("\n" + usual[n] + "\n", f"\n{usual[n]} as {n}_\n", 1)
                name = re.compile(r"(?<![\w.\"'])" + n + r"(?![\w\"'])(?!_)")
                at = head.index("\nSCENE = ")
                head = head[:at] + name.sub(n + "_", head[at:])
                tail = name.sub(n + "_", tail)
                if n == "save":
                    computing = re.sub(r"(?m)^(\s*)\0save\(", r"\1\0save_(", computing)
        return head + "\n" + computing.replace("\0", "") + "\n\n\n" + tail


# ------------------------------------------------------------------------------------------------ the block for ManimCpp
# Where the program is, for the updaters: in the user's folder, not in the updater, which may be given to others.
PROGRAM_NOTE = Path.home() / ".manimcpp" / "program.txt"

# Pasted into the updaters. A program from the Microsoft Store can only be started by its alias from outside.
REFRESH = '''def prepared(text):
    """The scene with the comment block at its end, from which ManimCpp opens it without Python, made for this text. Done
    in a copy, so that an editor that follows the scene only sees it finished. Manim does not need the block."""
    import subprocess
    import zlib
    above, mark, block = text.replace("\\r", "").partition("\\n# >>> manimcpp")
    if not mark or f"\\n# 1 {zlib.crc32(above.rstrip().encode('utf-8')):08x}\\n" in block:
        return text
    print("preparing " + SCENE.name + " for ManimCpp ...", flush=True)
    said = "ManimCpp was not found"
    copy_of_it = SCENE.with_name(SCENE.stem + ".tmp.py")
    try:
        program = (Path.home() / ".manimcpp" / "program.txt").read_text(encoding="utf-8").strip()
        write(copy_of_it, text)
        r = subprocess.run(["manimcpp" if "WindowsApps" in program else program, "manimize", str(copy_of_it)],
                           stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        if r.returncode == 0:
            return read(copy_of_it)
        said = (r.stdout.decode("utf-8", "replace").strip().split("\\n") or [""])[-1]
    except OSError:
        pass
    finally:
        if copy_of_it.exists():
            copy_of_it.unlink()
    print("not prepared (" + said + "): ManimCpp will run the scene with Python when it opens it. File > Manimize there changes that")
    return text


line_ends = {}  # file -> what it begins with and how its lines end: both stay


def read(path):
    if not path.exists():
        sys.exit("there is no file " + path.name + " next to " + Path(__file__).name)
    raw = path.read_bytes().decode("utf-8")
    line_ends[path] = ("\\ufeff" if raw.startswith("\\ufeff") else "", "\\r\\n" if "\\r\\n" in raw else "\\n")
    return raw.lstrip("\\ufeff").replace("\\r\\n", "\\n")


def write(path, text):
    first, end = line_ends.get(path, ("", "\\n"))
    with open(path, "w", encoding="utf-8", newline=end) as f:
        f.write(first + text)'''


def without_block(text):
    at = text.find("\n" + BLOCK_BEGIN)
    return text if at < 0 else text[:at + 1]


def checksum(text):
    """Of the text above the block; line ends and blank lines at the end do not count (tasks.cpp does the same)."""
    return zlib.crc32(text.replace("\r", "").rstrip("\n \t").encode("utf-8")) & 0xFFFFFFFF


CURVE = re.compile(r"^\(mob\.set_points_as_corners\(\[(.*)\]\)\)$", re.S)
POINT = re.compile(r"(\w+)\.c2p\((-?[\d.]+(?:e[-+]?\d+)?), (-?[\d.]+(?:e[-+]?\d+)?)\)(?:, |$)")


def packed_table(table):
    """A table of curves drawn on axes as whole numbers, each row as the difference to the one before (small, so it
    compresses well). Any other table as it is."""
    rows, axes = [], None
    for r in table["rows"]:
        m = CURVE.match(r)
        if not m:
            return table
        pts, at = [], 0
        for p in POINT.finditer(m[1]):
            if p.start() != at or (axes and p[1] != axes):
                return table
            axes, at = p[1], p.end()
            pts.append((float(p[2]), float(p[3])))
        if at != len(m[1]) or not pts:
            return table
        rows.append(np.array(pts))
    whole = np.concatenate(rows)
    steps = []
    for c in (0, 1):  # about a ten thousandth of the range: a tenth of a pixel
        spread = float(np.ptp(whole[:, c])) or 1.0
        steps.append(10.0 ** (np.floor(np.log10(spread)) - 4))
    out, before = [], None
    for r in rows:
        q = np.rint(r / steps).astype(np.int64)
        out.append((q - before if before is not None and len(before) == len(q) else q).T.tolist())
        before = q
    return {"keys": table["keys"], "axes": axes, "digits": [int(-np.rint(np.log10(s))) for s in steps], "curves": out}


def flatten(script, scene, exe):
    with tempfile.TemporaryDirectory(prefix="manimize_") as d:
        cmd = [sys.executable, str(Path(__file__).resolve().with_name("flatten_manim.py")), str(script), "-o", d + "/flat.py",
               "--baked", d + "/baked.json", "--scene", scene, "--manimcpp", exe,
               "--images", str(Path(script).resolve().parent / "manimcpp_import" / Path(script).stem.replace(".tmp", "") / "images")]
        r = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, cwd=str(Path(script).resolve().parent))
        log = [l for l in r.stdout.decode("utf-8", "replace").replace("\r", "").split("\n") if l and not l.startswith("progress: ")]
        if r.returncode != 0:
            raise SystemExit("manimize: " + scene + ": " + (log[-1] if log else "could not be run"))
        text = Path(d, "flat.py").read_text(encoding="utf-8")
        tables = {}
        for old, table in json.loads(Path(d, "baked.json").read_text(encoding="utf-8")).items():
            t = packed_table(table)
            new = hashlib.sha256(json.dumps(t).encode()).hexdigest()[:20]  # (a table's name stands for its content)
            text = text.replace(f"baked('{old}'", f"baked('{new}'")
            tables[new] = t
        return {"text": text, "tables": tables, "notes": [l[6:] for l in log if l.startswith("note: ")]}


def scene_names(text):
    known = set("Scene MovingCameraScene ThreeDScene ZoomedScene VectorScene LinearTransformationScene SpecialThreeDScene".split())
    out = []
    for n in ast.parse(text).body:
        if isinstance(n, ast.ClassDef) and {b.id if isinstance(b, ast.Name) else getattr(b, "attr", "") for b in n.bases} & known:
            known.add(n.name)
            out.append(n.name)
    return out


def add_block(script, exe):
    """Makes the block at the end of the file (again). The work is done in a copy next to it (what the script reads is named
    from there), and the file is written once: an editor that follows it must not see it without its block."""
    script = Path(script)
    raw = script.read_bytes().decode("utf-8")
    text = without_block(raw.lstrip("\ufeff").replace("\r\n", "\n")).rstrip("\n") + "\n"
    work = script if script.stem.endswith(".tmp") else script.with_name(script.stem + ".tmp.py")  # (the updater's is a copy)
    try:
        write(work, text)  # (without the old block: ManimCpp would answer from it)
        done, notes = with_block(work, text, exe)
    finally:
        if work != script and work.exists():
            work.unlink()
    if raw.startswith("\ufeff"):
        done = "\ufeff" + done
    if done != raw.replace("\r\n", "\n"):
        write(script, done, "\r\n" if "\r\n" in raw else "\n")
    return notes


def with_block(script, text, exe):
    if reads_as_it_is(script, exe):
        return text, []
    scenes, notes = {}, []
    for name in scene_names(text):
        scenes[name] = flatten(script, name, exe)
        notes += scenes[name]["notes"]
    data = base64.b64encode(zlib.compress(json.dumps({"scenes": scenes}, separators=(",", ":")).encode("utf-8"), 9)).decode()
    lines = [data[k:k + 116] for k in range(0, len(data), 116)]
    return text + "\n\n" + f"{BLOCK_BEGIN}: ManimCpp opens this file from here, without Python. It counts as long as the text above is\n" \
        "# unchanged; after a change ManimCpp runs the script with Python once, or use File > Manimize again. Manim ignores it.\n" \
        f"# 1 {checksum(text):08x}\n" + "\n".join("# " + l for l in lines) + f"\n{BLOCK_END}\n", notes


def write(path, text, end="\n"):
    # (not Path.write_text(newline=...): that needs Python 3.10, and macOS' own Python is 3.9)
    with open(path, "w", encoding="utf-8", newline=end) as f:
        f.write(text)


def main():
    ap = argparse.ArgumentParser(description="Writes scene_manimized.py and scene_value_updater.py next to scene.py")
    ap.add_argument("script")
    ap.add_argument("--manimcpp", required=True, help="the manimcpp program")
    ap.add_argument("--force", action="store_true", help="replace the two files when they are there already")
    args = ap.parse_args()
    for s in (sys.stdout, sys.stderr):
        if hasattr(s, "reconfigure"):
            s.reconfigure(encoding="utf-8")
    exe = str(Path(args.manimcpp).resolve())
    script = Path(args.script).resolve()
    flat.ENGINE.exe = exe
    try:
        PROGRAM_NOTE.parent.mkdir(exist_ok=True)
        write(PROGRAM_NOTE, exe + "\n")
    except OSError:
        pass  # (the updater then says that it did not find ManimCpp)
    if VALUES_BEGIN in script.read_text(encoding="utf-8-sig"):  # manimized already: only the block
        notes = add_block(script, exe)
        print("updated: " + str(script))
    else:
        m = Manimizer(script)
        scene, updater = script.with_name(m.scene_name()), script.with_name(m.updater_name())
        there = [p.name for p in (scene, updater) if p.exists()]
        if there and not args.force:
            print("exists: " + " and ".join(there) + " (run the value updater for new numbers; --force writes both files anew, "
                  "without your changes in them)")
            print("result: exists")
            return
        m.capture(script.parent)
        texts = m.build()
        if texts is None and reads_as_it_is(script, exe):
            print("Nothing to do: ManimCpp opens this script without Python as it is.")
            print("result: nothing")
            return
        if texts is None:  # nothing to write in, but Python was needed to read it: the script with the block
            write(scene, m.src)
            finish(m.notes + add_block(scene, exe), scene)
            return
        env = dict(flat.sys.modules["__flatten__"].__dict__)
        settings = {n: literal(env[n]) for n in m.settings}
        write(scene, texts[0].replace("\0", values_text(settings, m.values).replace("\nclass Values:\n", f"\nclass {m.klass}:\n", 1)))
        write(updater, texts[1])
        r = subprocess.run([sys.executable, str(updater), "--check"], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, cwd=str(script.parent))
        notes = m.notes
        if r.returncode != 0:
            said = r.stdout.decode("utf-8", "replace").strip().split("\n")[-1]
            notes.append(f"{updater.name} does not give the same values: {said}" + (" (random numbers without a seed?)" if "not what" in said else ""))
        try:
            notes += add_block(scene, exe)
        except SystemExit as e:
            notes.append(f"ManimCpp could not run {scene.name} ({str(e).replace('manimize: ', '')}); it may still be right for Manim")
        finish(notes, scene, updater)
        return
    finish(notes)


def finish(notes, *written):
    for p in written:
        print("written: " + str(p))
    for n in dict.fromkeys(notes):
        print("note: " + n)
    print("result: done")


def reads_as_it_is(script, exe):
    """ManimCpp's importer reads the script without running it."""
    with tempfile.TemporaryDirectory(prefix="manimize_") as d:
        r = subprocess.run([exe, "import", str(script), d + "/p.json"], stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                           env=dict(os.environ, MANIMCPP_NO_PYTHON="1"), cwd=d)
        return r.returncode == 0 and b"kept as Python" not in r.stdout


if __name__ == "__main__":
    main()
