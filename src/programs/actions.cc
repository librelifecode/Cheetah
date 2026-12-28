/* What windows and the desktop have in common: opening, renaming, the clipboard, dropping, the Trash, and the menus for them.  As cheetah/finder/actions.py. */
#include "archives.h"
#include "finder.h"
#include "pictures.h"

#include <gio/gdesktopappinfo.h>

#include <sys/stat.h>
#include <unistd.h>

namespace finder {
static std::set<Str> cut_;
using model::scheme;
static GtkClipboard *clipboard() { return gtk_clipboard_get(GDK_SELECTION_CLIPBOARD); }
static appdb::Entry default_app(const Str &type) { return type.empty() ? nullptr : own(g_app_info_get_default_for_type(type.c_str(), false)); }
static appdb::Entry textedit() { return appdb::Entry(appdb::db().get("org.cheetah.TextEdit.desktop")); }
static Str path_at(const Str &uri) { return take(g_file_get_path(model::file_for(uri))); }
static Str parent_uri(GFile *f) { auto p = own(g_file_get_parent(f)); return p ? take(g_file_get_uri(p)) : ""; }

Ref<GMenu> open_with_menu(const List &items)
{
    std::optional<Vec<appdb::Entry>> apps;
    for (auto &i : items) {
        if (!i->real() || i->app) return nullptr;
        Vec<appdb::Entry> mine;
        GList *l = g_app_info_get_recommended_for_type(i->ctype.c_str());
        if (!l) l = g_app_info_get_all_for_type(i->ctype.c_str());
        for (GList *p = l; p; p = p->next) mine.push_back(own((GAppInfo *)p->data));
        g_list_free(l);
        if (auto first = default_app(i->ctype)) { std::erase_if(mine, [&](auto &a) { return appdb::id_of(a) == appdb::id_of(first); }); mine.insert(mine.begin(), first); }
        if (!apps) apps = mine;
        else std::erase_if(*apps, [&](auto &a) { return std::none_of(mine.begin(), mine.end(), [&](auto &b) { return appdb::id_of(a) == appdb::id_of(b); }); });
    }
    auto m = own(g_menu_new()), first = own(g_menu_new()), rest = own(g_menu_new());
    for (size_t n = 0; apps && n < apps->size() && n < 14; n++) {
        auto &a = (*apps)[n];
        Str id = appdb::id_of(a);
        if (id.empty()) continue;
        auto it = own(g_menu_item_new((Str(g_app_info_get_name(a)) + (n == 0 ? " (default)" : "")).c_str(), nullptr));
        g_menu_item_set_action_and_target_value(it, "win.open-with", g_variant_new_string(id.c_str()));
        if (GIcon *icon = g_app_info_get_icon(a)) g_menu_item_set_icon(it, icon);
        g_menu_append_item(n == 0 ? first : rest, it);
    }
    for (auto &s : { first, rest }) if (g_menu_model_get_n_items(G_MENU_MODEL(s.p))) g_menu_append_section(m, nullptr, G_MENU_MODEL(s.p));
    g_menu_append_section(m, nullptr, G_MENU_MODEL(build_menu({ { "Other…", "win.open-with-other" } }).p));
    return m;
}

Finding::Finding(Finder *a, const char *title, int width, int height, bool growbox) : Window(a, title, width, height, true, growbox), finder(a)
{
    act_param("open-with", [this](Str id) { open_with(appdb::Entry(appdb::db().get(id)), uris()); });
    act_param("new-file", [this](Str t) { make_file(t); });
    act_param("convert-image", [this](Str kind) {
        Strs paths;
        for (auto &i : picture_items()) paths.push_back(i->path);
        if (!paths.empty()) ops::convert_images(paths, kind, this);
    });
    act("open", [this] { open_items(items()); }); act("open-new", [this] { open_items(items(), true); }); act("open-with-other", [this] { if (List l = items(); !l.empty()) choose_app(l); });
    act("trash", [this] { act_trash(); }); act("delete", [this] { act_delete(); }); act("put-back", [this] { ops::restore(items(), ops::Owner(dialog_parent().w)); });
    act("eject", [this] { for (auto &i : items()) eject(i, w); });
    act("duplicate", [this] {
        Strs real;
        for (auto &i : items()) if (i->real()) real.push_back(i->uri);
        if (!real.empty()) ops::copy_or_move(real, parent_uri(model::file_for(real[0])), false, this, [me = Keep<Finding>(this)](const ops::Files &f) { me->arrived(f); });
    });
    act("alias", [this] {
        List real = items();
        std::erase_if(real, [](auto &i) { return !i->real(); });
        Strs u;
        for (auto &i : real) u.push_back(i->uri);
        if (!u.empty()) ops::link(u, parent_uri(real[0]->file), ops::Owner(dialog_parent().w), [me = Keep<Finding>(this)](const ops::Files &f) { me->arrived(f); });
    });
    act("original", [this] { original(); }); act("favorite", [this] { favorite(); }); act("rename", [this] { rename(); }); act("quick-look", [this] { finder->quick_look(this); }); act("info", [this] { info(); });
    act("new-folder", [this] { new_folder(); }); act("compress", [this] { compress(); }); act("compress-options", [this] { compress_options(); });
    act("extract", [this] { Strs p = archive_paths(); if (!p.empty()) { p.insert(p.begin(), "cheetah-expander"); spawn(p); } }); act("extract-to", [this] { extract_to(); });
    act("show-contents", [this] { List l = items(); for (size_t n = 0; n < l.size() && n < 6; n++) if (!l[n]->path.empty() && ops::is_archive(l[n]->ctype)) spawn({ "cheetah-expander", "--show", l[n]->path }); });
    act("terminal", [this] { terminal(); }); act("copy-path", [this] { copy_path(); });
    act("undo", [] { ops::history.undo(); }); act("redo", [] { ops::history.redo(); });
    act("wallpaper", [this] { List l = items(); if (!l.empty() && !l[0]->path.empty() && l[0]->ctype.starts_with("image/")) conf.set("desktop", "wallpaper", l[0]->path); });
    act("paste-into", [this] { List l = items(); if (!l.empty() && l[0]->is_dir) paste_into(l[0]->target()); });
}

/* --- questions from the views */
std::set<Str> &Finding::cut_uris() { return cut_; }
bool Finding::accepts_drops() { Str s = scheme(here()); return s != "computer" && s != "applications"; }
void Finding::paint_background(cairo_t *cr, int, int) { rgb(cr, dark() ? RGB{ .118, .122, .129 } : RGB{ 1, 1, 1 }); cairo_paint(cr); }
Str Finding::fs() { return folder && !folder->items.empty() ? (*folder->items.begin())->fs() : ""; }

/* --- opening */
void Finding::open_items(const List &list, bool other_window)
{
    Keep<Finding> me(this);
    List folders, files;
    for (auto &i : list) if (!i->app) (i->is_dir ? folders : files).push_back(i);
    for (auto &i : list) if (i->app && !appdb::launch(i->app)) alert(dialog_parent(), fmt("“%s” could not be started.", i->name));
    if (folders.size() > 1 || is_desktop()) other_window = true;
    for (auto &i : folders) enter(i, other_window);
    if (gone) return;
    if (scheme(here()) == "trash" && !files.empty()) { alert(dialog_parent(), fmt("“%s” cannot be opened because it is in the Trash.", files[0]->name), "To use this item, first put it back or drag it out of the Trash."); return; }
    Vec<std::pair<appdb::Entry, Strs>> groups;
    for (auto &i : files) {
        if (i->broken) { alert(dialog_parent(), fmt("The original of “%s” cannot be found.", i->name)); continue; }
        if (i->ctype == "application/x-desktop" && !i->path.empty()) { open_launcher(i); continue; }
        if (runnable(i)) { ask_run(i); continue; }
        auto a = default_app(i->ctype);
        if (!a) { no_app(i); continue; }
        auto g = std::find_if(groups.begin(), groups.end(), [&](auto &x) { return appdb::id_of(x.first) == appdb::id_of(a); });
        if (g == groups.end()) groups.push_back({ a, { i->uri } }); else g->second.push_back(i->uri);
    }
    for (auto &[a, u] : groups) {
        if (!appdb::launch_uris(a, u)) alert(dialog_parent(), fmt("“%s” could not be started.", g_app_info_get_name(a)));
        else for (size_t n = 0; n < u.size() && n < 5; n++) gtk_recent_manager_add_item(gtk_recent_manager_get_default(), u[n].c_str());
    }
}

void Finding::open_with(GAppInfo *a, const Strs &u)
{
    if (!a) return;
    appdb::launch_uris(a, u);
    for (size_t n = 0; n < u.size() && n < 5; n++) gtk_recent_manager_add_item(gtk_recent_manager_get_default(), u[n].c_str());
}

void Finding::enter(Thing *i, bool other_window)
{
    if (i->volume && !i->mount) { mount(i, other_window); return; }
    if (i->info && g_file_info_has_attribute(i->info, "access::can-read") && !i->flag("access::can-read")) { alert(dialog_parent(), fmt("The folder “%s” could not be opened because you do not have sufficient access privileges.", i->name)); return; }
    go(i->target(), other_window);
}

/* A .desktop file that is a web link, or a program nobody has vouched for yet. */
void Finding::open_launcher(Thing *i)
{
    GKeyFile *k = g_key_file_new();
    Err e;
    static const char *G = "Desktop Entry";
    Str kind, url, cmd;
    if (g_key_file_load_from_file(k, i->path.c_str(), G_KEY_FILE_NONE, &e)) kind = take(g_key_file_get_string(k, G, "Type", nullptr));
    if (kind == "Link") {
        url = take(g_key_file_get_string(k, G, "URL", &e));
        g_key_file_free(k);
        if (!e) g_app_info_launch_default_for_uri(url.c_str(), nullptr, &e);
        if (e) alert(dialog_parent(), "The link could not be opened.", e.text());
        return;
    }
    if (kind == "Application") cmd = take(g_key_file_get_string(k, G, "Exec", nullptr));
    g_key_file_free(k);
    if (cmd.empty()) { open_with(textedit(), { i->uri }); return; }
    alert(dialog_parent(), fmt("“%s” starts a program and has not been marked as trusted.", i->name), "It runs this command:\n" + cut(cmd, 0, 300), { .buttons = { "Show Text", "Trust and Open", "Cancel" } }, [me = Keep<Finding>(this), it = One(i)](Str b) {
        if (b == "Trust and Open") {
            struct stat st;
            if (stat(it->path.c_str(), &st) || chmod(it->path.c_str(), (st.st_mode & 07777) | 0100)) return;
            if (auto a = own((GAppInfo *)g_desktop_app_info_new_from_filename(it->path.c_str()))) appdb::launch(a);
        } else if (b == "Show Text") me->open_with(textedit(), { it->uri });
    });
}

bool Finding::runnable(Thing *i)
{
    static const Strs KINDS{ "application/x-executable", "application/x-pie-executable", "application/vnd.appimage", "application/x-iso9660-appimage" };
    if (i->path.empty() || !i->info || !(g_file_info_get_attribute_uint32(i->info, "unix::mode") & 0111) || !g_content_type_can_be_executable(i->ctype.c_str())) return false;
    if (::has(KINDS, i->ctype)) return true;
    for (auto *x : { "application/x-shellscript", "text/x-", "application/x-perl", "application/x-ruby" }) if (i->ctype.starts_with(x)) return true;
    return false;
}

void Finding::ask_run(Thing *i)
{
    bool binary = !g_content_type_is_a(i->ctype.c_str(), "text/plain");
    Strs b{ "Cancel", "Run in Terminal", "Run" };
    if (!binary) b.push_back("Open");
    alert(dialog_parent(), fmt("“%s” is a program. Do you want to run it?", i->name), "Only run programs you trust.", { .buttons = b, .def = binary ? "Cancel" : "Open" }, [me = Keep<Finding>(this), i = One(i)](Str r) {
        if (r == "Run") { if (!spawn({ i->path }, dir_name(i->path))) alert(me->gone ? Parent(nullptr) : me->dialog_parent(), fmt("“%s” could not be started.", i->name)); }
        else if (r == "Run in Terminal") spawn({ "cheetah-terminal", "--cwd", dir_name(i->path), "-e", shell_quote(i->path) });
        else if (r == "Open") { auto a = default_app(i->ctype); if (!a) a = textedit(); if (a) appdb::launch_uris(a, { i->uri }); }
    });
}

void Finding::no_app(Thing *i)
{
    alert(dialog_parent(), fmt("There is no application set to open “%s”.", i->name), "Kind: " + i->kind(), { .buttons = { "Cancel", "Choose Application…" } }, [me = Keep<Finding>(this), i = One(i)](Str b) { if (b.starts_with("Choose") && !me->gone) me->choose_app({ i }); });
}

void Finding::choose_app(const List &list)
{
    Str type = list[0]->ctype;
    GtkWidget *d = mk(GTK_TYPE_APP_CHOOSER_DIALOG, { { "transient-for", dialog_parent().w }, { "modal", true }, { "content-type", type.empty() ? "application/octet-stream" : type.c_str() } });
    auto *c = GTK_APP_CHOOSER_WIDGET(gtk_app_chooser_dialog_get_widget(GTK_APP_CHOOSER_DIALOG(d)));
    gtk_app_chooser_widget_set_show_all(c, true); gtk_app_chooser_widget_set_show_fallback(c, true);
    gtk_window_set_title(GTK_WINDOW(d), "Open With");
    GtkWidget *always = mk(GTK_TYPE_CHECK_BUTTON, { { "label", "Always use it for documents of this kind" } }); gtk_widget_set_margin_start(always, 12);
    pack(gtk_dialog_get_content_area(GTK_DIALOG(d)), always, false, 6); gtk_widget_show(always);
    on(d, "response", [me = Keep<Finding>(this), list, always, type](GtkWidget *d, int r) {
        auto a = own(gtk_app_chooser_get_app_info(GTK_APP_CHOOSER(d)));
        bool keep = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(always));
        gtk_widget_destroy(d);
        if (r != GTK_RESPONSE_OK || !a) return;
        Err e;
        if (keep && !g_app_info_set_as_default_for_type(a, type.c_str(), &e)) alert(me->gone ? Parent(nullptr) : me->dialog_parent(), "The default application could not be changed.", e.text());
        Strs u;
        for (auto &i : list) u.push_back(i->uri);
        me->open_with(a, u);
    });
    gtk_widget_show(d);
}

