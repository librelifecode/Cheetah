/* Mouse, touchpad and keyboard settings, applied at login, on change and when a
 * device is plugged in. Only settings that are in the file are touched, except
 * key repeat and tap-to-click, which have defaults of their own.  A device
 * listed under [mouse_speed] has its own tracking speed instead of [mouse]'s. */
#include "wm.h"
#include "../pointer.h"
#include <X11/keysym.h>
#include <X11/XKBlib.h>
#include <X11/Xatom.h>
#include <X11/extensions/XInput2.h>
#include <string.h>

static int xi_opcode;
static guint again;
static char *layout_was;                              /* what we set last, "" for nothing */
static char *layout_first[3];                         /* layout, variant and options found at start */

static bool given(const char *key)
{
    return g_key_file_has_key(config_keyfile(), "mouse", key, NULL);
}

/* Change a libinput property if the device has it. */
static bool put(int dev, const char *name, bool is_float, double value)
{
    Atom a = XInternAtom(wm.dpy, name, True), type;
    int fmt;
    unsigned long n, left;
    unsigned char *old = NULL;
    if (!a || XIGetProperty(wm.dpy, dev, a, 0, 8, False, AnyPropertyType, &type, &fmt, &n, &left, &old) != Success) return false;
    bool have = type != None && n > 0;
    if (have && is_float && fmt == 32) {
        float f = (float)value, was;                   /* 32-bit XI2 values are packed */
        memcpy(&was, old, sizeof was);
        if (was != f) XIChangeProperty(wm.dpy, dev, a, type, 32, PropModeReplace, (unsigned char *)&f, 1);
    } else if (have && !is_float && fmt == 8) {
        unsigned char b = value != 0;
        if (*old != b) XIChangeProperty(wm.dpy, dev, a, type, 8, PropModeReplace, &b, 1);
    }
    if (old) XFree(old);
    return have;
}

static void pointers(void)
{
    GKeyFile *k = config_keyfile();
    int n;
    bool left = cfg_bool(k, "mouse", "left_handed", false), natural = cfg_bool(k, "mouse", "natural", false), tap = cfg_bool(k, "mouse", "tap", true);
    char *s = cfg_str(k, "mouse", "speed", "0");
    double speed = CLAMP(g_ascii_strtod(s, NULL), -1, 1);
    g_free(s);
    XIDeviceInfo *d = XIQueryDevice(wm.dpy, XIAllDevices, &n);
    for (int i = 0; d && i < n; i++) {
        if (d[i].use != XISlavePointer || strstr(d[i].name, "XTEST")) continue;
        int id = d[i].deviceid;
        bool libinput = put(id, "libinput Tapping Enabled", false, tap);
        char key[256];
        pointer_key(d[i].name, key, sizeof key);
        char *own = cfg_str(k, "mouse_speed", key, "");
        if (*own) libinput |= put(id, "libinput Accel Speed", true, CLAMP(g_ascii_strtod(own, NULL), -1, 1));
        else if (given("speed")) libinput |= put(id, "libinput Accel Speed", true, speed);
        g_free(own);
        if (given("natural")) put(id, "libinput Natural Scrolling Enabled", false, natural);
        if (given("left_handed") && !put(id, "libinput Left Handed Enabled", false, left)) {
            unsigned char map[32];
            int c = XGetPointerMapping(wm.dpy, map, sizeof map);
            if (c >= 3 && (map[0] == 3) != left) { map[0] = left ? 3 : 1; map[2] = left ? 1 : 3; XSetPointerMapping(wm.dpy, map, c); }
        }
        if (given("speed") && !libinput) {             /* older drivers: the core protocol's acceleration */
            int num = 10 + (int)(speed * (speed > 0 ? 30 : 7));
            XChangePointerControl(wm.dpy, True, True, num, 10, 4);
        }
    }
    if (d) XIFreeDeviceInfo(d);
}

static void run_setxkbmap(const char *layout, const char *variant, const char *options)
{
    GPtrArray *a = g_ptr_array_new();
    g_ptr_array_add(a, "setxkbmap");
    g_ptr_array_add(a, "-layout"); g_ptr_array_add(a, (char *)layout);
    g_ptr_array_add(a, "-variant"); g_ptr_array_add(a, (char *)variant);
    g_ptr_array_add(a, "-option"); g_ptr_array_add(a, "");
    if (*options) { g_ptr_array_add(a, "-option"); g_ptr_array_add(a, (char *)options); }
    g_ptr_array_add(a, NULL);
    GError *e = NULL;
    if (!g_spawn_async(NULL, (char **)a->pdata, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, NULL, &e)) {
        g_warning("setxkbmap: %s", e->message);
        g_error_free(e);
    }
    g_ptr_array_free(a, TRUE);
}

