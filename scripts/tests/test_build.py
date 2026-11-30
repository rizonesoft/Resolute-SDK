"""Regression tests for scripts/build.ps1 (D00 T01 s2)."""

import contextlib
import os
import re
import shutil
import socket
import sys
import unittest

try:
    from scripts.tests.test_cmake_policies import (
        CLANG_EXE,
        ROOT,
        _create_junction,
        _remove_junction,
        _run,
        _tempdir,
    )
except ImportError:
    from test_cmake_policies import (
        CLANG_EXE,
        ROOT,
        _create_junction,
        _remove_junction,
        _run,
        _tempdir,
    )

BUILD_SCRIPT = ROOT / "scripts" / "build.ps1"
RESKIT = ROOT / "reskit"
SCCACHE_EXE = RESKIT / "sccache" / "sccache.exe"
TOOLCHAIN_JSON = ROOT / "toolchain.json"


@contextlib.contextmanager
def _isolated_sccache_env(base_env=None):
    """Give each test its own sccache daemon port and stop it on teardown."""
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as sock:
        sock.bind(("127.0.0.1", 0))
        port = sock.getsockname()[1]
    env = dict(os.environ if base_env is None else base_env)
    env["SCCACHE_SERVER_PORT"] = str(port)
    try:
        yield env
    finally:
        if SCCACHE_EXE.is_file():
            _run([str(SCCACHE_EXE), "--stop-server"], env=env, cwd=ROOT, timeout=15)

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


def _run_build(args, *, env=None, timeout=240):
    cmd = ["pwsh", "-NoLogo", "-NoProfile", "-File", str(BUILD_SCRIPT), *args]
    return _run(cmd, env=env, cwd=ROOT, timeout=timeout)


def _read_cache_var(cache_path, var_name):
    prefix = f"{var_name}:"
    for line in cache_path.read_text(encoding="utf-8", errors="replace").splitlines():
        if line.startswith(prefix) and "=" in line:
            return line.split("=", 1)[1].strip()
    return None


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


