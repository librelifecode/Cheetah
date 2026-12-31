/* File operations: see ops.h. */
#include "ops.h"
#include "archives.h"
#include "pictures.h"

#include <cerrno>
#include <condition_variable>
#include <csignal>
#include <dirent.h>
#include <fcntl.h>
#include <future>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

namespace ops {
using model::file_for, model::scheme, model::NOFOLLOW, model::FOLLOW;
static const char *const Q = "standard::name,standard::type,standard::size,standard::is-symlink,id::filesystem";
static const GFileCopyFlags LINKS = G_FILE_COPY_NOFOLLOW_SYMLINKS;
static const GFileCopyFlags HERE = GFileCopyFlags(G_FILE_COPY_NOFOLLOW_SYMLINKS | G_FILE_COPY_NO_FALLBACK_FOR_MOVE);      // only if the disk can do it by itself
static const GFileCopyFlags OVER = G_FILE_COPY_OVERWRITE;
static GFileCopyFlags operator+(GFileCopyFlags a, GFileCopyFlags b) { return GFileCopyFlags(a | b); }

bool is_err(const Trouble &e, std::initializer_list<int> codes) { return e.domain == G_IO_ERROR && std::find(codes.begin(), codes.end(), e.code) != codes.end(); }
static bool cancelled(const Trouble &e) { return is_err(e, { G_IO_ERROR_CANCELLED }); }
[[noreturn]] static void io_error(const Str &text, int code = G_IO_ERROR_FAILED) { throw Trouble(text, code, G_IO_ERROR); }
Str name_of(GFile *f)
{
    Str b = take(g_file_get_basename(f));
    return take(g_filename_display_name((b.empty() ? take(g_file_get_uri(f)) : b).c_str()));
}

/* ---- the calls of GIO, which throw Trouble here ---- */
static Ref<GFileInfo> query(GFile *f, const char *what, GCancellable *c = nullptr, GFileQueryInfoFlags how = NOFOLLOW)
{
    Err e;
    auto i = own(g_file_query_info(f, what, how, c, &e));
    e.raise();
    return i;
}
static void move_file(GFile *a, GFile *b, GFileCopyFlags how, GCancellable *c) { Err e; g_file_move(a, b, how, c, nullptr, nullptr, &e); e.raise(); }
static void delete_file(GFile *f, GCancellable *c) { Err e; g_file_delete(f, c, &e); e.raise(); }
static void to_trash(GFile *f, GCancellable *c) { Err e; trash_file(f, c, &e); e.raise(); }
static void make_folders(GFile *f, GCancellable *c) { Err e; g_file_make_directory_with_parents(f, c, &e); e.raise(); }
static void copy_file(Job *job, GFile *a, GFile *b, GFileCopyFlags how)
{
    struct At { Job *job; int64_t base; } at{ job, job->bytes };
    Err e;
    g_file_copy(a, b, how, job->cancel, [](goffset n, goffset, gpointer p) { auto *x = (At *)p; x->job->bytes = x->base + n; }, &at, &e);
    e.raise();
}
/* Hands on what is in a folder, one after the other. */
static void each_child(GFile *f, const char *what, GCancellable *c, const std::function<void(GFileInfo *)> &fn, GFileQueryInfoFlags how = NOFOLLOW)
{
    Err e;
    auto en = own(g_file_enumerate_children(f, what, how, c, &e));
    e.raise();
    for (;;) {
        auto i = own(g_file_enumerator_next_file(en, nullptr, &e));
        e.raise();
        if (!i) return;
        fn(i);
    }
}
static File child(GFile *f, const Str &name) { return own(g_file_get_child(f, name.c_str())); }
static File parent_of(GFile *f) { return own(g_file_get_parent(f)); }
static File at_path(const Str &p) { return own(g_file_new_for_path(p.c_str())); }
static Str uri(GFile *f) { return take(g_file_get_uri(f)); }
static Str path(GFile *f) { return take(g_file_get_path(f)); }
static Files files_of(const Strs &uris) { Files v; for (auto &u : uris) v.push_back(own(g_file_new_for_uri(u.c_str()))); return v; }
static Strs uris_of(const Files &files) { Strs v; for (auto &f : files) v.push_back(uri(f)); return v; }
static bool in_folder(GFile *f, GFile *folder) { File p = parent_of(f); return p && g_file_equal(p, folder); }

bool exists(GFile *f)
{
    try { query(f, "standard::type"); return true; }
    catch (const Trouble &e) { return !is_err(e, { G_IO_ERROR_NOT_FOUND }); }
}
bool is_dir(GFile *f) { return g_file_query_file_type(f, NOFOLLOW, nullptr) == G_FILE_TYPE_DIRECTORY; }

std::pair<Str, Str> split_ext(const Str &name, bool folder)
{
    if (folder) return { name, "" };
    auto [base, ext] = ::split_ext(name);
    if (base.ends_with(".tar")) { base.resize(base.size() - 4); ext = ".tar" + ext; }
    return { base, ext };
}

/* "Report copy 2" is a copy of "Report": the regular expression ^(.*) copy(?: \d+)?$, by hand because names need not be UTF-8. */
static Str uncopied(const Str &base)
{
    size_t p = base.rfind(" copy");
    if (p == Str::npos || base.find('\n') < p) return base;
    Str rest = base.substr(p + 5);
    if (rest.ends_with("\n")) rest.pop_back();
    if (!rest.empty()) {
        if (rest[0] != ' ' || rest.size() < 2 || !g_utf8_validate(rest.c_str(), (gssize)rest.size(), nullptr)) return base;
        for (gunichar c : chars(rest.substr(1))) if (!g_unichar_isdigit(c)) return base;
    }
    return base.substr(0, p);
}

File free_name(GFile *folder, const Str &name, bool copy, bool is_folder)
{
    auto [base, ext] = split_ext(name, is_folder);
    if (copy) base = uncopied(base) + " copy";
    for (int n = 1;; n++) {
        File f = child(folder, (n == 1 ? base : base + " " + std::to_string(n)) + ext);
        if (!exists(f)) return f;
    }
}

Shows *Owner::shows() const { return dynamic_cast<Shows *>(Win::of(w.p)); }

/* ---- undo ---- */
History history;
void History::push(const Str &title, Fn undo, Fn redo, bool keep)
{
    undos.push_back({ title, std::move(undo), std::move(redo) });
    if (undos.size() > 50) undos.erase(undos.begin(), undos.end() - 50);
    if (!keep) redos.clear();
    tell();
}
void History::tell() { for (auto &fn : Vec<Fn>(listeners)) fn(); }
void History::undo()
{
    if (undos.empty()) return;
    Step s = undos.back(); undos.pop_back();
    if (s.redo) redos.push_back(s);
    tell(); s.undo();
}
void History::redo()
{
    if (redos.empty()) return;
    Step s = redos.back(); redos.pop_back();
    undos.push_back(s);
    tell(); s.redo();
}

/* ---- the progress window: one window, a row for each running job ---- */
struct Row { GtkWidget *w, *bar, *detail; };
struct Progress {
    GtkWidget *w, *box;
    static Progress &get() { static Progress *it = new Progress; return *it; }
    Progress()
    {
        w = mk(GTK_TYPE_WINDOW, { { "title", "Copy" }, { "resizable", false }, { "type-hint", GDK_WINDOW_TYPE_HINT_DIALOG } });
        gtk_window_set_position(GTK_WINDOW(w), GTK_WIN_POS_CENTER);
        box = vbox({}, { .spacing = 0 });
        gtk_widget_set_size_request(box, 430, -1);
        gtk_container_add(GTK_CONTAINER(w), box);
        gtk_window_set_focus_on_map(GTK_WINDOW(w), false);
        on(w, "delete-event", [this] { gtk_widget_hide(w); return true; });
    }
    Row *row(Job *job)
    {
        GtkWidget *r = hbox({}, { .spacing = 14, .margin = 14 });
        GtkWidget *icon = themed_icon(job->verb == "Deleting" ? "edit-delete-aqua" : "folder", 40); gtk_widget_set_valign(icon, GTK_ALIGN_START);
        GtkWidget *title = label(job->title, "", { .ellipsize = PANGO_ELLIPSIZE_END }), *bar = gtk_progress_bar_new(), *detail = label("Preparing…", "aqua-small", { .ellipsize = PANGO_ELLIPSIZE_MIDDLE });
        pack(r, icon);
        pack(r, vbox({ title, bar, detail }, { .spacing = 5 }), true);
        GtkWidget *stop = button("Stop", [job = Keep<Job>(job)] { job->stop(); }); gtk_widget_set_valign(stop, GTK_ALIGN_CENTER);
        pack(r, stop);
        pack(box, r);
        gtk_window_set_title(GTK_WINDOW(w), job->verb.c_str());
        gtk_widget_show_all(w);
        return new Row{ r, bar, detail };
    }
    void drop(Row *r)
    {
        gtk_container_remove(GTK_CONTAINER(box), r->w);
        delete r;
        if (children(box).empty()) gtk_widget_hide(w); else gtk_window_resize(GTK_WINDOW(w), 1, 1);
    }
};

/* ---- jobs ---- */
Vec<Keep<Job>> running;
GtkWidget *(*alert_)(Parent parent, View text, View detail, AlertLook o, std::function<void(Str)> done) = ::alert;

Job::Job(const Str &t, const Str &v, Work w, Owner p, Work d) : title(t), verb(v), parent(std::move(p)), cancel(own(g_cancellable_new())), work(std::move(w)), done(std::move(d)), started(::monotonic())
{
    running.push_back(this);
    tick = after(120, [this] { return show(); });
    ::thread([me = Keep<Job>(this)] { me->run(); });
}

/* --- in the thread */
void Job::run()
{
    std::optional<Trouble> err;
    try { work(this); }
    catch (const Stop &) {}
    catch (const Trouble &e) { if (!cancelled(e)) err = e; }
    catch (const std::exception &e) { complain("in a file operation", e.what()); err = Trouble(Str("Unexpected problem: ") + e.what(), G_IO_ERROR_FAILED, G_IO_ERROR); }        // a crash here must still be reported
    ::idle([me = Keep<Job>(this), err] { me->finish(err); });
}

void Job::check() { if (g_cancellable_is_cancelled(cancel)) throw Stop(); }
void Job::now(const Str &name) { std::lock_guard<std::mutex> l(lock); current = name; }

Str Job::ask(const std::function<void(std::function<void(Str)>)> &fn)
{
    struct Box { std::mutex m; std::condition_variable c; std::optional<Str> v; };
    auto box = std::make_shared<Box>();
    auto answer = [box](Str v) { std::lock_guard<std::mutex> l(box->m); if (!box->v) box->v = std::move(v); box->c.notify_all(); };
    double t = ::monotonic();
    asking = true;
    ::idle([fn, answer] { fn(answer); });
    std::unique_lock<std::mutex> l(box->m);
    box->c.wait(l, [&] { return box->v.has_value(); });
    asking = false; started = started + (::monotonic() - t);            // thinking is not working time
    return *box->v;
}

void Job::came(GFile *src, GFile *dst, Mark mark) { arrived.push_back(File(dst)); log.push_back({ File(src), File(dst), mark }); }

void Job::problem(const Str &text, const Str &detail, bool many)
{
    if (has(policy, "skip-errors")) { errors.push_back(text); return; }
    Strs b = many ? Strs{ "Stop", "Skip All", "Skip" } : Strs{ "Stop", "Skip" };
    Str r = ask([=, me = Keep<Job>(this)](std::function<void(Str)> ans) { alert_(me->window(), text, detail, { .buttons = b, .icon = "dialog-warning-aqua" }, ans); });
    if (r == "Stop" || r.empty()) throw Stop();
    if (r == "Skip All") policy += " skip-errors";
    errors.push_back(text);
}

/* --- on the main loop */
Parent Job::window() const { return parent.w && gtk_widget_get_visible(GTK_WIDGET(parent.w.p)) && !parent.is_desktop() ? parent.w.p : nullptr; }
void Job::stop() { g_cancellable_cancel(cancel); }

bool Job::show()
{
    if (asking || (!row && ::monotonic() - started < .8)) return true;
    if (!row) row = Progress::get().row(this);
    auto *bar = GTK_PROGRESS_BAR(row->bar);
    Str what;
    { std::lock_guard<std::mutex> l(lock); what = current; }
    if (int64_t all = total) {
        double frac = all > 0 ? std::min(1., (double)bytes / (double)all) : 0;
        gtk_progress_bar_set_fraction(bar, frac);
        double t = ::monotonic() - started;
        Str eta;
        if (frac > .02 && t > 3) {
            double left = t / frac - t;
            eta = fmt(" — about %s left", left > 55 ? plural((int64_t)std::floor(left / 60) + 1, "minute") : plural(std::max<int64_t>(5, (int64_t)(std::floor(left / 5) + 1) * 5), "second"));
        }
        set_label(row->detail, fmt("%s of %s%s", human_size((double)bytes), human_size((double)all), eta));
    } else if (items) { gtk_progress_bar_set_fraction(bar, std::min(1., (double)count / (double)items)); set_label(row->detail, what); }
    else { gtk_progress_bar_pulse(bar); set_label(row->detail, what.empty() ? "Preparing…" : what); }
    return true;
}

void Job::finish(const std::optional<Trouble> &err)
{
    ::stop(tick);
    std::erase_if(running, [this](auto &j) { return j.p == this; });
    if (row) { Progress::get().drop(row); row = nullptr; }
    if (err) alert_(window(), "The operation could not be completed.", err->what(), { .icon = "dialog-warning-aqua" }, nullptr);
    if (done) done(this);
}

/* ---- copying and moving ---- */
static int64_t measure(Job *job, const Files &files)
{
    int64_t total = 0;
    for (auto &f : files) {
        Files stack{ f };
        while (!stack.empty()) {
            job->check();
            File x = stack.back(); stack.pop_back();
            Ref<GFileInfo> i;
            try { i = query(x, Q, job->cancel); } catch (const Trouble &e) { if (cancelled(e)) throw; continue; }
            job->items++;
            if (g_file_info_get_file_type(i) == G_FILE_TYPE_DIRECTORY) {
                try { each_child(x, Q, job->cancel, [&](GFileInfo *c) { stack.push_back(child(x, g_file_info_get_name(c))); }); }
                catch (const Trouble &e) { if (cancelled(e)) throw; }
            } else total += g_file_info_get_size(i);
        }
    }
    return total;
}

static void check_space(Job *job, GFile *dest, int64_t need)
{
    const char *FREE = "filesystem::free";
    auto i = own(g_file_query_filesystem_info(dest, FREE, job->cancel, nullptr));
    if (!i || !g_file_info_has_attribute(i, FREE)) return;
    uint64_t room = g_file_info_get_attribute_uint64(i, FREE);
    if ((uint64_t)need > room) io_error(fmt("There is not enough room: %s are needed and %s are free.", human_size((double)need), human_size((double)room)), G_IO_ERROR_NO_SPACE);
}

static bool can_trash_(GFile *f)
{
    try { return g_file_info_get_attribute_boolean(query(f, "access::can-trash"), "access::can-trash"); } catch (const Trouble &) { return false; }
}
bool (*can_trash)(GFile *f) = can_trash_;
gboolean (*trash_file)(GFile *f, GCancellable *c, GError **e) = g_file_trash;

/* What to do about a name that is taken: "replace" (which is also merging), "keep" or "skip". */
static Str conflict(Job *job, GFile *src, GFile *dst, bool many)
{
    for (auto *p : { "replace", "keep", "skip" }) if (has(job->policy, Str(p) + "-all")) return p;
    bool folders = is_dir(src) && is_dir(dst);
    auto when = [](GFile *f) -> Str {
        try {
            auto i = query(f, "time::modified,standard::size");
            return model::date_text(g_file_info_get_attribute_uint64(i, "time::modified")) + (is_dir(f) ? "" : ", " + human_size((double)g_file_info_get_size(i)));
        } catch (const Trouble &) { return "unknown"; }
    };
    Str detail = "New: " + when(src);
    detail += "\nExisting: " + when(dst);
    if (folders) detail = "Merging adds the new items to the folder that is already there.\n\n" + detail;
    else detail += Str("\n\n") + (can_trash(dst) ? "Replace puts the existing one in the Trash." : "There is no Trash here, so Replace deletes the existing one for good.");
    Str doit = folders ? "Merge" : "Replace", text = fmt("An item named “%s” already exists in this location.", name_of(dst));
    auto every = std::make_shared<bool>(false);
    Str b = job->ask([=, me = Keep<Job>(job)](std::function<void(Str)> ans) {
        Ref<GtkWidget> box(gtk_check_button_new_with_label("Do this for every item that is already there"));
        alert_(me->window(), text, detail, { .buttons = { "Stop", "Skip", "Keep Both", doit }, .def = "Keep Both", .extra = many ? box.p : nullptr },
               [=](Str b) { *every = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(box.p)); ans(b); });
    });
    if (b == "Stop" || b.empty()) throw Stop();
    Str word = b == "Skip" ? "skip" : b == "Keep Both" ? "keep" : "replace";
    if (*every) job->policy += " " + word + "-all";
    return word;
}

