"""A CalDAV client (RFC 4791): finds a person's calendars and reads and writes their events.

Everything here waits for the network, so call it from a thread. The password only goes
to the server it was given for, or to another machine of the same domain that this one
names over an encrypted connection."""
import base64
import hashlib
import http.client
import os
import re
import socket
import ssl
import xml.etree.ElementTree as ET
import zlib
from urllib.parse import quote, unquote, urljoin, urlsplit, urlunsplit

D, C, CS, A = "{DAV:}", "{urn:ietf:params:xml:ns:caldav}", "{http://calendarserver.org/ns/}", "{http://apple.com/ns/ical/}"
NS = 'xmlns:d="DAV:" xmlns:c="urn:ietf:params:xml:ns:caldav" xmlns:cs="http://calendarserver.org/ns/" xmlns:a="http://apple.com/ns/ical/"'
MOST = 64 << 20                                                     # bytes in one answer


class Trouble(Exception):
    """Something to tell the user; code is the HTTP status, 0 if there was no answer."""
    def __init__(self, text, code=0): super().__init__(text); self.code = code


class Denied(Trouble): pass                                         # wrong name or password
class Changed(Trouble): pass                                        # somebody else changed it first
class Gone(Trouble): pass


def tidy(url):
    """What a person types as an address of a server, made whole."""
    url = url.strip()
    url = re.sub(r"^(webcal|caldav)(s?)://", lambda m: "https://", url, flags=re.I)
    if not re.match(r"https?://", url, re.I): url = "https://" + url
    p = urlsplit(url)
    if not p.hostname: raise Trouble("That is not the address of a server.")
    return urlunsplit((p.scheme.lower(), p.netloc.rsplit("@", 1)[-1], quote(unquote(p.path), safe="/:@!$&'()*+,;=~-._") or "/", p.query, ""))


def is_local(host): return host in ("localhost", "127.0.0.1", "::1")
def kin(host): return host if re.fullmatch(r"[\d.]+|.*:.*", host) else ".".join(host.split(".")[-(3 if re.search(r"\.(co|com|org|net|ac|gov|edu)\.[a-z]{2}$", host) else 2):])


