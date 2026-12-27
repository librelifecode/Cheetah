/* The shared pieces: see ui.h. */
#include "ui.h"

#include <clocale>
#include <cmath>
#include <cstring>
#include <ctime>
#include <gio/gdesktopappinfo.h>
#include <langinfo.h>

/* ---- settings ---- */
static const struct { const char *group, *key, *value; } DEFAULTS[] = {
#include "defaults.inc"
};
Config conf;

Str conf_path() { Str p = env("CHEETAH_CONFIG"); return p.empty() ? path_join(user_config(), "cheetah", "cheetah.conf") : p; }
const char *conf_default(View g, View k) { for (auto &d : DEFAULTS) if (g == d.group && k == d.key) return d.value; return nullptr; }

Config::Config() { load(); }

void Config::merge(Data &d, const Str &file)
{
    GKeyFile *k = g_key_file_new();
    if (g_key_file_load_from_file(k, file.c_str(), G_KEY_FILE_KEEP_COMMENTS, nullptr)) {
        char **groups = g_key_file_get_groups(k, nullptr);
        for (char **g = groups; *g; g++) {
            char **names = g_key_file_get_keys(k, *g, nullptr, nullptr);
            for (char **n = names; n && *n; n++) if (char *v = g_key_file_get_string(k, *g, *n, nullptr)) { d.put(*g, *n, v); g_free(v); }
            g_strfreev(names);
        }
        g_strfreev(groups);
    }
    g_key_file_free(k);
}

void Config::load()
{
    data = {};
    Strs dirs;
    for (auto *d = g_get_system_config_dirs(); *d; d++) dirs.insert(dirs.begin(), *d);
    for (auto &d : dirs) merge(data, path_join(d, "cheetah", "cheetah.conf"));
    system = data;
    merge(data, conf_path());
}

std::optional<Str> Config::raw(const char *g, const char *k) const { auto *v = data.find(g, k); return v ? std::optional<Str>(*v) : std::nullopt; }

static bool truth(View v) { Str s = lower(strip(v)); return s == "1" || s == "true" || s == "yes"; }

bool Config::flag(const char *g, const char *k, bool o) const
{
    if (auto v = raw(g, k)) return truth(*v);
    auto *d = conf_default(g, k);
    return d ? truth(d) : o;
}

int Config::whole(const char *g, const char *k, int o) const
{
    auto *d = conf_default(g, k);
    int def = d ? (int)to_real(d).value_or(0) : o;
    if (auto v = raw(g, k)) { auto n = to_real(*v); return n && std::isfinite(*n) ? (int)*n : def; }
    return def;
}

double Config::real(const char *g, const char *k, double o) const
{
    auto *d = conf_default(g, k);
    double def = d ? to_real(d).value_or(0) : o;
    if (auto v = raw(g, k)) return to_real(*v).value_or(def);
    return def;
}

Str Config::text(const char *g, const char *k, const char *o) const
{
    if (auto v = raw(g, k)) return *v;
    auto *d = conf_default(g, k);
    return d ? d : o;
}

Str Config::standard(const char *g, const char *k) const
{
    if (auto *v = system.find(g, k)) return *v;
    auto *d = conf_default(g, k);
    return d ? d : "";
}

void Config::put(const char *g, const char *k, const Arg &v)
{
    set_many(g, { { k, v.kind == Arg::TEXT ? Str(v.s) : v.kind == Arg::REAL ? real_text(v.d) : std::to_string(v.i) } });
}

/* Merges into the file on disk, so two programs never undo each other. */
void Config::set_many(const char *g, const Vec<std::pair<Str, Str>> &v)
{
    Str p = conf_path();
    GKeyFile *f = g_key_file_new();
    g_key_file_load_from_file(f, p.c_str(), G_KEY_FILE_KEEP_COMMENTS, nullptr);
    for (auto &x : v) { g_key_file_set_string(f, g, x.first.c_str(), x.second.c_str()); data.put(g, x.first, x.second); }
    make_dirs(dir_name(p), 0700);
    Err e;
    if (!g_key_file_save_to_file(f, p.c_str(), &e)) complain("The settings were not saved", e.text().c_str());
    g_key_file_free(f);
}

void Config::unset(const char *g, const char *k)
{
    Str p = conf_path();
    GKeyFile *f = g_key_file_new();
    if (g_key_file_load_from_file(f, p.c_str(), G_KEY_FILE_KEEP_COMMENTS, nullptr) && g_key_file_remove_key(f, g, k, nullptr)) g_key_file_save_to_file(f, p.c_str(), nullptr);
    g_key_file_free(f);
    data.at.erase({ g, k });
    if (auto *v = system.find(g, k)) data.put(g, k, *v);
}

/* in the order they were written */
Strs Config::keys(const char *g) const
{
    std::map<int, Str> in;
    for (auto &x : data.at) if (x.first.first == g) in[x.second.first] = x.first.second;
    Strs out;
    for (auto &x : in) out.push_back(x.second);
    return out;
}

int Config::watch(std::function<void()> fn)
{
    watchers.emplace_back(++last, std::move(fn));
    if (!monitor) {
        make_dirs(dir_name(conf_path()), 0700);
        auto f = own(g_file_new_for_path(conf_path().c_str()));
        monitor = g_file_monitor_file(f, G_FILE_MONITOR_WATCH_MOVES, nullptr, nullptr);
        if (monitor) on(monitor, "changed", [this] {
            stop(pending);
            pending = after(80, [this] {
                pending = 0; load();
                auto now = watchers;
                for (auto &w : now) for (auto &still : watchers) if (still.first == w.first) { w.second(); break; }
            });
        });
    }
    return last;
}

void Config::unwatch(int id) { std::erase_if(watchers, [&](auto &w) { return w.first == id; }); }

/* ---- colours ---- */
RGB hex(View s) { RGB c; for (int i = 0; i < 3; i++) c[i] = to_int(s.substr(1 + 2 * i, 2), 16).value_or(0) / 255.; return c; }
static RGB mix(const RGB &a, const RGB &b, double k) { RGB c; for (int i = 0; i < 3; i++) c[i] = a[i] + (b[i] - a[i]) * k; return c; }
static Accent made(const char *name, const char *title, const char *select, const char *gel) { RGB g = hex(gel); return { name, title, hex(select), mix(g, { 1, 1, 1 }, .40), g, mix(g, { 1, 1, 1 }, .50) }; }
const Vec<Accent> ACCENTS = {
    { "blue", "Blue", { .18, .44, .82 }, { .55, .75, .97 }, { .25, .52, .90 }, { .65, .90, 1 } },
    made("purple", "Purple", "#8453c4", "#9a6be0"),
    made("pink", "Pink", "#c9488a", "#e873ae"),
    made("red", "Red", "#cb3d36", "#e8605a"),
    made("orange", "Orange", "#c4620f", "#f0913a"),
    made("green", "Green", "#3b8736", "#5fb850"),
    made("teal", "Teal", "#1a828b", "#35aeb8"),
    { "graphite", "Graphite", { .33, .40, .49 }, { .62, .66, .73 }, { .45, .50, .58 }, { .78, .82, .87 } },
};
Str Accent::theme() const { return Str(title) == "Blue" ? "Cheetah" : Str("Cheetah-") + title; }
Str Accent::picture() const { return Str("Aqua ") + title + ".jpg"; }
const Accent &accent_named(View n) { for (auto &a : ACCENTS) if (n == a.name) return a; return ACCENTS[0]; }
const Accent &accent() { return accent_named(conf.text("appearance", "accent")); }
Str theme_for(View a, bool plain, bool dark) { return accent_named(a).theme() + (plain ? "-Plain" : "") + (dark ? "-Dark" : ""); }
bool dark() { return conf.flag("appearance", "dark"); }
bool pinstripes() { return conf.flag("appearance", "pinstripes"); }
RGB ink() { return dark() ? RGB{ .90, .90, .92 } : RGB{ 0, 0, 0 }; }

