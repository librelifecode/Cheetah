/* Icon themes from GitHub: fetching, unpacking what a stranger made, and making themes of it.  See iconthemes.h. */
#include "iconthemes.h"

#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <libsoup/soup.h>
#include <sys/stat.h>
#include <unistd.h>
#include <zlib.h>

namespace iconthemes {
int64_t MAX_DOWNLOAD = 300 << 20, MAX_UNPACKED = 1 << 30, MAX_ENTRIES = 300000;
extern const int64_t MAX_PICTURE = 2 << 20;
static const int64_t MAX_PIXELS = 1024, MAX_INDEX = 1 << 20;
static const size_t MAX_THEMES = 16;
std::function<Str(const Str &, const Progress &, const Stopped &)> install_hook;
std::function<void(int)> fetch_hook;

static void drop(const Str &p) { if (::unlink(p.c_str())) os_error(errno); }
static Strs listed(const Str &p) { bool ok; Strs v = list_dir(p, &ok); if (!ok) os_error(errno ? errno : EIO); return v; }

/* ---- addresses ---- */
struct Url { Str scheme, netloc, path; };
/* urlsplit(), as far as it is needed */
static Url url_split(const Str &text)
{
    Str t = text;
    size_t n = 0;
    while (n < t.size() && (unsigned char)t[n] <= 32) n++;
    t.erase(0, n);
    std::erase_if(t, [](char c) { return c == '\t' || c == '\r' || c == '\n'; });
    Url u;
    if (size_t i = t.find(':'); i != Str::npos && i > 0 && g_ascii_isalpha(t[0]) && std::all_of(t.begin(), t.begin() + i, [](char c) { return g_ascii_isalnum(c) || strchr("+-.", c); })) {
        u.scheme = take(g_ascii_strdown(t.c_str(), i)); t.erase(0, i + 1);
    }
    if (t.starts_with("//")) {
        size_t e = MIN(t.find_first_of("/?#", 2), t.size());
        u.netloc = t.substr(2, e - 2); t.erase(0, e);
        if (has(u.netloc, "[") != has(u.netloc, "]")) throw std::runtime_error("Invalid IPv6 URL");
    }
    u.path = t.substr(0, t.find_first_of("?#"));
    return u;
}

/* the name of the host in small letters, and its port or -1 */
static std::pair<Str, int> host_port(const Url &u)
{
    Parts p = partition(rpartition(u.netloc, "@").b, ":");
    if (p.b.empty()) return { lower(p.a), -1 };
    if (p.b.find_first_not_of("0123456789") != Str::npos) throw std::runtime_error(fmt("Port could not be cast to integer value as '%s'", p.b));
    auto n = to_int(p.b);
    if (!n || *n > 65535) throw std::runtime_error("Port out of range 0-65535");
    return { lower(p.a), (int)*n };
}

/* An address on GitHub as owner, name, branch or none, and folder within. */
Address parse(const Str &address)
{
    static const Re owner_("[A-Za-z0-9][A-Za-z0-9_-]{0,99}"), name_("[A-Za-z0-9_.-]{1,100}");
    const Sentence wrong("Enter the address of a page on GitHub, such as https://github.com/owner/name.");
    Str text = strip(address);
    if (!has(text, "://")) text = "https://" + text;
    Url u;
    std::pair<Str, int> h;
    try { u = url_split(text); h = host_port(u); } catch (const Sentence &) { throw; } catch (const std::runtime_error &) { throw wrong; }
    if ((u.scheme != "http" && u.scheme != "https") || h.second > 0 || has(u.netloc, "@") || (h.first != "github.com" && h.first != "www.github.com")) throw wrong;
    Strs parts;
    for (auto &p : split(u.path, "/")) if (!p.empty()) parts.push_back(unquote(p));
    if (parts.size() < 2) throw wrong;
    Address a{ parts[0], parts[1], {}, "" };
    if (a.name.ends_with(".git")) a.name.resize(a.name.size() - 4);
    if (!owner_.full(a.owner) || !name_.full(a.name) || a.name == "." || a.name == "..") throw wrong;
    parts.erase(parts.begin(), parts.begin() + 2);
    if (parts.empty()) return a;
    if (parts[0] != "tree" || parts.size() < 2 || !std::all_of(parts.begin() + 1, parts.end(), [](auto &p) { return safe(p); })) throw wrong;
    a.ref = parts[1];
    a.folder = join("/", Strs(parts.begin() + 2, parts.end()));
    return a;
}

void check_host(const Str &url)
{
    Url u = url_split(url);
    auto wrong = [] { return Sentence("GitHub sent the download to another address, so it was stopped."); };
    if (u.scheme != "https") throw wrong();
    Str host = lower(partition(rpartition(u.netloc, "@").b, ":").a);
    if (host != "github.com" && host != "codeload.github.com") throw wrong();
    if (int port = host_port(u).second; port != -1 && port != 443) throw wrong();
}

/* ---- the download ---- */
static void write_all(int out, const char *p, size_t n)
{
    while (n) {
        ssize_t k = write(out, p, n);
        if (k < 0 && errno == EINTR) continue;
        if (k < 0) throw Sentence(fmt("The theme could not be downloaded: [Errno %d] %s", errno, g_strerror(errno)));
        p += k; n -= k;
    }
}

/* The proxy of the environment, as Python's urllib takes it; without one no other is looked for. */
static Ref<GProxyResolver> proxy()
{
    Str p = env("https_proxy", env("HTTPS_PROXY").c_str());
    if (!p.empty() && !has(p, "://")) p = "http://" + p;
    Strs none;
    for (auto &x : split(env("no_proxy", env("NO_PROXY").c_str()), ",")) if (Str s = strip(x); !s.empty()) none.push_back(s);
    if (has(none, "*")) p = "";
    Vec<char *> v;
    for (auto &x : none) v.push_back(x.data());
    v.push_back(nullptr);
    return own(g_simple_proxy_resolver_new(or_null(p), v.data()));
}

static const GUriFlags URI_FLAGS = (GUriFlags)(SOUP_HTTP_URI_FLAGS);
void download(const Str &address, int out, const Progress &progress, const Stopped &stopped, const std::function<void(const Str &)> &check)
{
    auto resolver = proxy();
    auto session = own((SoupSession *)g_object_new(SOUP_TYPE_SESSION, "timeout", 20, "user-agent", "Cheetah", "proxy-resolver", resolver.p, nullptr));
    soup_session_remove_feature_by_type(session, SOUP_TYPE_CONTENT_DECODER);        // the file as it is
    auto failed = [](const Str &why) { return Sentence("The theme could not be downloaded: " + why); };
    auto code_ = [](int code) { return Sentence(code == 404 ? Str("GitHub has nothing at that address, or it is private.") : fmt("GitHub could not send the theme (error %d). Try again later.", code)); };
    std::map<Str, int> visited;
    Str url = address;
    for (;;) {
        check(url);
        Err e;
        std::unique_ptr<GUri, decltype(&g_uri_unref)> uri(g_uri_parse(url.c_str(), URI_FLAGS, &e), g_uri_unref);
        if (!uri) throw failed(e.text());
        check(take(g_uri_to_string(uri.get())));                        // what is asked for is what was looked at
        auto msg = own(soup_message_new_from_uri("GET", uri.get()));
        soup_message_add_flags(msg, SOUP_MESSAGE_NO_REDIRECT);
        soup_message_headers_replace(soup_message_get_request_headers(msg), "Accept-Encoding", "identity");
        auto in = own(soup_session_send(session, msg, nullptr, &e));
        if (!in) throw failed(e.text());
        int code = soup_message_get_status(msg);
        auto *h = soup_message_get_response_headers(msg);
        if (code == 301 || code == 302 || code == 303 || code == 307 || code == 308) {
            const char *to = soup_message_headers_get_one(h, "Location");
            if (!to) to = soup_message_headers_get_one(h, "URI");
            if (!to) throw code_(code);
            Str scheme = url_split(to).scheme;
            if (!scheme.empty() && scheme != "http" && scheme != "https" && scheme != "ftp") throw code_(code);
            Str next = take(g_uri_resolve_relative(url.c_str(), to, URI_FLAGS, &e));
            if (next.empty()) throw failed(e.text());
            check(next);
            if (visited.size() >= 10 || visited[next] >= 4) throw code_(code);
            visited[next]++; url = next;
            continue;
        }
        if (code < 200 || code >= 300) throw code_(code);
        bool sized = soup_message_headers_get_encoding(h) == SOUP_ENCODING_CONTENT_LENGTH;
        int64_t n = 0;
        Vec<char> b(1 << 16);
        for (;;) {
            if (stopped && stopped()) throw Cancelled();
            gssize k = g_input_stream_read(in, b.data(), b.size(), nullptr, &e);
            if (k < 0 && sized && e.is(G_IO_ERROR, G_IO_ERROR_PARTIAL_INPUT)) break;        // unpacking will tell
            if (k < 0) throw failed(e.text());
            if (!k) break;
            n += k;
            if (n > MAX_DOWNLOAD) throw Sentence(fmt("The download is larger than %d MB, so it was stopped.", MAX_DOWNLOAD >> 20));
            write_all(out, b.data(), k);
            if (progress) progress(n);
        }
        return;
    }
}

/* The repository's files as a tar.gz, written to the open file. */
static void fetch(const Address &a, int out, const Progress &progress, const Stopped &stopped)
{
    if (fetch_hook) { fetch_hook(out); return; }
    download(fmt("https://codeload.github.com/%s/%s/tar.gz/%s", quote(a.owner), quote(a.name), quote(a.ref && !a.ref->empty() ? *a.ref : "HEAD")), out, progress, stopped, check_host);
}

/* ---- pictures ---- */
static const View PNG("\x89PNG\r\n\x1a\n", 8);
static uint32_t big32(View s, size_t at) { return (uint32_t)(uint8_t)s[at] << 24 | (uint32_t)(uint8_t)s[at + 1] << 16 | (uint32_t)(uint8_t)s[at + 2] << 8 | (uint8_t)s[at + 3]; }
static uint32_t little32(View s, size_t at) { return (uint32_t)(uint8_t)s[at + 3] << 24 | (uint32_t)(uint8_t)s[at + 2] << 16 | (uint32_t)(uint8_t)s[at + 1] << 8 | (uint8_t)s[at]; }
static uint32_t little16(View s, size_t at) { return (uint32_t)(uint8_t)s[at + 1] << 8 | (uint8_t)s[at]; }
static Str big(uint32_t v) { char b[4] = { (char)(v >> 24), (char)(v >> 16), (char)(v >> 8), (char)v }; return Str(b, 4); }
static int64_t count(View s, View what) { int64_t n = 0; for (size_t at = 0; (at = s.find(what, at)) != View::npos; at += what.size()) n++; return n; }

/* Drawing programs define short names for long addresses. Nothing else may be defined: no
 * files, and no names made of other names, which can grow without end. */
static bool entities_ok(View data)
{
    static const Re known("<!ENTITY[ \\t\\n\\r\\f\\x0b]+([A-Za-z_][A-Za-z0-9_.-]{0,40})[ \\t\\n\\r\\f\\x0b]+(?:\"([^\"&%<]{0,300})\"|'([^'&%<]{0,300})')[ \\t\\n\\r\\f\\x0b]*>", "b");
    int64_t n = count(data, "<!ENTITY");
    if (n > 40) return false;
    return (int64_t)known.all(data).size() == n && (!n || count(data, "&") <= 2000);
}

/* The largest full-colour picture of a Windows icon, as PNG, or nothing. */
static Str from_ico(View data)
{
    if (data.size() < 6) return "";
    View best;
    uint64_t W = 0, H = 0;
    for (uint32_t k = 0, n = MIN(little16(data, 4), 64u); k < n; k++) {
        size_t at = 6 + 16 * (size_t)k + 8;
        if (data.size() < at + 8) return "";
        uint32_t size = little32(data, at), start = little32(data, at + 4);
        View part = start < data.size() ? data.substr(start, size) : View();
        uint64_t w, h;
        if (part.starts_with(PNG)) { if (part.size() < 24) return ""; w = big32(part, 16); h = big32(part, 20); }
        else {
            if (part.size() < 20) return "";
            int32_t sw = (int32_t)little32(part, 4), sh = (int32_t)little32(part, 8) >> 1;      // the second half is a mask
            if (little16(part, 14) != 32 || little32(part, 16) || little32(part, 0) != 40 || !(0 < sw && sw <= 256 && 0 < sh && sh <= 256) || part.size() < 40 + (size_t)sw * sh * 4) continue;
            w = sw; h = sh;
        }
        if (!best.data() || (unsigned __int128)w * h > (unsigned __int128)W * H) { best = part; W = w; H = h; }
    }
    if (!best.data()) return "";
    if (best.starts_with("\x89PNG")) return Str(best);
    Str rows;
    for (size_t y = H; y-- > 0;) {
        Str row(best.substr(40 + y * W * 4, W * 4));
        for (size_t i = 0; i < row.size(); i += 4) std::swap(row[i], row[i + 2]);        // blue first there, red first here
        rows += '\0'; rows += row;
    }
    uLongf n = compressBound(rows.size());
    Str packed(n, '\0');
    compress((Bytef *)packed.data(), &n, (const Bytef *)rows.data(), rows.size()); packed.resize(n);
    auto chunk = [](const Str &kind, const Str &body) { Str t = kind + body; return big(body.size()) + t + big(crc32(0, (const Bytef *)t.data(), t.size())); };
    return Str(PNG) + chunk("IHDR", big(W) + big(H) + Str("\10\6\0\0\0", 5)) + chunk("IDAT", packed) + chunk("IEND", "");
}

/* Nothing unless this is a picture of a sensible size. What it is called does not count: old sets
 * have SVG drawings and Windows icons that are named .png. */
std::optional<std::pair<Str, Str>> picture(Str data)
{
    if (data.starts_with(View("\0\0\1\0", 4))) data = from_ico(data);
    if (data.starts_with(PNG)) {
        if (data.size() < 33 || View(data).substr(12, 4) != "IHDR") return {};
        uint32_t w = big32(data, 16), h = big32(data, 20);
        if (0 < w && w <= MAX_PIXELS && 0 < h && h <= MAX_PIXELS) return std::pair(Str(".png"), std::move(data));
        return {};
    }
    if (has(data, "<svg") && entities_ok(data)) return std::pair(Str(".svg"), std::move(data));
    return {};
}

/* ---- the archive ---- */
/* A tar.gz read from front to back, by the rules of Python's tarfile: names that are too long for a
 * header, in GNU's way and in that of POSIX, and files with holes. */
struct Tar {
    struct Damaged : std::exception {};
    enum Header { EMPTY, SHORT, END, INVALID, NEXT };                   // what may be wrong with one
    using Fields = Vec<std::pair<Str, Str>>;
    using Holes = Vec<std::pair<int64_t, int64_t>>;
    struct Member { Str name, link; int64_t size = 0, data = 0; char type = '0'; bool holed = false; Holes parts; };

