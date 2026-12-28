/* cheetah-wm: start-up, main loop, monitors, helpers. */
#include "wm.h"
#include <X11/cursorfont.h>
#include <X11/extensions/Xrandr.h>
#include <X11/extensions/shape.h>
#include <X11/extensions/Xdamage.h>
#include <X11/extensions/Xcomposite.h>
#include <glib-unix.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

WM wm;
Atom atoms[A_COUNT];

#define X(n) #n,
static const char *atom_names[] = { ATOMS };
#undef X

/* ---- X errors -------------------------------------------------------- */

static int trapped_error;
static bool trapping;

static int on_x_error(Display *d, XErrorEvent *e)
{
    if (trapping) { trapped_error = e->error_code; return 0; }
    /* Windows can vanish at any moment, so these are expected. */
    if (e->error_code == BadWindow || e->error_code == BadDrawable ||
        e->error_code == BadMatch || e->error_code == BadPixmap ||
        e->error_code == BadAccess || e->request_code > 127)
        return 0;
    char buf[128];
    XGetErrorText(d, e->error_code, buf, sizeof buf);
    g_warning("X error: %s (request %d.%d, resource 0x%lx)", buf,
              e->request_code, e->minor_code, e->resourceid);
    return 0;
}

void trap_errors(void) { XSync(wm.dpy, False); trapping = true; trapped_error = 0; }
int untrap_errors(void) { XSync(wm.dpy, False); trapping = false; return trapped_error; }

static int on_wm_running(Display *d, XErrorEvent *e)
{
    (void)d; (void)e;
    fprintf(stderr, "cheetah-wm: another window manager is running (try --replace)\n");
    exit(1);
}

/* ---- helpers --------------------------------------------------------- */

void spawn(const char *cmd)
{
    GError *err = NULL;
    char *argv[] = { "/bin/sh", "-c", (char *)cmd, NULL };
    if (!g_spawn_async(g_get_home_dir(), argv, NULL, G_SPAWN_DEFAULT, NULL, NULL, NULL, &err)) {
        g_warning("could not run '%s': %s", cmd, err->message);
        g_error_free(err);
    }
}

static Bool is_time_event(Display *d, XEvent *e, XPointer arg)
{
    (void)d; (void)arg;
    return e->type == PropertyNotify && e->xproperty.window == wm.check &&
           e->xproperty.atom == A(WM_STATE);
}

Time server_time(void)
{
    XEvent e;
    XChangeProperty(wm.dpy, wm.check, A(WM_STATE), XA_CARDINAL, 32, PropModeAppend, NULL, 0);
    XIfEvent(wm.dpy, &e, is_time_event, NULL);
    return wm.last_time = e.xproperty.time;
}

/* ---- monitors -------------------------------------------------------- */

void arrange_monitors(void)
{
    wm.sw = DisplayWidth(wm.dpy, wm.screen);
    wm.sh = DisplayHeight(wm.dpy, wm.screen);
    wm.nmon = 0;
    int n = 0;
    XRRMonitorInfo *mi = wm.randr_ev ? XRRGetMonitors(wm.dpy, wm.root, True, &n) : NULL;
    for (int i = 0; i < n && wm.nmon < 16; i++) {
        Rect r = { mi[i].x, mi[i].y, mi[i].width, mi[i].height };
        bool dup = false;
        for (int j = 0; j < wm.nmon; j++)          /* mirrored outputs */
            if (wm.mon[j].r.x == r.x && wm.mon[j].r.y == r.y) dup = true;
        if (dup || r.w < 1 || r.h < 1) continue;
        wm.mon[wm.nmon++] = (Monitor){ r, mi[i].primary };
    }
    if (mi) XRRFreeMonitors(mi);
    if (!wm.nmon)
        wm.mon[wm.nmon++] = (Monitor){ { 0, 0, wm.sw, wm.sh }, true };
}

/* ---- X events into the GLib loop -------------------------------------- */

typedef struct { GSource src; GPollFD pfd; } XSource;

