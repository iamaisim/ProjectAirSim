#!/usr/bin/env bash
# Copyright (C) 2026 IAMAI CONSULTING CORP
# MIT License. All rights reserved.
#
# Stop PX4 SITL and everything it started, including a PX4 that is still waiting for its simulator.
#
#   tools/px4/stop_px4.sh [--timeout SECONDS] [--any] PID [PID ...]
#
# While PX4 waits for its simulator, SIGINT and SIGTERM sent to the px4 PID alone are ignored: its main thread is
# still inside system() running the rcS startup script (platforms/posix/src/px4/common/main.cpp:363 and :594 at
# v1.17.0; system() ignores SIGINT in the caller, and the SIGTERM handler only sets a flag read after the script),
# the script waits on a px4-simulator_mavlink client, and that waits on a TCP connect loop that never checks for an
# exit request (SimulatorMavlink.cpp:1156-1179). Signalling the whole process group, as Ctrl+C in a terminal does,
# ends the script and PX4 exits. After a simulator has connected, SIGINT to the PID is enough. So this script:
#   1. collects each PID, its descendants and, when a PID leads a process group, the rest of that group (never this
#      script or its ancestors);
#   2. sends SIGINT to all of them and waits up to --timeout seconds (default 5) for them to exit;
#   3. sends SIGKILL to whatever is left (collected again, to catch new children) and waits up to 5 more seconds;
#   4. checks that none of them is left.
# Exit status: 0 when every collected process is gone, 1 when one survived, 2 on bad arguments.

set -euo pipefail

usage() { awk 'NR > 3 && /^#/ { sub(/^# ?/, ""); print; next } NR > 3 { exit }' "${BASH_SOURCE[0]}"; }
bad_args() {
    echo "stop_px4: $*" >&2
    echo "usage: stop_px4.sh [--timeout SECONDS] [--any] PID [PID ...]" >&2
    exit 2
}

timeout=5
allow_any=0
while [ $# -gt 0 ]; do
    case "$1" in
        --timeout) [ $# -ge 2 ] || bad_args "--timeout needs a value"; timeout="$2"; shift 2 ;;
        --any) allow_any=1; shift ;;
        -h|--help) usage; exit 0 ;;
        --) shift; break ;;
        -*) bad_args "unknown option $1" ;;
        *) break ;;
    esac