/* --- disks */
void Finding::mount(Thing *i, bool other_window)
{
    auto op = own(gtk_mount_operation_new(w));
    struct Wait { Keep<Finding> me; One i; bool other; };
    g_volume_mount(i->volume, G_MOUNT_MOUNT_NONE, op, nullptr, [](GObject *v, GAsyncResult *r, gpointer p) {
        std::unique_ptr<Wait> x((Wait *)p);
        Err e;
        if (!g_volume_mount_finish(G_VOLUME(v), r, &e)) {
            if (!e.is(G_IO_ERROR, G_IO_ERROR_FAILED_HANDLED) && !e.is(G_IO_ERROR, G_IO_ERROR_CANCELLED)) alert(x->me->gone ? Parent(nullptr) : x->me->dialog_parent(), fmt("“%s” could not be mounted.", x->i->name), e.text());
            return;
        }
        if (auto m = own(g_volume_get_mount(G_VOLUME(v))); m && !x->me->gone) x->me->go(take(g_file_get_uri(own(g_mount_get_default_location(m)))), x->other);
    }, new Wait{ this, i, other_window });
}

void eject(Thing *i, GtkWindow *w)
{
    GMount *m = i->mount;
    if (!m) return;
    auto op = own(gtk_mount_operation_new(w));
    bool out = g_mount_can_eject(m);
    struct Wait { Str name; bool out; };
    GAsyncReadyCallback done = [](GObject *o, GAsyncResult *r, gpointer p) {
        std::unique_ptr<Wait> x((Wait *)p);
        Err e;
        (x->out ? g_mount_eject_with_operation_finish : g_mount_unmount_with_operation_finish)(G_MOUNT(o), r, &e);
        if (e && !e.is(G_IO_ERROR, G_IO_ERROR_FAILED_HANDLED) && !e.is(G_IO_ERROR, G_IO_ERROR_CANCELLED)) alert(nullptr, fmt("“%s” could not be ejected.", x->name), "It may be in use. " + e.text());
    };
    (out ? g_mount_eject_with_operation : g_mount_unmount_with_operation)(m, G_MOUNT_UNMOUNT_NONE, op, nullptr, done, new Wait{ i->name, out });
}

