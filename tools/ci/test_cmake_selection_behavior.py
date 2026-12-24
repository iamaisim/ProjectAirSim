"""Behavioural checks of the dependency selection in the root CMakeLists.txt (task 036 verification).

test_cmake_dependency_selection.py pins the *text* of CMakeLists.txt. These tests run the real selection,
CUDA/TensorRT gating and ELF-machine blocks in CMake script mode (``cmake -P``) for each platform, with the same
conditions the root file uses, so a change that keeps the text but alters what a platform builds is caught
(for example a CPU-only flag set on the x86_64 branch, or an ELF check that is never reached).

They need a ``cmake`` executable (PATH, or the CMAKE environment variable), no compiler and no network. The blocks
are cut out of CMakeLists.txt between fixed anchors, so a restructuring of the file fails loudly here.
"""

import os
import re
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

CMAKE_TEXT = (Path(__file__).resolve().parents[2] / "CMakeLists.txt").read_text(encoding="utf-8")

ORT = "https://github.com/microsoft/onnxruntime/releases/download/v1.12.1/"
EXPECTED = {
    # name: (UNIX, APPLE, WIN32, CMAKE_SYSTEM_PROCESSOR, url, hash, cpu_only, cuda_and_tensorrt_defined)
    "linux-aarch64": ("ON", "OFF", "OFF", "aarch64", ORT + "onnxruntime-linux-aarch64-1.12.1.tgz",
                      "SHA256=638e2ec3122a8deac4808670be51e607c5aaacbb662d54ede77bffa0a239d300", True, False),
    "linux-arm64": ("ON", "OFF", "OFF", "arm64", ORT + "onnxruntime-linux-aarch64-1.12.1.tgz",
                    "SHA256=638e2ec3122a8deac4808670be51e607c5aaacbb662d54ede77bffa0a239d300", True, False),
    "linux-x86_64": ("ON", "OFF", "OFF", "x86_64", ORT + "onnxruntime-linux-x64-gpu-1.12.1.tgz",
                     "MD5=27adfa51648d2713608f35c3c6957a4f", False, True),
    "windows-amd64": ("OFF", "OFF", "ON", "AMD64", ORT + "onnxruntime-win-x64-gpu-1.12.1.zip",
                      "MD5=dd6d6ba7aaaa58dd9ef8528dfcb822d2", False, True),
    "macos-arm64": ("ON", "ON", "OFF", "arm64", ORT + "onnxruntime-osx-universal2-1.12.1.tgz",
                    "SHA256=3dbea8861d40eb8bf0d0549c7d149cda26447e4cfee7e3f475918b15bbc446d4", False, False),
    "macos-x86_64": ("ON", "ON", "OFF", "x86_64", ORT + "onnxruntime-osx-universal2-1.12.1.tgz",
                     "SHA256=3dbea8861d40eb8bf0d0549c7d149cda26447e4cfee7e3f475918b15bbc446d4", False, False),
}

STUBS = """\
function(ExternalProject_Add)
endfunction()
function(ExternalProject_Add_Step)
endfunction()
macro(add_definitions)
  list(APPEND TE_DEFS ${ARGN})
endmacro()
set(TE_DEFS "")
"""


def cut(start_anchor, end_anchor):
    start = CMAKE_TEXT.index(start_anchor)
    end = CMAKE_TEXT.index(end_anchor, start)
    return CMAKE_TEXT[start:end]


def selection_block():
    return cut("if(APPLE)\n    set(onnx_url https://github.com/microsoft/onnxruntime", "FetchContent_Declare(\n    onnxruntime")


def gating_block():
    match = re.search(r"if\(NOT APPLE[^\n]*\)\n\s+add_definitions\(-DUSE_CUDA\)\n\s+add_definitions\(-DUSE_TENSORRT\)\n\s+endif\(\)",
                      CMAKE_TEXT)
    if match is None:
        raise AssertionError("the USE_CUDA / USE_TENSORRT block was not found in CMakeLists.txt")
    return match.group(0)


def elf_block():
    return cut('if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(aarch64|arm64)$")\n        set(ONNX_EXPECTED_ELF_MACHINE',
               "    if(PROJECTAIRSIM_USE_UE_TOOLCHAIN)\n        function(projectairsim_resolve_ue_runtime_library")


def find_cmake():
    candidates = [os.environ.get("CMAKE"), shutil.which("cmake")]
    for candidate in candidates:
        if candidate and Path(candidate).exists():
            return candidate
    return None


CMAKE_EXE = find_cmake()


