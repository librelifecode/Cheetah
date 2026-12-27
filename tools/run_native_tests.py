#!/usr/bin/env python3
"""Runs the tests of the C++ programs, build/test-*, side by side.  Each has a home and a session bus of its own."""
import os
import shutil
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor

ROOT = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))


def run(p):
    t = tempfile.mkdtemp(prefix="cheetah-check-")
    try:
        os.makedirs(t + "/run", mode=0o700)
        env = {k: v for k, v in os.environ.items() if k not in ("DBUS_SESSION_BUS_ADDRESS", "XDG_CONFIG_DIRS")}
        env.update(HOME=t, XDG_RUNTIME_DIR=t + "/run", XDG_DATA_HOME=t + "/data", XDG_CONFIG_HOME=t + "/config", XDG_CACHE_HOME=t + "/cache", CHEETAH_CONFIG=t + "/config/cheetah/cheetah.conf", GVFS_DISABLE_FUSE="1",
                   CHEETAH_AUDIO_SINK="fakesink", CHEETAH_DRY_RUN="1", CHEETAH_DATA=ROOT + "/data")
        r = subprocess.run((["dbus-run-session", "--"] if shutil.which("dbus-run-session") else []) + [p], cwd=ROOT, env=env, capture_output=True, text=True, errors="replace", timeout=170)
        return r.returncode, r.stdout + (r.stderr if r.returncode else "")
    except subprocess.TimeoutExpired as e: return 1, "it did not end\n%s" % ((e.stdout or b"").decode(errors="replace"))
    finally: shutil.rmtree(t, ignore_errors=True)


names = sys.argv[1:]
with ThreadPoolExecutor(max(2, (os.cpu_count() or 2) // 2)) as pool: results = list(pool.map(run, names))
for n, (code, text) in zip(names, results): print("== %s: %s\n%s" % (os.path.basename(n), "FAILED" if code else "ok", text))
bad = [os.path.basename(n) for n, (c, _) in zip(names, results) if c]
print("%d of %d test programs passed%s" % (len(names) - len(bad), len(names), "; FAILED: " + " ".join(bad) if bad else ""))
sys.exit(bool(bad))
