/* The Finder's file operations, on throwaway folders: tests/test_ops.py, and cases of our own at the end.
 * It does nothing at all unless its home is a throwaway one, which tools/run_native_tests.py makes. */
#include "check.h"
#include "../../src/programs/ops.h"

#include <sys/statvfs.h>
#include <deque>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

struct Reply { Str b; bool every = false; Reply(const char *x) : b(x) {} Reply(const char *x, bool e) : b(x), every(e) {} };
static std::deque<Reply> answers;
static Strs asked, details;

static GtkWidget *fake_alert(Parent, View text, View detail, AlertLook o, std::function<void(Str)> done)
{
    asked.emplace_back(text); details.emplace_back(detail);
    Str a = o.buttons.back();
    if (!answers.empty()) {
        Reply r = answers.front(); answers.pop_front();
        a = r.b;
        if (r.every) { CHECK(o.extra); if (o.extra) gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(o.extra), true); }
    }
    CHECK(has(o.buttons, a));
    if (done) idle([=] { done(a); });
    return nullptr;
}

struct Tree : std::map<Str, Str> { using std::map<Str, Str>::map; };         // relative path: "=" and its contents, "->" and where it leads, or "/" for a folder
static void walk(const Str &top, const Str &rel, Tree &out)
{
    for (auto &n : list_dir(path_join(top, rel))) {
        Str r = rel.empty() ? n : rel + "/" + n, p = path_join(top, r);
        char b[4096];
        if (is_link(p)) { ssize_t k = readlink(p.c_str(), b, sizeof b); out[r] = "->" + Str(b, (size_t)std::max<ssize_t>(k, 0)); }
        else if (is_dir(p)) { out[r] = "/"; walk(top, r, out); }
        else out[r] = "=" + read_file(p);
    }
}
static Tree tree(const Str &top) { Tree t; walk(top, "", t); return t; }
static Str shown(const Tree &t) { Str s; for (auto &[k, v] : t) s += (s.empty() ? "" : ", ") + k + ": " + v.substr(0, 40); return "{" + s + "}"; }

/* A folder of its own for each test. */
struct Case {
    Str d;
    static inline int count = 0;
    Case()
    {
        if (!has(home(), "/cheetah-check-")) { std::cout << "run this with tools/run_native_tests.py: " << home() << " is not a throwaway home" << std::endl; _exit(2); }
        ops::alert_ = fake_alert;
        d = path_join(TMP, fmt("case%d", ++count)); make_dirs(d);
        answers.clear(); asked.clear(); details.clear();
        ops::history.undos.clear(); ops::history.redos.clear();
    }
    Str path(const Str &rel) const { return path_join(d, rel); }
    Str uri(const Str &rel) const { return uri_of(path(rel)); }
    Str make(const Str &rel, View data = "x", int mode = -1) const
    {
        Str p = path(rel);
        make_dirs(dir_name(p)); write_file(p, data);
        if (mode >= 0) chmod(p.c_str(), (mode_t)mode);
        return p;
    }
    void link(const Str &to, const Str &rel) const { CHECK(!symlink(to.c_str(), path(rel).c_str())); }
    Str sample(const Str &name = "src") const
    {
        make(name + "/a.txt", "alpha"); make(name + "/sub/b.bin", Str(70000, '\0')); make(name + "/sub/deep/run.sh", "#!/bin/sh\n", 0755);
        link("a.txt", name + "/link"); link("/nonexistent", name + "/dangling"); make_dirs(path(name + "/empty")); link("/etc", name + "/etc");
        return path(name);
    }
    Tree all(const Str &rel = "") const { return tree(path(rel)); }
};
static bool quiet() { bool ok = spin([] { return ops::running.empty(); }, 15); CHECK(ok); return ok; }
static void wait(const Keep<ops::Job> &job) { if (job) CHECK(spin([&] { return std::none_of(ops::running.begin(), ops::running.end(), [&](auto &j) { return j.p == job.p; }); }, 15)); }
static void undo() { ops::history.undo(); quiet(); }
static void redo() { ops::history.redo(); quiet(); }
static Strs sorted(Strs v) { std::sort(v.begin(), v.end()); return v; }
static File file(const Str &p) { return own(g_file_new_for_path(p.c_str())); }
static void need_trash(const Case &c) { bool can = ops::can_trash(file(c.make("probe"))); unlink(c.path("probe").c_str()); if (!can) SKIP("no Trash on this disk"); }
static bool no(GFile *) { return false; }
static bool certainly(GFile *) { return true; }
static gboolean refused(GFile *, GCancellable *, GError **e) { g_set_error_literal(e, G_IO_ERROR, G_IO_ERROR_PERMISSION_DENIED, "no"); return false; }
static gboolean unsupported(GFile *, GCancellable *, GError **e) { g_set_error_literal(e, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED, "no"); return false; }
template <class T> struct Instead { T &at, was; Instead(T &a, T now) : at(a), was(a) { a = now; } ~Instead() { at = was; } };

