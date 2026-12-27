/* Pictures and PDF documents: see viewer.h. */
#include "viewer.h"
#include "pictures.h"

namespace viewer {
static Ref<GdkPixbuf> sized(GdkPixbuf *pb, double k) { return own(gdk_pixbuf_scale_simple(pb, (int)MAX(1, nearest(gdk_pixbuf_get_width(pb) * k)), (int)MAX(1, nearest(gdk_pixbuf_get_height(pb) * k)), GDK_INTERP_BILINEAR)); }

/* A surface that cairo could make: beyond 32767 pixels, or without memory, it hands out one that only looks like it. */
static Surface good(cairo_surface_t *s) { Surface out(s); if (auto e = cairo_surface_status(s)) throw Trouble(cairo_status_to_string(e)); return out; }

/* ---- pictures ---- */
Picture::Picture(const Str &p)
{
    path = p;
    Err e;
    auto a = own(gdk_pixbuf_animation_new_from_file(p.c_str(), &e));
    e.raise();
    if (gdk_pixbuf_animation_is_static_image(a)) pb = own(gdk_pixbuf_apply_embedded_orientation(gdk_pixbuf_animation_get_static_image(a)));
    else { anim = a; it = own(gdk_pixbuf_animation_get_iter(a, nullptr)); pb = Ref<GdkPixbuf>(gdk_pixbuf_animation_iter_get_pixbuf(it)); }
    if (!pb) throw Trouble("The picture could not be read.");
    Str low = lower(p);
    svg = low.ends_with(".svg") || low.ends_with(".svgz");
    size = { (double)gdk_pixbuf_get_width(pb), (double)gdk_pixbuf_get_height(pb) };
}

/* Kept, for scaling a photo takes far longer than showing it. */
cairo_surface_t *Picture::shown(GdkPixbuf *of, double k)
{
    k = MIN(1, k);
    if (!ready.im || ready.of.p != of || ready.k != k) ready = { Ref<GdkPixbuf>(of), k, good(gdk_cairo_surface_create_from_pixbuf(k == 1 ? Ref<GdkPixbuf>(of) : sized(of, k), 1, nullptr)) };
    return ready.im;
}

void Picture::paint(cairo_t *cr, int, double zoom, std::function<void()>)
{
    Ref<GdkPixbuf> now = pb;
    double k = 1, sx, sy;
    if (svg && zoom > 1.05 && !edits) {                                 // draw vector pictures again at the size shown
        int want = (int)MIN(6000, size.w * zoom);
        if (!sharp || sharp_at != want) { sharp = own(gdk_pixbuf_new_from_file_at_size(path.c_str(), want, -1, nullptr)); sharp_at = want; if (!sharp) sharp = pb; }
        now = sharp; k = size.w / gdk_pixbuf_get_width(now);
    }
    cairo_surface_get_device_scale(cairo_get_target(cr), &sx, &sy);
    cairo_surface_t *im = shown(now, zoom * k * sx);
    cairo_scale(cr, size.w * zoom / cairo_image_surface_get_width(im), size.h * zoom / cairo_image_surface_get_height(im));
    cairo_set_source_surface(cr, im, 0, 0);
    cairo_pattern_set_filter(cairo_get_source(cr), zoom * k >= 3 ? CAIRO_FILTER_NEAREST : CAIRO_FILTER_GOOD);
    cairo_paint(cr);
}

void Picture::change(GdkPixbuf *to) { pb = Ref<GdkPixbuf>(to); anim = nullptr; edits++; size = { (double)gdk_pixbuf_get_width(pb), (double)gdk_pixbuf_get_height(pb) }; }

/* ---- poppler's commands ---- */
static Ran poppler(const Strs &argv, int timeout)
{
    Ran r = run_wait(argv, timeout);
    if (!r.started) file_error(ENOENT, argv[0]);
    if (r.late) { Strs v; for (auto &a : argv) v.push_back(repr(a)); throw Trouble(fmt("Command '[%s]' timed out after %d seconds", join(", ", v), timeout)); }
    return r;
}

static Str plain_lines(const Str &bytes) { return swap_all(swap_all(valid(bytes), "\r\n", "\n"), "\r", "\n"); }

static Size px(const Str &spec, const Str &rot)
{
    Strs v = words_of(spec);
    if (v.size() < 3) throw Trouble(fmt("not enough values to unpack (expected 3, got %d)", v.size()));
    auto number = [](const Str &t) { auto n = to_real(t); if (!n) throw Trouble("could not convert string to float: " + repr(t)); return *n * 96 / 72; };
    Size s{ number(v[0]), number(v[2]) };
    Str r = strip(rot);
    if (r == "90" || r == "270") std::swap(s.w, s.h);
    return s;
}

/* Turned pages are turned here too. */
Vec<Size> pdf_sizes(const Str &path)
{
    Ran out = poppler({ "pdfinfo", path }, 30);
    std::map<Str, Str> fields;
    for (auto &l : lines_of(plain_lines(out.out))) if (has(l, ":")) { auto p = partition(l, ":"); fields[p.a] = p.b; }
    if (out.status || !fields.contains("Pages")) { Strs e = lines_of(strip(valid(out.err))); throw Trouble(e.empty() ? "This is not a PDF document." : e.back()); }
    auto n = to_int(fields["Pages"]);
    if (!n) throw Trouble("invalid literal for int() with base 10: " + repr(fields["Pages"]));
    auto field = [&](const char *k, const char *o) { auto i = fields.find(k); return i == fields.end() ? Str(o) : i->second; };
    Vec<Size> sizes(MAX(0, *n), px(field("Page size", "612 x 792"), field("Page rot", "0")));
    if (1 < *n && *n <= 3000) {
        static const Re &turned = *new Re("Page\\s+(\\d+)\\s+rot:\\s*(\\d+)"), &size = *new Re("Page\\s+(\\d+)\\s+size:\\s*(.+)");
        Strs lines = lines_of(plain_lines(poppler({ "pdfinfo", "-f", "1", "-l", std::to_string(*n), path }, 30).out));
        std::map<int64_t, Str> rot;
        for (auto &l : lines) if (auto m = turned.match(l)) rot[to_int(m[1]).value_or(0)] = m[2];
        for (auto &l : lines) if (auto m = size.match(l)) { int64_t k = to_int(m[1]).value_or(0); if (1 <= k && k <= *n) sizes[k - 1] = px(m[2], rot.contains(k) ? rot[k] : "0"); }
    }
    return sizes;
}

static Str plain(View s)                                                // pdftotext writes no other marks than these
{
    static const std::pair<const char *, const char *> MARKS[] = { { "&amp;", "&" }, { "&lt;", "<" }, { "&gt;", ">" }, { "&quot;", "\"" }, { "&apos;", "'" }, { "&#39;", "'" } };
    Str out;
    while (!s.empty()) {
        bool hit = false;
        if (s[0] == '&') for (auto &m : MARKS) if (s.starts_with(m.first)) { out += m.second; s.remove_prefix(strlen(m.first)); hit = true; break; }
        if (!hit) { out += s[0]; s.remove_prefix(1); }
    }
    return out;
}

Words pdf_words(const Str &path, const Vec<Size> &sizes)
{
    static const Re &word = *new Re("<page width=\"([\\d.]+)\" height=\"([\\d.]+)\">|<line\\b|<word xMin=\"([\\d.]+)\" yMin=\"([\\d.]+)\" xMax=\"([\\d.]+)\" yMax=\"([\\d.]+)\">(.*?)</word>", "sb");
    Str text = valid(poppler({ "pdftotext", "-bbox-layout", "-enc", "UTF-8", path, "-" }, 180).out);
    Words pages;
    double k = 1;
    int line = 0;
    for (auto &m : word.all(text)) {
        auto n = [&](int i) { return g_ascii_strtod(m[i].c_str(), nullptr); };
        if (m.took(1)) {
            double w = n(1);
            if (w == 0) w = 1;
            k = pages.size() < sizes.size() ? sizes[pages.size()].w / w : 96. / 72;
            pages.emplace_back(); continue;
        }
        if (!m.took(3)) { line++; continue; }
        if (!pages.empty()) pages.back().push_back({ n(3) * k, n(4) * k, n(5) * k, n(6) * k, plain(m[7]), line });
    }
    if (pages.size() < sizes.size()) pages.resize(sizes.size());
    return pages;
}

/* Plain pixels through a pipe: packing them as PNG first takes ten times as long. */
Ref<GdkPixbuf> pdf_page(const Str &path, int n, const Strs &size)
{
    Strs argv{ "pdftoppm", "-singlefile" };
    argv.insert(argv.end(), size.begin(), size.end());
    for (auto &a : { Str("-f"), std::to_string(n), Str("-l"), std::to_string(n), path }) argv.push_back(a);
    auto *data = new Str(poppler(argv, 120).out);
    static const Re &head = *new Re("P6\\s+(\\d+)\\s+(\\d+)\\s+255\\s", "b");
    auto m = head.match(View(*data).substr(0, 100));
    int64_t w = m ? to_int(m[1]).value_or(0) : 0, h = m ? to_int(m[2]).value_or(0) : 0;
    if (w <= 0 || h <= 0 || w > 1 << 20 || h > 1 << 20 || (int64_t)data->size() - m.end() < w * h * 3) { delete data; throw Trouble("The page could not be drawn."); }
    GBytes *b = g_bytes_new_with_free_func(data->data() + m.end(), w * h * 3, [](gpointer d) { delete (Str *)d; }, data);
    auto pb = own(gdk_pixbuf_new_from_bytes(b, GDK_COLORSPACE_RGB, false, 8, (int)w, (int)h, (int)w * 3));
    g_bytes_unref(b);
    return pb;
}

/* ---- PDF documents ---- */
Pdf::Pdf(const Str &p)
{
    path = p;
    sizes = pdf_sizes(p);
    pages = (int)sizes.size();
    if (sizes.empty()) throw Trouble("max() iterable argument is empty");
    width = 0;
    for (auto &s : sizes) width = MAX(width, s.w);
    double y = 0;
    for (auto &s : sizes) { tops.push_back(y); y += s.h + GAP; }
    size = { width, y - GAP };
}

Box Pdf::rect(int n) const { auto &s = sizes[n - 1]; return { (width - s.w) / 2, tops[n - 1], s.w, s.h }; }
int Pdf::page_at(double y) const { return MAX(1, MIN(pages, (int)(std::upper_bound(tops.begin(), tops.end(), y) - tops.begin()))); }

void Pdf::paint(cairo_t *cr, int, double zoom, std::function<void()> then)
{
    double x0, y0, x1, y1;
    cairo_clip_extents(cr, &x0, &y0, &x1, &y1);
    int dpi = (int)std::clamp<int64_t>(nearest(96 * zoom), 36, 400), last = 0;
    Vec<Key> want;
    auto kept = [&](Key k) -> cairo_surface_t * { for (auto &c : cache) if (c.first == k) return c.second; return nullptr; };
    for (int n = page_at(y0 / zoom - GAP); n <= pages; n++) {
        Box r = rect(n);
        double px = r.x * zoom, py = r.y * zoom, w = r.w * zoom, h = r.h * zoom;
        if (py > y1) break;
        last = n;
        cairo_set_source_rgba(cr, 0, 0, 0, .25); cairo_rectangle(cr, px + 2, py + 3, w, h); cairo_fill(cr);
        cairo_set_source_rgb(cr, 1, 1, 1); cairo_rectangle(cr, px, py, w, h); cairo_fill(cr);
        cairo_surface_t *got = kept({ n, dpi });
        if (!got) {
            want.emplace_back(n, dpi);
            for (size_t i = cache.size(); i-- && !got;) if (cache[i].first.first == n) got = cache[i].second;
        }
        if (got) {
            cairo_save(cr); cairo_translate(cr, px, py); cairo_scale(cr, w / cairo_image_surface_get_width(got), h / cairo_image_surface_get_height(got));
            cairo_set_source_surface(cr, got, 0, 0); cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_GOOD); cairo_paint(cr); cairo_restore(cr);
        }
    }
    if (last && last < pages && !kept({ last + 1, dpi })) want.emplace_back(last + 1, dpi);              // the page that comes next
    wanted = want; again = std::move(then);
    work();
}