Str explain(const Trouble &e)
{
    if (is_err(e, { G_IO_ERROR_PERMISSION_DENIED })) return "You do not have permission to change this location.";
    if (is_err(e, { G_IO_ERROR_READ_ONLY })) return "The disk is read-only.";
    if (is_err(e, { G_IO_ERROR_NO_SPACE })) return "The disk is full.";
    return e.what();
}

static bool failed(Job *job, GFile *src, const Trouble &e, bool many)
{
    if (cancelled(e)) throw Stop();
    job->problem(fmt("“%s” could not be %s.", name_of(src), job->verb == "Moving" ? "moved" : "copied"), explain(e), many);
    return false;
}

static bool replace(Job *job, GFile *src, GFile *dst, bool move, bool many);

/* Copy or move one item. True if everything in it arrived. top: undoing the job has to know about it by itself. */
static bool transfer(Job *job, GFile *src, File dst, bool move, bool many, bool top = true)
{
    job->check();
    job->now(name_of(src));
    bool merge = false;
    if (exists(dst)) {
        Str what = conflict(job, src, dst, many);
        if (what == "skip") return false;
        if (what == "keep") dst = free_name(parent_of(dst), name_of(dst), false, is_dir(src));
        else if (is_dir(src) && is_dir(dst)) merge = true;
        else return replace(job, src, dst, move, many);
    }
    bool folder = is_dir(src);
    if (move && !merge) {
        try {
            move_file(src, dst, HERE, job->cancel);
            if (top) job->came(src, dst);
            job->count++;
            return true;
        } catch (const Trouble &e) { if (!is_err(e, { G_IO_ERROR_NOT_SUPPORTED, G_IO_ERROR_WOULD_RECURSE, G_IO_ERROR_WOULD_MERGE })) return failed(job, src, e, many); }
    }
    if (!folder) {
        try { copy_file(job, src, dst, LINKS); }
        catch (const Trouble &e) {
            if (!is_err(e, { G_IO_ERROR_EXISTS })) g_file_delete(dst, nullptr, nullptr);         // never leave half a file behind
            return failed(job, src, e, many);
        }
        job->count++;
        if (move) try { delete_file(src, job->cancel); } catch (const Trouble &e) { return failed(job, src, e, many); }
        if (top) job->came(src, dst);
        return true;
    }
    Strs kids;
    try {
        if (!merge) { Err e; g_file_make_directory(dst, job->cancel, &e); e.raise(); }
        each_child(src, "standard::name", job->cancel, [&](GFileInfo *i) { kids.push_back(g_file_info_get_name(i)); });
    } catch (const Trouble &e) { return failed(job, src, e, many); }
    std::sort(kids.begin(), kids.end());                     // the order a folder lists them in is chance: ask about them by name
    if (top) { if (merge) job->arrived.push_back(dst); else job->came(src, dst); }
    bool ok = true;
    for (auto &n : kids) ok = transfer(job, child(src, n), child(dst, n), move, true, merge && top) && ok;
    if (!merge) g_file_copy_attributes(src, dst, LINKS, job->cancel, nullptr);
    if (move && ok) {
        try { delete_file(src, job->cancel); } catch (const Trouble &e) { return failed(job, src, e, many); }           // only works once it is empty
        if (merge) job->emptied.push_back(File(src));
    }
    return ok;
}

