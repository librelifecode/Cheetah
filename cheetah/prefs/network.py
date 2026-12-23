"""Network: what is connected, joining Wi-Fi, and addresses set by hand."""
import ipaddress
import re
import socket

from .. import netman
from .kit import Gdk, Gio, GLib, Gtk, Pane, Pango, alert, button, hbox, label, output, run_async, scrolled, spawn, system, vbox

KIND = {"wifi": "Wi-Fi", "ethernet": "Ethernet", "gsm": "Mobile", "wireguard": "WireGuard VPN", "tun": "VPN", "bridge": "Bridge", "bluetooth": "Bluetooth"}


class Network(Pane):
    ident, title, icon = "network", "Network", "pref-network"

    def build(self):
        self.devs, self.cur, self.uuid, self.timer = [], None, "", 0
        if not netman.have:
            self.pack_start(label("These settings need the package network-manager. Until then your addresses are:", wrap=True), False, False, 0)
            self.pack_start(label("\n".join(l.strip() for l in output("ip", "-brief", "address").splitlines()) or "none", "aqua-small", select=True), False, False, 0); return
        self.pick = Gtk.ComboBoxText(); self.pick.connect("changed", self.chosen)
        self.pack_start(hbox(None, label("Configure:"), self.pick, None), False, False, 0)
        self.tabs = Gtk.Stack(vhomogeneous=False); self.sw = Gtk.StackSwitcher(stack=self.tabs, halign=Gtk.Align.CENTER)
        self.pack_start(self.sw, False, False, 0); self.pack_start(self.tabs, True, True, 0)
        self.tabs.add_titled(self.status_tab(), "status", "Status"); self.tabs.add_titled(self.wifi_tab(), "wifi", "Wi-Fi"); self.tabs.add_titled(self.ip_tab(), "ip", "TCP/IP"); self.tabs.add_titled(self.vpn_tab(), "vpn", "VPN")
        self.pack_start(hbox(label("Computer name:"), label(socket.gethostname(), "aqua-strong"), button("Change…", self.rename), None, *([button("Edit Connections…", lambda: spawn("nm-connection-editor"))] if GLib.find_program_in_path("nm-connection-editor") else [])), False, False, 0)
        self.load(); self.timer = GLib.timeout_add_seconds(6, lambda: self.load() or True)

    def closed(self):
        if getattr(self, "timer", 0): GLib.source_remove(self.timer)

    def alive(self): return self.get_window() is not None or self.get_parent() is not None

    def load(self):
        def got(rows):
            if not self.alive(): return
            new = [r for r in rows if r[2] != "unmanaged"]
            if new == self.devs: self.details(); return
            keep = self.pick.get_active_id(); self.devs = new; self.pick.remove_all()
            for d in new: self.pick.append(d[0], "%s (%s)" % (KIND.get(d[1], d[1]), d[0]))
            if not self.pick.set_active_id(keep or next((d[0] for d in new if d[2].startswith("connected") and d[1] in ("wifi", "ethernet")), "")): self.pick.set_active(0)
        netman.devices(got)

    def chosen(self, c):
        self.cur = next((d for d in self.devs if d[0] == c.get_active_id()), None)
        if not self.cur: return
        self.tabs.get_child_by_name("wifi").set_visible(self.cur[1] == "wifi")
        self.tabs.set_visible_child_name("status"); self.dirty = False; self.details(); self.load_ip()
        if self.cur[1] == "wifi": self.scan(False)

    # --- status
    def status_tab(self):
        self.info = label("", wrap=True, max_width_chars=64, select=True); self.info.set_can_focus(False); self.lamp = Gtk.DrawingArea(); self.lamp.set_size_request(16, 16); self.lamp.set_valign(Gtk.Align.START); self.lamp.set_margin_top(2); self.lamp.connect("draw", self.draw_lamp)
        self.toggle = button("Disconnect", self.flip)
        v = vbox(hbox(self.lamp, (self.info,), spacing=10), hbox(None, self.toggle), spacing=10, margin=8); v.set_size_request(500, 190)
        return v

    def draw_lamp(self, w, cr):
        st = self.cur[2] if self.cur else ""
        cr.arc(8, 8, 5.5, 0, 7); cr.set_source_rgb(*((.25, .75, .25) if st.startswith("connected") else (.95, .75, .15) if st.startswith("connecting") else (.85, .25, .2))); cr.fill_preserve(); cr.set_source_rgba(0, 0, 0, .45); cr.set_line_width(1); cr.stroke()

    def details(self):
        if not self.cur: self.info.set_text("There is no network device."); return
        self.cur = next((d for d in self.devs if d[0] == self.cur[0]), self.cur); dev, kind, st, con = self.cur[:4]
        self.lamp.queue_draw(); on = st.startswith("connected")
        self.toggle.set_label("Disconnect" if on else "Connect"); self.toggle.set_sensitive(kind in ("wifi", "ethernet") and st != "unavailable")

        def got(s, out, err):
            if not self.alive() or not self.cur or self.cur[0] != dev: return
            f = {}
            for k, v in (netman.split_terse(l)[:1] + [":".join(netman.split_terse(l)[1:])] for l in out.splitlines() if ":" in l): f.setdefault(re.sub(r"\[\d+\]", "", k), []).append(v)
            rows = [("", "%s is %s." % (KIND.get(kind, kind), {"unavailable": "off, or no cable is plugged in", "disconnected": "not connected"}.get(st, st)))]
            if on: rows += [("Connection", con), ("Address", ", ".join(f.get("IP4.ADDRESS", []))), ("Router", ", ".join(f.get("IP4.GATEWAY", []))), ("Name servers", ", ".join(f.get("IP4.DNS", []) + f.get("IP6.DNS", []))), ("IPv6 address", "\n".join(a for a in f.get("IP6.ADDRESS", []) if not a.startswith("fe80")))]
            rows += [("Hardware address", ", ".join(f.get("GENERAL.HWADDR", [])))]
            self.info.set_text("\n".join((k + ":  " if k else "") + v for k, v in rows if v and v != "--"))
        run_async(["nmcli", "-t", "-f", "GENERAL,IP4,IP6", "dev", "show", dev], got)

    def flip(self):
        if self.cur: netman.change(["--wait", "20", "dev", "disconnect" if self.cur[2].startswith("connected") else "connect", self.cur[0]], self.after)

    def after(self, st, out, err):
        if st: alert(self.win, "That did not work.", (err or out).strip()[:300])
        self.load()

    # --- Wi-Fi
    def wifi_tab(self):
        self.radio = Gtk.CheckButton(label="Wi-Fi is on"); self.own = False
        self.radio.connect("toggled", lambda b: not self.own and netman.change(["radio", "wifi", "on" if b.get_active() else "off"], lambda *a: GLib.timeout_add(1500, lambda: self.scan(True) or False)))
        self.nets = Gtk.ListStore(str, str, str, str)                         # in use, name, bars, security
        t = self.wtree = Gtk.TreeView(model=self.nets, headers_visible=False)
        for c, w in ((0, 26), (1, 260), (2, 60), (3, 100)): r = Gtk.CellRendererText(ellipsize=Pango.EllipsizeMode.END); col = Gtk.TreeViewColumn("", r, text=c); col.set_sizing(Gtk.TreeViewColumnSizing.FIXED); col.set_fixed_width(w); col.set_expand(c == 1); t.append_column(col)
        t.connect("row-activated", lambda *a: self.join())
        s = scrolled(t, Gtk.PolicyType.NEVER, frame=True); s.set_size_request(480, 160)
        return vbox(self.radio, (s,), hbox(button("Rescan", lambda: self.scan(True)), button("Forget", self.forget), None, button("Join", self.join)), spacing=8, margin=8)

    def scan(self, fresh):
        def radio(on): self.own = True; self.radio.set_active(on); self.own = False

        def got(rows):
            if not self.alive(): return
            self.nets.clear(); [self.nets.append(["✓" if u else "", n, netman.bars(s), "" if sec in ("", "--") else sec]) for n, u, s, sec in rows]
        netman.radio(radio); netman.networks(got, fresh)

    def ssid(self): m, it = self.wtree.get_selection().get_selected(); return (m[it][1], m[it][3]) if it else None

    def join(self):
        n = self.ssid()
        if n: netman.join(self.win, n[0], n[1], lambda p: (alert(self.win, "“%s” could not be joined." % n[0], p) if p else None, self.load(), self.scan(False)))

    def forget(self):
        n = self.ssid()
        if n: alert(self.win, "Do you want to forget the network “%s”?" % n[0], "You will need its password to join again.", ("Cancel", "Forget"), lambda b: b == "Forget" and netman.change(["connection", "delete", "id", n[0]], self.after))

    # --- addresses
    def ip_tab(self):
        self.dirty = False
        self.method = Gtk.ComboBoxText(); self.method.append("auto", "Using DHCP"); self.method.append("manual", "Manually"); self.method.append("disabled", "Off")
        self.f = {k: Gtk.Entry(width_chars=26) for k in ("addresses", "gateway", "dns")}
        g = Gtk.Grid(column_spacing=10, row_spacing=8, halign=Gtk.Align.CENTER)
        g.attach(label("Configure IPv4:", x=1), 0, 0, 1, 1); g.attach(self.method, 1, 0, 1, 1)
        for n, (k, t) in enumerate((("addresses", "Address:"), ("gateway", "Router:"), ("dns", "Name servers:")), 1): g.attach(label(t, x=1), 0, n, 1, 1); g.attach(self.f[k], 1, n, 1, 1)
        g.attach(label("Write the address with its network size, such as 192.168.1.20/24. Separate name servers with commas.", "aqua-small", wrap=True, max_width_chars=46), 1, 4, 1, 1)
        self.method.connect("changed", lambda c: self.sense()); self.apply_ip = button("Apply Now", self.set_ip)
        return vbox(g, hbox(None, self.apply_ip), spacing=10, margin=8)

    def sense(self):
        m = self.method.get_active_id()
        for k in ("addresses", "gateway"): self.f[k].set_sensitive(m == "manual")
        self.f["dns"].set_sensitive(m != "disabled"); self.f["dns"].set_placeholder_text("Automatic" if m == "auto" else "")

    def load_ip(self):
        con = self.cur[3] if self.cur else ""
        self.apply_ip.set_sensitive(bool(con) and con != "--")
        if not con or con == "--": self.method.set_active_id("auto"); [e.set_text("") for e in self.f.values()]; self.sense(); return

        def got(s, out, err):
            f = {p[0]: ":".join(p[1:]) for p in netman.rows(out, 2)}; self.uuid = f.get("connection.uuid", "")
            self.method.set_active_id(f.get("ipv4.method", "auto")) or self.method.set_active_id("auto")
            for k in self.f: v = f.get("ipv4." + k, ""); self.f[k].set_text("" if v == "--" else v)
            self.sense()
        run_async(["nmcli", "-t", "-f", "connection.uuid,ipv4.method,ipv4.addresses,ipv4.gateway,ipv4.dns", "connection", "show", "id", con], got)

    def set_ip(self):
        m = self.method.get_active_id(); v = {k: e.get_text().replace(" ", "") for k, e in self.f.items()}
        try:
            if m == "manual":
                if "/" not in v["addresses"]: raise ValueError("The address needs its network size, such as /24.")
                [ipaddress.IPv4Interface(x) for x in v["addresses"].split(",")]; v["gateway"] and ipaddress.IPv4Address(v["gateway"])
            [ipaddress.IPv4Address(x) for x in v["dns"].split(",") if x and m != "disabled"]
        except ValueError as e: alert(self.win, "Please check the addresses.", str(e)); return
        if not self.uuid: return
        a = ["connection", "modify", "uuid", self.uuid, "ipv4.method", m, "ipv4.addresses", v["addresses"] if m == "manual" else "", "ipv4.gateway", v["gateway"] if m == "manual" else "", "ipv4.dns", v["dns"] if m != "disabled" else "", "ipv4.ignore-auto-dns", "yes" if v["dns"] and m == "auto" else "no"]
        netman.change(a, lambda s, o, e: self.after(s, o, e) if s else netman.change(["--wait", "30", "connection", "up", "uuid", self.uuid], self.after))

    # --- VPN
    def vpn_tab(self):
        self.vpns = Gtk.ListStore(str, str, str); t = Gtk.TreeView(model=self.vpns, headers_visible=False)
        for c in (0, 1): t.append_column(Gtk.TreeViewColumn("", Gtk.CellRendererText(xpad=6), text=c))
        s = scrolled(t, Gtk.PolicyType.NEVER, frame=True); s.set_size_request(480, 150)

        def flip():
            m, it = t.get_selection().get_selected()
            if it: netman.change(["--wait", "30", "connection", "down" if m[it][0] else "up", "uuid", m[it][2]], lambda *a: (self.after(*a), self.load_vpn()))

        def bring():
            from ..ui import file_dialog
            file_dialog(self.win, filters=[("VPN settings", ("*.ovpn", "*.conf"))], done=lambda p: netman.change(["connection", "import", "type", "wireguard" if p.endswith(".conf") else "openvpn", "file", p], lambda *a: (self.after(*a), self.load_vpn())))
        self.load_vpn()
        return vbox((s,), hbox(button("Import…", bring), None, button("Connect or Disconnect", flip)), spacing=8, margin=8)

    def load_vpn(self):
        def got(s, out, err): self.vpns.clear(); [self.vpns.append(["✓" if p[3] == "yes" else "", p[0], p[1]]) for p in netman.rows(out, 4) if p[2] in ("vpn", "wireguard")]
        run_async(["nmcli", "-t", "-f", "NAME,UUID,TYPE,ACTIVE", "connection", "show"], got)

    def rename(self):
        from ..ui import ask_text

        def go(t):
            t = re.sub(r"[^A-Za-z0-9-]+", "-", t).strip("-")
            if t and t != socket.gethostname(): system(["hostnamectl", "set-hostname", t], lambda s, o, e: s and alert(self.win, "The name could not be changed.", e))
        ask_text(self.win, "Name of this computer on the network:", socket.gethostname(), "Change", go, detail="Letters, digits and hyphens.")
