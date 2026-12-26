"""Calculator, with a paper tape and scientific keys."""
import math
from decimal import Decimal, DivisionByZero, InvalidOperation, Overflow, getcontext

from ..config import conf
from ..ui import HELP, WINDOW, App, Gdk, Gio, GLib, Gtk, Pango, Window, label, run, scrolled, vbox

getcontext().prec = 24
OPS = {"+": lambda a, b: a + b, "−": lambda a, b: a - b, "×": lambda a, b: a * b, "÷": lambda a, b: a / b, "xʸ": lambda a, b: Decimal(math.pow(a, b))}
LEVEL = {"+": 1, "−": 1, "×": 2, "÷": 2, "xʸ": 3}


class Engine:
    """A pocket calculator that respects × before +."""

    def __init__(self): self.memory = Decimal(0); self.rad = True; self.clear()

    def clear(self): self.text, self.exact, self.stack, self.fresh, self.error, self.last, self.tape = "0", None, [], True, False, None, []

    def value(self):
        if self.exact is not None: return self.exact                # more digits than the display shows
        try: return Decimal(self.text)
        except InvalidOperation: return Decimal(0)

    def show(self, d):
        if not d.is_finite(): raise InvalidOperation
        self.exact = d
        if d == 0: self.text = "0"
        else:
            d = d.normalize()
            e = d.adjusted()
            if e > 14 or e < -9: self.text = "{:.10E}".format(d).replace("E+", "e").replace("E-", "e-"); m, x = self.text.split("e"); self.text = (m.rstrip("0").rstrip(".") if "." in m else m) + "e" + x
            else: self.text = "{:f}".format(round(d, max(0, 14 - max(e, 0)))); self.text = self.text.rstrip("0").rstrip(".") if "." in self.text else self.text
        self.fresh = True

    def digit(self, c):
        if self.error: self.clear()
        self.exact = None
        if self.fresh: self.text = "0" if c != "." else "0."; self.fresh = False; self.text = c if c != "." else self.text; return
        if c == "." and "." in self.text or len(self.text) > 17: return
        self.text = c if self.text == "0" and c != "." else self.text + c

    def back(self):
        if self.fresh: return
        self.text = self.text[:-1] if len(self.text) > 1 and self.text[:-1] != "-" else "0"

    def _reduce(self, level):
        while len(self.stack) >= 2 and self.stack[-1] != "(" and LEVEL[self.stack[-1]] >= level:
            op, a = self.stack.pop(), self.stack.pop()
            self.show(OPS[op](a, self.value()))

    def guard(self, fn):
        try: fn()
        except (InvalidOperation, DivisionByZero, Overflow, ValueError, OverflowError, ZeroDivisionError): self.text, self.stack, self.error, self.fresh = "Error", [], True, True

    def operator(self, op):
        if self.error: return
        if self.fresh and self.stack and self.stack[-1] != "(" and not self.last: self.stack[-1] = op; return

        def go():
            self.tape.append("%s %s" % (self.text, op))
            self._reduce(LEVEL[op]); self.stack += [self.value(), op]; self.fresh = True; self.last = None
        self.guard(go)

    def equals(self):
        if self.error: return

        def go():
            if self.last and not self.stack: op, b = self.last; self.tape.append("%s %s %s" % (self.text, op, b)); self.show(OPS[op](self.value(), b))
            elif self.stack:
                self.tape.append(self.text)
                keep = (self.stack[-1], self.value()) if self.stack[-1] != "(" else None
                while self.stack:
                    if self.stack[-1] == "(": self.stack.pop(); continue
                    self._reduce(0)
                self.last = keep
            else: return
            self.tape.append("= " + self.text); self.tape.append("")
        self.guard(go)

    def paren(self, open_):
        if open_: self.stack.append("("); self.fresh = True
        elif "(" in self.stack: self.guard(lambda: (self._reduce(0), self.stack.pop()))

    def unary(self, name):
        if self.error: return
        ang = lambda x: x if self.rad else math.radians(x)
        out = lambda x: x if self.rad else math.degrees(x)
        clean = lambda x: 0.0 if abs(x) < 1e-15 else x
        F = {"±": lambda v: -v, "%": lambda v: v / 100 if not self.stack or self.stack[-1] not in ("+", "−") else self.stack[-2] * v / 100, "√": lambda v: v.sqrt(), "x²": lambda v: v * v, "1/x": lambda v: 1 / v,
             "sin": lambda v: Decimal(clean(math.sin(ang(float(v))))), "cos": lambda v: Decimal(clean(math.cos(ang(float(v))))), "tan": lambda v: Decimal(math.tan(ang(float(v)))),
             "asin": lambda v: Decimal(out(math.asin(v))), "acos": lambda v: Decimal(out(math.acos(v))), "atan": lambda v: Decimal(out(math.atan(v))),
             "ln": lambda v: v.ln(), "log": lambda v: v.log10(), "eˣ": lambda v: v.exp(), "x!": lambda v: Decimal(math.factorial(int(v))) if v == int(v) and 0 <= v <= 170 else Decimal("NaN")}
        if name == "±" and not self.fresh: self.text = self.text[1:] if self.text.startswith("-") else "-" + self.text if self.text != "0" else "0"; return
        self.guard(lambda: self.show(round(F[name](self.value()), 16) if name in ("sin", "cos", "tan", "asin", "acos", "atan") else F[name](self.value())))

    def constant(self, v): self.show(Decimal(repr(v)))

    def mem(self, k):
        if self.error: return
        if k == "MC": self.memory = Decimal(0)
        elif k == "MR": self.show(self.memory)
        else: self.memory += self.value() if k == "M+" else -self.value(); self.fresh = True


