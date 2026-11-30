"""Regression tests for Resolute-SDK CMake policies and root CMakeLists.txt."""

import json
import os
import pathlib
import shlex
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[2]
CMAKE_EXE = ROOT / "reskit" / "cmake" / "bin" / "cmake.exe"
CLANG_EXE = ROOT / "reskit" / "llvm-mingw" / "bin" / "clang.exe"
CLANGXX_EXE = ROOT / "reskit" / "llvm-mingw" / "bin" / "clang++.exe"
NINJA_EXE = ROOT / "reskit" / "ninja" / "ninja.exe"
LLVM_STRINGS = ROOT / "reskit" / "llvm-mingw" / "bin" / "llvm-strings.exe"

CREATE_NO_WINDOW = getattr(subprocess, "CREATE_NO_WINDOW", 0)


def _run(argv, *, env=None, cwd=None):
    return subprocess.run(
        argv,
        capture_output=True,
        text=True,
        env=env,
        cwd=cwd,
        timeout=120,
        creationflags=CREATE_NO_WINDOW,
    )


def _rmtree_force(path):
    if not path.exists():
        return
    if sys.platform == "win32":
        _run(["cmd", "/c", "rmdir", "/s", "/q", str(path)])
    else:
        shutil.rmtree(path, ignore_errors=True)


