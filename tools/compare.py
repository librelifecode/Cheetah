#!/usr/bin/env python3
"""Runs the Python original of a program and its C++ port side by side and says where they differ.

  tools/compare.py stickies [options] [-- ARGUMENTS OF THE PROGRAM]

    --step "in Note , click 40 40 , type hello"   xdrive.py commands; a picture is taken after each step (repeat it)
    --home DIR         files to start with: DIR is copied over the throwaway home (config/, data/, cache/, files/ …)
    --out DIR          where the pictures and dumps go (default build/compare/NAME)
    --wait SECONDS     how long to let the program settle (1.5)
    --size WxH         of the display (1100x800)
    --env NAME=VALUE   for both programs (repeat it)
    --original REV     where the Python original is taken from (the commit the ports started from)
    --only py|cc       run one of the two
    --binary PATH      the port, if not build/cheetah-NAME: one built with -fsanitize=address, for example

Each runs alone on a display (Xvfb), a session bus and a home of its own, under cheetah-wm, so nothing
reaches the desktop you are using.  Compared are the pictures, the menus and actions the program offers on
the bus, what it prints, and the files it leaves in its home.  Exits with 1 if anything differs."""
import argparse
import difflib
import filecmp
import json
import os
import shutil
import signal
import subprocess
import sys
import tempfile
import time

ROOT = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
BASE = "dab540d"                                                    # the last commit with every program in Python
MODULES = {"process-viewer": "cheetah.apps.processviewer", "help-viewer": "cheetah.apps.helpviewer", "finder": "cheetah.finder.main", "preferences": "cheetah.prefs.main"}

SHOT = r"""
import sys, gi
gi.require_version("Gdk", "3.0"); gi.require_version("Gtk", "3.0")
from gi.repository import Gdk, Gtk
w = Gdk.get_default_root_window(); Gdk.pixbuf_get_from_window(w, 0, 0, w.get_width(), w.get_height()).savev(sys.argv[1], "png", [], [])
"""
# what the program offers on the bus: its actions with their states, and its menus with everything in them
OFFERS = r"""
import json, sys
from gi.repository import Gio, GLib
bus = Gio.bus_get_sync(Gio.BusType.SESSION, None)
def ask(name, path, iface, method, arg=None): return bus.call_sync(name, path, iface, method, arg, None, 0, 4000, None).unpack()
def walk(name, path):
    out = [path]
    try: xml = ask(name, path, "org.freedesktop.DBus.Introspectable", "Introspect")[0]
    except GLib.Error: return []
    for n in Gio.DBusNodeInfo.new_for_xml(xml).nodes: out += walk(name, path.rstrip("/") + "/" + n.path)
    return out
def menu(name, path):
    seen, todo, out = set(), [0], {}
    while todo:
        g = todo.pop(0)
        if g in seen: continue
        seen.add(g)
        for group, m, items in ask(name, path, "org.gtk.Menus", "Start", GLib.Variant("(au)", ([g],)))[0]:
            out["%d:%d" % (group, m)] = items
            for it in items:
                for k in (":section", ":submenu"):
                    if k in it: todo.append(it[k][0])
    def tree(key):
        r = []
        for it in out.get(key, []):
            d = {k: v for k, v in sorted(it.items()) if not k.startswith(":")}
            for k in (":section", ":submenu"):
                if k in it: d[k] = tree("%d:%d" % tuple(it[k]))
            r.append(d)
        return r
    return tree("0:0")
result = {}
names = [n for n in ask("org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus", "ListNames")[0] if n.startswith("org.cheetah.")]
for n in sorted(names):
    for p in walk(n, "/"):
        try: result["%s %s actions" % (n, p)] = {k: v for k, v in sorted(ask(n, p, "org.gtk.Actions", "DescribeAll")[0].items())}
        except GLib.Error: pass
        try: result["%s %s menu" % (n, p)] = menu(n, p)
        except GLib.Error: pass
print(json.dumps(result, indent=1, ensure_ascii=False, default=str))
"""
DIFF = r"""
import sys, gi
gi.require_version("GdkPixbuf", "2.0")
from gi.repository import GdkPixbuf, GLib
a, b = (GdkPixbuf.Pixbuf.new_from_file(p) for p in sys.argv[1:3])
if (a.get_width(), a.get_height()) != (b.get_width(), b.get_height()): print("sizes differ"); sys.exit()
W, H, R, N = a.get_width(), a.get_height(), a.get_rowstride(), a.get_n_channels()
x, y = a.get_pixels(), b.get_pixels()
if x == y: print("same"); sys.exit()
n = most = 0; box = [W, H, 0, 0]; out = bytearray(b"\xff" * (W * H * 3))
for r in range(H):
    p, q = x[r * R:r * R + W * N], y[r * R:r * R + W * N]
    if p == q: continue
    for c in range(W):
        u, v = p[c * N:c * N + 3], q[c * N:c * N + 3]
        if u != v:
            n += 1; most = max(most, *(abs(i - j) for i, j in zip(u, v)))
            box = [min(box[0], c), min(box[1], r), max(box[2], c), max(box[3], r)]; out[(r * W + c) * 3:(r * W + c) * 3 + 3] = b"\xff\0\0"
GdkPixbuf.Pixbuf.new_from_bytes(GLib.Bytes.new(bytes(out)), 0, False, 8, W, H, W * 3).savev(sys.argv[3], "png", [], [])
print("%d pixels differ, by up to %d, within x %d-%d, y %d-%d" % (n, most, box[0], box[2], box[1], box[3]))
"""


