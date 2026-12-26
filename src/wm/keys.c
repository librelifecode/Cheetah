/* Keyboard shortcuts and button grabs. */
#include "wm.h"
#include <X11/keysym.h>
#include <X11/XKBlib.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct { unsigned mods; KeySym sym; KeyCode code; char *action; } Binding;
static GArray *binds;

static const struct { const char *action, *def; } defaults[] = {
    { "switch-window",      "Super+Tab;Alt+Tab" },
    { "switch-window-back", "Super+Shift+Tab;Alt+Shift+Tab" },
    { "switch-same-app",    "Super+grave;Alt+grave" },
    { "close",              "Super+w;Alt+F4" },
    { "quit",               "Super+q" },
    { "minimize",           "Super+m" },
    { "hide",               "Super+h" },
    { "zoom",               "Super+Up;Super+Shift+m" },
    { "restore-size",       "Super+Down" },
    { "tile-left",          "Super+Left" },
    { "tile-right",         "Super+Right" },
    { "fullscreen",         "Super+Ctrl+f" },
    { "shade",              "" },
    { "above",              "" },
    { "move",               "Alt+F7" },
    { "resize",             "Alt+F8" },
    { "expose",             "F9" },
    { "expose-app",         "Shift+F9" },
    { "show-desktop",       "Super+d;F11" },
    { "workspace-next",     "Ctrl+Alt+Right" },
    { "workspace-prev",     "Ctrl+Alt+Left" },
    { "carry-next",         "Ctrl+Alt+Shift+Right" },
    { "carry-prev",         "Ctrl+Alt+Shift+Left" },
    { "launchpad",          "F4" },
    { "launcher",           "Super+space;Alt+F2" },
    { "clipboard",          "Super+v" },
    { "dictionary",         "Super+Shift+d" },
    { "characters",         "Super+period" },
    { "terminal",           "Ctrl+Alt+t" },
    { "finder",             "Super+e" },
    { "force-quit",         "Super+Alt+Escape;Ctrl+Alt+Escape" },
    { "logout",             "Super+Shift+q;Ctrl+Alt+Delete" },
    { "power-button",       "XF86PowerOff" },
    { "sleep",              "XF86Sleep;XF86Suspend" },
    { "lock",               "Super+l;Ctrl+Alt+l" },
    { "grab-screen",        "Super+Shift+3;Shift+Print" },
    { "grab-selection",     "Super+Shift+4;Print" },
    { "grab-window",        "Super+Shift+5;Ctrl+Print;Alt+Print" },
    { "record",             "Super+Shift+6" },
    { "volume-up",          "XF86AudioRaiseVolume;Shift+F2" },
    { "volume-down",        "XF86AudioLowerVolume;Shift+F1" },
    { "volume-mute",        "XF86AudioMute" },
    { "mic-mute",           "XF86AudioMicMute" },
    { "media-play",         "XF86AudioPlay;XF86AudioPause" },
    { "media-stop",         "XF86AudioStop" },
    { "media-next",         "XF86AudioNext" },
    { "media-prev",         "XF86AudioPrev" },
    { "brightness-up",      "XF86MonBrightnessUp" },
    { "brightness-down",    "XF86MonBrightnessDown" },
};

/* cheetah-wm --shortcuts, for System Preferences */
void keys_list(void)
{
    for (unsigned i = 0; i < G_N_ELEMENTS(defaults); i++) printf("%s=%s\n", defaults[i].action, defaults[i].def);
}

static bool parse(const char *s, unsigned *mods, KeySym *sym)
{
    *mods = 0;
    char **p = g_strsplit(s, "+", -1);
    int n = g_strv_length(p);
    bool ok = n > 0;
    for (int i = 0; i < n - 1; i++) {
        g_strstrip(p[i]);
        if (!g_ascii_strcasecmp(p[i], "Super")) *mods |= Mod4Mask;
        else if (!g_ascii_strcasecmp(p[i], "Alt")) *mods |= Mod1Mask;
        else if (!g_ascii_strcasecmp(p[i], "Ctrl") || !g_ascii_strcasecmp(p[i], "Control")) *mods |= ControlMask;
        else if (!g_ascii_strcasecmp(p[i], "Shift")) *mods |= ShiftMask;
        else ok = false;
    }
    *sym = n ? XStringToKeysym(g_strstrip(p[n - 1])) : NoSymbol;
    if (*sym == NoSymbol && n) {                      /* tolerate the wrong case: "TAB", "Q" */
        char *low = g_ascii_strdown(p[n - 1], -1);
        *sym = XStringToKeysym(low);
        g_free(low);
    }
    g_strfreev(p);
    if (*sym >= XK_A && *sym <= XK_Z) *sym += XK_a - XK_A;
    return ok && *sym != NoSymbol;
}

