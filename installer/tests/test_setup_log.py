#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
"""What a program writes that text Setup runs goes to Setup's log, not over the screen. Needs a C compiler and the libraries of
text Setup; no root, disk or VM. The screen is a pseudo terminal."""
import os
from pathlib import Path
import pty
import shutil
import subprocess
import tempfile
import unittest

SOURCE = Path(__file__).resolve().parents[1] / "textsetup"

# ui.c as Setup uses it, with a noisy program
SCREEN = r"""
#include "textsetup.h"
int main(void) {
    ui_init();
    ui_draw_status("STATUS LINE");
    int status = system("echo NOISE; echo ERROR NOISE >&2; timeout 3 cat && readlink /proc/self/fd/0");
    ui_draw_status("ANOTHER");
    if (ui_getch() != 'x') status = 1;   /* the key was typed while the program ran */
    ui_shutdown();
    return status;
}
"""

# the log: argv[1] in the live system, argv[2] on the partition
LOG = r"""
#include "setuplog.h"
#include <stdlib.h>
#include <string.h>
int main(int argc, char **argv) {
    FILE *screen, *keys;
    (void)argc;
    setup_log_begin(argv[1], &screen, &keys);
    if (setup_run("First step", "echo first; echo wrong >&2")) return 3;
    setup_log_continue_in(argv[2]);
    /* nothing of the terminal is open in it */
    if (setup_run("Second step", "readlink /proc/self/fd/* | grep -c /dev/pts; exit 7") != 7) return 4;
    setup_log_continue_in(NULL);
    if (!system("readlink /proc/$PPID/fd/* | grep -q target.log")) return 5;
    setup_log("afterwards");
    fputs("SCREEN", screen);
    fflush(screen);
    return 0;
}
"""

# screens.c's start-up step
STEP = r"""
#include "textsetup.h"
static void show(const char *text) { fprintf(stderr, "[%s]", text); }
#define ui_draw_status show
#include "screens.c"
int main(void) {
    static SetupState state;
    strcpy(state.boot_storage_part, "/dev/null");
    return install_vintner(&state) ? 0 : 1;
}
"""


def on_a_terminal(command):
    """Runs command with a pseudo terminal, on which x is typed at once; returns the exit status and what the terminal got."""
    pid, terminal = pty.fork()
    if pid == 0:
        os.environ["TERM"] = "linux"
        os.execv(command[0], command)
    os.write(terminal, b"x")
    got = b""
    while True:
        try:
            data = os.read(terminal, 65536)
        except OSError:
            break
        if not data:
            break
        got += data
    os.close(terminal)
    return os.waitstatus_to_exitcode(os.waitpid(pid, 0)[1]), got.decode(errors="replace")


@unittest.skipUnless(shutil.which("gcc") and shutil.which("pkg-config")
                     and not subprocess.run(["pkg-config", "--exists", "ncursesw", "fdisk", "blkid"]).returncode,
                     "requires gcc and the libraries of text Setup")
class SetupLogTests(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory(prefix="wex-setuplog-")
        self.addCleanup(folder.cleanup)
        self.dir = Path(folder.name)

    def build(self, text, *sources, defines=()):
        flags = subprocess.run(["pkg-config", "--cflags", "--libs", "ncursesw", "fdisk", "blkid"], capture_output=True, text=True, check=True)
        (self.dir / "driver.c").write_text(text)
        files = [str(SOURCE / name) for name in sources if (SOURCE / name).exists()]
        subprocess.run(["gcc", "-w", "-std=gnu11", "-D_GNU_SOURCE", *defines, "-I", str(SOURCE), str(self.dir / "driver.c"), *files,
                        "-o", str(self.dir / "driver"), *flags.stdout.split()], check=True)
        return str(self.dir / "driver")

    def test_nothing_runs_over_the_screen(self):
        """And no program takes the keys: they are still there for Setup."""
        log = self.dir / "run.log"
        status, screen = on_a_terminal([self.build(SCREEN, "ui.c", "setuplog.c", defines=[f'-DSETUP_LOG_RUN="{log}"'])])
        self.assertEqual(status, 0)
        self.assertIn("STATUS LINE", screen)
        self.assertIn("ANOTHER", screen)
        self.assertNotIn("NOISE", screen)
        self.assertEqual(log.read_text(), "NOISE\nERROR NOISE\n/dev/null\n")

    def test_the_log_moves_to_the_new_system(self):
        first, second = self.dir / "run.log", self.dir / "target.log"
        second.write_text("of before\n")
        status, screen = on_a_terminal([self.build(LOG, "setuplog.c"), str(first), str(second)])
        self.assertEqual((status, screen.lstrip("x")), (0, "SCREEN"))   # the terminal shows the key
        lines = [line[20:] if line[:2] == "20" else line for line in second.read_text().splitlines()]   # without the time
        self.assertEqual(lines, ["of before", "First step", "first", "wrong", "Second step", "0", "Setup: warning: Second step failed (status 7)"])
        self.assertTrue(first.read_text().endswith("afterwards\n"))

    def test_status_lines_of_the_start_up_step(self):
        """Each line of the step's descriptor 3 becomes the status line; the end of the step ends the wait, also while something it
        left behind still has the descriptor."""
        step = self.dir / "step"
        for code in (0, 1):
            step.write_text('#!/bin/sh\n[ "$WEX_SETUP_STATUS_FD" = 3 ] || exit 9\necho one >&3\nsleep 0.5\n'
                            f'printf "two\\nth" >&3; sleep 0.3; echo ree >&3\nsleep 0.5\nsleep 20 &\nexit {code}\n')
            step.chmod(0o755)
            driver = self.build(STEP, "copydirs.c", "liveuser.c", "previous.c", "secureboot.c", "setuplog.c", "ui.c", defines=[f'-DVINTNER_STEP="{step}"'])
            with open(self.dir / "err", "w") as err:
                result = subprocess.run([driver], stderr=err, timeout=10)
            self.assertEqual((result.returncode, (self.dir / "err").read_text()), (code, "[one][two][three]"))


if __name__ == "__main__":
    unittest.main()
