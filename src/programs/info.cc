/* Show Info, View Options, Connect to Server, Go to Folder and renaming many.  As cheetah/finder/info.py. */
#include "finder.h"
#include "peek.h"

#include <dirent.h>
#include <fcntl.h>
#include <grp.h>
#include <pwd.h>
#include <sys/stat.h>
#include <unistd.h>

namespace finder {
using model::scheme;
struct Info;
static std::map<Str, Info *> open_;

One item_for(const Str &uri)
{
    Str s = scheme(uri);
    if (s == "computer" || s == "applications" || s == "favorites") return {};
    if (uri == "file:///") return model::volumes()[0];
    auto f = model::file_for(uri);
    auto i = own(g_file_query_info(f, model::ATTRS, model::NOFOLLOW, nullptr, nullptr));
    return i ? Thing::from_info(f, i) : One();
}

static Str user_name(uid_t u) { auto *p = getpwuid(u); return p ? p->pw_name : std::to_string(u); }
static Str group_name(gid_t g) { auto *p = getgrgid(g); return p ? p->gr_name : std::to_string(g); }
static Str active_id(GtkWidget *combo) { const char *s = gtk_combo_box_get_active_id(GTK_COMBO_BOX(combo)); return s ? s : ""; }
static bool ticked(GtkWidget *b) { return gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(b)); }
static bool escape(GtkWidget *x, GdkEventKey *e) { if (e->keyval != GDK_KEY_Escape) return false; gtk_widget_destroy(x); return true; }

/* the privileges that the pop-up menus say, for something with the mode old */
using Bits = Vec<std::pair<int, int>>;                      // place in the mode, value
static mode_t mode_for(const Bits &bits, mode_t old, bool folder, std::optional<bool> exe = {})
{
    mode_t m = old & ~0777u;
    for (auto &[s, v] : bits) {
        m |= (mode_t)v << s;
        if (folder ? v & 4 : exe ? *exe && v & 4 : old >> s & 1) m |= 1u << s;
    }
    return m;
}

struct Info : Win {
    Finder *app;
    One item;
    Ref<GCancellable> cancel = own(g_cancellable_new());
    GtkWidget *name = nullptr, *stack, *pick, *exe = nullptr;
    Vec<std::pair<GtkWidget *, int>> boxes;