    int f;
    z_stream z{};
    bool open = false, ended = false;
    Str raw, buf;                                                       // packed and unpacked bytes, of which
    size_t used = 0;                                                    // so many of buf were read
    int64_t pos = 0, offset = 0;
    Fields global;

    explicit Tar(const Str &path) : f(::open(path.c_str(), O_RDONLY | O_CLOEXEC))
    {
        if (f < 0) os_error(errno);
        try { begin(); } catch (...) { close(f); if (open) inflateEnd(&z); throw; }
    }
    ~Tar() { close(f); if (open) inflateEnd(&z); }
    Tar(const Tar &) = delete;

    Str block()
    {
        Str b(10240, '\0');
        for (;;) {
            ssize_t n = ::read(f, b.data(), b.size());
            if (n < 0 && errno == EINTR) continue;
            if (n < 0) os_error(errno);
            b.resize(n);
            return b;
        }
    }
    Str take_raw(size_t n)
    {
        while (raw.size() < n) { Str b = block(); if (b.empty()) break; raw += b; }
        Str r = raw.substr(0, n);
        raw.erase(0, n);
        return r;
    }
    void begin()
    {
        if (inflateInit2(&z, -MAX_WBITS) != Z_OK) throw Damaged();
        open = true;
        Str h = take_raw(10);
        if (h.size() < 10 || !h.starts_with("\x1f\x8b\x08")) throw Damaged();
        int flag = (uint8_t)h[3];
        if (flag & 4) { Str x = take_raw(2); if (x.size() < 2) throw Damaged(); take_raw(little16(x, 0)); }
        for (int bit : { 8, 16 }) if (flag & bit) for (Str c; !(c = take_raw(1)).empty() && c[0];) {}
        if (flag & 2) take_raw(2);
    }
    /* unpacks until there are n bytes, or no more */
    void fill(size_t n)
    {
        char b[65536];
        if (buf.size() - used < n) { buf.erase(0, used); used = 0; }
        while (buf.size() - used < n && !ended) {
            if (raw.empty()) raw = block();
            if (raw.empty()) { ended = true; break; }
            z.next_in = (Bytef *)raw.data(); z.avail_in = raw.size();
            z.next_out = (Bytef *)b; z.avail_out = sizeof b;
            int r = inflate(&z, Z_NO_FLUSH);
            if (r != Z_OK && r != Z_STREAM_END && r != Z_BUF_ERROR) throw Damaged();
            buf.append(b, sizeof b - z.avail_out);
            raw.erase(0, raw.size() - z.avail_in);
            if (r == Z_STREAM_END) ended = true;                        // what comes after it does not count
        }
    }
    Str read(size_t n) { fill(n); Str r = buf.substr(used, n); used += r.size(); pos += r.size(); return r; }
    void seek(int64_t to)
    {
        if (to < pos) throw Damaged();
        while (pos < to) if (read(MIN(to - pos, 65536)).empty()) break;
    }

