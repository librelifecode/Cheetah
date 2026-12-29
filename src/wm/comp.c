/* Compositor: XRender painting, drop shadows, genie, sheets, fades and closing windows.
 *
 * All children of the root are redirected and painted into a back buffer that
 * is copied to the composite overlay window. libXpresent, if it can be loaded,
 * makes that copy happen at the vertical blank; otherwise a timer paces it. */
#include "wm.h"
#include <X11/extensions/Xcomposite.h>
#include <X11/extensions/Xdamage.h>
#include <X11/extensions/Xfixes.h>
#include <X11/extensions/Xrandr.h>
#include <X11/extensions/shape.h>
#include <dlfcn.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

typedef struct Win {
    Window id;
    Rect g;
    bool mapped, input_only, argb, shaped, seen;
    XRenderPictFormat *fmt;
    Pixmap pix;
    Picture pict;
    Damage damage, inner;       /* of the frame, and of the program's window inside it */
    XserverRegion clip;
    double opacity;
    int shadow;                 /* index into shadows[], 0 = none */
    Client *client;             /* when this is one of our frames */
    bool pop;                   /* menu or tooltip: fades out */
    gint64 sheet_start;         /* sliding in, 0 = settled */
    Pixmap small_pix;           /* exact shadow for tiny windows */
    Picture small_pict;
    int small_w, small_h, small_kind;
} Win;

typedef enum { G_FADE, G_GENIE_OUT, G_GENIE_IN, G_SHEET_OUT, G_ZOOM, G_CLOSE } GhostKind;
typedef struct {
    GhostKind kind;
    Window client, icon_win;
    Window under;               /* G_CLOSE: the frame it was behind, None when it was in front */
    int shadow;                 /* G_CLOSE: its shadow, fades with it */
    bool painted;               /* G_CLOSE: drawn in this frame already */
    Pixmap pix;
    Picture pict;
    Rect g, to, last;           /* last: area painted in the previous frame */
    int ox, oy;                 /* G_ZOOM: where g begins inside the picture */
    int pw, ph;                 /* G_ZOOM: the part of the picture that is g */
    gint64 start;
    double dur, opacity;        /* dur in microseconds */
    GSourceFunc done;
    gpointer data;
} Ghost;

typedef struct { Window client; Pixmap pix; Picture pict; Rect g; } Snap;

typedef struct {                /* a blurred rectangle cut into nine */
    double sigma, alpha;
    int dy, e;                  /* e: how far the blur reaches */
    Picture corner, top, bottom, left, right;
} Shadow;

static Shadow shadows[] = {
    { 0 },
    { .sigma = 11, .alpha = 0.60, .dy = 9 },      /* 1 front window */
    { .sigma = 7,  .alpha = 0.38, .dy = 5 },      /* 2 other windows */
    { .sigma = 5,  .alpha = 0.42, .dy = 4 },      /* 3 menus, sheets, menu bar */
};

static bool on;
static GList *wins;             /* top -> bottom */
static GList *ghosts, *snaps;
static Window overlay;
static Pixmap buf_pix;
static Picture buf, black, root_tile;
static XRenderPictFormat *root_fmt, *a8, *argb32;
static XserverRegion damage_all;
static Rect dmg;                /* client-side bounds of damage_all */
static bool has_dmg;
static guint timer;
static gint64 last_paint;
static double frame_us = 1e6 / 60;
static Rect preview;
static bool has_preview;

/* ---- libXpresent, loaded at run time ------------------------------------- */

typedef struct {
    int type; unsigned long serial; Bool send_event; Display *display; int extension, evtype;
    uint32_t eid; Window window; uint32_t serial_number; uint64_t ust, msc; uint8_t kind, mode;
} PresentComplete;
static void (*p_pixmap)(Display *, Window, Pixmap, uint32_t, XserverRegion, XserverRegion, int, int, RRCrtc, XID, XID,
                        uint32_t, uint64_t, uint64_t, uint64_t, void *, int);
static bool in_flight;
static gint64 flight_start;
static uint32_t present_serial;

static void present_init(void)
{
    Bool (*query)(Display *, int *, int *, int *);
    void (*sel)(Display *, Window, unsigned);
    int ev, er;
    if (g_getenv("CHEETAH_NO_PRESENT")) return;
    void *h = dlopen("libXpresent.so.1", RTLD_NOW);
    if (!h) return;
    *(void **)&query = dlsym(h, "XPresentQueryExtension");
    *(void **)&sel = dlsym(h, "XPresentSelectInput");
    *(void **)&p_pixmap = dlsym(h, "XPresentPixmap");
    if (!query || !sel || !p_pixmap || !query(wm.dpy, &wm.present_op, &ev, &er)) { p_pixmap = NULL; return; }
    sel(wm.dpy, overlay, 2 /* PresentCompleteNotifyMask */);
}

/* ---- damage and scheduling ------------------------------------------------- */

static gboolean paint_cb(gpointer d);

static void schedule(void)
{
    if (timer || !on) return;
    gint64 now = g_get_monotonic_time();
    if (in_flight && now - flight_start < 200000) return;      /* completion will wake us */
    double wait = p_pixmap ? 0 : frame_us - (now - last_paint);
    timer = g_timeout_add(wait > 1000 ? (guint)(wait / 1000) : 0, paint_cb, NULL);
}

static void damage_bounds(Rect r)
{
    if (!has_dmg) { dmg = r; has_dmg = true; return; }
    int x1 = MAX(dmg.x + dmg.w, r.x + r.w), y1 = MAX(dmg.y + dmg.h, r.y + r.h);
    dmg.x = MIN(dmg.x, r.x); dmg.y = MIN(dmg.y, r.y);
    dmg.w = x1 - dmg.x; dmg.h = y1 - dmg.y;
}

static void damage_rect(Rect r)
{
    if (!on || r.w < 1 || r.h < 1) return;
    XRectangle xr = { r.x, r.y, r.w, r.h };
    XserverRegion reg = XFixesCreateRegion(wm.dpy, &xr, 1);
    XFixesUnionRegion(wm.dpy, damage_all, damage_all, reg);
    XFixesDestroyRegion(wm.dpy, reg);
    damage_bounds(r);
    schedule();
}

void comp_damage_all(void) { damage_rect((Rect){ 0, 0, wm.sw, wm.sh }); }

static Rect extents(Win *w)
{
    Rect r = w->g;
    if (w->shadow) {
        Shadow *s = &shadows[w->shadow];
        r = (Rect){ r.x - s->e, r.y - s->e, r.w + 2 * s->e, r.h + 2 * s->e + s->dy };
    }
    return r;
}

static bool touches(Rect a, Rect b)
{
    return a.x < b.x + b.w && b.x < a.x + a.w && a.y < b.y + b.h && b.y < a.y + a.h;
}

/* ---- shadows ------------------------------------------------------------------ */

static Picture upload_a8(const uint8_t *px, int w, int h, bool repeat, Pixmap *keep)
{
    Pixmap pm = XCreatePixmap(wm.dpy, wm.root, w, h, 8);
    int stride = (w + 3) & ~3;
    char *data = malloc(stride * h);
    for (int y = 0; y < h; y++) memcpy(data + y * stride, px + y * w, w);
    XImage *im = XCreateImage(wm.dpy, wm.argb_visual, 8, ZPixmap, 0, data, w, h, 32, stride);
    GC gc = XCreateGC(wm.dpy, pm, 0, NULL);
    XPutImage(wm.dpy, pm, gc, im, 0, 0, 0, 0, w, h);
    XFreeGC(wm.dpy, gc);
    XDestroyImage(im);
    XRenderPictureAttributes pa = { .repeat = repeat ? RepeatNormal : RepeatNone };
    Picture p = XRenderCreatePicture(wm.dpy, pm, a8, CPRepeat, &pa);
    if (keep) *keep = pm; else XFreePixmap(wm.dpy, pm);
    return p;
}

/* Blur of a box edge: 0 outside, 1 well inside, for a box of length n. */
static double profile(double x, double n, double sigma)
{
    double k = sigma * G_SQRT2;
    return 0.5 * (erf(x / k) - erf((x - n) / k));
}

