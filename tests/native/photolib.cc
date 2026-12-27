/* The photo library behind Photos: dates, import, albums and the index.  As tests/test_photos.py. */
#include "check.h"
#include "../../src/programs/photolib.h"
#include <cstring>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
using namespace photolib;

static Str num(uint32_t v, int n, bool little) { Str s; for (int i = 0; i < n; i++) s += (char)(v >> 8 * (little ? i : n - 1 - i)); return s; }
/* The head of a JPEG, with EXIF DateTimeOriginal if a date is given. */
static Str jpeg(const Str &date = "", int turn = 1, const Str &extra = "", bool little = true)
{
    auto H = [&](uint32_t v) { return num(v, 2, little); };
    auto I = [&](uint32_t v) { return num(v, 4, little); };
    Str text = date + Str(1, 0);
    uint32_t ifd0 = 8 + 2 + 2 * 12 + 4, value = ifd0 + 2 + 12 + 4;
    Str t = Str(little ? "II" : "MM") + H(42) + I(8) + H(2) + H(0x112) + H(3) + I(1) + H(turn) + H(0) + H(0x8769) + H(4) + I(1) + I(ifd0) + I(0) + H(1) + H(date.empty() ? 0x9999 : 0x9003) + H(2) + I(text.size()) + I(value) + I(0) + text;
    Str body = Str("Exif\0\0", 6) + t;
    return "\xff\xd8\xff\xe1" + num(body.size() + 2, 2, false) + body + "\xff\xd9" + extra;
}

struct Case {
    Str tmp, root, card;
    std::unique_ptr<Library> lib;
    Case() { static int n = 0; tmp = TMP + "/" + std::to_string(n++); root = tmp + "/Library"; card = tmp + "/card"; make_dirs(card); lib = std::make_unique<Library>(root); }
    File file(const Str &name, const Str &data, time_t mtime = 0)
    {
        Str p = card + "/" + name;
        make_dirs(dir_name(p)); write_file(p, data);
        if (mtime) { timespec t[2] = { { mtime, 0 }, { mtime, 0 } }; utimensat(AT_FDCWD, p.c_str(), t, 0); }
        return own(g_file_new_for_path(p.c_str()));
    }
    Str one(const Str &name = "a.jpg", const Str &data = jpeg("2021:03:04 05:06:07")) { return lib->import_files({ file(name, data) }).added.at(0); }
};
static Strs sorted(Strs v) { std::sort(v.begin(), v.end()); return v; }
static bool there(GFile *f) { return g_file_query_exists(f, nullptr); }