static gboolean xs_prepare(GSource *s, gint *timeout)
{
    (void)s;
    *timeout = -1;
    return XPending(wm.dpy) > 0;
}
static gboolean xs_check(GSource *s)
{
    return (((XSource *)s)->pfd.revents & G_IO_IN) || XPending(wm.dpy) > 0;
}
static gboolean xs_dispatch(GSource *s, GSourceFunc cb, gpointer data)
{
    (void)cb; (void)data;
    if (((XSource *)s)->pfd.revents & (G_IO_HUP | G_IO_ERR)) exit(1);
    for (int i = 0; i < 200 && XPending(wm.dpy); i++) {
        XEvent e;
        XNextEvent(wm.dpy, &e);
        if (e.type == GenericEvent && input_event(&e.xcookie)) continue;
        handle_event(&e);
    }
    XFlush(wm.dpy);
    return G_SOURCE_CONTINUE;
}
static GSourceFuncs xs_funcs = { xs_prepare, xs_check, xs_dispatch, NULL, NULL, NULL };

static gboolean on_quit(gpointer data) { (void)data; g_main_loop_quit(wm.loop); return G_SOURCE_CONTINUE; }

/* ---- start-up --------------------------------------------------------- */

static void find_argb_visual(void)
{
    XVisualInfo tmpl = { .screen = wm.screen, .depth = 32, .class = TrueColor };
    int n;
    XVisualInfo *vi = XGetVisualInfo(wm.dpy, VisualScreenMask | VisualDepthMask | VisualClassMask, &tmpl, &n);
    for (int i = 0; vi && i < n; i++) {
        XRenderPictFormat *f = XRenderFindVisualFormat(wm.dpy, vi[i].visual);
        if (f && f->type == PictTypeDirect && f->direct.alphaMask) {
            wm.argb_visual = vi[i].visual;
            wm.argb_cmap = XCreateColormap(wm.dpy, wm.root, vi[i].visual, AllocNone);
            break;
        }
    }
    if (vi) XFree(vi);
}

static void own_wm_selection(bool replace)
{
    char name[16];
    snprintf(name, sizeof name, "WM_S%d", wm.screen);
    Atom sel = XInternAtom(wm.dpy, name, False);
    Window old = XGetSelectionOwner(wm.dpy, sel);
    if (old && !replace) {
        fprintf(stderr, "cheetah-wm: another window manager is running (try --replace)\n");
        exit(1);
    }
    if (old) XSelectInput(wm.dpy, old, StructureNotifyMask);
    XSetSelectionOwner(wm.dpy, sel, wm.check, server_time());
    if (old) {
        for (int i = 0; i < 50; i++) {             /* give it up to 5 s to leave */
            XEvent e;
            if (XCheckTypedWindowEvent(wm.dpy, old, DestroyNotify, &e)) break;
            g_usleep(100000);
        }
    }
    XClientMessageEvent m = { .type = ClientMessage, .window = wm.root, .message_type = A(MANAGER),
                              .format = 32, .data.l = { wm.last_time, sel, wm.check } };
    XSendEvent(wm.dpy, wm.root, False, StructureNotifyMask, (XEvent *)&m);
}

static void adopt_existing(void)
{
    Window r, p, *kids = NULL;
    unsigned n = 0;
    XGrabServer(wm.dpy);
    XQueryTree(wm.dpy, wm.root, &r, &p, &kids, &n);
    for (unsigned i = 0; i < n; i++) {
        XWindowAttributes a;
        if (kids[i] == wm.check || kids[i] == wm.anchor) continue;
        if (!XGetWindowAttributes(wm.dpy, kids[i], &a) || a.override_redirect || a.class == InputOnly) continue;
        unsigned long st = 0;
        get_card(kids[i], A(WM_STATE), A(WM_STATE), &st);
        if (a.map_state != IsUnmapped || st == IconicState) client_manage(kids[i], true);
    }
    if (kids) XFree(kids);
    XUngrabServer(wm.dpy);
}

