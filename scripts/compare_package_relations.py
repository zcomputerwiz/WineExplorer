#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
"""Compare Debian package relationships between two package directories."""

import argparse
import json
from pathlib import Path
import re
import shutil
import subprocess
import sys


FIELDS = ("Pre-Depends", "Depends", "Recommends")


class PackageError(Exception):
    pass


def split_top(text, separator):
    parts = []
    start = depth = 0
    for i, char in enumerate(text):
        if char == "(":
            depth += 1
        elif char == ")" and depth:
            depth -= 1
        elif char == separator and depth == 0:
            parts.append(text[start:i].strip())
            start = i + 1
    parts.append(text[start:].strip())
    return [part for part in parts if part]


def parse_alternative(text):
    text = " ".join(text.split())
    if "[" in text or "]" in text or "<" in text or ">" in text:
        if re.search(r"\[[^\]]*\]|<[^\>]*>", text):
            raise PackageError("cannot parse relation: %s" % text)
    match = re.fullmatch(
        r"([a-zA-Z0-9][a-zA-Z0-9+.-]*)(?:\:([a-zA-Z0-9][a-zA-Z0-9-]*))?"
        r"(?:\s*\(\s*(<<|<=|=|>=|>>)\s*([^)]+?)\s*\))?",
        text,
    )
    if not match:
        raise PackageError("cannot parse relation: %s" % text)
    name, qualifier, op, version = match.groups()
    return {
        "name": name,
        "qualifier": qualifier or "",
        "operator": op or "",
        "version": version.strip() if version else "",
    }


def alt_text(alt):
    text = alt["name"]
    if alt["qualifier"]:
        text += ":" + alt["qualifier"]
    if alt["operator"]:
        text += " (%s %s)" % (alt["operator"], alt["version"])
    return text


def parse_field(text):
    groups = []
    for group_text in split_top(text or "", ","):
        alternatives = [parse_alternative(item) for item in split_top(group_text, "|")]
        alternatives.sort(key=alt_text)
        groups.append({"alternatives": alternatives,
                       "key": tuple(sorted(tuple(sorted(a.items())) for a in alternatives)),
                       "text": " | ".join(alt_text(a) for a in alternatives)})
    groups.sort(key=lambda g: g["text"])
    return groups


def compare_versions(left, op, right):
    dpkg = shutil.which("dpkg")
    if not dpkg:
        raise PackageError("dpkg is required for version comparison")
    result = subprocess.run(
        [dpkg, "--compare-versions", left, op, right],
        stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, check=False,
    )
    if result.returncode not in (0, 1):
        raise PackageError("dpkg could not compare versions %s %s %s" % (
            left, op, right))
    return result.returncode == 0


def version_satisfies(alt, version):
    if not alt["operator"]:
        return True
    op = alt["operator"]
    wanted = alt["version"]
    return compare_versions(version, op, wanted)


def alternative_implies(g, h):
    if g["name"] != h["name"]:
        return False
    if h["qualifier"] and h["qualifier"] != g["qualifier"]:
        return False
    if not h["operator"]:
        return True
    if not g["operator"]:
        return False

    gv, hv = g["version"], h["version"]
    gop, hop = g["operator"], h["operator"]
    if gop == "=":
        return version_satisfies(h, gv)
    if gop in (">=", ">>"):
        if hop == ">=":
            return compare_versions(hv, "le", gv)
        if hop == ">>":
            if gop == ">=":
                return compare_versions(hv, "lt", gv)
            return compare_versions(hv, "le", gv)
    if gop in ("<=", "<<"):
        if hop == "<=":
            return compare_versions(hv, "ge", gv)
        if hop == "<<":
            if gop == "<=":
                return compare_versions(hv, "gt", gv)
            return compare_versions(hv, "ge", gv)
    return False


def group_implies(g, h):
    return all(any(alternative_implies(a, b) for b in h["alternatives"])
               for a in g["alternatives"])


def parse_control(text):
    fields = {}
    current = None
    for line in text.splitlines():
        if line.startswith((" ", "\t")) and current:
            fields[current] += "\n" + line.strip()
        elif ":" in line:
            current, value = line.split(":", 1)
            fields[current] = value.strip()
    return fields


def read_control(path):
    dpkg_deb = shutil.which("dpkg-deb")
    if not dpkg_deb:
        raise PackageError("dpkg-deb is required")
    result = subprocess.run(
        [dpkg_deb, "-f", str(path)],
        stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, check=False,
    )
    if result.returncode:
        raise PackageError("unreadable package %s: %s" % (
            path, result.stderr.strip()))
    fields = parse_control(result.stdout)
    missing = [name for name in ("Package", "Version", "Architecture")
               if not fields.get(name)]
    if missing:
        raise PackageError("unreadable package %s: missing %s" % (
            path, ", ".join(missing)))
    try:
        relations = {field: parse_field(fields.get(field, ""))
                     for field in FIELDS}
    except PackageError as error:
        raise PackageError("unreadable package %s: %s" % (path, error))
    return {
        "name": fields["Package"].strip(),
        "version": fields["Version"].strip(),
        "arch": fields["Architecture"].strip(),
        "path": str(path),
        "relations": relations,
        "provides": parse_field(fields.get("Provides", "")),
    }


