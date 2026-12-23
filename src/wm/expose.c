/* Exposé: every window at once, shrunk to fit side by side. Pick one with the
 * pointer or the arrow keys. The windows themselves stay where they are; only
 * the compositor paints them elsewhere (paint_expose in comp.c). */
#include "wm.h"
#include <X11/keysym.h>
#include <X11/XKBlib.h>
#include <math.h>
#include <pango/pangocairo.h>
#include <stdlib.h>
#include <string.h>

#define GAP 28
#define DURATION 230000.0       /* microseconds */

typedef struct {
    Client *c;                  /* the window; its dialogs and sheets go along with it */
    Monitor *m;
    Rect from, to;
    double k;
} Item;

static Item *items;
static int count, hot = -1;
static bool active, showing, closing, one_app;
static gint64 start;
static Pixmap plate_pix;
static Picture plate;
static int plate_w, plate_h, plate_of = -1;

bool expose_active(void) { return active; }
bool expose_showing(void) { return showing; }

/* 0 = windows in their places, 1 = spread out */
double expose_progress(gint64 now)
{
    double t = wm.cfg.animations ? CLAMP((now - start) / DURATION, 0, 1) : 1;
    t = t * t * (3 - 2 * t);
    return closing ? 1 - t : t;
}

bool expose_moving(gint64 now) { return wm.cfg.animations && now - start < DURATION; }

/* The window that carries c along: itself, or the one it is a dialog of. */
static Client *carrier(Client *c)
{
    for (int i = 0; c->parent && c->parent->type != T_DESKTOP && client_visible(c->parent) && i < 32; i++) c = c->parent;
    return c;
}

static bool shown(Client *c)
{
    return c->mapped && client_visible(c) && c->type != T_DOCK && c->type != T_DESKTOP && c->type != T_SPLASH && c->type != T_NOTIFICATION;
}

static int item_of(Client *c)
{
    if (!c || !shown(c)) return -1;
    c = carrier(c);
    for (int i = 0; i < count; i++) if (items[i].c == c) return i;
    return -1;
}

static Rect joined(Rect a, Rect b)
{
    int x1 = MAX(a.x + a.w, b.x + b.w), y1 = MAX(a.y + a.h, b.y + b.h), x = MIN(a.x, b.x), y = MIN(a.y, b.y);
    return (Rect){ x, y, x1 - x, y1 - y };
}

/* Where something at r belongs for this window at progress t. False if it takes no part. */
bool expose_place(Client *c, Rect r, double t, Rect *out)
{
    int i = item_of(c);
    if (i < 0) return false;
    Item *it = &items[i];
    double k = 1 + (it->k - 1) * t, x = it->from.x + (it->to.x - it->from.x) * t, y = it->from.y + (it->to.y - it->from.y) * t;
    double x0 = x + (r.x - it->from.x) * k, y0 = y + (r.y - it->from.y) * k;
    out->x = (int)lround(x0);
    out->y = (int)lround(y0);
    out->w = MAX(1, (int)lround(x0 + r.w * k) - out->x);
    out->h = MAX(1, (int)lround(y0 + r.h * k) - out->y);
    return true;
}

/* ---- the layout: rows of windows, all to one scale ---------------------------- */

static int by_y(const void *a, const void *b)
{
    const Item *p = *(Item *const *)a, *q = *(Item *const *)b;
    return (2 * p->from.y + p->from.h) - (2 * q->from.y + q->from.h);
}

static int by_x(const void *a, const void *b)
{
    const Item *p = *(Item *const *)a, *q = *(Item *const *)b;
    return (2 * p->from.x + p->from.w) - (2 * q->from.x + q->from.w);
}

