"""iCalendar (RFC 5545): reading, writing, repeating events and time zones.

What Cheetah has no use for (attendees, other programs' own fields) is kept as it was
when an event is written back. Rules for repeating are worked out by dateutil."""
import copy
import datetime as dt
import functools
import io
import os
import re
import uuid
import zoneinfo

from dateutil import rrule as rules
from dateutil import tz as dtz

UTC, DAY = dt.timezone.utc, dt.timedelta(days=1)
DAYS = ("MO", "TU", "WE", "TH", "FR", "SA", "SU")
# names Outlook and Exchange use
WINDOWS = {"UTC": "UTC", "GMT Standard Time": "Europe/London", "Greenwich Standard Time": "Atlantic/Reykjavik", "W. Europe Standard Time": "Europe/Berlin", "Central Europe Standard Time": "Europe/Budapest",
           "Romance Standard Time": "Europe/Paris", "Central European Standard Time": "Europe/Warsaw", "E. Europe Standard Time": "Europe/Chisinau", "FLE Standard Time": "Europe/Kiev", "GTB Standard Time": "Europe/Bucharest",
           "Russian Standard Time": "Europe/Moscow", "Turkey Standard Time": "Europe/Istanbul", "Israel Standard Time": "Asia/Jerusalem", "South Africa Standard Time": "Africa/Johannesburg", "Arabian Standard Time": "Asia/Dubai",
           "India Standard Time": "Asia/Kolkata", "SE Asia Standard Time": "Asia/Bangkok", "China Standard Time": "Asia/Shanghai", "Singapore Standard Time": "Asia/Singapore", "Tokyo Standard Time": "Asia/Tokyo",
           "Korea Standard Time": "Asia/Seoul", "AUS Eastern Standard Time": "Australia/Sydney", "E. Australia Standard Time": "Australia/Brisbane", "New Zealand Standard Time": "Pacific/Auckland",
           "Hawaiian Standard Time": "Pacific/Honolulu", "Alaskan Standard Time": "America/Anchorage", "Pacific Standard Time": "America/Los_Angeles", "Mountain Standard Time": "America/Denver",
           "US Mountain Standard Time": "America/Phoenix", "Central Standard Time": "America/Chicago", "Eastern Standard Time": "America/New_York", "Atlantic Standard Time": "America/Halifax",
           "Argentina Standard Time": "America/Buenos_Aires", "E. South America Standard Time": "America/Sao_Paulo"}


class Bad(ValueError): pass


# --- the text format

class Prop:
    __slots__ = ("name", "params", "value")

    def __init__(self, name, value, params=None): self.name, self.value, self.params = name.upper(), value, dict(params or {})
    def text(self): return re.sub(r"\\([\\;,nN])", lambda m: "\n" if m[1] in "nN" else m[1], self.value)

    def line(self):
        q = lambda v: '"%s"' % v.replace('"', "'") if re.search(r"[:;,]", v) else v
        return self.name + "".join(";%s=%s" % (k, ",".join(q(x) for x in v)) for k, v in self.params.items()) + ":" + self.value


class Comp:
    """A component: VCALENDAR, VEVENT, VALARM…"""

    def __init__(self, name, props=(), kids=()): self.name, self.props, self.kids = name.upper(), list(props), list(kids)
    def all(self, name): return [p for p in self.props if p.name == name]
    def get(self, name): return next((p for p in self.props if p.name == name), None)
    def text(self, name, default=""): p = self.get(name); return p.text() if p else default
    def sub(self, name): return [k for k in self.kids if k.name == name]
    def drop(self, *names): self.props = [p for p in self.props if p.name not in names]

    def put(self, name, value, params=None):
        """Replace a property where it stands, or add it. Nothing removes it."""
        at = next((n for n, p in enumerate(self.props) if p.name == name), len(self.props))
        self.drop(name)
        if value is not None: self.props.insert(at, Prop(name, value, params))

    def put_text(self, name, text): self.put(name, escape(text) if text else None)

    def lines(self):
        yield "BEGIN:" + self.name
        for p in self.props: yield p.line()
        for k in self.kids: yield from k.lines()
        yield "END:" + self.name

    def write(self): return "".join(fold(l) for l in self.lines())


def escape(t): return t.replace("\\", "\\\\").replace("\r\n", "\n").replace("\n", "\\n").replace(";", "\\;").replace(",", "\\,")


def fold(line):
    """At most 75 bytes a line, never cutting a letter in two."""
    out, b = [], line.encode()
    while len(b) > 75 - bool(out):
        n = 75 - bool(out)
        while b[n] & 0xC0 == 0x80: n -= 1
        out.append(b[:n]); b = b[n:]
    return "\r\n ".join(x.decode() for x in out + [b]) + "\r\n"


