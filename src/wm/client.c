/* Client life cycle, geometry, stacking, focus and state. */
#include "wm.h"
#include <X11/extensions/shape.h>
#include <stdlib.h>
#include <string.h>

/* ---- lookup ----------------------------------------------------------- */

Client *client_from_window(Window w)
{
    for (GList *l = wm.clients; l; l = l->next)
        if (((Client *)l->data)->win == w) return l->data;
    return NULL;
}

Client *client_from_any(Window w)
{
    for (GList *l = wm.clients; l; l = l->next) {
        Client *c = l->data;
        if (c->win == w || c->frame == w || c->halo == w) return c;
    }
    return NULL;
}

static bool is_descendant(Client *c, Client *of)
{
    for (int guard = 0; c && guard < 32; c = c->parent, guard++)
        if (c == of) return true;
    return false;
}

bool client_same_app(Client *a, Client *b)
{
    if (a == b) return true;
    if (a->res_class && b->res_class) return !strcmp(a->res_class, b->res_class);
    if (a->leader && a->leader == b->leader) return true;
    return a->pid && a->pid == b->pid;
}

/* ---- reading properties ------------------------------------------------ */

void client_read_title(Client *c)
{
    char *t = get_text(c->win, A(_NET_WM_NAME));
    if (!t) t = get_text(c->win, XA_WM_NAME);
    g_free(c->title);
    c->title = t ? t : g_strdup("");
}

void client_read_hints(Client *c)
{
    long sup;
    memset(&c->hints, 0, sizeof c->hints);
    if (!XGetWMNormalHints(wm.dpy, c->win, &c->hints, &sup)) c->hints.flags = 0;
    XSizeHints *h = &c->hints;
    if (!(h->flags & PWinGravity)) h->win_gravity = NorthWestGravity;
    if (!(h->flags & PMinSize)) {
        h->min_width = h->flags & PBaseSize ? h->base_width : 1;
        h->min_height = h->flags & PBaseSize ? h->base_height : 1;
    }
    if (!(h->flags & PBaseSize)) {
        h->base_width = h->flags & PMinSize ? h->min_width : 0;
        h->base_height = h->flags & PMinSize ? h->min_height : 0;
    }
    if (h->min_width < 1) h->min_width = 1;
    if (h->min_height < 1) h->min_height = 1;
    if (!(h->flags & PMaxSize) || h->max_width < 1) h->max_width = 32767;
    if (!(h->flags & PMaxSize) || h->max_height < 1) h->max_height = 32767;
    if (!(h->flags & PResizeInc) || h->width_inc < 1) h->width_inc = 1;
    if (!(h->flags & PResizeInc) || h->height_inc < 1) h->height_inc = 1;
}

void client_read_flags(Client *c)
{
    XWMHints *wh = XGetWMHints(wm.dpy, c->win);
    c->takes_focus = true;
    bool was = c->urgent;
    c->urgent = false;
    if (wh) {
        if (wh->flags & InputHint) c->takes_focus = wh->input;
        if (wh->flags & XUrgencyHint) c->urgent = c != wm.focus;
        XFree(wh);
    }
    if (was && c != wm.focus) c->urgent = true;
}

void client_read_protocols(Client *c)
{
    Atom *p = NULL;
    int n = 0;
    c->take_focus_msg = c->delete_msg = c->ping_msg = false;
    bool sync = false;
    if (XGetWMProtocols(wm.dpy, c->win, &p, &n)) {
        for (int i = 0; i < n; i++) {
            if (p[i] == A(WM_TAKE_FOCUS)) c->take_focus_msg = true;
            else if (p[i] == A(WM_DELETE_WINDOW)) c->delete_msg = true;
            else if (p[i] == A(_NET_WM_PING)) c->ping_msg = true;
            else if (p[i] == A(_NET_WM_SYNC_REQUEST)) sync = true;
        }
        if (p) XFree(p);
    }
    unsigned long ctr;
    if (sync && wm.has_sync && !c->sync_counter &&
        get_card(c->win, A(_NET_WM_SYNC_REQUEST_COUNTER), XA_CARDINAL, &ctr) && ctr) {
        c->sync_counter = ctr;
        XSyncValue zero, one;
        XSyncIntToValue(&zero, 0);
        XSyncIntToValue(&one, 1);
        XSyncAlarmAttributes a = { 0 };
        a.trigger.counter = ctr;
        a.trigger.wait_value = one;
        a.trigger.value_type = XSyncAbsolute;
        a.trigger.test_type = XSyncPositiveComparison;
        a.delta = one;
        a.events = True;
        XSyncSetCounter(wm.dpy, ctr, zero);
        c->sync_alarm = XSyncCreateAlarm(wm.dpy, XSyncCACounter | XSyncCAValueType | XSyncCAValue |
                                         XSyncCATestType | XSyncCADelta | XSyncCAEvents, &a);
    }
}

void client_read_strut(Client *c)
{
    int fmt;
    unsigned long n;
    c->has_strut = false;
    memset(c->strut, 0, sizeof c->strut);
    long *v = (long *)get_prop(c->win, A(_NET_WM_STRUT_PARTIAL), XA_CARDINAL, &fmt, &n);
    if (v && n >= 12) {
        memcpy(c->strut, v, 12 * sizeof(long));
        c->has_strut = true;
    }
    if (v) XFree(v);
    if (c->has_strut) return;
    v = (long *)get_prop(c->win, A(_NET_WM_STRUT), XA_CARDINAL, &fmt, &n);
    if (v && n >= 4) {
        memcpy(c->strut, v, 4 * sizeof(long));
        c->strut[5] = c->strut[7] = wm.sh;
        c->strut[9] = c->strut[11] = wm.sw;
        c->has_strut = true;
    }
    if (v) XFree(v);
}

void client_read_motif(Client *c)
{
    int fmt;
    unsigned long n;
    long *v = (long *)get_prop(c->win, A(_MOTIF_WM_HINTS), AnyPropertyType, &fmt, &n);
    bool decor = true;
    long fn = 1;
    if (v && n >= 3) {
        if ((v[0] & 2) && v[2] == 0) decor = false;
        if (v[0] & 1) fn = v[1];
    }
    if (v) XFree(v);
    if (c->type == T_DOCK || c->type == T_DESKTOP || c->type == T_SPLASH || c->type == T_NOTIFICATION) decor = false;
    c->want_decor = decor;

    bool all = fn & 1;
#define FN(bit) (all ? !(fn & (bit)) : !!(fn & (bit)))
    bool fixed = c->hints.min_width >= c->hints.max_width && c->hints.min_height >= c->hints.max_height;
    bool panel = c->type == T_DOCK || c->type == T_DESKTOP;
    c->can_resize = !fixed && !panel && FN(2);
    c->can_move = !panel && FN(4);
    c->can_min = !panel && FN(8) && !c->sheet;
    c->can_zoom = c->can_resize && FN(16);
    c->can_close = !panel && FN(32);
#undef FN
}

void client_read_csd(Client *c)
{
    int fmt;
    unsigned long n;
    long *v = (long *)get_prop(c->win, A(_GTK_FRAME_EXTENTS), XA_CARDINAL, &fmt, &n);
    c->has_csd = v && n >= 4;
    memset(&c->csd, 0, sizeof c->csd);
    if (c->has_csd) c->csd = (Rect){ v[0], v[2], v[1], v[3] };   /* l, t, r, b */
    if (v) XFree(v);
}

