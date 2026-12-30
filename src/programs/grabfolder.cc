/* See grabfolder.h. */
#include "grabfolder.h"
#include "ui.h"

/* Where the pictures go: the folder that was chosen, or screenshots in Pictures. Movies go on the Desktop unless one was chosen. */
Str folder_for(const Str &what)
{
    auto special = [](GUserDirectory d) { const char *p = g_get_user_special_dir(d); return Str(p ? p : ""); };
    Str chosen = expand_home(conf.text("grab", "folder"));
    if (!chosen.empty()) return chosen;
    if (what != "Picture") { Str d = special(G_USER_DIRECTORY_DESKTOP); return d.empty() ? home() : d; }
    Str pics = special(G_USER_DIRECTORY_PICTURES);
    if (pics.empty() || real_path(pics) == real_path(home())) pics = path_join(home(), "Pictures");
    return path_join(pics, "screenshots");
}
