#!/usr/bin/env python3
"""Renders the desktop pictures: broad arcs of light, one soft edge each.
Needs numpy and Pillow; the results are checked in, so users do not."""
import os, sys
import numpy as np
from PIL import Image

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
from cheetah.accents import ACCENTS, mix  # noqa: E402

OUT = sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(__file__), "..", "data", "wallpapers")
W, H = 2560, 1600
y, x = np.mgrid[0:H, 0:W].astype(np.float32)
x = x / W * 1.6
y = y / H

# centre x, centre y, radius, reach of the glow, strength, which side glows
ARCS = [(-0.35, 1.95, 1.62, .34, .62, 1), (2.05, -0.75, 1.42, .40, .50, 1), (0.30, 2.55, 2.02, .22, .42, -1),
        (1.95, 1.75, 1.28, .30, .44, 1), (0.55, -1.30, 1.72, .26, .38, 1), (-0.80, 0.10, 1.30, .36, .30, -1)]


def light(arcs):
    v = np.zeros((H, W), np.float32)
    for cx, cy, r, reach, k, side in arcs:
        d = (np.hypot(x - cx, y - cy) - r) * side
        edge = 1 / (1 + np.exp(np.clip(-d / .0035, -40, 40)))
        v += k * edge * np.exp(-np.clip(d, 0, None) / reach) * (0.55 + 0.45 * np.cos((x - 0.8) * 1.1))
    return v


def render(name, stops, base, arcs=ARCS, extra=None):
    v = base + light(arcs)
    v = v / (1 + 0.32 * v)
    if extra is not None: v = v + extra
    pos = np.array([p for p, _ in stops]); cols = np.array([[int(c[i:i + 2], 16) for i in (1, 3, 5)] for _, c in stops], float)
    out = np.stack([np.interp(v, pos, cols[:, k]) for k in range(3)], -1)
    out += np.random.default_rng(1).normal(0, 0.9, out.shape)                # dither away the banding
    Image.fromarray(np.clip(out, 0, 255).astype(np.uint8)).save(os.path.join(OUT, name + ".jpg"), quality=91, optimize=True)


base = 0.18 + 0.16 * (1 - y) + 0.10 * np.exp(-((x - .8) ** 2 + (y - .45) ** 2) / .5)
os.makedirs(OUT, exist_ok=True)
render("Aqua Blue", [(0, "#0b2a63"), (.25, "#1f55a8"), (.5, "#3f83d3"), (.75, "#79b3ec"), (1.05, "#d6ecfd")], base)
render("Aqua Graphite", [(0, "#2b323d"), (.25, "#4d5866"), (.5, "#7b8797"), (.75, "#aab4c1"), (1.05, "#e6eaef")], base)
for a in ACCENTS.values():                                                   # one to go with each of the other accents
    if a.title in ("Blue", "Graphite"): continue
    g, k, w = a.gel[1], (0, 0, 0), (1, 1, 1)
    h = lambda c: "#%02x%02x%02x" % tuple(int(round(v * 255)) for v in c)
    render("Aqua " + a.title, [(0, h(mix(a.rgb, k, .68))), (.25, h(mix(a.rgb, k, .28))), (.5, h(mix(g, k, .06))), (.75, h(mix(g, w, .38))), (1.05, h(mix(g, w, .82)))], base)
render("Deep Water", [(0, "#04101f"), (.3, "#0b3350"), (.55, "#146a86"), (.8, "#3fb0b8"), (1.05, "#c8f2ea")], base * .8)
render("Savanna", [(0, "#4a2208"), (.25, "#97521a"), (.5, "#d1892f"), (.75, "#efbd62"), (1.05, "#fff1cc")], base)
print("wallpapers in", OUT)
