/* The Finder: its views, windows, the desktop and Quick Look.  The same as the files in cheetah/finder. */
#pragma once
#include "appdb.h"
#include "ops.h"

#include <unordered_map>

namespace finder {
using One = model::One;
using List = model::List;
using Thing = model::Item;                                  // Item is a line of a menu

inline constexpr GdkDragAction ACTIONS = GdkDragAction(GDK_ACTION_COPY | GDK_ACTION_MOVE | GDK_ACTION_LINK);
extern const GtkTargetEntry TARGETS[1];
inline constexpr guint COMMAND = GDK_CONTROL_MASK | GDK_MOD1_MASK | GDK_SUPER_MASK;

/* A map that keeps the order in which things came, as a Python dict does. */
template <class V> struct Ordered {
    Vec<std::pair<Str, V>> row;
    std::unordered_map<Str, size_t> at;
    V *get(const Str &k) { auto i = at.find(k); return i == at.end() ? nullptr : &row[i->second].second; }
    bool has(const Str &k) const { return at.count(k); }
    void set(const Str &k, const V &v) { auto [i, fresh] = at.try_emplace(k, row.size()); if (fresh) row.emplace_back(k, v); else row[i->second].second = v; }
    void clear() { row.clear(); at.clear(); }
    void erase(const Str &k)
    {
        auto i = at.find(k);
        if (i == at.end()) return;
        row.erase(row.begin() + (long)i->second); at.clear();
        for (size_t n = 0; n < row.size(); n++) at[row[n].first] = n;
    }
};
struct Point { double x, y; };
struct Box { double x, y, w, h; bool in(double a, double b) const { return x <= a && a <= x + w && y <= b && b <= y + h; } };
using Cell = std::pair<int, int>;                           // from the right, from the top

/* What is being dragged when it started in this process. */
struct Drag { bool on = false, made_up = false; const void *view = nullptr; List items; std::set<Str> uris; Strs fs; Vec<std::pair<Str, Point>> offsets; };
extern Drag DRAG;
void drag_from(const void *view, const List &items);
GdkDragAction drop_action(GdkDragContext *ctx, const Str &dest_fs);         // Move on the same disk, copy between disks, unless a modifier key says otherwise.
struct Spot { Surface im; Ref<PangoLayout> text; double x, y, tx, ty; };    // around the pointer
Surface drag_picture(Vec<Spot> spots, int scale);           // a translucent image of what is dragged
Strs dropped_uris(GtkSelectionData *data);
void give_uris(GtkSelectionData *data);
std::optional<GdkAtom> take_drop(GtkWidget *w, GdkDragContext *ctx, guint time);         // asks for what is dropped; nothing if it is of no use
Ordered<Cell> on_grid(const Ordered<Cell> &wanted, int cols, int rows, int cw, int ch, int top = 8);

struct Finding;
struct View : Obj {
    Finding *host;
    GtkWidget *w = nullptr;
    bool gone = false;
    explicit View(Finding *h) : host(h) {}
    virtual void set_items(const List &items) = 0;
    virtual List selected() = 0;
    virtual void select(const Strs &uris) = 0;
    virtual void select_all() = 0;
    virtual void focus_view() = 0;
    virtual void start_edit(Thing *i) = 0;
    virtual bool has(const Str &uri) = 0;
    virtual void close() {}
    virtual std::pair<Str, double> typing(GtkWidget *focus) { return {}; }       // the beginning of a name typed into this widget, and when
    virtual Str place() { return ""; }                      // only the column view knows better than its window
};

/* The icon view, used for windows (a scrolling grid) and for the desktop (icons stay where you put them), with its scroll bars and the field for renaming in place. */
struct IconView : View {
    bool free;
    GtkWidget *canvas, *entry;
    One item;                                               // which one is being renamed
    List items;
    Ordered<Point> pos;
    std::set<Str> sel;
    std::unordered_map<Str, int> index;
    Str cursor;
    int size = 48, cw = 100, ch = 100, cols = 1;
    Ordered<Cell> fixed;                                    // desktop: where icons were put
    std::array<int, 4> area{ 0, 0, 800, 600 };              // desktop: where icons go
    bool grid = false;                                      // desktop: only in rows and columns
    Str typed;
    double typed_at = 0;
    std::function<void()> again;                            // draws once more, if there is still something to draw on

