"""Process Viewer: what is running and how much of the computer it uses."""
import os
import pwd
import re
import signal
from collections import deque

import cairo

from .. import appdb
from ..config import conf
from ..ui import HELP, WINDOW, App, Gdk, Gio, GLib, Gtk, Pango, Window, accent_rgb, alert, button, hbox, human_size, label, popup, run, run_async, scrolled, vbox

TICK, PAGE, CPUS = os.sysconf("SC_CLK_TCK"), os.sysconf("SC_PAGE_SIZE"), os.cpu_count() or 1
STATES = {"R": "Running", "S": "Sleeping", "D": "Waiting for disk", "T": "Stopped", "t": "Traced", "Z": "Ended", "I": "Idle"}
KERNEL = 2


def total_time():
    with open("/proc/stat") as f: v = [int(x) for x in f.readline().split()[1:9]]
    return sum(v), v[3] + v[4]


def mem():
    with open("/proc/meminfo") as f: d = {k: int(v.split()[0]) * 1024 for k, v in (l.split(":", 1) for l in f)}
    return d["MemTotal"], d["MemTotal"] - d.get("MemAvailable", d["MemFree"]), d.get("SwapTotal", 0), d.get("SwapTotal", 0) - d.get("SwapFree", 0)


class Proc:
    names = {}
    __slots__ = ("pid", "uid", "user", "name", "state", "ticks", "cpu", "rss", "ppid", "start", "cmd", "nice", "threads", "comm", "seen")

    def __init__(self, pid, was=None):
        """was: the same process a moment ago. What seldom changes is taken from there, for there are hundreds of them."""
        base = "/proc/%d/" % pid
        with open(base + "stat") as f: s = f.read()
        a, b = s.index("("), s.rindex(")")
        r = s[b + 2:].split()
        self.pid, self.name, self.state, self.ppid = pid, s[a + 1:b], r[0], int(r[1]); self.comm = self.name
        self.ticks, self.nice, self.threads, self.start, self.rss, self.cpu = int(r[11]) + int(r[12]), int(r[16]), int(r[17]), int(r[19]), max(0, int(r[21])) * PAGE, 0.0
        if was and was.start == self.start and was.comm == self.comm and was.seen % 8: self.uid, self.user, self.cmd, self.name, self.seen = was.uid, was.user, was.cmd, was.name, was.seen + 1; return
        self.seen = was.seen + 1 if was and was.start == self.start else 0
        self.uid = os.stat(base).st_uid
        if self.uid not in Proc.names:
            try: Proc.names[self.uid] = pwd.getpwuid(self.uid).pw_name
            except KeyError: Proc.names[self.uid] = str(self.uid)
        self.user = Proc.names[self.uid]
        try:
            with open(base + "cmdline", "rb") as f: self.cmd = f.read().rstrip(b"\0").replace(b"\0", b" ").decode(errors="replace")
        except OSError: self.cmd = ""
        if self.name in ("python3", "sh", "bash", "perl") or len(self.name) >= 15:       # the kernel cuts names at 15 letters
            m = re.search(r"-m cheetah\.(?:apps\.)?([\w.]+)", self.cmd)
            first = os.path.basename(self.cmd.split(" ")[0]) if self.cmd else ""
            if m: self.name = "cheetah-" + m.group(1).replace(".main", "").replace(".", "-")
            elif first.startswith(self.name[:15]): self.name = first


class Graph(Gtk.DrawingArea):
    """An LCD strip of the last two minutes."""

    def __init__(self, title):
        super().__init__(hexpand=True)
        self.title, self.v, self.text = title, deque(maxlen=120), ""
        self.set_size_request(120, 46); self.connect("draw", self.draw)

    def add(self, v, text): self.v.append(v); self.text = text; self.queue_draw()

    def draw(self, w, cr):
        W, H = w.get_allocated_width(), w.get_allocated_height()
        g = cairo.LinearGradient(0, 0, 0, H); g.add_color_stop_rgb(0, .10, .13, .19); g.add_color_stop_rgb(1, .20, .25, .34)
        cr.set_source(g); cr.rectangle(0, 0, W, H); cr.fill()
        cr.set_source_rgba(1, 1, 1, .10); cr.set_line_width(1)
        for y in (.25, .5, .75): cr.move_to(0, int(H * y) + .5); cr.line_to(W, int(H * y) + .5)
        cr.stroke()
        if self.v:
            st = W / (self.v.maxlen - 1); x0 = W - st * (len(self.v) - 1)
            cr.move_to(x0, H)
            for n, v in enumerate(self.v): cr.line_to(x0 + n * st, H - 1 - v * (H - 4))
            cr.line_to(W, H); cr.close_path()
            c = accent_rgb(); g = cairo.LinearGradient(0, 0, 0, H); g.add_color_stop_rgba(0, *(min(1, k + .45) for k in c), .95); g.add_color_stop_rgba(1, *c, .75); cr.set_source(g); cr.fill()
        cr.select_font_face("DejaVu Sans", 0, 1); cr.set_font_size(9.5); cr.set_source_rgba(1, 1, 1, .92); cr.move_to(6, 13); cr.show_text(self.title)
        cr.select_font_face("DejaVu Sans", 0, 0); e = cr.text_extents(self.text); cr.move_to(W - e.x_advance - 6, 13); cr.show_text(self.text)
        cr.set_source_rgba(0, 0, 0, .6); cr.rectangle(.5, .5, W - 1, H - 1); cr.stroke()


