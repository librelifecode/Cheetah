/* System Preferences.
 *
 * cheetah-preferences [PANE]
 * cheetah-preferences general --add-icon-theme    asks for the address of an icon theme */
#include "preferences.h"
#include "appdb.h"

namespace prefs {
static const Infos &panes();
struct Group { const char *title; Strs idents; };
static const Vec<Group> GROUPS = { { "Personal", { "desktop", "dock", "general", "international", "login", "menubar", "notifications", "screensaver" } },
    { "Hardware", { "bluetooth", "displays", "energy", "keyboard", "mouse", "printers", "sound" } },
    { "Internet & Network", { "network", "sharing", "defaults" } },
    { "System", { "accounts", "datetime", "shortcuts", "software", "access", "windows" } } };
static const std::map<Str, Str> ALIAS = { { "wallpaper", "desktop" }, { "background", "desktop" }, { "appearance", "general" }, { "power", "energy" }, { "date", "datetime" }, { "autostart", "login" }, { "users", "accounts" },
    { "language", "international" }, { "region", "international" }, { "accessibility", "access" }, { "universal-access", "access" }, { "print", "printers" }, { "notify", "notifications" } };
static const int COLS = 8;
static const char *CSS = R"(
.pref-cell { padding: 4px 2px; border-radius: 10px; }
.pref-cell.spot { background-image: radial-gradient(circle, rgba(255,255,255,.95) 30%, rgba(255,255,140,.55) 55%, rgba(255,255,255,0) 75%); }
.pref-group { background-image: linear-gradient(to bottom, rgba(0,0,0,.06), rgba(0,0,0,.02)); border-top: 1px solid rgba(0,0,0,.12); }
)";

static const Infos &panes()
{
    static const Infos all = [] {
        Infos v;
        for (auto &part : { personal_panes(), hardware_panes(), system_panes(), network_panes(), more_panes() }) v.insert(v.end(), part.begin(), part.end());
        return v;
    }();
    return all;
}
static const Info *info(const Str &ident) { for (auto &i : panes()) if (ident == i.ident) return &i; return nullptr; }
static const char *DRAG = "cheetah-pane";

Prefs::Prefs(App *a) : Window(a, "System Preferences", 0, 0, false)
{
    css(CSS);
    act("show-all", [this] { show_grid(); });
    Toolbar *bar = add_toolbar();
    bar->tool("cheetah-preferences", "Show All", [this] { show_grid(); }); bar->space(false, true);
    favs = hbox({}, { .spacing = 2 }); bar->add(favs);
    static const GtkTargetEntry to[] = { { (char *)DRAG, GTK_TARGET_SAME_APP, 0 } };
    gtk_drag_dest_set(favs, GTK_DEST_DEFAULT_ALL, to, 1, GDK_ACTION_COPY);
    on(favs, "drag-data-received", [this](GtkWidget *, GdkDragContext *, int, int, GtkSelectionData *d) {
        guchar *t = gtk_selection_data_get_text(d);
        Str k = t ? (char *)t : "";
        g_free(t);
        Strs ids = fav_ids();
        if (info(k) && !has(ids, k)) { ids.push_back(k); set_favs(ids); }
    });
    size(favs, 60, -1);
    find = mk(GTK_TYPE_SEARCH_ENTRY, { { "placeholder-text", "Search" }, { "width-chars", 16 }, { "valign", GTK_ALIGN_CENTER } });
    on(find, "search-changed", [this] { search(); }); on(find, "activate", [this] { search(true); });
    margins(find, -1, 8, -1, -1);
    bar->add(find, nullptr, true);
    body = hbox({}, { .spacing = 0 }); size(body, 640, -1); pack(box, body, true);
    fill_favs(); watching = conf.watch([this] { fill_favs(); });
    show_grid(); gtk_widget_show_all(box); gtk_widget_show_all(overlay); gtk_widget_show(widget());
    on(w, "key-press-event", [this](GtkWidget *, GdkEventKey *e) {
        if (e->keyval == GDK_KEY_Escape && !now.empty()) { show_grid(); return true; }
        if (e->keyval == GDK_KEY_f && (e->state & GDK_CONTROL_MASK)) { gtk_widget_grab_focus(find); return true; }
        return false;
    });
}

