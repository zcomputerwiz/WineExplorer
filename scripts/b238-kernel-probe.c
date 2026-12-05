/*
 * WineExplorer Desktop Environment - B238 WO-0b kernel enforcement probe (docs/PROTECTED_PROCESSES_WORK_ORDERS.md)
 *
 * Copyright 2026 WineExplorer Desktop Environment Project
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
/* B238 WO-0b: kernel enforcement probe. Runs as /init in a QEMU guest on Debian 13's packaged kernel.
 * Own test program; touches only its own processes. Prints one line per row: "ROW <name>: <result> [PASS|FAIL]".
 * Unprivileged identity for tests: uid/gid 65534 (nobody); "the server" is a process of that uid outside any
 * Landlock domain and without the filter, as session 0's wineserver is. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <sched.h>
#include <signal.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <linux/audit.h>
#include <linux/capability.h>
#include <linux/filter.h>
#include <linux/landlock.h>
#include <linux/magic.h>
#include <linux/seccomp.h>
#include <linux/securebits.h>
#include <linux/userfaultfd.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/mount.h>
#include <poll.h>
#include <sys/prctl.h>
#include <sys/ptrace.h>
#include <sys/reboot.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <sys/syscall.h>
#include <sys/uio.h>
#include <sys/wait.h>

#define NOBODY 65534
static int fails;

static void row(const char *name, int ok, const char *fmt, ...)
{
    char buf[512]; va_list ap;
    va_start(ap, fmt); vsnprintf(buf, sizeof(buf), fmt, ap); va_end(ap);
    printf("ROW %s: %s %s\n", name, buf, ok ? "PASS" : "FAIL");
    fflush(stdout);
    if (!ok) fails++;
}

/* ---------- credential transition (design §2, X6, X12) ---------- */
static int capget_all(struct __user_cap_data_struct d[2])
{
    struct __user_cap_header_struct h = { _LINUX_CAPABILITY_VERSION_3, 0 };
    return syscall(SYS_capget, &h, d);
}
static int capset_all(struct __user_cap_data_struct d[2])
{
    struct __user_cap_header_struct h = { _LINUX_CAPABILITY_VERSION_3, 0 };
    return syscall(SYS_capset, &h, d);
}
static int read_status_hex(const char *key, unsigned long long *v)
{
    FILE *f = fopen("/proc/self/status", "r"); char line[256]; size_t n = strlen(key); int ok = -1;
    if (!f) return -1;
    while (fgets(line, sizeof(line), f))
        if (!strncmp(line, key, n)) { *v = strtoull(line + n, NULL, 16); ok = 0; break; }
    fclose(f);
    return ok;
}
static int read_status_dec(const char *key, unsigned long long *v)
{
    FILE *f = fopen("/proc/self/status", "r"); char line[256]; size_t n = strlen(key); int ok = -1;
    if (!f) return -1;
    while (fgets(line, sizeof(line), f))
        if (!strncmp(line, key, n)) { *v = strtoull(line + n, NULL, 10); ok = 0; break; }
    fclose(f);
    return ok;
}

/* returns 0 on success, or the 1-based failing step */
static int transition(uid_t u, gid_t g, int explicit_zero)
{
    struct __user_cap_data_struct d[2];
    gid_t groups[1] = { g };
    unsigned long long v; int cap; uid_t r, e, s; gid_t rg, eg, sg; gid_t got[8]; int n;
    if (prctl(PR_GET_SECUREBITS) != 0) return 1;
    if (setresgid(g, g, g) || setgroups(1, groups)) return 1;
    if (prctl(PR_CAP_AMBIENT, PR_CAP_AMBIENT_CLEAR_ALL, 0, 0, 0)) return 2;
    if (capget_all(d)) return 2;
    d[0].inheritable = d[1].inheritable = 0;
    if (capset_all(d)) return 2;
    for (cap = 0; cap <= CAP_LAST_CAP; cap++)
        if (prctl(PR_CAPBSET_DROP, cap, 0, 0, 0) && errno != EINVAL) return 2;
    if (prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0)) return 3;
    if (setresuid(u, u, u)) return 4;
    if (explicit_zero) { memset(d, 0, sizeof(d)); if (capset_all(d)) return 4; }
    if (getresuid(&r, &e, &s) || r != u || e != u || s != u) return 5;
    if (getresgid(&rg, &eg, &sg) || rg != g || eg != g || sg != g) return 5;
    n = getgroups(8, got); if (n != 1 || got[0] != g) return 5;
    if (capget_all(d) || d[0].permitted || d[1].permitted || d[0].effective || d[1].effective || d[0].inheritable ||
        d[1].inheritable) return 5;
    if (prctl(PR_GET_SECUREBITS) != 0) return 5;
    if (read_status_hex("CapBnd:", &v) || v) return 5;
    if (read_status_hex("CapAmb:", &v) || v) return 5;
    if (read_status_dec("NoNewPrivs:", &v) || v != 1) return 5;
    return 0;
}

