/* Text, files, JSON, commands and threads: see base.h. */
#include "base.h"

#include <charconv>
#include <cerrno>
#include <climits>
#include <cmath>
#include <cstring>
#include <fcntl.h>
#include <ftw.h>
#include <poll.h>
#include <pwd.h>
#include <signal.h>
#include <spawn.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>

extern char **environ;

/* ---- fmt ---- */
static Str pad(Str s, int width, bool left, bool zero)
{
    int64_t n = length(s);
    if (n >= width) return s;
    Str fill(width - n, zero && !left ? '0' : ' ');
    if (left) return s + fill;
    if (zero && !s.empty() && (s[0] == '-' || s[0] == '+')) return s.substr(0, 1) + fill + s.substr(1);
    return fill + s;
}

Str fmt_(const char *f, const Arg *a, size_t n)
{
    Str out;
    size_t k = 0;
    auto next = [&]() -> const Arg & { if (k >= n) throw Trouble(Str("not enough values for ") + f); return a[k++]; };
    auto whole = [&](const Arg &v) -> int64_t { return v.kind == Arg::REAL ? (int64_t)v.d : v.i; };
    auto real = [&](const Arg &v) { return v.kind == Arg::REAL ? v.d : (double)v.i; };
    while (*f) {
        if (*f != '%') { const char *e = strchrnul(f, '%'); out.append(f, e); f = e; continue; }
        f++;
        bool left = false, zero = false, plus = false, alt = false, space = false;
        for (;; f++) {
            if (*f == '-') left = true; else if (*f == '0') zero = true; else if (*f == '+') plus = true; else if (*f == '#') alt = true; else if (*f == ' ') space = true; else break;
        }
        int width = 0, prec = -1;
        if (*f == '*') { width = (int)whole(next()); f++; if (width < 0) { left = true; width = -width; } }
        else while (g_ascii_isdigit(*f)) width = width * 10 + *f++ - '0';
        if (*f == '.') {
            f++; prec = 0;
            if (*f == '*') { prec = (int)whole(next()); f++; }
            else while (g_ascii_isdigit(*f)) prec = prec * 10 + *f++ - '0';
        }
        char c = *f ? *f++ : 0, b[512];
        Str s;
        switch (c) {
        case '%': out += '%'; continue;
        case 'd': case 'i': case 'x': case 'X': case 'o': {
            int64_t v = whole(next());
            uint64_t u = v < 0 ? 0 - (uint64_t)v : (uint64_t)v;
            snprintf(b, sizeof b, c == 'x' ? "%lx" : c == 'X' ? "%lX" : c == 'o' ? "%lo" : "%lu", (unsigned long)u);
            s = b;
            if ((int)s.size() < prec) s.insert(0, prec - s.size(), '0');
            if (alt && c != 'd' && c != 'i') s = Str("0") + c + s;
            if (v < 0) s = "-" + s; else if (plus) s = "+" + s; else if (space) s = " " + s;
            break; }
        case 'e': case 'E': case 'f': case 'F': case 'g': case 'G': {
            double v = real(next());
            if (!std::isfinite(v)) { s = std::isnan(v) ? "nan" : v < 0 ? "-inf" : "inf"; zero = false; }
            else {
                char spec[16];
                snprintf(spec, sizeof spec, "%%%s.%d%c", alt ? "#" : "", prec < 0 ? 6 : MIN(prec, 100), c == 'F' ? 'f' : c);
                g_ascii_formatd(b, sizeof b, spec, v); s = b;
            }
            if (plus && s[0] != '-') s = "+" + s; else if (space && s[0] != '-') s = " " + s;
            break; }
        case 'c': { const Arg &v = next(); s = v.kind == Arg::TEXT ? Str(v.s) : utf8((gunichar)v.i); zero = false; break; }
        case 's': case 'r': {
            const Arg &v = next();
            s = v.kind == Arg::TEXT ? Str(v.s) : v.kind == Arg::INT ? std::to_string(v.i) : v.kind == Arg::REAL ? real_text(v.d) : Str("None");
            if (prec >= 0) s = cut(s, 0, prec);
            zero = false; break; }
        default: throw Trouble(Str("unknown conversion %") + c);
        }
        out += pad(std::move(s), width, left, zero);
    }
    return out;
}

/* ---- text ---- */
static bool space(gunichar c) { return c == ' ' || (c >= 9 && c <= 13) || (c >= 0x1c && c <= 0x1f) || c == 0x85 || c == 0xa0 || (c > 0xa0 && g_unichar_isspace(c)); }
static bool among(gunichar c, View set) { return set.empty() ? space(c) : c < 0x80 ? set.find((char)c) != View::npos : has(set, utf8(c)); }
/* the character at p, and where the next begins; a stray byte counts as one */
static gunichar step(const char *&p, const char *end)
{
    if ((unsigned char)*p < 0x80) return (unsigned char)*p++;
    gunichar c = g_utf8_get_char_validated(p, end - p);
    if (c >= (gunichar)-2) { p++; return 0xfffd; }
    p = g_utf8_next_char(p);
    return c;
}

Str lstrip(View s, View set)
{
    const char *p = s.data(), *end = p + s.size();
    while (p < end) { const char *q = p; if (!among(step(q, end), set)) break; p = q; }
    return Str(p, end);
}

Str rstrip(View s, View set)
{
    const char *b = s.data(), *end = b + s.size();
    while (end > b) {
        const char *q = end - 1;
        while (q > b && ((unsigned char)*q & 0xc0) == 0x80) q--;
        const char *r = q;
        if (!among(step(r, end), set)) break;
        end = q;
    }
    return Str(b, end);
}

Str strip(View s, View set) { return lstrip(rstrip(s, set), set); }

Strs split(View s, View sep, int most)
{
    Strs out;
    size_t at = 0;
    while (most < 0 || (int)out.size() < most) {
        size_t n = s.find(sep, at);
        if (n == View::npos) break;
        out.emplace_back(s.substr(at, n - at)); at = n + sep.size();
    }
    out.emplace_back(s.substr(at));
    return out;
}

Strs words_of(View s, int most)
{
    Strs out;
    const char *p = s.data(), *end = p + s.size();
    while (p < end) {
        const char *q = p;
        if (space(step(q, end))) { p = q; continue; }
        if (most >= 0 && (int)out.size() == most) { out.push_back(rstrip(View(p, end - p))); break; }
        const char *b = p;
        while (p < end) { q = p; if (space(step(q, end))) break; p = q; }
        out.emplace_back(b, p);
    }
    return out;
}

