/* Recording the screen with GStreamer: see recorder.h. */
#include "recorder.h"

#include <cstring>
#include <glib/gstdio.h>
#include <gst/gst.h>

namespace recorder {
static const char *NAME = "org.cheetah.Recording", *PATH = "/org/cheetah/Recording";
static const char *XML = "<node><interface name=\"org.cheetah.Recording\"><method name=\"Stop\"/><method name=\"Seconds\"><arg type=\"d\" direction=\"out\"/></method></interface></node>";
static const int RATE = 30;
const Vec<std::pair<Str, Str>> SOUNDS = { { "none", "None" }, { "microphone", "Microphone" }, { "computer", "What the computer plays" }, { "both", "Both" } };

// best first: what must be there, ending, picture encoder, container, sound encoders
struct Choice { const char *need, *end, *video, *mux, *sounds; };
static const Choice FORMATS[] = {
    { "x264enc h264parse mp4mux", ".mp4", "x264enc pass=qual quantizer=21 speed-preset=veryfast tune=zerolatency key-int-max=60 ! video/x-h264,profile=high ! h264parse", "mp4mux", "avenc_aac voaacenc fdkaacenc lamemp3enc" },
    { "vp8enc webmmux", ".webm", "vp8enc deadline=1 cpu-used=8 threads=4 end-usage=cq cq-level=14 target-bitrate=8000000 keyframe-max-dist=60", "webmmux", "opusenc vorbisenc" },
    { "openh264enc h264parse mp4mux", ".mp4", "openh264enc bitrate=8000000 complexity=low gop-size=60 ! h264parse", "mp4mux", "avenc_aac voaacenc lamemp3enc" },
    { "theoraenc oggmux", ".ogv", "theoraenc quality=52 speed-level=2", "oggmux", "vorbisenc" },
};

static void init() { gst_init(nullptr, nullptr); }
static bool there(const Str &name)
{
    GstElementFactory *f = gst_element_factory_find(name.c_str());
    if (f) gst_object_unref(f);
    return f;
}

Format pick_format()
{
    init();
    if (!there("ximagesrc")) throw Trouble("Recording needs the package gstreamer1.0-plugins-good.");
    for (auto &c : FORMATS) {
        bool all = true;
        for (auto &n : words_of(c.need)) all = all && there(n);
        if (!all) continue;
        Str sound;
        for (auto &n : words_of(c.sounds)) if (there(n)) { sound = n; break; }
        return { c.end, c.video, c.mux, sound };
    }
    throw Trouble("Recording needs an encoder. The package gstreamer1.0-plugins-good has one.");
}

bool even(double r[4], int W, int H)
{
    int x0 = std::max(0, (int)r[0]), y0 = std::max(0, (int)r[1]), x1 = std::min(W, (int)(r[0] + r[2])), y1 = std::min(H, (int)(r[1] + r[3]));
    int w = (x1 - x0) / 2 * 2, h = (y1 - y0) / 2 * 2;
    if (w < 16 || h < 16) return false;
    r[0] = x0; r[1] = y0; r[2] = w; r[3] = h;
    return true;
}

/* The sound server's name for what is being played. */
static Str monitor_device()
{
    Str n = strip(output({ "pactl", "get-default-sink" }, 3));
    return n.empty() ? "@DEFAULT_MONITOR@" : n + ".monitor";
}

static Strs sound_sources(const Str &sound)
{
    Strs out;
    if (sound == "microphone" || sound == "both") out.push_back("pulsesrc");
    if (sound == "computer" || sound == "both") out.push_back("pulsesrc device=\"" + swap_all(monitor_device(), "\"", "") + "\"");
    return out;
}

/* The GStreamer pipeline as text.  The file is set on the element called "out". */
static Str describe(const double r[4], bool pointer, const Format &f, const Strs &sources)
{
    Str q = "queue max-size-time=3000000000 max-size-buffers=0 max-size-bytes=0";
    int x = (int)r[0], y = (int)r[1], w = (int)r[2], h = (int)r[3];
    Str s = fmt("ximagesrc use-damage=false show-pointer=%s startx=%d starty=%d endx=%d endy=%d ! video/x-raw,framerate=%d/1 ! %s ! videoconvert ! video/x-raw,format=I420,colorimetry=%s ! %s ! queue ! mux. ",
                pointer ? "true" : "false", x, y, x + w - 1, y + h - 1, RATE, q, f.end == ".mp4" ? "bt709" : "bt601", f.video);      // what players take for granted
    if (!sources.empty()) {
        Str tail = "audioconvert ! audioresample ! audio/x-raw,rate=48000,channels=2";
        if (sources.size() == 1) s += fmt("%s ! %s ! %s ! audioconvert ! %s ! queue ! mux. ", sources[0], q, tail, f.sound);
        else {
            s += fmt("audiomixer name=mix ! audioconvert ! %s ! queue ! mux. ", f.sound);
            for (auto &a : sources) s += fmt("%s ! %s ! %s ! mix. ", a, q, tail);
        }
    }
    return s + f.mux + " name=mux ! filesink name=out";
}

struct Recorder::Data {
    Str path;
    std::function<void(Str, Str)> done;
    GstElement *pipe = nullptr;
    Ref<GDBusConnection> bus;
    GDBusNodeInfo *node = nullptr;
    guint reg = 0, name = 0, timer = 0, watch = 0;
    int64_t began = 0;
    bool ending = false;
};

static Str error_of(GstMessage *m)
{
    Err e;
    gst_message_parse_error(m, &e.e, nullptr);
    return e.text();
}

Recorder::Recorder(const Str &path, const double rect[4], bool pointer, const Format &f, const Str &sound, std::function<void(Str, Str)> done) : d(new Data)
{
    init();
    d->path = path; d->done = std::move(done);
    Strs sources = sound_sources(sound);
    if (!sources.empty() && !there("pulsesrc")) throw Trouble("Recording sound needs the package gstreamer1.0-plugins-good.");
    if (!sources.empty() && f.sound.empty()) throw Trouble("There is no encoder for sound. The package gstreamer1.0-libav has one.");
    Err e;
    d->pipe = gst_parse_launch(describe(rect, pointer, f, sources).c_str(), &e);
    if (e) { if (d->pipe) gst_object_unref(d->pipe); d->pipe = nullptr; e.raise(); }
    GstElement *out = gst_bin_get_by_name(GST_BIN(d->pipe), "out");
    g_object_set(out, "location", path.c_str(), nullptr);
    gst_object_unref(out);
    GstBus *bus = gst_element_get_bus(d->pipe);
    d->began = g_get_monotonic_time();
    if (gst_element_set_state(d->pipe, GST_STATE_PLAYING) == GST_STATE_CHANGE_FAILURE) {
        GstMessage *m = gst_bus_pop_filtered(bus, GST_MESSAGE_ERROR);
        Str why = m ? error_of(m) : "The recording could not be started.";
        if (m) gst_message_unref(m);
        gst_object_unref(bus);
        gst_element_set_state(d->pipe, GST_STATE_NULL); gst_object_unref(d->pipe); d->pipe = nullptr;
        throw Trouble(why);
    }
    d->watch = gst_bus_add_watch(bus, [](GstBus *, GstMessage *m, gpointer self) -> gboolean {
        auto *r = (Recorder *)self;
        if (GST_MESSAGE_TYPE(m) == GST_MESSAGE_EOS) r->finish("");
        else if (GST_MESSAGE_TYPE(m) == GST_MESSAGE_ERROR) r->finish(error_of(m));
        return true;
    }, this);
    gst_object_unref(bus);
    publish();
}

Recorder::~Recorder()
{
    if (d->pipe) { gst_element_set_state(d->pipe, GST_STATE_NULL); gst_object_unref(d->pipe); }
    if (d->node) g_dbus_node_info_unref(d->node);
}

void Recorder::publish()
{
    static const GDBusInterfaceVTable calls = { [](GDBusConnection *, const char *, const char *, const char *, const char *method, GVariant *, GDBusMethodInvocation *inv, gpointer self) {
        auto *r = (Recorder *)self;
        if (!strcmp(method, "Seconds")) g_dbus_method_invocation_return_value(inv, g_variant_new("(d)", (g_get_monotonic_time() - r->d->began) / 1e6));
        else { g_dbus_method_invocation_return_value(inv, nullptr); r->stop(); }
    }, nullptr, nullptr, {} };
    Err e;
    d->bus = own(g_bus_get_sync(G_BUS_TYPE_SESSION, nullptr, &e));
    if (d->bus) {
        d->node = g_dbus_node_info_new_for_xml(XML, nullptr);
        d->reg = g_dbus_connection_register_object(d->bus, PATH, d->node->interfaces[0], &calls, this, nullptr, &e);
    }
    if (e) { complain("recording", e.text().c_str()); return; }
    d->name = g_bus_own_name_on_connection(d->bus, NAME, G_BUS_NAME_OWNER_FLAGS_NONE, nullptr, nullptr, nullptr, nullptr);
}

/* Let the encoders finish, so that the file can be played. */
void Recorder::stop()
{
    if (d->ending || !d->pipe) return;
    d->ending = true;
    gst_element_send_event(d->pipe, gst_event_new_eos());
    d->timer = after_s(15, [this] { d->timer = 0; finish(""); });
}

void Recorder::finish(const Str &error)
{
    if (!d->done) return;
    Keep<Recorder> keep(this);                              // done() lets go of us
    auto done = std::move(d->done);
    d->done = nullptr;
    ::stop(d->timer); ::stop(d->watch);
    gst_element_set_state(d->pipe, GST_STATE_NULL); gst_object_unref(d->pipe); d->pipe = nullptr;
    if (d->reg) g_dbus_connection_unregister_object(d->bus, d->reg);
    if (d->name) g_bus_unown_name(d->name);
    if (!error.empty() && exists(d->path) && !file_size(d->path)) g_unlink(d->path.c_str());
    done(d->path, error);
}

bool stop_running()
{
    Err e;
    auto bus = own(g_bus_get_sync(G_BUS_TYPE_SESSION, nullptr, &e));
    if (!bus) return false;
    GVariant *r = g_dbus_connection_call_sync(bus, NAME, PATH, NAME, "Stop", nullptr, nullptr, G_DBUS_CALL_FLAGS_NO_AUTO_START, 3000, nullptr, &e);
    if (r) g_variant_unref(r);
    return r;
}
}
