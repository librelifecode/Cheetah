/* Volume control through pactl (PulseAudio or PipeWire).  As cheetah/audio.py. */
#pragma once
#include "base.h"

struct Audio : Obj {
    bool ok = false, muted = false, input_muted = false, closed = false;
    int volume = 0, input_volume = 0;
    Vec<std::pair<Str, Str>> sinks, sources;        // name, description
    Str standard_sink, standard_source;
    std::function<void()> heard;
    void start();                                   // hold it with Keep, and close() it before letting go
    void close();
    void refresh();
    void set(int pct, bool source = false);
    void mute(bool on, bool source = false);
    void choose(const Str &name, bool source = false);
private:
    guint timer = 0, again = 0;
    Ref<GSubprocess> sub;
    Ref<GDataInputStream> in;
    void subscribe();
    void read_line();
    void refresh_soon();
    void list(const Str &out, bool sink);
    void tell() { if (heard && !closed) heard(); }
};
