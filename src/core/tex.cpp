#include "tex.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <future>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <random>
#include <set>
#include <sstream>
#include <stdexcept>
#include <thread>

#ifndef _WIN32
#include <cerrno>
#include <spawn.h>
#include <sys/wait.h>
extern char** environ;
#endif

#include "expr.h"
#include "geometry.h"
#include "svg.h"
#include "tex_fonts.h"

namespace mc {

std::string& tex_directory() {
    static std::string dir = "media/Tex";
    return dir;
}

namespace {

namespace fs = std::filesystem;

std::string hash16(const std::string& s) {  // FNV-1a
    unsigned long long h = 1469598103934665603ULL;
    for (unsigned char c : s) { h ^= c; h *= 1099511628211ULL; }
    char buf[20];
    std::snprintf(buf, sizeof buf, "%016llx", h);
    return buf;
}

int run_in_dir(const std::string& dir, const std::string& command) {
#ifdef _WIN32
    return std::system(("\"cd /d \"" + dir + "\" && " + command + " >NUL 2>&1\"").c_str());
#else
    // Not std::system: on macOS it lets only one thread at a time run a command, so formulas that are compiled on
    // eight threads (compile_all) were compiled one after the other all the same. posix_spawn starts the same shell
    // with the same line and has no such lock; the value returned is what system() returns (0: the command succeeded).
    std::string line = "cd '" + dir + "' && " + command + " >/dev/null 2>&1";
    char sh[] = "sh", c[] = "-c";
    char* argv[] = {sh, c, &line[0], nullptr};
    pid_t pid = 0;
    if (posix_spawn(&pid, "/bin/sh", nullptr, nullptr, argv, environ) != 0) return -1;
    int status = 0;
    while (waitpid(pid, &status, 0) < 0)
        if (errno != EINTR) return -1;
    return status;
#endif
}

std::string read_file(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

// A suffix no other thread or process uses, for files that are being written.
std::string unique_suffix() {
    static const std::string process = [] {
        std::random_device rd;
        return hash16(std::to_string(rd()) + " " + std::to_string(rd()) + " " +
                      std::to_string(std::chrono::system_clock::now().time_since_epoch().count()));
    }();
    static std::atomic<unsigned> next{0};
    return "_tmp" + process + "n" + std::to_string(next++);
}

// Gives a finished file its final name, in one step: another thread or process sees the whole file or none. On Windows this
// fails while a program (a virus scanner, a reader of the old file) has one of them open, so it is tried a few times.
bool publish_file(const fs::path& from, const fs::path& to) {
    std::error_code ec;
    for (int i = 0; i < 7; ++i) {  // about 1.3 s in all: a scanner has much to do when several formulas are compiled at once
        if (i) std::this_thread::sleep_for(std::chrono::milliseconds(10 << i));
        fs::rename(from, to, ec);
        if (!ec) return true;
    }
    fs::remove(from, ec);
    return false;
}

// Writes a file that other threads or processes may be reading; nothing happens when it has this text already.
void write_shared_file(const fs::path& path, const std::string& text) {
    std::error_code ec;
    if (fs::exists(path, ec) && read_file(path) == text) return;
    fs::path tmp = path;
    tmp += unique_suffix();
    { std::ofstream f(tmp, std::ios::binary); f << text; }
    publish_file(tmp, path);
}

// Results made once per key and shared by the threads. A key is made outside the lock, by the first thread that asks for it;
// the others that want the same key wait for that one, all other keys go on. The results are shared pointers, so clearing a
// full cache takes nothing away from a thread that still uses one. What `make` throws goes to everyone waiting and is not kept.
template <class T>
class OnceCache {
public:
    explicit OnceCache(size_t limit) : limit_(limit) {}
    template <class Make>
    std::shared_ptr<const T> get(const std::string& key, Make make) {
        std::promise<std::shared_ptr<const T>> promise;
        std::shared_future<std::shared_ptr<const T>> found;
        {
            std::lock_guard<std::mutex> lock(mu_);
            auto it = entries_.find(key);
            if (it != entries_.end()) found = it->second;
            else {
                if (entries_.size() >= limit_)  // the entries in the making stay: nobody may start them a second time
                    for (auto e = entries_.begin(); e != entries_.end();)
                        e = e->second.wait_for(std::chrono::seconds(0)) == std::future_status::ready ? entries_.erase(e) : std::next(e);
                entries_.emplace(key, promise.get_future().share());
            }
        }
        if (found.valid()) return found.get();
        try {
            std::shared_ptr<const T> value = std::make_shared<const T>(make());
            promise.set_value(value);
            return value;
        } catch (...) {
            {
                std::lock_guard<std::mutex> lock(mu_);
                entries_.erase(key);
            }
            promise.set_exception(std::current_exception());
            throw;
        }
    }

    bool has(const std::string& key) {
        std::lock_guard<std::mutex> lock(mu_);
        return entries_.count(key) > 0;
    }

private:
    const size_t limit_;
    std::mutex mu_;
    std::map<std::string, std::shared_future<std::shared_ptr<const T>>> entries_;
};

// The first error of a LaTeX log ("! Undefined control sequence." plus the line it points at).
std::string first_tex_error(const fs::path& log) {
    std::istringstream lines(read_file(log));
    std::string l, err;
    while (std::getline(lines, l)) {
        if (!l.empty() && l.back() == '\r') l.pop_back();
        if (err.empty() && !l.empty() && l[0] == '!') err = l.substr(1);
        else if (!err.empty() && l.compare(0, 2, "l.") == 0) { err += "  (" + l + ")"; break; }
    }
    return err;
}

// TexTemplate.get_texcode_for_expression_in_env
std::string tex_source(const std::string& expression, const std::string& environment, const TexTemplate& tpl) {
    std::string body = expression;
    if (!environment.empty()) {
        std::string env = environment;
        if (env.compare(0, 6, "\\begin") == 0) env = env.substr(6);
        if (!env.empty() && env[0] == '{') env = env.substr(1);
        std::string begin = "\\begin{" + env;
        if (begin.back() != '}' && begin.back() != ']') begin += "}";
        std::string end = "\\end{" + env.substr(0, env.find('}')) + "}";
        body = begin + "\n" + expression + "\n" + end;
    }
    std::string out = tpl.body();
    if (tpl.placeholder_text.empty()) return out;
    for (size_t at = out.find(tpl.placeholder_text); at != std::string::npos; at = out.find(tpl.placeholder_text, at + body.size()))
        out.replace(at, tpl.placeholder_text.size(), body);
    return out;
}

struct Compiled {
    std::vector<SvgShape> shapes;  // upright, centred, in TeX points
    Vec3 center;                   // where the SVG had its centre (should_center=False keeps it there)
    std::string error;
};

// The SVG of a tex source: from tex_directory(), or made there with LaTeX and dvisvgm. Everything the programs write gets a
// name of its own (-jobname), so the same formula can be compiled by two processes at once; the .svg gets its name when complete.
std::string compiled_svg(const std::string& key, const std::string& source, const std::string& what, const std::string& compiler,
                         const std::string& format) {
    fs::path dir = fs::u8path(tex_directory());
    fs::create_directories(dir);
    const std::string name = hash16(key);
    const fs::path svg = dir / (name + ".svg");
    if (fs::exists(svg)) return read_file(svg);
    if (format != ".dvi" && format != ".xdv") throw std::runtime_error("output_format " + format + " is not supported (only .dvi and .xdv)");
    for (char ch : compiler)
        if (!std::isalnum((unsigned char)ch)) throw std::runtime_error("unknown tex_compiler '" + compiler + "'");
    write_shared_file(dir / (name + ".tex"), source);
    const std::string d = fs::absolute(dir).u8string(), job = name + unique_suffix();
    const fs::path dvi = dir / (job + format), made = dir / (job + ".svg"), log = dir / (job + ".log");
    std::error_code ec;
    // tex_file_writing.tex_compilation_command
    std::string flags = compiler == "xelatex" ? (format == ".xdv" ? "-no-pdf " : "") : "-output-format=" + format.substr(1) + " ";
    // "Emergency stop" as the first error is a file LaTeX could not open. MiKTeX says it now and then, for one of its own files,
    // when many run at once (4 of about 400 scripts drawn by four programs): once more, then it is an error.
    for (int again = 0; again < 2; ++again) {
        run_in_dir(d, compiler + " -interaction=batchmode " + flags + "-halt-on-error -jobname=" + job + " " + name + ".tex");
        if (fs::exists(dvi) || first_tex_error(log).find("Emergency stop") == std::string::npos) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
    }
    if (!fs::exists(dvi)) {
        std::string err = first_tex_error(log);
        if (fs::exists(log, ec)) publish_file(log, dir / (name + ".log"));  // kept, to look the error up
        for (auto ext : {".aux", ".pdf"}) fs::remove(dir / (job + ext), ec);
        throw std::runtime_error(err.empty() ? "LaTeX did not run (is `" + compiler + "` on PATH?): " + what : "LaTeX:" + err + " in " + what);
    }
    run_in_dir(d, "dvisvgm --page=1 --no-fonts --verbosity=0 --output=" + job + ".svg " + job + format);
    for (auto ext : {".dvi", ".xdv", ".aux", ".log"}) fs::remove(dir / (job + ext), ec);
    for (auto ext : {".aux", ".log"}) fs::remove(dir / (name + ext), ec);  // of an earlier failure
    if (!fs::exists(made)) throw std::runtime_error("dvisvgm did not write an SVG (is `dvisvgm` on PATH?): " + what);
    std::string text = read_file(made);
    publish_file(made, svg);
    return text;
}

// tex source -> outlines. Errors are remembered too, so a broken formula is not compiled for every frame.
std::shared_ptr<const Compiled> compile(const std::string& source, const std::string& what, const std::string& compiler = "latex",
                                        const std::string& format = ".dvi") {
    static OnceCache<Compiled> cache(2048);
    const bool plain = compiler == "latex" && format == ".dvi";
    const std::string key = plain ? source : compiler + "\n" + format + "\n" + source;
    if (auto* recorder = TexRecorder::current()) {
        std::error_code ec;
        if (!cache.has(key) && !fs::exists(fs::u8path(tex_directory()) / (hash16(key) + ".svg"), ec)) {
            recorder->wanted.push_back({source, what, compiler, format});
            return std::make_shared<const Compiled>();
        }
    }
    return cache.get(key, [&] {
        Compiled c;
        try {
            c.shapes = parse_svg(compiled_svg(key, source, what, compiler, format));
            auto all = VMobject::make("VGroup");
            for (auto& s : c.shapes) all->add(s.mob);
            all->rotate(PI, RIGHT);  // SVG's y axis points down
            for (auto& s : c.shapes) for (auto& p : s.mob->points) p.z = 0;
            c.center = all->get_center();
            all->move_to(ORIGIN);
        } catch (std::exception& e) {
            c.shapes.clear();
            c.error = e.what();
        }
        return c;
    });
}

}  // namespace

static thread_local TexRecorder* t_recorder = nullptr;
TexRecorder::TexRecorder(bool all_digits) : digits(all_digits), before_(t_recorder) { t_recorder = this; }
TexRecorder::~TexRecorder() { t_recorder = before_; }
TexRecorder* TexRecorder::current() { return t_recorder; }

void compile_all(const std::vector<TexRequest>& formulas) {
    std::vector<const TexRequest*> todo;
    std::set<std::string> seen;
    for (auto& f : formulas) if (seen.insert(f.compiler + "\n" + f.format + "\n" + f.source).second) todo.push_back(&f);
    if (todo.empty()) return;
    std::atomic<size_t> next{0};
    auto work = [&] {  // (compile keeps the error of a formula that is wrong; nothing is thrown for it)
        for (size_t i; (i = next++) < todo.size();) {
            try { compile(todo[i]->source, todo[i]->what, todo[i]->compiler, todo[i]->format); } catch (...) {}
        }
    };
    const size_t n = std::min<size_t>({todo.size(), std::max(1u, std::thread::hardware_concurrency()), 8});
    std::vector<std::thread> pool;
    for (size_t k = 1; k < n; ++k) {
        try { pool.emplace_back(work); } catch (std::exception&) { break; }
    }
    work();
    for (auto& t : pool) t.join();
}

namespace {

// MathTex._split_double_braces: "{{ a }} + {{ b }}" is three strings
std::vector<std::string> split_double_braces(const std::string& t) {
    std::vector<std::string> segments;
    std::string current;
    bool inside = false;
    int depth = 0;
    for (size_t i = 0; i < t.size();) {
        if (t[i] == '\\' && i + 1 < t.size() && (t[i + 1] == '\\' || t[i + 1] == '{' || t[i + 1] == '}')) {
            current += t.substr(i, 2);
            i += 2;
            continue;
        }
        if (!inside) {
            if (t.compare(i, 2, "{{") == 0 && (i == 0 || std::isspace((unsigned char)t[i - 1]))) {
                segments.push_back(current);
                current.clear();
                inside = true;
                depth = 0;
                i += 2;
            } else current += t[i++];
        } else if (t[i] == '{') { ++depth; current += t[i++]; }
        else if (t[i] == '}' && depth == 0 && t.compare(i, 2, "}}") == 0) {
            segments.push_back(current);
            current.clear();
            inside = false;
            i += 2;
        } else if (t[i] == '}') { --depth; current += t[i++]; }
        else current += t[i++];
    }
    segments.push_back(current);
    return segments;
}

size_t count(const std::string& s, const std::string& what) {
    size_t n = 0;
    for (size_t p = s.find(what); p != std::string::npos; p = s.find(what, p + what.size())) ++n;
    return n;
}

std::string strip(std::string s) {
    while (!s.empty() && std::isspace((unsigned char)s.back())) s.pop_back();
    size_t b = 0;
    while (b < s.size() && std::isspace((unsigned char)s[b])) ++b;
    return s.substr(b);
}

bool ends_with(const std::string& s, const char* suffix) {
    size_t n = std::strlen(suffix);
    return s.size() >= n && s.compare(s.size() - n, n, suffix) == 0;
}

// the pieces after every occurrence of `what` that start with one of `delimiters` (num_lefts / num_rights)
size_t delimited_count(const std::string& tex, const std::string& what, const char* delimiters) {
    size_t n = 0;
    for (size_t p = tex.find(what); p != std::string::npos; p = tex.find(what, p + what.size())) {
        size_t after = p + what.size();
        if (after < tex.size() && std::strchr(delimiters, tex[after])) ++n;
    }
    return n;
}

std::string replace_all(std::string s, const std::string& from, const std::string& to) {
    for (size_t p = s.find(from); p != std::string::npos; p = s.find(from, p + to.size())) s.replace(p, from.size(), to);
    return s;
}

// SingleStringMathTex._get_modified_expression / _modify_special_strings, applied to the joined string
std::string modified_expression(std::string tex) {
    tex = strip(tex);
    if (tex == "\\over" || tex == "\\overline" || tex == "\\sqrt" || tex == "\\sqrt{" || ends_with(tex, "_") || ends_with(tex, "^") ||
        ends_with(tex, "dot"))
        tex += "{\\quad}";  // the fraction line, the root and the empty script need something
    if (tex == "\\substack") tex = "\\quad";
    if (tex.empty()) tex = "\\quad";
    if (tex.compare(0, 2, "\\\\") == 0) tex = replace_all(tex, "\\\\", "\\quad\\\\");  // files do not start with a line break
    if (delimited_count(tex, "\\left", "(){}[]|.\\") != delimited_count(tex, "\\right", "(){}[]|.\\")) {  // imbalanced \left and \right
        tex = replace_all(tex, "\\left", "\\big");
        tex = replace_all(tex, "\\right", "\\big");
    }
    long lefts = (long)count(tex, "{") - (long)count(tex, "\\{") + (long)count(tex, "\\\\{");
    long rights = (long)count(tex, "}") - (long)count(tex, "\\}") + (long)count(tex, "\\\\}");
    for (; rights > lefts; ++lefts) tex = "{" + tex;
    for (; lefts > rights; ++rights) tex += "}";
    if ((tex.find("\\begin{array}") != std::string::npos) != (tex.find("\\end{array}") != std::string::npos)) tex.clear();  // a stray \begin{array}
    return tex;
}

std::string id_of(int n, bool substring) {
    char buf[32];
    std::snprintf(buf, sizeof buf, "unique%03d%s", n, substring ? "ss" : "");
    return buf;
}

MobPtr build(const std::vector<std::string>& strings, double font_size, const std::string& environment, const std::string& sep,
             const TexColorMap& colors, std::vector<std::string> isolate, const char* type, const Color& base_color,
             const TexTemplate* tex_template, const TexLayout* layout) {
    const TexTemplate tpl = tex_template ? *tex_template : TexTemplate();
    std::vector<std::string> parts;
    for (auto& s : strings)
        for (auto& seg : split_double_braces(s))
            if (!seg.empty()) parts.push_back(seg);
    for (auto& [tex, color] : colors) isolate.push_back(tex);

    // every string, and every isolated substring, is wrapped in an SVG group to find its glyphs again
    std::string joined;
    std::vector<std::pair<std::string, std::string>> matched;  // (tex, group id)
    int ss = 0;
    for (size_t i = 0; i < parts.size(); ++i) {
        std::string id = id_of((int)i, false);
        joined += "\\special{dvisvgm:raw <g id='" + id + "'>}";
        matched.push_back({parts[i], id});
        std::string rest = parts[i];
        while (!rest.empty()) {
            size_t best = std::string::npos, best_len = 0;
            for (auto& sub : isolate) {
                if (sub.empty()) continue;
                size_t p = rest.find(sub);
                if (p != std::string::npos && (p < best || (p == best && sub.size() > best_len))) { best = p; best_len = sub.size(); }
            }
            if (best == std::string::npos) { joined += rest; break; }
            std::string sid = id_of(ss++, true);
            matched.push_back({rest.substr(best, best_len), sid});
            joined += rest.substr(0, best) + "\\special{dvisvgm:raw <g id='" + sid + "'>}" + rest.substr(best, best_len) +
                      "\\special{dvisvgm:raw </g>}";
            rest = rest.substr(best + best_len);
        }
        if (i + 1 < parts.size()) joined += sep;
        joined += "\\special{dvisvgm:raw </g>}";
    }
    std::string shown;
    for (size_t i = 0; i < parts.size(); ++i) shown += (i ? sep : "") + parts[i];
    const std::shared_ptr<const Compiled> compiled =  // held to the end: the cache may drop it meanwhile
        compile(tex_source(modified_expression(joined), environment, tpl), shown, tpl.tex_compiler, tpl.output_format);
    const Compiled& c = *compiled;
    if (!c.error.empty()) throw std::runtime_error(c.error);

    auto m = VMobject::make(type);
    m->tex_string = shown;
    // SVGMobject(fill_opacity=None, stroke_opacity=None): the formula itself has its colour, but nothing visible; get_color() reads it
    m->fill_color = m->stroke_color = base_color;
    m->fill_opacity = m->stroke_opacity = 0;
    m->stroke_width = 0;
    std::vector<MobPtr> glyphs;
    for (auto& s : c.shapes) {
        auto g = s.mob->copy();
        if (layout && !layout->should_center) g->shift(c.center);  // SVGMobject(should_center=False)
        // SingleStringMathTex.init_colors: what LaTeX left black takes the colour of the mobject (`color`, white by default)
        // (color=BLACK: init_colors keeps the stroke colour the glyph had, white, because `stroke_color or color` is not reached)
        if (g->fill_color == Color{0, 0, 0, 1}) { g->fill_color = base_color; g->stroke_color = base_color == Color{0, 0, 0, 1} ? Color{1, 1, 1, 1} : base_color; }
        g->attrs["tex_glyph"] = (double)glyphs.size();  // which glyph of the compiled formula this is (set_color_by_tex finds it again)
        glyphs.push_back(g);
    }
    auto in_group = [&](size_t k, const std::string& id) {
        auto& gs = c.shapes[k].groups;
        return std::find(gs.begin(), gs.end(), id) != gs.end();
    };
    for (size_t i = 0; i < parts.size(); ++i) {
        auto part = VMobject::make("MathTexPart");
        part->tex_string = parts[i];
        part->fill_opacity = 0;  // (a plain VMobject: white, stroke width 4; no keyword reaches it)
        part->stroke_width = 4;
        for (size_t k = 0; k < glyphs.size(); ++k) if (in_group(k, id_of((int)i, false))) part->add(glyphs[k]);
        m->add(part);
    }
    for (auto& [mt, id] : matched) {  // MathTex.matched_strings_and_ids: every string and isolated substring, with its glyphs
        std::vector<int> ks;
        for (size_t k = 0; k < glyphs.size(); ++k) if (in_group(k, id)) ks.push_back((int)k);
        m->tex_matches.push_back({mt, ks});
    }
    for (auto& [tex, color] : colors)
        for (auto& [mt, id] : matched)
            if (mt == tex)
                for (size_t k = 0; k < glyphs.size(); ++k) if (in_group(k, id)) glyphs[k]->set_color(color);
    // SVGMobject.move_into_position: height, then width; SingleStringMathTex: font_size scales only when there is no height
    const bool centred = !layout || layout->should_center;
    if (layout && layout->height > 0 && m->height() > 1e-12) m->scale(layout->height / m->height());
    if (layout && layout->width > 0 && m->width() > 1e-12) m->scale(layout->width / m->width());
    m->attrs["tex_initial_height"] = m->height();  // for the font_size setter
    if (!layout || layout->height <= 0)
        m->scale(font_size / 960.0, centred ? ORIGIN : m->get_center());  // SCALE_FACTOR_PER_FONT_POINT; centred outlines sit on the origin
    if (layout && layout->organize_left_to_right)  // _organize_submobjects_left_to_right: sort by the x of the centres
        std::stable_sort(m->submobjects.begin(), m->submobjects.end(),
                         [](const MobPtr& a, const MobPtr& b) { return a->get_center().x < b->get_center().x; });
    m->sheen_direction = {-1, -1, 0};  // SVGMobject.generate_mobject: flip(RIGHT) turns the sheen direction of the mobject and its glyphs (DL)
    return m;
}

}  // namespace

// ------------------------------------------------------------------ TexTemplate
std::string TexTemplate::body() const {
    std::string out;
    for (const std::string* part : {&documentclass, &preamble}) if (!part->empty()) out += *part + "\n";
    out += "\\begin{document}\n";
    if (!post_doc_commands.empty()) out += post_doc_commands + "\n";
    if (!placeholder_text.empty()) out += placeholder_text + "\n";
    return out + "\\end{document}";
}

// A Python string literal starting at s[i]: "..", '..', r"..", """..""". Leaves i after it.
static bool read_py_literal(const std::string& s, size_t& i, std::string& out) {
    size_t k = i;
    bool raw = false;
    if (k < s.size() && (s[k] == 'r' || s[k] == 'R')) { raw = true; ++k; }
    if (k >= s.size() || (s[k] != '"' && s[k] != '\'')) return false;
    char q = s[k];
    size_t n = s.compare(k, 3, std::string(3, q)) == 0 ? 3 : 1;
    std::string quote(n, q);
    k += n;
    out.clear();
    while (k < s.size()) {
        if (s.compare(k, n, quote) == 0) { i = k + n; return true; }
        if (s[k] == '\\' && k + 1 < s.size()) {
            char e = s[k + 1];
            if (raw) { out += s[k]; out += e; k += 2; continue; }
            switch (e) {
                case 'n': out += '\n'; break;
                case 't': out += '\t'; break;
                case 'r': out += '\r'; break;
                case '\\': case '"': case '\'': out += e; break;
                case '\n': break;
                default: out += '\\'; out += e;
            }
            k += 2;
            continue;
        }
        out += s[k++];
    }
    return false;
}

bool python_string_literal(const std::string& text, std::string& out) {
    size_t a = text.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return false;
    size_t i = a;
    std::string total, part;
    bool any = false;
    for (;;) {  // adjacent literals and "a" + "b"
        if (!read_py_literal(text, i, part)) return false;
        total += part;
        any = true;
        size_t j = text.find_first_not_of(" \t\r\n+", i);
        if (j == std::string::npos) break;
        i = j;
    }
    out = total;
    return any;
}

#include "tex_font_templates.inc"

TexTemplate parse_tex_template(const std::string& expression) {
    std::string e = expression;
    size_t a = e.find_first_not_of(" \t\r\n"), b = e.find_last_not_of(" \t\r\n");
    if (a == std::string::npos) throw std::runtime_error("empty tex_template");
    e = e.substr(a, b - a + 1);
    {   // TexTemplate().add_to_preamble(r"..."), TexTemplateLibrary.ctex.copy().add_to_document(...): the last call, on what stands before it
        int depth = 0;
        size_t dot = std::string::npos;
        for (size_t k = 0; k < e.size(); ++k) {
            std::string skipped;
            const bool prefix = (e[k] == 'r' || e[k] == 'R') && k + 1 < e.size() && (e[k + 1] == '"' || e[k + 1] == '\'') && (k == 0 || !std::isalnum((unsigned char)e[k - 1]));
            if (e[k] == '"' || e[k] == '\'' || prefix) { size_t after = k; if (!read_py_literal(e, after, skipped)) break; k = after - 1; continue; }
            if (e[k] == '(' || e[k] == '[') ++depth;
            else if (e[k] == ')' || e[k] == ']') --depth;
            else if (e[k] == '.' && depth == 0) for (const char* m : {"add_to_preamble", "add_to_document", "copy"}) {
                size_t p = k + 1;
                while (p < e.size() && std::isspace((unsigned char)e[p])) ++p;
                const size_t n = std::char_traits<char>::length(m);
                if (e.compare(p, n, m) == 0 && p + n < e.size() && e[p + n] == '(') dot = k;
            }
        }
        if (dot != std::string::npos) {
            TexTemplate t = parse_tex_template(e.substr(0, dot));
            size_t open = e.find('(', dot);
            const std::string method = e.substr(dot + 1, open - dot - 1), inner = e.substr(open + 1, e.size() - open - 2);
            if (method.find("copy") != std::string::npos) return t;
            std::string text;
            size_t i = inner.find_first_not_of(" \t\r\n");
            if (i != std::string::npos && inner.compare(i, 4, "txt=") == 0) i += 4;
            if (i == std::string::npos || !read_py_literal(inner, i, text)) throw std::runtime_error("cannot read tex_template " + e);
            for (std::string more;;) {  // "a" "b", "a" + "b"
                size_t j = inner.find_first_not_of(" \t\r\n+", i);
                if (j == std::string::npos || !read_py_literal(inner, j, more)) break;
                text += more;
                i = j;
            }
            const bool prepend = inner.find("True", i) != std::string::npos;
            if (method.find("add_to_document") != std::string::npos) t.post_doc_commands += text;
            else t.preamble = prepend ? text + "\n" + t.preamble : t.preamble + "\n" + text;
            return t;
        }
    }
    if (e.compare(0, 17, "TexFontTemplates.") == 0) {
        for (auto& f : kTexFontTemplates) if (e.compare(17, std::string::npos, f.name) == 0) {
            TexTemplate t;
            t.tex_compiler = f.tex_compiler;
            t.output_format = f.output_format;
            t.preamble = std::string(kTexFontPreamble) + f.preamble;
            t.post_doc_commands = f.post_doc_commands;
            return t;
        }
        throw std::runtime_error("unknown tex_template " + e);
    }
    const std::string preamble_3b1b =
        "\n\\usepackage[english]{babel}\n\\usepackage[utf8]{inputenc}\n\\usepackage[T1]{fontenc}\n\\usepackage{lmodern}\n"
        "\\usepackage{amsmath}\n\\usepackage{amssymb}\n\\usepackage{dsfont}\n\\usepackage{setspace}\n\\usepackage{tipa}\n"
        "\\usepackage{relsize}\n\\usepackage{textcomp}\n\\usepackage{mathrsfs}\n\\usepackage{calligra}\n\\usepackage{wasysym}\n"
        "\\usepackage{ragged2e}\n\\usepackage{physics}\n\\usepackage{xcolor}\n\\usepackage{microtype}\n"
        "\\DisableLigatures{encoding = *, family = * }\n\\linespread{1}\n";
    TexTemplate t;
    const std::string lib = "TexTemplateLibrary.";
    if (e.compare(0, lib.size(), lib) == 0) {
        std::string name = e.substr(lib.size());
        if (name == "default" || name == "threeb1b") t.preamble = preamble_3b1b;
        else if (name == "ctex") {
            t.tex_compiler = "xelatex";
            t.output_format = ".xdv";
            t.preamble = preamble_3b1b;
            std::string from = "\\DisableLigatures{encoding = *, family = * }";
            t.preamble.replace(t.preamble.find(from), from.size(), "\\usepackage[UTF8]{ctex}");
        } else if (name == "simple") t.preamble = "\n\\usepackage[english]{babel}\n\\usepackage{amsmath}\n\\usepackage{amssymb}\n";
        else throw std::runtime_error("unknown tex_template " + e);
        return t;
    }
    const std::string fonts = "TexFontTemplates.";
    if (e.compare(0, fonts.size(), fonts) == 0) {
        for (auto& f : kFontTemplates)
            if (e.substr(fonts.size()) == f.name) {
                t.tex_compiler = f.tex_compiler; t.output_format = f.output_format; t.preamble = f.preamble; t.post_doc_commands = f.post_doc_commands;
                return t;
            }
        throw std::runtime_error("unknown tex_template " + e);
    }
    if (e.compare(0, 12, "TexTemplate(") != 0 || e.back() != ')') throw std::runtime_error("cannot read tex_template " + e);
    size_t i = 12, end = e.size() - 1;
    while (i < end) {
        while (i < end && (std::isspace((unsigned char)e[i]) || e[i] == ',')) ++i;
        size_t n = i;
        while (n < end && (std::isalnum((unsigned char)e[n]) || e[n] == '_')) ++n;
        std::string key = e.substr(i, n - i);
        i = n;
        while (i < end && std::isspace((unsigned char)e[i])) ++i;
        if (key.empty() || i >= end || e[i] != '=') throw std::runtime_error("cannot read tex_template " + e);
        ++i;
        while (i < end && std::isspace((unsigned char)e[i])) ++i;
        std::string value;
        size_t after = i;
        if (!read_py_literal(e, after, value)) {  // a list of compilers: the first one
            size_t q = e.find_first_of("\"'", i);
            after = q;
            if (e[i] != '[' || q == std::string::npos || !read_py_literal(e, after, value)) throw std::runtime_error("cannot read tex_template " + e);
            after = e.find(']', after);
            if (after == std::string::npos) throw std::runtime_error("cannot read tex_template " + e);
            ++after;
        } else {  // "a" "b" or "a" + "b"
            for (;;) {
                size_t j = e.find_first_not_of(" \t\r\n+", after);
                std::string more;
                if (j == std::string::npos || j >= end || (e[j] != '"' && e[j] != '\'' && e[j] != 'r' && e[j] != 'R')) break;
                size_t k = j;
                if (!read_py_literal(e, k, more)) break;
                value += more;
                after = k;
            }
        }
        i = after;
        if (key == "documentclass") t.documentclass = value;
        else if (key == "preamble") t.preamble = value;
        else if (key == "post_doc_commands") t.post_doc_commands = value;
        else if (key == "placeholder_text") t.placeholder_text = value;
        else if (key == "tex_compiler") t.tex_compiler = value;
        else if (key == "output_format") t.output_format = value;
        else if (key != "description") throw std::runtime_error("TexTemplate has no argument '" + key + "'");
    }
    return t;
}

std::string tex_template_expression(const TexTemplate& t) {
    auto quote = [](const std::string& v) {
        std::string q = "\"";
        for (char c : v) {
            if (c == '\\') q += "\\\\";
            else if (c == '"') q += "\\\"";
            else if (c == '\n') q += "\\n";
            else if (c == '\t') q += "\\t";
            else if (c == '\r') q += "\\r";
            else q += c;
        }
        return q + "\"";
    };
    TexTemplate d;
    std::string out;
    auto add = [&](const char* name, const std::string& value, const std::string& def) {
        if (value != def) out += std::string(out.empty() ? "" : ", ") + name + "=" + quote(value);
    };
    add("tex_compiler", t.tex_compiler, d.tex_compiler);
    add("output_format", t.output_format, d.output_format);
    add("documentclass", t.documentclass, d.documentclass);
    add("preamble", t.preamble, d.preamble);
    add("placeholder_text", t.placeholder_text, d.placeholder_text);
    add("post_doc_commands", t.post_doc_commands, d.post_doc_commands);
    return "TexTemplate(" + out + ")";
}

MobPtr MathTex(const std::vector<std::string>& s, double font_size, const std::string& env, const std::string& sep,
               const TexColorMap& colors, const std::vector<std::string>& isolate, const Color& color, const TexTemplate* tpl,
               const TexLayout* layout) {
    return build(s, font_size, env, sep, colors, isolate, "MathTex", color, tpl, layout);
}

MobPtr Tex(const std::vector<std::string>& s, double font_size, const std::string& env, const std::string& sep,
           const TexColorMap& colors, const std::vector<std::string>& isolate, const Color& color, const TexTemplate* tpl,
           const TexLayout* layout) {
    return build(s, font_size, env, sep, colors, isolate, "Tex", color, tpl, layout);
}

std::vector<VMobject*> tex_parts_by_tex(VMobject& m, const std::string& tex) {
    std::set<int> wanted;
    for (auto& [text, ks] : m.tex_matches) if (text == tex) wanted.insert(ks.begin(), ks.end());
    std::vector<VMobject*> out;
    if (wanted.empty()) return out;
    for (auto* x : m.family()) {
        auto it = x->attrs.find("tex_glyph");
        if (it != x->attrs.end() && wanted.count((int)it->second)) out.push_back(x);
    }
    return out;
}

MobPtr tex_part_by_tex(VMobject& m, const std::string& tex) {
    for (auto& [text, ks] : m.tex_matches) {
        if (text != tex) continue;
        std::set<int> wanted(ks.begin(), ks.end());
        for (auto& part : m.submobjects) {  // the part itself when it holds exactly these glyphs
            std::set<int> have;
            for (auto* x : part->family()) { auto it = x->attrs.find("tex_glyph"); if (it != x->attrs.end()) have.insert((int)it->second); }
            if (part->tex_string == tex && have == wanted) return part;
        }
        auto g = VMobject::make("VGroup");
        for (auto* x : m.family()) {
            auto it = x->attrs.find("tex_glyph");
            if (it != x->attrs.end() && wanted.count((int)it->second)) g->add(x->shared_from_this());
        }
        return g;
    }
    return nullptr;
}

MobPtr Title(const std::vector<std::string>& text_parts, bool include_underline, bool match_width, double underline_buff,
             double font_size, const Color& color, const TexTemplate* tex_template, const TexLayout* layout, const std::string& tex_environment,
             const std::string& arg_separator, const TexColorMap& tex_to_color_map, const std::vector<std::string>& substrings_to_isolate) {
    auto m = Tex(text_parts, font_size, tex_environment, arg_separator, tex_to_color_map, substrings_to_isolate, color, tex_template, layout);
    m->type_name = "Title";
    m->to_edge(UP);
    if (include_underline) {
        auto underline = Line(LEFT, RIGHT);
        underline->next_to(*m, DOWN, underline_buff);
        double target = match_width ? m->width() : frame_config().width - 2;  // frame_width - 2
        underline->scale(target / underline->width());
        underline->attrs["title_underline"] = 1;  // Title.underline
        m->add(underline);
    }
    return m;
}

MobPtr BulletedList(const std::vector<std::string>& items, double buff, double dot_scale_factor, double dot_buff, double font_size,
                    const Color& color, const TexTemplate* tex_template, const TexLayout* layout, const std::string& tex_environment,
                    const std::string& arg_separator, const TexColorMap& tex_to_color_map, const std::vector<std::string>& substrings_to_isolate) {
    std::vector<std::string> lines;
    for (auto& s : items) lines.push_back(s + "\\\\");
    auto m = Tex(lines, font_size, tex_environment, arg_separator, tex_to_color_map, substrings_to_isolate, color, tex_template, layout);
    m->type_name = "BulletedList";
    for (auto& part : m->submobjects) {
        if (part->submobjects.empty()) continue;
        auto dot = MathTex({"\\cdot"});
        dot->scale(dot_scale_factor);
        dot->next_to(*part->submobjects[0], LEFT, dot_buff);
        part->submobjects.insert(part->submobjects.begin(), dot);
    }
    // arrange(DOWN, aligned_edge=LEFT, buff)
    for (size_t i = 1; i < m->submobjects.size(); ++i) {
        auto& a = *m->submobjects[i - 1];
        auto& b = *m->submobjects[i];
        b.shift(a.get_critical_point(LEFT + DOWN) - b.get_critical_point(LEFT + UP) + DOWN * buff);
    }
    m->move_to(ORIGIN);
    return m;
}

// ------------------------------------------------------------------ numbers
static std::string decimal_part(double x, bool sign, const DecimalConfig& c) {  // Python's "{:+,.2f}" of one part of a complex number
    char buf[400];
    std::snprintf(buf, sizeof buf, "%.*f", std::max(0, c.num_decimal_places), std::abs(x));
    std::string digits = buf;
    if (c.group_with_commas) {
        size_t end = digits.find('.');
        if (end == std::string::npos) end = digits.size();
        for (long i = (long)end - 3; i > 0; i -= 3) digits.insert((size_t)i, ",");
    }
    return (std::signbit(x) ? "-" : sign ? "+" : "") + digits;
}

std::string decimal_string(double number, const DecimalConfig& c) {
    if (c.is_complex) {  // _get_complex_formatter: real part, imaginary part with a sign, "i"
        std::string out = decimal_part(number, c.include_sign, c) + decimal_part(c.imag, true, c) + "i";
        double scale = std::pow(10.0, std::max(0, c.num_decimal_places));
        bool zero = std::round(number * scale) == 0 && std::round(c.imag * scale) == 0;  // np.round(number, places) == 0
        if (out[0] == '-' && zero) out = c.include_sign ? "+" + out.substr(1) : out.substr(1);
        return out;
    }
    char buf[400];
    std::snprintf(buf, sizeof buf, "%.*f", std::max(0, c.num_decimal_places), std::abs(number));
    std::string digits = buf;
    // np.round(number, places) == 0 (half to even, on number * 10^places): no minus sign
    bool zero = std::nearbyint(number * std::pow(10.0, std::max(0, c.num_decimal_places))) == 0;
    if (c.group_with_commas) {
        size_t end = digits.find('.');
        if (end == std::string::npos) end = digits.size();
        for (long i = (long)end - 3; i > 0; i -= 3) digits.insert((size_t)i, ",");
    }
    bool negative = number < 0 && !zero;
    return (negative ? "-" : c.include_sign ? "+" : "") + digits;
}

// next_to(other, RIGHT / DOWN..., buff, aligned_edge)
static void next_to_aligned(VMobject& m, const VMobject& other, const Vec3& dir, double buff, const Vec3& edge) {
    m.shift(other.get_critical_point(edge + dir) - m.get_critical_point(edge - dir) + dir * buff);
}

// DecimalNumber._string_to_mob: mob_class(string) at the font size of the number
static MobPtr decimal_glyph(const std::string& s, const DecimalConfig& c) {
    if (c.mob_class == 1) return Tex({s}, c.font_size);
    if (c.mob_class != 2) {
        auto t = MathTex({s}, c.font_size);
        return c.mob_class == 3 && t->submobjects.size() == 1 && !t->has_points() ? t->submobjects[0] : t;
    }
    auto t = Text(s);
    t->scale(c.font_size / 48);  // mob.font_size = self._font_size
    return t;
}

MobPtr DecimalNumber(double number, const DecimalConfig& c) {
    auto m = VMobject::make("DecimalNumber");
    m->fill_opacity = 1;
    m->stroke_width = 0;
    std::string s = decimal_string(number, c);
    if (auto* recorder = TexRecorder::current())
        if (recorder->digits) {
            recorder->digits = false;  // once
            for (char ch : std::string("0123456789")) decimal_glyph(std::string(1, ch), c);
        }
    for (char ch : s) m->add(decimal_glyph(std::string(1, ch), c));
    if (c.show_ellipsis) {  // a SingleStringMathTex as well: its three dots are the parts of this one entry
        auto dots = MathTex({"\\dots"}, c.font_size);
        m->add(dots->submobjects.size() == 1 && !dots->has_points() ? dots->submobjects[0] : dots);
    }
    for (size_t i = 1; i < m->submobjects.size(); ++i)  // arrange(buff, aligned_edge=DOWN)
        next_to_aligned(*m->submobjects[i], *m->submobjects[i - 1], RIGHT, c.digit_buff_per_font_unit * c.font_size, DOWN);
    m->move_to(ORIGIN);
    MobPtr unit;
    if (!c.unit.empty()) {
        unit = MathTex({c.unit}, c.font_size);
        if (unit->submobjects.size() == 1 && !unit->has_points()) unit = unit->submobjects[0];  // unit_sign is a SingleStringMathTex: its glyphs, not a MathTex around them
        next_to_aligned(*unit, *m, RIGHT, (c.unit_buff_per_font_unit + c.digit_buff_per_font_unit) * c.font_size, DOWN);
        m->add(unit);
    }
    m->move_to(ORIGIN);
    auto& sm = m->submobjects;
    for (size_t i = 0; i < s.size() && i < sm.size(); ++i) {
        if (s[i] == '-' && i + 1 < s.size()) {  // the minus sign sits at mid height of the first digit
            sm[i]->shift(UP * (sm[i + 1]->get_critical_point(UP).y - sm[i]->get_critical_point(UP).y));
            sm[i]->shift(DOWN * (sm[i + 1]->height() / 2));
        } else if (s[i] == ',') sm[i]->shift(DOWN * (sm[i]->height() / 2));
    }
    if (unit && c.unit[0] == '^') unit->shift(UP * (m->get_critical_point(UP).y - unit->get_critical_point(UP).y));
    m->attrs = {{"number", number}, {"num_decimal_places", (double)c.num_decimal_places}, {"include_sign", c.include_sign},
                {"group_with_commas", c.group_with_commas}, {"show_ellipsis", c.show_ellipsis},
                {"digit_buff_per_font_unit", c.digit_buff_per_font_unit}, {"unit_buff_per_font_unit", c.unit_buff_per_font_unit},
                {"font_size", c.font_size}, {"initial_height", m->height()}, {"edge_x", c.edge_to_fix.x}, {"edge_y", c.edge_to_fix.y},
                {"edge_z", c.edge_to_fix.z}, {"include_background_rectangle", c.include_background_rectangle},
                {"number_im", c.imag}, {"is_complex", c.is_complex}, {"mob_class", (double)c.mob_class}};
    m->attr_text = c.unit;
    for (auto* g : m->family()) {  // init_colors(): set_fill, set_stroke, set_sheen(factor, direction) on the whole family
        g->sheen_direction = m->sheen_direction;
        g->fill_color = m->fill_color; g->fill_opacity = m->fill_opacity;
        g->stroke_color = m->stroke_color; g->stroke_width = m->stroke_width; g->stroke_opacity = m->stroke_opacity;
    }
    if (c.include_background_rectangle) {  // add_background_rectangle(), then init_colors() of the number over the whole family:
        auto bg = BackgroundRectangle(*m, 0, 0.75);  // the rectangle ends with the number's fill (white, opaque) and a stroke of width 0
        bg->fill_color = m->fill_color; bg->fill_opacity = m->fill_opacity;
        bg->stroke_color = m->stroke_color; bg->stroke_width = m->stroke_width; bg->stroke_opacity = m->stroke_opacity;
        m->submobjects.insert(m->submobjects.begin(), bg);
    }
    return m;
}

double decimal_value(const VMobject& d) {
    auto it = d.attrs.find("number");
    return it == d.attrs.end() ? 0 : it->second;
}

bool set_decimal_value(VMobject& d, double number) { return set_decimal_value(d, number, 0, false); }

bool set_decimal_value(VMobject& d, double number, double imag, bool is_complex) {
    if (!d.attrs.count("number")) return false;
    auto a = d.attrs;
    DecimalConfig c;
    c.num_decimal_places = (int)a["num_decimal_places"];
    c.include_sign = a["include_sign"] != 0; c.group_with_commas = a["group_with_commas"] != 0; c.show_ellipsis = a["show_ellipsis"] != 0;
    c.digit_buff_per_font_unit = a["digit_buff_per_font_unit"]; c.unit_buff_per_font_unit = a["unit_buff_per_font_unit"];
    c.font_size = a["font_size"];
    c.unit = d.attr_text;
    c.include_background_rectangle = a["include_background_rectangle"] != 0;
    c.is_complex = is_complex; c.imag = imag;
    c.mob_class = a.count("mob_class") ? (int)a["mob_class"] : 0;
    c.edge_to_fix = a.count("edge_x") ? Vec3{a["edge_x"], a["edge_y"], a["edge_z"]} : LEFT;
    // the size it has now (it may have been scaled) and the edge to fix are kept
    double old_font = a["initial_height"] > 0 ? d.height() / a["initial_height"] * c.font_size : c.font_size;
    Vec3 fixed = d.get_critical_point(c.edge_to_fix);
    auto n = DecimalNumber(number, c);
    if (c.font_size > 0) n->scale(old_font / c.font_size);
    n->shift(fixed - n->get_critical_point(c.edge_to_fix));
    for (size_t i = 0; i < n->submobjects.size(); ++i) {
        if (i < d.submobjects.size()) {  // match_style, glyph by glyph
            auto olds = d.submobjects[i]->family_with_points();
            if (!olds.empty()) for (auto* g : n->submobjects[i]->family()) g->match_style(*olds.front());
        } else {  // init_colors: a new digit takes the colour of the number
            for (auto* g : n->submobjects[i]->family()) { g->fill_color = d.fill_color; g->stroke_color = d.stroke_color; }
        }
    }
    d.submobjects = n->submobjects;
    for (auto* g : d.family()) {  // init_colors(): the number's own fill and stroke on the whole family
        if (g == &d) continue;
        g->fill_color = d.fill_color; g->fill_opacity = d.fill_opacity;
        g->stroke_color = d.stroke_color; g->stroke_width = d.stroke_width; g->stroke_opacity = d.stroke_opacity;
        g->background_stroke_color = d.background_stroke_color; g->background_stroke_width = d.background_stroke_width;
        g->background_stroke_opacity = d.background_stroke_opacity;
        g->sheen_factor = d.sheen_factor; g->sheen_direction = d.sheen_direction;
    }
    for (auto& [k, v] : n->attrs) d.attrs[k] = v;  // only what set_value recomputes: attributes a script stored on the number stay
    return true;
}

MobPtr Integer(double number, DecimalConfig c) {
    c.num_decimal_places = 0;
    auto m = DecimalNumber(number, c);
    m->type_name = "Integer";
    return m;
}

MobPtr Variable(double var, const std::string& label, bool integer, int num_decimal_places, MobPtr label_mobject) {
    auto lab = label_mobject ? label_mobject->copy() : MathTex({label});
    auto equals = MathTex({"="});
    equals->next_to(*lab, RIGHT);
    lab->add(equals);
    auto tracker = VMobject::make("ValueTracker");  // Manim keeps the value in the first point as well
    tracker->points = {{var, 0, 0}};
    tracker->stroke_width = 0;
    DecimalConfig c;
    c.num_decimal_places = num_decimal_places;
    auto value = integer ? Integer(var) : DecimalNumber(var, c);
    value->next_to(*lab, RIGHT);
    auto m = VMobject::make("Variable");
    m->add(lab);
    m->add(value);
    m->hidden_parts["tracker"] = tracker;
    // value.add_updater(lambda v: v.set_value(self.tracker.get_value())): on the value, so it runs after the updaters of the Variable,
    // and with the tracker of this Variable: the value of a copy goes on following it, as with Python's deepcopy
    value->updaters.push_back(std::make_shared<const std::function<void(VMobject&, double)>>([tracker](VMobject& self, double) {
        if (!tracker->points.empty()) set_decimal_value(self, tracker->points[0].x);
    }));
    return m;
}

// ------------------------------------------------------------------ numbers on axes
std::vector<double> tick_range(const AxisNumbers& a) {
    double x_min = a.x_min, x_max = a.x_max + (a.include_tip ? 0 : 1e-6), step = a.step;
    std::vector<double> out;
    if (step == 0) return out;
    auto arange = [&](double from, double to, double sign) {  // (a negative step counts down: a reversed range has ticks from 0 on)
        long n = (long)std::ceil((to - from) / step);  // numpy arange length, no fudge
        const double delta = (from + step) - from;  // numpy fills arange with first + k * (second - first)
        for (long k = 0; k < n; ++k) out.push_back((from + k * delta) * sign);
    };
    if ((x_min < x_max && x_max < 0) || (x_max > x_min && x_min > 0)) {
        arange(x_min, x_max, 1);
    } else {
        double start = a.exclude_origin_tick ? step : 0;
        arange(start, std::abs(x_min) + 1e-6, -1);
        arange(start, x_max, 1);
        std::sort(out.begin(), out.end());
        out.erase(std::unique(out.begin(), out.end(), [](double p, double q) { return std::abs(p - q) < 1e-12; }), out.end());
    }
    return out;
}

MobPtr axis_numbers(const Vec3& start, const Vec3& end, const AxisNumbers& a) {
    auto g = VMobject::make("VGroup");
    DecimalConfig c;
    c.font_size = a.font_size;
    if (a.num_decimal_places >= 0) c.num_decimal_places = a.num_decimal_places;
    else {  // NumberLine._decimal_places_from_step
        c.num_decimal_places = decimal_places_from_step(a.step);
    }
    c.include_sign = a.include_sign;
    c.unit = a.unit;
    c.group_with_commas = a.group_with_commas; c.show_ellipsis = a.show_ellipsis;
    c.mob_class = a.style.mob_class; c.include_background_rectangle = a.style.background_rectangle;
    c.digit_buff_per_font_unit = a.style.digit_buff; c.unit_buff_per_font_unit = a.style.unit_buff;
    bool given = a.has_include || !a.include.empty();
    // x_values are values (scaling.function of a position): number_to_point(x) goes through inverse_function
    for (double item : given ? a.include : tick_range(a)) {
        double x = given ? item : scale_function(a.scale_base, a.scale_factor, item);
        double u = given ? scale_inverse(a.scale_base, a.scale_factor, item) : item;
        bool skip = false;
        for (double e : a.exclude) skip |= x == e;  // `x in excluding`: exact, like Python
        if (skip) continue;
        auto num = DecimalNumber(x, c);
        if (a.has_color) for (auto* f : num->family()) f->fill_color = f->stroke_color = a.color;  // DecimalNumber(x, color=...)
        for (auto* f : num->family()) {  // init_colors(): the style of the number on its whole family
            if (a.style.has_fill_color) f->fill_color = a.style.fill_color;
            if (a.style.has_stroke_color) f->stroke_color = a.style.stroke_color;
            if (a.style.fill_opacity != 1) f->fill_opacity = a.style.fill_opacity;
            if (a.style.stroke_width != 0) f->stroke_width = a.style.stroke_width;
            if (a.style.stroke_opacity != 1) f->stroke_opacity = a.style.stroke_opacity;
        }
        Vec3 at = start + (end - start) * ((u - a.x_min) / (a.x_max - a.x_min));
        num->shift(at - num->get_critical_point(-a.label_direction) + a.label_direction * a.line_to_number_buff);
        if (x < 0 && (a.has_line_direction ? a.line_direction : a.label_direction).x == 0 && !num->submobjects.empty()) num->shift(LEFT * (num->submobjects[0]->width() / 2));
        g->add(num);
    }
    return g;
}

// ------------------------------------------------------------------ paragraphs, matrices, tables
MobPtr Paragraph(const std::vector<std::string>& lines, const std::string& alignment, double font_size, const std::string& font,
                 const std::string& weight, const std::string& slant, double line_spacing, bool disable_ligatures) {
    TextOptions topts;
    topts.disable_ligatures = disable_ligatures;
    return Paragraph(lines, alignment, font_size, font, weight, slant, line_spacing, topts);
}
MobPtr Paragraph(const std::vector<std::string>& lines, const std::string& alignment, double font_size, const std::string& font,
                 const std::string& weight, const std::string& slant, double line_spacing, const TextOptions& topts) {
    const bool disable_ligatures = topts.disable_ligatures;
    std::string joined;
    for (size_t i = 0; i < lines.size(); ++i) joined += (i ? "\n" : "") + lines[i];
    auto text = Text(joined, font_size, font, weight, slant, line_spacing, topts);
    auto m = VMobject::make("Paragraph");
    size_t next = 0;
    // lines_str.split("\n"): a trailing empty piece is kept
    std::vector<std::string> pieces;
    {
        size_t a = 0;
        for (;;) {
            size_t b = joined.find('\n', a);
            if (b == std::string::npos) { pieces.push_back(joined.substr(a)); break; }
            pieces.push_back(joined.substr(a, b - a));
            a = b + 1;
        }
    }
    for (auto& line : pieces) {  // the glyphs of each line (spaces count only with disable_ligatures)
        auto g = VMobject::make("VGroup");
        size_t count = 0;
        for (size_t i = 0; i < line.size(); ++i) {
            unsigned char c = (unsigned char)line[i];
            if ((c & 0xC0) == 0x80) continue;  // UTF-8 continuation byte
            if (disable_ligatures || !std::isspace(c)) ++count;
        }
        for (size_t k = 0; k < count && next < text->submobjects.size(); ++k) g->add(text->submobjects[next++]);
        if (disable_ligatures) ++next;  // the "\n" that separates the lines
        Vec3 at = g->get_center();  // Paragraph.lines_initial_positions (before the paragraph is centred)
        g->attrs["line_initial_x"] = at.x; g->attrs["line_initial_y"] = at.y;
        m->add(g);
    }
    m->move_to(ORIGIN);
    if (!alignment.empty()) {
        for (auto& l : m->submobjects) {
            if (l->family_with_points().empty()) continue;
            double y = l->get_center().y, x = l->get_center().x;
            if (alignment == "center") x = m->get_center().x;
            else if (alignment == "right") x = m->get_critical_point(RIGHT).x - l->width() / 2;
            else if (alignment == "left") x = m->get_critical_point(LEFT).x + l->width() / 2;
            l->move_to({x, y, 0});
        }
    }
    return m;
}

// ------------------------------------------------------------------ Code
namespace {

struct CodeTokens {
    std::string background = "#000000", line_number = "inherit", foreground = "#cccccc";
    std::vector<std::pair<std::string, std::string>> spans;  // colour ("" = the default), text
    bool exact = true;
};

const char* PYGMENTS_SCRIPT =
    "import sys\n"
    "src, lang, style, out = sys.argv[1:5]\n"
    "from pygments.lexers import get_lexer_by_name, guess_lexer\n"
    "from pygments.styles import get_style_by_name\n"
    "from pygments.token import Text, Token, STANDARD_TYPES\n"
    "code = open(src, encoding='utf-8', newline='').read()\n"
    "lexer = get_lexer_by_name(lang) if lang != '-' else guess_lexer(code)\n"
    "st = get_style_by_name(style)\n"
    "lines = [st.background_color or '#ffffff', getattr(st, 'line_number_color', 'inherit')]\n"
    "c = st.style_for_token(Text)['color']\n"
    "lines.append('#' + c if c else 'none')\n"
    "def colour(t):\n"  // HtmlFormatter(noclasses=True): the span of a token, which Code reads the colour from; Text has none
    "    while True:\n"
    "        d = st.style_for_token(t)\n"
    "        if t in STANDARD_TYPES and (d['color'] or d['bold'] or d['italic'] or d['underline'] or d['bgcolor'] or d['border']): break\n"
    "        if t is Token: return '-'\n"
    "        t = t.parent\n"
    "    return '#' + d['color'] if STANDARD_TYPES[t] and d['color'] else '-'\n"
    "for t, v in lexer.get_tokens(code):\n"
    "    lines.append(colour(t) + ' ' + v.encode('utf-8').hex())\n"
    "open(out, 'w', encoding='utf-8').write('\\n'.join(lines) + '\\n')\n";

bool read_tokens(const fs::path& file, CodeTokens& t) {
    std::istringstream in(read_file(file));
    std::string l;
    std::vector<std::string> lines;
    while (std::getline(in, l)) { if (!l.empty() && l.back() == '\r') l.pop_back(); lines.push_back(l); }
    if (lines.size() < 3) return false;
    t.background = lines[0]; t.line_number = lines[1]; t.foreground = lines[2] == "none" ? "#000000" : lines[2];
    for (size_t i = 3; i < lines.size(); ++i) {
        size_t sp = lines[i].find(' ');
        if (sp == std::string::npos) continue;
        std::string colour = lines[i].substr(0, sp), hex = lines[i].substr(sp + 1), text;
        for (size_t k = 0; k + 1 < hex.size(); k += 2) text += (char)std::strtol(hex.substr(k, 2).c_str(), nullptr, 16);
        t.spans.push_back({colour == "-" ? "" : colour, text});
    }
    return true;
}

// Without Pygments: comments, strings, numbers and the usual keywords, in the colours of the "vim" style.
CodeTokens builtin_tokens(const std::string& code, const std::string& language) {
    CodeTokens t;
    t.exact = false;
    static const std::set<std::string> hash_langs = {"python", "py", "python3", "bash", "sh", "shell", "ruby", "rb", "r", "yaml", "perl",
                                                     "julia", "make", "toml", "ini", "powershell", "cmake", "dockerfile"};
    static const std::set<std::string> keywords = {
        "def", "class", "return", "if", "elif", "else", "for", "while", "in", "not", "and", "or", "is", "lambda", "try", "except", "finally",
        "raise", "with", "as", "pass", "break", "continue", "yield", "global", "nonlocal", "assert", "del", "async", "await", "None", "True",
        "False", "function", "var", "let", "const", "new", "delete", "this", "typeof", "switch", "case", "default", "do", "throw", "catch",
        "public", "private", "protected", "static", "virtual", "override", "final", "struct", "enum", "union", "namespace", "using",
        "template", "typename", "typedef", "extern", "inline", "constexpr", "sizeof", "goto", "interface", "extends", "implements",
        "abstract", "fn", "impl", "trait", "mut", "pub", "match", "mod", "use", "where", "func", "package", "defer", "go", "select",
        "then", "fi", "done", "esac", "end", "begin", "nil", "null", "true", "false", "nullptr", "self"};
    static const std::set<std::string> types = {"int", "float", "double", "char", "bool", "void", "long", "short", "unsigned", "signed",
                                                "auto", "string", "size_t", "byte", "boolean", "str", "list", "dict", "tuple", "set"};
    static const std::set<std::string> imports = {"import", "from", "include", "package"};
    std::string lang = language;
    for (auto& ch : lang) ch = (char)std::tolower((unsigned char)ch);
    bool hash = hash_langs.count(lang) > 0 || (lang.empty() && (code.find("def ") != std::string::npos || code.find("import ") == 0));
    auto ident = [](char ch) { return std::isalnum((unsigned char)ch) || ch == '_' || (unsigned char)ch >= 0x80; };
    std::string plain;
    auto flush = [&] { if (!plain.empty()) t.spans.push_back({"", plain}); plain.clear(); };
    auto emit = [&](const char* colour, const std::string& text) { flush(); t.spans.push_back({colour, text}); };
    for (size_t i = 0; i < code.size();) {
        char ch = code[i];
        if ((hash && ch == '#') || (!hash && code.compare(i, 2, "//") == 0)) {
            size_t e = code.find('\n', i);
            if (e == std::string::npos) e = code.size();
            emit("#000080", code.substr(i, e - i)); i = e;
        } else if (!hash && code.compare(i, 2, "/*") == 0) {
            size_t e = code.find("*/", i + 2);
            e = e == std::string::npos ? code.size() : e + 2;
            emit("#000080", code.substr(i, e - i)); i = e;
        } else if (ch == '"' || ch == '\'') {
            std::string q(1, ch);
            if (hash && code.compare(i, 3, std::string(3, ch)) == 0) q = std::string(3, ch);
            size_t e = i + q.size();
            while (e < code.size() && code.compare(e, q.size(), q) != 0 && (q.size() == 3 || code[e] != '\n')) e += code[e] == '\\' ? 2 : 1;
            e = std::min(code.size(), e + q.size());
            emit("#cd0000", code.substr(i, e - i)); i = e;
        } else if (std::isdigit((unsigned char)ch) && (i == 0 || !ident(code[i - 1]))) {
            size_t e = i;
            while (e < code.size() && (std::isalnum((unsigned char)code[e]) || code[e] == '.')) ++e;
            emit("#cd00cd", code.substr(i, e - i)); i = e;
        } else if (ident(ch)) {
            size_t e = i;
            while (e < code.size() && ident(code[e])) ++e;
            std::string w = code.substr(i, e - i);
            if (imports.count(w)) emit("#cd00cd", w);
            else if (keywords.count(w)) emit("#cdcd00", w);
            else if (types.count(w)) emit("#00cd00", w);
            else plain += w;
            i = e;
        } else if (std::string("+-*/%=<>!&|^~").find(ch) != std::string::npos) { emit("#3399cc", std::string(1, ch)); ++i; }
        else { plain += ch; ++i; }
    }
    flush();
    return t;
}

CodeTokens make_code_tokens(const std::string& key, const std::string& code, const std::string& language, const std::string& style) {
    CodeTokens t;
    bool ok = false;
    bool safe = !style.empty() && !language.empty();  // they go on a command line
    for (char ch : language + style) safe = safe && (std::isalnum((unsigned char)ch) || ch == '_' || ch == '-' || ch == '+' || ch == '#' || ch == '.');
    std::string lang = language.empty() ? "-" : language;
    if (safe || (language.empty() && !style.empty())) {
        try {
            fs::path dir = fs::path(tex_directory()).parent_path() / "Code";
            fs::create_directories(dir);
            std::string h = hash16(key);
            fs::path out = dir / (h + ".txt");
            if (!fs::exists(out)) {
                write_shared_file(dir / "pygments_tokens.py", PYGMENTS_SCRIPT);
                write_shared_file(dir / (h + ".src"), code);
                const std::string made = h + unique_suffix() + ".txt";
                const char* py = std::getenv("MANIMCPP_PYTHON");
                std::string exe = py && *py ? std::string("\"") + py + "\"" : "python";
                std::error_code ec;
                if (run_in_dir(dir.string(), exe + " pygments_tokens.py " + h + ".src " + lang + " " + style + " " + made) != 0)
                    fs::remove(dir / made, ec);
                else if (fs::exists(dir / made)) {
                    ok = read_tokens(dir / made, t);
                    publish_file(dir / made, out);
                }
            } else ok = read_tokens(out, t);
        } catch (std::exception&) { ok = false; }
    }
    if (!ok) t = builtin_tokens(code, language);
    return t;
}

std::shared_ptr<const CodeTokens> code_tokens(const std::string& code, const std::string& language, const std::string& style) {
    static OnceCache<CodeTokens> cache(256);
    const std::string key = code + '\0' + language + '\0' + style + '\0' + "2";  // (2: tokens that have no span in Pygments' HTML have no colour)
    return cache.get(key, [&] { return make_code_tokens(key, code, language, style); });
}

size_t glyph_count(const std::string& s) {  // the characters that have a glyph: not spaces
    size_t n = 0;
    for (unsigned char c : s) if ((c & 0xC0) != 0x80 && !std::isspace(c)) ++n;
    return n;
}

}  // namespace

MobPtr Code(const CodeConfig& cfg, bool* approximate) {
    // str.expandtabs
    std::string code;
    size_t column = 0;
    for (char ch : cfg.code) {
        if (ch == '\r') continue;
        if (ch == '\t') { size_t n = cfg.tab_width > 0 ? cfg.tab_width - column % cfg.tab_width : 0; code.append(n, ' '); column += n; }
        else { code += ch; column = ch == '\n' ? 0 : column + 1; }
    }
    // Pygments strips the empty lines at both ends
    while (!code.empty() && code.back() == '\n') code.pop_back();
    size_t lead = 0;
    while (lead < code.size() && code[lead] == '\n') ++lead;
    code.erase(0, lead);
    const std::shared_ptr<const CodeTokens> shared_tokens = code_tokens(code, cfg.language, cfg.formatter_style);
    const CodeTokens& tokens = *shared_tokens;
    if (approximate) *approximate = !tokens.exact;
    std::string whole;
    for (auto& [colour, text] : tokens.spans) whole += text;
    while (!whole.empty() && whole.back() == '\n') whole.pop_back();
    std::vector<std::string> lines(1);
    for (char ch : whole) { if (ch == '\n') lines.emplace_back(); else lines.back() += ch; }
    bool any = false;
    for (auto& l : lines) any = any || glyph_count(l) > 0;
    if (!any) for (auto& l : lines) l.clear();

    // Manim appends " pA1" to the first and the last line, so that every Code has lines of the same height, and takes
    // the glyphs away again afterwards.
    std::string suffix = " pA" + std::to_string(cfg.line_numbers_from);
    size_t digits = std::to_string(cfg.line_numbers_from).size();
    std::vector<size_t> boundary = {0};
    if (lines.size() > 1) boundary.push_back(lines.size() - 1);
    std::vector<std::string> aligned = lines;
    for (size_t i : boundary) aligned[i] += suffix;
    Color foreground = Color::from_hex(tokens.foreground);
    auto paragraph = [&](const std::vector<std::string>& text, const std::string& alignment, const Color& color) {
        TextOptions o = cfg.text;
        o.color = color;  // (the outline colour of the glyphs stays white, as in every Text)
        auto para = Paragraph(text, alignment, cfg.font_size, cfg.font, cfg.weight, cfg.slant, cfg.line_spacing, o);
        if (cfg.paragraph_style) cfg.paragraph_style(*para);
        return para;
    };
    // "Get actual number of glyphs in case it differs from the number of characters"
    auto reference_paragraph = paragraph({suffix}, cfg.alignment, Color{1, 1, 1, 1});
    size_t suffix_glyphs = reference_paragraph->submobjects.empty() ? 0 : reference_paragraph->submobjects[0]->submobjects.size();
    auto code_lines = paragraph(aligned, cfg.alignment, foreground);
    {   // the colour of every token: code_lines[i_line][i_char : i_char + len(text)].set_color(...), counted in characters of
        // the code (with disable_ligatures=False the lines hold no blanks, and the colours land further right, as in Manim)
        size_t line = 0, at = 0;
        for (auto& [colour, text] : tokens.spans) {
            size_t length = 0;
            for (unsigned char ch : text) if ((ch & 0xC0) != 0x80) ++length;
            if ((colour.size() == 7 || colour.size() == 4) && line < code_lines->submobjects.size()) {
                Color c = Color::from_hex(colour);
                auto& glyphs = code_lines->submobjects[line]->submobjects;
                for (size_t k = at; k < std::min(at + length, glyphs.size()); ++k)
                    for (auto* m : glyphs[k]->family()) { m->fill_color = c; m->stroke_color = c; }
            }
            for (unsigned char ch : text) {
                if (ch == '\n') { ++line; at = 0; }
                else if ((ch & 0xC0) != 0x80) ++at;
            }
        }
    }
    auto self = VMobject::make("Code");
    auto first_line = code_lines->submobjects.empty() ? nullptr : code_lines->submobjects[0];
    if (cfg.add_line_numbers && first_line) {
        std::vector<std::string> numbers;
        for (size_t i = 0; i < code_lines->submobjects.size(); ++i) numbers.push_back(std::to_string(cfg.line_numbers_from + (long long)i));
        Color lc = tokens.line_number == "inherit" || tokens.line_number.empty() || tokens.line_number[0] != '#' ? foreground
                                                                                                                  : Color::from_hex(tokens.line_number);
        auto line_numbers = paragraph(numbers, "right", lc);
        line_numbers->next_to(*code_lines, LEFT);
        auto reference = VMobject::make("VGroup");  // the digits of the suffix on the first line
        auto& fl = first_line->submobjects;
        for (size_t k = fl.size() >= digits ? fl.size() - digits : 0; k < fl.size(); ++k) reference->add(fl[k]);
        if (!line_numbers->submobjects.empty() && !reference->submobjects.empty())
            line_numbers->shift(UP * (reference->get_center().y - line_numbers->submobjects[0]->get_center().y));
        line_numbers->attrs["code_line_numbers"] = 1;  // Code.line_numbers
        self->add(line_numbers);
    }
    // the suffix again: what is left of it is a line of no width, as high as " pA1", for the background
    auto alignment = VMobject::make("VGroup");
    for (size_t i : boundary) {
        if (i >= code_lines->submobjects.size()) continue;
        auto& glyphs = code_lines->submobjects[i]->submobjects;
        size_t n = std::min(suffix_glyphs, glyphs.size());
        for (size_t k = glyphs.size() - n; k < glyphs.size(); ++k) alignment->add(glyphs[k]);
        glyphs.resize(glyphs.size() - n);
    }
    for (auto& l : code_lines->submobjects)  // line.submobjects = [c for c in line if not isinstance(c, Dot)]
        l->submobjects.erase(std::remove_if(l->submobjects.begin(), l->submobjects.end(), [](const MobPtr& c) { return c->attrs.count("text_space") > 0; }), l->submobjects.end());
    Vec3 lo, hi;
    alignment->bounding_box(lo, hi);
    auto marker = VMobject::make("VMobject");
    if (!alignment->submobjects.empty()) {
        Vec3 a{lo.x, lo.y, 0}, b{lo.x, hi.y, 0};
        marker->points = {a, a + (b - a) / 3.0, a + (b - a) * (2.0 / 3.0), b};
    }
    code_lines->attrs["code_lines"] = 1;  // Code.code_lines
    self->add(code_lines);
    auto everything = VMobject::make("VGroup");
    for (auto& s : self->submobjects) everything->add(s);
    if (marker->has_points()) everything->add(marker);
    Color fill = cfg.has_fill_color ? cfg.fill_color : Color::from_hex(tokens.background.size() >= 4 ? tokens.background : "#000000");
    MobPtr buttons;
    if (cfg.background == "window") {
        buttons = VMobject::make("VGroup");
        const char* colours[3] = {"#ff5f56", "#ffbd2e", "#27c93f"};
        for (int i = 0; i < 3; ++i) {
            auto d = Dot(Vec3{0.3 * i, 0, 0}, 0.1);
            Color c = Color::from_hex(colours[i]);
            d->fill_color = c; d->stroke_color = c; d->fill_opacity = 1; d->stroke_width = 0;
            buttons->add(d);
        }
        buttons->next_to(*everything, UP, 0.1);
        buttons->shift(Vec3{everything->get_critical_point(LEFT).x - buttons->get_critical_point(LEFT).x - 0.1, 0, 0});
        everything->add(buttons);
    } else if (cfg.background != "rectangle") throw std::runtime_error("Code: unknown background type: " + cfg.background);
    auto background = SurroundingRectangle(*everything, cfg.buff, cfg.corner_radius);
    background->fill_color = fill;
    background->fill_opacity = cfg.fill_opacity;
    background->stroke_color = cfg.stroke_color;
    background->stroke_width = cfg.stroke_width;
    background->stroke_opacity = cfg.stroke_opacity;
    if (buttons) {
        buttons->shift(UP * 0.1 + LEFT * 0.1);
        background->add(buttons);
    }
    background->attrs["code_background"] = 1;  // Code.background
    self->submobjects.insert(self->submobjects.begin(), background);
    return self;
}

MobPtr make_entry(const std::string& element, const std::string& item, const EntryConfig& c) {
    double fs = c.font_size;
    MobPtr m;
    if (element == "Text") m = Text(item, fs > 0 ? fs : 48, c.font, c.weight, c.slant);
    else if (element == "Paragraph") {
        std::vector<std::string> lines;  // Paragraph: "\n".join(text).split("\n")
        size_t from = 0;
        for (size_t k; (k = item.find('\n', from)) != std::string::npos; from = k + 1) lines.push_back(item.substr(from, k - from));
        lines.push_back(item.substr(from));
        m = Paragraph(lines, "", fs > 0 ? fs : 48, c.font, c.weight, c.slant);
    } else if (element == "Tex") m = fs > 0 ? Tex({item}, fs) : Tex({item});
    else if (element == "Integer" || element == "DecimalNumber") {
        DecimalConfig dc;
        dc.num_decimal_places = c.num_decimal_places;
        dc.include_sign = c.include_sign; dc.group_with_commas = c.group_with_commas; dc.show_ellipsis = c.show_ellipsis;
        dc.unit = c.unit;
        if (fs > 0) dc.font_size = fs;
        double v = 0;
        try {
            size_t used = 0;
            v = std::stod(item, &used);
            if (item.find_first_not_of(" \t", used) != std::string::npos) throw std::invalid_argument("expression");
        } catch (std::exception&) {  // an expression: PI, np.sqrt(2), 1 / 3
            try { v = Lambda("lambda x: " + item).number(0); }
            catch (std::exception&) { throw std::runtime_error(element + ": `" + item + "` is not a number"); }
        }
        m = element == "Integer" ? Integer(v, dc) : DecimalNumber(v, dc);
    } else m = fs > 0 ? MathTex({item}, fs) : MathTex({item});
    if (c.has_color && (element == "Text" || element == "Paragraph")) {  // Text(color=): the glyphs of the SVG have only a fill, the stroke stays white
        for (auto* g : m->family()) { g->fill_gradient.clear(); g->fill_color = c.color; }
    } else if (c.has_color) m->set_color(c.color);
    return m;
}
MobPtr make_entry(const std::string& element, const std::string& item, int places) {
    EntryConfig c;
    c.num_decimal_places = places;
    return make_entry(element, item, c);
}

MobPtr Matrix(const MobGrid& entries, const MatrixConfig& c) {
    auto m = VMobject::make("Matrix");
    auto elements = VMobject::make("VGroup");
    elements->attrs["m_elements"] = 1;
    for (size_t i = 0; i < entries.size(); ++i)
        for (size_t j = 0; j < entries[i].size(); ++j) {
            auto& e = entries[i][j];
            Vec3 at = DOWN * (i * c.v_buff) + RIGHT * (j * c.h_buff);
            e->shift(at - e->get_critical_point(c.element_alignment_corner));  // mob.move_to(at, element_alignment_corner)
            elements->add(e);
        }
    m->attrs["m_rows"] = (double)entries.size();
    m->attrs["m_cols"] = entries.empty() ? 0 : (double)entries[0].size();
    m->add(elements);
    int n = (int)(m->height() / 0.5977) + 1;  // BRACKET_HEIGHT
    std::string rows = "\\begin{array}{c}";
    for (int i = 0; i < n; ++i) rows += "\\quad \\\\";
    rows += "\\end{array}";
    auto bracket = [&](const std::string& tex) { return c.make_bracket ? c.make_bracket(tex) : MathTex({tex}); };
    auto l = bracket("\\left" + c.left_bracket + rows + "\\right.");
    auto r = bracket("\\left." + rows + "\\right" + c.right_bracket);
    if (c.has_bracket_color) { l->set_color(c.bracket_color); r->set_color(c.bracket_color); }
    if (c.stretch_brackets) {
        auto pair = VMobject::make("VGroup");
        pair->add(l);
        pair->add(r);
        pair->stretch_to_fit(m->height() + 2 * c.bracket_v_buff, 1);
    }
    l->next_to(*m, LEFT, c.bracket_h_buff);
    r->next_to(*m, RIGHT, c.bracket_h_buff);
    l->attrs["m_bracket"] = 1;
    r->attrs["m_bracket"] = 2;
    m->add(l);
    m->add(r);
    m->move_to(ORIGIN);
    if (c.add_background_rectangles_to_entries)
        for (auto& e : elements->submobjects) e->submobjects.insert(e->submobjects.begin(), BackgroundRectangle(*e, 0, 0.75));
    if (c.include_background_rectangle) m->submobjects.insert(m->submobjects.begin(), BackgroundRectangle(*m, 0, 0.75));
    return m;
}

MobPtr Table(MobGrid table, const std::vector<MobPtr>& row_labels, const std::vector<MobPtr>& col_labels, MobPtr top_left, double v_buff,
             double h_buff, bool outer, bool inner, const TableOptions& opt) {
    if (table.empty() || table[0].empty()) throw std::runtime_error("Table: the table is empty");
    for (auto& row : table) if (row.size() != table[0].size()) throw std::runtime_error("Not all rows in table have the same length.");
    size_t data_cols = table[0].size();
    if (!row_labels.empty())
        for (size_t k = 0; k < row_labels.size() && k < table.size(); ++k) table[k].insert(table[k].begin(), row_labels[k]);
    if (!col_labels.empty()) {
        std::vector<MobPtr> head = col_labels;
        if (!row_labels.empty()) head.insert(head.begin(), top_left ? top_left : VMobject::make("VMobject"));
        table.insert(table.begin(), head);
    }
    size_t rows = table.size(), cols = 0;
    for (auto& row : table) cols = std::max(cols, row.size());
    // arrange_in_grid(buff=(h_buff, v_buff)): every cell centred in a box as wide as its column and as high as its row
    std::vector<double> widths(cols, 0), heights(rows, 0);
    for (size_t i = 0; i < rows; ++i)
        for (size_t j = 0; j < table[i].size(); ++j) {
            if (table[i][j]->family_with_points().empty()) continue;
            widths[j] = std::max(widths[j], table[i][j]->width());
            heights[i] = std::max(heights[i], table[i][j]->height());
        }
    if (!opt.row_alignments.empty() && opt.row_alignments.size() != rows) throw std::runtime_error("row_alignments has a mismatching size.");
    if (!opt.col_alignments.empty() && opt.col_alignments.size() != cols) throw std::runtime_error("col_alignments has a mismatching size.");
    auto row_dir = [&](size_t i) {  // arrange_in_grid: row_alignments (u, c, d) or cell_alignment * RIGHT
        if (opt.row_alignments.empty()) return Vec3{opt.cell_alignment.x, 0, 0};
        char ch = opt.row_alignments[i];
        if (ch == 'u') return UP;
        if (ch == 'd') return DOWN;
        if (ch == 'c') return Vec3{0, 0, 0};
        throw std::runtime_error("row_alignments: expected u, c or d");
    };
    auto col_dir = [&](size_t j) {  // col_alignments (l, c, r) or cell_alignment * UP
        if (opt.col_alignments.empty()) return Vec3{0, opt.cell_alignment.y, 0};
        char ch = opt.col_alignments[j];
        if (ch == 'l') return LEFT;
        if (ch == 'r') return RIGHT;
        if (ch == 'c') return Vec3{0, 0, 0};
        throw std::runtime_error("col_alignments: expected l, c or r");
    };
    auto m = VMobject::make("Table");
    auto elements = VMobject::make("VGroup");
    elements->attrs["t_elements"] = 1;
    bool dummy = false;
    double y = 0;
    for (size_t i = 0; i < rows; ++i) {
        double x = 0;
        for (size_t j = 0; j < table[i].size(); ++j) {
            auto& e = table[i][j];
            if (!e->family_with_points().empty()) {  // move_to(the cell, row direction + column direction)
                Vec3 al = row_dir(i) + col_dir(j);
                Vec3 target{x + widths[j] / 2 + al.x * widths[j] / 2, y - heights[i] / 2 + al.y * heights[i] / 2, 0};
                e->shift(target - e->get_critical_point(al));
            }
            if (!(i == 0 && j == 0 && e->family_with_points().empty())) elements->add(e);
            else dummy = true;
            x += widths[j] + h_buff;
        }
        y -= heights[i] + v_buff;
    }
    m->add(elements);
    m->move_to(ORIGIN);
    m->attrs["t_rows"] = (double)rows;
    m->attrs["t_cols"] = (double)cols;
    m->attrs["t_dummy"] = dummy ? 1 : 0;
    m->attrs["t_row_labels"] = (double)(row_labels.empty() ? 0 : std::min(row_labels.size(), rows));
    m->attrs["t_col_labels"] = (double)col_labels.size();
    m->attrs["t_top_left"] = (top_left && !row_labels.empty() && !col_labels.empty()) ? 1 : 0;
    m->attrs["t_data_cols"] = (double)data_cols;
    m->attrs["h_buff"] = h_buff;  // Table.scale multiplies them (get_cell needs them)
    m->attrs["v_buff"] = v_buff;
    auto box = [](const std::vector<MobPtr>& cells, Vec3& lo, Vec3& hi) {
        VMobject g;
        for (auto& c : cells) g.submobjects.push_back(c);
        g.bounding_box(lo, hi, true);
    };
    auto row_box = [&](size_t i, Vec3& lo, Vec3& hi) { box(table[i], lo, hi); };
    auto col_box = [&](size_t j, Vec3& lo, Vec3& hi) {
        std::vector<MobPtr> cells;
        for (auto& row : table) if (j < row.size()) cells.push_back(row[j]);
        box(cells, lo, hi);
    };
    Vec3 lo, hi, lo2, hi2;
    double left = m->get_critical_point(LEFT).x - 0.5 * h_buff, right = m->get_critical_point(RIGHT).x + 0.5 * h_buff;
    double top = m->get_critical_point(UP).y + 0.5 * v_buff, bottom = m->get_critical_point(DOWN).y - 0.5 * v_buff;
    std::vector<MobPtr> lines;
    size_t horizontal = 0;
    if (outer) {
        row_box(0, lo, hi);
        lines.push_back(Line({left, hi.y + 0.5 * v_buff, 0}, {right, hi.y + 0.5 * v_buff, 0}));
        row_box(rows - 1, lo, hi);
        lines.push_back(Line({left, lo.y - 0.5 * v_buff, 0}, {right, lo.y - 0.5 * v_buff, 0}));
    }
    if (inner)
        for (size_t k = 0; k + 1 < rows; ++k) {
            row_box(k, lo, hi);
            row_box(k + 1, lo2, hi2);
            double a = hi2.y + 0.5 * (lo.y - hi2.y);
            lines.push_back(Line({left, a, 0}, {right, a, 0}));
        }
    horizontal = lines.size();
    if (outer) {
        col_box(0, lo, hi);
        lines.push_back(Line({lo.x - 0.5 * h_buff, top, 0}, {lo.x - 0.5 * h_buff, bottom, 0}));
        col_box(cols - 1, lo, hi);
        lines.push_back(Line({hi.x + 0.5 * h_buff, top, 0}, {hi.x + 0.5 * h_buff, bottom, 0}));
    }
    if (inner)
        for (size_t k = 0; k + 1 < cols; ++k) {
            col_box(k, lo, hi);
            col_box(k + 1, lo2, hi2);
            double a = lo2.x + 0.5 * (hi.x - lo2.x);
            lines.push_back(Line({a, bottom, 0}, {a, top, 0}));
        }
    for (size_t k = 0; k < lines.size(); ++k) {
        if (opt.line_style) opt.line_style(*lines[k]);
        lines[k]->attrs[k < horizontal ? "t_hline" : "t_vline"] = 1;
        m->add(lines[k]);
    }
    if (opt.add_background_rectangles_to_entries)  // add_background_to_entries(color=entries_background_color)
        for (auto& e : elements->submobjects) {
            auto r = BackgroundRectangle(*e, 0, 0.75);
            r->fill_color = r->stroke_color = opt.entries_background_color;
            e->submobjects.insert(e->submobjects.begin(), r);
            e->hidden_parts["background_rectangle"] = r;
        }
    if (opt.include_background_rectangle) {  // add_background_rectangle(color=background_rectangle_color)
        auto r = BackgroundRectangle(*m, 0, 0.75);
        r->fill_color = r->stroke_color = opt.background_rectangle_color;
        m->submobjects.insert(m->submobjects.begin(), r);
    }
    return m;
}

// ---- accessors of Matrix and Table
bool is_matrix_or_table(const VMobject& m) { return m.attrs.count("m_rows") || m.attrs.count("t_rows"); }

namespace {
MobPtr flagged_child(const VMobject& m, const char* flag) {
    for (auto& s : m.submobjects) if (s->attrs.count(flag)) return s;
    return nullptr;
}
// Table: the entry at grid cell (i, j) of mob_table (labels included), 0-based; nullptr for the removed dummy.
MobPtr table_grid_entry(const VMobject& m, const VMobject& elements, int i, int j) {
    int cols = (int)m.attrs.at("t_cols"), dummy = (int)m.attrs.at("t_dummy");
    int index = i * cols + j - dummy;
    if (dummy && i == 0 && j == 0) return nullptr;
    if (index < 0 || index >= (int)elements.submobjects.size()) throw std::runtime_error("the position is outside the table");
    return elements.submobjects[(size_t)index];
}
}  // namespace

MobPtr matrix_table_part(const MobPtr& mp, const std::string& method, const std::vector<int>& pos) {
    const VMobject& m = *mp;
    bool matrix = m.attrs.count("m_rows") > 0, table = m.attrs.count("t_rows") > 0;
    if (!matrix && !table) return nullptr;
    MobPtr elements = flagged_child(m, matrix ? "m_elements" : "t_elements");
    if (!elements) return nullptr;
    int rows = (int)m.attrs.at(matrix ? "m_rows" : "t_rows"), cols = (int)m.attrs.at(matrix ? "m_cols" : "t_cols");
    auto cell = [&](int i, int j) -> MobPtr {
        if (matrix) return elements->submobjects.at((size_t)(i * cols + j));
        MobPtr e = table_grid_entry(m, *elements, i, j);
        return e ? e : VMobject::make("VMobject");
    };
    if (method == "get_rows" || method == "get_columns") {
        auto g = VMobject::make("VGroup");
        bool by_row = method == "get_rows";
        for (int a = 0; a < (by_row ? rows : cols); ++a) {
            auto part = VMobject::make("VGroup");
            for (int b = 0; b < (by_row ? cols : rows); ++b) part->add(by_row ? cell(a, b) : cell(b, a));
            g->add(part);
        }
        return g;
    }
    if (method == "get_entries" && pos.empty()) return elements;
    if (matrix) {
        if (method == "get_brackets") {
            auto g = VMobject::make("VGroup");
            for (auto& s : m.submobjects) if (s->attrs.count("m_bracket")) g->add(s);
            return g;
        }
        return nullptr;
    }
    // ---- Table
    int row_labels = (int)m.attrs.at("t_row_labels"), col_labels = (int)m.attrs.at("t_col_labels"), top_left = (int)m.attrs.at("t_top_left");
    if (method == "get_entries") {
        if (pos.size() < 2) throw std::runtime_error("get_entries: the position is (row, column)");
        int dummy = (int)m.attrs.at("t_dummy");
        long index = (long)cols * (pos[0] - 1) + pos[1] - 1;
        if (row_labels && col_labels && !top_left) index = (long)cols * (pos[0] - 1) + pos[1] - 2;  // Manim's formula
        (void)dummy;
        if (index < 0) index += (long)elements->submobjects.size();  // self.elements[index]: Python counts a negative index from the end
        if (index < 0 || index >= (long)elements->submobjects.size()) throw std::runtime_error("get_entries: the position is outside the table");
        return elements->submobjects[(size_t)index];
    }
    if (method == "get_entries_without_labels") {
        int data_cols = (int)m.attrs.at("t_data_cols"), data_rows = rows - (col_labels ? 1 : 0);
        auto data = [&](int r, int c) -> MobPtr {
            auto e = table_grid_entry(m, *elements, r + (col_labels ? 1 : 0), c + (row_labels ? 1 : 0));
            return e ? e : VMobject::make("VMobject");
        };
        if (!pos.empty()) {
            if (pos.size() < 2 || pos[0] < 1 || pos[1] < 1 || pos[0] > data_rows || pos[1] > data_cols)
                throw std::runtime_error("get_entries_without_labels: the position is outside the table");
            return data(pos[0] - 1, pos[1] - 1);
        }
        auto g = VMobject::make("VGroup");
        for (int r = 0; r < data_rows; ++r) for (int c = 0; c < data_cols; ++c) g->add(data(r, c));
        return g;
    }
    if (method == "get_horizontal_lines" || method == "get_vertical_lines") {
        auto g = VMobject::make("VGroup");
        const char* flag = method == "get_horizontal_lines" ? "t_hline" : "t_vline";
        for (auto& s : m.submobjects) if (s->attrs.count(flag)) g->add(s);
        return g;
    }
    if (method == "get_row_labels" || method == "get_col_labels" || method == "get_labels") {
        auto g = VMobject::make("VGroup");
        // (a first element without points was removed from the elements, as in Manim: also a label whose formula is not compiled yet)
        auto add = [&](int i, int j) { if (auto e = table_grid_entry(m, *elements, i, j)) g->add(e); };
        if (method == "get_labels" && top_left) add(0, 0);
        if (method != "get_row_labels")
            for (int j = 0; j < (int)m.attrs.at("t_data_cols") && col_labels; ++j) add(0, j + (row_labels ? 1 : 0));
        if (method != "get_col_labels")
            for (int i = 0; i < row_labels; ++i) add(i + (col_labels ? 1 : 0), 0);
        return g;
    }
    return nullptr;
}

MobPtr table_cell(const MobPtr& mp, const std::vector<int>& pos) {
    const VMobject& m = *mp;
    if (!m.attrs.count("t_rows")) throw std::runtime_error("get_cell: the object is not a Table");
    int r = pos.size() > 0 ? pos[0] : 1, c = pos.size() > 1 ? pos[1] : 1;
    auto rows = matrix_table_part(mp, "get_rows"), cols = matrix_table_part(mp, "get_columns");
    if (r < 1 || c < 1 || r > (int)rows->submobjects.size() || c > (int)cols->submobjects.size())
        throw std::runtime_error("get_cell: the position is outside the table");
    auto& row = *rows->submobjects[(size_t)r - 1];
    auto& col = *cols->submobjects[(size_t)c - 1];
    double hb = m.attrs.at("h_buff"), vb = m.attrs.at("v_buff");
    double left = col.get_critical_point(LEFT).x - hb / 2, right = col.get_critical_point(RIGHT).x + hb / 2;
    double top = row.get_critical_point(UP).y + vb / 2, bottom = row.get_critical_point(DOWN).y - vb / 2;
    return Polygon({{left, top, 0}, {right, top, 0}, {right, bottom, 0}, {left, bottom, 0}});
}

// ------------------------------------------------------------------ labels
MobPtr BraceLabel(const VMobject& obj, const std::vector<std::string>& text, const Vec3& direction, const std::string& ctor, double font_size,
                  double buff, double sharpness, const std::function<void(VMobject&)>& brace_style) {
    size_t tip_index = 0;
    auto brace = Brace(obj, direction, buff, sharpness, &tip_index);  // Brace(obj, brace_direction, buff, **brace_config)
    if (brace_style) brace_style(*brace);
    if (text.empty()) throw std::runtime_error(ctor + ": no text");
    if (ctor == "Text" && text.size() > 1) throw std::runtime_error("Text takes a single string (a list of strings is for MathTex and Tex)");
    MobPtr label = ctor == "Text" ? Text(text[0], font_size) : ctor == "Tex" ? Tex(text, font_size) : MathTex(text, font_size);
    // Brace.put_at_tip: next to the tip, on the side the brace points to
    Vec3 tip = brace->points[tip_index], dir = (tip - brace->get_center()).normalized();
    dir = {std::nearbyint(dir.x), std::nearbyint(dir.y), 0};
    label->shift(tip - label->get_critical_point(-dir) + dir * 0.25);
    auto m = VMobject::make(ctor == "Text" ? "BraceText" : "BraceLabel");
    m->add(brace);
    m->add(label);
    m->attrs["brace_dir_x"] = direction.x;  // shift_brace reuses brace_direction
    m->attrs["brace_dir_y"] = direction.y;
    m->attrs["brace_dir_z"] = direction.z;
    m->attrs["label_ctor"] = ctor == "Text" ? 2 : ctor == "Tex" ? 1 : 0;  // change_label
    return m;
}
MobPtr BraceLabel(const VMobject& obj, const std::string& text, const Vec3& direction, const std::string& ctor, double font_size,
                  double buff) {
    return BraceLabel(obj, std::vector<std::string>{text}, direction, ctor, font_size, buff);
}

MobPtr LabeledDot(const std::string& label, double radius, double buff, const Vec3& point, MobPtr rendered, int num_components) {
    MobPtr lab = rendered ? rendered->copy() : MathTex({label}, 48, "align*", " ", {}, {}, Color{0, 0, 0, 1});  // a Tex / Text / MathTex label is used as it is
    if (radius < 0) radius = buff + std::hypot(lab->width(), lab->height()) / 2;
    auto m = Dot(point, radius, num_components);
    m->type_name = "LabeledDot";
    lab->move_to(m->get_center());
    m->add(lab);
    return m;
}

MobPtr Label(const LabelConfig& c) {
    MobPtr lab = c.rendered ? c.rendered->copy() : MathTex({c.text}, c.font_size);
    if (!c.rendered) {  // MathTex(label, **label_config)
        lab->set_color(c.color ? *c.color : Color{1, 1, 1, 1});
        for (auto* x : lab->family()) {
            // (measured in Manim 0.22.1: with stroke_color alone the fill takes it too; with fill_color alone the stroke is WHITE,
            // whatever `color` says)
            if (c.fill_color || c.stroke_color) x->fill_color = c.fill_color ? *c.fill_color : *c.stroke_color;
            if (c.fill_color || c.stroke_color) x->stroke_color = c.stroke_color ? *c.stroke_color : Color{1, 1, 1, 1};
            if (c.fill_opacity) x->fill_opacity = *c.fill_opacity;
            if (c.stroke_width) x->stroke_width = *c.stroke_width;
            if (c.stroke_opacity) x->stroke_opacity = *c.stroke_opacity;
        }
    }
    // BackgroundRectangle(label, **box_config) and SurroundingRectangle(label, **frame_config)
    double bx = c.box.buff.value_or(0.05), fx = c.frame.buff.value_or(0.05);
    auto box = BackgroundRectangle(*lab, bx, c.box.buff_y.value_or(bx), c.box.fill_opacity.value_or(1.0), c.box.corner_radius.value_or(0.0));
    box->stroke_width = c.box.stroke_width.value_or(0.5);
    if (c.box.stroke_opacity) box->stroke_opacity = *c.box.stroke_opacity;
    if (c.box.color) box->fill_color = box->stroke_color = *c.box.color;
    if (c.box.fill_color) box->fill_color = *c.box.fill_color;
    if (c.box.stroke_color) box->stroke_color = *c.box.stroke_color;
    auto frame = SurroundingRectangle(*lab, fx, c.frame.buff_y.value_or(fx), c.frame.corner_radius.value_or(0.0));
    frame->stroke_color = frame->fill_color = c.frame.color ? *c.frame.color : Color{1, 1, 1, 1};
    if (c.frame.fill_color) frame->fill_color = *c.frame.fill_color;
    if (c.frame.stroke_color) frame->stroke_color = *c.frame.stroke_color;
    frame->stroke_width = c.frame.stroke_width.value_or(0.5);
    if (c.frame.fill_opacity) frame->fill_opacity = *c.frame.fill_opacity;
    if (c.frame.stroke_opacity) frame->stroke_opacity = *c.frame.stroke_opacity;
    auto m = VGroup({box, lab, frame});
    m->type_name = "Label";
    return m;
}

MobPtr Label(const std::string& label, double font_size) {
    LabelConfig c;
    c.text = label;
    c.font_size = font_size;
    return Label(c);
}

MobPtr LabeledLine(MobPtr m, const LabelConfig& c, double label_position, bool arrow) {
    m->type_name = arrow ? "LabeledArrow" : "LabeledLine";
    Vec3 s, e;
    line_ends(*m, s, e);
    auto lab = Label(c);
    lab->move_to(s + (e - s) * label_position);
    m->add(lab);
    return m;
}

MobPtr LabeledLine(const std::string& label, double label_position, const Vec3& start, const Vec3& end, bool arrow) {
    LabelConfig c;
    c.text = label;
    return LabeledLine(arrow ? Arrow(start, end) : Line(start, end), c, label_position, arrow);
}

// ---------------------------------------------------------------------------------------------- Typst
namespace {

const char* TYPST_SCRIPT =
    "import sys\n"
    "try:\n"
    "    import typst\n"
    "    data = typst.compile(sys.argv[1], format='svg')\n"
    "    open(sys.argv[2], 'wb').write(data)\n"
    "except BaseException as e:\n"
    "    open(sys.argv[3], 'w', encoding='utf-8').write(type(e).__name__ + ': ' + str(e))\n"
    "    sys.exit(1)\n";

// The SVG of a Typst document: from tex_directory(), or made there.
std::string make_typst_svg(const std::string& source) {
    fs::path dir = fs::u8path(tex_directory());
    fs::create_directories(dir);
    const std::string name = "typst_" + hash16(source);
    const fs::path svg = dir / (name + ".svg");
    if (fs::exists(svg)) return read_file(svg);
    write_shared_file(dir / (name + ".typ"), source);
    write_shared_file(dir / "typst_compile.py", TYPST_SCRIPT);
    const std::string d = fs::absolute(dir).u8string(), job = name + unique_suffix();
    const fs::path made = dir / (job + ".svg"), log = dir / (job + ".log");
    const char* py = std::getenv("MANIMCPP_PYTHON");
    std::string exe = py && *py ? std::string("\"") + py + "\"" : "python";
    std::error_code ec;
    if (run_in_dir(d, exe + " typst_compile.py " + name + ".typ " + job + ".svg " + job + ".log") != 0) fs::remove(made, ec);
    if (!fs::exists(made)) run_in_dir(d, "typst compile " + name + ".typ " + job + ".svg");  // the program, when there is one
    if (!fs::exists(made)) {
        std::string err = read_file(log);
        fs::remove(log, ec);
        if (err.empty() || err.find("ModuleNotFoundError") != std::string::npos || err.find("ImportError") != std::string::npos)
            throw std::runtime_error("Typst needs the 'typst' Python package (pip install typst) for `python` (or MANIMCPP_PYTHON), or the typst program on PATH");
        if (err.size() > 300) err.resize(300);
        throw std::runtime_error("Typst: " + err);
    }
    fs::remove(log, ec);
    std::string text = read_file(made);
    publish_file(made, svg);
    return text;
}

// The same, compiled once and kept in memory. An error is not kept.
std::shared_ptr<const std::string> typst_svg(const std::string& source) {
    static OnceCache<std::string> cache(512);
    return cache.get(source, [&] { return make_typst_svg(source); });
}

// "{{ a^2 + b^2 : lhs }} = {{ c^2 }}" -> "a^2 + b^2 = c^2": Manim's groups only name parts, they are typeset as their contents.
std::string strip_typst_groups(std::string t) {
    for (;;) {
        size_t close = t.find("}}");
        if (close == std::string::npos) return t;
        size_t open = t.rfind("{{", close);
        if (open == std::string::npos) return t;
        std::string body = t.substr(open + 2, close - open - 2);
        size_t colon = body.rfind(':');
        if (colon != std::string::npos) {  // ": label" at the end
            size_t k = colon + 1;
            while (k < body.size() && std::isspace((unsigned char)body[k])) ++k;
            size_t e = k;
            while (e < body.size() && (std::isalnum((unsigned char)body[e]) || body[e] == '_' || body[e] == '-')) ++e;
            size_t rest = e;
            while (rest < body.size() && std::isspace((unsigned char)body[rest])) ++rest;
            if (e > k && rest == body.size() && (std::isalpha((unsigned char)body[k]) || body[k] == '_')) body.resize(colon);
        }
        t = t.substr(0, open) + " " + body + " " + t.substr(close + 2);
    }
}

}  // namespace

MobPtr Typst(const std::string& typst_code, double font_size, const std::string& typst_preamble, bool math, double height,
             bool should_center, const Color& color) {
    // manim.utils.typst_file_writing.TYPST_TEMPLATE, compiled at 10pt
    std::string source = "#set page(width: auto, height: auto, margin: 0pt, fill: none)\n#set text(size: 10pt)\n" + typst_preamble + "\n" +
                         (math ? "$ " + strip_typst_groups(typst_code) + " $" : typst_code) + "\n";
    auto g = VMobject::make(math ? "MathTypst" : "Typst");
    for (auto& s : parse_svg(*typst_svg(source))) g->add(s.mob);
    g->rotate(PI, RIGHT);  // SVG's y axis points down
    for (auto* m : g->family()) for (auto& p : m->points) p.z = 0;
    if (should_center) g->move_to(ORIGIN);
    // what Typst draws with a line (fraction bars, underlines): the width in SVG units and the size it belongs to
    auto black = [](const Color& c) { return c.r == 0 && c.g == 0 && c.b == 0; };
    for (auto& m : g->submobjects) {
        if (m->stroke_width > 0) {
            m->attrs["typst_source_stroke_width"] = m->stroke_width;
            m->attrs["typst_reference_size"] = std::max(m->width(), m->height());
        }
        // Typst.init_colors: what is black gets the colour of the mobject (white); explicitly coloured parts keep theirs
        if (black(m->fill_color)) m->fill_color = color;
        if (black(m->stroke_color)) m->stroke_color = color;
    }
    if (height > 0 && g->height() > 1e-12) g->scale(height / g->height());
    g->attrs["tex_initial_height"] = g->height();  // initial_height, for the font_size setter
    if (height <= 0) g->scale(font_size / 960.0);  // SCALE_FACTOR_PER_FONT_POINT
    typst_refresh_strokes(*g);
    return g;
}

// Typst._refresh_svg_stroke_widths: pixels per unit of Manim's default frame, and an empirical 0.5
void typst_refresh_strokes(VMobject& g) {
    const double pixels_per_unit = 1920.0 / (8.0 * 16.0 / 9.0);
    for (auto& m : g.submobjects) {
        auto src = m->attrs.find("typst_source_stroke_width"), ref = m->attrs.find("typst_reference_size");
        if (src == m->attrs.end() || ref == m->attrs.end() || ref->second <= 0) continue;
        m->stroke_width = src->second * std::max(m->width(), m->height()) / ref->second * pixels_per_unit * 0.5;
    }
}

}  // namespace mc
