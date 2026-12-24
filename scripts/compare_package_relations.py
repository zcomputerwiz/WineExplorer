#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
"""Compare Debian package relationships between two package directories."""

import argparse
import json
import os
from pathlib import Path
import subprocess
import sys


RELATION_FIELDS = ("Pre-Depends", "Depends", "Recommends")


class PackageError(Exception):
    pass


def split_relation_list(text, separator):
    parts = []
    start = 0
    parens = brackets = angles = 0
    for index, char in enumerate(text):
        if char == "(":
            parens += 1
        elif char == ")" and parens:
            parens -= 1
        elif char == "[":
            brackets += 1
        elif char == "]" and brackets:
            brackets -= 1
        elif char == "<":
            angles += 1
        elif char == ">" and angles:
            angles -= 1
        elif char == separator and parens == 0 and brackets == 0 and angles == 0:
            parts.append(text[start:index].strip())
            start = index + 1
    parts.append(text[start:].strip())
    return [part for part in parts if part]


def parse_relation_alternative(text):
    text = " ".join(text.split())
    restrictions = []
    profiles = []

    remainder = text
    while True:
        remainder = remainder.strip()
        if remainder.startswith("["):
            end = remainder.find("]")
            if end < 0:
                break
            restrictions.extend(remainder[1:end].split())
            remainder = remainder[end + 1:].strip()
            continue
        if remainder.startswith("<"):
            end = remainder.find(">")
            if end < 0:
                break
            profiles.extend(remainder[1:end].split())
            remainder = remainder[end + 1:].strip()
            continue
        break

    # Restrictions and profiles are normally trailing.
    while True:
        if remainder.endswith("]"):
            start = remainder.rfind("[")
            if start < 0:
                break
            restrictions.extend(remainder[start + 1:-1].split())
            remainder = remainder[:start].strip()
            continue
        if remainder.endswith(">"):
            start = remainder.rfind("<")
            if start < 0:
                break
            profiles.extend(remainder[start + 1:-1].split())
            remainder = remainder[:start].strip()
            continue
        break

    import re
    match = re.match(r"^([a-zA-Z0-9][a-zA-Z0-9+.-]*)(?:\:([a-zA-Z0-9][a-zA-Z0-9-]*))?"
                    r"(?:\s*\(\s*(<<|<=|=|>=|>>|<|>|==)\s*([^)]+?)\s*\))?$", remainder)
    if not match:
        raise PackageError("cannot parse relation: %s" % text)

    name, qualifier, operator, version = match.groups()
    if operator in ("==",):
        operator = "="
    elif operator == "<":
        operator = "<<"
    elif operator == ">":
        operator = ">>"
    restrictions = sorted(set(restrictions))
    profiles = sorted(set(profiles))
    key = (name, qualifier or "", operator or "", version.strip() if version else "",
           tuple(restrictions), tuple(profiles))
    return {
        "name": name,
        "qualifier": qualifier or "",
        "operator": operator or "",
        "version": version.strip() if version else "",
        "restrictions": restrictions,
        "profiles": profiles,
        "_key": key,
    }


def relation_alternative_text(alternative):
    text = alternative["name"]
    if alternative["qualifier"]:
        text += ":" + alternative["qualifier"]
    if alternative["operator"] and alternative["version"]:
        text += " (%s %s)" % (alternative["operator"], alternative["version"])
    if alternative["restrictions"]:
        text += " [" + " ".join(alternative["restrictions"]) + "]"
    if alternative["profiles"]:
        text += " <" + " ".join(alternative["profiles"]) + ">"
    return text


def parse_relation_field(text):
    if not text:
        return []
    groups = []
    for group_text in split_relation_list(text, ","):
        alternatives = []
        for alternative_text in split_relation_list(group_text, "|"):
            alternatives.append(parse_relation_alternative(alternative_text))
        alternatives.sort(key=lambda item: relation_alternative_text(item))
        groups.append({
            "alternatives": alternatives,
            "_key": tuple(sorted(tuple(item["_key"]) for item in alternatives)),
            "_text": " | ".join(relation_alternative_text(item) for item in alternatives),
        })
    groups.sort(key=lambda item: item["_text"])
    return groups


def parse_control(control_text):
    fields = {}
    current = None
    for line in control_text.splitlines():
        if line.startswith((" ", "\t")) and current:
            fields[current] += "\n" + line.strip()
        elif ":" in line:
            current, value = line.split(":", 1)
            fields[current] = value.strip()
    return fields


def read_control(path):
    result = subprocess.run(
        ["dpkg-deb", "-f", str(path)],
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
        check=False,
    )
    if result.returncode != 0:
        raise PackageError("unreadable package %s: %s" % (path, result.stderr.strip()))
    fields = parse_control(result.stdout)
    missing = [name for name in ("Package", "Version", "Architecture") if not fields.get(name)]
    if missing:
        raise PackageError("unreadable package %s: missing %s" % (
            path, ", ".join(missing)))
    package = {
        "name": fields["Package"].strip(),
        "version": fields["Version"].strip(),
        "arch": fields["Architecture"].strip(),
        "path": str(path),
        "relations": {},
    }
    for field in RELATION_FIELDS:
        package["relations"][field] = parse_relation_field(fields.get(field, ""))
    return package


