/* General, Desktop, Dock, Menu Bar, Screen Saver and Login Items. */
#include "preferences.h"
#include "autostart.h"
#include "iconthemes.h"
#include "wallpaper.h"

#include <csignal>

namespace prefs {
/* Icon or cursor themes that are installed: (folder, name). */
static Rows themes(bool cursor)
{
    std::map<Str, Str> out;
    Strs dirs = { expand_home("~/.icons"), path_join(g_get_user_data_dir(), "icons") };
    for (auto *x = g_get_system_data_dirs(); *x; x++) dirs.push_back(path_join(*x, "icons"));
    for (auto &d : dirs)
        for (auto &k : list_dir(d)) {
            if (k[0] == '.' || out.count(k) || k == "hicolor" || k == "default" || k == "locolor") continue;
            Str p = path_join(d, k), name = k;
            bool ok = cursor && is_dir(path_join(p, "cursors"));
            std::unique_ptr<GKeyFile, decltype(&g_key_file_unref)> f(g_key_file_new(), g_key_file_unref);
            if (g_key_file_load_from_file(f.get(), path_join(p, "index.theme").c_str(), G_KEY_FILE_NONE, nullptr)) {
                if (char *n = g_key_file_get_string(f.get(), "Icon Theme", "Name", nullptr)) {
                    name = take(n);
                    if (!cursor) ok = !take(g_key_file_get_string(f.get(), "Icon Theme", "Directories", nullptr)).empty() && !g_key_file_has_key(f.get(), "Icon Theme", "Hidden", nullptr);
                }
            }
            if (ok) out[k] = name;
        }
    Rows v(out.begin(), out.end());
    std::stable_sort(v.begin(), v.end(), [](auto &a, auto &b) { return fold(a.second) < fold(b.second); });
    return v;
}

struct General : Pane {
    GtkWidget *icons, *add_theme, *drop_theme, *told;
    Rows icon_rows;
    Keep<iconthemes::Fetch> fetching;

    void build() override
    {
        Rows accents;
        for (auto &a : ACCENTS) accents.emplace_back(a.name, a.title);
        form();
        row("Appearance:", { pop("appearance", "accent", accents) }, "For buttons, menus and window controls");
        row("Look:", { radios("appearance", "dark", { { "false", "Light" }, { "true", "Dark" } }) }, "Dark windows, menus and lists; the gel buttons stay");
        row(nullptr, { check("appearance", "pinstripes", "Show fine lines on windows, menus and the Dock") });
        icon_rows = themes(false);
        icons = pop("appearance", "icon_theme", icon_rows);
        add_theme = button("Add…", [this] { ask_theme(""); }); drop_theme = button("Remove…", [this] { ask_remove(); });
        row("Icons:", { icons, add_theme, drop_theme });
        told = small(""); gtk_widget_set_no_show_all(told, true);
        row(nullptr, { told });
        follow(drop_theme, [this] { sync_theme(); });
        Rows cursors = { { "default", "Standard" } };
        for (auto &t : themes(true)) cursors.push_back(t);
        row("Pointer:", { pop("appearance", "cursor_theme", cursors), pop("appearance", "cursor_size", { { "24", "Normal" }, { "32", "Large" }, { "48", "Larger" }, { "64", "Largest" } }) });
        line(); form();
        row("Text:", { font("font") }); row("Fixed-width text:", { font("mono_font") });
        row("Text smoothing:", { smooth() }, "Open programs may need to be started again to follow");
        row("Everything's size:", { pop("appearance", "dpi", { { "96", "Normal" }, { "108", "A little larger" }, { "120", "Large (125%)" }, { "144", "Larger (150%)" }, { "192", "Double (200%)" } }) });
        line(); form();
        row("Click in the scroll bar to:", { radios("appearance", "click_jumps", { { "false", "Jump to the next page" }, { "true", "Scroll to here" } }, true) });
        row(nullptr, { check("appearance", "animations", "Animate windows, menus and sheets") });
        line(); form();
        row("Number of recent items:", { pop("appearance", "recent_items", { { "0", "None" }, { "5", "5" }, { "10", "10" }, { "15", "15" }, { "20", "20" }, { "30", "30" } }) }, "Programs and documents under Recent Items in the paw menu");
    }

