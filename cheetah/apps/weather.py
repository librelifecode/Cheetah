"""Weather: the forecast for the places you choose, from Open-Meteo.

Nothing is sent anywhere until the person has pressed the button that allows it."""
import datetime
import json
import math
import os
import threading
import urllib.request

import cairo
import gi
gi.require_version("PangoCairo", "1.0")
from gi.repository import PangoCairo  # noqa: E402

from .. import forecast
from ..config import conf
from ..ui import EDIT_PLAIN, HELP, WINDOW, App, Gdk, GLib, Gtk, Pango, Window, button, dark, hbox, label, rounded, run, scrolled, vbox

AGENT = "Cheetah-Weather"                     # all that is said about who asks
CREDIT = "https://open-meteo.com/"
HOUR_W, DAY_H = 58, 34


def fetch(url):
    with urllib.request.urlopen(urllib.request.Request(url, headers={"User-Agent": AGENT}), timeout=15) as r:
        return json.loads(r.read(2_000_000).decode("utf-8"))


def allowed(): return bool(conf.get("weather", "allowed"))


def later(url, done):
    """Fetch away from the main loop, then done(answer, error) on it. Refused while the person has not allowed it."""
    if not allowed(): return

    def work():
        try: out = fetch(url), None
        except (OSError, ValueError) as e: out = None, str(getattr(e, "reason", e))
        GLib.idle_add(lambda: done(*out) and False)
    threading.Thread(target=work, daemon=True).start()


class Cache:
    def __init__(self):
        self.path = os.path.join(GLib.get_user_cache_dir(), "cheetah", "weather.json")
        try:
            with open(self.path, encoding="utf-8") as f: self.data = json.load(f)
            if not isinstance(self.data, dict): self.data = {}
        except (OSError, ValueError): self.data = {}

    @staticmethod
    def key(p): return "%.4f,%.4f" % (p["lat"], p["lon"])

    def get(self, p):
        e = self.data.get(self.key(p))
        return (e.get("when", 0), e.get("answer")) if isinstance(e, dict) else (0, None)

    def put(self, p, when, answer, keep):
        self.data[self.key(p)] = dict(when=when, answer=answer)
        self.data = {k: v for k, v in self.data.items() if k in {self.key(x) for x in keep}}
        try:
            os.makedirs(os.path.dirname(self.path), mode=0o700, exist_ok=True)
            with open(self.path + ".new", "w", encoding="utf-8") as f: json.dump(self.data, f)
            os.replace(self.path + ".new", self.path)
        except OSError as e: print("weather:", e)


# --- the pictures, drawn here
def gel(cr, y0, y1, top, bottom):
    g = cairo.LinearGradient(0, y0, 0, y1)
    g.add_color_stop_rgb(0, *top); g.add_color_stop_rgb(1, *bottom)
    cr.set_source(g)


def sun(cr, x, y, r):
    cr.set_line_width(r * .17); cr.set_line_cap(cairo.LINE_CAP_ROUND); cr.set_source_rgb(1, .72, .1)
    for k in range(8):
        c, s = math.cos(k * math.pi / 4), math.sin(k * math.pi / 4)
        cr.move_to(x + c * r * 1.3, y + s * r * 1.3); cr.line_to(x + c * r * 1.62, y + s * r * 1.62); cr.stroke()
    cr.arc(x, y, r, 0, 2 * math.pi); gel(cr, y - r, y + r, (1, .93, .45), (1, .6, .05)); cr.fill()
    shine(cr, x, y - r * .45, r * .66, r * .42)


def moon(cr, x, y, r):
    cr.push_group()
    cr.arc(x, y, r, 0, 2 * math.pi); gel(cr, y - r, y + r, (1, .98, .85), (.82, .78, .62)); cr.fill()
    cr.set_operator(cairo.OPERATOR_CLEAR); cr.arc(x + r * .55, y - r * .35, r * .85, 0, 2 * math.pi); cr.fill()
    cr.pop_group_to_source(); cr.paint()


