#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
"""No shell script of ours looks at the status of "cmd | grep -q" and the like under pipefail (scripts/pipefail_check.py)."""
import io
import os
import sys
import unittest
from contextlib import redirect_stdout

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import pipefail_check  # noqa: E402

E, U = 'set -euo pipefail\n', 'set -uo pipefail\n'

REFUSED = {
    'or': U + 'cmd | grep -q x || fail',
    'and': U + 'cmd | grep -Fxq "$a b" && ok',
    'behind other options': U + 'cmd | LC_ALL=C grep -a -E -q "a|b" || fail',
    'grep -m': U + 'x=$(cmd | grep -m1 x) || fail',
    'long option': U + 'cmd | grep --quiet x || fail',
    'if': U + 'if a && cmd | tr a b | grep -q x; then b; fi',
    'while': U + 'while cmd | grep -q x; do sleep 1; done',
    'over lines': U + 'cmd a \\\n    | grep -q x ||\n    fail',
    'the line ends with the pipe': U + 'cmd |\n    grep -q x || fail',
    'set -e': E + 'cmd | grep -q x\nmore',
    'set -e, assignment': E + 'a=$(cmd | head -1)\nmore',
    'set -e, head in the middle': E + 'cmd | head -n 3 | cut -c1-9\nmore',
    'sed q': E + "a=$(cmd | sed '/x/q')\nmore",
    'sed 1q': E + 'a=$(cmd | sed 1q)\nmore',
    'awk exit': E + "a=$(cmd | awk '/x/ { print; exit }')\nmore",
    'read': E + 'cmd | { read -r a; echo "$a"; }\nmore',
    'break': E + 'cmd | while read -r a; do [ "$a" = x ] && break; done\nmore',
    'a function': U + 'has() { cmd | grep -q x; }',
    'status asked for': U + 'cmd | grep -q x; rc=$?',
    'a variable': U + 'echo "$text" | grep -q x || fail',
    'in a here-document': 'cat > f <<EOF\n#!/bin/bash\nset -euo pipefail\ncmd | grep -q x\nmore\nEOF\n',
    'in a shell of its own': "bash -eu -o pipefail -c '\n    cmd | grep -q x || fail\n'\n",
    'in quotes for another account': "su - bob -c '\n    set -euo pipefail\n    cmd | grep -q x\n'\n",
    'a word without a reason': U + 'cmd | grep -q x || fail   # pipefail:',
    'the last command of a script': U + 'cmd | grep -q x',
}
NEGATED = {
    '!': U + '! cmd | grep -q x || fail',
    'if !': U + 'if ! cmd | grep -q x; then a; fi',
    '&& fail': U + 'cmd | grep -q x && fail "x is there"',
    '&& { fail': U + 'cmd | grep -q x && { cat log; fail "x is there"; }',
    'then fail': U + 'if cmd | grep -q x; then notok a; else ok a; fi',
}
ALLOWED = {
    'no pipefail': 'set -eu\ncmd | grep -q x || fail',
    'a comment says pipefail': '# no pipefail here\ncmd | grep -q x || fail',
    'reads to the end': E + 'cmd | grep x >/dev/null || fail\na=$(cmd | sed -n 1p)\ncmd | awk "NR == 1"\ncmd | tail -1\ncmd | grep -c x',
    'here-string': E + 'grep -q x <<<"$text" || fail\nhead -1 <<<"$text"',
    'a file': E + 'grep -q x file || fail\nhead -1 file | cut -c1',
    'an argument': E + 'fail "no x: $(cmd | head -3)"',
    'local': E + 'f() { local a=$(cmd | head -1); echo "$a"; }',
    '|| true': E + 'a=$(cmd | head -1 || true)\ncmd | head -1 || true\na=$(cmd | head -1) || :',
    'without -e': U + 'a=$(cmd | head -1)\nmore',
    'text of the script': U + "echo 'a b' | grep -q a || fail",
    'reason behind it': U + 'cmd | grep -q x || fail   # pipefail: one short line',
    'reason above': U + '# pipefail: one short line\ncmd | grep -q x || fail',
    'in a string for another machine': E + 'ssh host "cmd | grep -q x || echo no"',
    'an expression with q': E + "cmd | sed 's/quick/q/' | sort\ncmd | sed -n 's/^q=//p'\ncmd | grep -e -q",
    'exit in END': E + "cmd | awk '{ n++ } END { exit n != 1 }'",
    'case patterns': E + 'case $a in x|head) b ;; (grep|sed) c ;; esac\n',
}


def places(text, name='a.sh'):
    return [p for p in pipefail_check.check({name: text}) if not p[5]]


class PipefailCheck(unittest.TestCase):
    def test_refused(self):
        for name, text in REFUSED.items():
            with self.subTest(name):
                found = places(text)
                self.assertEqual(len(found), 1, found)
                self.assertFalse(found[0][4], 'taken for negated')

    def test_negated(self):
        for name, text in NEGATED.items():
            with self.subTest(name):
                found = places(text)
                self.assertEqual(len(found), 1, found)
                self.assertTrue(found[0][4], 'not taken for negated')

    def test_allowed(self):
        for name, text in ALLOWED.items():
            with self.subTest(name):
                self.assertEqual(places(text), [])

    def test_a_library_runs_under_its_readers_settings(self):
        library = 'f() {\n    local a\n    a=$(cmd | head -1)\n    echo "$a"\n}\n'
        self.assertEqual(places(library), [])
        for reader, count in ((E, 1), (U, 0), ('set -e\n', 0)):
            found = pipefail_check.check({'lib/b.sh': library, 'a.sh': reader + '. "$(dirname "$0")/lib/b.sh"\n'})
            self.assertEqual(len([p for p in found if not p[5]]), count, reader)

    def test_a_script_that_cannot_be_read_is_reported(self):
        self.assertIn('cannot be read', places(U + 'a="no end\n')[0][3])

    def test_our_scripts(self):
        root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
        files = pipefail_check.repository(root)
        self.assertGreater(len(files), 300)
        self.assertGreater(len([n for n in files if 'pipefail' in files[n]]), 100)
        out = io.StringIO()
        with redirect_stdout(out):
            status = pipefail_check.main([])
        self.assertEqual(status, 0, '\n' + out.getvalue())


if __name__ == '__main__':
    unittest.main()