    /* --- icon themes from GitHub */
    void sync_theme() { sensitive(drop_theme, !fetching && !iconthemes::store_of(conf.text("appearance", "icon_theme")).empty()); }
    void list_themes()
    {
        busy = true;
        combo_clear(icons);
        icon_rows = themes(false);
        for (auto &[k, t] : icon_rows) combo_add(icons, k, t);
        set_id(icons, conf.text("appearance", "icon_theme"));
        busy = false;
        sync_theme();
    }
    void add_icon_theme() override { if (!fetching) ask_theme(""); }
    void ask_theme(const Str &address)
    {
        if (fetching) { fetching->stop(); fetching = {}; stopped(); return; }           // the button says Stop now
        GtkWidget *e = mk(GTK_TYPE_ENTRY, { { "text", address }, { "activates-default", true }, { "width-chars", 40 } });
        alert(win, "Enter the GitHub address of an icon theme.",
              "Cheetah downloads the theme and switches to it. Only its pictures are used. Themes belong to the people who made them: check that you may use the one you add.",
              { .buttons = { "Cancel", "Add" }, .icon = "pref-general", .def = "", .extra = e },
              [me = Keep<General>(this), e](Str b) { if (b == "Add" && !me->gone && !strip(entry_text(e)).empty()) me->fetch_theme(entry_text(e)); });
        gtk_widget_grab_focus(e);
    }
    void stopped() { set_button("Add…"); gtk_widget_hide(told); list_themes(); }
    void set_button(const char *t) { gtk_button_set_label(GTK_BUTTON(add_theme), t); }
    void fetch_theme(const Str &address)
    {
        if (fetching) return;
        try { iconthemes::parse(address); } catch (const iconthemes::Sentence &e) { trouble(address, e.what()); return; }
        gtk_widget_show(told);
        fetching = iconthemes::Fetch::start(address, [me = Keep<General>(this)](Str t) { if (!me->gone) set_label(me->told, t); },
                                            [me = Keep<General>(this), address](Str ident, Str why) {
            me->fetching = {};
            if (me->gone) return;                                       // the pane was closed meanwhile
            me->set_button("Add…"); gtk_widget_hide(me->told);
            if (!ident.empty()) conf.set("appearance", "icon_theme", ident);
            me->list_themes();
            if (!why.empty()) me->trouble(address, why);
        });
        set_button("Stop"); sync_theme();
    }
    void trouble(const Str &address, const Str &text)
    {
        alert(win, "The icon theme was not added.", text, { .buttons = { "Cancel", "Try Again" } }, [me = Keep<General>(this), address](Str b) { if (b == "Try Again" && !me->gone) me->ask_theme(address); });
    }
    void ask_remove()
    {
        Str ident = conf.text("appearance", "icon_theme"), title = ident;
        for (auto &[k, t] : icon_rows) if (k == ident) title = t;
        alert(win, "Remove “" + title + "”?", "Its pictures are deleted, with any other themes from the same address, and Cheetah's own icons are used again.", { .buttons = { "Cancel", "Remove" } },
              [me = Keep<General>(this), ident](Str b) {
            if (b != "Remove") return;
            conf.set("appearance", "icon_theme", "Cheetah"); iconthemes::remove(ident); if (!me->gone) me->list_themes();
        });
    }
    void closed() override { if (fetching) fetching->stop(); fetching = {}; }

    GtkWidget *font(const char *key)
    {
        auto real = [key] { return real_font(conf.text("appearance", key)); };
        GtkWidget *b = gtk_font_button_new_with_font(real().c_str());
        follow(b, [b, real] { gtk_font_chooser_set_font(GTK_FONT_CHOOSER(b), real().c_str()); });
        on(b, "font-set", [this, b, key] { put("appearance", key, take(gtk_font_chooser_get_font(GTK_FONT_CHOOSER(b)))); });
        return b;
    }
    GtkWidget *smooth()
    {
        struct Way { const char *name, *title, *antialias, *hint, *rgba; };
        static const Way WAYS[] = { { "light", "Standard — best for most displays", "1", "hintslight", "none" }, { "crisp", "Crisp", "1", "hintfull", "none" }, { "lcd", "Flat panel", "1", "hintslight", "rgb" },
                                    { "lcd-bgr", "Flat panel, reversed", "1", "hintslight", "bgr" }, { "none", "Off", "0", "hintnone", "none" } };
        GtkWidget *c = gtk_combo_box_text_new();
        for (auto &w : WAYS) combo_add(c, w.name, w.title);
        follow(c, [c] {
            Str a = std::to_string(conf.whole("appearance", "antialias")), h = conf.text("appearance", "hint_style"), r = conf.text("appearance", "rgba"), found;
            for (auto &w : WAYS) if (a == w.antialias && h == w.hint && r == w.rgba) found = w.name;
            set_id(c, !found.empty() ? found : a == "0" ? "none" : "light");
        });
        on(c, "changed", [this, c] {
            if (busy) return;
            for (auto &w : WAYS) if (combo_id(c) == w.name) conf.set_many("appearance", { { "antialias", w.antialias }, { "hint_style", w.hint }, { "rgba", w.rgba } });
        });
        return c;
    }
};

struct DesktopPane : Pane {
    std::shared_ptr<std::atomic<int>> turn = std::make_shared<std::atomic<int>>(0);
    GtkWidget *well, *name, *places, *view, *folder;
    Ref<GtkListStore> store;
    Ref<GdkPixbuf> pic;
    bool filling = false;
    std::optional<Str> shown;

