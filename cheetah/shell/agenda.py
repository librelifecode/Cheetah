"""What Calendar has written down for the menu bar: the days with events, and reminders.

Calendar leaves a short file with the next weeks each time something changes, so the
menu bar need not know about calendars. Now and then it starts Calendar without a
window, to ask the servers for news and to write the file afresh."""
import json
import os
import time

from ..config import conf
from ..ui import Gio, GLib, spawn

LATER = 600                                                         # seconds until a reminder that was put off


class Agenda:
    def __init__(self, shell):
        self.shell, self.days, self.reminders, self.servers, self.made = shell, {}, [], False, 0
        self.dir = os.path.join(GLib.get_user_data_dir(), "cheetah", "calendars"); self.file, self.mark = (os.path.join(self.dir, n) for n in ("upcoming.json", "reminded"))
        try: self.seen = os.stat(self.mark).st_mtime
        except OSError: self.seen = 0
        self.seen = max(self.seen, time.time() - 43200); self.fresh = True      # what was missed while the computer was off
        self.asked = time.monotonic() - 1e6; self.begun = time.monotonic(); self.later = []
        self.monitor = Gio.File.new_for_path(self.file).monitor_file(Gio.FileMonitorFlags.WATCH_MOVES, None); self.monitor.connect("changed", lambda *a: self.soon())
        self.wait = 0; self.read()

    def soon(self):
        if self.wait: GLib.source_remove(self.wait)
        self.wait = GLib.timeout_add(150, self.read)

    def read(self):
        self.wait = 0
        try:
            with open(self.file, encoding="utf-8") as f: d = json.load(f)
            self.days, self.reminders, self.servers, self.made = d["days"], d["reminders"], d.get("servers", False), d["made"]
        except (OSError, ValueError, KeyError): self.days, self.reminders, self.servers, self.made = {}, [], False, 0
        self.check(); return False

    def check(self):
        """Called as every minute begins."""
        now = time.time()
        for r in self.reminders:
            if self.seen < r["at"] <= now and (r["start"] > now or now - r["at"] < 900): self.show(r)
        for t, r in [x for x in self.later if x[0] <= now]: self.later.remove((t, r)); self.show(r)
        if any(self.seen < r["at"] <= now for r in self.reminders):
            try:
                with open(self.mark, "w"): pass
            except OSError: pass
        self.seen = max(self.seen, now)
        if not self.made or time.monotonic() - self.begun < 45: return
        n = conf.get("calendar", "sync") * 60
        if (self.servers and n and time.monotonic() - self.asked >= n - 5) or now - self.made > 72000 and time.monotonic() - self.asked > 3600: self.asked = time.monotonic(); spawn("cheetah-calendar", "--sync")

    def show(self, r):
        t = time.localtime(r["start"]); left = round((r["start"] - time.time()) / 60)
        hour = time.strftime("%H:%M" if conf.get("menubar", "clock_24h") else "%-I:%M %p", t)
        when = time.strftime("%A, %-d %B", t) if r["all_day"] else "Now" if -1 <= left <= 0 else "At %s, in %d %s" % (hour, left, "minute" if left == 1 else "minutes") if 0 < left < 60 else hour if t[:3] == time.localtime()[:3] else time.strftime("%A, ", t) + hour

        def click(key):
            if key == "later": self.later.append((time.time() + LATER - 5, r))
            else: spawn("cheetah-calendar", "--date", time.strftime("%Y-%m-%d", t))
        self.shell.notifier.show("Calendar", r["title"], GLib.markup_escape_text(when + ("\n" + r["place"] if r["place"] else "")), "cheetah-calendar", ("default", "", "later", "In 10 Minutes"), timeout=0, clicked=click)

    def today(self):
        """[(time or "", title)] of what is still ahead today."""
        now = time.strftime("%H:%M"); return [(w, t) for w, t, _ in self.days.get(time.strftime("%Y-%m-%d"), []) if not w or w >= now]
