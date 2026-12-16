#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# Self-test of scripts/personalize-prefix.sh with registry text that has two backslashes per separator.
set -eu
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
helper="$here/../../personalize-prefix.sh"
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
python3 -I - "$T" <<'PY'
import sys
bs = chr(92) * 2
t = sys.argv[1]
text = ('[Software' + bs + 'Wine' + bs + 'Fake] 1\n"Desktop"="C:' + bs + 'users' + bs + 'wexsetup' + bs + 'Desktop"\n'
        '"P"="C:' + bs + 'users' + bs + 'wexsetup"\n')
for name in ('user.reg', 'userdef.reg'):
    open(t + '/' + name, 'w').write(text)
PY
bash "$helper" "$T" bob
if grep -q wexsetup "$T/user.reg" "$T/userdef.reg"; then echo "FAIL: template name still present"; cat "$T/user.reg"; exit 1; fi
grep -q 'users\\\\bob\\\\Desktop' "$T/user.reg" || { echo "FAIL: user path missing"; cat "$T/user.reg"; exit 1; }
echo "PASS: personalize-prefix.sh"

# --strip (B221): TEMP/TMP become expand strings, derived shell folders and the runner's ProfileList entry go, other
# accounts' entries stay
S=$(mktemp -d); trap 'rm -rf "$T" "$S"' EXIT
python3 -I - "$S" <<'PY'
import sys
bs = chr(92) * 2
t = sys.argv[1]
def p(user, rest=''):
    return 'C:' + bs + 'users' + bs + user + rest
user = ('[Environment] 1\n"TEMP"="' + p('wexsetup', bs + 'AppData' + bs + 'Local' + bs + 'Temp') + '"\n'
        '"KEEP"="x"\n\n'
        '[Software' + bs + 'Microsoft' + bs + 'Windows' + bs + 'CurrentVersion' + bs + 'Explorer' + bs + 'Shell Folders] 1\n'
        '"Desktop"="' + p('wexsetup', bs + 'Desktop') + '"\n"Fonts"="C:' + bs + 'windows' + bs + 'Fonts"\n')
system = ('[Software' + bs + 'Microsoft' + bs + 'Windows NT' + bs + 'CurrentVersion' + bs + 'ProfileList' + bs + 'S-1-5-21-0-0-0-1000] 1\n'
          '"ProfileImagePath"=str(2):"' + p('wexsetup') + '"\n\n'
          '[Software' + bs + 'Microsoft' + bs + 'Windows NT' + bs + 'CurrentVersion' + bs + 'ProfileList' + bs + 'S-1-5-21-0-0-0-1001] 1\n'
          '"ProfileImagePath"=str(2):"' + p('alice') + '"\n')
open(t + '/user.reg', 'w').write(user)
open(t + '/system.reg', 'w').write(system)
PY
bash "$helper" --strip "$S" wexsetup
if grep -q wexsetup "$S/user.reg" "$S/system.reg"; then echo "FAIL: strip left the template name"; cat "$S/user.reg" "$S/system.reg"; exit 1; fi
grep -qF '"TEMP"=str(2):"%USERPROFILE%' "$S/user.reg" || { echo "FAIL: TEMP is not an expand string"; cat "$S/user.reg"; exit 1; }
grep -q '"KEEP"="x"' "$S/user.reg" && grep -q '"Fonts"=' "$S/user.reg" && grep -q alice "$S/system.reg" ||
    { echo "FAIL: strip removed more than the template"; exit 1; }
echo "PASS: personalize-prefix.sh --strip"

# --strip --temp: session 0's own hive (the machine root) gets a literal TEMP and TMP
M=$(mktemp -d); trap 'rm -rf "$T" "$S" "$M"' EXIT
printf '[Environment] 1\n"TEMP"="C:\\\\users\\\\wexsetup\\\\AppData\\\\Local\\\\Temp"\n"TMP"="C:\\\\users\\\\wexsetup\\\\AppData\\\\Local\\\\Temp"\n' > "$M/user.reg"
bash "$helper" --strip "$M" --temp 'C:\windows\temp' wexsetup
[ "$(grep -c '^"T[A-Z]*"=str(2):"C:\\\\windows\\\\temp"$' "$M/user.reg")" = 2 ] || { echo "FAIL: --temp"; cat "$M/user.reg"; exit 1; }
echo "PASS: personalize-prefix.sh --strip --temp"
