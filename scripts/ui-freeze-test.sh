#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
set -euo pipefail

source_dir=$(cd -- "$(dirname -- "$0")" && pwd)
usage() { echo "Usage: $0 WOW64_BUILD OWNED_OUTPUT_PARENT desktop|shortcut|drive|folder|server|close|visual|healthy|programs|recent|programs-fresh|recent-fresh|programs-art|programs-late|programs-theme|recent-quota|toolbar|task|wallpaper|shortcut-action|shortcut-local|delete-action|delete-local|delete-helper|close-menu|close-delete [32|64]" >&2; exit 2; }

if [[ ${1:-} != --inside ]]; then
    [[ $# -ge 3 && $# -le 4 ]] || usage
    build=$(realpath -- "$1")
    output=$(realpath -- "$2")
    case $3 in desktop|shortcut|drive|folder|server|close|visual|healthy|programs|recent|programs-fresh|recent-fresh|programs-art|programs-late|programs-theme|recent-quota|toolbar|task|wallpaper|shortcut-action|shortcut-local|delete-action|delete-local|delete-helper|close-menu|close-delete) ;; *) usage ;; esac
    case ${4:-64} in 32|64) ;; *) usage ;; esac
    test -x "$build/wine" && test -x "$build/server/wineserver"
    run=$(mktemp -d -- "$output/freeze-$3.XXXXXX")
    printf 'Run directory: %s\n' "$run"
    unset DISPLAY WAYLAND_DISPLAY
    exec xvfb-run -a -e "$run/xvfb.log" -s '-screen 0 1280x800x24' \
        bash "$source_dir/ui-freeze-test.sh" --inside "$build" "$run" "$3" "${4:-64}"
fi

shift
build=$1 run=$2 scenario=$3 bits=$4
# programs-late: programs-art with links to a program that is not there and then comes
late_target=
theme_test=
if [[ $scenario == programs-late ]]; then
    scenario=programs-art late_target=LateProgram.exe
    export FREEZE_ART_TARGET="C:\\windows\\$late_target"
elif [[ $scenario == programs-theme ]]; then
    scenario=programs-art theme_test=1
fi
cd "$build"
export HOME="$run/home" XDG_DATA_HOME="$run/data" WINEPREFIX="$run/prefix"
export WINESERVER="$build/server/wineserver" WINELOADER="$build/wine"
export WINEDEBUG=-all WINEDLLOVERRIDES='mscoree,mshtml=;winemenubuilder.exe=d'
export WEX_FREEZE_PATH="$HOME/stalled" WEX_FREEZE_GATE="$run/gate" WEX_FREEZE_LOG="$run/stalls.log"
unset WEX_FREEZE_EXE
if [[ $scenario == server ]]; then export WEX_FREEZE_EXE=wineserver; fi
mkdir -p "$WEX_FREEZE_PATH" "$HOME/Desktop" "$WINEPREFIX" "$XDG_DATA_HOME"
hostcc=gcc
case "$bits" in 32) pecc=i686-w64-mingw32-gcc ;; 64) pecc=x86_64-w64-mingw32-gcc ;; esac
"$hostcc" -Wall -Wextra -Werror -fPIC -shared -o "$run/preload.so" "$source_dir/ui-freeze-preload.c" -ldl
"$pecc" -Wall -Wextra -Werror -municode -o "$run/probe.exe" "$source_dir/ui-freeze-probe.c" -lole32 -luuid -lgdi32