Strs lines_of(View s)
{
    Strs out;
    const char *p = s.data(), *end = p + s.size(), *b = p;
    while (p < end) {
        const char *q = p;
        gunichar c = step(q, end);
        if (c == '\n' || c == '\r' || c == 11 || c == 12 || (c >= 0x1c && c <= 0x1e) || c == 0x85 || c == 0x2028 || c == 0x2029) {
            out.emplace_back(b, p);
            if (c == '\r' && q < end && *q == '\n') q++;
            b = q;
        }
        p = q;
    }
    if (b < end) out.emplace_back(b, end);
    return out;
}

Str join(View sep, const Strs &v)
{
    Str out;
    for (size_t i = 0; i < v.size(); i++) { if (i) out += sep; out += v[i]; }
    return out;
}

Str swap_all(View s, View from, View to)
{
    Str out;
    size_t at = 0, n;
    if (from.empty()) return Str(s);
    while ((n = s.find(from, at)) != View::npos) { out += s.substr(at, n - at); out += to; at = n + from.size(); }
    return out += s.substr(at);
}

bool has(View s, View part) { return s.find(part) != View::npos; }
bool has(const Strs &v, View s) { for (auto &x : v) if (x == s) return true; return false; }
Str take(char *s) { Str r = s ? s : ""; g_free(s); return r; }
/* Python's lower(), upper() and casefold(): the same in every language, where g_utf8_strdown() makes a dotless i in Turkish.
 * GLib leaves letters in circles and Roman numbers alone. */
static bool cased(gunichar c) { auto t = g_unichar_type(c); return t == G_UNICODE_UPPERCASE_LETTER || t == G_UNICODE_LOWERCASE_LETTER || t == G_UNICODE_TITLECASE_LETTER || (c >= 0x2160 && c <= 0x217f) || (c >= 0x24b6 && c <= 0x24e9); }
static bool passed_over(gunichar c)                                     // it does not end a word when a sigma looks for its end
{
    auto t = g_unichar_type(c);
    return t == G_UNICODE_NON_SPACING_MARK || t == G_UNICODE_ENCLOSING_MARK || t == G_UNICODE_FORMAT || t == G_UNICODE_MODIFIER_LETTER || t == G_UNICODE_MODIFIER_SYMBOL || (c < 0x80 ? c && strchr("'.:", (char)c) : c == 0xb7 || c == 0x387 || c == 0x2018 || c == 0x2019 || c == 0x2024 || c == 0x2027);
}
static bool last_letter(View s, size_t from, size_t to)                 // whether the sigma from … to is the last letter of a word
{
    bool before = false;
    for (size_t p = from; p > 0;) {
        size_t q = p - 1;
        while (q > 0 && ((unsigned char)s[q] & 0xc0) == 0x80) q--;
        const char *x = s.data() + q;
        gunichar c = step(x, s.data() + s.size());
        if (passed_over(c)) { p = q; continue; }
        before = cased(c);
        break;
    }
    if (!before) return false;
    for (const char *p = s.data() + to, *end = s.data() + s.size(); p < end;) { gunichar c = step(p, end); if (!passed_over(c)) return !cased(c); }
    return true;
}
template <class F> static Str each(View s, char (*plain)(char), F fn)
{
    Str out;
    const char *p = s.data(), *end = p + s.size();
    out.reserve(s.size());
    while (p < end) {
        if ((unsigned char)*p < 0x80) { out += plain(*p++); continue; }
        const char *q = p;
        gunichar c = step(q, end);
        if (c == 0xfffd) out.append(p, q); else fn(out, c, p, q);
        p = q;
    }
    return out;
}
Str lower(View s)
{
    return each(s, g_ascii_tolower, [&](Str &out, gunichar c, const char *p, const char *q) {
        if (c == 0x130) out += "i\xcc\x87";
        else if (c == 0x3a3) out += last_letter(s, p - s.data(), q - s.data()) ? "ς" : "σ";
        else out += utf8(c >= 0x2160 && c <= 0x216f ? c + 16 : c >= 0x24b6 && c <= 0x24cf ? c + 26 : g_unichar_tolower(c));
    });
}
Str upper(View s)
{
    return each(s, g_ascii_toupper, [](Str &out, gunichar c, const char *p, const char *q) {
        if (c == 0x345) out += "Ι"; else if (c >= 0x2170 && c <= 0x217f) out += utf8(c - 16); else if (c >= 0x24d0 && c <= 0x24e9) out += utf8(c - 26); else out += take(g_utf8_strup(p, q - p));
    });
}
Str fold(View s)
{
    return each(s, g_ascii_tolower, [](Str &out, gunichar c, const char *p, const char *q) {
        if (c >= 0x13a0 && c <= 0x13f5) out.append(p, q);                // Cherokee is folded to its capitals
        else out += c >= 0x2160 && c <= 0x216f ? utf8(c + 16) : c >= 0x24b6 && c <= 0x24cf ? utf8(c + 26) : take(g_utf8_casefold(p, q - p));
    });
}
int64_t length(View s) { int64_t n = 0; for (unsigned char c : s) n += (c & 0xc0) != 0x80; return n; }

size_t byte_at(View s, int64_t n)
{
    size_t p = 0;
    while (p < s.size() && n > 0) { p++; while (p < s.size() && ((unsigned char)s[p] & 0xc0) == 0x80) p++; n--; }
    return p;
}

Str cut(View s, int64_t from, int64_t to)
{
    if (from < 0 || to < 0) {
        int64_t n = length(s);
        if (from < 0) from = MAX(0, n + from);
        if (to < 0) to = MAX(0, n + to);
    }
    if (to <= from) return "";
    size_t a = byte_at(s, from);
    View rest = s.substr(a);
    return Str(to == INT64_MAX ? rest : rest.substr(0, byte_at(rest, to - from)));
}

Vec<gunichar> chars(View s)
{
    Vec<gunichar> out;
    const char *p = s.data(), *end = p + s.size();
    while (p < end) out.push_back(step(p, end));
    return out;
}

Str utf8(gunichar c) { char b[8]; return Str(b, g_unichar_to_utf8(c, b)); }
Str utf8(const Vec<gunichar> &v) { Str s; for (auto c : v) s += utf8(c); return s; }

Parts partition(View s, View sep)
{
    size_t n = s.find(sep);
    if (n == View::npos) return { Str(s), "", "" };
    return { Str(s.substr(0, n)), Str(sep), Str(s.substr(n + sep.size())) };
}

Parts rpartition(View s, View sep)
{
    size_t n = s.rfind(sep);
    if (n == View::npos) return { "", "", Str(s) };
    return { Str(s.substr(0, n)), Str(sep), Str(s.substr(n + sep.size())) };
}

