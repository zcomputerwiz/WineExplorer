#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# Test images only (installer/tests/test-diag.sh installs it as wex-test-busy-server.service). A wineserver that uses a
# processor without end was seen once, after an update of a machine in use, and nothing told why. This service records
# the next one while it happens: a wineserver, session 0's or a user's, that has used at least half a processor for 60
# seconds. Into /var/log/wex-test/busy-server-HHMMSS-PID.txt (written piece by piece, each on the disk at once) go:
#   - what the server does: its system calls for 3 seconds, the requests by type and by process, the messages on the
#     links between servers, what wakes it and with which timeouts; the same again 10 seconds later;
#   - where the server, the processes with the most requests and the busiest clients are (return addresses on their stacks);
#   - its open files and connections, the processes that use the processor, the journal of the last minutes.
# Only the first number of a request is read (its type) and the lengths, never its contents.
# It needs neither gdb nor strace: the images have none. It costs little: every 5 seconds the processor time of the
# wineservers, and a trace ends after 3 seconds or 20000 system calls. A server is recorded once in 10 minutes, and at
# most 6 records are made in one start of the machine.
#
#   wex-busy-server.py watch            the service
#   wex-busy-server.py now PID          one record at once, on the standard output too
#   wex-busy-server.py resolve FILE [ROOT [SERVER_PROTOCOL_H]]
#                                       on the test host: FILE with the names of the request types, and of the functions
#                                       (addr2line, from the guest's files under ROOT)
#   wex-busy-server.py trace|stack PID  parts of a record, in a process of their own: when it ends, the kernel lets go
#                                       of the traced thread
import collections
import ctypes
import glob
import os
import pwd
import re
import signal
import struct
import subprocess
import sys
import time

LOGDIR = "/var/log/wex-test"
WINDOW = float(os.environ.get("WEX_BUSY_WINDOW", "60"))   # seconds that a server has to be busy
SHARE = float(os.environ.get("WEX_BUSY_SHARE", "0.5"))    # of one processor
STEP = 5
AGAIN = 600
RECORDS = 6
TRACE_SECONDS = 3.0
TRACE_CALLS = 20000
HZ = os.sysconf("SC_CLK_TCK")


# ---- /proc ----

def read(path, size=-1):
    try:
        with open(path, "rb") as f:
            return f.read(size)
    except OSError:
        return b""


def stat(path):
    """comm, state, parent, ticks used, start time; None when it is gone"""
    data = read(path).decode("utf-8", "replace")
    if ")" not in data:
        return None
    f = data[data.rindex(")") + 2:].split()
    return data[data.index("(") + 1:data.rindex(")")], f[0], int(f[1]), int(f[11]) + int(f[12]), f[19]


def pids():
    return [int(e) for e in os.listdir("/proc") if e.isdigit()]


def name(pid):
    try:
        user = pwd.getpwuid(os.stat("/proc/%d" % pid).st_uid).pw_name
    except (OSError, KeyError):
        user = "?"
    cmd = read("/proc/%d/cmdline" % pid, 300).replace(b"\0", b" ").decode("utf-8", "replace").strip()
    s = stat("/proc/%d/stat" % pid)
    return "%d %s %s" % (pid, user, cmd[:90] or ("[%s]" % s[0] if s else "gone"))


def link(pid, fd):
    try:
        return os.readlink("/proc/%d/fd/%s" % (pid, fd))
    except OSError:
        return "?"


def hottest_thread(pid):
    """the thread of pid that uses the processor (over a fifth of a second)"""
    def snap():
        t = {}
        for tid in glob.glob("/proc/%d/task/[0-9]*" % pid):
            s = stat(tid + "/stat")
            if s:
                t[int(tid.rsplit("/", 1)[1])] = s[3]
        return t
    a = snap()
    if len(a) <= 1:
        return pid
    time.sleep(0.2)
    b = snap()
    return max(b, key=lambda t: (b[t] - a.get(t, 0), t == pid)) if b else pid