@unittest.skipUnless(
    CMAKE_EXE.is_file() and CLANGXX_EXE.is_file() and NINJA_EXE.is_file() and LLVM_STRINGS.is_file(),
    "pinned Windows toolchain under reskit/ is required",
)
class CMakePolicyTests(unittest.TestCase):
    def _configure(self, src_dir, build_dir, extra_args=None, env=None):
        argv = [
            str(CMAKE_EXE),
            "-S",
            str(src_dir),
            "-B",
            str(build_dir),
            "-G",
            "Ninja",
            f"-DCMAKE_C_COMPILER={CLANG_EXE.as_posix()}",
            f"-DCMAKE_CXX_COMPILER={CLANGXX_EXE.as_posix()}",
            f"-DCMAKE_MAKE_PROGRAM={NINJA_EXE.as_posix()}",
            "-DCMAKE_EXPORT_COMPILE_COMMANDS=ON",
        ]
        if extra_args:
            argv.extend(extra_args)
        return _run(argv, env=env)

    def test_warnings_literal_prefix_in_parenthesized_path_and_under_deps(self):
        with tempfile.TemporaryDirectory() as tmp:
            base = pathlib.Path(tmp)
            # Case 1: parenthesized checkout path with a FetchContent dep subdir and a first-party target
            src = base / "Resolute (SDK)"
            dep_dir = src / "build" / "deps" / "fake_dep"
            dep_dir.mkdir(parents=True)
            (dep_dir / "dep.cpp").write_text("int dep_fn() { return 1; }\n", encoding="utf-8")
            (dep_dir / "CMakeLists.txt").write_text("add_library(FakeDep STATIC dep.cpp)\n", encoding="utf-8")
            (src / "own.cpp").write_text("int own_fn() { return 2; }\n", encoding="utf-8")

            cm_good = (
                "cmake_minimum_required(VERSION 3.25)\n"
                "project(ParenWarnTest LANGUAGES CXX)\n"
                f'include("{ROOT.as_posix()}/cmake/ResoluteSdk.cmake")\n'
                f'set(FETCHCONTENT_BASE_DIR "{(src / "build" / "deps").as_posix()}" CACHE PATH "" FORCE)\n'
                f'add_subdirectory("{dep_dir.as_posix()}" "${{CMAKE_BINARY_DIR}}/fake_dep")\n'
                "add_library(OwnTarget STATIC own.cpp)\n"
                "resolute_set_warnings(OwnTarget)\n"
                "resolute_assert_warnings_complete()\n"
            )
            (src / "CMakeLists.txt").write_text(cm_good, encoding="utf-8")
            res = self._configure(src, base / "b_paren_ok", ["-DCMAKE_BUILD_TYPE=Release"])
            self.assertEqual(res.returncode, 0, res.stdout + res.stderr)

            # Removing resolute_set_warnings(OwnTarget) must fail naming OwnTarget
            (src / "CMakeLists.txt").write_text(
                cm_good.replace("resolute_set_warnings(OwnTarget)", "# omitted"),
                encoding="utf-8",
            )
            res_neg = self._configure(src, base / "b_paren_fail", ["-DCMAKE_BUILD_TYPE=Release"])
            self.assertNotEqual(res_neg.returncode, 0)
            self.assertIn("OwnTarget", res_neg.stdout + res_neg.stderr)

            # Case 2: first-party checkout located under an ancestor directory named _deps must NOT be exempted
            deps_src = base / "_deps" / "first-party"
            sub_dir = deps_src / "sub"
            sub_dir.mkdir(parents=True)
            (sub_dir / "sub.cpp").write_text("int sub_fn() { return 3; }\n", encoding="utf-8")
            (sub_dir / "CMakeLists.txt").write_text("add_library(UnmarkedSub STATIC sub.cpp)\n", encoding="utf-8")
            (deps_src / "CMakeLists.txt").write_text(
                "cmake_minimum_required(VERSION 3.25)\n"
                "project(DepsAncestorTest LANGUAGES CXX)\n"
                f'include("{ROOT.as_posix()}/cmake/ResoluteSdk.cmake")\n'
                "add_subdirectory(sub)\n"
                "resolute_assert_warnings_complete()\n",
                encoding="utf-8",
            )
            res_deps = self._configure(deps_src, base / "b_deps_fail", ["-DCMAKE_BUILD_TYPE=Release"])
            self.assertNotEqual(res_deps.returncode, 0)
            self.assertIn("UnmarkedSub", res_deps.stdout + res_deps.stderr)

    def test_link_policy_prefix_map_standalone_junction_and_consumer(self):
        with tempfile.TemporaryDirectory() as tmp:
            base = pathlib.Path(tmp)
            # Consumer beside SDK
            cons = base / "consumer"
            cons.mkdir()
            (cons / "app.cpp").write_text("extern const char* const kApp = __FILE__;\n", encoding="utf-8")
            (cons / "CMakeLists.txt").write_text(
                "cmake_minimum_required(VERSION 3.25)\n"
                "project(ConsumerPrefixTest LANGUAGES CXX)\n"
                f'include("{ROOT.as_posix()}/cmake/ResoluteSdk.cmake")\n'
                "add_library(AppLib STATIC app.cpp)\n"
                "resolute_set_warnings(AppLib)\n"
                "resolute_assert_warnings_complete()\n",
                encoding="utf-8",
            )
            cons_build = base / "cons_build"
            res = self._configure(cons, cons_build, ["-DCMAKE_BUILD_TYPE=Release"])
            self.assertEqual(res.returncode, 0, res.stdout + res.stderr)
            cc = json.loads((cons_build / "compile_commands.json").read_text(encoding="utf-8"))
            prefix_flags = [
                tok.strip('"')
                for tok in shlex.split(cc[0]["command"], posix=False)
                if tok.strip('"').startswith("-ffile-prefix-map=")
            ]
            self.assertTrue(any(f.endswith("=.") for f in prefix_flags), prefix_flags)
            self.assertTrue(any(f.endswith("=./sdk") for f in prefix_flags), prefix_flags)

            app_obj = base / "cons_app.o"
            r1 = _run([str(CLANGXX_EXE), "-std=c++23", "-O2", "-c", *prefix_flags, (cons / "app.cpp").as_posix(), "-o", str(app_obj)])
            self.assertEqual(r1.returncode, 0, r1.stderr)
            app_strings = _run([str(LLVM_STRINGS), str(app_obj)]).stdout.replace("\\", "/")
            self.assertIn("app.cpp", app_strings)
            self.assertNotIn("consumer", app_strings)
            self.assertNotIn("Resolute-SDK", app_strings)

            # Compile a synthetic probe using a #line directive under the SDK root (no repo files touched)
            sdk_probe = base / "sdk_probe.cpp"
            sdk_probe.write_text(
                f'#line 1 "{ROOT.as_posix()}/shared/resolute-ui/src/probe.cpp"\n'
                "extern const char* const kSdk = __FILE__;\n",
                encoding="utf-8",
            )
            sdk_obj = base / "cons_sdk.o"
            r2 = _run([str(CLANGXX_EXE), "-std=c++23", "-O2", "-c", *prefix_flags, sdk_probe.as_posix(), "-o", str(sdk_obj)])
            self.assertEqual(r2.returncode, 0, r2.stderr)
            sdk_strings = _run([str(LLVM_STRINGS), str(sdk_obj)]).stdout.replace("\\", "/")
            self.assertIn("sdk/shared/resolute-ui/src/probe.cpp", sdk_strings)
            self.assertNotIn("Resolute-SDK", sdk_strings)
            self.assertNotIn("consumer", sdk_strings)

            # Standalone via Windows junction: no ./sdk map is added
            if sys.platform == "win32":
                junc = base / "Resolute (Junction)"
                mk = _run(["cmd", "/c", "mklink", "/J", str(junc), str(ROOT)])
                self.assertEqual(mk.returncode, 0, mk.stdout + mk.stderr)
                try:
                    junc_deps = base / "junc_deps"
                    src_lunasvg = ROOT / "build" / "deps" / "release" / "lunasvg-src"
                    if not src_lunasvg.is_dir():
                        src_lunasvg = ROOT / "build" / "deps" / "debug" / "lunasvg-src"
                    if src_lunasvg.is_dir():
                        shutil.copytree(src_lunasvg, junc_deps / "lunasvg-src", ignore=shutil.ignore_patterns(".git"))
                        junc_build = base / "junc_build"
                        jr = self._configure(
                            junc,
                            junc_build,
                            [
                                "-DCMAKE_BUILD_TYPE=Release",
                                f"-DFETCHCONTENT_BASE_DIR={junc_deps.as_posix()}",
                                "-DFETCHCONTENT_UPDATES_DISCONNECTED=ON",
                            ],
                        )
                        self.assertEqual(jr.returncode, 0, jr.stdout + jr.stderr)
                        jcc = json.loads((junc_build / "compile_commands.json").read_text(encoding="utf-8"))
                        jtheme = [e for e in jcc if e["file"].replace("\\", "/").endswith("shared/resolute-ui/src/theme.cpp")][0]["command"]
                        jflags = [
                            tok.strip('"')
                            for tok in shlex.split(jtheme, posix=False)
                            if tok.strip('"').startswith("-ffile-prefix-map=")
                        ]
                        self.assertFalse(any("./sdk" in f for f in jflags), jflags)
                        jprobe = base / "junc_probe.cpp"
                        jprobe.write_text(
                            f'#line 1 "{junc.as_posix()}/shared/resolute-ui/src/probe.cpp"\n'
                            "extern const char* const kJunc = __FILE__;\n",
                            encoding="utf-8",
                        )
                        jobj = base / "junc_probe.o"
                        r3 = _run([str(CLANGXX_EXE), "-std=c++23", "-O2", "-c", *jflags, jprobe.as_posix(), "-o", str(jobj)])
                        self.assertEqual(r3.returncode, 0, r3.stderr)
                        jstrings = _run([str(LLVM_STRINGS), str(jobj)]).stdout.replace("\\", "/")
                        self.assertIn("shared/resolute-ui/src/probe.cpp", jstrings)
                        self.assertNotIn("Resolute (Junction)", jstrings)
                        self.assertNotIn("Resolute-SDK", jstrings)
                finally:
                    _run(["cmd", "/c", "rmdir", str(junc)])
                    _rmtree_force(base / "junc_deps")

    def test_link_policy_refuses_equals_in_path(self):
        with tempfile.TemporaryDirectory() as tmp:
            base = pathlib.Path(tmp)
            eq_src = base / "team=one" / "app"
            eq_src.mkdir(parents=True)
            (eq_src / "app.cpp").write_text("int main() { return 0; }\n", encoding="utf-8")
            (eq_src / "CMakeLists.txt").write_text(
                "cmake_minimum_required(VERSION 3.25)\n"
                "project(EqPathTest LANGUAGES CXX)\n"
                f'include("{ROOT.as_posix()}/cmake/ResoluteSdk.cmake")\n'
                "add_library(EqLib STATIC app.cpp)\n"
                "resolute_set_warnings(EqLib)\n"
                "resolute_assert_warnings_complete()\n",
                encoding="utf-8",
            )
            res = self._configure(eq_src, base / "eq_build", ["-DCMAKE_BUILD_TYPE=Release"])
            self.assertNotEqual(res.returncode, 0)
            self.assertIn("ResoluteLinkPolicy", res.stdout + res.stderr)
            self.assertIn("=", res.stdout + res.stderr)

    def test_root_cmakelists_respects_cmake_build_type_env(self):
        src_lunasvg = ROOT / "build" / "deps" / "debug" / "lunasvg-src"
        if not src_lunasvg.is_dir():
            src_lunasvg = ROOT / "build" / "deps" / "release" / "lunasvg-src"
        if not src_lunasvg.is_dir():
            self.skipTest("pre-fetched lunasvg-src under build/deps/ is required for offline env test")
        with tempfile.TemporaryDirectory() as tmp:
            base = pathlib.Path(tmp)
            deps = base / "deps"
            shutil.copytree(src_lunasvg, deps / "lunasvg-src", ignore=shutil.ignore_patterns(".git"))
            build_dir = base / "env_debug_build"
            env = os.environ.copy()
            env["CMAKE_BUILD_TYPE"] = "Debug"
            try:
                res = self._configure(
                    ROOT,
                    build_dir,
                    [
                        f"-DFETCHCONTENT_BASE_DIR={deps.as_posix()}",
                        "-DFETCHCONTENT_UPDATES_DISCONNECTED=ON",
                    ],
                    env=env,
                )
                self.assertEqual(res.returncode, 0, res.stdout + res.stderr)
                cache = (build_dir / "CMakeCache.txt").read_text(encoding="utf-8")
                self.assertIn("CMAKE_BUILD_TYPE:STRING=Debug", cache)
            finally:
                _rmtree_force(deps)


if __name__ == "__main__":
    unittest.main()
