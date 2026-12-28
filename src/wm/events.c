/* X event dispatch, interactive move and resize. */
#include "wm.h"
#include <X11/XKBlib.h>
#include <X11/extensions/Xrandr.h>
#include <X11/extensions/shape.h>
#include <gio/gio.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- interactive move / resize ------------------------------------------ */

static void sync_request(Client *c)
{
    if (!c->sync_counter) return;
    c->sync_value++;
    c->sync_wait = true;
    c->sync_time = g_get_monotonic_time();
    XClientMessageEvent m = { .type = ClientMessage, .window = c->win, .message_type = A(WM_PROTOCOLS), .format = 32,
        .data.l = { A(_NET_WM_SYNC_REQUEST), wm.last_time, c->sync_value & 0xFFFFFFFF, c->sync_value >> 32 } };
    XSendEvent(wm.dpy, c->win, False, NoEventMask, (XEvent *)&m);
}

static void drag_update(void)
{
    Client *c = wm.drag;
    int px = wm.drag_px, py = wm.drag_py, dx = px - wm.drag_x, dy = py - wm.drag_y;
    Rect r = wm.drag_g;
    if (!wm.drag_moved) {
        if (abs(dx) < 4 && abs(dy) < 4) return;
        wm.drag_moved = true;
        if (!wm.drag_resize && ((c->max_v || c->max_h) || c->tile)) {
            /* pulling a zoomed window loose: it shrinks under the pointer */
            double f = (double)(px - c->g.x) / MAX(1, c->g.w);
            int gy = py - c->g.y;
            client_zoom(c, false, false);
            comp_zoom_cancel(c);                         /* it has to follow the pointer at once */
            wm.drag_g = (Rect){ px - (int)(f * c->g.w), py - gy, c->g.w, c->g.h };
            wm.drag_x = px; wm.drag_y = py;
            r = wm.drag_g;
            dx = dy = 0;
        }
    }
    if (wm.drag_resize) {
        if (c->sync_wait && g_get_monotonic_time() - c->sync_time < 150000) return;
        int e = wm.drag_edge;
        bool w = e == EDGE_NW || e == EDGE_W || e == EDGE_SW, ea = e == EDGE_NE || e == EDGE_E || e == EDGE_SE;
        bool n = e == EDGE_NW || e == EDGE_N || e == EDGE_NE, s = e == EDGE_SW || e == EDGE_S || e == EDGE_SE;
        r.w += ea ? dx : w ? -dx : 0;
        r.h += s ? dy : n ? -dy : 0;
        c->max_v = c->max_h = false;
        c->tile = TILE_NONE;
        r = client_constrain(c, r);
        if (w) r.x = wm.drag_g.x + wm.drag_g.w - r.w;
        if (n) r.y = wm.drag_g.y + wm.drag_g.h - r.h;
        if (n) {                                      /* not up under the menu bar */
            Rect wa = workarea_for(c);
            int top = wa.y + c->ft;
            if (r.y < top && wm.drag_g.y >= top) { r.h -= top - r.y; r.y = top; }
        }
        if (r.x == c->g.x && r.y == c->g.y && r.w == c->g.w && r.h == c->g.h) return;
        sync_request(c);
        client_move_resize(c, r);
        return;
    }

    r.x += dx;
    r.y += dy;
    Monitor *m = monitor_at(px, py);
    Rect wa = monitor_workarea(m);
    int ow = r.w + c->fl + c->fr, oh = (c->shaded ? 0 : r.h + c->fb) + c->ft;
    if (r.y - c->ft + c->csd.y < wa.y) r.y = wa.y + c->ft - c->csd.y;
    if (!c->has_csd) {                                /* stick lightly to the edges */
        if (abs(r.x - c->fl - wa.x) < 8) r.x = wa.x + c->fl;
        if (abs(r.x - c->fl + ow - wa.x - wa.w) < 8) r.x = wa.x + wa.w - ow + c->fl;
        if (abs(r.y - c->ft + oh - wa.y - wa.h) < 8) r.y = wa.y + wa.h - oh + c->ft;
    }
    client_move_resize(c, (Rect){ r.x, r.y, c->g.w, c->g.h });

    Tile t = TILE_NONE;
    if (wm.cfg.snap && c->can_resize && !c->sheet) {
        bool l = px <= m->r.x + 1, ri = px >= m->r.x + m->r.w - 2;
        bool top = py < m->r.y + m->r.h / 5, bot = py > m->r.y + m->r.h * 4 / 5;
        /* only at the outer edges, so dragging between monitors stays smooth */
        if (l && monitor_at(px - 4, py) != m) l = false;
        if (ri && monitor_at(px + 4, py) != m) ri = false;
        if (l) t = top ? TILE_TL : bot ? TILE_BL : TILE_LEFT;
        else if (ri) t = top ? TILE_TR : bot ? TILE_BR : TILE_RIGHT;
        else if (py <= m->r.y + 1) t = TILE_MAX;
    }
    if (t != wm.drag_tile) {
        wm.drag_tile = t;
        Rect p = tile_rect(wa, t);
        comp_snap_preview(t ? &p : NULL);
    }
}

