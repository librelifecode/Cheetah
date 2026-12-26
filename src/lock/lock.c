/* cheetah-lock: the lock screen and the screen saver.
 *
 *   cheetah-lock                      lock now
 *   cheetah-lock --saver [--no-lock]  screen saver; asks for the password on waking unless --no-lock
 *   cheetah-lock --preview XID STYLE  draw a saver inside a window (System Preferences)
 *   cheetah-lock --check              can passwords be checked on this computer?
 *
 * Prints "ready" when the screen is covered. SIGUSR1 opens the screen, for
 * "loginctl unlock-session". Ends with status 0 only after a proper unlock. */
#define _GNU_SOURCE
#include <X11/XKBlib.h>
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/cursorfont.h>
#include <X11/extensions/Xrandr.h>
#include <X11/keysym.h>
#include <X11/XF86keysym.h>
#include <cairo-xlib.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <glib.h>
#include <math.h>
#include <pango/pangocairo.h>
#include <poll.h>
#include <pwd.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

/* ---- PAM, loaded by hand so that building needs no extra headers -------------- */

typedef struct pam_handle pam_handle_t;
struct pam_message { int msg_style; const char *msg; };
struct pam_response { char *resp; int resp_retcode; };
struct pam_conv { int (*conv)(int, const struct pam_message **, struct pam_response **, void *); void *appdata_ptr; };
enum { P_SUCCESS = 0, P_BUF_ERR = 5, P_CONV_ERR = 19, P_ECHO_OFF = 1, P_ECHO_ON = 2, P_ERROR = 3, P_INFO = 4, P_REFRESH_CRED = 0x10 };
static int (*p_start)(const char *, const char *, const struct pam_conv *, pam_handle_t **);
static int (*p_auth)(pam_handle_t *, int);
static int (*p_setcred)(pam_handle_t *, int);
static int (*p_end)(pam_handle_t *, int);

static const char *service(void)
{
    static const char *names[] = { "cheetah-lock", "light-locker", "xscreensaver", "i3lock", "login" };
    static char path[64];
    for (unsigned i = 0; i < G_N_ELEMENTS(names); i++) {
        snprintf(path, sizeof path, "/etc/pam.d/%s", names[i]);
        if (!access(path, R_OK)) return names[i];
        snprintf(path, sizeof path, "/usr/lib/pam.d/%s", names[i]);
        if (!access(path, R_OK)) return names[i];
    }
    return NULL;
}

static bool pam_load(void)
{
    void *h = dlopen("libpam.so.0", RTLD_NOW | RTLD_GLOBAL);
    if (!h) { fprintf(stderr, "cheetah-lock: %s\n", dlerror()); return false; }
    *(void **)&p_start = dlsym(h, "pam_start");
    *(void **)&p_auth = dlsym(h, "pam_authenticate");
    *(void **)&p_setcred = dlsym(h, "pam_setcred");
    *(void **)&p_end = dlsym(h, "pam_end");
    if (!p_start || !p_auth || !p_setcred || !p_end) { fprintf(stderr, "cheetah-lock: libpam is incomplete\n"); return false; }
    if (!service()) { fprintf(stderr, "cheetah-lock: no PAM service to check passwords with\n"); return false; }
    return true;
}

static char *pw;                                      /* the typed password; its page never reaches the disk */
static size_t pw_len;
enum { PW_MAX = 512 };

static int answer(int n, const struct pam_message **m, struct pam_response **out, void *data)
{
    int fd = *(int *)data;
    struct pam_response *r = calloc(n > 0 ? n : 1, sizeof *r);
    if (!r) return P_BUF_ERR;
    for (int i = 0; i < n; i++) {
        if (m[i]->msg_style == P_ECHO_OFF) r[i].resp = strdup(pw);
        else if (m[i]->msg_style == P_ECHO_ON) r[i].resp = strdup(g_get_user_name());
        else if (m[i]->msg) {
            char line[256];
            int k = snprintf(line, sizeof line, "M%.200s\n", m[i]->msg);
            if (write(fd, line, MIN(k, (int)sizeof line - 1)) < 0) { /* the parent went away */ }
        }
    }
    *out = r;
    return P_SUCCESS;
}

/* PAM may wait on purpose after a wrong password, so it runs in a child. */
static pid_t check_password(int *fd)
{
    int p[2];
    if (pipe2(p, O_CLOEXEC)) return -1;
    pid_t c = fork();
    if (c == 0) {
        signal(SIGTERM, SIG_DFL);
        signal(SIGCHLD, SIG_DFL);
        pam_handle_t *h = NULL;
        struct pam_conv conv = { answer, &p[1] };
        struct passwd *me = getpwuid(getuid());
        int rc = me ? p_start(service(), me->pw_name, &conv, &h) : -1;
        if (rc == P_SUCCESS) {
            rc = p_auth(h, 0);
            if (rc == P_SUCCESS) p_setcred(h, P_REFRESH_CRED);
            p_end(h, rc);
        }
        explicit_bzero(pw, PW_MAX);
        if (write(p[1], rc == P_SUCCESS ? "Y\n" : "N\n", 2) < 0) _exit(2);
        _exit(0);
    }
    close(p[1]);
    if (c < 0) { close(p[0]); return -1; }
    fcntl(p[0], F_SETFL, O_NONBLOCK);
    *fd = p[0];
    return c;
}

/* ---- state ---------------------------------------------------------------------- */

typedef struct { int x, y, w, h; } Rect;
static Display *dpy;
#include "../accent.h"

static int scr, W, H;
static Window root, win;
static Pixmap back;
static cairo_surface_t *back_s, *win_s;
static cairo_t *cr;                                   /* draws on the back buffer */
static GC gc;
static Rect dirty[128];
static int n_dirty;
static double U;                                      /* one "point" on a 1080-line screen */
static Rect mon[16];
static int n_mon;
static char *style, *real_name;
static bool graphite, pinstripes = true, h24;
static const Accent *accent = &accents[0];
static cairo_surface_t *face;

static bool dialog;                                   /* is the password panel up? */
static Rect panel, b_ok, b_switch;
static double shake_t = -1;
static char note[256];
static bool busy, can_switch, caps;
static char group[16];
static double last_key;
static int pressed;                                   /* 1 OK, 2 switch */

