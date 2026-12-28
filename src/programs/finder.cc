/* The Finder: the program.  As cheetah/finder/main.py; carry.py is at the top. */
#include "finder.h"

#include <fcntl.h>
#include <unistd.h>

using namespace finder;
static const char *USAGE = "cheetah-finder [FOLDER...]      open windows\n"
                           "cheetah-finder --desktop          run the desktop as well (the session does this)\n"
                           "cheetah-finder --reveal PATH...   show items in their folders\n"
                           "cheetah-finder --trash URI...     move to the Trash, or eject disks\n"
                           "cheetah-finder --empty-trash\n";
static const char *FM = "<node><interface name='org.freedesktop.FileManager1'>"
                        "<method name='ShowFolders'><arg type='as' direction='in'/><arg type='s' direction='in'/></method>"
                        "<method name='ShowItems'><arg type='as' direction='in'/><arg type='s' direction='in'/></method>"
                        "<method name='ShowItemProperties'><arg type='as' direction='in'/><arg type='s' direction='in'/></method></interface></node>";
static const char *PART = "<node><interface name=\"org.cheetah.Part\"><method name=\"Keep\"><arg name=\"busy\" type=\"s\" direction=\"out\"/></method></interface></node>";

/* What this hands over to the Finder that replaces it, when the desktop is reloaded: a file in the folder for running programs, which nobody else can read. */
static Str carried() { return path_join(g_get_user_runtime_dir(), "cheetah-reload", "finder"); }

