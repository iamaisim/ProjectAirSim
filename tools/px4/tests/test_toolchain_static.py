#!/usr/bin/env python3
# Copyright (C) 2026 IAMAI CONSULTING CORP
# MIT License. All rights reserved.
"""Static and fail-closed checks for tools/px4.

Default run: offline, no PX4 build, a few seconds. The bash checks need Linux (run inside WSL); the lock and
script lints run anywhere.

    python -m unittest discover -s tools/px4/tests -v

Opt-in, because they need the network:
    PX4_TOOLCHAIN_ONLINE=1   compare the pins with GitHub (micromamba digests, requirements.txt and commits at each
                             tag) and check that every conda lock URL exists.
    PX4_TOOLCHAIN_E2E=1      run the real script in a throwaway HOME (about 1 GB of downloads, 1-2 minutes) and check
                             what it writes and how it fails. PX4_TOOLCHAIN_E2E_DIR picks the parent directory
                             (default: your home directory; never /tmp, which is a RAM-backed tmpfs under WSL).

Every checker is a plain function that returns a list of problems, so the mutation tests below can prove that a
tampered lock or script is actually detected.
"""

import json
import os
import platform
import re
import shutil
import subprocess
import sys
import tempfile
import unittest
import urllib.request
from pathlib import Path

PX4_DIR = Path(__file__).resolve().parents[1]
SCRIPT = PX4_DIR / "wsl_user_toolchain.sh"
LOCK_DIR = PX4_DIR / "locks"
README = PX4_DIR / "README.md"
TAGS = ("v1.17.0", "v1.12.3")
PLATFORMS = ("linux-aarch64",)  # platforms that have locks today; add "linux-64" when its locks are committed

LINUX = sys.platform.startswith("linux")
BASH = shutil.which("bash")
MACHINE_TO_CONDA = {"aarch64": "linux-aarch64", "arm64": "linux-aarch64", "x86_64": "linux-64"}
HOST_PLATFORM = MACHINE_TO_CONDA.get(platform.machine())


# ---------------------------------------------------------------------------------------------------------------------
# Checkers (pure functions)
# ---------------------------------------------------------------------------------------------------------------------
CONDA_LINE = re.compile(
    r"^https://conda\.anaconda\.org/conda-forge/(?P<subdir>[a-z0-9-]+)/(?P<stem>[A-Za-z0-9_.+-]+)"
    r"\.(?:conda|tar\.bz2)#(?P<md5>[0-9a-f]{32})$"
)
PIP_LINE = re.compile(
    r"^(?P<name>[A-Za-z0-9][A-Za-z0-9._-]*)==(?P<ver>[A-Za-z0-9][A-Za-z0-9._+!-]*) --hash=sha256:(?P<hash>[0-9a-f]{64})$"
)


def norm(name):
    return re.sub(r"[-_.]+", "-", name).lower()


def parse_conda_lock(text, plat):
    """Return ({name: (version, build, subdir, md5)}, problems) for an explicit conda lock."""
    problems, entries, explicit = [], {}, False
    if "\r" in text:
        problems.append("contains CR characters (locks must be LF-only)")
    for n, line in enumerate(text.split("\n"), 1):
        line = line.rstrip("\r")
        if not line.strip() or line.startswith("#"):
            continue
        if line == "@EXPLICIT":
            if explicit:
                problems.append(f"line {n}: duplicate @EXPLICIT")
            explicit = True
            continue
        if not explicit:
            problems.append(f"line {n}: entry before @EXPLICIT")
            continue
        m = CONDA_LINE.match(line)
        if not m:
            problems.append(f"line {n}: not an https conda-forge URL ending in #<md5>: {line[:90]}")
            continue
        if m["subdir"] not in (plat, "noarch"):
            problems.append(f"line {n}: subdir {m['subdir']} is neither {plat} nor noarch")
        parts = m["stem"].rsplit("-", 2)
        if len(parts) != 3:
            problems.append(f"line {n}: cannot split name-version-build from {m['stem']}")
            continue
        name, version, build = parts
        if name in entries:
            problems.append(f"line {n}: duplicate package {name}")
        entries[name] = (version, build, m["subdir"], m["md5"])
    if not explicit:
        problems.append("missing @EXPLICIT")
    if not entries:
        problems.append("no packages")
    return entries, problems


def parse_pip_lock(text):
    """Return ({normalized-name: (name, version, sha256)}, problems) for a --require-hashes pip lock."""
    problems, entries = [], {}
    if "\r" in text:
        problems.append("contains CR characters (locks must be LF-only)")
    for n, line in enumerate(text.split("\n"), 1):
        line = line.rstrip("\r")
        if not line.strip() or line.startswith("#"):
            continue
        m = PIP_LINE.match(line)
        if not m:
            problems.append(f"line {n}: not 'name==version --hash=sha256:<64 hex>': {line[:90]}")
            continue
        key = norm(m["name"])
        if key in entries:
            problems.append(f"line {n}: duplicate package {m['name']}")
        entries[key] = (m["name"], m["ver"], m["hash"])
    if not entries:
        problems.append("no packages")
    return entries, problems


