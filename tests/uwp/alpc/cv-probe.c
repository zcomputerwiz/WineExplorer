/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 * Lab black-box probe (BNPAD-43): ntdll's correlation vector functions, called through GetProcAddress; prints each
 * call's NTSTATUS and the resulting version and string. Build (host): cl /nologo cv-probe.c */
#include <windows.h>
#include <stdio.h>
#include <string.h>

typedef struct { CHAR Version; CHAR Vector[129]; } CV;
typedef LONG (WINAPI *init_fn)(CV *, int, const GUID *);
typedef LONG (WINAPI *cv_fn)(CV *);

static init_fn pinit; static cv_fn pinc, pext, pval;
static const GUID g1 = {0x01234567, 0x89ab, 0xcdef, {0x01, 0x23, 0x45, 0x67, 0x89, 0xab, 0xcd, 0xef}};
static const GUID gff = {0xffffffff, 0xffff, 0xffff, {0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff}};

static void show(const char *what, LONG st, const CV *cv)
{
    printf("%-34s %08lx v%d len %3u \"%.129s\"\n", what, st, cv->Version, (unsigned)strnlen(cv->Vector, 129), cv->Vector);
}

static void init_cases(void)
{
    CV cv; LONG st; int v;
    for (v = 0; v <= 3; v++)
    {
        char name[64];
        memset(&cv, 0xcc, sizeof(cv)); st = pinit(&cv, v, &g1); sprintf(name, "init v%d g1", v); show(name, st, &cv);
        memset(&cv, 0xcc, sizeof(cv)); st = pinit(&cv, v, &gff); sprintf(name, "init v%d gff", v); show(name, st, &cv);
    }
    memset(&cv, 0xcc, sizeof(cv)); st = pinit(&cv, 1, NULL); show("init v1 NULL guid", st, &cv);
    memset(&cv, 0xcc, sizeof(cv)); st = pinit(&cv, 2, NULL); show("init v2 NULL guid", st, &cv);
    memset(&cv, 0xcc, sizeof(cv)); st = pinit(&cv, 2, NULL); show("init v2 NULL guid again", st, &cv);
    __try { st = pinit(NULL, 2, &g1); printf("init NULL cv: %08lx\n", st); }
    __except (EXCEPTION_EXECUTE_HANDLER) { printf("init NULL cv: exception %08lx\n", GetExceptionCode()); }
}

static void grow(int version)
{
    CV cv; LONG st; int i; char name[64];
    pinit(&cv, version, &g1);
    show("start", 0, &cv);
    st = pinc(&cv); show("inc", st, &cv);
    st = pext(&cv); show("ext", st, &cv);
    for (i = 0; i < 12; i++) st = pinc(&cv);
    show("inc x12", st, &cv);
    for (i = 0; i < 60; i++)
    {
        st = pext(&cv);
        if (st) { sprintf(name, "ext #%d fails", i); show(name, st, &cv); break; }
    }
    show("after extends", st, &cv);
    for (i = 0; i < 20; i++) { st = pinc(&cv); if (st) { sprintf(name, "inc #%d fails", i); show(name, st, &cv); break; } }
    show("after incs", st, &cv);
    printf("validate: %08lx\n", pval(&cv));
}

