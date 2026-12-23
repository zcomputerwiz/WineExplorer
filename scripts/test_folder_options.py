#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
"""Source-level checks for Folder Options and Recycle Bin Properties (no build required)."""

from pathlib import Path
import re
import unittest

ROOT = Path(__file__).resolve().parent.parent
WINE = ROOT / "wine"
SHELL32 = WINE / "dlls/shell32"

TOUCHED_FILES = [
    SHELL32 / "folder_options.c",
    SHELL32 / "shellord.c",
    SHELL32 / "shell32_main.h",
    SHELL32 / "shresdef.h",
    SHELL32 / "shell32.rc",
    SHELL32 / "shell32.spec",
    SHELL32 / "shell32.rgs",
    SHELL32 / "Makefile.in",
    SHELL32 / "enumidlist.c",
    SHELL32 / "shlview.c",
    SHELL32 / "ebrowser.c",
    SHELL32 / "shlfileop.c",
    SHELL32 / "shlview_cmenu.c",
    SHELL32 / "cpanelfolder.c",
    SHELL32 / "tests/settings.c",
    SHELL32 / "tests/Makefile.in",
    WINE / "include/shlobj.h",
    WINE / "loader/wine.inf.in",
    WINE / "dlls/comdlg32/filedlg.c",
    WINE / "dlls/comdlg32/itemdlg.c",
    ROOT / "src/dlls/wexbrowse/browser_ui.c",
    ROOT / "src/dlls/wexbrowse/explorer.c",
    ROOT / "src/dlls/wexshell/desktop_view.h",
    ROOT / "src/dlls/wexshell/desktop_view.c",
    ROOT / "scripts/folder-options-check.sh",
]


class FolderOptionsTests(unittest.TestCase):
    def test_module_and_exports(self):
        self.assertTrue((SHELL32 / "folder_options.c").is_file())
        makefile = (SHELL32 / "Makefile.in").read_text(encoding="utf-8")
        self.assertIn("folder_options.c", makefile)
        spec = (SHELL32 / "shell32.spec").read_text(encoding="utf-8")
        for sym in ("Options_RunDLL", "Options_RunDLLA", "Options_RunDLLW"):
            self.assertRegex(spec, rf"@ stdcall {sym}\(")

    def test_resources_and_styles(self):
        hdr = (SHELL32 / "shresdef.h").read_text(encoding="utf-8")
        rc = (SHELL32 / "shell32.rc").read_text(encoding="utf-8")
        for dlg in (
            "IDD_FOLDER_OPTIONS_GENERAL",
            "IDD_FOLDER_OPTIONS_VIEW",
            "IDD_FOLDER_OPTIONS_FILETYPES",
            "IDD_RECYCLE_BIN_PROPERTIES",
        ):
            self.assertIn(dlg, hdr)
            self.assertIn(f"{dlg} DIALOGEX", rc)
        # Check the newly added dialog templates use numeric control style constants
        m = re.search(r"IDD_FOLDER_OPTIONS_GENERAL DIALOGEX.*?IDD_FILE_PROPERTIES DIALOGEX", rc, flags=re.S)
        self.assertIsNotNone(m, "Could not locate Folder Options dialog block in shell32.rc")
        new_block = re.sub(r"/\*.*?\*/", "", m.group(0), flags=re.S)
        for token in ("LVS_REPORT", "LVS_SINGLESEL", "LVS_SHAREIMAGELISTS", "LVS_SHOWSELALWAYS",
                      "TVS_DISABLEDRAGDROP", "TVS_LINESATROOT"):
            self.assertNotIn(token, new_block, f"{token} should be a numeric constant in the new dialogs")

    def test_control_panel_registration(self):
        rgs = (SHELL32 / "shell32.rgs").read_text(encoding="utf-8")
        clsid = "{6DFD7C5C-2451-11d3-A299-00C04F8EF6AF}"
        self.assertEqual(rgs.count(clsid), 2, "Folder Options CLSID must be in CLSID and ControlPanel\\NameSpace")
        self.assertIn("Options_RunDLL 0", rgs)

    def test_wine_inf_advanced_folder_entries(self):
        inf = (WINE / "loader/wine.inf.in").read_text(encoding="utf-8")
        self.assertIn(r'HKLM,%CurrentVersion%\Explorer\Advanced\Folder,"Type",,"group"', inf)
        for required in (
            r"Folder\Hidden\NOHIDDEN",
            r"Folder\Hidden\SHOWALL",
            r"Folder\HideFileExt",
            r"Folder\SuperHidden",
            r"Folder\ShowFullPath",
            r"Folder\ShowFullPathAddress",
            r"Folder\ControlPanelInMyComputer",
            r"Folder\SuperHidden\Policy\DontShowSuperHidden",
        ):
            self.assertIn(required, inf)

    def test_menus_and_recycle_bin_wiring(self):
        bui = (ROOT / "src/dlls/wexbrowse/browser_ui.c").read_text(encoding="utf-8")
        self.assertNotIn("MF_STRING | MF_GRAYED, IDM_TOOLS_FOLDEROPTIONS", bui)
        self.assertIn("case IDM_TOOLS_FOLDEROPTIONS:", bui)
        self.assertIn("Options_RunDLL 0", bui)
        self.assertIn('wex_shell_restricted(L"NoFolderOptions")', bui)

        dv = (ROOT / "src/dlls/wexshell/desktop_view.c").read_text(encoding="utf-8")
        self.assertNotIn("Options_RunDLL 7", dv)
        self.assertIn("SHObjectProperties(hwnd, SHOP_FILEPATH,", dv)

        cp = (SHELL32 / "cpanelfolder.c").read_text(encoding="utf-8")
        self.assertIn("REST_NOFOLDEROPTIONS", cp)

    def test_shellstate_tests_registered(self):
        self.assertTrue((SHELL32 / "tests/settings.c").is_file())
        tmk = (SHELL32 / "tests/Makefile.in").read_text(encoding="utf-8")
        self.assertIn("settings.c", tmk)

    def test_line_endings_and_markers(self):
        for path in TOUCHED_FILES:
            data = path.read_bytes()
            self.assertNotIn(b"\r\n", data, f"CRLF found in {path}")
            text = data.decode("utf-8")
            self.assertNotRegex(text, re.compile(r"^(<{7}|>{7})( |$)", re.M), f"conflict marker in {path}")


if __name__ == "__main__":
    unittest.main()
