#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
"""Apply WineExplorer Setup's staged keyboard KLID and locale LCID as root.

Reads the single-source-of-truth tables directly from wexregional.h so C code
and root publishing never diverge. Accepts only strict 8-hex-digit identifiers
that match entries in those tables; never executes shell commands or trusts
arbitrary strings from unprivileged staging files.

Modes:
  wex-apply-regional [--keyboard-file PATH] [--locale-file PATH]
                     [--klid HEX] [--lcid HEX]
                     [--table PATH] [--keyboard-out PATH] [--locale-out PATH]
                     [--no-tools]
  wex-apply-regional --apply-x11 [--keyboard-out PATH]
  wex-apply-regional --check-evdev [EVDEV_LST_PATH] [--table PATH]
  wex-apply-regional --check-supported [SUPPORTED_PATH] [--table PATH]
  wex-apply-regional --dump-json [--table PATH]
"""

import argparse
import json
import os
import re
import shutil
import stat
import subprocess
import sys
import tempfile
from pathlib import Path

TOGGLE_OPTION = "grp:alt_shift_toggle"
DEFAULT_EVDEV_LST = Path("/usr/share/X11/xkb/rules/evdev.lst")
DEFAULT_SUPPORTED = Path("/usr/share/i18n/SUPPORTED")
DEFAULT_KEYBOARD_OUT = Path("/etc/default/keyboard")
DEFAULT_LOCALE_OUT = Path("/etc/default/locale")

LC_FORMAT_VARS = (
    "LC_NUMERIC",
    "LC_TIME",
    "LC_MONETARY",
    "LC_PAPER",
    "LC_NAME",
    "LC_ADDRESS",
    "LC_TELEPHONE",
    "LC_MEASUREMENT",
    "LC_IDENTIFICATION",
    "LC_COLLATE",
)

HEX8_RE = re.compile(r"^[0-9a-f]{8}$")
SAFE_XKB_RE = re.compile(r"^[A-Za-z0-9_][A-Za-z0-9_,:-]*$")
KB_ROW_RE = re.compile(
    r'^\s*\{\s*"([0-9a-fA-F]{8})"\s*,\s*L"([^"]*)"\s*,\s*"([^"]*)"\s*,'
    r'\s*"([^"]*)"\s*,\s*"([^"]*)"\s*,\s*(TRUE|FALSE)\s*\}\s*,?\s*$'
)
LOC_ROW_RE = re.compile(
    r'^\s*\{\s*(0x[0-9a-fA-F]+)\s*,\s*"([0-9a-fA-F]{8})"\s*,\s*L"([^"]*)"\s*,'
    r'\s*"([^"]*)"\s*,\s*"([0-9a-fA-F]{8})"\s*,\s*(\d+)\s*\}\s*,?\s*$'
)


def default_table_path() -> Path:
    repo_header = Path(__file__).resolve().parent.parent / "src" / "include" / "wexregional.h"
    if repo_header.is_file():
        return repo_header
    return Path("/usr/local/share/wineexplorer/wexregional.h")


