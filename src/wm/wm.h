/* cheetah-wm - a small compositing window manager with Aqua-style frames.
 * Shared declarations. */
#ifndef CHEETAH_WM_H
#define CHEETAH_WM_H

#include "../accent.h"
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/Xatom.h>
#include <X11/extensions/Xrender.h>
#include <X11/extensions/sync.h>
#include <cairo/cairo.h>
#include <cairo/cairo-xlib.h>
#include <glib.h>
#include <stdbool.h>
#include <stdint.h>

#define TITLE_H 22
#define BORDER 1
#define HALO 6
#define ALL_DESKTOPS 0xFFFFFFFFu

typedef struct { int x, y, w, h; } Rect;

typedef enum {
    T_NORMAL, T_DIALOG, T_UTILITY, T_TOOLBAR, T_MENU, T_SPLASH, T_DOCK,
    T_DESKTOP, T_NOTIFICATION
} WinType;

typedef enum {
    L_DESKTOP, L_BELOW, L_NORMAL, L_ABOVE, L_DOCK, L_FULLSCREEN, L_COUNT
} Layer;

typedef enum { BTN_NONE = -1, BTN_CLOSE, BTN_MIN, BTN_ZOOM, BTN_PILL } Button_;

typedef enum { TILE_NONE, TILE_LEFT, TILE_RIGHT, TILE_TL, TILE_TR, TILE_BL, TILE_BR, TILE_MAX } Tile;

typedef struct Client Client;
struct Client {
    Window win, frame, halo;
    Visual *visual;          /* the client's own visual */
    int depth;
    bool argb;               /* client has an alpha channel */
    Rect g;                  /* client area, root coordinates */
    Rect saved;              /* geometry before zoom / fullscreen / tiling */
    int old_bw;
    int fl, fr, ft, fb;      /* frame extents */
    Rect csd;                /* _GTK_FRAME_EXTENTS as l,r,t,b in x,y,w,h */
    bool has_csd;

    unsigned desktop;
    WinType type;
    Client *parent;          /* transient-for */
    Window leader;
    pid_t pid;
    char *title, *res_name, *res_class;
    cairo_surface_t *icon;

    bool mapped;             /* frame is mapped */
    int ignore_unmap;
    bool iconic, app_hidden;
    bool max_v, max_h, fullscreen, above, below, shaded;
    bool skip_taskbar, skip_pager, modal, urgent;
    bool decorated, want_decor, sheet;
    bool can_move, can_resize, can_min, can_zoom, can_close;
    bool takes_focus, take_focus_msg, delete_msg, ping_msg;
    bool modified, pill;
    Tile tile;
    unsigned focus_seq;      /* bigger = more recently focused */

    XSizeHints hints;
    long strut[12];
    bool has_strut;

    XSyncCounter sync_counter;
    XSyncAlarm sync_alarm;
    int64_t sync_value;
    bool sync_wait;
    gint64 sync_time;

    Pixmap title_pix;        /* cached rendering of the title bar */
    int title_pw, title_ph;
    int shape_w, shape_h;    /* the size its input region was last copied at */
    Button_ hot, pressed;
    bool hover;              /* pointer is over the button group */
};

typedef struct { Rect r; bool primary; } Monitor;

typedef struct {
    bool compositing, shadows, sheets, snap, sloppy, graphite, pinstripes, dark, animations;
    const Accent *accent;
    char *minimize_effect;   /* genie | scale | none */
    char *close_effect;      /* fade | shrink | fall | off | none */
    bool new_on_main;        /* new windows open on the main screen, not the pointer's */
    char *double_click;      /* minimize | shade | zoom | none */
    char *font;
    int workspaces;
    unsigned mouse_mod;
} Config;