static uint8_t *blurred_box(const Shadow *s, int w, int h)
{
    int W = w + 2 * s->e, H = h + 2 * s->e;
    uint8_t *px = g_malloc(W * H);
    double *fx = g_new(double, W);
    for (int x = 0; x < W; x++) fx[x] = profile(x - s->e + 0.5, w, s->sigma);
    for (int y = 0; y < H; y++) {
        double fy = profile(y - s->e + 0.5, h, s->sigma) * s->alpha * 255;
        for (int x = 0; x < W; x++) px[y * W + x] = (uint8_t)(fx[x] * fy + 0.5);
    }
    g_free(fx);
    return px;
}

static void shadows_init(void)
{
    for (unsigned i = 1; i < G_N_ELEMENTS(shadows); i++) {
        Shadow *s = &shadows[i];
        int e = s->e = (int)ceil(s->sigma * 2.6), n = 2 * e + 1, W = n + 2 * e, c = 2 * e;
        uint8_t *px = blurred_box(s, n, n), *v = g_malloc(c);
        s->corner = upload_a8(px, W, W, false, NULL);
        for (int k = 0; k < c; k++) v[k] = px[k * W + c];
        s->top = upload_a8(v, 1, c, true, NULL);
        s->left = upload_a8(v, c, 1, true, NULL);
        for (int k = 0; k < c; k++) v[k] = px[(W - c + k) * W + c];
        s->bottom = upload_a8(v, 1, c, true, NULL);
        s->right = upload_a8(v, c, 1, true, NULL);
        g_free(px); g_free(v);
    }
}

static void paint_shadow_with(Win *w, int oy, Picture ink)
{
    Shadow *s = &shadows[w->shadow];
    int e = s->e, c = 2 * e, x = w->g.x - e, y = w->g.y - e + s->dy + oy, W = w->g.w + 2 * e, H = w->g.h + 2 * e;
    if (w->g.w < c || w->g.h < c) {
        if (!w->small_pict || w->small_w != w->g.w || w->small_h != w->g.h || w->small_kind != w->shadow) {
            if (w->small_pict) XRenderFreePicture(wm.dpy, w->small_pict);
            uint8_t *px = blurred_box(s, w->g.w, w->g.h);
            w->small_pict = upload_a8(px, W, H, false, NULL);
            g_free(px);
            w->small_w = w->g.w; w->small_h = w->g.h; w->small_kind = w->shadow;
        }
        XRenderComposite(wm.dpy, PictOpOver, ink, w->small_pict, buf, 0, 0, 0, 0, x, y, W, H);
        return;
    }
    int far = 2 * e + 1;                               /* where the far corners start in the tile */
#define PART(m, mx, my, dx, dy_, pw, ph) XRenderComposite(wm.dpy, PictOpOver, ink, m, buf, 0, 0, mx, my, dx, dy_, pw, ph)
    PART(s->corner, 0, 0, x, y, c, c);
    PART(s->corner, far, 0, x + W - c, y, c, c);
    PART(s->corner, 0, far, x, y + H - c, c, c);
    PART(s->corner, far, far, x + W - c, y + H - c, c, c);
    if (W > 2 * c) {
        PART(s->top, 0, 0, x + c, y, W - 2 * c, c);
        PART(s->bottom, 0, 0, x + c, y + H - c, W - 2 * c, c);
    }
    if (H > 2 * c) {
        PART(s->left, 0, 0, x, y + c, c, H - 2 * c);
        PART(s->right, 0, 0, x + W - c, y + c, c, H - 2 * c);
    }
#undef PART
}

static void paint_shadow(Win *w, int oy) { paint_shadow_with(w, oy, black); }

/* ---- window records -------------------------------------------------------------- */

static Win *find(Window id)
{
    for (GList *l = wins; l; l = l->next) if (((Win *)l->data)->id == id) return l->data;
    return NULL;
}

static void drop_pixmap(Win *w)
{
    if (w->pict) XRenderFreePicture(wm.dpy, w->pict);
    if (w->pix) XFreePixmap(wm.dpy, w->pix);
    w->pict = None;
    w->pix = None;
}

/* A program's window without an alpha channel sits in a frame that has one, so the server keeps a picture
 * of its own for it and copies that into the frame by itself. Now and then it does so without reporting
 * damage on the frame, typically right after a resize. Listening to the inner window too closes that gap. */
static void watch_inner(Win *w)
{
    Client *c = w->client;
    bool want = c && c->win && !c->argb && w->argb;
    if (want == (w->inner != None)) return;
    trap_errors();
    if (want) w->inner = XDamageCreate(wm.dpy, c->win, XDamageReportNonEmpty);
    else { XDamageDestroy(wm.dpy, w->inner); w->inner = None; }
    if (untrap_errors()) w->inner = None;
}

static void classify(Win *w)
{
    w->client = client_from_any(w->id);
    if (w->client && w->client->frame != w->id) w->client = NULL;
    watch_inner(w);
    w->pop = false;
    w->shadow = 0;
    w->opacity = 1;
    unsigned long v;
    Window prop_win = w->client ? w->client->win : w->id;
    if (get_card(prop_win, A(_NET_WM_WINDOW_OPACITY), XA_CARDINAL, &v)) w->opacity = CLAMP((v & 0xFFFFFFFF) / (double)0xFFFFFFFF, 0, 1);
    bool none = get_card(prop_win, A(_CHEETAH_NO_SHADOW), XA_CARDINAL, &v) && v;
    if (w->client) {
        Client *c = w->client;
        bool lit = c == wm.focus || (wm.focus && wm.focus->sheet && wm.focus->parent == c);
        if (c->sheet) w->shadow = 3;
        else if (c->type == T_DOCK) w->shadow = c->argb ? 0 : 3;
        else if (c->type == T_DESKTOP || c->fullscreen || c->has_csd || (c->max_v && c->max_h)) w->shadow = 0;
        else if (c->decorated) w->shadow = lit ? 1 : 2;
        else if (!c->argb && !w->shaped) w->shadow = 3;
    } else {
        Atom t = None;
        if (get_card(w->id, A(_NET_WM_WINDOW_TYPE), XA_ATOM, &v)) t = v;
        bool menu = t == A(_NET_WM_WINDOW_TYPE_POPUP_MENU) || t == A(_NET_WM_WINDOW_TYPE_DROPDOWN_MENU) || t == A(_NET_WM_WINDOW_TYPE_MENU) ||
                    t == A(_NET_WM_WINDOW_TYPE_COMBO) || t == A(_NET_WM_WINDOW_TYPE_TOOLTIP);
        w->pop = menu;
        if (menu || (!w->argb && t != A(_NET_WM_WINDOW_TYPE_DND) && t != A(_NET_WM_WINDOW_TYPE_DESKTOP))) w->shadow = 3;
        if (w->g.w >= wm.sw && w->g.h >= wm.sh) w->shadow = 0;
        if (w->id == wm.anchor || w->id == wm.check) w->shadow = 0;
    }
    if (none || w->shaped || !wm.cfg.shadows) w->shadow = 0;
}

static void check_shape(Win *w)
{
    int bs, xb, yb, cs, xc, yc;
    unsigned wb, hb, wc, hc;
    w->shaped = wm.shape_ev && !w->input_only &&
                XShapeQueryExtents(wm.dpy, w->id, &bs, &xb, &yb, &wb, &hb, &cs, &xc, &yc, &wc, &hc) && bs;
}