/* ---- signals and properties ---- */
void set_value(GValue *v, const Arg &a)
{
    int64_t i = a.kind == Arg::REAL ? (int64_t)a.d : a.i;
    switch (G_TYPE_FUNDAMENTAL(G_VALUE_TYPE(v))) {
    case G_TYPE_BOOLEAN: g_value_set_boolean(v, a.kind == Arg::POINTER ? a.p != nullptr : i != 0); break;
    case G_TYPE_INT: g_value_set_int(v, (int)i); break;
    case G_TYPE_UINT: g_value_set_uint(v, (guint)i); break;
    case G_TYPE_LONG: g_value_set_long(v, i); break;
    case G_TYPE_ULONG: g_value_set_ulong(v, i); break;
    case G_TYPE_INT64: g_value_set_int64(v, i); break;
    case G_TYPE_UINT64: g_value_set_uint64(v, i); break;
    case G_TYPE_ENUM: g_value_set_enum(v, (int)i); break;
    case G_TYPE_FLAGS: g_value_set_flags(v, (guint)i); break;
    case G_TYPE_FLOAT: g_value_set_float(v, (float)(a.kind == Arg::REAL ? a.d : (double)a.i)); break;
    case G_TYPE_DOUBLE: g_value_set_double(v, a.kind == Arg::REAL ? a.d : (double)a.i); break;
    case G_TYPE_STRING: if (a.kind == Arg::TEXT) g_value_take_string(v, g_strndup(a.s.data(), a.s.size())); else g_value_set_string(v, nullptr); break;
    case G_TYPE_OBJECT: case G_TYPE_INTERFACE: g_value_set_object(v, (gpointer)a.p); break;
    case G_TYPE_BOXED: g_value_set_boxed(v, a.p); break;
    case G_TYPE_POINTER: g_value_set_pointer(v, (gpointer)a.p); break;
    case G_TYPE_VARIANT: g_value_set_variant(v, (GVariant *)a.p); break;
    default:
        if (G_VALUE_TYPE(v) == G_TYPE_GTYPE) g_value_set_gtype(v, (GType)i);
        else g_warning("cannot set a value of type %s", G_VALUE_TYPE_NAME(v));
    }
}

void emit(gpointer o, const char *signal) { g_signal_emit_by_name(o, signal); }

static GValue value_for(GObjectClass *c, const Prop &p)
{
    GValue v = G_VALUE_INIT;
    GParamSpec *s = g_object_class_find_property(c, p.name);
    if (!s) g_error("%s has no property %s", G_OBJECT_CLASS_NAME(c), p.name);
    g_value_init(&v, s->value_type); set_value(&v, p.value);
    return v;
}

void set(gpointer o, Props ps)
{
    for (auto &p : ps) { GValue v = value_for(G_OBJECT_GET_CLASS(o), p); g_object_set_property(G_OBJECT(o), p.name, &v); g_value_unset(&v); }
}

gpointer make_(GType t, Props ps)
{
    auto *c = (GObjectClass *)g_type_class_ref(t);
    Vec<const char *> names;
    Vec<GValue> values;
    for (auto &p : ps) { names.push_back(p.name); values.push_back(value_for(c, p)); }
    gpointer o = g_object_new_with_properties(t, names.size(), names.data(), values.data());
    if (GTK_IS_ADJUSTMENT(o)) for (size_t i = 0; i < names.size(); i++) if (!strcmp(names[i], "value")) g_object_set_property(G_OBJECT(o), "value", &values[i]);     // once more, as PyGObject does: before the limits were there it was cut to 0
    for (auto &v : values) g_value_unset(&v);
    g_type_class_unref(c);
    return o;
}

int get_int(gpointer o, const char *n) { GValue v = G_VALUE_INIT; g_object_get_property(G_OBJECT(o), n, &v); int i = from_value<int>(&v); g_value_unset(&v); return i; }
bool get_flag(gpointer o, const char *n) { return get_int(o, n); }
Str get_text(gpointer o, const char *n) { char *s = nullptr; g_object_get(o, n, &s, nullptr); return take(s); }
void style(GtkWidget *w, const char *classes, bool on)
{
    for (auto &c : words_of(classes)) (on ? gtk_style_context_add_class : gtk_style_context_remove_class)(gtk_widget_get_style_context(w), c.c_str());
}

/* ---- menus ---- */
Items operator+(Items a, const Items &b) { a.insert(a.end(), b.begin(), b.end()); return a; }

Ref<GMenu> build_menu(const Items &spec)
{
    auto menu = own(g_menu_new()), section = own(g_menu_new());
    auto flush = [&] {
        if (g_menu_model_get_n_items(G_MENU_MODEL(section.p))) g_menu_append_section(menu, nullptr, G_MENU_MODEL(section.p));
        section = own(g_menu_new());
    };
    for (auto &e : spec) switch (e.kind) {
        case Item::LINE: flush(); break;
        case Item::SECTION: flush(); g_menu_append_section(menu, nullptr, e.model); break;
        case Item::SUB: g_menu_append_submenu(section, e.label.c_str(), G_MENU_MODEL(build_menu(e.sub).p)); break;
        case Item::SUBMODEL: g_menu_append_submenu(section, e.label.c_str(), e.model); break;
        case Item::ITEM: {
            auto it = own(g_menu_item_new(e.label.c_str(), nullptr));
            g_menu_item_set_detailed_action(it, e.action.c_str());
            if (!e.accel.empty()) g_menu_item_set_attribute(it, "accel", "s", e.accel.c_str());
            g_menu_append_item(section, it); }
    }
    flush();
    return menu;
}

void fill_menu(GMenu *menu, const Items &spec)
{
    auto fresh = build_menu(spec);
    g_menu_remove_all(menu);
    for (int i = 0; i < g_menu_model_get_n_items(G_MENU_MODEL(fresh.p)); i++) { auto it = own(g_menu_item_new_from_model(G_MENU_MODEL(fresh.p), i)); g_menu_append_item(menu, it); }
}

GtkWidget *popup(GtkWidget *w, const Items &spec, const void *event)
{
    GtkWidget *m = gtk_menu_new_from_model(G_MENU_MODEL(build_menu(spec).p));
    gtk_menu_attach_to_widget(GTK_MENU(m), w, nullptr); gtk_menu_popup_at_pointer(GTK_MENU(m), (const GdkEvent *)event);
    return m;
}

const Item EDIT("Edit", Items{ { "Undo", "win.undo", "<Primary>z" }, { "Redo", "win.redo", "<Primary><Shift>z" }, nullptr, { "Cut", "win.cut", "<Primary>x" }, { "Copy", "win.copy", "<Primary>c" },
                               { "Paste", "win.paste", "<Primary>v" }, { "Delete", "win.delete" }, { "Select All", "win.select-all", "<Primary>a" } });
