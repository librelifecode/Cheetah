"""Help Viewer: Cheetah's help, in a window of its own rather than a web browser.

cheetah-help-viewer [TOPIC]      TOPIC is a section of the help, such as finder or dock"""
import os
import re
from html.parser import HTMLParser

from .. import data_path
from ..config import conf
from ..ui import HELP, WINDOW, App, Gdk, Gio, GLib, Gtk, Pango, Window, dark, pinstripes, run, scrolled, spawn

try:
    import gi
    gi.require_version("WebKit2", "4.1")
    from gi.repository import WebKit2
except (ImportError, ValueError):
    WebKit2 = None

# the page's own colours, turned for dark mode
NIGHT = """
:root { color-scheme: dark; }
::-webkit-scrollbar { background: #26272a; width: 14px; }
::-webkit-scrollbar-thumb { background: #5a5b60; border-radius: 7px; border: 3px solid #26272a; }
body { color: #e6e6e8 !important; background: repeating-linear-gradient(#303134 0 2px, #2a2b2e 2px 4px) !important; }
main { background: #1e1f21 !important; border-color: #47484c !important; box-shadow: 0 6px 22px #0008 !important; }
h2 { border-top-color: #3a3b3e !important; } td { border-bottom-color: #333437 !important; }
a { color: #8fbfff !important; }
kbd { color: #e6e6e8; background: linear-gradient(#55565a, #3e3f42) !important; border-color: #18181a !important; }
code { color: #f0f0f2; }
"""
PLAIN = "@media screen { body { background: %s !important; } }"          # without the pinstripes


def page(topic=""):
    uri = GLib.filename_to_uri(data_path("help", "index.html"))
    return uri + ("#" + re.sub(r"[^a-z0-9-]", "", topic.lower()) if topic else "")


class WebPage:
    """The help as the page itself, with WebKit."""

    def __init__(self, win):
        self.win = win
        self.content = WebKit2.UserContentManager()
        self.view = WebKit2.WebView.new_with_user_content_manager(self.content)
        s = self.view.get_settings()
        s.set_enable_javascript(False); s.set_enable_developer_extras(False); s.set_allow_file_access_from_file_urls(False)
        self.view.connect("decide-policy", self.decide)
        self.view.connect("load-changed", lambda *a: win.update())
        self.view.connect("notify::title", lambda *a: win.update())
        self.view.connect("context-menu", lambda *a: False)
        self.found = self.view.get_find_controller()
        self.found.connect("counted-matches", lambda c, n: win.say("%d found" % n if n else "Not found"))
        self.found.connect("failed-to-find-text", lambda c: win.say("Not found"))
        self.look()
        self.widget = self.view

    def look(self):
        self.content.remove_all_style_sheets()
        style = (NIGHT if dark() else "") + ("" if pinstripes() else PLAIN % ("#2d2e31" if dark() else "#f0f0f1"))
        if style:
            self.content.add_style_sheet(WebKit2.UserStyleSheet(style, WebKit2.UserContentInjectedFrames.ALL_FRAMES, WebKit2.UserStyleLevel.USER, None, None))

    def decide(self, view, decision, kind):
        """Pages of the help stay here; anything else goes to the program for it."""
        if kind != WebKit2.PolicyDecisionType.NAVIGATION_ACTION: return False
        uri = decision.get_navigation_action().get_request().get_uri()
        if uri.startswith("file://") and uri.split("#")[0] == page().split("#")[0]: return False
        decision.ignore()
        try: Gio.AppInfo.launch_default_for_uri(uri, None)
        except GLib.Error: pass
        return True

    def go(self, uri): self.view.load_uri(uri)
    def back(self): self.view.go_back()
    def forward(self): self.view.go_forward()
    def can_back(self): return self.view.can_go_back()
    def can_forward(self): return self.view.can_go_forward()
    def title(self): return self.view.get_title() or "Cheetah Help"
    def copy(self): self.view.execute_editing_command(WebKit2.EDITING_COMMAND_COPY)
    def select_all(self): self.view.execute_editing_command(WebKit2.EDITING_COMMAND_SELECT_ALL)
    def zoom(self, k): self.view.set_zoom_level(1 if k == 0 else max(.5, min(3, self.view.get_zoom_level() * k)))
    def print_(self): WebKit2.PrintOperation.new(self.view).run_dialog(self.win)

    def find(self, text, back=False):
        if not text: self.found.search_finish(); self.win.say(""); return
        o = WebKit2.FindOptions.CASE_INSENSITIVE | WebKit2.FindOptions.WRAP_AROUND | (WebKit2.FindOptions.BACKWARDS if back else 0)
        if text == getattr(self, "_last", None): (self.found.search_previous if back else self.found.search_next)()
        else: self._last = text; self.found.search(text, o, 1000); self.found.count_matches(text, o, 1000)


