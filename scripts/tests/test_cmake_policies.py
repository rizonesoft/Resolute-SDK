"""Regression tests for Resolute-SDK CMake policies and root CMakeLists.txt."""

import json
import os
import pathlib
import re
import shlex
import shutil
import signal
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
PROBE_RE = re.compile(r"PROBE_START:(.*?):PROBE_END")


def _kill_tree(pid):
    if sys.platform == "win32":
        subprocess.run(
            ["taskkill", "/F", "/T", "/PID", str(pid)],
            capture_output=True,
            timeout=15,
            creationflags=CREATE_NO_WINDOW,
        )
    else:
        try:
            os.killpg(os.getpgid(pid), signal.SIGKILL)
        except ProcessLookupError:
            pass


def _run(argv, *, env=None, cwd=None, timeout=120):
    kwargs = {
        "stdout": subprocess.PIPE,
        "stderr": subprocess.PIPE,
        "text": True,
        "env": env,
        "cwd": cwd,
    }
    if sys.platform == "win32":
        kwargs["creationflags"] = CREATE_NO_WINDOW
    else:
        kwargs["start_new_session"] = True
    proc = subprocess.Popen(argv, **kwargs)
    try:
        stdout, stderr = proc.communicate(timeout=timeout)
    except subprocess.TimeoutExpired:
        _kill_tree(proc.pid)
        proc.communicate()
        raise
    return subprocess.CompletedProcess(argv, proc.returncode, stdout, stderr)


def _rmtree_force(path):
    if not path.exists():
        return
    if sys.platform == "win32":
        _run(["cmd", "/c", "rmdir", "/s", "/q", str(path)])
    else:
        shutil.rmtree(path, ignore_errors=True)


def _extract_probe_paths(obj_path):
    res = _run([str(LLVM_STRINGS), str(obj_path)])
    if res.returncode != 0:
        raise AssertionError(f"llvm-strings failed: {res.stderr}")
    return [m.replace("\\", "/") for m in PROBE_RE.findall(res.stdout)]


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

    def _prefix_flags_from_cc(self, build_dir, suffix):
        cc = json.loads((build_dir / "compile_commands.json").read_text(encoding="utf-8"))
        matches = [e for e in cc if e["file"].replace("\\", "/").endswith(suffix)]
        self.assertEqual(len(matches), 1, f"expected 1 entry ending with {suffix}, got {len(matches)}")
        return [
            tok.strip('"')
            for tok in shlex.split(matches[0]["command"], posix=False)
            if tok.strip('"').startswith("-ffile-prefix-map=")
        ]

    def _compile_probe(self, prefix_flags, line_path, work_dir, name):
        src = work_dir / f"{name}.cpp"
        obj = work_dir / f"{name}.o"
        src.write_text(
            f'#line 1 "{line_path}"\n'
            'extern const char kProbe[] = "PROBE_START:" __FILE__ ":PROBE_END";\n',
            encoding="utf-8",
        )
        res = _run([str(CLANGXX_EXE), "-std=c++23", "-O2", "-c", *prefix_flags, src.as_posix(), "-o", str(obj)])
        self.assertEqual(res.returncode, 0, res.stderr)
        return _extract_probe_paths(obj)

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

    def test_link_policy_exact_prefix_maps_all_four_cases(self):
        with tempfile.TemporaryDirectory() as tmp:
            base = pathlib.Path(tmp)

            # 1 & 2: Consumer beside SDK (consumer source + consumer SDK source)
            cons = base / "consumer"
            cons.mkdir()
            (cons / "app.cpp").write_text("int app_stub() { return 0; }\n", encoding="utf-8")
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
            cons_flags = self._prefix_flags_from_cc(cons_build, "app.cpp")
            self.assertIn(f"-ffile-prefix-map={cons.as_posix()}=.", cons_flags)
            self.assertIn(f"-ffile-prefix-map={ROOT.as_posix()}=./sdk", cons_flags)

            app_paths = self._compile_probe(cons_flags, f"{cons.as_posix()}/src/app.cpp", base, "cons_app")
            self.assertEqual(app_paths, ["src/app.cpp"])

            sdk_paths = self._compile_probe(
                cons_flags, f"{ROOT.as_posix()}/shared/resolute-ui/src/probe.cpp", base, "cons_sdk"
            )
            self.assertEqual(sdk_paths, ["sdk/shared/resolute-ui/src/probe.cpp"])

            # 3 & 4: Standalone SDK root (ordinary spelling + Windows junction spelling), offline with zero deps cache
            standalone = base / "standalone_sdk"
            shutil.copytree(ROOT / "cmake", standalone / "cmake")
            (standalone / "shared" / "resolute-ui" / "src").mkdir(parents=True)
            (standalone / "shared" / "resolute-ui" / "src" / "stub.cpp").write_text(
                "int stub() { return 0; }\n", encoding="utf-8"
            )
            (standalone / "CMakeLists.txt").write_text(
                "cmake_minimum_required(VERSION 3.25)\n"
                "project(StandalonePrefixTest LANGUAGES CXX)\n"
                'include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/ResoluteSdk.cmake")\n'
                "add_library(StubLib STATIC shared/resolute-ui/src/stub.cpp)\n"
                "resolute_set_warnings(StubLib)\n"
                "resolute_assert_warnings_complete()\n",
                encoding="utf-8",
            )

            # 3: Ordinary standalone checkout
            std_build = base / "std_build"
            sr = self._configure(standalone, std_build, ["-DCMAKE_BUILD_TYPE=Release"])
            self.assertEqual(sr.returncode, 0, sr.stdout + sr.stderr)
            std_flags = self._prefix_flags_from_cc(std_build, "shared/resolute-ui/src/stub.cpp")
            self.assertEqual(std_flags, [f"-ffile-prefix-map={standalone.as_posix()}=."])
            std_paths = self._compile_probe(
                std_flags, f"{standalone.as_posix()}/shared/resolute-ui/src/probe.cpp", base, "std_probe"
            )
            self.assertEqual(std_paths, ["shared/resolute-ui/src/probe.cpp"])

            # 4: Junction standalone checkout (Windows)
            if sys.platform == "win32":
                junc = base / "Resolute (Junction)"
                mk = _run(["cmd", "/c", "mklink", "/J", str(junc), str(standalone)])
                self.assertEqual(mk.returncode, 0, mk.stdout + mk.stderr)
                try:
                    junc_build = base / "junc_build"
                    jr = self._configure(junc, junc_build, ["-DCMAKE_BUILD_TYPE=Release"])
                    self.assertEqual(jr.returncode, 0, jr.stdout + jr.stderr)
                    jflags = self._prefix_flags_from_cc(junc_build, "shared/resolute-ui/src/stub.cpp")
                    self.assertFalse(any("./sdk" in f for f in jflags), jflags)
                    self.assertIn(f"-ffile-prefix-map={junc.as_posix()}=.", jflags)
                    self.assertIn(f"-ffile-prefix-map={standalone.as_posix()}=.", jflags)
                    j_paths = self._compile_probe(
                        jflags, f"{junc.as_posix()}/shared/resolute-ui/src/probe.cpp", base, "junc_probe"
                    )
                    self.assertEqual(j_paths, ["shared/resolute-ui/src/probe.cpp"])
                finally:
                    _run(["cmd", "/c", "rmdir", str(junc)])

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