    Info(Finder *a, Thing *i) : app(a), item(i)
    {
        adopt(GTK_WINDOW(mk(GTK_TYPE_WINDOW, { { "title", i->name + " Info" }, { "type-hint", GDK_WINDOW_TYPE_HINT_UTILITY }, { "resizable", false } })));
        open_[item->uri] = this;
        gtk_application_add_window(app->app, w);
        gtk_window_set_skip_taskbar_hint(w, true);
        GtkWidget *pic = gtk_image_new_from_surface(images::icon_surface(i->icon, 48, scale())), *head = hbox({ pic }, { .spacing = 12 });
        if (i->renamable()) {
            name = mk(GTK_TYPE_ENTRY, { { "text", i->edit_name() }, { "valign", GTK_ALIGN_CENTER } });
            on(name, "activate", [this] { rename(); }); on(name, "focus-out-event", [this] { if (!gone) rename(); });
            pack(head, name, true);
        } else pack(head, label(i->name, "aqua-strong", { .wrap = true, .max = 24 }), true);
        stack = mk(GTK_TYPE_STACK, { { "homogeneous", false } });
        pick = gtk_combo_box_text_new();
        auto page = [&](const char *key, const char *title, GtkWidget *x) { if (x) { gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(pick), key, title); gtk_stack_add_named(GTK_STACK(stack), x, key); } };
        page("general", "General Information", general()); page("open", "Open with Application", open_with()); page("preview", "Preview", preview()); page("access", "Privileges", access_());
        gtk_combo_box_set_active(GTK_COMBO_BOX(pick), 0);
        on(pick, "changed", [this] { gtk_stack_set_visible_child_name(GTK_STACK(stack), active_id(pick).c_str()); });
        GtkWidget *v = vbox({ head, pick, gtk_separator_new(GTK_ORIENTATION_HORIZONTAL), stack }, { .spacing = 12, .margin = 14 });
        gtk_widget_set_size_request(v, 300, -1);
        gtk_container_add(GTK_CONTAINER(w), v);
        on(w, "key-press-event", [](GtkWidget *x, GdkEventKey *e) { if (e->keyval != GDK_KEY_Escape && !(e->keyval == GDK_KEY_w && e->state & GDK_CONTROL_MASK)) return false; gtk_widget_destroy(x); return true; });
        gtk_widget_show_all(widget());
    }
    int scale() { return gtk_widget_get_scale_factor(widget()); }
    void destroyed() override { g_cancellable_cancel(cancel); if (auto i = open_.find(item->uri); i != open_.end() && i->second == this) open_.erase(i); }

    void rename()
    {
        Str t = strip(entry_text(name));
        if (t.empty() || t == item->name) return;
        Keep<Info> me(this);
        auto f = ops::rename(item->file, t, this);
        if (!f) { set_entry(name, item->name); return; }
        open_.erase(item->uri);
        if (One n = item_for(take(g_file_get_uri(f)))) { item = n; gtk_window_set_title(w, (n->name + " Info").c_str()); }
        open_[item->uri] = this;
    }

    using Line = std::pair<const char *, std::optional<Str>>;
    std::pair<GtkWidget *, std::map<Str, GtkWidget *>> grid(const Vec<Line> &rows)
    {
        GtkWidget *g = mk(GTK_TYPE_GRID, { { "column-spacing", 8 }, { "row-spacing", 5 } });
        std::map<Str, GtkWidget *> out;
        int n = 0;
        for (auto &[k, v] : rows) if (v) {
            gtk_grid_attach(GTK_GRID(g), label(Str(k) + ":", "aqua-small", { .x = 1, .y = 0 }), 0, n, 1, 1);
            GtkWidget *l = out[k] = label(*v, "aqua-small", { .wrap = true, .select = true, .max = 30 });
            gtk_label_set_line_wrap_mode(GTK_LABEL(l), PANGO_WRAP_WORD_CHAR); gtk_widget_set_can_focus(l, false);
            gtk_grid_attach(GTK_GRID(g), l, 1, n++, 1, 1);
        }
        return { g, out };
    }

    /* --- pages */
    GtkWidget *general()
    {
        One i = item;
        GFileInfo *f = i->info;
        if (i->mount || i->volume || i->uri == "file:///") return disk();
        std::optional<Str> where, orig;
        if (auto p = own(g_file_get_parent(i->file))) where = take(g_file_get_parse_name(p));
        if (i->uri.starts_with("trash:")) { const char *o = f ? g_file_info_get_attribute_byte_string(f, "trash::orig-path") : nullptr; where = Str("Trash") + (o ? " (from " + dir_name(o) + ")" : ""); }
        auto t = [&](const char *k) -> std::optional<Str> { if (auto x = f ? g_file_info_get_attribute_uint64(f, k) : 0) return model::date_text(x); return {}; };
        if (i->link) { const char *x = g_file_info_get_symlink_target(f); orig = Str(x ? x : "") + (i->broken ? "  (missing)" : ""); }
        bool folder = i->is_dir && !i->link;
        auto [g, ls] = grid({ { "Kind", i->kind() + (i->link && !i->is_dir && !i->broken ? " to " + lower(take(g_content_type_get_description(i->ctype.c_str()))) : "") }, { "Type", i->ctype.empty() ? std::optional<Str>() : i->ctype },
                              { "Size", folder ? "Calculating…" : fmt("%s (%s bytes)", i->size_text(), grouped(std::max<int64_t>(i->size, 0))) }, { "Where", where }, { "Original", orig }, { "Created", t("time::created") }, { "Modified", t("time::modified") }, { "Opened", t("time::access") } });
        if (folder && i->real()) measure(ls["Size"]);
        return g;
    }

    GtkWidget *disk()
    {
        bool here = item->mount || item->uri == "file:///";
        Vec<Line> rows{ { "Kind", "Volume" }, { "Where", here ? take(g_file_get_parse_name(item->file)) : Str("Not mounted") } };
        double part = 0;
        auto f = here ? own(g_file_query_filesystem_info(item->file, "filesystem::*", nullptr, nullptr)) : Ref<GFileInfo>();
        if (f) {
            double all = (double)g_file_info_get_attribute_uint64(f, "filesystem::size"), free = (double)g_file_info_get_attribute_uint64(f, "filesystem::free");
            const char *type = g_file_info_get_attribute_string(f, "filesystem::type");
            rows.push_back({ "Format", type ? std::optional<Str>(type) : std::nullopt }); rows.push_back({ "Capacity", human_size(all) }); rows.push_back({ "Available", human_size(free) }); rows.push_back({ "Used", human_size(all - free) });
            part = all ? (all - free) / all : 0;
        }
        GtkWidget *g = grid(rows).first;
        if (f) { GtkWidget *b = mk(GTK_TYPE_LEVEL_BAR, { { "value", part } }); gtk_widget_set_margin_top(b, 6); gtk_grid_attach(GTK_GRID(g), b, 0, 10, 2, 1); }
        return g;
    }

    void measure(GtkWidget *lab)                            // Add up a folder in the background.
    {
        struct Sum { std::atomic<int64_t> bytes{0}, items{0}; std::atomic<bool> done{false}; };
        auto sum = std::make_shared<Sum>();
        thread([sum, path = item->path, cancel = cancel] {
            Strs todo;
            struct stat st;
            dev_t fs = 0;
            if (!path.empty() && !lstat(path.c_str(), &st)) { fs = st.st_dev; todo.push_back(path); }
            while (!todo.empty() && !g_cancellable_is_cancelled(cancel)) {
                Str d = todo.back(); todo.pop_back();
                DIR *dir = opendir(d.c_str());
                if (!dir) continue;
                while (dirent *e = readdir(dir)) {
                    if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..") || fstatat(dirfd(dir), e->d_name, &st, AT_SYMLINK_NOFOLLOW)) continue;
                    sum->items++;
                    if (S_ISDIR(st.st_mode)) { if (st.st_dev == fs) todo.push_back(path_join(d, e->d_name)); }
                    else sum->bytes += st.st_size;
                }
                closedir(dir);
            }
            sum->done = true;
        });
        after(200, [me = Keep<Info>(this), sum, lab] {
            if (me->gone || g_cancellable_is_cancelled(me->cancel)) return false;
            bool fin = sum->done;
            set_label(lab, fmt("%s for %s%s", human_size((double)sum->bytes), ops::plural(sum->items, "item"), fin ? "" : "…"));
            return !fin;
        });
    }

    GtkWidget *open_with()
    {
        One i = item;
        if (i->is_dir || i->app || !i->real() || i->ctype.empty()) return nullptr;
        GtkWidget *c = app_button(i->ctype.c_str(), true), *done = label("", "aqua-small", { .wrap = true, .max = 38 });
        return vbox({ label("Open documents like this with:", "aqua-small"), c, label("Kind: " + i->kind(), "aqua-small", { .wrap = true, .max = 38 }), hbox({ nullptr, button("Change All…", [this, c, done, i] {
            auto a = own(gtk_app_chooser_get_app_info(GTK_APP_CHOOSER(c)));
            Err e;
            if (!a) return;
            if (g_app_info_set_as_default_for_type(a, i->ctype.c_str(), &e)) set_label(done, fmt("Documents of this kind now open with %s.", g_app_info_get_name(a)));
            else alert(this, "The application could not be changed.", e.text());
        }) }), done }, { .spacing = 10 });
    }

    static void paint(const Keep<Info> &me, const Ref<GtkWidget> &pic, const One &i)
    {
        if (me->gone) return;
        if (auto pb = images::thumbnail(i, 256, [me, pic, i] { paint(me, pic, i); })) gtk_image_set_from_pixbuf(GTK_IMAGE(pic.p), pb);
        else gtk_image_set_from_surface(GTK_IMAGE(pic.p), images::icon_surface(i->icon, 128, me->scale()));
    }
    GtkWidget *preview()
    {
        GtkWidget *pic = gtk_image_new();
        gtk_widget_set_size_request(pic, -1, 200);
        Ref<GtkWidget> held(pic);
        paint(this, held, item);
        idle([held] {});                                    // letting go of a widget that has no parent yet would free it
        return !item->path.empty() && ops::is_archive(item->ctype) ? vbox({ pic, archive_peek(item->path, 260) }, { .spacing = 8 }) : pic;
    }

    /* --- owner, group and everyone */
    GtkWidget *access_()
    {
        struct stat st;
        if (item->path.empty() || !item->real() || item->link || stat(item->path.c_str(), &st)) return nullptr;
        bool mine = st.st_uid == getuid();
        GtkWidget *g = mk(GTK_TYPE_GRID, { { "column-spacing", 10 }, { "row-spacing", 8 } });
        int n = 0;
        for (auto &[title, shift] : { std::pair("Owner", 6), { "Group", 3 }, { "Everyone", 0 } }) {
            gtk_grid_attach(GTK_GRID(g), label(Str(title) + ":", "aqua-small", { .x = 1 }), 0, n, 1, 1);
            if (shift == 3) {
                GtkWidget *c = mk(GTK_TYPE_COMBO_BOX_TEXT, { { "sensitive", mine } });
                Str here = group_name(st.st_gid);
                gid_t ids[1024];
                std::set<Str> names;
                for (int k = 0, all = getgroups(1024, ids); k < all; k++) names.insert(group_name(ids[k]));
                names.erase(here);
                gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(c), here.c_str(), here.c_str());
                for (auto &x : names) gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(c), x.c_str(), x.c_str());
                gtk_combo_box_set_active(GTK_COMBO_BOX(c), 0);
                on(c, "changed", [this, c] {
                    auto *to = getgrnam(active_id(c).c_str());
                    if (!to || chown(item->path.c_str(), (uid_t)-1, to->gr_gid)) alert(this, "The group could not be changed.", to ? fmt("[Errno %d] %s: %s", errno, g_strerror(errno), repr(item->path)) : "getgrnam(): name not found: " + repr(active_id(c)));
                });
                gtk_grid_attach(GTK_GRID(g), c, 1, n, 1, 1);
            } else gtk_grid_attach(GTK_GRID(g), label(shift ? user_name(st.st_uid) : "", "aqua-small"), 1, n, 1, 1);
            GtkWidget *m = mk(GTK_TYPE_COMBO_BOX_TEXT, { { "sensitive", mine }, { "hexpand", true } });
            for (auto &[t, v] : { std::pair("Read & Write", "6"), { "Read only", "4" }, { "Write only", "2" }, { "None", "0" } }) gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(m), v, t);
            gtk_combo_box_set_active_id(GTK_COMBO_BOX(m), std::to_string(st.st_mode >> shift & 6).c_str());
            on(m, "changed", [this] { apply(); });
            boxes.push_back({ m, shift }); gtk_grid_attach(GTK_GRID(g), m, 2, n++, 1, 1);
        }
        GtkWidget *v = vbox({ g }, { .spacing = 10 });
        if (S_ISREG(st.st_mode)) {
            exe = mk(GTK_TYPE_CHECK_BUTTON, { { "label", "Allow running it as a program" }, { "active", (bool)(st.st_mode & 0100) }, { "sensitive", mine } });
            on(exe, "toggled", [this] { apply(); }); pack(v, exe);
        } else if (mine) pack(v, hbox({ nullptr, button("Apply to Enclosed Items…", [this] { enclosed(); }) }));
        if (!mine) pack(v, label("Only the owner can change these privileges.", "aqua-small"));
        return v;
    }
    Bits bits() { Bits b; for (auto &[m, s] : boxes) b.push_back({ s, atoi(active_id(m).c_str()) }); return b; }

    void apply()
    {
        struct stat st;
        const char *p = item->path.c_str();
        if (stat(p, &st) || chmod(p, mode_for(bits(), st.st_mode & 07777, S_ISDIR(st.st_mode), exe ? std::optional<bool>(ticked(exe)) : std::nullopt))) alert(this, "The privileges could not be changed.", g_strerror(errno));
    }

    void enclosed()
    {
        alert(this, fmt("Give everything inside “%s” the same privileges?", item->name), "You cannot undo this.", { .buttons = { "Cancel", "Apply" } }, [me = Keep<Info>(this)](Str b) {
            if (b != "Apply" || me->gone) return;
            auto work = [bits = me->bits(), top = me->item->path](ops::Job *job) {
                std::function<void(const Str &)> walk = [&](const Str &d) {
                    Strs dirs, files;
                    for (auto &n : list_dir(d)) (::is_dir(path_join(d, n)) ? dirs : files).push_back(n);
                    for (auto *l : { &dirs, &files }) for (auto &n : *l) {
                        job->check(); job->now(n);
                        Str p = path_join(d, n);
                        struct stat st;
                        if (!lstat(p.c_str(), &st) && !S_ISLNK(st.st_mode) && st.st_uid == getuid()) (void)!chmod(p.c_str(), mode_for(bits, st.st_mode & 07777, S_ISDIR(st.st_mode)));
                    }
                    for (auto &n : dirs) if (Str p = path_join(d, n); !is_link(p)) walk(p);
                };
                walk(top);
            };
            new ops::Job(fmt("Changing privileges in “%s”", me->item->name), "Privileges", work, me.p);
        });
    }
};

