/* A picture or a PDF document, drawn at any size: what Preview and the Finder's Quick Look show.  As the
 * classes in cheetah/apps/preview.py.  They may be opened on a thread; everything else belongs on the main loop. */
#pragma once
#include "ui.h"

namespace viewer {
constexpr int GAP = 14;                                     // between PDF pages, in document pixels
struct Size { double w = 0, h = 0; };
struct Box { double x, y, w, h; };
struct Word { double x0, y0, x1, y1; Str text; int line; };
using Words = Vec<Vec<Word>>;                               // for each page, in reading order

struct Doc : Obj {
    Str path;
    int pages = 1, edits = 0;
    Size size;                                              // of the picture, or of all pages under each other
    Ref<GdkPixbuf> pb;                                      // the picture, or the frame of an animation; none for a PDF
    Ref<GdkPixbufAnimation> anim;
    virtual bool pdf() const { return false; }
    virtual void paint(cairo_t *cr, int page, double zoom, std::function<void()> again) = 0;           // again() when there is more to draw; it is kept, so it must keep its widget alive
};

struct Picture : Doc {                                      // one picture, or an animation; throws Trouble
    explicit Picture(const Str &path);
    Ref<GdkPixbufAnimationIter> it;
    bool svg;
    void paint(cairo_t *cr, int page, double zoom, std::function<void()> again) override;
    void change(GdkPixbuf *pb);
    int delay() { return MAX(20, gdk_pixbuf_animation_iter_get_delay_time(it)); }        // how long the frame stays
    void next() { gdk_pixbuf_animation_iter_advance(it, nullptr); pb = Ref<GdkPixbuf>(gdk_pixbuf_animation_iter_get_pixbuf(it)); ready = {}; }   // the loader may draw every frame into the same pixbuf
    cairo_surface_t *shown(GdkPixbuf *pb, double k);        // ready to put on the screen, k times its size
    struct { Ref<GdkPixbuf> of; double k = 0; Surface im; } ready;
private:
    int sharp_at = 0;
    Ref<GdkPixbuf> sharp;
};

struct Pdf : Doc {                                          // pages drawn by poppler's pdftoppm in the background, one under the other; throws Trouble
    explicit Pdf(const Str &path);
    Vec<Size> sizes;
    double width;
    Vec<double> tops;
    std::optional<Words> words;                             // once read_text() is done
    bool pdf() const override { return true; }
    Box rect(int n) const;                                  // page n (from 1) in document pixels
    int page_at(double y) const;
    void paint(cairo_t *cr, int page, double zoom, std::function<void()> again) override;
    void read_text(std::function<void()> then);             // the words of every page, once, in the background
    Ref<GdkPixbuf> picture(int n, int dpi = 150);
private:
    using Key = std::pair<int, int>;                        // page, dpi
    Vec<std::pair<Key, Surface>> cache;                     // the oldest first
    Vec<Key> wanted;
    bool busy = false, reading = false;
    std::function<void()> again;
    void work();
    void drawn(Key k, Surface im);
};

Vec<Size> pdf_sizes(const Str &path);                       // pages and their sizes in pixels at 96 dpi, as drawn
Words pdf_words(const Str &path, const Vec<Size> &sizes);
Ref<GdkPixbuf> pdf_page(const Str &path, int n, const Strs &size = {});                  // one page; size as for pdftoppm: { "-r", "150" }
Ref<GdkPixbuf> adjusted(GdkPixbuf *pb, double exposure, double contrast, double saturation);
}
