#!/usr/bin/env python3
"""Draws the Cheetah icon theme as SVG. All artwork is original and, like the rest of
Cheetah, under the MIT licence in LICENSE. Do not add icons from elsewhere to it.

Everything is built from a handful of glossy primitives, so the set stays
consistent: gel beads, a folder, a sheet of paper, a metal slab."""
import math, os, shutil, sys

OUT = sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(__file__), "..", "data", "icons", "Cheetah")


def mix(c, k):
    """Lighten (k>0) or darken (k<0) a #rrggbb colour."""
    v = [int(c[i:i + 2], 16) for i in (1, 3, 5)]
    v = [int(x + (255 - x) * k) if k >= 0 else int(x * (1 + k)) for x in v]
    return "#%02x%02x%02x" % tuple(v)


class Icon:
    def __init__(self):
        self.defs, self.body, self.n = [], [], 0

    def add(self, s): self.body.append(s); return self

    def grad(self, *stops, x2=0, y2=1, x1=0, y1=0):
        self.n += 1
        i = "g%d" % self.n
        s = "".join('<stop offset="%s" stop-color="%s"%s/>' % (o, c, ' stop-opacity="%s"' % a[0] if a else "")
                    for o, c, *a in stops)
        self.defs.append('<linearGradient id="%s" x1="%s" y1="%s" x2="%s" y2="%s">%s</linearGradient>' % (i, x1, y1, x2, y2, s))
        return "url(#%s)" % i

    def rgrad(self, *stops, cx=.5, cy=.5, r=.5):
        self.n += 1
        i = "g%d" % self.n
        s = "".join('<stop offset="%s" stop-color="%s"%s/>' % (o, c, ' stop-opacity="%s"' % a[0] if a else "")
                    for o, c, *a in stops)
        self.defs.append('<radialGradient id="%s" cx="%s" cy="%s" r="%s">%s</radialGradient>' % (i, cx, cy, r, s))
        return "url(#%s)" % i

    def rect(self, x, y, w, h, r=0, fill="#fff", stroke=None, sw=1, op=None, extra=""):
        return self.add('<rect x="%s" y="%s" width="%s" height="%s" rx="%s" fill="%s"%s%s %s/>' % (
            x, y, w, h, r, fill, ' stroke="%s" stroke-width="%s"' % (stroke, sw) if stroke else "",
            ' opacity="%s"' % op if op is not None else "", extra))

    def circle(self, cx, cy, r, fill="#fff", stroke=None, sw=1, op=None):
        return self.ellipse(cx, cy, r, r, fill, stroke, sw, op)

    def ellipse(self, cx, cy, rx, ry, fill="#fff", stroke=None, sw=1, op=None):
        return self.add('<ellipse cx="%s" cy="%s" rx="%s" ry="%s" fill="%s"%s%s/>' % (
            cx, cy, rx, ry, fill, ' stroke="%s" stroke-width="%s"' % (stroke, sw) if stroke else "",
            ' opacity="%s"' % op if op is not None else ""))

    def path(self, d, fill="none", stroke=None, sw=1, op=None, cap="round", extra=""):
        return self.add('<path d="%s" fill="%s"%s%s %s/>' % (
            d, fill, ' stroke="%s" stroke-width="%s" stroke-linecap="%s" stroke-linejoin="round"' % (stroke, sw, cap) if stroke else "",
            ' opacity="%s"' % op if op is not None else "", extra))

    def text(self, x, y, s, size, fill="#333", weight="bold", family="DejaVu Sans, sans-serif", anchor="middle"):
        return self.add('<text x="%s" y="%s" font-size="%s" font-weight="%s" font-family="%s" text-anchor="%s" fill="%s">%s</text>' % (
            x, y, size, weight, family, anchor, fill, s))

    def group(self, transform, fn):
        self.add('<g transform="%s">' % transform)
        fn(self)
        return self.add("</g>")

    # --- glossy primitives
    def blur(self, sd):
        self.n += 1
        self.defs.append('<filter id="f%d" x="-50%%" y="-50%%" width="200%%" height="200%%"><feGaussianBlur stdDeviation="%s"/></filter>' % (self.n, sd))
        return "url(#f%d)" % self.n

    def clip(self, d):
        self.n += 1
        self.defs.append('<clipPath id="c%d"><path d="%s"/></clipPath>' % (self.n, d))
        return "url(#c%d)" % self.n

    def shadow(self, cx=64, cy=116, rx=50, ry=7, a=.35):
        """A cast shadow, blurred like the ones under Cheetah's photo-like icons."""
        self.add('<ellipse cx="%s" cy="%s" rx="%s" ry="%s" fill="#000" opacity="%s" filter="%s"/>' % (cx, cy - 1, rx * .92, ry * .9, a * .9, self.blur(max(2, ry * .55))))
        return self.ellipse(cx, cy, rx * .7, ry * .55, self.rgrad((0, "#000", a * .8), (1, "#000", 0)))

    def sheen(self, d, a=.75):
        """The bright reflection across the top of glass and plastic."""
        return self.path(d, self.grad((0, "#fff", a), (1, "#fff", 0)))

    def ball(self, cx, cy, r, c):
        self.circle(cx, cy, r, self.grad((0, mix(c, -.45)), (.5, c), (1, mix(c, .45))), mix(c, -.6), max(1, r / 22))
        self.ellipse(cx, cy + r * .52, r * .72, r * .42, self.rgrad((0, mix(c, .8), .85), (1, mix(c, .5), 0)))
        return self.ellipse(cx, cy - r * .48, r * .66, r * .40, self.grad((0, "#fff", .92), (1, "#fff", .08)))

    def gel(self, x, y, w, h, r, c):
        self.rect(x, y, w, h, r, self.grad((0, mix(c, -.25)), (.5, c), (1, mix(c, .5))), mix(c, -.55), 1.5)
        return self.rect(x + r * .3 + 1, y + 2, w - r * .6 - 2, h * .42, min(r * .8, h * .21), self.grad((0, "#fff", .85), (1, "#fff", .12)))

    def slab(self, x, y, w, h, r=6, c="#c9ccd2"):
        return self.rect(x, y, w, h, r, self.grad((0, mix(c, .75)), (.5, c), (1, mix(c, -.22))), mix(c, -.5), 1.5)

    def svg(self):
        return ('<svg xmlns="http://www.w3.org/2000/svg" width="128" height="128" viewBox="0 0 128 128">\n<defs>%s</defs>\n%s\n</svg>\n'
                % ("".join(self.defs), "\n".join(self.body)))


# ---- shared bases --------------------------------------------------------------

def folder(emblem=None, c="#6fa8e4", open_=False):
    i = Icon().shadow(64, 108, 58, 8)
    back = i.grad((0, mix(c, .25)), (1, mix(c, -.18)))
    i.path("M12 30 q0-8 8-8 h26 q5 0 8 5 l4 7 h50 q8 0 8 8 v54 q0 6-6 6 H18 q-6 0-6-6z", back, mix(c, -.5), 1.6)
    if open_: front = "M22 52 h100 q5 0 4 5 l-9 41 q-1 6-7 6 H16 q-6 0-5-6 l7-40 q1-6 4-6z"
    else: front = "M8 46 q0-6 6-6 h100 q6 0 6 6 v52 q0 6-6 6 H14 q-6 0-6-6z"
    i.path(front, i.grad((0, mix(c, .62)), (.12, mix(c, .32)), (.6, c), (1, mix(c, .28))), mix(c, -.5), 1.6)
    for y in range(50, 100, 5): i.rect(12 if not open_ else 24, y, 104 if not open_ else 92, 1.6, 0, "#fff", op=.16)
    i.path("M13 45 q0-1 2-1 h98 q2 0 2 1", stroke="#fff", sw=2, op=.75) if not open_ else None
    if emblem: i.group("translate(64 73)", emblem)
    return i


def page(emblem=None, dog="#d9dee6"):
    i = Icon().shadow(64, 119, 44, 6)
    i.path("M24 8 h56 l24 24 v82 q0 4-4 4 H24 q-4 0-4-4 V12 q0-4 4-4z", i.grad((0, "#ffffff"), (1, "#e9edf3")), "#8b929d", 1.6)
    i.path("M80 8 v20 q0 4 4 4 h20z", i.grad((0, "#ffffff"), (1, dog), x2=1), "#8b929d", 1.6)
    if emblem: emblem(i)
    return i


def lines(i, x=32, y=46, w=60, n=8, step=8, c="#9aa7bb"):
    for k in range(n): i.rect(x, y + k * step, w * (1 if k % 4 != 3 else .6), 2.6, 1.3, c)


def screen(i, x=14, y=14, w=100, h=74, body="#dfe3ea", glass="#3f7fd1"):
    i.shadow(64, 116, 46, 6)
    i.path("M52 %d h24 l5 18 H47z" % (y + h), i.grad((0, "#aab1bd"), (1, "#e8ebf0")), "#7d8593", 1.5)
    i.ellipse(64, y + h + 20, 26, 6, i.grad((0, "#f7f8fa"), (1, "#b4bac5")), "#7d8593", 1.5)
    i.rect(x, y, w, h, 9, i.grad((0, mix(body, .6)), (1, mix(body, -.15))), "#7d8593", 1.6)
    i.rect(x + 8, y + 8, w - 16, h - 16, 3, i.grad((0, mix(glass, -.25)), (1, mix(glass, .55))), mix(glass, -.6), 1.2)
    return i


def swoosh(i, x, y, w, h):
    """The desktop's blue arcs, small."""
    i.path("M%s %s q%s -%s %s -%s v%s h-%s z" % (x, y + h * .75, w * .45, h * .55, w, h * .5, h * .75, w), "#fff", op=.28)
    i.path("M%s %s q%s %s %s -%s v%s h-%s z" % (x, y + h * .55, w * .5, h * .5, w, h * .15, h * .6, w), "#fff", op=.20)


def gear(cx, cy, r, teeth, hole):
    p = []
    for k in range(teeth * 4):
        a = math.pi * 2 * (k - .5) / (teeth * 4)
        rr = r if k % 4 in (0, 1) else r * .78
        p.append("%.2f %.2f" % (cx + rr * math.cos(a), cy + rr * math.sin(a)))
    return "M" + " L".join(p) + "z M%s %s a%s %s 0 1 0 0.01 0z" % (cx, cy - hole, hole, hole)


def paw(i, cx, cy, s, fill):
    """The Cheetah mark: a paw print."""
    for dx, dy, rx, ry, rot in ((-.62, -.18, .20, .29, -28), (-.23, -.60, .21, .31, -9), (.23, -.60, .21, .31, 9), (.62, -.18, .20, .29, 28)):
        i.add('<ellipse cx="0" cy="0" rx="%.2f" ry="%.2f" transform="translate(%.2f %.2f) rotate(%d)" fill="%s"/>' % (rx * s, ry * s, cx + dx * s, cy + dy * s, rot, fill))
    i.path("M%.2f %.2f c%.2f 0 %.2f %.2f %.2f %.2f c%.2f %.2f -%.2f %.2f -%.2f %.2f c-%.2f -%.2f -%.2f -%.2f -%.2f 0 c-%.2f %.2f -%.2f -%.2f -%.2f -%.2f c0 -%.2f %.2f -%.2f %.2f -%.2fz" % (
        cx, cy - .08 * s, .30 * s, .56 * s, .34 * s, .56 * s, .56 * s, 0 * s, .24 * s, .24 * s, .32 * s, .40 * s, .20 * s,
        .08 * s, .04 * s, .24 * s, .04 * s, .32 * s, .16 * s, .12 * s, .40 * s, .04 * s, .40 * s, .20 * s, .22 * s, .26 * s, .56 * s, .56 * s, .56 * s), fill)
    return i


