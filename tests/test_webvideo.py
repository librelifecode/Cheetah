#!/usr/bin/env python3
"""Addresses and web pages in Player, and Preview following the Finder's order. Needs a display (any) but no network: a stand-in plays the part of yt-dlp."""
import json
import os
import sys
import tempfile
import threading
import time
import unittest
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

TMP = tempfile.TemporaryDirectory(prefix="cheetah-test-")
os.environ.setdefault("CHEETAH_CONFIG", TMP.name + "/cheetah.conf")
os.environ["CHEETAH_AUDIO_SINK"] = "fakesink"
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
from cheetah import media, webvideo                                      # noqa: E402
from cheetah.apps import player, preview                                 # noqa: E402
from cheetah.config import conf                                          # noqa: E402
from cheetah.finder import model                                         # noqa: E402
from cheetah.ui import GdkPixbuf, GLib                                   # noqa: E402

Gst, S = media.Gst, media.SECOND


def the_app(kept=[]):
    """One for all windows here: a process cannot register two."""
    if not kept: a = player.Player(); a.set_application_id("org.cheetah.Test%d" % os.getpid()); a.register(None); kept.append(a)
    return kept[0]


def spin(until, limit=15):
    c, end = GLib.MainContext.default(), time.monotonic() + limit
    while not until() and time.monotonic() < end: c.iteration(False) or time.sleep(.003)
    return until()


def make(line):
    """Run a pipeline to its end; False if this computer lacks a part of it."""
    Gst.init(None)
    try: p = Gst.parse_launch(line)
    except GLib.Error: return False
    p.set_state(Gst.State.PLAYING); m = p.get_bus().timed_pop_filtered(20 * S, Gst.MessageType.EOS | Gst.MessageType.ERROR); p.set_state(Gst.State.NULL)
    return bool(m) and m.type == Gst.MessageType.EOS


class Site(BaseHTTPRequestHandler):
    """A web server that knows ranges. It serves what is in /shy/ only to a visitor with the right headers."""
    protocol_version = "HTTP/1.1"

    def do_GET(self):
        p, d = TMP.name + "/" + os.path.basename(self.path.partition("?")[0]), None
        if "/shy/" not in self.path or (self.headers.get("Referer"), self.headers.get("User-Agent")) == ("http://page/", "Test/1"):
            try:
                with open(p, "rb") as f: d = f.read()
            except OSError: pass
        if d is None: self.send_response(404); self.send_header("Content-Length", "0"); self.end_headers(); return
        if "/radio/" in self.path:                                   # no length, no ranges
            self.send_response(200); self.send_header("Connection", "close"); self.end_headers(); self.close_connection = True
            try:
                for n in range(0, len(d), 1500): self.wfile.write(d[n:n + 1500]); time.sleep(.05)
            except OSError: pass
            return
        a, _, b = self.headers.get("Range", "bytes=0-").partition("=")[2].partition("-"); a, b = int(a), int(b or len(d) - 1)
        self.send_response(206); self.send_header("Accept-Ranges", "bytes"); self.send_header("Content-Length", str(b - a + 1)); self.send_header("Content-Range", "bytes %d-%d/%d" % (a, b, len(d))); self.end_headers()
        try: self.wfile.write(d[a:b + 1])
        except OSError: pass

    def log_message(self, *a): pass


class Server(ThreadingHTTPServer):
    daemon_threads = True

    def handle_error(self, *a): pass                                 # the player hangs up when it has enough


class Addresses(unittest.TestCase):
    def test_pages(self):
        y = "https://www.youtube.com/watch?v=abc&list=x"
        self.assertEqual(webvideo.page(" " + y), "ytdl://" + y); self.assertEqual(webvideo.page("ytdl://" + y), "ytdl://" + y); self.assertEqual(webvideo.page("vimeo.com/1"), "ytdl://https://vimeo.com/1")
        for bad in ("", "hello", "file:///etc/passwd", "--exec=x", "https://", "https://a b.c/"): self.assertIsNone(webvideo.page(bad), bad)
        self.assertTrue(webvideo.known(y) and webvideo.known("https://youtu.be/abc")); self.assertFalse(any(map(webvideo.known, ("https://notyoutube.com/a", "https://example.com/video.mp4", "file:///youtube.com"))))
        self.assertEqual([webvideo.name_of(u) for u in ("https://example.com/a/My%20film.mp4?t=1", "https://radio.example/", "ytdl://" + y)], ["My film", "https://radio.example/", "youtube.com/watch?v=abc&list=x"])

    def test_answers(self):
        two = dict(title="Film", uploader="Ann", duration=61, requested_formats=[dict(url="https://a/v", http_headers={"Referer": "r"}), dict(url="https://a/a")])
        f = webvideo.read(json.dumps(two)); self.assertEqual((f.title, f.artist, f.seconds, f.parts), ("Film", "Ann", 61, (("https://a/v", {"Referer": "r"}), ("https://a/a", {}))))
        self.assertEqual(webvideo.read('{"url": "https://a/b", "title": null}').parts, (("https://a/b", {}),))
        f = webvideo.read(json.dumps(dict(_type="playlist", entries=[dict(url="https://a.b/1", title="One", duration=5), None, dict(url="https://a.b/me"), dict(url="https://a.b/2")])), "ytdl://https://a.b/me")
        self.assertEqual(f.entries, (("ytdl://https://a.b/1", "One", 5), ("ytdl://https://a.b/2", "a.b/2", 0)))
        for bad in ("", "null", "{}", '{"url": "file:///etc/passwd"}', '{"_type": "playlist", "entries": []}'): self.assertRaises(ValueError, webvideo.read, bad)
        self.assertEqual(webvideo.reason("WARNING: x\nERROR: [youtube] abc: Video unavailable; please report this issue on  https://x"), "Video unavailable")


