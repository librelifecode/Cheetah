#!/usr/bin/env python3
"""The player's engine, and the parts of Preview, Sherlock and Process Viewer that work without a window. Needs a display (any)."""
import os
import subprocess
import sys
import tempfile
import time
import unittest

TMP = tempfile.TemporaryDirectory(prefix="cheetah-test-")
os.environ.setdefault("CHEETAH_CONFIG", TMP.name + "/cheetah.conf")
os.environ["CHEETAH_AUDIO_SINK"] = "fakesink"
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
import cairo                                                             # noqa: E402

from cheetah import media                                                # noqa: E402
from cheetah.apps import preview, processviewer, sherlock                # noqa: E402
from cheetah.ui import GdkPixbuf, GLib                                   # noqa: E402

Gst, S = media.Gst, media.SECOND


def spin(until, limit=10):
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


def touch(p, text=""):
    os.makedirs(os.path.dirname(p), exist_ok=True)
    with open(p, "w") as f: f.write(text)
    return p


class ScreenshotsFolder(unittest.TestCase):
    GRAB = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "build", "cheetah-grab")

    def tidy(self, *files):
        """A home with these files in Pictures, after Grab has tidied it: what is in Pictures then."""
        home = tempfile.mkdtemp(dir=TMP.name); pics = home + "/Pictures"; os.makedirs(pics)
        for f in files: touch(pics + "/" + f, f)
        env = dict(os.environ, HOME=home, XDG_CONFIG_HOME=home + "/.config", CHEETAH_CONFIG=home + "/cheetah.conf")
        subprocess.run([self.GRAB, "--tidy-folder"], env=env, check=True, timeout=30)
        found = {}
        for d, _, names in os.walk(pics):
            for n in names:
                with open(d + "/" + n) as f: found[os.path.relpath(d + "/" + n, pics)] = f.read()
        return found

    def test_old_folder_is_renamed(self):
        self.assertEqual(self.tidy("screenshots/Picture 1.png"), {"Screenshots/Picture 1.png": "screenshots/Picture 1.png"})

    def test_both_folders_are_joined_without_losing_a_picture(self):
        self.assertEqual(self.tidy("screenshots/Picture 1.png", "screenshots/Picture 2.png", "Screenshots/Picture 1.png"),
                         {"Screenshots/Picture 1.png": "Screenshots/Picture 1.png", "Screenshots/Picture 1 (2).png": "screenshots/Picture 1.png",
                          "Screenshots/Picture 2.png": "screenshots/Picture 2.png"})


class Lists(unittest.TestCase):
    def test_order(self):
        o = media.Order(); self.assertEqual([o.step(-1, 3), o.step(0, 3), o.step(2, 3), o.step(0, 3, -1), o.step(0, 0)], [0, 1, None, None, None])
        o.repeat = "all"; self.assertEqual([o.step(2, 3), o.step(0, 3, -1), o.peek(2, 3)], [0, 2, 0])
        o.repeat = "one"; self.assertEqual(o.peek(1, 3), 1)

    def test_shuffle_plays_everything_once(self):
        o = media.Order(shuffle=True); now, seen = 4, [4]
        while True:
            ahead = o.peek(now, 9); k = o.step(now, 9)
            if k is None: break
            if ahead is not None: self.assertEqual(ahead, k)
            seen.append(k); now = k
        self.assertEqual(sorted(seen), list(range(9))); self.assertEqual(o.step(now, 9, -1), seen[-2])

    def test_files(self):
        d = TMP.name + "/lists"
        for n in ("b 10.mp3", "b 9.mp3", "note.txt", "film.mkv", "film.en.srt", "filmed.srt"): touch(d + "/" + n)
        self.assertEqual([os.path.basename(p) for p in media.expand([d])], ["b 9.mp3", "b 10.mp3", "film.mkv"])
        a, b = touch(d + "/x/a.m3u", "#EXTM3U\n../b 9.mp3\nmissing.mp3\nhttp://host/s\n"), touch(d + "/x/b.pls", "[playlist]\nFile1=../film.mkv\nTitle1=x\n")
        self.assertEqual([os.path.basename(p) for p in media.expand([a, b])], ["b 9.mp3", "s", "film.mkv"])
        self.assertEqual(media.subtitles_for(d + "/film.mkv"), d + "/film.en.srt"); self.assertIsNone(media.subtitles_for(d + "/b 9.mp3"))
        self.assertEqual([media.clock(n * S) for n in (-1, 5, 65, 3661)], ["0:00", "0:05", "1:05", "1:01:01"])
        self.assertEqual([media.fit_in((1920, 1080), b) for b in ((960, 900), (4000, 1080))], [(960, 540), (1920, 1080)])