static void test_transition(void)
{
    pid_t p; int st;
    /* correct order */
    if (!(p = fork())) _exit(transition(NOBODY, NOBODY, 1));
    waitpid(p, &st, 0);
    row("x6_order_correct", WIFEXITED(st) && WEXITSTATUS(st) == 0, "exit %d", WEXITSTATUS(st));
    /* without the explicit zeroing: the kernel's fixup alone must clear permitted/effective */
    if (!(p = fork())) _exit(transition(NOBODY, NOBODY, 0));
    waitpid(p, &st, 0);
    row("x6_setuid_fixup_clears_caps", WIFEXITED(st) && WEXITSTATUS(st) == 0, "exit %d", WEXITSTATUS(st));
    /* draft 10's wrong order: zero every set first, then try the bounding drop and setresuid */
    if (!(p = fork()))
    {
        struct __user_cap_data_struct d[2]; int r1, r2;
        memset(d, 0, sizeof(d));
        capset_all(d);
        r1 = prctl(PR_CAPBSET_DROP, CAP_SYS_ADMIN, 0, 0, 0);
        r2 = setresuid(NOBODY, NOBODY, NOBODY);
        _exit((r1 != 0 ? 1 : 0) | (r2 != 0 ? 2 : 0));
    }
    waitpid(p, &st, 0);
    row("x6_wrong_order_fails_closed", WIFEXITED(st) && WEXITSTATUS(st) == 3,
        "bounding drop %s, setresuid %s", (WEXITSTATUS(st) & 1) ? "refused" : "ok",
        (WEXITSTATUS(st) & 2) ? "refused" : "ok");
    /* X12: with SECBIT_NO_SETUID_FIXUP inherited, step 1 refuses */
    if (!(p = fork()))
    {
        if (prctl(PR_SET_SECUREBITS, SECBIT_NO_SETUID_FIXUP)) _exit(100);
        _exit(transition(NOBODY, NOBODY, 1));
    }
    waitpid(p, &st, 0);
    row("x12_securebits_refused_at_step1", WIFEXITED(st) && WEXITSTATUS(st) == 1, "exit %d", WEXITSTATUS(st));
    /* X12: what the fixup would leave without the check: caps survive setresuid */
    if (!(p = fork()))
    {
        struct __user_cap_data_struct d[2];
        if (prctl(PR_SET_SECUREBITS, SECBIT_NO_SETUID_FIXUP)) _exit(100);
        if (setresuid(NOBODY, NOBODY, NOBODY)) _exit(101);
        capget_all(d);
        _exit(d[0].permitted ? 1 : 0);
    }
    waitpid(p, &st, 0);
    row("x12_no_setuid_fixup_keeps_caps", WIFEXITED(st) && WEXITSTATUS(st) == 1,
        "permitted %s after setresuid", WEXITSTATUS(st) == 1 ? "kept" : "cleared");
}

/* ---------- Landlock signal scope ---------- */
static int scope_self(void)
{
    struct landlock_ruleset_attr a; int fd;
    memset(&a, 0, sizeof(a));
    a.scoped = LANDLOCK_SCOPE_SIGNAL;
    fd = syscall(SYS_landlock_create_ruleset, &a, sizeof(a), 0);
    if (fd < 0) return -1;
    if (syscall(SYS_landlock_restrict_self, fd, 0)) { close(fd); return -1; }
    close(fd);
    return 0;
}

/* ---------- seccomp filter (design §2, K2, K6, V8) ---------- */
#define LDW(off) BPF_STMT(BPF_LD | BPF_W | BPF_ABS, (off))
#define JEQ(k, t, f) BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, (k), (t), (f))
#define RET(v) BPF_STMT(BPF_RET | BPF_K, (v))
#define ARG0 offsetof(struct seccomp_data, args[0])
#define ARG1 offsetof(struct seccomp_data, args[1])
#define NR offsetof(struct seccomp_data, nr)
#define EPERM_ (SECCOMP_RET_ERRNO | EPERM)
#define ENOSYS_ (SECCOMP_RET_ERRNO | ENOSYS)