class Streams(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        d = TMP.name
        if not (Gst.init(None) or Gst.ElementFactory.find("souphttpsrc")) or not make("videotestsrc num-buffers=90 ! video/x-raw,width=320,height=180,framerate=30/1 ! vp8enc deadline=1 ! webmmux ! filesink location=%s/v.webm" % d) \
                or not make("audiotestsrc num-buffers=130 ! audioconvert ! vorbisenc ! webmmux ! filesink location=%s/a.webm" % d) or not make("audiotestsrc num-buffers=130 ! audioconvert ! vorbisenc ! oggmux ! filesink location=%s/a.ogg" % d): raise unittest.SkipTest("GStreamer cannot make or fetch the test files here")
        cls.server = Server(("127.0.0.1", 0), Site); cls.at = "http://127.0.0.1:%d/" % cls.server.server_port
        threading.Thread(target=cls.server.serve_forever, daemon=True).start(); cls.addClassCleanup(cls.server.server_close); cls.addClassCleanup(cls.server.shutdown)

    def setUp(self): self.said = []; self.e = media.Engine(lambda what, *a: self.said.append(what)); self.addCleanup(self.e.close)

    def check(self, **k):
        e = self.e; e.load(self.at + "v.webm", **k); self.assertTrue(spin(lambda: e.picture and e.length)); self.assertTrue(e.video and e.can_seek); self.assertAlmostEqual(e.length / S, 3, delta=.2)
        e.pause(); spin(lambda: False, .3); e.seek(2 * S); self.assertTrue(spin(lambda: not e._seeking and abs(e.position() / S - 2) < .1), e.position())
        self.said.clear(); e.frame(1); self.assertTrue(spin(lambda: "frame" in self.said)); e.set_volume(.5); e.set_mute(True)
        e.play(); self.assertTrue(spin(lambda: "ended" in self.said)); self.assertNotIn("error", self.said)

    def test_plain_file(self): self.check()

    def test_picture_and_sound_apart(self):
        h = {"Referer": "http://page/", "User-Agent": "Test/1", "Accept-Encoding": "br"}
        self.check(parts=((self.at + "shy/v.webm", h), (self.at + "shy/a.webm", h))); self.assertEqual(len(self.e.tracks("audio")), 1)

    def test_radio(self):
        self.assertTrue(media.in_pieces(self.at + "a.ogg")); self.assertFalse(media.in_pieces(self.at + "radio/a.ogg") or media.in_pieces(self.at + "none"))
        self.e.load(self.at + "radio/a.ogg"); self.assertTrue(spin(lambda: self.e.position() > S)); self.assertNotIn("error", self.said)

    def test_pause_before_it_starts(self):
        e = self.e; e.load(self.at + "v.webm"); e.pause(); self.assertTrue(spin(lambda: e.picture and e.length)); self.assertEqual(e.want, "paused"); e.stop(); e.load(self.at + "v.webm"); e.load(self.at + "a.webm"); self.assertTrue(spin(lambda: e.length)); self.assertFalse(e.video)

    def test_missing_sound(self):
        self.e.load("x", parts=((self.at + "v.webm", {}), (self.at + "none.webm", {}))); self.assertTrue(spin(lambda: "error" in self.said)); self.assertEqual(self.e.want, "stopped")

    def test_window(self):
        """From the address of a page to a film that plays, with a list of pages on the way."""
        bin_ = TMP.name + "/bin"; os.makedirs(bin_, exist_ok=True); old = os.environ["PATH"]; self.addCleanup(os.environ.__setitem__, "PATH", old)
        film = dict(title="A Film", uploader="Ann", duration=3, requested_formats=[dict(url=self.at + "v.webm"), dict(url=self.at + "a.webm")])
        pages = {"https://site.test/list": dict(_type="playlist", entries=[dict(url="https://site.test/1", title="First"), dict(url="https://site.test/2", title="Second")]), "https://site.test/1": film}
        with open(bin_ + "/yt-dlp", "w") as f:
            f.write("#!%s\nimport json, sys\nif '--js-runtimes' in sys.argv: sys.exit('yt-dlp: error: no such option: --js-runtimes')\np = %r.get(sys.argv[-1])\nassert sys.argv[-2] == '--'\nprint(json.dumps(p)) if p else sys.exit('ERROR: [x] 2: Video unavailable')\n" % (sys.executable, pages))
        os.chmod(bin_ + "/yt-dlp", 0o755); os.environ["PATH"] = bin_ + ":" + old
        app = the_app(); w = player.PlayerWindow(app); self.addCleanup(w.destroy)
        w.append(["ytdl://https://site.test/list"], play=True); self.assertTrue(w.asking); self.assertEqual(w.sub_text(), "Finding the video…")
        self.assertTrue(spin(lambda: w.engine.picture and w.engine.length)); self.assertEqual([r[player.TITLE] for r in w.store], ["A Film", "Second"]); self.assertEqual((w.title_text(), w.sub_text()), ("A Film", "Ann"))
        self.assertTrue(w.film); self.assertEqual(w.uri, "ytdl://https://site.test/1"); self.assertIsNone(w.engine.coming); self.assertEqual(w.facts()["Source"], "https://site.test/1")
        said, player_alert = [], player.alert; player.alert = lambda p, *a, **k: said.append(a); self.addCleanup(setattr, player, "alert", player_alert)
        w.failed = 9; w.act_next(); self.assertTrue(spin(lambda: said)); self.assertIn("Video unavailable.", said[0][1]); self.assertIsNone(w.asking)
        w.play_row(player.Gtk.TreePath(0)); w.act_stop(); spin(lambda: False, .6); self.assertEqual((w.asking, w.want), (None, "stopped"))
        os.environ["PATH"] = "/nowhere"; said.clear(); w.failed = 9; w.play_row(player.Gtk.TreePath(0)); self.assertTrue(spin(lambda: said)); self.assertIn("Install the package yt-dlp", said[0][1])


class Neighbours(unittest.TestCase):
    """Previous and next in Preview go the way the Finder sorts."""

    def setUp(self):
        d = self.d = tempfile.mkdtemp(dir=TMP.name); pb = GdkPixbuf.Pixbuf.new(GdkPixbuf.Colorspace.RGB, False, 8, 300, 300); pb.fill(0xff0000ff)
        for k, (n, w) in enumerate((("b10.png", 200), ("b9.png", 300), ("a.jpg", 20))): pb.scale_simple(w, w, 0).savev(d + "/" + n, "jpeg" if n.endswith("jpg") else "png", [], []); os.utime(d + "/" + n, (1e9, 1e9 + (k * 7 % 3) * 1000))
        with open(d + "/note.txt", "w") as f: f.write("x")
        os.mkdir(d + "/dir.png"); self.addCleanup(conf.set_many, "finder", dict(sort="name", sort_reversed=False))

    def order(self, by, rev): conf.set_many("finder", dict(sort=by, sort_reversed=rev)); return [os.path.basename(p) for p in model.files_in(self.d, lambda n: n.endswith("g"))]

    def test_orders(self):
        for by in ("name", "date", "size", "kind"):
            f = model.Folder("file://" + self.d, lambda f: None); self.assertTrue(spin(lambda: not f.loading)); f.close()
            for rev in (False, True): got = self.order(by, rev); self.assertEqual(got, [i.name for i in model.ordered(f.shown(), by, rev) if i.name.endswith("g") and not i.is_dir], (by, rev))
        self.assertEqual(self.order("name", False), ["a.jpg", "b9.png", "b10.png"]); self.assertEqual(self.order("name", True), ["b10.png", "b9.png", "a.jpg"])

    def test_window(self):
        self.order("name", False); app = the_app()
        w = preview.Viewer(app, self.d + "/b9.png"); self.addCleanup(w.destroy); here = lambda: os.path.basename(w.path)
        w.act_next(); self.assertEqual(here(), "b10.png"); w.act_previous(); self.assertEqual(here(), "b9.png")
        w.act_sidebar(); self.order("name", True); self.assertTrue(spin(lambda: w.kin[0].endswith("b10.png")), "an open window follows the Finder")
        self.assertEqual(here(), "b9.png"); w.act_next(); self.assertEqual(here(), "a.jpg"); self.assertEqual([os.path.basename(r.target) for r in w.thumbs.get_children()], ["b10.png", "b9.png", "a.jpg"])


if __name__ == "__main__": unittest.main()
