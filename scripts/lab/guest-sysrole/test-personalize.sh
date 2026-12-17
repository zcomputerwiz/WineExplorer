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
        '"Desktop"="' + p('wexsetup', bs + 'Desktop') + '"\n"Fonts"="C:' + bs + 'windows' + bs + 'Fonts"\n\n'
        '[Volatile Environment] 1\n"APPDATA"="' + p('wexsetup', bs + 'AppData' + bs + 'Roaming') + '"\n"USERNAME"="wexsetup"\n')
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

# --strip leaves the new-profile marker; a symlinked user.reg (the machine root's) is not a template and gets none
[ -f "$S/.wex-new-profile" ] || { echo "FAIL: no .wex-new-profile marker after --strip"; exit 1; }
L=$(mktemp -d); trap 'rm -rf "$T" "$S" "$L"' EXIT
ln -s "$S/user.reg" "$L/user.reg"
bash "$helper" --strip "$L" wexsetup
[ ! -e "$L/.wex-new-profile" ] || { echo "FAIL: marker in a prefix whose user.reg is a link"; exit 1; }
echo "PASS: personalize-prefix.sh --strip marker"