def script_pins(text):
    """Extract the pins from wsl_user_toolchain.sh without executing it."""
    ver = re.search(r'^MICROMAMBA_VERSION="([^"]+)"', text, re.M)
    mm = dict(re.findall(r'^\s+(linux-[a-z0-9]+)\) echo "([0-9a-f]{64})" ;;', text, re.M))
    req = dict(re.findall(r'^\s+(v\d+\.\d+\.\d+)\) echo "([0-9a-f]{64})" ;;', text, re.M))
    common = re.search(r'local common="([^"]+)"', text)
    specs = dict(re.findall(r'^\s+(v\d+\.\d+\.\d+)\) echo "([^"]*\$common[^"]*)" ;;', text, re.M))
    return {
        "micromamba_version": ver.group(1) if ver else None,
        "micromamba_sha256": mm,
        "requirements_sha256": req,
        "common": common.group(1) if common else "",
        "specs": specs,
    }


def spec_problems(entries, spec_string, plat):
    """Every pinned spec of the script (name=version) must appear in the lock at that version."""
    problems = []
    for token in spec_string.replace("$2", plat).split():
        name, _, want = token.partition("=")
        if name not in entries:
            problems.append(f"spec {token}: package {name} is not in the lock")
        elif want and not (entries[name][0] == want or entries[name][0].startswith(want + ".")):
            problems.append(f"spec {token}: lock has {name} {entries[name][0]}")
    return problems


CMD_POS = r"(?:^|[;&|(`]|\$\()\s*"


def lint_script(text):
    """Hygiene rules the task contract asks for: strict mode, no sudo, no curl|bash, pinned https downloads."""
    problems = []
    lines = text.split("\n")
    if not lines or not lines[0].startswith("#!/usr/bin/env bash"):
        problems.append("first line must be '#!/usr/bin/env bash'")
    if not re.search(r"^set -euo pipefail$", text, re.M):
        problems.append("missing 'set -euo pipefail'")
    if not re.search(r'^MICROMAMBA_VERSION="\d+(?:\.\d+)*(?:-\d+)?"', text, re.M):
        problems.append("MICROMAMBA_VERSION must be a literal version, not 'latest'")
    code = [(n, l) for n, l in enumerate(lines, 1) if not l.lstrip().startswith("#")]
    for n, l in code:
        if re.search(CMD_POS + r"(sudo|doas|su|apt-get|apt|dpkg|yum|dnf|brew|snap)\s", l):
            problems.append(f"line {n}: privileged or system package-manager command: {l.strip()[:80]}")
        if re.search(r"\|\s*(?:sudo\s+)?(?:ba|z|da)?sh\b", l) or re.search(r"\b(?:ba)?sh\s+(?:-c\s+)?[\"']?(?:<\(|\$\()\s*curl", l):
            problems.append(f"line {n}: pipes a download into a shell: {l.strip()[:80]}")
        if re.search(CMD_POS + r"eval\s", l):
            problems.append(f"line {n}: eval")
        if "http://" in l:
            problems.append(f"line {n}: plain http URL: {l.strip()[:80]}")
        if re.search(CMD_POS + r"curl\s", l):
            if "--proto '=https'" not in l:
                problems.append(f"line {n}: curl without --proto '=https': {l.strip()[:80]}")
            if not re.search(r"\s-[A-Za-z]*f[A-Za-z]*\b|--fail\b", l):
                problems.append(f"line {n}: curl without -f (HTTP errors would be saved as the payload): {l.strip()[:80]}")
        m = re.search(r"\brm\s+-[a-zA-Z]*[rR][a-zA-Z]*\s+(.*)$", l)
        if m and m.group(1).strip() != '"$ENV_PREFIX"':
            problems.append(f"line {n}: rm -r on something other than \"$ENV_PREFIX\": {l.strip()[:80]}")
        for url in re.findall(r"https://[^\s\"')]+", l):
            host = url.split("/")[2]
            pinned = "$MICROMAMBA_VERSION" in url or "$PX4_TAG" in url
            if host not in ("github.com", "raw.githubusercontent.com") or not pinned:
                problems.append(f"line {n}: download URL is not on an allowed host with a pinned ref: {url[:90]}")
    return problems


# ---------------------------------------------------------------------------------------------------------------------
# Offline tests: locks, pins, script lint
# ---------------------------------------------------------------------------------------------------------------------
def read_lock(tag, plat, kind):
    return (LOCK_DIR / f"px4-{tag}-{plat}.{kind}.txt").read_bytes().decode("utf-8")