winpath() { printf 'Z:%s' "${1//\//\\}"; }
pause_until() {
    local attempts=$1
    shift
    while (( attempts-- > 0 )); do
        if "$@"; then return 0; fi
        sleep .1
    done
    return 1
}
pids=()
action_helper=
helper_identity=
finish() {
    rm -f -- "$WEX_FREEZE_GATE"
    local pid
    if [[ -n $helper_identity && $(ps -p "$action_helper" -o lstart=) == "$helper_identity" ]]; then
        kill "$action_helper" 2>/dev/null || true
    fi
    for pid in "${pids[@]}"; do
        if [[ $(jobs -pr) =~ (^|[[:space:]])$pid($|[[:space:]]) ]]; then kill "$pid" 2>/dev/null || true; fi
    done
    wait || true
}
trap finish EXIT
trap 'exit 130' INT
trap 'exit 143' TERM
export LD_PRELOAD="$run/preload.so"
"$WINESERVER" -f -p >"$run/server.log" 2>&1 & server=$!; pids+=("$server")
timeout 120 "$WINELOADER" wineboot -i >"$run/wineboot.log" 2>&1
linkdir="$WINEPREFIX/drive_c/users/$(id -un)/Desktop"
test -d "$linkdir"
if [[ $scenario == delete-helper ]]; then
    mkdir "$run/literal"
    touch "$run/literal/a*" "$run/literal/a (1)"
    timeout 30 "$WINELOADER" "$run/probe.exe" delete-helper "$(winpath "$run/literal/a*")"
    test -f "$run/literal/a*" && test -f "$run/literal/a (1)"
    exit $?
fi
if [[ $scenario == folder ]]; then
    mkdir "$WEX_FREEZE_PATH/FreezeFolder"
    folder="$WEX_FREEZE_PATH/FreezeFolder"
else
    mkdir "$run/FreezeFolder"
    folder="$run/FreezeFolder"
fi
touch "$folder/sample.txt"
touch "$WEX_FREEZE_PATH/server-open.txt"
if [[ $scenario == toolbar ]]; then
    launch_dir="$(dirname -- "$linkdir")/AppData/Roaming/Microsoft/Internet Explorer/Quick Launch"
    mkdir -p -- "$launch_dir/FreezeMount"
    WEX_FREEZE_PATH=$(realpath -- "$launch_dir/FreezeMount")
elif [[ $scenario == desktop || $scenario == close ]]; then
    # Isolate enumeration from unrelated queries of T: during desktop refresh.
    mkdir -- "$linkdir/FreezeMount"
    export WEX_FREEZE_PATH
    WEX_FREEZE_PATH=$(realpath -- "$linkdir/FreezeMount")
elif [[ $scenario != visual ]]; then
    case "$scenario" in healthy|close-*|programs|recent|recent-quota|task|wallpaper|*-action|*-local|*-fresh|programs-art) ;; *) ln -s -- "$WEX_FREEZE_PATH" "$linkdir/FreezeMount" ;; esac
fi
if [[ $scenario == visual || $scenario == healthy ]]; then
    python3 "$source_dir/ui-freeze-visual.py" fixture "$linkdir"
elif [[ $scenario == close-menu || $scenario == close-delete ]]; then
    mkdir "$linkdir/CloseFirst" "$linkdir/CloseSecond"
elif [[ $scenario == programs || $scenario == recent || $scenario == recent-quota ]]; then
    if [[ $scenario == recent-quota ]]; then mkdir "$WEX_FREEZE_PATH"/Recent{0..7}; fi
    timeout 30 "$WINELOADER" "$run/probe.exe" menu-link "$scenario" "$(winpath "$WEX_FREEZE_PATH")" >"$run/link.log" 2>&1
elif [[ $scenario == programs-art ]]; then
    if [[ -n $theme_test ]]; then
        mkdir "$WEX_FREEZE_PATH/BlockedProgram"
        timeout 30 "$WINELOADER" "$run/probe.exe" menu-link programs "$(winpath "$WEX_FREEZE_PATH/BlockedProgram")"
        timeout 30 "$WINELOADER" "$run/probe.exe" theme-links >"$run/link.log" 2>&1
        touch "$WEX_FREEZE_GATE"
    else
        timeout 60 "$WINELOADER" "$run/probe.exe" art-links >"$run/link.log" 2>&1
    fi
elif [[ $scenario == task ]]; then
    cp "$run/probe.exe" "$WEX_FREEZE_PATH/FreezeTask.exe"
