/* What every preference pane is built from: see preferences.h. */
#include "preferences.h"
#include "appdb.h"

#include <unistd.h>

namespace prefs {
bool dry() { const char *d = g_getenv("CHEETAH_DRY_RUN"); return d && *d; }

void system(const Strs &argv, std::function<void(int, Str, Str)> done)
{
    if (dry()) { printf("would run: %s\n", join(" ", argv).c_str()); fflush(stdout); if (done) done(0, "", ""); return; }
    run_async(argv, std::move(done));
}

Str asked(const Strs &argv, double timeout)
{
    Ran r = run_wait(argv, timeout, nullptr, "", { "LC_ALL=C.UTF-8" });
    return r.started && !r.late ? valid(r.out) : "";
}

Str value(const char *g, const char *k)
{
    const char *d = conf_default(g, k);
    Str def = d ? d : "";
    if (def == "true" || def == "false") return yes(conf.flag(g, k));
    if (!def.empty() && to_int(def)) return std::to_string(conf.whole(g, k));
    return conf.text(g, k);
}

/* ---- the pane ---- */
void Pane::start(Prefs *window)
{
    win = window;
    w = vbox({}, { .spacing = 14, .margin = margin() });
    hold();                                         // the widget's
    build();
    gtk_widget_show_all(w);
    watching = conf.watch([this] { sync(); });
    on(w, "destroy", [this] {
        if (gone) return;
        gone = true;
        conf.unwatch(watching);
        while (!late.empty()) flush(late.begin()->first, true);
        closed();
        syncs.clear();
        idle([this] { drop(); });
    });
}

void Pane::sync()
{
    busy = true;
    auto all = syncs;
    for (auto &f : all) f.second();
    busy = false;
}

void Pane::follow(GtkWidget *x, std::function<void()> f)
{
    bool was = busy;
    busy = true; f(); busy = was;
    int id = ++last;
    syncs.emplace_back(id, std::move(f));
    on(x, "destroy", [this, id] { if (!gone) std::erase_if(syncs, [id](auto &s) { return s.first == id; }); });
}

void Pane::put(const char *g, const char *k, const Str &v) { if (!busy) conf.set(g, k, v); }

void Pane::put_soon(const char *g, const char *k, const Str &v)
{
    if (busy) return;
    std::pair<Str, Str> key{ g, k };
    auto i = late.find(key);
    if (i != late.end()) ::stop(i->second.first);
    late[key] = { after(120, [this, key] { flush(key, false); }), v };
}

void Pane::flush(const std::pair<Str, Str> &key, bool cancel)
{
    auto i = late.find(key);
    if (i == late.end()) return;
    auto k = i->first; auto [src, v] = i->second;
    late.erase(i);
    if (cancel) ::stop(src);
    conf.set(k.first.c_str(), k.second.c_str(), v);
}

void Pane::drop_late(const char *g, const char *k)
{
    auto i = late.find({ g, k });
    if (i != late.end()) { ::stop(i->second.first); late.erase(i); }
}

/* --- layout */
GtkWidget *Pane::form(GtkWidget *parent)
{
    grid = mk(GTK_TYPE_GRID, { { "column-spacing", 12 }, { "row-spacing", 10 }, { "halign", GTK_ALIGN_CENTER } });
    rows = 0;
    pack(parent ? parent : w, grid);
    return grid;
}

GtkWidget *Pane::row(const char *text, const Kids &widgets, const Str &under)
{
    GtkWidget *x = widgets.size() == 1 ? widgets[0].w : hbox(widgets, { .spacing = 8 });
    auto *g = GTK_GRID(grid);
    if (text) {
        GtkWidget *l = label(text, "", { .x = 1 });
        bool tall = GTK_IS_BOX(x) && gtk_orientable_get_orientation(GTK_ORIENTABLE(x)) == GTK_ORIENTATION_VERTICAL;
        gtk_widget_set_valign(l, tall ? GTK_ALIGN_START : GTK_ALIGN_CENTER);
        gtk_grid_attach(g, l, 0, rows, 1, 1);
    }
    if (!gtk_widget_get_hexpand(x)) gtk_widget_set_halign(x, GTK_ALIGN_START);
    gtk_grid_attach(g, x, 1, rows++, 1, 1);
    if (!under.empty()) gtk_grid_attach(g, note(under, 60), 1, rows++, 1, 1);
    return x;
}

/* --- widgets bound to a setting */
static bool changed_from_standard(const char *g, const char *k)
{
    auto now = conf.raw(g, k);
    if (!now) return false;
    Str was = conf.standard(g, k);
    auto a = to_real(*now), b = to_real(was);
    return a && b ? *a != *b : *now != was;
}

GtkWidget *Pane::restore(const char *g, const char *k, const char *text)
{
    GtkWidget *b = button(text, [this, g, k] { drop_late(g, k); conf.unset(g, k); sync(); });
    follow(b, [b, g, k] { sensitive(b, changed_from_standard(g, k)); });
    return b;
}

GtkWidget *Pane::check(const char *g, const char *k, const char *text, bool invert)
{
    GtkWidget *b = gtk_check_button_new_with_label(text);
    follow(b, [b, g, k, invert] { set_active(b, conf.flag(g, k) != invert); });
    on(b, "toggled", [this, b, g, k, invert] { put(g, k, yes(active(b) != invert)); });
    return b;
}

GtkWidget *Pane::pop(const char *g, const char *k, const Rows &what, std::function<void()> fn)
{
    GtkWidget *c = combo(what);
    follow(c, [c, g, k] { Str v = value(g, k); if (!set_id(c, v)) { combo_add(c, v, v); set_id(c, v); } });
    on(c, "changed", [this, c, g, k, fn] { put(g, k, combo_id(c)); if (fn) fn(); });
    return c;
}

GtkWidget *Pane::radios(const char *g, const char *k, const Rows &what, bool vertical)
{
    Kids out;
    GtkWidget *first = nullptr;
    Vec<std::pair<GtkWidget *, Str>> all;
    for (auto &[v, t] : what) {
        GtkWidget *b = gtk_radio_button_new_with_label_from_widget(first ? GTK_RADIO_BUTTON(first) : nullptr, t.c_str());
        if (!first) first = b;
        out.push_back(b); all.emplace_back(b, v);
    }
    follow(first, [all, g, k] { Str now = value(g, k); for (auto &[b, v] : all) if (v == now) set_active(b, true); });
    for (auto &[b, v] : all) on(b, "toggled", [this, b = b, v = v, g, k] { if (active(b)) put(g, k, v); });
    return vertical ? vbox(out, { .spacing = 6 }) : hbox(out, { .spacing = 12 });
}

Slide Pane::slide(const char *g, const char *k, double lo, double hi, double step, SlideLook o)
{
    GtkWidget *s = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, lo, hi, step);
    gtk_scale_set_draw_value(GTK_SCALE(s), false); size(s, o.width, -1);
    for (double m : o.marks) gtk_scale_add_mark(GTK_SCALE(s), m, GTK_POS_BOTTOM, nullptr);
    Str def = conf.standard(g, k);
    bool whole = (bool)to_int(def);
    GtkWidget *val = small(""); gtk_label_set_width_chars(GTK_LABEL(val), 12);
    auto show = [s, val, fmt = o.fmt] { set_label(val, fmt ? fmt(gtk_range_get_value(GTK_RANGE(s))) : ""); };
    auto read = [s, g, k, show] { gtk_range_set_value(GTK_RANGE(s), conf.real(g, k)); show(); };
    bool first = true;
    follow(s, [this, g, k, read, first]() mutable { if (first || !waiting(g, k)) read(); first = false; });
    on(s, "value-changed", [this, s, g, k, show, whole] {
        show();
        double v = gtk_range_get_value(GTK_RANGE(s));
        put_soon(g, k, whole ? std::to_string(nearest(v)) : real_text(std::nearbyint(v * 1000) / 1000));
    });
    Kids parts;
    if (!o.left.empty()) parts.push_back(small(o.left));
    parts.push_back(s);
    if (!o.right.empty()) parts.push_back(small(o.right));
    if (o.fmt) parts.push_back(val);
    return { hbox(parts, { .spacing = 6 }), s };
}

