"""Records the screen, or a part of it, to a movie file. Used by Grab.

While a recording runs its process owns a name on the session bus. The menu bar watches
for that name to show the time, and anybody may ask it to stop."""
import os
import subprocess

import gi
gi.require_version("Gst", "1.0")
from gi.repository import Gio, GLib, Gst

NAME, PATH = "org.cheetah.Recording", "/org/cheetah/Recording"
XML = '<node><interface name="%s"><method name="Stop"/><method name="Seconds"><arg type="d" direction="out"/></method></interface></node>' % NAME
RATE = 30
SOUNDS = (("none", "None"), ("microphone", "Microphone"), ("computer", "What the computer plays"), ("both", "Both"))

# best first: (what must be there, ending, picture encoder, container, sound encoders)
FORMATS = (
    ("x264enc h264parse mp4mux", ".mp4", "x264enc pass=qual quantizer=21 speed-preset=veryfast tune=zerolatency key-int-max=60 ! video/x-h264,profile=high ! h264parse", "mp4mux", ("avenc_aac", "voaacenc", "fdkaacenc", "lamemp3enc")),
    ("vp8enc webmmux", ".webm", "vp8enc deadline=1 cpu-used=8 threads=4 end-usage=cq cq-level=14 target-bitrate=8000000 keyframe-max-dist=60", "webmmux", ("opusenc", "vorbisenc")),
    ("openh264enc h264parse mp4mux", ".mp4", "openh264enc bitrate=8000000 complexity=low gop-size=60 ! h264parse", "mp4mux", ("avenc_aac", "voaacenc", "lamemp3enc")),
    ("theoraenc oggmux", ".ogv", "theoraenc quality=52 speed-level=2", "oggmux", ("vorbisenc",)),
)


class Trouble(Exception): pass


def have(name): return Gst.ElementFactory.find(name) is not None


def pick_format():
    Gst.init(None)
    if not have("ximagesrc"): raise Trouble("Recording needs the package gstreamer1.0-plugins-good.")
    for need, end, video, mux, sounds in FORMATS:
        if all(have(n) for n in need.split()): return end, video, mux, next((s for s in sounds if have(s)), None)
    raise Trouble("Recording needs an encoder. The package gstreamer1.0-plugins-good has one.")


def even(rect, W, H):
    """The part of the screen inside its edges, with the even sizes encoders want."""
    x, y, w, h = rect or (0, 0, W, H)
    x0, y0, x1, y1 = max(0, int(x)), max(0, int(y)), min(W, int(x + w)), min(H, int(y + h))
    w, h = (x1 - x0) // 2 * 2, (y1 - y0) // 2 * 2
    return (x0, y0, w, h) if w >= 16 and h >= 16 else None


def monitor_device():
    """The sound server's name for what is being played."""
    try: n = subprocess.run(["pactl", "get-default-sink"], capture_output=True, text=True, timeout=3).stdout.strip()
    except (OSError, subprocess.SubprocessError): n = ""
    return n + ".monitor" if n else "@DEFAULT_MONITOR@"


def sound_sources(sound):
    out = []
    if sound in ("microphone", "both"): out.append("pulsesrc")
    if sound in ("computer", "both"): out.append('pulsesrc device="%s"' % monitor_device().replace('"', ""))
    return out


def describe(rect, pointer, fmt, sources):
    """The GStreamer pipeline as text. The file is set on the element called "out"."""
    end, video, mux, sound = fmt
    x, y, w, h = rect
    q = "queue max-size-time=3000000000 max-size-buffers=0 max-size-bytes=0"
    s = ("ximagesrc use-damage=false show-pointer=%s startx=%d starty=%d endx=%d endy=%d ! video/x-raw,framerate=%d/1 ! %s ! videoconvert ! video/x-raw,format=I420,colorimetry=%s ! %s ! queue ! mux. "
         % (str(bool(pointer)).lower(), x, y, x + w - 1, y + h - 1, RATE, q, "bt709" if end == ".mp4" else "bt601", video))      # what players take for granted
    if sources:
        tail = "audioconvert ! audioresample ! audio/x-raw,rate=48000,channels=2"
        if len(sources) == 1: s += "%s ! %s ! %s ! audioconvert ! %s ! queue ! mux. " % (sources[0], q, tail, sound)
        else: s += "audiomixer name=mix ! audioconvert ! %s ! queue ! mux. " % sound + "".join("%s ! %s ! %s ! mix. " % (a, q, tail) for a in sources)
    return s + "%s name=mux ! filesink name=out" % mux


