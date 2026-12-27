/* Desktop pictures: see wallpaper.h. */
#include "wallpaper.h"

namespace wallpaper {
Str picture_path()
{
    Str p = expand_home(conf.text("desktop", "wallpaper"));
    if (p == "none") return "";
    if (!p.empty() && exists(p)) return p;
    return data_path(path_join("wallpapers", accent().picture()));
}

static bool is_picture(const Str &name)
{
    Str n = lower(name);
    if (name[0] == '.') return false;
    for (auto *x : { ".jpg", ".jpeg", ".png", ".webp", ".svg", ".bmp", ".tif", ".tiff" }) if (n.ends_with(x)) return true;
    return false;
}

Str picture_folder() { Str p = expand_home(conf.text("desktop", "folder")); return !p.empty() && is_dir(p) ? p : ""; }

/* false once there are enough */
static bool gather(const Str &d, int64_t deep, Strs &files)
{
    Strs dirs, names;
    bool ok;
    for (auto &n : list_dir(d, &ok)) (is_dir(path_join(d, n)) ? dirs : names).push_back(n);
    if (!ok) return true;
    std::erase_if(dirs, [](auto &n) { return n[0] == '.'; }); std::sort(dirs.begin(), dirs.end()); std::sort(names.begin(), names.end());
    if (dirs.size() > 40) dirs.resize(40);
    for (auto &n : names) if (is_picture(n)) files.push_back(path_join(d, n));
    if (files.size() > 400 || std::count(d.begin(), d.end(), '/') - deep > 3) return false;
    for (auto &n : dirs) if (Str p = path_join(d, n); !is_link(p) && !gather(p, deep, files)) return false;
    return true;
}

Strs pictures(const Str &folder)
{
    Strs files;
    gather(folder, std::count(folder.begin(), folder.end(), '/'), files);
    if (files.size() > 400) files.resize(400);
    return files;
}

/* From the user's folder of pictures, or else from the folder this one is in. */
Str next_picture(const Str &now)
{
    Str chosen = picture_folder();
    Strs pics = chosen.empty() ? Strs() : pictures(chosen), others;
    if (pics.empty()) {
        Str folder = dir_name(now);
        for (auto &n : list_dir(folder)) if (is_picture(n)) pics.push_back(path_join(folder, n));
        std::sort(pics.begin(), pics.end());
    }
    for (auto &p : pics) if (p != now) others.push_back(p);
    if (others.empty()) return "";
    if (conf.flag("desktop", "random")) return others[g_random_int_range(0, (int)others.size())];
    auto at = std::find(pics.begin(), pics.end(), now);
    return at == pics.end() ? pics[0] : pics[(at - pics.begin() + 1) % pics.size()];
}

void paint_picture(cairo_t *cr, GdkPixbuf *pb, double x, double y, double w, double h, const Str &mode)
{
    double pw = gdk_pixbuf_get_width(pb), ph = gdk_pixbuf_get_height(pb);
    cairo_save(cr); cairo_rectangle(cr, x, y, w, h); cairo_clip(cr);
    if (mode == "tile") {
        gdk_cairo_set_source_pixbuf(cr, pb, x, y); cairo_pattern_set_extend(cairo_get_source(cr), CAIRO_EXTEND_REPEAT); cairo_paint(cr); cairo_restore(cr); return;
    }
    double kx = w / pw, ky = h / ph;
    if (mode == "fill") kx = ky = MAX(kx, ky);
    else if (mode == "fit") kx = ky = MIN(kx, ky);
    else if (mode == "center") kx = ky = 1;
    cairo_translate(cr, x + (w - pw * kx) / 2, y + (h - ph * ky) / 2); cairo_scale(cr, kx, ky);
    gdk_cairo_set_source_pixbuf(cr, pb, 0, 0);
    cairo_pattern_set_filter(cairo_get_source(cr), kx < 1 ? CAIRO_FILTER_GOOD : CAIRO_FILTER_BILINEAR);
    cairo_paint(cr); cairo_restore(cr);
}
}