class Client:
    def __init__(self, url, user="", password="", timeout=25):
        self.base, self.user, self.password, self.timeout = tidy(url), user, password, timeout
        self.con, self.where, self.scheme, self.nonce, self.count = None, None, None, {}, 0

    # --- HTTP
    def close(self):
        if self.con: self.con.close(); self.con = self.where = None

    def trusted(self, url):
        """Whether the password may go there."""
        a, b = urlsplit(self.base), urlsplit(url)
        if (a.scheme, a.netloc) == (b.scheme, b.netloc): return True
        return b.scheme == "https" and (a.hostname == b.hostname or a.scheme == "https" and kin(a.hostname) == kin(b.hostname))

    def once(self, method, url, body, headers):
        p = urlsplit(url); at = (p.scheme, p.netloc)
        for fresh in (False, True):                                  # a kept connection may have been closed by the server
            if self.where != at or fresh:
                self.close()
                port = p.port or (443 if p.scheme == "https" else 80)
                self.con = http.client.HTTPSConnection(p.hostname, port, timeout=self.timeout, context=ssl.create_default_context()) if p.scheme == "https" else http.client.HTTPConnection(p.hostname, port, timeout=self.timeout)
                self.where, fresh = at, True
            try:
                self.con.request(method, (p.path or "/") + ("?" + p.query if p.query else ""), body, headers)
                r = self.con.getresponse(); data = r.read(MOST + 1)
                if len(data) > MOST: raise Trouble("The server's answer is too large.")
                if r.will_close: self.close()
                if r.getheader("Content-Encoding", "").lower() == "gzip":
                    z = zlib.decompressobj(47); data = z.decompress(data, MOST)
                    if z.unconsumed_tail: raise Trouble("The server's answer is too large.")
                return r.status, r, data
            except ssl.SSLCertVerificationError as e: self.close(); raise Trouble("The identity of “%s” could not be verified: %s." % (p.hostname, e.verify_message or "the certificate is not valid"))
            except ssl.SSLError: self.close(); raise Trouble("No secure connection to “%s” could be made." % p.hostname)
            except socket.gaierror: self.close(); raise Trouble("The server “%s” was not found." % p.hostname)
            except (TimeoutError, socket.timeout): self.close(); raise Trouble("The server “%s” does not answer." % p.hostname)
            except (http.client.HTTPException, OSError) as e:
                self.close()
                if fresh: raise Trouble("There is no connection to “%s”: %s." % (p.hostname, getattr(e, "strerror", None) or str(e) or type(e).__name__))

    def sign(self, method, url):
        """The Authorization header, in the way the server asked for."""
        if not self.user or not self.trusted(url): return {}
        if self.scheme == "digest":
            n, p = self.nonce, urlsplit(url); uri = (p.path or "/") + ("?" + p.query if p.query else "")
            algo = n.get("algorithm", "MD5"); H = lambda s: getattr(hashlib, {"SHA-256": "sha256"}.get(algo.upper().replace("-SESS", ""), "md5"))(s.encode()).hexdigest()
            self.count += 1; nc, cn = "%08x" % self.count, os.urandom(8).hex()
            a1 = H("%s:%s:%s" % (self.user, n.get("realm", ""), self.password))
            if algo.upper().endswith("-SESS"): a1 = H("%s:%s:%s" % (a1, n["nonce"], cn))
            a2, qop = H("%s:%s" % (method, uri)), "auth" if "auth" in re.split(r"[ ,]+", n.get("qop", "")) else None
            v = H(":".join([a1, n["nonce"], nc, cn, qop, a2] if qop else [a1, n["nonce"], a2]))
            h = 'Digest username="%s", realm="%s", nonce="%s", uri="%s", response="%s", algorithm=%s' % (self.user.replace('"', '\\"'), n.get("realm", ""), n["nonce"], uri, v, algo)
            if qop: h += ', qop=auth, nc=%s, cnonce="%s"' % (nc, cn)
            if n.get("opaque"): h += ', opaque="%s"' % n["opaque"]
            return {"Authorization": h}
        return {"Authorization": "Basic " + base64.b64encode(("%s:%s" % (self.user, self.password)).encode()).decode()} if self.scheme == "basic" else {}

    def challenge(self, r):
        """Learn from a 401 how to sign. False if there is nothing new to try."""
        offers = r.headers.get_all("WWW-Authenticate") or []
        for o in offers:
            m = re.search(r"\bDigest\s+(.*)", o, re.I)
            if not m: continue
            n = {k.lower(): a or b for k, a, b in re.findall(r'(\w+)=(?:"([^"]*)"|([^\s,]+))', m[1])}
            if "nonce" not in n: continue
            again = self.scheme == "digest" and n.get("stale", "").lower() != "true"
            self.scheme, self.nonce, self.count = "digest", n, 0
            return not again
        if any(re.search(r"\bBasic\b", o, re.I) for o in offers) and self.scheme != "basic": self.scheme = "basic"; return True
        return False

    def ask(self, method, url, body=None, headers=None, ok=(200, 201, 204, 207)):
        """(status, headers, data, the address it came from in the end)."""
        url = urljoin(self.base, url)
        head = {"User-Agent": "Calendar/1.0 (CalDAV)", "Accept-Encoding": "gzip", **(headers or {})}
        if body is not None and not isinstance(body, bytes): body = body.encode()
        hops = tries = 0
        while True:
            status, r, data = self.once(method, url, body, {**head, **self.sign(method, url)})
            if status in (301, 302, 303, 307, 308) and r.getheader("Location"):
                to = urljoin(url, r.getheader("Location")); hops += 1
                if hops > 6 or urlsplit(to).scheme not in ("http", "https"): raise Trouble("The server sends requests round in circles.")
                if urlsplit(url).scheme == "https" and urlsplit(to).scheme == "http": raise Trouble("The server wants to go on without encryption.")
                url = to; continue
            if status == 401:
                tries += 1
                if self.user and self.trusted(url) and tries < 4 and self.challenge(r): continue
                raise Denied("The server did not accept the name or password.", 401)
            if status in ok: return status, r, data, url
            if status in (404, 410): raise Gone("The server has nothing at that address.", status)
            if status == 412: raise Changed("It was changed on the server in the meantime.", status)
            if status == 403: raise Trouble("The server does not allow this.", status)
            if status == 507: raise Trouble("There is no space left on the server.", status)
            raise Trouble("The server answered “%d %s”." % (status, r.reason or "error"), status)

    def dav(self, method, url, body, depth=0):
        """[(address, {property: element})] from a PROPFIND or REPORT."""
        _, _, data, at = self.ask(method, url, '<?xml version="1.0" encoding="utf-8"?>\n' + body, {"Content-Type": "application/xml; charset=utf-8", "Depth": str(depth)})
        try: root = ET.fromstring(data)
        except ET.ParseError: raise Trouble("The server does not seem to be a calendar server.")
        out = []
        for r in root.iter(D + "response"):
            href = r.findtext(D + "href")
            if not href: continue
            props = {}
            for s in r.findall(D + "propstat"):
                if " 200" in (s.findtext(D + "status") or " 200"): props.update((e.tag, e) for p in s.findall(D + "prop") for e in p)
            out.append((urljoin(at, href.strip()), props))
        return out

    # --- finding the calendars
    def principal(self):
        """(the person's own address, their calendars' folder), by the ways in the standard."""
        body = '<d:propfind %s><d:prop><d:current-user-principal/><c:calendar-home-set/><d:resourcetype/></d:prop></d:propfind>' % NS
        failed = None
        p = urlsplit(self.base)
        for u in dict.fromkeys((self.base, "/.well-known/caldav", "/remote.php/dav/", "/dav/", "/caldav/", "/")):
            try: rows = self.dav("PROPFIND", u, body)
            except Denied: raise
            except Trouble as e:
                if not e.code and u == self.base and not isinstance(e, Gone) and self.con is None: raise       # nobody there: no use asking again
                failed = failed or e; continue
            for at, props in rows:
                home = props.get(C + "calendar-home-set")
                if home is not None and home.findtext(D + "href"): return [urljoin(at, h.text.strip()) for h in home.findall(D + "href") if h.text]
                me = props.get(D + "current-user-principal")
                me = me is not None and me.findtext(D + "href")
                if me:
                    for at2, q in self.dav("PROPFIND", urljoin(at, me.strip()), body):
                        home = q.get(C + "calendar-home-set")
                        if home is not None: return [urljoin(at2, h.text.strip()) for h in home.findall(D + "href") if h.text]
                kind = props.get(D + "resourcetype")
                if kind is not None and kind.find(C + "calendar") is not None: return [at]
        raise Trouble("No calendars were found at “%s”. %s" % (p.hostname, failed or ""))

    def calendars(self):
        """What there is: dicts with url, name, color, readonly, tag."""
        body = ('<d:propfind %s><d:prop><d:resourcetype/><d:displayname/><a:calendar-color/><cs:getctag/><d:sync-token/><c:supported-calendar-component-set/><d:current-user-privilege-set/></d:prop></d:propfind>' % NS)
        out = {}
        for home in self.principal():
            for url, p in self.dav("PROPFIND", home, body, 1):
                kind = p.get(D + "resourcetype")
                if kind is None or kind.find(C + "calendar") is None or not self.trusted(url): continue
                sets = p.get(C + "supported-calendar-component-set")
                if sets is not None and len(sets) and "VEVENT" not in [c.get("name", "").upper() for c in sets]: continue       # to-do lists
                rights = p.get(D + "current-user-privilege-set")
                may = rights is None or any(rights.find(".//" + D + n) is not None for n in ("write", "write-content", "bind", "all"))
                txt = lambda t: (p[t].text or "").strip() if t in p else ""
                m = re.match(r"#[0-9a-fA-F]{6}", txt(A + "calendar-color"))
                out[url] = dict(url=url, name=txt(D + "displayname") or unquote(url.rstrip("/").rsplit("/", 1)[-1]), color=m[0].lower() if m else "", readonly=not may, tag=txt(CS + "getctag") or txt(D + "sync-token"))
        return list(out.values())

    # --- events
    def tags(self, url):
        """{address: etag} for the events of a calendar."""
        out = {}
        for u, p in self.dav("PROPFIND", url, '<d:propfind %s><d:prop><d:getetag/><d:resourcetype/></d:prop></d:propfind>' % NS, 1):
            kind = p.get(D + "resourcetype")
            if u.rstrip("/") == urljoin(self.base, url).rstrip("/") or kind is not None and kind.find(D + "collection") is not None: continue
            out[u] = p[D + "getetag"].text.strip() if D + "getetag" in p and p[D + "getetag"].text else ""
        return out

    def fetch(self, url, wanted):
        """[(address, etag, text)] of some events, a few at a time."""
        out = []
        for n in range(0, len(wanted), 60):
            some = wanted[n:n + 60]
            hrefs = "".join("<d:href>%s</d:href>" % urlsplit(u).path.replace("&", "&amp;").replace("<", "&lt;") for u in some)
            for u, p in self.dav("REPORT", url, '<c:calendar-multiget %s><d:prop><d:getetag/><c:calendar-data/></d:prop>%s</c:calendar-multiget>' % (NS, hrefs), 1):
                if C + "calendar-data" in p and p[C + "calendar-data"].text: out.append((u, (p[D + "getetag"].text or "").strip() if D + "getetag" in p else "", p[C + "calendar-data"].text))
        return out

    def put(self, url, text, etag=None):
        """Write an event; etag is the version it replaces, None for a new one. The new etag, or "" if the server does not say."""
        head = {"Content-Type": "text/calendar; charset=utf-8"}
        head.update({"If-Match": etag} if etag else {"If-None-Match": "*"} if etag is None else {})
        _, r, _, _ = self.ask("PUT", url, text, head)
        return r.getheader("ETag") or ""

    def delete(self, url, etag=None):
        try: self.ask("DELETE", url, None, {"If-Match": etag} if etag else {})
        except Gone: pass

    def download(self, tag=""):
        """A calendar published as one file: (text, tag), or None if it has not changed."""
        status, r, data, _ = self.ask("GET", self.base, None, {"If-None-Match": tag} if tag else {}, ok=(200, 304))
        return None if status == 304 else (data, r.getheader("ETag") or "")