def scan_side(folder):
    side = Path(folder)
    if not side.is_dir():
        raise PackageError("side is not a readable directory: %s" % side)
    debs = sorted((p for p in side.rglob("*.deb") if p.is_file()),
                  key=lambda p: str(p).lower())
    if not debs:
        raise PackageError("side without packages: %s" % side)
    return [read_control(path) for path in debs]


def package_map(packages):
    result = {}
    for package in packages:
        result.setdefault((package["name"], package["arch"]), []).append(package)
    return result


def met_by_own(alt, packages):
    """Whether one of our own packages is or provides what the relation asks for, in a version that fits."""
    for package in packages:
        if package["name"] == alt["name"] and version_satisfies(alt, package["version"]):
            return True
        for group in package["provides"]:
            for provided in group["alternatives"]:
                if provided["name"] == alt["name"] and (not alt["operator"] or (
                        provided["operator"] and version_satisfies(alt, provided["version"]))):
                    return True
    return False


def required(package):
    """What must be installed for a package. A recommended package may be missing."""
    return package["relations"]["Pre-Depends"] + package["relations"]["Depends"] if package else []


def compare_sides(old_packages, new_packages):
    result = {"errors": [], "package_changes": [], "relation_changes": [], "outside_requirements": []}
    old_map, new_map = package_map(old_packages), package_map(new_packages)
    for side, mapping in (("old", old_map), ("new", new_map)):
        for (name, arch), packages in mapping.items():
            if len({p["version"] for p in packages}) > 1:
                result["errors"].append("%s side has two versions of %s %s: %s" % (
                    side, name, arch, ", ".join(sorted(p["path"] for p in packages))))
    if result["errors"]:
        return result

    for key in sorted(set(old_map) ^ set(new_map)):
        kind, files = ("removed", old_map[key]) if key in old_map else ("added", new_map[key])
        result["package_changes"].append({"type": kind, "name": key[0], "arch": key[1],
                                          "files": [p["path"] for p in files]})

    own_names = {p["name"] for p in new_packages}
    for key in sorted(new_map):
        new_package = new_map[key][0]
        old_package = old_map[key][0] if key in old_map else None
        for field in FIELDS:
            old_groups = {g["key"]: g for g in old_package["relations"][field]} if old_package else {}
            new_groups = {g["key"]: g for g in new_package["relations"][field]}
            base = {"field": field, "package": key[0], "arch": key[1]}
            result["relation_changes"] += [dict(base, type="removed", relation=group["text"])
                                           for k, group in old_groups.items() if k not in new_groups]
            for k, group in new_groups.items():
                if k in old_groups:
                    continue
                names = {a["name"] for a in group["alternatives"]}
                already = sorted({"%s:%s" % (p["name"], p["arch"]) for p in old_packages for g in required(p)
                                  for a in g["alternatives"] if a["name"] in names})
                met = (any(group_implies(g, group) for g in required(old_package)) or
                       any(met_by_own(a, new_packages) for a in group["alternatives"]))
                event = dict(base, type="added", relation=group["text"], outside=not met,
                             new_package_version_mismatch=not met and bool(names & own_names),
                             already_required=bool(already), already_required_by=already)
                result["relation_changes"].append(event)
                if field != "Recommends" and not met:
                    result["outside_requirements"].append(event)
    return result


def plain_output(old, new, result):
    print("Comparing %s -> %s" % (old, new))
    for change in result["package_changes"]:
        print("%s package: %s:%s" % (
            "Added" if change["type"] == "added" else "Removed",
            change["name"], change["arch"]))
    for event in result["relation_changes"]:
        line = "%s %s: %s" % (
            "Added" if event["type"] == "added" else "Removed", event["field"], event["relation"])
        line += " (package %s:%s)" % (event["package"], event["arch"])
        if event.get("outside"):
            line += " [outside package]"
        if event.get("new_package_version_mismatch"):
            line += " [new package version does not meet relation]"
        if event.get("already_required"):
            line += " [already required by " + ", ".join(event["already_required_by"]) + "]"
        print(line)
    if result["outside_requirements"]:
        print("New external requirements:")
        for event in result["outside_requirements"]:
            print("  %s: %s" % (event["field"], event["relation"]))
    for error in result["errors"]:
        print("ERROR: " + error)


def main(argv=None):
    parser = argparse.ArgumentParser(
        description="Compare package relationships in two Debian package folders.")
    parser.add_argument("old")
    parser.add_argument("new")
    parser.add_argument("--json", action="store_true")
    args = parser.parse_args(argv)
    try:
        if not shutil.which("dpkg"):
            raise PackageError("dpkg is required for package comparison")
        old, new = scan_side(args.old), scan_side(args.new)
        result = compare_sides(old, new)
        code = 2 if result["errors"] else (
            1 if result["outside_requirements"] else 0)
    except (PackageError, OSError) as error:
        result = {"errors": [str(error)], "package_changes": [],
                  "relation_changes": [], "outside_requirements": []}
        code = 2
    if args.json:
        print(json.dumps({"old": args.old, "new": args.new,
                          "exit_code": code,
                          "package_changes": result["package_changes"],
                          "relation_changes": result["relation_changes"],
                          "outside_requirements": result["outside_requirements"],
                          "errors": result["errors"]},
                         indent=2, sort_keys=True))
    else:
        plain_output(args.old, args.new, result)
    return code


if __name__ == "__main__":
    sys.exit(main())