int main(int argc, char **argv)
{
    bool replace = false, effects = true;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--replace")) replace = true;
        else if (!strcmp(argv[i], "--no-effects")) effects = false;       /* the session asks for this after crashes */
        else if (!strcmp(argv[i], "--shortcuts")) { keys_list(); return 0; }
        else if (!strcmp(argv[i], "--version")) { puts("cheetah-wm 1.0"); return 0; }
        else { fprintf(stderr, "usage: cheetah-wm [--replace] [--no-effects] [--shortcuts] [--version]\n"); return 2; }
    }
    if (!(wm.dpy = XOpenDisplay(NULL))) { fprintf(stderr, "cheetah-wm: cannot open display\n"); return 1; }
    wm.screen = DefaultScreen(wm.dpy);
    wm.root = RootWindow(wm.dpy, wm.screen);
    fcntl(ConnectionNumber(wm.dpy), F_SETFD, FD_CLOEXEC);
    XInternAtoms(wm.dpy, (char **)atom_names, A_COUNT, False, atoms);

    XSetWindowAttributes at = { .override_redirect = True, .event_mask = PropertyChangeMask };
    wm.check = XCreateWindow(wm.dpy, wm.root, -100, -100, 1, 1, 0, CopyFromParent, InputOutput,
                             CopyFromParent, CWOverrideRedirect | CWEventMask, &at);
    own_wm_selection(replace);

    XSetErrorHandler(on_wm_running);
    XSelectInput(wm.dpy, wm.root, SubstructureRedirectMask | SubstructureNotifyMask | StructureNotifyMask |
                 PropertyChangeMask | ButtonPressMask | FocusChangeMask);
    XSync(wm.dpy, False);
    XSetErrorHandler(on_x_error);

    int ev, err, maj, min;
    if (XShapeQueryExtension(wm.dpy, &ev, &err)) wm.shape_ev = ev;
    if (XRRQueryExtension(wm.dpy, &ev, &err)) { wm.randr_ev = ev; XRRSelectInput(wm.dpy, wm.root, RRScreenChangeNotifyMask | RROutputChangeNotifyMask); }
    if (XSyncQueryExtension(wm.dpy, &ev, &err) && XSyncInitialize(wm.dpy, &maj, &min)) { wm.sync_ev = ev; wm.sync_err = err; wm.has_sync = true; }

    wm.anchor = XCreateWindow(wm.dpy, wm.root, -10, -10, 1, 1, 0, 0, InputOnly, CopyFromParent, CWOverrideRedirect, &at);
    XMapRaised(wm.dpy, wm.anchor);

    static const unsigned shapes[] = { XC_top_left_corner, XC_top_side, XC_top_right_corner, XC_right_side,
        XC_bottom_right_corner, XC_bottom_side, XC_bottom_left_corner, XC_left_side };
    for (int i = 0; i < 8; i++) wm.cur_edge[i] = XCreateFontCursor(wm.dpy, shapes[i]);
    wm.cur_normal = XCreateFontCursor(wm.dpy, XC_left_ptr);
    wm.cur_move = XCreateFontCursor(wm.dpy, XC_fleur);
    XDefineCursor(wm.dpy, wm.root, wm.cur_normal);

    wm.loop = g_main_loop_new(NULL, FALSE);
    find_argb_visual();
    arrange_monitors();
    config_load();
    unsigned long front = 0;                          /* what was in front, if this is a restart */
    get_card(wm.root, A(_NET_ACTIVE_WINDOW), XA_WINDOW, &front);
    ewmh_init();
    xsettings_init();
    input_init();
    wm.composited = effects && wm.cfg.compositing && wm.argb_visual && comp_init();
    keys_init();
    adopt_existing();
    client_update_visibility();
    Client *was = client_from_window(front);
    if (was && client_visible(was)) client_activate(was, wm.last_time);
    if (!wm.focus) XSetInputFocus(wm.dpy, wm.root, RevertToPointerRoot, CurrentTime);
    config_watch();
    night_init();

    XSource *xs = (XSource *)g_source_new(&xs_funcs, sizeof(XSource));
    xs->pfd.fd = ConnectionNumber(wm.dpy);
    xs->pfd.events = G_IO_IN | G_IO_HUP | G_IO_ERR;
    g_source_add_poll((GSource *)xs, &xs->pfd);
    g_source_attach((GSource *)xs, NULL);
    g_unix_signal_add(SIGTERM, on_quit, NULL);
    g_unix_signal_add(SIGINT, on_quit, NULL);
    g_unix_signal_add(SIGHUP, on_quit, NULL);

    g_main_loop_run(wm.loop);

    /* hand the windows back in order so a replacement finds them intact */
    unsigned long last = wm.focus ? wm.focus->win : None;
    while (wm.stack) client_unmanage(wm.stack->data, false);
    comp_finish();
    night_finish();
    XChangeProperty(wm.dpy, wm.root, A(_NET_ACTIVE_WINDOW), XA_WINDOW, 32, PropModeReplace, (unsigned char *)&last, 1);
    XSetInputFocus(wm.dpy, PointerRoot, RevertToPointerRoot, CurrentTime);
    XCloseDisplay(wm.dpy);
    if (wm.restart) {
        char *again[] = { "cheetah-wm", NULL };
        execv("/proc/self/exe", again);
        perror("cheetah-wm: restarting");
        return 1;
    }
    return 0;
}
