#!/usr/bin/env python3
# Copyright (C) 2026 IAMAI CONSULTING CORP
# MIT License. All rights reserved.
"""Additional edge-case and isolation tests for tools/px4.

These sit next to test_toolchain_static.py and test_toolchain_fixes.py and reuse their helpers.

    python -m unittest discover -s tools/px4/tests -v

Tests marked @open_defect (a strict @unittest.expectedFailure) are open defects: each asserts the behaviour that was claimed or is needed, and
fails today. They are strict: when the defect is fixed the test passes, unittest reports an "unexpected success" and the
run fails, which is the signal to delete the decorator. Do not delete the test.
Set PX4_GAPS_RUN_XFAIL=1 to run them as ordinary tests and read the failure message of each.

Opt-in against a real PX4 that waits for a simulator (same switch as test_stop_px4.py):
    PX4_STOP_E2E_CMD='cd <build>/rootfs && PX4_SYS_AUTOSTART=10016 PX4_SIM_HOST_ADDR=127.0.0.1 exec ../bin/px4 -d -i 7'
"""

import os
import re
import shutil
import signal
import stat
import subprocess
import tempfile
import time
import unittest
from pathlib import Path

import test_toolchain_static as base
import test_toolchain_fixes as fixes

STOP = base.PX4_DIR / "stop_px4.sh"
LINUX_BASH = base.LINUX and base.BASH


def open_defect(test):
    """Strict xfail for an open defect. PX4_GAPS_RUN_XFAIL=1 runs it as an ordinary test, to read why it fails today
    (an expected failure also swallows harness errors, so check the reason once when you add or change one)."""
    return test if os.environ.get("PX4_GAPS_RUN_XFAIL") == "1" else unittest.expectedFailure(test)

PS_SHIM = r"""#!/bin/bash
# Fake ps for stop_px4.sh: reads $PS_TABLE, one process per line: pid ppid pgid stat comm.
if [ "$1" = "-e" ]; then
    awk '{ print $1, $2, $3 }' "$PS_TABLE"
    exit 0
fi
fmt=""; list=""
while [ $# -gt 0 ]; do
    case "$1" in
        -o) fmt="$2"; shift 2 ;;
        -p) list=",$2,"; shift 2 ;;
        *) shift ;;
    esac
done
case "$fmt" in
    pid=,stat=) awk -v l="$list" 'index(l, "," $1 ",") { print $1, $4 }' "$PS_TABLE" ;;
    pid=,comm=) awk -v l="$list" 'index(l, "," $1 ",") { print $1, $5 }' "$PS_TABLE" ;;
    *) exit 1 ;;
esac
"""

# BASH_ENV file: a function named kill shadows the builtin, so nothing real is ever signalled. It logs the call and
# removes the signalled PIDs from the fake process table (the fake processes die at once).
KILL_SHIM = r"""kill() {
    echo "kill $*" >> "$KILL_LOG"
    for p in "$@"; do
        case "$p" in -*) ;; *) sed -i "/^$p /d" "$PS_TABLE" ;; esac
    done
    return 0
}
"""


