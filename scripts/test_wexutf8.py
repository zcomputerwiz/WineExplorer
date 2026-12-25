#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
"""src/include/wexutf8.h (B352): what is valid agrees with Python, a repaired text is always valid, and a letter that a
buffer's size cut in the middle goes without a trace."""
import random
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
CC = shutil.which("cc") or shutil.which("gcc")
# reads records of a 32-bit length and the bytes; answers "valid\n", then the repaired text as hexadecimal digits
PROGRAM = r"""
#include <stdio.h>
#include <stdlib.h>
#include "wexutf8.h"
int main(void)
{
    unsigned int len, i;
    while (fread( &len, sizeof(len), 1, stdin ) == 1)
    {
        char *text = malloc( len + 1 );   /* no byte more, so that a sanitizer sees a read past the end */
        if (len && fread( text, 1, len, stdin ) != len) return 1;
        text[len] = 0;
        printf( "%d ", wex_utf8_valid( text ) );
        wex_utf8_repair( text );
        for (i = 0; text[i]; i++) printf( "%02x", (unsigned char)text[i] );
        printf( "\n" );
        free( text );
    }
    return 0;
}
"""


def valid(data):
    try:
        data.decode("utf-8")
        return True
    except UnicodeDecodeError:
        return False


@unittest.skipUnless(CC, "no C compiler")
class Utf8Tests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.dir = tempfile.TemporaryDirectory()
        source = Path(cls.dir.name, "t.c")
        source.write_text(PROGRAM, encoding="ascii")
        cls.exe = Path(cls.dir.name, "t")
        base = [CC, "-Wall", "-Werror", "-I", str(ROOT / "src/include"), "-o", str(cls.exe), str(source)]
        if subprocess.run(base + ["-fsanitize=address,undefined"], capture_output=True).returncode:
            subprocess.run(base, check=True)

    @classmethod
    def tearDownClass(cls):
        cls.dir.cleanup()

    def run_all(self, texts):
        data = b"".join(len(t).to_bytes(4, "little") + t for t in texts)
        out = subprocess.run([self.exe], input=data, capture_output=True, check=True).stdout.decode("ascii").splitlines()
        self.assertEqual(len(out), len(texts))
        return [(line.split(" ")[0] == "1", bytes.fromhex(line.split(" ")[1])) for line in out]

    def test_names(self):
        names = [n.encode() for n in ("", "Ada", "Jörg Müller", "Ærø", "Łódź", "Иван", "محمد", "名前", "😀", "O'Neil Smith")]
        self.assertEqual(self.run_all(names), [(True, n) for n in names])

    def test_cut_letter_goes(self):
        for name in ("Jörg Müller", "名前" * 30, "😀" * 20, "aé界😀"):
            whole = name.encode()
            cuts = [whole[:n] for n in range(len(whole) + 1)]
            for cut, (ok, repaired) in zip(cuts, self.run_all(cuts)):
                self.assertEqual(ok, valid(cut))
                self.assertEqual(repaired, cut.decode("utf-8", "ignore").encode())

    def test_bad_bytes(self):
        cases = {b"a\xffb": b"a?b", b"J\xf6rg": b"J?rg", b"\xc0\xaf": b"??", b"\xed\xa0\x80x": b"???x", b"\xf4\x90\x80\x80x": b"????x",
                 b"\x80": b"?", b"\xe7\x95x": b"??x"}
        for (bad, good), (ok, repaired) in zip(cases.items(), self.run_all(list(cases))):
            self.assertFalse(ok, bad)
            self.assertEqual(repaired, good, bad)

    def test_random(self):
        rng = random.Random(352)
        pool = [b"a", b"\xc3", b"\xbc", b"\xe7", b"\x95", b"\x8c", b"\xf0", b"\x9f", b"\x98", b"\x80", b"\xed", b"\xf4", b"\xff", "ü".encode(), "界".encode()]
        texts = [b"".join(rng.choices(pool, k=rng.randrange(12))) for _ in range(20000)]
        for text, (ok, repaired) in zip(texts, self.run_all(texts)):
            self.assertEqual(ok, valid(text), text)
            self.assertTrue(valid(repaired), text)
            if ok:
                self.assertEqual(repaired, text)


if __name__ == "__main__":
    unittest.main()
