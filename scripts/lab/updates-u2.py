#!/usr/bin/python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
"""Stage U2 with real starts (docs/UPDATES_DESIGN.md sections 5, 8 and 9).

Every case gets a copy of a small Debian system in which systemd really starts (systemd-nspawn --boot, not registered at the
host, no network), with tiny packages under our names, throwaway keys and the units, programs and drop-ins of this branch.
Session 0, the machine's step and LightDM are stand-ins that write down when they ran and with which versions; the units of
session 0 are the real ones with another program in them. A power cut is SIGKILL for the whole container.

  sudo python3 scripts/lab/updates-u2.py [--keep] [--only CASE,...] [--code DIR] [--base DIR] [--work DIR]

--code takes the programs and units under test from another checkout: that is how a case is shown to fail without a change.
Nothing of the host's apt, dpkg, systemd or polkit is touched. Needs mmdebstrap (only for the first run), systemd-container,
gpg, dpkg-deb, gcc, libsystemd-dev, reprepro.
"""

from __future__ import annotations

import argparse
import datetime
import json
import os
from pathlib import Path
import pty
import re
import select
import shutil
import signal
import socket
import subprocess
import sys
import tempfile
import time

HERE = Path(__file__).resolve().parents[2]
MACHINE_ID = "1" * 32
MAX_STARTS = 6              # of one case: more is a loop
START_LIMIT_S = 100         # of one start
UP, DOWN, ENTER = "\x1b[A", "\x1b[B", "\r"
STATE = "var/lib/wineexplorer/update"
LAB = "var/log/wexlab"
PASSWORD = "lab"            # of the throwaway account in the container


def version(n: int) -> str:
    return f"11.19+wex2026122500000{n}-1"


def vintner(n: int) -> str:
    return f"0.{n}.0"


def short(text: str) -> str:
    """V2 for 11.19+wex20261225000002-1."""
    for n in range(1, 6):
        if text == version(n):
            return f"V{n}"
    return text


def run(*command: object, check: bool = True, **kwargs) -> subprocess.CompletedProcess:
    res = subprocess.run([str(c) for c in command], text=True, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                         stderr=subprocess.STDOUT, check=False, **kwargs)
    if check and res.returncode != 0:
        raise RuntimeError(f"{' '.join(str(c) for c in command)} ended with {res.returncode}:\n{res.stdout}")
    return res


POSTINST = """#!/bin/sh
set -e
me="@PKG@-@N@"
lab=/etc/wexlab
[ "$1" = configure ] || exit 0
echo "$me" >> /var/log/wexlab/postinst
if [ -e $lab/slow-postinst-$me ]; then echo "POSTINST-$me" > /var/log/wexlab/stage; sleep 6; fi
if [ -e $lab/fail-postinst-$me ]; then echo "$me fails on purpose" >&2; exit 1; fi
case @PKG@ in wineexplorer|wineexplorer-session) ;; *) exit 0 ;; esac
# as installer/package-wine.sh
if [ -d /var/lib/wineexplorer/machine/drive_c/windows/system32 ] && [ -x /usr/local/bin/wex-setup-machine.sh ]; then
    if [ -e /run/wineexplorer-update-offline ]; then
        mkdir -p /var/lib/wineexplorer/update
        touch /var/lib/wineexplorer/update/machine-setup-needed
    else
        /usr/local/bin/wex-setup-machine.sh --update
    fi
fi
exit 0
"""

PREINST = """#!/bin/sh
if [ -e /etc/wexlab/slow-preinst-@PKG@-@N@ ]; then echo "PREINST-@PKG@-@N@" > /var/log/wexlab/stage; sleep 6; fi
exit 0
"""

# the machine's step: needs session 0 as the real one does, and restarts it
SETUP = """#!/bin/sh
lab=/etc/wexlab
if ! systemctl is-active --quiet wex-session0.service; then
    echo "SETUP-WITHOUT-SESSION0" >> /var/log/wexlab/events
    echo "the machine's step was called without session 0" >&2
    exit 1
fi
n=$(($(cat /var/log/wexlab/setup-count 2>/dev/null || echo 0) + 1))
echo $n > /var/log/wexlab/setup-count
echo SETUP > /var/log/wexlab/stage
[ -e $lab/slow-setup ] && sleep 6
if [ -e $lab/fail-setup-always ] || { [ -e $lab/fail-setup-once ] && [ $n -le 1 ]; }; then exit 1; fi
systemctl restart wex-session0.service || exit 1
systemctl start wex-session0-services.service || exit 1
exit 0
"""

# The clock belongs to the kernel and so to the host: a library in front of libc shifts it for the programs in the container.
# systemd and its helpers keep the real one.
CLOCK = r"""
#define _GNU_SOURCE
#include <dlfcn.h>
#include <stdio.h>
#include <string.h>
#include <sys/time.h>
#include <time.h>
static long long shift;
__attribute__((constructor)) static void start(void)
{
    char name[32] = "";
    FILE *f = fopen("/proc/self/comm", "r");
    if (f) { if (!fgets(name, sizeof(name), f)) name[0] = 0; fclose(f); }
    if (!strncmp(name, "systemd", 7) || name[0] == '(') return;
    if ((f = fopen("/etc/wexlab/clock", "r"))) { if (fscanf(f, "%lld", &shift) != 1) shift = 0; fclose(f); }
}
int clock_gettime(clockid_t id, struct timespec *ts)
{
    static int (*real)(clockid_t, struct timespec *);
    int ret;
    if (!real) real = (int (*)(clockid_t, struct timespec *))dlsym(RTLD_NEXT, "clock_gettime");
    ret = real(id, ts);
    if (!ret && (id == CLOCK_REALTIME || id == CLOCK_REALTIME_COARSE)) ts->tv_sec += shift;
    return ret;
}
time_t time(time_t *t)
{
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    if (t) *t = ts.tv_sec;
    return ts.tv_sec;
}
int gettimeofday(struct timeval *tv, void *tz)
{
    struct timespec ts;
    (void)tz;
    clock_gettime(CLOCK_REALTIME, &ts);
    tv->tv_sec = ts.tv_sec;
    tv->tv_usec = ts.tv_nsec / 1000;
    return 0;
}
"""

VERSIONS = "$(cat /usr/share/doc/wineexplorer/version) $(cat /usr/share/doc/wineexplorer-session/version) $(cat /usr/share/doc/wexcomp/version)"

SESSION0 = f"""#!/bin/sh
v="SESSION0 {VERSIONS}"
echo "$v" >> /var/log/wexlab/events
echo "$v"
exec sleep infinity
"""

DESKTOP = f"""#!/bin/sh
echo "LOGON {VERSIONS}" >> /var/log/wexlab/events
if [ -x /etc/wexlab/at-logon ]; then
    cp /etc/wexlab/at-logon /run/at-logon; rm /etc/wexlab/at-logon
    exec /run/at-logon
fi
exec systemctl --no-block poweroff
"""

UNITS = {
    "lib/systemd/system/lightdm.service": """[Unit]
Description=Stand-in for LightDM
After=systemd-user-sessions.service
[Service]
Type=exec
ExecStart=/usr/local/libexec/lab-desktop
[Install]
WantedBy=graphical.target
""",
    # the recovery console of 42160e4b
    "lib/systemd/system/rescue.service": """[Unit]
Description=Stand-in for the rescue console
DefaultDependencies=no
After=sysinit.target
[Service]
Type=oneshot
ExecStart=/bin/sh -c 'echo RESCUE >> /var/log/wexlab/events; systemctl --no-block poweroff'
""",
    "etc/systemd/system/wex-session0.service.d/lab.conf": """[Service]
Type=exec
NotifyAccess=none
User=
Group=
ExecStart=
ExecStart=/usr/local/libexec/lab-session0
Restart=no
""",
    "etc/systemd/system/wex-session0-services.service.d/lab.conf": """[Service]
ExecStartPre=
ExecStart=
ExecStart=/bin/true
ExecStartPost=
StandardOutput=journal
StandardError=journal
""",
    # a container has no tty1: the console is a terminal that this script holds
    "etc/systemd/system/wex-update-failed.service.d/lab.conf": "[Service]\nTTYPath=/dev/console\n",
    "etc/systemd/system/getty@tty1.service.d/lab.conf": """[Unit]
ConditionPathExists=
[Service]
ExecStart=
ExecStart=-/sbin/agetty --noclear --keep-baud 115200,38400 console linux
TTYPath=/dev/console
Restart=no
""",
    "etc/systemd/journald.conf.d/lab.conf": "[Journal]\nStorage=persistent\n",
}


