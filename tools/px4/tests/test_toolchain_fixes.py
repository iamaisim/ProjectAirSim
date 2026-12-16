#!/usr/bin/env python3
# Copyright (C) 2026 IAMAI CONSULTING CORP
# MIT License. All rights reserved.
"""Regression tests for tools/px4/wsl_user_toolchain.sh and lockfile isolation.

These sit next to test_toolchain_static.py and reuse its helpers.

    python -m unittest discover -s tools/px4/tests -v

The offline tests need Linux (run them inside WSL). Some of them need a micromamba binary that matches the script's
pin, so they can run the script past its download step without the network: ~/px4/bin/micromamba, or set
PX4_TOOLCHAIN_MICROMAMBA. Without one they are skipped. The network tests are opt-in through PX4_TOOLCHAIN_E2E=1,
matching the EndToEnd class in test_toolchain_static.py.
"""

import hashlib
import os
import re
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

import test_toolchain_static as base


def verified_micromamba():
    """Return a local micromamba binary whose SHA-256 equals the script's pin for this host, or None."""
    if not base.HOST_PLATFORM:
        return None
    pin = base.script_pins(base.SCRIPT.read_bytes().decode("utf-8"))["micromamba_sha256"].get(base.HOST_PLATFORM)
    for candidate in (os.environ.get("PX4_TOOLCHAIN_MICROMAMBA"), str(Path.home() / "px4" / "bin" / "micromamba")):
        if candidate and Path(candidate).is_file():
            if hashlib.sha256(Path(candidate).read_bytes()).hexdigest() == pin:
                return Path(candidate)
    return None


class ScriptCopy:
    """A copy of tools/px4 (without tests) plus a temp HOME and a curl stub that logs every call and fails."""

    def __init__(self, testcase):
        self.tmp = Path(tempfile.mkdtemp(prefix="px4toolchain-fixes-"))
        testcase.addCleanup(shutil.rmtree, self.tmp, ignore_errors=True)
        self.home = self.tmp / "home"
        self.home.mkdir()
        self.dir = self.tmp / "px4tools"
        shutil.copytree(base.PX4_DIR, self.dir, ignore=shutil.ignore_patterns("tests", "__pycache__"))
        self.script = self.dir / "wsl_user_toolchain.sh"
        self.stub_dir = self.tmp / "bin"
        self.stub_dir.mkdir()
        (self.stub_dir / "curl").write_text(base.CURL_STUB, newline="\n")
        (self.stub_dir / "curl").chmod(0o755)
        self.curl_log = self.tmp / "curl.log"
        self.work = self.home / "px4"

    def preinstall_micromamba(self, binary):
        (self.work / "bin").mkdir(parents=True)
        shutil.copy2(binary, self.work / "bin" / "micromamba")

    def lock(self, tag, kind):
        return self.dir / "locks" / f"px4-{tag}-{base.HOST_PLATFORM}.{kind}.txt"

    def run(self, *args, timeout=300):
        env = {"HOME": str(self.home), "PATH": f"{self.stub_dir}:/usr/local/bin:/usr/bin:/bin", "LANG": "C",
               "STUB_LOG": str(self.curl_log), "STUB_MODE": "fail", "STUB_GOOD_SHA": "0" * 64}
        return subprocess.run([base.BASH, str(self.script), *args], cwd=self.tmp, env=env, capture_output=True,
                              text=True, timeout=timeout)

    def curl_calls(self):
        return self.curl_log.read_text().splitlines() if self.curl_log.exists() else []

    def envs(self):
        envs = self.work / "micromamba" / "envs"
        return sorted(p.name for p in envs.iterdir()) if envs.exists() else []


