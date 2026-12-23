"""Where Dictionary looks words up.

Local   dictionaries in dictd's format, as Debian's dict-… packages install them. No
        server has to run. More can go in ~/.local/share/dictd.
Mythes  the thesauruses of the mythes-… packages, which office programs use too.
Server  a dictionary server (RFC 2229), only if the user has asked for one, because
        it is told every word that is looked up."""
import bisect
import difflib
import glob
import gzip
import os
import re
import socket
import struct
import zlib

B64 = {c: n for n, c in enumerate("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/")}
MOST = 4 << 20                                                      # bytes of one answer


class Trouble(Exception): pass


def number(s):
    n = 0
    for c in s: n = n * 64 + B64[c]
    return n


def fold(w): return " ".join(re.sub(r"[^\w\s']", " ", w.casefold()).split())


class Entry:
    """One explanation. links are the words it refers to, in {braces} in the text."""
    def __init__(self, word, text, source, kind="text"): self.word, self.text, self.source, self.kind = word, text, source, kind


class Source:
    name, key = "", ""
    def define(self, word): return []
    def begin(self, start, most=60): return []                       # words that begin like this
    def near(self, word): return []                                  # for a misspelt one


class Listed(Source):
    """A source with an index of all its words in memory, read when it is first needed."""
    _index = None

    def index(self):
        """[(folded word, word, where)], sorted"""
        if self._index is None:
            try: self._index = sorted(self.read_index())
            except (OSError, KeyError, ValueError) as e: print("dictionary: %s: %s" % (self.key, e)); self._index = []
            self.folded = [x[0] for x in self._index]
        return self._index

    def rows(self, word):
        rows = self.index(); w = fold(word); n = bisect.bisect_left(self.folded, w); out = []
        while n < len(rows) and rows[n][0] == w: out.append(rows[n]); n += 1
        return out

    def begin(self, start, most=60):
        rows = self.index(); w = fold(start); n = bisect.bisect_left(self.folded, w); out = []
        while w and n < len(rows) and rows[n][0].startswith(w) and len(out) < most:
            if rows[n][1] not in out: out.append(rows[n][1])
            n += 1
        return out

    def near(self, word):
        rows, w = self.index(), fold(word)
        if not w: return []
        a, b = bisect.bisect_left(self.folded, w[0]), bisect.bisect_left(self.folded, w[0] + "\U0010ffff")
        some = [f for f in self.folded[a:b] if abs(len(f) - len(w)) < 3]
        good = difflib.get_close_matches(w, some[:60000], 8, .72)
        return list(dict.fromkeys(rows[bisect.bisect_left(self.folded, g)][1] for g in good))


class Local(Listed):
    def __init__(self, index):
        self.path = index; base = index[:-6]; self.key = "dictd:" + os.path.basename(base)
        self.data = next((base + e for e in (".dict.dz", ".dict") if os.path.exists(base + e)), None)
        self.name = os.path.basename(base); self.heads = None
        if self.data:
            t = self.about("00databaseshort", "00-database-short")
            if t: self.name = t

    def about(self, *names):
        """What the dictionary says about itself; its first lines are quickly found."""
        with open(self.path, encoding="utf-8", errors="replace") as f:
            for l in f:
                p = l.rstrip("\n").split("\t")
                if len(p) >= 3 and p[0] in names: t = self.read(number(p[1]), number(p[2])); return " ".join(re.sub(r"^\s*00-?database-?short\s*", "", t).split())[:70]
                if l[0] > "0" and l[0].isalnum() and not l.startswith("0"): return ""
        return ""

    def read_index(self):
        out = []
        with open(self.path, encoding="utf-8", errors="replace") as f:
            for l in f:
                p = l.rstrip("\n").split("\t")
                if len(p) >= 3 and not p[0].startswith(("00-database", "00database")): out.append((fold(p[0]), p[3] if len(p) > 3 and p[3] else p[0], (p[1], p[2])))
        return out

    def read(self, at, n):
        """A piece of the data; dictzip files are cut in chunks so that this is quick."""
        if n > MOST: raise ValueError("an entry of %d bytes" % n)
        if self.data.endswith(".dict"):
            with open(self.data, "rb") as f: f.seek(at); return f.read(n).decode("utf-8", "replace")
        with open(self.data, "rb") as f:
            if self.heads is None: self.heads = self.chunks(f)
            if not self.heads:
                f.seek(0)
                with gzip.open(f) as z: z.seek(at); return z.read(n).decode("utf-8", "replace")
            size, begins = self.heads; a, b = at // size, (at + n - 1) // size; out = b""
            for k in range(a, min(b, len(begins) - 2) + 1): f.seek(begins[k]); out += zlib.decompressobj(-15).decompress(f.read(begins[k + 1] - begins[k]))
        return out[at - a * size:][:n].decode("utf-8", "replace")

    @staticmethod
    def chunks(f):
        """(chunk length, where each begins) of a dictzip file, () of a plain gzip file."""
        h = f.read(12)
        if h[:2] != b"\x1f\x8b": raise ValueError("not a compressed file")
        if not h[3] & 4: return ()
        extra = f.read(struct.unpack("<H", h[10:12])[0]); size = begins = None
        while len(extra) >= 4:
            n = struct.unpack("<H", extra[2:4])[0]
            if extra[:2] == b"RA": _, size, count = struct.unpack("<HHH", extra[4:10]); begins = struct.unpack("<%dH" % count, extra[10:10 + 2 * count])
            extra = extra[4 + n:]
        if not size: return ()
        for flag in (8, 16):
            if h[3] & flag:
                while f.read(1) not in (b"\0", b""): pass
        if h[3] & 2: f.read(2)
        at = [f.tell()]
        for n in begins: at.append(at[-1] + n)
        return size, at

    def define(self, word):
        out, seen = [], set()
        for _, w, at in self.rows(word):
            if at in seen: continue
            seen.add(at); out.append(Entry(w, self.read(number(at[0]), number(at[1])), self.name))
        return out


