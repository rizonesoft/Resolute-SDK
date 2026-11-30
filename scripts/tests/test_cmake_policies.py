"""Regression tests for Resolute-SDK CMake policies and root CMakeLists.txt."""

import ctypes
import ctypes.wintypes as wintypes
import json
import os
import pathlib
import re
import shutil
import signal
import subprocess
import sys
import tempfile
import threading
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[2]
CMAKE_EXE = ROOT / "reskit" / "cmake" / "bin" / "cmake.exe"
CLANG_EXE = ROOT / "reskit" / "llvm-mingw" / "bin" / "clang.exe"
CLANGXX_EXE = ROOT / "reskit" / "llvm-mingw" / "bin" / "clang++.exe"
WINDRES_EXE = ROOT / "reskit" / "llvm-mingw" / "bin" / "llvm-windres.exe"
NINJA_EXE = ROOT / "reskit" / "ninja" / "ninja.exe"
SCCACHE_EXE = ROOT / "reskit" / "sccache" / "sccache.exe"
LLVM_STRINGS = ROOT / "reskit" / "llvm-mingw" / "bin" / "llvm-strings.exe"

REQUIRED_TOOLS = (
    CMAKE_EXE,
    CLANG_EXE,
    CLANGXX_EXE,
    WINDRES_EXE,
    NINJA_EXE,
    SCCACHE_EXE,
    LLVM_STRINGS,
)

CREATE_NO_WINDOW = getattr(subprocess, "CREATE_NO_WINDOW", 0)
PROBE_RE = re.compile(r"PROBE_START:(.*?):PROBE_END")


