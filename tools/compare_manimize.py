"""Tests the Manimizer (tools/manimize.py) on small scripts with one difficulty each. Needs a Python with NumPy and SciPy.

    python tools/compare_manimize.py [name ...]      about a minute for all

For each: the flattened manimized scene must be the flattened original (numbers within 1e-4), and the value updater must
leave the scene as it is, also when an editor saved it with a byte order mark and Windows line ends. "----" with a note is
not always a fault: what cannot be converted is listed with its reason. "DIFFERS", "FAILED", "SYNTAX" and "changed" are.
The files are in media/manimize/.
"""
import hashlib, sys, re, subprocess, pathlib, shutil, os, concurrent.futures as cf

# ---- the scripts, one for every fault that was there once: name -> text
H = "from manim import *\nimport numpy as np\nfrom scipy.optimize import curve_fit\nfrom scipy.signal import find_peaks\n\n"
def scene(body, name="S"): return f"class {name}(Scene):\n    def construct(self):\n" + "\n".join("        "+l if l else l for l in body.strip("\n").split("\n")) + "\n"
C = {}
C["semicolon"] = H + scene("p = find_peaks([0,2,0,3,0])[0]; r = 0.5\nself.add(*[Dot([x, r, 0]) for x in p])")
C["trailing_comment"] = H + scene("p = find_peaks([0,2,0,3,0])[0]  # the peaks\nself.add(*[Dot([x, 0, 0]) for x in p])")
C["tabs"] = (H + scene("p = find_peaks([0,2,0,3,0])[0]\nself.add(*[Dot([x, 0, 0]) for x in p])\nfor k in range(2):\n    self.wait(k + 1)")).replace("    ", "\t")
C["values_name"] = H + "Values = 3\n\n" + scene("p = find_peaks([0,2,0,3,0])[0]\nself.add(*[Dot([x, Values / 3, 0]) for x in p])")
C["dunder"] = H + scene("__p = find_peaks([0,2,0,3,0])[0]\nself.add(*[Dot([x, 0, 0]) for x in __p])")
C["updater_names"] = H + "literal = 2.0\nwrite = 1.0\ndef main(a):\n    return find_peaks(np.array(a) * literal)[0] * write\n\n" + scene("found = main([0,2,0,3,0])\nsave = 2 * found\nsys = main([0,5,0,3,0,1,0])\nself.add(*[Dot([x, 0, 0]) for x in found], *[Dot([x, 1, 0]) for x in save], *[Dot([x, 2, 0]) for x in sys])")
C["shuffle_rng"] = H + scene("rng = np.random.default_rng(3)\nd = [1, 2, 3, 4, 5]\nrng.shuffle(d)\nself.add(*[Dot([x, k, 0]) for k, x in enumerate(d)])")
C["shuffle_random"] = "import random\n" + H + scene("random.seed(4)\nd = [1, 2, 3, 4, 5]\nrandom.shuffle(d)\nself.add(*[Dot([x, k, 0]) for k, x in enumerate(d)])")
C["shuffle_np"] = H + scene("np.random.seed(4)\nd = [1, 2, 3, 4, 5]\nnp.random.shuffle(d)\ne = np.random.rand(3)\nself.add(*[Dot([x, k, 0]) for k, x in enumerate(d)], *[Dot([x, -1, 0]) for x in e])")
C["mutating_function"] = H + "def fill(xs):\n    n = len(xs)\n    xs.extend(find_peaks([0,2,0,3,0])[0])\n    return n\n\n" + scene("xs = [5]\nn = fill(xs)\nfill(xs)\nself.add(*[Dot([x, n, 0]) for x in xs])")
C["heapq"] = "import heapq\n" + H + scene("h = [5, 1, 4]\nheapq.heapify(h)\nheapq.heappush(h, 0)\nself.add(*[Dot([x, k, 0]) for k, x in enumerate(h)])")
C["seed_kept_random"] = H + scene("np.random.seed(4)\ne = np.random.rand(3)\nfor x in e:\n    self.add(Dot([x, np.random.rand(), 0]))\nf = np.random.rand(2)\nself.add(*[Dot([x, 1, 0]) for x in f])")
C["late_import"] = H + "p = find_peaks([0,2,0,3,0])[0]\nW = float(p[0])\nimport math\n\n" + scene("self.add(*[Dot([x, W + math.sin(1), 0]) for x in p])")
C["setting_path"] = "from pathlib import Path\n" + H + "DATA = Path('num.txt')\nd = np.loadtxt(DATA)\n\n" + scene("self.add(*[Dot([x, 0, 0]) for x in d], Text(DATA.name))")
C["setting_lambda"] = H + "F = lambda x, a: a * x\nxs = np.linspace(0, 1, 5)\npopt, _ = curve_fit(F, xs, 2 * xs)\n\n" + scene("self.add(Dot([F(1.0, popt[0]), 0, 0]))")
C["path_read"] = "from pathlib import Path\n" + H + "d = [float(x) for x in Path('num.txt').read_text().split()]\n\n" + scene("self.add(*[Dot([x, 0, 0]) for x in d])")
C["np_alias"] = "from numpy.random import default_rng\nfrom numpy import loadtxt\nimport numpy as xp\n" + H + scene("d = loadtxt('num.txt')\ne = default_rng(1).normal(size=2)\nf = xp.loadtxt('num.txt')\nself.add(*[Dot([x, 0, 0]) for x in d], *[Dot([x, 1, 0]) for x in e], *[Dot([x, 2, 0]) for x in f])")
C["try_import"] = "from manim import *\nimport numpy as np\ntry:\n    from scipy.signal import find_peaks\nexcept ImportError:\n    find_peaks = None\n\n" + scene("p = find_peaks([0,2,0,3,0])[0]\nself.add(*[Dot([x, 0, 0]) for x in p])")
C["local_import"] = "from manim import *\nimport numpy as np\n\n" + scene("from scipy.signal import find_peaks\np = find_peaks([0,2,0,3,0])[0]\nself.add(*[Dot([x, 0, 0]) for x in p])")
C["local_function"] = H + scene("def peaks(d):\n    return find_peaks(d)[0]\np = peaks([0,2,0,3,0])\nself.add(*[Dot([x, 0, 0]) for x in p])")
C["del_after"] = H + scene("p, info = find_peaks([0,2,0,3,0])\nq = p * 2\ndel info, p\nself.add(*[Dot([x, 0, 0]) for x in q])")
C["large_offset"] = H + scene("p = find_peaks([0,2,0,3,0])[0] * 1e-6 + 1550.0\nself.add(*[Dot([(x - 1550) * 1e6, 0, 0]) for x in p])")
C["timestamps"] = H + scene("p = find_peaks([0,2,0,3,0])[0] + 1700000123.0\nself.add(*[Dot([x - 1700000123, 0, 0]) for x in p])")
C["string_array"] = H + scene("p = find_peaks([0,2,0,3,0])[0]\nn = np.array(['a', 'b', 'c', 'd'])[p]\nself.add(*[Text(str(x)) for x in n])")
C["result_object"] = "from scipy.stats import linregress\n" + H + scene("r = linregress([0, 1, 2], [0, 2, 4.1])\nself.add(Dot([r.slope, r.intercept, 0]))")
C["interp"] = "from scipy.interpolate import interp1d\n" + H + scene("f = interp1d([0, 1, 2], [0, 2, 4])\ny = f(1.5)\nself.add(Dot([1.5, y, 0]), Dot([1, f(1), 0]))")
C["points_list"] = H + scene("ax = Axes(x_range=[0, 5], y_range=[0, 5])\npts = []\nfor k in range(3):\n    pts.append(ax.c2p(k, k))\nq = find_peaks([p[0] for p in pts] + [-9])[0]\nself.add(ax, *[Dot([x, 0, 0]) for x in q])")
C["needs_drawing"] = H + scene("n = 3\nc = Circle()\nif c.get_width() > 1:\n    n = 5\np = find_peaks([0, 2, 0, n, 0])[0]\nm = find_peaks([0, 2, 0])[0]\nself.add(c, *[Dot([x, 0, 0]) for x in p], *[Dot([x, 1, 0]) for x in m])")
C["two_scenes"] = H + "D = find_peaks([0,2,0,3,0])[0]\n\n" + scene("p = find_peaks([0,2,0,3,0])[0]\nself.add(*[Dot([x, 0, 0]) for x in p])", "A") + "\n\n" + scene("self.add(Square())", "B") + "\n\n" + scene("p = find_peaks([0,2,0,3,0,1,0])[0]\nself.add(*[Dot([x, 0, 0]) for x in p], Dot([D[0], 2, 0]))", "Cc") + "\n\nclass E(Cc):\n    pass\n"
C["reused_name"] = H + scene("x = find_peaks([0,2,0,3,0])[0]\nself.add(*[Dot([v, 0, 0]) for v in x])\nx = find_peaks([0,2,0])[0]\nself.add(*[Dot([v, 1, 0]) for v in x])\nx = x + find_peaks([0,2,0])[0]\nself.add(*[Dot([v, 2, 0]) for v in x])")
C["multiline_string"] = H + scene('def f():\n    pass\nt = len("""ab\n        cd""") + find_peaks([0,2,0,3,0])[0]\nself.add(*[Dot([v / 10, 0, 0]) for v in t])')
C["alias"] = H + scene("a = [1, 2]\nb = a\nb.extend(find_peaks([0,2,0,3,0])[0])\nself.add(*[Dot([v, 0, 0]) for v in a])")
C["global_state"] = H + "LOG = []\ndef fit(d):\n    r = find_peaks(d)[0]\n    LOG.append(len(r))\n    return r\n\n" + scene("p = fit([0,2,0,3,0])\nq = fit([0,2,0])\nself.add(*[Dot([v, 0, 0]) for v in p], *[Dot([k, v, 0]) for k, v in enumerate(LOG)])")
C["class_attribute"] = H + "class S(Scene):\n    data = np.loadtxt('num.txt')\n    def construct(self):\n        self.add(*[Dot([v, 0, 0]) for v in self.data])\n"
C["self_attribute"] = H + scene("self.d = find_peaks([0,2,0,3,0])[0]\nself.d2 = self.d * 2\nself.add(*[Dot([v, 0, 0]) for v in self.d], *[Dot([v, 1, 0]) for v in self.d2])")
C["bom_crlf"] = "\ufeff" + (H + scene("p = find_peaks([0,2,0,3,0])[0]\nself.add(*[Dot([x, 0, 0]) for x in p], Text('üğ'))")).replace("\n", "\r\n")
C["no_import_above"] = "import numpy as np\nd = np.loadtxt('num.txt')\nfrom manim import *\n\n" + scene("self.add(*[Dot([x, 0, 0]) for x in d])")
C["plain_updater"] = H + "xs = np.linspace(0, 3, 30)\nys = np.sin(xs) + np.random.default_rng(0).normal(0, 0.1, 30)\ndef model(x, a, b):\n    return a * np.sin(b * x)\npopt, pcov = curve_fit(model, xs, ys, p0=[1, 1])\n\n" + scene("t = ValueTracker(0)\nax = Axes(x_range=[0, 3], y_range=[-1, 1])\nc = ax.plot(lambda x: model(x, *popt), color=RED)\nd = Dot()\nd.add_updater(lambda m: m.move_to(ax.c2p(t.get_value(), model(t.get_value(), *popt))))\nself.add(ax, c, d)\nself.play(t.animate.set_value(3), run_time=1)")
C["annotated"] = H + scene("p: np.ndarray = find_peaks([0,2,0,3,0])[0]\nself.add(*[Dot([x, 0, 0]) for x in p])")
C["loop_compute"] = H + scene("res = {}\nfor name, d in {'a': [0,2,0], 'b': [0,1,0,1,0]}.items():\n    # a comment\n    res[name] = find_peaks(d)[0]\nself.add(*[Dot([v, k, 0]) for k, (n, vs) in enumerate(res.items()) for v in vs])")
C["pyplot"] = "import json\n" + H + scene("p = find_peaks([0,2,0,3,0])[0]\nprint(json.dumps({'a': 1}))\nself.add(*[Dot([x, 0, 0]) for x in p])")
C["helper_method"] = H + "class S(Scene):\n    def peaks(self, d):\n        return find_peaks(d)[0]\n    def construct(self):\n        p = self.peaks([0,2,0,3,0])\n        self.add(*[Dot([x, 0, 0]) for x in p])\n"