void Pdf::work()
{
    if (busy || wanted.empty()) return;
    Key k = wanted[0];
    wanted.erase(wanted.begin()); busy = true;
    thread([me = Keep<Pdf>(this), k] {
        Surface im;
        try { im = good(gdk_cairo_surface_create_from_pixbuf(pdf_page(me->path, k.first, { "-r", std::to_string(k.second) }), 1, nullptr)); } catch (const Trouble &) {}
        idle([me, k, im] { me->drawn(k, im); });
    });
}

void Pdf::drawn(Key k, Surface im)
{
    busy = false;
    if (im) {
        bool there = false;                                             // a page asked for again while it was being drawn comes twice
        for (auto &c : cache) if (c.first == k) { c.second = im; there = true; }
        if (!there) cache.emplace_back(k, im);
        int64_t room = 160 << 20;                                       // keep pages up to 160 MB
        for (size_t i = cache.size(); i--;) {
            room -= (int64_t)cairo_image_surface_get_stride(cache[i].second) * cairo_image_surface_get_height(cache[i].second);
            if (room < 0 && cache[i].first != k) cache.erase(cache.begin() + i);
        }
        if (again) { auto f = again; f(); }
    }
    work();
}

void Pdf::read_text(std::function<void()> then)
{
    if (words) { then(); return; }
    if (reading) return;
    reading = true;
    thread([me = Keep<Pdf>(this), then = std::move(then)]() mutable {
        Words w;
        try { w = pdf_words(me->path, me->sizes); } catch (const Trouble &) { w.assign(me->sizes.size(), {}); }
        idle([me, w = std::move(w), then = std::move(then)]() mutable { me->words = std::move(w); then(); });
    });
}

