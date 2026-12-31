#!/usr/bin/env bash
# Copyright (C) 2026 IAMAI CONSULTING CORP
# MIT License. All rights reserved.
#
# Recreate a user-space toolchain (no sudo) for building PX4-Autopilot SITL, for example inside WSL 2.
# Every file the script writes goes under its work directory (--work, else $PX4_WORK, else ~/px4), which must be
# a directory inside $HOME: micromamba, its package and repodata caches, its environment registry, pip's cache,
# temporary files, the conda envs and the env files. Deleting the work directory removes all of it.
#
#   tools/px4/wsl_user_toolchain.sh [--tag v1.17.0|v1.12.3] [--work DIR] [--force] [--unlocked] [--write-locks]
#
#   --tag          PX4 release tag the toolchain is for (default v1.17.0). Each tag gets its own env.
#   --work         Root for micromamba, envs, caches and the env file (default ~/px4).
#   --force        Delete and recreate the conda env for this tag.
#   --unlocked     Solve the pinned specs below instead of installing from tools/px4/locks/. Without this flag a
#                  missing lock is an error, never a silent unpinned install. Not reproducible: use it only on a
#                  platform that has no locks yet, ideally through --write-locks.
#   --write-locks  Implies --force --unlocked; afterwards export the exact conda and pip locks for this
#                  platform into tools/px4/locks/.
#
# Result: conda env $PX4_WORK/micromamba/envs/px4-<tag> and $PX4_WORK/env-<tag>.sh. Source the env file,
# then build PX4 as shown in tools/px4/README.md.

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
LOCK_DIR="$SCRIPT_DIR/locks"

# ---------------------------------------------------------------------------------------------------
# Pins
# ---------------------------------------------------------------------------------------------------
# micromamba: official release binary from https://github.com/mamba-org/micromamba-releases.
# The SHA-256 values equal both the publisher's .sha256 sidecar and GitHub's asset digest (2026-10-01).
MICROMAMBA_VERSION="2.9.0-0"
micromamba_sha256() {
    case "$1" in
        linux-aarch64) echo "9f93b974adcb4d166996af969b6cd371287d1a3e52733704727884d9b74cb7a7" ;;
        linux-64) echo "366cd9cd8be14df1ab8ed50352a82111082a36686b2d389fdb79a92c3fafb3e3" ;;
        *) return 1 ;;
    esac
}

# conda-forge specs per PX4 tag ($1) and conda platform ($2). Compiler and glibc sysroot match the tag's CI image:
#   v1.17.0 CI runs px4io/px4-dev (Tools/setup/Dockerfile: FROM ubuntu:24.04): GCC 13.3, glibc 2.39.
#   v1.12.3 CI runs px4io/px4-dev-base-focal:2021-04-29 (Ubuntu 20.04): GCC 9, glibc 2.31. conda-forge has no 2.31
#   sysroot; 2.28 is the closest older one. It must not be 2.39: GCC 9's binutils 2.36 cannot link the
#   .relr.dyn sections in that sysroot's libm.so.6 ("unknown type [0x13] section `.relr.dyn'").
# CMake stays on 3.31: CMake 4 rejects cmake_minimum_required(VERSION < 3.5), which v1.12.3 uses (3.2 in the root
# CMakeLists.txt, 2.8.12 in the lockstep scheduler).
conda_specs() {
    local common="cmake=3.31.8 ninja=1.12.1 make=4.4.1 binutils pkg-config time pip setuptools wheel"
    case "$1" in
        v1.17.0) echo "python=3.12 gcc=13.3.0 gxx=13.3.0 sysroot_$2=2.39 $common" ;;
        v1.12.3) echo "python=3.11 gcc=9.4.0 gxx=9.4.0 sysroot_$2=2.28 $common" ;;
        *) return 1 ;;
    esac
}