@unittest.skipUnless(LINUX_BASH, "needs Linux bash (run inside WSL)")
class StopPx4SelectionOnAFakeProcessTable(unittest.TestCase):
    """Run the real stop_px4.sh against a made-up process table and a fake kill: no real process is ever signalled."""

    def run_stop(self, table, *args):
        tmp = Path(tempfile.mkdtemp(prefix="stop-px4-shim-"))
        self.addCleanup(shutil.rmtree, tmp, ignore_errors=True)
        (tmp / "ps").write_text(PS_SHIM, newline="\n")
        (tmp / "ps").chmod(0o755)
        (tmp / "table").write_text(table, newline="\n")
        (tmp / "kill.sh").write_text(KILL_SHIM, newline="\n")
        env = {"PATH": f"{tmp}:/usr/local/bin:/usr/bin:/bin", "LANG": "C", "PS_TABLE": str(tmp / "table"),
               "KILL_LOG": str(tmp / "kills"), "BASH_ENV": str(tmp / "kill.sh")}
        proc = subprocess.run([base.BASH, str(STOP), *args], env=env, capture_output=True, text=True, timeout=60)
        kills = (tmp / "kills").read_text().splitlines() if (tmp / "kills").exists() else []
        return proc, kills

    # pid ppid pgid stat comm. init, the user's shell (its own group), a PX4 tree (own group), and another job.
    TABLE = (
        "1 0 1 S init\n"
        "100 1 100 S bash\n"
        "200 100 200 S px4\n"
        "201 200 200 S sh\n"
        "202 201 200 S px4-simulator_mavlink\n"
        "300 1 300 S other-build\n"
        "301 300 300 S cc1plus\n"
        "400 100 100 S px4-in-shell-group\n"
        "401 400 100 S sh\n"
        "500 100 100 S bystander-in-shell-group\n"
    )

    def signalled(self, kills):
        return sorted({int(p) for line in kills for p in line.split()[2:]})

    def test_a_group_leader_takes_its_whole_group_and_nothing_else(self):
        _, kills = self.run_stop(self.TABLE, "--timeout", "1", "200")
        self.assertTrue(kills[0].startswith("kill -INT"), kills)
        self.assertEqual(sorted(int(p) for p in kills[0].split()[2:]), [200, 201, 202])
        self.assertEqual(self.signalled(kills), [200, 201, 202])

    def test_a_pid_that_is_not_a_group_leader_takes_only_its_own_tree(self):
        _, kills = self.run_stop(self.TABLE, "--timeout", "1", "400")
        self.assertEqual(self.signalled(kills), [400, 401])  # the bystander 500 shares the group but is not touched

    def test_a_dead_pid_is_nothing_to_stop(self):
        proc, kills = self.run_stop(self.TABLE, "--timeout", "1", "999")
        self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
        self.assertIn("nothing to stop", proc.stdout)
        self.assertEqual(kills, [])

    def test_orphans_of_a_group_whose_leader_is_already_dead_are_found(self):
        # PX4 v1.12.3 killed with SIGKILL while it waits for its simulator leaves "sh", "sh" and "px4-load_mon" running
        # (observed for at least 25 s) in the process group of the dead PX4, re-parented to init. Once the caller has
        # reaped the PX4 PID, the PID is gone and stop_px4.sh says "nothing to stop" and exits 0 while the group still
        # has live members. A group ID cannot be reused while any member lives, so the script can still signal them.
        table = self.TABLE + "601 1 600 S sh\n602 1 600 S sh\n603 1 600 S px4-load_mon\n"
        proc, kills = self.run_stop(table, "--timeout", "1", "600")
        self.assertEqual(self.signalled(kills), [601, 602, 603],
                         "orphans in the dead leader's group were not stopped: " + proc.stdout + proc.stderr)

    def test_pid_1_is_refused_instead_of_signalling_every_process_of_the_user(self):
        # Today the init PID leads its own group and everything descends from it, so "stop_px4.sh 1" selects every
        # process on the machine except this script's own ancestors, sends them all SIGINT and then SIGKILL. A teardown
        # that passes PID 1 (a reaped child whose parent became 1, a stale variable) would take down every job of the
        # user (including unrelated builds). A kill helper for PX4 should refuse PID 1 with a usage error.
        proc, kills = self.run_stop(self.TABLE, "--timeout", "1", "1")
        self.assertEqual(proc.returncode, 2, proc.stdout + proc.stderr)
        self.assertEqual(kills, [], "stop_px4.sh 1 signalled processes: " + "; ".join(kills))