class BuildScriptTests(unittest.TestCase):
    def setUp(self):
        self.assertEqual(sys.platform, "win32", "Resolute-SDK build.ps1 tests require Windows")
        self.assertTrue(BUILD_SCRIPT.is_file(), f"missing {BUILD_SCRIPT}")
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

    def test_assert_toolchain_missing_tools_and_path_fallback_rejected(self):
        with _tempdir() as td:
            repo = td / "repo"
            logs = td / "logs"
            path_bin = td / "path-only-bin"
            repo.mkdir()
            path_bin.mkdir()
            shutil.copy2(TOOLCHAIN_JSON, repo / "toolchain.json")

            # Seed only cmake and python under repo/reskit; leave ninja, llvm-mingw, sccache absent.
            (repo / "reskit").mkdir()
            _create_junction(repo / "reskit" / "cmake", RESKIT / "cmake")
            _create_junction(repo / "reskit" / "python", RESKIT / "python")
            try:
                # Put a real ninja.exe on PATH while reskit/ninja/ninja.exe is missing.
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
                # Off-pin cmake reporting wrong version (9.9.9).
                cmake_bin = reskit_dir / "cmake" / "bin"
                cmake_bin.mkdir(parents=True)
                _compile_stub_exe(
                    '#include <stdio.h>\nint main(void){ puts("cmake version 9.9.9"); return 0; }\n',
                    cmake_bin / "cmake.exe",
                )

                # Off-pin llvm-mingw: binary prints clang version, but .pinned-version stamp is stale.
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

    def test_stale_cleanup_combined_with_healthy_sibling_and_untouched_tree(self):
        with _tempdir() as td, _isolated_sccache_env() as env:
            repo = td / "repo"
            logs = td / "logs"
            repo.mkdir()
            _write_fixture_repo(repo)
            try:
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
                self.assertIn("is stale, so it is removed and rebuilt", combined)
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
                self.assertFalse((repo / "build" / "release").exists(), "moved build/release should be removed")
                self.assertFalse((repo / "build" / "deps" / "release").exists(), "moved deps/release should be removed")
                self.assertTrue(keep_dbg.is_file(), "healthy build/debug must survive Release reset")
                self.assertTrue(sccache_sentinel.is_file(), "build/sccache must survive Release reset")
            finally:
                _cleanup_junctions(repo, ("reskit",))

    def test_configure_failure_skips_build_no_ok_and_truncates_console(self):
        with _tempdir() as td, _isolated_sccache_env() as env:
            repo = td / "repo"
            logs = td / "logs"
            repo.mkdir()
            shutil.copy2(TOOLCHAIN_JSON, repo / "toolchain.json")
            shutil.copy2(ROOT / "CMakePresets.json", repo / "CMakePresets.json")
            _create_junction(repo / "reskit", RESKIT)
            try:
                lines = [
                    "cmake_minimum_required(VERSION 3.25)",
                    "project(FailCfg LANGUAGES CXX)",
                ]
                for i in range(1, 41):
                    lines.append(f'message(STATUS "CFG_DIAG_LINE_{i:02d}")')
                lines.append('message(FATAL_ERROR "CFG_FATAL_LINE_41")')
                (repo / "CMakeLists.txt").write_text("\n".join(lines) + "\n", encoding="utf-8")

                # Pre-create archives to prove configure failure never reports OK over stale archives.
                for rel in (
                    "build/debug/sdk/resolute-ui/libResoluteUI_static.a",
                    "build/debug/sdk/lucide/libLucide_static.a",
                ):
                    p = repo / rel
                    p.parent.mkdir(parents=True, exist_ok=True)
                    p.write_bytes(b"preexisting-archive")

                res = _run_build(["-RepoRoot", str(repo), "-LogDir", str(logs), "-Config", "Debug"], env=env)
                combined = res.stdout + "\n" + res.stderr

                self.assertNotEqual(res.returncode, 0, f"expected configure failure:\n{combined}")
                self.assertFalse((logs / "ResoluteSDK-Debug-build.log").exists(), "build must not run after configure fails")
                self.assertFalse((repo / "build" / "logs").exists(), "logs must never be written inside the checkout")
                self.assertIsNone(re.search(r"\bOK\b", combined), f"no target may report OK on failure:\n{combined}")

                cfg_log = logs / "ResoluteSDK-Debug-configure.log"
                self.assertTrue(cfg_log.is_file(), f"missing configure log at {cfg_log}")
                full_text = cfg_log.read_text(encoding="utf-8")
                self.assertIn("CFG_DIAG_LINE_01", full_text)
                self.assertIn("CFG_FATAL_LINE_41", full_text)

                self.assertIn("CFG_FATAL_LINE_41", combined)
                self.assertIn(str(cfg_log), combined)
                self.assertNotIn("CFG_DIAG_LINE_01", combined, "console output must truncate to final 25 lines")
            finally:
                _cleanup_junctions(repo, ("reskit",))

    def test_compile_failure_no_ok_over_preexisting_archives_and_truncates_console(self):
        with _tempdir() as td, _isolated_sccache_env() as env:
            repo = td / "repo"
            logs = td / "logs"
            repo.mkdir()
            _write_fixture_repo(repo)
            try:
                # Seed a successful Debug build first so both archives already exist on disk.
                ok_res = _run_build(["-RepoRoot", str(repo), "-LogDir", str(logs), "-Config", "Debug"], env=env)
                self.assertEqual(ok_res.returncode, 0, f"seed build failed:\n{ok_res.stdout}\n{ok_res.stderr}")
                self.assertTrue((repo / "build" / "debug" / "sdk" / "resolute-ui" / "libResoluteUI_static.a").is_file())
                self.assertTrue((repo / "build" / "debug" / "sdk" / "lucide" / "libLucide_static.a").is_file())

                # Break compilation with >25 lines of diagnostics plus a fatal #error.
                bad_src = [f'#pragma message("COMPILE_DIAG_LINE_{i:02d}")' for i in range(1, 36)]
                bad_src.append('#error "COMPILE_FATAL_LINE_36"')
                (repo / "src" / "ui.cpp").write_text("\n".join(bad_src) + "\n", encoding="utf-8")

                fail_res = _run_build(["-RepoRoot", str(repo), "-LogDir", str(logs), "-Config", "Debug"], env=env)
                combined = fail_res.stdout + "\n" + fail_res.stderr

                self.assertNotEqual(fail_res.returncode, 0, f"expected compile failure:\n{combined}")
                self.assertIsNone(re.search(r"\bOK\b", combined), f"no target may report OK on compile failure:\n{combined}")
                self.assertFalse((repo / "build" / "logs").exists(), "logs must never be written inside the checkout")

                bld_log = logs / "ResoluteSDK-Debug-build.log"
                self.assertTrue(bld_log.is_file(), f"missing build log at {bld_log}")
                full_text = bld_log.read_text(encoding="utf-8")
                self.assertIn("COMPILE_DIAG_LINE_01", full_text)
                self.assertIn("COMPILE_FATAL_LINE_36", full_text)

                self.assertIn("COMPILE_FATAL_LINE_36", combined)
                self.assertIn(str(bld_log), combined)
                self.assertNotIn("COMPILE_DIAG_LINE_01", combined, "console output must truncate to final 25 lines")
            finally:
                _cleanup_junctions(repo, ("reskit",))

    def test_default_and_explicit_configs_from_empty_trees_real_sdk(self):
        with _tempdir() as td, _isolated_sccache_env() as env:
            repo = td / "sdk-copy"
            logs = td / "logs"
            repo.mkdir()
            for fname in ("CMakeLists.txt", "CMakePresets.json", "toolchain.json"):
                shutil.copy2(ROOT / fname, repo / fname)
            for dname in ("reskit", "cmake", "shared"):
                _create_junction(repo / dname, ROOT / dname)
            try:
                # Seed offline FetchContent source caches if present in the workspace so tests work offline too.
                for preset in ("debug", "release"):
                    src_lunasvg = ROOT / "build" / "deps" / preset / "lunasvg-src"
                    if src_lunasvg.is_dir():
                        shutil.copytree(src_lunasvg, repo / "build" / "deps" / preset / "lunasvg-src")

                # 1. Default invocation (no -Config) must build Release and leave build/debug absent.
                def_res = _run_build(["-RepoRoot", str(repo), "-LogDir", str(logs)], env=env, timeout=300)
                def_out = def_res.stdout + "\n" + def_res.stderr
                self.assertEqual(def_res.returncode, 0, f"default Release build failed:\n{def_out}")
                self.assertIn("ResoluteUI_static", def_out)
                self.assertIn("Lucide_static", def_out)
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
                _cleanup_junctions(repo, ("reskit", "cmake", "shared"))


if __name__ == "__main__":
    unittest.main()
