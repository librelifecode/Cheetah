/* What Preview shows, the pictures it saves in other formats, and the thumbnails every program shares. */
#include "check.h"
#define PROGRAM(x)
#include "../../src/programs/preview.cc"
#include "../../src/programs/images.h"
#include "../../src/programs/pictures.h"
#include "../../src/programs/viewer.h"

#include <cairo-pdf.h>
#include <sys/stat.h>
#include <utime.h>

using Pb = Ref<GdkPixbuf>;
static Pb plain(int w, int h, guint32 colour, bool alpha = false) { auto pb = own(gdk_pixbuf_new(GDK_COLORSPACE_RGB, alpha, 8, w, h)); gdk_pixbuf_fill(pb, colour); return pb; }
static Str png(GdkPixbuf *pb, const Str &p) { Err e; gdk_pixbuf_save(pb, p.c_str(), "png", &e, nullptr); e.raise(); return p; }
static Pb read(const Str &p) { Err e; auto pb = own(gdk_pixbuf_new_from_file(p.c_str(), &e)); e.raise(); return pb; }
static std::pair<int, int> shape(GdkPixbuf *pb) { return { gdk_pixbuf_get_width(pb), gdk_pixbuf_get_height(pb) }; }
static std::pair<int, int> shape(cairo_surface_t *s) { return { cairo_image_surface_get_width(s), cairo_image_surface_get_height(s) }; }
using Shape = std::pair<int, int>;

/* ---- saving in other formats ---- */
static Str source(const char *folder)
{
    Str d = path_join(TMP, folder);
    make_dirs(d);
    return png(plain(40, 30, 0x3366ff80, true), d + "/Pic.png");
}

TEST(convert_beside_the_original)
{
    Str src = source("beside");
    auto kinds = pictures::writable();
    CHECK(pictures::can_write("jpeg"));
    for (auto &k : kinds) {
        Str out = pictures::convert(src, k.kind);
        SAME(dir_name(out), dir_name(src)); SAME(pictures::kind_for(out), Str(k.kind)); SAME(shape(read(out)), Shape(40, 30));
    }
}
TEST(names_never_clash)
{
    Str src = source("clash"), a = pictures::convert(src, "jpeg"), b = pictures::convert(src, "jpeg");
    CHECK(a != b); SAME(base_name(a), "Pic.jpg"); SAME(base_name(b), "Pic 2.jpg");
}
TEST(jpeg_has_no_transparency) { CHECK(!gdk_pixbuf_get_has_alpha(read(pictures::convert(source("flat"), "jpeg")))); }
TEST(what_cannot_be_written)
{
    auto pb = plain(4, 4, 0xff);
    auto words = [&](const Str &p) { try { pictures::save(pb, p); return Str(); } catch (const Trouble &e) { SAME((int)e.domain, 0); return Str(e.what()); } };
    SAME(words(TMP + "/a.gif"), "Pictures cannot be saved as “.gif”."); SAME(words(TMP + "/plain"), "Pictures cannot be saved as “None”.");
    try { pictures::save(pb, TMP + "/none/a.png"); CHECK(false); } catch (const Trouble &e) { CHECK(e.domain != 0); }
}
TEST(saving_keeps_links_and_permissions)
{
    Str p = png(plain(4, 4, 0xff), TMP + "/real.png"), l = TMP + "/link.png";
    chmod(p.c_str(), 0640); CHECK(!symlink(p.c_str(), l.c_str()));
    pictures::save(plain(8, 6, 0xff), l);
    struct stat st;
    CHECK(is_link(l)); SAME(shape(read(p)), Shape(8, 6)); stat(p.c_str(), &st); SAME((int)(st.st_mode & 0777), 0640); CHECK(!exists(TMP + "/.link.png.saving"));
}