    IconView(Finding *host, bool free = false);
    void set_items(const List &items) override;
    List selected() override;
    void select(const Strs &uris) override { choose(uris); }
    void choose(const Strs &uris, const Str &cursor = "", bool scroll = true);
    void select_all() override;
    void focus_view() override { gtk_widget_grab_focus(canvas); }
    void start_edit(Thing *i) override;
    bool has(const Str &uri) override { return index.count(uri); }
    void close() override;
    std::pair<Str, double> typing(GtkWidget *f) override { if (f == canvas) return { typed, typed_at }; return {}; }
    void relayout();
    bool displaced(const Str &uri) const { return moved.count(uri); }
    void redraw() { gtk_widget_queue_draw(canvas); }
    void settle(const std::set<Str> *uris = nullptr);       // With the grid on, where things were put is from now on the cell they went to.
    void put(const Str &uri, double x, double y);
    void adjusted(GtkAdjustment *v);
private:
    struct Press { One it; double x, y; std::shared_ptr<GdkEvent> ev; bool was, wait = false; std::set<Str> base; };
    std::optional<Press> pressed;
    std::optional<std::array<double, 4>> band;
    std::optional<Str> over;                                // "" is the whole view
    guint slow = 0, roll = 0;
    int edge = 0, high = 0;
    Point grab{};
    GtkAdjustment *vadj() const;
    double top() const;
    void place_free();
    std::set<Str> stood, moved;                              // shown before this layout; given another spot than a taken one
    std::pair<size_t, size_t> visible() const;
    void forget_text();
    PangoLayout *text(Thing *i);
    std::pair<Box, Box> rects(Thing *i);
    void draw(cairo_t *cr);
    One item_at(double x, double y);
    void show_item(const Str &uri);
    bool press(GdkEventButton *e);
    bool motion(GdkEventMotion *e);
    void band_select();
    bool auto_scroll();
    bool release(GdkEventButton *e);
    bool key(GdkEventKey *e);
    void arrow(const Str &k, bool extend);
    void drag_begin(GdkDragContext *ctx);
    One target(double x, double y);
    bool drag_motion(GdkDragContext *ctx, int x, int y, guint t);
    void received(GdkDragContext *ctx, int x, int y, GtkSelectionData *data, guint t);
    bool where(GdkRectangle *r);
    void finish_edit(bool cancel = false);
};

/* A list of items that selects, drags, drops and renames like the icon view.  Column 0 of the store holds the item, or nothing for a "Loading" row. */
struct Rows : Obj {
    Finding *host;
    int icon = 16;
    bool gone = false, quiet = false;
    GtkTreeView *w;
    GtkTreeStore *store;
    GtkTreeViewColumn *name_col;
    std::unordered_map<Str, GtkTreeIter> iters;
    One edited;
    Str typed;
    double typed_at = 0;

