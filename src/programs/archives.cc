/* What is inside an archive, and taking some of it out: see archives.h. */
#include "archives.h"

#include <cerrno>
#include <csignal>
#include <cstring>
#include <fcntl.h>
#include <poll.h>
#include <sys/stat.h>
#include <unistd.h>
#include <unordered_set>

namespace archives {
static const char *const ZIPS[] = { ".zip", ".jar", ".cbz", ".epub", ".xpi", ".apk", ".odt", ".ods", ".odp", ".docx", ".xlsx", ".pptx" };
static const char *const TARS[] = { ".tar", ".tar.gz", ".tgz", ".tar.bz2", ".tbz", ".tbz2", ".tar.xz", ".txz", ".tar.lzma" };
static const char *const ZSTD_TARS[] = { ".tar.zst", ".tzst" };
static const std::pair<const char *, const char *> SINGLE[] = { { ".gz", "gzip" }, { ".bz2", "bzip2" }, { ".xz", "xz" }, { ".zst", "zstd" }, { ".lzma", "xz" } };
static const Strs PLAIN_ENV{ "LC_ALL=C.UTF-8" };

Str seven() { for (auto *n : { "7z", "7zz", "7za" }) if (Str p = which(n); !p.empty()) return p; return ""; }

template <class T> static bool ends_in(const Str &low, const T &list) { for (auto *e : list) if (low.ends_with(e)) return true; return false; }

Str kind(View path)
{
    Str low = lower(path);
    if (ends_in(low, ZIPS)) return "zip";
    if (ends_in(low, ZSTD_TARS)) return "tarzst";
    if (ends_in(low, TARS)) return "tar";
    if (low.ends_with(".deb")) return "deb";
    for (auto &[e, prog] : SINGLE) if (low.ends_with(e)) return "single";
    return "other";
}

Str single_name(const Str &path)
{
    Str n = base_name(path), low = lower(n);
    for (auto &[e, prog] : SINGLE) if (low.ends_with(e)) return n.size() == strlen(e) ? n : n.substr(0, n.size() - strlen(e));
    return n;
}

Str safe(View name)
{
    Str out;
    for (size_t p = 0; p <= name.size();) {
        size_t e = std::min(name.find_first_of("/\\", p), name.size());
        View s = name.substr(p, e - p);
        if (s == "..") return "";
        if (!s.empty() && s != ".") { if (!out.empty()) out += '/'; out += s; }
        p = e + 1;
    }
    return out;
}

/* ---- moments ---- */
std::optional<When> When::of(int y, int mo, int d, int h, int mi, int s)
{
    static const int DAYS[] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    if (y < 1 || y > 9999 || mo < 1 || mo > 12 || h < 0 || h > 23 || mi < 0 || mi > 59 || s < 0 || s > 59) return {};
    if (d < 1 || d > DAYS[mo - 1] + (mo == 2 && y % 4 == 0 && (y % 100 || y % 400 == 0))) return {};
    return When{ y, mo, d, h, mi, s };
}

std::optional<When> When::at(double seconds)
{
    if (!(std::fabs(seconds) < 1e14)) return {};
    double whole, part = std::modf(seconds, &whole);
    time_t t = (time_t)whole;
    int64_t us = nearest(part * 1e6);                                   // to the microsecond, then down to the second
    if (us < 0) t--; else if (us >= 1000000) t++;
    struct tm b;
    if (!localtime_r(&t, &b)) return {};
    return of(b.tm_year + 1900, b.tm_mon + 1, b.tm_mday, b.tm_hour, b.tm_min, std::min(b.tm_sec, 59));
}

struct tm When::tm() const
{
    struct tm b = {};
    b.tm_year = year - 1900; b.tm_mon = month - 1; b.tm_mday = day; b.tm_hour = hour; b.tm_min = minute; b.tm_sec = second; b.tm_isdst = -1;
    timegm(&b);                                                         // for the day of the week
    b.tm_isdst = -1;
    return b;
}

double When::timestamp() const { struct tm b = tm(); return (double)mktime(&b); }

/* ---- reading ---- */
static Entries from_tar(Tar &tf)
{
    Entries out;
    for (size_t i = 0; auto *m = tf.at(i); i++) {
        Str n = safe(m->name);
        if (!n.empty()) {
            std::optional<When> when;
            if (m->mtime != 0 && !(when = When::at(m->mtime))) throw std::runtime_error("year is out of range");
            out.push_back({ n, (int64_t)std::min<Tar::Wide>(m->size, INT64_MAX), when, m->is_dir(), {}, false });
        }
        if (out.size() >= LIMIT) break;
    }
    return out;
}

struct Stream {                                                         // a program whose output we read as a tar file
    pid_t pid = 0;
    std::optional<Tar> tf;
    Stream(const Str &kind, const Str &path)
    {
        int p[2], nul = open("/dev/null", O_RDWR | O_CLOEXEC);
        if (pipe2(p, O_CLOEXEC)) { int e = errno; if (nul >= 0) close(nul); os_error(e); }
        try { pid = start_program(kind == "tarzst" ? Strs{ "zstd", "-dc", path } : Strs{ "dpkg-deb", "--fsys-tarfile", path }, { nul, p[1], nul, "", {}, false }); }
        catch (...) { close(p[0]); close(p[1]); close(nul); throw; }
        close(p[1]); close(nul);
        try { tf.emplace(p[0]); } catch (...) { end(); throw; }
    }
    void end() { tf.reset(); if (pid) { kill(pid, SIGKILL); wait_for(pid); pid = 0; } }
    ~Stream() { end(); }
};

static Ran must_run(const Strs &argv, double timeout, const Strs &extra = {})
{
    Ran r = run_wait(argv, timeout, nullptr, "", extra);
    if (!r.started) file_error(ENOENT, argv[0]);
    if (r.late) { Strs q; for (auto &a : argv) q.push_back(repr(a)); throw Late("Command '[" + join(", ", q) + "]' timed out after " + fmt("%g", timeout) + " seconds"); }
    r.out = valid(r.out); r.err = valid(r.err);
    return r;
}

static Str last_line(const Str &text, const char *otherwise) { Strs l = lines_of(strip(text)); return cut(l.empty() ? Str(otherwise) : l.back(), 0, 300); }

static Entries seven_list(const Str &path, const Str &password)
{
    Str s = seven();
    Entries out;
    if (s.empty()) {
        if (which("bsdtar").empty()) throw Trouble("Install the package “7zip” to look inside this kind of archive.");
        Ran r = must_run({ "bsdtar", "-tf", path }, 120);
        if (r.status) { Str t = strip(r.err); t = cut(t, -300); throw Trouble(t.empty() ? "The archive could not be read." : t); }
        for (auto &n : lines_of(r.out)) if (out.size() < LIMIT && !safe(n).empty()) out.push_back({ strip(n, "/"), 0, {}, n.ends_with("/"), {}, false });
        return out;
    }
    Ran r = must_run({ s, "l", "-slt", "-ba", "-p" + password, path }, 120, PLAIN_ENV);
    bool nothing = strip(r.out).empty();
    if (has(r.err, "Wrong password") || has(r.err, "Can not open encrypted archive") || (nothing && has(lower(r.err), "password"))) throw NeedPassword();
    if (r.status && nothing) throw Trouble(last_line(r.err, "The archive could not be read."));
    static const Re blocks(R"(\n\s*\n)"), moment(R"(^(\d{4})-(1[0-2]|0[1-9]|[1-9])-(3[01]|[12]\d|0[1-9]|[1-9]| [1-9])\s+(2[0-3]|[01]\d|\d):([0-5]\d|\d):(6[01]|[0-5]\d|\d)\z)");
    for (auto &block : blocks.split(r.out)) {
        std::map<Str, Str> f;
        for (auto &l : lines_of(block)) if (auto p = partition(l, " = "); !p.sep.empty()) f[p.a] = p.b;
        Str n = safe(f["Path"]);
        if (n.empty()) continue;
        std::optional<When> when;
        if (auto m = moment.match(cut(f["Modified"], 0, 19))) {
            auto k = [&](int i) { return (int)to_int(m[i]).value_or(0); };
            when = When::of(k(1), k(2), k(3), k(4), k(5), k(6));
        }
        auto number = [&](const char *key) -> std::optional<int64_t> { const Str &v = f[key]; return all_digits(v) ? to_int(v) : std::nullopt; };
        out.push_back({ n, number("Size").value_or(0), when, f["Folder"] == "+" || f["Attributes"].starts_with("D"), number("Packed Size"), f["Encrypted"] == "+" });
        if (out.size() >= LIMIT) break;
    }
    return out;
}

Entries list_entries(const Str &path, const Str &password)
{
    Str k = kind(path);
    Entries out;
    try {
        if (k == "zip") {
            Zip z(path);
            for (size_t j = 0; j < z.list.size() && j < LIMIT; j++) {
                auto &i = z.list[j];
                Str n = safe(i.name);
                if (n.empty()) continue;
                out.push_back({ n, i.size, When::of((i.date >> 9) + 1980, i.date >> 5 & 15, i.date & 31, i.time >> 11, i.time >> 5 & 63, (i.time & 31) * 2), i.is_dir(), i.packed, i.locked() });
            }
        } else if (k == "tar") { Tar tf(path); out = from_tar(tf); }
        else if (k == "tarzst" || k == "deb") { Stream s(k, path); out = from_tar(*s.tf); }
        else if (k == "single") {
            int64_t size = 0;
            if (lower(path).ends_with(".gz")) {
                Ran r = run_wait({ "gzip", "-l", path }, 30);
                if (r.late) must_run({ "gzip", "-l", path }, 30);
                if (Strs l = lines_of(r.out); l.size() > 1) if (Strs w = words_of(l[1]); w.size() > 1) size = to_int(w[1]).value_or(0);
            }
            struct stat st;
            if (stat(path.c_str(), &st)) file_error(errno, path);
            out.push_back({ strip(single_name(path), "/"), size, When::at((double)st.st_mtim.tv_sec + 1e-9 * (double)st.st_mtim.tv_nsec), false, {}, false });
        } else out = seven_list(path, password);
    } catch (const Damaged &e) {
        Str why = Str("The archive is damaged or of an unknown kind. (") + e.what() + ")";
        if (k != "zip" && k != "tar") throw Trouble(why);
        try { out = seven_list(path, password); } catch (const Trouble &x) { if (x.domain) throw; throw Trouble(why); }
    }
    std::unordered_set<Str> have;
    for (auto &e : out) have.insert(e.name);
    for (size_t j = 0, n = out.size(); j < n; j++) {                    // folders that are only implied by the paths in them
        Str name = out[j].name;
        for (size_t p = 0; (p = name.find('/', p)) != Str::npos; p++) if (Str d = name.substr(0, p); have.insert(d).second) out.push_back({ strip(d, "/"), 0, {}, true, {}, false });
    }
    return out;
}

Sum summary(const Entries &entries)
{
    Sum s = {};
    for (auto &e : entries) { if (!e.is_dir) s.files++, s.bytes += e.size; s.locked |= e.locked; }
    return s;
}

/* ---- taking out ---- */
int drop_links(const Str &root)
{
    Str real = real_path(root), below = real + "/";
    int n = 0;
    std::function<void(const Str &)> walk = [&](const Str &d) {
        Strs dirs;
        for (auto &x : list_dir(d)) {
            Str p = path_join(d, x);
            if (is_link(p)) { if (Str t = real_path(p); t != real && !t.starts_with(below)) { if (unlink(p.c_str())) file_error(errno, p); n++; } }
            else if (is_dir(p)) dirs.push_back(p);
        }
        for (auto &p : dirs) walk(p);
    };
    walk(root);
    return n;
}

static void seven_extract(const Str &path, const std::set<Str> &pick, const Str &out, const Str &password)
{
    Str s = seven();
    if (s.empty()) throw Trouble("Install the package “7zip” to open this kind of archive.");
    Str list = path_join(out, ".cheetah-list");
    write_file(list, join("\n", Strs(pick.begin(), pick.end())) + "\n");
    Ran r;
    try { r = must_run({ s, "x", "-y", "-bd", "-aoa", "-p" + password, "-o" + out, path, "-i@" + list }, 3600, PLAIN_ENV); }
    catch (...) { unlink(list.c_str()); throw; }
    unlink(list.c_str());
    if (has(r.err + r.out, "Wrong password")) throw NeedPassword();
    if (r.status > 1) throw Trouble(last_line(r.err, "The items could not be taken out."));
    drop_links(out);                                                    // 7-Zip already refuses to write outside; check links anyway
}

struct Out {                                                            // a file opened with "wb"
    int fd = -1;
    void begin(const Str &p) { if ((fd = open(p.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0666)) < 0) file_error(errno, p); }
    void put(View s) { while (!s.empty()) { ssize_t n = ::write(fd, s.data(), s.size()); if (n < 0 && errno == EINTR) continue; if (n < 0) bad(); s.remove_prefix(n); } }
    void done() { int f = fd; fd = -1; if (f >= 0 && close(f)) bad(); }
    [[noreturn]] static void bad() { throw Trouble(fmt("[Errno %d] %s", errno, g_strerror(errno)), errno, G_FILE_ERROR); }
    ~Out() { if (fd >= 0) close(fd); }
};

void extract(const Str &path, const Strs &names, const Str &out, const Str &password, const Entries *entries)
{
    Str k = kind(path);
    Entries listed;
    if (!entries) { listed = list_entries(path, password); entries = &listed; }
    std::set<Str> pick(names.begin(), names.end());                     // with everything inside chosen folders
    for (auto &e : *entries) {
        for (size_t p = 0; (p = e.name.find('/', p)) != Str::npos; p++) if (has(names, View(e.name).substr(0, p))) { pick.insert(e.name); break; }
    }
    Str real = real_path(out);
    auto place = [&](const Str &n) {
        Str d = real_path(path_join(out, n));
        if (d != real && !d.starts_with(real + "/")) throw Trouble("“" + n + "” would land outside the folder.");
        return d;
    };
    if (k == "zip") {
        Zip z(path);
        for (auto &i : z.list) {
            Str n = safe(i.name);
            if (n.empty() || !pick.count(n)) continue;
            Str dst = place(n);
            if (i.is_dir()) { make_all_dirs(dst); continue; }
            make_all_dirs(dir_name(dst));
            Out f;
            try { z.read(i, password, [&] { f.begin(dst); }, [&](View s) { f.put(s); }); }
            catch (const Unknown &) { f.done(); seven_extract(path, pick, out, password); return; }       // AES: 7-Zip reads it
            f.done();
        }
        return;
    }
    if (k == "tar" || k == "tarzst" || k == "deb") {
        std::optional<Tar> file;
        std::optional<Stream> stream;
        if (k == "tar") file.emplace(path); else stream.emplace(k, path);
        Tar &tf = file ? *file : *stream->tf;
        try {
            for (size_t j = 0; auto *m = tf.at(j); j++) {
                Str n = safe(m->name);
                if (n.empty() || !pick.count(n)) continue;
                place(n);
                m->name = n;
                tf.extract(*m, out);
            }
        } catch (const Refused &e) { throw Trouble(Str("Left out something unsafe: ") + e.what()); }
        return;
    }
    if (k == "single") {
        Str prog, low = lower(path);
        for (auto &[e, p] : SINGLE) if (low.ends_with(e)) { prog = p; break; }
        Out f;
        f.begin(path_join(out, single_name(path)));
        int p[2];
        if (pipe2(p, O_CLOEXEC)) os_error(errno);
        pid_t pid;
        try { pid = start_program({ prog, "-dc", path }, { -1, f.fd, p[1], "", {}, false }); } catch (...) { close(p[0]); close(p[1]); throw; }
        close(p[1]);
        Str err;
        char b[4096];
        for (double end = monotonic() + 3600; ;) {
            struct pollfd q = { p[0], POLLIN, 0 };
            if (int n = poll(&q, 1, std::max(0, (int)((end - monotonic()) * 1000))); n == 0) { kill(pid, SIGKILL); wait_for(pid); close(p[0]); throw Late("Command '[" + repr(prog) + ", '-dc', " + repr(path) + "]' timed out after 3600 seconds"); }
            ssize_t n = read(p[0], b, sizeof b); if (n < 0 && errno == EINTR) continue; if (n <= 0) break;
            err.append(b, n);
        }
        close(p[0]);
        if (wait_for(pid)) throw Trouble(cut(strip(valid(err)), -300));
        return;
    }
    seven_extract(path, pick, out, password);
}

/* ---- making archives ---- */
const Vec<Format> FORMATS{ { "zip", "ZIP", ".zip" }, { "7z", "7-Zip", ".7z" }, { "tar.gz", "tar.gz (gzip)", ".tar.gz" }, { "tar.bz2", "tar.bz2 (bzip2)", ".tar.bz2" },
                           { "tar.xz", "tar.xz (xz)", ".tar.xz" }, { "tar.zst", "tar.zst (Zstandard)", ".tar.zst" }, { "tar", "tar (not compressed)", ".tar" } };

const Format *format(View key) { for (auto &f : FORMATS) if (key == f.key) return &f; return nullptr; }

static Str level_of(View level, View prog)
{
    static const std::map<Str, std::map<Str, Str, std::less<>>, std::less<>> LEVELS{
        { "fast", { { "zip", "1" }, { "7z", "1" }, { "gzip", "1" }, { "bzip2", "1" }, { "xz", "1" }, { "zstd", "1" } } },
        { "normal", { { "zip", "6" }, { "7z", "5" }, { "gzip", "6" }, { "bzip2", "9" }, { "xz", "6" }, { "zstd", "6" } } },
        { "best", { { "zip", "9" }, { "7z", "9" }, { "gzip", "9" }, { "bzip2", "9" }, { "xz", "9" }, { "zstd", "19" } } } };
    auto l = LEVELS.find(level);
    if (l == LEVELS.end()) l = LEVELS.find("normal");
    return l->second.find(prog)->second;
}

static Str tar_prog(View fmt) { return fmt == "tar.gz" ? "gzip" : fmt == "tar.bz2" ? "bzip2" : fmt == "tar.xz" ? "xz" : "zstd"; }
static bool installed(const Str &p) { return !which(p).empty(); }

bool available(View fmt)
{
    if (fmt == "zip") return installed("zip") || !seven().empty();
    if (fmt == "7z") return !seven().empty();
    return installed("tar") && (fmt == "tar" || installed(tar_prog(fmt)));
}

bool takes_password(View fmt) { return (fmt == "zip" || fmt == "7z") && (!seven().empty() || (fmt == "zip" && installed("zip"))); }

Strs make_command(View fmt, const Str &out, const Strs &names, View level, const Str &password, bool hidden)
{
    Strs a;
    auto add = [&](const Strs &v) { a.insert(a.end(), v.begin(), v.end()); };
    auto finish = [&] { if (!hidden) a.push_back("-xr!.*"); add({ out, "--" }); add(names); return a; };
    if (fmt == "zip") {
        Str lv = level_of(level, "zip"), s = seven();
        if (!password.empty() && !s.empty()) { a = { s, "a", "-tzip", "-mx=" + lv, "-mem=AES256", "-p" + password, "-bd", "-y" }; return finish(); }      // AES rather than zip's own weak encryption
        if (installed("zip")) {
            a = { "zip", "-r", "-y", "-q", "-" + lv };
            if (!password.empty()) add({ "-P", password });
            a.push_back(out); add(names);
            if (!hidden) add({ "-x", ".*", "*/.*" });
            return a;
        }
        a = { s, "a", "-tzip", "-mx=" + lv, "-bd", "-y" };
        return finish();
    }
    if (fmt == "7z") {
        a = { seven(), "a", "-t7z", "-mx=" + level_of(level, "7z"), "-bd", "-y" };
        if (!password.empty()) add({ "-p" + password, "-mhe=on" });
        return finish();
    }
    a = { "tar", "-c", "-f", out };
    if (fmt != "tar") { Str prog = tar_prog(fmt); add({ "-I", prog + " -" + level_of(level, prog) + (prog == "xz" || prog == "zstd" ? " -T0" : "") }); }
    if (!hidden) a.push_back("--exclude=.*");
    a.push_back("--"); add(names);
    return a;
}
}