static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec / 1e9; }
static double rnd(double a, double b) { return a + (b - a) * (random() / (double)RAND_MAX); }
static void mark(double x, double y, double w, double h)
{
    if (n_dirty >= (int)G_N_ELEMENTS(dirty)) { dirty[0] = (Rect){ 0, 0, W, H }; n_dirty = 1; return; }
    dirty[n_dirty++] = (Rect){ (int)floor(x) - 1, (int)floor(y) - 1, (int)ceil(w) + 3, (int)ceil(h) + 3 };
}

/* ---- the savers ------------------------------------------------------------------ */

static void backdrop(cairo_t *c)
{
    cairo_pattern_t *g = cairo_pattern_create_linear(0, 0, 0, H);
    if (graphite) { cairo_pattern_add_color_stop_rgb(g, 0, .05, .06, .07); cairo_pattern_add_color_stop_rgb(g, 1, .16, .18, .21); }
    else if (accent == &accents[0]) { cairo_pattern_add_color_stop_rgb(g, 0, .01, .03, .10); cairo_pattern_add_color_stop_rgb(g, 1, .04, .13, .32); }
    else { const double *d = accent->deep; cairo_pattern_add_color_stop_rgb(g, 0, d[0] * .09, d[1] * .09, d[2] * .09); cairo_pattern_add_color_stop_rgb(g, 1, d[0] * .34, d[1] * .34, d[2] * .34); }
    cairo_set_source(c, g);
    cairo_paint(c);
    cairo_pattern_destroy(g);
}

static void paw(cairo_t *c, double r)                 /* one print of radius r, toes up */
{
    static const double toe[4][5] = { { -.62, -.12, .17, .25, -.45 }, { -.24, -.52, .18, .28, -.12 }, { .24, -.52, .18, .28, .12 }, { .62, -.12, .17, .25, .45 } };
    for (int i = 0; i < 4; i++) {
        cairo_save(c);
        cairo_translate(c, toe[i][0] * r, toe[i][1] * r);
        cairo_rotate(c, toe[i][4]);
        cairo_scale(c, toe[i][2] * r, toe[i][3] * r);
        cairo_arc(c, 0, 0, 1, 0, 2 * M_PI);
        cairo_restore(c);
        cairo_fill(c);
    }
    cairo_move_to(c, 0, .02 * r);
    cairo_curve_to(c, .30 * r, .02 * r, .36 * r, .30 * r, .52 * r, .48 * r);
    cairo_curve_to(c, .66 * r, .70 * r, .42 * r, .86 * r, .20 * r, .78 * r);
    cairo_curve_to(c, .08 * r, .74 * r, -.08 * r, .74 * r, -.20 * r, .78 * r);
    cairo_curve_to(c, -.42 * r, .86 * r, -.66 * r, .70 * r, -.52 * r, .48 * r);
    cairo_curve_to(c, -.36 * r, .30 * r, -.30 * r, .02 * r, 0, .02 * r);
    cairo_fill(c);
}

typedef struct { double x, y, a, born; int hue; } Print;
static Print prints[96];
static int n_prints;
typedef struct { double x, y, a, next, turn; int side, hue; } Cat;
static Cat cats[4];
static cairo_surface_t *bg_s;

static void need_bg(void)
{
    if (bg_s) return;
    bg_s = cairo_surface_create_similar(back_s, CAIRO_CONTENT_COLOR, W, H);
    cairo_t *c = cairo_create(bg_s);
    backdrop(c);
    cairo_destroy(c);
}

static void saver_paws(double t, bool first)
{
    need_bg();
    int nc = W > H * 2 ? 4 : 2;
    double R = 30 * U;
    if (first) {
        n_prints = 0;
        for (int i = 0; i < 4; i++) cats[i] = (Cat){ rnd(.1, .9) * W, rnd(.1, .9) * H, rnd(0, 2 * M_PI), t + i * .7, 0, 0, i };
        cairo_set_source_surface(cr, bg_s, 0, 0); cairo_paint(cr); mark(0, 0, W, H);
    }
    for (int i = 0; i < nc; i++) {
        Cat *k = &cats[i];
        if (t < k->next) continue;
        k->next = t + .42;
        k->turn = k->turn * .8 + rnd(-.16, .16);
        k->a += k->turn;
        k->x += cos(k->a) * 62 * U; k->y += sin(k->a) * 62 * U;
        if (k->x < -60 * U || k->x > W + 60 * U || k->y < -60 * U || k->y > H + 60 * U) {   /* walks in again, heading for the middle */
            double e = rnd(0, 2 * M_PI);
            k->x = CLAMP(W / 2 + cos(e) * W, -50 * U, W + 50 * U); k->y = CLAMP(H / 2 + sin(e) * H, -50 * U, H + 50 * U);
            k->a = atan2(H / 2 + rnd(-.3, .3) * H - k->y, W / 2 + rnd(-.3, .3) * W - k->x); k->turn = 0;
        }
        k->side = !k->side;
        double s = k->side ? 1 : -1;
        if (n_prints == (int)G_N_ELEMENTS(prints)) { memmove(prints, prints + 1, sizeof(Print) * --n_prints); }
        prints[n_prints++] = (Print){ k->x - sin(k->a) * 21 * U * s, k->y + cos(k->a) * 21 * U * s, k->a + M_PI / 2, t, k->hue };
    }
    const double life = 9;
    for (int i = 0; i < n_prints; i++) mark(prints[i].x - R, prints[i].y - R, 2 * R, 2 * R);
    cairo_save(cr);
    for (int i = 0; i < n_dirty; i++) cairo_rectangle(cr, dirty[i].x, dirty[i].y, dirty[i].w, dirty[i].h);
    cairo_clip(cr);
    cairo_set_source_surface(cr, bg_s, 0, 0); cairo_paint(cr);
    static const double hue[4][3] = { { .62, .82, 1 }, { 1, .74, .36 }, { .60, .95, .78 }, { .95, .70, .90 } };
    for (int i = 0; i < n_prints; i++) {
        Print *p = &prints[i];
        double age = t - p->born, a = age < .25 ? age / .25 : MAX(0, 1 - (age - .25) / life);
        const double *h = graphite ? (const double[]){ .82, .86, .92 } : hue[p->hue];
        cairo_save(cr);
        cairo_translate(cr, p->x, p->y); cairo_rotate(cr, p->a);
        cairo_set_source_rgba(cr, h[0], h[1], h[2], a * .85);
        paw(cr, R * .8);
        cairo_restore(cr);
    }
    cairo_restore(cr);
    int k = 0;
    while (k < n_prints && t - prints[k].born > life + .3) k++;
    if (k) { n_prints -= k; memmove(prints, prints + k, sizeof(Print) * n_prints); }
}