const Item EDIT_PLAIN("Edit", Items{ { "Cut", "win.cut", "<Primary>x" }, { "Copy", "win.copy", "<Primary>c" }, { "Paste", "win.paste", "<Primary>v" }, { "Select All", "win.select-all", "<Primary>a" } });
const Item WINDOW("Window", Items{ { "Minimize", "win.minimize", "<Super>m" }, { "Zoom", "win.zoom" }, nullptr, { "Bring All to Front", "app.front" } });
const Item HELP("Help", Items{ { "Cheetah Help", "app.help", "F1" } });

static GSimpleAction *add(GActionMap *map, GSimpleAction *a) { g_action_map_add_action(map, G_ACTION(a)); g_object_unref(a); return a; }

GSimpleAction *Actions::act(const char *name, std::function<void()> f)
{
    auto *a = g_simple_action_new(name, nullptr);
    on(a, "activate", [f = std::move(f)] { f(); });
    return add(map, a);
}

GSimpleAction *Actions::act_flag(const char *name, bool state, std::function<void(bool)> f)
{
    auto *a = g_simple_action_new_stateful(name, nullptr, g_variant_new_boolean(state));
    on(a, "activate", [f = std::move(f)](GSimpleAction *a) {
        GVariant *s = g_action_get_state(G_ACTION(a));
        bool now = !g_variant_get_boolean(s);
        g_variant_unref(s); g_simple_action_set_state(a, g_variant_new_boolean(now)); f(now);
    });
    return add(map, a);
}

GSimpleAction *Actions::act_text(const char *name, View state, std::function<void(Str)> f)
{
    auto *a = g_simple_action_new_stateful(name, G_VARIANT_TYPE_STRING, g_variant_new_string(Str(state).c_str()));
    on(a, "activate", [f = std::move(f)](GSimpleAction *a, GVariant *p) { Str v = g_variant_get_string(p, nullptr); g_simple_action_set_state(a, p); f(v); });
    return add(map, a);
}

GSimpleAction *Actions::act_param(const char *name, std::function<void(Str)> f)
{
    auto *a = g_simple_action_new(name, G_VARIANT_TYPE_STRING);
    on(a, "activate", [f = std::move(f)](GSimpleAction *, GVariant *p) { f(g_variant_get_string(p, nullptr)); });
    return add(map, a);
}

static GSimpleAction *action(GActionMap *m, const char *n) { auto *a = g_action_map_lookup_action(m, n); return a ? G_SIMPLE_ACTION(a) : nullptr; }
void Actions::enable(const char *n, bool on) { if (auto *a = action(map, n)) g_simple_action_set_enabled(a, on); }
void Actions::set_state(const char *n, bool on) { if (auto *a = action(map, n)) g_simple_action_set_state(a, g_variant_new_boolean(on)); }
void Actions::set_state(const char *n, View v) { if (auto *a = action(map, n)) g_simple_action_set_state(a, g_variant_new_string(Str(v).c_str())); }

/* ---- programs ---- */
App *the_app;
void start_gtk(int *argc, char ***argv) { gtk_init_check(argc, argv); }          // without a display it goes on: a running copy may take the command line
bool in_cheetah() { return has(env("XDG_CURRENT_DESKTOP"), "Cheetah"); }

void prepare(const char *ident, const char *name, const char *icon)
{
    g_set_prgname(ident); g_set_application_name(name);
    if (gdk_display_get_default()) gdk_set_program_class(name);
    gtk_window_set_default_icon_name(icon);
    GtkSettings *s = gdk_screen_get_default() ? gtk_settings_get_default() : nullptr;
    if (!s) return;
    if (!in_cheetah()) {                                                // look right on other desktops too
        auto theme = [] { return theme_for(conf.text("appearance", "accent"), !pinstripes(), dark()); };
        set(s, { { "gtk-theme-name", theme() }, { "gtk-icon-theme-name", "Cheetah" }, { "gtk-font-name", conf.text("appearance", "font") } });
        conf.watch([=] { if (get_text(s, "gtk-theme-name") != theme()) set(s, { { "gtk-theme-name", theme() } }); });
    }
    if (!g_getenv("GTK_OVERLAY_SCROLLING")) set(s, { { "gtk-overlay-scrolling", false } });
}

void App::create(int flags)
{
    the_app = this;
    hold();
    app = gtk_application_new(ident, (GApplicationFlags)flags);
    map = G_ACTION_MAP(app);
    prepare(ident, name, icon);
    on(app, "startup", [this] {
        act("about", [this] { about(name, icon, blurb); });
        act("quit", [this] { act_quit(); });
        act("front", [this] { auto v = windows(); for (size_t i = v.size(); i--;) gtk_window_present(v[i]); });
        act("help", [this] { act_help(); });
        if (has_preferences) act("preferences", [this] { act_preferences(); });
        actions();
        auto bar = own(g_menu_new());
        if (!get_flag(gtk_settings_get_default(), "gtk-shell-shows-menubar")) {
            Items extra{ { Str("About ") + name, "app.about" }, nullptr };
            if (has_preferences) extra = extra + Items{ { "Preferences…", "app.preferences" }, nullptr };
            extra.push_back({ Str("Quit ") + name, "app.quit", "<Primary>q" });
            g_menu_append_submenu(bar, name, G_MENU_MODEL(build_menu(extra).p));
        } else { const char *keys[] = { "<Primary>q", nullptr }; gtk_application_set_accels_for_action(app, "app.quit", keys); }
        for (auto &m : menus()) g_menu_append_submenu(bar, m.label.c_str(), m.model ? m.model.p : G_MENU_MODEL(build_menu(m.sub).p));
        gtk_application_set_menubar(app, G_MENU_MODEL(bar.p));
        startup();
    });
    on(app, "activate", [this] { activate(); });
    if (flags & G_APPLICATION_HANDLES_COMMAND_LINE) on(app, "command-line", [this](GApplication *, GApplicationCommandLine *cl) {
        int n;
        char **v = g_application_command_line_get_arguments(cl, &n);
        Strs args;
        for (int i = 1; i < n; i++) args.push_back(v[i]);
        g_strfreev(v);
        try { return command_line(cl, args); }                          // an error must still answer the program that sent the command line, or that one waits for ever
        catch (const std::exception &e) { complain("in the command line", e.what()); return 1; }
    });
    on(app, "shutdown", [this] { shutdown(); });
}

int App::run(int argc, char **argv)
{
    int r = g_application_run(G_APPLICATION(app), argc, argv);
    fflush(stdout);
    return r;
}

Items App::menus() { return { { "File", Items{ { "Close", "win.close", "<Primary>w" } } }, EDIT_PLAIN, WINDOW, HELP }; }

Vec<GtkWindow *> App::windows()
{
    Vec<GtkWindow *> v;
    for (GList *l = gtk_application_get_windows(app); l; l = l->next) v.push_back(GTK_WINDOW(l->data));
    return v;
}

GtkWindow *App::active() { return gtk_application_get_active_window(app); }
Vec<Window *> App::own_windows() { Vec<Window *> v; for (auto *w : windows()) if (auto *x = dynamic_cast<Window *>(Win::of(w))) v.push_back(x); return v; }

void App::act_quit()
{
    Vec<Ref<GtkWindow>> all;
    for (auto *w : windows()) all.emplace_back(w);
    for (auto &w : all) {
        if (auto *x = dynamic_cast<Window *>(Win::of(w.p))) { Keep<Window> k(x); x->act_close(); if (x->quit_pending) return; }
        else gtk_widget_destroy(GTK_WIDGET(w.p));
    }
    if (windows().empty()) g_application_quit(G_APPLICATION(app));
}

