/* The player's engine.  As Lists and Playing in tests/test_programs.py. */
#include "films.h"

static Strs names(const Strs &v) { Strs out; for (auto &p : v) out.push_back(base_name(p)); return out; }
using Maybe = std::optional<int>;

TEST(order)
{
    Order o;
    CHECK(o.step(-1, 3) == Maybe(0)); CHECK(o.step(0, 3) == Maybe(1)); CHECK(!o.step(2, 3)); CHECK(!o.step(0, 3, -1)); CHECK(!o.step(0, 0));
    o.repeat = "all"; CHECK(o.step(2, 3) == Maybe(0)); CHECK(o.step(0, 3, -1) == Maybe(2)); CHECK(o.peek(2, 3) == Maybe(0));
    o.repeat = "one"; CHECK(o.peek(1, 3) == Maybe(1));
}
TEST(shuffle_plays_everything_once)
{
    Order o(true);
    int now = 4;
    Vec<int> seen{ 4 };
    for (;;) {
        auto ahead = o.peek(now, 9), k = o.step(now, 9);
        if (!k) break;
        if (ahead) CHECK(ahead == k);
        seen.push_back(*k); now = *k;
    }
    int before = seen[seen.size() - 2];
    std::sort(seen.begin(), seen.end());
    SAME(seen, Vec<int>{ 0, 1, 2, 3, 4, 5, 6, 7, 8 }); CHECK(o.step(now, 9, -1) == Maybe(before));
}
TEST(files)
{
    Str d = TMP + "/lists";
    for (auto *n : { "b 10.mp3", "b 9.mp3", "note.txt", "film.mkv", "film.en.srt", "filmed.srt" }) touch(d + "/" + n);
    SAME(names(expand({ d })), Strs{ "b 9.mp3", "b 10.mp3", "film.mkv" });
    Str a = touch(d + "/x/a.m3u", "#EXTM3U\n../b 9.mp3\nmissing.mp3\nhttp://host/s\n"), b = touch(d + "/x/b.pls", "[playlist]\nFile1=../film.mkv\nTitle1=x\n");
    SAME(names(expand({ a, b })), Strs{ "b 9.mp3", "s", "film.mkv" });
    SAME(subtitles_for(d + "/film.mkv"), d + "/film.en.srt"); SAME(subtitles_for(d + "/b 9.mp3"), "");
    SAME(clock(-1. * SECOND), "0:00"); SAME(clock(5. * SECOND), "0:05"); SAME(clock(65. * SECOND), "1:05"); SAME(clock(3661. * SECOND), "1:01:01");
    SAME(fit_in({ 1920, 1080 }, { 960, 900 }), Size{ 960, 540 }); SAME(fit_in({ 1920, 1080 }, { 4000, 1080 }), Size{ 1920, 1080 });
}

static void needs_films()
{
    static int ok = -1;
    if (ok < 0) {
        ok = make_film("videotestsrc num-buffers=90 ! video/x-raw,width=320,height=180,framerate=30/1 ! theoraenc ! oggmux ! filesink location=" + TMP + "/film.ogv");
        for (auto *f : { "300", "500" }) ok = ok && make_film(fmt("audiotestsrc num-buffers=60 freq=%s ! audioconvert ! vorbisenc ! oggmux ! filesink location=%s/%s.ogg", f, TMP, f));
    }
    if (!ok) SKIP("GStreamer cannot make the test files here");
}
static Str at(const char *n) { return uri_of(TMP + "/" + n); }

