# PX4 SITL in WSL 2, user space only

Build and run PX4-Autopilot SITL inside WSL 2, or on any Linux box, with no sudo, no system compiler and no Docker.
The toolchain script writes only inside its work directory (default `~/px4`). The commands below keep the PX4
sources, builds and logs there too. PX4 itself, when it runs, also leaves files in `/tmp` (see Cleanup).

Reference measurements were taken on Ubuntu 26.04 aarch64 under WSL 2.7.3 (4 vCPUs, 3.9 GB RAM).

| File | Purpose |
| --- | --- |
| `wsl_user_toolchain.sh` | Recreates the toolchain: micromamba 2.9.0-0 (SHA-256 pinned), one conda-forge env per PX4 tag, and PX4's `Tools/setup/requirements.txt` for that tag. It checks the result by compiling, linking and running a C and a C++ program |
| `locks/px4-<tag>-linux-aarch64.conda.txt` | Exact conda-forge builds (URL and md5) |
| `locks/px4-<tag>-linux-aarch64.pip.txt` | Exact pip versions with SHA-256 hashes, installed with `--require-hashes` |
| `stop_px4.sh` | Stops a PX4 and everything it started, even while it waits for its simulator |
| `tests/` | `python -m unittest discover -s tools/px4/tests -v`. Online and end-to-end checks are opt-in; see the docstrings |

## Pinned versions

| PX4 tag | Commit | Toolchain (matches the tag's CI image) |
| --- | --- | --- |
| v1.17.0, latest stable (2026-05-13) | `d6f12ad1c4f70ad3230afd7d86e971421e02fef4` | GCC 13.3.0, glibc sysroot 2.39, Python 3.12.14, CMake 3.31.8, Ninja 1.12.1 |
| v1.12.3, the version the docs pin | `2e8918da66af37922ededee1cc2d2efffec4cfb2` | GCC 9.4.0, glibc sysroot 2.28, Python 3.11.16, CMake 3.31.8, Ninja 1.12.1 |

Both tags get `empy` 3.3.4. v1.12.3's requirements allow `empy>=3.3`, and empy 4 breaks it.

## 1. Toolchain

Prerequisites on the PATH: `bash`, `curl`, `awk` and coreutils (`sha256sum`, `realpath`, `install`), plus `git` for
step 2. No compiler, sudo or Docker is needed. Run inside WSL, from this repo; a `/mnt/c/...` path to the Windows
checkout works:

```bash
bash tools/px4/wsl_user_toolchain.sh --tag v1.17.0     # or --tag v1.12.3
```

It installs from `locks/` for this platform (linux-aarch64 only, today). It writes
`<work>/micromamba/envs/px4-<tag>` and `<work>/env-<tag>.sh`, then prints the tool versions.

- **Work directory:** `--work DIR`, else `$PX4_WORK`, else `~/px4`. It must be a directory inside `$HOME`, not
  `$HOME` itself and not under `/mnt`. The commands below assume `~/px4`.
- **Missing locks:** a missing lock is an error, never a silent unpinned install. On a platform without locks,
  `--write-locks` solves the pinned specs and writes locks to commit. `--unlocked` solves without writing locks,
  which is not reproducible.
- **Your configuration is ignored:** `~/.condarc`, `~/.mambarc`, pip config files, `~/.curlrc`, and any `CONDA_*`,
  `MAMBA_*`, `PIP_*` or `PYTHONPATH` variables. `HTTPS_PROXY` still works.
- **Self-check:** the script compiles, links and runs a C and a C++ program with the new toolchain, and only then
  marks the env complete. The next run recreates the env if the previous run failed or was interrupted, or if a lock
  changed since the env was built. `--force` recreates it regardless.
- **No root:** the script refuses to run as root.

## 2. Source

```bash
git clone --branch v1.17.0 --depth 1 https://github.com/PX4/PX4-Autopilot.git ~/px4/src/PX4-Autopilot-v1.17.0
```

Keep the clone on the Linux filesystem, never under `/mnt/c`. The build initialises only the submodules it needs:
5 of 29 for v1.17.0, 9 of 20 for v1.12.3.

## 3. Build

```bash
. ~/px4/env-v1.17.0.sh
cd ~/px4/src/PX4-Autopilot-v1.17.0
make px4_sitl_default j=2
```

Pass `j=2`, not `make -j2`. PX4's Makefile reads `-j` with `ps T`, which finds nothing without a terminal (under
`setsid`, `nohup` or CI). Ninja then silently runs nproc+2 jobs. The env file sets `CMAKE_BUILD_PARALLEL_LEVEL=1`, so
the nested Micro-XRCE-DDS-Client build is serial too. To keep a build alive when the terminal closes:

```bash
mkdir -p ~/px4/logs
setsid nohup bash -c '. ~/px4/env-v1.17.0.sh && cd ~/px4/src/PX4-Autopilot-v1.17.0 && make px4_sitl_default j=2; echo "BUILD_EXIT=$?"' \
    > ~/px4/logs/build-v1.17.0.log 2>&1 < /dev/null &
```

The build is finished when the log's last line is `BUILD_EXIT=<status>`; 0 means it succeeded. Ninja's last step is
not the link of `bin/px4`, which happens a few dozen steps earlier.

## 4. Run PX4 without a simulator

PX4 is the TCP client: it connects to the Simulator at `PX4_SIM_HOST_ADDR:4560` and waits until something accepts.
Under WSL 2 NAT, the Windows host is the default gateway:

```bash
export PX4_SIM_HOST_ADDR=$(ip route show default | awk '{print $3}')   # e.g., 172.26.128.1 under WSL 2 NAT
```

For a simulator inside the same WSL distro, such as a test double, use `PX4_SIM_HOST_ADDR=127.0.0.1` or leave it
unset.

v1.17.0, headless (`-d`: no interactive shell):

```bash
cd ~/px4/src/PX4-Autopilot-v1.17.0/build/px4_sitl_default/rootfs
PX4_SYS_AUTOSTART=10016 ../bin/px4 -d
```

- `PX4_SYS_AUTOSTART=10016` is required. With no airframe set, v1.17.0 runs its built-in SIH simulator and never
  waits for one (`px4-rc.simulator:10`).
- `px4 -d` with no `-s`, `-w` or rootfs argument uses the build's `rootfs` as its working directory wherever you
  start it (`rootfs/<n>` with `-i <n>`; `main.cpp:263-296`).
- `-w <dir>` gives an instance its own working directory. `-i <n>` runs another instance, on TCP port 4560+n.

For an interactive `pxh>` console, use `make px4_sitl_default none_iris` instead. That target still exists at
v1.17.0 as a "legacy compatibility launch helper".

v1.12.3, headless. These are the same arguments `make px4_sitl_default none_iris` passes through `Tools/sitl_run.sh`:

```bash
s=~/px4/src/PX4-Autopilot-v1.12.3; b=$s/build/px4_sitl_default
mkdir -p $b/tmp/rootfs && cd $b/tmp/rootfs
PX4_SIM_MODEL=iris $b/bin/px4 -d $b/etc -s etc/init.d-posix/rcS -t $s/test_data
```

Expected log (v1.17.0; v1.12.3 prints `PX4 SIM HOST:` and `[simulator]` instead):

```text
INFO  [init] PX4_SIM_HOSTNAME: 172.26.128.1
INFO  [simulator_mavlink] using TCP on remote host 172.26.128.1 port 4560
WARN  [simulator_mavlink] Please ensure port 4560 is not blocked by a firewall.
INFO  [simulator_mavlink] Waiting for simulator to accept connection on TCP port 4560
INFO  [simulator_mavlink] Simulator connected on TCP port 4560.      <- once the Simulator accepts
```

Startup stops at "Waiting for simulator" until a simulator connects. Once connected, PX4 sends one HEARTBEAT and a
COMMAND_LONG SET_MESSAGE_INTERVAL for HIL_STATE_QUATERNION. It then logs `poll timeout` every second until
HIL_SENSOR arrives.

PX4 answers its first HIL_ACTUATOR_CONTROLS only after 9 (v1.17.0) to 12 (v1.12.3) HIL_SENSOR messages. A lockstep
simulator that blocks on each reply should use a short timeout at start-up. Restart PX4 for every new Simulator
session.

