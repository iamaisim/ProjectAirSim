#!/usr/bin/env python3
# Copyright (C) 2026 IAMAI CONSULTING CORP
# MIT License. All rights reserved.
"""Tests for tools/px4/stop_px4.sh (task 031, D7). Linux only: run inside WSL.

    python -m unittest discover -s tools/px4/tests -v

Opt-in against a real PX4 that waits for a simulator (while waiting it ignores SIGINT and SIGTERM sent to its PID):
    PX4_STOP_E2E_CMD='cd <build>/rootfs && PX4_SYS_AUTOSTART=10016 PX4_SIM_HOST_ADDR=127.0.0.1 exec ../bin/px4 -d -i 7'
The command must exec PX4 in the foreground and print "Waiting for simulator"; use an instance (-i) no other PX4 uses.
"""

import os
import shutil
import signal
import subprocess
import sys
import time
import unittest
from pathlib import Path

STOP = Path(__file__).resolve().parents[1] / "stop_px4.sh"
BASH = shutil.which("bash")
LINUX = sys.platform.startswith("linux")


def children(pid):
    out = subprocess.run(["ps", "-o", "pid=", "--ppid", str(pid)], capture_output=True, text=True)
    return [int(p) for p in out.stdout.split()]


def alive(pid):
    """True if the process exists and is not a zombie."""
    try:
        with open(f"/proc/{pid}/stat") as f:
            return f.read().rsplit(")", 1)[1].split()[0] != "Z"
    except FileNotFoundError:
        return False


def wait_for(predicate, timeout=10.0):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if predicate():
            return True
        time.sleep(0.05)
    return predicate()


@unittest.skipUnless(LINUX and BASH, "needs Linux (run inside WSL)")
class StopPx4(unittest.TestCase):
    def run_stop(self, *args, timeout=60):
        return subprocess.run([BASH, str(STOP), *args], capture_output=True, text=True, timeout=timeout)

    def spawn(self, script, new_session=True):
        proc = subprocess.Popen([BASH, "-c", script], start_new_session=new_session,
                                stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)

        def cleanup():
            for pid in [proc.pid] + children(proc.pid):
                try:
                    os.kill(pid, signal.SIGKILL)
                except ProcessLookupError:
                    pass
            proc.wait(timeout=10)
        self.addCleanup(cleanup)
        return proc

    def test_usage_errors_exit_2(self):
        for args in ((), ("abc",), ("0",), ("--timeout", "x", "1"), ("--timeout",), ("--frobnicate", "1")):
            with self.subTest(args=args):
                proc = self.run_stop(*args)
                self.assertEqual(proc.returncode, 2, proc.stdout + proc.stderr)

    def test_help_exits_0(self):
        proc = self.run_stop("--help")
        self.assertEqual(proc.returncode, 0)
        self.assertIn("SIGKILL", proc.stdout)

    def test_pid_that_is_not_running_is_nothing_to_stop(self):
        proc = subprocess.Popen(["true"])
        proc.wait()
        out = self.run_stop(str(proc.pid))
        self.assertEqual(out.returncode, 0, out.stdout + out.stderr)
        self.assertIn("nothing to stop", out.stdout)

    def test_refuses_non_px4_process_without_any_flag(self):
        proc = subprocess.Popen(["sleep", "300"], preexec_fn=lambda: signal.signal(signal.SIGINT, signal.SIG_DFL))
        self.addCleanup(lambda: (proc.poll() is None and proc.kill(), proc.wait(timeout=5)))
        out = self.run_stop("--timeout", "5", str(proc.pid))
        self.assertEqual(out.returncode, 2, out.stdout + out.stderr)
        self.assertTrue(alive(proc.pid))

    def test_process_that_honours_sigint_stops_without_sigkill(self):
        # Default SIGINT in the child even if this runner was started with SIGINT ignored (for example detached).
        proc = subprocess.Popen(["sleep", "300"], preexec_fn=lambda: signal.signal(signal.SIGINT, signal.SIG_DFL))
        self.addCleanup(lambda: proc.poll() is None and proc.kill())
        out = self.run_stop("--any", "--timeout", "5", str(proc.pid))
        self.assertEqual(out.returncode, 0, out.stdout + out.stderr)
        self.assertIn("all exited after SIGINT", out.stdout)
        self.assertNotIn("SIGKILL", out.stdout)
        self.assertEqual(proc.wait(timeout=5), -signal.SIGINT)

    def assert_tree_is_killed(self, new_session):
        # Like a PX4 waiting for its simulator: SIGINT and SIGTERM ignored by the parent and by its children.
        proc = self.spawn('trap "" INT TERM; sleep 300 & sleep 300 & wait', new_session=new_session)
        self.assertTrue(wait_for(lambda: len(children(proc.pid)) == 2), "the test tree did not start")
        kids = children(proc.pid)
        os.kill(proc.pid, signal.SIGTERM)  # really ignored
        time.sleep(0.3)
        self.assertTrue(alive(proc.pid))
        started = time.monotonic()
        out = self.run_stop("--any", "--timeout", "1", str(proc.pid))
        self.assertEqual(out.returncode, 0, out.stdout + out.stderr)
        self.assertIn("SIGINT to 3 process(es)", out.stdout)
        self.assertIn("SIGKILL to 3 process(es)", out.stdout)
        self.assertIn("all gone after SIGKILL", out.stdout)
        self.assertLess(time.monotonic() - started, 15)
        proc.wait(timeout=5)
        for pid in kids:
            self.assertTrue(wait_for(lambda: not alive(pid), 5), f"child {pid} survived")

    def test_tree_that_ignores_int_and_term_is_killed_in_its_own_session(self):
        self.assert_tree_is_killed(new_session=True)

    def test_tree_in_the_callers_process_group_is_killed_without_touching_the_group(self):
        # Not a group leader: only the PID and its descendants are stopped, not the rest of the caller's group.
        bystander = subprocess.Popen(["sleep", "300"])  # same process group as this test, not under the target
        self.addCleanup(lambda: (bystander.kill(), bystander.wait(timeout=10)))
        self.assert_tree_is_killed(new_session=False)
        self.assertTrue(alive(bystander.pid), "stop_px4.sh killed a process outside the target's tree")

    def test_never_stops_its_own_caller(self):
        out = self.run_stop("--any", "--timeout", "1", str(os.getpid()))
        self.assertEqual(out.returncode, 2, out.stdout + out.stderr)
        self.assertTrue(alive(os.getpid()))