void begin_drag(Client *c, int edge, int rx, int ry, bool key)
{
    if (edge == EDGE_CANCEL) { if (wm.drag) end_drag(true); return; }
    if (wm.drag || c->fullscreen) return;
    bool resize = edge != EDGE_MOVE && edge != EDGE_KEYMOVE;
    if (edge == EDGE_KEYMOVE || edge == EDGE_KEYSIZE) key = true;
    if (edge == EDGE_KEYSIZE) edge = EDGE_SE;
    if (c->sheet && !resize && c->parent) c = c->parent;      /* a sheet is attached to its window */
    if (resize ? !c->can_resize || c->shaded : !c->can_move) return;
    if (c->type == T_DESKTOP || c->type == T_DOCK) return;

    Window r, ch;
    int wx, wy;
    unsigned mask;
    if (key || (!rx && !ry)) XQueryPointer(wm.dpy, wm.root, &r, &ch, &rx, &ry, &wx, &wy, &mask);
    Cursor cur = resize ? wm.cur_edge[edge] : key ? wm.cur_move : wm.cur_normal;
    if (XGrabPointer(wm.dpy, wm.root, False, ButtonReleaseMask | ButtonPressMask | PointerMotionMask, GrabModeAsync,
                     GrabModeAsync, None, cur, CurrentTime) != GrabSuccess) return;
    XGrabKeyboard(wm.dpy, wm.root, False, GrabModeAsync, GrabModeAsync, CurrentTime);
    wm.drag = c;
    wm.drag_resize = resize;
    wm.drag_edge = edge;
    wm.drag_key = key;
    wm.drag_x = wm.drag_px = rx;
    wm.drag_y = wm.drag_py = ry;
    wm.drag_g = c->g;
    wm.drag_moved = false;
    wm.drag_tile = TILE_NONE;
    c->sync_wait = false;
}

void end_drag(bool cancel)
{
    Client *c = wm.drag;
    if (!c) return;
    XUngrabPointer(wm.dpy, CurrentTime);
    XUngrabKeyboard(wm.dpy, CurrentTime);
    comp_snap_preview(NULL);
    c->sync_wait = false;
    if (cancel) { if (wm.drag_moved || wm.drag_key) client_move_resize(c, wm.drag_g); }
    else if (wm.drag_moved || wm.drag_key) {
        if (!wm.drag_key) drag_update();
        if (wm.drag_tile) client_tile(c, wm.drag_tile);
    }
    wm.drag = NULL;
    client_update_state(c);
}

/* ---- mouse ----------------------------------------------------------------- */

static int halo_edge(Client *c, int rx, int ry)
{
    int x0 = c->g.x - c->fl, y0 = c->g.y - c->ft, x1 = c->g.x + c->g.w + c->fr, y1 = c->g.y + c->g.h + c->fb;
    int k = 14;
    bool l = rx < x0 + (ry < y0 || ry >= y1 ? k : 0), r = rx >= x1 - (ry < y0 || ry >= y1 ? k : 0);
    bool t = ry < y0 + (rx < x0 || rx >= x1 ? k : 0), b = ry >= y1 - (rx < x0 || rx >= x1 ? k : 0);
    if (t && l) return EDGE_NW;
    if (t && r) return EDGE_NE;
    if (b && l) return EDGE_SW;
    if (b && r) return EDGE_SE;
    return t ? EDGE_N : b ? EDGE_S : l ? EDGE_W : EDGE_E;
}

