/* Settings: ~/.config/cheetah/cheetah.conf over /etc/xdg/cheetah/cheetah.conf.
 * The file is watched, so a change in System Preferences applies at once. */
#include "wm.h"
#include <gio/gio.h>
#include <string.h>

static GKeyFile *merged;
static GFileMonitor *monitor;
static guint reload_id;

static char *user_path(void)
{
    const char *over = g_getenv("CHEETAH_CONFIG");
    return over ? g_strdup(over) : g_build_filename(g_get_user_config_dir(), "cheetah", "cheetah.conf", NULL);
}

static void merge(GKeyFile *into, const char *path)
{
    GKeyFile *k = g_key_file_new();
    if (g_key_file_load_from_file(k, path, G_KEY_FILE_NONE, NULL)) {
        char **groups = g_key_file_get_groups(k, NULL);
        for (int i = 0; groups[i]; i++) {
            char **keys = g_key_file_get_keys(k, groups[i], NULL, NULL);
            for (int j = 0; keys && keys[j]; j++) {
                char *v = g_key_file_get_value(k, groups[i], keys[j], NULL);
                if (v) g_key_file_set_value(into, groups[i], keys[j], v);
                g_free(v);
            }
            g_strfreev(keys);
        }
        g_strfreev(groups);
    }
    g_key_file_free(k);
}

GKeyFile *config_keyfile(void) { return merged; }

char *cfg_str(GKeyFile *k, const char *g, const char *n, const char *def)
{
    char *v = g_key_file_get_string(k, g, n, NULL);
    if (v && *v) return v;
    g_free(v);
    return g_strdup(def);
}
int cfg_int(GKeyFile *k, const char *g, const char *n, int def)
{
    char *v = g_key_file_get_string(k, g, n, NULL);
    int r = v && *v ? (int)g_ascii_strtod(v, NULL) : def;
    g_free(v);
    return r;
}
bool cfg_bool(GKeyFile *k, const char *g, const char *n, bool def)
{
    char *v = g_key_file_get_string(k, g, n, NULL);
    bool r = def;
    if (v && *v) r = !g_ascii_strcasecmp(v, "true") || !strcmp(v, "1") || !g_ascii_strcasecmp(v, "yes");
    g_free(v);
    return r;
}

void config_load(void)
{
    if (merged) g_key_file_free(merged);
    merged = g_key_file_new();
    const char *const *dirs = g_get_system_config_dirs();
    int n = 0;
    while (dirs[n]) n++;
    while (n--) {
        char *p = g_build_filename(dirs[n], "cheetah", "cheetah.conf", NULL);
        merge(merged, p);
        g_free(p);
    }
    char *p = user_path();
    merge(merged, p);
    g_free(p);

    Config *c = &wm.cfg;
    g_free(c->minimize_effect); g_free(c->close_effect); g_free(c->double_click); g_free(c->font);
    c->compositing = cfg_bool(merged, "windows", "compositing", true);
    c->shadows = cfg_bool(merged, "windows", "shadows", true);
    c->sheets = cfg_bool(merged, "windows", "sheets", true);
    c->snap = cfg_bool(merged, "windows", "snap", true);
    c->animations = cfg_bool(merged, "appearance", "animations", true);
    char *f = cfg_str(merged, "windows", "focus", "click");
    c->sloppy = !strcmp(f, "sloppy");
    g_free(f);
    f = cfg_str(merged, "windows", "new_windows", "pointer");
    c->new_on_main = !strcmp(f, "main");
    g_free(f);
    f = cfg_str(merged, "appearance", "accent", "blue");
    c->accent = accent_find(f);
    c->graphite = !strcmp(c->accent->name, "graphite");
    g_free(f);
    c->pinstripes = cfg_bool(merged, "appearance", "pinstripes", true);
    c->dark = cfg_bool(merged, "appearance", "dark", false);
    c->minimize_effect = cfg_str(merged, "windows", "minimize_effect", "genie");
    c->close_effect = cfg_str(merged, "windows", "close_effect", "fade");
    c->double_click = cfg_str(merged, "windows", "double_click", "minimize");
    c->font = cfg_str(merged, "appearance", "font", "Lucida Grande,DejaVu Sans 9");
    c->workspaces = CLAMP(cfg_int(merged, "windows", "workspaces", 4), 1, 16);
    f = cfg_str(merged, "windows", "mouse_modifier", "Super");
    c->mouse_mod = !strcmp(f, "Alt") ? Mod1Mask : !strcmp(f, "None") ? 0 : Mod4Mask;
    g_free(f);
}

static gboolean do_reload(gpointer data)
{
    (void)data;
    reload_id = 0;
    bool effects = wm.cfg.compositing;
    config_load();
    if (wm.cfg.compositing != effects) {              /* start over in place; windows keep their positions */
        wm.restart = true;
        g_main_loop_quit(wm.loop);
        return G_SOURCE_REMOVE;
    }
    xsettings_update();
    night_apply();
    input_apply();
    keys_grab();
    if ((int)wm.desktop >= wm.cfg.workspaces) set_desktop(wm.cfg.workspaces - 1);
    for (GList *l = wm.clients; l; l = l->next) {
        Client *c = l->data;
        if (c->desktop != ALL_DESKTOPS && (int)c->desktop >= wm.cfg.workspaces)
            client_set_desktop(c, wm.cfg.workspaces - 1);
        grab_buttons(c, c == wm.focus);
        frame_draw(c);
    }
    ewmh_desktops();
    ewmh_workarea();
    comp_damage_all();
    XFlush(wm.dpy);
    return G_SOURCE_REMOVE;
}

static void on_change(GFileMonitor *m, GFile *f, GFile *o, GFileMonitorEvent ev, gpointer d)
{
    (void)m; (void)f; (void)o; (void)ev; (void)d;
    if (reload_id) g_source_remove(reload_id);
    reload_id = g_timeout_add(60, do_reload, NULL);
}

void config_watch(void)
{
    char *p = user_path(), *dir = g_path_get_dirname(p);
    g_mkdir_with_parents(dir, 0700);
    GFile *f = g_file_new_for_path(p);
    monitor = g_file_monitor_file(f, G_FILE_MONITOR_WATCH_MOVES, NULL, NULL);
    if (monitor) g_signal_connect(monitor, "changed", G_CALLBACK(on_change), NULL);
    g_object_unref(f);
    g_free(dir); g_free(p);
}