static void add(const char *action, const char *combos)
{
    char **c = g_strsplit(combos, ";", -1);
    for (int i = 0; c[i]; i++) {
        Binding b = { 0 };
        if (!*g_strstrip(c[i])) continue;
        if (!parse(c[i], &b.mods, &b.sym)) { g_warning("unknown shortcut '%s' for %s", c[i], action); continue; }
        b.action = g_strdup(action);
        g_array_append_val(binds, b);
    }
    g_strfreev(c);
}

static void find_numlock(void)
{
    XModifierKeymap *m = XGetModifierMapping(wm.dpy);
    KeyCode nl = XKeysymToKeycode(wm.dpy, XK_Num_Lock);
    wm.numlock = 0;
    for (int i = 0; i < 8 && nl; i++)
        for (int j = 0; j < m->max_keypermod; j++)
            if (m->modifiermap[i * m->max_keypermod + j] == nl) wm.numlock = 1u << i;
    XFreeModifiermap(m);
}

static void each_lock(void (*fn)(unsigned, void *), void *data)
{
    unsigned l[] = { 0, LockMask, wm.numlock, wm.numlock | LockMask };
    for (int i = 0; i < (wm.numlock ? 4 : 2); i++) fn(l[i], data);
}

static void grab_one(unsigned extra, void *data)
{
    Binding *b = data;
    XGrabKey(wm.dpy, b->code, b->mods | extra, wm.root, False, GrabModeAsync, GrabModeAsync);
}

void keys_grab(void)
{
    GKeyFile *k = config_keyfile();
    if (binds) {
        for (guint i = 0; i < binds->len; i++) g_free(g_array_index(binds, Binding, i).action);
        g_array_free(binds, TRUE);
    }
    binds = g_array_new(FALSE, FALSE, sizeof(Binding));
    for (unsigned i = 0; i < G_N_ELEMENTS(defaults); i++) {
        /* an empty value in the file switches a shortcut off */
        char *v = g_key_file_get_string(k, "shortcuts", defaults[i].action, NULL);
        add(defaults[i].action, v ? v : defaults[i].def);
        g_free(v);
    }
    for (int i = 1; i <= wm.cfg.workspaces && i <= 9; i++) {
        char act[24], def[24];
        g_snprintf(act, sizeof act, "workspace-%d", i);
        g_snprintf(def, sizeof def, "Ctrl+Alt+%d", i);
        char *v = g_key_file_get_string(k, "shortcuts", act, NULL);
        add(act, v ? v : def);
        g_free(v);
    }
    /* [commands]  Ctrl+Alt+b=firefox */
    char **cmds = g_key_file_get_keys(k, "commands", NULL, NULL);
    for (int i = 0; cmds && cmds[i]; i++) {
        char *v = g_key_file_get_string(k, "commands", cmds[i], NULL);
        char *act = g_strconcat("exec:", v ? v : "", NULL);
        add(act, cmds[i]);
        g_free(act); g_free(v);
    }
    g_strfreev(cmds);

    find_numlock();
    XUngrabKey(wm.dpy, AnyKey, AnyModifier, wm.root);
    for (guint i = 0; i < binds->len; i++) {
        Binding *b = &g_array_index(binds, Binding, i);
        b->code = XKeysymToKeycode(wm.dpy, b->sym);
        if (b->code) each_lock(grab_one, b);
    }
}

typedef struct { Client *c; } BG;
static void grab_btn(unsigned extra, void *data)
{
    BG *g = data;
    if (wm.cfg.mouse_mod && g->c->type != T_DOCK && g->c->type != T_DESKTOP) {
        XGrabButton(wm.dpy, 1, wm.cfg.mouse_mod | extra, g->c->win, False, ButtonPressMask | ButtonReleaseMask | PointerMotionMask, GrabModeSync, GrabModeAsync, None, None);
        XGrabButton(wm.dpy, 3, wm.cfg.mouse_mod | extra, g->c->win, False, ButtonPressMask | ButtonReleaseMask | PointerMotionMask, GrabModeSync, GrabModeAsync, None, None);
    }
}

void grab_buttons(Client *c, bool focused)
{
    XUngrabButton(wm.dpy, AnyButton, AnyModifier, c->win);
    if (c->type == T_DOCK) return;                    /* the menu bar and Dock never take focus */
    if (!focused) {                                   /* click to focus, then replay the click */
        for (int b = 1; b <= 3; b++)
            XGrabButton(wm.dpy, b, AnyModifier, c->win, False, ButtonPressMask, GrabModeSync, GrabModeAsync, None, None);
        return;
    }
    BG g = { c };
    each_lock(grab_btn, &g);
}

void keys_init(void)
{
    XkbSetDetectableAutoRepeat(wm.dpy, True, NULL);
    keys_grab();
}