    void build() override
    {
        well = gtk_drawing_area_new(); size(well, 176, 116); on(well, "draw", [this](GtkWidget *, cairo_t *cr) { draw_well(cr); });
        takes_files(well, [this](Strs p) { choose(p[0]); });
        name = label("", "aqua-strong", { .ellipsize = PANGO_ELLIPSIZE_MIDDLE });
        places = gtk_combo_box_text_new(); on(places, "changed", [this] { other(); });
        GtkWidget *col = gtk_color_button_new(); gtk_color_button_set_title(GTK_COLOR_BUTTON(col), "Color");
        GdkRGBA c; gdk_rgba_parse(&c, conf.text("desktop", "color").c_str()); gtk_color_chooser_set_rgba(GTK_COLOR_CHOOSER(col), &c);
        on(col, "color-set", [this, col] {
            GdkRGBA c; gtk_color_chooser_get_rgba(GTK_COLOR_CHOOSER(col), &c);
            put("desktop", "color", fmt("#%02x%02x%02x", (int)nearest(c.red * 255), (int)nearest(c.green * 255), (int)nearest(c.blue * 255))); sync();
        });
        GtkWidget *side = mk(GTK_TYPE_GRID, { { "column-spacing", 10 }, { "row-spacing", 9 }, { "valign", GTK_ALIGN_CENTER } });
        gtk_grid_attach(GTK_GRID(side), name, 0, 0, 2, 1);
        int n = 1;
        GtkWidget *mode = pop("desktop", "mode", { { "fill", "Fill the screen" }, { "fit", "Fit to the screen" }, { "stretch", "Stretch" }, { "center", "Center" }, { "tile", "Tile" }, { "span", "Across all displays" } }, [this] { gtk_widget_queue_draw(well); });
        for (auto &[t, x] : { std::pair{ "Fit:", mode }, { "Color:", col }, { "Collection:", places } }) {
            gtk_grid_attach(GTK_GRID(side), label(t, "", { .x = 1 }), 0, n, 1, 1); gtk_widget_set_halign(x, GTK_ALIGN_START); gtk_grid_attach(GTK_GRID(side), x, 1, n++, 1, 1);
        }
        add(hbox({ well, X(side) }, { .spacing = 20 }));
        store = own(gtk_list_store_new(3, GDK_TYPE_PIXBUF, G_TYPE_STRING, G_TYPE_STRING));
        view = mk(GTK_TYPE_ICON_VIEW, { { "model", store.p }, { "pixbuf-column", 0 }, { "tooltip-column", 2 }, { "item-width", 104 }, { "columns", -1 }, { "activate-on-single-click", true }, { "row-spacing", 4 }, { "column-spacing", 4 } });
        on(view, "selection-changed", [this] {
            GList *l = gtk_icon_view_get_selected_items(GTK_ICON_VIEW(view));
            for (GList *i = l; i; i = i->next) { GtkTreeIter it; if (gtk_tree_model_get_iter(GTK_TREE_MODEL(store.p), &it, (GtkTreePath *)i->data)) choose(cell_text(GTK_TREE_MODEL(store.p), &it, 1)); }
            g_list_free_full(l, (GDestroyNotify)gtk_tree_path_free);
        });
        GtkWidget *s = scrolled(view, { .h = GTK_POLICY_NEVER, .v = GTK_POLICY_ALWAYS, .frame = true }); size(s, 520, 190); add(s, true);
        form();
        row("Icons:", { vbox({ check("desktop", "icons", "Show icons on the desktop"), check("desktop", "grid", "Snap icons to a grid"), check("desktop", "show_disks", "Show disks"), check("desktop", "show_home", "Show my home folder"),
                               check("desktop", "hide_desktop_files", "Hide .desktop files"), check("desktop", "single_click", "Open things with a single click") }, { .spacing = 4 }) });
        row("Icon size:", { slide("desktop", "icon_size", 32, 128, 16, { .left = "Small", .right = "Large", .marks = { 32, 48, 64, 96, 128 } }).box });
        folder = label("", "", { .max = 28, .ellipsize = PANGO_ELLIPSIZE_MIDDLE });
        row("Wallpaper folder:", { folder, button("Choose…", [this] { ask_folder(); }), restore("desktop", "folder", "Don't Use") });
        GtkWidget *every = pop("desktop", "rotate", { { "0", "Never" }, { "300", "Every 5 minutes" }, { "1800", "Every 30 minutes" }, { "3600", "Every hour" }, { "86400", "Every day" } });
        GtkWidget *rnd = check("desktop", "random", "In random order");
        auto g = [every, rnd] { sensitive(rnd, combo_id(every) != "0"); };
        g(); on(every, "changed", g);
        row("Change picture:", { every, rnd }, "Goes through the wallpaper folder. Without one, through the folder of the picture shown now.");
        follow(name, [this] { now(); });
        follow(folder, [this] { show_folder(); });
    }