static Win *add_win(Window id)
{
    XWindowAttributes a;
    if (id == overlay || find(id) || !XGetWindowAttributes(wm.dpy, id, &a)) return NULL;
    Win *w = g_new0(Win, 1);
    w->id = id;
    w->g = (Rect){ a.x, a.y, a.width + 2 * a.border_width, a.height + 2 * a.border_width };
    w->mapped = a.map_state != IsUnmapped;
    w->input_only = a.class == InputOnly;
    w->opacity = 1;
    if (!w->input_only) {
        w->fmt = XRenderFindVisualFormat(wm.dpy, a.visual);
        w->argb = w->fmt && w->fmt->type == PictTypeDirect && w->fmt->direct.alphaMask;
        w->damage = XDamageCreate(wm.dpy, id, XDamageReportNonEmpty);
        if (wm.shape_ev) XShapeSelectInput(wm.dpy, id, ShapeNotifyMask);
    }
    wins = g_list_prepend(wins, w);
    if (w->mapped && !w->input_only) { check_shape(w); classify(w); damage_rect(extents(w)); }
    return w;
}

static void remove_win(Win *w)
{
    if (w->mapped && !w->input_only) damage_rect(extents(w));
    drop_pixmap(w);
    if (w->small_pict) XRenderFreePicture(wm.dpy, w->small_pict);
    if (w->damage) XDamageDestroy(wm.dpy, w->damage);       /* harmless if the window took it along */
    if (w->inner) XDamageDestroy(wm.dpy, w->inner);
    wins = g_list_remove(wins, w);
    g_free(w);
}

static bool ensure_pict(Win *w)
{
    if (w->pict) return true;
    if (!w->fmt) return false;
    w->pix = XCompositeNameWindowPixmap(wm.dpy, w->id);
    if (!w->pix) return false;
    w->pict = XRenderCreatePicture(wm.dpy, w->pix, w->fmt, 0, NULL);
    return w->pict != None;
}

/* ---- ghosts: pictures of windows that are on their way out or in ------------------- */

static void free_ghost(Ghost *g)
{
    ghosts = g_list_remove(ghosts, g);
    damage_rect(g->last);
    if (g->pict) XRenderFreePicture(wm.dpy, g->pict);
    if (g->pix) XFreePixmap(wm.dpy, g->pix);
    g_free(g);
}

static Ghost *add_ghost(GhostKind k, Win *w, double ms)
{
    if (!ensure_pict(w)) return NULL;
    Ghost *g = g_new0(Ghost, 1);
    g->kind = k;
    g->pix = w->pix;
    g->pict = w->pict;
    g->g = g->last = w->g;
    g->opacity = w->opacity;
    g->start = g_get_monotonic_time();
    g->dur = ms * 1000;
    w->pix = None;
    w->pict = None;
    ghosts = g_list_append(ghosts, g);
    damage_rect(g->g);
    return g;
}

static Rect icon_rect(Window client, Rect from)
{
    int fmt;
    unsigned long n;
    long *v = (long *)get_prop(client, A(_NET_WM_ICON_GEOMETRY), XA_CARDINAL, &fmt, &n);
    Rect r;
    if (v && n >= 4 && v[2] > 0 && v[3] > 0) r = (Rect){ v[0], v[1], v[2], v[3] };
    else {
        Rect m = monitor_at(from.x + from.w / 2, from.y + from.h / 2)->r;
        r = (Rect){ m.x + m.w / 2 - 24, m.y + m.h - 48, 48, 48 };
    }
    if (v) XFree(v);
    return r;
}

static Snap *take_snap(Window client)
{
    for (GList *l = snaps; l; l = l->next) {
        Snap *s = l->data;
        if (s->client == client) { snaps = g_list_remove(snaps, s); return s; }
    }
    return NULL;
}

static void free_snap(Snap *s)
{
    if (!s) return;
    XRenderFreePicture(wm.dpy, s->pict);
    XFreePixmap(wm.dpy, s->pix);
    g_free(s);
}

/* ---- zooming: the old picture grows or shrinks into the new place ---- */

static void scale_picture(Picture p, double sx, double sy, double ox, double oy, const char *filter);
static Picture alpha_picture(double a);
static double smooth(double t);
static XserverRegion rects_region(Rect *r, int n);

static Ghost *zoom_ghost(Client *c)
{
    for (GList *l = c && ghosts ? ghosts : NULL; l; l = l->next) {
        Ghost *g = l->data;
        if (g->kind == G_ZOOM && g->client == c->win) return g;
    }
    return NULL;
}

static double ease(double t) { t = 1 - CLAMP(t, 0, 1); return 1 - t * t * t; }

static Rect zoom_rect(Ghost *g, double t)
{
    Rect a = g->g, b = g->to;
    double s = ease(t);
    return (Rect){ (int)lround(a.x + (b.x - a.x) * s), (int)lround(a.y + (b.y - a.y) * s),
                   MAX(1, (int)lround(a.w + (b.w - a.w) * s)), MAX(1, (int)lround(a.h + (b.h - a.h) * s)) };
}

static Rect zoom_bounds(Ghost *g)
{
    Rect a = g->g, b = g->to;
    int e = 40;                                          /* room for the shadow */
    int x0 = MIN(a.x, b.x) - e, y0 = MIN(a.y, b.y) - e;
    int x1 = MAX(a.x + a.w, b.x + b.w) + e, y1 = MAX(a.y + a.h, b.y + b.h) + e;
    return (Rect){ x0, y0, x1 - x0, y1 - y0 };
}

void comp_zoom_cancel(Client *c)
{
    Ghost *g = on ? zoom_ghost(c) : NULL;
    if (g) free_ghost(g);
}

/* Call before the frame is moved or resized: keeps the picture of how it looks now. */
void comp_zoom_begin(Client *c)
{
    Win *w = on && wm.cfg.animations ? find(c->frame) : NULL;
    if (!w || !w->mapped) return;
    Ghost *g = zoom_ghost(c);
    if (g) {                                             /* zoomed again in mid-flight: go on from here */
        gint64 now = g_get_monotonic_time();
        damage_rect(g->last);
        g->g = zoom_rect(g, (now - g->start) / g->dur);
        g->start = now;
        return;
    }
    Rect frame = w->g, seen = client_outer(c);
    g = add_ghost(G_ZOOM, w, 220);
    if (!g) return;
    g->client = c->win;
    g->g = g->to = seen;
    g->ox = seen.x - frame.x;
    g->oy = seen.y - frame.y;
    g->pw = seen.w;
    g->ph = seen.h;
}

/* Call once the new geometry has been asked for. */
void comp_zoom_end(Client *c)
{
    Ghost *g = on ? zoom_ghost(c) : NULL;
    if (!g) return;
    g->to = client_outer(c);
    if (!memcmp(&g->to, &g->g, sizeof g->to)) { free_ghost(g); return; }
    g->last = zoom_bounds(g);
    damage_rect(g->last);
}

static void paint_zoom(Ghost *g, Win *w, XserverRegion region, gint64 now)
{
    Rect r = zoom_rect(g, (now - g->start) / g->dur), keep = w->g;
    XFixesSetPictureClipRegion(wm.dpy, buf, 0, 0, region);
    if (w->shadow && w->opacity > 0.05) { w->g = r; paint_shadow(w, 0); w->g = keep; }
    Picture mask = g->opacity < 1 ? alpha_picture(g->opacity) : None;
    scale_picture(g->pict, (double)g->pw / r.w, (double)g->ph / r.h, g->ox, g->oy, FilterBilinear);
    XRenderComposite(wm.dpy, PictOpOver, g->pict, mask, buf, 0, 0, 0, 0, r.x, r.y, r.w, r.h);
    if (mask) XRenderFreePicture(wm.dpy, mask);
    g->last = zoom_bounds(g);
}

void comp_minimize(Client *c, bool slow)
{
    Win *w = on ? find(c->frame) : NULL;
    if (!w || !w->mapped) return;
    comp_zoom_cancel(c);
    free_snap(take_snap(c->win));
    Ghost *g = add_ghost(G_GENIE_OUT, w, slow ? 4000 : 480);
    if (g) { g->client = g->icon_win = c->win; g->to = icon_rect(c->win, g->g); }
}

