/* Films on web pages, such as YouTube's, for Player, as cheetah/webvideo.py. yt-dlp finds where the picture and the sound are.
 *
 * What it finds is good for a few hours only. So a playlist keeps the address of the page, with "ytdl://" in front of it
 * (as mpv writes it too), and each one is looked up when its turn comes.  LIBS webvideo media, and what media needs. */
#pragma once
#include "media.h"

namespace webvideo {
bool is_page(View uri);
Str plain(View uri);
Str page(const Str &address);                               // The entry for a playlist, or "" if this is no web address.
bool known(const Str &address);                             // Whether this is a page of a site that is known to hide its films, and not a file.
Str name_of(const Str &uri);                                // What to call an address until more is known.
Str tool();                                                 // yt-dlp, or ""

/* What a page has: parts, with the picture first; or entries. */
struct Entry { Str page, title; double seconds; bool operator==(const Entry &) const = default; };
struct Found { Str title, artist; double seconds = 0; Vec<media::Part> parts; Vec<Entry> entries; };
Found read(const Str &text, const Str &asked = "");         // from what yt-dlp prints. Throws Trouble if there is nothing to play.
Str reason(const Str &err);                                 // The last complaint of yt-dlp, without its advice on reporting it.

/* Ask yt-dlp about a page. done(found, "") or done(nothing, why) follows on the main loop, unless stop() comes first. */
struct Lookup : Obj {
    using Done = std::function<void(const Found &found, const Str &why)>;
    Lookup(const Str &uri, Done done);
    void begin();                                           // once somebody holds it
    void stop();
private:
    Str uri, program;
    Done done;
    Ref<GSubprocess> job;
    void ask(const Strs &more);
    void answered(int code, const Str &out, const Str &err);
    void tell(const Found &found, const Str &why);
};
}