    static int64_t rounded(int64_t n) { if (n < 0) throw INVALID; if (n > INT64_MAX / 4) throw Sentence("This is too large to be an icon theme."); return (n + 511) / 512 * 512; }
    static Str until_nul(View s) { return Str(s.substr(0, s.find('\0'))); }
    static int64_t number(View s)
    {
        uint8_t first = s[0];
        if (first == 0x80 || first == 0xff) {
            __int128 n = 0;
            for (size_t i = 1; i < s.size(); i++) n = (n << 8) + (uint8_t)s[i];
            if (first == 0xff) n = -(((__int128)1 << (8 * (s.size() - 1))) - n);
            return n > INT64_MAX / 2 ? INT64_MAX / 2 : n < -(INT64_MAX / 2) ? -(INT64_MAX / 2) : (int64_t)n;
        }
        Str t = strip(until_nul(s));
        for (unsigned char c : t) if (c >= 0x80) throw INVALID;
        auto n = to_int(t.empty() ? "0" : t, 8);
        if (!n) throw INVALID;
        return *n;
    }
    static bool regular(char t) { return t == '0' || t == '\0' || t == '7' || t == 'S'; }
    static bool has_data(char t) { return regular(t) || !strchr("123456LK", t); }       // a kind nobody knows is taken for a file

