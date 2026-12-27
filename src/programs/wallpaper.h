/* Desktop pictures: which one is shown, which there are, and painting one.  From cheetah/finder/desktop.py. */
#pragma once
#include "ui.h"

namespace wallpaper {
Str picture_path();                                 // "" for none
Str picture_folder();                               // the folder the user keeps desktop pictures in, "" while it is not set or not there
Strs pictures(const Str &folder);                   // in a folder and the folders in it, some hundreds at most
Str next_picture(const Str &now);                   // what to show after this one, "" for nothing
void paint_picture(cairo_t *cr, GdkPixbuf *pb, double x, double y, double w, double h, const Str &mode);      // fill, fit, stretch, center or tile
}