static void run_action(const char *a, Time t)
{
    Client *c = wm.focus;
    bool win = c && c->type != T_DESKTOP;
    if (g_str_has_prefix(a, "exec:")) spawn(a + 5);
    else if (!strcmp(a, "switch-window")) switcher_step(1, false);
    else if (!strcmp(a, "switch-window-back")) switcher_step(-1, false);
    else if (!strcmp(a, "switch-same-app")) switcher_step(1, true);
    else if (!strcmp(a, "close")) { if (win) client_close(c, t); }
    else if (!strcmp(a, "minimize")) { if (win) client_minimize(c, true, false); }
    else if (!strcmp(a, "hide")) { if (win) client_hide_app(c, 1); }
    else if (!strcmp(a, "zoom")) { if (win && c->can_zoom) client_zoom(c, !(c->max_v && c->max_h), !(c->max_v && c->max_h)); }
    else if (!strcmp(a, "restore-size")) { if (win) { if (c->fullscreen) client_fullscreen(c, false); else client_tile(c, TILE_NONE); } }
    else if (!strcmp(a, "tile-left")) { if (win) client_tile(c, TILE_LEFT); }
    else if (!strcmp(a, "tile-right")) { if (win) client_tile(c, TILE_RIGHT); }
    else if (!strcmp(a, "fullscreen")) { if (win && c->can_resize) client_fullscreen(c, !c->fullscreen); }
    else if (!strcmp(a, "shade")) { if (win) client_shade(c, !c->shaded); }
    else if (!strcmp(a, "above")) { if (win) { c->above = !c->above; restack(); client_update_state(c); } }
    else if (!strcmp(a, "move")) { if (win) begin_drag(c, EDGE_KEYMOVE, 0, 0, true); }
    else if (!strcmp(a, "resize")) { if (win) begin_drag(c, EDGE_KEYSIZE, 0, 0, true); }
    else if (!strcmp(a, "expose")) expose_toggle(false);
    else if (!strcmp(a, "expose-app")) expose_toggle(true);
    else if (!strcmp(a, "show-desktop")) show_desktop(!wm.showing_desktop);
    else if (!strcmp(a, "workspace-next")) set_desktop((wm.desktop + 1) % wm.cfg.workspaces);
    else if (!strcmp(a, "workspace-prev")) set_desktop((wm.desktop + wm.cfg.workspaces - 1) % wm.cfg.workspaces);
    else if (!strcmp(a, "carry-next") || !strcmp(a, "carry-prev")) {
        unsigned d = (wm.desktop + (a[6] == 'n' ? 1 : wm.cfg.workspaces - 1)) % wm.cfg.workspaces;
        if (win && c->desktop != ALL_DESKTOPS) { client_set_desktop(c, d); set_desktop(d); client_activate(c, t); }
        else set_desktop(d);
    }
    else if (g_str_has_prefix(a, "workspace-")) set_desktop(atoi(a + 10) - 1);
    else {                                            /* everything else belongs to the shell */
        char *cmd = g_strconcat("cheetah-ctl ", a, NULL);
        spawn(cmd);
        g_free(cmd);
    }
}

void keys_press(XKeyEvent *e)
{
    wm.last_time = e->time;
    unsigned mods = e->state & (ShiftMask | ControlMask | Mod1Mask | Mod4Mask);
    KeySym sym = XkbKeycodeToKeysym(wm.dpy, e->keycode, 0, 0);
    if (expose_active() && expose_key(sym, mods)) return;
    if (switcher_active()) {
        if (sym == XK_Escape) { switcher_cancel(); return; }
        if (sym == XK_Right || sym == XK_Down) { switcher_step(1, false); return; }
        if (sym == XK_Left || sym == XK_Up) { switcher_step(-1, false); return; }
        if (sym == XK_Return) { switcher_commit(); return; }
    }
    if (wm.drag) {
        if (sym == XK_Escape) end_drag(true);
        else if (sym == XK_Return) end_drag(false);
        else if (wm.drag_key) {
            int dx = (sym == XK_Right) - (sym == XK_Left), dy = (sym == XK_Down) - (sym == XK_Up);
            int step = mods & ShiftMask ? 1 : 10;
            Rect r = wm.drag->g;
            if (wm.drag_resize) { r.w += dx * MAX(step, wm.drag->hints.width_inc); r.h += dy * MAX(step, wm.drag->hints.height_inc); r = client_constrain(wm.drag, r); }
            else { r.x += dx * step; r.y += dy * step; }
            client_move_resize(wm.drag, r);
        }
        return;
    }
    for (guint i = 0; i < binds->len; i++) {
        Binding *b = &g_array_index(binds, Binding, i);
        if (b->code == e->keycode && b->mods == mods) { if (expose_active() && !g_str_has_prefix(b->action, "expose")) expose_finish(); run_action(b->action, e->time); return; }
    }
}

void keys_release(XKeyEvent *e)
{
    if (!switcher_active() || !switcher_held()) return;
    KeySym sym = XkbKeycodeToKeysym(wm.dpy, e->keycode, 0, 0);
    if (sym == XK_Super_L || sym == XK_Super_R || sym == XK_Alt_L || sym == XK_Alt_R || sym == XK_Meta_L) {
        wm.last_time = e->time;
        switcher_commit();
    }
}