/* The filter is built with a tiny assembler (labels resolved after emission). */
struct prog { struct sock_filter f[512]; int n; int fix[64][2]; int nfix; int lab[64]; };
static void emit(struct prog *p, struct sock_filter x) { p->f[p->n++] = x; }
static void jeq_to(struct prog *p, unsigned k, int label)   /* jump to label if A == k, else next */
{
    p->fix[p->nfix][0] = p->n; p->fix[p->nfix][1] = label; p->nfix++;
    emit(p, (struct sock_filter)BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, k, 0, 0));
}
static void jmp_to(struct prog *p, int label)
{
    p->fix[p->nfix][0] = p->n; p->fix[p->nfix][1] = label; p->nfix++;
    emit(p, (struct sock_filter)BPF_STMT(BPF_JMP | BPF_JA, 0));
}
static void here(struct prog *p, int label) { p->lab[label] = p->n; }
static void link_prog(struct prog *p)
{
    int i;
    for (i = 0; i < p->nfix; i++)
    {
        int at = p->fix[i][0], to = p->lab[p->fix[i][1]];
        if (BPF_OP(p->f[at].code) == BPF_JA) p->f[at].k = to - at - 1;
        else { p->f[at].jt = to - at - 1; p->f[at].jf = 0; }
    }
}
enum { L_SELF0, L_SELF1, L_NOSYS, L_IOCTL, L_I386, L_ALLOW, L_EPERM, L_KILL };

static void arch_block(struct prog *p, const unsigned *self0, int n0, const unsigned *self1, int n1,
                       const unsigned *nosys, int nn, unsigned ioctl_nr, int base)
{
    int i;
    emit(p, (struct sock_filter)LDW(NR));
    for (i = 0; i < n0; i++) jeq_to(p, self0[i], base + L_SELF0);
    for (i = 0; i < n1; i++) jeq_to(p, self1[i], base + L_SELF1);
    for (i = 0; i < nn; i++) jeq_to(p, nosys[i], base + L_NOSYS);
    jeq_to(p, ioctl_nr, base + L_IOCTL);
    emit(p, (struct sock_filter)RET(SECCOMP_RET_ALLOW));
    here(p, base + L_SELF0);
    emit(p, (struct sock_filter)LDW(ARG0)); jeq_to(p, 0, base + L_ALLOW); emit(p, (struct sock_filter)RET(EPERM_));
    here(p, base + L_SELF1);
    emit(p, (struct sock_filter)LDW(ARG1)); jeq_to(p, 0, base + L_ALLOW); emit(p, (struct sock_filter)RET(EPERM_));
    here(p, base + L_NOSYS); emit(p, (struct sock_filter)RET(ENOSYS_));
    here(p, base + L_IOCTL);
    emit(p, (struct sock_filter)LDW(ARG1));
    emit(p, (struct sock_filter)BPF_STMT(BPF_ALU | BPF_AND | BPF_K, 0xff00));
    jeq_to(p, 0xaa00, base + L_EPERM);
    emit(p, (struct sock_filter)RET(SECCOMP_RET_ALLOW));
    here(p, base + L_ALLOW); emit(p, (struct sock_filter)RET(SECCOMP_RET_ALLOW));
    here(p, base + L_EPERM); emit(p, (struct sock_filter)RET(EPERM_));
}

static int install_filter2(void)
{
    static struct prog p;
    /* x86_64 numbers */
    static const unsigned s0_64[] = { 302 /*prlimit64*/, 203 /*sched_setaffinity*/, 144 /*sched_setscheduler*/,
        142 /*sched_setparam*/, 314 /*sched_setattr*/, 310 /*process_vm_readv*/, 311 /*process_vm_writev*/,
        312 /*kcmp*/, 440 /*process_madvise*/, 448 /*process_mrelease*/, 256 /*migrate_pages*/, 279 /*move_pages*/ };
    static const unsigned s1_64[] = { 141 /*setpriority*/, 251 /*ioprio_set*/ };
    static const unsigned ns_64[] = { 425, 426, 427 /*io_uring_**/, 323 /*userfaultfd*/ };
    /* i386 numbers */
    static const unsigned s0_32[] = { 340, 241, 156, 154, 351, 347, 348, 349, 440, 448, 294, 317 };
    static const unsigned s1_32[] = { 97, 289 };
    static const unsigned ns_32[] = { 425, 426, 427, 374 };
    struct sock_fprog fp;
    memset(&p, 0, sizeof(p));
    emit(&p, (struct sock_filter)LDW(offsetof(struct seccomp_data, arch)));
    jeq_to(&p, AUDIT_ARCH_I386, L_I386);
    jeq_to(&p, AUDIT_ARCH_X86_64, 20);
    emit(&p, (struct sock_filter)RET(SECCOMP_RET_KILL_PROCESS));      /* any other arch */
    here(&p, 20);
    /* x32 numbers on the x86_64 arch */
    emit(&p, (struct sock_filter)LDW(NR));
    p.fix[p.nfix][0] = p.n; p.fix[p.nfix][1] = 21; p.nfix++;
    emit(&p, (struct sock_filter)BPF_JUMP(BPF_JMP | BPF_JGE | BPF_K, 0x40000000, 0, 0));
    arch_block(&p, s0_64, 12, s1_64, 2, ns_64, 4, 16 /*ioctl*/, 30);
    here(&p, 21); emit(&p, (struct sock_filter)RET(EPERM_));
    here(&p, L_I386);
    arch_block(&p, s0_32, 12, s1_32, 2, ns_32, 4, 54 /*ioctl*/, 40);
    link_prog(&p);
    fp.len = p.n; fp.filter = p.f;
    return prctl(PR_SET_SECCOMP, SECCOMP_MODE_FILTER, &fp, 0, 0);
}

