/* What the Finder shows: items, and folders that watch themselves.  The same as cheetah/finder/model.py.
 *
 * Besides real folders there are three made-up places: computer:/// (disks),
 * applications:/// and favorites:/// (the bookmarks every GTK file dialog shares). */
#pragma once
#include "images.h"

#include <list>
#include <unordered_map>

using File = Ref<GFile>;

namespace model {
extern const char *const ATTRS;
inline constexpr GFileQueryInfoFlags NOFOLLOW = G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, FOLLOW = G_FILE_QUERY_INFO_NONE;
bool made_up(View scheme);                                  // one of the three places that are no folders: in VIRTUAL

/* A name as people sort it: its numbers count by their value. */
struct Natural {
    struct Part { bool number; Str s; };                    // the digits of a number without leading noughts
    Vec<Part> parts;
    Natural() = default;
    explicit Natural(View name);
    int compare(const Natural &o) const;
    bool operator<(const Natural &o) const { return compare(o) < 0; }
};

/* The rest of an item is an images::Thing: uri, path ("" for Python's None), ctype, is_dir, broken (an alias whose original
 * is gone), size (below 0 for folders and what is not known), mtime, icon, and the drawing data kept by the views. */
struct ItemLook { GFileInfo *info = nullptr; GFile *file = nullptr; GAppInfo *app = nullptr; GVolume *volume = nullptr; GMount *mount = nullptr; Str kind; };
struct Item : images::Thing {
    Str name;
    Ref<GFileInfo> info;
    File file;
    Ref<GAppInfo> app;
    Ref<GVolume> volume;
    Ref<GMount> mount;
    bool link = false, hidden = false;
    Natural sort_name;
    Item(const Str &uri, const Str &name, GIcon *icon, const ItemLook &o = {});
    static Keep<Item> from_info(GFile *file, GFileInfo *info);
    Str target() const;                                     // where opening this folder leads
    bool real() const;
    bool writable() const;
    bool renamable() const;
    Str fs() const;                                         // "" for None
    Str kind() const;
    Str emblem() override;                                  // "alias", "locked" or ""
    Str size_text() const { return size < 0 ? "--" : human_size((double)size); }
    Str date_text() const;
    Str edit_name() const;                                  // info.get_edit_name(), or the name if there is no info
    bool flag(const char *attribute) const;                 // get_attribute_boolean, false without info
private:
    Str kind_;
};
using One = Keep<Item>;
using List = Vec<One>;

File file_for(const Str &where);                            // a path, with ~ if need be, or a URI
Str scheme(View uri);
Str disk_name();                                            // what the system disk is called, after the installed system
bool trusted(const Str &path, GFileInfo *info);
Str date_text(uint64_t t);
struct Sorting { Str by = "name"; bool reversed = false; };
List ordered(List items, const Str &by = "name", bool reverse = false, int folders_first = -1);        // -1: as the settings say
inline List ordered(List items, const Sorting &s, int folders_first = -1) { return ordered(std::move(items), s.by, s.reversed, folders_first); }
Sorting sorting();                                          // how the Finder sorts; each window writes this down when it is changed
Strs files_in(const Str &folder, const std::function<bool(const Str &)> &wanted);      // paths, in the order of the Finder; throws Trouble

/* --- favourites are the GTK bookmarks */
using Bookmarks = Vec<std::pair<Str, Str>>;                 // URI, name
Bookmarks bookmarks();
void save_bookmarks(const Bookmarks &rows);
void add_bookmarks(const Strs &uris);
void remove_bookmarks(const Strs &uris);

List volumes();                                             // every disk worth showing: the system disk, then what is mounted or could be
List applications(const Str &sub = "");
One app_item(GAppInfo *a);

Str title_of(const Str &uri);
Ref<GIcon> icon_of(const Str &uri);                         // may be NULL
Str parent_of(const Str &uri);                              // "" for None
Ref<GIcon> named_icon(const char *name);                    // Gio.ThemedIcon.new

/* Items by URI, in the order they came. */
struct Items {
    using Row = std::list<One>;
    void set(const One &i);                                 // one that is there keeps its place
    void pop(const Str &uri);
    Item *get(const Str &uri) const;
    Row::const_iterator begin() const { return row.begin(); }
    Row::const_iterator end() const { return row.end(); }
    size_t size() const { return row.size(); }
    bool empty() const { return row.empty(); }
    Items() = default;
    Items(const Items &o) { *this = o; }
    Items &operator=(const Items &o) { if (this != &o) { row.clear(); at.clear(); for (auto &i : o) set(i); } return *this; }
    Items(Items &&) = default;
    Items &operator=(Items &&) = default;
private:
    Row row;
    std::unordered_map<Str, Row::iterator> at;
};

/* A listing kept up to date. changed(folder) runs after every update, never from within the constructor.
 * It lives until close() and nothing is called after that; Keep<Folder> is only needed to look at it later. */
struct Folder : Obj {
    using Changed = std::function<void(Folder *)>;
    using Failed = std::function<void(Folder *, const Trouble &)>;
    Str uri;
    File file;
    Items items;
    bool loading = true, closed = false;
    std::optional<Trouble> error;
    std::optional<uint64_t> free;                           // bytes left on the disk
    Folder(const Str &uri, Changed changed, Failed failed = nullptr);
    void reload();
    void later();                                           // load again in a moment
    void close();
    List shown(int hidden = -1) const;                      // -1: as the settings say
private:
    Changed changed;
    Failed failed;
    Ref<GCancellable> cancel;
    Ref<GFileMonitor> monitor;
    Vec<std::pair<Str, File>> dirty;
    guint timer = 0;
    Vec<std::pair<gpointer, gulong>> hooks;
    int listener = 0;
    struct Reading;
    void load();
    void fill(const List &l);
    void tell();
    void start();
    void more(Reading *r);
    void fail(const Trouble &e);
    One keep(One fresh);
    void space();
    void event(GFile *f, GFile *other, int kind);
    void vanished();
    void update();
};
}
