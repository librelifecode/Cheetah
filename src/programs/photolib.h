/* The photo library behind Photos: storage, albums, import and dates.  No widgets.  As cheetah/photolib.py.
 *
 * <library>/Originals/YYYY/YYYY-MM-DD/ holds the pictures; <library>/library.json
 * remembers the rest.  The pictures are the truth: the index can be rebuilt from them. */
#pragma once
#include "base.h"

#include <mutex>

namespace photolib {
using File = Ref<GFile>;
using Info = Ref<GFileInfo>;
using Stopped = std::function<bool()>;
using Failures = Vec<std::pair<Str, Str>>;                  // what, and why not
struct Cancelled : std::exception {};

extern const Strs PICTURES, MOVIES;                         // endings, with the dot
bool is_movie(const Str &name);
bool is_media(const Str &name);
Str default_root();

struct When {                                               // a date and time as the camera's clock said
    int year, month, day, hour, minute, second;
    Str iso() const { return fmt("%04d-%02d-%02dT%02d:%02d:%02d", year, month, day, hour, minute, second); }
    bool operator==(const When &) const = default;
};
struct Exif { std::optional<When> date; int turn = 1; std::optional<Str> thumb; };       // when it was taken, orientation, the small picture inside
Exif exif_bytes(View head);                                 // from the first part of a file (JPEG, TIFF, or HEIC that carries a plain Exif block)
Exif exif(const Str &path);

Str hash_file(const Str &path, const Stopped &stop = nullptr);       // throws Trouble, Cancelled
void walk(const File &f, const std::function<void(const File &, const Info &)> &each, const Stopped &stop = nullptr, Failures *errors = nullptr, int depth = 0);       // every picture and movie in or under it; works on cameras and phones too
Vec<File> camera_folders(const File &root, const Stopped &stop = nullptr);       // the DCIM folders of a card, camera or phone: at the top, or one or two folders down
Str basename(GFile *f);

/* photos and albums in the order they came, as a dict of Python has them */
struct Photos {
    Json *find(const Str &k) { auto i = at.find(k); return i == at.end() ? nullptr : &i->second.second; }
    const Json *find(const Str &k) const { return const_cast<Photos *>(this)->find(k); }
    bool has(const Str &k) const { return at.count(k); }
    void set(const Str &k, Json v) { auto [i, fresh] = at.try_emplace(k, next, Json()); i->second.second = std::move(v); if (fresh) order[next++] = k; }
    void remove(const Str &k) { auto i = at.find(k); if (i != at.end()) { order.erase(i->second.first); at.erase(i); } }
    Strs keys() const { Strs out; for (auto &[n, k] : order) out.push_back(k); return out; }
    size_t size() const { return at.size(); }
private:
    std::map<Str, std::pair<int64_t, Json>> at;
    std::map<int64_t, Str> order;
    int64_t next = 0;
};
using Albums = Vec<std::pair<Str, Strs>>;

struct Source { Str kind = "all", name; bool operator==(const Source &) const = default; bool operator<(const Source &o) const { return std::tie(kind, name) < std::tie(o.kind, o.name); } };      // all, favourites, unsorted, last, album, device
struct Copied { File from; int64_t size; Str hash; };
struct Report { Strs added, present; int duplicates = 0; Failures failed; Vec<Copied> verified; bool cancelled = false; };      // verified: the sources whose bytes are known to be safely in the library
using Progress = std::function<void(int n, int total, const Str &name)>;

struct Library {
    explicit Library(const Str &root = "");
    Str root, originals, index, incoming, damaged;
    std::recursive_mutex lock;                              // held for whatever is read or changed below while a thread may be at work
    Photos photos;
    Albums albums;
    Strs last_import;
    bool dirty = false, readonly = false;

    void save();                                            // throws Trouble
    Str path(const Str &key) const { return path_join(root, key); }
    Json photo(const Str &key);                             // a copy of what is known of it, or nothing
    bool empty() { std::lock_guard l(lock); return !photos.size(); }
    Strs album_names();
    void scan(const Stopped &stop = nullptr);               // drops what has gone from the disk, and picks up what someone put in by hand
    Report import_files(const Vec<File> &files, const std::optional<Str> &album = {}, const Stopped &stop = nullptr, const Progress &progress = nullptr);
    std::pair<int, Failures> delete_sources(const Vec<Copied> &verified, const Stopped &stop = nullptr);     // from a camera, once their copies are verified
    std::set<std::pair<Str, int64_t>> known();              // (name, size) of everything imported, to mark what a camera has that is here already
    Strs select(const Source &source = {}, const Str &sort = "taken", const Str &search = "");
    void set_favourite(const Strs &keys, bool on);
    void rotate(const Strs &keys, int degrees);             // clockwise, remembered in the index; the file is not touched
    Failures trash(const Strs &keys, const std::function<void(const Str &)> &trasher = nullptr);
    Failures export_to(const Strs &keys, const Str &folder);
    Str new_album(const Str &name = "Untitled Album");
    Str rename_album(const Str &old, const Str &name);
    void delete_album(const Str &name);
    void add_to_album(const Str &name, const Strs &keys);
    void remove_from_album(const Str &name, const Strs &keys);
private:
    void load();
    void try_save();
    Strs *album(const Str &name);
    Str key_of(const Str &p) const { return rel_path(p, root); }
    Json record(const Str &path, const Str &digest, const Json &added, const Str &original = "");
    std::tuple<Str, bool, int64_t> import_one(const File &src, std::map<Str, Str> &hashes, double now, const Stopped &stop);
    std::map<Str, Str> by_hash();
};

extern std::function<int64_t(const Str &)> size_hook;       // for the tests: what a copy's size is said to be
}
