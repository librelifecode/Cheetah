/* List view (with triangles that open folders in place) and column view: see finder.h.  As cheetah/finder/lists.py. */
#include "finder.h"
#include "peek.h"

namespace finder {
static gpointer hold_item(gpointer p) { ((Thing *)p)->hold(); return p; }
static void drop_item(gpointer p) { ((Thing *)p)->drop(); }
static GType item_type() { static GType t = g_boxed_type_register_static("CheetahFinderItem", hold_item, drop_item); return t; }
using Path = std::shared_ptr<GtkTreePath>;
static Path kept(GtkTreePath *p) { return { p, gtk_tree_path_free }; }
static std::shared_ptr<GdkEvent> copied(void *e) { return { gdk_event_copy((GdkEvent *)e), gdk_event_free }; }

Rows::Rows(Finding *h) : host(h)
{
    GType t = item_type();
    store = gtk_tree_store_newv(1, &t);
    w = GTK_TREE_VIEW(mk(GTK_TYPE_TREE_VIEW, { { "model", store }, { "headers-visible", false }, { "enable-search", false }, { "activate-on-single-click", false } }));
    g_object_unref(store);
    on(w, "destroy", [this] { gone = true; stop(slow); pressed.reset(); });
    gtk_tree_selection_set_mode(selection(), GTK_SELECTION_MULTIPLE);
    on(selection(), "changed", [this] { if (!quiet && !gone) selection_changed(); });
    gtk_tree_view_set_rubber_banding(w, true);
    name_col = gtk_tree_view_column_new(); gtk_tree_view_column_set_title(name_col, "Name");
    pix = (GtkCellRenderer *)make_(GTK_TYPE_CELL_RENDERER_PIXBUF, { { "xpad", 3 } });
    name = (GtkCellRenderer *)make_(GTK_TYPE_CELL_RENDERER_TEXT, { { "ellipsize", PANGO_ELLIPSIZE_MIDDLE } });
    gtk_tree_view_column_pack_start(name_col, pix, false); gtk_tree_view_column_pack_start(name_col, name, true);
    gtk_tree_view_column_set_cell_data_func(name_col, pix, [](GtkTreeViewColumn *, GtkCellRenderer *cell, GtkTreeModel *, GtkTreeIter *it, gpointer p) {
        auto *me = (Rows *)p;
        One i = me->item(it);
        Surface s;
        if (i) s = images::item_surface(i, me->icon, gtk_widget_get_scale_factor(GTK_WIDGET(me->w)), [me = Keep<Rows>(me)] { if (!me->gone) gtk_widget_queue_draw(GTK_WIDGET(me->w)); }, false);
        g_object_set(cell, "surface", s.p, nullptr);
    }, this, nullptr);
    gtk_tree_view_column_set_cell_data_func(name_col, name, [](GtkTreeViewColumn *, GtkCellRenderer *cell, GtkTreeModel *, GtkTreeIter *it, gpointer p) {
        auto *me = (Rows *)p;
        One i = me->item(it);
        bool dim = !i || i->hidden || me->host->cut_uris().count(i->uri);
        g_object_set(cell, "text", i ? i->name.c_str() : "Loading…", "foreground", dim ? "#808086" : nullptr, nullptr);
    }, this, nullptr);
    gtk_tree_view_append_column(w, name_col);
    on(name, "edited", [this](GtkCellRenderer *, const char *, const char *text) {
        One i = edited;
        Str t = strip(text);
        Keep<Rows> me(this);
        stop_edit();
        if (i && !t.empty() && t != i->name) host->rename_item(i, t);
    });
    on(name, "editing-canceled", [this] { if (!gone) stop_edit(); });
    on(name, "editing-started", [this](GtkCellRenderer *, GtkWidget *entry) {
        if (!edited) return;
        One i = edited;
        Str raw = i->edit_name();
        gtk_entry_set_text(GTK_ENTRY(entry), raw.c_str());
        idle([e = Ref<GtkWidget>(entry), n = (int)length(ops::split_ext(raw, i->is_dir).first)] { gtk_editable_select_region(GTK_EDITABLE(e.p), 0, n); });
    });
    on(w, "button-press-event", [this](GtkWidget *, GdkEventButton *e) { return press(e); });
    on(w, "button-release-event", [this](GtkWidget *, GdkEventButton *e) { return release(e); });
    on(w, "motion-notify-event", [this](GtkWidget *, GdkEventMotion *e) { return motion(e); });
    on(w, "key-press-event", [this](GtkWidget *, GdkEventKey *e) { return key(e); });
    on(w, "row-activated", [this] { host->open_items(selected()); });
    on(w, "drag-begin", [this](GtkWidget *, GdkDragContext *c) { begin(c); });
    on(w, "drag-data-get", [](GtkWidget *, GdkDragContext *, GtkSelectionData *d) { give_uris(d); });
    on(w, "drag-end", [] { DRAG = {}; });
    on(w, "drag-motion", [this](GtkWidget *, GdkDragContext *c, int x, int y, guint t) { return drag_over(c, x, y, t); });
    on(w, "drag-leave", [this] { gtk_tree_view_set_drag_dest_row(w, nullptr, GTK_TREE_VIEW_DROP_BEFORE); });
    on(w, "drag-drop", [this](GtkWidget *, GdkDragContext *c, int, int, guint t) { return take_drop(GTK_WIDGET(w), c, t).has_value(); });
    on(w, "drag-data-received", [this](GtkWidget *, GdkDragContext *c, int x, int y, GtkSelectionData *d, guint, guint t) { received(c, x, y, d, t); });
    gtk_drag_dest_set(GTK_WIDGET(w), (GtkDestDefaults)0, TARGETS, 1, ACTIONS);
}

Str Rows::default_uri() { return host->here(); }
void Rows::selection_changed() { host->selection_changed(); }
void Rows::edit_over() { host->edit_over(); }
Str Rows::fs() { return host->fs(); }
bool Rows::accepts_drops() { return host->accepts_drops(); }

One Rows::item(GtkTreeIter *it) const
{
    Thing *i = nullptr;
    gtk_tree_model_get(m(), it, 0, &i, -1);
    One out(i);
    if (i) i->drop();
    return out;
}
One Rows::item(GtkTreePath *p) const { GtkTreeIter it; return gtk_tree_model_get_iter(m(), &it, p) ? item(&it) : One(); }
void Rows::set_item(GtkTreeIter *it, Thing *i) { gtk_tree_store_set(store, it, 0, i, -1); }
void Rows::add_waiting(GtkTreeIter *parent) { GtkTreeIter c; gtk_tree_store_append(store, &c, parent); }

bool Rows::put(const List &items, GtkTreeIter *parent)
{
    GtkTreeIter c;
    size_t n = 0;
    bool same = true;
    for (bool ok = gtk_tree_model_iter_children(m(), &c, parent); ok; ok = gtk_tree_model_iter_next(m(), &c), n++) if (same) { One i = item(&c); same = i && n < items.size() && i->uri == items[n]->uri; }
    if (same && n == items.size()) {
        gtk_tree_model_iter_children(m(), &c, parent);
        for (auto &i : items) { set_item(&c, i); gtk_tree_model_iter_next(m(), &c); }
        return false;
    }
    std::set<Str> before, want;
    for (auto &i : selected()) before.insert(i->uri);
    for (auto &i : items) want.insert(i->uri);
    quiet = true;
    std::unordered_map<Str, GtkTreeIter> have;
    for (bool ok = gtk_tree_model_iter_children(m(), &c, parent); ok;) {        // remove what is gone
        One i = item(&c);
        if (!i || !want.count(i->uri)) { forget(&c); ok = gtk_tree_store_remove(store, &c); }
        else { have[i->uri] = c; ok = gtk_tree_model_iter_next(m(), &c); }
    }
    GtkTreeIter prev;
    bool first = true;
    for (auto &i : items) {                                 // insert and reorder
        if (auto h = have.find(i->uri); h == have.end()) {
            gtk_tree_store_insert_after(store, &c, parent, first ? nullptr : &prev);
            set_item(&c, i);
            if (expandable(i)) add_waiting(&c);
        } else {
            c = h->second;
            set_item(&c, i);
            GtkTreeIter next = prev;
            bool there = first ? gtk_tree_model_iter_children(m(), &next, parent) : gtk_tree_model_iter_next(m(), &next);
            if (!there || next.user_data != c.user_data) gtk_tree_store_move_after(store, &c, first ? nullptr : &prev);
        }
        iters[i->uri] = c;
        prev = c; first = false;
    }
    quiet = false;
    std::set<Str> after;
    for (auto &i : selected()) after.insert(i->uri);
    if (after != before) selection_changed();
    return true;
}

void Rows::forget(GtkTreeIter *it)
{
    if (One i = item(it)) { iters.erase(i->uri); closed(i->uri); }
    GtkTreeIter c;
    for (bool ok = gtk_tree_model_iter_children(m(), &c, it); ok; ok = gtk_tree_model_iter_next(m(), &c)) forget(&c);
}

/* --- selection */
List Rows::selected() const
{
    List out;
    if (gone) return out;
    GList *l = gtk_tree_selection_get_selected_rows(selection(), nullptr);
    for (GList *p = l; p; p = p->next) if (One i = item((GtkTreePath *)p->data)) out.push_back(i);
    g_list_free_full(l, (GDestroyNotify)gtk_tree_path_free);
    return out;
}

void Rows::select(const Strs &uris, bool scroll, bool tell)
{
    quiet = true;
    gtk_tree_selection_unselect_all(selection());
    Path first;
    for (auto &u : uris) {
        auto it = iters.find(u);
        if (it == iters.end()) continue;
        Path p = kept(gtk_tree_model_get_path(m(), &it->second));
        if (gtk_tree_path_get_depth(p.get()) > 1) gtk_tree_view_expand_to_path(w, p.get());
        if (!first) { first = p; set_cursor(p.get()); }
        gtk_tree_selection_select_path(selection(), p.get());
    }
    if (first && scroll) gtk_tree_view_scroll_to_cell(w, first.get(), nullptr, false, 0, 0);
    quiet = false;
    if (tell) selection_changed();
}

/* --- mouse */
bool Rows::press(GdkEventButton *e)
{
    if (e->window != gtk_tree_view_get_bin_window(w)) return false;
    Keep<Rows> me(this);
    gtk_widget_grab_focus(GTK_WIDGET(w));
    stop(slow);
    if (e->button == 8 || e->button == 9) { host->navigate(e->button == 8); return true; }
    GtkTreePath *at = nullptr;
    GtkTreeViewColumn *col = nullptr;
    One i;
    bool triangle = false;
    if (gtk_tree_view_get_path_at_pos(w, (int)e->x, (int)e->y, &at, &col, nullptr, nullptr)) {
        GdkRectangle r;
        gtk_tree_view_get_cell_area(w, at, col, &r);
        i = item(at); triangle = col == name_col && e->x < r.x;
    }
    Path p = at ? kept(at) : nullptr;
    auto *s = selection();
    if (e->button == 3) {
        if (i && !gtk_tree_selection_path_is_selected(s, at)) { quiet = true; gtk_tree_selection_unselect_all(s); quiet = false; set_cursor(at); }
        else if (!i) gtk_tree_selection_unselect_all(s);
        host->popup(selected(), e);
        return true;
    }
    if (!p) { if (!(e->state & GDK_CONTROL_MASK)) gtk_tree_selection_unselect_all(s); return false; }
    if (triangle || !i) return false;
    if (e->type == GDK_2BUTTON_PRESS && e->button == 1) { pressed.reset(); List l = selected(); host->open_items(l.empty() ? List{ i } : l); return true; }
    if (e->type != GDK_BUTTON_PRESS) return true;
    if (e->button == 2) { select({ i->uri }, false); host->open_items({ i }, true); return true; }
    if (e->button != 1) return false;
    bool was_on = gtk_tree_selection_path_is_selected(s, at);
    pressed = Press{ p, i, e->x, e->y, copied(e), false, was_on && gtk_tree_selection_count_selected_rows(s) == 1 };
    if (e->state & GDK_CONTROL_MASK) (was_on ? gtk_tree_selection_unselect_path : gtk_tree_selection_select_path)(s, at);
    else if (e->state & GDK_SHIFT_MASK) {
        GtkTreePath *cur = nullptr;
        gtk_tree_view_get_cursor(w, &cur, nullptr);
        if (cur) { gtk_tree_selection_unselect_all(s); gtk_tree_selection_select_range(s, cur, at); gtk_tree_path_free(cur); }
        else gtk_tree_selection_select_path(s, at);
    } else if (was_on) pressed->wait = true;
    else set_cursor(at);
    return true;
}

bool Rows::motion(GdkEventMotion *e)
{
    if (!pressed || !(e->state & GDK_BUTTON1_MASK)) return false;
    if (gtk_drag_check_threshold(GTK_WIDGET(w), (int)pressed->x, (int)pressed->y, (int)e->x, (int)e->y)) {
        Press p = *pressed;
        pressed.reset();
        gtk_tree_selection_select_path(selection(), p.path.get());
        grab = { p.x, p.y };
        int x, y;
        gtk_tree_view_convert_bin_window_to_widget_coords(w, (int)p.x, (int)p.y, &x, &y);
        GtkTargetList *l = gtk_target_list_new(TARGETS, 1);
        gtk_drag_begin_with_coordinates(GTK_WIDGET(w), l, ACTIONS, 1, p.ev.get(), x, y);
        gtk_target_list_unref(l);
    }
    return true;
}

bool Rows::release(GdkEventButton *e)
{
    Keep<Rows> me(this);
    auto p = std::exchange(pressed, {});
    if (!p || e->button != 1) return false;
    if (p->wait) {
        if (!p->was) set_cursor(p->path.get());
        else if (p->it->renamable() && !conf.flag("desktop", "single_click")) {
            GdkRectangle r;
            gtk_tree_view_get_cell_area(w, p->path.get(), name_col, &r);
            if (r.x + icon + 6 < e->x && e->x < r.x + r.width) slow = after(std::max(450, conf.whole("mouse", "double_click") + 60), [this, i = p->it] { slow = 0; start_edit(i); });
        }
    }
    if (conf.flag("desktop", "single_click") && !(e->state & (GDK_CONTROL_MASK | GDK_SHIFT_MASK))) host->open_items({ p->it });
    return true;
}

/* --- keyboard */
bool Rows::key(GdkEventKey *e)
{
    Keep<Rows> me(this);
    bool mod = e->state & COMMAND;
    List sel = selected();
    switch (e->keyval) {
    case GDK_KEY_F2: if (sel.size() == 1) { start_edit(sel[0]); return true; } break;
    case GDK_KEY_Menu: host->popup(sel, nullptr); return true;
    case GDK_KEY_Escape: gtk_tree_selection_unselect_all(selection()); return true;
    case GDK_KEY_Left: case GDK_KEY_Right: if (!mod) return sideways(e->keyval == GDK_KEY_Right); break;
    }
    gunichar c = gdk_keyval_to_unicode(e->keyval);
    double t = monotonic();
    if (mod || !((c > 32 && c != 127) || (c == 32 && !typed.empty() && t - typed_at < 1))) return false;
    typed = (t - typed_at < 1 ? typed : Str()) + fold(utf8(c)); typed_at = t;
    GtkTreeIter it;
    for (bool ok = gtk_tree_model_iter_children(m(), &it, nullptr); ok; ok = gtk_tree_model_iter_next(m(), &it)) if (One i = item(&it); i && fold(i->name).starts_with(typed)) { set_cursor(kept(gtk_tree_model_get_path(m(), &it)).get()); break; }
    return true;
}

bool Rows::sideways(bool right)
{
    GtkTreePath *at = nullptr;
    gtk_tree_view_get_cursor(w, &at, nullptr);
    if (!at) return false;
    Path p = kept(at);
    if (right) gtk_tree_view_expand_row(w, at, false);
    else if (gtk_tree_view_row_expanded(w, at)) gtk_tree_view_collapse_row(w, at);
    else if (gtk_tree_path_get_depth(at) > 1) { gtk_tree_path_up(at); set_cursor(at); }
    return true;
}

/* --- renaming */
void Rows::start_edit(Thing *i)
{
    auto it = iters.find(i->uri);
    if (!i->renamable() || it == iters.end()) { gtk_widget_error_bell(GTK_WIDGET(w)); return; }
    edited = i;
    g_object_set(name, "editable", true, nullptr);
    gtk_tree_view_set_cursor_on_cell(w, kept(gtk_tree_model_get_path(m(), &it->second)).get(), name_col, name, true);
}
void Rows::stop_edit() { edited = {}; g_object_set(name, "editable", false, nullptr); edit_over(); }

/* --- drag and drop */
void Rows::begin(GdkDragContext *ctx)
{
    List l = selected();
    int scale = gtk_widget_get_scale_factor(GTK_WIDGET(w));
    Vec<Spot> spots;
    for (size_t n = 0; n < l.size() && n < 40; n++) {
        GdkRectangle a;
        gtk_tree_view_get_cell_area(w, kept(gtk_tree_model_get_path(m(), &iters.at(l[n]->uri))).get(), name_col, &a);
        spots.push_back({ images::item_surface(l[n], icon, scale, [me = Keep<Rows>(this)] { if (!me->gone) gtk_widget_queue_draw(GTK_WIDGET(me->w)); }, false), own(gtk_widget_create_pango_layout(GTK_WIDGET(w), cut(l[n]->name, 0, 60).c_str())),
                          a.x + 3 - grab.x, a.y + (a.height - icon) / 2. - grab.y, a.x + icon + 9 - grab.x, a.y + 2 - grab.y });
    }
    drag_from(this, l);
    if (!spots.empty()) gtk_drag_set_icon_surface(ctx, drag_picture(spots, scale));
}

std::pair<Path, One> Rows::target(int x, int y)
{
    int bx, by;
    gtk_tree_view_convert_widget_to_bin_window_coords(w, x, y, &bx, &by);
    GtkTreePath *p = nullptr;
    if (by < 0 || !gtk_tree_view_get_path_at_pos(w, bx, by, &p, nullptr, nullptr, nullptr)) return {};
    Path k = kept(p);
    One i = item(p);
    if (i && (i->is_dir || i->app) && !DRAG.uris.count(i->uri)) return { k, i };
    return {};
}

bool Rows::drag_over(GdkDragContext *ctx, int x, int y, guint t)
{
    auto [p, i] = target(x, y);
    GdkDragAction a;
    if (i) a = i->app ? GDK_ACTION_COPY : drop_action(ctx, i->fs());
    else if (DRAG.view == this || !accepts_drops()) a = (GdkDragAction)0;
    else a = drop_action(ctx, fs());
    gtk_tree_view_set_drag_dest_row(w, p.get(), p ? GTK_TREE_VIEW_DROP_INTO_OR_AFTER : GTK_TREE_VIEW_DROP_BEFORE);
    gdk_drag_status(ctx, a, t);
    return true;
}

void Rows::received(GdkDragContext *ctx, int x, int y, GtkSelectionData *data, guint t)
{
    Keep<Rows> me(this);
    g_signal_stop_emission_by_name(w, "drag-data-received");
    Strs uris = dropped_uris(data);
    One i = target(x, y).second;
    GdkDragAction a = gdk_drag_context_get_selected_action(ctx);
    if (!a) a = drop_action(ctx, i ? i->fs() : fs());
    gtk_drag_finish(ctx, !uris.empty(), false, t);
    if (uris.empty()) return;
    if (i && i->app) host->open_with(i->app, uris);
    else host->land(uris, i, a, nullptr, default_uri());
}

/* ---- the list */
struct ListRows : Rows {
    ListView *view;
    ListRows(ListView *v) : Rows(v->host), view(v) {}
    bool expandable(Thing *i) override { return i->is_dir && i->real() && !i->link; }
    void closed(const Str &uri) override { view->closed(uri); }
};

ListView::ListView(Finding *h) : View(h)
{
    rows = new ListRows(this);
    GtkTreeView *t = rows->w;
    gtk_tree_view_set_headers_visible(t, true);
    style(GTK_WIDGET(t), "finder-list");
    gtk_tree_view_set_enable_tree_lines(t, false);
    auto *c = rows->name_col;
    gtk_tree_view_column_set_resizable(c, true); gtk_tree_view_column_set_expand(c, true); gtk_tree_view_column_set_min_width(c, 160);
    gtk_tree_view_column_set_sizing(c, GTK_TREE_VIEW_COLUMN_FIXED); gtk_tree_view_column_set_fixed_width(c, 230);
    cols.push_back({ "name", c });
    struct Show { ListRows *rows; Str (*text)(Thing *); };
    auto add = [&](const char *key, const char *title, int width, float right, Str (*text)(Thing *)) {
        auto *r = (GtkCellRenderer *)make_(GTK_TYPE_CELL_RENDERER_TEXT, { { "xalign", right }, { "ellipsize", PANGO_ELLIPSIZE_END }, { "xpad", 6 } });
        auto *k = gtk_tree_view_column_new();
        gtk_tree_view_column_set_title(k, title); gtk_tree_view_column_pack_start(k, r, true);
        gtk_tree_view_column_set_cell_data_func(k, r, [](GtkTreeViewColumn *, GtkCellRenderer *cell, GtkTreeModel *, GtkTreeIter *it, gpointer p) {
            auto *s = (Show *)p;
            One i = s->rows->item(it);
            g_object_set(cell, "text", i ? s->text(i).c_str() : "", "foreground", !i || i->hidden ? "#808086" : nullptr, nullptr);
        }, new Show{ rows, text }, [](gpointer p) { delete (Show *)p; });
        gtk_tree_view_column_set_sizing(k, GTK_TREE_VIEW_COLUMN_FIXED); gtk_tree_view_column_set_fixed_width(k, width); gtk_tree_view_column_set_resizable(k, true); gtk_tree_view_column_set_alignment(k, right);
        gtk_tree_view_append_column(t, k); cols.push_back({ key, k });
    };
    add("date", "Date Modified", 178, 0, [](Thing *i) { return i->date_text(); });
    add("size", "Size", 74, 1, [](Thing *i) { return i->size_text(); });
    add("kind", "Kind", 130, 0, [](Thing *i) { return i->kind(); });
    for (auto &[key, k] : cols) { gtk_tree_view_column_set_clickable(k, true); on(k, "clicked", [this, key = key] { ((FinderWindow *)host)->sort_by(key); }); }
    on(t, "test-expand-row", [this](GtkWidget *, GtkTreeIter *it) {
        One i = rows->item(it);
        if (i && !folders.count(i->uri)) { folders[i->uri] = new model::Folder(i->uri, [me = Keep<ListView>(this)](model::Folder *f) { me->fill(f); }); order.push_back(i->uri); }
        return false;
    });
    on(t, "row-collapsed", [this](GtkWidget *, GtkTreeIter *at) {
        GtkTreeIter it = *at, c;
        One i = rows->item(&it);
        if (!i || !folders.count(i->uri)) return;
        closed(i->uri);
        for (bool ok = gtk_tree_model_iter_children(rows->m(), &c, &it); ok;) { rows->forget(&c); ok = gtk_tree_store_remove(rows->store, &c); }
        rows->add_waiting(&it);
    });
    on(t, "row-expanded", [this](GtkWidget *, GtkTreeIter *it) {
        One i = rows->item(it);
        auto f = i ? folders.find(i->uri) : folders.end();
        if (f != folders.end() && !f->second->loading) fill(Keep<model::Folder>(f->second));
    });
    w = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    on(w, "destroy", [this] { gone = true; });
    pack(w, scrolled(GTK_WIDGET(t), { .corner = true }), true);
}

void ListView::set_items(const List &items)
{
    if (rows->edited) return;
    auto s = host->sorting();
    for (auto &[k, c] : cols) {
        gtk_tree_view_column_set_sort_indicator(c, s.by == k); gtk_tree_view_column_set_sort_order(c, s.reversed ? GTK_SORT_DESCENDING : GTK_SORT_ASCENDING);
        GList *l = gtk_cell_layout_get_cells(GTK_CELL_LAYOUT(c));
        for (GList *i = l; i; i = i->next) g_object_set(i->data, "cell-background", s.by == k ? dark() ? "#25282e" : "#e9eff7" : nullptr, nullptr);       // the sorted column is tinted
        g_list_free(l);
    }
    rows->put(items);
    for (auto &u : Strs(order)) if (auto f = folders.find(u); f != folders.end()) fill(Keep<model::Folder>(f->second));
    gtk_widget_queue_draw(GTK_WIDGET(rows->w));
}

void ListView::fill(model::Folder *f)
{
    auto i = rows->iters.find(f->uri);
    if (gone || i == rows->iters.end() || rows->edited) return;
    GtkTreeIter it = i->second;
    Path p = kept(gtk_tree_model_get_path(rows->m(), &it));
    bool was = gtk_tree_view_row_expanded(rows->w, p.get());
    List items = model::ordered(f->shown(), host->sorting());
    rows->put(items, &it);
    if (was && !items.empty() && !gtk_tree_view_row_expanded(rows->w, p.get())) gtk_tree_view_expand_row(rows->w, p.get(), false);
}

void ListView::closed(const Str &uri)
{
    auto f = folders.find(uri);
    if (f == folders.end()) return;
    auto folder = f->second;
    folders.erase(f); std::erase(order, uri);
    folder->close();
}

void ListView::close() { for (auto &u : Strs(order)) closed(u); }
List ListView::selected() { return rows->selected(); }
void ListView::select(const Strs &uris) { rows->select(uris); }
void ListView::select_all() { gtk_tree_selection_select_all(rows->selection()); }
void ListView::focus_view() { gtk_widget_grab_focus(GTK_WIDGET(rows->w)); }
void ListView::start_edit(Thing *i) { rows->start_edit(i); }
std::pair<Str, double> ListView::typing(GtkWidget *f) { if (f == GTK_WIDGET(rows->w)) return { rows->typed, rows->typed_at }; return {}; }
bool ListView::has(const Str &uri) { return rows->iters.count(uri); }

/* ---- the columns */
struct ColumnRows : Rows {
    Column *col;
    ColumnRows(Column *c) : Rows(c->view->host), col(c) {}
    Str default_uri() override { return col->uri; }
    void selection_changed() override { if (col->want.empty()) col->view->picked(col); }
    void edit_over() override { col->filled(col->folder); }
    Str fs() override { return col->folder->items.empty() ? "" : (*col->folder->items.begin())->fs(); }
    bool accepts_drops() override { Str s = model::scheme(col->uri); return s != "computer" && s != "applications"; }
    bool sideways(bool right) override
    {
        auto &all = col->view->columns;
        size_t n = std::find_if(all.begin(), all.end(), [&](auto &c) { return c.p == col; }) - all.begin() + (right ? 1 : -1);
        if (n >= all.size()) return true;
        Keep<Column> c = all[n];
        gtk_widget_grab_focus(GTK_WIDGET(c->rows->w));
        if (right && c->rows->selected().empty() && gtk_tree_model_iter_n_children(c->rows->m(), nullptr)) c->rows->set_cursor(kept(gtk_tree_path_new_first()).get());
        else if (!right) c->view->picked(c);
        return true;
    }
};

Column::Column(ColumnView *v, const Str &u) : view(v), uri(u)
{
    w = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    rows = new ColumnRows(this);
    auto *r = (GtkCellRenderer *)make_(GTK_TYPE_CELL_RENDERER_TEXT, { { "xalign", 1. }, { "xpad", 6 } });
    gtk_tree_view_column_pack_end(rows->name_col, r, false);
    gtk_tree_view_column_set_cell_data_func(rows->name_col, r, [](GtkTreeViewColumn *, GtkCellRenderer *cell, GtkTreeModel *, GtkTreeIter *it, gpointer p) {
        One i = ((Rows *)p)->item(it);
        g_object_set(cell, "text", i && i->is_dir ? "▸" : "", nullptr);
    }, (Rows *)rows.p, nullptr);
    sw = scrolled(GTK_WIDGET(rows->w), { .h = GTK_POLICY_NEVER, .v = GTK_POLICY_ALWAYS });
    gtk_widget_set_size_request(sw, 190, -1);
    pack(w, sw, true);
    GtkWidget *grip = gtk_event_box_new(); gtk_widget_set_size_request(grip, 5, -1); style(grip, "column-grip");
    gtk_widget_add_events(grip, GDK_BUTTON_PRESS_MASK | GDK_BUTTON_MOTION_MASK);
    on(grip, "realize", [](GtkWidget *g) { gdk_window_set_cursor(gtk_widget_get_window(g), own(gdk_cursor_new_from_name(gtk_widget_get_display(g), "col-resize"))); });
    on(grip, "button-press-event", [this](GtkWidget *, GdkEventButton *e) { from_x = e->x_root; from_w = gtk_widget_get_allocated_width(sw); });
    on(grip, "motion-notify-event", [this](GtkWidget *, GdkEventMotion *e) { gtk_widget_set_size_request(sw, (int)std::max(90., from_w + e->x_root - from_x), -1); });
    pack(w, grip);
    folder = new model::Folder(uri, [me = Keep<Column>(this)](model::Folder *f) { me->filled(f); }, [me = Keep<ColumnView>(view)](model::Folder *f, const Trouble &e) { if (!me->gone) me->host->folder_failed(f, e); });
}

void Column::filled(model::Folder *f)
{
    if (rows->gone || view->gone || rows->edited) return;
    rows->put(view->host->narrowed(f, model::ordered(f->shown(), view->host->sorting())));
    if (!want.empty() && rows->iters.count(want)) { Str u = std::exchange(want, ""); rows->select({ u }, true, false); }
    view->host->folder_changed(f);
}

List Column::chosen() { return rows->selected(); }

ColumnView::ColumnView(Finding *h) : View(h)
{
    row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    sw = scrolled(row, { .h = GTK_POLICY_ALWAYS, .v = GTK_POLICY_NEVER });
    style(sw, "columns");
    w = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    on(w, "destroy", [this] { gone = true; preview = nullptr; });
    pack(w, sw, true);
}

void ColumnView::show_place(const Str &uri)
{
    for (size_t n = 0; n < columns.size(); n++) if (columns[n]->uri == uri) { cut(n + 1); gtk_tree_selection_unselect_all(columns.back()->rows->selection()); return; }
    while (!columns.empty()) take_away(0);
    Strs chain{ uri };
    if (model::scheme(uri) == "file") for (Str u = uri; u != "file:///";) {
        u = model::parent_of(u);
        if (u.empty() || model::scheme(u) != "file") break;
        chain.insert(chain.begin(), u);
    }
    for (size_t n = 0; n < chain.size(); n++) add(chain[n])->want = n + 1 < chain.size() ? chain[n + 1] : "";
    end();
}

Column *ColumnView::add(const Str &uri)
{
    columns.push_back(new Column(this, uri));
    Column *c = columns.back();
    pack(row, c->w); gtk_widget_show_all(c->w);
    return c;
}

void ColumnView::take_away(size_t n)
{
    Keep<Column> c = columns[n];
    columns.erase(columns.begin() + (long)n);
    c->folder->close(); gtk_widget_destroy(c->w);
    idle([c] {});                                           // it may be in the middle of something
}

void ColumnView::cut(size_t n)
{
    while (columns.size() > n) take_away(columns.size() - 1);
    if (preview) { gtk_widget_destroy(preview); preview = nullptr; }
}

void ColumnView::end()
{
    after(60, [me = Keep<ColumnView>(this)] {
        if (me->gone || me->host->view.p != me.p) return;
        auto *a = gtk_scrolled_window_get_hadjustment(GTK_SCROLLED_WINDOW(me->sw));
        gtk_adjustment_set_value(a, gtk_adjustment_get_upper(a) - gtk_adjustment_get_page_size(a));
    });
}

void ColumnView::picked(Column *c)
{
    size_t n = std::find_if(columns.begin(), columns.end(), [&](auto &x) { return x.p == c; }) - columns.begin() + 1;
    if (n > columns.size() || gone) return;
    List sel = c->rows->selected();
    One f = sel.size() == 1 && sel[0]->is_dir && !(sel[0]->volume && !sel[0]->mount) ? sel[0] : One();
    if (f && n < columns.size() && columns[n]->uri == f->target()) {
        cut(n + 1);
        auto &r = columns[n]->rows;
        r->quiet = true; gtk_tree_selection_unselect_all(r->selection()); r->quiet = false;
    } else {
        cut(n);
        if (f) add(f->target()); else if (sel.size() == 1) look(sel[0]);
    }
    end();
    host->place_changed(); host->selection_changed();
}

/* the picture of what is chosen, as large as it may be */
static void paint_preview(const Ref<GtkWidget> &pic, const One &i)
{
    if (gtk_widget_in_destruction(pic)) return;
    if (auto pb = images::thumbnail(i, 256, [pic, i] { paint_preview(pic, i); })) {
        int pw = gdk_pixbuf_get_width(pb), ph = gdk_pixbuf_get_height(pb);
        double k = std::min({ 200. / pw, 150. / ph, 1. });
        gtk_image_set_from_pixbuf(GTK_IMAGE(pic.p), own(gdk_pixbuf_scale_simple(pb, std::max(1, (int)(pw * k)), std::max(1, (int)(ph * k)), GDK_INTERP_BILINEAR)));
    } else gtk_image_set_from_surface(GTK_IMAGE(pic.p), images::icon_surface(i->icon, 128, gtk_widget_get_scale_factor(pic)));
}

void ColumnView::look(Thing *i)
{
    GtkWidget *v = vbox({}, { .spacing = 4, .margin = 14 }), *pic = gtk_image_new(), *g = mk(GTK_TYPE_GRID, { { "column-spacing", 6 }, { "row-spacing", 3 }, { "halign", GTK_ALIGN_CENTER } });
    gtk_widget_set_size_request(v, 230, -1); gtk_widget_set_size_request(pic, -1, 150);
    pack(v, pic, false, 6);
    paint_preview(pic, i);
    pack(v, label(i->name, "aqua-strong", { .x = .5, .wrap = true, .max = 26, .justify = GTK_JUSTIFY_CENTER }), false, 4);
    int n = 0;
    for (auto &[a, b] : Vec<std::pair<const char *, Str>>{ { "Kind:", i->kind() }, { "Size:", i->size_text() }, { "Modified:", i->date_text() } }) {
        gtk_grid_attach(GTK_GRID(g), label(a, "aqua-small", { .x = 1 }), 0, n, 1, 1); gtk_grid_attach(GTK_GRID(g), label(b, "aqua-small", { .max = 26, .ellipsize = PANGO_ELLIPSIZE_END }), 1, n++, 1, 1);
    }
    pack(v, g);
    if (!i->path.empty() && ops::is_archive(i->ctype)) { pack(v, gtk_separator_new(GTK_ORIENTATION_HORIZONTAL), false, 6); pack(v, archive_peek(i->path, 200)); }
    preview = v;
    pack(row, v); gtk_widget_show_all(v);
}

Column *ColumnView::active()
{
    GtkWidget *f = gtk_window_get_focus(host->w);
    for (auto &c : columns) if (GTK_WIDGET(c->rows->w) == f) return c;
    return nullptr;
}

List ColumnView::selected()
{
    if (Column *a = active()) if (List l = a->rows->selected(); !l.empty()) return l;
    for (size_t n = columns.size(); n--;) if (List l = columns[n]->rows->selected(); !l.empty()) return l;
    return {};
}

void ColumnView::select(const Strs &uris)
{
    if (uris.empty()) return;
    Str p = model::parent_of(uris[0]);
    for (auto &c : columns) if (c->uri == p) {
        Keep<Column> k = c;
        if (k->rows->iters.count(uris[0])) k->rows->select(uris); else k->want = uris[0];
        return;
    }
}

void ColumnView::select_all() { if (columns.empty()) return; Column *a = active(); gtk_tree_selection_select_all((a ? a : columns.back().p)->rows->selection()); }
void ColumnView::focus_view() { if (!columns.empty()) gtk_widget_grab_focus(GTK_WIDGET(columns.back()->rows->w)); }
void ColumnView::start_edit(Thing *i) { for (auto &c : columns) if (c->rows->iters.count(i->uri)) { Keep<Column>(c)->rows->start_edit(i); return; } }
std::pair<Str, double> ColumnView::typing(GtkWidget *f) { for (auto &c : columns) if (GTK_WIDGET(c->rows->w) == f) return { c->rows->typed, c->rows->typed_at }; return {}; }
bool ColumnView::has(const Str &uri) { return std::any_of(columns.begin(), columns.end(), [&](auto &c) { return c->rows->iters.count(uri); }); }
}
