#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
"""Round-2 regression tests for C1-C6 and S4-S7 on wex-update-offline."""

from __future__ import annotations

import hashlib
import importlib.machinery
import importlib.util
import os
from pathlib import Path
import sys
import tempfile

REPO = Path(__file__).resolve().parents[1]
OFFLINE_PATH = REPO / "installer" / "update" / "wex-update-offline"


def load_mod():
    loader = importlib.machinery.SourceFileLoader("wex_update_offline_r2", str(OFFLINE_PATH))
    spec = importlib.util.spec_from_loader(loader.name, loader)
    mod = importlib.util.module_from_spec(spec)
    sys.modules[loader.name] = mod
    loader.exec_module(mod)
    return mod


def make_paths(mod, base: Path):
    state_dir = base / "var/lib/wineexplorer/update"
    archives = base / "var/cache/wineexplorer/update/archives"
    state_dir.mkdir(parents=True, exist_ok=True)
    archives.mkdir(parents=True, exist_ok=True)
    (base / "etc/wineexplorer/update").mkdir(parents=True, exist_ok=True)
    (base / "var/lib/dpkg").mkdir(parents=True, exist_ok=True)
    (base / "run").mkdir(parents=True, exist_ok=True)
    return mod.Paths(
        root=base,
        state_dir=state_dir,
        cache_archives=archives,
        apt_helper=base / "wex-update-apt",
        setup_machine=base / "wex-setup-machine.sh",
        sysupd_link=base / "system-update",
        stage_target=state_dir / "staged",
        offline_flag=base / "run/wineexplorer-update-offline",
        mixed_flag=base / "etc/wineexplorer/update/mixed",
        dpkg_status=base / "var/lib/dpkg/status",
        dpkg_lock=base / "var/lib/dpkg/lock-frontend",
    )


def write_status(path: Path, entries: list[tuple[str, str, str]]) -> None:
    blocks = [f"Package: {p}\nStatus: {s}\nVersion: {v}\n" for p, s, v in entries]
    path.write_text("\n".join(blocks), encoding="utf-8")


def test_c1(mod, base: Path, uid: int) -> None:
    # C1: After ONE power cut during install (install_attempts=1), check stages a retry
    # WITHOUT bumping install's counter, so the second cmd_install actually runs (attempt 2 <= 2)!
    p = make_paths(mod, base / "c1")
    st = mod.default_state()
    st.update({"restart_required": True, "install_mode": "restart", "attempts": 1, "install_attempts": 1})
    mod.atomic_write_json(p.state_file, st)
    write_status(p.dpkg_status, [("wineexplorer", "install ok unpacked", "11.19+wex2-1")])
    mod.cmd_check(p, dry_run=True, expected_uid=uid)
    p.stage_target.mkdir(exist_ok=True)
    if not p.sysupd_link.exists() and not p.sysupd_link.is_symlink():
        os.symlink(str(p.stage_target), str(p.sysupd_link))
    rc = mod.cmd_install(p, dry_run=True, expected_uid=uid)
    st2 = mod.load_state(p, expected_uid=uid)
    assert rc == 0 and st2.get("step") == "installed", f"C1 FAIL: rc={rc} st={st2}"
    assert st2.get("install_attempts") == 0, f"C1 FAIL: expected reset after success, got {st2.get('install_attempts')}"
    print("PASS C1")


def test_c2(mod, base: Path, uid: int) -> None:
    # C2: A broken package belonging to someone else (e.g., cups-driver) must NOT fail check()!
    p = make_paths(mod, base / "c2")
    write_status(p.dpkg_status, [
        ("wineexplorer", "install ok installed", "11.19+wex1-1"),
        ("wexcomp", "install ok installed", "11.19+wex1-1"),
        ("wineexplorer-session", "install ok installed", "11.19+wex1-1"),
        ("cups-broken-driver", "install ok half-configured", "1.0-1"),
        ("man-db", "install ok triggers-pending", "2.12-1"),
    ])
    rc = mod.cmd_check(p, dry_run=True, expected_uid=uid)
    assert rc == 0, f"C2 FAIL: foreign broken package broke check() rc={rc}"
    print("PASS C2")


