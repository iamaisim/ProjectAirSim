#!/usr/bin/env bash
# Copyright (C) 2026 IAMAI CONSULTING CORP
# MIT License. All rights reserved.
#
# Recreate a user-space toolchain (no sudo) for Project AirSim's Linux build: clang 13 with libc++ 13, CMake,
# Ninja, make, perl and uv. It is the no-root counterpart of setup_linux_dev_tools.sh, for WSL 2 and for any
# Linux box where packages cannot be installed. Everything is written under $PAS_WORK (default ~/pas-toolchain),
# which must be inside $HOME.
#
#   setup_linux_user_tools.sh [--work DIR] [--jobs N] [--force] [--unlocked] [--write-locks]
#
#   --work         Root for micromamba, the conda env, caches and the env file (default ~/pas-toolchain).
#   --jobs         Parallel jobs for the one-time libc++ build (default 2).
#   --force        Delete and recreate the conda env. This also rebuilds libc++, which lives inside the env.
#   --unlocked     Ignore tools/ci/user_toolchain/locks/ and solve from the pinned specs below (needed on a
#                  platform that has no lock yet).
#   --write-locks  Implies --force --unlocked; afterwards export the exact conda lock for this platform into
#                  tools/ci/user_toolchain/locks/.
#
# Result: conda env $PAS_WORK/micromamba/envs/pas-llvm13 and $PAS_WORK/env-linux-<platform>.sh. Source the env
# file, then build as shown in tools/ci/user_toolchain/README.md.
#
# Why conda-forge plus a libc++ build: CMakeLists.txt hard-codes clang-13/clang++-13 and passes -stdlib=libc++
# -lc++abi. conda-forge ships clang 13.0.1 together with a glibc sysroot, but its libcxx package exists for macOS
# only (Linux has 8.0.0 from 2019), so this script builds libc++ and libc++abi 13.0.1 from the official LLVM
# release tarball (SHA-256 pinned) with that clang and installs them into the env.

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
LOCK_DIR="$SCRIPT_DIR/tools/ci/user_toolchain/locks"

# ---------------------------------------------------------------------------------------------------
# Pins
# ---------------------------------------------------------------------------------------------------
# micromamba: official release binary from https://github.com/mamba-org/micromamba-releases (the same pin as
# tools/px4/wsl_user_toolchain.sh). The SHA-256 values equal both the publisher's .sha256 sidecar and GitHub's
# asset digest (checked 2026-10-01).
MICROMAMBA_VERSION="2.9.0-0"
micromamba_sha256() {
    case "$1" in
        linux-aarch64) echo "9f93b974adcb4d166996af969b6cd371287d1a3e52733704727884d9b74cb7a7" ;;
        linux-64) echo "366cd9cd8be14df1ab8ed50352a82111082a36686b2d389fdb79a92c3fafb3e3" ;;
        *) return 1 ;;
    esac
}

# LLVM 13.0.1 is what setup_linux_dev_tools.sh installs (clang-13, libc++-13) and what CMakeLists.txt names
# (clang-13, clang++-13). conda-forge builds 13.0.1 for linux-aarch64 and linux-64.
LLVM_VERSION="13.0.1"
LLVM_SRC_URL="https://github.com/llvm/llvm-project/releases/download/llvmorg-${LLVM_VERSION}/llvm-project-${LLVM_VERSION}.src.tar.xz"
# GitHub publishes no digest for LLVM assets. This value was computed on 2026-10-01 and the tarball's detached
# signature (llvm-project-13.0.1.src.tar.xz.sig) verified as a good signature by Tom Stellard
# (474E 2231 6ABF 4785 A88C 6E8E A2C7 94A9 8641 9D8A) using https://releases.llvm.org/release-keys.asc.
LLVM_SRC_SHA256="326335a830f2e32d06d0a36393b5455d17dc73e0bd1211065227ee014f92cbf8"

