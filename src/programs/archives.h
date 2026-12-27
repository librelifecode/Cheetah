/* What is inside an archive, and taking some of it out.  Used by Expander's contents window and the
 * Finder's preview; making archives is in ops.cc.  The same as cheetah/archives.py. */
#pragma once
#include "packed.h"

#include <ctime>

namespace archives {
/* What these throw: NeedPassword; Trouble, whose text can be shown as it is (Python's archives.Trouble and OSError); Late;
 * and other exceptions that the original does not expect either, such as Damaged from extract(). */
struct Late : std::runtime_error { using std::runtime_error::runtime_error; };             // subprocess.TimeoutExpired

/* a moment by the clock on the wall */
struct When {
    int year, month, day, hour = 0, minute = 0, second = 0;
    static std::optional<When> of(int y, int mo, int d, int h, int mi, int s);              // nothing if there is no such moment
    static std::optional<When> at(double seconds);
    struct tm tm() const;
    double timestamp() const;
};

struct Entry {
    Str name;
    int64_t size = 0;
    std::optional<When> mtime;
    bool is_dir = false;
    std::optional<int64_t> packed;
    bool locked = false;
};
using Entries = Vec<Entry>;
inline constexpr size_t LIMIT = 200000;                     // entries listed at most

Str seven();                                                // the 7-Zip there is, or ""
Str kind(View path);                                        // zip tarzst tar deb single other
Str single_name(const Str &path);
Str safe(View name);                                        // no absolute paths, no climbing out with '..': "" for None

Entries list_entries(const Str &path, const Str &password = "");        // every file and folder in it, folders implied by paths added
struct Sum { int64_t files, bytes; bool locked; };
Sum summary(const Entries &e);
/* Take the named entries (folders with what is in them) out into the folder out. */
void extract(const Str &path, const Strs &names, const Str &out, const Str &password = "", const Entries *entries = nullptr);

/* ---- making archives ---- */
struct Format { const char *key, *title, *ext; };
extern const Vec<Format> FORMATS;
const Format *format(View key);
bool available(View fmt);
bool takes_password(View fmt);
Strs make_command(View fmt, const Str &out, const Strs &names, View level = "normal", const Str &password = "", bool hidden = true);     // run in the folder the names are in

/* Links that lead out of a folder are dropped, so nothing can be written through them later.  How many there were. */
int drop_links(const Str &folder);
}