class CommittedLocks(unittest.TestCase):
    def test_every_supported_tag_has_both_locks_for_every_platform(self):
        for tag in TAGS:
            for plat in PLATFORMS:
                for kind in ("conda", "pip"):
                    self.assertTrue((LOCK_DIR / f"px4-{tag}-{plat}.{kind}.txt").is_file(), f"missing lock {tag} {plat} {kind}")

    def test_no_stray_lock_files(self):
        known = {f"px4-{t}-{p}.{k}.txt" for t in TAGS for p in PLATFORMS for k in ("conda", "pip")}
        self.assertEqual(sorted(p.name for p in LOCK_DIR.glob("*") if p.is_file()), sorted(known))

    def test_conda_locks_are_well_formed(self):
        for tag in TAGS:
            for plat in PLATFORMS:
                entries, problems = parse_conda_lock(read_lock(tag, plat, "conda"), plat)
                self.assertEqual(problems, [], f"{tag} {plat}")
                self.assertGreater(len(entries), 30)

    def test_pip_locks_are_well_formed(self):
        for tag in TAGS:
            for plat in PLATFORMS:
                entries, problems = parse_pip_lock(read_lock(tag, plat, "pip"))
                self.assertEqual(problems, [], f"{tag} {plat}")
                self.assertGreater(len(entries), 20)

    def test_script_specs_are_in_the_conda_locks_at_those_versions(self):
        pins = script_pins(SCRIPT.read_bytes().decode("utf-8"))
        for tag in TAGS:
            self.assertIn(tag, pins["specs"], f"script has no conda_specs line for {tag}")
            spec = pins["specs"][tag].replace("$common", pins["common"])
            for plat in PLATFORMS:
                entries, _ = parse_conda_lock(read_lock(tag, plat, "conda"), plat)
                self.assertEqual(spec_problems(entries, spec, plat), [], f"{tag} {plat}")

    def test_lock_does_not_pair_old_binutils_with_a_new_glibc_sysroot(self):
        # Known failure (task 031 attempt 1): binutils < 2.38 cannot read the .relr.dyn sections of a glibc >= 2.36
        # sysroot, so the first link fails: "libc.so.6: unknown type [0x13] section `.relr.dyn'".
        def ver(v):
            return tuple(int(x) for x in re.findall(r"\d+", v)[:2])
        for tag in TAGS:
            for plat in PLATFORMS:
                entries, _ = parse_conda_lock(read_lock(tag, plat, "conda"), plat)
                binutils, sysroot = entries["binutils"][0], entries[f"sysroot_{plat}"][0]
                self.assertFalse(ver(binutils) < (2, 38) and ver(sysroot) >= (2, 36),
                                 f"{tag} {plat}: binutils {binutils} with glibc sysroot {sysroot} cannot link (.relr.dyn)")

    def test_pip_lock_python_matches_conda_lock_python(self):
        for tag in TAGS:
            for plat in PLATFORMS:
                entries, _ = parse_conda_lock(read_lock(tag, plat, "conda"), plat)
                header = read_lock(tag, plat, "pip").split("\n", 1)[0]
                m = re.search(r"python (\d+\.\d+\.\d+)\)", header)
                self.assertIsNotNone(m, f"{tag}: pip lock header does not name the Python it was resolved with")
                self.assertEqual(entries["python"][0], m.group(1), f"{tag} {plat}: pip lock was resolved on another Python than the conda lock installs")

    def test_pip_lock_does_not_replace_conda_packages(self):
        # pip --no-deps would silently swap a conda-installed build for a PyPI one if the names overlapped
        for tag in TAGS:
            for plat in PLATFORMS:
                conda, _ = parse_conda_lock(read_lock(tag, plat, "conda"), plat)
                pip, _ = parse_pip_lock(read_lock(tag, plat, "pip"))
                overlap = sorted({norm(n) for n in conda} & set(pip))
                self.assertEqual(overlap, [], f"{tag} {plat}: in both the conda and the pip lock")

    def test_lock_headers_name_their_tag_and_platform(self):
        for tag in TAGS:
            for plat in PLATFORMS:
                for kind in ("conda", "pip"):
                    head = read_lock(tag, plat, kind).split("\n", 1)[0]
                    self.assertIn(tag, head, f"{tag} {plat} {kind}")
                    if kind == "conda":
                        self.assertIn(plat, head)

    def test_readme_pinned_versions_match_the_locks(self):
        readme = README.read_bytes().decode("utf-8")
        for tag in TAGS:
            rows = [l for l in readme.split("\n") if l.startswith(f"| {tag}")]
            self.assertEqual(len(rows), 1, f"README 'Pinned versions' table has no single row for {tag}")
            entries, _ = parse_conda_lock(read_lock(tag, "linux-aarch64", "conda"), "linux-aarch64")
            want = {
                "GCC": entries["gcc"][0],
                "glibc sysroot": entries["sysroot_linux-aarch64"][0],
                "Python": entries["python"][0],
                "CMake": entries["cmake"][0],
                "Ninja": entries["ninja"][0],
            }
            for label, version in want.items():
                self.assertIn(f"{label} {version}", rows[0], f"README row for {tag} disagrees with the lock on {label}")