Str valid(View s)
{
    if (g_utf8_validate_len(s.data() ? s.data() : "", s.size(), nullptr)) return Str(s);
    Str out;
    const char *p = s.data(), *end = p + s.size();
    while (p < end) {
        const char *bad;
        if (g_utf8_validate_len(p, end - p, &bad)) { out.append(p, end); break; }
        out.append(p, bad); p = bad;
        if (*p == 0) { out += '\0'; p++; continue; }                   // GLib minds these, Python does not
        /* one mark for the longest beginning of a character, which is what Python does */
        unsigned char c = *p; int want = c >= 0xf0 && c <= 0xf4 ? 3 : c >= 0xe0 && c < 0xf0 ? 2 : c >= 0xc2 && c < 0xe0 ? 1 : 0, n = 1;
        for (; n <= want && p + n < end; n++) {
            unsigned char x = p[n];
            if ((x & 0xc0) != 0x80) break;
            if (n == 1 && ((c == 0xe0 && x < 0xa0) || (c == 0xed && x > 0x9f) || (c == 0xf0 && x < 0x90) || (c == 0xf4 && x > 0x8f))) break;
        }
        p += n; out += "\xef\xbf\xbd";
    }
    return out;
}

Str decode(View bytes, const char *charset, bool *ok)
{
    gsize n = 0;
    Err e;
    char *s = g_convert(bytes.data() ? bytes.data() : "", bytes.size(), "UTF-8", charset, nullptr, &n, &e);
    if (ok) *ok = s;
    Str r = s ? Str(s, n) : Str();
    g_free(s);
    return r;
}

bool all_digits(View s)
{
    if (s.empty()) return false;
    for (auto c : chars(s)) if (!g_unichar_isdigit(c)) return false;
    return true;
}

std::optional<int64_t> to_int(View text, int base)
{
    Str s = strip(text);
    const char *p = s.c_str();
    bool minus = *p == '-';
    if (*p == '+' || *p == '-') p++;
    if (base == 16 && p[0] == '0' && (p[1] | 32) == 'x') p += 2;
    int64_t v = 0;
    if (!*p) return {};
    for (bool digit = false; *p; p++) {
        if (*p == '_' && digit && p[1] && p[1] != '_') { digit = false; continue; }
        int d = g_ascii_xdigit_value(*p);
        if (d < 0 || d >= base || __builtin_mul_overflow(v, (int64_t)base, &v) || __builtin_add_overflow(v, (int64_t)d, &v)) return {};
        digit = true;
    }
    return minus ? -v : v;
}

std::optional<double> to_real(View text)
{
    Str s = strip(text);
    if (s.empty() || has(lower(s), "x") || has(s, "(")) return {};
    char *end;
    double v = g_ascii_strtod(s.c_str(), &end);
    if (*end) return {};
    return v;
}

Str real_text(double v)
{
    if (std::isnan(v)) return "nan";
    if (std::isinf(v)) return v < 0 ? "-inf" : "inf";
    char b[64];
    double a = std::fabs(v);
    auto form = a != 0 && (a < 1e-4 || a >= 1e16) ? std::chars_format::scientific : std::chars_format::fixed;
    Str s(b, std::to_chars(b, b + sizeof b, v, form).ptr);
    if (form == std::chars_format::fixed && !has(s, ".")) s += ".0";
    return s;
}

Str grouped(int64_t n)
{
    Str s = std::to_string(n);
    for (int i = (int)s.size() - 3; i > (n < 0 ? 1 : 0); i -= 3) s.insert(i, ",");
    return s;
}

Str plural(int64_t n, const char *one, const char *many) { return fmt("%d ", n) + (n == 1 ? Str(one) : many ? Str(many) : Str(one) + "s"); }
Str markup(View s) { return take(g_markup_escape_text(s.data() ? s.data() : "", s.size())); }

Str quote(View s, View safe)
{
    Str out;
    for (unsigned char c : s) {
        if (g_ascii_isalnum(c) || strchr("_.-~", c) || safe.find((char)c) != View::npos) out += (char)c;
        else out += fmt("%%%02X", (int)c);
    }
    return out;
}

Str unquote(View s)
{
    Str out;
    for (size_t i = 0; i < s.size(); i++) {
        int a, b;
        if (s[i] == '%' && i + 2 < s.size() && (a = g_ascii_xdigit_value(s[i + 1])) >= 0 && (b = g_ascii_xdigit_value(s[i + 2])) >= 0) { out += (char)(a * 16 + b); i += 2; }
        else out += s[i];
    }
    return valid(out);
}

Str shell_quote(View s)
{
    static const char *plain = "@%+=:,./-_";
    bool ok = !s.empty();
    for (char c : s) if (!g_ascii_isalnum(c) && !(c && strchr(plain, c))) ok = false;
    return ok ? Str(s) : "'" + swap_all(s, "'", "'\"'\"'") + "'";
}

/* shlex.split(): unlike g_shell_parse_argv, # is an ordinary character and nothing at all is an empty list */
std::optional<Strs> shell_split(View s)
{
    Strs out;
    Str now;
    bool any = false;
    for (size_t i = 0; i < s.size(); i++) {
        char c = s[i];
        if (strchr(" \t\r\n", c) && c) { if (any) out.push_back(now); now.clear(); any = false; }
        else if (c == '\\') { if (++i >= s.size()) return {}; now += s[i]; any = true; }
        else if (c == '\'') { size_t e = s.find('\'', i + 1); if (e == View::npos) return {}; now += s.substr(i + 1, e - i - 1); i = e; any = true; }
        else if (c == '"') {
            any = true;
            for (i++; ; i++) {
                if (i >= s.size()) return {};
                if (s[i] == '"') break;
                if (s[i] == '\\' && i + 1 < s.size() && (s[i + 1] == '"' || s[i + 1] == '\\')) i++;
                now += s[i];
            }
        } else { now += c; any = true; }
    }
    if (any) out.push_back(now);
    return out;
}

