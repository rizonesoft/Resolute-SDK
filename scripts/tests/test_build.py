"""Regression tests for scripts/build.ps1 and companion bootstrap recovery (D00 T01 s2)."""

import contextlib
import ctypes
import ctypes.wintypes as wintypes
import functools
import hashlib
import http.server
import json
import os
import pathlib
import re
import shutil
import socket
import subprocess
import sys
import threading
import time
import unittest
import zipfile

try:
    from scripts.tests.test_cmake_policies import (
        CLANG_EXE,
        CREATE_NO_WINDOW,
        ROOT,
        _create_junction,
        _create_kill_on_close_job,
        _kernel32,
        _remove_junction,
        _run,
        _tempdir,
    )
except ImportError:
    from test_cmake_policies import (
        CLANG_EXE,
        CREATE_NO_WINDOW,
        ROOT,
        _create_junction,
        _create_kill_on_close_job,
        _kernel32,
        _remove_junction,
        _run,
        _tempdir,
    )

BUILD_SCRIPT = ROOT / "scripts" / "build.ps1"
BOOTSTRAP_SCRIPT = ROOT / "scripts" / "bootstrap.ps1"
RESKIT = ROOT / "reskit"
SCCACHE_EXE = RESKIT / "sccache" / "sccache.exe"
TOOLCHAIN_JSON = ROOT / "toolchain.json"

FIXTURE_CMAKELISTS = """cmake_minimum_required(VERSION 3.25)
project(FixtureSDK LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
add_library(ResoluteUI_static STATIC src/ui.cpp)
set_target_properties(ResoluteUI_static PROPERTIES
    ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/sdk/resolute-ui"
)
add_library(Lucide_static STATIC src/lucide.cpp)
set_target_properties(Lucide_static PROPERTIES
    ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/sdk/lucide"
)
"""

if sys.platform == "win32":
    _GENERIC_READ = 0x80000000
    _GENERIC_WRITE = 0x40000000
    _OPEN_EXISTING = 3
    _FILE_ATTRIBUTE_NORMAL = 0x80
    _INVALID_HANDLE_VALUE = wintypes.HANDLE(-1).value
    _kernel32.CreateFileW.argtypes = [
        wintypes.LPCWSTR,
        wintypes.DWORD,
        wintypes.DWORD,
        wintypes.LPVOID,
        wintypes.DWORD,
        wintypes.DWORD,
        wintypes.HANDLE,
    ]
    _kernel32.CreateFileW.restype = wintypes.HANDLE


@contextlib.contextmanager
def _exclusive_win32_lock(path):
    """Hold an exclusive (dwShareMode=0) Win32 handle on `path` so readers and deletions fail."""
    handle = _kernel32.CreateFileW(
        str(path),
        _GENERIC_READ | _GENERIC_WRITE,
        0,
        None,
        _OPEN_EXISTING,
        _FILE_ATTRIBUTE_NORMAL,
        None,
    )
    if handle == _INVALID_HANDLE_VALUE or not handle:
        raise OSError(ctypes.get_last_error(), f"CreateFileW failed for {path}")
    try:
        yield handle
    finally:
        _kernel32.CloseHandle(handle)


@contextlib.contextmanager
def _isolated_sccache_env(cache_dir, base_env=None):
    """Start and own a foreground sccache server in a kill-on-close Job Object.

    Teardown terminates only this test's owned job/process and never sends
    --stop-server to an unrelated process.
    """
    cache_dir.mkdir(parents=True, exist_ok=True)
    proc = None
    job = None
    cli_env = None
    for _ in range(6):
        with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as sock:
            sock.bind(("127.0.0.1", 0))
            port = sock.getsockname()[1]

        srv_env = dict(os.environ if base_env is None else base_env)
        srv_env["SCCACHE_START_SERVER"] = "1"
        srv_env["SCCACHE_NO_DAEMON"] = "1"
        srv_env["SCCACHE_SERVER_PORT"] = str(port)
        srv_env["SCCACHE_DIR"] = str(cache_dir)

        cand_cli_env = dict(os.environ if base_env is None else base_env)
        cand_cli_env.pop("SCCACHE_START_SERVER", None)
        cand_cli_env.pop("SCCACHE_NO_DAEMON", None)
        cand_cli_env["SCCACHE_SERVER_PORT"] = str(port)

        cand_job = _create_kill_on_close_job()
        cand_proc = subprocess.Popen(
            [str(SCCACHE_EXE)],
            env=srv_env,
            cwd=ROOT,
            stdin=subprocess.DEVNULL,
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
            creationflags=CREATE_NO_WINDOW,
        )
        if not _kernel32.AssignProcessToJobObject(cand_job, int(cand_proc._handle)):
            cand_proc.kill()
            cand_proc.wait(timeout=5)
            _kernel32.CloseHandle(cand_job)
            raise OSError(ctypes.get_last_error(), "AssignProcessToJobObject failed for sccache")

        ready = False
        deadline = time.monotonic() + 5.0
        while time.monotonic() < deadline:
            if cand_proc.poll() is not None:
                break
            probe = _run([str(SCCACHE_EXE), "--show-stats"], env=cand_cli_env, cwd=ROOT, timeout=5)
            if probe.returncode == 0 and cand_proc.poll() is None:
                ready = True
                break
            time.sleep(0.1)

        if ready:
            proc = cand_proc
            job = cand_job
            cli_env = cand_cli_env
            break

        _kernel32.TerminateJobObject(cand_job, 1)
        _kernel32.CloseHandle(cand_job)
        cand_proc.wait(timeout=5)

    if proc is None or cli_env is None:
        raise AssertionError("failed to start isolated foreground sccache server")

    try:
        yield cli_env
    finally:
        _kernel32.TerminateJobObject(job, 0)
        _kernel32.CloseHandle(job)
        try:
            proc.wait(timeout=5)
        except subprocess.TimeoutExpired:
            proc.kill()
            proc.wait(timeout=5)


def _run_build(args, *, env=None, cwd=ROOT, timeout=240):
    cmd = ["pwsh", "-NoLogo", "-NoProfile", "-File", str(BUILD_SCRIPT), *args]
    return _run(cmd, env=env, cwd=cwd, timeout=timeout)


def _read_cache_var(cache_path, var_name):
    prefix = f"{var_name}:"
    for line in cache_path.read_text(encoding="utf-8", errors="replace").splitlines():
        if line.startswith(prefix) and "=" in line:
            return line.split("=", 1)[1].strip()
    return None


def _extract_console_excerpt_and_log(output_text, log_name):
    """Return (excerpt_lines, full_log_path) parsed from build.ps1 failure output."""
    start_marker = f"  --- last 25 lines of {log_name}.log ---"
    end_prefix = "  --- full log: "
    lines = output_text.splitlines()
    start_idx = None
    end_idx = None
    log_path = None
    for idx, line in enumerate(lines):
        if line == start_marker:
            start_idx = idx
        elif start_idx is not None and line.startswith(end_prefix):
            end_idx = idx
            log_path = pathlib.Path(line[len(end_prefix):].strip())
            break
    if start_idx is None or end_idx is None or log_path is None:
        raise AssertionError(f"could not find excerpt delimiters for {log_name}.log in:\n{output_text}")
    raw_excerpt = lines[start_idx + 1 : end_idx]
    excerpt = [ln[2:] if ln.startswith("  ") else ln for ln in raw_excerpt]
    return excerpt, log_path


