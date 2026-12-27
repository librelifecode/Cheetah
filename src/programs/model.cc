/* Items and folders: see model.h. */
#include "model.h"
#include "appdb.h"

#include <cerrno>
#include <ctime>
#include <gio/gdesktopappinfo.h>

namespace model {
const char *const ATTRS = "standard::*,time::modified,time::access,time::created,access::*,unix::mode,unix::uid,unix::gid,unix::is-mountpoint,"
                          "owner::*,id::filesystem,thumbnail::path,trash::*,metadata::*";
static const int BATCH = 400;

bool made_up(View s) { return s == "computer" || s == "applications" || s == "favorites"; }
Ref<GIcon> named_icon(const char *name) { return own(g_themed_icon_new(name)); }

/* ---- names as people sort them ---- */
Natural::Natural(View name)
{
    Str s = fold(name);
    for (const char *p = s.c_str(), *end = p + s.size(); p < end;) {
        gunichar c = g_utf8_get_char_validated(p, end - p);
        bool bad = c >= (gunichar)-2, digit = !bad && g_unichar_isdigit(c);
        const char *next = bad ? p + 1 : g_utf8_next_char(p);
        if (parts.empty() || parts.back().number != digit) parts.push_back({ digit, "" });
        if (!digit) parts.back().s.append(p, next);
        else if (int d = g_unichar_digit_value(c); d || !parts.back().s.empty()) parts.back().s += (char)('0' + d);
        p = next;
    }
}

int Natural::compare(const Natural &o) const
{
    for (size_t i = 0; i < parts.size() && i < o.parts.size(); i++) {
        auto &a = parts[i], &b = o.parts[i];
        if (a.number != b.number) return a.number ? -1 : 1;             // a number before any other character
        if (a.number && a.s.size() != b.s.size()) return a.s.size() < b.s.size() ? -1 : 1;
        if (int c = a.s.compare(b.s)) return c < 0 ? -1 : 1;
    }
    return parts.size() < o.parts.size() ? -1 : parts.size() > o.parts.size();
}

/* ---- places ---- */
File file_for(const Str &where)
{
    static const Re uri("^[a-zA-Z][\\w+.-]*:");
    if (uri.match(where) && !::exists(where)) return own(g_file_new_for_uri(where.c_str()));
    return own(g_file_new_for_path(abs_path(expand_home(where)).c_str()));
}

Str scheme(View uri) { return partition(uri, ":").a; }

Str disk_name()
{
    Str text;
    try { text = read_file("/etc/os-release"); } catch (const Trouble &) { return "System HD"; }
    Str id = "linux";
    for (auto &l : split(text, "\n")) { Parts p = partition(rstrip(l), "="); if (p.a == "ID" && !p.sep.empty()) id = p.b; }
    id = strip(id, "\"");
    bool in = false;
    for (char &c : id) { c = in ? g_ascii_tolower(c) : g_ascii_toupper(c); in = g_ascii_isalpha(c); }           // title()
    return id + " HD";
}

/* ---- items ---- */
Item::Item(const Str &u, const Str &n, GIcon *i, const ItemLook &o) : name(n), info(o.info), file(o.file ? File(o.file) : own(g_file_new_for_uri(u.c_str()))), app(o.app), volume(o.volume), mount(o.mount), sort_name(n), kind_(o.kind)
{
    uri = u; icon = i;
    path = take(g_file_get_path(file));
    GFileType t = info ? g_file_info_get_file_type(info) : G_FILE_TYPE_UNKNOWN;
    link = info && g_file_info_get_is_symlink(info);
    is_dir = volume || mount || t == G_FILE_TYPE_DIRECTORY || t == G_FILE_TYPE_MOUNTABLE || (t == G_FILE_TYPE_SHORTCUT && !app);
    if (!kind_.empty() && !info) is_dir = !app;
    hidden = info && (g_file_info_get_is_hidden(info) || g_file_info_get_is_backup(info));
    const char *c = info ? g_file_info_get_content_type(info) : nullptr;
    ctype = c ? c : "";
    size = info && !is_dir ? g_file_info_get_size(info) : -1;
    mtime = info ? (int64_t)g_file_info_get_attribute_uint64(info, "time::modified") : 0;
}

One Item::from_info(GFile *file, GFileInfo *info)
{
    const char *n = g_file_info_get_display_name(info);
    Str name = n ? n : "", path = take(g_file_get_path(file));
    Ref<GIcon> icon(g_file_info_get_icon(info));
    Ref<GAppInfo> app;
    if (name.ends_with(".desktop") && !path.empty() && !g_file_info_get_is_symlink(info) && g_file_info_get_size(info) < 1 << 20) {
        if (auto *a = g_desktop_app_info_new_from_filename(path.c_str())) app = own(G_APP_INFO(a));
        if (app && trusted(path, info)) {
            if (const char *s = g_app_info_get_name(app); s && *s) name = s;
            if (GIcon *i = g_app_info_get_icon(app)) icon = i;
        } else app = nullptr;
    }
    One it(new Item(take(g_file_get_uri(file)), name, icon ? icon.p : named_icon("text-x-generic").p, { .info = info, .file = file, .app = app }));
    if (it->link) {                                                     // behave like what it points to
        if (auto t = own(g_file_query_info(file, ATTRS, FOLLOW, nullptr, nullptr))) {
            it->is_dir = g_file_info_get_file_type(t) == G_FILE_TYPE_DIRECTORY;
            if (const char *c = g_file_info_get_content_type(t); c && *c) it->ctype = c;
            if (GIcon *i = g_file_info_get_icon(t)) it->icon = i;
            it->size = it->is_dir ? -1 : g_file_info_get_size(t);
        } else it->broken = true;
    }
    if (path == home()) it->icon = named_icon("user-home");
    return it;
}

Str Item::target() const
{
    if (const char *t = info ? g_file_info_get_attribute_string(info, "standard::target-uri") : nullptr; t && *t) return t;
    if (mount) return take(g_file_get_uri(own(g_mount_get_default_location(mount))));
    return uri;
}

bool Item::flag(const char *a) const { return info && g_file_info_get_attribute_boolean(info, a); }
bool Item::real() const { return info && !made_up(scheme(uri)); }
bool Item::writable() const { return flag("access::can-write"); }
bool Item::renamable() const { return real() && flag("access::can-rename") && !mount && !app && scheme(uri) != "trash"; }
Str Item::fs() const { const char *f = info ? g_file_info_get_attribute_string(info, "id::filesystem") : nullptr; return f ? f : ""; }
Str Item::edit_name() const { const char *n = info ? g_file_info_get_edit_name(info) : nullptr; return n ? n : name; }
Str Item::date_text() const { return mtime ? model::date_text(mtime) : "--"; }

Str Item::kind() const
{
    if (!kind_.empty()) return kind_;
    if (app) return "Application";
    if (mount || volume) return "Volume";
    if (link) return "Alias";
    if (is_dir) return "Folder";
    return ctype.empty() || ctype == "application/octet-stream" ? "Document" : take(g_content_type_get_description(ctype.c_str()));
}

Str Item::emblem()
{
    if (link) return "alias";
    if (info && real() && g_file_info_has_attribute(info, "access::can-read") && !flag("access::can-read")) return "locked";
    return "";
}

/* Only show a launcher under its own name if it is installed or was marked executable. */
bool trusted(const Str &path, GFileInfo *info)
{
    if (g_file_info_get_attribute_uint32(info, "unix::mode") & 0111) return true;
    if (path.starts_with(path_join(user_data(), "applications") + "/")) return true;
    for (auto *d = g_get_system_data_dirs(); *d; d++) if (path.starts_with(path_join(*d, "applications") + "/")) return true;
    return false;
}

Str date_text(uint64_t when)
{
    double clock = ::now();
    time_t t = (time_t)when, n = (time_t)clock, before = (time_t)(clock - 86400);
    struct tm lt = {}, today, yesterday;
    localtime_r(&t, &lt); localtime_r(&n, &today); localtime_r(&before, &yesterday);
    auto same = [&](const struct tm &o) { return lt.tm_year == o.tm_year && lt.tm_mon == o.tm_mon && lt.tm_mday == o.tm_mday; };
    Str hm = strftime_text(conf.flag("menubar", "clock_24h") ? "%H:%M" : "%-I:%M %p", lt);
    if (same(today)) return "Today, " + hm;
    if (clock - 2 * 86400 < (double)when && (double)when < clock && same(yesterday)) return "Yesterday, " + hm;
    return strftime_text("%a, %b %-d, %Y, ", lt) + hm;
}

List ordered(List items, const Str &by, bool reverse, int folders_first)
{
    struct Key { One i; Str kind; };
    Vec<Key> v;
    for (auto &i : items) v.push_back({ i, by == "kind" ? fold(i->kind()) : "" });
    auto less = [&](const Key &a, const Key &b) {
        if (by == "date" && a.i->mtime != b.i->mtime) return a.i->mtime > b.i->mtime;
        if (by == "size" && a.i->size != b.i->size) return a.i->size > b.i->size;
        if (by == "kind" && a.kind != b.kind) return a.kind < b.kind;
        return a.i->sort_name < b.i->sort_name;
    };
    std::stable_sort(v.begin(), v.end(), [&](const Key &a, const Key &b) { return reverse ? less(b, a) : less(a, b); });
    if (folders_first < 0 ? conf.flag("finder", "folders_first") : folders_first) std::stable_partition(v.begin(), v.end(), [](const Key &k) { return k.i->is_dir; });
    List out;
    for (auto &k : v) out.push_back(k.i);
    return out;
}

Sorting sorting() { return { conf.text("finder", "sort"), conf.flag("finder", "sort_reversed") }; }

Strs files_in(const Str &folder, const std::function<bool(const Str &)> &wanted)
{
    auto top = own(g_file_new_for_path(folder.c_str()));
    Err e;
    auto en = own(g_file_enumerate_children(top, "standard::*,time::modified", NOFOLLOW, nullptr, &e));
    e.raise();
    List items;
    for (;;) {
        auto i = own(g_file_enumerator_next_file(en, nullptr, &e));
        e.raise();
        if (!i) break;
        Str name = g_file_info_get_name(i);
        if (!wanted(name)) continue;
        One it = Item::from_info(own(g_file_enumerator_get_child(en, i)), i);
        if (!it->is_dir) { it->path = path_join(folder, name); items.push_back(it); }
    }
    g_file_enumerator_close(en, nullptr, nullptr);
    Strs out;
    for (auto &i : ordered(items, sorting(), 0)) out.push_back(i->path);
    return out;
}

/* ---- favourites are the GTK bookmarks ---- */
static Str bookmark_file() { return path_join(user_config(), "gtk-3.0", "bookmarks"); }
static std::optional<Str> plain_name(const Str &uri)                    // the last part of an address, if it can be read
{
    char *s = g_uri_unescape_string(rpartition(rstrip(uri, "/"), "/").b.c_str(), nullptr);
    if (!s) return {};
    return take(s);
}

Bookmarks bookmarks()
{
    Str text;
    try { text = read_file(bookmark_file()); } catch (const Trouble &) { return {}; }
    Bookmarks out;
    for (auto &l : split(swap_all(swap_all(text, "\r\n", "\n"), "\r", "\n"), "\n")) {
        if (strip(l).empty()) continue;
        Parts p = partition(l, " ");
        Str plain = plain_name(p.a).value_or("");
        out.emplace_back(p.a, !p.sep.empty() ? p.b : plain.empty() ? p.a : plain);
    }
    return out;
}

void save_bookmarks(const Bookmarks &rows)
{
    make_dirs(dir_name(bookmark_file()));
    Str text;
    for (auto &[uri, name] : rows) text += uri + (plain_name(uri) == name ? "" : " " + name) + "\n";
    replace_file(bookmark_file(), text);
}

void add_bookmarks(const Strs &uris)
{
    Bookmarks rows = bookmarks();
    size_t before = rows.size();
    for (auto &u : uris) {
        bool have = false;
        for (size_t i = 0; i < before; i++) have |= rows[i].first == u;
        if (have) continue;
        Str base = take(g_file_get_basename(file_for(u)));
        rows.emplace_back(u, base.empty() ? u : base);
    }
    save_bookmarks(rows);
}

void remove_bookmarks(const Strs &uris) { auto rows = bookmarks(); std::erase_if(rows, [&](auto &r) { return ::has(uris, r.first); }); save_bookmarks(rows); }

/* ---- disks ---- */
List volumes()
{
    auto mon = own(g_volume_monitor_get());
    auto root = own(g_file_new_for_path("/"));
    auto info = own(g_file_query_info(root, ATTRS, FOLLOW, nullptr, nullptr));
    List out{ new Item("file:///", disk_name(), named_icon("drive-harddisk-system"), { .info = info, .file = root, .kind = "Volume" }) };
    out[0]->is_dir = true;
    std::set<Str> seen;
    GList *mounts = g_volume_monitor_get_mounts(mon), *all = g_volume_monitor_get_volumes(mon);
    for (GList *l = mounts; l; l = l->next) {
        auto *m = G_MOUNT(l->data);
        auto r = own(g_mount_get_root(m));
        Str uri = take(g_file_get_uri(r));
        if (g_mount_is_shadowed(m) || seen.contains(uri) || take(g_file_get_path(r)) == "/") continue;
        seen.insert(uri);
        auto v = own(g_mount_get_volume(m));
        out.push_back(new Item(uri, take(g_mount_get_name(m)), own(g_mount_get_icon(m)), { .file = r, .volume = v, .mount = m, .kind = "Volume" }));
    }
    for (GList *l = all; l; l = l->next) {
        auto *v = G_VOLUME(l->data);
        if (own(g_volume_get_mount(v)) || !g_volume_can_mount(v)) continue;
        Str id = take(g_volume_get_uuid(v));
        if (id.empty()) id = take(g_volume_get_identifier(v, G_VOLUME_IDENTIFIER_KIND_UNIX_DEVICE));
        if (id.empty()) id = take(g_volume_get_name(v));
        out.push_back(new Item("volume:" + id, take(g_volume_get_name(v)), own(g_volume_get_icon(v)), { .file = own(g_file_new_for_uri("computer:///")), .volume = v, .kind = "Volume" }));
    }
    g_list_free_full(mounts, g_object_unref); g_list_free_full(all, g_object_unref);
    return out;
}

/* ---- applications ---- */
List applications(const Str &sub)
{
    List out, tools;
    for (auto &a : appdb::db().visible()) (::has(appdb::UTILITIES, appdb::id_of(a)) || appdb::category(a) == "Utilities" ? tools : out).push_back(app_item(a));
    if (!sub.empty()) return tools;
    if (!tools.empty()) out.push_back(new Item("applications:///Utilities", "Utilities", named_icon("folder-utilities"), { .kind = "Folder" }));
    return out;
}

One app_item(GAppInfo *a)
{
    const char *p = G_IS_DESKTOP_APP_INFO(a) ? g_desktop_app_info_get_filename(G_DESKTOP_APP_INFO(a)) : nullptr;
    File f = p && *p ? own(g_file_new_for_path(p)) : File();
    GIcon *i = g_app_info_get_icon(a);
    return new Item(f ? take(g_file_get_uri(f)) : "applications:///" + appdb::id_of(a), g_app_info_get_name(a), i ? i : named_icon("application-x-executable").p, { .file = f, .app = a, .kind = "Application" });
}

static const std::pair<const char *, const char *> TITLES[] = { { "computer:///", "Computer" }, { "applications:///", "Applications" }, { "favorites:///", "Favorites" }, { "trash:///", "Trash" }, { "network:///", "Network" }, { "file:///", nullptr }, { "recent:///", "Recent Items" } };

Str title_of(const Str &uri)
{
    if (uri == "file:///") return disk_name();
    for (auto &t : TITLES) if (uri == t.first) return t.second;
    File f = file_for(uri);
    Str s = scheme(uri);
    if (!made_up(s) && s != "file") if (auto i = own(g_file_query_info(f, "standard::display-name", FOLLOW, nullptr, nullptr))) return g_file_info_get_display_name(i);
    Str b = take(g_file_get_basename(f));
    return take(g_filename_display_name((b.empty() ? uri : b).c_str()));
}

Ref<GIcon> icon_of(const Str &uri)
{
    static const std::pair<const char *, const char *> names[] = { { "computer:///", "computer" }, { "applications:///", "folder-applications" }, { "favorites:///", "folder-favorites" }, { "trash:///", "user-trash" }, { "network:///", "network-workgroup" }, { "file:///", "drive-harddisk-system" } };
    for (auto &n : names) if (uri == n.first) return named_icon(n.second);
    if (made_up(scheme(uri))) return named_icon("folder");
    auto i = own(g_file_query_info(file_for(uri), "standard::icon", FOLLOW, nullptr, nullptr));
    return i ? Ref<GIcon>(g_file_info_get_icon(i)) : named_icon("folder");
}

Str parent_of(const Str &uri)
{
    if (uri == "computer:///") return "";
    for (auto &t : TITLES) if (uri == t.first) return "computer:///";
    if (scheme(uri) == "applications") return "applications:///";
    auto p = own(g_file_get_parent(file_for(uri)));
    return p ? take(g_file_get_uri(p)) : "computer:///";
}

/* ---- items by their address ---- */
void Items::set(const One &i)
{
    if (auto x = at.find(i->uri); x != at.end()) { *x->second = i; return; }
    row.push_back(i); at[i->uri] = std::prev(row.end());
}
void Items::pop(const Str &uri) { if (auto x = at.find(uri); x != at.end()) { row.erase(x->second); at.erase(x); } }
Item *Items::get(const Str &uri) const { auto x = at.find(uri); return x == at.end() ? nullptr : x->second->p; }

/* ---- folders ---- */
struct Folder::Reading {
    Keep<Folder> f;
    Ref<GCancellable> cancel;                                           // of this time: reload() makes another
    Ref<GFileEnumerator> en;
    Items fresh;
};

Folder::Folder(const Str &u, Changed c, Failed f) : uri(u), file(file_for(u)), changed(std::move(c)), failed(std::move(f)), cancel(own(g_cancellable_new()))
{
    hold();                                                             // until close()
    load();
}

void Folder::load()
{
    Str s = scheme(uri);
    if (s == "computer") {
        if (hooks.empty()) {
            auto mon = own(g_volume_monitor_get());
            for (auto *n : { "mount-added", "mount-removed", "mount-changed", "volume-added", "volume-removed", "volume-changed" }) hooks.emplace_back(g_object_ref(mon.p), on(mon.p, n, [this] { later(); }));
        }
        List l = volumes();
        if (g_strv_contains(g_vfs_get_supported_uri_schemes(g_vfs_get_default()), "network")) l.push_back(new Item("network:///", "Network", named_icon("network-workgroup"), { .kind = "Network" }));
        fill(l);
    } else if (s == "applications") {
        if (!listener) listener = appdb::db().listen([this] { later(); });
        fill(applications(partition(uri, "///").b));
    } else if (s == "favorites") {
        if (!monitor) {
            monitor = own(g_file_monitor_file(own(g_file_new_for_path(bookmark_file().c_str())), G_FILE_MONITOR_NONE, nullptr, nullptr));
            if (monitor) on(monitor.p, "changed", [this] { later(); });
        }
        List out;
        for (auto &[u, name] : bookmarks()) {
            auto f = own(g_file_new_for_uri(u.c_str()));
            out.push_back(new Item(u, name, g_file_is_native(f) ? icon_of(u) : named_icon("folder-remote"), { .file = f, .kind = "Folder" }));
        }
        fill(out);
    } else start();
}

void Folder::fill(const List &l)
{
    items = Items();
    for (auto &i : l) items.set(i);
    loading = false;
    idle([me = Keep<Folder>(this)] { me->tell(); });
}

void Folder::later()
{
    if (closed || timer) return;
    timer = after(200, [this] { timer = 0; if (!closed) load(); });
}

void Folder::tell() { if (!closed) changed(this); }

void Folder::reload()
{
    g_cancellable_cancel(cancel); cancel = own(g_cancellable_new());
    loading = true; error.reset();
    load();
}

/* --- real folders */
void Folder::start()
{
    if (!monitor) {
        monitor = own(g_file_monitor_directory(file, G_FILE_MONITOR_WATCH_MOVES, nullptr, nullptr));
        if (monitor) {
            g_file_monitor_set_rate_limit(monitor, 250);
            on(monitor.p, "changed", [this](GFileMonitor *, GFile *f, GFile *other, int kind) { event(f, other, kind); });
        }
    }
    auto *r = new Reading{ this, cancel, {}, {} };
    g_file_enumerate_children_async(file, ATTRS, scheme(uri) == "file" ? NOFOLLOW : FOLLOW, G_PRIORITY_DEFAULT, cancel, [](GObject *o, GAsyncResult *res, gpointer data) {
        auto *r = (Reading *)data;
        Err e;
        r->en = own(g_file_enumerate_children_finish(G_FILE(o), res, &e));
        if (!r->en) { r->f->fail(Trouble(e.text(), e.e->code, e.e->domain)); delete r; return; }
        r->f->more(r);
    }, r);
}

void Folder::more(Reading *r)
{
    g_file_enumerator_next_files_async(r->en, BATCH, G_PRIORITY_DEFAULT, r->cancel, [](GObject *o, GAsyncResult *res, gpointer data) {
        auto *r = (Reading *)data;
        Folder *me = r->f;
        auto *en = G_FILE_ENUMERATOR(o);
        Err e;
        GList *infos = g_file_enumerator_next_files_finish(en, res, &e);
        if (e) { me->fail(Trouble(e.text(), e.e->code, e.e->domain)); delete r; return; }
        for (GList *l = infos; l; l = l->next) { auto *i = G_FILE_INFO(l->data); r->fresh.set(me->keep(Item::from_info(own(g_file_enumerator_get_child(en, i)), i))); }
        bool any = infos;
        g_list_free_full(infos, g_object_unref);
        try {
            if (any) {
                if (r->fresh.size() == BATCH) { me->items = r->fresh; me->tell(); }          // show something soon
                me->more(r);
                return;
            }
            g_file_enumerator_close_async(en, G_PRIORITY_LOW, nullptr, nullptr, nullptr);
            me->items = std::move(r->fresh); me->loading = false;
            me->space();
            me->tell();
        } catch (const std::exception &x) { complain("in a folder", x.what()); }
        delete r;
    }, r);
}

void Folder::fail(const Trouble &e)
{
    if ((e.domain == G_IO_ERROR && e.code == G_IO_ERROR_CANCELLED) || closed) return;
    items = Items(); loading = false; error = e;
    if (failed) failed(this, e);
    tell();
}

/* Reuse the drawing data of an unchanged file. */
One Folder::keep(One fresh)
{
    Item *old = items.get(fresh->uri);
    if (old && old->mtime == fresh->mtime && old->size == fresh->size && old->name == fresh->name) fresh->cache = old->cache;
    return fresh;
}

void Folder::space()
{
    hold();
    g_file_query_filesystem_info_async(file, "filesystem::free", G_PRIORITY_LOW, cancel, [](GObject *o, GAsyncResult *res, gpointer data) {
        auto *me = (Folder *)data;
        auto i = own(g_file_query_filesystem_info_finish(G_FILE(o), res, nullptr));
        if (i && g_file_info_has_attribute(i, "filesystem::free")) {
            me->free = g_file_info_get_attribute_uint64(i, "filesystem::free");
            try { me->tell(); } catch (const std::exception &x) { complain("in a folder", x.what()); }
        }
        me->drop();
    }, this);
}

void Folder::event(GFile *f, GFile *other, int kind)
{
    if (kind == G_FILE_MONITOR_EVENT_ATTRIBUTE_CHANGED && g_file_equal(f, file)) return;
    if ((kind == G_FILE_MONITOR_EVENT_DELETED || kind == G_FILE_MONITOR_EVENT_UNMOUNTED) && g_file_equal(f, file)) { vanished(); return; }
    for (GFile *x : { f, other }) if (x) {
        Str u = take(g_file_get_uri(x));
        auto i = std::find_if(dirty.begin(), dirty.end(), [&](auto &d) { return d.first == u; });
        if (i != dirty.end()) i->second = x; else dirty.emplace_back(u, x);
    }
    if (!timer) timer = after(120, [this] { update(); });
}

void Folder::vanished()
{
    error = Trouble("The folder is no longer there.", G_IO_ERROR_NOT_FOUND, G_IO_ERROR);
    items = Items();
    if (failed) failed(this, *error);
}

void Folder::update()
{
    timer = 0;
    auto now = std::move(dirty);
    dirty.clear();
    if (closed) return;
    if (now.size() > 60 || scheme(uri) != "file") { start(); return; }
    for (auto &[u, f] : now) {
        if (!g_file_has_parent(f, file)) { items.pop(u); continue; }
        auto i = own(g_file_query_info(f, ATTRS, NOFOLLOW, nullptr, nullptr));
        if (i) items.set(keep(Item::from_info(f, i))); else items.pop(u);
    }
    space();
    tell();
}

void Folder::close()
{
    if (closed) return;
    closed = true;
    g_cancellable_cancel(cancel);
    if (monitor) g_file_monitor_cancel(monitor);
    stop(timer);
    for (auto &h : hooks) { g_signal_handler_disconnect(h.first, h.second); g_object_unref(h.first); }
    hooks.clear();
    if (listener) { appdb::db().unlisten(listener); listener = 0; }
    idle([this] { drop(); });                                           // whoever closes it may be called by it
}

List Folder::shown(int hidden) const
{
    bool all = hidden < 0 ? conf.flag("finder", "show_hidden") : hidden;
    List out;
    for (auto &i : items) if (all || !i->hidden) out.push_back(i);
    return out;
}
}