Mark ident(GFile *f)
{
    Str p = path(f);
    struct stat s;
    if (p.empty() || lstat(p.c_str(), &s)) return {};
    return std::pair(s.st_dev, s.st_ino);
}

static bool overwrite(Job *job, GFile *src, GFile *dst, bool move, bool many)
{
    struct Count { Job *job; ~Count() { job->count++; } } counted{ job };
    try {
        if (move) {
            try { move_file(src, dst, HERE + OVER, job->cancel); job->arrived.push_back(File(dst)); return true; }
            catch (const Trouble &e) { if (!is_err(e, { G_IO_ERROR_NOT_SUPPORTED, G_IO_ERROR_WOULD_RECURSE, G_IO_ERROR_WOULD_MERGE })) throw; }
        }
        copy_file(job, src, dst, LINKS + OVER);
        if (move) delete_file(src, job->cancel);
    } catch (const Trouble &e) { return failed(job, src, e, many); }
    job->arrived.push_back(File(dst));
    return true;
}

/* Delete f and everything in it, without following links or crossing onto another disk. */
static void remove_tree(Job *job, GFile *f, const char *fs = nullptr)
{
    job->check();
    job->now(name_of(f));
    auto i = query(f, Q, job->cancel);
    const char *id = g_file_info_get_attribute_string(i, "id::filesystem");
    if (g_file_info_get_file_type(i) == G_FILE_TYPE_DIRECTORY && scheme(uri(f)) != "trash") {
        if (fs && *fs && g_strcmp0(id, fs)) io_error(fmt("“%s” is another disk, so it was left alone.", name_of(f)), G_IO_ERROR_BUSY);
        Strs kids;
        each_child(f, "standard::name", job->cancel, [&](GFileInfo *c) { kids.push_back(g_file_info_get_name(c)); });
        for (auto &n : kids) remove_tree(job, child(f, n), id);
    }
    delete_file(f, job->cancel);
    job->count++;
}