class CheckersDetectTampering(unittest.TestCase):
    """Mutation tests: each checker must flag a deliberately broken input (otherwise the checks above prove nothing)."""

    def setUp(self):
        self.conda = read_lock("v1.17.0", "linux-aarch64", "conda")
        self.pip = read_lock("v1.17.0", "linux-aarch64", "pip")
        self.script = SCRIPT.read_bytes().decode("utf-8")

    def conda_problems(self, text):
        return parse_conda_lock(text, "linux-aarch64")[1]

    def pip_problems(self, text):
        return parse_pip_lock(text)[1]

    def first_conda(self):
        return next(l for l in self.conda.split("\n") if l.startswith("https://"))

    def first_pip(self):
        return next(l for l in self.pip.split("\n") if "==" in l and not l.startswith("#"))

    def test_conda_http_url(self):
        l = self.first_conda()
        self.assertTrue(self.conda_problems(self.conda.replace(l, l.replace("https://", "http://", 1))))

    def test_conda_missing_md5(self):
        l = self.first_conda()
        self.assertTrue(self.conda_problems(self.conda.replace(l, l.split("#")[0])))

    def test_conda_short_md5(self):
        l = self.first_conda()
        self.assertTrue(self.conda_problems(self.conda.replace(l, l[:-1])))

    def test_conda_other_channel(self):
        l = self.first_conda()
        self.assertTrue(self.conda_problems(self.conda.replace(l, l.replace("/conda-forge/", "/some-other-channel/"))))

    def test_conda_other_host(self):
        l = self.first_conda()
        self.assertTrue(self.conda_problems(self.conda.replace(l, l.replace("conda.anaconda.org", "example.com"))))

    def test_conda_wrong_platform_subdir(self):
        l = self.first_conda()
        self.assertTrue(self.conda_problems(self.conda.replace(l, l.replace("/linux-aarch64/", "/linux-64/"))))

    def test_conda_duplicate_package(self):
        self.assertTrue(self.conda_problems(self.conda + self.first_conda() + "\n"))

    def test_conda_missing_explicit_marker(self):
        self.assertTrue(self.conda_problems(self.conda.replace("@EXPLICIT\n", "")))

    def test_conda_crlf(self):
        self.assertTrue(self.conda_problems(self.conda.replace("\n", "\r\n")))

    def test_conda_spec_version_drift_is_flagged(self):
        entries, _ = parse_conda_lock(self.conda, "linux-aarch64")
        self.assertTrue(spec_problems(entries, "gcc=13.2.0", "linux-aarch64"))
        self.assertTrue(spec_problems(entries, "no-such-package=1", "linux-aarch64"))

    def test_pip_missing_hash(self):
        l = self.first_pip()
        self.assertTrue(self.pip_problems(self.pip.replace(l, l.split(" --hash")[0])))

    def test_pip_short_hash(self):
        l = self.first_pip()
        self.assertTrue(self.pip_problems(self.pip.replace(l, l[:-1])))

    def test_pip_unpinned_requirement(self):
        l = self.first_pip()
        self.assertTrue(self.pip_problems(self.pip.replace(l, l.replace("==", ">=", 1))))

    def test_pip_options_and_urls_are_refused(self):
        for extra in ("--index-url https://example.com/simple", "--extra-index-url https://example.com/simple", "-e .",
                      "https://example.com/x-1.0-py3-none-any.whl", "foo @ https://example.com/foo.whl"):
            self.assertTrue(self.pip_problems(self.pip + extra + "\n"), extra)

    def test_pip_duplicate_package_in_other_spelling(self):
        self.assertTrue(self.pip_problems(self.pip + "typing-extensions==4.16.0 --hash=sha256:" + "0" * 64 + "\n"))

    def test_pip_crlf(self):
        self.assertTrue(self.pip_problems(self.pip.replace("\n", "\r\n")))

    def test_script_lint_flags_each_forbidden_construct(self):
        base = self.script
        mutants = {
            "sudo": base + "\nsudo apt-get install -y gcc\n",
            "curl | bash": base + "\ncurl -fsSL --proto '=https' https://github.com/x | bash\n",
            "bash -c $(curl)": base + '\nbash -c "$(curl -fsSL --proto \'=https\' https://github.com/x)"\n',
            "plain http": base + "\ncurl -fsSL --proto '=https' http://example.com/x -o /dev/null\n",
            "curl without -f": base + "\ncurl -sSL --proto '=https' https://github.com/mamba-org/$MICROMAMBA_VERSION -o x\n",
            "curl without --proto": base + "\ncurl -fsSL https://github.com/mamba-org/$MICROMAMBA_VERSION -o x\n",
            "unpinned url": base + "\ncurl -fsSL --proto '=https' https://github.com/mamba-org/micromamba-releases/releases/latest/download/x -o x\n",
            "other host": base + "\ncurl -fsSL --proto '=https' https://example.com/$PX4_TAG/x -o x\n",
            "eval": base + "\neval \"$X\"\n",
            "rm -rf home": base + '\nrm -rf "$HOME"\n',
            "no strict mode": base.replace("set -euo pipefail", "set -e"),
            "latest micromamba": base.replace('MICROMAMBA_VERSION="2.9.0-0"', 'MICROMAMBA_VERSION="latest"'),
            "wrong shebang": base.replace("#!/usr/bin/env bash", "#!/bin/sh", 1),
        }
        for label, text in mutants.items():
            self.assertTrue(lint_script(text), f"lint missed: {label}")