@unittest.skipUnless(LINUX and BASH and os.environ.get("PX4_STOP_E2E_CMD"),
                     "opt-in: set PX4_STOP_E2E_CMD to a command that execs PX4 waiting for a simulator")
class StopRealPx4WaitingForSimulator(unittest.TestCase):
    def test_waiting_px4_and_its_helpers_are_all_stopped(self):
        log = Path(os.environ.get("TMPDIR", "/tmp")) / f"stop-px4-e2e-{os.getpid()}.log"
        with open(log, "w") as out:
            px4 = subprocess.Popen([BASH, "-c", os.environ["PX4_STOP_E2E_CMD"]], start_new_session=True,
                                   stdout=out, stderr=subprocess.STDOUT)
        self.addCleanup(log.unlink, missing_ok=True)
        self.assertTrue(wait_for(lambda: "Waiting for simulator" in log.read_text(errors="replace"), 60),
                        "PX4 did not reach 'Waiting for simulator':\n" + log.read_text(errors="replace")[-2000:])
        group = subprocess.run(["ps", "-o", "pid=,comm=", "--sid", str(px4.pid)], capture_output=True, text=True).stdout
        members = [int(line.split()[0]) for line in group.strip().split("\n") if line.strip()]
        self.assertGreaterEqual(len(members), 3, "expected px4 plus its rcS shell and simulator client:\n" + group)
        # D7: SIGINT and SIGTERM to the PX4 PID alone are ignored while it waits.
        os.kill(px4.pid, signal.SIGINT)
        os.kill(px4.pid, signal.SIGTERM)
        time.sleep(3)
        self.assertTrue(alive(px4.pid), "PX4 exited on a signal to its PID while waiting; D7 no longer reproduces")
        result = subprocess.run([BASH, str(STOP), "--timeout", "3", str(px4.pid)], capture_output=True, text=True, timeout=60)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn(f"SIGINT to {len(members)} process(es)", result.stdout)
        px4.wait(timeout=10)
        for pid in members:
            self.assertTrue(wait_for(lambda: not alive(pid), 5), f"{pid} survived:\n{group}")


if __name__ == "__main__":
    unittest.main()
