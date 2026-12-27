#include "photolib.h"
#include "ui.h"

#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <pthread.h>
#include <sys/stat.h>
#include <unistd.h>

namespace photolib {
static const int VERSION = 1;
const Strs PICTURES{ ".jpg", ".jpeg", ".jpe", ".png", ".gif", ".bmp", ".tif", ".tiff", ".webp", ".heic", ".heif", ".avif", ".dng", ".cr2", ".cr3", ".nef", ".arw", ".orf", ".rw2", ".raf" };
const Strs MOVIES{ ".mp4", ".mov", ".m4v", ".avi", ".mkv", ".webm", ".3gp", ".mts", ".m2ts", ".mpg", ".mpeg" };
static const char *ATTRS = "standard::name,standard::type,standard::size,standard::is-hidden,time::modified";
static const size_t CHUNK = 1 << 20;
std::function<int64_t(const Str &)> size_hook;

bool is_movie(const Str &name) { return has(MOVIES, lower(split_ext(name).second)); }
bool is_media(const Str &name) { Str e = lower(split_ext(name).second); return has(PICTURES, e) || has(MOVIES, e); }

Str default_root()
{
    const char *p = g_get_user_special_dir(G_USER_DIRECTORY_PICTURES);
    return path_join(p && *p ? Str(p) : path_join(home(), "Pictures"), "Photos Library");
}

/* An error of the system, in both the ways Python tells it: strerror (what()) and str(). */
struct Fail : Trouble { Str full; Fail(const Str &why, int code, const Str &f) : Trouble(why, code, G_FILE_ERROR), full(f) {} };
[[noreturn]] static void fail(const Str &path) { int e = errno; throw Fail(g_strerror(e), e, fmt("[Errno %d] %s: %s", e, g_strerror(e), repr(path))); }
[[noreturn]] static void refuse(const char *why) { throw Fail(why, 0, Str("[Errno 0] ") + why); }
static Str full(const Trouble &e) { auto *f = dynamic_cast<const Fail *>(&e); return f ? f->full : e.what(); }
static bool stopped(const Stopped &stop) { return stop && stop(); }

/* ---- EXIF ---- */
static bool space(unsigned char c) { return c == ' ' || (c >= 9 && c <= 13) || (c >= 0x1c && c <= 0x1f); }

/* "%Y:%m:%d %H:%M:%S" as strptime() of Python reads it */
static std::optional<When> date_of(View s)
{
    s = s.substr(0, s.find('\0'));
    for (unsigned char c : s) if (c >= 0x80) return {};
    while (!s.empty() && space(s.front())) s.remove_prefix(1);
    while (!s.empty() && space(s.back())) s.remove_suffix(1);
    size_t i = 0;
    auto digit = [&](size_t n) { return n < s.size() && s[n] >= '0' && s[n] <= '9'; };
    /* one or two digits of a number between least and most; two are taken where they can be */
    auto number = [&](int least, int most, char then) -> int {
        for (int n : { 2, 1 }) {
            if (!digit(i) || (n == 2 && !digit(i + 1))) continue;
            int v = n == 2 ? (s[i] - '0') * 10 + s[i + 1] - '0' : s[i] - '0';
            if (v < least || v > most || (then && (i + n >= s.size() || (then == ' ' ? !space(s[i + n]) : s[i + n] != then)))) continue;
            i += n + (then ? 1 : 0);
            return v;
        }
        return -1;
    };
    When w{};
    for (int n = 0; n < 4; n++) { if (!digit(n)) return {}; w.year = w.year * 10 + s[n] - '0'; }
    if (s.size() < 5 || s[4] != ':') return {};
    i = 5;
    if ((w.month = number(1, 12, ':')) < 0) return {};
    if (i < s.size() && s[i] == ' ' && digit(i + 1) && s[i + 1] != '0') i++;      // a day may have a space for its first digit
    size_t before = i;
    if ((w.day = number(1, 31, ' ')) < 0 || (before > 0 && s[before - 1] == ' ' && i - before > 2)) return {};
    while (i < s.size() && space(s[i])) i++;
    if ((w.hour = number(0, 23, ':')) < 0 || (w.minute = number(0, 59, ':')) < 0 || (w.second = number(0, 61, 0)) < 0 || i != s.size()) return {};
    if (w.second > 59 || w.year < 1 || !g_date_valid_dmy(w.day, (GDateMonth)w.month, w.year)) return {};
    return w;
}

/* A TIFF block. */
static Exif tiff(View b)
{
    Exif out;
    bool little = b.substr(0, 2) == "II";
    if ((!little && b.substr(0, 2) != "MM") || b.size() < 8) return out;
    auto at = [&](size_t n) { return (uint32_t)(unsigned char)b[n]; };
    auto two = [&](size_t n) { return little ? at(n) | at(n + 1) << 8 : at(n) << 8 | at(n + 1); };
    auto four = [&](size_t n) { return little ? two(n) | two(n + 2) << 16 : two(n) << 16 | two(n + 2); };
    if (two(2) != 42) return out;
    struct Tag { bool text; uint32_t n; View s; };
    using Tags = std::map<int, Tag>;
    auto ifd = [&](uint64_t from) -> std::pair<Tags, uint32_t> {
        Tags tags;
        if (from < 8 || from > b.size() - 2) return { tags, 0 };
        uint64_t n = two(from);
        for (uint64_t i = 0; i < std::min<uint64_t>(n, 500); i++) {
            uint64_t e = from + 2 + 12 * i;
            if (e + 12 > b.size()) return { tags, 0 };
            uint32_t tag = two(e), kind = two(e + 2), count = four(e + 4);
            if (kind == 2) {                                // text, inline when it fits in four bytes
                uint64_t off = count <= 4 ? e + 8 : four(e + 8);
                tags[tag] = { true, 0, off < b.size() ? b.substr(off, std::min<uint32_t>(count, 64)) : View() };
            } else if (kind == 3) tags[tag] = { false, two(e + 8), {} };
            else if (kind == 4) tags[tag] = { false, four(e + 8), {} };
        }
        uint64_t end = from + 2 + 12 * n;
        return { tags, end + 4 <= b.size() ? four(end) : 0 };
    };
    auto number = [](const Tags &t, int k) -> std::optional<uint32_t> { auto i = t.find(k); return i == t.end() || i->second.text ? std::nullopt : std::optional(i->second.n); };
    auto [first, second] = ifd(four(4));
    if (auto sub = number(first, 0x8769)) {
        Tags t = ifd(*sub).first;
        if (auto i = t.find(0x9003); i != t.end() && i->second.text) out.date = date_of(i->second.s);
    }
    if (auto o = number(first, 0x0112); o && *o >= 1 && *o <= 8) out.turn = *o;
    if (second) {
        Tags t = ifd(second).first;
        auto off = number(t, 0x0201), n = number(t, 0x0202);
        if (off && n && *n && (uint64_t)*off + *n <= b.size() && b.substr(*off, 2) == "\xff\xd8") out.thumb = Str(b.substr(*off, *n));
    }
    return out;
}

Exif exif_bytes(View h)
{
    static const View EXIF("Exif\0\0", 6);
    auto at = [&](size_t n) { return (unsigned char)h[n]; };
    auto order = [&](size_t n) { View o = h.size() > n ? h.substr(n, 2) : View(); return o == "II" || o == "MM"; };
    if (h.substr(0, 2) == "\xff\xd8") {
        for (size_t i = 2; i + 4 <= h.size() && at(i) == 0xff;) {
            unsigned char marker = at(i + 1);
            if (marker == 0xff) { i++; continue; }
            if (marker == 0xd9 || marker == 0xda) break;
            if (marker == 0x01 || (marker >= 0xd0 && marker <= 0xd8)) { i += 2; continue; }
            size_t n = at(i + 2) << 8 | at(i + 3);
            if (marker == 0xe1 && h.substr(i + 4, 6) == EXIF) return tiff(i + 10 <= h.size() && n > 8 ? h.substr(i + 10, n - 8) : View());
            i += 2 + std::max<size_t>(n, 2);
        }
    } else if (order(0)) return tiff(h);
    else if (h.size() >= 8 && h.substr(4, 4) == "ftyp") {
        for (size_t i = h.find(EXIF); i != View::npos; i = h.find(EXIF, i + 6)) if (order(i + 6)) return tiff(h.substr(i + 6));
    }
    return {};
}

Exif exif(const Str &path)
{
    FILE *f = fopen(path.c_str(), "rbe");
    if (!f) return {};
    Str head(512 * 1024, 0);
    head.resize(fread(head.data(), 1, head.size(), f));
    bool bad = ferror(f);
    fclose(f);
    return bad ? Exif() : exif_bytes(head);
}

/* ---- files ---- */
struct Sum {
    GChecksum *c = g_checksum_new(G_CHECKSUM_SHA256);
    ~Sum() { g_checksum_free(c); }
    void add(const void *p, size_t n) { g_checksum_update(c, (const guchar *)p, n); }
    Str text() { return g_checksum_get_string(c); }
};
struct Fd { int f; ~Fd() { if (f >= 0) close(f); } };

Str hash_file(const Str &path, const Stopped &stop)
{
    Fd f{ open(path.c_str(), O_RDONLY | O_CLOEXEC) };
    struct stat st;
    if (f.f < 0) fail(path);
    if (!fstat(f.f, &st) && S_ISDIR(st.st_mode)) { errno = EISDIR; fail(path); }
    Sum sum;
    Str block(CHUNK, 0);
    for (;;) {
        if (stopped(stop)) throw Cancelled();
        ssize_t n = read(f.f, block.data(), block.size());
        if (n < 0 && errno == EINTR) continue;
        if (n < 0) fail(path);
        if (!n) return sum.text();
        sum.add(block.data(), n);
    }
}

Str basename(GFile *f) { return take(g_file_get_basename(f)); }

static Vec<Info> children(GFile *folder, const char *attrs)            // throws Trouble
{
    Err e;
    auto all = own(g_file_enumerate_children(folder, attrs, G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, nullptr, &e));
    if (!all) e.raise();
    Vec<Info> out;
    while (GFileInfo *i = g_file_enumerator_next_file(all, nullptr, &e)) out.push_back(own(i));
    if (e) e.raise();
    return out;
}

void walk(const File &f, const std::function<void(const File &, const Info &)> &each, const Stopped &stop, Failures *errors, int depth)
{
    Vec<Info> kids;
    try {
        if (stopped(stop)) return;
        Err e;
        Info info = own(g_file_query_info(f, ATTRS, G_FILE_QUERY_INFO_NONE, nullptr, &e));
        if (!info) e.raise();
        if (g_file_info_get_file_type(info) != G_FILE_TYPE_DIRECTORY) { if (is_media(g_file_info_get_name(info))) each(f, info); return; }
        kids = children(f, ATTRS);
        std::stable_sort(kids.begin(), kids.end(), [](auto &a, auto &b) { return strcmp(g_file_info_get_name(a), g_file_info_get_name(b)) < 0; });
    } catch (const Trouble &e) { if (errors) errors->emplace_back(take(g_file_get_parse_name(f)), e.what()); return; }
    for (Info &i : kids) {
        if (stopped(stop)) return;
        const Str name = g_file_info_get_name(i);
        if (name[0] == '.') continue;
        File child = own(g_file_get_child(f, name.c_str()));
        if (g_file_info_get_file_type(i) == G_FILE_TYPE_DIRECTORY) { if (depth < 12) walk(child, each, stop, errors, depth + 1); }
        else if (is_media(name)) {
            if (g_file_info_get_file_type(i) == G_FILE_TYPE_SYMBOLIC_LINK && !(i = own(g_file_query_info(child, ATTRS, G_FILE_QUERY_INFO_NONE, nullptr, nullptr)))) continue;
            if (g_file_info_get_file_type(i) == G_FILE_TYPE_REGULAR) each(child, i);
        }
    }
}

Vec<File> camera_folders(const File &root, const Stopped &stop)
{
    Vec<File> found, level{ root };
    for (int depth = 0; depth < 3; depth++) {
        Vec<File> below;
        for (auto &folder : level) {
            if (stopped(stop)) return found;
            auto all = own(g_file_enumerate_children(folder, "standard::name,standard::type", G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, nullptr, nullptr));
            while (GFileInfo *next = all ? g_file_enumerator_next_file(all, nullptr, nullptr) : nullptr) {
                Info i = own(next);
                Str name = g_file_info_get_name(i);
                if (g_file_info_get_file_type(i) != G_FILE_TYPE_DIRECTORY || name[0] == '.') continue;
                (upper(name) == "DCIM" ? found : below).push_back(own(g_file_get_child(folder, name.c_str())));
            }
        }
        if (!found.empty()) return found;
        if (below.size() > 40) below.resize(40);
        level = below;
    }
    return found;
}

static Str free_name(const Str &folder, const Str &name)
{
    auto [stem, ext] = split_ext(name);
    Str out = path_join(folder, name);
    for (int n = 2; l_exists(out); n++) out = path_join(folder, fmt("%s-%d%s", stem, n, ext));
    return out;
}

/* Moves tmp into the folder under a name that is free; nothing is ever overwritten. */
static Str place(const Str &tmp, const Str &folder, const Str &name)
{
    for (;;) {
        Str out = free_name(folder, name);
        if (link(tmp.c_str(), out.c_str())) {
            if (errno == EEXIST || l_exists(out)) continue;
            if (rename(tmp.c_str(), out.c_str())) fail(tmp);           // a disk without hard links
            return out;
        }
        if (unlink(tmp.c_str())) fail(tmp);
        return out;
    }
}

static void need_folder(const Str &p) { if (!make_dirs(p) && !is_dir(p)) { if (!errno) errno = EACCES; fail(p); } }

/* ---- the library ---- */
Library::Library(const Str &r) : root(abs_path(expand_home(r.empty() ? default_root() : r)))
{
    originals = path_join(root, "Originals"); index = path_join(root, "library.json"); incoming = path_join(root, ".incoming");
    load();
}

static bool inside(const Str &key) { return !has(split(key, "/"), "..") && key.starts_with("Originals/"); }
static Strs texts(const Json &j)
{
    Strs out;
    if (!j.is(Json::LIST)) throw Trouble("not a list");
    for (auto &x : j.list) if (x.is(Json::TEXT)) out.push_back(x.s);
    return out;
}

void Library::load()
{
    Str data;
    try { data = read_file(index); }
    catch (const Trouble &e) { if (e.code != ENOENT) readonly = true; return; }        // never write over what could not be read
    try {
        if (!g_utf8_validate(data.data(), data.size(), nullptr)) throw Trouble("not UTF-8");
        Json d = Json::parse(data);
        const Json &version = d["version"], &all = d["photos"];
        if (!version.number() && !version.is(Json::BOOL)) throw Trouble("no version");
        if (version.real() > VERSION) readonly = true;
        if (!all.is(Json::DICT)) throw Trouble("no photos");
        Photos p;
        for (auto &[k, v] : all.dict) {
            if (!inside(k)) continue;
            if (!v.is(Json::DICT) || !v["hash"].is(Json::TEXT) || !v["date"].is(Json::TEXT) || !(v["added"].number() || v["added"].is(Json::BOOL))) throw Trouble("not a photo");
            p.set(k, v);
        }
        Albums a;
        if (d.has("albums")) {
            if (!d["albums"].is(Json::DICT)) throw Trouble("no albums");
            for (auto &[n, keys] : d["albums"].dict) a.emplace_back(n, texts(keys));
        }
        Strs last = d.has("last_import") ? texts(d["last_import"]) : Strs();
        photos = std::move(p); albums = std::move(a); last_import = std::move(last);
    } catch (const Trouble &) {
        damaged = free_name(root, "library.json.damaged");
        if (rename(index.c_str(), damaged.c_str())) readonly = true; else dirty = true;
    }
}

void Library::save()
{
    std::lock_guard l(lock);
    if (readonly || !dirty) return;
    need_folder(root);
    Json p = Json::object(), a = Json::object();
    for (auto &k : photos.keys()) p.dict.emplace_back(k, *photos.find(k));
    for (auto &[n, keys] : albums) a.dict.emplace_back(n, Json(keys));
    const Str text = Json::object({ { "version", VERSION }, { "photos", std::move(p) }, { "albums", std::move(a) }, { "last_import", Json(last_import) } }).dump(1), tmp = fmt("%s.%d.tmp", index, getpid());
    if (!g_utf8_validate(text.data(), text.size(), nullptr)) throw std::runtime_error("a file name in the library is no text");          // it could not be read again
    {
        Fd f{ open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0666) };
        if (f.f < 0) fail(tmp);
        for (size_t n = 0; n < text.size();) { ssize_t k = write(f.f, text.data() + n, text.size() - n); if (k < 0 && errno != EINTR) fail(tmp); if (k > 0) n += k; }
        if (fsync(f.f)) fail(tmp);
        int fd = f.f; f.f = -1;
        if (close(fd)) fail(tmp);
    }
    if (rename(tmp.c_str(), index.c_str())) fail(tmp);
    dirty = false;
}

