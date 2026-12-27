#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
"""Tests for text-mode Setup Secure Boot support (no ISO build or VM required).

Run on Linux: python3 scripts/test_secureboot.py
"""

import os
from pathlib import Path
import re
import shutil
import stat
import subprocess
import tempfile
import unittest

REPO_ROOT = Path(__file__).resolve().parent.parent
TEXTSETUP = REPO_ROOT / "installer" / "textsetup"
SECUREBOOT_H = TEXTSETUP / "secureboot.h"
SECUREBOOT_C = TEXTSETUP / "secureboot.c"
INSTALL_VINTNER = TEXTSETUP / "install-vintner.sh"
SCREENS_C = TEXTSETUP / "screens.c"
MAIN_C = TEXTSETUP / "main.c"
UNATTEND_EXAMPLE = REPO_ROOT / "installer" / "setupinfs" / "unattend.sif.example"
SB_VM_TEST = REPO_ROOT / "installer" / "tests" / "secureboot-install.sh"
SB_C_TEST = REPO_ROOT / "installer" / "tests" / "test_secureboot_c.c"
VMTEST = REPO_ROOT / "scripts" / "vmtest.py"


class TestSecureBootSource(unittest.TestCase):
    def test_password_alphabet_and_length(self):
        header = SECUREBOOT_H.read_text(encoding="utf-8")
        len_match = re.search(r"#define\s+WEX_MOK_PASSWORD_LEN\s+(\d+)", header)
        self.assertIsNotNone(len_match)
        self.assertEqual(int(len_match.group(1)), 8)

        alpha_match = re.search(r'#define\s+WEX_MOK_PASSWORD_ALPHABET\s+"([^"]+)"', header)
        self.assertIsNotNone(alpha_match)
        alpha = alpha_match.group(1)
        expected = "".join(c for c in "abcdefghijklmnopqrstuvwxyz" if c not in "loiamqwyzuv") + "23456789"
        self.assertEqual(set(alpha), set(expected))
        self.assertEqual(len(alpha), len(expected))
        for forbidden in ("l", "o", "i", "0", "1", " ", "a", "m", "q", "w", "y", "z", "u", "v"):
            self.assertNotIn(forbidden, alpha)

        source = SECUREBOOT_C.read_text(encoding="utf-8")
        self.assertIn("256U - (256U % (unsigned int)alpha_len)", source)
        self.assertIn("/dev/urandom", source)

    def test_efivar_path(self):
        header = SECUREBOOT_H.read_text(encoding="utf-8")
        self.assertIn(
            "/sys/firmware/efi/efivars/SecureBoot-8be4df61-93ca-11d2-aa0d-00e098032b8c",
            header,
        )

    def test_script_never_exposes_password_content(self):
        script = INSTALL_VINTNER.read_text(encoding="utf-8")
        self.assertIn("MOK_PW_FILE=${7:-}", script)
        self.assertIn("--secure-boot B --mok-password-file", script)
        # Never read the password file's contents in the script.
        for pattern in (
            r"\bcat\b[^\n]*MOK_PW",
            r"\bhead\b[^\n]*MOK_PW",
            r"\btail\b[^\n]*MOK_PW",
            r"\bread\b[^\n]*MOK_PW",
            r"\$\(<[^\n]*MOK_PW",
            r"\bexport\b[^\n]*MOK_PW",
        ):
            self.assertIsNone(re.search(pattern, script), f"unexpected password access matching {pattern}")
        # Checks both sbsign and sbverify inside the target chroot via sh -c command -v.
        self.assertIn("for sbtool in sbsign sbverify; do", script)
        self.assertIn("command -v", script)

    def test_c_caller_uses_execv_and_cleanup(self):
        screens = SCREENS_C.read_text(encoding="utf-8")
        self.assertIn('wex_mok_password_create_temp("/run",', screens)
        self.assertIn("execv(VINTNER_STEP, argv)", screens)
        self.assertIn("unlink(active_mok_pw_file)", screens)
        self.assertIn("atexit(cleanup_mok_pw_file)", screens)
        self.assertIn("wex_last_meaningful_lines(", screens)
        self.assertIn("STAGE_SECUREBOOT", screens)

    def test_unattend_key(self):
        example = UNATTEND_EXAMPLE.read_text(encoding="utf-8")
        self.assertIn("[Unattended]", example)
        self.assertIn("MokPassword", example)

        main_src = MAIN_C.read_text(encoding="utf-8")
        self.assertIn('strcasecmp(k, "MokPassword") == 0', main_src)
        self.assertIn("wex_mok_password_valid(", main_src)
        self.assertIn("wex_secure_zero(state.mok_password", main_src)

    def test_syntax(self):
        if shutil.which("sh"):
            res = subprocess.run(["sh", "-n", str(INSTALL_VINTNER)], capture_output=True, text=True)
            self.assertEqual(res.returncode, 0, res.stderr)
        if shutil.which("bash"):
            res = subprocess.run(["bash", "-n", str(SB_VM_TEST)], capture_output=True, text=True)
            self.assertEqual(res.returncode, 0, res.stderr)
        compile(VMTEST.read_text(encoding="utf-8"), str(VMTEST), "exec")
        self.assertIn("--efi-secure", VMTEST.read_text(encoding="utf-8"))
        self.assertIn("OVMF_CODE_4M.ms.fd", VMTEST.read_text(encoding="utf-8"))
        self.assertIn("OVMF_VARS_4M.ms.fd", VMTEST.read_text(encoding="utf-8"))
        self.assertIn("q35,smm=on", VMTEST.read_text(encoding="utf-8"))
        self.assertIn("driver=cfi.pflash01,property=secure,value=on", VMTEST.read_text(encoding="utf-8"))