/* --- changes */
void Finding::rename_item(Thing *i, const Str &text)
{
    Str old = i->uri;
    if (auto f = ops::rename(i->file, text, ops::Owner(dialog_parent().w))) renamed(old, take(g_file_get_uri(f)));
}

void Finding::land(Strs u, Thing *item, GdkDragAction action, const Point *, const Str &where)
{
    Str dest = item ? item->target() : !where.empty() ? where : here(), s = scheme(dest);
    auto web = [](const Str &x) { return ::has(Strs{ "http", "https", "ftp", "mailto" }, scheme(x)); };
    if (s == "file") {
        for (auto &x : u) if (web(x)) save_link(x, dest);
        std::erase_if(u, web);
    }
    if (u.empty()) return;
    if (s == "trash") { trash(u); return; }
    if (s == "favorites") { model::add_bookmarks(u); return; }
    if (s == "applications" || s == "computer" || (item && item->volume && !item->mount)) return;
    ops::Done done = [me = Keep<Finding>(this)](const ops::Files &f) { me->arrived(f); };
    if (action == GDK_ACTION_LINK) { ops::link(u, dest, ops::Owner(dialog_parent().w), done); return; }
    auto launcher = [](const Str &x) { return x.ends_with(".desktop") && ::has(x, "/applications/"); };        // launchers are copied, never moved away
    Strs rest, apps;
    for (auto &x : u) (launcher(x) ? apps : rest).push_back(x);
    ops::copy_or_move(rest, dest, action == GDK_ACTION_MOVE, this, done);
    for (auto &x : apps) ops::copy_or_move({ x }, dest, false, this, [me = Keep<Finding>(this)](const ops::Files &f) { me->mark_launcher(f); });
}

