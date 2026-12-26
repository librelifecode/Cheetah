"""Films on web pages, such as YouTube's, for Player. yt-dlp finds where the picture and the sound are.

What it finds is good for a few hours only. So a playlist keeps the address of the page, with "ytdl://" in
front of it (as mpv writes it too), and each one is looked up when its turn comes."""
import json
import os
import re
import shutil
from urllib.parse import unquote, urlsplit

from .media import AUDIO, VIDEO
from .ui import GLib, run_async

MARK = "ytdl://"
SITES = ("youtube.com", "youtu.be", "youtube-nocookie.com", "vimeo.com", "dailymotion.com", "dai.ly", "twitch.tv", "soundcloud.com", "bilibili.com", "tiktok.com")
# First what comes in short pieces (HLS), picture and sound apart or together, then whole files. YouTube also has files
# in the "dash" container, and GStreamer cannot jump in those: they get stuck. So they are taken only if there is nothing else.
WHOLE = "[protocol~='^https?$'][container!$=?_dash]"
FORMAT = "bv*[protocol^=m3u8]+ba[protocol^=m3u8]/b[protocol^=m3u8]/bv*%s+ba%s/b%s/bv*+ba/b/ba" % (WHOLE, WHOLE, WHOLE)
ORDER = "res:1080,vcodec:h264,acodec:aac"                            # sharp enough for most screens, and light to show
RUNTIMES = "--js-runtimes", "node", "--js-runtimes", "quickjs"       # YouTube needs one; without these yt-dlp looks for deno only
MOST = 200                                                           # of a list


def is_page(uri): return uri.startswith(MARK)
def plain(uri): return uri[len(MARK):] if is_page(uri) else uri


def page(address):
    """The entry for a playlist, or None if this is no web address."""
    a = plain(address.strip())
    if "://" not in a: a = "https://" + a
    try: u = urlsplit(a); host = u.hostname
    except ValueError: return None
    return MARK + a if u.scheme in ("http", "https") and host and "." in host and not re.search(r"\s", a) else None


def known(address):
    """Whether this is a page of a site that is known to hide its films, and not a file."""
    try: u = urlsplit(address); host = (u.hostname or "").lower()
    except ValueError: return False
    return u.scheme in ("http", "https") and any(host == s or host.endswith("." + s) for s in SITES) and not u.path.lower().endswith(AUDIO + VIDEO)


def name_of(uri):
    """What to call an address until more is known."""
    if is_page(uri): return re.sub(r"^https?://(www\.)?", "", plain(uri))
    try: u = urlsplit(uri); path = u.path if u.scheme in ("http", "https") else uri
    except ValueError: return uri
    return os.path.splitext(os.path.basename(unquote(path).rstrip("/")))[0] or uri


def tool():
    """yt-dlp. One that people installed for themselves goes first: Debian's is often too old, and the desktop's own PATH may leave theirs out."""
    return shutil.which("yt-dlp", path=os.path.expanduser("~/.local/bin")) or shutil.which("yt-dlp")


class Found:
    """What a page has: parts, [(address, headers)] with the picture first; or entries, [(page, title, seconds)]."""
    title, artist, seconds, parts, entries = "", "", 0, (), ()


def read(text, asked=""):
    """Found, from what yt-dlp prints. Raises ValueError if there is nothing to play."""
    d = json.loads(text)
    if not isinstance(d, dict): raise ValueError("nothing")
    f = Found(); f.title, f.artist, f.seconds = d.get("title") or "", d.get("artist") or d.get("uploader") or d.get("channel") or "", d.get("duration") or 0
    if d.get("_type") in ("playlist", "multi_video"):
        for e in d.get("entries") or ():
            p = page(e.get("webpage_url") or e.get("url") or "") if e else None
            if p and p != asked: f.entries += (p, e.get("title") or name_of(p), e.get("duration") or 0),
    else:
        f.parts = tuple((p["url"], {str(k): str(v) for k, v in (p.get("http_headers") or {}).items()}) for p in d.get("requested_formats") or [d] if re.match("https?://", p.get("url") or ""))[:2]
    if not f.parts and not f.entries: raise ValueError("nothing")
    return f


def reason(err):
    """The last complaint of yt-dlp, without its advice on reporting it."""
    rows = [l for l in err.splitlines() if l.startswith("ERROR:")]
    if not rows: return ""
    t = re.sub(r"\x1b\[[\d;]*m", "", rows[-1][6:]).strip()
    t = re.sub(r"^\[[^\]]*\]\s*(\S+:\s)?", "", t)
    return re.split(r"; please report|\s*Use --|\s*See  ?http|\. Confirm you are on the latest", t)[0].strip()[:300]


class Lookup:
    """Ask yt-dlp about a page. done(found, None) or done(None, why) follows on the main loop, unless stop() comes first."""

    def __init__(self, uri, done):
        self.uri, self.done, self.job, self.tool = uri, done, None, tool()
        if self.tool: self.ask(RUNTIMES)
        else: GLib.idle_add(self.tell, None, "The program yt-dlp finds the videos on web pages, and it is not installed. Install the package yt-dlp and try again.")

    def ask(self, more):
        self.job = run_async([self.tool, "--dump-single-json", "--flat-playlist", "--no-playlist", "--playlist-items", "1:%d" % MOST, "--no-warnings", "--socket-timeout", "20",
                              *more, "-f", FORMAT, "-S", ORDER, "--", plain(self.uri)], self.answered)

    def answered(self, code, out, err):
        if not self.done: return
        if code and "no such option" in err: self.ask(()); return     # a yt-dlp from before it needed them
        try: found = read(out, self.uri)
        except (ValueError, KeyError, TypeError, AttributeError):
            why = reason(err) or "yt-dlp found no video or music on this page."
            self.tell(None, why.rstrip(".") + ".\n\nSites change often. If this goes on, a newer yt-dlp may help: see Cheetah Help."); return
        self.tell(found, None)

    def tell(self, found, why):
        done, self.done = self.done, None
        if done: done(found, why)
        return False

    def stop(self):
        self.done = None
        if self.job: self.job.force_exit()