def load_tables(table_path: Path):
    text = table_path.read_text(encoding="utf-8")
    keyboards = {}
    locales = {}
    section = None

    for line in text.splitlines():
        if "g_wex_keyboards[]" in line:
            section = "kb"
            continue
        if "g_wex_locales[]" in line:
            section = "loc"
            continue
        if section and line.strip().startswith("};"):
            section = None
            continue

        if section == "kb":
            m = KB_ROW_RE.match(line)
            if not m:
                continue
            klid, name, model, layout, variant, non_latin = m.groups()
            klid = klid.lower()
            if klid in keyboards:
                raise ValueError(f"Duplicate keyboard KLID in {table_path}: {klid}")
            keyboards[klid] = {
                "klid": klid,
                "name": name,
                "xkb_model": model,
                "xkb_layout": layout,
                "xkb_variant": variant,
                "non_latin": (non_latin == "TRUE"),
            }
        elif section == "loc":
            m = LOC_ROW_RE.match(line)
            if not m:
                continue
            lcid_str, lcid_hex, name, posix_locale, default_klid, geo_id = m.groups()
            lcid_hex = lcid_hex.lower()
            if lcid_hex in locales:
                raise ValueError(f"Duplicate locale LCID in {table_path}: {lcid_hex}")
            locales[lcid_hex] = {
                "lcid": int(lcid_str, 16),
                "lcid_hex": lcid_hex,
                "name": name,
                "posix_locale": posix_locale,
                "default_klid": default_klid.lower(),
                "geo_id": int(geo_id, 10),
            }

    if not keyboards:
        raise ValueError(f"No keyboard entries parsed from {table_path}")
    if not locales:
        raise ValueError(f"No locale entries parsed from {table_path}")
    return keyboards, locales


def effective_xkb(entry: dict) -> dict:
    model = entry["xkb_model"] or "pc105"
    if entry["non_latin"]:
        layout = f"us,{entry['xkb_layout']}"
        variant = f",{entry['xkb_variant']}" if entry["xkb_variant"] else ""
        options = TOGGLE_OPTION
    else:
        layout = entry["xkb_layout"]
        variant = entry["xkb_variant"]
        options = ""
    return {
        "model": model,
        "layout": layout,
        "variant": variant,
        "options": options,
    }


def read_id_file(path: Path) -> str:
    """Safely read a small regular single-link file containing a single hex ID."""
    flags = os.O_RDONLY
    if hasattr(os, "O_NOFOLLOW"):
        flags |= os.O_NOFOLLOW
    fd = os.open(str(path), flags)
    try:
        st = os.fstat(fd)
        if not stat.S_ISREG(st.st_mode):
            raise ValueError(f"{path} is not a regular file")
        if st.st_nlink != 1:
            raise ValueError(f"{path} has multiple hard links")
        if st.st_size > 256:
            raise ValueError(f"{path} is unexpectedly large ({st.st_size} bytes)")
        raw = os.read(fd, 256)
    finally:
        os.close(fd)
    return raw.decode("ascii", errors="strict").strip().lower()


def resolve_write_target(path: Path, allowed_symlink_root: Path = Path("/etc")) -> Path:
    """Resolve symlinks only when target stays inside allowed_symlink_root and is root-owned."""
    if not path.is_symlink():
        return path
    resolved = Path(os.path.realpath(str(path)))
    root_resolved = Path(os.path.realpath(str(allowed_symlink_root)))
    try:
        resolved.relative_to(root_resolved)
    except ValueError as exc:
        raise ValueError(f"Refusing to write through symlink {path} -> {resolved} (outside {root_resolved})") from exc
    if resolved.exists():
        st = os.lstat(str(resolved))
        if stat.S_ISDIR(st.st_mode):
            raise ValueError(f"Refusing to write to directory {resolved}")
        if hasattr(os, "geteuid") and os.geteuid() == 0 and st.st_uid != 0:
            raise ValueError(f"Refusing to write through symlink {path} -> {resolved} (not owned by root)")
    return resolved


def atomic_write(path: Path, content: str, mode: int = 0o644,
                 allowed_symlink_root: Path = Path("/etc")) -> None:
    target = resolve_write_target(path, allowed_symlink_root=allowed_symlink_root)
    target.parent.mkdir(parents=True, exist_ok=True)
    fd, tmp_name = tempfile.mkstemp(prefix=f".{target.name}.", dir=str(target.parent))
    try:
        with os.fdopen(fd, "w", encoding="utf-8", newline="\n") as f:
            f.write(content)
            f.flush()
            os.fsync(f.fileno())
        os.chmod(tmp_name, mode)
        os.replace(tmp_name, str(target))
    except BaseException:
        try:
            os.unlink(tmp_name)
        except OSError:
            pass
        raise


