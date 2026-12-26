"""Playing music and movies: the part of Player that has no window.

Movies are not handed to a video sink of the X server. Such a sink paints into a
window of its own, on its own time (and, inside Xephyr, straight onto the screen of
the desktop outside), so the picture trails behind when its window is moved. Here
every frame arrives as a plain image instead, already converted and scaled down by
GStreamer's own threads, and the program paints it like anything else it draws."""
import bisect
import os
import random
import re
import threading
import urllib.request

import cairo
import gi

gi.require_version("Gst", "1.0"); gi.require_version("GstVideo", "1.0")
from gi.repository import GLib, Gst, GstVideo                       # noqa: E402

AUDIO = (".mp3", ".ogg", ".oga", ".opus", ".flac", ".wav", ".m4a", ".aac", ".wma", ".aif", ".aiff", ".ape", ".mpc", ".wv", ".mid", ".mka", ".ac3")
VIDEO = (".mp4", ".m4v", ".mkv", ".webm", ".avi", ".mov", ".mpg", ".mpeg", ".ogv", ".wmv", ".flv", ".3gp", ".ts", ".m2ts", ".vob")
LISTS = (".m3u", ".m3u8", ".pls")
SUBTITLES = (".srt", ".ass", ".ssa", ".vtt", ".sub")
F_COLOR = 0x400                                              # GstPlayFlags has no binding
SECOND = Gst.SECOND
RING = 48 << 20                                              # bytes kept of a file on the web, so that the reader can move about in it


def on_web(uri): return uri.startswith(("http:", "https:"))


def in_pieces(uri):
    """Whether a web server gives any part of this file. A radio station does not. Takes a moment."""
    try:
        with urllib.request.urlopen(urllib.request.Request(uri, headers={"Range": "bytes=0-0", "User-Agent": "Cheetah Player"}), timeout=6) as r:
            return r.status == 206 and r.headers.get("Content-Range", "").rpartition("/")[2].strip().isdigit()
    except Exception: return False                                  # GStreamer will say what is wrong, if anything is