static bool bring_back(Job *job, const Found &found, GFile *f)
{
    if (!transfer(job, found.item, File(f), true, true)) return false;
    ::unlink(found.note.c_str());
    return true;
}

/* Put src where dst is. The new one arrives under a name of its own first and the old one then goes
 * to the Trash, so that both are safe whatever happens. Without a Trash the old one is overwritten. */
static bool replace(Job *job, GFile *src, GFile *dst, bool move, bool many)
{
    if (!(can_trash(dst) && ident(dst)) && !is_dir(src) && !is_dir(dst)) return overwrite(job, src, dst, move, many);
    File fresh = free_name(parent_of(dst), name_of(dst), false, is_dir(src));
    Mark mark = ident(dst);
    bool ok = transfer(job, src, fresh, move, many, false);
    if (!ok && !is_dir(fresh)) return false;                            // for a folder, the person chose to go on without some of it
    try {
        to_trash(dst, job->cancel);
        try { move_file(fresh, dst, HERE, nullptr); }
        catch (const Trouble &) {
            if (auto old = in_trash(dst, mark)) bring_back(job, *old, dst);
            throw;
        }
    } catch (const Trouble &first) {
        Trouble e = first;
        if (is_err(e, { G_IO_ERROR_NOT_SUPPORTED }) && !is_dir(fresh) && !is_dir(dst) && exists(dst)) {          // no Trash here after all
            try { move_file(fresh, dst, LINKS + OVER, nullptr); job->arrived.push_back(File(dst)); return true; }
            catch (const Trouble &x) { e = x; }
        }
        try { if (move) move_file(fresh, src, LINKS, nullptr); else remove_tree(job, fresh); } catch (const Trouble &) {}
        return failed(job, src, e, many);
    }
    job->came(src, dst, mark);
    return ok;
}

bool within(GFile *f, GFile *folder) { return g_file_equal(f, folder) || g_file_has_prefix(f, folder); }

using Pairs = Vec<std::pair<File, File>>;
struct Was { Vec<Log> log; Files emptied; };

