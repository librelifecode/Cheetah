"""TextEdit: a plain text editor with syntax colours."""
import codecs
import os
import re

import gi
gi.require_version("GtkSource", "4")
from gi.repository import GtkSource                                 # noqa: E402

from .. import spelling                                             # noqa: E402
from ..config import conf                                           # noqa: E402
from ..docapp import DocApp, takes_files                            # noqa: E402
from ..ui import (EDIT, HELP, WINDOW, Gdk, Gio, GLib, Gtk, Pango, Window, alert, button, file_dialog, hbox, label, real_font, run, scrolled, spawn)  # noqa: E402

BOMS = ((codecs.BOM_UTF8, "utf-8-sig"), (codecs.BOM_UTF16_LE, "utf-16"), (codecs.BOM_UTF16_BE, "utf-16"))


def decode(data):
    """(text, encoding, line ending). Every byte survives a round trip."""
    for bom, enc in BOMS:
        if data.startswith(bom):
            try: text = data.decode(enc); break
            except UnicodeDecodeError: pass
    else:
        for enc in ("utf-8", "latin-1"):
            try: text = data.decode(enc); break
            except UnicodeDecodeError: pass
    eol = "\r\n" if text.count("\r\n") > text.count("\n") / 2 and "\r\n" in text else "\n"
    return (text.replace("\r\n", "\n") if eol == "\r\n" else text), enc, eol