def shine(cr, x, y, w, h):
    cr.save(); cr.translate(x, y); cr.scale(w, h / 2); cr.arc(0, 0, 1, 0, 2 * math.pi); cr.restore()
    g = cairo.LinearGradient(0, y - h / 2, 0, y + h / 2)
    g.add_color_stop_rgba(0, 1, 1, 1, .85); g.add_color_stop_rgba(1, 1, 1, 1, .08)
    cr.set_source(g); cr.fill()


def cloud(cr, x, y, r, top=(1, 1, 1), bottom=(.68, .74, .84)):
    def outline():
        cr.new_path()
        cr.arc(x - r * .55, y + r * .12, r * .42, math.pi * .5, math.pi * 1.5)
        cr.arc(x - r * .12, y - r * .22, r * .55, math.pi * 1.05, math.pi * 1.8)
        cr.arc(x + r * .52, y + r * .04, r * .5, math.pi * 1.4, math.pi * .5)
        cr.close_path()
    outline(); cr.set_source_rgba(.35, .42, .55, .7); cr.set_line_width(max(1, r * .08)); cr.stroke_preserve()
    gel(cr, y - r * .75, y + r * .55, top, bottom); cr.fill()
    shine(cr, x - r * .12, y - r * .48, r * .36, r * .3)


def drop(cr, x, y, r):
    cr.new_path(); cr.move_to(x + r * .25, y - r * 1.6)
    cr.curve_to(x - r * .2, y - r * .6, x - r, y - r * .2, x - r * .7, y + r * .45)
    cr.curve_to(x - r * .2, y + r * 1.2, x + r, y + r * .6, x + r * .7, y - r * .2)
    cr.close_path(); gel(cr, y - r, y + r, (.6, .85, 1), (.1, .42, .9)); cr.fill()


def flake(cr, x, y, r):
    cr.set_line_cap(cairo.LINE_CAP_ROUND)
    for colour, width in (((.3, .5, .8), r * .55), ((1, 1, 1), r * .25)):
        cr.set_source_rgb(*colour); cr.set_line_width(width)
        for k in range(3):
            c, s = math.cos(k * math.pi / 3 + .3) * r, math.sin(k * math.pi / 3 + .3) * r
            cr.move_to(x - c, y - s); cr.line_to(x + c, y + s); cr.stroke()


def picture(cr, kind, x, y, size):
    """One of forecast's pictures, centred on x, y and about size across."""
    r = size / 2
    cr.save(); cr.new_path()
    if kind == "clear": sun(cr, x, y, r * .6)
    elif kind == "clear-night":
        moon(cr, x, y, r * .72)
    elif kind in ("partly", "partly-night"):
        (sun if kind == "partly" else moon)(cr, x + r * .28, y - r * .28, r * .42)
        cloud(cr, x - r * .1, y + r * .25, r * .7)
    elif kind == "cloud":
        cloud(cr, x + r * .25, y - r * .2, r * .6, (.85, .88, .94), (.55, .6, .7))
        cloud(cr, x - r * .1, y + r * .18, r * .75)
    elif kind == "fog":
        cloud(cr, x, y - r * .22, r * .72)
        cr.set_line_cap(cairo.LINE_CAP_ROUND); cr.set_line_width(r * .12); cr.set_source_rgb(.6, .66, .76)
        for k, (a, b) in enumerate(((-.7, .5), (-.5, .75), (-.75, .35))):
            cr.move_to(x + r * a, y + r * (.38 + k * .22)); cr.line_to(x + r * b, y + r * (.38 + k * .22)); cr.stroke()
    else:
        cloud(cr, x, y - r * .2, r * .78, (.88, .91, .97), (.48, .55, .68))
        if kind == "rain":
            for k in (-.45, 0, .45): drop(cr, x + r * k, y + r * .65, r * .14)
        elif kind == "snow":
            for k, d in ((-.45, .55), (0, .75), (.45, .55)): flake(cr, x + r * k, y + r * d, r * .17)
        elif kind == "sleet":
            drop(cr, x - r * .4, y + r * .65, r * .14); flake(cr, x, y + r * .65, r * .17); drop(cr, x + r * .4, y + r * .65, r * .14)
        elif kind == "thunder":
            cr.new_path()
            for i, (a, b) in enumerate(((.05, .12), (-.28, .62), (-.02, .57), (-.14, .98), (.34, .42), (.07, .45), (.27, .12))):
                (cr.line_to if i else cr.move_to)(x + r * a, y + r * b)
            cr.close_path(); gel(cr, y, y + r, (1, .95, .4), (1, .65, 0)); cr.fill_preserve()
            cr.set_source_rgb(.7, .45, 0); cr.set_line_width(1); cr.stroke()
    cr.restore()


