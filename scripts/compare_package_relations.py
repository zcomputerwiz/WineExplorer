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
            if gop == ">=":
                return compare_versions(hv, "le", gv)
            return compare_versions(hv, "le", gv)
        if hop == ">>":
            if gop == ">=":
                return compare_versions(hv, "lt", gv)
            return compare_versions(hv, "le", gv)
    if gop in ("<=", "<<"):
        if hop == "<=":
            if gop == "<=":
                return compare_versions(hv, "ge", gv)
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


def meets_alternative(alt, new_packages, new_names, old_names):
    candidates = [p for p in new_packages
                  if p["name"] == alt["name"]]
    for package in candidates:
        if alt["operator"] and not version_satisfies(alt, package["version"]):
            continue
        return True
    for package in new_packages:
        for group in package["provides"]:
            for provided in group["alternatives"]:
                if provided["name"] != alt["name"]:
                    continue
                if alt["operator"] and (
                    not provided["operator"] or
                    not version_satisfies(alt, provided["version"])
                ):
                    continue
                return True
    return alt["name"] in new_names or alt["name"] in old_names


def compare_sides(old_packages, new_packages):
    old_map, new_map = package_map(old_packages), package_map(new_packages)
    duplicate_errors = []
    for side, mapping in (("old", old_map), ("new", new_map)):
        for (name, arch), packages in mapping.items():
            versions = sorted(set(p["version"] for p in packages))
            if len(versions) > 1:
                duplicate_errors.append(
                    "%s side has two versions of %s %s: %s" % (
                        side, name, arch, ", ".join(sorted(p["path"] for p in packages))))
    if duplicate_errors:
        return {"errors": duplicate_errors, "package_changes": [],
                "relation_changes": [], "outside_requirements": []}

    package_changes = []
    for key in sorted(set(old_map) | set(new_map)):
        if key not in old_map:
            package_changes.append({"type": "added", "name": key[0],
                                    "arch": key[1],
                                    "files": [p["path"] for p in new_map[key]]})
        elif key not in new_map:
            package_changes.append({"type": "removed", "name": key[0],
                                    "arch": key[1],
                                    "files": [p["path"] for p in old_map[key]]})

    new_names = {p["name"] for p in new_packages}
    old_names = {p["name"] for p in old_packages}
    relation_changes, outside_requirements = [], []

    old_required = set()
    for package in old_packages:
        for field in ("Pre-Depends", "Depends"):
            for group in package["relations"][field]:
                old_required.update(a["name"] for a in group["alternatives"])

    for key in sorted(set(new_map)):
        name, arch = key
        new_package = new_map[key][0]
        old_package = old_map[key][0] if key in old_map else None

        for field in FIELDS:
            old_groups = (old_package["relations"][field]
                          if old_package else [])
            new_groups = new_package["relations"][field]
            old_by_key = {g["key"]: g for g in old_groups}
            new_by_key = {g["key"]: g for g in new_groups}

            matched_old, matched_new = set(), set()
            for old_key in old_by_key:
                if old_key in new_by_key:
                    matched_old.add(old_key)
                    matched_new.add(old_key)
            for old_key, old_group in old_by_key.items():
                for new_key, new_group in new_by_key.items():
                    if len(old_group["alternatives"]) == len(new_group["alternatives"]) == 1:
                        ga, ha = old_group["alternatives"][0], new_group["alternatives"][0]
                        if ga["name"] == ha["name"]:
                            relation_changes.append({
                                "type": "changed", "field": field,
                                "package": name, "arch": arch,
                                "old": alt_text(ga), "new": alt_text(ha),
                                "outside": False,
                            })
                            matched_old.add(old_key); matched_new.add(new_key)
                            if field in ("Pre-Depends", "Depends"):
                                implied = group_implies(old_group, new_group)
                                own = alt_version_owned(ha, new_packages)
                                outside = not implied and not own and ha["name"] not in new_names and ha["name"] not in old_names
                                mismatch = not implied and ha["name"] in new_names and ha["operator"] and not own
                                if outside or mismatch:
                                    relation_changes[-1]["outside"] = True
                                    if mismatch:
                                        relation_changes[-1]["new_package_version_mismatch"] = True
                                    outside_requirements.append(relation_changes[-1])
                            break

            for old_key, old_group in old_by_key.items():
                if old_key not in matched_old:
                    relation_changes.append({
                        "type": "removed", "field": field, "package": name,
                        "arch": arch, "relation": old_group["text"]})
            for new_key, new_group in new_by_key.items():
                if new_key not in matched_new:
                    already = set()
                    for alt in new_group["alternatives"]:
                        for package in old_packages:
                            for old_field in ("Pre-Depends", "Depends"):
                                if any(a["name"] == alt["name"]
                                       for g in package["relations"][old_field]
                                       for a in g["alternatives"]):
                                    already.add("%s:%s" % (package["name"], package["arch"]))

                    event = {"type": "added", "field": field,
                             "package": name, "arch": arch,
                             "relation": new_group["text"],
                             "outside": False,
                             "already_required": bool(already),
                             "already_required_by": sorted(already)}
                    relation_changes.append(event)

                    if field in ("Pre-Depends", "Depends"):
                        old_implication_groups = []
                        if old_package:
                            old_implication_groups += old_package["relations"]["Pre-Depends"]
                            old_implication_groups += old_package["relations"]["Depends"]
                        implied = any(group_implies(g, new_group)
                                      for g in old_implication_groups)
                        own = any(meets_alternative(a, new_packages, new_names, old_names)
                                  and alt_version_owned(a, new_packages)
                                  for a in new_group["alternatives"])
                        outside = not implied and not own and not any(
                            alt["name"] in new_names or alt["name"] in old_names
                            for alt in new_group["alternatives"])
                        mismatch = not implied and any(
                            alt["name"] in new_names and alt["operator"] and
                            not alt_version_owned(alt, new_packages)
                            for alt in new_group["alternatives"])
                        if outside or mismatch:
                            event["outside"] = True
                            if mismatch:
                                event["new_package_version_mismatch"] = True
                            outside_requirements.append(event)

    return {"errors": [], "package_changes": package_changes,
            "relation_changes": relation_changes,
            "outside_requirements": outside_requirements}


def alt_version_owned(alt, new_packages):
    direct = [p for p in new_packages if p["name"] == alt["name"]]
    if direct:
        if not alt["operator"]:
            return True
        return any(version_satisfies(alt, p["version"]) for p in direct)
    for package in new_packages:
        for group in package["provides"]:
            for provided in group["alternatives"]:
                if provided["name"] != alt["name"]:
                    continue
                if not alt["operator"]:
                    return True
                if provided["operator"] and version_satisfies(alt, provided["version"]):
                    return True
    return False


def plain_output(old, new, result):
    print("Comparing %s -> %s" % (old, new))
    for change in result["package_changes"]:
        print("%s package: %s:%s" % (
            "Added" if change["type"] == "added" else "Removed",
            change["name"], change["arch"]))
    for event in result["relation_changes"]:
        if event["type"] == "changed":
            line = "Changed %s: %s -> %s" % (
                event["field"], event["old"], event["new"])
        else:
            line = "%s %s: %s" % (
                "Added" if event["type"] == "added" else "Removed",
                event["field"], event["relation"])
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
            print("  %s: %s" % (event["field"], event.get("relation", event.get("new", ""))))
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