typedef struct { double x, y, z; int px, py, ps; } Star;
static Star stars[420];

static void saver_stars(double t, bool first)
{
    static double was;
    double dt = first ? 0 : MIN(.1, t - was), f = MAX(W, H) * .5;
    was = t;
    if (first) {
        XSetForeground(dpy, gc, BlackPixel(dpy, scr));
        XFillRectangle(dpy, back, gc, 0, 0, W, H); mark(0, 0, W, H);
        for (unsigned i = 0; i < G_N_ELEMENTS(stars); i++) stars[i] = (Star){ rnd(-1, 1), rnd(-1, 1), rnd(.05, 1), 0, 0, 0 };
    }
    cairo_surface_flush(back_s);
    for (unsigned i = 0; i < G_N_ELEMENTS(stars); i++) {
        Star *s = &stars[i];
        if (s->ps) { XSetForeground(dpy, gc, BlackPixel(dpy, scr)); XFillRectangle(dpy, back, gc, s->px, s->py, s->ps, s->ps); }
        s->z -= dt * .11;
        if (s->z <= .02) *s = (Star){ rnd(-1, 1), rnd(-1, 1), 1, 0, 0, 0 };
        double x = W / 2 + s->x / s->z * f, y = H / 2 + s->y / s->z * f;
        if (x < 0 || y < 0 || x >= W || y >= H) { *s = (Star){ rnd(-1, 1), rnd(-1, 1), 1, 0, 0, 0 }; continue; }
        int v = (int)(255 * MIN(1, .28 + (1 - s->z) * 1.1));
        s->px = (int)x; s->py = (int)y; s->ps = MAX(1, (int)(.9 + (1 - s->z) * (1 - s->z) * 5 * MAX(U, .6)));
        XSetForeground(dpy, gc, (unsigned long)(v * (graphite ? 1 : .86)) << 16 | (unsigned long)(v * (graphite ? 1 : .93)) << 8 | (unsigned long)v);
        XFillRectangle(dpy, back, gc, s->px, s->py, s->ps, s->ps);
    }
    cairo_surface_mark_dirty(back_s);
    n_dirty = 0; mark(0, 0, W, H);
}

static void saver_waves(double t, bool first)
{
    (void)first;
    enum { WW = 192, HH = 108 };
    static unsigned px[WW * HH];
    static cairo_surface_t *im;
    if (!im) im = cairo_image_surface_create_for_data((unsigned char *)px, CAIRO_FORMAT_RGB24, WW, HH, WW * 4);
    cairo_surface_flush(im);
    for (int y = 0; y < HH; y++) for (int x = 0; x < WW; x++) {
        double u = x / 40.0, v = y / 40.0;
        double a = sin(u * 1.3 + t * .31 + 1.7 * sin(v * 1.1 - t * .17)) + sin(v * 1.9 - t * .23 + 1.3 * sin(u * .8 + t * .13)) + .7 * sin((u + v) * 1.1 + t * .19);
        double glow = pow(fabs(cos(a * 1.45)), 7), deep = .5 + .5 * sin(a);
        int r = (int)(255 * MIN(1, .02 + .05 * deep + .55 * glow)), g = (int)(255 * MIN(1, .10 + .26 * deep + .62 * glow)), b = (int)(255 * MIN(1, .26 + .38 * deep + .55 * glow));
        if (graphite) { int m = (r + 2 * g + b) / 4; r = m * 24 / 25; g = m; b = MIN(255, m * 27 / 25); }
        px[y * WW + x] = (unsigned)r << 16 | (unsigned)g << 8 | (unsigned)b;
    }
    cairo_surface_mark_dirty(im);
    cairo_save(cr);
    cairo_scale(cr, W / (double)(WW - 1), H / (double)(HH - 1));
    cairo_set_source_surface(cr, im, -.5, -.5);
    cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BILINEAR);
    cairo_pattern_set_extend(cairo_get_source(cr), CAIRO_EXTEND_PAD);
    cairo_paint(cr);
    cairo_restore(cr);
    mark(0, 0, W, H);
}

static PangoLayout *layout(const char *text, const char *weight, double size)
{
    PangoLayout *l = pango_cairo_create_layout(cr);
    char d[96];
    snprintf(d, sizeof d, "Lucida Grande,DejaVu Sans %s", weight);
    PangoFontDescription *f = pango_font_description_from_string(d);
    pango_font_description_set_absolute_size(f, size * PANGO_SCALE);
    pango_layout_set_font_description(l, f);
    pango_font_description_free(f);
    pango_layout_set_text(l, text, -1);
    return l;
}