/* Universal Access: sticky, slow and bounce keys, and moving the pointer with the number pad */
static void access_keys(GKeyFile *k)
{
    XkbDescPtr x = XkbGetMap(wm.dpy, 0, XkbUseCoreKbd);
    if (!x) return;
    if (XkbGetControls(wm.dpy, XkbAllControlsMask, x) != Success || !x->ctrls) { XkbFreeKeyboard(x, 0, True); return; }
    XkbControlsPtr c = x->ctrls;
    struct { const char *key; unsigned mask; } sw[] = {
        { "sticky_keys", XkbStickyKeysMask }, { "slow_keys", XkbSlowKeysMask }, { "bounce_keys", XkbBounceKeysMask }, { "mouse_keys", XkbMouseKeysMask | XkbMouseKeysAccelMask },
    };
    for (unsigned i = 0; i < G_N_ELEMENTS(sw); i++) {
        if (cfg_bool(k, "access", sw[i].key, false)) c->enabled_ctrls |= sw[i].mask;
        else c->enabled_ctrls &= ~sw[i].mask;
    }
    c->enabled_ctrls &= ~XkbAccessXTimeoutMask;              /* stay on until switched off here */
    c->slow_keys_delay = CLAMP(cfg_int(k, "access", "slow_delay", 300), 50, 2000);
    c->debounce_delay = CLAMP(cfg_int(k, "access", "bounce_delay", 300), 50, 2000);
    int speed = CLAMP(cfg_int(k, "access", "mouse_speed", 10), 1, 40);
    c->mk_delay = 160; c->mk_interval = 20; c->mk_time_to_max = 30; c->mk_max_speed = speed; c->mk_curve = 0;
    c->ax_options |= XkbAX_LatchToLockMask;                  /* pressing a modifier twice locks it */
    c->ax_options &= ~XkbAX_TwoKeysMask;
    if (cfg_bool(k, "access", "sticky_beep", true)) c->ax_options |= XkbAX_StickyKeysFBMask | XkbAX_FeatureFBMask;
    else c->ax_options &= ~(XkbAX_StickyKeysFBMask | XkbAX_FeatureFBMask);
    XkbSetControls(wm.dpy, XkbControlsEnabledMask | XkbSlowKeysMask | XkbBounceKeysMask | XkbMouseKeysAccelMask | XkbAccessXOptionsMask, x);
    XkbFreeKeyboard(x, 0, True);
}

static void keyboard(bool replugged)
{
    GKeyFile *k = config_keyfile();
    if (cfg_bool(k, "keyboard", "repeat", true)) {
        XAutoRepeatOn(wm.dpy);
        XkbSetAutoRepeatRate(wm.dpy, XkbUseCoreKbd, CLAMP(cfg_int(k, "keyboard", "repeat_delay", 400), 100, 2000), 1000 / CLAMP(cfg_int(k, "keyboard", "repeat_rate", 30), 1, 100));
    } else XAutoRepeatOff(wm.dpy);
    access_keys(k);

    char *l = cfg_str(k, "keyboard", "layout", ""), *v = cfg_str(k, "keyboard", "variant", ""), *o = cfg_str(k, "keyboard", "options", "");
    char *now = *l || *o ? g_strdup_printf("%s|%s|%s", l, v, o) : g_strdup("");
    if (replugged ? *now : g_strcmp0(now, layout_was ? layout_was : "")) {
        if (*now) run_setxkbmap(*l ? l : layout_first[0], *l ? v : layout_first[1], *o ? o : *l ? "" : layout_first[2]);
        else run_setxkbmap(layout_first[0], layout_first[1], layout_first[2]);
    }
    g_free(layout_was); layout_was = now;
    g_free(l); g_free(v); g_free(o);
}

static void remember_layout(void)
{
    /* _XKB_RULES_NAMES: rules, model, layout, variant and options, each ending in a zero byte */
    Atom a = XInternAtom(wm.dpy, "_XKB_RULES_NAMES", True), type;
    int fmt;
    unsigned long n = 0, left;
    unsigned char *p = NULL;
    const char *part[5] = { "", "", "", "", "" };
    if (a) XGetWindowProperty(wm.dpy, wm.root, a, 0, 1024, False, XA_STRING, &type, &fmt, &n, &left, &p);
    for (unsigned long i = 0, f = 0; p && i < n && f < 5; i += strlen((char *)p + i) + 1) part[f++] = (char *)p + i;
    layout_first[0] = g_strdup(*part[2] ? part[2] : "us");
    layout_first[1] = g_strdup(part[3]);
    layout_first[2] = g_strdup(part[4]);
    if (p) XFree(p);
}

void input_apply(void)
{
    if (xi_opcode) pointers();
    keyboard(false);
    XFlush(wm.dpy);
}

static gboolean later(gpointer d)
{
    (void)d;
    again = 0;
    pointers();
    keyboard(true);
    XFlush(wm.dpy);
    return G_SOURCE_REMOVE;
}

bool input_event(XGenericEventCookie *c)
{
    if (!xi_opcode || c->extension != xi_opcode) return false;
    if (c->evtype == XI_HierarchyChanged && XGetEventData(wm.dpy, c)) {
        if (((XIHierarchyEvent *)c->data)->flags & (XISlaveAdded | XIDeviceEnabled)) {
            if (again) g_source_remove(again);
            again = g_timeout_add(400, later, NULL);
        }
        XFreeEventData(wm.dpy, c);
    }
    return true;
}

void input_init(void)
{
    int ev, err, major = 2, minor = 0;
    if (XQueryExtension(wm.dpy, "XInputExtension", &xi_opcode, &ev, &err) && XIQueryVersion(wm.dpy, &major, &minor) == Success) {
        unsigned char bits[XIMaskLen(XI_LASTEVENT)] = { 0 };
        XISetMask(bits, XI_HierarchyChanged);
        XIEventMask m = { XIAllDevices, sizeof bits, bits };
        XISelectEvents(wm.dpy, wm.root, &m, 1);
    } else xi_opcode = 0;
    remember_layout();
    if (cfg_bool(config_keyfile(), "keyboard", "numlock", false)) {
        unsigned nl = XkbKeysymToModifiers(wm.dpy, XK_Num_Lock);
        if (nl) XkbLockModifiers(wm.dpy, XkbUseCoreKbd, nl, nl);
    }
    input_apply();
}