def scan_side(folder):
    side = Path(folder)
    if not side.is_dir():
        raise PackageError("side is not a readable directory: %s" % side)
    debs = sorted((path for path in side.rglob("*.deb") if path.is_file()),
                  key=lambda path: str(path).lower())
    if not debs:
        raise PackageError("side without packages: %s" % side)

    packages = []
    for path in debs:
        try:
            packages.append(read_control(path))
        except PackageError as error:
            raise PackageError(str(error)) from error
    return packages


def package_map(packages):
    result = {}
    for package in packages:
        key = (package["name"], package["arch"])
        result.setdefault(key, []).append(package)
    return result


def dpkg_version_compare(left, op, right):
    try:
        result = subprocess.run(
            ["dpkg", "--compare-versions", left, op, right],
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
            check=False,
        )
        return result.returncode == 0
    except OSError:
        return False


def is_tightened(old, new):
    if not old:
        return bool(new["operator"] or new["version"])
    if not new["operator"] or not new["version"]:
        return False
    if old["operator"] not in ("=", "<<", "<=", "<", ">>", ">=", ">"):
        return False

    new_op = new["operator"]
    new_version = new["version"]
    old_op = old["operator"]
    old_version = old["version"]

    if new_op in (">=", ">", ">>"):
        if not old_version:
            return True
        if old_op in ("<=", "<<"):
            return True
        if dpkg_version_compare(new_version, "gt", old_version):
            return True
        if dpkg_version_compare(new_version, "eq", old_version):
            return new_op in (">", ">>") and old_op in ("=", ">=", "")
    if new_op in ("=",) and not dpkg_version_compare(new_version, "eq", old_version):
        return True
    if new_op in ("<<", "<="):
        if not old_version:
            return True
        if dpkg_version_compare(new_version, "lt", old_version):
            return True
    return False


def find_alternative(groups, name, qualifier):
    for group in groups:
        for alternative in group["alternatives"]:
            if alternative["name"] == name and (not qualifier or alternative["qualifier"] == qualifier):
                return alternative
    return None


def relation_names(package):
    names = set()
    for field in RELATION_FIELDS:
        for group in package["relations"][field]:
            for alternative in group["alternatives"]:
                names.add(alternative["name"])
    return names


def compare_sides(old_packages, new_packages):
    errors = []
    old_map = package_map(old_packages)
    new_map = package_map(new_packages)

    duplicate_errors = []
    for side_name, mapping in (("old", old_map), ("new", new_map)):
        for key, packages in mapping.items():
            versions = sorted(set(package["version"] for package in packages))
            if len(versions) > 1:
                files = ", ".join(sorted(package["path"] for package in packages))
                duplicate_errors.append(
                    "%s side has two versions of %s %s: %s" % (
                        side_name, key[0], key[1], files))
    if duplicate_errors:
        return {
            "errors": duplicate_errors,
            "package_changes": [],
            "relation_changes": [],
            "outside_requirements": [],
        }

    package_changes = []
    all_keys = sorted(set(old_map) | set(new_map))
    for name, arch in all_keys:
        old_present = (name, arch) in old_map
        new_present = (name, arch) in new_map
        if old_present and not new_present:
            package_changes.append({
                "type": "removed",
                "name": name,
                "arch": arch,
                "files": [item["path"] for item in old_map[(name, arch)]],
            })
        elif new_present and not old_present:
            package_changes.append({
                "type": "added",
                "name": name,
                "arch": arch,
                "files": [item["path"] for item in new_map[(name, arch)]],
            })

    old_names = set(name for name, arch in old_map)
    new_names = set(name for name, arch in new_map)
    available_names = old_names | new_names

    old_relation_names = {}
    for key, packages in old_map.items():
        for package in packages:
            for name in relation_names(package):
                old_relation_names.setdefault(name, set()).add(
                    "%s:%s" % (key[0], key[1]))

    relation_changes = []
    outside_requirements = []

    for key, new_packages_for_key in new_map.items():
        old_packages_for_key = old_map.get(key, [])
        for new_package in new_packages_for_key:
            old_package = old_packages_for_key[0] if old_packages_for_key else None
            for field in RELATION_FIELDS:
                old_groups = old_package["relations"][field] if old_package else []
                new_groups = new_package["relations"][field]
                old_by_key = {group["_key"]: group for group in old_groups}
                new_by_key = {group["_key"]: group for group in new_groups}

                changed_pairs = []
                for new_key, new_group in new_by_key.items():
                    if new_key in old_by_key:
                        continue
                    for old_key, old_group in old_by_key.items():
                        if old_key in new_by_key:
                            continue
                        if len(old_group["alternatives"]) == 1 and len(new_group["alternatives"]) == 1:
                            old_alt = old_group["alternatives"][0]
                            new_alt = new_group["alternatives"][0]
                            if (old_alt["name"] == new_alt["name"] and
                                    old_alt["qualifier"] == new_alt["qualifier"]):
                                changed_pairs.append((old_key, new_key, old_alt, new_alt))
                                break
                changed_old_keys = {item[0] for item in changed_pairs}
                changed_new_keys = {item[1] for item in changed_pairs}

                for old_key, new_key, old_alt, new_alt in changed_pairs:
                    old_text = relation_alternative_text(old_alt)
                    new_text = relation_alternative_text(new_alt)
                    outside = new_alt["name"] not in available_names
                    tightened = outside and is_tightened(old_alt, new_alt)
                    already = sorted(
                        source for source in old_relation_names.get(new_alt["name"], set())
                        if source != "%s:%s" % (new_package["name"], new_package["arch"])
                    )
                    event = {
                        "type": "changed",
                        "field": field,
                        "package": new_package["name"],
                        "arch": new_package["arch"],
                        "old": old_text,
                        "new": new_text,
                        "outside": outside,
                        "already_required": bool(already),
                        "already_required_by": already,
                        "tightened": tightened,
                    }
                    relation_changes.append(event)
                    if field in ("Pre-Depends", "Depends") and tightened:
                        outside_requirements.append(event)

                for old_key, old_group in old_by_key.items():
                    if old_key not in new_by_key and old_key not in changed_old_keys:
                        relation_changes.append({
                            "type": "removed",
                            "field": field,
                            "package": new_package["name"],
                            "arch": new_package["arch"],
                            "relation": old_group["_text"],
                        })

                for new_key, new_group in new_by_key.items():
                    if new_key not in old_by_key and new_key not in changed_new_keys:
                        alternatives = new_group["alternatives"]
                        outside = not any(
                            alternative["name"] in available_names
                            for alternative in alternatives
                        )
                        already = set()
                        for alternative in alternatives:
                            already.update(
                                source for source in old_relation_names.get(alternative["name"], set())
                                if source != "%s:%s" % (new_package["name"], new_package["arch"])
                            )
                        event = {
                            "type": "added",
                            "field": field,
                            "package": new_package["name"],
                            "arch": new_package["arch"],
                            "relation": new_group["_text"],
                            "outside": outside,
                            "already_required": bool(already),
                            "already_required_by": sorted(already),
                        }
                        relation_changes.append(event)
                        if field in ("Pre-Depends", "Depends") and outside:
                            outside_requirements.append(event)

    # Removed packages may lose relations, but no new requirement comes from them.
    return {
        "errors": [],
        "package_changes": package_changes,
        "relation_changes": relation_changes,
        "outside_requirements": outside_requirements,
    }


