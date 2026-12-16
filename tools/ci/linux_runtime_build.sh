#!/usr/bin/env bash
# Copyright (C) 2026 IAMAI CONSULTING CORP
# MIT License. All rights reserved.
#
# Configure and build the Project AirSim Runtime (and optionally core_sim_gtests) on Linux with the user-space
# toolchain from setup_linux_user_tools.sh, the way a shared machine needs it: under nice, at most N compilers
# at any moment, and one log plus one time and memory measurement per stage.
#
#   tools/ci/linux_runtime_build.sh [--work DIR] [--src DIR] [--config Release|Debug] [--jobs N] [--tests]
#                                   [--configure-only]
#
#   --work           Directory given to setup_linux_user_tools.sh (default ~/pas-toolchain). Reads its env file;
#                    logs and measurements go to $PAS_WORK/logs.
#   --src            Source tree to build (default: the repository this script is in). The build tree is
#                    $SRC/build/linux64/system/<config>, the same place ./build.sh uses without UE_ROOT.
#   --config         Release (default) or Debug.
#   --jobs           Compiler processes at once (default 2). The script drops to 1 while MemAvailable is under
#                    2 GiB to avoid OOM in constrained VMs/containers.
#   --tests          Also build core_sim_gtests.
#   --configure-only Stop after the CMake configure step.
#
# Stages: configure; the external dependencies (NNG, OpenSSL, JSBSim, zlib) with a serial parent and nested
# builds limited to N jobs; projectairsim-runtime; optionally core_sim_gtests; then libc++ is copied beside the
# executable (its rpath is $ORIGIN) so that the directory runs without the toolchain env.

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/../.." && pwd)"

PAS_WORK="${PAS_WORK:-$HOME/pas-toolchain}"
SRC="$REPO_ROOT"
CONFIG="Release"
JOBS=2
TESTS=0
CONFIGURE_ONLY=0

die() { echo "ERROR: $*" >&2; exit 1; }
log() { echo "[build $(date +%H:%M:%S)] $*"; }

while [ $# -gt 0 ]; do
    case "$1" in
        --work) PAS_WORK="${2:?--work needs a value}"; shift 2 ;;
        --src) SRC="${2:?--src needs a value}"; shift 2 ;;
        --config) CONFIG="${2:?--config needs a value}"; shift 2 ;;
        --jobs) JOBS="${2:?--jobs needs a value}"; shift 2 ;;
        --tests) TESTS=1; shift ;;
        --configure-only) CONFIGURE_ONLY=1; shift ;;
        -h|--help) sed -n '2,24p' "${BASH_SOURCE[0]}"; exit 0 ;;
        *) die "unknown argument: $1" ;;
    esac
done
case "$CONFIG" in Release|Debug) ;; *) die "--config must be Release or Debug" ;; esac
case "$JOBS" in ''|*[!0-9]*|0) die "--jobs must be a positive integer" ;; esac

