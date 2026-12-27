/* EWMH / ICCCM root properties and client messages. */
#include "wm.h"
#include <stdio.h>
#include <string.h>

unsigned char *get_prop(Window w, Atom prop, Atom type, int *fmt, unsigned long *n)
{
    Atom at;
    unsigned long left;
    unsigned char *d = NULL;
    *n = 0;
    if (XGetWindowProperty(wm.dpy, w, prop, 0, 1 << 22, False, type, &at, fmt, n, &left, &d) != Success) return NULL;
    if (at == None || (type != AnyPropertyType && at != type) || !*n) { if (d) XFree(d); *n = 0; return NULL; }
    if (*fmt != 32 && (type == XA_CARDINAL || type == XA_ATOM || type == XA_WINDOW)) { XFree(d); *n = 0; return NULL; }
    return d;
}

bool get_card(Window w, Atom prop, Atom type, unsigned long *out)
{
    int fmt;
    unsigned long n;
    unsigned char *d = get_prop(w, prop, type, &fmt, &n);
    bool ok = d && fmt == 32 && n;
    if (ok) *out = *(unsigned long *)d;
    if (d) XFree(d);
    return ok;
}

char *get_text(Window w, Atom prop)
{
    XTextProperty tp;
    char *out = NULL;
    if (!XGetTextProperty(wm.dpy, w, &tp, prop) || !tp.nitems) return NULL;
    if (tp.encoding == A(UTF8_STRING)) {
        out = g_utf8_make_valid((char *)tp.value, tp.nitems);
    } else {
        char **list = NULL;
        int n = 0;
        if (Xutf8TextPropertyToTextList(wm.dpy, &tp, &list, &n) >= 0 && n > 0) out = g_utf8_make_valid(list[0], -1);
        if (list) XFreeStringList(list);
    }
    XFree(tp.value);
    return out;
}

void set_card(Window w, Atom prop, Atom type, const long *v, int n)
{
    XChangeProperty(wm.dpy, w, prop, type, 32, PropModeReplace, (unsigned char *)v, n);
}