void App::act_help() { open_help(help_topic); }

/* ---- windows ---- */
Win *Win::of(gpointer w) { return w ? (Win *)g_object_get_data(G_OBJECT(w), "cheetah-window") : nullptr; }

void Win::adopt(GtkWindow *window)
{
    w = window; g_object_ref_sink(w); hold();
    g_object_set_data(G_OBJECT(w), "cheetah-window", this);
    if (G_IS_ACTION_MAP(w)) map = G_ACTION_MAP(w);
    on(w, "destroy", [this] {
        if (gone) return;
        gone = true; destroyed(); g_object_set_data(G_OBJECT(w), "cheetah-window", nullptr);
        idle([this] { drop(); });
    });
}

Win::~Win() { if (w) g_object_unref(w); }
unsigned long Win::xid() { return x11::xid(gtk_widget_get_window(widget())); }

/* The ridged corner you drag to resize. */
static GtkWidget *growbox()
{
    GtkWidget *g = mk(GTK_TYPE_DRAWING_AREA, { { "halign", GTK_ALIGN_END }, { "valign", GTK_ALIGN_END } });
    gtk_widget_set_size_request(g, 15, 15); gtk_widget_add_events(g, GDK_BUTTON_PRESS_MASK);
    on(g, "draw", [](GtkWidget *, cairo_t *cr) {
        cairo_set_line_width(cr, 1);
        for (int k : { 0, 4, 8 }) {
            cairo_set_source_rgba(cr, 1, 1, 1, .9); cairo_move_to(cr, 14.5, 3.5 + k); cairo_line_to(cr, 3.5 + k, 14.5); cairo_stroke(cr);
            cairo_set_source_rgba(cr, .42, .42, .45, .9); cairo_move_to(cr, 14.5, 2.5 + k); cairo_line_to(cr, 2.5 + k, 14.5); cairo_stroke(cr);
        }
    });
    on(g, "button-press-event", [](GtkWidget *g, GdkEventButton *e) {
        if (e->button == 1) gtk_window_begin_resize_drag(GTK_WINDOW(gtk_widget_get_toplevel(g)), GDK_WINDOW_EDGE_SOUTH_EAST, 1, (int)e->x_root, (int)e->y_root, e->time);
        return true;
    });
    return g;
}

Window::Window(App *a, View name, int width, int height, bool resizable, bool corner) : app(a)
{
    adopt(GTK_WINDOW(mk(GTK_TYPE_APPLICATION_WINDOW, { { "application", a->app }, { "title", name } })));
    gtk_application_window_set_show_menubar(GTK_APPLICATION_WINDOW(w), true);
    if (width) gtk_window_set_default_size(w, width, height);
    gtk_window_set_resizable(w, resizable);
    box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    overlay = gtk_overlay_new();
    gtk_container_add(GTK_CONTAINER(overlay), box);
    if (resizable && corner) {
        grow = growbox(); gtk_overlay_add_overlay(GTK_OVERLAY(overlay), grow);
        on(w, "window-state-event", [this](GtkWidget *, GdkEventWindowState *e) { gtk_widget_set_visible(grow, !(e->new_window_state & GDK_WINDOW_STATE_FULLSCREEN)); });
    }
    gtk_container_add(GTK_CONTAINER(w), overlay);
    on(w, "delete-event", [this] { return on_close(); });
    act("close", [this] { act_close(); });
    act("minimize", [this] { gtk_window_iconify(w); });
    act("zoom", [this] { act_zoom(); });
    act("cut", [this] { act_cut(); });
    act("copy", [this] { act_copy(); });
    act("paste", [this] { act_paste(); });
    act("select-all", [this] { act_select_all(); });
}

Window::~Window() { delete toolbar; }
void Window::act_close() { Keep<Window> k(this); if (!on_close()) destroy(); }
void Window::act_zoom() { if (gtk_window_is_maximized(w)) gtk_window_unmaximize(w); else gtk_window_maximize(w); }

bool Window::pass_on(const char *signal)
{
    GtkWidget *f = gtk_window_get_focus(w);
    if (!f || !g_signal_lookup(signal, G_OBJECT_TYPE(f))) return false;
    emit(f, signal);
    return true;
}

void Window::act_select_all()
{
    GtkWidget *f = gtk_window_get_focus(w);
    if (!f) return;
    if (GTK_IS_EDITABLE(f)) gtk_editable_select_region(GTK_EDITABLE(f), 0, -1);
    else if (GTK_IS_TEXT_VIEW(f)) g_signal_emit_by_name(f, "select-all", true);
    else if (GTK_IS_TREE_VIEW(f)) gtk_tree_selection_select_all(gtk_tree_view_get_selection(GTK_TREE_VIEW(f)));
    else if (GTK_IS_LABEL(f)) gtk_label_select_region(GTK_LABEL(f), 0, -1);
}

void Window::set_modified(bool on)
{
    if (on == modified) return;
    modified = on;
    if (xid()) x11::set_longs(xid(), "_CHEETAH_MODIFIED", { on });
}

Toolbar *Window::add_toolbar(bool visible)
{
    toolbar = new Toolbar;
    pack(box, toolbar->w);
    gtk_widget_set_no_show_all(toolbar->w, true); gtk_widget_set_visible(toolbar->w, visible);
    act("toggle-toolbar", [this] { toggle_toolbar(); });
    on(w, "realize", [this] { x11::set_longs(xid(), "_CHEETAH_TOOLBAR_PILL", { 1 }); });
    return toolbar;
}

void Window::toggle_toolbar() { show(toolbar->w, !gtk_widget_get_visible(toolbar->w)); }

Toolbar::Toolbar() : w(gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 2)) { style(w, "toolbar"); }
BigButton Toolbar::tool(const char *icon, const char *text, std::function<void()> fn, int size, const char *tip)
{
    BigButton b = big_button(icon, text, std::move(fn), size, tip);
    pack(w, b); gtk_widget_show_all(b);
    return b;
}

GtkWidget *Toolbar::add(GtkWidget *x, const char *text, bool end)
{
    if (text) {
        GtkWidget *v = mk(GTK_TYPE_BOX, { { "orientation", GTK_ORIENTATION_VERTICAL }, { "spacing", 2 }, { "valign", GTK_ALIGN_END } });
        gtk_widget_set_valign(x, GTK_ALIGN_CENTER);
        pack(v, x, true);
        GtkWidget *l = gtk_label_new(text); style(l, "aqua-small"); pack(v, l);
        margins(v, 6, 6, -1, 3);
        x = v;
    }
    if (end) pack_end(w, x); else pack(w, x);
    gtk_widget_show_all(x);
    return x;
}

void Toolbar::space(bool expand, bool line)
{
    GtkWidget *s = line ? gtk_separator_new(GTK_ORIENTATION_VERTICAL) : gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    if (line) margins(s, 6, 6, 4, 4);
    pack(w, s, expand); gtk_widget_show(s);
}

BigButton big_button(const char *icon, const char *text, std::function<void()> fn, int size, const char *tip)
{
    BigButton b;
    b.button = mk(GTK_TYPE_BUTTON, { { "relief", GTK_RELIEF_NONE }, { "can-focus", false } });
    style(b.button, "big-tool");
    GtkWidget *v = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    b.image = gtk_image_new_from_icon_name(icon, GTK_ICON_SIZE_INVALID); gtk_image_set_pixel_size(GTK_IMAGE(b.image), size);
    pack(v, b.image);
    b.text = gtk_label_new(text); pack(v, b.text);
    gtk_container_add(GTK_CONTAINER(b.button), v);
    if (fn) on(b.button, "clicked", [fn = std::move(fn)] { fn(); });
    if (tip) gtk_widget_set_tooltip_text(b.button, tip);
    return b;
}

