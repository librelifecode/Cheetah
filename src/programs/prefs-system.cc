/* Windows, Shortcuts, Default Programs, Date & Time, My Account and Software Update. */
#include "preferences.h"

#include <ctime>
#include <grp.h>
#include <pwd.h>
#include <sys/stat.h>
#include <unistd.h>

namespace prefs {
/* sudo for those who may use it; polkit asks for an administrator otherwise */
static Str admin() { return !which("sudo").empty() && (has(words_of(asked({ "id", "-Gn" })), "sudo") || getuid() == 0) ? "sudo" : "pkexec"; }
static void terminal(const Str &command) { spawn({ "cheetah-terminal", "--new-window", "-e", command }); }

struct Windows : Pane {
    void build() override
    {
        form();
        row("Double-clicking a title bar:", { pop("windows", "double_click", { { "minimize", "Minimizes the window" }, { "zoom", "Zooms the window" }, { "shade", "Rolls the window up" }, { "none", "Does nothing" } }) });
        row("Bring windows forward:", { pop("windows", "focus", { { "click", "When I click them" }, { "sloppy", "When the pointer is over them" } }) });
        row("Move and resize with:", { pop("windows", "mouse_modifier", { { "Super", "Super and drag" }, { "Alt", "Alt and drag" }, { "None", "Title bar and edges only" } }) });
        row(nullptr, { vbox({ check("windows", "snap", "Fill half the screen when dragged to an edge"), check("windows", "sheets", "Attach dialogs to their windows as sheets") }, { .spacing = 4 }) });
        line(); form();
        GtkWidget *s = gtk_spin_button_new_with_range(1, 9, 1);
        follow(s, [s] { gtk_spin_button_set_value(GTK_SPIN_BUTTON(s), conf.whole("windows", "workspaces")); });
        on(s, "value-changed", [this, s] { put_soon("windows", "workspaces", std::to_string(gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(s)))); });
        row("Workspaces:", { s }, "Control-Alt-arrow keys move between them. The menu bar shows the current one.");
        line(); form();
        GtkWidget *fx = check("windows", "compositing", "Use transparency, shadows and smooth effects"), *sh = check("windows", "shadows", "Draw shadows under windows");
        while_ticked(fx, [sh](bool on) { sensitive(sh, on); }); margins(sh, 18, -1, -1, -1);
        row("Effects:", { vbox({ fx, sh }, { .spacing = 4 }) }, "Turn the first one off on slow graphics or over remote connections. It applies the next time you log in.");
    }
};

static const std::map<Str, Str> NAMES = { { "switch-window", "Next window" }, { "switch-window-back", "Previous window" }, { "switch-same-app", "Next window of this program" }, { "close", "Close window" }, { "quit", "Quit program" }, { "minimize", "Minimize" }, { "hide", "Hide program" }, { "zoom", "Zoom" }, { "restore-size", "Back to normal size" }, { "tile-left", "Left half of the screen" }, { "tile-right", "Right half of the screen" },
    { "fullscreen", "Full screen" }, { "shade", "Roll up or down" }, { "above", "Keep in front" }, { "move", "Move with the arrow keys" }, { "resize", "Resize with the arrow keys" }, { "expose", "Exposé: all windows" }, { "expose-app", "Exposé: this program’s windows" }, { "show-desktop", "Show the desktop" }, { "workspace-next", "Next workspace" }, { "workspace-prev", "Previous workspace" }, { "carry-next", "Take window to the next workspace" }, { "carry-prev", "Take window to the previous workspace" },
    { "launchpad", "Show Launchpad" }, { "launcher", "Open, find or work out anything" }, { "clipboard", "Clipboard history" }, { "dictionary", "Look up the selected text" }, { "characters", "Characters and emoji" }, { "terminal", "New Terminal window" }, { "finder", "New Finder window" }, { "force-quit", "Force Quit…" }, { "logout", "Log out, restart or shut down" }, { "power-button", "Power button" }, { "sleep", "Sleep" }, { "lock", "Lock the screen" }, { "grab-screen", "Picture of the screen" }, { "grab-selection", "Picture of a part" }, { "grab-window", "Picture of the front window" }, { "record", "Record the screen, or stop" },
    { "volume-up", "Louder" }, { "volume-down", "Quieter" }, { "volume-mute", "Mute" }, { "mic-mute", "Mute the microphone" }, { "media-play", "Play or pause" }, { "media-stop", "Stop" }, { "media-next", "Next track" }, { "media-prev", "Previous track" }, { "brightness-up", "Brighter" }, { "brightness-down", "Dimmer" } };