static void put_away(const Json &what)
{
    make_dirs(dir_name(carried()), 0700);
    int fd = open(carried().c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (fd < 0) file_error(errno, carried());
    Str s = Json::object({ { "when", now() }, { "what", what } }).dump(-1, true);
    bool ok = write(fd, s.data(), s.size()) == (ssize_t)s.size();
    close(fd);
    if (!ok) file_error(EIO, carried());
}

static Json take_back()                                     // what was put there, once
{
    try {
        Json d = Json::parse(read_file(carried()));
        unlink(carried().c_str());
        double old = now() - d["when"].real();
        if (d["when"].number() && 0 <= old && old < 60) return d["what"];         // anything older is from a reload that came to nothing
    } catch (const Trouble &) {}
    return {};
}

Finder::Finder() { ident = "org.cheetah.Finder"; name = "Finder"; icon = "cheetah-finder"; blurb = "Windows, disks and the desktop."; help_topic = "finder"; has_preferences = true; create(G_APPLICATION_HANDLES_COMMAND_LINE); }

Items Finder::menus()
{
    return {
        { "File", Items{ { "New Finder Window", "app.new-window", "<Primary>n" }, { "New Tab", "win.new-tab", "<Primary>t" }, { "New Folder", "win.new-folder", "<Primary><Shift>n" }, { "Open", "win.open", "<Primary>o" }, { "Open With", G_MENU_MODEL(ow.p) }, { "Close Window", "win.close", "<Primary>w" }, nullptr,
                         { "Quick Look", "win.quick-look", "<Primary>y" }, { "Show Info", "win.info", "<Primary>i" }, nullptr, { "Duplicate", "win.duplicate", "<Primary>d" }, { "Make Alias", "win.alias", "<Primary>l" }, { "Show Original", "win.original", "<Primary>r" }, { "Rename…", "win.rename" },
                         { "Add to Favorites", "win.favorite", "<Primary><Shift>t" }, nullptr, { "Compress", "win.compress" }, { "Compress…", "win.compress-options" }, { "Expand", "win.extract" }, { "Show Contents", "win.show-contents", "<Primary><Shift>o" }, nullptr, { "Put Back", "win.put-back" },
                         { "Move to Trash", "win.trash", "<Primary>BackSpace" }, { "Eject", "win.eject", "<Primary>e" }, nullptr, { "Find…", "app.find", "<Primary>f" }, { "Filter This Folder", "win.filter", "<Primary><Shift>f" } } },
        { "Edit", Items{ { "Undo", "win.undo", "<Primary>z" }, { "Redo", "win.redo", "<Primary><Shift>z" }, nullptr, { "Cut", "win.cut", "<Primary>x" }, { "Copy", "win.copy", "<Primary>c" }, { "Paste", "win.paste", "<Primary>v" }, { "Select All", "win.select-all", "<Primary>a" }, nullptr,
                         { "Copy Path", "win.copy-path", "<Primary><Shift>c" } } },
        { "View", Items{ { "as Icons", "win.view::icon", "<Primary>1" }, { "as List", "win.view::list", "<Primary>2" }, { "as Columns", "win.view::column", "<Primary>3" }, nullptr, { "Clean Up", "win.clean-up" },
                         { "Arrange", Items{ { "by Name", "win.sort::name" }, { "by Date Modified", "win.sort::date" }, { "by Size", "win.sort::size" }, { "by Kind", "win.sort::kind" } } }, { "Show Hidden Items", "win.hidden", "<Primary>h" }, nullptr,
                         { "Hide or Show Toolbar", "win.toggle-toolbar", "<Primary>b" }, { "Show Sidebar", "win.sidebar", "<Primary><Alt>s" }, { "Reload", "win.reload", "F5" }, { "Show View Options", "win.view-options", "<Primary>j" } } },
        { "Go", Items{ { "Back", "win.back", "<Alt>Left" }, { "Forward", "win.forward", "<Alt>Right" }, { "Enclosing Folder", "win.up", "<Alt>Up" }, nullptr, { "Computer", "app.go::computer:///", "<Primary><Alt>c" }, { "Home", "app.go::home", "<Primary><Alt>h" },
                       { "Favorites", "app.go::favorites:///", "<Primary><Alt>f" }, { "Applications", "app.go::applications:///", "<Primary><Alt>a" }, { "Network", "app.go::network:///" }, { "Trash", "app.go::trash:///" }, nullptr, { "Recent Folders", G_MENU_MODEL(recents.p) }, nullptr,
                       { "Go to Folder…", "win.go-to", "<Primary><Shift>g" }, { "Connect to Server…", "win.connect", "<Primary>k" } } },
        WINDOW, HELP };
}

void Finder::actions()
{
    act("new-window", [this] { new_window(); });
    act("empty-trash", [this] { empty_trash(nullptr); });
    act("find", [this] {
        Finding *f = front();
        Strs a{ "cheetah-sherlock" };
        if (Str p = take(g_file_get_path(model::file_for(f ? f->here() : uri_of(home())))); !p.empty()) a.push_back(p);
        spawn(a);
    });
    act("clear-recent", [this] { places.clear(); fill_recents(); });
    act_param("go", [this](Str where) { go(where); });
}

void Finder::startup()
{
    const char *open[] = { "<Primary>o", "<Alt>Down", "<Primary>Down", nullptr }, *up[] = { "<Alt>Up", "<Primary>Up", nullptr };
    gtk_application_set_accels_for_action(app, "win.open", open);
    gtk_application_set_accels_for_action(app, "win.up", up);
    ops::history.listeners.push_back([this] { for (auto *w : findings()) w->update_undo(); });
    serve();
}

/* Lets browsers and other programs say "show this in its folder". */
void Finder::serve()
{
    GDBusConnection *b = bus();
    if (!b) return;
    static const GDBusInterfaceVTable files = { [](GDBusConnection *, const char *, const char *, const char *, const char *method, GVariant *args, GDBusMethodInvocation *inv, gpointer p) {
        auto *me = (Finder *)p;
        Strs uris;
        const char **v;
        g_variant_get(args, "(^a&s&s)", &v, nullptr);
        for (const char **u = v; *u; u++) uris.push_back(*u);
        g_free(v);
        Str m = method;
        if (m == "ShowFolders") for (auto &u : uris) me->open_folder(u);
        else if (m == "ShowItems") me->reveal(uris);
        else for (auto &u : uris) if (One i = item_for(u)) show_info(me, i);
        g_dbus_method_invocation_return_value(inv, nullptr);
    }, nullptr, nullptr, {} };
    static const GDBusInterfaceVTable part = { [](GDBusConnection *, const char *, const char *, const char *, const char *, GVariant *, GDBusMethodInvocation *inv, gpointer p) {
        Str busy;
        try { busy = ((Finder *)p)->keep(); } catch (const std::exception &e) { printf("keeping things for the reload: %s\n", e.what()); }        // a reload that forgets something is better than none
        g_dbus_method_invocation_return_value(inv, g_variant_new("(s)", busy.c_str()));
    }, nullptr, nullptr, {} };
    auto offer = [&](const char *path, const char *xml, const GDBusInterfaceVTable *t) {
        GDBusNodeInfo *n = g_dbus_node_info_new_for_xml(xml, nullptr);
        g_dbus_connection_register_object(b, path, n->interfaces[0], t, this, nullptr, nullptr);
        g_dbus_node_info_unref(n);
    };
    offer("/org/freedesktop/FileManager1", FM, &files);
    offer("/org/cheetah/Finder", PART, &part);
    g_bus_own_name_on_connection(b, "org.freedesktop.FileManager1", GBusNameOwnerFlags(G_BUS_NAME_OWNER_FLAGS_ALLOW_REPLACEMENT | G_BUS_NAME_OWNER_FLAGS_REPLACE), nullptr, nullptr, nullptr, nullptr);
}

int Finder::command_line(GApplicationCommandLine *cl, const Strs &a)
{
    const char *c = g_application_command_line_get_cwd(cl);
    Str cwd = c ? c : "/", first = a.empty() ? "" : a[0];
    Strs rest;
    for (auto &x : a) rest.push_back(has(x, "://") ? x : take(g_file_get_uri(model::file_for(path_join(cwd, expand_home(x))))));
    Strs after_first(rest.begin() + (rest.empty() ? 0 : 1), rest.end());
    if (first == "--desktop") start_desktop();
    else if (first == "--empty-trash") empty_trash(nullptr);
    else if (first == "--trash") trash(after_first);
    else if (first == "--reveal") reveal(after_first);
    else if (first == "--new-window" || a.empty()) new_window();
    else if (first == "--help" || first == "-h") g_application_command_line_print_literal(cl, USAGE);
    else for (auto &u : rest) { if (model::scheme(u) == "file" && is_file(path_of_uri(u))) reveal({ u }); else open_folder(u); }
    return 0;
}

/* --- windows */
Vec<Finding *> Finder::findings() { Vec<Finding *> v; for (auto *w : own_windows()) if (auto *f = dynamic_cast<Finding *>(w); f && !f->gone) v.push_back(f); return v; }
Vec<FinderWindow *> Finder::browsers() { Vec<FinderWindow *> v; for (auto *w : findings()) if (auto *f = dynamic_cast<FinderWindow *>(w)) v.push_back(f); return v; }
Finding *Finder::front() { GtkWindow *w = active(); return w ? dynamic_cast<Finding *>(Win::of(w)) : nullptr; }

void Finder::start_desktop()
{
    if (desktop) return;
    g_application_hold(G_APPLICATION(app));
    desktop = new Desktop(this);
    desktop->hold();
    for (auto &d : take_back().list) if (d["place"].is(Json::TEXT) && d["size"].list.size() == 2) new FinderWindow(this, d["place"].text(), &d);
}

Str Finder::keep()
{
    if (!ops::running.empty()) return "The Finder is still copying, moving or deleting something. Wait until it is done, or stop it, and try again.";
    auto order = x11::longs(x11::root(), "_NET_CLIENT_LIST_STACKING");
    auto depth = [&](FinderWindow *w) { if (order) for (size_t n = 0; n < order->size(); n++) if ((*order)[n] == w->xid()) return (int)n; return -1; };
    auto all = browsers();
    std::stable_sort(all.begin(), all.end(), [&](auto *a, auto *b) { return depth(a) < depth(b); });
    Json what = Json::array();
    for (auto *w : all) what.list.push_back(w->keep());
    put_away(what);
    return "";
}

Str Finder::first_place()
{
    Str w = conf.text("finder", "new_window");
    if (w == "computer") return "computer:///";
    if (w == "desktop" && desktop) return desktop->here();
    if (w == "home" || w == "desktop") return uri_of(home());
    return take(g_file_get_uri(model::file_for(w)));
}
void Finder::new_window() { open_folder(first_place(), true); }

FinderWindow *Finder::open_folder(const Str &uri, bool fresh)
{
    FinderWindow *w = nullptr;
    if (!fresh) for (auto *x : browsers()) if (rstrip(x->here(), "/") == rstrip(uri, "/")) { w = x; break; }
    if (!w) w = new FinderWindow(this, uri);
    gtk_window_present_with_time(w->w, gtk_get_current_event_time());
    return w;
}

void Finder::go(const Str &where)
{
    Str uri = where == "home" ? uri_of(home()) : where;
    if (auto *w = dynamic_cast<FinderWindow *>(front())) w->go_to(uri); else open_folder(uri);
}

void Finder::reveal(const Strs &uris)
{
    Vec<std::pair<Str, Strs>> by;
    for (auto &u : uris) {
        auto f = model::file_for(u), p = own(g_file_get_parent(f));
        Str folder = take(g_file_get_uri(p ? p : f));
        auto i = std::find_if(by.begin(), by.end(), [&](auto &x) { return x.first == folder; });
        if (i == by.end()) i = by.insert(by.end(), { folder, {} });
        i->second.push_back(take(g_file_get_uri(f)));
    }
    for (auto &[folder, kids] : by) open_folder(folder)->select_later(kids);
}

void Finder::trash(const Strs &uris)
{
    if (desktop) { desktop->trash(uris); return; }
    g_application_hold(G_APPLICATION(app));
    ops::trash(uris, nullptr, [this](const Strs &) { g_application_release(G_APPLICATION(app)); });
}

void Finder::empty_trash(ops::Owner parent)
{
    g_application_hold(G_APPLICATION(app));
    ops::empty_trash(parent, true, [this] { g_application_release(G_APPLICATION(app)); });
}

void Finder::act_quit()
{
    Vec<Keep<FinderWindow>> all;
    for (auto *w : browsers()) all.push_back(w);
    for (auto &w : all) w->destroy();
    if (!desktop) g_application_quit(G_APPLICATION(app));
}

void Finder::quick_look(Finding *w) { if (!look) { look = QuickLook::make(this); look->hold(); } look->toggle(w); }
void Finder::window_gone(Finding *w) { if (look) look->host_gone(w); if (!active() && desktop) update_open_with(desktop); }

/* --- menus that follow the selection */
void Finder::selection_changed(Finding *w) { if (look) look->follow(w); if (active() == w->w) update_open_with(w); }

void Finder::update_open_with(Finding *w)
{
    List its = w->items();
    Ref<GMenu> m;
    if (!its.empty() && std::none_of(its.begin(), its.end(), [](auto &i) { return i->is_dir; })) m = open_with_menu(its);
    g_menu_remove_all(ow);
    if (m) g_menu_append_section(ow, nullptr, G_MENU_MODEL(m.p)); else g_menu_append(ow, "No Selection", "win.none");
}

void Finder::redraw() { for (auto *w : findings()) w->redraw(); }

void Finder::remember_place(const Str &uri)
{
    if (!places.empty() && places[0] == uri) return;
    Str u = uri;
    std::erase(places, u);
    if (places.size() > 9) places.resize(9);
    places.insert(places.begin(), u);
    fill_recents();
}

void Finder::fill_recents()
{
    g_menu_remove_all(recents);
    auto sec = own(g_menu_new());
    for (size_t n = 1; n < places.size(); n++) {
        auto it = own(g_menu_item_new(swap_all(model::title_of(places[n]), "_", "__").c_str(), nullptr));
        g_menu_item_set_action_and_target_value(it, "app.go", g_variant_new_string(places[n].c_str()));
        if (auto icon = model::icon_of(places[n])) g_menu_item_set_icon(it, icon);
        g_menu_append_item(sec, it);
    }
    g_menu_append_section(recents, nullptr, G_MENU_MODEL(sec.p));
    g_menu_append_section(recents, nullptr, G_MENU_MODEL(build_menu({ { "Clear Menu", "app.clear-recent" } }).p));
}

/* --- preferences */
void Finder::act_preferences()
{
    if (prefs) { gtk_window_present(GTK_WINDOW(prefs)); return; }
    prefs = mk(GTK_TYPE_WINDOW, { { "title", "Finder Preferences" }, { "resizable", false } });
    gtk_application_add_window(app, GTK_WINDOW(prefs));
    auto check = [](const char *text, const char *g, const char *k) {
        GtkWidget *c = mk(GTK_TYPE_CHECK_BUTTON, { { "label", text }, { "active", conf.flag(g, k) } });
        on(c, "toggled", [g, k](GtkWidget *b) { conf.set(g, k, (bool)gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(b))); });
        gtk_widget_set_margin_start(c, 14);
        return c;
    };
    Vec<GtkWidget *> r;
    for (auto &[v, t] : { std::pair("home", "Home"), { "computer", "Computer" }, { "desktop", "Desktop" } }) {
        GtkWidget *b = gtk_radio_button_new_with_label_from_widget(r.empty() ? nullptr : GTK_RADIO_BUTTON(r[0]), t);
        gtk_widget_set_margin_start(b, 14);
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(b), conf.text("finder", "new_window") == v);
        on(b, "toggled", [v = v](GtkWidget *b) { if (gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(b))) conf.set("finder", "new_window", v); });
        r.push_back(b);
    }
    auto line = [] { return gtk_separator_new(GTK_ORIENTATION_HORIZONTAL); };
    GtkWidget *v = vbox({ label("Show these items on the Desktop:"), check("Hard disks and other disks", "desktop", "show_disks"), check("Home folder", "desktop", "show_home"), line(),
                          label("New Finder window shows:"), r[0], r[1], r[2], line(),
                          check("Show the sidebar", "finder", "sidebar"), check("Folders before documents", "finder", "folders_first"), check("Show hidden items", "finder", "show_hidden"), check("Open items with a single click", "desktop", "single_click"), line(),
                          check("Show warning before emptying the Trash", "finder", "confirm_trash"), check("Show warning before deleting without the Trash", "finder", "confirm_delete") }, { .spacing = 7, .margin = 20 });
    gtk_container_add(GTK_CONTAINER(prefs), v);
    on(prefs, "destroy", [this] { prefs = nullptr; });
    on(prefs, "key-press-event", [](GtkWidget *x, GdkEventKey *e) { if (e->keyval != GDK_KEY_Escape) return false; gtk_widget_destroy(x); return true; });
    gtk_widget_show_all(prefs);
}

PROGRAM(Finder)
