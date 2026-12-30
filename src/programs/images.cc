/* Icons and thumbnails: see images.h. */
#include "images.h"

#include <cerrno>
#include <cmath>
#include <sys/stat.h>
#include <unistd.h>

namespace images {
/* ---- icons ---- */
using IconKey = std::tuple<Str, int, int>;
static std::map<IconKey, Surface> &icons = *new std::map<IconKey, Surface>;

Surface icon_surface(GIcon *icon, int size, int scale)
{
    static const gulong hook = on(gtk_icon_theme_get_default(), "changed", [] { icons.clear(); });
    (void)hook;
    IconKey key{ icon ? take(g_icon_to_string(icon)) : "", size, scale };
    if (auto i = icons.find(key); i != icons.end()) return i->second;
    Ref<GdkPixbuf> pb;
    auto plain = own(g_themed_icon_new("text-x-generic"));
    for (GIcon *g : { icon, plain.p }) {
        auto info = own(g ? gtk_icon_theme_lookup_by_gicon_for_scale(gtk_icon_theme_get_default(), g, size, scale, GTK_ICON_LOOKUP_FORCE_SIZE) : nullptr);
        if (info && (pb = own(gtk_icon_info_load_icon(info, nullptr)))) break;
    }
    if (!pb) { pb = own(gdk_pixbuf_new(GDK_COLORSPACE_RGB, true, 8, size * scale, size * scale)); gdk_pixbuf_fill(pb, 0); }
    Surface s(gdk_cairo_surface_create_from_pixbuf(pb, scale, nullptr));
    if (icons.size() > 800) icons.clear();
    icons[key] = s;
    return s;
}

std::pair<double, double> surface_size(cairo_surface_t *s)
{
    double sx, sy;
    cairo_surface_get_device_scale(s, &sx, &sy);
    return { cairo_image_surface_get_width(s) / sx, cairo_image_surface_get_height(s) / sy };
}

/* ---- thumbnails ---- */
constexpr int64_t LIMIT = 80 << 20;
using Key = std::tuple<Str, int64_t, int64_t>;                          // address, time of change and size: a download can grow within one second
static std::map<Key, Vec<std::pair<Keep<Thing>, std::function<void()>>>> &busy = *new std::map<Key, Vec<std::pair<Keep<Thing>, std::function<void()>>>>;
static std::set<Key> &failed = *new std::set<Key>;                      // both are for the main loop alone
static std::map<Str, Str> &external = *new std::map<Str, Str>;
static std::set<Str> *readable;

static Str thumbs() { return path_join(user_cache(), "thumbnails"); }
static Str cached(const Str &uri, const char *kind = "large") { return path_join(thumbs(), kind, take(g_compute_checksum_for_data(G_CHECKSUM_MD5, (const guchar *)uri.data(), uri.size())) + ".png"); }

/* MIME type -> command, from the thumbnailers other packages install. */
static void load_programs()
{
    Strs dirs{ user_data() };
    for (auto *d = g_get_system_data_dirs(); *d; d++) dirs.push_back(*d);
    for (auto &d : dirs) {
        Str folder = path_join(d, "thumbnailers");
        for (auto &n : list_dir(folder)) {
            if (n[0] == '.' || !n.ends_with(".thumbnailer")) continue;
            GKeyFile *k = g_key_file_new();
            const char *g = "Thumbnailer Entry";
            char *cmd = nullptr, *tried = nullptr, **kinds = nullptr;
            if (g_key_file_load_from_file(k, path_join(folder, n).c_str(), G_KEY_FILE_NONE, nullptr) && (cmd = g_key_file_get_string(k, g, "Exec", nullptr))) {
                bool named = g_key_file_has_key(k, g, "TryExec", nullptr);
                if (named) tried = g_key_file_get_string(k, g, "TryExec", nullptr);
                auto argv = shell_split(cmd);
                Str program = named ? (tried ? tried : "") : argv && !argv->empty() ? (*argv)[0] : "";
                if (!program.empty() && !which(program).empty()) kinds = g_key_file_get_string_list(k, g, "MimeType", nullptr, nullptr);
                for (char **m = kinds; m && *m; m++) external.emplace(*m, cmd);
            }
            g_strfreev(kinds); g_free(tried); g_free(cmd); g_key_file_free(k);
        }
    }
}

bool can_thumbnail(const Thing *item)
{
    if (item->path.empty() || item->is_dir || item->ctype.empty() || item->size <= 0 || item->broken) return false;
    if (!readable) {
        readable = new std::set<Str>;
        GSList *all = gdk_pixbuf_get_formats();
        for (GSList *f = all; f; f = f->next) { char **m = gdk_pixbuf_format_get_mime_types((GdkPixbufFormat *)f->data); for (char **x = m; x && *x; x++) readable->insert(*x); g_strfreev(m); }
        g_slist_free(all);
        load_programs();
    }
    if (readable->contains(item->ctype)) return item->size < LIMIT;
    return external.contains(item->ctype) || item->ctype == "application/pdf";
}

/* The size and time of a file as they are now, to tell whether it changed while we read it. */
static std::tuple<int64_t, int64_t, int64_t> state_of(const Str &path)
{
    struct stat s{};
    if (stat(path.c_str(), &s)) return { -1, -1, -1 };
    return { s.st_size, s.st_mtim.tv_sec, s.st_mtim.tv_nsec };
}

/* A thumbnail already on disk, if it is of the file as it is.  Versions of Cheetah up to 1.5.1 wrote no size and could keep
 * a picture of half a download, so theirs are made again; other programs may leave the size out. */
static Ref<GdkPixbuf> valid_one(const Str &file, int64_t mtime, int64_t size)
{
    auto pb = own(gdk_pixbuf_new_from_file(file.c_str(), nullptr));
    const char *t = pb ? gdk_pixbuf_get_option(pb, "tEXt::Thumb::MTime") : nullptr;
    if (!t || std::to_string(mtime) != t) return nullptr;
    if (const char *n = gdk_pixbuf_get_option(pb, "tEXt::Thumb::Size")) return std::to_string(size) == n ? pb : nullptr;
    const char *by = gdk_pixbuf_get_option(pb, "tEXt::Software");
    return by && Str(by).starts_with("Cheetah ") ? nullptr : pb;
}

static Ref<GdkPixbuf> by_program(const Str &uri, const Str &path, const Str &ctype)
{
    Str d = temp_dir("cheetah-thumb"), out = path_join(d, "t.png");
    Strs argv;
    if (auto cmd = external.find(ctype); cmd != external.end()) {
        auto words = shell_split(cmd->second);
        for (auto &a : words ? *words : Strs()) argv.push_back(a == "%i" ? path : a == "%u" ? uri : a == "%o" ? out : a == "%s" ? "256" : a == "%%" ? "%" : swap_all(a, "%s", "256"));
    } else argv = { "pdftoppm", "-png", "-singlefile", "-scale-to", "256", path, out.substr(0, out.size() - 4) };
    Ran r = run_silent(argv, 25);
    Ref<GdkPixbuf> pb;
    if (r.started && !r.late && exists(out)) pb = own(gdk_pixbuf_new_from_file_at_size(out.c_str(), 256, 256, nullptr));
    remove_tree(d);
    return pb;
}

static Ref<GdkPixbuf> make(const Str &uri, const Str &path, int64_t mtime, const Str &ctype)
{
    auto before = state_of(path);
    int64_t size = std::get<0>(before);
    for (auto *kind : { "large", "x-large" }) {
        Str c = cached(uri, kind);
        if (exists(c)) if (auto pb = valid_one(c, mtime, size)) return pb;
    }
    if (path.starts_with(thumbs())) return own(gdk_pixbuf_new_from_file(path.c_str(), nullptr));
    Ref<GdkPixbuf> pb;
    if (readable->contains(ctype)) {
        int w = 0, h = 0;
        gdk_pixbuf_get_file_info(path.c_str(), &w, &h);
        if ((double)w * h > 120e6) return nullptr;                      // too big to decode for a preview
        pb = own(MAX(w, h) > 256 ? gdk_pixbuf_new_from_file_at_size(path.c_str(), 256, 256, nullptr) : gdk_pixbuf_new_from_file(path.c_str(), nullptr));
        if (pb) pb = own(gdk_pixbuf_apply_embedded_orientation(pb));
    } else pb = by_program(uri, path, ctype);
    if (!pb || state_of(path) != before) return pb;                   // still being written: show it, but do not keep it
    Str out = cached(uri), folder = dir_name(out);
    make_dirs(dir_name(folder));
    if (mkdir(folder.c_str(), 0700) && !is_dir(folder)) return nullptr;
    Str tmp = fmt("%s.%d-%d", out, (int)getpid(), (int64_t)(intptr_t)g_thread_self()), when = std::to_string(mtime), bytes = std::to_string(size);
    const char *keys[] = { "tEXt::Thumb::URI", "tEXt::Thumb::MTime", "tEXt::Thumb::Size", "tEXt::Software", nullptr }, *values[] = { uri.c_str(), when.c_str(), bytes.c_str(), "Cheetah " VERSION_TEXT, nullptr };
    if (!gdk_pixbuf_savev(pb, tmp.c_str(), "png", (char **)keys, (char **)values, nullptr) || chmod(tmp.c_str(), 0600) || rename(tmp.c_str(), out.c_str())) return nullptr;
    return pb;
}

struct Job { Key key; Str path, ctype; };

static void made(const Key &key, Ref<GdkPixbuf> pb)
{
    auto all = std::move(busy[key]);
    busy.erase(key);
    if (!pb) failed.insert(key);
    for (auto &[it, fn] : all) { it->cache->looked = true; it->cache->thumb = pb; it->cache->surf = Surface(); fn(); }
}

static void work(gpointer data, gpointer)
{
    auto *j = (Job *)data;
    Ref<GdkPixbuf> pb;
    try { pb = make(std::get<0>(j->key), j->path, std::get<1>(j->key), j->ctype); } catch (const Trouble &) {}
    idle([key = j->key, pb] { made(key, pb); });
    delete j;
}

static GThreadPool *pool()
{
    static GThreadPool *p = [] {
        GThreadPool *x = g_thread_pool_new(work, nullptr, 3, false, nullptr);
        atexit([] { g_thread_pool_free(pool(), false, true); });        // what has been asked for is still made when the program ends
        return x;
    }();
    return p;
}

Ref<GdkPixbuf> thumbnail(Thing *item, int, std::function<void()> ready)
{
    auto &c = *item->cache;
    if (c.looked) return c.thumb;
    if (!can_thumbnail(item)) { c.looked = true; c.thumb = nullptr; return nullptr; }
    Key key{ item->uri, item->mtime, item->size };
    if (failed.contains(key)) return nullptr;
    bool first = !busy.contains(key);
    busy[key].emplace_back(item, std::move(ready));
    if (first) g_thread_pool_push(pool(), new Job{ key, item->path, item->ctype }, nullptr);
    return nullptr;
}

/* ---- the picture for an item ---- */
static Surface canvas(int size, int scale)
{
    Surface s(cairo_image_surface_create(CAIRO_FORMAT_ARGB32, size * scale, size * scale));
    cairo_surface_set_device_scale(s, scale, scale);
    return s;
}

static Surface framed(GdkPixbuf *pb, int size, int scale, const Str &ctype)
{
    double w = gdk_pixbuf_get_width(pb), h = gdk_pixbuf_get_height(pb), k = std::min({ (size - 4) / w, (size - 4) / h, 1. }), dw = std::max(1., w * k), dh = std::max(1., h * k);
    Surface s = canvas(size, scale);
    Paint cr(s);
    double x = std::nearbyint((size - dw) / 2), y = std::nearbyint((size - dh) / 2);
    if (!ctype.starts_with("image/svg") && std::min(dw, dh) > 12) {
        cairo_set_source_rgba(cr, 0, 0, 0, .28); cairo_rectangle(cr, x - 1, y, dw + 2, dh + 2); cairo_fill(cr);
        cairo_set_source_rgb(cr, 1, 1, 1); cairo_rectangle(cr, x - 1, y - 1, dw + 2, dh + 2); cairo_fill(cr);
        cairo_set_source_rgba(cr, 0, 0, 0, .35); cairo_set_line_width(cr, 1); cairo_rectangle(cr, x - 1.5, y - 1.5, dw + 3, dh + 3); cairo_stroke(cr);
    }
    cairo_translate(cr, x, y); cairo_scale(cr, dw / w, dh / h);
    gdk_cairo_set_source_pixbuf(cr, pb, 0, 0);
    cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_GOOD);
    cairo_paint(cr);
    return s;
}