static Keep<Job> move_back(const Pairs &pairs, Owner parent)
{
    return new Job("Putting back " + plural((int64_t)pairs.size(), "item"), "Moving", [=](Job *job) {
        for (auto &[a, b] : pairs) if (exists(b)) transfer(job, b, a, true, pairs.size() > 1);
    }, parent);
}

static bool put_there(Job *job, GFile *a, GFile *b, bool many)          // _return
{
    File p = parent_of(b);
    if (p && !exists(p)) make_folders(p, job->cancel);
    return transfer(job, a, File(b), true, many);
}

/* Undo of a job that replaced or merged something: the new items leave, and the old ones come back out of the Trash. */
static Keep<Job> take_back(std::shared_ptr<Was> was, bool moved, Owner parent)
{
    return new Job(Str("Undoing the ") + (moved ? "move" : "copy"), "Moving", [=](Job *job) {
        bool many = was->log.size() > 1;
        for (size_t i = was->emptied.size(); i--;) if (!exists(was->emptied[i])) make_folders(was->emptied[i], job->cancel);
        for (size_t i = was->log.size(); i--;) {
            auto &[a, b, mark] = was->log[i];
            job->check();
            std::optional<Found> old;
            if (mark) {
                old = in_trash(b, mark);
                if (!old) { job->problem(fmt("The “%s” that was replaced is no longer in the Trash.", name_of(b)), "The new one was left where it is.", many); continue; }
            }
            if (exists(b)) {
                if (moved) { if (!put_there(job, b, a, true)) continue; }
                else try { to_trash(b, job->cancel); }
                catch (const Trouble &e) { job->problem(fmt("“%s” could not be moved to the Trash.", name_of(b)), explain(e), many); continue; }
            }
            if (old) bring_back(job, *old, b);
        }
    }, parent);
}

/* Redo of the same. */
static Keep<Job> again(std::shared_ptr<Was> was, bool moved, Owner parent)
{
    return new Job(moved ? "Moving again" : "Copying again", moved ? "Moving" : "Copying", [=](Job *job) {
        job->policy = "replace-all";
        for (auto &l : was->log) transfer(job, l.src, l.dst, moved, was->log.size() > 1);
        for (auto &f : was->emptied) g_file_delete(f, job->cancel, nullptr);                // an error: something else is in it by now
    }, parent, [=](Job *job) { was->log = job->log; });                 // the Trash holds other copies now
}

Keep<Job> copy_or_move(const Strs &uris, const Str &dest_uri, bool move, Owner parent, Done done, bool record)
{
    File dest = file_for(dest_uri);
    Files srcs = files_of(uris);
    for (auto &s : srcs) if (within(dest, s) && !(!move && in_folder(s, dest))) { alert_(parent.dialog(), fmt("“%s” cannot be put inside itself.", name_of(s)), "", {}, nullptr); return nullptr; }
    if (move) std::erase_if(srcs, [&](auto &s) { return in_folder(s, dest); });
    if (srcs.empty()) return nullptr;
    auto disk = [](GFile *f, GFileQueryInfoFlags how, GCancellable *c) -> std::optional<Str> {
        auto i = own(g_file_query_info(f, "id::filesystem", how, c, nullptr));
        const char *s = i ? g_file_info_get_attribute_string(i, "id::filesystem") : nullptr;
        return s ? std::optional<Str>(s) : std::nullopt;
    };
    auto work = [=](Job *job) {
        auto fs = disk(dest, FOLLOW, job->cancel);
        Files heavy;
        for (auto &s : srcs) if (!move || !fs || disk(s, NOFOLLOW, job->cancel) != fs) heavy.push_back(s);
        int64_t need = measure(job, heavy);
        if (need) check_space(job, dest, need);
        job->total = need;
        for (auto &s : srcs) {
            Str name = take(g_file_get_basename(s));
            if (scheme(uri(s)) != "file") try { name = g_file_info_get_display_name(query(s, "standard::display-name", nullptr, FOLLOW)); } catch (const Trouble &) {}          // trash and network names can be escaped
            File d = in_folder(s, dest) ? free_name(dest, name, true, is_dir(s)) : child(dest, name);
            transfer(job, s, d, move, srcs.size() > 1);
        }
    };
    auto finished = [=](Job *job) {
        if (record && !job->log.empty()) {
            Str title = Str(move ? "Move of " : "Copy of ") + (job->log.size() > 1 ? plural((int64_t)job->log.size(), "Item") : fmt("“%s”", name_of(job->log[0].src)));
            bool replaced = false;                                      // something was replaced or merged
            for (auto &l : job->log) replaced |= l.mark || !in_folder(l.dst, dest);
            if (replaced) {
                auto was = std::make_shared<Was>(Was{ job->log, job->emptied });
                history.push(title, [=] { take_back(was, move, parent); }, [=] { again(was, move, parent); });
            } else {
                Pairs pairs;
                Strs from, to;
                for (auto &l : job->log) { pairs.emplace_back(l.src, l.dst); from.push_back(uri(l.src)); to.push_back(uri(l.dst)); }
                if (move) history.push(title, [=] { move_back(pairs, parent); }, [=] { copy_or_move(from, dest_uri, true, parent, nullptr, false); });
                else history.push(title, [=] { trash(to, parent, nullptr, false); }, [=] { copy_or_move(uris, dest_uri, false, parent, nullptr, false); });
            }
        }
        if (done) { Files here; for (auto &b : job->arrived) if (in_folder(b, dest)) here.push_back(b); done(here); }
    };
    Str what = srcs.size() > 1 ? plural((int64_t)srcs.size(), "item") : fmt("“%s”", name_of(srcs[0]));
    return new Job(fmt("%s %s to “%s”", move ? "Moving" : "Copying", what, uri(dest) != "file:///" ? name_of(dest) : "/"), move ? "Moving" : "Copying", work, parent, finished);
}

