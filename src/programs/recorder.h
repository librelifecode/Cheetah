/* Records the screen, or a part of it, to a movie file, for Grab.  As cheetah/recorder.py.
 * While a recording runs its process owns a name on the session bus.  The menu bar watches
 * for that name to show the time, and anybody may ask it to stop. */
#pragma once
#include "base.h"

namespace recorder {
extern const Vec<std::pair<Str, Str>> SOUNDS;              // what a movie can hear: the name and what it is called
struct Format { Str end, video, mux, sound; };             // sound is empty if there is no encoder for it
Format pick_format();                                      // the best there is; throws Trouble
bool even(double rect[4], int width, int height);          // cut to the screen, with the even sizes encoders want; false if too little is left
bool stop_running();                                       // stops the recording some other process is making; false if there is none
/* done(path, error) is called once, when the file is complete or nothing more can be done.  Throws Trouble if it cannot begin. */
struct Recorder : Obj {
    Recorder(const Str &path, const double rect[4], bool pointer, const Format &fmt, const Str &sound, std::function<void(Str, Str)> done);
    ~Recorder() override;
    void stop();
private:
    struct Data;
    std::unique_ptr<Data> d;
    void publish();
    void finish(const Str &error);
};
}
