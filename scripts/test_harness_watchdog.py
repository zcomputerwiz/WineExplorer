#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
"""Tests for the batch harness stall watchdog."""

import os
from pathlib import Path
import signal
import subprocess
import tempfile
import time
import unittest


WATCHDOG = Path(__file__).resolve().parent / "lab" / "harness-watchdog.sh"
HARNESS = """#!/bin/bash
set -u
(while :; do echo sample >> "$H/load.log"; sleep 1; done) &
sampler=$!
case $MODE in
    changing) (while :; do echo working >> "$LOG"; sleep 0.4; done) & ;;
    idle) sleep 1000 & ;;
    cpu) yes > /dev/null & ;;
    bursts) (while :; do timeout 0.15 yes > /dev/null; done) & ;;
esac
bash "$WATCHDOG" "$$" "$sampler" "$TAG" "$H" &
echo "$!" > "$WATCHDOG_PID"
wait
"""


class TestHarnessWatchdog(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory(prefix="watchdog-test-")
        self.root = Path(self.tmp.name)
        self.tag = "test-run"
        self.h = self.root / "wex-batch" / (self.tag + "-harness")
        self.h.mkdir(parents=True)
        (self.h / "step").write_text("modules", encoding="utf-8")
        self.log = self.root / "wex-batch" / (self.tag + ".log")
        self.log.write_text("first\nsecond\n", encoding="utf-8")
        self.output_path = self.root / "output"
        self.output = self.output_path.open("w+", encoding="utf-8")
        self.pid_path = self.root / "watchdog.pid"
        self.fixture = self.root / "harness.sh"
        self.fixture.write_text(HARNESS, encoding="utf-8")
        self.process = None

    def tearDown(self):
        if self.process is not None:
            try:
                os.killpg(self.process.pid, signal.SIGKILL)
            except ProcessLookupError:
                pass
            self.process.wait(timeout=5)
        self.output.close()
        self.tmp.cleanup()

    def start(self, mode, idle=3, quiet=20, monitored_output=False):
        if monitored_output:
            self.output.close()
            self.output_path = self.h.parent / (self.tag + "-stdout.log")
            self.output = self.output_path.open("w+", encoding="utf-8")
        env = os.environ.copy()
        env.update({
            "MODE": mode,
            "H": str(self.h),
            "TAG": self.tag,
            "LOG": str(self.log),
            "WATCHDOG": str(WATCHDOG),
            "WATCHDOG_PID": str(self.pid_path),
            "WEX_HARNESS_STALL_IDLE": str(idle),
            "WEX_HARNESS_STALL_QUIET": str(quiet),
        })
        self.process = subprocess.Popen(
            ["bash", str(self.fixture)], env=env, stdout=self.output,
            stderr=subprocess.STDOUT, start_new_session=True,
        )
        self.wait_for(lambda: self.pid_path.exists(), 3)

    def text(self):
        return self.output_path.read_text(encoding="utf-8")

    def wait_for(self, condition, timeout):
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            if condition():
                return
            time.sleep(0.1)
        self.fail(f"condition not met within {timeout}s; output: {self.text()}")

    def test_only_sampler_is_not_a_worker(self):
        (self.h / "newer-image.png").write_bytes(b"not a log")
        self.start("none")
        self.wait_for(lambda: "STALL test-run: no worker" in self.text(), 7)
        # the report is written line by line; the kept copy is made when it is complete (b1258r3, load 20)
        self.wait_for(lambda: (self.root / "wex-batch" / "keep-test-run" / "stall.txt").exists(), 15)
        self.assertIn("PID PPID STATE WCHAN ELAPSED COMMAND", self.text())
        self.assertIn("sleep 1", self.text())
        self.assertIn("step modules", self.text())
        self.assertIn("second", self.text())
        self.wait_for(lambda: (self.root / "wex-batch" / "keep-test-run" / "stall.txt").exists(), 3)
        self.assertEqual((self.h / "stall.txt").read_text(), self.text())

    def test_changing_log_prevents_stall(self):
        self.start("changing", idle=2, quiet=3)
        time.sleep(5)
        self.assertNotIn("STALL ", self.text())

    def test_idle_child_reports_no_progress_not_early(self):
        self.start("idle", idle=2, quiet=4)
        time.sleep(2)
        self.assertNotIn("STALL ", self.text())
        self.wait_for(lambda: "STALL test-run: no progress" in self.text(), 6)
        self.assertNotIn("no worker", self.text())

    def test_worker_cpu_progress_prevents_stall(self):
        self.start("cpu", idle=2, quiet=3)
        time.sleep(5)
        self.assertNotIn("STALL ", self.text())

    def test_short_lived_cpu_workers_prevent_stall(self):
        self.start("bursts", idle=2, quiet=3)
        time.sleep(5)
        self.assertNotIn("STALL ", self.text())

    def test_watchdog_exits_when_harness_exits(self):
        self.start("idle", idle=2, quiet=4)
        pid = int(self.pid_path.read_text())
        self.process.terminate()
        self.process.wait(timeout=3)

        def stopped():
            try:
                stat = Path(f"/proc/{pid}/stat").read_text()
            except FileNotFoundError:
                return True
            return stat[stat.rfind(")") + 2:].startswith("Z")

        self.wait_for(stopped, 4)

    def test_episode_is_reported_once_and_progress_rearms_it(self):
        self.start("idle", idle=2, quiet=3, monitored_output=True)
        self.wait_for(lambda: self.text().count("STALL test-run:") == 1, 7)
        time.sleep(3)
        self.assertEqual(self.text().count("STALL test-run:"), 1)
        self.log.write_text("progress resumed\n", encoding="utf-8")
        self.wait_for(lambda: self.text().count("STALL test-run:") == 2, 7)
        time.sleep(2)
        self.assertEqual(self.text().count("STALL test-run:"), 2)


if __name__ == "__main__":
    unittest.main()
