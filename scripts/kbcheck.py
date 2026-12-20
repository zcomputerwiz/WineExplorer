#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
"""Check the known-bugs and session-tag tables."""

import argparse
from pathlib import Path
import re
import sys
from typing import NamedTuple


ID = re.compile(r"B(?:[0-9]+|([A-Z]{2,5})-[0-9]+)[a-z]?\Z")
REFERENCE = re.compile(r"\bB(?:[0-9]+[a-z]?|[A-Z]{2,5}-[0-9]+[a-z]?)\b")
DETAIL = re.compile(r"^##\s+(B(?:[0-9]+[a-z]?|[A-Z]{2,5}-[0-9]+[a-z]?)):")
SEPARATOR = re.compile(r":?-{3,}:?\Z")
HEADERS = {
    ("Tag", "Session", "Area"): "tag",
    ("#", "Bug", "Reported", "State"): "bug",
}


class Finding(NamedTuple):
    line: int
    message: str


def cells(line):
    """Split a pipe row, retaining escaped pipes and matched code spans."""
    line = line.strip()
    if not line:
        return None
    parts = []
    current = []
    i = 1 if line.startswith("|") else 0
    ended_on_separator = False
    while i < len(line):
        char = line[i]
        if char == "\\" and i + 1 < len(line):
            current.append(line[i:i + 2])
            i += 2
            ended_on_separator = False
        elif char == "`":
            end = i
            while end < len(line) and line[end] == "`":
                end += 1
            ticks = end - i
            close = re.search(r"(?<!`)`{" + str(ticks) + r"}(?!`)", line[end:])
            if close:
                end += close.end()
            current.append(line[i:end])
            i = end
            ended_on_separator = False
        elif char == "|":
            parts.append("".join(current).strip())
            current = []
            i += 1
            ended_on_separator = True
        else:
            current.append(char)
            i += 1
            ended_on_separator = False
    if not line.startswith("|") and not parts:
        return None
    if not ended_on_separator:
        parts.append("".join(current).strip())
    return parts


def is_separator(row):
    return bool(row) and all(SEPARATOR.fullmatch(cell) for cell in row)


def check(text):
    """Return lists of line-numbered errors and warnings."""
    lines = text.splitlines()
    errors = []
    warnings = []
    rows = {"tag": [], "bug": []}
    found = set()
    active = None
    i = 0
    while i < len(lines):
        line = lines[i]
        row = cells(line)
        header = HEADERS.get(tuple(row)) if row is not None else None
        if header:
            active = header
            found.add(header)
            i += 1
            continue
        if active and not line.strip():
            end = i + 1
            while end < len(lines) and not lines[end].strip():
                end += 1
            following = cells(lines[end]) if end < len(lines) else None
            next_header = HEADERS.get(tuple(following)) if following is not None else None
            other_header = (
                following is not None and end + 1 < len(lines)
                and is_separator(cells(lines[end + 1]))
            )
            if following is not None and next_header != active and (next_header or other_header):
                active = None
            elif following is not None:
                errors.append(Finding(i + 1, f"blank line splits {active} table"))
            else:
                active = None
            i = end
            continue
        if active and row is not None:
            if not is_separator(row):
                rows[active].append((i + 1, row))
        else:
            active = None
        i += 1

    for kind in ("tag", "bug"):
        if kind not in found:
            errors.append(Finding(1, f"missing {kind} table"))

    tags = {}
    for line, row in rows["tag"]:
        if len(row) != 3:
            errors.append(Finding(line, f"tag row has {len(row)} cells; expected 3"))
        if row:
            tag = row[0]
            if tag in tags:
                errors.append(Finding(line, f"duplicate tag {tag} (first at line {tags[tag]})"))
            else:
                tags[tag] = line

    ids = {}
    for line, row in rows["bug"]:
        if len(row) != 4:
            errors.append(Finding(line, f"bug row has {len(row)} cells; expected 4"))
        bug_id = row[0] if row else ""
        match = ID.fullmatch(bug_id)
        if not match:
            errors.append(Finding(line, f"invalid bug id {bug_id!r}"))
        else:
            if bug_id in ids:
                errors.append(Finding(line, f"duplicate id {bug_id} (first at line {ids[bug_id]})"))
            else:
                ids[bug_id] = line
            if match.group(1) and match.group(1) not in tags:
                errors.append(Finding(line, f"unregistered tag {match.group(1)}"))
        if len(row) == 4:
            if not row[1]:
                errors.append(Finding(line, "empty Bug cell"))
            if not row[3]:
                errors.append(Finding(line, "empty State cell"))

    for line, text_line in enumerate(lines, 1):
        detail = DETAIL.match(text_line)
        if detail and detail.group(1) not in ids:
            warnings.append(Finding(line, f"detail section {detail.group(1)} has no row"))
        for bug_id in dict.fromkeys(REFERENCE.findall(text_line)):
            if bug_id not in ids:
                warnings.append(Finding(line, f"reference {bug_id} has no row"))
    return sorted(errors), sorted(warnings)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "path", nargs="?", type=Path,
        default=Path(__file__).resolve().parent.parent / "docs" / "KNOWN_BUGS.md",
    )
    args = parser.parse_args()
    try:
        text = args.path.read_text(encoding="utf-8")
    except (OSError, UnicodeError) as exc:
        print(f"{args.path}: {exc}", file=sys.stderr)
        return 1
    errors, warnings = check(text)
    for level, findings in (("error", errors), ("warning", warnings)):
        for finding in findings:
            print(f"{args.path}:{finding.line}: {level}: {finding.message}")
    return bool(errors)


if __name__ == "__main__":
    sys.exit(main())