void link(const Strs &uris, const Str &dest_uri, Owner parent, Done done)
{
    File dest = file_for(dest_uri);
    Files made;
    for (auto &s : files_of(uris)) {
        Str p = path(s);
        if (p.empty()) continue;
        auto [base, ext] = split_ext(name_of(s), is_dir(s));
        File d = child(dest, take(g_file_get_basename(s)));
        if (exists(d)) d = free_name(dest, base + " alias" + ext, false, is_dir(s));
        Err e;
        if (g_file_make_symbolic_link(d, p.c_str(), nullptr, &e)) made.push_back(d);
        else { alert_(parent.parent(), "The alias could not be made.", explain(Trouble(e.text(), e.e->code, e.e->domain)), {}, nullptr); break; }
    }
    if (!made.empty()) history.push("Make Alias", [=] { trash(uris_of(made), parent, nullptr, false); }, [=] { link(uris, dest_uri, parent); });
    if (done) done(made);
}

/* ---- trash and delete ---- */
static Keep<Job> put_back_paths(const Strs &uris, Owner parent);

Keep<Job> trash(const Strs &uris, Owner parent, std::function<void(const Strs &)> done, bool record)
{
    Files files = files_of(uris);
    File home = at_path(::home());
    for (auto &f : files) if (within(home, f)) { alert_(parent.parent(), fmt("“%s” cannot be moved to the Trash.", name_of(f)), "It contains your home folder.", {}, nullptr); return nullptr; }
    struct Did { Strs gone; Files stuck; };
    auto did = std::make_shared<Did>();
    auto work = [=](Job *job) {
        job->items = (int64_t)files.size();
        for (auto &f : files) {
            job->check(); job->now(name_of(f));
            try { to_trash(f, job->cancel); did->gone.push_back(uri(f)); }
            catch (const Trouble &e) {
                if (is_err(e, { G_IO_ERROR_NOT_SUPPORTED })) did->stuck.push_back(f);
                else job->problem(fmt("“%s” could not be moved to the Trash.", name_of(f)), explain(e), files.size() > 1);
            }
            job->count++;
        }
    };
    auto finished = [=](Job *) {
        if (!did->gone.empty() && record) history.push("Move to Trash", [=] { put_back_paths(did->gone, parent); }, [=] { trash(did->gone, parent, nullptr, false); });
        if (!did->stuck.empty()) {
            Str what = did->stuck.size() == 1 ? fmt("“%s”", name_of(did->stuck[0])) : fmt("%d items", did->stuck.size());
            alert_(parent.parent(), what + " cannot be moved to the Trash. Delete immediately?", "This disk has no Trash. You cannot undo this.", { .buttons = { "Delete", "Cancel" } },
                   [=](Str b) { if (b == "Delete") remove(uris_of(did->stuck), parent); });
        }
        if (done) done(did->gone);
    };
    return new Job(fmt("Moving %s to the Trash", plural((int64_t)files.size(), "item")), "Trash", work, parent, finished);
}

Keep<Job> remove(const Strs &uris, Owner parent, std::function<void()> done)
{
    Files files = files_of(uris);
    File home = at_path(::home());
    for (auto &f : files) if (scheme(uri(f)) == "file" && within(home, f)) { alert_(parent.parent(), fmt("“%s” cannot be deleted.", name_of(f)), "It contains your home folder.", {}, nullptr); return nullptr; }
    return new Job("Deleting " + plural((int64_t)files.size(), "item"), "Deleting", [=](Job *job) {
        for (auto &f : files) {
            try { remove_tree(job, f); }
            catch (const Trouble &e) {
                if (cancelled(e)) throw Stop();
                job->problem(fmt("“%s” could not be deleted completely.", name_of(f)), explain(e), files.size() > 1);
            }
        }
    }, parent, [=](Job *) { if (done) done(); });
}

void ask_delete(const Strs &uris, Owner parent, std::function<void()> done)
{
    if (!conf.flag("finder", "confirm_delete")) { remove(uris, parent, done); return; }
    Str what = uris.size() == 1 ? fmt("“%s”", name_of(files_of(uris)[0])) : fmt("these %d items", uris.size());
    alert_(parent.dialog(), fmt("Are you sure you want to delete %s?", what), "Deleted items do not go to the Trash. You cannot undo this action.", { .buttons = { "Delete", "Cancel" } },
           [=](Str b) { if (b == "Delete") remove(uris, parent, done); });
}

Vec<Trashed> trash_entries()
{
    Vec<Trashed> out;
    auto t = own(g_file_new_for_uri("trash:///"));
    try {
        each_child(t, "standard::name,trash::orig-path,trash::deletion-date", nullptr, [&](GFileInfo *i) {
            const char *orig = g_file_info_get_attribute_byte_string(i, "trash::orig-path"), *date = g_file_info_get_attribute_string(i, "trash::deletion-date");
            out.push_back({ child(t, g_file_info_get_name(i)), orig ? orig : "", date ? date : "" });
        }, FOLLOW);
    } catch (const Trouble &) {}
    return out;
}

static bool is_mount(const Str &p)                                      // os.path.ismount
{
    struct stat a, b;
    if (lstat(p.c_str(), &a) || S_ISLNK(a.st_mode) || lstat(real_path(path_join(p, "..")).c_str(), &b)) return false;
    return a.st_dev != b.st_dev || a.st_ino == b.st_ino;
}

/* Where the Trash of the disk f is on may keep its things: in the home folder or at the top of the disk. */
static Strs trash_folders(GFile *f)
{
    Str top = real_path(dir_name(path(f)));
    while (!is_mount(top)) top = dir_name(top);
    return { path_join(user_data(), "Trash"), path_join(top, ".Trash", fmt("%d", getuid())), path_join(top, fmt(".Trash-%d", getuid())) };
}

/* The item in the Trash that used to be f, told from others of that name by its mark, and the note beside it.
 * This looks at the disk, as trash:/// can take a while to list something new. */
std::optional<Found> in_trash(GFile *f, const Mark &mark)
{
    if (!mark) return {};
    Str base = take(g_file_get_basename(f));
    for (auto &d : trash_folders(f)) {
        Strs names;
        DIR *dir = opendir(path_join(d, "files").c_str());
        if (!dir) continue;
        errno = 0;
        while (struct dirent *e = readdir(dir)) { if (e->d_ino == mark->second && strcmp(e->d_name, ".") && strcmp(e->d_name, "..")) names.push_back(e->d_name); errno = 0; }
        int err = errno;
        closedir(dir);
        if (err) continue;
        for (auto &n : names) {
            File t = at_path(path_join(d, "files", n));
            Str note = path_join(d, "info", n + ".trashinfo");
            GKeyFile *k = g_key_file_new();
            char *was = g_key_file_load_from_file(k, note.c_str(), G_KEY_FILE_NONE, nullptr) ? g_key_file_get_value(k, "Trash Info", "Path", nullptr) : nullptr;
            g_key_file_unref(k);
            if (!was) continue;
            Str from = take(was);
            if (ident(t) == mark && base_name(unquote(from)) == base) return Found{ t, note };
        }
    }
    return {};
}