void show_info(Finder *app, Thing *i)
{
    if (auto x = open_.find(i->uri); x != open_.end()) gtk_window_present(x->second->w);
    else new Info(app, i);
}

/* ---- view options */
void view_options(Finding *win)
{
    static GtkWidget *options = nullptr;
    if (options) gtk_widget_destroy(options);
    bool desk = win->is_desktop();
    GtkWidget *w = options = mk(GTK_TYPE_WINDOW, { { "title", desk ? "Desktop" : "View Options" }, { "type-hint", GDK_WINDOW_TYPE_HINT_UTILITY }, { "resizable", false } });
    gtk_application_add_window(win->app->app, GTK_WINDOW(w)); gtk_window_set_skip_taskbar_hint(GTK_WINDOW(w), true);
    GtkWidget *s = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, 32, 128, 16);
    gtk_scale_set_draw_value(GTK_SCALE(s), false); gtk_range_set_value(GTK_RANGE(s), win->icon_size()); gtk_widget_set_size_request(s, 210, -1);
    on(s, "value-changed", [desk](GtkWidget *x) { conf.set(desk ? "desktop" : "finder", "icon_size", (int)nearest(gtk_range_get_value(GTK_RANGE(x)) / 16) * 16); });
    GtkWidget *v = vbox({ label("Icon Size:", "aqua-strong"), s, hbox({ label("Small", "aqua-small"), nullptr, label("Large", "aqua-small") }) }, { .spacing = 6, .margin = 16 });
    auto check = [v](const char *text, const char *g, const char *k) {
        GtkWidget *c = mk(GTK_TYPE_CHECK_BUTTON, { { "label", text }, { "active", conf.flag(g, k) } });
        on(c, "toggled", [g, k](GtkWidget *b) { conf.set(g, k, ticked(b)); }); pack(v, c);
    };
    auto line = [v] { pack(v, gtk_separator_new(GTK_ORIENTATION_HORIZONTAL), false, 6); };
    line();
    if (desk) {
        check("Snap to grid", "desktop", "grid"); check("Show icons on the desktop", "desktop", "icons"); check("Show disks", "desktop", "show_disks"); check("Show home folder", "desktop", "show_home"); check("Hide .desktop files", "desktop", "hide_desktop_files");
    } else {
        auto *fw = (FinderWindow *)win;
        pack(v, label("Arrange by:", "aqua-strong"));
        GtkWidget *first = nullptr;
        for (auto &[key, text] : { std::pair("name", "Name"), { "date", "Date Modified" }, { "size", "Size" }, { "kind", "Kind" } }) {
            GtkWidget *r = gtk_radio_button_new_with_label_from_widget(GTK_RADIO_BUTTON(first), text);
            if (!first) first = r;
            if (fw->by == key) gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(r), true);
            on(r, "toggled", [me = Keep<FinderWindow>(fw), key = key](GtkWidget *b) { if (ticked(b) && me->view) me->sort_by(key, false); });
            pack(v, r);
        }
        line();
    }
    check("Folders before documents", "finder", "folders_first"); check("Show hidden items", "finder", "show_hidden"); check("Open with a single click", "desktop", "single_click");
    gtk_container_add(GTK_CONTAINER(w), v);
    on(w, "destroy", [w] { if (options == w) options = nullptr; });
    on(w, "key-press-event", [](GtkWidget *x, GdkEventKey *e) { return escape(x, e); });
    gtk_widget_show_all(w);
}