PAS_WORK="$(realpath -m "$PAS_WORK")"
SRC="$(realpath -m "$SRC")"
case "$SRC" in /mnt/*) die "build from the Linux filesystem, not $SRC (slow, and case and permission problems)" ;; esac
[ -f "$SRC/CMakeLists.txt" ] || die "no CMakeLists.txt in $SRC"

case "$(uname -m)" in
    aarch64|arm64) PLATFORM="linux-aarch64" ;;
    x86_64) PLATFORM="linux-64" ;;
    *) die "unsupported machine $(uname -m)" ;;
esac
ENV_FILE="$PAS_WORK/env-$PLATFORM.sh"
[ -f "$ENV_FILE" ] || die "no $ENV_FILE; run setup_linux_user_tools.sh --work $PAS_WORK first"
# shellcheck disable=SC1090
. "$ENV_FILE"
unset UE_ROOT   # the build tree below is the "system toolchain" one

BUILD_DIR="$SRC/build/linux64/system/$CONFIG"
LOG_DIR="$PAS_WORK/logs"
MEASURE="$SCRIPT_DIR/measure_peak_rss.py"
mkdir -p "$LOG_DIR"
cd "$SRC"

mem_available_mib() { awk '/^MemAvailable:/ { printf "%d", $2 / 1024 }' /proc/meminfo; }

# Effective job count: the requested one, or 1 while the VM is short of memory.
pick_jobs() {
    local available
    available="$(mem_available_mib)"
    if [ "$available" -lt 2048 ] && [ "$JOBS" -gt 1 ]; then
        log "MemAvailable is $available MiB (under 2048): using 1 job for this stage" >&2
        echo 1
    else
        echo "$JOBS"
    fi
}

# stage NAME JOBS_FOR_NESTED_BUILDS COMMAND...   (nested builds: ExternalProject steps that ignore the parent -j)
stage() {
    local name="$1" nested="$2"
    shift 2
    log "stage $name: $*"
    set +e
    CMAKE_BUILD_PARALLEL_LEVEL="$nested" MAKEFLAGS="-j$nested" \
        nice -n 10 python3 "$MEASURE" --label "$name" --json "$LOG_DIR/stage-$CONFIG-$name.json" -- "$@" \
        > "$LOG_DIR/stage-$CONFIG-$name.log" 2>&1
    local rc=$?
    set -e
    tail -n 1 "$LOG_DIR/stage-$CONFIG-$name.log"
    if [ "$rc" -ne 0 ]; then
        tail -n 40 "$LOG_DIR/stage-$CONFIG-$name.log"
        die "stage $name failed with rc=$rc (full log: $LOG_DIR/stage-$CONFIG-$name.log)"
    fi
}

log "source $SRC ($(cat "$SRC/SOURCE_COMMIT" 2>/dev/null || echo 'no SOURCE_COMMIT')), config $CONFIG, jobs $JOBS, work $PAS_WORK"

# 1. Configure exactly like ./build.sh simlibs_<config> (build_linux.mk), without building everything.
make_target="config_simlibs_$(echo "$CONFIG" | tr '[:upper:]' '[:lower:]')"
stage configure 1 make -f build_linux.mk "$make_target" PAS_BUILD_UNITY=OFF
[ "$CONFIGURE_ONLY" -eq 1 ] && { log "configure-only: done"; exit 0; }

# 2. External dependencies with a serial parent; their own nested builds get the job limit.
jobs_now="$(pick_jobs)"
stage deps "$jobs_now" cmake --build "$BUILD_DIR" --target nng-external openssl-external jsbsim-repo zlib-external -j 1

# 3. The Runtime.
jobs_now="$(pick_jobs)"
stage runtime 1 cmake --build "$BUILD_DIR" --target projectairsim-runtime -j "$jobs_now"

# 4. Unit tests, when asked. The CMake step that discovers the tests runs the freshly linked executable, which
#    needs libc++ from the toolchain (it is not in a system library directory), hence LD_LIBRARY_PATH.
if [ "$TESTS" -eq 1 ]; then
    jobs_now="$(pick_jobs)"
    stage gtests 1 env "LD_LIBRARY_PATH=$PAS_TOOLCHAIN_LIBDIR" cmake --build "$BUILD_DIR" --target core_sim_gtests -j "$jobs_now"
fi

# 5. Stage the shared libraries the Runtime needs beside it. Its rpath is $ORIGIN first, then the build tree.
#    CMake already copies JSBSim and ONNX Runtime, but the latter under the name libonnxruntime.so while the
#    executable asks for the library's SONAME (libonnxruntime.so.1.12.1), so copy that name too, plus zlib and
#    libc++, which no CMake step copies.
RUNTIME_DIR="$BUILD_DIR/samples/projectairsim_runtime"
[ -x "$RUNTIME_DIR/projectairsim-runtime" ] || die "missing $RUNTIME_DIR/projectairsim-runtime"
ORT_FILE="$(readlink -f "$BUILD_DIR/_deps/onnxruntime-src/lib/libonnxruntime.so")"
ORT_SONAME="$(readelf -d "$ORT_FILE" | sed -n 's/.*Library soname: \[\(.*\)\]/\1/p')"
[ -n "$ORT_SONAME" ] || die "cannot read the SONAME of $ORT_FILE"
cp -L "$ORT_FILE" "$RUNTIME_DIR/$ORT_SONAME"
cp -L "$BUILD_DIR/_deps/zlib/src/zlib-external-build/libz.so.1" "$RUNTIME_DIR/libz.so.1"
cp -L "$PAS_TOOLCHAIN_LIBDIR/libc++.so.1" "$PAS_TOOLCHAIN_LIBDIR/libc++abi.so.1" "$RUNTIME_DIR/"
[ -d "$BUILD_DIR/unit_tests" ] && cp -L "$PAS_TOOLCHAIN_LIBDIR/libc++.so.1" "$PAS_TOOLCHAIN_LIBDIR/libc++abi.so.1" "$BUILD_DIR/unit_tests/"

log "runtime: $RUNTIME_DIR/projectairsim-runtime"
readelf -d "$RUNTIME_DIR/projectairsim-runtime" | grep -E 'NEEDED|RPATH|RUNPATH' | sed 's/^ *0x[0-9a-f]* //' | cut -c1-160
# Relocation check: in a copy of the directory every library that is not a system one must come from the copy.
RELOC="$(mktemp -d "$PAS_WORK/tmp/reloc-XXXXXX")"
cp -a "$RUNTIME_DIR/." "$RELOC/"
LDD_OUT="$(env -u LD_LIBRARY_PATH ldd "$RELOC/projectairsim-runtime")"
if echo "$LDD_OUT" | grep -q 'not found'; then
    echo "$LDD_OUT" | grep 'not found'
    rm -rf "$RELOC"
    die "the Runtime has unresolved libraries"
fi
OUTSIDE="$(echo "$LDD_OUT" | awk '/=>/ { print $3 }' | grep -v -E "^$RELOC/|^/(usr/)?lib" || true)"
rm -rf "$RELOC"
[ -z "$OUTSIDE" ] || die "libraries resolved outside the Runtime directory and the system: $OUTSIDE"
log "relocation check passed: every non-system library resolves from the Runtime's own directory"
log "done"
