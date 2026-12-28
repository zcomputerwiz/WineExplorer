#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# wex-pc-report: collect a privacy-cleaned diagnostic report about this computer
# into one UTF-8 text file in the user's Documents folder (and any plugged-in
# USB stick with a wex-report/ folder).
#
# Installed as /usr/local/bin/wex-pc-report by installer/package-wine.sh.
# No new packages required (uses bash + standard tools + python3).

set -u
umask 077

# The helper has no destination argument. Only the unprivileged receiver
# creates part files. Frames consist of "name byte-count\n" and exactly
# byte-count bytes. An omitted frame means the part was unavailable.
part_tools() {
    "${PYTHON[@]}" -I -B - "$@" <<'PYEOF'
import collections
import os
from pathlib import Path
import re
import selectors
import signal
import subprocess
import sys
import time

mode = sys.argv[1]
CAP = 262144
jobs = {
    "journal-warn.txt": ["journalctl", "-q", "-b", "-p", "warning", "--no-pager"],
    "journal-prev-warn.txt": ["journalctl", "-q", "-b", "-1", "-p", "warning", "--no-pager"],
    "journal-kmsg.txt": ["journalctl", "-q", "-k", "-b", "--no-pager"],
    "journal-startup-check.txt": ["journalctl", "-q", "-u", "wex-startup-check.service", "--no-pager"],
    "journal-sleep.txt": ["journalctl", "-q", "--no-pager", "-n", "200", "-g",
                          "suspend|resume|PM: suspend|woke|Going to sleep"],
    "coredump.txt": ["coredumpctl", "list", "--no-pager"],
    "vintner.txt": ["vintner", "status", "--json"],
}
names = {"smart.txt", "dmi.txt", "secrets-serials.txt", "secrets-ssids.txt",
         "journal-boots.txt", *jobs}

def receive(folder):
    missing = names.copy()
    with os.fdopen(3, "rb") as stream:
        if stream.readline(16) != b"WEX1\n":
            return 1
        while header := stream.readline(80):
            match = re.fullmatch(rb"([a-z-]+\.txt) ([0-9]{1,6})\n", header)
            if not match:
                return 1
            name, size = match[1].decode(), int(match[2])
            if name not in missing or size > CAP:
                return 1
            data = stream.read(size)
            if len(data) != size:
                return 1
            # No duplicate names, hence at most len(names) * CAP bytes.
            with (folder / name).open("xb") as dest:
                dest.write(data)
            missing.remove(name)
    for name in sorted(missing):
        print(f"root part {name} (missing, failed or timed out)")
    return 0

if mode == "receive":
    sys.exit(receive(Path(sys.argv[2])))

# The privileged invocation has a clean environment. Direct, unprivileged
# fixture runs may shorten the budget or substitute command/keyfile paths.
budget = min(90, int(os.getenv("WEX_PC_REPORT_ROOT_TIMEOUT", "90")))
if mode == "user":
    budget = int(sys.argv[2])
elif mode == "history":
    budget = min(budget, int(sys.argv[2]))
deadline = time.monotonic() + budget

def finish_collection(signum, frame):
    # The receiver has all complete frames and can report the omissions.
    sys.exit(0)

if mode == "root":
    # Also cover file reads and discovery outside the individual commands.
    signal.signal(signal.SIGALRM, finish_collection)
    signal.setitimer(signal.ITIMER_REAL, max(0.001, deadline - time.monotonic()))

command_limit = int(os.getenv("WEX_PC_REPORT_CMD_TIMEOUT", "20"))
cap = min(CAP, int(os.getenv("WEX_PC_REPORT_CMD_MAX_BYTES", str(CAP))))

def complete(data):
    return data[:data.rfind(b"\n") + 1]

def command(argv, consume=None, limit=None):
    """Bound command output, or reduce complete lines over the entire stream."""
    end = min(deadline, time.monotonic() + (limit or command_limit))
    if time.monotonic() >= end:
        return None
    try:
        proc = subprocess.Popen(argv, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                                stderr=subprocess.DEVNULL, start_new_session=True)
    except OSError:
        return None
    data = b""
    skipping = False
    with proc.stdout, selectors.DefaultSelector() as selector:
        selector.register(proc.stdout, selectors.EVENT_READ)
        try:
            while (left := end - time.monotonic()) > 0 and selector.select(left):
                chunk = os.read(proc.stdout.fileno(), 65536)
                if not chunk:
                    status = proc.wait(timeout=max(0, end - time.monotonic()))
                    # smartctl also sets exit bits to report unhealthy disks.
                    if status and (argv[0] != "smartctl" or not data):
                        return None
                    if consume and data and not skipping:
                        consume(data)
                    return data
                data += chunk
                if consume is None:
                    if len(data) > cap:
                        return complete(data[:cap])
                    continue
                lines = data.split(b"\n")
                data = lines.pop()
                for line in lines:
                    if not skipping:
                        consume(line)
                    skipping = False
                if len(data) > CAP:
                    data = b""
                    skipping = True
        except (OSError, subprocess.TimeoutExpired):
            return None
        finally:
            if proc.returncode is None:
                try:
                    os.killpg(proc.pid, signal.SIGKILL)
                except OSError:
                    pass
                proc.poll()
    return None

def history():
    boots = collections.deque(maxlen=5)
    def remember(line):
        fields = line.split()
        if len(fields) >= 2 and re.fullmatch(rb"-?\d+", fields[0]) and re.fullmatch(rb"[0-9a-fA-F]{32}", fields[1]):
            boots.append((fields[0].decode(), fields[1].decode()))
    command(["journalctl", "-q", "--list-boots", "--no-pager"], remember)
    if not boots:
        return None
    rows = []
    for index, boot_id in reversed(boots):
        times = {}
        def milestone(line):
            match = re.match(rb"^\[\s*(\d+\.\d+)\].*?\b(Started lightdm|Finished wex-startup-check)\.service\b", line)
            if match:
                times.setdefault(match[2], match[1].decode() + " s")
        command(["journalctl", "-q", "-b", boot_id, "-o", "short-monotonic",
                 "-u", "lightdm.service", "-u", "wex-startup-check.service", "--no-pager"], milestone)
        logon = times.get(b"Started lightdm", "unavailable")
        ready = times.get(b"Finished wex-startup-check", "unavailable")
        rows.append(f"Boot {index}: logon {logon}, startup check {ready}\n")
    return "".join(rows).encode()

def wifi_names():
    for key, default in (("WEX_PC_REPORT_NM_DIR", "/etc/NetworkManager/system-connections"),
                         ("WEX_PC_REPORT_NM_RUN_DIR", "/run/NetworkManager/system-connections")):
        for path in Path(os.getenv(key, default)).glob("*"):
            if time.monotonic() >= deadline:
                return
            try:
                if path.is_symlink() or not path.is_file():
                    continue
                with path.open("rb") as f:
                    data = f.read(CAP + 1)
            except OSError:
                continue
            if len(data) > CAP:
                data = complete(data[:CAP])
            fields = dict(re.findall(rb"(?m)^[ \t]*(id|type|ssid)[ \t]*=[ \t]*(.*)$", data))
            if fields.get(b"type", b"").strip() in (b"wifi", b"802-11-wireless"):
                yield fields.get(b"id", b"")
            ssid = fields.get(b"ssid", b"").strip()
            if re.fullmatch(rb"(?:\d{1,3};)+", ssid):
                try:
                    ssid = bytes(map(int, ssid[:-1].split(b";")))
                except ValueError:
                    pass
            yield ssid
    if mode == "user":
        for fields, args in (("SSID", ["dev", "wifi"]), ("NAME,TYPE", ["connection", "show"])):
            output = command(["nmcli", "-t", "-f", fields, *args], limit=5)
            for line in (output or b"").splitlines():
                if fields == "NAME,TYPE":
                    line, _, kind = line.rpartition(b":")
                    if kind not in (b"wifi", b"802-11-wireless"):
                        continue
                yield re.sub(rb"\\([:\\])", rb"\1", line)

def serials():
    for path in [*(dmi / key for key in ("product_serial", "board_serial", "chassis_serial", "product_uuid")),
                 *Path("/sys/class/power_supply").glob("*/serial_number")]:
        try:
            yield path.read_bytes().strip()
        except OSError:
            pass
    for path in Path(os.getenv("WEX_PC_REPORT_BY_ID", "/dev/disk/by-id")).glob("*"):
        yield os.fsencode(path.name)
    disks = command(["lsblk", "-dno", "SERIAL,WWN"])
    for line in (disks or b"").splitlines():
        yield from line.split()
        # Preserve serials containing spaces as well as individual values.
        yield re.split(rb"\s+0x[0-9A-Fa-f]+\s*$", line.strip())[0]

def lines(values):
    data = bytearray()
    for value in values:
        if time.monotonic() >= deadline or len(data) + len(value) + 1 > cap:
            break
        if value:
            data.extend(value + b"\n")
    return bytes(data)

dmi = Path("/sys/class/dmi/id")
if mode == "user":
    folder = Path(sys.argv[3])
    (folder / "secrets-ssids.txt").write_bytes(lines(wifi_names()))
    (folder / "secrets-serials.txt").write_bytes(lines(serials()))
    sys.exit(0)
if mode == "history":
    sys.stdout.buffer.write(history() or b"")
    sys.exit(0)

def send(name, data):
    if data is None:
        return
    if len(data) > cap:
        data = complete(data[:cap])
    # Do not interrupt a frame between its length and its last byte.
    signal.pthread_sigmask(signal.SIG_BLOCK, {signal.SIGALRM})
    try:
        stream.write(f"{name} {len(data)}\n".encode())
        stream.write(data)
        stream.flush()
    finally:
        signal.pthread_sigmask(signal.SIG_UNBLOCK, {signal.SIGALRM})

def system_info():
    for key in ("sys_vendor", "product_name", "product_version", "product_family",
                "bios_vendor", "bios_version", "bios_date", "board_vendor", "board_name",
                "board_version", "chassis_vendor", "chassis_type"):
        try:
            yield key.encode() + b": " + (dmi / key).read_bytes().strip()
        except OSError:
            pass

stream = sys.stdout.buffer
stream.write(b"WEX1\n")
stream.flush()
send("secrets-ssids.txt", lines(wifi_names()))
send("dmi.txt", lines(system_info()) or None)
send("secrets-serials.txt", lines(serials()))
smart = bytearray()
for line in (command(["lsblk", "-d", "-n", "-p", "-o", "NAME,TYPE"]) or b"").splitlines():
    fields = line.split()
    if len(fields) == 2 and fields[1] == b"disk" and fields[0].startswith(b"/dev/"):
        result = command(["smartctl", "-H", "-A", os.fsdecode(fields[0])])
        if result:
            smart.extend(b"--- " + fields[0] + b" ---\n" + result + b"\n")
        if len(smart) >= cap or time.monotonic() >= deadline:
            break
send("smart.txt", bytes(smart) or None)
send("journal-boots.txt", history())
for name, argv in jobs.items():
    if time.monotonic() >= deadline:
        break
    send(name, command(argv))
PYEOF
}