@unittest.skipUnless(LINUX_BASH, "needs Linux bash (run inside WSL)")
class StopPx4WithoutPs(unittest.TestCase):
    def test_d14_a_missing_ps_is_an_error_not_nothing_to_stop(self):
        # stop_px4.sh finds processes with ps and hides every ps error (2>/dev/null || true). On an image without procps
        # (a minimal CI container) it prints "nothing to stop", exits 0, and the process keeps running, which defeats
        # the "no orphaned processes after cancel" gate. A real sleep stands in for PX4 here; nothing else is signalled.
        tmp = Path(tempfile.mkdtemp(prefix="stop-px4-nops-"))
        self.addCleanup(shutil.rmtree, tmp, ignore_errors=True)
        bindir = tmp / "bin"
        bindir.mkdir()
        for tool in ("awk", "sleep"):
            os.symlink(shutil.which(tool), bindir / tool)
        target = subprocess.Popen([shutil.which("sleep"), "300"], start_new_session=True)

        def reap():
            target.kill()
            target.wait(timeout=10)
        self.addCleanup(reap)
        proc = subprocess.run([base.BASH, str(STOP), str(target.pid)], env={"PATH": str(bindir)}, capture_output=True,
                              text=True, timeout=60)
        self.assertTrue(proc.returncode != 0 or target.poll() is not None,
                        f"stop_px4.sh exited {proc.returncode} ({proc.stdout.strip()!r}) and process {target.pid} is still running")


def shellcheck_binary():
    return os.environ.get("PX4_SHELLCHECK") or shutil.which("shellcheck")


@unittest.skipUnless(shellcheck_binary(), "needs ShellCheck: put it on PATH or set PX4_SHELLCHECK (pip install shellcheck-py)")
class ShellCheckClean(unittest.TestCase):
    """The scripts must pass ShellCheck at its default severity (the team lints shell steps with it elsewhere)."""

    def check(self, script):
        out = subprocess.run([shellcheck_binary(), "-s", "bash", str(script)], capture_output=True, text=True, timeout=120)
        self.assertEqual(out.returncode, 0, out.stdout + out.stderr)

    def test_wsl_user_toolchain_is_shellcheck_clean(self):
        self.check(base.SCRIPT)

    def test_stop_px4_is_shellcheck_clean(self):
        # SC2046 twice (unquoted $(alive ...) in two places). The word splitting is intended, since the values are PIDs,
        # but it needs a "# shellcheck disable=SC2046" line like the one in wsl_user_toolchain.sh, or a mapfile/array.
        self.check(STOP)


@unittest.skipUnless(LINUX_BASH and base.HOST_PLATFORM, "needs Linux bash (run inside WSL)")
class ToolchainClaims(unittest.TestCase):
    def test_claim_git_is_no_longer_required_by_the_script(self):
        # Task file, D1 row: "git is no longer required (the script never used it)". The tool check still lists git
        # (wsl_user_toolchain.sh: for tool in curl sha256sum git), so a host without git stops before its first download.
        tmp = Path(tempfile.mkdtemp(prefix="px4-nogit-"))
        self.addCleanup(shutil.rmtree, tmp, ignore_errors=True)
        bin_dir = tmp / "bin"
        bin_dir.mkdir()
        for d in ("/usr/bin", "/bin"):
            for entry in Path(d).iterdir():
                if entry.name == "git" or entry.name.startswith("git-"):
                    continue
                link = bin_dir / entry.name
                if not link.exists():
                    link.symlink_to(entry)
        stub = tmp / "stub"
        stub.mkdir()
        (stub / "curl").write_text(base.CURL_STUB, newline="\n")
        (stub / "curl").chmod(0o755)
        home = tmp / "home"
        home.mkdir()
        log = tmp / "curl.log"
        env = {"HOME": str(home), "PATH": f"{stub}:{bin_dir}", "LANG": "C", "STUB_LOG": str(log), "STUB_MODE": "fail",
               "STUB_GOOD_SHA": "0" * 64}
        self.assertFalse(any(shutil.which("git", path=p) for p in env["PATH"].split(":")), "the test PATH still has git")
        proc = subprocess.run([base.BASH, str(base.SCRIPT), "--tag", "v1.17.0"], env=env, capture_output=True, text=True, timeout=60)
        self.assertNotIn("missing git", proc.stdout + proc.stderr)
        self.assertTrue(log.exists(), "the script never reached its first download:\n" + proc.stdout + proc.stderr)