void ewmh_init(void)
{
    static const int sup[] = {
        A__NET_SUPPORTED, A__NET_SUPPORTING_WM_CHECK, A__NET_WM_NAME, A__NET_CLIENT_LIST, A__NET_CLIENT_LIST_STACKING,
        A__NET_ACTIVE_WINDOW, A__NET_NUMBER_OF_DESKTOPS, A__NET_CURRENT_DESKTOP, A__NET_DESKTOP_NAMES,
        A__NET_DESKTOP_GEOMETRY, A__NET_DESKTOP_VIEWPORT, A__NET_WORKAREA, A__NET_SHOWING_DESKTOP, A__NET_CLOSE_WINDOW,
        A__NET_MOVERESIZE_WINDOW, A__NET_WM_MOVERESIZE, A__NET_RESTACK_WINDOW, A__NET_REQUEST_FRAME_EXTENTS,
        A__NET_FRAME_EXTENTS, A__NET_WM_DESKTOP, A__NET_WM_WINDOW_TYPE, A__NET_WM_WINDOW_TYPE_NORMAL,
        A__NET_WM_WINDOW_TYPE_DIALOG, A__NET_WM_WINDOW_TYPE_UTILITY, A__NET_WM_WINDOW_TYPE_TOOLBAR,
        A__NET_WM_WINDOW_TYPE_MENU, A__NET_WM_WINDOW_TYPE_SPLASH, A__NET_WM_WINDOW_TYPE_DOCK,
        A__NET_WM_WINDOW_TYPE_DESKTOP, A__NET_WM_WINDOW_TYPE_NOTIFICATION, A__NET_WM_STATE, A__NET_WM_STATE_MODAL,
        A__NET_WM_STATE_STICKY, A__NET_WM_STATE_MAXIMIZED_VERT, A__NET_WM_STATE_MAXIMIZED_HORZ, A__NET_WM_STATE_SHADED,
        A__NET_WM_STATE_SKIP_TASKBAR, A__NET_WM_STATE_SKIP_PAGER, A__NET_WM_STATE_HIDDEN, A__NET_WM_STATE_FULLSCREEN,
        A__NET_WM_STATE_ABOVE, A__NET_WM_STATE_BELOW, A__NET_WM_STATE_DEMANDS_ATTENTION, A__NET_WM_STATE_FOCUSED,
        A__NET_WM_ALLOWED_ACTIONS, A__NET_WM_ACTION_MOVE, A__NET_WM_ACTION_RESIZE, A__NET_WM_ACTION_MINIMIZE,
        A__NET_WM_ACTION_SHADE, A__NET_WM_ACTION_STICK, A__NET_WM_ACTION_MAXIMIZE_HORZ, A__NET_WM_ACTION_MAXIMIZE_VERT,
        A__NET_WM_ACTION_FULLSCREEN, A__NET_WM_ACTION_CHANGE_DESKTOP, A__NET_WM_ACTION_CLOSE, A__NET_WM_ACTION_ABOVE,
        A__NET_WM_ACTION_BELOW, A__NET_WM_STRUT, A__NET_WM_STRUT_PARTIAL, A__NET_WM_ICON, A__NET_WM_ICON_GEOMETRY,
        A__NET_WM_PID, A__NET_WM_PING, A__NET_WM_SYNC_REQUEST, A__NET_WM_USER_TIME, A__NET_WM_WINDOW_OPACITY,
        A__GTK_FRAME_EXTENTS, A__GTK_SHOW_WINDOW_MENU, A__GTK_WORKAREAS,
    };
    Atom v[G_N_ELEMENTS(sup)];
    for (unsigned i = 0; i < G_N_ELEMENTS(sup); i++) v[i] = atoms[sup[i]];
    XChangeProperty(wm.dpy, wm.root, A(_NET_SUPPORTED), XA_ATOM, 32, PropModeReplace, (unsigned char *)v, G_N_ELEMENTS(sup));
    long c = wm.check, zero[2] = { 0, 0 };
    set_card(wm.root, A(_NET_SUPPORTING_WM_CHECK), XA_WINDOW, &c, 1);
    set_card(wm.check, A(_NET_SUPPORTING_WM_CHECK), XA_WINDOW, &c, 1);
    XChangeProperty(wm.dpy, wm.check, A(_NET_WM_NAME), A(UTF8_STRING), 8, PropModeReplace, (unsigned char *)"Cheetah", 7);
    set_card(wm.root, A(_NET_DESKTOP_VIEWPORT), XA_CARDINAL, zero, 2);
    set_card(wm.root, A(_NET_SHOWING_DESKTOP), XA_CARDINAL, zero, 1);
    unsigned long cur;
    if (get_card(wm.root, A(_NET_CURRENT_DESKTOP), XA_CARDINAL, &cur) && (int)cur < wm.cfg.workspaces) wm.desktop = cur;
    ewmh_desktops();
    ewmh_workarea();
}

void ewmh_client_lists(void)
{
    int n = g_list_length(wm.clients), i = 0;
    long *v = g_new(long, n + 1);
    for (GList *l = wm.clients; l; l = l->next) v[i++] = ((Client *)l->data)->win;
    set_card(wm.root, A(_NET_CLIENT_LIST), XA_WINDOW, v, i);
    i = 0;
    for (GList *l = wm.stack; l; l = l->next) if (((Client *)l->data)->type == T_DESKTOP) v[i++] = ((Client *)l->data)->win;
    for (GList *l = wm.stack; l; l = l->next) if (((Client *)l->data)->type != T_DESKTOP) v[i++] = ((Client *)l->data)->win;
    set_card(wm.root, A(_NET_CLIENT_LIST_STACKING), XA_WINDOW, v, i);
    g_free(v);
}

