"""Tests for scripts/hardening-check.py, C34 conformance, and scripts/hardening-gate.ps1 (D00 T01 section 10)."""

from __future__ import annotations

import hashlib
import importlib.util
import json
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

SDK_ROOT = Path(__file__).resolve().parents[2]
HARDENING_CHECK = SDK_ROOT / "scripts" / "hardening-check.py"
HARDENING_GATE = SDK_ROOT / "scripts" / "hardening-gate.ps1"
ASAN_GATE = SDK_ROOT / "scripts" / "asan-gate.ps1"
CONFORMANCE_SCRIPT = SDK_ROOT / "scripts" / "conformance-check.py"
CMAKE_EXE = SDK_ROOT / "reskit" / "cmake" / "bin" / "cmake.exe"
NINJA_EXE = SDK_ROOT / "reskit" / "ninja" / "ninja.exe"
CLANGXX = SDK_ROOT / "reskit" / "llvm-mingw" / "bin" / "clang++.exe"
LLVM_RUNTIME_BIN = SDK_ROOT / "reskit" / "llvm-mingw" / "x86_64-w64-mingw32" / "bin"
READOBJ = SDK_ROOT / "reskit" / "llvm-mingw" / "bin" / "llvm-readobj.exe"

CREATIONFLAGS = subprocess.CREATE_NO_WINDOW if sys.platform == "win32" else 0


def _load_hardening_mod():
    spec = importlib.util.spec_from_file_location("hardening_check", HARDENING_CHECK)
    assert spec is not None and spec.loader is not None
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


SAMPLE_GOOD_READOBJ = """\
ImageFileHeader {
  Characteristics [ (0x22)
    IMAGE_FILE_EXECUTABLE_IMAGE (0x2)
    IMAGE_FILE_LARGE_ADDRESS_AWARE (0x20)
  ]
}
ImageOptionalHeader {
  Characteristics [ (0xC160)
    IMAGE_DLL_CHARACTERISTICS_DYNAMIC_BASE (0x40)
    IMAGE_DLL_CHARACTERISTICS_GUARD_CF (0x4000)
    IMAGE_DLL_CHARACTERISTICS_HIGH_ENTROPY_VA (0x20)
    IMAGE_DLL_CHARACTERISTICS_NX_COMPAT (0x100)
  ]
}
DebugDirectory [
  DebugEntry {
    Type: ExtendedDLLCharacteristics (0x14)
    ExtendedCharacteristics [ (0x1)
      IMAGE_DLL_CHARACTERISTICS_EX_CET_COMPAT (0x1)
    ]
  }
]
LoadConfig [
  GuardCFFunctionCount: 329
]
"""


