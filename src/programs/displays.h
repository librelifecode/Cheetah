/* Monitors, through xrandr.  As cheetah/displays.py, which the session and the shell use: what is saved here they read. */
#pragma once
#include "base.h"

namespace displays {
extern const Vec<int> SIZES;                        // how large things look on a display, in per cent
struct Output {
    Str name, rotation = "normal", mode, best, edid;
    bool connected = false, primary = false, on = false, zoomed = false;    // zoomed: whether the X server is stretching the picture now
    int x = 0, y = 0, w = 0, h = 0, mm = 0, zoom = 100;
    double rate = 0;
    Vec<std::pair<Str, Vec<double>>> modes;         // in the order xrandr lists them

    const Vec<double> *rates(const Str &m) const;
    double fastest(const Str &m) const;
    Str title() const;                              // the name inside the monitor's own description
    std::pair<int, int> dots() const;
    std::pair<int, int> size() const;               // the room on the desktop it takes
    int suggested() const;
};
using Outputs = Vec<Output>;
Outputs parse(const Str &text);
Outputs read();
Str signature(const Outputs &outs);
Strs plan(const Outputs &outs);                     // the xrandr command for these outputs
void tidy(Outputs &outs);                           // the picture's corner to 0,0, and one main display
void save(const Outputs &outs);
bool restore(bool hotplug = false);                 // true when something changed
}