class Recorder:
    """done(path, error) is called once, when the file is complete or nothing more can be done."""

    def __init__(self, path, rect, pointer, fmt, sound, done):
        self.path, self.done, self.reg, self.name, self.timer, self.ending = path, done, 0, 0, 0, False
        sources = sound_sources(sound)
        if sources and not have("pulsesrc"): raise Trouble("Recording sound needs the package gstreamer1.0-plugins-good.")
        if sources and not fmt[3]: raise Trouble("There is no encoder for sound. The package gstreamer1.0-libav has one.")
        try: self.pipe = Gst.parse_launch(describe(rect, pointer, fmt, sources))
        except GLib.Error as e: raise Trouble(e.message)
        self.pipe.get_by_name("out").set_property("location", path)
        bus = self.pipe.get_bus(); bus.add_signal_watch(); bus.connect("message", self.message)
        self.began = GLib.get_monotonic_time()
        if self.pipe.set_state(Gst.State.PLAYING) == Gst.StateChangeReturn.FAILURE:
            m = bus.pop_filtered(Gst.MessageType.ERROR); self.pipe.set_state(Gst.State.NULL); bus.remove_signal_watch()
            raise Trouble(m.parse_error()[0].message if m else "The recording could not be started.")
        self.publish()

    def publish(self):
        try:
            self.bus = Gio.bus_get_sync(Gio.BusType.SESSION, None)
            self.reg = self.bus.register_object(PATH, Gio.DBusNodeInfo.new_for_xml(XML).interfaces[0], self.call, None, None)
            self.name = Gio.bus_own_name_on_connection(self.bus, NAME, Gio.BusNameOwnerFlags.NONE, None, None)
        except GLib.Error as e: print("recording:", e.message)

    def seconds(self): return (GLib.get_monotonic_time() - self.began) / 1e6

    def call(self, con, sender, path, iface, method, args, inv):
        if method == "Seconds": inv.return_value(GLib.Variant("(d)", (self.seconds(),)))
        else: inv.return_value(None); self.stop()

    def stop(self):
        """Let the encoders finish, so that the file can be played."""
        if self.ending: return
        self.ending = True
        self.pipe.send_event(Gst.Event.new_eos())
        self.timer = GLib.timeout_add_seconds(15, lambda: self.finish(None) or False)

    def message(self, bus, m):
        if m.type == Gst.MessageType.EOS: self.finish(None)
        elif m.type == Gst.MessageType.ERROR: self.finish(m.parse_error()[0].message)

    def finish(self, error):
        if not self.done: return
        done, self.done = self.done, None
        if self.timer and GLib.main_context_default().find_source_by_id(self.timer): GLib.source_remove(self.timer)
        self.pipe.set_state(Gst.State.NULL); self.pipe.get_bus().remove_signal_watch()
        if self.reg: self.bus.unregister_object(self.reg)
        if self.name: Gio.bus_unown_name(self.name)
        if error and os.path.exists(self.path) and not os.path.getsize(self.path): os.unlink(self.path)
        done(self.path, error)


def stop_running():
    """Stop the recording some other process is making. False if there is none."""
    try: Gio.bus_get_sync(Gio.BusType.SESSION, None).call_sync(NAME, PATH, NAME, "Stop", None, None, Gio.DBusCallFlags.NO_AUTO_START, 3000, None)
    except GLib.Error: return False
    return True