elif [[ $scenario == wallpaper ]]; then
    timeout 30 "$WINELOADER" "$run/probe.exe" set-wallpaper "$(winpath "$WEX_FREEZE_PATH/test.bmp")" >"$run/wallpaper.log" 2>&1
elif [[ $scenario == shortcut-* ]]; then
    mkdir "$WEX_FREEZE_PATH/FreezeTarget"
    timeout 30 "$WINELOADER" "$run/probe.exe" link "$(winpath "$linkdir/FreezeShortcut.lnk")" \
        "$(winpath "$WEX_FREEZE_PATH/FreezeTarget")" >"$run/link.log" 2>&1
elif [[ $scenario == delete-* ]]; then
    mkdir "$linkdir/FreezeDelete"
    WEX_FREEZE_PATH=$(realpath -- "$linkdir/FreezeDelete")
elif [[ $scenario != toolbar && $scenario != *-fresh ]]; then
    ln -s -- "$HOME/stalled" "$WINEPREFIX/dosdevices/t:"
    timeout 30 "$WINELOADER" "$run/probe.exe" link "$(winpath "$linkdir/FreezeShortcut.lnk")" 'T:\' >"$run/link.log" 2>&1
fi

# Boot and the shortcut helper can start an implicit desktop. Start the
# measured shell in a fresh server session on the same disposable prefix.
if kill -0 "$server" 2>/dev/null; then kill "$server" 2>/dev/null || :; fi
wait "$server" || true
pids=()
"$WINESERVER" -f -p >"$run/server.log" 2>&1 & server=$!; pids+=("$server")
if [[ $scenario == visual ]]; then
    python3 "$source_dir/ui-freeze-visual.py" watch "$run" >"$run/visual.log" 2>&1 & observer=$!; pids+=("$observer")
    pause_until 30 test -f "$run/observer-ready" || { cat "$run/visual.log"; exit 1; }
    python3 "$source_dir/ui-freeze-visual.py" stamp "$run/launch-ns"
fi
shell_debug=${WEX_FREEZE_SHELL_DEBUG:-err+all,warn+explorer}
case "$scenario" in
    *-action|*-local|recent-quota) shell_debug="$shell_debug,trace+explorer" ;;
    *-fresh) shell_debug="$shell_debug,trace+menu" ;;
    programs-art) shell_debug="$shell_debug,trace+startmenu" ;;
esac
WINEDEBUG=$shell_debug \
    "$WINELOADER" explorer.exe /desktop=Default,1280x800 /shell >"$run/shell.log" 2>&1 & shell=$!; pids+=("$shell")
sleep 3
if [[ $scenario == task ]]; then
    env -u LD_PRELOAD "$WINELOADER" "$WEX_FREEZE_PATH/FreezeTask.exe" task-app "$(winpath "$run/trigger")" >"$run/task.log" 2>&1 & pids+=("$!")
    pause_until 100 grep -qs '^APP_READY$' "$run/task.log" || { cat "$run/task.log"; exit 1; }
elif [[ $scenario != close && $scenario != visual && $scenario != programs && $scenario != recent && $scenario != recent-quota &&
        $scenario != toolbar && $scenario != wallpaper && $scenario != *-action &&
        $scenario != *-local && $scenario != *-fresh && $scenario != programs-art &&
        $scenario != close-* ]]; then
    "$WINELOADER" explorer.exe "$(winpath "$folder")" >"$run/folder.log" 2>&1 & pids+=("$!")
    "$WINELOADER" explorer.exe '::{20D04FE0-3AEA-1069-A2D8-08002B30309D}' >"$run/drives.log" 2>&1 & pids+=("$!")