def test_c3(mod, base: Path, uid: int) -> None:
    # C3: If atomic_write_json fails (read-only/full disk), check() must NOT request a reboot loop.
    p = make_paths(mod, base / "c3")
    write_status(p.dpkg_status, [("wineexplorer", "install ok unpacked", "11.19+wex2-1")])
    orig_write = mod.atomic_write_json
    orig_power = mod.do_power
    powered = []
    mod.atomic_write_json = lambda *a, **kw: False
    mod.do_power = lambda m: powered.append(m)
    try:
        rc = mod.cmd_check(p, dry_run=False, expected_uid=uid)
        assert not powered, f"C3 FAIL: rebooted without persisting counter! powered={powered}"
        assert rc != 0
    finally:
        mod.atomic_write_json = orig_write
        mod.do_power = orig_power
    # Also: if /system-update cannot be removed, cmd_install must NOT do ordinary reboot.
    p2 = make_paths(mod, base / "c3b")
    p2.stage_target.mkdir()
    os.symlink(str(p2.stage_target), str(p2.sysupd_link))
    orig_unlink = Path.unlink
    powered2 = []
    mod.do_power = lambda m: powered2.append(m)
    def fail_unlink(self, *a, **kw):
        if self == p2.sysupd_link:
            raise OSError(30, "Read-only file system")
        return orig_unlink(self, *a, **kw)
    Path.unlink = fail_unlink
    try:
        rc2 = mod.cmd_install(p2, dry_run=False, expected_uid=uid)
        assert not powered2, f"C3 FAIL: rebooted while /system-update still exists! powered={powered2}"
        assert rc2 != 0
    finally:
        Path.unlink = orig_unlink
        mod.do_power = orig_power
    print("PASS C3")


def test_c4(mod, base: Path, uid: int) -> None:
    # C4: If machine-setup-needed mark is still present (finish timed out or never ran),
    # check() must NOT succeed and let users in with old data!
    p = make_paths(mod, base / "c4")
    write_status(p.dpkg_status, [
        ("wineexplorer", "install ok installed", "11.19+wex2-1"),
        ("wexcomp", "install ok installed", "11.19+wex2-1"),
        ("wineexplorer-session", "install ok installed", "11.19+wex2-1"),
    ])
    p.machine_needed_file.write_text("1\n", encoding="utf-8")
    rc = mod.cmd_check(p, dry_run=True, expected_uid=uid)
    assert rc != 0, f"C4 FAIL: check() succeeded while machine-setup-needed is still present!"
    print("PASS C4")


def test_s7(mod, base: Path, uid: int) -> None:
    unit = (REPO / "installer/systemd/wex-update-install.service").read_text(encoding="utf-8")
    assert "[Install]" in unit and "WantedBy=system-update.target" in unit, "S7 FAIL: missing [Install]"
    assert "JobTimeoutAction=reboot" in unit, "JobTimeoutAction=reboot missing"
    print("PASS S7")


def test_c1_dpkg_journal(mod, base: Path, uid: int) -> None:
    # Real power cut during preinst/unpack leaves /var/lib/dpkg/status clean (v1)
    # while /var/lib/dpkg/updates/0000 holds reinstreq/unpacked!
    p = make_paths(mod, base / "c1_journal")
    write_status(p.dpkg_status, [
        ("wineexplorer", "install ok installed", "11.19+wex1-1"),
        ("wexcomp", "install ok installed", "11.19+wex1-1"),
        ("wineexplorer-session", "install ok installed", "11.19+wex1-1"),
    ])
    updates_dir = p.dpkg_status.parent / "updates"
    updates_dir.mkdir(parents=True, exist_ok=True)
    (updates_dir / "0000").write_text(
        "Package: wineexplorer-session\nStatus: install ok unpacked\nVersion: 11.19+wex2-1\n\n"
        "Package: wineexplorer\nStatus: install reinstreq half-installed\nVersion: 11.19+wex1-1\n",
        encoding="utf-8",
    )
    ok, reason = mod.our_packages_consistent(p)
    assert not ok, f"C1_JOURNAL FAIL: missed pending /var/lib/dpkg/updates/ journal! reason={reason}"
    rc = mod.cmd_check(p, dry_run=True, expected_uid=uid)
    assert rc != 0, f"C1_JOURNAL FAIL: cmd_check returned 0 with pending reinstreq journal!"
    print("PASS C1_JOURNAL")


