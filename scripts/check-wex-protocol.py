#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
"""check-wex-protocol.py CANONICAL OTHER [OTHER...]: the copies of wex-window-v1.xml against the compositor's.

CANONICAL is the compositor's XML (wexcomp/protocols/wex-window-v1.xml), the contract. Each OTHER is a copy the shell
(src/dlls/wexhost/wex-window-v1.xml) or Wine (dlls/winewayland.drv/wex-window-v1.xml) generates its bindings from. Wayland
numbers requests and events by their order in the XML, so a copy that carries an older version must be exactly the
canonical protocol cut at that version: for every interface it has, the same version or lower, and the requests,
events and enums whose `since` is at most that version, in the same order with the same arguments. A copy at the same
version must equal the canonical one. Interfaces the copy lacks are reported (the shell and Wine may carry a subset of
the interfaces; --allow-missing-interfaces accepts that). The text of descriptions is not compared.

Exit status 0 when every copy matches, 1 when one does not, 2 on a usage or parse error.
"""
import sys
import xml.etree.ElementTree as ET


def load(path):
    try:
        root = ET.parse(path).getroot()
    except (OSError, ET.ParseError) as e:
        print("error: %s: %s" % (path, e))
        sys.exit(2)
    out = {}
    for iface in root.findall("interface"):
        name = iface.get("name")
        version = int(iface.get("version", "1"))
        items = {"request": [], "event": []}
        for kind in ("request", "event"):
            for m in iface.findall(kind):
                args = [(a.get("name"), a.get("type"), a.get("interface"), a.get("enum"), a.get("allow-null"))
                        for a in m.findall("arg")]
                items[kind].append({"name": m.get("name"), "since": int(m.get("since", "1")),
                                    "type": m.get("type"), "args": args})
        enums = {}
        for e in iface.findall("enum"):
            enums[e.get("name")] = {"since": int(e.get("since", "1")), "bitfield": e.get("bitfield"),
                                    "entries": [(x.get("name"), x.get("value"), x.get("since", "1"))
                                                for x in e.findall("entry")]}
        out[name] = {"version": version, "items": items, "enums": enums}
    return out


def cut(items, version):
    return [m for m in items if m["since"] <= version]


def compare(canon, other, allow_missing):
    problems = []
    for name, o in other.items():
        c = canon.get(name)
        if c is None:
            problems.append("interface %s is not in the canonical protocol" % name)
            continue
        if o["version"] > c["version"]:
            problems.append("%s: version %d is newer than the canonical %d" % (name, o["version"], c["version"]))
            continue
        for kind in ("request", "event"):
            want = cut(c["items"][kind], o["version"])
            have = o["items"][kind]
            for i in range(max(len(want), len(have))):
                w = want[i] if i < len(want) else None
                h = have[i] if i < len(have) else None
                if w == h:
                    continue
                if w is None:
                    problems.append("%s: extra %s %s at opcode %d (not in the canonical protocol up to v%d)"
                                    % (name, kind, h["name"], i, o["version"]))
                elif h is None:
                    problems.append("%s: missing %s %s (opcode %d, since %d)" % (name, kind, w["name"], i, w["since"]))
                elif w["name"] != h["name"]:
                    problems.append("%s: %s opcode %d is %s, canonical has %s (order differs)"
                                    % (name, kind, i, h["name"], w["name"]))
                else:
                    what = "args" if w["args"] != h["args"] else "since/type"
                    problems.append("%s: %s %s differs in %s: canonical %s, copy %s"
                                    % (name, kind, w["name"], what,
                                       w["args"] if what == "args" else (w["since"], w["type"]),
                                       h["args"] if what == "args" else (h["since"], h["type"])))
        for ename, ce in c["enums"].items():
            if ce["since"] > o["version"]:
                continue
            oe = o["enums"].get(ename)
            if oe is None:
                problems.append("%s: missing enum %s (since %d)" % (name, ename, ce["since"]))
                continue
            want_entries = [x for x in ce["entries"] if int(x[2]) <= o["version"]]
            if oe["entries"] != want_entries or oe["bitfield"] != ce["bitfield"]:
                problems.append("%s: enum %s differs from the canonical one" % (name, ename))
        for ename in o["enums"]:
            if ename not in c["enums"] or c["enums"][ename]["since"] > o["version"]:
                problems.append("%s: extra enum %s" % (name, ename))
    if not allow_missing:
        for name in canon:
            if name not in other:
                problems.append("interface %s is missing (use --allow-missing-interfaces for a subset)" % name)
    return problems


def main(argv):
    allow = "--allow-missing-interfaces" in argv
    paths = [a for a in argv[1:] if not a.startswith("--")]
    if len(paths) < 2:
        print(__doc__)
        return 2
    canon = load(paths[0])
    rc = 0
    for path in paths[1:]:
        other = load(path)
        problems = compare(canon, other, allow)
        versions = ", ".join("%s v%d" % (n, o["version"]) for n, o in other.items())
        if problems:
            rc = 1
            print("FAIL %s (%s)" % (path, versions))
            for p in problems:
                print("  " + p)
        else:
            print("PASS %s matches %s (%s)" % (path, paths[0], versions))
    return rc


if __name__ == "__main__":
    sys.exit(main(sys.argv))