static const std::map<Str, Str> KEYS = { { "Super", "Super" }, { "Ctrl", "Control" }, { "Alt", "Alt" }, { "Shift", "Shift" }, { "space", "Space" }, { "period", "." }, { "grave", "`" }, { "Escape", "Esc" }, { "Up", "↑" }, { "Down", "↓" }, { "Left", "←" }, { "Right", "→" }, { "XF86AudioRaiseVolume", "🔊 key" }, { "XF86AudioLowerVolume", "🔉 key" }, { "XF86AudioMute", "🔇 key" }, { "Print", "Print Screen" } };

static Str key_title(const Str &k) { auto i = KEYS.find(k); return i == KEYS.end() ? k : i->second; }
static Str pretty(const Str &combo)
{
    Strs all;
    for (auto &c : split(combo, ";")) {
        if (c.empty()) continue;
        Strs keys;
        for (auto &k : split(c, "+")) {
            Str plain = swap_all(k, "XF86", "");
            keys.push_back(KEYS.count(k) ? KEYS.at(k) : length(k) == 1 ? upper(plain) : plain);
        }
        all.push_back(join("-", keys));
    }
    return join("   or   ", all);
}

struct Shortcuts : Pane {
    enum { ACTION, NAME, KEY_TEXT, COMMAND };
    struct Row { Str id, name; bool command; };
    Vec<std::pair<Str, Str>> standard;
    Ref<GtkListStore> store;
    GtkWidget *list, *rm, *shots;