PYTHON=(python3)
if [[ ${1:-} == --root-collect ]]; then
    if (( $# != 1 )); then
        echo "wex-pc-report: --root-collect takes no arguments" >&2
        exit 2
    fi
    if [[ $EUID == 0 || -v PKEXEC_UID || -v SUDO_UID || -v SUDO_USER ]]; then
        export PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin
        unset TMPDIR
        private="$(/usr/bin/mktemp -d /tmp/wex-pc-root.XXXXXXXX)" || exit 1
        trap '/usr/bin/rm -rf -- "$private"' EXIT
        trap 'exit 1' HUP INT TERM
        cd "$private" || exit 1
        export TMPDIR="$private"
        PYTHON=(/usr/bin/env -i "PATH=$PATH" "HOME=$private" "TMPDIR=$private" LC_ALL=C.UTF-8 /usr/bin/python3)
    fi
    part_tools root
    exit $?
fi

VERSION="1.1"
CMD_TIMEOUT="${WEX_PC_REPORT_CMD_TIMEOUT:-20}"
TOTAL_TIMEOUT="${WEX_PC_REPORT_TOTAL_TIMEOUT:-180}"
CMD_MAX_BYTES="${WEX_PC_REPORT_CMD_MAX_BYTES:-262144}"
REPORT_MAX_BYTES="${WEX_PC_REPORT_MAX_BYTES:-2097152}"
LINE_MAX_CHARS="${WEX_PC_REPORT_LINE_MAX_CHARS:-199}"

SELF_PATH="$(readlink -f "$0" 2>/dev/null || printf '%s' "$0")"
COMPARE_FILE=""
NO_WAIT=0
MISSING_PARTS=()

usage() {
    cat <<'EOF'
Usage: wex-pc-report [--compare FILE] [--no-wait]

Collects a privacy-cleaned diagnostic report about this computer and saves it
to your Documents folder as "WineExplorer report YYYY-MM-DD HH-MM-SS.txt"
(and copies it to any USB stick containing a wex-report/ folder).

Options:
  --compare FILE   Compare section timings against an earlier report file.
  --no-wait        Do not wait for Enter before closing the terminal.
  --help           Show this help text.
EOF
}

# ------------------------------------------------------------------ arg parsing
while [ $# -gt 0 ]; do
    case "$1" in
        --compare)
            if [ $# -lt 2 ]; then
                echo "wex-pc-report: --compare requires a file path" >&2
                exit 2
            fi
            COMPARE_FILE="$2"
            shift 2
            ;;
        --compare=*)
            COMPARE_FILE="${1#--compare=}"
            shift
            ;;
        --no-wait)
            NO_WAIT=1
            shift
            ;;
        --help|-h)
            usage
            exit 0
            ;;
        *)
            echo "wex-pc-report: unknown option: $1" >&2
            usage >&2
            exit 2
            ;;
    esac
done

if [ -n "$COMPARE_FILE" ] && [ ! -r "$COMPARE_FILE" ]; then
    echo "wex-pc-report: cannot read comparison file: $COMPARE_FILE" >&2
    exit 2
fi

if ! command -v python3 >/dev/null 2>&1; then
    echo "wex-pc-report: python3 is required but not found" >&2
    exit 1
fi

TMP_DIR="$(mktemp -d "${TMPDIR:-/tmp}/wex-pc-report.XXXXXX")" || exit 1
chmod 700 "$TMP_DIR"
mkdir -p "$TMP_DIR/root" "$TMP_DIR/raw"
chmod 700 "$TMP_DIR/root" "$TMP_DIR/raw"
cleanup() {
    rm -rf "$TMP_DIR"
}
trap cleanup EXIT INT TERM

RAW_REPORT="$TMP_DIR/raw/report.txt"
TIMINGS_FILE="$TMP_DIR/raw/timings.tsv"
: > "$RAW_REPORT"
: > "$TIMINGS_FILE"

now_ms() {
    python3 -c 'import time; print(int(time.monotonic()*1000))'
}

remaining_sec() {
    local elapsed=$(( SECONDS - START_EPOCH ))
    local rem=$(( TOTAL_TIMEOUT - elapsed ))
    if [ "$rem" -lt 0 ]; then
        rem=0
    fi
    printf '%s' "$rem"
}

# Clip the remaining shell pipelines to the same user budget as run_cmd.
bounded() {
    local limit="$1" left
    shift
    left="$(remaining_sec)"
    (( left > 0 )) || return 124
    (( limit > left )) && limit="$left"
    command -v timeout >/dev/null 2>&1 || return 127
    timeout -k 2 "$limit" "$@"
}

append_line() {
    printf '%s\n' "$*" >> "$RAW_REPORT"
}

section_start() {
    CUR_SECTION="$1"
    CUR_START_MS="$(now_ms)"
    printf '\n================================================================\n' >> "$RAW_REPORT"
    printf 'SECTION: %s\n' "$CUR_SECTION" >> "$RAW_REPORT"
    printf '================================================================\n' >> "$RAW_REPORT"
}

section_end() {
    local end_ms
    end_ms="$(now_ms)"
    local dur_ms=$(( end_ms - CUR_START_MS ))
    printf '%s\t%s\n' "$CUR_SECTION" "$dur_ms" >> "$TIMINGS_FILE"
    local secs=$(( dur_ms / 1000 ))
    local rem=$(( dur_ms % 1000 ))
    printf '[Time: %d.%03d s]\n' "$secs" "$rem" >> "$RAW_REPORT"
}

# Run a command with per-command timeout, global budget check, and streaming byte cap.
# Never crashes the report on missing/failing/hanging/huge-output commands.
run_cmd() {
    local label="$1"
    local cmd="$2"
    shift 2
    local rem
    rem="$(remaining_sec)"
    if [ "$rem" -le 0 ]; then
        printf '\n[%s]: skipped (total time limit of %d s reached)\n' "$label" "$TOTAL_TIMEOUT" >> "$RAW_REPORT"
        MISSING_PARTS+=("$label (time limit)")
        return 0
    fi
    local limit="$CMD_TIMEOUT"
    if [ "$rem" -lt "$limit" ]; then
        limit="$rem"
    fi
    if ! command -v "$cmd" >/dev/null 2>&1; then
        printf '\n[%s]: unavailable (%s not installed)\n' "$label" "$cmd" >> "$RAW_REPORT"
        MISSING_PARTS+=("$label ($cmd missing)")
        return 0
    fi

    printf '\n--- %s ---\n' "$label" >> "$RAW_REPORT"
    local cap_out="$TMP_DIR/raw/cmd.out"
    local rc=0
    local truncated=0

    # Stream stdout+stderr with a strict byte cap and kill the command once cap or timeout hits.
    python3 - "$limit" "$CMD_MAX_BYTES" "$cap_out" "$cmd" "$@" <<'PYEOF'
import os, signal, subprocess, sys, time

limit = float(sys.argv[1])
max_bytes = int(sys.argv[2])
out_path = sys.argv[3]
argv = sys.argv[4:]

try:
    proc = subprocess.Popen(
        argv,
        stdin=subprocess.DEVNULL,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        start_new_session=True,
    )
except OSError as exc:
    with open(out_path, "wb") as f:
        f.write(f"cannot run {argv[0]}: {exc}\n".encode("utf-8", "replace"))
    sys.exit(127)

deadline = time.monotonic() + limit
written = 0
truncated = False
timed_out = False
fd = proc.stdout.fileno()
os.set_blocking(fd, False)

with open(out_path, "wb") as out:
    while True:
        now = time.monotonic()
        if now >= deadline:
            timed_out = True
            break
        try:
            chunk = os.read(fd, 65536)
        except BlockingIOError:
            if proc.poll() is not None:
                break
            time.sleep(0.05)
            continue
        except OSError:
            break
        if not chunk:
            break
        keep = max_bytes - written
        if keep <= 0:
            truncated = True
            break
        if len(chunk) > keep:
            out.write(chunk[:keep])
            written += keep
            truncated = True
            break
        out.write(chunk)
        written += len(chunk)

if not timed_out and not truncated:
    # A child may close stdout and keep running.
    try:
        rc = proc.wait(timeout=max(0, deadline - time.monotonic()))
    except subprocess.TimeoutExpired:
        timed_out = True

if timed_out or truncated:
    for sig in (signal.SIGTERM, signal.SIGKILL):
        try:
            os.killpg(proc.pid, sig)
        except OSError:
            break
        try:
            proc.wait(timeout=1.5)
            break
        except subprocess.TimeoutExpired:
            continue
    else:
        proc.poll()
    rc = 124 if timed_out else 0

with open(out_path, "r+b") as out:
    data = out.read()
    if truncated or timed_out:
        out.seek(data.rfind(b"\n") + 1)
        out.truncate()
    if timed_out:
        out.write(f"\n[cut: command timed out after {int(limit)} s]\n".encode("utf-8"))
    elif truncated:
        out.write(f"\n[cut: output exceeded {max_bytes} bytes]\n".encode("utf-8"))
    elif rc != 0:
        out.write(f"\n[command exited with status {rc}]\n".encode("utf-8"))
sys.exit(rc)
PYEOF
    rc=$?
    cat "$cap_out" >> "$RAW_REPORT" 2>/dev/null || true
    rm -f "$cap_out"
    if [ "$rc" -eq 124 ]; then
        MISSING_PARTS+=("$label (timed out)")
    elif [ "$rc" -ne 0 ]; then
        MISSING_PARTS+=("$label (exit $rc)")
    fi
    return 0
}

