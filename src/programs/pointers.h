/* The mice, touchpads and TrackPoints that are plugged in.  Apart from ui.h, because Xlib has a Window of its own. */
#pragma once
#include "base.h"

namespace pointers {
struct Pointer { Str name, key, kind; };              // the device, its key under [mouse_speed], what people call it
Vec<Pointer> list();                                  // those whose speed can be set, each name once
}