void Prefs::destroyed() { conf.unwatch(watching); stop(anim); }

/* --- the toolbar's own panes */
Strs Prefs::fav_ids()
{
    Strs v;
    for (auto &k : split(conf.text("preferences", "toolbar"), ";")) if (info(k)) v.push_back(k);
    return v;
}
void Prefs::set_favs(const Strs &ids) { conf.set("preferences", "toolbar", join(";", ids)); fill_favs(); }

bool Prefs::context(const GdkEventButton *e, const Items &items)
{
    popup(widget(), items, e);
    return true;
}

void Prefs::fill_favs()
{
    Strs ids = fav_ids();
    if (favs_seen && *favs_seen == ids) return;
    favs_seen = ids;
    clear(favs);
    for (auto &k : ids) {
        const Info *i = info(k);
        BigButton b = big_button(i->icon, i->title, [this, k] { open_pane(k); }, 32);
        on(b.button, "button-press-event", [this, k](GtkWidget *, GdkEventButton *e) {
            if (e->button != 3) return false;
            act_param("unfavourite", [this](Str k) { Strs ids = fav_ids(); std::erase(ids, k); after(0, [me = Keep<Prefs>(this), ids] { if (!me->gone) me->set_favs(ids); }); });
            return context(e, { { "Remove from Toolbar", "win.unfavourite::" + k } });
        });
        pack(favs, b); gtk_widget_show_all(b);
    }
}

/* --- switching panes */
void Prefs::put(GtkWidget *x, const Str &name)
{
    int old_w = gtk_widget_get_allocated_width(body), old_h = gtk_widget_get_allocated_height(body);
    clear(body);
    pack(body, x, true); gtk_widget_show(x); title(name);
    int want_w, want_h;
    gtk_widget_get_preferred_width(x, nullptr, &want_w); gtk_widget_get_preferred_height(x, nullptr, &want_h);
    want_w = std::max(640, want_w);
    stop(anim);
    if (!gtk_widget_get_mapped(widget()) || !conf.flag("appearance", "animations") || old_h <= 1) { size(body, 640, -1); gtk_window_resize(w, 1, 1); return; }
    gtk_widget_set_opacity(x, 0);
    double from = monotonic();
    anim = after(12, [this, x, from, old_w, old_h, want_w, want_h] {
        double k = std::min(1.0, (monotonic() - from) / .18), e = 1 - (1 - k) * (1 - k) * (1 - k);
        size(body, (int)(old_w + (want_w - old_w) * e), (int)(old_h + (want_h - old_h) * e)); gtk_window_resize(w, 1, 1);
        if (k < 1) return true;
        anim = 0; gtk_widget_set_opacity(x, 1); size(body, 640, -1); gtk_window_resize(w, 1, 1);
        return false;
    });
}

void Prefs::show_grid()
{
    now.clear(); pane = nullptr; put(grid(), "System Preferences"); search();
}

void Prefs::open_pane(const Str &ident, bool again)
{
    auto a = ALIAS.find(ident);
    Str k = a == ALIAS.end() ? ident : a->second;
    const Info *i = info(k);
    if (!i) { show_grid(); return; }
    if (now == k && !again) return;
    now = k; cells.clear();
    Pane *p = i->make();
    p->start(this);
    put(p->w, i->title);
    pane = p;
}

/* Open General with its question for an address, unless it is busy with one. */
void Prefs::add_icon_theme()
{
    open_pane("general");
    bool asking = false;
    GList *all = gtk_window_list_toplevels();
    for (GList *l = all; l; l = l->next) asking |= gtk_window_get_transient_for(GTK_WINDOW(l->data)) == w && gtk_widget_get_visible(GTK_WIDGET(l->data));
    g_list_free(all);
    if (pane && !asking) pane->add_icon_theme();
}