if sys.platform == "win32":
    _kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
    _JOB_OBJECT_EXTENDED_LIMIT_INFORMATION_CLASS = 9
    _JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE = 0x2000
    _CREATE_SUSPENDED = 0x00000004
    _CREATE_UNICODE_ENVIRONMENT = 0x00000400
    _STARTF_USESTDHANDLES = 0x00000100
    _HANDLE_FLAG_INHERIT = 0x00000001
    _WAIT_OBJECT_0 = 0x00000000
    _WAIT_TIMEOUT = 0x00000102
    _INFINITE = 0xFFFFFFFF

    class _SECURITY_ATTRIBUTES(ctypes.Structure):
        _fields_ = [
            ("nLength", wintypes.DWORD),
            ("lpSecurityDescriptor", wintypes.LPVOID),
            ("bInheritHandle", wintypes.BOOL),
        ]

    class _STARTUPINFOW(ctypes.Structure):
        _fields_ = [
            ("cb", wintypes.DWORD),
            ("lpReserved", wintypes.LPWSTR),
            ("lpDesktop", wintypes.LPWSTR),
            ("lpTitle", wintypes.LPWSTR),
            ("dwX", wintypes.DWORD),
            ("dwY", wintypes.DWORD),
            ("dwXSize", wintypes.DWORD),
            ("dwYSize", wintypes.DWORD),
            ("dwXCountChars", wintypes.DWORD),
            ("dwYCountChars", wintypes.DWORD),
            ("dwFillAttribute", wintypes.DWORD),
            ("dwFlags", wintypes.DWORD),
            ("wShowWindow", wintypes.WORD),
            ("cbReserved2", wintypes.WORD),
            ("lpReserved2", ctypes.POINTER(ctypes.c_byte)),
            ("hStdInput", wintypes.HANDLE),
            ("hStdOutput", wintypes.HANDLE),
            ("hStdError", wintypes.HANDLE),
        ]

    class _PROCESS_INFORMATION(ctypes.Structure):
        _fields_ = [
            ("hProcess", wintypes.HANDLE),
            ("hThread", wintypes.HANDLE),
            ("dwProcessId", wintypes.DWORD),
            ("dwThreadId", wintypes.DWORD),
        ]

    class _JOBOBJECT_BASIC_LIMIT_INFORMATION(ctypes.Structure):
        _fields_ = [
            ("PerProcessUserTimeLimit", ctypes.c_int64),
            ("PerJobUserTimeLimit", ctypes.c_int64),
            ("LimitFlags", wintypes.DWORD),
            ("MinimumWorkingSetSize", ctypes.c_size_t),
            ("MaximumWorkingSetSize", ctypes.c_size_t),
            ("ActiveProcessLimit", wintypes.DWORD),
            ("Affinity", ctypes.c_size_t),
            ("PriorityClass", wintypes.DWORD),
            ("SchedulingClass", wintypes.DWORD),
        ]

    class _IO_COUNTERS(ctypes.Structure):
        _fields_ = [(name, ctypes.c_uint64) for name in (
            "ReadOperationCount", "WriteOperationCount", "OtherOperationCount",
            "ReadTransferCount", "WriteTransferCount", "OtherTransferCount",
        )]

    class _JOBOBJECT_EXTENDED_LIMIT_INFORMATION(ctypes.Structure):
        _fields_ = [
            ("BasicLimitInformation", _JOBOBJECT_BASIC_LIMIT_INFORMATION),
            ("IoInfo", _IO_COUNTERS),
            ("ProcessMemoryLimit", ctypes.c_size_t),
            ("JobMemoryLimit", ctypes.c_size_t),
            ("PeakProcessMemoryUsed", ctypes.c_size_t),
            ("PeakJobMemoryUsed", ctypes.c_size_t),
        ]

    _kernel32.CreateJobObjectW.argtypes = [wintypes.LPVOID, wintypes.LPCWSTR]
    _kernel32.CreateJobObjectW.restype = wintypes.HANDLE
    _kernel32.SetInformationJobObject.argtypes = [wintypes.HANDLE, ctypes.c_int, wintypes.LPVOID, wintypes.DWORD]
    _kernel32.SetInformationJobObject.restype = wintypes.BOOL
    _kernel32.AssignProcessToJobObject.argtypes = [wintypes.HANDLE, wintypes.HANDLE]
    _kernel32.AssignProcessToJobObject.restype = wintypes.BOOL
    _kernel32.TerminateJobObject.argtypes = [wintypes.HANDLE, wintypes.UINT]
    _kernel32.TerminateJobObject.restype = wintypes.BOOL
    _kernel32.TerminateProcess.argtypes = [wintypes.HANDLE, wintypes.UINT]
    _kernel32.TerminateProcess.restype = wintypes.BOOL
    _kernel32.GetCurrentProcess.argtypes = []
    _kernel32.GetCurrentProcess.restype = wintypes.HANDLE
    _kernel32.DuplicateHandle.argtypes = [
        wintypes.HANDLE, wintypes.HANDLE, wintypes.HANDLE,
        ctypes.POINTER(wintypes.HANDLE), wintypes.DWORD, wintypes.BOOL, wintypes.DWORD,
    ]
    _kernel32.DuplicateHandle.restype = wintypes.BOOL
    _kernel32.CloseHandle.argtypes = [wintypes.HANDLE]
    _kernel32.CloseHandle.restype = wintypes.BOOL
    _kernel32.CreatePipe.argtypes = [
        ctypes.POINTER(wintypes.HANDLE),
        ctypes.POINTER(wintypes.HANDLE),
        ctypes.POINTER(_SECURITY_ATTRIBUTES),
        wintypes.DWORD,
    ]
    _kernel32.CreatePipe.restype = wintypes.BOOL
    _kernel32.SetHandleInformation.argtypes = [wintypes.HANDLE, wintypes.DWORD, wintypes.DWORD]
    _kernel32.SetHandleInformation.restype = wintypes.BOOL
    _kernel32.CreateProcessW.argtypes = [
        wintypes.LPCWSTR, wintypes.LPWSTR, wintypes.LPVOID, wintypes.LPVOID,
        wintypes.BOOL, wintypes.DWORD, wintypes.LPVOID, wintypes.LPCWSTR,
        ctypes.POINTER(_STARTUPINFOW), ctypes.POINTER(_PROCESS_INFORMATION),
    ]
    _kernel32.CreateProcessW.restype = wintypes.BOOL
    _kernel32.ResumeThread.argtypes = [wintypes.HANDLE]
    _kernel32.ResumeThread.restype = wintypes.DWORD
    _kernel32.WaitForSingleObject.argtypes = [wintypes.HANDLE, wintypes.DWORD]
    _kernel32.WaitForSingleObject.restype = wintypes.DWORD
    _kernel32.GetExitCodeProcess.argtypes = [wintypes.HANDLE, ctypes.POINTER(wintypes.DWORD)]
    _kernel32.GetExitCodeProcess.restype = wintypes.BOOL
    _kernel32.ReadFile.argtypes = [
        wintypes.HANDLE, wintypes.LPVOID, wintypes.DWORD,
        ctypes.POINTER(wintypes.DWORD), wintypes.LPVOID,
    ]
    _kernel32.ReadFile.restype = wintypes.BOOL

    def _create_kill_on_close_job():
        job = _kernel32.CreateJobObjectW(None, None)
        if not job:
            raise OSError(ctypes.get_last_error(), "CreateJobObjectW failed")
        info = _JOBOBJECT_EXTENDED_LIMIT_INFORMATION()
        info.BasicLimitInformation.LimitFlags = _JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE
        if not _kernel32.SetInformationJobObject(
            job, _JOB_OBJECT_EXTENDED_LIMIT_INFORMATION_CLASS, ctypes.byref(info), ctypes.sizeof(info)
        ):
            err = ctypes.get_last_error()
            _kernel32.CloseHandle(job)
            raise OSError(err, "SetInformationJobObject failed")
        return job

    def _make_pipe():
        sa = _SECURITY_ATTRIBUTES(ctypes.sizeof(_SECURITY_ATTRIBUTES), None, True)
        r_handle = wintypes.HANDLE()
        w_handle = wintypes.HANDLE()
        if not _kernel32.CreatePipe(ctypes.byref(r_handle), ctypes.byref(w_handle), ctypes.byref(sa), 0):
            raise OSError(ctypes.get_last_error(), "CreatePipe failed")
        if not _kernel32.SetHandleInformation(r_handle, _HANDLE_FLAG_INHERIT, 0):
            err = ctypes.get_last_error()
            _kernel32.CloseHandle(r_handle)
            _kernel32.CloseHandle(w_handle)
            raise OSError(err, "SetHandleInformation failed")
        return r_handle.value, w_handle.value

    def _drain_handle(handle, chunks):
        buf = ctypes.create_string_buffer(65536)
        nread = wintypes.DWORD(0)
        while True:
            ok = _kernel32.ReadFile(handle, buf, len(buf), ctypes.byref(nread), None)
            if not ok or nread.value == 0:
                break
            chunks.append(buf.raw[: nread.value])

    def _run_win32(argv, *, env=None, cwd=None, timeout=120):
        """Launch suspended, assign to a kill-on-close Job Object before resuming, and terminate the whole tree."""
        job = _create_kill_on_close_job()
        out_r = out_w = err_r = err_w = None
        h_proc = h_thread = None
        assigned = False
        out_chunks, err_chunks = [], []
        out_t = err_t = None
        try:
            out_r, out_w = _make_pipe()
            err_r, err_w = _make_pipe()
            si = _STARTUPINFOW()
            si.cb = ctypes.sizeof(_STARTUPINFOW)
            si.dwFlags = _STARTF_USESTDHANDLES
            si.hStdOutput = out_w
            si.hStdError = err_w
            pi = _PROCESS_INFORMATION()

            cmdline = subprocess.list2cmdline(argv)
            env_buf = None
            flags = CREATE_NO_WINDOW | _CREATE_SUSPENDED
            if env is not None:
                flags |= _CREATE_UNICODE_ENVIRONMENT
                env_str = "".join(f"{k}={v}\0" for k, v in env.items()) + "\0"
                env_buf = ctypes.create_unicode_buffer(env_str)

            ok = _kernel32.CreateProcessW(
                None,
                ctypes.create_unicode_buffer(cmdline),
                None,
                None,
                True,
                flags,
                env_buf,
                str(cwd) if cwd is not None else None,
                ctypes.byref(si),
                ctypes.byref(pi),
            )
            if not ok:
                raise OSError(ctypes.get_last_error(), f"CreateProcessW failed for {argv[0]}")
            h_proc = pi.hProcess
            h_thread = pi.hThread

            # Close our write ends so reader threads see EOF once the job exits.
            _kernel32.CloseHandle(out_w)
            out_w = None
            _kernel32.CloseHandle(err_w)
            err_w = None

            if not _kernel32.AssignProcessToJobObject(job, h_proc):
                err = ctypes.get_last_error()
                _kernel32.TerminateProcess(h_proc, 1)
                raise OSError(err, "AssignProcessToJobObject failed")
            assigned = True

            out_t = threading.Thread(target=_drain_handle, args=(out_r, out_chunks), daemon=True)
            err_t = threading.Thread(target=_drain_handle, args=(err_r, err_chunks), daemon=True)
            out_t.start()
            err_t.start()

            if _kernel32.ResumeThread(h_thread) == 0xFFFFFFFF:
                raise OSError(ctypes.get_last_error(), "ResumeThread failed")

            wait_ms = _INFINITE if timeout is None else int(timeout * 1000)
            wait_res = _kernel32.WaitForSingleObject(h_proc, wait_ms)
            if wait_res == _WAIT_TIMEOUT:
                _kernel32.TerminateJobObject(job, 1)
                raise subprocess.TimeoutExpired(argv, timeout)
            if wait_res != _WAIT_OBJECT_0:
                raise OSError(ctypes.get_last_error(), "WaitForSingleObject failed")

            # Terminate any lingering descendants before draining pipes so grandchildren cannot hang EOF.
            _kernel32.TerminateJobObject(job, 0)
            out_t.join(timeout=5)
            err_t.join(timeout=5)

            exit_code = wintypes.DWORD(0)
            _kernel32.GetExitCodeProcess(h_proc, ctypes.byref(exit_code))
            stdout = b"".join(out_chunks).decode("utf-8", errors="replace")
            stderr = b"".join(err_chunks).decode("utf-8", errors="replace")
            return subprocess.CompletedProcess(argv, int(exit_code.value), stdout, stderr)
        finally:
            if h_proc and not assigned:
                _kernel32.TerminateProcess(h_proc, 1)
            _kernel32.TerminateJobObject(job, 1)
            _kernel32.CloseHandle(job)
            for h in (out_w, err_w, h_thread, h_proc):
                if h:
                    _kernel32.CloseHandle(h)
            if out_t is not None:
                out_t.join(timeout=2)
            if err_t is not None:
                err_t.join(timeout=2)
            for h in (out_r, err_r):
                if h:
                    _kernel32.CloseHandle(h)


