#include "disc.h"

#include <clocale>
#include <dlfcn.h>
#include <gst/tag/tag.h>

using media::SECOND;

namespace disc {
const char *const DVD = "dvd", *const BLURAY = "bd";

Str kind_of(const Str &folder)
{
    bool bd = false, dvd = false;
    for (auto &n : list_dir(folder)) { Str u = lower(n); bd |= u == "bdmv"; dvd |= u == "video_ts"; }
    return bd ? BLURAY : dvd ? DVD : "";
}

bool is_image(const Str &path) { return lower(path).ends_with(".iso") && g_file_test(path.c_str(), G_FILE_TEST_IS_REGULAR); }

/* An image says what it is in its directory, near the start of the file. */
Str image_kind(const Str &path)
{
    FILE *f = fopen(path.c_str(), "rb");
    if (!f) return DVD;
    Str head(4 << 20, '\0');
    head.resize(fread(head.data(), 1, head.size(), f));
    fclose(f);
    return head.find("BDMV") != Str::npos || head.find(Str("\0B\0D\0M\0V", 8)) != Str::npos ? BLURAY : DVD;
}

Str address(const Str &kind, const Str &where, int title)
{
    Str q = take(g_uri_escape_string(where.c_str(), "/", false));      // as urllib.parse.quote
    return kind + "://" + q + (title < 0 ? "" : "?title=" + std::to_string(title));
}

Parts parts(const Str &uri)
{
    auto a = partition(uri, "://");
    auto b = partition(a.b, "?");
    Parts p{ a.a, b.a };
    if (char *s = g_uri_unescape_string(b.a.c_str(), nullptr)) p.where = take(s);
    Str t = partition(b.b, "title=").b;
    if (!t.empty() && t.find_first_not_of("0123456789") == Str::npos) p.title = (int)g_ascii_strtoll(t.c_str(), nullptr, 10);
    return p;
}

bool is_disc(const Str &uri) { return uri.starts_with("dvd://") || uri.starts_with("bd://"); }

Vec<std::pair<Str, Str>> found()
{
    Vec<std::pair<Str, Str>> out;
    GVolumeMonitor *m = g_volume_monitor_get();
    GList *mounts = g_volume_monitor_get_mounts(m);
    for (GList *l = mounts; l; l = l->next) {
        auto *mount = G_MOUNT(l->data);
        GFile *root = g_mount_get_root(mount);
        char *p = g_file_get_path(root);
        g_object_unref(root);
        if (!p) continue;
        Str path = take(p), kind = kind_of(path);
        if (kind.empty()) continue;
        Str device;
        if (GVolume *v = g_mount_get_volume(mount)) {
            if (char *d = g_volume_get_identifier(v, "unix-device")) device = take(d);
            g_object_unref(v);
        }
        out.emplace_back(take(g_mount_get_name(mount)), address(kind, device.empty() ? path : device));     // the drive itself, which is what decryption wants
    }
    g_list_free_full(mounts, g_object_unref);
    g_object_unref(m);
    return out;
}

/* mpv says "title: 2 (00:01:10.000)"; the menu says "Title 2 (1:10)". */
Str title_name(int i, const Str &said)
{
    Str name = fmt("Title %d", i + 1);
    size_t open = said.find('(');
    int h, m, s;
    if (open != Str::npos && sscanf(said.c_str() + open, "(%d:%d:%d", &h, &m, &s) == 3) name += " (" + media::clock((double)(h * 3600 + m * 60 + s) * SECOND) + ")";
    return name;
}

/* ---- libmpv, as far as it is used here: what client.h and render.h say ---- */
namespace {
struct Event { int event_id, error; uint64_t userdata; void *data; };
struct End { int reason, error; };
struct Param { int type; void *data; };
struct Library {
    void *(*create)();
    int (*initialize)(void *);
    void (*destroy)(void *);
    int (*set_option)(void *, const char *, const char *);
    int (*set_property)(void *, const char *, const char *);
    char *(*get_property)(void *, const char *);
    void (*free_)(void *);
    int (*command)(void *, const char **);
    Event *(*wait_event)(void *, double);
    int (*render_create)(void **, void *, Param *);
    void (*render_free)(void *);
    void (*render_callback)(void *, void (*)(void *), void *);
    uint64_t (*render_update)(void *);
    int (*render)(void *, Param *);
};

const Library *library()                                    // libmpv, or nothing
{
    static Library l;
    static bool loaded = false;
    if (loaded) return &l;
    void *h = dlopen("libmpv.so.2", RTLD_NOW | RTLD_LOCAL);
    if (!h) h = dlopen("libmpv.so.1", RTLD_NOW | RTLD_LOCAL);
    if (!h) return nullptr;
    bool all = true;
    auto one = [&](auto &f, const char *name) { f = reinterpret_cast<std::remove_reference_t<decltype(f)>>(dlsym(h, name)); all &= f != nullptr; };
    one(l.create, "mpv_create"); one(l.initialize, "mpv_initialize"); one(l.destroy, "mpv_terminate_destroy"); one(l.set_option, "mpv_set_option_string");
    one(l.set_property, "mpv_set_property_string"); one(l.get_property, "mpv_get_property_string"); one(l.free_, "mpv_free"); one(l.command, "mpv_command");
    one(l.wait_event, "mpv_wait_event"); one(l.render_create, "mpv_render_context_create"); one(l.render_free, "mpv_render_context_free");
    one(l.render_callback, "mpv_render_context_set_update_callback"); one(l.render_update, "mpv_render_context_update"); one(l.render, "mpv_render_context_render");
    loaded = all;
    return all ? &l : nullptr;
}

Str language(const Str &code)
{
    if (code.empty()) return "";
    const char *n = gst_tag_get_language_name(code.c_str());
    return n ? n : code;
}
}

/* One for each mpv: its thread may only ask the main loop to look.  It holds a reference to itself while asked. */
struct DiscEngine::Woken : Obj {
    DiscEngine *engine;
    std::atomic<bool> pending{ false };
    explicit Woken(DiscEngine *e) : engine(e) {}
    static void wake(void *data)
    {
        auto *w = (Woken *)data;
        if (w->pending.exchange(true)) return;
        g_idle_add_full(G_PRIORITY_HIGH_IDLE, [](gpointer d) -> gboolean {
            auto *w = (Woken *)d;
            w->pending = false;
            if (w->engine) w->engine->draw_frame(false);
            w->drop();
            return G_SOURCE_REMOVE;
        }, (w->hold(), w), nullptr);
    }
};

Str DiscEngine::get(const Str &name, const char *otherwise)
{
    if (!mpv) return otherwise;
    char *p = library()->get_property(mpv, name.c_str());
    if (!p) return otherwise;
    Str v = valid(p);
    library()->free_(p);
    return v;
}

double DiscEngine::number(const Str &name, double otherwise) { auto v = to_real(get(name)); return v ? *v : otherwise; }
void DiscEngine::put(const char *name, const Str &value) { if (mpv) library()->set_property(mpv, name, value.c_str()); }

void DiscEngine::command(const Strs &words)
{
    if (!mpv) return;
    Vec<const char *> a;
    for (auto &w : words) a.push_back(w.c_str());
    a.push_back(nullptr);
    library()->command(mpv, a.data());
}

void DiscEngine::load(const Str &u, const Str &, const Vec<media::Part> &)
{
    halt_disc(); uri = u; want = "playing"; picture = Surface();
    length = 0; video = false; shape.reset(); fps = 0; tags.clear(); voices.clear(); texts.clear();
    Parts p = disc::parts(u);
    auto *l = library();
    if (!l) return fail("DVD and Blu-ray discs need the package libmpv2.");
    setlocale(LC_NUMERIC, "C");                             // libmpv refuses to start otherwise
    mpv = l->create();
    if (!mpv) return fail("mpv could not be started.");
    Vec<std::pair<Str, Str>> options = { { "vo", "libmpv" }, { "config", "no" }, { "terminal", "no" }, { "input-default-bindings", "no" }, { "keep-open", "yes" }, { "audio-client-name", "Player" },
        { "volume-max", "100" }, { "volume", fmt("%d", (int)std::nearbyint(loudness * 100)) }, { "mute", muted ? "yes" : "no" }, { "speed", fmt("%g", speed) },
        { "sid", reading ? "auto" : "no" }, { "hwdec", "auto-copy-safe" }, { p.kind == DVD ? "dvd-device" : "bluray-device", p.where } };
    if (env("CHEETAH_AUDIO_SINK") == "fakesink") options.emplace_back("ao", "null");
    for (auto &[k, v] : options) l->set_option(mpv, k.c_str(), v.c_str());
    if (l->initialize(mpv) < 0) return fail("mpv could not be started.");
    char api[] = "sw";
    Param params[] = { { 1, api }, { 0, nullptr } };        // MPV_RENDER_PARAM_API_TYPE
    if (l->render_create(&render, mpv, params) < 0) { render = nullptr; return fail("mpv cannot draw the picture."); }
    woken = new Woken(this); woken->hold();
    l->render_callback(render, Woken::wake, woken);
    command({ "loadfile", p.kind == DVD ? "dvd://" + (p.title < 0 ? Str() : std::to_string(p.title)) : "bd://" + (p.title < 0 ? Str("longest") : std::to_string(p.title)) });
    timer = after(200, [this] { return poll(); });
    tell("state");
}

void DiscEngine::fail(const Str &text)
{
    halt_disc();
    idle_([me = Keep<DiscEngine>(this), text] { me->tell("error", { text }); return false; });
}

Str DiscEngine::why()
{
    Parts p = disc::parts(uri);
    if (!exists(p.where)) return "The disc is no longer there.";
    if (p.kind == BLURAY) return "This disc could not be played. A protected Blu-ray needs its keys in ~/.config/aacs/KEYDB.cfg, and many newer discs cannot be played at all.";
    return "This disc could not be played. A protected DVD needs libdvdcss2, which Debian builds with the package libdvd-pkg.";
}

void DiscEngine::draw_frame(bool again)
{
    auto *l = library();
    if (!render || !((l->render_update(render) & 1) || again) || !shape) return;
    auto size = room ? media::fit_in(*shape, *room) : *shape;
    int w = size.first, h = size.second;
    if (w > shape->first) { w = shape->first; h = shape->second; }      // enlarging is left to the display
    cairo_surface_t *p = picture;
    if (!p || cairo_image_surface_get_width(p) != w || cairo_image_surface_get_height(p) != h) picture = Surface(cairo_image_surface_create(CAIRO_FORMAT_RGB24, w, h));
    p = picture;
    cairo_surface_flush(p);
    int wh[] = { w, h };
    size_t stride = cairo_image_surface_get_stride(p);
    char format[] = "bgr0";
    Param params[] = { { 17, wh }, { 18, format }, { 19, &stride }, { 20, cairo_image_surface_get_data(p) }, { 0, nullptr } };     // size, format, stride, pointer
    l->render(render, params);
    cairo_surface_mark_dirty(p);
    tell("frame");
}

bool DiscEngine::poll()
{
    if (!mpv) { timer = 0; return false; }
    Keep<DiscEngine> me(this);
    for (;;) {
        Event *e = library()->wait_event(mpv, 0);
        if (e->event_id == 0) break;
        if (e->event_id == 7 && ((End *)e->data)->reason == 4) { Str w = why(); timer = 0; halt_disc(); tell("error", { w }); return false; }   // the end of the file, by an error
    }
    int64_t n = (int64_t)(number("duration") * SECOND);
    int w = (int)number("video-params/dw"), h = (int)number("video-params/dh");
    bool fresh = w && h && (!shape || *shape != media::Size{ w, h });
    if (fresh) { shape = media::Size{ w, h }; video = true; fps = number("container-fps"); }
    Tracks v, t;
    for (int i = 0, count = (int)number("track-list/count"); i < count; i++) {
        Str kind = get(fmt("track-list/%d/type", i));
        if (kind != "audio" && kind != "sub") continue;
        Str name = get(fmt("track-list/%d/title", i));
        if (name.empty()) name = language(get(fmt("track-list/%d/lang", i)));
        auto &out = kind == "audio" ? v : t;
        out.emplace_back(get(fmt("track-list/%d/id", i)), name.empty() ? fmt("Track %d", (int)out.size() + 1) : name);
    }
    if (v != voices || t != texts) { voices = v; texts = t; tell("tracks"); }
    if (mpv && n && (n != length || fresh)) {
        length = n; tell("measured");
        if (resume) { int64_t ns = *resume; resume.reset(); seek((double)ns); }
    }
    if (mpv && fresh) { tell("shape"); draw_frame(true); }
    if (mpv && get("eof-reached") == "yes" && want == "playing") tell("ended");
    if (!mpv) { return false; }                             // what was told has stopped the disc
    return true;
}

void DiscEngine::halt_disc()
{
    if (timer) { guint t = timer; timer = 0; ::stop(t); }
    if (woken) woken->engine = nullptr;
    if (render) { void *r = render; render = nullptr; library()->render_free(r); }
    if (mpv) { void *m = mpv; mpv = nullptr; library()->destroy(m); }
    if (woken) { woken->drop(); woken = nullptr; }
    want = "stopped";
}

void DiscEngine::play()
{
    if (mpv && get("eof-reached") == "yes") seek(0);
    want = "playing"; put("pause", "no");
}

void DiscEngine::pause() { want = "paused"; put("pause", "yes"); }
int64_t DiscEngine::position() { return (int64_t)(number("time-pos") * SECOND); }

int64_t DiscEngine::seek(double to, bool exact)
{
    int64_t ns = (int64_t)std::max(0., std::min(to, length ? (double)length : to));
    if (mpv && !length) resume = ns;                        // asked for before the disc is read
    else if (want != "stopped") command({ "seek", fmt("%.3f", (double)ns / SECOND), exact ? "absolute+exact" : "absolute+keyframes" });
    return ns;
}

int64_t DiscEngine::scrub(double ns) { put("pause", "yes"); return seek(ns, false); }

int64_t DiscEngine::end_scrub(double to)
{
    int64_t ns = seek(to);
    if (want == "playing") put("pause", "no");
    return ns;
}

void DiscEngine::frame(int by) { want = "paused"; command({ by > 0 ? "frame-step" : "frame-back-step" }); }
void DiscEngine::set_speed(double v) { speed = v; put("speed", fmt("%g", v)); }
void DiscEngine::set_volume(double v) { loudness = v; put("volume", fmt("%d", (int)std::nearbyint(v * 100))); }
void DiscEngine::set_mute(bool on) { muted = on; put("mute", on ? "yes" : "no"); }

void DiscEngine::show_in(int w, int h)
{
    std::pair<double, double> r{ w, h };
    if (room != r && w > 1 && h > 1) { room = r; draw_frame(true); }
}

Strs DiscEngine::tracks(View kind) { Strs out; for (auto &[n, name] : kind == "audio" ? voices : texts) out.push_back(name); return out; }

int DiscEngine::track(View kind)
{
    auto &have = kind == "audio" ? voices : texts;
    Str on = get(kind == "audio" ? "aid" : "sid");
    for (size_t i = 0; i < have.size(); i++) if (have[i].first == on) return (int)i;
    return -1;
}

void DiscEngine::pick_track(View kind, int n)
{
    auto &have = kind == "audio" ? voices : texts;
    if (kind == "text") reading = n >= 0;
    put(kind == "audio" ? "aid" : "sid", n >= 0 && n < (int)have.size() ? have[n].first : "no");
    tell("frame");
}

void DiscEngine::open_subtitles(const Str &path) { command({ "sub-add", path }); }

bool DiscEngine::go_chapter(int by)
{
    int to = (int)number("chapter", -1) + by;
    if (to < 0 || to >= (int)number("chapter-list/count")) return false;
    put("chapter", std::to_string(to));
    return true;
}

Strs DiscEngine::titles()                                   // mpv calls them editions; the first is number 0
{
    Strs out;
    for (int i = 0, n = (int)number("edition-list/count"); i < n; i++) out.push_back(title_name(i, get(fmt("edition-list/%d/title", i))));
    return out;
}
}