/* ---- on the screen ---- */
struct Screen {
    Surface s{ cairo_image_surface_create(CAIRO_FORMAT_RGB24, 300, 300) };
    void paint(viewer::Doc &d) { Paint cr(s); d.paint(cr, 1, .25, nullptr); }
    Str at(int x, int y) { cairo_surface_flush(s); return Str((char *)cairo_image_surface_get_data(s) + y * cairo_image_surface_get_stride(s) + x * 4, 3); }
};
TEST(a_photo_is_scaled_once)
{
    auto pb = plain(800, 600, 0xff8000ff);
    Keep<viewer::Picture> d(new viewer::Picture(png(pb, TMP + "/photo.png")));
    Screen s;
    s.paint(*d); cairo_surface_t *first = d->ready.im; SAME(shape(first), Shape(200, 150));
    s.paint(*d); CHECK(d->ready.im.p == first);
    SAME(s.at(190, 140), Str("\x00\x80\xff", 3)); SAME(s.at(210, 140), Str("\0\0\0", 3));
    d->change(own(gdk_pixbuf_rotate_simple(pb, GDK_PIXBUF_ROTATE_CLOCKWISE))); s.paint(*d); SAME(shape(d->ready.im), Shape(150, 200));
}

static Str two_pages()
{
    Str p = TMP + "/two.pdf";
    cairo_surface_t *s = cairo_pdf_surface_create(p.c_str(), 144, 72);
    { Paint c(s); cairo_show_page(c); cairo_set_source_rgb(c, 1, 0, 0); cairo_paint(c); cairo_show_page(c); }
    cairo_surface_finish(s); cairo_surface_destroy(s);
    return p;
}
TEST(pdf_pages)
{
    if (which("pdftoppm").empty()) SKIP("poppler-utils is not installed");
    auto pb = viewer::pdf_page(two_pages(), 2, { "-r", "72" });
    SAME(shape(pb), Shape(144, 72)); SAME(Str((const char *)gdk_pixbuf_read_pixels(pb), 3), Str("\xff\0\0", 3));
    write_file(TMP + "/no.pdf", "x"); THROWS(viewer::pdf_page(TMP + "/no.pdf", 1)); THROWS(viewer::Pdf(TMP + "/no.pdf"));
}
TEST(a_page_is_kept_once)                                               // also when it was asked for again while it was being drawn
{
    if (which("pdftoppm").empty()) SKIP("poppler-utils is not installed");
    Keep<viewer::Pdf> d(new viewer::Pdf(two_pages()));
    SAME(d->pages, 2); SAME(d->size.w, 192.); SAME(d->size.h, 96. * 2 + 14); SAME(d->page_at(0), 1); SAME(d->page_at(109), 1); SAME(d->page_at(110), 2); SAME(d->page_at(1e6), 2);
    Screen s;
    int asked = 0;
    auto again = [&] { asked++; };
    for (int k = 0; k < 3; k++) { Paint cr(s.s); d->paint(cr, 1, 1, again); }
    CHECK(spin([&] { return asked >= 2; })); spin([] { return false; }, .6);
    Paint cr(s.s); d->paint(cr, 1, 1, [] {});
    SAME(s.at(100, 150), Str("\0\0\xff", 3));
    bool read = false;
    d->read_text([&] { read = true; }); CHECK(spin([&] { return read; })); SAME((int)d->words->size(), 2);
}