static Surface marked(const Surface &src, const Str &mark, int size, int scale)
{
    Surface s = canvas(size, scale);
    Paint cr(s);
    auto [w, h] = surface_size(src);
    cairo_set_source_surface(cr, src, (size - w) / 2, (size - h) / 2); cairo_paint(cr);
    double b = std::max(9., size * .3);
    cairo_translate(cr, 1, size - b - 1); cairo_scale(cr, b / 12, b / 12);
    if (mark == "alias") {                                              // the small curved arrow
        cairo_move_to(cr, 1.5, 11); cairo_curve_to(cr, 1, 6, 4, 3.4, 7, 3.6); cairo_line_to(cr, 7, .8); cairo_line_to(cr, 11.6, 5.2); cairo_line_to(cr, 7, 9.4); cairo_line_to(cr, 7, 6.6); cairo_curve_to(cr, 4.6, 6.4, 3, 8, 1.5, 11); cairo_close_path(cr);
        cairo_set_source_rgb(cr, 1, 1, 1); cairo_set_line_width(cr, 2.4); cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND); cairo_stroke_preserve(cr);
        cairo_set_source_rgb(cr, .1, .1, .12); cairo_fill(cr);
    } else {                                                            // a padlock
        cairo_set_line_width(cr, 1.5); cairo_arc(cr, 6, 5, 2.6, 3.14, 0); cairo_set_source_rgb(cr, .35, .35, .4); cairo_stroke(cr);
        cairo_rectangle(cr, 2, 5, 8, 6.4); cairo_set_source_rgb(cr, .93, .72, .2); cairo_fill_preserve(cr); cairo_set_source_rgb(cr, .45, .32, .05); cairo_set_line_width(cr, .8); cairo_stroke(cr);
    }
    return s;
}

Surface item_surface(Thing *item, int size, int scale, std::function<void()> ready, bool thumbs)
{
    auto cache = item->cache;
    std::array<int, 3> key{ size, scale, thumbs };
    if (cache->surf && cache->surf_key == key) return cache->surf;
    auto pb = thumbs && size >= 32 ? thumbnail(item, size, std::move(ready)) : nullptr;
    Surface s = pb ? framed(pb, size, scale, item->ctype) : icon_surface(item->icon, size, scale);
    Str mark = item->emblem();
    if (!mark.empty()) s = marked(s, mark, size, scale);
    cache->surf = s; cache->surf_key = key;
    return s;
}
}