    Str long_block(int64_t size)
    {
        int64_t n = rounded(size);
        if (n > MAX_UNPACKED) throw Sentence("This is too large to be an icon theme.");
        return read(n);
    }

    Member member(bool first, int deep = 0)
    {
        if (deep > 200) throw Damaged();
        Str b = read(512);
        if (b.empty()) throw EMPTY;
        if (b.size() != 512) throw SHORT;
        if (b.find_first_not_of('\0') == Str::npos) throw END;
        View v = b;
        int64_t sum = number(v.substr(148, 8)), plain = 256, minus = 256;
        for (int i = 0; i < 512; i++) if (i < 148 || i >= 156) { plain += (uint8_t)b[i]; minus += (int8_t)b[i]; }
        if (sum != plain && sum != minus) throw INVALID;
        Member m;
        m.name = until_nul(v.substr(0, 100));
        for (int at : { 100, 108, 116 }) number(v.substr(at, 8));
        m.size = number(v.substr(124, 12)); number(v.substr(136, 12));
        m.type = b[156]; m.link = until_nul(v.substr(157, 100));
        number(v.substr(329, 8)); number(v.substr(337, 8));
        if (first && m.type == '\0' && m.name.ends_with("/")) m.type = '5';
        bool more = false;
        int64_t whole = 0;
        if (m.type == 'S') {
            for (int i = 0; i < 4; i++) m.parts.emplace_back(number(v.substr(386 + 24 * i, 12)), number(v.substr(398 + 24 * i, 12)));
            more = b[482]; whole = number(v.substr(483, 12));
        }
        if (m.type == '5') m.name = rstrip(m.name, "/");
        if (Str prefix = until_nul(v.substr(345, 155)); !prefix.empty() && !has("LKS", View(&m.type, 1))) m.name = prefix + "/" + m.name;

        if (m.type == 'L' || m.type == 'K') {
            Str t = until_nul(long_block(m.size));
            Member next;
            try { next = member(false, deep + 1); } catch (Header) { throw NEXT; }
            (m.type == 'L' ? next.name : next.link) = t;
            if (next.type == '5' && next.name.ends_with("/")) next.name.pop_back();
            return next;
        }
        if (m.type == 'x' || m.type == 'g' || m.type == 'X') return extended(m, deep);
        if (m.type == 'S') {
            while (more) {
                Str x = read(512);
                if (x.size() < 505) throw Damaged();
                for (int i = 0; i < 21; i++) {
                    int64_t at = number(View(x).substr(24 * i, 12)), n = number(View(x).substr(24 * i + 12, 12));
                    if (at && n) m.parts.emplace_back(at, n);
                }
                more = x[504];
            }
            m.holed = true; m.data = pos; offset = pos + rounded(m.size); m.size = whole;
            return m;
        }
        m.data = pos;
        offset = has_data(m.type) ? pos + rounded(m.size) : pos;
        apply(m, global);
        if (m.type == '5') m.name = rstrip(m.name, "/");
        return m;
    }