void Library::try_save() { try { save(); } catch (const Trouble &) {} }
Json Library::photo(const Str &k) { std::lock_guard l(lock); const Json *p = photos.find(k); return p ? *p : Json::object(); }
Strs Library::album_names() { std::lock_guard l(lock); Strs out; for (auto &a : albums) out.push_back(a.first); return out; }
Strs *Library::album(const Str &name) { for (auto &a : albums) if (a.first == name) return &a.second; return nullptr; }
std::map<Str, Str> Library::by_hash() { std::lock_guard l(lock); std::map<Str, Str> out; for (auto &k : photos.keys()) out[(*photos.find(k))["hash"].text()] = k; return out; }

static double mtime_of(const struct stat &st) { return (double)st.st_mtim.tv_sec + 1e-9 * st.st_mtim.tv_nsec; }
static When local(double t)
{
    time_t s = (time_t)std::floor(t);
    if (std::nearbyint((t - s) * 1e6) >= 1e6) s++;
    tm r{};
    localtime_r(&s, &r);
    return { r.tm_year + 1900, r.tm_mon + 1, r.tm_mday, r.tm_hour, r.tm_min, std::min(r.tm_sec, 59) };
}

Json Library::record(const Str &path, const Str &digest, const Json &added, const Str &original)
{
    struct stat st;
    if (stat(path.c_str(), &st)) fail(path);
    When date = exif(path).date.value_or(local(mtime_of(st)));
    return Json::object({ { "hash", digest }, { "date", date.iso() }, { "added", added }, { "favourite", false }, { "rotate", 0 }, { "size", (int64_t)st.st_size }, { "mtime", mtime_of(st) }, { "name", original.empty() ? base_name(path) : original } });
}