Ref<GdkPixbuf> Pdf::picture(int n, int dpi) { return pdf_page(path, n, { "-r", std::to_string(dpi) }); }

/* ---- colours ---- */
/* Brighter or darker, more or less contrast, more or less colour. */
Ref<GdkPixbuf> adjusted(GdkPixbuf *pb, double exposure, double contrast, double saturation)
{
    int w = gdk_pixbuf_get_width(pb), h = gdk_pixbuf_get_height(pb);
    Surface orig = good(cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h)), s = good(cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h));
    { Paint c(orig); gdk_cairo_set_source_pixbuf(c, pb, 0, 0); cairo_paint(c); }
    {
        Paint cr(s);
        cairo_set_source_surface(cr, orig, 0, 0); cairo_paint(cr);
        if (contrast > 0) { cairo_set_operator(cr, CAIRO_OPERATOR_OVERLAY); cairo_set_source_surface(cr, orig, 0, 0); cairo_paint_with_alpha(cr, MIN(1, contrast)); }
        else if (contrast < 0) { cairo_set_operator(cr, CAIRO_OPERATOR_ATOP); cairo_set_source_rgb(cr, .5, .5, .5); cairo_paint_with_alpha(cr, MIN(.9, -contrast * .8)); }
        if (exposure > 0) { cairo_set_operator(cr, CAIRO_OPERATOR_SCREEN); cairo_set_source_rgb(cr, exposure * .7, exposure * .7, exposure * .7); cairo_paint(cr); }
        else if (exposure < 0) { double g = 1 + exposure * .8; cairo_set_operator(cr, CAIRO_OPERATOR_MULTIPLY); cairo_set_source_rgb(cr, g, g, g); cairo_paint(cr); }
        cairo_set_operator(cr, CAIRO_OPERATOR_DEST_IN); cairo_set_source_surface(cr, orig, 0, 0); cairo_paint(cr);         // keep the original transparency
    }
    cairo_surface_flush(s);
    auto out = own(gdk_pixbuf_get_from_surface(s, 0, 0, w, h));
    if (!gdk_pixbuf_get_has_alpha(pb)) out = pictures::flat(out);
    if (std::fabs(saturation - 1) > .01) gdk_pixbuf_saturate_and_pixelate(out, out, (float)saturation, false);
    return out;
}
}