class Playing(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        d = cls.d = TMP.name
        ok = make("videotestsrc num-buffers=90 ! video/x-raw,width=320,height=180,framerate=30/1 ! theoraenc ! oggmux ! filesink location=%s/film.ogv" % d) \
            and all(make("audiotestsrc num-buffers=60 freq=%d ! audioconvert ! vorbisenc ! oggmux ! filesink location=%s/%d.ogg" % (f, d, f)) for f in (300, 500))
        if not ok: raise unittest.SkipTest("GStreamer cannot make the test files here")

    def setUp(self): self.said = []; self.e = media.Engine(lambda what, *a: self.said.append(what)); self.addCleanup(self.e.close)
    def uri(self, n): return GLib.filename_to_uri(self.d + "/" + n)

    def test_movie(self):
        e = self.e; e.show_in(160, 160); e.load(self.uri("film.ogv"))
        self.assertTrue(spin(lambda: e.picture and e.length and e.picture.get_width() == 160)); self.assertEqual(e.shape, (320, 180)); self.assertEqual(e.picture.get_height(), 90)
        self.assertAlmostEqual(e.length / S, 3, delta=.2); self.assertTrue(e.video)
        e.pause(); spin(lambda: False, .2); self.said.clear(); e.seek(2 * S); self.assertTrue(spin(lambda: "frame" in self.said)); spin(lambda: False, .2)
        at = e.position(); self.assertAlmostEqual(at / S, 2, delta=.1)
        e.show_in(1000, 1000); self.assertTrue(spin(lambda: e.picture.get_width() == 320), "a paused movie follows the size, and is never enlarged")
        e.play(); self.assertTrue(spin(lambda: "ended" in self.said))

    def test_songs_run_on(self):
        e = self.e; e.coming = self.uri("500.ogg"); e.load(self.uri("300.ogg"))
        self.assertTrue(spin(lambda: "moved" in self.said)); self.assertNotIn("ended", self.said); self.assertEqual(e.uri, self.uri("500.ogg")); self.assertFalse(e.video)
        e.coming = None; self.assertTrue(spin(lambda: "ended" in self.said))

    def test_languages(self):
        voice = "audiotestsrc num-buffers=130 freq=%d ! audioconvert ! vorbisenc ! taginject tags=language-code=%s ! m. "
        if not make("matroskamux name=m ! filesink location=%s/two.mkv videotestsrc num-buffers=90 ! video/x-raw,width=320,height=180,framerate=30/1 ! theoraenc ! m. " % self.d + voice % (300, "en") + voice % (500, "fr")): self.skipTest("no Matroska here")
        p = touch(self.d + "/two.srt", "1\n00:00:00,000 --> 00:00:09,000\n<i>Hello</i>\n"); e = self.e; e.load(self.uri("two.mkv"), p)
        self.assertTrue(spin(lambda: e.length and len(e.tracks("audio")) == 2)); self.assertEqual((e.track("audio"), e.tracks("text"), e.track("text")), (0, ["two.srt"], 0)); self.assertEqual(e.line(), "<i>Hello</i>")
        e.pause(); e.pick_track("audio", 1); self.assertTrue(spin(lambda: e._changing is None)); self.assertEqual(e.track("audio"), 1)
        e.pick_track("text", -1); self.assertEqual((e.line(), e.track("text"), e.reading), ("", -1, False)); e.pick_track("text", 0); self.assertTrue(e.line())
        e.play(); self.assertTrue(spin(lambda: "ended" in self.said)); self.assertNotIn("error", self.said)

    def test_subtitle_files(self):
        def read(name, text, code="utf-8", fps=25):
            with open(self.d + "/" + name, "wb") as f: f.write(text.encode(code))
            return [(round(a / S, 2), round(b / S, 2), t) for a, b, t in media.read_subtitles(self.d + "/" + name, fps)]
        two = "2\r\n01:00:03,000 --> 01:00:04,000\r\n<b>x <i>y</b>\r\n\r\n1\r\n00:00:01,500 --> 00:00:02,000 X1:3\r\n<font color=red>caf\u00e9</font> & 1 < 2\r\n- two\r\n"
        for code in ("utf-8", "cp1252", "utf-16"): self.assertEqual(read("a.srt", two, code), [(1.5, 2, "caf\u00e9 &amp; 1 &lt; 2\n- two"), (3603, 3604, "<b>x <i>y</i></b>")])
        self.assertEqual(read("a.vtt", "WEBVTT\n\nNOTE hi\n\n00:01.000 --> 00:02.000 align:start\n<v Bob>Hi</v> &amp; bye\n"), [(1, 2, "Hi &amp; bye")])
        self.assertEqual(read("a.ass", "[Events]\nFormat: Layer, Start, End, Style, Text\nDialogue: 0,0:00:01.00,0:00:02.50,Default,{\\an8}One, two\\Nthree\n"), [(1, 2.5, "One, two\nthree")])
        self.assertEqual(read("a.sub", "{25}{50}Hello|there\n"), [(1, 2, "Hello\nthere")])
        for bad in ("", "\0\0binary"): self.assertRaises(ValueError, read, "b.sub", bad)

    def test_damage(self):
        touch(self.d + "/bad.mp3", "this is not music"); self.e.load(self.uri("bad.mp3"))
        self.assertTrue(spin(lambda: "error" in self.said)); self.assertEqual(self.e.want, "stopped")


class Previews(unittest.TestCase):
    def test_a_photo_is_scaled_once(self):
        pb = GdkPixbuf.Pixbuf.new(GdkPixbuf.Colorspace.RGB, False, 8, 800, 600); pb.fill(0xff8000ff); p = TMP.name + "/photo.png"; pb.savev(p, "png", [], [])
        d = preview.Picture(p); s = cairo.ImageSurface(cairo.FORMAT_RGB24, 300, 300)
        d.paint(cairo.Context(s), 1, .25, None); first = d.ready[2]; self.assertEqual((first.get_width(), first.get_height()), (200, 150))
        d.paint(cairo.Context(s), 1, .25, None); self.assertIs(d.ready[2], first)
        s.flush(); at = lambda x, y: bytes(s.get_data()[y * s.get_stride() + x * 4:][:3]); self.assertEqual((at(190, 140), at(210, 140)), (b"\x00\x80\xff", b"\0\0\0"))
        d.change(pb.rotate_simple(GdkPixbuf.PixbufRotation.CLOCKWISE)); d.paint(cairo.Context(s), 1, .25, None); self.assertEqual(d.ready[2].get_width(), 150)

    @unittest.skipUnless(GLib.find_program_in_path("pdftoppm"), "poppler-utils is not installed")
    def test_pdf_pages(self):
        p = TMP.name + "/two.pdf"; s = cairo.PDFSurface(p, 144, 72); c = cairo.Context(s); c.show_page(); c.set_source_rgb(1, 0, 0); c.paint(); c.show_page(); s.finish()
        pb = preview.pdf_page(p, 2, "-r", "72"); self.assertEqual((pb.get_width(), pb.get_height()), (144, 72)); self.assertEqual(pb.get_pixels()[:3], b"\xff\0\0")
        with self.assertRaises(ValueError): preview.pdf_page(touch(TMP.name + "/no.pdf", "x"), 1)


class Finding(unittest.TestCase):
    def test_near_files_come_first(self):
        d = TMP.name + "/find"
        for n in ("a/b/c/x1.txt", "a/x2.txt", "x3.txt", "a/b/x4.txt", "other.txt"): touch(d + "/" + n)
        s = sherlock.Search.__new__(sherlock.Search); s.stop, s.seen = False, 0
        s.q = dict(name="X*", text="", where=[d], kind=None, days=0, size=0, hidden=False)
        self.assertEqual([os.path.basename(h[0]) for h in s.walk()], ["x3.txt", "x2.txt", "x4.txt", "x1.txt"])


class Processes(unittest.TestCase):
    def test_a_second_look_agrees_with_the_first(self):
        a = processviewer.Proc(os.getpid()); b = processviewer.Proc(os.getpid(), a); c = processviewer.Proc(os.getpid(), b)
        for k in ("name", "cmd", "user", "uid", "start"): self.assertEqual({getattr(x, k) for x in (a, b, c)}, {getattr(a, k)})


if __name__ == "__main__": unittest.main()