/* Which of the rows the i-th window (from the top) goes in, for rows of about equal width. */
static void split(Item **v, int n, int rows, int *row)
{
    double total = 0, at = 0;
    for (int i = 0; i < n; i++) total += v[i]->from.w + GAP;
    for (int i = 0; i < n; i++) {
        row[i] = MIN(rows - 1, (int)((at + (v[i]->from.w + GAP) / 2.0) / total * rows));
        at += v[i]->from.w + GAP;
    }
}

static void arrange(Item **v, int n, Rect area)
{
    int row[n], best = 1;
    double best_k = 0;
    area = (Rect){ area.x + GAP, area.y + GAP, area.w - 2 * GAP, area.h - 2 * GAP };
    qsort(v, n, sizeof *v, by_y);
    for (int rows = 1; rows <= n; rows++) {
        double k = 1, tall = 0;
        int used = 0;
        split(v, n, rows, row);
        for (int r = 0; r < rows; r++) {
            double w = 0, h = 0;
            int m = 0;
            for (int i = 0; i < n; i++) if (row[i] == r) { w += v[i]->from.w; h = MAX(h, v[i]->from.h); m++; }
            if (!m) continue;
            k = MIN(k, (area.w - GAP * (m - 1)) / w);
            tall += h;
            used++;
        }
        k = MIN(k, (area.h - GAP * (used - 1)) / tall);
        if (k > best_k + 0.001) { best_k = k; best = rows; }
    }
    if (best_k <= 0) best_k = 0.05;
    split(v, n, best, row);
    double tall = 0;
    int used = 0;
    for (int r = 0; r < best; r++) {
        double h = 0;
        for (int i = 0; i < n; i++) if (row[i] == r) h = MAX(h, v[i]->from.h);
        if (h > 0) { tall += h * best_k; used++; }
    }
    double y = area.y + (area.h - tall - GAP * (used - 1)) / 2;
    for (int r = 0; r < best; r++) {
        Item *line[n];
        double w = 0, h = 0;
        int m = 0;
        for (int i = 0; i < n; i++) if (row[i] == r) { line[m++] = v[i]; w += v[i]->from.w * best_k; h = MAX(h, v[i]->from.h * best_k); }
        if (!m) continue;
        qsort(line, m, sizeof *line, by_x);
        double x = area.x + (area.w - w - GAP * (m - 1)) / 2;
        for (int i = 0; i < m; i++) {
            Rect f = line[i]->from;
            line[i]->k = best_k;
            line[i]->to = (Rect){ (int)x, (int)(y + (h - f.h * best_k) / 2), (int)(f.w * best_k), (int)(f.h * best_k) };
            x += f.w * best_k + GAP;
        }
        y += h + GAP;
    }
}

static void lay_out(void)
{
    for (int s = 0; s < wm.nmon; s++) {
        Item *v[count + 1];
        int n = 0;
        for (int i = 0; i < count; i++) if (items[i].m == &wm.mon[s]) v[n++] = &items[i];
        if (n) arrange(v, n, monitor_workarea(&wm.mon[s]));
    }
}

static void collect(void)
{
    Client *f = wm.focus;
    g_free(items);
    items = g_new0(Item, g_list_length(wm.clients) + 1);
    count = 0;
    for (GList *l = wm.clients; l; l = l->next) {
        Client *c = l->data;
        if (!shown(c) || carrier(c) != c || (one_app && f && !client_same_app(c, f))) continue;
        items[count++] = (Item){ .c = c, .m = monitor_for(c), .from = client_outer(c), .k = 1 };
    }
    for (GList *l = wm.clients; l; l = l->next) {
        int i = item_of(l->data);
        if (i >= 0) items[i].from = joined(items[i].from, client_outer(l->data));
    }
}

/* ---- the name on the window under the pointer ----------------------------------- */

static void drop_plate(void)
{
    if (plate) XRenderFreePicture(wm.dpy, plate);
    if (plate_pix) XFreePixmap(wm.dpy, plate_pix);
    plate = None; plate_pix = None; plate_of = -1;
}

