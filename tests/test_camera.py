import datetime
import os
import tempfile
import unittest

import cairo
import gi
gi.require_version("Gst", "1.0")
from gi.repository import GLib, Gst  # noqa: E402

from cheetah.apps import camera  # noqa: E402

Gst.init(None)


def run_until(ready, seconds=10):
    end = GLib.get_monotonic_time() + seconds * 1e6
    while not ready() and GLib.get_monotonic_time() < end: GLib.MainContext.default().iteration(False)


class Files(unittest.TestCase):
    def test_names_never_overwrite(self):
        with tempfile.TemporaryDirectory() as d:
            when = datetime.datetime(2026, 12, 23, 14, 5, 10)
            a, b = (camera.new_file(d, "Photo", ".jpg", when) for _ in range(2))
            self.assertEqual(os.path.basename(a), "Photo 2026-12-23 at 14.05.10.jpg")
            self.assertEqual(os.path.basename(b), "Photo 2026-12-23 at 14.05.10 2.jpg")
            self.assertEqual(len(camera.taken(d)), 2)

    def test_four(self):
        shots = [cairo.ImageSurface(cairo.FORMAT_RGB24, 40, 30) for _ in range(4)]
        out = camera.square_four(shots)
        self.assertEqual((out.get_width(), out.get_height()), (104, 84))

    def test_format(self):
        self.assertEqual(camera.movie_format(lambda n: True)[0], ".webm")
        self.assertEqual(camera.movie_format(lambda n: n != "vp8enc")[0], ".ogv")
        self.assertIsNone(camera.movie_format(lambda n: False))


class Pipelines(unittest.TestCase):
    """With the test sources; no camera and no screen are needed."""

    def test_every_effect_and_a_film(self):
        got, failed, keys = {}, [], camera.effects()
        feed = camera.Feed(None, keys, True, got.__setitem__, failed.append)
        try: run_until(lambda: len(got) == len(keys) or failed)
        finally: feed.stop()
        self.assertEqual((failed, sorted(got)), ([], sorted(keys)))
        fmt = camera.movie_format()
        if not fmt: self.skipTest("no encoder")
        os.environ["CHEETAH_CAMERA_TEST"] = "1"
        with tempfile.TemporaryDirectory() as d:
            done, frame = [], cairo.ImageSurface(cairo.FORMAT_RGB24, 320, 240)
            film = camera.Film(os.path.join(d, "a" + fmt[0]), 320, 240, fmt, lambda p, e: done.append((e, os.path.getsize(p))))
            for _ in range(20):
                film.add(frame)
                run_until(lambda: False, .05)
            film.stop()
            run_until(lambda: done)
            self.assertEqual(done[0][0], None)
            self.assertGreater(done[0][1], 1000)


if __name__ == "__main__": unittest.main()