void Prefs::search(bool go)
{
    Str t = fold(strip(entry_text(find)));
    if (!t.empty() && !now.empty()) { now.clear(); pane = nullptr; put(grid(), "System Preferences"); }
    Strs wanted = words_of(t);
    GtkWidget *first = nullptr;
    for (auto &c : cells) {
        bool hit = !t.empty() && std::all_of(wanted.begin(), wanted.end(), [&](auto &x) { return has(c.words, x); });
        gtk_widget_set_opacity(c.button, t.empty() || hit ? 1.0 : .3);
        style(c.button, "spot", hit);
        if (hit && !first) first = c.button;
    }
    if (go && first) { set_entry(find, ""); gtk_button_clicked(GTK_BUTTON(first)); }
}

static GtkWidget *picture(const char *name) { return gtk_image_new_from_icon_name(name, GTK_ICON_SIZE_INVALID); }

GtkWidget *Prefs::grid()
{
    GtkWidget *v = vbox({}, { .spacing = 0 });
    margins(v, -1, -1, -1, 10);
    Vec<appdb::Entry> extra;
    for (auto &a : appdb::db().visible()) if (has(split(appdb::categories_of(a), ";"), "Settings") && !appdb::id_of(a).starts_with("org.cheetah.")) extra.push_back(a);
    std::stable_sort(extra.begin(), extra.end(), [](auto &a, auto &b) { return fold(appdb::name_of(a)) < fold(appdb::name_of(b)); });
    cells.clear();
    size_t groups = GROUPS.size() + !extra.empty();
    for (size_t n = 0; n < groups; n++) {
        bool other = n == GROUPS.size();
        GtkWidget *head = hbox({}, { .spacing = 0 });
        if (n) style(head, "pref-group");
        GtkWidget *l = strong(other ? "Other" : GROUPS[n].title); margins(l, 16, -1, 7, 2); pack(head, l);
        pack(v, head);
        GtkWidget *f = mk(GTK_TYPE_GRID, { { "column-homogeneous", true } }); margins(f, 8, 8, -1, 4);
        int i = 0;
        auto attach = [&](GtkWidget *c) { gtk_grid_attach(GTK_GRID(f), c, i % COLS, i / COLS, 1, 1); i++; };
        if (other)
            for (auto &a : extra) {
                GIcon *g = g_app_info_get_icon(a);
                GtkWidget *im = g ? gtk_image_new_from_gicon(g, GTK_ICON_SIZE_INVALID) : picture("preferences-system");
                Str words = fold(appdb::name_of(a)) + " " + fold(join(" ", appdb::keywords_of(a)));
                attach(cell(im, nullptr, appdb::name_of(a), [a] { appdb::launch(a); }, "", words));
            }
        else
            for (auto &k : GROUPS[n].idents) {
                const Info *p = info(k);
                if (!p) continue;
                attach(cell(picture(p->icon), p->icon, p->title, [this, k] { open_pane(k); }, k, fold(Str(p->title) + " " + k + " " + p->keywords)));
            }
        for (; i < COLS;) attach(hbox({}));
        pack(v, f);
    }
    if (extra.size() > 8) {
        GtkWidget *s = scrolled(v, { .h = GTK_POLICY_NEVER }); size(s, -1, 600); gtk_widget_show_all(s);
        return s;
    }
    gtk_widget_show_all(v);
    return v;
}

