/* Shared pieces for Cheetah's own programs: settings, the application class, menus, windows
 * with a grow box and toolbar, alert sheets and the About panel.  The same as cheetah/ui.py,
 * cheetah/config.py, cheetah/accents.py, cheetah/x11.py, cheetah/clip.py and cheetah/docapp.py,
 * which the menu bar and the Dock use. */
#pragma once
#include "base.h"
#include "x11.h"

#include <array>
#include <gtk/gtk.h>

/* ---- settings: ~/.config/cheetah/cheetah.conf, which every part of the desktop watches ---- */
struct Config {
    Config();
    void load();
    bool flag(const char *group, const char *key, bool otherwise = false) const;
    int whole(const char *group, const char *key, int otherwise = 0) const;
    double real(const char *group, const char *key, double otherwise = 0) const;
    Str text(const char *group, const char *key, const char *otherwise = "") const;
    std::optional<Str> raw(const char *group, const char *key) const;   // what a file says, if one says anything
    Str standard(const char *group, const char *key) const;             // what it is until the user changes it, as text
    template <class T> void set(const char *group, const char *key, const T &v)         // only a bool is written as true or false
    {
        if constexpr (std::is_same_v<T, bool>) put(group, key, v ? "true" : "false"); else put(group, key, Arg(v));
    }
    void put(const char *group, const char *key, const Arg &v);
    void set_many(const char *group, const Vec<std::pair<Str, Str>> &v);
    void unset(const char *group, const char *key);
    Strs keys(const char *group) const;
    int watch(std::function<void()> fn);
    void unwatch(int id);
private:
    struct Data {                                           // it knows in which order they came
        std::map<std::pair<Str, Str>, std::pair<int, Str>> at;
        int next = 0;
        void put(const Str &group, const Str &key, const Str &v) { auto [i, fresh] = at.try_emplace({ group, key }, next, v); if (fresh) next++; else i->second.second = v; }
        const Str *find(const Str &group, const Str &key) const { auto i = at.find({ group, key }); return i == at.end() ? nullptr : &i->second.second; }
    };
    Data data, system;
    Vec<std::pair<int, std::function<void()>>> watchers;
    int last = 0;
    GFileMonitor *monitor = nullptr;
    guint pending = 0;
    static void merge(Data &d, const Str &file);
};
extern Config conf;
Str conf_path();
const char *conf_default(View group, View key);             // the text of the default in the code, or NULL
inline Str yes(bool b) { return b ? "true" : "false"; }

/* ---- colours ---- */
using RGB = std::array<double, 3>;
struct Accent { const char *name, *title; RGB rgb, light, deep, glow; Str theme() const, picture() const; };
extern const Vec<Accent> ACCENTS;
const Accent &accent_named(View name);
const Accent &accent();
inline RGB accent_rgb() { return accent().rgb; }
Str theme_for(View accent, bool plain, bool dark);
bool dark();
bool pinstripes();
RGB ink();
inline void rgb(cairo_t *cr, const RGB &c) { cairo_set_source_rgb(cr, c[0], c[1], c[2]); }
inline void rgba(cairo_t *cr, const RGB &c, double a) { cairo_set_source_rgba(cr, c[0], c[1], c[2], a); }
RGB hex(View s);