void client_read_type(Client *c)
{
    int fmt;
    unsigned long n;
    Atom *v = (Atom *)get_prop(c->win, A(_NET_WM_WINDOW_TYPE), XA_ATOM, &fmt, &n);
    c->type = c->parent ? T_DIALOG : T_NORMAL;
    for (unsigned long i = 0; v && i < n; i++) {
        Atom a = v[i];
        if (a == A(_NET_WM_WINDOW_TYPE_NORMAL)) c->type = T_NORMAL;
        else if (a == A(_NET_WM_WINDOW_TYPE_DIALOG)) c->type = T_DIALOG;
        else if (a == A(_NET_WM_WINDOW_TYPE_UTILITY)) c->type = T_UTILITY;
        else if (a == A(_NET_WM_WINDOW_TYPE_TOOLBAR)) c->type = T_TOOLBAR;
        else if (a == A(_NET_WM_WINDOW_TYPE_MENU)) c->type = T_MENU;
        else if (a == A(_NET_WM_WINDOW_TYPE_SPLASH)) c->type = T_SPLASH;
        else if (a == A(_NET_WM_WINDOW_TYPE_DOCK)) c->type = T_DOCK;
        else if (a == A(_NET_WM_WINDOW_TYPE_DESKTOP)) c->type = T_DESKTOP;
        else if (a == A(_NET_WM_WINDOW_TYPE_NOTIFICATION)) c->type = T_NOTIFICATION;
        else continue;
        break;
    }
    if (v) XFree(v);
}

void client_read_transient(Client *c)
{
    Window t = None;
    c->parent = NULL;
    if (XGetTransientForHint(wm.dpy, c->win, &t) && t && t != wm.root && t != c->win) {
        Client *p = client_from_window(t);
        if (p && !is_descendant(p, c)) c->parent = p;
    }
}

void client_read_icon(Client *c)
{
    int fmt;
    unsigned long n;
    if (c->icon) cairo_surface_destroy(c->icon);
    c->icon = NULL;
    unsigned long *v = (unsigned long *)get_prop(c->win, A(_NET_WM_ICON), XA_CARDINAL, &fmt, &n);
    if (!v) return;
    unsigned long best = 0, bw = 0, bh = 0;
    for (unsigned long i = 0; i + 2 < n;) {
        unsigned long w = v[i], h = v[i + 1];
        if (!w || !h || w > 1024 || h > 1024 || i + 2 + w * h > n) break;
        if (!bw || (bw < 96 && w > bw) || (w >= 96 && w < bw)) { best = i + 2; bw = w; bh = h; }
        i += 2 + w * h;
    }
    if (bw) {
        c->icon = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, bw, bh);
        unsigned char *px = cairo_image_surface_get_data(c->icon);
        int stride = cairo_image_surface_get_stride(c->icon);
        for (unsigned long y = 0; y < bh; y++) {
            uint32_t *row = (uint32_t *)(px + y * stride);
            for (unsigned long x = 0; x < bw; x++) {
                uint32_t p = v[best + y * bw + x], a = p >> 24;
                row[x] = a << 24 | ((p >> 16 & 255) * a / 255) << 16 | ((p >> 8 & 255) * a / 255) << 8 | (p & 255) * a / 255;
            }
        }
        cairo_surface_mark_dirty(c->icon);
    }
    XFree(v);
}

/* ---- geometry --------------------------------------------------------- */

/* What the server fills newly uncovered parts of a frame with. With the compositor it is asked for only
 * around the frame's own moves: otherwise, when a program closes its window, the server would paint over
 * the last picture of it before the closing animation could take it. */
static void frame_background(Client *c, bool paint)
{
    if ((c->decorated || c->sheet) && (paint || !wm.composited))
        XSetWindowBackground(wm.dpy, c->frame, wm.argb_visual ? 0x48000000 : 0x8c8c8c);
    else
        XSetWindowBackgroundPixmap(wm.dpy, c->frame, None);
}

void client_update_extents(Client *c)
{
    c->decorated = c->want_decor && !c->has_csd && !c->fullscreen && !c->sheet;
    c->fl = c->fr = c->ft = c->fb = 0;
    if (c->decorated) {
        c->ft = TITLE_H;
        if (!(c->max_v && c->max_h)) c->fl = c->fr = c->fb = BORDER;
    } else if (c->sheet) {
        c->fl = c->fr = c->fb = BORDER;
    }
    long v[4] = { c->fl, c->fr, c->ft, c->fb };
    set_card(c->win, A(_NET_FRAME_EXTENTS), XA_CARDINAL, v, 4);
    if (c->frame) frame_background(c, false);
}

/* The visible rectangle: frame in, client-side shadow out. */
Rect client_outer(Client *c)
{
    Rect r = { c->g.x - c->fl + c->csd.x, c->g.y - c->ft + c->csd.y,
               c->g.w + c->fl + c->fr - c->csd.x - c->csd.w,
               c->g.h + c->ft + c->fb - c->csd.y - c->csd.h };
    if (c->shaded) r.h = c->ft;
    return r;
}

static Rect outer_to_client(Client *c, Rect o)
{
    return (Rect){ o.x + c->fl - c->csd.x, o.y + c->ft - c->csd.y,
                   MAX(1, o.w - c->fl - c->fr + c->csd.x + c->csd.w),
                   MAX(1, o.h - c->ft - c->fb + c->csd.y + c->csd.h) };
}

Rect client_constrain(Client *c, Rect r)
{
    XSizeHints *h = &c->hints;
    if (c->fullscreen || (c->max_v && c->max_h) || c->tile) return r;
    r.w = CLAMP(r.w, h->min_width, h->max_width);
    r.h = CLAMP(r.h, h->min_height, h->max_height);
    if (h->flags & PAspect && h->min_aspect.y > 0 && h->max_aspect.y > 0) {
        double a = (double)r.w / r.h;
        double lo = (double)h->min_aspect.x / h->min_aspect.y, hi = (double)h->max_aspect.x / h->max_aspect.y;
        if (lo > 0 && a < lo) r.h = r.w / lo;
        else if (hi > 0 && a > hi) r.w = r.h * hi;
    }
    r.w = h->base_width + (r.w - h->base_width) / h->width_inc * h->width_inc;
    r.h = h->base_height + (r.h - h->base_height) / h->height_inc * h->height_inc;
    r.w = MAX(r.w, h->min_width);
    r.h = MAX(r.h, h->min_height);
    return r;
}

void client_send_configure(Client *c)
{
    XConfigureEvent e = { .type = ConfigureNotify, .display = wm.dpy, .event = c->win, .window = c->win,
        .x = c->g.x, .y = c->g.y, .width = c->g.w, .height = c->g.h };
    XSendEvent(wm.dpy, c->win, False, StructureNotifyMask, (XEvent *)&e);
}