/* ---------- process helpers ---------- */
static volatile sig_atomic_t g_usr1, g_io;
static int g_report_fd = -1;
static void on_usr1(int s) { (void)s; g_usr1++; }
static void on_io(int s) { (void)s; g_io++; }
static void on_term(int s)
{
    int v[2] = { g_usr1, g_io }; (void)s;
    if (g_report_fd >= 0) { if (write(g_report_fd, v, sizeof(v)) < 0) {} }
    _exit(0);
}

/* a target: drops to nobody, optional domain, optional non-dumpable; counts SIGUSR1/SIGIO; reports on SIGTERM.
 * It maps one private read-only page holding "orig" and sends its address and the page through 'ctl'. */
struct target { pid_t pid; int rep; int ctl; unsigned long page; };
static struct target start_target(int domain, int dumpable, int newpgrp)
{
    int r[2], c[2]; struct target t; pid_t p;
    if (pipe(r) || socketpair(AF_UNIX, SOCK_STREAM, 0, c)) exit(2);
    p = fork();
    if (!p)
    {
        char *pg; unsigned long a; char ok = 1;
        close(r[0]); close(c[0]);
        if (newpgrp) setpgid(0, 0);
        if (transition(NOBODY, NOBODY, 1)) ok = 0;
        if (domain && scope_self()) ok = 0;
        prctl(PR_SET_DUMPABLE, dumpable, 0, 0, 0);
        pg = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        strcpy(pg, "orig");
        mprotect(pg, 4096, PROT_READ);
        a = (unsigned long)pg;
        g_report_fd = r[1];
        signal(SIGUSR1, on_usr1); signal(SIGIO, on_io); signal(SIGTERM, on_term);
        if (write(c[1], &ok, 1) != 1 || write(c[1], &a, sizeof(a)) != sizeof(a)) _exit(3);
        for (;;)
        {
            char cmd;
            if (read(c[1], &cmd, 1) != 1) _exit(0);
            if (cmd == 'r') { if (write(c[1], pg, 8) < 0) {} }   /* report the page's first bytes */
        }
    }
    close(r[1]); close(c[1]);
    t.pid = p; t.rep = r[0]; t.ctl = c[0];
    { char ok; if (read(c[0], &ok, 1) != 1 || !ok) { printf("target setup failed\n"); } }
    if (read(c[0], &t.page, sizeof(t.page)) != sizeof(t.page)) t.page = 0;
    return t;
}
static void stop_target(struct target *t, int *usr1, int *io)
{
    int v[2] = { -1, -1 }; struct pollfd pf = { t->rep, POLLIN, 0 };
    kill(t->pid, SIGCONT);                 /* a ptrace attach/detach can leave it stopped */
    kill(t->pid, SIGTERM);
    if (poll(&pf, 1, 5000) == 1) { if (read(t->rep, v, sizeof(v)) != sizeof(v)) {} }
    else { printf("note: target %d did not report; killed\n", t->pid); kill(t->pid, SIGKILL); }
    waitpid(t->pid, NULL, 0);
    close(t->rep); close(t->ctl);
    if (usr1) *usr1 = v[0];
    if (io) *io = v[1];
}

/* the actor's checks, run in a fresh child: kind 0 = outside any domain (the server), 1 = own new domain,
 * 2 = own domain + filter (an ordinary client) */