# SHA-256 of Tools/setup/requirements.txt at each tag (checked after download).
requirements_sha256() {
    case "$1" in
        v1.17.0) echo "880c160451b4658c2282a1838efd6626314d7ddad4bdedb6a032c4b5bb43638f" ;;
        v1.12.3) echo "393517908bd2f45c7ef6286962911ee2ae55e3597036064ea100b1cf73805d28" ;;
        *) return 1 ;;
    esac
}

# Extra pip constraints per tag (unlocked mode only; the locks already carry exact versions).
pip_constraints() {
    case "$1" in
        # v1.12.3 lists "empy>=3.3"; empy 4 changed its API and breaks PX4's uORB generators
        # (PX4 itself later pinned "empy>=3.3,<4").
        v1.12.3) printf '%s\n' "empy==3.3.4" ;;
        *) ;;
    esac
}

# ---------------------------------------------------------------------------------------------------
# Arguments and safety checks
# ---------------------------------------------------------------------------------------------------
PX4_TAG="v1.17.0"
PX4_WORK="${PX4_WORK:-$HOME/px4}"
FORCE=0
UNLOCKED=0
WRITE_LOCKS=0

die() { echo "ERROR: $*" >&2; exit 1; }
log() { echo "[toolchain $(date +%H:%M:%S)] $*"; }

while [ $# -gt 0 ]; do
    case "$1" in
        --tag) PX4_TAG="${2:?--tag needs a value}"; shift 2 ;;
        --work) PX4_WORK="${2:?--work needs a value}"; shift 2 ;;
        --force) FORCE=1; shift ;;
        --unlocked) UNLOCKED=1; shift ;;
        --write-locks) WRITE_LOCKS=1; FORCE=1; UNLOCKED=1; shift ;;
        -h|--help) awk 'NR > 3 && /^#/ { sub(/^# ?/, ""); print; next } NR > 3 { exit }' "${BASH_SOURCE[0]}"; exit 0 ;;
        *) die "unknown argument: $1" ;;
    esac
done

conda_specs "$PX4_TAG" linux-64 > /dev/null || die "unsupported tag $PX4_TAG (supported: v1.17.0, v1.12.3)"
[ "$(id -u)" -ne 0 ] || die "run as a normal user; this script never needs root"
[ "$(uname -s)" = "Linux" ] || die "Linux only (use WSL 2 on Windows)"
case "$(uname -m)" in
    aarch64|arm64) PLATFORM="linux-aarch64" ;;
    x86_64) PLATFORM="linux-64" ;;
    *) die "unsupported machine $(uname -m)" ;;
esac
for tool in curl sha256sum; do
    command -v "$tool" > /dev/null || die "missing $tool (needed to download and verify)"
done

PX4_WORK="$(realpath -m "$PX4_WORK")"
HOME_REAL="$(realpath -m "$HOME")"
case "$PX4_WORK/" in
    "$HOME_REAL"/*) ;;
    *) die "--work must be inside \$HOME ($HOME_REAL); got $PX4_WORK" ;;
esac
[ "$PX4_WORK" != "$HOME_REAL" ] || die "--work must be a directory inside \$HOME, not \$HOME itself"
case "$PX4_WORK" in
    /mnt/*) die "--work must be on the Linux filesystem, not $PX4_WORK" ;;
esac

# Ignore the caller's conda, mamba, pip and Python configuration (D5 in task 031), so that only this script and
# the locks decide what gets installed: no CONDA_*/MAMBA_*/PIP_* variables, no PYTHONPATH, micromamba with --no-rc
# (no ~/.condarc, ~/.mambarc or /etc/conda rc files), pip with PIP_CONFIG_FILE=/dev/null, curl with -q (no ~/.curlrc).
while IFS= read -r var; do
    case "$var" in
        CONDA_*|MAMBA_*|PIP_*) unset "$var" ;;
    esac
done < <(compgen -e)
unset PYTHONPATH PYTHONHOME PYTHONSTARTUP