void client_apply_geometry(Client *c)
{
    int fw = c->g.w + c->fl + c->fr, fh = c->shaded ? c->ft : c->g.h + c->ft + c->fb;
    int fx = c->g.x - c->fl, fy = c->g.y - c->ft;
    frame_background(c, true);
    XMoveResizeWindow(wm.dpy, c->frame, fx, fy, fw, fh);
    XMoveResizeWindow(wm.dpy, c->win, c->fl, c->ft, c->g.w, c->g.h);
    XMoveResizeWindow(wm.dpy, c->halo, fx - HALO, fy - HALO, fw + 2 * HALO, fh + 2 * HALO);
    frame_background(c, false);
    bool halo = c->mapped && c->can_resize && c->decorated && !(c->max_v && c->max_h) && !c->shaded;
    if (halo) XMapWindow(wm.dpy, c->halo); else XUnmapWindow(wm.dpy, c->halo);
    if (c->decorated && fw != c->title_pw) frame_draw(c);
    if (!c->decorated && (c->g.w != c->shape_w || c->g.h != c->shape_h)) client_sync_shape(c);     /* else clicks fall through the part that is new */
    client_send_configure(c);
}

void client_move_resize(Client *c, Rect r)
{
    if (r.w < 1) r.w = 1;
    if (r.h < 1) r.h = 1;
    c->g = r;
    client_apply_geometry(c);
    client_position_sheets(c);
}

void client_position_sheets(Client *p)
{
    for (GList *l = wm.clients; l; l = l->next) {
        Client *c = l->data;
        if (!c->sheet || c->parent != p) continue;
        Monitor *m = monitor_for(p);
        int x = p->g.x + (p->g.w - c->g.w) / 2;
        x = CLAMP(x, m->r.x, MAX(m->r.x, m->r.x + m->r.w - c->g.w));
        c->g.x = x;
        c->g.y = p->g.y;
        client_apply_geometry(c);
    }
}

void client_sync_shape(Client *c)
{
    if (!wm.shape_ev) return;
    int bs, xb, yb, cs, xc, yc;
    unsigned wb, hb, wc, hc;
    c->shape_w = c->g.w; c->shape_h = c->g.h;
    XShapeQueryExtents(wm.dpy, c->win, &bs, &xb, &yb, &wb, &hb, &cs, &xc, &yc, &wc, &hc);
    if (bs && !c->decorated) XShapeCombineShape(wm.dpy, c->frame, ShapeBounding, c->fl, c->ft, c->win, ShapeBounding, ShapeSet);
    else XShapeCombineMask(wm.dpy, c->frame, ShapeBounding, 0, 0, None, ShapeSet);
    if (!c->decorated)
        XShapeCombineShape(wm.dpy, c->frame, ShapeInput, c->fl, c->ft, c->win, ShapeInput, ShapeSet);
    else XShapeCombineMask(wm.dpy, c->frame, ShapeInput, 0, 0, None, ShapeSet);
}

/* ---- monitors and work areas ------------------------------------------ */

Monitor *monitor_at(int x, int y)
{
    int best = 0;
    long bd = -1;
    for (int i = 0; i < wm.nmon; i++) {
        Rect r = wm.mon[i].r;
        long dx = x < r.x ? r.x - x : x >= r.x + r.w ? x - r.x - r.w + 1 : 0;
        long dy = y < r.y ? r.y - y : y >= r.y + r.h ? y - r.y - r.h + 1 : 0;
        long d = dx * dx + dy * dy;
        if (bd < 0 || d < bd) { bd = d; best = i; }
    }
    return &wm.mon[best];
}

Monitor *monitor_for(Client *c)
{
    Rect o = client_outer(c);
    return monitor_at(o.x + o.w / 2, o.y + o.h / 2);
}

Rect monitor_workarea(Monitor *m)
{
    int l = m->r.x, t = m->r.y, r = m->r.x + m->r.w, b = m->r.y + m->r.h;
    for (GList *it = wm.clients; it; it = it->next) {
        Client *c = it->data;
        long *s = c->strut;
        if (!c->has_strut || c->iconic) continue;
        bool vert = s[8] < m->r.x + m->r.w && s[9] >= m->r.x, vertb = s[10] < m->r.x + m->r.w && s[11] >= m->r.x;
        bool horl = s[4] < m->r.y + m->r.h && s[5] >= m->r.y, horr = s[6] < m->r.y + m->r.h && s[7] >= m->r.y;
        if (s[0] && horl && s[0] > m->r.x && s[0] < m->r.x + m->r.w) l = MAX(l, s[0]);
        if (s[1] && horr && wm.sw - s[1] > m->r.x && wm.sw - s[1] < m->r.x + m->r.w) r = MIN(r, wm.sw - s[1]);
        if (s[2] && vert && s[2] > m->r.y && s[2] < m->r.y + m->r.h) t = MAX(t, s[2]);
        if (s[3] && vertb && wm.sh - s[3] > m->r.y && wm.sh - s[3] < m->r.y + m->r.h) b = MIN(b, wm.sh - s[3]);
    }
    if (r - l < 100 || b - t < 100) return m->r;
    return (Rect){ l, t, r - l, b - t };
}

Rect workarea_for(Client *c) { return monitor_workarea(monitor_for(c)); }

/* ---- placement -------------------------------------------------------- */

static Monitor *main_monitor(void)
{
    for (int i = 0; i < wm.nmon; i++)
        if (wm.mon[i].primary) return &wm.mon[i];
    return &wm.mon[0];
}

/* With "new windows open on the main screen", a program that asks for a place on another one (most
 * remember where they were last) is given the same place on the main one.  Not its further windows
 * on a screen where it already has one, nor full screen windows, such as a slide show on a
 * projector, nor what Cheetah's own programs put back where it was. */
static void bring_to_main(Client *c)
{
    Monitor *to = main_monitor(), *from = monitor_for(c);
    unsigned long keep = 0;
    if (!wm.cfg.new_on_main || from == to || c->parent || c->type != T_NORMAL || c->fullscreen ||
        get_card(c->win, A(_CHEETAH_KEEP_PLACE), XA_CARDINAL, &keep)) return;
    for (GList *l = wm.clients; l; l = l->next) {
        Client *q = l->data;
        if (q->type != T_DESKTOP && q->type != T_DOCK && client_same_app(q, c) && monitor_for(q) == from) return;
    }
    c->g.x += to->r.x - from->r.x;
    c->g.y += to->r.y - from->r.y;
}

static long overlap(Rect a, Rect b)
{
    int w = MIN(a.x + a.w, b.x + b.w) - MAX(a.x, b.x), h = MIN(a.y + a.h, b.y + b.h) - MAX(a.y, b.y);
    return w > 0 && h > 0 ? (long)w * h : 0;
}

