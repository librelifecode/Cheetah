/* The picture of a movie and the line to drag along under it, for Player and the Finder's Quick Look. */
#pragma once
#include "media.h"

constexpr int BANDS = 24;
inline int even(double v) { return (int)std::nearbyint(v); }            // round() of Python: halves go to the even number
void foreground(cairo_t *cr, GtkWidget *w);                 // the colour of its text

struct Holder {                                             // whoever has these widgets
    Keep<media::Engine> engine;
    virtual ~Holder() = default;
    virtual bool closed() = 0;
    virtual bool keep_shape() { return false; }             // the window is still being dragged larger
    virtual bool finding() { return false; }                // a film's address is being looked up
    virtual void sought(double ns) {}
};

/* Something with a line to drag along: the base of the display strip and the movie controller's timeline. */
struct Slider {
    GtkWidget *w;
    Holder *win;
    std::optional<double> drag;
    std::optional<Str> over;
    std::optional<std::pair<int64_t, int>> seen;
    int grip = 22;                                                      // how much of the bottom takes the pointer
    Slider(Holder *win, int width, int height);
    virtual ~Slider() = default;
    virtual std::pair<int, int> span() = 0;
    virtual void draw(cairo_t *cr) = 0;
    double place();
    void tick();
    double at(double x) { auto [a, b] = span(); return std::min(1., std::max(0., (x - a) / std::max(1, b - a))); }
    bool hit(double x, double y);
    bool motion(GdkEventMotion *e);
    void release();
    void words(cairo_t *cr, const Str &t, double x, double y, double size, bool right = false);
};

/* The groove under a movie, with the time on either side. */
struct Timeline : Slider {
    explicit Timeline(Holder *win) : Slider(win, 200, 24) { grip = 24; }
    std::pair<int, int> span() override { return { 58, gtk_widget_get_allocated_width(w) - 58 }; }
    void draw(cairo_t *cr) override;
};

/* Where movies show; for music, the cover and dancing bars. */
struct Screen {
    GtkWidget *w;
    Holder *win;
    Vec<double> levels = Vec<double>(BANDS, 0.);
    Ref<GdkPixbuf> cover;
    guint timer = 0;
    explicit Screen(Holder *win);
    void tell_size();
    void write(cairo_t *cr, const Str &text, double x, double y, double width, double height);
    void draw(cairo_t *cr);
};
