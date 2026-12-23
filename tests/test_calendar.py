#!/usr/bin/env python3
"""Calendar data: the text format, repeating events, time zones, and talking to a server."""
import datetime as dt
import os
import sys
import tempfile
import unittest
import zoneinfo

os.environ["TZ"] = "Europe/Berlin"
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import davserver                                                              # noqa: E402
from cheetah import caldav, calstore, ical                                              # noqa: E402

B = zoneinfo.ZoneInfo("Europe/Berlin")
at = lambda *a: dt.datetime(*a, tzinfo=B)


def res(body, extra=""): return ical.Resource(ical.parse("BEGIN:VCALENDAR\r\nVERSION:2.0\r\n%sBEGIN:VEVENT\r\nUID:x\r\n%s\r\nEND:VEVENT\r\nEND:VCALENDAR\r\n" % (extra, body.replace("\n", "\r\n")))[0])
def starts(r, lo, hi): return [o.start for o in sorted(r.occurrences(lo, hi), key=ical.Occ.sort)]


class Format(unittest.TestCase):
    def test_text_survives(self):
        t = "Tea; cake, and\nä long \\ line — " + "ü" * 200
        r = ical.new_event(t, at(2026, 1, 2, 10), at(2026, 1, 2, 11))
        w = r.write()
        self.assertTrue(all(len(l.encode()) <= 75 for l in w.split("\r\n")))
        self.assertEqual(ical.Resource(ical.parse(w)[0]).master.text("SUMMARY"), t)

    def test_unknown_fields_are_kept(self):
        r = res('DTSTART:20260102T090000Z\nATTENDEE;CN="Doe, Jane";PARTSTAT=ACCEPTED:mailto:j@example.org\nX-FOO;A=1:bar:baz')
        self.assertIn('ATTENDEE;CN="Doe, Jane";PARTSTAT=ACCEPTED:mailto:j@example.org', r.write().replace("\r\n ", ""))
        self.assertIn("X-FOO;A=1:bar:baz", r.write())

    def test_not_a_calendar(self):
        for t in ("", "hello", "BEGIN:VCALENDAR\nBEGIN:VEVENT\nEND:VEVENT"): self.assertRaises(ical.Bad, ical.parse, t)

    def test_split(self):
        c = ical.parse("BEGIN:VCALENDAR\nBEGIN:VEVENT\nUID:a\nDTSTART:20260101\nEND:VEVENT\nBEGIN:VEVENT\nUID:b\nDTSTART:20260102\nEND:VEVENT\nBEGIN:VEVENT\nUID:a\nRECURRENCE-ID:20260101\nDTSTART:20260103\nEND:VEVENT\nEND:VCALENDAR")[0]
        self.assertEqual({r.uid: len(r.cal.sub("VEVENT")) for r in ical.Resource.split(c)}, {"a": 2, "b": 1})