def holders(links, but):
    """who else has these pipes open: {link: [pid]}"""
    found = collections.defaultdict(list)
    for pid in pids():
        if pid == but:
            continue
        try:
            fds = os.listdir("/proc/%d/fd" % pid)
        except OSError:
            continue
        for fd in fds:
            l = link(pid, fd)
            if l in links and pid not in found[l]:
                found[l].append(pid)
    return found


# ---- ptrace ----

libc = ctypes.CDLL(None, use_errno=True)
libc.ptrace.argtypes = [ctypes.c_long, ctypes.c_long, ctypes.c_void_p, ctypes.c_void_p]
libc.ptrace.restype = ctypes.c_long
PTRACE_DETACH, PTRACE_SYSCALL, PTRACE_SEIZE, PTRACE_INTERRUPT, PTRACE_LISTEN = 17, 24, 0x4206, 0x4207, 0x4208
PTRACE_GET_SYSCALL_INFO = 0x420e
O_TRACESYSGOOD = 1
WALL = 0x40000000
EVENT_STOP = 128
STOPS = (signal.SIGSTOP, signal.SIGTSTP, signal.SIGTTIN, signal.SIGTTOU)


def ptrace(request, tid, addr=0, data=0):
    r = libc.ptrace(request, tid, addr, data)
    if r == -1:
        e = ctypes.get_errno()
        raise OSError(e, os.strerror(e))
    return r


def syscall_info(tid):
    """op (1 entry, 2 exit, 0 other), instruction pointer, stack pointer, the rest"""
    buf = ctypes.create_string_buffer(128)
    ptrace(PTRACE_GET_SYSCALL_INFO, tid, len(buf), ctypes.addressof(buf))
    op, ip, sp = struct.unpack_from("<B7xQQ", buf.raw)
    return op, ip, sp, buf.raw[24:]


def let_go(tid, sig=0):
    """detach; the thread has to be stopped for it"""
    try:
        ptrace(PTRACE_DETACH, tid, 0, sig)
        return
    except OSError:
        pass
    try:
        ptrace(PTRACE_INTERRUPT, tid)
        os.waitpid(tid, WALL)
        ptrace(PTRACE_DETACH, tid)
    except OSError:
        pass   # it has ended, or the end of this process lets it go


CALLS = {0: "read", 1: "write", 3: "close", 7: "poll", 9: "mmap", 11: "munmap", 13: "rt_sigaction", 14: "rt_sigprocmask", 16: "ioctl",
         17: "pread64", 18: "pwrite64", 19: "readv", 20: "writev", 39: "getpid", 45: "recvfrom", 46: "sendmsg", 47: "recvmsg",
         72: "fcntl", 202: "futex", 228: "clock_gettime", 232: "epoll_wait", 233: "epoll_ctl", 234: "tgkill", 257: "openat",
         262: "newfstatat", 271: "ppoll", 281: "epoll_pwait", 441: "epoll_pwait2", 5: "fstat", 8: "lseek", 62: "kill",
         101: "ptrace", 310: "process_vm_readv", 311: "process_vm_writev", 77: "ftruncate", 32: "dup", 293: "pipe2", 74: "fsync"}
LINK_MAGIC = 0x58305857   # include/wine/wex_session0.h, WEX_X_MAGIC