/* ---- servers */
void connect_dialog(Finding *win)
{
    Strs old = split(conf.text("finder", "servers", ""), " ");
    std::erase(old, "");
    GtkWidget *c = gtk_combo_box_text_new_with_entry(), *e = gtk_bin_get_child(GTK_BIN(c));
    for (auto &x : old) gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(c), x.c_str());
    set(e, { { "activates-default", true }, { "placeholder-text", "smb://server/share" }, { "width-chars", 38 } });
    if (!old.empty()) set_entry(e, old[0]);
    alert(win->dialog_parent(), "Connect to Server", "Type an address such as smb://server/share, sftp://user@host, ftp://host, davs://host/path or nfs://host/path.", { .buttons = { "Cancel", "Connect" }, .icon = "folder-remote", .extra = c }, [me = Keep<Finding>(win), e = Ref<GtkWidget>(e), old](Str b) {
        Str a = strip(entry_text(e));
        if (b != "Connect" || a.empty() || me->gone) return;
        if (!has(a, "://")) a = "smb://" + lstrip(swap_all(a, "\\", "/"), "/");
        auto f = own(g_file_new_for_uri(a.c_str()));
        auto op = own(gtk_mount_operation_new(me->w));
        struct Wait { Keep<Finding> me; Str a; Strs old; };
        g_file_mount_enclosing_volume(f, G_MOUNT_MOUNT_NONE, op, nullptr, [](GObject *o, GAsyncResult *r, gpointer p) {
            std::unique_ptr<Wait> x((Wait *)p);
            auto &[me, a, old] = *x;
            Err err;
            if (!g_file_mount_enclosing_volume_finish(G_FILE(o), r, &err)) {
                if (err.is(G_IO_ERROR, G_IO_ERROR_FAILED_HANDLED) || err.is(G_IO_ERROR, G_IO_ERROR_CANCELLED)) return;
                if (!err.is(G_IO_ERROR, G_IO_ERROR_ALREADY_MOUNTED)) { alert(me->gone ? Parent(nullptr) : me->dialog_parent(), fmt("The server “%s” could not be reached.", a), err.text()); return; }
            }
            std::erase(old, a);
            if (old.size() > 9) old.resize(9);
            old.insert(old.begin(), Str(a));
            conf.set("finder", "servers", join(" ", old));
            if (!me->gone) me->go(a, me->is_desktop());
        }, new Wait{ me, a, old });
    });
    gtk_widget_grab_focus(e);
}

