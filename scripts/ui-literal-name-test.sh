#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# ui-literal-name-test.sh BUILD OUTPUT - a file whose name has * or ? (Linux allows it, Windows does not) must never stand for others:
# to delete, copy or move "a*" may not touch "axb". Every case has its own folder with the files "a b", a*, a?b and axb, in a prefix of
# its own, with a 64-bit and a 32-bit program. ("a b" matters: a pattern's files come sorted, and SHFileOperationW stops at the first
# it cannot open, so without the check it is the files before a* that are lost.) "api" shows that a program that means a pattern still
# gets one (files abc, axb, bcd). The "folder" cases copy and move a folder that has such a file in it or in a folder below: the
# operation stops there, the program lives, and after a move every file is in one place.
# (A name that ends with ? is no case for this: Wine lists it without the ?, and that name finds the file.)
# The last line is PASS or FAIL, and so is the exit code.
#   BUILD   a built Wine tree (WoW64)       OUTPUT  a folder for the run; its Trash is there too, never the user's
set -uo pipefail

if [[ ${1:-} != --inside ]]; then
    [[ $# == 2 ]] || { sed -n '5,15s/^# \{0,1\}//p' "$0"; exit 2; }
    build=$(realpath -- "$1") || exit 2
    mkdir -p -- "$2" && run=$(mktemp -d -- "$(realpath -- "$2")/literal-names.XXXXXX") || exit 2
    unset DISPLAY WAYLAND_DISPLAY XDG_RUNTIME_DIR
    exec xvfb-run -a bash "$0" --inside "$build" "$run"
fi

source_dir=$(cd -- "$(dirname -- "$0")" && pwd)
build=$2 run=$3 bad=0
export HOME="$run/home" XDG_DATA_HOME="$run/data" WINEPREFIX="$run/prefix" WINESERVER="$build/server/wineserver"
export WINEDEBUG=-all WINEDLLOVERRIDES='mscoree,mshtml=;winemenubuilder.exe=d'
mkdir -p "$HOME" "$XDG_DATA_HOME" "$WINEPREFIX"
"$WINESERVER" -f -p >"$run/server.log" 2>&1 &
server=$!
trap 'kill "$server" 2>/dev/null || :; wait "$server" || :' EXIT
timeout 200 "$build/wine" wineboot -i >"$run/wineboot.log" 2>&1

names() { find "$1" -mindepth 1 -maxdepth 1 -printf '%f\n' 2>/dev/null | LC_ALL=C sort | paste -sd, -; }
tree() { (cd "$1" 2>/dev/null && find . -type f -printf '%P\n') | LC_ALL=C sort | paste -sd, -; }
# check ARCH KIND NAME WHAT EXPECTED FOUND
check() {
    local word=ok
    [[ $5 == "$6" ]] || { word=FAIL; bad=1; }
    printf '%-4s %-6s %-11s %-5s %s: [%s]%s\n' "$word" "$1" "$2" "$3" "$4" "$6" "$([[ $word == ok ]] || echo ", expected [$5]")"
}

for arch in x86_64 i686; do
    "$arch-w64-mingw32-gcc" -Wall -Wextra -Wno-missing-field-initializers -municode -o "$run/$arch.exe" \
        "$source_dir/ui-literal-name-probe.c" -lole32 -lshell32 -lshlwapi -luuid || exit 2
    for kind in api selected several paste move module; do
        for name in 'a*' 'a?b' axb; do
            tag=${name/\*/star}; tag=${tag/\?/question}
            box="$run/$arch-$kind-$tag"
            mkdir "$box" "$box-target"
            files=('a b' 'a*' 'a?b' axb) left='a b,a*,a?b,axb'
            [[ $kind != api ]] || files=(abc axb bcd)
            for file in "${files[@]}"; do echo "$file" >"$box/$file"; done
            rm -rf "$XDG_DATA_HOME/Trash"
            timeout 60 "$build/wine" "$run/$arch.exe" "$kind" "Z:${box//\//\\}" "$name" "Z:${box//\//\\}-target" >"$box.log" 2>&1
            code=$?
            [[ $code == 0 ]] || check "$arch" "$kind" "$name" "exit code" 0 "$code"
            case $kind in
            api) [[ $name == 'a*' ]] && left=bcd || left=abc,bcd ;;
            selected)
                [[ $name != axb ]] || left='a b,a*,a?b'
                check "$arch" "$kind" "$name" "in the Trash" "$([[ $name != axb ]] || echo axb)" "$(names "$XDG_DATA_HOME/Trash/files")" ;;
            several)
                [[ $name != axb ]] || left='a*,a?b'
                check "$arch" "$kind" "$name" "in the Trash" "$([[ $name != axb ]] || echo a b,axb)" "$(names "$XDG_DATA_HOME/Trash/files")" ;;
            move)
                [[ $name != axb ]] || left='a*,a?b'
                check "$arch" "$kind" "$name" moved "$([[ $name != axb ]] || echo a b,axb)" "$(names "$box-target")" ;;
            paste) check "$arch" "$kind" "$name" copied "$([[ $name != axb ]] || echo axb)" "$(names "$box-target")" ;;
            module) check "$arch" "$kind" "$name" answer "usable: $([[ $name != axb ]] && echo 0 || echo 1)" "$(tr -d '\r' <"$box.log" | grep usable)" ;;
            esac
            check "$arch" "$kind" "$name" "left in the folder" "$left" "$(names "$box")"
        done
    done
    for kind in folder-copy folder-move; do
        for name in top below; do
            box="$run/$arch-$kind-$name"
            mkdir -p "$box/$name/sub" "$box-target"
            if [[ $name == top ]]; then files=('a b' 'a*' axb sub/z) moved='a b' rest='a*,axb,sub/z'
            else files=(b 'sub/a b' 'sub/a?b' z) moved='b,sub/a b' rest='sub/a?b,z'; fi
            for file in "${files[@]}"; do echo "$file" >"$box/$name/$file"; done
            all=$(tree "$box/$name") left=$rest
            [[ $kind == folder-move ]] || left=$all
            timeout 60 "$build/wine" "$run/$arch.exe" "$kind" "Z:${box//\//\\}" "$name" "Z:${box//\//\\}-target" >"$box.log" 2>&1
            check "$arch" "$kind" "$name" "exit code" 0 $?
            check "$arch" "$kind" "$name" "messages" 1 "$(grep -c 'dialog "File name"' "$box.log")"
            check "$arch" "$kind" "$name" "in the target" "$moved" "$(tree "$box-target/$name")"
            check "$arch" "$kind" "$name" "left in the folder" "$left" "$(tree "$box/$name")"
        done
    done
done
[[ $bad == 0 ]] && echo PASS || echo FAIL
exit $bad
