/* The welcome window: a short tour, a few choices and the update notes.  The session opens it when Cheetah starts. */
#include "ui.h"
#include "iconthemes.h"

/* Other people's work, fetched when the button is pressed and never part of Cheetah */
static const Str THEME = "https://github.com/B00merang-Artwork/Mac-OS-X-Cheetah", THEME_NAME = "Mac OS X Cheetah", THEME_BY = "B00merang Artwork";
static const struct { const char *icon, *title, *text; } TOUR[] = {
    { "pref-menubar", "The menu bar", "It belongs to the program in front. The paw at the left leads to System Preferences, recent items and Log Out." },
    { "pref-dock", "The Dock", "Click to open or switch programs. Drag programs, folders and files in to keep them, and drag them off to remove them." },
    { "cheetah-launchpad", "Launchpad", "Press F4 to see every program. Type to search." },
    { "cheetah-sherlock", "Quick search", "Press Super+Space to open a program or file, or to work out a sum. Super is the key with the Windows logo." },
    { "cheetah-finder", "Finder", "Press Super+E for your files, and Space to look at one without opening it." } };
static const int WIDTH = 580, HEIGHT = 330;
static const char *CSS = R"(
.welcome-tab { padding: 3px 10px; border-radius: 8px; }
.welcome-tab:checked { background-image: none; background-color: alpha(currentColor, .13); }
)";

using Notes = Vec<std::pair<Str, Strs>>;
/* The update notes as {heading, {change, ...}}, the newest first. */
static Notes notes(const Str &path = "")
{
    Notes out;
    Strs lines;
    try { lines = lines_of(read_file(path.empty() ? data_path("updates.md") : path)); } catch (const Trouble &) { return out; }
    for (auto &l : lines) {
        if (g_str_has_prefix(l.c_str(), "## ")) out.push_back({ strip(l.substr(3)), {} });
        else if (!out.empty() && g_str_has_prefix(l.c_str(), "- ")) out.back().second.push_back(strip(l.substr(2)));
        else if (!out.empty() && !out.back().second.empty() && !strip(l).empty()) out.back().second.back() += " " + strip(l);
    }
    return out;
}

/* After an update the notes come first; the very first time, the welcome does. */
static const char *first_page(const Str &latest, const Str &seen) { return !seen.empty() && !latest.empty() && latest != seen ? "new" : "welcome"; }

/* The desktop picture that goes with the accent, with the name on it. */
struct Banner {
    GtkWidget *w = mk(GTK_TYPE_DRAWING_AREA);
    std::optional<std::tuple<Str, int, int>> made;
    Surface shown;
    double tall = 0;

    Banner() { gtk_widget_set_size_request(w, WIDTH, 170); on(w, "draw", [this](GtkWidget *, cairo_t *cr) { paint(cr); }); }

    void picture(int k, int wide)
    {
        std::tuple<Str, int, int> want{ accent().name, k, wide };
        if (made == want) return;
        auto pb = own(gdk_pixbuf_new_from_file_at_scale(data_path("wallpapers/" + accent().picture()).c_str(), wide * k, -1, true, nullptr));
        made = want; shown = pb ? Surface(gdk_cairo_surface_create_from_pixbuf(pb, k, nullptr)) : Surface(); tall = pb ? (double)gdk_pixbuf_get_height(pb) / k : 0;
    }

    void paint(cairo_t *cr)
    {
        int W = gtk_widget_get_allocated_width(w), H = gtk_widget_get_allocated_height(w), k = gtk_widget_get_scale_factor(w);
        picture(k, W);
        rounded(cr, 0, 0, W, H, 8); cairo_clip(cr);
        cairo_set_source_rgb(cr, .18, .36, .62); cairo_paint(cr);
        if (shown) { cairo_set_source_surface(cr, shown, 0, (H - tall) / 2); cairo_paint(cr); }
        { Gradient g(0, 0, 0, H); g.stop(0, 0, 0, 0, .05).stop(1, 0, 0, 0, .3).use(cr); cairo_paint(cr); }
        auto info = own(gtk_icon_theme_lookup_icon_for_scale(gtk_icon_theme_get_default(), "cheetah", 112, k, GTK_ICON_LOOKUP_FORCE_SIZE));
        Surface icon(info ? gtk_icon_info_load_surface(info, nullptr, nullptr) : nullptr);
        if (icon) { cairo_set_source_surface(cr, icon, 30, (H - 112) / 2.); cairo_paint(cr); }
        auto t = own(gtk_widget_create_pango_layout(w, ""));
        pango_layout_set_markup(t, fmt("<span size='24pt' weight='bold'>Welcome to Cheetah</span>\n<span size='11pt'>Version %s</span>", markup(VERSION_TEXT)).c_str(), -1);
        int high;
        pango_layout_get_pixel_size(t, nullptr, &high);
        double y = (H - high) / 2.;
        cairo_move_to(cr, 168, y + 1.5); cairo_set_source_rgba(cr, 0, 0, 0, .45); pango_cairo_show_layout(cr, t);
        cairo_move_to(cr, 168, y); cairo_set_source_rgba(cr, 1, 1, 1, 1); pango_cairo_show_layout(cr, t);
    }
};

