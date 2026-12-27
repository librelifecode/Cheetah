/* File operations.  The work happens in a thread; questions, progress and the undo list live on the main loop.
 * The same as cheetah/finder/ops.py.
 *
 * Rules that keep files safe: a source is only removed once its own copy is complete, links are never followed
 * when deleting, deleting stops at the edge of a disk, and an existing file is only replaced after the person
 * says so.  It then goes to the Trash, where undo finds it. */
#pragma once
#include "model.h"

#include <mutex>

namespace ops {
using Files = Vec<File>;

/* A window that shows files: the Finder's windows and the desktop are this besides a Win. */
struct Shows {
    virtual ~Shows() = default;
    virtual bool is_desktop() const { return false; }
    virtual void select_later(const Strs &uris, bool edit = false) = 0;
};
/* The window an operation was asked for in.  It may be long gone when the operation is undone. */
struct Owner {
    Ref<GtkWindow> w;
    Owner() = default;
    Owner(std::nullptr_t) {}
    Owner(GtkWindow *x) : w(x) {}
    Owner(const Win *x) : w(x ? x->w : nullptr) {}
    Shows *shows() const;                                   // NULL for another kind of window, or none
    bool is_desktop() const { auto *s = shows(); return s && s->is_desktop(); }
    Parent dialog() const { return is_desktop() ? nullptr : w.p; }              // questions are never sheets of the desktop
    Parent parent() const { return w.p; }
};

bool is_err(const Trouble &e, std::initializer_list<int> codes);      // of G_IO_ERROR
Str explain(const Trouble &e);
using ::plural;
Str name_of(GFile *f);
bool exists(GFile *f);
bool is_dir(GFile *f);
std::pair<Str, Str> split_ext(const Str &name, bool folder = false);           // knows .tar.gz
File free_name(GFile *folder, const Str &name, bool copy = false, bool is_folder = false);    // a name nobody uses yet: "Report copy.txt", "Report copy 2.txt"
bool within(GFile *f, GFile *folder);

/* --- undo */
struct History {
    using Fn = std::function<void()>;
    struct Step { Str title; Fn undo, redo; };
    Vec<Step> undos, redos;
    Vec<Fn> listeners;
    void push(const Str &title, Fn undo, Fn redo = nullptr, bool keep = false);
    void tell();
    void undo();
    void redo();
};
extern History history;

/* One operation: work runs in a thread and may throw Trouble or Stop, done runs on the main loop.
 * Make it with new; it frees itself, and is in running until it is finished. */
struct Stop {};
using Mark = std::optional<std::pair<dev_t, ino_t>>;
struct Log { File src, dst; Mark mark; };
struct Row;
struct Job : Obj {
    using Work = std::function<void(Job *)>;
    Str title, verb;
    Owner parent;
    Ref<GCancellable> cancel;
    std::atomic<int64_t> total{0}, count{0}, bytes{0}, items{0};
    Strs errors;
    Files arrived, emptied;                                 // what is new, and folders that were merged away
    Vec<Log> log;                                           // how to undo it
    Str policy;                                             // answers that hold for all: "replace-all", "skip-errors"…
    Job(const Str &title, const Str &verb, Work work, Owner parent = nullptr, Work done = nullptr);
    void stop();
    /* --- in the thread */
    void check();                                           // throws Stop once it was stopped
    void now(const Str &name);                              // job.current: what it is busy with
    Str ask(const std::function<void(std::function<void(Str)>)> &fn);           // run fn(answer) on the main loop and wait here for the answer
    void came(GFile *src, GFile *dst, Mark mark = {});
    void problem(const Str &text, const Str &detail, bool many);          // something went wrong with one item: skip it or stop
    Parent window() const;                                  // on the main loop
private:
    Work work, done;
    std::mutex lock;
    Str current;
    Row *row = nullptr;
    std::atomic<double> started;
    std::atomic<bool> asking{false};
    guint tick;
    void run();
    bool show();
    void finish(const std::optional<Trouble> &e);
};
extern Vec<Keep<Job>> running;

/* All of these return the job, or nothing if it was refused. */
using Done = std::function<void(const Files &)>;
Keep<Job> copy_or_move(const Strs &uris, const Str &dest_uri, bool move = false, Owner parent = nullptr, Done done = nullptr, bool record = true);
void link(const Strs &uris, const Str &dest_uri, Owner parent = nullptr, Done done = nullptr);
Keep<Job> trash(const Strs &uris, Owner parent = nullptr, std::function<void(const Strs &)> done = nullptr, bool record = true);
Keep<Job> remove(const Strs &uris, Owner parent = nullptr, std::function<void()> done = nullptr);          // delete(): for good. Callers have already asked
void ask_delete(const Strs &uris, Owner parent, std::function<void()> done = nullptr);
struct Trashed { File file; Str orig, date; };              // orig: "" if it is not known
Vec<Trashed> trash_entries();
Keep<Job> put_back(const Vec<std::pair<File, File>> &pairs, Owner parent, std::function<void()> done = nullptr);
void restore(const model::List &items, Owner parent);
void empty_trash(Owner parent = nullptr, bool ask = true, std::function<void()> done = nullptr);
File new_folder(const Str &where, Owner parent = nullptr, const Str &name = "untitled folder");          // NULL if it could not be made
File new_file(const Str &where, const Str &pattern = "", Owner parent = nullptr);          // pattern: the template to copy
File rename(GFile *f, const Str &fresh, Owner parent = nullptr, bool record = true);           // the renamed file, or NULL

bool is_archive(View ctype);                                // in ARCHIVES
struct CompressLook { Str fmt, level = "normal", password; bool hidden = true; Str name, folder; };
Keep<Job> compress(const Strs &paths, Owner parent = nullptr, const CompressLook &o = {});       // an archive beside the first item, called after it (or name)
Keep<Job> convert_images(const Strs &paths, const Str &kind, Owner parent = nullptr, int quality = 90);

/* --- the pieces, for the tests and for whoever moves files by itself */
Mark ident(GFile *f);                                       // what stays the same about a file when it moves within its disk
struct Found { File item; Str note; };
std::optional<Found> in_trash(GFile *f, const Mark &mark);
extern bool (*can_trash)(GFile *f);
extern gboolean (*trash_file)(GFile *f, GCancellable *c, GError **e);
extern GtkWidget *(*alert_)(Parent parent, View text, View detail, AlertLook o, std::function<void(Str)> done);       // ::alert, unless a test answers
}