class ScriptLint(unittest.TestCase):
    def setUp(self):
        self.text = SCRIPT.read_bytes().decode("utf-8")

    def test_script_passes_the_lint(self):
        self.assertEqual(lint_script(self.text), [])

    def test_script_and_locks_are_lf_only_bytes(self):
        for p in [SCRIPT, *LOCK_DIR.glob("*.txt")]:
            self.assertNotIn(b"\r", p.read_bytes(), f"{p.name} has CR bytes")

    def test_micromamba_pins_are_sha256_for_both_platforms(self):
        pins = script_pins(self.text)
        self.assertEqual(sorted(pins["micromamba_sha256"]), ["linux-64", "linux-aarch64"])
        self.assertEqual(sorted(pins["requirements_sha256"]), sorted(TAGS))
        self.assertEqual(len(set(pins["micromamba_sha256"].values())), 2, "both platforms pin the same digest")

    @unittest.skipUnless(shutil.which("git"), "git not available")
    def test_gitattributes_keep_script_and_locks_lf(self):
        probe = subprocess.run(["git", "rev-parse", "--git-dir"], cwd=PX4_DIR, capture_output=True, text=True)
        if probe.returncode != 0:  # e.g. a Windows worktree whose .git file holds a C:/ path, seen from WSL git
            self.skipTest("not a git checkout this git can use: " + probe.stderr.strip()[:100])
        paths = [str(SCRIPT.relative_to(PX4_DIR))] + [str(p.relative_to(PX4_DIR)) for p in LOCK_DIR.glob("*.txt")]
        out = subprocess.run(["git", "check-attr", "eol", "--"] + paths, cwd=PX4_DIR, capture_output=True, text=True)
        self.assertEqual(out.returncode, 0, out.stderr)
        for line in out.stdout.strip().split("\n"):
            self.assertTrue(line.endswith("eol: lf"), f"not forced to LF by .gitattributes: {line}")

    @unittest.skipUnless(LINUX and BASH, "needs Linux bash (run inside WSL)")
    def test_bash_parses_the_script(self):
        out = subprocess.run([BASH, "-n", str(SCRIPT)], capture_output=True, text=True)
        self.assertEqual(out.returncode, 0, out.stderr)


# ---------------------------------------------------------------------------------------------------------------------
# Behaviour tests with a stub curl: nothing touches the network, HOME is a temp dir
# ---------------------------------------------------------------------------------------------------------------------
CURL_STUB = r"""#!/bin/bash
echo "$*" >> "$STUB_LOG"
out=""; url=""
while [ $# -gt 0 ]; do
  case "$1" in
    -o) out="$2"; shift 2 ;;
    http://*|https://*) url="$1"; shift ;;
    *) shift ;;
  esac
done
case "$STUB_MODE" in
  fail) exit 22 ;;
  junk|sidecar_mismatch)
    case "$url" in
      *.sha256)
        if [ "$STUB_MODE" = sidecar_mismatch ]; then printf '%064d  micromamba\n' 0 > "$out"
        else printf '%s  micromamba\n' "$STUB_GOOD_SHA" > "$out"; fi ;;
      *) printf 'this is not micromamba\n' > "$out" ;;
    esac ;;
  *) exit 99 ;;
esac
"""


