/* Marks on a picture: see markup.h. */
#include "markup.h"

#include <cmath>

namespace marks {
static void arrow(cairo_t *cr, const Mark &m)
{
    double dx = m.x1 - m.x0, dy = m.y1 - m.y0, len = std::hypot(dx, dy);
    if (len < 1) return;
    double ux = dx / len, uy = dy / len, head = std::min(m.width * 4.5, len * .7), half = head * .55;
    double bx = m.x1 - ux * head, by = m.y1 - uy * head;    // where the head begins
    cairo_set_line_width(cr, m.width); cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_move_to(cr, m.x0, m.y0); cairo_line_to(cr, bx + ux, by + uy); cairo_stroke(cr);
    cairo_move_to(cr, m.x1, m.y1); cairo_line_to(cr, bx - uy * half, by + ux * half); cairo_line_to(cr, bx + uy * half, by - ux * half); cairo_close_path(cr); cairo_fill(cr);
}

void paint(cairo_t *cr, const Mark &m)
{
    cairo_save(cr);
    cairo_set_source_rgb(cr, m.colour[0], m.colour[1], m.colour[2]);
    if (m.tool == ARROW) arrow(cr, m);
    else if (m.tool == HIGHLIGHT) {                         // dark stays dark under it, as with a marker pen
        cairo_set_operator(cr, CAIRO_OPERATOR_MULTIPLY);
        cairo_rectangle(cr, std::min(m.x0, m.x1), std::min(m.y0, m.y1), std::fabs(m.x1 - m.x0), std::fabs(m.y1 - m.y0));
        cairo_fill(cr);
    } else if (m.tool == TEXT && !m.text.empty()) {
        auto layout = own(pango_cairo_create_layout(cr));
        PangoFontDescription *font = pango_font_description_from_string("Sans Bold");
        pango_font_description_set_absolute_size(font, m.width * 6 * PANGO_SCALE);
        pango_layout_set_font_description(layout, font);
        pango_font_description_free(font);
        pango_layout_set_text(layout, m.text.c_str(), -1);
        cairo_move_to(cr, m.x0, m.y0);
        pango_cairo_layout_path(cr, layout);
        bool light = m.colour[0] * .3 + m.colour[1] * .6 + m.colour[2] * .1 > .55;     // an edge that reads on any background
        cairo_set_source_rgba(cr, !light, !light, !light, .85); cairo_set_line_width(cr, m.width * .9); cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
        cairo_stroke_preserve(cr);
        cairo_set_source_rgb(cr, m.colour[0], m.colour[1], m.colour[2]); cairo_fill(cr);
    }
    cairo_restore(cr);
}

Ref<GdkPixbuf> marked(GdkPixbuf *pb, const Mark &m)
{
    int w = gdk_pixbuf_get_width(pb), h = gdk_pixbuf_get_height(pb);
    Surface s(cairo_image_surface_create(gdk_pixbuf_get_has_alpha(pb) ? CAIRO_FORMAT_ARGB32 : CAIRO_FORMAT_RGB24, w, h));
    if (cairo_surface_status(s)) return {};
    cairo_t *cr = cairo_create(s);
    gdk_cairo_set_source_pixbuf(cr, pb, 0, 0);
    cairo_paint(cr);
    paint(cr, m);
    cairo_destroy(cr);
    return own(gdk_pixbuf_get_from_surface(s, 0, 0, w, h));
}
}