/* ---- copy ---- */
TEST(copy_tree)
{
    Case c;
    Str s = c.sample(); make_dirs(c.path("dst"));
    wait(ops::copy_or_move({ uri_of(s) }, c.uri("dst")));
    SAME(c.all("dst/src"), tree(s));
    struct stat st{}; stat(c.path("dst/src/sub/deep/run.sh").c_str(), &st);
    CHECK(st.st_mode & S_IXUSR);
    SAME(asked, Strs{});
}

TEST(paste_in_place_makes_a_copy)
{
    Case c;
    Str a = c.make("n.tar.gz", "1");
    wait(ops::copy_or_move({ uri_of(a) }, uri_of(c.d))); wait(ops::copy_or_move({ uri_of(a) }, uri_of(c.d)));
    SAME(sorted(list_dir(c.d)), Strs{ "n copy 2.tar.gz", "n copy.tar.gz", "n.tar.gz" });
}

TEST(into_itself_is_refused)
{
    Case c;
    Str s = c.sample();
    Tree before = c.all();
    for (bool move : { false, true }) CHECK(!ops::copy_or_move({ uri_of(s) }, c.uri("src/sub"), move));
    SAME(c.all(), before); SAME(asked.size(), 2u);
}

TEST(conflict_answers)
{
    Case c;
    c.make("one/f.txt", "new"); c.make("two/f.txt", "old");
    const std::pair<const char *, Tree> all[] = { { "Skip", { { "f.txt", "=old" } } }, { "Stop", { { "f.txt", "=old" } } }, { "Keep Both", { { "f.txt", "=old" }, { "f 2.txt", "=new" } } }, { "Replace", { { "f.txt", "=new" }, { "f 2.txt", "=new" } } } };
    for (auto &[answer, want] : all) {
        answers = { answer };
        wait(ops::copy_or_move({ c.uri("one/f.txt") }, c.uri("two")));
        SAME(c.all("two"), want);
    }
}

TEST(apply_to_all)
{
    Case c;
    Strs uris;
    for (const char *n : { "a", "b", "c" }) { c.make(Str("one/") + n, "new"); c.make(Str("two/") + n, "old"); uris.push_back(c.uri(Str("one/") + n)); }
    answers = { { "Skip", true } };
    wait(ops::copy_or_move(uris, c.uri("two")));
    SAME(asked.size(), 1u); SAME(c.all("two"), Tree{ { "a", "=old" }, { "b", "=old" }, { "c", "=old" } });
}

TEST(merge_keeps_what_was_there)
{
    Case c;
    c.make("one/F/new", "1"); c.make("two/F/old", "2");
    answers = { "Merge" };
    wait(ops::copy_or_move({ c.uri("one/F") }, c.uri("two"), true));
    SAME(c.all("two"), Tree{ { "F", "/" }, { "F/new", "=1" }, { "F/old", "=2" } }); CHECK(!exists(c.path("one/F")));
}

TEST(skipped_items_survive_a_move)
{
    Case c;
    c.make("one/F/same", "mine"); c.make("one/F/other", "o"); c.make("two/F/same", "theirs");
    answers = { "Merge", "Skip" };
    wait(ops::copy_or_move({ c.uri("one/F") }, c.uri("two"), true));
    SAME(c.all("one"), Tree{ { "F", "/" }, { "F/same", "=mine" } });
    SAME(c.all("two"), Tree{ { "F", "/" }, { "F/same", "=theirs" }, { "F/other", "=o" } });
}

TEST(unreadable_source_is_reported_and_kept)
{
    if (!getuid()) SKIP("root can read anything");
    Case c;
    c.make("one/ok", "1"); c.make("one/secret", "2", 0); make_dirs(c.path("two"));
    answers = { "Skip" };
    wait(ops::copy_or_move({ c.uri("one") }, c.uri("two")));
    SAME(sorted(list_dir(c.path("two/one"))), Strs{ "ok" }); CHECK(exists(c.path("one/secret"))); chmod(c.path("one/secret").c_str(), 0600);
}

