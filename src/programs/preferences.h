/* System Preferences: what every pane is built from, widgets that read and write settings.  As cheetah/prefs/. */
#pragma once
#include "ui.h"

namespace prefs {
struct Pane;
struct Prefs : Window {
    struct Cell { GtkWidget *button; Str ident, words; };
    GtkWidget *favs, *find, *body;
    Str now;                                        // the pane shown, "" for all of them
    std::optional<Strs> favs_seen;
    Vec<Cell> cells;
    Pane *pane = nullptr;
    guint anim = 0;
    int watching = 0;

    explicit Prefs(App *app);
    void destroyed() override;
    void show_grid();
    void open_pane(const Str &ident, bool again = false);
    void add_icon_theme();
private:
    Strs fav_ids();
    void set_favs(const Strs &ids);
    void fill_favs();
    void put(GtkWidget *w, const Str &title);
    void search(bool go = false);
    GtkWidget *grid();
    GtkWidget *cell(GtkWidget *image, const char *icon, const Str &name, std::function<void()> fn, const Str &ident, const Str &words);
    bool context(const GdkEventButton *e, const Items &items);
};

using Rows = Vec<std::pair<Str, Str>>;              // value, what is shown
bool dry();                                         // test sessions only say what they would do
void system(const Strs &argv, std::function<void(int, Str, Str)> done = nullptr);
Str asked(const Strs &argv, double timeout = 5);    // what a command says, in a language that can be read
Str value(const char *group, const char *key);      // a setting as text, true or false for a switch

struct Slide { GtkWidget *box, *scale; operator GtkWidget *() const { return box; } };
struct SlideLook { Str left, right; int width = 230; std::function<Str(double)> fmt; Vec<double> marks; };

/* A pane lives as long as its widget, and longer while something still waits for an answer: look at gone then. */
struct Pane : Obj {
    Prefs *win = nullptr;
    GtkWidget *w = nullptr, *grid = nullptr;
    bool gone = false, busy = false;

    virtual void build() = 0;
    virtual void closed() {}
    virtual void add_icon_theme() {}
    virtual int margin() const { return 22; }
    void start(Prefs *win);
    void sync();                                    // the file changed, perhaps by another program

    void follow(GtkWidget *w, std::function<void()> f);        // f now, and again whenever the settings change
    void put(const char *group, const char *key, const Str &v);
    void put_soon(const char *group, const char *key, const Str &v);      // for sliders: write when the hand rests
    bool waiting(const char *group, const char *key) const { return late.count({ group, key }); }
    void drop_late(const char *group, const char *key);

    /* layout */
    void add(GtkWidget *x, bool grow = false, int pad = 0) { pack(w, x, grow, pad); }
    GtkWidget *form(GtkWidget *parent = nullptr);
    GtkWidget *row(const char *text, const Kids &widgets, const Str &note = "");
    void line() { add(gtk_separator_new(GTK_ORIENTATION_HORIZONTAL), false, 2); }

    /* widgets bound to a setting */
    GtkWidget *restore(const char *group, const char *key, const char *text = "Reset to Default");
    GtkWidget *check(const char *group, const char *key, const char *text, bool invert = false);
    GtkWidget *pop(const char *group, const char *key, const Rows &rows, std::function<void()> fn = nullptr);
    GtkWidget *radios(const char *group, const char *key, const Rows &rows, bool vertical = false);
    Slide slide(const char *group, const char *key, double lo, double hi, double step, SlideLook look = {});

private:
    int rows = 0, watching = 0, last = 0;
    Vec<std::pair<int, std::function<void()>>> syncs;
    std::map<std::pair<Str, Str>, std::pair<guint, Str>> late;
    void flush(const std::pair<Str, Str> &k, bool cancel);
};

/* ---- the panes there are ---- */
struct Info { const char *ident, *title, *icon, *keywords; Pane *(*make)(); };
template <class T> Pane *make() { return new T; }
using Infos = Vec<Info>;
Infos personal_panes();                             // Desktop, Dock, General, Login Items, Menu Bar, Screen Saver
Infos hardware_panes();                             // Displays, Energy Saver, Keyboard, Mouse, Sound
Infos system_panes();                               // Accounts, Date & Time, Default Programs, Shortcuts, Software Update, Windows
Infos network_panes();                              // Network
Infos more_panes();                                 // Bluetooth, International, Notifications, Printers, Sharing, Universal Access

/* ---- small things several panes need ---- */
inline GtkWidget *small(View text) { return label(text, "aqua-small"); }
inline GtkWidget *strong(View text) { return label(text, "aqua-strong"); }
GtkWidget *note(View text, int chars, double x = 0, bool centred = false);
GtkWidget *combo(const Rows &rows);
void combo_add(GtkWidget *c, const Str &id, const Str &text);
void combo_clear(GtkWidget *c);
Str combo_id(GtkWidget *c);
bool set_id(GtkWidget *c, const Str &id);
bool active(GtkWidget *toggle);
void set_active(GtkWidget *toggle, bool on);
void sensitive(GtkWidget *w, bool on);
/* calls f now, and whenever the box is ticked or emptied */
void while_ticked(GtkWidget *box, std::function<void(bool)> f);
void size(GtkWidget *w, int width, int height);
GtkWidget *tree(GtkListStore *model, bool headers = false);
GtkTreeViewColumn *column(GtkWidget *tree, const char *title, int col, Props look = {}, const char *attr = "text", GtkCellRenderer *r = nullptr);
void toggle_column(GtkWidget *tree, const char *title, int col, std::function<void(GtkTreeIter)> fn);
bool selected(GtkWidget *tree, GtkTreeIter *i);     // the row, in the tree's own model
Str cell_text(GtkTreeModel *m, GtkTreeIter *i, int col);
bool cell_flag(GtkTreeModel *m, GtkTreeIter *i, int col);
int count(GtkListStore *s);
GtkWidget *framed(GtkWidget *child, int width, int height);
Str host_name();
Str name_typed(const Str &t);                       // a name a computer may have, from what was typed
void choose_app(GtkWindow *parent, const Str &text, std::function<void(GAppInfo *)> done);
}