/* Everything of ours under the folder, as os.walk() finds it.  Throws if a folder cannot be read. */
static void find_media(const Str &folder, const std::function<void(const Str &)> &each)
{
    DIR *d = opendir(folder.c_str());
    if (!d) fail(folder);
    Strs dirs, files;
    errno = 0;
    while (dirent *e = readdir(d)) {
        Str n = e->d_name;
        if (n[0] == '.') continue;
        bool link = e->d_type == DT_LNK, dir = e->d_type == DT_DIR;
        if (link || e->d_type == DT_UNKNOWN) { dir = is_dir(path_join(folder, n)); link = is_link(path_join(folder, n)); }
        if (!dir) files.push_back(n); else if (!link) dirs.push_back(n);
        errno = 0;
    }
    int bad = errno;
    closedir(d);
    if (bad) { errno = bad; fail(folder); }
    for (auto &n : files) if (is_media(n) && is_file(path_join(folder, n))) each(path_join(folder, n));
    for (auto &n : dirs) find_media(path_join(folder, n), each);
}

void Library::scan(const Stopped &stop)
{
    for (auto &n : list_dir(incoming)) if (unlink(path_join(incoming, n).c_str())) break;        // half copies from an import that was cut off
    if (!is_dir(originals)) return;                         // an unplugged disk must not empty the index
    std::map<Str, Str> found, by;
    try { find_media(originals, [&](const Str &p) { found[key_of(p)] = p; }); } catch (const Trouble &) { return; }
    std::map<Str, Json> gone;
    {
        std::lock_guard l(lock);
        for (auto &k : photos.keys()) if (!found.count(k)) { gone[k] = *photos.find(k); by[gone[k]["hash"].text()] = k; photos.remove(k); }
    }
    for (auto &[key, p] : found) {
        if (stopped(stop)) break;
        std::optional<Json> old;
        { std::lock_guard l(lock); if (auto *x = photos.find(key)) old = *x; }
        Json fresh;
        Str digest;
        try {
            struct stat st;
            if (stat(p.c_str(), &st)) fail(p);
            if (old && (*old)["size"].number() && (*old)["size"].real() == (double)st.st_size && std::abs((*old)["mtime"].real() - mtime_of(st)) < 2) continue;
            digest = hash_file(p, stop);
            fresh = record(p, digest, old ? (*old)["added"] : Json(now()));
        } catch (const Trouble &) { continue; } catch (const Cancelled &) { continue; }
        auto moved = by.find(digest);
        std::optional<Json> was = old;
        if (!was && moved != by.end()) if (auto g = gone.find(moved->second); g != gone.end()) was = g->second;
        if (was) for (auto *f : { "added", "favourite", "rotate", "name" }) if (was->has(f)) fresh.set(f, (*was)[f]);
        std::lock_guard l(lock);
        photos.set(key, fresh);
        if (!old && moved != by.end()) {                    // moved by hand: it stays in its albums
            Str from = moved->second;
            by.erase(moved); gone.erase(from);
            for (auto &a : albums) std::replace(a.second.begin(), a.second.end(), from, key);
            std::replace(last_import.begin(), last_import.end(), from, key);
        }
        dirty = true;
    }
    std::lock_guard l(lock);
    auto keep = [&](Strs &keys) { if (std::erase_if(keys, [&](auto &k) { return !photos.has(k); })) dirty = true; };
    for (auto &a : albums) keep(a.second);
    keep(last_import);
    if (!gone.empty()) dirty = true;
}

