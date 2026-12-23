"""The calendars on this computer, and keeping them in step with servers.

Every event is a file under ~/.local/share/cheetah/calendars. Changes are made there first
and sent afterwards, so everything works without a network too. If the same event was
changed here and on the server, both versions are kept."""
import datetime as dt
import fcntl
import hashlib
import json
import os
import shutil
import threading
import time
import uuid

from gi.repository import GLib

from . import caldav, ical

COLORS = ("#1f6fd6", "#d0342c", "#3a9d3f", "#e08a1e", "#8b4fc4", "#0f9a9a", "#c2458f", "#7a6a55")
LOCAL, DAV, FEED = "local", "dav", "feed"


def folder(): return os.path.join(GLib.get_user_data_dir(), "cheetah", "calendars")


def write(path, text):
    with open(path + ".new", "w", encoding="utf-8", newline="") as f: f.write(text)
    os.replace(path + ".new", path)


# --- passwords: in the keyring if there is one, else only until the program ends

_memory = {}


def _secret():
    import gi
    try: gi.require_version("Secret", "1"); from gi.repository import Secret
    except (ValueError, ImportError): return None, None
    return Secret, Secret.Schema.new("org.cheetah.Calendar", Secret.SchemaFlags.NONE, {"account": Secret.SchemaAttributeType.STRING})


def password(account, ask=True):
    """The password of an account, or None. With ask=False a locked keyring is left alone."""
    if account["id"] in _memory: return _memory[account["id"]]
    S, schema = _secret()
    if not S: return None
    try:
        s = S.Service.get_sync(S.ServiceFlags.OPEN_SESSION | S.ServiceFlags.LOAD_COLLECTIONS, None)
        for i in s.search_sync(schema, {"account": account["id"]}, S.SearchFlags.LOAD_SECRETS | S.SearchFlags.UNLOCK if ask else S.SearchFlags.LOAD_SECRETS, None):
            v = i.get_secret()
            if v: _memory[account["id"]] = v.get_text(); return _memory[account["id"]]
    except GLib.Error as e: print("calendar: keyring:", e.message)
    return None


def set_password(account, text):
    """True if it will still be known next time."""
    _memory[account["id"]] = text
    S, schema = _secret()
    if not S: return False
    try: return S.password_store_sync(schema, {"account": account["id"]}, S.COLLECTION_DEFAULT, "Calendar: %s at %s" % (account["user"], account["name"]), text, None)
    except GLib.Error as e: print("calendar: keyring:", e.message); return False


def forget_password(account):
    _memory.pop(account["id"], None)
    S, schema = _secret()
    try:
        if S: S.password_clear_sync(schema, {"account": account["id"]}, None)
    except GLib.Error as e: print("calendar: keyring:", e.message)


# --- calendars

class Calendar:
    KEEP = ("id", "kind", "name", "color", "account", "url", "readonly", "shown", "tag", "items")

    def __init__(self, store, **d):
        self.store, self.res = store, {}                            # {file name: Resource}
        self.id, self.kind, self.name, self.color, self.account, self.url = d.get("id") or uuid.uuid4().hex[:12], d.get("kind", LOCAL), d.get("name", "Calendar"), d.get("color") or COLORS[0], d.get("account", ""), d.get("url", "")
        self.readonly, self.shown, self.tag, self.error = d.get("readonly", False), d.get("shown", True), d.get("tag", ""), ""
        self.items = d.get("items", {})                              # {file name: {url, etag, state, gen}}; state is "", "put" or "delete"

    @property
    def dir(self): return os.path.join(self.store.dir, self.id)
    @property
    def editable(self): return self.kind != FEED and not self.readonly
    def path(self, name): return os.path.join(self.dir, name)
    def data(self): return {k: getattr(self, k) for k in self.KEEP}

    def load(self):
        for n in os.listdir(self.dir) if os.path.isdir(self.dir) else ():
            if not n.endswith(".ics") or self.items.get(n, {}).get("state") == "delete": continue
            try:
                with open(self.path(n), "rb") as f: cals = ical.parse(f.read())
            except (OSError, ical.Bad) as e: print("calendar: %s: %s" % (self.path(n), e)); continue
            if self.kind == FEED: self.res = {str(k): r for k, r in enumerate(r for c in cals for r in ical.Resource.split(c))}
            else: self.res[n] = ical.Resource(cals[0])

    def keep(self, name, text):
        """Note what an event is now. A text that cannot be read is kept, not shown."""
        os.makedirs(self.dir, exist_ok=True); write(self.path(name), text)
        try: self.res[name] = ical.Resource(ical.parse(text)[0])
        except ical.Bad: self.res.pop(name, None)

    def lose(self, name):
        self.res.pop(name, None); self.items.pop(name, None)
        if os.path.exists(self.path(name)): os.unlink(self.path(name))

    def name_of(self, res): return next((n for n, r in list(self.res.items()) if r is res or r.uid == res.uid), None)