bool comp_restore(Client *c, GSourceFunc done, gpointer data)
{
    Snap *s = on ? take_snap(c->win) : NULL;
    if (!on) return false;
    if (!s) {                                          /* caught in mid-minimize: turn it round */
        for (GList *l = ghosts; l; l = l->next) {
            Ghost *g = l->data;
            if (g->client != c->win || g->kind != G_GENIE_OUT) continue;
            gint64 now = g_get_monotonic_time();
            double t = CLAMP((now - g->start) / g->dur, 0, 1);
            g->kind = G_GENIE_IN;
            g->start = now - (gint64)((1 - t) * g->dur);
            g->done = done; g->data = data;
            schedule();
            return true;
        }
        return false;
    }
    Ghost *g = g_new0(Ghost, 1);
    g->kind = G_GENIE_IN;
    g->client = g->icon_win = c->win;
    g->pix = s->pix;
    g->pict = s->pict;
    g->g = s->g;
    g->to = icon_rect(c->win, g->g);
    g->last = g->to;
    g->opacity = 1;
    g->start = g_get_monotonic_time();
    g->dur = 420000;
    g->done = done;
    g->data = data;
    g_free(s);
    ghosts = g_list_append(ghosts, g);
    damage_rect(g->to);
    return true;
}

void comp_sheet_in(Client *c)
{
    Win *w = on && wm.cfg.animations ? find(c->frame) : NULL;
    if (w) w->sheet_start = g_get_monotonic_time();
}

void comp_sheet_out(Client *c)
{
    Win *w = on && wm.cfg.animations ? find(c->frame) : NULL;
    if (w && w->mapped) add_ghost(G_SHEET_OUT, w, 200);
}

/* ---- closing: the last picture of the window leaves in the way that was chosen ---- */

/* Call while the frame is still there. */
void comp_close(Client *c)
{
    const char *how = wm.cfg.close_effect;
    Win *w = on && wm.cfg.animations && strcmp(how, "none") ? find(c->frame) : NULL;
    if (!w || !w->mapped || expose_showing()) return;
    if (c->type != T_NORMAL && c->type != T_DIALOG && c->type != T_UTILITY) return;
    comp_zoom_cancel(c);
    Window under = None;                               /* the nearest window above it keeps covering it */
    for (GList *l = g_list_find(wins, w)->prev; l && !under; l = l->prev) {
        Win *a = l->data;
        if (a->mapped && a->client) under = a->id;
    }
    int shadow = w->shadow;
    Ghost *g = add_ghost(G_CLOSE, w, !strcmp(how, "off") ? 320 : !strcmp(how, "fall") ? 300 : !strcmp(how, "shrink") ? 220 : 180);
    if (!g) return;
    g->under = under;
    g->shadow = shadow;
    w->mapped = false;                                 /* nothing more to paint there */
}

/* Where the picture is at time t (0 to 1), and how solid. */
static Rect close_rect(Ghost *g, double t, double *alpha)
{
    const char *how = wm.cfg.close_effect;
    Rect r = g->g;
    double w = r.w, h = r.h, down = 0;
    t = CLAMP(t, 0, 1);
    *alpha = 1 - t;
    if (!strcmp(how, "shrink")) {
        double k = 1 - 0.4 * ease(t);
        w *= k; h *= k;
    } else if (!strcmp(how, "fall")) {                 /* drops faster and faster */
        double k = 1 - 0.12 * t;
        w *= k; h *= k;
        down = MAX(120, r.h * 0.5) * t * t;
        *alpha = 1 - t * t;
    } else if (!strcmp(how, "off")) {                  /* an old television: to a line, then to nothing */
        if (t < 0.6) { h = MAX(3, h * (1 - ease(t / 0.6))); *alpha = 1; }
        else { double u = (t - 0.6) / 0.4; h = 3; w *= 1 - smooth(u); *alpha = 1 - u * u; }
    }
    return (Rect){ (int)lround(r.x + (r.w - w) / 2), (int)lround(r.y + (r.h - h) / 2 + down),
                   MAX(1, (int)lround(w)), MAX(1, (int)lround(h)) };
}

static void paint_close(Ghost *g, XserverRegion region, gint64 now)
{
    double alpha;
    Rect r = close_rect(g, (now - g->start) / g->dur, &alpha);
    alpha *= g->opacity;
    XFixesSetPictureClipRegion(wm.dpy, buf, 0, 0, region);
    Picture m = alpha_picture(alpha);
    if (g->shadow && r.w >= 2 * shadows[g->shadow].e && r.h >= 2 * shadows[g->shadow].e) {
        Win as = { .g = r, .shadow = g->shadow };      /* large enough to need no picture of its own */
        int q = 7;                                     /* not under the window: it would show through */
        Rect hole[2] = { { r.x + q, r.y + 1, r.w - 2 * q, r.h - 2 }, { r.x + 1, r.y + q, r.w - 2, r.h - 2 * q } };
        XserverRegion h = rects_region(hole, 2), around = XFixesCreateRegion(wm.dpy, NULL, 0);
        XFixesSubtractRegion(wm.dpy, around, region, h);
        XFixesSetPictureClipRegion(wm.dpy, buf, 0, 0, around);
        paint_shadow_with(&as, 0, m);
        XFixesSetPictureClipRegion(wm.dpy, buf, 0, 0, region);
        XFixesDestroyRegion(wm.dpy, h);
        XFixesDestroyRegion(wm.dpy, around);
    }
    scale_picture(g->pict, (double)g->g.w / r.w, (double)g->g.h / r.h, 0, 0, FilterBilinear);
    XRenderComposite(wm.dpy, PictOpOver, g->pict, m, buf, 0, 0, 0, 0, r.x, r.y, r.w, r.h);
    XRenderFreePicture(wm.dpy, m);
    int e = 40;                                        /* room for the shadow */
    int x0 = MIN(g->g.x, r.x) - e, y0 = MIN(g->g.y, r.y) - e;
    int x1 = MAX(g->g.x + g->g.w, r.x + r.w) + e, y1 = MAX(g->g.y + g->g.h, r.y + r.h) + e;
    g->last = (Rect){ x0, y0, x1 - x0, y1 - y0 };
    g->painted = true;
}

/* Those that were behind the window id; None for all that have not been drawn. */
static void paint_closing(Window id, XserverRegion region, gint64 now)
{
    for (GList *l = ghosts; l; l = l->next) {
        Ghost *g = l->data;
        if (g->kind == G_CLOSE && !g->painted && (!id || g->under == id)) paint_close(g, region, now);
    }
}

void comp_forget_client(Client *c)
{
    if (!on) return;
    free_snap(take_snap(c->win));
    for (GList *l = wins; l; l = l->next) if (((Win *)l->data)->client == c) ((Win *)l->data)->client = NULL;
    for (GList *l = ghosts, *n; l; l = n) {
        Ghost *g = l->data;
        n = l->next;
        if (g->client == c->win) free_ghost(g);
    }
}

/* ---- thumbnails for the Dock --------------------------------------------------------- */

static void scale_picture(Picture p, double sx, double sy, double ox, double oy, const char *filter)
{
    XTransform t = { { { XDoubleToFixed(sx), 0, XDoubleToFixed(ox) }, { 0, XDoubleToFixed(sy), XDoubleToFixed(oy) },
                       { 0, 0, XDoubleToFixed(1) } } };
    XRenderSetPictureTransform(wm.dpy, p, &t);
    XRenderSetPictureFilter(wm.dpy, p, filter, NULL, 0);
}

