/* Reading ZIP and tar files, the way Python's zipfile and tarfile do: the same names, the same things refused,
 * the same words when a file is damaged. */
#pragma once
#include "base.h"

namespace archives {
/* What goes wrong when a file is not what it should be.  None of these is a Trouble: callers say what they expect. */
struct Damaged : std::runtime_error { using std::runtime_error::runtime_error; };          // BadZipFile, TarError, EOFError
struct Refused : Damaged { using Damaged::Damaged; };                   // tarfile.FilterError: it could do harm
struct NeedPassword : std::runtime_error { NeedPassword(const Str &m = "password") : std::runtime_error(m) {} };
struct Unknown : std::runtime_error { using std::runtime_error::runtime_error; };          // NotImplementedError: a way of packing we do not know

struct Zip {
    struct Member {
        Str name;                                           // UTF-8, with / between folders
        int64_t size = 0, packed = 0;
        int date = 0, time = 0;                             // as DOS writes them
        int method = 0, flags = 0;
        uint32_t crc = 0;
        int64_t offset = 0, end = 0;                        // of its header, and of what follows it
        Str raw;                                            // the name before anything was done to it
        bool is_dir() const { return name.ends_with("/"); }
        bool locked() const { return flags & 1; }
    };
    Vec<Member> list;
    explicit Zip(const Str &path);                          // throws Damaged, or Trouble if the file cannot be read
    ~Zip();
    Zip(const Zip &) = delete;
    const Member *find(View name) const;                    // the last of that name
    /* Hands the contents on in pieces.  start is called before the first, when it is clear that the member can be read. */
    void read(const Member &m, const Str &password, const std::function<void()> &start, const std::function<void(View)> &to) const;
    Str read(const Member &m, const Str &password = "") const;
private:
    int fd = -1;
    Str at(int64_t from, size_t n) const;
    void contents();
};

void make_all_dirs(const Str &p);                            // os.makedirs(p, exist_ok=True)

struct Bytes {                                              // something to read from; less than n only at the end
    virtual ~Bytes() = default;
    virtual size_t read(char *b, size_t n) = 0;
    virtual int64_t tell() = 0;
    virtual void seek(int64_t to) = 0;
};

struct Tar {
    using Wide = __int128;
    struct Member {
        Str name, link;
        Wide size = 0;
        double mtime = 0;
        int mode = 0;
        char type = '0';
        int64_t offset = 0, data = 0;
        std::optional<Vec<std::pair<int64_t, int64_t>>> sparse;
        bool is_dir() const { return type == '5'; }
        bool regular() const { return type == '0' || !type || type == '7' || type == 'S'; }
    };
    explicit Tar(const Str &path);                          // finds out how it is packed: gzip, bzip2, xz or not at all
    explicit Tar(int pipe);                                 // a stream that cannot go back; we close it
    ~Tar();
    Member *at(size_t n);                                   // NULL after the last one
    void extract(Member &m, const Str &out);                // with tarfile's filter "data"
private:
    using Pax = Vec<std::pair<Str, Str>>;
    std::unique_ptr<Bytes> in;
    Vec<std::unique_ptr<Member>> list;
    Pax everywhere;                                         // global headers
    int64_t offset = 0;
    bool loaded = false;
    void first();
    bool next();
    Str take(Wide n);
    std::unique_ptr<Member> header(bool check_dir);
    void place(const Member &m, const Str &path, const Str &out, bool again);
    void write(const Member &m, const Str &path);
};
}