KEYS = [["MC", "M+", "M−", "MR"], ["C", "±", "÷", "×"], ["7", "8", "9", "−"], ["4", "5", "6", "+"], ["1", "2", "3", "="], ["0", None, ".", None]]
SCI = [["(", ")", "%"], ["sin", "cos", "tan"], ["asin", "acos", "atan"], ["x²", "√", "xʸ"], ["ln", "log", "eˣ"], ["x!", "1/x", "π"]]


class Calc(Window):
    states = {"scientific": conf.get("calculator", "scientific", False), "tape": conf.get("calculator", "tape", False), "degrees": conf.get("calculator", "degrees", False)}

    def __init__(self, app):
        super().__init__(app, "Calculator", resizable=False)
        self.e, self.caps = Engine(), {}
        self.lcd = label("0", x=1, ellipsize=Pango.EllipsizeMode.START)
        self.lcd.set_attributes(self._big(20))
        self.mark = label("", "aqua-small", x=0)
        top = Gtk.Box(); top.get_style_context().add_class("lcd"); top.pack_start(self.mark, False, False, 6); top.pack_start(self.lcd, True, True, 8)
        self.sci, main = self.grid(SCI), self.grid(KEYS)
        for g in (self.sci, main): g.get_style_context().add_class("calc")
        row = Gtk.Box(spacing=10); row.pack_start(self.sci, False, False, 0); row.pack_start(main, True, True, 0)
        body = vbox(top, row, spacing=10, margin=12)
        self.paper = Gtk.TextView(editable=False, cursor_visible=False, justification=Gtk.Justification.RIGHT, right_margin=6)
        self.tape_box = scrolled(self.paper, frame=True); self.tape_box.set_size_request(150, -1); self.tape_box.set_margin_end(12); self.tape_box.set_margin_top(12); self.tape_box.set_margin_bottom(12)
        h = Gtk.Box(); h.pack_start(body, True, True, 0); h.pack_start(self.tape_box, False, False, 0)
        self.box.pack_start(h, True, True, 0)
        self.connect("key-press-event", self.key)
        self.show_all()
        self.sci.set_visible(conf.get("calculator", "scientific", False)); self.tape_box.set_visible(conf.get("calculator", "tape", False))
        self.e.rad = not conf.get("calculator", "degrees", False)

    def _big(self, pt):
        a = Pango.AttrList(); a.insert(Pango.attr_size_new(pt * Pango.SCALE)); return a

    def grid(self, rows):
        g = Gtk.Grid(column_spacing=6, row_spacing=6, row_homogeneous=True, column_homogeneous=True)
        for y, r in enumerate(rows):
            for x, k in enumerate(r):
                if k is None: continue
                b = self.caps[k] = Gtk.Button(label=k, can_focus=False)
                b.connect("clicked", lambda w, k=k: self.push(k))
                if k == "=": b.get_style_context().add_class("default")
                g.attach(b, x, y, 2 if k == "0" else 1, 2 if k == "=" else 1)
        return g

    def push(self, k):
        e = self.e
        if k.isdigit() or k == ".": e.digit(k)
        elif k == "C": e.clear() if e.fresh or e.text == "0" else setattr(e, "text", "0") or setattr(e, "fresh", True)
        elif k in OPS: e.operator(k)
        elif k == "=": e.equals()
        elif k in "()": e.paren(k == "(")
        elif k in ("MC", "MR", "M+", "M−"): e.mem(k)
        elif k == "π": e.constant(math.pi)
        else: e.unary(k)
        self.lcd.set_text(self.pretty(e.text))
        self.mark.set_text(("M " if e.memory else "") + (e.stack[-1] if e.stack and isinstance(e.stack[-1], str) else ""))
        b = self.paper.get_buffer(); b.set_text("\n".join(e.tape)); GLib.idle_add(lambda: self.paper.scroll_to_iter(b.get_end_iter(), 0, False, 0, 0) and False)

    def pretty(self, t):
        if "e" in t or not t.lstrip("-")[:1].isdigit(): return t
        sign, t = ("-", t[1:]) if t.startswith("-") else ("", t)
        a, dot, b = t.partition(".")
        return sign + "{:,}".format(int(a)) + dot + b

    def flash(self, k):
        """The key goes down on the screen as well when it is typed."""
        b = self.caps.get(k)
        if not b or not b.get_mapped(): return
        b.set_state_flags(Gtk.StateFlags.ACTIVE, False); GLib.timeout_add(110, lambda: b.unset_state_flags(Gtk.StateFlags.ACTIVE))

    def key(self, w, e):
        if e.state & (Gdk.ModifierType.CONTROL_MASK | Gdk.ModifierType.MOD1_MASK | Gdk.ModifierType.SUPER_MASK): return False
        n = Gdk.keyval_name(e.keyval)
        c = chr(Gdk.keyval_to_unicode(e.keyval) or 0)
        k = {"Return": "=", "KP_Enter": "=", "Escape": "C", "Delete": "C", "KP_Decimal": ".", "KP_Separator": "."}.get(n) or {"*": "×", "/": "÷", "-": "−", ",": ".", "^": "xʸ", "!": "x!", "p": "π"}.get(c, c)
        if n == "BackSpace": self.e.back(); self.lcd.set_text(self.pretty(self.e.text)); return True
        if k in ("%", "(", ")", "=", ".", "+", "C", "π", "x!") or k in OPS or k.isdigit(): self.push(k); self.flash(k); return True
        return False

    def act_scientific(self, on): self.sci.set_visible(on); conf.set("calculator", "scientific", on); self.resize(1, 1)
    def act_tape(self, on): self.tape_box.set_visible(on); conf.set("calculator", "tape", on); self.resize(1, 1)
    def act_degrees(self, on): self.e.rad = not on; conf.set("calculator", "degrees", on)
    def act_copy(self): Gtk.Clipboard.get(Gdk.SELECTION_CLIPBOARD).set_text(self.e.text, -1)

    def act_paste(self):
        t = Gtk.Clipboard.get(Gdk.SELECTION_CLIPBOARD).wait_for_text() or ""
        try: self.e.show(Decimal(t.strip().replace(",", "").replace(" ", ""))); self.lcd.set_text(self.pretty(self.e.text))
        except InvalidOperation: self.error_bell()


class Calculator(App):
    ident, name, icon, blurb = "org.cheetah.Calculator", "Calculator", "cheetah-calculator", "Adds things up."
    help_topic = "apps"

    def __init__(self): super().__init__(Gio.ApplicationFlags.HANDLES_COMMAND_LINE)

    def menus(self):
        return [("File", [("New", "app.new", "<Primary>n"), ("Close", "win.close", "<Primary>w")]), ("Edit", [("Copy", "win.copy", "<Primary>c"), ("Paste", "win.paste", "<Primary>v")]),
                ("View", [("Scientific", "win.scientific", "<Primary>2"), ("Paper Tape", "win.tape", "<Primary>t"), None, ("Angles in Degrees", "win.degrees")]), WINDOW, HELP]

    def act_new(self): Calc(self).present()

    def do_command_line(self, cl):
        if "--new-window" in cl.get_arguments() or not self.get_windows(): self.act_new()
        else: self.get_windows()[0].present()
        return 0


def main(): run(Calculator())


if __name__ == "__main__": main()
