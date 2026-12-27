/* What every program needs and has no window: text, files, settings in memory, JSON, regular
 * expressions, commands, threads.  Everything counts and cuts text in characters, not bytes. */
#pragma once
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

#include <gio/gio.h>

#define VERSION_TEXT CHEETAH_VERSION

using Str = std::string;
using View = std::string_view;
using Strs = std::vector<std::string>;
template <class T> using Vec = std::vector<T>;

/* ---- values of any kind, for fmt() and for properties ---- */
struct Arg {
    enum Kind { INT, REAL, TEXT, POINTER } kind;
    int64_t i = 0;
    double d = 0;
    View s;
    const void *p = nullptr;
    template <class T, std::enable_if_t<std::is_integral_v<T> || std::is_enum_v<T>, int> = 0> Arg(T v) : kind(INT), i((int64_t)v) {}
    Arg(double v) : kind(REAL), d(v) {}
    Arg(const char *v) : kind(v ? TEXT : POINTER), s(v ? v : "") {}
    Arg(char *v) : Arg((const char *)v) {}
    Arg(const Str &v) : kind(TEXT), s(v) {}
    Arg(View v) : kind(TEXT), s(v) {}
    Arg(std::nullptr_t) : kind(POINTER) {}
    template <class T, std::enable_if_t<!std::is_same_v<std::remove_cv_t<T>, char>, int> = 0> Arg(T *v) : kind(POINTER), p(v) {}
};
/* As the % of Python: %d %s %x %X %f %e %g %c %% with flags, width and precision, also as *.  Never uses the comma of a language. */
Str fmt_(const char *f, const Arg *a, size_t n);
template <class... A> Str fmt(const char *f, const A &...a)
{
    if constexpr (sizeof...(A) == 0) return fmt_(f, nullptr, 0);
    else { const Arg v[] = { Arg(a)... }; return fmt_(f, v, sizeof...(A)); }
}

/* ---- text ---- */
Str strip(View s, View chars = "");                 // no chars: white space, that of Unicode too
Str lstrip(View s, View chars = "");
Str rstrip(View s, View chars = "");
Strs split(View s, View sep, int most = -1);        // keeps empty pieces
Strs words_of(View s, int most = -1);               // split at white space, without empty pieces
Strs lines_of(View s);                              // splitlines()
Str join(View sep, const Strs &v);
Str swap_all(View s, View from, View to);
bool has(View s, View part);
bool has(const Strs &v, View s);
Str lower(View s);
Str upper(View s);
Str fold(View s);                                   // casefold()
int64_t length(View s);                             // in characters
Str cut(View s, int64_t from, int64_t to = INT64_MAX);      // s[from:to], negative from the end
size_t byte_at(View s, int64_t chars);
Vec<gunichar> chars(View s);
Str utf8(gunichar c);
Str utf8(const Vec<gunichar> &v);
struct Parts { Str a, sep, b; };
Parts partition(View s, View sep);
Parts rpartition(View s, View sep);
Str valid(View s);                                  // bytes that are not UTF-8 become U+FFFD, as errors="replace"
Str decode(View bytes, const char *charset, bool *ok = nullptr);
bool all_digits(View s);
std::optional<int64_t> to_int(View s, int base = 10);       // int(): spaces and a sign are fine, anything else is not
std::optional<double> to_real(View s);
Str real_text(double v);                            // repr(): the shortest digits that give v again
inline int64_t nearest(double v) { return (int64_t)std::nearbyint(v); }         // round(): a half goes to the even neighbour
Str grouped(int64_t n);                             // 1,234,567
Str plural(int64_t n, const char *one, const char *many = nullptr);
Str take(char *s);                                  // a g_malloc'ed string, which is freed; "" for NULL
inline const char *or_null(const Str &s) { return s.empty() ? nullptr : s.c_str(); }
Str markup(View s);
Str quote(View s, View safe = "/");                 // for URLs
Str unquote(View s);
Str shell_quote(View s);
std::optional<Strs> shell_split(View s);
int natural_compare(View a, View b);

/* ---- errors ---- */
struct Trouble : std::runtime_error {
    int code = 0;
    GQuark domain = 0;
    explicit Trouble(const Str &m, int c = 0, GQuark d = 0) : std::runtime_error(m), code(c), domain(d) {}
};
[[noreturn]] void os_error(int e);                  // Trouble with the text of errno and its number
Str repr(View s);                                   // repr() of a text: 'in quotes'
[[noreturn]] void file_error(int e, const Str &path, const Str &other = "");          // the same with the words of str(OSError): [Errno 2] No such file or directory: '/x'
struct Err {                                        // pass &e where a GError ** is wanted
    GError *e = nullptr;
    Err() = default;
    Err(const Err &) = delete;
    ~Err() { g_clear_error(&e); }
    GError **operator&() { g_clear_error(&e); return &e; }
    explicit operator bool() const { return e; }
    Str text() const { return e ? e->message : ""; }
    void raise() { if (e) throw Trouble(e->message, e->code, e->domain); }
    bool is(GQuark d, int c) const { return e && g_error_matches(e, d, c); }
};
void complain(const char *where, const char *what);

