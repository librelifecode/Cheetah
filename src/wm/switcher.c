/* The window switcher: a translucent plate of icons. */
#include "wm.h"
#include <math.h>
#include <pango/pangocairo.h>
#include <string.h>

#define CELL 84
#define ICON 56
#define PAD 14
#define LABEL 26

static Window win;
static GList *items;
static int count, cur;
static int W, H;
static bool stay;               /* no key is held; Return, Escape or a click ends it */

bool switcher_active(void) { return win != None; }

static gint by_focus(gconstpointer a, gconstpointer b)
{
    unsigned x = ((const Client *)a)->focus_seq, y = ((const Client *)b)->focus_seq;
    return x > y ? -1 : x < y;
}

static void rounded(cairo_t *cr, double x, double y, double w, double h, double r)
{
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - r, y + r, r, -G_PI / 2, 0);
    cairo_arc(cr, x + w - r, y + h - r, r, 0, G_PI / 2);
    cairo_arc(cr, x + r, y + h - r, r, G_PI / 2, G_PI);
    cairo_arc(cr, x + r, y + r, r, G_PI, 3 * G_PI / 2);
    cairo_close_path(cr);
}

static void draw(void)
{
    bool argb = wm.composited;
    Visual *v = argb ? wm.argb_visual : DefaultVisual(wm.dpy, wm.screen);
    Pixmap pm = XCreatePixmap(wm.dpy, win, W, H, argb ? 32 : DefaultDepth(wm.dpy, wm.screen));
    cairo_surface_t *s = cairo_xlib_surface_create(wm.dpy, pm, v, W, H);
    cairo_t *cr = cairo_create(s);
    cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
    cairo_set_source_rgba(cr, 0, 0, 0, argb ? 0 : 1);
    cairo_paint(cr);
    cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
    rounded(cr, 0.5, 0.5, W - 1, H - 1, 18);
    cairo_set_source_rgba(cr, 0.93, 0.95, 0.98, argb ? 0.82 : 1);
    cairo_fill_preserve(cr);
    cairo_save(cr);
    cairo_clip(cr);
    cairo_set_source_rgba(cr, 1, 1, 1, 0.35);
    for (int y = 0; y < H; y += 4) cairo_rectangle(cr, 0, y, W, 2);
    cairo_fill(cr);
    cairo_restore(cr);
    rounded(cr, 0.5, 0.5, W - 1, H - 1, 18);
    cairo_set_source_rgba(cr, 0.3, 0.35, 0.45, 0.5);
    cairo_set_line_width(cr, 1);
    cairo_stroke(cr);

    int i = 0;
    Client *sel = NULL;
    for (GList *l = items; l; l = l->next, i++) {
        Client *c = l->data;
        double x = (W - count * CELL) / 2.0 + i * CELL, y = PAD;
        if (i == cur) {
            sel = c;
            rounded(cr, x + 2, y, CELL - 4, CELL - 8, 12);
            cairo_pattern_t *g = cairo_pattern_create_linear(0, y, 0, y + CELL - 8);
            if (wm.cfg.graphite) {
                cairo_pattern_add_color_stop_rgba(g, 0, 0.66, 0.70, 0.76, 0.9);
                cairo_pattern_add_color_stop_rgba(g, 1, 0.42, 0.47, 0.55, 0.9);
            } else {
                cairo_pattern_add_color_stop_rgba(g, 0, 0.55, 0.77, 0.98, 0.9);
                cairo_pattern_add_color_stop_rgba(g, 1, 0.16, 0.48, 0.90, 0.9);
            }
            cairo_set_source(cr, g);
            cairo_fill(cr);
            cairo_pattern_destroy(g);
        }
        double ix = x + (CELL - ICON) / 2.0, iy = y + (CELL - 8 - ICON) / 2.0;
        if (c->icon) {
            int iw = cairo_image_surface_get_width(c->icon), ih = cairo_image_surface_get_height(c->icon);
            double k = MIN((double)ICON / iw, (double)ICON / ih);
            cairo_save(cr);
            cairo_translate(cr, ix + (ICON - iw * k) / 2, iy + (ICON - ih * k) / 2);
            cairo_scale(cr, k, k);
            cairo_set_source_surface(cr, c->icon, 0, 0);
            cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BEST);
            cairo_paint_with_alpha(cr, c->iconic || c->app_hidden ? 0.5 : 1);
            cairo_restore(cr);
        } else {                                      /* no icon: a gel bead with an initial */
            cairo_surface_t *gel = frame_gel(ICON, 0.35, 0.6, 0.95);
            cairo_set_source_surface(cr, gel, ix, iy);
            cairo_paint(cr);
            cairo_surface_destroy(gel);
            const char *n = c->res_class ? c->res_class : c->title;
            char buf[8] = { 0 };
            g_unichar_to_utf8(g_unichar_toupper(g_utf8_get_char(n && *n ? n : "?")), buf);
            PangoLayout *pl = pango_cairo_create_layout(cr);
            PangoFontDescription *fd = pango_font_description_from_string("DejaVu Sans Bold 18");
            pango_layout_set_font_description(pl, fd);
            pango_layout_set_text(pl, buf, -1);
            int tw, th;
            pango_layout_get_pixel_size(pl, &tw, &th);
            cairo_set_source_rgb(cr, 1, 1, 1);
            cairo_move_to(cr, ix + (ICON - tw) / 2.0, iy + (ICON - th) / 2.0);
            pango_cairo_show_layout(cr, pl);
            pango_font_description_free(fd);
            g_object_unref(pl);
        }
    }
    if (sel) {
        PangoLayout *pl = pango_cairo_create_layout(cr);
        PangoFontDescription *fd = pango_font_description_from_string(wm.cfg.font);
        pango_font_description_set_weight(fd, PANGO_WEIGHT_BOLD);
        pango_layout_set_font_description(pl, fd);
        pango_layout_set_text(pl, *sel->title ? sel->title : sel->res_class ? sel->res_class : "", -1);
        pango_layout_set_width(pl, (W - 2 * PAD) * PANGO_SCALE);
        pango_layout_set_ellipsize(pl, PANGO_ELLIPSIZE_MIDDLE);
        pango_layout_set_alignment(pl, PANGO_ALIGN_CENTER);
        cairo_set_source_rgb(cr, 0.1, 0.12, 0.18);
        cairo_move_to(cr, PAD, H - LABEL - 2);
        pango_cairo_show_layout(cr, pl);
        pango_font_description_free(fd);
        g_object_unref(pl);
    }
    cairo_destroy(cr);
    cairo_surface_destroy(s);
    XSetWindowBackgroundPixmap(wm.dpy, win, pm);
    XClearWindow(wm.dpy, win);
    XFreePixmap(wm.dpy, pm);
}