    void build() override
    {
        for (auto &l : lines_of(asked({ "cheetah-wm", "--shortcuts" }))) { Parts p = partition(l, "="); if (!p.sep.empty()) set_standard(p.a, p.b); }
        for (int i = 1; i <= conf.whole("windows", "workspaces"); i++) set_standard(fmt("workspace-%d", i), fmt("Ctrl+Alt+%d", i));
        add(label("Double-click a shortcut, then press the new keys. Backspace turns it off."));
        store = own(gtk_list_store_new(4, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_BOOLEAN));
        list = tree(store, true); gtk_tree_view_set_enable_search(GTK_TREE_VIEW(list), false);
        for (auto &[title, col, width] : { std::tuple{ "Action", (int)NAME, 260 }, { "Keys", (int)KEY_TEXT, 250 } }) {
            GtkTreeViewColumn *c = column(list, title, col, { { "ellipsize", PANGO_ELLIPSIZE_END } });
            gtk_tree_view_column_set_sizing(c, GTK_TREE_VIEW_COLUMN_FIXED); gtk_tree_view_column_set_fixed_width(c, width);
        }
        on(list, "row-activated", [this] { record(); }); on(gtk_tree_view_get_selection(GTK_TREE_VIEW(list)), "changed", [this] { pick(); });
        add(framed(list, 540, 300), true);
        rm = button("Remove Command", [this] { remove(); });
        add(hbox({ button("Add Command…", [this] { add_command(); }), rm, nullptr, button("Use Defaults", [this] { reset(); }), button("Change…", [this] { record(); }) }));
        follow(list, [this] { fill(); }); pick();
        shots = label("", "", { .max = 34, .ellipsize = PANGO_ELLIPSIZE_MIDDLE });
        add(hbox({ label("Save pictures of the screen in:"), shots, nullptr, button("Choose…", [this] { ask_shots(); }), restore("grab", "folder") }));
        follow(shots, [this] { show_shots(); });
    }
    void set_standard(const Str &a, const Str &k)
    {
        for (auto &x : standard) if (x.first == a) { x.second = k; return; }
        standard.emplace_back(a, k);
    }
    /* where pictures of the screen go, as cheetah/apps/grab.py has it */
    static Str shots_folder()
    {
        Str chosen = expand_home(conf.text("grab", "folder"));
        if (!chosen.empty()) return chosen;
        const char *p = g_get_user_special_dir(G_USER_DIRECTORY_PICTURES);
        Str pics = p ? p : "";
        if (pics.empty() || real_path(pics) == real_path(home())) pics = path_join(home(), "Pictures");
        return path_join(pics, "screenshots");
    }
    void show_shots()
    {
        Str p = shots_folder(), h = home();
        set_label(shots, p.starts_with(h + "/") ? "~" + p.substr(h.size()) : p); gtk_widget_set_tooltip_text(shots, p.c_str());
    }
    void ask_shots()
    {
        file_dialog(win, { .save = false, .title = "Choose a Folder for Pictures of the Screen", .folder = "", .name = "", .folders = true, .filters = {} },
                    [me = Keep<Shortcuts>(this)](Str p) { conf.set("grab", "folder", p); if (!me->gone) me->sync(); });
    }
    Str keys_of(const Str &a)
    {
        if (auto v = conf.raw("shortcuts", a.c_str())) return *v;
        for (auto &x : standard) if (x.first == a) return x.second;
        return "";
    }
    std::optional<Row> chosen()
    {
        GtkTreeIter i;
        if (!selected(list, &i)) return std::nullopt;
        auto *m = GTK_TREE_MODEL(store.p);
        return Row{ cell_text(m, &i, ACTION), cell_text(m, &i, NAME), cell_flag(m, &i, COMMAND) };
    }
    void fill()
    {
        auto sel = chosen();
        gtk_list_store_clear(store);
        auto add_row = [&](const Str &id, const Str &name, const Str &keys, bool command) {
            GtkTreeIter i;
            gtk_list_store_insert_with_values(store, &i, -1, ACTION, id.c_str(), NAME, name.c_str(), KEY_TEXT, keys.c_str(), COMMAND, (gboolean)command, -1);
            if (sel && sel->id == id) gtk_tree_selection_select_iter(gtk_tree_view_get_selection(GTK_TREE_VIEW(list)), &i);
        };
        for (auto &[a, k] : standard) { auto n = NAMES.find(a); add_row(a, n != NAMES.end() ? n->second : swap_all(a, "workspace-", "Workspace "), pretty(keys_of(a)), false); }
        for (auto &k : conf.keys("commands")) add_row(k, "Run: " + conf.text("commands", k.c_str()), pretty(k), true);
    }
    void pick() { auto c = chosen(); sensitive(rm, c && c->command); }
    void record()
    {
        auto c = chosen();
        if (c) ask(c->name, [me = Keep<Shortcuts>(this), c = *c](Str k) { if (!me->gone) me->put_keys(c, k); });
    }
    /* Hold the keyboard so that even the window manager's own keys can be recorded. */
    void ask(const Str &name, std::function<void(Str)> done)
    {
        GtkWidget *show = label("…", "aqua-strong", { .x = .5 });
        GdkSeat *seat = gdk_display_get_default_seat(gdk_display_get_default());
        GtkWidget *d = alert(win, "Press the new keys for “" + name + "”.", "Escape keeps the old ones. Backspace turns the shortcut off.", { .buttons = { "Cancel" }, .icon = "pref-shortcuts", .def = "", .extra = show },
                             [seat](Str) { gdk_seat_ungrab(seat); });
        on(d, "key-press-event", [show, done](GtkWidget *d, GdkEventKey *e) {
            static const Re modifier("(Super|Control|Alt|Shift|Meta|Hyper)_[LR]$|Caps_Lock|Num_Lock|ISO_"), alone("F\\d+$|XF86|Print|Pause|Menu|Scroll");
            guint sym = 0;
            gdk_keymap_translate_keyboard_state(gdk_keymap_get_for_display(gtk_widget_get_display(d)), e->hardware_keycode, (GdkModifierType)0, e->group, &sym, nullptr, nullptr, nullptr);
            Str n = key_name(sym);
            Strs mods;
            for (auto [bit, m] : { std::pair{ (int)GDK_MOD4_MASK, "Super" }, { (int)GDK_CONTROL_MASK, "Ctrl" }, { (int)GDK_MOD1_MASK, "Alt" }, { (int)GDK_SHIFT_MASK, "Shift" } }) if (e->state & bit) mods.push_back(m);
            auto finish = [d](int r) { gtk_dialog_response(GTK_DIALOG(d), r); };
            if (modifier.match(n)) { Strs t; for (auto &m : mods) t.push_back(key_title(m)); set_label(show, join("-", t) + "…"); return true; }
            if (n == "Escape" && mods.empty()) { finish(1); return true; }
            if (n == "BackSpace" && mods.empty()) { auto f = done; finish(1); f(""); return true; }
            if (mods.empty() && !alone.match(n)) { set_label(show, "Add Super, Control or Alt"); return true; }
            mods.push_back(n);
            auto f = done; Str keys = join("+", mods); finish(1); f(keys);
            return true;
        });
        on(d, "map-event", [seat](GtkWidget *d) {
            after(120, [seat, d = Ref<GtkWidget>(d)] {
                if (gtk_widget_get_mapped(d)) gdk_seat_grab(seat, gtk_widget_get_window(d), GDK_SEAT_CAPABILITY_KEYBOARD, true, nullptr, nullptr, nullptr, nullptr);
            });
            return false;
        });
    }
    void put_keys(const Row &c, const Str &k)
    {
        std::optional<Row> clash;
        auto *m = GTK_TREE_MODEL(store.p);
        GtkTreeIter i;
        for (bool more = gtk_tree_model_get_iter_first(m, &i); more && !k.empty() && !clash; more = gtk_tree_model_iter_next(m, &i)) {
            Row r{ cell_text(m, &i, ACTION), cell_text(m, &i, NAME), cell_flag(m, &i, COMMAND) };
            if (r.id != c.id && has(split(r.command ? r.id : keys_of(r.id), ";"), k)) clash = r;
        }
        auto go = [me = Keep<Shortcuts>(this), c, k, clash] {
            if (clash) {
                if (clash->command) conf.unset("commands", clash->id.c_str());
                else {
                    Strs left;
                    for (auto &x : split(me->keys_of(clash->id), ";")) if (x != k) left.push_back(x);
                    conf.set("shortcuts", clash->id.c_str(), join(";", left));
                }
            }
            if (c.command) {
                Str cmd = conf.text("commands", c.id.c_str());
                conf.unset("commands", c.id.c_str());
                if (!k.empty()) conf.set("commands", k.c_str(), cmd);
            } else conf.set("shortcuts", c.id.c_str(), k);
            if (!me->gone) me->fill();
        };
        if (clash) alert(win, "“" + clash->name + "” already uses these keys.", "", { .buttons = { "Cancel", "Use Here" } }, [go](Str b) { if (b == "Use Here") go(); });
        else go();
    }
    void add_command()
    {
        ask_text(win, "Command to run:", { .value = "", .ok = "Next", .secret = false, .detail = "For example: firefox, or cheetah-terminal -e htop" }, [me = Keep<Shortcuts>(this)](Str typed) {
            Str t = strip(typed);
            if (t.empty()) return;
            after(250, [me, t] {
                if (me->gone) return;
                me->ask(t, [me, t](Str k) {
                    if (k.empty() || me->gone) return;
                    me->put_keys({ k, t, true }, k);
                    conf.set("commands", k.c_str(), t); me->fill();
                });
            });
        });
    }
    void remove() { auto c = chosen(); if (c && c->command) { conf.unset("commands", c->id.c_str()); fill(); } }
    void reset()
    {
        alert(win, "Do you want to go back to the original shortcuts?", "Your own commands stay.", { .buttons = { "Cancel", "Use Defaults" } }, [me = Keep<Shortcuts>(this)](Str b) {
            if (b != "Use Defaults") return;
            for (auto &k : conf.keys("shortcuts")) conf.unset("shortcuts", k.c_str());
            if (!me->gone) me->fill();
        });
    }
};