fi
# The sampler is a separate process, not subject to the file interposer.
start_probe() {
env -u LD_PRELOAD "$WINELOADER" "$run/probe.exe" "$scenario" "$(winpath "$run/trigger")" \
    "$(winpath "$run/sample")" >"$run/probe.log" 2>&1 & probe=$!; pids+=("$probe")
}
start_probe
probe_says() { grep -qs "^$1$" "$run/probe.log" || ! kill -0 "$probe" 2>/dev/null; }
pause_until 380 probe_says READY || :
if ! grep -qs '^READY$' "$run/probe.log"; then
    cat "$run/probe.log"; echo "FAIL fixture never ready"; exit 1
fi
if [[ $scenario == close-* ]]; then
    touch "$run/trigger"
    rc=0
    wait "$probe" || rc=$?
    cat "$run/probe.log"
    (( rc == 0 )) && test -d "$linkdir/CloseSecond"
    exit $?
fi
if [[ $scenario == healthy ]]; then
    python3 "$source_dir/ui-freeze-visual.py" shot "$run/folder.png"
    touch "$run/trigger"
    pause_until 60 probe_says START_VISIBLE || :
    grep -qs '^START_VISIBLE$' "$run/probe.log"
    python3 "$source_dir/ui-freeze-visual.py" shot "$run/start.png"
    touch "$run/sample"
    wait "$probe"
    cat "$run/probe.log"
    exit 0
fi
if [[ $scenario == *-fresh || $scenario == programs-art ]]; then
    touch "$run/trigger"
    rc=0
    wait "$probe" || rc=$?
    cat "$run/probe.log"
    if (( rc )); then exit "$rc"; fi
    if [[ $scenario == programs-art ]]; then
        if [[ -n $theme_test ]]; then
            pause_until 50 grep -qs 'explorer.exe .*BlockedProgram' "$WEX_FREEZE_LOG" ||
                { echo "FAIL Programs link did not stall before the theme change"; exit 1; }
            seen=$(wc -l <"$run/shell.log")
            cp "$source_dir/../src/resources/themes/HighContrastBlack.theme" "$run/HighContrastBlack.theme"
            if ! env -u LD_PRELOAD timeout 30 "$WINELOADER" "$run/probe.exe" apply-theme "$(winpath "$run/HighContrastBlack.theme")"; then
                echo "FAIL could not apply the test theme"
                exit 1
            fi
            rm "$run/trigger" "$run/probe.log"
            start_probe
            pause_until 380 probe_says READY || :
            touch "$run/trigger"
            wait "$probe" || { cat "$run/probe.log"; echo "FAIL opening Programs after changing the theme"; exit 1; }
            loaded=$(tail -n "+$((seen + 1))" "$run/shell.log" |
                grep ' Programs icon .*ReviewArt.* loaded$' | grep -o 'ReviewArt[0-9][0-9][0-9]' | sort -u | wc -l) || :
            echo "Programs after theme change with gate still held: $loaded of 8 healthy icons"
            [[ $loaded == 8 && -e $WEX_FREEZE_GATE ]]
            exit $?
        fi
        total=$(grep -c 'initial Programs icon .*ReviewArt' "$run/shell.log" || :)
        generic=$(grep -c 'initial Programs icon .*ReviewArt.* generic$' "$run/shell.log" || :)
        late=$(grep -c 'late Programs icon .*ReviewArt' "$run/shell.log" || :)
        echo "Programs fixture: $generic generic of $total initial icons; $late updated while open"
        [[ $total == 150 ]] || exit 1
        [[ -n $late_target ]] || exit 0
        [[ $generic == 150 ]] || { echo "FAIL a missing program's picture counts as its own"; exit 1; }
        # the program comes: the next opening asks again and shows its own picture
        cp "$WINEPREFIX/drive_c/windows/notepad.exe" "$WINEPREFIX/drive_c/windows/$late_target"
        seen=$(wc -l <"$run/shell.log")
        rm "$run/trigger" "$run/probe.log"
        start_probe
        pause_until 380 probe_says READY || :
        touch "$run/trigger"
        wait "$probe" || { cat "$run/probe.log"; echo "FAIL second opening"; exit 1; }
        loaded=$(tail -n "+$((seen + 1))" "$run/shell.log" | grep -c ' Programs icon .*ReviewArt.* loaded$' || :)
        echo "Programs fixture: $loaded of 150 with the program's own picture at the next opening"
        (( loaded > 0 ))
        exit $?
    fi
    name=ReviewNewDocument
    if [[ $scenario == programs-fresh ]]; then name=ReviewNewProgram; fi
    if ! grep -Eq ":trace:menu:.*$name" "$run/shell.log"; then
        echo "FAIL Start fixture $name missing from popup"
        exit 1
    fi
    echo "Start fixture $name visible in popup"
    exit 0