def elf_header(machine):
    """First 20 bytes of a little-endian 64-bit ELF shared object with e_machine = machine."""
    return bytes([0x7F, 0x45, 0x4C, 0x46, 2, 1, 1, 0]) + bytes(8) + (3).to_bytes(2, "little") + machine.to_bytes(2, "little")


@unittest.skipUnless(CMAKE_EXE, "needs a cmake executable (PATH or the CMAKE environment variable)")
class SelectionBehaviourTests(unittest.TestCase):
    def run_script(self, text):
        with tempfile.TemporaryDirectory() as directory:
            script = Path(directory) / "probe.cmake"
            script.write_text(text, encoding="utf-8", newline="\n")
            done = subprocess.run([CMAKE_EXE, "-P", str(script)], capture_output=True, text=True, check=False)
        return done.returncode, done.stdout + done.stderr

    def evaluate(self, unix, apple, win32, processor):
        text = (STUBS + f'set(UNIX {unix})\nset(APPLE {apple})\nset(WIN32 {win32})\nset(CMAKE_SYSTEM_PROCESSOR "{processor}")\n'
                + selection_block() + "\n" + gating_block()
                + '\nmessage("TE_RESULT|url=${onnx_url}|hash=${onnx_hash}|cpu_only=${ONNX_CPU_ONLY}|defs=${TE_DEFS}")\n')
        code, output = self.run_script(text)
        self.assertEqual(code, 0, output)
        match = re.search(r"TE_RESULT\|url=(.*?)\|hash=(.*?)\|cpu_only=(.*?)\|defs=(.*)", output)
        self.assertIsNotNone(match, output)
        return match.groups()

    def test_every_platform_selects_its_archive_and_gets_the_right_defines(self):
        for name, (unix, apple, win32, processor, url, hash_, cpu_only, gpu) in EXPECTED.items():
            with self.subTest(platform=name):
                got_url, got_hash, got_cpu, got_defs = self.evaluate(unix, apple, win32, processor)
                self.assertEqual(got_url, url)
                self.assertEqual(got_hash, hash_)
                self.assertEqual(got_cpu.upper() in ("ON", "TRUE", "1"), cpu_only, f"ONNX_CPU_ONLY={got_cpu!r}")
                defs = got_defs.split(";") if got_defs else []
                if gpu:
                    self.assertEqual(defs, ["-DUSE_CUDA", "-DUSE_TENSORRT"])
                else:
                    self.assertEqual(defs, [], "the GPU-only definitions leaked into a CPU or macOS build")

    def check_elf(self, processor, machine, present=True):
        with tempfile.TemporaryDirectory() as directory:
            library = Path(directory) / "libonnxruntime.so"
            if present:
                library.write_bytes(elf_header(machine))
            text = (f'set(CMAKE_SYSTEM_PROCESSOR "{processor}")\nset(CMAKE_BINARY_DIR "{Path(directory).as_posix()}")\n'
                    f'set(ONNXRUNTIME_LIBRARY "{library.as_posix()}")\n' + elf_block()
                    + '\nmessage("TE_RESULT|elf-check-passed")\n')
            return self.run_script(text)

    def test_elf_check_accepts_the_matching_architecture(self):
        for processor, machine in (("aarch64", 0xB7), ("arm64", 0xB7), ("x86_64", 0x3E)):
            with self.subTest(processor=processor):
                code, output = self.check_elf(processor, machine)
                self.assertEqual(code, 0, output)
                self.assertIn("TE_RESULT|elf-check-passed", output)

    def test_elf_check_rejects_a_package_from_the_other_architecture(self):
        for processor, machine, seen, expected in (("aarch64", 0x3E, "0x3e00", "0xb700"), ("arm64", 0x3E, "0x3e00", "0xb700"),
                                                   ("x86_64", 0xB7, "0xb700", "0x3e00")):
            with self.subTest(processor=processor):
                code, output = self.check_elf(processor, machine)
                self.assertNotEqual(code, 0, "a package of the wrong architecture was accepted")
                text = " ".join(output.split())   # CMake wraps long error messages at about 80 columns
                self.assertIn(f"ELF machine {seen}", text)
                self.assertIn(f"expected {expected}", text)

    def test_elf_check_fails_when_the_library_is_missing(self):
        code, output = self.check_elf("aarch64", 0xB7, present=False)
        self.assertNotEqual(code, 0)
        self.assertIn("ONNX Runtime library not found", output)

    def test_elf_check_is_skipped_for_other_processors(self):
        code, output = self.check_elf("riscv64", 0xF3, present=False)   # as before the change: no check at all
        self.assertEqual(code, 0, output)


if __name__ == "__main__":
    unittest.main()