    static const Str *find(const Fields &f, View k) { for (auto &x : f) if (x.first == k) return &x.second; return nullptr; }
    static int64_t whole_number(const Str &s) { auto n = to_int(s); if (!n) throw Damaged(); return *n; }
    static void apply(Member &m, const Fields &f)
    {
        for (auto &[k, v] : f) {
            if (k == "GNU.sparse.name") m.name = v;
            else if (k == "GNU.sparse.size" || k == "GNU.sparse.realsize") m.size = whole_number(v);
            else if (k == "path") m.name = rstrip(v, "/");
            else if (k == "linkpath") m.link = v;
            else if (k == "size") m.size = to_int(v).value_or(0);
        }
    }

    /* a header of more fields, for the next file or for all that follow */
    Member extended(const Member &m, int deep)
    {
        Str b = long_block(m.size);
        Fields mine = global, raw_fields, &fields = m.type == 'g' ? global : mine;
        for (size_t at = 0; at < b.size() && b[at];) {
            size_t e = at;
            while (e < b.size() && e - at < 20 && g_ascii_isdigit(b[e])) e++;
            if (e == at || e >= b.size() || b[e] != ' ') throw INVALID;
            auto n = to_int(b.substr(at, e - at));
            if (!n || *n < 5 || *n > (int64_t)(b.size() - at)) throw INVALID;
            size_t last = at + *n - 1;
            if (last <= e) throw INVALID;
            Parts p = partition(View(b).substr(e + 1, last - e - 1), "=");
            if (p.a.empty() || p.sep.empty() || b[last] != '\n') throw INVALID;
            raw_fields.emplace_back(p.a, p.b);
            at += *n;
        }
        for (auto &x : raw_fields) {
            auto it = std::find_if(fields.begin(), fields.end(), [&](auto &y) { return y.first == x.first; });
            if (it != fields.end()) it->second = x.second; else fields.push_back(x);
        }
        Member next;
        try { next = member(false, deep + 1); } catch (Header) { throw NEXT; }
        const Str *major = find(fields, "GNU.sparse.major"), *minor = find(fields, "GNU.sparse.minor");
        auto pairs = [&](const Vec<int64_t> &v) { next.holed = true; next.parts.clear(); for (size_t i = 0; i + 1 < v.size(); i += 2) next.parts.emplace_back(v[i], v[i + 1]); };
        if (auto *map = find(fields, "GNU.sparse.map")) {
            Vec<int64_t> v;
            for (auto &x : split(*map, ",")) v.push_back(whole_number(x));
            pairs(v);
        } else if (find(fields, "GNU.sparse.size")) {
            Vec<int64_t> at, n, v;
            for (auto &x : raw_fields) {
                if (x.first != "GNU.sparse.offset" && x.first != "GNU.sparse.numbytes") continue;
                auto i = to_int(x.second);
                if (!i) throw INVALID;
                (x.first == "GNU.sparse.offset" ? at : n).push_back(*i);
            }
            for (size_t i = 0; i < MIN(at.size(), n.size()); i++) { v.push_back(at[i]); v.push_back(n[i]); }
            pairs(v);
        } else if (major && minor && *major == "1" && *minor == "0") {
            Str t = read(512);
            auto line = [&] {
                size_t e = t.find('\n');
                if (e == Str::npos) { t += read(512); e = t.find('\n'); }
                if (e == Str::npos) throw Damaged();
                int64_t n = whole_number(t.substr(0, e));
                t.erase(0, e + 1);
                return n;
            };
            Vec<int64_t> v;
            for (int64_t n = line(); n > 0 && (int64_t)v.size() / 2 < n;) v.push_back(line());
            next.data = pos;
            pairs(v);
        }
        if (m.type != 'g') {
            apply(next, fields);
            if (find(fields, "size")) offset = has_data(next.type) ? next.data + rounded(next.size) : next.data;
        }
        return next;
    }

    std::optional<Member> next()
    {
        if (offset != pos) {
            if (!offset) return {};
            seek(offset - 1);
            if (read(1).empty()) throw Damaged();
        }
        try { return member(true); }
        catch (Header h) {
            if (h == NEXT || (h != END && !offset)) throw Damaged();
            return {};
        }
    }