@unittest.skipUnless(LINUX_BASH and base.HOST_PLATFORM, "needs Linux bash (run inside WSL)")
class D4PlacementLeavesNoPartialState(unittest.TestCase):
    """The missing-lock check runs after micromamba is verified and before anything is created or solved."""

    def setUp(self):
        self.mm = fixes.verified_micromamba()
        if self.mm is None:
            self.skipTest("needs a micromamba that matches the pin: PX4_TOOLCHAIN_MICROMAMBA or ~/px4/bin/micromamba")
        self.copy = fixes.ScriptCopy(self)
        self.copy.preinstall_micromamba(self.mm)
        self.env = self.copy.work / "micromamba" / "envs" / "px4-v1.17.0"

    def snapshot(self):
        return sorted((str(p.relative_to(self.copy.work)), p.stat().st_size, p.stat().st_mtime_ns)
                      for p in self.copy.work.rglob("*") if p.is_file())

    def test_force_with_a_missing_lock_leaves_an_existing_env_and_its_marker_untouched(self):
        # If the check ran after the --force removal, a typo in a lock name would delete a working toolchain and then fail.
        (self.env / "conda-meta").mkdir(parents=True)
        (self.env / "bin").mkdir()
        (self.env / "bin" / "sentinel").write_text("a working env\n")
        marker = self.env / ".px4-toolchain-complete"
        marker.write_text("tag=v1.17.0 marker that must survive\n")
        self.copy.lock("v1.17.0", "pip").unlink()
        before = self.snapshot()
        for flags in (["--force"], []):
            proc = self.copy.run("--tag", "v1.17.0", *flags)
            self.assertNotEqual(proc.returncode, 0)
            self.assertIn("no lock for PX4 v1.17.0", proc.stdout + proc.stderr)
            self.assertEqual(self.snapshot(), before, f"a run that died on the missing lock changed the work dir (flags {flags})")
        self.assertEqual(marker.read_text(), "tag=v1.17.0 marker that must survive\n")
        self.assertEqual(self.copy.curl_calls(), [])

    def test_after_the_refusal_only_the_skeleton_and_the_verified_micromamba_exist(self):
        self.copy.lock("v1.17.0", "conda").unlink()
        proc = self.copy.run("--tag", "v1.17.0")
        self.assertNotEqual(proc.returncode, 0)
        files = [p for p, _, _ in self.snapshot()]
        self.assertEqual(files, ["bin/micromamba"], files)
        self.assertEqual(self.copy.envs(), [])

    def test_restoring_the_lock_after_a_refusal_is_enough(self):
        # No leftover from the refused run may block the next one: the next run gets past the D4 check and the
        # micromamba step and fails only where the fake lock below fails.
        lock = self.copy.lock("v1.17.0", "conda")
        lock.unlink()
        self.assertNotEqual(self.copy.run("--tag", "v1.17.0").returncode, 0)
        lock.write_bytes(b"# restored\n@EXPLICIT\nfile:///nonexistent/px4-test-pkg-1.0-0.conda#" + b"0" * 32 + b"\n")
        proc = self.copy.run("--tag", "v1.17.0")
        out = proc.stdout + proc.stderr
        self.assertNotIn("no lock for PX4", out)
        self.assertIn("creating px4-v1.17.0 from lock", out)
        self.assertNotEqual(proc.returncode, 0)
        self.assertFalse((self.env / ".px4-toolchain-complete").exists())

    def test_an_empty_lock_does_not_produce_a_complete_env(self):
        # A lock that exists but lists nothing must not pass for a toolchain.
        self.copy.lock("v1.17.0", "conda").write_text("", newline="\n")
        proc = self.copy.run("--tag", "v1.17.0")
        self.assertNotEqual(proc.returncode, 0, proc.stdout + proc.stderr)
        self.assertFalse((self.env / ".px4-toolchain-complete").exists())


@unittest.skipUnless(LINUX_BASH and os.environ.get("PX4_STOP_E2E_CMD"),
                     "opt-in: set PX4_STOP_E2E_CMD to a command that execs PX4 waiting for a simulator")