void Finding::arrived(const ops::Files &files)
{
    if (gone) return;
    Strs u;
    for (auto &f : files) if (own(g_file_get_parent(f))) u.push_back(take(g_file_get_uri(f)));
    select_later(u);
}

void Finding::mark_launcher(const ops::Files &files)
{
    for (auto &f : files) (void)!chmod(take(g_file_get_path(f)).c_str(), 0755);
    arrived(files);
}

void Finding::save_link(const Str &url, const Str &dest)
{
    Str name, last = rstrip(split(url, "//").back(), "/");
    for (char c : last) if (!strchr("/\\:?*", c)) name += c;
    name = cut(name, 0, 60);
    if (name.empty()) name = "Link";
    auto f = ops::free_name(model::file_for(dest), name + ".desktop");
    GKeyFile *k = g_key_file_new();
    for (auto &[a, b] : Vec<std::pair<const char *, Str>>{ { "Type", "Link" }, { "Name", name }, { "URL", url }, { "Icon", "internet-web-browser" } }) g_key_file_set_string(k, "Desktop Entry", a, b.c_str());
    Err e;
    if (!g_key_file_save_to_file(k, take(g_file_get_path(f)).c_str(), &e)) alert(dialog_parent(), "The link could not be saved.", e.text());
    g_key_file_free(k);
}