C["star_unpack"] = H + scene("(a, b), *c = [find_peaks([0,2,0,3,0])[0], 5, 6]\nself.add(Dot([a, b, 0]), *[Dot([v, 1, 0]) for v in c])")
C["if_block"] = H + scene("if len('ab') == 2:\n    p = find_peaks([0,2,0,3,0])[0]\nelse:\n    p = [9]\nself.add(*[Dot([x, 0, 0]) for x in p])")
C["with_open"] = "import csv\n" + H + scene("with open('num.txt') as f:\n    rows = [float(r[0]) for r in csv.reader(f)]\nself.add(*[Dot([x, 0, 0]) for x in rows])")
C["decorated"] = "import functools\n" + H + "@functools.lru_cache(maxsize=None)\ndef fit(n):\n    # comment\n    return find_peaks([0, n, 0])[0]\n\n" + scene("p = fit(4)\nself.add(*[Dot([x, 0, 0]) for x in p])")
C["one_line_construct"] = H + "class S(Scene):\n    def construct(self): p = find_peaks([0,2,0,3,0])[0]; self.add(*[Dot([x, 0, 0]) for x in p])\n"
C["only_computes"] = H + "class A(Scene):\n    def construct(self):\n        p = find_peaks([0,2,0,3,0])[0]\n\n" + scene("p = find_peaks([0,2,0,3,0])[0]\nself.add(*[Dot([x, 0, 0]) for x in p])")
C["future_docstring"] = '"""Doc."""\nfrom __future__ import annotations\n' + H + scene("p = find_peaks([0,2,0,3,0])[0]\nself.add(*[Dot([x, 0, 0]) for x in p])")
C["non_ascii"] = H + scene("ölçüm = find_peaks([0,2,0,3,0])[0]; ş = 'çğ'  # açıklama\nself.add(*[Dot([x, 0, 0]) for x in ölçüm], Text(ş))")
C["subscript_setting"] = H + "CFG = {'h': 1}\nCFG['h'] = 2\nP = find_peaks([0,CFG['h'],0])[0]\n\n" + scene("self.add(*[Dot([x, CFG['h'], 0]) for x in P])")
C["setting_twice"] = H + "N = 2\nP = find_peaks([0,N,0])[0]\nM = N * 3\nN = 5\nQ = find_peaks([0,0,N,0])[0]\n\n" + scene("self.add(*[Dot([x, N, 0]) for x in P], *[Dot([x, M, 0]) for x in Q])")
C["class_object"] = H + "class Fit:\n    def __init__(self, d):\n        self.p = find_peaks(d)[0]\n\n" + scene("f = Fit([0,2,0,3,0])\np = f.p\nself.add(*[Dot([x, 0, 0]) for x in p])")
C["global_stmt"] = H + "K = 1\ndef bump():\n    global K\n    K += 1\n    return find_peaks([0, K, 0])[0]\n\n" + scene("p = bump()\nself.add(*[Dot([x, K, 0]) for x in p])")
C["mixed_loop"] = H + scene("p = find_peaks([0,2,0,3,0])[0]\nxs = []\ng = VGroup()\nfor v in p:\n    xs.append(float(v))\n    g.add(Dot([v, 0, 0]))\ns = find_peaks(xs + [9, 0])[0]\nself.add(g, *[Dot([v, 1, 0]) for v in s])")
C["rng_shared"] = H + scene("rng = np.random.default_rng(3)\nn = rng.normal(size=3)\nm = find_peaks(rng.normal(size=9))[0]\nk = rng.integers(0, 5)\nself.add(*[Dot([x, 0, 0]) for x in n], *[Dot([x, k, 0]) for x in m])")
C["pandas_like"] = H + "from scipy.stats import describe\n" + scene("r = describe([1, 2, 4])\nm, v = r.mean, r.variance\nself.add(Dot([m, v, 0]))")
C["loop_variable_after"] = H + scene("best = None\nfor w in (1, 2, 3):\n    p = find_peaks([0, w, 0, 5 - w, 0])[0]\n    if best is None or len(p) > len(best):\n        best = p\nself.add(*[Dot([x, w, 0]) for x in best])")