# conda-forge specs for conda platform $1. Why each pin:
#   clang/clangxx 13.0.1     the compiler CMakeLists.txt names; this build has a patch that finds the conda GCC
#                            install and the sysroot relative to the binary, so no --sysroot flags are needed.
#   sysroot_$1 2.28          glibc 2.28 headers and libs: binaries run on anything newer (Ubuntu 20.04 and later).
#   libgcc-devel 13.3.0      crtbegin*.o, libgcc.a (clang links them; libc++abi unwinds with libgcc_s).
#   libstdcxx-devel 13.3.0   libstdc++.so, because the ONNX Runtime CMake target links -lstdc++.
#   cmake 3.31.8             CMake 4 rejects cmake_minimum_required < 3.5, which JSBSim v1.1.12 declares.
#   ninja 1.12.1, make 4.4.1 build_linux.mk uses Ninja; OpenSSL's external build uses make.
#   binutils, perl           GNU ld/ar and OpenSSL's Configure script, so nothing depends on the host.
#   uv                       creates the Python client venv for the smoke test (see tools/ci/user_toolchain/README.md).
conda_specs() {
    echo "clang=${LLVM_VERSION} clangxx=${LLVM_VERSION} sysroot_$1=2.28 libgcc-devel_$1=13.3.0" \
        "libstdcxx-devel_$1=13.3.0 cmake=3.31.8 ninja=1.12.1 make=4.4.1 binutils perl uv"
}

# ---------------------------------------------------------------------------------------------------
# Arguments and safety checks
# ---------------------------------------------------------------------------------------------------
PAS_WORK="${PAS_WORK:-$HOME/pas-toolchain}"
JOBS=2
FORCE=0
UNLOCKED=0
WRITE_LOCKS=0

die() { echo "ERROR: $*" >&2; exit 1; }
log() { echo "[toolchain $(date +%H:%M:%S)] $*"; }

while [ $# -gt 0 ]; do
    case "$1" in
        --work) PAS_WORK="${2:?--work needs a value}"; shift 2 ;;
        --jobs) JOBS="${2:?--jobs needs a value}"; shift 2 ;;
        --force) FORCE=1; shift ;;
        --unlocked) UNLOCKED=1; shift ;;
        --write-locks) WRITE_LOCKS=1; FORCE=1; UNLOCKED=1; shift ;;
        -h|--help) sed -n '2,21p' "${BASH_SOURCE[0]}"; exit 0 ;;
        *) die "unknown argument: $1" ;;
    esac
done

[ "$(id -u)" -ne 0 ] || die "run as a normal user; this script never needs root"
[ "$(uname -s)" = "Linux" ] || die "Linux only (use WSL 2 on Windows)"
case "$(uname -m)" in
    aarch64|arm64) PLATFORM="linux-aarch64"; TRIPLE="aarch64-conda-linux-gnu" ;;
    x86_64) PLATFORM="linux-64"; TRIPLE="x86_64-conda-linux-gnu" ;;
    *) die "unsupported machine $(uname -m)" ;;
esac
case "$JOBS" in
    ''|*[!0-9]*|0) die "--jobs must be a positive integer" ;;
esac
for tool in curl sha256sum tar xz python3; do
    command -v "$tool" > /dev/null || die "missing $tool (needed to download, verify and build libc++)"
done