def words(widget, cr, t, x, y, font, rgb, align=0, width=0, alpha=1):
    l = widget.create_pango_layout(t)
    l.set_font_description(Pango.FontDescription(font))
    if width: l.set_width(int(width) * Pango.SCALE); l.set_ellipsize(Pango.EllipsizeMode.END)
    w = l.get_pixel_size()[0]
    cr.set_source_rgba(*rgb, alpha)
    cr.move_to(x - align * (width or w), y)
    PangoCairo.show_layout(cr, l)
    return w


def panel_colours():
    """(panel, edge, ink, faint ink) for the theme in use."""
    return ((.18, .18, .2), (.3, .3, .33), (.92, .92, .94), (.62, .62, .66)) if dark() else ((1, 1, 1), (.72, .73, .76), (.1, .1, .12), (.42, .43, .47))


def panel(cr, w, h):
    fill, edge, _, _ = panel_colours()
    rounded(cr, .5, .5, w - 1, h - 1, 8)
    cr.set_source_rgb(*fill); cr.fill_preserve()
    cr.set_source_rgb(*edge); cr.set_line_width(1); cr.stroke()


def day_name(iso, today):
    if iso == today: return "Today"
    try: return datetime.date.fromisoformat(iso).strftime("%A")
    except ValueError: return "–"