def format_keyboard_file(xkb: dict) -> str:
    return (
        "# KEYBOARD CONFIGURATION FILE\n"
        "# Written by WineExplorer Setup (wex-apply-regional)\n"
        f'XKBMODEL="{xkb["model"]}"\n'
        f'XKBLAYOUT="{xkb["layout"]}"\n'
        f'XKBVARIANT="{xkb["variant"]}"\n'
        f'XKBOPTIONS="{xkb["options"]}"\n'
        'BACKSPACE="guess"\n'
    )


def locale_spellings(name: str) -> set:
    """Return forms `locale -a` may print for a glibc locale name."""
    out = {name}
    if "@" in name:
        base, mod_part = name.split("@", 1)
        modifier = "@" + mod_part
    else:
        base, modifier = name, ""
    if "." in base:
        lang_terr, codeset = base.split(".", 1)
        norm_cs = re.sub(r"[^A-Za-z0-9]", "", codeset).lower()
        out.add(f"{lang_terr}.{norm_cs}{modifier}")
    else:
        # glibc SUPPORTED entries without ".UTF-8" (e.g. sr_RS, sr_RS@latin, fa_IR, hi_IN)
        # appear in `locale -a` as "<name>.utf8" (or "<lang>.utf8@<mod>").
        out.add(f"{base}.utf8{modifier}")
    return out


def locale_is_available(name: str, available: set = None) -> bool:
    if available is None:
        res = subprocess.run(["locale", "-a"], capture_output=True, text=True, check=False)
        if res.returncode != 0:
            return False
        available = {line.strip() for line in res.stdout.splitlines() if line.strip()}
    return bool(locale_spellings(name) & available)


def parse_supported(path: Path) -> set:
    supported = set()
    for raw in path.read_text(encoding="utf-8", errors="replace").splitlines():
        line = raw.strip()
        if not line or line.startswith("#"):
            continue
        parts = line.split()
        if len(parts) >= 2 and parts[1].upper() == "UTF-8":
            supported.add(parts[0])
    return supported


def check_supported(table_path: Path, supported_path: Path) -> int:
    _, locales = load_tables(table_path)
    supported = parse_supported(supported_path)
    errors = []

    for lcid_hex, entry in locales.items():
        posix_locale = entry["posix_locale"]
        if posix_locale not in supported:
            errors.append(f"{lcid_hex} ({entry['name']}): '{posix_locale}' not in {supported_path} (UTF-8)")

    if errors:
        for err in errors:
            print(f"ERROR: {err}", file=sys.stderr)
        return 1
    print(f"OK: verified {len(locales)} locales against {supported_path}")
    return 0


def format_locale_file(posix_locale: str) -> str:
    # Keep LANG and LC_MESSAGES in English so display language and Debian
    # program messages stay English; set formatting categories to the user's
    # chosen regional format locale.
    lines = [
        "# File generated by WineExplorer Setup (wex-apply-regional)",
        'LANG="en_US.UTF-8"',
        'LC_MESSAGES="en_US.UTF-8"',
    ]
    if posix_locale and posix_locale != "en_US.UTF-8":
        for var in LC_FORMAT_VARS:
            lines.append(f'{var}="{posix_locale}"')
    return "\n".join(lines) + "\n"


def parse_evdev_lst(path: Path):
    models = set()
    layouts = set()
    variants = set()
    section = None

    for raw in path.read_text(encoding="utf-8", errors="replace").splitlines():
        line = raw.rstrip("\r\n")
        if not line.strip():
            continue
        if line.startswith("! "):
            section = line[2:].strip()
            continue
        parts = line.strip().split(None, 2)
        if not parts:
            continue
        if section == "model":
            models.add(parts[0])
        elif section == "layout":
            layouts.add(parts[0])
        elif section == "variant" and len(parts) >= 2:
            var_name = parts[0]
            layout_name = parts[1].rstrip(":")
            variants.add((layout_name, var_name))
    return models, layouts, variants