class Lab:
    def __init__(self, args: argparse.Namespace) -> None:
        self.code: Path = args.code.resolve()
        self.base: Path = args.base
        self.work = Path(tempfile.mkdtemp(prefix="wex-u2-run.", dir=args.work))
        self.keep: bool = args.keep
        self.roots: dict[str, Path] = {}
        self.mount_count = 0

    # ---- the packages, the repository, the systems to copy

    def build(self) -> None:
        if not (self.base / ".wex-u2-test-root").exists():
            run("mmdebstrap", "--variant=apt", "--include=systemd,systemd-sysv,dbus,ca-certificates,gpgv,sqv,python3,python3-dbus,"
                "python3-gi,coreutils,procps,util-linux,libsystemd0,login,passwd,sudo,libpam-systemd", "trixie", self.base,
                "http://deb.debian.org/debian")
            (self.base / ".wex-u2-test-root").touch()
        for name in ("debs", "gnupg", "pubkeys"):
            (self.work / name).mkdir(mode=0o700)
        os.environ["GNUPGHOME"] = str(self.work / "gnupg")
        self.keys = [self.make_key(role) for role in ("main", "signing", "reserve")]
        for n in (1, 2):
            run("bash", HERE / "installer/package-keyring.sh", self.work / "pubkeys", self.work / "debs", version(n))
        for n in range(1, 5):
            self.make_deb("wineexplorer", version(n), n, "amd64", "wineexplorer")
            self.make_deb("wexcomp", version(n), n, "amd64", "wineexplorer")
            self.make_deb("wineexplorer-session", version(n), n, "all", "wineexplorer",
                          f"wineexplorer (= {version(n)}), wexcomp (= {version(n)}), python3")
            self.make_deb("vintner-core", vintner(n), n, "amd64", "vintner-boot")
        self.make_deb("other-program", "1.0-1", 1, "all", "other", "a-package-that-is-nowhere")
        run("gcc", "-O2", "-Wall", "-Wextra", "-Werror", self.code / "tools/wex-updated/wex-updated.c", "-o", self.work / "wex-updated",
            "-lsystemd")
        (self.work / "clock.c").write_text(CLOCK)
        run("gcc", "-O2", "-Wall", "-shared", "-fPIC", self.work / "clock.c", "-o", self.work / "clock.so", "-ldl")
        self.roots["v1"] = self.make_system()
        # What the product itself leaves behind: V2 installed by an update from V1, V3 by one from V2
        for n in (2, 3):
            case = Case(self, f"make-v{n}", f"v{n - 1}")
            case.prepare(n, extra=[("vintner-core", n)])
            case.starts()
            if case.installed("wineexplorer-session") != version(n) or not case.happened("LOGON"):
                raise RuntimeError(f"the update to V{n} did not succeed; see {case.log}")
            for leftover in ("events", "setup-count", "stage", "postinst"):
                (case.root / LAB / leftover).unlink(missing_ok=True)
            shutil.rmtree(case.root / "var/log/journal" / MACHINE_ID, ignore_errors=True)
            self.roots[f"v{n}"] = case.root

    def make_key(self, role: str) -> str:
        batch = self.work / f"key-{role}"
        batch.write_text(f"%no-protection\nKey-Type: eddsa\nKey-Curve: ed25519\nName-Real: WexU2 {role}\n"
                         f"Name-Email: {role}@wex.invalid\nExpire-Date: 30d\n%commit\n")
        run("gpg", "--batch", "--generate-key", batch)
        listing = run("gpg", "--batch", "--with-colons", "--list-secret-keys", f"{role}@wex.invalid").stdout
        fingerprint = next(line.split(":")[9] for line in listing.splitlines() if line.startswith("fpr:"))
        run("gpg", "--batch", "--output", self.work / "pubkeys" / f"{role}.pgp", "--export", fingerprint)
        return fingerprint

    def deb(self, package: str, n: int) -> Path:
        ver = vintner(n) if package.startswith("vintner") else version(n)
        return next((self.work / "debs").glob(f"{package}_{ver}_*.deb"))

    def make_deb(self, package: str, ver: str, n: int, arch: str, source: str, depends: str = "") -> None:
        tree = self.work / "pkg"
        shutil.rmtree(tree, ignore_errors=True)
        (tree / "DEBIAN").mkdir(parents=True)
        doc = tree / "usr/share/doc" / package
        doc.mkdir(parents=True)
        (doc / "version").write_text(ver + "\n")
        (tree / "DEBIAN/control").write_text(
            f"Package: {package}\nSource: {source}\nVersion: {ver}\nArchitecture: {arch}\nMaintainer: Lab <lab@wex.invalid>\n"
            + (f"Depends: {depends}\n" if depends else "") + f"Description: stand-in for {package}\n")
        for name, text in (("postinst", POSTINST), ("preinst", PREINST)):
            script = tree / "DEBIAN" / name
            script.write_text(text.replace("@PKG@", package).replace("@N@", str(n)))
            script.chmod(0o755)
        run("dpkg-deb", "--build", "--root-owner-group", tree, self.work / "debs" / f"{package}_{ver}_{arch}.deb")

    def make_repo(self, directory: Path, packages: list[tuple[str, int]], hours_ago: float = 2) -> None:
        shutil.rmtree(directory, ignore_errors=True)
        directory.mkdir()
        tool = HERE / "scripts/release/wex-repo.py"
        run(sys.executable, tool, "init", "--repo", directory, "--fingerprints", ",".join(self.keys))
        groups: dict[str, list[Path]] = {}
        for package, n in packages:
            source = package if package == "wineexplorer-archive-keyring" else "vintner" if package.startswith("vintner") else "wineexplorer"
            groups.setdefault(source, []).append(self.deb(package, n))
        for minutes, debs in enumerate(groups.values()):
            run(sys.executable, tool, "add", "--repo", directory, "--suite", "testing", "--signer", self.keys[1],
                "--now", self.at(hours_ago - minutes / 60), *debs)

    def stop_release(self, directory: Path, n: int) -> None:
        run(sys.executable, HERE / "scripts/release/wex-repo.py", "stop", "--repo", directory, "--suite", "testing", "--source",
            "wineexplorer", "--version", version(n), "--signer", self.keys[1], "--now", self.at(0.5))

    @staticmethod
    def at(hours_ago: float) -> str:
        then = datetime.datetime.now(datetime.timezone.utc) - datetime.timedelta(hours=hours_ago)
        return then.strftime("%Y-%m-%dT%H:%M:%SZ")

    def make_system(self) -> Path:
        """V1, installed as Setup does it: with dpkg, and nothing kept of it."""
        root = self.work / "root-v1"
        run("cp", "-a", self.base, root)
        for directory in ("usr/local/libexec/wineexplorer", "usr/local/sbin", "usr/lib/wineexplorer/update/apt.conf.d",
                          "usr/lib/wineexplorer/update/preferences.d", "usr/lib/wineexplorer/update/trusted.gpg.d",
                          "usr/lib/wineexplorer/update/auth.conf.d", "etc/wineexplorer/update", "etc/apt/preferences.d",
                          "etc/dbus-1/system.d", "usr/share/dbus-1/system-services", f"{STATE}/apt", f"{STATE}/lists/partial",
                          f"{STATE}/sources.list.d", "var/lib/wineexplorer/machine/drive_c/windows/system32",
                          "var/cache/wineexplorer/update/archives/partial", "var/log/wineexplorer/update",
                          f"var/log/journal/{MACHINE_ID}", LAB, "etc/wexlab", "etc/systemd/system/system-update.target.wants",
                          "etc/systemd/system/multi-user.target.wants", "etc/systemd/system/graphical.target.wants"):
            (root / directory).mkdir(parents=True, exist_ok=True)

        def put(source: Path, target: str, mode: int = 0o644) -> None:
            if source.exists():         # an older checkout does not have all of them
                (root / target).parent.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(source, root / target)
                (root / target).chmod(mode)

        installer, system = self.code / "installer", "lib/systemd/system"
        put(self.work / "wex-updated", "usr/local/libexec/wineexplorer/wex-updated", 0o755)
        for name in ("wex-update-apt", "wex-update-offline", "wex-update-end"):
            put(installer / "update" / name, f"usr/lib/wineexplorer/update/{name}", 0o755)
        put(installer / "update/apt.conf", "usr/lib/wineexplorer/update/apt.conf")
        put(installer / "update/preferences-self", "usr/lib/wineexplorer/update/preferences.d/wineexplorer")
        put(installer / "update/preferences-system", "etc/apt/preferences.d/wineexplorer")
        (root / "usr/lib/wineexplorer/update/empty.conf").write_text("")
        put(installer / "dbus/org.wineexplorer.Update1.conf", "etc/dbus-1/system.d/org.wineexplorer.Update1.conf")
        put(installer / "dbus/org.wineexplorer.Update1.service", "usr/share/dbus-1/system-services/org.wineexplorer.Update1.service")
        put(self.code / "scripts/wex-advanced-options.py", "usr/local/sbin/wex-advanced-options", 0o755)
        put(self.code / "scripts/wexcommon.py", "usr/local/lib/wineexplorer/python/wexcommon.py")
        for unit in ("wex-update.service", "wex-update-install.service", "wex-update-packages.service", "wex-update-finish.service",
                     "wex-update-check.service", "wex-update-failed.service", "wex-plymouth-quit.service", "wex-session0.service",
                     "wex-session0-services.service"):
            put(installer / "systemd" / unit, f"{system}/{unit}")
        put(installer / "systemd/dropins/lightdm-wex-update-check.conf", "etc/systemd/system/lightdm.service.d/wex-update-check.conf")
        for unit in ("wex-session0.service", "wex-session0-services.service"):
            put(installer / "systemd/dropins/session0-wex-update-packages.conf", f"etc/systemd/system/{unit}.d/wex-update-packages.conf")

        for path, text in UNITS.items():
            (root / path).parent.mkdir(parents=True, exist_ok=True)
            (root / path).write_text(text)
        for path, text in (("usr/local/bin/wex-setup-machine.sh", SETUP), ("usr/local/libexec/lab-session0", SESSION0),
                           ("usr/local/libexec/lab-desktop", DESKTOP)):
            (root / path).write_text(text)
            (root / path).chmod(0o755)
        # switched on here only
        wants = root / "etc/systemd/system"
        for target, unit in (("system-update", "wex-update-install"), ("multi-user", "wex-update-finish"), ("multi-user", "wex-session0"),
                             ("graphical", "lightdm")):
            (wants / f"{target}.target.wants/{unit}.service").symlink_to(f"/lib/systemd/system/{unit}.service")
        (wants / "wex-session0.service.wants").mkdir()
        (wants / "wex-session0.service.wants/wex-session0-services.service").symlink_to("/lib/systemd/system/wex-session0-services.service")
        (wants / "default.target").unlink(missing_ok=True)
        (wants / "default.target").symlink_to("/lib/systemd/system/graphical.target")
        for unit in ("console-getty.service", "container-getty@.service", "systemd-firstboot.service", "apt-daily.timer",
                     "apt-daily-upgrade.timer", "dpkg-db-backup.timer"):
            (wants / unit).unlink(missing_ok=True)
            (wants / unit).symlink_to("/dev/null")

        (root / "etc/apt/sources.list").write_text("")
        for entry in (root / "etc/apt/sources.list.d").iterdir():
            entry.unlink()
        (root / "etc/machine-id").write_text(MACHINE_ID + "\n")
        debs = [self.deb(p, 1) for p in ("wineexplorer-archive-keyring", "wineexplorer", "wexcomp", "wineexplorer-session", "vintner-core")]
        for deb in debs:
            shutil.copy(deb, root / "tmp")
        (root / "run/wineexplorer-update-offline").touch()      # no machine's step in a chroot
        self.inside(root, "dpkg", "-i", *[f"/tmp/{d.name}" for d in debs])
        (root / "run/wineexplorer-update-offline").unlink()
        (root / STATE / "machine-setup-needed").unlink(missing_ok=True)
        for deb in debs:
            (root / "tmp" / deb.name).unlink()
        self.inside(root, "useradd", "--create-home", "--groups", "sudo", "--shell", "/bin/sh", "person")
        subprocess.run(["chroot", str(root), "chpasswd"], input=f"person:{PASSWORD}\n", text=True, check=True)
        return root

    @staticmethod
    def inside(root: Path, *command: object, check: bool = True) -> subprocess.CompletedProcess:
        return run("chroot", root, "env", "-i", "PATH=/usr/sbin:/usr/bin:/sbin:/bin", "LANG=C.UTF-8", *command, check=check)

    def clean_up(self) -> None:
        run("gpgconf", "--homedir", self.work / "gnupg", "--kill", "gpg-agent", check=False)
        for root in self.work.glob("root-*"):
            run("chattr", "-i", root, check=False)
        if self.keep:
            print(f"kept: {self.work}")
        else:
            shutil.rmtree(self.work, ignore_errors=True)


