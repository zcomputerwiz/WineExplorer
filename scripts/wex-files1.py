#!/usr/bin/python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
"""org.wineexplorer.Files1: a file operation of Windows Explorer in a folder that belongs to Linux's root (Z: and disks
with Linux permissions), after an administrator's password.

An elevated Windows program is the administrator of drive C, not root: what it may not do outside the machine's folders
is not done by it (wexfileop.exe) but asked for here. Run(verb, sources, target, replace, interactive):

  copy, move  sources into the folder target, or a single one as target when there is no such folder
  delete      sources; target is ""
  rename      the one source to the path target, in the same folder

Changing needs polkit's org.wineexplorer.files1.run (auth_admin: the password is asked for every time, because a kept
answer would let any program of the user write anywhere for some minutes). The prompt names the real folder.

All of it runs as root in folders that programs of the user may be changing at the same time. So a folder is opened
step by step from / without following a link, and everything below it by its descriptor: what is copied, overwritten or
deleted is what lies in the named folders, never what a link put there meanwhile points to. Links are copied as links.
A file gets the owner of the folder it comes into, and never a setuid or setgid bit.

D-Bus activated (wex-files1.service); it ends after a minute without calls. Installed as /usr/local/sbin/wex-files1."""

import os
import secrets
import shutil
import stat
import sys

# this program's own folder comes first, then the installed modules: from a tree it takes the tree's, not an older package's
for _dir in ("/usr/local/lib/wineexplorer/python", os.path.dirname(os.path.realpath(__file__))):
    if _dir in sys.path:
        sys.path.remove(_dir)
    sys.path.insert(0, _dir)

import wexrootsvc
from wexrootsvc import Failed, Refused

BUS_NAME = "org.wineexplorer.Files1"
OBJECT_PATH = "/org/wineexplorer/Files1"
ACTION = "org.wineexplorer.files1.run"
MAX_SOURCES = 4096
DIR = os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW | os.O_CLOEXEC


def check_path(path):
    """An absolute path to something that has a name, or Refused."""
    parts = path.split("/")
    if not path.startswith("/") or "\0" in path or len(os.fsencode(path)) > 4095 or ".." in parts or "." in parts:
        raise Refused(f"not a path: {path!r}")
    if not any(parts):
        raise Refused("not the root folder itself")


def check(verb, sources, target):
    """Only the form: whether something exists is not said before the password."""
    if verb not in ("copy", "move", "delete", "rename"):
        raise Refused(f"no operation {verb!r}")
    if not 1 <= len(sources) <= (1 if verb == "rename" else MAX_SOURCES):
        raise Refused(f"{len(sources)} files")
    for path in sources:
        check_path(path)
    if verb != "delete":
        if target.strip("/"):
            check_path(target)
        elif not target or verb == "rename":
            raise Refused("no target")
    if verb == "rename" and os.path.dirname(target.rstrip("/")) != os.path.dirname(sources[0].rstrip("/")):
        raise Refused("another folder")


def split(path):
    """(the real folder, the name in it): only the folder's links are followed, here and never again."""
    folder, name = os.path.split(path.rstrip("/"))
    return os.path.realpath(folder), name


def open_folder(path):
    fd = os.open("/", DIR)
    for part in path.split("/"):
        if part:
            try:
                new = os.open(part, DIR, dir_fd=fd)
            finally:
                os.close(fd)
            fd = new
    return fd


def lstat(name, fd):
    try:
        return os.stat(name, dir_fd=fd, follow_symlinks=False)
    except FileNotFoundError:
        return None


def set_attributes(fd, folder, src, old, caller):
    """Owner, rights and time of a new item in the folder: of the file it replaces, else the folder's owner and the
    original's rights. What was the caller's own becomes readable for everybody, as a file in a shared folder is."""
    if old:
        uid, gid, mode = old.st_uid, old.st_gid, old.st_mode & 0o777
    else:
        uid, gid, mode = folder.st_uid, folder.st_gid, src.st_mode & 0o755 | 0o600
        if src.st_uid == caller and uid != caller:
            mode |= 0o555 if stat.S_ISDIR(src.st_mode) or mode & 0o111 else 0o444
    try:
        os.fchown(fd, uid, gid)
        os.fchmod(fd, mode)
    except PermissionError:   # a file system without owners
        pass
    os.utime(fd, ns=(src.st_atime_ns, src.st_mtime_ns))