def original(rev):
    """The tree of the revision with the Python programs, unpacked once."""
    d = os.path.join(ROOT, "build", "original-" + rev)
    if not os.path.isdir(d):
        t = tempfile.mkdtemp(dir=os.path.join(ROOT, "build"))
        a = subprocess.Popen(["git", "-C", ROOT, "archive", rev, "cheetah", "data/help", "data/updates.md", "data/wallpapers"], stdout=subprocess.PIPE)
        subprocess.run(["tar", "-x", "-C", t], stdin=a.stdout, check=True)
        try: os.rename(t, d)
        except OSError: pass                                         # another run was faster
    return d


def children(pid):
    out = [pid]
    try:
        with open("/proc/%d/task/%d/children" % (pid, pid)) as f: kids = [int(x) for x in f.read().split()]
    except OSError: kids = []
    for k in kids: out += children(k)
    return out


def memory(pid):
    """What would be free if it ended, in MB."""
    try:
        with open("/proc/%d/smaps_rollup" % pid) as f: return sum(int(l.split()[1]) for l in f if l.startswith("Private_")) / 1024          # its own; what is shared depends on what else runs
    except OSError: return 0


def owner(n):
    """The process whose display this is."""
    try:
        with open("/tmp/.X%d-lock" % n) as f: return int(f.read())
    except (OSError, ValueError): return 0