void comp_publish_thumbnail(Client *c)
{
    Picture src = None;
    Rect g = { 0 };
    if (!on) return;
    for (GList *l = ghosts; l; l = l->next)
        if (((Ghost *)l->data)->client == c->win && ((Ghost *)l->data)->kind != G_ZOOM) { src = ((Ghost *)l->data)->pict; g = ((Ghost *)l->data)->g; }
    if (!src) {
        Win *w = find(c->frame);
        if (w && w->mapped && ensure_pict(w)) { src = w->pict; g = w->g; }
    }
    if (!src || g.w < 1 || g.h < 1) { XDeleteProperty(wm.dpy, c->win, A(_CHEETAH_THUMBNAIL)); return; }

    double k = 200.0 / MAX(g.w, g.h);
    int tw = MAX(1, (int)(g.w * MIN(k, 1))), th = MAX(1, (int)(g.h * MIN(k, 1)));
    int cw = g.w, ch = g.h;
    Picture cur = src;
    Pixmap cur_pix = None;
    /* halve repeatedly, then one last step: smooth without a real filter kernel */
    while (cw != tw || ch != th) {
        int nw = cw / 2 >= tw ? cw / 2 : tw, nh = ch / 2 >= th ? ch / 2 : th;
        Pixmap pm = XCreatePixmap(wm.dpy, wm.root, nw, nh, 32);
        Picture p = XRenderCreatePicture(wm.dpy, pm, argb32, 0, NULL);
        scale_picture(cur, (double)cw / nw, (double)ch / nh, 0, 0, FilterBilinear);
        XRenderComposite(wm.dpy, PictOpSrc, cur, None, p, 0, 0, 0, 0, 0, 0, nw, nh);
        if (cur != src) { XRenderFreePicture(wm.dpy, cur); XFreePixmap(wm.dpy, cur_pix); }
        else scale_picture(src, 1, 1, 0, 0, FilterNearest);
        cur = p; cur_pix = pm; cw = nw; ch = nh;
    }
    if (cur == src) {
        cur_pix = XCreatePixmap(wm.dpy, wm.root, tw, th, 32);
        cur = XRenderCreatePicture(wm.dpy, cur_pix, argb32, 0, NULL);
        XRenderComposite(wm.dpy, PictOpSrc, src, None, cur, 0, 0, 0, 0, 0, 0, tw, th);
    }
    XImage *im = XGetImage(wm.dpy, cur_pix, 0, 0, tw, th, AllPlanes, ZPixmap);
    if (im) {
        long *v = g_new(long, 2 + tw * th);
        v[0] = tw; v[1] = th;
        for (int y = 0; y < th; y++) for (int x = 0; x < tw; x++) v[2 + y * tw + x] = XGetPixel(im, x, y);
        set_card(c->win, A(_CHEETAH_THUMBNAIL), XA_CARDINAL, v, 2 + tw * th);
        g_free(v);
        XDestroyImage(im);
    }
    XRenderFreePicture(wm.dpy, cur);
    XFreePixmap(wm.dpy, cur_pix);
}

/* ---- painting -------------------------------------------------------------------------- */

static Picture alpha_picture(double a)
{
    XRenderColor c = { 0, 0, 0, (unsigned short)(CLAMP(a, 0, 1) * 0xFFFF) };
    return XRenderCreateSolidFill(wm.dpy, &c);
}

static double smooth(double t) { t = CLAMP(t, 0, 1); return t * t * (3 - 2 * t); }

static void fill(Rect r, double a, double red, double green, double blue)
{
    XRenderColor c = { (unsigned short)(red * a * 0xFFFF), (unsigned short)(green * a * 0xFFFF),
                       (unsigned short)(blue * a * 0xFFFF), (unsigned short)(a * 0xFFFF) };
    XRenderFillRectangle(wm.dpy, PictOpOver, buf, &c, r.x, r.y, r.w, r.h);
}

static Rect genie_bounds(Ghost *g)
{
    int x0 = MIN(g->g.x, g->to.x), y0 = MIN(g->g.y, g->to.y);
    int x1 = MAX(g->g.x + g->g.w, g->to.x + g->to.w), y1 = MAX(g->g.y + g->g.h, g->to.y + g->to.h);
    return (Rect){ x0, y0, x1 - x0, y1 - y0 };
}

static void paint_genie(Ghost *g, double t)
{
    Rect a = g->g, b = g->to;
    bool pour = !strcmp(wm.cfg.minimize_effect, "genie") && b.y > a.y + 40;
    if (!pour) {
        double s = smooth(t);
        Rect r = { a.x + (b.x - a.x) * s, a.y + (b.y - a.y) * s, MAX(1, a.w + (b.w - a.w) * s), MAX(1, a.h + (b.h - a.h) * s) };
        Picture m = alpha_picture(1 - 0.6 * s);
        scale_picture(g->pict, (double)a.w / r.w, (double)a.h / r.h, 0, 0, FilterBilinear);
        XRenderComposite(wm.dpy, PictOpOver, g->pict, m, buf, 0, 0, 0, 0, r.x, r.y, r.w, r.h);
        XRenderFreePicture(wm.dpy, m);
        return;
    }
    /* First the sides pinch towards the Dock, then the window pours down the
     * funnel they form. Drawn as thin horizontal strips. */
    double pinch = smooth(t / 0.45), pour_t = CLAMP((t - 0.28) / 0.72, 0, 1);
    pour_t = pour_t * pour_t * (1.6 - 0.6 * pour_t);
    double top = a.y + pour_t * (b.y - a.y), bot = a.y + a.h + pinch * (b.y + b.h - a.y - a.h);
    if (bot - top < 2) return;
    int step = 3;
    double sy = a.h / (bot - top);
    for (int y = (int)top; y < bot; y += step) {
        double u = smooth((y - a.y) / (double)(b.y - a.y)) * pinch;
        double l = a.x + (b.x - a.x) * u, r = a.x + a.w + (b.x + b.w - a.x - a.w) * u;
        int x = (int)floor(l), wd = MAX(1, (int)ceil(r) - x), h = MIN(step, (int)ceil(bot) - y);
        if (h < 1) break;
        scale_picture(g->pict, a.w / (r - l), sy, (x - l) * a.w / (r - l), MAX(0, y - top) * sy, FilterBilinear);
        XRenderComposite(wm.dpy, PictOpOver, g->pict, None, buf, 0, 0, 0, 0, x, y, wd, h);
    }
}

static void paint_ghosts(bool genies, XserverRegion region, gint64 now)
{
    for (GList *l = ghosts; l; l = l->next) {
        Ghost *g = l->data;
        bool genie = g->kind == G_GENIE_OUT || g->kind == G_GENIE_IN;
        if (genie != genies || g->kind == G_ZOOM || g->kind == G_CLOSE) continue;     /* painted at their window's height */
        double t = CLAMP((now - g->start) / g->dur, 0, 1);
        XFixesSetPictureClipRegion(wm.dpy, buf, 0, 0, region);
        if (genie) {
            g->to = icon_rect(g->icon_win, g->g);        /* the Dock may be making room */
            paint_genie(g, g->kind == G_GENIE_IN ? 1 - t : t);
            g->last = genie_bounds(g);
        } else if (g->kind == G_FADE) {
            Picture m = alpha_picture(g->opacity * (1 - t));
            scale_picture(g->pict, 1, 1, 0, 0, FilterNearest);
            XRenderComposite(wm.dpy, PictOpOver, g->pict, m, buf, 0, 0, 0, 0, g->g.x, g->g.y, g->g.w, g->g.h);
            XRenderFreePicture(wm.dpy, m);
        } else {
            int off = (int)(smooth(t) * g->g.h);
            XRenderComposite(wm.dpy, PictOpOver, g->pict, None, buf, 0, off, 0, 0, g->g.x, g->g.y, g->g.w, g->g.h - off);
        }
    }
}

