#!/usr/bin/env python3
# Copyright (C) 2026 IAMAI CONSULTING CORP
# MIT License. All rights reserved.
"""Linux smoke driver for the Project AirSim Runtime (task 036). Standard library only.

    smoke_driver_linux.py --runtime BUILD/samples/projectairsim_runtime/projectairsim-runtime \\
        --venv-python ~/pas-036/venv-client/bin/python \\
        --sim-config-path client/python/example_user_scripts/sim_config --scene scene_basic_drone.jsonc \\
        --out-root ~/pas-036/smoke [--regression-tests-dir client/python/projectairsim/tests] [--tag asis]

It is the Linux counterpart of the Windows scratch driver of task 032 and runs the same checks:

1. Refuse to start when TCP 8989 or 8990 already accepts connections or has a listener.
2. Start the Runtime in its own session, output in runtime.log, with a parent-death signal (SIGTERM) so that it
   cannot outlive this driver, and LD_LIBRARY_PATH removed so that the staged libraries are what gets tested.
   Wait until the services port (8990) accepts connections.
3. Run smoke_flight.py with the venv's Python under a hard timeout (own session, so a timeout kills its whole group).
4. Send SIGINT to the Runtime, the signal Ctrl+C sends, so its own shutdown path runs (StopScene, UnloadScene,
   StopSimulator, UnloadSimulator), and wait for it.
5. Check what is left: the exit status, the shutdown lines in the log, no listener on either port, and no process
   left in the sessions this driver started (the Runtime's and the client's), each also by PID.

Writes driver_summary.json, runtime.log, client.log and the flight files into a timestamped directory under
--out-root. Exit status 0 only when every check passed.
"""

import argparse
import ctypes
import datetime
import json
import os
import signal
import socket
import subprocess
import sys
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
PORTS = (8989, 8990)
PR_SET_PDEATHSIG = 1
TCP_STATES = {"01": "ESTABLISHED", "02": "SYN_SENT", "03": "SYN_RECV", "04": "FIN_WAIT1", "05": "FIN_WAIT2",
              "06": "TIME_WAIT", "07": "CLOSE", "08": "CLOSE_WAIT", "09": "LAST_ACK", "0A": "LISTEN", "0B": "CLOSING"}


def accepts(port):
    with socket.socket() as sock:
        sock.settimeout(0.5)
        return sock.connect_ex(("127.0.0.1", port)) == 0


def tcp_entries(ports):
    """Every TCP socket (IPv4 and IPv6, any state) whose local or remote port is in ports."""
    found = []
    for table in ("/proc/net/tcp", "/proc/net/tcp6"):
        try:
            with open(table, encoding="ascii") as handle:
                rows = handle.read().splitlines()[1:]
        except OSError:
            continue
        for row in rows:
            fields = row.split()
            local_port = int(fields[1].rsplit(":", 1)[1], 16)
            remote_port = int(fields[2].rsplit(":", 1)[1], 16)
            if local_port in ports or remote_port in ports:
                found.append({"table": table.rsplit("/", 1)[1], "local_port": local_port, "remote_port": remote_port,
                              "state": TCP_STATES.get(fields[3], fields[3])})
    return found


def proc_stat(pid):
    """(state, ppid, session, utime_ticks + stime_ticks) from /proc/<pid>/stat, or None if the process is gone."""
    try:
        with open(f"/proc/{pid}/stat", encoding="ascii", errors="replace") as handle:
            stat = handle.read()
    except OSError:
        return None
    fields = stat[stat.rindex(")") + 2:].split()
    return fields[0], int(fields[1]), int(fields[3]), int(fields[11]) + int(fields[12])


def pid_alive(pid):
    stat = proc_stat(pid)
    return stat is not None and stat[0] != "Z"