class Mythes(Listed):
    def __init__(self, idx):
        self.path, self.data = idx, idx[:-4] + ".dat"; self.lang = re.sub(r"^th_|_v\d$", "", os.path.basename(idx)[:-4]); self.key = "mythes:" + self.lang
        self.name = "Thesaurus" + ("" if self.lang.startswith("en") else " (%s)" % self.lang.replace("_", "-"))

    def read_index(self):
        with open(self.path, "rb") as f: self.enc = f.readline().decode("ascii", "replace").strip() or "utf-8"; f.readline(); t = f.read().decode(self.enc, "replace")
        return [(fold(w), w, int(n)) for w, _, n in (l.rstrip("\r").rpartition("|") for l in t.split("\n")) if w and n.isdigit()]

    def define(self, word):
        out = []
        for _, w, at in self.rows(word):
            with open(self.data, "rb") as f:
                f.seek(at); n = f.readline().decode(self.enc, "replace").strip().rpartition("|")[2]
                text = [f.readline().decode(self.enc, "replace").strip() for _ in range(min(200, int(n) if n.isdigit() else 0))]
            lines = []
            for l in text:
                kind, *words = l.split("|"); kind = kind.strip("()- "); by = {}
                for x in words:
                    m = re.fullmatch(r"(.*?)\s*\((\w[\w ]*)\)", x); x, how = (m[1], m[2]) if m else (x, "")
                    if x and fold(x) != fold(w): by.setdefault({"similar term": "", "generic term": "broader", "related term": "related", "antonym": "opposite"}.get(how, how), []).append(x)
                if by: lines.append((kind, by))
            if lines: out.append(Entry(w, lines, self.name, "thesaurus"))
        return out


class Server(Source):
    """Every question opens a connection of its own: servers close idle ones soon."""
    key = "server"

    def __init__(self, address="dict.org", database="*", timeout=8):
        host, _, port = address.strip().removeprefix("dict://").strip("/").partition(":")
        self.host, self.port, self.database, self.timeout, self.name = host, int(port) if port.isdigit() else 2628, database if re.fullmatch(r"[\w.+-]+|[*!]", database or "") else "*", timeout, host

    def ask(self, command):
        """[(code, text after it, lines that followed)] in answer to a command."""
        out = []
        try:
            with socket.create_connection((self.host, self.port), self.timeout) as s, s.makefile("rb") as f:
                got = 0

                def line():
                    nonlocal got
                    l = f.readline(MOST); got += len(l)
                    if not l: raise Trouble("“%s” has hung up." % self.host)
                    if got > MOST: raise Trouble("The answer of “%s” is too long." % self.host)
                    return l.decode("utf-8", "replace").rstrip("\r\n")

                def status():
                    l = line(); m = re.match(r"(\d{3})\s?(.*)", l)
                    if not m: raise Trouble("“%s” is not a dictionary server." % self.host)
                    return int(m[1]), m[2]
                code, text = status()
                if code != 220: raise Trouble("“%s” does not take questions now: %s" % (self.host, text))
                s.sendall(("CLIENT Dictionary\r\n%s\r\nQUIT\r\n" % command).encode()); status()
                while True:
                    code, text = status(); body = []
                    if code in (110, 114, 151, 152):
                        while (l := line()) != ".": body.append(l[1:] if l.startswith("..") else l)
                    out.append((code, text, body))
                    if code >= 200: break
        except socket.gaierror: raise Trouble("The server “%s” was not found." % self.host)
        except (TimeoutError, socket.timeout): raise Trouble("The server “%s” does not answer." % self.host)
        except OSError as e: raise Trouble("There is no connection to “%s”: %s." % (self.host, e.strerror or e))
        if out[-1][0] >= 400 and out[-1][0] not in (552, 554, 555): raise Trouble("“%s” answers: %s" % (self.host, out[-1][1]))
        return out

    @staticmethod
    def quoted(w): return '"%s"' % re.sub(r'[\x00-\x1f"\\]', " ", w)[:200]
    @staticmethod
    def parts(t): return [a or b for a, b in re.findall(r'"((?:[^"\\]|\\.)*)"|(\S+)', t)]

    def define(self, word):
        out = []
        for code, text, body in self.ask("DEFINE %s %s" % (self.database, self.quoted(word))):
            if code == 151: p = self.parts(text) + ["", "", ""]; out.append(Entry(p[0], "\n".join(body), p[2] or p[1]))
        return out

    def match(self, how, word):
        return list(dict.fromkeys(self.parts(l)[-1] for code, _, body in self.ask("MATCH %s %s %s" % (self.database, how, self.quoted(word))) if code == 152 for l in body if self.parts(l)))

    def near(self, word): return self.match(".", word)[:12]
    def databases(self): return [(p[0], p[-1]) for code, _, body in self.ask("SHOW DB") if code == 110 for p in map(self.parts, body) if p]