using AppRef = Ref<GAppInfo>;
static Strs types_of(GAppInfo *a)
{
    Strs v;
    for (auto **t = g_app_info_get_supported_types(a); t && *t; t++) v.push_back(*t);
    return v;
}
/* Cheetah's own programs, with only the kinds another program opens at present. */
static Vec<std::pair<AppRef, Strs>> cheetah_programs()
{
    Vec<std::pair<AppRef, Strs>> out;
    GList *all = g_app_info_get_all();
    for (GList *l = all; l; l = l->next) {
        auto a = own((GAppInfo *)l->data);
        const char *id = g_app_info_get_id(a);
        if (!id || !Str(id).starts_with("org.cheetah.")) continue;
        Strs types;
        for (auto &t : types_of(a)) {
            auto d = own(g_app_info_get_default_for_type(t.c_str(), false));
            if (!d.p || g_strcmp0(g_app_info_get_id(d), id)) types.push_back(t);
        }
        if (!types.empty()) out.emplace_back(a, types);
    }
    g_list_free(all);
    std::stable_sort(out.begin(), out.end(), [](auto &a, auto &b) { return fold(g_app_info_get_name(a.first)) < fold(g_app_info_get_name(b.first)); });
    return out;
}

struct Defaults : Pane {
    void build() override
    {
        static const Vec<std::pair<const char *, Strs>> KINDS = { { "Web browser", { "x-scheme-handler/http", "x-scheme-handler/https", "text/html", "x-scheme-handler/about", "application/xhtml+xml" } }, { "Mail", { "x-scheme-handler/mailto", "message/rfc822" } }, { "Text", { "text/plain", "text/markdown", "text/x-log", "text/csv", "application/json", "text/x-python", "text/x-csrc", "text/x-shellscript" } },
            { "Pictures", { "image/png", "image/jpeg", "image/gif", "image/webp", "image/tiff", "image/bmp", "image/svg+xml" } }, { "PDF documents", { "application/pdf" } }, { "Music", { "audio/mpeg", "audio/ogg", "audio/flac", "audio/x-wav", "audio/mp4", "audio/x-vorbis+ogg", "audio/x-opus+ogg" } }, { "Movies", { "video/mp4", "video/x-matroska", "video/webm", "video/x-msvideo", "video/quicktime", "video/mpeg", "video/ogg" } },
            { "Archives", { "application/zip", "application/x-tar", "application/x-compressed-tar", "application/x-7z-compressed", "application/vnd.rar", "application/x-xz-compressed-tar", "application/gzip" } }, { "Folders", { "inode/directory" } }, { "Calendar", { "text/calendar" } } };
        add(label("Double-clicked files and links open with these programs."));
        form();
        for (auto &[name, types] : KINDS) {
            GtkWidget *b = app_button(types[0].c_str()); size(b, 260, -1);
            auto *ch = GTK_APP_CHOOSER_BUTTON(b);
            auto folder = own(g_themed_icon_new("folder-open"));
            gtk_app_chooser_button_append_separator(ch); gtk_app_chooser_button_append_custom_item(ch, "other", "Other…", folder); gtk_combo_box_set_active(GTK_COMBO_BOX(b), 0);
            auto now = std::make_shared<AppRef>(own(g_app_info_get_default_for_type(types[0].c_str(), false)));
            on(b, "changed", [this, b, now, types = types] {
                auto a = own(gtk_app_chooser_get_app_info(GTK_APP_CHOOSER(b)));
                if (a.p && (!now->p || g_strcmp0(g_app_info_get_id(a), g_app_info_get_id(*now)))) { *now = a; use(a, types, false); }
            });
            on(b, "custom-item-activated", [this, types = types](GtkWidget *, Str) {
                choose_app(win->w, "Choose a program:", [me = Keep<Defaults>(this), types](GAppInfo *a) { if (!me->gone) me->use(a, types); });
            });
            row((Str(name) + ":").c_str(), { b });
        }
        GtkWidget *ours = button("Use Cheetah’s Programs…", [this] { take_over(); }); sensitive(ours, !cheetah_programs().empty());
        add(hbox({ nullptr, ours, nullptr }));
        add(note("Makes Finder, TextEdit, Preview, Player, Expander and the others open everything they can. Your web browser and mail program stay.", 70, .5, true));
    }
    void again() { after(150, [w = Keep<Prefs>(win)] { if (!w->gone) w->open_pane("defaults", true); }); }
    void take_over()
    {
        auto rows = cheetah_programs();
        Strs names;
        for (auto &r : rows) names.push_back(g_app_info_get_name(r.first));
        alert(win, "Do you want to open your files with Cheetah’s programs?", "This changes what opens in " + join(", ", names) + ". It counts for your other desktops too. You can choose others here again at any time.",
              { .buttons = { "Cancel", "Use Cheetah’s" }, .icon = "pref-defaults" }, [me = Keep<Defaults>(this), rows](Str b) {
            if (b != "Use Cheetah’s") return;
            Err e;
            for (auto &[a, types] : rows) { for (auto &t : types) if (!g_app_info_set_as_default_for_type(a, t.c_str(), &e)) break; if (e) break; }
            if (e) alert(me->win, "That could not be saved.", e.text());
            me->again();
        });
    }
    void use(GAppInfo *a, const Strs &types, bool reopen = true)
    {
        Strs can = types_of(a);
        for (auto &t : types) {
            if (t != types[0] && !can.empty() && !has(can, t)) continue;
            Err e;
            if (!g_app_info_set_as_default_for_type(a, t.c_str(), &e)) { alert(win, "That could not be saved.", e.text()); return; }
        }
        if (reopen) again();
    }
};