/* ---- move ---- */
TEST(move_and_undo)
{
    Case c;
    Str s = c.sample();
    Tree want = tree(s);
    make_dirs(c.path("dst"));
    wait(ops::copy_or_move({ uri_of(s) }, c.uri("dst"), true));
    CHECK(!exists(s)); SAME(c.all("dst/src"), want);
    undo(); SAME(tree(s), want); SAME(list_dir(c.path("dst")), Strs{});
    redo(); CHECK(!exists(s)); SAME(c.all("dst/src"), want);
}

/* A folder on another disk than TMP, made for the test. */
struct Elsewhere {
    Str d;
    Elsewhere()
    {
        struct stat here{}, there{};
        stat(TMP.c_str(), &here);
        for (const char *top : { "/dev/shm", "/var/tmp" }) if (!stat(top, &there) && there.st_dev != here.st_dev && !access(top, W_OK)) { d = Str(top) + "/cheetah-test-XXXXXX"; if (mkdtemp(d.data())) return; d.clear(); }
        SKIP("no second disk");
    }
    ~Elsewhere() { remove_tree(d); }
};

TEST(move_between_disks)
{
    Case c;
    Elsewhere other;
    Str s = c.sample();
    Tree want = tree(s);
    wait(ops::copy_or_move({ uri_of(s) }, uri_of(other.d), true));
    SAME(tree(other.d + "/src"), want); CHECK(!exists(s)); CHECK(is_dir("/etc"));
    wait(ops::copy_or_move({ uri_of(other.d + "/src") }, uri_of(c.d), true));
    SAME(tree(s), want); SAME(list_dir(other.d), Strs{});
}

/* ---- replacing ---- */
TEST(replace_can_be_undone)
{
    Case c;
    need_trash(c);
    for (bool move : { false, true }) {
        c.make("one/f.txt", "new"); c.make("two/f.txt", "old");
        Tree before = c.all(); answers = { "Replace" };
        wait(ops::copy_or_move({ c.uri("one/f.txt") }, c.uri("two"), move));
        Tree after = c.all();
        SAME(after["two/f.txt"], "=new"); SAME(after.contains("one/f.txt"), !move);
        for (int k = 0; k < 2; k++) { undo(); SAME(c.all(), before); redo(); SAME(c.all(), after); }
        undo(); CHECK(answers.empty());
    }
}

TEST(replacing_twice_brings_back_the_right_one)
{
    Case c;
    need_trash(c);
    c.make("a/f", "A"); c.make("b/f", "B"); c.make("dst/f", "first");
    for (const char *n : { "a/f", "b/f" }) { answers = { "Replace" }; wait(ops::copy_or_move({ c.uri(n) }, c.uri("dst"))); }
    auto now = [&] { return c.all("dst")["f"]; };
    SAME(now(), "=B");
    undo(); SAME(now(), "=A"); undo(); SAME(now(), "=first");
    redo(); redo(); SAME(now(), "=B"); undo(); undo(); SAME(now(), "=first");
}

TEST(replace_inside_a_merge_can_be_undone)
{
    Case c;
    need_trash(c);
    for (bool move : { false, true }) {
        c.make("one/F/same", "mine"); c.make("one/F/new", "n"); c.make("one/F/sub/x", "1"); c.make("two/F/same", "theirs"); c.make("two/F/sub/x", "2"); c.make("two/F/kept", "k");
        Tree before = c.all(); answers = { "Merge", { "Replace", true } };
        wait(ops::copy_or_move({ c.uri("one/F") }, c.uri("two"), move));
        Tree after = c.all();
        SAME(c.all("two/F"), Tree{ { "same", "=mine" }, { "new", "=n" }, { "sub", "/" }, { "sub/x", "=1" }, { "kept", "=k" } }); SAME(after.contains("one/F"), !move);
        undo(); SAME(c.all(), before);
        redo(); SAME(c.all(), after);
        undo(); SAME(c.all(), before);
    }
}

