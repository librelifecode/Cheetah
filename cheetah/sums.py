"""Works out a sum that somebody typed, such as 12*7 or (3+4)² or 20% of 80."""
import ast
import math
import re
from decimal import Decimal, DecimalException, localcontext

SAME = str.maketrans({"×": "*", "·": "*", "÷": "/", "−": "-", "–": "-", "^": "**", "²": "**2", "³": "**3", "π": "pi", "\u00a0": " "})
NAMES = {"pi": Decimal("3.14159265358979323846264338"), "e": Decimal("2.71828182845904523536028747")}
CALLS = {"percent": lambda v: v / 100, "sqrt": Decimal.sqrt, "abs": abs, "ln": Decimal.ln, "log": Decimal.log10, "round": lambda v: v.to_integral_value()}
CALLS.update({n: (lambda v, f=getattr(math, n): Decimal(repr(round(f(float(v)), 15)))) for n in ("sin", "cos", "tan")})      # in radians
TWO = {ast.Add: lambda a, b: a + b, ast.Sub: lambda a, b: a - b, ast.Mult: lambda a, b: a * b, ast.Div: lambda a, b: a / b}
TOO_LONG = 200


class Bad(Exception): pass


def percent(n): return isinstance(n, ast.Call) and getattr(n.func, "id", "") == "percent"


def value(n):
    if isinstance(n, ast.Constant) and type(n.value) in (int, float): return Decimal(str(n.value))
    if isinstance(n, ast.Name) and n.id in NAMES: return NAMES[n.id]
    if isinstance(n, ast.UnaryOp) and isinstance(n.op, (ast.USub, ast.UAdd)): v = value(n.operand); return -v if isinstance(n.op, ast.USub) else v
    if isinstance(n, ast.BinOp):
        a, b = value(n.left), value(n.right)
        if isinstance(n.op, (ast.Add, ast.Sub)) and percent(n.right): b *= a                  # 50+10% is 55, as in Calculator
        if type(n.op) in TWO: return TWO[type(n.op)](a, b)
        if isinstance(n.op, ast.Pow) and abs(b) <= 10000: return a ** b
    if isinstance(n, ast.Call) and isinstance(n.func, ast.Name) and n.func.id in CALLS and len(n.args) == 1 and not n.keywords: return CALLS[n.func.id](value(n.args[0]))
    raise Bad


def text(d):
    """At most twelve digits, and no zeros that say nothing."""
    d = +d
    if not d: return "0"
    if -7 <= d.adjusted() < 15:
        whole = max(0, d.adjusted() + 1)
        s = "{:f}".format(round(d, max(0, 12 - whole)))
        return s.rstrip("0").rstrip(".") if "." in s else s
    m, x = "{:.10E}".format(d).split("E")
    return (m.rstrip("0").rstrip(".") if "." in m else m) + "e" + str(int(x))


def work_out(typed):
    """The answer as text, or None if this is not a sum."""
    s = typed.strip().rstrip("=").strip()
    if not s or len(s) > TOO_LONG or "percent" in s.lower() or not re.search(r"\d|pi|π", s): return None
    s = re.sub(r"(?<=\d),(?=\d{3}(?!\d))", "", s.translate(SAME)).lower()
    s = re.sub(r"(\d+(?:\.\d+)?|\.\d+)\s*%\s*of\b", r"(\1/100)*", s)
    s = re.sub(r"(\d+(?:\.\d+)?|\.\d+)\s*%(?!\s*[\w(.])", r"percent(\1)", s)
    s = re.sub(r"(?<=[\d)])\s*x\s*(?=[\d(.])", "*", s)
    s = re.sub(r"(?<![\w.])0+(?=\d)", "", s)                        # 007 is 7
    if "//" in s or "_" in s: return None
    try:
        tree = ast.parse(s, mode="eval").body
        if isinstance(tree, (ast.Constant, ast.Name)) or isinstance(tree, ast.UnaryOp) and isinstance(tree.operand, ast.Constant): return None      # nothing to work out
        with localcontext() as c:
            c.prec = 28; v = value(tree)
            return text(v) if v.is_finite() else None
    except (Bad, SyntaxError, ValueError, OverflowError, DecimalException, RecursionError, MemoryError): return None