static void place(Client *c)
{
    static int cascade;
    Window r, ch;
    int px = 0, py = 0, wx, wy;
    unsigned mask;
    XQueryPointer(wm.dpy, wm.root, &r, &ch, &px, &py, &wx, &wy, &mask);
    Monitor *m = c->parent && !(wm.cfg.new_on_main && c->parent->type == T_DESKTOP) ? monitor_for(c->parent)
               : wm.cfg.new_on_main ? main_monitor() : monitor_at(px, py);
    Rect wa = monitor_workarea(m), o = client_outer(c);

    if (c->can_resize) {                            /* never larger than the screen */
        o.w = MIN(o.w, wa.w);
        o.h = MIN(o.h, wa.h);
    }
    if (c->parent && c->parent->type != T_DESKTOP) {
        Rect p = client_outer(c->parent);
        o.x = p.x + (p.w - o.w) / 2;
        o.y = p.y + MAX(TITLE_H, (p.h - o.h) / 3);
    } else if (c->type == T_DIALOG || c->type == T_SPLASH) {
        o.x = wa.x + (wa.w - o.w) / 2;
        o.y = wa.y + (wa.h - o.h) / 3;
    } else {
        int xs[64], ys[64], nx = 0, ny = 0;
        xs[nx++] = wa.x + 24; ys[ny++] = wa.y + 24;
        xs[nx++] = wa.x + wa.w - o.w; ys[ny++] = wa.y + wa.h - o.h;
        GList *l;
        for (l = wm.clients; l && nx < 60; l = l->next) {
            Client *q = l->data;
            if (q == c || !client_visible(q) || q->type == T_DESKTOP || q->type == T_DOCK) continue;
            Rect k = client_outer(q);
            xs[nx++] = k.x + k.w + 8; ys[ny++] = k.y + k.h + 8;
            xs[nx++] = k.x - o.w - 8; ys[ny++] = k.y;
        }
        long best = -1, near = 0;                     /* least covered, then nearest the top left */
        for (int j = 0; j < ny; j++) for (int i = 0; i < nx; i++) {
            Rect t = { xs[i], ys[j], o.w, o.h };
            if (t.x < wa.x || t.y < wa.y || t.x + t.w > wa.x + wa.w || t.y + t.h > wa.y + wa.h) continue;
            long s = 0;
            for (l = wm.clients; l; l = l->next) {
                Client *q = l->data;
                if (q == c || !client_visible(q) || q->type == T_DESKTOP || q->type == T_DOCK) continue;
                s += overlap(t, client_outer(q));
            }
            long d = t.x - wa.x + 2 * (t.y - wa.y);
            if (best < 0 || s < best || (s == best && d < near)) { best = s; near = d; o.x = t.x; o.y = t.y; }
        }
        if (!best) goto placed;
        /* nowhere free: step down and to the right, as the Mac did */
        cascade = (cascade + 1) % 10;
        o.x = wa.x + 24 + cascade * TITLE_H;
        o.y = wa.y + 24 + cascade * TITLE_H;
    }
placed:
    o.x = CLAMP(o.x, wa.x, MAX(wa.x, wa.x + wa.w - o.w));
    o.y = CLAMP(o.y, wa.y, MAX(wa.y, wa.y + wa.h - o.h));
    c->g = outer_to_client(c, o);
}

/* A requested position names the frame's reference point (ICCCM 4.1.2.3). */
void client_apply_gravity(Client *c, int x, int y)
{
    int bx = c->fl + c->fr, by = c->ft + c->fb;
    switch (c->hints.win_gravity) {
    case StaticGravity: c->g.x = x; c->g.y = y; return;
    case NorthGravity: c->g.x = x - bx / 2 + c->fl; c->g.y = y + c->ft; return;
    case NorthEastGravity: c->g.x = x - bx + c->fl; c->g.y = y + c->ft; return;
    case WestGravity: c->g.x = x + c->fl; c->g.y = y - by / 2 + c->ft; return;
    case CenterGravity: c->g.x = x - bx / 2 + c->fl; c->g.y = y - by / 2 + c->ft; return;
    case EastGravity: c->g.x = x - bx + c->fl; c->g.y = y - by / 2 + c->ft; return;
    case SouthWestGravity: c->g.x = x + c->fl; c->g.y = y - by + c->ft; return;
    case SouthGravity: c->g.x = x - bx / 2 + c->fl; c->g.y = y - by + c->ft; return;
    case SouthEastGravity: c->g.x = x - bx + c->fl; c->g.y = y - by + c->ft; return;
    default: c->g.x = x + c->fl; c->g.y = y + c->ft;
    }
}

/* ---- stacking ---------------------------------------------------------- */

static Layer layer_of(Client *c)
{
    Layer l = L_NORMAL;
    if (c->type == T_DESKTOP) return L_DESKTOP;
    if (c->type == T_DOCK) l = c->below ? L_BELOW : L_DOCK;
    else if (c->type == T_NOTIFICATION) l = L_DOCK;
    else if (c->fullscreen && (!wm.focus || is_descendant(wm.focus, c) ||
                               monitor_for(wm.focus) != monitor_for(c))) l = L_FULLSCREEN;
    else if (c->above) l = L_ABOVE;
    else if (c->below) l = L_BELOW;
    if (c->parent && c->parent->type != T_DESKTOP) {
        Layer p = layer_of(c->parent);
        if (p > l) l = p;
    }
    return l;
}

void restack(void)
{
    int n = g_list_length(wm.stack);
    Window *ws = g_new(Window, 2 * n + 1);
    int k = 0;
    ws[k++] = wm.anchor;
    for (int layer = L_COUNT - 1; layer >= 0; layer--)
        for (GList *l = g_list_last(wm.stack); l; l = l->prev) {
            Client *c = l->data;
            if ((int)layer_of(c) != layer) continue;
            ws[k++] = c->frame;
            ws[k++] = c->halo;
        }
    XRestackWindows(wm.dpy, ws, k);
    g_free(ws);
    ewmh_client_lists();
}

void client_raise(Client *c)
{
    Client *root = c;
    for (int i = 0; root->parent && i < 32; i++) root = root->parent;
    GList *order = NULL, *l;
    order = g_list_append(order, root);
    for (l = wm.stack; l; l = l->next)
        if (l->data != root && is_descendant(l->data, root) && !is_descendant(l->data, c)) order = g_list_append(order, l->data);
    if (c != root) order = g_list_append(order, c);
    for (l = wm.stack; l; l = l->next)
        if (l->data != c && l->data != root && is_descendant(l->data, c)) order = g_list_append(order, l->data);
    for (l = order; l; l = l->next) wm.stack = g_list_remove(wm.stack, l->data);
    wm.stack = g_list_concat(wm.stack, order);
    restack();
}

void client_lower(Client *c)
{
    wm.stack = g_list_remove(wm.stack, c);
    wm.stack = g_list_prepend(wm.stack, c);
    restack();
}

/* ---- focus ------------------------------------------------------------- */

static bool focusable(Client *c)
{
    return client_visible(c) && c->type != T_DOCK && c->type != T_SPLASH && c->type != T_NOTIFICATION &&
           (c->takes_focus || (c->take_focus_msg && c->type != T_UTILITY));      /* a panel that says it wants no keys */
}

/* A window looks active while its sheet has the focus, so do both. */
static void redraw_lit(Client *c)
{
    for (; c; c = c->sheet ? c->parent : NULL) {
        frame_draw(c);
        comp_refresh_frame(c);
    }
}

static void focus_now(Client *c, Time t)
{
    /* A fresh time: the server ignores a focus request older than the last one, and a
     * program slow to answer WM_TAKE_FOCUS must not win over a later choice. */
    (void)t;
    t = server_time();
    Client *old = wm.focus;
    if (old && old != c) {
        wm.focus = NULL;
        grab_buttons(old, false);
        client_update_state(old);
        redraw_lit(old);
    }
    wm.focus = c;
    if (!c) {
        XSetInputFocus(wm.dpy, wm.check, RevertToPointerRoot, t);
    } else {
        c->focus_seq = ++wm.focus_counter;
        c->urgent = false;
        grab_buttons(c, true);
        if (c->takes_focus) XSetInputFocus(wm.dpy, c->win, RevertToPointerRoot, t);
        if (c->take_focus_msg) {
            XClientMessageEvent m = { .type = ClientMessage, .window = c->win, .message_type = A(WM_PROTOCOLS),
                                      .format = 32, .data.l = { A(WM_TAKE_FOCUS), t } };
            XSendEvent(wm.dpy, c->win, False, NoEventMask, (XEvent *)&m);
        }
        client_update_state(c);
        redraw_lit(c);
    }
    ewmh_active();
}

