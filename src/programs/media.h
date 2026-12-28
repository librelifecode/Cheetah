/* Playing music and movies: the part of Player that has no window, as cheetah/media.py.  The Finder's Quick Look uses it too.
 *
 * Movies are not handed to a video sink of the X server. Such a sink paints into a window of its own, on its own time
 * (and, inside Xephyr, straight onto the screen of the desktop outside), so the picture trails behind when its window is
 * moved. Here every frame arrives as a plain image instead, already converted and scaled down by GStreamer's own threads,
 * and the program paints it like anything else it draws.
 *
 * What an .mk needs for this: LIBS media, and PKGS gstreamer-1.0 gstreamer-video-1.0 gstreamer-pbutils-1.0 gstreamer-tag-1.0 libsoup-3.0. */
#pragma once
#include "ui.h"

#include <gst/gst.h>
#include <gst/video/video.h>
#include <mutex>

typedef struct _GstDiscoverer GstDiscoverer;

namespace media {
extern const Strs AUDIO, VIDEO, LISTS, SUBTITLES;           // endings of names
constexpr int64_t SECOND = GST_SECOND;
bool ends_with(View name, const Strs &endings);             // as they are written, so lower() it first
bool on_web(View uri);
bool in_pieces(const Str &uri);                             // Whether a web server gives any part of this file. A radio station does not. Takes a moment.
Str clock(double ns);                                       // 1:02:03
Strs expand(const Strs &paths);                             // Folders and playlists become the tracks in them.
Strs read_list(const Str &path);
Str subtitles_for(const Str &path);                         // movie.srt or movie.en.srt beside movie.mkv, or ""

struct Line { int64_t start, end; Str markup; bool operator<(const Line &o) const { return std::tie(start, end, markup) < std::tie(o.start, o.end, o.markup); } };
Vec<Line> read_subtitles(const Str &path, double fps = 0);  // The lines in a file of subtitles, in order of time. Throws Trouble, also if there are none.

using Size = std::pair<int, int>;
Size fit_in(Size size, std::pair<double, double> box);      // The largest one with the shape of size inside box.

/* Which track comes after which, in order or shuffled. */
struct Order {
    bool shuffle;
    Str repeat;                                             // none, all or one
    Vec<int> seq;
    Order(bool shuffle = false, Str repeat = "none") : shuffle(shuffle), repeat(std::move(repeat)) {}
    void reset() { seq.clear(); }
    std::optional<int> step(int now, int n, int by = 1);    // The place to go to from now (-1 for none) in a list of n, or nothing at the end.
    std::optional<int> peek(int now, int n);                // What will follow by itself, if that is certain already.
private:
    Vec<int> shuffled(int n, int first = -1) const;
};

using Headers = Vec<std::pair<Str, Str>>;
struct Part { Str uri; Headers headers; };

/* What an engine tells, always on the main loop: "frame", "shape", "measured", "tags", "cover" (text has the bytes of the
 * picture), "levels" (of the bands, in dB), "state", "moved", "tracks", "ended" or "error" (text, and whether a plugin is missing). */
struct News { Str text; bool missing = false; Vec<double> levels; };
using Tell = std::function<void(const Str &what, const News &news)>;

/* Plays one address at a time.  Hold it with Keep, and close() it before letting go. */
struct Engine : Obj {
    /* to look at */
    Str uri;                                                // "" for none
    Str want = "stopped";                                   // or playing or paused
    double speed = 1;
    Vec<Line> lines; Str file; bool reading = true;         // subtitles from a file, and its name; whether any are wanted
    int64_t length = 0; bool can_seek = true, live = false;
    bool video = false; std::optional<Size> shape; double fps = 0;      // shape: the size a movie wants to be shown at
    Surface picture;                                        // the present frame
    std::map<Str, Str> tags; guint bitrate = 0;             // title, artist, album, video-codec, audio-codec, container-format
    bool has_cover = false;

    explicit Engine(Tell tell);
    ~Engine() override;
    virtual void show_in(int w, int h);                             // The room there is for the picture, in device pixels.
    virtual void expect(const Str &uri);                            // Stop, and take this as the present address, while it is being found out where that leads.
    /* subtitles: the path of a file of them. parts: where to get it, if not from uri itself; with two, the first has the picture and the second the sound. */
    virtual void load(const Str &uri, const Str &subtitles = "", const Vec<Part> &parts = {});
    virtual void coming(const Str &uri);                            // the address to go on with, without a gap; "" for none
    void leave() { uri.clear(); publish(); }                // forget the address
    virtual void play();
    virtual void pause();
    virtual void stop();
    virtual void close();
    virtual int64_t position();
    virtual int64_t seek(double ns, bool exact = true);
    virtual int64_t scrub(double ns);                               // Follow the pointer along the track: hold still and show the nearest picture.
    virtual int64_t end_scrub(double ns);
    virtual void frame(int by);                                     // One picture on or back, standing still.
    virtual void set_speed(double v);
    virtual void set_volume(double v);
    virtual void set_mute(bool on);
    virtual void watch_levels(bool on);
    virtual Strs tracks(View kind);                                 // The names of the "audio" or "text" streams. A file of subtitles comes first.
    virtual int track(View kind);                                   // The number of the one that is on, or -1.
    virtual void pick_track(View kind, int n);
    virtual void open_subtitles(const Str &path);                   // Show the subtitles in a file. Throws Trouble.
    virtual Str line();                                             // What the file of subtitles says at this moment, as markup, or "".
    bool seeking() const { return in_seek; }                // for the tests
    bool changing() const { return change_at.has_value(); }
    Str comes() const { return next; }

protected:
    void tell(const char *what, const News &n = {});

private:
    struct Shared;                                          // what GStreamer's threads touch
    Keep<Shared> shared;
    Tell teller;
    Vec<Ref<GstStream>> streams;                            // what the movie has
    int picked_audio = 0, picked_text = 0;                  // which of each kind is on
    std::optional<int64_t> change_at;                       // the place where that is being changed
    std::optional<Size> box, asked;
    Str next, path;
    GstCaps *caps_now = nullptr; GstVideoInfo info;
    bool in_seek = false, scrubbing = false, closed = false;
    std::optional<int64_t> next_seek;
    Ref<GstElement> pipe, sound, caps, sink, spectrum;
    Ref<GstBus> bus;
    double loud = 1; bool mute = false, levels = false;
    Vec<Part> parts; std::map<Str, bool> waiting;           // where the picture and the sound of an address come from, if elsewhere; and how full each one's buffer is
    bool measured = false, started = false;
    double rate = 1;
    guint later = 0;
    std::optional<Strs> ids;
    int turn = 0;

    void publish();
    void build();
    void single();
    void pair();
    GstElement *screen();
    GstElement *filter();
    void new_shape(const Str &uri, Size shape, double fps);
    void ask();
    void take_frame();
    void message(GstMessage *m);
    void new_tags(GstTagList *l);
    void measure();
    bool still();
    void forget();
    void halt();
    void start(const Str &at, bool pieces);
    void seek_to(int64_t ns, bool exact);
    Vec<GstStream *> of(View kind);
    void found(GstStreamCollection *c);
    void change();
    void changed();
};

/* Reads the names and lengths of files in the background, one after the other. */
struct Teller {
    using Found = std::function<void(const Str &uri, int64_t ns, const std::map<Str, Str> &tags)>;
    explicit Teller(Found found) : found(std::move(found)) {}
    ~Teller() { close(); }
    void ask(const Strs &uris);
    void close();
private:
    Found found;
    GstDiscoverer *d = nullptr;
};
}
