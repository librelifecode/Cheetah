/* Marks drawn on a picture in Preview: arrows, highlights and text. */
#pragma once
#include "ui.h"

namespace marks {
enum Tool { NONE, ARROW, HIGHLIGHT, TEXT };
struct Mark {
    Tool tool = NONE;
    double x0 = 0, y0 = 0, x1 = 0, y1 = 0;                  // in the pixels of the picture; text starts at x0, y0
    RGB colour{ 0, 0, 0 };
    double width = 4;                                       // of the arrow's line; text is six times as high
    Str text;
};
void paint(cairo_t *cr, const Mark &m);
Ref<GdkPixbuf> marked(GdkPixbuf *pb, const Mark &m);        // the picture with the mark on it; none if it is too large to draw on
}