void Finding::trash(Strs u)
{
    for (auto &i : model::volumes()) if (i->mount && ::has(u, i->uri)) { std::erase(u, i->uri); eject(i, w); }          // dragging a disk to the Trash ejects it
    if (!u.empty()) ops::trash(u, ops::Owner(dialog_parent().w));
}

/* --- actions on the selection */
void Finding::act_trash()
{
    List its = items();
    if (its.empty()) return;
    Str s = scheme(here());
    if (s == "trash") { ops::ask_delete(uris(), this); return; }
    if (s == "favorites") { model::remove_bookmarks(uris()); return; }
    Strs real;
    for (auto &i : its) if (i->real() || i->mount) real.push_back(i->uri);
    if (!real.empty()) trash(real);
}

void Finding::act_delete()
{
    Strs real;
    for (auto &i : items()) if (i->real()) real.push_back(i->uri);
    if (!real.empty()) ops::ask_delete(real, this);
}

void Finding::original()
{
    List l = items();
    if (l.empty() || !l[0]->link) return;
    Str t = take(realpath(l[0]->path.c_str(), nullptr));
    if (t.empty()) alert(dialog_parent(), fmt("The original of “%s” cannot be found.", l[0]->name));
    else finder->reveal({ t });
}

void Finding::favorite()
{
    Strs its;
    for (auto &i : items()) if (i->is_dir && !i->app) its.push_back(i->target());
    if (its.empty() && ::has(Strs{ "file", "smb", "sftp", "ftp", "dav", "davs", "nfs" }, scheme(here()))) its.push_back(here());
    if (!its.empty()) model::add_bookmarks(its);
}

void Finding::rename()
{
    List s = items();
    if (s.size() == 1) { view->start_edit(s[0]); return; }
    if (s.empty()) return;
    std::erase_if(s, [](auto &i) { return !i->renamable(); });
    rename_many(this, s);
}

bool Finding::quick_key(GdkEventKey *e)
{
    if (finder->look && finder->look->of() == this && finder->look->key(e)) return true;
    guint mod = e->state & gtk_accelerator_get_default_mod_mask();
    auto [typed, when] = view ? view->typing(gtk_window_get_focus(w)) : std::pair<Str, double>();
    if (e->keyval != GDK_KEY_space || mod || (!typed.empty() && monotonic() - when < 1) || items().empty()) return false;
    finder->quick_look(this);
    return true;
}

void Finding::info()
{
    List its = items();
    if (its.empty()) its.push_back(item_for(here()));
    for (size_t n = 0; n < its.size() && n < 12; n++) if (its[n]) show_info(finder, its[n]);
}

void Finding::new_folder()
{
    if (::has(Strs{ "computer", "applications", "favorites", "trash" }, scheme(here()))) return;
    if (auto f = ops::new_folder(here(), ops::Owner(dialog_parent().w))) select_later({ take(g_file_get_uri(f)) }, true);
}

void Finding::make_file(const Str &pattern) { if (auto f = ops::new_file(here(), pattern, ops::Owner(dialog_parent().w))) select_later({ take(g_file_get_uri(f)) }, true); }

static Strs real_paths(const List &l) { Strs p; for (auto &i : l) if (!i->path.empty() && i->real()) p.push_back(i->path); return p; }
void Finding::compress() { Strs p = real_paths(items()); if (!p.empty()) ops::compress(p, this); }

