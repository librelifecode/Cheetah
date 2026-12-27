/* See movie.h. */
#include "movie.h"

#include <cmath>
using namespace media;

void foreground(cairo_t *cr, GtkWidget *w)
{
    GdkRGBA c;
    gtk_style_context_get_color(gtk_widget_get_style_context(w), gtk_widget_get_state_flags(w), &c);
    gdk_cairo_set_source_rgba(cr, &c);
}

/* ---- the line to drag along ---- */
Slider::Slider(Holder *p, int width, int height) : win(p)
{
    w = mk(GTK_TYPE_DRAWING_AREA, { { "hexpand", true }, { "valign", GTK_ALIGN_CENTER } });
    gtk_widget_set_size_request(w, width, height);
    gtk_widget_add_events(w, GDK_BUTTON_PRESS_MASK | GDK_BUTTON_RELEASE_MASK | GDK_POINTER_MOTION_MASK | GDK_LEAVE_NOTIFY_MASK);
    on(w, "draw", [this](GtkWidget *, cairo_t *cr) { draw(cr); });
    on(w, "button-press-event", [this](GtkWidget *, GdkEventButton *e) {
        if (e->button == 1 && hit(e->x, e->y)) { drag = at(e->x); auto &g = *win->engine; g.scrub(*drag * g.length); gtk_widget_queue_draw(w); }
        return true;
    });
    on(w, "motion-notify-event", [this](GtkWidget *, GdkEventMotion *e) { return motion(e); });
    on(w, "button-release-event", [this] { release(); return true; });
    on(w, "leave-notify-event", [this] { over = {}; });
}

double Slider::place()
{
    double n = (double)win->engine->length;
    if (n <= 0) return 0;
    return std::min(1., std::max(0., drag ? *drag : win->engine->position() / n));
}

/* Draw again only when a digit or the marker would move. */
void Slider::tick()
{
    int64_t n = win->engine->length;
    auto [a, b] = span();
    double p = place();
    std::pair<int64_t, int> now{ (int64_t)(p * n / SECOND), (int)(p * (b - a)) };
    if (seen != now) { seen = now; gtk_widget_queue_draw(w); }
}

bool Slider::hit(double x, double y)
{
    auto [a, b] = span();
    return win->engine->length > 0 && win->engine->can_seek && a - 8 <= x && x <= b + 8 && y > gtk_widget_get_allocated_height(w) - grip;
}

bool Slider::motion(GdkEventMotion *e)
{
    auto &g = *win->engine;
    if (drag) { drag = at(e->x); g.scrub(*drag * g.length); gtk_widget_queue_draw(w); return true; }
    std::optional<Str> now;
    if (hit(e->x, e->y)) now = clock(at(e->x) * g.length);
    if (now != over) { over = now; gtk_widget_set_tooltip_text(w, over ? over->c_str() : nullptr); }
    return false;
}

void Slider::release()
{
    if (!drag) return;
    double ns = *drag * win->engine->length;
    win->engine->end_scrub(ns); win->sought(ns); drag = {}; gtk_widget_queue_draw(w);
}