struct DateTime : Pane {
    GtkWidget *face, *automatic, *cal, *h, *m, *s, *shown, *sets, *areas, *city;
    std::map<Str, Strs> zones;
    bool own_change = false, fresh = true;
    guint timer = 0;

    static void walk_zones(const Str &top, const Str &rel, Strs &out)
    {
        for (auto &n : list_dir(path_join(top, rel))) {
            Str r = rel.empty() ? n : rel + "/" + n;
            if (r == "posix" || r == "right") continue;
            if (is_dir(path_join(top, r))) walk_zones(top, r, out);
            else if (read_or(path_join(top, r)).starts_with("TZif")) out.push_back(r);
        }
    }
    void build() override
    {
        face = gtk_drawing_area_new(); size(face, 150, 150); on(face, "draw", [this](GtkWidget *, cairo_t *cr) { draw(cr); });
        automatic = gtk_check_button_new_with_label("Set the date and time automatically");
        cal = gtk_calendar_new();
        time_t t = time(nullptr); struct tm now; localtime_r(&t, &now);
        gtk_calendar_select_month(GTK_CALENDAR(cal), now.tm_mon, now.tm_year + 1900); gtk_calendar_select_day(GTK_CALENDAR(cal), now.tm_mday);
        h = gtk_spin_button_new_with_range(0, 23, 1); m = gtk_spin_button_new_with_range(0, 59, 1); s = gtk_spin_button_new_with_range(0, 59, 1);
        for (auto *x : { h, m, s }) {
            gtk_entry_set_width_chars(GTK_ENTRY(x), 2); gtk_spin_button_set_wrap(GTK_SPIN_BUTTON(x), true);
            on(x, "output", [](GtkWidget *x) { gtk_entry_set_text(GTK_ENTRY(x), fmt("%02d", gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(x))).c_str()); return true; });
        }
        shown = label("", "aqua-strong", { .x = .5 });
        sets = hbox({ h, label(":"), m, label(":"), s, button("Set", [this] { set_time(); }) }, { .spacing = 4 });
        add(hbox({ nullptr, vbox({ face, shown }, { .spacing = 8 }), vbox({ automatic, cal, sets }, { .spacing = 8 }), nullptr }, { .spacing = 26 }));
        line(); form();
        areas = gtk_combo_box_text_new(); city = gtk_combo_box_text_new(); gtk_combo_box_set_wrap_width(GTK_COMBO_BOX(city), 0);
        Strs all = words_of(asked({ "timedatectl", "list-timezones" }));
        if (all.empty()) { walk_zones("/usr/share/zoneinfo", "", all); std::sort(all.begin(), all.end()); }
        for (auto &z : all) { Parts p = partition(z, "/"); if (!p.b.empty()) zones[p.a].push_back(p.b); }
        if (!has(zones["Etc"], "UTC")) zones["Etc"].push_back("UTC");
        std::sort(zones["Etc"].begin(), zones["Etc"].end());
        for (auto &[a, c] : zones) combo_add(areas, a, swap_all(a, "Etc", "Universal"));
        on(areas, "changed", [this] { cities(); }); on(city, "changed", [this] { set_zone(); });
        row("Time zone:", { areas, city });
        row("Menu bar:", { vbox({ check("menubar", "clock", "Show the date and time"), check("menubar", "clock_24h", "Use a 24-hour clock"), check("menubar", "clock_seconds", "Show seconds") }, { .spacing = 4 }) });
        add(hbox({ nullptr, button("Open the Clock", [] { spawn({ "cheetah-clock" }); }), nullptr }));
        on(automatic, "toggled", [this] { ntp(); });
        read(); tick(); timer = after(1000, [this] { tick(); return true; });
    }
    void closed() override { ::stop(timer); }
    void read()
    {
        std::map<Str, Str> f;
        for (auto &l : lines_of(asked({ "timedatectl", "show" }))) { Parts p = partition(l, "="); if (!p.sep.empty()) f[p.a] = p.b; }
        Str z = f["Timezone"];
        if (z.empty()) z = partition(real_path("/etc/localtime"), "zoneinfo/").b;
        if (z.empty()) z = "Etc/UTC";
        Parts p = partition(z, "/");
        own_change = true; set_active(automatic, f["NTP"] == "yes"); sensitive(automatic, f["CanNTP"] == "yes");
        if (!set_id(areas, p.b.empty() ? "Etc" : p.a)) gtk_combo_box_set_active(GTK_COMBO_BOX(areas), 0);
        set_id(city, p.b.empty() ? p.a : p.b); own_change = false;
        for (auto *x : { cal, sets }) sensitive(x, !active(automatic));
    }
    void cities()
    {
        bool was = own_change; own_change = true; combo_clear(city);
        for (auto &x : zones[combo_id(areas)]) combo_add(city, x, swap_all(swap_all(x, "_", " "), "/", ", "));
        own_change = was;
    }
    void tick()
    {
        time_t t = time(nullptr); struct tm now; localtime_r(&t, &now);
        set_label(shown, strftime_text(conf.flag("menubar", "clock_24h") ? "%H:%M:%S" : "%-I:%M:%S %p", now)); gtk_widget_queue_draw(face);
        if (active(automatic) || fresh) {
            gtk_spin_button_set_value(GTK_SPIN_BUTTON(h), now.tm_hour); gtk_spin_button_set_value(GTK_SPIN_BUTTON(m), now.tm_min); gtk_spin_button_set_value(GTK_SPIN_BUTTON(s), now.tm_sec);
            fresh = false;
        }
    }
    void draw(cairo_t *cr)
    {
        cairo_translate(cr, 75, 75);
        time_t t = time(nullptr); struct tm now; localtime_r(&t, &now);
        const int r = 68;
        cairo_arc(cr, 0, 0, r, 0, 7); cairo_set_source_rgb(cr, 1, 1, 1); cairo_fill_preserve(cr); cairo_set_source_rgb(cr, .5, .5, .55); cairo_set_line_width(cr, 3); cairo_stroke(cr);
        for (int k = 0; k < 60; k++) {
            cairo_save(cr); cairo_rotate(cr, k * M_PI / 30); cairo_set_line_width(cr, k % 5 == 0 ? 2 : 1); cairo_set_source_rgb(cr, .25, .25, .3);
            cairo_move_to(cr, 0, -r + 4); cairo_line_to(cr, 0, -r + (k % 5 == 0 ? 12 : 7)); cairo_stroke(cr); cairo_restore(cr);
        }
        cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
        const struct { double turn, len, wide; RGB c; } HANDS[] = { { (now.tm_hour % 12 + now.tm_min / 60.) / 12, .52, 5, { .1, .1, .15 } }, { (now.tm_min + now.tm_sec / 60.) / 60, .78, 3.4, { .1, .1, .15 } }, { now.tm_sec / 60., .82, 1.3, { .85, .1, .1 } } };
        for (auto &d : HANDS) {
            cairo_save(cr); cairo_rotate(cr, d.turn * 2 * M_PI); cairo_set_line_width(cr, d.wide); rgb(cr, d.c); cairo_move_to(cr, 0, 8); cairo_line_to(cr, 0, -r * d.len); cairo_stroke(cr); cairo_restore(cr);
        }
    }
    void say(const Strs &argv)
    {
        system(argv, [me = Keep<DateTime>(this)](int st, Str out, Str err) {
            if (me->gone) return;
            if (st) alert(me->win, "The clock could not be changed.", cut(strip(err.empty() ? out : err), 0, 300));
            after(400, [me] { if (!me->gone) me->read(); });
        });
    }
    void ntp()
    {
        for (auto *x : { cal, sets }) sensitive(x, !active(automatic));
        if (!own_change) say({ "timedatectl", "set-ntp", active(automatic) ? "true" : "false" });
    }
    void set_time()
    {
        guint y, mo, d;
        gtk_calendar_get_date(GTK_CALENDAR(cal), &y, &mo, &d);
        auto v = [](GtkWidget *x) { return gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(x)); };
        say({ "timedatectl", "set-time", fmt("%04d-%02d-%02d %02d:%02d:%02d", y, mo + 1, d, v(h), v(m), v(s)) });
    }
    void set_zone()
    {
        Str a = combo_id(areas), c = combo_id(city);
        if (own_change || c.empty()) return;
        say({ "timedatectl", "set-timezone", a == "Etc" && c == "UTC" ? "UTC" : a + "/" + c });
    }
};