void client_focus(Client *c, Time t)
{
    /* a window with an open sheet or modal dialog passes focus on to it */
    for (int guard = 0; c && guard < 16; guard++) {
        Client *m = NULL;
        for (GList *l = wm.stack; l; l = l->next) {
            Client *q = l->data;
            if (q->parent == c && (q->modal || q->sheet) && client_visible(q)) m = q;
        }
        if (!m) break;
        c = m;
    }
    if (c && !focusable(c)) return;
    bool fs = false;
    for (GList *l = wm.clients; l; l = l->next) fs |= ((Client *)l->data)->fullscreen;
    focus_now(c, t);
    if (fs) restack();
}

void focus_next(Client *skip)
{
    Client *best = NULL, *desk = NULL;
    if (skip && skip->parent && skip->parent != skip && focusable(skip->parent)) best = skip->parent;
    for (GList *l = wm.stack; l && !best; l = l->next) {
        Client *c = l->data;
        if (c->type == T_DESKTOP) desk = c;
    }
    if (!best)
        for (GList *l = wm.stack; l; l = l->next) {
            Client *c = l->data;
            if (c == skip || c->type == T_DESKTOP || !focusable(c)) continue;
            if (!best || c->focus_seq > best->focus_seq) best = c;
        }
    if (!best) best = desk && desk != skip ? desk : NULL;
    if (best) client_focus(best, wm.last_time);
    else focus_now(NULL, wm.last_time);
}

void client_activate(Client *c, Time t)
{
    if (c->type == T_DOCK) return;
    if (wm.showing_desktop && c->type != T_DESKTOP) show_desktop(false);
    if (c->desktop != ALL_DESKTOPS && c->desktop != wm.desktop) set_desktop(c->desktop);
    if (c->app_hidden) client_hide_app(c, 0);
    Client *top = c;
    for (int i = 0; top->parent && i < 32; i++) {
        if (top->iconic) client_restore(top, true);
        top = top->parent;
    }
    if (top->iconic) client_restore(top, true);
    if (c->type != T_DESKTOP) client_raise(c);
    client_focus(c, t);
}

/* ---- visibility -------------------------------------------------------- */

bool client_visible(Client *c)
{
    for (int i = 0; c && i < 32; c = c->parent, i++) {
        if (c->iconic || c->app_hidden) return false;
        if (c->desktop != ALL_DESKTOPS && c->desktop != wm.desktop) return false;
        if (wm.showing_desktop && c->type != T_DESKTOP && c->type != T_DOCK) return false;
    }
    return true;
}

static void set_wm_state(Client *c, long state)
{
    long v[2] = { state, None };
    set_card(c->win, A(WM_STATE), A(WM_STATE), v, 2);
}

static void show_or_hide(Client *c)
{
    bool vis = client_visible(c), icon = c->iconic || c->app_hidden;
    if (vis == c->mapped) return;
    c->mapped = vis;
    if (vis) {
        XMapWindow(wm.dpy, c->win);
        client_apply_geometry(c);
        frame_background(c, true);
        XMapWindow(wm.dpy, c->frame);
        frame_background(c, false);
        set_wm_state(c, NormalState);
    } else {
        XUnmapWindow(wm.dpy, c->halo);
        XUnmapWindow(wm.dpy, c->frame);
        if (icon) {
            c->ignore_unmap++;
            XUnmapWindow(wm.dpy, c->win);
            set_wm_state(c, IconicState);
        }
    }
    client_update_state(c);
}

void client_update_visibility(void)
{
    for (GList *l = g_list_last(wm.stack); l; l = l->prev)      /* show from the top ... */
        if (client_visible(l->data)) show_or_hide(l->data);
    for (GList *l = wm.stack; l; l = l->next)                    /* ... hide from the bottom */
        if (!client_visible(l->data)) show_or_hide(l->data);
}

void client_minimize(Client *c, bool animate, bool slow)
{
    while (c->sheet && c->parent) c = c->parent;
    if (c->iconic || !c->can_min) return;
    if (animate && c->mapped && wm.cfg.animations && strcmp(wm.cfg.minimize_effect, "none")) comp_minimize(c, slow);
    comp_publish_thumbnail(c);
    c->iconic = true;
    client_update_visibility();
    client_update_state(c);
    if (!wm.focus || !client_visible(wm.focus)) focus_next(c);
}

static gboolean restore_done(gpointer data)
{
    Client *c = client_from_window((Window)(gsize)data);
    if (c && !c->iconic) {
        client_update_visibility();
        client_raise(c);
        client_focus(c, wm.last_time);
        XFlush(wm.dpy);
    }
    return G_SOURCE_REMOVE;
}

void client_restore(Client *c, bool animate)
{
    if (!c->iconic) return;
    c->iconic = false;
    c->app_hidden = false;
    XDeleteProperty(wm.dpy, c->win, A(_CHEETAH_APP_HIDDEN));
    if (animate && client_visible(c) && wm.cfg.animations && strcmp(wm.cfg.minimize_effect, "none") &&
        comp_restore(c, restore_done, (gpointer)(gsize)c->win)) {
        client_update_state(c);
        return;                                       /* mapped when the effect lands */
    }
    client_update_visibility();
    client_update_state(c);
}

/* mode 0: show the app again, 1: hide it, 2: hide every other app */
void client_hide_app(Client *c, int mode)
{
    long one = 1;
    for (GList *l = wm.clients; l; l = l->next) {
        Client *q = l->data;
        bool same = client_same_app(q, c);
        if (q->type == T_DOCK || q->type == T_DESKTOP) continue;
        if (mode == 0 && same && q->app_hidden) {
            q->app_hidden = false;
            XDeleteProperty(wm.dpy, q->win, A(_CHEETAH_APP_HIDDEN));
            client_update_state(q);
        } else if ((mode == 1 && same) || (mode == 2 && !same)) {
            if (q->iconic || q->app_hidden) continue;
            q->app_hidden = true;
            set_card(q->win, A(_CHEETAH_APP_HIDDEN), XA_CARDINAL, &one, 1);
        }
    }
    client_update_visibility();
    if (!wm.focus || !client_visible(wm.focus)) focus_next(NULL);
}

void show_desktop(bool on)
{
    if (wm.showing_desktop == on) return;
    if (expose_showing()) expose_finish();
    wm.showing_desktop = on;
    client_update_visibility();
    long v = on;
    set_card(wm.root, A(_NET_SHOWING_DESKTOP), XA_CARDINAL, &v, 1);
    focus_next(NULL);
}

void set_desktop(unsigned d)
{
    if ((int)d >= wm.cfg.workspaces || d == wm.desktop) return;
    if (expose_showing()) expose_finish();
    wm.desktop = d;
    wm.showing_desktop = false;
    if (wm.drag && wm.drag->desktop != ALL_DESKTOPS) wm.drag->desktop = d;   /* carry it along */
    client_update_visibility();
    ewmh_desktops();
    if (!wm.focus || !client_visible(wm.focus) || wm.focus->type == T_DESKTOP) focus_next(NULL);
}

