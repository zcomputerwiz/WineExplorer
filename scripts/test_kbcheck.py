#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
"""Tests for the known-bugs table checker."""

import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

# python3 -I ignores the current directory: the module is next to this test
sys.path.insert(0, os.path.dirname(os.path.realpath(__file__)))
import kbcheck  # noqa: E402


def document(tags="| ABC | session | area |", bugs="| B1 | bug | reporter | open |"):
    return (
        "| Tag | Session | Area |\n"
        "|---|---|---|\n"
        f"{tags}\n"
        "\n"
        "| # | Bug | Reported | State |\n"
        "|---|---|---|---|\n"
        f"{bugs}\n"
    )


class TestKbcheck(unittest.TestCase):
    def assert_error(self, text, line, message):
        errors, _ = kbcheck.check(text)
        self.assertIn(kbcheck.Finding(line, message), errors)

    def test_cell_count(self):
        self.assert_error(
            document(tags="| ABC | session |"), 3,
            "tag row has 2 cells; expected 3",
        )
        self.assert_error(
            document(bugs="| B1 | bug | reporter | open | extra |"), 7,
            "bug row has 5 cells; expected 4",
        )

    def test_id_format(self):
        self.assert_error(
            document(bugs="| B123AB | bug | reporter | open |"), 7,
            "invalid bug id 'B123AB'",
        )

    def test_unregistered_tag(self):
        self.assert_error(
            document(bugs="| BXYZ-1 | bug | reporter | open |"), 7,
            "unregistered tag XYZ",
        )

    def test_duplicates(self):
        self.assert_error(
            document(tags="| ABC | session | area |\n| ABC | other | area |"),
            4, "duplicate tag ABC (first at line 3)",
        )
        self.assert_error(
            document(bugs="| B1 | bug | reporter | open |\n| B1 | other | reporter | open |"),
            8, "duplicate id B1 (first at line 7)",
        )

    def test_split_tables(self):
        self.assert_error(
            document(tags="| ABC | session | area |\n\n| DEF | session | area |"),
            4, "blank line splits tag table",
        )
        self.assert_error(
            document(bugs="| B1 | bug | reporter | open |\n\n| B2 | bug | reporter | open |"),
            8, "blank line splits bug table",
        )

    def test_empty_cells(self):
        self.assert_error(
            document(bugs="| B1 |  | reporter | open |"), 7, "empty Bug cell",
        )
        self.assert_error(
            document(bugs="| B1 | bug | reporter |  |"), 7, "empty State cell",
        )

    def test_pipes_in_code_spans_and_escaped_pipes(self):
        text = document(
            tags=r"| ABC | `a|b` | escaped \| pipe |",
            bugs=r"| BABC-1a | `a|b`, ``c|`d`|e`` and \| | reporter | open |",
        )
        self.assertEqual(kbcheck.check(text), ([], []))

    def test_unmatched_backtick_does_not_hide_separator(self):
        self.assert_error(
            document(bugs="| B1 | unmatched ` | reporter | open | extra |"), 7,
            "bug row has 5 cells; expected 4",
        )

    def test_optional_outer_pipes_and_escaped_final_pipe(self):
        text = document(
            tags="ABC | session | area",
            bugs=r"BABC-1 | bug | reporter | ends with \|",
        )
        self.assertEqual(kbcheck.check(text), ([], []))
        self.assertEqual(kbcheck.cells(r"| a | b\\| c |"), ["a", r"b\\", "c"])

    def test_unknown_reference_and_detail_are_warnings(self):
        text = document() + "See B999 and BXYZ-3.\n## B42: details\n"
        errors, warnings = kbcheck.check(text)
        self.assertEqual(errors, [])
        self.assertIn(kbcheck.Finding(8, "reference B999 has no row"), warnings)
        self.assertIn(kbcheck.Finding(8, "reference BXYZ-3 has no row"), warnings)
        self.assertIn(kbcheck.Finding(9, "detail section B42 has no row"), warnings)

    def test_unrelated_table_after_blank_is_not_a_split(self):
        text = document() + "\n| Name | Value |\n|---|---|\n| x | y |\n"
        self.assertEqual(kbcheck.check(text), ([], []))

    def test_cli_exit_status_and_line_number(self):
        script = Path(kbcheck.__file__)
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "bugs.md"
            path.write_text(document() + "See B999.\n", encoding="utf-8")
            result = subprocess.run(
                [sys.executable, str(script), str(path)],
                capture_output=True, text=True, check=False,
            )
            self.assertEqual(result.returncode, 0)
            self.assertIn(":8: warning: reference B999 has no row", result.stdout)
            path.write_text(document(bugs="| bad | bug | reporter | open |"), encoding="utf-8")
            result = subprocess.run(
                [sys.executable, str(script), str(path)],
                capture_output=True, text=True, check=False,
            )
            self.assertEqual(result.returncode, 1)
            self.assertIn(":7: error: invalid bug id 'bad'", result.stdout)


class TestKnownBugsFile(unittest.TestCase):
    def test_real_file_has_no_errors(self):
        path = Path(__file__).resolve().parent.parent / "docs" / "KNOWN_BUGS.md"
        errors, _ = kbcheck.check(path.read_text(encoding="utf-8"))
        self.assertEqual(errors, [])


if __name__ == "__main__":
    unittest.main()