TEST(a_file_and_a_folder_replace_each_other)
{
    Case c;
    need_trash(c);
    c.make("one/F/x", "1"); c.make("two/F", "a file");
    for (bool first : { true, false }) {
        Tree before = c.all(); answers = { "Replace" };
        wait(ops::copy_or_move({ c.uri(first ? "one/F" : "two/F") }, c.uri(first ? "two" : "one")));
        if (first) SAME(c.all("two/F"), Tree{ { "x", "=1" } }); else SAME(c.all("one")["F"], "=a file");
        undo(); SAME(c.all(), before);
    }
}

TEST(undo_when_the_trash_was_emptied)
{
    Case c;
    need_trash(c);
    c.make("one/f", "new");
    File old = file(c.make("two/f", "old"));
    auto mark = ops::ident(old);
    answers = { "Replace" };
    wait(ops::copy_or_move({ c.uri("one/f") }, c.uri("two")));
    auto found = ops::in_trash(old, mark);
    CHECK(found);
    if (found) { unlink(take(g_file_get_path(found->item)).c_str()); unlink(found->note.c_str()); }
    answers = { "Skip" };
    undo();
    SAME(c.all("two"), Tree{ { "f", "=new" } }); CHECK(has(asked.back(), "no longer in the Trash"));
}

TEST(replace_without_a_trash)
{
    Case c;
    c.make("one/f", "new"); c.make("two/f", "old");
    Instead can(ops::can_trash, no);
    for (bool move : { false, true }) {
        answers = { "Replace" }; wait(ops::copy_or_move({ c.uri("one/f") }, c.uri("two"), move));
        SAME(c.all("two"), Tree{ { "f", "=new" } }); CHECK(ops::history.undos.empty());
    }
}

TEST(a_failed_replace_keeps_the_old_one)
{
    Case c;
    c.make("one/f", "new"); c.make("two/f", "old");
    Tree before = c.all();
    Instead can(ops::can_trash, certainly); Instead put(ops::trash_file, refused);
    for (bool move : { false, true }) {
        answers = { "Replace", "Skip" }; wait(ops::copy_or_move({ c.uri("one/f") }, c.uri("two"), move));
        SAME(c.all(), before);
    }
}

/* ---- delete and trash ---- */
TEST(delete_does_not_follow_links)
{
    Case c;
    c.make("precious/keep", "!"); c.make("junk/x", "");
    c.link(c.path("precious"), "junk/link"); c.link(c.path("precious"), "junk2");
    wait(ops::remove({ c.uri("junk"), c.uri("junk2") }));
    SAME(c.all(), Tree{ { "precious", "/" }, { "precious/keep", "=!" } });
}

/* What trash() and remove() ask before they do anything.  test_home_is_never_deleted_or_trashed goes further and calls them with the home folder; that is not done here. */
TEST(what_holds_the_home_folder)
{
    File a = file("/home/somebody");
    CHECK(ops::within(a, file("/home/somebody"))); CHECK(ops::within(a, file("/home"))); CHECK(ops::within(a, file("/")));
    CHECK(!ops::within(a, file("/home/somebody/x"))); CHECK(!ops::within(a, file("/home/some"))); CHECK(!ops::within(a, file("/tmp")));
}

TEST(trash_and_undo)
{
    Case c;
    need_trash(c);
    Str a = c.make("t/keep me.txt", "42");
    wait(ops::trash({ uri_of(a) }));
    CHECK(!exists(a));
    undo();
    if (!exists(a) && ops::trash_entries().empty()) SKIP("no trash:// here (gvfs)");
    SAME(read_file(a), "42");
}

/* ---- names ---- */
TEST(rename)
{
    Case c;
    Str a = c.make("a.txt"); c.make("b.txt", "b");
    CHECK(!ops::rename(file(a), "b.txt")); CHECK(!ops::rename(file(a), "x/y"));
    SAME(asked, Strs{ "The name “b.txt” is already taken.", "The name “x/y” cannot be used." });
    File r = ops::rename(file(a), "ünï.txt"); CHECK(exists(c.path("ünï.txt")));
    ops::history.undo(); CHECK(exists(a)); CHECK(r);
    SAME(read_file(c.path("b.txt")), "b");
}

TEST(split_ext)
{
    for (auto &[name, want] : Vec<std::pair<Str, std::pair<Str, Str>>>{ { "a.txt", { "a", ".txt" } }, { "a.tar.gz", { "a", ".tar.gz" } }, { ".bashrc", { ".bashrc", "" } }, { "no", { "no", "" } } }) SAME(ops::split_ext(name), want);
}