def test_c4_finish_retry(mod, base: Path, uid: int) -> None:
    # Real boot: wex-update-finish.service fails once (finish_attempts=1);
    # cmd_check() must retry cmd_finish() once (up to MAX_ATTEMPTS=2) before failing to recovery.
    p = make_paths(mod, base / "c4_retry")
    write_status(p.dpkg_status, [
        ("wineexplorer", "install ok installed", "11.19+wex2-1"),
        ("wexcomp", "install ok installed", "11.19+wex2-1"),
        ("wineexplorer-session", "install ok installed", "11.19+wex2-1"),
    ])
    cnt_file = p.state_dir / "setup-cnt"
    p.setup_machine.write_text(
        f"#!/bin/sh\nc=0\n[ -f '{cnt_file}' ] && c=$(cat '{cnt_file}')\nc=$((c+1))\necho $c > '{cnt_file}'\n"
        "[ $c -ge 2 ] && exit 0\nexit 1\n",
        encoding="utf-8",
    )
    p.setup_machine.chmod(0o755)
    p.machine_needed_file.write_text("1\n", encoding="utf-8")
    # Attempt 1 fails (like wex-update-finish.service)
    rc1 = mod.cmd_finish(p, dry_run=False, expected_uid=uid)
    assert rc1 != 0 and mod.load_state(p, expected_uid=uid)["finish_attempts"] == 1
    # cmd_check retries attempt 2 -> succeeds!
    rc2 = mod.cmd_check(p, dry_run=False, expected_uid=uid)
    assert rc2 == 0, f"C4_RETRY FAIL: expected retry to succeed, rc={rc2}"
    assert not p.machine_needed_file.exists()
    assert cnt_file.read_text().strip() == "2"

    # Now fail always -> must attempt twice then fail (never infinite, never only 1).
    p2 = make_paths(mod, base / "c4_fail2")
    write_status(p2.dpkg_status, [
        ("wineexplorer", "install ok installed", "11.19+wex2-1"),
        ("wexcomp", "install ok installed", "11.19+wex2-1"),
        ("wineexplorer-session", "install ok installed", "11.19+wex2-1"),
    ])
    cnt2 = p2.state_dir / "setup-cnt"
    p2.setup_machine.write_text(
        f"#!/bin/sh\nc=0\n[ -f '{cnt2}' ] && c=$(cat '{cnt2}')\nc=$((c+1))\necho $c > '{cnt2}'\nexit 1\n",
        encoding="utf-8",
    )
    p2.setup_machine.chmod(0o755)
    p2.machine_needed_file.write_text("1\n", encoding="utf-8")
    assert mod.cmd_finish(p2, dry_run=False, expected_uid=uid) != 0
    assert mod.cmd_check(p2, dry_run=False, expected_uid=uid) != 0
    assert cnt2.read_text().strip() == "2", f"C4_RETRY FAIL: expected 2 attempts, got {cnt2.read_text().strip()}"
    print("PASS C4_RETRY")


def main() -> int:
    tests = sys.argv[1:] or ["c1", "c2", "c3", "c4", "s7", "c1_dpkg_journal", "c4_finish_retry"]
    mod = load_mod()
    uid = os.geteuid()
    with tempfile.TemporaryDirectory(prefix="wex-r2-") as td:
        base = Path(td)
        for name in tests:
            globals()[f"test_{name}"](mod, base, uid)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