# ---- the icons --------------------------------------------------------------------

ICONS = {}


def icon(*names):
    def wrap(fn):
        for n in names: ICONS[n] = fn
        return fn
    return wrap


# applications
@icon("apps/cheetah-finder", "apps/system-file-manager")
def _():
    i = Icon().shadow(64, 118, 46, 6)
    fur = i.grad((0, "#ffe9a8"), (.55, "#f3b84a"), (1, "#ffdf95"))
    for sx in (1, -1):
        i.add('<g transform="translate(64 0) scale(%d 1)">' % sx)
        i.path("M20 26 q6-20 24-16 q14 6 6 32z", fur, "#7a4a0e", 2).path("M28 26 q6-11 14-8 q6 5 2 18z", "#7a4a0e", op=.55); i.add("</g>")
    i.path("M64 16 C104 16 114 44 110 68 C106 96 86 114 64 114 C42 114 22 96 18 68 C14 44 24 16 64 16z", fur, "#7a4a0e", 2.2)
    i.path("M64 62 C80 62 92 76 90 92 C84 106 74 112 64 112 C54 112 44 106 38 92 C36 76 48 62 64 62z", "#fffaf0", op=.92)
    for x, y, r in ((64, 27, 3.6), (52, 31, 3.2), (76, 31, 3.2), (42, 27, 2.8), (86, 27, 2.8), (58, 38, 2.6), (70, 38, 2.6), (27, 58, 3), (101, 58, 3), (26, 71, 2.8), (102, 71, 2.8), (32, 83, 2.6), (96, 83, 2.6)):
        i.circle(x, y, r, "#5b3408", op=.85)
    for sx in (1, -1):
        i.add('<g transform="translate(64 0) scale(%d 1)">' % sx)
        i.path("M12 60 C10 74 18 82 20 94", stroke="#3a2106", sw=4)                       # the tear mark
        i.ellipse(22, 54, 9.5, 8, "#ffffff", "#3a2106", 2.2).ball(21, 54, 6, "#3d8fe0").circle(21, 54, 2.6, "#101820"); i.add("</g>")
    i.path("M55 74 h18 q-1 9-9 11 q-8-2-9-11z", "#3a2106").path("M64 85 V92 M64 92 q-7 8-15 3 M64 92 q7 8 15 3", stroke="#3a2106", sw=3)
    return i.path("M28 40 q8-20 36-20 t36 20 q-36-14-72 0z", i.grad((0, "#fff", .7), (1, "#fff", 0)))


@icon("apps/cheetah-preferences", "categories/preferences-system", "apps/preferences-system")
def _():
    i = Icon().shadow(64, 118, 46, 6)
    i.rect(16, 20, 48, 90, 8, i.grad((0, "#fefefe"), (.5, "#d4d8df"), (1, "#f2f4f7")), "#7f8794", 2)
    i.rect(34, 32, 12, 58, 6, "#5d6570"); i.gel(28, 40, 24, 20, 7, "#4d94e6")
    i.path(gear(80, 62, 34, 10, 11), i.grad((0, "#f7f8fa"), (.5, "#b2b9c5"), (1, "#7f8896")), "#535b68", 2, extra='fill-rule="evenodd"')
    i.path(gear(96, 98, 17, 8, 5), i.grad((0, "#f7f8fa"), (1, "#8d95a3")), "#535b68", 1.6, extra='fill-rule="evenodd"')
    return i


@icon("apps/cheetah-terminal", "apps/utilities-terminal", "apps/org.xfce.terminal")
def _():
    i = screen(Icon(), glass="#23272e")
    i.path("M22 22 h84 v14 q-42 6-84 20z", "#fff", op=.13)
    i.path("M32 40 l12 9 -12 9", stroke="#e9f3ff", sw=5)
    return i.rect(50, 60, 20, 5, 1, "#e9f3ff")


@icon("apps/cheetah-textedit", "apps/accessories-text-editor", "apps/org.xfce.mousepad")
def _():
    i = page(lambda i: lines(i, 30, 34, 56, 9))
    i.group("rotate(38 86 74)", lambda i: (
        i.rect(79, 16, 14, 84, 3, i.grad((0, "#39455a"), (.35, "#8fa0bd"), (1, "#1c2433"), x2=1, y2=0), "#121826", 1.4),
        i.path("M79 100 h14 l-7 18z", i.grad((0, "#fff3cf"), (1, "#c79a37")), "#5b430f", 1.4),
        i.rect(79, 88, 14, 6, 0, "#d9b04c")))
    return i


@icon("apps/cheetah-preview", "apps/multimedia-photo-viewer", "apps/eog", "apps/org.xfce.ristretto")
def _():
    i = Icon().shadow(64, 118, 48, 6)
    i.group("rotate(-8 56 58)", lambda i: (
        i.rect(10, 18, 86, 72, 3, "#ffffff", "#8a919c", 1.5),
        i.rect(17, 25, 72, 50, 0, i.grad((0, "#5aa6ee"), (.62, "#cfe8fb"), (.63, "#4d9e4a"), (1, "#2d6f33"))),
        i.path("M17 62 l18-20 14 14 10-8 30 22 v5 H17z", "#7d8fa8"),
        i.circle(74, 36, 6, "#fff6c6")))
    i.rect(84, 88, 14, 34, 6, i.grad((0, "#454d5b"), (.4, "#aab3c2"), (1, "#39404c"), x2=1, y2=0), "#262c36", 1.5, extra='transform="rotate(-42 91 88)"')
    i.circle(76, 74, 25, i.rgrad((0, "#eaf5ff", .25), (1, "#9ccbf5", .55)), "#4e5868", 6)
    return i.path("M60 66 q6-12 20-13", stroke="#fff", sw=4, op=.85)


@icon("apps/cheetah-calculator", "apps/accessories-calculator")
def _():
    i = Icon().shadow(64, 119, 40, 6)
    i.rect(24, 8, 80, 108, 10, i.grad((0, "#fbfcfd"), (.5, "#cfd4dc"), (1, "#a9b0bc")), "#6b7381", 2)
    i.rect(32, 17, 64, 22, 4, i.grad((0, "#c5dbb6"), (1, "#eaf6df")), "#5e6b52", 1.4)
    i.text(91, 35, "1984", 17, "#26331d", anchor="end", family="DejaVu Sans Mono, monospace")
    for r in range(4):
        for c in range(4):
            i.gel(32 + c * 16.6, 47 + r * 16.4, 14, 13, 5, "#5c9ce8" if c == 3 else "#e6e9ee")
    return i


@icon("apps/cheetah-clock", "apps/preferences-system-time", "apps/org.gnome.clocks")
def _():
    i = Icon().shadow(64, 118, 44, 6)
    i.circle(64, 62, 52, i.grad((0, "#fdfdfe"), (.5, "#b9c0cb"), (1, "#eef1f5")), "#626b79", 2)
    i.circle(64, 62, 43, i.grad((0, "#dfe7f1"), (1, "#ffffff")), "#8791a1", 1.6)
    for k in range(12):
        a = k * math.pi / 6
        r = 36 if k % 3 else 33
        i.path("M%.1f %.1f L%.1f %.1f" % (64 + r * math.sin(a), 62 - r * math.cos(a), 64 + 40 * math.sin(a), 62 - 40 * math.cos(a)), stroke="#3a4350", sw=2 if k % 3 else 4)
    i.path("M64 62 L46 48", stroke="#1f2733", sw=5).path("M64 62 L84 34", stroke="#1f2733", sw=3.6).path("M64 62 L70 92", stroke="#d23b2f", sw=2)
    i.circle(64, 62, 4, "#d23b2f")
    return i.path("M25 54 a40 40 0 0 1 78 0 q-38-18-78 0z", i.grad((0, "#fff", .75), (1, "#fff", .05)))


@icon("apps/cheetah-grab", "apps/applets-screenshooter", "apps/org.xfce.screenshooter")
def _():
    i = Icon().shadow(64, 112, 54, 7)
    i.rect(46, 24, 36, 18, 5, i.grad((0, "#f3f5f8"), (1, "#a4abb8")), "#58606e", 1.8)
    i.rect(10, 36, 108, 70, 11, i.grad((0, "#fafbfc"), (.45, "#c3c9d3"), (1, "#868f9e")), "#4d5563", 2)
    i.rect(10, 56, 108, 34, 0, "#3a414d", op=.85)
    i.circle(64, 72, 28, i.grad((0, "#fdfdfe"), (1, "#8a93a2")), "#3b424e", 2).ball(64, 72, 20, "#2f6fc6")
    i.gel(94, 42, 14, 9, 4, "#e24b3d")
    return i.rect(18, 42, 16, 9, 3, "#eef6ff", "#58606e", 1.2)


@icon("apps/cheetah-process-viewer", "apps/utilities-system-monitor", "apps/org.xfce.taskmanager")
def _():
    i = screen(Icon(), glass="#17452a")
    for y in range(32, 80, 10): i.rect(23, y, 82, 1, 0, "#6bd98c", op=.35)
    i.path("M23 66 h14 l7-26 9 40 8-30 7 16 h10 l6-14 6 14 h15", stroke="#8dfcaa", sw=3.4)
    return i.path("M22 22 h84 v10 q-42 6-84 18z", "#fff", op=.18)


@icon("apps/cheetah-stickies", "apps/sticky-notes")
def _():
    i = Icon().shadow(64, 114, 50, 7)
    for x, y, rot, c in ((40, 14, 8, "#a9d7f7"), (18, 24, -9, "#b9ec9f"), (28, 34, 0, "#fdf07a")):
        i.add('<g transform="rotate(%d %d %d)">' % (rot, x + 36, y + 36))
        i.rect(x, y, 74, 72, 1, i.grad((0, mix(c, .35)), (1, mix(c, -.06))), mix(c, -.45), 1.4)
        i.rect(x, y, 74, 9, 0, mix(c, -.16)); i.add("</g>")
    lines(i, 36, 54, 56, 5, 9, "#8a7d23")
    return i


@icon("apps/cheetah-player", "apps/multimedia-video-player", "apps/multimedia-audio-player", "apps/org.xfce.parole")
def _():
    i = Icon().shadow(64, 118, 46, 6).ball(64, 62, 52, "#2f74cf")
    i.circle(64, 62, 36, i.grad((0, "#e8f1fc"), (1, "#ffffff")), "#1d4a8c", 2)
    i.path("M53 42 L87 62 L53 82z", i.grad((0, "#5ea4f0"), (1, "#1f56a8")), "#15407f", 2)
    return i.ellipse(64, 34, 34, 18, i.grad((0, "#fff", .7), (1, "#fff", 0)))


@icon("apps/cheetah-sherlock", "apps/system-search", "actions/system-search", "apps/org.xfce.catfish")
def _():
    i = Icon().shadow(60, 116, 46, 6)
    i.rect(76, 78, 18, 46, 8, i.grad((0, "#30241a"), (.4, "#a97a48"), (1, "#3a2818"), x2=1, y2=0), "#1f150c", 1.6, extra='transform="rotate(-44 85 80)"')
    i.circle(52, 50, 41, i.rgrad((0, "#f3faff", .75), (.8, "#a9d4f7", .6), (1, "#5a9ad9", .8)), "#c2a047", 9)
    i.circle(52, 50, 45.5, "none", "#7c6222", 1.6).circle(52, 50, 36.5, "none", "#7c6222", 1.4)
    return i.path("M24 42 q6-24 32-24", stroke="#fff", sw=6, op=.9)


