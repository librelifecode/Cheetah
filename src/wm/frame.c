/* Aqua window frames: pinstriped title bar, gel buttons, toolbar pill. */
#include "wm.h"
#include <math.h>
#include <pango/pangocairo.h>
#include <string.h>

#define GEL 14
#define GEL_X 8
#define GEL_STEP 21
#define PILL_W 20
#define PILL_H 9

/* A glass bead: dark rim, body lit from below, specular cap on top. */
cairo_surface_t *frame_gel(int size, double r, double g, double b)
{
    cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, size, size + 1);
    cairo_t *cr = cairo_create(s);
    double R = size / 2.0 - 0.75, c = size / 2.0;
    cairo_pattern_t *p;

    cairo_arc(cr, c, c + 0.75, R + 0.25, 0, 2 * G_PI);              /* light catching the lower lip */
    cairo_set_source_rgba(cr, 1, 1, 1, 0.75);
    cairo_fill(cr);

    cairo_arc(cr, c, c, R, 0, 2 * G_PI);
    p = cairo_pattern_create_linear(0, 0, 0, size);
    cairo_pattern_add_color_stop_rgb(p, 0, r * 0.50, g * 0.50, b * 0.50);
    cairo_pattern_add_color_stop_rgb(p, 0.45, r * 0.86, g * 0.86, b * 0.86);
    cairo_pattern_add_color_stop_rgb(p, 1, MIN(1, r * 1.05 + .12), MIN(1, g * 1.05 + .12), MIN(1, b * 1.05 + .12));
    cairo_set_source(cr, p);
    cairo_fill_preserve(cr);
    cairo_pattern_destroy(p);

    p = cairo_pattern_create_radial(c, size * 0.88, 0, c, size * 0.80, size * 0.58);     /* inner glow */
    cairo_pattern_add_color_stop_rgba(p, 0, MIN(1, r + .55), MIN(1, g + .55), MIN(1, b + .55), 0.95);
    cairo_pattern_add_color_stop_rgba(p, 1, r, g, b, 0);
    cairo_set_source(cr, p);
    cairo_fill_preserve(cr);
    cairo_pattern_destroy(p);

    cairo_set_source_rgba(cr, r * 0.28, g * 0.28, b * 0.28, 0.75);                       /* rim */
    cairo_set_line_width(cr, MAX(1.0, size / 16.0));
    cairo_stroke(cr);

    cairo_save(cr);                                                                      /* cap */
    cairo_translate(cr, c, size * 0.27);
    cairo_scale(cr, size * 0.30, size * 0.17);
    cairo_arc(cr, 0, 0, 1, 0, 2 * G_PI);
    cairo_restore(cr);
    p = cairo_pattern_create_linear(0, size * 0.09, 0, size * 0.46);
    cairo_pattern_add_color_stop_rgba(p, 0, 1, 1, 1, 0.95);
    cairo_pattern_add_color_stop_rgba(p, 1, 1, 1, 1, 0.10);
    cairo_set_source(cr, p);
    cairo_fill(cr);
    cairo_pattern_destroy(p);
    cairo_destroy(cr);
    return s;
}

static cairo_surface_t *bead(int which)
{
    /* 0 red, 1 amber, 2 green, 3 graphite, 4 clear */
    static cairo_surface_t *cache[5];
    static const double rgb[5][3] = { { 0.98, 0.33, 0.28 }, { 0.99, 0.72, 0.18 }, { 0.34, 0.78, 0.26 },
                                      { 0.56, 0.61, 0.70 }, { 0.84, 0.85, 0.87 } };
    if (!cache[which]) cache[which] = frame_gel(GEL, rgb[which][0], rgb[which][1], rgb[which][2]);
    return cache[which];
}

static bool enabled(Client *c, int b)
{
    return b == BTN_CLOSE ? c->can_close : b == BTN_MIN ? c->can_min : c->can_zoom;
}

static void glyph(cairo_t *cr, int b, double x, double y, bool dot)
{
    double cx = x + GEL / 2.0, cy = y + GEL / 2.0;
    cairo_set_source_rgba(cr, 0.12, 0.05, 0.05, 0.72);
    cairo_set_line_width(cr, 1.6);
    if (dot) {
        cairo_arc(cr, cx, cy, 2.2, 0, 2 * G_PI);
        cairo_fill(cr);
        return;
    }
    if (b == BTN_CLOSE) {
        cairo_move_to(cr, cx - 2.5, cy - 2.5); cairo_line_to(cr, cx + 2.5, cy + 2.5);
        cairo_move_to(cr, cx + 2.5, cy - 2.5); cairo_line_to(cr, cx - 2.5, cy + 2.5);
    } else {
        cairo_move_to(cr, cx - 3.5, cy); cairo_line_to(cr, cx + 3.5, cy);
        if (b == BTN_ZOOM) { cairo_move_to(cr, cx, cy - 3.5); cairo_line_to(cr, cx, cy + 3.5); }
    }
    cairo_stroke(cr);
}

