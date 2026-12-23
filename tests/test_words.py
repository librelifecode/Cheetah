#!/usr/bin/env python3
"""Dictionary's sources: dictionary files, a thesaurus and a dictionary server."""
import os
import socketserver
import struct
import sys
import tempfile
import threading
import unittest
import zlib

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
from cheetah import words                                                     # noqa: E402

A = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/"
WORDS = {"cheetah": "cheetah\n    n 1: long-legged spotted cat of Africa and southwestern Asia\n         having nonretractile claws [syn: {cheetah}, {chetah}]\n", "Paris": "Paris\n    n 1: the capital of France\n", "don't": "don't\n    a short form\n",
         "naïve": "naïve\n    adj 1: like a child\n"} | {"filler%03d" % n: "filler%03d\n    %s\n" % (n, "words and words " * 20) for n in range(200)}


def b64(n):
    s = ""
    while True:
        s = A[n % 64] + s; n //= 64
        if not n: return s


def dictzip(data, size=1000):
    """As the program dictzip does it: chunks that can be unpacked alone."""
    parts, c = [], zlib.compressobj(9, zlib.DEFLATED, -15)
    for i in range(0, len(data), size): parts.append(c.compress(data[i:i + size]) + c.flush(zlib.Z_FULL_FLUSH))
    end = c.flush(zlib.Z_FINISH); ra = struct.pack("<HHH", 1, size, len(parts)) + b"".join(struct.pack("<H", len(p)) for p in parts); extra = b"RA" + struct.pack("<H", len(ra)) + ra
    return b"\x1f\x8b\x08\x0c\0\0\0\0\x02\x03" + struct.pack("<H", len(extra)) + extra + b"cats.dict\0" + b"".join(parts) + end + struct.pack("<II", zlib.crc32(data), len(data))


def make(folder, kind):
    data, index = b"", []
    for w, t in {"00-database-short": "00-database-short\n     Cats and Cities\n", **WORDS}.items(): b = t.encode(); index.append("%s\t%s\t%s" % (w, b64(len(data)), b64(len(b)))); data += b
    import gzip
    p = os.path.join(folder, "cats"); open(p + ".index", "w").write("\n".join(index) + "\n")
    open(p + (".dict" if kind == "plain" else ".dict.dz"), "wb").write({"plain": lambda: data, "dictzip": lambda: dictzip(data), "gzip": lambda: gzip.compress(data)}[kind]())
    return p + ".index"


class Files(unittest.TestCase):
    def test_every_kind_of_file(self):
        for kind in ("plain", "dictzip", "gzip"):
            with self.subTest(kind), tempfile.TemporaryDirectory() as t:
                d = words.Local(make(t, kind)); self.assertEqual(d.name, "Cats and Cities")
                for w, x in WORDS.items(): e, = d.define(w.upper()); self.assertEqual((e.word, e.text), (w, x))
                self.assertEqual(d.define("dog"), []); self.assertEqual(d.begin("CHE"), ["cheetah"]); self.assertEqual(len(d.begin("filler", 50)), 50); self.assertEqual(d.near("cheeta"), ["cheetah"]); self.assertEqual(d.begin("database"), [])

    def test_a_broken_index(self):
        with tempfile.TemporaryDirectory() as t:
            i = make(t, "plain"); open(i, "a").write("huge\tA\t//////\nodd\n"); d = words.Local(i); self.assertTrue(d.define("cheetah")); self.assertRaises(ValueError, d.define, "huge")

    def test_thesaurus(self):
        with tempfile.TemporaryDirectory() as t:
            body = "ISO8859-1\n"; at = len(body); body += "café|2\n(noun)|coffeehouse|restaurant (generic term)\n(verb)|sit|stand (antonym)\n"
            open(t + "/th_xx.dat", "w", encoding="latin-1").write(body); open(t + "/th_xx.idx", "w", encoding="latin-1").write("ISO8859-1\n1\ncafé|%d\n" % at)
            e, = words.Mythes(t + "/th_xx.idx").define("Café"); self.assertEqual(e.text, [("noun", {"": ["coffeehouse"], "broader": ["restaurant"]}), ("verb", {"": ["sit"], "opposite": ["stand"]})])

    def test_paragraphs(self):
        p = words.paragraphs(WORDS["cheetah"]); self.assertEqual(p[0], (0, "cheetah")); self.assertIn("southwestern Asia having", p[1][1]); self.assertEqual(len(p), 2)
        self.assertEqual(words.paragraphs("a[=e] [1913]\n\nb"), [(0, "aē [1913]"), (0, "b")])


class Fake(socketserver.StreamRequestHandler):
    def handle(self):
        say = lambda *l: self.wfile.write("".join(x + "\r\n" for x in l).encode())
        if self.server.busy: return say("420 Server temporarily unavailable")
        say("220 cats dictd <x@y>")
        for l in self.rfile:
            l = l.decode().strip(); self.server.log.append(l); c = l.split()[0]
            if c == "CLIENT": say("250 ok")
            elif c == "QUIT": return say("221 bye")
            elif c == "SHOW": say("110 2 databases present", 'wn "WordNet (r) 3.0"', 'cats "All \\"cats\\""', ".", "250 ok")
            elif c == "MATCH": say("152 1 match", 'wn "cheetah"', ".", "250 ok")
            elif '"cheetah"' in l: say("150 2 definitions", '151 "cheetah" wn "WordNet (r) 3.0"', "cheetah", "    a cat", "..with a dot", ".", '151 "cheetah" cats "Cats"', "fast", ".", "250 ok")
            else: say("552 no match")


class Online(unittest.TestCase):
    def setUp(self):
        self.s = socketserver.ThreadingTCPServer(("127.0.0.1", 0), Fake); self.s.daemon_threads = True; self.s.log, self.s.busy = [], False; threading.Thread(target=self.s.serve_forever, args=(.02,), daemon=True).start(); self.addCleanup(self.s.server_close); self.addCleanup(self.s.shutdown)
        self.d = words.Server("127.0.0.1:%d" % self.s.server_address[1])

    def test_define(self): self.assertEqual([(e.source, e.text) for e in self.d.define("cheetah")], [("WordNet (r) 3.0", "cheetah\n    a cat\n.with a dot"), ("Cats", "fast")])
    def test_unknown(self): self.assertEqual(self.d.define("xyzzy"), []); self.assertEqual(self.d.near("cheeta"), ["cheetah"])
    def test_databases(self): self.assertEqual(self.d.databases()[0], ("wn", "WordNet (r) 3.0"))
    def test_nothing_is_smuggled_in(self): self.d.define('a"\r\nSHOW DB\r\n'); self.assertEqual([l for l in self.s.log if l.startswith("SHOW")], [])
    def test_busy(self): self.s.busy = True; self.assertRaises(words.Trouble, self.d.define, "cheetah")
    def test_nobody(self): self.assertRaises(words.Trouble, words.Server("127.0.0.1:9").define, "cheetah")


if __name__ == "__main__": unittest.main()