/* ---- thumbnails ---- */
static Keep<images::Thing> thing(const Str &p, const char *type)
{
    Keep<images::Thing> t(new images::Thing);
    struct stat st;
    stat(p.c_str(), &st);
    t->path = p; t->uri = uri_of(p); t->ctype = type; t->size = st.st_size; t->mtime = st.st_mtime; t->icon = own(g_themed_icon_new("image-x-generic"));
    return t;
}
TEST(thumbnails_are_shared)
{
    auto t = thing(png(plain(800, 400, 0x336699ff), TMP + "/größe & name.png"), "image/png");
    bool ready = false;
    CHECK(!images::thumbnail(t, 64, [&] { ready = true; })); CHECK(spin([&] { return ready; }));
    auto pb = images::thumbnail(t, 64, [] {}); SAME(shape(pb), Shape(256, 128));
    Str c = path_join(user_cache(), "thumbnails/large", take(g_compute_checksum_for_string(G_CHECKSUM_MD5, t->uri.c_str(), -1)) + ".png");
    auto kept = read(c);
    auto says = [&](const char *k) { const char *v = gdk_pixbuf_get_option(kept, k); return Str(v ? v : ""); };
    SAME(says("tEXt::Thumb::URI"), t->uri); SAME(says("tEXt::Thumb::MTime"), std::to_string(t->mtime)); SAME(says("tEXt::Software"), "Cheetah " VERSION_TEXT);
    struct stat st;
    stat(c.c_str(), &st); SAME((int)(st.st_mode & 0777), 0600); stat(dir_name(c).c_str(), &st); SAME((int)(st.st_mode & 0777), 0700);
    // one that is there is used, unless the file has changed since
    png(plain(256, 128, 0xff0000ff), c); auto again = thing(t->path, "image/png"); ready = false;
    images::thumbnail(again, 64, [&] { ready = true; }); spin([&] { return ready; }); SAME(gdk_pixbuf_read_pixels(images::thumbnail(again, 64, [] {}))[0], 0x33);
}
TEST(what_has_no_thumbnail)
{
    Str p = TMP + "/broken.png";
    write_file(p, "no picture");
    auto t = thing(p, "image/png");
    int ready = 0;
    images::thumbnail(t, 64, [&] { ready++; }); images::thumbnail(t, 64, [&] { ready++; }); CHECK(spin([&] { return ready == 2; }));
    CHECK(!images::thumbnail(t, 64, [&] { ready++; })); CHECK(t->cache->looked);
    CHECK(!images::can_thumbnail(thing(p, "text/x-nothing")));
    auto s = images::item_surface(t, 48, 1, [] {}); SAME(shape(s), Shape(48, 48)); CHECK(images::item_surface(t, 48, 1, [] {}).p == s.p);
}
/* ---- the window ---- */
static Preview &program()
{
    static Preview *p = [] { auto *p = new Preview; Err e; g_application_register(G_APPLICATION(p->app), nullptr, &e); e.raise(); return p; }();
    return *p;
}
static GtkDialog *sheet()                                               // the one that is open
{
    GtkDialog *found = nullptr;
    GList *all = gtk_window_list_toplevels();
    for (GList *l = all; l; l = l->next) if (GTK_IS_DIALOG(l->data) && gtk_widget_get_visible(GTK_WIDGET(l->data))) found = GTK_DIALOG(l->data);
    g_list_free(all);
    return found;
}
TEST(neighbours_go_the_way_the_finder_sorts)
{
    Str d = path_join(TMP, "sorted");
    make_dirs(d);
    int k = 0;
    for (auto &[n, w] : { std::pair("b10.png", 20), std::pair("b9.png", 300), std::pair("a.png", 200) }) { Str p = png(plain(w, w, 0xff0000ff), path_join(d, n)); utimbuf t{ 1000000000 + k, 1000000000 + k }; utime(p.c_str(), &t); k += 1000; }
    conf.set("finder", "sort", "name"); conf.set("finder", "sort_reversed", false);
    Keep<Viewer> v(new Viewer(&program(), d + "/b9.png"));
    auto names = [&] { Strs l; for (auto &p : v->kin) l.push_back(base_name(p)); return join(" ", l); };
    SAME(names(), "a.png b9.png b10.png");
    v->turn(1); SAME(base_name(v->path), "b10.png"); v->turn(1); SAME(base_name(v->path), "a.png"); v->turn(-1); v->turn(-1); SAME(base_name(v->path), "b9.png");
    conf.set("finder", "sort_reversed", true); CHECK(spin([&] { return names() == "b10.png b9.png a.png"; }));         // an open window follows
    v->turn(1); SAME(base_name(v->path), "a.png");
    conf.set("finder", "sort", "date"); conf.set("finder", "sort_reversed", false); CHECK(spin([&] { return names() == "a.png b9.png b10.png"; }));
    v->destroy();
    conf.set("finder", "sort", "name");
}
TEST(neighbours_go_the_way_photos_shows_them)
{
    Str one = path_join(TMP, "2024"), two = path_join(TMP, "2025");
    make_dirs(one); make_dirs(two);
    Str a = png(plain(20, 20, 0xff0000ff), path_join(one, "a.png")), b = png(plain(20, 20, 0x00ff00ff), path_join(two, "b.png")), c = png(plain(20, 20, 0x0000ffff), path_join(one, "c.png"));
    Str list = path_join(TMP, "order");
    write_file(list, c + '\0' + b + '\0' + a + '\0');
    program().open_files({ b }, { "--order=" + list });
    Viewer *v = nullptr;
    for (auto *x : program().own_windows()) if (auto *y = dynamic_cast<Viewer *>(x); y && y->path == b) v = y;
    CHECK(v); if (!v) return;
    Keep<Viewer> keep(v);
    v->turn(1); SAME(v->path, a); v->turn(1); SAME(v->path, c); v->turn(-1); v->turn(-1); SAME(v->path, b);
    conf.set("finder", "sort_reversed", true); spin([] { return false; }, .5); SAME(v->place(), 1);      // the Finder's sorting leaves it be
    conf.set("finder", "sort_reversed", false); spin([] { return false; }, .5);
    program().open_files({ b });                                        // opened again from elsewhere: its folder
    SAME((int)v->kin.size(), 1);
    v->destroy();
}
TEST(a_page_is_exported)                                                // the resolution is still known once the sheet is gone
{
    if (which("pdftoppm").empty()) SKIP("poppler-utils is not installed");
    Keep<Viewer> v(new Viewer(&program(), two_pages()));
    v->act_export();
    GtkDialog *d = sheet();
    CHECK(d); if (!d) return;
    gtk_dialog_response(d, 2);                                          // Choose…
    CHECK(spin([] { auto *d = sheet(); return d && GTK_IS_FILE_CHOOSER(d); }));
    d = sheet(); if (!d || !GTK_IS_FILE_CHOOSER(d)) return;
    Str out = TMP + "/two page 1.png";
    CHECK(spin([&] { return Str(take(gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(d)))) == out; }));
    gtk_dialog_response(d, GTK_RESPONSE_OK);
    CHECK(spin([&] { return exists(out); })); SAME(shape(read(out)), Shape(300, 150));
    v->destroy();
}
/* ---- markup ---- */
static guint32 pixel(GdkPixbuf *pb, int x, int y) { const guchar *p = gdk_pixbuf_read_pixels(pb) + y * gdk_pixbuf_get_rowstride(pb) + x * gdk_pixbuf_get_n_channels(pb); return (guint32)p[0] << 16 | p[1] << 8 | p[2]; }

