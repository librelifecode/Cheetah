/* What Disk Usage reads, and where it draws it. */
#include "check.h"
#include "../../src/programs/diskscan.h"
#include <sys/stat.h>
#include <unistd.h>

using disk::Node;

static Str made()
{
    static int n = 0;
    Str top = fmt("%s/disk%d", TMP, n++);
    make_dirs(top + "/big/inner"); make_dirs(top + "/small");
    write_file(top + "/big/film.MKV", Str(900000, 'x'));
    write_file(top + "/big/inner/photo.jpg", Str(300000, 'x'));
    write_file(top + "/small/note.txt", "hello");
    CHECK(!link((top + "/big/film.MKV").c_str(), (top + "/big/inner/again.mkv").c_str()));
    CHECK(!symlink((top + "/big").c_str(), (top + "/shortcut").c_str()));
    return top;
}
static std::unique_ptr<Node> read(const Str &p) { disk::Progress g; return disk::scan(p, g); }
static Node *kid(Node *n, const Str &name) { for (auto &k : n->kids) if (k->name == name) return k.get(); return nullptr; }
static uint64_t sum(const Node *n) { uint64_t s = 0; for (auto &k : n->kids) s += k->size; return s; }

TEST(sizes_counts_and_order)
{
    Str top = made();
    auto t = read(top);
    CHECK(t && t->kids.size() == 3);
    SAME(t->files, 5u);                                     // the link to a folder is a file of its own, not followed
    SAME(t->kids[0]->name, "big");
    CHECK(t->size >= sum(t.get()) && t->size >= 1200000 && t->size < 1400000);       // the file with two names counts once
    Node *big = kid(t.get(), "big");
    CHECK(big && kid(big, "inner") && kid(big, "inner")->path() == real_path(top) + "/big/inner");
    for (size_t i = 1; i < t->kids.size(); i++) CHECK(t->kids[i - 1]->size >= t->kids[i]->size);
    CHECK(!kid(t.get(), "shortcut")->dir);
    CHECK(!read(top + "/big/film.MKV")); CHECK(!read(top + "/none"));
}
TEST(a_stopped_scan_gives_nothing) { disk::Progress g; g.stop = true; CHECK(!disk::scan(made(), g)); }
TEST(kinds_and_the_largest_files)
{
    SAME((int)disk::kind_of("a.JPG"), (int)disk::PICTURES); SAME((int)disk::kind_of("libx.so.6"), (int)disk::PROGRAMS); SAME((int)disk::kind_of(".zip"), (int)disk::OTHER);
    auto t = read(made());
    auto k = disk::by_kind(t.get());
    CHECK(k[disk::VIDEOS].first >= 900000); SAME(k[disk::PICTURES].second, 1u);
    auto l = disk::largest_files(t.get(), 2);
    CHECK(l.size() == 2 && l[0]->size >= 900000 && l[1]->name == "photo.jpg");
}
TEST(what_is_taken_out_is_taken_off_those_above)
{
    auto t = read(made());
    Node *inner = kid(kid(t.get(), "big"), "inner");
    uint64_t was = t->size, gone = inner->size, files = t->files;
    disk::take_out(inner);
    SAME(t->size, was - gone); SAME(t->files, files - 2); CHECK(!kid(kid(t.get(), "big"), "inner"));
}
TEST(the_pictures_stay_inside_and_apart)
{
    auto t = read(made());
    for (auto &s : disk::boxes(t.get(), 0, 0, 400, 300)) CHECK(s.x >= -1e-6 && s.y >= -1e-6 && s.x + s.w <= 400.001 && s.y + s.h <= 300.001);
    auto r = disk::rings(t.get(), 200, 200, 100);
    CHECK(!r.empty()); for (auto &s : r) CHECK(s.from >= 0 && s.to <= 2 * M_PI + 1e-6 && s.outer <= 100.001);
    auto b = disk::bubbles(t.get(), 200, 200, 100);
    CHECK(!b.empty());
    for (auto &s : b) CHECK(std::hypot(s.x - 200, s.y - 200) + s.outer <= 100.001);
    for (auto &a : b) for (auto &c : b) if (&a != &c && !a.level && !c.level) CHECK(std::hypot(a.x - c.x, a.y - c.y) >= a.outer + c.outer - 1e-6);
    CHECK(r[0].node == t->kids[0].get());
}
TEST(many_things)
{
    Node top;
    top.dir = true;
    for (int i = 0; i < 2000; i++) {
        auto k = std::make_unique<Node>();
        k->parent = &top; k->size = 4096 * (i < 5 ? 1000 : 1); top.size += k->size;
        top.kids.push_back(std::move(k));
    }
    std::sort(top.kids.begin(), top.kids.end(), [](auto &a, auto &b) { return a->size > b->size; });
    double begin = monotonic();
    CHECK(disk::boxes(&top, 0, 0, 600, 500).size() < 2002);
    CHECK(disk::rings(&top, 0, 0, 200).size() < 100);
    CHECK(disk::bubbles(&top, 0, 0, 200).size() <= 61);
    CHECK(monotonic() - begin < 2);
}
TESTS