void client_set_desktop(Client *c, unsigned d)
{
    if (d != ALL_DESKTOPS && (int)d >= wm.cfg.workspaces) return;
    for (GList *l = wm.clients; l; l = l->next) {
        Client *q = l->data;
        if (!is_descendant(q, c)) continue;
        q->desktop = d;
        long v = d;
        set_card(q->win, A(_NET_WM_DESKTOP), XA_CARDINAL, &v, 1);
        client_update_state(q);
    }
    client_update_visibility();
    if (wm.focus && !client_visible(wm.focus)) focus_next(NULL);
}

/* ---- zoom, tiling, shading --------------------------------------------- */

static void changed_frame(Client *c)
{
    client_update_extents(c);
    client_sync_shape(c);
    c->title_pw = 0;
}

static void fit(Client *c)
{
    if (c->fullscreen) {
        client_move_resize(c, monitor_for(c)->r);
    } else if (c->max_v || c->max_h) {
        Rect wa = workarea_for(c), o = client_outer(c);
        if (c->max_h) { o.x = wa.x; o.w = wa.w; }
        if (c->max_v) { o.y = wa.y; o.h = wa.h; }
        client_move_resize(c, outer_to_client(c, o));
    } else if (c->tile) {
        client_move_resize(c, outer_to_client(c, tile_rect(workarea_for(c), c->tile)));
    }
}

static bool normal_size(Client *c) { return !c->max_v && !c->max_h && !c->fullscreen && !c->tile; }

static void restore_saved(Client *c)
{
    /* saved is the outer rectangle, so it survives a change of decorations */
    client_move_resize(c, client_constrain(c, outer_to_client(c, c->saved)));
}

void client_zoom(Client *c, bool v, bool h)
{
    if (c->type == T_DESKTOP || c->type == T_DOCK || c->sheet) return;
    comp_zoom_begin(c);
    if (normal_size(c)) c->saved = client_outer(c);
    c->shaded = false;
    c->tile = TILE_NONE;
    c->max_v = v;
    c->max_h = h;
    changed_frame(c);
    if (normal_size(c)) restore_saved(c); else fit(c);
    frame_draw(c);
    client_update_state(c);
    comp_refresh_frame(c);
    comp_zoom_end(c);
}

void client_fullscreen(Client *c, bool on)
{
    if (c->fullscreen == on || c->type == T_DESKTOP || c->type == T_DOCK) return;
    if (on && normal_size(c)) c->saved = client_outer(c);
    c->shaded = false;
    c->fullscreen = on;
    changed_frame(c);
    if (normal_size(c)) restore_saved(c); else fit(c);
    frame_draw(c);
    client_update_state(c);
    restack();
    comp_refresh_frame(c);
}

void client_shade(Client *c, bool on)
{
    if (c->shaded == on || !c->decorated) return;
    c->shaded = on;
    client_apply_geometry(c);
    client_update_state(c);
}

Rect tile_rect(Rect w, Tile t)
{
    int hw = w.w / 2, hh = w.h / 2;
    switch (t) {
    case TILE_LEFT: return (Rect){ w.x, w.y, hw, w.h };
    case TILE_RIGHT: return (Rect){ w.x + hw, w.y, w.w - hw, w.h };
    case TILE_TL: return (Rect){ w.x, w.y, hw, hh };
    case TILE_TR: return (Rect){ w.x + hw, w.y, w.w - hw, hh };
    case TILE_BL: return (Rect){ w.x, w.y + hh, hw, w.h - hh };
    case TILE_BR: return (Rect){ w.x + hw, w.y + hh, w.w - hw, w.h - hh };
    default: return w;
    }
}

void client_tile(Client *c, Tile t)
{
    if (!c->can_resize || c->sheet) return;
    if (t == TILE_MAX) { client_zoom(c, true, true); return; }
    if (t == TILE_NONE) { if (!normal_size(c)) client_zoom(c, false, false); return; }
    comp_zoom_begin(c);
    if (normal_size(c)) c->saved = client_outer(c);
    c->max_v = c->max_h = c->shaded = false;
    c->tile = t;
    changed_frame(c);
    fit(c);
    frame_draw(c);
    client_update_state(c);
    comp_refresh_frame(c);
    comp_zoom_end(c);
}

/* The outer rectangle *o, moved wholly into a work area if its middle is on no monitor. */
static bool bring_back(Rect *o)
{
    int x = o->x + o->w / 2, y = o->y + o->h / 2;
    Monitor *m = monitor_at(x, y);
    if (x >= m->r.x && x < m->r.x + m->r.w && y >= m->r.y && y < m->r.y + m->r.h) return false;
    Rect wa = monitor_workarea(m);
    o->x = MAX(wa.x, MIN(o->x, wa.x + wa.w - o->w));      /* too big: keep the top left corner in */
    o->y = MAX(wa.y, MIN(o->y, wa.y + wa.h - o->h));
    return true;
}

/* After a monitor change: nothing stays behind where a monitor used to be. Not for strut
 * changes, which must leave alone a window that was dragged half off the screen. */
void client_rescue_all(void)
{
    for (GList *l = wm.clients; l; l = l->next) {
        Client *c = l->data;
        if (c->type == T_DOCK || c->type == T_DESKTOP || c->sheet) continue;
        if (!normal_size(c)) { bring_back(&c->saved); continue; }   /* where it will be restored to */
        Rect o = client_outer(c), n = o;
        if (bring_back(&n)) client_move_resize(c, (Rect){ c->g.x + n.x - o.x, c->g.y + n.y - o.y, c->g.w, c->g.h });
    }
}

/* After a monitor or strut change. */
void client_refit_all(void)
{
    for (GList *l = wm.clients; l; l = l->next) {
        Client *c = l->data;
        if (!normal_size(c)) { fit(c); continue; }
        if (c->type == T_DOCK || c->type == T_DESKTOP || c->sheet) continue;
        Rect wa = workarea_for(c), o = client_outer(c);       /* keep the title bar reachable */
        int x = CLAMP(o.x, wa.x - o.w + 60, wa.x + wa.w - 60), y = CLAMP(o.y, wa.y, wa.y + wa.h - TITLE_H);
        if (x != o.x || y != o.y) client_move_resize(c, (Rect){ c->g.x + x - o.x, c->g.y + y - o.y, c->g.w, c->g.h });
    }
}

void client_close(Client *c, Time t)
{
    if (c->delete_msg) {
        XClientMessageEvent m = { .type = ClientMessage, .window = c->win, .message_type = A(WM_PROTOCOLS),
                                  .format = 32, .data.l = { A(WM_DELETE_WINDOW), t } };
        XSendEvent(wm.dpy, c->win, False, NoEventMask, (XEvent *)&m);
    } else {
        XKillClient(wm.dpy, c->win);
    }
}

/* ---- EWMH state --------------------------------------------------------- */