    Str contents(const Member &m)
    {
        if (!m.holed) { if (m.size <= 0) return ""; seek(m.data); Str b = read(m.size); if ((int64_t)b.size() != m.size) throw Damaged(); return b; }
        Str out;
        int64_t from = m.data;
        for (auto &[at, n] : m.parts) {
            if (at < (int64_t)out.size() || n < 0) throw Damaged();
            if (at > m.size) break;
            out.resize(at, '\0');
            int64_t want = MIN(n, m.size - at);
            seek(from);
            Str b = read(want);
            if ((int64_t)b.size() != want) throw Damaged();
            out += b; from += n;
        }
        out.resize(MAX(m.size, 0), '\0');
        return out;
    }
};

static Strs parents(Str rel) { Strs out; for (size_t n; (n = rel.rfind('/')) != Str::npos;) { rel.resize(n); out.push_back(rel); } return out; }

/* Where a link of the archive ends, as a path in it, or nothing if it leaves it or goes round. */
static std::optional<Str> follow(Str rel, const std::map<Str, Str> &links)
{
    for (int i = 0; i < 20; i++) {
        Str hit = links.count(rel) ? rel : "";
        if (hit.empty()) for (auto &p : parents(rel)) if (links.count(p)) { hit = p; break; }
        if (hit.empty()) return rel;
        const Str &to = links.at(hit);
        if (to.starts_with("/") || has(to, View("\0", 1))) return {};
        rel = norm_path(path_join(dir_name(hit), to) + rel.substr(hit.size()));
        if (rel == "." || split(rel, "/")[0] == "..") return {};
    }
    return {};
}

static bool picture_name(const Str &n) { return n.ends_with(".png") || n.ends_with(".svg"); }

/* Put the archive's pictures and index.theme files under root, which must be empty.
 * Links are made last, and only to things that are there, so no file can be written through one. */
void unpack(const Str &archive, const Str &root, const Stopped &stopped)
{
    std::map<Str, Str> links, renamed;
    Strs order;                                                         // of the links
    int64_t total = 0, n = 0;
    try {
        Tar tar(archive);
        while (auto m = tar.next()) {
            if (stopped && stopped()) throw Cancelled();
            n++; total += MAX(0, m->size);
            if (n > MAX_ENTRIES || total > MAX_UNPACKED) throw Sentence("This is too large to be an icon theme.");
            Strs parts = split(m->name, "/");
            parts.erase(parts.begin());                                 // GitHub puts everything in one folder
            if (parts.empty() || parts.size() > 12 || !std::all_of(parts.begin(), parts.end(), [](auto &p) { return safe(p) && p[0] != '.'; })) continue;
            Str rel = join("/", parts);
            if (m->type == '2') { if (!links.count(rel)) order.push_back(rel); links[rel] = m->link; continue; }
            bool index = parts.back() == "index.theme";
            if (!Tar::regular(m->type) || m->size > (index ? MAX_INDEX : MAX_PICTURE) || !(index || picture_name(rel))) continue;
            Str data = tar.contents(*m);
            if (!index) {
                auto found = picture(std::move(data));
                if (!found) continue;
                data = std::move(found->second);
                if (!rel.ends_with(found->first)) { Str was = rel; rel = rel.substr(0, rel.size() - 4) + found->first; renamed[was] = rel; }
            }
            Str path = path_join(root, rel);
            if (!make_dirs(dir_name(path))) { if (errno == EEXIST || errno == ENOTDIR) continue; os_error(errno); }
            int f = open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0666);
            if (f < 0) { if (errno == EEXIST || errno == ENOTDIR) continue; os_error(errno); }      // the archive names something twice
            for (View d = data; !d.empty();) {
                ssize_t k = write(f, d.data(), d.size());
                if (k < 0 && errno == EINTR) continue;
                if (k < 0) { int e = errno; close(f); os_error(e); }
                d.remove_prefix(k);
            }
            if (close(f)) os_error(errno);
        }
    }
    catch (const Tar::Damaged &) { throw Sentence("The download is damaged. Try again."); }
    catch (const Trouble &e) { throw Sentence(Str("The theme could not be saved: ") + e.what()); }
    Vec<std::pair<Str, Str>> made;
    for (auto rel : order) {
        auto target = follow(rel, links);
        if (!target) continue;
        if (auto it = renamed.find(*target); it != renamed.end() && picture_name(rel)) { target = it->second; rel = rel.substr(0, rel.size() - 4) + target->substr(target->size() - 4); }
        Str path = path_join(root, rel), to = path_join(root, *target);
        Strs up = parents(rel);
        if (std::any_of(up.begin(), up.end(), [&](auto &p) { return links.count(p); }) || l_exists(path)) continue;
        if (is_file(to)) { if (!picture_name(rel) || split_ext(rel).second != split_ext(*target).second) continue; }
        else if (!is_dir(to) || (rel + "/").starts_with(*target + "/")) continue;
        made.emplace_back(path, rel_path(to, dir_name(path)));
    }
    for (auto &[path, target] : made) if (!make_dirs(dir_name(path)) || symlink(target.c_str(), path.c_str())) continue;       // one that cannot be made is left out
}

/* ---- making themes of it ---- */
/* Small drawings first. A set of plain bitmaps would otherwise be shown at the nearest size
 * it has, enlarged and blurred, so its big drawings are declared to suit every other size. */
static Vec<Folder> arrange(Vec<Folder> dirs)
{
    auto scalable = [](const Folder &f) { return f.text("Type") == "Scalable"; };
    if (std::none_of(dirs.begin(), dirs.end(), scalable))
        for (auto &f : dirs) if (f.number("Size") >= 96 && f.number("Scale", 1) == 1) { f.set("Type", "Scalable"); f.set("MinSize", "8"); f.set("MaxSize", "512"); }
    /* of several that suit any size, GTK takes the first: let that be the most detailed */
    auto key = [&](const Folder &f) { bool s = scalable(f); return std::tuple(s, s ? -f.number("Size") : f.number("Size"), f.dir); };
    std::stable_sort(dirs.begin(), dirs.end(), [&](auto &a, auto &b) { return key(a) < key(b); });
    return dirs;
}

/* Small bitmaps in a folder that claims to suit every size would be stretched. */
static void drop_stretched(const Str &top, const Vec<Folder> &dirs)
{
    for (auto &d : dirs) {
        Str folder = path_join(top, d.dir);
        if (d.text("Type") != "Scalable" || is_link(folder)) continue;
        Strs doomed;
        for (auto &f : listed(folder)) if (Str p = path_join(folder, f); f.ends_with(".png") && is_file(p) && width(p) < 32) doomed.push_back(p);
        for (auto &p : doomed) drop(p);
    }
}

