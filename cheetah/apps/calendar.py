"""Calendar: events by the day, the week or the month, on this computer and on servers.

cheetah-calendar                       the window
cheetah-calendar --date 2026-05-17     that day
cheetah-calendar FILE.ics …            add the events of a file
cheetah-calendar webcal://…            subscribe to a published calendar
cheetah-calendar --sync                bring everything up to date without a window

The data itself is the business of calstore, caldav and ical."""
import copy
import datetime as dt
import os
import re
import threading

import cairo
import gi

gi.require_version("PangoCairo", "1.0")
from gi.repository import PangoCairo                                        # noqa: E402

from .. import caldav, calstore, ical                                       # noqa: E402
from ..config import conf                                                   # noqa: E402
from ..ui import (App, Gdk, Gio, GLib, Gtk, HELP, Pango, WINDOW, Window, accent, accent_rgb, alert, ask_text, button, css, dark, file_dialog, first_weekday,  # noqa: E402
                  hbox, in_cheetah, ink, label, popup, rounded, run, scrolled, vbox)

DAY, MIN = dt.timedelta(days=1), dt.timedelta(minutes=1)
VIEWS = ("day", "week", "month")
FONT = "Lucida Grande,DejaVu Sans "
REMIND = ((-1, "None"), (0, "At the time"), (300, "5 minutes before"), (600, "10 minutes before"), (900, "15 minutes before"), (1800, "30 minutes before"), (3600, "1 hour before"), (7200, "2 hours before"), (86400, "1 day before"), (172800, "2 days before"))
REMIND_DAY = ((-1, "None"), (-32400, "On the day at 9:00"), (54000, "The day before at 9:00"), (140400, "2 days before at 9:00"), (604800 - 32400, "1 week before at 9:00"))
REPEAT = (("", "Never"), ("FREQ=DAILY", "Every day"), ("FREQ=WEEKLY;BYDAY=MO,TU,WE,TH,FR", "Every weekday"), ("FREQ=WEEKLY", "Every week"), ("FREQ=WEEKLY;INTERVAL=2", "Every two weeks"), ("FREQ=MONTHLY", "Every month"), ("FREQ=YEARLY", "Every year"))
SERVERS = (("Other Server", ""), ("Nextcloud", "https://your-cloud.example/remote.php/dav/"), ("Fastmail", "https://caldav.fastmail.com/"), ("iCloud", "https://caldav.icloud.com/"), ("mailbox.org", "https://dav.mailbox.org/"), ("Posteo", "https://posteo.de:8443/"))
ICS = (("Calendars", ("text/calendar", "*.ics")), ("All Files", ("*",)))


def today(): return ical.now().date()
def week_start(): w = conf.get("calendar", "week_start"); return int(w) if w in ("0", "5", "6") else first_weekday()
def begin(day): return day - DAY * ((day.weekday() - week_start()) % 7)
def at(day, minutes=0): return dt.datetime.combine(day, dt.time(), ical.local()) + minutes * MIN       # on the wall clock, also when the clocks change


def clock(t):
    if conf.get("menubar", "clock_24h"): return t.strftime("%H:%M")
    return "%d%s %s" % (t.hour % 12 or 12, ":%02d" % t.minute if t.minute else "", "am" if t.hour < 12 else "pm")


def here(t): return t.astimezone(ical.local())
def minutes(t): t = here(t); return t.hour * 60 + t.minute


def when(o):
    """The time of an event in words."""
    a, b = o.first(), o.last()
    day = lambda d: d.strftime("%a %-d %b %Y")
    if o.all_day: return day(a) if a == b else "%s – %s" % (day(a), day(b))
    s, e = here(o.start), here(o.end)
    if s.date() == e.date() or e - s < DAY and e.hour < 5: return "%s, %s" % (day(a), clock(s) if s == e else "%s – %s" % (clock(s), clock(e)))
    return "%s, %s – %s, %s" % (day(s.date()), clock(s), day(e.date()), clock(e))


def read_date(text):
    """A date as people write them, in the order of the user's own country."""
    text = text.strip()
    m = re.fullmatch(r"(\d{4})-(\d{1,2})-(\d{1,2})", text)
    try:
        if m: return dt.date(*map(int, m.groups()))
        from dateutil import parser
        first = dt.date(2001, 2, 3).strftime("%x")
        return parser.parse(text, dayfirst=first.find("3") < first.find("2") or first.startswith("03"), default=dt.datetime.combine(today(), dt.time())).date() if text else None
    except (ValueError, OverflowError): return None


def read_clock(text):
    """9, 9.30, 9:30pm, 21:00, 2130 -> minutes after midnight, or None."""
    m = re.fullmatch(r"\s*(\d{1,2})(?:[:.h ]?(\d{2}))?\s*([ap])?\.?m?\.?\s*", text.lower())
    if not m: return None
    h, n = int(m[1]), int(m[2] or 0)
    if m[3]:
        if not 1 <= h <= 12: return None
        h = h % 12 + 12 * (m[3] == "p")
    return h * 60 + n if h < 24 and n < 60 else None


# --- drawing

def rgb(color): return tuple(int(color[i:i + 2], 16) / 255 for i in (1, 3, 5)) if re.fullmatch(r"#[0-9a-fA-F]{6}", color or "") else (.12, .44, .84)
def mix(a, b, k): return tuple(x * (1 - k) + y * k for x, y in zip(a, b))
def bright(c): return .3 * c[0] + .59 * c[1] + .11 * c[2]


def shades(color, chosen):
    """(fill, text) of an event."""
    c = rgb(color)
    if chosen: c = mix(c, (0, 0, 0), .12); return c, (1, 1, 1) if bright(c) < .68 else (0, 0, 0)
    if dark(): return mix(c, (.13, .13, .14), .62), mix(c, (1, 1, 1), .72)
    return mix(c, (1, 1, 1), .76), mix(c, (0, 0, 0), .58)


