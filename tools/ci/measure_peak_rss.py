#!/usr/bin/env python3
# Copyright (C) 2026 IAMAI CONSULTING CORP
# MIT License. All rights reserved.
"""Run a command and report its wall time and peak memory on Linux.

    measure_peak_rss.py [--label NAME] [--interval SECONDS] [--json PATH] -- COMMAND [ARGS...]

Peak memory comes from two sources, both reported in MiB:

* ``peak_tree_rss_mib``: the largest sum of VmRSS over the command and all of its descendants, sampled every
  ``--interval`` seconds from /proc. RSS counts shared pages once per process, so this over-estimates a build that
  runs many compilers sharing libc and libclang. A spike shorter than the interval can be missed.
* ``peak_single_rss_mib``: the largest resident set of any one descendant (``ru_maxrss`` of the waited-for
  children). This is exact, and it is the number to compare against "can one compiler or linker fit".

It also records the lowest ``MemAvailable`` seen on the machine (``min_mem_available_mib``), because other
processes share the VM. The command's exit status is returned unchanged.
"""

import argparse
import json
import os
import resource
import subprocess
import sys
import threading
import time


def _read_kib(path, key):
    """Return the integer kB value of ``key`` in a /proc status-like file, or None."""
    try:
        with open(path, "r", encoding="ascii", errors="replace") as handle:
            for line in handle:
                if line.startswith(key):
                    return int(line.split()[1])
    except (OSError, ValueError, IndexError):
        return None
    return None


def _children_map():
    """Map parent pid to the list of its children, from /proc/<pid>/stat."""
    children = {}
    for entry in os.listdir("/proc"):
        if not entry.isdigit():
            continue
        try:
            with open(f"/proc/{entry}/stat", "r", encoding="ascii", errors="replace") as handle:
                stat = handle.read()
            # The command name is in parentheses and may contain spaces; the fields after it are fixed.
            fields = stat[stat.rindex(")") + 2:].split()
            parent = int(fields[1])
        except (OSError, ValueError, IndexError):
            continue
        children.setdefault(parent, []).append(int(entry))
    return children


def tree_rss_kib(root_pid):
    """Sum VmRSS (kB) over root_pid and all of its descendants."""
    children = _children_map()
    total = 0
    stack = [root_pid]
    seen = set()
    while stack:
        pid = stack.pop()
        if pid in seen:
            continue
        seen.add(pid)
        rss = _read_kib(f"/proc/{pid}/status", "VmRSS:")
        if rss:
            total += rss
        stack.extend(children.get(pid, ()))
    return total


def mem_available_kib():
    return _read_kib("/proc/meminfo", "MemAvailable:")


def measure(command, interval=1.0):
    """Run ``command``; return a dict with the exit code, wall time and memory peaks."""
    peaks = {"tree": 0, "min_available": None}
    stop = threading.Event()
    started = time.monotonic()
    process = subprocess.Popen(command)

    def sample():
        while not stop.is_set():
            peaks["tree"] = max(peaks["tree"], tree_rss_kib(process.pid))
            available = mem_available_kib()
            if available is not None and (peaks["min_available"] is None or available < peaks["min_available"]):
                peaks["min_available"] = available
            stop.wait(interval)

    sampler = threading.Thread(target=sample, daemon=True)
    sampler.start()
    try:
        return_code = process.wait()
    except KeyboardInterrupt:
        process.terminate()
        return_code = process.wait()
    wall = time.monotonic() - started
    stop.set()
    sampler.join(timeout=interval + 1.0)
    single_kib = resource.getrusage(resource.RUSAGE_CHILDREN).ru_maxrss  # kibibytes on Linux
    return {
        "command": list(command),
        "returncode": return_code,
        "wall_seconds": round(wall, 2),
        "peak_tree_rss_mib": round(peaks["tree"] / 1024.0, 1),
        "peak_single_rss_mib": round(single_kib / 1024.0, 1),
        "min_mem_available_mib": None if peaks["min_available"] is None else round(peaks["min_available"] / 1024.0, 1),
    }


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("--label", default="", help="name shown in the summary line")
    parser.add_argument("--interval", type=float, default=1.0, help="sampling interval in seconds (default 1)")
    parser.add_argument("--json", metavar="PATH", help="also write the result as JSON to PATH")
    parser.add_argument("command", nargs=argparse.REMAINDER, help="-- COMMAND [ARGS...]")
    args = parser.parse_args(argv)
    command = args.command[1:] if args.command[:1] == ["--"] else args.command
    if not command:
        parser.error("no command given")
    if not sys.platform.startswith("linux"):
        parser.error("Linux only (reads /proc)")
    result = measure(command, max(args.interval, 0.05))
    result["label"] = args.label
    summary = (f"[measure] {args.label or command[0]}: rc={result['returncode']} wall={result['wall_seconds']}s "
               f"peak_tree_rss={result['peak_tree_rss_mib']}MiB peak_single_rss={result['peak_single_rss_mib']}MiB "
               f"min_mem_available={result['min_mem_available_mib']}MiB")
    print(summary, file=sys.stderr, flush=True)
    if args.json:
        with open(args.json, "w", encoding="utf-8") as handle:
            json.dump(result, handle, indent=2)
            handle.write("\n")
    return result["returncode"]


if __name__ == "__main__":
    sys.exit(main())