class HardeningCheckTests(unittest.TestCase):
    def setUp(self) -> None:
        self._td = tempfile.TemporaryDirectory(prefix="resolute-hardening-test-")
        self.tmp = Path(self._td.name)

    def tearDown(self) -> None:
        self._td.cleanup()

    def test_each_required_field_fails_independently(self) -> None:
        mod = _load_hardening_mod()
        self.assertEqual(mod.check_readobj_output(SAMPLE_GOOD_READOBJ), [])
        cases = [
            ("DYNAMIC_BASE", "IMAGE_DLL_CHARACTERISTICS_DYNAMIC_BASE (0x40)", ""),
            ("HIGH_ENTROPY_VA", "IMAGE_DLL_CHARACTERISTICS_HIGH_ENTROPY_VA (0x20)", ""),
            ("NX_COMPAT", "IMAGE_DLL_CHARACTERISTICS_NX_COMPAT (0x100)", ""),
            ("GUARD_CF", "IMAGE_DLL_CHARACTERISTICS_GUARD_CF (0x4000)", ""),
            ("GuardCFFunctionCount", "GuardCFFunctionCount: 329", "GuardCFFunctionCount: 0"),
            ("EX_CET_COMPAT", "IMAGE_DLL_CHARACTERISTICS_EX_CET_COMPAT (0x1)", ""),
        ]
        for expected_name, old, new in cases:
            with self.subTest(missing=expected_name):
                mutated = SAMPLE_GOOD_READOBJ.replace(old, new)
                missing = mod.check_readobj_output(mutated)
                self.assertTrue(
                    any(expected_name in item for item in missing),
                    f"expected {expected_name!r} in {missing!r}",
                )

    def test_refusals_for_missing_exe_missing_reader_reader_error_and_non_pe(self) -> None:
        # Missing executable
        r_missing = subprocess.run(
            [sys.executable, str(HARDENING_CHECK), str(self.tmp / "does-not-exist.exe")],
            capture_output=True,
            text=True,
            creationflags=CREATIONFLAGS,
        )
        self.assertEqual(r_missing.returncode, 1)
        self.assertIn("executable not found", r_missing.stdout + r_missing.stderr)

        # Non-PE input
        non_pe = self.tmp / "not-a-pe.exe"
        non_pe.write_bytes(b"NOT_A_PE_FILE")
        r_non_pe = subprocess.run(
            [sys.executable, str(HARDENING_CHECK), str(non_pe)],
            capture_output=True,
            text=True,
            creationflags=CREATIONFLAGS,
        )
        self.assertEqual(r_non_pe.returncode, 1)
        self.assertIn("not a PE executable", r_non_pe.stdout + r_non_pe.stderr)

        # Missing reader
        fake_pe = self.tmp / "fake-pe.exe"
        fake_pe.write_bytes(b"MZ" + b"\x00" * 64)
        r_no_reader = subprocess.run(
            [sys.executable, str(HARDENING_CHECK), str(fake_pe), "--readobj", str(self.tmp / "no-readobj.exe")],
            capture_output=True,
            text=True,
            creationflags=CREATIONFLAGS,
        )
        self.assertEqual(r_no_reader.returncode, 1)
        self.assertIn("llvm-readobj executable not found", r_no_reader.stdout + r_no_reader.stderr)

        # Reader fails on truncated MZ file
        if READOBJ.is_file():
            r_fail = subprocess.run(
                [sys.executable, str(HARDENING_CHECK), str(fake_pe)],
                capture_output=True,
                text=True,
                creationflags=CREATIONFLAGS,
            )
            self.assertEqual(r_fail.returncode, 1)
            self.assertIn("llvm-readobj failed", r_fail.stdout + r_fail.stderr)

    def test_real_linked_probes_and_c34_conformance(self) -> None:
        src = self.tmp / "probe.cpp"
        src.write_text(
            "#include <cstdio>\nint helper(int x) { return x + 1; }\n"
            "int main() { int (*fn)(int) = helper; std::printf(\"%d\\n\", fn(41)); return 0; }\n",
            encoding="utf-8",
        )
        good_exe = self.tmp / "good.exe"
        bad_exe = self.tmp / "nocfg.exe"

        r_build_good = subprocess.run(
            [
                str(CLANGXX),
                "-std=c++23",
                "-O2",
                "-static",
                "-fstack-protector-strong",
                "-ftrivial-auto-var-init=zero",
                "-mguard=cf",
                "-Wl,-Xlink=-cetcompat",
                str(src),
                "-o",
                str(good_exe),
            ],
            capture_output=True,
            text=True,
            creationflags=CREATIONFLAGS,
        )
        self.assertEqual(r_build_good.returncode, 0, r_build_good.stdout + r_build_good.stderr)

        r_build_bad = subprocess.run(
            [
                str(CLANGXX),
                "-std=c++23",
                "-O2",
                "-static",
                "-Wl,-Xlink=-cetcompat",
                str(src),
                "-o",
                str(bad_exe),
            ],
            capture_output=True,
            text=True,
            creationflags=CREATIONFLAGS,
        )
        self.assertEqual(r_build_bad.returncode, 0, r_build_bad.stdout + r_build_bad.stderr)

        r_chk_good = subprocess.run(
            [sys.executable, str(HARDENING_CHECK), str(good_exe)],
            capture_output=True,
            text=True,
            creationflags=CREATIONFLAGS,
        )
        self.assertEqual(r_chk_good.returncode, 0, r_chk_good.stdout + r_chk_good.stderr)

        r_chk_bad = subprocess.run(
            [sys.executable, str(HARDENING_CHECK), str(bad_exe)],
            capture_output=True,
            text=True,
            creationflags=CREATIONFLAGS,
        )
        self.assertEqual(r_chk_bad.returncode, 1, r_chk_bad.stdout + r_chk_bad.stderr)
        self.assertIn("GUARD_CF", r_chk_bad.stdout + r_chk_bad.stderr)

        # C34 conformance check on real linked executables (positive and negative).
        consumer = self.tmp / "c34-consumer"
        (consumer / "src").mkdir(parents=True)
        (consumer / "bin").mkdir(parents=True)
        (consumer / "todo").mkdir(parents=True)
        (consumer / "src" / "main.cpp").write_text("int main() { return 0; }\n", encoding="utf-8")
        (consumer / "CMakeLists.txt").write_text(
            "cmake_minimum_required(VERSION 3.25)\nproject(DemoTool LANGUAGES CXX)\nadd_executable(DemoTool src/main.cpp)\n",
            encoding="utf-8",
        )
        (consumer / "todo" / ".tidy-baseline").write_text("count: 0\ntarget DemoTool: 0\n", encoding="utf-8")
        manifest = {
            "schema_version": 1,
            "tools": {
                "DemoTool": {
                    "target": "DemoTool",
                    "source_dir": "src",
                    "exe": "bin/DemoTool.exe",
                    "debug_exe": "bin/DemoTool.exe",
                    "dist_dir": "bin",
                    "kind": "universal",
                    "budget": 10485760,
                    "tidy_target": "DemoTool",
                    "shipped": ["bin/DemoTool.exe"],
                    "surfaces": {"about": {"present": False}, "preferences": {"present": False}},
                }
            },
        }
        (consumer / "conformance.json").write_text(json.dumps(manifest), encoding="utf-8")
        tidy_log = self.tmp / "tidy.log"
        tidy_log.write_text("", encoding="utf-8")
        tidy_res = self.tmp / "tidy.json"

        conf_spec = importlib.util.spec_from_file_location("conformance_check", CONFORMANCE_SCRIPT)
        assert conf_spec is not None and conf_spec.loader is not None
        conf_mod = importlib.util.module_from_spec(conf_spec)
        conf_spec.loader.exec_module(conf_mod)

        def _write_tidy_for(exe_bytes: bytes) -> None:
            (consumer / "bin" / "DemoTool.exe").write_bytes(exe_bytes)
            sha = hashlib.sha256(exe_bytes).hexdigest()
            base_sha = hashlib.sha256((consumer / "todo" / ".tidy-baseline").read_bytes()).hexdigest()
            log_sha = hashlib.sha256(tidy_log.read_bytes()).hexdigest()
            inp_hash = conf_mod.load_ratchet(consumer).input_manifest(consumer)
            tidy_res.write_text(
                json.dumps(
                    {
                        "count": 0,
                        "targets": {"DemoTool": 0},
                        "baseline_count": 0,
                        "baseline_targets": {"DemoTool": 0},
                        "tus": 1,
                        "inputs_sha256": inp_hash,
                        "baseline_sha256": base_sha,
                        "log_sha256": log_sha,
                        "artifacts": {"bin/DemoTool.exe": sha},
                        "build_inputs_sha256": inp_hash,
                        "build_config": "Release",
                        "build_targets": ["DemoTool"],
                        "compile_dbs": {},
                    }
                ),
                encoding="utf-8",
            )

        _write_tidy_for(good_exe.read_bytes())
        r_c34_good = subprocess.run(
            [sys.executable, str(CONFORMANCE_SCRIPT), "--root", str(consumer), "--tidy-log", str(tidy_log), "--tidy-result", str(tidy_res)],
            capture_output=True,
            text=True,
            creationflags=CREATIONFLAGS,
        )
        self.assertEqual(r_c34_good.returncode, 0, r_c34_good.stdout + r_c34_good.stderr)
        self.assertIn("C34 DemoTool: PASS", r_c34_good.stdout)

        _write_tidy_for(bad_exe.read_bytes())
        r_c34_bad = subprocess.run(
            [sys.executable, str(CONFORMANCE_SCRIPT), "--root", str(consumer), "--tidy-log", str(tidy_log), "--tidy-result", str(tidy_res)],
            capture_output=True,
            text=True,
            creationflags=CREATIONFLAGS,
        )
        self.assertNotEqual(r_c34_bad.returncode, 0, r_c34_bad.stdout + r_c34_bad.stderr)
        self.assertIn("C34 DemoTool: FAIL", r_c34_bad.stdout)
        self.assertIn("GUARD_CF", r_c34_bad.stdout + r_c34_bad.stderr)

    def test_hardening_gate_fails_independently_on_either_check(self) -> None:
        # Fake ctest that fails (exit 7) while target exe would be checked second.
        fail_ctest = self.tmp / "fail_ctest.cmd"
        fail_ctest.write_text("@echo off\r\nexit /b 7\r\n", encoding="utf-8")
        r1 = subprocess.run(
            [
                "pwsh",
                "-NoProfile",
                "-File",
                str(HARDENING_GATE),
                "-RepoRoot",
                str(SDK_ROOT),
                "-CtestExe",
                str(fail_ctest),
                "-PythonExe",
                sys.executable,
                "-TargetExe",
                str(self.tmp / "missing.exe"),
            ],
            capture_output=True,
            text=True,
            creationflags=CREATIONFLAGS,
        )
        self.assertEqual(r1.returncode, 7, r1.stdout + r1.stderr)

        # Fake ctest that passes (exit 0) while target exe is missing -> hardening-check fails (exit 1).
        pass_ctest = self.tmp / "pass_ctest.cmd"
        pass_ctest.write_text("@echo off\r\nexit /b 0\r\n", encoding="utf-8")
        r2 = subprocess.run(
            [
                "pwsh",
                "-NoProfile",
                "-File",
                str(HARDENING_GATE),
                "-RepoRoot",
                str(SDK_ROOT),
                "-CtestExe",
                str(pass_ctest),
                "-PythonExe",
                sys.executable,
                "-TargetExe",
                str(self.tmp / "missing.exe"),
            ],
            capture_output=True,
            text=True,
            creationflags=CREATIONFLAGS,
        )
        self.assertEqual(r2.returncode, 1, r2.stdout + r2.stderr)

    def test_filename_token_spoofing_refused_and_project_audit_cli_preserved(self) -> None:
        mod = _load_hardening_mod()
        # Filename containing IMAGE_DLL_CHARACTERISTICS_EX_CET_COMPAT must NOT satisfy EX_CET_COMPAT.
        spoofed = (
            "File: C:\\evil\\IMAGE_DLL_CHARACTERISTICS_EX_CET_COMPAT.exe\n"
            + SAMPLE_GOOD_READOBJ.replace("IMAGE_DLL_CHARACTERISTICS_EX_CET_COMPAT (0x1)", "")
        )
        missing = mod.check_readobj_output(spoofed)
        self.assertIn("EX_CET_COMPAT", missing)

        # Project-policy CLI (--root . --json) must remain supported.
        r_proj = subprocess.run(
            [sys.executable, str(HARDENING_CHECK), "--root", str(SDK_ROOT), "--json"],
            capture_output=True,
            text=True,
            creationflags=CREATIONFLAGS,
        )
        self.assertNotEqual(r_proj.returncode, 2, r_proj.stdout + r_proj.stderr)
        data = json.loads(r_proj.stdout)
        self.assertIn("status", data)
        self.assertIn("compile", data)
        self.assertIn("image", data)

    def test_asan_import_refused_in_readobj_parser_and_linked_binary(self) -> None:
        mod = _load_hardening_mod()
        with_asan = (
            SAMPLE_GOOD_READOBJ
            + "\nImport {\n  Name: libclang_rt.asan_dynamic-x86_64.dll\n}\n"
        )
        missing = mod.check_readobj_output(with_asan)
        self.assertTrue(
            any("libclang_rt.asan_dynamic-x86_64.dll" in item for item in missing),
            f"expected ASan import refusal in {missing!r}",
        )

        # Real linked ASan binary must be refused even when all 6 hardening flags are present.
        src = self.tmp / "asan_stub.cpp"
        src.write_text("int main() { return 0; }\n", encoding="utf-8")
        asan_exe = self.tmp / "asan_stub.exe"
        r_link = subprocess.run(
            [
                str(CLANGXX),
                "-O1",
                "-g",
                "-fsanitize=address",
                "-fno-omit-frame-pointer",
                "-mguard=cf",
                "-Wl,-Xlink=-cetcompat",
                str(src),
                "-o",
                str(asan_exe),
            ],
            capture_output=True,
            text=True,
            creationflags=CREATIONFLAGS,
            timeout=60,
        )
        self.assertEqual(r_link.returncode, 0, r_link.stdout + r_link.stderr)
        r_chk = subprocess.run(
            [sys.executable, str(HARDENING_CHECK), str(asan_exe)],
            capture_output=True,
            text=True,
            creationflags=CREATIONFLAGS,
            timeout=30,
        )
        self.assertEqual(r_chk.returncode, 1, r_chk.stdout + r_chk.stderr)
        self.assertIn("libclang_rt.asan", r_chk.stdout + r_chk.stderr)

    def test_resolute_sanitize_rejects_unsupported_value(self) -> None:
        proj = self.tmp / "sanitize_bad"
        proj.mkdir()
        (proj / "CMakeLists.txt").write_text(
            "cmake_minimum_required(VERSION 3.25)\n"
            "project(SanitizeBad LANGUAGES CXX)\n"
            f'include("{ (SDK_ROOT / "cmake" / "ResoluteHardening.cmake").as_posix() }")\n',
            encoding="utf-8",
        )
        r_cfg = subprocess.run(
            [
                str(CMAKE_EXE),
                "-S",
                str(proj),
                "-B",
                str(proj / "build"),
                "-G",
                "Ninja",
                f"-DCMAKE_MAKE_PROGRAM={NINJA_EXE.as_posix()}",
                f"-DCMAKE_CXX_COMPILER={CLANGXX.as_posix()}",
                "-DCMAKE_CXX_COMPILER_WORKS=1",
                "-DRESOLUTE_SANITIZE=thread",
            ],
            capture_output=True,
            text=True,
            creationflags=CREATIONFLAGS,
            timeout=60,
        )
        self.assertNotEqual(r_cfg.returncode, 0, r_cfg.stdout + r_cfg.stderr)
        self.assertIn("thread", r_cfg.stdout + r_cfg.stderr)

    def test_uaf_probe_positive_and_isolated_uninstrumented_negative_control(self) -> None:
        import os

        probe_src = SDK_ROOT / "tests" / "hardening" / "uaf_probe.cpp"
        probe_runner = SDK_ROOT / "tests" / "hardening" / "run_uaf_probe.cmake"

        # 1. Instrumented positive control: must exit nonzero with AddressSanitizer: heap-use-after-free.
        asan_exe = self.tmp / "uaf_probe_asan.exe"
        r_link_pos = subprocess.run(
            [
                str(CLANGXX),
                "-O1",
                "-g",
                "-fsanitize=address",
                "-fno-omit-frame-pointer",
                str(probe_src),
                "-o",
                str(asan_exe),
            ],
            capture_output=True,
            text=True,
            creationflags=CREATIONFLAGS,
            timeout=60,
        )
        self.assertEqual(r_link_pos.returncode, 0, r_link_pos.stdout + r_link_pos.stderr)
        env = os.environ.copy()
        env["PATH"] = f"{LLVM_RUNTIME_BIN};{env.get('PATH', '')}"
        r_pos = subprocess.run(
            [str(CMAKE_EXE), f"-DPROBE_EXE={asan_exe}", "-P", str(probe_runner)],
            capture_output=True,
            text=True,
            env=env,
            creationflags=CREATIONFLAGS,
            timeout=30,
        )
        self.assertEqual(r_pos.returncode, 0, r_pos.stdout + r_pos.stderr)
        self.assertIn("reported heap-use-after-free", r_pos.stdout + r_pos.stderr)

        # 2. Isolated uninstrumented negative control: must execute and fail specifically for missing ASan diagnostic.
        plain_exe = self.tmp / "uaf_probe_plain.exe"
        r_link_neg = subprocess.run(
            [str(CLANGXX), "-O1", "-g", str(probe_src), "-o", str(plain_exe)],
            capture_output=True,
            text=True,
            creationflags=CREATIONFLAGS,
            timeout=60,
        )
        self.assertEqual(r_link_neg.returncode, 0, r_link_neg.stdout + r_link_neg.stderr)
        r_neg = subprocess.run(
            [str(CMAKE_EXE), f"-DPROBE_EXE={plain_exe}", "-P", str(probe_runner)],
            capture_output=True,
            text=True,
            creationflags=CREATIONFLAGS,
            timeout=30,
        )
        self.assertNotEqual(r_neg.returncode, 0, r_neg.stdout + r_neg.stderr)
        self.assertIn("did NOT fail with 'AddressSanitizer: heap-use-after-free'", r_neg.stdout + r_neg.stderr)

    def test_asan_gate_fails_independently_on_build_and_ctest(self) -> None:
        fail_cmake = self.tmp / "fail_cmake.cmd"
        fail_cmake.write_text("@echo off\r\nexit /b 6\r\n", encoding="utf-8")
        pass_cmd = self.tmp / "pass_cmd.cmd"
        pass_cmd.write_text("@echo off\r\nexit /b 0\r\n", encoding="utf-8")
        fail_ctest = self.tmp / "fail_ctest.cmd"
        fail_ctest.write_text("@echo off\r\nexit /b 8\r\n", encoding="utf-8")

        r_cfg_fail = subprocess.run(
            [
                "pwsh", "-NoProfile", "-File", str(ASAN_GATE),
                "-RepoRoot", str(SDK_ROOT), "-NoBosun",
                "-CmakeExe", str(fail_cmake), "-CtestExe", str(pass_cmd),
            ],
            capture_output=True, text=True, creationflags=CREATIONFLAGS, timeout=30,
        )
        self.assertEqual(r_cfg_fail.returncode, 6, r_cfg_fail.stdout + r_cfg_fail.stderr)

        r_ctest_fail = subprocess.run(
            [
                "pwsh", "-NoProfile", "-File", str(ASAN_GATE),
                "-RepoRoot", str(SDK_ROOT), "-NoBosun",
                "-CmakeExe", str(pass_cmd), "-CtestExe", str(fail_ctest),
            ],
            capture_output=True, text=True, creationflags=CREATIONFLAGS, timeout=30,
        )
        self.assertEqual(r_ctest_fail.returncode, 8, r_ctest_fail.stdout + r_ctest_fail.stderr)

        r_ok = subprocess.run(
            [
                "pwsh", "-NoProfile", "-File", str(ASAN_GATE),
                "-RepoRoot", str(SDK_ROOT), "-NoBosun",
                "-CmakeExe", str(pass_cmd), "-CtestExe", str(pass_cmd),
            ],
            capture_output=True, text=True, creationflags=CREATIONFLAGS, timeout=30,
        )
        self.assertEqual(r_ok.returncode, 0, r_ok.stdout + r_ok.stderr)


if __name__ == "__main__":
    unittest.main()