@unittest.skipUnless(base.LINUX and base.BASH and base.HOST_PLATFORM, "needs Linux bash (run inside WSL)")
class D4MissingLockIsAnError(unittest.TestCase):
    """A missing conda or pip lock must stop the script unless --unlocked or --write-locks was given."""

    def setUp(self):
        self.mm = verified_micromamba()
        if self.mm is None:
            self.skipTest("needs a micromamba that matches the pin: ~/px4/bin/micromamba or PX4_TOOLCHAIN_MICROMAMBA")
        self.copy = ScriptCopy(self)
        self.copy.preinstall_micromamba(self.mm)

    def assert_refused(self, proc):
        out = proc.stdout + proc.stderr
        self.assertNotEqual(proc.returncode, 0, out)
        self.assertIn("no lock for PX4 v1.17.0", out)
        self.assertIn("--unlocked", out)
        self.assertNotIn("Solving", out)
        self.assertEqual(self.copy.envs(), [], "an env was created without a lock")
        self.assertEqual(self.copy.curl_calls(), [], "the script downloaded something without a lock")

    def test_missing_conda_lock_is_an_error(self):
        lock = self.copy.lock("v1.17.0", "conda")
        if lock.exists():
            lock.unlink()
        self.assert_refused(self.copy.run("--tag", "v1.17.0"))

    def test_missing_pip_lock_is_an_error(self):
        lock = self.copy.lock("v1.17.0", "pip")
        if lock.exists():
            lock.unlink()
        self.assert_refused(self.copy.run("--tag", "v1.17.0"))


def code_lines(text):
    return [(n, line) for n, line in enumerate(text.split("\n"), 1) if not line.lstrip().startswith("#")]


class D5CallerConfigurationIsIgnored(unittest.TestCase):
    """Static: micromamba never reads rc files, and the caller's conda/mamba/pip/Python settings are cleared."""

    def setUp(self):
        self.text = base.SCRIPT.read_bytes().decode("utf-8")

    def test_micromamba_options_disable_rc_files(self):
        m = re.search(r"^MM_OPTS=\((.*)\)$", self.text, re.M)
        self.assertIsNotNone(m, "MM_OPTS=(...) not found")
        self.assertIn("--no-rc", m.group(1).split())

    def test_every_micromamba_command_goes_through_mm_with_the_options(self):
        verbs = r"(create|env|install|remove|update|run|activate|shell|config|clean|search|list)"
        calls = 0
        for n, line in code_lines(self.text):
            self.assertIsNone(re.search(r'"\$MM"\s+' + verbs + r"\b", line), f"line {n} runs micromamba directly: {line.strip()}")
            if re.search(r"(?:^|[;&|(]|\$\()\s*mm\s+" + verbs + r"\b", line):
                calls += 1
                self.assertIn('"${MM_OPTS[@]}"', line, f"line {n} calls mm without MM_OPTS: {line.strip()}")
        self.assertGreaterEqual(calls, 4, "expected the create (x2), env remove and env export calls")

    def test_caller_conda_mamba_and_pip_variables_are_cleared(self):
        self.assertRegex(self.text, r'CONDA_\*\|MAMBA_\*\|PIP_\*\) unset "\$var"')
        self.assertIn("< <(compgen -e)", self.text)
        self.assertRegex(self.text, r"(?m)^unset PYTHONPATH PYTHONHOME")
        self.assertRegex(self.text, r"(?m)^export PIP_CONFIG_FILE=/dev/null$")

    def test_curl_never_reads_curlrc(self):
        curls = [(n, l) for n, l in code_lines(self.text) if re.search(base.CMD_POS + r"curl\s", l)]
        self.assertGreaterEqual(len(curls), 3)
        for n, line in curls:
            self.assertRegex(line, r"\bcurl -q ", f"line {n}: -q must be curl's first option")