# Read one extra byte to distinguish an exact fit from a partial last line.
cap_lines() {
    python3 -c '
import sys
limit = int(sys.argv[1])
data = sys.stdin.buffer.read(limit + 1)
if len(data) > limit:
    data = data[:data.rfind(b"\n", 0, limit) + 1]
sys.stdout.buffer.write(data)
' "${1:-$CMD_MAX_BYTES}"
}

# Print a bounded text file if readable.
show_file() {
    local label="$1"
    local path="$2"
    local max_lines="${3:-0}"
    if [ ! -r "$path" ]; then
        return 1
    fi
    printf '\n--- %s ---\n' "$label" >> "$RAW_REPORT"
    if [ "$max_lines" -gt 0 ]; then
        tail -n "$max_lines" "$path" 2>/dev/null | cap_lines >> "$RAW_REPORT" || true
    else
        cap_lines < "$path" 2>/dev/null >> "$RAW_REPORT" || true
    fi
    printf '\n' >> "$RAW_REPORT"
    return 0
}

# ------------------------------------------------------------------ optional root pass (once)
ROOT_OK=0
ROOT_NOTE="not requested"
get_root_parts() {
    local method="$1"
    shift
    # Keep stdin available to the password prompt. fd 3 carries only frames,
    # since Python reads the receiver program itself from a here-document.
    "$@" --root-collect | part_tools receive "$TMP_DIR/root" 3<&0 > "$TMP_DIR/missing"
    local status=("${PIPESTATUS[@]}")
    if (( status[0] == 0 && status[1] == 0 )); then
        ROOT_OK=1
        ROOT_NOTE="obtained via $method"
        while IFS= read -r item; do
            MISSING_PARTS+=("$item")
        done < "$TMP_DIR/missing"
    else
        ROOT_NOTE="refused or failed ($method)"
        MISSING_PARTS+=("root-only info ($method refused/failed: SMART, root DMI, root journals)")
        # Never use a rejected stream, even if some frames looked valid.
        rm -f -- "$TMP_DIR/root/"*.txt
    fi
}

if [ "${WEX_PC_REPORT_NO_ROOT:-0}" = "1" ]; then
    ROOT_NOTE="skipped (root access disabled)"
    MISSING_PARTS+=("root-only info (SMART, system journal, NetworkManager SSID list)")
elif (( EUID == 0 )); then
    get_root_parts root "$SELF_PATH"
else
    echo "WineExplorer PC Report: root access is optional (for SMART disk health and system logs)."
    if [ -n "${DISPLAY:-}${WAYLAND_DISPLAY:-}" ] && command -v pkexec >/dev/null 2>&1; then
        get_root_parts pkexec pkexec "$SELF_PATH"
    elif command -v sudo >/dev/null 2>&1 && [ -t 0 ]; then
        get_root_parts sudo sudo "$SELF_PATH"
    else
        ROOT_NOTE="no pkexec/sudo prompt available"
        MISSING_PARTS+=("root-only info (no pkexec/sudo available: SMART, root DMI, root journals)")
    fi
fi

START_EPOCH=$SECONDS
part_tools user "$(remaining_sec)" "$TMP_DIR" || MISSING_PARTS+=("local identifier lists")

# ------------------------------------------------------------------ header
REPORT_TS="$(date '+%Y-%m-%d %H:%M:%S %z')"
FILE_TS="$(date '+%Y-%m-%d %H-%M-%S')"
append_line "WineExplorer PC Report v$VERSION"
append_line "Generated: $REPORT_TS"
append_line "Root access: $ROOT_NOTE"
append_line "Notice: personal data has been replaced with placeholders (<user1>, <computer1>, <mac1>, <ip1>, <uuid1>, <serial1>, <ssid1>, <file1>)."
append_line "Please read this file before sending it to anybody."

# ------------------------------------------------------------------ Part 1: The computer
section_start "1. The computer"
if [ -s "$TMP_DIR/root/dmi.txt" ]; then
    show_file "System & BIOS (DMI, no serials)" "$TMP_DIR/root/dmi.txt"
else
    printf '\n--- System & BIOS (DMI, no serials) ---\n' >> "$RAW_REPORT"
    for f in sys_vendor product_name product_version product_family \
             bios_vendor bios_version bios_date board_vendor board_name board_version \
             chassis_vendor chassis_type; do
        if [ -r "/sys/class/dmi/id/$f" ]; then
            printf '%s: %s\n' "$f" "$(cat "/sys/class/dmi/id/$f" 2>/dev/null)" >> "$RAW_REPORT"
        fi
    done
fi

printf '\n--- Boot firmware & Secure Boot ---\n' >> "$RAW_REPORT"
if [ -d /sys/firmware/efi ]; then
    append_line "Firmware mode: UEFI"
    if command -v mokutil >/dev/null 2>&1; then
        run_cmd "mokutil --sb-state" mokutil --sb-state
    else
        sb_file="$(ls /sys/firmware/efi/efivars/SecureBoot-* 2>/dev/null | head -n 1 || true)"
        if [ -n "$sb_file" ] && [ -r "$sb_file" ]; then
            python3 - "$sb_file" >> "$RAW_REPORT" 2>/dev/null <<'PYEOF' || true
import sys
with open(sys.argv[1], "rb") as f:
    data = f.read()
if len(data) >= 5:
    print("SecureBoot:", "enabled" if data[4] == 1 else "disabled")
PYEOF
        else
            append_line "SecureBoot: unknown (efivar unreadable, mokutil missing)"
        fi
    fi
else
    append_line "Firmware mode: BIOS (legacy)"
fi

printf '\n--- Processor & Memory ---\n' >> "$RAW_REPORT"
if [ -r /proc/cpuinfo ]; then
    grep -m 1 '^model name' /proc/cpuinfo >> "$RAW_REPORT" 2>/dev/null || true
    printf 'logical CPUs: %s\n' "$(grep -c '^processor' /proc/cpuinfo 2>/dev/null || echo unknown)" >> "$RAW_REPORT"
fi
if [ -r /proc/meminfo ]; then
    grep -E '^(MemTotal|MemAvailable|SwapTotal|SwapFree):' /proc/meminfo >> "$RAW_REPORT" 2>/dev/null || true
fi
run_cmd "uname -a" uname -a
run_cmd "lspci -nnk" lspci -nnk
run_cmd "lsusb" lsusb
show_file "Input devices (/proc/bus/input/devices)" /proc/bus/input/devices