class Doc(Window):
    states = {"wrap": conf.get("textedit", "wrap", True), "line-numbers": conf.get("textedit", "line_numbers", False), "match-case": False}
    count = 0

    def __init__(self, app, path=None):
        super().__init__(app, "Untitled", 640, 460)
        self.path, self.etag, self.enc, self.eol, self.monitor = None, None, "utf-8", "\n", None
        if not path: Doc.count += 1; self.set_title("Untitled" if Doc.count == 1 else "Untitled %d" % Doc.count)
        self.buf = GtkSource.Buffer(implicit_trailing_newline=False)
        self.buf.set_style_scheme(GtkSource.StyleSchemeManager.get_default().get_scheme("tango"))
        self.view = GtkSource.View(buffer=self.buf, left_margin=6, right_margin=6, top_margin=5, bottom_margin=5, auto_indent=True, tab_width=4, smart_home_end=GtkSource.SmartHomeEndType.BEFORE)
        self.view.get_style_context().add_class("document"); self.view.connect("populate-popup", self.look_up)
        self.font_css = Gtk.CssProvider()
        self.view.get_style_context().add_provider(self.font_css, Gtk.STYLE_PROVIDER_PRIORITY_USER)
        self.box.pack_start(self.make_find(), False, False, 0)
        self.box.pack_start(scrolled(self.view, corner=True), True, True, 0)
        self.set_font()
        self.act_wrap(conf.get("textedit", "wrap", True)); self.act_line_numbers(conf.get("textedit", "line_numbers", False))
        a = Gio.SimpleAction.new_stateful("language", GLib.VariantType("s"), GLib.Variant("s", ""))
        a.connect("activate", lambda a, v: self.set_language(v.get_string())); self.add_action(a)
        self.buf.connect("modified-changed", lambda b: self.set_modified(b.get_modified()))
        for s in ("notify::can-undo", "notify::can-redo", "notify::has-selection"): self.buf.connect(s, lambda *x: self.update())
        self.spell = spelling.install(self, self.view, "textedit", self.prose)
        self.watch = conf.watch(self.conf_changed)
        self.connect("destroy", self._gone)
        if path: self.load(path)
        self.update()
        self.show_all(); self.finder.hide()
        self.view.grab_focus()

    def prose(self, i):
        """Whether the text at i is worth a spelling check: in a program's source, only comments and strings are."""
        l = self.buf.get_language()
        if not l: return True
        has = lambda c: self.buf.iter_has_context_class(i, c)
        return not has("no-spell-check") if l.get_section() == "Markup" else has("comment") or has("string")

    def look_up(self, w, m):
        b = self.buf.get_selection_bounds(); t = " ".join(self.buf.get_text(*b, False).split()) if b else ""
        if not 0 < len(t) < 50: return
        i = Gtk.MenuItem(label="Look Up “%s”" % t, use_underline=False); i.connect("activate", lambda *a: spawn("cheetah-dictionary", "--", t)); m.prepend(Gtk.SeparatorMenuItem()); m.prepend(i); m.show_all()

    def _gone(self, *a):
        conf.unwatch(self.conf_changed)
        if self.monitor: self.monitor.cancel()

    def conf_changed(self): self.set_font()

    def set_font(self):
        name = conf.get("textedit", "font", "") or conf.get("appearance", "mono_font")
        if name == getattr(self, "_font", None): return
        self._font = name; f = Pango.FontDescription(name)
        self.font_css.load_from_data(("textview { font-family: %s; font-size: %.1fpt; }" % (", ".join('"%s"' % x.strip() for x in (f.get_family() or "monospace").split(",") if x.strip()), f.get_size() / Pango.SCALE or 10)).encode())

    def update(self):
        self.enable("undo", self.buf.props.can_undo); self.enable("redo", self.buf.props.can_redo)
        for n in ("cut", "copy", "delete", "upper-case", "lower-case", "capitals"): self.enable(n, self.buf.get_has_selection())
        self.enable("revert", bool(self.path))

    # --- reading and writing
    def blank(self): return not self.path and not self.buf.get_modified() and self.buf.get_char_count() == 0

    def load(self, path):
        f = Gio.File.new_for_path(path)
        try: _, data, etag = f.load_contents(None)
        except GLib.Error as e:
            if e.matches(Gio.io_error_quark(), Gio.IOErrorEnum.NOT_FOUND): self.adopt(path); return True       # a new file by that name
            alert(self if self.get_visible() else None, "“%s” could not be opened." % os.path.basename(path), e.message); return False
        if b"\0" in data[:8192] and not data.startswith(tuple(b for b, _ in BOMS)):
            alert(self if self.get_visible() else None, "“%s” is not a text document." % os.path.basename(path), "It contains data that TextEdit cannot show."); return False
        text, self.enc, self.eol = decode(data)
        self.etag = etag
        self.buf.begin_not_undoable_action()
        self.buf.set_text(text)
        self.buf.end_not_undoable_action()
        self.buf.set_modified(False)
        self.buf.place_cursor(self.buf.get_start_iter())
        self.adopt(path)
        ctype, _ = Gio.content_type_guess(os.path.basename(path), data[:2048])
        lang = GtkSource.LanguageManager.get_default().guess_language(os.path.basename(path), ctype)
        self.buf.set_highlight_syntax(len(text) < 3000000)          # colouring something this long takes the editor's breath away
        self.set_language(lang.get_id() if lang else "")
        return True

    def tell_document(self):
        """On the window, for the session: it opens the document again at the next login."""
        from .. import x11
        w = self.get_window()
        if not w: self.connect_after("realize", lambda *a: self.tell_document()); return
        if self.path and hasattr(w, "get_xid"): x11.set_text(w.get_xid(), "_CHEETAH_DOCUMENT", os.path.abspath(self.path))

    def adopt(self, path):
        self.path = path
        self.set_title(os.path.basename(path))
        self.tell_document()
        self.app.remember(path)
        if self.monitor: self.monitor.cancel()
        try:
            self.monitor = Gio.File.new_for_path(path).monitor_file(0, None)
            self.monitor.connect("changed", lambda m, f, o, k: k in (Gio.FileMonitorEvent.CHANGES_DONE_HINT, Gio.FileMonitorEvent.CREATED) and GLib.timeout_add(150, self.outside_change))
        except GLib.Error: self.monitor = None
        self.update()

    def outside_change(self):
        """Another program wrote the file. Follow it if nothing would be lost."""
        if not self.path or self.buf.get_modified(): return False
        try: tag = Gio.File.new_for_path(self.path).query_info("etag::value", 0, None).get_etag()
        except GLib.Error: return False
        if tag != self.etag:
            line = self.buf.get_iter_at_mark(self.buf.get_insert()).get_line()
            self.load(self.path); self.go_to(line)
        return False

    def write(self, path, then=None, etag=None):
        text = self.buf.get_text(self.buf.get_start_iter(), self.buf.get_end_iter(), True)
        if self.eol != "\n": text = text.replace("\n", self.eol)
        try: data = text.encode(self.enc)
        except UnicodeEncodeError: self.enc = "utf-8"; data = text.encode("utf-8")
        f = Gio.File.new_for_path(path)
        try: _, self.etag = f.replace_contents(data, etag, False, Gio.FileCreateFlags.NONE, None)
        except GLib.Error as e:
            if e.matches(Gio.io_error_quark(), Gio.IOErrorEnum.WRONG_ETAG):
                alert(self, "The document “%s” has been changed by another application." % os.path.basename(path), "Saving replaces those changes with yours.", ("Cancel", "Save Anyway"), lambda b: self.write(path, then) if b == "Save Anyway" else None, default="Cancel")
            else: alert(self, "The document could not be saved.", e.message)
            return
        self.buf.set_modified(False)
        if path != self.path: self.adopt(path)
        if then: then()

    def act_save(self, then=None): self.write(self.path, then, self.etag) if self.path else self.act_save_as(then)

    def act_save_as(self, then=None):
        t = self.get_title()
        file_dialog(self, save=True, folder=os.path.dirname(self.path) if self.path else GLib.get_user_special_dir(GLib.UserDirectory.DIRECTORY_DOCUMENTS) or GLib.get_home_dir(),
                    name=os.path.basename(self.path) if self.path else t + ".txt", done=lambda p: self.write(p, then))

    def act_revert(self):
        if not self.path: return
        if not self.buf.get_modified(): self.load(self.path); return
        alert(self, "Go back to the last saved version of “%s”?" % self.get_title(), "Your changes will be lost.", ("Cancel", "Revert"), lambda b: self.load(self.path) if b == "Revert" else None, default="Cancel")

    def on_close(self):
        self.quit_pending = False
        if not self.buf.get_modified() or self.blank(): return False
        self.quit_pending = True
        self.present()

        def answer(b):
            self.quit_pending = False
            if b == "Don't Save": self.destroy()
            elif b == "Save": self.act_save(self.destroy)
        alert(self, "Do you want to save changes to this document before closing?", "If you don't save, your changes will be lost.", ("Don't Save", "Cancel", "Save"), answer)
        return True

    # --- editing
    def act_undo(self): self.buf.undo()
    def act_redo(self): self.buf.redo()
    def act_delete(self): self.buf.delete_selection(True, True)

    def convert(self, fn):
        """Put the selected text through fn, and keep it selected."""
        if not self.buf.get_has_selection(): return
        a, b = self.buf.get_selection_bounds(); at, t = a.get_offset(), a.get_text(b); new = fn(t)
        if new == t: return
        self.buf.begin_user_action(); self.buf.delete(a, b); self.buf.insert(a, new); self.buf.end_user_action()
        self.buf.select_range(self.buf.get_iter_at_offset(at), self.buf.get_iter_at_offset(at + len(new)))

    def act_upper_case(self): self.convert(str.upper)
    def act_lower_case(self): self.convert(str.lower)
    def act_capitals(self): self.convert(lambda t: re.sub(r"[^\W\d_][\w'’]*", lambda m: m[0][0].upper() + m[0][1:].lower(), t))

    def act_count(self):
        """Lines, words and characters, of the selection if there is one."""
        sel = self.buf.get_selection_bounds()
        t = sel[0].get_text(sel[1]) if sel else self.buf.get_text(self.buf.get_start_iter(), self.buf.get_end_iter(), True)
        alert(self, "Statistics of the selection" if sel else "Statistics of “%s”" % self.get_title(), "\n".join("%s: %s" % (k, format(v, ",")) for k, v in (("Lines", t.count("\n") + (not t.endswith("\n") and t != "")), ("Words", len(t.split())), ("Characters", len(t)), ("Without spaces", len("".join(t.split()))))), icon="cheetah-textedit")

    # --- find and replace
    def make_find(self):
        self.settings = GtkSource.SearchSettings(wrap_around=True)
        self.search = GtkSource.SearchContext(buffer=self.buf, settings=self.settings)
        self.search.connect("notify::occurrences-count", lambda *a: self.count_found())
        self.f = Gtk.SearchEntry(placeholder_text="Find", width_chars=20); self.r = Gtk.Entry(placeholder_text="Replace with", width_chars=18)
        self.f.connect("changed", lambda e: (self.settings.set_search_text(e.get_text() or None), self.find(True, False))); self.f.connect("activate", lambda e: self.find(True))
        self.r.connect("activate", lambda e: self.replace())
        self.found = label("", "aqua-small", width_chars=14)
        self.finder = hbox(self.f, button("Previous", lambda: self.find(False)), button("Next", lambda: self.find(True)), self.found, None, self.r, button("Replace", self.replace), button("All", self.replace_all), spacing=6)
        self.finder.set_border_width(5)
        self.finder.connect("key-press-event", lambda w, e: e.keyval == Gdk.KEY_Escape and (self.end_find() or True))
        return self.finder

    def count_found(self):
        n = self.search.get_occurrences_count()
        self.found.set_text("" if not self.f.get_text() or n < 0 else "Not found" if n == 0 else "%d found" % n)

    def act_find(self):
        self.finder.show()
        if self.buf.get_has_selection():
            a, b = self.buf.get_selection_bounds()
            if a.get_line() == b.get_line(): self.f.set_text(a.get_text(b))
        self.search.set_highlight(True)
        self.f.grab_focus()

    def end_find(self): self.finder.hide(); self.search.set_highlight(False); self.view.grab_focus()
    def act_find_next(self): self.find(True) if self.f.get_text() else self.act_find()
    def act_find_previous(self): self.find(False)
    def act_match_case(self, on): self.settings.set_case_sensitive(on)

    def act_use_selection(self):
        if self.buf.get_has_selection():
            a, b = self.buf.get_selection_bounds(); self.f.set_text(a.get_text(b)); self.search.set_highlight(True)

    def find(self, forward, step=True):
        if not self.f.get_text(): return
        sel = self.buf.get_selection_bounds()
        here = self.buf.get_iter_at_mark(self.buf.get_insert())
        at = (sel[1] if step else sel[0]) if sel and forward else sel[0] if sel else here
        r = (self.search.forward if forward else self.search.backward)(at)
        if r[0]: self.buf.select_range(r[1], r[2]); self.view.scroll_to_mark(self.buf.get_insert(), .15, False, 0, 0)
        elif step: self.error_bell()

    def replace(self):
        sel = self.buf.get_selection_bounds()
        if sel:
            try: self.search.replace(sel[0], sel[1], self.r.get_text(), -1)
            except GLib.Error as e: self.found.set_text(e.message)
        self.find(True)

    def replace_all(self):
        try: self.found.set_text("%d replaced" % self.search.replace_all(self.r.get_text(), -1))
        except GLib.Error as e: self.found.set_text(e.message)

    def act_go_to_line(self):
        n = self.buf.get_line_count()
        s = Gtk.SpinButton.new_with_range(1, n, 1); s.set_value(self.buf.get_iter_at_mark(self.buf.get_insert()).get_line() + 1); s.set_activates_default(True)
        alert(self, "Go to line:", "This document has %d lines." % n, ("Cancel", "Go"), lambda b: b == "Go" and self.go_to(int(s.get_value()) - 1), icon="cheetah-textedit", extra=s)
        s.grab_focus()

    def go_to(self, line):
        i = self.buf.get_iter_at_line(max(0, min(line, self.buf.get_line_count() - 1)))
        self.buf.place_cursor(i)
        GLib.timeout_add(60, lambda: self.view.scroll_to_mark(self.buf.get_insert(), 0, True, 0, .4) and False)
        self.view.grab_focus()

    # --- look
    def act_wrap(self, on): self.view.set_wrap_mode(Gtk.WrapMode.WORD_CHAR if on else Gtk.WrapMode.NONE); conf.set("textedit", "wrap", on) if on != conf.get("textedit", "wrap", True) else None
    def act_line_numbers(self, on): self.view.set_show_line_numbers(on); conf.set("textedit", "line_numbers", on) if on != conf.get("textedit", "line_numbers", False) else None

    def set_language(self, ident):
        self.buf.set_language(GtkSource.LanguageManager.get_default().get_language(ident) if ident else None)
        self.lookup_action("language").set_state(GLib.Variant("s", ident))
        self.spell.again()

    def act_font(self):
        d = Gtk.FontChooserDialog(title="Fonts", transient_for=self, modal=True, font=real_font(conf.get("textedit", "font", "") or conf.get("appearance", "mono_font")))

        def done(dlg, r):
            if r == Gtk.ResponseType.OK: conf.set("textedit", "font", dlg.get_font())
            dlg.destroy()
        d.connect("response", done); d.show()

    def size(self, by):
        f = Pango.FontDescription(conf.get("textedit", "font", "") or conf.get("appearance", "mono_font"))
        f.set_size(max(6, min(72, f.get_size() // Pango.SCALE + by)) * Pango.SCALE); conf.set("textedit", "font", f.to_string())
    def act_bigger(self): self.size(1)
    def act_smaller(self): self.size(-1)

    # --- printing
    def act_print(self):
        c = GtkSource.PrintCompositor.new_from_view(self.view)
        c.set_print_header(True); c.set_header_format(True, self.get_title(), None, "%N / %Q"); c.set_wrap_mode(Gtk.WrapMode.WORD_CHAR)
        for s, v in (("top", 15), ("bottom", 15), ("left", 15), ("right", 15)): getattr(c, "set_%s_margin" % s)(v, Gtk.Unit.MM)
        op = Gtk.PrintOperation(job_name=self.get_title(), embed_page_setup=True)
        op.connect("paginate", lambda o, ctx: c.paginate(ctx) and (o.set_n_pages(c.get_n_pages()) or True)); op.connect("draw-page", lambda o, ctx, n: c.draw_page(ctx, n))
        self.buf.remove_tag(self.spell.tag, *self.buf.get_bounds())          # the marks are not for paper
        try: op.run(Gtk.PrintOperationAction.PRINT_DIALOG, self)
        except GLib.Error as e: alert(self, "The document could not be printed.", e.message)
        self.spell.again()


class TextEdit(DocApp):
    ident, name, icon, blurb = "org.cheetah.TextEdit", "TextEdit", "cheetah-textedit", "A simple editor for text, notes and code."
    help_topic = "apps"
    filters = (("Text Documents", ("text/*",)),)

    def menus(self):
        langs = GtkSource.LanguageManager.get_default()
        by = {}
        for i in langs.get_language_ids():
            l = langs.get_language(i)
            if not l.get_hidden(): by.setdefault(l.get_section(), []).append((l.get_name(), i))
        lang = [("Plain Text", "win.language::"), None] + [(s, [(n, "win.language::" + i) for n, i in sorted(by[s], key=lambda x: x[0].lower())]) for s in sorted(by)]
        title, edit = EDIT
        return [self.file_menu(("Save", "win.save", "<Primary>s"), ("Save As…", "win.save-as", "<Primary><Shift>s"), ("Revert to Saved", "win.revert"), None, ("Print…", "win.print", "<Primary>p")),
                (title, edit + [None, ("Find", [("Find and Replace…", "win.find", "<Primary>f"), ("Find Next", "win.find-next", "<Primary>g"), ("Find Previous", "win.find-previous", "<Primary><Shift>g"), ("Use Selection for Find", "win.use-selection", "<Primary>e"), None, ("Match Capitals", "win.match-case")]),
                                ("Go to Line…", "win.go-to-line", "<Primary>l"), None, spelling.menu(), ("Special Characters…", "app.characters"), ("Transformations", [("Make Upper Case", "win.upper-case"), ("Make Lower Case", "win.lower-case"), ("Capitalize", "win.capitals")]), ("Statistics…", "win.count")]),
                ("Format", [("Font…", "win.font", "<Primary>t"), ("Bigger", "win.bigger", "<Primary>equal"), ("Smaller", "win.smaller", "<Primary>minus"), None, ("Wrap to Window", "win.wrap"), ("Line Numbers", "win.line-numbers"), None, ("Colors for", lang)]),
                WINDOW, HELP]

    def act_characters(self): spawn("cheetah-characters")
    def new_window(self): self.wired(Doc(self)).present_with_time(Gtk.get_current_event_time())

    def wired(self, d): takes_files(d.view, self.open_files); return d

    def open_files(self, paths, options=()):
        line = next((int(o[1:]) for o in options if o[1:].isdigit()), None)
        for p in paths:
            d = next((w for w in self.get_windows() if isinstance(w, Doc) and w.path and os.path.realpath(w.path) == os.path.realpath(p)), None)
            if not d:
                d = next((w for w in self.get_windows() if isinstance(w, Doc) and w.blank()), None)
                if d: ok = d.load(p)
                else:
                    if os.path.isdir(p): continue
                    d = self.wired(Doc(self, p)); ok = bool(d.path)
                    if not ok: d.destroy(); continue
            if line: d.go_to(line - 1)
            d.present_with_time(Gtk.get_current_event_time())


def main(): run(TextEdit())


if __name__ == "__main__": main()
