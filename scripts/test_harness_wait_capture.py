#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
"""Tests for wait-timeout capture helpers in scripts/test_sysrun_server.sh."""

import os
from pathlib import Path
import shutil
import signal
import socket
import subprocess
import tempfile
import time
import unittest


SUITE = Path(__file__).resolve().parent / "test_sysrun_server.sh"


def extract_function(name):
    lines = SUITE.read_text(encoding="utf-8").splitlines()
    start = None
    for idx, line in enumerate(lines):
        if line.startswith(f"{name}()"):
            start = idx
            break
    if start is None:
        raise AssertionError(f"function {name} not found in {SUITE}")
    for idx in range(start + 1, len(lines)):
        if lines[idx] == "}":
            return "\n".join(lines[start:idx + 1]) + "\n"
    raise AssertionError(f"closing brace for {name} not found in {SUITE}")


def write_exec(path, content):
    path.write_text(content, encoding="utf-8")
    path.chmod(0o755)


class TestHarnessWaitCapture(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory(prefix="wait-capture-test-")
        self.root = Path(self.tmp.name)
        self.prefix = self.root / "prefix"
        self.prefix.mkdir()
        self.stub_bin = self.root / "bin"
        self.stub_bin.mkdir()
        self.func_file = self.root / "funcs.sh"
        self.func_file.write_text(
            extract_function("sec_wait_capture") + "\n" + extract_function("el_up"),
            encoding="utf-8",
        )
        self.holder = None

    def tearDown(self):
        if self.holder is not None:
            self.holder.kill()
            self.holder.wait(timeout=5)
        self.tmp.cleanup()

    def run_capture(self, args, env_extra=None, prepend_stub=False, timeout=20):
        env = os.environ.copy()
        if prepend_stub:
            env["PATH"] = f"{self.stub_bin}:{env.get('PATH', '')}"
        if env_extra:
            env.update(env_extra)
        script = self.root / "run.sh"
        script.write_text(
            "#!/bin/bash\nset -euo pipefail\n"
            f"source {self.func_file!s}\n"
            'sec_wait_capture "$@"\n',
            encoding="utf-8",
        )
        t0 = time.monotonic()
        proc = subprocess.run(
            ["bash", str(script), *args],
            env=env,
            capture_output=True,
            text=True,
            timeout=timeout,
            check=False,
        )
        return proc, time.monotonic() - t0

    def start_sleeper(self):
        self.holder = subprocess.Popen(["/bin/sleep", "60"])
        return self.holder

    def test_timeout_capture_contents_and_no_env_leak(self):
        holder = self.start_sleeper()
        log = self.root / "server.log"
        log.write_text("line-one\nline-two\n", encoding="utf-8")
        empty_log = self.root / "empty.log"
        empty_log.write_text("", encoding="utf-8")
        absent_log = self.root / "absent.log"

        proc, elapsed = self.run_capture(
            [
                "stub_wait", "root", "2 s (limit 2 s)",
                "WinSta0 holder (stub)", f"sdprobe:{holder.pid}",
                str(self.prefix), str(log), str(empty_log), str(absent_log), "/dev/null",
            ],
            env_extra={"WEX_SECRET_CANARY": "do-not-leak-token-value"},
        )
        self.assertEqual(proc.returncode, 0, proc.stderr)
        self.assertEqual(proc.stdout, "")
        out = proc.stderr
        self.assertLess(elapsed, 5)
        self.assertIn("timed out after 2 s (limit 2 s); waited for: WinSta0 holder (stub)", out)
        self.assertIn(f"holder sdprobe (pid {holder.pid}): present (State:", out)
        self.assertIn("PID", out)
        self.assertIn("PPID", out)
        self.assertIn("STARTED", out)
        self.assertIn("ELAPSED", out)
        self.assertIn("STAT", out)
        self.assertIn("WCHAN", out)
        self.assertIn("COMMAND", out)
        self.assertIn("sleep 60", out)
        self.assertIn(f"wineserver socket (prefix {self.prefix}): absent", out)
        self.assertIn("--- host load and pressure:", out)
        self.assertIn("/proc/loadavg:", out)
        self.assertIn("/proc/pressure/cpu:", out)
        self.assertIn("/proc/pressure/io:", out)
        self.assertIn("/proc/pressure/memory:", out)
        self.assertIn("line-two", out)
        self.assertIn(f"log {empty_log}: (empty)", out)
        self.assertIn(f"log {absent_log}: (absent)", out)
        self.assertIn("log: /dev/null (discarded)", out)
        self.assertNotIn("WEX_SECRET_CANARY", out)
        self.assertNotIn("do-not-leak-token-value", out)

    def test_socket_present_and_gone_holder(self):
        fake_uid = None
        for candidate in range(64900, 64950):
            if not Path(f"/tmp/.wine-{candidate}").exists():
                fake_uid = candidate
                break
        if fake_uid is None:
            self.skipTest("no unused /tmp/.wine-<uid> slot found")

        wine_dir = Path(f"/tmp/.wine-{fake_uid}")
        st = os.stat(self.prefix)
        srv_dir = wine_dir / f"server-{st.st_dev:x}-{st.st_ino:x}"
        srv_dir.mkdir(parents=True)
        sock_path = srv_dir / "socket"
        sock = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        try:
            sock.bind(str(sock_path))
            write_exec(self.stub_bin / "id", f"#!/bin/bash\necho {fake_uid}\n")
            gone = subprocess.Popen(["/bin/true"])
            gone.wait(timeout=5)
            proc, _ = self.run_capture(
                ["sock_wait", "fakeuser", "1 s (limit 1 s)", "socket check",
                 f"probe:{gone.pid}", str(self.prefix)],
                prepend_stub=True,
            )
            self.assertEqual(proc.returncode, 0, proc.stderr)
            self.assertIn(f"holder probe (pid {gone.pid}): gone", proc.stderr)
            self.assertIn(f"wineserver socket (prefix {self.prefix}): present ({sock_path})", proc.stderr)
            self.assertIn(f"socket present: {sock_path}", proc.stderr)
        finally:
            sock.close()
            shutil.rmtree(wine_dir, ignore_errors=True)

    def test_hanging_ps_stub_times_out(self):
        holder = self.start_sleeper()
        log = self.root / "after.log"
        log.write_text("still-captured\n", encoding="utf-8")
        write_exec(self.stub_bin / "ps", "#!/bin/bash\nexec /bin/sleep 60\n")

        proc, elapsed = self.run_capture(
            ["hang_ps", "root", "1 s (limit 1 s)", "holder", f"sdprobe:{holder.pid}",
             str(self.prefix), str(log)],
            prepend_stub=True,
        )
        self.assertEqual(proc.returncode, 0, proc.stderr)
        self.assertLess(elapsed, 15, proc.stderr)
        self.assertIn("(ps timed out, rc 124)", proc.stderr)
        self.assertIn("/proc/loadavg:", proc.stderr)
        self.assertIn("still-captured", proc.stderr)

    def test_hanging_stat_and_tail_stubs_time_out(self):
        write_exec(self.stub_bin / "stat", "#!/bin/bash\nexec /bin/sleep 60\n")
        write_exec(self.stub_bin / "tail", "#!/bin/bash\nexec /bin/sleep 60\n")
        log = self.root / "hang.log"
        log.write_text("unreadable\n", encoding="utf-8")

        proc, elapsed = self.run_capture(
            ["hang_fs", "root", "1 s (limit 1 s)", "holder", "-", str(self.prefix), str(log)],
            prepend_stub=True,
        )
        self.assertEqual(proc.returncode, 0, proc.stderr)
        self.assertLess(elapsed, 15, proc.stderr)
        self.assertIn("stat failed", proc.stderr)
        self.assertIn("/proc/loadavg:", proc.stderr)

    def test_large_log_is_bounded(self):
        log = self.root / "big.log"
        lines = [f"entry-{i:04d}" for i in range(1, 200)]
        lines.append("X" * 10000)
        log.write_text("\n".join(lines) + "\n", encoding="utf-8")

        proc, _ = self.run_capture(
            ["big_log", "root", "1 s (limit 1 s)", "holder", "-", str(self.prefix), str(log)]
        )
        self.assertEqual(proc.returncode, 0, proc.stderr)
        out = proc.stderr
        self.assertNotIn("entry-0001", out)
        self.assertIn("entry-0199", out)
        tail_section = out.split(f"--- log {log} (last 40 lines):\n", 1)[1].splitlines()
        self.assertLessEqual(len(tail_section), 40)
        self.assertTrue(all(len(line) <= 200 for line in tail_section))

        huge_line = self.root / "huge_line.log"
        huge_line.write_text("Y" * 50000 + "\n", encoding="utf-8")
        proc2, _ = self.run_capture(
            ["huge_line", "root", "1 s (limit 1 s)", "holder", "-", str(self.prefix), str(huge_line)]
        )
        self.assertEqual(proc2.returncode, 0, proc2.stderr)
        huge_tail = proc2.stderr.split(f"--- log {huge_line} (last 40 lines):\n", 1)[1].splitlines()
        self.assertEqual(len(huge_tail), 1)
        self.assertEqual(len(huge_tail[0]), 200)

    def test_el_up_timeout_and_success(self):
        real_sleep = shutil.which("sleep") or "/bin/sleep"
        write_exec(self.stub_bin / "sleep", "#!/bin/bash\nexit 0\n")
        el_log = self.root / "el.log"
        el_log.write_text("wineboot: simulated stage\n", encoding="utf-8")
        (self.root / "probes").mkdir(exist_ok=True)
        script = self.root / "el_up_test.sh"
        script.write_text(
            "#!/bin/bash\nset -euo pipefail\n"
            f"ROOT={self.root!s}\n"
            f"WEX_EL_LOG={el_log!s}\n"
            f"source {self.func_file!s}\n"
            "fail() { echo \"FAIL: $*\" >&2; exit 1; }\n"
            f"probe() {{ exec {real_sleep} 60; }}\n"
            'if [ "$MODE" = ready ]; then\n'
            '  wine_as() { echo "hold=ready"; }\n'
            "else\n"
            f'  wine_as() {{ exec {real_sleep} 60; }}\n'
            "fi\n"
            "el_up root\n",
            encoding="utf-8",
        )
        env = os.environ.copy()
        env["PATH"] = f"{self.stub_bin}:{env.get('PATH', '')}"

        def run_pg(mode, timeout):
            run_env = env.copy()
            run_env["MODE"] = mode
            proc = subprocess.Popen(
                ["bash", str(script)],
                env=run_env,
                stdout=subprocess.PIPE,
                stderr=subprocess.PIPE,
                text=True,
                start_new_session=True,
            )
            try:
                stdout, stderr = proc.communicate(timeout=timeout)
                return proc.returncode, stdout, stderr
            finally:
                try:
                    os.killpg(proc.pid, signal.SIGKILL)
                except ProcessLookupError:
                    pass
                proc.wait(timeout=5)

        rc, stdout, stderr = run_pg("ready", 15)
        self.assertEqual(rc, 0, stderr)
        self.assertEqual(stdout, "")
        self.assertEqual(stderr, "")

        rc, stdout, stderr = run_pg("timeout", 20)
        self.assertEqual(rc, 1)
        self.assertIn("--- el_up root: timed out after", stderr)
        self.assertIn("wineboot: simulated stage", stderr)
        self.assertIn("FAIL: el_up root: the WinSta0 holder did not get ready in 60 s", stderr)


if __name__ == "__main__":
    unittest.main()