class Sky(Window):
    def __init__(self, app):
        self.states = app.states                  # before the actions are made
        super().__init__(app, "Weather", 620, 690)
        self.cache, self.data, self.when, self.asking, self.timer, self.alive = Cache(), None, 0, set(), 0, True

        self.cities = Gtk.ComboBoxText()
        self.cities_changed = self.cities.connect("changed", self.picked)
        self.add_button = button("Add City…", self.act_add_city)
        self.remove_button = button("Remove", self.act_remove_city)
        self.refresh_button = button("Refresh", self.act_refresh)
        self.bar = hbox((self.cities,), self.add_button, self.remove_button, self.refresh_button, margin=8)

        self.card = self.area(236, self.draw_card)
        self.hours = self.area(112, self.draw_hours)
        self.days = self.area(DAY_H * 7 + 12, self.draw_days)
        strip = scrolled(self.hours, v=Gtk.PolicyType.NEVER)
        page = vbox(self.card, label("Next 24 Hours", "aqua-strong"), strip, label("7 Days", "aqua-strong"), self.days, spacing=6, margin=10)

        consent = vbox(self.logo("partly"), label("Weather asks an outside service", "title-2", x=.5),
                       label("The forecast comes from Open-Meteo (open-meteo.com). When you allow it, Weather connects to "
                             "api.open-meteo.com and geocoding-api.open-meteo.com. They are told the place names you search for "
                             "and the coordinates of the places you keep, and, as any server does, see your network address.\n\n"
                             "Your location is not detected: you choose the cities yourself. Until you press the button, nothing is sent.", wrap=True, x=.5, justify=Gtk.Justification.CENTER, max_width_chars=52),
                       hbox(None, button("Allow and Continue", self.allow, True), None), spacing=14, margin=30, valign=Gtk.Align.CENTER)
        empty = vbox(self.logo("clear"), label("No cities yet", "title-2", x=.5), hbox(None, button("Add City…", self.act_add_city, True), None),
                     spacing=14, valign=Gtk.Align.CENTER)
        waiting = vbox(self.logo("cloud"), label("Fetching the forecast…", x=.5), spacing=14, valign=Gtk.Align.CENTER)

        self.pages = Gtk.Stack()
        for name, w in (("consent", consent), ("empty", empty), ("waiting", waiting), ("weather", scrolled(page, h=Gtk.PolicyType.NEVER))):
            self.pages.add_named(w, name)
        self.status = label("", "aqua-small")
        self.status.set_ellipsize(Pango.EllipsizeMode.END)
        credit = Gtk.LinkButton(uri=CREDIT, label="Weather data by Open-Meteo.com")
        credit.get_style_context().add_class("aqua-small")
        foot = hbox((self.status,), credit)
        foot.set_margin_start(12); foot.set_margin_end(18)
        for w, grow in ((self.bar, False), (self.pages, True), (Gtk.Separator(), False), (foot, False)): self.box.pack_start(w, grow, grow, 0)

        self.connect("destroy", self.gone)
        conf.watch(self.redraw)
        self.show_all()
        self.load()
        self.start_timer()

    def area(self, height, draw):
        a = Gtk.DrawingArea(); a.set_size_request(-1, height)
        a.connect("draw", lambda w, cr: self.data and draw(w, cr, w.get_allocated_width(), w.get_allocated_height(), self.data))
        return a

    def logo(self, kind):
        a = Gtk.DrawingArea(); a.set_size_request(110, 100)
        a.connect("draw", lambda w, cr: picture(cr, kind, w.get_allocated_width() / 2, 50, 100))
        return a

    def redraw(self): self.queue_draw()

    def gone(self, *a):
        self.alive = False
        conf.unwatch(self.redraw)
        if self.timer: GLib.source_remove(self.timer); self.timer = 0

    def start_timer(self):
        minutes = max(10, conf.get("weather", "refresh"))
        self.timer = GLib.timeout_add_seconds(minutes * 60, lambda: self.refresh() or True)

    # --- places
    def places(self): return forecast.load_places(conf.get("weather", "places"))

    def at(self): return max(0, min(conf.get("weather", "at"), len(self.places()) - 1))

    def place(self):
        p = self.places()
        return p[self.at()] if p else None

    def keep(self, places, at):
        conf.set_many("weather", dict(places=forecast.dump_places(places), at=max(0, at)))
        self.load()

    def units(self):
        where = os.environ.get("LC_ALL") or os.environ.get("LC_MEASUREMENT") or os.environ.get("LANG") or ""
        return forecast.units(conf.get("weather", "units"), where)

    def load(self):
        """Show what is known about the chosen place, and ask again if it is old."""
        places = self.places()
        self.cities.handler_block(self.cities_changed)
        self.cities.remove_all()
        for p in places: self.cities.append_text(", ".join(x for x in (p["name"], p["country"]) if x))
        if places: self.cities.set_active(self.at())
        self.cities.handler_unblock(self.cities_changed)
        self.data, self.when = None, 0
        self.status.set_text("")
        p = self.place()
        if p:
            when, answer = self.cache.get(p)
            try: self.data, self.when = forecast.parse(answer), when
            except (ValueError, TypeError): pass
        self.show_page()
        if p and GLib.get_real_time() / 1e6 - self.when > max(10, conf.get("weather", "refresh")) * 60: self.refresh()

    def show_page(self):
        p = self.place()
        page = "consent" if not allowed() else "empty" if not p else "weather" if self.data else "waiting"
        self.pages.set_visible_child_name(page)
        self.bar.set_sensitive(allowed())
        self.cities.set_sensitive(bool(p))
        for b in (self.remove_button, self.refresh_button): b.set_sensitive(bool(p))
        for name in ("add-city", "remove-city", "refresh", "next-city", "previous-city"):
            self.enable(name, allowed() and (bool(p) or name == "add-city"))
        if self.data: self.stamp()
        self.queue_draw()

    def stamp(self, error=""):
        t = datetime.datetime.fromtimestamp(self.when)
        at = t.strftime("%H:%M" if t.date() == datetime.date.today() else "%-d %B at %H:%M")
        self.status.set_text("Could not update (%s). Showing %s." % (error, at) if error else "Updated " + at)
        self.status.set_tooltip_text(self.status.get_text())

    def allow(self):
        conf.set("weather", "allowed", True)
        self.load()

    def picked(self, combo):
        conf.set("weather", "at", combo.get_active())
        self.load()

    def refresh(self):
        p = self.place()
        if not p or not allowed(): return
        key = self.cache.key(p)
        if key in self.asking: return
        self.asking.add(key)
        if not self.data: self.pages.set_visible_child_name("waiting")
        self.status.set_text("Updating…")
        later(forecast.forecast_url(p["lat"], p["lon"]), lambda answer, error: self.arrived(p, answer, error))

    def arrived(self, p, answer, error):
        key = self.cache.key(p)
        self.asking.discard(key)
        if not self.alive: return
        data = None
        if not error:
            try: data = forecast.parse(answer)
            except (ValueError, TypeError): error = "the answer made no sense"
        now = GLib.get_real_time() / 1e6
        if data: self.cache.put(p, now, answer, self.places())
        if not self.place() or self.cache.key(self.place()) != key: return
        if data:
            self.data, self.when = data, now
            self.show_page()
        elif self.data: self.stamp(error)
        else:
            self.status.set_text("No forecast yet: %s. Press Refresh to try again." % error)
            self.status.set_tooltip_text(self.status.get_text())

    # --- drawing
    def draw_card(self, w, cr, width, height, d):
        c, p, u = d["current"], self.place(), self.units()
        if not p: return
        text, kind = forecast.condition(c["code"], c["day"])
        overcast = kind in ("cloud", "rain", "sleet", "snow", "thunder", "fog")
        top, bottom = ((.04, .08, .24), (.2, .27, .5)) if not c["day"] else ((.36, .45, .57), (.62, .69, .78)) if overcast else ((.12, .42, .82), (.55, .78, .98))
        rounded(cr, .5, .5, width - 1, height - 1, 10)
        gel(cr, 0, height, top, bottom); cr.fill_preserve(); cr.set_source_rgba(0, 0, 0, .35); cr.set_line_width(1); cr.stroke()
        white = (1, 1, 1)
        words(w, cr, p["name"], 18, 10, "Sans Bold 17", white, width=width - 36)
        words(w, cr, forecast.where(p), 18, 38, "Sans 9", white, width=width - 36, alpha=.85)
        picture(cr, kind, 76, 110, 100)
        used = words(w, cr, forecast.temp(c["temp"], u), 146, 68, "Sans 44", white)
        x = 160 + used
        words(w, cr, text, x, 88, "Sans Bold 13", white, width=max(40, width - x - 12))
        words(w, cr, "Feels like " + forecast.temp(c["feels"], u), x, 112, "Sans 10", white)
        today = d["days"][0] if d["days"] else {}
        facts = (("Wind", forecast.wind(c["wind"], c["direction"], u)), ("Humidity", forecast.percent(c["humidity"])), ("Pressure", forecast.pressure(c["pressure"], u)),
                 ("Sunrise", forecast.clock(today.get("sunrise", ""))), ("Sunset", forecast.clock(today.get("sunset", ""))))
        rounded(cr, 10, height - 56, width - 20, 46, 8); cr.set_source_rgba(0, 0, 0, .22); cr.fill()
        step = (width - 20) / len(facts)
        for i, (name, value) in enumerate(facts):
            mid = 10 + step * (i + .5)
            words(w, cr, name, mid, height - 52, "Sans 8", white, .5, alpha=.8)
            words(w, cr, value, mid, height - 34, "Sans Bold 10", white, .5)

    def draw_hours(self, w, cr, width, height, d):
        need = HOUR_W * len(d["hours"]) + 8
        if w.get_size_request()[0] != need: GLib.idle_add(lambda: w.set_size_request(need, 112) and False)
        _, _, ink, faint = panel_colours()
        u = self.units()
        panel(cr, max(width, need), height)
        for i, h in enumerate(d["hours"]):
            mid = 4 + HOUR_W * (i + .5)
            words(w, cr, "Now" if i == 0 else forecast.clock(h["time"]), mid, 6, "Sans 9", faint, .5)
            picture(cr, forecast.condition(h["code"], h["day"])[1], mid, 44, 32)
            words(w, cr, forecast.temp(h["temp"], u), mid + 2, 64, "Sans Bold 11", ink, .5)
            words(w, cr, forecast.percent(h["rain"]), mid, 86, "Sans 8", (.3, .6, 1), .5, alpha=1 if h["rain"] else .5)

    def draw_days(self, w, cr, width, height, d):
        _, edge, ink, faint = panel_colours()
        u = self.units()
        panel(cr, width, height)
        days = d["days"][:7]
        lows, highs = [x["low"] for x in days if x["low"] is not None], [x["high"] for x in days if x["high"] is not None]
        low, high = (min(lows), max(highs)) if lows and highs else (0, 1)
        today = d["current"]["time"][:10]
        bar_x, bar_w = 270, max(40, width - 270 - 56)
        for i, day in enumerate(days):
            y = 6 + i * DAY_H
            if i:
                cr.set_source_rgba(*edge, .6); cr.move_to(12, y + .5); cr.line_to(width - 12, y + .5); cr.stroke()
            words(w, cr, day_name(day["date"], today), 14, y + 8, "Sans 10", ink)
            picture(cr, forecast.condition(day["code"])[1], 126, y + DAY_H / 2, 28)
            rain = day["rain"]
            words(w, cr, forecast.percent(rain), 184, y + 9, "Sans 9", (.3, .6, 1), 1, alpha=1 if rain else .5)
            words(w, cr, forecast.temp(day["low"], u), 258, y + 8, "Sans 10", faint, 1)
            words(w, cr, forecast.temp(day["high"], u), width - 14, y + 8, "Sans Bold 10", ink, 1)
            if day["low"] is None or day["high"] is None: continue
            span = max(1, high - low)
            x0, x1 = bar_x + bar_w * (day["low"] - low) / span, bar_x + bar_w * (day["high"] - low) / span
            rounded(cr, bar_x, y + 14, bar_w, 7, 3.5); cr.set_source_rgba(*edge, .45); cr.fill()
            rounded(cr, x0, y + 14, max(7, x1 - x0), 7, 3.5)
            g = cairo.LinearGradient(bar_x, 0, bar_x + bar_w, 0)
            g.add_color_stop_rgb(0, .3, .65, 1); g.add_color_stop_rgb(.55, 1, .8, .25); g.add_color_stop_rgb(1, 1, .45, .15)
            cr.set_source(g); cr.fill()

    # --- menus
    def act_add_city(self):
        if allowed(): AddCity(self)

    def add_place(self, p):
        places = self.places()
        for i, x in enumerate(places):
            if self.cache.key(x) == self.cache.key(p): self.keep(places, i); return
        self.keep(places + [p], len(places))

    def act_remove_city(self):
        places, at = self.places(), self.at()
        if not places: return
        del places[at]
        self.keep(places, min(at, len(places) - 1))

    def act_refresh(self): self.refresh()

    def step(self, by):
        places = self.places()
        if places: self.keep(places, (self.at() + by) % len(places))

    def act_next_city(self): self.step(1)
    def act_previous_city(self): self.step(-1)

    def act_units(self, value):
        conf.set("weather", "units", "" if value == "auto" else value)
        self.queue_draw()

    def act_stop_asking(self):
        """Take the permission back: nothing more is sent."""
        conf.set("weather", "allowed", False)
        self.load()


