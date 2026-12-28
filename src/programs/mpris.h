/* MPRIS: lets media keys, the menu bar, panels and phones control Player.  As cheetah/mpris.py. */
#pragma once
#include "ui.h"

/* The window that plays, as far as the bus wants to know it. */
struct Playing {
    virtual ~Playing() = default;
    virtual Str uri() = 0, title() = 0, artist() = 0, album() = 0, cover() = 0, wants() = 0;
    virtual int64_t length() = 0, position() = 0;
    virtual double loudness() = 0, speed() = 0;
    virtual bool any() = 0;                                 // whether there is something in the list
    virtual void loudness(double v) = 0;
    virtual void raise() = 0, play_pause() = 0, halt() = 0, next() = 0, previous() = 0;
    virtual void jump(double ns) = 0;
};

struct Mpris {
    struct Ways { std::function<Playing *()> window; std::function<void()> quit; std::function<void(Str)> open; };
    explicit Mpris(Ways ways);
    void changed();
    void seeked(int64_t ns);
private:
    Ways ways;
    Ref<GDBusConnection> bus;
    std::optional<Str> last;
    static const GDBusInterfaceVTable TABLE;
    Vec<std::pair<const char *, GVariant *>> values();
    GVariant *get(View name);
    void call(View method, GVariant *args);
};