    /* The wallpaper folder was set, or taken away: it leads the collections. */
    void show_folder()
    {
        Str f = conf.text("desktop", "folder");
        if (shown && *shown == f) return;
        shown = f;
        Str p = expand_home(f), base = base_name(rstrip(p, "/"));
        set_label(folder, p.empty() ? "None" : (base.empty() ? p : base) + (is_dir(p) ? "" : " (not found)"));
        gtk_widget_set_tooltip_text(folder, p.empty() ? nullptr : p.c_str());
        filling = true; combo_clear(places);
        for (auto &[k, t] : folders()) combo_add(places, k, t);
        combo_add(places, "?", "Choose Folder…"); filling = false;
        gtk_combo_box_set_active(GTK_COMBO_BOX(places), 0);
    }
    void ask_folder()
    {
        file_dialog(win, { .save = false, .title = "", .folder = "", .name = "", .folders = true, .filters = {} }, [me = Keep<DesktopPane>(this)](Str p) { conf.set("desktop", "folder", p); if (!me->gone) me->show_folder(); });
    }
    Rows folders()
    {
        Str mine = wallpaper::picture_folder();
        Rows rows;
        if (!mine.empty()) { Str b = base_name(rstrip(mine, "/")); rows.emplace_back(mine, b.empty() ? mine : b); }
        rows.emplace_back(data_path("wallpapers"), "Cheetah Pictures");
        const char *pics = g_get_user_special_dir(G_USER_DIRECTORY_PICTURES);
        for (auto &[p, t] : { std::pair<Str, Str>{ "/usr/share/backgrounds", "System Pictures" }, { "/usr/share/wallpapers", "More Pictures" }, { pics ? pics : "", "My Pictures" } })
            if (!p.empty() && is_dir(p) && p != home() && p != mine) rows.emplace_back(p, t);
        Str cur = dir_name(conf.text("desktop", "wallpaper"));
        if (!cur.empty() && std::none_of(rows.begin(), rows.end(), [&](auto &r) { return r.first == cur; }) && is_dir(cur)) rows.emplace_back(cur, base_name(cur));
        return rows;
    }
    void other()
    {
        Str k = combo_id(places);
        if (filling || k.empty()) return;
        if (k == "?") { gtk_combo_box_set_active(GTK_COMBO_BOX(places), 0); ask_folder(); return; }
        load(k);
    }
    /* The small pictures are made in the background. */
    void load(const Str &from)
    {
        int mine = ++*turn;
        gtk_list_store_clear(store);
        Strs real;
        std::set<Str> seen;
        for (auto &f : wallpaper::pictures(from)) if (seen.insert(real_path(f)).second) real.push_back(f);
        thread([real, mine, turn = turn, store = store] {
            for (auto &f : real) {
                if (*turn != mine) return;
                auto pb = own(gdk_pixbuf_new_from_file_at_scale(f.c_str(), 96, 64, true, nullptr));
                if (!pb.p) continue;
                idle([pb, f, mine, turn, store] {
                    if (*turn == mine) gtk_list_store_insert_with_values(store, nullptr, -1, 0, pb.p, 1, f.c_str(), 2, markup(split_ext(base_name(f)).first).c_str(), -1);
                });
            }
        });
    }
    void closed() override { ++*turn; }
    void choose(const Str &path)
    {
        if (path == conf.text("desktop", "wallpaper")) return;
        conf.set("desktop", "wallpaper", path); now();
    }
    void now()
    {
        Str p = wallpaper::picture_path();
        set_label(name, p.empty() ? "Plain Color" : split_ext(base_name(p)).first);
        pic = p.empty() ? Ref<GdkPixbuf>() : own(gdk_pixbuf_new_from_file_at_scale(p.c_str(), 400, 300, true, nullptr));
        gtk_widget_queue_draw(well);
    }
    void draw_well(cairo_t *cr)
    {
        int W = gtk_widget_get_allocated_width(well), H = gtk_widget_get_allocated_height(well);
        cairo_rectangle(cr, 3, 3, W - 6, H - 6); cairo_clip(cr);
        GdkRGBA c; gdk_rgba_parse(&c, conf.text("desktop", "color").c_str()); gdk_cairo_set_source_rgba(cr, &c); cairo_paint(cr);
        if (pic.p) wallpaper::paint_picture(cr, pic, 3, 3, W - 6, H - 6, conf.text("desktop", "mode"));
        cairo_reset_clip(cr); cairo_set_line_width(cr, 1);
        cairo_set_source_rgba(cr, 0, 0, 0, .45); cairo_rectangle(cr, 2.5, 2.5, W - 5, H - 5); cairo_stroke(cr);
        cairo_set_source_rgba(cr, 1, 1, 1, .9); cairo_rectangle(cr, 1.5, 1.5, W - 3, H - 3); cairo_stroke(cr);
        cairo_set_source_rgba(cr, 0, 0, 0, .25); cairo_rectangle(cr, .5, .5, W - 1, H - 1); cairo_stroke(cr);
    }
};

struct Dock : Pane {
    void build() override
    {
        form();
        row("Dock size:", { slide("dock", "size", 24, 96, 2, { .left = "Small", .right = "Large" }).box, restore("dock", "size") });
        GtkWidget *mag = check("dock", "magnify", "Magnification:");
        Slide big = slide("dock", "magnified", 48, 160, 2, { .left = "Min", .right = "Max", .width = 246 });
        while_ticked(mag, [big](bool on) { sensitive(big, on); });
        row(nullptr, { vbox({ mag, big.box }, { .spacing = 4 }) });
        line(); form();
        row("Position on screen:", { radios("dock", "position", { { "left", "Left" }, { "bottom", "Bottom" }, { "right", "Right" } }) });
        row("Minimize using:", { pop("windows", "minimize_effect", { { "genie", "Genie Effect" }, { "scale", "Scale Effect" }, { "none", "No Effect" } }) });
        row("Close windows with:", { pop("windows", "close_effect", { { "fade", "Fade Out" }, { "shrink", "Shrink" }, { "fall", "Fall Away" }, { "off", "Switch Off" }, { "none", "No Effect" } }) });
        row(nullptr, { vbox({ check("dock", "every_display", "Show the Dock on every display"), check("dock", "autohide", "Automatically hide and show the Dock"), check("dock", "bounce", "Bounce icons when opening programs"),
                              check("dock", "minimize_into_app", "Minimize windows into their program's icon"), check("dock", "indicators", "Show a mark under open programs") }, { .spacing = 4 }) });
        add(note("Drag programs, files and folders to the Dock to keep them there. Drag them off to remove them.", 70, .5, true));
    }
};

struct MenuBar : Pane {
    /* the boxes under one, set in and dim while that one is empty */
    void under(GtkWidget *main, const Vec<GtkWidget *> &subs)
    {
        while_ticked(main, [subs](bool on) { for (auto *s : subs) sensitive(s, on); });
        for (auto *s : subs) margins(s, 18, -1, -1, -1);
    }
    void build() override
    {
        form();
        row("Programs:", { check("menubar", "global_menu", "Show menus at the top of the screen") }, "Works with GTK and Qt programs. The others keep the menus in their windows.");
        row(nullptr, { check("menubar", "every_display", "Show the menu bar on every display") }, "Icons of programs that run in the background stay on the main display.");
        line(); form();
        GtkWidget *c = check("menubar", "clock", "Show the date and time");
        Vec<GtkWidget *> subs = { check("menubar", "clock_day", "Show the day of the week"), check("menubar", "clock_date", "Show the date"), check("menubar", "clock_seconds", "Show seconds"), check("menubar", "clock_24h", "Use a 24-hour clock") };
        under(c, subs);
        row("Clock:", { vbox({ c, subs[0], subs[1], subs[2], subs[3] }, { .spacing = 4 }) });
        line(); form();
        GtkWidget *bat = check("menubar", "battery", "Battery, if there is one"), *pct = check("menubar", "battery_percent", "with the percentage");
        under(bat, { pct });
        row("Also show:", { vbox({ check("menubar", "volume", "Volume"), check("menubar", "network", "Network"), bat, pct, check("menubar", "workspaces", "Workspaces"), check("menubar", "clipboard", "Clipboard history"), check("menubar", "notifications", "Missed notifications") }, { .spacing = 4 }) });
        line(); form();
        GtkWidget *keep = check("clipboard", "history", "Remember what is copied");
        Vec<GtkWidget *> two = { check("clipboard", "paste", "Paste an item as soon as it is chosen"), check("clipboard", "keep", "Keep copied text after logging out") };
        under(keep, two);
        row("Clipboard:", { vbox({ keep, two[0], two[1] }, { .spacing = 4 }) }, "Super-V shows the list. Passwords from password managers are left out.");
    }
};

/* as in cheetah/shell/corners.py */
static const Rows ACTIONS = { { "", "—" }, { "screensaver", "Start Screen Saver" }, { "nosaver", "Disable Screen Saver" }, { "launchpad", "Launchpad" },
    { "expose", "All Windows" }, { "expose-app", "Program’s Windows" }, { "desktop", "Desktop" }, { "lock", "Lock Screen" }, { "display-sleep", "Put Display to Sleep" } };

struct ScreenSaver : Pane {
    Ref<GSubprocess> proc;
    guint later = 0;
    GtkWidget *list, *stage;
    Ref<GtkListStore> store;