TEST(movie)
{
    needs_films();
    Listening e;
    e->show_in(160, 160); e->load(at("film.ogv"));
    CHECK(spin([&] { return e->picture && e->length && width(e->picture) == 160; })); CHECK(e->shape == Size(320, 180)); SAME(cairo_image_surface_get_height(e->picture), 90);
    CHECK(near((double)e->length / SECOND, 3, .2)); CHECK(e->video);
    e->pause(); rest(.2); e.said.clear(); e->seek(2. * SECOND); CHECK(e.wait("frame")); rest(.2);
    CHECK(near((double)e->position() / SECOND, 2, .1));
    e->show_in(1000, 1000); CHECK(spin([&] { return width(e->picture) == 320; }));                  // a paused movie follows the size, and is never enlarged
    e->play(); CHECK(e.wait("ended"));
}
TEST(songs_run_on)
{
    needs_films();
    Listening e;
    e->coming(at("500.ogg")); e->load(at("300.ogg"));
    CHECK(e.wait("moved")); CHECK(!e.told("ended")); SAME(e->uri, at("500.ogg")); CHECK(!e->video);
    e->coming(""); CHECK(e.wait("ended"));
}
TEST(languages)
{
    needs_films();
    auto voice = [](int f, const char *l) { return fmt("audiotestsrc num-buffers=130 freq=%d ! audioconvert ! vorbisenc ! taginject tags=language-code=%s ! m. ", f, l); };
    if (!make_film("matroskamux name=m ! filesink location=" + TMP + "/two.mkv videotestsrc num-buffers=90 ! video/x-raw,width=320,height=180,framerate=30/1 ! theoraenc ! m. " + voice(300, "en") + voice(500, "fr"))) SKIP("no Matroska here");
    Str p = touch(TMP + "/two.srt", "1\n00:00:00,000 --> 00:00:09,000\n<i>Hello</i>\n");
    Listening e;
    e->load(at("two.mkv"), p);
    CHECK(spin([&] { return e->length && e->tracks("audio").size() == 2; })); SAME(e->track("audio"), 0); SAME(e->tracks("text"), Strs{ "two.srt" }); SAME(e->track("text"), 0); SAME(e->line(), "<i>Hello</i>");
    e->pause(); e->pick_track("audio", 1); CHECK(spin([&] { return !e->changing(); })); SAME(e->track("audio"), 1);
    e->pick_track("text", -1); SAME(e->line(), ""); SAME(e->track("text"), -1); CHECK(!e->reading); e->pick_track("text", 0); CHECK(!e->line().empty());
    e->play(); CHECK(e.wait("ended")); CHECK(!e.told("error"));
}

struct Read { double a, b; Str t; bool operator==(const Read &) const = default; };
static Str shown(const Read &r) { return "(" + shown(r.a) + ", " + shown(r.b) + ", " + shown(r.t) + ")"; }
static Vec<Read> read_back(const char *name, const Str &bytes, double fps = 25)
{
    write_file(TMP + "/" + name, bytes);
    Vec<Read> out;
    auto r = [](int64_t v) { return to_real(fmt("%.2f", (double)v / SECOND)).value(); };
    for (auto &l : read_subtitles(TMP + "/" + name, fps)) out.push_back({ r(l.start), r(l.end), l.markup });
    return out;
}
TEST(subtitle_files)
{
    Str two = "2\r\n01:00:03,000 --> 01:00:04,000\r\n<b>x <i>y</b>\r\n\r\n1\r\n00:00:01,500 --> 00:00:02,000 X1:3\r\n<font color=red>caf\u00e9</font> & 1 < 2\r\n- two\r\n";
    for (auto *code : { "UTF-8", "CP1252", "UTF-16" }) {
        gsize n;
        char *s = g_convert(two.data(), two.size(), code, "UTF-8", nullptr, &n, nullptr);
        SAME(read_back("a.srt", Str(s, n)), Vec<Read>{ { 1.5, 2, "caf\u00e9 &amp; 1 &lt; 2\n- two" }, { 3603, 3604, "<b>x <i>y</i></b>" } });
        g_free(s);
    }
    SAME(read_back("a.vtt", "WEBVTT\n\nNOTE hi\n\n00:01.000 --> 00:02.000 align:start\n<v Bob>Hi</v> &amp; bye\n"), Vec<Read>{ { 1, 2, "Hi &amp; bye" } });
    SAME(read_back("a.ass", "[Events]\nFormat: Layer, Start, End, Style, Text\nDialogue: 0,0:00:01.00,0:00:02.50,Default,{\\an8}One, two\\Nthree\n"), Vec<Read>{ { 1, 2.5, "One, two\nthree" } });
    SAME(read_back("a.sub", "{25}{50}Hello|there\n"), Vec<Read>{ { 1, 2, "Hello\nthere" } });
    THROWS(read_back("b.sub", "")); THROWS(read_back("b.sub", Str("\0\0binary", 8)));
}
TEST(damage)
{
    touch(TMP + "/bad.mp3", "this is not music");
    Listening e;
    e->load(at("bad.mp3")); CHECK(e.wait("error")); SAME(e->want, "stopped");
}
TEST(names_and_lengths)
{
    needs_films();
    std::map<Str, int64_t> got;
    Teller t([&](const Str &u, int64_t ns, const std::map<Str, Str> &) { got[u] = ns; });
    t.ask({ at("300.ogg"), at("film.ogv") }); CHECK(spin([&] { return got.size() == 2; })); CHECK(near((double)got[at("film.ogv")] / SECOND, 3, .2));
}
TESTS