void Finding::compress_options()                            // with a choice of name, format, compression and password
{
    Strs paths = real_paths(items());
    if (paths.empty()) return;
    Str base = paths.size() == 1 ? ops::split_ext(base_name(paths[0]), ::is_dir(paths[0])).first : "Archive";
    GtkWidget *name = mk(GTK_TYPE_ENTRY, { { "text", base }, { "activates-default", true }, { "width-chars", 28 } }), *format = gtk_combo_box_text_new(), *level = gtk_combo_box_text_new();
    for (auto &f : archives::FORMATS) if (archives::available(f.key)) gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(format), f.key, f.title);
    Str wanted = conf.text("finder", "archive_format");
    gtk_combo_box_set_active_id(GTK_COMBO_BOX(format), archives::available(wanted) ? wanted.c_str() : "zip");
    for (auto &[k, t] : { std::pair("fast", "Faster"), { "normal", "Normal" }, { "best", "Smaller" } }) gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(level), k, t);
    gtk_combo_box_set_active_id(GTK_COMBO_BOX(level), "normal");
    GtkWidget *pw = mk(GTK_TYPE_ENTRY, { { "visibility", false }, { "activates-default", true }, { "placeholder-text", "None" } }), *pw2 = mk(GTK_TYPE_ENTRY, { { "visibility", false }, { "activates-default", true } });
    GtkWidget *hidden = mk(GTK_TYPE_CHECK_BUTTON, { { "label", "Include hidden files" }, { "active", true } }), *note = label("", "aqua-small", { .wrap = true, .max = 44 });
    GtkWidget *g = mk(GTK_TYPE_GRID, { { "column-spacing", 8 }, { "row-spacing", 6 } });
    int r = 0;
    for (auto &[t, x] : { std::pair("Name:", name), { "Format:", format }, { "Compression:", level }, { "Password:", pw }, { "Verify:", pw2 } }) { gtk_grid_attach(GTK_GRID(g), label(t, "", { .x = 1 }), 0, r, 1, 1); gtk_grid_attach(GTK_GRID(g), x, 1, r++, 1, 1); }
    gtk_grid_attach(GTK_GRID(g), hidden, 1, 5, 1, 1); gtk_grid_attach(GTK_GRID(g), note, 0, 6, 2, 1);
    auto key = [format] { const char *k = gtk_combo_box_get_active_id(GTK_COMBO_BOX(format)); return Str(k ? k : ""); };
    auto changed = [=] {
        Str k = key();
        bool can = archives::takes_password(k);
        for (auto *x : { pw, pw2 }) gtk_widget_set_sensitive(x, can);
        set_label(note, !can ? "Only ZIP and 7-Zip archives can have a password." : k == "7z" ? "7-Zip also hides the names of the files." :
                        !archives::seven().empty() ? "With a password, other computers need a program that reads AES-encrypted ZIP files." : "ZIP's own password protection is weak; choose 7-Zip for real protection.");
    };
    on(format, "changed", changed); changed();
    alert(dialog_parent(), "Compress " + (paths.size() == 1 ? fmt("“%s”", base_name(paths[0])) : fmt("%d items", paths.size())), "", { .buttons = { "Cancel", "Compress" }, .icon = "cheetah-expander", .extra = g }, [=, me = Keep<Finding>(this), hold = Ref<GtkWidget>(g)](Str b) {
        if (b != "Compress") return;
        Str k = key(), p = archives::takes_password(k) ? entry_text(pw) : "";
        const char *l = gtk_combo_box_get_active_id(GTK_COMBO_BOX(level));
        if (!p.empty() && p != entry_text(pw2)) { alert(me->gone ? Parent(nullptr) : me->dialog_parent(), "The two passwords are not the same.", "Type the same password twice.", {}, [me](Str) { if (!me->gone) me->compress_options(); }); return; }
        conf.set("finder", "archive_format", k);
        ops::compress(paths, me.p, { .fmt = k, .level = l ? l : "normal", .password = p, .hidden = (bool)gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(hidden)), .name = strip(entry_text(name)) });
    });
    gtk_widget_grab_focus(name);
}

Strs Finding::archive_paths() { Strs p; for (auto &i : items()) if (!i->path.empty() && ops::is_archive(i->ctype)) p.push_back(i->path); return p; }

void Finding::extract_to()
{
    Strs p = archive_paths();
    if (!p.empty()) file_dialog(dialog_parent(), { .title = "Expand To", .folder = dir_name(p[0]), .folders = true }, [p](Str d) { Strs a{ "cheetah-expander", "--to", d }; a.insert(a.end(), p.begin(), p.end()); spawn(a); });
}

List Finding::picture_items()
{
    auto &kinds = pictures::readable_types();
    List l = items();
    std::erase_if(l, [&](auto &i) { return i->path.empty() || !i->real() || i->is_dir || !kinds.count(i->ctype) || ::has(i->ctype, "svg"); });
    return l;
}

Ref<GMenu> Finding::convert_menu()
{
    std::set<Str> have;
    for (auto &i : picture_items()) have.insert(pictures::kind_for(i->path));
    Items rows;
    for (auto &f : pictures::writable()) if (have != std::set<Str>{ f.kind }) rows.push_back({ fmt("to %s (.%s)", f.label, f.ext), Str("win.convert-image::") + f.kind });         // not what they all are already
    return build_menu(rows);
}

void Finding::terminal()
{
    Str p;
    bool any = false;
    for (auto &i : items()) if (i->is_dir && !i->path.empty()) { p = i->path; any = true; break; }
    if (!any) p = path_at(here());
    if (p.empty()) p = home();
    if (!spawn({ "cheetah-terminal", "--cwd", p })) spawn({ "x-terminal-emulator" }, p);
}

void Finding::copy_path()
{
    Strs l;
    for (auto &i : items()) l.push_back(i->path.empty() ? i->uri : i->path);
    Str t = join("\n", l);
    if (t.empty()) t = path_at(here());
    copy_text(t.empty() ? here() : t);
}

/* --- clipboard, in the format other file managers use */
void Finding::put(bool cutting)
{
    Strs u, names;
    for (auto &i : items()) if (i->real()) { u.push_back(i->uri); names.push_back(i->path.empty() ? i->uri : i->path); }
    if (u.empty()) return;
    cut_.clear();
    if (cutting) cut_.insert(u.begin(), u.end());
    clip::offer(clip::file_formats(u, join("\n", names), cutting), [] { cut_.clear(); });
    finder->redraw();
}