static void actor(const char *who, int kind, struct target *t, int expect_signal_ok, int expect_ptrace_ok)
{
    pid_t p = fork();
    if (!p)
    {
        int rc, pfd, e; char name[96], b[8]; struct iovec li = { b, 4 }, ri;
        if (transition(NOBODY, NOBODY, 1)) _exit(9);
        if (kind >= 1 && scope_self()) _exit(9);
        if (kind == 2 && install_filter2()) _exit(9);
        rc = kill(t->pid, SIGUSR1); e = errno;
        snprintf(name, sizeof(name), "sig_kill_%s", who);
        row(name, (rc == 0) == expect_signal_ok, "%s", rc ? strerror(e) : "allowed");
        rc = syscall(SYS_tgkill, t->pid, t->pid, SIGUSR1); e = errno;
        snprintf(name, sizeof(name), "sig_tgkill_%s", who);
        row(name, (rc == 0) == expect_signal_ok, "%s", rc ? strerror(e) : "allowed");
        pfd = syscall(SYS_pidfd_open, t->pid, 0);
        snprintf(name, sizeof(name), "pidfd_open_%s", who);
        row(name, pfd >= 0, "%s", pfd < 0 ? strerror(errno) : "allowed (grants nothing by itself)");
        rc = pfd < 0 ? -1 : syscall(SYS_pidfd_send_signal, pfd, SIGUSR1, NULL, 0); e = errno;
        snprintf(name, sizeof(name), "sig_pidfd_send_signal_%s", who);
        row(name, (rc == 0) == expect_signal_ok, "%s", rc ? strerror(e) : "allowed");
        rc = pfd < 0 ? -1 : syscall(SYS_pidfd_getfd, pfd, 0, 0); e = errno;
        snprintf(name, sizeof(name), "pidfd_getfd_%s", who);
        row(name, (rc >= 0) == expect_ptrace_ok, "%s", rc < 0 ? strerror(e) : "allowed");
        rc = ptrace(PTRACE_ATTACH, t->pid, 0, 0); e = errno;
        if (!rc) { waitpid(t->pid, NULL, __WALL); ptrace(PTRACE_DETACH, t->pid, 0, 0); kill(t->pid, SIGCONT); }
        snprintf(name, sizeof(name), "ptrace_attach_%s", who);
        row(name, (rc == 0) == expect_ptrace_ok, "%s", rc ? strerror(e) : "allowed");
        ri.iov_base = (void *)t->page; ri.iov_len = 4;
        rc = process_vm_readv(t->pid, &li, 1, &ri, 1, 0) == 4 ? 0 : -1; e = errno;
        snprintf(name, sizeof(name), "process_vm_readv_%s", who);
        row(name, (rc == 0) == expect_ptrace_ok, "%s", rc ? strerror(e) : "allowed");
        { char path[64]; int fd; snprintf(path, sizeof(path), "/proc/%d/mem", t->pid);
          fd = open(path, O_RDONLY); e = errno;
          snprintf(name, sizeof(name), "proc_mem_open_%s", who);
          row(name, (fd >= 0) == expect_ptrace_ok, "%s", fd < 0 ? strerror(e) : "allowed");
          if (fd >= 0) close(fd); }
        _exit(0);
    }
    waitpid(p, NULL, 0);
}

static void test_scope_and_ptrace(void)
{
    struct target t; int u1, io;
    /* dumpable target in its own domain (a protected process's domain, before non-dumpable is considered) */
    t = start_target(1, 1, 0);
    actor("server_to_domain_dumpable", 0, &t, 1, 1);
    actor("sibling_to_domain_dumpable", 1, &t, 0, 0);
    actor("client_filtered_to_domain_dumpable", 2, &t, 0, 0);
    stop_target(&t, &u1, &io);
    row("sig_delivered_count_dumpable", u1 >= 1, "server's signals delivered: %d (standard signals may coalesce)", u1);

    /* non-dumpable target in its own domain (a protected process) */
    t = start_target(1, 0, 0);
    actor("server_to_domain_nondumpable", 0, &t, 1, 0);
    actor("sibling_to_domain_nondumpable", 1, &t, 0, 0);
    stop_target(&t, NULL, NULL);

    /* target outside any domain (the server's position): domains cannot reach it */
    t = start_target(0, 1, 0);
    actor("domain_to_outside_dumpable", 1, &t, 0, 0);
    actor("outside_to_outside_dumpable", 0, &t, 1, 1);
    stop_target(&t, NULL, NULL);
}

static void test_pgrp_and_sigio(void)
{
    struct target t; int u1, io; pid_t p;
    t = start_target(1, 1, 1);     /* own process group, own domain */
    p = fork();
    if (!p)
    {
        int rc, fds[2], e;
        if (transition(NOBODY, NOBODY, 1) || scope_self()) _exit(9);
        rc = kill(-t.pid, SIGUSR1); e = errno;
        row("sig_kill_pgrp_sibling", rc != 0, "%s", rc ? strerror(e) : "allowed");
        if (pipe(fds)) _exit(9);
        rc = fcntl(fds[0], F_SETOWN, t.pid); e = errno;
        row("fsetown_sibling_call", 1, "F_SETOWN returned %s", rc ? strerror(e) : "0 (delivery checked at the target)");
        fcntl(fds[0], F_SETFL, O_ASYNC | O_NONBLOCK);
        if (write(fds[1], "x", 1) < 0) {}
        usleep(100000);
        _exit(0);
    }
    waitpid(p, NULL, 0);
    usleep(100000);
    stop_target(&t, &u1, &io);
    row("sig_pgrp_not_delivered", u1 == 0, "SIGUSR1 received: %d", u1);
    row("sigio_not_delivered_across_domains", io == 0, "SIGIO received: %d", io);
}