void ewmh_active(void)
{
    long v = wm.focus ? wm.focus->win : None;
    set_card(wm.root, A(_NET_ACTIVE_WINDOW), XA_WINDOW, &v, 1);
}

void ewmh_desktops(void)
{
    long n = wm.cfg.workspaces, c = wm.desktop, g[2] = { wm.sw, wm.sh };
    set_card(wm.root, A(_NET_NUMBER_OF_DESKTOPS), XA_CARDINAL, &n, 1);
    set_card(wm.root, A(_NET_CURRENT_DESKTOP), XA_CARDINAL, &c, 1);
    set_card(wm.root, A(_NET_DESKTOP_GEOMETRY), XA_CARDINAL, g, 2);
    GString *s = g_string_new(NULL);
    for (int i = 0; i < n; i++) {
        char buf[32];
        int k = snprintf(buf, sizeof buf, "Desktop %d", i + 1);
        g_string_append_len(s, buf, k + 1);
    }
    XChangeProperty(wm.dpy, wm.root, A(_NET_DESKTOP_NAMES), A(UTF8_STRING), 8, PropModeReplace, (unsigned char *)s->str, s->len);
    g_string_free(s, TRUE);
}

void ewmh_workarea(void)
{
    /* one rectangle for all monitors: what the bars along the outer edges leave. Bars between two monitors would cut it in half */
    int l = 0, t = 0, ri = wm.sw, b = wm.sh;
    long *per = g_new(long, 4 * wm.nmon);
    for (int i = 0; i < wm.nmon; i++) {
        Rect m = wm.mon[i].r, a = monitor_workarea(&wm.mon[i]);
        per[4 * i] = a.x; per[4 * i + 1] = a.y; per[4 * i + 2] = a.w; per[4 * i + 3] = a.h;
        if (m.x <= 0) l = MAX(l, a.x);
        if (m.y <= 0) t = MAX(t, a.y);
        if (m.x + m.w >= wm.sw) ri = MIN(ri, a.x + a.w);
        if (m.y + m.h >= wm.sh) b = MIN(b, a.y + a.h);
    }
    if (ri - l < 100 || b - t < 100) { l = t = 0; ri = wm.sw; b = wm.sh; }
    Rect r = { l, t, ri - l, b - t };
    long *v = g_new(long, 4 * wm.cfg.workspaces);
    for (int i = 0; i < wm.cfg.workspaces; i++) { v[4 * i] = r.x; v[4 * i + 1] = r.y; v[4 * i + 2] = r.w; v[4 * i + 3] = r.h; }
    set_card(wm.root, A(_NET_WORKAREA), XA_CARDINAL, v, 4 * wm.cfg.workspaces);
    for (int i = 0; i < wm.cfg.workspaces; i++) {                /* and one for each monitor, the way GTK reads them */
        char name[32];
        snprintf(name, sizeof name, "_GTK_WORKAREAS_D%d", i);
        set_card(wm.root, XInternAtom(wm.dpy, name, False), XA_CARDINAL, per, 4 * wm.nmon);
    }
    g_free(v); g_free(per);
}

static bool want(long action, bool cur) { return action == 1 || (action == 2 && !cur); }