static void saver_clock(double t, bool first)
{
    static double x = -1, y, vx, vy, was;
    static Rect old;
    need_bg();
    time_t n = time(NULL);
    struct tm *tm = localtime(&n);
    char a[32], b[64];
    strftime(a, sizeof a, h24 ? "%H:%M" : "%l:%M", tm);
    strftime(b, sizeof b, "%A, %e %B", tm);
    PangoLayout *l = layout(g_strstrip(a), "Bold", 150 * U), *m = layout(b, "", 34 * U);
    int w1, h1, w2, h2;
    pango_layout_get_pixel_size(l, &w1, &h1); pango_layout_get_pixel_size(m, &w2, &h2);
    int w = MAX(w1, w2), h = h1 + h2;
    double dt = first ? 0 : MIN(.2, t - was);
    was = t;
    if (first) { x = rnd(0, MAX(1, W - w)); y = rnd(0, MAX(1, H - h)); vx = 26 * U; vy = 17 * U; cairo_set_source_surface(cr, bg_s, 0, 0); cairo_paint(cr); mark(0, 0, W, H); old = (Rect){ 0, 0, 0, 0 }; }
    x += vx * dt; y += vy * dt;
    if (x < 0) { x = 0; vx = fabs(vx); } if (x > W - w) { x = W - w; vx = -fabs(vx); }
    if (y < 0) { y = 0; vy = fabs(vy); } if (y > H - h) { y = H - h; vy = -fabs(vy); }
    mark(old.x, old.y, old.w, old.h); old = (Rect){ (int)x, (int)y, w, h }; mark(x, y, w, h);
    cairo_save(cr);
    for (int i = 0; i < n_dirty; i++) cairo_rectangle(cr, dirty[i].x, dirty[i].y, dirty[i].w, dirty[i].h);
    cairo_clip(cr);
    cairo_set_source_surface(cr, bg_s, 0, 0); cairo_paint(cr);
    cairo_set_source_rgba(cr, .80, .90, 1, .92);
    cairo_move_to(cr, x + (w - w1) / 2.0, y); pango_cairo_show_layout(cr, l);
    cairo_move_to(cr, x + (w - w2) / 2.0, y + h1); pango_cairo_show_layout(cr, m);
    cairo_restore(cr);
    g_object_unref(l); g_object_unref(m);
}

static void saver_blank(double t, bool first)
{
    (void)t;
    if (!first) return;
    cairo_set_source_rgb(cr, 0, 0, 0); cairo_paint(cr); mark(0, 0, W, H);
}

static const struct { const char *name; void (*draw)(double, bool); int ms; } savers[] = {
    { "paws", saver_paws, 50 }, { "stars", saver_stars, 40 }, { "waves", saver_waves, 66 }, { "clock", saver_clock, 50 }, { "blank", saver_blank, 1000 },
};
static int which;
static bool restart = true;

/* ---- the password panel ----------------------------------------------------------- */

static void rounded(cairo_t *c, double x, double y, double w, double h, double r)
{
    cairo_new_sub_path(c);
    cairo_arc(c, x + w - r, y + r, r, -M_PI / 2, 0); cairo_arc(c, x + w - r, y + h - r, r, 0, M_PI / 2);
    cairo_arc(c, x + r, y + h - r, r, M_PI / 2, M_PI); cairo_arc(c, x + r, y + r, r, M_PI, 3 * M_PI / 2);
    cairo_close_path(c);
}

static void gel(cairo_t *c, Rect b, const char *text, bool def, bool down, double s)
{
    cairo_pattern_t *g = cairo_pattern_create_linear(0, b.y, 0, b.y + b.h);
    double k = down ? .82 : 1;
    const double *a = accent->light, *z = accent->deep;
    if (def && !graphite) {
        static const double at[4] = { 0, .48, .52, 1 }, white[4] = { .55, 0, 0, .35 };
        for (int i = 0; i < 4; i++) {
            const double *from = i == 2 ? z : a; double q = white[i];
            cairo_pattern_add_color_stop_rgb(g, at[i], (from[0] + (1 - from[0]) * q) * k, (from[1] + (1 - from[1]) * q) * k, (from[2] + (1 - from[2]) * q) * k);
        }
    }
    else { double d = def ? .86 : 1; cairo_pattern_add_color_stop_rgb(g, 0, k * d, k * d, k * d); cairo_pattern_add_color_stop_rgb(g, .5, .88 * k * d, .88 * k * d, .89 * k * d); cairo_pattern_add_color_stop_rgb(g, 1, k * d, k * d, k * d); }
    rounded(c, b.x + .5, b.y + .5, b.w - 1, b.h - 1, (b.h - 1) / 2.0);
    cairo_set_source(c, g); cairo_fill_preserve(c); cairo_pattern_destroy(g);
    if (def && !graphite) cairo_set_source_rgb(c, z[0] * .62, z[1] * .62, z[2] * .62); else cairo_set_source_rgb(c, .5, .5, .52);
     cairo_set_line_width(c, 1); cairo_stroke(c);
    PangoLayout *l = layout(text, "", 12 * s);
    int w, h;
    pango_layout_get_pixel_size(l, &w, &h);
    cairo_set_source_rgb(c, 0, 0, 0); cairo_move_to(c, b.x + (b.w - w) / 2.0, b.y + (b.h - h) / 2.0); pango_cairo_show_layout(c, l);
    g_object_unref(l);
}