    void build() override
    {
        store = own(gtk_list_store_new(2, G_TYPE_STRING, G_TYPE_STRING));
        for (auto &[k, t] : Rows{ { "paws", "Paw Prints" }, { "stars", "Star Field" }, { "waves", "Deep Water" }, { "clock", "Floating Clock" }, { "blank", "Blank Screen" } })
            gtk_list_store_insert_with_values(store, nullptr, -1, 0, k.c_str(), 1, t.c_str(), -1);
        list = tree(store);
        column(list, "", 1, { { "xpad", 6 }, { "ypad", 3 } });
        follow(list, [this] {
            auto *m = GTK_TREE_MODEL(store.p);
            GtkTreeIter i;
            for (bool more = gtk_tree_model_get_iter_first(m, &i); more; more = gtk_tree_model_iter_next(m, &i))
                if (cell_text(m, &i, 0) == conf.text("screensaver", "style")) gtk_tree_selection_select_iter(gtk_tree_view_get_selection(GTK_TREE_VIEW(list)), &i);
        });
        on(gtk_tree_view_get_selection(GTK_TREE_VIEW(list)), "changed", [this] { picked(); });
        GtkWidget *s = framed(list, 170, 190);
        stage = gtk_drawing_area_new(); size(stage, 310, 194);
        on(stage, "realize", [this] { gdk_window_ensure_native(gtk_widget_get_window(stage)); });
        on(stage, "map", [this] { preview(); });
        on(stage, "draw", [this](GtkWidget *, cairo_t *cr) { if (proc.p) return true; cairo_set_source_rgb(cr, 0, 0, 0); cairo_paint(cr); return false; });
        add(hbox({ vbox({ label("Screen Savers"), X(s) }, { .spacing = 5 }), vbox({ label("Preview"), stage }, { .spacing = 5 }) }, { .spacing = 18 }));
        form();
        GtkWidget *start = check("screensaver", "enabled", "Start when nothing has happened for:");
        Slide mins = slide("screensaver", "minutes", 1, 60, 1, { .left = "", .right = "", .fmt = [](double v) { return fmt("%d minute%s", (int)v, v < 2 ? "" : "s"); }, .marks = {} });
        while_ticked(start, [mins](bool on) { sensitive(mins, on); });
        row(nullptr, { vbox({ start, mins.box, check("screensaver", "lock", "Ask for my password when waking up") }, { .spacing = 6 }) });
        add(hbox({ button("Lock Screen Now", [] { spawn({ "cheetah-lock" }); }), button("Hot Corners…", [this] { corners(); }), nullptr, button("Test", [] { spawn({ "cheetah-lock", "--saver", "--no-lock" }); }) }));
    }
    /* What happens when the pointer is pushed into a corner of the screen. */
    void corners()
    {
        GtkWidget *g = mk(GTK_TYPE_GRID, { { "column-spacing", 14 }, { "row-spacing", 10 }, { "halign", GTK_ALIGN_CENTER } });
        GtkWidget *pic = gtk_drawing_area_new(); size(pic, 150, 100);
        on(pic, "draw", [](GtkWidget *w, cairo_t *cr) {
            int W = gtk_widget_get_allocated_width(w), H = gtk_widget_get_allocated_height(w);
            cairo_set_source_rgb(cr, .25, .45, .75); cairo_rectangle(cr, 0, 0, W, H); cairo_fill(cr); cairo_set_source_rgb(cr, .93, .94, .96); cairo_rectangle(cr, 0, 0, W, 8); cairo_fill(cr);
            cairo_set_source_rgba(cr, 0, 0, 0, .5); cairo_set_line_width(cr, 1); cairo_rectangle(cr, .5, .5, W - 1, H - 1); cairo_stroke(cr);
        });
        gtk_grid_attach(GTK_GRID(g), pic, 1, 0, 1, 2);
        const struct { const char *key; int col, row; } AT[] = { { "top_left", 0, 0 }, { "top_right", 2, 0 }, { "bottom_left", 0, 1 }, { "bottom_right", 2, 1 } };
        for (auto &a : AT) {
            GtkWidget *c = pop("corners", a.key, ACTIONS); gtk_widget_set_valign(c, a.row == 0 ? GTK_ALIGN_START : GTK_ALIGN_END); gtk_grid_attach(GTK_GRID(g), c, a.col, a.row, 1, 1);
        }
        alert(win, "Active Screen Corners", "Choose what happens when you push the pointer into a corner of the screen.", { .buttons = { "Done" }, .icon = "pref-screensaver", .def = "", .extra = g });
    }
    void picked()
    {
        GtkTreeIter i;
        if (!selected(list, &i)) return;
        Str k = cell_text(GTK_TREE_MODEL(store.p), &i, 0);
        if (k != conf.text("screensaver", "style")) { put("screensaver", "style", k); preview(); }
    }
    void preview()
    {
        end(); ::stop(later);
        later = after(150, [this] {
            later = 0;
            GdkWindow *gw = gtk_widget_get_window(stage);
            if (gw && !which("cheetah-lock").empty()) {
                Str id = std::to_string(x11::xid(gw)), style = conf.text("screensaver", "style");
                proc = own(g_subprocess_new(G_SUBPROCESS_FLAGS_NONE, nullptr, "cheetah-lock", "--preview", id.c_str(), style.c_str(), nullptr));
            }
        });
    }
    void end() { if (proc.p) g_subprocess_send_signal(proc, SIGTERM); proc = {}; }
    void closed() override { ::stop(later); end(); }
};

struct Login : Pane {
    enum { ON, ICON, NAME, FILE_, COMMENT };
    Ref<GtkListStore> store;
    GtkWidget *list, *rm;