static void open_plate(bool same)
{
    Client *f = wm.focus;
    for (GList *l = wm.clients; l; l = l->next) {
        Client *c = l->data;
        if (c->type == T_DOCK || c->type == T_DESKTOP || c->type == T_SPLASH || c->type == T_NOTIFICATION) continue;
        if (c->skip_taskbar || c->sheet || (c->parent && c->type == T_DIALOG)) continue;
        if (c->desktop != ALL_DESKTOPS && c->desktop != wm.desktop) continue;
        if (same && f && !client_same_app(c, f)) continue;
        items = g_list_prepend(items, c);
        count++;
    }
    items = g_list_sort(items, by_focus);
    if (!count) return;
    if (XGrabKeyboard(wm.dpy, wm.root, False, GrabModeAsync, GrabModeAsync, wm.last_time) != GrabSuccess) {
        g_clear_pointer(&items, g_list_free);
        count = 0;
        return;
    }
    Window r, ch;
    int px = 0, py = 0, a, b;
    unsigned m;
    XQueryPointer(wm.dpy, wm.root, &r, &ch, &px, &py, &a, &b, &m);
    Rect mr = monitor_at(px, py)->r;
    while (count * CELL + 2 * PAD > mr.w && count > 1) { items = g_list_delete_link(items, g_list_last(items)); count--; }
    W = MAX(count * CELL + 2 * PAD, 240);
    H = CELL + LABEL + PAD;
    XSetWindowAttributes at = { .override_redirect = True, .border_pixel = 0, .background_pixel = 0,
        .colormap = wm.composited ? wm.argb_cmap : DefaultColormap(wm.dpy, wm.screen) };
    win = XCreateWindow(wm.dpy, wm.root, mr.x + (mr.w - W) / 2, mr.y + (mr.h - H) / 2, W, H, 0,
                        wm.composited ? 32 : DefaultDepth(wm.dpy, wm.screen), InputOutput,
                        wm.composited ? wm.argb_visual : DefaultVisual(wm.dpy, wm.screen),
                        CWOverrideRedirect | CWBorderPixel | CWBackPixel | CWColormap, &at);
    long t = A(_NET_WM_WINDOW_TYPE_NOTIFICATION);
    set_card(win, A(_NET_WM_WINDOW_TYPE), XA_ATOM, &t, 1);
    cur = 0;
}

void switcher_step(int dir, bool same_app)
{
    bool fresh = !win;
    if (fresh) { stay = false; open_plate(same_app); }
    if (!win) return;
    /* the first step skips the window you are already in */
    bool on_desktop = !wm.focus || wm.focus->type == T_DESKTOP;
    if (!(fresh && on_desktop && dir > 0)) cur = (cur + dir + count) % count;
    draw();
    if (fresh) {
        XMapRaised(wm.dpy, win);
        /* the modifier may already be up after a quick tap */
        char keys[32];
        XQueryKeymap(wm.dpy, keys);
        XModifierKeymap *m = XGetModifierMapping(wm.dpy);
        bool held = false;
        for (int i = 3; i < 8; i++)
            for (int j = 0; j < m->max_keypermod; j++) {
                KeyCode k = m->modifiermap[i * m->max_keypermod + j];
                if (k && !(wm.numlock & (1u << i)) && keys[k / 8] & (1 << (k % 8))) held = true;
            }
        XFreeModifiermap(m);
        if (!held) switcher_commit();
    }
}

void switcher_stay(bool same_app)
{
    if (win) return;
    open_plate(same_app);
    if (!win) return;
    stay = true;
    draw();
    XMapRaised(wm.dpy, win);
}

bool switcher_held(void) { return !stay; }

static void close_plate(void)
{
    XUngrabKeyboard(wm.dpy, CurrentTime);
    if (win) XDestroyWindow(wm.dpy, win);
    win = None;
    g_clear_pointer(&items, g_list_free);
    count = 0;
}

void switcher_cancel(void) { close_plate(); }

void switcher_commit(void)
{
    Client *c = g_list_nth_data(items, cur);
    bool ok = c && g_list_find(wm.clients, c);        /* it may have closed meanwhile */
    close_plate();
    if (ok) client_activate(c, wm.last_time);
}