# ---- the test
repo = pathlib.Path(__file__).resolve().parent.parent
here = repo / "media" / "manimize"
exe = str(next((p for p in (repo / "build/Release/manimcpp.exe", repo / "build/manimcpp") if p.exists()), "manimcpp"))
PY = sys.executable
num = re.compile(r"-?\d+\.?\d*(?:e[-+]?\d+)?")
def sh(cmd, cwd): 
    r = subprocess.run(cmd, cwd=cwd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=120); return r.returncode, r.stdout.decode("utf-8","replace").replace("\r","")
def flat(f, name, d, tag):
    rc, o = sh([PY, str(repo/"tools/flatten_manim.py"), f, "-o", tag, "--baked", tag+".json", "--scene", name, "--manimcpp", exe], d)
    if rc: return "FAIL " + (o.strip().split("\n") or [""])[-1]
    return "\n".join(l for l in (d/tag).read_text(encoding="utf-8").split("\n") if not l.lstrip().startswith("#")) + re.sub(r"baked\('\w+'", "baked(", (d/(tag+".json")).read_text(encoding="utf-8"))
def same(a, b):
    a, b = [re.sub(r"'?(?<![.\w])[0-9a-f]{16,}\b'?", "H", x) for x in (a, b)]
    if num.sub("N", a) != num.sub("N", b): return False
    return all(abs(float(x)-float(y)) <= 1e-4*max(1, abs(float(x))) for x, y in zip(num.findall(a), num.findall(b)))