TEST(compress)
{
    Case c;
    Str s = c.sample();
    unlink(c.path("src/dangling").c_str());
    wait(ops::compress({ s }));
    Strs made;
    for (auto &n : list_dir(c.d)) if (n.starts_with("src.")) made.push_back(n);
    SAME(made.size(), 1u);
    if (!made.empty()) CHECK(file_size(c.path(made[0])) > 100);
}

/* ---- more than the original tests ---- */
TEST(free_names)
{
    Case c;
    auto name = [&](const Str &n, bool copy, bool folder = false) { return take(g_file_get_basename(ops::free_name(file(c.d), n, copy, folder))); };
    SAME(name("a.txt", false), "a.txt"); SAME(name("a.txt", true), "a copy.txt"); SAME(name("a copy.txt", true), "a copy.txt"); SAME(name("a copy 12.txt", true), "a copy.txt");
    c.make("a.txt"); c.make("a copy.txt"); c.make("a copy 2.txt");
    SAME(name("a.txt", false), "a 2.txt"); SAME(name("a copy 2.txt", true), "a copy 3.txt"); SAME(name("a copy 2.txt", false), "a copy 2 2.txt");
    SAME(name("x copy y", true), "x copy y copy"); SAME(name("copy", true), "copy copy"); SAME(name(" copy", true), " copy"); SAME(name("v1.2", false, true), "v1.2"); SAME(name("v1.2", true, true), "v1.2 copy");
    c.link("/nonexistent", "gone"); SAME(name("gone", false), "gone 2");           // a link that leads nowhere is there too
    SAME(name("b\xff copy 3.txt", true), "b\xff copy.txt");
}

TEST(names_that_are_not_text)
{
    Case c;
    c.make("one/b\xff\xfe.txt", "1"); c.make("one/d\xe9/x", "2"); make_dirs(c.path("two"));
    Tree want = c.all("one");
    wait(ops::copy_or_move({ c.uri("one/b\xff\xfe.txt"), c.uri("one/d\xe9") }, c.uri("two")));
    SAME(c.all("two"), want); SAME(asked, Strs{});
    wait(ops::copy_or_move({ c.uri("one/b\xff\xfe.txt") }, c.uri("one")));
    CHECK(exists(c.path("one/b\xff\xfe copy.txt")));
    wait(ops::remove({ c.uri("one/d\xe9") })); CHECK(!exists(c.path("one/d\xe9")));
}

TEST(times_and_privileges_are_kept)
{
    Case c;
    for (bool apart : { false, true }) for (bool move : { false, true }) {
        std::unique_ptr<Elsewhere> other;
        if (apart) try { other = std::make_unique<Elsewhere>(); } catch (const Skip &) { continue; }
        c.make("s/f", "1", 0640); chmod(c.path("s").c_str(), 0750);
        struct timespec t[2] = { { 1000000000, 0 }, { 1100000000, 0 } };
        utimensat(AT_FDCWD, c.path("s/f").c_str(), t, 0); utimensat(AT_FDCWD, c.path("s").c_str(), t, 0);
        Str to = apart ? other->d : c.path(move ? "moved" : "copied"); make_dirs(to);
        wait(ops::copy_or_move({ c.uri("s") }, uri_of(to), move));
        struct stat a{}, b{};
        stat((to + "/s").c_str(), &a); stat((to + "/s/f").c_str(), &b);
        SAME(a.st_mode & 07777, 0750u); SAME(b.st_mode & 07777, 0640u); SAME(b.st_mtim.tv_sec, 1100000000);
        if (!(apart && move)) SAME(a.st_mtim.tv_sec, 1100000000);            // as in the original, a folder is emptied before its time is read there
        SAME(exists(c.path("s")), !move);
    }
}

TEST(a_failed_copy_leaves_nothing_behind)
{
    Case c;
    CHECK(!mkfifo(c.path("pipe").c_str(), 0600)); make_dirs(c.path("two"));
    answers = { "Skip" };
    wait(ops::copy_or_move({ c.uri("pipe") }, c.uri("two")));
    SAME(asked, Strs{ "“pipe” could not be copied." }); SAME(list_dir(c.path("two")), Strs{}); CHECK(l_exists(c.path("pipe")));
    make_dirs(c.path("closed")); c.make("f"); chmod(c.path("closed").c_str(), 0500);
    if (getuid()) {
        answers = { "Stop" }; asked.clear(); details.clear();
        wait(ops::copy_or_move({ c.uri("f") }, c.uri("closed"), true));
        SAME(asked, Strs{ "“f” could not be moved." }); SAME(details, Strs{ "You do not have permission to change this location." }); CHECK(exists(c.path("f")));
    }
    chmod(c.path("closed").c_str(), 0700);
}

