import unittest

from gi.repository import GLib

from cheetah import glyphs


def table():
    rows = [([0x1F600], "grinning face", ["happy", "smile"], 0), ([0x1F44D, 0], "thumbs up", ["yes"], 1), ([0x1F3F4, 0xE0067], "flag", ["x"], 9), ([0x1F3FB], "light", [], 2)]
    return GLib.Variant("a(ausasu)", rows).get_data_as_bytes()


class Glyphs(unittest.TestCase):
    def setUp(self): self.lib = glyphs.Library(glyphs.parse_emoji(table()))

    def test_table(self):
        self.assertEqual([i.name for i in self.lib.emoji()], ["grinning face", "thumbs up", "flag"])          # components are left out
        self.assertEqual(glyphs.parse_emoji(GLib.Bytes.new(b"\x01\x02\x03")), [])

    def test_tone(self):
        thumb = self.lib.items("People & Body")[0]
        self.assertEqual(thumb.text(0), "\U0001F44D")
        self.assertEqual(thumb.text(3), "\U0001F44D\U0001F3FD")
        self.assertIs(self.lib.find(thumb.text(5)), thumb)

    def test_search(self):
        self.assertEqual(self.lib.search("happy")[0].name, "grinning face")
        self.assertEqual(self.lib.search("rightwards arrow")[0].text(), "→")
        self.assertEqual(self.lib.search("U+20AC")[0].name, "euro sign")
        self.assertEqual(self.lib.search("é")[0].name, "latin small letter e with acute")
        self.assertEqual(self.lib.search("U+D800"), [])
        self.assertEqual(self.lib.search("zzzz"), [])

    def test_blocks(self):
        for name, _, _ in glyphs.BLOCKS:
            items = self.lib.items(name)
            self.assertTrue(items, name)
            self.assertFalse(any(glyphs.SEP in i.text() for i in items), name)

    def test_recent(self):
        v = ""
        for i in range(50): v = glyphs.recent_add(v, chr(0x2190 + i))
        v = glyphs.recent_add(v, chr(0x2190 + 30))
        got = glyphs.recent_list(v)
        self.assertEqual((len(got), got[0]), (40, chr(0x2190 + 30)))
        self.assertEqual(len(set(got)), 40)
        self.assertEqual(glyphs.codepoints("é→"), "U+00E9 U+2192")


if __name__ == "__main__": unittest.main()