/* ---- import ---- */
Report Library::import_files(const Vec<File> &files, const std::optional<Str> &to, const Stopped &stop, const Progress &progress)
{
    Report r;
    auto hashes = by_hash();
    double t = now();
    for (size_t n = 0; n < files.size(); n++) {
        const File &src = files[n];
        if (progress) progress(n, files.size(), basename(src));
        try {
            if (stopped(stop)) throw Cancelled();
            auto [key, fresh, size] = import_one(src, hashes, t, stop);
            if (fresh) r.added.push_back(key); else r.duplicates++;
            r.present.push_back(key);
            r.verified.push_back({ src, size, photo(key)["hash"].text() });
        } catch (const Cancelled &) { r.cancelled = true; break; }
        catch (const Trouble &e) { r.failed.emplace_back(basename(src), e.what()); }
        if (n % 50 == 49) try_save();
    }
    {
        std::lock_guard l(lock);
        if (!r.added.empty()) { last_import = r.added; dirty = true; }
        if (to) add_to_album(*to, r.present);
    }
    try_save();
    if (progress) progress(files.size(), files.size(), "");
    return r;
}

std::tuple<Str, bool, int64_t> Library::import_one(const File &src, std::map<Str, Str> &hashes, double now, const Stopped &stop)
{
    Err e;
    Info info = own(g_file_query_info(src, ATTRS, G_FILE_QUERY_INFO_NONE, nullptr, &e));
    if (!info) e.raise();
    const Str name = basename(src);
    const int64_t size = g_file_info_get_size(info), mtime = g_file_info_get_attribute_uint64(info, "time::modified");
    if (!is_media(name)) refuse("This is not a picture or a movie.");
    need_folder(incoming);
    const Str tmp = path_join(incoming, fmt("%d-%d-%s", getpid(), (int64_t)pthread_self(), cut(name, -80)));
    struct Sweep { const Str &p; ~Sweep() { if (l_exists(p)) unlink(p.c_str()); } } sweep{ tmp };
    Sum sum;
    int64_t total = 0;
    {
        auto in = own(g_file_read(src, nullptr, &e));
        if (!in) e.raise();
        Fd out{ open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0666) };
        if (out.f < 0) fail(tmp);
        Str block(CHUNK, 0);
        for (;;) {
            if (stopped(stop)) throw Cancelled();
            gssize n = g_input_stream_read(G_INPUT_STREAM(in.p), block.data(), block.size(), nullptr, &e);
            if (n < 0) e.raise();
            if (!n) break;
            for (gssize k = 0; k < n;) { ssize_t w = write(out.f, block.data() + k, n - k); if (w < 0 && errno != EINTR) fail(tmp); if (w > 0) k += w; }
            sum.add(block.data(), n); total += n;
        }
        if (fsync(out.f)) fail(tmp);
        int fd = out.f; out.f = -1;
        if (close(fd)) fail(tmp);
        if (!g_input_stream_close(G_INPUT_STREAM(in.p), nullptr, &e)) e.raise();
    }
    const Str digest = sum.text();
    if (total != size || (size_hook ? size_hook(tmp) : file_size(tmp)) != size || hash_file(tmp, stop) != digest) refuse("The copy does not match the original.");
    if (auto have = hashes.find(digest); have != hashes.end()) {
        bool there;
        { std::lock_guard l(lock); there = photos.has(have->second); }
        if (there) try { if (hash_file(path(have->second), stop) == digest) return { have->second, false, size }; } catch (const Trouble &) {}
    }
    if (mtime) { timespec t[2] = { { mtime, 0 }, { mtime, 0 } }; if (utimensat(AT_FDCWD, tmp.c_str(), t, 0)) fail(tmp); }
    When date = exif(tmp).date.value_or(local(mtime ? (double)mtime : now));
    const Str folder = path_join(originals, fmt("%04d", date.year), date.iso().substr(0, date.iso().find('T')));
    need_folder(folder);
    Str out = path_join(folder, name);
    bool fresh = false;
    if (!(is_file(out) && file_size(out) == size && hash_file(out, stop) == digest)) { out = place(tmp, folder, name); fresh = true; }        // else it was put there by hand
    const Str key = key_of(out);
    Json rec = record(out, digest, now, name);
    {
        std::lock_guard l(lock);
        if (!photos.has(key)) { fresh = true; photos.set(key, rec); }
        dirty = true;
    }
    hashes[digest] = key;
    return { key, fresh, size };
}

