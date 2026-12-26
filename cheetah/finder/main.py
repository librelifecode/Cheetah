"""cheetah-finder [FOLDER...]      open windows
cheetah-finder --desktop          run the desktop as well (the session does this)
cheetah-finder --reveal PATH...   show items in their folders
cheetah-finder --trash URI...     move to the Trash, or eject disks
cheetah-finder --empty-trash"""
import os
import sys

from .. import carry
from ..config import conf
from ..ui import EDIT, HELP, WINDOW, App, Gdk, Gio, GLib, Gtk, build_menu, fill_menu, hbox, label, run, spawn, vbox, x11
from . import ops
from .actions import open_with_menu
from .model import file_for, icon_of, parent_of, scheme, title_of

FM = """<node><interface name='org.freedesktop.FileManager1'>
<method name='ShowFolders'><arg type='as' direction='in'/><arg type='s' direction='in'/></method>
<method name='ShowItems'><arg type='as' direction='in'/><arg type='s' direction='in'/></method>
<method name='ShowItemProperties'><arg type='as' direction='in'/><arg type='s' direction='in'/></method></interface></node>"""


class Finder(App):
    ident, name, icon, blurb = "org.cheetah.Finder", "Finder", "cheetah-finder", "Windows, disks and the desktop."
    help_topic = "finder"
    has_preferences = True

    def __init__(self):
        super().__init__(Gio.ApplicationFlags.HANDLES_COMMAND_LINE)
        self.desktop, self.places, self.prefs, self.look = None, [], None, None
        self.ow, self.recents = Gio.Menu(), Gio.Menu()

    def menus(self):
        return [
            ("File", [("New Finder Window", "app.new-window", "<Primary>n"), ("New Folder", "win.new-folder", "<Primary><Shift>n"), ("Open", "win.open", "<Primary>o"), ("Open With", self.ow), ("Close Window", "win.close", "<Primary>w"), None,
                      ("Quick Look", "win.quick-look", "<Primary>y"), ("Show Info", "win.info", "<Primary>i"), None, ("Duplicate", "win.duplicate", "<Primary>d"), ("Make Alias", "win.alias", "<Primary>l"), ("Show Original", "win.original", "<Primary>r"), ("Rename…", "win.rename"),
                      ("Add to Favorites", "win.favorite", "<Primary>t"), None, ("Compress", "win.compress"), ("Compress…", "win.compress-options"), ("Expand", "win.extract"), ("Show Contents", "win.show-contents", "<Primary><Shift>o"), None, ("Put Back", "win.put-back"), ("Move to Trash", "win.trash", "<Primary>BackSpace"), ("Eject", "win.eject", "<Primary>e"), None, ("Find…", "app.find", "<Primary>f")]),
            ("Edit", [("Undo", "win.undo", "<Primary>z"), ("Redo", "win.redo", "<Primary><Shift>z"), None, ("Cut", "win.cut", "<Primary>x"), ("Copy", "win.copy", "<Primary>c"), ("Paste", "win.paste", "<Primary>v"), ("Select All", "win.select-all", "<Primary>a"), None,
                      ("Copy Path", "win.copy-path", "<Primary><Shift>c")]),
            ("View", [("as Icons", "win.view::icon", "<Primary>1"), ("as List", "win.view::list", "<Primary>2"), ("as Columns", "win.view::column", "<Primary>3"), None, ("Clean Up", "win.clean-up"),
                      ("Arrange", [("by Name", "win.sort::name"), ("by Date Modified", "win.sort::date"), ("by Size", "win.sort::size"), ("by Kind", "win.sort::kind")]), ("Show Hidden Items", "win.hidden", "<Primary>h"), None,
                      ("Hide or Show Toolbar", "win.toggle-toolbar", "<Primary>b"), ("Reload", "win.reload", "F5"), ("Show View Options", "win.view-options", "<Primary>j")]),
            ("Go", [("Back", "win.back", "<Alt>Left"), ("Forward", "win.forward", "<Alt>Right"), ("Enclosing Folder", "win.up", "<Alt>Up"), None, ("Computer", "app.go::computer:///", "<Primary><Alt>c"), ("Home", "app.go::home", "<Primary><Alt>h"),
                    ("Favorites", "app.go::favorites:///", "<Primary><Alt>f"), ("Applications", "app.go::applications:///", "<Primary><Alt>a"), ("Network", "app.go::network:///"), ("Trash", "app.go::trash:///"), None, ("Recent Folders", self.recents), None,
                    ("Go to Folder…", "win.go-to", "<Primary><Shift>g"), ("Connect to Server…", "win.connect", "<Primary>k")]),
            WINDOW, HELP]

    def do_startup(self):
        App.do_startup(self)
        a = Gio.SimpleAction.new("go", GLib.VariantType("s"))
        a.connect("activate", lambda a, v: self.go(v.get_string()))
        self.add_action(a)
        self.set_accels_for_action("win.open", ["<Primary>o", "<Alt>Down", "<Primary>Down"])
        self.set_accels_for_action("win.up", ["<Alt>Up", "<Primary>Up"])
        ops.history.listeners.append(self.undo_changed)
        self.serve()

    def serve(self):
        """Lets browsers and other programs say "show this in its folder"."""
        def call(con, sender, path, iface, method, params, inv):
            uris = params.unpack()[0]
            if method == "ShowFolders": [self.open_folder(u) for u in uris]
            elif method == "ShowItems": self.reveal(uris)
            else:
                from .info import item_for, show_info
                for u in uris:
                    i = item_for(u)
                    if i: show_info(self, i)
            inv.return_value(None)
        bus = self.get_dbus_connection()
        if not bus: return
        bus.register_object("/org/freedesktop/FileManager1", Gio.DBusNodeInfo.new_for_xml(FM).interfaces[0], call, None, None)
        carry.listen(bus, "/org/cheetah/Finder", self.keep)
        Gio.bus_own_name_on_connection(bus, "org.freedesktop.FileManager1", Gio.BusNameOwnerFlags.ALLOW_REPLACEMENT | Gio.BusNameOwnerFlags.REPLACE, None, None)

    def do_command_line(self, cl):
        a, cwd = cl.get_arguments()[1:], cl.get_cwd() or "/"
        full = lambda p: p if "://" in p else file_for(os.path.join(cwd, os.path.expanduser(p))).get_uri()
        if a[:1] == ["--desktop"]: self.start_desktop()
        elif a[:1] == ["--empty-trash"]: self.empty_trash(None)
        elif a[:1] == ["--trash"]: self.trash([full(x) for x in a[1:]])
        elif a[:1] == ["--reveal"]: self.reveal([full(x) for x in a[1:]])
        elif a[:1] == ["--new-window"]: self.act_new_window()
        elif a[:1] in (["--help"], ["-h"]): cl.print_literal(__doc__ + "\n")
        elif a:
            for x in a:
                u = full(x)
                if scheme(u) == "file" and os.path.isfile(GLib.filename_from_uri(u)[0]): self.reveal([u])
                else: self.open_folder(u)
        else: self.act_new_window()
        return 0

    # --- windows
    def browsers(self):
        from .window import FinderWindow
        return [w for w in self.get_windows() if isinstance(w, FinderWindow)]

    def start_desktop(self):
        if self.desktop: return
        from .desktop import Desktop
        self.hold()
        self.desktop = Desktop(self)
        from .window import FinderWindow
        for d in carry.take("finder") or ():
            try: FinderWindow(self, d["place"], d["view"], d)
            except (KeyError, TypeError, ValueError) as e: print("Finder window:", e)

    def keep(self):
        """The desktop is reloaded: note the open windows, unless something is being copied."""
        if ops.running: return "The Finder is still copying, moving or deleting something. Wait until it is done, or stop it, and try again."
        carry.put("finder", [w.keep() for w in sorted(self.browsers(), key=lambda w: self.depth(w))])

    @staticmethod
    def depth(w):
        order = x11.get(x11.root, "_NET_CLIENT_LIST_STACKING") or []
        return order.index(w.xid()) if w.xid() in order else -1

    def first_place(self):
        w = conf.get("finder", "new_window")
        return {"home": GLib.filename_to_uri(GLib.get_home_dir()), "computer": "computer:///", "desktop": GLib.filename_to_uri(self.desktop.dir) if self.desktop else GLib.filename_to_uri(GLib.get_home_dir())}.get(w) or (file_for(w).get_uri())

    def act_new_window(self): self.open_folder(self.first_place(), fresh=True)

    def open_folder(self, uri, fresh=False):
        from .window import FinderWindow
        if not fresh:
            for w in self.browsers():
                if w.place().rstrip("/") == uri.rstrip("/"): w.present_with_time(Gtk.get_current_event_time()); return w
        w = FinderWindow(self, uri)
        w.present_with_time(Gtk.get_current_event_time())
        return w

    def go(self, where):
        uri = GLib.filename_to_uri(GLib.get_home_dir()) if where == "home" else where
        w = self.get_active_window()
        if w in self.browsers(): w.go(uri)
        else: self.open_folder(uri)

    def reveal(self, uris):
        by = {}
        for u in uris:
            f = file_for(u)
            p = f.get_parent()
            by.setdefault(p.get_uri() if p else f.get_uri(), []).append(f.get_uri())
        for folder, kids in by.items():
            w = self.open_folder(folder)
            w.select_later(kids)

    def trash(self, uris):
        w = self.desktop or self.browsers()[:1]
        if self.desktop: self.desktop.trash(uris)
        else:
            self.hold(); ops.trash(uris, None, lambda *a: self.release())

    def empty_trash(self, parent):
        self.hold(); ops.empty_trash(parent, done=self.release)

    def act_empty_trash(self): self.empty_trash(None)
    def act_find(self): spawn("cheetah-sherlock", *(p for p in [file_for(self.active_place()).get_path()] if p))
    def act_clear_recent(self): self.places.clear(); self.fill_recents()

    def active_place(self):
        w = self.get_active_window()
        return w.place() if hasattr(w, "place") else GLib.filename_to_uri(GLib.get_home_dir())

    def act_quit(self):
        """The Finder never really quits while it runs the desktop."""
        for w in self.browsers(): w.destroy()
        if not self.desktop: self.quit()

    def quick_look(self, w):
        if not self.look:
            from .quicklook import QuickLook
            self.look = QuickLook(self)
        self.look.toggle(w)

    def window_gone(self, w):
        if self.look: self.look.host_gone(w)
        if self.get_active_window() is None and self.desktop: self.update_open_with(self.desktop)

    # --- menus that follow the selection
    def selection_changed(self, w):
        if self.look: self.look.follow(w)
        if self.get_active_window() is w: self.update_open_with(w)

    def update_open_with(self, w):
        its = w.items()
        m = open_with_menu(its) if its and not any(i.is_dir for i in its) else None
        self.ow.remove_all()
        if m: self.ow.append_section(None, m)
        else: self.ow.append_item(Gio.MenuItem.new("No Selection", "win.none"))

    def undo_changed(self):
        for w in self.get_windows():
            if hasattr(w, "update_undo"): w.update_undo()

    def redraw(self):
        for w in self.get_windows():
            if hasattr(w, "redraw"): w.redraw()

    def remember_place(self, uri):
        if self.places[:1] == [uri]: return
        self.places = [uri] + [p for p in self.places if p != uri][:9]
        self.fill_recents()

    def fill_recents(self):
        self.recents.remove_all()
        sec = Gio.Menu()
        for u in self.places[1:]:
            it = Gio.MenuItem.new(title_of(u).replace("_", "__"), None)
            it.set_action_and_target_value("app.go", GLib.Variant("s", u)); it.set_icon(icon_of(u)); sec.append_item(it)
        self.recents.append_section(None, sec)
        self.recents.append_section(None, build_menu([("Clear Menu", "app.clear-recent")]))

    # --- preferences
    def act_preferences(self):
        if self.prefs: self.prefs.present(); return
        w = self.prefs = Gtk.Window(title="Finder Preferences", resizable=False)
        self.add_window(w)

        def check(text, g, k):
            c = Gtk.CheckButton(label=text, active=conf.get(g, k)); c.connect("toggled", lambda b: conf.set(g, k, b.get_active())); c.set_margin_start(14)
            return c

        def radios(g, k, rows):
            out, first = [], None
            for v, t in rows:
                r = Gtk.RadioButton.new_with_label_from_widget(first, t); first = first or r; r.set_margin_start(14)
                r.set_active(conf.get(g, k) == v); r.connect("toggled", lambda b, v=v: b.get_active() and conf.set(g, k, v)); out.append(r)
            return out
        v = vbox(label("Show these items on the Desktop:"), check("Hard disks and other disks", "desktop", "show_disks"), check("Home folder", "desktop", "show_home"), Gtk.Separator(),
                 label("New Finder window shows:"), *radios("finder", "new_window", (("home", "Home"), ("computer", "Computer"), ("desktop", "Desktop"))), Gtk.Separator(),
                 check("Folders before documents", "finder", "folders_first"), check("Show hidden items", "finder", "show_hidden"), check("Open items with a single click", "desktop", "single_click"), Gtk.Separator(),
                 check("Show warning before emptying the Trash", "finder", "confirm_trash"), check("Show warning before deleting without the Trash", "finder", "confirm_delete"), spacing=7, margin=20)
        w.add(v)
        w.connect("destroy", lambda *a: setattr(self, "prefs", None))
        w.connect("key-press-event", lambda x, e: e.keyval == Gdk.KEY_Escape and (x.destroy() or True))
        w.show_all()


def main(): run(Finder())


if __name__ == "__main__": main()