class WaitingPx4GroupSignal(unittest.TestCase):
    """D7 as corrected by the builder: a signal to the PID alone is ignored while PX4 waits, a group signal is not."""

    def start(self):
        log = Path(tempfile.mkdtemp(prefix="px4-group-signal-")) / "px4.log"
        self.addCleanup(shutil.rmtree, log.parent, ignore_errors=True)
        with open(log, "w") as out:
            px4 = subprocess.Popen([base.BASH, "-c", os.environ["PX4_STOP_E2E_CMD"]], start_new_session=True,
                                   stdout=out, stderr=subprocess.STDOUT)

        def cleanup():
            try:
                os.killpg(px4.pid, signal.SIGKILL)
            except ProcessLookupError:
                pass
            px4.wait(timeout=10)
        self.addCleanup(cleanup)
        deadline = time.monotonic() + 90
        while time.monotonic() < deadline and "Waiting for simulator" not in log.read_text(errors="replace"):
            self.assertIsNone(px4.poll(), "PX4 exited early:\n" + log.read_text(errors="replace")[-2000:])
            time.sleep(0.1)
        time.sleep(0.5)
        return px4

    @staticmethod
    def session(px4):
        out = subprocess.run(["ps", "-o", "pid=", "--sid", str(px4.pid)], capture_output=True, text=True).stdout
        return [int(p) for p in out.split()]

    @staticmethod
    def alive(pid):
        try:
            return Path(f"/proc/{pid}/stat").read_text().rsplit(")", 1)[1].split()[0] != "Z"
        except FileNotFoundError:
            return False

    def test_sigint_to_the_process_group_stops_waiting_px4_within_a_second(self):
        px4 = self.start()
        members = self.session(px4)
        self.assertGreaterEqual(len(members), 3, members)
        os.kill(px4.pid, signal.SIGINT)  # to the PID alone: ignored
        time.sleep(1.0)
        self.assertTrue(self.alive(px4.pid), "SIGINT to the PX4 PID alone stopped it; the corrected D7 no longer reproduces")
        t0 = time.monotonic()
        os.killpg(px4.pid, signal.SIGINT)
        while time.monotonic() - t0 < 5 and any(self.alive(p) for p in members):
            time.sleep(0.005)
        self.assertFalse([p for p in members if self.alive(p)], "a group SIGINT left processes behind")
        self.assertLess(time.monotonic() - t0, 1.0)


@unittest.skipUnless(base.LINUX and base.BASH and os.environ.get("PX4_TOOLCHAIN_E2E") == "1",
                     "opt-in: set PX4_TOOLCHAIN_E2E=1 (Linux/WSL, about 1 GB of downloads per test)")