typedef struct {
    Display *dpy;
    int screen, sw, sh;
    Window root, check, anchor;
    Visual *argb_visual;
    Colormap argb_cmap;
    bool composited, restart;
    int shape_ev, damage_ev, randr_ev, sync_ev, sync_err;
    bool has_sync;
    int present_op;

    GList *clients;          /* mapping order, oldest first */
    GList *stack;            /* bottom -> top */
    Client *focus;
    unsigned focus_counter;
    unsigned desktop;
    bool showing_desktop;
    Monitor mon[16];
    int nmon;

    Cursor cur_normal, cur_move, cur_edge[8];
    Time last_time;
    Config cfg;
    unsigned numlock;
    GMainLoop *loop;

    /* interactive move / resize */
    Client *drag;
    bool drag_resize, drag_key;
    int drag_edge;           /* see EDGE_* */
    int drag_x, drag_y;      /* where the pointer started */
    int drag_px, drag_py;    /* where it is now */
    Rect drag_g;
    bool drag_moved;
    Tile drag_tile;
} WM;

enum { EDGE_NW, EDGE_N, EDGE_NE, EDGE_E, EDGE_SE, EDGE_S, EDGE_SW, EDGE_W, EDGE_MOVE, EDGE_KEYSIZE, EDGE_KEYMOVE, EDGE_CANCEL };

extern WM wm;

/* atoms */
#define ATOMS \
    X(UTF8_STRING) X(WM_PROTOCOLS) X(WM_DELETE_WINDOW) X(WM_TAKE_FOCUS) X(WM_STATE) \
    X(WM_CHANGE_STATE) X(WM_CLIENT_LEADER) X(WM_COLORMAP_WINDOWS) X(MANAGER) X(WM_WINDOW_ROLE) \
    X(_NET_SUPPORTED) X(_NET_SUPPORTING_WM_CHECK) X(_NET_WM_NAME) X(_NET_WM_VISIBLE_NAME) \
    X(_NET_CLIENT_LIST) X(_NET_CLIENT_LIST_STACKING) X(_NET_ACTIVE_WINDOW) \
    X(_NET_NUMBER_OF_DESKTOPS) X(_NET_CURRENT_DESKTOP) X(_NET_DESKTOP_NAMES) \
    X(_NET_DESKTOP_GEOMETRY) X(_NET_DESKTOP_VIEWPORT) X(_NET_WORKAREA) \
    X(_NET_SHOWING_DESKTOP) X(_NET_CLOSE_WINDOW) X(_NET_MOVERESIZE_WINDOW) \
    X(_NET_WM_MOVERESIZE) X(_NET_RESTACK_WINDOW) X(_NET_REQUEST_FRAME_EXTENTS) \
    X(_NET_FRAME_EXTENTS) X(_NET_WM_DESKTOP) X(_NET_WM_WINDOW_TYPE) \
    X(_NET_WM_WINDOW_TYPE_NORMAL) X(_NET_WM_WINDOW_TYPE_DIALOG) X(_NET_WM_WINDOW_TYPE_UTILITY) \
    X(_NET_WM_WINDOW_TYPE_TOOLBAR) X(_NET_WM_WINDOW_TYPE_MENU) X(_NET_WM_WINDOW_TYPE_SPLASH) \
    X(_NET_WM_WINDOW_TYPE_DOCK) X(_NET_WM_WINDOW_TYPE_DESKTOP) \
    X(_NET_WM_WINDOW_TYPE_NOTIFICATION) X(_NET_WM_WINDOW_TYPE_POPUP_MENU) \
    X(_NET_WM_WINDOW_TYPE_DROPDOWN_MENU) X(_NET_WM_WINDOW_TYPE_COMBO) \
    X(_NET_WM_WINDOW_TYPE_TOOLTIP) X(_NET_WM_WINDOW_TYPE_DND) \
    X(_NET_WM_STATE) X(_NET_WM_STATE_MODAL) X(_NET_WM_STATE_STICKY) \
    X(_NET_WM_STATE_MAXIMIZED_VERT) X(_NET_WM_STATE_MAXIMIZED_HORZ) X(_NET_WM_STATE_SHADED) \
    X(_NET_WM_STATE_SKIP_TASKBAR) X(_NET_WM_STATE_SKIP_PAGER) X(_NET_WM_STATE_HIDDEN) \
    X(_NET_WM_STATE_FULLSCREEN) X(_NET_WM_STATE_ABOVE) X(_NET_WM_STATE_BELOW) \
    X(_NET_WM_STATE_DEMANDS_ATTENTION) X(_NET_WM_STATE_FOCUSED) \
    X(_NET_WM_ALLOWED_ACTIONS) X(_NET_WM_ACTION_MOVE) X(_NET_WM_ACTION_RESIZE) \
    X(_NET_WM_ACTION_MINIMIZE) X(_NET_WM_ACTION_SHADE) X(_NET_WM_ACTION_STICK) \
    X(_NET_WM_ACTION_MAXIMIZE_HORZ) X(_NET_WM_ACTION_MAXIMIZE_VERT) \
    X(_NET_WM_ACTION_FULLSCREEN) X(_NET_WM_ACTION_CHANGE_DESKTOP) X(_NET_WM_ACTION_CLOSE) \
    X(_NET_WM_ACTION_ABOVE) X(_NET_WM_ACTION_BELOW) \
    X(_NET_WM_STRUT) X(_NET_WM_STRUT_PARTIAL) X(_NET_WM_ICON) X(_NET_WM_ICON_GEOMETRY) \
    X(_NET_WM_PID) X(_NET_WM_PING) X(_NET_WM_SYNC_REQUEST) X(_NET_WM_SYNC_REQUEST_COUNTER) \
    X(_NET_WM_USER_TIME) X(_NET_WM_WINDOW_OPACITY) X(_NET_WM_FULLSCREEN_MONITORS) \
    X(_NET_WM_BYPASS_COMPOSITOR) X(_NET_WM_OPAQUE_REGION) X(_NET_STARTUP_ID) \
    X(_MOTIF_WM_HINTS) X(_GTK_FRAME_EXTENTS) X(_GTK_SHOW_WINDOW_MENU) X(_GTK_WORKAREAS) \
    X(_XROOTPMAP_ID) X(_XSETTINGS_SETTINGS) \
    X(_CHEETAH_THUMBNAIL) X(_CHEETAH_HIDE_APP) X(_CHEETAH_APP_HIDDEN) X(_CHEETAH_MODIFIED) X(_CHEETAH_KEEP_PLACE) \
    X(_CHEETAH_TOOLBAR_PILL) X(_CHEETAH_NO_SHADOW) X(_CHEETAH_FRAME) X(_CHEETAH_EXPOSE)
