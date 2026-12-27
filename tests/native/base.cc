/* What base.h and the settings promise: they stand in for Python's own text, path, JSON and regular expression functions. */
#include "check.h"

TEST(format)
{
    SAME(fmt("%s%d:%02d hours, %.1f %% %5s|%-5s|%05d|%+d|%x|%c", "ü", 3, 7, 2.25, "é", "é", -42, 5, 255, "z"), "ü3:07 hours, 2.2 %     é|é    |-0042|+5|ff|z");
    SAME(fmt("%.*f %.3s %g", 2, 1.005, "äöüß", 1e20), "1.00 äöü 1e+20"); THROWS(fmt("%d"));
}
TEST(text)
{
    SAME(strip(" \u00a0a b\n"), "a b"); SAME(strip("xxaxx", "x"), "a"); SAME(words_of(" a  b c ", 1), Strs{ "a", "b c" }); SAME(split("a,,b", ","), Strs{ "a", "", "b" });
    SAME(lines_of("a\r\nb\n\nc"), Strs{ "a", "b", "", "c" }); SAME(cut("äöüß", 1, 3), "öü"); SAME(cut("äöüß", -2), "üß"); SAME(cut("ab", 5), ""); SAME(cut("äöüß", 0, -1), "äöü");
    SAME(valid("a\xff\xe2\x82z"), "a\ufffd\ufffdz"); SAME(grouped(-1234567), "-1,234,567"); SAME(real_text(.1), "0.1"); SAME(real_text(1e16), "1e+16"); SAME(real_text(3), "3.0");
    SAME(to_int(" -12 ").value_or(0), int64_t(-12)); CHECK(!to_int("1.5")); CHECK(!to_int("")); CHECK(!to_int("99999999999999999999"));
}
TEST(natural_order) { CHECK(natural_compare("b 9", "B 10") < 0); CHECK(natural_compare("a1", "a!") < 0); CHECK(natural_compare("a01", "a1") == 0); CHECK(natural_compare("a", "a1") < 0); CHECK(natural_compare("ab", "a1") > 0); }
TEST(paths)
{
    SAME(split_ext("/a.b/c"), std::pair<Str, Str>("/a.b/c", "")); SAME(split_ext(".x"), std::pair<Str, Str>(".x", "")); SAME(split_ext("a.tar.gz"), std::pair<Str, Str>("a.tar", ".gz"));
    SAME(norm_path("/a//b/../c/."), "/a/c"); SAME(norm_path("../a/.."), ".."); SAME(path_join("a", "/b"), "/b"); SAME(path_join("a/", "b", "c"), "a/b/c"); SAME(dir_name("/a"), "/"); SAME(rel_path("/a/b", "/a/c/d"), "../../b");
    SAME(quote("a b/ü?"), "a%20b/%C3%BC%3F"); SAME(unquote("a%20%C3%BC%zz"), "a ü%zz"); SAME(shell_quote("it's"), "'it'\"'\"'s'"); SAME(*shell_split("a 'b c' \"d\\\"e\" f\\ g ''"), Strs{ "a", "b c", "d\"e", "f g", "" }); CHECK(!shell_split("'a"));
    write_file(TMP + "/x", "1\0" "2"); replace_file(TMP + "/x", "ü"); SAME(read_file(TMP + "/x"), "ü"); THROWS(read_file(TMP + "/none")); SAME(read_or(TMP + "/none", "-"), "-");
}
TEST(json)
{
    Json j = Json::parse(" {\"b\": [1, 2.0, true, null, \"\\ud83d\\ude00\\n\"], \"a\": {}, \"n\": -1e3}");
    SAME(j.dump(), "{\"b\": [1, 2.0, true, null, \"😀\\n\"], \"a\": {}, \"n\": -1000.0}"); SAME(j.dump(-1, true, true), "{\"a\": {}, \"b\": [1, 2.0, true, null, \"\\ud83d\\ude00\\n\"], \"n\": -1000.0}");
    SAME(Json::parse("[{\"a\": []}]").dump(1), "[\n {\n  \"a\": []\n }\n]");
    for (auto *bad : { "", "{", "[1,]", "{\"a\" 1}", "\"\n\"", "01", "nul", "[1] 2" }) THROWS(Json::parse(bad));
}
TEST(patterns)
{
    Re r("(\\w+)=(\\d+)?");
    auto m = r.search("x ü=12"); SAME(m[1], "ü"); SAME(m[2], "12"); CHECK(!r.search("a=")[2].size() && !r.search("a=").took(2)); CHECK(!r.full("a=1 ")); CHECK(r.full("a=1"));
    SAME(Re(",\\s*").split("a, b,c"), Strs{ "a", "b", "c" }); SAME(Re("a*").sub("baac", "-"), "-b--c-"); SAME(Re("(\\d)").sub("a1b2", [](const Match &m) { return m[1] + m[1]; }), "a11b22");
}
TEST(commands)
{
    Ran r = run_wait({ "sh", "-c", "cat; echo bad >&2; exit 3" }, 5, new Str("ü")); SAME(r.status, 3); SAME(r.out, "ü"); SAME(r.err, "bad\n"); CHECK(!run_wait({ "/no/such" }).started);
    double t = monotonic(); CHECK(run_wait({ "sleep", "5" }, .2).late); CHECK(monotonic() - t < 2); CHECK(!spawn({ "/no/such" }));
}
TEST(settings)
{
    SAME(conf.whole("dock", "size"), 48); conf.set_many("dock", { { "size", "64" }, { "magnify", "false" } }); conf.set("mouse", "speed", .5); conf.set("power", "blank", 7); conf.set("sound", "event_sounds", false); conf.set("dock", "apps", Str("a;b")); conf.set("desktop", "wallpaper", "/a b/ü;=#.jpg");
    Config d; SAME(d.whole("dock", "size"), 64); CHECK(!d.flag("dock", "magnify")); SAME(d.real("mouse", "speed"), .5); SAME(*d.raw("power", "blank"), "7"); SAME(*d.raw("sound", "event_sounds"), "false"); SAME(*d.raw("dock", "apps"), "a;b"); SAME(d.text("desktop", "wallpaper"), "/a b/ü;=#.jpg");
    d.unset("dock", "size"); SAME(Config().whole("dock", "size"), 48);
    Config a, b; a.set("dock", "position", "left"); b.set("dock", "autohide", true); SAME(Config().text("dock", "position"), "left"); CHECK(Config().flag("dock", "autohide"));
    write_file(conf_path(), "[dock]\nsize=huge\n[keyboard]\nrepeat_rate=30.0\n"); SAME(Config().whole("dock", "size"), 48); SAME(Config().whole("keyboard", "repeat_rate"), 30);
}
TESTS