def folders(): return [os.path.join(os.environ.get("XDG_DATA_HOME") or os.path.expanduser("~/.local/share"), "dictd"), "/usr/local/share/dictd", "/usr/share/dictd"]


def installed():
    """The sources on this computer: dictionaries, then thesauruses."""
    out = {}
    for d in folders():
        for i in sorted(glob.glob(os.path.join(glob.escape(d), "*.index"))):
            try: s = Local(i)
            except (OSError, ValueError, KeyError, struct.error, zlib.error) as e: print("dictionary: %s: %s" % (i, e)); continue
            if s.data: out.setdefault(s.key, s)
    lang = (os.environ.get("LC_ALL") or os.environ.get("LC_MESSAGES") or os.environ.get("LANG") or "en_US").split(".")[0]
    th = [Mythes(i) for d in (os.environ.get("CHEETAH_MYTHES") or "/usr/share/mythes",) for i in sorted(glob.glob(os.path.join(d, "th_*.idx"))) if os.path.exists(i[:-4] + ".dat")]
    real = {}
    for t in sorted(th, key=lambda t: t.lang != lang): real.setdefault(os.path.realpath(t.path), t)     # en_GB is often a link to en_US
    for t in real.values(): out.setdefault(t.key, t)
    return list(out.values())


# --- making the text readable

SIGNS = {"[ae]": "æ", "[AE]": "Æ", "[oe]": "œ", "[=a]": "ā", "[=e]": "ē", "[=i]": "ī", "[=o]": "ō", "[=u]": "ū", "[eacute]": "é", "[`e]": "è", "['e]": "é", "[^e]": "ê", "[^a]": "â", "[^o]": "ô", '["o]': "ö", '["u]': "ü", '["a]': "ä", "[deg]": "°", "[amac]": "ā", "[emac]": "ē", "[imac]": "ī", "[omac]": "ō", "[umac]": "ū", "[acr]": "ă", "[ecr]": "ĕ", "[icr]": "ĭ", "[ocr]": "ŏ", "[ucr]": "ŭ", "[egrave]": "è", "[ccedil]": "ç", "[ntilde]": "ñ", "[ouml]": "ö", "[uuml]": "ü", "[auml]": "ä"}


def paragraphs(text):
    """[(indent, paragraph)]: lines that were only broken to fit a terminal are joined again."""
    text = re.sub(r"\[[=`'^\"]?\w{1,6}\]", lambda m: SIGNS.get(m[0], m[0]), text.expandtabs(8))
    out, last = [], None
    for l in text.split("\n"):
        t = l.strip()
        if not t: last = None; continue
        n = len(l) - len(l.lstrip()); sense = re.match(r"(?:(?:n|v|adj|adv|s|r)\s+)?(?:\d+|[a-z])[.:)]\s|\(\w\)\s|(?:n|v|adj|adv) :\s", t); note = t.startswith("[") and t.endswith("]")
        if last and not sense and not note and last[2] > 44 and (n == last[1] or last[3] and n > last[1]): out[-1][1] += " " + t; last = (None, n if last[3] else last[1], len(l), last[3] and n == last[1])
        else: out.append([n, t]); last = (None, n, len(l), bool(sense))
        if note: last = None
    return [tuple(x) for x in out]