/* Undo of a move to the Trash. The Trash can take a moment to list something new. */
static Keep<Job> put_back_paths(const Strs &uris, Owner parent)
{
    std::set<Str> want;
    for (auto &f : files_of(uris)) want.insert(path(f));
    return new Job("Putting back " + plural((int64_t)want.size(), "item"), "Moving", [=](Job *job) {
        Vec<Trashed> best;
        double end = monotonic() + 4;
        while (true) {
            for (auto &t : trash_entries()) {
                if (!want.contains(t.orig)) continue;
                auto b = std::find_if(best.begin(), best.end(), [&](auto &x) { return x.orig == t.orig; });
                if (b == best.end()) best.push_back(t); else if (t.date > b->date) *b = t;
            }
            if (best.size() == want.size() || monotonic() > end) break;
            job->check(); g_usleep(150000);
        }
        for (auto &t : best) put_there(job, t.file, at_path(t.orig), want.size() > 1);
        if (best.size() < want.size()) {
            Strs lost;
            for (auto &w : want) if (lost.size() < 5 && std::none_of(best.begin(), best.end(), [&](auto &x) { return x.orig == w; })) lost.push_back(w);
            job->problem("Some items are no longer in the Trash.", join("\n", lost), false);
        }
    }, parent);
}

Keep<Job> put_back(const Pairs &pairs, Owner parent, std::function<void()> done)
{
    return new Job("Putting back " + plural((int64_t)pairs.size(), "item"), "Moving", [=](Job *job) { for (auto &[a, b] : pairs) put_there(job, a, b, pairs.size() > 1); }, parent, [=](Job *) { if (done) done(); });
}

void restore(const model::List &items, Owner parent)
{
    Pairs pairs;
    for (auto &i : items) {
        const char *o = i->info ? g_file_info_get_attribute_byte_string(i->info, "trash::orig-path") : nullptr;
        if (o && *o) pairs.emplace_back(i->file, at_path(o));
    }
    if (!pairs.empty()) put_back(pairs, parent);
}

void empty_trash(Owner parent, bool ask, std::function<void()> done)
{
    Files items;
    for (auto &t : trash_entries()) items.push_back(t.file);
    if (items.empty()) { if (done) done(); return; }
    auto go = [=](Str b) {
        if (b != "Empty Trash" && b != "Empty") { if (done) done(); return; }
        new Job("Emptying the Trash", "Deleting", [=](Job *job) {
            job->items = (int64_t)items.size();
            for (auto &f : items) {
                job->check(); job->now(name_of(f));
                try { delete_file(f, job->cancel); }
                catch (const Trouble &e) {
                    if (cancelled(e)) throw Stop();
                    job->problem(fmt("“%s” could not be deleted.", name_of(f)), explain(e), items.size() > 1);
                }
                job->count++;
            }
        }, parent, [=](Job *) { if (done) done(); });
    };
    if (ask && conf.flag("finder", "confirm_trash"))
        alert_(parent.dialog(), "Are you sure you want to remove the items in the Trash permanently?", plural((int64_t)items.size(), "item") + " will be deleted. You cannot undo this action.",
               { .buttons = { "Cancel", "Empty Trash" }, .icon = "user-trash-full", .def = "Cancel" }, go);
    else go("Empty");
}

/* ---- small changes, done at once ---- */
File new_folder(const Str &where, Owner parent, const Str &name)
{
    File f = free_name(file_for(where), name, false, true);
    try { Err e; g_file_make_directory(f, nullptr, &e); e.raise(); }
    catch (const Trouble &e) { alert_(parent.parent(), "A folder could not be made here.", explain(e), {}, nullptr); return nullptr; }
    history.push("New Folder", [=] {
        try { delete_file(f, nullptr); }                                // refuses if something was put inside
        catch (const Trouble &e) { alert_(nullptr, fmt("“%s” could not be removed.", name_of(f)), explain(e), {}, nullptr); }
    }, [=] { new_folder(where, parent, name); });
    return f;
}

File new_file(const Str &where, const Str &pattern, Owner parent)
{
    File d = file_for(where), f;
    try {
        Err e;
        if (!pattern.empty()) {
            f = free_name(d, base_name(pattern));
            g_file_copy(at_path(pattern), f, G_FILE_COPY_TARGET_DEFAULT_PERMS, nullptr, nullptr, nullptr, &e);
        } else {
            f = free_name(d, "untitled.txt");
            auto out = own(g_file_create(f, G_FILE_CREATE_NONE, nullptr, &e));
            if (out) g_output_stream_close(G_OUTPUT_STREAM(out.p), nullptr, &e);
        }
        e.raise();
    } catch (const Trouble &e) { alert_(parent.parent(), "The document could not be made here.", explain(e), {}, nullptr); return nullptr; }
    history.push("New Document", [=] { trash({ uri(f) }, parent, nullptr, false); });
    return f;
}

File rename(GFile *file, const Str &fresh, Owner parent, bool record)
{
    File f(file);
    Str old = name_of(f);
    if (fresh == old || fresh.empty()) return nullptr;
    if (has(fresh, "/") || fresh == "." || fresh == "..") { alert_(parent.parent(), fmt("The name “%s” cannot be used.", fresh), "Names cannot contain a slash.", {}, nullptr); return nullptr; }
    File p = parent_of(f);
    if (p && exists(child(p, fresh))) { alert_(parent.parent(), fmt("The name “%s” is already taken.", fresh), "Please choose a different name.", {}, nullptr); return nullptr; }
    Err e;
    File r = own(g_file_set_display_name(f, fresh.c_str(), nullptr, &e));
    if (!r) { alert_(parent.parent(), fmt("“%s” could not be renamed.", old), explain(Trouble(e.text(), e.e->code, e.e->domain)), {}, nullptr); return nullptr; }
    if (record) history.push("Rename", [=] { rename(r, old, parent, false); }, [=] { rename(f, fresh, parent, false); });
    return r;
}

