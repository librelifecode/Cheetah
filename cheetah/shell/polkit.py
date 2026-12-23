"""PolicyKit authentication agent: asks for an administrator's password.

The password goes straight to polkit's own setuid helper over a pipe; it is
never stored, logged or put on a command line."""
import os
import pwd

from ..ui import Gio, GLib, Gtk, button, hbox, label, themed_icon, vbox

XML = """<node><interface name="org.freedesktop.PolicyKit1.AuthenticationAgent">
<method name="BeginAuthentication"><arg type="s" direction="in"/><arg type="s" direction="in"/><arg type="s" direction="in"/><arg type="a{ss}" direction="in"/><arg type="s" direction="in"/><arg type="a(sa{sv})" direction="in"/></method>
<method name="CancelAuthentication"><arg type="s" direction="in"/></method></interface></node>"""
PATH = "/org/cheetah/PolicyKitAgent"
PK = "org.freedesktop.PolicyKit1"
HELPERS = ("/usr/lib/polkit-1/polkit-agent-helper-1", "/usr/libexec/polkit-agent-helper-1", "/usr/lib/policykit-1/polkit-agent-helper-1")


class Agent:
    def __init__(self, bus=None, helper=None):
        self.helper = helper or next((h for h in HELPERS if os.path.exists(h)), None)
        self.dialogs = {}
        self.bus = bus
        if not self.helper: return
        if bus: self.start()
        else: Gio.bus_get(Gio.BusType.SYSTEM, None, self._bus)

    def _bus(self, src, res):
        try: self.bus = Gio.bus_get_finish(res)
        except GLib.Error: return
        self.start()

    def start(self):
        self.bus.register_object(PATH, Gio.DBusNodeInfo.new_for_xml(XML).interfaces[0], self.call, None, None)
        self.owner = None
        Gio.bus_watch_name_on_connection(self.bus, PK, 0, self.appeared, lambda *a: setattr(self, "owner", None))

    def appeared(self, con, name, owner):
        self.owner = owner
        sid = os.environ.get("XDG_SESSION_ID")
        if not sid: return
        subject = ("unix-session", {"session-id": GLib.Variant("s", sid)})
        args = GLib.Variant("((sa{sv})ss)", (subject, os.environ.get("LANG", "C"), PATH))

        def done(c, r):
            try: c.call_finish(r)
            except GLib.Error as e: print("polkit agent not registered:", e.message)
        self.bus.call(PK, "/org/freedesktop/PolicyKit1/Authority", PK + ".Authority", "RegisterAuthenticationAgent", args, None, 0, -1, None, done)

    def call(self, con, sender, path, iface, method, args, inv):
        if sender != self.owner:
            inv.return_dbus_error(PK + ".Error.NotAuthorized", "Only polkitd may ask")
            return
        a = args.unpack()
        if method == "CancelAuthentication":
            d = self.dialogs.get(a[0])
            if d: d.finish(False)
            inv.return_value(None)
            return
        action, message, icon, details, cookie, idents = a
        uids = [i[1]["uid"] for i in idents if i[0] == "unix-user" and "uid" in i[1]]
        if not uids: inv.return_dbus_error(PK + ".Error.Failed", "No usable identity"); return
        self.dialogs[cookie] = Prompt(self, inv, message, action, cookie, uids)


