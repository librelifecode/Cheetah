/* XSETTINGS manager: gives GTK (and Qt, Firefox ...) theme, fonts and icons. */
#include "wm.h"
#include <stdio.h>
#include <string.h>

static Window owner;
static Atom selection;
static uint32_t serial;

static void u8(GByteArray *b, uint8_t v) { g_byte_array_append(b, &v, 1); }
static void u16(GByteArray *b, uint16_t v) { g_byte_array_append(b, (guint8 *)&v, 2); }
static void u32(GByteArray *b, uint32_t v) { g_byte_array_append(b, (guint8 *)&v, 4); }
static void bytes(GByteArray *b, const char *s)
{
    size_t n = strlen(s);
    static const guint8 z[4];
    g_byte_array_append(b, (const guint8 *)s, n);
    g_byte_array_append(b, z, (4 - n % 4) % 4);
}

static int count;
static void header(GByteArray *b, int type, const char *name)
{
    u8(b, type); u8(b, 0);
    u16(b, strlen(name));
    bytes(b, name);
    u32(b, serial);
    count++;
}
static void add_int(GByteArray *b, const char *name, int v) { header(b, 0, name); u32(b, (uint32_t)v); }
static void add_str(GByteArray *b, const char *name, const char *v) { header(b, 1, name); u32(b, strlen(v)); bytes(b, v); }

void xsettings_update(void)
{
    if (!owner) return;
    GKeyFile *k = config_keyfile();
    GByteArray *b = g_byte_array_new(), *out = g_byte_array_new();
    count = 0;
    serial++;
#define STR(xs, group, key, def) do { char *v = cfg_str(k, group, key, def); add_str(b, xs, v); g_free(v); } while (0)
#define INT(xs, group, key, def) add_int(b, xs, cfg_int(k, group, key, def))
    char *theme = cfg_str(k, "appearance", "theme", ""), own[64];
    snprintf(own, sizeof own, "%s%s%s", wm.cfg.accent->theme, wm.cfg.pinstripes ? "" : "-Plain", wm.cfg.dark ? "-Dark" : "");
    add_str(b, "Net/ThemeName", *theme ? theme : own);
    g_free(theme);
    STR("Net/IconThemeName", "appearance", "icon_theme", "Cheetah");
    STR("Gtk/FontName", "appearance", "font", "Lucida Grande,DejaVu Sans 9");
    STR("Gtk/MonospaceFontName", "appearance", "mono_font", "Monaco,DejaVu Sans Mono 9");
    STR("Gtk/CursorThemeName", "appearance", "cursor_theme", "default");
    INT("Gtk/CursorThemeSize", "appearance", "cursor_size", 24);
    add_int(b, "Xft/DPI", 1024 * CLAMP(cfg_int(k, "appearance", "dpi", 96), 48, 384));
    INT("Xft/Antialias", "appearance", "antialias", 1);
    add_int(b, "Xft/Hinting", 1);
    STR("Xft/HintStyle", "appearance", "hint_style", "hintslight");
    STR("Xft/RGBA", "appearance", "rgba", "none");
    add_int(b, "Net/EnableEventSounds", cfg_bool(k, "sound", "event_sounds", true));
    INT("Net/DoubleClickTime", "mouse", "double_click", 400);
    INT("Net/DndDragThreshold", "mouse", "drag_threshold", 8);
    add_int(b, "Net/CursorBlink", 1);
    add_int(b, "Gtk/EnableAnimations", wm.cfg.animations);
    add_int(b, "Gtk/ButtonImages", 0);
    add_int(b, "Gtk/MenuImages", 1);
    add_int(b, "Gtk/ShellShowsAppMenu", 0);
    add_int(b, "Gtk/ShellShowsMenubar", cfg_bool(k, "menubar", "global_menu", true));
    add_int(b, "Gtk/ShellShowsDesktop", 1);
    add_int(b, "Gtk/DialogsUseHeader", 0);
    add_int(b, "Gtk/OverlayScrolling", 0);
    add_int(b, "Gtk/PrimaryButtonWarpsSlider", cfg_bool(k, "appearance", "click_jumps", false));
    add_str(b, "Gtk/DecorationLayout", "close,minimize,maximize:menu");
    /* exports classic GTK menu bars to our menu bar, when it is installed */
    static int have_module = -1;
    if (have_module < 0) {
        have_module = 0;
        const char *dirs[] = { "/usr/lib/x86_64-linux-gnu", "/usr/lib/aarch64-linux-gnu", "/usr/lib/i386-linux-gnu", "/usr/lib/arm-linux-gnueabihf", "/usr/lib64", "/usr/lib" };
        for (unsigned i = 0; i < G_N_ELEMENTS(dirs) && !have_module; i++) {
            char *p = g_build_filename(dirs[i], "gtk-3.0/modules/libappmenu-gtk-module.so", NULL);
            have_module = g_file_test(p, G_FILE_TEST_EXISTS);
            g_free(p);
        }
    }
    add_str(b, "Gtk/Modules", have_module ? "appmenu-gtk-module" : "");
#undef STR
#undef INT
    uint16_t probe = 1;
    u8(out, *(uint8_t *)&probe ? LSBFirst : MSBFirst);
    u8(out, 0); u16(out, 0);
    u32(out, serial);
    u32(out, count);
    g_byte_array_append(out, b->data, b->len);
    XChangeProperty(wm.dpy, owner, A(_XSETTINGS_SETTINGS), A(_XSETTINGS_SETTINGS), 8, PropModeReplace, out->data, out->len);
    g_byte_array_free(b, TRUE);
    g_byte_array_free(out, TRUE);
}

bool xsettings_owner(Window w) { return owner && w == owner; }

void xsettings_init(void)
{
    char name[32];
    snprintf(name, sizeof name, "_XSETTINGS_S%d", wm.screen);
    selection = XInternAtom(wm.dpy, name, False);
    if (XGetSelectionOwner(wm.dpy, selection)) return;    /* another daemon is in charge */
    XSetWindowAttributes at = { .override_redirect = True };
    owner = XCreateWindow(wm.dpy, wm.root, -50, -50, 1, 1, 0, CopyFromParent, InputOutput, CopyFromParent, CWOverrideRedirect, &at);
    xsettings_update();
    XSetSelectionOwner(wm.dpy, selection, owner, wm.last_time);
    XClientMessageEvent m = { .type = ClientMessage, .window = wm.root, .message_type = A(MANAGER), .format = 32,
                              .data.l = { wm.last_time, selection, owner } };
    XSendEvent(wm.dpy, wm.root, False, StructureNotifyMask, (XEvent *)&m);
}
