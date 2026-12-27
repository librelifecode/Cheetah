/* Saving pictures in other formats: see pictures.h. */
#include "pictures.h"

#include <cerrno>
#include <sys/stat.h>
#include <unistd.h>

namespace pictures {
const Vec<Format> FORMATS{ { "png", "PNG", "png" }, { "jpeg", "JPEG", "jpg" }, { "webp", "WebP", "webp" }, { "tiff", "TIFF", "tiff" }, { "bmp", "BMP", "bmp" }, { "jxl", "JPEG XL", "jxl" }, { "ico", "Icon", "ico" } };
bool lossy(View kind) { return kind == "jpeg" || kind == "webp" || kind == "jxl"; }

template <class F> static void each_format(F f) { GSList *all = gdk_pixbuf_get_formats(); for (GSList *i = all; i; i = i->next) f((GdkPixbufFormat *)i->data); g_slist_free(all); }

Vec<Format> writable()
{
    std::set<Str> can;
    each_format([&](GdkPixbufFormat *f) { if (gdk_pixbuf_format_is_writable(f)) can.insert(take(gdk_pixbuf_format_get_name(f))); });
    Vec<Format> out;
    for (auto &f : FORMATS) if (can.contains(f.kind)) out.push_back(f);
    return out;
}
bool can_write(View kind) { for (auto &f : writable()) if (kind == f.kind) return true; return false; }

const std::set<Str> &readable_types()
{
    static const std::set<Str> &all = *[] {
        auto *s = new std::set<Str>;
        each_format([&](GdkPixbufFormat *f) { char **m = gdk_pixbuf_format_get_mime_types(f); for (char **x = m; x && *x; x++) s->insert(*x); g_strfreev(m); });
        return s;
    }();
    return all;
}

Str kind_for(View path)
{
    static const std::pair<const char *, const char *> EXT[] = { { "jpg", "jpeg" }, { "jpeg", "jpeg" }, { "jpe", "jpeg" }, { "tif", "tiff" }, { "tiff", "tiff" }, { "png", "png" }, { "webp", "webp" }, { "bmp", "bmp" }, { "ico", "ico" }, { "jxl", "jxl" } };
    Str e = lstrip(lower(split_ext(path).second), ".");
    for (auto &x : EXT) if (e == x.first) return x.second;
    return "";
}

Ref<GdkPixbuf> flat(GdkPixbuf *pb)
{
    if (!gdk_pixbuf_get_has_alpha(pb)) return pb;
    int w = gdk_pixbuf_get_width(pb), h = gdk_pixbuf_get_height(pb);
    auto out = own(gdk_pixbuf_new(GDK_COLORSPACE_RGB, false, 8, w, h));
    if (!out) throw Trouble("The picture is too large.");
    gdk_pixbuf_fill(out, 0xffffffff);
    gdk_pixbuf_composite(pb, out, 0, 0, w, h, 0, 0, 1, 1, GDK_INTERP_NEAREST, 255);
    return out;
}

/* Icons can be at most 256 pixels square. */
Ref<GdkPixbuf> fit_icon(GdkPixbuf *pb)
{
    int w = gdk_pixbuf_get_width(pb), h = gdk_pixbuf_get_height(pb);
    if (MAX(w, h) <= 256) return pb;
    double k = 256. / MAX(w, h);
    return own(gdk_pixbuf_scale_simple(pb, (int)MAX(1, nearest(w * k)), (int)MAX(1, nearest(h * k)), GDK_INTERP_HYPER));
}

void save(GdkPixbuf *picture, const Str &path, Str kind, double quality)
{
    Ref<GdkPixbuf> pb(picture);
    if (kind.empty()) kind = kind_for(path);
    if (!can_write(kind)) { Str ext = split_ext(path).second; throw Trouble(fmt("Pictures cannot be saved as “%s”.", !ext.empty() ? ext : !kind.empty() ? kind : "None")); }
    if (kind == "jpeg" || kind == "bmp") pb = flat(pb);
    if (kind == "ico") pb = fit_icon(pb);
    Str q = fmt("%d", std::clamp((int)quality, 1, 100));
    const char *keys[] = { lossy(kind) ? "quality" : kind == "png" ? "compression" : nullptr, nullptr }, *values[] = { lossy(kind) ? q.c_str() : kind == "png" ? "6" : nullptr, nullptr };
    Str d = dir_name(path), tmp = path_join(d.empty() ? "." : d, "." + base_name(path) + ".saving");
    struct Gone { const Str &p; ~Gone() { if (exists(p)) unlink(p.c_str()); } } gone{ tmp };
    Err e;
    if (!gdk_pixbuf_savev(pb, tmp.c_str(), kind.c_str(), (char **)keys, (char **)values, &e)) e.raise();
    struct stat st;
    bool there = exists(path);
    if (there) { if (stat(path.c_str(), &st)) file_error(errno, path); if (chmod(tmp.c_str(), st.st_mode & 0777)) file_error(errno, tmp); }
    Str to = there ? real_path(path) : path;
    if (rename(tmp.c_str(), to.c_str())) file_error(errno, tmp, to);
}

Ref<GdkPixbuf> load(const Str &path)
{
    Err e;
    auto pb = own(gdk_pixbuf_new_from_file(path.c_str(), &e));
    e.raise();
    auto turned = own(gdk_pixbuf_apply_embedded_orientation(pb));
    return turned ? turned : pb;
}

Str free_path(const Str &folder, const Str &base, const Str &ext)
{
    Str p = path_join(folder, base + "." + ext);
    for (int n = 2; l_exists(p); n++) p = path_join(folder, fmt("%s %d.%s", base, n, ext));
    return p;
}

Str convert(const Str &src, const Str &kind, double quality, const Str &folder)
{
    Str ext;
    for (auto &f : FORMATS) if (kind == f.kind) ext = f.ext;
    Str out = free_path(folder.empty() ? dir_name(src) : folder, split_ext(base_name(src)).first, ext);
    save(load(src), out, kind, quality);
    return out;
}

bool is_picture(const Str &type)
{
    if (type.starts_with("image/svg")) return false;
    for (auto &m : readable_types()) if (g_content_type_is_a(type.c_str(), m.c_str())) return true;
    return false;
}
}
