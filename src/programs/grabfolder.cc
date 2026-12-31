/* See grabfolder.h. */
#include "grabfolder.h"
#include "ui.h"

#include <glib/gstdio.h>

static Str pictures()
{
    const char *p = g_get_user_special_dir(G_USER_DIRECTORY_PICTURES);
    Str d = p ? p : "";
    return d.empty() || real_path(d) == real_path(home()) ? path_join(home(), "Pictures") : d;
}

/* Where the pictures go: the folder that was chosen, or Screenshots in Pictures. Movies go on the Desktop unless one was chosen. */
Str folder_for(const Str &what)
{
    Str chosen = expand_home(conf.text("grab", "folder"));
    if (!chosen.empty()) return chosen;
    if (what != "Picture") { const char *d = g_get_user_special_dir(G_USER_DIRECTORY_DESKTOP); return d ? d : home(); }
    return path_join(pictures(), "Screenshots");
}

void tidy_shots_folder()
{
    Str old = path_join(pictures(), "screenshots"), now = path_join(pictures(), "Screenshots");
    if (!is_dir(old) || expand_home(conf.text("grab", "folder")) == old) return;
    if (!l_exists(now)) { g_rename(old.c_str(), now.c_str()); return; }
    /* both are there: move the pictures across, never over one that has the same name */
    if (is_link(old) || !is_dir(now) || real_path(old) == real_path(now)) return;
    for (const Str &name : list_dir(old)) {
        size_t dot = name.rfind('.');
        if (dot == Str::npos || dot == 0) dot = name.size();
        Str to = path_join(now, name);
        for (int n = 2; l_exists(to); n++) to = path_join(now, fmt("%s (%d)%s", name.substr(0, dot), n, name.substr(dot)));
        g_rename(path_join(old, name).c_str(), to.c_str());
    }
    g_rmdir(old.c_str());                    // stays if anything could not be moved
}
