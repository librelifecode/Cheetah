/* Night light: warmer colours in the evening, through the gamma ramps of the display. */
#include "wm.h"
#include <X11/extensions/Xrandr.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

static guint timer;

/* What is left of green and blue at this colour temperature, against daylight at 6500 K. */
static void colour(int kelvin, double *g, double *b)
{
    double t = CLAMP(kelvin, 2000, 6500) / 100.0;
    double full_g = 99.4708025861 * log(65) - 161.1195681661, full_b = 138.5177312231 * log(65 - 10) - 305.0447927307;
    *g = CLAMP((99.4708025861 * log(t) - 161.1195681661) / full_g, 0, 1);
    *b = CLAMP((138.5177312231 * log(t - 10) - 305.0447927307) / full_b, 0, 1);
}

static int minutes(const char *text, int def)
{
    int h, m;
    return text && sscanf(text, "%d:%d", &h, &m) == 2 && h >= 0 && h < 24 && m >= 0 && m < 60 ? h * 60 + m : def;
}

static bool wanted(void)
{
    GKeyFile *k = config_keyfile();
    char *mode = cfg_str(k, "nightlight", "mode", "off");
    bool on = !g_strcmp0(mode, "on");
    if (!g_strcmp0(mode, "schedule")) {
        char *a = cfg_str(k, "nightlight", "from", "20:00"), *z = cfg_str(k, "nightlight", "to", "07:00");
        int from = minutes(a, 20 * 60), to = minutes(z, 7 * 60);
        GDateTime *d = g_date_time_new_now_local();
        int now = g_date_time_get_hour(d) * 60 + g_date_time_get_minute(d);
        g_date_time_unref(d);
        on = from <= to ? now >= from && now < to : now >= from || now < to;          /* over midnight */
        g_free(a); g_free(z);
    }
    g_free(mode);
    return on;
}

static void ramps(double green, double blue)
{
    XRRScreenResources *r = XRRGetScreenResourcesCurrent(wm.dpy, wm.root);
    if (!r) return;
    for (int i = 0; i < r->ncrtc; i++) {
        int n = XRRGetCrtcGammaSize(wm.dpy, r->crtcs[i]);
        if (n < 2) continue;
        XRRCrtcGamma *g = XRRAllocGamma(n);
        for (int j = 0; j < n; j++) {
            double v = 65535.0 * j / (n - 1);
            g->red[j] = v; g->green[j] = v * green; g->blue[j] = v * blue;
        }
        XRRSetCrtcGamma(wm.dpy, r->crtcs[i], g);
        XRRFreeGamma(g);
    }
    XRRFreeScreenResources(r);
}

/* A note on the root window, so that the next window manager knows the colours are ours to put back,
 * also if this one was stopped without a chance to. Without it the gamma is never touched. */
void night_apply(void)
{
    if (!wm.randr_ev) return;
    Atom note = XInternAtom(wm.dpy, "_CHEETAH_NIGHT", False);
    unsigned long was = 0;
    get_card(wm.root, note, XA_CARDINAL, &was);
    if (wanted()) {
        long kelvin = cfg_int(config_keyfile(), "nightlight", "warmth", 4000);
        double g, b;
        colour(kelvin, &g, &b);
        ramps(g, b);
        set_card(wm.root, note, XA_CARDINAL, &kelvin, 1);
    } else if (was) {
        ramps(1, 1);
        XDeleteProperty(wm.dpy, wm.root, note);
    }
    XFlush(wm.dpy);
}

static gboolean tick(gpointer data) { (void)data; night_apply(); return G_SOURCE_CONTINUE; }

void night_init(void)
{
    night_apply();
    timer = g_timeout_add_seconds(20, tick, NULL);
}

void night_finish(void)
{
    if (timer) g_source_remove(timer);
    Atom note = XInternAtom(wm.dpy, "_CHEETAH_NIGHT", False);
    unsigned long was = 0;
    if (wm.randr_ev && get_card(wm.root, note, XA_CARDINAL, &was)) { ramps(1, 1); XDeleteProperty(wm.dpy, wm.root, note); }
}
