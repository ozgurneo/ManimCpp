#!/usr/bin/env python3
"""
sync_manim.py - Read the installed Manim Community Edition and write its public
API (every Mobject and Animation class, their constructor parameters with types
and defaults, rate functions, colors and constants) to data/manim_api.json.

ManimCpp loads that file at startup to:
  * build parameter editors for every Manim class (native C++ ones and the ones
    that are not yet ported, which are then rendered through Python Manim),
  * take default values from the real Manim, so default changes are picked up,
  * show a coverage report of what is already implemented natively in C++.

If a previous manim_api.json exists, a change report (new / removed classes,
added / removed / changed parameters) is written to data/manim_api_changes.json.

Usage:
    python tools/sync_manim.py [--out data/manim_api.json]
    python tools/sync_manim.py --upgrade      # pip install -U manim first
"""
import argparse
import enum
import inspect
import json
import math
import re
import os
import subprocess
import sys
import warnings
from pathlib import Path

warnings.filterwarnings("ignore")


def upgrade_manim():
    subprocess.check_call([sys.executable, "-m", "pip", "install", "-U", "manim"])


def to_jsonable(value, depth=0):
    """Convert a default value into JSON, or return None (+ repr) if impossible."""
    import numpy as np
    from manim.utils.color import ManimColor

    if depth > 4:
        raise TypeError
    if value is None or isinstance(value, (bool, int, str)):
        return value
    if isinstance(value, float):
        if math.isnan(value) or math.isinf(value):
            raise TypeError
        return value
    if isinstance(value, ManimColor):
        return value.to_hex()
    if isinstance(value, enum.Enum):
        return str(value.value) if not isinstance(value.value, (int, float, str)) else value.value
    if isinstance(value, np.ndarray):
        return [to_jsonable(v, depth + 1) for v in value.tolist()]
    if isinstance(value, (np.floating, np.integer)):
        return value.item()
    if isinstance(value, (list, tuple)):
        return [to_jsonable(v, depth + 1) for v in value]
    if isinstance(value, dict):
        return {str(k): to_jsonable(v, depth + 1) for k, v in value.items()}
    raise TypeError


def classify(param, default):
    """Guess an editor kind for a parameter from its annotation, name and default."""
    ann = "" if param.annotation is inspect.Parameter.empty else str(param.annotation)
    name = param.name.lower()
    a = ann.lower()
    if param.kind == inspect.Parameter.VAR_POSITIONAL:
        if "mobject" in a or name in ("mobjects", "animations", "vmobjects", "submobjects"):
            return "mobject_list"
        if "str" in a or name in ("tex_strings", "text_strings", "texts"):
            return "string_list"
        return "point_list" if "point" in a or name in ("vertices", "points") else "python"
    if param.kind == inspect.Parameter.VAR_KEYWORD:
        return "kwargs"
    if "dict" in a or isinstance(default, dict):
        return "python"
    if isinstance(default, (tuple, list)) and default and all(isinstance(v, (int, float)) for v in default):
        return "float_list"
    if hasattr(default, "shape") and getattr(default, "shape", None) == (3,):
        return "vec3"
    if "color" in name or "parsablemanimcolor" in a.replace("_", ""):
        return "color"
    if name == "rate_func" or "ratefunction" in a.replace("_", "").lower():
        return "rate_func"
    if isinstance(default, bool) or a in ("bool", "<class 'bool'>"):
        return "bool"
    if "float" in a and "sequence" not in a and "tuple" not in a and "point" not in a:
        return "float"
    if isinstance(default, int) and not isinstance(default, bool):
        return "int"
    if isinstance(default, float) or a in ("float", "<class 'float'>"):
        return "float"
    if isinstance(default, str) or a in ("str", "<class 'str'>"):
        return "string"
    if "mobject" in a and "sequence" not in a and "iterable" not in a:
        return "mobject"
    if "point3d" in a.replace("_", "").lower() or "vector3d" in a.replace("_", "").lower():
        return "vec3"
    if hasattr(default, "shape") and getattr(default, "shape", None) == (3,):
        return "vec3"
    if "int" in a:
        return "int"
    if "float" in a:
        return "float"
    return "python"


def describe_class(cls):
    try:
        sig = inspect.signature(cls.__init__)
    except (TypeError, ValueError):
        return None
    params = []
    for p in list(sig.parameters.values())[1:]:
        default = None if p.default is inspect.Parameter.empty else p.default
        entry = {
            "name": p.name,
            "kind": classify(p, default),
            "required": p.default is inspect.Parameter.empty
            and p.kind not in (inspect.Parameter.VAR_POSITIONAL, inspect.Parameter.VAR_KEYWORD),
            "positional_only": p.kind == inspect.Parameter.POSITIONAL_ONLY,
            "variadic": p.kind == inspect.Parameter.VAR_POSITIONAL,
            "annotation": "" if p.annotation is inspect.Parameter.empty else str(p.annotation),
        }
        if p.default is not inspect.Parameter.empty:
            try:
                entry["default"] = to_jsonable(p.default)
            except TypeError:
                pass
            # strip memory addresses so reprs are stable between runs
            entry["default_repr"] = re.sub(r" at 0x[0-9a-fA-F]+", "", repr(p.default))[:200]
        params.append(entry)
    doc = inspect.getdoc(cls) or ""
    return {
        "module": cls.__module__,
        "bases": [b.__name__ for b in cls.__mro__[1:] if b.__name__ != "object"],
        "abstract": inspect.isabstract(cls),
        "doc": doc.split("\n\n")[0].replace("\n", " ")[:400],
        "params": params,
    }