/* ---- archives ---- */
bool is_archive(View ctype)
{
    static const std::set<Str, std::less<>> ARCHIVES{
        "application/zip", "application/x-tar", "application/x-compressed-tar", "application/gzip", "application/x-gzip", "application/x-bzip2", "application/x-bzip", "application/x-bzip-compressed-tar",
        "application/x-bzip2-compressed-tar", "application/x-xz", "application/x-xz-compressed-tar", "application/zstd", "application/x-zstd-compressed-tar", "application/x-7z-compressed", "application/vnd.rar",
        "application/x-rar", "application/x-cpio", "application/vnd.debian.binary-package", "application/x-deb", "application/x-iso9660-image", "application/x-java-archive", "application/x-lzma-compressed-tar" };
    return ARCHIVES.contains(ctype);
}

/* Select the new files in the window they were made from. */
static void shown(const Strs &uris, const Owner &parent) { if (Shows *s = parent.shows()) s->select_later(uris); }

/* What a command says on its third descriptor, read to the end by a thread of its own. */
static std::future<Str> read_all(int fd)
{
    auto said = std::make_shared<std::promise<Str>>();
    ::thread([fd, said] {
        Str out;
        char b[4096];
        for (;;) {
            ssize_t n = read(fd, b, sizeof b);
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) break;
            out.append(b, (size_t)n);
        }
        close(fd);
        said->set_value(out);
    });
    return said->get_future();
}

Keep<Job> compress(const Strs &paths, Owner parent, const CompressLook &o)
{
    Str src = dir_name(paths[0]), folder = o.folder.empty() ? src : o.folder;
    bool apart = false;
    for (auto &p : paths) apart |= dir_name(p) != src;
    if (apart || access(folder.c_str(), W_OK)) folder = ::home();
    Str kind = !o.fmt.empty() ? o.fmt : archives::available("zip") ? "zip" : "tar.gz", ext = archives::format(kind)->ext;
    Str base = !o.name.empty() ? o.name : paths.size() == 1 ? split_ext(base_name(paths[0]), ::is_dir(paths[0])).first : "Archive";
    if (lower(base).ends_with(ext)) base = base.substr(0, base.size() - ext.size());
    File out = free_name(at_path(folder), base + ext);
    Strs names;
    for (auto &p : paths) { Str r = rel_path(p, src); names.push_back((r.starts_with("-") ? "./" : "") + r); }
    Strs argv = archives::make_command(kind, path(out), names, o.level, o.password, o.hidden);
    auto work = [=](Job *job) {
        int null = open("/dev/null", O_RDWR | O_CLOEXEC), err[2];
        if (null < 0 || pipe2(err, O_CLOEXEC)) { int e = errno; if (null >= 0) close(null); io_error(fmt("%s: ", g_strerror(e))); }
        pid_t pid;
        try { pid = start_program(argv, { .in = null, .out = null, .err = err[1], .cwd = src, .extra_env = { "LC_ALL=C.UTF-8" } }); }
        catch (const Trouble &e) {
            close(null); close(err[0]); close(err[1]);
            io_error(fmt("%s: %s", g_strerror(e.code), src.empty() || !access(src.c_str(), X_OK) ? argv[0] : src));
        }
        close(null); close(err[1]);
        auto said = read_all(err[0]);
        int st = 0;
        while (waitpid(pid, &st, WNOHANG) == 0) {
            if (g_cancellable_is_cancelled(job->cancel)) { kill(pid, SIGTERM); wait_for(pid); ::unlink(path(out).c_str()); throw Stop(); }
            g_usleep(100000);
        }
        int code = WIFEXITED(st) ? WEXITSTATUS(st) : -WTERMSIG(st);
        bool ready = said.wait_for(std::chrono::seconds(1)) == std::future_status::ready;
        bool seven = argv[0].ends_with("7z") || argv[0].ends_with("7za") || argv[0].ends_with("7zz");
        if (code && !(seven && code == 1 && exists(out))) {
            ::unlink(path(out).c_str());
            Str why = cut(strip(valid(ready ? said.get() : "")), -400);
            io_error(why.empty() ? "The archive could not be made." : why);
        }
    };
    return new Job("Compressing " + (paths.size() > 1 ? plural((int64_t)paths.size(), "item") : fmt("“%s”", base_name(paths[0]))), "Compressing", work, parent, [=](Job *) {
        if (!exists(out)) return;
        history.push("Compress", [=] { trash({ uri(out) }, parent, nullptr, false); });
        shown({ uri(out) }, parent);
    });
}

/* Copies of pictures in another format, beside them. */
Keep<Job> convert_images(const Strs &paths, const Str &kind, Owner parent, int quality)
{
    auto made = std::make_shared<Strs>();
    Str label;
    for (auto &f : pictures::FORMATS) if (kind == f.kind) label = f.label;
    auto work = [=](Job *job) {
        Strs bad;
        job->items = (int64_t)paths.size();
        for (size_t k = 0; k < paths.size(); k++) {
            job->check();
            job->count = (int64_t)k; job->now(base_name(paths[k]));
            try { made->push_back(pictures::convert(paths[k], kind, quality)); }
            catch (const Trouble &e) { bad.push_back(base_name(paths[k]) + ": " + e.what()); }
        }
        if (!bad.empty()) io_error(join("\n", Strs(bad.begin(), bad.begin() + (long)std::min<size_t>(6, bad.size()))) + (bad.size() > 6 ? "\n…" : ""));
    };
    return new Job("Converting " + (paths.size() > 1 ? plural((int64_t)paths.size(), "picture") : fmt("“%s”", base_name(paths[0]))) + " to " + label, "Converting", work, parent, [=](Job *) {
        if (made->empty()) return;
        Strs uris;
        for (auto &m : *made) uris.push_back(uri_of(m));
        history.push("Convert", [=] { trash(uris, parent, nullptr, false); });
        shown(uris, parent);
    });
}
}