ENV_NAME="px4-$PX4_TAG"
export MAMBA_ROOT_PREFIX="$PX4_WORK/micromamba"
ENV_PREFIX="$MAMBA_ROOT_PREFIX/envs/$ENV_NAME"
MARKER="$ENV_PREFIX/.px4-toolchain-complete"
MM="$PX4_WORK/bin/micromamba"
CONDA_LOCK="$LOCK_DIR/px4-$PX4_TAG-$PLATFORM.conda.txt"
PIP_LOCK="$LOCK_DIR/px4-$PX4_TAG-$PLATFORM.pip.txt"
TMP_DIR="$PX4_WORK/tmp/toolchain-$PX4_TAG"
export PIP_CACHE_DIR="$PX4_WORK/cache/pip"
export PIP_CONFIG_FILE=/dev/null
export PIP_DISABLE_PIP_VERSION_CHECK=1
export PYTHONNOUSERSITE=1

# Keep every write inside the work directory (D1 in task 031). micromamba always registers envs in
# ~/.conda/environments.txt and may write ~/.mamba, so it runs with HOME inside the work directory; its package
# cache and its repodata shard cache (XDG_CACHE_HOME/conda) are redirected too; compilers, pip and micromamba
# keep temporary files under TMP_DIR.
MM_HOME="$PX4_WORK/home"
export CONDA_PKGS_DIRS="$MAMBA_ROOT_PREFIX/pkgs"
export XDG_CACHE_HOME="$PX4_WORK/cache"
export TMPDIR="$TMP_DIR"

# Every micromamba call goes through mm with these options; never call "$MM" for anything but --version.
MM_OPTS=(--no-rc -r "$MAMBA_ROOT_PREFIX")
mm() { HOME="$MM_HOME" "$MM" "$@"; }

mkdir -p "$PX4_WORK/bin" "$TMP_DIR" "$PIP_CACHE_DIR" "$MAMBA_ROOT_PREFIX" "$CONDA_PKGS_DIRS" "$MM_HOME"
log "tag=$PX4_TAG platform=$PLATFORM work=$PX4_WORK env=$ENV_PREFIX"

# Copy a repo text file with any CR stripped (the worktree may be checked out with CRLF on Windows).
lf_copy() { tr -d '\r' < "$1" > "$2"; }

# ---------------------------------------------------------------------------------------------------
# 1. micromamba
# ---------------------------------------------------------------------------------------------------
MM_SHA="$(micromamba_sha256 "$PLATFORM")"
if [ -x "$MM" ] && echo "$MM_SHA  $MM" | sha256sum -c --status -; then
    log "micromamba $MICROMAMBA_VERSION already present and verified"
else
    base="https://github.com/mamba-org/micromamba-releases/releases/download/$MICROMAMBA_VERSION"
    asset="micromamba-$PLATFORM"
    log "downloading $base/$asset"
    curl -q -fsSL --proto '=https' --tlsv1.2 --retry 3 -o "$TMP_DIR/$asset" "$base/$asset"
    curl -q -fsSL --proto '=https' --tlsv1.2 --retry 3 -o "$TMP_DIR/$asset.sha256" "$base/$asset.sha256"
    published="$(tr -d ' \r\n' < "$TMP_DIR/$asset.sha256" | cut -c1-64)"
    [ "$published" = "$MM_SHA" ] || die "publisher sidecar $published differs from pinned $MM_SHA"
    echo "$MM_SHA  $TMP_DIR/$asset" | sha256sum -c - || die "micromamba checksum mismatch"
    install -m 0755 "$TMP_DIR/$asset" "$MM"
fi
log "micromamba $(HOME="$MM_HOME" "$MM" --version)"

# Locked unless the caller explicitly asked for a solve. A missing lock is an error (D4 in task 031): a renamed
# lock or a new platform must never turn into an unpinned install that exits 0.
LOCKED=1
if [ "$UNLOCKED" -eq 1 ]; then
    LOCKED=0
    log "unlocked: solving the pinned specs; the result is not reproducible"