GtkWidget *Prefs::cell(GtkWidget *image, const char *icon, const Str &name, std::function<void()> fn, const Str &k, const Str &words)
{
    GtkWidget *b = mk(GTK_TYPE_BUTTON, { { "relief", GTK_RELIEF_NONE } });
    style(b, "big-tool pref-cell");
    gtk_image_set_pixel_size(GTK_IMAGE(image), 40);
    GtkWidget *l = mk(GTK_TYPE_LABEL, { { "label", name }, { "justify", GTK_JUSTIFY_CENTER }, { "wrap", true }, { "max-width-chars", 11 }, { "lines", 2 }, { "ellipsize", PANGO_ELLIPSIZE_END }, { "valign", GTK_ALIGN_START } });
    size(l, 74, 28);
    gtk_container_add(GTK_CONTAINER(b), vbox({ image, l }, { .spacing = 3 }));
    on(b, "clicked", [fn] { after(0, fn); });                   // the grid the button is in goes away with it
    if (!k.empty()) {
        static const GtkTargetEntry from[] = { { (char *)DRAG, GTK_TARGET_SAME_APP, 0 } };
        gtk_drag_source_set(b, GDK_BUTTON1_MASK, from, 1, GDK_ACTION_COPY);
        gtk_drag_source_set_icon_name(b, icon);
        on(b, "drag-data-get", [k](GtkWidget *, GdkDragContext *, GtkSelectionData *d) { gtk_selection_data_set_text(d, k.c_str(), -1); });
        on(b, "button-press-event", [this, k](GtkWidget *, GdkEventButton *e) {
            if (e->button != 3) return false;
            act_param("open-pane", [this](Str k) { after(0, [me = Keep<Prefs>(this), k] { if (!me->gone) me->open_pane(k); }); });
            act_param("favourite", [this](Str k) { Strs ids = fav_ids(); if (has(ids, k)) std::erase(ids, k); else ids.push_back(k); set_favs(ids); });
            return context(e, { { "Open", "win.open-pane::" + k }, { has(fav_ids(), k) ? "Remove from Toolbar" : "Add to Toolbar", "win.favourite::" + k } });
        });
    }
    cells.push_back({ b, k, words });
    return b;
}

struct Preferences : App {
    Preferences()
    {
        ident = "org.cheetah.Preferences"; name = "System Preferences"; icon = "cheetah-preferences"; blurb = "Sets the computer up the way you like it."; help_topic = "prefs";
        create(G_APPLICATION_HANDLES_COMMAND_LINE);
    }
    Items menus() override
    {
        Items view{ { "Show All Preferences", "win.show-all", "<Primary>l" } };
        for (auto &g : GROUPS) {
            view.push_back(nullptr);
            for (auto &k : g.idents) if (const Info *i = info(k)) view.push_back({ i->title, "app.pane::" + k });
        }
        return { { "File", Items{ { "Close", "win.close", "<Primary>w" } } },
                 { "Edit", Items{ { "Cut", "win.cut", "<Primary>x" }, { "Copy", "win.copy", "<Primary>c" }, { "Paste", "win.paste", "<Primary>v" }, { "Select All", "win.select-all", "<Primary>a" }, nullptr, { "Find", "app.find", "<Primary>f" } } },
                 { "View", view }, WINDOW, HELP };
    }
    Prefs *window()
    {
        for (auto *x : own_windows()) if (auto *p = dynamic_cast<Prefs *>(x); p && !p->gone) return p;
        return new Prefs(this);
    }
    void actions() override
    {
        act_text("pane", "", [this](Str k) { Prefs *w = window(); w->present(); w->open_pane(k); });
        act("find", [this] { Prefs *w = window(); w->present(); gtk_widget_grab_focus(w->find); });
    }
    int command_line(GApplicationCommandLine *, const Strs &args) override
    {
        Strs a;
        for (auto &x : args) if (!x.starts_with("-")) a.push_back(x);
        Prefs *w = window();
        if (!a.empty()) w->open_pane(a[0]);
        gtk_window_present_with_time(w->w, gtk_get_current_event_time());
        if (has(args, "--add-icon-theme")) w->add_icon_theme();
        return 0;
    }
};
}

PROGRAM(prefs::Preferences)