### Stopping PX4

While PX4 waits for its simulator, `kill -INT <pid>` and `kill -TERM <pid>` sent to the px4 process alone are
ignored; only SIGKILL stops it that way.
- The reason: PX4's main thread is still running the rcS startup script through `system()`. That script waits on
  a `px4-simulator_mavlink` client, which waits on a connect loop that never checks for an exit request
  (`main.cpp:363,594`, `SimulatorMavlink.cpp:1156-1179` at v1.17.0).
- What does work: signalling the whole process group (px4, its rcS shells and the client). Ctrl+C in the terminal
  that runs PX4 does that. So does `kill -INT -- -<pgid>`. Measured on both tags: everything gone within 0.01 s.
- Once a simulator has connected, `kill -INT <pid>` shuts PX4 down normally.

For a PX4 started in the background or by a script, record its PID and use `stop_px4.sh`. It signals the PID, its
descendants and its process group with SIGINT, waits `--timeout` seconds (default 5), SIGKILLs whatever is left,
and exits 0 only when nothing is left:

```bash
(cd ~/px4/src/PX4-Autopilot-v1.17.0/build/px4_sitl_default/rootfs && PX4_SYS_AUTOSTART=10016 exec ../bin/px4 -d) \
    > ~/px4/logs/px4.log 2>&1 &
echo $! > ~/px4/px4.pid
# ...
bash tools/px4/stop_px4.sh "$(cat ~/px4/px4.pid)"
```

## 5. Networking with the Simulator on Windows

- Windows must accept inbound TCP 4560 on the WSL adapter. The Public profile blocks it by default, and Windows
  prompts an administrator when an unknown program listens.
- In the documented `control-ip-address: "remote"` mode, the Simulator opens the UDP control link to PX4's
  port 14580. PX4 replies to it, so no inbound UDP rule is needed.
- Alternatively, enable WSL 2 mirrored networking (`networkingMode=mirrored` in `%USERPROFILE%\.wslconfig`) or run
  both PX4 and Project AirSim Runtime inside the same WSL distro over `127.0.0.1` so no firewall rule is needed.

## Reference measurements (Ubuntu aarch64 WSL 2, `j=2`, nice 10)

| | v1.17.0 | v1.12.3 |
| --- | --- | --- |
| Toolchain install | about 80 s | about 60 s |
| Build wall time: configure and submodule fetch, then compile | 413 s (70 + 343) | 168 s (52 + 116) |
| Peak RSS of the build process tree | 507 MiB | 457 MiB |
| Largest single process | 303 MiB | 283 MiB |
| Compiler warnings and errors | 0 and 0 | 0 and 0 |
| Lockstep with a fake simulator, 10,000 HIL_SENSOR steps of 4 ms | 9,992 answered, 5.5x real time | 9,989 answered, 5.4x real time |

Toolchain times were measured with a fast network. Recreating the v1.17.0 toolchain from the locks with cold caches
took 70 s; a clean build with it then took 284 s. The real-time factors include about 2 s of start-up wait and are
one run each.

Repeating the full path from the committed locks in a fresh work directory:

| | v1.17.0 | v1.12.3 |
| --- | --- | --- |
| Toolchain, including the smoke test | 32 s | 29 s |
| Build | 159 s, 525 MiB peak tree RSS | 115 s, 441 MiB |
| Lockstep, 10,000 steps | 9,992 answered | 9,989 answered |

## Cleanup

Stop every PX4 first (see "Stopping PX4"), then:

```bash
rm -rf ~/px4                                   # toolchain, caches, envs, sources, builds and logs
rm -f /tmp/px4-sock-* /tmp/px4_lock-*          # PX4's own files; only when no PX4 is running
```

The toolchain script writes nothing outside its work directory. That covers micromamba's env registry and caches,
pip's cache and temporary files, which the tests check with a fresh `HOME`. PX4 itself leaves:
- `/tmp/px4-sock-<instance>` after every run;
- `/tmp/px4_lock-<instance>` after a SIGKILL.