/* ---- errors ---- */
void os_error(int e) { throw Trouble(g_strerror(e), e, G_FILE_ERROR); }
Str repr(View s)
{
    char q = has(s, "'") && !has(s, "\"") ? '"' : '\'';
    Str out(1, q);
    for (const char *p = s.data(), *end = p + s.size(); p < end;) {
        gunichar c = g_utf8_get_char_validated(p, end - p);
        if (!*p) c = 0;
        if (c >= (gunichar)-2) { out += fmt("\\udc%02x", (int)(unsigned char)*p++); continue; }        // a byte that is no text
        p = g_utf8_next_char(p);
        if (c == (gunichar)q || c == '\\') { out += '\\'; out += (char)c; }
        else if (c == '\n') out += "\\n"; else if (c == '\r') out += "\\r"; else if (c == '\t') out += "\\t";
        else if (g_unichar_isprint(c) && (c == ' ' || !g_unichar_isspace(c))) out += utf8(c);
        else out += fmt(c < 0x100 ? "\\x%02x" : c < 0x10000 ? "\\u%04x" : "\\U%08x", c);
    }
    return out + q;
}
void file_error(int e, const Str &path, const Str &other) { throw Trouble(fmt("[Errno %d] %s: %s", e, g_strerror(e), repr(path)) + (other.empty() ? "" : " -> " + repr(other)), e, G_FILE_ERROR); }
void complain(const char *where, const char *what) { fprintf(stderr, "%s: %s\n", where, what); }

/* ---- files ---- */
Str path_join(View a, View b)
{
    if (!b.empty() && b[0] == '/') return Str(b);
    if (a.empty()) return Str(b);
    return Str(a) + (a.back() == '/' ? "" : "/") + Str(b);
}

Str base_name(View p) { size_t n = p.rfind('/'); return Str(n == View::npos ? p : p.substr(n + 1)); }

Str dir_name(View p)
{
    size_t n = p.rfind('/');
    if (n == View::npos) return "";
    Str h(p.substr(0, n + 1)), t = rstrip(h, "/");
    return t.empty() ? h : t;
}

std::pair<Str, Str> split_ext(View p)
{
    size_t slash = p.rfind('/'), from = slash == View::npos ? 0 : slash + 1, dot = p.rfind('.');
    if (dot == View::npos || dot < from) return { Str(p), "" };
    size_t k = from;
    while (k < dot && p[k] == '.') k++;                                 // a leading dot is part of the name
    if (k == dot) return { Str(p), "" };
    return { Str(p.substr(0, dot)), Str(p.substr(dot)) };
}

Str norm_path(View p)
{
    if (p.empty()) return ".";
    bool root = p[0] == '/', two = p.size() > 1 && p[1] == '/' && !(p.size() > 2 && p[2] == '/');
    Strs out;
    for (auto &x : split(p, "/")) {
        if (x.empty() || x == ".") continue;
        if (x != ".." || (!root && out.empty()) || (!out.empty() && out.back() == "..")) out.push_back(x);
        else if (!out.empty()) out.pop_back();
    }
    Str r = (root ? (two ? "//" : "/") : "") + join("/", out);
    return r.empty() ? "." : r;
}

Str abs_path(View p) { return norm_path(!p.empty() && p[0] == '/' ? Str(p) : path_join(take(g_get_current_dir()), p)); }

/* os.path.realpath(): links are followed one after the other, so that .. means the folder above what a link leads to.
 * What is not there counts as itself.  strict: other trouble on the way is an error, as strict=ALLOW_MISSING. */
Str real_path(View p, bool strict)
{
    struct Step { Str name; bool done; };                               // done: the link of this name leads to where we are now
    Vec<Step> rest;
    auto push = [&](View x) { Strs v = split(x, "/"); for (size_t i = v.size(); i--;) rest.push_back({ v[i], false }); return v.size(); };
    size_t left = push(p);
    Str path = !p.empty() && p[0] == '/' ? "/" : take(g_get_current_dir());
    std::map<Str, std::optional<Str>> seen;
    while (left) {
        Step s = rest.back(); rest.pop_back();
        if (s.done) { seen[s.name] = path; continue; }
        left--;
        if (s.name.empty() || s.name == ".") continue;
        if (s.name == "..") { path = path.substr(0, path.rfind('/')); if (path.empty()) path = "/"; continue; }
        Str now = path == "/" ? "/" + s.name : path + "/" + s.name;
        struct stat st;
        if (lstat(now.c_str(), &st)) { if (strict && errno != ENOENT) file_error(errno, now); path = now; continue; }
        if (!S_ISLNK(st.st_mode)) { if (strict && left && !S_ISDIR(st.st_mode)) file_error(ENOTDIR, now); path = now; continue; }
        if (auto i = seen.find(now); i != seen.end()) {
            if (i->second) { path = *i->second; continue; }
            if (strict && stat(now.c_str(), &st) && errno != ENOENT) file_error(errno, now);       // a link that leads to itself
            path = now;
            continue;
        }
        char b[PATH_MAX];
        ssize_t n = readlink(now.c_str(), b, sizeof b);
        if (n < 0) { if (strict && errno != ENOENT) file_error(errno, now); path = now; continue; }
        View to(b, n);
        if (to.starts_with("/")) path = "/";
        seen[now] = std::nullopt;
        rest.push_back({ now, true });
        left += push(to);
    }
    return path;
}

Str rel_path(View p, View from)
{
    Strs a = split(abs_path(from), "/"), b = split(abs_path(p), "/"), out;
    auto clean = [](Strs &v) { std::erase(v, ""); };
    clean(a); clean(b);
    size_t n = 0;
    while (n < a.size() && n < b.size() && a[n] == b[n]) n++;
    for (size_t i = n; i < a.size(); i++) out.push_back("..");
    for (size_t i = n; i < b.size(); i++) out.push_back(b[i]);
    return out.empty() ? "." : join("/", out);
}

Str home() { return g_get_home_dir(); }

Str expand_home(View p)
{
    if (p.empty() || p[0] != '~') return Str(p);
    if (p.size() == 1 || p[1] == '/') { Str r = rstrip(home(), "/") + Str(p.substr(1)); return r.empty() ? "/" : r; }
    size_t e = std::min(p.find('/'), p.size());                         // ~name: the home of somebody else
    if (struct passwd *u = getpwnam(Str(p.substr(1, e - 1)).c_str())) { Str r = rstrip(u->pw_dir, "/") + Str(p.substr(e)); return r.empty() ? "/" : r; }
    return Str(p);
}

bool exists(const Str &p) { struct stat st; return !p.empty() && !stat(p.c_str(), &st); }
bool l_exists(const Str &p) { struct stat st; return !p.empty() && !lstat(p.c_str(), &st); }
bool is_dir(const Str &p) { struct stat st; return !stat(p.c_str(), &st) && S_ISDIR(st.st_mode); }
bool is_file(const Str &p) { struct stat st; return !stat(p.c_str(), &st) && S_ISREG(st.st_mode); }
bool is_link(const Str &p) { struct stat st; return !lstat(p.c_str(), &st) && S_ISLNK(st.st_mode); }
int64_t file_size(const Str &p) { struct stat st; return stat(p.c_str(), &st) ? -1 : st.st_size; }

