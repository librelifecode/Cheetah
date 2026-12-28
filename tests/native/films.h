/* What the tests of the player share: small films and songs made with GStreamer. */
#pragma once
#include "check.h"
#include "../../src/programs/media.h"
using namespace media;

/* Run a pipeline to its end; false if this computer lacks a part of it. */
inline bool make_film(const Str &line)
{
    gst_init(nullptr, nullptr);
    Err e;
    GstElement *p = gst_parse_launch(line.c_str(), &e);
    if (e || !p) return false;
    gst_element_set_state(p, GST_STATE_PLAYING);
    GstBus *b = gst_element_get_bus(p);
    GstMessage *m = gst_bus_timed_pop_filtered(b, 20 * GST_SECOND, (GstMessageType)(GST_MESSAGE_EOS | GST_MESSAGE_ERROR));
    bool ok = m && GST_MESSAGE_TYPE(m) == GST_MESSAGE_EOS;
    if (m) gst_message_unref(m);
    gst_element_set_state(p, GST_STATE_NULL); gst_object_unref(b); gst_object_unref(p);
    return ok;
}
inline Str touch(const Str &p, const Str &text = "") { make_dirs(dir_name(p)); write_file(p, text); return p; }
inline bool near(double a, double b, double by) { if (std::abs(a - b) <= by) return true; std::cout << "    " << a << " is not near " << b << std::endl; return false; }
inline void rest(double s) { spin([] { return false; }, s); }

struct Listening {                                          // an engine, and what it told
    Strs said;
    Keep<Engine> e{ new Engine([this](const Str &what, const News &) { said.push_back(what); }) };
    ~Listening() { e->close(); }
    Engine *operator->() { return e; }
    bool told(const char *what) { return has(said, what); }
    bool wait(const char *what, double limit = 15) { return spin([&] { return told(what); }, limit); }
};
inline int width(const Surface &s) { return cairo_image_surface_get_width(s); }