fi
if [[ $scenario == visual ]]; then
    icons_ready() { test -f "$run/icons-ready" || ! kill -0 "$observer" 2>/dev/null; }
    pause_until 440 icons_ready || :
    test -f "$run/icons-ready" || { cat "$run/visual.log"; echo "FAIL icons never ready"; exit 1; }
    python3 "$source_dir/ui-freeze-visual.py" cool "$linkdir"
    touch "$run/trigger"
    pause_until 50 probe_says DONE || :
    grep -qs '^DONE$' "$run/probe.log" || { cat "$run/probe.log"; exit 1; }
    sleep 1
    touch "$run/visual-done"
    rc=0
    wait "$observer" || rc=$?
    cat "$run/visual.log" "$run/probe.log"
    exit "$rc"
fi
# The icons are read ahead and kept: a link that looks changed is read again, now from a target that does not answer.
if [[ $scenario == programs ]]; then find "$WINEPREFIX/drive_c/users" -name FreezeMenu.lnk -exec touch {} +; fi
if [[ $scenario != *-local ]]; then touch "$WEX_FREEZE_GATE"; fi
touch "$run/trigger"
if [[ $scenario == server ]]; then
    "$WINELOADER" "$run/probe.exe" open 'T:\server-open.txt' >"$run/open.log" 2>&1 & pids+=("$!")
fi
if [[ $scenario == close ]]; then
    if ! pause_until 60 grep -qs '^[0-9][0-9]*/[0-9][0-9]* explorer.exe .* /.*Desktop/FreezeMount$' "$WEX_FREEZE_LOG"; then
        echo "FAIL no blocked Desktop listing in the measured prefix"
        exit 2
    fi
elif [[ $scenario != *-local ]] && ! pause_until 60 test -s "$WEX_FREEZE_LOG"; then
    echo "NOTE no intercepted call for $scenario; sampling anyway"
fi
# Leave the gate armed past the preflight budget and helper startup.
if [[ $scenario == *-action ]]; then sleep 1; fi
if [[ $scenario == recent-quota ]]; then
    sleep .3
    recent_jobs=0
    if [[ -s $WEX_FREEZE_LOG ]]; then
        recent_jobs=$(awk '$2 == "explorer.exe" && /\/Recent[0-7]$/ {print $1}' "$WEX_FREEZE_LOG" | sort -u | wc -l)
    fi
    if (( !recent_jobs )); then echo 'FAIL no stalled Recent icon jobs'; exit 2; fi
    touch "$linkdir/ReviewLocalDesktop.txt"
    started=$(date +%s%3N)
fi
touch "$run/sample"
if [[ $scenario == *-action || $scenario == *-local ]]; then
    pause_until 200 probe_says SAMPLED || :
    if ! grep -qs '^SAMPLED$' "$run/probe.log"; then
        cat "$run/probe.log"; echo "FAIL action sampler did not finish"; exit 1
    fi
    if [[ $scenario == *-action && -s $WEX_FREEZE_LOG ]]; then
        # The shell hits the gate first. On handoff its helper is the
        # only other Explorer process that can hit it before release.
        action_helper=$(awk -F / '/^[0-9]+\/[0-9]+ explorer.exe / {
            if (!shell) shell=$1; else if ($1 != shell) { print $1; exit }
        }' "$WEX_FREEZE_LOG")
        if [[ -n $action_helper ]]; then helper_identity=$(ps -p "$action_helper" -o lstart= || :); fi
    fi
    rm -f -- "$WEX_FREEZE_GATE"
    touch "$run/released"