class Reader(HTMLParser):
    """Just enough HTML for the help page, into a Gtk.TextBuffer: headings, paragraphs,
    two-column tables, keys, code and links within the page."""
    BLOCK = {"p", "h1", "h2", "h3", "tr", "nav", "table", "main", "li"}

    def __init__(self, buf, link):
        super().__init__(convert_charrefs=True)
        self.buf, self.link, self.tags, self.skip, self.cell, self.nav = buf, link, [], 0, 0, False

    def end(self): return self.buf.get_end_iter()

    def newline(self, n=1):
        it = self.end()
        have = 0
        while have < n and it.backward_char() and it.get_char() == "\n": have += 1
        if self.buf.get_char_count(): self.buf.insert(self.end(), "\n" * (n - have))

    def handle_starttag(self, tag, attrs):
        a = dict(attrs)
        if tag in ("style", "script", "head", "title"): self.skip += 1; return
        if "id" in a: self.buf.create_mark("id-" + a["id"], self.end(), True)
        if tag in ("h1", "h2", "h3"): self.newline(2); self.tags.append(tag)
        elif tag in ("p", "table", "nav"): self.newline(2); self.nav = self.nav or tag == "nav"
        elif tag == "tr": self.newline(); self.cell = 0
        elif tag == "td":
            if self.cell: self.buf.insert(self.end(), "\t")
            self.cell += 1
            if self.cell == 1: self.tags.append("cell")
        elif tag == "br": self.buf.insert(self.end(), "\n")
        elif tag == "kbd": self.tags.append("kbd")
        elif tag == "code": self.tags.append("code")
        elif tag in ("b", "strong"): self.tags.append("bold")
        elif tag in ("i", "em"): self.tags.append("italic")
        elif tag == "a" and a.get("href"):
            t = self.buf.create_tag(None, foreground="#8fbfff" if dark() else "#1a5fc4", underline=Pango.Underline.NONE)
            t.href = a["href"]; self.link.append(t); self.tags.append(t)

    def handle_endtag(self, tag):
        if tag in ("style", "script", "head", "title"): self.skip -= 1; return
        name = {"h1": "h1", "h2": "h2", "h3": "h3", "kbd": "kbd", "code": "code", "b": "bold", "strong": "bold", "i": "italic", "em": "italic", "td": "cell"}.get(tag)
        if tag == "a" and self.tags and not isinstance(self.tags[-1], str): self.tags.pop()
        elif name and name in self.tags: self.tags.remove(name)
        if tag in ("h1", "h2", "h3"): self.newline()
        if tag == "a" and self.nav: self.buf.insert(self.end(), "\n")
        if tag == "nav": self.nav = False

    def handle_data(self, data):
        if self.skip: return
        data = re.sub(r"\s+", " ", data)
        if not data.strip() and (not self.buf.get_char_count() or self.end().starts_line()): return
        if self.end().starts_line(): data = data.lstrip()
        if not data: return
        names = [t for t in self.tags if isinstance(t, str)]
        objs = [t for t in self.tags if not isinstance(t, str)]
        it = self.end()
        self.buf.insert_with_tags(it, data, *[self.buf.get_tag_table().lookup(n) for n in names], *objs) if names or objs else self.buf.insert(it, data)


