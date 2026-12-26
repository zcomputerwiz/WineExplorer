#!/usr/bin/python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
"""The font substitutes are written by hand in three places: the shipped .reg's GDI FontSubstitutes section, its
DirectWrite Replacements section, and assets/font_substitutes.json (which scripts/fonts.py reads). A copy missed in
one of them only shows in a lab run, so this test keeps them in step."""
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parent.parent
REG = ROOT / 'src/resources/fonts/font-substitutes.reg'
TABLE = ROOT / 'assets/font_substitutes.json'
FONT_SUBSTITUTES = r'[HKEY_LOCAL_MACHINE\Software\Microsoft\Windows NT\CurrentVersion\FontSubstitutes]'
REPLACEMENTS = r'[HKEY_LOCAL_MACHINE\Software\Wine\Fonts\Replacements]'
# rows of the JSON that the shipped .reg deliberately leaves out, with the reason
JSON_ONLY = {
    'Microsoft Sans Serif': 'used by scripts/fonts.py for the VM prefix; the shipped table has never mapped it',
}


def reg_sections():
    sections, current = {}, None
    for line in REG.read_text(encoding='utf-8').splitlines():
        if line.startswith('['):
            current = sections.setdefault(line, {})
            continue
        match = re.match(r'^"([^"]+)"="([^"]+)"$', line)
        if match and current is not None:
            current[match.group(1)] = match.group(2)
    return sections


def table_rows():
    return json.loads(TABLE.read_text(encoding='utf-8'))['fonts']


class FontTablesTests(unittest.TestCase):
    def test_font_verifier_reads_utf8_under_ascii_locale(self):
        names = ['Jörg Müller', 'Ærø', 'Łódź', 'Иван', 'محمد', '名前', '😀',
                 "O'Neil Sans", '-Family', '😀' * 63]
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp)
            mappings = path / 'font-substitutes.reg'
            mappings.write_text(''.join(f'"Source {i}"="{name}"\n' for i, name in enumerate(names)),
                                encoding='utf-8')
            listing = path / 'families'
            listing.write_text('\n'.join(names) + '\n', encoding='utf-8')
            fc_list = path / 'fc-list'
            fc_list.write_text('#!/bin/sh\nexec /bin/cat "$FIXTURE_FAMILIES"\n', encoding='ascii')
            fc_list.chmod(0o755)
            env = dict(os.environ, PATH=tmp, FIXTURE_FAMILIES=str(listing), LC_ALL='C',
                       PYTHONUTF8='0', PYTHONCOERCECLOCALE='0')
            result = subprocess.run([sys.executable, ROOT / 'scripts/check-font-targets.py', mappings],
                                    env=env, encoding='utf-8', capture_output=True)
            self.assertEqual(result.returncode, 0, result.stderr)

    def test_gdi_and_directwrite_sections_agree(self):
        sections = reg_sections()
        self.assertEqual(sections[FONT_SUBSTITUTES], sections[REPLACEMENTS])

    def test_every_substituting_json_row_is_shipped(self):
        shipped = reg_sections()[FONT_SUBSTITUTES]
        for row in table_rows():
            if row['kind'] not in ('metric', 'approx') or row['ms_font'] in JSON_ONLY:
                continue
            with self.subTest(font=row['ms_font']):
                self.assertEqual(shipped.get(row['ms_font']), row['replacement'])

    def test_every_shipped_mapping_is_in_the_json(self):
        rows = {row['ms_font']: row for row in table_rows()}
        for name, target in reg_sections()[FONT_SUBSTITUTES].items():
            with self.subTest(font=name):
                self.assertIn(name, rows)
                self.assertEqual(rows[name]['replacement'], target)
                self.assertIn(rows[name]['kind'], ('metric', 'approx'))

    def test_installed_and_builtin_fonts_are_not_substituted(self):
        shipped = reg_sections()[FONT_SUBSTITUTES]
        for row in table_rows():
            if row['kind'] in ('installed', 'builtin'):
                with self.subTest(font=row['ms_font']):
                    self.assertNotIn(row['ms_font'], shipped)

    def test_json_only_rows_exist(self):
        rows = {row['ms_font'] for row in table_rows()}
        for name in JSON_ONLY:
            self.assertIn(name, rows)


if __name__ == '__main__':
    unittest.main()
