#!/usr/bin/python3 -I
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
"""Give the folder in /home that a system before this one left to the new account of the same name (OS-146).

  wex-home-handover NAME          hand it over (nothing to do: status 0)
  wex-home-handover --pending     the same for every account whose folder still waits
  wex-home-handover --clean NAME  only take away what gives rights, in a folder that stays root's: that of a domain's
                                  accounts, before the join opens it, or one that root opens by hand
  wex-home-handover --take-back NAME   the account is about to go: the folder waits again

Setup, told to leave the file system intact, closes each folder in /home (root's, 0700) and writes the numbers that its owner had to
/home/.previous-owners (installer/textsetup/previous.c): the new system gives its numbers anew. useradd calls this for each new account
(/etc/shadow-maint/useradd-post.d), so it does not matter which program makes it.

In the folder, what has the old owner's number gets the new one's; what is somebody else's stays so, links are not followed, and a file
that has another name outside of the folder keeps its owner. No program in there runs with another account's rights any more (setuid,
setgid, capabilities), and device files are root's. The old Wine folder .wine belongs to the old machine, with
links into its folders: it goes into .wine.backup-DATE.XXXXXX, and the first logon makes a new one. The folder itself changes
last, so nobody is in there meanwhile, and what is interrupted goes on with the next call.
"""
import errno
import fcntl
import os
import pwd
import resource
import stat
import sys
import tempfile
import time

HOME = "/home"
OWNERS = ".previous-owners"
LOCK = "/run/wex-home-handover.lock"   # (not in /home, where everybody could hold a lock on the folder)


def read_owners(home):
    """{name: [(uid, gid), ...]}"""
    owners = {}
    try:
        fd = os.open(OWNERS, os.O_RDONLY | os.O_NOFOLLOW, dir_fd=home)
    except OSError:
        return owners
    with os.fdopen(fd, encoding="utf-8", errors="surrogateescape") as file:
        st = os.fstat(fd)
        if not stat.S_ISREG(st.st_mode) or st.st_uid != 0 or st.st_mode & 0o022:
            return owners
        for line in file:
            numbers, _, name = line.rstrip("\n").partition(" ")
            try:
                pairs = [tuple(map(int, pair.split(":"))) for pair in numbers.split(",")]
            except ValueError:
                continue
            if name and all(len(pair) == 2 for pair in pairs):
                owners[name] = pairs
    return owners


def write_owners(home, owners):
    if not owners:   # nothing waits any more: useradd's hook looks for the list
        try:
            os.unlink(OWNERS, dir_fd=home)
        except FileNotFoundError:
            pass
        os.fsync(home)
        return
    new = OWNERS + ".new"
    fd = os.open(new, os.O_WRONLY | os.O_CREAT | os.O_TRUNC | os.O_NOFOLLOW, 0o600, dir_fd=home)
    with os.fdopen(fd, "w", encoding="utf-8", errors="surrogateescape") as file:
        for name, pairs in owners.items():
            file.write("%s %s\n" % (",".join("%d:%d" % pair for pair in pairs), name))
        file.flush()
        os.fsync(fd)
    os.rename(new, OWNERS, src_dir_fd=home, dst_dir_fd=home)
    os.fsync(home)


def open_folder(home, name):
    if name in ("", ".", "..") or "/" in name:
        return None
    try:
        return os.open(name, os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW, dir_fd=home)
    except OSError:
        return None


def take_rights_away(here, name, st):
    """The old system's administrator could leave a program that runs as root, or a disk that anybody may write to; the account here can
    be somebody without any rights. An error ends the handover: the folder stays closed."""
    path = "/proc/self/fd/%d/%s" % (here, name)
    if stat.S_ISREG(st.st_mode):
        if st.st_mode & (stat.S_ISUID | stat.S_ISGID):
            os.chmod(name, stat.S_IMODE(st.st_mode) & 0o1777, dir_fd=here)
        try:
            os.removexattr(path, "security.capability", follow_symlinks=False)
        except OSError as error:
            if error.errno not in (errno.ENODATA, errno.ENOTSUP):
                # (an immutable file refuses this in any case: only one that has capabilities matters)
                try:
                    os.getxattr(path, "security.capability", follow_symlinks=False)
                except OSError as none:
                    if none.errno == errno.ENODATA:
                        return
                raise
    elif stat.S_ISCHR(st.st_mode) or stat.S_ISBLK(st.st_mode):
        os.chown(name, 0, 0, dir_fd=here, follow_symlinks=False)
        os.chmod(name, 0o600, dir_fd=here)


def walk(folder):
    def unreadable(error):
        raise error
    return os.fwalk(".", onerror=unreadable, dir_fd=folder, follow_symlinks=False)