static void title_double_click(Client *c, bool slow)
{
    const char *a = wm.cfg.double_click;
    if (!strcmp(a, "minimize")) client_minimize(c, true, slow);
    else if (!strcmp(a, "shade")) client_shade(c, !c->shaded);
    else if (!strcmp(a, "zoom") && c->can_zoom) client_zoom(c, !(c->max_v && c->max_h), !(c->max_v && c->max_h));
}

static void button_press(XButtonEvent *e)
{
    static Time last_click;
    static Window last_win;
    wm.last_time = e->time;
    if (expose_active()) return;                      /* the choice is made on release */
    if (wm.drag) { if (wm.drag_key) end_drag(false); return; }

    for (GList *l = wm.clients; l; l = l->next) {
        Client *c = l->data;
        if (e->window == c->halo) {
            if (e->button == 1) { client_activate(c, e->time); begin_drag(c, halo_edge(c, e->x_root, e->y_root), e->x_root, e->y_root, false); }
            return;
        }
        if (e->window == c->win) {                    /* from one of our passive grabs */
            unsigned mods = e->state & (ShiftMask | ControlMask | Mod1Mask | Mod4Mask);
            if (wm.cfg.mouse_mod && mods == wm.cfg.mouse_mod && c->type != T_DESKTOP) {
                XAllowEvents(wm.dpy, AsyncPointer, e->time);
                client_activate(c, e->time);
                if (e->button == 1) begin_drag(c, EDGE_MOVE, e->x_root, e->y_root, false);
                else if (e->button == 3) {
                    bool right = e->x_root > c->g.x + c->g.w / 2, down = e->y_root > c->g.y + c->g.h / 2;
                    begin_drag(c, down ? right ? EDGE_SE : EDGE_SW : right ? EDGE_NE : EDGE_NW, e->x_root, e->y_root, false);
                }
                return;
            }
            if (c != wm.focus) client_activate(c, e->time);
            XAllowEvents(wm.dpy, ReplayPointer, e->time);
            return;
        }
        if (e->window == c->frame) {
            if (e->subwindow == c->win || !c->decorated) return;
            Button_ hit = frame_hit(c, e->x, e->y);
            if (e->button == 1 && hit != BTN_NONE) { c->pressed = c->hot = hit; frame_draw(c); return; }
            if (e->button == 1) {
                if (e->y >= c->ft && !c->shaded) { begin_drag(c, halo_edge(c, e->x_root, e->y_root), e->x_root, e->y_root, false); return; }
                if (!(e->state & Mod4Mask)) client_activate(c, e->time);
                if (last_win == c->win && e->time - last_click < 350) { last_click = 0; title_double_click(c, e->state & ShiftMask); return; }
                last_click = e->time;
                last_win = c->win;
                begin_drag(c, EDGE_MOVE, e->x_root, e->y_root, false);
            } else if (e->button == 3) {
                client_activate(c, e->time);
                char cmd[64];
                snprintf(cmd, sizeof cmd, "cheetah-ctl window-menu %lu", c->win);
                spawn(cmd);
            } else if (e->button == 4) client_shade(c, true);
            else if (e->button == 5) client_shade(c, false);
            return;
        }
    }
}

static void toggle_toolbar(Client *c)
{
    /* our own apps export a "toggle-toolbar" action on the session bus */
    char *bus = get_text(c->win, XInternAtom(wm.dpy, "_GTK_UNIQUE_BUS_NAME", False));
    char *path = get_text(c->win, XInternAtom(wm.dpy, "_GTK_WINDOW_OBJECT_PATH", False));
    if (bus && path && g_dbus_is_name(bus) && path[0] == '/') {
        char *argv[] = { "gdbus", "call", "--session", "--dest", bus, "--object-path", path, "--method",
                         "org.gtk.Actions.Activate", "toggle-toolbar", "[]", "{}", NULL };
        g_spawn_async(NULL, argv, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, NULL, NULL);
    }
    g_free(bus); g_free(path);
}

