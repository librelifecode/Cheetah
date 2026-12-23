"""NetworkManager through nmcli, for the menu bar and System Preferences."""
import os
import shutil

from .ui import ask_text, run_async

have = shutil.which("nmcli") is not None
DRY = bool(os.environ.get("CHEETAH_DRY_RUN"))


def split_terse(line):
    """nmcli -t escapes ':' as '\\:'."""
    out, cur, esc = [], "", False
    for ch in line:
        if esc: cur += ch; esc = False
        elif ch == "\\": esc = True
        elif ch == ":": out.append(cur); cur = ""
        else: cur += ch
    return out + [cur]


def rows(out, n): return [p for p in (split_terse(l) for l in out.splitlines()) if len(p) >= n]


def change(argv, done=None, stdin=""):
    """Anything that alters the network. Test sessions only report it."""
    if DRY: print("would run: nmcli", " ".join(argv), flush=True); done and done(0, "", ""); return
    run_async(["nmcli"] + argv, done or (lambda *a: None), stdin=stdin)


def devices(done):
    run_async(["nmcli", "-t", "-f", "DEVICE,TYPE,STATE,CONNECTION", "dev"], lambda s, o, e: done([p for p in rows(o, 4) if p[1] in ("wifi", "ethernet", "gsm", "wireguard", "tun", "bridge", "bluetooth")]))


def radio(done): run_async(["nmcli", "radio", "wifi"], lambda s, o, e: done(o.strip() == "enabled"))


def networks(done, rescan=False):
    """(name, in use, signal, security), the strongest station of each name, the current one first."""
    def got(st, out, err):
        best = {}
        for p in rows(out, 4):
            if not p[1]: continue
            sig = int(p[2] or 0)
            if p[1] not in best or p[0] == "*" or (best[p[1]][0] != "*" and sig > best[p[1]][1]): best[p[1]] = p[0], sig, p[3]
        done(sorted(((s, u == "*", sig, sec) for s, (u, sig, sec) in best.items()), key=lambda n: (-n[1], -n[2])))
    run_async(["nmcli", "-t", "-f", "IN-USE,SSID,SIGNAL,SECURITY", "dev", "wifi", "list", "--rescan", "yes" if rescan else "no"], got)


def bars(sig): return "▂▄▆█"[:1 + (sig > 30) + (sig > 55) + (sig > 75)]


def join(parent, ssid, sec, done):
    """Try a saved connection first, then ask for the password. done(None) or done(problem)."""
    def tried(st, out, err):
        if st == 0: done(None)
        elif sec and sec != "--": ask_text(parent, "The network “%s” needs a password." % ssid, ok="Join", secret=True, done=fresh)
        else: fresh(None)

    def fresh(pw):
        # --ask reads the password from stdin, which keeps it out of the process list
        change(["--ask", "--wait", "30", "dev", "wifi", "connect", ssid], lambda st, o, e: done((e or o).strip()[:200] or "It did not answer." if st else None), stdin=(pw + "\n") if pw else "")
    change(["--wait", "20", "connection", "up", "id", ssid], tried)