static void step_ghosts(gint64 now)
{
    for (GList *l = ghosts, *n; l; l = n) {
        Ghost *g = l->data;
        n = l->next;
        damage_rect(g->last);
        if (now - g->start < g->dur) continue;
        if (g->kind == G_ZOOM) {
            /* fade the stretched picture off the real window, which has redrawn itself by now */
            g->kind = G_FADE;
            g->start = now;
            g->dur = 100000;
            Pixmap pm = XCreatePixmap(wm.dpy, wm.root, g->to.w, g->to.h, 32);
            Picture p = XRenderCreatePicture(wm.dpy, pm, argb32, 0, NULL);
            scale_picture(g->pict, (double)g->pw / g->to.w, (double)g->ph / g->to.h, g->ox, g->oy, FilterBilinear);
            XRenderComposite(wm.dpy, PictOpSrc, g->pict, None, p, 0, 0, 0, 0, 0, 0, g->to.w, g->to.h);
            XRenderFreePicture(wm.dpy, g->pict);
            XFreePixmap(wm.dpy, g->pix);
            g->pict = p;
            g->pix = pm;
            g->g = g->to;
            damage_rect(g->last);
        } else if (g->kind == G_GENIE_OUT) {
            Snap *s = g_new0(Snap, 1);
            *s = (Snap){ g->client, g->pix, g->pict, g->g };
            scale_picture(g->pict, 1, 1, 0, 0, FilterNearest);
            g->pix = None; g->pict = None;
            free_snap(take_snap(g->client));
            snaps = g_list_append(snaps, s);
            free_ghost(g);
        } else if (g->kind == G_GENIE_IN) {
            /* cover the real window for a moment while it redraws itself */
            GSourceFunc done = g->done;
            gpointer data = g->data;
            g->kind = G_FADE;
            g->start = now;
            g->dur = 160000;
            damage_rect(g->g);
            g->last = g->g;
            g->done = NULL;
            if (done) done(data);
        } else free_ghost(g);
    }
}

static void paint_root(XserverRegion region)
{
    XFixesSetPictureClipRegion(wm.dpy, buf, 0, 0, region);
    if (!root_tile) {
        unsigned long pm = 0;
        if (get_card(wm.root, A(_XROOTPMAP_ID), XA_PIXMAP, &pm) && pm) {
            XRenderPictureAttributes pa = { .repeat = RepeatNormal };
            Window r;
            int x, y;
            unsigned w, h, bw, depth = 0;
            if (XGetGeometry(wm.dpy, pm, &r, &x, &y, &w, &h, &bw, &depth) && (int)depth == DefaultDepth(wm.dpy, wm.screen))
                root_tile = XRenderCreatePicture(wm.dpy, pm, root_fmt, CPRepeat, &pa);
        }
        if (!root_tile) {
            XRenderColor c = { 0x2f2f, 0x5b5b, 0x9d9d, 0xffff };
            root_tile = XRenderCreateSolidFill(wm.dpy, &c);
        }
    }
    XRenderComposite(wm.dpy, PictOpSrc, root_tile, None, buf, 0, 0, 0, 0, 0, 0, wm.sw, wm.sh);
}

static XserverRegion rects_region(Rect *r, int n)
{
    XRectangle x[4];
    int k = 0;
    for (int i = 0; i < n; i++) if (r[i].w > 0 && r[i].h > 0) x[k++] = (XRectangle){ r[i].x, r[i].y, r[i].w, r[i].h };
    return XFixesCreateRegion(wm.dpy, x, k);
}

static void subtract_opaque(Win *w, XserverRegion region)
{
    if (w->opacity < 1 || w->sheet_start) return;
    XserverRegion o = None;
    if (!w->argb) {
        if (w->shaped) {
            o = XFixesCreateRegionFromWindow(wm.dpy, w->id, WindowRegionBounding);
            XFixesTranslateRegion(wm.dpy, o, w->g.x, w->g.y);
        } else o = rects_region(&w->g, 1);
    } else if (w->client && !w->client->argb && !w->shaped && !w->client->shaded) {
        Client *c = w->client;
        Rect r = { w->g.x + c->fl, w->g.y + c->ft, w->g.w - c->fl - c->fr, w->g.h - c->ft - c->fb };
        o = rects_region(&r, 1);
    }
    if (!o) return;
    XFixesSubtractRegion(wm.dpy, region, region, o);
    XFixesDestroyRegion(wm.dpy, o);
}

static void paint_window(Win *w, gint64 now)
{
    Client *c = w->client;
    int off = 0;
    bool sheet = c && c->sheet;
    XserverRegion clip = w->clip, inside = None;
    if (sheet) {
        Rect below = { w->g.x - 40, w->g.y, w->g.w + 80, w->g.h + 80 };
        if (w->sheet_start) {
            double t = (now - w->sheet_start) / 260000.0;
            if (t >= 1) w->sheet_start = 0;
            else off = (int)((1 - smooth(t)) * w->g.h);
            damage_rect(extents(w));
        }
        inside = rects_region(&below, 1);
        XFixesIntersectRegion(wm.dpy, clip, clip, inside);
        XFixesDestroyRegion(wm.dpy, inside);
    }
    if (w->shadow) {
        int k = c && c->decorated ? 1 : 0, q = 7;
        Rect hole[2] = { { w->g.x + q, w->g.y + k - off, w->g.w - 2 * q, w->g.h - 2 * k },
                         { w->g.x + k, w->g.y + q - off, w->g.w - 2 * k, w->g.h - 2 * q } };
        if (sheet) { hole[1].y -= q; hole[1].h += 2 * q; }
        XserverRegion h = rects_region(hole, 2), sc = XFixesCreateRegion(wm.dpy, NULL, 0);
        XFixesSubtractRegion(wm.dpy, sc, clip, h);
        XFixesSetPictureClipRegion(wm.dpy, buf, 0, 0, sc);
        if (w->opacity > 0.05) paint_shadow(w, -off);
        XFixesDestroyRegion(wm.dpy, h);
        XFixesDestroyRegion(wm.dpy, sc);
    }
    XFixesSetPictureClipRegion(wm.dpy, buf, 0, 0, clip);
    Picture mask = w->opacity < 1 ? alpha_picture(w->opacity) : None;
    XRenderComposite(wm.dpy, w->argb || mask ? PictOpOver : PictOpSrc, w->pict, mask, buf, 0, off, 0, 0,
                     w->g.x, w->g.y, w->g.w, w->g.h - off);
    if (mask) XRenderFreePicture(wm.dpy, mask);
    if (sheet)                                          /* the slot it slides out of */
        for (int i = 0; i < 7; i++) fill((Rect){ w->g.x, w->g.y + i, w->g.w, 1 }, 0.30 * pow(1 - i / 7.0, 1.6), 0, 0, 0);
}

/* A window shrunk into r. Below half size it is halved first: one bilinear step would skip lines of text. */
static void paint_shrunk(Win *w, Rect r, bool settled)
{
    Rect keep = w->g;
    if (w->shadow && w->opacity > 0.05) { w->g = r; paint_shadow(w, 0); w->g = keep; }
    Picture src = w->pict, half = None, mask = w->opacity < 1 ? alpha_picture(w->opacity) : None;
    Pixmap pm = None;
    int sw = keep.w, sh = keep.h;
    if (settled && r.w * 5 < keep.w * 3 && sw > 3 && sh > 3) {
        pm = XCreatePixmap(wm.dpy, wm.root, sw / 2, sh / 2, 32);
        half = XRenderCreatePicture(wm.dpy, pm, argb32, 0, NULL);
        scale_picture(src, sw / (double)(sw / 2), sh / (double)(sh / 2), 0, 0, FilterBilinear);
        XRenderComposite(wm.dpy, PictOpSrc, src, None, half, 0, 0, 0, 0, 0, 0, sw / 2, sh / 2);
        sw /= 2; sh /= 2;
        scale_picture(half, (double)sw / r.w, (double)sh / r.h, 0, 0, FilterBilinear);
    } else if (r.w == sw && r.h == sh) scale_picture(src, 1, 1, 0, 0, FilterNearest);
    else scale_picture(src, (double)sw / r.w, (double)sh / r.h, 0, 0, FilterBilinear);
    XRenderComposite(wm.dpy, PictOpOver, half ? half : src, mask, buf, 0, 0, 0, 0, r.x, r.y, r.w, r.h);
    scale_picture(src, 1, 1, 0, 0, FilterNearest);
    if (half) { XRenderFreePicture(wm.dpy, half); XFreePixmap(wm.dpy, pm); }
    if (mask) XRenderFreePicture(wm.dpy, mask);
}