def _compile_stub_exe(src_text, out_exe):
    src_path = out_exe.with_suffix(".c")
    src_path.write_text(src_text, encoding="utf-8")
    res = _run([str(CLANG_EXE), "-O2", "-s", str(src_path), "-o", str(out_exe)], timeout=60)
    if res.returncode != 0:
        raise AssertionError(f"failed to compile stub {out_exe}: {res.stdout}\n{res.stderr}")
    src_path.unlink()


def _write_fixture_repo(repo_dir):
    """Create a fast self-contained two-target SDK fixture with junctioned pinned reskit/."""
    shutil.copy2(TOOLCHAIN_JSON, repo_dir / "toolchain.json")
    shutil.copy2(ROOT / "CMakePresets.json", repo_dir / "CMakePresets.json")
    (repo_dir / "CMakeLists.txt").write_text(FIXTURE_CMAKELISTS, encoding="utf-8")
    src_dir = repo_dir / "src"
    src_dir.mkdir(parents=True, exist_ok=True)
    (src_dir / "ui.cpp").write_text("int rui_stub() { return 1; }\n", encoding="utf-8")
    (src_dir / "lucide.cpp").write_text("int lucide_stub() { return 2; }\n", encoding="utf-8")
    _create_junction(repo_dir / "reskit", RESKIT)


def _cleanup_junctions(repo_dir, names):
    for name in names:
        p = repo_dir / name
        if p.exists():
            _remove_junction(p)


class _QuietHandler(http.server.SimpleHTTPRequestHandler):
    def log_message(self, format, *args):
        pass