struct Accounts : Pane {
    GtkWidget *pic;
    static Str face() { return expand_home("~/.face"); }

    void build() override
    {
        struct passwd *u = getpwuid(getuid());
        Str full = split(u && u->pw_gecos ? u->pw_gecos : "", ",")[0], login = u ? u->pw_name : "";
        pic = gtk_image_new(); show_face();
        GtkWidget *b = mk(GTK_TYPE_BUTTON, { { "tooltip-text", "Change the picture" }, { "relief", GTK_RELIEF_NONE } });
        gtk_container_add(GTK_CONTAINER(b), pic); on(b, "clicked", [this] { change_face(); });
        takes_files(b, [this](Strs p) { set_face(p[0]); });
        bool boss = admin() == "sudo";
        add(hbox({ b, vbox({ strong(full.empty() ? login : full), small("Short name: " + login), small(boss ? "This account can manage the computer" : "Standard account"),
                             hbox({ button("Picture…", [this] { change_face(); }), button("Change Password…", [] { terminal("echo 'Type your current password, then the new one twice.'; passwd; echo; read -p 'Press Return to close.' x"); }) }) }, { .spacing = 6 }) }, { .spacing = 18 }));
        line();
        add(label("Everyone on this computer:"));
        auto st = own(gtk_list_store_new(3, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING));
        GtkWidget *t = tree(st, true);
        for (auto &[n, c] : { std::pair{ "Name", 0 }, { "Short name", 1 }, { "Kind", 2 } }) gtk_tree_view_column_set_expand(column(t, n, c, { { "xpad", 4 } }), c == 0);
        Strs sudo;
        if (struct group *g = getgrnam("sudo")) for (char **x = g->gr_mem; *x; x++) sudo.push_back(*x);
        setpwent();
        while (struct passwd *p = getpwent()) {
            if (p->pw_uid < 1000 || p->pw_uid >= 60000) continue;
            Str n = split(p->pw_gecos ? p->pw_gecos : "", ",")[0];
            gtk_list_store_insert_with_values(st, nullptr, -1, 0, valid(n.empty() ? Str(p->pw_name) : n).c_str(), 1, p->pw_name, 2, has(sudo, p->pw_name) ? "Administrator" : "Standard", -1);
        }
        endpwent();
        add(framed(t, 480, 120), true);
        add(hbox({ button("New Account…", [this] { fresh(); }), nullptr }));
    }
    void show_face()
    {
        auto pb = own(gdk_pixbuf_new_from_file_at_scale(face().c_str(), 72, 72, true, nullptr));
        if (pb.p) gtk_image_set_from_pixbuf(GTK_IMAGE(pic), pb);
        else { gtk_image_set_from_icon_name(GTK_IMAGE(pic), "avatar-default", GTK_ICON_SIZE_INVALID); gtk_image_set_pixel_size(GTK_IMAGE(pic), 72); }
    }
    void change_face()
    {
        file_dialog(win, { .save = false, .title = "", .folder = "", .name = "", .folders = false, .filters = { { "Pictures", { "*.png", "*.jpg", "*.jpeg", "*.webp", "*.svg" } } } },
                    [me = Keep<Accounts>(this)](Str p) { if (!me->gone) me->set_face(p); });
    }
    void set_face(const Str &p)
    {
        Err e;
        auto pb = own(gdk_pixbuf_new_from_file(p.c_str(), &e));
        if (pb.p) {
            int W = gdk_pixbuf_get_width(pb), H = gdk_pixbuf_get_height(pb), n = std::min(W, H);
            auto sq = own(gdk_pixbuf_new_subpixbuf(pb, (W - n) / 2, (H - n) / 3, n, n));
            auto small = own(gdk_pixbuf_scale_simple(sq, 192, 192, GDK_INTERP_BILINEAR));
            gdk_pixbuf_save(small, face().c_str(), "png", &e, nullptr);
        }
        if (e) { alert(win, "The picture could not be used.", e.text()); return; }
        show_face();
    }
    void fresh()
    {
        ask_text(win, "Short name of the new account:", { .value = "", .ok = "Continue", .secret = false, .detail = "Small letters and digits. A Terminal window asks for the rest." }, [](Str t) {
            static const Re other("[^a-z0-9_-]");
            Str n = lstrip(cut(other.sub(lower(strip(t)), ""), 0, 32), "-0123456789");
            if (!n.empty()) terminal(admin() + " adduser " + n + "; echo; read -p 'Press Return to close.' x");
        });
    }
};