    explicit Rows(Finding *host);
    One item(GtkTreeIter *it) const;
    One item(GtkTreePath *p) const;
    bool put(const List &items, GtkTreeIter *parent = nullptr);       // Show items under parent. Rows that stay the same are left alone.
    void forget(GtkTreeIter *it);
    List selected() const;
    void select(const Strs &uris, bool scroll = true, bool tell = true);
    void start_edit(Thing *i);
    void set_cursor(GtkTreePath *p) { gtk_tree_view_set_cursor(w, p, nullptr, false); }
    GtkTreeSelection *selection() const { return gtk_tree_view_get_selection(w); }
    void set_item(GtkTreeIter *it, Thing *i);
    void add_waiting(GtkTreeIter *parent);
    GtkTreeModel *m() const { return GTK_TREE_MODEL(store); }
    /* what differs between the list and a column */
    virtual bool expandable(Thing *) { return false; }
    virtual void closed(const Str &) {}
    virtual Str default_uri();
    virtual bool sideways(bool right);
    virtual void selection_changed();
    virtual void edit_over();
    virtual Str fs();
    virtual bool accepts_drops();
private:
    struct Press { std::shared_ptr<GtkTreePath> path; One it; double x, y; std::shared_ptr<GdkEvent> ev; bool wait, was; };
    std::optional<Press> pressed;
    GtkCellRenderer *pix, *name;
    guint slow = 0;
    Point grab{};
    bool press(GdkEventButton *e);
    bool motion(GdkEventMotion *e);
    bool release(GdkEventButton *e);
    bool key(GdkEventKey *e);
    void stop_edit();
    void begin(GdkDragContext *ctx);
    std::pair<std::shared_ptr<GtkTreePath>, One> target(int x, int y);
    bool drag_over(GdkDragContext *ctx, int x, int y, guint t);
    void received(GdkDragContext *ctx, int x, int y, GtkSelectionData *data, guint t);
};

struct ListRows;
struct ListView : View {                                    // Rows with sortable columns; triangles open folders in place.
    Keep<ListRows> rows;
    std::map<Str, Keep<model::Folder>> folders;
    Strs order;                                             // in which they were opened
    Vec<std::pair<const char *, GtkTreeViewColumn *>> cols;
    explicit ListView(Finding *host);
    void set_items(const List &items) override;
    List selected() override;
    void select(const Strs &uris) override;
    void select_all() override;
    void focus_view() override;
    void start_edit(Thing *i) override;
    bool has(const Str &uri) override;
    void close() override;
    std::pair<Str, double> typing(GtkWidget *f) override;
    void fill(model::Folder *f);
    void closed(const Str &uri);
};

struct ColumnRows;
struct ColumnView;
struct Column : Obj {
    ColumnView *view;
    Str uri, want;
    GtkWidget *w, *sw;
    Keep<ColumnRows> rows;
    Keep<model::Folder> folder;
    double from_x = 0;
    int from_w = 0;
    Column(ColumnView *view, const Str &uri);
    void filled(model::Folder *f);
    List chosen();
};
struct ColumnView : View {
    Vec<Keep<Column>> columns;
    GtkWidget *sw, *row, *preview = nullptr;
    explicit ColumnView(Finding *host);
    void show_place(const Str &uri);                        // Show uri with its enclosing folders to the left.
    void picked(Column *c);
    void set_items(const List &) override { for (auto &c : Vec<Keep<Column>>(columns)) c->filled(c->folder); }
    List selected() override;                               // The deepest selection; an open folder counts once the pointer or keyboard is in its parent.
    void select(const Strs &uris) override;
    void select_all() override;
    void focus_view() override;
    void start_edit(Thing *i) override;
    bool has(const Str &uri) override;
    void close() override { for (auto &c : columns) c->folder->close(); }
    std::pair<Str, double> typing(GtkWidget *f) override;
    Str place() override { return columns.empty() ? "file:///" : columns.back()->uri; }
private:
    Column *add(const Str &uri);
    void take_away(size_t n);
    void cut(size_t n);
    void end();
    void look(Thing *i);
    Column *active();
};

/* What windows and the desktop have in common: opening, renaming, the clipboard, dropping, the Trash, and the menus for them. */
struct Finder;
struct Finding : Window, ops::Shows {
    Finder *finder;
    Keep<View> view;
    Keep<model::Folder> folder;
    Strs later;                                             // what to select once it is there
    bool edit_later = false;

    Finding(Finder *app, const char *title, int width = 0, int height = 0, bool growbox = true);
    virtual Str here() = 0;                                 // place(): the folder shown
    virtual model::Sorting sorting() = 0;
    virtual int icon_size() = 0;
    virtual void go(const Str &uri, bool other_window) = 0;
    virtual void navigate(bool back) {}
    virtual void redraw() = 0;
    virtual void selection_changed() = 0;
    virtual void edit_over() {}
    virtual void positions_changed() {}
    virtual void paint_background(cairo_t *cr, int w, int h);
    virtual void renamed(const Str &old, const Str &fresh) { select_later({ fresh }); }
    virtual Items view_entries() { return { { "Show View Options", "win.view-options" } }; }
    virtual void folder_changed(model::Folder *) {}
    virtual List narrowed(model::Folder *, List items) { return items; }     // what of a folder's items is shown
    virtual void folder_failed(model::Folder *, const Trouble &) {}
    virtual void place_changed() {}
    virtual void land(Strs uris, Thing *item, GdkDragAction action, const Point *at = nullptr, const Str &where = "");
    std::set<Str> &cut_uris();
    bool accepts_drops();
    Str fs();
    Parent dialog_parent() const { return is_desktop() ? Parent(nullptr) : Parent(this); }
    List items() { return view ? view->selected() : List(); }
    Strs uris() { Strs v; for (auto &i : items()) v.push_back(i->uri); return v; }