/* ---- small things ---- */
GtkWidget *note(View text, int chars, double x, bool centred)
{
    return label(text, "aqua-small", { .x = x, .wrap = true, .max = chars, .justify = centred ? GTK_JUSTIFY_CENTER : -1 });
}
void combo_add(GtkWidget *c, const Str &id, const Str &text) { gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(c), id.c_str(), text.c_str()); }
GtkWidget *combo(const Rows &rows) { GtkWidget *c = gtk_combo_box_text_new(); for (auto &[v, t] : rows) combo_add(c, v, t); return c; }
void combo_clear(GtkWidget *c) { gtk_combo_box_text_remove_all(GTK_COMBO_BOX_TEXT(c)); }
Str combo_id(GtkWidget *c) { const char *id = gtk_combo_box_get_active_id(GTK_COMBO_BOX(c)); return id ? id : ""; }
bool set_id(GtkWidget *c, const Str &id) { return gtk_combo_box_set_active_id(GTK_COMBO_BOX(c), id.c_str()); }
bool active(GtkWidget *b) { return gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(b)); }
void set_active(GtkWidget *b, bool on) { gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(b), on); }
void sensitive(GtkWidget *w, bool on) { gtk_widget_set_sensitive(w, on); }
void while_ticked(GtkWidget *box, std::function<void(bool)> f) { f(active(box)); on(box, "toggled", [box, f] { f(active(box)); }); }
void size(GtkWidget *w, int width, int height) { gtk_widget_set_size_request(w, width, height); }