static void validate_cases(void)
{
    static const struct { int v; const char *s; } c[] = {
        {1, "ASNFZ4mrze8BI0Vn.0"}, {1, "ASNFZ4mrze8BI0Vn.0.1"}, {1, "ASNFZ4mrze8BI0Vn"}, {1, "ASNFZ4mrze8BI0V.0"},
        {1, "ASNFZ4mrze8BI0Vn.x"}, {1, "ASNFZ4mrze8BI0Vn..0"}, {1, "ASNFZ4mrze8BI0Vn.0."}, {1, "ASNFZ4mrze8BI0V*.0"},
        {1, "ASNFZ4mrze8BI0Vn.4294967295"}, {1, "ASNFZ4mrze8BI0Vn.4294967296"}, {1, "ASNFZ4mrze8BI0Vn.01"},
        {2, "Z0UjAavNie8BI0VniavN7w.0"}, {2, "Z0UjAavNie8BI0VniavN7x.0"}, {2, "Z0UjAavNie8BI0VniavN7w.0.5"},
        {2, "ASNFZ4mrze8BI0Vn.0"}, {1, "Z0UjAavNie8BI0VniavN7w.0"}, {3, "ASNFZ4mrze8BI0Vn.0"}, {0, "ASNFZ4mrze8BI0Vn.0"},
        {2, "Z0UjAavNie8BI0VniavN7w.0!"}, {2, "Z0UjAavNie8BI0VniavN7A.0"}, {2, "Z0UjAavNie8BI0VniavN7Q.0"},
        {1, "ASNFZ4mrze8BI0Vn.999999999"}, {1, "ASNFZ4mrze8BI0Vn.1000000000"}, {1, "ASNFZ4mrze8BI0Vn.2147483647"},
        {1, "ASNFZ4mrze8BI0Vn.2147483648"}, {1, "ASNFZ4mrze8BI0Vn.0999999999"}, {1, "ASNFZ4mrze8BI0Vn.00999999999"},
        {1, "ASNFZ4mrze8BI0Vn.4294967294"},{1, "ASNFZ4mrze8BI0Vn.0000000000001"}, {1, "ASNFZ4mrze8BI0Vn.-1"},
        {1, "ASNFZ4mrze8BI0Vn.+1"}, {1, "ASNFZ4mrze8BI0Vn. 1"}, {1, "+/NFZ4mrze8BI0Vn.0"}, {1, "ASNF_4mrze8BI0Vn.0"},
        {1, "ASNFZ4mrze8BI0Vn.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0"},
        {1, "ASNFZ4mrze8BI0Vn.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.10"},
        {1, "ASNFZ4mrze8BI0Vn.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0"},
        {2, "Z0UjAavNie8BI0VniavN7w.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.10"},
        {2, "Z0UjAavNie8BI0VniavN7w.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.1"},
    };
    CV cv; int i;
    for (i = 0; i < sizeof(c) / sizeof(c[0]); i++)
    {
        memset(&cv, 0, sizeof(cv)); cv.Version = (CHAR)c[i].v; strcpy(cv.Vector, c[i].s);
        printf("validate v%d %-30s %08lx\n", c[i].v, c[i].s, pval(&cv));
    }
    __try { printf("validate NULL: %08lx\n", pval(NULL)); }
    __except (EXCEPTION_EXECUTE_HANDLER) { printf("validate NULL: exception %08lx\n", GetExceptionCode()); }
    memset(&cv, 0, sizeof(cv)); cv.Version = 2; strcpy(cv.Vector, "Z0UjAavNie8BI0VniavN7w.9");
    printf("inc .9: %08lx ", pinc(&cv)); printf("\"%s\"\n", cv.Vector);
    memset(&cv, 0, sizeof(cv)); cv.Version = 2; strcpy(cv.Vector, "Z0UjAavNie8BI0VniavN7w.4294967295");
    printf("inc max: %08lx ", pinc(&cv)); printf("\"%s\"\n", cv.Vector);
    memset(&cv, 0, sizeof(cv)); cv.Version = 2; strcpy(cv.Vector, "Z0UjAavNie8BI0VniavN7w.4294967293");
    printf("inc max-2: %08lx ", pinc(&cv)); printf("\"%s\" ", cv.Vector);
    printf("again: %08lx ", pinc(&cv)); printf("\"%s\"\n", cv.Vector);
    memset(&cv, 0, sizeof(cv)); cv.Version = 2; strcpy(cv.Vector, "Z0UjAavNie8BI0VniavN7w.2147483646");
    printf("inc int max-1: %08lx ", pinc(&cv)); printf("\"%s\" ", cv.Vector);
    printf("again: %08lx ", pinc(&cv)); printf("\"%s\"\n", cv.Vector);
    memset(&cv, 0, sizeof(cv)); cv.Version = 2; strcpy(cv.Vector, "Z0UjAavNie8BI0VniavN7w.007");
    printf("inc .007: %08lx ", pinc(&cv)); printf("\"%s\"\n", cv.Vector);
    memset(&cv, 0, sizeof(cv)); cv.Version = 2; strcpy(cv.Vector, "Z0UjAavNie8BI0VniavN7w.1.2");
    printf("ext then validate: %08lx ", pext(&cv)); printf("\"%s\" %08lx\n", cv.Vector, pval(&cv));
    memset(&cv, 0, sizeof(cv)); cv.Version = 5; strcpy(cv.Vector, "Z0UjAavNie8BI0VniavN7w.1");
    printf("ext bad version: %08lx ", pext(&cv)); printf("\"%s\"\n", cv.Vector);
    memset(&cv, 0, sizeof(cv)); cv.Version = 2; strcpy(cv.Vector, "bad");
    printf("inc invalid: %08lx ", pinc(&cv)); printf("\"%s\"\n", cv.Vector);
    memset(&cv, 0, sizeof(cv)); cv.Version = 2; strcpy(cv.Vector, "bad");
    printf("ext invalid: %08lx ", pext(&cv)); printf("\"%s\"\n", cv.Vector);
}

int main(void)
{
    HMODULE nt = GetModuleHandleA("ntdll.dll");
    setvbuf(stdout, NULL, _IONBF, 0);
    pinit = (init_fn)GetProcAddress(nt, "RtlInitializeCorrelationVector");
    pinc = (cv_fn)GetProcAddress(nt, "RtlIncrementCorrelationVector");
    pext = (cv_fn)GetProcAddress(nt, "RtlExtendCorrelationVector");
    pval = (cv_fn)GetProcAddress(nt, "RtlValidateCorrelationVector");
    printf("exports: init %d inc %d ext %d validate %d\n", !!pinit, !!pinc, !!pext, !!pval);
    if (!pinit || !pinc || !pext || !pval) return 1;
    init_cases();
    printf("== grow v1\n"); grow(1);
    printf("== grow v2\n"); grow(2);
    printf("== validate\n"); validate_cases();
    return 0;
}