class Times(unittest.TestCase):
    def test_summer_time(self):
        r = res("DTSTART;TZID=Europe/Berlin:20260327T090000\nDTEND;TZID=Europe/Berlin:20260327T100000\nRRULE:FREQ=DAILY;COUNT=4")
        got = starts(r, at(2026, 3, 1), at(2026, 5, 1))
        self.assertEqual([t.hour for t in got], [9] * 4)
        self.assertEqual([t.astimezone(ical.UTC).hour for t in got], [8, 8, 7, 7])

    def test_other_names_for_zones(self):
        self.assertEqual(ical.zone("W. Europe Standard Time").key, "Europe/Berlin")
        self.assertEqual(ical.zone("/freeassociation.sourceforge.net/Europe/Paris").key, "Europe/Paris")
        z = "BEGIN:VTIMEZONE\r\nTZID:Odd\r\nBEGIN:STANDARD\r\nDTSTART:19700101T000000\r\nTZOFFSETFROM:+0530\r\nTZOFFSETTO:+0530\r\nEND:STANDARD\r\nEND:VTIMEZONE\r\n"
        self.assertEqual(starts(res("DTSTART;TZID=Odd:20260102T120000", z), at(2026, 1, 1), at(2026, 1, 9))[0].astimezone(ical.UTC).strftime("%H%M"), "0630")

    def test_described_zone_agrees(self):
        from dateutil import tz
        import io
        for name in ("Europe/Berlin", "America/New_York", "Australia/Sydney", "Asia/Tokyo"):
            z = tz.tzical(io.StringIO("".join(l + "\r\n" for l in ical.describe_zone(name, 2026).lines()))).get(name); real = zoneinfo.ZoneInfo(name)
            for d in range(0, 365, 5):
                t = dt.datetime(2026, 1, 1, 12) + dt.timedelta(days=d)
                self.assertEqual(t.replace(tzinfo=z).utcoffset(), t.replace(tzinfo=real).utcoffset(), (name, t))

    def test_whole_days(self):
        r = res("DTSTART;VALUE=DATE:20260105\nDTEND;VALUE=DATE:20260107")
        o, = r.occurrences(at(2026, 1, 6), at(2026, 1, 7))
        self.assertEqual((o.all_day, o.first(), o.last()), (True, dt.date(2026, 1, 5), dt.date(2026, 1, 6)))
        self.assertEqual(r.occurrences(at(2026, 1, 7), at(2026, 1, 8)), [])

    def test_until_midnight_is_one_day(self):
        o, = res("DTSTART;TZID=Europe/Berlin:20260105T200000\nDTEND;TZID=Europe/Berlin:20260106T000000").occurrences(at(2026, 1, 1), at(2026, 2, 1))
        self.assertEqual(o.last(), dt.date(2026, 1, 5))


class Repeats(unittest.TestCase):
    weekly = "DTSTART;TZID=Europe/Berlin:20260105T090000\nDTEND;TZID=Europe/Berlin:20260105T093000\nRRULE:FREQ=WEEKLY;UNTIL=20260202T080000Z\nEXDATE;TZID=Europe/Berlin:20260112T090000"
    lo, hi = at(2026, 1, 1), at(2026, 6, 1)

    def test_until_and_exceptions(self): self.assertEqual([t.day for t in starts(res(self.weekly), self.lo, self.hi)], [5, 19, 26, 2])

    def test_monthly(self):
        r = res("DTSTART;VALUE=DATE:20260130\nRRULE:FREQ=MONTHLY;BYDAY=-1FR")
        self.assertEqual([str(d) for d in starts(r, self.lo, at(2026, 4, 1))], ["2026-01-30", "2026-02-27", "2026-03-27"])

    def test_moved_one(self):
        r = res(self.weekly); o = sorted(r.occurrences(self.lo, self.hi), key=ical.Occ.sort)[1]
        c = r.override(o); r.set_span(c, at(2026, 1, 20, 14), at(2026, 1, 20, 15))
        r = ical.Resource(ical.parse(r.write())[0])
        self.assertEqual([(t.day, t.hour) for t in starts(r, self.lo, self.hi)], [(5, 9), (20, 14), (26, 9), (2, 9)])
        r.exclude(next(o for o in r.occurrences(self.lo, self.hi) if o.start.hour == 14))
        self.assertEqual([t.day for t in starts(r, self.lo, self.hi)], [5, 26, 2])

    def test_move_all(self):
        r = res(self.weekly.replace(";UNTIL=20260202T080000Z", ";COUNT=5")); o = sorted(r.occurrences(self.lo, self.hi), key=ical.Occ.sort)[1]
        r.move_all(o, o.start + dt.timedelta(hours=2), o.end + dt.timedelta(hours=3))
        got = sorted(r.occurrences(self.lo, self.hi), key=ical.Occ.sort)
        self.assertEqual([(x.start.day, x.start.hour, x.end.hour) for x in got], [(5, 11, 12), (19, 11, 12), (26, 11, 12), (2, 11, 12)])

    def test_stop_repeating(self):
        r = res(self.weekly); r.end_before(sorted(r.occurrences(self.lo, self.hi), key=ical.Occ.sort)[2])
        self.assertEqual([t.day for t in starts(r, self.lo, self.hi)], [5, 19])

    def test_to_whole_days(self):
        r = res("DTSTART;TZID=Europe/Berlin:20260105T090000\nDTEND;TZID=Europe/Berlin:20260105T093000\nRRULE:FREQ=WEEKLY;COUNT=2"); o = r.occurrences(self.lo, self.hi)[0]
        r.move_all(o, dt.date(2026, 1, 6), dt.date(2026, 1, 7))
        self.assertEqual([str(t) for t in starts(r, self.lo, self.hi)], ["2026-01-06", "2026-01-13"])

    def test_a_bad_rule_shows_the_first(self): self.assertEqual(len(starts(res("DTSTART:20260105T090000Z\nRRULE:FREQ=SOMETIMES"), self.lo, self.hi)), 1)