def trace(pid):
    tid = hottest_thread(pid)
    mem = open("/proc/%d/mem" % pid, "rb", 0)

    def peek(addr, size):
        try:
            mem.seek(addr)
            return mem.read(size)
        except (OSError, ValueError, OverflowError):
            return b""

    calls, results = collections.Counter(), collections.Counter()
    requests, timeouts, wakes = collections.Counter(), collections.Counter(), collections.Counter()
    messages = collections.Counter()
    left = {}         # fd: the bytes of a request's data that still have to come
    names = {}        # fd: what it is
    epfds = set()
    woken = idle = total = 0
    done = [False]

    def enough(*_):
        done[0] = True
        try:
            ptrace(PTRACE_INTERRUPT, tid)
        except OSError:
            pass

    def what(fd):
        if fd not in names:
            names[fd] = link(pid, fd)
        return names[fd]

    signal.signal(signal.SIGALRM, enough)
    ptrace(PTRACE_SEIZE, tid, 0, O_TRACESYSGOOD)
    start = time.monotonic()
    signal.setitimer(signal.ITIMER_REAL, TRACE_SECONDS)
    ptrace(PTRACE_INTERRUPT, tid)
    entry = None
    while True:
        try:
            _, status = os.waitpid(tid, WALL)
        except ChildProcessError:
            print("the thread has ended")
            return
        if not os.WIFSTOPPED(status):
            print("the server has ended (status %#x)" % status)
            return
        sig, event, deliver, go = os.WSTOPSIG(status), status >> 16, 0, PTRACE_SYSCALL
        if sig == signal.SIGTRAP | 0x80:
            op, _, _, rest = syscall_info(tid)
            if op == 1:
                entry = struct.unpack_from("<7Q", rest)
                total += 1
                calls[entry[0]] += 1
                nr, a = entry[0], entry[1:]
                if nr in (232, 281):
                    timeouts["%d ms" % ctypes.c_int(a[3] & 0xffffffff).value] += 1
                elif nr == 441:
                    ts = peek(a[3], 16) if a[3] else b""
                    timeouts["%.1f ms" % (lambda s, n: s * 1e3 + n / 1e6)(*struct.unpack("<qq", ts)) if len(ts) == 16 else "none"] += 1
                elif nr == 3:
                    names.pop(a[0], None)
                    left.pop(a[0], None)
            elif op == 2 and entry:
                nr, a = entry[0], entry[1:]
                ret = struct.unpack_from("<q", rest)[0]
                if ret < 0:
                    results["%s: error %d" % (CALLS.get(nr, nr), -ret)] += 1
                if nr in (232, 281, 441):
                    epfds.add(a[0])
                    if ret > 0:
                        woken += 1
                        ev = peek(a[1], 12 * min(ret, 128))
                        for i in range(len(ev) // 12):
                            e, data = struct.unpack_from("<IQ", ev, 12 * i)
                            wakes[(a[0], data, e)] += 1
                    elif not ret:
                        idle += 1
                elif nr == 0 and ret > 0:
                    fd = a[0]
                    if left.get(fd):
                        left[fd] = max(0, left[fd] - ret)
                    elif ret == a[2] and 48 <= ret <= 256 and what(fd).startswith("pipe:"):   # union generic_request
                        head = peek(a[1], 8)
                        if len(head) == 8:
                            req, size = struct.unpack("<iI", head)
                            requests[(fd, what(fd), req)] += 1
                            if size:
                                left[fd] = size
                elif nr in (46, 47) and ret > 0:
                    msg = peek(a[1], 32)
                    vec = peek(struct.unpack_from("<Q", msg, 16)[0], 8) if len(msg) == 32 else b""
                    head = peek(struct.unpack("<Q", vec)[0], 20) if len(vec) == 8 else b""
                    way = "sent" if nr == 46 else "received"
                    if len(head) == 20 and struct.unpack_from("<I", head)[0] == LINK_MAGIC:
                        _, _, kind, _, st = struct.unpack("<5I", head)
                        messages["%s type %d%s, status %#x, on %d (%s)" % (way, kind & 0x7fffffff, " (reply)" if kind >> 31 else "", st,
                                                                           a[0], what(a[0]))] += 1
                    else:
                        messages["%s another message on %d (%s)" % (way, a[0], what(a[0]))] += 1
                entry = None
        elif event == EVENT_STOP:
            if sig in STOPS:
                go = PTRACE_LISTEN   # a stopped process stays stopped
        else:
            deliver = sig
        if done[0] or total >= TRACE_CALLS:
            signal.setitimer(signal.ITIMER_REAL, 0)
            let_go(tid, deliver)
            break
        try:
            ptrace(go, tid, 0, deliver)
        except OSError:
            continue   # it was killed: the next wait tells
    took = time.monotonic() - start

    data_fd = {}
    for ep in epfds:
        for m in re.finditer(r"tfd:\s*(\d+) events:\s*([0-9a-f]+) data:\s*([0-9a-f]+)", read("/proc/%d/fdinfo/%d" % (pid, ep)).decode()):
            data_fd[(ep, int(m[3], 16))] = int(m[1])
    print("thread %d, %.1f s, %d system calls%s; woken %d times, %d times by a timeout"
          % (tid, took, total, " (the most a trace takes)" if total >= TRACE_CALLS else "", woken, idle))
    print("system calls: " + ", ".join("%s %d" % (CALLS.get(n, n), c) for n, c in calls.most_common(14)))
    if results:
        print("errors: " + ", ".join("%s x %d" % x for x in results.most_common(8)))
    if timeouts:
        print("timeouts asked for: " + ", ".join("%s x %d" % x for x in timeouts.most_common(6)))
    if wakes:
        print("woken by:")
        for (ep, data, e), c in wakes.most_common(12):
            fd = data_fd.get((ep, data))
            print("  %6d  events %#x, descriptor %s (%s)" % (c, e, "closed since" if fd is None else fd, "?" if fd is None else link(pid, fd)))
    kinds = collections.Counter()
    for (fd, pipe, req), c in requests.items():
        kinds[req] += c
    print("requests: %d" % sum(kinds.values()))
    for req, c in kinds.most_common(16):
        print("  %6d  request %d" % (c, req))
    who = holders({pipe for _, pipe, _ in requests}, pid)
    clients, detail = collections.Counter(), collections.defaultdict(collections.Counter)
    for (fd, pipe, req), c in requests.items():
        p = (who.get(pipe) or [0])[0]
        clients[p] += c
        detail[p][req] += c
    if clients:
        print("requests by process:")
    for p, c in clients.most_common(10):
        print("  %6d  %s: %s" % (c, name(p) if p else "a process that has ended",
                                 ", ".join("request %d x %d" % x for x in detail[p].most_common(6))))
    if messages:
        print("messages on sockets (the links between servers):")
        for m, c in messages.most_common(16):
            print("  %6d  %s" % (c, m))
    print("CLIENTS " + " ".join(str(p) for p, _ in clients.most_common(3) if p))


def stack(pid, times=3):
    """where the busiest thread is: the instruction pointer and what looks like return addresses on its stack"""
    tid = hottest_thread(pid)
    maps = []
    for l in read("/proc/%d/maps" % pid).decode("utf-8", "replace").splitlines():
        f = l.split(None, 5)
        if "x" in f[1]:
            lo, hi = (int(x, 16) for x in f[0].split("-"))
            maps.append((lo, hi, int(f[2], 16), f[5] if len(f) > 5 else "anonymous"))

    def where(addr):
        for lo, hi, off, path in maps:
            if lo <= addr < hi:
                return "%s +%#x" % (path, addr - lo + off)
        return None

    s = stat("/proc/%d/task/%d/stat" % (pid, tid))
    print("%s, thread %d%s" % (name(pid), tid, ", state %s, waits in %s" % (s[1], read("/proc/%d/task/%d/wchan" % (pid, tid)).decode() or "-") if s else ""))
    signal.signal(signal.SIGALRM, lambda *_: os._exit(3))   # the thread does not stop: the end of this process lets it go
    signal.alarm(10)
    ptrace(PTRACE_SEIZE, tid, 0, O_TRACESYSGOOD)
    seen = collections.OrderedDict()
    with open("/proc/%d/mem" % pid, "rb", 0) as mem:
        def peek(addr, size):
            try:
                mem.seek(addr)
                return mem.read(size)
            except (OSError, ValueError, OverflowError):
                return b""
        for i in range(times):
            ptrace(PTRACE_INTERRUPT, tid)
            _, status = os.waitpid(tid, WALL)
            if not os.WIFSTOPPED(status):
                print("it has ended")
                return
            _, ip, sp, _ = syscall_info(tid)
            lines = ["    at %s" % (where(ip) or "%#x" % ip)]

            def walk(sp, most):
                """the return addresses above sp; in a Windows program's system call, the caller's stack too"""
                data = peek(sp, 8192) or peek(sp, 4096 - sp % 4096)
                words = [w for w, in struct.iter_unpack("<Q", data[:len(data) // 8 * 8])]
                for i, addr in enumerate(words):
                    if len(lines) >= most:
                        return
                    w = where(addr)
                    if not w:
                        continue
                    # ntdll's struct syscall_frame: rip, cs, eflags, rsp of the Windows side
                    if words[i + 1:i + 2] == [0x33] and len(words) > i + 3 and peek(words[i + 3], 8):
                        lines.append("    from %s" % w)
                        lines.append("    (the Windows side)")
                        walk(words[i + 3], len(lines) + 20)
                        return
                    b = peek(addr - 7, 7)   # is there a call before it?
                    if len(b) == 7 and (b[2] == 0xe8 or any(b[k] == 0xff and b[k + 1] & 0x38 == 0x10 for k in (0, 1, 3, 4, 5))):
                        lines.append("    from %s" % w)

            walk(sp, 24)
            sig, event = os.WSTOPSIG(status), status >> 16
            ptrace(PTRACE_LISTEN if event == EVENT_STOP and sig in STOPS else 7, tid, 0, 0 if event == EVENT_STOP else sig)
            text = "\n".join(lines)
            seen[text] = seen.get(text, 0) + 1
            time.sleep(0.15)
    let_go(tid)
    for text, c in seen.items():
        print("  seen %d times:" % c if c > 1 else "  seen once:")
        print(text)


# ---- one record ----

def run(cmd, limit=20, most=40000):
    try:
        p = subprocess.run(cmd, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=limit)
        out = p.stdout.decode("utf-8", "replace")
    except subprocess.TimeoutExpired as e:
        out = (e.stdout or b"").decode("utf-8", "replace") + "\n(no answer in time: stopped)"
    except OSError as e:
        out = "cannot run %s: %s" % (cmd[0], e)
    return out.rstrip() if len(out) <= most else out[:most // 2] + "\n[...]\n" + out[-most // 2:].rstrip()


def busiest(seconds=2.0):
    def snap():
        return {p: s[3] for p in pids() for s in [stat("/proc/%d/stat" % p)] if s}
    a = snap()
    t = time.monotonic()
    time.sleep(seconds)
    b = snap()
    t = time.monotonic() - t
    use = [((b[p] - a[p]) * 100 / HZ / t, p) for p in b if p in a and b[p] > a[p]]
    return sorted(use, reverse=True)[:15]


def sockets(pid):
    """the server's sockets with the process at the other end (ss, which the images have)"""
    lines = [l.split() for l in run(["ss", "-xpnH"], most=10 ** 7).splitlines()]
    ends = {l[5]: l[-1] for l in lines if len(l) > 7}
    out = []
    for l in lines:
        if len(l) > 7 and "pid=%d," % pid in l[-1]:
            fd = re.search(r"pid=%d,fd=(\d+)" % pid, l[-1])
            other = re.search(r"pid=(\d+)", ends.get(l[7], ""))
            out.append("%6s  %s, %s waiting to be read, %s to be sent, with %s" % (
                fd[1] if fd else "?", l[4] if l[4] != "*" else "socket:[%s]" % l[5], l[2], l[3], name(int(other[1])) if other else "nobody known"))
    return "\n".join(sorted(out)[:100])


def record(pid, reason, echo=False):
    me = os.path.abspath(__file__)
    path = "%s/busy-server-%s-%d.txt" % (LOGDIR, time.strftime("%H%M%S"), pid)
    os.makedirs(LOGDIR, mode=0o755, exist_ok=True)
    fd = os.open(path, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
    with os.fdopen(fd, "w") as f:
        def put(title, text):
            f.write("##### %s\n%s\n\n" % (title, text))
            f.flush()
            os.fsync(f.fileno())
            if echo:
                print("##### %s\n%s\n" % (title, text), flush=True)
        put("a busy wineserver", "%s\n%s\n%s, up %s s, load %s" % (
            name(pid), reason, time.strftime("%F %T"), read("/proc/uptime").split()[0].decode(), read("/proc/loadavg").decode().strip()))
        first = run([sys.executable, me, "trace", str(pid)], TRACE_SECONDS + 20)
        m = re.search(r"^CLIENTS ?(.*)$", first, re.M)
        clients = [int(p) for p in m[1].split()] if m else []
        put("what it does", re.sub(r"\n?CLIENTS.*$", "", first))
        put("where it is", run([sys.executable, me, "stack", str(pid)]))
        use = busiest()
        put("who uses the processor (percent of one)", "\n".join("%6.0f  %s" % (c, name(p)) for c, p in use))
        clients += [p for c, p in use if c >= 10 and p not in clients and p != pid and link(p, "exe").rsplit("/", 1)[-1].startswith("wine")][:3]
        for p in clients[:5]:
            put("where a client is", run([sys.executable, me, "stack", str(p)]))
        time.sleep(10)
        put("what it does 10 seconds later", re.sub(r"\n?CLIENTS.*$", "", run([sys.executable, me, "trace", str(pid)], TRACE_SECONDS + 20)))
        kinds = collections.Counter(re.sub(r"\d+", "N", link(pid, fd)) for fd in (os.listdir("/proc/%d/fd" % pid) if os.path.isdir("/proc/%d/fd" % pid) else []))
        put("its open files, by kind", "\n".join("%6d  %s" % (c, k) for k, c in kinds.most_common(25)))
        put("its sockets, by descriptor", sockets(pid))
        put("all wineservers", "\n".join(name(p) + ", since %d s" % (float(read("/proc/uptime").split()[0]) - int(s[4]) / HZ)
                                          for p in sorted(pids()) for s in [stat("/proc/%d/stat" % p)] if s and s[0] == "wineserver"))
        put("the servers' lines in the journal", run(["journalctl", "-b", "--no-pager", "-o", "short", "-n", "80", "-t", "wineserver"]))
        put("session 0's unit", run(["journalctl", "-b", "--no-pager", "-o", "short", "-n", "40", "-u", "wex-session0.service"]))
        put("the journal of the last 5 minutes", run(["journalctl", "-b", "--no-pager", "-o", "short", "--since", "-5min", "-n", "400"], most=60000))
        put("session 0's log", run(["tail", "-n", "60", "/var/log/wineexplorer/session0.log"]))
        put("end of the record", time.strftime("%F %T"))
    print("WEX-BUSY-SERVER %s: %s" % (path, reason), flush=True)
    return path


def watch():
    past, recorded = {}, {}   # (pid, start time): [(when, ticks)], when
    while len(recorded) < RECORDS:
        now, alive = time.monotonic(), set()
        for pid in pids():
            s = stat("/proc/%d/stat" % pid)
            if not s or s[0] != "wineserver":
                continue
            key = (pid, s[4])
            alive.add(key)
            h = past.setdefault(key, [])
            h.append((now, s[3]))
            while len(h) > 2 and now - h[1][0] >= WINDOW:
                h.pop(0)
            took = now - h[0][0]
            use = (s[3] - h[0][1]) / HZ / took if took else 0
            if took < WINDOW or use < SHARE or now - recorded.get(key, -AGAIN) < AGAIN:
                continue
            recorded[key] = now
            try:
                record(pid, "it used %d %% of a processor over the last %d s" % (use * 100, took))
            except Exception as e:   # whatever goes wrong with one record, the watch goes on
                print("WEX-BUSY-SERVER: no whole record of %d: %r" % (pid, e), flush=True)
            past.clear()
            break
        for key in set(past) - alive:
            del past[key]
        time.sleep(STEP)
    print("WEX-BUSY-SERVER: %d records made, no more in this start of the machine" % RECORDS, flush=True)
    while True:
        time.sleep(3600)


# ---- on the test host ----

def elf_address(data, offset):
    """a file offset of an ELF file as an address, by its program headers; a PE file's by its sections"""
    if data[:4] == b"\x7fELF" and data[4] == 2:
        phoff, = struct.unpack_from("<Q", data, 32)
        size, count = struct.unpack_from("<HH", data, 54)
        for i in range(count):
            kind, _, off, vaddr, _, filesz = struct.unpack_from("<IIQQQQ", data, phoff + i * size)
            if kind == 1 and off <= offset < off + filesz:
                return vaddr + offset - off
    elif data[:2] == b"MZ":
        pe, = struct.unpack_from("<I", data, 60)
        sections, optional = struct.unpack_from("<H12xH", data, pe + 6)
        magic, = struct.unpack_from("<H", data, pe + 24)
        base, = struct.unpack_from("<Q", data, pe + 48) if magic == 0x20b else struct.unpack_from("<I", data, pe + 52)
        for i in range(sections):
            _, va, raw, ptr = struct.unpack_from("<IIII", data, pe + 24 + optional + 40 * i + 8)
            if ptr <= offset < ptr + raw:
                return base + va + offset - ptr
    return None


def resolve(path, root="/", protocol=None):
    text = open(path, encoding="utf-8", errors="replace").read()
    if protocol and os.path.isfile(protocol):
        src = open(protocol, encoding="utf-8", errors="replace").read()
        m = re.search(r"^enum request\n\{\n(.*?)\n\};", src, re.M | re.S)
        names = [n[4:] for n in re.findall(r"\bREQ_\w+", m[1])] if m else []
        text = re.sub(r"\brequest (\d+)\b", lambda r: names[int(r[1])] if int(r[1]) < len(names) else r[0], text)
    files = {}
    for m in re.finditer(r"^    (?:at|from) (/.*) \+(0x[0-9a-f]+)$", text, re.M):
        files.setdefault(m[1], set()).add(int(m[2], 16))
    found = {}
    for file, offsets in files.items():
        real = os.path.normpath(root + "/" + os.path.realpath(file if root == "/" else root + file).removeprefix(os.path.realpath(root)))
        data = read(real)
        pairs = [(o, a) for o in sorted(offsets) for a in [elf_address(data, o)] if a is not None] if data else []
        if not pairs:
            continue
        try:   # one less: the address after a call may already belong to the next line, or function
            out = subprocess.run(["addr2line", "-f", "-s", "-e", real] + ["%#x" % (a - 1) for _, a in pairs], stdin=subprocess.DEVNULL,
                                 stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, timeout=120).stdout.decode("utf-8", "replace").splitlines()
        except (OSError, subprocess.SubprocessError):
            continue
        for i, (o, _) in enumerate(pairs):
            if 2 * i + 1 < len(out) and out[2 * i] != "??":
                found[(file, o)] = "%s, %s" % (out[2 * i], out[2 * i + 1])
    text = re.sub(r"^(    (?:at|from) (/.*) \+(0x[0-9a-f]+))$",
                  lambda m: m[1] + ("  [%s]" % found[(m[2], int(m[3], 16))] if (m[2], int(m[3], 16)) in found else ""), text, flags=re.M)
    sys.stdout.write(text)


def main():
    a = sys.argv[1:]
    if a[:1] == ["watch"]:
        watch()
    elif a[:1] == ["now"] and len(a) == 2:
        record(int(a[1]), "asked for", True)
    elif a[:1] == ["trace"] and len(a) == 2:
        trace(int(a[1]))
    elif a[:1] == ["stack"] and len(a) == 2:
        stack(int(a[1]))
    elif a[:1] == ["resolve"] and 2 <= len(a) <= 4:
        resolve(*a[1:])
    else:
        print("usage: wex-busy-server.py watch | now PID | resolve FILE [ROOT [SERVER_PROTOCOL_H]]")
        return 2
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except OSError as e:
        print("stopped: %s" % e)
        sys.exit(1)