def processes_in_sessions(sessions):
    """PIDs (and command lines) of live processes whose session id is one of ``sessions``."""
    left = []
    for entry in os.listdir("/proc"):
        if not entry.isdigit():
            continue
        stat = proc_stat(int(entry))
        if stat is None or stat[0] == "Z" or stat[2] not in sessions:
            continue
        try:
            with open(f"/proc/{entry}/cmdline", "rb") as handle:
                cmdline = handle.read().replace(b"\0", b" ").decode("utf-8", "replace").strip()
        except OSError:
            cmdline = "?"
        left.append({"pid": int(entry), "session": stat[2], "cmdline": cmdline[:200]})
    return left


def status_mib(pid, key):
    try:
        with open(f"/proc/{pid}/status", encoding="ascii", errors="replace") as handle:
            for line in handle:
                if line.startswith(key):
                    return round(int(line.split()[1]) / 1024.0, 1)
    except (OSError, ValueError):
        pass
    return None


def die_with_parent():
    """preexec_fn: deliver SIGTERM to the child when this driver dies for any reason."""
    ctypes.CDLL("libc.so.6", use_errno=True).prctl(PR_SET_PDEATHSIG, signal.SIGTERM)


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("--runtime", required=True)
    parser.add_argument("--venv-python", required=True)
    parser.add_argument("--sim-config-path", required=True)
    parser.add_argument("--scene", default="scene_basic_drone.jsonc")
    parser.add_argument("--out-root", required=True)
    parser.add_argument("--flight-timeout", type=float, default=900.0)
    parser.add_argument("--ready-timeout", type=float, default=60.0)
    parser.add_argument("--stop-timeout", type=float, default=30.0)
    parser.add_argument("--regression-tests-dir", default=None,
                        help="client/python/projectairsim/tests; load the scene through "
                             "regression_support.RegressionWorld (the --sim-host runtime path)")
    parser.add_argument("--tag", default="")
    parser.add_argument("runtime_args", nargs="*", help="extra arguments for the Runtime (after --)")
    args = parser.parse_args()

    stamp = datetime.datetime.now().strftime("%Y%m%d-%H%M%S")
    out = Path(args.out_root) / f"smoke-{stamp}{('-' + args.tag) if args.tag else ''}"
    out.mkdir(parents=True, exist_ok=True)
    runtime_path = Path(args.runtime).resolve()
    summary = {"out_dir": str(out), "runtime": str(runtime_path), "scene": args.scene,
               "started": datetime.datetime.now().isoformat(timespec="seconds")}

    busy = [p for p in PORTS if accepts(p)]
    listeners = [e for e in tcp_entries(PORTS) if e["state"] == "LISTEN"]
    summary["ports_busy_before"] = busy
    if busy or listeners:
        print(f"ABORT: ports already in use: accepting {busy}, listening {listeners}", flush=True)
        (out / "driver_summary.json").write_text(json.dumps(summary, indent=2))
        return 2

    env = {k: v for k, v in os.environ.items() if k != "LD_LIBRARY_PATH"}
    with open(out / "runtime.log", "wb") as runtime_log:
        runtime = subprocess.Popen([str(runtime_path), *args.runtime_args], cwd=runtime_path.parent, env=env,
                                   stdin=subprocess.DEVNULL, stdout=runtime_log, stderr=subprocess.STDOUT,
                                   start_new_session=True, preexec_fn=die_with_parent)
    summary["runtime_pid"] = runtime.pid
    t_ready0 = time.monotonic()
    ready = False
    while time.monotonic() - t_ready0 < args.ready_timeout:
        if runtime.poll() is not None:
            break
        if accepts(8990):
            ready = True
            break
        time.sleep(0.1)
    summary["ready"] = ready
    summary["ready_wait_s"] = round(time.monotonic() - t_ready0, 2)

    flight_rc = None
    client_pid = None
    if ready:
        cmd = [args.venv_python, str(HERE / "smoke_flight.py"), "--sim-config-path", args.sim_config_path,
               "--scene", args.scene, "--out", str(out)]
        if args.regression_tests_dir:
            cmd += ["--regression-tests-dir", args.regression_tests_dir]
        summary["flight_cmd"] = cmd
        t0 = time.monotonic()
        with open(out / "client.log", "wb") as client_log:
            client = subprocess.Popen(cmd, stdin=subprocess.DEVNULL, stdout=client_log, stderr=subprocess.STDOUT,
                                      start_new_session=True, preexec_fn=die_with_parent,
                                      env={**os.environ, "PYTHONUNBUFFERED": "1"})
            client_pid = client.pid
            summary["client_pid"] = client_pid
            try:
                flight_rc = client.wait(timeout=args.flight_timeout)
            except subprocess.TimeoutExpired:
                flight_rc = "timeout"
                os.killpg(client.pid, signal.SIGKILL)
                client.wait()
        summary["flight_wall_s"] = round(time.monotonic() - t0, 2)
    summary["flight_rc"] = flight_rc

    # What the Runtime used, read just before it is stopped.
    summary["runtime_vmhwm_mib"] = status_mib(runtime.pid, "VmHWM:")
    stat = proc_stat(runtime.pid)
    if stat is not None:
        summary["runtime_cpu_s"] = round(stat[3] / os.sysconf("SC_CLK_TCK"), 2)

    t_stop = time.monotonic()
    summary["sigint_sent"] = False
    if runtime.poll() is None:
        runtime.send_signal(signal.SIGINT)
        summary["sigint_sent"] = True
    try:
        runtime_rc = runtime.wait(timeout=args.stop_timeout)
        summary["runtime_stopped_by_sigint_cleanly"] = summary["sigint_sent"] and runtime_rc == 0
    except subprocess.TimeoutExpired:
        runtime.kill()
        runtime_rc = runtime.wait()
        summary["runtime_stopped_by_sigint_cleanly"] = False
    summary["runtime_rc"] = runtime_rc
    summary["stop_s"] = round(time.monotonic() - t_stop, 2)
    log_text = (out / "runtime.log").read_text(encoding="utf-8", errors="replace")
    summary["shutdown_lines_present"] = {
        marker: marker in log_text for marker in ("StopScene", "UnloadScene", "StopSimulator", "UnloadSimulator",
                                                  "Simulator successfully unloaded")}

    time.sleep(1.0)
    sessions = {runtime.pid} | ({client_pid} if client_pid else set())
    summary["leftover_processes"] = processes_in_sessions(sessions)
    summary["runtime_pid_alive_after"] = pid_alive(runtime.pid)
    summary["client_pid_alive_after"] = pid_alive(client_pid) if client_pid else None
    after = tcp_entries(PORTS)
    summary["listeners_after"] = [e for e in after if e["state"] == "LISTEN"]
    summary["sockets_after"] = after      # TIME_WAIT left by the client's connections is allowed and listed here
    summary["ports_accepting_after"] = [p for p in PORTS if accepts(p)]
    summary["finished"] = datetime.datetime.now().isoformat(timespec="seconds")

    flight_summary = out / "summary.json"
    if flight_summary.exists():
        flight = json.loads(flight_summary.read_text(encoding="utf-8"))
        summary["flight"] = {key: flight.get(key) for key in (
            "passed", "error", "checks", "observations", "flight_sim_s", "flight_wall_s",
            "real_time_factor_flight", "load_path", "clock_config", "build_commit_hash", "pose_topic_count",
            "sample_count")}
    ok = (ready and flight_rc == 0 and summary["runtime_stopped_by_sigint_cleanly"]
          and all(summary["shutdown_lines_present"].values())
          and not summary["listeners_after"] and not summary["ports_accepting_after"]
          and not summary["leftover_processes"] and summary["runtime_pid_alive_after"] is False
          and summary["client_pid_alive_after"] in (False, None))
    summary["ok"] = bool(ok)
    (out / "driver_summary.json").write_text(json.dumps(summary, indent=2))
    print(json.dumps(summary, indent=2), flush=True)
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