def copy(sfd, sname, dfd, dname, replace, caller):
    # ponytail: ACLs and extended attributes are not copied; os.getxattr would have to filter security.capability
    src = os.stat(sname, dir_fd=sfd, follow_symlinks=False)
    old = lstat(dname, dfd)
    if stat.S_ISDIR(src.st_mode):
        new = not old
        if new:
            os.mkdir(dname, 0o700, dir_fd=dfd)
        out = os.open(dname, DIR, dir_fd=dfd)
        try:
            inp = os.open(sname, DIR, dir_fd=sfd)
            try:
                for name in sorted(os.listdir(inp)):
                    copy(inp, name, out, name, replace, caller)
            finally:
                os.close(inp)
            if new:
                set_attributes(out, os.fstat(dfd), src, None, caller)
        finally:
            os.close(out)
        return
    if old and (stat.S_ISDIR(old.st_mode) or not replace):
        raise FileExistsError(17, os.strerror(17), dname)
    temp = f".wexfile-{secrets.token_hex(8)}"
    try:
        if stat.S_ISLNK(src.st_mode):
            os.symlink(os.readlink(sname, dir_fd=sfd), temp, dir_fd=dfd)
        else:
            # O_NONBLOCK: it may have become a pipe, whose open would wait
            inp = os.open(sname, os.O_RDONLY | os.O_NOFOLLOW | os.O_NONBLOCK | os.O_CLOEXEC, dir_fd=sfd)
            with open(inp, "rb", buffering=0) as fin:
                src = os.fstat(inp)
                if not stat.S_ISREG(src.st_mode):
                    raise Failed(f"{sname} is neither a file nor a folder")
                out = os.open(temp, os.O_WRONLY | os.O_CREAT | os.O_EXCL | os.O_CLOEXEC, 0o600, dir_fd=dfd)
                with open(out, "wb", buffering=0) as fout:
                    shutil.copyfileobj(fin, fout, 1 << 20)
                    set_attributes(out, os.fstat(dfd), src, old if old and stat.S_ISREG(old.st_mode) else None, caller)
        os.replace(temp, dname, src_dir_fd=dfd, dst_dir_fd=dfd)
    except BaseException:
        if lstat(temp, dfd):
            os.unlink(temp, dir_fd=dfd)
        raise


def delete(path, fd, name):
    with open("/proc/self/mountinfo", encoding="utf-8", errors="surrogateescape") as f:
        for line in f:
            point = line.split(" ")[4].encode("utf-8", "surrogateescape").decode("unicode_escape").encode("latin-1")
            if (point + b"/").startswith(os.fsencode(path) + b"/"):
                raise Failed(f"{name}: a disk is mounted in it")
    if stat.S_ISDIR(os.stat(name, dir_fd=fd, follow_symlinks=False).st_mode):
        shutil.rmtree(name, dir_fd=fd)   # follows no links (shutil.rmtree.avoids_symlink_attacks)
    else:
        os.unlink(name, dir_fd=fd)


def run(verb, sources, target, replace, caller):
    check(verb, sources, target)
    dfd = -1
    try:
        if verb in ("copy", "move"):
            folder, as_name = os.path.realpath(target), None
            if not os.path.isdir(folder):
                if len(sources) > 1:
                    raise Failed(f"there is no folder {target}")
                folder, as_name = split(target)
            dfd = open_folder(folder)
        for path in sources:
            place, name = split(path)
            sfd = open_folder(place)
            try:
                real = os.path.join(place, name)
                if verb == "delete":
                    delete(real, sfd, name)
                elif verb == "rename":
                    new = os.path.basename(target.rstrip("/"))
                    if lstat(new, sfd):
                        raise FileExistsError(17, os.strerror(17), new)
                    os.rename(name, new, src_dir_fd=sfd, dst_dir_fd=sfd)
                else:
                    dest = os.path.join(folder, as_name or name)
                    if dest == real or folder == real or folder.startswith(real + "/"):
                        raise Failed(f"{name}: the target is the source or lies in it")
                    copy(sfd, name, dfd, as_name or name, replace, caller)
                    if verb == "move":   # the copy has another owner: what goes into root's folder must not stay the user's
                        delete(real, sfd, name)
            finally:
                os.close(sfd)
    except OSError as exc:
        raise Failed(f"{os.fsdecode(exc.filename)}: {exc.strerror}" if exc.filename else exc.strerror)
    finally:
        if dfd >= 0:
            os.close(dfd)


def question(verb, sources, target):
    """What the password prompt says, as polkit's details: with the real folder, and nothing that could forge a line."""
    what = os.path.basename(sources[0].rstrip("/")) if len(sources) == 1 else f"{len(sources)} files or folders"
    where = os.path.realpath(target) if verb in ("copy", "move") else split(sources[0])[0]
    clean = {k: "".join(c if c.isprintable() else "?" for c in v)[-300:] for k, v in (("what", what), ("where", where))}
    text = {"copy": "copy $(what) to the folder $(where)", "move": "move $(what) to the folder $(where)",
            "delete": "delete $(what) in the folder $(where)", "rename": "rename $(what) in the folder $(where)"}[verb]
    return {"polkit.message": f"Authentication is required to {text}.", **clean}


def define(dbus, base, service):
    class Files1(base):
        @dbus.service.method(BUS_NAME, in_signature="sassbb", out_signature="", sender_keyword="sender",
                             async_callbacks=("ok", "fail"))
        def Run(self, verb, sources, target, replace, interactive, sender, ok, fail):
            verb, sources, target = str(verb), [str(s) for s in sources], str(target)
            try:
                check(verb, sources, target)
                caller = service.bus.get_unix_user(sender)
                details = question(verb, sources, target)
            except Exception as exc:
                fail(service.as_dbus(exc))
                return
            # ponytail: one operation at a time, without progress; a thread and a signal if long ones turn up
            service.change(sender, interactive, ok, fail, lambda: run(verb, sources, target, bool(replace), caller),
                           details=details)
    return Files1


if __name__ == "__main__":
    wexrootsvc.serve(BUS_NAME, OBJECT_PATH, ACTION, "An administrator's password is needed for this folder.", define)
