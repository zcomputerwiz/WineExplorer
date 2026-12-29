#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
"""The theme files and visual styles as the package has them: no name twice (BGFX-22), no style in a folder of Wine's, and a
style that paints the taskbar paints what stands on it too (BGFX-21). python3 scripts/test_theme_files.py"""

import io
import json
import re
import shutil
import subprocess
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
THEMES = ROOT / "src/resources/themes"


def text(path):
    raw = path.read_bytes()
    return raw.decode("utf-16" if raw[:2] in (b"\xff\xfe", b"\xfe\xff") else "utf-8", "replace")


def value(theme, key):
    found = re.search(rf"^{key}=(.*)$", text(theme), re.M)
    return found.group(1).strip() if found else ""


class ThemeFiles(unittest.TestCase):
    def test_names_are_there_once(self):
        """what Display Properties lists: the files of the package, and one that each icon pack makes"""
        names = [value(f, "DisplayName") for f in THEMES.glob("*.theme")]
        names += [json.loads(f.read_text(encoding="utf-8"))["display_name"] for f in (ROOT / "assets/iconpacks").glob("*.json")]
        self.assertGreater(len(names), 5)
        self.assertEqual(sorted(names), sorted(set(names)))

    def test_no_style_in_the_folder_of_wine(self):
        """Wine's style is resources\\themes\\aero: names that differ in case only are one name to Windows, two folders on Linux"""
        for theme in THEMES.rglob("*.theme"):
            self.assertNotRegex(value(theme, "Path").lower(), r"\\themes\\aero\\", theme.name)
        package = text(ROOT / "installer/package-wine.sh")
        self.assertNotRegex(package, r"(?i)/themes/aero[/\"]")
        for theme in THEMES.glob("AeroOpen.theme"):
            folder = value(theme, "Path").split("\\")[-2]
            self.assertIn(f"/themes/{folder}/Aero.msstyles", package)

    def test_colour_schemes_are_there_once(self):
        """each name in COLORNAMES is a line in the list of colours; an alias showed the same scheme twice"""
        for rc in THEMES.glob("*-open/*.rc"):
            colours = re.search(r'^1 COLORNAMES\s+\{L"(.*)"\}', text(rc), re.M).group(1).split("\\0")
            sizes = re.search(r'^1 SIZENAMES\s+\{L"(.*)"\}', text(rc), re.M).group(1).split("\\0")
            files = re.search(r'^1 FILERESNAMES\s+\{L"(.*)"\}', text(rc), re.M).group(1).split("\\0")
            colours, sizes, files = ([n for n in names if n] for names in (colours, sizes, files))
            self.assertEqual(len(files), len(colours) * len(sizes), rc.name)
            self.assertEqual(len(files), len(set(files)), rc.name)

    def test_what_stands_on_a_painted_taskbar(self):
        """a class that is missing falls back to the buttons of dialogs, light ones on Aero's dark bar"""
        needed = {"Start::Button", "TaskBand::Toolbar.Button", "TaskBand.FlashButton", "TaskBar::Toolbar.Button",
                  "TrayNotifyHoriz::Button", "TrayNotifyHorizOpen::Button", "TrayNotify::Clock"}
        painted = 0
        for ini in THEMES.glob("*-open/textfiles/*.INI"):
            parts = set(re.findall(r"^\[([^\]]+)\]", text(ini), re.M))
            if "TaskBar.BackgroundBottom" not in parts:
                continue
            painted += 1
            self.assertEqual(needed - parts, set(), ini.name)
        self.assertGreaterEqual(painted, 2)

    @unittest.skipUnless(shutil.which("rsvg-convert"), "no rsvg-convert")
    def test_corners_of_the_title_bar_are_whole_pixels(self):
        # a window's region is cut from this picture; a half transparent pixel shows what was in the window before: black
        from PIL import Image
        svg = THEMES / "luna-open/svg/REACTOS_FRAMECAPTION.svg"
        png = subprocess.run(["rsvg-convert", str(svg)], check=True, capture_output=True).stdout
        picture = Image.open(io.BytesIO(png)).convert("RGBA")
        self.assertEqual({a for _, a in picture.getchannel("A").getcolors()}, {0, 255})
        for y in (0, 29):   # the outline is one colour from corner to corner
            top = [picture.getpixel((x, y)) for x in range(8, 58)]
            self.assertEqual(len(set(top)), 1, top)

    def test_pictures_are_there(self):
        """every ImageFile of the Aero style is in its .rc file and drawn"""
        style = THEMES / "aero-open"
        rc = text(style / "aero.rc").upper()
        for image in set(re.findall(r"^(?:Glyph)?ImageFile\s*=\s*(\S+)", text(style / "textfiles/NormalAero.INI"), re.M)):
            name = image.upper().replace("\\", "_").rsplit(".", 1)[0]
            self.assertIn(f"{name}_BMP BITMAP", rc)
            self.assertTrue((style / "svg" / f"{name}.svg").is_file(), name)


if __name__ == "__main__":
    unittest.main()
