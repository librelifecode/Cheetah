/* Icon themes fetched from GitHub.  As cheetah/iconthemes.py, which the session uses on the same files.
 *
 * A theme comes from a stranger, so it is treated that way. It is fetched over HTTPS from
 * GitHub only, nothing in it is run, and only its PNG and SVG pictures are kept, within
 * limits of size and number. Links may only lead to other pictures of the same theme, and
 * index.theme is written anew from the few values that are needed.
 *
 * A repository goes into ~/.local/share/cheetah/icon-themes/OWNER.NAME, and each theme found
 * in it gets a link in ~/.local/share/icons, where every program looks. The link's name
 * starts with "github.", so it can never stand in for a theme of the system.
 *
 * What works on themes that are here is in iconthemes.cc.  Fetching and unpacking is in iconfetch.cc,
 * which needs libsoup-3.0 and zlib, so that only the programs that fetch are linked with those. */
#pragma once
#include "base.h"

namespace iconthemes {
/* ---- iconthemes.cc ---- */
struct Folder {                                     // of an index.theme, with its values in the order they are written
    Str dir;
    Vec<std::pair<Str, Str>> v;
    Str text(View key) const;
    int64_t number(View key, int64_t otherwise = 0) const;
    void set(View key, const Str &value);
};
struct Index { Str name; Vec<Folder> dirs; Strs inherits; };
using Names = std::map<Str, Strs>;                  // {name: the other names of the same drawing}
using Drawings = std::map<Str, std::pair<Str, int64_t>>;        // {name: its largest picture and how large that is}

std::pair<Str, Str> homes();                        // where the stores are, and the links
Strs installed(const Str &store);                   // the ids of the themes a store holds
Str store_of(const Str &ident);                     // "" if it did not come from GitHub
void remove(const Str &ident);                      // and the others that came with it
void refresh();                                     // give the themes fetched earlier the names a newer Cheetah uses
void browser();                                     // sets of Mac icons get a compass for the default web browser

bool safe(View part);                               // whether this may be the name of a file or folder
std::optional<Index> read_index(const Str &path);
void unlink_store(const Str &store);
void walk(const Str &top, const std::function<void(const Str &folder, Strs &dirs, const Strs &files)> &fn, bool from_below = false);       // os.walk()
void wipe(const Str &folder);                       // shutil.rmtree() that does not mind: a link stays
int64_t width(const Str &png);
Drawings drawings(const Str &top, const Vec<Folder> &dirs);
Names own_names();                                  // what Cheetah draws itself
Str stamp(const Names &own);                        // changes whenever Cheetah asks for other names than before
bool add_names(const Str &top, const Drawings &big, const Names &own, const std::map<Str, Str> &lost);
Vec<Folder> layout(const Str &ident, const Str &title, Vec<Folder> dirs, bool named);
void write_index(const Str &top, const Str &title, const Vec<Folder> &dirs, const Strs &inherits, const Str &names);

/* ---- iconfetch.cc ---- */
struct Sentence : std::runtime_error { using std::runtime_error::runtime_error; };      // something to tell the user (Trouble in Python)
struct Cancelled : std::exception {};
using Stopped = std::function<bool()>;
using Progress = std::function<void(int64_t)>;      // bytes so far; -1 once it is all here

struct Address { Str owner, name; std::optional<Str> ref; Str folder; };
Address parse(const Str &address);                  // throws Sentence
Str store_name(const Str &owner, const Str &name);
void check_host(const Str &url);                    // throws Sentence
std::optional<std::pair<Str, Str>> picture(Str data);       // (".png" or ".svg", the picture)
void download(const Str &url, int out, const Progress &progress, const Stopped &stopped, const std::function<void(const Str &)> &check);
void unpack(const Str &archive, const Str &root, const Stopped &stopped = nullptr);
Str install(const Str &address, const Progress &progress = nullptr, const Stopped &stopped = nullptr);     // the id of the theme to use; throws Sentence, Cancelled

/* install() in the background. told(text) says how far it is, and done(id, trouble) ends it, both
 * on the main loop; after stop(), done gets neither. */
struct Fetch : Obj {
    std::function<void(Str)> told;
    std::function<void(Str, Str)> done;
    std::atomic<bool> stopped{false};
    int64_t shown = 0;
    static Keep<Fetch> start(const Str &address, std::function<void(Str)> told, std::function<void(Str, Str)> done);
    void stop() { stopped = true; }
private:
    void progress(int64_t n);
    void work(const Str &address);
};

/* ---- what the tests replace ---- */
extern int64_t MAX_DOWNLOAD, MAX_UNPACKED, MAX_ENTRIES;
extern const int64_t MAX_PICTURE;
extern Vec<std::pair<Str, Str>> ALIASES;
extern std::optional<std::pair<Str, Str>> homes_hook;
extern std::function<Names()> own_names_hook;
extern std::function<Strs()> browser_icon_hook;     // the names of the default web browser's icon
extern std::function<Str(const Str &, const Progress &, const Stopped &)> install_hook;
extern std::function<void(int)> fetch_hook;         // writes an archive to the file instead of downloading one
}
