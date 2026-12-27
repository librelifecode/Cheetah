/* X11: see x11.h. */
#include "x11.h"

#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <dlfcn.h>
#include <gdk/gdkx.h>

namespace x11 {
static Display *dpy() { static Display *d = XOpenDisplay(nullptr); return d; }
static int quiet(Display *, XErrorEvent *) { return 0; }
struct Trap {                                               // windows come and go; errors on this connection are never fatal
    XErrorHandler old = XSetErrorHandler(quiet);
    ~Trap() { XSync(dpy(), False); XSetErrorHandler(old); }
};
unsigned long atom(const char *n) { return dpy() ? XInternAtom(dpy(), n, False) : 0; }
unsigned long root() { return dpy() ? DefaultRootWindow(dpy()) : 0; }

static unsigned char *get(unsigned long win, const char *name, int want, unsigned long *n)
{
    if (!dpy() || !win) return nullptr;
    Atom t; int f = 0; unsigned long left; unsigned char *p = nullptr;
    *n = 0;
    Trap trap;
    if (XGetWindowProperty(dpy(), win, atom(name), 0, 1 << 20, False, AnyPropertyType, &t, &f, n, &left, &p) || !p || !*n || f != want) { if (p) XFree(p); return nullptr; }
    return p;
}

std::optional<Vec<unsigned long>> longs(unsigned long win, const char *name)
{
    unsigned long n;
    unsigned char *p = get(win, name, 32, &n);
    if (!p) return {};
    Vec<unsigned long> v((unsigned long *)p, (unsigned long *)p + n);
    for (auto &x : v) x &= 0xffffffff;
    XFree(p);
    return v;
}

std::optional<Str> bytes(unsigned long win, const char *name)
{
    unsigned long n;
    unsigned char *p = get(win, name, 8, &n);
    if (!p) return {};
    Str s((char *)p, n);
    XFree(p);
    return s;
}

Str text(unsigned long win, const char *name) { auto b = bytes(win, name); return b ? valid(b->c_str()) : ""; }

void set_longs(unsigned long win, const char *name, const Vec<unsigned long> &v, const char *kind)
{
    if (!dpy()) return;
    Trap trap;
    XChangeProperty(dpy(), win, atom(name), atom(kind), 32, PropModeReplace, (const unsigned char *)v.data(), v.size());
}

void remove(unsigned long win, const char *name) { if (dpy()) { Trap trap; XDeleteProperty(dpy(), win, atom(name)); } }

void message(unsigned long win, const char *name, const Vec<long> &data)
{
    if (!dpy()) return;
    XEvent e = {};
    e.xclient.type = ClientMessage; e.xclient.send_event = True; e.xclient.display = dpy(); e.xclient.window = win; e.xclient.message_type = atom(name); e.xclient.format = 32;
    for (size_t i = 0; i < 5 && i < data.size(); i++) e.xclient.data.l[i] = data[i];
    Trap trap;
    XSendEvent(dpy(), root(), False, SubstructureNotifyMask | SubstructureRedirectMask, &e);
}

bool press(const Strs &keys)
{
    static auto fake = [] { void *l = dlopen("libXtst.so.6", RTLD_NOW); return l ? (int (*)(Display *, unsigned, int, unsigned long))dlsym(l, "XTestFakeKeyEvent") : nullptr; }();
    if (!fake || !dpy()) return false;
    Vec<unsigned> codes;
    for (auto &k : keys) { codes.push_back(XKeysymToKeycode(dpy(), XStringToKeysym(k.c_str()))); if (!codes.back()) return false; }
    for (auto c : codes) fake(dpy(), c, 1, 0);
    for (size_t i = codes.size(); i--;) fake(dpy(), codes[i], 0, 0);
    XSync(dpy(), False);
    return true;
}

void kill(unsigned long win) { if (dpy()) { Trap trap; XKillClient(dpy(), win); } }

bool geometry(unsigned long win, int r[4])
{
    if (!dpy()) return false;
    Window w; int x, y; unsigned a, b, c, d;
    Trap trap;
    if (!XGetGeometry(dpy(), win, &w, &x, &y, &a, &b, &c, &d) || !XTranslateCoordinates(dpy(), win, root(), 0, 0, &x, &y, &w)) return false;
    r[0] = x; r[1] = y; r[2] = a; r[3] = b;
    return true;
}

unsigned long xid(GdkWindow *w) { return w ? gdk_x11_window_get_xid(w) : 0; }
}