@unittest.skipUnless(LINUX and BASH and HOST_PLATFORM, "needs Linux bash on a platform the script supports (run inside WSL)")
class ScriptBehaviour(unittest.TestCase):
    def setUp(self):
        self.tmp = Path(tempfile.mkdtemp(prefix="px4toolchain-test-"))
        self.addCleanup(shutil.rmtree, self.tmp, ignore_errors=True)
        self.home = self.tmp / "home"
        self.home.mkdir()
        stub_dir = self.tmp / "bin"
        stub_dir.mkdir()
        (stub_dir / "curl").write_text(CURL_STUB, newline="\n")
        (stub_dir / "curl").chmod(0o755)
        self.stub_dir = stub_dir
        self.curl_log = self.tmp / "curl.log"
        self.good_sha = script_pins(SCRIPT.read_bytes().decode("utf-8"))["micromamba_sha256"][HOST_PLATFORM]

    def run_script(self, *args, mode="fail", script=SCRIPT):
        env = {
            "HOME": str(self.home), "PATH": f"{self.stub_dir}:/usr/local/bin:/usr/bin:/bin", "LANG": "C",
            "STUB_LOG": str(self.curl_log), "STUB_MODE": mode, "STUB_GOOD_SHA": self.good_sha,
        }
        return subprocess.run([BASH, str(script), *args], cwd=self.tmp, env=env, capture_output=True, text=True, timeout=120)

    def curl_calls(self):
        return self.curl_log.read_text().splitlines() if self.curl_log.exists() else []

    def assert_refused_before_any_work(self, proc, needle):
        self.assertNotEqual(proc.returncode, 0, proc.stdout + proc.stderr)
        self.assertIn(needle, proc.stdout + proc.stderr)
        self.assertEqual(self.curl_calls(), [], "script reached the network before refusing")
        self.assertEqual(list(self.home.iterdir()), [], "script wrote into HOME before refusing")

    # -- argument guards ------------------------------------------------------------------------------------------
    def test_unknown_tag_is_refused(self):
        for tag in ("v9.9.9", "1.17.0", "v1.17.0-rc1", "main", "../x", ""):
            with self.subTest(tag=tag):
                self.assert_refused_before_any_work(self.run_script("--tag", tag), "")

    def test_unknown_tag_message_names_the_supported_tags(self):
        proc = self.run_script("--tag", "v9.9.9")
        self.assert_refused_before_any_work(proc, "unsupported tag v9.9.9 (supported: v1.17.0, v1.12.3)")

    def test_missing_option_value_is_refused(self):
        self.assert_refused_before_any_work(self.run_script("--tag"), "--tag needs a value")
        self.assert_refused_before_any_work(self.run_script("--work"), "--work needs a value")

    def test_unknown_argument_is_refused(self):
        self.assert_refused_before_any_work(self.run_script("--frobnicate"), "unknown argument: --frobnicate")

    def test_work_outside_home_is_refused(self):
        outside = self.tmp / "outside"
        for work in (str(outside), "/", "/tmp/px4-te-should-not-exist", "/mnt/c/px4-te-should-not-exist", "relative-dir",
                     str(self.home / ".." / "escape")):
            with self.subTest(work=work):
                self.assert_refused_before_any_work(self.run_script("--work", work), "--work must be")
        self.assertFalse(outside.exists())

    def test_work_that_is_a_symlink_out_of_home_is_refused(self):
        target = self.tmp / "elsewhere"
        target.mkdir()
        (self.home / "link").symlink_to(target)
        proc = self.run_script("--work", str(self.home / "link" / "px4"))
        self.assertNotEqual(proc.returncode, 0)
        self.assertIn("--work must be", proc.stdout + proc.stderr)
        self.assertEqual(list(target.iterdir()), [], "wrote through the symlink")
        self.assertEqual(self.curl_calls(), [])

    def test_help_prints_usage_and_exits_zero(self):
        proc = self.run_script("--help")
        self.assertEqual(proc.returncode, 0, proc.stderr)
        self.assertIn("--tag", proc.stdout)
        self.assertIn("--work", proc.stdout)
        self.assertEqual(list(self.home.iterdir()), [])

    # -- fail-closed on the micromamba download ------------------------------------------------------------------
    def work(self):
        return self.home / "px4"

    def test_download_failure_stops_the_script_and_installs_nothing(self):
        proc = self.run_script("--tag", "v1.17.0", mode="fail")
        self.assertNotEqual(proc.returncode, 0)
        self.assertFalse((self.work() / "bin" / "micromamba").exists())
        calls = self.curl_calls()
        self.assertEqual(len(calls), 1, calls)
        self.assertIn(f"https://github.com/mamba-org/micromamba-releases/releases/download/2.9.0-0/micromamba-{HOST_PLATFORM}", calls[0])
        self.assertIn("--proto =https", calls[0].replace("'", ""))

    def test_corrupted_binary_with_matching_sidecar_is_rejected_and_not_installed(self):
        proc = self.run_script("--tag", "v1.17.0", mode="junk")
        self.assertNotEqual(proc.returncode, 0, proc.stdout)
        self.assertIn("micromamba checksum mismatch", proc.stdout + proc.stderr)
        self.assertFalse((self.work() / "bin" / "micromamba").exists(), "a binary that fails its pin was installed")
        envs = self.work() / "micromamba" / "envs"
        self.assertFalse(envs.exists() and any(envs.iterdir()))

    def test_sidecar_that_differs_from_the_pin_is_rejected(self):
        proc = self.run_script("--tag", "v1.17.0", mode="sidecar_mismatch")
        self.assertNotEqual(proc.returncode, 0)
        self.assertIn("publisher sidecar", proc.stdout + proc.stderr)
        self.assertFalse((self.work() / "bin" / "micromamba").exists())

    def test_tampered_pin_in_a_copy_of_the_script_is_rejected(self):
        copy_dir = self.tmp / "copy"
        shutil.copytree(PX4_DIR, copy_dir, ignore=shutil.ignore_patterns("tests", "__pycache__"))
        script = copy_dir / "wsl_user_toolchain.sh"
        text = script.read_bytes().decode("utf-8")
        self.assertIn(self.good_sha, text)
        flipped = ("0" if self.good_sha[0] != "0" else "1") + self.good_sha[1:]
        script.write_bytes(text.replace(self.good_sha, flipped).encode("utf-8"))
        proc = self.run_script("--tag", "v1.17.0", mode="junk", script=script)  # the sidecar serves the real digest
        self.assertNotEqual(proc.returncode, 0)
        self.assertIn("differs from pinned", proc.stdout + proc.stderr)
        self.assertFalse((self.work() / "bin" / "micromamba").exists())

    def test_an_existing_binary_that_fails_the_pin_is_never_executed(self):
        marker = self.tmp / "EXECUTED"
        mm = self.work() / "bin" / "micromamba"
        mm.parent.mkdir(parents=True)
        mm.write_text(f"#!/bin/sh\ntouch {marker}\necho 2.9.0\n", newline="\n")
        mm.chmod(0o755)
        proc = self.run_script("--tag", "v1.17.0", mode="fail")
        self.assertNotEqual(proc.returncode, 0)
        self.assertFalse(marker.exists(), "the script ran a micromamba that does not match its pin")
        self.assertEqual(len(self.curl_calls()), 1, "it should have tried to download the pinned binary instead")


