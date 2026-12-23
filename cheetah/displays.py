"""Monitors, through xrandr. No GTK here: the session, the shell and the Displays pane share it."""
import hashlib
import json
import re
import subprocess

from .config import conf


class Output:
    def __init__(self, name):
        self.name, self.connected, self.primary, self.on, self.x, self.y, self.w, self.h, self.rotation, self.modes, self.mode, self.rate, self.best, self.edid, self.mm = name, False, False, False, 0, 0, 0, 0, "normal", {}, "", 0.0, "", "", 0

    @property
    def title(self):
        """The name inside the monitor's own description."""
        try: b = bytes.fromhex(self.edid)
        except ValueError: b = b""
        i = b.find(b"\0\0\0\xfc\0")
        if i >= 0: return b[i + 5:i + 18].split(b"\n")[0].decode("ascii", "replace").strip() or self.name
        return "Built-in Display" if self.name.startswith(("eDP", "LVDS", "DSI")) else self.name

    def turned(self): return self.rotation in ("left", "right")

    def size(self):
        try: w, h = (int(v) for v in re.match(r"(\d+)x(\d+)", self.mode).groups())
        except AttributeError: return 0, 0
        return (h, w) if self.turned() else (w, h)


def parse(text):
    outs, cur, prop = [], None, None
    for l in text.splitlines():
        m = re.match(r"(\S+) (connected|disconnected|unknown connection)( primary)?(?: (\d+)x(\d+)\+(-?\d+)\+(-?\d+))?(?: (left|right|inverted|normal))?(?: [xXyY] (?:and [yY] )?axis)*(.*)", l)
        if m:
            cur = Output(m.group(1)); outs.append(cur); prop = None
            cur.connected, cur.primary = m.group(2) != "disconnected", bool(m.group(3))
            if m.group(4): cur.on = True; cur.w, cur.h, cur.x, cur.y = (int(v) for v in m.groups()[3:7]); cur.rotation = m.group(8) or "normal"
            mm = re.search(r"(\d+)mm x (\d+)mm", l); cur.mm = int(mm.group(1)) if mm else 0
            continue
        if cur is None: continue
        if re.match(r"\t\S", l): prop = l.strip().split(":")[0]; continue
        if prop == "EDID" and re.match(r"\s+[0-9a-f]{32}\s*$", l): cur.edid += l.strip(); continue
        m = re.match(r"   (\d+x\d+\S*)\s+(.*)", l)
        if m:
            prop = None
            for r in re.finditer(r"(\d+(?:\.\d+)?)(\*?)(?: ?)(\+?)", m.group(2)):
                rate = float(r.group(1)); rates = cur.modes.setdefault(m.group(1), [])
                if rate not in rates: rates.append(rate)
                if r.group(2): cur.mode, cur.rate = m.group(1), rate
                if r.group(3): cur.best = cur.best or m.group(1)
    for o in outs:
        if not o.best and o.modes: o.best = next(iter(o.modes))
    return outs


def read():
    try: return parse(subprocess.run(["xrandr", "--props"], capture_output=True, text=True, timeout=10).stdout)
    except (OSError, subprocess.TimeoutExpired): return []


def signature(outs):
    """Remembers an arrangement by the monitors that are plugged in, whatever the socket names."""
    return "set-" + hashlib.sha1("|".join(sorted(o.name + ":" + (o.edid[16:36] if o.edid else "")for o in outs if o.connected)).encode()).hexdigest()[:12]


def plan(outs):
    """The xrandr command for these outputs."""
    a = ["xrandr"]
    for o in outs:
        if not o.on or not o.connected or not o.mode:
            if o.on or o.connected or o.w: a += ["--output", o.name, "--off"]
            continue
        a += ["--output", o.name, "--mode", o.mode] + (["--rate", "%.2f" % o.rate] if o.rate else []) + ["--pos", "%dx%d" % (o.x, o.y), "--rotate", o.rotation] + (["--primary"] if o.primary else [])
    return a


def tidy(outs):
    """Move the picture's corner to 0,0 and make sure there is one main display."""
    on = [o for o in outs if o.on]
    if not on: return
    x, y = min(o.x for o in on), min(o.y for o in on)
    for o in on: o.x -= x; o.y -= y
    if not any(o.primary for o in on): on[0].primary = True


def save(outs): conf.set("displays", signature(outs), json.dumps([dict(name=o.name, on=o.on, x=o.x, y=o.y, mode=o.mode, rate=o.rate, rotation=o.rotation, primary=o.primary) for o in outs if o.connected]))


def saved(outs):
    """The arrangement kept for these monitors, if every mode still exists."""
    try: rows = json.loads(conf.get("displays", signature(outs), "") or "[]")
    except ValueError: return None
    by = {o.name: o for o in outs if o.connected}
    if not rows or any(r["name"] not in by or (r["on"] and r["mode"] not in by[r["name"]].modes) for r in rows) or not any(r["on"] for r in rows): return None
    for o in outs: o.on = False
    for r in rows:
        for k, v in r.items(): setattr(by[r["name"]], k, v)
    return outs


def arrange(outs):
    """Something sensible when a monitor was plugged in or pulled out. Returns None when nothing has to change."""
    if any(o.on and not o.connected for o in outs) or any(o.connected and not o.on and o.modes for o in outs) or not any(o.on for o in outs):
        for o in outs:
            if not o.connected: o.on = False
        x = max([o.x + o.size()[0] for o in outs if o.on] or [0])
        for o in outs:
            if o.connected and not o.on and o.modes: o.on, o.mode, o.rate, o.rotation, o.x, o.y = True, o.best, max(o.modes[o.best]), "normal", x, 0; x += o.size()[0]
        tidy(outs)
        return outs
    return None


def restore(hotplug=False):
    """At login and whenever a monitor comes or goes. True when something changed."""
    outs = read(); before = plan(outs)
    if not outs: return False
    new = saved(outs) or (arrange(read()) if hotplug else None)
    if not new: return False
    after = plan(new)
    if after == before: return False
    subprocess.run(after, timeout=20)
    return True


if __name__ == "__main__":
    for o in read(): print(o.name, "connected" if o.connected else "-", o.title, o.mode, o.rate, o.rotation, (o.x, o.y))