/* ---- signals: a handler takes as many of the signal's arguments as it wants ---- */
template <class T> T from_value(const GValue *v)
{
    if constexpr (std::is_pointer_v<T>) return (T)g_value_peek_pointer(v);
    else if constexpr (std::is_same_v<T, Str>) return g_value_get_string(v) ? g_value_get_string(v) : "";
    else {
        switch (G_TYPE_FUNDAMENTAL(G_VALUE_TYPE(v))) {
        case G_TYPE_BOOLEAN: return (T)g_value_get_boolean(v);
        case G_TYPE_INT: return (T)g_value_get_int(v);
        case G_TYPE_UINT: return (T)g_value_get_uint(v);
        case G_TYPE_LONG: return (T)g_value_get_long(v);
        case G_TYPE_ULONG: return (T)g_value_get_ulong(v);
        case G_TYPE_INT64: return (T)g_value_get_int64(v);
        case G_TYPE_UINT64: return (T)g_value_get_uint64(v);
        case G_TYPE_ENUM: return (T)g_value_get_enum(v);
        case G_TYPE_FLAGS: return (T)g_value_get_flags(v);
        case G_TYPE_FLOAT: return (T)g_value_get_float(v);
        case G_TYPE_DOUBLE: return (T)g_value_get_double(v);
        default: g_warning("a signal argument of type %s is taken for a number", G_VALUE_TYPE_NAME(v)); return T{};
        }
    }
}
void set_value(GValue *v, const Arg &a);
template <class F, class R, class... A, size_t... I> void call_with(F &f, R (F::*)(A...) const, GValue *ret, const GValue *v, std::index_sequence<I...>)
{
    if constexpr (std::is_void_v<R>) f(from_value<A>(v + I)...);
    else { R r = f(from_value<A>(v + I)...); if (ret && G_VALUE_TYPE(ret)) set_value(ret, Arg(r)); }
}
template <class R, class C, class... A> constexpr size_t arity(R (C::*)(A...) const) { return sizeof...(A); }
template <class F> struct Handler {
    GClosure closure;
    F *f;
    static void run(GClosure *c, GValue *ret, guint n, const GValue *v, gpointer, gpointer)
    {
        constexpr size_t want = arity(&F::operator());
        try { if (n >= want) call_with(*((Handler *)c)->f, &F::operator(), ret, v, std::make_index_sequence<want>()); else g_warning("a handler wants more than its signal has"); }
        catch (const std::exception &e) { complain("in a handler", e.what()); }
    }
    static void done(gpointer, GClosure *c) { delete ((Handler *)c)->f; }
};
template <class F> GClosure *closure(F f)
{
    GClosure *c = g_closure_new_simple(sizeof(Handler<F>), nullptr);
    ((Handler<F> *)c)->f = new F(std::move(f));
    g_closure_add_finalize_notifier(c, nullptr, Handler<F>::done);
    g_closure_set_marshal(c, Handler<F>::run);
    return c;
}
/* f may return nothing, which is false */
template <class F> gulong on(gpointer object, const char *signal, F f, bool last = false) { return g_signal_connect_closure(object, signal, closure(std::move(f)), last); }
void emit(gpointer object, const char *signal);

/* ---- objects by property ---- */
struct Prop { const char *name; Arg value; };
using Props = std::initializer_list<Prop>;
void set(gpointer object, Props p);
gpointer make_(GType t, Props p);
inline GtkWidget *mk(GType t, Props p = {}) { return (GtkWidget *)make_(t, p); }
int get_int(gpointer object, const char *name);
bool get_flag(gpointer object, const char *name);
Str get_text(gpointer object, const char *name);
void style(GtkWidget *w, const char *classes, bool on = true);  // several with spaces between

/* ---- menus ---- */
struct Item {
    enum Kind { ITEM, LINE, SUB, SUBMODEL, SECTION } kind = ITEM;
    Str label, action, accel;
    Vec<Item> sub;
    Ref<GMenuModel> model;
    Item(View l, View a, View k = "") : label(l), action(a), accel(k) {}
    Item(std::nullptr_t) : kind(LINE) {}
    Item(View l, Vec<Item> s) : kind(SUB), label(l), sub(std::move(s)) {}
    Item(View l, GMenuModel *m) : kind(SUBMODEL), label(l), model(m) {}
    explicit Item(GMenuModel *m) : kind(SECTION), model(m) {}
};
using Items = Vec<Item>;
Ref<GMenu> build_menu(const Items &spec);
void fill_menu(GMenu *menu, const Items &spec);             // what is in a live menu, replaced
GtkWidget *popup(GtkWidget *w, const Items &spec, const void *event = nullptr);
Items operator+(Items a, const Items &b);

extern const Item EDIT, EDIT_PLAIN, WINDOW, HELP;

/* Actions of a window or program.  A handler without a state takes nothing. */
struct Actions {
    GActionMap *map = nullptr;
    GSimpleAction *act(const char *name, std::function<void()> f);
    GSimpleAction *act_flag(const char *name, bool state, std::function<void(bool)> f);
    GSimpleAction *act_text(const char *name, View state, std::function<void(Str)> f);
    GSimpleAction *act_param(const char *name, std::function<void(Str)> f);         // takes a text, has no state
    void enable(const char *name, bool on);
    void set_state(const char *name, bool on);
    void set_state(const char *name, View v);
    void set_state(const char *name, const char *v) { set_state(name, View(v)); }
};

/* ---- programs ---- */
struct Window;
struct App : Obj, Actions {
    const char *ident = "org.cheetah.App", *name = "App", *icon = "application-x-executable", *blurb = "", *help_topic = "";
    bool has_preferences = false;
    GtkApplication *app = nullptr;
    void create(int flags = G_APPLICATION_DEFAULT_FLAGS);      // after ident, name and icon are set
    int run(int argc, char **argv);
    virtual Items menus();
    virtual void actions() {}                               // act…() for the program's own
    virtual void startup() {}                               // after the menus are there
    virtual void activate() {}
    virtual int command_line(GApplicationCommandLine *cl, const Strs &args) { return 0; }
    virtual void shutdown() {}
    virtual void act_quit();
    virtual void act_preferences() {}
    virtual void act_help();
    Vec<GtkWindow *> windows();
    GtkWindow *active();
    Vec<Window *> own_windows();
};
extern App *the_app;
void start_gtk(int *argc, char ***argv);
#define PROGRAM(Class) int main(int argc, char **argv) { start_gtk(&argc, &argv); return (new Class)->run(argc, argv); }
bool in_cheetah();
void prepare(const char *ident, const char *name, const char *icon);