static void button_release(XButtonEvent *e)
{
    wm.last_time = e->time;
    if (expose_active()) { expose_click(e->x_root, e->y_root, e->button); return; }
    if (wm.drag) { if (!wm.drag_key) { wm.drag_px = e->x_root; wm.drag_py = e->y_root; end_drag(false); } return; }
    Client *c = client_from_any(e->window);
    if (!c || c->pressed == BTN_NONE) return;
    Button_ b = c->pressed;
    c->pressed = BTN_NONE;
    bool ok = frame_hit(c, e->x, e->y) == b;
    frame_draw(c);
    if (!ok) return;
    if (b == BTN_CLOSE) client_close(c, e->time);
    else if (b == BTN_MIN) client_minimize(c, true, e->state & ShiftMask);
    else if (b == BTN_ZOOM) {
        if (e->state & Mod1Mask) client_fullscreen(c, true);
        else client_zoom(c, !(c->max_v && c->max_h), !(c->max_v && c->max_h));
    } else if (b == BTN_PILL) toggle_toolbar(c);
}

static void motion(XMotionEvent *e)
{
    XEvent n;
    while (XCheckTypedWindowEvent(wm.dpy, e->window, MotionNotify, &n)) *e = n.xmotion;
    wm.last_time = e->time;
    if (expose_active()) { expose_motion(e->x_root, e->y_root); return; }
    if (wm.drag) {
        if (!wm.drag_key) { wm.drag_px = e->x_root; wm.drag_py = e->y_root; drag_update(); }
        return;
    }
    Client *c = client_from_any(e->window);
    if (!c) return;
    if (e->window == c->halo) {
        static int last = -1;
        static Window lw;
        int edge = halo_edge(c, e->x_root, e->y_root);
        if (edge != last || lw != c->halo) XDefineCursor(wm.dpy, c->halo, wm.cur_edge[edge]);
        last = edge; lw = c->halo;
        return;
    }
    if (e->window != c->frame || !c->decorated) return;
    Button_ h = frame_hit(c, e->x, e->y);
    bool over = h >= BTN_CLOSE && h <= BTN_ZOOM;
    if (h != c->hot || over != c->hover) { c->hot = h; c->hover = over; frame_draw(c); }
}

/* ---- window requests ---------------------------------------------------------- */

static void configure_request(XConfigureRequestEvent *e)
{
    Client *c = client_from_window(e->window);
    if (!c) {
        XWindowChanges ch = { e->x, e->y, e->width, e->height, e->border_width, e->above, e->detail };
        XConfigureWindow(wm.dpy, e->window, e->value_mask, &ch);
        return;
    }
    if (e->value_mask & CWStackMode && !(e->value_mask & CWSibling) && c->type != T_DESKTOP) {
        if (e->detail == Above) client_raise(c);
        else if (e->detail == Below) client_lower(c);
    }
    bool fixed = c->max_v || c->max_h || c->fullscreen || c->tile;
    if (fixed || (wm.drag == c && wm.drag_resize)) {
        if (fixed && e->value_mask & CWWidth) {        /* honour it once the window is unzoomed */
            c->saved.w = e->width + (c->want_decor ? 2 * BORDER : 0);
        }
        client_send_configure(c);
        return;
    }
    Rect old = c->g;
    if (e->value_mask & CWWidth) c->g.w = MAX(1, e->width);
    if (e->value_mask & CWHeight) c->g.h = MAX(1, e->height);
    if ((e->value_mask & (CWX | CWY)) && !c->sheet) {
        int x = e->value_mask & CWX ? e->x : old.x - c->fl, y = e->value_mask & CWY ? e->y : old.y - c->ft;
        client_apply_gravity(c, x, y);
        if (!(e->value_mask & CWX)) c->g.x = old.x;
        if (!(e->value_mask & CWY)) c->g.y = old.y;
    } else if ((e->value_mask & (CWWidth | CWHeight)) && c->type == T_DIALOG && !c->sheet && c->mapped) {
        c->g.x = old.x - (c->g.w - old.w) / 2;        /* dialogs grow about their centre */
    }
    if (c->type != T_DOCK && c->type != T_DESKTOP) {
        Rect wa = workarea_for(c);
        if (!(e->value_mask & (CWX | CWY)) && c->decorated && c->mapped) {     /* growing must not push it off the screen */
            int b = c->g.y + c->g.h + BORDER - (wa.y + wa.h), r = c->g.x + c->g.w + BORDER - (wa.x + wa.w);
            if (b > 0 && old.y + old.h + BORDER <= wa.y + wa.h) c->g.y = MAX(wa.y + c->ft, c->g.y - b);
            if (r > 0 && old.x + old.w + BORDER <= wa.x + wa.w) c->g.x = MAX(wa.x + c->fl, c->g.x - r);
        }
        if (c->decorated && c->g.y - c->ft < wa.y) c->g.y = wa.y + c->ft;
    }
    if (c->sheet && c->parent) { client_position_sheets(c->parent); return; }
    client_apply_geometry(c);
    client_position_sheets(c);
}