class GapsEndToEnd(unittest.TestCase):
    """Real script, real network, throwaway HOME. Same switches as the other end-to-end classes."""

    def fresh_home(self):
        parent = os.environ.get("PX4_TOOLCHAIN_E2E_DIR") or str(Path.home())
        home = Path(tempfile.mkdtemp(prefix="px4-toolchain-gaps-e2e-", dir=parent))
        self.addCleanup(shutil.rmtree, home, ignore_errors=True)
        return home

    def run_script(self, home, *args, script=base.SCRIPT, extra_env=None, timeout=900):
        env = {"HOME": str(home), "PATH": "/usr/local/bin:/usr/bin:/bin", "LANG": "C.UTF-8", "TERM": "dumb"}
        env.update(extra_env or {})
        return subprocess.run([base.BASH, str(script), *args], cwd=base.PX4_DIR, env=env, capture_output=True,
                              text=True, timeout=timeout)

    def test_d5_hostile_rc_files_pip_and_curl_config_and_variables_are_all_ignored(self):
        home = self.fresh_home()
        (home / ".config" / "pip").mkdir(parents=True)
        (home / ".pip").mkdir()
        planted = {
            ".condarc": "ssl_verify: /nonexistent/ca-bundle.pem\nchannel_alias: https://example.invalid\nproxy_servers:\n  https: http://127.0.0.1:9\n",
            ".mambarc": "ssl_verify: false\nchannels:\n  - https://example.invalid/evil\n",
            ".curlrc": 'proxy = "http://127.0.0.1:9"\ninsecure\n',
            ".config/pip/pip.conf": "[global]\nindex-url = https://example.invalid/simple\nno-index = true\nrequire-virtualenv = true\n",
            ".pip/pip.conf": "[global]\nindex-url = https://example.invalid/simple\nno-index = true\n",
        }
        for name, text in planted.items():
            (home / name).write_text(text)
        hostile = {
            "CONDA_CHANNEL_ALIAS": "https://example.invalid", "CONDA_SSL_VERIFY": "/nonexistent/ca.pem",
            "MAMBA_SSL_VERIFY": "/nonexistent/ca.pem", "MAMBA_ROOT_PREFIX": "/nonexistent/mamba",
            "CONDA_PKGS_DIRS": "/nonexistent/pkgs", "CONDA_ENVS_PATH": "/nonexistent/envs",
            "PIP_INDEX_URL": "https://example.invalid/simple", "PIP_NO_INDEX": "1", "PIP_REQUIRE_VIRTUALENV": "1",
            "PIP_CONFIG_FILE": "/nonexistent/pip.conf", "PIP_CACHE_DIR": "/nonexistent/pipcache",
            "PYTHONPATH": "/nonexistent", "PYTHONHOME": "/nonexistent", "PYTHONSTARTUP": "/nonexistent/startup.py",
            "XDG_CONFIG_HOME": "/nonexistent", "CURL_HOME": "/nonexistent",
        }
        proc = self.run_script(home, "--tag", "v1.17.0", extra_env=hostile)
        self.assertEqual(proc.returncode, 0, proc.stdout[-2500:] + proc.stderr[-2500:])
        allowed = set(planted) | {".config", ".config/pip", ".pip"}
        outside = sorted(str(p.relative_to(home)) for p in home.rglob("*")
                         if p != home / "px4" and home / "px4" not in p.parents and str(p.relative_to(home)) not in allowed)
        self.assertEqual(outside, [])

    @open_defect
    def test_d11_an_env_without_ninja_is_not_accepted_as_complete(self):
        # The post-install checks compile and link C and C++ and import PX4's Python modules, but cmake, ninja and make
        # are only echoed in the version summary, where "$(ninja --version)" failing inside echo does not stop the script.
        # A kept env that lost bin/ninja is re-marked complete, and the PX4 build then fails.
        home = self.fresh_home()
        first = self.run_script(home, "--tag", "v1.12.3")
        self.assertEqual(first.returncode, 0, first.stdout[-2000:] + first.stderr[-2000:])
        ninja = home / "px4" / "micromamba" / "envs" / "px4-v1.12.3" / "bin" / "ninja"
        self.assertTrue(ninja.exists())
        ninja.unlink()
        second = self.run_script(home, "--tag", "v1.12.3")
        out = second.stdout + second.stderr
        self.assertTrue(second.returncode != 0 or ninja.exists(),
                        "the re-run exited 0, marked an env with no ninja complete and left it that way:\n" + out[-800:])

    @open_defect
    def test_d13_a_second_run_does_not_delete_the_env_a_first_run_is_still_building(self):
        # The script has no lock and no in-progress marker. A run that finds an env without the completion marker
        # takes it for the leftovers of a failed run and deletes it, but the marker is also absent while another
        # run is still installing into that env. Seen once with two runs started 25 s apart on one --work: the
        # first exited 1 (pip: ENOENT inside the env it was installing into), the second succeeded.
        # Made deterministic here: the first run's copy of the script sleeps right after the pip log line, so its env
        # exists without a marker for as long as that run is alive. The second run must leave it alone.
        home = self.fresh_home()
        copy_dir = home / "copy"
        shutil.copytree(base.PX4_DIR, copy_dir, ignore=shutil.ignore_patterns("tests", "__pycache__"))
        slow = copy_dir / "wsl_user_toolchain.sh"
        text = slow.read_bytes().decode("utf-8")
        needle = '    log "installing PX4 Python requirements from lock $(basename "$PIP_LOCK") (hash-checked)"\n'
        self.assertIn(needle, text, "the pip log line changed; update this test's anchor")
        slow.write_bytes(text.replace(needle, needle + "    sleep 120\n").encode("utf-8"))
        work = home / "w"
        py = work / "micromamba" / "envs" / "px4-v1.12.3" / "bin" / "python"
        env = {"HOME": str(home), "PATH": "/usr/local/bin:/usr/bin:/bin", "LANG": "C.UTF-8", "TERM": "dumb"}

        def start(script, name):
            log = home / f"{name}.log"
            with open(log, "w") as out:
                proc = subprocess.Popen([base.BASH, str(script), "--tag", "v1.12.3", "--work", str(work)],
                                        cwd=base.PX4_DIR, env=env, stdout=out, stderr=subprocess.STDOUT,
                                        start_new_session=True)

            def cleanup():
                try:
                    os.killpg(proc.pid, signal.SIGKILL)
                except ProcessLookupError:
                    pass
                proc.wait(timeout=30)
            self.addCleanup(cleanup)
            return proc, log

        first, first_log = start(slow, "first")
        deadline = time.monotonic() + 900
        while "installing PX4 Python requirements" not in first_log.read_text(errors="replace"):
            self.assertIsNone(first.poll(), "the first run ended early:\n" + first_log.read_text(errors="replace")[-2000:])
            self.assertLess(time.monotonic(), deadline, "the first run never reached the pip step")
            time.sleep(0.2)
        self.assertTrue(py.exists(), "the first run's env has no python although the run reached the pip step")
        second, second_log = start(base.SCRIPT, "second")
        gone = False
        deadline = time.monotonic() + 60
        while time.monotonic() < deadline and second.poll() is None:
            if not py.exists():
                gone = True
                break
            time.sleep(0.05)
        self.assertIsNone(first.poll(), "the first run died by itself:\n" + first_log.read_text(errors="replace")[-1500:])
        self.assertFalse(gone, "the second run deleted the env that the first run (alive, in its pip step) was installing into:\n"
                         + second_log.read_text(errors="replace")[:700])

    def test_d3_a_failed_smoke_test_is_healed_by_the_next_run_without_force(self):
        # The D2 toolchain (v1.12.3 specs with the glibc 2.39 sysroot) fails the smoke test; the committed lock then
        # recreates that same env in the same --work, with no --force, and marks it complete.
        home = self.fresh_home()
        copy_dir = home / "copy"
        shutil.copytree(base.PX4_DIR, copy_dir, ignore=shutil.ignore_patterns("tests", "__pycache__"))
        plat = base.HOST_PLATFORM
        new_sysroot = next(l for l in base.read_lock("v1.17.0", plat, "conda").split("\n") if f"/sysroot_{plat}-2.39-" in l)
        lock = copy_dir / "locks" / f"px4-v1.12.3-{plat}.conda.txt"
        text = lock.read_bytes().decode("utf-8")
        old_sysroot = next(l for l in text.split("\n") if f"/sysroot_{plat}-" in l)
        lock.write_bytes(text.replace(old_sysroot, new_sysroot).encode("utf-8"))
        work = home / "w"
        marker = work / "micromamba" / "envs" / "px4-v1.12.3" / ".px4-toolchain-complete"
        bad = self.run_script(home, "--tag", "v1.12.3", "--work", str(work), script=copy_dir / "wsl_user_toolchain.sh")
        self.assertNotEqual(bad.returncode, 0)
        self.assertIn("smoke test failed", bad.stdout + bad.stderr)
        self.assertFalse(marker.exists())
        good = self.run_script(home, "--tag", "v1.12.3", "--work", str(work))
        out = good.stdout + good.stderr
        self.assertEqual(good.returncode, 0, out[-2500:])
        self.assertIn("recreating env px4-v1.12.3: it is incomplete", out)
        self.assertTrue(marker.is_file())

if __name__ == "__main__":
    unittest.main()