void client_update_state(Client *c)
{
    long v[16];
    int n = 0;
#define ADD(cond, a) if (cond) v[n++] = A(a)
    ADD(c->modal, _NET_WM_STATE_MODAL);
    ADD(c->desktop == ALL_DESKTOPS, _NET_WM_STATE_STICKY);
    ADD(c->max_v, _NET_WM_STATE_MAXIMIZED_VERT);
    ADD(c->max_h, _NET_WM_STATE_MAXIMIZED_HORZ);
    ADD(c->shaded, _NET_WM_STATE_SHADED);
    ADD(c->skip_taskbar, _NET_WM_STATE_SKIP_TASKBAR);
    ADD(c->skip_pager, _NET_WM_STATE_SKIP_PAGER);
    ADD(c->iconic || c->app_hidden, _NET_WM_STATE_HIDDEN);
    ADD(c->fullscreen, _NET_WM_STATE_FULLSCREEN);
    ADD(c->above, _NET_WM_STATE_ABOVE);
    ADD(c->below, _NET_WM_STATE_BELOW);
    ADD(c->urgent, _NET_WM_STATE_DEMANDS_ATTENTION);
    ADD(c == wm.focus, _NET_WM_STATE_FOCUSED);
    set_card(c->win, A(_NET_WM_STATE), XA_ATOM, v, n);
    n = 0;
    ADD(c->can_move, _NET_WM_ACTION_MOVE);
    ADD(c->can_resize, _NET_WM_ACTION_RESIZE);
    ADD(c->can_min, _NET_WM_ACTION_MINIMIZE);
    ADD(c->decorated, _NET_WM_ACTION_SHADE);
    ADD(true, _NET_WM_ACTION_STICK);
    ADD(c->can_zoom, _NET_WM_ACTION_MAXIMIZE_HORZ);
    ADD(c->can_zoom, _NET_WM_ACTION_MAXIMIZE_VERT);
    ADD(c->can_resize, _NET_WM_ACTION_FULLSCREEN);
    ADD(true, _NET_WM_ACTION_CHANGE_DESKTOP);
    ADD(c->can_close, _NET_WM_ACTION_CLOSE);
    ADD(true, _NET_WM_ACTION_ABOVE);
    ADD(true, _NET_WM_ACTION_BELOW);
    set_card(c->win, A(_NET_WM_ALLOWED_ACTIONS), XA_ATOM, v, n);
#undef ADD
}

static void read_initial_state(Client *c)
{
    int fmt;
    unsigned long n;
    Atom *v = (Atom *)get_prop(c->win, A(_NET_WM_STATE), XA_ATOM, &fmt, &n);
    for (unsigned long i = 0; v && i < n; i++) {
        if (v[i] == A(_NET_WM_STATE_MODAL)) c->modal = true;
        else if (v[i] == A(_NET_WM_STATE_STICKY)) c->desktop = ALL_DESKTOPS;
        else if (v[i] == A(_NET_WM_STATE_MAXIMIZED_VERT)) c->max_v = true;
        else if (v[i] == A(_NET_WM_STATE_MAXIMIZED_HORZ)) c->max_h = true;
        else if (v[i] == A(_NET_WM_STATE_SKIP_TASKBAR)) c->skip_taskbar = true;
        else if (v[i] == A(_NET_WM_STATE_SKIP_PAGER)) c->skip_pager = true;
        else if (v[i] == A(_NET_WM_STATE_FULLSCREEN)) c->fullscreen = true;
        else if (v[i] == A(_NET_WM_STATE_ABOVE)) c->above = true;
        else if (v[i] == A(_NET_WM_STATE_BELOW)) c->below = true;
        else if (v[i] == A(_NET_WM_STATE_DEMANDS_ATTENTION)) c->urgent = true;
        else if (v[i] == A(_NET_WM_STATE_HIDDEN)) c->iconic = true;
    }
    if (v) XFree(v);
}

/* ---- manage / unmanage --------------------------------------------------- */