class Alarms(unittest.TestCase):
    def test_round_trip(self):
        for s in (0, 300, 5400, 86400, 90000, 172800):
            r = ical.new_event("x", at(2026, 1, 2, 10), at(2026, 1, 2, 11)); ical.set_alarm(r.master, s)
            r = ical.Resource(ical.parse(r.write())[0]); self.assertEqual(ical.alarms(r.master), [s])
            self.assertEqual(ical.reminder_times(r.occurrences(at(2026, 1, 1), at(2026, 2, 1))[0]), [at(2026, 1, 2, 10) - dt.timedelta(seconds=s)])


class Server(unittest.TestCase):
    auth = "basic"

    def setUp(self): self.h, self.s, self.url = davserver.serve(auth=self.auth); self.c = caldav.Client(self.url, "cat", "paws"); self.addCleanup(self.h.server_close); self.addCleanup(self.h.shutdown); self.addCleanup(self.c.close)

    def test_calendars_are_found(self):
        got = {c["name"]: c for c in self.c.calendars()}
        self.assertEqual(set(got), {"Work & Play", "Holidays"})
        self.assertEqual((got["Work & Play"]["color"], got["Work & Play"]["readonly"], got["Holidays"]["readonly"]), ("#1badf8", False, True))

    def test_wrong_password(self): self.assertRaises(caldav.Denied, caldav.Client(self.url, "cat", "dog").calendars)

    def test_events(self):
        cal = self.url + "/dav/cat/work/"; text = ical.new_event("Mjau & <co>", at(2026, 1, 2, 10), at(2026, 1, 2, 11)).write()
        tag = self.c.put(cal + "a.ics", text)
        self.assertEqual(self.c.tags(cal), {cal + "a.ics": tag})
        (u, e, t), = self.c.fetch(cal, [cal + "a.ics"]); self.assertEqual((u, e), (cal + "a.ics", tag)); self.assertEqual(ical.parse(t)[0].sub("VEVENT")[0].text("SUMMARY"), "Mjau & <co>")
        self.assertRaises(caldav.Changed, self.c.put, cal + "a.ics", text)              # it exists already
        new = self.c.put(cal + "a.ics", text, tag); self.assertNotEqual(new, tag)
        self.assertRaises(caldav.Changed, self.c.put, cal + "a.ics", text, tag)
        self.assertRaises(caldav.Changed, self.c.delete, cal + "a.ics", tag)
        self.c.delete(cal + "a.ics", new); self.c.delete(cal + "a.ics", new); self.assertEqual(self.c.tags(cal), {})
        with self.assertRaises(caldav.Trouble) as e: self.c.put(self.url + "/dav/cat/holidays/x.ics", text)
        self.assertEqual(e.exception.code, 403)

    def test_published_file(self):
        self.s.public = "BEGIN:VCALENDAR\nEND:VCALENDAR"; c = caldav.Client(self.url + "/public.ics")
        data, tag = c.download(); self.assertTrue(data.startswith(b"BEGIN")); self.assertIsNone(c.download(tag))


