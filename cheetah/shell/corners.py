"""Hot corners: push the pointer into a corner of the screen to start the screen saver, show Launchpad and so on."""
from ..config import conf
from ..ui import Gdk, GLib, spawn

ACTIONS = (("", "—"), ("screensaver", "Start Screen Saver"), ("nosaver", "Disable Screen Saver"), ("launchpad", "Launchpad"),
           ("expose", "All Windows"), ("expose-app", "Program’s Windows"), ("desktop", "Desktop"), ("lock", "Lock Screen"), ("display-sleep", "Put Display to Sleep"))
KEYS = ("top_left", "top_right", "bottom_left", "bottom_right")
SAVER = ("org.freedesktop.ScreenSaver", "/org/freedesktop/ScreenSaver", "org.freedesktop.ScreenSaver")


class Corners:
    """Looks at the pointer a few times a second, only while some corner has something to do."""
    def __init__(self, shell):
        self.shell, self.timer, self.inside, self.since, self.cookie = shell, 0, None, 0, None
        conf.watch(self.update)
        self.update()

    def update(self):
        busy = any(conf.get("corners", k) for k in KEYS)
        if busy and not self.timer: self.timer = GLib.timeout_add(150, self.poll)
        elif not busy and self.timer: GLib.source_remove(self.timer); self.timer = 0; self.left()

    def corner(self):
        d = Gdk.Display.get_default()
        _, x, y = d.get_default_seat().get_pointer().get_position()
        m = d.get_monitor_at_point(x, y)
        if not m: return None
        g = m.get_geometry()
        ex = "left" if x <= g.x + 1 else "right" if x >= g.x + g.width - 2 else None
        ey = "top" if y <= g.y + 1 else "bottom" if y >= g.y + g.height - 2 else None
        return "%s_%s" % (ey, ex) if ex and ey else None

    def poll(self):
        c = self.corner()
        if c != self.inside:
            if self.inside: self.left()
            self.inside, self.since = c, GLib.get_monotonic_time()
            self.fired = False
        elif c and not self.fired and GLib.get_monotonic_time() - self.since > 250000:
            self.fired = True
            self.run(conf.get("corners", c))
        return True

    def run(self, what):
        s = self.shell
        if what == "screensaver": self.saver("SetActive", GLib.Variant("(b)", (True,)))
        elif what == "nosaver": self.cookie = self.saver("Inhibit", GLib.Variant("(ss)", ("Cheetah", "Pointer in a corner")))
        elif what == "launchpad": s.launchpad()
        elif what in ("expose", "expose-app"): s.command(what)
        elif what == "desktop": s.screen.toggle_showing_desktop(not s.screen.get_showing_desktop())
        elif what == "lock": s.lock()
        elif what == "display-sleep" and GLib.find_program_in_path("xset"): spawn("xset", "dpms", "force", "off")

    def left(self):
        if self.cookie is not None:
            self.saver("UnInhibit", GLib.Variant("(u)", (self.cookie,))); self.cookie = None

    def saver(self, method, args):
        try:
            r = self.shell.bus.call_sync(SAVER[0], SAVER[1], SAVER[2], method, args, None, 0, 2000, None)
            return r.unpack()[0] if r and len(r.unpack()) else None
        except GLib.Error as e:
            print("hot corner:", e.message); return None