static bool grey(const Str &path)
{
    auto pb = own(gdk_pixbuf_new_from_file_at_size(path.c_str(), 16, 16, nullptr));
    if (!pb) return false;
    int n = gdk_pixbuf_get_n_channels(pb), row = gdk_pixbuf_get_rowstride(pb), W = gdk_pixbuf_get_width(pb), H = gdk_pixbuf_get_height(pb);
    const guchar *px = gdk_pixbuf_read_pixels(pb);
    for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) {
        const guchar *p = px + y * row + x * n;
        if ((n < 4 || p[3] > 60) && MAX(MAX(p[0], p[1]), p[2]) - MIN(MIN(p[0], p[1]), p[2]) > 24) return false;
    }
    return true;
}

/* Some sets draw places in grey at the smallest size only. They look out of place beside the
 * coloured ones and vanish on a selected row, so the larger drawing is scaled down instead.
 * Returns the names that were only links to those, with what they led to. */
static std::map<Str, Str> drop_grey(const Str &top, const Vec<Folder> &dirs, const Drawings &big)
{
    std::map<Str, Str> lost;
    auto size = [&](const Str &stem) -> int64_t { auto it = big.find(stem); return it == big.end() ? 0 : it->second.second; };
    for (auto &d : dirs) {
        Str folder = path_join(top, d.dir);
        if (d.number("Size") > 16 || d.text("Type") == "Scalable" || d.text("Context") != "Places" || is_link(folder)) continue;
        Strs files = listed(folder), doomed;
        std::set<Str> gone;
        for (auto &f : files) if (Str stem = split_ext(f).first; !has(f, "-symbolic") && size(stem) >= 32 && grey(path_join(folder, f)) && !grey(big.at(stem).first)) { doomed.push_back(f); gone.insert(stem); }
        for (auto &f : files) {
            Str stem = split_ext(f).first, to = split_ext(base_name(real_path(path_join(folder, f)))).first;
            if (gone.count(to) && !gone.count(stem) && !has(f, "-symbolic") && size(stem) < 32) lost[stem] = to;
        }
        for (auto &f : doomed) drop(path_join(folder, f));
    }
    return lost;
}

/* GTK also looks in folders that index.theme does not list, so what is in them goes away. */
static void drop_undeclared(const Vec<std::pair<Str, Vec<Folder>>> &themes)
{
    std::set<Str> keep;
    for (auto &[top, dirs] : themes) for (auto &d : dirs) keep.insert(real_path(path_join(top, d.dir)));
    for (auto &folder : keep) for (auto &f : listed(folder)) {
        Str p = path_join(folder, f), real = real_path(p);
        if (is_link(p) && is_file(real) && !keep.count(dir_name(real))) { drop(p); if (link(real.c_str(), p.c_str())) os_error(errno); }
    }
    for (auto &t : themes) walk(t.first, [&](const Str &d, Strs &, const Strs &files) {
        if (keep.count(d)) return;
        for (auto &f : files) drop(path_join(d, f));
        if (listed(d).empty() && rmdir(d.c_str())) os_error(errno);
    }, true);
}

/* What a theme has only at a tiny size would be shown enlarged; Cheetah's own drawing is better.
 * The menu bar's icons and those of buttons are meant to be small. */
static void drop_tiny(const Str &top, Vec<Folder> dirs, const Names &own)
{
    std::erase_if(dirs, [](auto &f) { Str c = f.text("Context"); return c != "Places" && c != "Devices" && c != "MimeTypes" && c != "Applications"; });
    auto big = drawings(top, dirs);
    std::set<Str> tiny, flat;
    for (auto &x : big) if (x.second.second < 32 && own.count(x.first)) tiny.insert(x.first);
    /* GTK would take the flat variant of a theme before the full drawing of the next one */
    for (auto &x : big) if (x.first.ends_with("-symbolic")) if (Str n = x.first.substr(0, x.first.size() - 9); own.count(n) && (tiny.count(n) || !big.count(n))) flat.insert(x.first);
    tiny.insert(flat.begin(), flat.end());
    for (auto &d : dirs) {
        Str folder = path_join(top, d.dir);
        if (is_link(folder)) continue;
        for (auto &f : listed(folder)) if (tiny.count(split_ext(f).first)) drop(path_join(folder, f));
    }
}

/* The folders that hold an icon theme, the outermost first. */
static Vec<std::pair<Str, Index>> find_themes(const Str &root)
{
    Vec<std::pair<Str, Index>> out;
    walk(root, [&](const Str &d, Strs &dirs, const Strs &files) {
        if (!has(files, "index.theme")) return;
        if (auto found = read_index(path_join(d, "index.theme"))) { out.emplace_back(rel_path(d, root), std::move(*found)); dirs.clear(); }
    });
    auto key = [](const Str &d) { return std::pair(std::count(d.begin(), d.end(), '/'), fold(d)); };
    std::stable_sort(out.begin(), out.end(), [&](auto &a, auto &b) { return key(a.first) < key(b.first); });
    return out;
}

Str store_name(const Str &owner, const Str &name) { return lower(owner + "." + name); }
static Str theme_id(const Str &store, const Str &folder)
{
    Str id = "github." + store;
    if (folder == ".") return id;
    id += ".";
    for (auto c : chars(swap_all(folder, "/", "."))) id += g_unichar_isalnum(c) || c == '_' || c == '.' || c == '-' ? utf8(c) : "-";
    return id;
}