static void make_plate(void)
{
    drop_plate();
    plate_of = hot;
    if (hot < 0) return;
    Client *c = items[hot].c;
    cairo_surface_t *probe = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 1, 1);
    cairo_t *cr = cairo_create(probe);
    PangoLayout *pl = pango_cairo_create_layout(cr);
    PangoFontDescription *fd = pango_font_description_from_string(wm.cfg.font);
    pango_font_description_set_weight(fd, PANGO_WEIGHT_BOLD);
    pango_layout_set_font_description(pl, fd);
    pango_layout_set_text(pl, c->title && *c->title ? c->title : c->res_class ? c->res_class : "Untitled", -1);
    pango_layout_set_ellipsize(pl, PANGO_ELLIPSIZE_MIDDLE);
    int tw, th;
    pango_layout_get_pixel_size(pl, &tw, &th);
    int room = MAX(120, items[hot].to.w - 40);
    if (tw > room) { pango_layout_set_width(pl, room * PANGO_SCALE); tw = room; }
    plate_w = tw + 28; plate_h = th + 12;
    plate_pix = XCreatePixmap(wm.dpy, wm.root, plate_w, plate_h, 32);
    cairo_surface_t *s = cairo_xlib_surface_create(wm.dpy, plate_pix, wm.argb_visual, plate_w, plate_h);
    cairo_t *k = cairo_create(s);
    cairo_set_operator(k, CAIRO_OPERATOR_CLEAR);
    cairo_paint(k);
    cairo_set_operator(k, CAIRO_OPERATOR_OVER);
    double r = plate_h / 2.0;
    cairo_arc(k, r, r, r - 0.5, G_PI / 2, 3 * G_PI / 2);
    cairo_arc(k, plate_w - r, r, r - 0.5, -G_PI / 2, G_PI / 2);
    cairo_close_path(k);
    cairo_set_source_rgba(k, 0, 0, 0, 0.68);
    cairo_fill_preserve(k);
    cairo_set_source_rgba(k, 1, 1, 1, 0.35);
    cairo_set_line_width(k, 1);
    cairo_stroke(k);
    cairo_set_source_rgb(k, 1, 1, 1);
    cairo_move_to(k, 14, 6);
    pango_cairo_update_layout(k, pl);
    pango_cairo_show_layout(k, pl);
    cairo_destroy(k); cairo_surface_destroy(s);
    pango_font_description_free(fd); g_object_unref(pl);
    cairo_destroy(cr); cairo_surface_destroy(probe);
    plate = XRenderCreatePicture(wm.dpy, plate_pix, XRenderFindStandardFormat(wm.dpy, PictStandardARGB32), 0, NULL);
}

/* What to mark: the place of the chosen window, and its name plate. */
bool expose_hot(Rect *r, Picture *p, Rect *pr)
{
    if (!active || hot < 0) return false;
    if (plate_of != hot) make_plate();
    *r = items[hot].to;
    *p = plate;
    *pr = (Rect){ r->x + (r->w - plate_w) / 2, r->y + (r->h - plate_h) / 2, plate_w, plate_h };
    return true;
}

/* ---- coming and going -------------------------------------------------------------- */

void expose_finish(void)        /* the last step back has been painted, or something needs the screen at once */
{
    if (active) { XUngrabPointer(wm.dpy, CurrentTime); XUngrabKeyboard(wm.dpy, CurrentTime); }
    bool was = showing;
    active = showing = closing = false;
    hot = -1; count = 0;
    drop_plate();
    if (was) comp_damage_all();
}

bool expose_ended(gint64 now) { return showing && closing && !expose_moving(now); }

static void leave(Client *pick)
{
    if (!active) return;
    XUngrabPointer(wm.dpy, CurrentTime);
    XUngrabKeyboard(wm.dpy, CurrentTime);
    gint64 now = g_get_monotonic_time();
    double done = CLAMP((now - start) / DURATION, 0, 1);         /* caught on the way out: turn round from there */
    active = false; closing = true; hot = -1;
    start = now - (gint64)((1 - done) * DURATION);
    if (pick) client_activate(pick, wm.last_time);
    comp_damage_all();
}