std::pair<int, Failures> Library::delete_sources(const Vec<Copied> &verified, const Stopped &stop)
{
    auto have = by_hash();
    int deleted = 0;
    Failures failed;
    for (auto &[src, size, digest] : verified) {
        if (stopped(stop)) break;
        try {
            auto k = have.find(digest);
            if (k == have.end() || hash_file(path(k->second)) != digest) refuse("The copy in the library could not be checked.");
            Err e;
            Info info = own(g_file_query_info(src, "standard::size", G_FILE_QUERY_INFO_NONE, nullptr, &e));
            if (!info) e.raise();
            if (g_file_info_get_size(info) != size) refuse("The original has changed.");
            Str p = take(g_file_get_path(src));
            if (!p.empty() && real_path(p).starts_with(real_path(root) + "/")) continue;
            if (!g_file_delete(src, nullptr, &e)) e.raise();
            deleted++;
        } catch (const Trouble &e) { failed.emplace_back(basename(src), full(e)); }
    }
    return { deleted, failed };
}

/* ---- photos ---- */
std::set<std::pair<Str, int64_t>> Library::known()
{
    std::lock_guard l(lock);
    std::set<std::pair<Str, int64_t>> out;
    for (auto &k : photos.keys()) { const Json &v = *photos.find(k); if (v["size"].number()) out.emplace(fold(v["name"].text()), v["size"].whole()); }
    return out;
}