TEST(exif_in_either_byte_order) { for (bool little : { true, false }) { Exif e = exif_bytes(jpeg("2019:12:31 23:59:58", 6, "", little)); CHECK(e.date == (When{ 2019, 12, 31, 23, 59, 58 })); SAME(e.turn, 6); } }
TEST(rubbish_is_tolerated)
{
    Str good = jpeg("2019:01:01 00:00:00");
    for (auto &d : { Str(), Str("\xff\xd8"), Str("II*\0\xff\xff\xff\xff", 8), Str("\xff\xd8\xff\xe1\0\0Exif", 10) }) exif_bytes(d);
    CHECK(!exif_bytes(jpeg("0000:00:00 00:00:00")).date);
    for (size_t n = 0; n < good.size(); n++) { std::unique_ptr<char[]> exact(new char[n]); memcpy(exact.get(), good.data(), n); exif_bytes(View(exact.get(), n)); }
}
TEST(folder_is_by_exif_date_else_file_time)
{
    Case c;
    tm t{}; t.tm_year = 118; t.tm_mon = 6; t.tm_mday = 9; t.tm_hour = 12; t.tm_isdst = -1;
    SAME(c.lib->import_files({ c.file("a.jpg", jpeg("2021:03:04 05:06:07")), c.file("b.mov", "film", mktime(&t)) }).added, Strs{ "Originals/2021/2021-03-04/a.jpg", "Originals/2018/2018-07-09/b.mov" });
}
TEST(the_same_picture_is_skipped_and_counted)
{
    Case c; c.one();
    Report r = c.lib->import_files({ c.file("other/copy.jpg", jpeg("2021:03:04 05:06:07")) });
    CHECK(r.added.empty()); SAME(r.duplicates, 1); SAME(r.verified.size(), 1u); SAME(c.lib->photos.size(), 1u);
}
TEST(a_name_clash_gets_a_number)
{
    Case c; Str first = c.one(), second = c.one("b/a.jpg", jpeg("2021:03:04 05:06:07", 1, "different"));
    CHECK(second.ends_with("a-2.jpg")); CHECK(read_file(c.lib->path(first)) == jpeg("2021:03:04 05:06:07"));
}
TEST(folders_are_walked_and_other_files_left)
{
    Case c; c.file("DCIM/100/x.JPG", jpeg()); c.file("DCIM/100/notes.txt", "no"); c.file("DCIM/.hidden/y.jpg", "no");
    File root = own(g_file_new_for_path(c.card.c_str()));
    Strs names;
    walk(root, [&](const File &, const Info &i) { names.push_back(g_file_info_get_name(i)); }); SAME(names, Strs{ "x.JPG" });
    auto f = camera_folders(root); SAME(f.size(), 1u); SAME(photolib::basename(f.at(0)), "DCIM");
}
TEST(cancel_leaves_no_half_files)
{
    Case c;
    CHECK(c.lib->import_files({ c.file("a.jpg", jpeg()) }, {}, [] { return true; }).cancelled); SAME(c.lib->photos.size(), 0u);
    int asked = 0;                                          // and when it comes in the middle of a copy
    CHECK(c.lib->import_files({ c.file("a.jpg", jpeg()) }, {}, [&] { return ++asked > 2; }).cancelled); SAME(c.lib->photos.size(), 0u); SAME(list_dir(c.lib->incoming), Strs{}); CHECK(!exists(c.lib->originals));
}
TEST(only_checked_copies_are_deleted)
{
    Case c; File a = c.file("a.jpg", jpeg("", 1, "a")), b = c.file("b.jpg", jpeg("", 1, "b"));
    Report r = c.lib->import_files({ a, b });
    write_file(c.lib->path(r.added.at(1)), "spoilt");
    auto [deleted, failed] = c.lib->delete_sources(r.verified);
    SAME(deleted, 1); SAME(failed, Failures{ { "b.jpg", "[Errno 0] The copy in the library could not be checked." } }); CHECK(!there(a)); CHECK(there(b));
}
TEST(a_changed_original_is_kept) { Case c; File a = c.file("a.jpg", jpeg()); Report r = c.lib->import_files({ a }); c.file("a.jpg", jpeg("", 1, "new")); SAME(c.lib->delete_sources(r.verified).first, 0); CHECK(there(a)); }
TEST(what_is_in_the_library_is_never_a_source)
{
    Case c; Str k = c.one();
    Report r = c.lib->import_files({ own(g_file_new_for_path(c.lib->path(k).c_str())) });
    SAME(r.duplicates, 1); auto d = c.lib->delete_sources(r.verified); SAME(d.first, 0); CHECK(d.second.empty()); CHECK(exists(c.lib->path(k)));
}
TEST(a_short_read_is_not_verified)
{
    Case c; File a = c.file("a.jpg", jpeg());
    size_hook = [](const Str &) { return 3; }; Report r = c.lib->import_files({ a }); size_hook = nullptr;
    CHECK(r.added.empty() && r.verified.empty()); SAME(r.failed, Failures{ { "a.jpg", "The copy does not match the original." } });
}
TEST(albums)
{
    Case c; Str a = c.one(), b = c.one("b.jpg", jpeg("2022:01:01 00:00:00")), name = c.lib->new_album("Holiday");
    SAME(c.lib->new_album("Holiday"), "Holiday 2"); c.lib->add_to_album(name, { b, a, b }); SAME(c.lib->select({ "album", name }, "added_nothing"), Strs{ a, b });
    SAME(c.lib->rename_album(name, "Trip"), "Trip"); SAME(c.lib->albums[0].first, "Trip"); SAME(c.lib->albums[0].second, Strs{ b, a });
    c.lib->remove_from_album("Trip", { b }); SAME(c.lib->albums[0].second, Strs{ a }); c.lib->delete_album("Trip"); SAME(c.lib->photos.size(), 2u);
    SAME(c.lib->select({ "unsorted" }, "added_nothing"), Strs{ a, b }); Str other = c.lib->new_album("Other"); c.lib->add_to_album(other, { a }); SAME(c.lib->select({ "unsorted" }), Strs{ b }); c.lib->delete_album(other);
}
TEST(search_favourites_and_trash)
{
    Case c; Str a = c.one(), b = c.one("b.jpg", jpeg("2022:01:01 00:00:00"));
    c.lib->set_favourite({ b }, true); SAME(c.lib->select({ "favourites" }), Strs{ b }); SAME(c.lib->select({}, "taken", "march 2021"), Strs{ a });
    Str album = c.lib->new_album("Snow"); c.lib->add_to_album(album, { b }); SAME(c.lib->select({}, "taken", "snow"), Strs{ b });
    CHECK(c.lib->trash({ b }, [](const Str &p) { unlink(p.c_str()); }).empty()); SAME(c.lib->photos.keys(), Strs{ a }); CHECK(c.lib->albums[0].second.empty());
}
TEST(export_never_overwrites) { Case c; Str a = c.one(), out = c.tmp + "/out"; make_dirs(out); c.lib->export_to({ a }, out); c.lib->export_to({ a }, out); SAME(sorted(list_dir(out)), Strs{ "a-2.jpg", "a.jpg" }); }
TEST(saved_and_read_back) { Case c; Str a = c.one(); c.lib->set_favourite({ a }, true); c.lib->save(); SAME(Json::parse(read_file(c.lib->index))["version"].whole(), 1); CHECK(Library(c.root).photo(a)["favourite"].truth()); }
TEST(damaged_index_is_kept_and_rebuilt)
{
    Case c; Str a = c.one(); write_file(c.lib->index, "{ not json");
    Library l(c.root); l.scan(); l.save(); CHECK(exists(l.index + ".damaged")); SAME(l.photos.keys(), Strs{ a });
}
TEST(a_newer_index_is_never_written)
{
    Case c; c.one(); Str t = swap_all(read_file(c.lib->index), "\"version\": 1", "\"version\": 2"); write_file(c.lib->index, t);
    Library l(c.root); CHECK(l.readonly); l.new_album("x"); l.save(); CHECK(read_file(l.index) == t);
}
TEST(missing_added_and_moved_files)
{
    Case c; Str a = c.one(), b = c.one("b.jpg", jpeg("2022:01:01 00:00:00")), album = c.lib->new_album("x"), moved = "Originals/moved.jpg";
    c.lib->add_to_album(album, { a, b }); c.lib->set_favourite({ a }, true);
    rename(c.lib->path(a).c_str(), c.lib->path(moved).c_str()); unlink(c.lib->path(b).c_str()); write_file(c.lib->path("Originals/hand.png"), "put here by hand");
    c.lib->scan(); SAME(sorted(c.lib->photos.keys()), Strs{ "Originals/hand.png", moved }); SAME(c.lib->albums[0].second, Strs{ moved }); CHECK(c.lib->photo(moved)["favourite"].truth());
}
TEST(missing_originals_folder_drops_nothing) { Case c; c.one(); rename(c.lib->originals.c_str(), (c.tmp + "/away").c_str()); c.lib->scan(); SAME(c.lib->photos.size(), 1u); }
/* for comparing with the Python original: prints what is read from each file named in PROBE */
TEST(probe) { Str list = env("PROBE"); if (list.empty()) SKIP("only by hand"); Str out; for (auto &p : lines_of(read_file(list))) { Exif e = exif(p); out += (e.date ? e.date->iso() : Str("None")) + fmt(" %d %d\n", e.turn, e.thumb ? (int)e.thumb->size() : -1); } write_file(list + ".cc", out); }
TESTS