class Prompt(Gtk.Dialog):
    def __init__(self, agent, inv, message, action, cookie, uids):
        super().__init__(title="Authenticate", resizable=False)
        self.agent, self.inv, self.cookie, self.proc, self.pending = agent, inv, cookie, None, None
        self.set_position(Gtk.WindowPosition.CENTER)
        self.set_keep_above(True)
        self.set_skip_taskbar_hint(True)
        self.users = []
        for u in uids:
            try: self.users.append(pwd.getpwuid(u))
            except KeyError: pass
        me = next((i for i, u in enumerate(self.users) if u.pw_uid == os.getuid()), 0)
        self.combo = Gtk.ComboBoxText()
        for u in self.users: self.combo.append_text(u.pw_gecos.split(",")[0] or u.pw_name)
        self.combo.set_active(me)
        self.combo.connect("changed", lambda c: self.start())
        self.entry = Gtk.Entry(visibility=False, activates_default=True, width_chars=24)
        self.note = label("", "aqua-small", wrap=True, max_width_chars=44)
        self.prompt = label("Password:", x=1)
        g = Gtk.Grid(column_spacing=8, row_spacing=8)
        g.attach(label("Name:", x=1), 0, 0, 1, 1); g.attach(self.combo, 1, 0, 1, 1); g.attach(self.prompt, 0, 1, 1, 1); g.attach(self.entry, 1, 1, 1, 1)
        det = Gtk.Expander(label="Details"); det.add(label("Requested right: " + action, "aqua-small", wrap=True, select=True))
        pic = themed_icon("dialog-password", 64); pic.set_valign(Gtk.Align.START)
        b = hbox(pic, vbox(label(message, "aqua-strong", wrap=True, max_width_chars=44), g, self.note, det, spacing=10), spacing=16, margin=20)
        self.get_content_area().add(b)
        self.add_button("Cancel", 0)
        self.ok = self.add_button("OK", 1)
        self.ok.get_style_context().add_class("default")
        self.set_default_response(1)
        self.connect("response", lambda d, r: self.submit() if r == 1 else self.finish(False))
        self.show_all()
        self.present()
        self.entry.grab_focus()
        self.start()

    def start(self):
        """Run the helper for the chosen user and wait for its prompt."""
        if self.proc: self.proc.force_exit()
        self.ready = False
        user = self.users[self.combo.get_active()].pw_name
        self.proc = p = Gio.Subprocess.new([self.agent.helper, user], Gio.SubprocessFlags.STDIN_PIPE | Gio.SubprocessFlags.STDOUT_PIPE | Gio.SubprocessFlags.STDERR_SILENCE)
        self.pipe = p.get_stdin_pipe()
        self.pipe.write_all((self.cookie + "\n").encode(), None)
        self.pipe.flush(None)
        s = Gio.DataInputStream.new(p.get_stdout_pipe())

        def line(st, res):
            if p is not self.proc: return
            try: l = st.read_line_finish_utf8(res)[0]
            except GLib.Error: l = None
            if l is None: return
            word, _, rest = l.partition(" ")
            if word.startswith("PAM_PROMPT"):
                self.prompt.set_text(rest.strip() or "Password:")
                self.entry.set_visibility(word == "PAM_PROMPT_ECHO_ON")
                self.ready = True
                if self.pending is not None: self.send()
            elif word in ("PAM_ERROR_MSG", "PAM_TEXT_INFO"): self.note.set_text(rest)
            elif word == "SUCCESS": self.finish(True); return
            elif word == "FAILURE":
                self.note.set_text("Sorry, that password was not accepted. Try again.")
                self.shake()
                self.ok.set_sensitive(True); self.entry.set_sensitive(True); self.entry.set_text(""); self.entry.grab_focus()
                self.start()
                return
            st.read_line_async(0, None, line)
        s.read_line_async(0, None, line)

    def submit(self):
        self.pending = self.entry.get_text()
        self.ok.set_sensitive(False); self.entry.set_sensitive(False)
        if self.ready: self.send()

    def send(self):
        pw, self.pending, self.ready = self.pending, None, False
        try: self.pipe.write_all((pw + "\n").encode(), None); self.pipe.flush(None)
        except GLib.Error: self.start()

    def shake(self):
        x, y = self.get_position()
        steps = [12, -12, 9, -9, 5, -5, 0]

        def go():
            if not steps: return False
            self.move(x + steps.pop(0), y)
            return True
        GLib.timeout_add(35, go)

    def finish(self, ok):
        if not self.inv: return
        if ok: self.inv.return_value(None)
        else: self.inv.return_dbus_error(PK + ".Error.Cancelled", "Authentication was cancelled")
        self.inv = None
        self.agent.dialogs.pop(self.cookie, None)
        p, self.proc = self.proc, None
        if p: p.force_exit()
        self.destroy()
