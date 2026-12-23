"""Programs that open documents: command line, Open…, Open Recent, dropping files."""
import os

from .ui import App, Gdk, Gio, GLib, Gtk, build_menu, file_dialog


class DocApp(App):
    filters = ()                                                    # (("Text", ("text/plain",)), …)
    opens_empty = True                                              # start with an empty document rather than nothing

    def __init__(self):
        super().__init__(Gio.ApplicationFlags.HANDLES_COMMAND_LINE)
        self.recents = Gio.Menu()

    # to be provided
    def new_window(self): raise NotImplementedError
    def open_files(self, paths, options=()): raise NotImplementedError

    def do_startup(self):
        App.do_startup(self)
        a = Gio.SimpleAction.new("open-recent", GLib.VariantType("s"))
        a.connect("activate", lambda a, v: self.open_files([Gio.File.new_for_uri(v.get_string()).get_path()]))
        self.add_action(a)
        Gtk.RecentManager.get_default().connect("changed", lambda *a: self.fill_recents())
        self.fill_recents()

    def do_command_line(self, cl):
        cwd = cl.get_cwd() or os.getcwd()
        args = cl.get_arguments()[1:]
        opts = [a for a in args if a.startswith(("--", "+")) and len(a) > 1]
        paths = []
        for a in args:
            if a in opts: continue
            f = Gio.File.new_for_uri(a) if "://" in a else Gio.File.new_for_path(os.path.join(cwd, a))
            p = f.get_path() or (a if "://" in a else None)
            if p: paths.append(p)
        if paths: self.open_files(paths, opts)
        elif "--new-window" in opts or not self.get_windows(): self.new_window()
        else: self.get_windows()[0].present_with_time(Gtk.get_current_event_time())
        return 0

    def file_menu(self, *rest):
        return ("File", [("New", "app.new", "<Primary>n"), ("Open…", "app.open", "<Primary>o"), ("Open Recent", self.recents), None, ("Close", "win.close", "<Primary>w"), *rest])

    def act_new(self): self.new_window()

    def act_open(self):
        w = self.get_active_window()
        file_dialog(w, filters=[*self.filters, ("All Files", ("*",))], many=True, done=self.open_files)

    def act_clear_recent(self):
        m = Gtk.RecentManager.get_default()
        for r in self.mine(): m.remove_item(r.get_uri())

    def mine(self):
        return sorted((r for r in Gtk.RecentManager.get_default().get_items() if r.has_application(self.name) and r.is_local()), key=lambda r: -r.get_modified())

    def fill_recents(self):
        self.recents.remove_all()
        sec = Gio.Menu()
        for r in self.mine()[:12]:
            if not r.exists(): continue
            it = Gio.MenuItem.new(r.get_display_name().replace("_", "__"), None)
            it.set_action_and_target_value("app.open-recent", GLib.Variant("s", r.get_uri())); sec.append_item(it)
        self.recents.append_section(None, sec)
        self.recents.append_section(None, build_menu([("Clear Menu", "app.clear-recent")]))

    def remember(self, path): Gtk.RecentManager.get_default().add_item(GLib.filename_to_uri(path))


def takes_files(widget, fn):
    """Call fn(paths) when files are dropped on the widget."""
    widget.drag_dest_set(Gtk.DestDefaults.ALL, [Gtk.TargetEntry.new("text/uri-list", 0, 0)], Gdk.DragAction.COPY)

    def got(w, ctx, x, y, data, info, t):
        paths = [Gio.File.new_for_uri(u).get_path() for u in data.get_uris() or []]
        if any(paths): fn([p for p in paths if p])
    widget.connect("drag-data-received", got)