class AddCity(Gtk.Dialog):
    def __init__(self, win):
        super().__init__(title="Add City", transient_for=win, modal=True)
        self.win, self.found, self.turn, self.alive = win, [], 0, True
        self.set_default_size(380, 340)
        self.entry = Gtk.SearchEntry(placeholder_text="Name of a city")
        self.entry.connect("activate", lambda *a: self.search())
        self.list = Gtk.ListBox()
        self.list.connect("row-activated", lambda *a: self.response(Gtk.ResponseType.OK))
        self.note = label("Press Return to search.", "aqua-small")
        box = self.get_content_area()
        inner = vbox(hbox((self.entry,), button("Search", self.search)), (scrolled(self.list, frame=True),), self.note, margin=12)
        box.pack_start(inner, True, True, 0)
        self.add_button("Cancel", Gtk.ResponseType.CANCEL)
        self.ok = self.add_button("Add", Gtk.ResponseType.OK)
        self.ok.get_style_context().add_class("default")
        self.ok.set_sensitive(False)
        self.list.connect("row-selected", lambda l, row: self.ok.set_sensitive(bool(row)))
        self.connect("response", self.answered)
        self.connect("destroy", lambda *a: setattr(self, "alive", False))
        self.show_all()

    def search(self):
        name = self.entry.get_text().strip()
        if len(name) < 2: self.note.set_text("Type at least two letters."); return
        self.turn += 1
        turn = self.turn
        self.note.set_text("Searching…")
        later(forecast.search_url(name), lambda answer, error: self.results(turn, answer, error))

    def results(self, turn, answer, error):
        if not self.alive or turn != self.turn: return
        for row in self.list.get_children(): row.destroy()
        self.found = [] if error else forecast.parse_search(answer)
        for p in self.found:
            row = Gtk.ListBoxRow()
            row.add(vbox(label(p["name"], "aqua-strong"), label(forecast.where(p), "aqua-small"), spacing=0, margin=4))
            self.list.add(row)
        self.list.show_all()
        if self.found: self.list.select_row(self.list.get_row_at_index(0))
        self.note.set_text("Could not search: %s." % error if error else "" if self.found else "No place is called that.")

    def answered(self, d, response):
        row = self.list.get_selected_row()
        if response == Gtk.ResponseType.OK and row: self.win.add_place(self.found[row.get_index()])
        self.destroy()


class Weather(App):
    ident, name, icon, blurb = "org.cheetah.Weather", "Weather", "cheetah-weather", "The forecast, from Open-Meteo.com."
    help_topic = "apps"

    def __init__(self):
        self.states = {"units": conf.get("weather", "units") or "auto"}
        super().__init__()

    def menus(self):
        return [("File", [("Add City…", "win.add-city", "<Primary>n"), ("Remove City", "win.remove-city"), None, ("Close", "win.close", "<Primary>w")]),
                EDIT_PLAIN,
                ("View", [("Refresh", "win.refresh", "<Primary>r"), None, ("Next City", "win.next-city", "<Primary>Right"), ("Previous City", "win.previous-city", "<Primary>Left"),
                          None, ("Units", [("Automatic", "win.units::auto"), ("Metric (°C, km/h)", "win.units::metric"), ("Imperial (°F, mph)", "win.units::imperial")]),
                          None, ("Stop Asking Open-Meteo", "win.stop-asking")]),
                WINDOW, HELP]

    def do_activate(self): (self.get_windows() or [Sky(self)])[0].present()


def main(): run(Weather())


if __name__ == "__main__": main()