/* ---- files; the ones that return a Str or nothing throw Trouble ---- */
Str path_join(View a, View b);
template <class... T> Str path_join(View a, View b, T... c) { return path_join(path_join(a, b), c...); }
Str base_name(View p);
Str dir_name(View p);
std::pair<Str, Str> split_ext(View p);              // os.path.splitext
Str norm_path(View p);
Str abs_path(View p);
Str real_path(View p, bool strict = false);          // strict: throws when something other than a missing file is in the way
Str rel_path(View p, View from);
Str home();
Str expand_home(View p);
bool exists(const Str &p);
bool l_exists(const Str &p);
bool is_dir(const Str &p);
bool is_file(const Str &p);
bool is_link(const Str &p);
int64_t file_size(const Str &p);                    // -1 if there is none
Strs list_dir(const Str &p, bool *ok = nullptr);    // unsorted, as the disk has them
Str read_file(const Str &p);
Str read_or(const Str &p, View otherwise = "");     // text, with bad bytes replaced
void write_file(const Str &p, View data);
void replace_file(const Str &p, View data);         // through a new file next to it
bool make_dirs(const Str &p, int mode = 0777);
void remove_tree(const Str &p);
Str which(const Str &program);
Str temp_dir(const char *prefix);
Str user_config();
Str user_data();
Str user_cache();
Str data_path(const Str &rest);                     // a file from the installed share/cheetah folder or the source tree
Str env(const char *n, const char *otherwise = "");
Str uri_of(const Str &path);
Str path_of_uri(const Str &uri);                    // "" if it is not a file here

/* ---- regular expressions, in UTF-8 as Python's ---- */
struct Match {
    std::shared_ptr<const Str> text;                // all matches of one text share it
    Vec<std::pair<int, int>> at;                    // in bytes; -1 for a group that took no part
    explicit operator bool() const { return !at.empty(); }
    Str operator[](size_t n) const { return n < at.size() && at[n].first >= 0 ? text->substr(at[n].first, at[n].second - at[n].first) : Str(); }
    bool took(size_t n) const { return n < at.size() && at[n].first >= 0; }
    int start(size_t n = 0) const { return at[n].first; }
    int end(size_t n = 0) const { return at[n].second; }
};
struct Re {
    GRegex *r;
    explicit Re(const char *pattern, const char *flags = "");        // i m s x; b for bytes
    ~Re() { g_regex_unref(r); }
    Re(const Re &) = delete;
    Match search(View s, size_t from = 0) const;
    Match match(View s) const;                      // at the start
    Match full(View s) const;
    Vec<Match> all(View s) const;
    Str sub(View s, View plain) const;              // the replacement as it is
    Str sub(View s, const std::function<Str(const Match &)> &fn) const;
    Strs split(View s) const;
    explicit Re(GRegex *g) : r(g) {}
};

/* ---- JSON, which keeps the order of keys ---- */
struct Json {
    enum Kind { NUL, BOOL, INT, REAL, TEXT, LIST, DICT } kind = NUL;
    bool b = false;
    int64_t i = 0;
    double d = 0;
    Str s;
    Vec<Json> list;
    Vec<std::pair<Str, Json>> dict;
    Json() = default;
    Json(std::nullptr_t) {}
    Json(bool v) : kind(BOOL), b(v) {}
    template <class T, std::enable_if_t<std::is_integral_v<T> && !std::is_same_v<T, bool>, int> = 0> Json(T v) : kind(INT), i(v) {}
    Json(double v) : kind(REAL), d(v) {}
    Json(const char *v) : kind(TEXT), s(v) {}
    Json(const Str &v) : kind(TEXT), s(v) {}
    Json(const Strs &v) : kind(LIST) { for (auto &x : v) list.emplace_back(x); }
    static Json array(Vec<Json> v = {}) { Json j; j.kind = LIST; j.list = std::move(v); return j; }
    static Json object(Vec<std::pair<Str, Json>> v = {}) { Json j; j.kind = DICT; j.dict = std::move(v); return j; }
    static Json parse(View text);                   // throws Trouble
    Str dump(int indent = -1, bool ascii = false, bool sort = false) const;
    bool is(Kind k) const { return kind == k; }
    bool number() const { return kind == INT || kind == REAL; }
    const Json *find(View k) const;
    bool has(View k) const { return find(k); }
    const Json &operator[](View k) const;           // null if there is none
    Json &at(View k);                               // made if there is none
    void set(View k, Json v) { at(k) = std::move(v); }
    bool remove(View k);
    Str text(View otherwise = "") const { return kind == TEXT ? s : Str(otherwise); }
    double real(double o = 0) const { return kind == REAL ? d : kind == INT ? (double)i : kind == BOOL ? b : o; }
    int64_t whole(int64_t o = 0) const { return kind == INT ? i : kind == REAL ? (int64_t)d : kind == BOOL ? b : o; }
    bool truth() const;
    bool operator==(const Json &o) const;
};

