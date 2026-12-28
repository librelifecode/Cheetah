/* Addresses and web pages in Player.  As tests/test_webvideo.py: no network is needed, a stand-in plays the part of yt-dlp. */
#include "films.h"
#include <sys/stat.h>

/* the window itself, with its questions kept for the test */
static Vec<std::pair<Str, Str>> asked;
static GtkWidget *kept_alert(Parent, View text, View detail = "", AlertLook = {}, std::function<void(Str)> = nullptr) { asked.emplace_back(text, detail); return nullptr; }
#define alert kept_alert
#undef PROGRAM
#define PROGRAM(Class)
#include "../../src/programs/player.cc"
#undef alert
using namespace webvideo;

/* A web server that knows ranges. It serves what is in /shy/ only to a visitor with the right headers. */
static void serve(GSocketConnection *c)
{
    auto *in = g_data_input_stream_new(g_io_stream_get_input_stream(G_IO_STREAM(c)));
    g_filter_input_stream_set_close_base_stream(G_FILTER_INPUT_STREAM(in), false);
    auto *out = g_io_stream_get_output_stream(G_IO_STREAM(c));
    auto say = [&](const Str &s) { return (bool)g_output_stream_write_all(out, s.data(), s.size(), nullptr, nullptr, nullptr); };
    for (;;) {
        Str path;
        std::map<Str, Str> h;
        for (;;) {
            char *l = g_data_input_stream_read_line(in, nullptr, nullptr, nullptr);
            if (!l) { g_object_unref(in); return; }
            Str s = strip(take(l));
            if (s.empty()) break;
            if (path.empty()) path = words_of(s)[1]; else { auto p = partition(s, ":"); h[lower(p.a)] = strip(p.b); }
        }
        std::optional<Str> d;
        if (!has(path, "/shy/") || (h["referer"] == "http://page/" && h["user-agent"] == "Test/1")) try { d = read_file(TMP + "/" + base_name(partition(path, "?").a)); } catch (const Trouble &) {}
        if (!d) { say("HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\n\r\n"); continue; }
        if (has(path, "/radio/")) {                                      // no length, no ranges
            say("HTTP/1.1 200 OK\r\nConnection: close\r\n\r\n");
            for (size_t n = 0; n < d->size() && say(d->substr(n, 1500)); n += 1500) g_usleep(50000);
            break;
        }
        auto r = partition(partition(h.count("range") ? h["range"] : "bytes=0-", "=").b, "-");
        int64_t a = to_int(r.a).value_or(0), b = to_int(r.b).value_or((int64_t)d->size() - 1);
        if (!say(fmt("HTTP/1.1 206 Partial Content\r\nAccept-Ranges: bytes\r\nContent-Length: %d\r\nContent-Range: bytes %d-%d/%d\r\n\r\n", b - a + 1, a, b, d->size())) || !say(d->substr(a, b - a + 1))) break;
    }
    g_object_unref(in);
}

static Str site()                                            // the address of the server, once the files it has are made
{
    static Str at;
    static bool tried = false;
    if (!tried) {
        tried = true; gst_init(nullptr, nullptr);
        if (make_film("videotestsrc num-buffers=90 ! video/x-raw,width=320,height=180,framerate=30/1 ! vp8enc deadline=1 ! webmmux ! filesink location=" + TMP + "/v.webm") &&
            make_film("audiotestsrc num-buffers=130 ! audioconvert ! vorbisenc ! webmmux ! filesink location=" + TMP + "/a.webm") &&
            make_film("audiotestsrc num-buffers=130 ! audioconvert ! vorbisenc ! oggmux ! filesink location=" + TMP + "/a.ogg")) {
            auto *l = g_socket_listener_new();                                  // on threads of its own: the main loop is busy with the tests
            GSocketAddress *here = g_inet_socket_address_new_from_string("127.0.0.1", 0), *got = nullptr;
            g_socket_listener_add_address(l, here, G_SOCKET_TYPE_STREAM, G_SOCKET_PROTOCOL_TCP, nullptr, &got, nullptr);
            thread([l] { while (auto *c = g_socket_listener_accept(l, nullptr, nullptr, nullptr)) thread([c] { serve(c); g_io_stream_close(G_IO_STREAM(c), nullptr, nullptr); g_object_unref(c); }); });
            at = fmt("http://127.0.0.1:%d/", (int)g_inet_socket_address_get_port(G_INET_SOCKET_ADDRESS(got)));
        }
    }
    if (at.empty()) SKIP("GStreamer cannot make or fetch the test files here");
    return at;
}

