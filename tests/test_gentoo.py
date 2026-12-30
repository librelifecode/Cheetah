#!/usr/bin/env python3
"""The Gentoo ebuild is written from the Debian package's lists: every name there needs a Gentoo one."""
import os
import re
import subprocess
import unittest

HERE = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")


class Ebuild(unittest.TestCase):
    def test_every_dependency_has_a_gentoo_name(self):
        r = subprocess.run(["sh", os.path.join(HERE, "tools", "make-gentoo.sh"), "--ebuild"], capture_output=True, text=True)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertNotRegex(r.stdout, r"(?m)^@[A-Z]+@$")
        for block in re.findall(r'(?ms)^[RB]?DEPEND="(.*?)^"', r.stdout):
            self.assertNotIn("#", block)          # inside the quotes a comment is read as a package
        for atom in ("x11-libs/gtk+:3[X,introspection]", "x11-base/xorg-server", "media-video/mpv[libmpv]"):
            self.assertIn("\t" + atom + "\n", r.stdout)


if __name__ == "__main__":
    unittest.main()
