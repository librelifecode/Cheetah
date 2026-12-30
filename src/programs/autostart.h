/* Programs that open at login: the XDG autostart folders.  As cheetah/autostart.py, which the session uses. */
#pragma once
#include "base.h"

namespace autostart {
struct Entry {
    Str id, name, comment, command;
    Ref<GIcon> icon;
    bool ours = false, hidden = false, on = false;
};
Str user_dir();
Strs folders();
Vec<Entry> entries();                               // everything that could open at login here
void set(const Str &id, bool on);                   // through a copy in your own folder
void add(const Str &name, const Str &command, const Str &icon);
}