fi
pause_until 200 probe_says DONE || :
if ! grep -qs '^DONE$' "$run/probe.log"; then
    echo "FAIL sampler did not finish successfully (server pid $server)"
    cat "$run/probe.log"
    if [[ -s $WEX_FREEZE_LOG ]]; then cat "$WEX_FREEZE_LOG"; fi
    if [[ $scenario == *-action || $scenario == *-local ]]; then
        grep 'Desktop action helper' "$run/shell.log" || :
        if [[ $scenario == *-local ]] && grep -q 'Desktop action helper' "$run/shell.log"; then
            echo "FAIL healthy action started the helper"
            exit 1
        fi
    fi
    if [[ $scenario == server ]] && grep -q "^$server/" "$WEX_FREEZE_LOG"; then
        rm -f -- "$WEX_FREEZE_GATE"
        pause_until 100 grep -qs '^DONE$' "$run/probe.log" &&
            echo "NOTE sampler resumed after releasing the wineserver"
    fi
    exit 1
fi
if [[ $scenario == recent-quota ]]; then
    pattern='Published Desktop item .*ReviewLocalDesktop'
    if pause_until 20 grep -qs "$pattern" "$run/shell.log"; then
        echo "Recent quota: $recent_jobs blocked workers, local icon published within $(($(date +%s%3N) - started)) ms"
    else
        echo "Recent quota: $recent_jobs blocked workers, no local icon within 2 s"
        rm -f -- "$WEX_FREEZE_GATE"
        pause_until 50 grep -qs "$pattern" "$run/shell.log" && echo 'Local icon published after release'
        cat "$run/probe.log"
        exit 1
    fi
    (( recent_jobs == 3 )) || { echo "FAIL $recent_jobs blocked workers, MAX_RECENT_ICON_JOBS is 3"; exit 1; }
    grep -qs '^armed Start popup visible$' "$run/probe.log"
fi
rm -f -- "$WEX_FREEZE_GATE"
cat "$run/probe.log"
printf 'Server pid: %s\n' "$server"
if [[ -s $WEX_FREEZE_LOG ]]; then cat "$WEX_FREEZE_LOG"; fi
if [[ -n $action_helper ]]; then
    helper_exited() {
        local state
        state=$(ps -p "$action_helper" -o state=) || return 0
        [[ $state == Z ]]
    }
    if ! pause_until 100 helper_exited; then
        echo "FAIL action helper $action_helper did not exit after release"
        exit 1
    fi
    echo "Action helper $action_helper exited after release"
    helper_identity=
fi
if [[ $scenario == delete-* ]]; then
    if ! pause_until 60 test -d "$XDG_DATA_HOME/Trash/files/FreezeDelete" || [[ -e "$linkdir/FreezeDelete" ]]; then
        echo "FAIL confirmed test folder did not move to the Recycle Bin"
        exit 1
    fi
    echo "Test folder moved to the Recycle Bin"
    if [[ $scenario == delete-local ]] && ! grep -q '^Delete confirmation from shell ' "$run/probe.log"; then
        echo "FAIL healthy delete did not use the shell dialog"
        exit 1
    fi
fi
if grep -q '^healthy .* no-reply' "$run/probe.log"; then echo "FAIL unresponsive control"; exit 1; fi
if [[ $scenario == shortcut ]]; then
    for window in SHELLDLL_DefView Shell_TrayWnd; do
        if ! grep -q "^armed .* $window .* reply " "$run/probe.log"; then
            echo "FAIL $window did not reply while the shortcut drive was held"
            exit 1
        fi
    done
fi
if [[ $scenario != *-local && ! -s $WEX_FREEZE_LOG ]]; then echo "INCONCLUSIVE no intercepted call"; exit 2; fi