Strs Library::select(const Source &source, const Str &sort, const Str &search)
{
    std::lock_guard l(lock);
    Strs keys;
    if (source.kind == "favourites") { for (auto &k : photos.keys()) if ((*photos.find(k))["favourite"].truth()) keys.push_back(k); }
    else if (source.kind == "unsorted") {
        std::set<Str> filed;                                // in any album at all
        for (auto &a : albums) filed.insert(a.second.begin(), a.second.end());
        for (auto &k : photos.keys()) if (!filed.count(k)) keys.push_back(k);
    }
    else if (source.kind == "last") keys = last_import;
    else if (source.kind == "album") { if (auto *a = album(source.name)) keys = *a; }
    else keys = photos.keys();
    std::erase_if(keys, [&](auto &k) { return !photos.has(k); });
    if (Strs words = words_of(fold(search)); !words.empty()) {
        std::map<Str, Str> in;
        for (auto &[n, ks] : albums) for (auto &k : ks) in[k] += " " + n;
        std::erase_if(keys, [&](auto &k) {
            const Json &v = *photos.find(k);
            Str date = v["date"].text(), longer;
            int y, m, d;
            if (sscanf(date.c_str(), "%4d-%2d-%2d", &y, &m, &d) == 3 && y > 0 && m > 0 && d > 0 && m < 13 && g_date_valid_dmy(d, (GDateMonth)m, y)) {
                tm t{};
                t.tm_year = y - 1900; t.tm_mon = m - 1; t.tm_mday = d; t.tm_hour = 12; t.tm_isdst = -1;
                t.tm_wday = g_date_get_weekday(std::unique_ptr<GDate, void (*)(GDate *)>(g_date_new_dmy(d, (GDateMonth)m, y), g_date_free).get()) % 7;
                longer = strftime_text("%d %B %Y %A", t);
            }
            Str all = fold(base_name(k) + " " + v["name"].text() + " " + cut(date, 0, 10) + " " + longer + in[k]);
            return !std::all_of(words.begin(), words.end(), [&](auto &w) { return ::has(all, w); });
        });
    }
    struct Row { double added = 0; Str a, b; const Str *k; };
    Vec<Row> rows;
    for (auto &k : keys) {
        const Json &v = *photos.find(k);
        if (sort == "name") rows.push_back({ 0, fold(base_name(k)), k, &k });
        else if (sort == "added") rows.push_back({ v["added"].real(), v["date"].text(), k, &k });
        else rows.push_back({ 0, v["date"].text(), fold(base_name(k)), &k });
    }
    std::stable_sort(rows.begin(), rows.end(), [](auto &x, auto &y) { return std::tie(x.added, x.a, x.b) < std::tie(y.added, y.a, y.b); });
    Strs out;
    for (auto &r : rows) out.push_back(*r.k);
    return out;
}