static void property_notify(XPropertyEvent *e)
{
    if (e->window == wm.root) return;
    Client *c = client_from_window(e->window);
    if (!c) return;
    Atom a = e->atom;
    if (a == A(_NET_WM_USER_TIME)) return;
    if (a == A(_NET_WM_NAME) || a == XA_WM_NAME) { client_read_title(c); frame_draw(c); }
    else if (a == XA_WM_NORMAL_HINTS) {
        bool r = c->can_resize;
        client_read_hints(c);
        client_read_motif(c);
        if (r != c->can_resize) { client_apply_geometry(c); frame_draw(c); client_update_state(c); }
    }
    else if (a == XA_WM_HINTS) { bool u = c->urgent; client_read_flags(c); if (u != c->urgent) client_update_state(c); }
    else if (a == A(WM_PROTOCOLS)) client_read_protocols(c);
    else if (a == A(_NET_WM_ICON)) client_read_icon(c);
    else if (a == XA_WM_TRANSIENT_FOR) { if (!c->sheet) client_read_transient(c); }
    else if (a == A(_NET_WM_STRUT) || a == A(_NET_WM_STRUT_PARTIAL)) { client_read_strut(c); ewmh_workarea(); client_refit_all(); }
    else if (a == A(_CHEETAH_MODIFIED)) { unsigned long v = 0; get_card(c->win, a, XA_CARDINAL, &v); c->modified = v; frame_draw(c); }
    else if (a == A(_CHEETAH_TOOLBAR_PILL)) { unsigned long v = 0; get_card(c->win, a, XA_CARDINAL, &v); c->pill = v; frame_draw(c); }
    else if (a == A(_NET_WM_WINDOW_OPACITY)) comp_refresh_frame(c);
    else if (a == A(_MOTIF_WM_HINTS) || a == A(_GTK_FRAME_EXTENTS)) {
        bool d = c->decorated;
        Rect o = client_outer(c), k = c->csd;
        client_read_motif(c);
        client_read_csd(c);
        client_update_extents(c);
        if (d != c->decorated) {                      /* keep the outside where it was */
            c->g.x = o.x + c->fl - c->csd.x;
            c->g.y = o.y + c->ft - c->csd.y;
        }
        if (d != c->decorated || memcmp(&k, &c->csd, sizeof k)) {
            client_sync_shape(c);
            c->title_pw = 0;
            if ((c->max_v || c->max_h) || c->fullscreen || c->tile) client_refit_all();
            else client_apply_geometry(c);
            frame_draw(c);
            comp_refresh_frame(c);
        }
    }
}

static gboolean tell_shell(gpointer id)
{
    *(guint *)id = 0;
    spawn("cheetah-ctl displays-changed");      /* it puts back the arrangement kept for these monitors */
    return G_SOURCE_REMOVE;
}

static void output_changed(void)
{
    static guint id;
    if (id) g_source_remove(id);
    id = g_timeout_add(900, tell_shell, &id);
}

static void screen_changed(XEvent *e)
{
    XRRUpdateConfiguration(e);
    if (expose_showing()) expose_finish();
    arrange_monitors();
    comp_configure_screen();
    ewmh_desktops();
    ewmh_workarea();
    client_rescue_all();
    client_refit_all();
}