/* ---- widgets ---- */
void pack(GtkWidget *b, GtkWidget *w, bool grow, int pad) { gtk_box_pack_start(GTK_BOX(b), w, grow, grow, pad); }
void pack_end(GtkWidget *b, GtkWidget *w, bool grow, int pad) { gtk_box_pack_end(GTK_BOX(b), w, grow, grow, pad); }

static GtkWidget *a_box(GtkOrientation o, const Kids &kids, int spacing, int margin)
{
    GtkWidget *b = gtk_box_new(o, spacing);
    gtk_container_set_border_width(GTK_CONTAINER(b), margin);
    for (auto &k : kids) pack(b, k.w ? k.w : gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0), k.grow);
    return b;
}
GtkWidget *hbox(const Kids &k, BoxLook o) { return a_box(GTK_ORIENTATION_HORIZONTAL, k, o.spacing < 0 ? 8 : o.spacing, o.margin); }
GtkWidget *vbox(const Kids &k, BoxLook o) { return a_box(GTK_ORIENTATION_VERTICAL, k, o.spacing < 0 ? 6 : o.spacing, o.margin); }

GtkWidget *label(View text, const char *classes, LabelLook o)
{
    GtkWidget *w = mk(GTK_TYPE_LABEL, { { "xalign", o.x } });
    auto *l = GTK_LABEL(w);
    if (o.y >= 0) gtk_label_set_yalign(l, o.y);
    if (o.width) gtk_label_set_width_chars(l, o.width);
    if (o.max) gtk_label_set_max_width_chars(l, o.max);
    if (o.ellipsize) gtk_label_set_ellipsize(l, (PangoEllipsizeMode)o.ellipsize);
    if (o.justify >= 0) gtk_label_set_justify(l, (GtkJustification)o.justify);
    (o.markup ? gtk_label_set_markup : gtk_label_set_text)(l, Str(text).c_str());
    style(w, classes);
    if (o.wrap) { gtk_label_set_line_wrap(l, true); gtk_label_set_max_width_chars(l, o.max ? o.max : 46); }
    if (o.select) gtk_label_set_selectable(l, true);
    return w;
}
void set_label(GtkWidget *l, View t) { gtk_label_set_text(GTK_LABEL(l), Str(t).c_str()); }
Str label_text(GtkWidget *l) { return gtk_label_get_text(GTK_LABEL(l)); }

GtkWidget *button(View text, std::function<void()> fn, bool def, int width)
{
    GtkWidget *b = gtk_button_new_with_label(Str(text).c_str());
    if (fn) on(b, "clicked", [fn = std::move(fn)] { fn(); });
    if (width) gtk_widget_set_size_request(b, width, -1);
    if (def) { gtk_widget_set_can_default(b, true); style(b, "default"); }
    return b;
}

GtkWidget *app_button(const char *kind, bool dialog_item)
{
    GtkWidget *b = gtk_app_chooser_button_new(kind);
    gtk_app_chooser_button_set_show_default_item(GTK_APP_CHOOSER_BUTTON(b), true);
    if (dialog_item) gtk_app_chooser_button_set_show_dialog_item(GTK_APP_CHOOSER_BUTTON(b), true);
    GtkTreeModel *m = gtk_combo_box_get_model(GTK_COMBO_BOX(b));
    auto now = own(g_app_info_get_default_for_type(kind, false));
    GtkTreeIter i;
    for (bool more = gtk_tree_model_get_iter_first(m, &i); more;) {     // hidden launchers repeat a program under the same name
        GAppInfo *a = nullptr;
        gtk_tree_model_get(m, &i, 0, &a, -1);
        bool drop = a && !g_app_info_should_show(a) && !(now && !g_strcmp0(g_app_info_get_id(a), g_app_info_get_id(now)));
        if (a) g_object_unref(a);
        more = drop ? gtk_list_store_remove(GTK_LIST_STORE(m), &i) : gtk_tree_model_iter_next(m, &i);
    }
    return b;
}

GtkWidget *scrolled(GtkWidget *child, ScrollLook o)
{
    GtkWidget *w = mk(GTK_TYPE_SCROLLED_WINDOW, { { "hscrollbar-policy", o.h }, { "vscrollbar-policy", o.v } });
    auto *s = GTK_SCROLLED_WINDOW(w);
    gtk_scrolled_window_set_overlay_scrolling(s, false);
    if (o.frame) gtk_scrolled_window_set_shadow_type(s, GTK_SHADOW_IN);
    if (child) gtk_container_add(GTK_CONTAINER(w), child);
    GtkWidget *hb = gtk_scrolled_window_get_hscrollbar(s), *vb = gtk_scrolled_window_get_vscrollbar(s);
    auto *ha = gtk_scrolled_window_get_hadjustment(s), *va = gtk_scrolled_window_get_vadjustment(s);
    auto watch = [](GtkWidget *bar, GtkAdjustment *adj) { on(adj, "changed", [bar = Ref<GtkWidget>(bar)](GtkAdjustment *a) { gtk_widget_set_sensitive(bar, gtk_adjustment_get_upper(a) > gtk_adjustment_get_page_size(a) + 1); }); };
    watch(vb, va); watch(hb, ha);                                       // an empty track when there is nothing to scroll
    if (o.corner) {
        auto fix = [hb = Ref<GtkWidget>(hb), vb = Ref<GtkWidget>(vb), ha] {
            bool under = gtk_widget_get_child_visible(hb) && gtk_widget_get_visible(hb) && gtk_adjustment_get_upper(ha) > gtk_adjustment_get_page_size(ha) + 1;
            gtk_widget_set_margin_bottom(vb, under ? 0 : 15);
        };
        fix(); on(ha, "changed", fix);
    }
    return w;
}

GtkWidget *themed_icon(const char *n, int size) { GtkWidget *i = gtk_image_new_from_icon_name(n, GTK_ICON_SIZE_DIALOG); gtk_image_set_pixel_size(GTK_IMAGE(i), size); return i; }
GtkWidget *themed_icon(GIcon *n, int size) { GtkWidget *i = gtk_image_new_from_gicon(n, GTK_ICON_SIZE_DIALOG); gtk_image_set_pixel_size(GTK_IMAGE(i), size); return i; }
Str entry_text(GtkWidget *e) { return gtk_entry_get_text(GTK_ENTRY(e)); }
void set_entry(GtkWidget *e, const Str &t) { gtk_entry_set_text(GTK_ENTRY(e), t.c_str()); }
Vec<GtkWidget *> children(GtkWidget *w) { Vec<GtkWidget *> v; GList *l = gtk_container_get_children(GTK_CONTAINER(w)); for (GList *i = l; i; i = i->next) v.push_back(GTK_WIDGET(i->data)); g_list_free(l); return v; }
void clear(GtkWidget *w) { for (auto *c : children(w)) gtk_widget_destroy(c); }

void margins(GtkWidget *w, int s, int e, int t, int b)
{
    if (s >= 0) gtk_widget_set_margin_start(w, s);
    if (e >= 0) gtk_widget_set_margin_end(w, e);
    if (t >= 0) gtk_widget_set_margin_top(w, t);
    if (b >= 0) gtk_widget_set_margin_bottom(w, b);
}