TEST(marks_on_a_picture)
{
    auto white = plain(200, 100, 0xffffffff);
    auto arrow = marks::marked(white, { marks::ARROW, 20, 50, 180, 50, { 1, 0, 0 }, 4, "" });
    SAME(shape(arrow), Shape(200, 100)); CHECK(!gdk_pixbuf_get_has_alpha(arrow));
    SAME(pixel(arrow, 60, 50), 0xff0000u); SAME(pixel(arrow, 170, 53), 0xff0000u);            // the line, and the head is wider than it
    SAME(pixel(arrow, 60, 56), 0xffffffu); SAME(pixel(white, 60, 50), 0xffffffu);             // the picture it came from stays as it was
    auto dark = plain(200, 100, 0x000000ff);
    SAME(pixel(marks::marked(dark, { marks::HIGHLIGHT, 0, 0, 100, 100, { 1, 1, 0 }, 4, "" }), 50, 50), 0x000000u);      // ink stays readable
    SAME(pixel(marks::marked(white, { marks::HIGHLIGHT, 100, 100, 0, 0, { 1, 1, 0 }, 4, "" }), 50, 50), 0xffff00u);     // dragged the other way round
    auto text = marks::marked(white, { marks::TEXT, 10, 10, 10, 10, { 0, 0, 0 }, 4, "Hello" });
    int inked = 0;
    for (int y = 0; y < 100; y++) for (int x = 0; x < 200; x++) inked += pixel(text, x, y) == 0;
    CHECK(inked > 40);
    CHECK(gdk_pixbuf_get_has_alpha(marks::marked(plain(20, 20, 0xffffff00, true), { marks::ARROW, 2, 2, 18, 18, { 0, 0, 0 }, 2, "" })));
}

TESTS