GtkWidget *tree(GtkListStore *model, bool headers)
{
    return mk(GTK_TYPE_TREE_VIEW, { { "model", model }, { "headers-visible", headers } });
}

GtkTreeViewColumn *column(GtkWidget *t, const char *title, int col, Props look, const char *attr, GtkCellRenderer *r)
{
    GtkTreeViewColumn *c = gtk_tree_view_column_new();
    gtk_tree_view_column_set_title(c, title);
    if (!r) r = gtk_cell_renderer_text_new();
    set(r, look);
    gtk_tree_view_column_pack_start(c, r, true);
    gtk_tree_view_column_add_attribute(c, r, attr, col);
    gtk_tree_view_append_column(GTK_TREE_VIEW(t), c);
    return c;
}

void toggle_column(GtkWidget *t, const char *title, int col, std::function<void(GtkTreeIter)> fn)
{
    GtkCellRenderer *r = gtk_cell_renderer_toggle_new();
    on(r, "toggled", [t, fn](GtkCellRenderer *, Str path) {
        GtkTreeIter i;
        if (gtk_tree_model_get_iter_from_string(gtk_tree_view_get_model(GTK_TREE_VIEW(t)), &i, path.c_str())) fn(i);
    });
    column(t, title, col, { { "xpad", 6 } }, "active", r);
}

bool selected(GtkWidget *t, GtkTreeIter *i) { return gtk_tree_selection_get_selected(gtk_tree_view_get_selection(GTK_TREE_VIEW(t)), nullptr, i); }
Str cell_text(GtkTreeModel *m, GtkTreeIter *i, int col) { char *s = nullptr; gtk_tree_model_get(m, i, col, &s, -1); return take(s); }
bool cell_flag(GtkTreeModel *m, GtkTreeIter *i, int col) { gboolean b = false; gtk_tree_model_get(m, i, col, &b, -1); return b; }
int count(GtkListStore *s) { return gtk_tree_model_iter_n_children(GTK_TREE_MODEL(s), nullptr); }
GtkWidget *framed(GtkWidget *child, int width, int height)
{
    GtkWidget *s = scrolled(child, { .h = GTK_POLICY_NEVER, .frame = true });
    size(s, width, height);
    return s;
}