def clock(ns):
    s = max(0, int(ns // SECOND)); h, s = divmod(s, 3600)
    return "%d:%02d:%02d" % (h, *divmod(s, 60)) if h else "%d:%02d" % divmod(s, 60)


def expand(paths):
    """Folders and playlists become the tracks in them."""
    from .finder.model import natural
    out = []
    for p in paths:
        if "://" in p: out.append(p)
        elif os.path.isdir(p):
            for d, dirs, files in os.walk(p):
                dirs.sort(key=natural)
                out += [os.path.join(d, f) for f in sorted(files, key=natural) if f.lower().endswith(AUDIO + VIDEO)]
        elif p.lower().endswith(LISTS): out += read_list(p)
        elif os.path.exists(p): out.append(p)
    return out


def read_list(path):
    out = []
    try:
        with open(path, encoding="utf-8-sig", errors="replace") as f: lines = [l.strip() for l in f]
    except OSError: return out
    for l in lines:
        if path.lower().endswith(".pls"):
            if not l.lower().startswith("file"): continue
            l = l.partition("=")[2].strip()
        if not l or l.startswith("#"): continue
        if "://" in l: out.append(l)
        else:
            l = os.path.join(os.path.dirname(path), l)
            if os.path.exists(l): out.append(l)
    return out


def subtitles_for(path):
    """movie.srt or movie.en.srt beside movie.mkv, if there is one."""
    folder, stem = os.path.dirname(path) or ".", os.path.splitext(os.path.basename(path))[0]
    try: names = sorted(os.listdir(folder), key=lambda n: (len(n), n))
    except OSError: return None
    return next((os.path.join(folder, n) for n in names if n.startswith(stem + ".") and n.lower().endswith(SUBTITLES)), None)


def _moment(t):
    """Nanoseconds in "1:02:03,450", "02:03.450" or the like."""
    n = 0
    for part in t.strip().replace(",", ".").split(":"): n = n * 60 + float(part)
    return int(n * SECOND)


def _styled(t):
    """The text of a subtitle as Pango markup. Slanted and bold words stay so; other marks go."""
    t = re.sub(r"\{[^}]*\}", "", t).replace("\\N", "\n").replace("\\n", "\n").replace("\\h", " ")
    for a, b in (("&lt;", "<"), ("&gt;", ">"), ("&nbsp;", " "), ("&amp;", "&")): t = t.replace(a, b)
    out, now = [], []
    for bit in re.split(r"(</?[A-Za-z][^<>]*>)", t):
        m = re.fullmatch(r"<(/?)([ibu])>", bit, re.I)
        if m:
            k = m.group(2).lower()
            if not m.group(1) and k not in now: now.append(k); out.append("<%s>" % k)
            elif m.group(1) and k in now:                          # marks may cross in the file, but not here
                while now: j = now.pop(); out.append("</%s>" % j); j == k and now.clear()
        elif not re.fullmatch(r"</?[A-Za-z][^<>]*>", bit): out.append(GLib.markup_escape_text(bit))
    return "".join(out).rstrip() + "".join("</%s>" % k for k in reversed(now))


def read_subtitles(path, fps=0):
    """The lines in a file of subtitles, as [(start, end, markup)] in order of time. Raises OSError, or ValueError if there are none."""
    with open(path, "rb") as f: raw = f.read(20 << 20)
    text = None
    for code in ("utf-16",) if raw[:2] in (b"\xff\xfe", b"\xfe\xff") else ("utf-8-sig", "cp1252", "latin-1"):
        try: text = raw.decode(code); break
        except UnicodeDecodeError: continue
    out, text = [], (text or "").replace("\r\n", "\n").replace("\r", "\n")
    if "[Events]" in text:                                         # SubStation Alpha
        order = []
        for l in text.partition("[Events]")[2].split("\n"):
            kind, _, rest = l.partition(":")
            if kind == "Format": order = [x.strip() for x in rest.split(",")]
            elif kind == "Dialogue" and {"Start", "End", "Text"} <= set(order):
                v = dict(zip(order, rest.split(",", len(order) - 1)))
                try: out.append((_moment(v["Start"]), _moment(v["End"]), _styled(v.get("Text", ""))))
                except (KeyError, ValueError): continue
    elif re.match(r"\s*\{\d+\}\{\d+\}", text):                     # MicroDVD, which counts pictures
        for a, b, t in re.findall(r"^\{(\d+)\}\{(\d+)\}(.*)$", text, re.M):
            if a == b == "1" and re.fullmatch(r"[\d.]+", t.strip()): fps = float(t); continue
            k = SECOND / (fps or 23.976); out.append((int(int(a) * k), int(int(b) * k), _styled(t.replace("|", "\n"))))
    else:                                                          # SubRip and WebVTT
        when = re.compile(r"\s*((?:\d+:)?\d+:\d+[.,]\d+)\s*-->\s*((?:\d+:)?\d+:\d+[.,]\d+)")
        for block in re.split(r"\n[ \t]*\n", text):
            rows = block.split("\n")
            for i, l in enumerate(rows):
                m = when.match(l)
                if m: out.append((_moment(m.group(1)), _moment(m.group(2)), _styled("\n".join(rows[i + 1:]).strip()))); break
    out = sorted(x for x in out if x[2] and x[1] > x[0])
    if not out: raise ValueError(path)
    return out


def fit_in(size, box):
    """The largest (w, h) with the shape of size inside box."""
    k = min(box[0] / size[0], box[1] / size[1])
    return max(2, round(size[0] * k)), max(2, round(size[1] * k))


class Order:
    """Which track comes after which, in order or shuffled."""

    def __init__(self, shuffle=False, repeat="none"): self.shuffle, self.repeat, self.seq = shuffle, repeat, []

    def reset(self): self.seq = []

    def _shuffled(self, n, first=None):
        s = random.sample(range(n), n)
        if first in s: s.remove(first); s.insert(0, first)
        return s

    def step(self, now, n, by=1):
        """The place to go to from now (-1 for none) in a list of n, or None at the end."""
        if not n: return None
        if self.shuffle:
            if len(self.seq) != n: self.seq = self._shuffled(n, now)
            k = (self.seq.index(now) if now in self.seq else -1) + by
            if 0 <= k < n: return self.seq[k]
            if self.repeat != "all": return None
            self.seq = self._shuffled(n)
            return self.seq[0 if by > 0 else -1]
        to = now + by
        if 0 <= to < n: return to
        return to % n if self.repeat == "all" else None

    def peek(self, now, n):
        """What will follow by itself, if that is certain already."""
        if self.repeat == "one": return now if 0 <= now < n else None
        if self.shuffle and (len(self.seq) != n or now not in self.seq or self.seq.index(now) + 1 >= n): return None
        return self.step(now, n)


class Engine:
    """Plays one address at a time. tell(what, …) is always called on the main loop, with
    "frame", "shape", "measured", "tags", "cover", "levels", "state", "moved", "tracks", "ended" or "error"."""

    def __init__(self, tell):
        Gst.init(None)
        self.tell, self.uri, self.want, self.speed = tell, None, "stopped", 1.0
        self.lines, self.file, self.reading = [], None, True          # subtitles from a file, and its name; whether any are wanted
        self._streams, self._picked, self._changing = [], {"audio": 0, "text": 0}, None      # what the movie has, which of each kind is on, and the place where that is being changed
        self.length, self.can_seek, self.live = 0, True, False
        self.video, self.shape, self.fps = False, None, 0.0           # shape: the size a movie wants to be shown at
        self.picture, self.box, self.asked = None, None, None         # picture: a cairo image of the present frame
        self.coming, self._handed = None, None                        # the address to go on with, without a gap
        self._fresh, self._lock, self._info, self._caps = None, threading.Lock(), None, None
        self._seeking, self._next_seek, self._scrubbing = False, None, False
        self.pipe, self._loud, self._mute, self._levels = None, 1.0, False, False
        self._parts, self._waiting = (), {}                           # where the picture and the sound of an address come from, if elsewhere; and how full each one's buffer is
        self._build()

    def _build(self):
        """A pipeline for each address: one that is used again keeps streams of the last movie, and trips over them."""
        if self.pipe: self.pipe.set_state(Gst.State.NULL); self.bus.remove_signal_watch()
        if len(self._parts) == 2: self._pair()
        else: self._single()
        self.bus = self.pipe.get_bus(); self.bus.add_signal_watch(); self.bus.connect("message", self._message)
        self.set_volume(self._loud); self.set_mute(self._mute); self.watch_levels(self._levels)

    def _single(self):
        self.pipe = self._sound = Gst.ElementFactory.make("playbin3", None)         # the older playbin locks up when subtitles change while a movie rests
        if not self.pipe: raise RuntimeError("The package gstreamer1.0-plugins-base is missing.")
        self.pipe.set_property("video-sink", self._screen())
        self.pipe.set_property("audio-filter", self._filter())
        self._flags(~F_COLOR, 0)             # no extra pass over every frame for colours nobody changes
        name = os.environ.get("CHEETAH_AUDIO_SINK")
        if name: a = Gst.ElementFactory.make(name, None); a.set_property("sync", True); self.pipe.set_property("audio-sink", a)
        self.pipe.connect("about-to-finish", self._soon_over); self.pipe.connect("source-setup", self._dress)

    def _pair(self):
        """For a movie whose picture and sound are two files. (playbin3 would take the second one as its subtitles, but then it never ends, or aborts the program.)"""
        make = Gst.ElementFactory.make
        self.pipe = Gst.Pipeline.new(None); self._sound = make("volume", None)
        name = os.environ.get("CHEETAH_AUDIO_SINK"); out = make(name or "autoaudiosink", None)
        if name: out.set_property("sync", True)
        sound = [e for e in (make("queue", None), make("audioconvert", None), make("audioresample", None), self._filter(), make("audioconvert", None), self._sound, make("audioconvert", None), make("audioresample", None), out) if e]
        for (uri, _), kind, chain in zip(self._parts, (Gst.StreamType.VIDEO, Gst.StreamType.AUDIO), ([make("queue", None), make("videoconvert", None), self._screen()], sound)):
            src = make("uridecodebin3", None); src.set_property("uri", uri); src.set_property("use-buffering", True); src.set_property("ring-buffer-max-size", RING); src.connect("source-setup", self._dress)
            src.connect("select-stream", lambda s, c, stream, kind=kind: int(bool(stream.get_stream_type() & kind)))
            for e in [src, *chain]: self.pipe.add(e)
            for x, y in zip(chain, chain[1:]): x.link(y)
            src.connect("pad-added", self._joined, chain[0].get_static_pad("sink"), "video" if kind == Gst.StreamType.VIDEO else "audio")

    @staticmethod
    def _joined(src, pad, to, kind):
        if pad.get_name().startswith(kind) and not to.is_linked(): pad.link(to)

    def _dress(self, _, source):
        """On a streaming thread: some sites only answer a program that introduces itself as yt-dlp says."""
        headers = next((h for u, h in self._parts if isinstance(source, Gst.URIHandler) and source.get_uri() == u), None)
        if not headers or not source.find_property("extra-headers"): return
        s = Gst.Structure.new_empty("extra-headers")
        for k, v in headers.items():
            if k.lower() == "user-agent": source.set_property("user-agent", v)
            elif k.lower() not in ("accept-encoding", "range", "host"): s.set_value(k, v)
        source.set_property("extra-headers", s)

    # --- the parts
    def _screen(self):
        make = Gst.ElementFactory.make
        b = Gst.Bin.new(None)
        turn, size, self.caps, self.sink = make("videoflip", None), make("videoconvertscale", None), make("capsfilter", None), make("appsink", None)
        if turn: turn.set_property("video-direction", 8)             # as the camera was held (GST_VIDEO_ORIENTATION_AUTO)
        size.set_property("n-threads", min(4, os.cpu_count() or 1))
        self.caps.set_property("caps", self._format())
        for k, v in (("max-buffers", 1), ("drop", True), ("emit-signals", True), ("qos", True), ("enable-last-sample", False)): self.sink.set_property(k, v)
        self.sink.connect("new-sample", self._arrived, "pull-sample"); self.sink.connect("new-preroll", self._arrived, "pull-preroll")
        chain = [e for e in (turn, size, self.caps, self.sink) if e]
        for e in chain: b.add(e)
        for x, y in zip(chain, chain[1:]): x.link(y)
        b.add_pad(Gst.GhostPad.new("sink", chain[0].get_static_pad("sink")))
        size.get_static_pad("sink").connect("notify::caps", self._shaped)
        return b

    def _filter(self):
        """Keeps voices at their pitch when the speed changes, and measures the bands for the visualizer."""
        make = Gst.ElementFactory.make
        tempo, self.spectrum = make("scaletempo", None), make("spectrum", None)
        chain = [e for e in (tempo, self.spectrum) if e]
        if not chain: return None
        if self.spectrum:
            for k, v in (("bands", 128), ("interval", 50 * Gst.MSECOND), ("threshold", -70), ("post-messages", False)): self.spectrum.set_property(k, v)
        b = Gst.Bin.new(None)
        for e in chain: b.add(e)
        for x, y in zip(chain, chain[1:]): x.link(y)
        b.add_pad(Gst.GhostPad.new("sink", chain[0].get_static_pad("sink"))); b.add_pad(Gst.GhostPad.new("src", chain[-1].get_static_pad("src")))
        return b

    def _flags(self, keep, add): Gst.util_set_object_arg(self.pipe, "flags", "0x%x" % (int(self.pipe.get_property("flags")) & keep | add))

    def watch_levels(self, on):
        self._levels = on
        if self.spectrum: self.spectrum.set_property("post-messages", on)

    # --- frames
    @staticmethod
    def _format(size=None): return Gst.Caps.from_string("video/x-raw,format=BGRx,pixel-aspect-ratio=1/1" + (",width=%d,height=%d" % size if size else ""))

    def _shaped(self, pad, _):
        """On a streaming thread: the movie says how large it is."""
        caps = pad.get_current_caps()
        i = GstVideo.VideoInfo.new_from_caps(caps) if caps else None
        if not i or not i.width or not i.height: return
        w, h = round(i.width * i.par_n / max(1, i.par_d)), i.height
        GLib.idle_add(self._new_shape, self.uri, (w, h), i.fps_n / i.fps_d if i.fps_d else 0.0)

    def _new_shape(self, uri, shape, fps):
        if uri == self.uri:
            self.fps, self.video = fps, True
            if self.lines and self._path.lower().endswith(".sub"):    # these count pictures, and only now is it known how long one lasts
                try: self.lines = read_subtitles(self._path, fps)
                except (OSError, ValueError): pass
            if shape != self.shape: self.shape = shape; self.asked = None; self._ask(); self.tell("shape")
        return False

    def show_in(self, w, h):
        """The room there is for the picture, in device pixels."""
        if (w, h) != self.box and w > 1 and h > 1: self.box = w, h; self._ask()

    def _ask(self):
        """Frames come no larger than they are shown. Enlarging is left to the display, which does it faster."""
        if not self.box or not self.shape: return
        size = fit_in(self.shape, self.box)
        if size[0] >= self.shape[0]: size = self.shape
        if size == self.asked: return
        self.asked = size; self.caps.set_property("caps", self._format(size))
        if self.want == "paused" and self.picture and self.can_seek: self.seek(self.position())      # the same frame again at the new size

    def _arrived(self, sink, pull):
        """On a streaming thread. Only the newest frame counts: a busy main loop skips some instead of falling behind."""
        s = sink.emit(pull)
        if s:
            with self._lock: waiting, self._fresh = self._fresh is not None, s
            if not waiting: GLib.idle_add(self._take, priority=GLib.PRIORITY_HIGH_IDLE)
        return Gst.FlowReturn.OK

    def _take(self):
        with self._lock: s, self._fresh = self._fresh, None
        if s is None or self.want == "stopped": return False
        caps = s.get_caps()
        if self._caps is None or not caps.is_equal(self._caps): self._caps, self._info = caps, GstVideo.VideoInfo.new_from_caps(caps)
        i, buf = self._info, s.get_buffer()
        p = self.picture
        if not p or (p.get_width(), p.get_height()) != (i.width, i.height): p = cairo.ImageSurface(cairo.FORMAT_RGB24, i.width, i.height)
        data = buf.extract_dup(0, buf.get_size())
        p.flush(); to = p.get_data()
        if len(data) < len(to): return False
        to[:] = data[:len(to)] if len(data) > len(to) else data
        p.mark_dirty(); self.picture = p
        self.tell("frame")
        return False

    # --- what the pipeline reports
    def _message(self, bus, m):
        t, T = m.type, Gst.MessageType
        if t == T.EOS: self.tell("ended")
        elif t == T.ERROR:
            e, _ = m.parse_error(); self._halt()
            miss = e.matches(Gst.CoreError.quark(), Gst.CoreError.MISSING_PLUGIN) or e.matches(Gst.StreamError.quark(), Gst.StreamError.CODEC_NOT_FOUND)
            self.tell("error", e.message, miss)
        elif t == T.TAG: self._tags(m.parse_tag())
        elif t == T.STREAM_COLLECTION: self._found(m.parse_stream_collection())
        elif t == T.STREAMS_SELECTED:
            if self._changing is not None and not self._later: self._later = GLib.timeout_add(300, self._changed)
            self.tell("tracks")
        elif t == T.STREAM_START and self._handed:
            self.uri, self._handed = self._handed, None; self._forget(); self._measured = True; self.tell("moved"); self._measure()
        elif t == T.ASYNC_DONE:
            self._seeking = False
            first = not self._measured
            if first or not self.length: self._measure(); self._measured = True
            if first and (self._picked["audio"] > 0 or self._of("text") and (self.lines or self._picked["text"])): self._change()      # not before: a choice that comes early can stop everything
            if self._next_seek is not None: ns, self._next_seek = self._next_seek, None; self.can_seek and self._seek(ns, not self._scrubbing)
            if self.speed != self._rate: self.seek(self.position())
        elif t == T.DURATION_CHANGED and self._measured: self._measure()
        elif t == T.STATE_CHANGED and m.src == self.pipe: self.tell("state")
        elif t == T.BUFFERING and not self.live:
            self._waiting[m.src.get_name()] = m.parse_buffering() < 100
            if self.want == "playing" and not self._scrubbing: self.pipe.set_state(Gst.State.PAUSED if any(self._waiting.values()) else Gst.State.PLAYING)
        elif t == T.CLOCK_LOST and self.want == "playing": self.pipe.set_state(Gst.State.PAUSED); self.pipe.set_state(Gst.State.PLAYING)
        elif t == T.ELEMENT and m.get_structure() and m.get_structure().get_name() == "spectrum": self.tell("levels", self.parse_levels(m.get_structure().to_string()))

    def _tags(self, l):
        new = {}
        for k in ("title", "artist", "album", "video-codec", "audio-codec", "container-format"):
            ok, v = l.get_string(k)
            if ok and v and self.tags.get(k) != v: new[k] = v
        ok, v = l.get_uint("bitrate")
        if ok and v and "bitrate" not in self.tags: new["bitrate"] = v
        if new: self.tags.update(new)
        if new.keys() & {"title", "artist", "album"}: self.tell("tags")
        for k in ("image", "preview-image"):
            ok, s = l.get_sample(k)
            if ok and not self.has_cover:
                b = s.get_buffer(); self.has_cover = True; self.tell("cover", bytes(b.extract_dup(0, b.get_size()))); break

    @staticmethod
    def parse_levels(s):
        """The band levels in a spectrum message. Lists of numbers inside one cannot be had any other way from Python."""
        i = s.find("magnitude=")
        if i < 0: return []
        a, b = s.find("{", i), s.find("}", i)
        if a < 0: a, b = s.find("<", i), s.find(">", i)
        try: return [float(x) for x in s[a + 1:b].replace("(float)", "").split(",")]
        except ValueError: return []

    def _measure(self):
        ok, n = self.pipe.query_duration(Gst.Format.TIME); self.length = n if ok and n > 0 else 0
        q = Gst.Query.new_seeking(Gst.Format.TIME); self.can_seek = bool(self.pipe.query(q) and q.parse_seeking()[1])
        self.video = bool(self._of("video")) and not self._still()
        self.tell("measured"); self.tell("tracks")

    def _still(self):
        """Some music files carry their cover as a film of one frame."""
        t = self._of("video")[0].get_tags()
        return bool(self.uri and self.uri.lower().endswith(AUDIO) and (not self.fps or t and t.get_sample("image")[0]))

    def _soon_over(self, pipe):
        """On a streaming thread: go straight on with the next song."""
        nxt = self.coming
        if nxt and not self.video and self.speed == 1 and not on_web(nxt) and not on_web(self.uri): self._handed = nxt; pipe.set_property("uri", nxt)

    # --- commands
    def _forget(self):
        self.tags, self.has_cover, self.length, self.video, self.shape, self.fps, self.can_seek, self._measured, self._rate = {}, False, 0, False, None, 0.0, True, False, 1.0
    tags, has_cover, _measured, _rate, _later, _ids, _started, _turn = {}, False, False, 1.0, 0, None, False, 0

    def _halt(self):
        if self._later: GLib.source_remove(self._later); self._later = 0
        self.pipe.set_state(Gst.State.NULL); self.want = "stopped"; self._started = False; self._turn += 1
        with self._lock: self._fresh = None
        self._seeking, self._next_seek, self._scrubbing, self._handed, self._changing, self._waiting = False, None, False, None, None, {}

    def expect(self, uri):
        """Stop, and take this as the present address, while it is being found out where that leads."""
        self._halt(); self._forget(); self.picture = None; self.lines, self.file, self._streams = [], None, []; self.uri = uri

    def load(self, uri, subtitles=None, parts=()):
        """subtitles: the path of a file of them. parts: where to get it, as [(address, headers)], if not from uri itself; with two, the first has the picture and the second the sound."""
        self._halt(); self._parts = tuple(parts); self._build(); self._forget(); self.picture = self.asked = None
        self.uri, self.want = uri, "playing"; self.lines, self.file = [], None
        if subtitles:
            try: self.open_subtitles(subtitles)
            except (OSError, ValueError): pass                       # a file that only looks like some
        self._streams, self._ids, self._picked = [], None, {"audio": 0, "text": 0 if self.reading else -1}
        self.caps.set_property("caps", self._format())
        if self._parts or not on_web(uri): self._start(self._parts[0][0] if self._parts else uri, bool(self._parts)); return
        turn = self._turn                                           # a file on the web is asked about first
        threading.Thread(target=lambda: GLib.idle_add(lambda ok: turn == self._turn and self._start(uri, ok), in_pieces(uri)), daemon=True).start()

    def _start(self, at, pieces):
        """pieces: it comes from the web, and any part of it can be had. Then a buffer to move about in is needed, or a jump can stop the film for good. A radio station does not play with one."""
        if len(self._parts) < 2:
            if pieces: self.pipe.set_property("ring-buffer-max-size", RING)
            self.pipe.set_property("uri", at)
        self._started = True; self.live = self.pipe.set_state(Gst.State.PLAYING if self.want == "playing" else Gst.State.PAUSED) == Gst.StateChangeReturn.NO_PREROLL

    def play(self): self.want = "playing"; self._scrubbing or not self._started or self.pipe.set_state(Gst.State.PLAYING)
    def pause(self): self.want = "paused"; self._started and self.pipe.set_state(Gst.State.PAUSED)
    def stop(self): self._halt(); self.length = 0; self.picture = None
    def close(self): self._halt(); self.uri = None; self.bus.remove_signal_watch(); self.tell = lambda *a: None

    def position(self):
        if self._next_seek is not None: return self._next_seek
        ok, n = self.pipe.query_position(Gst.Format.TIME)
        return n if ok else 0

    def _seek(self, ns, exact):
        F = Gst.SeekFlags
        self._seeking, self._rate = True, self.speed
        if not self.pipe.seek(self.speed, Gst.Format.TIME, F.FLUSH | (F.ACCURATE if exact else F.KEY_UNIT | F.SNAP_NEAREST), Gst.SeekType.SET, ns, Gst.SeekType.NONE, 0): self._seeking = False

    def seek(self, ns, exact=True):
        """While one jump is under way only the latest of the next ones is kept, so that dragging never piles up work."""
        ns = int(max(0, min(ns, self.length or ns)))
        if self._changing is not None: self._changing = ns
        if self.want == "stopped" or not self.can_seek: return ns
        if self._seeking or not self._measured: self._next_seek = ns      # nor is one begun before there is a first picture
        else: self._seek(ns, exact)
        return ns

    def scrub(self, ns):
        """Follow the pointer along the track: hold still and show the nearest picture."""
        if not self._scrubbing: self._scrubbing = True; self.pipe.set_state(Gst.State.PAUSED)
        return self.seek(ns, not self.video)

    def end_scrub(self, ns):
        self._scrubbing = False
        ns = self.seek(ns)
        if self.want == "playing": self.pipe.set_state(Gst.State.PLAYING)
        return ns

    def frame(self, by):
        """One picture on or back, standing still."""
        if not self.video or not self.can_seek: return
        if self.want == "playing": self.pause()
        if by > 0 and (self.sink if len(self._parts) == 2 else self.pipe).send_event(Gst.Event.new_step(Gst.Format.BUFFERS, 1, 1.0, True, False)): return
        self.seek(self.position() + by * SECOND / (self.fps or 25))

    def set_speed(self, v):
        self.speed = v
        if self.want != "stopped": self.seek(self.position())

    def set_volume(self, v): self._loud = v; self._sound.set_property("volume", v ** 3)
    def set_mute(self, on): self._mute = on; self._sound.set_property("mute", on)

    # --- soundtracks and subtitles
    def _of(self, kind):
        """The "video", "audio" or "text" streams of the movie."""
        T = Gst.StreamType; f = {"video": T.VIDEO, "audio": T.AUDIO, "text": T.TEXT}[kind]
        return [s for s in self._streams if s.get_stream_type() & f]

    def _found(self, c):
        new = [c.get_stream(i) for i in range(c.get_size())]
        if len(self._parts) == 2:                                   # each half tells of its own
            have = {s.get_stream_id() for s in new}; new = [s for s in self._streams if s.get_stream_id() not in have] + new
        self._streams = new; self.tell("tracks")

    def _change(self):
        """Go over to the streams that are picked."""
        if len(self._parts) == 2: return                            # there is one of each
        ids = [s.get_stream_id() for s in self._of("video")[:1]]
        for k, n in self._picked.items():
            l = self._of(k)
            if k == "text" and self.lines: n -= 1
            if l and n >= 0: ids.append(l[min(n, len(l) - 1)].get_stream_id())
        if ids == self._ids: return                                 # GStreamer would not answer
        self._ids = ids
        if self._changing is None: self._changing = self.position()
        self.pipe.send_event(Gst.Event.new_select_streams(ids)); self.seek(self._changing)

    def _changed(self):
        """Once more from the same place, so that the new ones are heard and read at once and not from the next line of the movie."""
        ns, self._changing, self._later = self._changing, None, 0
        if ns is not None: self.seek(ns)
        return False

    def tracks(self, kind):
        """The names of the "audio" or "text" streams. A file of subtitles comes first."""
        out = [self.file] if kind == "text" and self.lines else []
        for i, s in enumerate(self._of(kind)):
            t = s.get_tags()
            names = [t.get_string(k)[1] for k in ("title", "language-name", "language-code") if t.get_string(k)[0]] if t else []
            code = next((n for n in names), None)
            if code and len(code) in (2, 3): code = _language(code)
            out.append(code or "Track %d" % (i + 1))
        return out

    def track(self, kind):
        """The number of the one that is on, or -1."""
        return min(self._picked[kind], len(self.tracks(kind)) - 1)

    def pick_track(self, kind, n):
        if kind == "text": self.reading = n >= 0
        self._picked[kind] = n; self.tell("frame")
        if self.want != "stopped" and self._measured and self._of(kind): self._change()

    def open_subtitles(self, path):
        """Show the subtitles in a file. Raises OSError or ValueError."""
        self.lines, self.file, self._path = read_subtitles(path, self.fps), os.path.basename(path), path; self.pick_track("text", 0); self.tell("tracks")

    def line(self):
        """What the file of subtitles says at this moment, as markup, or ""."""
        if not self.lines or self._picked["text"] != 0: return ""
        at = self.position(); k = bisect.bisect_right(self.lines, at, key=lambda l: l[0])
        return "\n".join(l[2] for l in self.lines[max(0, k - 12):k] if l[1] > at)


def _language(code):
    try:
        gi.require_version("GstTag", "1.0")
        from gi.repository import GstTag
        return GstTag.tag_get_language_name(code) or code
    except (ImportError, ValueError): return code


class Teller:
    """Reads the names and lengths of files in the background, one after the other."""

    def __init__(self, found):
        self.found, self.d = found, None

    def ask(self, uris):
        if not uris: return
        if not self.d:
            try:
                gi.require_version("GstPbutils", "1.0")
                from gi.repository import GstPbutils
                self.d = GstPbutils.Discoverer.new(5 * SECOND)
            except (ImportError, ValueError, GLib.Error): return
            self.d.connect("discovered", self._got); self.d.start()
        for u in uris: self.d.discover_uri_async(u)

    def _got(self, d, info, err):
        if err: return
        tags = {}
        for s in info.get_stream_list():
            t = s.get_tags()
            for k in ("title", "artist", "album"):
                ok, v = t.get_string(k) if t else (False, None)
                if ok and v: tags.setdefault(k, v)
        self.found(info.get_uri(), info.get_duration(), tags)

    def close(self):
        if self.d: self.d.stop(); self.d = None