PAS_WORK="$(realpath -m "$PAS_WORK")"
HOME_REAL="$(realpath -m "$HOME")"
case "$PAS_WORK/" in
    "$HOME_REAL"/*) ;;
    *) die "--work must be inside \$HOME ($HOME_REAL); got $PAS_WORK" ;;
esac
case "$PAS_WORK" in
    /mnt/*) die "--work must be on the Linux filesystem, not $PAS_WORK" ;;
esac

ENV_NAME="pas-llvm$(echo "$LLVM_VERSION" | cut -d. -f1)"
export MAMBA_ROOT_PREFIX="$PAS_WORK/micromamba"
ENV_PREFIX="$MAMBA_ROOT_PREFIX/envs/$ENV_NAME"
MM="$PAS_WORK/bin/micromamba"
CONDA_LOCK="$LOCK_DIR/llvm$(echo "$LLVM_VERSION" | cut -d. -f1)-$PLATFORM.conda.txt"
CACHE_DIR="$PAS_WORK/cache"
TMP_DIR="$PAS_WORK/tmp/toolchain"
LIBCXX_LIBDIR="$ENV_PREFIX/$TRIPLE/lib"
LIBCXX_STAMP="$ENV_PREFIX/share/pas-toolchain/libcxx-$LLVM_VERSION.stamp"

mkdir -p "$PAS_WORK/bin" "$TMP_DIR" "$CACHE_DIR" "$MAMBA_ROOT_PREFIX"
# Run from the work directory: some of LLVM's install rules resolve a relative destination against the current
# directory instead of the install prefix, and the caller's directory may be a repo checkout.
cd "$TMP_DIR"
log "platform=$PLATFORM work=$PAS_WORK env=$ENV_PREFIX"

# Copy a repo text file with any CR stripped (the checkout may have CRLF on Windows).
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
    curl -fsSL --proto '=https' --tlsv1.2 --retry 3 -o "$TMP_DIR/$asset" "$base/$asset"
    curl -fsSL --proto '=https' --tlsv1.2 --retry 3 -o "$TMP_DIR/$asset.sha256" "$base/$asset.sha256"
    published="$(tr -d ' \r\n' < "$TMP_DIR/$asset.sha256" | cut -c1-64)"
    [ "$published" = "$MM_SHA" ] || die "publisher sidecar $published differs from pinned $MM_SHA"
    echo "$MM_SHA  $TMP_DIR/$asset" | sha256sum -c - || die "micromamba checksum mismatch"
    install -m 0755 "$TMP_DIR/$asset" "$MM"
fi
log "micromamba $("$MM" --version)"

# ---------------------------------------------------------------------------------------------------
# 2. conda-forge environment
# ---------------------------------------------------------------------------------------------------
if [ "$FORCE" -eq 1 ] && [ -d "$ENV_PREFIX" ]; then
    log "removing existing env $ENV_PREFIX"
    "$MM" env remove -y --no-rc -n "$ENV_NAME" > /dev/null
    rm -rf "$ENV_PREFIX"
fi

env_tools_ready() {
    [ -d "$ENV_PREFIX/conda-meta" ] || return 1
    for t in clang-13 clang cmake ninja make perl ld uv; do
        [ -x "$ENV_PREFIX/bin/$t" ] || return 1
    done
    [ -e "$LIBCXX_LIBDIR/libstdc++.so.6" ] || return 1
    return 0
}

if env_tools_ready; then
    log "env $ENV_NAME exists; keeping it (use --force to recreate)"
else
    if [ -d "$ENV_PREFIX" ]; then
        log "removing incomplete env $ENV_PREFIX from a prior interrupted run"
        "$MM" env remove -y --no-rc -n "$ENV_NAME" > /dev/null 2>&1 || true
        rm -rf "$ENV_PREFIX"
    fi
    if [ "$UNLOCKED" -eq 0 ]; then
        [ -f "$CONDA_LOCK" ] || die "no conda lock for $PLATFORM ($CONDA_LOCK); pass --unlocked or --write-locks"
        log "creating $ENV_NAME from lock $(basename "$CONDA_LOCK")"
        lf_copy "$CONDA_LOCK" "$TMP_DIR/conda-lock.txt"
        "$MM" create -y --no-rc -n "$ENV_NAME" -f "$TMP_DIR/conda-lock.txt"
    else
        log "solving $ENV_NAME from pinned specs (--unlocked)"
        # shellcheck disable=SC2046
        "$MM" create -y --no-rc -n "$ENV_NAME" --override-channels -c conda-forge --strict-channel-priority \
            $(conda_specs "$PLATFORM")
    fi
fi

for tool in clang-13 clang cmake ninja make perl ld uv; do
    [ -x "$ENV_PREFIX/bin/$tool" ] || die "env is missing $ENV_PREFIX/bin/$tool"
done
# CMakeLists.txt asks for clang++-13; conda ships only clang++ (a link to clang-13 that selects C++ mode).
ln -sfn clang-13 "$ENV_PREFIX/bin/clang++-13"
# libstdc++.so.6 for the linker. libonnxruntime.so (prebuilt with GCC) has DT_NEEDED libstdc++.so.6, and the linker
# must find that file to check the library's undefined symbols. On a normal distro it sits in /usr/lib/<triple>, a
# default search directory. The clang driver never passes -lstdc++ in libc++ mode (it turns it into -lc++), and
# conda's ld only searches directories under the sysroot, so without this link the executable's link fails with
# "libstdc++.so.6, needed by libonnxruntime.so, not found" and undefined references to ...@GLIBCXX_3.4.
[ -e "$LIBCXX_LIBDIR/libstdc++.so.6" ] || die "env has no $LIBCXX_LIBDIR/libstdc++.so.6"
ln -sfn "../../../../$TRIPLE/lib/libstdc++.so.6" "$ENV_PREFIX/$TRIPLE/sysroot/usr/lib64/libstdc++.so.6"

# ---------------------------------------------------------------------------------------------------
# 3. libc++ and libc++abi, built once with the env's clang and installed into the env
# ---------------------------------------------------------------------------------------------------
build_libcxx() {
    local tarball="$CACHE_DIR/llvm/llvm-project-$LLVM_VERSION.src.tar.xz"
    local top="llvm-project-$LLVM_VERSION.src"
    local src_root="$TMP_DIR/llvm-src" build_dir="$TMP_DIR/libcxx-build"

    if [ -f "$LIBCXX_STAMP" ] && [ -e "$LIBCXX_LIBDIR/libc++.so.1" ] && [ -e "$LIBCXX_LIBDIR/libc++abi.so.1" ] \
        && [ -e "$ENV_PREFIX/include/c++/v1/__config_site" ]; then
        log "libc++ $LLVM_VERSION already installed"
        return 0
    fi

    mkdir -p "$CACHE_DIR/llvm"
    if [ -f "$tarball" ] && echo "$LLVM_SRC_SHA256  $tarball" | sha256sum -c --status -; then
        log "LLVM $LLVM_VERSION source tarball already in the cache and verified"
    else
        log "downloading $LLVM_SRC_URL"
        curl -fsSL --proto '=https' --tlsv1.2 --retry 3 -o "$tarball.part" "$LLVM_SRC_URL"
        echo "$LLVM_SRC_SHA256  $tarball.part" | sha256sum -c - || die "LLVM source tarball checksum mismatch"
        mv "$tarball.part" "$tarball"
    fi

    log "extracting the runtimes sources"
    rm -rf "$src_root" "$build_dir"
    mkdir -p "$src_root"
    tar -C "$src_root" -xJf "$tarball" \
        "$top/runtimes" "$top/libcxx" "$top/libcxxabi" "$top/libunwind" "$top/llvm/cmake"

    log "configuring libc++ $LLVM_VERSION (shared only, libgcc_s unwinder, no tests)"
    # shellcheck disable=SC2016
    PATH="$ENV_PREFIX/bin:$PATH" cmake -G Ninja -S "$src_root/$top/runtimes" -B "$build_dir" \
        -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_C_COMPILER="$ENV_PREFIX/bin/clang-13" -DCMAKE_CXX_COMPILER="$ENV_PREFIX/bin/clang++-13" \
        -DCMAKE_INSTALL_PREFIX="$ENV_PREFIX" \
        -DCMAKE_INSTALL_RPATH='$ORIGIN' \
        -DLIBCXX_INSTALL_LIBRARY_DIR="$LIBCXX_LIBDIR" -DLIBCXXABI_INSTALL_LIBRARY_DIR="$LIBCXX_LIBDIR" \
        -DLLVM_ENABLE_RUNTIMES="libcxx;libcxxabi" \
        -DLIBCXX_ENABLE_SHARED=ON -DLIBCXX_ENABLE_STATIC=OFF \
        -DLIBCXXABI_ENABLE_SHARED=ON -DLIBCXXABI_ENABLE_STATIC=OFF \
        -DLIBCXX_CXX_ABI=libcxxabi -DLIBCXXABI_USE_LLVM_UNWINDER=OFF \
        -DLIBCXX_USE_COMPILER_RT=OFF -DLIBCXXABI_USE_COMPILER_RT=OFF \
        -DLIBCXX_INCLUDE_TESTS=OFF -DLIBCXXABI_INCLUDE_TESTS=OFF \
        -DLIBCXX_INCLUDE_BENCHMARKS=OFF -DLIBCXX_INCLUDE_DOCS=OFF \
        -DLLVM_INCLUDE_TESTS=OFF > "$TMP_DIR/libcxx-configure.log" 2>&1 \
        || { tail -n 30 "$TMP_DIR/libcxx-configure.log"; die "libc++ configure failed (log: $TMP_DIR/libcxx-configure.log)"; }

    log "building libc++ with -j$JOBS under nice (about a minute on 4 cores)"
    PATH="$ENV_PREFIX/bin:$PATH" nice -n 10 ninja -C "$build_dir" -j "$JOBS" > "$TMP_DIR/libcxx-build.log" 2>&1 \
        || { tail -n 30 "$TMP_DIR/libcxx-build.log"; die "libc++ build failed (log: $TMP_DIR/libcxx-build.log)"; }
    PATH="$ENV_PREFIX/bin:$PATH" ninja -C "$build_dir" install > "$TMP_DIR/libcxx-install.log" 2>&1 \
        || { tail -n 30 "$TMP_DIR/libcxx-install.log"; die "libc++ install failed (log: $TMP_DIR/libcxx-install.log)"; }
    # Nothing may land outside the env: fail loudly instead of leaving files in another directory.
    if grep -E '^-- (Installing|Up-to-date): ' "$TMP_DIR/libcxx-install.log" | grep -v -F ": $ENV_PREFIX/"; then
        die "libc++ install wrote outside $ENV_PREFIX (see above and $TMP_DIR/libcxx-install.log)"
    fi

    mkdir -p "$(dirname "$LIBCXX_STAMP")"
    {
        echo "libc++ and libc++abi $LLVM_VERSION built by setup_linux_user_tools.sh on $(date -u +%Y-%m-%dT%H:%M:%SZ)"
        echo "source: $LLVM_SRC_URL"
        echo "sha256: $LLVM_SRC_SHA256"
    } > "$LIBCXX_STAMP"
    rm -rf "$src_root" "$build_dir"
    log "libc++ $LLVM_VERSION installed into $ENV_PREFIX (headers in include/c++/v1, libraries in $TRIPLE/lib)"
}
build_libcxx

# ---------------------------------------------------------------------------------------------------
# 4. Self-test: the exact flags CMakeLists.txt uses, then a relocated copy that finds libc++ through $ORIGIN
# ---------------------------------------------------------------------------------------------------
self_test() {
    local t="$TMP_DIR/selftest"
    rm -rf "$t"
    mkdir -p "$t/reloc"
    cat > "$t/hello.cpp" <<'EOF'
#include <chrono>
#include <filesystem>
#include <functional>
#include <iostream>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <variant>
#include <vector>

int main() {
  std::mutex m;
  int n = 0;
  std::vector<std::thread> threads;
  for (int i = 0; i < 4; ++i) threads.emplace_back([&] { std::lock_guard<std::mutex> g(m); ++n; });
  for (auto& th : threads) th.join();
  try {
    std::function<void()> f = [] { throw std::runtime_error("boom"); };
    f();
  } catch (const std::exception& e) {
    std::variant<int, std::string> v = std::string(e.what());
    std::optional<int> o = n;
    std::cout << "caught " << std::get<std::string>(v) << " threads=" << *o
              << " fs=" << std::filesystem::exists("/") << " libcxx=" << _LIBCPP_VERSION << "\n";
    return 0;
  }
  return 1;
}
EOF
    # The same compile and link options as the root CMakeLists.txt (UNIX branch).
    (
        export PATH="$ENV_PREFIX/bin:$PATH"
        clang++-13 -std=c++17 -O1 -stdlib=libc++ -ferror-limit=10 -lc++abi -lanl -pthread \
            "$t/hello.cpp" -o "$t/hello"
        readelf -d "$t/hello" | grep NEEDED | sed 's/^ *0x[0-9a-f]* (NEEDED) *//' | tr '\n' ' ' > "$t/needed.txt"
        grep -q 'libc++.so.1' "$t/needed.txt" || die "self-test: binary does not link libc++.so.1 ($(cat "$t/needed.txt"))"
        grep -q 'libstdc++' "$t/needed.txt" && die "self-test: binary links libstdc++ ($(cat "$t/needed.txt"))"
        out="$(LD_LIBRARY_PATH="$LIBCXX_LIBDIR" "$t/hello")"
        [ "${out%% *}" = "caught" ] || die "self-test: unexpected output: $out"
        echo "  C++17 with libc++: $out"
        # Relocated: libc++ copied beside the binary, resolved through the binary's $ORIGIN rpath, no LD_LIBRARY_PATH.
        clang++-13 -std=c++17 -O1 -stdlib=libc++ -lc++abi -lanl -pthread -Wl,-rpath,'$ORIGIN' \
            "$t/hello.cpp" -o "$t/reloc/hello"
        cp -L "$LIBCXX_LIBDIR/libc++.so.1" "$LIBCXX_LIBDIR/libc++abi.so.1" "$t/reloc/"
        out="$(env -u LD_LIBRARY_PATH "$t/reloc/hello")"
        [ "${out%% *}" = "caught" ] || die "self-test: relocated run failed: $out"
        echo "  relocated (libc++ beside the binary): ok"
        # A prebuilt library with DT_NEEDED libstdc++.so.6 (as libonnxruntime.so has) must link without warnings.
        echo 'extern "C" int needs_stdcxx() { return 1; }' > "$t/needs.cpp"
        clang++-13 -shared -fPIC -stdlib=libc++ "$t/needs.cpp" -o "$t/libneeds.so" -Wl,--no-as-needed -l:libstdc++.so.6
        readelf -d "$t/libneeds.so" | grep -q 'NEEDED.*libstdc++.so.6' || die "self-test: libneeds.so lacks DT_NEEDED libstdc++.so.6"
        clang++-13 -std=c++17 -O1 -stdlib=libc++ -lc++abi -lanl -pthread -Wl,--fatal-warnings \
            "$t/hello.cpp" -o "$t/hello-needs" -L"$t" -lneeds \
            || die "self-test: the linker cannot resolve a library's DT_NEEDED libstdc++.so.6"
        echo "  link against a library that needs libstdc++.so.6: ok"
    )
    rm -rf "$t"
}
log "self-test"
self_test

