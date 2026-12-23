#!/usr/bin/env python3
"""A tiny CalDAV server that keeps everything in memory. For tests only.

    davserver.py [PORT]      user "cat", password "paws", one calendar "Work"
"""
import hashlib
import os
import re
import sys
import threading
import xml.etree.ElementTree as ET
from base64 import b64decode
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from xml.sax.saxutils import escape

HOME = "/dav/cat/"


class Store:
    def __init__(self, auth="basic"):
        self.auth, self.lock, self.n, self.log, self.fail = auth, threading.Lock(), 0, [], None
        self.cals = {"work": dict(name="Work & Play", color="#1badf8ff", readonly=False, items={}), "holidays": dict(name="Holidays", color="", readonly=True, items={}), "todo": dict(name="Tasks", color="", readonly=False, items={}, kind="VTODO")}

    def put(self, cal, name, text): self.n += 1; self.cals[cal]["items"][name] = ('"%d"' % self.n, text)
    def tag(self, cal): return hashlib.md5(repr(sorted(self.cals[cal]["items"].items())).encode()).hexdigest()


class Handler(BaseHTTPRequestHandler):
    protocol_version, disable_nagle_algorithm, wbufsize = "HTTP/1.1", True, -1
    def log_message(self, *a): pass

    def reply(self, code, body="", **head):
        b = body.encode(); self.send_response(code)
        for k, v in head.items(): self.send_header(k.replace("_", "-"), v)
        self.send_header("Content-Length", str(len(b))); self.end_headers(); self.wfile.write(b)

    def known(self):
        a = self.headers.get("Authorization", "")
        if self.server.store.auth == "basic":
            if a.startswith("Basic ") and b64decode(a[6:]).decode() == "cat:paws": return True
            self.reply(401, "", WWW_Authenticate='Basic realm="cats"'); return False
        f = dict((k, x or y) for k, x, y in re.findall(r'(\w+)=(?:"([^"]*)"|([^\s,]+))', a)); H = lambda s: hashlib.md5(s.encode()).hexdigest()
        if a.startswith("Digest ") and f["response"] == H(":".join((H("cat:cats:paws"), "abc", f["nc"], f["cnonce"], "auth", H(self.command + ":" + self.path)))): return True
        self.reply(401, "", WWW_Authenticate='Digest realm="cats", nonce="abc", qop="auth,auth-int", algorithm=MD5'); return False

    def where(self):
        m = re.fullmatch(HOME + r"([^/]+)/([^/]*)", self.path)
        return (m[1], m[2]) if m and m[1] in self.server.store.cals else (None, None)

    def multi(self, rows): self.reply(207, '<?xml version="1.0"?><d:multistatus xmlns:d="DAV:" xmlns:c="urn:ietf:params:xml:ns:caldav" xmlns:cs="http://calendarserver.org/ns/" xmlns:a="http://apple.com/ns/ical/">%s</d:multistatus>' % "".join(
        "<d:response><d:href>%s</d:href><d:propstat><d:prop>%s</d:prop><d:status>HTTP/1.1 200 OK</d:status></d:propstat></d:response>" % (escape(h), p) for h, p in rows), Content_Type="application/xml")

    def go(self):
        s = self.server.store; body = self.rfile.read(int(self.headers.get("Content-Length") or 0)).decode()
        s.log.append((self.command, self.path))
        if self.path == "/public.ics":
            if self.headers.get("If-None-Match") == '"1"': return self.reply(304)
            return self.reply(200, s.public, ETag='"1"')
        if self.path == "/.well-known/caldav": return self.reply(301, "", Location="/dav/")
        if not self.known(): return
        if s.fail: return self.reply(s.fail)
        with s.lock: getattr(self, "x_" + self.command.lower())(s, body)

    do_PROPFIND = do_REPORT = do_PUT = do_DELETE = do_GET = go

    def x_propfind(self, s, body):
        cal, _ = self.where()
        if cal:
            rows = [(HOME + cal + "/", "<d:resourcetype><d:collection/><c:calendar/></d:resourcetype><cs:getctag>%s</cs:getctag>" % s.tag(cal))]
            return self.multi(rows + [(HOME + cal + "/" + n, "<d:resourcetype/><d:getetag>%s</d:getetag>" % escape(e)) for n, (e, t) in s.cals[cal]["items"].items()] if self.headers.get("Depth") == "1" else rows)
        if self.path == "/dav/": return self.multi([("/dav/", "<d:current-user-principal><d:href>/dav/me/</d:href></d:current-user-principal>")])
        if self.path == "/dav/me/": return self.multi([("/dav/me/", "<c:calendar-home-set><d:href>%s</d:href></c:calendar-home-set>" % HOME)])
        if self.path == HOME:
            return self.multi([(HOME, "<d:resourcetype><d:collection/></d:resourcetype>")] + [(HOME + k + "/", '<d:resourcetype><d:collection/><c:calendar/></d:resourcetype><d:displayname>%s</d:displayname><a:calendar-color>%s</a:calendar-color><cs:getctag>%s</cs:getctag>'
                '<c:supported-calendar-component-set><c:comp name="%s"/></c:supported-calendar-component-set><d:current-user-privilege-set><d:privilege><d:read/></d:privilege>%s</d:current-user-privilege-set>'
                % (escape(c["name"]), c["color"], s.tag(k), c.get("kind", "VEVENT"), "" if c["readonly"] else "<d:privilege><d:write/></d:privilege>")) for k, c in s.cals.items()])
        self.reply(404)

    def x_report(self, s, body):
        cal, _ = self.where(); want = [h.text.rsplit("/", 1)[-1] for h in ET.fromstring(body).iter("{DAV:}href")]
        self.multi([(HOME + cal + "/" + n, "<d:getetag>%s</d:getetag><c:calendar-data>%s</c:calendar-data>" % tuple(escape(x) for x in s.cals[cal]["items"][n])) for n in want if n in s.cals[cal]["items"]])

    def x_put(self, s, body):
        cal, n = self.where(); old = s.cals[cal]["items"].get(n) if cal else None
        if not cal: return self.reply(404)
        if s.cals[cal]["readonly"]: return self.reply(403)
        if self.headers.get("If-None-Match") == "*" and old or self.headers.get("If-Match") and (not old or old[0] != self.headers["If-Match"]): return self.reply(412)
        s.put(cal, n, body); self.reply(204 if old else 201, "", ETag=s.cals[cal]["items"][n][0])

    def x_delete(self, s, body):
        cal, n = self.where(); old = s.cals[cal]["items"].get(n) if cal else None
        if not old: return self.reply(404)
        if self.headers.get("If-Match") and old[0] != self.headers["If-Match"]: return self.reply(412)
        del s.cals[cal]["items"][n]; self.reply(204)


def serve(port=0, auth="basic"):
    """(server, its store, its address), already running."""
    h = ThreadingHTTPServer(("127.0.0.1", port), Handler); h.daemon_threads = True; h.store = Store(auth)
    threading.Thread(target=h.serve_forever, args=(.02,), daemon=True).start()
    return h, h.store, "http://127.0.0.1:%d" % h.server_port


if __name__ == "__main__":
    h, s, url = serve(int(sys.argv[1]) if len(sys.argv) > 1 else 0, os.environ.get("AUTH", "basic")); print(url, flush=True); threading.Event().wait()
