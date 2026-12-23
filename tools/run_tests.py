#!/usr/bin/env python3
"""Runs the tests on a bus of their own, with a throwaway home, so that nothing the
tests do (the Trash, mounts, settings) reaches the desktop you are using."""
import os
import shutil
import subprocess
import sys
import tempfile
import time

here = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")
t = tempfile.mkdtemp(prefix="cheetah-check-")
try:
    os.makedirs(os.path.join(t, "run"), mode=0o700)
    env = {k: v for k, v in os.environ.items() if k not in ("DBUS_SESSION_BUS_ADDRESS", "CHEETAH_CONFIG")}
    env.update(HOME=t, XDG_RUNTIME_DIR=os.path.join(t, "run"), XDG_DATA_HOME=os.path.join(t, "data"), XDG_CONFIG_HOME=os.path.join(t, "config"),
               XDG_CACHE_HOME=os.path.join(t, "cache"), GVFS_DISABLE_FUSE="1")
    cmd = [sys.executable, "-m", "unittest", "discover", "-s", "tests", "-v"] + sys.argv[1:]
    if shutil.which("dbus-run-session"): cmd = ["dbus-run-session", "--"] + cmd
    else: print("run_tests: dbus-run-session is missing; the tests will have no session bus", file=sys.stderr)
    r = subprocess.run(cmd, cwd=here, env=env).returncode
finally:
    for k in range(10):                      # helpers started on the test bus may still be writing as it closes
        try: shutil.rmtree(t); break
        except FileNotFoundError: break
        except OSError: time.sleep(.3)
    else: print("run_tests: could not remove " + t, file=sys.stderr)
sys.exit(r)
