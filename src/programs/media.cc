/* The engine of Player: see media.h. */
#include "media.h"

#include <cmath>
#include <cstring>
#include <dirent.h>
#include <gst/pbutils/pbutils.h>
#include <gst/tag/tag.h>
#include <libsoup/soup.h>
#include <random>

namespace media {
const Strs AUDIO{ ".mp3", ".ogg", ".oga", ".opus", ".flac", ".wav", ".m4a", ".aac", ".wma", ".aif", ".aiff", ".ape", ".mpc", ".wv", ".mid", ".mka", ".ac3" };
const Strs VIDEO{ ".mp4", ".m4v", ".mkv", ".webm", ".avi", ".mov", ".mpg", ".mpeg", ".ogv", ".wmv", ".flv", ".3gp", ".ts", ".m2ts", ".vob" };
const Strs LISTS{ ".m3u", ".m3u8", ".pls" };
const Strs SUBTITLES{ ".srt", ".ass", ".ssa", ".vtt", ".sub" };
constexpr guint F_COLOR = 0x400;                            // GstPlayFlags is in no header
constexpr guint64 RING = 48 << 20;                          // bytes kept of a file on the web, so that the reader can move about in it

bool ends_with(View name, const Strs &endings) { for (auto &e : endings) if (name.ends_with(e)) return true; return false; }
bool on_web(View uri) { return uri.starts_with("http:") || uri.starts_with("https:"); }

bool in_pieces(const Str &uri)
{
    auto m = own(soup_message_new("GET", uri.c_str()));
    if (!m) return false;
    soup_message_set_force_http1(m, true);
    auto *h = soup_message_get_request_headers(m);
    soup_message_headers_replace(h, "Range", "bytes=0-0"); soup_message_headers_replace(h, "User-Agent", "Cheetah Player");
    soup_message_headers_replace(h, "Accept-Encoding", "identity"); soup_message_headers_replace(h, "Connection", "close");
    auto s = own((SoupSession *)g_object_new(SOUP_TYPE_SESSION, "timeout", 6, nullptr));
    soup_session_remove_feature_by_type(s, SOUP_TYPE_CONTENT_DECODER);
    auto enough = own(g_cancellable_new());
    auto body = own(soup_session_send(s, m, enough, nullptr));          // GStreamer will say what is wrong, if anything is
    bool ok = false;
    if (body && soup_message_get_status(m) == 206) {
        const char *r = soup_message_headers_get_one(soup_message_get_response_headers(m), "Content-Range");
        ok = r && all_digits(strip(rpartition(r, "/").b));
    }
    g_cancellable_cancel(enough); soup_session_abort(s);                // nobody reads the rest, of which a radio station has no end
    return ok;
}

Str clock(double ns)
{
    int64_t s = std::max<int64_t>(0, (int64_t)((ns - std::fmod(ns, (double)SECOND)) / SECOND)), h = s / 3600;
    s %= 3600;
    return h ? fmt("%d:%02d:%02d", h, s / 60, s % 60) : fmt("%d:%02d", s / 60, s % 60);
}

static void walk(const Str &p, Strs &out)
{
    DIR *d = opendir(p.c_str());
    if (!d) return;
    Strs dirs, files;
    while (auto *e = readdir(d)) {
        Str n = e->d_name;
        if (n == "." || n == "..") continue;
        (is_dir(path_join(p, n)) ? dirs : files).push_back(n);
    }
    closedir(d);
    auto order = [](Strs &v) { std::stable_sort(v.begin(), v.end(), [](auto &a, auto &b) { return natural_compare(a, b) < 0; }); };
    order(dirs); order(files);
    for (auto &f : files) if (Str l = lower(f); ends_with(l, AUDIO) || ends_with(l, VIDEO)) out.push_back(path_join(p, f));
    for (auto &x : dirs) if (Str q = path_join(p, x); !is_link(q)) walk(q, out);
}

Strs expand(const Strs &paths)
{
    Strs out;
    for (auto &p : paths) {
        if (has(p, "://")) out.push_back(p);
        else if (is_dir(p)) walk(p, out);
        else if (ends_with(lower(p), LISTS)) { for (auto &x : read_list(p)) out.push_back(x); }
        else if (exists(p)) out.push_back(p);
    }
    return out;
}

Strs read_list(const Str &path)
{
    Strs out;
    Str text;
    try { text = read_file(path); } catch (const Trouble &) { return out; }
    if (text.starts_with("\xef\xbb\xbf")) text.erase(0, 3);
    bool pls = lower(path).ends_with(".pls");
    for (auto &line : split(swap_all(swap_all(valid(text), "\r\n", "\n"), "\r", "\n"), "\n")) {
        Str l = strip(line);
        if (pls) {
            if (!lower(l).starts_with("file")) continue;
            l = strip(partition(l, "=").b);
        }
        if (l.empty() || l[0] == '#') continue;
        if (has(l, "://")) out.push_back(l);
        else if (l = path_join(dir_name(path), l); exists(l)) out.push_back(l);
    }
    return out;
}

Str subtitles_for(const Str &path)
{
    Str folder = dir_name(path), stem = split_ext(base_name(path)).first + ".";
    if (folder.empty()) folder = ".";
    Strs names = list_dir(folder);
    std::sort(names.begin(), names.end(), [](auto &a, auto &b) { auto x = length(a), y = length(b); return x != y ? x < y : a < b; });
    for (auto &n : names) if (n.starts_with(stem) && ends_with(lower(n), SUBTITLES)) return path_join(folder, n);
    return "";
}

/* Nanoseconds in "1:02:03,450", "02:03.450" or the like. */
static std::optional<int64_t> moment(View t)
{
    double n = 0;
    for (auto &part : split(swap_all(strip(t), ",", "."), ":")) { auto v = to_real(part); if (!v) return {}; n = n * 60 + *v; }
    n *= SECOND;
    if (!std::isfinite(n) || std::fabs(n) > 9e18) return {};
    return (int64_t)n;
}

/* The text of a subtitle as Pango markup. Slanted and bold words stay so; other marks go. */
static Str styled(Str t)
{
    static const Re braces("\\{[^}]*\\}"), marks("(</?[A-Za-z][^<>]*>)"), ours("<(/?)([ibu])>", "i");
    t = swap_all(swap_all(swap_all(braces.sub(t, ""), "\\N", "\n"), "\\n", "\n"), "\\h", " ");
    for (auto &[a, b] : { std::pair{ "&lt;", "<" }, { "&gt;", ">" }, { "&nbsp;", " " }, { "&amp;", "&" } }) t = swap_all(t, a, b);
    Str out;
    Strs now;
    for (auto &bit : marks.split(t)) {
        if (Match m = ours.full(bit)) {
            Str k = lower(m[2]);
            if (m[1].empty() && !has(now, k)) { now.push_back(k); out += "<" + k + ">"; }
            else if (!m[1].empty() && has(now, k)) while (!now.empty()) {           // marks may cross in the file, but not here
                Str j = now.back(); now.pop_back(); out += "</" + j + ">";
                if (j == k) now.clear();
            }
        } else if (!marks.full(bit)) out += markup(bit);
    }
    out = rstrip(out);
    for (size_t i = now.size(); i--;) out += "</" + now[i] + ">";
    return out;
}

Vec<Line> read_subtitles(const Str &path, double fps)
{
    Str raw = read_file(path), text;
    if (raw.size() > 20 << 20) raw.resize(20 << 20);
    if (raw.starts_with("\xff\xfe") || raw.starts_with("\xfe\xff")) text = decode(raw, "UTF-16");
    else {
        bool ok = false;
        if (valid(raw) == raw) { text = raw.starts_with("\xef\xbb\xbf") ? raw.substr(3) : raw; ok = true; }
        if (!ok) text = decode(raw, "CP1252", &ok);
        if (!ok) text = decode(raw, "ISO-8859-1");
    }
    text = swap_all(swap_all(text, "\r\n", "\n"), "\r", "\n");
    Vec<Line> out;
    auto add = [&](std::optional<int64_t> a, std::optional<int64_t> b, const Str &t) { if (a && b) out.push_back({ *a, *b, styled(t) }); };
    static const Re dvd("\\s*\\{\\d+\\}\\{\\d+\\}"), dvd_line("^\\{(\\d+)\\}\\{(\\d+)\\}(.*)$", "m"), number("[\\d.]+");
    static const Re gap("\\n[ \\t]*\\n"), when("\\s*((?:\\d+:)?\\d+:\\d+[.,]\\d+)\\s*-->\\s*((?:\\d+:)?\\d+:\\d+[.,]\\d+)");
    if (has(text, "[Events]")) {                                        // SubStation Alpha
        Strs order;
        for (auto &l : split(partition(text, "[Events]").b, "\n")) {
            auto [kind, colon, rest] = partition(l, ":");
            if (kind == "Format") { order.clear(); for (auto &x : split(rest, ",")) order.push_back(strip(x)); }
            else if (kind == "Dialogue" && has(order, "Start") && has(order, "End") && has(order, "Text")) {
                Strs v = split(rest, ",", (int)order.size() - 1);
                std::map<Str, Str> d;
                for (size_t i = 0; i < v.size() && i < order.size(); i++) d[order[i]] = v[i];
                if (d.count("Start") && d.count("End")) add(moment(d["Start"]), moment(d["End"]), d["Text"]);
            }
        }
    } else if (dvd.match(text)) {                                       // MicroDVD, which counts pictures
        for (auto &m : dvd_line.all(text)) {
            Str a = m[1], b = m[2], t = m[3];
            if (a == b && b == "1" && number.full(strip(t))) { auto v = to_real(t); if (!v) throw Trouble(path); fps = *v; continue; }
            double k = SECOND / (fps ? fps : 23.976), x = to_real(a).value_or(0) * k, y = to_real(b).value_or(0) * k;
            if (x < 9e18 && y < 9e18) add((int64_t)x, (int64_t)y, swap_all(t, "|", "\n"));
        }
    } else for (auto &block : gap.split(text)) {                        // SubRip and WebVTT
        Strs rows = split(block, "\n");
        for (size_t i = 0; i < rows.size(); i++) if (Match m = when.match(rows[i])) {
            add(moment(m[1]), moment(m[2]), strip(join("\n", Strs(rows.begin() + i + 1, rows.end())))); break;
        }
    }
    std::erase_if(out, [](auto &l) { return l.markup.empty() || l.end <= l.start; });
    std::sort(out.begin(), out.end());
    if (out.empty()) throw Trouble(path);
    return out;
}

Size fit_in(Size s, std::pair<double, double> box)
{
    double k = std::min(box.first / s.first, box.second / s.second);
    return { std::max(2, (int)std::nearbyint(s.first * k)), std::max(2, (int)std::nearbyint(s.second * k)) };
}

/* ---- the order of play ---- */
Vec<int> Order::shuffled(int n, int first) const
{
    static std::mt19937 dice{ std::random_device{}() };
    Vec<int> s(n);
    for (int i = 0; i < n; i++) s[i] = i;
    std::shuffle(s.begin(), s.end(), dice);
    if (auto i = std::find(s.begin(), s.end(), first); i != s.end()) std::rotate(s.begin(), i, i + 1);
    return s;
}

std::optional<int> Order::step(int now, int n, int by)
{
    if (!n) return {};
    if (shuffle) {
        if ((int)seq.size() != n) seq = shuffled(n, now);
        auto i = std::find(seq.begin(), seq.end(), now);
        int k = (i == seq.end() ? -1 : (int)(i - seq.begin())) + by;
        if (0 <= k && k < n) return seq[k];
        if (repeat != "all") return {};
        seq = shuffled(n);
        return by > 0 ? seq.front() : seq.back();
    }
    int to = now + by;
    if (0 <= to && to < n) return to;
    if (repeat == "all") return (to % n + n) % n;
    return {};
}

std::optional<int> Order::peek(int now, int n)
{
    if (repeat == "one") { if (0 <= now && now < n) return now; return {}; }
    if (shuffle) { auto i = std::find(seq.begin(), seq.end(), now); if ((int)seq.size() != n || i == seq.end() || i - seq.begin() + 1 >= n) return {}; }
    return step(now, n);
}

/* ---- the engine ----
 * GStreamer's threads never touch the engine itself.  They have this, which stays as long as any of them may come back. */
struct Engine::Shared : Obj {
    Engine *e;                                              // for the main loop only; gone when the engine is
    std::mutex lock;                                        // of all below
    GstSample *fresh = nullptr;
    Str uri, next, handed;                                  // next: what may follow the present song without a gap
    Vec<Part> parts;
    ~Shared() override { if (fresh) gst_sample_unref(fresh); }
    void drop_fresh() { std::lock_guard l(lock); if (fresh) gst_sample_unref(fresh); fresh = nullptr; }
};

static GstElement *make(const char *n) { return gst_element_factory_make(n, nullptr); }
static GstCaps *format(std::optional<Size> size = {})
{
    return gst_caps_from_string(("video/x-raw,format=BGRx,pixel-aspect-ratio=1/1" + (size ? fmt(",width=%d,height=%d", size->first, size->second) : Str())).c_str());
}
static void set_format(GstElement *caps, std::optional<Size> size = {}) { GstCaps *c = format(size); g_object_set(caps, "caps", c, nullptr); gst_caps_unref(c); }
static void chain(GstBin *b, const Vec<GstElement *> &v)
{
    for (auto *e : v) gst_bin_add(b, e);
    for (size_t i = 1; i < v.size(); i++) gst_element_link(v[i - 1], v[i]);
}
static void ghost(GstBin *b, const char *name, GstElement *e) { auto p = own(gst_element_get_static_pad(e, name)); gst_element_add_pad(GST_ELEMENT(b), gst_ghost_pad_new(name, p)); }

/* NVIDIA's decoders take about a second to load, in every program anew, before the first picture can be shown.
 * So the others go first; these are still there for what nothing else can play. The registry knows the ranks
 * without loading the plugin. */
static void prefer_quick_decoders()
{
    GList *all = gst_registry_get_feature_list_by_plugin(gst_registry_get(), "nvcodec");
    for (GList *l = all; l; l = l->next) {
        auto *f = GST_PLUGIN_FEATURE(l->data);
        if (!GST_IS_ELEMENT_FACTORY(f)) continue;
        const char *kind = gst_element_factory_get_metadata(GST_ELEMENT_FACTORY(f), GST_ELEMENT_METADATA_KLASS);
        if (kind && strstr(kind, "Decoder") && gst_plugin_feature_get_rank(f) > GST_RANK_MARGINAL) gst_plugin_feature_set_rank(f, GST_RANK_MARGINAL);
    }
    gst_plugin_feature_list_free(all);
}

Engine::Engine(Tell t) : shared(new Shared), teller(std::move(t))
{
    gst_init(nullptr, nullptr);
    prefer_quick_decoders();
    shared->e = this; gst_video_info_init(&info);
    build();
}

Engine::~Engine()
{
    if (!closed) { teller = nullptr; close(); }
    shared->e = nullptr;
    pipe = nullptr;
    if (caps_now) gst_caps_unref(caps_now);
}

void Engine::tell(const char *what, const News &n) { if (teller) { Tell t = teller; t(what, n); } }

void Engine::publish()
{
    std::lock_guard l(shared->lock);
    shared->uri = uri;
    shared->next = !next.empty() && !video && speed == 1 && !on_web(next) && !on_web(uri) ? next : "";
}
void Engine::coming(const Str &u) { next = u; publish(); }

/* A pipeline for each address: one that is used again keeps streams of the last movie, and trips over them. */
void Engine::build()
{
    if (pipe) { gst_element_set_state(pipe, GST_STATE_NULL); gst_bus_remove_signal_watch(bus); }
    { std::lock_guard l(shared->lock); shared->parts = parts; }
    if (parts.size() == 2) pair(); else single();
    bus = own(gst_element_get_bus(pipe)); gst_bus_add_signal_watch(bus);
    on(bus, "message", [s = shared](GstBus *b, GstMessage *m) { if (s->e && s->e->bus == b) { Keep<Engine> me(s->e); me->message(m); } });
    set_volume(loud); set_mute(mute); watch_levels(levels);
}

/* On a streaming thread: some sites only answer a program that introduces itself as yt-dlp says. */
static void dress(const Vec<Part> &parts, GstElement *source)
{
    if (!GST_IS_URI_HANDLER(source)) return;
    Str at = take(gst_uri_handler_get_uri(GST_URI_HANDLER(source)));
    const Headers *h = nullptr;
    for (auto &p : parts) if (p.uri == at) { h = &p.headers; break; }
    if (!h || h->empty() || !g_object_class_find_property(G_OBJECT_GET_CLASS(source), "extra-headers")) return;
    GstStructure *s = gst_structure_new_empty("extra-headers");
    for (auto &[k, v] : *h) {
        Str l = lower(k);
        if (l == "user-agent") g_object_set(source, "user-agent", v.c_str(), nullptr);
        else if (l != "accept-encoding" && l != "range" && l != "host") gst_structure_set(s, k.c_str(), G_TYPE_STRING, v.c_str(), nullptr);
    }
    g_object_set(source, "extra-headers", s, nullptr); gst_structure_free(s);
}

void Engine::single()
{
    pipe = Ref<GstElement>(make("playbin3"));                           // the older playbin locks up when subtitles change while a movie rests
    if (!pipe) throw Trouble("The package gstreamer1.0-plugins-base is missing.");
    sound = pipe;
    g_object_set(pipe, "video-sink", screen(), "audio-filter", filter(), nullptr);
    guint flags;
    g_object_get(pipe, "flags", &flags, nullptr);
    gst_util_set_object_arg(G_OBJECT(pipe.p), "flags", fmt("0x%x", flags & ~F_COLOR).c_str());      // no extra pass over every frame for colours nobody changes
    if (Str name = env("CHEETAH_AUDIO_SINK"); !name.empty()) if (GstElement *a = make(name.c_str())) g_object_set(a, "sync", true, nullptr), g_object_set(pipe, "audio-sink", a, nullptr);
    on(pipe, "about-to-finish", [s = shared](GstElement *p) {           // on a streaming thread: go straight on with the next song
        Str n;
        { std::lock_guard l(s->lock); n = s->next; if (!n.empty()) s->handed = n; }
        if (!n.empty()) g_object_set(p, "uri", n.c_str(), nullptr);
    });
    on(pipe, "source-setup", [s = shared](GstElement *, GstElement *source) { Vec<Part> v; { std::lock_guard l(s->lock); v = s->parts; } dress(v, source); });
}

/* For a movie whose picture and sound are two files. (playbin3 would take the second one as its subtitles, but then it never ends, or aborts the program.) */
void Engine::pair()
{
    pipe = Ref<GstElement>(gst_pipeline_new(nullptr)); sound = Ref<GstElement>(make("volume"));
    Str name = env("CHEETAH_AUDIO_SINK");
    GstElement *out = make(name.empty() ? "autoaudiosink" : name.c_str());
    if (!name.empty() && out) g_object_set(out, "sync", true, nullptr);
    Vec<GstElement *> heard{ make("queue"), make("audioconvert"), make("audioresample"), filter(), make("audioconvert"), sound, make("audioconvert"), make("audioresample"), out };
    std::erase(heard, nullptr);
    for (int i = 0; i < 2; i++) {
        GstStreamType kind = i ? GST_STREAM_TYPE_AUDIO : GST_STREAM_TYPE_VIDEO;
        Vec<GstElement *> v = i ? heard : Vec<GstElement *>{ make("queue"), make("videoconvert"), screen() };
        GstElement *src = make("uridecodebin3");
        if (!src) throw Trouble("The package gstreamer1.0-plugins-base is missing.");
        g_object_set(src, "uri", parts[i].uri.c_str(), "use-buffering", true, "ring-buffer-max-size", RING, nullptr);
        on(src, "source-setup", [p = parts](GstElement *, GstElement *source) { dress(p, source); });
        on(src, "select-stream", [kind](GstElement *, GstStreamCollection *, GstStream *s) { return (int)((gst_stream_get_stream_type(s) & kind) != 0); });
        gst_bin_add(GST_BIN(pipe.p), src); chain(GST_BIN(pipe.p), v);
        on(src, "pad-added", [to = own(gst_element_get_static_pad(v[0], "sink")), kind = Str(i ? "audio" : "video")](GstElement *, GstPad *pad) {
            if (take(gst_pad_get_name(pad)).starts_with(kind) && !gst_pad_is_linked(to)) gst_pad_link(pad, to);
        });
    }
}

/* ---- the parts ---- */
GstElement *Engine::screen()
{
    GstElement *b = gst_bin_new(nullptr), *turned = make("videoflip"), *size = make("videoconvertscale");
    caps = Ref<GstElement>(make("capsfilter")); sink = Ref<GstElement>(make("appsink"));
    if (!size || !caps || !sink) throw Trouble("The package gstreamer1.0-plugins-base is missing.");
    if (turned) g_object_set(turned, "video-direction", 8, nullptr);   // as the camera was held (GST_VIDEO_ORIENTATION_AUTO)
    g_object_set(size, "n-threads", std::min(4u, std::max(1u, g_get_num_processors())), nullptr);
    set_format(caps);
    g_object_set(sink, "max-buffers", 1, "drop", true, "emit-signals", true, "qos", true, "enable-last-sample", false, nullptr);
    /* On a streaming thread. Only the newest frame counts: a busy main loop skips some instead of falling behind. */
    for (auto *pull : { "pull-sample", "pull-preroll" }) on(sink, !strcmp(pull, "pull-sample") ? "new-sample" : "new-preroll", [s = shared, pull](GstElement *sink) {
        GstSample *x = nullptr;
        g_signal_emit_by_name(sink, pull, &x);
        if (x) {
            bool waits;
            { std::lock_guard l(s->lock); waits = s->fresh; if (waits) gst_sample_unref(s->fresh); s->fresh = x; }
            if (!waits) idle([s] { if (s->e) { Keep<Engine> me(s->e); me->take_frame(); } }, G_PRIORITY_HIGH_IDLE);
        }
        return (int)GST_FLOW_OK;
    });
    Vec<GstElement *> v{ turned, size, caps, sink };
    std::erase(v, nullptr);
    chain(GST_BIN(b), v); ghost(GST_BIN(b), "sink", v[0]);
    auto pad = own(gst_element_get_static_pad(size, "sink"));
    on(pad, "notify::caps", [s = shared](GstPad *p) {                   // on a streaming thread: the movie says how large it is
        GstCaps *c = gst_pad_get_current_caps(p);
        if (!c) return;
        GstVideoInfo i;
        bool ok = gst_video_info_from_caps(&i, c);
        gst_caps_unref(c);
        if (!ok || !i.width || !i.height) return;
        Size shape{ (int)std::nearbyint((double)((int64_t)i.width * i.par_n) / std::max(1, i.par_d)), i.height };
        double fps = i.fps_d ? (double)i.fps_n / i.fps_d : 0;
        Str uri;
        { std::lock_guard l(s->lock); uri = s->uri; }
        idle([=] { if (s->e) { Keep<Engine> me(s->e); me->new_shape(uri, shape, fps); } });
    });
    return b;
}

/* Keeps voices at their pitch when the speed changes, and measures the bands for the visualizer. */
GstElement *Engine::filter()
{
    GstElement *tempo = make("scaletempo");
    spectrum = Ref<GstElement>(make("spectrum"));
    Vec<GstElement *> v{ tempo, spectrum };
    std::erase(v, nullptr);
    if (v.empty()) return nullptr;
    if (spectrum) g_object_set(spectrum, "bands", 128, "interval", (guint64)(50 * GST_MSECOND), "threshold", -70, "post-messages", false, nullptr);
    GstElement *b = gst_bin_new(nullptr);
    chain(GST_BIN(b), v); ghost(GST_BIN(b), "sink", v.front()); ghost(GST_BIN(b), "src", v.back());
    return b;
}

void Engine::watch_levels(bool on) { levels = on; if (spectrum) g_object_set(spectrum, "post-messages", on, nullptr); }

/* ---- frames ---- */
void Engine::new_shape(const Str &u, Size s, double f)
{
    if (u != uri) return;
    fps = f; video = true; publish();
    if (!lines.empty() && lower(path).ends_with(".sub")) try { lines = read_subtitles(path, f); } catch (const Trouble &) {}       // these count pictures, and only now is it known how long one lasts
    if (shape != s) { shape = s; asked = {}; ask(); tell("shape"); }
}

void Engine::show_in(int w, int h) { if (box != Size{ w, h } && w > 1 && h > 1) { box = { w, h }; ask(); } }

/* Frames come no larger than they are shown. Enlarging is left to the display, which does it faster. */
void Engine::ask()
{
    if (!box || !shape) return;
    Size size = fit_in(*shape, *box);
    if (size.first >= shape->first) size = *shape;
    if (asked == size) return;
    asked = size; set_format(caps, size);
    if (want == "paused" && picture && can_seek) seek((double)position());          // the same frame again at the new size
}

void Engine::take_frame()
{
    GstSample *s;
    { std::lock_guard l(shared->lock); s = shared->fresh; shared->fresh = nullptr; }
    if (!s) return;
    std::unique_ptr<GstSample, void (*)(GstSample *)> hold(s, gst_sample_unref);
    if (want == "stopped") return;
    GstCaps *c = gst_sample_get_caps(s);
    if (!c) return;
    if (!caps_now || !gst_caps_is_equal(c, caps_now)) { gst_caps_replace(&caps_now, c); gst_video_info_from_caps(&info, c); }
    Surface p = picture;
    if (!p || cairo_image_surface_get_width(p) != info.width || cairo_image_surface_get_height(p) != info.height) p = Surface(cairo_image_surface_create(CAIRO_FORMAT_RGB24, info.width, info.height));
    GstMapInfo m;
    GstBuffer *b = gst_sample_get_buffer(s);
    if (!b || !gst_buffer_map(b, &m, GST_MAP_READ)) return;
    cairo_surface_flush(p);
    size_t want_ = (size_t)cairo_image_surface_get_stride(p) * cairo_image_surface_get_height(p);
    unsigned char *to = cairo_image_surface_get_data(p);
    bool ok = to && m.size >= want_;
    if (ok) memcpy(to, m.data, want_);
    gst_buffer_unmap(b, &m);
    if (!ok) return;
    cairo_surface_mark_dirty(p); picture = p;
    tell("frame");
}

/* ---- what the pipeline reports ---- */
void Engine::message(GstMessage *m)
{
    auto wait = [&] { bool any = false; for (auto &x : waiting) any |= x.second; return any; };
    switch (GST_MESSAGE_TYPE(m)) {
    case GST_MESSAGE_EOS: tell("ended"); break;
    case GST_MESSAGE_ERROR: {
        Err e;
        gst_message_parse_error(m, &e, nullptr); halt();
        tell("error", { .text = e.text(), .missing = e.is(GST_CORE_ERROR, GST_CORE_ERROR_MISSING_PLUGIN) || e.is(GST_STREAM_ERROR, GST_STREAM_ERROR_CODEC_NOT_FOUND) });
        break; }
    case GST_MESSAGE_TAG: { GstTagList *l = nullptr; gst_message_parse_tag(m, &l); if (l) { new_tags(l); gst_tag_list_unref(l); } break; }
    case GST_MESSAGE_STREAM_COLLECTION: { GstStreamCollection *c = nullptr; gst_message_parse_stream_collection(m, &c); if (c) { auto keep = own(c); found(c); } break; }
    case GST_MESSAGE_STREAMS_SELECTED:
        if (change_at && !later) later = after(300, [this] { Keep<Engine> me(this); changed(); });
        tell("tracks"); break;
    case GST_MESSAGE_STREAM_START: {
        Str u;
        { std::lock_guard l(shared->lock); std::swap(u, shared->handed); }
        if (u.empty()) break;
        uri = u; forget(); measured = true; tell("moved"); measure();
        break; }
    case GST_MESSAGE_ASYNC_DONE: {
        in_seek = false;
        bool first = !measured;
        if (first || !length) { measure(); measured = true; }
        if (first && (picked_audio > 0 || (!of("text").empty() && (!lines.empty() || picked_text)))) change();          // not before: a choice that comes early can stop everything
        if (next_seek) { int64_t ns = *next_seek; next_seek = {}; if (can_seek) seek_to(ns, !scrubbing); }
        if (speed != rate) seek((double)position());
        break; }
    case GST_MESSAGE_DURATION_CHANGED: if (measured) measure(); break;
    case GST_MESSAGE_STATE_CHANGED: if (GST_MESSAGE_SRC(m) == GST_OBJECT(pipe.p)) tell("state"); break;
    case GST_MESSAGE_BUFFERING: {
        if (live) break;
        int full = 0;
        gst_message_parse_buffering(m, &full);
        waiting[take(gst_object_get_name(GST_MESSAGE_SRC(m)))] = full < 100;
        if (want == "playing" && !scrubbing) gst_element_set_state(pipe, wait() ? GST_STATE_PAUSED : GST_STATE_PLAYING);
        break; }
    case GST_MESSAGE_CLOCK_LOST: if (want == "playing") { gst_element_set_state(pipe, GST_STATE_PAUSED); gst_element_set_state(pipe, GST_STATE_PLAYING); } break;
    case GST_MESSAGE_ELEMENT: {
        const GstStructure *s = gst_message_get_structure(m);
        if (!s || !gst_structure_has_name(s, "spectrum")) break;
        News n;
        const GValue *v = gst_structure_get_value(s, "magnitude");
        for (guint i = 0; v && GST_VALUE_HOLDS_LIST(v) && i < gst_value_list_get_size(v); i++) n.levels.push_back(g_value_get_float(gst_value_list_get_value(v, i)));
        tell("levels", n);
        break; }
    default: break;
    }
}

void Engine::new_tags(GstTagList *l)
{
    bool news = false;
    for (auto *k : { "title", "artist", "album", "video-codec", "audio-codec", "container-format" }) {
        char *s = nullptr;
        if (!gst_tag_list_get_string(l, k, &s)) continue;
        Str v = take(s);
        auto i = tags.find(k);
        if (v.empty() || (i != tags.end() && i->second == v)) continue;
        tags[k] = v; news |= !strcmp(k, "title") || !strcmp(k, "artist") || !strcmp(k, "album");
    }
    guint r;
    if (!bitrate && gst_tag_list_get_uint(l, "bitrate", &r)) bitrate = r;
    if (news) tell("tags");
    for (auto *k : { "image", "preview-image" }) {
        GstSample *s = nullptr;
        if (has_cover || !gst_tag_list_get_sample(l, k, &s)) continue;
        GstBuffer *b = gst_sample_get_buffer(s);
        News n;
        if (b) { n.text.resize(gst_buffer_get_size(b)); n.text.resize(gst_buffer_extract(b, 0, n.text.data(), n.text.size())); }
        gst_sample_unref(s);
        has_cover = true; tell("cover", n); break;
    }
}

void Engine::measure()
{
    gint64 n = 0;
    length = gst_element_query_duration(pipe, GST_FORMAT_TIME, &n) && n > 0 ? n : 0;
    GstQuery *q = gst_query_new_seeking(GST_FORMAT_TIME);
    gboolean can = false;
    if (gst_element_query(pipe, q)) gst_query_parse_seeking(q, nullptr, &can, nullptr, nullptr);
    gst_query_unref(q);
    can_seek = can;
    video = !of("video").empty() && !still(); publish();
    tell("measured"); tell("tracks");
}

/* Some music files carry their cover as a film of one frame. */
bool Engine::still()
{
    if (uri.empty() || !ends_with(lower(uri), AUDIO)) return false;
    if (!fps) return true;
    GstTagList *t = gst_stream_get_tags(of("video")[0]);
    GstSample *s = nullptr;
    bool has = t && gst_tag_list_get_sample(t, "image", &s);
    if (s) gst_sample_unref(s);
    if (t) gst_tag_list_unref(t);
    return has;
}

/* ---- commands ---- */
void Engine::forget()
{
    tags.clear(); bitrate = 0; has_cover = false; length = 0; video = false; shape = {}; fps = 0; can_seek = true; measured = false; rate = 1;
    publish();
}

void Engine::halt()
{
    ::stop(later);
    gst_element_set_state(pipe, GST_STATE_NULL); want = "stopped"; started = false; turn++;
    shared->drop_fresh();
    { std::lock_guard l(shared->lock); shared->handed.clear(); }
    in_seek = false; next_seek = {}; scrubbing = false; change_at = {}; waiting.clear();
}

void Engine::expect(const Str &u)
{
    halt(); forget(); picture = Surface(); lines.clear(); file.clear(); streams.clear(); uri = u; publish();
}

void Engine::load(const Str &u, const Str &subtitles, const Vec<Part> &from)
{
    halt(); parts = from; build(); forget(); picture = Surface(); asked = {};
    uri = u; want = "playing"; lines.clear(); file.clear(); publish();
    if (!subtitles.empty()) try { open_subtitles(subtitles); } catch (const Trouble &) {}         // a file that only looks like some
    streams.clear(); ids = {}; picked_audio = 0; picked_text = reading ? 0 : -1;
    set_format(caps);
    if (!parts.empty() || !on_web(u)) { start(parts.empty() ? u : parts[0].uri, !parts.empty()); return; }
    thread([me = Keep<Engine>(this), u = u, now = turn] {               // a file on the web is asked about first
        bool ok = in_pieces(u);
        idle([=] { if (now == me->turn) me->start(u, ok); });
    });
}

/* pieces: it comes from the web, and any part of it can be had. Then a buffer to move about in is needed, or a jump can stop the film for good. A radio station does not play with one. */
void Engine::start(const Str &at, bool pieces)
{
    if (parts.size() < 2) {
        if (pieces) g_object_set(pipe, "ring-buffer-max-size", RING, nullptr);
        g_object_set(pipe, "uri", at.c_str(), nullptr);
    }
    started = true; live = gst_element_set_state(pipe, want == "playing" ? GST_STATE_PLAYING : GST_STATE_PAUSED) == GST_STATE_CHANGE_NO_PREROLL;
}

void Engine::play() { want = "playing"; if (!scrubbing && started) gst_element_set_state(pipe, GST_STATE_PLAYING); }
void Engine::pause() { want = "paused"; if (started) gst_element_set_state(pipe, GST_STATE_PAUSED); }
void Engine::stop() { halt(); length = 0; picture = Surface(); }
void Engine::close() { if (closed) return; halt(); leave(); gst_bus_remove_signal_watch(bus); teller = nullptr; closed = true; }

int64_t Engine::position()
{
    if (next_seek) return *next_seek;
    gint64 n = 0;
    return gst_element_query_position(pipe, GST_FORMAT_TIME, &n) ? n : 0;
}

void Engine::seek_to(int64_t ns, bool exact)
{
    in_seek = true; rate = speed;
    int f = GST_SEEK_FLAG_FLUSH | (exact ? GST_SEEK_FLAG_ACCURATE : GST_SEEK_FLAG_KEY_UNIT | GST_SEEK_FLAG_SNAP_NEAREST);
    if (!gst_element_seek(pipe, speed, GST_FORMAT_TIME, (GstSeekFlags)f, GST_SEEK_TYPE_SET, ns, GST_SEEK_TYPE_NONE, 0)) in_seek = false;
}

/* While one jump is under way only the latest of the next ones is kept, so that dragging never piles up work. */
int64_t Engine::seek(double to, bool exact)
{
    int64_t ns = (int64_t)std::max(0., length ? std::min(to, (double)length) : to);
    if (change_at) change_at = ns;
    if (want == "stopped" || !can_seek) return ns;
    if (in_seek || !measured) next_seek = ns;                           // nor is one begun before there is a first picture
    else seek_to(ns, exact);
    return ns;
}

int64_t Engine::scrub(double ns)
{
    if (!scrubbing) { scrubbing = true; gst_element_set_state(pipe, GST_STATE_PAUSED); }
    return seek(ns, !video);
}

int64_t Engine::end_scrub(double to)
{
    scrubbing = false;
    int64_t ns = seek(to);
    if (want == "playing") gst_element_set_state(pipe, GST_STATE_PLAYING);
    return ns;
}

void Engine::frame(int by)
{
    if (!video || !can_seek) return;
    if (want == "playing") pause();
    if (by > 0 && gst_element_send_event(parts.size() == 2 ? sink : pipe, gst_event_new_step(GST_FORMAT_BUFFERS, 1, 1, true, false))) return;
    seek(position() + by * (double)SECOND / (fps ? fps : 25));
}

void Engine::set_speed(double v) { speed = v; publish(); if (want != "stopped") seek((double)position()); }
void Engine::set_volume(double v) { loud = v; g_object_set(sound, "volume", std::pow(v, 3), nullptr); }
void Engine::set_mute(bool on) { mute = on; g_object_set(sound, "mute", on, nullptr); }

/* ---- soundtracks and subtitles ---- */
Vec<GstStream *> Engine::of(View kind)
{
    int f = kind == "video" ? GST_STREAM_TYPE_VIDEO : kind == "audio" ? GST_STREAM_TYPE_AUDIO : GST_STREAM_TYPE_TEXT;
    Vec<GstStream *> v;
    for (auto &s : streams) if (gst_stream_get_stream_type(s) & f) v.push_back(s);
    return v;
}

static Str id_of(GstStream *s) { const char *i = gst_stream_get_stream_id(s); return i ? i : ""; }

void Engine::found(GstStreamCollection *c)
{
    Vec<Ref<GstStream>> fresh;
    for (guint i = 0; i < gst_stream_collection_get_size(c); i++) fresh.push_back(own((GstStream *)g_object_ref(gst_stream_collection_get_stream(c, i))));
    if (parts.size() == 2) {                                            // each half tells of its own
        Strs have;
        for (auto &s : fresh) have.push_back(id_of(s));
        Vec<Ref<GstStream>> all;
        for (auto &s : streams) if (!has(have, id_of(s))) all.push_back(s);
        all.insert(all.end(), fresh.begin(), fresh.end()); fresh = all;
    }
    streams = fresh; tell("tracks");
}

/* Go over to the streams that are picked. */
void Engine::change()
{
    if (parts.size() == 2) return;                                      // there is one of each
    Strs now;
    if (auto v = of("video"); !v.empty()) now.push_back(id_of(v[0]));
    for (auto *k : { "audio", "text" }) {
        auto l = of(k);
        int n = *k == 'a' ? picked_audio : picked_text - !lines.empty();
        if (!l.empty() && n >= 0) now.push_back(id_of(l[std::min(n, (int)l.size() - 1)]));
    }
    if (ids == now) return;                                             // GStreamer would not answer
    ids = now;
    if (!change_at) change_at = position();
    GList *l = nullptr;
    for (auto &s : now) l = g_list_append(l, (gpointer)s.c_str());
    gst_element_send_event(pipe, gst_event_new_select_streams(l)); g_list_free(l);
    seek((double)*change_at);
}

/* Once more from the same place, so that the new ones are heard and read at once and not from the next line of the movie. */
void Engine::changed()
{
    auto ns = change_at;
    change_at = {}; later = 0;
    if (ns) seek((double)*ns);
}

static Str language(const Str &code) { const char *n = gst_tag_get_language_name(code.c_str()); return n && *n ? n : code; }

Strs Engine::tracks(View kind)
{
    Strs out;
    if (kind == "text" && !lines.empty()) out.push_back(file);
    int i = 0;
    for (auto *s : of(kind)) {
        GstTagList *t = gst_stream_get_tags(s);
        Str code;
        for (auto *k : { "title", "language-name", "language-code" }) { char *v = nullptr; if (t && gst_tag_list_get_string(t, k, &v)) { code = take(v); break; } }
        if (t) gst_tag_list_unref(t);
        if (auto n = ::length(code); n == 2 || n == 3) code = language(code);
        i++; out.push_back(code.empty() ? fmt("Track %d", i) : code);
    }
    return out;
}

int Engine::track(View kind) { return std::min(kind == "audio" ? picked_audio : picked_text, (int)tracks(kind).size() - 1); }

void Engine::pick_track(View kind, int n)
{
    if (kind == "text") reading = n >= 0;
    (kind == "audio" ? picked_audio : picked_text) = n; tell("frame");
    if (want != "stopped" && measured && !of(kind).empty()) change();
}

void Engine::open_subtitles(const Str &p) { lines = read_subtitles(p, fps); file = base_name(p); path = p; pick_track("text", 0); tell("tracks"); }

Str Engine::line()
{
    if (lines.empty() || picked_text != 0) return "";
    int64_t at = position();
    size_t k = std::upper_bound(lines.begin(), lines.end(), at, [](int64_t a, const Line &l) { return a < l.start; }) - lines.begin();
    Strs now;
    for (size_t i = k > 12 ? k - 12 : 0; i < k; i++) if (lines[i].end > at) now.push_back(lines[i].markup);
    return join("\n", now);
}

/* ---- names and lengths ---- */
void Teller::ask(const Strs &uris)
{
    if (uris.empty()) return;
    if (!d) {
        gst_init(nullptr, nullptr);
        d = gst_discoverer_new(5 * GST_SECOND, nullptr);
        if (!d) return;
        on(d, "discovered", [this](GstDiscoverer *, GstDiscovererInfo *info, GError *e) {
            if (e) return;
            std::map<Str, Str> tags;
            GList *l = gst_discoverer_info_get_stream_list(info);
            for (GList *i = l; i; i = i->next) {
                const GstTagList *t = gst_discoverer_stream_info_get_tags((GstDiscovererStreamInfo *)i->data);
                for (auto *k : { "title", "artist", "album" }) { char *v = nullptr; if (t && gst_tag_list_get_string(t, k, &v)) if (Str s = take(v); !s.empty()) tags.emplace(k, s); }
            }
            gst_discoverer_stream_info_list_free(l);
            auto fn = found;
            fn(gst_discoverer_info_get_uri(info), (int64_t)gst_discoverer_info_get_duration(info), tags);
        });
        gst_discoverer_start(d);
    }
    for (auto &u : uris) gst_discoverer_discover_uri_async(d, u.c_str());
}

void Teller::close() { if (d) { auto *x = d; d = nullptr; gst_discoverer_stop(x); g_object_unref(x); } }
}