/* ---- questions ---- */
GtkWidget *alert(Parent parent, View text, View detail, AlertLook o, std::function<void(Str)> done)
{
    GtkWidget *w = mk(GTK_TYPE_DIALOG, { { "transient-for", parent.w }, { "modal", true }, { "title", "" } });
    auto *d = GTK_DIALOG(w);
    gtk_window_set_resizable(GTK_WINDOW(w), false); gtk_window_set_skip_taskbar_hint(GTK_WINDOW(w), parent.w != nullptr);
    const char *app_icon = gtk_window_get_default_icon_name();
    GtkWidget *pic = gtk_overlay_new();
    gtk_container_add(GTK_CONTAINER(pic), themed_icon(o.icon, 56));
    if (app_icon && *app_icon && g_str_has_prefix(o.icon, "dialog-warning")) {
        GtkWidget *badge = themed_icon(app_icon, 26);
        gtk_widget_set_halign(badge, GTK_ALIGN_END); gtk_widget_set_valign(badge, GTK_ALIGN_END); gtk_overlay_add_overlay(GTK_OVERLAY(pic), badge);
    }
    gtk_widget_set_valign(pic, GTK_ALIGN_START);
    GtkWidget *msg = vbox({ label(text, "aqua-strong", { .wrap = true, .max = 48, .width = 36 }) }, { .spacing = 8 });
    if (!detail.empty()) pack(msg, label(detail, "aqua-small", { .wrap = true, .max = 54 }));
    if (o.extra) pack(msg, o.extra, false, 4);
    GtkWidget *row = hbox({ pic, X(msg) }, { .spacing = 16 });
    margins(row, 22, 22, 18, 14);
    pack(gtk_dialog_get_content_area(d), row, true);
    Str def = o.def.empty() ? o.buttons.back() : o.def;
    for (size_t i = 0; i < o.buttons.size(); i++) {
        GtkWidget *b = gtk_dialog_add_button(d, o.buttons[i].c_str(), (int)i + 1);
        if (o.buttons[i] == def) { gtk_widget_set_can_default(b, true); style(b, "default"); gtk_dialog_set_default_response(d, (int)i + 1); }
    }
    on(w, "response", [buttons = o.buttons, done = std::move(done)](GtkWidget *w, int r) {
        Str name = r >= 1 && r <= (int)buttons.size() ? buttons[r - 1] : has(buttons, "Cancel") ? "Cancel" : "";
        Ref<GtkWidget> keep(w);
        gtk_widget_hide(w);
        try { if (done) done(name); }                                   // before it is destroyed, which empties any entry in extra
        catch (...) { gtk_widget_destroy(w); throw; }
        gtk_widget_destroy(w);
    });
    gtk_widget_show_all(w); gtk_window_present(GTK_WINDOW(w));
    return w;
}

GtkWidget *ask_text(Parent parent, View text, AskLook o, std::function<void(Str)> done)
{
    GtkWidget *e = mk(GTK_TYPE_ENTRY, { { "text", o.value }, { "activates-default", true }, { "visibility", !o.secret } });
    alert(parent, text, o.detail, { .buttons = { "Cancel", o.ok }, .icon = o.secret ? "dialog-password" : "dialog-question", .def = "", .extra = e },
          [e, ok = o.ok, done = std::move(done)](Str b) { if (b == ok && done) done(entry_text(e)); });
    gtk_widget_grab_focus(e);
    return e;
}

static GtkWidget *chooser(Parent parent, const FileLook &o, bool many, std::function<void(Strs)> done)
{
    auto action = o.save ? GTK_FILE_CHOOSER_ACTION_SAVE : o.folders ? GTK_FILE_CHOOSER_ACTION_SELECT_FOLDER : GTK_FILE_CHOOSER_ACTION_OPEN;
    GtkWidget *w = mk(GTK_TYPE_FILE_CHOOSER_DIALOG, { { "title", !o.title.empty() ? o.title.c_str() : o.save ? "Save" : "Open" }, { "transient-for", parent.w }, { "modal", true }, { "action", action } });
    auto *c = GTK_FILE_CHOOSER(w);
    gtk_dialog_add_button(GTK_DIALOG(w), "Cancel", GTK_RESPONSE_CANCEL);
    style(gtk_dialog_add_button(GTK_DIALOG(w), o.save ? "Save" : o.folders ? "Choose" : "Open", GTK_RESPONSE_OK), "default");
    gtk_dialog_set_default_response(GTK_DIALOG(w), GTK_RESPONSE_OK);
    gtk_window_set_default_size(GTK_WINDOW(w), 640, 420);
    gtk_file_chooser_set_select_multiple(c, many);
    if (o.save) gtk_file_chooser_set_do_overwrite_confirmation(c, true);
    if (!o.folder.empty()) gtk_file_chooser_set_current_folder(c, o.folder.c_str());
    if (!o.name.empty()) gtk_file_chooser_set_current_name(c, o.name.c_str());
    for (auto &f : o.filters) {
        GtkFileFilter *x = gtk_file_filter_new();
        gtk_file_filter_set_name(x, f.name.c_str());
        for (auto &p : f.patterns) (has(p, "/") ? gtk_file_filter_add_mime_type : gtk_file_filter_add_pattern)(x, p.c_str());
        gtk_file_chooser_add_filter(c, x);
    }
    on(w, "response", [done = std::move(done)](GtkWidget *w, int r) {
        Ref<GtkWidget> keep(w);
        Strs out;
        GSList *l = gtk_file_chooser_get_filenames(GTK_FILE_CHOOSER(w));
        for (GSList *i = l; i; i = i->next) out.push_back((char *)i->data);
        g_slist_free_full(l, g_free);
        gtk_widget_destroy(w);
        if (r == GTK_RESPONSE_OK && !out.empty() && done) done(out);
    });
    gtk_widget_show_all(w);
    return w;
}
GtkWidget *file_dialog(Parent parent, const FileLook &o, std::function<void(Str)> done) { return chooser(parent, o, false, [done = std::move(done)](Strs v) { if (done) done(v[0]); }); }
GtkWidget *files_dialog(Parent parent, const FileLook &o, std::function<void(Strs)> done) { return chooser(parent, o, true, std::move(done)); }

void about(const char *name, const char *icon, const char *blurb, const char *version)
{
    static std::map<Str, GtkWidget *> open;
    auto i = open.find(name);
    if (i != open.end()) { gtk_window_present(GTK_WINDOW(i->second)); return; }
    GtkWidget *w = mk(GTK_TYPE_WINDOW, { { "title", "" }, { "type-hint", GDK_WINDOW_TYPE_HINT_DIALOG }, { "resizable", false } });
    gtk_window_set_position(GTK_WINDOW(w), GTK_WIN_POS_CENTER);
    GtkWidget *v = vbox({ themed_icon(icon, 96), label(name, "title-2", { .x = .5 }), label(Str("Version ") + version, "aqua-small", { .x = .5 }) }, { .spacing = 6, .margin = 22 });
    if (*blurb) pack(v, label(blurb, "aqua-small", { .x = .5, .wrap = true, .max = 38, .justify = GTK_JUSTIFY_CENTER }), false, 6);
    pack(v, label("Part of the Cheetah desktop", "aqua-small dim-label", { .x = .5 }));
    gtk_widget_set_size_request(w, 290, -1);
    gtk_container_add(GTK_CONTAINER(w), v);
    on(w, "destroy", [n = Str(name)] { open.erase(n); });
    on(w, "key-press-event", [](GtkWidget *w, GdkEventKey *e) { if (e->keyval == GDK_KEY_Escape) gtk_widget_destroy(w); });
    open[name] = w;
    gtk_widget_show_all(w);
    x11::set_longs(x11::xid(gtk_widget_get_window(w)), "_NET_WM_STATE", { x11::atom("_NET_WM_STATE_SKIP_TASKBAR") }, "ATOM");
}