#define X(n) A_##n,
enum { ATOMS A_COUNT };
#undef X
extern Atom atoms[A_COUNT];
#define A(n) atoms[A_##n]

/* main.c */
void spawn(const char *cmd);
void arrange_monitors(void);
void trap_errors(void);
int untrap_errors(void);
Time server_time(void);

/* config.c */
void config_load(void);
void config_watch(void);
GKeyFile *config_keyfile(void);
char *cfg_str(GKeyFile *k, const char *g, const char *n, const char *def);
int cfg_int(GKeyFile *k, const char *g, const char *n, int def);
bool cfg_bool(GKeyFile *k, const char *g, const char *n, bool def);

/* client.c */
Client *client_from_window(Window w);
Client *client_from_any(Window w);         /* also matches frame and halo */
void client_manage(Window w, bool existing);
void client_unmanage(Client *c, bool withdrawn);
void client_apply_geometry(Client *c);
void client_move_resize(Client *c, Rect r);
void client_focus(Client *c, Time t);
void client_raise(Client *c);
void client_lower(Client *c);
void client_activate(Client *c, Time t);
void client_minimize(Client *c, bool animate, bool slow);
void client_restore(Client *c, bool animate);
void client_zoom(Client *c, bool v, bool h);
void client_fullscreen(Client *c, bool on);
void client_shade(Client *c, bool on);
void client_tile(Client *c, Tile t);
void client_close(Client *c, Time t);
void client_set_desktop(Client *c, unsigned d);
void client_update_visibility(void);
void client_update_state(Client *c);
void client_update_extents(Client *c);
void client_hide_app(Client *c, int mode);
bool client_same_app(Client *a, Client *b);
void client_send_configure(Client *c);
Rect client_constrain(Client *c, Rect r);
Rect client_outer(Client *c);
void client_read_title(Client *c);
void client_read_hints(Client *c);
void client_read_protocols(Client *c);
void client_read_strut(Client *c);
void client_read_motif(Client *c);
void client_read_csd(Client *c);
void client_read_icon(Client *c);
void client_read_flags(Client *c);
void client_read_type(Client *c);
void client_read_transient(Client *c);
void client_sync_shape(Client *c);
void client_position_sheets(Client *parent);
void client_refit_all(void);
void client_rescue_all(void);
void client_apply_gravity(Client *c, int x, int y);
Rect tile_rect(Rect wa, Tile t);
bool client_visible(Client *c);
void restack(void);
void focus_next(Client *skip);
void set_desktop(unsigned d);
void show_desktop(bool on);
Rect workarea_for(Client *c);
Monitor *monitor_at(int x, int y);
Monitor *monitor_for(Client *c);
Rect monitor_workarea(Monitor *m);