TEST(pages)
{
    Str y = "https://www.youtube.com/watch?v=abc&list=x";
    SAME(page(" " + y), "ytdl://" + y); SAME(page("ytdl://" + y), "ytdl://" + y); SAME(page("vimeo.com/1"), "ytdl://https://vimeo.com/1");
    for (auto *bad : { "", "hello", "file:///etc/passwd", "--exec=x", "https://", "https://a b.c/" }) SAME(page(bad), "");
    CHECK(known(y)); CHECK(known("https://youtu.be/abc")); for (auto *no : { "https://notyoutube.com/a", "https://example.com/video.mp4", "file:///youtube.com" }) CHECK(!known(no));
    SAME(name_of("https://example.com/a/My%20film.mp4?t=1"), "My film"); SAME(name_of("https://radio.example/"), "https://radio.example/"); SAME(name_of("ytdl://" + y), "youtube.com/watch?v=abc&list=x");
}
TEST(answers)
{
    auto f = webvideo::read(R"({"title": "Film", "uploader": "Ann", "duration": 61, "requested_formats": [{"url": "https://a/v", "http_headers": {"Referer": "r"}}, {"url": "https://a/a"}]})");
    SAME(f.title, "Film"); SAME(f.artist, "Ann"); SAME(f.seconds, 61.); SAME(f.parts.size(), 2u); SAME(f.parts[0].uri, "https://a/v"); SAME(f.parts[0].headers, Headers{ { "Referer", "r" } }); SAME(f.parts[1].uri, "https://a/a"); CHECK(f.parts[1].headers.empty());
    f = webvideo::read(R"({"url": "https://a/b", "title": null})"); SAME(f.parts.size(), 1u); SAME(f.parts[0].uri, "https://a/b");
    f = webvideo::read(R"({"_type": "playlist", "entries": [{"url": "https://a.b/1", "title": "One", "duration": 5}, null, {"url": "https://a.b/me"}, {"url": "https://a.b/2"}]})", "ytdl://https://a.b/me");
    CHECK((f.entries == Vec<Entry>{ { "ytdl://https://a.b/1", "One", 5 }, { "ytdl://https://a.b/2", "a.b/2", 0 } }));
    for (auto *bad : { "", "null", "{}", R"({"url": "file:///etc/passwd"})", R"({"_type": "playlist", "entries": []})" }) THROWS(webvideo::read(bad));
    SAME(reason("WARNING: x\nERROR: [youtube] abc: Video unavailable; please report this issue on  https://x"), "Video unavailable");
}

static void film(Listening &e, const Str &at, const Vec<Part> &parts = {})
{
    e->load(at + "v.webm", "", parts); CHECK(spin([&] { return e->picture && e->length; }, 15)); CHECK(e->video && e->can_seek); CHECK(near((double)e->length / SECOND, 3, .2));
    e->pause(); rest(.3); e->seek(2. * SECOND); CHECK(spin([&] { return !e->seeking() && std::abs((double)e->position() / SECOND - 2) < .1; }, 15));
    e.said.clear(); e->frame(1); CHECK(e.wait("frame")); e->set_volume(.5); e->set_mute(true);
    e->play(); CHECK(e.wait("ended")); CHECK(!e.told("error"));
}
TEST(plain_file) { Str at = site(); Listening e; film(e, at); }
TEST(picture_and_sound_apart)
{
    Str at = site();
    Listening e;
    Headers h{ { "Referer", "http://page/" }, { "User-Agent", "Test/1" }, { "Accept-Encoding", "br" } };
    film(e, at, { { at + "shy/v.webm", h }, { at + "shy/a.webm", h } }); SAME(e->tracks("audio").size(), 1u);
}
TEST(radio)
{
    Str at = site();
    CHECK(in_pieces(at + "a.ogg")); CHECK(!in_pieces(at + "radio/a.ogg")); CHECK(!in_pieces(at + "none"));
    Listening e;
    e->load(at + "radio/a.ogg"); CHECK(spin([&] { return e->position() > SECOND; }, 15)); CHECK(!e.told("error"));
}
TEST(pause_before_it_starts)
{
    Str at = site();
    Listening e;
    e->load(at + "v.webm"); e->pause(); CHECK(spin([&] { return e->picture && e->length; }, 15)); SAME(e->want, "paused");
    e->stop(); e->load(at + "v.webm"); e->load(at + "a.webm"); CHECK(spin([&] { return e->length; }, 15)); CHECK(!e->video);
}
TEST(missing_sound)
{
    Str at = site();
    Listening e;
    e->load("x", "", { { at + "v.webm", {} }, { at + "none.webm", {} } }); CHECK(e.wait("error")); SAME(e->want, "stopped");
}
TEST(window)                                                 // From the address of a page to a film that plays, with a list of pages on the way.
{
    Str at = site(), bin = TMP + "/bin", old = env("PATH");
    Str two = R"({"title": "A Film", "uploader": "Ann", "duration": 3, "requested_formats": [{"url": ")" + at + R"(v.webm"}, {"url": ")" + at + R"(a.webm"}]})";
    touch(bin + "/yt-dlp", "#!/bin/sh\nfor a; do before=$last; last=$a; [ \"$a\" != --js-runtimes ] || { echo 'yt-dlp: error: no such option: --js-runtimes' >&2; exit 2; }; done\n[ \"$before\" = -- ] || exit 3\ncase $last in\n"
          "https://site.test/list) echo '{\"_type\": \"playlist\", \"entries\": [{\"url\": \"https://site.test/1\", \"title\": \"First\"}, {\"url\": \"https://site.test/2\", \"title\": \"Second\"}]}' ;;\n"
          "https://site.test/1) echo '" + two + "' ;;\n*) echo 'ERROR: [x] 2: Video unavailable' >&2; exit 1 ;;\nesac\n");
    chmod((bin + "/yt-dlp").c_str(), 0755); g_setenv("PATH", (bin + ":" + old).c_str(), true);
    if (!gdk_display_get_default()) SKIP("needs a display");
    auto *app = new Player("org.cheetah.TestPlayer");
    g_application_register(G_APPLICATION(app->app), nullptr, nullptr);
    Keep<PlayerWindow> w = new PlayerWindow(app);
    GtkTreeIter i;
    w->append({ "ytdl://https://site.test/list" }, true); CHECK((bool)w->asking); SAME(w->sub_text(), "Finding the video…");
    CHECK(spin([&] { return w->engine->picture && w->engine->length; }, 15));
    Strs titles;
    for (int n = 0; w->row(n, &i); n++) titles.push_back(w->text(&i, TITLE));
    SAME(titles, Strs{ "A Film", "Second" }); SAME(w->title_text(), "A Film"); SAME(w->sub_text(), "Ann");
    CHECK(w->film); SAME(w->uri(), "ytdl://https://site.test/1"); SAME(w->engine->comes(), ""); SAME(w->facts()[3].second, "https://site.test/1");
    w->failed = 9; w->step(1); CHECK(spin([] { return !asked.empty(); }, 15)); if (!asked.empty()) CHECK(has(asked[0].second, "Video unavailable.")); CHECK(!w->asking);
    w->play_row(0); w->act_stop(); rest(.6); CHECK(!w->asking); SAME(w->engine->want, "stopped");
    g_setenv("PATH", "/nowhere", true); asked.clear(); w->failed = 9; w->play_row(0); CHECK(spin([] { return !asked.empty(); }, 15)); if (!asked.empty()) CHECK(has(asked[0].second, "Install the package yt-dlp"));
    g_setenv("PATH", old.c_str(), true); w->destroy(); rest(.1);
}
TESTS
