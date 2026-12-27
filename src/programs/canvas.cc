/* The icon view: see finder.h.  As cheetah/finder/canvas.py. */
#include "finder.h"

#include <cmath>

namespace finder {
const GtkTargetEntry TARGETS[1] = { { (char *)"text/uri-list", 0, 0 } };
Drag DRAG;
static const int PAD = 12;

void drag_from(const void *view, const List &items)
{
    DRAG = {};
    DRAG.on = DRAG.made_up = true; DRAG.view = view; DRAG.items = items;
    for (auto &i : items) { DRAG.uris.insert(i->uri); DRAG.fs.push_back(i->fs()); if (i->real()) DRAG.made_up = false; }
}

GdkDragAction drop_action(GdkDragContext *ctx, const Str &dest_fs)
{
    guint a = gdk_drag_context_get_actions(ctx);
    if (__builtin_popcount(a & ACTIONS) == 1) return gdk_drag_context_get_suggested_action(ctx);
    if (DRAG.on && gtk_drag_get_source_widget(ctx)) {
        if (DRAG.made_up) return a & GDK_ACTION_LINK ? GDK_ACTION_LINK : GDK_ACTION_COPY;
        bool same = dest_fs.empty() || std::all_of(DRAG.fs.begin(), DRAG.fs.end(), [&](auto &f) { return f.empty() || f == dest_fs; });
        return same && a & GDK_ACTION_MOVE ? GDK_ACTION_MOVE : GDK_ACTION_COPY;
    }
    return a & GDK_ACTION_COPY ? GDK_ACTION_COPY : gdk_drag_context_get_suggested_action(ctx);
}

Surface drag_picture(Vec<Spot> spots, int scale)
{
    if (spots.size() > 60) spots.resize(60);
    double x0 = 1e9, y0 = 1e9, x1 = -1e9, y1 = -1e9;
    for (auto &s : spots) { x0 = std::min(x0, s.x); y0 = std::min(y0, s.y); x1 = std::max(x1, s.x); y1 = std::max(y1, s.y); }
    x0 = std::max(x0 - 60, -500.); y0 = std::max(y0 - 4, -400.); x1 = std::min(x1 + 180, 500.); y1 = std::min(y1 + 180, 400.);
    Surface s(cairo_image_surface_create(CAIRO_FORMAT_ARGB32, (int)((x1 - x0) * scale), (int)((y1 - y0) * scale)));
    cairo_surface_set_device_scale(s, scale, scale);
    {
        Paint cr(s);
        for (auto &a : spots) {
            cairo_set_source_surface(cr, a.im, a.x - x0, a.y - y0); cairo_paint_with_alpha(cr, .6);
            if (a.text) { cairo_set_source_rgba(cr, 0, 0, 0, .75); cairo_move_to(cr, a.tx - x0, a.ty - y0); pango_cairo_show_layout(cr, a.text); }
        }
    }
    cairo_surface_set_device_offset(s, x0 * scale, y0 * scale);
    return s;
}

Strs dropped_uris(GtkSelectionData *data)
{
    Strs out;
    char **v = gtk_selection_data_get_uris(data);
    for (char **u = v; u && *u; u++) out.push_back(*u);
    g_strfreev(v);
    return out;
}

void give_uris(GtkSelectionData *data)
{
    Vec<char *> v;
    for (auto &i : DRAG.items) if (!i->uri.starts_with("volume:")) v.push_back(i->uri.data());
    v.push_back(nullptr);
    gtk_selection_data_set_uris(data, v.data());
}

std::optional<GdkAtom> take_drop(GtkWidget *w, GdkDragContext *ctx, guint t)
{
    GdkAtom a = gtk_drag_dest_find_target(w, ctx, nullptr);
    if (a == GDK_NONE) return {};
    gtk_drag_get_data(w, ctx, a, t);
    return a;
}

/* The desktop's grid. The answer has the free cell nearest to each, in the same terms. What is in a cell already stays in it, whatever else would like to be there. */
Ordered<Cell> on_grid(const Ordered<Cell> &wanted, int cols, int rows, int cw, int ch, int top)
{
    std::set<Cell> cells;
    for (int c = 0; c < cols; c++) for (int r = 0; r < rows; r++) cells.insert({ (c + 1) * cw, top + r * ch });
    Ordered<Cell> out;
    for (auto &[k, want] : wanted.row) if (cells.erase(want)) out.set(k, want);
    for (auto &[k, want] : wanted.row) if (!out.has(k)) {
        Cell best = want;
        int64_t near = INT64_MAX;
        for (auto &c : cells) if (int64_t x = want.first - c.first, y = want.second - c.second, d = x * x + y * y; d < near) { near = d; best = c; }
        out.set(k, best); cells.erase(best);
    }
    return out;
}

/* ---- the widget: a drawing area that scrolls by itself */
struct CanvasWidget { GtkDrawingArea parent; GtkAdjustment *h, *v; guint hp, vp; IconView *owner; };
struct CanvasClass { GtkDrawingAreaClass parent; };
static void canvas_get(GObject *o, guint id, GValue *v, GParamSpec *) { auto *c = (CanvasWidget *)o; if (id == 1) g_value_set_object(v, c->h); else if (id == 2) g_value_set_object(v, c->v); else g_value_set_enum(v, id == 3 ? c->hp : c->vp); }
static void canvas_set(GObject *o, guint id, const GValue *v, GParamSpec *)
{
    auto *c = (CanvasWidget *)o;
    if (id == 1) g_set_object(&c->h, (GtkAdjustment *)g_value_get_object(v));
    else if (id == 2) { if (g_set_object(&c->v, (GtkAdjustment *)g_value_get_object(v)) && c->v && c->owner) c->owner->adjusted(c->v); }
    else (id == 3 ? c->hp : c->vp) = g_value_get_enum(v);
}
static void canvas_dispose(GObject *o)
{
    auto *c = (CanvasWidget *)o;
    g_clear_object(&c->h); g_clear_object(&c->v); c->owner = nullptr;
    G_OBJECT_CLASS(g_type_class_peek_parent(G_OBJECT_GET_CLASS(o)))->dispose(o);
}
static GType canvas_type()
{
    static GType t = [] {
        GTypeInfo info{};
        info.class_size = sizeof(CanvasClass); info.instance_size = sizeof(CanvasWidget);
        info.class_init = [](gpointer k, gpointer) {
            auto *o = G_OBJECT_CLASS(k);
            o->get_property = canvas_get; o->set_property = canvas_set; o->dispose = canvas_dispose;
            g_object_class_override_property(o, 1, "hadjustment"); g_object_class_override_property(o, 2, "vadjustment");
            g_object_class_override_property(o, 3, "hscroll-policy"); g_object_class_override_property(o, 4, "vscroll-policy");
            GTK_WIDGET_CLASS(k)->get_preferred_width = [](GtkWidget *, int *a, int *b) { *a = 60; *b = 300; };
            GTK_WIDGET_CLASS(k)->get_preferred_height = [](GtkWidget *, int *a, int *b) { *a = 60; *b = 200; };
        };
        GType x = g_type_register_static(GTK_TYPE_DRAWING_AREA, "CheetahFinderCanvas", &info, (GTypeFlags)0);
        GInterfaceInfo scroll{};
        g_type_add_interface_static(x, GTK_TYPE_SCROLLABLE, &scroll);
        return x;
    }();
    return t;
}

IconView::IconView(Finding *h, bool f) : View(h), free(f)
{
    canvas = mk(canvas_type(), { { "can-focus", true } });
    ((CanvasWidget *)canvas)->owner = this;
    again = [me = Keep<IconView>(this)] { if (!me->gone) me->redraw(); };
    gtk_widget_add_events(canvas, GDK_BUTTON_PRESS_MASK | GDK_BUTTON_RELEASE_MASK | GDK_POINTER_MOTION_MASK | GDK_KEY_PRESS_MASK | GDK_FOCUS_CHANGE_MASK | GDK_SCROLL_MASK | GDK_SMOOTH_SCROLL_MASK);
    on(canvas, "draw", [this](GtkWidget *, cairo_t *cr) { draw(cr); });
    on(canvas, "button-press-event", [this](GtkWidget *, GdkEventButton *e) { return press(e); });
    on(canvas, "button-release-event", [this](GtkWidget *, GdkEventButton *e) { return release(e); });
    on(canvas, "motion-notify-event", [this](GtkWidget *, GdkEventMotion *e) { return motion(e); });
    on(canvas, "key-press-event", [this](GtkWidget *, GdkEventKey *e) { return key(e); });
    on(canvas, "size-allocate", [this] { relayout(); });
    on(canvas, "drag-begin", [this](GtkWidget *, GdkDragContext *c) { drag_begin(c); });
    on(canvas, "drag-data-get", [](GtkWidget *, GdkDragContext *, GtkSelectionData *d) { give_uris(d); });
    on(canvas, "drag-end", [this] { DRAG = {}; over.reset(); redraw(); });
    on(canvas, "drag-motion", [this](GtkWidget *, GdkDragContext *c, int x, int y, guint t) { return drag_motion(c, x, y, t); });
    on(canvas, "drag-leave", [this] { if (over) { over.reset(); redraw(); } });
    on(canvas, "drag-drop", [this](GtkWidget *, GdkDragContext *c, int, int, guint t) { return take_drop(canvas, c, t).has_value(); });
    on(canvas, "drag-data-received", [this](GtkWidget *, GdkDragContext *c, int x, int y, GtkSelectionData *d, guint, guint t) { received(c, x, y, d, t); });
    for (auto *s : { "focus-in-event", "focus-out-event" }) on(canvas, s, [this] { redraw(); });
    on(canvas, "style-updated", [this] { forget_text(); });
    gtk_drag_dest_set(canvas, (GtkDestDefaults)0, TARGETS, 1, ACTIONS);

    w = gtk_overlay_new();
    on(w, "destroy", [this] { gone = true; close(); });
    gtk_container_add(GTK_CONTAINER(w), free ? canvas : scrolled(canvas, { .h = GTK_POLICY_NEVER, .v = GTK_POLICY_ALWAYS, .corner = true }));
    entry = mk(GTK_TYPE_ENTRY, { { "no-show-all", true }, { "has-frame", true }, { "xalign", .5 } });
    style(entry, "rename");
    on(entry, "activate", [this] { finish_edit(); });
    on(entry, "focus-out-event", [this] { finish_edit(); });
    on(entry, "key-press-event", [this](GtkWidget *, GdkEventKey *e) { if (e->keyval != GDK_KEY_Escape) return false; finish_edit(true); return true; });
    gtk_overlay_add_overlay(GTK_OVERLAY(w), entry);
    on(w, "get-child-position", [this](GtkWidget *, GtkWidget *child, GdkRectangle *r) { return child == entry && where(r); });
}

void IconView::close() { stop(slow); stop(roll); again = nullptr; pressed.reset(); }
GtkAdjustment *IconView::vadj() const { return ((CanvasWidget *)canvas)->v; }
double IconView::top() const { return !free && vadj() ? gtk_adjustment_get_value(vadj()) : 0; }
void IconView::adjusted(GtkAdjustment *v) { on(v, "value-changed", [me = Keep<IconView>(this)] { if (!me->gone) me->redraw(); }); relayout(); }

/* --- content */
void IconView::set_items(const List &l)
{
    int s = host->icon_size();
    if (s != size) forget_text();
    size = s;
    items = l;
    index.clear();
    for (size_t n = 0; n < items.size(); n++) index[items[n]->uri] = (int)n;
    if (std::erase_if(sel, [&](auto &u) { return !index.count(u); })) host->selection_changed();
    if (!index.count(cursor)) cursor.clear();
    relayout();
}

void IconView::forget_text()
{
    for (auto &i : items) { auto &c = *i->cache; c.text = nullptr; c.text_key.clear(); c.surf = {}; c.surf_key = { -1, -1, -1 }; }
    redraw();
}

void IconView::relayout()
{
    int width = gtk_widget_get_allocated_width(canvas), height = gtk_widget_get_allocated_height(canvas);
    cw = std::max(100, size + 50); ch = size + 46;
    stood.clear(); moved.clear();
    for (auto &[u, p] : pos.row) stood.insert(u);
    pos.clear();
    if (free) { place_free(); redraw(); return; }
    cols = std::max(1, (int)std::floor((double)(width - PAD) / cw));
    for (size_t n = 0; n < items.size(); n++) pos.set(items[n]->uri, { PAD / 2. + (double)(n % cols) * cw, PAD / 2. + (double)(n / cols) * ch });
    int rows = ((int)items.size() + cols - 1) / cols;
    high = std::max(height, rows * ch + PAD);
    if (auto *v = vadj()) gtk_adjustment_configure(v, std::min(gtk_adjustment_get_value(v), (double)std::max(0, high - height)), 0, high, 30, height * .9, height);
    if (auto *hh = ((CanvasWidget *)canvas)->h) gtk_adjustment_configure(hh, 0, 0, width, 10, width, width);
    redraw();
}

static int whole_div(int a, int b) { return (int)std::floor((double)a / b); }

void IconView::place_free()
{
    auto [ax, ay, aw, ah] = area;
    Vec<Point> taken;
    int rows = std::max(1, whole_div(ah - 8, ch)), across = std::max(1, whole_div(aw, cw));
    Ordered<Cell> at;
    for (auto &i : items) if (Cell *c = fixed.get(i->uri)) at.set(i->uri, *c);
    if (grid) at = on_grid(at, across, rows, cw, ch);
    /* A remembered spot that another icon has taken meanwhile, as happens to a disk that was away, is not used: the
     * two would lie on each other and one could not be seen.  Those already on the desktop stay where they are. */
    Vec<Cell> used;
    for (bool there : { true, false }) for (auto &i : items) if (Cell *c = at.get(i->uri); c && (bool)stood.count(i->uri) == there) {
        if (std::any_of(used.begin(), used.end(), [&](auto &u) { return std::abs(c->first - u.first) < cw * .4 && std::abs(c->second - u.second) < ch * .4; })) { moved.insert(i->uri); continue; }
        Point p{ std::min((double)std::max(ax, ax + aw - c->first), ax + aw - cw * .6), std::min((double)std::max(ay, ay + c->second), ay + ah - ch * .6) };
        pos.set(i->uri, p); taken.push_back(p); used.push_back(*c);
    }
    int slot = 0;                                           // each is looked at only once
    for (auto &i : items) {
        if (pos.has(i->uri)) continue;
        bool found = false;
        while (!found && slot < across * rows) {
            double x = ax + aw - (slot / rows + 1) * cw, y = ay + 8 + (slot % rows) * ch;
            slot++;
            found = std::all_of(taken.begin(), taken.end(), [&](auto &t) { return std::abs(x - t.x) >= cw * .7 || std::abs(y - t.y) >= ch * .7; });
            if (found) pos.set(i->uri, { x, y });
        }
        if (!found) pos.set(i->uri, { (double)(ax + aw - cw), ay + 8. });
    }
}

std::pair<size_t, size_t> IconView::visible() const
{
    size_t n = items.size();
    if (free) return { 0, n };
    double t = top(), h = gtk_widget_get_allocated_height(canvas);
    int a = std::max(0, (int)std::floor((t - PAD) / ch)), b = (int)std::floor((t + h) / ch) + 1;
    return { std::min(n, (size_t)a * cols), std::min(n, (size_t)b * cols) };
}

/* --- drawing */
PangoLayout *IconView::text(Thing *i)
{
    bool whole = sel.count(i->uri) && i->uri == cursor;
    Str k = i->name + "\n" + std::to_string(cw) + (whole ? "+" : "");
    auto &c = *i->cache;
    if (c.text && c.text_key == k) return c.text;
    auto l = own(gtk_widget_create_pango_layout(canvas, i->name.c_str()));
    pango_layout_set_width(l, (cw - 8) * PANGO_SCALE); pango_layout_set_alignment(l, PANGO_ALIGN_CENTER); pango_layout_set_wrap(l, PANGO_WRAP_WORD_CHAR);
    pango_layout_set_ellipsize(l, PANGO_ELLIPSIZE_END); pango_layout_set_height(l, whole ? -6 : -2);
    c.text = l; c.text_key = k;
    return c.text;
}

std::pair<Box, Box> IconView::rects(Thing *i)               // of the icon and the label, in widget coordinates
{
    Point p = *pos.get(i->uri);
    p.y -= top();
    PangoRectangle r;
    pango_layout_get_pixel_extents(text(i), nullptr, &r);
    return { { p.x + (cw - size) / 2., p.y + 3, (double)size, (double)size }, { p.x + 4 + r.x - 4, p.y + size + 6, r.width + 8., r.height + 2. } };
}

void IconView::draw(cairo_t *cr)
{
    int width = gtk_widget_get_allocated_width(canvas), height = gtk_widget_get_allocated_height(canvas), scale = gtk_widget_get_scale_factor(canvas);
    host->paint_background(cr, width, height);
    GdkRectangle clip;
    bool some = gdk_cairo_get_clip_rectangle(cr, &clip), lit = gtk_widget_has_focus(canvas) || item;
    auto [a, b] = visible();
    for (size_t n = a; n < b; n++) {
        Thing *i = items[n];
        if (!pos.has(i->uri)) continue;
        auto [ic, l] = rects(i);
        if (some && (ic.y > clip.y + clip.height || l.y + l.h < clip.y || (l.x + l.w < clip.x && ic.x + ic.w < clip.x) || std::min(l.x, ic.x) > clip.x + clip.width)) continue;
        bool aimed = over && i->uri == *over, chosen = sel.count(i->uri) || aimed;
        Surface im = images::item_surface(i, size, scale, again);
        bool ghost = i->hidden || (i->volume && !i->mount) || host->cut_uris().count(i->uri);
        cairo_save(cr);
        if (ghost) cairo_push_group(cr);
        cairo_set_source_surface(cr, im, ic.x, ic.y); cairo_paint(cr);
        if (chosen) { cairo_set_source_rgba(cr, 0, 0, .05, .38); cairo_mask_surface(cr, im, ic.x, ic.y); }
        if (ghost) { cairo_pop_group_to_source(cr); cairo_paint_with_alpha(cr, .5); }
        cairo_restore(cr);
        if (item.p == i) continue;
        PangoLayout *lay = text(i);
        double tx = pos.get(i->uri)->x + 4, ty = l.y + 1;
        if (chosen) {
            rounded(cr, l.x, l.y, l.w, l.h, std::min(8., l.h / 2));
            rgb(cr, lit || aimed ? accent_rgb() : RGB{ .55, .57, .62 }); cairo_fill(cr);
            cairo_set_source_rgb(cr, 1, 1, 1);
        } else if (free) {
            cairo_set_source_rgba(cr, 0, 0, 0, .28);
            for (auto [dx, dy] : { std::pair(0, 1), { 1, 1 }, { -1, 1 }, { 0, 2 }, { 1, 2 } }) { cairo_move_to(cr, tx + dx, ty + dy); pango_cairo_show_layout(cr, lay); }
            cairo_set_source_rgba(cr, 0, 0, 0, .55); cairo_move_to(cr, tx, ty + 1); pango_cairo_show_layout(cr, lay);
            cairo_set_source_rgb(cr, 1, 1, 1);
        } else rgb(cr, ink());
        cairo_move_to(cr, tx, ty); pango_cairo_show_layout(cr, lay);
    }
    if (band) {
        auto [x0, y0, x1, y1] = *band;
        cairo_rectangle(cr, std::min(x0, x1) + .5, std::min(y0, y1) - top() + .5, std::abs(x1 - x0), std::abs(y1 - y0)); cairo_set_source_rgba(cr, .5, .5, .55, .28); cairo_fill_preserve(cr);
        if (free) cairo_set_source_rgba(cr, .95, .95, 1, .9); else cairo_set_source_rgba(cr, .45, .45, .5, .9);
        cairo_set_line_width(cr, 1); cairo_stroke(cr);
    }
    if (over && over->empty()) {
        rgba(cr, accent_rgb(), .8); cairo_set_line_width(cr, 3);
        cairo_rectangle(cr, 1.5, 1.5, width - 3, height - 3); cairo_stroke(cr);
    }
}

One IconView::item_at(double x, double y)
{
    auto [a, b] = visible();
    for (size_t n = b; n-- > a;) if (pos.has(items[n]->uri)) if (auto [ic, l] = rects(items[n]); ic.in(x, y) || l.in(x, y)) return items[n];
    return {};
}

/* --- selection */
List IconView::selected() { List out; for (auto &i : items) if (sel.count(i->uri)) out.push_back(i); return out; }

void IconView::choose(const Strs &uris, const Str &c, bool scroll)
{
    sel.clear();
    Str first;
    for (auto &u : uris) if (index.count(u)) { if (first.empty()) first = u; sel.insert(u); }
    cursor = !c.empty() ? c : first;
    if (!cursor.empty() && scroll) show_item(cursor);
    redraw(); host->selection_changed();
}

void IconView::select_all() { sel.clear(); for (auto &i : items) sel.insert(i->uri); redraw(); host->selection_changed(); }

void IconView::show_item(const Str &uri)
{
    Point *p = pos.get(uri);
    if (!free && vadj() && p) gtk_adjustment_clamp_page(vadj(), p->y - 4, p->y + ch);
}

/* --- mouse */
static std::shared_ptr<GdkEvent> copied(void *e) { return { gdk_event_copy((GdkEvent *)e), gdk_event_free }; }

bool IconView::press(GdkEventButton *e)
{
    Keep<IconView> me(this);
    gtk_widget_grab_focus(canvas);
    finish_edit();
    stop(slow);
    One it = item_at(e->x, e->y);
    bool ctrl = e->state & GDK_CONTROL_MASK, shift = e->state & GDK_SHIFT_MASK;
    if (e->type == GDK_2BUTTON_PRESS && e->button == 1) {
        pressed.reset();
        if (it) { List l = selected(); host->open_items(l.empty() ? List{ it } : l); }
        return true;
    }
    if (e->type != GDK_BUTTON_PRESS) return true;
    if (e->button == 3 || (e->button == 1 && ctrl && conf.flag("mouse", "ctrl_click"))) {
        if (it && !sel.count(it->uri)) choose({ it->uri }, it->uri, false);
        else if (!it && !sel.empty()) choose({});
        host->popup(selected(), e);
        return true;
    }
    if (e->button == 2) {
        if (it) { choose({ it->uri }, it->uri, false); host->open_items({ it }, true); }
        return true;
    }
    if (e->button == 8 || e->button == 9) { host->navigate(e->button == 8); return true; }
    if (e->button != 1) return false;
    pressed = Press{ it, e->x, e->y + top(), copied(e), it && sel == std::set<Str>{ it->uri }, false, ctrl || shift ? sel : std::set<Str>() };
    if (it) {
        if (ctrl) { if (!sel.erase(it->uri)) sel.insert(it->uri); cursor = it->uri; }
        else if (shift && index.count(cursor)) {
            auto [a, b] = std::minmax({ index[cursor], index[it->uri] });
            for (int n = a; n <= b; n++) sel.insert(items[n]->uri);
        } else if (sel.count(it->uri)) { pressed->wait = true; cursor = it->uri; }
        else { sel = { it->uri }; cursor = it->uri; }
    } else if (!ctrl && !shift) sel.clear();
    redraw(); host->selection_changed();
    return true;
}

bool IconView::motion(GdkEventMotion *e)
{
    if (!pressed || !(e->state & GDK_BUTTON1_MASK)) return false;
    if (!band && !gtk_drag_check_threshold(canvas, (int)pressed->x, (int)pressed->y, (int)e->x, (int)(e->y + top()))) return true;
    if (pressed->it) {
        Press p = *pressed;
        sel.insert(p.it->uri);
        pressed.reset();
        grab = { p.x, p.y - top() };
        GtkTargetList *l = gtk_target_list_new(TARGETS, 1);
        gtk_drag_begin_with_coordinates(canvas, l, ACTIONS, 1, p.ev.get(), (int)p.x, (int)(p.y - top()));
        gtk_target_list_unref(l);
        return true;
    }
    band = { pressed->x, pressed->y, e->x, e->y + top() };
    band_select();
    edge = e->y < 0 ? -1 : e->y > gtk_widget_get_allocated_height(canvas) ? 1 : 0;
    if (edge && !free && !roll) roll = after(40, [this] { return auto_scroll(); });
    return true;
}

void IconView::band_select()
{
    auto [bx0, by0, bx1, by1] = *band;
    double t = top(), x0 = std::min(bx0, bx1), x1 = std::max(bx0, bx1), y0 = std::min(by0, by1) - t, y1 = std::max(by0, by1) - t;
    size_t n = items.size(), a = 0, b = n;
    if (!free) { a = std::min(n, (size_t)std::max(0, (int)std::floor((y0 + t - PAD) / ch)) * cols); b = std::min(n, (size_t)std::max(0, (int)std::floor((y1 + t) / ch) + 1) * cols); }
    std::set<Str> fresh = pressed ? pressed->base : std::set<Str>();
    for (; a < b; a++) {
        auto [ic, l] = rects(items[a]);
        for (auto &r : { ic, l }) if (r.x < x1 && r.x + r.w > x0 && r.y < y1 && r.y + r.h > y0) { if (!fresh.erase(items[a]->uri)) fresh.insert(items[a]->uri); break; }
    }
    if (fresh != sel) { sel = fresh; host->selection_changed(); }
    redraw();
}

bool IconView::auto_scroll()
{
    if (!band || !edge) { roll = 0; return false; }
    auto *v = vadj();
    gtk_adjustment_set_value(v, std::min(std::max(0., gtk_adjustment_get_value(v) + edge * 24), gtk_adjustment_get_upper(v) - gtk_adjustment_get_page_size(v)));
    (*band)[3] += edge * 24;
    band_select();
    return true;
}

bool IconView::release(GdkEventButton *e)
{
    Keep<IconView> me(this);
    auto p = std::exchange(pressed, {});
    if (band) { band.reset(); edge = 0; redraw(); return true; }
    if (!p || e->button != 1 || !p->it) return false;
    One it = p->it;
    if (p->wait) {
        if (sel != std::set<Str>{ it->uri }) { sel = { it->uri }; host->selection_changed(); }
        else if (p->was && it->renamable() && !conf.flag("desktop", "single_click") && pos.has(it->uri)) {
            if (rects(it).second.in(e->x, e->y)) slow = after(std::max(450, conf.whole("mouse", "double_click") + 60), [this, it] { slow = 0; start_edit(it); });
        }
        redraw();
    }
    if (conf.flag("desktop", "single_click") && !(e->state & (GDK_CONTROL_MASK | GDK_SHIFT_MASK))) host->open_items({ it });
    return true;
}

/* --- keyboard */
bool IconView::key(GdkEventKey *e)
{
    Keep<IconView> me(this);
    Str k = gdk_keyval_name(e->keyval) ? gdk_keyval_name(e->keyval) : "";
    bool mod = e->state & COMMAND, shift = e->state & GDK_SHIFT_MASK;
    if ((k == "Return" || k == "KP_Enter") && !mod && !sel.empty()) { host->open_items(selected()); return true; }
    if (k == "F2" && sel.size() == 1) { List l = selected(); if (!l.empty()) start_edit(l[0]); return true; }
    if (k == "Escape") { choose({}); return true; }
    if (k == "Menu" || (k == "F10" && shift)) { host->popup(selected(), nullptr); return true; }
    Str a = swap_all(k, "KP_", "");
    if (!mod && ::has(Strs{ "Left", "Right", "Up", "Down", "Home", "End", "Page_Up", "Page_Down" }, a)) { arrow(a, shift); return true; }
    gunichar c = gdk_keyval_to_unicode(e->keyval);
    if (mod || c < 32 || c == 127 || (c == 32 && typed.empty())) return false;
    double t = monotonic();
    typed = (t - typed_at < 1 ? typed : Str()) + fold(utf8(c)); typed_at = t;
    for (auto &i : items) if (fold(i->name).starts_with(typed)) { choose({ i->uri }, i->uri); break; }
    return true;
}

void IconView::arrow(const Str &k, bool extend)
{
    if (items.empty()) return;
    Point *at = pos.get(cursor);
    if (!at) { choose({ items[0]->uri }); return; }
    Str fresh = cursor;
    if (k == "Home" || k == "End") fresh = (k == "Home" ? items.front() : items.back())->uri;
    else if (!free) {
        int n = index[cursor], count = (int)items.size(), page = std::max(1, gtk_widget_get_allocated_height(canvas) / ch) * cols;
        int m = n + (k == "Left" ? -1 : k == "Right" ? 1 : k == "Up" ? -cols : k == "Down" ? cols : k == "Page_Up" ? -page : page);
        if (k == "Down" && m >= count && n / cols < (count - 1) / cols) m = count - 1;
        if (k.starts_with("Page")) m = std::min(std::max(0, m), count - 1);
        if (0 <= m && m < count) fresh = items[m]->uri;
    } else {
        int dx = k == "Left" ? -1 : k == "Right" ? 1 : 0, dy = k == "Up" ? -1 : k == "Down" ? 1 : 0;
        std::optional<double> best;
        for (auto &[u, p] : pos.row) {
            double along = (p.x - at->x) * dx + (p.y - at->y) * dy, off = std::abs((p.x - at->x) * dy) + std::abs((p.y - at->y) * dx);
            if (along > 4 && off <= along * 2 && (!best || along + 2 * off < *best)) { best = along + 2 * off; fresh = u; }
        }
    }
    Strs all;
    if (extend) all.assign(sel.begin(), sel.end());
    all.push_back(fresh);
    choose(all, fresh);
}

/* --- dragging out */
void IconView::drag_begin(GdkDragContext *ctx)
{
    List l = selected();
    int scale = gtk_widget_get_scale_factor(canvas);
    Vec<Spot> spots;
    drag_from(this, l);
    for (auto &i : l) {
        auto [ic, t] = rects(i);
        Point p = *pos.get(i->uri);
        spots.push_back({ images::item_surface(i, size, scale, again), Ref<PangoLayout>(text(i)), ic.x - grab.x, ic.y - grab.y, p.x + 4 - grab.x, t.y + 1 - grab.y });
        DRAG.offsets.push_back({ i->uri, { p.x - grab.x, p.y - top() - grab.y } });
    }
    if (!spots.empty()) gtk_drag_set_icon_surface(ctx, drag_picture(spots, scale));
}

/* --- dropping in */
One IconView::target(double x, double y) { One i = item_at(x, y); return i && (i->is_dir || i->app) && !DRAG.uris.count(i->uri) ? i : One(); }

bool IconView::drag_motion(GdkDragContext *ctx, int x, int y, guint t)
{
    One it = target(x, y);
    bool inside = DRAG.view == this;
    GdkDragAction a;
    if (it) a = it->app ? GDK_ACTION_COPY : drop_action(ctx, it->fs());
    else if (inside && !free) a = __builtin_popcount(gdk_drag_context_get_actions(ctx)) != 1 ? (GdkDragAction)0 : drop_action(ctx, "");
    else if (!host->accepts_drops()) a = (GdkDragAction)0;
    else a = drop_action(ctx, host->fs());
    std::optional<Str> aim;
    if (it) aim = it->uri; else if (a && !inside && !free) aim = "";
    if (aim != over) { over = aim; redraw(); }
    gdk_drag_status(ctx, a, t);
    if (auto *v = vadj(); !free && v) {                     // scroll when held near the edge
        int h = gtk_widget_get_allocated_height(canvas);
        if (y < 24) gtk_adjustment_set_value(v, gtk_adjustment_get_value(v) - 12);
        else if (y > h - 24) gtk_adjustment_set_value(v, std::min(gtk_adjustment_get_value(v) + 12, gtk_adjustment_get_upper(v) - gtk_adjustment_get_page_size(v)));
    }
    return true;
}

void IconView::received(GdkDragContext *ctx, int x, int y, GtkSelectionData *data, guint t)
{
    Keep<IconView> me(this);
    Strs uris = dropped_uris(data);
    One it = target(x, y);
    GdkDragAction a = gdk_drag_context_get_selected_action(ctx);
    if (!a) a = drop_action(ctx, it ? it->fs() : host->fs());
    bool moving_here = free && !it && DRAG.view == this && a != GDK_ACTION_COPY;
    auto offsets = DRAG.offsets;
    gtk_drag_finish(ctx, !uris.empty() || moving_here, false, t);
    if (moving_here) {
        for (auto &[u, d] : offsets) put(u, x + d.x, y + d.y);
        relayout(); settle(); host->positions_changed();
        return;
    }
    if (uris.empty()) return;
    Point at{ (double)x, (double)y };
    if (it && it->app) host->open_with(it->app, uris);
    else host->land(uris, it, a, &at);
}

/* --- desktop positions */
void IconView::settle(const std::set<Str> *uris)
{
    if (!grid) return;
    for (auto &[u, p] : pos.row) if (!uris || uris->count(u)) fixed.set(u, { (int)nearest(area[0] + area[2] - p.x), (int)nearest(p.y - area[1]) });
}

void IconView::put(const Str &uri, double x, double y)
{
    auto [ax, ay, aw, ah] = area;
    x = std::min(std::max(x, ax - cw * .3), ax + aw - cw * .7); y = std::min(std::max(y, (double)ay), ay + ah - ch * .7);
    fixed.set(uri, { (int)nearest(ax + aw - x), (int)nearest(y - ay) });
    if (Point *p = pos.get(uri)) *p = { x, y };
}

/* --- renaming in place */
bool IconView::where(GdkRectangle *r)
{
    if (!item || !pos.has(item->uri)) return false;
    Box l = rects(item).second;
    int width = std::max(cw + 20, std::min(260, (int)l.w + 40)), h;
    gtk_widget_get_preferred_height(entry, nullptr, &h);
    double cx = pos.get(item->uri)->x + cw / 2.;
    *r = { (int)std::max(0., cx - width / 2.), (int)(l.y - 2), width, h };
    return true;
}

void IconView::start_edit(Thing *i)
{
    if (!i->renamable()) { gtk_widget_error_bell(gtk_widget_get_toplevel(w)); return; }
    show_item(i->uri);
    item = i;
    Str raw = i->app ? i->name : i->edit_name();
    gtk_entry_set_text(GTK_ENTRY(entry), raw.c_str());
    gtk_widget_show(entry); gtk_widget_queue_resize(w); redraw();
    gtk_widget_grab_focus(entry);
    gtk_editable_select_region(GTK_EDITABLE(entry), 0, (int)length(ops::split_ext(raw, i->is_dir).first));
}

void IconView::finish_edit(bool cancel)
{
    One it = std::exchange(item, {});
    if (!it || gone) return;
    Keep<IconView> me(this);
    Str text = strip(entry_text(entry));
    gtk_widget_hide(entry); gtk_widget_grab_focus(canvas); redraw();
    if (!cancel && !text.empty() && text != it->name) host->rename_item(it, text);
}
}