class TextPage:
    """The help without WebKit: the same words, set in a text view."""

    def __init__(self, win):
        self.win, self.history, self.at, self.links = win, [], -1, []
        self.view = Gtk.TextView(editable=False, cursor_visible=False, wrap_mode=Gtk.WrapMode.WORD, left_margin=36, right_margin=36, top_margin=24, bottom_margin=36, pixels_below_lines=2)
        b = self.buf = self.view.get_buffer()
        b.create_tag("h1", scale=1.8, weight=Pango.Weight.BOLD); b.create_tag("h2", scale=1.3, weight=Pango.Weight.BOLD, pixels_above_lines=10)
        b.create_tag("h3", weight=Pango.Weight.BOLD, pixels_above_lines=6); b.create_tag("bold", weight=Pango.Weight.BOLD); b.create_tag("italic", style=Pango.Style.ITALIC)
        b.create_tag("kbd", family="monospace", scale=.9, background="#55565a" if dark() else "#e6e6ea"); b.create_tag("code", family="monospace")
        b.create_tag("cell", weight=Pango.Weight.SEMIBOLD); b.create_tag("found", background="#f5d76e", foreground="#000")
        tabs = Pango.TabArray.new(1, True); tabs.set_tab(0, Pango.TabAlign.LEFT, 230); self.view.set_tabs(tabs)
        with open(data_path("help", "index.html"), encoding="utf-8") as f: html = f.read()
        Reader(b, self.links).feed(html)
        self.view.connect("event-after", self.clicked)
        self.view.connect("motion-notify-event", self.hover)
        self.widget = scrolled(self.view)

    def link_at(self, x, y):
        bx, by = self.view.window_to_buffer_coords(Gtk.TextWindowType.WIDGET, int(x), int(y))
        ok, it = self.view.get_iter_at_location(bx, by)
        return next((t for t in it.get_tags() if hasattr(t, "href")), None) if ok else None

    def hover(self, v, e):
        w = v.get_window(Gtk.TextWindowType.TEXT)
        w.set_cursor(Gdk.Cursor.new_from_name(v.get_display(), "pointer" if self.link_at(e.x, e.y) else "text"))
        return False

    def clicked(self, v, e):
        if e.type != Gdk.EventType.BUTTON_RELEASE or e.button != 1 or self.buf.get_has_selection(): return False
        t = self.link_at(e.x, e.y)
        if t: self.go(page(t.href[1:]) if t.href.startswith("#") else t.href)
        return False

    def go(self, uri, record=True):
        if not uri.startswith("file://"):
            try: Gio.AppInfo.launch_default_for_uri(uri, None)
            except GLib.Error: pass
            return
        frag = uri.partition("#")[2]
        m = self.buf.get_mark("id-" + frag) if frag else None
        it = self.buf.get_iter_at_mark(m) if m else self.buf.get_start_iter()
        GLib.idle_add(lambda: self.view.scroll_to_iter(it, 0, True, 0, 0) and False)
        if record: self.history[self.at + 1:] = [uri]; self.at = len(self.history) - 1
        self.win.update()

    def back(self):
        if self.can_back(): self.at -= 1; self.go(self.history[self.at], False)

    def forward(self):
        if self.can_forward(): self.at += 1; self.go(self.history[self.at], False)

    def can_back(self): return self.at > 0
    def can_forward(self): return self.at < len(self.history) - 1
    def title(self): return "Cheetah Help"
    def copy(self): self.buf.copy_clipboard(Gtk.Clipboard.get(Gdk.SELECTION_CLIPBOARD))
    def select_all(self): self.buf.select_range(self.buf.get_start_iter(), self.buf.get_end_iter())

    def zoom(self, k):
        self._z = 1 if k == 0 else max(.5, min(3, getattr(self, "_z", 1) * k))
        self.view.override_font(Pango.FontDescription("%s %.1f" % ("Sans", 10 * self._z)))

    def print_(self): self.win.say("Printing needs WebKit (the package gir1.2-webkit2-4.1).")

    def find(self, text, back=False):
        b = self.buf
        b.remove_tag_by_name("found", b.get_start_iter(), b.get_end_iter())
        if not text: self.win.say(""); return
        F = Gtk.TextSearchFlags.CASE_INSENSITIVE
        hits, it = [], b.get_start_iter()
        while True:
            r = it.forward_search(text, F, None)
            if not r: break
            hits.append(r); b.apply_tag_by_name("found", *r); it = r[1]
        if not hits: self.win.say("Not found"); return
        k = getattr(self, "_hit", -1) if text == getattr(self, "_last", None) else -1
        k = (k - 1 if back else k + 1) % len(hits)
        self._last, self._hit = text, k
        b.select_range(*hits[k]); self.view.scroll_to_iter(hits[k][0], .1, False, 0, 0)
        self.win.say("%d of %d" % (k + 1, len(hits)))


