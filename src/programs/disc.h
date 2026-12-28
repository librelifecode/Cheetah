/* DVD and Blu-ray for Player, as cheetah/disc.py.
 *
 * GStreamer cannot read Blu-ray and does badly with DVDs, so discs are played by libmpv, loaded when a disc is.  It draws
 * every frame into memory here, and Player paints it like any other movie.  DiscEngine answers to the same calls as
 * media::Engine.  Disc menus are not shown: the longest title plays, and the others can be chosen. */
#pragma once
#include "media.h"

namespace disc {
extern const char *const DVD, *const BLURAY;                // "dvd" and "bd"
Str kind_of(const Str &folder);                             // DVD, BLURAY or "", for a disc's folder
bool is_image(const Str &path);
Str image_kind(const Str &path);
Str address(const Str &kind, const Str &where, int title = -1);     // kind://where?title=N; where is a device, a folder or an image
struct Parts { Str kind, where; int title = -1; };
Parts parts(const Str &uri);
bool is_disc(const Str &uri);
Vec<std::pair<Str, Str>> found();                           // the video discs in the computer, as (name, address)
Str title_name(int i, const Str &said);                     // "Title 2 (1:10)" from what mpv says of a title

struct DiscEngine : media::Engine {                         // one mpv for each disc that is loaded; none while stopped
    explicit DiscEngine(media::Tell tell) : Engine(std::move(tell)) {}
    ~DiscEngine() override { halt_disc(); }
    void show_in(int w, int h) override;
    void expect(const Str &u) override { halt_disc(); uri = u; }
    void load(const Str &uri, const Str &subtitles = "", const Vec<media::Part> &parts = {}) override;
    void coming(const Str &) override {}
    void play() override;
    void pause() override;
    void stop() override { halt_disc(); length = 0; picture = Surface(); video = false; }
    void close() override { stop(); uri.clear(); Engine::close(); }
    int64_t position() override;
    int64_t seek(double ns, bool exact = true) override;
    int64_t scrub(double ns) override;
    int64_t end_scrub(double ns) override;
    void frame(int by) override;
    void set_speed(double v) override;
    void set_volume(double v) override;
    void set_mute(bool on) override;
    void watch_levels(bool) override {}
    Strs tracks(View kind) override;
    int track(View kind) override;
    void pick_track(View kind, int n) override;
    void open_subtitles(const Str &path) override;
    Str line() override { return ""; }                      // mpv draws subtitles into the picture itself
    /* chapters and titles */
    bool go_chapter(int by);                                // false when there is no chapter that way
    Strs titles();

private:
    using Tracks = Vec<std::pair<Str, Str>>;                // mpv's number and the name
    void *mpv = nullptr, *render = nullptr;
    guint timer = 0;
    std::optional<std::pair<double, double>> room;
    double loudness = 1;
    bool muted = false;
    Tracks voices, texts;
    std::optional<int64_t> resume;
    struct Woken;                                           // what mpv's thread touches
    Woken *woken = nullptr;                                 // one hold of it is this engine's

    Str get(const Str &name, const char *otherwise = "");
    double number(const Str &name, double otherwise = 0);
    void put(const char *name, const Str &value);
    void command(const Strs &words);
    void draw_frame(bool again);
    bool poll();
    void fail(const Str &text);
    Str why();
    void halt_disc();
};
}