class D1WritesStayInTheWorkDirectory(unittest.TestCase):
    """Static: micromamba's home, package cache, shard cache and every temp dir point inside the work directory."""

    def setUp(self):
        self.text = base.SCRIPT.read_bytes().decode("utf-8")

    def test_micromamba_runs_with_its_home_inside_the_work_directory(self):
        self.assertRegex(self.text, r'(?m)^MM_HOME="\$PX4_WORK/[^"]+"$')
        self.assertRegex(self.text, r'(?m)^mm\(\) \{ HOME="\$MM_HOME" "\$MM" "\$@"; \}$')
        self.assertRegex(self.text, r'HOME="\$MM_HOME" "\$MM" --version')

    def test_caches_and_temp_files_are_redirected_into_the_work_directory(self):
        for pattern in (r'^export CONDA_PKGS_DIRS="\$MAMBA_ROOT_PREFIX/pkgs"$', r'^export XDG_CACHE_HOME="\$PX4_WORK/[^"]+"$',
                        r'^export TMPDIR="\$TMP_DIR"$', r'^TMP_DIR="\$PX4_WORK/[^"]+"$', r'^export PIP_CACHE_DIR="\$PX4_WORK/[^"]+"$',
                        r'^export MAMBA_ROOT_PREFIX="\$PX4_WORK/[^"]+"$'):
            self.assertRegex(self.text, "(?m)" + pattern)


@unittest.skipUnless(base.LINUX and base.BASH and base.HOST_PLATFORM, "needs Linux bash (run inside WSL)")
class D1WorkMustNotBeHome(unittest.TestCase):
    def test_work_equal_to_home_is_refused_before_any_work(self):
        copy = ScriptCopy(self)
        for work in (str(copy.home), str(copy.home) + "/", str(copy.home / "x" / "..")):
            with self.subTest(work=work):
                proc = copy.run("--tag", "v1.17.0", "--work", work)
                self.assertNotEqual(proc.returncode, 0)
                self.assertIn("--work must be a directory inside $HOME, not $HOME itself", proc.stdout + proc.stderr)
                self.assertEqual(copy.curl_calls(), [])
                self.assertEqual(list(copy.home.iterdir()), [], "wrote into HOME before refusing")


class D3SmokeTestGuardsTheMarker(unittest.TestCase):
    """Static: the script compiles, links and runs C and C++ with the env, and only then marks the env complete."""

    def setUp(self):
        self.text = base.SCRIPT.read_bytes().decode("utf-8")

    def test_smoke_test_builds_and_runs_c_and_cpp_with_the_env_file(self):
        self.assertIn('(. "$ENV_FILE" && cd "$SMOKE_DIR" && gcc t.c -o t_c -lm && ./t_c && g++ t.cpp -o t_cpp && ./t_cpp) 2>&1',
                      self.text)
        self.assertIn('if ! smoke_out="$(smoke_test)"; then', self.text)
        self.assertIn('die "smoke test failed', self.text)
        self.assertIn("$(printf 'c 1.414214\\nc++ 1.414214')", self.text)

    def test_marker_is_cleared_before_the_checks_and_written_once_after_the_smoke_test(self):
        write = 'printf \'%s\\n\' "$WANT_MARKER" > "$MARKER"'
        self.assertEqual(self.text.count('> "$MARKER"'), 1, "the marker must be written in exactly one place")
        self.assertLess(self.text.index('rm -f "$MARKER"'), self.text.index('"$PY" -m pip check'))
        self.assertLess(self.text.index('if ! smoke_out="$(smoke_test)"; then'), self.text.index(write))


