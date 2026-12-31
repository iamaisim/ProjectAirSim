# Project AirSim Runtime in user space: WSL 2 or any Linux without root

Build, test and fly the Project AirSim Runtime inside WSL 2, or on any Linux box, with no sudo, no system compiler
and no Docker. Everything goes under one directory in `$HOME` (for example `~/pas-runtime`); deleting it removes all
of it. Reference measurements were taken on Ubuntu 26.04 aarch64 under WSL 2.7.3 (4 vCPUs, 3.9 GB RAM).

| File | Purpose |
| --- | --- |
| `setup_linux_user_tools.sh` (repo root) | Recreates the toolchain: micromamba 2.9.0-0 (SHA-256 pinned), a conda-forge env with clang 13.0.1, glibc sysroot 2.28, CMake, Ninja, make, perl and uv, and libc++ 13.0.1 built from the pinned LLVM source |
| `locks/llvm13-linux-aarch64.conda.txt` | Exact conda-forge builds (URL and md5), used by default on aarch64 |
| `../linux_runtime_build.sh` | Configures and builds the Runtime (and `core_sim_gtests`) under `nice`, at most N compilers, one log and one time and memory record per stage |
| `../measure_peak_rss.py` | Runs a command and reports wall time and peak memory (process-tree RSS sampled from `/proc`, and the exact largest single process); `test_measure_peak_rss.py` tests it |
| `../runtime_smoke/` | Headless Simple Flight smoke test: `smoke_driver_linux.py` starts the Runtime, runs `smoke_flight.py` with the client venv, stops the Runtime with SIGINT and audits ports and processes |
| `../test_cmake_dependency_selection.py` | Static checks of the aarch64 dependency selection in the root `CMakeLists.txt` (ONNX Runtime archive per architecture, CUDA/TensorRT guard, OpenSSL libdir); runs anywhere, no CMake needed |

## Pinned versions

| Piece | Version | Why |
| --- | --- | --- |
| clang, clangxx | 13.0.1 (conda-forge) | `CMakeLists.txt` hard-codes `clang-13` and `clang++-13`; `setup_linux_dev_tools.sh` installs LLVM 13. conda-forge's build finds its GCC install and sysroot relative to the binary, so no `--sysroot` flags are needed |
| glibc sysroot | 2.28 | Binaries run on glibc 2.28 and newer |
| libc++, libc++abi | 13.0.1, built from `llvm-project-13.0.1.src.tar.xz` (SHA-256 `326335a8...cbf8`) | conda-forge's `libcxx` exists for macOS only; on Linux the newest is 8.0.0 |
| CMake, Ninja, make | 3.31.8, 1.12.1, 4.4.1 | CMake 4 rejects `cmake_minimum_required` below 3.5, which JSBSim v1.1.12 declares |
| binutils, perl, uv | 2.46.1, 5.44.0, 0.12.21 | GNU ld/ar, OpenSSL's `Configure`, the Python client venv |

## 1. Toolchain

Run inside WSL (a `/mnt/c/...` path to the Windows checkout works for this script):

```bash
bash setup_linux_user_tools.sh --work ~/pas-036
```

It writes `~/pas-036/micromamba/envs/pas-llvm13` and `~/pas-036/env-linux-aarch64.sh`, builds libc++ (about a
minute), runs a self-test with the exact flags the root `CMakeLists.txt` uses, and prints the tool versions. On
aarch64 it installs from `locks/`. Other platforms have no lock yet: `--unlocked` solves the pinned specs, and
`--write-locks` does the same and then writes the lock to commit (the x86-64 spec names are in the script but
untested). The script refuses to run as root and refuses a `--work` path outside `$HOME` or under `/mnt`.

## 2. Source

Build from the Linux filesystem, never from `/mnt/c`: the build writes into the source tree, and `/mnt/c` is slow
and has case and permission differences. The full tree is 680 MB, 509 MB of it under `unreal/`, which the Runtime
does not need. On Windows, export the committed files the build uses and unpack them in WSL:

```powershell
$paths = 'CMakeLists.txt','build_linux.mk','build.sh','NOTICE.txt','LICENSE','unreal-linux-toolchain.cmake',
  'core_sim','simserver','samples','physics','mavlinkcom','rendering','tools','vehicle_apis','thirdparty',
  'client/python','client_version.txt'
git -c core.autocrlf=false -c core.eol=lf archive --format=tar -o $env:TEMP\pas-src.tar HEAD -- @paths
wsl.exe -d Ubuntu -- bash -c 'mkdir -p ~/pas-036/src && tar -C ~/pas-036/src -xmf /mnt/c/Users/<you>/AppData/Local/Temp/pas-src.tar'
```

`tar -m` stamps the files with the extraction time, so Ninja rebuilds exactly what a later extraction changed. The
tree has no `.git`, so the Runtime reports build commit `unknown`; note the commit yourself (the logs here record it).

## 3. Build