/* 32-bit system call through int 0x80 from 64-bit code */
static long sys32(long nr, long a, long b, long c)
{
    long ret;
    __asm__ volatile ("int $0x80" : "=a"(ret) : "a"(nr), "b"(a), "c"(b), "d"(c) : "memory");
    return ret;
}

static void test_filter(void)
{
    pid_t other = fork(), p;
    if (!other) { if (transition(NOBODY, NOBODY, 1)) _exit(9); for (;;) pause(); }
    usleep(100000);
    p = fork();
    if (!p)
    {
        cpu_set_t cs; struct rlimit rl; long r; int e; unsigned char *low;
        if (transition(NOBODY, NOBODY, 1) || scope_self() || install_filter2()) _exit(9);
        sched_getaffinity(0, sizeof(cs), &cs);
        r = sched_setaffinity(0, sizeof(cs), &cs); row("filter64_setaffinity_self", r == 0, "%s", r ? strerror(errno) : "allowed");
        r = sched_setaffinity(other, sizeof(cs), &cs); e = errno;
        row("filter64_setaffinity_other", r != 0 && e == EPERM, "%s", r ? strerror(e) : "allowed");
        getrlimit(RLIMIT_NOFILE, &rl);
        r = prlimit(other, RLIMIT_NOFILE, &rl, NULL); e = errno;
        row("filter64_prlimit_other", r != 0 && e == EPERM, "%s", r ? strerror(e) : "allowed");
        r = prlimit(0, RLIMIT_NOFILE, NULL, &rl); row("filter64_prlimit_self", r == 0, "%s", r ? strerror(errno) : "allowed");
        r = setpriority(PRIO_PROCESS, other, 0); e = errno;
        row("filter64_setpriority_other", r != 0 && e == EPERM, "%s", r ? strerror(e) : "allowed");
        r = setpriority(PRIO_PROCESS, 0, 0); row("filter64_setpriority_self", r == 0, "%s", r ? strerror(errno) : "allowed");
        r = syscall(425, 8, NULL); e = errno;
        row("filter64_io_uring_setup", r < 0 && e == ENOSYS, "%s", r < 0 ? strerror(e) : "allowed");
        r = syscall(SYS_userfaultfd, 0); e = errno;
        row("filter64_userfaultfd", r < 0 && e == ENOSYS, "%s", r < 0 ? strerror(e) : "allowed");
        r = open("/dev/userfaultfd", O_RDWR); e = errno;
        row("userfaultfd_device_open_unprivileged", r < 0, "%s", r < 0 ? strerror(e) : "opened");
        r = ioctl(0, USERFAULTFD_IOC_NEW, 0); e = errno;
        row("filter64_userfaultfd_ioctl_range", r < 0 && e == EPERM, "%s", r < 0 ? strerror(e) : "allowed");
        /* the same through the 32-bit entry (int 0x80): i386 numbers, a buffer below 4 GB */
        low = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_32BIT, -1, 0);
        memcpy(low, &cs, sizeof(cs) < 128 ? sizeof(cs) : 128);
        r = sys32(241, other, 128, (long)low);
        row("filter32_setaffinity_other", r == -EPERM, "%ld", r);
        r = sys32(241, 0, 128, (long)low);
        row("filter32_setaffinity_self", r >= 0, "%ld", r);
        r = sys32(97, PRIO_PROCESS, other, 0);
        row("filter32_setpriority_other", r == -EPERM, "%ld", r);
        r = sys32(340, other, RLIMIT_NOFILE, 0);
        row("filter32_prlimit_other", r == -EPERM, "%ld", r);
        r = sys32(374, 0, 0, 0);
        row("filter32_userfaultfd", r == -ENOSYS, "%ld", r);
        r = sys32(425, 8, 0, 0);
        row("filter32_io_uring_setup", r == -ENOSYS, "%ld", r);
        r = sys32(54, 0, USERFAULTFD_IOC_NEW, 0);
        row("filter32_userfaultfd_ioctl_range", r == -EPERM, "%ld", r);
        /* x32 numbers are refused */
        r = syscall(0x40000000 | 39 /* getpid */);
        row("filter_x32_refused", r < 0 && errno == EPERM, "%s", r < 0 ? strerror(errno) : "allowed");
        _exit(0);
    }
    waitpid(p, NULL, 0);
    kill(other, SIGKILL); waitpid(other, NULL, 0);
    {
        struct stat st;
        if (!stat("/dev/userfaultfd", &st))
            row("userfaultfd_device_mode", (st.st_mode & 07777) == 0600 && st.st_uid == 0, "mode %o uid %d",
                st.st_mode & 07777, st.st_uid);
        else row("userfaultfd_device_mode", 1, "absent (%s)", strerror(errno));
    }
}