Str host_name() { char b[256] = ""; gethostname(b, sizeof b - 1); return b; }
Str name_typed(const Str &t) { static const Re other("[^A-Za-z0-9-]+"); return strip(other.sub(t, "-"), "-"); }

/* Pick a program from a list. */
void choose_app(GtkWindow *parent, const Str &text, std::function<void(GAppInfo *)> done)
{
    Ref<GtkListStore> st = own(gtk_list_store_new(3, G_TYPE_ICON, G_TYPE_STRING, G_TYPE_APP_INFO));
    GtkWidget *find = mk(GTK_TYPE_SEARCH_ENTRY, { { "placeholder-text", "Find" } });
    Vec<appdb::Entry> apps = appdb::db().visible();
    std::stable_sort(apps.begin(), apps.end(), [](auto &a, auto &b) { return fold(appdb::name_of(a)) < fold(appdb::name_of(b)); });
    for (auto &a : apps) {
        GIcon *g = g_app_info_get_icon(a);
        auto other = own(g_themed_icon_new("application-x-executable"));
        gtk_list_store_insert_with_values(st, nullptr, -1, 0, g ? g : other.p, 1, appdb::name_of(a).c_str(), 2, a.p, -1);
    }
    auto flt = own(gtk_tree_model_filter_new(GTK_TREE_MODEL(st.p), nullptr));
    using Text = std::function<Str()>;
    auto *typed = new Text([find] { return fold(entry_text(find)); });
    gtk_tree_model_filter_set_visible_func(GTK_TREE_MODEL_FILTER(flt.p), [](GtkTreeModel *m, GtkTreeIter *i, gpointer d) -> gboolean { return has(fold(cell_text(m, i, 1)), (*(Text *)d)()); },
                                           typed, [](gpointer d) { delete (Text *)d; });
    GtkWidget *t = mk(GTK_TYPE_TREE_VIEW, { { "model", flt.p }, { "headers-visible", false }, { "enable-search", false } });
    GtkTreeViewColumn *c = gtk_tree_view_column_new();
    auto *p = (GtkCellRenderer *)make_(GTK_TYPE_CELL_RENDERER_PIXBUF, { { "stock-size", GTK_ICON_SIZE_LARGE_TOOLBAR }, { "xpad", 5 }, { "ypad", 1 } });
    gtk_tree_view_column_pack_start(c, p, false); gtk_tree_view_column_add_attribute(c, p, "gicon", 0);
    GtkCellRenderer *r = gtk_cell_renderer_text_new();
    gtk_tree_view_column_pack_start(c, r, true); gtk_tree_view_column_add_attribute(c, r, "text", 1);
    gtk_tree_view_append_column(GTK_TREE_VIEW(t), c);
    GtkWidget *s = framed(t, 340, 240);
    on(find, "search-changed", [flt] { gtk_tree_model_filter_refilter(GTK_TREE_MODEL_FILTER(flt.p)); });
    GtkWidget *d = alert(parent, text, "", { .buttons = { "Cancel", "Choose" }, .icon = "cheetah-preferences", .def = "", .extra = vbox({ find, s }, { .spacing = 8 }) }, [t, done](Str b) {
        GtkTreeIter i;
        GtkTreeModel *m;
        if (b != "Choose" || !gtk_tree_selection_get_selected(gtk_tree_view_get_selection(GTK_TREE_VIEW(t)), &m, &i)) return;
        GAppInfo *a = nullptr;
        gtk_tree_model_get(m, &i, 2, &a, -1);
        if (a) done(a);
        if (a) g_object_unref(a);
    });
    on(t, "row-activated", [d] { gtk_dialog_response(GTK_DIALOG(d), 2); });
    gtk_widget_grab_focus(find);
}
}