/* A document window.  Content goes in box.  It frees itself some time after it is destroyed. */
struct Win : Obj, Actions {
    GtkWindow *w = nullptr;                                 // we hold a reference as long as we live
    bool gone = false;                                      // it was destroyed
    ~Win() override;
    GtkWidget *widget() const { return GTK_WIDGET(w); }
    static Win *of(gpointer window);
    void adopt(GtkWindow *window);
    unsigned long xid();
    virtual void destroyed() {}
};
struct Toolbar;
struct Window : Win {
    App *app;
    bool modified = false, quit_pending = false;
    GtkWidget *box, *overlay, *grow = nullptr;
    Toolbar *toolbar = nullptr;
    Window(App *app, View title = "", int width = 0, int height = 0, bool resizable = true, bool growbox = true);
    ~Window() override;
    void present() { gtk_window_present(w); }
    void destroy() { gtk_widget_destroy(widget()); }
    void show_all() { gtk_widget_show_all(widget()); }
    void title(const Str &t) { gtk_window_set_title(w, t.c_str()); }
    virtual bool on_close() { return false; }               // true keeps the window open
    virtual void act_close();
    virtual void act_cut() { pass_on("cut-clipboard"); }
    virtual void act_copy() { pass_on("copy-clipboard"); }
    virtual void act_paste() { pass_on("paste-clipboard"); }
    virtual void act_select_all();
    virtual void act_zoom();
    bool pass_on(const char *signal);                       // to the widget with the keyboard
    void set_modified(bool on);
    Toolbar *add_toolbar(bool visible = true);
    virtual void toggle_toolbar();
};

struct BigButton { GtkWidget *button, *image, *text; operator GtkWidget *() const { return button; } };
BigButton big_button(const char *icon, const char *label, std::function<void()> fn, int size = 32, const char *tip = nullptr);
struct Toolbar {
    GtkWidget *w;
    Toolbar();
    BigButton tool(const char *icon, const char *label, std::function<void()> fn, int size = 32, const char *tip = nullptr);
    GtkWidget *add(GtkWidget *w, const char *label = nullptr, bool end = false);
    void space(bool expand = true, bool line = false);
};

/* ---- widgets ---- */
struct Kid { GtkWidget *w; bool grow; Kid(GtkWidget *x, bool g = false) : w(x), grow(g) {} Kid(std::nullptr_t) : w(nullptr), grow(true) {} Kid(const BigButton &b) : Kid(b.button) {} Kid(const Ref<GtkWidget> &r) : Kid(r.p) {} };
inline Kid X(GtkWidget *w) { return Kid(w, true); }         // takes the room that is left
using Kids = Vec<Kid>;                                      // nullptr is a spring
struct BoxLook { int spacing = -1; int margin = 0; };
GtkWidget *hbox(const Kids &kids, BoxLook o = {});
GtkWidget *vbox(const Kids &kids, BoxLook o = {});
struct LabelLook { double x = 0; bool wrap = false, markup = false, select = false; int max = 0, width = 0; double y = -1; int ellipsize = 0; int justify = -1; };
GtkWidget *label(View text, const char *classes = "", LabelLook o = {});
void set_label(GtkWidget *l, View text);
Str label_text(GtkWidget *l);
GtkWidget *button(View text, std::function<void()> fn = nullptr, bool def = false, int width = 0);
GtkWidget *app_button(const char *kind, bool dialog_item = false);
struct ScrollLook { GtkPolicyType h = GTK_POLICY_AUTOMATIC, v = GTK_POLICY_AUTOMATIC; bool frame = false, corner = false; };
GtkWidget *scrolled(GtkWidget *child, ScrollLook o = {});
GtkWidget *themed_icon(const char *name, int size);
GtkWidget *themed_icon(GIcon *icon, int size);
Str entry_text(GtkWidget *e);
void set_entry(GtkWidget *e, const Str &t);
void pack(GtkWidget *box, GtkWidget *w, bool grow = false, int pad = 0);
void pack_end(GtkWidget *box, GtkWidget *w, bool grow = false, int pad = 0);
Vec<GtkWidget *> children(GtkWidget *w);
void clear(GtkWidget *w);                                   // destroys what is in it
void margins(GtkWidget *w, int start, int end, int top, int bottom);     // -1 leaves one alone
inline void show(GtkWidget *w, bool on = true) { gtk_widget_set_visible(w, on); }