bool Finding::text_field(const char *signal)
{
    GtkWidget *f = gtk_window_get_focus(w);
    if (!f || !GTK_IS_ENTRY(f)) return false;
    emit(f, signal);
    return true;
}

void Finding::paste_into(const Str &dest)
{
    if (::has(Strs{ "computer", "applications", "trash" }, scheme(dest))) return;
    struct Wait { Keep<Finding> me; Str dest; };
    gtk_clipboard_request_contents(clipboard(), gdk_atom_intern(clip::COPIED, false), [](GtkClipboard *cb, GtkSelectionData *data, gpointer p) {
        std::unique_ptr<Wait> x((Wait *)p);
        Strs u;
        bool cutting = false;
        int n = data ? gtk_selection_data_get_length(data) : 0;
        if (n > 0) {
            Strs rows = split(swap_all(valid(::View((const char *)gtk_selection_data_get_data(data), (size_t)n)), "\r", ""), "\n");
            cutting = rows[0] == "cut";
            for (size_t k = 1; k < rows.size(); k++) if (!rows[k].empty()) u.push_back(rows[k]);
        } else {
            char **v = gtk_clipboard_wait_for_uris(cb);
            for (char **q = v; q && *q; q++) u.push_back(*q);
            g_strfreev(v);
        }
        if (x->me->gone) return;
        if (u.empty()) { if (gtk_clipboard_wait_is_image_available(cb)) x->me->paste_image(x->dest); return; }
        if (cutting) { cut_.clear(); gtk_clipboard_clear(clipboard()); }
        if (scheme(x->dest) == "favorites") { model::add_bookmarks(u); return; }
        ops::copy_or_move(u, x->dest, cutting, x->me.p, [me = x->me](const ops::Files &f) { me->arrived(f); });
    }, new Wait{ this, dest });
}

void Finding::paste_image(const Str &dest)
{
    auto pb = own(gtk_clipboard_wait_for_image(clipboard()));
    if (!pb || path_at(dest).empty()) return;
    auto f = ops::free_name(model::file_for(dest), "Clipping.png");
    Err e;
    if (gdk_pixbuf_savev(pb, take(g_file_get_path(f)).c_str(), "png", nullptr, nullptr, &e)) arrived({ f });
    else alert(dialog_parent(), "The picture could not be saved here.", e.text());
}

/* --- menus */
Items Finding::context_menu(const List &l)
{
    Str s = scheme(here());
    size_t n = l.size();
    if (l.empty()) return background_menu(s);
    if (s == "trash") return { { "Put Back", "win.put-back" }, nullptr, { "Quick Look", "win.quick-look" }, { "Show Info", "win.info" }, nullptr, { "Delete Immediately…", "win.delete" } };
    auto all = [&](auto f) { return std::all_of(l.begin(), l.end(), f); };
    auto any = [&](auto f) { return std::any_of(l.begin(), l.end(), f); };
    bool real = all([](auto &i) { return i->real(); });
    Items spec{ { "Open", "win.open" } };
    if (n == 1 && l[0]->is_dir && !l[0]->app) { if (!is_desktop()) spec.push_back({ "Open in New Tab", "win.open-tab" }); spec.push_back({ "Open in New Window", "win.open-new" }); }
    if (real && !any([](auto &i) { return i->is_dir; })) if (auto m = open_with_menu(l)) spec.push_back({ "Open With", G_MENU_MODEL(m.p) });
    spec = spec + Items{ nullptr, { "Quick Look", "win.quick-look" }, { "Show Info", "win.info" } };
    if (any([](auto &i) { return i->mount || i->volume; })) { if (any([](auto &i) { return (bool)i->mount; })) spec.push_back({ "Eject", "win.eject" }); return spec; }
    if (s == "favorites") return spec + Items{ nullptr, { "Remove from Favorites", "win.trash" } };
    if (!real) { if (l[0]->link) spec.push_back({ "Show Original", "win.original" }); return spec; }
    spec = spec + Items{ { n == 1 ? Str("Rename") : fmt("Rename %d Items…", n), "win.rename" }, { "Duplicate", "win.duplicate" }, { "Make Alias", "win.alias" } };
    if (n == 1 && l[0]->link) spec.push_back({ "Show Original", "win.original" });
    if (all([](auto &i) { return i->is_dir; })) spec.push_back({ "Add to Favorites", "win.favorite" });
    spec = spec + Items{ nullptr, { "Cut", "win.cut" }, { "Copy", "win.copy" } };
    if (n == 1 && l[0]->is_dir) spec = spec + Items{ { "Paste Into Folder", "win.paste-into" }, { "Open in Terminal", "win.terminal" } };
    spec.push_back(nullptr);
    if (auto arch = std::count_if(l.begin(), l.end(), [](auto &i) { return ops::is_archive(i->ctype); })) {
        spec = spec + Items{ { "Expand", "win.extract" }, { "Expand To…", "win.extract-to" } };
        if (arch == 1) spec.push_back({ "Show Contents", "win.show-contents" });
    }
    Str brief = length(l[0]->name) <= 28 ? l[0]->name : cut(l[0]->name, 0, 26) + "…";
    spec = spec + Items{ { n == 1 ? fmt("Compress “%s”", swap_all(brief, "_", "__")) : fmt("Compress %d Items", n), "win.compress" }, { "Compress…", "win.compress-options" } };
    if (picture_items().size() == n) spec.push_back({ n == 1 ? Str("Convert Image") : fmt("Convert %d Pictures", n), G_MENU_MODEL(convert_menu().p) });
    if (n == 1 && l[0]->ctype.starts_with("image/")) spec.push_back({ "Set as Desktop Picture", "win.wallpaper" });
    return spec + Items{ nullptr, { "Move to Trash", "win.trash" } };
}