done
[ $# -gt 0 ] || bad_args "no PID given"
[[ "$timeout" =~ ^[0-9]+$ ]] || bad_args "--timeout must be a whole number of seconds"
for pid in "$@"; do
    [[ "$pid" =~ ^[1-9][0-9]*$ ]] || bad_args "not a PID: $pid"
    [ "$pid" -ne 1 ] || bad_args "refusing PID 1"
done

command -v ps >/dev/null 2>&1 || bad_args "missing ps"
ps_table="$(ps -e -o pid=,ppid=,pgid= 2>/dev/null)" || bad_args "ps failed"
[ -n "$ps_table" ] || bad_args "ps returned an empty process table"

# Refuse this script and its ancestors, and (unless --any) any live root PID whose command name does not start with px4.
ancestors="$(printf '%s\n' "$ps_table" | awk -v self="$$" '
    { parent[$1] = $2 }
    END {
        for (p = self; p != "" && p > 1 && hops < 128; hops++) { print p; p = parent[p] }
    }')"
for pid in "$@"; do
    if printf '%s\n' "$ancestors" | grep -qx "$pid"; then
        bad_args "refusing own or ancestor PID: $pid"
    fi
    if [ "$allow_any" -eq 0 ]; then
        comm_line="$({ ps -o pid=,comm= -p "$pid" 2>/dev/null || true; } | awk '$1 == "'"$pid"'" { print $2 }')"
        if [ -n "$comm_line" ] && [[ "$comm_line" != px4* ]]; then
            bad_args "PID $pid ($comm_line) is not px4 (pass --any to stop non-px4 processes)"
        fi
    fi
done

# Print the processes to stop: the given PIDs, their descendants, and the members of any process group that a given
# PID leads (including orphans of an already-reaped group leader whose PGID still has live members); never this script,
# its ancestors or its own children.
collect() {
    local tbl
    tbl="$(ps -e -o pid=,ppid=,pgid= 2>/dev/null)" || return 1
    [ -n "$tbl" ] || return 1
    printf '%s\n' "$tbl" | awk -v roots="$*" -v self="$$" '
        { pid[NR] = $1; ppid[NR] = $2; pgid[NR] = $3; parent[$1] = $2 }
        function under_self(p,    hops) {
            for (hops = 0; hops < 128 && p != "" && p > 1; hops++) { if (p == self) return 1; p = parent[p] }
            return 0
        }
        END {
            n = split(roots, r, " ")
            for (i = 1; i <= n; i++) {
                keep[r[i]] = 1
                if (!(r[i] in parent)) lead[r[i]] = 1
            }
            for (i = 1; i <= NR; i++) if ((pid[i] in keep) && pid[i] == pgid[i]) lead[pid[i]] = 1
            for (i = 1; i <= NR; i++) if (pgid[i] in lead) keep[pid[i]] = 1
            do {
                changed = 0
                for (i = 1; i <= NR; i++) if (!(pid[i] in keep) && (ppid[i] in keep)) { keep[pid[i]] = 1; changed = 1 }
            } while (changed)
            for (p = self; p != "" && p > 1; p = parent[p]) { delete keep[p]; if (++hops > 128) break }
            for (k in keep) if ((k in parent) && !under_self(k)) print k
        }'
}

# Print those of the given PIDs that still exist and are not zombies.
alive() {
    [ $# -gt 0 ] || return 0
    { ps -o pid=,stat= -p "$(IFS=,; echo "$*")" 2>/dev/null || true; } | awk '$2 !~ /^Z/ { print $1 }'
}

describe() {
    [ $# -gt 0 ] || return 0
    { ps -o pid=,comm= -p "$(IFS=,; echo "$*")" 2>/dev/null || true; } | awk '{ printf "%s%s %s", sep, $1, $2; sep = ", " }'
}

# wait_gone SECONDS PID...: poll until none of the PIDs is alive (status 0) or the time is up (status 1).
wait_gone() {
    local deadline=$((SECONDS + $1))
    shift
    while :; do
        [ -z "$(alive "$@")" ] && return 0
        [ "$SECONDS" -ge "$deadline" ] && return 1
        sleep 0.2
    done
}

mapfile -t targets < <(collect "$@")
if [ "$allow_any" -eq 0 ] && [ "${#targets[@]}" -gt 0 ]; then
    # If every given root PID was already dead, require at least one group member to be a px4* process.
    any_root_alive=0
    for pid in "$@"; do
        if [ -n "$(alive "$pid")" ]; then any_root_alive=1; break; fi
    done
    if [ "$any_root_alive" -eq 0 ]; then
        has_px4="$({ ps -o pid=,comm= -p "$(IFS=,; echo "${targets[*]}")" 2>/dev/null || true; } | awk '$2 ~ /^px4/ { print 1; exit }')"
        if [ -z "$has_px4" ]; then
            targets=()
        fi
    fi
fi
mapfile -t live < <(alive "${targets[@]}")
if [ "${#live[@]}" -eq 0 ]; then
    echo "stop_px4: nothing to stop (no live process for PID $*)"
    exit 0
fi

echo "stop_px4: SIGINT to ${#live[@]} process(es): $(describe "${live[@]}")"
kill -INT "${live[@]}" 2>/dev/null || true
if wait_gone "$timeout" "${live[@]}"; then
    echo "stop_px4: all exited after SIGINT"
    exit 0
fi

mapfile -t still_live < <(alive "${live[@]}")
mapfile -t targets < <(collect "$@" "${still_live[@]}")
mapfile -t live < <(alive "${targets[@]}" "${live[@]}")
echo "stop_px4: still running ${timeout}s after SIGINT; SIGKILL to ${#live[@]} process(es): $(describe "${live[@]}")"
kill -KILL "${live[@]}" 2>/dev/null || true
if wait_gone 5 "${live[@]}"; then
    echo "stop_px4: all gone after SIGKILL"
    exit 0
fi
mapfile -t survivors < <(alive "${live[@]}")
echo "stop_px4: FAILED: still running after SIGKILL: $(describe "${survivors[@]}")" >&2
exit 1