/* A folder that cannot be emptied is moved to another disk: what arrived stays, and so does what could not be removed. */
TEST(a_move_that_cannot_remove_the_source)
{
    if (!getuid()) SKIP("root may do anything");
    Case c;
    Elsewhere other;
    c.make("s/f", "1"); chmod(c.path("s").c_str(), 0500);
    answers = { "Skip", "Skip" };
    wait(ops::copy_or_move({ c.uri("s") }, uri_of(other.d), true));
    SAME(tree(other.d), Tree{ { "s", "/" }, { "s/f", "=1" } }); CHECK(exists(c.path("s/f"))); SAME(asked, Strs{ "“f” could not be moved." });
    chmod(c.path("s").c_str(), 0700); chmod((other.d + "/s").c_str(), 0700);
}

TEST(stopping_half_way)
{
    Case c;
    Elsewhere other;
    struct statvfs room;
    CHECK(!statvfs(other.d.c_str(), &room));
    const int64_t each = std::min<int64_t>(3000000, (int64_t)(room.f_bavail * room.f_frsize) / 80);      // /dev/shm of a container has only 64 MB
    for (int i = 0; i < 40; i++) c.make(fmt("big/%02d", i), Str((size_t)each, 'a'));
    Tree want = c.all("big");
    for (bool move : { false, true }) {
        auto job = ops::copy_or_move({ c.uri("big") }, uri_of(other.d), move);
        CHECK(spin([&] { return job->bytes > each * 7 || ops::running.empty(); }));
        job->stop(); wait(job);
        SAME(asked, Strs{});
        Tree there = tree(other.d + "/big"), here = c.all("big");
        for (auto &[n, v] : want) { CHECK(here.contains(n) || there.contains(n)); if (here.contains(n)) CHECK(here[n] == v); if (there.contains(n)) CHECK(there[n] == v); }        // whole here or whole there
        if (!move) { CHECK(here == want); remove_tree(other.d + "/big"); }
    }
}

TEST(stopping_while_asked)
{
    Case c;
    c.make("one/a", "1"); c.make("one/b", "2"); c.make("two/b", "old");
    answers = { "Stop" };
    Strs came;
    wait(ops::copy_or_move({ c.uri("one/a"), c.uri("one/b") }, c.uri("two"), true, nullptr, [&](const ops::Files &f) { for (auto &x : f) came.push_back(ops::name_of(x)); }));
    SAME(came, Strs{ "a" }); SAME(c.all("two"), Tree{ { "a", "=1" }, { "b", "=old" } }); SAME(ops::history.undos.size(), 1u);
    undo(); SAME(c.all(), Tree{ { "one", "/" }, { "one/a", "=1" }, { "one/b", "=2" }, { "two", "/" }, { "two/b", "=old" } });
}

/* The disk says yes to a Trash and has none after all: then the new one takes the place of the old one. */
TEST(no_trash_after_all)
{
    Case c;
    c.make("one/f", "new"); c.make("two/f", "old");
    Instead can(ops::can_trash, certainly); Instead put(ops::trash_file, unsupported);
    for (bool move : { false, true }) {
        write_file(c.path("two/f"), "old");
        answers = { "Replace" }; wait(ops::copy_or_move({ c.uri("one/f") }, c.uri("two"), move));
        SAME(c.all("two"), Tree{ { "f", "=new" } }); SAME(exists(c.path("one/f")), !move); CHECK(ops::history.undos.empty());
    }
    c.make("one/f/x", "1");                                             // a folder is never put over a file like that
    Tree before = c.all();
    answers = { "Replace", "Skip" }; wait(ops::copy_or_move({ c.uri("one/f") }, c.uri("two"), true));
    SAME(c.all(), before);
}

TEST(trash_that_is_not_there)
{
    Case c;
    c.make("f"); c.make("g");
    Instead put(ops::trash_file, unsupported);
    answers = { "Cancel" };
    wait(ops::trash({ c.uri("f") })); quiet();
    SAME(asked, Strs{ "“f” cannot be moved to the Trash. Delete immediately?" }); CHECK(exists(c.path("f"))); CHECK(ops::history.undos.empty());
    answers = { "Delete" };
    wait(ops::trash({ c.uri("f"), c.uri("g") }));
    CHECK(spin([&] { return !exists(c.path("f")) && !exists(c.path("g")); })); quiet();
    SAME(asked.back(), "2 items cannot be moved to the Trash. Delete immediately?");
}

