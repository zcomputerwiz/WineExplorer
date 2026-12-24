#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
"""Signed Debian package repository tool for WineExplorer.

Uses direct index generation (Packages, Packages.xz, by-hash/SHA256, InRelease)
and gpg instead of reprepro, because Debian trixie's reprepro 5.4.6 does not
natively emit Acquire-By-Hash directories, always writes MD5Sum/SHA1 alongside
SHA256, and has no built-in approval-checked resign for Phased-Update-Percentage.

Signing runs gpg with --local-user and the caller's GNUPGHOME; this tool never
generates, prompts for, or prints any key or passphrase.
"""

from __future__ import annotations

import argparse
import datetime as dt
import email.utils
import gzip
import hashlib
import io
import json
import lzma
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tarfile
import tempfile
from typing import Callable


ORIGIN = "WineExplorer"
LABEL = "WineExplorer"
COMPONENT = "main"
ARCH = "amd64"
SUITES = ("testing", "stable")
VALID_DAYS = 14
DEFAULT_STEPS = (
    {"day": 0, "percentage": 5},
    {"day": 1, "percentage": 25},
    {"day": 3, "percentage": 100},
)

OUR_EXACT_NAMES = frozenset({
    "wineexplorer",
    "wineexplorer-session",
    "wexcomp",
    "wineexplorer-archive-keyring",
    "vintner-core",
    "vintner-platform",
})
OUR_PREFIXES = ("wineexplorer-", "vintner-")

# Checked installer/package-wine.sh (2026-12-23): its only relation field is
# wineexplorer-session's `Replaces: wineexplorer (<< 11.19-wineexplorer2)`, and
# `wineexplorer` is ours. No foreign names are currently allowlisted.
ALLOWED_FOREIGN_RELATIONS: dict[str, frozenset[str]] = {}

RELATION_FIELDS = ("Provides", "Conflicts", "Breaks", "Replaces")
MAINTAINER_SCRIPTS = ("preinst", "postinst", "prerm", "postrm")

FPR_RE = re.compile(r"^[0-9A-F]{40}$")
SAFE_PKG_RE = re.compile(r"^[a-z0-9][a-z0-9+.-]*$")
SAFE_VER_RE = re.compile(r"^(?:[0-9]+:)?[A-Za-z0-9][A-Za-z0-9.+:~-]*$")
HEX64_RE = re.compile(r"^[0-9a-f]{64}$")

# Debian packages typically keep these fields first in Packages stanzas.
STANZA_FIELD_ORDER = (
    "Package",
    "Source",
    "Version",
    "Architecture",
    "Maintainer",
    "Installed-Size",
    "Pre-Depends",
    "Depends",
    "Recommends",
    "Suggests",
    "Enhances",
    "Breaks",
    "Conflicts",
    "Replaces",
    "Provides",
    "Section",
    "Priority",
    "Multi-Arch",
    "Filename",
    "Size",
    "SHA256",
    "Phased-Update-Percentage",
    "Description",
)


class RepoError(RuntimeError):
    """Raised when a repository rule, validation check, or signing step fails."""


def is_our_package(name: str) -> bool:
    return name in OUR_EXACT_NAMES or name.startswith(OUR_PREFIXES)


# --- Debian version comparison (Debian Policy 5.6.12) ---

def _split_version(ver: str) -> tuple[int, str, str]:
    if ":" in ver:
        epoch_s, rest = ver.split(":", 1)
        epoch = int(epoch_s)
    else:
        epoch, rest = 0, ver
    if "-" in rest:
        upstream, revision = rest.rsplit("-", 1)
    else:
        upstream, revision = rest, "0"
    return epoch, upstream, revision


def _order(ch: str) -> int:
    if ch == "~":
        return -1
    if ch == "":
        return 0
    if ch.isdigit():
        return 0
    if ch.isalpha():
        return ord(ch)
    return ord(ch) + 256


def _compare_fragment(a: str, b: str) -> int:
    ia = ib = 0
    la, lb = len(a), len(b)
    while ia < la or ib < lb:
        first_diff = 0
        while (ia < la and not a[ia].isdigit()) or (ib < lb and not b[ib].isdigit()):
            ca = _order(a[ia] if ia < la else "")
            cb = _order(b[ib] if ib < lb else "")
            if ca != cb:
                return -1 if ca < cb else 1
            ia += 1
            ib += 1
        while ia < la and a[ia] == "0":
            ia += 1
        while ib < lb and b[ib] == "0":
            ib += 1
        while ia < la and a[ia].isdigit() and ib < lb and b[ib].isdigit():
            if first_diff == 0:
                if a[ia] < b[ib]:
                    first_diff = -1
                elif a[ia] > b[ib]:
                    first_diff = 1
            ia += 1
            ib += 1
        if ia < la and a[ia].isdigit():
            return 1
        if ib < lb and b[ib].isdigit():
            return -1
        if first_diff != 0:
            return first_diff
    return 0


def dpkg_compare_versions(left: str, right: str) -> int:
    """Compare two Debian versions: return -1 if left < right, 0 if equal, 1 if >."""
    le, lu, lr = _split_version(left)
    re_, ru, rr = _split_version(right)
    if le != re_:
        return -1 if le < re_ else 1
    cu = _compare_fragment(lu, ru)
    if cu != 0:
        return cu
    return _compare_fragment(lr, rr)


# --- General helpers ---