class DigestServer(Server): auth = "digest"


class Sync(unittest.TestCase):
    """Two computers with the same account."""

    def setUp(self):
        self.h, self.s, self.url = davserver.serve(); self.addCleanup(self.h.server_close); self.addCleanup(self.h.shutdown)
        self.a, self.b = self.computer(), self.computer()

    def computer(self):
        t = tempfile.TemporaryDirectory(); self.addCleanup(t.cleanup); st = calstore.Store(os.path.join(t.name, "c"))
        st.accounts.append(dict(id="acc", name="Cats", url=self.url, user="cat")); calstore._memory["acc"] = "paws"
        self.assertEqual(st.sync_now(), []); return st

    def work(self, st): return next(c for c in st.calendars if c.name == "Work & Play")
    def titles(self, st): st.cache.clear(); return sorted(o.title for o in st.occurrences(at(2026, 1, 1), at(2026, 2, 1)))
    def new(self, st, title="Tea"): r = ical.new_event(title, at(2026, 1, 2, 10), at(2026, 1, 2, 11)); st.put(self.work(st), r); return r

    def rename(self, st, old, title):
        cal = self.work(st); r = next(r for r in cal.res.values() if r.master.text("SUMMARY") == old).copy(); r.master.put_text("SUMMARY", title); r.touch(r.master); st.put(cal, r)

    def both(self): self.assertEqual(self.a.sync_now(), []); self.assertEqual(self.b.sync_now(), [])

    def test_there_and_back(self):
        self.new(self.a); self.both(); self.assertEqual(self.titles(self.b), ["Tea"])
        self.rename(self.b, "Tea", "Coffee"); self.b.sync_now(); self.a.sync_now(); self.assertEqual(self.titles(self.a), ["Coffee"])
        cal = self.work(self.a); self.a.delete(cal, next(iter(cal.res.values()))); self.assertEqual(self.titles(self.a), []); self.both()
        self.assertEqual((self.titles(self.b), self.s.cals["work"]["items"]), ([], {}))

    def test_nothing_new_asks_little(self):
        self.new(self.a); self.a.sync_now(); self.a.sync_now(); self.s.log.clear(); self.a.sync_now()
        self.assertNotIn("REPORT", [m for m, _ in self.s.log]); self.assertLessEqual(len([1 for m, _ in self.s.log if m == "PROPFIND"]), 6)

    def test_both_changed(self):
        self.new(self.a); self.both()
        self.rename(self.a, "Tea", "Green tea"); self.rename(self.b, "Tea", "Black tea"); self.a.sync_now()
        got = self.b.sync_now(); self.assertIn("Both versions", str(got[0][1])); self.a.sync_now(); self.b.sync_now()
        for st in (self.a, self.b): self.assertEqual(self.titles(st), ["Black tea (my version)", "Green tea"])

    def test_deleted_there_changed_here(self):
        self.new(self.a); self.both(); cal = self.work(self.a); self.a.delete(cal, next(iter(cal.res.values()))); self.rename(self.b, "Tea", "Milk"); self.both(); self.a.sync_now()
        self.assertEqual(self.titles(self.a), ["Milk"])

    def test_changed_there_deleted_here(self):
        self.new(self.a); self.both(); self.rename(self.b, "Tea", "Milk"); self.b.sync_now(); cal = self.work(self.a); self.a.delete(cal, next(iter(cal.res.values())))
        self.assertIn("kept", str(self.a.sync_now()[0][1])); self.a.sync_now(); self.assertEqual(self.titles(self.a), ["Milk"])

    def test_undone_deletion(self):
        r = self.new(self.a); self.both(); cal = self.work(self.a); r = next(iter(cal.res.values())); self.a.delete(cal, r); self.a.put(cal, r.copy()); self.both(); self.assertEqual(self.titles(self.b), ["Tea"])
        r = next(iter(cal.res.values())); self.a.delete(cal, r); self.both(); self.a.put(cal, r.copy()); self.both(); self.assertEqual(self.titles(self.b), ["Tea"])

    def test_no_network(self):
        self.s.fail = 503; self.new(self.a); self.assertEqual(self.a.sync_now()[0][1].code, 503); self.assertEqual(self.titles(self.a), ["Tea"])
        self.a.save(); again = calstore.Store(self.a.dir); self.assertEqual(self.titles(again), ["Tea"])
        self.s.fail = None; self.assertEqual(again.sync_now(), []); self.b.sync_now(); self.assertEqual(self.titles(self.b), ["Tea"])

    def test_refused(self):
        cal = next(c for c in self.a.calendars if c.name == "Holidays"); self.a.put(cal, ical.new_event("Mine", at(2026, 1, 2, 10), at(2026, 1, 2, 11)))
        self.assertIn("taken back", str(self.a.sync_now()[0][1])); self.assertEqual(self.titles(self.a), [])

    def test_calendar_removed_there(self): self.new(self.a); self.both(); del self.s.cals["work"]; self.a.sync_now(); self.assertEqual([c.name for c in self.a.calendars], ["Holidays"])

    def test_subscribed(self):
        e = ical.new_event("New Year", dt.date(2026, 1, 1), dt.date(2026, 1, 2)); self.s.public = e.write(); self.a.add(kind=calstore.FEED, name="Days", url=self.url + "/public.ics")
        self.assertEqual(self.a.sync_now(), []); self.assertEqual(self.titles(self.a), ["New Year"]); self.a.sync_now(); self.a.save(); self.assertEqual(self.titles(calstore.Store(self.a.dir)), ["New Year"])

    def test_export_import(self):
        self.new(self.a); self.new(self.a, "Cake"); home = self.b.add(name="Home"); self.assertEqual(self.b.import_text(home, self.a.export(self.work(self.a))), 2); self.assertEqual(self.titles(self.b), ["Cake", "Tea"])


    def test_a_surprise_does_not_hang(self):
        from gi.repository import GLib
        loop, got = GLib.MainLoop(), []; self.a.sync_now = lambda ask: 1 // 0
        GLib.timeout_add(5000, loop.quit); self.a.sync(lambda p: (got.extend(p), loop.quit()))
        import contextlib, io
        with contextlib.redirect_stderr(io.StringIO()): loop.run()
        self.a.flush(); self.assertEqual((len(got), self.a.busy), (1, False))