def plain_output(old_folder, new_folder, result):
    print("Comparing %s -> %s" % (old_folder, new_folder))
    for package in result["package_changes"]:
        print("%s package: %s:%s" % (
            "Added" if package["type"] == "added" else "Removed",
            package["name"], package["arch"]))
    for event in result["relation_changes"]:
        if event["type"] == "added":
            line = "Added %s: %s" % (event["field"], event["relation"])
        elif event["type"] == "removed":
            line = "Removed %s: %s" % (event["field"], event["relation"])
        else:
            line = "Changed %s: %s -> %s" % (
                event["field"], event["old"], event["new"])
        line += " (package %s:%s)" % (event["package"], event["arch"])
        if event.get("outside"):
            line += " [outside package]"
        if event.get("already_required"):
            line += " [already required by " + ", ".join(event["already_required_by"]) + "]"
        print(line)
    if result["outside_requirements"]:
        print("New external requirements:")
        for event in result["outside_requirements"]:
            relation = event.get("relation") or "%s -> %s" % (event["old"], event["new"])
            print("  %s: %s" % (event["field"], relation))
    for error in result["errors"]:
        print("ERROR: " + error)


def build_parser():
    parser = argparse.ArgumentParser(
        description="Compare package relationships in two Debian package folders.")
    parser.add_argument("old", help="folder containing the old .deb packages")
    parser.add_argument("new", help="folder containing the new .deb packages")
    parser.add_argument("--json", action="store_true", help="write JSON output")
    return parser


def main(argv=None):
    parser = build_parser()
    args = parser.parse_args(argv)
    try:
        old_packages = scan_side(args.old)
        new_packages = scan_side(args.new)
        result = compare_sides(old_packages, new_packages)
        exit_code = 2 if result["errors"] else (
            1 if result["outside_requirements"] else 0)
    except (PackageError, OSError) as error:
        result = {
            "errors": [str(error)],
            "package_changes": [],
            "relation_changes": [],
            "outside_requirements": [],
        }
        exit_code = 2

    if args.json:
        output = {
            "old": args.old,
            "new": args.new,
            "exit_code": exit_code,
            "package_changes": result["package_changes"],
            "relation_changes": result["relation_changes"],
            "outside_requirements": result["outside_requirements"],
            "errors": result["errors"],
        }
        print(json.dumps(output, indent=2, sort_keys=True))
    else:
        plain_output(args.old, args.new, result)
    return exit_code


if __name__ == "__main__":
    sys.exit(main())