static void draw_pill(cairo_t *cr, double x, double y, bool active, bool down)
{
    double r = PILL_H / 2.0;
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + PILL_W - r, y + r, r - 0.5, -G_PI / 2, G_PI / 2);
    cairo_arc(cr, x + r, y + r, r - 0.5, G_PI / 2, 3 * G_PI / 2);
    cairo_close_path(cr);
    cairo_pattern_t *p = cairo_pattern_create_linear(0, y, 0, y + PILL_H);
    double k = (down ? 0.75 : 1) * (wm.cfg.dark ? 0.5 : 1);
    cairo_pattern_add_color_stop_rgb(p, 0, 0.99 * k, 0.99 * k, 0.99 * k);
    cairo_pattern_add_color_stop_rgb(p, 0.5, 0.86 * k, 0.86 * k, 0.88 * k);
    cairo_pattern_add_color_stop_rgb(p, 1, 0.98 * k, 0.98 * k, 0.98 * k);
    cairo_set_source(cr, p);
    cairo_fill_preserve(cr);
    cairo_pattern_destroy(p);
    cairo_set_source_rgba(cr, 0.25, 0.25, 0.28, active ? 0.8 : 0.4);
    cairo_set_line_width(cr, 1);
    cairo_stroke(cr);
}

Button_ frame_hit(Client *c, int x, int y)
{
    if (!c->decorated || y < 2 || y >= c->ft - 1) return BTN_NONE;
    for (int i = 0; i < 3; i++) {
        int bx = GEL_X + i * GEL_STEP;
        if (x >= bx - 3 && x < bx + GEL + 3) return enabled(c, i) ? (Button_)i : BTN_NONE;
    }
    int fw = c->g.w + c->fl + c->fr;
    if (c->pill && x >= fw - 8 - PILL_W - 2 && x < fw - 6) return BTN_PILL;
    return BTN_NONE;
}