void Library::set_favourite(const Strs &keys, bool on)
{
    std::lock_guard l(lock);
    for (auto &k : keys) if (Json *p = photos.find(k)) { p->set("favourite", on); dirty = true; }
}

void Library::rotate(const Strs &keys, int degrees)
{
    std::lock_guard l(lock);
    for (auto &k : keys) if (Json *p = photos.find(k)) { p->set("rotate", (((*p)["rotate"].whole() + degrees) % 360 + 360) % 360); dirty = true; }
}

Failures Library::trash(const Strs &keys, const std::function<void(const Str &)> &trasher)
{
    Failures failed;
    for (auto &k : keys) {
        try {
            if (trasher) trasher(path(k));
            else { Err e; if (!g_file_trash(own(g_file_new_for_path(path(k).c_str())), nullptr, &e)) e.raise(); }
        } catch (const Trouble &e) { failed.emplace_back(base_name(k), full(e)); continue; }
        std::lock_guard l(lock);
        photos.remove(k);
        auto forget = [&](Strs &ks) { auto i = std::find(ks.begin(), ks.end(), k); if (i != ks.end()) ks.erase(i); };
        for (auto &a : albums) forget(a.second);
        forget(last_import);
        dirty = true;
    }
    return failed;
}

Failures Library::export_to(const Strs &keys, const Str &folder)
{
    Failures failed;
    for (auto &k : keys) {
        const Str tmp = path_join(folder, fmt(".export-%d.tmp", getpid()));
        try {
            Err e;
            if (!g_file_copy(own(g_file_new_for_path(path(k).c_str())), own(g_file_new_for_path(tmp.c_str())), G_FILE_COPY_OVERWRITE, nullptr, nullptr, nullptr, &e)) e.raise();
            place(tmp, folder, base_name(k));
        } catch (const Trouble &e) { failed.emplace_back(base_name(k), full(e)); if (l_exists(tmp)) unlink(tmp.c_str()); }
    }
    return failed;
}