elif [ ! -f "$CONDA_LOCK" ] || [ ! -f "$PIP_LOCK" ]; then
    die "no lock for PX4 $PX4_TAG on $PLATFORM (need $CONDA_LOCK and $PIP_LOCK). Re-run with --write-locks to solve the pinned specs and write locks for this platform, or with --unlocked to solve without writing locks (not reproducible)."
fi

# ---------------------------------------------------------------------------------------------------
# 2. conda-forge environment
# ---------------------------------------------------------------------------------------------------
# An env is reused only when an earlier run finished every step (conda install, pip, checks) from the same locks
# or specs; that run wrote MARKER last. Anything else (an interrupted download, an md5 or hash failure, a failed
# check, a changed lock) leaves no marker or a different one, and the env is recreated (D6 in task 031).
if [ "$LOCKED" -eq 1 ]; then
    lf_copy "$CONDA_LOCK" "$TMP_DIR/conda-lock.txt"
    lf_copy "$PIP_LOCK" "$TMP_DIR/pip-lock.txt"
    WANT_MARKER="tag=$PX4_TAG platform=$PLATFORM mode=locked"
    WANT_MARKER+=" conda_lock_sha256=$(sha256sum < "$TMP_DIR/conda-lock.txt" | cut -c1-64)"
    WANT_MARKER+=" pip_lock_sha256=$(sha256sum < "$TMP_DIR/pip-lock.txt" | cut -c1-64)"
else
    WANT_MARKER="tag=$PX4_TAG platform=$PLATFORM mode=unlocked specs=$(conda_specs "$PX4_TAG" "$PLATFORM" | tr ' ' ',')"
    WANT_MARKER+=" requirements_sha256=$(requirements_sha256 "$PX4_TAG")"
fi

reason=""
if [ -e "$ENV_PREFIX" ]; then
    if [ "$FORCE" -eq 1 ]; then
        reason="--force"
    elif [ ! -f "$MARKER" ]; then
        reason="it is incomplete (an earlier run failed or was interrupted before its checks passed)"
    elif [ "$(cat "$MARKER")" != "$WANT_MARKER" ]; then
        reason="it was built from other locks or specs"
    fi
fi
if [ -n "$reason" ]; then
    log "recreating env $ENV_NAME: $reason"
    mm env remove "${MM_OPTS[@]}" -y -n "$ENV_NAME" > /dev/null 2>&1 || true
    rm -rf "$ENV_PREFIX"
fi

if [ -d "$ENV_PREFIX" ]; then
    log "env $ENV_NAME is complete and matches this run's $([ "$LOCKED" -eq 1 ] && echo locks || echo specs); keeping it"
elif [ "$LOCKED" -eq 1 ]; then
    log "creating $ENV_NAME from lock $(basename "$CONDA_LOCK")"
    mm create "${MM_OPTS[@]}" -y -n "$ENV_NAME" -f "$TMP_DIR/conda-lock.txt"
else
    log "creating $ENV_NAME by solving the pinned specs"
    # shellcheck disable=SC2046
    mm create "${MM_OPTS[@]}" -y -n "$ENV_NAME" --override-channels -c conda-forge --strict-channel-priority \
        $(conda_specs "$PX4_TAG" "$PLATFORM")
fi
# Until this run's checks pass, the env counts as incomplete.
rm -f "$MARKER"

PY="$ENV_PREFIX/bin/python"
[ -x "$PY" ] || die "env python missing at $PY (the next run recreates the env)"

# ---------------------------------------------------------------------------------------------------
# 3. PX4 Python requirements (Tools/setup/requirements.txt at the tag)
# ---------------------------------------------------------------------------------------------------
pip_install() {
    "$PY" -m pip install --no-input --no-build-isolation --disable-pip-version-check --cache-dir "$PIP_CACHE_DIR" "$@"
}

if [ "$LOCKED" -eq 1 ]; then
    log "installing PX4 Python requirements from lock $(basename "$PIP_LOCK") (hash-checked)"
    pip_install --require-hashes --no-deps -r "$TMP_DIR/pip-lock.txt"