/* ewmh.c */
void ewmh_init(void);
void ewmh_client_lists(void);
void ewmh_active(void);
void ewmh_desktops(void);
void ewmh_workarea(void);
void ewmh_client_message(XClientMessageEvent *e);
unsigned char *get_prop(Window w, Atom prop, Atom type, int *fmt, unsigned long *n);
bool get_card(Window w, Atom prop, Atom type, unsigned long *out);
char *get_text(Window w, Atom prop);
void set_card(Window w, Atom prop, Atom type, const long *v, int n);

/* frame.c */
void frame_draw(Client *c);
void frame_expose(Client *c);
Button_ frame_hit(Client *c, int x, int y);
void frame_free(Client *c);
cairo_surface_t *frame_gel(int size, double r, double g, double b);

/* events.c */
void handle_event(XEvent *e);
void begin_drag(Client *c, int edge, int rx, int ry, bool key);
void end_drag(bool cancel);

/* keys.c */
void keys_init(void);
void keys_grab(void);
void keys_list(void);
void grab_buttons(Client *c, bool focused);
void keys_press(XKeyEvent *e);
void keys_release(XKeyEvent *e);

/* switcher.c */
bool switcher_active(void);
bool switcher_held(void);                  /* open for as long as a key is held */
void switcher_step(int dir, bool same_app);
void switcher_commit(void);
void switcher_cancel(void);
void switcher_stay(bool same_app);         /* open until a window is chosen, no key held */

/* expose.c - all windows side by side */
bool expose_active(void);                  /* choosing: pointer and keys are ours */
bool expose_showing(void);                 /* also on the way back */
void expose_toggle(bool one_app);
void expose_finish(void);
void expose_forget(Client *c);
void expose_motion(int x, int y);
void expose_click(int x, int y, unsigned button);
bool expose_key(KeySym sym, unsigned mods);
double expose_progress(gint64 now);
bool expose_moving(gint64 now);
bool expose_ended(gint64 now);
bool expose_place(Client *c, Rect r, double t, Rect *out);
bool expose_hot(Rect *r, Picture *plate, Rect *pr);

/* input.c */
void input_init(void);
void input_apply(void);
bool input_event(XGenericEventCookie *c);

/* night.c */
void night_init(void);
void night_apply(void);
void night_finish(void);

/* xsettings.c */
void xsettings_init(void);
void xsettings_update(void);
bool xsettings_owner(Window w);

/* comp.c - compositor */
bool comp_init(void);
void comp_event(XEvent *e);
void comp_configure_screen(void);
void comp_refresh_frame(Client *c);        /* state changed: shadow, opacity */
void comp_damage_all(void);
void comp_minimize(Client *c, bool slow);  /* call before unmapping */
void comp_zoom_begin(Client *c);           /* call before maximizing or tiling moves the frame, */
void comp_zoom_end(Client *c);             /* and this after */
void comp_zoom_cancel(Client *c);
bool comp_restore(Client *c, GSourceFunc done, gpointer data);
void comp_sheet_in(Client *c);
void comp_sheet_out(Client *c);
void comp_close(Client *c);                /* call while the frame is still there */
void comp_publish_thumbnail(Client *c);
void comp_forget_client(Client *c);
void comp_snap_preview(const Rect *r);     /* NULL hides it */
void comp_finish(void);

#endif