@icon("apps/cheetah-keycaps", "apps/accessories-character-map")
def _():
    i = Icon().shadow(64, 112, 52, 7)
    i.rect(14, 18, 100, 88, 14, i.grad((0, "#f8f9fb"), (.5, "#c9ced7"), (1, "#949dac")), "#5b6472", 2)
    i.rect(26, 24, 76, 64, 10, i.grad((0, "#ffffff"), (1, "#e2e6ec")), "#a3abb8", 1.5)
    return i.text(64, 74, "&#229;", 52, "#2b3340", weight="normal", family="DejaVu Serif, serif")


@icon("apps/cheetah-expander", "apps/file-roller", "apps/org.gnome.FileRoller")
def _():
    i = Icon().shadow(64, 118, 46, 6)
    i.rect(18, 22, 92, 92, 6, i.grad((0, "#f0d9a6"), (1, "#c49a55")), "#7a5820", 2)
    i.rect(18, 22, 92, 22, 6, i.grad((0, "#fbeccb"), (1, "#dbb878")), "#7a5820", 2)
    i.rect(56, 22, 16, 92, 0, i.grad((0, "#7f8794"), (.5, "#eef1f5"), (1, "#7f8794"), x2=1, y2=0), "#59606c", 1.2)
    for y in range(26, 110, 8): i.rect(58 if (y // 8) % 2 else 64, y, 6, 4, 0, "#4b525e")
    return i.gel(54, 52, 20, 26, 6, "#4d94e6")


@icon("apps/cheetah-help-viewer", "apps/help-browser", "apps/yelp", "apps/org.gnome.Yelp", "actions/help-contents", "actions/help-browser")
def _():
    i = Icon().shadow(64, 119, 46, 6).ball(64, 62, 54, "#3b86e0")
    i.path("M46 48 q0-22 18-22 t18 20 q0 12-12 17 q-6 3-6 13 v4", stroke="#fff", sw=12)
    i.circle(64, 97, 7.5, "#fff")
    return i.ellipse(64, 32, 36, 20, i.grad((0, "#fff", .55), (1, "#fff", 0)))


@icon("apps/cheetah-force-quit")
def _():
    i = Icon().shadow(64, 118, 42, 6)
    pts = [(64 + 52 * math.cos(math.pi / 8 + k * math.pi / 4), 62 + 52 * math.sin(math.pi / 8 + k * math.pi / 4)) for k in range(8)]
    i.path("M" + " L".join("%.1f %.1f" % p for p in pts) + "z", i.grad((0, "#a81a12"), (.5, "#e23c30"), (1, "#ff9a86")), "#5e0d08", 2.4)
    return i.path("M46 44 L82 80 M82 44 L46 80", stroke="#fff", sw=11).path("M40 20 h48 l18 20 q-42-10-84 0z", "#fff", op=.35)


@icon("apps/cheetah", "apps/cheetah-about", "places/start-here", "places/distributor-logo")
def _():
    i = Icon().shadow(64, 119, 46, 6).ball(64, 62, 54, "#3b86e0")
    paw(i, 64, 72, 42, "#ffffff")
    return i.ellipse(64, 32, 36, 20, i.grad((0, "#fff", .55), (1, "#fff", 0)))


@icon("apps/web-browser", "categories/applications-internet", "mimetypes/text-html", "apps/internet-web-browser")
def _():
    i = Icon().shadow(64, 118, 46, 6).ball(64, 62, 52, "#3d8fe0")
    for rx in (52, 34, 14): i.ellipse(64, 62, rx, 51, "none", "#fff", 1.4, .5)
    for y, w in ((36, 45), (62, 52), (88, 45)): i.path("M%d %d h%d" % (64 - w, y, 2 * w), stroke="#fff", sw=1.4, op=.5)
    i.path("M30 30 q18-14 30-6 q8 8-4 14 q-14 4-10 14 q-10 8-18 0 q-6-12 2-22z M70 56 q16-10 32 2 q4 18-12 32 q-10 2-12-10 q-14-10-8-24z", "#7cc76a", "#3c7f33", 1.4, .9)
    return i.ellipse(64, 34, 38, 20, i.grad((0, "#fff", .7), (1, "#fff", 0)))


@icon("apps/cheetah-compass")
def _():
    """The default web browser beside a set of Mac icons, see browser() in iconthemes.py."""
    i = Icon().shadow(64, 119, 46, 6)
    i.circle(64, 62, 55, i.grad((0, "#fdfdfe"), (.5, "#aeb6c2"), (1, "#f1f3f6")), "#5c6573", 2)
    i.circle(64, 62, 46, i.rgrad((0, "#8fd0ff"), (.6, "#3d8fe0"), (1, "#1b559f"), cy=.7, r=.7), "#1d4a85", 1.6)
    for k in range(24):
        a = k * math.pi / 12
        r = 35 if k % 6 == 0 else 39
        i.path("M%.1f %.1f L%.1f %.1f" % (64 + r * math.sin(a), 62 - r * math.cos(a), 64 + 42.5 * math.sin(a), 62 - 42.5 * math.cos(a)), stroke="#fff", sw=3.2 if k % 6 == 0 else 1.6, op=.95)
    i.path("M92 30 L70.5 67.5 L57.5 56.5z", i.grad((0, "#ffb13d"), (1, "#e2660c")), "#8f3d05", 1.2)
    i.path("M36 94 L57.5 56.5 L70.5 67.5z", i.grad((0, "#ffffff"), (1, "#c9d3e0")), "#66728a", 1.2)
    i.circle(64, 62, 3.6, i.grad((0, "#fff"), (1, "#9aa5b5")), "#4c5666", 1)
    return i.sheen("M22 54 a43 43 0 0 1 84 0 q-42-16-84 0z", .6)


@icon("apps/internet-mail", "apps/emblem-mail", "apps/thunderbird-generic")
def _():
    i = Icon().shadow(64, 108, 54, 7)
    i.rect(10, 26, 108, 76, 4, i.grad((0, "#ffffff"), (1, "#dfe5ee")), "#7f8896", 2)
    i.path("M12 28 L64 74 L116 28", i.grad((0, "#f9fbfd"), (1, "#d3dbe7")), "#7f8896", 2)
    i.path("M12 100 L50 64 M116 100 L78 64", stroke="#a9b2c0", sw=1.8)
    i.rect(84, 80, 24, 16, 1, i.grad((0, "#5ba1ee"), (1, "#2b66b8")), "#fff", 2)
    return i


@icon("apps/cheetah-photos", "apps/multimedia-photo-manager", "apps/shotwell")
def _():
    i = Icon().shadow(64, 114, 54, 7)
    for rot, a, b in ((-13, "#f7b75c", "#c9561f"), (9, "#a8dd86", "#3f8a35")):
        i.add('<g transform="rotate(%d 64 66)">' % rot)
        i.rect(16, 24, 92, 80, 2, i.grad((0, "#ffffff"), (1, "#e4e7ec")), "#7f8794", 1.6).rect(23, 31, 78, 58, 0, i.grad((0, a), (1, b)), "#5a616c", 1); i.add("</g>")
    i.rect(14, 26, 100, 82, 2, i.grad((0, "#ffffff"), (1, "#eceff3")), "#6f7784", 1.8)
    i.rect(21, 33, 86, 60, 0, i.grad((0, "#3f86dc"), (.7, "#a9d4f8"), (1, "#e3f3fe")), "#59616d", 1.2)
    i.circle(85, 49, 8, i.rgrad((0, "#fffbe0"), (1, "#ffd84a"), r=.6))
    i.path("M21 80 L46 53 L62 71 L74 60 L107 86 V93 H21z", i.grad((0, "#7bab6a"), (1, "#2f6d3a")), "#28572f", 1.2)
    i.path("M46 53 L37 63 L44 61 L48 65 L55 63z", "#ffffff", op=.92)
    return i.path("M21 33 h86 v14 q-44 4-86 26z", "#fff", op=.22)


@icon("apps/cheetah-camera", "apps/cheese", "apps/org.gnome.Cheese", "apps/org.gnome.Snapshot")
def _():
    i = Icon().shadow(64, 108, 56, 8)
    i.path("M40 34 l7-13 q2-3 5-3 h24 q3 0 5 3 l7 13z", i.grad((0, "#f4f6f9"), (1, "#a9afb9")), "#5f6672", 1.6)
    i.slab(8, 32, 112, 72, 13, "#c3c8d0").rect(8.8, 54, 110.4, 30, 0, i.grad((0, "#4b515b"), (1, "#2a2e35")))
    i.gel(17, 38, 18, 9, 4.5, "#d63a2f").rect(94, 38, 17, 10, 2, i.grad((0, "#ffffff"), (1, "#c9dcf2")), "#5f6672", 1.2)
    i.circle(64, 69, 31, i.grad((0, "#ffffff"), (1, "#9aa1ac")), "#4f5661", 1.8).circle(64, 69, 24, "#1b1f26", "#0b0d10", 1.4)
    i.circle(64, 69, 18, i.rgrad((0, "#7fc0ff"), (.45, "#2a62b4"), (1, "#0b1a38"), cy=.68, r=.62))
    i.ellipse(64, 60, 13, 8, i.grad((0, "#fff", .85), (1, "#fff", .05))).circle(71, 77, 2.6, "#fff", op=.55)
    return i.path("M10 46 q0-12 12-12 h84 q12 0 12 12z", i.grad((0, "#fff", .7), (1, "#fff", .1)))


@icon("apps/cheetah-weather", "apps/weather", "apps/org.gnome.Weather")
def _():
    i = Icon().shadow(66, 112, 50, 7)
    i.group("translate(48 46)", lambda i: [i.path("M0 -42 L5 -30 H-5z", "#f7a51c", "#b96a06", 1.2, extra='transform="rotate(%d)"' % a) for a in range(0, 360, 36)] and i)
    i.ball(48, 46, 27, "#fdb515")
    cloud = "M36 104 q-20 0-20-18 q0-16 17-18 q3-20 24-20 q17 0 23 15 q6-4 13-2 q11 3 11 14 q14 2 14 15 q0 14-17 14z"
    i.path(cloud, i.grad((0, "#ffffff"), (.6, "#e3ebf5"), (1, "#a9bcd6")), "#6d83a3", 1.8)
    i.path("M36 70 q4-17 21-17 q14 0 19 13 q-20-4-40 4z", i.grad((0, "#fff"), (1, "#fff", .2)))
    return i.ellipse(66, 97, 40, 5, "#fff", op=.4)


@icon("apps/cheetah-characters", "apps/gucharmap", "apps/org.gnome.Characters")
def _():
    i = Icon().shadow(64, 114, 52, 7)
    for x, y, c, t in ((12, 14, "#4f93e3", "é"), (66, 14, "#8a6fd6", "Ω"), (12, 64, "#4fae57", "€")):
        i.gel(x, y, 48, 46, 9, c); i.text(x + 24, y + 34, t, 31, "#ffffff")
    i.ball(91, 87, 26, "#fcc21b")
    i.ellipse(82, 82, 3.4, 5, "#4a2c05").ellipse(100, 82, 3.4, 5, "#4a2c05")
    return i.path("M77 93 q14 16 28 0", stroke="#4a2c05", sw=3.8)


# places
ICONS["places/folder"] = ICONS["places/inode-directory"] = lambda: folder()
ICONS["places/folder-open"] = ICONS["actions/folder-open"] = ICONS["places/folder-drag-accept"] = lambda: folder(open_=True)
ICONS["places/folder-remote"] = lambda: folder(lambda i: i.ball(0, 0, 19, "#3d8fe0"))
EMB = "#2d5f9f"


@icon("places/user-home", "places/folder-home")
def _():
    i = Icon().shadow(64, 116, 52, 7)
    i.path("M26 58 h76 v50 q0 4-4 4 H30 q-4 0-4-4z", i.grad((0, "#ffffff"), (1, "#d7dde6")), "#6f7887", 2)
    i.rect(54, 74, 20, 38, 2, i.grad((0, "#6aa9ec"), (1, "#2a63b0")), "#1c447c", 1.6).circle(69, 94, 2, "#ffe9a0")
    for x in (34, 80): i.rect(x, 72, 14, 14, 1, i.grad((0, "#bfe0fb"), (1, "#7fb8ea")), "#6f7887", 1.6)
    i.rect(88, 22, 12, 26, 1, "#b06a4c", "#6d3a25", 1.6)
    return i.path("M64 12 L118 60 q2 4-4 4 H14 q-6 0-4-4z", i.grad((0, "#f08a72"), (1, "#b53a2a")), "#6d1d12", 2).path("M64 18 L22 56", stroke="#fff", sw=2.5, op=.5)


def _apps(i): [i.rect(x, y, 13, 13, 3, EMB) for x in (-16, 3) for y in (-16, 3)]
def _docs(i): i.rect(-13, -18, 26, 34, 2, "#f4f8fd", EMB, 3); [i.rect(-7, -10 + k * 7, 14, 2.6, 1, EMB) for k in range(4)]
def _down(i): i.path("M0 -18 V8 M-13 -3 L0 11 L13 -3 M-15 19 H15", stroke=EMB, sw=6)
def _music(i): i.path("M-7 13 V-16 L14 -20 V8", stroke=EMB, sw=4.5); i.ellipse(-12, 14, 7, 5, EMB); i.ellipse(9, 9, 7, 5, EMB)
def _pics(i): i.rect(-19, -15, 38, 30, 2, "#f4f8fd", EMB, 3); i.path("M-16 12 l10-13 8 8 5-5 9 10z", EMB); i.circle(9, -6, 3.4, EMB)
def _vid(i): i.rect(-20, -13, 27, 26, 4, EMB); i.path("M9 -4 L20 -12 V12 L9 4z", EMB)
def _pub(i): i.circle(0, -11, 7, EMB); i.path("M-14 17 q0-19 14-19 t14 19z", EMB)
def _tmpl(i): i.path("M-14 16 L4 -18 L14 16z M-3 8 h9 l-3-10z", EMB, extra='fill-rule="evenodd"')
def _heart(i): i.path("M0 17 C-32 -4 -16 -26 0 -11 C16 -26 32 -4 0 17z", EMB)
def _desk(i): i.rect(-20, -16, 40, 28, 3, "#f4f8fd", EMB, 3); i.rect(-8, 14, 16, 4, 2, EMB)
def _tools(i): i.path(gear(0, 0, 19, 8, 6), EMB, extra='fill-rule="evenodd"')


for names, e in ((("places/folder-applications", "categories/applications-other"), _apps), (("places/folder-documents",), _docs), (("places/folder-download",), _down),
                 (("places/folder-music",), _music), (("places/folder-pictures",), _pics), (("places/folder-videos",), _vid),
                 (("places/folder-publicshare",), _pub), (("places/folder-templates",), _tmpl), (("places/folder-favorites",), _heart),
                 (("places/folder-utilities", "categories/applications-utilities"), _tools)):
    for n in names: ICONS[n] = (lambda e: lambda: folder(e))(e)


@icon("places/user-desktop", "apps/desktop")
def _():
    i = screen(Icon()); swoosh(i, 22, 22, 84, 58); return i


@icon("devices/computer", "places/computer")
def _():
    i = screen(Icon()); swoosh(i, 22, 22, 84, 58); paw(i, 64, 55, 17, "#ffffff"); return i


def trash(full):
    i = Icon().shadow(64, 118, 38, 6)
    if full:
        for x, y, r, rot in ((44, 26, 16, 20), (66, 20, 18, -14), (84, 27, 15, 33)):
            i.add('<g transform="rotate(%d %d %d)">' % (rot, x, y))
            i.path("M%d %d l%d -%d l%d %d l%d %d l-%d %d l-%d -%d z" % (x - r, y, r, r * .8, r * .9, r * .4, r * .2, r, r, r * .7, r * 1.1, r * .6), i.grad((0, "#ffffff"), (1, "#cfd6e0")), "#8b94a3", 1.3); i.add("</g>")
    i.path("M28 34 H100 L92 112 q-1 5-6 5 H42 q-5 0-6-5z", i.grad((0, "#8a93a1", .75), (.22, "#f7f9fb", .75), (.5, "#aab2bf", .75), (.8, "#eef1f5", .8), (1, "#6f7887", .8), x2=1, y2=0), "#5b6472", 2)
    for k in range(8):
        x = 34 + k * 8.6
        i.path("M%.1f 40 L%.1f 112" % (x, 64 + (x - 64) * .84), stroke="#566070", sw=1.5, op=.7)
    for y in range(46, 112, 9):
        s = 35.5 - (y - 34) * .103
        i.path("M%.1f %d H%.1f" % (64 - s, y, 64 + s), stroke="#566070", sw=1.1, op=.55)
    if not full: i.ellipse(64, 34, 36, 8, i.grad((0, "#4b5361"), (1, "#8b94a3")), "#5b6472", 2)
    return i.path("M27 34 a37 8.5 0 0 0 74 0", stroke="#f7f9fb", sw=4).path("M27 34 a37 8.5 0 0 0 74 0", stroke="#5b6472", sw=1.2)


ICONS["places/user-trash"] = lambda: trash(False)
ICONS["places/user-trash-full"] = lambda: trash(True)


# devices
@icon("devices/drive-harddisk", "devices/drive-harddisk-system", "devices/drive-multidisk")
def _():
    i = Icon().shadow(64, 108, 56, 7)
    i.path("M26 26 H102 L118 74 H10z", i.grad((0, "#fafbfc"), (1, "#c5cbd5")), "#6b7482", 2)
    i.ellipse(64, 50, 30, 15, i.grad((0, "#dfe4ea"), (1, "#ffffff")), "#9aa3b1", 1.5).ellipse(64, 50, 9, 4.5, "#c0c7d2", "#8a93a1", 1.2)
    i.rect(10, 74, 108, 28, 5, i.grad((0, "#eef0f4"), (.5, "#b7beca"), (1, "#878f9e")), "#58606e", 2)
    i.rect(20, 85, 52, 6, 2, "#4c5462")
    return i.ball(102, 88, 5, "#43b93a")


@icon("devices/drive-removable-media", "devices/media-removable", "devices/drive-removable-media-usb", "devices/media-flash")
def _():
    i = Icon().shadow(64, 112, 44, 6)
    i.add('<g transform="rotate(-35 64 64)">')
    i.rect(94, 48, 26, 32, 2, i.grad((0, "#fdfdfe"), (1, "#9aa3b1")), "#58606e", 2).rect(103, 54, 9, 6, 0, "#4c5462").rect(103, 68, 9, 6, 0, "#4c5462")
    i.gel(10, 40, 86, 48, 12, "#4d94e6"); i.ball(26, 64, 5, "#ffd84d"); i.add("</g>")
    return i


@icon("devices/media-optical", "devices/drive-optical", "devices/media-optical-dvd", "devices/media-optical-audio")
def _():
    i = Icon().shadow(64, 118, 46, 6)
    i.circle(64, 62, 52, i.grad((0, "#f6f8fb"), (.3, "#c4d9f0"), (.5, "#eec9e4"), (.7, "#d0efd0"), (1, "#f2f4f8"), x2=1), "#737c8b", 2)
    i.circle(64, 62, 19, "#eef1f5", "#8a93a1", 1.5)
    return i.circle(64, 62, 8, "#6d7685", "#555d6a", 1.5)


@icon("places/network-server", "places/network-workgroup", "devices/network-wired")
def _():
    i = Icon().shadow(64, 118, 50, 6).ball(64, 48, 40, "#3d8fe0")
    for rx in (40, 22): i.ellipse(64, 48, rx, 39, "none", "#fff", 1.4, .5)
    i.path("M24 48 h80", stroke="#fff", sw=1.4, op=.5)
    i.rect(60, 86, 8, 16, 0, "#8a93a1").rect(12, 100, 104, 9, 4, i.grad((0, "#f3f5f8"), (1, "#8f98a7")), "#58606e", 1.6)
    return i.gel(50, 95, 28, 19, 5, "#c9ced7")


@icon("devices/printer", "apps/printer", "apps/system-config-printer")
def _():
    i = Icon().shadow(64, 112, 54, 7)
    i.rect(34, 10, 60, 44, 2, "#ffffff", "#8a93a1", 1.6); lines(i, 42, 20, 44, 4, 7)
    i.rect(12, 44, 104, 50, 9, i.grad((0, "#fbfcfd"), (.5, "#ccd2db"), (1, "#939cab")), "#58606e", 2)
    i.rect(26, 72, 76, 34, 3, i.grad((0, "#dfe4ea"), (1, "#ffffff")), "#6b7482", 1.8)
    return i.ball(102, 56, 4, "#43b93a")


@icon("devices/battery")
def _():
    i = Icon(); i.rect(8, 36, 100, 56, 10, i.grad((0, "#f7f8fa"), (1, "#a4acb9")), "#58606e", 2).rect(108, 52, 12, 24, 4, "#7f8896", "#58606e", 2)
    return i.gel(16, 44, 70, 40, 6, "#4bbf3f")


# documents
def tag(i, s, c): i.gel(28, 78, 68, 24, 8, c); i.text(62, 95.5, s, 15, "#ffffff")


ICONS["mimetypes/text-x-generic"] = ICONS["mimetypes/x-office-document"] = ICONS["mimetypes/text-plain"] = lambda: page(lambda i: lines(i, y=44, n=8))
ICONS["mimetypes/unknown"] = ICONS["mimetypes/application-octet-stream"] = ICONS["mimetypes/application-x-generic"] = lambda: page()
ICONS["mimetypes/application-pdf"] = lambda: page(lambda i: (lines(i, y=42, n=4), tag(i, "PDF", "#d8443a")))
ICONS["mimetypes/x-office-spreadsheet"] = lambda: page(lambda i: ([i.rect(30, 42 + 9 * k, 64, 1.8, 0, "#7d8ba1") for k in range(8)], [i.rect(30 + 16 * k, 42, 1.8, 64, 0, "#7d8ba1") for k in range(5)], i.rect(32, 44, 62, 7, 0, "#63b356", op=.7)))
ICONS["mimetypes/x-office-presentation"] = lambda: page(lambda i: (i.rect(30, 46, 64, 46, 2, "#dcebfb", "#4d80bd", 1.6), i.rect(38, 72, 9, 14, 0, "#e08a3c"), i.rect(52, 62, 9, 24, 0, "#4d94e6"), i.rect(66, 54, 9, 32, 0, "#63b356")))
ICONS["mimetypes/image-x-generic"] = lambda: page(lambda i: (i.rect(30, 42, 64, 50, 1, i.grad((0, "#5aa6ee"), (.6, "#d6ecfc"), (.61, "#58a354"), (1, "#2f7436")), "#5f6b7d", 1.4), i.path("M31 78 l16-20 12 13 9-7 25 18 v9 H31z", "#74869f"), i.circle(82, 54, 5, "#fff6c6")))
ICONS["mimetypes/audio-x-generic"] = lambda: page(lambda i: (i.path("M50 92 V52 L82 45 V84", stroke="#2f6fc6", sw=6), i.ellipse(43, 93, 10, 7.5, "#2f6fc6"), i.ellipse(75, 85, 10, 7.5, "#2f6fc6")))
ICONS["mimetypes/video-x-generic"] = lambda: page(lambda i: (i.rect(28, 44, 68, 50, 3, "#2a303b"), [i.rect(32 + 11 * k, y, 6, 5, 1, "#f1f4f8") for k in range(6) for y in (47, 86)], i.path("M54 58 L74 69 L54 80z", "#7db6f3")))
ICONS["mimetypes/text-x-script"] = ICONS["mimetypes/text-x-source"] = ICONS["mimetypes/application-x-shellscript"] = lambda: page(lambda i: (i.rect(28, 42, 68, 54, 3, "#23272e"), i.path("M36 54 l9 7 -9 7", stroke="#dff0ff", sw=4), i.rect(50, 68, 18, 4, 1, "#dff0ff")))
ICONS["mimetypes/package-x-generic"] = ICONS["mimetypes/application-x-archive"] = lambda: ICONS["apps/cheetah-expander"]()
ICONS["mimetypes/font-x-generic"] = lambda: page(lambda i: i.text(62, 92, "Aa", 44, "#2b3340", weight="normal", family="DejaVu Serif, serif"))
ICONS["mimetypes/text-x-generic-template"] = lambda: page(lambda i: lines(i, y=44, n=4))


@icon("mimetypes/application-x-executable", "apps/application-x-executable", "apps/application-default-icon")
def _():
    i = Icon().shadow(64, 116, 48, 6)
    i.path("M64 8 L116 60 L64 112 L12 60z", i.grad((0, "#ffffff"), (.5, "#cfe0f4"), (1, "#6fa3dd")), "#2f5f9f", 2.4)
    return i.path(gear(64, 60, 25, 8, 9), "#2f5f9f", extra='fill-rule="evenodd"').path("M64 14 L106 56 q-42-16-84 0z", "#fff", op=.55)


# preference panes
@icon("apps/pref-general")
def _():
    i = Icon().shadow(64, 112, 52, 7)
    i.rect(12, 18, 104, 88, 7, i.grad((0, "#ffffff"), (1, "#dfe4ec")), "#6b7482", 2).rect(12, 18, 104, 18, 7, i.grad((0, "#f7f8fa"), (1, "#c5cbd5")), "#6b7482", 2)
    for k, c in enumerate(("#ef4b3f", "#f6b52e", "#55b946")): i.ball(24 + k * 14, 27, 5, c)
    i.gel(24, 48, 58, 17, 8, "#4d94e6"); i.gel(24, 74, 58, 17, 8, "#e6e9ee")
    return i.rect(96, 42, 12, 56, 6, "#cfd6e0", "#8a93a1", 1.3).gel(96, 48, 12, 28, 6, "#4d94e6")


@icon("apps/pref-desktop", "apps/preferences-desktop-wallpaper")
def _():
    i = screen(Icon()); swoosh(i, 22, 22, 84, 58)
    i.rect(84, 26, 14, 11, 1, "#fff", op=.9).rect(84, 44, 14, 11, 1, "#fff", op=.9)
    return i


@icon("apps/pref-dock")
def _():
    i = Icon().shadow(64, 100, 58, 7)
    i.rect(6, 62, 116, 36, 5, i.grad((0, "#ffffff", .95), (1, "#c4cfdf", .95)), "#6b7482", 2)
    i.ball(28, 74, 13, "#ef4b3f").ball(100, 74, 13, "#55b946").ball(64, 60, 24, "#4d94e6")
    return i.path("M59 98 l5-7 5 7z", "#222a36")


@icon("apps/pref-windows")
def _():
    i = Icon().shadow(64, 114, 52, 7)
    for x, y, lit in ((36, 14, 0), (22, 32, 0), (8, 50, 1)):
        i.rect(x, y, 84, 58, 5, i.grad((0, "#ffffff"), (1, "#e3e8ef")), "#6b7482", 1.8).rect(x, y, 84, 13, 5, i.grad((0, "#f7f8fa"), (1, "#bcc3ce")), "#6b7482", 1.5)
        for k, c in enumerate(("#ef4b3f", "#f6b52e", "#55b946")): i.circle(x + 9 + k * 10, y + 6.5, 3.4, c if lit else "#c9ced7", "#555", .6)
    return i


@icon("apps/pref-displays", "devices/video-display", "apps/preferences-desktop-display")
def _(): return screen(Icon(), glass="#3f7fd1")


@icon("apps/pref-sound", "apps/multimedia-volume-control", "devices/audio-card")
def _():
    i = Icon().shadow(56, 112, 44, 6)
    i.path("M12 46 h22 L68 16 v92 L34 80 H12z", i.grad((0, "#fafbfc"), (.5, "#bcc3ce"), (1, "#858e9d")), "#4d5563", 2.2)
    for k, r in enumerate((16, 30, 44)): i.path("M%s %s A%s %s 0 0 1 %s %s" % (74 + k * 4, 62 - r * .7, r, r, 74 + k * 4, 62 + r * .7), stroke="#3a86e0", sw=6, op=1 - k * .22)
    return i


@icon("apps/pref-keyboard", "devices/input-keyboard", "apps/preferences-desktop-keyboard")
def _():
    i = Icon().shadow(64, 100, 58, 7)
    i.rect(4, 36, 120, 58, 8, i.grad((0, "#fafbfc"), (1, "#a7afbc")), "#58606e", 2)
    for r in range(4):
        n = (10, 9, 9, 3)[r]
        for k in range(n):
            w = 9 if r < 3 else (16, 58, 16)[k]
            x = 11 + (r % 3) * 3 + k * 10.8 if r < 3 else (11, 32, 95)[k]
            i.rect(round(x, 1), 43 + r * 12, w, 9.4, 2, i.grad((0, "#ffffff"), (1, "#e4e8ee")), "#8a93a1", 1)
    return i


@icon("apps/pref-shortcuts", "apps/preferences-desktop-keyboard-shortcuts")
def _():
    i = Icon().shadow(64, 112, 52, 7)
    i.rect(14, 18, 100, 88, 14, i.grad((0, "#f8f9fb"), (.5, "#c9ced7"), (1, "#949dac")), "#5b6472", 2)
    i.rect(26, 24, 76, 64, 10, i.grad((0, "#ffffff"), (1, "#e2e6ec")), "#a3abb8", 1.5)
    return paw(i, 64, 64, 27, "#2b3340")


@icon("apps/pref-mouse", "devices/input-mouse", "apps/preferences-desktop-mouse")
def _():
    i = Icon().shadow(64, 118, 36, 6)
    i.path("M64 34 q0-26 26-26", stroke="#8a93a1", sw=4)
    i.rect(34, 30, 60, 86, 30, i.grad((0, "#ffffff"), (.5, "#e3e8ef"), (1, "#b3bbc8")), "#58606e", 2)
    i.path("M36 62 q28 10 56 0 M64 31 V65", stroke="#8a93a1", sw=1.8)
    return i.ellipse(64, 46, 22, 10, "#fff", op=.85)


@icon("apps/pref-network", "apps/preferences-system-network", "categories/preferences-system-network")
def _(): return ICONS["places/network-server"]()


@icon("apps/pref-energy", "apps/preferences-system-power", "apps/xfce4-power-manager-settings")
def _():
    i = Icon().shadow(64, 119, 30, 5)
    i.circle(64, 48, 40, i.rgrad((0, "#fffde4"), (.6, "#fff0a0"), (1, "#f3c93e"), cy=.6), "#a07a12", 2)
    i.path("M50 60 q6-12 14 0 q8-12 14 0 M58 84 V62 M70 84 V62", stroke="#c78a1a", sw=3)
    i.rect(48, 84, 32, 24, 4, i.grad((0, "#7f8896"), (.4, "#f5f7f9"), (1, "#6b7482"), x2=1, y2=0), "#4d5563", 1.8)
    for y in (91, 98): i.rect(48, y, 32, 2, 0, "#4d5563", op=.6)
    return i.path("M56 109 h16 l-4 7 h-8z", "#3a414d").ellipse(54, 28, 16, 10, "#fff", op=.8)


@icon("apps/pref-login", "apps/preferences-desktop-user", "apps/system-users", "apps/pref-accounts")
def _():
    i = Icon().shadow(64, 116, 48, 6)
    i.path("M16 112 q0-44 48-44 t48 44z", i.grad((0, "#7db6f3"), (1, "#2a63b0")), "#1c447c", 2)
    return i.circle(64, 42, 30, i.grad((0, "#ffe9d1"), (1, "#e7b485")), "#8a5a30", 2).ellipse(60, 28, 16, 9, "#fff", op=.55)


@icon("apps/pref-defaults", "apps/preferences-desktop-default-applications")
def _():
    i = ICONS["mimetypes/application-x-executable"]()
    return i.ball(100, 96, 20, "#55b946").path("M90 96 l8 9 13-18", stroke="#fff", sw=5)


@icon("apps/pref-datetime")
def _(): return ICONS["apps/cheetah-clock"]()


@icon("apps/pref-screensaver", "apps/preferences-desktop-screensaver")
def _():
    i = screen(Icon(), glass="#0f1d3d")
    for k, (x, y, r) in enumerate(((44, 40, 13), (78, 58, 17), (62, 30, 7), (36, 66, 6), (94, 34, 5))): i.ball(x, y, r, ("#4d94e6", "#b464d8", "#55b946", "#f6b52e", "#ef4b3f")[k])
    return i


@icon("apps/pref-menubar")
def _():
    i = screen(Icon()); i.rect(22, 22, 84, 12, 0, "#f4f6f9")
    paw(i, 29, 29, 5, "#3a86e0")
    for x, w in ((38, 12), (54, 9), (67, 9), (92, 11)): i.rect(x, 26, w, 4, 1, "#3a4350")
    return i


@icon("apps/pref-software", "apps/system-software-update", "apps/system-software-install")
def _():
    i = Icon().shadow(64, 116, 50, 6).ball(64, 62, 50, "#3d8fe0")
    return i.path("M64 28 V78 M42 58 L64 82 L86 58", stroke="#fff", sw=12)


@icon("status/dialog-warning", "status/dialog-warning-aqua")
def _():
    i = Icon().shadow(64, 114, 52, 6)
    i.path("M64 10 q6 0 9 6 L118 98 q4 10-7 11 H17 q-11-1-7-11 L55 16 q3-6 9-6z", i.grad((0, "#f7b52a"), (.6, "#ffd95e"), (1, "#fff0b0")), "#8a5f08", 2.4)
    return i.path("M64 40 V74", stroke="#33260a", sw=11).circle(64, 92, 6.5, "#33260a")


@icon("status/dialog-error")
def _(): return ICONS["apps/cheetah-force-quit"]()


@icon("status/dialog-information")
def _():
    i = Icon().shadow(64, 118, 44, 6).ball(64, 62, 52, "#3d8fe0")
    return i.circle(64, 34, 8, "#fff").path("M64 56 V92", stroke="#fff", sw=14)


@icon("status/dialog-question")
def _():
    i = Icon().shadow(64, 118, 44, 6).ball(64, 62, 52, "#3d8fe0")
    return i.path("M46 46 q2-18 19-18 q18 0 18 16 q0 10-10 16 q-8 5-8 14", stroke="#fff", sw=11).circle(65, 94, 7, "#fff")


@icon("status/dialog-password", "status/changes-prevent-aqua")
def _():
    i = Icon().shadow(64, 118, 40, 6)
    i.path("M40 58 V40 q0-28 24-28 t24 28 V58", stroke="#5b6472", sw=14).path("M40 58 V40 q0-28 24-28 t24 28 V58", stroke="#d5dae2", sw=9)
    i.rect(24, 54, 80, 60, 9, i.grad((0, "#ffe59a"), (.5, "#e9b53b"), (1, "#c08a1c")), "#6d4c08", 2.2)
    return i.circle(64, 78, 8, "#4a3406").path("M64 80 V98", stroke="#4a3406", sw=7)


# toolbar
def arrow(d, on=True):
    i = Icon().ball(64, 64, 50, "#4d94e6")
    return i.path({"l": "M74 36 L46 64 L74 92", "r": "M54 36 L82 64 L54 92", "u": "M36 76 L64 48 L92 76"}[d], stroke="#fff", sw=12)


ICONS["actions/go-previous"] = lambda: arrow("l")
ICONS["actions/go-next"] = lambda: arrow("r")
ICONS["actions/go-up"] = lambda: arrow("u")


def gelled(draw, c="#2f7fe0"):
    """A white mark on a blue gel ball: the buttons of viewers and the player."""
    def make():
        i = Icon(); i.shadow(64, 114, 42, 8, .28); i.ball(64, 62, 48, c); draw(i); return i
    return make


def refresh(i):
    """Round again: most of a circle with a head at its end."""
    i.path("M82.4 49.1 A22 22 0 1 0 86 62", stroke="#fff", sw=9)
    i.path("M92 36 L91.5 61 L69 53z", "#fff")


ICONS["actions/view-refresh"] = gelled(refresh)


W = "#ffffff"
GELS = {
    "zoom-in": lambda i: i.path("M64 40 V84 M42 62 H86", stroke=W, sw=10), "zoom-out": lambda i: i.path("M42 62 H86", stroke=W, sw=10),
    "zoom-fit-best": lambda i: i.path("M42 54 V42 H54 M74 42 H86 V54 M86 70 V82 H74 M54 82 H42 V70", stroke=W, sw=8), "zoom-original": lambda i: i.text(64, 73, "1:1", 30, W),
    "object-rotate-left": lambda i: (i.path("M45 50 A24 24 0 1 1 42 72", stroke=W, sw=8), i.path("M36 36 V58 H58z", W)),
    "object-rotate-right": lambda i: (i.path("M83 50 A24 24 0 1 0 86 72", stroke=W, sw=8), i.path("M92 36 V58 H70z", W)),
    "view-fullscreen": lambda i: i.path("M40 40 H58 L40 58z M88 40 V58 L70 40z M88 84 H70 L88 66z M40 84 V66 L58 84z", W),
    "media-playback-start": lambda i: i.path("M52 38 L88 62 L52 86z", W), "media-playback-pause": lambda i: (i.rect(46, 40, 13, 44, 2, W), i.rect(69, 40, 13, 44, 2, W)),
    "media-playback-stop": lambda i: i.rect(45, 43, 38, 38, 3, W),
    "media-skip-forward": lambda i: i.path("M38 42 L60 62 L38 82z M60 42 L82 62 L60 82z M82 42 h8 v40 h-8z", W), "media-skip-backward": lambda i: i.path("M90 42 L68 62 L90 82z M68 42 L46 62 L68 82z M46 42 h-8 v40 h8z", W),
    "list-add": lambda i: i.path("M64 42 V82 M44 62 H84", stroke=W, sw=9), "view-list": lambda i: i.path("M42 46 H86 M42 62 H86 M42 78 H86", stroke=W, sw=8),
    "image-crop": lambda i: i.path("M50 34 V76 H92 M36 48 H78 V90", stroke=W, sw=7),
    "edit-markup": lambda i: (i.path("M44 84 L49 66 L76 39 L89 52 L62 79 Z", W), i.path("M40 92 H88", stroke=W, sw=7)),
    "emblem-ok-aqua": lambda i: i.path("M42 62 L58 80 L88 44", stroke=W, sw=10),
}
for _n, _d in GELS.items(): ICONS["actions/" + _n] = gelled(_d)
ICONS["actions/process-stop"] = gelled(lambda i: i.path("M46 44 L82 80 M82 44 L46 80", stroke=W, sw=10), "#d8362c")

ICONS["actions/go-home"] = lambda: ICONS["places/user-home"]()
ICONS["actions/folder-new"] = lambda: folder(lambda i: i.path("M0 -17 V17 M-17 0 H17", stroke=EMB, sw=8))
ICONS["actions/edit-delete-aqua"] = lambda: trash(False)

# ---- Cheetah-era additions: Launchpad, the renamed Debian programs, the new panes ----------

@icon("apps/cheetah-launchpad", "apps/org.cheetah.Launchpad")
def _():
    i = Icon().shadow(64, 112, 54, 8)
    plate = "M22 22 q2-8 10-8 h64 q8 0 10 8 l14 78 q2 10-8 10 H16 q-10 0-8-10z"
    i.path(plate, i.grad((0, "#f4f6f9"), (.5, "#b8bfca"), (1, "#7d8594")), "#4b5361", 2.2)
    for y in range(18, 110, 3): i.path("M10 %d H118" % y, stroke="#fff", sw=.8, op=.18)
    cols = (("#ef4b3f", "#f6b52e", "#55b946"), ("#4d94e6", "#b464d8", "#3cc3c8"), ("#f08a3c", "#5c6fe0", "#e45a9a"))
    for r in range(3):
        y = 24 + r * 27; h = 21 + r * 1.5
        for c in range(3):
            w = 18 + r * 2.4
            x = 64 - (w * 1.5 + 8) + c * (w + 8)
            i.gel(round(x, 1), y, round(w, 1), round(h, 1), 5, cols[r][c])
    return i.sheen("M24 20 q2-4 8-4 h64 q6 0 8 4 l4 20 q-44-10-88 0z", .55)


def drive_base(i, y=0):
    i.path("M26 %d H102 L118 %d H10z" % (26 + y, 74 + y), i.grad((0, "#fafbfc"), (1, "#c5cbd5")), "#6b7482", 2)
    i.rect(10, 74 + y, 108, 28, 5, i.grad((0, "#eef0f4"), (.5, "#b7beca"), (1, "#878f9e")), "#58606e", 2)
    i.rect(20, 85 + y, 52, 6, 2, "#4c5462")
    return i


@icon("apps/org.gnome.DiskUtility", "apps/gnome-disks", "apps/cheetah-disk-utility")
def _():
    i = drive_base(Icon().shadow(64, 108, 56, 7))
    i.ellipse(52, 50, 26, 13, i.grad((0, "#dfe4ea"), (1, "#ffffff")), "#9aa3b1", 1.5).ellipse(52, 50, 8, 4, "#c0c7d2", "#8a93a1", 1.2)
    i.group("rotate(-38 92 56)", lambda i: (
        i.rect(86, 22, 12, 62, 5, i.grad((0, "#5d6573"), (.45, "#f4f6f9"), (1, "#5d6573"), x2=1, y2=0), "#3c434f", 1.6),
        i.path("M80 22 q0-14 12-14 q12 0 12 14 l-6 6 v-12 h-12 v12z", i.grad((0, "#5d6573"), (.45, "#f4f6f9"), (1, "#5d6573"), x2=1, y2=0), "#3c434f", 1.6)))
    return i.ball(104, 88, 5, "#43b93a")


@icon("apps/org.gnome.Logs", "apps/gnome-logs", "apps/utilities-log-viewer", "apps/cheetah-console")
def _():
    i = Icon().shadow(64, 116, 50, 7)
    i.rect(12, 12, 104, 96, 8, i.grad((0, "#f5f6f8"), (1, "#a9b0bc")), "#58606e", 2)
    i.rect(20, 26, 88, 74, 3, i.grad((0, "#1a1d22"), (1, "#30353e")), "#0c0e11", 1.4)
    for k, w in enumerate((70, 52, 62, 40, 66, 30, 56)):
        i.rect(26, 33 + k * 9, w, 3.4, 1, "#f6c04a" if k in (2, 5) else "#d9e6f5", op=.9)
    i.rect(12, 12, 104, 12, 8, i.grad((0, "#fdfdfe"), (1, "#c4cad4")), "#58606e", 1.6)
    i.path("M92 58 l18 32 h-36z", i.grad((0, "#ffd95e"), (1, "#f0a422")), "#6d4c08", 1.6)
    i.path("M92 68 v10", stroke="#33260a", sw=4).circle(92, 84, 2.2, "#33260a")
    return i.sheen("M22 28 h84 v10 q-42 4-84 14z", .16)


@icon("apps/hardinfo2", "apps/hardinfo", "apps/cheetah-system-profiler")
def _():
    i = screen(Icon(), glass="#2f6fc6")
    i.rect(40, 34, 32, 32, 3, "#2a303b", "#0f1318", 1.2)
    for k in range(5):
        for x in (36, 72): i.rect(x, 37 + k * 6, 4, 2.4, 0, "#d6dbe3")
    i.rect(46, 40, 20, 20, 2, i.grad((0, "#8b94a3"), (1, "#3b424e")))
    i.rect(88, 82, 12, 32, 5, i.grad((0, "#30241a"), (.4, "#a97a48"), (1, "#3a2818"), x2=1, y2=0), "#1f150c", 1.4, extra='transform="rotate(-42 94 84)"')
    i.circle(80, 70, 21, i.rgrad((0, "#f3faff", .55), (1, "#a9d4f7", .5)), "#c2a047", 6)
    return i.path("M66 64 q4-10 14-11", stroke="#fff", sw=3, op=.9)


@icon("apps/gnome-nettool", "apps/org.gnome.Nettool", "apps/cheetah-network-utility")
def _():
    i = Icon().shadow(64, 118, 46, 6).ball(56, 58, 46, "#3d8fe0")
    for rx in (46, 28, 10): i.ellipse(56, 58, rx, 45, "none", "#fff", 1.3, .45)
    for y, w in ((34, 38), (58, 46), (82, 38)): i.path("M%d %d h%d" % (56 - w, y, 2 * w), stroke="#fff", sw=1.3, op=.45)
    i.circle(94, 92, 28, i.grad((0, "#fbfcfd"), (.5, "#c3c9d3"), (1, "#868f9e")), "#4d5563", 2)
    i.circle(94, 92, 21, i.grad((0, "#ffffff"), (1, "#e3e8ef")), "#8a93a1", 1.2)
    for k in range(7):
        a = math.pi * (1.1 + k * .8 / 6)
        i.path("M%.1f %.1f L%.1f %.1f" % (94 + 15 * math.cos(a), 94 + 15 * math.sin(a), 94 + 19 * math.cos(a), 94 + 19 * math.sin(a)), stroke="#3a4350", sw=1.6)
    i.path("M94 94 L108 80", stroke="#d23b2f", sw=3).circle(94, 94, 3, "#3a4350")
    return i


@icon("apps/org.gnome.SimpleScan", "apps/simple-scan", "apps/scanner", "devices/scanner", "apps/cheetah-image-capture")
def _():
    i = Icon().shadow(64, 112, 58, 7)
    i.path("M18 62 L28 24 H108 L118 62z", i.grad((0, "#eef1f5"), (1, "#aab2bf")), "#58606e", 2)
    i.path("M30 58 L38 30 H98 L106 58z", i.grad((0, "#1c2b40"), (1, "#3f6fa8")), "#1a2433", 1.2)
    i.path("M46 54 L52 34 H82 L88 54z", "#ffffff", "#8a93a1", 1)
    i.path("M49 52 l5-16 h26 l5 16z", i.grad((0, "#5aa6ee"), (.6, "#cfe8fb"), (.61, "#4d9e4a"), (1, "#2d6f33")))
    i.rect(10, 62, 108, 34, 6, i.grad((0, "#fbfcfd"), (.5, "#c9ced7"), (1, "#8a93a1")), "#4d5563", 2)
    i.rect(22, 76, 50, 5, 2, "#4c5462")
    i.ball(104, 79, 4.5, "#43b93a")
    return i.sheen("M32 28 h68 l3 10 q-38-6-74 2z", .45)


@icon("apps/org.gnome.Chess", "apps/gnome-chess", "apps/cheetah-chess")
def _():
    i = Icon().shadow(64, 116, 58, 7)
    for r in range(4):
        for c in range(6):
            y0, y1 = 70 + r * 11, 81 + r * 11
            def xs(y, c): w = 36 + (y - 70) * .55; return 64 - w + c * w / 3
            d = "M%.1f %d L%.1f %d L%.1f %d L%.1f %dz" % (xs(y0, c), y0, xs(y0, c + 1), y0, xs(y1, c + 1), y1, xs(y1, c), y1)
            i.path(d, "#3c2a1a" if (r + c) % 2 else "#f2e2c4")
    i.path("M28 70 H100 L124 114 H4z", "none", "#2a1b0c", 2)
    piece = "M64 14 q11 0 11 11 q0 8-6 11 q10 4 10 12 h-6 q3 16 12 30 h-42 q9-14 12-30 h-6 q0-8 10-12 q-6-3-6-11 q0-11 11-11z"
    i.path(piece, i.grad((0, "#5a606a"), (.5, "#0e1116"), (1, "#3a3f47"), x2=1, y2=0), "#000", 1.6)
    i.rect(38, 78, 52, 10, 5, i.grad((0, "#4a505a"), (1, "#0e1116")), "#000", 1.6)
    return i.path("M58 20 q4-4 9-2", stroke="#fff", sw=3, op=.7).path("M50 50 q4 18-4 26", stroke="#fff", sw=2.4, op=.35)


@icon("apps/org.gnome.Contacts", "apps/gnome-contacts", "apps/x-office-address-book", "apps/cheetah-address-book")
def _():
    i = Icon().shadow(64, 118, 46, 6)
    for k, c in enumerate(("#ef4b3f", "#f6b52e", "#55b946", "#4d94e6")): i.rect(98, 22 + k * 20, 14, 16, 3, c, mix(c, -.5), 1.2)
    i.rect(22, 12, 80, 104, 6, "#f5efe0", "#7a6a4a", 1.4)
    i.rect(16, 8, 82, 104, 7, i.grad((0, "#7a4a24"), (.5, "#b27a45"), (1, "#6a3c1a"), x2=1, y2=.3), "#3d220c", 2)
    i.rect(16, 8, 14, 104, 5, i.grad((0, "#4a2a10"), (1, "#7a4a24"), x2=1, y2=0))
    for y in (18, 102): i.path("M18 %d H96" % y, stroke="#e8c98a", sw=1.4, op=.6)
    i.circle(64, 60, 24, i.grad((0, "#f8f1e2"), (1, "#d9c9a6")), "#3d220c", 1.6)
    return i.text(64, 72, "@", 34, "#5a3414", family="DejaVu Sans, sans-serif")


def office(mark, c):
    def make():
        i = page(mark)
        i.gel(18, 92, 30, 24, 7, c)
        return i.path("M25 100 h16 M25 106 h12", stroke="#fff", sw=2.6)
    return make


ICONS["apps/libreoffice-writer"] = office(lambda i: (lines(i, 32, 44, 58, 6), i.group("rotate(36 84 74)", lambda i: (
    i.rect(78, 30, 12, 62, 2, i.grad((0, "#f6b52e"), (.5, "#ffe28a"), (1, "#c48a14"), x2=1, y2=0), "#6d4c08", 1.2),
    i.path("M78 92 h12 l-6 14z", "#f3dcb0", "#6d4c08", 1.2), i.rect(78, 24, 12, 8, 2, "#ef8b80", "#7a2a22", 1.2)))), "#3a86e0")
ICONS["apps/libreoffice-calc"] = office(lambda i: ([i.rect(30, 42 + 9 * k, 64, 1.6, 0, "#7d8ba1") for k in range(7)], [i.rect(30 + 16 * k, 42, 1.6, 55, 0, "#7d8ba1") for k in range(5)],
    i.rect(31, 43, 63, 7, 0, "#63b356", op=.6), i.path("M52 88 l10-14 10 6 16-20", stroke="#2f6fc6", sw=3.5)), "#43a83a")
ICONS["apps/libreoffice-impress"] = office(lambda i: (i.rect(28, 42, 66, 46, 2, "#e9f2fc", "#4d80bd", 1.6), i.path("M61 65 L61 46 A19 19 0 1 1 44 74z", "#f08a3c", "#a3501a", 1.2),
    i.path("M58 62 L58 45 A17 17 0 0 0 42 69z", "#4d94e6", "#1f56a8", 1.2)), "#e07a2c")
def shapes(i):
    i.rect(32, 40, 32, 30, 2, "#8cc2f6", "#1f56a8", 1.6)
    i.circle(76, 60, 17, "#f6a04a", "#a3501a", 1.6)
    i.path("M54 66 l19 30 H35z", "#7fd06c", "#2c6d24", 1.6)


def sigma(i):
    i.path("M82 52 V42 H38 L60 65 38 88 H82 V78", stroke="#1d7f86", sw=8)


def database(i):
    for y in (72, 58, 44):
        i.path("M38 %d v9 a24 8 0 0 0 48 0 v-9z" % y, i.grad((0, "#aab3c2"), (.45, "#f4f6fa"), (1, "#8d97a8"), x2=1, y2=0), "#636d7e", 1.4)
        i.ellipse(62, y, 24, 8, "#e6eaf1", "#636d7e", 1.4)


ICONS["apps/libreoffice-draw"] = office(shapes, "#d9a016")
ICONS["apps/libreoffice-math"] = office(sigma, "#23989f")
ICONS["apps/libreoffice-base"] = office(database, "#8a55c4")
ICONS["apps/libreoffice-startcenter"] = office(lambda i: [(i.rect(x, y, 30, 34, 3, "#fff", "#7d8593", 1.4), i.rect(x + 5, y + 6, 20, 5, 2, c), lines(i, x + 5, y + 16, 20, 3, 6))
    for x, y, c in ((31, 38, "#3a86e0"), (65, 38, "#43a83a"), (31, 76, "#e07a2c"), (65, 76, "#d9a016"))], "#5b6b84")
ICONS["apps/libreoffice-main"] = ICONS["apps/libreoffice-startcenter"]
ICONS["mimetypes/x-office-drawing"] = lambda: page(shapes)
ICONS["mimetypes/application-vnd.oasis.opendocument.formula"] = lambda: page(sigma)
ICONS["mimetypes/application-vnd.oasis.opendocument.database"] = lambda: page(database)
ICONS["apps/org.gnome.font-viewer"] = ICONS["apps/gnome-font-viewer"] = lambda: ICONS["mimetypes/font-x-generic"]()
ICONS["apps/org.gnome.Characters"] = ICONS["apps/gnome-characters"] = lambda: ICONS["apps/cheetah-keycaps"]()


@icon("apps/org.gnome.baobab", "apps/baobab", "apps/cheetah-disk-usage")
def _():
    i = drive_base(Icon().shadow(64, 108, 56, 7))
    i.ellipse(64, 50, 32, 15, "#fff", "#8a93a1", 1.4)
    i.path("M64 50 L64 35 A32 15 0 0 1 95 53z", "#ef4b3f", "#7a1f18", 1)
    i.path("M64 50 L95 53 A32 15 0 0 1 52 64.5z", "#4d94e6", "#1f56a8", 1)
    i.path("M64 50 L52 64.5 A32 15 0 0 1 40 40z", "#55b946", "#2c6d24", 1)
    return i.ball(104, 88, 5, "#43b93a")


def rune(i, cx, cy, s, c="#fff", sw=5):
    return i.path("M%.1f %.1f L%.1f %.1f L%.1f %.1f V%.1f L%.1f %.1f L%.1f %.1f" % (
        cx - s * .45, cy - s * .4, cx + s * .45, cy + s * .4, cx, cy + s * .85, cy - s * .85, cx + s * .45, cy - s * .4, cx - s * .45, cy + s * .4), stroke=c, sw=sw)


@icon("apps/pref-bluetooth", "apps/blueman", "apps/bluetooth", "apps/preferences-system-bluetooth", "devices/bluetooth", "status/bluetooth-active")
def _():
    i = Icon().shadow(64, 118, 36, 6)
    i.rect(30, 8, 68, 106, 34, i.grad((0, "#1f56a8"), (.5, "#3d8fe0"), (1, "#8cc2f6")), "#10325f", 2.2)
    i.rect(36, 12, 56, 40, 28, i.grad((0, "#fff", .8), (1, "#fff", .05)))
    return rune(i, 64, 62, 36, sw=7)


@icon("apps/pref-international", "apps/preferences-desktop-locale", "apps/preferences-desktop-language")
def _():
    i = Icon().shadow(64, 118, 46, 6).ball(56, 66, 48, "#3d8fe0")
    i.path("M22 50 q14-16 28-8 q6 8-4 14 q-12 4-8 14 q-8 8-16 0 q-6-10 0-20z M64 72 q14-10 30 0 q2 18-10 30 q-10 2-12-10 q-12-8-8-20z", "#7cc76a", "#3c7f33", 1.2, .9)
    i.ellipse(56, 38, 32, 16, i.grad((0, "#fff", .7), (1, "#fff", 0)))
    i.path("M74 10 h40 q8 0 8 8 v24 q0 8-8 8 h-18 l-12 10 v-10 h-10 q-8 0-8-8 v-24 q0-8 8-8z", i.grad((0, "#ffffff"), (1, "#dfe5ee")), "#5b6472", 2)
    return i.text(94, 39, "Aa", 20, "#2b3340", weight="normal", family="DejaVu Serif, serif")


@icon("apps/pref-notifications", "apps/preferences-system-notifications", "apps/notification-area")
def _():
    i = Icon().shadow(64, 116, 50, 7)
    for k, (x, y, op) in enumerate(((26, 12, .55), (18, 30, .8), (10, 50, 1))):
        i.rect(x, y, 96, 40, 9, i.grad((0, "#ffffff"), (1, "#dfe4ec")), "#6b7482", 1.8, op=op)
    i.ball(28, 70, 11, "#3d8fe0").path("M28 64 v1 M28 69 v8", stroke="#fff", sw=4)
    for k, w in enumerate((56, 40)): i.rect(46, 62 + k * 10, w, 4, 2, "#5b6472" if not k else "#9aa3b1")
    i.circle(104, 86, 14, i.grad((0, "#ff8a76"), (1, "#c62b1f")), "#6d1d12", 1.8)
    return i.text(104, 92, "3", 16, "#fff")


ICONS["apps/pref-printers"] = lambda: ICONS["devices/printer"]()


@icon("apps/pref-access", "apps/preferences-desktop-accessibility", "apps/accessibility", "apps/preferences-universal-access")
def _():
    i = Icon().shadow(64, 118, 44, 6).ball(64, 62, 52, "#3d8fe0")
    i.circle(64, 62, 40, "none", "#fff", 4)
    i.circle(64, 36, 7, "#fff")
    return i.path("M38 50 Q64 56 90 50 M64 54 V72 M64 72 L52 96 M64 72 L76 96", stroke="#fff", sw=7)


@icon("apps/pref-sharing", "apps/preferences-system-sharing", "apps/folder-remote")
def _():
    i = folder(lambda i: (i.circle(-12, -10, 8, EMB), i.path("M-26 16 q0-16 14-16 t14 16z", EMB), i.circle(12, -6, 7, "#4d94e6"), i.path("M0 18 q0-14 12-14 t12 14z", "#4d94e6")))
    return i.ball(104, 26, 15, "#43b93a").path("M96 26 h16 M106 20 l6 6 -6 6", stroke="#fff", sw=3.5)


def mesh_trash(full):
    """The wire-mesh basket."""
    i = Icon().shadow(64, 120, 40, 7)
    body = "M26 32 H102 L93 112 q-1 6-7 6 H42 q-6 0-7-6z"
    if full:
        for x, y, r, rot in ((44, 24, 16, 20), (66, 18, 18, -14), (84, 25, 15, 33)):
            i.add('<g transform="rotate(%d %d %d)">' % (rot, x, y))
            i.path("M%d %d l%d -%d l%d %d l%d %d l-%d %d l-%d -%d z" % (x - r, y, r, r * .8, r * .9, r * .4, r * .2, r, r, r * .7, r * 1.1, r * .6), i.grad((0, "#ffffff"), (1, "#cfd6e0")), "#8b94a3", 1.3); i.add("</g>")
    i.path(body, i.grad((0, "#3a414d", .35), (.5, "#8b94a3", .15), (1, "#3a414d", .35), x2=1, y2=0))
    clip = i.clip(body)
    i.add('<g clip-path="%s">' % clip)
    for k in range(-10, 14):
        x = 14 + k * 9
        i.path("M%d 30 l60 90 M%d 30 l-60 90" % (x, x + 18), stroke="#4d5563", sw=1.4, op=.85)
        i.path("M%d 30 l60 90" % (x + .8), stroke="#eef1f5", sw=.6, op=.7)
    i.add("</g>")
    i.path(body, "none", "#4d5563", 2)
    i.path("M36 108 q28 8 56 0", stroke="#e9edf2", sw=4).path("M36 108 q28 8 56 0", stroke="#4d5563", sw=1)
    if not full: i.ellipse(64, 32, 38, 8, i.grad((0, "#4b5361", .7), (1, "#8b94a3", .4)))
    return i.path("M25 32 a39 8.5 0 0 0 78 0 a39 8.5 0 0 0 -78 0", stroke="#f7f9fb", sw=4.5).path("M25 32 a39 8.5 0 0 0 78 0 a39 8.5 0 0 0 -78 0", stroke="#4d5563", sw=1.2)


ICONS["places/user-trash"] = ICONS["actions/edit-delete-aqua"] = lambda: mesh_trash(False)
ICONS["places/user-trash-full"] = lambda: mesh_trash(True)


@icon("apps/cheetah-calendar", "apps/calendar", "apps/office-calendar", "apps/x-office-calendar", "apps/org.gnome.Calendar")
def _():
    i = Icon().shadow(64, 117, 48, 6)
    i.rect(16, 18, 96, 94, 7, i.grad((0, "#ffffff"), (1, "#dfe5ee")), "#6b7482", 2)
    i.path("M16 42 V25 q0-7 7-7 h82 q7 0 7 7 v17z", i.grad((0, "#8cc2f6"), (.5, "#3d8fe0"), (1, "#2a63b0")), "#1c447c", 2)
    for x in (34, 54, 74, 94): i.rect(x - 3, 9, 6, 20, 3, i.grad((0, "#7f8896"), (.4, "#f5f7f9"), (1, "#6b7482"), x2=1, y2=0), "#4d5563", 1.2)
    for r in range(4):
        for c in range(6):
            if 1 <= r * 6 + c < 22: i.rect(25 + c * 13.4, 51 + r * 14, 10.6, 10, 2, "#c9d3e0")
    return i.gel(48, 75, 19, 17, 5, "#f08a3c")


@icon("apps/cheetah-dictionary", "apps/accessories-dictionary", "apps/org.xfce.Dictionary")
def _():
    i = Icon().shadow(64, 118, 48, 6)
    i.path("M28 100 q0-10 10-10 H106 v22 H38 q-10 0-10-12z", i.grad((0, "#d9cfb8"), (1, "#fbf6ea")), "#5a4a2a", 1.6)
    for y in (97, 101.5, 106): i.path("M36 %s H105" % y, stroke="#b3a585", sw=1)
    i.path("M22 100 V22 q0-12 12-12 H106 V90 H38 q-10 0-10 11 q0 11 10 11 H106 v4 H36 q-14 0-14-16z", i.grad((0, "#4d94e6"), (.5, "#2a63b0"), (1, "#1c447c")), "#10325f", 2)
    i.rect(44, 26, 50, 44, 4, i.grad((0, "#ffffff"), (1, "#e4eaf2")), "#10325f", 1.6)
    i.text(69, 57, "Aa", 26, "#2b3340", weight="normal", family="DejaVu Serif, serif")
    return i.path("M31 86 V24 q0-6 6-6", stroke="#fff", sw=2.5, op=.55)


def _pen(i): i.group("rotate(40)", lambda i: (i.rect(-4, -20, 8, 28, 1.5, EMB), i.path("M-4 10 H4 L0 20z", EMB)))
def _code(i): i.path("M-10 -11 L-21 0 L-10 11 M10 -11 L21 0 L10 11 M4 -15 L-4 15", stroke=EMB, sw=5)
def _dice(i): i.rect(-17, -17, 34, 34, 6, EMB); [i.circle(x, y, 3.4, "#f4f8fd") for x, y in ((-8, -8), (8, -8), (0, 0), (-8, 8), (8, 8))]
def _flask(i): i.path("M-6 -19 H6 M-4 -17 V-5 L-16 15 q-1 3 3 3 H13 q4 0 3-3 L4 -5 V-17", EMB, EMB, 4)
def _play(i): i.path("M-12 -18 L18 0 L-12 18z", EMB)


for _n, _e in (("accessories", _pen), ("development", _code), ("games", _dice), ("graphics", _pics), ("multimedia", _play), ("office", _docs), ("science", _flask), ("system", _tools)):
    ICONS["categories/applications-" + _n] = (lambda e: lambda: folder(e))(_e)


# the menu bar's status icons are flat shapes, painted in the colour of its text
class Panel(Icon):
    def svg(self): return '<svg xmlns="http://www.w3.org/2000/svg" width="22" height="22" viewBox="0 0 22 22">\n%s\n</svg>\n' % "\n".join(self.body)


def volume(waves):
    i = Panel().path("M2 8.5 H5 L9.5 4.5 V17.5 L5 13.5 H2z", "#000")
    if not waves: return i.path("M12.5 8 l6 6 M18.5 8 l-6 6", stroke="#000", sw=1.4)
    for k in range(waves):
        r = 4 + k * 3
        i.path("M%.2f %.2f A%d %d 0 0 1 %.2f %.2f" % (9 + r * .73, 11 - r * .68, r, r, 9 + r * .73, 11 + r * .68), stroke="#000", sw=1.4)
    return i


def wired(on):
    i = Panel().path("M6.5 7 l-4 4 4 4 M15.5 7 l4 4 -4 4", stroke="#000", sw=1.6)
    if on: [i.circle(11 + k * 3, 11, 1, "#000") for k in (-1, 0, 1)]
    return i


def signal(level):
    i = Panel().circle(11, 16.5, 1.6, "#000", op=None if level else .3)
    for k in range(1, 4):
        r = 1.5 + k * 3.4
        i.path("M%.2f %.2f A%.1f %.1f 0 0 1 %.2f %.2f" % (11 - r * .707, 16.5 - r * .707, r, r, 11 + r * .707, 16.5 - r * .707), stroke="#000", sw=1.8, op=None if level > k else .25)
    return i


def battery(level, charging):
    i = Panel().rect(1.5, 6.5, 17, 9, 1, "none", "#000").rect(19, 9, 2, 4, 0, "#000")
    if not charging: return i.rect(3, 8, 14 * level / 100, 6, 0, "#000") if level else i
    # the bolt stands clear of the charge
    i.rect(3, 8, 14 * level / 100, 6, 0, "#000", op=.35)
    return i.path("M12 5 L7 11.6 H10 L8.5 17 L13.5 10 H10.4z", "#000")


for _k, _n in enumerate(("muted", "low", "medium", "high")): ICONS["status/audio-volume-%s-panel" % _n] = (lambda k: lambda: volume(k))(_k)
ICONS["status/nm-device-wired"] = lambda: wired(True)
ICONS["status/nm-no-connection"] = lambda: wired(False)
for _k, _n in enumerate(("00", "25", "50", "75", "100")): ICONS["status/nm-signal-" + _n] = (lambda k: lambda: signal(k))(_k)
for _k in range(0, 101, 20):
    for _c in (False, True): ICONS["status/battery-%03d%s" % (_k, "-charging" if _c else "")] = (lambda k, c: lambda: battery(k, c))(_k, _c)


@icon("apps/cheetah-logo")
def _():
    """The menu bar's mark. Only the paw, so that its outline can be painted in one colour."""
    i = Icon()
    return paw(i, 64, 66, 72, i.add('<defs><linearGradient id="p" gradientUnits="userSpaceOnUse" x1="0" y1="8" x2="0" y2="120"><stop offset="0" stop-color="#1a55b8"/><stop offset=".55" stop-color="#3a88eb"/><stop offset="1" stop-color="#8cd8ff"/></linearGradient></defs>') and "url(#p)")


ALIAS = {
    "mimetypes": {"text-x-generic": ["text-css", "text-markdown", "text-csv", "text-x-log", "application-json", "application-xml", "text-xml", "text-x-readme"],
                  "x-office-document": ["application-msword", "application-vnd.oasis.opendocument.text", "application-rtf", "text-rtf"],
                  "x-office-drawing": ["application-vnd.oasis.opendocument.graphics"],
                  "text-x-script": ["text-x-python", "text-x-csrc", "text-x-chdr", "application-javascript", "text-x-c++src"],
                  "package-x-generic": ["application-zip", "application-x-tar", "application-x-compressed-tar", "application-x-7z-compressed", "application-vnd.debian.binary-package", "application-x-deb", "application-x-rar", "application-gzip", "application-x-xz-compressed-tar"]},
}

INDEX = """[Icon Theme]
Name=Cheetah
Comment=Glossy icons for the Cheetah desktop
Inherits=Adwaita,gnome,hicolor
Example=folder
Directories=%s

%s"""


def main():
    shutil.rmtree(OUT, ignore_errors=True)
    dirs = {}
    for name, fn in ICONS.items():
        d, n = name.split("/")
        dirs.setdefault(d, 0)
        dirs[d] += 1
        p = os.path.join(OUT, "scalable", d)
        os.makedirs(p, exist_ok=True)
        svg = fn().svg()
        for f in [n] + ALIAS.get(d, {}).get(n, []):
            with open(os.path.join(p, f + ".svg"), "w") as fh: fh.write(svg)
    ctx = {"apps": "Applications", "places": "Places", "mimetypes": "MimeTypes", "devices": "Devices", "categories": "Categories", "actions": "Actions", "status": "Status"}
    ds = sorted(dirs)
    secs = "\n".join("[scalable/%s]\nContext=%s\nSize=128\nMinSize=16\nMaxSize=512\nType=Scalable\n" % (d, ctx[d]) for d in ds)
    with open(os.path.join(OUT, "index.theme"), "w") as fh: fh.write(INDEX % (",".join("scalable/" + d for d in ds), secs))
    print("%d icons in %s" % (sum(dirs.values()), OUT))


if __name__ == "__main__":
    main()