/* ---------- the server's memory authority (V3, W6) ---------- */
/* order 0: non-dumpable first, then open /proc/self/mem (the design's draft order);
 * order 1: open /proc/self/mem first, then non-dumpable. Returns through rows. */
static void memfd_case(int order)
{
    int sv[2]; pid_t p;
    char tag[32];
    snprintf(tag, sizeof(tag), order ? "open_then_nondumpable" : "nondumpable_then_open");
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, sv)) return;
    p = fork();
    if (!p)
    {
        /* "the server": nobody, outside any domain, no filter */
        pid_t c; int st;
        if (transition(NOBODY, NOBODY, 1)) _exit(9);
        c = fork();
        if (!c)
        {
            /* the protected process: own domain, filter, read-only private page */
            char *pg; int fd = -1, e = 0; struct msghdr m; struct iovec iov; char cbuf[CMSG_SPACE(sizeof(int))];
            unsigned long a[2]; struct cmsghdr *cm; char got;
            close(sv[0]);
            if (scope_self() || install_filter2()) _exit(9);
            /* model the state right after execve: the uid change made this process non-dumpable; an execve
             * without a credential change makes it dumpable again, which is where the preloader starts */
            prctl(PR_SET_DUMPABLE, 1, 0, 0, 0);
            pg = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
            strcpy(pg, "orig"); mprotect(pg, 4096, PROT_READ);
            if (order) { fd = open("/proc/self/mem", O_RDWR); e = errno; prctl(PR_SET_DUMPABLE, 0, 0, 0, 0); }
            else { prctl(PR_SET_DUMPABLE, 0, 0, 0, 0); fd = open("/proc/self/mem", O_RDWR); e = errno; }
            a[0] = (unsigned long)pg; a[1] = fd < 0 ? (unsigned long)e : 0;
            memset(&m, 0, sizeof(m)); iov.iov_base = a; iov.iov_len = sizeof(a);
            m.msg_iov = &iov; m.msg_iovlen = 1;
            if (fd >= 0)
            {
                m.msg_control = cbuf; m.msg_controllen = sizeof(cbuf);
                cm = CMSG_FIRSTHDR(&m); cm->cmsg_level = SOL_SOCKET; cm->cmsg_type = SCM_RIGHTS;
                cm->cmsg_len = CMSG_LEN(sizeof(int)); memcpy(CMSG_DATA(cm), &fd, sizeof(int));
            }
            if (sendmsg(sv[1], &m, 0) < 0) _exit(8);
            if (fd >= 0) close(fd);                                      /* the client closes its copy */
            if (read(sv[1], &got, 1) != 1) _exit(7);                     /* wait for the server's write */
            _exit(memcmp(pg, "XXXX", 4) == 0 ? 0 : 1);
        }
        close(sv[1]);
        {
            struct msghdr m; struct iovec iov; char cbuf[CMSG_SPACE(sizeof(int))]; unsigned long a[2] = { 0, 0 };
            int fd = -1; struct statfs sfs; char path[64], link[64], name[96], direct[64]; ssize_t n; int fl;
            struct cmsghdr *cm;
            memset(&m, 0, sizeof(m)); iov.iov_base = a; iov.iov_len = sizeof(a);
            m.msg_iov = &iov; m.msg_iovlen = 1; m.msg_control = cbuf; m.msg_controllen = sizeof(cbuf);
            if (recvmsg(sv[0], &m, 0) <= 0) { snprintf(name, sizeof(name), "memfd_%s_received", tag); row(name, 0, "no message"); kill(c, SIGKILL); waitpid(c, NULL, 0); _exit(6); }
            cm = CMSG_FIRSTHDR(&m); if (cm && cm->cmsg_type == SCM_RIGHTS) memcpy(&fd, CMSG_DATA(cm), sizeof(int));
            snprintf(name, sizeof(name), "memfd_%s_self_open", tag);
            /* expected: the self-open fails once non-dumpable (root-owned /proc entries), works before */
            row(name, order ? fd >= 0 : fd < 0, "%s", fd >= 0 ? "opened" : strerror((int)a[1]));
            if (fd < 0) { if (write(sv[0], "g", 1) != 1) {} waitpid(c, NULL, 0); _exit(0); }
            snprintf(name, sizeof(name), "memfd_%s_fstatfs_procfs", tag);
            { int rs = fstatfs(fd, &sfs);
              row(name, !rs && sfs.f_type == PROC_SUPER_MAGIC, "f_type %#lx", rs ? 0UL : (unsigned long)sfs.f_type); }
            fl = fcntl(fd, F_GETFL);
            snprintf(name, sizeof(name), "memfd_%s_access_mode_rdwr", tag);
            row(name, (fl & O_ACCMODE) == O_RDWR, "flags %#x", fl);
            snprintf(path, sizeof(path), "/proc/self/fd/%d", fd);
            n = readlink(path, link, sizeof(link) - 1); if (n > 0) link[n] = 0; else strcpy(link, "?");
            snprintf(direct, sizeof(direct), "/proc/%d/mem", c);
            snprintf(name, sizeof(name), "memfd_%s_names_the_pid", tag);
            row(name, !strcmp(link, direct), "readlink %s", link);
            { int dfd = open(direct, O_RDWR), e = errno;
              snprintf(name, sizeof(name), "memfd_%s_server_cannot_open_directly", tag);
              row(name, dfd < 0, "%s", dfd < 0 ? strerror(e) : "opened");
              if (dfd >= 0) close(dfd); }
            { static const char *ent[] = { "", "/mem", "/environ", "/fd", "/maps", "/status", "/cmdline" };
              /* which entries of a non-dumpable process are root-owned (expected: the ptrace-guarded ones) */
              int k;
              for (k = 0; k < 7; k++)
              {
                  struct stat sb; int rs, e;
                  snprintf(path, sizeof(path), "/proc/%d%s", c, ent[k]);
                  rs = stat(path, &sb); e = errno;
                  snprintf(name, sizeof(name), "memfd_%s_owner_proc_pid%s", tag, *ent[k] ? ent[k] : "_dir");
                  { char *q; for (q = name; *q; q++) if (*q == '/') *q = '_'; }
                  row(name, 1, "%s uid %d", rs ? strerror(e) : "stat ok", rs ? -1 : (int)sb.st_uid);
              }
            }
            n = pwrite(fd, "XXXX", 4, a[0]);
            snprintf(name, sizeof(name), "memfd_%s_forced_write_readonly_page", tag);
            row(name, n == 4, "%s", n == 4 ? "written" : strerror(errno));
            if (write(sv[0], "g", 1) != 1) {}
            waitpid(c, &st, 0);
            snprintf(name, sizeof(name), "memfd_%s_write_seen_by_process", tag);
            row(name, WIFEXITED(st) && WEXITSTATUS(st) == 0, "child exit %d", WEXITSTATUS(st));
            _exit(0);
        }
    }
    close(sv[0]); close(sv[1]);
    waitpid(p, NULL, 0);
}

