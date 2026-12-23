/* cheetah-tray: hosts classic (XEmbed) tray icons in one small window.
 *
 * The menu bar starts it and embeds that window. It prints
 *     window <xid>        once
 *     width <pixels>      whenever the row of icons changes
 * and quits when its stdin closes, i.e. when the menu bar goes away. */
#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define MAX_ICONS 64
#define H 22
#define ICON 18
#define CELL 24

static Display *dpy;
static Window root, box, icons[MAX_ICONS];
static int n_icons;
static Atom opcode, manager, xembed, sel, info;

static int quiet(Display *d, XErrorEvent *e) { (void)d; (void)e; return 0; }

static void layout(void)
{
    for (int i = 0; i < n_icons; i++) XMoveResizeWindow(dpy, icons[i], i * CELL + (CELL - ICON) / 2, (H - ICON) / 2, ICON, ICON);
    XResizeWindow(dpy, box, n_icons ? n_icons * CELL : 1, H);
    printf("width %d\n", n_icons * CELL);
    fflush(stdout);
}

static void drop(Window w)
{
    for (int i = 0; i < n_icons; i++)
        if (icons[i] == w) {
            memmove(icons + i, icons + i + 1, (n_icons - i - 1) * sizeof *icons);
            n_icons--;
            layout();
            return;
        }
}

static int wants_map(Window w)
{
    Atom t;
    int f, r = 1;
    unsigned long n, left;
    unsigned char *d = NULL;
    if (XGetWindowProperty(dpy, w, info, 0, 2, False, info, &t, &f, &n, &left, &d) == Success && d) {
        if (f == 32 && n >= 2) r = ((long *)d)[1] & 1;
        XFree(d);
    }
    return r;
}

static void dock(Window w)
{
    XWindowAttributes a;
    if (n_icons >= MAX_ICONS || !XGetWindowAttributes(dpy, w, &a)) return;
    for (int i = 0; i < n_icons; i++) if (icons[i] == w) return;
    XSelectInput(dpy, w, StructureNotifyMask | PropertyChangeMask);
    XSetWindowBorderWidth(dpy, w, 0);
    XWithdrawWindow(dpy, w, DefaultScreen(dpy));
    XReparentWindow(dpy, w, box, 0, 0);
    if (a.depth == DefaultDepth(dpy, DefaultScreen(dpy))) XSetWindowBackgroundPixmap(dpy, w, ParentRelative);
    XAddToSaveSet(dpy, w);
    icons[n_icons++] = w;
    layout();
    XClientMessageEvent m = { .type = ClientMessage, .window = w, .message_type = xembed, .format = 32,
                              .data.l = { CurrentTime, 0 /* EMBEDDED_NOTIFY */, 0, (long)box, 0 } };
    XSendEvent(dpy, w, False, NoEventMask, (XEvent *)&m);
    if (wants_map(w)) XMapRaised(dpy, w);
    XSync(dpy, False);
}

/* the menu bar's pinstripes, so that see-through icons blend in; "dark" or "light" on stdin
   switches them, and "plain" after it leaves them out */
static Pixmap make_tile(int dark, int plain)
{
    int s = DefaultScreen(dpy);
    Pixmap tile = XCreatePixmap(dpy, root, 1, H, DefaultDepth(dpy, s));
    GC gc = XCreateGC(dpy, tile, 0, NULL);
    for (int y = 0; y < H; y++) {
        unsigned long c = dark ? (y == H - 1 ? 0x101011 : plain ? 0x323336 : y % 4 < 2 ? 0x36373a : 0x2d2e31)
                               : (y == H - 1 ? 0xb0b0b0 : plain ? 0xf6f6f6 : y % 4 < 2 ? 0xffffff : 0xececec);
        XSetForeground(dpy, gc, c);
        XDrawPoint(dpy, tile, gc, 0, y);
    }
    XFreeGC(dpy, gc);
    return tile;
}

static void set_look(int dark, int plain)
{
    Pixmap tile = make_tile(dark, plain);
    XSetWindowBackgroundPixmap(dpy, box, tile);
    XFreePixmap(dpy, tile);
    XClearArea(dpy, box, 0, 0, 0, 0, True);
    for (int i = 0; i < n_icons; i++) XClearArea(dpy, icons[i], 0, 0, 0, 0, True);   /* see-through icons draw again */
}