class Case:
    """One system: its preparation, its starts, and what was seen."""

    def __init__(self, lab: Lab, name: str, base: str) -> None:
        self.lab, self.name = lab, name
        self.root = lab.work / f"root-{name}"
        self.repo = lab.work / f"repo-{name}"
        self.log = lab.work / f"{name}.console"
        run("cp", "-a", lab.roots[base], self.root)
        self.count = 0
        self.ends: list[str] = []
        self.session0: list[str] = []
        self.screen = False
        self.cut_seen = True
        self.notes: list[str] = []
        self.state_dir = self.root / STATE

    # ---- preparation

    def flag(self, *names: str) -> None:
        for name in names:
            (self.root / "etc/wexlab" / name).touch()

    def unflag(self, *names: str) -> None:
        for name in names:
            (self.root / "etc/wexlab" / name).unlink(missing_ok=True)

    def helper(self, *command: str, check: bool = True) -> subprocess.CompletedProcess:
        return self.lab.inside(self.root, f"/usr/lib/wineexplorer/update/{command[0]}", *command[1:], check=check)

    def release(self, n: int, extra: list[tuple[str, int]] = ()) -> list[tuple[str, int]]:
        return [("wineexplorer", n), ("wexcomp", n), ("wineexplorer-session", n), *extra]

    def serve(self, repo: Path, port: int = 0) -> subprocess.Popen:
        if not port:
            with socket.socket() as probe:
                probe.bind(("127.0.0.1", 0))
                port = probe.getsockname()[1]
        (self.root / "etc/wineexplorer/update/source.conf").write_text(f"url = http://127.0.0.1:{port}/\nsuite = testing\ncomponent = main\n")
        server = subprocess.Popen([sys.executable, "-m", "http.server", str(port), "--bind", "127.0.0.1", "--directory", str(repo)],
                                  stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        for _ in range(100):
            with socket.socket() as probe:
                if probe.connect_ex(("127.0.0.1", port)) == 0:
                    break
            time.sleep(0.05)
        self.port = port
        return server

    def download(self, repo: Path, port: int = 0) -> None:
        server = self.serve(repo, port)
        try:
            for step in ("check", "download", "verify"):
                self.helper("wex-update-apt", step)
        finally:
            server.kill()
            server.wait()

    def prepare(self, n: int, extra: list[tuple[str, int]] = (), hours_ago: float = 2) -> None:
        """What the service does until the restart."""
        self.lab.make_repo(self.repo, self.release(n, list(extra)), hours_ago)
        self.download(self.repo)
        self.stage()

    def stage(self) -> None:
        self.helper("wex-update-apt", "stage")
        state = {"last_check": int(time.time()), "state": "waiting_restart", "has_updates": True, "restart_required": True,
                 "ready_to_install": True, "install_mode": "restart", "step": "staged", "updates": []}
        (self.state_dir / "state").write_text(json.dumps(state))
        (self.state_dir / "state").chmod(0o600)
        (self.root / "system-update").symlink_to(f"/{STATE}/staged")

    def at_logon(self, script: str) -> None:
        path = self.root / "etc/wexlab/at-logon"
        path.write_text("#!/bin/sh\nexec >/var/log/wexlab/at-logon.log 2>&1\nset -x\n" + script)
        path.chmod(0o755)

    # ---- starts

    def start(self, cut_at: str = "", keys: list[str] = (), dialogue: list[tuple[str, str]] = ()) -> str:
        """One start of the computer. cut_at: the power goes when the packages' scripts have written this word. keys: pressed
        on the failure screen. dialogue: (text to wait for, answer) on the console after that. Returns how it ended."""
        self.count += 1
        self.lab.mount_count += 1
        machine = f"wexu2-{os.getpid()}-{self.lab.mount_count}"
        (self.root / LAB / "stage").unlink(missing_ok=True)
        events_before = len(self.events())
        master, slave = pty.openpty()
        container = subprocess.Popen(
            ["systemd-nspawn", f"--machine={machine}", "--register=no", "--keep-unit", "--boot", "--private-network",
             f"--directory={self.root}", "--console=interactive", "--quiet"],
            stdin=slave, stdout=slave, stderr=slave, start_new_session=True)
        os.close(slave)
        keys, dialogue = list(keys), list(dialogue)
        seen, answered, shown, next_key = b"", 0, False, 0.0
        end, deadline = "", time.monotonic() + START_LIMIT_S
        with open(self.log, "ab") as log:
            log.write(f"\n======== start {self.count}\n".encode())
            while True:
                ready, _, _ = select.select([master], [], [], 0.05)
                if ready:
                    try:
                        data = os.read(master, 65536)
                    except OSError:
                        data = b""
                    log.write(data)
                    seen += data
                if cut_at and not end:
                    try:
                        if cut_at in (self.root / LAB / "stage").read_text():
                            end = "power cut"
                            self.kill(container)
                    except OSError:
                        pass
                if container.poll() is not None:
                    break
                now = time.monotonic()
                if now > deadline:
                    end = "hangs"
                    self.kill(container)
                    break
                if not shown and b"Switch off" in seen:
                    shown = self.screen = True
                    next_key = now + 1.5        # the screen drops what was typed before it was there
                elif shown and now > next_key and (keys or (dialogue and dialogue[0][0].encode() in seen[answered:])):
                    answered = len(seen)
                    os.write(master, (keys.pop(0) if keys else dialogue.pop(0)[1]).encode())
                    next_key = now + 0.7
        container.wait()
        os.close(master)
        run("umount", "-l", f"/run/systemd/nspawn/unix-export/{machine}", check=False)
        end = end or {133: "restart", 0: "off"}.get(container.returncode, f"code {container.returncode}")
        self.console = seen.decode("utf-8", "replace")
        new = self.events()[events_before:]
        self.session0 += [f"{self.count}:" + "/".join(short(v) for v in line.split()[1:]) for line in new if line.startswith("SESSION0")]
        # once per start is enough for the table: the machine's step starts it a second time
        if "RESCUE" in new:
            self.screen = True
        self.ends.append(end)
        return end

    @staticmethod
    def kill(container: subprocess.Popen) -> None:
        run("pkill", "-9", "-P", container.pid, check=False)
        container.kill()

    def starts(self, limit: int = MAX_STARTS, keys: list[str] = (UP, ENTER), dialogue: list[tuple[str, str]] = ()) -> None:
        """Start until the computer stays off (or is stopped at the limit). On the failure screen: switch off, or KEYS."""
        while self.count < limit:
            if self.start(keys=keys, dialogue=dialogue) != "restart":
                return
        self.notes.append("LOOP")

    # ---- what is there afterwards

    def events(self) -> list[str]:
        try:
            return (self.root / LAB / "events").read_text().splitlines()
        except OSError:
            return []

    def happened(self, word: str) -> bool:
        return any(line.split()[0] == word for line in self.events())

    def installed(self, package: str) -> str:
        res = self.lab.inside(self.root, "dpkg-query", "-W", "-f=${Version}", package, check=False)
        return res.stdout if res.returncode == 0 else "none"

    def audit(self) -> str:
        return " ".join(self.lab.inside(self.root, "dpkg", "--audit", check=False).stdout.split())[:110] or "clean"

    def json(self, name: str) -> object:
        try:
            return json.loads((self.state_dir / name).read_text())
        except (OSError, ValueError):
            return {}

    def journal_session0(self) -> int:
        res = run("journalctl", "-D", self.root / "var/log/journal" / MACHINE_ID, "-u", "wex-session0.service", "-o", "cat", "--no-pager",
                  check=False)
        return sum(line.startswith("SESSION0 ") for line in res.stdout.splitlines())

    def finish(self) -> None:
        if (self.root / LAB / "at-logon.log").exists():
            shutil.copy(self.root / LAB / "at-logon.log", self.lab.work / f"{self.name}.logon.console")
        for name, unit in (("units", ["-u", "wex-update*"]), ("journal", [])):
            out = run("journalctl", "-D", self.root / "var/log/journal" / MACHINE_ID, *unit, "-o", "short-monotonic", "--no-pager", check=False)
            (self.lab.work / f"{self.name}.{name}").write_text(out.stdout)
        run("chattr", "-i", self.root, check=False)
        if not self.lab.keep:
            shutil.rmtree(self.root, ignore_errors=True)
            shutil.rmtree(self.repo, ignore_errors=True)


# ---------------------------------------------------------------- the cases
#
# Each returns what is expected. "core": the version of all three, "logon" and "screen": seen or not, "starts": the most there may
# be, "s0": the versions session 0 may ever have started with, in this order without repetitions ("" for never).

def normal_update(c: Case) -> dict:
    c.prepare(3)
    c.starts()
    return dict(core=3, logon=True, screen=False, starts=2, s0="V3", setup=1)


def kill_verifying(c: Case) -> dict:
    helper = c.root / "usr/lib/wineexplorer/update/wex-update-apt"
    c.prepare(3)
    helper.rename(helper.with_suffix(".real"))
    helper.write_text(f'#!/bin/sh\ncase "$1" in verify*) echo VERIFYING > /{LAB}/stage; sleep 4 ;; esac\n'
                      'exec /usr/lib/wineexplorer/update/wex-update-apt.real "$@"\n')
    helper.chmod(0o755)
    c.cut_seen = c.start(cut_at="VERIFYING") == "power cut"
    c.starts()
    return dict(core=2, logon=True, screen=False, starts=2, s0="V2")


def kill_unpacking_1(c: Case) -> dict:
    c.prepare(2)
    c.flag("slow-preinst-wineexplorer-2")
    c.cut_seen = c.start(cut_at="PREINST-wineexplorer-2") == "power cut"
    c.unflag("slow-preinst-wineexplorer-2")
    c.starts()
    return dict(core=2, logon=True, screen=False, starts=4, s0="V2")


def kill_unpacking_2(c: Case) -> dict:
    c.prepare(2)
    c.flag("slow-postinst-wineexplorer-2")
    c.cut_seen = c.start(cut_at="POSTINST-wineexplorer-2") == "power cut"
    c.unflag("slow-postinst-wineexplorer-2")
    c.starts()
    return dict(core=2, logon=True, screen=False, starts=4, s0="V2", setup=1)


def kill_postinst(c: Case) -> dict:
    c.prepare(3)
    c.flag("slow-postinst-wineexplorer-session-3")
    c.cut_seen = c.start(cut_at="POSTINST-wineexplorer-session-3") == "power cut"
    c.unflag("slow-postinst-wineexplorer-session-3")
    c.starts()
    return dict(core=3, logon=True, screen=False, starts=2, s0="V3", setup=1)


def kill_finish(c: Case) -> dict:
    c.prepare(3)
    c.flag("slow-setup")
    c.start()
    c.cut_seen = c.start(cut_at="SETUP") == "power cut"
    c.unflag("slow-setup")
    c.starts()
    return dict(core=3, logon=True, screen=False, starts=3, s0="V3", setup=2)


def disk_full(c: Case) -> dict:
    c.prepare(3)
    for name in ("state", "staged/manifest.json"):
        data = c.json(name)
        data["total_bytes"] = 999999999999999
        (c.state_dir / name).write_text(json.dumps(data))
    c.starts()
    return dict(core=2, logon=True, screen=False, starts=2, s0="V2", error="disk_full", setup=0)


def failing_postinst(c: Case) -> dict:
    """No version before: V1 came from Setup."""
    c.prepare(2)
    c.flag("fail-postinst-wineexplorer-session-2")
    c.starts()
    return dict(core=2, logon=False, screen=True, starts=2, s0="", audit=False)


def unattended_upgrades(c: Case) -> dict:
    c.prepare(3)
    (c.root / "lib/systemd/system/lab-upgrades.service").write_text(
        "[Unit]\nDefaultDependencies=no\nBefore=wex-update-install.service\nAfter=sysinit.target\n[Service]\nType=simple\nExecStart=/usr/bin/python3 -c "
        "\"import fcntl,time; f=open('/var/lib/dpkg/lock-frontend','w'); fcntl.lockf(f, fcntl.LOCK_EX); time.sleep(6)\"\n")
    (c.root / "etc/systemd/system/system-update.target.wants/lab-upgrades.service").symlink_to("/lib/systemd/system/lab-upgrades.service")
    c.starts()
    return dict(core=3, logon=True, screen=False, starts=2, s0="V3")


SERVICE = """
serve() { cd $1 && { python3 -m http.server @PORT@ --bind 127.0.0.1 >/dev/null 2>&1 & server=$!; }
          until bash -c "exec 3<>/dev/tcp/127.0.0.1/@PORT@" 2>/dev/null; do sleep 0.2; done; }
serve /srv/repo-a
ask() { busctl --timeout=600 call org.wineexplorer.Update1 /org/wineexplorer/Update1 org.wineexplorer.Update1 "$@"; }
wait_for() { for i in $(seq 1 120); do ask Status > /run/status; grep -q "\\"state\\" s \\"$1\\"" /run/status && return 0; sleep 0.25; done; cat /run/status; return 1; }
ask Check && wait_for available && ask Download && wait_for ready || echo NOT-READY >> /var/log/wexlab/events
"""


def with_service(c: Case, n: int) -> None:
    """The repository inside, on the container's own loopback, for the real service on the real bus."""
    c.lab.make_repo(c.repo, c.release(n))
    c.serve(c.repo).kill()
    run("cp", "-a", c.repo, c.root / "srv/repo-a")


def phased_zero(c: Case) -> dict:
    """Stopped between the download and the restart: the index is asked again, and nothing is prepared."""
    with_service(c, 3)
    stopped = c.lab.work / "repo-stopped"
    shutil.rmtree(stopped, ignore_errors=True)
    run("cp", "-a", c.repo, stopped)
    time.sleep(1.1)     # HTTP compares seconds: within the same one APT is told that nothing has changed
    c.lab.stop_release(stopped, 3)
    run("cp", "-a", stopped, c.root / "srv/repo-b")
    c.at_logon(SERVICE.replace("@PORT@", str(c.port)) + """
kill $server; wait $server
serve /srv/repo-b
ask InstallAtRestart s restart && echo ACCEPTED >> /var/log/wexlab/events
sleep 2
systemctl reboot
""")
    c.starts()
    if c.happened("ACCEPTED") or c.happened("NOT-READY"):
        c.notes.append("a stopped version was accepted" if c.happened("ACCEPTED") else "never ready")
    # a computer whose number for V3 is 0, so that APT alone would take it even at 0 %
    if c.installed("wineexplorer") == version(2):
        (c.root / "etc/machine-id").write_text("2b24d495052a8ce66358eb576b8912c8\n")
        server = c.serve(stopped)
        c.helper("wex-update-apt", "check")
        state = json.loads(c.helper("wex-update-apt", "list").stdout)["state"]
        server.kill()
        if state != "later":
            c.notes.append(f"stopped, and {state} for a computer with the number 0")
    return dict(core=2, logon=True, screen=False, starts=2, s0="V2", notes=True)


def three_weeks_off(c: Case) -> dict:
    c.prepare(3)
    c.lab.make_repo(c.repo, c.release(3), hours_ago=21 * 24)
    target = next((c.state_dir / "staged/lists").glob("*_InRelease"))
    shutil.copyfile(c.repo / "dists/testing/InRelease", target)
    c.starts()
    return dict(core=3, logon=True, screen=False, starts=2, s0="V3")


def flip(path: Path, offset: int) -> None:
    data = bytearray(path.read_bytes())
    data[offset] ^= 1
    path.unlink()       # it can be a second name of the file in the cache
    path.write_bytes(data)


def tampered_cache(c: Case) -> dict:
    c.prepare(3)
    flip(next((c.state_dir / "staged/archives").glob("wineexplorer_*.deb")), -1)
    c.starts()
    return dict(core=2, logon=True, screen=False, starts=2, s0="V2", error="bad_signature", setup=0)


def bad_signature(c: Case) -> dict:
    c.prepare(3)
    flip(next((c.state_dir / "staged/lists").glob("*_InRelease")), -60)
    c.starts()
    return dict(core=2, logon=True, screen=False, starts=2, s0="V2", error="bad_signature", setup=0)


def failed_machine_step_once(c: Case) -> dict:
    c.prepare(3)
    c.flag("fail-setup-once")
    c.starts()
    return dict(core=3, logon=True, screen=False, starts=2, s0="V3", setup=2)


def failed_machine_step_twice(c: Case) -> dict:
    c.prepare(3)
    c.flag("fail-setup-always")
    c.starts()
    return dict(core=3, logon=False, screen=True, starts=2, s0="V3", setup=2)


def foreign_sysupdate(c: Case) -> dict:
    (c.root / "var/lib/other-updater").mkdir()
    (c.root / "system-update").symlink_to("/var/lib/other-updater")
    (c.root / "lib/systemd/system/other-updater.service").write_text(
        "[Unit]\nDefaultDependencies=no\nRequires=sysinit.target\nAfter=sysinit.target wex-update-install.service\nBefore=system-update.target\n"
        "[Service]\nType=oneshot\nExecStart=/bin/sh -c 'echo OTHER $(readlink /system-update) >> /var/log/wexlab/events; rm /system-update; systemctl --no-block reboot'\n")
    (c.root / "etc/systemd/system/system-update.target.wants/other-updater.service").symlink_to("/lib/systemd/system/other-updater.service")
    c.starts()
    if "OTHER /var/lib/other-updater" not in c.events():
        c.notes.append("the other program did not find its link")
    return dict(core=2, logon=True, screen=False, starts=2, s0="V2", notes=True)


def order_back(c: Case) -> None:
    """As recovery does it: an order made of what the product kept, checked and written by the installed program."""
    manifest = c.json("previous/manifest.json")
    order = {"packages": [{"package": i["package"], "version": i["version"], "filename": name} for name, i in manifest["files"].items()
                          if i["package"] != "wineexplorer-archive-keyring" and i["version"] != c.installed(i["package"])],
             "refuse": [{"package": p, "version": version(3)} for p in ("wineexplorer", "wexcomp", "wineexplorer-session")]}
    path = c.root / "root/order.json"
    path.write_text(json.dumps(order))
    path.chmod(0o600)
    c.helper("wex-update-offline", "rollback-order", "/root/order.json")


def rollback_and_refuse(c: Case) -> dict:
    """From V3, installed by the product, with the files the product kept."""
    order_back(c)
    c.starts()
    c.lab.make_repo(c.repo, c.release(3), hours_ago=1)
    server = c.serve(c.repo)
    c.helper("wex-update-apt", "check")
    if json.loads(c.helper("wex-update-apt", "list").stdout)["state"] != "none":
        c.notes.append("V3 is offered again")
    server.kill()
    c.lab.make_repo(c.repo, c.release(4), hours_ago=0.5)
    server = c.serve(c.repo, c.port)
    c.helper("wex-update-apt", "check")
    if json.loads(c.helper("wex-update-apt", "list").stdout)["state"] != "due":
        c.notes.append("V4 is not offered")
    server.kill()
    return dict(core=2, logon=True, screen=False, starts=2, s0="V2", notes=True, error="taken_back")


def one_cut_repeat(c: Case) -> dict:
    c.prepare(3)
    c.flag("slow-preinst-wineexplorer-3")
    c.cut_seen = c.start(cut_at="PREINST-wineexplorer-3") == "power cut"
    c.unflag("slow-preinst-wineexplorer-3")
    c.starts()
    return dict(core=3, logon=True, screen=False, starts=4, s0="V3")


def two_cuts(c: Case) -> dict:
    """Both attempts are used up by power cuts: the early check goes back, session 0 never having run with V3."""
    c.prepare(3)
    c.flag("slow-preinst-wineexplorer-3")
    c.cut_seen = c.start(cut_at="PREINST-wineexplorer-3") == "power cut" and c.start() == "restart" and \
        c.start(cut_at="PREINST-wineexplorer-3") == "power cut"
    c.starts()
    return dict(core=2, logon=True, screen=False, starts=6, s0="V2", error="taken_back")


def two_cuts_refuses_all(c: Case) -> dict:
    """Two power cuts while wineexplorer is being unpacked; the other two stay on V2. All three V3 versions are refused and list says none."""
    c.prepare(3)
    c.flag("slow-preinst-wineexplorer-3")
    c.cut_seen = c.start(cut_at="PREINST-wineexplorer-3") == "power cut" and c.start() == "restart" and \
        c.start(cut_at="PREINST-wineexplorer-3") == "power cut"
    c.starts()
    refused = c.json("refused") or {}
    for pkg in ("wineexplorer", "wexcomp", "wineexplorer-session"):
        if version(3) not in refused.get(pkg, []):
            c.notes.append(f"{pkg} V3 is not refused")
    c.lab.make_repo(c.repo, c.release(3), hours_ago=1)
    server = c.serve(c.repo)
    try:
        c.helper("wex-update-apt", "check")
        state = json.loads(c.helper("wex-update-apt", "list").stdout)["state"]
        if state != "none":
            c.notes.append(f"V3 list state is {state}, not none")
    finally:
        server.kill()
        server.wait()
    return dict(core=2, logon=True, screen=False, starts=6, s0="V2", error="taken_back", notes=True)


def break_foreign(c: Case, status: str, depends: str = "") -> None:
    with open(c.root / "var/lib/dpkg/status", "a") as f:
        f.write(f"\nPackage: other-program\nStatus: {status}\nPriority: optional\nSection: text\nMaintainer: x <x@x.invalid>\n"
                f"Architecture: all\nVersion: 1.0-1\n{depends}Description: somebody else's\n")


def foreign_half_configured(c: Case) -> dict:
    break_foreign(c, "install ok half-configured")
    c.starts()
    return dict(core=2, logon=True, screen=False, starts=1, s0="V2", audit=False)


def state_unwritable_no_loop(c: Case) -> dict:
    status = c.root / "var/lib/dpkg/status"
    text = status.read_text()
    assert "Package: wineexplorer\nStatus: install ok installed" in text
    status.write_text(text.replace("Package: wineexplorer\nStatus: install ok installed", "Package: wineexplorer\nStatus: install ok half-configured"))
    c.flag("fail-postinst-wineexplorer-2")
    for name in ("state", "offline-record"):        # a folder in its place cannot be replaced
        (c.state_dir / name).unlink(missing_ok=True)
        (c.state_dir / name).mkdir()
    c.starts()
    return dict(core=2, logon=False, screen=True, starts=1, s0="", audit=False)


def user_check_after_stage(c: Case) -> dict:
    c.prepare(3)
    c.lab.make_repo(c.repo, c.release(4), hours_ago=1)
    c.download(c.repo, c.port)
    c.starts()
    return dict(core=3, logon=True, screen=False, starts=2, s0="V3")


def cut_while_going_back(c: Case) -> dict:
    order_back(c)
    c.flag("slow-preinst-wineexplorer-2")
    c.cut_seen = c.start(cut_at="PREINST-wineexplorer-2") == "power cut"
    c.unflag("slow-preinst-wineexplorer-2")
    c.starts()
    if version(3) not in (c.json("refused") or {}).get("wineexplorer-session", []):
        c.notes.append("V3 is not refused")
    return dict(core=2, logon=True, screen=False, starts=4, s0="V2", notes=True, error="taken_back")


def vintner_fails(c: Case) -> dict:
    """Its script fails every time; the desktop's packages are fine. The whole update is taken back, exactly."""
    c.prepare(3, extra=[("vintner-core", 3)])
    c.flag("fail-postinst-vintner-core-3")
    c.starts()
    return dict(core=2, logon=True, screen=False, starts=2, s0="V2", vintner=2, error="taken_back")


def vintner_fails_no_version_before(c: Case) -> dict:
    c.prepare(2, extra=[("vintner-core", 2)])
    c.flag("fail-postinst-vintner-core-2")
    c.starts()
    c.starts(limit=c.count + 1)         # and at the next start again
    return dict(core=2, logon=True, screen=False, starts=3, s0="V2", audit=False)


def held(c: Case) -> dict:
    c.lab.inside(c.root, "apt-mark", "hold", "wineexplorer")
    c.starts()
    return dict(core=2, logon=True, screen=False, starts=1, s0="V2")


def foreign_unmet_dependency(c: Case) -> dict:
    c.prepare(3)
    break_foreign(c, "install ok installed", "Depends: a-package-that-is-nowhere\n")
    c.starts()
    return dict(core=3, logon=True, screen=False, starts=2, s0="V3", audit=False)


def foreign_reinstreq(c: Case) -> dict:
    c.prepare(3)
    break_foreign(c, "install reinstreq half-installed")
    c.starts()
    return dict(core=3, logon=True, screen=False, starts=2, s0="V3", audit=False)


def keyring_in_the_set(c: Case) -> dict:
    """A power cut in between, so that ours have to be repaired first; what else is due comes all the same."""
    c.prepare(3, extra=[("wineexplorer-archive-keyring", 2), ("vintner-core", 3)])
    c.flag("slow-preinst-wineexplorer-3")
    c.cut_seen = c.start(cut_at="PREINST-wineexplorer-3") == "power cut"
    c.unflag("slow-preinst-wineexplorer-3")
    c.starts()
    if c.installed("wineexplorer-archive-keyring") != version(2):
        c.notes.append("the keyring was forgotten")
    return dict(core=3, logon=True, screen=False, starts=4, s0="V3", vintner=3, notes=True)


def keyring_after_a_repair(c: Case) -> dict:
    """One of ours is broken before the update boot: the repair brings that one, and the newer keyring must not be forgotten."""
    c.prepare(3, extra=[("wineexplorer-archive-keyring", 2)])
    status = c.root / "var/lib/dpkg/status"
    text = status.read_text()
    assert "Package: wineexplorer\nStatus: install ok installed" in text
    status.write_text(text.replace("Package: wineexplorer\nStatus: install ok installed", "Package: wineexplorer\nStatus: install reinstreq half-installed"))
    c.starts()
    if c.installed("wineexplorer-archive-keyring") != version(2):
        c.notes.append("the keyring was forgotten")
    return dict(core=3, logon=True, screen=False, starts=2, s0="V3", notes=True)


def always_failing_postinst(c: Case) -> dict:
    c.prepare(3)
    c.flag("fail-postinst-wineexplorer-session-3")
    c.starts()
    return dict(core=2, logon=True, screen=False, starts=2, s0="V2", error="taken_back")


def screen_try_again(c: Case) -> dict:
    """One attempt more, not two; it fails, and the screen comes again."""
    c.prepare(2)
    c.flag("fail-postinst-wineexplorer-session-2")
    c.start()
    c.start(keys=[ENTER])
    c.start()
    attempts = (c.json("offline-record") or {}).get("install_attempts")
    if attempts != 2:       # one of the two is given back
        c.notes.append(f"install_attempts={attempts}")
    c.starts()
    return dict(core=2, logon=False, screen=True, starts=4, s0="", audit=False, notes=True)


def screen_try_again_helps(c: Case) -> dict:
    c.prepare(2)
    c.flag("fail-postinst-wineexplorer-session-2")
    c.start()
    c.start(keys=[ENTER])
    c.unflag("fail-postinst-wineexplorer-session-2")
    c.starts()
    return dict(core=2, logon=True, screen=True, starts=4, s0="V2", setup=1)


def screen_console(c: Case) -> dict:
    """Without a version before the second line is gray: one Down is "Start without WineExplorer". An ordinary logon, and sudo."""
    c.prepare(2)
    c.flag("fail-postinst-wineexplorer-session-2")
    c.start()
    c.start(keys=[DOWN, ENTER], dialogue=[("login:", "person\r"), ("assword:", PASSWORD + "\r"), ("$ ", "id -un; sudo -k -S id -un\r"),
                                          ("assword", PASSWORD + "\r"), ("root", "echo LOGGED-ON-$(id -u) | tee ~/who\r"),
                                          ("LOGGED-ON-1", "sudo -S systemctl poweroff\r"), ("assword", PASSWORD + "\r")])
    if not (c.root / "home/person/who").exists():
        c.notes.append("no logon")
    if "sulogin" in c.console or re.search(r"root@\S+:\S*#", c.console):
        c.notes.append("a root shell")
    return dict(core=2, logon=False, screen=True, starts=2, s0="", audit=False, notes=True)


def screen_go_back(c: Case) -> dict:
    """The machine's step fails twice: session 0 has run, so only a person may go back. Second line, then "Go back"."""
    c.prepare(3)
    c.flag("fail-setup-always")
    c.start()
    c.start(keys=[DOWN, ENTER, DOWN, ENTER])
    if "understand them" not in c.console:
        c.notes.append("no word about the settings")
    c.unflag("fail-setup-always")
    c.starts()
    history = c.json("history") or [{}]
    if (history[0].get("action"), history[0].get("result")) != ("rollback", "ok"):
        c.notes.append("not in the history")
    return dict(core=2, logon=True, screen=True, starts=4, s0="V3 V2", notes=True, error="taken_back")


def restart_now(c: Case) -> dict:
    """The restart comes with the answer of InstallAtRestart, as the window does it."""
    with_service(c, 3)
    c.at_logon(SERVICE.replace("@PORT@", str(c.port)) + "ask InstallAtRestart s restart && systemctl reboot || echo REFUSED >> /var/log/wexlab/events\n")
    c.starts()
    if c.happened("NOT-READY") or c.happened("REFUSED"):
        c.notes.append("the service did not get there")
    return dict(core=3, logon=True, screen=False, starts=3, s0="V2 V3", notes=True)


def crash_in_the_update_boot(c: Case) -> dict:
    """The program is killed without a word, before it has changed anything: wex-update-end restarts the computer."""
    helper = c.root / "usr/lib/wineexplorer/update/wex-update-apt"
    c.prepare(3)
    helper.write_text("#!/bin/sh\nkill -9 $PPID\n")
    c.starts()
    return dict(core=2, logon=True, screen=False, starts=2, s0="V2", setup=0)


def link_stays(c: Case) -> dict:
    c.prepare(3)
    run("chattr", "+i", c.root)
    c.starts()
    return dict(core=2, logon=False, screen=True, starts=1, s0="", link="ours")


def link_stays_start_anyway(c: Case) -> dict:
    """The packages are whole: "Start WineExplorer without the update", the line after the gray one."""
    c.prepare(3)
    run("chattr", "+i", c.root)
    c.starts(keys=[DOWN, ENTER])
    return dict(core=2, logon=True, screen=True, starts=1, s0="V2", link="ours")


def by_hand(c: Case, n: int) -> str:
    folder = c.root / f"root/by-hand-{n}"
    folder.mkdir()
    for package in ("wineexplorer", "wexcomp", "wineexplorer-session"):
        shutil.copy(c.lab.deb(package, n), folder)
    return f"dpkg -i /root/by-hand-{n}/*.deb\n"


def newer_by_hand(c: Case) -> dict:
    """V2 came as an update and its set is still there, as the next way back. V3 is installed by hand and runs; installing V4 by
    hand is cut off. Nothing may go down to V2 by itself: session 0 has run with V3."""
    c.at_logon(by_hand(c, 3) + "systemctl reboot\n")
    ran = c.start() == "restart"
    c.flag("slow-preinst-wineexplorer-4")
    c.at_logon(by_hand(c, 4))
    c.cut_seen = c.start(cut_at="PREINST-wineexplorer-4") == "power cut" and ran
    c.unflag("slow-preinst-wineexplorer-4")
    c.starts()
    if version(2) in [c.installed(p) for p in ("wineexplorer", "wexcomp", "wineexplorer-session")]:
        c.notes.append("V2 was installed over V3")
    return dict(core=None, logon=True, screen=True, starts=3, s0="V2 V3", audit=False, notes=True)


def finished_set_repairs(c: Case) -> dict:
    """The same set, and nothing newer: a package of its own version is damaged, and it is mended with it."""
    status = c.root / "var/lib/dpkg/status"
    text = status.read_text()
    assert "Package: wineexplorer\nStatus: install ok installed" in text
    status.write_text(text.replace("Package: wineexplorer\nStatus: install ok installed", "Package: wineexplorer\nStatus: install reinstreq half-installed"))
    (c.root / "usr/share/doc/wineexplorer/version").unlink()
    c.starts()
    if not (c.root / "usr/share/doc/wineexplorer/version").exists():
        c.notes.append("its file is still missing")
    return dict(core=2, logon=True, screen=False, starts=3, s0="V2", notes=True)


def set_clock(c: Case, shift: float) -> None:
    shutil.copy(c.lab.work / "clock.so", c.root / "usr/local/lib/labclock.so")
    (c.root / "etc/ld.so.preload").write_text("/usr/local/lib/labclock.so\n")
    (c.root / "etc/wexlab/clock").write_text(str(int(shift)))
    seen = c.lab.inside(c.root, "python3", "-c", "import time; print(time.gmtime().tm_year)").stdout.strip()
    if seen != str(time.gmtime(time.time() + shift).tm_year):
        c.notes.append(f"the clock is not shifted: {seen}")


def wrong_clock(c: Case, shift: float) -> dict:
    """In the update boot nothing sets the clock; the set was checked when it was prepared."""
    c.prepare(3)
    set_clock(c, shift)
    c.starts()
    return dict(core=3, logon=True, screen=False, starts=2, s0="V3", setup=1, notes=True)


def clock_at_1970(c: Case) -> dict:
    return wrong_clock(c, 3600 - time.time())


def clock_at_1970_and_another_index(c: Case) -> dict:
    """The wrong clock opens no door: an index that is not the one that was checked is refused."""
    c.prepare(3)
    set_clock(c, 3600 - time.time())
    flip(next((c.state_dir / "staged/lists").glob("*_InRelease")), -60)
    c.starts()
    return dict(core=2, logon=True, screen=False, starts=2, s0="V2", error="bad_signature", setup=0, notes=True)


def clock_a_year_ahead(c: Case) -> dict:
    return wrong_clock(c, 366 * 86400)


def step_without_finish_unit(c: Case) -> dict:
    """Safe Mode does not pull multi-user.target in, and so not wex-update-finish.service: the check does the step alone, and it
    needs session 0 for it."""
    (c.root / "etc/systemd/system/multi-user.target.wants/wex-update-finish.service").unlink()
    with open(c.root / "etc/systemd/system/wex-session0.service.d/lab.conf", "a") as f:
        f.write("ExecStartPre=/bin/sleep 4\n")      # it loads the registry before it is ready
    c.prepare(3)
    c.starts()
    return dict(core=3, logon=True, screen=False, starts=2, s0="V3", setup=1)


def install_and_turn_off(c: Case) -> dict:
    """Chosen in the window: the computer starts into the update, and is off afterwards."""
    with_service(c, 3)
    c.at_logon(SERVICE.replace("@PORT@", str(c.port)) + "ask InstallAtRestart s off && systemctl reboot\n")
    c.starts()
    if c.ends != ["restart", "off"]:
        c.notes.append("not off after the update: " + ", ".join(c.ends))
    c.start()
    return dict(core=3, logon=True, screen=False, starts=3, s0="V2 V3", notes=True)


def turned_off_while_installing(c: Case) -> dict:
    """Somebody turns the computer off in the update boot, before anything was changed: it stays off."""
    helper = c.root / "usr/lib/wineexplorer/update/wex-update-apt"
    c.prepare(3)
    helper.rename(helper.with_suffix(".real"))
    helper.write_text('#!/bin/sh\ncase "$1" in verify*) systemctl --no-block poweroff; sleep 5 ;; esac\n'
                      'exec /usr/lib/wineexplorer/update/wex-update-apt.real "$@"\n')
    helper.chmod(0o755)
    if c.start() != "off":
        c.notes.append("it restarted")
    c.starts()
    return dict(core=2, logon=True, screen=False, starts=2, s0="V2", notes=True)


CASES = [
    ("1", normal_update, "v2"), ("2", kill_verifying, "v2"), ("3", kill_unpacking_1, "v1"), ("4", kill_unpacking_2, "v1"),
    ("5", kill_postinst, "v2"), ("6", kill_finish, "v2"), ("7", disk_full, "v2"), ("8", failing_postinst, "v1"),
    ("9", unattended_upgrades, "v2"), ("10", phased_zero, "v2"), ("11", three_weeks_off, "v2"), ("12", tampered_cache, "v2"),
    ("13", bad_signature, "v2"), ("14", failed_machine_step_once, "v2"), ("15", failed_machine_step_twice, "v2"),
    ("15b", step_without_finish_unit, "v2"), ("16", foreign_sysupdate, "v2"), ("17", rollback_and_refuse, "v3"), ("18", one_cut_repeat, "v2"),
    ("18b", two_cuts, "v2"), ("18c", two_cuts_refuses_all, "v2"), ("19", foreign_half_configured, "v2"), ("20", state_unwritable_no_loop, "v2"), ("21", user_check_after_stage, "v2"),
    ("22", cut_while_going_back, "v3"), ("23", vintner_fails, "v2"), ("23b", vintner_fails_no_version_before, "v1"), ("24", held, "v2"),
    ("25", foreign_unmet_dependency, "v2"), ("26", foreign_reinstreq, "v2"), ("27", keyring_in_the_set, "v2"),
    ("27b", keyring_after_a_repair, "v2"),
    ("28", always_failing_postinst, "v2"), ("29a", screen_try_again, "v1"), ("29b", screen_try_again_helps, "v1"),
    ("29c", screen_console, "v1"), ("29d", screen_go_back, "v2"), ("30", restart_now, "v2"), ("31", link_stays, "v2"),
    ("31b", link_stays_start_anyway, "v2"), ("31c", crash_in_the_update_boot, "v2"),
    ("32", newer_by_hand, "v2"), ("32b", finished_set_repairs, "v2"), ("33", clock_at_1970, "v2"), ("33b", clock_a_year_ahead, "v2"),
    ("33c", clock_at_1970_and_another_index, "v2"), ("34", install_and_turn_off, "v2"), ("34b", turned_off_while_installing, "v2"),
]


def judge(c: Case, want: dict) -> tuple[list[str], dict]:
    """What differs from what was expected, and the row of the table."""
    core = [c.installed(p) for p in ("wineexplorer", "wineexplorer-session", "wexcomp")]
    link = c.root / "system-update"
    versions: list[str] = []
    for entry in c.session0:
        seen = entry.split(":", 1)[1]
        name = seen.split("/")[0] if len(set(seen.split("/"))) == 1 else seen
        if not versions or versions[-1] != name:
            versions.append(name)
    seen = {
        "core": "/".join(short(v) for v in core), "logon": c.happened("LOGON"), "screen": c.screen, "starts": c.count,
        "s0": " ".join(versions), "s0_starts": " ".join(dict.fromkeys(c.session0)), "journal_s0": c.journal_session0(), "audit": c.audit(),
        "link": "" if not link.is_symlink() else "ours" if os.readlink(link).endswith("/staged") else "other",
        "setup": int((c.root / LAB / "setup-count").read_text()) if (c.root / LAB / "setup-count").exists() else 0,
        "error": (c.json("state") or {}).get("error_code", ""), "vintner": c.installed("vintner-core"), "ends": ", ".join(c.ends),
    }
    wrong = []

    def expect(name: str, good: bool) -> None:
        if not good:
            wrong.append(f"{name}: {seen.get(name, '')}")

    expect("core", want["core"] is None or core == [version(want["core"])] * 3)
    expect("logon", seen["logon"] == want["logon"])
    expect("screen", seen["screen"] == want["screen"])
    expect("starts", c.count <= want["starts"])
    expect("s0", seen["s0"] == want["s0"])
    expect("journal_s0", seen["journal_s0"] == len(c.session0))
    expect("link", seen["link"] == want.get("link", ""))
    expect("audit", (seen["audit"] == "clean") == want.get("audit", True))
    for key in ("setup", "error"):
        if key in want:
            expect(key, seen[key] == want[key])
    if "vintner" in want:
        expect("vintner", seen["vintner"] == vintner(want["vintner"]))
    if not c.cut_seen:
        wrong.append("the power cut came too late")
    if c.happened("SETUP-WITHOUT-SESSION0"):
        wrong.append("the machine's step was called without session 0")
    if "hangs" in c.ends:
        wrong.append("a start hung")
    return wrong + c.notes, seen


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--keep", action="store_true")
    parser.add_argument("--only", default="", help="numbers or names, with commas")
    parser.add_argument("--code", type=Path, default=HERE)
    parser.add_argument("--base", type=Path, default=Path("/root/u2/base-rootfs-3"))
    parser.add_argument("--work", type=Path, default=Path(os.environ.get("TMPDIR", "/root/u2")))
    parser.add_argument("--logs", type=Path, help="copy the logs and the table here")
    args = parser.parse_args()
    if os.geteuid() != 0:
        sys.exit("must run as root")
    chosen = [w for w in args.only.split(",") if w]
    cases = [entry for entry in CASES if not chosen or entry[0] in chosen or entry[1].__name__ in chosen]
    if len(cases) < len(chosen):
        sys.exit("unknown case")
    signal.signal(signal.SIGTERM, lambda *_: sys.exit(1))
    lab = Lab(args)
    rows, failed = [], 0
    try:
        started = time.monotonic()
        lab.build()
        print(f"systems V1, V2 and V3 are ready after {time.monotonic() - started:.0f} s", flush=True)
        for number, function, base in cases:
            case = Case(lab, function.__name__, base)
            try:
                wrong, seen = judge(case, function(case))
            except Exception as exc:        # a case that cannot be carried out has failed; the others go on
                wrong, seen = [f"{type(exc).__name__}: {exc}"], {}
            case.finish()
            failed += bool(wrong)
            row = [number, function.__name__, "FAIL" if wrong else "PASS", seen.get("core", ""), "yes" if seen.get("logon") else "no",
                   "yes" if seen.get("screen") else "no", str(seen.get("starts", case.count)), seen.get("s0_starts", "") or "never",
                   str(seen.get("setup", "")), seen.get("error", ""), seen.get("audit", ""), "; ".join(wrong)]
            rows.append(row)
            print(" | ".join(row), flush=True)
    finally:
        table = "# | case | result | packages | logon | screen | starts | session 0 (start:versions) | machine's step | error_code | dpkg --audit | wrong\n"
        table += "".join(" | ".join(row) + "\n" for row in rows)
        (lab.work / "table.txt").write_text(table)
        if args.logs:
            args.logs.mkdir(parents=True, exist_ok=True)
            for path in [*lab.work.glob("*.console"), *lab.work.glob("*.units"), *lab.work.glob("*.journal"), lab.work / "table.txt"]:
                shutil.copy(path, args.logs)
        lab.clean_up()
    print(f"=== {len(rows) - failed} passed, {failed} failed")
    return 1 if failed else 0


if __name__ == "__main__":
    raise SystemExit(main())