_LINE = re.compile(r'([A-Za-z0-9-]+)((?:;[^=;:]+=(?:"[^"]*"|[^";:]*)(?:"[^"]*"|[^";:]*)*)*):(.*)', re.S)


def parse(text):
    """The calendars in a text. Raises Bad if it is something else."""
    if isinstance(text, bytes): text = text.decode("utf-8-sig", "replace")
    text = re.sub(r"\r\n|\r", "\n", text); text = re.sub(r"\n[ \t]", "", text)
    stack, out = [], []
    for l in text.split("\n"):
        if not l.strip(): continue
        m = _LINE.match(l)
        if not m: continue                                          # a broken line is no reason to lose the rest
        name, params, value = m[1].upper(), {}, m[3]
        for k, v in re.findall(r';([^=;:]+)=((?:"[^"]*"|[^";:])*)', m[2]): params[k.upper()] = [x.strip('"') for x in re.findall(r'"[^"]*"|[^,]+', v)]
        if name == "BEGIN": stack.append(Comp(value.strip()))
        elif name == "END":
            if not stack: raise Bad("END without BEGIN")
            c = stack.pop()
            if stack: stack[-1].kids.append(c)
            elif c.name == "VCALENDAR": out.append(c)
        elif stack: stack[-1].props.append(Prop(name, value, params))
    if stack or not out: raise Bad("This is not a complete calendar.")
    return out


# --- time

@functools.lru_cache(None)
def local_name():
    """The computer's time zone by its proper name, or None."""
    t = os.environ.get("TZ", "").lstrip(":")
    if not t:
        p = os.path.realpath("/etc/localtime")
        t = p.split("zoneinfo/", 1)[1] if "zoneinfo/" in p else ""
        if not t:
            try:
                with open("/etc/timezone") as f: t = f.read().strip()
            except OSError: pass
    try: zoneinfo.ZoneInfo(t); return t
    except (zoneinfo.ZoneInfoNotFoundError, ValueError, OSError): return None


def local(): n = local_name(); return zoneinfo.ZoneInfo(n) if n else dtz.tzlocal()
def now(): return dt.datetime.now(local())


def zone(tzid, cal=None):
    """A time zone by the name in an event; the calendar's own description serves for unknown names."""
    name = tzid.strip("/")
    for n in (name, WINDOWS.get(name), "/".join(name.split("/")[-2:]), "/".join(name.split("/")[-3:])):
        try:
            if n: return zoneinfo.ZoneInfo(n)
        except (zoneinfo.ZoneInfoNotFoundError, ValueError, OSError): pass
    for z in cal.sub("VTIMEZONE") if cal else ():
        if z.text("TZID") != tzid: continue
        try: return dtz.tzical(io.StringIO("".join(l + "\r\n" for l in z.lines()))).get(tzid)
        except (ValueError, KeyError, AttributeError): pass
    return local()


def read_time(value, params=None, cal=None):
    """A date, or a datetime that knows its zone. Times without one are local."""
    v = value.strip()
    if re.fullmatch(r"\d{8}", v): return dt.date(int(v[:4]), int(v[4:6]), int(v[6:]))
    m = re.fullmatch(r"(\d{8})T(\d{6})(Z?)", v)
    if not m: raise Bad("Not a time: " + value[:40])
    t = dt.datetime.strptime(m[1] + m[2].replace("60", "59") if m[2].endswith("60") else m[1] + m[2], "%Y%m%d%H%M%S")
    return t.replace(tzinfo=UTC if m[3] else zone(params["TZID"][0], cal) if params and params.get("TZID") else local())


def write_time(t):
    """(value, params) for a date or datetime."""
    if not isinstance(t, dt.datetime): return t.strftime("%Y%m%d"), {"VALUE": ["DATE"]}
    key = getattr(t.tzinfo, "key", None)
    if key and key not in ("UTC", "Etc/UTC"): return t.strftime("%Y%m%dT%H%M%S"), {"TZID": [key]}
    return t.astimezone(UTC).strftime("%Y%m%dT%H%M%SZ"), {}


def read_span(v):
    m = re.fullmatch(r"([+-]?)P(?:(\d+)W)?(?:(\d+)D)?(?:T(?:(\d+)H)?(?:(\d+)M)?(?:(\d+)S)?)?", v.strip().upper())
    if not m: return dt.timedelta()
    w, d, h, mi, s = (int(x or 0) for x in m.groups()[1:])
    return dt.timedelta(weeks=w, days=d, hours=h, minutes=mi, seconds=s) * (-1 if m[1] == "-" else 1)