static void draw_panel(void)
{
    double s = MAX(1, U), t = now();
    int w = (int)(430 * s), h = (int)(190 * s);
    Rect m = mon[0];
    Window r, ch; int rx, ry, wx, wy; unsigned mask;
    if (XQueryPointer(dpy, root, &r, &ch, &rx, &ry, &wx, &wy, &mask))
        for (int i = 0; i < n_mon; i++) if (rx >= mon[i].x && rx < mon[i].x + mon[i].w && ry >= mon[i].y && ry < mon[i].y + mon[i].h) m = mon[i];
    static Rect m0;
    if (panel.w) m = m0; else m0 = m;                 /* stay on the display where it appeared */
    double off = 0;
    if (shake_t >= 0) { double a = t - shake_t; if (a > .5) shake_t = -1; else off = sin(a * 40) * 14 * s * (1 - a / .5); }
    Rect p = { m.x + (m.w - w) / 2, m.y + (m.h - h) / 3, w, h };
    int pad = (int)(20 * s);
    Rect full = { p.x - pad, p.y - pad, w + 2 * pad, h + 2 * pad };
    if (!panel.w) { panel = full; mark(full.x, full.y, full.w, full.h); }

    Pixmap pm = XCreatePixmap(dpy, win, full.w, full.h, DefaultDepth(dpy, scr));
    cairo_surface_t *ps = cairo_xlib_surface_create(dpy, pm, DefaultVisual(dpy, scr), full.w, full.h);
    cairo_t *c = cairo_create(ps);
    cairo_set_source_surface(c, back_s, -full.x, -full.y); cairo_paint(c);
    cairo_translate(c, -full.x + off, -full.y);
    for (int i = 8; i > 0; i--) { rounded(c, p.x - i, p.y - i + 5 * s, w + 2 * i, h + 2 * i, 8 * s + i); cairo_set_source_rgba(c, 0, 0, 0, .055); cairo_fill(c); }
    rounded(c, p.x, p.y, w, h, 8 * s); cairo_save(c); cairo_clip(c);
    cairo_set_source_rgb(c, .95, .95, .95); cairo_paint(c);
    cairo_set_source_rgb(c, .915, .915, .92);
    if (!pinstripes) cairo_set_source_rgb(c, .932, .932, .935), cairo_paint(c);
    for (int y = p.y; pinstripes && y < p.y + h; y += 4) cairo_rectangle(c, p.x, y, w, 2);
    cairo_fill(c);
    cairo_restore(c);

    double x = p.x + 24 * s, y = p.y + 24 * s, pic = 64 * s;
    if (face) {
        double k = pic / cairo_image_surface_get_width(face);
        cairo_save(c); rounded(c, x, y, pic, pic, 5 * s); cairo_clip(c); cairo_translate(c, x, y); cairo_scale(c, k, k); cairo_set_source_surface(c, face, 0, 0); cairo_paint(c); cairo_restore(c);
    } else {
        cairo_pattern_t *g = cairo_pattern_create_radial(x + pic / 2, y + pic * .25, pic * .05, x + pic / 2, y + pic / 2, pic / 2);
        const double *a = accent->light, *z = accent->deep;
        cairo_pattern_add_color_stop_rgb(g, 0, a[0] + (1 - a[0]) * .5, a[1] + (1 - a[1]) * .5, a[2] + (1 - a[2]) * .5);
        cairo_pattern_add_color_stop_rgb(g, 1, z[0] * .75, z[1] * .75, z[2] * .75);
        cairo_arc(c, x + pic / 2, y + pic / 2, pic / 2, 0, 2 * M_PI); cairo_set_source(c, g); cairo_fill(c); cairo_pattern_destroy(g);
        cairo_save(c); cairo_translate(c, x + pic / 2, y + pic * .50); cairo_set_source_rgb(c, 1, 1, 1); paw(c, pic * .38); cairo_restore(c);
    }
    double tx = x + pic + 20 * s;
    PangoLayout *l = layout(real_name, "Bold", 14 * s);
    pango_layout_set_width(l, (int)(p.x + w - 24 * s - tx) * PANGO_SCALE); pango_layout_set_ellipsize(l, PANGO_ELLIPSIZE_END);
    cairo_set_source_rgb(c, 0, 0, 0); cairo_move_to(c, tx, y); pango_cairo_show_layout(c, l); g_object_unref(l);
    l = layout(busy ? "Checking…" : note[0] ? note : caps ? "Caps Lock is on." : "Enter your password to continue.", "", 11 * s);
    pango_layout_set_width(l, (int)(p.x + w - 24 * s - tx) * PANGO_SCALE); pango_layout_set_ellipsize(l, PANGO_ELLIPSIZE_END);
    cairo_set_source_rgb(c, .22, .22, .25); cairo_move_to(c, tx, y + 23 * s); pango_cairo_show_layout(c, l); g_object_unref(l);

    double fx = tx, fy = y + 48 * s, fw = p.x + w - 24 * s - tx, fh = 24 * s;
    for (int i = 3; i > 0; i--) { rounded(c, fx - i, fy - i, fw + 2 * i, fh + 2 * i, 2 + i); cairo_set_source_rgba(c, accent->deep[0], accent->deep[1], accent->deep[2], .28); cairo_fill(c); }
    cairo_rectangle(c, fx, fy, fw, fh); cairo_set_source_rgb(c, 1, 1, 1); cairo_fill_preserve(c); cairo_set_source_rgb(c, .45, .45, .5); cairo_set_line_width(c, 1); cairo_stroke(c);
    int glyphs = (int)g_utf8_strlen(pw, -1), room = (int)((fw - 16 * s) / (10 * s));
    cairo_set_source_rgb(c, .1, .1, .1);
    for (int i = 0; i < MIN(glyphs, room); i++) { cairo_arc(c, fx + 11 * s + i * 10 * s, fy + fh / 2, 3.2 * s, 0, 2 * M_PI); cairo_fill(c); }
    if (!busy && fmod(t, 1.0) < .55) { cairo_rectangle(c, fx + 7 * s + MIN(glyphs, room) * 10 * s, fy + 5 * s, MAX(1, s), fh - 10 * s); cairo_fill(c); }
    if (group[0]) { l = layout(group, "Bold", 10 * s); int gw, gh; pango_layout_get_pixel_size(l, &gw, &gh); cairo_set_source_rgb(c, .45, .5, .6); cairo_move_to(c, fx + fw - gw - 6 * s, fy + (fh - gh) / 2); pango_cairo_show_layout(c, l); g_object_unref(l); }

    b_ok = (Rect){ (int)(p.x + w - 24 * s - 92 * s), (int)(p.y + h - 42 * s), (int)(92 * s), (int)(23 * s) };
    b_switch = (Rect){ (int)(p.x + 24 * s), b_ok.y, (int)(122 * s), b_ok.h };
    gel(c, b_ok, "Unlock", true, pressed == 1, s);
    if (can_switch) gel(c, b_switch, "Switch User…", false, pressed == 2, s);
    else {
        char a[64]; time_t n = time(NULL); strftime(a, sizeof a, h24 ? "%A, %H:%M" : "%A, %l:%M %p", localtime(&n));
        l = layout(a, "", 11 * s); cairo_set_source_rgb(c, .35, .35, .4); cairo_move_to(c, p.x + 24 * s, b_ok.y + 4 * s); pango_cairo_show_layout(c, l); g_object_unref(l);
    }
    cairo_destroy(c); cairo_surface_flush(ps);
    XCopyArea(dpy, pm, win, gc, 0, 0, full.w, full.h, full.x, full.y);
    cairo_surface_destroy(ps);
    XFreePixmap(dpy, pm);
}

