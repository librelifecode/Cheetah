/* The sidebar of a Finder window: disks, the usual folders, and the favourites every file dialog shares. */
#include "finder.h"

namespace finder {
struct Sidebar {
    struct Row { Str uri, name; One item; bool favorite = false; };         // item only for disks
    FinderWindow *win = nullptr;
    GtkWidget *sw = nullptr, *list = nullptr;
    Vec<Row> rows;                                          // as in the list; a heading has no uri
    Str shown;
    size_t chosen = 0;                                      // the row the menu is about
    guint later = 0;
    Ref<GVolumeMonitor> volumes;
    Ref<GFileMonitor> marks;
    Vec<std::pair<gpointer, gulong>> hooks;

    ~Sidebar() { stop(later); for (auto &[o, id] : hooks) g_signal_handler_disconnect(o, id); }
    void refill();
    void soon() { if (!later) later = after(200, [this] { later = 0; refill(); }); }
    void add(const Row &r, GIcon *icon);
    void heading(const char *text);
    void open(size_t n);
};

void Sidebar::heading(const char *text)
{
    GtkWidget *r = gtk_list_box_row_new();
    gtk_list_box_row_set_selectable(GTK_LIST_BOX_ROW(r), false);
    gtk_list_box_row_set_activatable(GTK_LIST_BOX_ROW(r), false);
    gtk_container_add(GTK_CONTAINER(r), label(text, "heading", { .x = 0 }));
    gtk_container_add(GTK_CONTAINER(list), r);
    rows.push_back({});
}

void Sidebar::add(const Row &row, GIcon *icon)
{
    GtkWidget *eject_button = nullptr;
    if (row.item && row.item->mount && (g_mount_can_eject(row.item->mount) || g_mount_can_unmount(row.item->mount))) {
        eject_button = gtk_button_new_from_icon_name("media-eject", GTK_ICON_SIZE_MENU);
        gtk_button_set_relief(GTK_BUTTON(eject_button), GTK_RELIEF_NONE); gtk_widget_set_can_focus(eject_button, false);
        gtk_widget_set_tooltip_text(eject_button, "Eject");
        on(eject_button, "clicked", [this, item = row.item] { eject(item, win->w); });
    }
    GtkWidget *b = hbox({ themed_icon(icon, 16), X(label(row.name, "", { .x = 0, .ellipsize = PANGO_ELLIPSIZE_END })), eject_button ? Kid(eject_button) : Kid((GtkWidget *)gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0)) }, { .spacing = 6 });
    GtkWidget *r = gtk_list_box_row_new();
    gtk_container_add(GTK_CONTAINER(r), b);
    gtk_widget_set_tooltip_text(r, row.name.c_str());
    gtk_container_add(GTK_CONTAINER(list), r);
    rows.push_back(row);
}

void Sidebar::refill()
{
    clear(list);
    rows.clear();
    heading("DEVICES");
    for (auto &i : model::volumes()) add({ i->uri, i->name, i }, i->icon);
    heading("PLACES");
    std::set<Str> have;
    auto place = [&](const Str &uri, const char *icon, const Str &name = "") {
        have.insert(rstrip(uri, "/"));
        add({ uri, name.empty() ? model::title_of(uri) : name, {} }, model::named_icon(icon));
    };
    place(uri_of(home()), "user-home");
    static const std::pair<GUserDirectory, const char *> DIRS[] = { { G_USER_DIRECTORY_DESKTOP, "user-desktop" }, { G_USER_DIRECTORY_DOCUMENTS, "folder-documents" }, { G_USER_DIRECTORY_DOWNLOAD, "folder-download" },
                                                                    { G_USER_DIRECTORY_MUSIC, "folder-music" }, { G_USER_DIRECTORY_PICTURES, "folder-pictures" }, { G_USER_DIRECTORY_VIDEOS, "folder-videos" } };
    for (auto &[dir, icon] : DIRS) {
        const char *p = g_get_user_special_dir(dir);
        if (p && is_dir(p) && rstrip(p, "/") != rstrip(home(), "/")) place(uri_of(p), icon);
    }
    place("applications:///", "folder-applications");
    place("trash:///", "user-trash");
    bool headed = false;
    for (auto &[uri, name] : model::bookmarks()) {
        if (have.contains(rstrip(uri, "/"))) continue;
        if (!std::exchange(headed, true)) heading("FAVORITES");
        auto f = own(g_file_new_for_uri(uri.c_str()));
        add({ uri, name, {}, true }, g_file_is_native(f) ? model::icon_of(uri) : model::named_icon("folder-remote"));
    }
    gtk_widget_show_all(list);
    mark_place(*this, shown);
}