Items Finding::background_menu(const Str &s)
{
    if (s == "trash") return { { "Empty Trash…", "app.empty-trash" }, nullptr, { "Select All", "win.select-all" } };
    if (s == "computer" || s == "applications" || s == "favorites") { Items v{ { "Show View Options", "win.view-options" } }; if (s == "computer") v.push_back({ "Connect to Server…", "win.connect" }); return v; }
    return Items{ { "New Folder", "win.new-folder" }, { "New Document", G_MENU_MODEL(templates().p) }, nullptr, { "Paste", "win.paste" }, { "Select All", "win.select-all" }, nullptr, { "Show Info", "win.info" }, { "Open in Terminal", "win.terminal" }, nullptr } + view_entries();
}

Ref<GMenu> Finding::templates()
{
    Items out{ { "Empty Text File", "win.new-file::" } };
    const char *d = g_get_user_special_dir(G_USER_DIRECTORY_TEMPLATES);
    if (d && d != home() && ::is_dir(d)) {
        Strs names = list_dir(d);
        std::stable_sort(names.begin(), names.end(), [](auto &a, auto &b) { return fold(a) < fold(b); });
        Items more;
        for (auto &n : names) if (Str p = path_join(d, n); n[0] != '.' && is_file(p) && more.size() < 30) { size_t dot = n.rfind('.'); more.push_back({ swap_all(dot == Str::npos || !dot ? n : n.substr(0, dot), "_", "__"), "win.new-file::" + p }); }
        if (!more.empty()) out = out + Items{ nullptr } + more;
    }
    return build_menu(out);
}

void Finding::popup(const List &l, GdkEventButton *e)
{
    GtkWidget *m = gtk_menu_new_from_model(G_MENU_MODEL(build_menu(context_menu(l)).p));
    gtk_menu_attach_to_widget(GTK_MENU(m), widget(), nullptr);
    on(m, "selection-done", [r = m] { after(200, [r = Ref<GtkWidget>(r)] { gtk_widget_destroy(r); }); });
    if (e) gtk_menu_popup_at_pointer(GTK_MENU(m), (GdkEvent *)e);
    else gtk_menu_popup_at_widget(GTK_MENU(m), view->w, GDK_GRAVITY_CENTER, GDK_GRAVITY_NORTH_WEST, nullptr);
}

void Finding::update_actions()
{
    List l = items();
    Str s = scheme(here());
    auto any = [&](auto f) { return std::any_of(l.begin(), l.end(), f); };
    auto all = [&](auto f) { return std::all_of(l.begin(), l.end(), f); };
    bool some = !l.empty(), one = l.size() == 1, real = some && all([](auto &i) { return i->real(); }), kept = real && s != "trash", mounted = any([](auto &i) { return (bool)i->mount; });
    bool disk = !::has(Strs{ "computer", "applications", "favorites", "trash" }, s), pack = kept && all([](auto &i) { return !i->path.empty(); }), arch = any([](auto &i) { return ops::is_archive(i->ctype); });
    enable("open", some); enable("quick-look", some); enable("open-new", any([](auto &i) { return i->is_dir; })); enable("trash", some && (real || s == "favorites" || mounted)); enable("delete", real);
    enable("duplicate", kept); enable("alias", kept); enable("original", one && l[0]->link); enable("rename", kept && all([](auto &i) { return i->renamable(); })); enable("eject", mounted);
    enable("compress", pack); enable("compress-options", pack); enable("extract", arch); enable("extract-to", arch); enable("show-contents", any([](auto &i) { return ops::is_archive(i->ctype) && !i->path.empty(); }));
    enable("put-back", s == "trash" && some); enable("new-folder", disk); enable("paste-into", one && l[0]->is_dir); enable("wallpaper", one && l[0]->ctype.starts_with("image/")); enable("open-with-other", real);
    update_undo();
}

void Finding::update_undo() { enable("undo", !ops::history.undos.empty()); enable("redo", !ops::history.redos.empty()); }
}
