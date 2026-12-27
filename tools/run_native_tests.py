#!/usr/bin/env python3
"""Runs the tests of the C++ programs, build/test-*, side by side.  NAME:WORD runs only the tests with WORD in their name.  Each has a home and a session bus of its own, and all
share a display that nobody sees (Xvfb), so nothing appears on the desktop in use.  No program of a test may take more than MEMORY bytes, and whatever a test started is
stopped with it, also when this script is itself told to stop: one that ran away once took the whole computer down."""
import os
import resource
import shutil
import signal
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor

ROOT = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
MEMORY = 2 << 30
groups, server = set(), None                                        # what is running now


def limits(): resource.setrlimit(resource.RLIMIT_DATA, (MEMORY, MEMORY)); resource.setrlimit(resource.RLIMIT_CORE, (0, 0))


def end(group):
    try: os.killpg(group, signal.SIGKILL)
    except ProcessLookupError: pass
    groups.discard(group)


def told_to_stop(*a):
    for g in list(groups): end(g)
    if server: server.kill()
    os._exit(1)


def run(p):
    t = tempfile.mkdtemp(prefix="cheetah-check-")
    try:
        os.makedirs(t + "/run", mode=0o700)
        env = {k: v for k, v in os.environ.items() if k not in ("DBUS_SESSION_BUS_ADDRESS", "XDG_CONFIG_DIRS")}
        env.update(HOME=t, XDG_RUNTIME_DIR=t + "/run", XDG_DATA_HOME=t + "/data", XDG_CONFIG_HOME=t + "/config", XDG_CACHE_HOME=t + "/cache", CHEETAH_CONFIG=t + "/config/cheetah/cheetah.conf", GVFS_DISABLE_FUSE="1",
                   CHEETAH_AUDIO_SINK="fakesink", CHEETAH_DRY_RUN="1", CHEETAH_DATA=ROOT + "/data")
        with open(t + "/said", "w+b") as said:                      # a file: a pipe would wait for whoever still holds it
            x = subprocess.Popen((["dbus-run-session", "--"] if shutil.which("dbus-run-session") else []) + p.split(":"), cwd=ROOT, env=env, stdin=subprocess.DEVNULL, stdout=said, stderr=said, start_new_session=True, preexec_fn=limits)
            groups.add(x.pid)
            try: code, note = x.wait(float(os.environ.get("CHEETAH_TEST_LIMIT", 60))), ""
            except subprocess.TimeoutExpired: code, note = 1, "it did not end\n"
            finally: end(x.pid); x.wait()
            said.seek(0)
            return code, said.read().decode(errors="replace") + note
    finally: shutil.rmtree(t, ignore_errors=True)


def display():
    """A server that picks a free number itself, or nothing if there is none: the tests that need a display say so."""
    for k in ("DISPLAY", "WAYLAND_DISPLAY"): os.environ.pop(k, None)
    if not shutil.which("Xvfb"): return None
    r, w = os.pipe()
    x = subprocess.Popen(["Xvfb", "-displayfd", str(w), "-screen", "0", "1100x800x24", "-nolisten", "tcp"], pass_fds=[w], stderr=subprocess.DEVNULL)
    os.close(w)
    with os.fdopen(r) as f: n = f.readline().strip()
    if n: os.environ["DISPLAY"] = ":" + n
    return x


for s in (signal.SIGTERM, signal.SIGINT, signal.SIGHUP): signal.signal(s, told_to_stop)
names, server = sys.argv[1:], display()
with ThreadPoolExecutor(4) as pool: results = list(pool.map(run, names))
if server: server.terminate(); server.wait()
for n, (code, text) in zip(names, results): print("== %s: %s\n%s" % (os.path.basename(n), "FAILED" if code else "ok", text))
bad = [os.path.basename(n) for n, (c, _) in zip(names, results) if c]
print("%d of %d test programs passed%s" % (len(names) - len(bad), len(names), "; FAILED: " + " ".join(bad) if bad else ""))
sys.exit(bool(bad))