# ---------------------------------------------------------------------------------------------------------------------
# Opt-in: online pin checks
# ---------------------------------------------------------------------------------------------------------------------
def http_get(url, timeout=60):
    req = urllib.request.Request(url, headers={"User-Agent": "px4-toolchain-tests"})
    with urllib.request.urlopen(req, timeout=timeout) as r:
        return r.read()


@unittest.skipUnless(os.environ.get("PX4_TOOLCHAIN_ONLINE") == "1", "opt-in: set PX4_TOOLCHAIN_ONLINE=1 (needs GitHub and conda.anaconda.org)")
class OnlinePins(unittest.TestCase):
    def setUp(self):
        self.pins = script_pins(SCRIPT.read_bytes().decode("utf-8"))

    def test_micromamba_pins_equal_the_published_asset_digests(self):
        rel = json.loads(http_get(f"https://api.github.com/repos/mamba-org/micromamba-releases/releases/tags/{self.pins['micromamba_version']}"))
        digests = {a["name"]: (a.get("digest") or "").replace("sha256:", "") for a in rel["assets"]}
        for plat, pin in self.pins["micromamba_sha256"].items():
            self.assertEqual(digests.get(f"micromamba-{plat}"), pin, plat)

    def test_micromamba_pins_equal_the_publisher_sidecars(self):
        base = f"https://github.com/mamba-org/micromamba-releases/releases/download/{self.pins['micromamba_version']}"
        for plat, pin in self.pins["micromamba_sha256"].items():
            sidecar = http_get(f"{base}/micromamba-{plat}.sha256").decode().strip().split()[0]
            self.assertEqual(sidecar, pin, plat)

    def test_requirements_sha256_pins_equal_the_files_at_the_tags(self):
        import hashlib
        for tag, pin in self.pins["requirements_sha256"].items():
            data = http_get(f"https://raw.githubusercontent.com/PX4/PX4-Autopilot/{tag}/Tools/setup/requirements.txt")
            self.assertEqual(hashlib.sha256(data).hexdigest(), pin, tag)

    def test_pip_locks_cover_every_requirement_at_the_tags(self):
        for tag in TAGS:
            reqs = http_get(f"https://raw.githubusercontent.com/PX4/PX4-Autopilot/{tag}/Tools/setup/requirements.txt").decode()
            names = {norm(re.split(r"[<>=!~;\[ ]", l.strip(), maxsplit=1)[0]) for l in reqs.split("\n") if l.strip() and not l.startswith(("#", "-"))}
            for plat in PLATFORMS:
                pip, _ = parse_pip_lock(read_lock(tag, plat, "pip"))
                conda, _ = parse_conda_lock(read_lock(tag, plat, "conda"), plat)
                covered = set(pip) | {norm(n) for n in conda}
                self.assertEqual(sorted(names - covered), [], f"{tag} {plat}: requirements.txt names with no pin in either lock")

    def test_readme_commits_are_the_peeled_tag_commits(self):
        readme = README.read_bytes().decode("utf-8")
        for tag in TAGS:
            row = next(l for l in readme.split("\n") if l.startswith(f"| {tag}"))
            commit = re.search(r"`([0-9a-f]{40})`", row).group(1)
            # cwd outside any repo: a Windows worktree seen from WSL has a .git file git cannot read, and ls-remote would fail on it.
            # The glob (not the exact name) makes ls-remote list the peeled "^{}" line as well.
            out = subprocess.run(["git", "ls-remote", "--tags", "https://github.com/PX4/PX4-Autopilot.git", f"refs/tags/{tag}*"],
                                 cwd=tempfile.gettempdir(), capture_output=True, text=True, timeout=120)
            self.assertEqual(out.returncode, 0, out.stderr)
            peeled = [l.split()[0] for l in out.stdout.strip().split("\n") if l.endswith(f"refs/tags/{tag}^{{}}")]
            self.assertEqual(peeled, [commit], tag)

    def test_every_conda_lock_url_exists(self):
        for tag in TAGS:
            for plat in PLATFORMS:
                for line in read_lock(tag, plat, "conda").split("\n"):
                    if line.startswith("https://"):
                        url = line.split("#")[0]
                        req = urllib.request.Request(url, method="HEAD", headers={"User-Agent": "px4-toolchain-tests"})
                        with urllib.request.urlopen(req, timeout=60) as r:
                            self.assertEqual(r.status, 200, url)