Strs list_dir(const Str &p, bool *ok)
{
    Strs out;
    GDir *d = g_dir_open(p.c_str(), 0, nullptr);
    if (ok) *ok = d;
    if (!d) return out;
    while (const char *n = g_dir_read_name(d)) out.push_back(n);
    g_dir_close(d);
    return out;
}

Str read_file(const Str &p)
{
    int f = open(p.c_str(), O_RDONLY | O_CLOEXEC);
    if (f < 0) os_error(errno);
    Str out;
    char b[65536];
    for (;;) {
        ssize_t n = read(f, b, sizeof b);
        if (n < 0 && errno == EINTR) continue;
        if (n < 0) { int e = errno; close(f); os_error(e); }
        if (!n) break;
        out.append(b, n);
    }
    close(f);
    return out;
}

Str read_or(const Str &p, View otherwise) { try { return valid(read_file(p)); } catch (const Trouble &) { return Str(otherwise); } }

void write_file(const Str &p, View data)
{
    int f = open(p.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0666);
    if (f < 0) os_error(errno);
    while (!data.empty()) {
        ssize_t n = write(f, data.data(), data.size());
        if (n < 0 && errno == EINTR) continue;
        if (n < 0) { int e = errno; close(f); os_error(e); }
        data.remove_prefix(n);
    }
    if (close(f)) os_error(errno);
}

void replace_file(const Str &p, View data)
{
    write_file(p + ".new", data);
    if (rename((p + ".new").c_str(), p.c_str())) os_error(errno);
}

bool make_dirs(const Str &p, int mode) { return !g_mkdir_with_parents(p.c_str(), mode); }
static int gone(const char *p, const struct stat *, int, struct FTW *) { return remove(p), 0; }
void remove_tree(const Str &p) { nftw(p.c_str(), gone, 32, FTW_DEPTH | FTW_PHYS); }
Str which(const Str &n) { return take(g_find_program_in_path(n.c_str())); }

Str temp_dir(const char *prefix)
{
    Str t = path_join(g_get_tmp_dir(), Str(prefix) + "XXXXXX");
    if (!mkdtemp(t.data())) os_error(errno);
    return t;
}

Str user_config() { return g_get_user_config_dir(); }
Str user_data() { return g_get_user_data_dir(); }
Str user_cache() { return g_get_user_cache_dir(); }
Str env(const char *n, const char *otherwise) { const char *v = g_getenv(n); return v ? v : otherwise; }

Str data_path(const Str &rest)
{
    static const Str here = [] { char b[PATH_MAX]; ssize_t n = readlink("/proc/self/exe", b, sizeof b); return dir_name(n > 0 ? Str(b, n) : Str("/usr/bin/x")); }();
    for (auto &base : { env("CHEETAH_DATA"), here + "/../data", here + "/../share/cheetah", Str("/usr/local/share/cheetah"), Str("/usr/share/cheetah") }) {
        if (base.empty()) continue;
        Str p = norm_path(path_join(base, rest));
        if (exists(p)) return p;
    }
    return path_join("/usr/share/cheetah", rest);
}

Str uri_of(const Str &path) { return take(g_filename_to_uri(abs_path(path).c_str(), nullptr, nullptr)); }
Str path_of_uri(const Str &uri) { auto f = own(g_file_new_for_uri(uri.c_str())); return take(g_file_get_path(f)); }

/* names with numbers in the order people expect: runs of digits count by their value */
int natural_compare(View x, View y)
{
    Str a = fold(x), b = fold(y);
    size_t i = 0, j = 0;
    while (i < a.size() && j < b.size()) {
        if (g_ascii_isdigit(a[i]) && g_ascii_isdigit(b[j])) {
            size_t p = i, q = j;
            while (p < a.size() && a[p] == '0') p++;
            while (q < b.size() && b[q] == '0') q++;
            size_t e = p, g = q;
            while (e < a.size() && g_ascii_isdigit(a[e])) e++;
            while (g < b.size() && g_ascii_isdigit(b[g])) g++;
            if (e - p != g - q) return e - p < g - q ? -1 : 1;
            if (int c = a.compare(p, e - p, b, q, g - q)) return c < 0 ? -1 : 1;
            i = e; j = g;
        } else {
            if (bool p = g_ascii_isdigit(a[i]), q = g_ascii_isdigit(b[j]); p != q) return p ? -1 : 1;       // a number before any other character
            if (a[i] != b[j]) return (unsigned char)a[i] < (unsigned char)b[j] ? -1 : 1;
            i++; j++;
        }
    }
    return i < a.size() ? 1 : j < b.size() ? -1 : 0;
}

/* ---- regular expressions ---- */
Re::Re(const char *pattern, const char *flags)
{
    int f = G_REGEX_OPTIMIZE;
    for (; *flags; flags++) f |= *flags == 'i' ? G_REGEX_CASELESS : *flags == 'm' ? G_REGEX_MULTILINE : *flags == 's' ? G_REGEX_DOTALL : *flags == 'x' ? G_REGEX_EXTENDED : *flags == 'b' ? G_REGEX_RAW : 0;
    GError *e = nullptr;
    r = g_regex_new(pattern, (GRegexCompileFlags)(f | G_REGEX_NEWLINE_LF), (GRegexMatchFlags)0, &e);
    if (!r) g_error("%s in %s", e->message, pattern);
}

static Vec<std::pair<int, int>> places(GMatchInfo *m)
{
    Vec<std::pair<int, int>> v(g_match_info_get_match_count(m), { -1, -1 });
    for (size_t i = 0; i < v.size(); i++) g_match_info_fetch_pos(m, (int)i, &v[i].first, &v[i].second);
    return v;
}

static Match find(GRegex *r, View s, size_t from, int flags)
{
    Match out;
    GMatchInfo *m = nullptr;
    if (g_regex_match_full(r, s.data() ? s.data() : "", s.size(), from, (GRegexMatchFlags)flags, &m, nullptr)) { out.text = std::make_shared<const Str>(s); out.at = places(m); }
    g_match_info_free(m);
    return out;
}

Match Re::search(View s, size_t from) const { return find(r, s, from, 0); }
Match Re::match(View s) const { return find(r, s, 0, G_REGEX_MATCH_ANCHORED); }
Match Re::full(View s) const
{
    /* a longer way to match may exist where the first one found is too short, so the end is part of the question */
    GRegex *whole = g_regex_new((Str("(?:") + g_regex_get_pattern(r) + ")\\z").c_str(), g_regex_get_compile_flags(r), (GRegexMatchFlags)0, nullptr);
    Match m = whole ? find(whole, s, 0, G_REGEX_MATCH_ANCHORED) : Match();
    if (whole) g_regex_unref(whole);
    return m;
}