void frame_draw(Client *c)
{
    if (!c->decorated || !c->frame) return;
    int w = c->g.w + c->fl + c->fr, h = c->ft;
    XWindowAttributes a;
    if (!XGetWindowAttributes(wm.dpy, c->frame, &a)) return;
    bool argb = a.depth == 32, active = c == wm.focus;
    if (active == false && wm.focus)                 /* a window stays lit while its sheet has focus */
        for (Client *q = wm.focus; q->sheet && q->parent; q = q->parent)
            if (q->parent == c) active = true;
    if (c->title_pix && (c->title_pw != w || c->title_ph != h)) { XFreePixmap(wm.dpy, c->title_pix); c->title_pix = None; }
    if (!c->title_pix) c->title_pix = XCreatePixmap(wm.dpy, c->frame, w, h, a.depth);
    c->title_pw = w;
    c->title_ph = h;

    cairo_surface_t *s = cairo_xlib_surface_create(wm.dpy, c->title_pix, a.visual, w, h);
    cairo_t *cr = cairo_create(s);
    cairo_push_group(cr);

    /* rounded shoulders */
    double r = c->max_v && c->max_h ? 0 : 6;
    cairo_new_path(cr);
    cairo_move_to(cr, 0, h);
    cairo_line_to(cr, 0, r);
    if (r > 0) cairo_arc(cr, r, r, r, G_PI, 1.5 * G_PI);
    cairo_line_to(cr, w - r, 0);
    if (r > 0) cairo_arc(cr, w - r, r, r, 1.5 * G_PI, 2 * G_PI);
    cairo_line_to(cr, w, h);
    cairo_close_path(cr);
    cairo_path_t *shape = cairo_copy_path(cr);
    cairo_clip(cr);

    double alpha = active || !argb ? 1.0 : 0.88;
    cairo_pattern_t *p = cairo_pattern_create_linear(0, 0, 0, h);
    bool dark = wm.cfg.dark;
    if (dark && active) {                                                 /* brushed graphite at night */
        cairo_pattern_add_color_stop_rgba(p, 0.00, 0.330, 0.335, 0.350, alpha);
        cairo_pattern_add_color_stop_rgba(p, 0.45, 0.250, 0.255, 0.270, alpha);
        cairo_pattern_add_color_stop_rgba(p, 0.50, 0.215, 0.220, 0.235, alpha);
        cairo_pattern_add_color_stop_rgba(p, 1.00, 0.255, 0.260, 0.275, alpha);
    } else if (dark) {
        cairo_pattern_add_color_stop_rgba(p, 0, 0.255, 0.258, 0.270, alpha);
        cairo_pattern_add_color_stop_rgba(p, 1, 0.215, 0.218, 0.230, alpha);
    } else if (active) {
        cairo_pattern_add_color_stop_rgba(p, 0.00, 0.985, 0.985, 0.985, alpha);
        cairo_pattern_add_color_stop_rgba(p, 0.45, 0.905, 0.905, 0.910, alpha);
        cairo_pattern_add_color_stop_rgba(p, 0.50, 0.870, 0.870, 0.878, alpha);
        cairo_pattern_add_color_stop_rgba(p, 1.00, 0.950, 0.950, 0.955, alpha);
    } else {
        cairo_pattern_add_color_stop_rgba(p, 0, 0.98, 0.98, 0.98, alpha);
        cairo_pattern_add_color_stop_rgba(p, 1, 0.93, 0.93, 0.935, alpha);
    }
    cairo_set_source(cr, p);
    cairo_paint(cr);
    cairo_pattern_destroy(p);
    double shine = dark ? (active ? 0.05 : 0.035) : active ? 0.50 : 0.42;
    cairo_set_source_rgba(cr, 1, 1, 1, wm.cfg.pinstripes ? shine : shine / 2);      /* pinstripes, or as light without them */
    if (!wm.cfg.pinstripes) cairo_rectangle(cr, 0, 0, w, h);
    else for (int y = 1; y < h; y += 4) cairo_rectangle(cr, 0, y, w, 2);
    cairo_fill(cr);
    cairo_set_source_rgba(cr, 0, 0, 0, dark ? 0.7 : active ? 0.40 : 0.20);
    cairo_rectangle(cr, 0, h - 1, w, 1);
    cairo_fill(cr);
    cairo_append_path(cr, shape);
    cairo_set_source_rgba(cr, 0, 0, 0, dark ? 0.75 : active ? 0.42 : 0.24);
    cairo_set_line_width(cr, 1);
    cairo_stroke(cr);
    cairo_path_destroy(shape);

    for (int i = 0; i < 3; i++) {
        double x = GEL_X + i * GEL_STEP, y = 3.5;
        bool on = enabled(c, i), lit = on && (active || c->hover);
        cairo_set_source_surface(cr, bead(!lit ? 4 : wm.cfg.graphite ? 3 : i), x, floor(y));
        cairo_paint_with_alpha(cr, lit ? 1 : active ? 0.75 : 0.65);
        if (c->pressed == (Button_)i && c->hot == (Button_)i) {
            cairo_arc(cr, x + GEL / 2.0, floor(y) + GEL / 2.0, GEL / 2.0 - 0.5, 0, 2 * G_PI);
            cairo_set_source_rgba(cr, 0, 0, 0, 0.35);
            cairo_fill(cr);
        }
        if (on && (c->hover || (i == BTN_CLOSE && c->modified)))
            glyph(cr, i, x, floor(y), i == BTN_CLOSE && c->modified && !c->hover);
    }
    if (c->pill) draw_pill(cr, w - 8 - PILL_W, 6.5, active, c->pressed == BTN_PILL && c->hot == BTN_PILL);

    int left = GEL_X + 2 * GEL_STEP + GEL + 10, right = c->pill ? PILL_W + 18 : 10;
    int room = w - left - right;
    if (room > 20 && *c->title) {
        PangoLayout *pl = pango_cairo_create_layout(cr);
        PangoFontDescription *fd = pango_font_description_from_string(wm.cfg.font);
        pango_layout_set_font_description(pl, fd);
        pango_layout_set_text(pl, c->title, -1);
        pango_layout_set_single_paragraph_mode(pl, TRUE);
        int tw, th;
        pango_layout_get_pixel_size(pl, &tw, &th);
        if (tw > room) {
            pango_layout_set_width(pl, room * PANGO_SCALE);
            pango_layout_set_ellipsize(pl, PANGO_ELLIPSIZE_MIDDLE);
            tw = room;
        }
        int x = CLAMP((w - tw) / 2, left, w - right - tw), y = (h - th) / 2;
        if (dark) cairo_set_source_rgba(cr, 0, 0, 0, 0.6);
        else cairo_set_source_rgba(cr, 1, 1, 1, 0.8);
        cairo_move_to(cr, x, y + (dark ? -1 : 1));
        pango_cairo_show_layout(cr, pl);
        if (dark) cairo_set_source_rgba(cr, 0.93, 0.93, 0.95, active ? 1 : 0.5);
        else if (active) cairo_set_source_rgb(cr, 0, 0, 0);
        else cairo_set_source_rgba(cr, 0, 0, 0, 0.45);
        cairo_move_to(cr, x, y);
        pango_cairo_show_layout(cr, pl);
        pango_font_description_free(fd);
        g_object_unref(pl);
    }

    cairo_pop_group_to_source(cr);
    cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
    cairo_paint(cr);
    cairo_destroy(cr);
    cairo_surface_destroy(s);
    frame_expose(c);
}

void frame_expose(Client *c)
{
    if (!c->decorated || !c->title_pix) return;
    GC gc = XCreateGC(wm.dpy, c->frame, 0, NULL);
    XCopyArea(wm.dpy, c->title_pix, c->frame, gc, 0, 0, c->title_pw, c->title_ph, 0, 0);
    XFreeGC(wm.dpy, gc);
}

void frame_free(Client *c)
{
    if (c->title_pix) XFreePixmap(wm.dpy, c->title_pix);
    c->title_pix = None;
}
