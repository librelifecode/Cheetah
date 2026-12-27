/* ZIP and tar files: see packed.h. */
#include "packed.h"

#include <bzlib.h>
#include <cerrno>
#include <climits>
#include <cstring>
#include <fcntl.h>
#include <lzma.h>
#include <sys/stat.h>
#include <unistd.h>
#include <zlib.h>

namespace archives {
struct EndOfFile : Damaged { using Damaged::Damaged; };
struct ZlibError : std::runtime_error { using std::runtime_error::runtime_error; };
struct LzmaError : std::runtime_error { using std::runtime_error::runtime_error; };
static const char *CUT_OFF = "Compressed file ended before the end-of-stream marker was reached";

static int open_file(const Str &path)
{
    int fd = open(path.c_str(), O_RDONLY | O_CLOEXEC);
    struct stat st;
    if (fd < 0) file_error(errno, path);
    if (!fstat(fd, &st) && S_ISDIR(st.st_mode)) { close(fd); file_error(EISDIR, path); }
    return fd;
}

static size_t get(int fd, char *b, size_t n)                            // less than n only at the end
{
    size_t have = 0;
    while (have < n) {
        ssize_t r = ::read(fd, b + have, n - have);
        if (r < 0 && errno == EINTR) continue;
        if (r < 0) throw Trouble(fmt("[Errno %d] %s", errno, g_strerror(errno)), errno, G_FILE_ERROR);
        if (!r) break;
        have += r;
    }
    return have;
}

/* ---- what packed data is unpacked with ---- */
struct Codec {
    bool eof = false;
    virtual ~Codec() = default;
    /* Unpacks from in, which it shortens, until it is used up or n bytes are there. */
    virtual size_t run(View &in, char *out, size_t n) = 0;
};

struct Inflate : Codec {
    z_stream z = {};
    Inflate() { inflateInit2(&z, -MAX_WBITS); }
    ~Inflate() override { inflateEnd(&z); }
    size_t run(View &in, char *out, size_t n) override
    {
        size_t start = n;
        while (!eof && n) {
            uInt give = (uInt)std::min<size_t>(in.size(), INT_MAX), room = (uInt)std::min<size_t>(n, INT_MAX);
            z.next_in = (Bytef *)in.data(); z.avail_in = give; z.next_out = (Bytef *)out; z.avail_out = room;
            int r = inflate(&z, Z_SYNC_FLUSH);
            size_t made = room - z.avail_out;
            in.remove_prefix(give - z.avail_in); out += made; n -= made;
            if (r == Z_STREAM_END) eof = true;
            else if (r != Z_OK && r != Z_BUF_ERROR) throw ZlibError(fmt("Error %d while decompressing data", r) + (z.msg ? Str(": ") + z.msg : r == Z_DATA_ERROR ? ": invalid input data" : r == Z_STREAM_ERROR ? ": inconsistent stream state" : ""));
            else if (n && in.empty()) break;
        }
        return start - n;
    }
};

struct Bunzip : Codec {
    bz_stream z = {};
    Bunzip() { BZ2_bzDecompressInit(&z, 0, 0); }
    ~Bunzip() override { BZ2_bzDecompressEnd(&z); }
    size_t run(View &in, char *out, size_t n) override
    {
        size_t start = n;
        while (!eof && n) {
            unsigned give = (unsigned)std::min<size_t>(in.size(), INT_MAX), room = (unsigned)std::min<size_t>(n, INT_MAX);
            z.next_in = (char *)in.data(); z.avail_in = give; z.next_out = out; z.avail_out = room;
            int r = BZ2_bzDecompress(&z);
            size_t made = room - z.avail_out;
            in.remove_prefix(give - z.avail_in); out += made; n -= made;
            if (r == BZ_STREAM_END) eof = true;
            else if (r != BZ_OK) throw Trouble(r == BZ_DATA_ERROR || r == BZ_DATA_ERROR_MAGIC ? "Invalid data stream" : fmt("Unrecognized error from libbzip2: %d", r));
            else if (n && in.empty()) break;
        }
        return start - n;
    }
};

struct Unxz : Codec {
    lzma_stream z = LZMA_STREAM_INIT;
    lzma_options_lzma options = {};
    Unxz() { check(lzma_auto_decoder(&z, UINT64_MAX, 0)); }
    explicit Unxz(View props)                                           // as a ZIP file holds it: LZMA1 without a header
    {
        lzma_filter f[2] = { { LZMA_FILTER_LZMA1, nullptr }, { LZMA_VLI_UNKNOWN, nullptr } };
        check(lzma_properties_decode(&f[0], nullptr, (const uint8_t *)props.data(), props.size()));
        options = *(lzma_options_lzma *)f[0].options; free(f[0].options); f[0].options = &options;
        check(lzma_raw_decoder(&z, f));
    }
    ~Unxz() override { lzma_end(&z); }
    static void check(lzma_ret r)
    {
        switch (r) {
        case LZMA_OK: case LZMA_STREAM_END: case LZMA_NO_CHECK: case LZMA_GET_CHECK: case LZMA_BUF_ERROR: return;
        case LZMA_UNSUPPORTED_CHECK: throw LzmaError("Unsupported integrity check");
        case LZMA_MEM_ERROR: case LZMA_MEMLIMIT_ERROR: throw LzmaError("Memory usage limit exceeded");
        case LZMA_FORMAT_ERROR: throw LzmaError("Input format not supported by decoder");
        case LZMA_OPTIONS_ERROR: throw LzmaError("Invalid or unsupported options");
        case LZMA_DATA_ERROR: throw LzmaError("Corrupt input data");
        default: throw LzmaError("Internal error");
        }
    }
    size_t run(View &in, char *out, size_t n) override
    {
        size_t start = n;
        while (!eof && n) {
            z.next_in = (const uint8_t *)in.data(); z.avail_in = in.size(); z.next_out = (uint8_t *)out; z.avail_out = n;
            lzma_ret r = lzma_code(&z, LZMA_RUN);
            size_t made = n - z.avail_out;
            in.remove_prefix(in.size() - z.avail_in); out += made; n -= made;
            check(r);
            if (r == LZMA_STREAM_END) eof = true;
            else if (n && in.empty()) break;
        }
        return start - n;
    }
};

/* ---- files that are read from the front to the back ---- */
struct Raw {                                                            // one read() gives what there is without asking for much more
    int fd;
    Str held;                                                           // read from the file and not used yet
    size_t used = 0;
    int64_t pos = 0;
    bool full = false;                                                  // the codec may have more to give before it needs more
    bool ended = false;
    std::unique_ptr<Codec> codec;
    explicit Raw(const Str &path) : fd(open_file(path)) {}
    virtual ~Raw() { close(fd); }
    virtual std::unique_ptr<Codec> fresh() = 0;
    virtual size_t more(char *b, size_t n) = 0;
    virtual void rewind() { lseek(fd, 0, SEEK_SET); held.clear(); used = 0; pos = 0; full = ended = false; codec = fresh(); }
    size_t fill(size_t n)                                               // for when held is used up
    {
        held.resize(n); used = 0;
        held.resize(get(fd, held.data(), n));
        return held.size();
    }
    size_t unpack(char *b, size_t n)
    {
        View in = View(held).substr(used);
        size_t made = codec->run(in, b, n);
        used = held.size() - in.size(); full = made == n;
        return made;
    }
    size_t read(char *b, size_t n) { size_t r = n ? more(b, n) : 0; pos += r; return r; }
    void seek(int64_t to)
    {
        if (to < pos) rewind();
        char b[8192];
        for (int64_t left = to - pos; left > 0;) { size_t r = read(b, std::min<int64_t>(sizeof b, left)); if (!r) break; left -= r; }
    }
};

template <class C, class Trailing> struct Streams : Raw {               // .bz2 and .xz: one stream after the other, and whatever follows is left alone
    explicit Streams(const Str &path) : Raw(path) { codec = fresh(); }
    std::unique_ptr<Codec> fresh() override { return std::make_unique<C>(); }
    size_t more(char *b, size_t n) override
    {
        size_t made = 0;
        while (!ended && !made) {
            if (codec->eof) {
                if (used == held.size() && !fill(8192)) { ended = true; break; }
                codec = fresh(); full = false;
                try { made = unpack(b, n); } catch (const Trailing &) { ended = true; made = 0; }
            } else {
                if (!full && used == held.size() && !fill(8192)) throw EndOfFile(CUT_OFF);
                made = unpack(b, n);
            }
        }
        return made;
    }
};

struct Gunzip : Raw {
    bool start = true;                                                  // of a member
    uLong crc = 0;
    uint32_t length = 0;
    explicit Gunzip(const Str &path) : Raw(path) { codec = fresh(); }
    std::unique_ptr<Codec> fresh() override { return std::make_unique<Inflate>(); }
    void rewind() override { Raw::rewind(); start = true; }
    int byte() { return used == held.size() && !fill(8192) ? -1 : (unsigned char)held[used++]; }
    unsigned char sure() { int c = byte(); if (c < 0) throw EndOfFile(CUT_OFF); return (unsigned char)c; }
    uint32_t number(int n) { uint32_t v = 0; for (int i = 0; i < n; i++) v |= (uint32_t)sure() << 8 * i; return v; }
    bool header()
    {
        int a = byte(), b = a < 0 ? -1 : byte();
        if (a < 0) return false;
        if (a != 037 || b != 0213) throw Trouble("Not a gzipped file");
        int method = sure(), flags = sure();
        number(4); number(2);
        if (method != 8) throw Trouble("Unknown compression method");
        if (flags & 4) for (uint32_t n = number(2); n--;) sure();
        if (flags & 8) while (byte() > 0) {}
        if (flags & 16) while (byte() > 0) {}
        if (flags & 2) number(2);
        return true;
    }
    size_t more(char *b, size_t n) override
    {
        for (size_t made = 0; ;) {
            if (codec->eof) {                                           // the end of a member: check it, and see whether another follows
                uint32_t sum = number(4), size = number(4);
                if (sum != (uint32_t)crc) throw Trouble(fmt("CRC check failed 0x%x != 0x%x", sum, (uint32_t)crc));
                if (size != length) throw Trouble("Incorrect length of data produced");
                int c = 0;
                while (!c) c = byte();                                  // it may be padded
                if (c > 0) used--;
                start = true; full = false; codec = fresh();
            }
            if (start) { crc = crc32(0, nullptr, 0); length = 0; if (!header()) return 0; start = false; }
            bool any = full || used < held.size() || fill(131072);
            made = unpack(b, n);
            if (made) { crc = crc32(crc, (const Bytef *)b, (uInt)made); length += (uint32_t)made; return made; }
            if (!any) throw EndOfFile(CUT_OFF);
        }
    }
};

struct Buffered : Bytes {                                               // io.BufferedReader: it decides when the end of a stream is looked at
    std::unique_ptr<Raw> raw;
    char b[8192];
    size_t pos = 0, end = 0;
    explicit Buffered(std::unique_ptr<Raw> r) : raw(std::move(r)) {}
    int64_t tell() override { return raw->pos - (int64_t)(end - pos); }
    void seek(int64_t to) override
    {
        int64_t by = to - tell();
        if (by >= -(int64_t)pos && by <= (int64_t)(end - pos)) { pos += by; return; }
        pos = end = 0; raw->seek(to);
    }
    size_t read(char *out, size_t n) override
    {
        size_t have = std::min(n, end - pos);
        memcpy(out, b + pos, have); pos += have;
        if (have == n) return n;
        pos = end = 0;
        while (n - have >= sizeof b) { size_t r = raw->read(out + have, (n - have) / sizeof b * sizeof b); if (!r) return have; have += r; }
        while (have < n && end < sizeof b) {
            size_t r = raw->read(b + end, sizeof b - end);
            if (!r) break;
            end += r;
            size_t k = std::min(n - have, end - pos);
            memcpy(out + have, b + pos, k); have += k; pos += k;
        }
        return have;
    }
};

struct Plain : Bytes {
    int fd;
    int64_t pos = 0;
    explicit Plain(const Str &path) : fd(open_file(path)) {}
    ~Plain() override { close(fd); }
    int64_t tell() override { return pos; }
    void seek(int64_t to) override { pos = to; if (lseek(fd, to, SEEK_SET) < 0) throw Trouble(fmt("[Errno %d] %s", errno, g_strerror(errno)), errno, G_FILE_ERROR); }
    size_t read(char *b, size_t n) override { size_t r = get(fd, b, n); pos += r; return r; }
};

struct Pipe : Bytes {
    int fd;
    int64_t pos = 0;
    explicit Pipe(int f) : fd(f) {}
    ~Pipe() override { close(fd); }
    int64_t tell() override { return pos; }
    size_t read(char *b, size_t n) override { size_t r = get(fd, b, n); pos += r; return r; }
    void seek(int64_t to) override
    {
        if (to < pos) throw Damaged("seeking backwards is not allowed");
        char b[10240];
        while (to > pos) if (!read(b, std::min<int64_t>(sizeof b, to - pos))) break;
    }
};

/* ---- tar ---- */
struct HeaderError { enum Kind { EMPTY, TRUNCATED, END, INVALID, NEXT } kind; Str text; };
[[noreturn]] static void invalid(const char *text = "invalid header") { throw HeaderError{ HeaderError::INVALID, text }; }

static Str text_at(View b, size_t from, size_t n) { View s = b.substr(from, n); return Str(s.substr(0, s.find('\0'))); }        // up to the first NUL

static Tar::Wide number_at(View b, size_t from, size_t n)               // octal digits, or bytes if the first one says so
{
    if (from >= b.size()) throw std::runtime_error("index out of range");
    View s = b.substr(from, n);
    if ((unsigned char)s[0] == 0200 || (unsigned char)s[0] == 0377) {
        unsigned __int128 v = (unsigned char)s[0] == 0377 ? ~(unsigned __int128)0 : 0;
        for (size_t i = 1; i < s.size(); i++) v = v << 8 | (unsigned char)s[i];
        return (Tar::Wide)v;
    }
    Str t = text_at(b, from, n);
    for (unsigned char c : t) if (c > 127) invalid();
    t = strip(t);
    if (t.empty()) return 0;
    size_t sign = t[0] == '-' || t[0] == '+';
    if (t.size() > sign + 2 && t[sign] == '0' && (t[sign + 1] | 32) == 'o') t.erase(sign, 2);
    auto v = to_int(t, 8);
    if (!v) invalid();
    return *v;
}

static Tar::Wide blocks(Tar::Wide n) { if (n < 0) invalid("invalid offset"); return (n + 511) / 512 * 512; }
static int64_t place_of(Tar::Wide n) { if (n > INT64_MAX) throw std::runtime_error("int too large"); return (int64_t)n; }
static bool supported(char t) { return !t || strchr("01234567LKS", t); }
static int64_t whole(View s) { auto v = to_int(s); if (!v) throw std::runtime_error("invalid literal for int() with base 10: " + repr(s)); return *v; }

static void put(Vec<std::pair<Str, Str>> &d, const Str &k, const Str &v)
{
    for (auto &x : d) if (x.first == k) { x.second = v; return; }
    d.emplace_back(k, v);
}

static void say_more(Tar::Member &m, const Vec<std::pair<Str, Str>> &pax)  // what extended headers say of the file
{
    for (auto &[k, v] : pax) {
        if (k == "GNU.sparse.name") m.name = v;
        else if (k == "GNU.sparse.size" || k == "GNU.sparse.realsize") m.size = whole(v);
        else if (k == "path") m.name = rstrip(v, "/");
        else if (k == "linkpath") m.link = v;
        else if (k == "size") m.size = to_int(v).value_or(0);
        else if (k == "mtime") m.mtime = to_real(v).value_or(0);
    }
}

Tar::Tar(const Str &path)
{
    Str tried;
    auto open = [&](const char *name, auto make) {
        try { in = make(); first(); return true; }
        catch (const EndOfFile &) { if (Str(name) == "gz") throw; tried += Str("\n- method ") + name + ": ReadError(" + (Str(name) == "bz2" ? "'not a bzip2 file'" : "'not an lzma file'") + ")"; }
        catch (const Damaged &e) { tried += Str("\n- method ") + name + ": ReadError(" + repr(e.what()) + ")"; }
        list.clear(); everywhere.clear(); offset = 0; loaded = false;
        return false;
    };
    close(open_file(path));                                             // a file that cannot be read is another matter
    if (open("gz", [&] { return std::make_unique<Buffered>(std::make_unique<Gunzip>(path)); })) return;
    if (open("bz2", [&] { return std::make_unique<Buffered>(std::make_unique<Streams<Bunzip, Trouble>>(path)); })) return;
    if (open("xz", [&] { return std::make_unique<Buffered>(std::make_unique<Streams<Unxz, LzmaError>>(path)); })) return;
    if (open("tar", [&] { return std::make_unique<Plain>(path); })) return;
    throw Damaged("file could not be opened successfully:" + tried);
}

Tar::Tar(int pipe) : in(std::make_unique<Pipe>(pipe)) { next(); }
Tar::~Tar() = default;

void Tar::first()
{
    auto *b = dynamic_cast<Buffered *>(in.get());
    try { next(); }
    catch (const Trouble &) {
        if (b && dynamic_cast<Gunzip *>(b->raw.get())) throw Damaged("not a gzip file");
        if (b && dynamic_cast<Streams<Bunzip, Trouble> *>(b->raw.get())) throw Damaged("not a bzip2 file");
        throw;
    }
    catch (const LzmaError &) { throw Damaged("not an lzma file"); }
}

Str Tar::take(Wide n)
{
    Str out;
    for (Wide left = n; left > 0;) {
        size_t now = (size_t)std::min<Wide>(left, 1 << 20), had = out.size();
        out.resize(had + now);
        size_t r = in->read(out.data() + had, now);
        out.resize(had + r);
        if (r < now) break;
        left -= r;
    }
    return out;
}

/* The next file, with all the headers before it that tell more of it. */
std::unique_ptr<Tar::Member> Tar::header(bool check_dir)
{
    Str b = take(512);
    if (b.empty()) throw HeaderError{ HeaderError::EMPTY, "empty header" };
    if (b.size() != 512) throw HeaderError{ HeaderError::TRUNCATED, "truncated header" };
    if (b.find_first_not_of('\0') == Str::npos) throw HeaderError{ HeaderError::END, "end of file header" };
    int plain = 256, with_sign = 256;                                   // some old programs added up signed bytes
    for (size_t i = 0; i < 512; i++) if (i < 148 || i >= 156) { plain += (unsigned char)b[i]; with_sign += (signed char)b[i]; }
    Wide sum = number_at(b, 148, 8);
    if (sum != plain && sum != with_sign) invalid("bad checksum");

    auto m = std::make_unique<Member>();
    m->name = text_at(b, 0, 100);
    m->mode = (int)number_at(b, 100, 8); number_at(b, 108, 8); number_at(b, 116, 8);
    m->size = number_at(b, 124, 12); m->mtime = (double)number_at(b, 136, 12);
    m->type = b[156]; m->link = text_at(b, 157, 100);
    number_at(b, 329, 8); number_at(b, 337, 8);
    Str prefix = text_at(b, 345, 155);
    if (check_dir && !m->type && m->name.ends_with("/")) m->type = '5';           // how the oldest tar marks a folder
    char type = m->type;
    bool gnu = type && strchr("LKS", type);
    Vec<std::pair<int64_t, int64_t>> pieces;
    bool go_on = false;
    Wide real = 0;
    if (type == 'S') {
        for (int i = 0; i < 4; i++) { auto at = number_at(b, 386 + 24 * i, 12), n = number_at(b, 398 + 24 * i, 12); pieces.emplace_back((int64_t)at, (int64_t)n); }
        go_on = b[482]; real = number_at(b, 483, 12);
    }
    if (m->is_dir()) m->name = rstrip(m->name, "/");
    if (!prefix.empty() && !gnu) m->name = prefix + "/" + m->name;
    m->offset = in->tell() - 512;
    int64_t from = m->offset;

    auto follow = [&] {
        try { return header(false); }
        catch (const HeaderError &e) { throw HeaderError{ HeaderError::NEXT, e.text }; }
    };
    if (type == 'L' || type == 'K') {                                   // a name too long for the header
        Str text = take(blocks(m->size));
        auto n = follow();
        n->offset = from;
        (type == 'L' ? n->name : n->link) = text_at(text, 0, text.size());
        if (n->is_dir() && n->name.ends_with("/")) n->name.pop_back();
        return n;
    }
    if (type == 'S') {                                                  // a file with holes
        while (go_on) {
            Str more = take(512);
            for (int i = 0; i < 21; i++) { auto at = number_at(more, 24 * i, 12), n = number_at(more, 24 * i + 12, 12); if (at && n) pieces.emplace_back((int64_t)at, (int64_t)n); }
            if (more.size() < 505) throw std::runtime_error("index out of range");
            go_on = more[504];
        }
        m->sparse = pieces;
        m->data = in->tell(); offset = place_of(m->data + blocks(m->size)); m->size = real;
        return m;
    }
    if (type == 'x' || type == 'g' || type == 'X') {                    // extended headers: "length key=value\n" each
        Str text = take(blocks(m->size));
        Pax own_ = everywhere, &pax = type == 'g' ? everywhere : own_;
        Vec<std::pair<Str, Str>> raw;
        for (size_t pos = 0; pos < text.size() && text[pos];) {
            size_t e = pos;
            while (e < text.size() && e - pos < 20 && g_ascii_isdigit(text[e])) e++;
            if (e == pos || e >= text.size() || text[e] != ' ') invalid();
            auto len = to_int(View(text).substr(pos, e - pos));
            if (!len || *len < 5 || *len > (int64_t)(text.size() - pos)) invalid();
            size_t last = pos + *len - 1;
            Parts p = last > e + 1 ? partition(View(text).substr(e + 1, last - e - 1), "=") : Parts();
            if (p.a.empty() || p.sep.empty() || text[last] != '\n') invalid();
            raw.emplace_back(p.a, p.b);
            pos += *len;
        }
        for (auto &[k, v] : raw) put(pax, k, v);
        auto n = follow();
        auto say = [&](const char *k) -> const Str * { for (auto &x : pax) if (x.first == k) return &x.second; return nullptr; };
        Vec<int64_t> v;
        auto pairs = [&] { n->sparse.emplace(); for (size_t i = 0; i + 1 < v.size(); i += 2) n->sparse->emplace_back(v[i], v[i + 1]); };
        if (auto *map = say("GNU.sparse.map")) { for (auto &x : split(*map, ",")) v.push_back(whole(x)); pairs(); }
        else if (say("GNU.sparse.size")) {
            Vec<int64_t> at, size;
            for (auto &[k, x] : raw) if (k == "GNU.sparse.offset" || k == "GNU.sparse.numbytes") { auto i = to_int(x); if (!i) invalid(); (k == "GNU.sparse.offset" ? at : size).push_back(*i); }
            n->sparse.emplace();
            for (size_t i = 0; i < std::min(at.size(), size.size()); i++) n->sparse->emplace_back(at[i], size[i]);
        } else if (auto *a = say("GNU.sparse.major"), *c = say("GNU.sparse.minor"); a && c && *a == "1" && *c == "0") {
            Str rest = take(512);                                       // the map comes before the contents
            auto line = [&] {
                size_t e = rest.find('\n');
                if (e == Str::npos) throw std::runtime_error("not enough values to unpack (expected 2, got 1)");
                int64_t x = whole(View(rest).substr(0, e)); rest.erase(0, e + 1);
                return x;
            };
            int64_t count = line();
            while ((int64_t)v.size() < count * 2) { if (!has(rest, "\n")) rest += take(512); v.push_back(line()); }
            n->data = in->tell(); pairs();
        }
        if (type != 'g') {
            say_more(*n, pax);
            n->offset = from;
            if (say("size")) offset = place_of(n->data + (n->regular() || !supported(n->type) ? blocks(n->size) : 0));
        }
        return n;
    }
    m->data = in->tell();
    offset = place_of(m->data + (m->regular() || !supported(type) ? blocks(m->size) : 0));
    say_more(*m, everywhere);
    if (m->is_dir()) m->name = rstrip(m->name, "/");
    return m;
}

bool Tar::next()
{
    if (offset != in->tell()) {
        if (!offset) { loaded = true; return false; }
        char c;
        in->seek(offset - 1);
        if (!in->read(&c, 1)) throw Damaged("unexpected end of data");
    }
    try { list.push_back(header(true)); return true; }
    catch (const HeaderError &e) {
        if (e.kind == HeaderError::NEXT || (!offset && e.kind != HeaderError::END)) throw Damaged(e.kind == HeaderError::EMPTY ? "empty file" : e.text);
    }
    catch (const ZlibError &e) { throw Damaged(Str("zlib error: ") + e.what()); }
    loaded = true;
    return false;
}

Tar::Member *Tar::at(size_t n)
{
    while (n >= list.size() && !loaded) next();
    return n < list.size() ? list[n].get() : nullptr;
}

/* ---- taking files out of it ---- */
struct NotVital {};                                                     // tarfile.ExtractError: the rest of this one is left out

static bool inside(const Str &p, const Str &folder) { return p == folder || p.starts_with(folder == "/" ? folder : folder + "/"); }

/* tarfile's filter "data": what must not come out, and what is changed about the rest.  The mode, -1 for the usual one. */
static int data_filter(Tar::Member &m, const Str &out)
{
    Str dest = real_path(out, true), name = lstrip(m.name, "/"), to = real_path(path_join(dest, name), true);
    if (!inside(to, dest)) throw Refused(repr(m.name) + " would be extracted to " + repr(to) + ", which is outside the destination");
    int mode = m.mode & 0755;
    if (m.regular() || m.type == '1') { if (!(mode & 0100)) mode &= ~0111; mode |= 0600; }
    else if (m.is_dir() || m.type == '2') mode = -1;
    else throw Refused(repr(m.name) + " is a special file");
    if (m.type == '1' || m.type == '2') {
        if (m.link.starts_with("/")) throw Refused(repr(m.name) + " is a link to an absolute path");
        if (to == dest) throw Refused(repr(m.name) + " would be extracted to " + repr(to) + ", which is outside the destination");
        Str link = norm_path(m.link);
        to = real_path(m.type == '2' ? path_join(dest, dir_name(rstrip(name, "/")), link) : path_join(dest, link), true);
        if (!inside(to, dest)) throw Refused(repr(m.name) + " would link to " + repr(to) + ", which is outside the destination");
        m.link = link;
    }
    m.name = name;
    return mode;
}

void make_all_dirs(const Str &p)
{
    Str q = rstrip(p, "/"), up = dir_name(q.empty() ? p : q);
    if (!up.empty() && up != p && !exists(up)) try { make_all_dirs(up); } catch (const Trouble &e) { if (e.code != EEXIST) throw; }
    if (mkdir(p.c_str(), 0777) && !is_dir(p)) file_error(errno, p);
}

void Tar::extract(Member &m, const Str &out)
{
    Member f = m;
    int mode = data_filter(f, out);
    f.mode = mode;
    try { place(f, path_join(out, f.name), out, false); } catch (const NotVital &) {}
}

void Tar::place(const Member &m, const Str &where, const Str &out, bool again)
{
    static thread_local int deep = 0;
    struct Deep { Deep() { if (++deep > 300) { deep--; throw std::runtime_error("maximum recursion depth exceeded"); } } ~Deep() { deep--; } } guard;
    Str path = rstrip(where, "/"), up = dir_name(path);
    if (!up.empty() && !exists(up)) make_all_dirs(up);
    if (m.regular()) write(m, path);
    else if (m.is_dir()) { if (mkdir(path.c_str(), 0777) && !(errno == EEXIST && is_dir(path))) file_error(errno, path); }
    else {
        bool done, failed = false;
        if (m.type == '2') done = !(l_exists(path) && unlink(path.c_str())) && !symlink(m.link.c_str(), path.c_str()), failed = !done;
        else { Str old = path_join(out, m.link); bool there = exists(old); done = there && !link(old.c_str(), path.c_str()); failed = there && !done; }
        if (!done) {                                                    // take what it leads to instead, from the archive
            Str name = m.link;
            if (m.type == '2') { Str d = dir_name(m.name); name = d.empty() ? name : name.empty() ? d : d + "/" + name; }
            name = norm_path(name);
            while (!loaded) next();
            size_t k = list.size();
            if (m.type == '1') while (k && list[--k]->offset != m.offset) {}
            Member *found = nullptr;
            while (k-- && !found) if (norm_path(list[k]->name) == name) found = list[k].get();
            if (!found) { if (failed) throw NotVital(); throw std::runtime_error("linkname " + repr(name) + " not found"); }
            Member copy = *found, same = *found;
            same.name = m.name;
            try { data_filter(same, out); copy.mode = data_filter(copy, out); }
            catch (const std::runtime_error &) { throw Refused("link " + repr(m.name) + " would be extracted as a copy of " + repr(found->name) + ", which was rejected"); }
            place(copy, path, out, true);
        }
    }
    if (m.type == '2') return;
    if (m.mode >= 0 && chmod(path.c_str(), m.mode)) throw NotVital();
    double s = std::floor(m.mtime);
    struct timespec t[2];
    t[0].tv_sec = (time_t)s; t[0].tv_nsec = (long)((m.mtime - s) * 1e9); t[1] = t[0];
    if (utimensat(AT_FDCWD, path.c_str(), t, 0)) throw NotVital();
}

struct Target {                                                         // a file that is being written
    int fd;
    explicit Target(const Str &p) : fd(open(p.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0666)) { if (fd < 0) file_error(errno, p); }
    ~Target() { if (fd >= 0) close(fd); }
    [[noreturn]] static void bad() { throw Trouble(fmt("[Errno %d] %s", errno, g_strerror(errno)), errno, G_FILE_ERROR); }
    void put(View s) { while (!s.empty()) { ssize_t n = ::write(fd, s.data(), s.size()); if (n < 0 && errno == EINTR) continue; if (n < 0) bad(); s.remove_prefix(n); } }
    void done() { int f = fd; fd = -1; if (close(f)) bad(); }
};

void Tar::write(const Member &m, const Str &path)
{
    in->seek(m.data);
    Target t(path);
    auto copy = [&](int64_t left) {
        char b[16384];
        while (left > 0) {
            size_t n = (size_t)std::min<int64_t>(sizeof b, left);
            if (in->read(b, n) < n) throw Damaged("unexpected end of data");
            t.put(View(b, n)); left -= n;
        }
    };
    if (m.sparse) {
        for (auto &[at, n] : *m.sparse) { if (lseek(t.fd, at, SEEK_SET) < 0) Target::bad(); copy(n); }
        if (ftruncate(t.fd, place_of(m.size))) Target::bad();
    } else copy(place_of(m.size));
    t.done();
}

/* ---- ZIP ---- */
static uint32_t u16(View s, size_t i) { return (unsigned char)s[i] | (unsigned char)s[i + 1] << 8; }
static uint32_t u32(View s, size_t i) { return u16(s, i) | u16(s, i + 2) << 16; }
static uint64_t u64(View s, size_t i) { return u32(s, i) | (uint64_t)u32(s, i + 4) << 32; }
static int64_t fits(uint64_t v) { return (int64_t)std::min<uint64_t>(v, INT64_MAX); }

/* The letters of the first IBM PC, in which names are written unless the file says UTF-8. */
static Str cp437(View s)
{
    static const auto upper = chars("ÇüéâäàåçêëèïîìÄÅÉæÆôöòûùÿÖÜ¢£¥₧ƒáíóúñÑªº¿⌐¬½¼¡«»░▒▓│┤╡╢╖╕╣║╗╝╜╛┐└┴┬├─┼╞╟╚╔╩╦╠═╬╧╨╤╥╙╘╒╓╫╪┘┌█▄▌▐▀αßΓπΣσµτΦΘΩδ∞φε∩≡±≥≤⌠⌡÷≈°∙·√ⁿ²■ ");
    Str out;
    for (unsigned char c : s) if (c < 128) out += (char)c; else out += utf8(upper[c - 128]);
    return out;
}

static Str zip_name(View raw, int flags)
{
    if (!(flags & 0x800)) return cp437(raw);
    if (!g_utf8_validate(raw.data(), raw.size(), nullptr) && valid(raw) != raw) throw std::runtime_error("'utf-8' codec can't decode the name of a file");
    return Str(raw);
}

Zip::Zip(const Str &path)
{
    fd = open_file(path);
    try { contents(); } catch (...) { close(fd); throw; }
}

Zip::~Zip() { close(fd); }

Str Zip::at(int64_t from, size_t n) const
{
    if (from < 0) throw Trouble("[Errno 22] Invalid argument", EINVAL, G_FILE_ERROR);
    Str out;
    while (out.size() < n) {
        size_t had = out.size(), now = std::min<size_t>(n - had, 1 << 20);
        out.resize(had + now);
        ssize_t r = pread(fd, out.data() + had, now, from + (int64_t)had);
        if (r < 0 && errno == EINTR) { out.resize(had); continue; }
        if (r < 0) throw Trouble(fmt("[Errno %d] %s", errno, g_strerror(errno)), errno, G_FILE_ERROR);
        out.resize(had + r);
        if (!r) break;
    }
    return out;
}

void Zip::contents()
{
    static const Damaged none("File is not a zip file");
    struct stat st;
    if (fstat(fd, &st)) throw none;
    int64_t length = S_ISREG(st.st_mode) ? st.st_size : 0, place;       // of the record at the end
    if (length < 22) throw none;
    Str end = at(length - 22, 22);
    if (end.size() == 22 && end.starts_with("PK\5\6") && end[20] == 0 && end[21] == 0) place = length - 22;
    else {                                                              // it has a comment, which can be up to 64 KB long
        int64_t from = std::max<int64_t>(length - 65535 - 22, 0);
        Str tail = at(from, 65535 + 22);
        size_t p = tail.rfind("PK\5\6");
        if (p == Str::npos || tail.size() - p < 22) throw none;
        end = tail.substr(p, 22); place = from + (int64_t)p;
    }
    uint64_t size = u32(end, 12), start = u32(end, 16);
    if (int64_t o = place - 20; o >= 0) {                               // for files too large for the fields above
        Str loc = at(o, 20);
        if (loc.size() != 20) throw none;
        if (loc.starts_with("PK\6\7")) {
            uint64_t to = u64(loc, 8);
            if (u32(loc, 4) || u32(loc, 16) > 1) throw Damaged("zipfiles that span multiple disks are not supported");
            o -= 56;
            if (o < 0 || to > (uint64_t)o) throw Damaged("Corrupt zip64 end of central directory locator");
            uint64_t extra = (uint64_t)o - to;
            Str rec = at((int64_t)to, 56);
            if (rec.size() != 56) throw none;
            if (!rec.starts_with("PK\6\6") && to != (uint64_t)o) { extra = 0; rec = at(o, 56); if (rec.size() != 56) throw none; }
            if (!rec.starts_with("PK\6\6")) throw Damaged("Zip64 end of central directory record not found");
            size = u64(rec, 40); start = u64(rec, 48);
            if (start + size != to || start + size < start || u64(rec, 4) + 12 != 56 + extra) throw Damaged("Corrupt zip64 end of central directory record");
            place = o - (int64_t)extra;
        }
    }
    /* something may have been put before the ZIP file, such as the program that unpacks it */
    int64_t before = place - fits(size) - fits(start), from = place - fits(size);
    if (from < 0) throw Damaged("Bad offset for central directory");
    Str d = at(from, size);
    for (size_t p = 0; p < size;) {
        View c = View(d).substr(std::min(p, d.size()), 46);
        if (c.size() != 46) throw Damaged("Truncated central directory");
        if (!c.starts_with("PK\1\2")) throw Damaged("Bad magic number for central directory");
        size_t names = u16(c, 28), extras = u16(c, 30), comment = u16(c, 32);
        View rest = View(d).substr(p + 46);
        Member m;
        m.raw = rest.substr(0, names);
        View x = names < rest.size() ? rest.substr(names, extras) : View();
        m.flags = (int)u16(c, 8); m.method = (int)u16(c, 10); m.time = (int)u16(c, 12); m.date = (int)u16(c, 14);
        m.crc = u32(c, 16); m.packed = u32(c, 20); m.size = u32(c, 24);
        uint64_t offset = u32(c, 42);
        Str name = zip_name(m.raw, m.flags);
        m.name = name.substr(0, name.find('\0'));                       // what follows a NUL is a trick
        if (int v = (unsigned char)c[6]; v > 63) throw Unknown(fmt("zip file version %.1f", v / 10.));
        while (x.size() >= 4) {
            unsigned kind = u16(x, 0), n = u16(x, 2);
            if (n + 4 > x.size()) throw Damaged(fmt("Corrupt extra field %04x (size=%d)", kind, n));
            View f = x.substr(4, n);
            if (kind == 1) {
                auto big = [&](const char *what) { if (f.size() < 8) throw Damaged(fmt("Corrupt zip64 extra field. %s not found.", what)); uint64_t v = u64(f, 0); f.remove_prefix(8); return v; };
                if (m.size == 0xffffffff || m.size == INT64_MAX) m.size = fits(big("File size"));
                if (m.packed == 0xffffffff) m.packed = fits(big("Compress size"));
                if (offset == 0xffffffff) offset = big("Header offset");
            } else if (kind == 0x7075) {                                // the name in UTF-8 beside the old one
                if (f.size() < 5) throw Damaged("Corrupt unicode path extra field (0x7075)");
                if (f[0] == 1 && u32(f, 1) == crc32(0, (const Bytef *)m.raw.data(), (uInt)m.raw.size())) {
                    Str u(f.substr(5));
                    if (valid(u) != u) throw Damaged("Corrupt unicode path extra field (0x7075): invalid utf-8 bytes");
                    if (!u.empty()) m.name = u.substr(0, u.find('\0'));
                }
            }
            x.remove_prefix(n + 4);
        }
        m.offset = fits(offset) + before;
        list.push_back(std::move(m));
        p += 46 + names + extras + comment;
    }
    Vec<Member *> order;
    for (auto &m : list) order.push_back(&m);
    std::stable_sort(order.begin(), order.end(), [](auto *a, auto *b) { return a->offset < b->offset; });
    int64_t next = from;
    for (size_t i = order.size(); i--;) { order[i]->end = next; next = order[i]->offset; }
}

const Zip::Member *Zip::find(View name) const
{
    for (size_t i = list.size(); i--;) if (list[i].name == name) return &list[i];
    return nullptr;
}

struct Cipher {                                                         // ZIP's own, weak way with passwords
    uint32_t a = 305419896, b = 591751049, c = 878082192;
    const z_crc_t *table = get_crc_table();
    uint32_t crc(unsigned char ch, uint32_t v) const { return v >> 8 ^ table[(v ^ ch) & 0xff]; }
    void turn(unsigned char ch) { a = crc(ch, a); b = (b + (a & 0xff)) * 134775813 + 1; c = crc((unsigned char)(b >> 24), c); }
    explicit Cipher(View password) { for (char x : password) turn((unsigned char)x); }
    void open(Str &s) { for (char &x : s) { uint32_t k = (c | 2) & 0xffff; x = (char)((unsigned char)x ^ (k * (k ^ 1) >> 8 & 0xff)); turn((unsigned char)x); } }
};

void Zip::read(const Member &m, const Str &password, const std::function<void()> &start, const std::function<void(View)> &to) const
{
    Str h = at(m.offset, 30);
    if (h.size() != 30) throw Damaged("Truncated file header");
    if (!h.starts_with("PK\3\4")) throw Damaged("Bad magic number for file header");
    int names = (int)u16(h, 26), extras = (int)u16(h, 28), flags = (int)u16(h, 6);
    Str raw = at(m.offset + 30, names);
    int64_t pos = m.offset + 30 + (int64_t)raw.size() + extras;
    if (m.flags & 0x20) throw Unknown("compressed patched data (flag bit 5)");
    if (m.flags & 0x40) throw Unknown("strong encryption (flag bit 6)");
    if (zip_name(raw, flags) != zip_name(m.raw, m.flags)) throw Damaged("File name in directory " + repr(zip_name(m.raw, m.flags)) + " and header b" + repr(raw) + " differ.");
    if (m.packed > m.end - pos && m.end != m.offset) throw Damaged("Overlapped entries: " + repr(zip_name(m.raw, m.flags)) + " (possible zip bomb)");
    if (m.locked() && password.empty()) throw NeedPassword("File " + repr(m.name) + " is encrypted, password required for extraction");
    if (m.method != 0 && m.method != 8 && m.method != 12 && m.method != 14) throw Unknown("That compression method is not supported");

    std::unique_ptr<Codec> codec;
    if (m.method == 8) codec = std::make_unique<Inflate>(); else if (m.method == 12) codec = std::make_unique<Bunzip>();
    int64_t packed = m.packed, left = m.size;                           // what is still to be read, and to come out
    std::optional<Cipher> cipher;
    if (m.locked()) {
        cipher.emplace(password);
        Str lead = at(pos, 12);
        if (lead.size() < 12) throw std::runtime_error("index out of range");
        pos += 12; packed -= 12;
        cipher->open(lead);
        if ((unsigned char)lead[11] != (m.flags & 8 ? m.time >> 8 & 0xff : (int)(m.crc >> 24))) throw NeedPassword("Bad password for file " + repr(m.name));
    }
    start();

    uint32_t crc = (uint32_t)crc32(0, nullptr, 0);
    Str tail, head;                                                     // packed bytes that wait; the front of an LZMA stream
    bool eof = false;
    auto get2 = [&](int64_t n) -> Str {
        if (packed <= 0) return "";
        Str s = at(pos, (size_t)std::min<int64_t>(std::max<int64_t>(n, 4096), packed));
        pos += (int64_t)s.size(); packed -= (int64_t)s.size();
        if (s.empty()) throw Damaged("");
        if (cipher) cipher->open(s);
        return s;
    };
    auto all = [&](View in) { Str out; char b[65536]; for (;;) { size_t r = codec->run(in, b, sizeof b); out.append(b, r); if (r < sizeof b) return out; } };
    auto get1 = [&](int64_t n) -> Str {
        Str data;
        if (m.method == 8) {
            data = std::move(tail); tail.clear();
            if (n > (int64_t)data.size()) data += get2(n - (int64_t)data.size());
            View in = data;
            Str out((size_t)std::max<int64_t>(n, 4096), '\0');
            out.resize(codec->run(in, out.data(), out.size()));
            if (!codec->eof) tail = in;
            eof = codec->eof || (packed <= 0 && tail.empty());
            if (eof && !codec->eof) out += all(tail);
            data = std::move(out);
        } else {
            data = get2(n);
            if (!m.method) eof = packed <= 0;
            else if (m.method == 14 && !codec) {
                head += data;
                size_t props = head.size() > 4 ? u16(head, 2) : 0;
                if (head.size() <= 4 || head.size() <= 4 + props) data.clear();
                else { codec = std::make_unique<Unxz>(View(head).substr(4, props)); data = all(View(head).substr(4 + props)); }
                eof = (codec && codec->eof) || packed <= 0;
            } else { data = all(data); eof = codec->eof || packed <= 0; }
        }
        if ((int64_t)data.size() > left) data.resize((size_t)std::max<int64_t>(left, 0));
        left -= (int64_t)data.size();
        if (left <= 0) eof = true;
        crc = (uint32_t)crc32(crc, (const Bytef *)data.data(), (uInt)data.size());
        if (eof && crc != m.crc) throw Damaged("Bad CRC-32 for file " + repr(m.name));
        return data;
    };
    const size_t PIECE = 65536;
    for (Str have; ;) {                                                 // whole pieces, so that a bad one leaves the same behind as Python does
        while (have.size() < PIECE && !eof) have += get1((int64_t)(PIECE - have.size()));
        if (have.empty()) return;
        size_t n = std::min(PIECE, have.size());
        to(View(have).substr(0, n)); have.erase(0, n);
    }
}

Str Zip::read(const Member &m, const Str &password) const
{
    Str out;
    read(m, password, [] {}, [&](View s) { out += s; });
    return out;
}
}