void client_manage(Window w, bool existing)
{
    XWindowAttributes a;
    if (client_from_window(w)) return;
    trap_errors();
    if (!XGetWindowAttributes(wm.dpy, w, &a) || a.override_redirect || a.class == InputOnly) { untrap_errors(); return; }

    Client *c = g_new0(Client, 1);
    c->win = w;
    c->visual = a.visual;
    c->depth = a.depth;
    c->old_bw = a.border_width;
    c->g = (Rect){ a.x, a.y, a.width, a.height };
    c->hot = c->pressed = BTN_NONE;
    XRenderPictFormat *pf = XRenderFindVisualFormat(wm.dpy, a.visual);
    c->argb = pf && pf->type == PictTypeDirect && pf->direct.alphaMask;

    unsigned long v;
    XClassHint ch = { 0 };
    if (XGetClassHint(wm.dpy, w, &ch)) {
        c->res_name = g_strdup(ch.res_name);
        c->res_class = g_strdup(ch.res_class);
        if (ch.res_name) XFree(ch.res_name);
        if (ch.res_class) XFree(ch.res_class);
    }
    if (get_card(w, A(_NET_WM_PID), XA_CARDINAL, &v)) c->pid = v;
    if (get_card(w, A(WM_CLIENT_LEADER), XA_WINDOW, &v)) c->leader = v;
    client_read_transient(c);
    client_read_type(c);
    client_read_title(c);
    client_read_hints(c);
    client_read_protocols(c);
    client_read_flags(c);
    client_read_csd(c);
    client_read_strut(c);
    client_read_icon(c);
    c->modified = get_card(w, A(_CHEETAH_MODIFIED), XA_CARDINAL, &v) && v;
    c->pill = get_card(w, A(_CHEETAH_TOOLBAR_PILL), XA_CARDINAL, &v) && v;

    c->desktop = wm.desktop;
    if (get_card(w, A(_NET_WM_DESKTOP), XA_CARDINAL, &v)) c->desktop = (v & 0xFFFFFFFFu) == ALL_DESKTOPS ? ALL_DESKTOPS : MIN(v, (unsigned long)wm.cfg.workspaces - 1);
    if (c->parent && c->parent->type != T_DESKTOP) c->desktop = c->parent->desktop;
    if (c->type == T_DOCK || c->type == T_DESKTOP) c->desktop = ALL_DESKTOPS;
    read_initial_state(c);
    if (c->iconic && !existing) c->iconic = false;
    XWMHints *wh = XGetWMHints(wm.dpy, w);
    if (wh) {
        if (!existing && (wh->flags & StateHint) && wh->initial_state == IconicState) c->iconic = true;
        XFree(wh);
    }
    if (existing && get_card(w, A(WM_STATE), A(WM_STATE), &v) && v == IconicState) c->iconic = true;

    /* a modal dialog belonging to a visible window becomes a sheet */
    Client *p = c->parent;
    c->sheet = wm.cfg.sheets && c->modal && p && p->decorated && !p->sheet && !p->shaded && client_visible(p) &&
               (c->type == T_DIALOG || c->type == T_NORMAL) && !c->has_csd && c->g.h < monitor_for(p)->r.h;
    if (c->sheet)                                    /* one sheet at a time per window */
        for (GList *l = wm.clients; l; l = l->next)
            if (((Client *)l->data)->sheet && ((Client *)l->data)->parent == p) c->sheet = false;
    client_read_motif(c);

    /* frame, sized properly further down */
    XSetWindowAttributes at = { .override_redirect = True, .border_pixel = 0, .background_pixmap = None,
        .bit_gravity = NorthWestGravity, .cursor = wm.cur_normal,
        .event_mask = SubstructureRedirectMask | SubstructureNotifyMask | ButtonPressMask | ButtonReleaseMask |
                      PointerMotionMask | EnterWindowMask | LeaveWindowMask | ExposureMask };
    bool argb = wm.argb_visual && (wm.composited || c->argb);
    at.colormap = argb ? wm.argb_cmap : DefaultColormap(wm.dpy, wm.screen);
    c->frame = XCreateWindow(wm.dpy, wm.root, 0, 0, 1, 1, 0, argb ? 32 : DefaultDepth(wm.dpy, wm.screen), InputOutput,
                             argb ? wm.argb_visual : DefaultVisual(wm.dpy, wm.screen),
                             CWOverrideRedirect | CWBorderPixel | CWBackPixmap | CWBitGravity | CWColormap | CWCursor | CWEventMask, &at);
    at.event_mask = ButtonPressMask | ButtonReleaseMask | PointerMotionMask;
    c->halo = XCreateWindow(wm.dpy, wm.root, 0, 0, 1, 1, 0, 0, InputOnly, CopyFromParent, CWOverrideRedirect | CWEventMask, &at);
    set_card(c->frame, A(_CHEETAH_FRAME), XA_WINDOW, (long *)&c->win, 1);

    client_update_extents(c);
    bool panel = c->type == T_DOCK || c->type == T_DESKTOP;
    if (!panel) { Rect g = client_constrain(c, c->g); c->g.w = g.w; c->g.h = g.h; }
    if (panel) ;
    else if (existing) client_apply_gravity(c, a.x, a.y);
    else if ((c->hints.flags & USPosition) || ((c->hints.flags & PPosition) && (a.x || a.y) && !c->parent)) {
        client_apply_gravity(c, a.x, a.y);
        bring_to_main(c);
        Rect wa = workarea_for(c), o = client_outer(c);
        o.x = CLAMP(o.x, wa.x - o.w + 60, wa.x + wa.w - 60);
        o.y = CLAMP(o.y, wa.y, wa.y + wa.h - TITLE_H);
        c->g = outer_to_client(c, o);
    } else if (!c->sheet) place(c);
    if (c->max_v || c->max_h || c->fullscreen) c->saved = client_outer(c);

    XAddToSaveSet(wm.dpy, w);
    XSetWindowBorderWidth(wm.dpy, w, 0);
    XSelectInput(wm.dpy, w, PropertyChangeMask | EnterWindowMask | FocusChangeMask);
    if (wm.shape_ev) XShapeSelectInput(wm.dpy, w, ShapeNotifyMask);
    XReparentWindow(wm.dpy, w, c->frame, c->fl, c->ft);

    if (untrap_errors() && !XGetWindowAttributes(wm.dpy, w, &a)) {      /* it is already gone */
        XDestroyWindow(wm.dpy, c->frame);
        XDestroyWindow(wm.dpy, c->halo);
        frame_free(c);
        g_free(c->title); g_free(c->res_name); g_free(c->res_class); g_free(c);
        return;
    }

    wm.clients = g_list_append(wm.clients, c);
    if (expose_active() && c->type != T_NOTIFICATION && c->type != T_DOCK) expose_finish();     /* it has no place in the layout */
    wm.stack = g_list_append(wm.stack, c);
    long d = c->desktop;
    set_card(w, A(_NET_WM_DESKTOP), XA_CARDINAL, &d, 1);
    client_sync_shape(c);
    grab_buttons(c, false);
    if (c->sheet) client_position_sheets(p);
    if (c->max_v || c->max_h || c->fullscreen) fit(c);
    client_apply_geometry(c);
    frame_draw(c);

    unsigned long ut = 1;
    get_card(w, A(_NET_WM_USER_TIME), XA_CARDINAL, &ut);
    bool take = !existing && ut != 0 && c->type != T_DOCK && c->type != T_SPLASH && c->type != T_NOTIFICATION &&
                c->type != T_DESKTOP && client_visible(c) && !(wm.focus && wm.focus->fullscreen && !is_descendant(c, wm.focus) &&
                !client_same_app(c, wm.focus));
    if (!take && !existing && wm.focus && c->type == T_NORMAL && !is_descendant(c, wm.focus)) {
        wm.stack = g_list_remove(wm.stack, c);                 /* open quietly behind the front window */
        wm.stack = g_list_insert_before(wm.stack, g_list_find(wm.stack, wm.focus), c);
    }
    if (take || c->parent) client_raise(c); else restack();
    client_update_state(c);
    if (c->iconic) { c->ignore_unmap += a.map_state != IsUnmapped; XUnmapWindow(wm.dpy, w); set_wm_state(c, IconicState); }
    else { XMapWindow(wm.dpy, w); set_wm_state(c, NormalState); }
    if (c->sheet) comp_sheet_in(c);
    client_update_visibility();
    if (take) client_focus(c, wm.last_time);
    else if (!wm.focus && c->type == T_DESKTOP) client_focus(c, wm.last_time);
    if (c->has_strut) { ewmh_workarea(); client_refit_all(); }
    XFlush(wm.dpy);
}

void client_unmanage(Client *c, bool withdrawn)
{
    if (wm.drag == c) end_drag(true);
    expose_forget(c);
    bool focused = wm.focus == c, strut = c->has_strut;
    if (c->sheet && c->mapped) comp_sheet_out(c);
    else if (withdrawn && c->mapped) comp_close(c);
    wm.clients = g_list_remove(wm.clients, c);
    wm.stack = g_list_remove(wm.stack, c);
    if (focused) wm.focus = NULL;

    trap_errors();
    XSelectInput(wm.dpy, c->win, NoEventMask);
    XUngrabButton(wm.dpy, AnyButton, AnyModifier, c->win);
    XSetWindowBorderWidth(wm.dpy, c->win, c->old_bw);
    if (withdrawn) XUnmapWindow(wm.dpy, c->win);
    XReparentWindow(wm.dpy, c->win, wm.root, c->g.x - c->fl, c->g.y - c->ft);
    XRemoveFromSaveSet(wm.dpy, c->win);
    if (withdrawn) {
        XDeleteProperty(wm.dpy, c->win, A(WM_STATE));
        XDeleteProperty(wm.dpy, c->win, A(_NET_WM_STATE));
        XDeleteProperty(wm.dpy, c->win, A(_NET_WM_DESKTOP));
    } else if (c->iconic) XMapWindow(wm.dpy, c->win);
    if (c->sync_alarm) XSyncDestroyAlarm(wm.dpy, c->sync_alarm);
    XDestroyWindow(wm.dpy, c->halo);
    XDestroyWindow(wm.dpy, c->frame);
    untrap_errors();

    for (GList *l = wm.clients; l; l = l->next) {
        Client *q = l->data;
        if (q->parent != c) continue;
        q->parent = NULL;
        if (q->sheet) {                               /* its window went away: stand alone */
            q->sheet = false;
            client_read_motif(q);
            changed_frame(q);
            client_apply_geometry(q);
            frame_draw(q);
        }
    }
    comp_forget_client(c);
    if (focused) focus_next(c);
    ewmh_client_lists();
    if (strut) { ewmh_workarea(); client_refit_all(); }
    client_update_visibility();
    frame_free(c);
    if (c->icon) cairo_surface_destroy(c->icon);
    g_free(c->title); g_free(c->res_name); g_free(c->res_class);
    g_free(c);
}