void go_to_folder(Finding *win)
{
    GtkWidget *e = mk(GTK_TYPE_ENTRY, { { "activates-default", true }, { "width-chars", 38 } });
    auto store = own(gtk_list_store_new(1, G_TYPE_STRING));
    auto comp = own(gtk_entry_completion_new());
    gtk_entry_completion_set_model(comp, GTK_TREE_MODEL(store.p)); gtk_entry_completion_set_text_column(comp, 0);
    set(comp.p, { { "inline-completion", true }, { "popup-completion", true }, { "popup-single-match", false } });
    gtk_entry_set_completion(GTK_ENTRY(e), comp);
    on(e, "changed", [e, store, was = std::make_shared<std::optional<Str>>()] {
        Str t = entry_text(e), d = dir_name(t), full = t.starts_with("~") ? expand_home(d) : d;
        if (*was == d) return;
        *was = d;
        gtk_list_store_clear(store);
        Strs names = list_dir(full.empty() ? "/" : full);
        std::stable_sort(names.begin(), names.end(), [](auto &a, auto &b) { return fold(a) < fold(b); });
        for (size_t n = 0; n < names.size() && n < 500; n++) if (names[n][0] != '.' && ::is_dir(path_join(full.empty() ? "/" : full, names[n]))) gtk_list_store_insert_with_values(store, nullptr, -1, 0, (path_join(d, names[n]) + "/").c_str(), -1);
    });
    Str p = take(g_file_get_path(model::file_for(win->here())));
    set_entry(e, rstrip(p.empty() ? home() : p, "/") + "/");
    alert(win->dialog_parent(), "Go to the folder:", "", { .buttons = { "Cancel", "Go" }, .icon = "folder", .extra = e }, [me = Keep<Finding>(win), e = Ref<GtkWidget>(e)](Str b) {
        Str t = strip(entry_text(e));
        if (b != "Go" || t.empty() || me->gone) return;
        auto f = model::file_for(t);
        auto kind = g_file_query_file_type(f, G_FILE_QUERY_INFO_NONE, nullptr);
        if (has(t, "://") || kind == G_FILE_TYPE_DIRECTORY) me->go(take(g_file_get_uri(f)), me->is_desktop());
        else if (kind == G_FILE_TYPE_UNKNOWN) alert(me->dialog_parent(), fmt("The folder “%s” cannot be found.", t));
        else me->finder->reveal({ take(g_file_get_path(f)) });
    });
    gtk_widget_grab_focus(e); gtk_editable_select_region(GTK_EDITABLE(e), 0, -1);
}

