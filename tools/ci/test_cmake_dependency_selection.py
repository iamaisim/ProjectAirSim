"""Static checks of the dependency selection in the root CMakeLists.txt (task 036).

They need no CMake, compiler or network. They pin what the aarch64 changes added and what they must not have
changed: the ONNX Runtime archive of every other platform, and the CUDA and TensorRT definitions.
"""

import re
import unittest
from pathlib import Path

CMAKE = (Path(__file__).resolve().parents[2] / "CMakeLists.txt").read_text(encoding="utf-8")


def onnx_selection_block():
    """The text from the platform split of the ONNX Runtime URL up to the FetchContent declaration."""
    start = CMAKE.index("set(onnx_url https://github.com/microsoft/onnxruntime/releases/download/v1.12.1/onnxruntime-osx")
    end = CMAKE.index("FetchContent_Declare(\n    onnxruntime")
    return CMAKE[start:end]


class OnnxRuntimeSelectionTests(unittest.TestCase):
    def test_aarch64_linux_gets_the_cpu_package_with_a_sha256(self):
        block = onnx_selection_block()
        match = re.search(
            r'if\(CMAKE_SYSTEM_PROCESSOR MATCHES "\^\(aarch64\|arm64\)\$"\)(.*?)\n    else\(\)', block, re.S)
        self.assertIsNotNone(match, "no aarch64 branch in the ONNX Runtime selection")
        branch = match.group(1)
        self.assertIn("onnxruntime-linux-aarch64-1.12.1.tgz", branch)
        self.assertIn("SHA256=638e2ec3122a8deac4808670be51e607c5aaacbb662d54ede77bffa0a239d300", branch)
        self.assertIn("set(ONNX_CPU_ONLY ON)", branch)

    def test_other_platforms_keep_their_archives_and_hashes(self):
        block = onnx_selection_block()
        # Linux x86_64 (the else branch of the architecture split), Windows and macOS are unchanged.
        self.assertIn("onnxruntime-linux-x64-gpu-1.12.1.tgz)\n        set(onnx_hash MD5=27adfa51648d2713608f35c3c6957a4f)", block)
        self.assertIn("onnxruntime-win-x64-gpu-1.12.1.zip)\n    set(onnx_hash MD5=dd6d6ba7aaaa58dd9ef8528dfcb822d2)", block)
        self.assertIn("onnxruntime-osx-universal2-1.12.1.tgz)\n    set(onnx_hash SHA256=3dbea8861d40eb8bf0d0549c7d149cda26447e4cfee7e3f475918b15bbc446d4)", block)

    def test_cpu_only_is_set_nowhere_but_the_aarch64_branch(self):
        self.assertEqual(len(re.findall(r"set\(ONNX_CPU_ONLY ON\)", CMAKE)), 1)

    def test_cuda_and_tensorrt_need_the_gpu_package(self):
        self.assertRegex(
            CMAKE,
            r"if\(NOT APPLE AND NOT ONNX_CPU_ONLY\)\s+add_definitions\(-DUSE_CUDA\)\s+add_definitions\(-DUSE_TENSORRT\)\s+endif\(\)")
        self.assertEqual(CMAKE.count("add_definitions(-DUSE_CUDA)"), 1)

    def test_configure_time_architecture_check(self):
        self.assertIn('set(ONNX_EXPECTED_ELF_MACHINE "b700")', CMAKE)   # EM_AARCH64 0xB7, little endian
        self.assertIn('set(ONNX_EXPECTED_ELF_MACHINE "3e00")', CMAKE)   # EM_X86_64 0x3E, little endian
        self.assertIn('file(READ "${ONNXRUNTIME_LIBRARY}" ONNX_ELF_HEADER HEX LIMIT 20)', CMAKE)
        self.assertIn("string(SUBSTRING \"${ONNX_ELF_HEADER}\" 36 4 ONNX_ELF_MACHINE)", CMAKE)  # byte offset 18
        self.assertRegex(CMAKE, r"if\(NOT ONNX_ELF_MACHINE STREQUAL ONNX_EXPECTED_ELF_MACHINE\)\s+message\(FATAL_ERROR")


class OpenSslLibdirTests(unittest.TestCase):
    def test_every_configure_command_pins_lib64(self):
        commands = re.findall(r"<SOURCE_DIR>/Configure[^\n]*\n(?:\s+--[^\n]*\n)+\s+no-tests no-shared no-module", CMAKE)
        self.assertEqual(len(commands), 2, "expected the UE-toolchain and the system-toolchain Configure commands")
        for command in commands:
            self.assertIn("--libdir=lib64", command)
            self.assertIn("--prefix=${CMAKE_BINARY_DIR}/_deps/openssl-install", command)

    def test_the_expected_install_directory_is_lib64(self):
        self.assertIn("set(OPENSSL_LIB_DIR ${CMAKE_BINARY_DIR}/_deps/openssl-install/lib64)", CMAKE)


if __name__ == "__main__":
    unittest.main()