int main(int argc, char **argv)
{
    if (!(dpy = XOpenDisplay(NULL))) return 1;
    XSetErrorHandler(quiet);
    int s = DefaultScreen(dpy);
    char name[40];
    root = RootWindow(dpy, s);
    snprintf(name, sizeof name, "_NET_SYSTEM_TRAY_S%d", s);
    sel = XInternAtom(dpy, name, False);
    opcode = XInternAtom(dpy, "_NET_SYSTEM_TRAY_OPCODE", False);
    manager = XInternAtom(dpy, "MANAGER", False);
    xembed = XInternAtom(dpy, "_XEMBED", False);
    info = XInternAtom(dpy, "_XEMBED_INFO", False);
    if (XGetSelectionOwner(dpy, sel)) { fprintf(stderr, "cheetah-tray: another tray is running\n"); return 1; }

    int dark = 0, plain = 0;
    for (int i = 1; i < argc; i++) { dark |= !strcmp(argv[i], "--dark"); plain |= !strcmp(argv[i], "--plain"); }
    Pixmap tile = make_tile(dark, plain);
    XSetWindowAttributes at = { .background_pixmap = tile, .event_mask = SubstructureNotifyMask | StructureNotifyMask };
    box = XCreateWindow(dpy, root, -100, -100, 1, H, 0, CopyFromParent, InputOutput, CopyFromParent, CWBackPixmap | CWEventMask, &at);
    long horiz = 0;
    XChangeProperty(dpy, box, XInternAtom(dpy, "_NET_SYSTEM_TRAY_ORIENTATION", False), XA_CARDINAL, 32, PropModeReplace, (unsigned char *)&horiz, 1);
    XSetSelectionOwner(dpy, sel, box, CurrentTime);
    if (XGetSelectionOwner(dpy, sel) != box) return 1;
    XClientMessageEvent m = { .type = ClientMessage, .window = root, .message_type = manager, .format = 32, .data.l = { CurrentTime, (long)sel, (long)box } };
    XSendEvent(dpy, root, False, StructureNotifyMask, (XEvent *)&m);
    printf("window %lu\n", box);
    fflush(stdout);

    for (;;) {
        while (XPending(dpy)) {
            XEvent e;
            XNextEvent(dpy, &e);
            if (e.type == ClientMessage && e.xclient.message_type == opcode && e.xclient.data.l[1] == 0) dock((Window)e.xclient.data.l[2]);
            else if (e.type == DestroyNotify) { if (e.xdestroywindow.window == box) return 0; drop(e.xdestroywindow.window); }
            else if (e.type == ReparentNotify && e.xreparent.window != box && e.xreparent.parent != box) drop(e.xreparent.window);
            else if (e.type == PropertyNotify && e.xproperty.atom == info) { if (wants_map(e.xproperty.window)) XMapRaised(dpy, e.xproperty.window); else XUnmapWindow(dpy, e.xproperty.window); }
            else if (e.type == ConfigureNotify && e.xconfigure.window != box && (e.xconfigure.width != ICON || e.xconfigure.height != ICON)) layout();
            else if (e.type == SelectionClear) return 0;
        }
        XFlush(dpy);
        struct pollfd p[2] = { { ConnectionNumber(dpy), POLLIN, 0 }, { 0, POLLIN, 0 } };
        if (poll(p, 2, -1) < 0) return 0;
        if (p[1].revents) {
            char b[64];
            ssize_t r = read(0, b, sizeof b - 1);
            if (r <= 0) break;
            while (r > 0 && b[r - 1] == '\n') r--;
            b[r] = 0;
            char *l = strrchr(b, '\n');                       /* the last line is what counts */
            l = l ? l + 1 : b;
            if (!strncmp(l, "light", 5) || !strncmp(l, "dark", 4)) set_look(*l == 'd', strstr(l, "plain") != NULL);
        }
        if (p[0].revents & (POLLHUP | POLLERR)) return 0;
    }
    for (int i = 0; i < n_icons; i++) { XUnmapWindow(dpy, icons[i]); XReparentWindow(dpy, icons[i], root, 0, 0); }
    XSync(dpy, False);
    return 0;
}
