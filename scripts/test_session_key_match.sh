#!/bin/bash
# test_session_key_match.sh WINE-TREE: wex_session_key_match() of include/wine/wex_session0.h, which says for the server and ntdll which
# registry keys are each session's own. Needs gcc only.
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2027 WineExplorer contributors
#
# test_desktop_console.sh: installer/systemd/wex-desktop-console with a loginctl of its own
set -eu
H=$1/include/wine/wex_session0.h; D=$(mktemp -d); trap 'rm -rf "$D"' EXIT
{
    echo '#include <stdio.h>'; echo '#include <string.h>'; echo 'typedef unsigned short WCHAR;'
    sed -n '/^static inline unsigned int wex_session_key_match/,/^}/p' "$H"
    cat <<'E'
static int m(const char *p, const char *x) { WCHAR w[300]; unsigned int i, n = strlen(p); for (i = 0; i < n; i++) w[i] = (unsigned char)p[i]; w[n] = 'Z'; return wex_session_key_match(w, n, x); }
#define T(p, x, r) do { int got = m(p, x); if (got != (r)) { printf("FAIL %s | %s: %d, not %d\n", p, x, got, r); bad++; } } while (0)
int main(void)
{
    int bad = 0;
    T("System\\Enum", "System\\Enum", 11); T("system\\eNUM\\PCI", "System\\Enum", 11); T("System\\EnumX", "System\\Enum", 0); T("System\\Enu", "System\\Enum", 0);
    T("System\\\\Enum\\PCI", "System\\Enum", 12); T("\\System\\\\\\Enum", "System\\Enum", 14); T("System\\Enum\\\\X", "System\\Enum", 11);
    T("\\Registry\\Machine", "\\Registry\\Machine", 17); T("\\Registry\\\\Machine\\\\S", "\\Registry\\Machine", 18); T("\\Registry\\MachineX", "\\Registry\\Machine", 0);
    T("", "System", 0); T("\\\\", "System", 0); T("Hardware\\", "Hardware", 8); T("SystemEnum", "System\\Enum", 0);
    printf("%d failures\n", bad); return bad;
}
E
} >"$D/t.c"
gcc -Wall -o "$D/t" "$D/t.c"; "$D/t"
