#!/usr/bin/python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
"""The Visual C++ runtime's files stand in two lists: RUNTIME_ARTIFACTS here and runtime_dlls[] in Wine's msi
(dlls/msi/files.c, B398). They must name the same files."""
import importlib.util
from pathlib import Path
import re
import unittest

HERE = Path(__file__).resolve().parent
FILES_C = HERE.parent / 'wine' / 'dlls' / 'msi' / 'files.c'

spec = importlib.util.spec_from_file_location('components', HERE / 'wex-components.py')
c = importlib.util.module_from_spec(spec)
spec.loader.exec_module(c)


def msi_names(text):
    """The names in runtime_dlls[], lower case, without .dll."""
    match = re.search(r'runtime_dlls\[\]\s*=\s*\{(.*?)\};', text, re.S)
    if not match:
        raise AssertionError('runtime_dlls[] not found in files.c')
    return {name.lower()[:-4] for name in re.findall(r'L"([^"]+\.dll)"', match.group(1))}


class RuntimeNamesTests(unittest.TestCase):
    def test_parser(self):
        text = 'static const WCHAR * const runtime_dlls[] =\n{\n    L"msvcp140.dll", L"VCRUNTIME140.dll",\n};\n'
        self.assertEqual(msi_names(text), {'msvcp140', 'vcruntime140'})

    @unittest.skipUnless(FILES_C.is_file(), 'wine/ is not checked out')
    def test_same_files_as_msi(self):
        ours = set().union(*(set(names) for names in c.RUNTIME_ARTIFACTS.values()))
        self.assertEqual(msi_names(FILES_C.read_text(encoding='utf-8')), ours)


if __name__ == '__main__':
    unittest.main()