void Sidebar::open(size_t n)
{
    if (n >= rows.size() || rows[n].uri.empty()) return;
    auto &r = rows[n];
    if (r.item && !r.item->mount && r.item->volume) { win->open_items({ r.item }); return; }       // not mounted yet
    Str to = r.uri;
    win->go_to(to);
    if (win->view) win->view->focus_view();
}

void mark_place(Sidebar &s, const Str &uri)
{
    s.shown = uri;
    for (size_t n = 0; n < s.rows.size(); n++)
        if (!s.rows[n].uri.empty() && rstrip(s.rows[n].uri, "/") == rstrip(uri, "/")) {
            gtk_list_box_select_row(GTK_LIST_BOX(s.list), gtk_list_box_get_row_at_index(GTK_LIST_BOX(s.list), (int)n));
            return;
        }
    gtk_list_box_unselect_all(GTK_LIST_BOX(s.list));
}

std::shared_ptr<Sidebar> make_sidebar(FinderWindow *win, GtkWidget **widget)
{
    auto s = std::make_shared<Sidebar>();
    Sidebar *p = s.get();
    p->win = win;
    p->list = mk(GTK_TYPE_LIST_BOX, { { "activate-on-single-click", true } });
    p->sw = scrolled(p->list, { .h = GTK_POLICY_NEVER });
    style(p->sw, "finder-sidebar");
    gtk_widget_set_size_request(p->sw, 90, -1);
    *widget = p->sw;
    on(p->list, "row-activated", [p](GtkWidget *, GtkListBoxRow *r) { p->open((size_t)gtk_list_box_row_get_index(r)); });
    on(p->list, "button-press-event", [p](GtkWidget *list, GdkEventButton *e) {
        if (e->button != 3 && e->button != 2) return false;
        GtkListBoxRow *r = gtk_list_box_get_row_at_y(GTK_LIST_BOX(list), (int)e->y);
        size_t n = r ? (size_t)gtk_list_box_row_get_index(r) : p->rows.size();
        if (n >= p->rows.size() || p->rows[n].uri.empty()) return true;
        auto &row = p->rows[n];
        bool unmounted = row.item && !row.item->mount && row.item->volume;
        p->chosen = n;
        if (e->button == 2) { if (!unmounted) p->win->new_tab(row.uri); return true; }
        Items menu{ { "Open", "win.side-open" } };
        if (!unmounted) menu = menu + Items{ { "Open in New Tab", "win.side-tab" }, { "Open in New Window", "win.side-window" } };
        if (row.item && row.item->mount && row.uri != "file:///") menu = menu + Items{ nullptr, { "Eject", "win.side-eject" } };
        if (row.favorite) menu = menu + Items{ nullptr, { "Remove from Favorites", "win.side-forget" } };
        popup(list, menu, e);
        return true;
    });
    auto there = [p] { return p->chosen < p->rows.size() && !p->rows[p->chosen].uri.empty(); };
    win->act("side-open", [p] { p->open(p->chosen); });
    win->act("side-tab", [p, there] { if (there()) p->win->new_tab(Str(p->rows[p->chosen].uri)); });
    win->act("side-window", [p, there] { if (there()) p->win->finder->open_folder(Str(p->rows[p->chosen].uri), true); });
    win->act("side-eject", [p, there] { if (there() && p->rows[p->chosen].item) eject(p->rows[p->chosen].item, p->win->w); });
    win->act("side-forget", [p, there] { if (there()) model::remove_bookmarks({ p->rows[p->chosen].uri }); });
    win->takes(p->sw, "favorites:///");                      // a folder dropped here becomes a favourite
    p->volumes = own(g_volume_monitor_get());
    for (auto *n : { "mount-added", "mount-removed", "mount-changed", "volume-added", "volume-removed", "volume-changed" }) p->hooks.emplace_back(p->volumes.p, on(p->volumes.p, n, [p] { p->soon(); }));
    Str marks = path_join(g_get_user_config_dir(), "gtk-3.0", "bookmarks");
    p->marks = own(g_file_monitor_file(own(g_file_new_for_path(marks.c_str())), G_FILE_MONITOR_NONE, nullptr, nullptr));
    if (p->marks) p->hooks.emplace_back(p->marks.p, on(p->marks.p, "changed", [p] { p->soon(); }));
    p->refill();
    return s;
}
}