def parse_iso_utc(value: str | None) -> dt.datetime:
    if not value:
        return dt.datetime.now(dt.timezone.utc).replace(microsecond=0)
    raw = value.strip()
    if raw.endswith("Z"):
        raw = raw[:-1] + "+00:00"
    parsed = dt.datetime.fromisoformat(raw)
    if parsed.tzinfo is None:
        parsed = parsed.replace(tzinfo=dt.timezone.utc)
    return parsed.astimezone(dt.timezone.utc).replace(microsecond=0)


def format_rfc2822_utc(when: dt.datetime) -> str:
    return email.utils.format_datetime(when.astimezone(dt.timezone.utc), usegmt=True)


def normalize_fingerprint(fpr: str) -> str:
    cleaned = fpr.replace(" ", "").upper()
    if not FPR_RE.fullmatch(cleaned):
        raise RepoError(f"invalid OpenPGP v4 fingerprint (expected 40 hex digits): {fpr!r}")
    return cleaned


def parse_fingerprints(raw: str) -> list[str]:
    parts = [normalize_fingerprint(p) for p in raw.split(",") if p.strip()]
    if len(parts) != 3 or len(set(parts)) != 3:
        raise RepoError("init requires exactly 3 distinct fingerprints (main,signing,reserve)")
    return parts