class Canvas(Gtk.DrawingArea):
    """What the views have in common: writing, finding events under the pointer, the keyboard."""

    def __init__(self, win):
        super().__init__(can_focus=True)
        self.win, self.hits, self.drag, self.lays = win, [], None, {}
        E = Gdk.EventMask
        self.add_events(E.BUTTON_PRESS_MASK | E.BUTTON_RELEASE_MASK | E.POINTER_MOTION_MASK | E.SCROLL_MASK | E.SMOOTH_SCROLL_MASK | E.KEY_PRESS_MASK)
        self.set_has_tooltip(True)
        for n, f in (("draw", self.paint), ("button-press-event", self.press), ("motion-notify-event", self.motion), ("button-release-event", self.release), ("key-press-event", self.key), ("query-tooltip", self.tip),
                     ("focus-in-event", lambda *a: self.queue_draw()), ("focus-out-event", lambda *a: self.queue_draw())): self.connect(n, f)

    def write(self, cr, text, x, y, w=0, size=8, bold=False, color=None, align=0, lines=1):
        """Text in a box; returns its height."""
        k = text, w, size, bold, align, lines
        l = self.lays.get(k)
        if not l:
            if len(self.lays) > 600: self.lays.clear()
            l = self.lays[k] = self.create_pango_layout(text)
            l.set_font_description(Pango.FontDescription(FONT + ("Bold " if bold else "") + str(size)))
            if w: l.set_width(int(max(1, w) * Pango.SCALE)); l.set_ellipsize(Pango.EllipsizeMode.END); l.set_wrap(Pango.WrapMode.WORD_CHAR); l.set_height(-lines)
            t = Pango.AttrList(); t.insert(Pango.attr_insert_hyphens_new(False)); l.set_attributes(t)
            l.set_alignment((Pango.Alignment.LEFT, Pango.Alignment.CENTER, Pango.Alignment.RIGHT)[align])
        cr.set_source_rgb(*(color or ink())); cr.move_to(x, y); PangoCairo.show_layout(cr, l); cr.new_path()
        return l.get_pixel_size()[1]

    def paint(self, w, cr):
        self.hits = []
        self.W, self.H = self.get_allocated_width(), self.get_allocated_height()
        self.line, self.paper, self.faint = ((.30, .30, .32), (.13, .13, .14), (.55, .55, .58)) if dark() else ((.80, .82, .85), (1, 1, 1), (.52, .54, .58))
        cr.set_source_rgb(*self.paper); cr.paint(); cr.set_line_width(1)
        self.draw(cr)
        return False

    def block(self, cr, o, x, y, w, h, text, left=True, right=True, size=7.5):
        """An event as a coloured box; open at a side where it goes on."""
        sel = self.win.is_chosen(o); fill, col = shades(o.calendar.color, sel)
        cr.save(); cr.rectangle(x, y, w, h); cr.clip()
        rounded(cr, x - (0 if left else 8), y, w + (0 if left else 8) + (0 if right else 8), h, min(4, h / 2)); cr.set_source_rgb(*fill); cr.fill()
        if left and not sel: cr.rectangle(x, y, 3, h); cr.set_source_rgb(*rgb(o.calendar.color)); cr.fill()
        n = max(1, int((h - 2) // (size * 1.75)))
        self.write(cr, text, x + 6, y + (1 if h > 17 else (h - size * 1.75) / 2), w - 8, size, False, col, lines=n)
        cr.restore(); self.hits.append((x, y, w, h, o))

    def hit(self, x, y): return next((h for h in reversed(self.hits) if h[0] <= x < h[0] + h[2] and h[1] <= y < h[1] + h[3]), None)

    def tip(self, w, x, y, kb, t):
        h = None if self.drag else self.hit(x, y)
        if not h or not isinstance(h[4], ical.Occ): return False
        o = h[4]; place = o.comp.text("LOCATION")
        t.set_text("%s\n%s%s" % (o.title, when(o), "\n" + place if place else ""))
        return True

    def key(self, w, e):
        k, w = e.keyval, self.win
        if e.state & (Gdk.ModifierType.CONTROL_MASK | Gdk.ModifierType.MOD1_MASK | Gdk.ModifierType.SUPER_MASK): return False
        if k == Gdk.KEY_Escape and self.drag: self.drag = None; self.queue_draw(); return True
        step = {Gdk.KEY_Left: -1, Gdk.KEY_Right: 1, Gdk.KEY_Up: -7, Gdk.KEY_Down: 7}.get(k)
        if step:
            if abs(step) == 7 and w.kind != "month": w.next_event(1 if step > 0 else -1)
            else: w.choose(None); w.go(w.day + step * DAY)
        elif k in (Gdk.KEY_Page_Up, Gdk.KEY_Page_Down): w.turn(1 if k == Gdk.KEY_Page_Down else -1)
        elif k == Gdk.KEY_Home: w.act_today()
        elif k in (Gdk.KEY_plus, Gdk.KEY_minus): w.next_event(1 if k == Gdk.KEY_plus else -1)
        elif k in (Gdk.KEY_Delete, Gdk.KEY_BackSpace) and w.chosen: w.act_delete()
        elif k in (Gdk.KEY_Return, Gdk.KEY_KP_Enter): w.act_info() if w.chosen else w.act_new()
        else: return False
        return True

    def press(self, w, e):
        self.grab_focus()
        h = self.hit(e.x, e.y); o = h[4] if h else None
        if isinstance(o, dt.date): self.win.show_day(o); return True          # “3 more”
        if e.button == 3: return self.win.context(self, o, self.moment(e.x, e.y), e)
        if e.button != 1: return False
        self.win.choose(o)
        if e.type == Gdk.EventType.DOUBLE_BUTTON_PRESS:
            self.drag = None
            if o: self.win.act_info()
            else: self.create(e.x, e.y)
        elif e.type == Gdk.EventType.BUTTON_PRESS: self.grab_at(e, h, o)
        return True

    def motion(self, w, e):
        d = self.drag
        if d and not d.get("on") and max(abs(e.x - d["x"]), abs(e.y - d["y"])) > 5: d["on"] = True
        if d and d.get("on"): self.drag_to(e.x, e.y); self.queue_draw()
        elif not d: self.hover(e.x, e.y)
        return bool(d)

    def hover(self, x, y): pass
    def moment(self, x, y): return None


class Month(Canvas):
    TOP, ROW = 20, 16

    def span(self):
        a = begin(self.win.day.replace(day=1)); last = (self.win.day.replace(day=28) + 4 * DAY).replace(day=1) - DAY
        self.weeks = (begin(last) - a).days // 7 + 1
        return a, a + self.weeks * 7 * DAY

    def cell(self, i): c, r = i % 7, i // 7; x, y = round(c * self.W / 7), self.TOP + round(r * (self.H - self.TOP) / self.weeks); return x, y, round((c + 1) * self.W / 7) - x, self.TOP + round((r + 1) * (self.H - self.TOP) / self.weeks) - y
    def day_at(self, x, y): a, _ = self.span(); return a + (min(6, max(0, int(x * 7 / self.W))) + 7 * min(self.weeks - 1, max(0, int((y - self.TOP) * self.weeks / (self.H - self.TOP))))) * DAY

    def draw(self, cr):
        a, b = self.span(); month, now, win = self.win.day.month, today(), self.win
        for i in range(7): self.write(cr, (a + i * DAY).strftime("%A" if self.W > 620 else "%a"), i * self.W / 7, 4, self.W / 7, 8, True, self.faint, 1)
        for i in range(self.weeks * 7):
            d = a + i * DAY; x, y, w, h = self.cell(i)
            if d.month != month or d == win.day or d.weekday() > 4:
                cr.rectangle(x, y, w, h)
                cr.set_source_rgb(*(mix(self.paper, accent_rgb(), .16) if d == win.day else mix(self.paper, (.5, .52, .56), .13 if d.month != month else .05))); cr.fill()
            s = str(d.day) if d.day > 1 else d.strftime("%-d %b")
            if d == now:
                cr.new_path(); rounded(cr, x + w - 23, y + 2, 20, 15, 7); cr.set_source_rgb(*accent_rgb()); cr.fill(); self.write(cr, str(d.day), x + w - 23, y + 2.5, 20, 8, True, (1, 1, 1), 1)
            else: self.write(cr, s, x, y + 2, w - 6, 8, False, self.faint if d.month != month else None, 2)
        cr.set_source_rgb(*self.line)
        for i in range(1, 7): x = round(i * self.W / 7) + .5; cr.move_to(x, self.TOP); cr.line_to(x, self.H)
        for r in range(self.weeks): y = self.cell(r * 7)[1] + .5; cr.move_to(0, y); cr.line_to(self.W, y)
        cr.stroke()
        occs = win.occurrences(a, b)
        for r in range(self.weeks): self.week(cr, a + r * 7 * DAY, r, [o for o in occs if o.first() < a + (r + 1) * 7 * DAY and o.last() >= a + r * 7 * DAY])
        d = self.drag
        if d and d.get("on"): x, y, w, h = self.cell((d["day"] - a).days); cr.rectangle(x + 1.5, y + 1.5, w - 2, h - 2); cr.set_source_rgb(*accent_rgb()); cr.set_line_width(2); cr.stroke()
        elif self.has_focus() and not win.chosen: x, y, w, h = self.cell((win.day - a).days); cr.rectangle(x + 1.5, y + 1.5, w - 2, h - 2); cr.set_source_rgba(*accent_rgb(), .55); cr.stroke()

    def week(self, cr, first, r, occs):
        lanes = [[] for _ in range(7)]                                # per day: the event in each lane
        long = lambda o: o.all_day or o.end - o.start >= DAY           # a late evening belongs to the day it began
        for o in sorted((o for o in occs if long(o) or o.first() >= first), key=lambda o: (not long(o), max(o.first(), first), -(o.last() - o.first()).days if long(o) else 0, o.sort())):
            a, b = max(0, (o.first() - first).days), min(6, ((o.last() if long(o) else o.first()) - first).days)
            n = next(n for n in range(999) if all(len(lanes[c]) <= n or lanes[c][n] is None for c in range(a, b + 1)))
            for c in range(a, b + 1): lanes[c] += [None] * (n + 1 - len(lanes[c])); lanes[c][n] = o
        room = max(0, int((self.cell(r * 7)[3] - 19) // self.ROW))
        for c in range(7):
            x, y, w, h = self.cell(r * 7 + c); y += 18
            keep = room if len(lanes[c]) <= room else room - 1
            for n, o in enumerate(lanes[c][:max(0, keep)]):
                if o is None: continue
                if not long(o): self.short(cr, o, x + 2, y + n * self.ROW, w - 4)
                elif c == 0 or lanes[c - 1][n:n + 1] != [o] or n >= (room if len(lanes[c - 1]) <= room else room - 1):          # draw it whole, from where it can first be seen
                    e = c
                    while e < 6 and lanes[e + 1][n:n + 1] == [o] and n < (room if len(lanes[e + 1]) <= room else room - 1): e += 1
                    x2, _, w2, _ = self.cell(r * 7 + e)
                    s = first + c * DAY; self.block(cr, o, x + 2, y + n * self.ROW, x2 + w2 - x - 4, self.ROW - 2, (clock(here(o.start)) + "  " if not o.all_day and s == o.first() else "") + o.title, s <= o.first(), first + e * DAY >= o.last())
            more = sum(1 for o in lanes[c][max(0, keep):] if o)
            if more and keep >= 0: self.write(cr, "%d more…" % more, x + 6, y + keep * self.ROW, w - 8, 7.5, False, self.faint); self.hits.append((x, y + keep * self.ROW, w, self.ROW, first + c * DAY))

    def short(self, cr, o, x, y, w):
        sel = self.win.is_chosen(o); c = rgb(o.calendar.color)
        if sel: rounded(cr, x, y, w, self.ROW - 2, 4); cr.set_source_rgb(*shades(o.calendar.color, True)[0]); cr.fill()
        cr.arc(x + 6, y + 7, 3, 0, 7); cr.set_source_rgb(*((1, 1, 1) if sel else c)); cr.fill()
        t = clock(here(o.start)); n = 0
        col = shades(o.calendar.color, True)[1] if sel else None
        if w > 95: n = 36 if len(t) < 6 else 50; self.write(cr, t, x + 12, y, n + 6, 7.5, False, col or self.faint)
        self.write(cr, o.title, x + 12 + n, y, w - 14 - n, 7.5, False, col); self.hits.append((x, y, w, self.ROW - 2, o))

    def grab_at(self, e, h, o):
        d = self.day_at(e.x, e.y)
        if not o: self.win.go(d)
        elif o.calendar.editable: self.drag = dict(x=e.x, y=e.y, occ=o, day=d, first=d)

    def drag_to(self, x, y): self.drag["day"] = self.day_at(x, y)

    def release(self, w, e):
        d, self.drag = self.drag, None
        if d and d.get("on"):
            n = d["day"] - d["first"]; o = d["occ"]; self.queue_draw()
            if n: self.win.change(o, o.start + n, o.end + n)
        return True

    def create(self, x, y): self.win.new_event(self.day_at(x, y))
    def moment(self, x, y): return self.day_at(x, y), None


class Hours(Canvas):
    """The hours of a day or of seven, under their heads."""
    LEFT = 48

    def __init__(self, win, head): super().__init__(win); self.head = head; self.hour = 44; self.set_size_request(-1, 24 * self.hour + 1)
    @property
    def n(self): return 1 if self.win.kind == "day" else 7
    def span(self): a = self.win.day if self.n == 1 else begin(self.win.day); return a, a + self.n * DAY
    def col(self, i): w = (self.W - self.LEFT) / self.n; x = round(self.LEFT + i * w); return x, round(self.LEFT + (i + 1) * w) - x
    def day_at(self, x): return self.span()[0] + min(self.n - 1, max(0, int((x - self.LEFT) * self.n / (self.W - self.LEFT)))) * DAY
    def minute(self, y, step=15): return min(1440, max(0, round(y * 60 / self.hour / step) * step))
    def long(self, o): return o.all_day or o.end - o.start >= DAY

    def draw(self, cr):
        a, b = self.span(); now = ical.now()
        for i in range(self.n):
            x, w = self.col(i); d = a + i * DAY
            if d.weekday() > 4 or d == now.date() and self.n > 1: cr.rectangle(x, 0, w, self.H); cr.set_source_rgb(*(mix(self.paper, accent_rgb(), .07) if d == now.date() else mix(self.paper, (.5, .52, .56), .06))); cr.fill()
        early = conf.get("calendar", "day_start") * self.hour
        cr.rectangle(self.LEFT, 0, self.W, early); cr.rectangle(self.LEFT, 18 * self.hour, self.W, 6 * self.hour); cr.set_source_rgba(.5, .52, .56, .07); cr.fill()
        for h in range(24):
            y = h * self.hour + .5
            cr.set_source_rgb(*self.line); cr.move_to(self.LEFT - 5, y); cr.line_to(self.W, y); cr.stroke()
            cr.set_source_rgba(*self.line, .5); cr.move_to(self.LEFT, y + self.hour / 2); cr.line_to(self.W, y + self.hour / 2); cr.stroke()
            if h: self.write(cr, clock(at(a, h * 60)), 0, y - 7, self.LEFT - 8, 7.5, False, self.faint, 2)
        cr.set_source_rgb(*self.line)
        for i in range(self.n): x = self.col(i)[0] + .5; cr.move_to(x, 0); cr.line_to(x, self.H)
        cr.stroke()
        moving = self.drag["occ"] if self.drag and self.drag.get("on") and self.drag["occ"] else None
        for i in range(self.n): self.day(cr, a + i * DAY, i, moving)
        if a <= now.date() < b:
            x, w = self.col((now.date() - a).days); y = minutes(now) * self.hour / 60 + .5
            cr.set_source_rgb(.85, .16, .12); cr.move_to(x, y); cr.line_to(x + w, y); cr.set_line_width(1.5); cr.stroke(); cr.arc(x, y, 3.5, 0, 7); cr.fill(); cr.set_line_width(1)
        d = self.drag
        if d and d.get("on"):
            c = rgb(moving.calendar.color if moving else (self.win.default_calendar() or self.win.store.calendars[0]).color)
            s, e = d["start"], d["end"]
            for i in range(self.n):
                day = a + i * DAY; t0, t1 = max(s, at(day)), min(e, at(day + DAY))
                if t0 >= t1: continue
                x, w = self.col(i); y0, y1 = (((t.replace(tzinfo=None) - dt.datetime.combine(day, dt.time())).total_seconds() / 3600 * self.hour) for t in (t0, t1))
                rounded(cr, x + 1.5, y0 + .5, w - 4, max(12, y1 - y0) - 1, 5); cr.set_source_rgba(*c, .35); cr.fill_preserve(); cr.set_source_rgb(*c); cr.stroke()
                self.write(cr, "%s – %s" % (clock(s), clock(e)), x + 6, y0 + 2, w - 8, 7.5, True)

    def day(self, cr, day, i, moving):
        lo, hi = at(day), at(day + DAY); x, w = self.col(i); w -= 6
        rows = [(max(o.start, lo), min(o.end, hi), o) for o in self.win.occurrences(*self.span()) if not self.long(o) and o.start < hi and (o.end > lo or o.start == o.end >= lo)]
        m = lambda t: 1440 if t >= hi else minutes(t) if t > lo else 0
        spans = [(m(s), max(m(e), min(1440, m(s) + 25)), o) for s, e, o in rows]
        groups, end = [], -1
        for s in sorted(spans, key=lambda s: (s[0], -s[1])):
            if s[0] >= end: groups.append([])
            groups[-1].append(s); end = max(end, s[1])
        for g in groups:                                              # side by side where they meet
            cols, put = [], []
            for s, e, o in g:
                n = next((n for n, c in enumerate(cols) if c <= s), len(cols))
                if n == len(cols): cols.append(0)
                cols[n] = e; put.append((s, e, o, n))
            for s, e, o, n in put:
                if o is moving: continue
                y0, y1 = s * self.hour / 60, e * self.hour / 60; k = (w / len(cols))
                t = o.title if y1 - y0 < 28 else "%s\n%s%s" % (o.title, clock(here(o.start)) + (" – " + clock(here(o.end)) if k > 90 else ""), "\n" + o.comp.text("LOCATION") if o.comp.text("LOCATION") and y1 - y0 > 45 else "")
                self.block(cr, o, x + 1 + round(n * k), round(y0) + 1, round(k) - 1, max(12, round(y1 - y0) - 2), t, o.start >= lo, True, 8 if k > 60 else 7)

    def edge(self, h, y): return h and isinstance(h[4], ical.Occ) and h[4].calendar.editable and y > h[1] + h[3] - 6
    def hover(self, x, y): self.get_window().set_cursor(Gdk.Cursor.new_from_name(self.get_display(), "ns-resize") if self.edge(self.hit(x, y), y) else None)

    def grab_at(self, e, h, o):
        d, m = self.day_at(e.x), self.minute(e.y)
        self.win.go(d, scroll=False)
        if o and not o.calendar.editable: return
        self.drag = dict(x=e.x, y=e.y, occ=o, how="end" if self.edge(h, e.y) else "move" if o else "new", day=d, m=self.minute(e.y, 30 if not o else 15), start=o and here(o.start), end=o and here(o.end))

    def drag_to(self, x, y):
        d = self.drag; m, day = self.minute(y), self.day_at(x); o = d["occ"]
        if d["how"] == "new": a, b = sorted((d["m"], m)); d["start"], d["end"] = at(d["day"], a), at(d["day"], max(b, a + 15))
        elif d["how"] == "end": d["end"] = max(here(o.start) + 15 * MIN, at(day, m))
        else: n = (day - d["day"]) + (m - d["m"]) * MIN; d["start"], d["end"] = here(o.start) + n, here(o.end) + n

    def release(self, w, e):
        d, self.drag = self.drag, None
        if d and d.get("on"):
            self.queue_draw(); o = d["occ"]
            if not o: self.win.new_event(d["start"], d["end"])
            elif (d["start"], d["end"]) != (o.start, o.end): self.win.change(o, d["start"], d["end"])
        return True

    def create(self, x, y): t = at(self.day_at(x), int(y / self.hour * 2) * 30); self.win.new_event(t, t + 60 * MIN)
    def moment(self, x, y): return self.day_at(x), int(y / self.hour * 2) * 30


class Heads(Canvas):
    """The names of the days, and what lasts all day."""
    ROW, MOST = 17, 6

    def draw(self, cr):
        hs = self.win.hours; a, b = hs.span(); n = hs.n; self.lanes(); L = hs.LEFT
        wide = self.W - self.get_toplevel().bar_width()
        col = lambda i: (round(L + i * (wide - L) / n), round(L + (i + 1) * (wide - L) / n) - round(L + i * (wide - L) / n))
        self.col = col
        for i in range(n):
            d = a + i * DAY; x, w = col(i); on = d == today()
            if d == self.win.day and n > 1: cr.rectangle(x, 0, w, 20); cr.set_source_rgb(*mix(self.paper, accent_rgb(), .16)); cr.fill()
            self.write(cr, d.strftime("%A, %-d %B" if n == 1 else "%a %-d" if w < 110 else "%A %-d"), x, 4, w, 8.5, on or n == 1, accent_rgb() if on and not dark() else (.55, .75, 1) if on else None, 1)
        cr.set_source_rgb(*self.line)
        for i in range(n): cr.move_to(col(i)[0] + .5, 20); cr.line_to(col(i)[0] + .5, self.H)
        cr.move_to(0, 20.5); cr.line_to(self.W, 20.5); cr.move_to(0, self.H - .5); cr.line_to(self.W, self.H - .5); cr.stroke()
        self.write(cr, "all day", 0, 23, L - 8, 7, False, self.faint, 2)
        for o, lane, c, e in self.placed:
            if lane >= self.MOST: continue
            x, _ = col(c); x2, w2 = col(e)
            self.block(cr, o, x + 2, 23 + lane * self.ROW, x2 + w2 - x - 4, self.ROW - 2, o.title, a + c * DAY <= o.first(), a + e * DAY >= o.last())

    def lanes(self):
        hs = self.win.hours; a, b = hs.span(); ends, self.placed = [], []
        for o in sorted((o for o in self.win.occurrences(a, b) if hs.long(o)), key=lambda o: (o.first(), -(o.last() - o.first()).days, o.sort())):
            c, e = max(0, (o.first() - a).days), min(hs.n - 1, (o.last() - a).days)
            k = next((k for k, x in enumerate(ends) if x < c), len(ends))
            if k == len(ends): ends.append(0)
            ends[k] = e; self.placed.append((o, k, c, e))
        self.set_size_request(-1, 25 + max(1, min(self.MOST, len(ends))) * self.ROW)

    def day_at(self, x): hs = self.win.hours; a, _ = hs.span(); return a + next((i for i in range(hs.n) if x < sum(self.col(i))), hs.n - 1) * DAY

    def grab_at(self, e, h, o):
        d = self.day_at(e.x)
        if e.y < 21 and self.win.kind == "week": self.win.go(d); return
        self.win.go(d, scroll=False)
        if o and o.calendar.editable: self.drag = dict(x=e.x, y=e.y, occ=o, day=d)

    def drag_to(self, x, y): self.drag["to"] = self.day_at(x)

    def release(self, w, e):
        d, self.drag = self.drag, None
        n = d["to"] - d["day"] if d and d.get("on") else None
        if n: self.win.change(d["occ"], d["occ"].start + n, d["occ"].end + n)
        return True

    def create(self, x, y): self.win.show_day(self.day_at(x)) if y < 21 else self.win.new_event(self.day_at(x))
    def moment(self, x, y): return self.day_at(x), None


class Small(Gtk.DrawingArea):
    """A month to pick a day from."""

    def __init__(self, day, pick, busy=None):
        super().__init__()
        self.month, self.day, self.pick, self.busy = day.replace(day=1), day, pick, busy
        self.set_size_request(168, 142); self.add_events(Gdk.EventMask.BUTTON_PRESS_MASK | Gdk.EventMask.SCROLL_MASK)
        self.connect("draw", self.draw); self.connect("button-press-event", self.press); self.connect("scroll-event", lambda w, e: self.turn({Gdk.ScrollDirection.UP: -1, Gdk.ScrollDirection.DOWN: 1}.get(e.direction, 0)) or True)

    def show_day(self, d): self.day, self.month = d, d.replace(day=1); self.queue_draw()
    def turn(self, n): self.month = (self.month.replace(day=15) + n * 30 * DAY).replace(day=1); self.queue_draw()

    def draw(self, w, cr):
        self.W = W = self.get_allocated_width(); k = W / 7; a = begin(self.month); now = today(); gray = (.6, .6, .63) if dark() else (.5, .52, .56)

        def put(s, x, y, color, bold=False):
            l = self.create_pango_layout(s); l.set_font_description(Pango.FontDescription(FONT + ("Bold " if bold else "") + "8")); cr.set_source_rgb(*color); cr.move_to(x - l.get_pixel_size()[0] / 2, y); PangoCairo.show_layout(cr, l); cr.new_path()
        put(self.month.strftime("%B %Y"), W / 2, 2, ink(), True)
        cr.set_source_rgb(*gray)
        for x, s in ((12, -1), (W - 12, 1)): cr.move_to(x + 3.5 * s, 9); cr.line_to(x - 3 * s, 5); cr.line_to(x - 3 * s, 13); cr.close_path(); cr.fill()
        marks = self.busy(a, a + 42 * DAY) if self.busy else ()
        for i in range(7): put((a + i * DAY).strftime("%a")[:2], (i + .5) * k, 20, gray)
        for i in range(42):
            d = a + i * DAY; x, y = (i % 7 + .5) * k, 36 + i // 7 * 17
            if d == self.day: rounded(cr, x - 10, y - 1, 20, 16, 7); cr.set_source_rgb(*accent_rgb()); cr.fill()
            elif d == now: rounded(cr, x - 9.5, y - .5, 19, 15, 7); cr.set_source_rgb(*accent_rgb()); cr.set_line_width(1); cr.stroke()
            put(str(d.day), x, y, (1, 1, 1) if d == self.day else ink() if d.month == self.month.month else gray, d in marks)

    def press(self, w, e):
        if e.y < 18: self.turn(-1 if e.x < 30 else 1 if e.x > self.W - 30 else 0)
        elif e.y > 35: self.pick(begin(self.month) + (min(6, int(e.x * 7 / self.W)) + 7 * min(5, int((e.y - 35) // 17))) * DAY)
        return True


class Switch(Gtk.DrawingArea):
    """Day, Week, Month in one control."""

    def __init__(self, win):
        super().__init__(valign=Gtk.Align.CENTER); self.win, self.down = win, None
        self.set_size_request(168, 24); self.add_events(Gdk.EventMask.BUTTON_PRESS_MASK | Gdk.EventMask.BUTTON_RELEASE_MASK)
        self.connect("draw", self.draw); self.connect("button-press-event", lambda w, e: self.hold(int(e.x // 56))); self.connect("button-release-event", self.up)

    def hold(self, k): self.down = k; self.queue_draw(); return True

    def up(self, w, e):
        k = self.down; self.hold(None)
        if k == int(e.x // 56) and 0 <= k < 3: self.win.set_view(VIEWS[k])
        return True

    def draw(self, w, cr):
        rounded(cr, .5, .5, 167, 22, 4); path = cr.copy_path(); cr.save(); cr.clip()
        for k, name in enumerate(VIEWS):
            on = self.win.kind == name or self.down == k
            a, b, c = (((.62, .66, .73), (.45, .50, .58), (.78, .82, .87)) if accent() == "graphite" else ((.55, .75, .97), (.25, .52, .90), (.65, .90, 1))) if on else ((.44, .44, .46), (.29, .29, .31), (.38, .38, .40)) if dark() else ((1, 1, 1), (.90, .90, .91), (.98, .98, .98))
            g = cairo.LinearGradient(0, 0, 0, 23)
            for o, col in ((0, a), (.5, b), (1, c)): g.add_color_stop_rgb(o, *col)
            cr.rectangle(k * 56, 0, 56, 24); cr.set_source(g); cr.fill()
            l = self.create_pango_layout(name.capitalize()); l.set_font_description(Pango.FontDescription(FONT + "9"))
            cr.set_source_rgb(*((.05, .1, .25) if on else ink())); tw, th = l.get_pixel_size(); cr.move_to(k * 56 + (56 - tw) / 2, (23 - th) / 2); PangoCairo.show_layout(cr, l)
        cr.restore(); cr.set_line_width(1); cr.set_source_rgba(.35, .35, .4, .9)
        for k in (1, 2): cr.move_to(k * 56 + .5, 1); cr.line_to(k * 56 + .5, 23); cr.stroke()
        cr.append_path(path); cr.stroke()


# --- the sheet for one event

class DateField(Gtk.Entry):
    def __init__(self, day, changed=None):
        super().__init__(width_chars=14, activates_default=True)
        self.set_icon_from_icon_name(Gtk.EntryIconPosition.SECONDARY, "pan-down-symbolic"); self.connect("icon-press", lambda *a: self.open()); self.connect("focus-out-event", lambda *a: self.set_day(self.day() or self.last) and False)
        self.told, self.last = changed, day; self.set_day(day)

    def day(self): return read_date(self.get_text())

    def set_day(self, d):
        old, self.last = self.last, d; self.set_text(d.strftime("%x"))
        if d != old and self.told: self.told(old, d)

    def open(self):
        p = Gtk.Popover(relative_to=self); m = Small(self.day() or self.last, lambda d: (self.set_day(d), p.popdown())); m.set_margin_top(8); m.set_margin_bottom(8); m.set_margin_start(8); m.set_margin_end(8); p.add(m); m.show(); p.popup()


class TimeField(Gtk.Entry):
    def __init__(self, m, changed=None):
        super().__init__(width_chars=8, activates_default=True); self.told, self.last = changed, m; self.set_minutes(m)
        self.connect("focus-out-event", lambda *a: self.set_minutes(self.minutes() if self.minutes() is not None else self.last) and False)

    def minutes(self): return read_clock(self.get_text())

    def set_minutes(self, m):
        old, self.last = self.last, m; self.set_text(clock(dt.datetime(2000, 1, 1) + m * MIN))
        if m != old and self.told: self.told(old, m)


def combo(pairs, active=None):
    c = Gtk.ComboBoxText()
    for k, t in pairs: c.append(str(k), t)
    if active is not None: c.set_active_id(str(active))
    return c


class Sheet(Gtk.Dialog):
    """A new event, or one to look at and change."""

    def __init__(self, win, occ=None, start=None, end=None):
        super().__init__(transient_for=win, modal=True, title="Event" if occ else "New Event", resizable=False)
        self.win, self.occ = win, occ; self.may = not occ or occ.calendar.editable
        s, e = (occ.start, occ.end) if occ else (start, end); self.all_day = ical.is_day(s)
        c = occ.comp if occ else None; txt = lambda n: c.text(n) if c else ""
        f = lambda t, d: d if self.all_day else here(t).date()
        cals = [x for x in win.store.calendars if x.editable] if self.may else [occ.calendar]
        now = min(1410, (minutes(ical.now()) // 60 + 1) * 60)
        self.title, self.place, self.link = (Gtk.Entry(text=txt(n), activates_default=True, hexpand=True) for n in ("SUMMARY", "LOCATION", "URL"))
        self.title.set_placeholder_text("New Event")
        self.whole = Gtk.CheckButton(label="All day", active=self.all_day)
        self.d1, self.d2 = DateField(f(s, s), self.follow), DateField(f(e, max(s, e - DAY)) if self.all_day else here(e).date())
        self.t1, self.t2 = TimeField(now if self.all_day else minutes(s), self.follow_time), TimeField(min(1439, now + 60) if self.all_day else minutes(e))
        self.cal = combo([(x.id, x.name) for x in cals], (occ.calendar if occ else win.default_calendar()).id)
        m = occ.res.master if occ else None; self.rule = m.get("RRULE").value if m and m.get("RRULE") else ""
        base, self.count, self.until = self.take_apart(self.rule)
        odd = base not in dict(REPEAT)
        self.repeat = combo(REPEAT + (((base, "Custom"),) if odd else ()), base)
        self.ends = combo((("never", "Never"), ("count", "After"), ("until", "On")), "count" if self.count else "until" if self.until else "never")
        self.times = Gtk.SpinButton.new_with_range(1, 999, 1); self.times.set_value(self.count or 10); self.stop = DateField(self.until or self.d1.last + 90 * DAY)
        al = ical.alarms(c) if c else []; self.alarm0 = al[0] if al else -1; self.many = len(al) > 1
        if not occ: self.alarm0 = conf.get("calendar", "reminder") if not self.all_day else -1
        self.alarm = Gtk.ComboBoxText(); self.fill_alarm()
        self.notes = Gtk.TextView(wrap_mode=Gtk.WrapMode.WORD_CHAR, accepts_tab=False, left_margin=4, right_margin=4, top_margin=3, bottom_margin=3); self.notes.get_buffer().set_text(txt("DESCRIPTION"))
        sc = scrolled(self.notes, Gtk.PolicyType.NEVER, frame=True); sc.set_size_request(320, 74)
        g = Gtk.Grid(row_spacing=8, column_spacing=8, border_width=18); g.set_margin_bottom(0)
        self.tail = hbox(label("Ends:"), self.ends, self.times, self.times_word(), self.stop, spacing=6)
        rows = (("Title:", self.title), ("Location:", self.place), ("", self.whole), ("From:", hbox(self.d1, self.t1)), ("To:", hbox(self.d2, self.t2)), ("Repeats:", hbox(self.repeat, spacing=10)), ("", self.tail), ("Calendar:", hbox(self.cal)), ("Reminder:", hbox(self.alarm)), ("Link:", self.link), ("Notes:", sc))
        for n, (t, w) in enumerate(rows):
            l = label(t, x=1); l.set_valign(Gtk.Align.START if w is sc else Gtk.Align.CENTER); g.attach(l, 0, n, 1, 1); g.attach(w, 1, n, 1, 1)
            if not self.may: w.set_sensitive(w is sc or w is self.link); self.notes.set_editable(False); self.link.set_editable(False)
        self.get_content_area().pack_start(g, True, True, 0)
        who = [p for p in c.all("ATTENDEE")] if c else []
        if who:
            names = [(p.params.get("CN") or [p.value.split(":", 1)[-1]])[0] for p in who]
            g.attach(label("Invited:", x=1, valign=Gtk.Align.START), 0, len(rows), 1, 1); g.attach(label(", ".join(names[:12]) + ("…" if len(names) > 12 else ""), "aqua-small", wrap=True, max_width_chars=44), 1, len(rows), 1, 1)
        if occ and self.may:
            d = self.add_button("Delete…" if occ.res.repeats else "Delete", 1); d.get_parent().set_child_secondary(d, True)
        if self.may: self.add_button("Cancel", Gtk.ResponseType.CANCEL)
        ok = self.add_button("OK", Gtk.ResponseType.OK); ok.get_style_context().add_class("default"); self.set_default_response(Gtk.ResponseType.OK)
        ok.get_parent().set_border_width(12)
        self.whole.connect("toggled", self.whole_day); self.repeat.connect("changed", lambda *a: self.look()); self.ends.connect("changed", lambda *a: self.look())
        self.connect("response", self.done); self.show_all(); self.look(); self.title.grab_focus()

    def times_word(self): self.word = label("times"); return self.word

    @staticmethod
    def take_apart(rule):
        """(the rule without its end, count, last day)"""
        parts = [p for p in rule.split(";") if p]; get = lambda k: next((p.split("=", 1)[1] for p in parts if p.upper().startswith(k + "=")), None)
        n, u = get("COUNT"), get("UNTIL")
        try: u = u and ical.read_time(u); u = u and (u if ical.is_day(u) else here(u).date())
        except ical.Bad: u = None
        base = ";".join(p for p in parts if not p.upper().startswith(("COUNT=", "UNTIL=", "WKST=")) and p.upper() != "INTERVAL=1")
        return base, int(n) if n and n.isdigit() else 0, u

    def look(self):
        on, e = bool(self.repeat.get_active_id()), self.ends.get_active_id()
        self.tail.set_visible(on); self.times.set_visible(e == "count"); self.word.set_visible(e == "count"); self.stop.set_visible(e == "until")
        for t in (self.t1, self.t2): t.set_visible(not self.whole.get_active())

    def fill_alarm(self):
        rows = list(REMIND_DAY if self.all_day else REMIND); a = self.alarm0
        if a not in dict(rows): rows.append((a, "Custom"))
        if self.many: rows.append(("keep", "Several")); a = "keep"
        self.alarm.remove_all()
        for k, t in rows: self.alarm.append(str(k), t)
        self.alarm.set_active_id(str(a))

    def whole_day(self, b): self.all_day = b.get_active(); self.alarm0, self.many = -1, False; self.fill_alarm(); self.look()
    def follow(self, old, new): self.d2.set_day(self.d2.last + (new - old))

    def follow_time(self, old, new):
        t = dt.datetime.combine(self.d2.last, dt.time()) + (self.t2.last + new - old) * MIN
        self.t2.set_minutes(t.hour * 60 + t.minute); self.d2.set_day(t.date())

    def rule_now(self):
        base = self.repeat.get_active_id() or ""
        e = self.ends.get_active_id()
        if (base, self.times.get_value_as_int() if e == "count" else 0, (self.stop.day() or self.stop.last) if e == "until" else None) == self.take_apart(self.rule): return self.rule       # untouched, so exactly as it was
        if not base: return ""
        if e == "count": return base + ";COUNT=%d" % self.times.get_value_as_int()
        if e == "until": d = self.stop.day() or self.stop.last; return base + ";UNTIL=" + (d.strftime("%Y%m%d") if self.whole.get_active() else at(d, 1439).astimezone(ical.UTC).strftime("%Y%m%dT%H%M%SZ"))
        return base

    def done(self, dlg, r):
        if r == 1: o = self.occ; self.destroy(); return self.win.delete(o)
        if r != Gtk.ResponseType.OK or not self.may: return self.destroy()
        d1, d2, m1, m2 = self.d1.day(), self.d2.day(), self.t1.minutes(), self.t2.minutes()
        whole = self.whole.get_active()
        bad = "The date" if not d1 or not d2 else "The time" if not whole and None in (m1, m2) else None
        if bad: alert(self, bad + " could not be understood.", "Write dates like %s and times like %s." % (today().strftime("%x"), clock(dt.datetime(2000, 1, 1, 14, 30)))); return
        s, e = (d1, d2 + DAY) if whole else (at(d1, m1), at(d2, m2))
        if e < s or whole and e <= s: alert(self, "The event ends before it begins."); return
        b = self.notes.get_buffer(); a = self.alarm.get_active_id()
        want = dict(SUMMARY=self.title.get_text().strip(), LOCATION=self.place.get_text().strip(), URL=self.link.get_text().strip(), DESCRIPTION=b.get_text(*b.get_bounds(), True).rstrip())
        cal = next(c for c in self.win.store.calendars if c.id == self.cal.get_active_id()); rule = self.rule_now(); alarm = "keep" if a == "keep" else int(a)
        self.hide(); self.win.save(self.occ, cal, s, e, want, rule, alarm); self.destroy()


# --- the window

class Tick(Gtk.DrawingArea):
    """A check box in a calendar's colour."""
    def __init__(self, cal): super().__init__(valign=Gtk.Align.CENTER); self.cal = cal; self.set_size_request(15, 15); self.connect("draw", self.draw)

    def draw(self, w, cr):
        c = rgb(self.cal.color); rounded(cr, 1.5, 1.5, 12, 12, 3)
        cr.set_source_rgb(*(c if self.cal.shown else (.2, .2, .21) if dark() else (1, 1, 1))); cr.fill_preserve(); cr.set_line_width(1); cr.set_source_rgb(*mix(c, (0, 0, 0), .25)); cr.stroke()
        if self.cal.shown: cr.set_line_width(2); cr.set_source_rgb(1, 1, 1); cr.move_to(4.2, 7.6); cr.line_to(6.6, 10.2); cr.line_to(11, 4.8); cr.stroke()


class Main(Window):
    def __init__(self, app):
        super().__init__(app, "Calendar", 900, 620)
        self.store, self.kind, self.day, self.chosen, self.undone, self.redone, self.clip, self.selected = app.store, conf.get("calendar", "view"), today(), None, [], [], None, None
        if self.kind not in VIEWS: self.kind = "month"
        a = Gio.SimpleAction.new_stateful("view", GLib.VariantType("s"), GLib.Variant("s", self.kind)); a.connect("activate", lambda a, v: self.set_view(v.get_string())); self.add_action(a)
        t = self.add_toolbar(); t.set_name("calendar-bar")
        t.add_widget(hbox(button("◀", lambda: self.turn(-1)), button("Today", self.act_today), button("▶", lambda: self.turn(1)), spacing=0), "Go")
        self.switch = Switch(self); t.add_widget(self.switch, "View")
        self.when = label("", "aqua-strong", x=.5); t.space(); t.add_widget(self.when); t.space()
        self.search = Gtk.SearchEntry(width_chars=14); self.search.connect("search-changed", lambda *a: self.look_for()); self.search.connect("stop-search", lambda *a: self.search.set_text("")); self.search.connect("activate", lambda *a: self.to_found()); t.add_widget(self.search, "Search")
        self.list = Gtk.ListBox(selection_mode=Gtk.SelectionMode.BROWSE, activate_on_single_click=False); self.list.get_style_context().add_class("sidebar"); self.list.connect("row-selected", self.row); self.list.connect("button-press-event", self.list_press); self.list.connect("key-press-event", self.list_key)
        self.small = Small(self.day, self.go, self.busy_days); self.small.set_margin_top(6); self.small.set_margin_bottom(4); self.small.set_margin_start(6); self.small.set_margin_end(6)
        plus = Gtk.Button(label="+"); plus.connect("clicked", lambda b: popup(b, self.adding())); plus.set_tooltip_text("Add a calendar or an account")
        self.side = vbox((scrolled(self.list, Gtk.PolicyType.NEVER),), Gtk.Separator(), self.small, hbox(plus, None, margin=4), spacing=0); self.side.set_size_request(186, -1)
        self.month = Month(self); self.heads = Heads(self); self.hours = Hours(self, self.heads); self.scroll = scrolled(self.hours, Gtk.PolicyType.NEVER)
        self.month.connect("scroll-event", self.wheel); self.wheeled = 0
        self.found = Gtk.ListStore(str, str, str, object); tv = Gtk.TreeView(model=self.found); self.table = tv; tv.connect("row-activated", lambda v, p, c: self.show_found(self.found[p][3]))
        for n, h in enumerate(("When", "Event", "Calendar")): c = Gtk.TreeViewColumn(h, Gtk.CellRendererText(ellipsize=Pango.EllipsizeMode.END), text=n); c.set_expand(n == 1); c.set_resizable(True); c.set_min_width((210, 160, 100)[n]); tv.append_column(c)
        self.stack = Gtk.Stack(); self.stack.add_named(self.month, "month"); self.stack.add_named(vbox(self.heads, (self.scroll,), spacing=0), "hours"); self.stack.add_named(scrolled(tv), "found")
        body = Gtk.Box(); body.pack_start(self.side, False, False, 0); self.rule = Gtk.Separator(orientation=Gtk.Orientation.VERTICAL); body.pack_start(self.rule, False, False, 0); body.pack_start(self.stack, True, True, 0)
        self.note = label("", "aqua-small", ellipsize=Pango.EllipsizeMode.END); self.more = button("Details…", self.details); self.spin = Gtk.Spinner()
        foot = hbox(self.spin, (self.note,), self.more, spacing=6); foot.set_margin_start(8); foot.set_margin_end(20); foot.set_margin_top(2); foot.set_margin_bottom(2)
        self.foot = foot
        self.box.pack_start(body, True, True, 0); self.box.pack_start(Gtk.Separator(), False, False, 0); self.box.pack_start(foot, False, False, 0)
        self.drag_dest_set(Gtk.DestDefaults.ALL, [], Gdk.DragAction.COPY); self.drag_dest_add_uri_targets(); self.connect("drag-data-received", lambda w, c, x, y, d, i, t: self.app.open_items([GLib.filename_from_uri(u)[0] for u in d.get_uris() if u.startswith("file:")]))
        self.store.listeners.append(self.refresh); conf.watch(self.refresh); self.tick = GLib.timeout_add_seconds(30, self.minute); self.seen = today()
        self.connect("destroy", self.gone)
        self.overlay.show_all(); self.side.set_visible(conf.get("calendar", "sidebar")); self.refresh(); self.set_view(self.kind); self.show(); self.canvas().grab_focus()
        GLib.idle_add(self.to_hours)

    def gone(self, *a):
        self.store.listeners.remove(self.refresh); conf.unwatch(self.refresh); GLib.source_remove(self.tick)
        self.app.window = None; self.store.flush()

    def minute(self):
        if today() != self.seen: self.day = today() if self.day == self.seen else self.day; self.seen = today(); self.refresh()
        elif self.kind != "month": self.hours.queue_draw()
        return True

    # --- looking
    def occurrences(self, a, b): return self.store.occurrences(at(a), at(b))
    def busy_days(self, a, b): return {o.first() + n * DAY for o in self.occurrences(a, b) for n in range(min(60, (o.last() - o.first()).days + 1))}
    def canvas(self): return self.month if self.kind == "month" else self.hours
    def bar_width(self): return self.scroll.get_allocated_width() - self.hours.get_allocated_width()
    def is_chosen(self, o): return self.chosen is not None and self.chosen.key == o.key

    def refresh(self):
        if self.chosen: a, b = self.canvas().span(); self.chosen = next((o for o in self.occurrences(a, b) if o.key == self.chosen.key), None)
        self.fill_list(); self.redraw(); s = self.store
        self.spin.set_visible(s.busy); (self.spin.start if s.busy else self.spin.stop)()
        n = len(s.problems)
        self.more.set_visible(bool(n) and not s.busy)
        waiting = sum(1 for c in s.calendars for i in list(c.items.values()) if i.get("state"))
        self.note.set_text("Bringing the calendars up to date…" if s.busy else str(s.problems[0][1]) if n else "Up to date at %s" % clock(self.app.synced) if self.app.synced and not waiting else "%d %s to be sent to the server" % (waiting, "change waits" if waiting == 1 else "changes wait") if waiting else "")
        self.foot.set_visible(bool(self.note.get_text()))
        if self.search.get_text().strip(): self.look_for()

    def redraw(self):
        d = self.day; a, b = self.canvas().span(); b -= DAY
        self.when.set_text(d.strftime("%B %Y") if self.kind == "month" else d.strftime("%-d %B %Y") if self.kind == "day" else "%s – %s" % (a.strftime("%-d" if a.month == b.month else "%-d %b" if a.year == b.year else "%-d %b %Y"), b.strftime("%-d %B %Y" if a.month == b.month else "%-d %b %Y")))
        self.small.show_day(d)
        if self.kind != "month": self.heads.lanes()
        for w in (self.month, self.heads, self.hours, self.switch): w.queue_draw()
        self.can()

    def can(self):
        on = bool(self.chosen); may = on and self.chosen.calendar.editable
        for n, v in (("info", on), ("delete", may), ("undo", bool(self.undone)), ("redo", bool(self.redone))): self.enable(n, v)

    def choose(self, o): self.chosen = o; self.redraw()

    def go(self, day, scroll=True):
        self.day = min(max(day, dt.date(1900, 1, 1)), dt.date(2199, 12, 31)); self.redraw()

    def turn(self, n):
        self.chosen = None
        if self.kind == "month":
            m = self.day.year * 12 + self.day.month - 1 + n; y, m = divmod(m, 12); first = dt.date(y, m + 1, 1); self.go(min(first + (self.day.day - 1) * DAY, (first + 31 * DAY).replace(day=1) - DAY))
        else: self.go(self.day + n * (7 if self.kind == "week" else 1) * DAY)

    def wheel(self, w, e):
        ok, dx, dy = e.get_scroll_deltas()
        self.wheeled += dy if ok else {Gdk.ScrollDirection.UP: -1, Gdk.ScrollDirection.DOWN: 1}.get(e.direction, 0)
        if abs(self.wheeled) >= 1: self.turn(1 if self.wheeled > 0 else -1); self.wheeled = 0
        return True

    def next_event(self, n):
        a, b = self.canvas().span(); os_ = self.occurrences(a, b)
        if not os_: return
        k = next((i for i, o in enumerate(os_) if self.is_chosen(o)), None)
        if k is None: k = next((i for i, o in enumerate(os_) if o.last() >= self.day), 0) - (n > 0)
        o = os_[(k + n) % len(os_)]; self.day = max(a, o.first()); self.choose(o); self.reveal(o)

    def reveal(self, o):
        if self.kind == "month" or self.hours.long(o): return
        y = minutes(o.start) * self.hours.hour / 60; self.scroll.get_vadjustment().clamp_page(y - 60, y + 160)

    def to_hours(self):
        adj = self.scroll.get_vadjustment(); now = ical.now(); a, b = self.hours.span(); y = conf.get("calendar", "day_start")
        if a <= now.date() < b and now.hour > y + 7: y = now.hour - 5
        adj.set_value(y * self.hours.hour - 6); return False

    def set_view(self, kind):
        first = self.kind != kind and kind != "month" and self.kind == "month"
        self.kind = kind; self.lookup_action("view").set_state(GLib.Variant("s", kind))
        if conf.get("calendar", "view") != kind: conf.set("calendar", "view", kind)
        if self.search.get_text(): self.search.set_text("")
        self.stack.set_visible_child_name("month" if kind == "month" else "hours"); self.redraw(); self.canvas().grab_focus()
        if first: GLib.idle_add(self.to_hours)

    def show_day(self, d): self.go(d); self.set_view("day")
    def act_today(self): self.chosen = None; self.go(today()); self.kind != "month" and self.to_hours()
    def act_next(self): self.turn(1)
    def act_previous(self): self.turn(-1)
    def act_sidebar(self): on = not self.side.get_visible(); self.side.set_visible(on); self.rule.set_visible(on); conf.set("calendar", "sidebar", on)
    def act_find(self):
        if not self.toolbar.get_visible(): self.toggle_toolbar()
        self.search.grab_focus()

    def act_go_to(self):
        def done(t):
            d = read_date(t)
            if d: self.go(d)
            else: alert(self, "“%s” is not a date." % t)
        ask_text(self, "Go to which day?", self.day.strftime("%x"), "Go", done)

    def look_for(self):
        q = self.search.get_text().strip().casefold()
        if not q: self.stack.set_visible_child_name("month" if self.kind == "month" else "hours"); return
        now = today(); self.found.clear()
        hits = [o for o in self.occurrences(now - 730 * DAY, now + 730 * DAY) if all(w in " ".join(o.comp.text(n) for n in ("SUMMARY", "LOCATION", "DESCRIPTION")).casefold() for w in q.split())]
        for o in sorted(hits, key=lambda o: (o.last() < now, abs((o.first() - now).days)))[:300]: self.found.append([when(o), o.title, o.calendar.name, o])      # what is still to come first
        self.stack.set_visible_child_name("found")

    def to_found(self):
        if len(self.found) and self.search.get_text().strip(): self.table.grab_focus(); self.table.set_cursor(Gtk.TreePath(0))

    def show_found(self, o): self.search.set_text(""); self.chosen = o; self.go(o.first()); self.reveal(o); self.canvas().grab_focus()

    # --- calendars at the side
    def fill_list(self):
        s = self.store; k = [(c.id, c.name, c.color, c.shown, c.account, c.readonly) for c in s.calendars] + [(a["id"], a["name"]) for a in s.accounts] + [dark(), [id(x[0]) for x in s.problems]]
        if getattr(self, "listed", None) == k: return
        self.listed = k; keep = self.selected
        for r in self.list.get_children(): self.list.remove(r)
        bad = [x[0] for x in s.problems]
        groups = [("On This Computer", None, [c for c in s.calendars if c.kind == calstore.LOCAL])] + [(a["name"], a, [c for c in s.calendars if c.account == a["id"]]) for a in s.accounts] + [("Subscriptions", None, [c for c in s.calendars if c.kind == calstore.FEED])]
        for name, acc, cals in groups:
            if not cals and not acc: continue
            r = Gtk.ListBoxRow(selectable=False, activatable=False); l = label(name, "aqua-small", "aqua-strong", ellipsize=Pango.EllipsizeMode.END, margin=5); r.add(hbox((l,), *([label("⚠", margin_end=8, tooltip_text="There is trouble with this account")] if acc in bad else []))); r.acc = acc; r.cal = None; self.list.add(r)
            for c in cals:
                r = Gtk.ListBoxRow(); h = hbox(Tick(c), (label(c.name, ellipsize=Pango.EllipsizeMode.END),), *([label("⚠")] if c in bad else []), spacing=7); h.set_margin_start(12); h.set_margin_top(2); h.set_margin_bottom(2); h.set_margin_end(6)
                r.add(h); r.cal, r.acc = c, acc; r.set_tooltip_text(c.name + (" (read only)" if not c.editable else "")); self.list.add(r)
                if c is keep: self.list.select_row(r)
        self.list.show_all()

    def row(self, l, r): self.selected = r.cal if r else self.selected

    def default_calendar(self):
        ok = [c for c in self.store.calendars if c.editable]
        return self.selected if self.selected in ok else next((c for c in ok if c.id == conf.get("calendar", "last")), ok[0] if ok else None)

    def toggle(self, c): c.shown = not c.shown; self.store.changed()

    def list_key(self, l, e):
        if e.keyval == Gdk.KEY_space and self.selected: self.toggle(self.selected); return True

    def list_press(self, l, e):
        r = l.get_row_at_y(int(e.y))
        if not r: return e.button == 3 and bool(popup(l, self.adding(), e))
        if e.button == 1 and r.cal:
            if e.x < 32: self.toggle(r.cal); return True
            if e.type == Gdk.EventType.DOUBLE_BUTTON_PRESS: l.select_row(r); self.act_calendar(); return True
        if e.button == 3:
            if r.cal: l.select_row(r); popup(l, [("Get Info…", "win.calendar"), ("Show Only This", "win.only"), None, ("Export…", "win.export"), None, ("Delete…", "win.remove-calendar")], e)
            elif r.acc: self.acc = r.acc; popup(l, [("Change Password…", "win.password"), None, ("Remove Account…", "win.remove-account")], e)
            return True

    def adding(self): return [("New Calendar…", "win.new-calendar"), ("Subscribe…", "win.subscribe"), None, ("Add Account…", "win.add-account")]

    def act_only(self):
        for c in self.store.calendars: c.shown = c is self.selected
        self.store.changed()

    def card(self, title, cal=None):
        """Name and colour of a calendar."""
        n = Gtk.Entry(text=cal.name if cal else "", activates_default=True, sensitive=not cal or cal.kind != calstore.DAV); c = Gtk.ColorButton(title="Color"); k = Gdk.RGBA(); k.parse(cal.color if cal else next((x for x in calstore.COLORS if all(y.color != x for y in self.store.calendars)), calstore.COLORS[0])); c.set_rgba(k)

        def done(b):
            if b != "OK": return
            r = c.get_rgba(); color = "#%02x%02x%02x" % tuple(round(x * 255) for x in (r.red, r.green, r.blue)); name = n.get_text().strip() or "Untitled"
            if cal: cal.name, cal.color = name, color; self.store.changed()
            else: self.selected = self.store.add(name=name, color=color); self.listed = None; self.refresh()
        d = {calstore.DAV: "The name comes from the server. The color is only used here.", calstore.FEED: cal.url if cal else ""}.get(cal.kind, "") if cal else ""
        alert(self, title, d, ("Cancel", "OK"), done, icon="calendar", extra=hbox(label("Name:"), (n,), c)); n.grab_focus()

    def act_new_calendar(self): self.card("New calendar on this computer")
    def act_calendar(self): self.selected and self.card("Calendar “%s”" % self.selected.name, self.selected)

    def act_remove_calendar(self):
        c = self.selected
        if not c: return
        if c.kind == calstore.DAV:
            def hide(b):
                if b != "Remove": return
                a = self.store.account(c.account)
                if a: a.setdefault("ignored", []).append(c.url)
                self.selected = None; self.store.remove(c)
            return alert(self, "Remove “%s” from this computer?" % c.name, "It stays on the server and on your other devices. Remove the account and add it again to get it back.", ("Cancel", "Remove"), hide)

        def done(b):
            if b == "Delete": self.selected = None; self.forget(c); self.store.remove(c)
        alert(self, "Delete the calendar “%s”?" % c.name, "It can be subscribed to again." if c.kind == calstore.FEED else "Its %d events are deleted with it. You can’t undo this." % len(c.res), ("Cancel", "Delete"), done)

    def forget(self, cal): self.undone, self.redone = ([u for u in x if u[0] is not cal and u[3] is not cal] for x in (self.undone, self.redone))

    def act_export(self):
        c = self.selected or self.default_calendar()
        if not c: return

        def done(p):
            try: calstore.write(p, self.store.export(c))
            except OSError as e: alert(self, "The calendar could not be exported.", e.strerror)
        file_dialog(self, save=True, title="Export “%s”" % c.name, name=c.name.replace("/", "-") + ".ics", done=done)

    def act_import(self): file_dialog(self, title="Import", filters=ICS, many=True, done=self.app.open_items)

    # --- servers
    def act_add_account(self):
        kind = combo([(n, s[0]) for n, s in enumerate(SERVERS)], 0); u, n, p = (Gtk.Entry(activates_default=True, hexpand=True, width_chars=34) for _ in range(3)); p.set_visibility(False); u.set_placeholder_text("https://")
        kind.connect("changed", lambda c: u.set_text(SERVERS[int(c.get_active_id())][1]))
        g = Gtk.Grid(row_spacing=8, column_spacing=8)
        for k, (t, w) in enumerate((("Service:", kind), ("Server:", u), ("User name:", n), ("Password:", p))): g.attach(label(t, x=1), 0, k, 1, 1); g.attach(w, 1, k, 1, 1)

        def done(b):
            if b == "Add": self.try_account(u.get_text().strip(), n.get_text().strip(), p.get_text())
        alert(self, "Add an account on a calendar server", "Cheetah speaks CalDAV, as most servers do. iCloud and Fastmail want a password made for this program, not your usual one. For a Google calendar, use Subscribe with its secret iCal address.", ("Cancel", "Add"), done, icon="calendar", extra=g); u.grab_focus()

    def try_account(self, url, user, pw, sure=False):
        try: url = caldav.tidy(url)
        except caldav.Trouble as e: return alert(self, str(e))
        host = caldav.urlsplit(url).hostname
        if url.startswith("http:") and not caldav.is_local(host) and not sure:
            return alert(self, "The connection to “%s” is not encrypted." % host, "Anyone on the way could read your password and your calendars.", ("Cancel", "Connect Anyway"), lambda b: b != "Cancel" and self.try_account(url, user, pw, True), default="Cancel")
        acc = dict(id=GLib.uuid_string_random()[:12], name="%s" % host, url=url, user=user)
        if any(a["url"] == url and a["user"] == user for a in self.store.accounts): return alert(self, "This account is there already.")
        self.note.set_text("Looking for calendars at %s…" % host); self.foot.show(); self.spin.show(); self.spin.start()

        def work():
            c = caldav.Client(url, user, pw)
            try: got, bad = c.calendars(), None
            except caldav.Trouble as e: got, bad = [], e
            finally: c.close()
            kept = bool(got) and calstore.set_password(acc, pw)
            GLib.idle_add(lambda: self.tried(acc, got, bad, kept) and False)
        threading.Thread(target=work, daemon=True).start()

    def tried(self, acc, got, bad, kept):
        self.refresh()
        if not got: return alert(self, "No calendars could be added." if bad else "There are no calendars in this account.", str(bad or ""))
        self.store.accounts.append(acc); self.store.changed(); self.app.sync()
        if not kept: alert(self, "The password could not be stored safely.", "There is no keyring on this computer, so Calendar will ask for the password again after it was closed.")

    def act_subscribe(self, url=""): ask_text(self, "Subscribe to a published calendar", url, "Subscribe", self.subscribe, detail="Its address usually begins with webcal:// or ends in .ics. You will see its events, but can’t change them.")

    def subscribe(self, url):
        try: url = caldav.tidy(url)
        except caldav.Trouble as e: return alert(self, str(e))
        if any(c.url == url for c in self.store.calendars): return alert(self, "You have subscribed to this calendar already.")

        def work():
            c = caldav.Client(url)
            try: cals, bad = ical.parse(c.download()[0]), None
            except caldav.Trouble as e: cals, bad = None, str(e)
            except ical.Bad: cals, bad = None, "There is no calendar at that address."
            finally: c.close()

            def done():
                if bad: alert(self, "The calendar could not be subscribed to.", bad); return False
                self.store.add(kind=calstore.FEED, url=url, name=cals[0].text("X-WR-CALNAME") or os.path.basename(caldav.urlsplit(url).path).removesuffix(".ics") or "Subscription"); self.app.sync(); return False
            GLib.idle_add(done)
        threading.Thread(target=work, daemon=True).start()

    def act_password(self):
        a = self.acc

        def done(p):
            def work(): calstore.set_password(a, p); GLib.idle_add(lambda: self.app.sync() and False)
            threading.Thread(target=work, daemon=True).start()
        ask_text(self, "Password for %s at “%s”" % (a["user"], a["name"]), "", "OK", done, secret=True)

    def act_remove_account(self):
        a = self.acc; wait = sum(1 for c in self.store.calendars if c.account == a["id"] for i in c.items.values() if i.get("state"))

        def done(b):
            if b != "Remove": return
            for c in self.store.calendars:
                if c.account == a["id"]: self.forget(c)
            self.selected = None; self.store.remove_account(a)
        alert(self, "Remove the account “%s”?" % a["name"], "Its calendars stay on the server." + (" But %d changes made here have not been sent yet and would be lost." % wait if wait else ""), ("Cancel", "Remove"), done)

    def act_refresh(self): self.app.sync()

    def details(self):
        denied = next((a for a, e in self.store.problems if isinstance(e, caldav.Denied)), None)
        text = "\n\n".join("%s: %s" % (x["name"] if isinstance(x, dict) else x.name, e) for x, e in self.store.problems)

        def done(b):
            if b == "Password…": self.acc = denied; self.act_password()
            elif b == "Try Again": self.app.sync()
        alert(self, "Not everything could be brought up to date.", text, (("Password…",) if denied else ()) + ("Try Again", "OK"), done)

    # --- events
    def context(self, widget, o, moment, e):
        self.choose(o); self.spot = moment
        if o: popup(widget, [("Get Info", "win.info"), None, ("Cut", "win.cut"), ("Copy", "win.copy"), None, ("Delete", "win.delete")], e)
        else: popup(widget, [("New Event…", "win.new-here"), ("Paste", "win.paste-here")], e)
        return True

    def act_new_here(self): d, m = self.spot; self.new_event(d if m is None else at(d, m), None if m is None else at(d, m + 60))
    def act_paste_here(self): self.day = self.spot[0]; self.act_paste()

    def act_new(self):
        m = min(1380, (minutes(ical.now()) // 60 + 1) * 60 if self.day == today() else max(9, conf.get("calendar", "day_start")) * 60); self.new_event(at(self.day, m), at(self.day, m + 60))

    def new_event(self, start, end=None):
        if not self.default_calendar(): return alert(self, "There is no calendar you can write in.", "Make one with File › New Calendar.")
        if ical.is_day(start) and end is None and self.kind == "month": m = max(9, conf.get("calendar", "day_start")) * 60; start, end = at(start, m), at(start, m + 60)
        Sheet(self, None, start, end or start + DAY)

    def act_info(self): self.chosen and Sheet(self, self.chosen)
    def act_delete(self):
        f = self.get_focus()
        if isinstance(f, Gtk.Editable): f.delete_selection()
        elif self.chosen and self.chosen.calendar.editable: self.delete(self.chosen)

    def act_copy(self):
        if not self.chosen or isinstance(self.get_focus(), (Gtk.Editable, Gtk.TextView)): return super().act_copy()
        self.clip = self.chosen; Gtk.Clipboard.get(Gdk.SELECTION_CLIPBOARD).set_text("%s\n%s" % (self.clip.title, when(self.clip)), -1)

    def act_cut(self):
        if not self.chosen or isinstance(self.get_focus(), (Gtk.Editable, Gtk.TextView)): return super().act_cut()
        self.act_copy(); self.chosen.calendar.editable and self.delete(self.chosen)

    def act_paste(self):
        if isinstance(self.get_focus(), (Gtk.Editable, Gtk.TextView)): return super().act_paste()
        o, cal = self.clip, self.default_calendar()
        if not o or not cal: return
        n = self.day - o.first(); r = ical.new_event(o.title, o.start + n, o.end + n); e = r.master
        for p in o.comp.props:
            if p.name in ("LOCATION", "DESCRIPTION", "URL"): e.props.append(copy.copy(p))
        e.kids = [copy.deepcopy(k) for k in o.comp.sub("VALARM")]; self.put(cal, r)

    def put(self, cal, res, before=None, old=None):
        """Store a version of an event and remember the one before for Undo."""
        self.undone.append((cal, res.uid, before.write() if before else None, old or cal, res.write())); self.redone.clear(); del self.undone[:-100]
        if old and old is not cal: self.store.delete(old, before)
        self.store.put(cal, res); conf.get("calendar", "last") == cal.id or conf.set("calendar", "last", cal.id)

    def swap(self, a, b, back):
        if not a: return
        u = a.pop(); b.append(u); cal, uid, before, old, after = u
        text, to, frm = (before, old, cal) if back else (after, cal, old)
        r = next((r for r in frm.res.values() if r.uid == uid), None)
        if r and (text is None or to is not frm): self.store.delete(frm, r)
        if text is not None: self.store.put(to, ical.Resource(ical.parse(text)[0]))
        self.can()

    def act_undo(self): self.swap(self.undone, self.redone, True)
    def act_redo(self): self.swap(self.redone, self.undone, False)

    def fresh(self, o):
        """The event as it is now, if a server has not replaced it since."""
        return any(r is o.res for r in o.calendar.res.values())

    @staticmethod
    def twin(o):
        """A copy of an event to change, and the same appearance in it."""
        r = o.res.copy(); t = ical.Occ(r, r.cal.kids[next(n for n, k in enumerate(o.res.cal.kids) if k is o.comp)], o.start, o.end, o.rid); t.calendar = o.calendar
        return t

    def which(self, o, what, done, later=False):
        """Ask whether one appearance is meant or all of them: done("one" | "later" | "all")."""
        if not o.res.repeats: return done("all")
        names = {"Only This One": "one", "This and Later Ones": "later", "All": "all"}
        alert(self, "“%s” repeats." % o.title, what, ("Cancel",) + tuple(n for n in names if later or n != "This and Later Ones"), lambda b: b in names and done(names[b]), default="Only This One")

    def change(self, o, start, end):
        """New times after dragging."""
        if not o.all_day: start, end = start.astimezone(o.start.tzinfo), end.astimezone(o.start.tzinfo)

        def done(how):
            if not self.fresh(o): return alert(self, "“%s” has just been changed on the server." % o.title, "Please try again.")
            t = self.twin(o)
            if how == "one": c = t.res.override(t); t.res.set_span(c, start, end); t.res.touch(c)
            elif t.comp is not t.res.master and not t.res.repeats: t.res.set_span(t.comp, start, end); t.res.touch(t.comp)
            else: t.res.move_all(t, start, end); t.res.touch(t.res.master)
            self.put(o.calendar, t.res, o.res)
            self.chosen = ical.Occ(t.res, t.comp, start, end, o.rid if how == "one" else start); self.chosen.calendar = o.calendar; self.refresh()
        self.which(o, "Do you want to move only this one, or all of them?", done)

    def delete(self, o):
        def done(how):
            t = self.twin(o); cal = o.calendar
            if how == "all": self.undone.append((cal, o.res.uid, o.res.write(), cal, None)); self.redone.clear(); self.chosen = None; self.store.delete(cal, o.res); return
            if how == "one": t.res.exclude(t)
            else: t.res.end_before(t)
            self.chosen = None; self.put(cal, t.res, o.res)
        self.which(o, "Do you want to delete only this one, or others too?", done, later=True)

    def settle(self): self.day = self.chosen.first(); self.refresh(); self.canvas().grab_focus(); self.chosen and self.reveal(self.chosen)

    def save(self, o, cal, start, end, want, rule, alarm):
        """What the sheet for an event said."""
        def fill(c, only=None):
            for n, v in want.items():
                if only is not None and n not in only: continue
                if n == "URL": c.put("URL", v or None)
                else: c.put_text(n, v)
        if not o:
            r = ical.new_event("", start, end); fill(r.master)
            if rule: r.master.put("RRULE", rule)
            ical.set_alarm(r.master, None if alarm == -1 else alarm)
            self.put(cal, r); self.chosen = ical.Occ(r, r.master, start, end, start); self.chosen.calendar = cal; return self.settle()
        changed = {n for n, v in want.items() if v != o.comp.text(n).strip()}
        moved = (start, end) != (o.start, o.end); al = ical.alarms(o.comp)
        ring = alarm != "keep" and alarm != (al[0] if al else -1)
        m = o.res.master; again = bool(m) and rule != (m.get("RRULE").value if m.get("RRULE") else "")
        if not (changed or moved or ring or again or cal is not o.calendar): return
        if moved and not ical.is_day(start) and not o.all_day: start, end = start.astimezone(o.start.tzinfo), end.astimezone(o.start.tzinfo)

        def done(how):
            t = self.twin(o); r = t.res
            for c in [r.override(t)] if how == "one" else r.cal.sub("VEVENT"):
                fill(c, changed)
                if ring: ical.set_alarm(c, None if alarm == -1 else alarm)
                r.touch(c)
                if how == "one" and moved: r.set_span(c, start, end)
            if how == "all":
                if moved and r.master: r.move_all(t, start, end)
                elif moved: r.set_span(t.comp, start, end)
                if again:
                    r.master.put("RRULE", rule or None)
                    if not rule: r.master.drop("RDATE", "EXDATE"); r.cal.kids = [k for k in r.cal.kids if k.name != "VEVENT" or k is r.master]
            self.put(cal, r, o.res, o.calendar)
            self.chosen = ical.Occ(r, t.comp, start, end, o.rid if how == "one" or not moved else start); self.chosen.calendar = cal; self.settle()

        def go(b=None):
            if b == "Cancel": return
            done("all") if again or cal is not o.calendar else self.which(o, "Do you want to change only this one, or all of them?", done)
        if self.fresh(o): go()
        else: alert(self, "“%s” was changed on the server while you were looking at it." % o.title, "If you save, your version takes its place.", ("Cancel", "Save Mine"), go)


class Options(Window):
    def __init__(self, app):
        super().__init__(app, "Calendar Preferences", resizable=False)
        g = Gtk.Grid(row_spacing=10, column_spacing=10, border_width=22)
        hour = lambda h: clock(dt.datetime(2000, 1, 1, h))
        rows = (("Weeks begin on:", "week_start", (("", "The usual day here"), ("0", "Monday"), ("6", "Sunday"), ("5", "Saturday"))), ("Days begin at:", "day_start", [(h, hour(h)) for h in range(0, 13)]), ("Reminder for new events:", "reminder", REMIND),
                ("Ask servers for news:", "sync", ((5, "Every 5 minutes"), (15, "Every 15 minutes"), (60, "Every hour"), (0, "Only by hand"))))
        for n, (t, k, v) in enumerate(rows):
            c = combo(v, conf.get("calendar", k)); c.connect("changed", lambda c, k=k: conf.set("calendar", k, c.get_active_id())); g.attach(label(t, x=1), 0, n, 1, 1); g.attach(hbox(c), 1, n, 1, 1)
        g.attach(label("The menu bar’s clock decides between 12 and 24 hours. Reminders are\nnotifications, so they also come while Calendar is closed.", "aqua-small", "dim-label"), 0, len(rows), 2, 1)
        self.box.pack_start(g, True, True, 0); self.show_all()


class Calendar(App):
    ident, name, icon, blurb, has_preferences, help_topic = "org.cheetah.Calendar", "Calendar", "cheetah-calendar", "Your days, on this computer and on calendar servers.", True, "calendar"

    def __init__(self): super().__init__(Gio.ApplicationFlags.HANDLES_COMMAND_LINE); self.window = self.options = self.store_ = None; self.synced = None; self.timer = 0

    @property
    def store(self):
        if not self.store_: self.store_ = calstore.Store()
        return self.store_

    def menus(self):
        return [("File", [("New Event…", "win.new", "<Primary>n"), ("New Calendar…", "win.new-calendar", "<Primary><Shift>n"), None, ("Subscribe…", "win.subscribe"), ("Add Account…", "win.add-account"), None, ("Import…", "win.import", "<Primary>o"), ("Export…", "win.export"), None, ("Close", "win.close", "<Primary>w")]),
                ("Edit", [("Undo", "win.undo", "<Primary>z"), ("Redo", "win.redo", "<Primary><Shift>z"), None, ("Cut", "win.cut", "<Primary>x"), ("Copy", "win.copy", "<Primary>c"), ("Paste", "win.paste", "<Primary>v"), ("Delete", "win.delete"), None, ("Get Info", "win.info", "<Primary>i"), None, ("Find", "win.find", "<Primary>f")]),
                ("View", [("By Day", "win.view::day", "<Primary>1"), ("By Week", "win.view::week", "<Primary>2"), ("By Month", "win.view::month", "<Primary>3"), None, ("Today", "win.today", "<Primary>t"), ("Next", "win.next", "<Primary>Right"), ("Previous", "win.previous", "<Primary>Left"), ("Go to Day…", "win.go-to", "<Primary><Shift>t"), None,
                          ("Refresh", "win.refresh", "<Primary>r"), None, ("Show or Hide Calendars", "win.sidebar", "<Primary><Shift>l"), ("Show or Hide Toolbar", "win.toggle-toolbar", "<Primary><Alt>t")]), WINDOW, HELP]

    def do_startup(self): App.do_startup(self); css("#calendar-bar button { padding-left: 9px; padding-right: 9px; }")

    def do_command_line(self, cl):
        args = cl.get_arguments()[1:]
        if "--sync" in args: self.quietly(); return 0
        w = self.open_window()
        if "--date" in args[:-1]:
            d = read_date(args[args.index("--date") + 1]); del args[args.index("--date"):args.index("--date") + 2]
            if d: w.search.set_text(""); w.go(d)
        cwd = cl.get_cwd() or os.getcwd(); urls = [a for a in args if re.match(r"(webcals?|https?)://", a)]
        if urls: w.act_subscribe(urls[0])
        files = [Gio.File.new_for_uri(a).get_path() if a.startswith("file:") else os.path.join(cwd, a) for a in args if a not in urls and not a.startswith("--")]
        if files: self.open_items(files)
        return 0

    def open_window(self):
        if not self.window: self.store.start(); self.window = Main(self); self.schedule(); self.sync()
        self.window.present_with_time(Gtk.get_current_event_time()); return self.window

    def act_preferences(self):
        if not self.options: self.options = Options(self); self.options.connect("destroy", lambda *a: setattr(self, "options", None))
        self.options.present()

    # --- servers
    def servers(self): return bool(self.store.accounts or any(c.kind == calstore.FEED for c in self.store.calendars))

    def sync(self, done=None, ask=True):
        def end(problems): self.synced = ical.now() if not problems else self.synced; self.window and self.window.refresh(); done and done()
        if self.servers(): self.store.sync(end, ask)
        elif done: done()

    def schedule(self):
        """In Cheetah the menu bar starts this now and then; elsewhere the program looks after itself while its window is open."""
        if in_cheetah(): return
        if self.timer: GLib.source_remove(self.timer)
        n = conf.get("calendar", "sync"); self.timer = GLib.timeout_add_seconds(60 * (n or 60), lambda: (n and self.sync(ask=False), True)[1])

    def quietly(self):
        self.hold()

        def end(): self.store.save(); self.release()
        self.sync(end, ask=False)

    def open_items(self, paths):
        w = self.open_window(); good = []
        for p in paths:
            try:
                with open(p, "rb") as f: data = f.read()
                good.append((p, data, sum(len(list(ical.Resource.split(c))) for c in ical.parse(data))))
            except (OSError, ical.Bad) as e: alert(w, "“%s” could not be read." % os.path.basename(p), getattr(e, "strerror", None) or "It is not a calendar.")
        n = sum(g[2] for g in good); cals = [c for c in self.store.calendars if c.editable]
        if not good: return
        if not n: return alert(w, "There are no events in “%s”." % os.path.basename(good[0][0]))
        pick = combo([("", "New Calendar")] + [(c.id, c.name) for c in cals], w.default_calendar().id if cals else "")

        def done(b):
            if b != "Add": return
            c = next((c for c in cals if c.id == pick.get_active_id()), None) or self.store.add(name=os.path.basename(good[0][0]).removesuffix(".ics"))
            for _, data, _ in good: self.store.import_text(c, data)
            if n == 1: o = next((r for r in c.res.values() if r.master and r.uid == next(ical.Resource.split(ical.parse(good[0][1])[0])).uid), None); o and w.go(here(ical.instant(o.span(o.master)[0])).date())
        alert(w, "Add %s to your calendar?" % ("“%s”" % next(ical.Resource.split(ical.parse(good[0][1])[0])).cal.sub("VEVENT")[0].text("SUMMARY") if n == 1 else "%d events" % n), "An event you have already is replaced by the one in the file.", ("Cancel", "Add"), done, icon="calendar", extra=hbox(label("Calendar:"), pick)).get_widget_for_response(2).grab_focus()


def main(): run(Calendar())


if __name__ == "__main__": main()