Vec<Match> Re::all(View s) const
{
    Vec<Match> out;
    GMatchInfo *m = nullptr;
    g_regex_match_full(r, s.data() ? s.data() : "", s.size(), 0, (GRegexMatchFlags)0, &m, nullptr);
    auto whole = std::make_shared<const Str>(s);
    while (g_match_info_matches(m)) { out.push_back({ whole, places(m) }); if (!g_match_info_next(m, nullptr)) break; }
    g_match_info_free(m);
    return out;
}

Str Re::sub(View s, const std::function<Str(const Match &)> &fn) const
{
    Str out;
    size_t at = 0;
    for (auto &m : all(s)) { out += s.substr(at, m.start() - at); out += fn(m); at = m.end(); }
    return out += s.substr(at);
}

Str Re::sub(View s, View plain) const { return sub(s, [&](const Match &) { return Str(plain); }); }

Strs Re::split(View s) const
{
    Strs out;
    size_t at = 0;
    for (auto &m : all(s)) {
        out.emplace_back(s.substr(at, m.start() - at));
        for (size_t g = 1; g <= (size_t)g_regex_get_capture_count(r); g++) out.push_back(m[g]);
        at = m.end();
    }
    out.emplace_back(s.substr(at));
    return out;
}

/* ---- JSON ---- */
namespace {
struct Reader {
    const char *b, *p, *end;
    int depth = 0;
    [[noreturn]] void bad(const char *what, const char *at = nullptr)
    {
        if (!at) at = p;
        int line = 1; const char *from = b;
        for (const char *q = b; q < at; q++) if (*q == '\n') { line++; from = q + 1; }
        throw Trouble(fmt("%s: line %d column %d (char %d)", what, line, length(View(from, at - from)) + 1, length(View(b, at - b))));
    }
    void skip() { while (p < end && strchr(" \t\r\n", *p) && *p) p++; }
    bool word(const char *w) { size_t n = strlen(w); if ((size_t)(end - p) < n || memcmp(p, w, n)) return false; p += n; return true; }
    gunichar hex()
    {
        gunichar c = 0;
        if (end - p < 4) bad("Invalid \\uXXXX escape");
        for (int i = 0; i < 4; i++) { int d = g_ascii_xdigit_value(p[i]); if (d < 0) bad("Invalid \\uXXXX escape"); c = c * 16 + d; }
        p += 4;
        return c;
    }
    Str string()
    {
        Str out;
        const char *open = p++;
        for (;;) {
            if (p >= end) bad("Unterminated string starting at", open);
            char c = *p++;
            if (c == '"') return out;
            if ((unsigned char)c < 32) bad("Invalid control character at", p - 1);
            if (c != '\\') { out += c; continue; }
            if (p >= end) bad("Unterminated string starting at", open);
            c = *p++;
            if (c == 'u') {
                gunichar u = hex();
                if (u >= 0xd800 && u < 0xdc00 && end - p >= 6 && p[0] == '\\' && p[1] == 'u') {
                    const char *keep = p; p += 2; gunichar v = hex();
                    if (v >= 0xdc00 && v < 0xe000) u = 0x10000 + ((u - 0xd800) << 10) + (v - 0xdc00); else p = keep;
                }
                out += utf8(u >= 0xd800 && u < 0xe000 ? 0xfffd : u);
            } else {
                static const char *from = "\"\\/bfnrt", *to = "\"\\/\b\f\n\r\t";
                const char *k = c ? strchr(from, c) : nullptr;
                if (!k) bad("Invalid \\escape", p - 2);
                out += to[k - from];
            }
        }
    }
    Json value()
    {
        if (++depth > 900) bad("Nested too deep");
        skip();
        if (p >= end) bad("Expecting value");
        Json j;
        if (*p == '"') j = Json(string());
        else if (*p == '[') {
            j = Json::array(); p++; skip();
            if (p < end && *p == ']') p++;
            else for (;;) {
                j.list.push_back(value()); skip();
                if (p < end && *p == ',') { const char *comma = p++; skip(); if (p < end && *p == ']') bad("Illegal trailing comma before end of array", comma); continue; }
                if (p < end && *p == ']') { p++; break; }
                bad("Expecting ',' delimiter");
            }
        } else if (*p == '{') {
            j = Json::object(); p++; skip();
            if (p < end && *p == '}') p++;
            else for (;;) {
                skip();
                if (p >= end || *p != '"') bad("Expecting property name enclosed in double quotes");
                Str k = string(); skip();
                if (p >= end || *p != ':') bad("Expecting ':' delimiter");
                p++; j.set(k, value()); skip();
                if (p < end && *p == ',') { const char *comma = p++; skip(); if (p < end && *p == '}') bad("Illegal trailing comma before end of object", comma); continue; }
                if (p < end && *p == '}') { p++; break; }
                bad("Expecting ',' delimiter");
            }
        } else if (word("true")) j = Json(true);
        else if (word("false")) j = Json(false);
        else if (word("null")) j = Json();
        else if (word("NaN")) j = Json((double)NAN);
        else if (word("Infinity")) j = Json((double)INFINITY);
        else if (word("-Infinity")) j = Json(-(double)INFINITY);
        else {
            const char *q = p;
            if (*q == '-') q++;
            if (q >= end || !g_ascii_isdigit(*q)) bad("Expecting value");
            if (*q == '0') q++; else while (q < end && g_ascii_isdigit(*q)) q++;
            bool real = false;
            if (q + 1 < end && *q == '.' && g_ascii_isdigit(q[1])) { real = true; q++; while (q < end && g_ascii_isdigit(*q)) q++; }
            if (q < end && (*q | 32) == 'e') {
                const char *x = q + 1;
                if (x < end && (*x == '+' || *x == '-')) x++;
                if (x < end && g_ascii_isdigit(*x)) { real = true; q = x; while (q < end && g_ascii_isdigit(*q)) q++; }
            }
            Str t(p, q);
            auto n = real ? std::nullopt : to_int(t);
            j = n ? Json(*n) : Json(g_ascii_strtod(t.c_str(), nullptr));
            p = q;
        }
        depth--;
        return j;
    }
};
}

Json Json::parse(View text)
{
    if (!g_utf8_validate_len(text.data() ? text.data() : "", text.size(), nullptr) && !::has(text, View("\0", 1))) throw Trouble("the text is not UTF-8");
    if (text.starts_with("\xef\xbb\xbf")) throw Trouble("Unexpected UTF-8 BOM (decode using utf-8-sig): line 1 column 1 (char 0)");
    Reader r{ text.data(), text.data(), text.data() + text.size() };
    Json j = r.value();
    r.skip();
    if (r.p < r.end) r.bad("Extra data");
    return j;
}