class Store:
    def __init__(self, where=None):
        self.dir = where or folder()
        self.listeners, self.accounts, self.calendars, self.busy, self.again, self.saver, self.cache, self.problems = [], [], [], False, False, 0, {}, []
        self.lock = threading.RLock()
        self.load()

    # --- on disk
    def load(self):
        try:
            with open(os.path.join(self.dir, "calendars.json"), encoding="utf-8") as f: d = json.load(f)
        except FileNotFoundError: d = {}
        except (OSError, ValueError) as e: print("calendar:", e); d = {}
        self.accounts = d.get("accounts", []); self.calendars = [Calendar(self, **c) for c in d.get("calendars", [])]
        for c in self.calendars: c.load()

    def start(self):
        """The first calendar, for somebody who has none."""
        if not self.calendars: self.add(name="Home")

    def save(self):
        self.saver = 0
        os.makedirs(self.dir, mode=0o700, exist_ok=True)
        with self.lock: write(os.path.join(self.dir, "calendars.json"), json.dumps(dict(accounts=self.accounts, calendars=[c.data() for c in self.calendars]), ensure_ascii=False, indent=1))
        self.write_upcoming()
        return False

    def changed(self):
        self.cache.clear()
        if not self.saver: self.saver = GLib.timeout_add(400, self.save)
        for f in list(self.listeners): f()

    def flush(self):
        if self.saver: GLib.source_remove(self.saver); self.save()

    # --- looking
    def account(self, ident): return next((a for a in self.accounts if a["id"] == ident), None)

    def occurrences(self, lo, hi, hidden=False):
        """Sorted appearances between two moments."""
        k = lo, hi, hidden
        if k not in self.cache:
            out = []
            for c in self.calendars:
                if not (c.shown or hidden): continue
                for r in list(c.res.values()):
                    try: os_ = r.occurrences(lo, hi)
                    except (ical.Bad, ValueError, OverflowError, TypeError) as e: print("calendar: event %s: %s" % (r.uid, e)); continue
                    for o in os_: o.calendar = c; out.append(o)
            if len(self.cache) > 30: self.cache.clear()
            self.cache[k] = sorted(out, key=ical.Occ.sort)
        return self.cache[k]

    # --- changing
    def add(self, **d):
        d.setdefault("color", next((c for c in COLORS if all(x.color != c for x in self.calendars)), COLORS[len(self.calendars) % len(COLORS)]))
        c = Calendar(self, **d); self.calendars.append(c); self.changed(); return c

    def remove(self, cal):
        with self.lock: self.calendars = [c for c in self.calendars if c is not cal]
        shutil.rmtree(cal.dir, ignore_errors=True); self.changed()

    def remove_account(self, a):
        with self.lock: self.accounts = [x for x in self.accounts if x is not a]
        for c in [c for c in self.calendars if c.account == a["id"]]: self.remove(c)
        threading.Thread(target=forget_password, args=(a,), daemon=True).start()
        self.changed()

    def put(self, cal, res):
        """Write a new or changed event."""
        with self.lock:
            n = cal.name_of(res) or next((k for k, i in cal.items.items() if i.get("state") == "delete" and i.get("uid") == res.uid), None)      # back before the server heard it was gone
            if not n:
                n = hashlib.sha1(res.uid.encode()).hexdigest()[:24] + ".ics"
                cal.items[n] = dict(url="", etag=None, state="", gen=0)
            it = cal.items.setdefault(n, dict(url="", etag=None, state="", gen=0))
            if cal.kind == DAV: it["state"] = "put"; it["gen"] += 1
            cal.keep(n, res.write())
        self.changed(); self.push()

    def delete(self, cal, res):
        with self.lock:
            n = cal.name_of(res)
            if not n: return
            it = cal.items.get(n, {})
            if cal.kind == DAV and it.get("url"): cal.res.pop(n, None); it.update(state="delete", uid=res.uid); it["gen"] += 1      # the file goes when the server knows
            else: cal.lose(n)
        self.changed(); self.push()

    def move(self, a, b, res):
        c = res.copy(); self.delete(a, res); self.put(b, c)

    def import_text(self, cal, data):
        """How many events a file added."""
        rs = [r for c in ical.parse(data) for r in ical.Resource.split(c)]
        for r in rs: self.put(cal, r)
        return len(rs)

    def export(self, cal):
        """Everything in a calendar as one text."""
        out, seen = ical.Comp("VCALENDAR", [ical.Prop("VERSION", "2.0"), ical.Prop("PRODID", ical.PRODID), ical.Prop("X-WR-CALNAME", ical.escape(cal.name))]), set()
        for r in cal.res.values():
            for k in r.cal.kids:
                if k.name == "VTIMEZONE":
                    if k.text("TZID") in seen: continue
                    seen.add(k.text("TZID")); out.kids.insert(0, k)
                else: out.kids.append(k)
        return out.write()

    # --- servers
    def client(self, a, ask=True):
        p = password(a, ask)
        if p is None: raise caldav.Denied("The password for “%s” is needed." % a["name"], 401)
        return caldav.Client(a["url"], a["user"], p)

    def push(self):
        if any(i.get("state") for c in self.calendars for i in c.items.values()) and GLib.main_depth() > 0: GLib.timeout_add(800, lambda: self.sync() and False)

    def sync(self, done=None, ask=True):
        """Bring everything up to date on a thread, then call done(problems)."""
        if self.busy:
            self.again = True
            if done: GLib.timeout_add(300, lambda: self.busy or done(self.problems) and False)
            return
        self.busy, self.again = True, False
        for f in list(self.listeners): f()

        def finish(problems):
            self.busy, self.problems = False, problems
            self.changed()
            if done: done(problems)
            if self.again: self.sync()
            return False
        
        def work():
            try: problems = self.sync_now(ask)
            except Exception as e:                                   # whatever it was, the program must not wait for ever
                import traceback
                traceback.print_exc(); problems = [(dict(name="Calendar"), caldav.Trouble("Something went wrong: %s." % (str(e) or type(e).__name__)))]
            GLib.idle_add(finish, problems)
        threading.Thread(target=work, daemon=True).start()

    def sync_now(self, ask=True):
        """[(account or calendar, trouble)] after talking to every server."""
        os.makedirs(self.dir, mode=0o700, exist_ok=True)
        out = []
        with open(os.path.join(self.dir, ".lock"), "w") as l:
            try: fcntl.flock(l, fcntl.LOCK_EX | fcntl.LOCK_NB)
            except OSError: return []                                # another process is at it
            for a in list(self.accounts):
                c = None
                try: c = self.client(a, ask); self.sync_account(a, c, out)
                except caldav.Trouble as e:
                    if isinstance(e, caldav.Denied): _memory.pop(a["id"], None)
                    out.append((a, e))
                finally:
                    if c: c.close()
            for cal in [c for c in self.calendars if c.kind == FEED]:
                try: self.sync_feed(cal)
                except caldav.Trouble as e: out.append((cal, e))
        return out

    def sync_feed(self, cal):
        c = caldav.Client(cal.url)
        try: got = c.download(cal.tag if os.path.exists(cal.path("feed.ics")) else "")
        finally: c.close()
        if not got: return
        data, tag = got
        try: res = [r for x in ical.parse(data) for r in ical.Resource.split(x)]
        except ical.Bad: raise caldav.Trouble("There is no calendar at that address.")
        with self.lock:
            os.makedirs(cal.dir, exist_ok=True); write(cal.path("feed.ics"), data.decode("utf-8-sig", "replace")); cal.tag = tag
            cal.res = {str(k): r for k, r in enumerate(res)}

    def sync_account(self, a, client, out):
        for cal in [c for c in self.calendars if c.account == a["id"]]:
            for n in [n for n, i in cal.items.items() if i.get("state")]: self.send(cal, n, client, out)
        found = {c["url"]: c for c in client.calendars()}
        with self.lock:
            mine = {c.url: c for c in self.calendars if c.account == a["id"]}
            for u, f in found.items():
                if u not in mine:
                    if u in a.get("ignored", []): continue
                    mine[u] = Calendar(self, kind=DAV, account=a["id"], url=u, name=f["name"], color=f["color"] or next((k for k in COLORS if all(x.color != k for x in self.calendars)), COLORS[0]))
                    self.calendars = self.calendars + [mine[u]]
                mine[u].name, mine[u].readonly = f["name"], f["readonly"]
            for u, c in list(mine.items()):
                if u not in found and not any(i.get("state") for i in c.items.values()): self.calendars = [x for x in self.calendars if x is not c]; shutil.rmtree(c.dir, ignore_errors=True); del mine[u]
        for u, cal in mine.items():
            if u not in found or found[u]["tag"] and found[u]["tag"] == cal.tag: continue
            self.pull(cal, client)
            cal.tag = found[u]["tag"] if not any(i.get("state") for i in cal.items.values()) else ""

    def pull(self, cal, client):
        tags = client.tags(cal.url)
        with self.lock: have = {i["url"]: (n, i) for n, i in cal.items.items() if i.get("url")}
        new = client.fetch(cal.url, [u for u, t in tags.items() if u not in have or not have[u][1].get("state") and (not t or have[u][1].get("etag") != t)])
        with self.lock:
            for u, tag, text in new:
                n = have[u][0] if u in have else hashlib.sha1(u.encode()).hexdigest()[:24] + ".ics"
                if cal.items.get(n, {}).get("state"): continue       # changed here in the meantime
                cal.items[n] = dict(url=u, etag=tag or tags.get(u, ""), state="", gen=cal.items.get(n, {}).get("gen", 0)); cal.keep(n, text)
            for u, (n, i) in have.items():
                if u not in tags and not i.get("state"): cal.lose(n)

    def send(self, cal, name, client, out):
        """Take one change to the server."""
        with self.lock:
            it = cal.items.get(name)
            if not it or not it.get("state"): return
            state, gen, etag, res = it["state"], it["gen"], it["etag"], cal.res.get(name)
            url = it["url"] or cal.url.rstrip("/") + "/" + name
            text = res.write() if res else ""

        def settled(tag):
            with self.lock:
                it["url"], it["etag"] = url, tag
                if it["gen"] == gen: it["state"] = ""
        try:
            if state == "delete":
                client.delete(url, etag)
                with self.lock:
                    if it["gen"] == gen: cal.lose(name)
                    else: it["url"], it["etag"] = "", None               # it is back already
            elif res: settled(client.put(url, text, etag))
        except caldav.Changed:
            theirs = client.fetch(cal.url, [url])
            if state == "delete":                                    # they changed it, so it stays
                with self.lock: it["state"] = ""; it["etag"] = ""
                if theirs: cal.keep(name, theirs[0][2])
                out.append((cal, caldav.Trouble("An event you deleted was changed on the server, so it has been kept.")))
            elif not theirs: settled(client.put(url, text, None))    # they deleted it, we changed it
            else:
                with self.lock:
                    if theirs[0][2].strip() == text.strip(): it["state"], it["etag"] = "", theirs[0][1]; return
                    mine = res.copy(); uid = ical.new_uid()
                    for e in mine.cal.sub("VEVENT"): e.put("UID", uid); e.put_text("SUMMARY", e.text("SUMMARY") + " (my version)")
                    mine.uid = uid; n = hashlib.sha1(uid.encode()).hexdigest()[:24] + ".ics"
                    cal.items[n] = dict(url="", etag=None, state="put", gen=1); cal.keep(n, mine.write())
                    it.update(state="", etag=theirs[0][1]); cal.keep(name, theirs[0][2])
                self.send(cal, n, client, out)
                out.append((cal, caldav.Trouble("“%s” was changed here and on the server. Both versions have been kept." % (res.master.text("SUMMARY") if res.master else "An event"))))
        except caldav.Trouble as e:
            if e.code in (400, 403, 409, 413, 415):                  # the server will never take it
                with self.lock:
                    it["state"] = ""
                    if it["url"]: it["etag"] = "?"                    # fetch theirs again
                    else: cal.lose(name)
                out.append((cal, caldav.Trouble("A change was refused by the server and has been taken back. " + str(e), e.code)))
            else: raise

    # --- for the menu bar, which must not have to read all this
    def write_upcoming(self):
        now = ical.now(); day = now.date()
        lo = ical.start_of(day.replace(day=1) - 7 * ical.DAY); hi = ical.start_of(day + 70 * ical.DAY)
        days, remind = {}, []
        for o in self.occurrences(lo, hi):
            d, last = max(o.first(), lo.date()), min(o.last(), hi.date())
            while d <= last:
                when = "" if o.all_day or d != o.first() else o.start.astimezone(ical.local()).strftime("%H:%M")
                days.setdefault(d.isoformat(), []).append([when, o.title[:80], o.calendar.color]); d += ical.DAY
            if ical.instant(o.start) < now - ical.DAY: continue
            for t in ical.reminder_times(o):
                if now - dt.timedelta(hours=12) < t < now + 16 * ical.DAY: remind.append(dict(at=int(t.timestamp()), start=int(ical.instant(o.start).timestamp()), all_day=o.all_day, title=o.title[:120], place=o.comp.text("LOCATION")[:120]))
        write(os.path.join(self.dir, "upcoming.json"), json.dumps(dict(made=int(time.time()), servers=bool(self.accounts or any(c.kind == FEED for c in self.calendars)), days=days, reminders=sorted(remind, key=lambda r: r["at"])), ensure_ascii=False))