static void present(void)
{
    cairo_surface_flush(back_s);
    XRectangle r[4];
    int n = 0;
    if (panel.w) {                                    /* everything but the panel, which is drawn on its own */
        Rect p = panel;
        r[n++] = (XRectangle){ 0, 0, W, MAX(0, p.y) };
        r[n++] = (XRectangle){ 0, p.y + p.h, W, MAX(0, H - p.y - p.h) };
        r[n++] = (XRectangle){ 0, p.y, MAX(0, p.x), p.h };
        r[n++] = (XRectangle){ p.x + p.w, p.y, MAX(0, W - p.x - p.w), p.h };
        XSetClipRectangles(dpy, gc, 0, 0, r, n, Unsorted);
    }
    for (int i = 0; i < n_dirty; i++) XCopyArea(dpy, back, win, gc, dirty[i].x, dirty[i].y, dirty[i].w, dirty[i].h, dirty[i].x, dirty[i].y);
    if (panel.w) XSetClipMask(dpy, gc, None);
    n_dirty = 0;
    if (dialog) draw_panel();
}

static void buffers(void)
{
    if (cr) { cairo_destroy(cr); cairo_surface_destroy(back_s); cairo_surface_destroy(win_s); XFreePixmap(dpy, back); }
    if (bg_s) { cairo_surface_destroy(bg_s); bg_s = NULL; }
    back = XCreatePixmap(dpy, win, W, H, DefaultDepth(dpy, scr));
    back_s = cairo_xlib_surface_create(dpy, back, DefaultVisual(dpy, scr), W, H);
    win_s = cairo_xlib_surface_create(dpy, win, DefaultVisual(dpy, scr), W, H);
    cr = cairo_create(back_s);
    restart = true;
    panel.w = 0;
}

static void monitors(void)
{
    int n = 0;
    XRRMonitorInfo *m = XRRGetMonitors(dpy, root, True, &n);
    n_mon = 0;
    for (int i = 0; m && i < n && n_mon < 16; i++) mon[n_mon++] = (Rect){ m[i].x, m[i].y, m[i].width, m[i].height };
    if (m) XRRFreeMonitors(m);
    if (!n_mon) mon[n_mon++] = (Rect){ 0, 0, W, H };
    U = mon[0].h / 1080.0;
}

/* ---- keyboard ---------------------------------------------------------------------- */

static void look_at_keyboard(void)
{
    XkbStateRec st;
    if (XkbGetState(dpy, XkbUseCoreKbd, &st) != Success) return;
    caps = st.mods & LockMask;
    Atom a = XInternAtom(dpy, "_XKB_RULES_NAMES", True), type;
    int fmt;
    unsigned long n = 0, left;
    unsigned char *p = NULL;
    group[0] = 0;
    if (a && XGetWindowProperty(dpy, root, a, 0, 256, False, XA_STRING, &type, &fmt, &n, &left, &p) == Success && p) {
        const char *s = (char *)p, *end = s + n;
        for (int k = 0; k < 2 && s < end; k++) s += strlen(s) + 1;
        if (s < end && strchr(s, ',')) {              /* several layouts: show which one is on */
            char **l = g_strsplit(s, ",", -1);
            for (int i = 0; l[i]; i++) if (i == st.group) { g_strlcpy(group, l[i], sizeof group); for (char *q = group; *q; q++) *q = g_ascii_toupper(*q); }
            g_strfreev(l);
        }
    }
    if (p) XFree(p);
}

static void wipe(void) { explicit_bzero(pw, PW_MAX); pw_len = 0; }
static volatile sig_atomic_t open_sesame, stop;
static void on_usr1(int s) { (void)s; open_sesame = 1; }
static void on_term(int s) { (void)s; stop = 1; }

static bool grab(Window w)
{
    Cursor arrow = XCreateFontCursor(dpy, XC_left_ptr);
    bool k = false, m = false;
    for (int i = 0; i < 60 && !(k && m); i++) {       /* a menu or a drag may be holding them */
        if (!k) k = XGrabKeyboard(dpy, w, True, GrabModeAsync, GrabModeAsync, CurrentTime) == GrabSuccess;
        if (!m) m = XGrabPointer(dpy, w, False, ButtonPressMask | ButtonReleaseMask | PointerMotionMask, GrabModeAsync, GrabModeAsync, None, arrow, CurrentTime) == GrabSuccess;
        if (!(k && m)) g_usleep(50000);
    }
    return k && m;
}

static void hide_pointer(bool hide)
{
    static Cursor none;
    if (!none) {
        Pixmap p = XCreateBitmapFromData(dpy, win, "\0", 1, 1);
        XColor c = { 0 };
        none = XCreatePixmapCursor(dpy, p, p, &c, &c, 0, 0);
        XFreePixmap(dpy, p);
    }
    XChangeActivePointerGrab(dpy, ButtonPressMask | ButtonReleaseMask | PointerMotionMask, hide ? none : XCreateFontCursor(dpy, XC_left_ptr), CurrentTime);
}

static void settings(void)
{
    const char *over = g_getenv("CHEETAH_CONFIG");
    char *path = over ? g_strdup(over) : g_build_filename(g_get_user_config_dir(), "cheetah", "cheetah.conf", NULL);
    GKeyFile *k = g_key_file_new();
    if (!g_key_file_load_from_file(k, path, G_KEY_FILE_NONE, NULL)) g_key_file_load_from_file(k, "/etc/xdg/cheetah/cheetah.conf", G_KEY_FILE_NONE, NULL);
    if (!style) style = g_key_file_get_string(k, "screensaver", "style", NULL);
    char *a = g_key_file_get_string(k, "appearance", "accent", NULL);
    accent = accent_find(a); graphite = !strcmp(accent->name, "graphite");
    g_free(a);
    a = g_key_file_get_string(k, "appearance", "pinstripes", NULL);
    pinstripes = !a || !g_ascii_strcasecmp(a, "true") || !strcmp(a, "1") || !g_ascii_strcasecmp(a, "yes");
    g_free(a);
    a = g_key_file_get_string(k, "menubar", "clock_24h", NULL);
    h24 = a && (!strcmp(a, "true") || !strcmp(a, "1"));
    g_free(a);
    g_key_file_free(k); g_free(path);
    for (unsigned i = 0; style && i < G_N_ELEMENTS(savers); i++) if (!strcmp(savers[i].name, style)) which = i;
    const char *n = g_get_real_name();
    real_name = g_strdup(n && *n && strcmp(n, "Unknown") ? n : g_get_user_name());
    char *f = g_build_filename(g_get_home_dir(), ".face", NULL);          /* My Account writes a PNG here */
    face = cairo_image_surface_create_from_png(f);
    if (cairo_surface_status(face) != CAIRO_STATUS_SUCCESS) { cairo_surface_destroy(face); face = NULL; }
    g_free(f);
}