    void build() override
    {
        add(label("These open by themselves when you log in."));
        store = own(gtk_list_store_new(5, G_TYPE_BOOLEAN, G_TYPE_ICON, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING));
        list = tree(store); gtk_tree_view_set_tooltip_column(GTK_TREE_VIEW(list), COMMENT);
        toggle_column(list, "", ON, [this](GtkTreeIter i) {
            bool now = !cell_flag(GTK_TREE_MODEL(store.p), &i, ON);
            gtk_list_store_set(store, &i, ON, (gboolean)now, -1);
            autostart::set(cell_text(GTK_TREE_MODEL(store.p), &i, FILE_), now);
        });
        GtkTreeViewColumn *c = gtk_tree_view_column_new();
        auto *p = (GtkCellRenderer *)make_(GTK_TYPE_CELL_RENDERER_PIXBUF, { { "stock-size", GTK_ICON_SIZE_LARGE_TOOLBAR }, { "xpad", 4 }, { "ypad", 2 } });
        gtk_tree_view_column_pack_start(c, p, false); gtk_tree_view_column_add_attribute(c, p, "gicon", ICON);
        auto *x = (GtkCellRenderer *)make_(GTK_TYPE_CELL_RENDERER_TEXT, { { "ellipsize", PANGO_ELLIPSIZE_END } });
        gtk_tree_view_column_pack_start(c, x, true); gtk_tree_view_column_add_attribute(c, x, "text", NAME);
        gtk_tree_view_append_column(GTK_TREE_VIEW(list), c);
        add(framed(list, 460, 250), true);
        rm = button("Remove", [this] { remove(); }); on(gtk_tree_view_get_selection(GTK_TREE_VIEW(list)), "changed", [this] { pick(); });
        add(hbox({ button("Add…", [this] { add_app(); }), button("Add Command…", [this] { add_command(); }), rm, nullptr }));
        line();
        add(check("welcome", "startup", "Open the welcome window when Cheetah starts"));
        add(check("session", "reopen", "Reopen windows when logging back in"));
        add(check("session", "confirm_logout", "Ask before logging out, restarting or shutting down"));
        fill(); pick();
    }
    void fill()
    {
        gtk_list_store_clear(store);
        for (auto &e : autostart::entries())
            gtk_list_store_insert_with_values(store, nullptr, -1, ON, (gboolean)e.on, ICON, e.icon.p, NAME, e.name.c_str(), FILE_, e.id.c_str(), COMMENT, markup(e.comment.empty() ? e.command : e.comment).c_str(), -1);
    }
    Str chosen() { GtkTreeIter i; return selected(list, &i) ? cell_text(GTK_TREE_MODEL(store.p), &i, FILE_) : ""; }
    void pick()
    {
        Str k = chosen();
        bool mine = !k.empty() && exists(path_join(autostart::user_dir(), k));
        for (auto *d = g_get_system_config_dirs(); *d && mine; d++) mine = !exists(path_join(*d, "autostart", k));
        sensitive(rm, mine);
    }
    void add_app()
    {
        choose_app(win->w, "Which program should open when you log in?", [me = Keep<Login>(this)](GAppInfo *a) {
            Str command = g_app_info_get_commandline(a) ? g_app_info_get_commandline(a) : "";
            GIcon *i = g_app_info_get_icon(a);
            autostart::add(g_app_info_get_name(a), command.substr(0, command.find(" %")), i ? take(g_icon_to_string(i)) : "");
            if (!me->gone) me->fill();
        });
    }
    void add_command()
    {
        ask_text(win, "Command to run at login:", { .value = "", .ok = "Add", .secret = false, .detail = "" }, [me = Keep<Login>(this)](Str t) {
            Strs w = words_of(t);
            if (w.empty()) return;
            autostart::add(base_name(w[0]), strip(t), "");
            if (!me->gone) me->fill();
        });
    }
    void remove() { Str k = chosen(); if (!k.empty()) { unlink(path_join(autostart::user_dir(), k).c_str()); fill(); } }
};

Infos personal_panes()
{
    return { { "desktop", "Desktop", "pref-desktop", "wallpaper background picture photo folder icons rotate", make<DesktopPane> },
             { "dock", "Dock", "pref-dock", "magnification size position hide minimize genie close closing window animation effect fade shrink bounce every display monitor", make<Dock> },
             { "general", "General", "pref-general", "appearance accent colour blue purple pink red orange green teal graphite lines stripes pinstripes dark mode light night look color theme icons font text size smoothing scroll bar recent items", make<General> },
             { "login", "Login Items", "pref-login", "startup autostart login items open at login", make<Login> },
             { "menubar", "Menu Bar", "pref-menubar", "clock time date battery volume network workspaces global menu clipboard history copy paste notifications bell every display monitor", make<MenuBar> },
             { "screensaver", "Screen Saver", "pref-screensaver", "saver lock password idle hot corners", make<ScreenSaver> } };
}
}