/* ---- dispatch ------------------------------------------------------------------- */

void handle_event(XEvent *e)
{
    Client *c;
    comp_event(e);
    switch (e->type) {
    case MapRequest:
        c = client_from_window(e->xmaprequest.window);
        if (!c) client_manage(e->xmaprequest.window, false);
        else if (c->iconic || c->app_hidden) client_activate(c, wm.last_time);
        else XMapWindow(wm.dpy, c->win);
        return;
    case ConfigureRequest: configure_request(&e->xconfigurerequest); return;
    case UnmapNotify:
        c = client_from_window(e->xunmap.window);
        if (!c) return;
        if (e->xunmap.send_event) { client_unmanage(c, true); return; }
        if (e->xunmap.event != c->frame) return;
        if (c->ignore_unmap) { c->ignore_unmap--; return; }
        client_unmanage(c, true);
        return;
    case DestroyNotify:
        if ((c = client_from_window(e->xdestroywindow.window))) client_unmanage(c, true);
        return;
    case ButtonPress: button_press(&e->xbutton); return;
    case ButtonRelease: button_release(&e->xbutton); return;
    case MotionNotify: motion(&e->xmotion); return;
    case KeyPress: keys_press(&e->xkey); return;
    case KeyRelease: keys_release(&e->xkey); return;
    case EnterNotify:
        wm.last_time = e->xcrossing.time;
        c = client_from_any(e->xcrossing.window);
        if (wm.cfg.sloppy && c && c != wm.focus && e->xcrossing.mode == NotifyNormal && e->xcrossing.detail != NotifyInferior &&
            c->type != T_DESKTOP && c->type != T_DOCK && !wm.drag) client_focus(c, e->xcrossing.time);
        return;
    case LeaveNotify:
        c = client_from_any(e->xcrossing.window);
        if (c && e->xcrossing.window == c->frame && (c->hover || c->hot != BTN_NONE) && c->pressed == BTN_NONE) {
            c->hover = false; c->hot = BTN_NONE; frame_draw(c);
        }
        return;
    case FocusIn:
        if (e->xfocus.mode == NotifyGrab || e->xfocus.mode == NotifyUngrab || e->xfocus.detail == NotifyPointer) return;
        if ((c = client_from_window(e->xfocus.window)) && c != wm.focus) {
            Window f;
            int rev;
            XGetInputFocus(wm.dpy, &f, &rev);
            if (f != c->win) return;                  /* stale: focus has moved on since */
            if (!wm.focus || client_same_app(c, wm.focus)) client_focus(c, wm.last_time);
            else client_focus(wm.focus, CurrentTime);  /* no stealing */
        }
        return;
    case Expose:
        if (!e->xexpose.count && (c = client_from_any(e->xexpose.window)) && e->xexpose.window == c->frame) frame_expose(c);
        return;
    case ClientMessage: ewmh_client_message(&e->xclient); return;
    case PropertyNotify: property_notify(&e->xproperty); return;
    case MappingNotify:
        XRefreshKeyboardMapping(&e->xmapping);
        if (e->xmapping.request != MappingPointer) keys_grab();
        return;
    case SelectionClear:
        if (e->xselectionclear.window == wm.check) g_main_loop_quit(wm.loop);    /* replaced */
        return;
    }
    if (wm.randr_ev && e->type == wm.randr_ev + RRScreenChangeNotify) screen_changed(e);
    else if (wm.randr_ev && e->type == wm.randr_ev + RRNotify) output_changed();
    else if (wm.shape_ev && e->type == wm.shape_ev + ShapeNotify) {
        if ((c = client_from_window(((XShapeEvent *)e)->window))) client_sync_shape(c);
    } else if (wm.has_sync && e->type == wm.sync_ev + XSyncAlarmNotify) {
        XSyncAlarm al = ((XSyncAlarmNotifyEvent *)e)->alarm;
        if (wm.drag && wm.drag->sync_alarm == al) { wm.drag->sync_wait = false; if (wm.drag_resize && !wm.drag_key) drag_update(); }
    }
}