def play(which, a, out):
    """One of the two, from start to end.  Returns the home it leaves and what was measured."""
    left = tempfile.mkdtemp(prefix=which + "-home-", dir=out)
    home = os.path.join(tempfile.gettempdir(), "cheetah-compare")       # the same path for both, since programs may show it: each has a mount of its own there
    os.makedirs(home, exist_ok=True); subprocess.run(["mount", "--bind", left, home], check=True)
    env = {k: v for k, v in os.environ.items() if not k.startswith(("XDG_", "DBUS_", "GTK_", "CHEETAH_", "WAYLAND")) and k not in ("SESSION_MANAGER", "DISPLAY", "PYTHONPATH", "DESKTOP_SESSION")}
    for n in ("run", "config", "data", "cache", "files"): os.mkdir(os.path.join(home, n), 0o700)
    if a.home: shutil.copytree(a.home, home, symlinks=True, dirs_exist_ok=True)
    os.makedirs(home + "/config/gtk-3.0", exist_ok=True)
    with open(home + "/config/gtk-3.0/settings.ini", "w") as f: f.write("[Settings]\ngtk-cursor-blink=0\ngtk-enable-animations=0\n")
    env.update(HOME=home, XDG_RUNTIME_DIR=home + "/run", XDG_CONFIG_HOME=home + "/config", XDG_DATA_HOME=home + "/data", XDG_CACHE_HOME=home + "/cache", GVFS_DISABLE_FUSE="1",
               CHEETAH_DRY_RUN="1", CHEETAH_AUDIO_SINK="fakesink", NO_AT_BRIDGE="1", PYTHONDONTWRITEBYTECODE="1", PATH=os.path.join(ROOT, "build", "nobin") + ":" + os.environ["PATH"])
    env.update(e.split("=", 1) for e in a.env)
    procs, said, info = [], open(os.path.join(out, which + ".log"), "w"), {}
    try:
        for n in range(100 + os.getpid() % 400 * 10, 5000):             # never a display somebody sits at
            x = subprocess.Popen(["Xvfb", ":%d" % n, "-screen", "0", a.size + "x24", "-nolisten", "tcp"], stderr=subprocess.DEVNULL)
            end = time.monotonic() + 5
            while x.poll() is None and not (os.path.exists("/tmp/.X11-unix/X%d" % n) and owner(n) == x.pid) and time.monotonic() < end: time.sleep(.02)
            if x.poll() is None and owner(n) == x.pid: procs.append(x); env["DISPLAY"] = ":%d" % n; break       # not the server of another run that was faster
        bus = subprocess.Popen(["dbus-daemon", "--session", "--print-address", "--nofork"], env=env, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True); procs.append(bus)
        env["DBUS_SESSION_BUS_ADDRESS"] = bus.stdout.readline().strip()
        procs.append(subprocess.Popen([os.path.join(ROOT, "build", "cheetah-wm")], env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)); time.sleep(.6)
        run = lambda code, *x: subprocess.run([sys.executable, "-c", code, *x], env=env, capture_output=True, text=True)
        if which == "py": cmd, e = [sys.executable, "-P", "-m", MODULES.get(a.program, "cheetah.apps." + a.program)], dict(env, PYTHONPATH=original(a.original))
        else: cmd, e = [a.binary or os.path.join(ROOT, "build", "cheetah-" + a.program)], dict(env, CHEETAH_DATA=os.path.join(ROOT, "data"))
        t = time.monotonic(); p = subprocess.Popen(cmd + a.args, env=e, cwd=home, stdout=said, stderr=said); procs.append(p)
        look = "import sys, time, gi\ngi.require_version('Wnck', '3.0'); gi.require_version('Gtk', '3.0')\nfrom gi.repository import Gtk, Wnck\nGtk.init([]); s = Wnck.Screen.get_default(); end = time.time() + 8\nwhile time.time() < end:\n    while Gtk.events_pending(): Gtk.main_iteration()\n    s.force_update()\n    if s.get_windows(): break\n    time.sleep(.01)\nelse: sys.exit(1)\n"
        info["window"] = run(look).returncode == 0; info["start"] = time.monotonic() - t
        time.sleep(a.wait)
        info["memory"] = memory(p.pid)
        k = 0
        run(SHOT, os.path.join(out, "%s-%d.png" % (which, k)))
        with open(os.path.join(out, which + "-offers.json"), "w") as f: f.write(run(OFFERS).stdout)
        for s in a.step:
            k += 1
            x = subprocess.run([sys.executable, os.path.join(ROOT, "tests", "xdrive.py")] + s.split(" "), env=env, capture_output=True, text=True)
            if x.returncode: print("%s: step %d: %s" % (which, k, x.stderr.strip()))
            time.sleep(a.wait * .6); run(SHOT, os.path.join(out, "%s-%d.png" % (which, k)))
        with open(os.path.join(out, which + "-offers-end.json"), "w") as f: f.write(run(OFFERS).stdout)
        info["memory at the end"] = memory(p.pid); info["alive"] = p.poll()
    finally:
        said.flush()
        for p in reversed(procs):
            for c in reversed(children(p.pid)):
                try: os.kill(c, signal.SIGTERM)
                except OSError: pass
            try: p.wait(3)
            except subprocess.TimeoutExpired: p.kill(); p.wait()
        said.close()
    with open(os.path.join(out, which + "-info.json"), "w") as f: json.dump(dict(info, home=left), f)