class TestInstallVintnerMock(unittest.TestCase):
    def _run_step(self, *, esp="/dev/sda2", bios="/dev/sda1", pw_file="", missing_tool="", said=None):
        with tempfile.TemporaryDirectory(prefix="wex-vintner-mock-") as td:
            root = Path(td)
            target = root / "target"
            target_run = target / "run"
            debs = root / "debs"
            bin_dir = root / "bin"
            log_calls = root / "calls.log"
            for d in (target, target_run, debs, bin_dir, target / "etc/kernel"):
                d.mkdir(parents=True, exist_ok=True)
            (debs / "vintner-core_1.0_amd64.deb").write_bytes(b"")
            (debs / "vintner-platform_1.0_amd64.deb").write_bytes(b"")

            def fake_cmd(name, body):
                p = bin_dir / name
                p.write_text("#!/bin/sh\n" + body + "\n", encoding="utf-8")
                p.chmod(0o755)

            fake_cmd("blkid", 'echo "uuid-$(basename "$5")"')
            fake_cmd("mount", "exit 0")
            fake_cmd("umount", "exit 0")
            fake_cmd("mountpoint", "exit 1")
            fake_cmd("dpkg-deb", "exit 0")
            fake_cmd(
                "chroot",
                f'''shift
# strip /usr/bin/env PATH=... LC_ALL=... DEBIAN_FRONTEND=...
while [ "$#" -gt 0 ]; do
    case "$1" in
        /usr/bin/env|*=*) shift ;;
        *) break ;;
    esac
done
echo "CMD: $*" >> "{log_calls}"
[ ! -e /proc/$$/fd/3 ] || echo "STATUS PIPE OPEN" >> "{log_calls}"
if [ "$1" = "/bin/sh" ] && [ "$2" = "-c" ]; then
    tool="$5"
    if [ -n "{missing_tool}" ] && [ "$tool" = "{missing_tool}" ]; then
        exit 1
    fi
    exit 0
fi
exit 0''',
            )

            env = os.environ.copy()
            env["PATH"] = f"{bin_dir}:{env.get('PATH', '')}"
            env["WEX_VINTNER_DEBS"] = str(debs)

            secret = "k7m9p2r4"
            args = [str(INSTALL_VINTNER), str(target), "/dev/sda", "/dev/sda4", "/dev/sda3", esp, bios]
            if pw_file == "CREATE":
                pw = target_run / "wex-mok-test01"
                pw.write_text(secret, encoding="ascii")
                pw.chmod(0o600)
                args.append(str(pw))
            elif pw_file:
                args.append(pw_file)

            command = ["sh", *args]
            if said is not None:   # textsetup's pipe, a file here
                env["WEX_SETUP_STATUS_FD"] = "3"
                command = ["sh", "-c", 'exec 3>"$0"; exec "$@"', str(root / "said"), *command]
            res = subprocess.run(command, env=env, capture_output=True, text=True)
            if said is not None:
                said += (root / "said").read_text(encoding="utf-8").splitlines()
            vintner_log = (target / "var/log/vintner-install.log").read_text(encoding="utf-8") if (
                target / "var/log/vintner-install.log"
            ).exists() else ""
            calls = log_calls.read_text(encoding="utf-8") if log_calls.exists() else ""
            return res, vintner_log, calls, secret

    @unittest.skipUnless(shutil.which("sh"), "requires POSIX sh")
    def test_secure_boot_both_firmware(self):
        res, log, calls, secret = self._run_step(esp="/dev/sda2", bios="/dev/sda1", pw_file="CREATE")
        self.assertEqual(res.returncode, 0, log)
        self.assertIn("--firmware both", calls)
        self.assertIn("--secure-boot B --mok-password-file /run/wex-mok-test01", calls)
        self.assertNotIn(secret, calls)
        self.assertNotIn(secret, log)

    @unittest.skipUnless(shutil.which("sh"), "requires POSIX sh")
    def test_without_password_file_unchanged(self):
        res, log, calls, _ = self._run_step(esp="/dev/sda2", bios="/dev/sda1", pw_file="")
        self.assertEqual(res.returncode, 0, log)
        self.assertNotIn("--secure-boot", calls)
        self.assertNotIn("--mok-password-file", calls)

    @unittest.skipUnless(shutil.which("sh"), "requires POSIX sh")
    def test_says_what_it_does(self):
        """A line for each part, for Setup's status line (80 columns), none of the programs' output, and no program gets the pipe."""
        said = []
        res, log, calls, _ = self._run_step(said=said)
        self.assertEqual(res.returncode, 0, log)
        self.assertEqual(said, ["Setup is installing the start-up files...", "Setup is making the start-up files for this computer...",
                                "Setup is installing the boot loader...", "Setup is completing the start-up files..."])
        self.assertLess(max(map(len, said)), 79)
        for line in said:
            self.assertIn(line, log)
        self.assertNotIn("STATUS PIPE OPEN", calls)

    @unittest.skipUnless(shutil.which("sh"), "requires POSIX sh")
    def test_missing_sbsign_fails_clearly(self):
        res, log, _, secret = self._run_step(esp="/dev/sda2", bios="/dev/sda1", pw_file="CREATE", missing_tool="sbsign")
        self.assertNotEqual(res.returncode, 0)
        self.assertIn("sbsign is missing in target", log)
        self.assertNotIn(secret, log)

    @unittest.skipUnless(shutil.which("sh"), "requires POSIX sh")
    def test_missing_sbverify_fails_clearly(self):
        res, log, _, secret = self._run_step(esp="/dev/sda2", bios="/dev/sda1", pw_file="CREATE", missing_tool="sbverify")
        self.assertNotEqual(res.returncode, 0)
        self.assertIn("sbverify is missing in target", log)
        self.assertNotIn(secret, log)


class TestSecureBootCHelper(unittest.TestCase):
    @unittest.skipUnless(shutil.which("cc") or shutil.which("gcc"), "requires host C compiler")
    def test_c_helper(self):
        cc = shutil.which("cc") or shutil.which("gcc")
        with tempfile.TemporaryDirectory(prefix="wex-sb-c-") as td:
            binary = Path(td) / "test_secureboot_c"
            subprocess.run(
                [cc, "-Wall", "-Wextra", "-Werror", "-I", str(TEXTSETUP),
                 str(SECUREBOOT_C), str(SB_C_TEST), "-o", str(binary)],
                check=True,
            )
            res = subprocess.run([str(binary)], capture_output=True, text=True)
            self.assertEqual(res.returncode, 0, res.stdout + res.stderr)


if __name__ == "__main__":
    unittest.main()