def one(k):
    src = C[k]; d = here/"run"/k; shutil.rmtree(d, ignore_errors=True); d.mkdir(parents=True)
    with open(d/"s.py", "w", encoding="utf-8", newline="") as f: f.write(src)
    (d/"num.txt").write_text("1\n2\n3.5\n")
    out = []
    rc, o = sh([PY, str(repo/"tools/manimize.py"), "s.py", "--manimcpp", exe], d)
    notes = [l for l in o.strip().split("\n") if l.startswith("note")]
    if rc: return k, ["MANIMIZE FAILED: " + o.strip().split("\n")[-1]]
    m = d/"s_manimized.py"
    if not m.exists(): return k, ["no file: " + o.strip()]
    t = m.read_text(encoding="utf-8")
    top = t.split("\n# >>> manimcpp")[0]
    try: compile(top.lstrip("\ufeff"), "m", "exec")
    except SyntaxError as e: out.append("SYNTAX " + str(e))
    for w in ("scipy","random","loadtxt","read_text","heapq"):
        if re.search(w, top): out.append("still has " + w)
    if "loadtxt" not in top and "read_text" not in top: os.rename(d/"num.txt", d/"num.tmp")
    for name in re.findall(r"^class (\w+)\((?:Scene|Cc)\)", src, re.M):
        b = flat("s_manimized.py", name, d, "b.txt")
        if (d/"num.tmp").exists(): os.rename(d/"num.tmp", d/"num.txt")
        key = here/"orig"/(hashlib.sha1((src+name+(repo/"tools/flatten_manim.py").read_text(encoding="utf-8")).encode()).hexdigest()+".txt")
        if key.exists(): a = key.read_text(encoding="utf-8")
        else:
            a = flat("s.py", name, d, "a.txt"); key.parent.mkdir(exist_ok=True); key.write_text(a, encoding="utf-8")
        if a.startswith("FAIL"): out.append(f"{name} original: {a}")
        elif b.startswith("FAIL"): out.append(f"{name} manimized: {b}")
        elif not same(a, b): out.append(f"{name} DIFFERS")
    if (d/"num.tmp").exists(): os.rename(d/"num.tmp", d/"num.txt")
    u = d/"s_value_updater.py"
    if u.exists():
        before = m.read_bytes()
        eol = lambda b: b.replace(b"\r\n", b"\n").replace(b"\n", b"\r\n")
        m.write_bytes(re.sub(rb"(\nclass Values\d?:)\n", rb"\1 \n", b"\xef\xbb\xbf" + before).replace(b"\n", b"\r\n"))
        rc, o = sh([PY, u.name], d)
        if rc: out.append(f"updater rc {rc}: " + o.strip().split("\n")[-1])
        if m.read_bytes() != b"\xef\xbb\xbf" + eol(before): out.append("updater changed the file")
        m.write_bytes(before)
    else: out.append("no updater")
    return k, out + notes
if __name__ == "__main__":
    ks = sys.argv[1:] or list(C)
    sys.stdout.reconfigure(encoding="utf-8")
    with cf.ThreadPoolExecutor(os.cpu_count() or 4) as ex:
        bad = 0
        for k, o in ex.map(one, ks):
            print(("ok   " if not o else "---- ") + k); bad += bool(o)
            for l in o: print("       " + l[:260])