void open_help(const char *topic)
{
    Strs a{ "cheetah-help-viewer" };
    if (*topic) a.push_back(topic);
    if (!spawn(a)) alert(nullptr, "Help Viewer could not be opened.", "The help is in " + data_path("help/index.html") + ".");
}

/* ---- painting ---- */
void rounded(cairo_t *cr, double x, double y, double w, double h, double r)
{
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - r, y + r, r, -M_PI / 2, 0); cairo_arc(cr, x + w - r, y + h - r, r, 0, M_PI / 2);
    cairo_arc(cr, x + r, y + h - r, r, M_PI / 2, M_PI); cairo_arc(cr, x + r, y + r, r, M_PI, 1.5 * M_PI);
    cairo_close_path(cr);
}

bool mask_icon(cairo_t *cr, GtkWidget *w, const char *name, double x, double y, int size)
{
    auto info = own(gtk_icon_theme_lookup_icon_for_scale(gtk_icon_theme_get_default(), name, size, gtk_widget_get_scale_factor(w), GTK_ICON_LOOKUP_FORCE_SIZE));
    Surface s(info ? gtk_icon_info_load_surface(info, nullptr, nullptr) : nullptr);
    if (s) cairo_mask_surface(cr, s, x, y);
    return (bool)s;
}

void see_through(GtkWidget *win, std::function<void(cairo_t *)> draw)
{
    gtk_widget_set_app_paintable(win, true);
    GdkScreen *screen = gtk_widget_get_screen(win);
    GdkVisual *v = gdk_screen_get_rgba_visual(screen);
    gtk_widget_set_visual(win, v ? v : gdk_screen_get_system_visual(screen));
    auto cut = std::shared_ptr<cairo_region_t *>(new cairo_region_t *(nullptr), [](cairo_region_t **r) { if (*r) cairo_region_destroy(*r); delete r; });
    on(win, "draw", [draw = std::move(draw), cut](GtkWidget *w, cairo_t *cr) {
        if (gdk_screen_is_composited(gtk_widget_get_screen(w))) {
            if (*cut) { cairo_region_destroy(*cut); *cut = nullptr; gdk_window_shape_combine_region(gtk_widget_get_window(w), nullptr, 0, 0); }
            draw(cr);
            return false;
        }
        int W = gtk_widget_get_allocated_width(w), H = gtk_widget_get_allocated_height(w);
        Surface s(cairo_image_surface_create(CAIRO_FORMAT_ARGB32, W, H)), m(cairo_image_surface_create(CAIRO_FORMAT_ARGB32, W, H));
        { Paint c(s); draw(c); }
        { Paint c(m); for (int i = 0; i < 2; i++) { cairo_set_source_surface(c, s, 0, 0); cairo_paint(c); } }      // so that thin glass counts, but soft shadows do not
        cairo_region_t *r = gdk_cairo_region_create_from_surface(m);
        if (!*cut || !cairo_region_equal(*cut, r)) { if (*cut) cairo_region_destroy(*cut); *cut = r; gdk_window_shape_combine_region(gtk_widget_get_window(w), r, 0, 0); }
        else cairo_region_destroy(r);
        cairo_set_source_rgb(cr, .82, .86, .92); cairo_paint(cr); cairo_set_source_surface(cr, s, 0, 0); cairo_paint(cr);
        return false;
    });
    gulong id = on(screen, "composited-changed", [win] { gtk_widget_queue_draw(win); });
    on(win, "destroy", [screen, id] { if (g_signal_handler_is_connected(screen, id)) g_signal_handler_disconnect(screen, id); });
}