def change_inside(folder, uids, gids, uid, gid):
    """The number of files that keep their old owner. Nobody else is in here: the folder is root's, 0700, so a name stays what it is."""
    left = 0
    several = {}   # inode: [names there are, names seen, one of them, uid, gid]
    device = os.fstat(folder).st_dev

    for path, dirs, files, here in walk(folder):
        for name in dirs + files:
            st = os.stat(name, dir_fd=here, follow_symlinks=False)
            if st.st_dev != device:
                if name in dirs:
                    dirs.remove(name)
                continue
            take_rights_away(here, name, st)
            if stat.S_ISCHR(st.st_mode) or stat.S_ISBLK(st.st_mode):
                continue
            new_uid = uid if st.st_uid in uids and st.st_uid != uid else -1
            new_gid = gid if st.st_gid in gids and st.st_gid != gid else -1
            if new_uid == new_gid == -1:
                continue
            if not stat.S_ISDIR(st.st_mode) and st.st_nlink > 1:
                several.setdefault(st.st_ino, [st.st_nlink, 0, os.path.join(path, name), new_uid, new_gid])[1] += 1
                continue
            try:
                os.chown(name, new_uid, new_gid, dir_fd=here, follow_symlinks=False)
            except PermissionError:   # immutable (chattr +i)
                left += 1
    # all names of a file are in here (a git clone beside its source, a package cache): it is in no other place
    for links, seen, name, new_uid, new_gid in several.values():
        try:
            if seen != links:
                left += 1
            else:
                os.chown(name, new_uid, new_gid, dir_fd=folder, follow_symlinks=False)
        except OSError as error:
            if error.errno not in (errno.EPERM, errno.ENAMETOOLONG):
                raise
            left += 1
    return left


def wine_folder_aside(folder, uid, gid):
    try:
        os.stat(".wine", dir_fd=folder, follow_symlinks=False)
    except FileNotFoundError:
        return None
    path = tempfile.mkdtemp(prefix=".wine.backup-%s." % time.strftime("%Y%m%d-%H%M%S"), dir="/proc/self/fd/%d" % folder)
    backup = os.path.basename(path)
    os.chown(backup, uid, gid, dir_fd=folder, follow_symlinks=False)
    os.rename(".wine", backup + "/prefix", src_dir_fd=folder, dst_dir_fd=folder)
    return backup


def hand_over(home, name):
    owners = read_owners(home)
    if name not in owners:
        return
    account = pwd.getpwnam(name)
    if account.pw_dir != "%s/%s" % (HOME, name) or account.pw_uid == 0:
        return
    folder = open_folder(home, name)
    if folder is None or os.fstat(folder).st_uid != 0:   # it is gone, or somebody's by now
        del owners[name]
        write_owners(home, owners)
        return
    uid, gid = account.pw_uid, account.pw_gid
    # its new number, too, before anything changes: another account may finish what is interrupted here
    if (uid, gid) not in owners[name]:
        owners[name].append((uid, gid))
        write_owners(home, owners)
    left = change_inside(folder, {u for u, _ in owners[name] if u}, {g for _, g in owners[name] if g}, uid, gid)
    backup = wine_folder_aside(folder, uid, gid)
    if pwd.getpwnam(name).pw_uid != uid:   # deleted and made again meanwhile; the number can be somebody else's by now
        raise OSError(errno.EAGAIN, "the account has changed")
    os.fchown(folder, uid, gid)
    os.fsync(folder)
    del owners[name]
    write_owners(home, owners)
    print("%s/%s, from the system before this one, belongs to the new account now." % (HOME, name))
    if backup:
        print("Its old Wine folder is in %s/%s/%s." % (HOME, name, backup))
    if left:
        print("%d files keep their old owner: they have another name elsewhere or cannot be changed." % left)


def clean(home, name):
    """The owners stay as they are, and so does the folder. Only in a closed one nobody can put something else at a name meanwhile."""
    folder = open_folder(home, name)
    if folder is None:
        return
    st = os.fstat(folder)
    if st.st_uid != 0 or st.st_mode & 0o077:
        raise OSError(errno.EPERM, "the folder is open; close it first (root's, 0700)")
    for path, dirs, files, here in walk(folder):
        for name in dirs + files:
            entry = os.stat(name, dir_fd=here, follow_symlinks=False)
            if entry.st_dev != st.st_dev:
                if name in dirs:
                    dirs.remove(name)
                continue
            take_rights_away(here, name, entry)
    os.fsync(folder)


def take_back(home, name):
    folder = open_folder(home, name)
    if folder is None:
        return
    st = os.fstat(folder)
    if st.st_uid == 0:
        return
    owners = read_owners(home)
    owners[name] = [(st.st_uid, st.st_gid)]
    write_owners(home, owners)
    os.fchown(folder, 0, 0)
    os.fchmod(folder, 0o700)
    os.fsync(folder)


def main(argv):
    try:
        home = os.open(HOME, os.O_RDONLY | os.O_DIRECTORY)
    except OSError:
        return 0
    # one at a time: two accounts made at the same moment would each write the list without what the other one did
    lock = os.open(LOCK, os.O_RDWR | os.O_CREAT | os.O_NOFOLLOW, 0o600)
    fcntl.flock(lock, fcntl.LOCK_EX)
    if argv == ["--pending"]:
        accounts = {entry.pw_name for entry in pwd.getpwall()}
        names, action = [name for name in read_owners(home) if name in accounts], hand_over
    elif len(argv) == 2 and argv[0] == "--clean":
        names, action = argv[1:], clean
    elif len(argv) == 2 and argv[0] == "--take-back":
        names, action = argv[1:], take_back
    elif len(argv) == 1 and not argv[0].startswith("-"):
        names, action = argv, hand_over
    else:
        print(__doc__.split("\n\n")[1], file=sys.stderr)
        return 2
    # a folder in a folder in a folder...: each open one takes a descriptor
    limit = resource.getrlimit(resource.RLIMIT_NOFILE)[1]
    resource.setrlimit(resource.RLIMIT_NOFILE, (limit, limit))
    status = 0
    for name in names:
        try:
            action(home, name)
        except (OSError, KeyError) as error:
            print("wex-home-handover: %s: %s" % (name, error), file=sys.stderr)
            status = 1
    return status


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