```bash
bash ~/pas-036/src/tools/ci/linux_runtime_build.sh --work ~/pas-036 --src ~/pas-036/src --config Release --jobs 2 --tests
```

Run it detached when the terminal may close (`setsid nohup ... > ~/pas-036/logs/build.log 2>&1 < /dev/null &`) and
poll the log. Stages: configure; the external dependencies (NNG, OpenSSL, JSBSim, zlib); `projectairsim-runtime`;
with `--tests`, `core_sim_gtests`. Stage logs and measurements are `~/pas-036/logs/stage-<config>-<stage>.{log,json}`.

Parallelism. The ExternalProject builds ignore the parent's `-j`, so the script runs that stage with a serial parent
and gives the nested builds `CMAKE_BUILD_PARALLEL_LEVEL=N` and `MAKEFLAGS=-jN` (OpenSSL uses make). It drops to one
job while `MemAvailable` is under 2 GiB. The Runtime is
`<src>/build/linux64/system/Release/samples/projectairsim_runtime/projectairsim-runtime`.

The Runtime and its libraries. The executable's rpath is `$ORIGIN` first, then the build tree. CMake already copies
`libJSBSim.so` beside it, and ONNX Runtime under the name `libonnxruntime.so`, but the executable asks for the
library's SONAME. So the script also copies `libonnxruntime.so.1.12.1`, `libz.so.1`, `libc++.so.1` and
`libc++abi.so.1` into the directory, then copies the directory and checks that with `LD_LIBRARY_PATH` unset every
non-system library resolves from the copy. The Runtime still needs the host's `libstdc++.so.6` and `libgcc_s.so.1`
(ONNX Runtime links them dynamically). To run a binary that has no staged copy, such as `core_sim_gtests`, use
`LD_LIBRARY_PATH="$PAS_TOOLCHAIN_LIBDIR"` (the env file sets that variable); the same applies while building the
tests, because CMake runs the test executable to list its tests.

## 4. Unit tests

```bash
. ~/pas-036/env-linux-aarch64.sh
cd ~/pas-036/src/build/linux64/system/Release/unit_tests
LD_LIBRARY_PATH="$PAS_TOOLCHAIN_LIBDIR" ./core_sim_gtests      # 314 tests, 49 suites on aarch64, same as Windows
```

The helper tests of this directory run with plain Python: `python3 -m unittest discover -s tools/ci -p
"test_measure_peak_rss.py"` (Linux only, reads `/proc`) and `-p "test_cmake_dependency_selection.py"`.

## 5. Smoke flight

```bash
. ~/pas-036/env-linux-aarch64.sh
uv venv --python 3.12 ~/pas-036/venv-client
uv pip install --python ~/pas-036/venv-client/bin/python -e ~/pas-036/src/client/python/projectairsim
python3 ~/pas-036/src/tools/ci/runtime_smoke/smoke_driver_linux.py \
  --runtime ~/pas-036/src/build/linux64/system/Release/samples/projectairsim_runtime/projectairsim-runtime \
  --venv-python ~/pas-036/venv-client/bin/python \
  --sim-config-path ~/pas-036/src/client/python/example_user_scripts/sim_config \
  --scene scene_basic_drone.jsonc --out-root ~/pas-036/smoke \
  [--regression-tests-dir ~/pas-036/src/client/python/projectairsim/tests --tag regclock]
```

It refuses to start when 8989 or 8990 is in use, and exits 0 only when the flight checks pass, the Runtime stops
cleanly on SIGINT, no listener remains on either port, and no process is left in the sessions it started.
`--regression-tests-dir` loads the scene the way `--sim-host runtime` does (cameras stripped, update rate a tenth of
the step), which runs far faster than real time.

## Where things end up

All of it is under `$PAS_WORK` (toolchain 1.8 GB, source and build tree 2.4 GB, Python 420 MB). Two small files
outside it, both in `$HOME`: micromamba records each env in `~/.conda/environments.txt` and keeps
`~/.mamba/pkgs/urls.txt`. uv writes three `uv-setuptools-*.lock` files to `/tmp`. Nothing is written outside `$HOME`
except `/tmp`, and the scripts never need root.

## Network and offline use

The configure step downloads, from GitHub: JSBSim v1.1.12, NNG v1.11, OpenSSL 3.1.1, zlib v1.3.1, msgpack
cpp-6.1.0, Eigen 3.4.0, GoogleTest release-1.12.1, tinygltf v2.6.3 and the nlohmann json header (SHA-256 pinned),
plus the ONNX Runtime package (SHA-256 pinned on aarch64). The toolchain downloads micromamba (GitHub, SHA-256
pinned), the locked conda-forge packages, and the LLVM source tarball (SHA-256 pinned). `uv` fetches CPython and the
client's wheels from GitHub and PyPI. A machine without internet needs these pre-seeded: a populated
`$PAS_WORK/cache` and `micromamba/pkgs`, plus the `_deps` source directories (CMake's
`FETCHCONTENT_SOURCE_DIR_<NAME>` variables point FetchContent at them).