/* ---- albums ---- */
Str Library::new_album(const Str &wanted)
{
    std::lock_guard l(lock);
    Str name = strip(wanted);
    if (name.empty()) name = "Untitled Album";
    Str out = name;
    for (int n = 2; album(out); n++) out = fmt("%s %d", name, n);
    albums.emplace_back(out, Strs()); dirty = true;
    return out;
}

Str Library::rename_album(const Str &old, const Str &wanted)
{
    std::lock_guard l(lock);
    Str name = strip(wanted);
    if (name.empty() || name == old || !album(old) || album(name)) return old;
    for (auto &a : albums) if (a.first == old) a.first = name;
    dirty = true;
    return name;
}

void Library::delete_album(const Str &name)
{
    std::lock_guard l(lock);
    if (std::erase_if(albums, [&](auto &a) { return a.first == name; })) dirty = true;
}

void Library::add_to_album(const Str &name, const Strs &keys)
{
    std::lock_guard l(lock);
    Strs *a = album(name);
    if (a) for (auto &k : keys) if (photos.has(k) && !::has(*a, k)) { a->push_back(k); dirty = true; }
}

void Library::remove_from_album(const Str &name, const Strs &keys)
{
    std::lock_guard l(lock);
    Strs *a = album(name);
    if (a && std::erase_if(*a, [&](auto &k) { return ::has(keys, k); })) dirty = true;
}
}
