#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# check-order.py EXPECTED LOG [SESSION...]: for each session of EXPECTED (expected-windows-order.txt) found in LOG (a
# probe log, xamlprobe.txt or a lab run's output), whether its patterns match lines of that session in order. Sessions
# not in the log are skipped, unless named on the command line. Exit code: the number of sessions that fail.
import re
import sys


def load(path):
    checks = {}
    with open(path, encoding="utf-8") as f:
        for line in f:
            line = line.rstrip("\r\n")
            if not line or line.startswith("#"):
                continue
            session, _, pattern = line.partition(" ")
            checks.setdefault(session, []).append(re.compile(pattern))
    return checks


def main():
    if len(sys.argv) < 3:
        sys.exit("usage: check-order.py EXPECTED LOG [SESSION...]")
    checks = load(sys.argv[1])
    wanted = set(sys.argv[3:])
    with open(sys.argv[2], encoding="utf-8", errors="replace") as f:
        log = [l.rstrip("\r\n") for l in f]
    failures = 0
    for session in sorted(wanted - checks.keys()):
        print(f"FAIL {session}: no expected order for it")
        failures += 1
    for session, patterns in checks.items():
        lines = [l[len(session) + 1:] for l in log if l.startswith(session + " ")]
        if not lines:
            if session in wanted:
                print(f"FAIL {session}: not in the log")
                failures += 1
            continue
        k = 0
        for line in lines:
            if k < len(patterns) and patterns[k].match(line):
                k += 1
        if k == len(patterns):
            print(f"ok   {session}: {len(patterns)} lines in order")
        else:
            print(f"FAIL {session}: {k} of {len(patterns)} in order; next missing: {patterns[k].pattern}")
            failures += 1
    return failures


if __name__ == "__main__":
    sys.exit(main())
