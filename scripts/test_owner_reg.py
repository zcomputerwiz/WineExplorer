#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
"""Unit tests for wex_setup_owner_reg in installer/scripts/wex-setup-common.sh."""

import os
import re
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
COMMON_SH = ROOT / "installer" / "scripts" / "wex-setup-common.sh"


def extract_owner_reg_python():
    text = COMMON_SH.read_text(encoding="utf-8")
    match = re.search(r"<<'OWNERREG'\n(.*?)\nOWNERREG\b", text, re.S)
    if not match:
        raise AssertionError("OWNERREG block not found in wex-setup-common.sh")
    return match.group(1)


def parse_reg_file(path):
    raw = Path(path).read_bytes()
    assert raw.startswith(b"\xff\xfe"), "expected UTF-16LE BOM"
    text = raw[2:].decode("utf-16-le")
    lines = text.split("\r\n")
    assert lines[0] == "Windows Registry Editor Version 5.00"
    assert lines[1] == ""
    assert lines[2] == r"[HKEY_LOCAL_MACHINE\Software\Microsoft\Windows NT\CurrentVersion]"
    assert lines[-1] == ""

    def unquote(s):
        assert s.startswith('"') and s.endswith('"'), f"not quoted: {s!r}"
        out = []
        i = 1
        while i < len(s) - 1:
            ch = s[i]
            if ch == "\\":
                i += 1
                assert i < len(s) - 1, f"dangling escape in {s!r}"
                assert s[i] in ('\\', '"'), f"unexpected escape \\{s[i]} in {s!r}"
                out.append(s[i])
            else:
                assert ch != '"', f"unescaped quote in {s!r}"
                out.append(ch)
            i += 1
        return "".join(out)

    parsed = {}
    for line in lines[3:-1]:
        assert not line.startswith("["), f"unexpected section header: {line!r}"
        # Split on the "=" between the quoted key and quoted value.
        key_end = 1
        while key_end < len(line):
            if line[key_end] == "\\":
                key_end += 2
                continue
            if line[key_end] == '"':
                break
            key_end += 1
        assert line[key_end + 1 : key_end + 2] == "=", f"malformed entry: {line!r}"
        k = unquote(line[: key_end + 1])
        v = unquote(line[key_end + 2 :])
        assert k not in parsed, f"duplicate key: {k!r}"
        parsed[k] = v
    return parsed


class OwnerRegTests(unittest.TestCase):
    def run_owner_reg(self, content, tmpdir):
        owner = Path(tmpdir) / "owner"
        out_reg = Path(tmpdir) / "owner.reg"
        owner.write_bytes(content)
        bash = None if os.name == "nt" else shutil.which("bash")
        if bash:
            proc = subprocess.run(
                [
                    bash,
                    "-c",
                    'source "$1" && wex_setup_owner_reg "$2" "$3"',
                    "test",
                    str(COMMON_SH),
                    str(owner),
                    str(out_reg),
                ],
                capture_output=True,
                text=True,
            )
            self.assertEqual(proc.returncode, 0, proc.stderr)
        else:
            code = extract_owner_reg_python()
            proc = subprocess.run(
                [sys.executable, "-I", "-", str(owner), str(out_reg)],
                input=code,
                capture_output=True,
                text=True,
            )
            self.assertEqual(proc.returncode, 0, proc.stderr)
        return parse_reg_file(out_reg)

    def test_hostile_characters_and_cyrillic(self):
        marker = "should_not_exist"
        owner_name = r'Иван "O\"Reilly" \ %USERNAME% $(touch ' + marker + r') `id`; echo=1'
        org_name = 'ООО "Рога\\Копыта" %SystemRoot%\\Temp\\'
        payload = f"RegisteredOwner={owner_name}\nRegisteredOrganization={org_name}\n"
        with tempfile.TemporaryDirectory() as tmpdir:
            parsed = self.run_owner_reg(payload.encode("utf-8"), tmpdir)
            self.assertEqual(
                parsed,
                {
                    "RegisteredOwner": owner_name,
                    "RegisteredOrganization": org_name,
                },
            )
            self.assertFalse((Path(tmpdir) / marker).exists())

    def test_injected_registry_lines_ignored(self):
        payload = (
            "RegisteredOwner=Alice\n"
            "[HKEY_LOCAL_MACHINE\\Software\\Evil]\n"
            '"Injected"="Bad"\n'
            "EvilKey=EvilValue\n"
            "RegisteredOrganization=Example\\Org\n"
        )
        with tempfile.TemporaryDirectory() as tmpdir:
            parsed = self.run_owner_reg(payload.encode("utf-8"), tmpdir)
            self.assertEqual(
                parsed,
                {
                    "RegisteredOwner": "Alice",
                    "RegisteredOrganization": "Example\\Org",
                },
            )

    def test_nul_and_crlf_handled(self):
        payload = b"RegisteredOwner=Bob\x00Smith\r\nRegisteredOrganization=Acme\r\n"
        with tempfile.TemporaryDirectory() as tmpdir:
            parsed = self.run_owner_reg(payload, tmpdir)
            self.assertEqual(
                parsed,
                {
                    "RegisteredOwner": "BobSmith",
                    "RegisteredOrganization": "Acme",
                },
            )

    def test_empty_or_unrecognized_file_fails(self):
        with tempfile.TemporaryDirectory() as tmpdir:
            owner = Path(tmpdir) / "owner"
            out_reg = Path(tmpdir) / "owner.reg"
            owner.write_text("Other=Value\n", encoding="utf-8")
            code = extract_owner_reg_python()
            proc = subprocess.run(
                [sys.executable, "-I", "-", str(owner), str(out_reg)],
                input=code,
                capture_output=True,
                text=True,
            )
            self.assertNotEqual(proc.returncode, 0)
            self.assertFalse(out_reg.exists())

    def test_symlink_refused_in_shell_helper(self):
        if os.name == "nt" or not shutil.which("bash"):
            self.skipTest("requires POSIX bash symlink handling")
        bash = shutil.which("bash")
        with tempfile.TemporaryDirectory() as tmpdir:
            target = Path(tmpdir) / "target"
            target.write_text("RegisteredOwner=Alice\n", encoding="utf-8")
            link = Path(tmpdir) / "owner"
            link.symlink_to(target)
            out_reg = Path(tmpdir) / "owner.reg"
            proc = subprocess.run(
                [
                    bash,
                    "-c",
                    'source "$1" && wex_setup_owner_reg "$2" "$3"',
                    "test",
                    str(COMMON_SH),
                    str(link),
                    str(out_reg),
                ],
                capture_output=True,
                text=True,
            )
            self.assertNotEqual(proc.returncode, 0)
            self.assertFalse(out_reg.exists())


if __name__ == "__main__":
    unittest.main()