else
    req_url="https://raw.githubusercontent.com/PX4/PX4-Autopilot/$PX4_TAG/Tools/setup/requirements.txt"
    log "downloading $req_url"
    curl -q -fsSL --proto '=https' --tlsv1.2 --retry 3 -o "$TMP_DIR/requirements.txt" "$req_url"
    echo "$(requirements_sha256 "$PX4_TAG")  $TMP_DIR/requirements.txt" | sha256sum -c - \
        || die "requirements.txt at $PX4_TAG differs from the pinned checksum"
    # v1.12.3 writes "matplotlib>=3.0.*", which current pip rejects (PEP 440 allows .* only with == and !=).
    sed -e 's/^\(matplotlib>=3\.0\)\.\*$/\1/' "$TMP_DIR/requirements.txt" > "$TMP_DIR/requirements.sanitized.txt"
    pip_constraints "$PX4_TAG" > "$TMP_DIR/constraints.txt"
    log "installing PX4 Python requirements (unlocked)"
    pip_install -r "$TMP_DIR/requirements.sanitized.txt" -c "$TMP_DIR/constraints.txt" \
        --report "$TMP_DIR/pip-report.json"
fi
"$PY" -m pip check

# ---------------------------------------------------------------------------------------------------
# 4. Optional: export exact locks for this platform
# ---------------------------------------------------------------------------------------------------
if [ "$WRITE_LOCKS" -eq 1 ]; then
    mkdir -p "$LOCK_DIR"
    {
        echo "# PX4 $PX4_TAG SITL toolchain, $PLATFORM. Generated by tools/px4/wsl_user_toolchain.sh --write-locks"
        echo "# on $(date -u +%Y-%m-%d) with micromamba $MICROMAMBA_VERSION. Exact conda-forge builds with md5."
        mm env export "${MM_OPTS[@]}" -n "$ENV_NAME" --explicit --md5 | tr -d '\r' | sed -n '/^@EXPLICIT/,$p'
    } > "$CONDA_LOCK"
    "$PY" - "$TMP_DIR/pip-report.json" "$PX4_TAG" "$PLATFORM" > "$PIP_LOCK" <<'PYEOF'
import json
import sys

report_path, tag, platform = sys.argv[1:4]
with open(report_path, encoding="utf-8") as f:
    report = json.load(f)
print(f"# PX4 {tag} Tools/setup/requirements.txt, resolved for {platform} "
      f"(python {report['environment']['python_full_version']}).")
print("# Generated by tools/px4/wsl_user_toolchain.sh --write-locks; install with --require-hashes --no-deps.")
rows = []
for item in report["install"]:
    name = item["metadata"]["name"]
    version = item["metadata"]["version"]
    hashes = item.get("download_info", {}).get("archive_info", {}).get("hashes", {})
    if "sha256" not in hashes:
        sys.exit(f"no sha256 for {name} {version}; cannot lock it")
    rows.append((name.lower(), f"{name}=={version} --hash=sha256:{hashes['sha256']}"))
for _, line in sorted(rows):
    print(line)
PYEOF
    log "wrote $CONDA_LOCK"
    log "wrote $PIP_LOCK"
    # The env is exactly what the new locks describe, so mark it against them: a later locked run keeps it.
    WANT_MARKER="tag=$PX4_TAG platform=$PLATFORM mode=locked"
    WANT_MARKER+=" conda_lock_sha256=$(sha256sum < "$CONDA_LOCK" | cut -c1-64)"
    WANT_MARKER+=" pip_lock_sha256=$(sha256sum < "$PIP_LOCK" | cut -c1-64)"
fi