struct Welcome : Window {
    Banner banner;
    Keep<iconthemes::Fetch> fetching;
    Vec<std::function<void()>> syncs;
    bool busy = false;
    int watch;
    Vec<std::pair<Str, GtkWidget *>> tabs;
    Notes notes = ::notes();
    GtkWidget *stack, *startup, *next, *get_theme, *told;

    explicit Welcome(App *app) : Window(app, "Welcome to Cheetah", 0, 0, false)
    {
        css(CSS);
        gtk_window_set_position(w, GTK_WIN_POS_CENTER);
        Toolbar *bar = add_toolbar();
        stack = mk(GTK_TYPE_STACK, { { "transition-type", conf.flag("appearance", "animations") ? GTK_STACK_TRANSITION_TYPE_SLIDE_LEFT_RIGHT : GTK_STACK_TRANSITION_TYPE_NONE } });
        tab(bar, "welcome", "cheetah", "Welcome", hello()); tab(bar, "tour", "cheetah-help-viewer", "Getting Around", tour());
        tab(bar, "yours", "pref-general", "Make It Yours", yours()); tab(bar, "new", "pref-software", "What's New", news());
        margins(stack, 22, 22, 18, -1);
        pack(box, stack, true);
        pack(box, mk(GTK_TYPE_SEPARATOR, { { "margin-top", 12 } }));
        startup = mk(GTK_TYPE_CHECK_BUTTON, { { "label", "Open this window when Cheetah starts" } });
        bind([this] { gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(startup), conf.flag("welcome", "startup")); });
        on(startup, "toggled", [this] { put("welcome", "startup", (bool)gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(startup))); });
        next = button("Continue", [this] { go_on(); }, true, 90);
        GtkWidget *foot = hbox({ startup, nullptr, next }, { .margin = 12 }); margins(foot, 10, 10, -1, -1);
        pack(box, foot);
        watch = conf.watch([this] { sync(); });
        on(w, "key-press-event", [this](GtkWidget *, GdkEventKey *e) { if (e->keyval != GDK_KEY_Escape) return false; act_close(); return true; });
        Str latest = notes.empty() ? "" : notes[0].first, seen = conf.text("welcome", "seen");
        show_all(); select(first_page(latest, seen)); gtk_widget_grab_default(next); gtk_widget_grab_focus(next);
        if (!latest.empty() && latest != seen) conf.set("welcome", "seen", latest);
    }
    void destroyed() override { conf.unwatch(watch); if (fetching) fetching->stop(); }

    void tab(Toolbar *bar, const char *key, const char *icon, const char *title, GtkWidget *page)
    {
        gtk_widget_set_size_request(page, WIDTH, HEIGHT); gtk_stack_add_named(GTK_STACK(stack), page, key);
        GtkWidget *b = gtk_radio_button_new_from_widget(tabs.empty() ? nullptr : GTK_RADIO_BUTTON(tabs[0].second));
        gtk_toggle_button_set_mode(GTK_TOGGLE_BUTTON(b), false); gtk_button_set_relief(GTK_BUTTON(b), GTK_RELIEF_NONE); gtk_widget_set_can_focus(b, false);
        gtk_container_add(GTK_CONTAINER(b), vbox({ themed_icon(icon, 32), label(title, "", { .x = .5 }) }, { .spacing = 2 }));
        style(b, "big-tool welcome-tab");
        on(b, "toggled", [this, b, k = Str(key)] { if (gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(b))) show_page(k); }); bar->add(b); tabs.push_back({ key, b });
    }

    /* --- settings */
    void bind(std::function<void()> fn) { fn(); syncs.push_back(std::move(fn)); }
    void sync() { busy = true; for (auto &f : syncs) f(); busy = false; }       // the file changed, perhaps by another program
    template <class T> void put(const char *group, const char *key, const T &value) { if (!busy) conf.set(group, key, value); }

    /* --- pages */
    void select(const Str &key) { for (auto &[k, b] : tabs) if (k == key) gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(b), true); show_page(key); }
    void show_page(const Str &key) { gtk_stack_set_visible_child_name(GTK_STACK(stack), key.c_str()); gtk_button_set_label(GTK_BUTTON(next), key == tabs.back().first ? "Done" : "Continue"); }
    Str page() { const char *n = gtk_stack_get_visible_child_name(GTK_STACK(stack)); return n ? n : ""; }

    void go_on()
    {
        size_t n = 0;
        while (n < tabs.size() && tabs[n].first != page()) n++;
        if (++n < tabs.size()) select(tabs[n].first); else act_close();
    }

    GtkWidget *hello()
    {
        return vbox({ banner.w, label("Your desktop is ready.", "aqua-strong"),
                      label("The next pages show you around, let you choose how things look, and tell you what is new in this version. You can open this window again at any time from the paw menu.", "", { .wrap = true, .max = 78 }),
                      hbox({ button("Cheetah Help", [] { open_help(); }), button("System Preferences…", [] { spawn({ "cheetah-preferences" }); }), nullptr }) }, { .spacing = 12 });
    }

    GtkWidget *tour()
    {
        Kids rows;
        for (auto &t : TOUR) {
            GtkWidget *v = vbox({ label(t.title, "aqua-strong"), label(t.text, "", { .wrap = true, .max = 68 }) }, { .spacing = 1 });
            gtk_widget_set_valign(v, GTK_ALIGN_CENTER); rows.push_back(hbox({ themed_icon(t.icon, 44), X(v) }, { .spacing = 14 }));
        }
        return vbox(rows, { .spacing = 14 });
    }

    GtkWidget *radios(const char *key, const Vec<std::pair<bool, const char *>> &rows)
    {
        Vec<std::pair<bool, GtkWidget *>> out;
        Kids kids;
        for (auto &[v, t] : rows) { out.push_back({ v, gtk_radio_button_new_with_label_from_widget(out.empty() ? nullptr : GTK_RADIO_BUTTON(out[0].second), t) }); kids.push_back(out.back().second); }
        bind([out, key] { for (auto &[v, b] : out) if (v == conf.flag("appearance", key)) gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(b), true); });
        for (auto &[v, b] : out) on(b, "toggled", [this, key, v = v, b = b] { if (gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(b))) put("appearance", key, v); });
        return hbox(kids, { .spacing = 14 });
    }

    GtkWidget *colours()
    {
        GtkWidget *c = mk(GTK_TYPE_COMBO_BOX_TEXT);
        for (auto &a : ACCENTS) gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(c), a.name, a.title);
        bind([c] { if (!gtk_combo_box_set_active_id(GTK_COMBO_BOX(c), conf.text("appearance", "accent").c_str())) gtk_combo_box_set_active_id(GTK_COMBO_BOX(c), "blue"); });
        on(c, "changed", [this, c] { const char *id = gtk_combo_box_get_active_id(GTK_COMBO_BOX(c)); put("appearance", "accent", id ? id : ""); });
        return hbox({ c, nullptr });
    }

    GtkWidget *yours()
    {
        auto pane = [](const char *text, const char *k) { return button(text, [k] { spawn({ "cheetah-preferences", k }); }); };
        get_theme = button("", [this] { theme_pressed(); });
        told = label("", "aqua-small", { .wrap = true, .max = 62 }); gtk_widget_set_size_request(told, -1, 34); gtk_widget_set_valign(told, GTK_ALIGN_START); gtk_label_set_yalign(GTK_LABEL(told), 0);
        bind([this] { show_theme(); });
        GtkWidget *g = mk(GTK_TYPE_GRID, { { "column-spacing", 14 }, { "row-spacing", 14 }, { "halign", GTK_ALIGN_CENTER }, { "valign", GTK_ALIGN_CENTER } });
        int n = 0;
        auto row = [&](const char *text, GtkWidget *x) {
            GtkWidget *l = label(text, "aqua-strong", { .x = 1 }); gtk_widget_set_valign(l, GTK_ALIGN_START); gtk_widget_set_margin_top(l, n > 1 ? 4 : 0); gtk_grid_attach(GTK_GRID(g), l, 0, n, 1, 1); gtk_grid_attach(GTK_GRID(g), x, 1, n++, 1, 1);
        };
        row("Look:", radios("dark", { { false, "Light" }, { true, "Dark" } })); row("Colour:", colours());
        row("Desktop:", hbox({ pane("Desktop Picture…", "desktop"), pane("Dock…", "dock"), pane("Menu Bar…", "menubar") }));
        row("Icons:", vbox({ hbox({ get_theme, button("Add Icon Theme…", [] { spawn({ "cheetah-preferences", "general", "--add-icon-theme" }); }) }), told }, { .spacing = 6 }));
        return g;
    }

    GtkWidget *news()
    {
        GtkWidget *v = vbox({}, { .spacing = 4, .margin = 14 });
        for (size_t n = 0; n < notes.size(); n++) {
            GtkWidget *h = label(notes[n].first, "aqua-strong"); gtk_widget_set_margin_top(h, n ? 12 : 0); pack(v, h);
            for (auto &c : notes[n].second) { GtkWidget *dot = label("•"); gtk_widget_set_valign(dot, GTK_ALIGN_START); pack(v, hbox({ dot, X(label(c, "", { .wrap = true, .max = 70 })) }, { .spacing = 7 })); }
        }
        if (notes.empty()) pack(v, label("There are no update notes."));
        return scrolled(v, { .h = GTK_POLICY_NEVER, .frame = true });
    }

    /* --- the icon theme */
    std::pair<bool, Str> theme_now()                        // whether the theme is in use, and the id under which it is installed
    {
        auto a = iconthemes::parse(THEME);
        Str store = iconthemes::store_name(a.owner, a.name), now = conf.text("appearance", "icon_theme");
        if (iconthemes::store_of(now) == store) return { true, now };
        Strs all = iconthemes::installed(store);
        return { false, all.empty() ? Str() : *std::min_element(all.begin(), all.end()) };
    }

    void show_theme()
    {
        if (fetching) return;                               // the button says Stop, and the line how far it is
        auto [used, have] = theme_now();
        gtk_button_set_label(GTK_BUTTON(get_theme), (used ? Str("Use Cheetah's Own Icons") : fmt(have.empty() ? "Download %s Icons" : "Use %s Icons", THEME_NAME)).c_str());
        set_label(told, used ? fmt("The %s icons by %s are in use.", THEME_NAME, THEME_BY) : fmt("By %s, from GitHub. They are not part of Cheetah, and their page states no licence.", THEME_BY));
    }

    void theme_pressed()
    {
        if (fetching) { fetching->stop(); return; }
        auto [used, have] = theme_now();
        if (used || !have.empty()) { conf.set("appearance", "icon_theme", used ? Str("Cheetah") : have); show_theme(); return; }
        Keep<Welcome> me(this);
        fetching = iconthemes::Fetch::start(THEME, [me](Str t) { if (!me->gone) set_label(me->told, t); }, [me](Str ident, Str trouble) { me->fetched(ident, trouble); });
        gtk_button_set_label(GTK_BUTTON(get_theme), "Stop");
    }

    void fetched(const Str &ident, const Str &trouble)
    {
        fetching = {};
        if (gone) return;
        if (!ident.empty()) conf.set("appearance", "icon_theme", ident);
        show_theme();
        if (!trouble.empty()) alert(this, "The icons were not downloaded.", trouble, { .buttons = { "Cancel", "Try Again" } }, [me = Keep<Welcome>(this)](Str b) { if (b == "Try Again" && !me->gone) me->theme_pressed(); });
    }
};

struct WelcomeApp : App {
    WelcomeApp(int flags = G_APPLICATION_DEFAULT_FLAGS) { ident = "org.cheetah.Welcome"; name = "Welcome"; icon = "cheetah"; blurb = "Shows you around, and tells you what is new."; create(flags); }
    void activate() override
    {
        for (auto *x : own_windows()) if (auto *v = dynamic_cast<Welcome *>(x)) { v->present(); return; }
        (new Welcome(this))->present();
    }
};

PROGRAM(WelcomeApp)