static void show_dialog(bool on)
{
    if (dialog == on) { last_key = now(); return; }
    dialog = on; last_key = now(); note[0] = 0; panel.w = 0; wipe();
    restart = !on ? true : restart;
    hide_pointer(!on);
    mark(0, 0, W, H);
}

int main(int argc, char **argv)
{
    bool saver = false, lock = true, preview = false, check = false;
    Window into = None;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--saver")) saver = true;
        else if (!strcmp(argv[i], "--no-lock")) lock = false;
        else if (!strcmp(argv[i], "--check")) check = true;
        else if (!strcmp(argv[i], "--preview") && i + 2 < argc) { preview = true; lock = false; into = strtoul(argv[++i], NULL, 0); style = g_strdup(argv[++i]); }
        else { fprintf(stderr, "usage: cheetah-lock [--saver [--no-lock] | --preview XID STYLE | --check]\n"); return 2; }
    }
    if (!saver && !preview) lock = true;
    /* Without PAM nobody could get back in, so do not lock at all. */
    if (lock && !pam_load()) return 3;
    if (check) { printf("passwords are checked with /etc/pam.d/%s\n", service()); return 0; }

    if (!(dpy = XOpenDisplay(NULL))) { fprintf(stderr, "cheetah-lock: no display\n"); return 1; }
    scr = DefaultScreen(dpy); root = RootWindow(dpy, scr);
    srandom((unsigned)time(NULL) ^ (unsigned)getpid());
    settings();
    pw = mmap(NULL, PW_MAX, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (pw == MAP_FAILED) return 1;
    if (mlock(pw, PW_MAX)) { /* small limits: carry on, the page may be swapped */ }
    madvise(pw, PW_MAX, MADV_DONTDUMP);
    char *sw = g_find_program_in_path("dm-tool");
    can_switch = sw && g_getenv("XDG_SEAT_PATH");
    XIC ic = NULL;

    if (preview) {
        XWindowAttributes a;
        if (!XGetWindowAttributes(dpy, into, &a)) return 1;
        win = into; W = a.width; H = a.height; mon[0] = (Rect){ 0, 0, W, H }; n_mon = 1; U = H / 1080.0 * 1.7;
        XSelectInput(dpy, win, StructureNotifyMask | ExposureMask);
        signal(SIGTERM, on_term);
    } else {
        W = DisplayWidth(dpy, scr); H = DisplayHeight(dpy, scr);
        monitors();
        XSetWindowAttributes sa = { .override_redirect = True, .background_pixel = BlackPixel(dpy, scr), .event_mask = KeyPressMask | KeyReleaseMask | ButtonPressMask | ButtonReleaseMask | PointerMotionMask | ExposureMask | VisibilityChangeMask | StructureNotifyMask };
        win = XCreateWindow(dpy, root, 0, 0, W, H, 0, CopyFromParent, InputOutput, CopyFromParent, CWOverrideRedirect | CWBackPixel | CWEventMask, &sa);
        XStoreName(dpy, win, "Cheetah Lock");
        XClassHint hint = { "cheetah-lock", "Cheetah-lock" };
        XSetClassHint(dpy, win, &hint);
        long one = 1;
        XChangeProperty(dpy, win, XInternAtom(dpy, "_CHEETAH_NO_SHADOW", False), XA_CARDINAL, 32, PropModeReplace, (unsigned char *)&one, 1);
        XSelectInput(dpy, root, SubstructureNotifyMask);
        XRRSelectInput(dpy, root, RRScreenChangeNotifyMask);
        XMapRaised(dpy, win);
        XSync(dpy, False);
        if (!grab(win)) {
            fprintf(stderr, "cheetah-lock: another program holds the keyboard or mouse; the screen is NOT locked\n");
            return 4;
        }
        XIM im = XSetLocaleModifiers("@im=none") ? XOpenIM(dpy, NULL, NULL, NULL) : NULL;                /* accents, but no input method program in between */
        if (im) ic = XCreateIC(im, XNInputStyle, XIMPreeditNothing | XIMStatusNothing, XNClientWindow, win, NULL);
        if (ic) XSetICFocus(ic);
        if (lock) { signal(SIGTERM, SIG_IGN); signal(SIGINT, SIG_IGN); signal(SIGHUP, SIG_IGN); }
        else signal(SIGTERM, on_term);
        signal(SIGUSR1, on_usr1);
        signal(SIGPIPE, SIG_IGN);
    }
    gc = XCreateGC(dpy, win, 0, NULL);
    XSetGraphicsExposures(dpy, gc, False);
    buffers();
    if (!preview) { look_at_keyboard(); if (!saver) show_dialog(true); else hide_pointer(true); printf("ready\n"); fflush(stdout); }

    int rr_ev = 0, rr_err = 0, fd = -1, mx = -1, my = -1;
    XRRQueryExtension(dpy, &rr_ev, &rr_err);
    pid_t child = 0;
    double next = 0, begun = now();
    bool ok = false;
    char line[512];
    size_t have = 0;
    while (!ok && !stop && !open_sesame) {
        double t = now();
        if (t >= next || restart) {
            savers[which].draw(t, restart);
            restart = false; next = t + savers[which].ms / 1000.0;
            present();
        } else if (n_dirty) present();
        else if (dialog && (shake_t >= 0 || true)) draw_panel();
        XFlush(dpy);
        int wait = (int)((next - now()) * 1000);
        if (dialog) wait = MIN(wait, shake_t >= 0 ? 16 : 250);
        struct pollfd pf[2] = { { ConnectionNumber(dpy), POLLIN, 0 }, { fd, POLLIN, 0 } };
        if (!XPending(dpy)) poll(pf, fd >= 0 ? 2 : 1, CLAMP(wait, 1, 1000));

        while (XPending(dpy)) {
            XEvent e;
            XNextEvent(dpy, &e);
            if (XFilterEvent(&e, None)) continue;
            if (preview) {
                if (e.type == DestroyNotify || e.type == UnmapNotify) stop = 1;
                else if (e.type == ConfigureNotify && (e.xconfigure.width != W || e.xconfigure.height != H)) { W = e.xconfigure.width; H = e.xconfigure.height; mon[0] = (Rect){ 0, 0, W, H }; buffers(); }
                else if (e.type == Expose) mark(0, 0, W, H);
                continue;
            }
            switch (e.type) {
            case KeyPress: {
                char text[64] = "";
                KeySym sym = NoSymbol;
                int n = ic ? Xutf8LookupString(ic, &e.xkey, text, sizeof text - 1, &sym, NULL) : XLookupString(&e.xkey, text, sizeof text - 1, &sym, NULL);
                look_at_keyboard();
                if (sym == XF86XK_Sleep || sym == XF86XK_Suspend) {      /* nobody else sees the keys now */
                    char *av[] = { "cheetah-ctl", "sleep", NULL };
                    g_spawn_async(NULL, av, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL, NULL, NULL);
                    if (!lock) stop = 1;
                    break;
                }
                if (!lock) { stop = 1; break; }
                if (IsModifierKey(sym) && !dialog) { show_dialog(true); break; }
                if (sym == XK_Escape) { if (dialog && !busy) show_dialog(false); break; }
                bool was = dialog;
                show_dialog(true);
                if (busy) break;
                if (sym == XK_Return || sym == XK_KP_Enter) {
                    if (was && pw_len) { busy = true; child = check_password(&fd); have = 0; wipe(); if (child < 0) { busy = false; g_strlcpy(note, "The password could not be checked. Try again.", sizeof note); } }
                } else if (sym == XK_BackSpace) {
                    if (e.xkey.state & ControlMask) wipe();
                    else if (pw_len) { char *q = g_utf8_prev_char(pw + pw_len); explicit_bzero(q, pw + pw_len - q); pw_len = q - pw; }
                } else if ((sym == XK_u || sym == XK_a) && e.xkey.state & ControlMask) wipe();
                else if (n > 0 && (unsigned char)text[0] >= 32 && text[0] != 127 && pw_len + n < PW_MAX - 1) { note[0] = 0; memcpy(pw + pw_len, text, n); pw_len += n; pw[pw_len] = 0; }
                explicit_bzero(text, sizeof text);
                break;
            }
            case KeyRelease: look_at_keyboard(); break;
            case MotionNotify:
                if (mx < 0 || t - begun < .6) { mx = e.xmotion.x_root; my = e.xmotion.y_root; break; }
                if (abs(e.xmotion.x_root - mx) + abs(e.xmotion.y_root - my) < 12 && !dialog) break;      /* a nudged table is not a person */
                mx = e.xmotion.x_root; my = e.xmotion.y_root;
                if (!lock) stop = 1; else show_dialog(true);
                break;
            case ButtonPress:
                if (!lock) { stop = 1; break; }
                if (dialog) {
                    int x = e.xbutton.x_root, y = e.xbutton.y_root;
                    if (x >= b_ok.x && x < b_ok.x + b_ok.w && y >= b_ok.y && y < b_ok.y + b_ok.h) pressed = 1;
                    else if (can_switch && x >= b_switch.x && x < b_switch.x + b_switch.w && y >= b_switch.y && y < b_switch.y + b_switch.h) pressed = 2;
                }
                show_dialog(true);
                break;
            case ButtonRelease:
                if (pressed == 1 && !busy && pw_len) { busy = true; child = check_password(&fd); have = 0; wipe(); if (child < 0) busy = false; }
                else if (pressed == 2) { char *av[] = { sw, "switch-to-greeter", NULL }; g_spawn_async(NULL, av, NULL, 0, NULL, NULL, NULL, NULL); }
                pressed = 0;
                break;
            case Expose: mark(e.xexpose.x, e.xexpose.y, e.xexpose.width, e.xexpose.height); break;
            case VisibilityNotify: if (e.xvisibility.state != VisibilityUnobscured) XRaiseWindow(dpy, win); break;
            case MapNotify: case ConfigureNotify:     /* something came up in front */
                if ((e.type == MapNotify ? e.xmap.event : e.xconfigure.event) == root && (e.type == MapNotify ? e.xmap.window : e.xconfigure.window) != win) {
                    static double when;
                    if (now() - when > .05) { when = now(); XRaiseWindow(dpy, win); }
                }
                break;
            default:
                if (rr_ev && e.type == rr_ev + RRScreenChangeNotify) {
                    XRRUpdateConfiguration(&e);
                    W = DisplayWidth(dpy, scr); H = DisplayHeight(dpy, scr);
                    XMoveResizeWindow(dpy, win, 0, 0, W, H);
                    monitors(); buffers();
                }
            }
        }
        if (fd >= 0) {
            ssize_t n = read(fd, line + have, sizeof line - 1 - have);
            if (n > 0) {
                have += n; line[have] = 0;
                char *nl;
                while ((nl = strchr(line, '\n'))) {
                    *nl = 0;
                    if (line[0] == 'M') g_strlcpy(note, line + 1, sizeof note);
                    else if (line[0] == 'Y') ok = true;
                    else if (line[0] == 'N') { if (!note[0]) g_strlcpy(note, "That password is not right.", sizeof note); shake_t = now(); }
                    have -= nl + 1 - line; memmove(line, nl + 1, have + 1);
                }
                if (have >= sizeof line - 1) have = 0;
            } else if (n == 0 || (n < 0 && errno != EAGAIN && errno != EINTR)) {
                close(fd); fd = -1; busy = false; last_key = now();
                if (child > 0) waitpid(child, NULL, 0);
                child = 0;
            }
        }
        if (dialog && !busy && now() - last_key > 30) show_dialog(false);
    }
    wipe();
    if (!preview) { XUngrabKeyboard(dpy, CurrentTime); XUngrabPointer(dpy, CurrentTime); XDestroyWindow(dpy, win); }
    XSync(dpy, False);
    XCloseDisplay(dpy);
    return 0;
}
