/* Which pointing devices there are: see pointers.h. */
#include "pointers.h"
#include "../pointer.h"
#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <X11/extensions/XInput2.h>

namespace pointers {
static bool has_property(Display *d, int dev, const char *name)
{
    Atom a = XInternAtom(d, name, True), type = None;
    int fmt;
    unsigned long n = 0, left;
    unsigned char *value = nullptr;
    if (!a || XIGetProperty(d, dev, a, 0, 8, False, AnyPropertyType, &type, &fmt, &n, &left, &value) != Success) return false;
    if (value) XFree(value);
    return type != None && n > 0;
}

Vec<Pointer> list()
{
    Vec<Pointer> out;
    Display *d = XOpenDisplay(nullptr);
    if (!d) return out;
    int op, ev, err, major = 2, minor = 0, n = 0;
    if (XQueryExtension(d, "XInputExtension", &op, &ev, &err) && XIQueryVersion(d, &major, &minor) == Success) {
        XIDeviceInfo *all = XIQueryDevice(d, XIAllDevices, &n);
        for (int i = 0; all && i < n; i++) {
            Str name = all[i].name;
            if (all[i].use != XISlavePointer || has(name, "XTEST") || !has_property(d, all[i].deviceid, "libinput Accel Speed")) continue;
            char key[256];
            pointer_key(all[i].name, key, sizeof key);
            if (!*key || std::any_of(out.begin(), out.end(), [&](auto &p) { return p.key == key; })) continue;
            Str low = lower(name);
            Str kind = has(low, "trackpoint") ? "TrackPoint"
                     : has(low, "touchpad") || has(low, "trackpad") || has_property(d, all[i].deviceid, "libinput Tapping Enabled") ? "Trackpad"
                     : "Mouse";
            out.push_back({ name, key, kind });
        }
        if (all) XIFreeDeviceInfo(all);
    }
    XCloseDisplay(d);
    return out;
}
}
