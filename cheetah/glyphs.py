"""The characters and emoji Characters offers, and searching them. No GTK widgets here."""
import unicodedata

from gi.repository import Gio, GLib

EMOJI_PATH = "/org/gtk/libgtk/emoji/en.data"
GROUPS = ((0, "Smileys & Emotion"), (1, "People & Body"), (3, "Animals & Nature"), (4, "Food & Drink"), (5, "Travel & Places"),
          (6, "Activities"), (7, "Objects"), (8, "Emoji Symbols"), (9, "Flags"))
# name, ranges of code points (inclusive), and which general categories to keep ("" for all printable)
BLOCKS = (
    ("Arrows", ((0x2190, 0x21FF), (0x27F0, 0x27FF), (0x2900, 0x297F), (0x2B00, 0x2B11)), ""),
    ("Currency", ((0x24, 0x24), (0xA2, 0xA5), (0x58F, 0x58F), (0x60B, 0x60B), (0x9F2, 0x9F3), (0xE3F, 0xE3F), (0x20A0, 0x20C0), (0xFDFC, 0xFDFC)), "Sc"),
    ("Maths", ((0x2B, 0x2B), (0x3C, 0x3E), (0xAC, 0xAC), (0xB1, 0xB1), (0xD7, 0xD7), (0xF7, 0xF7), (0x2200, 0x22FF), (0x27C0, 0x27EF), (0x2980, 0x29FF)), ""),
    ("Numbers", ((0xB2, 0xB3), (0xB9, 0xB9), (0xBC, 0xBE), (0x2070, 0x209C), (0x2150, 0x218B), (0x2460, 0x24FF)), ""),
    ("Punctuation", ((0x21, 0x2F), (0x3A, 0x40), (0x5B, 0x60), (0x7B, 0x7E), (0xA1, 0xBF), (0x2010, 0x205E), (0x2E00, 0x2E4F)), "P"),
    ("Latin with Accents", ((0xC0, 0x24F), (0x1E00, 0x1EFF)), "L"),
    ("Greek", ((0x370, 0x3FF),), "L"),
    ("Cyrillic", ((0x400, 0x52F),), "L"),
    ("Symbols", ((0xA6, 0xA9), (0xAE, 0xB0), (0xB6, 0xB6), (0x2100, 0x214F), (0x2600, 0x26FF), (0x2700, 0x27BF)), "S"),
    ("Shapes", ((0x25A0, 0x25FF), (0x2B12, 0x2B59)), ""),
    ("Box Drawing", ((0x2500, 0x259F),), ""),
    ("Technical", ((0x2300, 0x23FF), (0x2400, 0x2426)), ""),
)
TONES = ("Default", "Light", "Medium-Light", "Medium", "Medium-Dark", "Dark")
SEP = " "                       # between recently used glyphs: no glyph has a space in it
MAX_RECENT = 40


class Item:
    __slots__ = ("codes", "name", "words", "group")

    def __init__(self, codes, name, words=(), group=""):
        self.codes, self.name, self.words, self.group = tuple(codes), name, tuple(words), group

    def text(self, tone=0):
        """The glyph itself. A 0 in the codes is where the skin tone goes."""
        return "".join(chr(c or 0x1F3FA + tone) for c in self.codes if c or tone)

    def has_tones(self): return 0 in self.codes


def parse_emoji(data):
    """GTK's table of emoji: (codes, name, keywords, group) for each, whichever of its layouts it uses."""
    for kind in ("a(ausasu)", "a(auss)", "a(aussasu)", "a(ausas)"):
        v = GLib.Variant.new_from_bytes(GLib.VariantType(kind), data, False)
        if not v.is_normal_form() or not v.n_children(): continue
        names = dict(GROUPS)
        out = []
        for i in range(v.n_children()):
            row = v.get_child_value(i).unpack()
            words = next((x for x in row[2:] if isinstance(x, list)), [])
            group = row[-1] if isinstance(row[-1], int) else 8
            codes = list(row[0])
            if len(codes) == 1 and codes[0] < 0x3300: codes.append(0xFE0F)       # old symbols need asking to be in colour
            if group in names: out.append(Item(codes, row[1], words, names[group]))
        return out
    return []


def emoji():
    try: return parse_emoji(Gio.resources_lookup_data(EMOJI_PATH, 0))
    except GLib.Error: return []


def block(name):
    for title, ranges, keep in BLOCKS:
        if title != name: continue
        out = []
        for a, b in ranges:
            for c in range(a, b + 1):
                cat = unicodedata.category(chr(c))
                if cat[0] in "CZM" or (keep and not cat.startswith(keep)): continue
                n = unicodedata.name(chr(c), "")
                if n: out.append(Item((c,), n.lower(), (), title))
        return out
    return []


class Library:
    """Everything, read when it is first wanted."""

    def __init__(self, emoji_items=None):
        self._emoji, self._blocks, self._index = emoji_items, {}, None

    def categories(self):
        have = {i.group for i in self.emoji()}
        return [n for _, n in GROUPS if n in have] + [b[0] for b in BLOCKS]

    def emoji(self):
        if self._emoji is None: self._emoji = emoji()
        return self._emoji

    def items(self, category):
        if category in {n for _, n in GROUPS}: return [i for i in self.emoji() if i.group == category]
        if category not in self._blocks: self._blocks[category] = block(category)
        return self._blocks[category]

    def everything(self):
        out = list(self.emoji())
        for b in BLOCKS: out += self.items(b[0])
        return out

    def find(self, text):
        """The item for a glyph, in any skin tone."""
        if self._index is None:
            self._index = {}
            for i in self.everything(): self._index.setdefault(i.text(0).replace("\ufe0f", ""), i)
        bare = "".join(c for c in text if not 0x1F3FB <= ord(c) <= 0x1F3FF).replace("\ufe0f", "")
        item = self._index.get(bare or text)
        if item: return item
        return Item(map(ord, text), unicodedata.name(text[0], "character").lower()) if text else None

    def search(self, query, limit=600):
        """Every word must begin a word of the name or a keyword. A glyph or "U+2192" finds itself."""
        q = query.strip().lower()
        if not q: return []
        if q.startswith("u+"):
            try: c = int(q[2:], 16); return [self.find(chr(c))] if 31 < c < 0x110000 and not 0xD800 <= c < 0xE000 else []
            except ValueError: return []
        if not q.isascii(): return [self.find(query.strip())]
        words = q.split()
        best, rest, seen = [], [], set()
        for i in self.everything():
            key = i.text(0)
            if key in seen: continue
            hay = " " + " ".join((i.name.lower(),) + i.words).replace("-", " ")
            if all(" " + w in hay or w in i.words for w in words):
                seen.add(key)
                (best if all(" " + w + " " in " " + i.name.lower() + " " for w in words) else rest).append(i)
        return (best + rest)[:limit]


def recent_list(value): return [g for g in value.split(SEP) if g][:MAX_RECENT]


def recent_add(value, glyph):
    return SEP.join(([glyph] + [g for g in recent_list(value) if g != glyph])[:MAX_RECENT])


def codepoints(text): return " ".join("U+%04X" % ord(c) for c in text if c != "\ufe0f")
