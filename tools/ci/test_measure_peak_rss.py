"""Tests for measure_peak_rss.py. The tool reads /proc, so they run on Linux (WSL) only."""

import json
import os
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

TOOL = Path(__file__).resolve().parent / "measure_peak_rss.py"


@unittest.skipUnless(sys.platform.startswith("linux"), "measure_peak_rss.py reads /proc and runs on Linux only")
class MeasurePeakRssTests(unittest.TestCase):
    def run_tool(self, *args):
        with tempfile.TemporaryDirectory() as directory:
            out = Path(directory) / "result.json"
            completed = subprocess.run(
                [sys.executable, str(TOOL), "--interval", "0.1", "--json", str(out), *args],
                capture_output=True, text=True, check=False)
            data = json.loads(out.read_text(encoding="utf-8")) if out.exists() else None
        return completed, data

    def test_exit_status_is_propagated(self):
        completed, data = self.run_tool("--", sys.executable, "-c", "import sys; sys.exit(7)")
        self.assertEqual(completed.returncode, 7)
        self.assertEqual(data["returncode"], 7)

    def test_single_process_peak_covers_a_known_allocation(self):
        # Touch 96 MiB so that it is resident, hold it briefly, then exit.
        code = "import time; b = bytearray(96 * 1024 * 1024); b[::4096] = b'x' * len(b[::4096]); time.sleep(0.5)"
        completed, data = self.run_tool("--", sys.executable, "-c", code)
        self.assertEqual(completed.returncode, 0, completed.stderr)
        self.assertGreaterEqual(data["peak_single_rss_mib"], 90)
        self.assertLess(data["peak_single_rss_mib"], 400)
        self.assertGreaterEqual(data["peak_tree_rss_mib"], 90)
        self.assertGreater(data["wall_seconds"], 0.4)
        self.assertIn("peak_single_rss=", completed.stderr)

    def test_descendants_are_counted_in_the_tree_total(self):
        # The parent stays small; each of two grandchildren holds 64 MiB at the same time.
        child = ("import subprocess, sys; "
                 "code = 'import time; b = bytearray(64*1024*1024); b[::4096] = b\"x\"*len(b[::4096]); time.sleep(1.0)'; "
                 "ps = [subprocess.Popen([sys.executable, '-c', code]) for _ in range(2)]; "
                 "[p.wait() for p in ps]")
        completed, data = self.run_tool("--", sys.executable, "-c", child)
        self.assertEqual(completed.returncode, 0, completed.stderr)
        self.assertGreaterEqual(data["peak_tree_rss_mib"], 120)
        self.assertLess(data["peak_single_rss_mib"], 120)

    def test_missing_command_is_a_usage_error(self):
        completed = subprocess.run([sys.executable, str(TOOL)], capture_output=True, text=True, check=False)
        self.assertEqual(completed.returncode, 2)
        self.assertIn("no command given", completed.stderr)

    def test_label_appears_in_the_summary(self):
        completed, data = self.run_tool("--label", "demo", "--", sys.executable, "-c", "pass")
        self.assertIn("[measure] demo:", completed.stderr)
        self.assertEqual(data["label"], "demo")


if __name__ == "__main__":
    unittest.main()