TEST(aliases)
{
    Case c;
    c.make("a.txt", "1"); make_dirs(c.path("there"));
    ops::link({ c.uri("a.txt") }, c.uri("there")); ops::link({ c.uri("a.txt") }, uri_of(c.d));
    SAME(c.all("there"), Tree{ { "a.txt", "->" + c.path("a.txt") } }); SAME(c.all()["a alias.txt"], "->" + c.path("a.txt"));
    if (ops::can_trash(file(c.path("a.txt")))) { undo(); CHECK(!l_exists(c.path("a alias.txt"))); CHECK(exists(c.path("a.txt"))); }
}

TEST(new_things)
{
    Case c;
    File f = ops::new_folder(uri_of(c.d)); CHECK(is_dir(c.path("untitled folder"))); CHECK(f);
    ops::new_folder(uri_of(c.d)); CHECK(is_dir(c.path("untitled folder 2")));
    c.make("untitled folder 2/x"); ops::history.undo();
    SAME(asked, Strs{ "“untitled folder 2” could not be removed." }); CHECK(exists(c.path("untitled folder 2/x")));
    ops::history.undo(); CHECK(!exists(c.path("untitled folder")));
    ops::new_file(uri_of(c.d)); SAME(read_file(c.path("untitled.txt")), "");
    Str t = c.make("t/Letter.txt", "Dear", 0600);
    ops::new_file(uri_of(c.d), t); SAME(read_file(c.path("Letter.txt")), "Dear");
    if (getuid()) {
        make_dirs(c.path("closed")); chmod(c.path("closed").c_str(), 0500); asked.clear(); details.clear();
        CHECK(!ops::new_file(c.uri("closed"))); CHECK(!ops::new_folder(c.uri("closed")));
        SAME(asked, Strs{ "The document could not be made here.", "A folder could not be made here." }); SAME(details[0], "You do not have permission to change this location.");
        chmod(c.path("closed").c_str(), 0700);
    }
}

TEST(history_keeps_fifty)
{
    Case c;
    int told = 0, undone = 0;
    ops::history.listeners.push_back([&] { told++; });
    for (int i = 0; i < 60; i++) ops::history.push(std::to_string(i), [&] { undone++; }, [] {});
    SAME(ops::history.undos.size(), 50u); SAME(ops::history.undos[0].title, "10");
    ops::history.undo(); SAME(ops::history.redos.size(), 1u); ops::history.push("x", [] {}, nullptr, true); SAME(ops::history.redos.size(), 1u); ops::history.push("y", [] {}); CHECK(ops::history.redos.empty());
    SAME(told, 63); SAME(undone, 1);
    ops::history.listeners.clear();
}

TEST(compress_that_fails_or_is_stopped)
{
    Case c;
    c.make("s/f", "1"); c.make("-x", "2");
    wait(ops::compress({ c.path("s"), c.path("-x") }, nullptr, { .fmt = "tar" }));
    CHECK(file_size(c.path("Archive.tar")) > 0); SAME(asked, Strs{});
    SAME(ops::history.undos.back().title, "Compress");
    wait(ops::compress({ c.path("s"), c.path("missing") }, nullptr, { .fmt = "tar" }));
    SAME(asked, Strs{ "The operation could not be completed." }); CHECK(!exists(c.path("Archive 2.tar")));
    wait(ops::compress({ c.path("s") }, nullptr, { .fmt = "tar", .name = "Mine.TAR" })); CHECK(exists(c.path("Mine.tar")));
    Str noise; for (int i = 0; i < 3000000; i++) noise += (char)((unsigned)i * 7919u % 251 ^ (unsigned)(i >> 7));
    for (int i = 0; i < 20; i++) c.make(fmt("big/%d", i), noise);
    auto job = ops::compress({ c.path("big") }, nullptr, { .fmt = "tar.xz" });
    spin([&] { return exists(c.path("big.tar.xz")); }); job->stop(); wait(job);
    CHECK(!exists(c.path("big.tar.xz"))); SAME(asked.size(), 1u);
}

TESTS