printf '\n--- Power supplies & Battery ---\n' >> "$RAW_REPORT"
if [ -d /sys/class/power_supply ]; then
    for ps in /sys/class/power_supply/*; do
        [ -d "$ps" ] || continue
        printf '[%s]\n' "$(basename "$ps")" >> "$RAW_REPORT"
        for attr in type status online capacity health cycle_count technology manufacturer model_name energy_full energy_full_design energy_now power_now voltage_now; do
            if [ -r "$ps/$attr" ]; then
                printf '  %s: %s\n' "$attr" "$(cat "$ps/$attr" 2>/dev/null)" >> "$RAW_REPORT"
            fi
        done
    done
else
    append_line "unavailable (/sys/class/power_supply missing)"
fi

run_cmd "lsmod" lsmod

printf '\n--- Missed firmware ---\n' >> "$RAW_REPORT"
if [ -s "$TMP_DIR/root/journal-kmsg.txt" ]; then
    grep -iE 'firmware.*(fail|miss|error|not found|direct-loading.*failed)' "$TMP_DIR/root/journal-kmsg.txt" | head -n 50 >> "$RAW_REPORT" || append_line "none found"
elif command -v journalctl >/dev/null 2>&1; then
    bounded "$CMD_TIMEOUT" journalctl -q -k -b --no-pager 2>/dev/null | cap_lines \
        | grep -iE 'firmware.*(fail|miss|error|not found|direct-loading.*failed)' | head -n 50 >> "$RAW_REPORT" || append_line "none found"
elif command -v dmesg >/dev/null 2>&1; then
    bounded "$CMD_TIMEOUT" dmesg 2>/dev/null | cap_lines \
        | grep -iE 'firmware.*(fail|miss|error|not found|direct-loading.*failed)' | head -n 50 >> "$RAW_REPORT" || append_line "none found"
else
    append_line "unavailable (no journalctl/dmesg)"
fi
section_end

# ------------------------------------------------------------------ Part 2: Disk
section_start "2. Disk"
run_cmd "lsblk disks" lsblk -d -o NAME,SIZE,ROTA,TRAN,MODEL
run_cmd "lsblk partitions" lsblk -o NAME,SIZE,FSTYPE,TYPE,MOUNTPOINT
run_cmd "df free space" df -h -x tmpfs -x devtmpfs -x squashfs
if [ -s "$TMP_DIR/root/smart.txt" ]; then
    show_file "SMART health (smartctl)" "$TMP_DIR/root/smart.txt"
elif [ "$ROOT_OK" -eq 1 ]; then
    append_line "SMART health: smartctl not installed or no disks found"
else
    append_line "SMART health: skipped (requires root)"
fi

printf '\n--- Gentle read-only disk speed test (max 10 s, reads only) ---\n' >> "$RAW_REPORT"
if [ "$(remaining_sec)" -gt 0 ]; then
    bounded 12 python3 - >> "$RAW_REPORT" 2>&1 <<'PYEOF' || append_line "[speed test failed or timed out]"
import os, random, time

deadline = time.monotonic() + 10.0
walk_end = time.monotonic() + 2.0
candidates = []
for root in ("/usr/lib", "/usr/local/lib", "/usr/share"):
    if not os.path.isdir(root):
        continue
    for dirpath, _, filenames in os.walk(root):
        if time.monotonic() >= walk_end:
            break
        for fn in filenames:
            if time.monotonic() >= walk_end:
                break
            p = os.path.join(dirpath, fn)
            try:
                st = os.lstat(p)
                if os.path.isfile(p) and not os.path.islink(p) and st.st_size >= 65536:
                    candidates.append((p, st.st_size))
            except OSError:
                pass
            if len(candidates) >= 2000:
                break
        if len(candidates) >= 2000:
            break
    if len(candidates) >= 2000 or time.monotonic() >= walk_end:
        break

advised = failed = 0
def advise(f, offset, size):
    global advised, failed
    try:
        os.posix_fadvise(f.fileno(), offset, size, os.POSIX_FADV_DONTNEED)
        advised += 1
    except (OSError, AttributeError):
        failed += 1

if not candidates:
    print("skipped (no readable installed files >= 64 KB)")
else:
    rng = random.Random(0)
    # 200 random 4 KB reads
    t0 = time.monotonic()
    rand_count = 0
    rand_bytes = 0
    for _ in range(200):
        if time.monotonic() >= deadline:
            break
        p, sz = rng.choice(candidates)
        off = rng.randrange(0, max(1, sz - 4096), 4096) if sz > 4096 else 0
        try:
            with open(p, "rb") as f:
                advise(f, off, 4096)
                f.seek(off)
                data = f.read(4096)
                rand_bytes += len(data)
                rand_count += 1
        except OSError:
            pass
    rand_dt = max(0.0001, time.monotonic() - t0)
    print(f"Random 4 KB reads: {rand_count} reads ({rand_bytes // 1024} KiB) in {rand_dt:.3f} s ({rand_count / rand_dt:.1f} IOPS)")

    # Sequential read up to 100 MB
    seq_target = 100 * 1024 * 1024
    seq_bytes = 0
    t1 = time.monotonic()
    candidates.sort(key=lambda item: item[1], reverse=True)
    for p, _ in candidates:
        if seq_bytes >= seq_target or time.monotonic() >= deadline:
            break
        try:
            with open(p, "rb") as f:
                advise(f, 0, seq_target - seq_bytes)
                while seq_bytes < seq_target and time.monotonic() < deadline:
                    data = f.read(min(1048576, seq_target - seq_bytes))
                    if not data:
                        break
                    seq_bytes += len(data)
        except OSError:
            pass
    seq_dt = max(0.0001, time.monotonic() - t1)
    mb = seq_bytes / (1024 * 1024)
    print(f"Sequential reads: {mb:.1f} MiB in {seq_dt:.3f} s ({mb / seq_dt:.1f} MiB/s)")
    print(f"Cache eviction requested before reads (POSIX_FADV_DONTNEED): {advised} accepted, {failed} unavailable. Caching is still possible.")
PYEOF
else
    append_line "skipped (total time limit reached)"
fi
section_end

# ------------------------------------------------------------------ Part 3: The start
section_start "3. The start"
run_cmd "systemd-analyze" systemd-analyze
if command -v systemd-analyze >/dev/null 2>&1; then
    printf '\n--- systemd-analyze blame (top 30) ---\n' >> "$RAW_REPORT"
    bounded "$CMD_TIMEOUT" systemd-analyze blame --no-pager 2>&1 | head -n 30 | cap_lines >> "$RAW_REPORT" || true
    printf '\n--- systemd-analyze critical-chain (top 30) ---\n' >> "$RAW_REPORT"
    bounded "$CMD_TIMEOUT" systemd-analyze critical-chain --no-pager 2>&1 | head -n 30 | cap_lines >> "$RAW_REPORT" || true
fi

printf '\n--- Boot milestones (seconds since kernel start) ---\n' >> "$RAW_REPORT"
python3 - "$(remaining_sec)" "$CMD_TIMEOUT" >> "$RAW_REPORT" <<'PYEOF' || append_line "Boot milestones unavailable"
import os
from pathlib import Path
import subprocess
import sys
import time

end = time.monotonic() + int(sys.argv[1])
limit = int(sys.argv[2])

def query(*argv):
    left = min(limit, end - time.monotonic())
    if left <= 0:
        return ""
    try:
        return subprocess.check_output(argv, timeout=left, stderr=subprocess.DEVNULL,
                                       encoding="utf-8", errors="replace")
    except (OSError, subprocess.SubprocessError):
        return ""

def properties(*argv):
    return dict(line.split("=", 1) for line in query(*argv).splitlines() if "=" in line)

def seconds(value, rate=1000000):
    try:
        ticks = int(value)
        if ticks > 0 and rate > 0:
            return f"{ticks / rate:.3f} s"
    except (TypeError, ValueError):
        pass
    return "unavailable"

def graphical_session():
    sessions = []
    current = os.getenv("XDG_SESSION_ID")
    if current:
        sessions.append(current)
    for line in query("loginctl", "list-sessions", "--no-legend", "--no-pager").splitlines():
        fields = line.split()
        if len(fields) >= 2 and fields[1] == str(os.getuid()) and fields[0] not in sessions:
            sessions.append(fields[0])
    fallback = None
    for sid in sessions:
        info = properties("loginctl", "show-session", sid, "-p", "User", "-p", "Type",
                          "-p", "Class", "-p", "Active", "-p", "TimestampMonotonic")
        if (info.get("User") != str(os.getuid()) or info.get("Type") not in ("x11", "wayland")
                or info.get("Class", "user") not in ("user", "user-early")):
            continue
        stamp = info.get("TimestampMonotonic")
        if sid == current or info.get("Active") == "yes":
            return stamp
        fallback = fallback or stamp
    return fallback

def first_explorer(proc):
    first = None
    for entry in proc.glob("[0-9]*"):
        if time.monotonic() >= end:
            break
        try:
            if entry.stat().st_uid != os.getuid():
                continue
            stat = (entry / "stat").read_bytes()
            comm, _, fields = stat.rpartition(b")")
            if comm.partition(b"(")[2].lower() != b"explorer.exe":
                continue
            # fields starts at field 3 (state), starttime is field 22.
            ticks = int(fields.split()[19])
            if first is None or ticks < first:
                first = ticks
        except (OSError, IndexError, ValueError):
            continue
    return seconds(first, os.sysconf("SC_CLK_TCK"))

lightdm = properties("systemctl", "show", "lightdm.service", "-p", "ActiveEnterTimestampMonotonic")
check = properties("systemctl", "show", "wex-startup-check.service", "-p",
                   "ExecMainExitTimestampMonotonic", "-p", "Result")
print("  Logon screen shown:", seconds(lightdm.get("ActiveEnterTimestampMonotonic")))
print("  Session begun:", seconds(graphical_session()))
print("  Shell started:", first_explorer(Path(os.getenv("WEX_PC_REPORT_PROC", "/proc"))))
ready = seconds(check.get("ExecMainExitTimestampMonotonic"))
if check.get("Result") not in (None, "success"):
    ready = f"startup check failed ({check['Result']}), exit at {ready}"
print("  Desktop ready:", ready)
print("  The startup check can finish at the greeter, before logon.")
PYEOF

printf '\n--- Disk bytes read so far (/proc/diskstats) ---\n' >> "$RAW_REPORT"
if [ -r /proc/diskstats ]; then
    awk '$3 ~ /^(sd[a-z]|nvme[0-9]+n[0-9]+|vd[a-z]|mmcblk[0-9]+)$/ {printf "  %s: %.1f MiB read (sectors=%s)\n", $3, ($6*512)/(1024*1024), $6}' /proc/diskstats >> "$RAW_REPORT" 2>/dev/null || true
else
    append_line "unavailable"
fi

printf '\n--- Last five starts (seconds since kernel start) ---\n' >> "$RAW_REPORT"
if [ -s "$TMP_DIR/root/journal-boots.txt" ]; then
    cat "$TMP_DIR/root/journal-boots.txt" >> "$RAW_REPORT"
elif command -v journalctl >/dev/null 2>&1 && [ "$(remaining_sec)" -gt 0 ]; then
    part_tools history "$(remaining_sec)" > "$TMP_DIR/raw/boots.txt"
    if [ -s "$TMP_DIR/raw/boots.txt" ]; then
        cat "$TMP_DIR/raw/boots.txt" >> "$RAW_REPORT"
    else
        append_line "unavailable (no boot history)"
    fi
else
    append_line "unavailable (no journal access or time limit reached)"
fi

if [ -s "$TMP_DIR/root/vintner.txt" ]; then
    show_file "vintner status --json" "$TMP_DIR/root/vintner.txt"
else
    run_cmd "vintner status --json" vintner status --json
fi
section_end

# ------------------------------------------------------------------ Part 4: What went wrong
section_start "4. What went wrong"
dedup_warnings() {
    local label="$1"
    local infile="$2"
    printf '\n--- %s ---\n' "$label" >> "$RAW_REPORT"
    if [ ! -s "$infile" ]; then
        append_line "none or unavailable"
        return
    fi
    python3 - "$infile" >> "$RAW_REPORT" 2>/dev/null <<'PYEOF' || true
import collections, re, sys
counts = collections.Counter()
strip_re = re.compile(r"^[A-Z][a-z]{2}\s+\d+\s+\d{2}:\d{2}:\d{2}\s+\S+\s+")
with open(sys.argv[1], "r", encoding="utf-8", errors="replace") as f:
    for raw in f:
        line = strip_re.sub("", raw.rstrip("\r\n")).strip()
        if not line or line.startswith("-- Boot ") or line.startswith("-- No entries"):
            continue
        counts[line] += 1
if not counts:
    print("none")
else:
    for line, cnt in counts.most_common(100):
        print(f"[x{cnt}] {line}")
PYEOF
}

scan_issues() {
    local label="$1"
    local infile="$2"
    printf '\n--- %s ---\n' "$label" >> "$RAW_REPORT"
    if [ ! -s "$infile" ]; then
        append_line "none or unavailable"
        return
    fi
    grep -iE 'out of memory|oom-kill|invoked oom|timed out|timeout|killed process|segfault|core dumped' "$infile" | head -n 50 >> "$RAW_REPORT" || append_line "none"
}

WARN_CUR="$TMP_DIR/raw/warn-cur.txt"
WARN_PREV="$TMP_DIR/raw/warn-prev.txt"
if [ -s "$TMP_DIR/root/journal-warn.txt" ]; then
    cp "$TMP_DIR/root/journal-warn.txt" "$WARN_CUR"
elif command -v journalctl >/dev/null 2>&1 && [ "$(remaining_sec)" -gt 0 ]; then
    bounded "$CMD_TIMEOUT" journalctl -q -b -p warning --no-pager 2>/dev/null | cap_lines > "$WARN_CUR" || true
fi
if [ -s "$TMP_DIR/root/journal-prev-warn.txt" ]; then
    cp "$TMP_DIR/root/journal-prev-warn.txt" "$WARN_PREV"
elif command -v journalctl >/dev/null 2>&1 && [ "$(remaining_sec)" -gt 0 ]; then
    bounded "$CMD_TIMEOUT" journalctl -q -b -1 -p warning --no-pager 2>/dev/null | cap_lines > "$WARN_PREV" || true
fi

dedup_warnings "Warnings and errors (this start, deduplicated)" "$WARN_CUR"
scan_issues "OOM / timed out / killed (this start)" "$WARN_CUR"
dedup_warnings "Warnings and errors (previous start, deduplicated)" "$WARN_PREV"
scan_issues "OOM / timed out / killed (previous start)" "$WARN_PREV"

run_cmd "Failed system units" systemctl --failed --no-legend --no-pager
run_cmd "Failed user units" systemctl --user --failed --no-legend --no-pager
if [ -s "$TMP_DIR/root/coredump.txt" ]; then
    show_file "Crashes (coredumpctl)" "$TMP_DIR/root/coredump.txt" 50
else
    run_cmd "Crashes (coredumpctl)" coredumpctl list --no-pager
fi
section_end

# ------------------------------------------------------------------ Part 5: WineExplorer
section_start "5. WineExplorer"
run_cmd "Package versions" dpkg-query -W -f='${Package}\t${db:Status-Status}\t${Version}\n' \
    wineexplorer wineexplorer-session wexcomp wineexplorer-archive-keyring vintner-core vintner-platform
show_file "Release (/usr/lib/wineexplorer/release)" /usr/lib/wineexplorer/release

printf '\n--- Session, theme, resolution, DPI ---\n' >> "$RAW_REPORT"
append_line "XDG_SESSION_TYPE: ${XDG_SESSION_TYPE:-unknown}"
append_line "XDG_CURRENT_DESKTOP: ${XDG_CURRENT_DESKTOP:-unknown}"
append_line "DISPLAY set: $([ -n "${DISPLAY:-}" ] && echo yes || echo no)"
append_line "WAYLAND_DISPLAY set: $([ -n "${WAYLAND_DISPLAY:-}" ] && echo yes || echo no)"
if [ -r "${HOME:-/nonexistent}/.wine/user.reg" ]; then
    grep -m 3 -iE 'LogPixels|CurrentTheme|InstallName' "${HOME}/.wine/user.reg" >> "$RAW_REPORT" 2>/dev/null || true
fi
run_cmd "xrandr --current" xrandr --current
run_cmd "xdpyinfo (resolution/DPI)" xdpyinfo

SESSION_LOG_FOUND=0
x11_log="${HOME:-/nonexistent}/.wine-session.log"
wayland_log="${HOME:-/nonexistent}/.local/state/wineexplorer-wayland/session.log"
session_logs=("$x11_log" "$wayland_log")
if [[ ${XDG_SESSION_TYPE:-} == wayland || ( -z ${XDG_SESSION_TYPE:-} && -n ${WAYLAND_DISPLAY:-} ) ]]; then
    session_logs=("$wayland_log" "$x11_log")
fi
for cand in "${session_logs[@]}" "${HOME:-/nonexistent}/.xsession-errors" \
            "${HOME:-/nonexistent}/.local/share/wineexplorer/session.log" \
            "${HOME:-/nonexistent}/wine-explorer-session.log"; do
    if [ -r "$cand" ]; then
        show_file "Session log (last 300 lines)" "$cand" 300
        SESSION_LOG_FOUND=1
        break
    fi
done
if [ "$SESSION_LOG_FOUND" -eq 0 ]; then
    append_line "Session log: none found"
fi

run_cmd "Session 0 state" systemctl status wex-session0.service --no-pager
printf '\n--- Memory of WineExplorer processes ---\n' >> "$RAW_REPORT"
if command -v ps >/dev/null 2>&1; then
    bounded "$CMD_TIMEOUT" ps -eo pid,comm,rss,vsz 2>/dev/null \
        | awk 'NR==1 || $2 ~ /(wine|wex|explorer|wineserver|lightdm|Xorg|Xwayland|logonui)/' \
        | head -n 60 >> "$RAW_REPORT" || true
else
    append_line "unavailable (ps missing)"
fi

if [ -s "$TMP_DIR/root/journal-startup-check.txt" ]; then
    show_file "wex-startup-check journal" "$TMP_DIR/root/journal-startup-check.txt" 80
else
    run_cmd "wex-startup-check journal" journalctl -q -u wex-startup-check.service --no-pager
fi
section_end

# ------------------------------------------------------------------ Part 6: Graphics
section_start "6. Graphics"
if command -v glxinfo >/dev/null 2>&1; then
    run_cmd "glxinfo -B" glxinfo -B
elif command -v eglinfo >/dev/null 2>&1; then
    run_cmd "eglinfo -B" eglinfo -B
elif command -v vulkaninfo >/dev/null 2>&1; then
    run_cmd "vulkaninfo --summary" vulkaninfo --summary
else
    append_line "glxinfo/eglinfo/vulkaninfo: unavailable"
    if [ -d /sys/class/drm ]; then
        ls -1 /sys/class/drm 2>/dev/null | head -n 40 >> "$RAW_REPORT" || true
    fi
fi

printf '\n--- X server log errors/warnings ---\n' >> "$RAW_REPORT"
XLOG_FOUND=0
for xlog in /var/log/Xorg.0.log "${HOME:-/nonexistent}/.local/share/xorg/Xorg.0.log"; do
    if [ -r "$xlog" ]; then
        grep -E '\(EE\)|\(WW\)' "$xlog" | head -n 80 >> "$RAW_REPORT" || append_line "none"
        XLOG_FOUND=1
        break
    fi
done
if [ "$XLOG_FOUND" -eq 0 ]; then
    append_line "X server log: not found"
fi

printf '\n--- Composition status ---\n' >> "$RAW_REPORT"
if pgrep -x wexcomp >/dev/null 2>&1 || pgrep -x wexcomp-fx >/dev/null 2>&1; then
    append_line "Composition: Wayland (wexcomp running)"
elif pgrep -x picom >/dev/null 2>&1 || pgrep -x compton >/dev/null 2>&1; then
    append_line "Composition: X11 compositor running"
else
    append_line "Composition: unknown or off"
fi

if [ "${WEX_PC_REPORT_SKIP_GFX_BENCH:-0}" != "1" ] && [ -n "${DISPLAY:-}" ] && command -v glxgears >/dev/null 2>&1 && [ "$(remaining_sec)" -gt 6 ]; then
    printf '\n--- 5 s graphics measurement (glxgears) ---\n' >> "$RAW_REPORT"
    bounded 5 glxgears -info 2>&1 | tail -n 20 | cap_lines 16384 >> "$RAW_REPORT" || true
else
    append_line "5 s graphics measurement: skipped (no DISPLAY or glxgears)"
fi
section_end

# ------------------------------------------------------------------ Part 7: Sleep and power
section_start "7. Sleep and power"
show_file "Sleep states (/sys/power/state)" /sys/power/state
show_file "Memory sleep mode (/sys/power/mem_sleep)" /sys/power/mem_sleep
if [ -s "$TMP_DIR/root/journal-sleep.txt" ]; then
    show_file "Last suspend/wake events" "$TMP_DIR/root/journal-sleep.txt" 50
else
    run_cmd "Last suspend/wake events" journalctl -q --no-pager -n 200 -g 'suspend|resume|PM: suspend|woke|Going to sleep'
fi
section_end

# ------------------------------------------------------------------ Missing parts summary
if [ "${#MISSING_PARTS[@]}" -gt 0 ]; then
    printf '\n================================================================\n' >> "$RAW_REPORT"
    printf 'MISSING OR FAILED PARTS\n' >> "$RAW_REPORT"
    printf '================================================================\n' >> "$RAW_REPORT"
    for item in "${MISSING_PARTS[@]}"; do
        printf '  - %s\n' "$item" >> "$RAW_REPORT"
    done
fi

# ------------------------------------------------------------------ Resolve output paths
resolve_docs_dir() {
    if [ -n "${WEX_PC_REPORT_DOCS_DIR:-}" ]; then
        printf '%s' "$WEX_PC_REPORT_DOCS_DIR"
        return
    fi
    local user_name="${USER:-$(id -un 2>/dev/null || echo "")}"
    user_name=${user_name##*\\}   # a domain account DOMAIN\user has C:\users\user, as in wine-explorer-session-common.sh
    local win_docs="${HOME:-/nonexistent}/.wine/drive_c/users/${user_name}/Documents"
    if [ -d "$win_docs" ] || [ -L "$win_docs" ]; then
        local resolved
        resolved="$(readlink -f "$win_docs" 2>/dev/null || true)"
        if [ -n "$resolved" ] && [ -d "$resolved" ]; then
            printf '%s' "$resolved"
            return
        fi
    fi
    if command -v xdg-user-dir >/dev/null 2>&1; then
        local xd
        xd="$(xdg-user-dir DOCUMENTS 2>/dev/null || true)"
        if [ -n "$xd" ] && [ -d "$xd" ]; then
            printf '%s' "$xd"
            return
        fi
    fi
    if [ -d "${HOME:-/nonexistent}/Documents" ]; then
        printf '%s' "${HOME}/Documents"
        return
    fi
    printf '%s' "${HOME:-/tmp}"
}

DOCS_DIR="$(resolve_docs_dir)"
REPORT_NAME="WineExplorer report ${FILE_TS}.txt"
OUT_FINAL="$TMP_DIR/clean-report.txt"

# ------------------------------------------------------------------ Clean, compare, verify (Python)
python3 - "$RAW_REPORT" "$TIMINGS_FILE" "$OUT_FINAL" "$TMP_DIR" "$LINE_MAX_CHARS" "$REPORT_MAX_BYTES" "$COMPARE_FILE" <<'PYEOF'
import os
import pwd
import re
import socket
import sys
import unicodedata

raw_path = sys.argv[1]
timings_path = sys.argv[2]
out_path = sys.argv[3]
tmp_dir = sys.argv[4]
max_chars = int(sys.argv[5])
max_bytes = int(sys.argv[6])
compare_path = sys.argv[7]


class PlaceholderMap:
    def __init__(self):
        self.maps = {}

    def get(self, kind: str, key: str) -> str:
        bucket = self.maps.setdefault(kind, {})
        norm = unicodedata.normalize("NFC", key).casefold()
        if norm not in bucket:
            bucket[norm] = f"<{kind}{len(bucket) + 1}>"
        return bucket[norm]


ph = PlaceholderMap()

def read_lines(path: str) -> list[str]:
    if not path or not os.path.isfile(path):
        return []
    try:
        with open(path, "r", encoding="utf-8", errors="replace") as f:
            return [line.strip() for line in f if line.strip()]
    except OSError:
        return []

# ---------------- Collect sensitive identifiers (never written to report)
usernames: set[str] = set()
for env_key in ("USER", "LOGNAME"):
    val = os.environ.get(env_key, "").strip()
    if val and val != "root":
        usernames.add(val)
try:
    pw = pwd.getpwuid(os.getuid())
    if pw.pw_name and pw.pw_name != "root":
        usernames.add(pw.pw_name)
    gecos = (pw.pw_gecos or "").split(",")[0].strip()
    if gecos and gecos.lower() != "root":
        usernames.add(gecos)
        for part in gecos.split():
            if len(part) >= 3 and part.lower() != "root":
                usernames.add(part)
except KeyError:
    pass

# Also include human accounts from /etc/passwd (or test override)
passwd_file = os.environ.get("WEX_PC_REPORT_PASSWD", "/etc/passwd")
try:
    with open(passwd_file, "r", encoding="utf-8", errors="replace") as f:
        for line in f:
            parts = line.strip().split(":")
            if len(parts) >= 5 and parts[2].isdigit():
                uid = int(parts[2])
                if 1000 <= uid < 65534:
                    if parts[0]:
                        usernames.add(parts[0])
                    g = parts[4].split(",")[0].strip()
                    if g:
                        usernames.add(g)
except OSError:
    pass

# A domain account is DOMAIN\user for Linux, but its folders and Windows' texts have the plain name.
usernames |= {name.rsplit("\\", 1)[1] for name in usernames if "\\" in name and name.rsplit("\\", 1)[1]}

hostnames: set[str] = set()
for candidate in (
    os.environ.get("HOSTNAME", ""),
    os.environ.get("WEX_PC_REPORT_HOSTNAME", ""),
    socket.gethostname(),
    os.uname().nodename,
):
    c = candidate.strip()
    if c:
        hostnames.add(c)
        short = c.split(".", 1)[0]
        if short:
            hostnames.add(short)
if os.path.isfile("/etc/hostname"):
    for line in read_lines("/etc/hostname"):
        hostnames.add(line)
        hostnames.add(line.split(".", 1)[0])
hostnames = {h for h in hostnames if h.lower() not in ("localhost", "")}

machine_ids: set[str] = set()
for mpath in (os.environ.get("WEX_PC_REPORT_MACHINE_ID", ""), "/etc/machine-id", "/var/lib/dbus/machine-id"):
    for line in read_lines(mpath):
        if len(line) >= 8:
            machine_ids.add(line)

serials: set[str] = set()
ssids: set[str] = set()
for folder in (tmp_dir, os.path.join(tmp_dir, "root")):
    for s in read_lines(os.path.join(folder, "secrets-serials.txt")):
        if len(s) >= 4 and s.lower() not in ("none", "default string", "to be filled by o.e.m.", "not specified", "unknown", "0"):
            serials.add(s.replace(r"\x2d", "-"))
    for s in read_lines(os.path.join(folder, "secrets-ssids.txt")):
        if s != "--":
            ssids.add(s.replace(r"\x2d", "-"))

user_files: set[str] = set()
home = os.environ.get("HOME", "")
skip_names = {"Documents", "Desktop", "Downloads", "Pictures", "Music", "Videos", "Templates", "Public"}
if home and os.path.isdir(home):
    for sub in ("", "Documents", "Desktop", "Downloads", "Pictures", "Music", "Videos"):
        base = os.path.join(home, sub) if sub else home
        if not os.path.isdir(base):
            continue
        try:
            for entry in os.scandir(base):
                name = entry.name
                if name.startswith(".") or name in skip_names:
                    continue
                if len(name) >= 4:
                    user_files.add(name)
        except OSError:
            pass

# Expand NFC and NFD variants so composed and decomposed umlauts both match.
def with_unicode_forms(values: set[str]) -> list[str]:
    out = set()
    for v in values:
        out.add(v)
        out.add(unicodedata.normalize("NFC", v))
        out.add(unicodedata.normalize("NFD", v))
    return sorted((x for x in out if x), key=len, reverse=True)

# ---------------- Helper regexes
MAC_COLON_RE = re.compile(r"\b(?:[0-9A-Fa-f]{2}:){5}[0-9A-Fa-f]{2}\b")
MAC_DASH_RE = re.compile(r"\b(?:[0-9A-Fa-f]{2}-){5}[0-9A-Fa-f]{2}\b")
MAC_DOT_RE = re.compile(r"\b[0-9A-Fa-f]{4}\.[0-9A-Fa-f]{4}\.[0-9A-Fa-f]{4}\b")
MAC_COMPACT_RE = re.compile(r"(?i)\b((?:mac|hwaddr|ether|bssid|lladdr)[:=\s]+)([0-9a-f]{12})\b")

MAC_DEVICE_RE = re.compile(r"(?i)\b(enx|wlx|dev_)([0-9a-f]{12}|(?:[0-9a-f]{2}_){5}[0-9a-f]{2})\b")
FAT_RE = re.compile(r"""(?i)(\bby-uuid[/\-]|\bUUID=["']?)([a-f0-9]{4}-[a-f0-9]{4})\b""")
BY_ID_RE = re.compile(r"""(?i)(\bby-id/|\bdev-disk-by-id-)([^/\s"'<>]+?)(?=\.device\b|[/\s"'<>]|$)""")
UNIQ_RE = re.compile(r"(?im)(\bUniq[ \t]*=[ \t]*)([^\r\n]+)")
PLACEHOLDER_RE = re.compile(r"<(?:user|computer|file|mac|ip|ssid|uuid|serial|machine-id|email|password|key)\d+>")

def name_pattern(name):
    pattern = re.escape(name)
    if name.isalnum():
        pattern = r"(?<!\w)" + pattern + r"(?!\w)"
    return re.compile(pattern, re.IGNORECASE)

UUID_RE = re.compile(r"\b[0-9a-fA-F]{8}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{12}\b")
EMAIL_RE = re.compile(
    r"(?i)\b[A-Z0-9._%+-]+@[A-Z0-9.-]+\."
    r"(?!(?:service|socket|device|mount|swap|target|timer|slice|scope|path)\b)[A-Z]{2,}\b(?!\.[A-Z0-9])"
)
PRODUCT_KEY_RE = re.compile(r"\b[A-Z0-9]{5}(?:-[A-Z0-9]{5}){4}\b")

SECRET_KV_RE = re.compile(
    r"(?i)\b((?:password|passwd|psk|passphrase|secret|token|api[_-]?key|auth[_-]?key|wifi[_-]?key|product[_-]?key|wpa[_-]?psk|wep[_-]?key)\s*[:=]\s*)(\"[^\"]*\"|'[^']*'|[^\s,;]+)"
)
SSID_KV_RE = re.compile(
    r"""(?i)\b((?:essid|ssid)[ \t]*[:=][ \t]*)("[^"\r\n]*"|'[^'\r\n]*'|(?:\d{1,3};)+|[^\s,;]+)"""
)
SSID_LOG_RE = re.compile(
    r"""(?i)((?:\bssid|\bconnection|\bconnected to wireless network|['"]ssid['"][ \t]+value)[ \t]+)"""
    r"""("(?:\\.|[^"\\\r\n])*"|'(?:\\.|[^'\\\r\n])*')"""
)
SERIAL_KV_RE = re.compile(
    r"""(?i)\b((?:serial(?:[ \t_]*number|_?no)?|s/n)[ \t]*[:=][ \t]*)("[^"\r\n]*"|'[^'\r\n]*'|[^\s,;]+)"""
)

VERSION_PREFIX_RE = re.compile(
    r"(?i)(?:\bLinux(?:[ \t]+\S+)?|\bversion[ :=]*|\bpackage[ \t]+[\w.+:-]+"
    r"|\b[\w.+:-]+[ \t]+installed|\b(?:wineexplorer(?:-session|-archive-keyring)?|wexcomp|vintner-(?:core|platform)|lib[\w.+:-]+))"
    r"[ \t:=]+v?$"
)
IPV4_RE = re.compile(r"\b(\d{1,3})\.(\d{1,3})\.(\d{1,3})\.(\d{1,3})(?:/\d{1,2})?\b")
IPV6_RE = re.compile(
    r"(?<![0-9A-Za-z:])("
    r"(?:[0-9A-Fa-f]{1,4}:){7}[0-9A-Fa-f]{1,4}"
    r"|(?:[0-9A-Fa-f]{1,4}:){1,7}:"
    r"|:(?::[0-9A-Fa-f]{1,4}){1,7}"
    r"|(?:[0-9A-Fa-f]{1,4}:){1,6}:[0-9A-Fa-f]{1,4}"
    r"|(?:[0-9A-Fa-f]{1,4}:){1,5}(?::[0-9A-Fa-f]{1,4}){1,2}"
    r"|(?:[0-9A-Fa-f]{1,4}:){1,4}(?::[0-9A-Fa-f]{1,4}){1,3}"
    r"|(?:[0-9A-Fa-f]{1,4}:){1,3}(?::[0-9A-Fa-f]{1,4}){1,4}"
    r"|(?:[0-9A-Fa-f]{1,4}:){1,2}(?::[0-9A-Fa-f]{1,4}){1,5}"
    r"|[0-9A-Fa-f]{1,4}:(?::[0-9A-Fa-f]{1,4}){1,6}"
    r"|::"
    r")(?:%[A-Za-z0-9._-]+)?(?![0-9A-Za-z:])"
)

HOME_PATH_RE = re.compile(r"(/(?:home|Users)/)([^/\s:'\",;)]+)(/[^\s:'\",;)]*)?")
WIN_PATH_RE = re.compile(r"(?i)([A-Z]:\\Users\\)([^\\\s:'\",;)]+)(\\[^\s:'\",;)]*)?")

def norm_mac(s: str) -> str:
    return re.sub(r"[:._\-]", "", s).upper()

def replace_ipv4(m: re.Match) -> str:
    prefix = m.string[max(0, m.start() - 160):m.start()]
    if "/" not in m[0] and VERSION_PREFIX_RE.search(prefix):
        return m[0]
    octets = [int(m.group(i)) for i in range(1, 5)]
    if all(0 <= o <= 255 for o in octets):
        return ph.get("ip", m.group(0).split("/", 1)[0])
    return m.group(0)

def replace_ipv6(m: re.Match) -> str:
    val = m.group(1)
    # Ignore bare '::' unless surrounded as a standalone IP token or with zone/digits
    if val == "::":
        return m.group(0)
    # Avoid matching plain time strings like 12:34:56
    if "::" not in val and val.count(":") < 3:
        return m.group(0)
    return ph.get("ip", val.lower())

def clean_path_tail(tail: str, sep: str) -> str:
    if not tail:
        return ""
    keep_dirs = {".wine", "drive_c", "users", "Documents", "Desktop", "Downloads", "Pictures",
                 "Music", "Videos", ".local", "share", "wineexplorer", ".config", "xorg"}
    parts = tail.split(sep)
    out = []
    for i, part in enumerate(parts):
        if not part or part in keep_dirs or part.startswith("<user"):
            out.append(part)
        elif i == len(parts) - 1 or part not in keep_dirs:
            out.append(ph.get("file", part))
    return sep.join(out)

def redact(text: str) -> str:
    # Work in NFC so umlauts match consistently across forms.
    text = unicodedata.normalize("NFC", text.replace(r"\x2d", "-"))

    # 1. Key=value secrets, product keys, explicit SSID/serial fields
    text = SECRET_KV_RE.sub(lambda m: m.group(1) + ph.get("password", m.group(2)), text)
    text = PRODUCT_KEY_RE.sub(lambda m: ph.get("key", m.group(0)), text)
    text = UNIQ_RE.sub(lambda m: m[1] + ph.get("serial", m[2]), text)
    text = SSID_LOG_RE.sub(lambda m: m[1] + ph.get("ssid", m[2][1:-1]), text)
    text = SSID_KV_RE.sub(lambda m: m.group(1) + ph.get("ssid", m.group(2).strip("\"'")), text)
    text = SERIAL_KV_RE.sub(lambda m: m.group(1) + ph.get("serial", m.group(2).strip("\"'")), text)

    # 2. Device paths and short filesystem identifiers.
    text = BY_ID_RE.sub(lambda m: m[1] + ph.get("serial", m[2]), text)
    text = FAT_RE.sub(lambda m: m[1] + ph.get("uuid", m[2]), text)

    # 3. Known serials & machine-id
    for s in with_unicode_forms(serials):
        pat = re.compile(re.escape(s), re.IGNORECASE)
        text = pat.sub(ph.get("serial", s), text)
    for mid in with_unicode_forms(machine_ids):
        pat = re.compile(re.escape(mid), re.IGNORECASE)
        text = pat.sub(ph.get("machine-id", mid), text)

    # 4. Emails, UUIDs
    text = EMAIL_RE.sub(lambda m: ph.get("email", m.group(0)), text)
    text = UUID_RE.sub(lambda m: ph.get("uuid", m.group(0)), text)

    # 5. MAC addresses in all three spellings (plus labeled compact 12-hex)
    text = MAC_COLON_RE.sub(lambda m: ph.get("mac", norm_mac(m.group(0))), text)
    text = MAC_DASH_RE.sub(lambda m: ph.get("mac", norm_mac(m.group(0))), text)
    text = MAC_DOT_RE.sub(lambda m: ph.get("mac", norm_mac(m.group(0))), text)
    text = MAC_DEVICE_RE.sub(lambda m: m[1] + ph.get("mac", norm_mac(m[2])), text)
    text = MAC_COMPACT_RE.sub(lambda m: m.group(1) + ph.get("mac", norm_mac(m.group(2))), text)

    # 6. IPv6 and IPv4
    text = IPV6_RE.sub(replace_ipv6, text)
    text = IPV4_RE.sub(replace_ipv4, text)

    # 7. Home paths (replaces user name and user file names inside path)
    text = HOME_PATH_RE.sub(lambda m: m.group(1) + ph.get("user", m.group(2)) + clean_path_tail(m.group(3) or "", "/"), text)
    text = WIN_PATH_RE.sub(lambda m: m.group(1) + ph.get("user", m.group(2)) + clean_path_tail(m.group(3) or "", "\\"), text)

    # 8. Known user file names
    for fn in with_unicode_forms(user_files):
        pat = re.compile(r"(?<!\w)" + re.escape(fn) + r"(?!\w)", re.IGNORECASE | re.UNICODE)
        text = pat.sub(ph.get("file", fn), text)

    # 9. Match ordinary names only as words. Don't reprocess placeholders
    # (even when a machine or network is literally called "user1").
    for kind, names in (("computer", hostnames), ("user", usernames), ("ssid", ssids)):
        for name in with_unicode_forms(names):
            pattern = name_pattern(name)
            tag = ph.get(kind, name)
            text = re.sub(PLACEHOLDER_RE.pattern + "|" + pattern.pattern,
                          lambda m: m[0] if PLACEHOLDER_RE.fullmatch(m[0]) else tag,
                          text, flags=re.IGNORECASE)

    return text

# ---------------- Timing table & --compare
def load_timings(path: str) -> list[tuple[str, int]]:
    rows = []
    for line in read_lines(path):
        if "\t" not in line:
            continue
        name, val = line.split("\t", 1)
        if val.isdigit():
            rows.append((name, int(val)))
    return rows

def load_earlier_timings(path: str) -> dict[str, int]:
    found = {}
    cur = None
    sec_re = re.compile(r"^SECTION:\s*(.+)$")
    time_re = re.compile(r"^\[Time:\s*([0-9]+)\.([0-9]{3})\s*s\]$")
    table_re = re.compile(r"^\|\s*([^|]+?)\s*\|\s*([0-9]+)\.([0-9]{3})\s*s")
    try:
        with open(path, "r", encoding="utf-8", errors="replace") as f:
            for raw in f:
                line = raw.strip()
                m = sec_re.match(line)
                if m:
                    cur = m.group(1).strip()
                    continue
                m = time_re.match(line)
                if m and cur:
                    found[cur] = int(m.group(1)) * 1000 + int(m.group(2))
                    cur = None
                    continue
                m = table_re.match(line)
                if m and m.group(1).strip() not in ("Section", "---"):
                    found[m.group(1).strip()] = int(m.group(2)) * 1000 + int(m.group(3))
    except OSError:
        pass
    return found

timings = load_timings(timings_path)
summary_lines = [
    "",
    "================================================================",
    "TIMINGS SUMMARY",
    "================================================================",
]
if compare_path:
    earlier = load_earlier_timings(compare_path)
    summary_lines.append(f"{'Section':<28} {'Current':>10} {'Earlier':>10} {'Delta':>11}")
    summary_lines.append("-" * 62)
    for name, cur_ms in timings:
        if name in earlier:
            old_ms = earlier[name]
            delta = cur_ms - old_ms
            sign = "+" if delta >= 0 else "-"
            summary_lines.append(
                f"{name:<28} {cur_ms/1000:>8.3f} s {old_ms/1000:>8.3f} s {sign}{abs(delta)/1000:>8.3f} s"
            )
        else:
            summary_lines.append(f"{name:<28} {cur_ms/1000:>8.3f} s {'n/a':>10} {'n/a':>11}")
    # Also emit machine-readable table lines for chaining --compare
    summary_lines.append("")
    for name, cur_ms in timings:
        summary_lines.append(f"| {name} | {cur_ms/1000:.3f} s |")
else:
    for name, cur_ms in timings:
        summary_lines.append(f"| {name} | {cur_ms/1000:.3f} s |")

# ---------------- Run Pass 1
with open(raw_path, "r", encoding="utf-8", errors="replace") as f:
    raw_text = f.read()

combined = raw_text + "\n".join(summary_lines) + "\n"
cleaned = redact(combined)

# ---------------- Enforce line width (< 200 chars) and total size (<= 2 MB)
wrapped_lines: list[str] = []
cut_lines = 0
for line in cleaned.splitlines():
    if len(line) <= max_chars:
        wrapped_lines.append(line)
    else:
        cut_lines += 1
        marker = " [cut]"
        limit = max(1, max_chars - len(marker))
        wrapped_lines.append(line[:limit] + marker)

final_chunks: list[bytes] = []
total_bytes = 0
report_cut = False
trailer = f"\n[cut: report exceeded {max_bytes} bytes]\n".encode("utf-8")
reserve = len(trailer) + 128

for line in wrapped_lines:
    encoded = (line + "\n").encode("utf-8")
    if total_bytes + len(encoded) > max_bytes - reserve:
        report_cut = True
        break
    final_chunks.append(encoded)
    total_bytes += len(encoded)

if report_cut:
    final_chunks.append(trailer)
final_text = b"".join(final_chunks).decode("utf-8")

# ---------------- Pass 2: strict verification gate (refuse to write on ANY leak)
leaks: list[str] = []
# Recheck escaped systemd names too, including identifiers spanning "\x2d".
visible = PLACEHOLDER_RE.sub(" ", final_text.replace(r"\x2d", "-"))
check_nfc = unicodedata.normalize("NFC", visible)
check_nfd = unicodedata.normalize("NFD", visible)

for label, names in (("user name", usernames), ("computer name", hostnames), ("Wi-Fi SSID", ssids)):
    for name in with_unicode_forms(names):
        pat = name_pattern(name)
        if pat.search(check_nfc) or pat.search(check_nfd):
            leaks.append(label)
            break

if any(p.search(check_nfc) for p in (MAC_COLON_RE, MAC_DASH_RE, MAC_DOT_RE, MAC_DEVICE_RE, MAC_COMPACT_RE)):
    leaks.append("MAC address")
if UUID_RE.search(check_nfc) or FAT_RE.search(check_nfc):
    leaks.append("disk UUID")
if BY_ID_RE.search(check_nfc):
    leaks.append("disk by-id name")

for mid in with_unicode_forms(machine_ids):
    if re.search(re.escape(mid), check_nfc, re.IGNORECASE):
        leaks.append("machine-id")
        break

for s in with_unicode_forms(serials):
    if re.search(re.escape(s), check_nfc, re.IGNORECASE):
        leaks.append("serial number")
        break

if EMAIL_RE.search(check_nfc):
    leaks.append("email address")

if PRODUCT_KEY_RE.search(check_nfc):
    leaks.append("product key")

if leaks:
    print("REFUSED: personal data check found remaining: " + ", ".join(leaks), file=sys.stderr)
    sys.exit(3)

with open(out_path, "w", encoding="utf-8", newline="\n") as f:
    f.write(final_text)

if compare_path:
    print("\n--- Comparison with earlier report ---")
    for line in summary_lines:
        if line.startswith(("Section", "---")) or " s " in line:
            print(line)
sys.exit(0)
PYEOF
clean_rc=$?
if [ "$clean_rc" -ne 0 ]; then
    echo "wex-pc-report: report was NOT written because the privacy check failed (exit $clean_rc)." >&2
    exit "$clean_rc"
fi

# ------------------------------------------------------------------ Write outputs (atomic)
WRITTEN_PATHS=()
WRITE_ERR=0

write_atomic() {
    local dest_dir="$1"
    local dest_file="$dest_dir/$REPORT_NAME"
    local tmp_file="$dest_dir/.wex-pc-report.$$.tmp"
    if [ ! -d "$dest_dir" ]; then
        mkdir -p "$dest_dir" 2>/dev/null || return 1
    fi
    # (on the stick before it is called saved: people pull it out at once. A computer on which sync is missing or fails gets its report too)
    if cp "$OUT_FINAL" "$tmp_file" 2>/dev/null && { sync -- "$tmp_file" 2>/dev/null || true; } &&
       mv -f "$tmp_file" "$dest_file" 2>/dev/null; then
        sync -- "$dest_dir" 2>/dev/null || true
        WRITTEN_PATHS+=("$dest_file")
        return 0
    fi
    rm -f "$tmp_file" 2>/dev/null || true
    return 1
}

if ! write_atomic "$DOCS_DIR"; then
    echo "WARNING: could not write report to Documents folder: $DOCS_DIR" >&2
    WRITE_ERR=1
fi

# Scan USB / removable mounts for a wex-report/ directory
USB_ROOTS=()
if [ -n "${WEX_PC_REPORT_USB_ROOTS:-}" ]; then
    IFS=':' read -r -a USB_ROOTS <<< "$WEX_PC_REPORT_USB_ROOTS"
else
    while read -r _ mp _; do
        case "$mp" in
            /media/*|/run/media/*|/mnt/*)
                USB_ROOTS+=("$mp")
                ;;
        esac
    done < /proc/mounts 2>/dev/null || true
fi

for root in "${USB_ROOTS[@]}"; do
    [ -n "$root" ] || continue
    if [ -d "$root/wex-report" ] && [ ! -L "$root/wex-report" ]; then
        if ! write_atomic "$root/wex-report"; then
            echo "WARNING: could not copy report to USB folder: $root/wex-report" >&2
        fi
    fi
done

if [ "${#WRITTEN_PATHS[@]}" -eq 0 ]; then
    echo "ERROR: could not save the report to Documents or any USB stick." >&2
    exit 1
fi

echo ""
echo "========================================================================"
echo "  REPORT SAVED TO:"
for p in "${WRITTEN_PATHS[@]}"; do
    echo ""
    echo "    $p"
done
echo ""
echo "  Please read the file before you send it to anybody."
echo "========================================================================"
echo ""

if [ "$NO_WAIT" -eq 0 ] && [ -t 0 ] && [ -t 1 ]; then
    printf 'Press Enter to close this window... '
    read -r _ || true
fi

exit "$WRITE_ERR"