def describe_zone(name, year):
    """A VTIMEZONE for a zone of the system: its rules as they are around that year."""
    year -= 1                                                       # from before the year's first change
    z, c = zoneinfo.ZoneInfo(name), Comp("VTIMEZONE", [Prop("TZID", name)])
    off = lambda t: t.replace(tzinfo=UTC).astimezone(z).utcoffset()
    sign = lambda d: "%s%02d%02d" % ("-" if d < dt.timedelta() else "+", *divmod(abs(int(d.total_seconds())) // 60, 60))
    t, end, turns = dt.datetime(year, 1, 1), dt.datetime(year + 1, 1, 1), []
    while t < end:
        if off(t) != off(t + DAY):
            a, b = t, t + DAY
            while b - a > dt.timedelta(minutes=1): m = a + (b - a) / 2; a, b = (m, b) if off(m) == off(t) else (a, m)
            turns.append((b.replace(second=0, microsecond=0), off(t), off(t + DAY)))
        t += DAY
    if len(turns) != 2:                                              # no summer time
        o = off(dt.datetime(year, 1, 1)); c.kids.append(Comp("STANDARD", [Prop("DTSTART", "19700101T000000"), Prop("TZOFFSETFROM", sign(o)), Prop("TZOFFSETTO", sign(o))])); return c
    for at, a, b in turns:
        w = at + a                                                  # on the wall clock before it changes
        last = (w + 7 * DAY).month != w.month
        c.kids.append(Comp("DAYLIGHT" if b > a else "STANDARD", [Prop("DTSTART", w.strftime("%Y%m%dT%H%M%S")), Prop("TZOFFSETFROM", sign(a)), Prop("TZOFFSETTO", sign(b)),
                                                                    Prop("RRULE", "FREQ=YEARLY;BYMONTH=%d;BYDAY=%s%s" % (w.month, -1 if last else (w.day - 1) // 7 + 1, DAYS[w.weekday()]))]))
    return c


def is_day(t): return not isinstance(t, dt.datetime)
def start_of(d, z=None): return dt.datetime.combine(d, dt.time(), z or local())
def instant(t): return start_of(t) if is_day(t) else t


# --- events

class Occ:
    """One appearance of an event. For whole days start and end are dates, the end being the day after."""
    __slots__ = ("res", "comp", "start", "end", "rid", "calendar")

    def __init__(self, res, comp, start, end, rid): self.res, self.comp, self.start, self.end, self.rid, self.calendar = res, comp, start, end, rid, None
    @property
    def all_day(self): return is_day(self.start)
    @property
    def title(self): return self.comp.text("SUMMARY").strip() or "Untitled"
    @property
    def key(self): return self.res.uid, str(self.rid)
    def first(self): return self.start if self.all_day else self.start.astimezone(local()).date()

    def last(self):
        """The last day it touches."""
        if self.all_day: return max(self.start, self.end - DAY)
        e = self.end.astimezone(local())
        return e.date() - DAY if e.time() == dt.time() and self.end > self.start else e.date()

    def sort(self): return not self.all_day, instant(self.start), self.title.casefold()


class Resource:
    """What a server keeps at one address: an event, with the changed copies of a repeating one."""

    def __init__(self, cal): self.cal = cal; self.uid = next((e.text("UID") for e in cal.sub("VEVENT")), "")

    @classmethod
    def split(cls, cal):
        """One resource for each event of a calendar file."""
        by = {}
        for e in cal.sub("VEVENT"):
            if not e.get("DTSTART"): continue
            if not e.get("UID"): e.put("UID", new_uid())
            by.setdefault(e.text("UID"), []).append(e)
        zones = {z.text("TZID"): z for z in cal.sub("VTIMEZONE")}
        for es in by.values():
            used = {v for e in es for p in e.props for v in p.params.get("TZID", ())}
            yield cls(Comp("VCALENDAR", [Prop("VERSION", "2.0"), Prop("PRODID", PRODID)], [z for n, z in zones.items() if n in used] + es))

    @property
    def master(self): return next((e for e in self.cal.sub("VEVENT") if not e.get("RECURRENCE-ID")), None)
    @property
    def repeats(self): m = self.master; return bool(m and (m.get("RRULE") or m.get("RDATE")))

    def time(self, comp, name): p = comp.get(name); return read_time(p.value, p.params, self.cal) if p else None

    def span(self, comp):
        s, e = self.time(comp, "DTSTART"), self.time(comp, "DTEND")
        if e is None: e = s + read_span(comp.get("DURATION").value) if comp.get("DURATION") else s + DAY if is_day(s) else s
        if is_day(s) != is_day(e): e = s + DAY if is_day(s) else s
        return s, (max(e, s + DAY) if is_day(s) else max(e, s))

    def naive(self, t, z):
        """On the wall clock of the event's zone, the way rules count."""
        return dt.datetime.combine(t, dt.time()) if is_day(t) else t.astimezone(z).replace(tzinfo=None) if z else t.replace(tzinfo=None)

    def times(self, comp, name, z): return {self.naive(read_time(v, p.params, self.cal), z) for p in comp.all(name) for v in p.value.split(",") if not re.search("/", v)}

    def occurrences(self, lo, hi):
        """Everything between two moments, in no order."""
        out, m, moved = [], self.master, {}
        z = None
        if m: s, e = self.span(m); z = None if is_day(s) else s.tzinfo
        for c in self.cal.sub("VEVENT"):
            if c is m: continue
            rid = self.time(c, "RECURRENCE-ID"); moved[self.naive(rid, z)] = c
            a, b = self.span(c)
            if self.meets(a, b, lo, hi) and c.text("STATUS").upper() != "CANCELLED": out.append(Occ(self, c, a, b, rid))
        if not m or m.text("STATUS").upper() == "CANCELLED": return out
        if not self.repeats:
            if self.meets(s, e, lo, hi): out.append(Occ(self, m, s, e, s))
            return out
        length = self.naive(e, z) - self.naive(s, z)
        gone = self.times(m, "EXDATE", z) | set(moved)
        a, b = self.naive(lo, z or local()) - length - DAY, self.naive(hi, z or local()) + DAY
        for n in sorted(set(self.rule_times(m, self.naive(s, z), z, a, b)) | {t for t in self.times(m, "RDATE", z) if a <= t <= b}):
            if n in gone: continue
            x, y = (n.date(), (n + length).date()) if z is None else (n.replace(tzinfo=z), (n + length).replace(tzinfo=z))
            if self.meets(x, y, lo, hi): out.append(Occ(self, m, x, y, x))
        return out

    def rule_times(self, m, start, z, a, b):
        got = [start] if a <= start <= b else []                    # the first one counts, whatever the rule says
        for p in m.all("RRULE"):
            v = p.value
            u = re.search(r"UNTIL=([0-9TZ]+)", v, re.I)
            if u:
                t = read_time(u[1].upper())
                t = dt.datetime.combine(t, dt.time(23, 59, 59)) if is_day(t) else self.naive(t, z) if z and u[1].upper().endswith("Z") else t.replace(tzinfo=None)
                v = v.replace(u[0], "UNTIL=" + t.strftime("%Y%m%dT%H%M%S"))
            try: got += rules.rrulestr(v, dtstart=start).between(a, b, inc=True)[:5000]
            except (ValueError, TypeError, KeyError, AttributeError) as e: print("calendar: a rule for repeating was not understood:", p.value, e)
        return got

    @staticmethod
    def meets(s, e, lo, hi): s, e = instant(s), instant(e); return s < hi and (e > lo or s == e and s >= lo)

    # --- changes
    def copy(self): return Resource(copy.deepcopy(self.cal))
    def write(self): return self.cal.write()

    def override(self, occ):
        """The component to change when only this appearance is to change."""
        if occ.comp is not self.master: return occ.comp
        c = copy.deepcopy(occ.comp); c.drop("RRULE", "RDATE", "EXDATE")
        c.put("RECURRENCE-ID", *write_time(occ.rid)); self.set_span(c, occ.start, occ.end)
        self.cal.kids.append(c)
        return c

    def exclude(self, occ):
        """Take out one appearance."""
        m = self.master
        if occ.comp is not m: self.cal.kids = [k for k in self.cal.kids if k is not occ.comp]
        if m: m.props.append(Prop("EXDATE", *write_time(occ.rid))); self.touch(m)

    def end_before(self, occ):
        """Stop repeating before this appearance."""
        m, d = self.master, occ.rid
        last = (d - DAY).strftime("%Y%m%d") if is_day(d) else (d.astimezone(UTC) - dt.timedelta(seconds=1)).strftime("%Y%m%dT%H%M%SZ")
        m.put("RRULE", ";".join([x for x in m.get("RRULE").value.split(";") if not x.upper().startswith(("UNTIL=", "COUNT="))] + ["UNTIL=" + last]))
        keep = instant(d)
        self.cal.kids = [k for k in self.cal.kids if k.name != "VEVENT" or not k.get("RECURRENCE-ID") or instant(self.time(k, "RECURRENCE-ID")) < keep]
        self.touch(m)

    def set_span(self, comp, start, end):
        comp.drop("DURATION"); comp.put("DTSTART", *write_time(start)); comp.put("DTEND", *write_time(end))
        for t in (start, end):
            key = getattr(getattr(t, "tzinfo", None), "key", None)
            if key and key not in ("UTC", "Etc/UTC") and all(z.text("TZID") != key for z in self.cal.sub("VTIMEZONE")): self.cal.kids.insert(0, describe_zone(key, t.year))

    def move_all(self, occ, start, end):
        """Give every appearance the new time of this one, exceptions included."""
        m = self.master; s, _ = self.span(m)
        z = None if is_day(s) else s.tzinfo
        if is_day(s) != is_day(start):                               # from whole days to hours or back: exceptions lose their meaning
            shift = (start if is_day(start) else start.date()) - occ.first()
            first = (s if is_day(s) else s.astimezone(local()).date()) + shift
            new = first if is_day(start) else dt.datetime.combine(first, start.time(), start.tzinfo)
            self.set_span(m, new, new + (end - start)); m.drop("EXDATE", "RDATE")
            self.cal.kids = [k for k in self.cal.kids if k.name != "VEVENT" or k is m]
            return
        shift = self.naive(start, z) - self.naive(occ.start, z)
        back = lambda n: n.date() if z is None else n.replace(tzinfo=z)
        new = back(self.naive(s, z) + shift)
        self.set_span(m, new, back(self.naive(new, z) + (self.naive(end, z) - self.naive(start, z))))
        if not shift: return
        for name in ("EXDATE", "RDATE"):
            old = self.times(m, name, z); m.drop(name)
            m.props += [Prop(name, *write_time(back(t + shift))) for t in sorted(old)]
        for k in self.cal.sub("VEVENT"):
            if k is not m: k.put("RECURRENCE-ID", *write_time(back(self.naive(self.time(k, "RECURRENCE-ID"), z) + shift)))

    @staticmethod
    def touch(comp):
        t = dt.datetime.now(UTC).strftime("%Y%m%dT%H%M%SZ")
        comp.put("DTSTAMP", t); comp.put("LAST-MODIFIED", t)
        try: n = int(comp.text("SEQUENCE", "0"))
        except ValueError: n = 0
        comp.put("SEQUENCE", str(n + 1))


PRODID = "-//Cheetah//Calendar//EN"


def new_uid(): return str(uuid.uuid4()).upper()


def new_event(title, start, end):
    r = Resource(Comp("VCALENDAR", [Prop("VERSION", "2.0"), Prop("PRODID", PRODID)], [Comp("VEVENT", [Prop("UID", new_uid())])])); e = r.master; r.uid = e.text("UID")
    e.put("CREATED", dt.datetime.now(UTC).strftime("%Y%m%dT%H%M%SZ")); r.touch(e); e.put("SEQUENCE", "0"); e.put_text("SUMMARY", title); r.set_span(e, start, end)
    return r


def alarms(comp):
    """Seconds before the start for each reminder that is counted from the start."""
    out = []
    for a in comp.sub("VALARM"):
        t = a.get("TRIGGER")
        if t and t.params.get("RELATED", ["START"])[0].upper() == "START" and "P" in t.value.upper(): out.append(int(-read_span(t.value).total_seconds()))
    return out


def set_alarm(comp, seconds):
    """One reminder so long before the start; None for none."""
    comp.kids = [k for k in comp.kids if k.name != "VALARM"]
    if seconds is None: return
    d, s = divmod(abs(seconds), 86400); h, s = divmod(s, 3600)
    v = "P" + ("%dD" % d if d else "") + ("T" + ("%dH" % h if h else "") + ("%dM" % (s // 60) if s or not h else "") if h or s or not d else "")
    comp.kids.append(Comp("VALARM", [Prop("ACTION", "DISPLAY"), Prop("DESCRIPTION", comp.get("SUMMARY").value if comp.get("SUMMARY") else "Reminder"), Prop("TRIGGER", ("-" if seconds > 0 else "") + v)]))


def reminder_times(occ):
    """When to remind of this appearance."""
    out, base, end = [], instant(occ.start), instant(occ.end)
    for a in occ.comp.sub("VALARM"):
        t = a.get("TRIGGER")
        if not t: continue
        if "P" in t.value.upper(): out.append((end if t.params.get("RELATED", [""])[0].upper() == "END" else base) + read_span(t.value))
        elif not occ.res.repeats:
            try: out.append(instant(read_time(t.value, t.params)))
            except Bad: pass
    return out