class Password(unittest.TestCase):
    def test_where_it_may_go(self):
        c = caldav.Client("https://caldav.example.com/x", "a", "b")
        for u, ok in (("https://caldav.example.com/y", 1), ("https://p42-caldav.example.com/", 1), ("http://caldav.example.com/", 0), ("https://example.org/", 0), ("https://caldav.example.com.evil.net/", 0)): self.assertEqual(c.trusted(u), bool(ok), u)
        c = caldav.Client("https://dav.firm.co.uk/", "a", "b"); self.assertFalse(c.trusted("https://other.co.uk/")); self.assertTrue(c.trusted("https://p1.firm.co.uk/"))
        self.assertFalse(caldav.Client("https://192.168.1.5/", "a", "b").trusted("https://192.168.9.5/"))

    def test_addresses(self):
        for a, b in (("cloud.example.org", "https://cloud.example.org/"), ("webcal://x.org/a b.ics", "https://x.org/a%20b.ics"), ("http://localhost:5232/u/", "http://localhost:5232/u/"), ("https://me:pw@x.org", "https://x.org/")): self.assertEqual(caldav.tidy(a), b)
        self.assertRaises(caldav.Trouble, caldav.tidy, "https://")

    def test_nobody_there(self):
        with self.assertRaises(caldav.Trouble) as e: caldav.Client("http://127.0.0.1:9", "a", "b", 3).calendars()
        self.assertIn("no connection", str(e.exception))


if __name__ == "__main__": unittest.main()