def same_files(a, b):
    skip = ("run", "cache/mesa", "cache/fontconfig", "cache/gstreamer", "config/dconf", "config/pulse", "config/gtk-3.0", "data/gvfs-metadata")
    trees = []
    for d in (a, b): trees.append({os.path.relpath(os.path.join(p, f), d) for p, _, fs in os.walk(d) for f in fs if not os.path.relpath(os.path.join(p, f), d).startswith(skip)})
    out = ["only the original leaves " + n for n in sorted(trees[0] - trees[1])] + ["only the port leaves " + n for n in sorted(trees[1] - trees[0])]
    for n in sorted(trees[0] & trees[1]):
        x, y = os.path.join(a, n), os.path.join(b, n)
        if os.path.islink(x) or filecmp.cmp(x, y, False): continue
        try: s, t = (open(p, encoding="utf-8").read().splitlines() for p in (x, y)); out.append("%s differs:\n    %s" % (n, "\n    ".join(list(difflib.unified_diff(s, t, "original", "port", lineterm="", n=0))[:30])))
        except UnicodeDecodeError: out.append(n + " differs")
    return out


def main():
    p = argparse.ArgumentParser(usage=__doc__)
    p.add_argument("program"); p.add_argument("--step", action="append", default=[]); p.add_argument("--home"); p.add_argument("--out"); p.add_argument("--wait", type=float, default=1.5)
    p.add_argument("--size", default="1100x800"); p.add_argument("--env", action="append", default=[]); p.add_argument("--original", default=BASE); p.add_argument("--only", choices=("py", "cc")); p.add_argument("--binary"); p.add_argument("--side", help=argparse.SUPPRESS)
    argv, rest = sys.argv[1:], []
    if "--" in argv: k = argv.index("--"); argv, rest = argv[:k], argv[k + 1:]
    a = p.parse_args(argv); a.args = rest
    out = os.path.abspath(a.out or os.path.join(ROOT, "build", "compare", a.program)); os.makedirs(out, exist_ok=True); os.makedirs(os.path.join(ROOT, "build", "nobin"), exist_ok=True)
    if a.side: play(a.side, a, out); return 0
    homes, bad, sides = {}, 0, [w for w in ("py", "cc") if a.only in (None, w)]
    if "py" in sides: original(a.original)
    running = [subprocess.Popen(["unshare", "--map-current-user", "--keep-caps", "--mount", sys.executable, os.path.abspath(__file__), "--side", w] + sys.argv[1:]) for w in sides]
    if any([p.wait() for p in running]): sys.exit("compare: a side could not be run")
    for w in sides:
            with open(os.path.join(out, w + "-info.json")) as f: i = json.load(f)
            homes[w] = i["home"]
            if not i["window"]: bad += 1; print("NO WINDOW appeared: what follows says nothing about it")
            print("%s: a window after %.2f s, %.1f MB, %.1f MB at the end%s" % ("original" if w == "py" else "port    ", i["start"], i["memory"], i["memory at the end"], "" if i["alive"] is None else "; it ended with %s" % i["alive"]))
    if len(homes) < 2: return 0
    for k in range(len(a.step) + 1):
        r = subprocess.run([sys.executable, "-c", DIFF] + [os.path.join(out, "%s-%d.png" % (w, k)) for w in ("py", "cc", "diff")], capture_output=True, text=True)
        t = r.stdout.strip() or r.stderr.strip(); bad += t != "same"; print("picture %d: %s%s" % (k, t, "   (%s)" % a.step[k - 1] if k else ""))
    for n in ("offers", "offers-end"):
        x, y = (open(os.path.join(out, "%s-%s.json" % (w, n))).read() for w in ("py", "cc"))
        d = list(difflib.unified_diff(x.splitlines(), y.splitlines(), "original", "port", lineterm="", n=2)); empty = len(x) < 10
        bad += bool(d); print("menus and actions%s: %s" % (" at the end" if "end" in n else "", "\n".join(d[:60]) if d else "none were found" if empty else "same"))
    d = same_files(homes["py"], homes["cc"]); bad += bool(d); print("files: " + ("\n  ".join(d) if d else "same"))
    x, y = (open(os.path.join(out, w + ".log")).read() for w in ("py", "cc"))
    if x.strip() or y.strip(): print("said by the original:\n%s\nsaid by the port:\n%s" % (x.strip()[:1500], y.strip()[:1500]))
    print("In " + out)
    return 1 if bad else 0


if __name__ == "__main__": sys.exit(main())