def check_evdev(table_path: Path, evdev_path: Path) -> int:
    keyboards, _ = load_tables(table_path)
    models, layouts, variants = parse_evdev_lst(evdev_path)
    errors = []

    for klid, entry in keyboards.items():
        model = entry["xkb_model"]
        layout = entry["xkb_layout"]
        variant = entry["xkb_variant"]
        if model not in models:
            errors.append(f"{klid} ({entry['name']}): unknown XKB model '{model}'")
        if layout not in layouts:
            errors.append(f"{klid} ({entry['name']}): unknown XKB layout '{layout}'")
        if variant and (layout, variant) not in variants:
            errors.append(f"{klid} ({entry['name']}): unknown XKB variant '{layout}({variant})'")

    if errors:
        for err in errors:
            print(f"ERROR: {err}", file=sys.stderr)
        return 1
    print(f"OK: verified {len(keyboards)} keyboard layouts against {evdev_path}")
    return 0


def parse_keyboard_defaults(path: Path) -> dict:
    values = {
        "XKBMODEL": "pc105",
        "XKBLAYOUT": "us",
        "XKBVARIANT": "",
        "XKBOPTIONS": "",
    }
    if not path.is_file():
        return values
    for raw in path.read_text(encoding="utf-8", errors="replace").splitlines():
        line = raw.strip()
        if not line or line.startswith("#") or "=" not in line:
            continue
        key, val = line.split("=", 1)
        key = key.strip()
        val = val.strip().strip('"').strip("'")
        if key in values:
            values[key] = val
    return values


