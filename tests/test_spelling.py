"""Spelling: what counts as a word, which dictionary is taken, and the marks in a text view."""
import os
import sys
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
import gi                                                                  # noqa: E402
gi.require_version("Gtk", "3.0")
from gi.repository import GLib, Gtk                                        # noqa: E402
from cheetah import spelling                                               # noqa: E402

ENGLISH = "en_US" in spelling.enchant().tags()


class Known:
    """A dictionary of a few words."""
    def __init__(self, *w): self.w = set(w)
    def right(self, w): return w in self.w


class Text(unittest.TestCase):
    def wrong(self, t, *known): return [t[a:b] for a, b in spelling.mistakes(t, Known(*known))]

    def test_words(self):
        self.assertEqual(self.wrong("Helo, big wrld!", "big"), ["Helo", "wrld"])
        self.assertEqual(self.wrong("don’t (dont) “naïve”", "don’t"), ["dont", "naïve"])
        self.assertEqual(self.wrong("well-knwon", "well"), ["knwon"])

    def test_what_is_not_prose(self): self.assertEqual(self.wrong("http://exmple.com me@exmple.com www.exmple.com /usr/shre ~/fiels some_nme foo.py 12kg a/b"), [])

    def test_which_dictionary(self):
        have = ["de_AT", "de_DE", "en_GB", "en_US", "fr"]
        for want, loc, got in (("fr", ["en_GB"], "fr"), ("xx", ["en_GB.UTF-8", "en_GB", "en", "C"], "en_GB"), ("", ["en"], "en_US"), ("", ["de"], "de_DE"), ("", ["de_CH"], "de_DE"), ("", ["fr_CA"], "fr"), ("", ["ja_JP"], ""), ("", ["C"], "")):
            self.assertEqual(spelling.pick(want, have, loc), got, (want, loc))


@unittest.skipUnless(ENGLISH, "needs an English dictionary")
class English(unittest.TestCase):
    def test_dictionary(self):
        w = spelling.Words("en_US")
        self.assertTrue(w.right("sentence") and w.right("don’t") and w.right("NATO") and w.right("cheetahWM")); self.assertFalse(w.right("sentense"))
        self.assertIn("sentence", w.suggest("sentense")); self.assertIn("doesn’t", w.suggest("dosn’t"))
        w.accept("sentense", False); self.assertTrue(w.right("sentense"))


@unittest.skipUnless(ENGLISH and Gtk.init_check()[0], "needs a display and an English dictionary")
class View(unittest.TestCase):
    def setUp(self):
        spelling.conf.set("spelling", "language", "en_US"); spelling.conf.set("spelling", "textedit", True)
        self.v = Gtk.TextView(); self.b = self.v.get_buffer(); self.c = spelling.Checker(self.v, "textedit")

    def tearDown(self): self.c.close()

    def marked(self):
        end = GLib.get_monotonic_time() + 3000000
        while (self.c.dirty or self.c.timer or self.c.idle) and GLib.get_monotonic_time() < end: GLib.main_context_default().iteration(False)
        out, i = [], self.b.get_start_iter()
        while True:
            if i.starts_tag(self.c.tag): j = i.copy(); j.forward_to_tag_toggle(self.c.tag); out.append(i.get_text(j)); i = j
            elif not i.forward_to_tag_toggle(self.c.tag): return out

    def test_marks_follow_the_text(self):
        self.b.set_text("A quik fox.\nIt jumps ovre it."); self.assertEqual(self.marked(), ["quik", "ovre"])
        a, b = self.c.word_at(self.b.get_iter_at_offset(3)); self.assertEqual(a.get_text(b), "quik")
        self.c.replace(a.get_offset(), b.get_offset(), "quick"); self.assertEqual(self.marked(), ["ovre"])
        self.b.insert(self.b.get_start_iter(), "Teh end. "); self.assertEqual(self.marked(), ["Teh", "ovre"])

    def test_next_goes_round(self):
        self.b.set_text("Teh fox\njumps ovre"); self.b.place_cursor(self.b.get_start_iter()); got = []
        for _ in range(3): x, y = self.c.next(); got.append(x.get_text(y))
        self.assertEqual(got, ["Teh", "ovre", "Teh"])
        self.b.set_text("All is well."); self.assertIsNone(self.c.next())

    def test_long_text_and_switch(self):
        self.b.set_text("good words\n" * 1000 + "bda"); self.assertEqual(self.marked(), ["bda"])
        spelling.conf.set("spelling", "textedit", False); self.c.settings(); self.assertEqual(self.marked(), [])


if __name__ == "__main__": unittest.main()
