"""About This Computer."""
import os
import platform
import re
import socket
import subprocess
import time

from .. import VERSION
from ..ui import App, Gdk, GLib, Gtk, button, hbox, human_size, label, run, scrolled, spawn, themed_icon, vbox


def read(p, default=""):
    try:
        with open(p, errors="replace") as f: return f.read()
    except OSError: return default


def out(*argv):
    try: return subprocess.run(argv, capture_output=True, text=True, timeout=5, errors="replace").stdout
    except (OSError, subprocess.TimeoutExpired): return ""


def system_name():
    d = dict(re.findall(r'^(\w+)="?([^"\n]*)"?$', read("/etc/os-release"), re.M))
    v = read("/etc/debian_version").strip()
    name = d.get("PRETTY_NAME", "Linux")
    if d.get("ID") == "debian" and v: name = "Debian GNU/Linux " + v
    return name


def memory():
    m = re.search(r"MemTotal:\s+(\d+)", read("/proc/meminfo"))
    if not m: return "unknown"
    gb = int(m.group(1)) / 1048576
    return "%d GB" % round(gb) if gb > 1.5 else "%d MB" % round(gb * 1024)


def processor():
    t = read("/proc/cpuinfo")
    m = re.search(r"model name\s*:\s*(.+)", t) or re.search(r"(?:Model|Hardware)\s*:\s*(.+)", t)
    name = re.sub(r"\((R|TM|tm)\)|CPU|Processor|\s+@.*|\d+-Core", "", m.group(1)).strip() if m else platform.machine()
    return "%s%s" % (re.sub(r"\s+", " ", name), ", %d threads" % os.cpu_count() if (os.cpu_count() or 1) > 1 else "")


def details():
    dmi = lambda n: read("/sys/class/dmi/id/" + n).strip()
    model = " ".join(x for x in (dmi("sys_vendor"), dmi("product_name")) if x and "filled" not in x.lower() and "system " not in x.lower())
    gpu = [re.sub(r"^.*?: ", "", re.sub(r"\s*\(rev .*\)$", "", l)) for l in out("lspci").splitlines() if re.search(r"VGA|3D|Display controller", l)]
    st = os.statvfs("/")
    up = int(float(read("/proc/uptime", "0").split()[0]))
    screens = []
    d = Gdk.Display.get_default()
    for n in range(d.get_n_monitors()):
        m = d.get_monitor(n); g = m.get_geometry(); s = m.get_scale_factor(); screens.append("%s %d × %d" % (m.get_model() or "Display", g.width * s, g.height * s))
    rows = [("Model", model), ("Name", socket.gethostname()), ("Processor", processor()), ("Memory", memory()), ("Graphics", "\n".join(gpu)), ("Displays", "\n".join(screens)),
            ("System disk", "%s, %s available" % (human_size(st.f_blocks * st.f_frsize), human_size(st.f_bavail * st.f_frsize))), ("System", system_name()), ("Kernel", platform.system() + " " + platform.release()), ("Architecture", platform.machine()),
            ("Desktop", "Cheetah " + VERSION), ("Running for", "%s%d:%02d hours" % ("%d days, " % (up // 86400) if up >= 86400 else "", up % 86400 // 3600, up % 3600 // 60))]
    return [(k, v) for k, v in rows if v]


class About(App):
    ident, name, icon, blurb = "org.cheetah.About", "About This Computer", "cheetah", "What this computer is."

    def menus(self): return [("File", [("Close", "app.quit", "<Primary>w")])]

    def do_activate(self):
        if self.get_windows(): self.get_windows()[0].present(); return
        w = Gtk.ApplicationWindow(application=self, title="About This Computer", resizable=False)
        w.set_position(Gtk.WindowPosition.CENTER)
        self.more = scrolled(self.table(), Gtk.PolicyType.NEVER, frame=True); self.more.set_size_request(400, 250); self.more.set_no_show_all(True)
        self.btn = button("More Info…", self.toggle, default=True)
        v = vbox(themed_icon("cheetah", 112), label("Cheetah", x=.5, markup=False), label("Version " + VERSION, "aqua-small", x=.5), label(system_name(), "aqua-small", x=.5), label("", x=.5),
                 label("Memory:  " + memory(), "aqua-small", x=.5), label("Processor:  " + processor(), "aqua-small", x=.5, wrap=True, max_width_chars=44, justify=Gtk.Justification.CENTER), self.more,
                 hbox(None, button("Copy", self.copy), button("Software…", lambda: self.software()), self.btn, None), spacing=5, margin=22)
        v.get_children()[1].set_markup("<span size='24pt' weight='bold'>Cheetah</span>")
        v.get_children()[-1].set_margin_top(12)
        v.set_size_request(320, -1)
        w.add(v)
        w.connect("key-press-event", lambda x, e: e.keyval == Gdk.KEY_Escape and (x.destroy() or True))
        w.show_all(); w.present()

    def table(self):
        g = Gtk.Grid(column_spacing=10, row_spacing=5, border_width=10)
        for n, (k, val) in enumerate(details()):
            g.attach(label(k + ":", "aqua-small", x=1, yalign=0), 0, n, 1, 1); l = label(val, "aqua-small", wrap=True, max_width_chars=44, select=True); l.set_can_focus(False); g.attach(l, 1, n, 1, 1)
        g.show_all()
        return g

    def toggle(self):
        on = not self.more.get_visible(); self.more.set_visible(on); self.btn.set_label("Less Info" if on else "More Info…"); self.get_windows()[0].resize(1, 1)

    def copy(self): Gtk.Clipboard.get(Gdk.SELECTION_CLIPBOARD).set_text("\n".join("%s: %s" % (k, v.replace("\n", "; ")) for k, v in details()), -1)

    def software(self): spawn("cheetah-preferences", "software")


def main(): run(About())


if __name__ == "__main__": main()
