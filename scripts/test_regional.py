#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
"""Unit tests for the regional/keyboard table and wex-apply-regional.py.

Runs with Windows or Linux Python (no Linux tools required). When
/usr/share/X11/xkb/rules/evdev.lst is present, also checks every table entry
against the real xkeyboard-config rules file.
"""

import importlib.util
import os
import re
import tempfile
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
HEADER = REPO_ROOT / "src" / "include" / "wexregional.h"
APPLY_SCRIPT = REPO_ROOT / "scripts" / "wex-apply-regional.py"
UNATTEND_EXAMPLE = REPO_ROOT / "installer" / "setupinfs" / "unattend.sif.example"
EVDEV_LST = Path("/usr/share/X11/xkb/rules/evdev.lst")

_spec = importlib.util.spec_from_file_location("wex_apply_regional", APPLY_SCRIPT)
mod = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(mod)


class TestRegionalTables(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.keyboards, cls.locales = mod.load_tables(HEADER)

    def test_required_keyboard_layouts_present(self):
        required_klids = {
            "00000409",  # US
            "00020409",  # US-International
            "00000809",  # United Kingdom
            "00000407",  # German
            "00000807",  # German (Switzerland)
            "0000040c",  # French
            "0000080c",  # French (Belgium)
            "0000100c",  # French (Switzerland)
            "00000c0c",  # French (Canada)
            "0000040a",  # Spanish
            "0000080a",  # Latin American
            "00000410",  # Italian
            "00000816",  # Portuguese
            "00010416",  # Portuguese (Brazil ABNT2)
            "00000413",  # Dutch
            "00000406",  # Danish
            "00000414",  # Norwegian
            "0000041d",  # Swedish
            "0000040b",  # Finnish
            "0000040f",  # Icelandic
            "00000415",  # Polish (Programmers)
            "00010415",  # Polish (214)
            "00000405",  # Czech
            "0000041b",  # Slovak
            "0000040e",  # Hungarian
            "00000418",  # Romanian
            "0000041a",  # Croatian
            "00000424",  # Slovenian
            "0000081a",  # Serbian (Latin)
            "00000c1a",  # Serbian (Cyrillic)
            "00000402",  # Bulgarian
            "00000408",  # Greek
            "0000041f",  # Turkish Q
            "0001041f",  # Turkish F
            "00000419",  # Russian
            "00000422",  # Ukrainian
            "00000423",  # Belarusian
            "00000425",  # Estonian
            "00000426",  # Latvian
            "00000427",  # Lithuanian
            "0000040d",  # Hebrew
            "00000401",  # Arabic
            "00000429",  # Persian
            "00000439",  # Hindi
            "0000041e",  # Thai
            "00000411",  # Japanese
            "00000412",  # Korean
        }
        missing = required_klids - set(self.keyboards.keys())
        self.assertEqual(missing, set(), f"Missing required KLIDs: {sorted(missing)}")

    def test_keyboard_entries_valid_format(self):
        for klid, entry in self.keyboards.items():
            self.assertRegex(klid, r"^[0-9a-f]{8}$")
            self.assertTrue(entry["name"])
            self.assertRegex(entry["xkb_model"], r"^[a-z0-9_]+$")
            self.assertRegex(entry["xkb_layout"], r"^[a-z]+$")
            if entry["xkb_variant"]:
                self.assertRegex(entry["xkb_variant"], r"^[A-Za-z0-9_-]+$")

    def test_non_latin_layouts_paired_with_us(self):
        must_be_non_latin = {
            "00000c1a", "00000402", "00000408", "00000419", "00000422",
            "00000423", "0000040d", "00000401", "00000429", "00000439",
            "0000041e",
        }
        for klid in must_be_non_latin:
            self.assertTrue(self.keyboards[klid]["non_latin"], klid)
            xkb = mod.effective_xkb(self.keyboards[klid])
            self.assertTrue(xkb["layout"].startswith("us,"), (klid, xkb))
            self.assertEqual(xkb["options"], "grp:alt_shift_toggle", klid)

        for klid in ("00000409", "00020409", "00000407", "0000081a", "0001041f"):
            self.assertFalse(self.keyboards[klid]["non_latin"], klid)
            xkb = mod.effective_xkb(self.keyboards[klid])
            self.assertEqual(xkb["options"], "", klid)

    def test_locale_entries_valid_and_linked(self):
        posix_re = re.compile(r"^[a-z]{2,3}_[A-Z]{2}\.UTF-8(@[a-z]+)?$")
        for lcid_hex, entry in self.locales.items():
            self.assertRegex(lcid_hex, r"^[0-9a-f]{8}$")
            self.assertEqual(int(lcid_hex, 16), entry["lcid"])
            self.assertRegex(entry["posix_locale"], posix_re)
            self.assertIn(entry["default_klid"], self.keyboards, lcid_hex)
            self.assertGreater(entry["geo_id"], 0)
        self.assertIn("00000409", self.locales)
        self.assertIn("00000407", self.locales)

    def test_evdev_check_with_synthetic_lst(self):
        with tempfile.TemporaryDirectory() as td:
            lst = Path(td) / "evdev.lst"
            lines = ["! model"]
            for m in sorted({e["xkb_model"] for e in self.keyboards.values()}):
                lines.append(f"  {m:15s} Model {m}")
            lines.append("")
            lines.append("! layout")
            for lay in sorted({e["xkb_layout"] for e in self.keyboards.values()}):
                lines.append(f"  {lay:15s} Layout {lay}")
            lines.append("")
            lines.append("! variant")
            for lay, var in sorted({
                (e["xkb_layout"], e["xkb_variant"])
                for e in self.keyboards.values()
                if e["xkb_variant"]
            }):
                lines.append(f"  {var:15s} {lay}: Variant {var}")
            lst.write_text("\n".join(lines) + "\n", encoding="utf-8")
            self.assertEqual(mod.check_evdev(HEADER, lst), 0)

            # Remove one required variant and confirm check_evdev catches it.
            broken = "\n".join(l for l in lines if "fr-legacy" not in l) + "\n"
            lst.write_text(broken, encoding="utf-8")
            self.assertEqual(mod.check_evdev(HEADER, lst), 1)

    @unittest.skipUnless(EVDEV_LST.is_file(), "xkeyboard-config evdev.lst is not installed")
    def test_evdev_check_against_installed_system(self):
        self.assertEqual(mod.check_evdev(HEADER, EVDEV_LST), 0)


class TestApplyRegional(unittest.TestCase):
    def test_writes_keyboard_and_locale_files_atomically(self):
        with tempfile.TemporaryDirectory() as td:
            tmp = Path(td)
            kb_in = tmp / "keyboard"
            loc_in = tmp / "locale"
            kb_out = tmp / "default-keyboard"
            loc_out = tmp / "default-locale"

            kb_in.write_text("00000419\n", encoding="ascii")  # Russian (non-Latin)
            loc_in.write_text("00000407\n", encoding="ascii")  # German (Germany)

            rc = mod.main([
                "--table", str(HEADER),
                "--keyboard-file", str(kb_in),
                "--locale-file", str(loc_in),
                "--keyboard-out", str(kb_out),
                "--locale-out", str(loc_out),
                "--no-tools",
            ])
            self.assertEqual(rc, 0)

            kb_text = kb_out.read_text(encoding="utf-8")
            self.assertIn('XKBMODEL="pc105"', kb_text)
            self.assertIn('XKBLAYOUT="us,ru"', kb_text)
            self.assertIn('XKBVARIANT=""', kb_text)
            self.assertIn('XKBOPTIONS="grp:alt_shift_toggle"', kb_text)

            loc_text = loc_out.read_text(encoding="utf-8")
            self.assertIn('LANG="en_US.UTF-8"', loc_text)
            self.assertIn('LC_MESSAGES="en_US.UTF-8"', loc_text)
            self.assertIn('LC_NUMERIC="de_DE.UTF-8"', loc_text)
            self.assertIn('LC_TIME="de_DE.UTF-8"', loc_text)
            self.assertIn('LC_MONETARY="de_DE.UTF-8"', loc_text)

    def test_us_locale_does_not_add_unneeded_lc_overrides(self):
        with tempfile.TemporaryDirectory() as td:
            tmp = Path(td)
            loc_out = tmp / "default-locale"
            rc = mod.main([
                "--table", str(HEADER),
                "--lcid", "00000409",
                "--locale-out", str(loc_out),
                "--no-tools",
            ])
            self.assertEqual(rc, 0)
            loc_text = loc_out.read_text(encoding="utf-8")
            self.assertIn('LANG="en_US.UTF-8"', loc_text)
            self.assertIn('LC_MESSAGES="en_US.UTF-8"', loc_text)
            self.assertNotIn("LC_NUMERIC=", loc_text)

    def test_refuses_invalid_klid_and_lcid_without_overwriting(self):
        with tempfile.TemporaryDirectory() as td:
            tmp = Path(td)
            kb_out = tmp / "default-keyboard"
            loc_out = tmp / "default-locale"
            kb_out.write_text("KEEP\n", encoding="ascii")
            loc_out.write_text("KEEP\n", encoding="ascii")

            for bad in ("us;id", "../etc/passwd", "deadbeef", "0407:00000407"):
                rc = mod.main([
                    "--table", str(HEADER),
                    "--klid", bad,
                    "--lcid", bad,
                    "--keyboard-out", str(kb_out),
                    "--locale-out", str(loc_out),
                    "--no-tools",
                ])
                self.assertEqual(rc, 1, bad)
            self.assertEqual(kb_out.read_text(encoding="ascii"), "KEEP\n")
            self.assertEqual(loc_out.read_text(encoding="ascii"), "KEEP\n")

    def test_refuses_oversized_file(self):
        with tempfile.TemporaryDirectory() as td:
            tmp = Path(td)
            kb_in = tmp / "keyboard"
            kb_out = tmp / "default-keyboard"
            kb_in.write_text("0" * 512, encoding="ascii")
            rc = mod.main([
                "--table", str(HEADER),
                "--keyboard-file", str(kb_in),
                "--keyboard-out", str(kb_out),
                "--no-tools",
            ])
            self.assertEqual(rc, 1)
            self.assertFalse(kb_out.exists())

    def test_abnt2_uses_abnt2_model_and_variant_entries_preserved(self):
        keyboards, _ = mod.load_tables(HEADER)
        abnt = mod.effective_xkb(keyboards["00010416"])
        self.assertEqual(abnt, {"model": "abnt2", "layout": "br", "variant": "", "options": ""})
        us_intl = mod.effective_xkb(keyboards["00020409"])
        self.assertEqual(us_intl, {"model": "pc105", "layout": "us", "variant": "intl", "options": ""})

    def test_unattend_example_keeps_oemskipregional(self):
        text = UNATTEND_EXAMPLE.read_text(encoding="utf-8")
        self.assertIn("OEMSkipRegional = 1", text)
        self.assertIn("[RegionalSettings]", text)
        for key in ("Language", "SystemLocale", "UserLocale", "InputLocale"):
            self.assertIn(key, text)


if __name__ == "__main__":
    unittest.main()