def collect():
    import manim
    from manim import Animation, Mobject
    from manim.utils import rate_functions as rf
    from manim.utils.color import ManimColor

    api = {
        "manim_version": manim.__version__,
        "python_version": sys.version.split()[0],
        "mobjects": {},
        "animations": {},
        "rate_functions": [],
        "colors": {},
        "constants": {},
    }
    for name in sorted(dir(manim)):
        obj = getattr(manim, name)
        if inspect.isclass(obj):
            if issubclass(obj, Animation):
                d = describe_class(obj)
                if d:
                    api["animations"][name] = d
            elif issubclass(obj, Mobject):
                d = describe_class(obj)
                if d:
                    api["mobjects"][name] = d
        elif isinstance(obj, ManimColor) and name.isupper():
            api["colors"][name] = obj.to_hex()

    for name, fn in inspect.getmembers(rf, inspect.isfunction):
        if name.startswith("_") or fn.__module__ != rf.__name__:
            continue
        try:
            params = list(inspect.signature(fn).parameters)
        except (TypeError, ValueError):
            continue
        if params and params[0] == "t" and name not in ("squish_rate_func", "unit_interval", "zero"):
            api["rate_functions"].append(name)

    for const in ("ORIGIN", "UP", "DOWN", "LEFT", "RIGHT", "UL", "UR", "DL", "DR", "IN", "OUT",
                  "PI", "TAU", "DEGREES", "DEFAULT_STROKE_WIDTH", "DEFAULT_FONT_SIZE",
                  "SMALL_BUFF", "MED_SMALL_BUFF", "MED_LARGE_BUFF", "LARGE_BUFF"):
        if hasattr(manim, const):
            try:
                api["constants"][const] = to_jsonable(getattr(manim, const))
            except TypeError:
                pass
    api["frame"] = {"height": float(manim.config.frame_height), "width": float(manim.config.frame_width),
                    "background": manim.config.background_color.to_hex()}
    return api


def diff(old, new):
    changes = {"from_version": old.get("manim_version"), "to_version": new.get("manim_version")}
    for section in ("mobjects", "animations"):
        o, n = old.get(section, {}), new.get(section, {})
        changes[section] = {
            "added": sorted(set(n) - set(o)),
            "removed": sorted(set(o) - set(n)),
            "changed": {},
        }
        for cls in sorted(set(o) & set(n)):
            op = {p["name"]: p for p in o[cls]["params"]}
            np_ = {p["name"]: p for p in n[cls]["params"]}
            c = {}
            if set(np_) - set(op):
                c["params_added"] = sorted(set(np_) - set(op))
            if set(op) - set(np_):
                c["params_removed"] = sorted(set(op) - set(np_))
            dflt = {k: [op[k].get("default_repr"), np_[k].get("default_repr")]
                    for k in set(op) & set(np_) if op[k].get("default_repr") != np_[k].get("default_repr")}
            if dflt:
                c["defaults_changed"] = dflt
            if c:
                changes[section]["changed"][cls] = c
    changes["rate_functions"] = {
        "added": sorted(set(new["rate_functions"]) - set(old.get("rate_functions", []))),
        "removed": sorted(set(old.get("rate_functions", [])) - set(new["rate_functions"])),
    }
    return changes


def main():
    root = Path(__file__).resolve().parent.parent
    ap = argparse.ArgumentParser()
    ap.add_argument("--out", default=str(root / "data" / "manim_api.json"))
    ap.add_argument("--upgrade", action="store_true", help="pip install -U manim before syncing")
    args = ap.parse_args()
    if args.upgrade:
        upgrade_manim()

    out = Path(args.out)
    out.parent.mkdir(parents=True, exist_ok=True)
    api = collect()
    if out.exists():
        try:
            old = json.loads(out.read_text(encoding="utf-8"))
            changes = diff(old, api)
            (out.parent / "manim_api_changes.json").write_text(json.dumps(changes, indent=1), encoding="utf-8")
        except Exception as e:  # noqa: BLE001
            print("warning: could not diff with previous API:", e, file=sys.stderr)
    out.write_text(json.dumps(api, indent=1), encoding="utf-8")
    print(f"Manim {api['manim_version']}: {len(api['mobjects'])} mobjects, {len(api['animations'])} animations, "
          f"{len(api['rate_functions'])} rate functions -> {out}")


if __name__ == "__main__":
    main()