void css(const Str &text)
{
    auto p = own(gtk_css_provider_new());
    Err e;
    gtk_css_provider_load_from_data(p, text.c_str(), -1, &e);
    if (e) complain("css", e.text().c_str());
    gtk_style_context_add_provider_for_screen(gdk_screen_get_default(), GTK_STYLE_PROVIDER(p.p), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
}

Str real_font(const Str &text)
{
    PangoFontDescription *d = pango_font_description_from_string(text.c_str());
    Ref<GtkWidget> l(gtk_label_new(nullptr));
    PangoFontFamily **f; int n;
    pango_context_list_families(gtk_widget_get_pango_context(l), &f, &n);
    std::map<Str, Str> have;
    for (int i = 0; i < n; i++) have[fold(pango_font_family_get_name(f[i]))] = pango_font_family_get_name(f[i]);
    g_free(f);
    const char *family = pango_font_description_get_family(d);
    Str take_ = "Sans";
    for (auto &x : split(family ? family : "", ",")) { auto i = have.find(fold(strip(x))); if (!strip(x).empty() && i != have.end()) { take_ = i->second; break; } }
    pango_font_description_set_family(d, take_.c_str());
    Str r = take(pango_font_description_to_string(d));
    pango_font_description_free(d);
    return r;
}

/* ---- the rest ---- */
Ref<GSubprocess> run_async(const Strs &argv, std::function<void(int, Str, Str)> done, const Str *input)
{
    Vec<const char *> a;
    for (auto &s : argv) a.push_back(s.c_str());
    a.push_back(nullptr);
    int f = G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_PIPE | (input ? G_SUBPROCESS_FLAGS_STDIN_PIPE : 0);
    Err e;
    auto p = own(g_subprocess_newv(a.data(), (GSubprocessFlags)f, &e));
    if (!p) { if (done) idle([done, m = e.text()] { done(127, "", m); }); return nullptr; }
    using Fn = std::function<void(int, Str, Str)>;
    GBytes *in = input ? g_bytes_new(input->data(), input->size()) : nullptr;
    g_subprocess_communicate_async(p, in, nullptr, [](GObject *o, GAsyncResult *r, gpointer data) {
        auto *fn = (Fn *)data;
        auto *p = G_SUBPROCESS(o);
        GBytes *b = nullptr, *c = nullptr;
        Err e;
        Str out, err;
        auto text = [](GBytes *x) { gsize n = 0; auto *d = x ? (const char *)g_bytes_get_data(x, &n) : nullptr; return valid(View(d ? d : "", n)); };
        if (g_subprocess_communicate_finish(p, r, &b, &c, &e)) { out = text(b); err = text(c); } else err = e.text();
        if (b) g_bytes_unref(b);
        if (c) g_bytes_unref(c);
        try { if (*fn) (*fn)(g_subprocess_get_if_exited(p) ? g_subprocess_get_exit_status(p) : -1, out, err); }
        catch (const std::exception &x) { complain("after a command", x.what()); }
        delete fn;
    }, new Fn(std::move(done)));
    if (in) g_bytes_unref(in);
    return p;
}

Str human_size(double n)
{
    if (n < 1000) return n != 1 ? fmt("%d bytes", n) : "1 byte";
    for (auto *u : { "KB", "MB", "GB", "TB", "PB" }) { n /= 1000; if (n < 1000) return fmt("%.*f %s", n >= 100 ? 0 : 1, n, u); }
    return fmt("%.1f EB", n);
}

int first_weekday()
{
    int from = (int)(intptr_t)nl_langinfo(_NL_TIME_WEEK_1STDAY), n = *nl_langinfo(_NL_TIME_FIRST_WEEKDAY);
    return ((from == 19971130 ? 6 : 0) + n - 1) % 7;
}

void copy_text(const Str &t) { gtk_clipboard_set_text(gtk_clipboard_get(GDK_SELECTION_CLIPBOARD), t.c_str(), -1); }
Str clipboard_text() { return take(gtk_clipboard_wait_for_text(gtk_clipboard_get(GDK_SELECTION_CLIPBOARD))); }
Str strftime_text(const char *f, const struct tm &t) { char b[1024]; size_t n = strftime(b, sizeof b, f, &t); return valid(View(b, n)); }
Str key_name(guint k) { const char *n = gdk_keyval_name(k); return n ? n : ""; }

namespace clip {
const char *COPIED = "x-special/gnome-copied-files";                    // what file managers use: copy or cut, then the addresses
struct Offer { Formats f; std::function<void()> lost; };

void offer(Formats f, std::function<void()> lost)
{
    auto *o = new Offer{ std::move(f), std::move(lost) };
    GtkTargetList *l = gtk_target_list_new(nullptr, 0);
    for (size_t i = 0; i < o->f.size(); i++) gtk_target_list_add(l, gdk_atom_intern(o->f[i].first.c_str(), false), 0, (guint)i);
    int n;
    GtkTargetEntry *t = gtk_target_table_new_from_list(l, &n);
    auto *c = gtk_clipboard_get(GDK_SELECTION_CLIPBOARD);
    gtk_clipboard_set_with_data(c, t, n,
        [](GtkClipboard *, GtkSelectionData *s, guint i, gpointer d) { auto &b = ((Offer *)d)->f[i].second; gtk_selection_data_set(s, gtk_selection_data_get_target(s), 8, (const guchar *)b.data(), (int)b.size()); },
        [](GtkClipboard *, gpointer d) { auto *o = (Offer *)d; auto fn = std::move(o->lost); delete o; if (fn) fn(); }, o);
    gtk_clipboard_set_can_store(c, nullptr, 0);
    gtk_target_table_free(t, n); gtk_target_list_unref(l);
}

Formats text_formats(const Str &t) { Formats f; for (auto *n : { "UTF8_STRING", "text/plain;charset=utf-8", "text/plain", "STRING", "TEXT" }) f.emplace_back(n, t); return f; }
Formats file_formats(const Strs &uris, const Str &text, bool cut)
{
    Str lines;
    for (auto &u : uris) lines += u + "\r\n";
    Formats f{ { COPIED, Str(cut ? "cut" : "copy") + "\n" + join("\n", uris) }, { "text/uri-list", lines } };
    for (auto &x : text_formats(text)) f.push_back(x);
    return f;
}
}

/* ---- programs that open documents ---- */
void DocApp::create_doc() { recents = own(g_menu_new()); create(G_APPLICATION_HANDLES_COMMAND_LINE); }

void DocApp::actions()
{
    act("new", [this] { new_window(); });
    act("open", [this] { act_open(); });
    act("clear-recent", [this] { auto *m = gtk_recent_manager_get_default(); for (auto *r : mine()) { gtk_recent_manager_remove_item(m, gtk_recent_info_get_uri(r), nullptr); gtk_recent_info_unref(r); } });
}

void DocApp::startup()
{
    act_param("open-recent", [this](Str uri) { open_files({ path_of_uri(uri) }); });
    on(gtk_recent_manager_get_default(), "changed", [this] { fill_recents(); });
    fill_recents();
}

int DocApp::command_line(GApplicationCommandLine *cl, const Strs &args)
{
    const char *c = g_application_command_line_get_cwd(cl);
    Str cwd = c ? c : take(g_get_current_dir());
    Strs opts, paths;
    for (auto &a : args) if ((a.starts_with("--") || a.starts_with("+")) && a.size() > 1) opts.push_back(a);
    for (auto &a : args) {
        if (has(opts, a)) continue;
        bool uri = has(a, "://");
        Str p = uri ? path_of_uri(a) : abs_path(path_join(cwd, a));
        if (p.empty() && uri) p = a;
        if (!p.empty()) paths.push_back(p);
    }
    if (!paths.empty()) open_files(paths, opts);
    else if (has(opts, "--new-window") || windows().empty()) new_window();
    else gtk_window_present_with_time(windows()[0], gtk_get_current_event_time());
    return 0;
}

Item DocApp::file_menu(const Items &rest)
{
    return { "File", Items{ { "New", "app.new", "<Primary>n" }, { "Open…", "app.open", "<Primary>o" }, { "Open Recent", G_MENU_MODEL(recents.p) }, nullptr, { "Close", "win.close", "<Primary>w" } } + rest };
}

void DocApp::act_open()
{
    FileLook o;
    o.filters = filters; o.filters.push_back({ "All Files", { "*" } });
    files_dialog(active(), o, [this](Strs v) { open_files(v); });
}

Vec<GtkRecentInfo *> DocApp::mine()
{
    Vec<GtkRecentInfo *> v;
    GList *all = gtk_recent_manager_get_items(gtk_recent_manager_get_default());
    for (GList *l = all; l; l = l->next) {
        auto *r = (GtkRecentInfo *)l->data;
        if (gtk_recent_info_has_application(r, name) && gtk_recent_info_is_local(r)) v.push_back(r); else gtk_recent_info_unref(r);
    }
    g_list_free(all);
    std::stable_sort(v.begin(), v.end(), [](auto *a, auto *b) { return gtk_recent_info_get_modified(a) > gtk_recent_info_get_modified(b); });
    return v;
}

void DocApp::fill_recents()
{
    g_menu_remove_all(recents);
    auto sec = own(g_menu_new());
    int n = 0;
    for (auto *r : mine()) {
        if (n++ < 12 && gtk_recent_info_exists(r)) {
            auto it = own(g_menu_item_new(swap_all(gtk_recent_info_get_display_name(r), "_", "__").c_str(), nullptr));
            g_menu_item_set_action_and_target(it, "app.open-recent", "s", gtk_recent_info_get_uri(r)); g_menu_append_item(sec, it);
        }
        gtk_recent_info_unref(r);
    }
    g_menu_append_section(recents, nullptr, G_MENU_MODEL(sec.p));
    g_menu_append_section(recents, nullptr, G_MENU_MODEL(build_menu({ { "Clear Menu", "app.clear-recent" } }).p));
}

void DocApp::remember(const Str &p) { gtk_recent_manager_add_item(gtk_recent_manager_get_default(), uri_of(p).c_str()); }

void takes_files(GtkWidget *w, std::function<void(Strs)> fn)
{
    static const GtkTargetEntry t[] = { { (char *)"text/uri-list", 0, 0 } };
    gtk_drag_dest_set(w, GTK_DEST_DEFAULT_ALL, t, 1, GDK_ACTION_COPY);
    on(w, "drag-data-received", [fn = std::move(fn)](GtkWidget *, GdkDragContext *, int, int, GtkSelectionData *d) {
        Strs out;
        char **u = gtk_selection_data_get_uris(d);
        for (char **p = u; p && *p; p++) { Str x = path_of_uri(*p); if (!x.empty()) out.push_back(x); }
        g_strfreev(u);
        if (!out.empty()) fn(out);
    });
}