struct Software : Pane {
    GtkWidget *head, *when;
    Ref<GtkListStore> store;

    void build() override
    {
        head = strong("Checking…"); when = small("");
        add(hbox({ themed_icon("pref-software", 48), vbox({ head, when }, { .spacing = 4 }) }, { .spacing = 14 }));
        store = own(gtk_list_store_new(2, G_TYPE_STRING, G_TYPE_STRING));
        GtkWidget *t = tree(store, true);
        for (auto &[n, c] : { std::pair{ "Package", 0 }, { "New version", 1 } }) gtk_tree_view_column_set_expand(column(t, n, c, { { "xpad", 4 }, { "ellipsize", PANGO_ELLIPSIZE_END } }), true);
        add(framed(t, 480, 220), true);
        Str more;
        for (auto *c : { "gnome-software", "plasma-discover", "synaptic-pkexec" }) if (!which(c).empty()) { more = c; break; }
        Kids k;
        if (!more.empty()) k.push_back(button("Get More Programs…", [more] { spawn({ more }); }));
        k.push_back(nullptr); k.push_back(button("Check Now", [] {
            Str c = which("emerge").empty() ? admin() + " apt update" : admin() + " emaint sync -a && emerge --pretend --update --deep --newuse @world";
            terminal(c + "; echo; read -p 'Press Return to close.' x");
        }));
        k.push_back(button("Install…", [] {
            Str c = which("emerge").empty() ? admin() + " apt update && " + admin() + " apt upgrade"
                                            : admin() + " emaint sync -a && " + admin() + " emerge --ask --update --deep --newuse @world";
            terminal(c + "; echo; read -p 'Press Return to close.' x");
        }, true));
        add(hbox(k));
        add(small("Both buttons open a Terminal window, where an administrator's password is needed."));
        look();
    }
    void look()
    {
        if (!which("emerge").empty()) { set_label(head, "Check Now looks for updates in a Terminal window."); return; }
        if (which("apt").empty()) { set_label(head, "This computer does not use Debian packages."); return; }
        run_async({ "apt", "list", "--upgradable" }, [me = Keep<Software>(this)](int, Str out, Str) {
            if (me->gone) return;
            static const Re package("([^/\\s]+)/\\S+ (\\S+) ");
            gtk_list_store_clear(me->store);
            for (auto &l : lines_of(out)) if (Match m = package.match(l)) gtk_list_store_insert_with_values(me->store, nullptr, -1, 0, m[1].c_str(), 1, m[2].c_str(), -1);
            int n = count(me->store);
            set_label(me->head, !n ? "Your software is up to date." : fmt("%d update%s can be installed.", n, n == 1 ? "" : "s"));
        });
        time_t latest = 0;
        for (auto *p : { "/var/lib/apt/periodic/update-success-stamp", "/var/lib/apt/lists/partial", "/var/lib/apt/lists" }) { struct stat st; if (!stat(p, &st)) latest = std::max(latest, st.st_mtime); }
        if (latest) { struct tm t; localtime_r(&latest, &t); set_label(when, "Last checked: " + strftime_text("%A, %e %B, %H:%M", t)); }
    }
};

Infos system_panes()
{
    return { { "accounts", "My Account", "pref-accounts", "user password picture login account", make<Accounts> },
             { "datetime", "Date & Time", "pref-datetime", "date time zone clock ntp", make<DateTime> },
             { "defaults", "Default Programs", "pref-defaults", "default programs browser mail open with cheetah programs", make<Defaults> },
             { "shortcuts", "Shortcuts", "pref-shortcuts", "keyboard shortcuts keys commands hotkeys screenshot print screen picture grab capture folder", make<Shortcuts> },
             { "software", "Software Update", "pref-software", "updates install upgrade packages", make<Software> },
             { "windows", "Windows", "pref-windows", "focus title bar workspaces effects shadows compositing tiling snap", make<Windows> } };
}
}