def _run(argv, *, env=None, cwd=None, timeout=120):
    """Run a child command and guarantee atomic whole-tree termination on timeout, interrupt, or teardown."""
    if sys.platform == "win32":
        return _run_win32(argv, env=env, cwd=cwd, timeout=timeout)
    proc = subprocess.Popen(
        argv,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
        env=env,
        cwd=cwd,
        start_new_session=True,
    )
    try:
        stdout, stderr = proc.communicate(timeout=timeout)
        return subprocess.CompletedProcess(argv, proc.returncode, stdout, stderr)
    except BaseException:
        try:
            os.killpg(os.getpgid(proc.pid), signal.SIGKILL)
        except ProcessLookupError:
            pass
        try:
            proc.communicate(timeout=5)
        except subprocess.TimeoutExpired:
            proc.kill()
        raise


def _rmtree_force(path):
    if not path.exists():
        return
    if sys.platform == "win32":
        _run(["cmd", "/c", "rmdir", "/s", "/q", str(path)])
    else:
        shutil.rmtree(path, ignore_errors=True)


def _read_binary_strings(bin_path):
    res = _run([str(LLVM_STRINGS), str(bin_path)])
    if res.returncode != 0:
        raise AssertionError(f"llvm-strings failed: {res.stderr}")
    return res.stdout.replace("\\", "/")


