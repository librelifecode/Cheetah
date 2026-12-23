"""The accent colours: one table for the programs, the themes and the desktop pictures.

src/accent.h holds the same colours for the window manager and the lock screen; a test
compares the two. After a change here run "make assets"."""
from typing import NamedTuple


class Accent(NamedTuple):
    title: str
    rgb: tuple          # selections, and whatever a program paints in the accent
    gel: tuple          # a pressed gel button from top to bottom: light, deep, glow

    @property
    def theme(self): return "Cheetah" if self.title == "Blue" else "Cheetah-" + self.title

    @property
    def picture(self): return "Aqua %s.jpg" % self.title


def hexed(s): return tuple(int(s[i:i + 2], 16) / 255 for i in (1, 3, 5))
def mix(a, b, k): return tuple(x + (y - x) * k for x, y in zip(a, b))
def _made(title, select, gel): return Accent(title, hexed(select), (mix(hexed(gel), (1, 1, 1), .40), hexed(gel), mix(hexed(gel), (1, 1, 1), .50)))


ACCENTS = {
    "blue": Accent("Blue", (.18, .44, .82), ((.55, .75, .97), (.25, .52, .90), (.65, .90, 1))),
    "purple": _made("Purple", "#8453c4", "#9a6be0"),
    "pink": _made("Pink", "#c9488a", "#e873ae"),
    "red": _made("Red", "#cb3d36", "#e8605a"),
    "orange": _made("Orange", "#c4620f", "#f0913a"),
    "green": _made("Green", "#3b8736", "#5fb850"),
    "teal": _made("Teal", "#1a828b", "#35aeb8"),
    "graphite": Accent("Graphite", (.33, .40, .49), ((.62, .66, .73), (.45, .50, .58), (.78, .82, .87))),
}


def get(name): return ACCENTS.get(name, ACCENTS["blue"])


def theme_name(name, plain=False, dark=False): return get(name).theme + ("-Plain" if plain else "") + ("-Dark" if dark else "")