static void test_memfd_handoff(void)
{
    memfd_case(0);
    memfd_case(1);
}

int main(void)
{
    int abi; FILE *f; char buf[256];
    if (getpid() == 1)
    {
        mount("proc", "/proc", "proc", 0, NULL);
        mount("sysfs", "/sys", "sysfs", 0, NULL);
        mount("devtmpfs", "/dev", "devtmpfs", 0, NULL);
        setvbuf(stdout, NULL, _IOLBF, 0);
    }
    f = fopen("/proc/version", "r"); if (f && fgets(buf, sizeof(buf), f)) printf("kernel: %s", buf); if (f) fclose(f);
    f = fopen("/proc/cmdline", "r"); if (f && fgets(buf, sizeof(buf), f)) printf("cmdline: %s", buf); if (f) fclose(f);
    mount("securityfs", "/sys/kernel/security", "securityfs", 0, NULL);
    f = fopen("/sys/kernel/security/lsm", "r"); if (f && fgets(buf, sizeof(buf), f)) printf("lsm: %s\n", buf); if (f) fclose(f);
    f = fopen("/proc/sys/kernel/yama/ptrace_scope", "w"); if (f) { fputs("0\n", f); fclose(f); }
    f = fopen("/proc/sys/kernel/yama/ptrace_scope", "r"); if (f && fgets(buf, sizeof(buf), f)) printf("yama ptrace_scope: %s", buf); if (f) fclose(f);
    abi = syscall(SYS_landlock_create_ruleset, NULL, 0, LANDLOCK_CREATE_RULESET_VERSION);
    row("landlock_abi_at_least_6", abi >= 6, "ABI %d", abi);
    test_transition();
    test_scope_and_ptrace();
    test_pgrp_and_sigio();
    test_filter();
    test_memfd_handoff();
    printf("SUMMARY fails=%d\n", fails);
    fflush(stdout);
    if (getpid() == 1) { sync(); reboot(RB_POWER_OFF); }
    return fails ? 1 : 0;
}