class Viewer(Window):
    def __init__(self, app):
        super().__init__(app, "Cheetah Help", 820, 640)
        t = self.add_toolbar()
        self.b_back = t.tool("go-previous", "Back", self.act_back)
        self.b_fwd = t.tool("go-next", "Forward", self.act_forward)
        t.tool("go-home", "Contents", self.act_contents)
        t.space(True)
        self.query = Gtk.SearchEntry(placeholder_text="Search Help", width_chars=20, valign=Gtk.Align.CENTER); self.query.set_margin_end(8)
        self.query.connect("activate", lambda e: self.doc.find(e.get_text()))
        self.query.connect("search-changed", lambda e: self.doc.find(e.get_text()))
        self.query.connect("key-press-event", lambda e, ev: ev.keyval == Gdk.KEY_Return and ev.state & Gdk.ModifierType.SHIFT_MASK and (self.doc.find(e.get_text(), True) or True))
        t.add_widget(self.query, end=True)
        self.note = Gtk.Label(xalign=1); self.note.get_style_context().add_class("aqua-small"); self.note.set_margin_end(10)
        t.add_widget(self.note, end=True)
        self.doc = WebPage(self) if WebKit2 else TextPage(self)
        self.box.pack_start(self.doc.widget, True, True, 0)
        if hasattr(self.doc, "look"):
            conf.watch(self.doc.look)
            self.connect("destroy", lambda *a: conf.unwatch(self.doc.look))
        self.show_all()
        self.update()

    def say(self, text): self.note.set_text(text)

    def update(self):
        self.b_back.set_sensitive(self.doc.can_back()); self.b_fwd.set_sensitive(self.doc.can_forward())
        self.set_title(self.doc.title())
        self.enable("back", self.doc.can_back()); self.enable("forward", self.doc.can_forward())

    def act_back(self): self.doc.back()
    def act_forward(self): self.doc.forward()
    def act_contents(self): self.doc.go(page())
    def act_copy(self): self.doc.copy()
    def act_select_all(self): self.doc.select_all()
    def act_find(self): self.query.grab_focus()
    def act_find_next(self): self.doc.find(self.query.get_text())
    def act_find_previous(self): self.doc.find(self.query.get_text(), True)
    def act_bigger(self): self.doc.zoom(1.15)
    def act_smaller(self): self.doc.zoom(1 / 1.15)
    def act_actual_size(self): self.doc.zoom(0)
    def act_print(self): self.doc.print_()


class HelpViewer(App):
    ident, name, icon, blurb = "org.cheetah.HelpViewer", "Help Viewer", "cheetah-help-viewer", "Cheetah's help."

    def __init__(self): super().__init__(Gio.ApplicationFlags.HANDLES_COMMAND_LINE)

    def menus(self):
        return [("File", [("Print…", "win.print", "<Primary>p"), None, ("Close", "win.close", "<Primary>w")]),
                ("Edit", [("Copy", "win.copy", "<Primary>c"), ("Select All", "win.select-all", "<Primary>a"), None,
                          ("Find…", "win.find", "<Primary>f"), ("Find Next", "win.find-next", "<Primary>g"), ("Find Previous", "win.find-previous", "<Primary><Shift>g")]),
                ("View", [("Bigger Text", "win.bigger", "<Primary>plus"), ("Smaller Text", "win.smaller", "<Primary>minus"), ("Actual Size", "win.actual-size", "<Primary>0")]),
                ("Go", [("Back", "win.back", "<Alt>Left"), ("Forward", "win.forward", "<Alt>Right"), ("Contents", "win.contents", "<Alt>Home")]),
                WINDOW, HELP]

    def act_help(self): self.show("")

    def show(self, topic):
        w = next(iter(self.get_windows()), None) or Viewer(self)
        w.doc.go(page(topic))
        w.present_with_time(Gtk.get_current_event_time())

    def do_command_line(self, cl):
        args = [a for a in cl.get_arguments()[1:] if not a.startswith("-")]
        self.show(args[0] if args else "")
        return 0

    def do_activate(self): self.show("")


if __name__ == "__main__":
    run(HelpViewer())