/* ---- questions ---- */
struct Parent { GtkWindow *w; Parent(GtkWindow *x) : w(x) {} Parent(const Win *x) : w(x ? x->w : nullptr) {} Parent(std::nullptr_t) : w(nullptr) {} };
struct AlertLook { Strs buttons = { "OK" }; const char *icon = "dialog-warning-aqua"; Str def; GtkWidget *extra = nullptr; };
GtkWidget *alert(Parent parent, View text, View detail = "", AlertLook o = {}, std::function<void(Str)> done = nullptr);    // "" if it was closed and has no Cancel
struct AskLook { Str value, ok = "OK"; bool secret = false; Str detail; };
GtkWidget *ask_text(Parent parent, View text, AskLook o, std::function<void(Str)> done);
struct Filter { Str name; Strs patterns; };                 // with a / it is a type, else a pattern
struct FileLook { bool save = false; Str title, folder, name; bool folders = false; Vec<Filter> filters; };
GtkWidget *file_dialog(Parent parent, const FileLook &o, std::function<void(Str)> done);
GtkWidget *files_dialog(Parent parent, const FileLook &o, std::function<void(Strs)> done);        // several
void about(const char *name, const char *icon, const char *blurb = "", const char *version = VERSION_TEXT);
void open_help(const char *topic = "");

/* ---- painting ---- */
void rounded(cairo_t *cr, double x, double y, double w, double h, double r);
void see_through(GtkWidget *win, std::function<void(cairo_t *)> draw);
bool mask_icon(cairo_t *cr, GtkWidget *w, const char *name, double x, double y, int size);
struct Gradient {                                           // a pattern for one use
    cairo_pattern_t *p;
    Gradient(double x0, double y0, double x1, double y1) : p(cairo_pattern_create_linear(x0, y0, x1, y1)) {}
    Gradient(double x0, double y0, double r0, double x1, double y1, double r1) : p(cairo_pattern_create_radial(x0, y0, r0, x1, y1, r1)) {}
    Gradient(const Gradient &) = delete;
    ~Gradient() { cairo_pattern_destroy(p); }
    Gradient &stop(double o, double r, double g, double b, double a = 1) { cairo_pattern_add_color_stop_rgba(p, o, r, g, b, a); return *this; }
    Gradient &stop(double o, const RGB &c, double a = 1) { return stop(o, c[0], c[1], c[2], a); }
    void use(cairo_t *cr) { cairo_set_source(cr, p); }
};
struct Surface {                                            // a cairo surface we hold on to
    cairo_surface_t *p = nullptr;
    Surface() = default;
    explicit Surface(cairo_surface_t *s) : p(s) {}
    Surface(const Surface &o) : p(o.p ? cairo_surface_reference(o.p) : nullptr) {}
    Surface(Surface &&o) noexcept : p(o.p) { o.p = nullptr; }
    Surface &operator=(Surface o) { std::swap(p, o.p); return *this; }
    ~Surface() { if (p) cairo_surface_destroy(p); }
    operator cairo_surface_t *() const { return p; }
    explicit operator bool() const { return p; }
};
struct Paint {                                              // a context of our own
    cairo_t *cr;
    explicit Paint(cairo_surface_t *s) : cr(cairo_create(s)) {}
    ~Paint() { cairo_destroy(cr); }
    Paint(const Paint &) = delete;
    operator cairo_t *() const { return cr; }
};
void css(const Str &text);
Str real_font(const Str &text);                             // for a font chooser: the first of the names that is installed

/* ---- the rest ---- */
Ref<GSubprocess> run_async(const Strs &argv, std::function<void(int, Str, Str)> done = nullptr, const Str *input = nullptr);
Str human_size(double n);
int first_weekday();                                        // 0 is Monday, 6 Sunday
void copy_text(const Str &t);
Str clipboard_text();
Str strftime_text(const char *f, const struct tm &t);

namespace clip {                                            // several formats at once
extern const char *COPIED;
using Formats = Vec<std::pair<Str, Str>>;
void offer(Formats f, std::function<void()> lost = nullptr);
Formats text_formats(const Str &t);
Formats file_formats(const Strs &uris, const Str &text, bool cut = false);
}

/* Programs that open documents: command line, Open…, Open Recent, dropping files. */
struct DocApp : App {
    Vec<Filter> filters;
    Ref<GMenu> recents;
    void create_doc();
    virtual void new_window() = 0;
    virtual void open_files(const Strs &paths, const Strs &options = {}) = 0;
    virtual void act_open();
    void actions() override;
    void startup() override;
    int command_line(GApplicationCommandLine *cl, const Strs &args) override;
    Item file_menu(const Items &rest = {});
    void fill_recents();
    void remember(const Str &path);
private:
    Vec<GtkRecentInfo *> mine();
};
void takes_files(GtkWidget *w, std::function<void(Strs)> fn);
Str key_name(guint keyval);
