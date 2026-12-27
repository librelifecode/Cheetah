/* The few X11 calls GDK does not offer.  Apart from ui.h, because Xlib has a Window of its own. */
#pragma once
#include "base.h"
#include <gdk/gdk.h>

/* ---- X11, on a connection of our own ---- */
namespace x11 {
unsigned long atom(const char *name);
unsigned long root();
std::optional<Vec<unsigned long>> longs(unsigned long win, const char *name);
std::optional<Str> bytes(unsigned long win, const char *name);
Str text(unsigned long win, const char *name);
void set_longs(unsigned long win, const char *name, const Vec<unsigned long> &v, const char *kind = "CARDINAL");
void remove(unsigned long win, const char *name);
void message(unsigned long win, const char *name, const Vec<long> &data);
bool press(const Strs &keys);
void kill(unsigned long win);
bool geometry(unsigned long win, int r[4]);           // x, y, width, height on the root window
unsigned long xid(GdkWindow *w);                       // 0 for none
}