def sha256_bytes(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def sha256_file(path: Path) -> tuple[int, str]:
    digest = hashlib.sha256()
    size = 0
    with path.open("rb") as fh:
        while True:
            chunk = fh.read(1024 * 1024)
            if not chunk:
                break
            size += len(chunk)
            digest.update(chunk)
    return size, digest.hexdigest()


def atomic_write_bytes(path: Path, data: bytes, mode: int = 0o644) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    fd, tmp_name = tempfile.mkstemp(prefix=".tmp-", dir=str(path.parent))
    tmp_path = Path(tmp_name)
    try:
        if hasattr(os, "fchmod"):
            os.fchmod(fd, mode)
        view = memoryview(data)
        while view:
            written = os.write(fd, view)
            view = view[written:]
        os.fsync(fd)
        os.close(fd)
        fd = -1
        os.replace(tmp_path, path)
    except Exception:
        if fd >= 0:
            os.close(fd)
        tmp_path.unlink(missing_ok=True)
        raise


def atomic_write_json(path: Path, obj: object) -> None:
    text = json.dumps(obj, indent=2, sort_keys=True) + "\n"
    atomic_write_bytes(path, text.encode("utf-8"))


def read_json(path: Path) -> dict:
    return json.loads(path.read_text(encoding="utf-8"))


def parse_deb822_stanzas(text: str) -> list[dict[str, str]]:
    stanzas: list[dict[str, str]] = []
    current: dict[str, str] = {}
    last_key: str | None = None
    for raw_line in text.splitlines():
        if not raw_line.strip():
            if current:
                stanzas.append(current)
                current = {}
                last_key = None
            continue
        if raw_line[0] in (" ", "\t"):
            if last_key is not None:
                current[last_key] = current[last_key] + "\n" + raw_line
            continue
        if ":" not in raw_line:
            raise RepoError(f"malformed deb822 line: {raw_line!r}")
        key, val = raw_line.split(":", 1)
        last_key = key.strip()
        current[last_key] = val.strip()
    if current:
        stanzas.append(current)
    return stanzas


def render_stanza(fields: dict[str, str]) -> str:
    keys = [k for k in STANZA_FIELD_ORDER if k in fields]
    extras = sorted(k for k in fields if k not in STANZA_FIELD_ORDER)
    lines = [f"{k}: {fields[k]}" for k in keys + extras]
    return "\n".join(lines) + "\n"


def canonical_stanza_digest(fields: dict[str, str]) -> str:
    """Hash a package stanza excluding Phased-Update-Percentage."""
    stripped = {k: v for k, v in fields.items() if k != "Phased-Update-Percentage"}
    return sha256_bytes(render_stanza(stripped).encode("utf-8"))


# --- .deb parsing (pure Python ar + tar, dpkg-deb fallback for .zst) ---

def _extract_control_tar_from_ar(deb_path: Path) -> tuple[str, bytes]:
    data = deb_path.read_bytes()
    if not data.startswith(b"!<arch>\n"):
        raise RepoError(f"not a valid .deb ar archive: {deb_path}")
    pos = 8
    while pos + 60 <= len(data):
        header = data[pos:pos + 60]
        pos += 60
        name = header[0:16].decode("ascii", errors="strict").strip().rstrip("/")
        size_str = header[48:58].decode("ascii", errors="strict").strip()
        if not size_str.isdigit() or header[58:60] != b"`\n":
            raise RepoError(f"corrupt ar member header in {deb_path}")
        size = int(size_str)
        body = data[pos:pos + size]
        if len(body) != size:
            raise RepoError(f"truncated ar member {name} in {deb_path}")
        pos += size + (size % 2)
        if name.startswith("control.tar"):
            return name, body
    raise RepoError(f"no control.tar member found in {deb_path}")


def read_deb_metadata(deb_path: Path) -> tuple[dict[str, str], list[dict[str, str]]]:
    """Return (control_fields, maintainer_scripts) from a .deb file."""
    member_name, tar_bytes = _extract_control_tar_from_ar(deb_path)
    scripts: list[dict[str, str]] = []
    control_text: str | None = None

    if member_name.endswith(".zst"):
        # Python stdlib has no zstd module; use dpkg-deb if available.
        dpkg_deb = shutil.which("dpkg-deb")
        if not dpkg_deb:
            raise RepoError(f"cannot read zstd control archive without dpkg-deb: {deb_path}")
        with tempfile.TemporaryDirectory(prefix="wex-ctrl-") as tmp:
            res = subprocess.run(
                [dpkg_deb, "-e", str(deb_path), tmp],
                capture_output=True, text=True, check=False,
            )
            if res.returncode != 0:
                raise RepoError(f"dpkg-deb -e failed for {deb_path}: {res.stderr.strip()}")
            ctrl_file = Path(tmp) / "control"
            if not ctrl_file.is_file():
                raise RepoError(f"missing DEBIAN/control in {deb_path}")
            control_text = ctrl_file.read_text(encoding="utf-8", errors="strict")
            for name in MAINTAINER_SCRIPTS:
                sp = Path(tmp) / name
                if sp.is_file():
                    s_size, s_sha = sha256_file(sp)
                    scripts.append({"name": name, "size": str(s_size), "sha256": s_sha})
    else:
        if member_name.endswith(".xz"):
            raw_tar = lzma.decompress(tar_bytes)
        elif member_name.endswith(".gz"):
            raw_tar = gzip.decompress(tar_bytes)
        elif member_name == "control.tar":
            raw_tar = tar_bytes
        else:
            raise RepoError(f"unsupported control archive format {member_name} in {deb_path}")
        with tarfile.open(fileobj=io.BytesIO(raw_tar), mode="r:") as tf:
            for ti in tf.getmembers():
                if not ti.isfile():
                    continue
                base = ti.name.lstrip("./")
                if base == "control":
                    fobj = tf.extractfile(ti)
                    if fobj is None:
                        continue
                    control_text = fobj.read().decode("utf-8", errors="strict")
                elif base in MAINTAINER_SCRIPTS:
                    fobj = tf.extractfile(ti)
                    if fobj is None:
                        continue
                    body = fobj.read()
                    scripts.append({
                        "name": base,
                        "size": str(len(body)),
                        "sha256": sha256_bytes(body),
                    })

    if control_text is None:
        raise RepoError(f"missing control file inside {deb_path}")
    stanzas = parse_deb822_stanzas(control_text)
    if len(stanzas) != 1:
        raise RepoError(f"control file must have exactly one stanza: {deb_path}")
    scripts.sort(key=lambda s: s["name"])
    return stanzas[0], scripts


def parse_relation_names(value: str) -> list[str]:
    """Extract package names from Provides/Conflicts/Breaks/Replaces fields."""
    names: list[str] = []
    for alt_group in value.split(","):
        for item in alt_group.split("|"):
            token = item.strip()
            if not token:
                continue
            name = token.split("(", 1)[0].split(":", 1)[0].strip()
            if name:
                names.append(name)
    return names


def check_foreign_relations(fields: dict[str, str]) -> None:
    pkg = fields["Package"]
    allowed_extra = ALLOWED_FOREIGN_RELATIONS.get(pkg, frozenset())
    for field in RELATION_FIELDS:
        if field not in fields:
            continue
        for target in parse_relation_names(fields[field]):
            if not is_our_package(target) and target not in allowed_extra:
                raise RepoError(
                    f"package {pkg} has disallowed {field} targeting non-WineExplorer package {target!r}"
                )


def pool_relpath(source: str, filename: str) -> str:
    prefix = source[0]
    return f"pool/{COMPONENT}/{prefix}/{source}/{filename}"


# --- State & signing ---

def repo_state_path(repo: Path) -> Path:
    return repo / "state" / "repo.json"


def approval_path(repo: Path, suite: str, source: str, version: str) -> Path:
    safe_ver = version.replace(":", "_").replace("~", "_")
    return repo / "state" / "approvals" / f"{suite}__{source}__{safe_ver}.json"


def load_state(repo: Path) -> dict:
    p = repo_state_path(repo)
    if not p.is_file():
        raise RepoError(f"not an initialized WineExplorer repository: {repo}")
    return read_json(p)


def save_state(repo: Path, state: dict) -> None:
    atomic_write_json(repo_state_path(repo), state)


def default_gpg_sign(release_bytes: bytes, signer_fpr: str, gnupghome: str | None) -> bytes:
    """Clearsign Release bytes using gpg with --local-user and caller's GNUPGHOME."""
    fpr = normalize_fingerprint(signer_fpr)
    gh = gnupghome or os.environ.get("GNUPGHOME", "")
    if not gh:
        raise RepoError("GNUPGHOME must be set (via environment or --gnupghome) to sign InRelease")
    gpg = shutil.which("gpg")
    if not gpg:
        raise RepoError("gpg binary not found")
    env = {
        "GNUPGHOME": gh,
        "PATH": os.environ.get("PATH", "/usr/bin:/bin"),
        "LANG": "C.UTF-8",
    }
    res = subprocess.run(
        [
            gpg,
            "--batch",
            "--no-tty",
            "--yes",
            "--armor",
            "--digest-algo", "SHA256",
            "--local-user", fpr,
            "--clearsign",
            "--output", "-",
            "-",
        ],
        input=release_bytes,
        env=env,
        capture_output=True,
        check=False,
    )
    if res.returncode != 0:
        err = res.stderr.decode("utf-8", errors="replace").strip()
        raise RepoError(f"gpg signing failed: {err}")
    return res.stdout


SignFunc = Callable[[bytes, str, str | None], bytes]


def write_suite_indices(
    repo: Path,
    state: dict,
    suite: str,
    *,
    signer_fpr: str,
    gnupghome: str | None,
    now: dt.datetime,
    sign_func: SignFunc = default_gpg_sign,
) -> dict:
    """Generate Packages, Packages.xz, by-hash/SHA256/*, and signed InRelease."""
    if suite not in SUITES:
        raise RepoError(f"invalid suite: {suite}")
    norm_signer = normalize_fingerprint(signer_fpr)
    if norm_signer not in state["fingerprints"]:
        raise RepoError(f"signer fingerprint {norm_signer} is not in repository fingerprints")
    pkgs: dict[str, dict[str, str]] = state["suites"][suite]["packages"]
    stanzas = [render_stanza(pkgs[name]) for name in sorted(pkgs)]
    packages_bytes = "\n".join(stanzas).encode("utf-8")  # each ends with a newline: this leaves the empty line between two
    packages_xz_bytes = lzma.compress(packages_bytes, format=lzma.FORMAT_XZ, check=lzma.CHECK_CRC64)

    dist_dir = repo / "dists" / suite
    bin_dir = dist_dir / COMPONENT / f"binary-{ARCH}"
    by_hash_dir = bin_dir / "by-hash" / "SHA256"
    by_hash_dir.mkdir(parents=True, exist_ok=True)

    pkg_sha = sha256_bytes(packages_bytes)
    xz_sha = sha256_bytes(packages_xz_bytes)

    valid_until = now + dt.timedelta(days=VALID_DAYS)
    fingerprints = ", ".join(state["fingerprints"])
    rel_lines = [
        f"Origin: {ORIGIN}",
        f"Label: {LABEL}",
        f"Suite: {suite}",
        f"Codename: {suite}",
        f"Date: {format_rfc2822_utc(now)}",
        f"Valid-Until: {format_rfc2822_utc(valid_until)}",
        f"Architectures: {ARCH}",
        f"Components: {COMPONENT}",
        "Acquire-By-Hash: yes",
        f"Signed-By: {fingerprints}",
        "SHA256:",
        f" {pkg_sha} {len(packages_bytes):>16d} {COMPONENT}/binary-{ARCH}/Packages",
        f" {xz_sha} {len(packages_xz_bytes):>16d} {COMPONENT}/binary-{ARCH}/Packages.xz",
    ]
    release_bytes = ("\n".join(rel_lines) + "\n").encode("utf-8")
    # Sign first: when that fails, nothing on disk has changed. InRelease comes last, the lists it names are there by then.
    inrelease_bytes = sign_func(release_bytes, signer_fpr, gnupghome)
    atomic_write_bytes(by_hash_dir / pkg_sha, packages_bytes)
    atomic_write_bytes(by_hash_dir / xz_sha, packages_xz_bytes)
    atomic_write_bytes(bin_dir / "Packages", packages_bytes)
    atomic_write_bytes(bin_dir / "Packages.xz", packages_xz_bytes)
    atomic_write_bytes(dist_dir / "InRelease", inrelease_bytes)

    meta = {
        "date": now.isoformat(),
        "valid_until": valid_until.isoformat(),
        "signer": norm_signer,
        "packages_sha256": pkg_sha,
        "packages_size": len(packages_bytes),
        "packages_xz_sha256": xz_sha,
        "packages_xz_size": len(packages_xz_bytes),
    }
    state["suites"][suite]["last_release"] = meta
    return meta


def parse_steps(raw: str) -> list[dict[str, int]]:
    steps: list[dict[str, int]] = []
    seen_days: set[int] = set()
    for part in raw.split(","):
        part = part.strip()
        if not part:
            continue
        if ":" not in part:
            raise RepoError(f"invalid step {part!r}; expected day:percentage")
        day_s, pct_s = part.split(":", 1)
        if not day_s.isdigit() or not pct_s.isdigit():
            raise RepoError(f"invalid step {part!r}; day and percentage must be integers")
        day, pct = int(day_s), int(pct_s)
        if pct < 0 or pct > 100:
            raise RepoError(f"percentage out of range (0..100): {pct}")
        if day in seen_days:
            raise RepoError(f"duplicate day in phasing schedule: {day}")
        seen_days.add(day)
        steps.append({"day": day, "percentage": pct})
    if not steps:
        raise RepoError("phasing schedule must contain at least one step")
    steps.sort(key=lambda s: s["day"])
    return steps


def due_percentage(approval: dict, now: dt.datetime) -> int:
    if approval.get("stopped"):
        return 0
    start = parse_iso_utc(approval["start_utc"])
    elapsed_days = (now - start).total_seconds() / 86400.0
    if elapsed_days < 0:
        return 0
    pct = 0
    for step in sorted(approval["steps"], key=lambda s: s["day"]):
        if elapsed_days >= step["day"]:
            pct = int(step["percentage"])
    return pct


def build_approval(state: dict, suite: str, source: str, version: str, steps: list[dict[str, int]], start: dt.datetime) -> dict:
    pkgs = state["suites"][suite]["packages"]
    matching = [name for name, f in pkgs.items() if f.get("Source", f["Package"]) == source and f["Version"] == version]
    if not matching:
        raise RepoError(f"no packages for source={source} version={version} in suite={suite}")
    entries = {}
    for name in sorted(pkgs):
        f = pkgs[name]
        entries[name] = {
            "package": f["Package"],
            "source": f.get("Source", f["Package"]),
            "version": f["Version"],
            "filename": f["Filename"],
            "size": int(f["Size"]),
            "sha256": f["SHA256"],
            "canonical_stanza_sha256": canonical_stanza_digest(f),
        }
    return {
        "suite": suite,
        "source": source,
        "version": version,
        "start_utc": start.isoformat(),
        "steps": steps,
        "stopped": False,
        "packages": entries,
    }


def verify_suite_against_approval(repo: Path, state: dict, suite: str, approval: dict) -> None:
    """Ensure on-disk Packages, state, and pool .debs match the approval exactly
    except for Phased-Update-Percentage on the approved (source, version)."""
    pkgs = state["suites"][suite]["packages"]
    approved_pkgs: dict = approval["packages"]
    if set(pkgs.keys()) != set(approved_pkgs.keys()):
        raise RepoError("package set differs from approval")

    for name in sorted(pkgs):
        f = pkgs[name]
        ap = approved_pkgs[name]
        if f["Filename"] != ap["filename"] or int(f["Size"]) != ap["size"] or f["SHA256"] != ap["sha256"]:
            raise RepoError(f"package metadata differs from approval for {name}")
        if canonical_stanza_digest(f) != ap["canonical_stanza_sha256"]:
            raise RepoError(f"package stanza differs from approval for {name}")
        deb_file = repo / f["Filename"]
        if not deb_file.is_file():
            raise RepoError(f"pool file missing for {name}: {deb_file}")
        actual_size, actual_sha = sha256_file(deb_file)
        if actual_size != ap["size"] or actual_sha != ap["sha256"]:
            raise RepoError(f"pool file hash mismatch for {name}: {deb_file}")

    # Also verify the live Packages index file on disk hasn't been tampered with
    # beyond Phased-Update-Percentage on the approved source/version.
    bin_dir = repo / "dists" / suite / COMPONENT / f"binary-{ARCH}"
    packages_path = bin_dir / "Packages"
    packages_xz_path = bin_dir / "Packages.xz"
    if not packages_path.is_file():
        raise RepoError(f"missing Packages file: {packages_path}")
    packages_raw = packages_path.read_bytes()
    if packages_xz_path.is_file():
        try:
            xz_raw = lzma.decompress(packages_xz_path.read_bytes())
        except lzma.LZMAError as exc:
            raise RepoError(f"corrupt Packages.xz file: {packages_xz_path}") from exc
        if xz_raw != packages_raw:
            raise RepoError("on-disk Packages.xz differs from Packages")
    live_stanzas = parse_deb822_stanzas(packages_raw.decode("utf-8"))
    live_by_pkg = {s["Package"]: s for s in live_stanzas if "Package" in s}
    if set(live_by_pkg.keys()) != set(approved_pkgs.keys()):
        raise RepoError("on-disk Packages set differs from approval")
    for name, live in live_by_pkg.items():
        ap = approved_pkgs[name]
        if canonical_stanza_digest(live) != ap["canonical_stanza_sha256"]:
            raise RepoError(f"on-disk Packages entry differs from approval for {name}")
        # For non-target packages, even Phased-Update-Percentage must not change.
        if not (ap["source"] == approval["source"] and ap["version"] == approval["version"]):
            expected_pct = pkgs[name].get("Phased-Update-Percentage")
            if live.get("Phased-Update-Percentage") != expected_pct:
                raise RepoError(f"unexpected Phased-Update-Percentage change on {name}")
        else:
            # If someone altered the percentage on disk away from recorded state, refuse.
            expected_pct = pkgs[name].get("Phased-Update-Percentage")
            if live.get("Phased-Update-Percentage") != expected_pct:
                raise RepoError(f"on-disk Phased-Update-Percentage for {name} differs from recorded state")


def load_active_approval(repo: Path, suite: str) -> tuple[Path, dict]:
    state = load_state(repo)
    rel = state["suites"][suite].get("active_approval")
    if not rel:
        raise RepoError(f"no active approval scheduled for suite={suite}")
    path = repo / rel
    if not path.is_file():
        raise RepoError(f"active approval file missing: {path}")
    return path, read_json(path)


# --- Commands ---

def cmd_init(repo: Path, fingerprints_raw: str) -> dict:
    if repo_state_path(repo).exists():
        raise RepoError(f"repository already initialized: {repo}")
    fprs = parse_fingerprints(fingerprints_raw)
    for suite in SUITES:
        (repo / "dists" / suite / COMPONENT / f"binary-{ARCH}" / "by-hash" / "SHA256").mkdir(parents=True, exist_ok=True)
    (repo / "pool" / COMPONENT).mkdir(parents=True, exist_ok=True)
    (repo / "state" / "approvals").mkdir(parents=True, exist_ok=True)
    state = {
        "schema": 1,
        "origin": ORIGIN,
        "fingerprints": fprs,
        "suites": {
            suite: {"packages": {}, "active_approval": None, "last_release": None}
            for suite in SUITES
        },
    }
    save_state(repo, state)
    return state


def cmd_add(
    repo: Path,
    deb_paths: list[Path],
    *,
    suite: str = "testing",
    signer_fpr: str,
    gnupghome: str | None = None,
    phasing: int | None = None,
    now: dt.datetime | None = None,
    sign_func: SignFunc = default_gpg_sign,
) -> dict:
    if suite != "testing":
        raise RepoError("packages are added to testing only; promote brings them to stable")
    if not deb_paths:
        raise RepoError("add requires at least one .deb file")
    if phasing is not None and not (0 <= phasing <= 100):
        raise RepoError(f"phasing percentage must be 0..100, got {phasing}")
    if now is None:
        now = parse_iso_utc(None)

    state = load_state(repo)
    existing = state["suites"][suite]["packages"]

    parsed_items = []
    seen_pkgs: set[str] = set()
    batch_source_versions: dict[str, str] = {}
    batch_sources: dict[str, set[str]] = {}
    script_report: dict[str, list[dict[str, str]]] = {}

    for deb_path in deb_paths:
        if not deb_path.is_file():
            raise RepoError(f"package file not found: {deb_path}")
        fields, scripts = read_deb_metadata(deb_path)
        pkg = fields.get("Package", "")
        ver = fields.get("Version", "")
        arch = fields.get("Architecture", "")
        source = fields.get("Source", pkg).split("(", 1)[0].strip()
        if not SAFE_PKG_RE.fullmatch(pkg):
            raise RepoError(f"invalid Package name {pkg!r} in {deb_path}")
        if not SAFE_PKG_RE.fullmatch(source):
            raise RepoError(f"invalid Source name {source!r} in {deb_path}")
        if not is_our_package(pkg):
            raise RepoError(f"refusing non-WineExplorer package name {pkg!r} in {deb_path}")
        if not SAFE_VER_RE.fullmatch(ver):
            raise RepoError(f"invalid Version {ver!r} for {pkg}")
        if arch not in (ARCH, "all"):
            raise RepoError(f"unsupported Architecture {arch!r} for {pkg} (expected {ARCH} or all)")
        if pkg in seen_pkgs:
            raise RepoError(f"duplicate package {pkg!r} in add batch")
        seen_pkgs.add(pkg)

        check_foreign_relations(fields)

        if source in batch_source_versions and batch_source_versions[source] != ver:
            raise RepoError(
                f"packages of source {source!r} have mismatched versions: "
                f"{batch_source_versions[source]} vs {ver}"
            )
        batch_source_versions[source] = ver
        batch_sources.setdefault(source, set()).add(pkg)

        if pkg in existing and dpkg_compare_versions(ver, existing[pkg]["Version"]) <= 0:
            raise RepoError(
                f"version for {pkg} must be higher than existing "
                f"({ver} <= {existing[pkg]['Version']})"
            )

        size, sha = sha256_file(deb_path)
        dest_name = f"{pkg}_{ver.replace(':', '%3a')}_{arch}.deb"
        rel = pool_relpath(source, dest_name)
        dest_path = repo / rel
        if dest_path.exists():
            old_size, old_sha = sha256_file(dest_path)
            if old_size != size or old_sha != sha:
                raise RepoError(f"pool file already exists with different contents: {rel}")

        stanza = dict(fields)
        stanza["Source"] = source
        stanza["Filename"] = rel
        stanza["Size"] = str(size)
        stanza["SHA256"] = sha
        if phasing is not None:
            stanza["Phased-Update-Percentage"] = str(phasing)
        else:
            stanza.pop("Phased-Update-Percentage", None)
        parsed_items.append((deb_path, dest_path, pkg, source, ver, stanza))
        script_report[pkg] = scripts

    # Ensure existing packages of any touched source do not remain at another version.
    for source, new_ver in batch_source_versions.items():
        leftover = [
            name for name, f in existing.items()
            if f.get("Source", f["Package"]) == source and name not in batch_sources[source]
        ]
        if leftover:
            raise RepoError(
                f"partial update for source {source!r} at {new_ver}: missing {', '.join(sorted(leftover))}"
            )

    for deb_path, dest_path, pkg, _, _, stanza in parsed_items:
        dest_path.parent.mkdir(parents=True, exist_ok=True)
        if not dest_path.exists():
            atomic_write_bytes(dest_path, deb_path.read_bytes())
        existing[pkg] = stanza

    meta = write_suite_indices(
        repo, state, suite, signer_fpr=signer_fpr, gnupghome=gnupghome, now=now, sign_func=sign_func
    )
    save_state(repo, state)
    return {"suite": suite, "added": sorted(seen_pkgs), "maintainer_scripts": script_report, "release": meta}


def cmd_promote(
    repo: Path,
    source: str,
    version: str,
    *,
    signer_fpr: str,
    gnupghome: str | None = None,
    phasing: int | None = None,
    now: dt.datetime | None = None,
    sign_func: SignFunc = default_gpg_sign,
) -> dict:
    if now is None:
        now = parse_iso_utc(None)
    if phasing is not None and not (0 <= phasing <= 100):
        raise RepoError(f"phasing percentage must be 0..100, got {phasing}")
    state = load_state(repo)
    testing_pkgs = state["suites"]["testing"]["packages"]
    stable_pkgs = state["suites"]["stable"]["packages"]

    to_promote = {
        name: dict(f)
        for name, f in testing_pkgs.items()
        if f.get("Source", f["Package"]) == source and f["Version"] == version
    }
    if not to_promote:
        raise RepoError(f"no packages for source={source} version={version} in testing")

    # Verify all packages of that source in testing share this version.
    other_in_testing = [
        name for name, f in testing_pkgs.items()
        if f.get("Source", f["Package"]) == source and f["Version"] != version
    ]
    if other_in_testing:
        raise RepoError(f"source {source!r} in testing has mixed versions: {sorted(other_in_testing)}")

    for name, f in to_promote.items():
        if name in stable_pkgs and dpkg_compare_versions(version, stable_pkgs[name]["Version"]) <= 0:
            raise RepoError(
                f"stable already has {name} {stable_pkgs[name]['Version']} (>= {version})"
            )
        pool_file = repo / f["Filename"]
        if not pool_file.is_file():
            raise RepoError(f"missing pool file for {name}: {pool_file}")
        actual_size, actual_sha = sha256_file(pool_file)
        if actual_size != int(f["Size"]) or actual_sha != f["SHA256"]:
            raise RepoError(f"pool file hash mismatch for {name}: {pool_file}")
        # Without a schedule nobody gets it: a missing percentage would mean everybody at once.
        f["Phased-Update-Percentage"] = str(phasing if phasing is not None else 0)

    # Refuse leaving an older package of the same source behind in stable.
    leftover = [
        name for name, f in stable_pkgs.items()
        if f.get("Source", f["Package"]) == source and name not in to_promote
    ]
    if leftover:
        raise RepoError(f"promoting source {source!r} would leave mixed versions: {sorted(leftover)}")

    for name, f in to_promote.items():
        stable_pkgs[name] = f

    meta = write_suite_indices(
        repo, state, "stable", signer_fpr=signer_fpr, gnupghome=gnupghome, now=now, sign_func=sign_func
    )
    save_state(repo, state)
    return {"promoted": sorted(to_promote), "source": source, "version": version, "release": meta}


def cmd_schedule(
    repo: Path,
    suite: str,
    source: str,
    version: str,
    *,
    steps: list[dict[str, int]] | None = None,
    start: dt.datetime | None = None,
) -> dict:
    if suite not in SUITES:
        raise RepoError(f"invalid suite: {suite}")
    if start is None:
        start = parse_iso_utc(None)
    if steps is None:
        steps = [dict(s) for s in DEFAULT_STEPS]
    state = load_state(repo)
    approval = build_approval(state, suite, source, version, steps, start)
    path = approval_path(repo, suite, source, version)
    atomic_write_json(path, approval)
    state["suites"][suite]["active_approval"] = str(path.relative_to(repo)).replace("\\", "/")
    save_state(repo, state)
    return approval


def cmd_resign(
    repo: Path,
    suite: str,
    *,
    signer_fpr: str,
    gnupghome: str | None = None,
    now: dt.datetime | None = None,
    sign_func: SignFunc = default_gpg_sign,
) -> dict:
    if suite not in SUITES:
        raise RepoError(f"invalid suite: {suite}")
    if now is None:
        now = parse_iso_utc(None)
    state = load_state(repo)
    ap_path, approval = load_active_approval(repo, suite)
    last_rel = state["suites"][suite].get("last_release")
    if last_rel and now < parse_iso_utc(last_rel["date"]):
        raise RepoError(
            f"refusing resign with older Date ({now.isoformat()} < {last_rel['date']})"
        )
    verify_suite_against_approval(repo, state, suite, approval)

    pct = due_percentage(approval, now)
    pkgs = state["suites"][suite]["packages"]
    for f in pkgs.values():
        if f.get("Source", f["Package"]) == approval["source"] and f["Version"] == approval["version"]:
            f["Phased-Update-Percentage"] = str(pct)

    meta = write_suite_indices(
        repo, state, suite, signer_fpr=signer_fpr, gnupghome=gnupghome, now=now, sign_func=sign_func
    )
    save_state(repo, state)
    return {"suite": suite, "source": approval["source"], "version": approval["version"], "percentage": pct, "stopped": bool(approval.get("stopped")), "release": meta, "approval": str(ap_path)}


def cmd_stop(
    repo: Path,
    suite: str,
    source: str,
    version: str,
    *,
    signer_fpr: str,
    gnupghome: str | None = None,
    now: dt.datetime | None = None,
    sign_func: SignFunc = default_gpg_sign,
) -> dict:
    if suite not in SUITES:
        raise RepoError(f"invalid suite: {suite}")
    if now is None:
        now = parse_iso_utc(None)
    state = load_state(repo)
    pkgs = state["suites"][suite]["packages"]
    matching = [name for name, f in pkgs.items() if f.get("Source", f["Package"]) == source and f["Version"] == version]
    if not matching:
        raise RepoError(f"no packages for source={source} version={version} in suite={suite}")

    ap_path = approval_path(repo, suite, source, version)
    if ap_path.is_file():
        approval = read_json(ap_path)
        approval["stopped"] = True
        atomic_write_json(ap_path, approval)
        state["suites"][suite]["active_approval"] = str(ap_path.relative_to(repo)).replace("\\", "/")

    for name in matching:
        pkgs[name]["Phased-Update-Percentage"] = "0"

    meta = write_suite_indices(
        repo, state, suite, signer_fpr=signer_fpr, gnupghome=gnupghome, now=now, sign_func=sign_func
    )
    save_state(repo, state)
    return {"suite": suite, "source": source, "version": version, "percentage": 0, "stopped": True, "release": meta}


def cmd_status(repo: Path) -> dict:
    state = load_state(repo)
    out: dict = {"origin": state["origin"], "fingerprints": state["fingerprints"], "suites": {}}
    for suite in SUITES:
        sdata = state["suites"][suite]
        approval_info = None
        if sdata.get("active_approval"):
            ap_file = repo / sdata["active_approval"]
            if ap_file.is_file():
                ap = read_json(ap_file)
                try:
                    verify_suite_against_approval(repo, state, suite, ap)
                    ok = True
                    err = None
                except RepoError as exc:
                    ok = False
                    err = str(exc)
                approval_info = {
                    "source": ap["source"],
                    "version": ap["version"],
                    "stopped": bool(ap.get("stopped")),
                    "steps": ap["steps"],
                    "start_utc": ap["start_utc"],
                    "matches": ok,
                    "error": err,
                }
        out["suites"][suite] = {
            "packages": [
                {
                    "package": name,
                    "source": f.get("Source", name),
                    "version": f["Version"],
                    "phasing": f.get("Phased-Update-Percentage"),
                    "filename": f["Filename"],
                }
                for name, f in sorted(sdata["packages"].items())
            ],
            "last_release": sdata.get("last_release"),
            "active_approval": approval_info,
        }
    return out


def build_parser() -> argparse.ArgumentParser:
    p = argparse.ArgumentParser(description="Manage WineExplorer's signed APT repository.")
    sub = p.add_subparsers(dest="cmd", required=True)

    p_init = sub.add_parser("init", help="Initialize repository layout.")
    p_init.add_argument("--repo", type=Path, required=True)
    p_init.add_argument("--fingerprints", required=True, help="Comma-separated main,signing,reserve fingerprints.")

    p_add = sub.add_parser("add", help="Add .deb packages into testing.")
    p_add.add_argument("--repo", type=Path, required=True)
    p_add.add_argument("--suite", choices=("testing",), default="testing")
    p_add.add_argument("--signer", required=True)
    p_add.add_argument("--gnupghome")
    p_add.add_argument("--phasing", type=int)
    p_add.add_argument("--now")
    p_add.add_argument("debs", nargs="+", type=Path)

    p_prom = sub.add_parser("promote", help="Promote a source release from testing to stable.")
    p_prom.add_argument("--repo", type=Path, required=True)
    p_prom.add_argument("--source", required=True)
    p_prom.add_argument("--version", required=True)
    p_prom.add_argument("--signer", required=True)
    p_prom.add_argument("--gnupghome")
    p_prom.add_argument("--phasing", type=int)
    p_prom.add_argument("--now")

    p_sched = sub.add_parser("schedule", help="Write approval and phasing schedule.")
    p_sched.add_argument("--repo", type=Path, required=True)
    p_sched.add_argument("--suite", choices=SUITES, required=True)
    p_sched.add_argument("--source", required=True)
    p_sched.add_argument("--version", required=True)
    p_sched.add_argument("--steps", default="0:5,1:25,3:100")
    p_sched.add_argument("--start")

    p_resign = sub.add_parser("resign", help="Verify approval, apply due phasing step, and resign InRelease.")
    p_resign.add_argument("--repo", type=Path, required=True)
    p_resign.add_argument("--suite", choices=SUITES, required=True)
    p_resign.add_argument("--signer", required=True)
    p_resign.add_argument("--gnupghome")
    p_resign.add_argument("--now")

    p_stop = sub.add_parser("stop", help="Stop rollout by setting Phased-Update-Percentage to 0.")
    p_stop.add_argument("--repo", type=Path, required=True)
    p_stop.add_argument("--suite", choices=SUITES, required=True)
    p_stop.add_argument("--source", required=True)
    p_stop.add_argument("--version", required=True)
    p_stop.add_argument("--signer", required=True)
    p_stop.add_argument("--gnupghome")
    p_stop.add_argument("--now")

    p_stat = sub.add_parser("status", help="Show repository status.")
    p_stat.add_argument("--repo", type=Path, required=True)
    p_stat.add_argument("--json", action="store_true")
    return p


def main(argv: list[str] | None = None) -> int:
    args = build_parser().parse_args(argv)
    try:
        if args.cmd == "init":
            res = cmd_init(args.repo, args.fingerprints)
            print(json.dumps({"initialized": str(args.repo), "fingerprints": res["fingerprints"]}))
        elif args.cmd == "add":
            res = cmd_add(
                args.repo,
                args.debs,
                suite=args.suite,
                signer_fpr=args.signer,
                gnupghome=args.gnupghome,
                phasing=args.phasing,
                now=parse_iso_utc(args.now),
            )
            print(json.dumps(res, indent=2))
        elif args.cmd == "promote":
            res = cmd_promote(
                args.repo,
                args.source,
                args.version,
                signer_fpr=args.signer,
                gnupghome=args.gnupghome,
                phasing=args.phasing,
                now=parse_iso_utc(args.now),
            )
            print(json.dumps(res, indent=2))
        elif args.cmd == "schedule":
            res = cmd_schedule(
                args.repo,
                args.suite,
                args.source,
                args.version,
                steps=parse_steps(args.steps),
                start=parse_iso_utc(args.start),
            )
            print(json.dumps(res, indent=2))
        elif args.cmd == "resign":
            res = cmd_resign(
                args.repo,
                args.suite,
                signer_fpr=args.signer,
                gnupghome=args.gnupghome,
                now=parse_iso_utc(args.now),
            )
            print(json.dumps(res, indent=2))
        elif args.cmd == "stop":
            res = cmd_stop(
                args.repo,
                args.suite,
                args.source,
                args.version,
                signer_fpr=args.signer,
                gnupghome=args.gnupghome,
                now=parse_iso_utc(args.now),
            )
            print(json.dumps(res, indent=2))
        elif args.cmd == "status":
            res = cmd_status(args.repo)
            if args.json:
                print(json.dumps(res, indent=2))
            else:
                for suite, sdata in res["suites"].items():
                    lr = sdata["last_release"]
                    rel_s = f"{lr['date']} .. {lr['valid_until']}" if lr else "unsigned"
                    print(f"[{suite}] {rel_s}")
                    for p in sdata["packages"]:
                        ph = f" (phased {p['phasing']}%)" if p["phasing"] is not None else ""
                        print(f"  {p['package']} {p['version']} [{p['source']}]{ph}")
                    if sdata["active_approval"]:
                        ap = sdata["active_approval"]
                        st = "OK" if ap["matches"] else f"MISMATCH: {ap['error']}"
                        print(f"  approval: {ap['source']} {ap['version']} stopped={ap['stopped']} {st}")
        return 0
    except RepoError as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