class BuildScriptTests(unittest.TestCase):
    def setUp(self):
        self.assertEqual(sys.platform, "win32", "Resolute-SDK build.ps1 tests require Windows")
        self.assertTrue(BUILD_SCRIPT.is_file(), f"missing {BUILD_SCRIPT}")
        self.assertTrue(BOOTSTRAP_SCRIPT.is_file(), f"missing {BOOTSTRAP_SCRIPT}")
        self.assertTrue(CLANG_EXE.is_file(), f"missing pinned clang at {CLANG_EXE}")

    def test_invalid_config_rejected_before_touching_build(self):
        with _tempdir() as td:
            repo = td / "repo"
            logs = td / "logs"
            repo.mkdir()
            stale_cache = repo / "build" / "debug" / "CMakeCache.txt"
            stale_cache.parent.mkdir(parents=True)
            stale_cache.write_text("CMAKE_HOME_DIRECTORY:INTERNAL=C:/some/other/checkout\n", encoding="utf-8")

            res = _run_build(["-RepoRoot", str(repo), "-LogDir", str(logs), "-Config", "Bogus"])
            combined = res.stdout + "\n" + res.stderr
            self.assertNotEqual(res.returncode, 0, f"expected nonzero exit for -Config Bogus:\n{combined}")
            self.assertIn("Debug", combined)
            self.assertIn("Release", combined)
            self.assertTrue(stale_cache.is_file(), "invalid -Config must not touch build/ trees")

    def test_logdir_inside_checkout_refused(self):
        with _tempdir() as td:
            repo = td / "repo"
            repo.mkdir()
            stale_cache = repo / "build" / "debug" / "CMakeCache.txt"
            stale_cache.parent.mkdir(parents=True)
            stale_cache.write_text("CMAKE_HOME_DIRECTORY:INTERNAL=C:/some/other/checkout\n", encoding="utf-8")

            # 1. Relative -LogDir resolved from caller CWD = repo root.
            rel_res = _run_build(["-RepoRoot", str(repo), "-LogDir", r"build\logs", "-Config", "Debug"], cwd=repo)
            self.assertNotEqual(rel_res.returncode, 0)
            self.assertIn("inside the checkout", rel_res.stdout + rel_res.stderr)
            self.assertFalse((repo / "build" / "logs").exists())
            self.assertTrue(stale_cache.is_file())

            # 2. Absolute -LogDir inside checkout.
            abs_res = _run_build(["-RepoRoot", str(repo), "-LogDir", str(repo / "my-logs"), "-Config", "Debug"])
            self.assertNotEqual(abs_res.returncode, 0)
            self.assertIn("inside the checkout", abs_res.stdout + abs_res.stderr)
            self.assertFalse((repo / "my-logs").exists())

            # 3. External junction pointing into checkout.
            in_repo_target = repo / "secret-log-target"
            in_repo_target.mkdir()
            ext_junc = td / "ext-log-link"
            _create_junction(ext_junc, in_repo_target)
            try:
                junc_res = _run_build(["-RepoRoot", str(repo), "-LogDir", str(ext_junc / "sub"), "-Config", "Debug"])
                self.assertNotEqual(junc_res.returncode, 0)
                self.assertIn("inside the checkout", junc_res.stdout + junc_res.stderr)
                self.assertFalse((in_repo_target / "sub").exists())
            finally:
                _remove_junction(ext_junc)

    def test_reset_moved_trees_enforces_toolchain_check(self):
        with _tempdir() as td:
            repo = td / "repo"
            logs = td / "logs"
            repo.mkdir()
            shutil.copy2(TOOLCHAIN_JSON, repo / "toolchain.json")
            stale_cache = repo / "build" / "debug" / "CMakeCache.txt"
            stale_cache.parent.mkdir(parents=True)
            stale_cache.write_text("CMAKE_HOME_DIRECTORY:INTERNAL=C:/moved/checkout\n", encoding="utf-8")

            res = _run_build(["-RepoRoot", str(repo), "-LogDir", str(logs), "-ResetMovedTrees"])
            combined = res.stdout + "\n" + res.stderr
            self.assertEqual(res.returncode, 1, f"-ResetMovedTrees must enforce Assert-Toolchain:\n{combined}")
            self.assertIn(r"reskit\cmake\bin\cmake.exe", combined)
            self.assertIn("pwsh scripts/bootstrap.ps1", combined)
            self.assertTrue(stale_cache.is_file(), "stale tree must survive when Assert-Toolchain fails")

            absent_res = _run_build(["-RepoRoot", str(td / "does-not-exist"), "-LogDir", str(logs), "-ResetMovedTrees"])
            self.assertEqual(absent_res.returncode, 1, "absent -RepoRoot with -ResetMovedTrees must exit 1")

    def test_assert_toolchain_missing_tools_and_path_fallback_rejected(self):
        with _tempdir() as td:
            repo = td / "repo"
            logs = td / "logs"
            path_bin = td / "path-only-bin"
            repo.mkdir()
            path_bin.mkdir()
            shutil.copy2(TOOLCHAIN_JSON, repo / "toolchain.json")

            (repo / "reskit").mkdir()
            _create_junction(repo / "reskit" / "cmake", RESKIT / "cmake")
            _create_junction(repo / "reskit" / "python", RESKIT / "python")
            try:
                shutil.copy2(RESKIT / "ninja" / "ninja.exe", path_bin / "ninja.exe")

                stale_cache = repo / "build" / "debug" / "CMakeCache.txt"
                stale_cache.parent.mkdir(parents=True)
                stale_cache.write_text("CMAKE_HOME_DIRECTORY:INTERNAL=C:/moved/checkout\n", encoding="utf-8")

                env = os.environ.copy()
                env["PATH"] = str(path_bin) + os.pathsep + env.get("PATH", "")
                res = _run_build(["-RepoRoot", str(repo), "-LogDir", str(logs), "-Config", "Debug"], env=env)
                combined = res.stdout + "\n" + res.stderr

                self.assertEqual(res.returncode, 1, f"expected exit 1:\n{combined}")
                for expected_rel in (
                    r"reskit\ninja\ninja.exe",
                    r"reskit\llvm-mingw\bin\clang.exe",
                    r"reskit\llvm-mingw\bin\clang++.exe",
                    r"reskit\llvm-mingw\bin\llvm-windres.exe",
                    r"reskit\sccache\sccache.exe",
                ):
                    self.assertIn(expected_rel, combined, f"missing {expected_rel} in:\n{combined}")
                self.assertIn("pwsh scripts/bootstrap.ps1", combined)
                self.assertTrue(stale_cache.is_file(), "Assert-Toolchain failure must happen before cleanup")
            finally:
                _cleanup_junctions(repo / "reskit", ("cmake", "python"))

    def test_assert_toolchain_incomplete_manifest_refused(self):
        with _tempdir() as td:
            repo = td / "repo"
            logs = td / "logs"
            repo.mkdir()

            manifest = json.loads(TOOLCHAIN_JSON.read_text(encoding="utf-8"))
            manifest["components"] = [c for c in manifest["components"] if c["name"] != "cmake"]
            (repo / "toolchain.json").write_text(json.dumps(manifest, indent=2), encoding="utf-8")

            reskit_dir = repo / "reskit"
            reskit_dir.mkdir()
            for name in ("ninja", "llvm-mingw", "python", "sccache"):
                _create_junction(reskit_dir / name, RESKIT / name)
            try:
                # 1. Off-pin local cmake.exe present, but cmake omitted from toolchain.json.
                cmake_bin = reskit_dir / "cmake" / "bin"
                cmake_bin.mkdir(parents=True)
                _compile_stub_exe(
                    '#include <stdio.h>\nint main(void){ puts("cmake version 9.9.9"); return 0; }\n',
                    cmake_bin / "cmake.exe",
                )

                stale_cache = repo / "build" / "debug" / "CMakeCache.txt"
                stale_cache.parent.mkdir(parents=True)
                stale_cache.write_text("CMAKE_HOME_DIRECTORY:INTERNAL=C:/moved/checkout\n", encoding="utf-8")

                res = _run_build(["-RepoRoot", str(repo), "-LogDir", str(logs), "-Config", "Debug"])
                combined = res.stdout + "\n" + res.stderr

                self.assertEqual(res.returncode, 1, f"incomplete manifest must fail:\n{combined}")
                self.assertIn("missing required component 'cmake'", combined)
                self.assertTrue(stale_cache.is_file(), "incomplete manifest refusal must happen before cleanup")

                # 2. Empty (0-byte) toolchain.json must fail even when all 5 tools exist.
                (repo / "toolchain.json").write_text("", encoding="utf-8")
                empty_res = _run_build(["-RepoRoot", str(repo), "-LogDir", str(logs), "-ResetMovedTrees"])
                empty_out = empty_res.stdout + "\n" + empty_res.stderr
                self.assertEqual(empty_res.returncode, 1, f"empty toolchain.json must fail:\n{empty_out}")
                self.assertIn("toolchain.json is empty", empty_out)
                self.assertTrue(stale_cache.is_file(), "empty manifest refusal must happen before cleanup")

                # 2b. One-element JSON array wrapping a valid manifest must fail (ConvertFrom-Json -NoEnumerate).
                wrapped_manifest = [json.loads(TOOLCHAIN_JSON.read_text(encoding="utf-8"))]
                (repo / "toolchain.json").write_text(json.dumps(wrapped_manifest, indent=2), encoding="utf-8")
                arr_res = _run_build(["-RepoRoot", str(repo), "-LogDir", str(logs), "-ResetMovedTrees"])
                arr_out = arr_res.stdout + "\n" + arr_res.stderr
                self.assertEqual(arr_res.returncode, 1, f"array-wrapped toolchain.json must fail:\n{arr_out}")
                self.assertIn("must be a JSON object", arr_out)
                self.assertTrue(stale_cache.is_file(), "array manifest refusal must happen before cleanup")

                # 3. Additional 6th manifest component must also be pin-checked.
                full_manifest = json.loads(TOOLCHAIN_JSON.read_text(encoding="utf-8"))
                full_manifest["components"].append(
                    {
                        "name": "extra-tool",
                        "version": "1.2.3",
                        "dir": "extra-tool",
                        "probe": "extra.exe",
                        "versionArgs": ["--version"],
                        "versionMatch": "extra ([0-9.]+)",
                        "reportsOwnVersion": True,
                    }
                )
                (repo / "toolchain.json").write_text(json.dumps(full_manifest, indent=2), encoding="utf-8")
                extra_dir = reskit_dir / "extra-tool"
                extra_dir.mkdir(parents=True)
                _compile_stub_exe(
                    '#include <stdio.h>\nint main(void){ puts("extra 0.0.1"); return 0; }\n',
                    extra_dir / "extra.exe",
                )
                extra_res = _run_build(["-RepoRoot", str(repo), "-LogDir", str(logs), "-ResetMovedTrees"])
                extra_out = extra_res.stdout + "\n" + extra_res.stderr
                self.assertEqual(extra_res.returncode, 1, f"off-pin 6th component must fail:\n{extra_out}")
                self.assertIn("extra-tool", extra_out)
                self.assertIn("0.0.1", extra_out)
                self.assertTrue(stale_cache.is_file(), "extra-component off-pin refusal must happen before cleanup")
            finally:
                _cleanup_junctions(reskit_dir, ("ninja", "llvm-mingw", "python", "sccache"))

    def test_assert_toolchain_off_pin_version_and_stamp_rejected(self):
        with _tempdir() as td:
            repo = td / "repo"
            logs = td / "logs"
            repo.mkdir()
            shutil.copy2(TOOLCHAIN_JSON, repo / "toolchain.json")

            reskit_dir = repo / "reskit"
            reskit_dir.mkdir()
            _create_junction(reskit_dir / "ninja", RESKIT / "ninja")
            _create_junction(reskit_dir / "python", RESKIT / "python")
            _create_junction(reskit_dir / "sccache", RESKIT / "sccache")
            try:
                cmake_bin = reskit_dir / "cmake" / "bin"
                cmake_bin.mkdir(parents=True)
                _compile_stub_exe(
                    '#include <stdio.h>\nint main(void){ puts("cmake version 9.9.9"); return 0; }\n',
                    cmake_bin / "cmake.exe",
                )

                llvm_bin = reskit_dir / "llvm-mingw" / "bin"
                llvm_bin.mkdir(parents=True)
                _compile_stub_exe(
                    '#include <stdio.h>\nint main(void){ puts("clang version 23.1.1"); return 0; }\n',
                    llvm_bin / "clang.exe",
                )
                shutil.copy2(llvm_bin / "clang.exe", llvm_bin / "clang++.exe")
                shutil.copy2(llvm_bin / "clang.exe", llvm_bin / "llvm-windres.exe")
                (reskit_dir / "llvm-mingw" / ".pinned-version").write_text("20200101\n", encoding="utf-8")

                stale_cache = repo / "build" / "debug" / "CMakeCache.txt"
                stale_cache.parent.mkdir(parents=True)
                stale_cache.write_text("CMAKE_HOME_DIRECTORY:INTERNAL=C:/moved/checkout\n", encoding="utf-8")

                res = _run_build(["-RepoRoot", str(repo), "-LogDir", str(logs), "-Config", "Debug"])
                combined = res.stdout + "\n" + res.stderr

                self.assertEqual(res.returncode, 1, f"expected exit 1:\n{combined}")
                self.assertIn("cmake", combined)
                self.assertIn("9.9.9", combined)
                self.assertIn("llvm-mingw", combined)
                self.assertIn("20200101", combined)
                self.assertIn("pwsh scripts/bootstrap.ps1 -Replace", combined)
                self.assertTrue(stale_cache.is_file(), "off-pin refusal must happen before cleanup")
            finally:
                _cleanup_junctions(reskit_dir, ("ninja", "python", "sccache"))

    def test_assert_toolchain_locked_stamp_aggregates_later_missing_component(self):
        with _tempdir() as td:
            repo = td / "repo"
            logs = td / "logs"
            repo.mkdir()
            shutil.copy2(TOOLCHAIN_JSON, repo / "toolchain.json")

            reskit_dir = repo / "reskit"
            reskit_dir.mkdir()
            # Keep cmake, ninja, python pinned; omit sccache completely; lock llvm-mingw/.pinned-version.
            _create_junction(reskit_dir / "cmake", RESKIT / "cmake")
            _create_junction(reskit_dir / "ninja", RESKIT / "ninja")
            _create_junction(reskit_dir / "python", RESKIT / "python")
            try:
                llvm_bin = reskit_dir / "llvm-mingw" / "bin"
                llvm_bin.mkdir(parents=True)
                _compile_stub_exe(
                    '#include <stdio.h>\nint main(void){ puts("clang version 23.1.1"); return 0; }\n',
                    llvm_bin / "clang.exe",
                )
                shutil.copy2(llvm_bin / "clang.exe", llvm_bin / "clang++.exe")
                shutil.copy2(llvm_bin / "clang.exe", llvm_bin / "llvm-windres.exe")
                stamp = reskit_dir / "llvm-mingw" / ".pinned-version"
                stamp.write_text("20260908", encoding="utf-8")

                with _exclusive_win32_lock(stamp):
                    res = _run_build(["-RepoRoot", str(repo), "-LogDir", str(logs), "-Config", "Debug"])
                combined = res.stdout + "\n" + res.stderr

                self.assertEqual(res.returncode, 1, f"locked stamp must exit 1:\n{combined}")
                self.assertIn("unreadable .pinned-version", combined)
                self.assertIn(r"reskit\sccache\sccache.exe", combined)
                self.assertIn("pwsh scripts/bootstrap.ps1 -Replace", combined)
            finally:
                _cleanup_junctions(reskit_dir, ("cmake", "ninja", "python"))

    def test_partial_install_missing_companion_repaired_by_bootstrap_replace(self):
        with _tempdir() as td:
            repo = td / "repo"
            logs = td / "logs"
            srv_dir = td / "http"
            repo.mkdir()
            srv_dir.mkdir()
            (repo / "scripts").mkdir()
            shutil.copy2(BOOTSTRAP_SCRIPT, repo / "scripts" / "bootstrap.ps1")

            # Build a tiny fake llvm-mingw zip containing clang.exe and every companion declared in toolchain.json.
            manifest_src = json.loads(TOOLCHAIN_JSON.read_text(encoding="utf-8"))
            llvm_companions = next(c for c in manifest_src["components"] if c["name"] == "llvm-mingw").get("companions", [])
            stub_exe = td / "clang_stub.exe"
            _compile_stub_exe(
                '#include <stdio.h>\nint main(void){ puts("clang version 23.1.1"); return 0; }\n',
                stub_exe,
            )
            stub_bytes = stub_exe.read_bytes()
            zip_path = srv_dir / "llvm-mingw-stub.zip"
            with zipfile.ZipFile(zip_path, "w", compression=zipfile.ZIP_DEFLATED) as zf:
                zf.writestr("llvm-mingw-stub/bin/clang.exe", stub_bytes)
                for rel in llvm_companions:
                    zf.writestr(f"llvm-mingw-stub/{rel}", stub_bytes)
            zip_sha = hashlib.sha256(zip_path.read_bytes()).hexdigest()

            handler = functools.partial(_QuietHandler, directory=str(srv_dir))
            httpd = http.server.ThreadingHTTPServer(("127.0.0.1", 0), handler)
            port = httpd.server_address[1]
            t = threading.Thread(target=httpd.serve_forever, daemon=True)
            t.start()

            reskit_dir = repo / "reskit"
            reskit_dir.mkdir()
            for name in ("cmake", "ninja", "python", "sccache"):
                _create_junction(reskit_dir / name, RESKIT / name)
            try:
                manifest = json.loads(TOOLCHAIN_JSON.read_text(encoding="utf-8"))
                for comp in manifest["components"]:
                    if comp["name"] == "llvm-mingw":
                        comp["url"] = f"http://127.0.0.1:{port}/llvm-mingw-stub.zip"
                        comp["sha256"] = zip_sha
                (repo / "toolchain.json").write_text(json.dumps(manifest, indent=2), encoding="utf-8")

                # Partial llvm-mingw: clang.exe + .pinned-version + other companions exist, but clang++.exe is missing.
                llvm_dir = reskit_dir / "llvm-mingw"
                llvm_bin = llvm_dir / "bin"
                llvm_bin.mkdir(parents=True)
                (llvm_bin / "clang.exe").write_bytes(stub_bytes)
                for rel in llvm_companions:
                    if rel != "bin/clang++.exe":
                        target = llvm_dir / rel
                        target.parent.mkdir(parents=True, exist_ok=True)
                        target.write_bytes(stub_bytes)
                (llvm_dir / ".pinned-version").write_text("20260908", encoding="utf-8")

                # 1. build.ps1 must fail naming clang++.exe and advising bootstrap.ps1 -Replace.
                fail_res = _run_build(["-RepoRoot", str(repo), "-LogDir", str(logs), "-ResetMovedTrees"])
                combined = fail_res.stdout + "\n" + fail_res.stderr
                self.assertEqual(fail_res.returncode, 1, f"partial install must fail:\n{combined}")
                self.assertIn(r"reskit\llvm-mingw\bin\clang++.exe", combined)
                self.assertIn("pwsh scripts/bootstrap.ps1 -Replace", combined)

                # 2. Running the exact advised remedy must repair llvm-mingw rather than skipping it.
                boot_res = _run(
                    ["pwsh", "-NoLogo", "-NoProfile", "-File", str(repo / "scripts" / "bootstrap.ps1"), "-Replace"],
                    cwd=repo,
                    timeout=60,
                )
                boot_out = boot_res.stdout + "\n" + boot_res.stderr
                self.assertEqual(boot_res.returncode, 0, f"bootstrap -Replace failed:\n{boot_out}")
                self.assertIn("[REPLACE]", boot_out)
                self.assertTrue((llvm_bin / "clang++.exe").is_file(), "bootstrap -Replace must restore clang++.exe")

                # 3. build.ps1 now passes toolchain validation cleanly.
                ok_res = _run_build(["-RepoRoot", str(repo), "-LogDir", str(logs), "-ResetMovedTrees"])
                self.assertEqual(ok_res.returncode, 0, f"build.ps1 failed after recovery:\n{ok_res.stdout}\n{ok_res.stderr}")
            finally:
                httpd.shutdown()
                httpd.server_close()
                _cleanup_junctions(reskit_dir, ("cmake", "ninja", "python", "sccache"))

    def test_cleanup_refuses_junction_escaping_checkout(self):
        with _tempdir() as td:
            repo = td / "repo"
            logs = td / "logs"
            external_deps = td / "external-deps"
            repo.mkdir()
            (external_deps / "debug").mkdir(parents=True)
            precious = external_deps / "debug" / "precious.txt"
            precious.write_text("do-not-delete\n", encoding="utf-8")

            _write_fixture_repo(repo)
            (repo / "build").mkdir()
            _create_junction(repo / "build" / "deps", external_deps)
            try:
                stale_cache = repo / "build" / "debug" / "CMakeCache.txt"
                stale_cache.parent.mkdir(parents=True)
                stale_cache.write_text("CMAKE_HOME_DIRECTORY:INTERNAL=C:/moved/checkout\n", encoding="utf-8")

                # 1. External junction: build/deps -> external_deps.
                res = _run_build(["-RepoRoot", str(repo), "-LogDir", str(logs), "-ResetMovedTrees"])
                combined = res.stdout + "\n" + res.stderr
                self.assertNotEqual(res.returncode, 0, f"escaping junction must be refused:\n{combined}")
                self.assertIn("reparse point", combined)
                self.assertTrue(precious.is_file(), "external directory behind junction must not be deleted")
                self.assertTrue(stale_cache.is_file(), "neither directory should be deleted when validation refuses")

                # 2. In-checkout junction: build/deps -> build (aliasing build/debug) and build/deps -> unrelated.
                _remove_junction(repo / "build" / "deps")
                unrelated = repo / "unrelated" / "debug"
                unrelated.mkdir(parents=True)
                unrelated_file = unrelated / "keep.txt"
                unrelated_file.write_text("keep-me\n", encoding="utf-8")
                _create_junction(repo / "build" / "deps", repo / "unrelated")
                res2 = _run_build(["-RepoRoot", str(repo), "-LogDir", str(logs), "-ResetMovedTrees"])
                combined2 = res2.stdout + "\n" + res2.stderr
                self.assertNotEqual(res2.returncode, 0, f"in-checkout junction must be refused:\n{combined2}")
                self.assertIn("reparse point", combined2)
                self.assertTrue(unrelated_file.is_file(), "in-checkout target behind junction must not be deleted")
                self.assertTrue(stale_cache.is_file(), "stale cache must remain untouched when junction refused")
            finally:
                if (repo / "build" / "deps").exists():
                    _remove_junction(repo / "build" / "deps")
                _cleanup_junctions(repo, ("reskit",))

    def test_cleanup_deletes_deps_before_cache_and_recovers_on_retry(self):
        with _tempdir() as td:
            repo = td / "repo"
            logs = td / "logs"
            repo.mkdir()
            _write_fixture_repo(repo)
            try:
                with _isolated_sccache_env(repo / "build" / "sccache") as env:
                    dbg_dir = repo / "build" / "debug"
                    dbg_deps = repo / "build" / "deps" / "debug"
                    dbg_dir.mkdir(parents=True)
                    dbg_deps.mkdir(parents=True)
                    stale_cache = dbg_dir / "CMakeCache.txt"
                    stale_cache.write_text(
                        f"CMAKE_HOME_DIRECTORY:INTERNAL={repo.as_posix()}\n"
                        "CMAKE_AR:FILEPATH=C:/nonexistent-toolchain/bin/llvm-ar.exe\n",
                        encoding="utf-8",
                    )
                    locked_dep = dbg_deps / "locked.bin"
                    locked_dep.write_bytes(b"locked")

                    # First run fails while deleting locked build/deps/debug; CMakeCache.txt must survive as witness
                    # and console output must NOT claim build/deps/debug was removed.
                    with _exclusive_win32_lock(locked_dep):
                        first_res = _run_build(
                            ["-RepoRoot", str(repo), "-LogDir", str(logs), "-Config", "Debug"], env=env
                        )
                    first_out = first_res.stdout + "\n" + first_res.stderr
                    self.assertNotEqual(first_res.returncode, 0, "locked dependency file must fail cleanup")
                    self.assertNotIn("removed with stale", first_out, "must not claim deps removed when Remove-Item failed")
                    self.assertTrue(stale_cache.is_file(), "CMakeCache.txt must remain intact when deps removal fails")
                    self.assertTrue(locked_dep.is_file())

                    # Once unlocked, retry detects the preserved stale cache, removes both, and rebuilds cleanly.
                    retry_res = _run_build(["-RepoRoot", str(repo), "-LogDir", str(logs), "-Config", "Debug"], env=env)
                    combined = retry_res.stdout + "\n" + retry_res.stderr
                    self.assertEqual(retry_res.returncode, 0, f"retry after unlock failed:\n{combined}")
                    self.assertIn("removed with stale", combined)
                    self.assertFalse(locked_dep.exists(), "retry must remove leftover build/deps/debug")
                    self.assertTrue((dbg_dir / "sdk" / "resolute-ui" / "libResoluteUI_static.a").is_file())
                    self.assertTrue((dbg_dir / "sdk" / "lucide" / "libLucide_static.a").is_file())
            finally:
                _cleanup_junctions(repo, ("reskit",))

    def test_stale_cleanup_combined_with_healthy_sibling_and_untouched_tree(self):
        with _tempdir() as td:
            repo = td / "repo"
            logs = td / "logs"
            repo.mkdir()
            _write_fixture_repo(repo)
            try:
                with _isolated_sccache_env(repo / "build" / "sccache") as env:
                    # 1. Build a healthy Release tree first and drop sentinels in release, deps/release, and sccache.
                    rel_res = _run_build(["-RepoRoot", str(repo), "-LogDir", str(logs), "-Config", "Release"], env=env)
                    self.assertEqual(rel_res.returncode, 0, f"Release build failed:\n{rel_res.stdout}\n{rel_res.stderr}")

                    rel_sentinel = repo / "build" / "release" / "healthy-release.sentinel"
                    rel_deps_sentinel = repo / "build" / "deps" / "release" / "healthy-deps.sentinel"
                    sccache_sentinel = repo / "build" / "sccache" / "shared-cache.sentinel"
                    rel_sentinel.write_text("keep-release\n", encoding="utf-8")
                    rel_deps_sentinel.parent.mkdir(parents=True, exist_ok=True)
                    rel_deps_sentinel.write_text("keep-release-deps\n", encoding="utf-8")
                    sccache_sentinel.parent.mkdir(parents=True, exist_ok=True)
                    sccache_sentinel.write_text("keep-sccache\n", encoding="utf-8")

                    # 2. Seed a stale Debug tree (valid CMAKE_HOME_DIRECTORY, missing rooted CMAKE_AR) + deps/debug.
                    dbg_dir = repo / "build" / "debug"
                    dbg_deps = repo / "build" / "deps" / "debug"
                    dbg_dir.mkdir(parents=True, exist_ok=True)
                    dbg_deps.mkdir(parents=True, exist_ok=True)
                    missing_ar = "C:/nonexistent-toolchain/bin/llvm-ar.exe"
                    (dbg_dir / "CMakeCache.txt").write_text(
                        f"CMAKE_HOME_DIRECTORY:INTERNAL={repo.as_posix()}\n"
                        f"CMAKE_AR:FILEPATH={missing_ar}\n",
                        encoding="utf-8",
                    )
                    dbg_stale_marker = dbg_dir / "stale-debug.marker"
                    dbg_deps_marker = dbg_deps / "stale-debug-deps.marker"
                    dbg_stale_marker.write_text("gone\n", encoding="utf-8")
                    dbg_deps_marker.write_text("gone\n", encoding="utf-8")

                    # 3. Run Debug build: must remove ONLY build/debug and build/deps/debug, rebuild Debug,
                    #    and keep build/release, build/deps/release, and build/sccache untouched.
                    dbg_res = _run_build(["-RepoRoot", str(repo), "-LogDir", str(logs), "-Config", "Debug"], env=env)
                    combined = dbg_res.stdout + "\n" + dbg_res.stderr
                    self.assertEqual(dbg_res.returncode, 0, f"Debug rebuild after stale cleanup failed:\n{combined}")
                    self.assertIn("is stale (made for", combined)
                    self.assertIn(missing_ar, combined)
                    self.assertFalse(dbg_stale_marker.exists(), "stale build/debug marker should have been removed")
                    self.assertFalse(dbg_deps_marker.exists(), "stale build/deps/debug marker should have been removed")
                    self.assertEqual(_read_cache_var(dbg_dir / "CMakeCache.txt", "CMAKE_BUILD_TYPE"), "Debug")
                    self.assertTrue((dbg_dir / "sdk" / "resolute-ui" / "libResoluteUI_static.a").is_file())
                    self.assertTrue((dbg_dir / "sdk" / "lucide" / "libLucide_static.a").is_file())

                    self.assertTrue(rel_sentinel.is_file(), "healthy build/release must remain untouched")
                    self.assertTrue(rel_deps_sentinel.is_file(), "healthy build/deps/release must remain untouched")
                    self.assertTrue(sccache_sentinel.is_file(), "build/sccache must remain untouched")

                    # 4. Re-running Debug on the now-healthy tree must NOT remove it.
                    keep_dbg = dbg_dir / "keep-healthy-debug.marker"
                    keep_dbg.write_text("stay\n", encoding="utf-8")
                    dbg_again = _run_build(["-RepoRoot", str(repo), "-LogDir", str(logs), "-Config", "Debug"], env=env)
                    self.assertEqual(dbg_again.returncode, 0, f"healthy Debug re-run failed:\n{dbg_again.stdout}")
                    self.assertNotIn("is stale", dbg_again.stdout + dbg_again.stderr)
                    self.assertTrue(keep_dbg.is_file(), "healthy build/debug must not be wiped on repeat build")

                    # 5. Moved CMAKE_HOME_DIRECTORY on Release alone via -ResetMovedTrees cleans Release only.
                    (repo / "build" / "release" / "CMakeCache.txt").write_text(
                        "CMAKE_HOME_DIRECTORY:INTERNAL=D:/Some/Other/Checkout\n",
                        encoding="utf-8",
                    )
                    reset_res = _run_build(["-RepoRoot", str(repo), "-LogDir", str(logs), "-ResetMovedTrees"], env=env)
                    reset_out = reset_res.stdout + "\n" + reset_res.stderr
                    self.assertEqual(reset_res.returncode, 0, f"-ResetMovedTrees failed:\n{reset_out}")
                    self.assertIn("D:\\Some\\Other\\Checkout", reset_out)
                    self.assertNotIn("rebuilt", reset_out, "-ResetMovedTrees must not claim it rebuilt trees")
                    self.assertFalse((repo / "build" / "release").exists(), "moved build/release should be removed")
                    self.assertFalse((repo / "build" / "deps" / "release").exists(), "moved deps/release should be removed")
                    self.assertTrue(keep_dbg.is_file(), "healthy build/debug must survive Release reset")
                    self.assertTrue(sccache_sentinel.is_file(), "build/sccache must survive Release reset")
            finally:
                _cleanup_junctions(repo, ("reskit",))

    def test_configure_failure_skips_build_no_ok_exact_25_line_excerpt_and_unique_logs(self):
        with _tempdir() as td:
            repo = td / "repo"
            logs = td / "logs"
            repo.mkdir()
            shutil.copy2(TOOLCHAIN_JSON, repo / "toolchain.json")
            shutil.copy2(ROOT / "CMakePresets.json", repo / "CMakePresets.json")
            _create_junction(repo / "reskit", RESKIT)
            try:
                with _isolated_sccache_env(repo / "build" / "sccache") as env:
                    lines = [
                        "cmake_minimum_required(VERSION 3.25)",
                        "project(FailCfg LANGUAGES CXX)",
                    ]
                    for i in range(1, 41):
                        lines.append(f'message(STATUS "CFG_RUN1_LINE_{i:02d}")')
                    lines.append('message(FATAL_ERROR "CFG_RUN1_FATAL_41")')
                    (repo / "CMakeLists.txt").write_text("\n".join(lines) + "\n", encoding="utf-8")

                    # Pre-create archives to prove configure failure never reports OK over stale archives.
                    for rel in (
                        "build/debug/sdk/resolute-ui/libResoluteUI_static.a",
                        "build/debug/sdk/lucide/libLucide_static.a",
                    ):
                        p = repo / rel
                        p.parent.mkdir(parents=True, exist_ok=True)
                        p.write_bytes(b"preexisting-archive")

                    res1 = _run_build(["-RepoRoot", str(repo), "-LogDir", str(logs), "-Config", "Debug"], env=env)
                    combined1 = res1.stdout + "\n" + res1.stderr

                    self.assertNotEqual(res1.returncode, 0, f"expected configure failure:\n{combined1}")
                    self.assertFalse((repo / "build" / "logs").exists(), "logs must never be written inside the checkout")
                    self.assertIsNone(re.search(r"\bOK\b", combined1), f"no target may report OK on failure:\n{combined1}")

                    excerpt1, cfg_log1 = _extract_console_excerpt_and_log(combined1, "ResoluteSDK-Debug-configure")
                    self.assertTrue(cfg_log1.is_file(), f"missing configure log at {cfg_log1}")
                    self.assertEqual(cfg_log1.parent.parent.resolve(), logs.resolve(), "log must live in a unique run subdirectory under -LogDir")
                    self.assertFalse((cfg_log1.parent / "ResoluteSDK-Debug-build.log").exists(), "build must not run after configure fails")

                    full_lines1 = cfg_log1.read_text(encoding="utf-8").splitlines()
                    self.assertGreater(len(full_lines1), 25)
                    self.assertIn("CFG_RUN1_LINE_01", "\n".join(full_lines1))
                    self.assertIn("CFG_RUN1_FATAL_41", "\n".join(full_lines1))
                    self.assertEqual(len(excerpt1), 25, f"excerpt must contain exactly 25 lines, got {len(excerpt1)}")
                    self.assertEqual(excerpt1, full_lines1[-25:], "console excerpt must match the final 25 lines of the log in order")
                    self.assertNotIn("CFG_RUN1_LINE_01", "\n".join(excerpt1))

                    # Second failing run sharing the same -LogDir root must get its own log file without overwriting run 1.
                    lines2 = [
                        "cmake_minimum_required(VERSION 3.25)",
                        "project(FailCfg2 LANGUAGES CXX)",
                        'message(FATAL_ERROR "CFG_RUN2_FATAL")',
                    ]
                    (repo / "CMakeLists.txt").write_text("\n".join(lines2) + "\n", encoding="utf-8")
                    res2 = _run_build(["-RepoRoot", str(repo), "-LogDir", str(logs), "-Config", "Debug"], env=env)
                    combined2 = res2.stdout + "\n" + res2.stderr
                    self.assertNotEqual(res2.returncode, 0)
                    _, cfg_log2 = _extract_console_excerpt_and_log(combined2, "ResoluteSDK-Debug-configure")
                    self.assertNotEqual(cfg_log1, cfg_log2, "two runs sharing -LogDir must retain distinct log paths")
                    self.assertIn("CFG_RUN1_FATAL_41", cfg_log1.read_text(encoding="utf-8"))
                    self.assertIn("CFG_RUN2_FATAL", cfg_log2.read_text(encoding="utf-8"))
            finally:
                _cleanup_junctions(repo, ("reskit",))

    def test_compile_failure_no_ok_over_preexisting_archives_and_exact_25_line_excerpt(self):
        with _tempdir() as td:
            repo = td / "repo"
            logs = td / "logs"
            repo.mkdir()
            _write_fixture_repo(repo)
            try:
                with _isolated_sccache_env(repo / "build" / "sccache") as env:
                    ok_res = _run_build(["-RepoRoot", str(repo), "-LogDir", str(logs), "-Config", "Debug"], env=env)
                    self.assertEqual(ok_res.returncode, 0, f"seed build failed:\n{ok_res.stdout}\n{ok_res.stderr}")
                    self.assertTrue((repo / "build" / "debug" / "sdk" / "resolute-ui" / "libResoluteUI_static.a").is_file())
                    self.assertTrue((repo / "build" / "debug" / "sdk" / "lucide" / "libLucide_static.a").is_file())

                    bad_src = [f'#pragma message("COMPILE_DIAG_LINE_{i:02d}")' for i in range(1, 36)]
                    bad_src.append('#error "COMPILE_FATAL_LINE_36"')
                    (repo / "src" / "ui.cpp").write_text("\n".join(bad_src) + "\n", encoding="utf-8")

                    fail_res = _run_build(["-RepoRoot", str(repo), "-LogDir", str(logs), "-Config", "Debug"], env=env)
                    combined = fail_res.stdout + "\n" + fail_res.stderr

                    self.assertNotEqual(fail_res.returncode, 0, f"expected compile failure:\n{combined}")
                    self.assertIsNone(re.search(r"\bOK\b", combined), f"no target may report OK on compile failure:\n{combined}")
                    self.assertFalse((repo / "build" / "logs").exists(), "logs must never be written inside the checkout")

                    excerpt, bld_log = _extract_console_excerpt_and_log(combined, "ResoluteSDK-Debug-build")
                    self.assertTrue(bld_log.is_file(), f"missing build log at {bld_log}")
                    full_lines = bld_log.read_text(encoding="utf-8").splitlines()
                    self.assertGreater(len(full_lines), 25)
                    self.assertIn("COMPILE_DIAG_LINE_01", "\n".join(full_lines))
                    self.assertIn("COMPILE_FATAL_LINE_36", "\n".join(full_lines))
                    self.assertEqual(len(excerpt), 25, f"excerpt must contain exactly 25 lines, got {len(excerpt)}")
                    self.assertEqual(excerpt, full_lines[-25:], "console excerpt must match the final 25 lines of the log in order")
                    self.assertNotIn("COMPILE_DIAG_LINE_01", "\n".join(excerpt))
            finally:
                _cleanup_junctions(repo, ("reskit",))

    def test_default_and_explicit_configs_from_empty_trees_real_sdk_offline(self):
        cached_lunasvg = None
        for candidate in (
            ROOT / "build" / "deps" / "release" / "lunasvg-src",
            ROOT / "build" / "deps" / "debug" / "lunasvg-src",
        ):
            if (candidate / "CMakeLists.txt").is_file():
                cached_lunasvg = candidate
                break
        self.assertIsNotNone(
            cached_lunasvg,
            "pre-fetched lunasvg-src under build/deps/{debug,release}/ is required for offline real-SDK build test",
        )

        with _tempdir() as td:
            repo = td / "sdk-copy"
            logs = td / "logs"
            repo.mkdir()
            shutil.copy2(ROOT / "CMakeLists.txt", repo / "CMakeLists.txt")
            shutil.copy2(ROOT / "toolchain.json", repo / "toolchain.json")
            for dname in ("reskit", "cmake", "shared", "framework"):
                _create_junction(repo / dname, ROOT / dname)
            try:
                # Library-only fixture explicitly sets RESOLUTE_BUILD_TESTS=OFF and poisons HTTPS unconditionally.
                presets = json.loads((ROOT / "CMakePresets.json").read_text(encoding="utf-8"))
                for cp in presets.get("configurePresets", []):
                    cv = cp.setdefault("cacheVariables", {})
                    cv["RESOLUTE_BUILD_TESTS"] = "OFF"
                    cv["FETCHCONTENT_SOURCE_DIR_LUNASVG"] = cached_lunasvg.as_posix()
                    cv["FETCHCONTENT_FULLY_DISCONNECTED"] = "ON"
                (repo / "CMakePresets.json").write_text(json.dumps(presets, indent=4), encoding="utf-8")

                base_env = os.environ.copy()
                base_env["GIT_CONFIG_COUNT"] = "1"
                base_env["GIT_CONFIG_KEY_0"] = "url.http://127.0.0.1:9/.insteadOf"
                base_env["GIT_CONFIG_VALUE_0"] = "https://"

                with _isolated_sccache_env(repo / "build" / "sccache", base_env=base_env) as env:
                    # 1. Default invocation (no -Config) must build Release and leave build/debug absent.
                    def_res = _run_build(["-RepoRoot", str(repo), "-LogDir", str(logs)], env=env, timeout=300)
                    def_out = def_res.stdout + "\n" + def_res.stderr
                    self.assertEqual(def_res.returncode, 0, f"default Release build failed:\n{def_out}")
                    self.assertRegex(def_out, r"ResoluteUI_static\s+OK")
                    self.assertRegex(def_out, r"Lucide_static\s+OK")
                    self.assertEqual(
                        _read_cache_var(repo / "build" / "release" / "CMakeCache.txt", "CMAKE_BUILD_TYPE"),
                        "Release",
                    )
                    rel_ui = repo / "build" / "release" / "sdk" / "resolute-ui" / "libResoluteUI_static.a"
                    rel_lu = repo / "build" / "release" / "sdk" / "lucide" / "libLucide_static.a"
                    self.assertGreater(rel_ui.stat().st_size, 0)
                    self.assertGreater(rel_lu.stat().st_size, 0)
                    self.assertFalse((repo / "build" / "debug").exists(), "default Release build must not create build/debug")

                    # 2. Explicit -Config Debug builds Debug and leaves Release untouched.
                    rel_marker = repo / "build" / "release" / "untouched-release.marker"
                    rel_marker.write_text("untouched\n", encoding="utf-8")
                    rel_mtime_before = rel_ui.stat().st_mtime_ns

                    dbg_res = _run_build(
                        ["-RepoRoot", str(repo), "-LogDir", str(logs), "-Config", "Debug"], env=env, timeout=300
                    )
                    dbg_out = dbg_res.stdout + "\n" + dbg_res.stderr
                    self.assertEqual(dbg_res.returncode, 0, f"-Config Debug build failed:\n{dbg_out}")
                    self.assertRegex(dbg_out, r"ResoluteUI_static\s+OK")
                    self.assertRegex(dbg_out, r"Lucide_static\s+OK")
                    self.assertEqual(
                        _read_cache_var(repo / "build" / "debug" / "CMakeCache.txt", "CMAKE_BUILD_TYPE"),
                        "Debug",
                    )
                    dbg_ui = repo / "build" / "debug" / "sdk" / "resolute-ui" / "libResoluteUI_static.a"
                    dbg_lu = repo / "build" / "debug" / "sdk" / "lucide" / "libLucide_static.a"
                    self.assertGreater(dbg_ui.stat().st_size, 0)
                    self.assertGreater(dbg_lu.stat().st_size, 0)
                    self.assertTrue(rel_marker.is_file(), "Debug build must leave build/release untouched")
                    self.assertEqual(rel_ui.stat().st_mtime_ns, rel_mtime_before)

                    # 3. Clean build/release and run explicit -Config Release, leaving build/debug untouched.
                    shutil.rmtree(repo / "build" / "release")
                    dbg_marker = repo / "build" / "debug" / "untouched-debug.marker"
                    dbg_marker.write_text("untouched\n", encoding="utf-8")
                    dbg_mtime_before = dbg_ui.stat().st_mtime_ns

                    rel2_res = _run_build(
                        ["-RepoRoot", str(repo), "-LogDir", str(logs), "-Config", "Release"], env=env, timeout=300
                    )
                    rel2_out = rel2_res.stdout + "\n" + rel2_res.stderr
                    self.assertEqual(rel2_res.returncode, 0, f"-Config Release build failed:\n{rel2_out}")
                    self.assertRegex(rel2_out, r"ResoluteUI_static\s+OK")
                    self.assertRegex(rel2_out, r"Lucide_static\s+OK")
                    self.assertEqual(
                        _read_cache_var(repo / "build" / "release" / "CMakeCache.txt", "CMAKE_BUILD_TYPE"),
                        "Release",
                    )
                    self.assertGreater(rel_ui.stat().st_size, 0)
                    self.assertGreater(rel_lu.stat().st_size, 0)
                    self.assertTrue(dbg_marker.is_file(), "Release build must leave build/debug untouched")
                    self.assertEqual(dbg_ui.stat().st_mtime_ns, dbg_mtime_before)
                    self.assertFalse((repo / "build" / "logs").exists(), "logs must never be written inside the checkout")
            finally:
                _cleanup_junctions(repo, ("reskit", "cmake", "shared", "framework"))

    def test_tests_enabled_real_sdk_configure_offline(self):
        """Tests-enabled real SDK preset configures strictly offline with staged tests/ and local overrides."""
        cached_lunasvg = next(
            (p for p in (ROOT / "build" / "deps" / "debug" / "lunasvg-src", ROOT / "build" / "deps" / "release" / "lunasvg-src")
             if (p / "CMakeLists.txt").is_file()),
            None,
        )
        cached_catch2 = next(
            (p for p in (ROOT / "build" / "deps" / "debug" / "catch2-src", ROOT / "build" / "deps" / "release" / "catch2-src")
             if (p / "CMakeLists.txt").is_file()),
            None,
        )
        self.assertIsNotNone(cached_lunasvg, "pre-fetched lunasvg-src required for offline tests-enabled check")
        self.assertIsNotNone(cached_catch2, "pre-fetched catch2-src required for offline tests-enabled check")

        with _tempdir() as td:
            repo = td / "sdk-tests-copy"
            repo.mkdir()
            shutil.copy2(ROOT / "CMakeLists.txt", repo / "CMakeLists.txt")
            shutil.copy2(ROOT / "toolchain.json", repo / "toolchain.json")
            for dname in ("reskit", "cmake", "shared", "framework", "tests"):
                _create_junction(repo / dname, ROOT / dname)
            try:
                presets = json.loads((ROOT / "CMakePresets.json").read_text(encoding="utf-8"))
                for cp in presets.get("configurePresets", []):
                    cv = cp.setdefault("cacheVariables", {})
                    cv["RESOLUTE_BUILD_TESTS"] = "ON"
                    cv["FETCHCONTENT_SOURCE_DIR_LUNASVG"] = cached_lunasvg.as_posix()
                    cv["FETCHCONTENT_SOURCE_DIR_CATCH2"] = cached_catch2.as_posix()
                    cv["FETCHCONTENT_FULLY_DISCONNECTED"] = "ON"
                (repo / "CMakePresets.json").write_text(json.dumps(presets, indent=4), encoding="utf-8")

                base_env = os.environ.copy()
                base_env["GIT_CONFIG_COUNT"] = "1"
                base_env["GIT_CONFIG_KEY_0"] = "url.http://127.0.0.1:9/.insteadOf"
                base_env["GIT_CONFIG_VALUE_0"] = "https://"

                with _isolated_sccache_env(repo / "build" / "sccache", base_env=base_env) as env:
                    cfg = _run(
                        [str(RESKIT / "cmake" / "bin" / "cmake.exe"), "--preset", "debug"],
                        env=env,
                        cwd=repo,
                        timeout=180,
                    )
                    self.assertEqual(cfg.returncode, 0, f"offline tests-enabled configure failed:\n{cfg.stdout}\n{cfg.stderr}")
                    self.assertTrue((repo / "build" / "debug" / "CTestTestfile.cmake").is_file())
                    self.assertTrue((repo / "build" / "debug" / "tests" / "CTestTestfile.cmake").is_file())
            finally:
                _cleanup_junctions(repo, ("reskit", "cmake", "shared", "framework", "tests"))


if __name__ == "__main__":
    unittest.main()