def apply_x11_from_file(keyboard_path: Path) -> int:
    vals = parse_keyboard_defaults(keyboard_path)
    model = vals["XKBMODEL"] or "pc105"
    layout = vals["XKBLAYOUT"] or "us"
    variant = vals["XKBVARIANT"]
    options = vals["XKBOPTIONS"]

    if not SAFE_XKB_RE.match(model) or not SAFE_XKB_RE.match(layout):
        print("wex-apply-regional: invalid XKB model/layout in keyboard file", file=sys.stderr)
        return 1
    if variant and (variant.startswith("-") or not re.match(r"^[A-Za-z0-9_,:-]+$", variant)):
        print("wex-apply-regional: invalid XKB variant in keyboard file", file=sys.stderr)
        return 1
    if options and not SAFE_XKB_RE.match(options):
        print("wex-apply-regional: invalid XKB options in keyboard file", file=sys.stderr)
        return 1

    setxkbmap = shutil.which("setxkbmap")
    if not setxkbmap:
        print("wex-apply-regional: setxkbmap not found", file=sys.stderr)
        return 1

    cmd = [
        setxkbmap,
        "-model", model,
        "-layout", layout,
        "-variant", variant,
        "-option", "",
    ]
    if options:
        cmd.extend(["-option", options])
    res = subprocess.run(cmd, check=False)
    return res.returncode


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description="Apply WineExplorer regional settings from wexregional.h")
    parser.add_argument("--table", type=Path, default=None, help="Path to wexregional.h")
    parser.add_argument("--keyboard-file", type=Path, default=None)
    parser.add_argument("--locale-file", type=Path, default=None)
    parser.add_argument("--klid", default=None)
    parser.add_argument("--lcid", default=None)
    parser.add_argument("--keyboard-out", type=Path, default=DEFAULT_KEYBOARD_OUT)
    parser.add_argument("--locale-out", type=Path, default=DEFAULT_LOCALE_OUT)
    parser.add_argument("--no-tools", action="store_true", help="Do not run setupcon or wex-locale-gen")
    parser.add_argument("--apply-x11", action="store_true", help="Apply keyboard-out to DISPLAY via setxkbmap")
    parser.add_argument("--check-evdev", nargs="?", const=str(DEFAULT_EVDEV_LST), default=None,
                        help="Validate all table entries against evdev.lst")
    parser.add_argument("--check-supported", nargs="?", const=str(DEFAULT_SUPPORTED), default=None,
                        help="Validate all locale entries against /usr/share/i18n/SUPPORTED")
    parser.add_argument("--dump-json", action="store_true", help="Print parsed tables as JSON")
    args = parser.parse_args(argv)

    table_path = args.table or default_table_path()

    if args.dump_json:
        keyboards, locales = load_tables(table_path)
        print(json.dumps({"keyboards": keyboards, "locales": locales}, indent=2, sort_keys=True))
        return 0

    if args.check_evdev is not None:
        return check_evdev(table_path, Path(args.check_evdev))

    if args.check_supported is not None:
        return check_supported(table_path, Path(args.check_supported))

    if args.apply_x11:
        return apply_x11_from_file(args.keyboard_out)

    keyboards, locales = load_tables(table_path)
    rc = 0

    klid = None
    if args.klid is not None:
        klid = args.klid.strip().lower()
    elif args.keyboard_file is not None and os.path.lexists(args.keyboard_file):
        try:
            klid = read_id_file(args.keyboard_file)
        except (OSError, ValueError) as exc:
            print(f"wex-apply-regional: invalid keyboard file: {exc}", file=sys.stderr)
            return 1

    if klid is not None:
        if not HEX8_RE.match(klid) or klid not in keyboards:
            print(f"wex-apply-regional: unknown keyboard KLID '{klid}'", file=sys.stderr)
            rc = 1
        else:
            xkb = effective_xkb(keyboards[klid])
            try:
                atomic_write(args.keyboard_out, format_keyboard_file(xkb))
            except (OSError, ValueError) as exc:
                print(f"wex-apply-regional: cannot write {args.keyboard_out}: {exc}", file=sys.stderr)
                rc = 1
            else:
                if not args.no_tools:
                    setupcon = shutil.which("setupcon")
                    if setupcon:
                        subprocess.run([setupcon, "--save-only"], check=False)
                    else:
                        print("wex-apply-regional: setupcon not found (install console-setup); "
                              "text console keymap not updated", file=sys.stderr)

    lcid = None
    if args.lcid is not None:
        lcid = args.lcid.strip().lower()
    elif args.locale_file is not None and os.path.lexists(args.locale_file):
        try:
            lcid = read_id_file(args.locale_file)
        except (OSError, ValueError) as exc:
            print(f"wex-apply-regional: invalid locale file: {exc}", file=sys.stderr)
            return 1

    if lcid is not None:
        if not HEX8_RE.match(lcid) or lcid not in locales:
            print(f"wex-apply-regional: unknown locale LCID '{lcid}'", file=sys.stderr)
            rc = 1
        else:
            posix_locale = locales[lcid]["posix_locale"]
            write_locale = posix_locale
            if not args.no_tools:
                gen = Path("/usr/local/sbin/wex-locale-gen")
                if gen.is_file() and os.access(str(gen), os.X_OK):
                    subprocess.run([str(gen), "en_US.UTF-8"], check=False)
                    if posix_locale != "en_US.UTF-8":
                        subprocess.run([str(gen), posix_locale], check=False)
                if posix_locale != "en_US.UTF-8" and not locale_is_available(posix_locale):
                    print(f"wex-apply-regional: locale '{posix_locale}' is not available in locale -a; "
                          "keeping en_US.UTF-8", file=sys.stderr)
                    write_locale = "en_US.UTF-8"
            try:
                atomic_write(args.locale_out, format_locale_file(write_locale))
            except (OSError, ValueError) as exc:
                print(f"wex-apply-regional: cannot write {args.locale_out}: {exc}", file=sys.stderr)
                rc = 1

    return rc


if __name__ == "__main__":
    sys.exit(main())