# ---------------------------------------------------------------------------------------------------
# 5. Optional: export the exact lock for this platform
# ---------------------------------------------------------------------------------------------------
if [ "$WRITE_LOCKS" -eq 1 ]; then
    mkdir -p "$LOCK_DIR"
    {
        echo "# Project AirSim user-space toolchain (clang $LLVM_VERSION; libc++ is built by the script), $PLATFORM."
        echo "# Generated by setup_linux_user_tools.sh --write-locks on $(date -u +%Y-%m-%d) with micromamba"
        echo "# $MICROMAMBA_VERSION. Exact conda-forge builds with md5."
        "$MM" env export --no-rc -n "$ENV_NAME" --explicit --md5 | tr -d '\r' | sed -n '/^@EXPLICIT/,$p'
    } > "$CONDA_LOCK"
    log "wrote $CONDA_LOCK"
fi

# ---------------------------------------------------------------------------------------------------
# 6. Env file and a version summary
# ---------------------------------------------------------------------------------------------------
ENV_FILE="$PAS_WORK/env-$PLATFORM.sh"
cat > "$ENV_FILE" <<EOF
# Generated by setup_linux_user_tools.sh for $PLATFORM. Source before building Project AirSim.
export PAS_TOOLCHAIN_PREFIX="$ENV_PREFIX"
# libc++.so.1 and libc++abi.so.1. Binaries do not search here by themselves: stage these two files beside the
# executable (its rpath is \$ORIGIN) or run with LD_LIBRARY_PATH="\$PAS_TOOLCHAIN_LIBDIR".
export PAS_TOOLCHAIN_LIBDIR="$LIBCXX_LIBDIR"
# Strip /mnt/* Windows paths inside WSL so CMake/Ninja searches stay sub-second on Linux ext4.
_pas_clean_path="\$(printf '%s' "\$PATH" | tr ':' '\n' | grep -v '^/mnt/' | paste -sd ':' -)"
export PATH="$ENV_PREFIX/bin:\${_pas_clean_path:-/usr/local/bin:/usr/bin:/bin}"
unset _pas_clean_path
export CMAKE_GENERATOR=Ninja
# Keep the toolchain's own flags; the root CMakeLists.txt sets what it needs.
unset CFLAGS CXXFLAGS CPPFLAGS LDFLAGS
# Nested CMake builds (the ExternalProject dependencies) otherwise use every core. Raise this for a build, for
# example CMAKE_BUILD_PARALLEL_LEVEL=2, and keep the parent at -j1 while they run.
export CMAKE_BUILD_PARALLEL_LEVEL=1
# Keep uv's interpreters and caches inside the work directory.
export UV_PYTHON_INSTALL_DIR="$PAS_WORK/uv/python"
export UV_CACHE_DIR="$PAS_WORK/uv/cache"
EOF

log "env file: $ENV_FILE"
(
    # shellcheck disable=SC1090
    . "$ENV_FILE"
    echo "  clang:   $(clang-13 --version | head -n1)"
    echo "  libc++:  $LLVM_VERSION ($(cat "$LIBCXX_STAMP" | head -n1))"
    echo "  sysroot: $(ls "$ENV_PREFIX/conda-meta" | grep '^sysroot_' | sed 's/\.json$//')"
    echo "  ld:      $(ld --version | head -n1)"
    echo "  cmake:   $(cmake --version | head -n1)"
    echo "  ninja:   $(ninja --version)"
    echo "  make:    $(make --version | head -n1)"
    echo "  perl:    $(perl -e 'print "$^V"')"
    echo "  uv:      $(uv --version)"
)
log "done"