void expose_toggle(bool app)
{
    if (active) { leave(NULL); return; }
    if (wm.drag || switcher_active()) return;
    if (!wm.composited) { switcher_stay(app); return; }           /* nothing can be shrunk; a list will have to do */
    if (wm.showing_desktop) show_desktop(false);
    gint64 now = g_get_monotonic_time();
    double done = showing && closing ? 1 - CLAMP((now - start) / DURATION, 0, 1) : 0;
    one_app = app;
    collect();
    if (!count) { expose_finish(); return; }
    if (XGrabPointer(wm.dpy, wm.root, False, ButtonPressMask | ButtonReleaseMask | PointerMotionMask, GrabModeAsync, GrabModeAsync, None,
                     wm.cur_normal, CurrentTime) != GrabSuccess) { expose_finish(); return; }
    if (XGrabKeyboard(wm.dpy, wm.root, False, GrabModeAsync, GrabModeAsync, CurrentTime) != GrabSuccess) {
        XUngrabPointer(wm.dpy, CurrentTime);
        expose_finish();
        return;
    }
    lay_out();
    drop_plate();
    active = showing = true; closing = false; hot = -1;
    start = now - (gint64)(done * DURATION);
    comp_damage_all();
}

/* A window is about to go for good. */
void expose_forget(Client *c)
{
    for (int i = 0; i < count; i++) {
        if (items[i].c != c) continue;
        memmove(items + i, items + i + 1, (count - i - 1) * sizeof *items);
        count--;
        hot = -1;
        drop_plate();
        if (active && !count) expose_finish();
        else if (active) lay_out();
        comp_damage_all();
        return;
    }
}

/* ---- pointer and keys ---------------------------------------------------------------- */

static int at(int x, int y)
{
    for (int i = 0; i < count; i++) {
        Rect r = items[i].to;
        if (x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h) return i;
    }
    return -1;
}

static void choose(int i) { if (i != hot) { hot = i; comp_damage_all(); } }

void expose_motion(int x, int y) { choose(at(x, y)); }

void expose_click(int x, int y, unsigned button)
{
    if (button > 3) return;
    int i = at(x, y);
    leave(i >= 0 ? items[i].c : NULL);
}

static void step(int dx, int dy)
{
    if (hot < 0) { int f = item_of(wm.focus); choose(f >= 0 ? f : 0); return; }
    Rect a = items[hot].to;
    int best = -1;
    double score = 1e9;
    for (int i = 0; i < count; i++) {
        Rect b = items[i].to;
        double x = b.x + b.w / 2.0 - a.x - a.w / 2.0, y = b.y + b.h / 2.0 - a.y - a.h / 2.0;
        double along = x * dx + y * dy, across = fabs(dx ? y : x);
        if (i == hot || along < 8 || across > along * 3) continue;
        if (along + 2 * across < score) { score = along + 2 * across; best = i; }
    }
    if (best >= 0) choose(best);
}

/* False for a key that means nothing here, so that shortcuts go on working. */
bool expose_key(KeySym sym, unsigned mods)
{
    if (mods & (ControlMask | Mod1Mask | Mod4Mask)) return false;
    switch (sym) {
    case XK_Escape: leave(NULL); return true;
    case XK_Return: case XK_KP_Enter: case XK_space: leave(hot >= 0 ? items[hot].c : NULL); return true;
    case XK_Left: step(-1, 0); return true;
    case XK_Right: step(1, 0); return true;
    case XK_Up: step(0, -1); return true;
    case XK_Down: step(0, 1); return true;
    case XK_Tab: choose(hot < 0 ? 0 : (hot + (mods & ShiftMask ? count - 1 : 1)) % count); return true;
    }
    return false;
}