/* ---- renaming many */
struct Change { File file; Str old, fresh; };

static void rename_all(const Vec<Change> &rows, const Keep<Finding> &win)       // Through temporary names, so that swapping names works.
{
    auto move = [](GFile *a, GFile *b, int how) { Err e; if (!g_file_move(a, b, (GFileCopyFlags)how, nullptr, nullptr, nullptr, &e)) e.raise(); };
    const int HERE = G_FILE_COPY_NOFOLLOW_SYMLINKS | G_FILE_COPY_NO_FALLBACK_FOR_MOVE;
    struct Step { File tmp, file; Str fresh; };
    std::list<Step> todo;
    Vec<Change> done;                                       // where it is now, its name, and the one it had
    auto beside = [](GFile *f, const Str &n) { return own(g_file_get_child(own(g_file_get_parent(f)), n.c_str())); };
    try {
        int k = 0;
        for (auto &r : rows) { File t = beside(r.file, fmt(".cheetah-rename-%d-%d", getpid(), k++)); move(r.file, t, HERE); todo.push_back({ t, r.file, r.fresh }); }
        while (!todo.empty()) {
            Step s = todo.front();
            File g = beside(s.file, s.fresh);
            move(s.tmp, g, HERE); todo.pop_front(); done.push_back({ g, s.fresh, take(g_file_get_basename(s.file)) });
        }
    } catch (const Trouble &e) {
        for (auto &s : todo) g_file_move(s.tmp, s.file, G_FILE_COPY_NOFOLLOW_SYMLINKS, nullptr, nullptr, nullptr, nullptr);          // give every one that is left its old name back
        alert(win->gone ? Parent(nullptr) : win->dialog_parent(), "Not every item could be renamed.", ops::explain(e));
    }
    if (done.empty()) return;
    ops::history.push("Rename", [done, win] { rename_all(done, win); });
    Strs u;
    for (auto &d : done) u.push_back(take(g_file_get_uri(d.file)));
    if (!win->gone) win->select_later(u);
}