@unittest.skipUnless(base.LINUX and base.BASH and base.HOST_PLATFORM, "needs Linux bash (run inside WSL)")
class D6IncompleteEnvIsRecreated(unittest.TestCase):
    """An env is reused only with a completion marker for the same locks; otherwise the next run recreates it."""

    MARKER = ".px4-toolchain-complete"

    def setUp(self):
        self.mm = verified_micromamba()
        if self.mm is None:
            self.skipTest("needs a micromamba that matches the pin: ~/px4/bin/micromamba or PX4_TOOLCHAIN_MICROMAMBA")
        self.copy = ScriptCopy(self)
        self.copy.preinstall_micromamba(self.mm)
        # A lock micromamba rejects at once and offline: its only package is a local file that does not exist.
        self.copy.lock("v1.17.0", "conda").write_text(
            "# PX4 v1.17.0 test lock\n@EXPLICIT\nfile:///nonexistent/px4-test-pkg-1.0-0.conda#" + "0" * 32 + "\n")
        self.env = self.copy.work / "micromamba" / "envs" / "px4-v1.17.0"

    def wanted_marker(self):
        def sha(path):
            return hashlib.sha256(path.read_bytes().replace(b"\r", b"")).hexdigest()
        return (f"tag=v1.17.0 platform={base.HOST_PLATFORM} mode=locked"
                f" conda_lock_sha256={sha(self.copy.lock('v1.17.0', 'conda'))}"
                f" pip_lock_sha256={sha(self.copy.lock('v1.17.0', 'pip'))}")

    def partial_env(self, marker=None):
        (self.env / "conda-meta").mkdir(parents=True)
        (self.env / "conda-meta" / "history").write_text("==> partial install left by a failed run <==\n")
        if marker is not None:
            (self.env / self.MARKER).write_text(marker + "\n")

    def assert_recreated(self, proc, reason):
        out = proc.stdout + proc.stderr
        self.assertIn(f"recreating env px4-v1.17.0: {reason}", out)
        self.assertNotIn("keeping it", out)
        self.assertNotEqual(proc.returncode, 0, "the test lock cannot install, so the run must fail")
        self.assertFalse((self.env / self.MARKER).exists(), "a failed run left the env marked complete")

    def test_env_without_a_marker_is_recreated_not_kept(self):
        self.partial_env()
        self.assert_recreated(self.copy.run("--tag", "v1.17.0"), "it is incomplete")

    def test_env_marked_for_other_locks_is_recreated(self):
        self.partial_env(f"tag=v1.17.0 platform={base.HOST_PLATFORM} mode=locked conda_lock_sha256={'0' * 64} pip_lock_sha256={'0' * 64}")
        self.assert_recreated(self.copy.run("--tag", "v1.17.0"), "it was built from other locks or specs")

    def test_force_recreates_even_a_matching_env(self):
        self.partial_env(self.wanted_marker())
        self.assert_recreated(self.copy.run("--tag", "v1.17.0", "--force"), "--force")

    def test_matching_marker_on_a_broken_env_is_cleared_so_the_next_run_recreates_it(self):
        self.partial_env(self.wanted_marker())
        first = self.copy.run("--tag", "v1.17.0")
        out = first.stdout + first.stderr
        self.assertIn("is complete and matches this run's locks; keeping it", out)
        self.assertNotEqual(first.returncode, 0)
        self.assertIn("env python missing", out)
        self.assertFalse((self.env / self.MARKER).exists(), "the marker survived a failed check")
        self.assert_recreated(self.copy.run("--tag", "v1.17.0"), "it is incomplete")


# ---------------------------------------------------------------------------------------------------------------------
# Opt-in: real script, real network, throwaway HOME (same switch as EndToEnd in test_toolchain_static.py)
# ---------------------------------------------------------------------------------------------------------------------
@unittest.skipUnless(base.LINUX and base.BASH and os.environ.get("PX4_TOOLCHAIN_E2E") == "1",
                     "opt-in: set PX4_TOOLCHAIN_E2E=1 (Linux/WSL, about 1 GB of downloads per test)")