# the columns of the store
PID, NAME, USER, STATE, CPU, CPU_T, RSS, RSS_T, ICON, SHOW, CMD = range(11)


class Viewer(Window):
    states = {"rate": str(conf.get("processes", "rate", 2)), "show": conf.get("processes", "show", "mine")}

    def __init__(self, app):
        super().__init__(app, "Process Listing", 640, 480)
        self.procs, self.last, self.rows, self.told, self.timer, self.asleep = {}, total_time(), {}, {}, 0, False
        self.which = conf.get("processes", "show", "mine")
        self.pick = Gtk.ComboBoxText()
        for k, t in (("mine", "My Processes"), ("apps", "Applications"), ("active", "Active Processes"), ("admin", "Administrator Processes"), ("all", "All Processes")): self.pick.append(k, t)
        self.pick.set_active_id(self.which); self.pick.connect("changed", lambda c: self.set_show(c.get_active_id()))
        self.find = Gtk.SearchEntry(placeholder_text="Find", width_chars=16); self.find.connect("changed", lambda *a: self.filter())
        self.box.pack_start(hbox(label("Show:"), self.pick, None, self.find, margin=10), False, False, 0)
        self.store = Gtk.ListStore(int, str, str, str, float, str, float, str, Gio.Icon, bool, str)
        flt = self.store.filter_new(); flt.set_visible_column(SHOW); self.model = Gtk.TreeModelSort(model=flt)
        self.tree = t = Gtk.TreeView(model=self.model, enable_search=False, tooltip_column=-1)
        t.get_selection().set_mode(Gtk.SelectionMode.MULTIPLE); t.get_selection().connect("changed", lambda *a: self.selected())
        for title, col, sort, w, right in (("Name", NAME, NAME, 170, 0), ("User", USER, USER, 80, 0), ("Status", STATE, STATE, 90, 0), ("% CPU", CPU_T, CPU, 62, 1), ("Memory", RSS_T, RSS, 74, 1), ("Process ID", None, PID, 98, 1)):
            c = Gtk.TreeViewColumn(title)
            if col == NAME: p = Gtk.CellRendererPixbuf(xpad=3); c.pack_start(p, False); c.add_attribute(p, "gicon", ICON); c.set_expand(True)
            r = Gtk.CellRendererText(xalign=right, ellipsize=Pango.EllipsizeMode.END); c.pack_start(r, True); c.add_attribute(r, "text", PID if col is None else col)
            c.set_sizing(Gtk.TreeViewColumnSizing.FIXED); c.set_fixed_width(w); c.set_resizable(True); c.set_sort_column_id(sort); c.set_alignment(right); t.append_column(c)
        self.model.set_sort_column_id(CPU, Gtk.SortType.DESCENDING)
        t.connect("row-activated", lambda *a: self.act_inspect()); t.connect("button-press-event", self.press); t.connect("key-press-event", lambda w, e: e.keyval == Gdk.KEY_Delete and (self.act_quit_process() or True))
        self.box.pack_start(scrolled(t), True, True, 0)
        self.count = label("", "aqua-small")
        self.end = button("Quit Process…", self.act_quit_process)
        self.cpu, self.ram = Graph("Processor"), Graph("Memory")
        self.box.pack_start(vbox(hbox((self.cpu,), (self.ram,), spacing=8), hbox(self.count, None, self.end), spacing=8, margin=10), False, False, 0)
        self.connect("destroy", lambda *a: self.timer and GLib.source_remove(self.timer)); self.connect("window-state-event", self.stated)
        self.show_all(); self.refresh(); self.act_rate(str(conf.get("processes", "rate", 2))); self.selected(); t.grab_focus()
        GLib.timeout_add(500, lambda: self.get_realized() and self.refresh() and False)

    # --- sampling
    def stated(self, w, e):
        """Nobody looks at a minimized window, so it does not count either."""
        was, self.asleep = self.asleep, bool(e.new_window_state & Gdk.WindowState.ICONIFIED)
        if was and not self.asleep: self.refresh()
        return False

    def refresh(self):
        if self.asleep: return True
        now, idle = total_time()
        span = max(1, now - self.last[0])
        busy = 1 - (idle - self.last[1]) / span if now > self.last[0] else 0
        self.last = now, idle
        old, self.procs = self.procs, {}
        for n in os.listdir("/proc"):
            if not n.isdigit(): continue
            q = old.get(int(n))
            try: p = Proc(int(n), q)
            except (OSError, ValueError, IndexError): continue
            if q and q.start == p.start: p.cpu = max(0, (p.ticks - q.ticks) * CPUS * 100 / span)
            self.procs[p.pid] = p
        windows = self.window_pids()
        gone = set(self.rows) - set(self.procs)
        for pid in gone: self.store.remove(self.rows.pop(pid)); del self.told[pid]
        for pid, p in self.procs.items():
            show = self.wanted(p, windows)
            it, new = self.rows.get(pid), (p.name, p.state, round(p.cpu, 1), p.rss >> 16, show)
            if it and self.told[pid] == new: continue
            self.told[pid] = new; cpu, rss = "%.1f" % p.cpu, human_size(p.rss) if p.rss else "--"
            if it is None: self.rows[pid] = self.store.append([pid, p.name, p.user, STATES.get(p.state, p.state), p.cpu, cpu, float(p.rss), rss, self.icon_for(p), show, p.cmd or p.name])
            else: self.store.set(it, [NAME, STATE, CPU, CPU_T, RSS, RSS_T, SHOW], [p.name, STATES.get(p.state, p.state), p.cpu, cpu, float(p.rss), rss, show])
        tot, used, st, su = mem()
        self.cpu.add(min(1, max(0, busy)), "%d%%" % round(busy * 100)); self.ram.add(used / tot, "%s of %s" % (human_size(used), human_size(tot)))
        n = len(self.model)
        self.count.set_text("%d of %d processes%s" % (n, len(self.procs), ", swap %s of %s" % (human_size(su), human_size(st)) if st else ""))
        return True

    def window_pids(self):
        if self.which != "apps": return ()
        from .. import x11
        out = set()
        for w in x11.get(x11.root, "_NET_CLIENT_LIST") or []:
            out.update(x11.get(w, "_NET_WM_PID") or [])
        return out

    def icon_for(self, p):
        a = appdb.db().match(p.name) or appdb.db().match(os.path.basename(p.cmd.split(" ")[0]) if p.cmd else "")
        return a.get_icon() if a and a.get_icon() else Gio.ThemedIcon.new("application-x-executable")

    def wanted(self, p, windows):
        w, me = self.which, os.getuid()
        ok = {"all": True, "mine": p.uid == me, "admin": p.uid == 0, "active": p.cpu > 0.05, "apps": p.pid in windows}[w]
        t = self.find.get_text().casefold().strip()
        return ok and (not t or t in p.name.casefold() or t in p.cmd.casefold() or t == str(p.pid))

    def filter(self):
        ws = self.window_pids()
        for pid, it in self.rows.items():
            show = self.wanted(self.procs[pid], ws)
            if show != self.told[pid][-1]: self.told[pid] = self.told[pid][:-1] + (show,); self.store.set_value(it, SHOW, show)

    def set_show(self, k):
        self.which = k; conf.set("processes", "show", k); self.lookup_action("show").set_state(GLib.Variant("s", k))
        if self.pick.get_active_id() != k: self.pick.set_active_id(k)
        self.filter()

    def act_show(self, k): self.set_show(k)

    def act_rate(self, v):
        if self.timer: GLib.source_remove(self.timer); self.timer = 0
        conf.set("processes", "rate", int(v)) if int(v) != conf.get("processes", "rate", 2) else None
        if int(v): self.timer = GLib.timeout_add_seconds(int(v), self.refresh)

    def act_refresh(self): self.refresh()
    def act_find(self): self.find.grab_focus()

    # --- acting on processes
    def chosen(self):
        m, paths = self.tree.get_selection().get_selected_rows()
        return [self.procs[m[p][PID]] for p in paths if m[p][PID] in self.procs]

    def selected(self):
        on = bool(self.chosen()); self.end.set_sensitive(on)
        for n in ("quit-process", "inspect", "pause", "resume"): self.enable(n, on)

    def act_quit_process(self):
        ps = self.chosen()
        if not ps: return
        what = "“%s”" % ps[0].name if len(ps) == 1 else "these %d processes" % len(ps)
        warn = " This one belongs to the system, and ending it can stop the computer from working." if any(p.uid < 1000 for p in ps) else ""

        def go(b):
            if b == "Quit": self.send(ps, signal.SIGTERM)
            elif b == "Force Quit": self.send(ps, signal.SIGKILL)
        alert(self, "Do you really want to quit %s?" % what, "You will lose any changes you have not saved." + warn, ("Force Quit", "Cancel", "Quit"), go, icon="cheetah-force-quit", default="Quit")

    def send(self, ps, sig):
        foreign = []
        for p in ps:
            try:
                now = Proc(p.pid)
                if now.start != p.start: continue                    # the number now belongs to something else
                os.kill(p.pid, sig)
            except PermissionError: foreign.append(p)
            except (ProcessLookupError, FileNotFoundError): pass
            except (OSError, ValueError): pass
        if foreign:
            run_async(["pkexec", "kill", "-%d" % sig] + [str(p.pid) for p in foreign], lambda st, o, e: st not in (0, 126, 127) and alert(self, "The process could not be ended.", e))
        GLib.timeout_add(400, lambda: self.get_realized() and self.refresh() and False)

    def act_pause(self): self.send(self.chosen(), signal.SIGSTOP)
    def act_resume(self): self.send(self.chosen(), signal.SIGCONT)

    def act_inspect(self):
        for p in self.chosen()[:1]:
            g = Gtk.Grid(column_spacing=8, row_spacing=5)
            parent = self.procs.get(p.ppid)
            for n, (k, v) in enumerate((("Command", p.cmd or p.name), ("Process ID", str(p.pid)), ("Started by", "%s (%d)" % (parent.name, p.ppid) if parent else str(p.ppid)), ("User", p.user), ("Status", STATES.get(p.state, p.state)), ("Memory", human_size(p.rss)), ("Threads", str(p.threads)), ("Priority", "%d" % p.nice),
                                          ("CPU time", "%d:%02d" % divmod(p.ticks // TICK, 60)))):
                g.attach(label(k + ":", "aqua-small", x=1, yalign=0), 0, n, 1, 1); l = label(v[:600], "aqua-small", wrap=True, max_width_chars=48, select=True); l.set_line_wrap_mode(Pango.WrapMode.WORD_CHAR); l.set_can_focus(False); g.attach(l, 1, n, 1, 1)
            alert(self, p.name, "", ("OK",), icon="cheetah-process-viewer", extra=g)

    def press(self, w, e):
        if e.button != 3: return False
        r = w.get_path_at_pos(int(e.x), int(e.y))
        if r and not w.get_selection().path_is_selected(r[0]): w.set_cursor(r[0], None, False)
        if not r: return True
        popup(self, [("Show Details", "win.inspect"), None, ("Pause", "win.pause"), ("Resume", "win.resume"), None, ("Quit Process…", "win.quit-process")], e)
        return True


class ProcessViewer(App):
    ident, name, icon, blurb = "org.cheetah.ProcessViewer", "Process Viewer", "cheetah-process-viewer", "Shows what is running."
    help_topic = "apps"

    def menus(self):
        return [("File", [("Close", "win.close", "<Primary>w")]), ("Edit", [("Find", "win.find", "<Primary>f"), ("Select All", "win.select-all", "<Primary>a")]),
                ("Processes", [("Show Details", "win.inspect", "<Primary>i"), None, ("Pause", "win.pause"), ("Resume", "win.resume"), None, ("Quit Process…", "win.quit-process", "<Primary><Shift>q"), None, ("Refresh Now", "win.refresh", "<Primary>r"),
                               ("Refresh Every", [("Second", "win.rate::1"), ("2 Seconds", "win.rate::2"), ("5 Seconds", "win.rate::5"), None, ("Never", "win.rate::0")])]), WINDOW, HELP]

    def do_activate(self): (self.get_windows() or [Viewer(self)])[0].present()


def main(): run(ProcessViewer())


if __name__ == "__main__": main()
