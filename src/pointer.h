/* The name a mouse, touchpad or TrackPoint goes by under [mouse_speed] in the settings file.  Shared by
 * the window manager, which applies the speed, and System Preferences, which sets it. */
#pragma once
#include <string.h>

/* A key may not hold '=', '[', ']' or control characters, start with '#', or begin or end with a space. */
static inline void pointer_key(const char *name, char *out, size_t size)
{
    size_t n = 0;
    for (const char *p = name; *p && n + 1 < size; p++) {
        unsigned char c = (unsigned char)*p;
        char safe = c < 32 || c == 127 || strchr("=[]", c) ? ' ' : (char)c;
        if (!n && (safe == ' ' || safe == '#')) continue;
        out[n++] = safe;
    }
    while (n && out[n - 1] == ' ') n--;
    out[n] = 0;
}