# ---------------------------------------------------------------------------------------------------------------------
# Opt-in: end to end (real script, real network, throwaway HOME)
# ---------------------------------------------------------------------------------------------------------------------
@unittest.skipUnless(LINUX and BASH and os.environ.get("PX4_TOOLCHAIN_E2E") == "1",
                     "opt-in: set PX4_TOOLCHAIN_E2E=1 (Linux/WSL, about 1 GB of downloads)")
class EndToEnd(unittest.TestCase):
    def fresh_home(self):
        parent = os.environ.get("PX4_TOOLCHAIN_E2E_DIR") or str(Path.home())
        home = Path(tempfile.mkdtemp(prefix="px4-toolchain-e2e-", dir=parent))
        self.addCleanup(shutil.rmtree, home, ignore_errors=True)
        return home

    def run_script(self, home, *args, script=SCRIPT, timeout=900):
        env = {"HOME": str(home), "PATH": "/usr/local/bin:/usr/bin:/bin", "LANG": "C.UTF-8", "TERM": "dumb"}
        return subprocess.run([BASH, str(script), *args], cwd=PX4_DIR, env=env, capture_output=True, text=True, timeout=timeout)

    def test_lock_install_writes_nothing_outside_the_work_prefix(self):
        home = self.fresh_home()
        proc = self.run_script(home, "--tag", "v1.17.0")
        self.assertEqual(proc.returncode, 0, proc.stdout[-2000:] + proc.stderr[-2000:])
        work = home / "px4"
        outside = sorted(str(p.relative_to(home)) for p in home.rglob("*") if p != work and work not in p.parents)
        self.assertEqual(outside, [], "README: 'Everything goes under ~/px4; deleting that directory removes all of it'")

    def link_smoke_test(self, tag):
        """Install the toolchain for `tag` from the committed locks, then compile and link a C++ program with it."""
        home = self.fresh_home()
        proc = self.run_script(home, "--tag", tag)
        self.assertEqual(proc.returncode, 0, proc.stdout[-2000:] + proc.stderr[-2000:])
        src = home / "t.cpp"
        src.write_text('#include <cmath>\n#include <cstdio>\nint main() { std::printf("%f\\n", std::sqrt(2.0)); return 0; }\n')
        cmd = f'. "{home}/px4/env-{tag}.sh" && cd "{home}" && g++ t.cpp -o t && ./t'
        out = subprocess.run([BASH, "-c", cmd], env={"HOME": str(home), "PATH": "/usr/bin:/bin"}, capture_output=True, text=True)
        self.assertEqual(out.returncode, 0, f"{tag}: the installed toolchain cannot link a C++ program:\n" + out.stderr[-1500:])
        self.assertIn("1.414214", out.stdout)

    def test_toolchain_from_locks_links_a_program_v1_17_0(self):
        self.link_smoke_test("v1.17.0")

    def test_toolchain_from_locks_links_a_program_v1_12_3(self):
        self.link_smoke_test("v1.12.3")

    def test_tampered_pip_hash_is_refused(self):
        home = self.fresh_home()
        copy_dir = home / "copy"
        shutil.copytree(PX4_DIR, copy_dir, ignore=shutil.ignore_patterns("tests", "__pycache__"))
        lock = copy_dir / "locks" / "px4-v1.17.0-linux-aarch64.pip.txt"
        text = lock.read_bytes().decode("utf-8")
        line = next(l for l in text.split("\n") if l.startswith("attrs=="))
        flipped = line[:-1] + ("0" if line[-1] != "0" else "1")
        lock.write_bytes(text.replace(line, flipped).encode("utf-8"))
        proc = self.run_script(home, "--tag", "v1.17.0", "--work", str(home / "w"), script=copy_dir / "wsl_user_toolchain.sh")
        self.assertNotEqual(proc.returncode, 0)
        self.assertIn("DO NOT MATCH THE HASHES", proc.stdout + proc.stderr)


if __name__ == "__main__":
    unittest.main()