static void paint_expose(XserverRegion full, gint64 now)
{
    double t = expose_progress(now);
    bool settled = !expose_moving(now);
    Rect r;
    paint_root(full);
    /* what stays where it is, then a shade over it, the windows, and last the menu bar, the Dock and menus */
    for (int pass = 0; pass < 3; pass++) {
        XFixesSetPictureClipRegion(wm.dpy, buf, 0, 0, full);
        if (pass == 1) fill((Rect){ 0, 0, wm.sw, wm.sh }, 0.38 * t, 0, 0, 0);
        for (GList *l = g_list_last(wins); l; l = l->prev) {
            Win *w = l->data;
            if (!w->mapped || w->input_only || w->opacity <= 0 || !ensure_pict(w)) continue;
            bool moves = w->client && expose_place(w->client, w->g, t, &r), top = !w->client || w->client->type == T_DOCK || w->client->type == T_NOTIFICATION;
            if ((moves ? 1 : top ? 2 : 0) != pass) continue;
            XFixesSetPictureClipRegion(wm.dpy, buf, 0, 0, full);
            if (moves) { paint_shrunk(w, r, settled); continue; }
            w->clip = XFixesCreateRegion(wm.dpy, NULL, 0);
            XFixesCopyRegion(wm.dpy, w->clip, full);
            paint_window(w, now);
            XFixesDestroyRegion(wm.dpy, w->clip);
            w->clip = None;
        }
    }
    Picture plate;
    Rect p;
    XFixesSetPictureClipRegion(wm.dpy, buf, 0, 0, full);
    if (settled && expose_hot(&r, &plate, &p)) {
        double cr = wm.cfg.accent->deep[0], cg = wm.cfg.accent->deep[1], cb = wm.cfg.accent->deep[2];
        int b = 4;
        fill(r, 0.12, cr, cg, cb);
        fill((Rect){ r.x - b, r.y - b, r.w + 2 * b, b }, 0.95, cr, cg, cb);
        fill((Rect){ r.x - b, r.y + r.h, r.w + 2 * b, b }, 0.95, cr, cg, cb);
        fill((Rect){ r.x - b, r.y, b, r.h }, 0.95, cr, cg, cb);
        fill((Rect){ r.x + r.w, r.y, b, r.h }, 0.95, cr, cg, cb);
        if (plate) XRenderComposite(wm.dpy, PictOpOver, plate, None, buf, 0, 0, 0, 0, p.x, p.y, p.w, p.h);
    }
}

static void paint(void)
{
    gint64 now = g_get_monotonic_time();
    XserverRegion region = damage_all, full;
    Rect bounds = dmg;
    damage_all = XFixesCreateRegion(wm.dpy, NULL, 0);
    has_dmg = false;
    XRectangle scr = { 0, 0, wm.sw, wm.sh };
    XserverRegion screen_r = XFixesCreateRegion(wm.dpy, &scr, 1);
    bool spread = expose_showing();
    if (spread) XFixesUnionRegion(wm.dpy, region, region, screen_r);     /* damage is reported where windows are, not where they show */
    XFixesIntersectRegion(wm.dpy, region, region, screen_r);
    XFixesDestroyRegion(wm.dpy, screen_r);
    full = XFixesCreateRegion(wm.dpy, NULL, 0);
    XFixesCopyRegion(wm.dpy, full, region);

    if (spread) paint_expose(full, now);
    /* front to back: note what can be seen of each window */
    for (GList *l = spread ? NULL : wins; l; l = l->next) {
        Win *w = l->data;
        w->clip = None;
        if (zoom_ghost(w->client)) continue;             /* its picture on the way is painted instead */
        if (!w->mapped || w->input_only || w->opacity <= 0 || !touches(extents(w), bounds) || !ensure_pict(w)) continue;
        w->clip = XFixesCreateRegion(wm.dpy, NULL, 0);
        XFixesCopyRegion(wm.dpy, w->clip, region);
        subtract_opaque(w, region);
    }
    if (!spread) paint_root(region);
    /* back to front: paint it */
    bool genied = !ghosts;
    for (GList *l = ghosts; l; l = l->next) ((Ghost *)l->data)->painted = false;
    for (GList *l = spread ? NULL : g_list_last(wins); l; l = l->prev) {
        Win *w = l->data;
        if (!genied && w->client && w->client->type == T_DOCK) { paint_ghosts(true, full, now); genied = true; }
        if (ghosts && w->mapped) paint_closing(w->id, full, now);
        Ghost *z = w->mapped ? zoom_ghost(w->client) : NULL;
        if (z) paint_zoom(z, w, full, now);
        if (!w->clip) continue;
        paint_window(w, now);
        XFixesDestroyRegion(wm.dpy, w->clip);
        w->clip = None;
    }
    if (!genied) paint_ghosts(true, full, now);
    if (ghosts) paint_ghosts(false, full, now);
    if (ghosts) paint_closing(None, full, now);
    if (has_preview) {
        XFixesSetPictureClipRegion(wm.dpy, buf, 0, 0, full);
        Rect r = preview;
        double cr = wm.cfg.accent->deep[0], cg = wm.cfg.accent->deep[1], cb = wm.cfg.accent->deep[2];
        fill(r, 0.28, cr, cg, cb);
        fill((Rect){ r.x, r.y, r.w, 2 }, 0.7, cr, cg, cb);
        fill((Rect){ r.x, r.y + r.h - 2, r.w, 2 }, 0.7, cr, cg, cb);
        fill((Rect){ r.x, r.y, 2, r.h }, 0.7, cr, cg, cb);
        fill((Rect){ r.x + r.w - 2, r.y, 2, r.h }, 0.7, cr, cg, cb);
    }

    if (p_pixmap) {
        p_pixmap(wm.dpy, overlay, buf_pix, ++present_serial, None, full, 0, 0, None, None, None, 2 /* copy */, 0, 0, 0, NULL, 0);
        in_flight = true;
        flight_start = now;
    } else {
        GC gc = XCreateGC(wm.dpy, overlay, 0, NULL);
        XFixesSetGCClipRegion(wm.dpy, gc, 0, 0, full);
        XCopyArea(wm.dpy, buf_pix, overlay, gc, 0, 0, wm.sw, wm.sh, 0, 0);
        XFreeGC(wm.dpy, gc);
    }
    XFixesDestroyRegion(wm.dpy, region);
    XFixesDestroyRegion(wm.dpy, full);
    last_paint = now;
    if (ghosts) step_ghosts(now);
    if (spread && expose_ended(now)) expose_finish();
    else if (spread && expose_moving(now)) comp_damage_all();
    XFlush(wm.dpy);
}

static gboolean paint_cb(gpointer d)
{
    (void)d;
    timer = 0;
    if (on && has_dmg) paint();
    if (in_flight && has_dmg && !timer) {                /* in case a completion is lost */
        timer = g_timeout_add(220, paint_cb, NULL);
    }
    return G_SOURCE_REMOVE;
}

/* ---- notifications from the rest of the window manager ------------------------------------ */

void comp_refresh_frame(Client *c)
{
    Win *w = on ? find(c->frame) : NULL;
    if (!w || !w->mapped) return;
    damage_rect(extents(w));
    classify(w);
    damage_rect(extents(w));
}

void comp_snap_preview(const Rect *r)
{
    if (!on) return;
    if (has_preview) damage_rect(preview);
    has_preview = r != NULL;
    if (r) { preview = *r; damage_rect(preview); }
}

static void make_buffer(void)
{
    if (buf) XRenderFreePicture(wm.dpy, buf);
    if (buf_pix) XFreePixmap(wm.dpy, buf_pix);
    buf_pix = XCreatePixmap(wm.dpy, wm.root, wm.sw, wm.sh, DefaultDepth(wm.dpy, wm.screen));
    XRenderPictureAttributes pa = { .subwindow_mode = IncludeInferiors };
    buf = XRenderCreatePicture(wm.dpy, buf_pix, root_fmt, CPSubwindowMode, &pa);
    XRRScreenResources *sr = XRRGetScreenResourcesCurrent(wm.dpy, wm.root);
    double best = 60;                                    /* pace the timer to the fastest screen */
    for (int i = 0; sr && i < sr->ncrtc; i++) {
        XRRCrtcInfo *ci = XRRGetCrtcInfo(wm.dpy, sr, sr->crtcs[i]);
        for (int j = 0; ci && ci->mode && j < sr->nmode; j++) {
            XRRModeInfo *m = &sr->modes[j];
            if (m->id == ci->mode && m->hTotal && m->vTotal) best = MAX(best, (double)m->dotClock / (m->hTotal * m->vTotal));
        }
        if (ci) XRRFreeCrtcInfo(ci);
    }
    if (sr) XRRFreeScreenResources(sr);
    frame_us = 1e6 / MIN(best, 240);
}