def _read_release_obj_strings(obj_path, work_dir, name, forbidden_roots):
    """Inspect a configured Release ThinLTO bitcode .obj both as LLVM IR and lowered native COFF .o.

    Upstream Clang 23 writes the driver's input filename verbatim into the LLVM IR header lines
    (`; ModuleID =` and `source_filename =`) before `-ffile-prefix-map` applies; those header lines
    are never emitted into native COFF objects or PE executables. Every other line of the IR
    (globals, `!DIFile`, debug metadata) and every byte of the lowered COFF object must be free
    of checkout roots.
    """
    ir_res = _run([str(CLANGXX_EXE), "-x", "ir", str(obj_path), "-S", "-emit-llvm", "-o", "-"])
    if ir_res.returncode != 0:
        raise AssertionError(f"clang++ -x ir -S -emit-llvm failed for {obj_path}: {ir_res.stderr}")
    ir_body = "\n".join(
        line for line in ir_res.stdout.replace("\\", "/").splitlines()
        if not line.startswith("; ModuleID = ") and not line.startswith("source_filename = ")
    )
    for root_text in forbidden_roots:
        if root_text in ir_body:
            raise AssertionError(f"checkout root {root_text!r} leaked into LLVM IR body of {obj_path}")

    native_obj = work_dir / f"{name}_native.o"
    res = _run([str(CLANGXX_EXE), "-x", "ir", str(obj_path), "-c", "-o", str(native_obj)])
    if res.returncode != 0:
        raise AssertionError(f"clang++ -x ir -c failed for {obj_path}: {res.stderr}")
    return _read_binary_strings(native_obj)


class CMakePolicyTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if sys.platform != "win32":
            raise unittest.SkipTest("Resolute-SDK CMake policy tests require Windows")
        missing = [str(p) for p in REQUIRED_TOOLS if not p.is_file()]
        if missing:
            raise AssertionError(
                "missing pinned toolchain executable(s) under reskit/ (run `pwsh scripts/bootstrap.ps1`): "
                + ", ".join(missing)
            )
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

    def _build(self, build_dir):
        return _run([str(CMAKE_EXE), "--build", str(build_dir)])

    def test_run_kills_grandchild_on_timeout(self):
        """Regression for whole-tree termination: a grandchild spawned by a timed-out child is killed too."""
        with tempfile.TemporaryDirectory() as tmp:
            pid_file = pathlib.Path(tmp) / "grandchild.pid"
            code = (
                "import pathlib, subprocess, sys, time; "
                f"p = subprocess.Popen([sys.executable, '-c', 'import time; time.sleep(60)'], "
                f"creationflags={CREATE_NO_WINDOW}); "
                f"pathlib.Path({str(pid_file)!r}).write_text(str(p.pid), encoding='utf-8'); "
                "time.sleep(60)"
            )
            with self.assertRaises(subprocess.TimeoutExpired):
                _run([sys.executable, "-c", code], timeout=2)
            self.assertTrue(pid_file.is_file(), "grandchild did not start before timeout")
            gpid = int(pid_file.read_text(encoding="utf-8").strip())
            if sys.platform == "win32":
                chk = _run(["tasklist", "/FI", f"PID eq {gpid}", "/NH"])
                self.assertEqual(chk.returncode, 0, f"tasklist query failed: {chk.stderr}")
                self.assertTrue(chk.stdout.strip(), "tasklist returned empty stdout")
                self.assertNotIn(str(gpid), chk.stdout, f"grandchild PID {gpid} survived timeout")

    def test_run_terminates_unassigned_child_on_job_assign_failure(self):
        """Regression: if AssignProcessToJobObject fails, the created suspended child actually terminates."""
        from unittest import mock

        real_create = _kernel32.CreateProcessW
        retained = []

        def spy_create(*args):
            ok = real_create(*args)
            if ok:
                # args[-1] is ctypes.byref(pi); duplicate hProcess so we can wait on it after _run_win32 closes its handle
                pi = args[-1]._obj
                dup = wintypes.HANDLE()
                cur = _kernel32.GetCurrentProcess()
                _DUPLICATE_SAME_ACCESS = 0x00000002
                if _kernel32.DuplicateHandle(cur, pi.hProcess, cur, ctypes.byref(dup), 0, False, _DUPLICATE_SAME_ACCESS):
                    retained.append(dup.value)
            return ok

        try:
            with mock.patch.object(_kernel32, "CreateProcessW", side_effect=spy_create), mock.patch.object(
                _kernel32, "AssignProcessToJobObject", return_value=0
            ):
                with self.assertRaises(OSError) as ctx:
                    _run_win32([sys.executable, "-c", "import time; time.sleep(60)"], timeout=5)
            self.assertIn("AssignProcessToJobObject failed", str(ctx.exception))
            self.assertEqual(len(retained), 1, "expected one created child process handle")
            wait_res = _kernel32.WaitForSingleObject(retained[0], 5000)
            self.assertEqual(wait_res, _WAIT_OBJECT_0, "suspended child did not terminate after AssignProcessToJobObject failure")
            exit_code = wintypes.DWORD(0)
            self.assertTrue(_kernel32.GetExitCodeProcess(retained[0], ctypes.byref(exit_code)))
            self.assertEqual(int(exit_code.value), 1)
        finally:
            for h in retained:
                _kernel32.TerminateProcess(h, 1)
                _kernel32.CloseHandle(h)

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
        """Build real Release (ThinLTO) binaries with physical sources inside each checkout and scan the full binary."""
        with tempfile.TemporaryDirectory() as tmp:
            base = pathlib.Path(tmp)

            # Standalone SDK checkout copy (policies + one physical source inside shared/resolute-ui/src/)
            standalone = base / "standalone_sdk"
            shutil.copytree(ROOT / "cmake", standalone / "cmake")
            sdk_src_dir = standalone / "shared" / "resolute-ui" / "src"
            sdk_src_dir.mkdir(parents=True)
            (sdk_src_dir / "probe.cpp").write_text(
                'extern "C" const char* sdk_probe_path() { return "PROBE_START:" __FILE__ ":PROBE_END"; }\n',
                encoding="utf-8",
            )
            (standalone / "shared" / "resolute-ui" / "main.cpp").write_text(
                '#include <cstdio>\n'
                'extern "C" const char* sdk_probe_path();\n'
                "int main() { std::puts(sdk_probe_path()); return 0; }\n",
                encoding="utf-8",
            )
            (standalone / "CMakeLists.txt").write_text(
                "cmake_minimum_required(VERSION 3.25)\n"
                "project(StandaloneReleaseProbe LANGUAGES CXX)\n"
                'include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/ResoluteSdk.cmake")\n'
                "add_executable(std_probe shared/resolute-ui/src/probe.cpp shared/resolute-ui/main.cpp)\n"
                "resolute_set_warnings(std_probe)\n"
                "resolute_assert_warnings_complete()\n",
                encoding="utf-8",
            )

            # 1: Ordinary standalone Release object + linked executable (with configured -flto=thin)
            std_build = base / "std_build"
            sr = self._configure(standalone, std_build, ["-DCMAKE_BUILD_TYPE=Release"])
            self.assertEqual(sr.returncode, 0, sr.stdout + sr.stderr)
            sb = self._build(std_build)
            self.assertEqual(sb.returncode, 0, sb.stdout + sb.stderr)
            std_objs = list(std_build.rglob("probe.cpp.obj"))
            self.assertEqual(len(std_objs), 1, f"expected 1 probe.cpp.obj under {std_build}")
            std_forbidden = ["standalone_sdk", standalone.as_posix()]
            std_obj_strings = _read_release_obj_strings(std_objs[0], base, "std_obj", std_forbidden)
            self.assertEqual(PROBE_RE.findall(std_obj_strings), ["shared/resolute-ui/src/probe.cpp"])
            for root_text in std_forbidden:
                self.assertNotIn(root_text, std_obj_strings)
            std_strings = _read_binary_strings(std_build / "std_probe.exe")
            self.assertEqual(PROBE_RE.findall(std_strings), ["shared/resolute-ui/src/probe.cpp"])
            for root_text in std_forbidden:
                self.assertNotIn(root_text, std_strings)

            # 2: Windows junction standalone Release object + linked executable (with configured -flto=thin)
            if sys.platform == "win32":
                junc = base / "Resolute (Junction)"
                mk = _run(["cmd", "/c", "mklink", "/J", str(junc), str(standalone)])
                self.assertEqual(mk.returncode, 0, mk.stdout + mk.stderr)
                try:
                    junc_build = base / "junc_build"
                    jr = self._configure(junc, junc_build, ["-DCMAKE_BUILD_TYPE=Release"])
                    self.assertEqual(jr.returncode, 0, jr.stdout + jr.stderr)
                    jb = self._build(junc_build)
                    self.assertEqual(jb.returncode, 0, jb.stdout + jb.stderr)
                    j_objs = list(junc_build.rglob("probe.cpp.obj"))
                    self.assertEqual(len(j_objs), 1, f"expected 1 probe.cpp.obj under {junc_build}")
                    j_forbidden = ["Resolute (Junction)", "standalone_sdk", junc.as_posix()]
                    j_obj_strings = _read_release_obj_strings(j_objs[0], base, "junc_obj", j_forbidden)
                    self.assertEqual(PROBE_RE.findall(j_obj_strings), ["shared/resolute-ui/src/probe.cpp"])
                    for root_text in j_forbidden:
                        self.assertNotIn(root_text, j_obj_strings)
                    j_strings = _read_binary_strings(junc_build / "std_probe.exe")
                    self.assertEqual(PROBE_RE.findall(j_strings), ["shared/resolute-ui/src/probe.cpp"])
                    for root_text in j_forbidden:
                        self.assertNotIn(root_text, j_strings)
                finally:
                    _run(["cmd", "/c", "rmdir", str(junc)])

            # 3 & 4: Sibling consumer Release objects + linked executable compiling physical consumer + physical SDK sources
            cons = base / "consumer_app"
            (cons / "src").mkdir(parents=True)
            (cons / "src" / "app.cpp").write_text(
                '#include <cstdio>\n'
                'extern "C" const char* sdk_probe_path();\n'
                'extern "C" const char* app_probe_path() { return "PROBE_START:" __FILE__ ":PROBE_END"; }\n'
                "int main() { std::puts(app_probe_path()); std::puts(sdk_probe_path()); return 0; }\n",
                encoding="utf-8",
            )
            (cons / "CMakeLists.txt").write_text(
                "cmake_minimum_required(VERSION 3.25)\n"
                "project(ConsumerReleaseProbe LANGUAGES CXX)\n"
                f'include("{standalone.as_posix()}/cmake/ResoluteSdk.cmake")\n'
                f'add_executable(cons_probe src/app.cpp "{standalone.as_posix()}/shared/resolute-ui/src/probe.cpp")\n'
                "resolute_set_warnings(cons_probe)\n"
                "resolute_assert_warnings_complete()\n",
                encoding="utf-8",
            )
            cons_build = base / "cons_build"
            cr = self._configure(cons, cons_build, ["-DCMAKE_BUILD_TYPE=Release"])
            self.assertEqual(cr.returncode, 0, cr.stdout + cr.stderr)
            cb = self._build(cons_build)
            self.assertEqual(cb.returncode, 0, cb.stdout + cb.stderr)
            cons_app_objs = list(cons_build.rglob("app.cpp.obj"))
            cons_sdk_objs = list(cons_build.rglob("probe.cpp.obj"))
            self.assertEqual(len(cons_app_objs), 1)
            self.assertEqual(len(cons_sdk_objs), 1)
            cons_forbidden = ["consumer_app", "standalone_sdk", cons.as_posix(), standalone.as_posix()]
            cons_app_obj_s = _read_release_obj_strings(cons_app_objs[0], base, "cons_app_obj", cons_forbidden)
            cons_sdk_obj_s = _read_release_obj_strings(cons_sdk_objs[0], base, "cons_sdk_obj", cons_forbidden)
            self.assertEqual(PROBE_RE.findall(cons_app_obj_s), ["src/app.cpp"])
            self.assertEqual(PROBE_RE.findall(cons_sdk_obj_s), ["sdk/shared/resolute-ui/src/probe.cpp"])
            for obj_s in (cons_app_obj_s, cons_sdk_obj_s):
                for root_text in cons_forbidden:
                    self.assertNotIn(root_text, obj_s)
            cons_strings = _read_binary_strings(cons_build / "cons_probe.exe")
            self.assertEqual(
                sorted(PROBE_RE.findall(cons_strings)),
                ["sdk/shared/resolute-ui/src/probe.cpp", "src/app.cpp"],
            )
            self.assertNotIn("consumer_app", cons_strings)
            self.assertNotIn("standalone_sdk", cons_strings)
            self.assertNotIn(cons.as_posix(), cons_strings)
            self.assertNotIn(standalone.as_posix(), cons_strings)

            # 5: Nested <consumer>/sdk layout (overlapping prefix maps: <consumer>=. and <consumer>/sdk=./sdk)
            nested_cons = base / "nested_consumer"
            (nested_cons / "src").mkdir(parents=True)
            nested_sdk = nested_cons / "sdk"
            shutil.copytree(standalone, nested_sdk)
            (nested_cons / "src" / "app.cpp").write_text(
                '#include <cstdio>\n'
                'extern "C" const char* sdk_probe_path();\n'
                'extern "C" const char* app_probe_path() { return "PROBE_START:" __FILE__ ":PROBE_END"; }\n'
                "int main() { std::puts(app_probe_path()); std::puts(sdk_probe_path()); return 0; }\n",
                encoding="utf-8",
            )
            (nested_cons / "CMakeLists.txt").write_text(
                "cmake_minimum_required(VERSION 3.25)\n"
                "project(NestedConsumerReleaseProbe LANGUAGES CXX)\n"
                'include("${CMAKE_CURRENT_SOURCE_DIR}/sdk/cmake/ResoluteSdk.cmake")\n'
                "add_executable(nested_probe src/app.cpp sdk/shared/resolute-ui/src/probe.cpp)\n"
                "resolute_set_warnings(nested_probe)\n"
                "resolute_assert_warnings_complete()\n",
                encoding="utf-8",
            )
            nested_build = base / "nested_build"
            nr = self._configure(nested_cons, nested_build, ["-DCMAKE_BUILD_TYPE=Release"])
            self.assertEqual(nr.returncode, 0, nr.stdout + nr.stderr)
            nb = self._build(nested_build)
            self.assertEqual(nb.returncode, 0, nb.stdout + nb.stderr)
            nested_app_objs = list(nested_build.rglob("app.cpp.obj"))
            nested_sdk_objs = list(nested_build.rglob("probe.cpp.obj"))
            self.assertEqual(len(nested_app_objs), 1)
            self.assertEqual(len(nested_sdk_objs), 1)
            nested_forbidden = ["nested_consumer", nested_cons.as_posix()]
            nested_app_s = _read_release_obj_strings(nested_app_objs[0], base, "nested_app_obj", nested_forbidden)
            nested_sdk_s = _read_release_obj_strings(nested_sdk_objs[0], base, "nested_sdk_obj", nested_forbidden)
            self.assertEqual(PROBE_RE.findall(nested_app_s), ["src/app.cpp"])
            self.assertEqual(PROBE_RE.findall(nested_sdk_s), ["sdk/shared/resolute-ui/src/probe.cpp"])
            nested_exe_s = _read_binary_strings(nested_build / "nested_probe.exe")
            self.assertEqual(
                sorted(PROBE_RE.findall(nested_exe_s)),
                ["sdk/shared/resolute-ui/src/probe.cpp", "src/app.cpp"],
            )
            for text_blob in (nested_app_s, nested_sdk_s, nested_exe_s):
                for root_text in nested_forbidden:
                    self.assertNotIn(root_text, text_blob)

    def test_configured_presets_pin_tools_sccache_deps_and_ctest(self):
        """Read back resolved tools, sccache compile rules, isolated deps, and CTestTestfile.cmake from both preset trees."""
        for preset, build_type, expect_lto in (("debug", "Debug", False), ("release", "Release", True)):
            bdir = ROOT / "build" / preset
            cache_path = bdir / "CMakeCache.txt"
            ninja_path = bdir / "build.ninja"
            cc_path = bdir / "compile_commands.json"
            ctest_file = bdir / "CTestTestfile.cmake"
            for required in (cache_path, ninja_path, cc_path, ctest_file):
                self.assertTrue(required.is_file(), f"preset {preset} missing {required} (run cmake --preset {preset})")

            cache = {}
            for line in cache_path.read_text(encoding="utf-8").splitlines():
                m = re.match(r"^([A-Za-z0-9_]+):[^=]+=(.*)$", line)
                if m:
                    cache[m.group(1)] = m.group(2).replace("\\", "/")
            self.assertEqual(cache.get("CMAKE_BUILD_TYPE"), build_type)
            self.assertEqual(cache.get("CMAKE_C_COMPILER"), CLANG_EXE.as_posix())
            self.assertEqual(cache.get("CMAKE_CXX_COMPILER"), CLANGXX_EXE.as_posix())
            self.assertEqual(cache.get("CMAKE_RC_COMPILER"), WINDRES_EXE.as_posix())
            self.assertEqual(cache.get("CMAKE_MAKE_PROGRAM"), NINJA_EXE.as_posix())
            self.assertEqual(cache.get("CMAKE_C_COMPILER_LAUNCHER"), SCCACHE_EXE.as_posix())
            self.assertEqual(cache.get("CMAKE_CXX_COMPILER_LAUNCHER"), SCCACHE_EXE.as_posix())
            self.assertEqual(cache.get("FETCHCONTENT_BASE_DIR"), (ROOT / "build" / "deps" / preset).as_posix())
            self.assertEqual(cache.get("FETCHCONTENT_UPDATES_DISCONNECTED"), "ON")
            self.assertEqual(cache.get("CMAKE_EXPORT_COMPILE_COMMANDS"), "ON")

            rules_path = bdir / "CMakeFiles" / "rules.ninja"
            self.assertTrue(rules_path.is_file(), f"preset {preset} missing {rules_path}")
            rules_text = rules_path.read_text(encoding="utf-8").replace("\\", "/")
            self.assertIn(
                f"command = ${{LAUNCHER}}${{CODE_CHECK}}{CLANGXX_EXE.as_posix()}",
                rules_text,
                f"preset {preset} rules.ninja CXX_COMPILER rule does not invoke pinned clang++ with LAUNCHER",
            )
            ninja_text = ninja_path.read_text(encoding="utf-8").replace("\\", "/")
            self.assertIn(
                f"LAUNCHER = {SCCACHE_EXE.as_posix()}",
                ninja_text,
                f"preset {preset} build.ninja does not bind LAUNCHER to pinned sccache.exe",
            )

            cc = json.loads(cc_path.read_text(encoding="utf-8"))
            theme = [e for e in cc if e["file"].replace("\\", "/").endswith("shared/resolute-ui/src/theme.cpp")]
            self.assertEqual(len(theme), 1, f"preset {preset} compile_commands.json missing theme.cpp")
            self.assertEqual("-flto=thin" in theme[0]["command"], expect_lto)

        # Negative CTest check: omitting enable_testing() must omit top-level CTestTestfile.cmake
        with tempfile.TemporaryDirectory() as tmp:
            base = pathlib.Path(tmp)
            src = base / "no_ctest_src"
            src.mkdir()
            (src / "a.cpp").write_text("int a() { return 0; }\n", encoding="utf-8")
            (src / "CMakeLists.txt").write_text(
                "cmake_minimum_required(VERSION 3.25)\n"
                "project(NoCTest LANGUAGES CXX)\n"
                "add_library(ALib STATIC a.cpp)\n",
                encoding="utf-8",
            )
            bdir = base / "no_ctest_build"
            res = self._configure(src, bdir, ["-DCMAKE_BUILD_TYPE=Debug"])
            self.assertEqual(res.returncode, 0, res.stdout + res.stderr)
            self.assertFalse((bdir / "CTestTestfile.cmake").exists())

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
        self.assertTrue(
            src_lunasvg.is_dir(),
            "pre-fetched lunasvg-src under build/deps/{debug,release}/ is required (run cmake --preset debug first)",
        )
        with tempfile.TemporaryDirectory() as tmp:
            base = pathlib.Path(tmp)
            lunasvg_copy = base / "lunasvg_local"
            shutil.copytree(src_lunasvg, lunasvg_copy, ignore=shutil.ignore_patterns(".git"))
            build_dir = base / "env_debug_build"
            env = os.environ.copy()
            env["CMAKE_BUILD_TYPE"] = "Debug"
            res = self._configure(
                ROOT,
                build_dir,
                [
                    f"-DFETCHCONTENT_SOURCE_DIR_LUNASVG={lunasvg_copy.as_posix()}",
                    "-DFETCHCONTENT_FULLY_DISCONNECTED=ON",
                ],
                env=env,
            )
            self.assertEqual(res.returncode, 0, res.stdout + res.stderr)
            cache = (build_dir / "CMakeCache.txt").read_text(encoding="utf-8")
            self.assertIn("CMAKE_BUILD_TYPE:STRING=Debug", cache)


if __name__ == "__main__":
    unittest.main()
