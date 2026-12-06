"""Regression tests for Resolute-SDK CMake policies and root CMakeLists.txt."""

import contextlib
import ctypes
import ctypes.wintypes as wintypes
import json
import os
import pathlib
import re
import shutil
import signal
import stat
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


def _scratch_base():
    override = os.environ.get("RESOLUTE_TEST_SCRATCH")
    if override and pathlib.Path(override).is_dir():
        return override
    r_scratch = pathlib.Path(r"R:\scratch")
    if r_scratch.is_dir():
        return str(r_scratch)
    return None


def _chmod_and_retry(func, path, _exc):
    os.chmod(path, stat.S_IWRITE | stat.S_IREAD)
    func(path)


@contextlib.contextmanager
def _tempdir():
    base = _scratch_base()
    path = pathlib.Path(tempfile.mkdtemp(prefix="resolute-cmake-test-", dir=base)).resolve()
    try:
        yield path
    finally:
        if path.exists():
            shutil.rmtree(path, onexc=_chmod_and_retry)


if sys.platform == "win32":
    _kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
    _JOB_OBJECT_EXTENDED_LIMIT_INFORMATION_CLASS = 9
    _JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE = 0x2000
    _CREATE_SUSPENDED = 0x00000004
    _CREATE_UNICODE_ENVIRONMENT = 0x00000400
    _EXTENDED_STARTUPINFO_PRESENT = 0x00080000
    _PROC_THREAD_ATTRIBUTE_HANDLE_LIST = 0x00020002
    _PROC_THREAD_ATTRIBUTE_JOB_LIST = 0x0002000D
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

    class _STARTUPINFOEXW(ctypes.Structure):
        _fields_ = [
            ("StartupInfo", _STARTUPINFOW),
            ("lpAttributeList", wintypes.LPVOID),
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
    _kernel32.InitializeProcThreadAttributeList.argtypes = [
        wintypes.LPVOID, wintypes.DWORD, wintypes.DWORD, ctypes.POINTER(ctypes.c_size_t)
    ]
    _kernel32.InitializeProcThreadAttributeList.restype = wintypes.BOOL
    _kernel32.UpdateProcThreadAttribute.argtypes = [
        wintypes.LPVOID, wintypes.DWORD, ctypes.c_size_t, wintypes.LPVOID,
        ctypes.c_size_t, wintypes.LPVOID, wintypes.LPVOID,
    ]
    _kernel32.UpdateProcThreadAttribute.restype = wintypes.BOOL
    _kernel32.DeleteProcThreadAttributeList.argtypes = [wintypes.LPVOID]
    _kernel32.DeleteProcThreadAttributeList.restype = None
    _kernel32.CreateProcessW.argtypes = [
        wintypes.LPCWSTR, wintypes.LPWSTR, wintypes.LPVOID, wintypes.LPVOID,
        wintypes.BOOL, wintypes.DWORD, wintypes.LPVOID, wintypes.LPCWSTR,
        wintypes.LPVOID, ctypes.POINTER(_PROCESS_INFORMATION),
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
    _kernel32.CancelIoEx.argtypes = [wintypes.HANDLE, wintypes.LPVOID]
    _kernel32.CancelIoEx.restype = wintypes.BOOL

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
        """Launch suspended with explicit HANDLE_LIST (out_w, err_w only) and a kill-on-close Job Object."""
        job = _create_kill_on_close_job()
        out_r = out_w = err_r = err_w = None
        h_proc = h_thread = None
        assigned = False
        attr_buf = None
        attr_initialized = False
        out_chunks, err_chunks = [], []
        out_t = err_t = None
        try:
            out_r, out_w = _make_pipe()
            err_r, err_w = _make_pipe()

            # Restrict handle inheritance strictly to our stdout/stderr pipe write ends
            # and assign the process to the kill-on-close Job Object atomically at creation.
            handle_array = (wintypes.HANDLE * 2)(out_w, err_w)
            job_array = (wintypes.HANDLE * 1)(job)
            attr_size = ctypes.c_size_t(0)
            _kernel32.InitializeProcThreadAttributeList(None, 2, 0, ctypes.byref(attr_size))
            attr_buf = ctypes.create_string_buffer(attr_size.value)
            if not _kernel32.InitializeProcThreadAttributeList(attr_buf, 2, 0, ctypes.byref(attr_size)):
                raise OSError(ctypes.get_last_error(), "InitializeProcThreadAttributeList failed")
            attr_initialized = True
            if not _kernel32.UpdateProcThreadAttribute(
                attr_buf,
                0,
                _PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                handle_array,
                ctypes.sizeof(handle_array),
                None,
                None,
            ):
                raise OSError(ctypes.get_last_error(), "UpdateProcThreadAttribute(HANDLE_LIST) failed")
            if not _kernel32.UpdateProcThreadAttribute(
                attr_buf,
                0,
                _PROC_THREAD_ATTRIBUTE_JOB_LIST,
                job_array,
                ctypes.sizeof(job_array),
                None,
                None,
            ):
                raise OSError(ctypes.get_last_error(), "UpdateProcThreadAttribute(JOB_LIST) failed")

            siex = _STARTUPINFOEXW()
            siex.StartupInfo.cb = ctypes.sizeof(_STARTUPINFOEXW)
            siex.StartupInfo.dwFlags = _STARTF_USESTDHANDLES
            siex.StartupInfo.hStdOutput = out_w
            siex.StartupInfo.hStdError = err_w
            siex.lpAttributeList = ctypes.addressof(attr_buf)
            pi = _PROCESS_INFORMATION()

            cmdline = subprocess.list2cmdline(argv)
            env_buf = None
            flags = CREATE_NO_WINDOW | _CREATE_SUSPENDED | _EXTENDED_STARTUPINFO_PRESENT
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
                ctypes.byref(siex),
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

            # Process was assigned to job atomically via PROC_THREAD_ATTRIBUTE_JOB_LIST.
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
            if attr_initialized:
                _kernel32.DeleteProcThreadAttributeList(attr_buf)
            if h_proc and not assigned:
                _kernel32.TerminateProcess(h_proc, 1)
            _kernel32.TerminateJobObject(job, 1)
            _kernel32.CloseHandle(job)
            for h in (out_w, err_w, h_thread, h_proc):
                if h:
                    _kernel32.CloseHandle(h)
            for t, h in ((out_t, out_r), (err_t, err_r)):
                if t is not None and t.is_alive():
                    if h:
                        _kernel32.CancelIoEx(h, None)
                    t.join(timeout=5)
                if h and (t is None or not t.is_alive()):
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


def _create_junction(junc_path, target_path):
    """Create a Windows directory junction via env vars and pwsh so %VAR% and spaces are never expanded."""
    env = os.environ.copy()
    env["RESOLUTE_JUNC_PATH"] = str(junc_path)
    env["RESOLUTE_JUNC_TARGET"] = str(target_path)
    res = _run(
        [
            "pwsh", "-NoLogo", "-NoProfile", "-Command",
            "New-Item -ItemType Junction -Path $env:RESOLUTE_JUNC_PATH -Target $env:RESOLUTE_JUNC_TARGET | Out-Null",
        ],
        env=env,
    )
    if res.returncode != 0:
        raise AssertionError(f"junction creation failed: {res.stdout}\n{res.stderr}")


def _remove_junction(junc_path):
    if junc_path.exists():
        os.rmdir(junc_path)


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
        cfg_env = (env if env is not None else os.environ).copy()
        # Unconditional offline refusal for every configure call so no HTTPS/HTTP
        # git or download command can ever reach the network silently.
        cfg_env["GIT_TERMINAL_PROMPT"] = "0"
        cfg_env["GIT_CONFIG_COUNT"] = "2"
        cfg_env["GIT_CONFIG_KEY_0"] = "url.https://127.0.0.1:1/.insteadOf"
        cfg_env["GIT_CONFIG_VALUE_0"] = "https://"
        cfg_env["GIT_CONFIG_KEY_1"] = "url.http://127.0.0.1:1/.insteadOf"
        cfg_env["GIT_CONFIG_VALUE_1"] = "http://"
        cfg_env["HTTP_PROXY"] = "http://127.0.0.1:1"
        cfg_env["HTTPS_PROXY"] = "http://127.0.0.1:1"
        cfg_env["NO_PROXY"] = ""
        return _run(argv, env=cfg_env)

    def _build(self, build_dir):
        return _run([str(CMAKE_EXE), "--build", str(build_dir)])

    def test_run_does_not_inherit_unrelated_handles(self):
        """Regression: PROC_THREAD_ATTRIBUTE_HANDLE_LIST blocks children from inheriting unrelated handles."""
        r_fd, w_fd = os.pipe()
        try:
            os.set_inheritable(w_fd, True)
            w_handle = ctypes.windll.kernel32.GetStdHandle(-11)  # sanity check API presence
            self.assertNotEqual(w_handle, 0)
            import msvcrt
            os_handle = msvcrt.get_osfhandle(w_fd)
            code = (
                "import ctypes, sys; "
                "n = ctypes.c_ulong(0); "
                f"ok = ctypes.windll.kernel32.WriteFile(ctypes.c_void_p({os_handle}), b'X', 1, ctypes.byref(n), None); "
                "sys.exit(0 if ok else 9)"
            )
            res = _run([sys.executable, "-c", code], timeout=15)
            self.assertEqual(res.returncode, 9, f"child unexpectedly wrote to unrelated handle: rc={res.returncode}")
        finally:
            os.close(r_fd)
            os.close(w_fd)

    def test_run_kills_grandchild_on_timeout(self):
        """Regression for whole-tree termination: a grandchild spawned by a timed-out child is killed too."""
        with _tempdir() as base:
            pid_file = base / "grandchild.pid"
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
            chk = _run(["tasklist", "/FI", f"PID eq {gpid}", "/NH"])
            self.assertEqual(chk.returncode, 0, f"tasklist query failed: {chk.stderr}")
            self.assertTrue(chk.stdout.strip(), "tasklist returned empty stdout")
            self.assertNotIn(str(gpid), chk.stdout, f"grandchild PID {gpid} survived timeout")

    def test_run_terminates_unassigned_child_on_job_assign_failure(self):
        """Regression: atomic JOB_LIST assignment terminates a suspended child if startup fails before resume."""
        from unittest import mock

        real_create = _kernel32.CreateProcessW
        real_update = _kernel32.UpdateProcThreadAttribute
        retained = []
        seen_attrs = []

        def spy_update(*args):
            seen_attrs.append(args[2])
            return real_update(*args)

        def spy_create(*args):
            ok = real_create(*args)
            if ok:
                pi = args[-1]._obj
                dup = wintypes.HANDLE()
                cur = _kernel32.GetCurrentProcess()
                _DUPLICATE_SAME_ACCESS = 0x00000002
                if _kernel32.DuplicateHandle(cur, pi.hProcess, cur, ctypes.byref(dup), 0, False, _DUPLICATE_SAME_ACCESS):
                    retained.append(dup.value)
            return ok

        try:
            with (
                mock.patch.object(_kernel32, "UpdateProcThreadAttribute", side_effect=spy_update),
                mock.patch.object(_kernel32, "CreateProcessW", side_effect=spy_create),
                mock.patch.object(_kernel32, "ResumeThread", return_value=0xFFFFFFFF),
            ):
                with self.assertRaises(OSError) as ctx:
                    _run_win32([sys.executable, "-c", "import time; time.sleep(60)"], timeout=5)
            self.assertIn(_PROC_THREAD_ATTRIBUTE_JOB_LIST, seen_attrs)
            self.assertIn("ResumeThread failed", str(ctx.exception))
            self.assertEqual(len(retained), 1, "expected one created child process handle")
            wait_res = _kernel32.WaitForSingleObject(retained[0], 5000)
            self.assertEqual(wait_res, _WAIT_OBJECT_0, "suspended child did not terminate after startup failure")
            exit_code = wintypes.DWORD(0)
            self.assertTrue(_kernel32.GetExitCodeProcess(retained[0], ctypes.byref(exit_code)))
            self.assertEqual(int(exit_code.value), 1)
        finally:
            for h in retained:
                _kernel32.TerminateProcess(h, 1)
                _kernel32.CloseHandle(h)

    def test_warnings_literal_prefix_paren_deps_and_bindir_base(self):
        with _tempdir() as base:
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

            # Case 3: FETCHCONTENT_BASE_DIR == CMAKE_BINARY_DIR must NOT exempt first-party SDK targets
            bindir_src = base / "bindir_fc_consumer"
            sdk_sub = bindir_src / "sdk_sub"
            sdk_sub.mkdir(parents=True)
            (sdk_sub / "lib.cpp").write_text("int lib_fn() { return 4; }\n", encoding="utf-8")
            (sdk_sub / "CMakeLists.txt").write_text("add_library(UnmarkedSdkLib STATIC lib.cpp)\n", encoding="utf-8")
            (bindir_src / "CMakeLists.txt").write_text(
                "cmake_minimum_required(VERSION 3.25)\n"
                "project(BindirFcBaseTest LANGUAGES CXX)\n"
                f'include("{ROOT.as_posix()}/cmake/ResoluteSdk.cmake")\n'
                'set(FETCHCONTENT_BASE_DIR "${CMAKE_BINARY_DIR}" CACHE PATH "" FORCE)\n'
                'add_subdirectory(sdk_sub "${CMAKE_BINARY_DIR}/sdk/lucide")\n'
                "resolute_assert_warnings_complete()\n",
                encoding="utf-8",
            )
            res_bindir = self._configure(bindir_src, base / "b_bindir_fc_fail", ["-DCMAKE_BUILD_TYPE=Release"])
            self.assertNotEqual(res_bindir.returncode, 0)
            self.assertIn("UnmarkedSdkLib", res_bindir.stdout + res_bindir.stderr)

    def test_link_policy_exact_prefix_maps_all_five_cases(self):
        """Build real Release (ThinLTO) binaries with physical sources inside each checkout and scan IR, COFF .o, and .exe."""
        with _tempdir() as base:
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

            # 2: Windows junction standalone Release object + linked executable (including literal %OS% in name to prove no cmd expansion)
            junc = base / "Resolute (Junction %OS%)"
            _create_junction(junc, standalone)
            try:
                junc_build = base / "junc_build"
                jr = self._configure(junc, junc_build, ["-DCMAKE_BUILD_TYPE=Release"])
                self.assertEqual(jr.returncode, 0, jr.stdout + jr.stderr)
                jb = self._build(junc_build)
                self.assertEqual(jb.returncode, 0, jb.stdout + jb.stderr)
                j_objs = list(junc_build.rglob("probe.cpp.obj"))
                self.assertEqual(len(j_objs), 1, f"expected 1 probe.cpp.obj under {junc_build}")
                j_forbidden = ["Resolute (Junction %OS%)", "standalone_sdk", junc.as_posix()]
                j_obj_strings = _read_release_obj_strings(j_objs[0], base, "junc_obj", j_forbidden)
                self.assertEqual(PROBE_RE.findall(j_obj_strings), ["shared/resolute-ui/src/probe.cpp"])
                for root_text in j_forbidden:
                    self.assertNotIn(root_text, j_obj_strings)
                j_strings = _read_binary_strings(junc_build / "std_probe.exe")
                self.assertEqual(PROBE_RE.findall(j_strings), ["shared/resolute-ui/src/probe.cpp"])
                for root_text in j_forbidden:
                    self.assertNotIn(root_text, j_strings)
            finally:
                _remove_junction(junc)

            # 3 & 4: Sibling consumer Release objects + linked executable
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
            for root_text in cons_forbidden:
                self.assertNotIn(root_text, cons_strings)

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

            # Accept optional quotes around compiler and sccache paths (for checkouts containing spaces)
            rules_path = bdir / "CMakeFiles" / "rules.ninja"
            self.assertTrue(rules_path.is_file(), f"preset {preset} missing {rules_path}")
            rules_text = rules_path.read_text(encoding="utf-8").replace("\\", "/")
            clangxx_re = re.compile(
                r"command = \$\{LAUNCHER\}\$\{CODE_CHECK\}\"?" + re.escape(CLANGXX_EXE.as_posix()) + r"\"?(?:\s|$)"
            )
            self.assertRegex(
                rules_text,
                clangxx_re,
                f"preset {preset} rules.ninja CXX_COMPILER rule does not invoke pinned clang++ with LAUNCHER",
            )
            ninja_text = ninja_path.read_text(encoding="utf-8").replace("\\", "/")
            sccache_re = re.compile(
                r"^\s*LAUNCHER = \"?" + re.escape(SCCACHE_EXE.as_posix()) + r"\"?\s*$",
                re.MULTILINE,
            )
            self.assertRegex(
                ninja_text,
                sccache_re,
                f"preset {preset} build.ninja does not bind LAUNCHER to pinned sccache.exe",
            )

            cc = json.loads(cc_path.read_text(encoding="utf-8"))
            theme = [e for e in cc if e["file"].replace("\\", "/").endswith("shared/resolute-ui/src/theme.cpp")]
            self.assertEqual(len(theme), 1, f"preset {preset} compile_commands.json missing theme.cpp")
            self.assertEqual("-flto=thin" in theme[0]["command"], expect_lto)

        # Negative CTest check on the actual root CMakeLists.txt: omitting enable_testing() must omit CTestTestfile.cmake
        src_lunasvg = ROOT / "build" / "deps" / "debug" / "lunasvg-src"
        if not src_lunasvg.is_dir():
            src_lunasvg = ROOT / "build" / "deps" / "release" / "lunasvg-src"
        self.assertTrue(src_lunasvg.is_dir(), "pre-fetched lunasvg-src required for root CTest negative test")
        src_catch2 = ROOT / "build" / "deps" / "debug" / "catch2-src"
        if not src_catch2.is_dir():
            src_catch2 = ROOT / "build" / "deps" / "release" / "catch2-src"
        self.assertTrue(src_catch2.is_dir(), "pre-fetched catch2-src required for root CTest negative test")
        root_cm_text = (ROOT / "CMakeLists.txt").read_text(encoding="utf-8")
        self.assertIn("enable_testing()", root_cm_text)
        with _tempdir() as base:
            sdk_copy = base / "sdk_root"
            sdk_copy.mkdir()
            _create_junction(sdk_copy / "cmake", ROOT / "cmake")
            _create_junction(sdk_copy / "shared", ROOT / "shared")
            _create_junction(sdk_copy / "tests", ROOT / "tests")
            try:
                # With enable_testing() intact: CTestTestfile.cmake is freshly generated
                (sdk_copy / "CMakeLists.txt").write_text(root_cm_text, encoding="utf-8")
                b_with = base / "b_with_ctest"
                r_with = self._configure(
                    sdk_copy,
                    b_with,
                    [
                        "-DCMAKE_BUILD_TYPE=Debug",
                        f"-DFETCHCONTENT_SOURCE_DIR_LUNASVG={src_lunasvg.as_posix()}",
                        f"-DFETCHCONTENT_SOURCE_DIR_CATCH2={src_catch2.as_posix()}",
                        "-DFETCHCONTENT_FULLY_DISCONNECTED=ON",
                    ],
                )
                self.assertEqual(r_with.returncode, 0, r_with.stdout + r_with.stderr)
                self.assertTrue((b_with / "CTestTestfile.cmake").is_file())

                # Mutate ONLY root enable_testing() (keeping add_subdirectory(tests) and both offline overrides):
                # top-level CTestTestfile.cmake must be absent.
                (sdk_copy / "CMakeLists.txt").write_text(
                    root_cm_text.replace("enable_testing()", "# enable_testing() omitted"),
                    encoding="utf-8",
                )
                b_without = base / "b_without_ctest"
                r_without = self._configure(
                    sdk_copy,
                    b_without,
                    [
                        "-DCMAKE_BUILD_TYPE=Debug",
                        f"-DFETCHCONTENT_SOURCE_DIR_LUNASVG={src_lunasvg.as_posix()}",
                        f"-DFETCHCONTENT_SOURCE_DIR_CATCH2={src_catch2.as_posix()}",
                        "-DFETCHCONTENT_FULLY_DISCONNECTED=ON",
                    ],
                )
                self.assertEqual(r_without.returncode, 0, r_without.stdout + r_without.stderr)
                self.assertFalse((b_without / "CTestTestfile.cmake").exists())
            finally:
                _remove_junction(sdk_copy / "cmake")
                _remove_junction(sdk_copy / "shared")
                _remove_junction(sdk_copy / "tests")

    def test_link_policy_refuses_equals_in_path(self):
        with _tempdir() as base:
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
        with _tempdir() as base:
            lunasvg_copy = base / "lunasvg_local"
            shutil.copytree(src_lunasvg, lunasvg_copy, ignore=shutil.ignore_patterns(".git"))
            build_dir = base / "env_debug_build"
            env = os.environ.copy()
            env["CMAKE_BUILD_TYPE"] = "Debug"
            res = self._configure(
                ROOT,
                build_dir,
                [
                    "-DRESOLUTE_BUILD_TESTS=OFF",
                    f"-DFETCHCONTENT_SOURCE_DIR_LUNASVG={lunasvg_copy.as_posix()}",
                    "-DFETCHCONTENT_FULLY_DISCONNECTED=ON",
                ],
                env=env,
            )
            self.assertEqual(res.returncode, 0, res.stdout + res.stderr)
            cache = (build_dir / "CMakeCache.txt").read_text(encoding="utf-8")
            self.assertIn("CMAKE_BUILD_TYPE:STRING=Debug", cache)

    def test_contentview_initial_exstyle_after_precreate_empty_or_error(self):
        """Regression: ContentView::Create clears WS_EX_TRANSPARENT when ShowEmpty/ShowError ran before Create."""
        # Rebuild ResoluteUI_static incrementally first so edits to ContentView are never tested against stale archives.
        bld = _run([str(CMAKE_EXE), "--build", "--preset", "debug", "--target", "ResoluteUI_static"], cwd=ROOT)
        self.assertEqual(bld.returncode, 0, f"incremental debug build failed:\n{bld.stdout}\n{bld.stderr}")

        ui_lib = ROOT / "build" / "debug" / "sdk" / "resolute-ui" / "libResoluteUI_static.a"
        lucide_lib = ROOT / "build" / "debug" / "sdk" / "lucide" / "libLucide_static.a"
        lunasvg_lib = ROOT / "build" / "deps" / "debug" / "lunasvg-build" / "liblunasvg.a"
        plutovg_lib = ROOT / "build" / "deps" / "debug" / "lunasvg-build" / "plutovg" / "libplutovg.a"
        for archive in (ui_lib, lucide_lib, lunasvg_lib, plutovg_lib):
            self.assertTrue(archive.is_file(), f"missing built archive {archive} (run cmake --build --preset debug)")
        with _tempdir() as base:
            probe_cpp = base / "cv_exstyle_probe.cpp"
            probe_exe = base / "cv_exstyle_probe.exe"
            probe_cpp.write_text(
                "#include <windows.h>\n"
                "#include <cstdio>\n"
                "#include <resolute/animation.h>\n"
                "#include <resolute/render.h>\n"
                "#include <resolute/controls/contentview.h>\n"
                "static bool ReadLiveExStyle(HWND hwnd, LONG_PTR& out) {\n"
                "    if (!hwnd || !IsWindow(hwnd)) return false;\n"
                "    SetLastError(0);\n"
                "    out = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);\n"
                "    if (out == 0 && GetLastError() != 0) return false;\n"
                "    return true;\n"
                "}\n"
                "int main() {\n"
                "    if (!rui::RenderContext::Init()) { std::puts(\"RenderContext::Init failed\"); return 9; }\n"
                "    HINSTANCE hi = GetModuleHandleW(nullptr);\n"
                "    WNDCLASSEXW wc{}; wc.cbSize = sizeof(wc); wc.lpfnWndProc = DefWindowProcW;\n"
                "    wc.hInstance = hi; wc.lpszClassName = L\"ResoluteCvExStyleProbeHost\";\n"
                "    RegisterClassExW(&wc);\n"
                "    HWND host = CreateWindowExW(0, wc.lpszClassName, L\"\", WS_OVERLAPPEDWINDOW,\n"
                "                                0, 0, 200, 200, nullptr, nullptr, hi, nullptr);\n"
                "    if (!host) { std::puts(\"host create failed\"); return 10; }\n"
                "    int rc = 0;\n"
                "    {\n"
                "        rui::ContentView cvDefault;\n"
                "        cvDefault.Create(host, hi, 101);\n"
                "        LONG_PTR ex = 0;\n"
                "        if (!ReadLiveExStyle(cvDefault.Handle(), ex)) { std::puts(\"default invalid hwnd\"); rc = 11; }\n"
                "        else if ((ex & WS_EX_TRANSPARENT) == 0) { std::puts(\"default missing WS_EX_TRANSPARENT\"); rc = 1; }\n"
                "        if (cvDefault.Handle()) DestroyWindow(cvDefault.Handle());\n"
                "    }\n"
                "    {\n"
                "        rui::ContentView cvEmpty;\n"
                "        cvEmpty.ShowEmpty(L\"Empty\", L\"Sub\", \"inbox\");\n"
                "        cvEmpty.Create(host, hi, 102);\n"
                "        LONG_PTR ex = 0;\n"
                "        if (!ReadLiveExStyle(cvEmpty.Handle(), ex)) { std::puts(\"pre-create ShowEmpty invalid hwnd\"); rc = 12; }\n"
                "        else if ((ex & WS_EX_TRANSPARENT) != 0) { std::puts(\"pre-create ShowEmpty kept WS_EX_TRANSPARENT\"); rc = 2; }\n"
                "        if (cvEmpty.Handle()) DestroyWindow(cvEmpty.Handle());\n"
                "    }\n"
                "    {\n"
                "        rui::ContentView cvError;\n"
                "        cvError.ShowError(L\"boom\");\n"
                "        cvError.Create(host, hi, 103);\n"
                "        LONG_PTR ex = 0;\n"
                "        if (!ReadLiveExStyle(cvError.Handle(), ex)) { std::puts(\"pre-create ShowError invalid hwnd\"); rc = 13; }\n"
                "        else if ((ex & WS_EX_TRANSPARENT) != 0) { std::puts(\"pre-create ShowError kept WS_EX_TRANSPARENT\"); rc = 3; }\n"
                "        cvError.DismissError();\n"
                "        if (cvError.Handle()) DestroyWindow(cvError.Handle());\n"
                "    }\n"
                "    rui::AnimationManager::Instance().CancelAll();\n"
                "    DestroyWindow(host);\n"
                "    UnregisterClassW(wc.lpszClassName, hi);\n"
                "    if (rc == 0) std::puts(\"CONTENTVIEW_EXSTYLE_OK\");\n"
                "    return rc;\n"
                "}\n",
                encoding="utf-8",
            )
            comp = _run([
                str(CLANGXX_EXE),
                "-std=c++23",
                "-DUNICODE", "-D_UNICODE", "-DNOMINMAX",
                "-D_WIN32_WINNT=0x0A00", "-DWINVER=0x0A00", "-DNTDDI_VERSION=0x0A000006",
                "-DRESOLUTEUI_STATIC", "-DLUCIDE_STATIC",
                f"-I{(ROOT / 'shared' / 'resolute-ui' / 'include').as_posix()}",
                f"-I{(ROOT / 'shared' / 'lucide' / 'include').as_posix()}",
                probe_cpp.as_posix(),
                str(ui_lib), str(lucide_lib), str(lunasvg_lib), str(plutovg_lib),
                "-static", "-static-libgcc", "-static-libstdc++",
                "-lcomctl32", "-ldwmapi", "-ld2d1", "-ldwrite", "-lole32", "-lmsimg32",
                "-lgdi32", "-luser32", "-luxtheme",
                "-o", str(probe_exe),
            ])
            self.assertEqual(comp.returncode, 0, comp.stdout + comp.stderr)
            run_res = _run([str(probe_exe)], timeout=30)
            self.assertEqual(run_res.returncode, 0, f"probe failed rc={run_res.returncode}: {run_res.stdout}\n{run_res.stderr}")
            self.assertIn("CONTENTVIEW_EXSTYLE_OK", run_res.stdout)

    def test_runner_main_overrides_pass_and_skip_on_focus_violation(self):
        """Regression: tests/main.cpp maps Catch2 exit 0 (pass) and 4 (skip) to exit 5 on violation, failing CTest."""
        tests_cmake = (ROOT / "tests" / "CMakeLists.txt").read_text(encoding="utf-8")
        m_skip = re.search(
            r"catch_discover_tests\s*\(\s*resolute_tests\b[^)]*\bPROPERTIES\b[^)]*\bSKIP_RETURN_CODE\s+(\d+)",
            tests_cmake,
            re.S,
        )
        self.assertIsNotNone(m_skip, "tests/CMakeLists.txt must declare catch_discover_tests(... PROPERTIES SKIP_RETURN_CODE <N>)")
        prod_skip_code = m_skip.group(1)

        # Also verify the real built Debug test discovery file carries the same production SKIP_RETURN_CODE.
        discovered = sorted((ROOT / "build" / "debug" / "tests").glob("resolute_tests-*.cmake"))
        self.assertTrue(discovered, "missing build/debug/tests/resolute_tests-*.cmake (run cmake --build --preset debug)")
        self.assertTrue(
            any(
                re.search(rf'\bSKIP_RETURN_CODE\s+"?{re.escape(prod_skip_code)}"?\b', p.read_text(encoding="utf-8"))
                for p in discovered
            ),
            f'built CTest discovery file missing SKIP_RETURN_CODE {prod_skip_code}',
        )

        catch2_src = ROOT / "build" / "deps" / "debug" / "catch2-src"
        catch2_bld = ROOT / "build" / "deps" / "debug" / "catch2-build"
        catch2_lib = catch2_bld / "src" / "libCatch2d.a"
        if not catch2_lib.is_file():
            catch2_lib = catch2_bld / "src" / "libCatch2.a"
        ctest_exe = ROOT / "reskit" / "cmake" / "bin" / "ctest.exe"
        for req in (catch2_src / "extras" / "Catch.cmake", catch2_lib, ctest_exe):
            self.assertTrue(req.exists(), f"missing built Catch2/CTest artifact {req} (run cmake --build --preset debug)")
        with _tempdir() as base:
            src_dir = base / "src"
            bld_dir = base / "bld"
            src_dir.mkdir(parents=True)
            (src_dir / "probe.cpp").write_text(
                "#include <catch2/catch_test_macros.hpp>\n"
                "#include \"focus_guard.h\"\n"
                "#include <windows.h>\n"
                "namespace focusguard {\n"
                "void Start() {}\n"
                "void Stop() {}\n"
                "int Violations() {\n"
                "    wchar_t buf[8] = {};\n"
                "    DWORD n = GetEnvironmentVariableW(L\"TEST_SIMULATE_VIOLATION\", buf, 8);\n"
                "    return (n > 0 && buf[0] == L'1') ? 1 : 0;\n"
                "}\n"
                "}\n"
                "TEST_CASE(\"Runner pass path\", \"[probe]\") { REQUIRE(1 == 1); }\n"
                "TEST_CASE(\"Runner skip path\", \"[probe]\") { SKIP(\"fenced skip\"); }\n",
                encoding="utf-8",
            )
            (src_dir / "CMakeLists.txt").write_text(
                "cmake_minimum_required(VERSION 3.25)\n"
                "project(RunnerExitProbe LANGUAGES CXX)\n"
                "enable_testing()\n"
                "add_executable(runner_probe\n"
                f"    \"{(ROOT / 'tests' / 'main.cpp').as_posix()}\"\n"
                "    probe.cpp\n"
                ")\n"
                "target_compile_features(runner_probe PRIVATE cxx_std_23)\n"
                "target_compile_definitions(runner_probe PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN _WIN32_WINNT=0x0A00 WINVER=0x0A00 NTDDI_VERSION=0x0A000006)\n"
                "target_include_directories(runner_probe PRIVATE\n"
                f"    \"{(ROOT / 'tests').as_posix()}\"\n"
                f"    \"{(catch2_src / 'src').as_posix()}\"\n"
                f"    \"{(catch2_bld / 'generated-includes').as_posix()}\"\n"
                ")\n"
                f"target_link_libraries(runner_probe PRIVATE \"{catch2_lib.as_posix()}\" user32)\n"
                "target_link_options(runner_probe PRIVATE -municode -static -static-libgcc -static-libstdc++)\n"
                f"list(APPEND CMAKE_MODULE_PATH \"{(catch2_src / 'extras').as_posix()}\")\n"
                "include(Catch)\n"
                f"catch_discover_tests(runner_probe ADD_TAGS_AS_LABELS PROPERTIES SKIP_RETURN_CODE {prod_skip_code})\n",
                encoding="utf-8",
            )
            cfg = self._configure(src_dir, bld_dir, ["-DCMAKE_BUILD_TYPE=Debug"])
            self.assertEqual(cfg.returncode, 0, cfg.stdout + cfg.stderr)
            bld = _run([str(CMAKE_EXE), "--build", str(bld_dir), "--target", "runner_probe"], cwd=ROOT)
            self.assertEqual(bld.returncode, 0, bld.stdout + bld.stderr)
            probe_exe = bld_dir / "runner_probe.exe"
            self.assertTrue(probe_exe.is_file())

            env_clean = os.environ.copy()
            env_clean["TEST_SIMULATE_VIOLATION"] = "0"
            self.assertEqual(_run([str(probe_exe), "Runner pass path"], env=env_clean, timeout=30).returncode, 0)
            self.assertEqual(_run([str(probe_exe), "Runner skip path"], env=env_clean, timeout=30).returncode, 4)
            ct_clean = _run([str(ctest_exe), "--test-dir", str(bld_dir), "--output-on-failure"], env=env_clean, timeout=30)
            self.assertEqual(ct_clean.returncode, 0, ct_clean.stdout + ct_clean.stderr)
            self.assertIn("Runner pass path", ct_clean.stdout)
            self.assertIn("Passed", ct_clean.stdout)
            self.assertIn("Runner skip path", ct_clean.stdout)
            self.assertIn("Skipped", ct_clean.stdout)

            env_viol = os.environ.copy()
            env_viol["TEST_SIMULATE_VIOLATION"] = "1"
            self.assertEqual(_run([str(probe_exe), "Runner pass path"], env=env_viol, timeout=30).returncode, 5)
            self.assertEqual(_run([str(probe_exe), "Runner skip path"], env=env_viol, timeout=30).returncode, 5)
            ct_viol = _run([str(ctest_exe), "--test-dir", str(bld_dir), "--output-on-failure"], env=env_viol, timeout=30)
            self.assertNotEqual(ct_viol.returncode, 0, "CTest must fail when focusguard reports a violation")
            self.assertIn("Runner pass path", ct_viol.stdout)
            self.assertIn("Runner skip path", ct_viol.stdout)
            self.assertIn("0% tests passed, 2 tests failed out of 2", ct_viol.stdout)


if __name__ == "__main__":
    unittest.main()