static void put_text(Str &out, View s, bool ascii)
{
    out += '"';
    const char *p = s.data(), *end = p + s.size();
    while (p < end) {
        const char *q = p;
        gunichar c = step(q, end);
        if (c == '"') out += "\\\""; else if (c == '\\') out += "\\\\"; else if (c == '\n') out += "\\n"; else if (c == '\r') out += "\\r";
        else if (c == '\t') out += "\\t"; else if (c == '\b') out += "\\b"; else if (c == '\f') out += "\\f";
        else if (c < 32) out += fmt("\\u%04x", c);
        else if (c < 0x7f || (!ascii && c != 0xfffd)) out.append(p, q);
        else if (!ascii) out += utf8(c);
        else if (c < 0x10000) out += fmt("\\u%04x", c);
        else out += fmt("\\u%04x\\u%04x", 0xd800 + ((c - 0x10000) >> 10), 0xdc00 + ((c - 0x10000) & 0x3ff));
        p = q;
    }
    out += '"';
}

static void put(Str &out, const Json &j, int indent, int level, bool ascii, bool sort)
{
    auto line = [&](int l) { if (indent >= 0) { out += '\n'; out.append((size_t)indent * l, ' '); } };
    switch (j.kind) {
    case Json::NUL: out += "null"; break;
    case Json::BOOL: out += j.b ? "true" : "false"; break;
    case Json::INT: out += std::to_string(j.i); break;
    case Json::REAL: out += std::isnan(j.d) ? "NaN" : std::isinf(j.d) ? j.d < 0 ? "-Infinity" : "Infinity" : real_text(j.d); break;
    case Json::TEXT: put_text(out, j.s, ascii); break;
    case Json::LIST:
        if (j.list.empty()) { out += "[]"; break; }
        out += '[';
        for (size_t i = 0; i < j.list.size(); i++) { if (i) out += indent >= 0 ? "," : ", "; line(level + 1); put(out, j.list[i], indent, level + 1, ascii, sort); }
        line(level); out += ']'; break;
    case Json::DICT: {
        if (j.dict.empty()) { out += "{}"; break; }
        Vec<const std::pair<Str, Json> *> rows;
        for (auto &r : j.dict) rows.push_back(&r);
        if (sort) std::stable_sort(rows.begin(), rows.end(), [](auto *a, auto *b) { return a->first < b->first; });
        out += '{';
        for (size_t i = 0; i < rows.size(); i++) {
            if (i) out += indent >= 0 ? "," : ", ";
            line(level + 1); put_text(out, rows[i]->first, ascii); out += ": "; put(out, rows[i]->second, indent, level + 1, ascii, sort);
        }
        line(level); out += '}'; break; }
    }
}

Str Json::dump(int indent, bool ascii, bool sort) const { Str out; put(out, *this, indent, 0, ascii, sort); return out; }
const Json *Json::find(View k) const { for (auto &r : dict) if (r.first == k) return &r.second; return nullptr; }
const Json &Json::operator[](View k) const { static const Json none; auto *j = find(k); return j ? *j : none; }

Json &Json::at(View k)
{
    if (kind != DICT) { *this = object(); }
    for (auto &r : dict) if (r.first == k) return r.second;
    return dict.emplace_back(Str(k), Json()).second;
}

bool Json::remove(View k) { return std::erase_if(dict, [&](auto &r) { return r.first == k; }); }

bool Json::truth() const
{
    switch (kind) { case NUL: return false; case BOOL: return b; case INT: return i; case REAL: return d != 0; case TEXT: return !s.empty(); case LIST: return !list.empty(); default: return !dict.empty(); }
}

bool Json::operator==(const Json &o) const
{
    if (number() && o.number()) return real() == o.real();
    if (kind != o.kind) return false;
    if (kind == DICT) {
        if (dict.size() != o.dict.size()) return false;
        for (auto &r : dict) { auto *x = o.find(r.first); if (!x || !(*x == r.second)) return false; }
        return true;
    }
    return kind == NUL || (kind == BOOL && b == o.b) || (kind == TEXT && s == o.s) || (kind == LIST && list == o.list);
}

/* ---- commands ---- */
static Vec<char *> pointers(const Strs &v) { Vec<char *> p; for (auto &s : v) p.push_back(const_cast<char *>(s.c_str())); p.push_back(nullptr); return p; }

/* Starts argv with the three descriptors given; 0 or the errno. */
static int start(const Strs &argv, const Str &cwd, const Strs &extra, int in, int out, int err, bool session, pid_t *pid)
{
    if (argv.empty()) return ENOENT;
    auto a = pointers(argv);
    Strs e;
    for (char **p = environ; *p; p++) {
        Str name = partition(*p, "=").a;
        bool over = false;
        for (auto &x : extra) over |= partition(x, "=").a == name;
        if (!over) e.push_back(*p);
    }
    for (auto &x : extra) if (has(x, "=")) e.push_back(x);
    auto ep = pointers(e);
    posix_spawn_file_actions_t f;
    posix_spawnattr_t t;
    posix_spawn_file_actions_init(&f); posix_spawnattr_init(&t);
    if (!cwd.empty()) posix_spawn_file_actions_addchdir_np(&f, cwd.c_str());
    int fd[3] = { in, out, err };
    for (int i = 0; i < 3; i++) if (fd[i] >= 0) posix_spawn_file_actions_adddup2(&f, fd[i], i);
    posix_spawn_file_actions_addclosefrom_np(&f, 3);
    sigset_t none, all;
    sigemptyset(&none); sigemptyset(&all); sigaddset(&all, SIGPIPE); sigaddset(&all, SIGINT);
    posix_spawnattr_setsigmask(&t, &none); posix_spawnattr_setsigdefault(&t, &all);
    posix_spawnattr_setflags(&t, POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_SETSIGDEF | (session ? POSIX_SPAWN_SETSID : 0));
    int r = posix_spawnp(pid, a[0], &f, &t, a.data(), ep.data());
    posix_spawn_file_actions_destroy(&f); posix_spawnattr_destroy(&t);
    return r;
}

pid_t start_program(const Strs &argv, const StartLook &o)
{
    pid_t pid;
    if (int e = start(argv, o.cwd, o.extra_env, o.in, o.out, o.err, o.session, &pid)) file_error(e, argv.empty() ? "" : argv[0]);
    return pid;
}