# ---------------------------------------------------------------------------------------------------
# 5. Env file and a version summary
# ---------------------------------------------------------------------------------------------------
ENV_FILE="$PX4_WORK/env-$PX4_TAG.sh"
cat > "$ENV_FILE" <<EOF
# Generated by tools/px4/wsl_user_toolchain.sh for PX4 $PX4_TAG on $PLATFORM. Source before building PX4.
export PX4_TOOLCHAIN_TAG="$PX4_TAG"
export PX4_ENV_PREFIX="$ENV_PREFIX"
export PATH="$ENV_PREFIX/bin:\$PATH"
export CC="$ENV_PREFIX/bin/gcc"
export CXX="$ENV_PREFIX/bin/g++"
# Keep the toolchain's own flags; PX4 sets its warnings and -Werror itself.
unset CFLAGS CXXFLAGS CPPFLAGS LDFLAGS
# Nested CMake builds (Micro-XRCE-DDS-Client ExternalProject) otherwise use every core; keep them serial
# so that "make -j2" means at most two compiler processes.
export CMAKE_BUILD_PARALLEL_LEVEL=1
export PIP_CACHE_DIR="$PIP_CACHE_DIR"
export PYTHONNOUSERSITE=1
EOF

log "env file: $ENV_FILE"
(
    # shellcheck disable=SC1090
    . "$ENV_FILE"
    echo "  gcc:    $(gcc -dumpfullversion) ($(command -v gcc))"
    echo "  g++:    $(g++ -dumpfullversion)"
    echo "  ld:     $(ld --version | head -n1)"
    echo "  cmake:  $(cmake --version | head -n1)"
    echo "  ninja:  $(ninja --version)"
    echo "  make:   $(make --version | head -n1)"
    echo "  python: $(python --version 2>&1)"
    python -c "import em, jinja2, yaml, genmsg; print('  empy:', em.__version__, '| jinja2:', jinja2.__version__, '| pyyaml:', yaml.__version__)"
)

# ---------------------------------------------------------------------------------------------------
# 6. Smoke test: the env's compilers must compile, link and run a C and a C++ program (D3 in task 031). A
#    toolchain that cannot link, such as binutils 2.36 with a glibc 2.39 sysroot ("unknown type [0x13] section
#    .relr.dyn"), fails here rather than in the PX4 build, and the env stays incomplete.
# ---------------------------------------------------------------------------------------------------
SMOKE_DIR="$TMP_DIR/smoke"
mkdir -p "$SMOKE_DIR"
cat > "$SMOKE_DIR/t.c" <<'EOF'
#include <math.h>
#include <stdio.h>
int main(void) { volatile double x = 2.0; printf("c %.6f\n", sqrt(x)); return 0; }
EOF
cat > "$SMOKE_DIR/t.cpp" <<'EOF'
#include <cmath>
#include <cstdio>
#include <string>
int main() { volatile double x = 2.0; std::string s("c++"); std::printf("%s %.6f\n", s.c_str(), std::sqrt(x)); return 0; }
EOF
smoke_test() {
    # shellcheck disable=SC1090
    (. "$ENV_FILE" && cd "$SMOKE_DIR" && gcc t.c -o t_c -lm && ./t_c && g++ t.cpp -o t_cpp && ./t_cpp) 2>&1
}
if ! smoke_out="$(smoke_test)"; then
    printf '%s\n' "$smoke_out" >&2
    die "smoke test failed: the $ENV_NAME compilers cannot compile, link and run C and C++ (output above). The env stays incomplete and the next run recreates it."
fi
[ "$smoke_out" = "$(printf 'c 1.414214\nc++ 1.414214')" ] || die "smoke test printed unexpected output: $smoke_out"
rm -f "$SMOKE_DIR/t.c" "$SMOKE_DIR/t.cpp" "$SMOKE_DIR/t_c" "$SMOKE_DIR/t_cpp"
rmdir "$SMOKE_DIR"
log "smoke test passed: gcc and g++ compiled, linked and ran a C and a C++ program"

# Every step passed: mark the env complete for these locks or specs (read back by step 2 on the next run).
printf '%s\n' "$WANT_MARKER" > "$MARKER"
log "done; $ENV_NAME marked complete"
