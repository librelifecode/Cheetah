"""Volume control through pactl (PulseAudio or PipeWire)."""
import json
import shutil

from gi.repository import Gio, GLib

from .ui import run_async


class Audio:
    def __init__(self):
        self.ok = bool(shutil.which("pactl"))
        self.volume, self.muted, self.sinks, self.sources, self.default, self.default_source = 0, False, [], [], "", ""
        self.input_volume, self.input_muted = 0, False
        self.listeners, self._timer, self._sub, self.closed = [], 0, None, False
        if self.ok:
            self.refresh()
            self._subscribe()

    def _subscribe(self):
        try: self._sub = Gio.Subprocess.new(["pactl", "subscribe"], Gio.SubprocessFlags.STDOUT_PIPE | Gio.SubprocessFlags.STDERR_SILENCE)
        except GLib.Error: return
        s = Gio.DataInputStream.new(self._sub.get_stdout_pipe())

        def line(st, res):
            try: l = st.read_line_finish_utf8(res)[0]
            except GLib.Error: l = None
            if self.closed: return
            if l is None:                                   # the sound server restarted
                GLib.timeout_add_seconds(5, lambda: self._subscribe() or self.refresh_soon())
                return
            if "sink" in l or "server" in l or "source" in l: self.refresh_soon()
            st.read_line_async(0, None, line)
        s.read_line_async(0, None, line)

    def close(self):
        self.listeners.clear(); self.closed = True
        if self._sub: self._sub.force_exit()

    def refresh_soon(self):
        if not self._timer: self._timer = GLib.timeout_add(50, self._tick)

    def _tick(self): self._timer = 0; self.refresh(); return False

    def refresh(self):
        run_async(["pactl", "-f", "json", "info"], self._info)

    def _info(self, st, out, err):
        try: i = json.loads(out)
        except ValueError: self.sinks = []; self._tell(); return
        self.default, self.default_source = i.get("default_sink_name", ""), i.get("default_source_name", "")
        run_async(["pactl", "-f", "json", "list", "sinks"], lambda s, o, e: self._list(o, True))
        run_async(["pactl", "-f", "json", "list", "sources"], lambda s, o, e: self._list(o, False))

    def _list(self, out, sink):
        try: items = json.loads(out)
        except ValueError: return
        found = []
        for s in items:
            if not sink and s["name"].endswith(".monitor"): continue
            found.append((s["name"], s.get("description") or s["name"]))
            if s["name"] == (self.default if sink else self.default_source):
                v = [int(c["value_percent"].strip("%")) for c in s.get("volume", {}).values()]
                pct = max(v) if v else 0
                if sink: self.volume, self.muted = pct, s.get("mute", False)
                else: self.input_volume, self.input_muted = pct, s.get("mute", False)
        if sink: self.sinks = found
        else: self.sources = found
        self._tell()

    def _tell(self):
        for f in list(self.listeners): f()

    def set(self, pct, source=False):
        pct = max(0, min(100, int(pct)))
        if source: self.input_volume = pct
        else:
            self.volume = pct
            if self.muted and pct: self.mute(False)
        run_async(["pactl", "set-%s-volume" % ("source" if source else "sink"), "@DEFAULT_%s@" % ("SOURCE" if source else "SINK"), "%d%%" % pct])
        self._tell()

    def mute(self, on=None, source=False):
        cur = self.input_muted if source else self.muted
        on = not cur if on is None else on
        if source: self.input_muted = on
        else: self.muted = on
        run_async(["pactl", "set-%s-mute" % ("source" if source else "sink"), "@DEFAULT_%s@" % ("SOURCE" if source else "SINK"), str(int(on))])
        self._tell()

    def choose(self, name, source=False):
        run_async(["pactl", "set-default-" + ("source" if source else "sink"), name], lambda *a: self.refresh())