/* ---- commands ---- */
struct Ran { int status = 127; Str out, err; bool started = false, late = false; };
Ran run_wait(const Strs &argv, double timeout = 0, const Str *input = nullptr, const Str &cwd = "", const Strs &extra_env = {});   // status as Python's returncode
/* Starts a program with these descriptors, -1 for ours, and returns its number; wait_for() gives what Python calls the returncode.
 * Throws Trouble, like Popen, if it cannot be started.  session: in a session of its own, so that all it starts can be stopped. */
struct StartLook { int in = -1, out = -1, err = -1; Str cwd; Strs extra_env; bool session = false; };
pid_t start_program(const Strs &argv, const StartLook &o);
int wait_for(pid_t pid);
Ran run_silent(const Strs &argv, double timeout = 0);       // its three descriptors go to /dev/null, and only its own end is waited for
Str output(const Strs &argv, double timeout = 5);   // what it says, "" if it cannot be run
bool spawn(const Strs &argv, const Str &cwd = "");  // a program that outlives us; false if it is not installed

/* ---- the main loop and threads ---- */
guint after_(guint ms, std::function<bool()> f, int priority = G_PRIORITY_DEFAULT);
guint idle_(std::function<bool()> f, int priority = G_PRIORITY_DEFAULT_IDLE);
template <class F> std::function<bool()> again_if(F f)
{
    if constexpr (std::is_same_v<std::invoke_result_t<F>, bool>) return f;
    else return [f = std::move(f)]() mutable { f(); return false; };
}
template <class F> guint after(guint ms, F f) { return after_(ms, again_if(std::move(f))); }         // a function that returns true runs again
template <class F> guint idle(F f, int priority = G_PRIORITY_DEFAULT_IDLE) { return idle_(again_if(std::move(f)), priority); }
guint after_s_(guint s, std::function<bool()> f);
template <class F> guint after_s(guint s, F f) { return after_s_(s, again_if(std::move(f))); }          // timeout_add_seconds: at a full second, with others
void stop(guint &id);                               // a source, if it is still there
void thread(std::function<void()> f);
bool on_main();
double monotonic();
double now();                                       // time.time()

/* ---- objects that callbacks may outlive ---- */
struct Obj {
    std::atomic<int> refs{0};
    virtual ~Obj() = default;
    void hold() { refs++; }
    void drop();
    Obj() = default;
    Obj(const Obj &) = delete;
};
template <class T> struct Keep {
    T *p = nullptr;
    Keep() = default;
    Keep(T *t) : p(t) { if (p) p->hold(); }
    Keep(const Keep &o) : Keep(o.p) {}
    Keep(Keep &&o) noexcept : p(o.p) { o.p = nullptr; }
    template <class U, std::enable_if_t<std::is_base_of_v<T, U>, int> = 0> Keep(const Keep<U> &o) : Keep(o.p) {}
    Keep &operator=(Keep o) { std::swap(p, o.p); return *this; }
    ~Keep() { if (p) p->drop(); }
    T *operator->() const { return p; }
    T &operator*() const { return *p; }
    operator T *() const { return p; }
};

/* a GObject we hold on to */
template <class T> struct Ref {
    T *p = nullptr;
    Ref() = default;
    Ref(std::nullptr_t) {}
    Ref(T *t) : p(t) { if (p) g_object_ref_sink(p); }
    Ref(const Ref &o) : p(o.p) { if (p) g_object_ref(p); }
    Ref(Ref &&o) noexcept : p(o.p) { o.p = nullptr; }
    static Ref own(T *t) { Ref r; r.p = t; return r; }          // takes over a reference
    Ref &operator=(Ref o) { std::swap(p, o.p); return *this; }
    ~Ref() { if (p) g_object_unref(p); }
    operator T *() const { return p; }
    T *operator->() const { return p; }
    explicit operator bool() const { return p; }
};
template <class T> Ref<T> own(T *t) { return Ref<T>::own(t); }