void Slider::words(cairo_t *cr, const Str &t, double x, double y, double size, bool right)
{
    cairo_select_font_face(cr, "Lucida Grande, DejaVu Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL); cairo_set_font_size(cr, size);
    cairo_text_extents_t e = {};
    if (right) cairo_text_extents(cr, t.c_str(), &e);
    cairo_move_to(cr, x - e.x_advance, y); cairo_show_text(cr, t.c_str());
}

void Timeline::draw(cairo_t *cr)
{
    double n = (double)win->engine->length, y = gtk_widget_get_allocated_height(w) / 2., pos = place();
    auto [a, b] = span();
    foreground(cr, w);
    words(cr, clock(pos * n), a - 12, y + 4, 10.5, true); words(cr, n ? "-" + clock(n * (1 - pos)) : "0:00", b + 12, y + 4, 10.5);
    RGB c = accent_rgb();
    rounded(cr, a - 3.5, y - 4, b - a + 7, 8, 4);
    Gradient(0, y - 4, 0, y + 4).stop(0, .52, .53, .55).stop(.4, .80, .81, .83).stop(1, .94, .94, .95).use(cr);
    cairo_fill_preserve(cr); cairo_set_source_rgb(cr, .42, .43, .46); cairo_set_line_width(cr, 1); cairo_stroke(cr);
    if (n <= 0) return;
    double x = a + (b - a) * pos;
    if (x > a) {
        rounded(cr, a - 3, y - 3.5, x - a + 3, 7, 3.5);
        RGB low = c, high = c;
        for (auto &k : low) k *= .75;
        for (auto &k : high) k = std::min(1., k + .45);
        Gradient(0, y - 4, 0, y + 4).stop(0, low).stop(.45, c).stop(1, high).use(cr); cairo_fill(cr);
    }
    cairo_arc(cr, x, y + 1, 7.5, 0, 7); cairo_set_source_rgba(cr, 0, 0, 0, .25); cairo_fill(cr);
    cairo_arc(cr, x, y, 7, 0, 7);
    Gradient g(0, y - 7, 0, y + 7);
    for (auto &[o, v] : { std::pair{ 0., 1. }, { .45, .88 }, { .5, .74 }, { 1., .97 } }) g.stop(o, v, v, v < .97 ? v + .02 : v);
    g.use(cr); cairo_fill_preserve(cr); cairo_set_source_rgb(cr, .38, .39, .43); cairo_stroke(cr);
}

/* ---- the picture ---- */
Screen::Screen(Holder *p) : win(p)
{
    w = mk(GTK_TYPE_DRAWING_AREA, { { "hexpand", true }, { "vexpand", true } });
    gtk_widget_set_size_request(w, 320, 120);
    gtk_widget_add_events(w, GDK_BUTTON_PRESS_MASK | GDK_POINTER_MOTION_MASK | GDK_SCROLL_MASK);
    on(w, "draw", [this](GtkWidget *, cairo_t *cr) { draw(cr); return true; }); on(w, "size-allocate", [this] { tell_size(); });
}

/* While the window is being dragged larger the frames are stretched; new ones are asked for once it rests. */
void Screen::tell_size()
{
    stop(timer);
    if (win->closed()) return;
    timer = after(120, [this] {
        if (win->keep_shape()) return true;
        timer = 0;
        int k = gtk_widget_get_scale_factor(w);
        win->engine->show_in(gtk_widget_get_allocated_width(w) * k, gtk_widget_get_allocated_height(w) * k);
        return false;
    });
}

/* Subtitles, at the bottom of a picture of that place and size: white with a dark rim, to be read on anything. */
void Screen::write(cairo_t *cr, const Str &text, double x, double y, double width, double height)
{
    auto lay = own(gtk_widget_create_pango_layout(w, ""));
    pango_layout_set_markup(lay, text.c_str(), -1);
    double size = std::max(11., height * .052);
    PangoFontDescription *f = pango_font_description_copy(pango_context_get_font_description(gtk_widget_get_pango_context(w)));
    pango_font_description_set_absolute_size(f, size * PANGO_SCALE); pango_font_description_set_weight(f, PANGO_WEIGHT_SEMIBOLD); pango_layout_set_font_description(lay, f); pango_font_description_free(f);
    pango_layout_set_width(lay, (int)(width * .9 * PANGO_SCALE)); pango_layout_set_alignment(lay, PANGO_ALIGN_CENTER); pango_layout_set_wrap(lay, PANGO_WRAP_WORD_CHAR);
    int tall;
    pango_layout_get_pixel_size(lay, nullptr, &tall);
    cairo_save(cr); cairo_move_to(cr, x + width * .05, y + height - tall - height * .05);
    pango_cairo_layout_path(cr, lay); cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
    cairo_set_source_rgba(cr, 0, 0, 0, .85); cairo_set_line_width(cr, std::max(2., size * .16)); cairo_stroke_preserve(cr); cairo_set_source_rgb(cr, 1, 1, 1); cairo_fill(cr); cairo_restore(cr);
}

void Screen::draw(cairo_t *cr)
{
    double W = gtk_widget_get_allocated_width(w), H = gtk_widget_get_allocated_height(w);
    Engine &e = *win->engine;
    auto black = [&] { cairo_set_source_rgb(cr, 0, 0, 0); cairo_paint(cr); };
    if (e.video) {
        if (!e.picture || !e.shape) { black(); return; }
        double k = std::min(W / e.shape->first, H / e.shape->second), iw = e.shape->first * k, ih = e.shape->second * k;
        if (std::fabs(iw - W) < 2) iw = W;                              // no hairline of black when the shapes agree
        if (std::fabs(ih - H) < 2) ih = H;
        double x = even((W - iw) / 2), y = even((H - ih) / 2);
        if (iw < W || ih < H) black();
        double sx = iw / cairo_image_surface_get_width(e.picture), sy = ih / cairo_image_surface_get_height(e.picture);
        cairo_save(cr); cairo_translate(cr, x, y); cairo_rectangle(cr, 0, 0, iw, ih); cairo_clip(cr); cairo_scale(cr, sx, sy); cairo_set_source_surface(cr, e.picture, 0, 0);
        int f = gtk_widget_get_scale_factor(w);
        bool same = std::fabs(sx * f - 1) < .004 && std::fabs(sy * f - 1) < .004;
        cairo_pattern_t *s = cairo_get_source(cr);
        cairo_pattern_set_filter(s, same ? CAIRO_FILTER_NEAREST : CAIRO_FILTER_BILINEAR); cairo_pattern_set_extend(s, CAIRO_EXTEND_PAD);
        cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE); cairo_paint(cr); cairo_restore(cr);
        if (Str t = e.line(); !t.empty()) write(cr, t, x, y, iw, ih);
        return;
    }
    if (win->finding()) { black(); write(cr, "Finding the video…", 0, 0, W, H); return; }
    Gradient(0, 0, 0, H).stop(0, .04, .05, .09).stop(1, .13, .17, .27).use(cr); cairo_paint(cr);
    double x0 = 0;
    if (cover) {
        int cw = gdk_pixbuf_get_width(cover), ch = gdk_pixbuf_get_height(cover);
        double s = std::min(H - 28, W * .4), k = s / std::max(cw, ch);
        cairo_save(cr); cairo_translate(cr, 16, (H - ch * k) / 2); cairo_scale(cr, k, k); gdk_cairo_set_source_pixbuf(cr, cover, 0, 0); cairo_paint(cr); cairo_restore(cr);
        x0 = 16 + cw * k;
    }
    double bw = (W - x0 - 32) / BANDS, base = H * .78;
    RGB c = accent_rgb(), light = c;
    for (auto &k : light) k = std::min(1., k + .5);
    for (int n = 0; n < BANDS; n++) { double h = std::max(2., levels[n] * (base - 14)); cairo_rectangle(cr, x0 + 17 + n * bw, base - h, bw - 3, h); }
    Gradient(0, 14, 0, base).stop(0, light).stop(1, c).use(cr); cairo_fill(cr);
    for (int n = 0; n < BANDS; n++) cairo_rectangle(cr, x0 + 17 + n * bw, base + 2, bw - 3, levels[n] * (base - 14) * .4);
    Gradient(0, base, 0, H).stop(0, c, .4).stop(1, c, 0).use(cr); cairo_fill(cr);
}