void comp_configure_screen(void)
{
    if (!on) return;
    make_buffer();
    comp_damage_all();
}

void comp_event(XEvent *e)
{
    Win *w;
    if (!on) return;
    switch (e->type) {
    case CreateNotify:
        if (e->xcreatewindow.parent == wm.root) add_win(e->xcreatewindow.window);
        return;
    case ConfigureNotify:
        if (e->xconfigure.event != wm.root || !(w = find(e->xconfigure.window))) return;
        {
            XConfigureEvent *c = &e->xconfigure;
            Rect n = { c->x, c->y, c->width + 2 * c->border_width, c->height + 2 * c->border_width };
            bool changed = memcmp(&n, &w->g, sizeof n) != 0;
            GList *at = g_list_find(wins, w);
            Window below = at && at->next ? ((Win *)at->next->data)->id : None;
            bool restacked = below != c->above;
            if (w->mapped && !w->input_only && (changed || restacked)) damage_rect(extents(w));
            if (n.w != w->g.w || n.h != w->g.h) drop_pixmap(w);
            w->g = n;
            if (restacked) {
                wins = g_list_delete_link(wins, at);
                Win *b = c->above ? find(c->above) : NULL;
                wins = b ? g_list_insert_before(wins, g_list_find(wins, b), w) : g_list_append(wins, w);
            }
            if (w->mapped && !w->input_only && (changed || restacked)) damage_rect(extents(w));
        }
        return;
    case MapNotify:
        if (e->xmap.event != wm.root || !(w = find(e->xmap.window)) || w->input_only) return;
        w->mapped = true;
        drop_pixmap(w);
        check_shape(w);
        classify(w);
        if (w->client && w->client->sheet && w->sheet_start) w->sheet_start = g_get_monotonic_time();
        damage_rect(extents(w));
        return;
    case UnmapNotify:
        if (e->xunmap.event != wm.root || !(w = find(e->xunmap.window)) || !w->mapped) return;
        damage_rect(extents(w));
        w->mapped = false;
        if (w->pop && w->pict && wm.cfg.animations) add_ghost(G_FADE, w, 140);
        drop_pixmap(w);
        return;
    case DestroyNotify:
        if ((w = find(e->xdestroywindow.window))) remove_win(w);
        return;
    case ReparentNotify:
        if (e->xreparent.event != wm.root) return;
        if (e->xreparent.parent == wm.root) add_win(e->xreparent.window);
        else if ((w = find(e->xreparent.window))) remove_win(w);
        return;
    case CirculateNotify:
        if ((w = find(e->xcirculate.window))) {
            wins = g_list_remove(wins, w);
            wins = e->xcirculate.place == PlaceOnTop ? g_list_prepend(wins, w) : g_list_append(wins, w);
            damage_rect(extents(w));
        }
        return;
    case PropertyNotify:
        if (e->xproperty.window == wm.root && e->xproperty.atom == A(_XROOTPMAP_ID)) {
            if (root_tile) XRenderFreePicture(wm.dpy, root_tile);
            root_tile = None;
            comp_damage_all();
        }
        return;
    case GenericEvent:
        if (p_pixmap && e->xcookie.extension == wm.present_op && XGetEventData(wm.dpy, &e->xcookie)) {
            if (e->xcookie.evtype == 1 && ((PresentComplete *)e->xcookie.data)->serial_number == present_serial) {
                in_flight = false;
                if (timer) { g_source_remove(timer); timer = 0; }
                if (has_dmg) schedule();
            }
            XFreeEventData(wm.dpy, &e->xcookie);
        }
        return;
    }
    if (e->type == wm.damage_ev + XDamageNotify) {
        XDamageNotifyEvent *d = (XDamageNotifyEvent *)e;
        int ox = 0, oy = 0;
        if (!(w = find(d->drawable))) {
            for (GList *l = wins; l && !w; l = l->next) if (((Win *)l->data)->inner == d->damage) w = l->data;
            if (w && w->client) { ox = w->client->fl; oy = w->client->ft; }
        }
        XserverRegion parts = XFixesCreateRegion(wm.dpy, NULL, 0);
        XDamageSubtract(wm.dpy, d->damage, None, parts);
        if (w && w->mapped) {
            XFixesTranslateRegion(wm.dpy, parts, w->g.x + ox, w->g.y + oy);
            XFixesUnionRegion(wm.dpy, damage_all, damage_all, parts);
            damage_bounds(w->g);
            schedule();
        }
        XFixesDestroyRegion(wm.dpy, parts);
    } else if (wm.shape_ev && e->type == wm.shape_ev + ShapeNotify) {
        XShapeEvent *s = (XShapeEvent *)e;
        if (s->kind == ShapeBounding && (w = find(s->window)) && w->mapped) {
            damage_rect(extents(w));
            check_shape(w);
            classify(w);
            drop_pixmap(w);
            damage_rect(extents(w));
        }
    }
}

/* ---- set-up ------------------------------------------------------------------------------------ */

bool comp_init(void)
{
    int ev, er, maj = 0, min = 2;
    if (!XCompositeQueryExtension(wm.dpy, &ev, &er) || !XCompositeQueryVersion(wm.dpy, &maj, &min) || (maj == 0 && min < 3)) return false;
    if (!XDamageQueryExtension(wm.dpy, &wm.damage_ev, &er) || !XFixesQueryExtension(wm.dpy, &ev, &er)) return false;
    XFixesQueryVersion(wm.dpy, &maj, &min);
    root_fmt = XRenderFindVisualFormat(wm.dpy, DefaultVisual(wm.dpy, wm.screen));
    a8 = XRenderFindStandardFormat(wm.dpy, PictStandardA8);
    argb32 = XRenderFindStandardFormat(wm.dpy, PictStandardARGB32);

    char name[24];
    g_snprintf(name, sizeof name, "_NET_WM_CM_S%d", wm.screen);
    Atom sel = XInternAtom(wm.dpy, name, False);
    if (XGetSelectionOwner(wm.dpy, sel)) { g_message("another compositor is running; not compositing"); return false; }

    trap_errors();
    XCompositeRedirectSubwindows(wm.dpy, wm.root, CompositeRedirectManual);
    if (untrap_errors()) { g_message("windows are already redirected; not compositing"); return false; }
    XSetSelectionOwner(wm.dpy, sel, wm.check, wm.last_time);

    overlay = XCompositeGetOverlayWindow(wm.dpy, wm.root);
    XserverRegion none = XFixesCreateRegion(wm.dpy, NULL, 0);
    XFixesSetWindowShapeRegion(wm.dpy, overlay, ShapeInput, 0, 0, none);      /* clicks fall through */
    XFixesDestroyRegion(wm.dpy, none);

    XRenderColor k = { 0, 0, 0, 0xFFFF };
    black = XRenderCreateSolidFill(wm.dpy, &k);
    shadows_init();
    make_buffer();
    present_init();
    damage_all = XFixesCreateRegion(wm.dpy, NULL, 0);
    on = true;

    Window r, p, *kids = NULL;
    unsigned n = 0;
    XGrabServer(wm.dpy);
    XQueryTree(wm.dpy, wm.root, &r, &p, &kids, &n);
    for (unsigned i = 0; i < n; i++) add_win(kids[i]);
    if (kids) XFree(kids);
    XUngrabServer(wm.dpy);
    comp_damage_all();
    return true;
}

void comp_finish(void)
{
    if (!on) return;
    on = false;
    XCompositeUnredirectSubwindows(wm.dpy, wm.root, CompositeRedirectManual);
    XCompositeReleaseOverlayWindow(wm.dpy, overlay);
}