    void open_items(const List &items, bool other_window = false);
    void open_with(GAppInfo *app, const Strs &uris);
    void rename_item(Thing *i, const Str &text);
    void trash(Strs uris);
    void popup(const List &items, GdkEventButton *e);
    void update_actions();
    void update_undo();
    bool quick_key(GdkEventKey *e);                         // Space shows the selection in Quick Look, unless it belongs to a name that is being typed.
    void act_cut() override { if (!text_field("cut-clipboard")) put(true); }
    void act_copy() override { if (!text_field("copy-clipboard")) put(false); }
    void act_paste() override { if (!text_field("paste-clipboard")) paste_into(here()); }
    void act_trash();
    void act_delete();
    void arrived(const ops::Files &files);
private:
    void enter(Thing *i, bool other_window);
    void open_launcher(Thing *i);
    bool runnable(Thing *i);
    void ask_run(Thing *i);
    void no_app(Thing *i);
    void choose_app(const List &items);
    void mount(Thing *i, bool other_window);
    void mark_launcher(const ops::Files &files);
    void save_link(const Str &url, const Str &dest);
    void original();
    void favorite();
    void rename();
    void info();
    void new_folder();
    void compress();
    void compress_options();
    void extract_to();
    Strs archive_paths();
    List picture_items();
    Ref<GMenu> convert_menu();
    void terminal();
    void copy_path();
    void put(bool cut);
    bool text_field(const char *signal);
    void paste_into(const Str &dest);
    void paste_image(const Str &dest);
    Items context_menu(const List &items);
    Items background_menu(const Str &scheme);
    Ref<GMenu> templates();
    void make_file(const Str &pattern);
};
Ref<GMenu> open_with_menu(const List &items);               // the programs that can open all of these; none if that cannot be said
void eject(Thing *i, GtkWindow *w);

struct Sidebar;                                             // disks, places and favourites at the left: see sidebar.cc

struct FinderWindow : Finding {                             // sidebar, toolbar, tabs, status line and one of the three views
    struct Tab { Str uri, kind, by; bool rev = false; Strs back, forward, sel; };   // a tab that is not in front
    Vec<Tab> tabs{ Tab{} };                                  // the one in front is only up to date after stow()
    size_t tab = 0;
    GtkWidget *tabbar = nullptr, *finding_entry = nullptr, *split = nullptr;
    std::shared_ptr<Sidebar> side;
    Str filter, filtered_at;                                // only names with this in them are shown, and where that was typed
    Str kind, uri, by, last_size;
    bool rev;
    int size;
    Strs back, forward;
    BigButton back_btn;
    GtkWidget *vb, *status, *bar, *empty_btn, *holder;
    guint busy = 0;
    int watch = 0;
    FinderWindow(Finder *app, const Str &uri, const Json *kept = nullptr);      // kept: how it was when the desktop was reloaded, from keep()
    Json keep();
    Str here() override { return kind == "column" && view ? view->place() : uri; }
    model::Sorting sorting() override { return { by, rev }; }
    int icon_size() override { return size; }
    void go(const Str &uri, bool other_window) override { go_to(uri, other_window); }
    void go_to(const Str &uri, bool other_window = false, bool remember = true);
    void navigate(bool back) override;
    void redraw() override { if (view) gtk_widget_queue_draw(view->w); }
    void selection_changed() override;
    void edit_over() override { if (folder) folder_changed(folder); }
    Items view_entries() override;
    void folder_changed(model::Folder *f) override;
    void folder_failed(model::Folder *f, const Trouble &e) override;
    void place_changed() override;
    void select_later(const Strs &uris, bool edit = false) override;
    void toggle_toolbar() override;
    void act_select_all() override;
    void destroyed() override;
    void set_view(const Str &kind);
    void sort_by(const Str &by, bool flip = true);
    void takes(GtkWidget *b, const Str &where);             // Folders in the toolbar take files too.
    void new_tab(const Str &uri);
    void show_tab(size_t n);
    void close_tab(size_t n);
    void act_close() override { if (tabs.size() > 1) close_tab(tab); else Window::act_close(); }
    List narrowed(model::Folder *f, List items) override;
    int shortcut_tabs(GdkEventKey *e);
private:
    void stow();
    void load_tab();
    void draw_tabs();
    void set_filter(const Str &text);
    void make_sidebar();
    void put_back(const Json &d);
    void show_place();
    void path_hint();
    void mount_enclosing(model::Folder *f);
    void choose_later();
    void make_view();
    void refresh();
    void conf_changed();
    void update_status();
    void up();
    bool keys(GdkEventKey *e);
};

struct Desktop : Finding {                                  // the picture, the disks, and whatever is in ~/Desktop
    Str dir;
    explicit Desktop(Finder *app);
    IconView *icons() { return (IconView *)view.p; }
    bool is_desktop() const override { return true; }
    Str here() override { return uri_of(dir); }
    model::Sorting sorting() override { return { "name", false }; }
    int icon_size() override { return conf.whole("desktop", "icon_size"); }
    void go(const Str &uri, bool) override;
    void redraw() override { gtk_widget_queue_draw(view->w); }
    void selection_changed() override;
    void positions_changed() override { save_soon(); }
    void paint_background(cairo_t *cr, int w, int h) override;
    void renamed(const Str &old, const Str &fresh) override;
    Items view_entries() override;
    void land(Strs uris, Thing *item, GdkDragAction action, const Point *at = nullptr, const Str &where = "") override;
    void select_later(const Strs &uris, bool edit = false) override;
    bool on_close() override { return true; }
    void act_close() override {}
    void act_zoom() override {}
    void act_select_all() override { view->select_all(); }
private:
    GdkScreen *screen;
    guint settling = 0, busy = 0, saving = 0;
    int64_t changed_at;
    Surface paper;
    std::tuple<Str, Str, Str, int, int, int> paper_key;
    std::set<Str> dropped;                                  // what was just let go here
    std::optional<std::tuple<Str, int, bool>> dock;
    void rotate();
    void settle(int tries = 6);
    void fit();
    void refresh();
    void adopt_positions();
    void choose_later();
    void conf_changed();
    void load_positions();
    void save_soon();
    void save();
    bool keys(GdkEventKey *e);
};
Str desktop_dir();
std::shared_ptr<Sidebar> make_sidebar(FinderWindow *win, GtkWidget **widget);
void mark_place(Sidebar &s, const Str &uri);                // the row of the place that is shown

/* Show Info, View Options, Connect to Server, Go to Folder and renaming many */
One item_for(const Str &uri);
void show_info(Finder *app, Thing *i);
void view_options(Finding *win);
void connect_dialog(Finding *win);
void go_to_folder(Finding *win);
void rename_many(Finding *win, const List &items);

struct QuickLook : Win {                                    // see quicklook.cc
    virtual Finding *of() const = 0;
    virtual bool key(GdkEventKey *e) = 0;
    virtual void toggle(Finding *host) = 0;
    virtual void follow(Finding *host) = 0;
    virtual void host_gone(Finding *host) = 0;
    static QuickLook *make(Finder *app);
};

struct Finder : App {
    Desktop *desktop = nullptr;
    Strs places;
    GtkWidget *prefs = nullptr;
    QuickLook *look = nullptr;
    Ref<GMenu> ow = own(g_menu_new()), recents = own(g_menu_new());
    Finder();
    Items menus() override;
    void actions() override;
    void startup() override;
    int command_line(GApplicationCommandLine *cl, const Strs &args) override;
    void act_quit() override;                               // The Finder never really quits while it runs the desktop.
    void act_preferences() override;
    Vec<FinderWindow *> browsers();
    Vec<Finding *> findings();
    void start_desktop();
    Str keep();                                             // The desktop is reloaded: note the open windows, unless something is being copied.
    void new_window();
    FinderWindow *open_folder(const Str &uri, bool fresh = false);
    void go(const Str &where);
    void reveal(const Strs &uris);
    void trash(const Strs &uris);
    void empty_trash(ops::Owner parent);
    void quick_look(Finding *w);
    void window_gone(Finding *w);
    void selection_changed(Finding *w);
    void update_open_with(Finding *w);
    void redraw();
    void remember_place(const Str &uri);
    Finding *front();                                       // the window in use, if it shows a folder
    GDBusConnection *bus() { return g_application_get_dbus_connection(G_APPLICATION(app)); }
private:
    void serve();
    void fill_recents();
    Str first_place();
};
}