/* Turn unpacked files into themes: (folder, id). */
static Vec<std::pair<Str, Str>> build(const Str &where, const Str &store, const Str &name)
{
    auto found = find_themes(where);
    if (found.size() > MAX_THEMES) found.resize(MAX_THEMES);
    if (found.empty()) throw Sentence("There is no icon theme at that address. An icon theme has a file called index.theme.");
    Vec<std::pair<Str, Str>> ids;
    std::set<Str> different;
    std::map<Str, Str> beside;
    for (auto &f : found) { ids.emplace_back(f.first, theme_id(store, f.first)); different.insert(ids.back().second); beside[base_name(f.first)] = ids.back().second; }
    if (different.size() < ids.size()) throw Sentence("The themes at that address have names that cannot be told apart.");
    Str root = real_path(where);
    Vec<std::pair<Str, Vec<Folder>>> tops;
    for (auto &f : found) tops.emplace_back(norm_path(path_join(root, f.first)), f.second.dirs);
    drop_undeclared(tops);
    auto own = own_names();
    Vec<std::map<Str, Str>> lost;
    for (auto &[top, dirs] : tops) {
        dirs = arrange(dirs);
        drop_stretched(top, dirs);
        lost.push_back(drop_grey(top, dirs, drawings(top, dirs)));
        drop_tiny(top, dirs, own);
    }
    walk(root, [](const Str &d, Strs &, const Strs &files) { for (auto &f : files) if (Str p = path_join(d, f); !exists(p)) drop(p); });      // links to what is gone
    for (size_t i = 0; i < found.size(); i++) {                         // once nothing more goes away
        auto &[top, dirs] = tops[i];
        const Str &id = ids[i].second, title = found[i].second.name.empty() ? name : found[i].second.name;
        bool named = add_names(top, drawings(top, dirs), own, lost[i]);
        Strs inherits;
        for (auto &x : found[i].second.inherits) if (auto it = beside.find(x); it != beside.end() && it->second != id) inherits.push_back(it->second);
        for (auto *x : { "Cheetah", "Adwaita", "gnome", "hicolor" }) inherits.push_back(x);
        write_index(top, title, layout(id, title, dirs, named), inherits, stamp(own));
    }
    return ids;
}

/* Clear away what an interrupted download left behind. */
static void sweep(const Str &stores)
{
    for (auto &f : listed(stores)) {
        Str p = path_join(stores, f);
        struct stat st;
        if (f.starts_with(".new-") && !lstat(p.c_str(), &st) && now() - (st.st_mtim.tv_sec + st.st_mtim.tv_nsec / 1e9) > 86400) wipe(p);
    }
}

/* Fetch the themes at an address and return the id of the one to use. */
Str install(const Str &address, const Progress &progress, const Stopped &stopped)
{
    if (install_hook) return install_hook(address, progress, stopped);
    Address a = parse(address);
    auto [stores, icons] = homes();
    Str store = store_name(a.owner, a.name), use;
    struct Folder_ { Str path; ~Folder_() { if (!path.empty()) wipe(path); } } tmp;
    try {
        for (auto &d : { stores, icons }) if (!make_dirs(d)) os_error(errno);
        sweep(stores);
        Str made_ = path_join(stores, ".new-XXXXXX");
        if (!mkdtemp(made_.data())) os_error(errno);
        tmp.path = made_;
        Str archive = path_join(tmp.path, "archive"), root = path_join(tmp.path, "files");
        int f = open(archive.c_str(), O_RDWR | O_CREAT | O_TRUNC | O_CLOEXEC, 0666);
        if (f < 0) os_error(errno);
        try { fetch(a, f, progress, stopped); } catch (...) { close(f); throw; }
        close(f);
        if (progress) progress(-1);                                     // all here; what follows can take a while too
        if (mkdir(root.c_str(), 0777)) os_error(errno);
        unpack(archive, root, stopped);
        auto made = build(root, store, a.name);
        if (a.folder.empty()) use = made[0].second; else for (auto &m : made) if (m.first == a.folder) { use = m.second; break; }
        if (use.empty()) throw Sentence(fmt("There is no icon theme in the folder “%s”.", a.folder));
        if (stopped && stopped()) throw Cancelled();
        Str last = path_join(stores, store);
        unlink_store(store);
        if (is_dir(last) && rename(last.c_str(), path_join(tmp.path, "old").c_str())) os_error(errno);
        if (rename(root.c_str(), last.c_str())) os_error(errno);
        for (auto &[folder, id] : made) if (symlink(norm_path(path_join(last, folder)).c_str(), path_join(icons, id).c_str())) os_error(errno);
        wipe(tmp.path); tmp.path.clear();
    }
    catch (const Trouble &e) { throw Sentence(Str("The theme could not be saved: ") + e.what()); }
    browser();
    return use;
}

/* ---- in the background ---- */
Keep<Fetch> Fetch::start(const Str &address, std::function<void(Str)> told, std::function<void(Str, Str)> done)
{
    Keep<Fetch> me(new Fetch);
    me->told = std::move(told); me->done = std::move(done);
    me->told("Connecting to GitHub…");
    thread([me, address] { me->work(address); });
    return me;
}

void Fetch::progress(int64_t n)
{
    if (n >= 0 && n - shown < 500000) return;
    shown = n;
    Str text = n < 0 ? Str("Preparing the icons…") : fmt("Downloading: %.1f MB", n / 1e6);
    idle([me = Keep<Fetch>(this), text] { if (!me->stopped) me->told(text); });
}

void Fetch::work(const Str &address)
{
    Str ident, trouble;
    try { ident = install(address, [this](int64_t n) { progress(n); }, [this] { return (bool)stopped; }); }
    catch (const Cancelled &) {}
    catch (const Sentence &e) { trouble = e.what(); }
    catch (const std::exception &e) { trouble = Str("Something unexpected happened: ") + e.what(); }
    idle([me = Keep<Fetch>(this), ident, trouble] { me->done(ident, trouble); });
}
}