static void change_state(Client *c, long act, Atom a, Atom b)
{
    bool v = c->max_v, h = c->max_h;
#define IS(n) (a == A(n) || b == A(n))
    if (IS(_NET_WM_STATE_MAXIMIZED_VERT)) v = want(act, v);
    if (IS(_NET_WM_STATE_MAXIMIZED_HORZ)) h = want(act, h);
    if (v != c->max_v || h != c->max_h) client_zoom(c, v, h);
    if (IS(_NET_WM_STATE_FULLSCREEN)) client_fullscreen(c, want(act, c->fullscreen));
    if (IS(_NET_WM_STATE_SHADED)) client_shade(c, want(act, c->shaded));
    if (IS(_NET_WM_STATE_SKIP_TASKBAR)) c->skip_taskbar = want(act, c->skip_taskbar);
    if (IS(_NET_WM_STATE_SKIP_PAGER)) c->skip_pager = want(act, c->skip_pager);
    if (IS(_NET_WM_STATE_MODAL)) c->modal = want(act, c->modal);
    if (IS(_NET_WM_STATE_DEMANDS_ATTENTION)) c->urgent = want(act, c->urgent) && c != wm.focus;
    if (IS(_NET_WM_STATE_STICKY)) client_set_desktop(c, want(act, c->desktop == ALL_DESKTOPS) ? ALL_DESKTOPS : wm.desktop);
    if (IS(_NET_WM_STATE_ABOVE)) { c->above = want(act, c->above); if (c->above) c->below = false; restack(); }
    if (IS(_NET_WM_STATE_BELOW)) { c->below = want(act, c->below); if (c->below) c->above = false; restack(); }
#undef IS
    client_update_state(c);
}

void ewmh_client_message(XClientMessageEvent *e)
{
    Atom t = e->message_type;
    long *d = e->data.l;
    if (e->format != 32) return;
    if (t == A(_NET_CURRENT_DESKTOP)) { set_desktop(d[0]); return; }
    if (t == A(_NET_SHOWING_DESKTOP)) { show_desktop(d[0]); return; }
    if (t == A(_CHEETAH_EXPOSE)) { expose_toggle(d[0]); return; }
    if (t == A(_NET_REQUEST_FRAME_EXTENTS)) {
        long v[4] = { BORDER, BORDER, TITLE_H, BORDER };
        set_card(e->window, A(_NET_FRAME_EXTENTS), XA_CARDINAL, v, 4);
        return;
    }
    if (t == A(WM_PROTOCOLS) && (Atom)d[0] == A(_NET_WM_PING)) return;

    Client *c = client_from_window(e->window);
    if (!c) return;
    if (t == A(_NET_ACTIVE_WINDOW)) {
        if (d[1]) wm.last_time = d[1];
        client_activate(c, d[1] ? (Time)d[1] : wm.last_time);
    } else if (t == A(_NET_CLOSE_WINDOW)) client_close(c, d[0]);
    else if (t == A(_NET_WM_STATE)) change_state(c, d[0], d[1], d[2]);
    else if (t == A(WM_CHANGE_STATE) && d[0] == IconicState) client_minimize(c, true, false);
    else if (t == A(_NET_WM_DESKTOP)) client_set_desktop(c, d[0] == -1 || (d[0] & 0xFFFFFFFF) == ALL_DESKTOPS ? ALL_DESKTOPS : (unsigned)d[0]);
    else if (t == A(_NET_WM_MOVERESIZE)) begin_drag(c, d[2], d[0], d[1], false);
    else if (t == A(_NET_RESTACK_WINDOW)) { if (d[2] == Below) client_lower(c); else client_raise(c); }
    else if (t == A(_CHEETAH_HIDE_APP)) client_hide_app(c, d[0]);
    else if (t == A(_CHEETAH_THUMBNAIL)) comp_publish_thumbnail(c);       /* the Dock wants to show the window as it is now */
    else if (t == A(_GTK_SHOW_WINDOW_MENU)) {
        char cmd[160];
        snprintf(cmd, sizeof cmd, "cheetah-ctl window-menu %lu", c->win);
        spawn(cmd);
    } else if (t == A(_NET_MOVERESIZE_WINDOW)) {
        Rect r = c->g;
        long f = d[0];
        if (f & 1 << 8) r.x = d[1] + c->fl;
        if (f & 1 << 9) r.y = d[2] + c->ft;
        if (f & 1 << 10) r.w = d[3];
        if (f & 1 << 11) r.h = d[4];
        client_move_resize(c, client_constrain(c, r));
    }
}