class FixesEndToEnd(unittest.TestCase):
    def fresh_home(self):
        parent = os.environ.get("PX4_TOOLCHAIN_E2E_DIR") or str(Path.home())
        home = Path(tempfile.mkdtemp(prefix="px4-toolchain-fixes-e2e-", dir=parent))
        self.addCleanup(shutil.rmtree, home, ignore_errors=True)
        return home

    def run_script(self, home, *args, script=base.SCRIPT, extra_env=None, timeout=900):
        env = {"HOME": str(home), "PATH": "/usr/local/bin:/usr/bin:/bin", "LANG": "C.UTF-8", "TERM": "dumb"}
        env.update(extra_env or {})
        return subprocess.run([base.BASH, str(script), *args], cwd=base.PX4_DIR, env=env, capture_output=True,
                              text=True, timeout=timeout)

    def outside(self, home, work, allowed=()):
        return sorted(str(p.relative_to(home)) for p in home.rglob("*")
                      if p != work and work not in p.parents and str(p.relative_to(home)) not in allowed)

    def test_d1_unlocked_install_writes_nothing_outside_the_work_prefix(self):
        home = self.fresh_home()
        proc = self.run_script(home, "--tag", "v1.17.0", "--unlocked")
        self.assertEqual(proc.returncode, 0, proc.stdout[-2000:] + proc.stderr[-2000:])
        self.assertEqual(self.outside(home, home / "px4"), [])
        self.assertTrue((home / "px4" / "home" / ".conda" / "environments.txt").is_file(), "registry not redirected")

    def test_d5_hostile_condarc_and_environment_are_ignored(self):
        home = self.fresh_home()
        (home / ".condarc").write_text("ssl_verify: /nonexistent/ca-bundle.pem\nchannel_alias: https://example.invalid\n")
        hostile = {"CONDA_CHANNEL_ALIAS": "https://example.invalid", "MAMBA_SSL_VERIFY": "/nonexistent/ca.pem",
                   "CONDA_PKGS_DIRS": "/nonexistent/pkgs", "PIP_INDEX_URL": "https://example.invalid/simple",
                   "PIP_REQUIRE_VIRTUALENV": "1", "PYTHONPATH": "/nonexistent"}
        proc = self.run_script(home, "--tag", "v1.17.0", extra_env=hostile)
        self.assertEqual(proc.returncode, 0, proc.stdout[-2000:] + proc.stderr[-2000:])
        self.assertEqual(self.outside(home, home / "px4", allowed=(".condarc",)), [])

    def test_d6_rerun_after_a_failed_conda_install_recreates_the_env_without_force(self):
        # Change one md5 in a copy of the lock, let install fail, then retry with the committed lock in the same --work.
        home = self.fresh_home()
        copy_dir = home / "copy"
        shutil.copytree(base.PX4_DIR, copy_dir, ignore=shutil.ignore_patterns("tests", "__pycache__"))
        lock = copy_dir / "locks" / f"px4-v1.17.0-{base.HOST_PLATFORM}.conda.txt"
        text = lock.read_bytes().decode("utf-8")
        line = next(l for l in text.split("\n") if "/ninja-" in l)
        lock.write_bytes(text.replace(line, line[:-1] + ("0" if line[-1] != "0" else "1")).encode("utf-8"))
        work = home / "w"
        bad = self.run_script(home, "--tag", "v1.17.0", "--work", str(work), script=copy_dir / "wsl_user_toolchain.sh")
        self.assertNotEqual(bad.returncode, 0)
        self.assertIn("MD5", bad.stdout + bad.stderr)
        self.assertFalse((work / "micromamba" / "envs" / "px4-v1.17.0" / ".px4-toolchain-complete").exists())
        good = self.run_script(home, "--tag", "v1.17.0", "--work", str(work))
        out = good.stdout + good.stderr
        self.assertEqual(good.returncode, 0, out[-3000:])
        self.assertNotIn("keeping it", out)
        self.assertTrue((work / "micromamba" / "envs" / "px4-v1.17.0" / ".px4-toolchain-complete").is_file())

    def test_d3_toolchain_that_cannot_link_fails_the_script(self):
        # The D2 failure itself: the v1.12.3 lock with GCC 9.4's binutils 2.36, but the glibc 2.39 sysroot of v1.17.0.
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
        proc = self.run_script(home, "--tag", "v1.12.3", "--work", str(work), script=copy_dir / "wsl_user_toolchain.sh")
        out = proc.stdout + proc.stderr
        self.assertNotEqual(proc.returncode, 0, out[-3000:])
        self.assertIn("smoke test failed", out)
        self.assertIn(".relr.dyn", out)
        self.assertFalse((work / "micromamba" / "envs" / "px4-v1.12.3" / ".px4-toolchain-complete").exists())

    def test_d3_installed_toolchains_pass_the_smoke_test(self):
        for tag in base.TAGS:
            with self.subTest(tag=tag):
                home = self.fresh_home()
                proc = self.run_script(home, "--tag", tag)
                out = proc.stdout + proc.stderr
                self.assertEqual(proc.returncode, 0, out[-3000:])
                self.assertIn("smoke test passed", out)
                self.assertIn(f"px4-{tag} marked complete", out)


if __name__ == "__main__":
    unittest.main()