static Str title_case(const Str &s)                         // str.title()
{
    Str out;
    bool in_word = false;
    for (const char *p = s.c_str(); *p; p = g_utf8_next_char(p)) {
        gunichar c = g_utf8_get_char(p);
        bool cased = g_unichar_isupper(c) || g_unichar_islower(c) || g_unichar_istitle(c);
        out += in_word ? lower(utf8(c)) : c == 0xdf ? Str("Ss") : utf8(g_unichar_totitle(c));
        in_word = cased;
    }
    return out;
}

struct RenameMany : Win {
    Keep<Finding> win;
    List items;
    GtkWidget *mode = gtk_combo_box_text_new(), *a, *b, *n, *where = gtk_combo_box_text_new(), *how = gtk_combo_box_text_new(), *rx, *note, *ok;
    Ref<GtkListStore> store = own(gtk_list_store_new(3, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING));

    RenameMany(Finding *f, const List &l) : win(f), items(l)
    {
        adopt(GTK_WINDOW(mk(GTK_TYPE_DIALOG, { { "title", "Rename Items" }, { "transient-for", f->dialog_parent().w }, { "modal", true } })));
        auto choices = [](GtkWidget *c, std::initializer_list<std::pair<const char *, const char *>> v) { for (auto &[k, t] : v) gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(c), k, t); };
        choices(mode, { { "replace", "Replace Text" }, { "add", "Add Text" }, { "number", "Name and Number" }, { "case", "Change Capitals" } });
        a = mk(GTK_TYPE_ENTRY, { { "placeholder-text", "Find" }, { "width-chars", 16 } }); b = mk(GTK_TYPE_ENTRY, { { "placeholder-text", "Replace with" }, { "width-chars", 16 } });
        n = gtk_spin_button_new_with_range(0, 99999, 1); gtk_spin_button_set_value(GTK_SPIN_BUTTON(n), 1);
        choices(where, { { "after", "after the name" }, { "before", "before the name" } }); gtk_combo_box_set_active(GTK_COMBO_BOX(where), 0);
        choices(how, { { "lower", "all small" }, { "upper", "ALL CAPITALS" }, { "title", "First Letters" } }); gtk_combo_box_set_active(GTK_COMBO_BOX(how), 0);
        rx = mk(GTK_TYPE_CHECK_BUTTON, { { "label", "Regular expression" } });
        GtkWidget *t = gtk_tree_view_new_with_model(GTK_TREE_MODEL(store.p));
        for (int k = 0; k < 2; k++) {
            auto *r = (GtkCellRenderer *)make_(GTK_TYPE_CELL_RENDERER_TEXT, { { "ellipsize", PANGO_ELLIPSIZE_MIDDLE } });
            auto *c = k ? gtk_tree_view_column_new_with_attributes("New Name", r, "text", 1, "foreground", 2, nullptr) : gtk_tree_view_column_new_with_attributes("Name Now", r, "text", 0, nullptr);
            gtk_tree_view_column_set_expand(c, true); gtk_tree_view_append_column(GTK_TREE_VIEW(t), c);
        }
        GtkWidget *sc = scrolled(t, { .frame = true }); gtk_widget_set_size_request(sc, 500, 230);
        note = label("", "aqua-small");
        GtkDialog *d = GTK_DIALOG(w);
        pack(gtk_dialog_get_content_area(d), vbox({ hbox({ mode, a, b, n, where, how, rx }), X(sc), note }, { .spacing = 10, .margin = 16 }), true);
        gtk_dialog_add_button(d, "Cancel", GTK_RESPONSE_CANCEL);
        ok = gtk_dialog_add_button(d, "Rename", GTK_RESPONSE_OK); style(ok, "default");
        gtk_dialog_set_default_response(d, GTK_RESPONSE_OK);
        for (auto *x : { a, b, n }) gtk_entry_set_activates_default(GTK_ENTRY(x), true);
        on(w, "response", [this](GtkWidget *, int r) {
            Vec<Change> rows;
            if (r == GTK_RESPONSE_OK) for (auto &x : names()) if (x.old != x.fresh) rows.push_back(x);
            Keep<Finding> f = win;
            gtk_widget_destroy(widget());
            if (!rows.empty()) rename_all(rows, f);
        });
        gtk_widget_show_all(gtk_bin_get_child(GTK_BIN(w)));
        for (auto &[x, s] : { std::pair(mode, "changed"), { a, "changed" }, { b, "changed" }, { n, "value-changed" }, { where, "changed" }, { how, "changed" }, { rx, "toggled" } }) on(x, s, [this] { update(); });
        gtk_combo_box_set_active(GTK_COMBO_BOX(mode), 0);   // hides what this mode does not need, so the sheet opens at its real size
        gtk_widget_show(widget());
    }

    /* Python's way of writing a replacement: \1 and \g<name>; nothing if it makes no sense */
    static std::optional<Str> replaced(const Str &pattern, const Str &by, const Str &s)
    {
        Err e;
        GRegex *r = g_regex_new(pattern.c_str(), G_REGEX_DEFAULT, G_REGEX_MATCH_DEFAULT, &e);
        if (!r) return {};
        gboolean refs;
        bool good = g_regex_check_replacement(by.c_str(), &refs, nullptr);
        for (size_t k = 0; good && k + 1 < by.size(); k++) if (by[k] == '\\') { if (g_ascii_isdigit(by[k + 1]) && by[k + 1] != '0' && by[k + 1] - '0' > g_regex_get_capture_count(r)) good = false; k++; }
        char *out = good ? g_regex_replace(r, s.c_str(), -1, 0, by.c_str(), G_REGEX_MATCH_DEFAULT, nullptr) : nullptr;
        g_regex_unref(r);
        if (!out) return {};
        return take(out);
    }

    Vec<Change> names()
    {
        Str m = active_id(mode), x = entry_text(a), y = entry_text(b);
        bool behind = active_id(where) == "after";
        int from = (int)gtk_spin_button_get_value(GTK_SPIN_BUTTON(n)), k = 0;
        size_t digits = std::to_string(from + (int)items.size() - 1).size();
        Vec<Change> out;
        for (auto &i : items) {
            Str raw = i->edit_name(), fresh;
            auto [base, ext] = ops::split_ext(raw, i->is_dir);
            if (m == "replace") fresh = x.empty() ? base : ticked(rx) ? replaced(x, y, base).value_or(base) : swap_all(base, x, y);
            else if (m == "add") fresh = behind ? base + x : x + base;
            else if (m == "number") { Str s = std::to_string(from + k); s.insert(0, digits - std::min(digits, s.size()), '0'); fresh = strip(behind ? x + " " + s : s + " " + x); }
            else { Str h = active_id(how); fresh = h == "lower" ? lower(base) : h == "upper" ? upper(base) : title_case(base); }
            out.push_back({ i->file, raw, fresh + ext }); k++;
        }
        return out;
    }

    void update()
    {
        Str m = active_id(mode);
        show(b, m == "replace"); show(rx, m == "replace"); show(a, m != "case"); show(n, m == "number"); show(where, m == "add" || m == "number"); show(how, m == "case");
        gtk_entry_set_placeholder_text(GTK_ENTRY(a), m == "replace" ? "Find" : m == "add" ? "Text" : m == "number" ? "Name" : "");
        auto rows = names();
        std::map<std::pair<Str, Str>, int> fresh;
        std::set<Str> mine;
        auto folder = [](GFile *f) { return take(g_file_get_uri(own(g_file_get_parent(f)))); };
        for (auto &r : rows) fresh[{ folder(r.file), r.fresh }]++;
        for (auto &i : items) mine.insert(i->uri);
        int bad = 0, change = 0;
        gtk_list_store_clear(store);
        for (auto &r : rows) {
            bool clash = r.fresh.empty() || has(r.fresh, "/") || r.fresh == "." || r.fresh == ".." || fresh[{ folder(r.file), r.fresh }] > 1;
            if (!clash && r.fresh != r.old) { auto f = own(g_file_get_child(own(g_file_get_parent(r.file)), r.fresh.c_str())); clash = !mine.count(take(g_file_get_uri(f))) && ops::exists(f); }
            bad += clash; change += r.old != r.fresh;
            gtk_list_store_insert_with_values(store, nullptr, -1, 0, r.old.c_str(), 1, r.fresh.c_str(), 2, clash ? "#c02020" : r.fresh != r.old ? "#000000" : "#909090", -1);
        }
        set_label(note, bad ? ops::plural(bad, "name") + " cannot be used, shown in red." : ops::plural(change, "item") + " will be renamed.");
        gtk_widget_set_sensitive(ok, !bad && change > 0);
    }
};
void rename_many(Finding *win, const List &items) { new RenameMany(win, items); }
}
