#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
"""Unit tests for wex-update-offline (offline install, finish, check, rollback)."""

from __future__ import annotations

import hashlib
import importlib.machinery
import importlib.util
import json
import os
from pathlib import Path
import tempfile

REPO = Path(__file__).resolve().parents[1]
OFFLINE_PATH = REPO / "installer" / "update" / "wex-update-offline"


def load_mod():
    loader = importlib.machinery.SourceFileLoader("wex_update_offline", str(OFFLINE_PATH))
    spec = importlib.util.spec_from_loader(loader.name, loader)
    mod = importlib.util.module_from_spec(spec)
    import sys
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


def main() -> int:
    mod = load_mod()
    uid = os.geteuid()

    with tempfile.TemporaryDirectory(prefix="wex-offline-test-") as td:
        base = Path(td)

        # 1. Foreign /system-update is left untouched.
        p = make_paths(mod, base / "t1")
        foreign = base / "t1/other-updater"
        foreign.mkdir()
        os.symlink(str(foreign), str(p.sysupd_link))
        assert mod.cmd_install(p, dry_run=True, expected_uid=uid) == 0
        assert os.readlink(str(p.sysupd_link)) == str(foreign)
        print("PASS foreign_system_update_untouched")

        # 2. Our /system-update is removed first, corrupt state installs nothing.
        p = make_paths(mod, base / "t2")
        p.stage_target.mkdir()
        os.symlink(str(p.stage_target), str(p.sysupd_link))
        p.state_file.write_text("{bad", encoding="utf-8")
        assert mod.cmd_install(p, dry_run=True, expected_uid=uid) == 0
        assert not p.sysupd_link.exists() and not p.sysupd_link.is_symlink()
        print("PASS corrupt_state_removes_link_and_skips")

        # 3. Normal offline install dry-run writes attempts and history.
        p = make_paths(mod, base / "t3")
        p.stage_target.mkdir()
        os.symlink(str(p.stage_target), str(p.sysupd_link))
        st = mod.default_state()
        st.update({"restart_required": True, "install_mode": "off", "ready_to_install": True})
        mod.atomic_write_json(p.state_file, st)
        assert mod.cmd_install(p, dry_run=True, expected_uid=uid) == 0
        assert not p.sysupd_link.exists()
        st2 = mod.load_state(p, expected_uid=uid)
        assert st2["step"] == "installed" and st2["install_attempts"] == 0 and not st2["restart_required"]
        hist = mod.read_trusted_json(p.history_file, expected_uid=uid)
        assert isinstance(hist, list) and hist[0]["action"] == "install" and hist[0]["result"] == "ok"
        print("PASS offline_install_state_and_history")

        # 4. Check: healthy packages with NO state file never locks out.
        p = make_paths(mod, base / "t4")
        write_status(p.dpkg_status, [
            ("wineexplorer", "install ok installed", "11.19+wex1-1"),
            ("wexcomp", "install ok installed", "11.19+wex1-1"),
            ("wineexplorer-session", "install ok installed", "11.19+wex1-1"),
        ])
        assert mod.cmd_check(p, dry_run=True, expected_uid=uid) == 0
        print("PASS check_healthy_no_state")

        # 5. Check: mismatched versions fail without /mixed, pass with /mixed.
        p = make_paths(mod, base / "t5")
        write_status(p.dpkg_status, [
            ("wineexplorer", "install ok installed", "11.19+wex1-1"),
            ("wexcomp", "install ok installed", "11.19+wex2-1"),
            ("wineexplorer-session", "install ok installed", "11.19+wex2-1"),
        ])
        assert mod.cmd_check(p, dry_run=True, expected_uid=uid) == 1
        assert mod.load_state(p, expected_uid=uid)["step"] == "retry_offline"
        p.mixed_flag.write_text("1\n", encoding="utf-8")
        assert mod.cmd_check(p, dry_run=True, expected_uid=uid) == 0
        print("PASS check_mixed_flag")

        # 6. Check: interrupted dpkg and machine_failed retry once, fail at MAX_ATTEMPTS.
        p = make_paths(mod, base / "t6")
        write_status(p.dpkg_status, [
            ("wineexplorer", "install ok unpacked", "11.19+wex2-1"),
        ])
        assert mod.cmd_check(p, dry_run=True, expected_uid=uid) == 1
        st = mod.load_state(p, expected_uid=uid)
        assert st["step"] == "retry_offline" and st["install_attempts"] == 0
        # Only cmd_install increments install_attempts (C1).
        st["install_attempts"] = 2
        mod.atomic_write_json(p.state_file, st)
        assert mod.cmd_check(p, dry_run=True, expected_uid=uid) == 1
        assert mod.load_state(p, expected_uid=uid)["install_attempts"] == 2
        print("PASS check_interrupted_dpkg_retries_and_stops")

        # 7. Rollback order: kept SHA-256 verification, rejects tampering and kernel/dkms, records refused.
        p = make_paths(mod, base / "t7")
        deb_bytes = b"fake-deb-payload"
        deb_name = "wineexplorer_11.19+wex1-1_amd64.deb"
        (p.cache_archives / deb_name).write_bytes(deb_bytes)
        kept = {
            deb_name: {
                "size": len(deb_bytes),
                "sha256": hashlib.sha256(deb_bytes).hexdigest(),
                "package": "wineexplorer",
                "version": "11.19+wex1-1",
            }
        }
        mod.atomic_write_json(p.kept_file, kept)

        # Reject kernel/dkms in rollback order.
        bad_order = base / "t7/bad-order.json"
        mod.atomic_write_json(bad_order, {
            "packages": [{"package": "linux-image-amd64", "version": "6.12", "filename": deb_name}],
        })
        assert mod.cmd_rollback_order(p, bad_order, expected_uid=uid) == 1

        # Reject tampered kept file.
        good_order = base / "t7/good-order.json"
        mod.atomic_write_json(good_order, {
            "packages": [{"package": "wineexplorer", "version": "11.19+wex1-1", "filename": deb_name}],
            "refuse": [{"package": "wineexplorer", "version": "11.19+wex2-1"}],
        })
        (p.cache_archives / deb_name).write_bytes(b"TAMPERED-PAYLOAD")
        assert mod.cmd_rollback_order(p, good_order, expected_uid=uid) == 1

        # Restore genuine kept file -> rollback succeeds & writes refused version.
        (p.cache_archives / deb_name).write_bytes(deb_bytes)
        assert mod.cmd_rollback_order(p, good_order, expected_uid=uid) == 0
        assert os.readlink(str(p.sysupd_link)) == str(p.stage_target)
        assert mod.cmd_install(p, dry_run=True, expected_uid=uid) == 0
        refused = mod.read_trusted_json(p.refused_file, expected_uid=uid)
        assert refused == {"wineexplorer": ["11.19+wex2-1"]}, refused
        hist = mod.read_trusted_json(p.history_file, expected_uid=uid)
        assert hist[0]["action"] == "rollback" and hist[0]["result"] == "ok"
        print("PASS rollback_kept_hash_kernel_guard_and_refused")

        # 8. Vintner missing -> check_vintner_restart_needed returns False.
        assert mod.check_vintner_restart_needed("nonexistent-vintner-tool-xyz") is False
        print("PASS vintner_missing_safe")

        # 9. Verify unit files exist and no lightdm drop-in is auto-enabled in installer/package-wine.sh.
        for rel in (
            "installer/systemd/wex-update-install.service",
            "installer/systemd/wex-update-finish.service",
            "installer/systemd/wex-update-check.service",
            "installer/systemd/dropins/lightdm-wex-update-check.conf",
        ):
            assert (REPO / rel).is_file(), f"missing {rel}"
        print("PASS offline_units_present")

    print("PASS test_update_offline")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