int wait_for(pid_t pid)
{
    int st = 0;
    while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {}
    return WIFEXITED(st) ? WEXITSTATUS(st) : -WTERMSIG(st);
}

Ran run_wait(const Strs &argv, double timeout, const Str *input, const Str &cwd, const Strs &extra)
{
    Ran r;
    int in[2] = { -1, -1 }, out[2], err[2];
    if (pipe2(out, O_CLOEXEC)) return r;
    if (pipe2(err, O_CLOEXEC)) { close(out[0]); close(out[1]); return r; }
    if (input && pipe2(in, O_CLOEXEC)) in[0] = in[1] = -1;
    pid_t pid;
    int bad = start(argv, cwd, extra, in[0], out[1], err[1], false, &pid);
    close(out[1]); close(err[1]);
    if (in[0] >= 0) close(in[0]);
    if (bad) { close(out[0]); close(err[0]); if (in[1] >= 0) close(in[1]); r.err = g_strerror(bad); return r; }
    r.started = true;
    double end = timeout > 0 ? monotonic() + timeout : 0;
    size_t sent = 0;
    struct sigaction ign = {}, old;
    ign.sa_handler = SIG_IGN;
    if (in[1] >= 0) { fcntl(in[1], F_SETFL, O_NONBLOCK); sigaction(SIGPIPE, &ign, &old); }
    struct pollfd p[3] = { { out[0], POLLIN, 0 }, { err[0], POLLIN, 0 }, { in[1], POLLOUT, 0 } };
    while (p[0].fd >= 0 || p[1].fd >= 0 || p[2].fd >= 0) {
        int wait = -1;
        if (end) { wait = (int)((end - monotonic()) * 1000); if (wait <= 0) { r.late = true; break; } }
        if (poll(p, 3, wait) < 0 && errno != EINTR) break;
        for (int k = 0; k < 2; k++) if (p[k].fd >= 0 && p[k].revents) {
            char b[65536];
            ssize_t n = read(p[k].fd, b, sizeof b);
            if (n > 0) (k ? r.err : r.out).append(b, n); else if (n == 0 || errno != EINTR) { close(p[k].fd); p[k].fd = -1; }
        }
        if (p[2].fd >= 0 && p[2].revents) {
            ssize_t n = sent < input->size() ? write(p[2].fd, input->data() + sent, input->size() - sent) : 0;
            if (n > 0) sent += n;
            if (sent >= input->size() || (n < 0 && errno != EAGAIN && errno != EINTR)) { close(p[2].fd); p[2].fd = -1; }
        }
        for (auto &x : p) x.revents = 0;
    }
    for (auto &x : p) if (x.fd >= 0) close(x.fd);
    if (in[1] >= 0) sigaction(SIGPIPE, &old, nullptr);
    int st = 0;
    if (r.late) kill(pid, SIGKILL);
    else if (end) {                                                     // it closed its output but runs on
        while (!waitpid(pid, &st, WNOHANG)) { if (monotonic() > end) { r.late = true; kill(pid, SIGKILL); break; } g_usleep(3000); }
        if (!r.late) { r.status = WIFEXITED(st) ? WEXITSTATUS(st) : -WTERMSIG(st); return r; }
    }
    while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {}
    r.status = WIFEXITED(st) ? WEXITSTATUS(st) : -WTERMSIG(st);
    return r;
}

Ran run_silent(const Strs &argv, double timeout)
{
    Ran r;
    int nul = open("/dev/null", O_RDWR | O_CLOEXEC), st = 0;
    pid_t pid;
    int bad = start(argv, "", {}, nul, nul, nul, false, &pid);
    if (nul >= 0) close(nul);
    if (bad) { r.err = g_strerror(bad); return r; }
    r.started = true;
    if (timeout > 0) for (double end = monotonic() + timeout; ;) {
        pid_t got = waitpid(pid, &st, WNOHANG);
        if (got < 0 && errno != EINTR) return r;
        if (got == pid) { r.status = WIFEXITED(st) ? WEXITSTATUS(st) : -WTERMSIG(st); return r; }
        if (monotonic() > end) { r.late = true; kill(pid, SIGKILL); break; }
        g_usleep(5000);
    }
    while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {}
    r.status = WIFEXITED(st) ? WEXITSTATUS(st) : -WTERMSIG(st);
    return r;
}

Str output(const Strs &argv, double timeout) { Ran r = run_wait(argv, timeout); return r.started && !r.late ? valid(r.out) : ""; }

bool spawn(const Strs &argv, const Str &cwd)
{
    int nul = open("/dev/null", O_RDWR | O_CLOEXEC);
    pid_t pid;
    int bad = start(argv, cwd.empty() ? home() : cwd, {}, nul, nul, nul, true, &pid);
    if (nul >= 0) close(nul);
    if (bad) { fprintf(stderr, "cannot start %s: %s\n", argv.empty() ? "" : argv[0].c_str(), g_strerror(bad)); return false; }
    g_child_watch_add(pid, [](GPid p, gint, gpointer) { g_spawn_close_pid(p); }, nullptr);
    return true;
}

/* ---- the main loop and threads ---- */
static gboolean fire(gpointer d)
{
    auto *f = (std::function<bool()> *)d;
    try { return (*f)(); }
    catch (const std::exception &e) { complain("in a timer", e.what()); return false; }
}
static void done(gpointer d) { delete (std::function<bool()> *)d; }
guint after_(guint ms, std::function<bool()> f, int priority) { return g_timeout_add_full(priority, ms, fire, new std::function<bool()>(std::move(f)), done); }
guint after_s_(guint s, std::function<bool()> f) { return g_timeout_add_seconds_full(G_PRIORITY_DEFAULT, s, fire, new std::function<bool()>(std::move(f)), done); }
guint idle_(std::function<bool()> f, int priority) { return g_idle_add_full(priority, fire, new std::function<bool()>(std::move(f)), done); }
void stop(guint &id) { if (id && g_main_context_find_source_by_id(nullptr, id)) g_source_remove(id); id = 0; }

void thread(std::function<void()> f)
{
    std::thread([f = std::move(f)] { try { f(); } catch (const std::exception &e) { complain("in a thread", e.what()); } }).detach();
}

static const std::thread::id first = std::this_thread::get_id();
bool on_main() { return std::this_thread::get_id() == first; }
double monotonic() { return g_get_monotonic_time() / 1e6; }
double now() { return g_get_real_time() / 1e6; }

void Obj::drop()
{
    if (--refs) return;
    if (on_main()) delete this; else idle([this] { delete this; });      // widgets may only be let go where GTK runs
}
